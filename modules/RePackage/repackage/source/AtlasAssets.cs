using System.Buffers.Binary;
using System.Text;
using System.Text.Json;

internal static class AtlasAssets
{
    internal static void Encode(AssetInput input, BuildManifest manifest, PakBuilder builder)
    {
        if (input.Type == "txan")
            EncodeAnimation(input, builder);
        else if (input.Type == "uimg")
            EncodeUi(input, manifest, builder);
        else
            throw new InvalidDataException($"Unsupported atlas asset '{input.Type}'.");
    }

    private static void EncodeAnimation(AssetInput input, PakBuilder builder)
    {
        byte[] source = input.Read(Path.ChangeExtension(input.Path, ".txan"));
        if (source.Length < 16 || Read32(source, 0) != 0x4E415854 || Read16(source, 4) != 1 || Read16(source, 6) != 1)
            throw new InvalidDataException("Expected TXAN interchange v1 with asset version 1.");
        uint count = Read32(source, 8);
        uint slots = Read32(source, 12);
        if (count is 0 or > 256 || slots is 0 or > 65536 || source.LongLength != 16 + 12L * count + slots)
            throw new InvalidDataException("Invalid layer count, slot count, or payload length.");
        for (int layer = 0; layer < count; layer++)
        {
            int offset = 16 + layer * 12;
            int first = Read16(source, offset);
            int length = Read16(source, offset + 2);
            float scale = BitConverter.UInt32BitsToSingle(Read32(source, offset + 4));
            if (length == 0 || first + length > slots || !float.IsFinite(scale))
                throw new InvalidDataException($"TXAN layer {layer} has an invalid slot range or time scale.");
        }

        byte[] header = new byte[24];
        UInt32(header, 16, count);
        ushort h = builder.AddPage(header, 64, 8);
        ushort data = builder.AddPage(source[16..], 65, 4);
        builder.Relocate(new(h, 0), new(data, 0));
        builder.Relocate(new(h, 8), new(data, count * 12));
        builder.AddAsset(input.Guid, "txan", 1, new(h, 0), (uint)header.Length);
    }

