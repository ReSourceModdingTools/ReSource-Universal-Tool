using System.Buffers.Binary;

internal static class LegacyAssets
{
    private const uint Resident = 1;
    private const uint Server = 32;
    private const uint Client = 64;
    private const int RuipHeaderSize = 160;

    internal static void Encode(AssetInput input, PakBuilder builder)
    {
        switch (input.Type)
        {
            case "anir":
                EncodeRecording(input, builder);
                break;
            case "ui":
                EncodeLegacyUi(input, builder);
                break;
            default:
                throw new InvalidDataException($"Unsupported asset type '{input.Type}'.");
        }
    }

    private static void EncodeRecording(AssetInput input, PakBuilder builder)
    {
        const int fileHeaderSize = 56;
        const int frameSize = 68;
        const int overlaySize = 36;
        byte[] source = input.Read(Path.ChangeExtension(input.Path, ".anir"));
        if (source.Length < fileHeaderSize || !source.AsSpan(0, 4).SequenceEqual("ANIR"u8) ||
            U16(source, 4) != 1 || U16(source, 6) != 1)
            throw new InvalidDataException("Expected ANIR interchange version 1 for recording asset version 1.");

        int poseCount = ReadBoundedCount(source, 36, 15, "pose count");
        int sequenceCount = ReadBoundedCount(source, 40, 48, "sequence count");
        int frameCount = ReadBoundedCount(source, 44, 3000, "frame count");
        int overlayCount = ReadBoundedCount(source, 48, 3000, "overlay count");
        int stringSize = ReadBoundedCount(source, 32, 4 * 1024 * 1024, "name byte count");
        int payloadStart = checked(fileHeaderSize + poseCount * 8 + stringSize);
        int overlayStart = payloadStart + frameCount * frameSize;
        if (source.Length != overlayStart + overlayCount * overlaySize)
            throw new InvalidDataException("ANIR names, pose metadata and recorded arrays do not cover the declared file extent.");

        int cursor = fileHeaderSize;
        var poses = ReadNames(source, poseCount, ref cursor, payloadStart);
        if (poseCount * 8 > payloadStart - cursor)
            throw new InvalidDataException("ANIR pose metadata exceeds its declared extent.");
        var header = new byte[816];
        source.AsSpan(cursor, poseCount * 8).CopyTo(header.AsSpan(120));
        cursor += poseCount * 8;
        var sequences = ReadNames(source, sequenceCount, ref cursor, payloadStart);
        if (cursor != payloadStart)
            throw new InvalidDataException("ANIR names do not consume their declared string-pool size.");

        for (int frame = 0; frame < frameCount; ++frame)
        {
            int record = payloadStart + frame * frameSize;
            CheckSequence(I32(source, record + 32), sequenceCount);
            int first = I32(source, record + 44);
            int span = I32(source, record + 48);
            if (span < 0 || (span > 0 && (first < 0 || first > overlayCount || span > overlayCount - first)))
                throw new InvalidDataException($"ANIR frame {frame} refers to an invalid overlay range.");
        }
        for (int index = 0; index < overlayCount; ++index)
            CheckSequence(I32(source, overlayStart + index * overlaySize), sequenceCount);

        source.AsSpan(8, 24).CopyTo(header.AsSpan(752));
        Put32(header, 792, (uint)frameCount);
        Put32(header, 796, (uint)overlayCount);
        Put32(header, 800, uint.MaxValue);
        Put32(header, 804, uint.MaxValue);
        Put32(header, 808, U32(source, 52));
        header[812] = 1;

        ushort head = builder.AddPage(header, Server);
        int namesStart = poseCount * 8;
        if (stringSize != 0)
        {
            byte[] names = new byte[stringSize];
            int poseBytes = poses.Length == 0 ? 0 : poses[^1].End - fileHeaderSize;
            source.AsSpan(fileHeaderSize, poseBytes).CopyTo(names);
            source.AsSpan(fileHeaderSize + poseBytes + namesStart, stringSize - poseBytes).CopyTo(names.AsSpan(poseBytes));
            ushort strings = builder.AddPage(names, Resident | Server, 1);
            for (int i = 0; i < poses.Length; i++)
                builder.Relocate(new(head, (uint)i * 8), new(strings, (uint)(poses[i].Start - fileHeaderSize)));
            for (int i = 0; i < sequences.Length; i++)
                builder.Relocate(new(head, 240u + (uint)i * 8), new(strings, (uint)(sequences[i].Start - fileHeaderSize - namesStart)));
        }
        if (frameCount != 0)
        {
            ushort frames = builder.AddPage(source.AsSpan(payloadStart, frameCount * frameSize).ToArray(), Resident | Server, 4);
            builder.Relocate(new(head, 776), new(frames, 0));
        }
        if (overlayCount != 0)
        {
            ushort overlays = builder.AddPage(source.AsSpan(overlayStart).ToArray(), Resident | Server, 4);
            builder.Relocate(new(head, 784), new(overlays, 0));
        }
        builder.AddAsset(input.Guid, "anir", 1, new(head, 0), (uint)header.Length);
    }

