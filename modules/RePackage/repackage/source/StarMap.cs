using System.Buffers.Binary;
using System.Numerics;
using System.Text;

public sealed class StarMap
{
    private const int Alignment = 4096;
    private const int MaximumPaths = 2048;
    private const int MapHeaderSize = 32;
    private const int MapRecordSize = 32;
    private const ulong OffsetMask = (1UL << 52) - 1;
    private static readonly UTF8Encoding Utf8 = new(false, true);

    private sealed record Archive(string Reference, bool Optional);
    private readonly record struct Block(Archive Archive, long Offset);
    internal readonly record struct Digest(ulong Low, ulong High);
    private readonly record struct Key(bool Optional, long Size, Digest Hash);
    private readonly record struct CacheEntry(Archive Archive, long Offset, long Size, Digest Hash);
    private sealed record ArchiveIndex(long Length, DateTime WriteTimeUtc, Dictionary<long, long> Entries);
    internal readonly record struct WrittenBlock(long Size, Digest Hash);
    // Blocks: what was written at each offset, when it is known. Without it the file is read.
    internal readonly record struct WrittenArchive(string Reference, string Path, bool Optional,
        IReadOnlyDictionary<long, WrittenBlock>? Blocks = null);
    internal readonly record struct StreamUse(string Reference, bool Optional, long Offset);
    internal readonly record struct Hit(string Reference, long Offset);

    private readonly string directory;
    private readonly Dictionary<Key, List<Block>> blocks = [];
    private readonly List<Archive> paths = [];
    private readonly List<CacheEntry> entries = [];
    private readonly Dictionary<string, ArchiveIndex> archiveIndexes = new(StringComparer.OrdinalIgnoreCase);

    private StarMap(string directory) => this.directory = directory;

    public static StarMap Load(string cachePath, IReadOnlyCollection<string>? filters = null)
    {
        string path = Path.GetFullPath(cachePath);
        var result = new StarMap(Path.GetDirectoryName(path)!);
        using FileStream stream = File.OpenRead(path);
        using var r = new BinaryReader(stream, Utf8, leaveOpen: true);
        if (stream.Length < MapHeaderSize || !r.ReadBytes(4).AsSpan().SequenceEqual("SRMp"u8) ||
            r.ReadUInt16() != 2 || r.ReadUInt16() != 4)
            throw new InvalidDataException("Expected a StarMap version 2.4 file.");
        long paths = r.ReadInt64();
        long records = r.ReadInt64();
        long recordStart = r.ReadInt64();
        if (paths < 0 || paths > MaximumPaths || records < 0 || recordStart < MapHeaderSize ||
            (recordStart & 15) != 0 || recordStart > stream.Length || (stream.Length - recordStart) % MapRecordSize != 0 ||
            records != (stream.Length - recordStart) / MapRecordSize)
            throw new InvalidDataException("StarMap counts or record offset are invalid.");

        var archives = new Archive[(int)paths];
        var included = filters?.Select(NormalizeReference).ToHashSet(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < archives.Length; i++)
        {
            if (stream.Position + 2 > recordStart)
                throw new InvalidDataException("StarMap archive paths are truncated.");
            byte role = r.ReadByte();
            if (role > 1)
                throw new InvalidDataException("StarMap archive role must be 0 or 1.");
            archives[i] = new Archive(NormalizeReference(ReadMapPath(r, recordStart)), role == 1);
            result.paths.Add(archives[i]);
        }
        if (recordStart - stream.Position >= 16 || r.ReadBytes((int)(recordStart - stream.Position)).Any(value => value != 0))
            throw new InvalidDataException("Unexpected bytes between StarMap paths and entries.");

        for (long i = 0; i < records; i++)
        {
            ulong encoded = r.ReadUInt64();
            int index = (int)(encoded >> 52);
            long offset = (long)(encoded & OffsetMask);
            long size = r.ReadInt64();
            Digest digest = new(r.ReadUInt64(), r.ReadUInt64());
            if (index >= archives.Length || !ValidBlock(offset, size, long.MaxValue))
                throw new InvalidDataException($"Invalid StarMap block at index {i}.");
            Archive archive = archives[index];
            result.entries.Add(new CacheEntry(archive, offset, size, digest));
            if (included is { Count: > 0 } && !included.Contains(archive.Reference))
                continue;
            Key key = new(archive.Optional, size, digest);
            if (!result.blocks.TryGetValue(key, out List<Block>? matches))
                result.blocks.Add(key, matches = []);
            matches.Add(new Block(archive, offset));
        }
        return result;
    }

