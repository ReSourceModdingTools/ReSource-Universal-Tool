using System.Buffers.Binary;
using System.Text;
using System.Text.Json;

internal static class CompanionAssets
{
    private const uint ClientHeader = 64;
    private const uint ResidentData = 1;

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        switch (input.Type)
        {
            case "txls":
                EncodeTextureList(input, builder);
                break;
            case "mt4a":
                EncodeMaterialAspects(input, builder);
                break;
            case "rlcd":
                EncodeLcdEffect(input, builder);
                break;
            case "Ptch":
                EncodePatchCatalogue(input, builder);
                break;
            default:
                throw new InvalidDataException($"Unsupported companion asset type '{input.Type}'.");
        }
    }

    private static void EncodeTextureList(AssetInput input, PakBuilder builder)
    {
        using JsonDocument document = ReadSidecar(input);
        JsonElement root = document.RootElement;
        JsonElement textures;
        if (root.TryGetProperty("type", out var type) && type.GetString()=="txls" &&
            root.TryGetProperty("data", out var table))
        {
            var columns = table.GetProperty("columns").EnumerateArray().Select(c => c.GetString()).ToList();
            var nameIndex = columns.IndexOf("Name");
            var guidIndex = columns.IndexOf("GUID");
            if (nameIndex < 0 || guidIndex < 0)
                throw new InvalidDataException("Texture list requires name and GUID columns.");
            JsonElement rows = table.GetProperty("rows");
            int at = 0;
            foreach (JsonElement row in rows.EnumerateArray())
            {
                if (row.ValueKind != JsonValueKind.Array || row.GetArrayLength() != columns.Count ||
                    row[nameIndex].ValueKind != JsonValueKind.String || row[guidIndex].ValueKind != JsonValueKind.String)
                    throw new InvalidDataException($"Row {at} of the texture list needs {columns.Count} values, with text for name and GUID.");
                ++at;
            }
            textures = JsonSerializer.SerializeToElement(rows.EnumerateArray().Select(row =>
                new {name = row[nameIndex].GetString(), guid = row[guidIndex].GetString()}));
        }
        else textures = Array(root, "textures", ushort.MaxValue);
        using var names = new MemoryStream();
        var entries = new (uint StringOffset, ulong Guid)[textures.GetArrayLength()];
        int index = 0;
        foreach (JsonElement entry in textures.EnumerateArray())
        {
            string name = entry.ValueKind switch
            {
                JsonValueKind.String => entry.GetString()!,
                JsonValueKind.Object => entry.RequiredString("name"),
                _ => throw new InvalidDataException("A texture-list entry requires a texture name.")
            };
            string route = $"texture/{name}.rpak";
            _ = input.Resolve(route);
            ulong guid = entry.ValueKind == JsonValueKind.Object && entry.TryGetProperty("guid", out JsonElement identity)
                ? input.Reference(identity) : input.Reference(route);
            entries[index++] = (AppendName(names, name), guid);
        }

        byte[] header = new byte[24];
        BinaryPrimitives.WriteUInt64LittleEndian(header.AsSpan(16), (ulong)entries.Length);
        ushort head = builder.AddPage(header, alignment: 8);
        int namePointerStart = input.KeepClientOnly ? entries.Length * 8 : 0;
        int stringStart = namePointerStart + entries.Length * 8;
        byte[] body = new byte[checked(stringStart + (int)names.Length)];
        names.GetBuffer().AsSpan(0, (int)names.Length).CopyTo(body.AsSpan(stringStart));
        ushort tables = builder.AddPage(body, ResidentData, 8);
        if (input.KeepClientOnly)
            builder.Relocate(new(head, 0), new(tables, 0));
        builder.Relocate(new(head, 8), new(tables, (uint)namePointerStart));
        for (int i = 0; i < entries.Length; i++)
        {
            if (input.KeepClientOnly)
                builder.Reference(new(tables, (uint)i * 8), entries[i].Guid);
            builder.Relocate(new(tables, (uint)(namePointerStart + i * 8)),
                new(tables, (uint)stringStart + entries[i].StringOffset));
        }
        builder.AddAsset(input.Guid, "txls", 1, new(head, 0), (uint)header.Length);
    }

    private static void EncodeMaterialAspects(AssetInput input, PakBuilder builder)
    {
        // S3 uses ten ordered material slots. Empty slots occupy the same space as GUID slots.
        const int slots = 10;
        using JsonDocument document = ReadSidecar(input);
        var materials = Array(document.RootElement, "materials", slots);
        var header = new byte[slots * 8];
        ushort head = builder.AddPage(header, ClientHeader, 8);
        uint offset = 0;
        foreach (JsonElement material in materials.EnumerateArray())
        {
            bool empty = material.ValueKind == JsonValueKind.Null ||
                (material.ValueKind == JsonValueKind.String && material.GetString()!.Length == 0);
            ulong guid = empty ? 0 : input.Reference(material);
            if (guid != 0)
                builder.Reference(new(head, offset), guid);
            offset += 8;
        }
        builder.AddAsset(input.Guid, "mt4a", 3, new(head, 0), (uint)header.Length);
    }

    private static void EncodeLcdEffect(AssetInput input, PakBuilder builder)
    {
        using JsonDocument document = ReadSidecar(input);
        JsonElement config = document.RootElement;
        if(config.TryGetProperty("type", out var kind) && kind.GetString()=="rlcd")
            config=config.GetProperty("data");
        byte[] header = new byte[48];
        string[] scalarNames = ["pixelScaleX1", "pixelScaleX2", "pixelScaleY", "brightness", "contrast",
            "waveOffset", "waveScale", "waveSpeed", "wavePeriod", "bloomAdd", "pixelFlicker"];
        for (int i = 0; i < scalarNames.Length; i++)
        {
            string name = scalarNames[i];
            if (!config.TryGetProperty(name, out JsonElement member) || member.ValueKind != JsonValueKind.Number ||
                !member.TryGetSingle(out float value) || !float.IsFinite(value))
                throw new InvalidDataException($"'{name}' requires a finite 32-bit float.");
            int offset = i == 10 ? 44 : i * 4;
            BinaryPrimitives.WriteSingleLittleEndian(header.AsSpan(offset), value);
        }
        if (!config.TryGetProperty("doBloomLuminance", out JsonElement bloom) ||
            bloom.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            throw new InvalidDataException("'doBloomLuminance' requires a boolean.");
        header[40] = bloom.GetBoolean() ? (byte)1 : (byte)0;
        ushort head = builder.AddPage(header, ClientHeader, 4);
        builder.AddAsset(input.Guid, "rlcd", 0, new(head, 0), (uint)header.Length);
    }

    private static void EncodePatchCatalogue(AssetInput input, PakBuilder builder)
    {
        var rows = Array(input.Entry, "entries", ushort.MaxValue);
        int count = rows.GetArrayLength();
        using var names = new MemoryStream();
        var offsets = new uint[count];
        var tables = new byte[checked(count * 9)];
        int versionsOffset = count * 8;
        var uniqueNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        int index = 0;
        // The game looks a package up by halving the list, in the order of lower-case names.
        foreach (JsonElement row in rows.EnumerateArray().OrderBy(row => row.ValueKind == JsonValueKind.Object
                     ? row.OptionalString("name")?.ToLowerInvariant() : null, StringComparer.Ordinal))
        {
            if (row.ValueKind != JsonValueKind.Object)
                throw new InvalidDataException("Each patch catalogue entry requires a package name and a version.");
            string name = row.RequiredString("name");
            _ = input.Resolve(name);
            if (name.Contains('/') || name.Contains('\\') || !name.EndsWith(".rpak", StringComparison.OrdinalIgnoreCase) ||
                !uniqueNames.Add(name))
                throw new InvalidDataException($"Invalid or duplicate patch catalogue package name '{name}'.");
            if (!row.TryGetProperty("version", out JsonElement version) || version.ValueKind != JsonValueKind.Number ||
                !version.TryGetByte(out byte number))
                throw new InvalidDataException($"Patch version for '{name}' must be an integer from 0 to 255.");
            offsets[index] = AppendName(names, name);
            tables[versionsOffset + index++] = number;
        }

        byte[] header = new byte[24];
        header[0] = 0xFF;
        BinaryPrimitives.WriteUInt32LittleEndian(header.AsSpan(4), (uint)count);
        ushort head = builder.AddPage(header, alignment: 8);
        ushort tablePage = builder.AddPage(tables, ResidentData, 8);
        ushort namePage = builder.AddPage(names.ToArray(), ResidentData, 1);
        builder.Relocate(new(head, 8), new(tablePage, 0));
        builder.Relocate(new(head, 16), new(tablePage, (uint)versionsOffset));
        for (int i = 0; i < offsets.Length; i++)
            builder.Relocate(new(tablePage, (uint)i * 8), new(namePage, offsets[i]));
        builder.AddAsset(input.Guid, "Ptch", 1, new(head, 0), (uint)header.Length);
    }

    private static JsonDocument ReadSidecar(AssetInput input) =>
        JsonDocument.Parse(input.Read(Path.ChangeExtension(input.Path, ".json")), new JsonDocumentOptions
        {
            AllowTrailingCommas = true,
            CommentHandling = JsonCommentHandling.Skip
        });

    private static JsonElement Array(JsonElement parent, string name, int maximum)
    {
        if (parent.ValueKind != JsonValueKind.Object || !parent.TryGetProperty(name, out JsonElement array) ||
            array.ValueKind != JsonValueKind.Array || array.GetArrayLength() == 0 || array.GetArrayLength() > maximum)
            throw new InvalidDataException($"'{name}' requires an array containing 1–{maximum} entries.");
        return array;
    }

    private static uint AppendName(MemoryStream names, string name)
    {
        if (name.Length == 0 || name.Any(ch => ch < 0x20 || ch > 0x7E))
            throw new InvalidDataException("Names require nonempty printable ASCII text.");
        uint offset = checked((uint)names.Position);
        names.Write(Encoding.ASCII.GetBytes(name));
        names.WriteByte(0);
        return offset;
    }
}
