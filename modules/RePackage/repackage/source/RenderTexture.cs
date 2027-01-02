using System.Numerics;
using System.Text.Json;

internal static partial class RenderAssets
{
    private static readonly uint[] DxgiFormats =
    [
        71, 72, 74, 75, 77, 78, 80, 81, 83, 84, 95, 96, 98, 99,
        2, 3, 4, 6, 7, 8, 10, 11, 12, 13, 14, 16, 17, 18,
        24, 25, 26, 28, 29, 30, 31, 32, 34, 35, 36, 37, 38, 41, 42, 43,
        49, 50, 51, 52, 54, 56, 57, 58, 59, 61, 62, 63, 64, 65, 67, 89, 40, 55
    ];

    private sealed record DdsImage(ushort Width, ushort Height, ushort Depth, int MipCount,
        byte Slices, bool Cube, int Format, int DataOffset, int SourcePixelBytes, uint SourceMaskR,
        uint SourceMaskG, uint SourceMaskB, uint SourceMaskA);

    private const int TextureMemoryLimit = 1024 * 1024 * 1024;
    private const int TextureHeaderSize = 56;
    private const int LargestResidentMipBytes = 65535;

    internal static (ushort Width, ushort Height) ReadTextureSize(AssetInput input)
    {
        using FileStream file = File.OpenRead(input.Resolve(Path.ChangeExtension(input.Path, ".dds")));
        byte[] header = new byte[(int)Math.Min(file.Length, 148)];
        file.ReadExactly(header);
        DdsImage image = ReadDdsHeader(header);
        return (image.Width, image.Height);
    }