    public static string BuildDirectory(string directory)
    {
        string root = Path.GetFullPath(directory);
        string output = Path.Combine(root, "pc_roots.starmap");
        string temp = Path.Combine(root, $".starmap-{Guid.NewGuid():N}.new");
        WrittenArchive[] archives = Directory.EnumerateFiles(root)
            .Where(p => Path.GetExtension(p).Equals(".starpak", StringComparison.OrdinalIgnoreCase))
            .OrderBy(p => p, StringComparer.OrdinalIgnoreCase).Select(path =>
            {
                string name = Path.GetFileName(path);
                return new WrittenArchive(NormalizeReference($"paks\\Win64\\{name}"), path,
                    name.EndsWith(".opt.starpak", StringComparison.OrdinalIgnoreCase));
            }).ToArray();

        try
        {
            using var indexLock = FileLock.Hold(output);
            WriteCache(temp, [], archives);
            File.Move(temp, output, overwrite: true);
            return output;
        }
        finally
        {
            File.Delete(temp);
        }
    }

    internal static void WriteCache(string path, IReadOnlyList<StarMap> sources, IReadOnlyList<WrittenArchive> written,
        IReadOnlyCollection<string>? replacedNames = null, IEnumerable<StreamUse>? uses = null)
    {
        var archiveIds = new Dictionary<(string Reference, bool Optional), int>();
        var archives = new List<Archive>();
        var replaced = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (replacedNames is not null)
            replaced.UnionWith(replacedNames);
        replaced.UnionWith(written.Select(archive => Leaf(archive.Reference)));

        foreach (StarMap source in sources)
            foreach (Archive candidate in source.paths)
                if (!replaced.Contains(Leaf(candidate.Reference)))
                    AddArchive(candidate);
        if (uses is null)
            foreach (WrittenArchive archive in written)
                AddArchive(new Archive(archive.Reference, archive.Optional));

        List<CacheEntry> newEntries = ReadWrittenEntries(written, uses);
        foreach (CacheEntry entry in newEntries)
            AddArchive(entry.Archive);
        if (archives.Count > MaximumPaths)
            throw new InvalidDataException($"A StarMap can contain at most {MaximumPaths} archive paths.");

        using var stream = new OutputFile(path);
        using var writer = new BinaryWriter(stream, Utf8, leaveOpen: true);
        writer.Write("SRMp"u8);
        writer.Write((ushort)2);
        writer.Write((ushort)4);
        writer.Write((long)archives.Count);
        writer.Write(0L);
        writer.Write(0L);
        foreach (Archive archive in archives)
        {
            writer.Write(archive.Optional);
            writer.Write(Utf8.GetBytes(archive.Reference + '\0'));
        }
        while ((stream.Position & 15) != 0)
            writer.Write((byte)0);
        long entriesOffset = stream.Position;

        var serialized = new HashSet<(int Index, long Offset)>();
        foreach (StarMap source in sources)
            foreach (CacheEntry entry in source.entries)
                if (!replaced.Contains(Leaf(entry.Archive.Reference)))
                    AddBlock(entry);

        foreach (CacheEntry entry in newEntries)
            AddBlock(entry);

        stream.Position = 16;
        writer.Write((long)serialized.Count);
        writer.Write(entriesOffset);
        writer.Flush();
        stream.Flush(flushToDisk: true);

        void AddArchive(Archive archive)
        {
            if (archiveIds.TryAdd((archive.Reference.ToUpperInvariant(), archive.Optional), archives.Count))
                archives.Add(archive);
        }

        void AddBlock(CacheEntry entry)
        {
            int index = archiveIds[(entry.Archive.Reference.ToUpperInvariant(), entry.Archive.Optional)];
            if (!serialized.Add((index, entry.Offset)))
                return;
            writer.Write(((ulong)index << 52) | (ulong)entry.Offset);
            writer.Write(entry.Size);
            writer.Write(entry.Hash.Low);
            writer.Write(entry.Hash.High);
        }
    }