    private static void EncodeUi(AssetInput input, BuildManifest manifest, PakBuilder builder)
    {
        JsonElement sliceList;
        bool haveSlices = input.Entry.TryGetProperty("sliceDescriptors", out sliceList);
        if (haveSlices && sliceList.ValueKind != JsonValueKind.Array)
            throw new InvalidDataException("Atlas sliceDescriptors must be an array.");
        int auxiliaryCount = haveSlices ? sliceList.GetArrayLength() : input.Entry.IntOr("unkCount", 0);
        if (!haveSlices && auxiliaryCount != 0)
            throw new InvalidDataException("Nonzero atlas auxiliary count requires its original sliceDescriptors.");
        if (auxiliaryCount is < 0 or > ushort.MaxValue)
            throw new InvalidDataException("Atlas auxiliary count must fit in 16 bits.");
        AssetInput texture = manifest.AtlasTexture(input.Entry.GetProperty("atlas"));
        (ushort width, ushort height) = RenderAssets.ReadTextureSize(texture);
        if (width == 0 || height == 0)
            throw new InvalidDataException("Atlas texture has zero dimensions.");

        JsonElement list = input.Entry.GetProperty("images");
        if (list.ValueKind != JsonValueKind.Array)
            throw new InvalidDataException("'images' must be an array.");
        int count = list.GetArrayLength();
        if (count == 0)
            throw new InvalidDataException("The atlas has no pictures.");
        int cap = manifest.ExpandedUiRegistry ? 32768 : ushort.MaxValue;
        if (manifest.ReservedUiEntries < 0 || manifest.ReservedUiEntries > cap || count > cap - manifest.ReservedUiEntries)
            throw new InvalidDataException($"Atlas image count exceeds the available registry capacity ({cap} total).");

        input.Note = $"{count} images";
        int slicesOffset = count * 32;
        int dimensionsOffset = slicesOffset + auxiliaryCount * 32;
        int hashesOffset = dimensionsOffset + count * 4;
        byte[] metadata = new byte[hashesOffset + count * 8];
        if (haveSlices)
        {
            int sliceIndex = 0;
            foreach (JsonElement slice in sliceList.EnumerateArray())
            {
                if (slice.ValueKind != JsonValueKind.Array || slice.GetArrayLength() != 8)
                    throw new InvalidDataException("Atlas slice descriptor requires eight floats.");
                int component = 0;
                foreach (JsonElement value in slice.EnumerateArray())
                {
                    if (!TryNative(value, out float number))
                        throw new InvalidDataException("Atlas slice descriptor contains a value that is no number.");
                    Float32(metadata, slicesOffset + sliceIndex * 32 + component++ * 4, number);
                }
                sliceIndex++;
            }
        }
        byte[] uv = new byte[count * 16];
        using var strings = new MemoryStream();
        var hashes = new HashSet<uint>();
        int index = 0;
        foreach (JsonElement image in list.EnumerateArray())
        {
            string name = image.OptionalString("path") ?? "";
            uint hash;
            if (image.TryGetProperty("imageHash", out var stored))
                hash = stored.GetUInt32();
            else
            {
                if (name.Length==0) throw new InvalidDataException("Atlas entries require a name or original image hash.");
                ulong key = AssetGuid.Hash(name);
                hash = (uint)(key ^ (key >> 32));
            }
            if (!hashes.Add(hash))
                throw new InvalidDataException($"Duplicate atlas image hash for '{name}'.");
            float x = ReadFloat(image, "posX", -1);
            float y = ReadFloat(image, "posY", -1);
            if (!float.IsFinite(x) || !float.IsFinite(y))
                throw new InvalidDataException($"Atlas rectangle '{name}' has no position.");
            int w = image.IntOr("width", -1);
            int h = image.IntOr("height", -1);
            if (x < 0 || y < 0 || w < 1 || h < 1 || w > ushort.MaxValue || h > ushort.MaxValue ||
                (!image.TryGetProperty("uvRect", out _) && (x + w > width || y + h > height)))
                throw new InvalidDataException($"Atlas rectangle '{name}' exceeds the DDS dimensions.");

            int crop = index * 32;
            Float32(metadata, crop, ReadFloat(image, "cropInsetLeft", 0));
            Float32(metadata, crop + 4, ReadFloat(image, "cropInsetTop", 0));
            Float32(metadata, crop + 8, ReadFloat(image, "endAnchorX", 1));
            Float32(metadata, crop + 12, ReadFloat(image, "endAnchorY", 1));
            Float32(metadata, crop + 16, ReadFloat(image, "startAnchorX", 0));
            Float32(metadata, crop + 20, ReadFloat(image, "startAnchorY", 0));
            Float32(metadata, crop + 24, ReadFloat(image, "scaleRatioX", 1));
            Float32(metadata, crop + 28, ReadFloat(image, "scaleRatioY", 1));
            UInt16(metadata, dimensionsOffset + index * 4, (ushort)w);
            UInt16(metadata, dimensionsOffset + index * 4 + 2, (ushort)h);
            UInt32(metadata, hashesOffset + index * 8, hash);
            int imageFlags = image.IntOr("flags", 0);
            if (imageFlags < 0 || imageFlags > byte.MaxValue)
                throw new InvalidDataException("Atlas image flags must fit in one byte.");
            metadata[hashesOffset + index * 8 + 4] = (byte)imageFlags;
            if (input.KeepDevOnly)
            {
                byte[] encoded = Encoding.UTF8.GetBytes(name);
                if (strings.Length + encoded.Length + 1 >= ushort.MaxValue)
                    throw new InvalidDataException("UI atlas image names exceed the 16-bit development string pool.");
                UInt16(metadata, hashesOffset + index * 8 + 6, (ushort)strings.Length);
                strings.Write(encoded);
                strings.WriteByte(0);
            }

            int at = index * 16;
            Float32(uv, at, (float)x / width);
            Float32(uv, at + 4, (float)y / height);
            Float32(uv, at + 8, (float)w / width);
            Float32(uv, at + 12, (float)h / height);
            // Imported retail atlases retain logical image dimensions separately
            // from trimmed atlas rectangles. Preserve their normalized UVs exactly.
            if (image.TryGetProperty("uvRect", out JsonElement rectangle))
            {
                if (rectangle.ValueKind != JsonValueKind.Array || rectangle.GetArrayLength() != 4)
                    throw new InvalidDataException("'uvRect' requires normalized u, v, width and height.");
                float[] values = rectangle.EnumerateArray().Select(value => value.GetSingle()).ToArray();
                if (values.Any(value => !float.IsFinite(value)) || values[0] < 0 || values[1] < 0 ||
                    values[2] < 0 || values[3] < 0 || values[0] + values[2] > 1.00001f || values[1] + values[3] > 1.00001f)
                    throw new InvalidDataException("'uvRect' exceeds normalized atlas bounds.");
                for (int component = 0; component < 4; component++)
                    Float32(uv, at + component * 4, values[component]);
            }
            index++;
        }

        byte[] header = new byte[64];
        Float32(header, 0, 1f / width);
        Float32(header, 4, 1f / height);
        UInt16(header, 8, width);
        UInt16(header, 10, height);
        UInt16(header, 12, (ushort)count);
        UInt16(header, 14, (ushort)auxiliaryCount);
        ushort headerPage = builder.AddPage(header, 64, 8);
        ushort metadataPage = builder.AddPage(metadata, 65, 32);
        ushort? namesPage = input.KeepDevOnly ? builder.AddPage(strings.ToArray(), 129, 1) : null;
        ushort uvPage = builder.AddPage(uv, 67, 4);
        builder.Relocate(new(headerPage, 16), new(metadataPage, 0));
        builder.Relocate(new(headerPage, 24), new(metadataPage, (uint)dimensionsOffset));
        if (auxiliaryCount != 0)
            builder.Relocate(new(headerPage, 32), new(metadataPage, (uint)slicesOffset));
        builder.Relocate(new(headerPage, 40), new(metadataPage, (uint)hashesOffset));
        if (namesPage is ushort names)
            builder.Relocate(new(headerPage, 48), new(names, 0));
        builder.Reference(new(headerPage, 56), texture.Guid);
        builder.AddAsset(input.Guid, "uimg", 10, new(headerPage, 0), (uint)header.Length, new(uvPage, 0));
    }

