using System.Text;
using System.Text.Json;

internal static partial class RenderAssets
{
    private static readonly string[] ShaderStages = ["pixel", "vertex", "geometry", "hull", "domain", "compute"];
    private const int MswSetHeaderSize = 37;
    private const int MswBodyHeaderSize = 16;
    private const int MswDescriptorSize = 24;

    private sealed record ShaderPermutation(int Reference, int DataOffset, int DataSize, byte[] InputFlags);
    private sealed record ShaderBody(byte Stage, byte[] NativeFeatures, string? Name, ShaderPermutation[] Permutations);

    private static int ReadShaderSetTextureCount(AssetInput input)
    {
        using FileStream file = File.OpenRead(input.Resolve(Path.ChangeExtension(input.Path, ".msw")));
        Span<byte> header = stackalloc byte[MswSetHeaderSize];
        file.ReadExactly(header);
        ValidateMswMagic(header, 1);
        return ShaderSetTextureCount(header);
    }

    private static int ShaderSetTextureCount(ReadOnlySpan<byte> header) => Get16(header, 21) + Get16(header, 23);

    private static void EncodeShaderFile(AssetInput input, PakBuilder builder)
    {
        byte[] source = ReadWrapper(input, 0);
        JsonElement stageField = Option(input, default, "shaderType");
        int expectedStage = -1;
        if (!Missing(stageField))
        {
            expectedStage = stageField.ValueKind == JsonValueKind.Number
                ? (int)Unsigned(stageField, "shaderType", 5)
                : Array.IndexOf(ShaderStages, StringValue(stageField, "shaderType").ToLowerInvariant());
            if (expectedStage < 0)
                throw new InvalidDataException("Invalid shaderType for standalone shader.");
        }
        bool legacy = input.Version == 7;
        ShaderBody body = ReadShaderBody(source, 5, expectedStage, legacy);
        string name = StringValue(Option(input, default, "name"), "name", body.Name ?? PartialName(input.Path, "shader/"));
        EmitShader(builder, input.Guid, name, source, body, input.KeepDevOnly, legacy);
    }

    private static void EncodeShaderSet(AssetInput input, PakBuilder builder)
    {
        byte[] source = ReadWrapper(input, 1);
        if (source.Length < MswSetHeaderSize)
            throw new InvalidDataException("Truncated packed MSW header.");
        ulong pixel = Get64(source, 5);
        ulong vertex = Get64(source, 13);
        if ((pixel != 0 && pixel == vertex) || pixel == input.Guid || vertex == input.Guid)
            throw new InvalidDataException("A shaderset and its nonzero shader stages require distinct GUIDs.");
        foreach (ulong stageGuid in new[] { pixel, vertex })
            if (stageGuid != 0 && input.FindAsset(stageGuid) is AssetInput stageInput && stageInput.Type != "shdr")
                throw new InvalidDataException($"Shader-stage GUID 0x{stageGuid:X16} conflicts with '{stageInput.Path}' ({stageInput.Type}).");
        uint pixelBody = Get32(source, 29);
        uint vertexBody = Get32(source, 33);
        if ((pixelBody != 0 && (pixel == 0 || pixelBody < MswSetHeaderSize)) ||
            (vertexBody != 0 && (vertex == 0 || vertexBody < MswSetHeaderSize)) ||
            (pixelBody != 0 && pixelBody == vertexBody))
            throw new InvalidDataException("Packed MSW stage offsets or embedded GUIDs are invalid.");
        bool legacy = input.Version == 7;
        ShaderBody? ps = pixelBody != 0 ? ReadShaderBody(source, checked((int)pixelBody), 0, legacy) : null;
        ShaderBody? vs = vertexBody != 0 ? ReadShaderBody(source, checked((int)vertexBody), 1, legacy) : null;
        int maxVertexLayouts = legacy ? 32 : 16;
        if (vs is not null && vs.Permutations.Length > maxVertexLayouts)
            throw new InvalidDataException($"This shader-set profile supports at most {maxVertexLayouts} vertex input layouts.");
        ushort pixelTextures = Get16(source, 21);
        ushort vertexTextures = Get16(source, 23);
        ushort allTextures = checked((ushort)ShaderSetTextureCount(source));
        if (vs is not null && !builder.HasAsset(vertex))
            EmitShader(builder, vertex, vs.Name ?? $"embedded_{vertex:x16}", source, vs, input.KeepDevOnly, legacy);
        if (ps is not null && !builder.HasAsset(pixel))
            EmitShader(builder, pixel, ps.Name ?? $"embedded_{pixel:x16}", source, ps, input.KeepDevOnly, legacy);

        byte[] header = new byte[legacy ? 88 : 64];
        Put16(header, 24, legacy ? vertexTextures : pixelTextures);
        Put16(header, 26, legacy ? pixelTextures : allTextures);
        Put16(header, 28, Get16(source, 25));
        if (legacy)
        {
            Put16(header, 30, source[27]);
            Put16(header, 32, source[28]);
        }
        else
        {
            header[30] = source[27];
            header[31] = source[28];
        }
        ushort headerPage = builder.AddPage(header, 0, 8);
        if (input.KeepDevOnly)
        {
            string name = StringValue(Option(input, default, "name"), "name", PartialName(input.Path, "shaderset/"));
            ushort namePage = builder.AddPage(NameBytes(name), 129, 1);
            builder.Relocate(At(headerPage, 8), At(namePage));
        }
        int stageOffset = legacy ? 72 : 48;
        if (vertex != 0)
            builder.Reference(At(headerPage, stageOffset), vertex);
        if (pixel != 0)
            builder.Reference(At(headerPage, stageOffset + 8), pixel);
        builder.AddAsset(input.Guid, "shds", legacy ? 8U : 11U, At(headerPage), (uint)header.Length);
    }

