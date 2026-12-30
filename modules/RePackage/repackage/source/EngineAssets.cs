using System.Buffers.Binary;
using System.Text;
using System.Text.Json;

// Registered types with small fixed headers: wrap v1, hsys v5 (Titanfall 2: v2) and subt v0. RSON v1 is in RsonAssets.cs.
internal static class EngineAssets
{
    private const uint ResidentData = 1;
    private static readonly UTF8Encoding Utf8 = new(false, true);

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        switch (input.Type)
        {
            case "wrap":
                EncodeWrap(input, builder);
                break;
            case "hsys":
                EncodeHighlights(input, builder);
                break;
            case "subt":
                EncodeSubtitles(input, builder);
                break;
            default:
                throw new InvalidDataException($"Unsupported engine asset type '{input.Type}'.");
        }
    }

    // A wrapped file is found by the hash of its complete game path, so the entry path is the source path.
    private static void EncodeWrap(AssetInput input, PakBuilder builder)
    {
        byte[] file = input.Read(input.Path);
        if (file.Length == 0)
            throw new InvalidDataException("A wrapped file cannot be empty.");
        byte[] header = new byte[16];
        BinaryPrimitives.WriteUInt32LittleEndian(header, (uint)file.Length);
        // The engine hands the bytes to text parsers as a C string: the size excludes the terminator.
        byte[] data = new byte[file.Length + 1L];
        file.CopyTo(data, 0);
        ushort head = builder.AddPage(header, alignment: 16);
        ushort body = builder.AddPage(data, ResidentData, 16);
        builder.Relocate(new(head, 8), new(body, 0));
        builder.AddAsset(input.Guid, "wrap", 1, new(head, 0), (uint)header.Length);
    }

    private static void EncodeHighlights(AssetInput input, PakBuilder builder)
    {
        using JsonDocument document = JsonDocument.Parse(input.Read(Path.ChangeExtension(input.Path, ".json")));
        JsonElement root = document.RootElement;
        if (root.RequiredString("_type") != "hsys")
            throw new InvalidDataException("Expected a highlight slot table (_type hsys).");
        // v2: 2 materials (static and skinned geometry) and 6 shaders. v5: 10 materials, the same for extra bone weights, 6 shaders.
        (uint native, int count) = input.Version == 7 ? (2u, 8) : (5u, 26);
        if (root.TryGetProperty("version", out JsonElement version) && version.GetUInt32() != native)
            throw new InvalidDataException($"Highlight table version {version} cannot be written; the engine reads version {native}.");
        JsonElement slots = root.GetProperty("slots");
        if (slots.GetArrayLength() != count)
            throw new InvalidDataException($"A highlight table has exactly {count} slots; found {slots.GetArrayLength()}.");
        ushort page = builder.AddPage(new byte[count * 8]);
        uint offset = 0;
        foreach (JsonElement slot in slots.EnumerateArray())
        {
            bool empty = slot.ValueKind == JsonValueKind.Null ||
                slot.ValueKind == JsonValueKind.String && slot.GetString()!.Length == 0;
            ulong guid = empty ? 0 : input.Reference(slot);
            if (guid != 0)
                builder.Reference(new(page, offset), guid);
            offset += 8;
        }
        builder.AddAsset(input.Guid, "hsys", native, new(page, 0), (uint)count * 8);
    }

    private static void EncodeSubtitles(AssetInput input, PakBuilder builder)
    {
        string path = Path.ChangeExtension(input.Path, ".csv");
        var csv = new DataTable.CsvReader(Utf8.GetString(StripMark(input.Read(path))));
        IReadOnlyList<string> heading = csv.ReadRecord(2);
        bool tokens = heading is ["token", "subtitle"];
        if (!tokens && heading is not ["hash", "subtitle"])
            throw new InvalidDataException("A subtitle CSV needs the columns hash,subtitle or token,subtitle.");
        var entries = new List<(uint Hash, uint Text)>();
        var hashes = new HashSet<uint>();
        var offsets = new Dictionary<string, uint>(StringComparer.Ordinal);
        using var strings = new MemoryStream();
        while (!csv.AtEnd)
        {
            IReadOnlyList<string> record = csv.ReadRecord(2);
            if (record.Count == 1 && record[0].Length == 0)
                continue;
            string row = $"Subtitle {entries.Count + 1}";
            if (record.Count != 2)
                throw new InvalidDataException($"{row} needs 2 columns.");
            uint hash;
            if (tokens)
                hash = (uint)AssetGuid.Hash(record[0]);
            else if (record[0].Length != 8 || !uint.TryParse(record[0], System.Globalization.NumberStyles.AllowHexSpecifier,
                System.Globalization.CultureInfo.InvariantCulture, out hash))
                throw new InvalidDataException($"{row} has the invalid hash '{record[0]}'; use 8 hexadecimal digits.");
            if (hash == 0)
                throw new InvalidDataException($"{row} ('{record[0]}') has hash 0, which marks an empty slot.");
            if (!hashes.Add(hash))
                throw new InvalidDataException($"{row} ('{record[0]}') repeats hash {hash:x8}.");
            if (record[1].Contains('\0'))
                throw new InvalidDataException($"{row} contains a NUL character.");
            if (!offsets.TryGetValue(record[1], out uint text))
            {
                text = checked((uint)strings.Length);
                offsets.Add(record[1], text);
                strings.Write(Utf8.GetBytes(record[1]));
                strings.WriteByte(0);
            }
            entries.Add((hash, text));
        }
        if (entries.Count == 0)
            throw new InvalidDataException("A subtitle table needs at least 1 row.");

        uint slotCount = SubtitleSlots(entries.Count);
        byte[] slots = new byte[checked((int)(slotCount * 8L))];
        foreach (var (hash, text) in entries)
        {
            uint slot = hash % slotCount;
            while (BinaryPrimitives.ReadUInt32LittleEndian(slots.AsSpan((int)slot * 8)) != 0)
                slot = slot + 1 == slotCount ? 0 : slot + 1;
            BinaryPrimitives.WriteUInt32LittleEndian(slots.AsSpan((int)slot * 8), hash);
            BinaryPrimitives.WriteUInt32LittleEndian(slots.AsSpan((int)slot * 8 + 4), text);
        }
        byte[] header = new byte[24];
        BinaryPrimitives.WriteUInt32LittleEndian(header, (uint)entries.Count);
        BinaryPrimitives.WriteUInt32LittleEndian(header.AsSpan(4), slotCount);
        ushort head = builder.AddPage(header);
        ushort table = builder.AddPage(slots, ResidentData);
        ushort pool = builder.AddPage(strings.ToArray(), ResidentData, 1);
        builder.Relocate(new(head, 8), new(table, 0));
        builder.Relocate(new(head, 16), new(pool, 0));
        builder.AddAsset(input.Guid, "subt", 0, new(head, 0), (uint)header.Length);
    }

    // The engine probes linearly from hash % count and stops only at an empty slot, so the table is never full.
    // Stock tables hold about 3 strings in 5 slots and use a prime count.
    private static uint SubtitleSlots(int strings)
    {
        uint count = checked((uint)(strings * 5L / 3 + 1)) | 1;
        while (!Prime(count))
            count = checked(count + 2);
        return count;
    }

    private static bool Prime(uint value)
    {
        for (uint divisor = 3; (ulong)divisor * divisor <= value; divisor += 2)
            if (value % divisor == 0)
                return false;
        return value > 2 && value % 2 != 0;
    }

    internal static byte[] StripMark(byte[] text) =>
        text.AsSpan().StartsWith(new byte[] { 0xEF, 0xBB, 0xBF }) ? text[3..] : text;
}