    internal static void EncodeTexture(AssetInput input, PakBuilder builder, bool forceResident = false, bool residentByDefault = false)
    {
        string path = input.Resolve(Path.ChangeExtension(input.Path, ".dds"));
        if (new FileInfo(path).Length > TextureMemoryLimit)
            throw new InvalidDataException("DDS exceeds the 1 GiB texture profile.");
        // A large file is read straight into the arrays that are packed, a small 1 or 1 to convert whole.
        using var file = File.OpenHandle(path, options: FileOptions.SequentialScan);
        long fileSize = RandomAccess.GetLength(file);
        byte[] dds = ReadPart(0, (int)Math.Min(fileSize, 148));
        DdsImage image = ReadDdsHeader(dds);
        bool whole = image.SourcePixelBytes != 0 || fileSize < 1 << 20;
        if (whole)
            dds = ReadPart(0, checked((int)fileSize));
        JsonElement meta = ReadSidecar(input, false);
        int[] sourceSizes = new int[image.MipCount];
        int[] allocationSizes = new int[image.MipCount];
        int[] rawSizes = new int[image.MipCount];
        int[] sourceOffsets = new int[image.MipCount];
        int requiredFileSize = image.DataOffset;
        int total = 0;
        for (int mip = 0; mip < image.MipCount; mip++)
        {
            int width = Math.Max(1, image.Width >> mip);
            int height = Math.Max(1, image.Height >> mip);
            int depth = Math.Max(1, image.Depth >> mip);
            int pixelCount = checked(width * height * depth);
            rawSizes[mip] = image.Format < 14
                ? checked(((width + 3) / 4) * ((height + 3) / 4) * (image.Format is 0 or 1 or 6 or 7 ? 8 : 16))
                : checked(pixelCount * ElementBytes(image.Format));
            sourceSizes[mip] = image.SourcePixelBytes == 0 ? rawSizes[mip] : checked(pixelCount * image.SourcePixelBytes);
            allocationSizes[mip] = Align(rawSizes[mip], 16);
            sourceOffsets[mip] = requiredFileSize;
            requiredFileSize = checked(requiredFileSize + sourceSizes[mip]);
            total = checked(total + allocationSizes[mip] * image.Slices);
            if (total > TextureMemoryLimit)
                throw new InvalidDataException("Texture mip allocation exceeds 1 GiB.");
        }
        int sliceStride = requiredFileSize - image.DataOffset;
        if ((long)image.DataOffset + (long)sliceStride * image.Slices != fileSize)
            throw new InvalidDataException("DDS payload size differs from the declared array and tightly packed mip sizes.");

        var (optionalMips, mandatoryMips) = TexturePartition(input, meta, rawSizes, image.Slices,
            forceResident || Boolean(Option(input, meta, "disableStreaming"), "disableStreaming"), residentByDefault);
        if (input.Version == 7)
        {
            // Legacy RPaks have a single streaming namespace. The source order of
            // optional mips follows the mandatory ones in the merged allocation.
            mandatoryMips += optionalMips;
            optionalMips = 0;
        }
        int streamedMips = optionalMips + mandatoryMips;
        if (JobLog.Active)
            input.Note = $"texture format {image.Format}, {image.Width}x{image.Height}, {image.MipCount} mips, {total} bytes, "
                + (streamedMips == 0 ? "does not stream" : $"{streamedMips} mips stream");
        byte[] resident = Room(SumAllocation(streamedMips, image.MipCount));
        byte[]? mandatory = mandatoryMips == 0 ? null : Room(SumAllocation(optionalMips, streamedMips));
        byte[]? optional = optionalMips == 0 ? null : Room(SumAllocation(0, optionalMips));
        FillMips(resident, streamedMips, image.MipCount);
        if (mandatory is not null)
            FillMips(mandatory, optionalMips, streamedMips);
        if (optional is not null)
            FillMips(optional, 0, optionalMips);

        byte[] header = new byte[TextureHeaderSize];
        Put64(header, 0, input.Guid);
        Put16(header, 16, image.Width);
        Put16(header, 18, image.Height);
        Put16(header, 20, image.Depth > 1 ? image.Depth : (ushort)0);
        Put16(header, 22, checked((ushort)image.Format));
        Put32(header, 24, checked((uint)total));
        header[29] = checked((byte)optionalMips);
        header[30] = image.Slices;
        header[31] = checked((byte)Unsigned(Option(input, meta, "resourceFlags"), "resourceFlags", byte.MaxValue, image.Cube ? 2UL : 0));
        if ((header[31] & ~2) != 0 || ((header[31] & 2) != 0) != image.Cube)
            throw new InvalidDataException("Texture resourceFlags must agree with the DDS cubemap header.");
        header[32] = checked((byte)Unsigned(Option(input, meta, "usageFlags"), "usageFlags", byte.MaxValue));
        header[33] = checked((byte)(image.MipCount - streamedMips));
        header[34] = checked((byte)mandatoryMips);
        JsonElement mipInfo = Option(input, meta, "mipInfo");
        if (!Missing(mipInfo))
        {
            if (mipInfo.ValueKind != JsonValueKind.Array || mipInfo.GetArrayLength() > 13)
                throw new InvalidDataException("mipInfo requires at most 13 legacy mip bytes.");
            int i = 35;
            foreach (JsonElement value in mipInfo.EnumerateArray())
                header[i++] = checked((byte)Unsigned(value, "mipInfo", byte.MaxValue));
        }
        ushort headerPage = builder.AddPage(header);
        if (input.KeepDevOnly)
        {
            string name = StringValue(Option(input, meta, "name"), "name", PartialName(input.Path, "texture/"));
            ushort namePage = builder.AddPage(NameBytes(name), 129, 1);
            builder.Relocate(At(headerPage, 8), At(namePage));
        }
        ushort dataPage = builder.AddPage(resident, 3, 16);
        builder.AddAsset(input.Guid, "txtr", 8, At(headerPage), TextureHeaderSize, At(dataPage), mandatory, optional);

        // Not cleared: FillMips writes every byte.
        static byte[] Room(int size) => GC.AllocateUninitializedArray<byte>(size);

        byte[] ReadPart(long from, int size)
        {
            byte[] part = Room(size);
            ReadInto(part, from);
            return part;
        }

        void ReadInto(Span<byte> target, long from)
        {
            while (!target.IsEmpty)
            {
                int read = RandomAccess.Read(file, target, from);
                if (read == 0)
                    throw new EndOfStreamException($"'{path}' became shorter while it was read.");
                target = target[read..];
                from += read;
            }
        }

        int SumAllocation(int first, int end)
        {
            int length = 0;
            for (int mip = first; mip < end; mip++)
                length += allocationSizes[mip] * image.Slices;
            return length;
        }

        void FillMips(byte[] target, int first, int end)
        {
            int offset = 0;
            for (int mip = end - 1; mip >= first; mip--)
            {
                for (int slice = 0; slice < image.Slices; slice++)
                {
                    long from = sourceOffsets[mip] + (long)slice * sliceStride;
                    var pixels = target.AsSpan(offset, rawSizes[mip]);
                    if (!whole)
                        ReadInto(pixels, from);
                    else if (image.SourcePixelBytes != 0)
                        CopyLegacyPixels(dds.AsSpan((int)from, sourceSizes[mip]), pixels, image);
                    else
                        dds.AsSpan((int)from, sourceSizes[mip]).CopyTo(pixels);
                    target.AsSpan(offset + rawSizes[mip], allocationSizes[mip] - rawSizes[mip]).Clear();
                    offset += allocationSizes[mip];
                }
            }
        }
    }