    private static byte[] ReadWrapper(AssetInput input, byte kind)
    {
        string path = input.Resolve(Path.ChangeExtension(input.Path, ".msw"));
        if (new FileInfo(path).Length > 256 * 1024 * 1024)
            throw new InvalidDataException("MSW exceeds the 256 MiB shader input profile.");
        byte[] source = File.ReadAllBytes(path);
        ValidateMswMagic(source, kind);
        return source;
    }

    private static void ValidateMswMagic(ReadOnlySpan<byte> source, byte kind)
    {
        if (source.Length < 5 || !source[..3].SequenceEqual("MSW"u8) || source[3] != 3 || source[4] != kind)
            throw new InvalidDataException(kind == 0 ? "Shader requires an individual MSW v3 wrapper." : "Shader set requires a packed MSW v3 wrapper.");
    }

    private static ShaderBody ReadShaderBody(byte[] source, int body, int expectedStage, bool legacy)
    {
        RequireRange(source, body, MswBodyHeaderSize, "MSW shader body");
        byte[] features = source.AsSpan(body, 7).ToArray();
        int count = source[body + 7];
        int table = body + MswBodyHeaderSize;
        RequireRange(source, table, count * MswDescriptorSize, "MSW descriptor table");
        int tableEnd = table + count * MswDescriptorSize;
        if (!legacy && features[0] == 255)
        {
            int expected = features[1] == 0 ? 1 : 2;
            foreach (int feature in new[] { 2, 3, 6 })
                if (features[feature] != 0)
                    expected *= 2;
            if (expected != count)
                throw new InvalidDataException("MSW permutation count differs from the Season 3 feature mask.");
        }
        else if (!legacy)
        {
            if (count > sbyte.MaxValue || (features[0] != 0 && features[0] != count))
                throw new InvalidDataException("MSW permutation count differs from the Season 3 explicit count.");
            features[0] = (byte)count;
        }
        uint nameLength = Get32(source, body + 8);
        uint nameOffset = Get32(source, body + 12);
        string? name = null;
        if (nameLength != 0)
        {
            if (nameLength > 65536 || nameOffset < tableEnd)
                throw new InvalidDataException("Invalid MSW shader name extent.");
            int at = checked((int)nameOffset);
            int length = (int)nameLength;
            RequireRange(source, at, length, "MSW shader name");
            var bytes = source.AsSpan(at, length);
            if (bytes[^1] != 0 || bytes[..^1].Contains((byte)0))
                throw new InvalidDataException("MSW shader name requires exactly one trailing NUL.");
            name = new UTF8Encoding(false, true).GetString(bytes[..^1]);
        }
        else if (nameOffset != 0)
            throw new InvalidDataException("Empty MSW shader name has a nonzero offset.");

        int stage = expectedStage;
        var permutations = new ShaderPermutation[count];
        for (int i = 0; i < count; i++)
        {
            int at = table + i * MswDescriptorSize;
            uint size = Get32(source, at);
            uint relative = Get32(source, at + 4);
            byte[] flags = source.AsSpan(at + 8, 16).ToArray();
            if (size == uint.MaxValue && relative == uint.MaxValue)
                permutations[i] = new(-1, 0, 0, flags);
            else if (relative == 0)
            {
                if (size >= count)
                    throw new InvalidDataException($"MSW permutation {i} references a missing permutation.");
                permutations[i] = new((int)size, 0, 0, flags);
            }
            else
            {
                int offset = checked(at + (int)relative);
                int length = checked((int)size);
                if (offset < tableEnd)
                    throw new InvalidDataException("MSW bytecode overlaps the descriptor table.");
                RequireRange(source, offset, length, "MSW bytecode");
                int currentStage = ReadDxbcStage(source.AsSpan(offset, length));
                if (stage >= 0 && stage != currentStage)
                    throw new InvalidDataException("MSW shaders have the wrong stage or mix stages within one asset.");
                stage = currentStage;
                permutations[i] = new(-1, offset, length, flags);
            }
        }
        for (int i = 0; i < count; i++)
        {
            int next = permutations[i].Reference;
            for (int hops = 0; next >= 0; hops++)
            {
                if (hops >= count)
                    throw new InvalidDataException("Circular MSW permutation reference.");
                ShaderPermutation target = permutations[next];
                // An alias may terminate at an empty permutation. The descriptor
                // is present, and no bytecode pointer needs to be followed.
                next = target.Reference;
            }
        }
        bool hasBytecode = permutations.Any(permutation => permutation.DataSize != 0);
        byte nativeStage = hasBytecode || (legacy && stage >= 0) ? (byte)stage : byte.MaxValue;
        return new(nativeStage, features, name, permutations);
    }