    private static float ReadFloat(JsonElement row, string property, float fallback)
    {
        if (!row.TryGetProperty(property, out var value))
            return fallback;
        if (!TryNative(value, out float number))
            throw new InvalidDataException($"'{property}' requires a number.");
        return number;
    }

    // An image without an area has infinite anchors and ratios. JSON has no such numbers: exports write their bits,
    // "nonfinite:0xff800000".
    private static bool TryNative(JsonElement value, out float number)
    {
        number = 0;
        if (value.ValueKind == JsonValueKind.Number)
            return value.TryGetSingle(out number) && float.IsFinite(number);
        const string prefix = "nonfinite:0x";
        if (value.ValueKind != JsonValueKind.String || value.GetString() is not string text ||
            !text.StartsWith(prefix, StringComparison.Ordinal) ||
            !uint.TryParse(text.AsSpan(prefix.Length), System.Globalization.NumberStyles.AllowHexSpecifier, null, out uint bits))
            return false;
        number = BitConverter.UInt32BitsToSingle(bits);
        return !float.IsFinite(number);
    }

    private static ushort Read16(byte[] bytes, int offset) =>
        BinaryPrimitives.ReadUInt16LittleEndian(bytes.AsSpan(offset));
    private static uint Read32(byte[] bytes, int offset) =>
        BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(offset));
    private static void UInt16(byte[] bytes, int offset, ushort value) =>
        BinaryPrimitives.WriteUInt16LittleEndian(bytes.AsSpan(offset), value);
    private static void UInt32(byte[] bytes, int offset, uint value) =>
        BinaryPrimitives.WriteUInt32LittleEndian(bytes.AsSpan(offset), value);
    private static void Float32(byte[] bytes, int offset, float value) =>
        UInt32(bytes, offset, BitConverter.SingleToUInt32Bits(value));
}