    private static List<CacheEntry> ReadWrittenEntries(IReadOnlyList<WrittenArchive> written, IEnumerable<StreamUse>? uses)
    {
        var all = new List<CacheEntry>();
        foreach (var group in written.GroupBy(archive => archive.Path, StringComparer.OrdinalIgnoreCase))
        {
            Archive[] routeAliases = group.Select(archive => new Archive(archive.Reference, archive.Optional)).Distinct().ToArray();
            // Windows lets only 1 read at a time use a handle that was not opened for side by side reads.
            using var archive = new FileStream(group.Key, FileMode.Open, FileAccess.Read, FileShare.Read, 4096, FileOptions.Asynchronous);
            KeyValuePair<long, long>[] entries = ReadArchiveIndex(archive).OrderBy(pair => pair.Key).ToArray();
            var digests = new Digest[entries.Length];
            var known = new Dictionary<long, WrittenBlock>();
            foreach (var blocks in group.Select(written => written.Blocks).OfType<IReadOnlyDictionary<long, WrittenBlock>>())
                foreach (var (offset, block) in blocks)
                    known[offset] = block;
            SharedCores.For(entries.Length, () => new byte[128 * 1024], (index, buffer) =>
            {
                digests[index] = known.TryGetValue(entries[index].Key, out WrittenBlock block) && block.Size == entries[index].Value
                    ? block.Hash : HashBlock(archive.SafeFileHandle, entries[index].Key, entries[index].Value, buffer);
            });
            for (int index = 0; index < entries.Length; index++)
                foreach (Archive reference in routeAliases)
                    all.Add(new CacheEntry(reference, entries[index].Key, entries[index].Value, digests[index]));
        }
        if (uses is null)
            return all;

        var remaining = all.ToDictionary(entry => AsUse(entry.Archive.Reference, entry.Archive.Optional, entry.Offset));
        var ordered = new List<CacheEntry>(all.Count);
        foreach (StreamUse use in uses)
            if (remaining.Remove(AsUse(use.Reference, use.Optional, use.Offset), out CacheEntry entry))
                ordered.Add(entry);
        foreach (CacheEntry entry in all)
            if (remaining.Remove(AsUse(entry.Archive.Reference, entry.Archive.Optional, entry.Offset)))
                ordered.Add(entry);
        return ordered;

        static StreamUse AsUse(string reference, bool isOptional, long offset) =>
            new(reference.ToUpperInvariant(), isOptional, offset);
    }