    private static void EmitShader(PakBuilder builder, ulong guid, string name, byte[] source, ShaderBody shader, bool keepName, bool legacy)
    {
        int count = shader.Permutations.Length;
        byte[] header = new byte[32];
        header[8] = shader.Stage;
        if (legacy)
            Put32(header, 12, (uint)count);
        else
            shader.NativeFeatures.CopyTo(header, 9);
        ushort headerPage = builder.AddPage(header);
        if (keepName)
        {
            ushort namePage = builder.AddPage(NameBytes(name), 129, 1);
            builder.Relocate(At(headerPage), At(namePage));
        }
        PakPtr? cpu = null;
        if (count != 0)
        {
            byte[] bindings = new byte[count * 32];
            int stride = shader.Stage == 1 ? 24 : 16;
            int bytecodeEnd = count * stride;
            foreach (ShaderPermutation permutation in shader.Permutations)
                if (permutation.DataSize != 0)
                    bytecodeEnd = checked(Align(bytecodeEnd, 8) + permutation.DataSize);
            byte[] records = new byte[bytecodeEnd];
            ushort bindingsPage = builder.AddPage(bindings, 1, 64);
            ushort recordsPage = builder.AddPage(records, 3, 8);
            cpu = At(recordsPage);
            builder.Relocate(At(headerPage, 16), At(bindingsPage));
            builder.Relocate(At(headerPage, 24), At(bindingsPage, count * 16));
            int bytecodeCursor = count * stride;
            var bytecodeOffsets = new int[count];
            for (int i = 0; i < count; i++)
            {
                ShaderPermutation permutation = shader.Permutations[i];
                permutation.InputFlags.CopyTo(bindings, (count + i) * 16);
                int record = i * stride;
                if (!legacy && permutation.Reference >= 0)
                    Put32(records, record + 8, unchecked((uint)~permutation.Reference));
                else if (permutation.DataSize != 0)
                {
                    bytecodeCursor = Align(bytecodeCursor, 8);
                    source.AsSpan(permutation.DataOffset, permutation.DataSize).CopyTo(records.AsSpan(bytecodeCursor));
                    bytecodeOffsets[i] = bytecodeCursor;
                    LinkBytecode(record, bytecodeCursor, permutation.DataSize);
                    bytecodeCursor += permutation.DataSize;
                }
            }
            if (legacy)
            {
                for (int i = 0; i < count; i++)
                {
                    int target = shader.Permutations[i].Reference;
                    if (target < 0)
                        continue;
                    while (shader.Permutations[target].Reference >= 0)
                        target = shader.Permutations[target].Reference;
                    // SHDR v8 has no negative-length permutation aliases. Two
                    // records can still safely share the same package bytecode.
                    if (shader.Permutations[target].DataSize != 0)
                        LinkBytecode(i * stride, bytecodeOffsets[target], shader.Permutations[target].DataSize);
                }
            }

            void LinkBytecode(int record, int start, int size)
            {
                Put32(records, record + 8, (uint)size);
                builder.Relocate(At(recordsPage, record), At(recordsPage, start));
                if (shader.Stage == 1)
                {
                    Put32(records, record + 12, (uint)size);
                    builder.Relocate(At(recordsPage, record + 16), At(recordsPage, start));
                }
            }
        }
        builder.AddAsset(guid, "shdr", legacy ? 8U : 12U, At(headerPage), (uint)header.Length, cpu);
    }

