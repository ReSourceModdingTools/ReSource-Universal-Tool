using System.Buffers.Binary;
using System.Numerics;
using System.Text;

// Puts assets of any type into a finished package and takes assets out. What stays keeps its page number, so a patch
// file only has to hold what changed. Nothing here knows an asset type: the tables of the package say what belongs to
// an asset.
internal sealed partial class FinishedPackage
{
    // An asset of another package. Target is the GUID it gets here: its own, or the one of the asset it replaces.
    internal readonly record struct Incoming(FinishedPackage Package, ulong Guid, ulong Target);

    private const int NoOwner = -1, SeveralOwners = -2;
    private const ulong Nowhere = 0xFFFFFFFF00000000; // a pointer that names nothing

    // All tables in memory. A place is page << 32 | offset, so places sort like the file.
    private sealed class Tables
    {
        internal required byte[] Header, Entries, External, Payload;
        internal required string[] Paths, OptionalPaths;
        internal required List<byte[]> Segments, Pages;
        internal required ulong[] Relocations, Targets, Uses;
        internal required long[] PageStarts; // in Payload

        internal int AssetCount => Entries.Length / AssetSize;
        internal Span<byte> Entry(int index) => Entries.AsSpan(index * AssetSize, AssetSize);
        internal uint PageFlags(int page) => U32(Segments[(int)U32(Pages[page])]);
        internal uint PageAlignment(int page) => Math.Max(1, U32(Pages[page].AsSpan(4)));
        internal uint PageLength(int page) => U32(Pages[page].AsSpan(8));
        internal Span<byte> At(ulong place, int count) =>
            Payload.AsSpan(checked((int)(PageStarts[(int)(place >> 32)] + Offset(place))), count);
        internal ulong HeaderPlace(int index) => ReadPlace(Entry(index)[16..]);
        internal uint HeaderLength(int index) => U32(Entry(index)[68..]);
        internal ulong? DataPlace(int index) => U32(Entry(index)[24..]) == uint.MaxValue ? null : ReadPlace(Entry(index)[24..]);
        internal ReadOnlySpan<ulong> UsesOf(int index) =>
            U16(Entry(index)[64..]) == 0 ? [] : Uses.AsSpan((int)U32(Entry(index)[56..]), U16(Entry(index)[64..]));
        internal string Name(int index) => EntryName(Entry(index));
        internal bool IsHeaderPage(int page) => (PageFlags(page) & 3) == 0;
    }

    // The data between 2 places something points at, and which asset reaches it.
    private sealed class Ownership
    {
        internal required ulong[] Starts, Ends;
        internal required int[] Owners;
        internal required int[][] Reached; // per asset, sorted
        internal int Find(ulong place)
        {
            int index = Array.BinarySearch(Starts, place);
            return index < 0 ? ~index - 1 : index;
        }
    }

    private static uint U32(ReadOnlySpan<byte> bytes) => BinaryPrimitives.ReadUInt32LittleEndian(bytes);
    private static ushort U16(ReadOnlySpan<byte> bytes) => BinaryPrimitives.ReadUInt16LittleEndian(bytes);
    private static ulong U64(ReadOnlySpan<byte> bytes) => BinaryPrimitives.ReadUInt64LittleEndian(bytes);
    private static ulong ReadPlace(ReadOnlySpan<byte> bytes) => (ulong)U32(bytes) << 32 | U32(bytes[4..]);
    private static string EntryType(ReadOnlySpan<byte> entry) => Encoding.ASCII.GetString(entry[76..80]).TrimEnd('\0', ' ');
    private static string EntryName(ReadOnlySpan<byte> entry) => $"{EntryType(entry)} 0x{U64(entry):X16}";

    private static uint Offset(ulong place) => (uint)(place & uint.MaxValue);

