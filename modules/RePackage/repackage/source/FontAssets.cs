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
        {
            var block = blocks[i];
            pages[i] = builder.AddPage(Convert.FromHexString(block.RequiredString("hex")),
                block.GetProperty("flags").GetUInt32(), block.GetProperty("alignment").GetUInt32());
        }
        foreach (var link in root.GetProperty("relocations").EnumerateArray())
            builder.Relocate(new(pages[link.GetProperty("sourceBlock").GetInt32()], link.GetProperty("sourceOffset").GetUInt32()),
                new(pages[link.GetProperty("targetBlock").GetInt32()], link.GetProperty("targetOffset").GetUInt32()));
        ulong atlas = manifest.Reference(input.Entry.GetProperty("atlas"));
        if (atlas == 0)
            throw new InvalidDataException($"Font '{input.Path}' names no atlas texture.");
        builder.Reference(new(pages[0], 32), atlas);
        builder.AddAsset(input.Guid, "font", 7, new(pages[0], 0), 40);
    }
}