    private static void EncodeLegacyUi(AssetInput input, PakBuilder builder)
    {
        if (input.Version != 7)
            throw new InvalidDataException("This is a Titanfall 2 RUI. It needs a package for Titanfall 2 (version 7).");
        byte[] source = input.Read(Path.ChangeExtension(input.Path, ".ruip"));
        if (source.Length < RuipHeaderSize || !source.AsSpan(0, 4).SequenceEqual("RUIP"u8) ||
            U16(source, 4) != 1 || U16(source, 6) != 30)
            throw new InvalidDataException("Expected RUIP interchange version 1 for TF|2 UI asset version 30.");

        ushort defaultSize = U16(source, 32);
        ushort dataSize = U16(source, 34);
        ushort styleCount = U16(source, 36);
        ushort jobsCount = U16(source, 40);
        ushort clusterCount = U16(source, 42);
        ushort argCount = U16(source, 44);
        ushort keyCount = U16(source, 46);
        ushort transformSize = U16(source, 48);
        ushort nameSize = U16(source, 50);
        ushort defaultPointerCount = U16(source, 52);
        if (keyCount > short.MaxValue || argCount > short.MaxValue ||
            (argCount != 0 && (argCount & (argCount - 1)) != 0) || defaultSize > dataSize)
            throw new InvalidDataException("RUIP has invalid argument-slot, keyframe or default-data dimensions.");

        var sections = new Dictionary<int, byte[]>
        {
            [0] = ReadUiSection(source, 8, nameSize, "name"),
            [16] = ReadUiSection(source, 120, transformSize, "transforms"),
            [40] = ReadUiSection(source, 72, U32(source, 56), "argument names"),
            [48] = ReadUiSection(source, 80, (uint)clusterCount * 18, "argument clusters"),
            [56] = ReadUiSection(source, 88, (uint)argCount * 8, "arguments"),
            [80] = ReadUiSection(source, 96, (uint)styleCount * 52, "styles"),
            [88] = ReadUiSection(source, 104, U32(source, 60), "render jobs")
        };
        if (sections[0].Length < 2 || Array.IndexOf(sections[0], (byte)0) != sections[0].Length - 1)
            throw new InvalidDataException("RUIP name must be a nonempty terminated string.");
        if ((jobsCount == 0) != (sections[88].Length == 0))
            throw new InvalidDataException("RUIP render-job count does not agree with its data extent.");
        byte[] defaults = ReadUiSection(source, 128, defaultSize, "defaults");
        byte[] strings = ReadUiSection(source, 136, U64(source, 152), "default strings");
        byte[] defaultPointers = ReadUiSection(source, 144, (uint)defaultPointerCount * 2, "string fixups");
        byte[] keyData = ReadUiSection(source, 112, U32(source, 64), "keyframes");
        byte[] mapping = ExpandUiMappings(keyData, keyCount, out var keyOffsets);

        var header = new byte[104];
        source.AsSpan(16, 16).CopyTo(header.AsSpan(24)); // Width, height and their reciprocals.
        Put16(header, 64, argCount);
        Put16(header, 66, keyCount);
        Put16(header, 68, dataSize);
        Put16(header, 70, defaultSize);
        Put16(header, 72, styleCount);
        Put16(header, 74, U16(source, 38)); // How many transforms the widget has.
        Put16(header, 76, jobsCount);
        Put16(header, 78, clusterCount);
        ushort head = builder.AddPage(header, Client);
        foreach (var (offset, section) in sections)
        {
            if (section.Length == 0 || (offset == 40 && !input.KeepDevOnly))
                continue;
            uint pageFlags = Resident | Client | (offset == 40 ? 128u : 0u);
            ushort page = builder.AddPage(section, pageFlags);
            builder.Relocate(new(head, (uint)offset), new(page, 0));
        }

        if (defaults.Length > 0)
        {
            var combined = new byte[checked(defaults.Length + strings.Length)];
            defaults.CopyTo(combined, 0);
            strings.CopyTo(combined, defaults.Length);
            ushort page = builder.AddPage(combined, Resident | Client);
            builder.Relocate(new(head, 8), new(page, 0));
            for (int i = 0; i < defaultPointers.Length; i += 2)
            {
                ushort offset = U16(defaultPointers, i);
                if (offset > defaults.Length - 8)
                    throw new InvalidDataException("RUIP string fixup is outside the default-data section.");
                ulong stringOffset = U64(defaults, offset);
                if (stringOffset >= (ulong)strings.Length || Array.IndexOf(strings, (byte)0, (int)stringOffset) < 0)
                    throw new InvalidDataException("RUIP string fixup does not name a terminated default string.");
                builder.Relocate(new(page, offset), new(page, (uint)defaults.Length + (uint)stringOffset));
            }
        }
        else if (defaultPointerCount != 0 || strings.Length != 0)
            throw new InvalidDataException("RUIP has default strings or fixups without default data.");

        if (mapping.Length != 0)
        {
            ushort page = builder.AddPage(mapping, Resident | Client);
            builder.Relocate(new(head, 96), new(page, 0));
            for (int i = 0; i < keyOffsets.Length; ++i)
                if (keyOffsets[i] is uint offset)
                    builder.Relocate(new(page, (uint)i * 16 + 8), new(page, offset));
        }

        builder.AddAsset(input.Guid, "ui", 30, new(head, 0), (uint)header.Length);
    }

