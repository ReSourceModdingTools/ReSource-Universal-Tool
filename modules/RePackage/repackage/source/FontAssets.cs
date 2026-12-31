using System.Text.Json;

// Native FONT v7 container, shared by TF2 and S3. Glyph data is preserved.
internal static class FontAssets
{
    internal static void Encode(AssetInput input, BuildManifest manifest, PakBuilder builder)
    {
        using var document = JsonDocument.Parse(input.Read(
            input.Entry.OptionalString("nativeData") ?? Path.ChangeExtension(input.Path, ".json")));
        var root = document.RootElement;
        if (root.GetProperty("version").GetInt32() != 7)
            throw new InvalidDataException("Expected FONT v7 native data.");
        var blocks = root.GetProperty("blocks").EnumerateArray().ToArray();
        if (blocks.Length < 2)
            throw new InvalidDataException("FONT native data needs a header block and at least 1 data block.");
        var pages = new ushort[blocks.Length];
        for (int i = 0; i < blocks.Length; i++)
            pages[i] = builder.AddPage(Bytes(blocks[i], i), Number(blocks[i], "flags", $"Block {i}"),
                Number(blocks[i], "alignment", $"Block {i}"));
        int row = 0;
        foreach (var link in root.GetProperty("relocations").EnumerateArray())
        {
            string owner = $"Relocation {row++}";
            builder.Relocate(Place("source"), Place("target"));

            PakPtr Place(string end)
            {
                uint block = Number(link, end + "Block", owner);
                if (block >= pages.Length)
                    throw new InvalidDataException($"{owner}: '{end}Block' is {block} and the font has {pages.Length} blocks.");
                return new(pages[block], Number(link, end + "Offset", owner));
            }
        }
        ulong atlas = manifest.Reference(input.Entry.GetProperty("atlas"));
        if (atlas == 0)
            throw new InvalidDataException($"Font '{input.Path}' names no atlas texture.");
        builder.Reference(new(pages[0], 32), atlas);
        builder.AddAsset(input.Guid, "font", 7, new(pages[0], 0), 40);
    }

    private static uint Number(JsonElement row, string name, string owner) =>
        row.ValueKind == JsonValueKind.Object && row.TryGetProperty(name, out var value) &&
        value.ValueKind == JsonValueKind.Number && value.TryGetUInt32(out uint number)
            ? number : throw new InvalidDataException($"{owner} needs a number for '{name}'.");

    private static byte[] Bytes(JsonElement block, int index)
    {
        if (block.ValueKind == JsonValueKind.Object && block.TryGetProperty("hex", out var value) &&
            value.ValueKind == JsonValueKind.String && value.GetString() is { Length: > 0 } text)
            try
            {
                return Convert.FromHexString(text);
            }
            catch (FormatException)
            {
            }
        throw new InvalidDataException($"Block {index} needs its data as hexadecimal text in 'hex'.");
    }
}