    private static void WritePlace(Span<byte> bytes, ulong place)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(bytes, (uint)(place >> 32));
        BinaryPrimitives.WriteUInt32LittleEndian(bytes[4..], Offset(place));
    }

    private static string[] ReadPaths(ReadOnlySpan<byte> bytes) =>
        Encoding.UTF8.GetString(bytes).Split('\0', StringSplitOptions.RemoveEmptyEntries);

    private Tables? tables;
    private Ownership? ownership;

    private Tables Load()
    {
        if (tables is not null)
            return tables;
        byte[] header = Read(0, HeaderSize);
        long cursor = HeaderSize;
        byte[] Next(long count)
        {
            byte[] bytes = Read(cursor, checked((int)count));
            cursor += count;
            return bytes;
        }
        ulong[] Places(uint count)
        {
            byte[] bytes = Next(count * 8L);
            var places = new ulong[count];
            for (int index = 0; index < places.Length; ++index)
                places[index] = ReadPlace(bytes.AsSpan(index * 8));
            return places;
        }
        string[] paths = ReadPaths(Next(U16(header.AsSpan(72)))), optional = ReadPaths(Next(U16(header.AsSpan(74))));
        var segments = Next(U16(header.AsSpan(76)) * (long)SegmentSize).Chunk(SegmentSize).ToList();
        var pageRows = Next(U16(header.AsSpan(78)) * (long)PageSize).Chunk(PageSize).ToList();
        ulong[] relocations = Places(U32(header.AsSpan(84)));
        byte[] entries = Next(U32(header.AsSpan(88)) * (long)AssetSize);
        ulong[] uses = Places(U32(header.AsSpan(92)));
        cursor += U32(header.AsSpan(96)) * 4L; // dependents are counted again when the package is written
        long payload = pages.Length == 0 ? stream.Length : pages[0];
        byte[] external = Next(payload - cursor);
        Array.Sort(relocations);
        var result = new Tables
        {
            Header = header, Entries = entries, External = external, Payload = Next(stream.Length - payload),
            Paths = paths, OptionalPaths = optional, Segments = segments, Pages = pageRows, Relocations = relocations,
            Targets = new ulong[relocations.Length], Uses = uses, PageStarts = pages.Select(start => start - payload).ToArray(),
        };
        void Check(ulong place, uint count, string what)
        {
            if (place >> 32 >= (ulong)pageRows.Count || Offset(place) + (ulong)count > result.PageLength((int)(place >> 32)))
                throw new InvalidDataException($"The package names {what} outside its pages.");
        }
        for (int index = 0; index < relocations.Length; ++index)
        {
            Check(relocations[index], 8, "a pointer");
            result.Targets[index] = ReadPlace(result.At(relocations[index], 8));
            if (result.Targets[index] != Nowhere)
                Check(result.Targets[index], 0, "data");
        }
        foreach (ulong use in uses)
            Check(use, 8, "a GUID");
        for (int index = 0; index < result.AssetCount; ++index)
        {
            Check(result.HeaderPlace(index), result.HeaderLength(index), "an asset header");
            if (result.DataPlace(index) is ulong data)
                Check(data, 0, "asset data");
            int count = U16(result.Entry(index)[64..]);
            if (count != 0 && U32(result.Entry(index)[56..]) + (long)count > uses.Length)
                throw new InvalidDataException("The package names GUIDs outside its table.");
        }
        return tables = result;
    }

    private static int LowerBound(ulong[] values, ulong value)
    {
        int index = Array.BinarySearch(values, value);
        return index < 0 ? ~index : index;
    }

    private Ownership FindOwners()
    {
        if (ownership is not null)
            return ownership;
        Tables t = Load();
        var starts = new List<ulong>(t.Targets.Length + t.Pages.Count + t.AssetCount * 3);
        for (int page = 0; page < t.Pages.Count; ++page)
            starts.Add((ulong)page << 32);
        starts.AddRange(t.Targets.Where(target => target != Nowhere));
        for (int index = 0; index < t.AssetCount; ++index)
        {
            starts.Add(t.HeaderPlace(index));
            starts.Add(t.HeaderPlace(index) + t.HeaderLength(index));
            if (t.DataPlace(index) is ulong data)
                starts.Add(data);
        }
        starts.Sort();
        ulong[] unique = starts.Distinct().ToArray();
        var ends = new ulong[unique.Length];
        for (int index = 0; index < unique.Length; ++index)
        {
            ulong page = unique[index] >> 32;
            ends[index] = index + 1 < unique.Length && unique[index + 1] >> 32 == page
                ? unique[index + 1] : page << 32 | t.PageLength((int)page);
        }
        var result = new Ownership
        {
            Starts = unique, Ends = ends, Owners = new int[unique.Length], Reached = new int[t.AssetCount][],
        };
        Array.Fill(result.Owners, NoOwner);
        var seen = new int[unique.Length];
        Array.Fill(seen, -1);
        var open = new Stack<int>();
        var reached = new List<int>();
        for (int asset = 0; asset < t.AssetCount; ++asset)
        {
            void Visit(int chunk)
            {
                if (seen[chunk] == asset)
                    return;
                seen[chunk] = asset;
                open.Push(chunk);
                reached.Add(chunk);
            }
            ulong header = t.HeaderPlace(asset);
            for (int chunk = result.Find(header); chunk < unique.Length && unique[chunk] < header + t.HeaderLength(asset); ++chunk)
                Visit(chunk);
            if (t.DataPlace(asset) is ulong data)
                Visit(result.Find(data));
            foreach (ulong use in t.UsesOf(asset))
                Visit(result.Find(use)); // community packers place GUIDs where no pointer leads
            while (open.TryPop(out int chunk))
                for (int at = LowerBound(t.Relocations, unique[chunk]); at < t.Relocations.Length && t.Relocations[at] < ends[chunk]; ++at)
                    if (t.Targets[at] != Nowhere)
                        Visit(result.Find(t.Targets[at]));
            reached.Sort();
            foreach (int chunk in reached)
                result.Owners[chunk] = result.Owners[chunk] == NoOwner ? asset : SeveralOwners;
            result.Reached[asset] = [.. reached];
            reached.Clear();
        }
        return ownership = result;
    }

    // 1 line per asset: GUID, type, version, bytes it reaches, how many of them other assets reach too.
    internal void Describe(TextWriter output)
    {
        Tables t = Load();
        Ownership own = FindOwners();
        for (int asset = 0; asset < t.AssetCount; ++asset)
        {
            long all = 0, shared = 0;
            foreach (int chunk in own.Reached[asset])
            {
                all += (long)(own.Ends[chunk] - own.Starts[chunk]);
                if (own.Owners[chunk] == SeveralOwners)
                    shared += (long)(own.Ends[chunk] - own.Starts[chunk]);
            }
            Span<byte> entry = t.Entry(asset);
            output.WriteLine($"0x{U64(entry):X16}\t{EntryType(entry)}\t{U32(entry[72..])}\t{all}\t{shared}\t{t.UsesOf(asset).Length}");
        }
    }

    private int IndexOf(ulong guid)
    {
        int index = Assets.FindIndex(asset => asset.Guid == guid);
        return index >= 0 ? index : throw new InvalidDataException($"The package has no asset 0x{guid:X16}.");
    }

    // Copies 1 asset with everything it reaches into a builder.
    private void Lift(ulong guid, ulong target, PakBuilder part)
    {
        Tables t = Load();
        Ownership own = FindOwners();
        int asset = IndexOf(guid);
        ulong header = t.HeaderPlace(asset), headerEnd = header + t.HeaderLength(asset);
        int[] reached = own.Reached[asset];
        int Side(int chunk) => own.Starts[chunk] < header ? 0 : own.Starts[chunk] < headerEnd ? 1 : 2;
        // Neighbours stay together: 1 pointer can name the start of a list and another a row in it.
        var runs = new List<(ulong Start, ulong End, ushort Page)>();
        for (int index = 0; index < reached.Length;)
        {
            int first = reached[index], last = first;
            while (++index < reached.Length && reached[index] == last + 1 && own.Starts[reached[index]] == own.Ends[last] &&
                Side(reached[index]) == Side(first))
                last = reached[index];
            ulong start = own.Starts[first], end = own.Ends[last];
            int page = (int)(start >> 32);
            if (Side(first) != 1 && t.IsHeaderPage(page))
                throw new InvalidDataException($"{t.Name(asset)} keeps data between asset headers and cannot be copied.");
            uint alignment = t.PageAlignment(page), offset = Offset(start);
            if (offset != 0)
                alignment = Math.Min(alignment, 1u << BitOperations.TrailingZeroCount(offset));
            byte[] data = t.At(start, checked((int)(end - start))).ToArray();
            for (int at = LowerBound(t.Relocations, start); at < t.Relocations.Length && t.Relocations[at] < end; ++at)
                if (t.Targets[at] == Nowhere) // it gets no row, so it has to be 0 already
                    data.AsSpan((int)(t.Relocations[at] - start), 8).Clear();
            if (own.Starts[last] == end)
                Array.Resize(ref data, data.Length + 1); // something points at the end
            if (guid != target)
                for (int at = (int)((8 - offset % 8) % 8); at + 8 <= data.Length; at += 8)
                    if (U64(data.AsSpan(at)) == guid)
                        BinaryPrimitives.WriteUInt64LittleEndian(data.AsSpan(at), target);
            runs.Add((start, end, part.AddPage(data, t.PageFlags(page), alignment)));
        }
        PakPtr Place(ulong place)
        {
            int low = 0, high = runs.Count - 1;
            while (low < high)
            {
                int middle = (low + high + 1) / 2;
                if (runs[middle].Start <= place)
                    low = middle;
                else
                    high = middle - 1;
            }
            if (runs[low].Start > place || place > runs[low].End)
                throw new InvalidDataException($"{t.Name(asset)} names data that no pointer of it reaches.");
            return new PakPtr(runs[low].Page, Offset(place - runs[low].Start));
        }
        foreach (int chunk in reached)
            for (int at = LowerBound(t.Relocations, own.Starts[chunk]); at < t.Relocations.Length && t.Relocations[at] < own.Ends[chunk]; ++at)
                if (t.Targets[at] != Nowhere)
                    part.Relocate(Place(t.Relocations[at]), Place(t.Targets[at]));
        foreach (ulong use in t.UsesOf(asset))
        {
            ulong used = U64(t.At(use, 8));
            if (used != 0)
                part.Reference(Place(use), used == guid ? target : used);
        }
        Span<byte> entry = t.Entry(asset);
        part.AddAsset(target, Encoding.ASCII.GetString(entry[76..80]).TrimEnd('\0'), U32(entry[72..]), Place(header),
            t.HeaderLength(asset), t.DataPlace(asset) is ulong cpu ? Place(cpu) : null);
        string name = t.Name(asset);
        PakBuilder.StreamPlace? StreamAt(ReadOnlySpan<byte> field, string[] paths)
        {
            long offset = BinaryPrimitives.ReadInt64LittleEndian(field);
            if (offset == -1)
                return null;
            int slot = (int)(offset & 4095);
            if (slot >= paths.Length)
                throw new InvalidDataException($"{name} names starpak {slot} of {paths.Length}.");
            return new(paths[slot], offset & ~4095L);
        }
        part.StreamFrom(StreamAt(entry[32..], t.Paths), StreamAt(entry[40..], t.OptionalPaths));
    }

    // streamPaths: how many starpaks of a kind the package can name in the version it is saved in.
    internal void Change(string output, IReadOnlyList<Incoming> incoming, IReadOnlyCollection<ulong> outgoing, int streamPaths)
    {
        Tables t = Load();
        Tables? added = null;
        if (incoming.Count > 0)
        {
            string partPath = Path.Combine(Path.GetTempPath(), "repackage-" + Guid.NewGuid().ToString("N") + ".rpak");
            var part = new PakBuilder();
            foreach (Incoming asset in incoming)
                asset.Package.Lift(asset.Guid, asset.Target, part);
            try
            {
                part.Write(partPath);
                using var written = new FinishedPackage(partPath);
                added = written.Load();
            }
            finally
            {
                File.Delete(partPath);
            }
        }
        var putAt = new Dictionary<ulong, int>();
        for (int index = 0; index < (added?.AssetCount ?? 0); ++index)
            putAt.Add(U64(added!.Entry(index)), index);
        var gone = new HashSet<ulong>(outgoing);
        foreach (ulong guid in gone)
        {
            IndexOf(guid);
            if (putAt.ContainsKey(guid))
                throw new InvalidDataException($"Asset 0x{guid:X16} cannot be put in and taken out at once.");
        }
        for (int index = 0; index < t.AssetCount; ++index)
            if (putAt.TryGetValue(U64(t.Entry(index)), out int at) && !added!.Entry(at)[76..80].SequenceEqual(t.Entry(index)[76..80]))
                throw new InvalidDataException($"{t.Name(index)} cannot be replaced by an asset of type {EntryType(added.Entry(at))}.");

        byte[] payload = (byte[])t.Payload.Clone();
        List<(ulong Start, ulong End)> cuts = Cut(t, payload,
            index => gone.Contains(U64(t.Entry(index))) || putAt.ContainsKey(U64(t.Entry(index))), out HashSet<int> dropped);
        var cutsOf = cuts.ToLookup(cut => (int)(cut.Start >> 32));
        ulong Move(ulong place)
        {
            ulong moved = 0;
            foreach (var cut in cutsOf[(int)(place >> 32)])
                if (cut.Start < place)
                    moved += Math.Min(cut.End, place) - cut.Start;
            return place - moved;
        }

        // Pages: what stays, without the cuts, then the added ones.
        var segments = t.Segments.Select(row => (byte[])row.Clone()).ToList();
        int Segment(uint flags)
        {
            int index = segments.FindIndex(row => U32(row) == flags);
            if (index >= 0)
                return index;
            if (segments.Count == SegmentLimit)
                throw new InvalidDataException($"A package can contain at most {SegmentLimit} segments.");
            segments.Add(new byte[SegmentSize]);
            BinaryPrimitives.WriteUInt32LittleEndian(segments[^1], flags);
            return segments.Count - 1;
        }
        var rows = t.Pages.Select(row => (byte[])row.Clone()).ToList();
        foreach (var page in cutsOf)
        {
            uint left = t.PageLength(page.Key) - (uint)page.Sum(cut => (long)(cut.End - cut.Start));
            if (left == 0)
            {
                // The page number stays. A header page without a header would stop the game, so it becomes a data page.
                left = t.PageAlignment(page.Key);
                if (t.IsHeaderPage(page.Key))
                    BinaryPrimitives.WriteInt32LittleEndian(rows[page.Key], Segment(t.PageFlags(page.Key) | 1));
            }
            BinaryPrimitives.WriteUInt32LittleEndian(rows[page.Key].AsSpan(8), left);
        }
        int firstAdded = rows.Count;
        ulong shift = (ulong)firstAdded << 32;
        for (int page = 0; page < (added?.Pages.Count ?? 0); ++page)
        {
            byte[] row = (byte[])added!.Pages[page].Clone();
            BinaryPrimitives.WriteInt32LittleEndian(row, Segment(added.PageFlags(page)));
            rows.Add(row);
        }
        if (rows.Count > ushort.MaxValue)
            throw new InvalidDataException("A package can contain at most 65,535 pages.");
        if (cuts.Count > 0 || added is not null)
        {
            var sizes = new long[segments.Count];
            foreach (byte[] row in rows)
            {
                int segment = (int)U32(row);
                uint alignment = Math.Max(1, U32(row.AsSpan(4)));
                sizes[segment] = (sizes[segment] + alignment - 1) / alignment * alignment + U32(row.AsSpan(8));
                if (alignment > U32(segments[segment].AsSpan(4)))
                    BinaryPrimitives.WriteUInt32LittleEndian(segments[segment].AsSpan(4), alignment);
            }
            for (int segment = 0; segment < segments.Count; ++segment)
                BinaryPrimitives.WriteInt64LittleEndian(segments[segment].AsSpan(8), sizes[segment]);
        }

        // Pointers.
        var relocations = new List<ulong>(t.Relocations.Length + (added?.Relocations.Length ?? 0));
        for (int index = 0; index < t.Relocations.Length; ++index)
        {
            ulong place = t.Relocations[index];
            if (dropped.Count > 0 && dropped.Contains(ownership!.Find(place)))
                continue;
            relocations.Add(Move(place));
            if (t.Targets[index] != Nowhere)
                WritePlace(payload.AsSpan((int)(t.PageStarts[(int)(place >> 32)] + Offset(place))), Move(t.Targets[index]));
        }
        for (int index = 0; index < (added?.Relocations.Length ?? 0); ++index)
        {
            relocations.Add(added!.Relocations[index] + shift);
            WritePlace(added.At(added.Relocations[index], 8), added.Targets[index] + shift);
        }

        // Assets.
        var paths = t.Paths.ToList();
        var optionalPaths = t.OptionalPaths.ToList();
        void Renumber(Span<byte> field, string[] from, List<string> to)
        {
            long offset = BinaryPrimitives.ReadInt64LittleEndian(field);
            if (offset == -1)
                return;
            string path = from[(int)(offset & 4095)];
            int slot = to.FindIndex(known => known.Equals(path, StringComparison.OrdinalIgnoreCase));
            if (slot < 0)
            {
                if ((slot = to.Count) >= streamPaths)
                    throw new InvalidDataException($"The package can name at most {streamPaths} starpaks of a kind. '{path}' is 1 too many.");
                to.Add(path);
            }
            BinaryPrimitives.WriteInt64LittleEndian(field, offset & ~4095L | (long)slot);
        }
        var entries = new List<byte[]>();
        var uses = new List<ulong>();
        var guids = new List<ulong>(); // what each use names
        void Add(byte[] entry, ReadOnlySpan<ulong> places, Tables from, Func<ulong, ulong> move)
        {
            WritePlace(entry.AsSpan(16), move(ReadPlace(entry.AsSpan(16))));
            if (U32(entry.AsSpan(24)) != uint.MaxValue)
                WritePlace(entry.AsSpan(24), move(ReadPlace(entry.AsSpan(24))));
            BinaryPrimitives.WriteUInt32LittleEndian(entry.AsSpan(56), places.Length == 0 ? 0 : (uint)uses.Count);
            foreach (ulong place in places)
            {
                uses.Add(move(place));
                guids.Add(U64(from.At(place, 8)));
            }
            entries.Add(entry);
        }
        void AddNew(int index)
        {
            byte[] entry = added!.Entry(index).ToArray();
            Renumber(entry.AsSpan(32), added.Paths, paths);
            Renumber(entry.AsSpan(40), added.OptionalPaths, optionalPaths);
            BinaryPrimitives.WriteUInt16LittleEndian(entry.AsSpan(48), checked((ushort)(U16(entry.AsSpan(48)) + firstAdded)));
            Add(entry, added.UsesOf(index), added, place => place + shift);
        }
        for (int index = 0; index < t.AssetCount; ++index)
        {
            ulong guid = U64(t.Entry(index));
            if (gone.Contains(guid))
                continue;
            if (putAt.Remove(guid, out int at))
                AddNew(at);
            else
                Add(t.Entry(index).ToArray(), t.UsesOf(index), t, Move);
        }
        foreach (int index in putAt.Values.Order())
            AddNew(index);

        byte[] dependents = Link(entries, uses, guids, gone);
        byte[] header = (byte[])t.Header.Clone();
        byte[] pathBytes, optionalBytes;
        if (paths.Count == t.Paths.Length && optionalPaths.Count == t.OptionalPaths.Length)
        {
            pathBytes = Read(HeaderSize, U16(header.AsSpan(72)));
            optionalBytes = Read(HeaderSize + pathBytes.Length, U16(header.AsSpan(74)));
        }
        else
            (pathBytes, optionalBytes) = PakBuilder.BuildStreamPaths(paths, optionalPaths);
        long total = HeaderSize + pathBytes.Length + optionalBytes.Length + (long)segments.Count * SegmentSize +
            (long)rows.Count * PageSize + (relocations.Count + (long)uses.Count) * 8 + (long)entries.Count * AssetSize +
            dependents.Length + t.External.Length + rows.Sum(row => (long)U32(row.AsSpan(8)));
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(24), total);
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(48), total);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(72), (ushort)pathBytes.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(74), (ushort)optionalBytes.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(76), (ushort)segments.Count);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(78), (ushort)rows.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(84), relocations.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(88), entries.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(92), uses.Count);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(96), dependents.Length / 4);
        Save(output, target =>
        {
            void Places(List<ulong> places)
            {
                byte[] bytes = new byte[places.Count * 8];
                for (int index = 0; index < places.Count; ++index)
                    WritePlace(bytes.AsSpan(index * 8), places[index]);
                target.Write(bytes);
            }
            foreach (byte[] part in (IEnumerable<byte[]>)[header, pathBytes, optionalBytes, .. segments, .. rows])
                target.Write(part);
            Places(relocations);
            foreach (byte[] entry in entries)
                target.Write(entry);
            Places(uses);
            target.Write(dependents);
            target.Write(t.External);
            for (int page = 0; page < firstAdded; ++page)
            {
                int start = (int)t.PageStarts[page], end = start + (int)t.PageLength(page);
                int left = (int)U32(rows[page].AsSpan(8));
                foreach (var cut in cutsOf[page])
                {
                    int stop = (int)(t.PageStarts[page] + Offset(cut.Start));
                    target.Write(payload, start, stop - start);
                    left -= stop - start;
                    start = stop + (int)(cut.End - cut.Start);
                }
                target.Write(payload, start, end - start);
                target.Write(new byte[left - (end - start)]);
            }
            if (added is not null)
                target.Write(added.Payload);
        });
    }

    // What only the leaving assets reach. Data keeps its alignment; the game copies headers 1 by 1, so theirs has none.
    private List<(ulong Start, ulong End)> Cut(Tables t, byte[] payload, Func<int, bool> leaves, out HashSet<int> dropped)
    {
        var cuts = new List<(ulong Start, ulong End)>();
        dropped = [];
        int[] leaving = Enumerable.Range(0, t.AssetCount).Where(leaves).ToArray();
        if (leaving.Length == 0)
            return cuts;
        Ownership own = FindOwners();
        ulong[] headers = Enumerable.Range(0, t.AssetCount).Select(t.HeaderPlace).Order().ToArray();
        var ranges = new List<(ulong Start, ulong End)>();
        foreach (int asset in leaving)
        {
            ulong header = t.HeaderPlace(asset), page = header >> 32;
            int next = LowerBound(headers, header) + 1;
            cuts.Add((header, next < headers.Length && headers[next] >> 32 == page
                ? headers[next] : page << 32 | t.PageLength((int)page)));
            foreach (int chunk in own.Reached[asset])
            {
                if (own.Owners[chunk] != asset)
                    continue;
                dropped.Add(chunk);
                if (own.Starts[chunk] >> 32 != page && own.Ends[chunk] > own.Starts[chunk])
                    ranges.Add((own.Starts[chunk], own.Ends[chunk]));
            }
        }
        ranges.Sort();
        for (int index = 0; index < ranges.Count;)
        {
            var (start, end) = ranges[index];
            int page = (int)(start >> 32);
            for (++index; index < ranges.Count && ranges[index].Start == end && (int)(end >> 32) == page; ++index)
                end = ranges[index].End;
            uint alignment = t.PageAlignment(page);
            ulong length = Offset(end) == t.PageLength(page) ? end - start : (end - start) / alignment * alignment;
            payload.AsSpan((int)(t.PageStarts[page] + Offset(start)), (int)(end - start)).Clear();
            if (length != 0)
                cuts.Add((end - length, end));
        }
        cuts.Sort();
        return cuts;
    }

    // Who uses whom, how many assets each one waits for, and how many pages have to be there first.
    private static byte[] Link(List<byte[]> entries, List<ulong> uses, List<ulong> guids, HashSet<ulong> gone)
    {
        var index = new Dictionary<ulong, int>();
        for (int asset = 0; asset < entries.Count; ++asset)
            if (!index.TryAdd(U64(entries[asset]), asset))
                throw new InvalidDataException($"The package has asset 0x{U64(entries[asset]):X16} twice.");
        var users = new List<int>?[entries.Count];
        var missing = new SortedDictionary<ulong, List<string>>();
        var providers = new HashSet<int>();
        ushort limit = 0;
        for (int asset = 0; asset < entries.Count; ++asset)
        {
            Span<byte> entry = entries[asset];
            providers.Clear();
            int first = (int)U32(entry[56..]);
            for (int use = 0; use < U16(entry[64..]); ++use)
            {
                ulong guid = guids[first + use];
                if (index.TryGetValue(guid, out int provider))
                {
                    if (provider != asset && providers.Add(provider))
                        (users[provider] ??= []).Add(asset);
                }
                else if (gone.Contains(guid))
                {
                    if (!missing.TryGetValue(guid, out var names))
                        missing.Add(guid, names = []);
                    if (!names.Contains(EntryName(entry)))
                        names.Add(EntryName(entry));
                }
            }
            limit = Math.Max(limit, U16(entry[48..]));
            BinaryPrimitives.WriteUInt16LittleEndian(entry[48..], limit);
            BinaryPrimitives.WriteUInt16LittleEndian(entry[50..], checked((ushort)(providers.Count + 1)));
        }
        if (missing.Count > 0)
            throw new InvalidDataException(string.Join(" ", missing.Select(item =>
                $"Asset 0x{item.Key:X16} is still used by {string.Join(", ", item.Value)}.")));
        var result = new List<byte>();
        for (int asset = 0; asset < entries.Count; ++asset)
        {
            Span<byte> entry = entries[asset];
            BinaryPrimitives.WriteInt32LittleEndian(entry[52..], users[asset] is null ? 0 : result.Count / 4);
            BinaryPrimitives.WriteInt32LittleEndian(entry[60..], users[asset]?.Count ?? 0);
            foreach (int user in users[asset] ?? [])
                result.AddRange(BitConverter.GetBytes(user));
        }
        return [.. result];
    }
}