    private static (int Optional, int Mandatory) TexturePartition(AssetInput input, JsonElement meta, int[] rawSizes, int slices, bool resident, bool residentByDefault)
    {
        if (resident || rawSizes.Length == 1)
            return (0, 0);
        JsonElement layout = Option(input, meta, "streamLayout");
        if (!Missing(layout))
        {
            if (layout.ValueKind != JsonValueKind.Array || layout.GetArrayLength() != rawSizes.Length - 1)
                throw new InvalidDataException("streamLayout must describe every mip after the smallest resident mip.");
            int last = 0;
            int mandatory = 0;
            int optional = 0;
            foreach (JsonElement entry in layout.EnumerateArray())
            {
                int next = StringValue(entry, "streamLayout") switch
                {
                    "permanent" => 0,
                    "mandatory" => 1,
                    "optional" => 2,
                    _ => throw new InvalidDataException("streamLayout entries must be permanent, mandatory or optional.")
                };
                if (next < last)
                    throw new InvalidDataException("streamLayout must group permanent, mandatory and optional mips in smallest-first order.");
                last = next;
                if (next == 1) mandatory++;
                if (next == 2) optional++;
            }
            return (optional, mandatory);
        }
        if (residentByDefault)
            return (0, 0);
        int streamed = rawSizes.Take(rawSizes.Length - 1).Count(size => (long)size * slices > LargestResidentMipBytes);
        return (Math.Max(0, streamed - 2), Math.Min(streamed, 2));
    }

    private static int ElementBytes(int format) => format switch
    {
        14 or 15 or 16 => 16,
        17 or 18 or 19 => 12,
        >= 20 and <= 27 => 8,
        >= 28 and <= 43 or 58 or 59 or 60 => 4,
        >= 44 and <= 52 or 61 => 2,
        >= 53 and <= 57 => 1,
        _ => throw new InvalidDataException("Unsupported uncompressed texture format.")
    };

    private static DdsImage ReadDdsHeader(ReadOnlySpan<byte> dds)
    {
        if (dds.Length < 128 || !dds[..4].SequenceEqual("DDS "u8) || Get32(dds, 4) != 124 || Get32(dds, 76) != 32)
            throw new InvalidDataException("Invalid or truncated DDS header.");
        uint width = Get32(dds, 16), height = Get32(dds, 12), depth = Math.Max(1, Get32(dds, 24));
        uint mipCount = Math.Max(1, Get32(dds, 28));
        if (width is 0 or > 16384 || height is 0 or > 16384 || depth > 2048 ||
            mipCount > 1 + BitOperations.Log2(Math.Max(Math.Max(width, height), depth)))
            throw new InvalidDataException("DDS dimensions or mip count are outside the supported profile.");
        uint caps2 = Get32(dds, 112);
        bool cube = (caps2 & 0x200) != 0;
        uint slices = cube ? 6U : 1U;
        uint dxgi = 0;
        int dataOffset = 128;
        int legacyBytes = 0;
        uint red = 0, green = 0, blue = 0, alpha = 0;
        uint pixelFlags = Get32(dds, 80);
        if ((pixelFlags & 4) != 0)
        {
            ReadOnlySpan<byte> fourcc = dds.Slice(84, 4);
            if (fourcc.SequenceEqual("DX10"u8))
            {
                if (dds.Length < 148)
                    throw new InvalidDataException("Truncated DX10 DDS header.");
                dxgi = Get32(dds, 128);
                uint dimension = Get32(dds, 132);
                cube = (Get32(dds, 136) & 4) != 0;
                uint arrayLength = Get32(dds, 140);
                if (arrayLength is 0 or > 255 || dimension is < 2 or > 4 ||
                    (dimension == 2 && (height != 1 || depth != 1 || cube)) ||
                    (dimension == 3 && depth != 1) || (dimension == 4 && (depth <= 1 || cube || arrayLength != 1)))
                    throw new InvalidDataException("Unsupported DDS texture dimension or array length.");
                slices = cube ? arrayLength * 6 : arrayLength;
                dataOffset = 148;
                if (dxgi is 87 or 88 or 91 or 93)
                {
                    legacyBytes = 4;
                    red = 0x00ff0000; green = 0x0000ff00; blue = 0x000000ff;
                    alpha = dxgi is 87 or 91 ? 0xff000000 : 0;
                    dxgi = dxgi is 91 or 93 ? 29U : 28U;
                }
            }
            else
                dxgi = LegacyFourCc(Get32(dds, 84));
        }
        else
        {
            uint bitCount = Get32(dds, 88);
            red = Get32(dds, 92);
            green = Get32(dds, 96);
            blue = Get32(dds, 100);
            alpha = Get32(dds, 104);
            dxgi = (bitCount, red, green, blue, alpha) switch
            {
                (8, 0xFF, 0, 0, 0) => 61,
                (16, 0xFFFF, 0, 0, 0) => 56,
                (8 or 16, 0xFF, 0, 0, 0xFF00) => 49,
                (8, 0, 0, 0, 0xFF) when (pixelFlags & 2) != 0 => 65,
                (32, 0xFFFFFFFF, 0, 0, 0) => 41,
                (32, 0xFFFF, 0xFFFF0000, 0, 0) => (pixelFlags & 0x80000) != 0 ? 37U : 35U,
                (16, 0xFF, 0xFF00, 0, 0) when (pixelFlags & 0x80000) != 0 => 51,
                (32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000) when (pixelFlags & 0x80000) != 0 => 31,
                (32, 0x3FF, 0xFFC00, 0x3FF00000, 0xC0000000) => 24,
                _ => 0
            };
            if (dxgi == 0 && (pixelFlags & 0x40) != 0)
            {
                legacyBytes = bitCount switch { 8 => 1, 16 => 2, 24 => 3, 32 => 4, _ => 0 };
                if (legacyBytes == 0 || red == 0 || green == 0 || blue == 0 ||
                    !ChannelFits(red) || !ChannelFits(green) || !ChannelFits(blue) || (alpha != 0 && !ChannelFits(alpha)) ||
                    ((red | green | blue) & alpha) != 0 || (red & green) != 0 || (red & blue) != 0 || (green & blue) != 0)
                    throw new InvalidDataException("Legacy RGB DDS requires nonoverlapping contiguous channel masks.");
                dxgi = 28;
            }
        }
        int format = Array.IndexOf(DxgiFormats, dxgi);
        if (format < 0)
            throw new InvalidDataException($"Unsupported DDS DXGI format {dxgi}.");
        if (dataOffset == 128 && ((cube && (caps2 & 0xfc00) != 0xfc00) || (depth > 1 && (caps2 & 0x200000) == 0)))
            throw new InvalidDataException("Legacy cube DDS must contain all six faces, and volume DDS must set its caps flag.");
        if (slices > 255 || (cube && (width != height || depth > 1)) || (depth > 1 && (slices != 1 || format < 14)))
            throw new InvalidDataException("Unsupported DDS cube, volume, or array combination.");
        return new((ushort)width, (ushort)height, (ushort)depth, (int)mipCount, (byte)slices, cube,
            format, dataOffset, legacyBytes, red, green, blue, alpha);

        bool ChannelFits(uint channel)
        {
            int shift = BitOperations.TrailingZeroCount(channel);
            uint mask = channel >> shift;
            return (mask & unchecked(mask + 1)) == 0 && BitOperations.Log2(channel) < legacyBytes * 8;
        }
    }

