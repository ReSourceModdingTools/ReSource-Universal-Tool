using System.Buffers.Binary;
using System.Text;

// The clip lists of a finished package. Puts them in the engine's order (SequenceOrder) without the sources the
// package was built from: only the lists and the transitions change, so every name, GUID and stream stays.
internal static class PackageClips
{
    private const int HeaderSize = 128;
    private const int AssetSize = 80;
    private const int StudioLength = 80;

    // Where the header of a type names its studio data, its own name, the clip count and the clip list.
    private readonly record struct Layout(int Version, int Size, int Name, int Count, int List);
    private static readonly Dictionary<string, Layout> Layouts = new()
    {
        ["arig"] = new(4, 40, 8, 20, 24),
        ["mdl_"] = new(10, 120, 16, 100, 104)
    };

    private readonly record struct Asset(ulong Guid, string Type, int Version, int HeaderLength, long Header);
    private readonly record struct Edit(long Offset, byte[] Bytes);

    // Returns whether every list was in order. Writes the package with ordered lists to output when one was not.
    internal static bool Sort(string package, string? output, IReadOnlyList<string> namePackages, TextWriter log)
    {
        if (output is not null && File.Exists(output))
            throw new InvalidDataException($"{output} exists already.");
        using var source = new Package(package);
        var names = new Dictionary<ulong, string>();
        source.AddClipNames(names);
        foreach (string other in namePackages)
        {
            using var reader = new Package(other);
            reader.AddClipNames(names);
        }

        var edits = new List<Edit>();
        int lists = 0, wrong = 0;
        foreach (Asset asset in source.Assets)
        {
            if (!Layouts.TryGetValue(asset.Type, out Layout layout) || asset.Version != layout.Version || asset.HeaderLength != layout.Size)
                continue;
            byte[] header = source.Read(asset.Header, layout.Size);
            int count = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(layout.Count));
            if (count == 0)
                continue;
            string label = source.Text(source.Target(header.AsSpan(layout.Name)));
            long listAt = source.Target(header.AsSpan(layout.List));
            byte[] list = source.Read(listAt, checked(count * 8));
            var guids = new ulong[count];
            for (int index = 0; index < count; ++index)
                guids[index] = BinaryPrimitives.ReadUInt64LittleEndian(list.AsSpan(index * 8));
            ulong[] unknown = guids.Where(guid => !names.ContainsKey(guid)).ToArray();
            if (unknown.Length > 0)
                throw new InvalidDataException($"{label}: clip 0x{unknown[0]:X16} (1 of {unknown.Length}) is in another " +
                    "package. Name that package with --names.");

            long studioAt = source.Target(header);
            byte[] start = source.Read(studioAt, StudioLength + 4);
            if (!start.AsSpan(0, 4).SequenceEqual("IDST"u8))
                throw new InvalidDataException($"{label}: studio data is not where the package says.");
            byte[] studio = source.Read(studioAt, BinaryPrimitives.ReadInt32LittleEndian(start.AsSpan(StudioLength)));
            byte[] before = (byte[])studio.Clone();
            ulong[] sorted = SequenceOrder.Sort(label, guids.Select(guid => (string?)names[guid]).ToArray(), guids, studio);
            ++lists;
            if (sorted.AsSpan().SequenceEqual(guids))
                continue;
            ++wrong;
            log.WriteLine($"out of order: {label} ({count} clips)");
            for (int index = 0; index < count; ++index)
                BinaryPrimitives.WriteUInt64LittleEndian(list.AsSpan(index * 8), sorted[index]);
            edits.Add(new(listAt, list));
            if (!studio.AsSpan().SequenceEqual(before))
                edits.Add(new(studioAt, studio));
        }
        log.WriteLine($"{lists} clip lists, {wrong} out of order.");
        if (wrong > 0 && output is not null)
            source.Write(output, edits);
        return wrong == 0;
    }

    // Reads an RPak v8. A compressed one is read, and written again, through PakCompression.
    private sealed class Package : IDisposable
    {
        private readonly FileStream stream;
        private readonly string? expanded;
        private readonly long[] pages;
        internal List<Asset> Assets { get; } = [];

        internal Package(string path)
        {
            using (var probe = File.OpenRead(path))
            {
                byte[] leading = new byte[8];
                probe.ReadExactly(leading);
                if (!leading.AsSpan(0, 4).SequenceEqual("RPak"u8) || BinaryPrimitives.ReadUInt16LittleEndian(leading.AsSpan(4)) != 8)
                    throw new InvalidDataException($"{path}: an RPak v8 is required.");
                if ((leading[7] & 0x80) != 0)
                    expanded = Path.Combine(Path.GetTempPath(), "repackage-" + Guid.NewGuid().ToString("N") + ".rpak");
                else if ((leading[7] & 0x03) != 0)
                    throw new InvalidDataException($"{path}: this compression is not supported.");
            }
            FileStream? opened = null;
            try
            {
                if (expanded is not null)
                {
                    File.Copy(path, expanded);
                    PakCompression.Rewrite(expanded, false);
                }
                opened = new FileStream(expanded ?? path, FileMode.Open, FileAccess.Read, FileShare.Read);
                stream = opened;
                pages = ReadTables(path);
            }
            catch
            {
                opened?.Dispose();
                Discard();
                throw;
            }
        }

        private long[] ReadTables(string path)
        {
            byte[] header = Read(0, HeaderSize);
            int U16(int offset) => BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(offset));
            if (U16(80) != 0)
                throw new InvalidDataException($"{path}: a patch package holds only parts of its assets.");
            long cursor = HeaderSize + U16(72) + U16(74) + 16L * U16(76);
            int pageCount = U16(78);
            int relocations = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(84));
            int assets = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(88));
            byte[] table = Read(cursor, pageCount * 12);
            cursor += table.Length + 8L * relocations;
            var starts = new long[pageCount];
            long end = stream.Length;
            for (int page = pageCount - 1; page >= 0; --page)
                starts[page] = end -= BinaryPrimitives.ReadUInt32LittleEndian(table.AsSpan(page * 12 + 8));
            if (end < cursor + (long)AssetSize * assets)
                throw new InvalidDataException($"{path}: the pages do not fit the package.");

            byte[] entries = Read(cursor, checked(AssetSize * assets));
            for (int index = 0; index < assets; ++index)
            {
                var entry = entries.AsSpan(index * AssetSize, AssetSize);
                Assets.Add(new(BinaryPrimitives.ReadUInt64LittleEndian(entry), Encoding.ASCII.GetString(entry[76..80]).TrimEnd('\0'),
                    entry[72], BinaryPrimitives.ReadInt32LittleEndian(entry[68..]), Locate(starts, entry[16..])));
            }
            return starts;
        }

        private static long Locate(long[] starts, ReadOnlySpan<byte> pointer)
        {
            uint page = BinaryPrimitives.ReadUInt32LittleEndian(pointer);
            if (page >= starts.Length)
                throw new InvalidDataException($"The package names page {page} of {starts.Length}.");
            return starts[page] + BinaryPrimitives.ReadUInt32LittleEndian(pointer[4..]);
        }

        internal long Target(ReadOnlySpan<byte> pointer) => Locate(pages, pointer);

        internal byte[] Read(long offset, int count)
        {
            if (count < 0 || offset < 0 || offset > stream.Length - count)
                throw new InvalidDataException("The package names data outside the file.");
            byte[] bytes = new byte[count];
            stream.Position = offset;
            stream.ReadExactly(bytes);
            return bytes;
        }

        internal string Text(long offset)
        {
            var bytes = new List<byte>();
            stream.Position = offset;
            for (int value; (value = stream.ReadByte()) > 0;)
                bytes.Add((byte)value);
            return Encoding.UTF8.GetString(bytes.ToArray());
        }

        internal void AddClipNames(Dictionary<ulong, string> names)
        {
            foreach (Asset asset in Assets)
                if (asset.Type == "aseq")
                    names.TryAdd(asset.Guid, Text(Target(Read(asset.Header + 8, 8))));
        }

        internal void Write(string output, List<Edit> edits)
        {
            string path = Path.GetFullPath(output);
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            string temporary = path + ".repackage-" + Guid.NewGuid().ToString("N") + ".new";
            try
            {
                using (var target = new FileStream(temporary, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None))
                {
                    stream.Position = 0;
                    stream.CopyTo(target);
                    foreach (Edit edit in edits)
                    {
                        target.Position = edit.Offset;
                        target.Write(edit.Bytes);
                    }
                    target.Flush(true);
                }
                if (expanded is not null)
                    PakCompression.Rewrite(temporary, true);
                File.Move(temporary, path);
            }
            finally
            {
                if (File.Exists(temporary))
                    File.Delete(temporary);
            }
        }

        private void Discard()
        {
            if (expanded is not null && File.Exists(expanded))
                File.Delete(expanded);
        }

        public void Dispose()
        {
            stream.Dispose();
            Discard();
        }
    }
}