    private static int ReadDxbcStage(ReadOnlySpan<byte> code)
    {
        if (code.Length < 32 || !code[..4].SequenceEqual("DXBC"u8) || Get32(code, 20) != 1 || Get32(code, 24) != code.Length)
            throw new InvalidDataException("Invalid Microsoft DXBC shader buffer.");
        uint count = Get32(code, 28);
        if (count > 4096 || count > (code.Length - 32) / 4)
            throw new InvalidDataException("DXBC chunk table exceeds its bounds.");
        int tableEnd = 32 + (int)count * 4;
        var chunks = new List<(int Start, int End)>((int)count);
        int stage = -1;
        for (int i = 0; i < count; i++)
        {
            int offset = checked((int)Get32(code, 32 + i * 4));
            if (offset < tableEnd)
                throw new InvalidDataException("DXBC chunk overlaps its table.");
            RequireRange(code, offset, 8, "DXBC chunk header");
            int size = checked((int)Get32(code, offset + 4));
            RequireRange(code, offset + 8, size, "DXBC chunk payload");
            chunks.Add((offset, offset + 8 + size));
            ReadOnlySpan<byte> tag = code.Slice(offset, 4);
            if (!tag.SequenceEqual("SHDR"u8) && !tag.SequenceEqual("SHEX"u8))
                continue;
            if (stage >= 0 || size < 8 || size % 4 != 0 || Get32(code, offset + 12) != size / 4)
                throw new InvalidDataException("DXBC requires a single well-formed program chunk.");
            stage = (int)(Get32(code, offset + 8) >> 16);
        }
        chunks.Sort();
        for (int i = 1; i < chunks.Count; i++)
            if (chunks[i].Start < chunks[i - 1].End)
                throw new InvalidDataException("DXBC chunks overlap.");
        if (stage is < 0 or > 5)
            throw new InvalidDataException("DXBC shader stage is absent or unsupported.");
        if (!DxbcChecksum.Fits(code))
            throw new InvalidDataException("A shader in the MSW file is damaged: its content does not fit its checksum.");
        return stage;
    }

    private static void RequireRange(ReadOnlySpan<byte> bytes, int offset, int size, string name)
    {
        if (offset < 0 || size < 0 || offset > bytes.Length || size > bytes.Length - offset)
            throw new InvalidDataException($"{name} extends past its source buffer.");
    }
}