    private static uint LegacyFourCc(uint value)
    {
        if (value is 36 or >= 110 and <= 116)
            return value switch { 36 => 11, 110 => 13, 111 => 54, 112 => 34, 113 => 10, 114 => 41, 115 => 16, _ => 2 };
        Span<byte> tag = stackalloc byte[4];
        System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(tag, value);
        if (tag.SequenceEqual("DXT1"u8))
            return 71;
        if (tag.SequenceEqual("DXT2"u8) || tag.SequenceEqual("DXT3"u8))
            return 74;
        string text = System.Text.Encoding.ASCII.GetString(tag);
        return text switch
        {
            "DXT4" or "DXT5" or "A2D5" or "xGBR" or "RxBG" or "RBxG" or "xRBG" or "RGxB"
                or "xGxR" or "GXRB" or "GRXB" or "RXGB" or "BRGX" => 77,
            "ATI1" or "BC4U" => 80,
            "BC4S" => 81,
            "ATI2" or "BC5U" or "A2XY" => 83,
            "BC5S" => 84,
            "BC6H" => 95,
            "BC7L" or "BC7\0" => 98,
            _ => throw new InvalidDataException($"Unsupported legacy DDS FourCC 0x{value:X8}.")
        };
    }

    private static void CopyLegacyPixels(ReadOnlySpan<byte> source, Span<byte> target, DdsImage image)
    {
        var channels = new[] { image.SourceMaskR, image.SourceMaskG, image.SourceMaskB, image.SourceMaskA }
            .Select(mask => (Mask: mask, Shift: BitOperations.TrailingZeroCount(mask),
                Maximum: mask == 0 ? 1u : mask >> BitOperations.TrailingZeroCount(mask))).ToArray();
        for (int src = 0, dst = 0; src < source.Length; src += image.SourcePixelBytes, dst += 4)
        {
            uint pixel = 0;
            for (int i = 0; i < image.SourcePixelBytes; i++)
                pixel |= (uint)source[src + i] << (8 * i);
            for (int i = 0; i < channels.Length; i++)
            {
                var channel = channels[i];
                uint component = (pixel & channel.Mask) >> channel.Shift;
                target[dst + i] = channel.Mask == 0 ? (byte)255
                    : (byte)(((ulong)component * 255 + channel.Maximum / 2) / channel.Maximum);
            }
        }
    }
}
