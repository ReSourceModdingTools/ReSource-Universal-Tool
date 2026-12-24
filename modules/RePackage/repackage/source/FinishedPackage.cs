using System.Buffers.Binary;
using System.Text;

// Reads an RPak v8. A compressed one is read, and written again, through PakCompression.
internal sealed class FinishedPackage : IDisposable
{
    private const int HeaderSize = 128;
    private const int AssetSize = 80;
    private const int SegmentSize = 16;
    private const int PageSize = 12;
    private const int SegmentLimit = 20;

    // Entry is the place of the asset in the asset table; Header is where its header lies in the file.
    internal readonly record struct Asset(ulong Guid, string Type, int Version, int HeaderLength, long Header, int Entry);
    internal readonly record struct Edit(long Offset, byte[] Bytes);
    // Data for a page of its own. The pointer field at Field of the asset's header will name it.
    internal readonly record struct Addition(Asset Owner, int Field, uint Flags, uint Alignment, byte[] Bytes);

    private readonly FileStream stream;
    private readonly string? expanded;
    private readonly long[] pages;
    internal List<Asset> Assets { get; } = [];

    internal FinishedPackage(string path)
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
                entry[72], BinaryPrimitives.ReadInt32LittleEndian(entry[68..]), Locate(starts, entry[16..]), index));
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

    internal void Write(string output, List<Edit> edits) => Save(output, target =>
    {
        stream.Position = 0;
        stream.CopyTo(target);
        foreach (Edit edit in edits)
        {
            target.Position = edit.Offset;
            target.Write(edit.Bytes);
        }
    });

    // Adds pages behind the last one. What the package holds keeps its page and offset, so no other pointer changes.
    internal void Write(string output, List<Edit> edits, List<Addition> additions)
    {
        byte[] header = Read(0, HeaderSize);
        int U16(int offset) => BinaryPrimitives.ReadUInt16LittleEndian(header.AsSpan(offset));
        int segmentCount = U16(76), pageCount = U16(78);
        int relocationCount = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(84));
        int assetCount = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(88));
        long cursor = HeaderSize;
        byte[] Next(int count)
        {
            byte[] bytes = Read(cursor, count);
            cursor += count;
            return bytes;
        }
        byte[] paths = Next(U16(72) + U16(74));
        var segments = Next(segmentCount * SegmentSize).Chunk(SegmentSize).ToList();
        var pageTable = Next(pageCount * PageSize).Chunk(PageSize).ToList();
        var relocations = Next(checked(relocationCount * 8)).Chunk(8).ToList();
        byte[] entries = Next(checked(assetCount * AssetSize));
        long payload = pages.Length == 0 ? stream.Length : pages[0];
        byte[] links = Next(checked((int)(payload - cursor)));

        edits = [.. edits];
        var needed = new int[assetCount];
        foreach (Addition addition in additions)
        {
            int segment = segments.FindIndex(row => BinaryPrimitives.ReadUInt32LittleEndian(row) == addition.Flags);
            if (segment < 0)
            {
                if (segments.Count == SegmentLimit)
                    throw new InvalidDataException($"A package can contain at most {SegmentLimit} segments.");
                segment = segments.Count;
                segments.Add(new byte[SegmentSize]);
                BinaryPrimitives.WriteUInt32LittleEndian(segments[segment], addition.Flags);
            }
            byte[] row = segments[segment];
            uint alignment = Math.Max(BinaryPrimitives.ReadUInt32LittleEndian(row.AsSpan(4)), addition.Alignment);
            long size = BinaryPrimitives.ReadInt64LittleEndian(row.AsSpan(8));
            size = (size + addition.Alignment - 1) / addition.Alignment * addition.Alignment + addition.Bytes.Length;
            BinaryPrimitives.WriteUInt32LittleEndian(row.AsSpan(4), alignment);
            BinaryPrimitives.WriteInt64LittleEndian(row.AsSpan(8), size);

            int page = pageTable.Count;
            var pageRow = new byte[PageSize];
            BinaryPrimitives.WriteInt32LittleEndian(pageRow, segment);
            BinaryPrimitives.WriteUInt32LittleEndian(pageRow.AsSpan(4), addition.Alignment);
            BinaryPrimitives.WriteInt32LittleEndian(pageRow.AsSpan(8), addition.Bytes.Length);
            pageTable.Add(pageRow);

            byte[] field = entries.AsSpan(addition.Owner.Entry * AssetSize + 16, 8).ToArray();
            BinaryPrimitives.WriteUInt32LittleEndian(field.AsSpan(4),
                BinaryPrimitives.ReadUInt32LittleEndian(field.AsSpan(4)) + (uint)addition.Field);
            relocations.Add(field);
            var pointer = new byte[8];
            BinaryPrimitives.WriteInt32LittleEndian(pointer, page);
            edits.Add(new(addition.Owner.Header + addition.Field, pointer));
            needed[addition.Owner.Entry] = page + 1;
        }
        relocations = relocations.OrderBy(row => BinaryPrimitives.ReadUInt32LittleEndian(row))
            .ThenBy(row => BinaryPrimitives.ReadUInt32LittleEndian(row.AsSpan(4))).ToList();
        // An asset is loaded once the pages up to its limit are there, and never before the asset in front of it.
        int limit = 0;
        for (int index = 0; index < assetCount; ++index)
        {
            var entry = entries.AsSpan(index * AssetSize + 48, 2);
            limit = Math.Max(limit, needed[index]);
            if (limit > BinaryPrimitives.ReadUInt16LittleEndian(entry))
                BinaryPrimitives.WriteUInt16LittleEndian(entry, checked((ushort)limit));
        }

        long total = HeaderSize + paths.Length + (long)segments.Count * SegmentSize + (long)pageTable.Count * PageSize +
            (long)relocations.Count * 8 + entries.Length + links.Length + (stream.Length - payload) +
            additions.Sum(addition => (long)addition.Bytes.Length);
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(24), total);
        BinaryPrimitives.WriteInt64LittleEndian(header.AsSpan(48), total);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(76), (ushort)segments.Count);
        BinaryPrimitives.WriteUInt16LittleEndian(header.AsSpan(78), checked((ushort)pageTable.Count));
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(84), relocations.Count);
        Save(output, target =>
        {
            foreach (byte[] part in (byte[][])[header, paths, .. segments, .. pageTable, .. relocations, entries, links])
                target.Write(part);
            long moved = target.Position - payload;
            stream.Position = payload;
            stream.CopyTo(target);
            foreach (Addition addition in additions)
                target.Write(addition.Bytes);
            foreach (Edit edit in edits)
            {
                target.Position = edit.Offset + moved;
                target.Write(edit.Bytes);
            }
        });
    }

    private void Save(string output, Action<FileStream> write)
    {
        string path = Path.GetFullPath(output);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        string temporary = path + ".repackage-" + Guid.NewGuid().ToString("N") + ".new";
        try
        {
            using (var target = new FileStream(temporary, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None))
            {
                write(target);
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