    private static byte[] ReadUiSection(byte[] source, int field, ulong length, string name)
    {
        if (length == 0)
            return [];
        ulong start = U64(source, field);
        if (start < RuipHeaderSize || start > (ulong)source.Length || length > (ulong)source.Length - start)
            throw new InvalidDataException($"RUIP {name} extends outside the input.");
        return source.AsSpan((int)start, (int)length).ToArray();
    }

    private static byte[] ExpandUiMappings(byte[] raw, int count, out uint?[] valueOffsets)
    {
        int descriptorBytes = count * 8;
        if (descriptorBytes > raw.Length)
            throw new InvalidDataException("RUIP keyframe descriptors exceed their section.");
        int nativeDescriptors = count * 16;
        byte[] mappings = new byte[checked(nativeDescriptors + raw.Length - descriptorBytes)];
        raw.AsSpan(descriptorBytes).CopyTo(mappings.AsSpan(nativeDescriptors));
        valueOffsets = new uint?[count];
        ulong read = (uint)descriptorBytes;
        for (int mapping = 0; mapping < count; ++mapping)
        {
            int rawOffset = mapping * 8;
            ushort cubic = U16(raw, rawOffset + 6);
            if (cubic > 1)
                throw new InvalidDataException($"RUIP keyframe mapping {mapping} has an invalid interpolation flag.");
            ulong keyCount = U32(raw, rawOffset);
            ulong channels = 1ul + U16(raw, rawOffset + 4) * (cubic == 1 ? 2ul : 1ul);
            ulong bytes = keyCount * channels * 4ul;
            if (bytes > (ulong)raw.Length - read)
                throw new InvalidDataException($"RUIP keyframe mapping {mapping} exceeds its value data.");
            raw.AsSpan(rawOffset, 6).CopyTo(mappings.AsSpan(mapping * 16));
            mappings[mapping * 16 + 6] = (byte)cubic;
            if (bytes != 0)
                valueOffsets[mapping] = (uint)(nativeDescriptors + (int)(read - (uint)descriptorBytes));
            read += bytes;
        }
        if (read != (ulong)raw.Length)
            throw new InvalidDataException("RUIP keyframe value data has undeclared trailing bytes.");
        return mappings;
    }

    private static (int Start, int End)[] ReadNames(byte[] source, int count, ref int cursor, int end)
    {
        var names = new (int, int)[count];
        for (int i = 0; i < names.Length; ++i)
        {
            int textSize = source.AsSpan(cursor, end - cursor).IndexOf((byte)0);
            if (textSize <= 0)
                throw new InvalidDataException("ANIR names must be nonempty NUL-terminated strings within their declared pool.");
            int start = cursor;
            cursor += textSize + 1;
            names[i] = (start, cursor);
        }
        return names;
    }

    private static void CheckSequence(int sequence, int sequenceCount)
    {
        if (sequence < -1 || sequence >= sequenceCount)
            throw new InvalidDataException($"ANIR sequence index {sequence} lies outside the declared sequence names.");
    }

    private static int ReadBoundedCount(byte[] data, int offset, int maximum, string name)
    {
        int count = I32(data, offset);
        if (count < 0 || count > maximum)
            throw new InvalidDataException($"ANIR {name} must be between 0 and {maximum}.");
        return count;
    }

    private static ushort U16(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt16LittleEndian(data[offset..]);
    private static uint U32(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
    private static int I32(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data[offset..]);
    private static ulong U64(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt64LittleEndian(data[offset..]);
    private static void Put16(Span<byte> data, int offset, ushort value) => BinaryPrimitives.WriteUInt16LittleEndian(data[offset..], value);
    private static void Put32(Span<byte> data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data[offset..], value);
}