    internal static IEnumerable<StreamUse> ReadPackageUses(string package)
    {
        using FileStream stream = File.OpenRead(package);
        using var reader = new BinaryReader(stream, Utf8, leaveOpen: true);
        byte[] bytes = reader.ReadBytes(88);
        if (bytes.Length != 88 || !bytes.AsSpan(0, 4).SequenceEqual("RPak"u8))
            throw new InvalidDataException("Invalid RPak staging header.");
        bool singleStream = BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(4)) == 7;
        if (!singleStream)
            bytes = [.. bytes, .. reader.ReadBytes(40)];
        int mandatoryLength = BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(singleStream ? 56 : 72));
        int optionalLength = singleStream ? 0 : BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(74));
        string[] mandatory = Names(mandatoryLength);
        string[] optional = Names(optionalLength);
        int counts = singleStream ? 64 : 84;
        int segments = BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(singleStream ? 58 : 76));
        int pages = BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(singleStream ? 60 : 78));
        int pointers = BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(counts));
        int assets = BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(counts + 4));
        long start = stream.Position + 16L * segments + 12L * pages + 8L * pointers;
        int descriptorSize = singleStream ? 72 : 80;
        if (assets < 0 || pointers < 0 || start + (long)assets * descriptorSize > stream.Length)
            throw new InvalidDataException("Invalid RPak asset table range while generating StarMap.");
        for (int i = 0; i < assets; i++)
        {
            stream.Position = start + (long)descriptorSize * i + 32;
            long first = reader.ReadInt64();
            long second = singleStream ? -1 : reader.ReadInt64();
            if (first != -1)
                yield return ToUse(first, mandatory, false);
            if (second != -1)
                yield return ToUse(second, optional, true);
        }

        string[] Names(int length) => Utf8.GetString(reader.ReadBytes(length))
            .Split('\0', StringSplitOptions.RemoveEmptyEntries);

        static StreamUse ToUse(long encoded, string[] paths, bool optional)
        {
            int slot = (int)(encoded & (Alignment - 1));
            if (encoded < Alignment || slot >= paths.Length)
                throw new InvalidDataException("Invalid RPak stream offset while generating StarMap.");
            return new StreamUse(paths[slot], optional, encoded & -Alignment);
        }
    }

    private static string Leaf(string reference) => reference[(reference.LastIndexOf('\\') + 1)..];

    internal Hit? Find(byte[] payload, Digest digest, bool optional, Func<string, bool> canUse)
    {
        long paddedLength = Align(payload.Length);
        if (!blocks.TryGetValue(new Key(optional, paddedLength, digest), out List<Block>? matches))
            return null;
        foreach (Block candidate in matches)
        {
            if (canUse(candidate.Archive.Reference) && MatchesArchive(candidate, payload, paddedLength))
                return new Hit(candidate.Archive.Reference, candidate.Offset);
        }
        return null;
    }

    private bool MatchesArchive(Block candidate, byte[] payload, long paddedLength)
    {
        string[] route = candidate.Archive.Reference.Split('\\');
        string rooted = Path.Combine(directory, Path.Combine(route));
        string local = Path.Combine(directory, route[^1]);
        string path = File.Exists(rooted) ? rooted : local;
        try
        {
            using FileStream archive = File.OpenRead(path);
            DateTime stamp = File.GetLastWriteTimeUtc(path);
            if (!archiveIndexes.TryGetValue(path, out ArchiveIndex? index) || index.Length != archive.Length ||
                index.WriteTimeUtc != stamp)
            {
                index = new ArchiveIndex(archive.Length, stamp, ReadArchiveIndex(archive));
                archiveIndexes[path] = index;
            }
            if (!index.Entries.TryGetValue(candidate.Offset, out long storedSize) || storedSize != paddedLength)
                return false;
            archive.Position = candidate.Offset;
            Span<byte> chunk = stackalloc byte[Alignment];
            for (long position = 0; position < paddedLength; position += chunk.Length)
            {
                archive.ReadExactly(chunk);
                int compared = (int)Math.Clamp(payload.Length - position, 0, chunk.Length);
                if (!chunk[..compared].SequenceEqual(payload.AsSpan((int)Math.Min(payload.Length, position), compared)) ||
                    chunk[compared..].ContainsAnyExcept((byte)0))
                    return false;
            }
            return true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            return false;
        }
    }

    internal static string NormalizeReference(string value)
    {
        string[] components = value.Replace('/', '\\').Split('\\');
        foreach (string component in components)
        {
            if (string.IsNullOrEmpty(component) || component is "." or ".." ||
                component.EndsWith(' ') || component.EndsWith('.') ||
                component.Any(c => char.IsControl(c) || "<>:\"|?*".Contains(c)))
                throw new InvalidDataException($"Invalid game-relative streaming archive path '{value}'.");
        }
        if (!components[^1].EndsWith(".starpak", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException($"Streaming archive path '{value}' must end in .starpak.");
        return string.Join('\\', components);
    }

    private static string ReadMapPath(BinaryReader reader, long limit)
    {
        using var path = new MemoryStream();
        while (reader.BaseStream.Position < limit && path.Length < short.MaxValue)
        {
            byte b = reader.ReadByte();
            if (b == 0)
                return Utf8.GetString(path.GetBuffer().AsSpan(0, (int)path.Length));
            path.WriteByte(b);
        }
        throw new InvalidDataException("StarMap archive path is too long or unterminated.");
    }

    private static Dictionary<long, long> ReadArchiveIndex(FileStream stream)
    {
        using var reader = new BinaryReader(stream, Utf8, leaveOpen: true);
        if (stream.Length < Alignment + 8 || !reader.ReadBytes(8).AsSpan().SequenceEqual("SRPk\u0001\0\0\0"u8))
            throw new InvalidDataException($"Invalid STARPAK header in '{stream.Name}'.");
        stream.Position = stream.Length - 8;
        long count = reader.ReadInt64();
        if (count < 0 || count > (stream.Length - Alignment - 8) / 16 || count > int.MaxValue)
            throw new InvalidDataException($"Invalid STARPAK footer count in '{stream.Name}'.");
        long footer = stream.Length - 8 - count * 16;
        if ((footer & (Alignment - 1)) != 0 || count > (footer - Alignment) / Alignment)
            throw new InvalidDataException($"Invalid STARPAK footer offset in '{stream.Name}'.");
        stream.Position = footer;
        var result = new Dictionary<long, long>((int)count);
        for (long i = 0; i < count; i++)
        {
            long offset = reader.ReadInt64();
            long size = reader.ReadInt64();
            if (!ValidBlock(offset, size, footer) || !result.TryAdd(offset, size))
                throw new InvalidDataException($"Invalid STARPAK block {i} in '{stream.Name}'.");
        }
        long previous = Alignment;
        foreach (var (offset, size) in result.OrderBy(pair => pair.Key))
        {
            if (offset < previous)
                throw new InvalidDataException($"Overlapping STARPAK blocks in '{stream.Name}'.");
            previous = offset + size;
        }
        return result;
    }

    private static bool ValidBlock(long offset, long size, long limit) => offset >= Alignment && (ulong)offset <= OffsetMask &&
        size >= Alignment && offset <= limit && size <= limit - offset && (offset & (Alignment - 1)) == 0 &&
        (size & (Alignment - 1)) == 0;

    private static long Align(int size) => ((long)size + Alignment - 1) & -Alignment;

    private static Digest HashBlock(Microsoft.Win32.SafeHandles.SafeFileHandle archive, long offset, long count, Span<byte> buffer)
    {
        var hash = new Murmur128();
        for (long remaining = count; remaining > 0;)
        {
            Span<byte> chunk = buffer[..(int)Math.Min(remaining, buffer.Length)];
            for (int filled = 0; filled < chunk.Length;)
            {
                int read = RandomAccess.Read(archive, chunk[filled..], offset + count - remaining + filled);
                if (read == 0)
                    throw new EndOfStreamException("A STARPAK ends inside one of its blocks.");
                filled += read;
            }
            hash.Add(chunk);
            remaining -= chunk.Length;
        }
        return hash.Finish((ulong)count);
    }

    // As it lies in a STARPAK: filled up with zeros to the next 4 KiB.
    internal static Digest HashPayload(ReadOnlySpan<byte> payload)
    {
        long paddedLength = Align(payload.Length);
        int alignedLength = payload.Length & ~15;
        var hash = new Murmur128();
        hash.Add(payload[..alignedLength]);
        Span<byte> padding = stackalloc byte[Alignment];
        int remainder = (int)(paddedLength - alignedLength);
        padding[..remainder].Clear();
        payload[alignedLength..].CopyTo(padding);
        hash.Add(padding[..remainder]);
        return hash.Finish((ulong)paddedLength);
    }

    // MurmurHash3 x64 128 over complete blocks. STARPAK entries always end on a 4 KiB boundary.
    private struct Murmur128()
    {
        private ulong first = 0x165DCA75;
        private ulong second = 0x165DCA75;
        private const ulong LowMultiplier = 0x87C37B91114253D5;
        private const ulong HighMultiplier = 0x4CF5AD432745937F;

        internal void Add(ReadOnlySpan<byte> bytes)
        {
            for (int i = 0; i < bytes.Length; i += 16)
            {
                ulong low = BinaryPrimitives.ReadUInt64LittleEndian(bytes[i..]);
                ulong high = BinaryPrimitives.ReadUInt64LittleEndian(bytes[(i + 8)..]);
                first ^= BitOperations.RotateLeft(low * LowMultiplier, 31) * HighMultiplier;
                first = (BitOperations.RotateLeft(first, 27) + second) * 5 + 0x52DCE729;
                second ^= BitOperations.RotateLeft(high * HighMultiplier, 33) * LowMultiplier;
                second = (BitOperations.RotateLeft(second, 31) + first) * 5 + 0x38495AB5;
            }
        }

        internal readonly Digest Finish(ulong length)
        {
            ulong low = (first ^ length) + (second ^ length);
            ulong high = (second ^ length) + low;
            ulong highBits = Avalanche(high);
            low = Avalanche(low) + highBits;
            return new Digest(low, low + highBits);
        }

        private static ulong Avalanche(ulong word)
        {
            word = (word ^ (word >> 33)) * 0xFF51AFD7ED558CCD;
            word = (word ^ (word >> 33)) * 0xC4CEB9FE1A85EC53;
            return word ^ (word >> 33);
        }
    }
}
