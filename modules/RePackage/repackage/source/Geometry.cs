using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Text.Json;

// Season 3 studio 54 / VG 1 / ASEQ 7. The loose payloads already contain the
// studio format; this layer supplies their package headers and relocation graph.
internal static class Geometry
{
    private const uint Cpu = 1;
    private const uint TemporaryCpu = 3;
    private const uint ClientTemporaryCpu = 67;
    private const int StudioHeaderSize = 548;
    private const int VgHeaderSize = 224;
    private const int SequenceHeaderSize = 208;
    private const int LayerSize = 32;
    private const int EventSize = 272;

    public static void Encode(AssetInput input, PakBuilder builder)
    {
        switch (input.Type)
        {
            case "mdl_":
                EncodeModel(input, builder);
                break;
            case "arig":
                EncodeRig(input, builder);
                break;
            case "aseq":
                EncodeSequence(input, builder);
                break;
            default:
                throw new InvalidDataException($"Unsupported geometry type '{input.Type}'.");
        }
    }

    private static void EncodeModel(AssetInput input, PakBuilder builder)
    {
        var studio = ReadStudio(input, ".rmdl");
        if (StudioSkins.Complete(studio, input.Path) is byte[] named)
        {
            Console.Error.WriteLine($"{input.Path}: its skins had no names and got skin1, skin2 and so on.");
            studio = named;
        }
        var vertexGroup = input.KeepClientOnly ? ReadVertexGroup(input, ".vg") : null;
        if (vertexGroup is not null)
            RequireSameModel(input, studio, vertexGroup, ".vg");
        var streamedSize = vertexGroup is null ? 0u : Align((uint)vertexGroup.Length, 4096);
        var physicsPath = WithExtension(input.Path, ".phy");
        var physicsSize = ReadI32(studio, 476);
        var physics = File.Exists(input.Resolve(physicsPath)) ? input.Read(physicsPath) : null;
        if (physicsSize < 0 || physics?.Length == 0 || (physicsSize > 0 && physics?.Length != physicsSize))
            throw Invalid(input, $"expected {physicsSize} bytes of physics data in '{physicsPath}'");
        if (physics is not null)
            RequirePhysics(input, studio, physics, physicsPath);

        var isStaticProp = (ReadI32(studio, 156) & 0x10) != 0;
        byte[]? staticCache = null;
        if (isStaticProp && vertexGroup is not null)
        {
            var staticCachePath = WithExtension(input.Path, ".vg_static");
            staticCache = File.Exists(input.Resolve(staticCachePath)) ? ReadVertexGroup(input, ".vg_static") : vertexGroup;
            if (staticCache != vertexGroup)
                RequireSameModel(input, studio, staticCache, ".vg_static");
            // The engine copies the resident group using the aligned stream size.
            if (staticCache.Length < streamedSize)
                Array.Resize(ref staticCache, checked((int)streamedSize));
            if (ReadI32(staticCache, 12) > streamedSize)
                throw Invalid(input, "resident VG content exceeds the model's declared stream size");
        }

        uint componentSize = 0;
        var materials = new List<(int Offset, ulong Guid)>();
        if (vertexGroup is not null)
        {
            var vertexComponents = new[] { 464, 468, 472, 544 }.Select(offset => ReadI32(studio, offset)).ToArray();
            if (vertexComponents.Any(size => size < 0))
                throw Invalid(input, "negative studio vertex component size");
            componentSize = checked((uint)vertexComponents.Sum(value => (long)value));

            var slotCount = ReadI32(studio, 208);
            var slotOffset = ReadI32(studio, 212);
            RequireTable(input, studio, slotOffset, slotCount, 12, StudioHeaderSize, "studio material");
            var overrides = ReadArray(input, input.Entry, "$materials");
            if (overrides.Length > slotCount)
                throw Invalid(input, "$materials contains more entries than the studio material table");

            for (var index = 0; index < slotCount; ++index)
            {
                var guidOffset = slotOffset + index * 12 + 4;
                var guid = index < overrides.Length && overrides[index].ValueKind != JsonValueKind.Null
                    ? input.Reference(overrides[index])
                    : BinaryPrimitives.ReadUInt64LittleEndian(studio.AsSpan(guidOffset));
                BinaryPrimitives.WriteUInt64LittleEndian(studio.AsSpan(guidOffset), guid);
                if (guid != 0)
                    materials.Add((guidOffset, guid));
            }
        }

        var rigGuids = ReadGuids(input, "$animrigs");
        var sequenceGuids = ReadSequences(input, studio);
        var header = new byte[120];
        PutU32(header, 64, (uint)rigGuids.Length);
        PutU32(header, 68, componentSize);
        PutU32(header, 72, streamedSize);
        PutU32(header, 100, (uint)sequenceGuids.Length);

        var headerPage = builder.AddPage(header);
        var runtimeName = input.Entry.OptionalString("$runtimeName") ?? input.Path;
        var namePage = AddNameAndGuids(builder, runtimeName, rigGuids, sequenceGuids, out var rigOffset);
        builder.Relocate(new(headerPage, 16), new(namePage, 0));
        if (rigGuids.Length != 0)
            builder.Relocate(new(headerPage, 56), new(namePage, rigOffset));
        if (sequenceGuids.Length != 0)
            builder.Relocate(new(headerPage, 104), new(namePage, rigOffset + (uint)rigGuids.Length * 8));
        if (physics is not null)
            builder.Relocate(new(headerPage, 32), new(builder.AddPage(physics, TemporaryCpu, 1), 0));
        if (staticCache is not null)
            builder.Relocate(new(headerPage, 48), new(builder.AddPage(staticCache, ClientTemporaryCpu, 1), 0));

        var studioPage = builder.AddPage(studio, Cpu, 64);
        builder.Relocate(new(headerPage, 0), new(studioPage, 0));
        foreach (var (offset, guid) in materials)
            builder.Reference(new(studioPage, (uint)offset), guid);

        builder.AddAsset(input.Guid, input.Type, 10, new(headerPage, 0), (uint)header.Length, stream: vertexGroup);
    }

    private static void EncodeRig(AssetInput input, PakBuilder builder)
    {
        var studio = ReadStudio(input, ".rrig");
        var sequences = ReadSequences(input, studio);
        var name = Encoding.UTF8.GetBytes(input.Path);
        var studioOffset = Align((uint)name.Length + 1, 8);
        var sequenceOffset = Align(checked(studioOffset + (uint)studio.Length), 8);
        var data = new byte[checked(sequenceOffset + (uint)sequences.Length * 8)];
        name.CopyTo(data, 0);
        studio.CopyTo(data, (int)studioOffset);
        WriteGuids(data, sequenceOffset, sequences);

        var header = new byte[40];
        PutU32(header, 20, (uint)sequences.Length);
        var headerPage = builder.AddPage(header);
        var dataPage = builder.AddPage(data, Cpu);
        builder.Relocate(new(headerPage, 0), new(dataPage, studioOffset));
        builder.Relocate(new(headerPage, 8), new(dataPage, 0));
        if (sequences.Length > 0)
            builder.Relocate(new(headerPage, 24), new(dataPage, sequenceOffset));
        RegisterGuids(builder, dataPage, sequenceOffset, sequences);
        builder.AddAsset(input.Guid, input.Type, 4, new(headerPage, 0), (uint)header.Length);
    }

    private static void EncodeSequence(AssetInput input, PakBuilder builder)
    {
        RequireExtension(input, ".rseq");
        if (File.Exists(input.Resolve(WithExtension(input.Path, ".rseq_extn"))))
            throw Invalid(input, "streamed RSEQ extensions require an ASEQ layout newer than Season 3");
        var sequence = input.Read(input.Path);
        if (sequence.Length < SequenceHeaderSize || ReadI32(sequence, 0) != 0)
            throw Invalid(input, "expected a standalone Season 3 RSEQ descriptor");
        RequireCString(input, sequence, ReadI32(sequence, 4), SequenceHeaderSize, "RSEQ label");
        RequireCString(input, sequence, ReadI32(sequence, 8), SequenceHeaderSize, "RSEQ activity name");
        var layerCount = ReadI32(sequence, 148);
        var layerOffset = ReadI32(sequence, 152);
        RequireTable(input, sequence, layerOffset, layerCount, LayerSize, SequenceHeaderSize, "RSEQ autolayer");
        var dependencySets = ReadSequenceDependencies(input, sequence);
        var generic = dependencySets[0].Where(guid => !dependencySets[1].Contains(guid) && !dependencySets[2].Contains(guid)).ToArray();
        var models = dependencySets[1].ToArray();
        var settings = dependencySets[2].ToArray();
        var modelOffset = (uint)generic.Length * 8;
        var settingsOffset = checked(modelOffset + (uint)models.Length * 8);
        var nameOffset = checked(settingsOffset + (uint)settings.Length * 8);
        var name = Encoding.UTF8.GetBytes(input.Path);
        var sequenceOffset = Align(checked(nameOffset + (uint)name.Length + 1), 4);
        var data = new byte[checked(sequenceOffset + (uint)sequence.Length)];
        WriteGuids(data, 0, generic);
        WriteGuids(data, modelOffset, models);
        WriteGuids(data, settingsOffset, settings);
        name.CopyTo(data, (int)nameOffset);
        sequence.CopyTo(data, (int)sequenceOffset);

        var header = new byte[48];
        PutU32(header, 24, (uint)models.Length);
        PutU32(header, 40, (uint)settings.Length);
        var headerPage = builder.AddPage(header);
        var dataPage = builder.AddPage(data, Cpu);
        builder.Relocate(new(headerPage, 0), new(dataPage, sequenceOffset));
        builder.Relocate(new(headerPage, 8), new(dataPage, nameOffset));
        if (models.Length > 0)
            builder.Relocate(new(headerPage, 16), new(dataPage, modelOffset));
        if (settings.Length > 0)
            builder.Relocate(new(headerPage, 32), new(dataPage, settingsOffset));
        RegisterGuids(builder, dataPage, 0, generic);
        RegisterGuids(builder, dataPage, modelOffset, models);
        RegisterGuids(builder, dataPage, settingsOffset, settings);
        for (var index = 0; index < layerCount; ++index)
        {
            var at = layerOffset + index * LayerSize;
            var guid = BinaryPrimitives.ReadUInt64LittleEndian(sequence.AsSpan(at));
            if (guid != 0)
                builder.Reference(new(dataPage, sequenceOffset + (uint)at), guid);
        }
        builder.AddAsset(input.Guid, input.Type, 7, new(headerPage, 0), (uint)header.Length);
    }

    private static SortedSet<ulong>[] ReadSequenceDependencies(AssetInput input, byte[] sequence)
    {
        SortedSet<ulong>[] sets = [new(), new(), new()];
        var eventCount = ReadI32(sequence, 24);
        var eventOffset = ReadI32(sequence, 28);
        RequireTable(input, sequence, eventOffset, eventCount, EventSize, SequenceHeaderSize, "RSEQ event");
        for (var index = 0; index < eventCount; ++index)
        {
            var options = sequence.AsSpan(eventOffset + index * EventSize + 12, 256);
            var end = options.IndexOf((byte)0);
            var value = Encoding.UTF8.GetString(end < 0 ? options : options[..end]);
            var marker = value.IndexOf('@');
            if (marker < 0)
                continue;
            var argument = value.IndexOf(' ', marker + 1);
            if (argument < 0)
                continue;
            var token = value[(argument + 1)..].Split(' ', 2)[0];
            if (token.Length >= 4)
                sets[DependencyGroup(token)].Add(input.Reference(token));
        }

        var metadataPath = input.Resolve(WithExtension(input.Path, ".json"));
        if (File.Exists(metadataPath))
        {
            using var metadata = JsonDocument.Parse(File.ReadAllBytes(metadataPath), new JsonDocumentOptions
            {
                CommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true
            });
            AddDependencies(metadata.RootElement, "dependencies", sets, input, legacyHex: true);
        }
        AddDependencies(input.Entry, "$dependencies", sets, input, legacyHex: false);
        return sets;
    }

    private static void AddDependencies(JsonElement owner, string property, SortedSet<ulong>[] sets, AssetInput input, bool legacyHex)
    {
        foreach (var value in ReadArray(input, owner, property))
        {
            var group = 0;
            string? name = null;
            if (value.ValueKind == JsonValueKind.String)
            {
                name = value.GetString();
                if (legacyHex && ulong.TryParse(name, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var raw))
                {
                    if (raw != 0)
                        sets[0].Add(raw);
                    continue;
                }
            }
            else if (value.ValueKind == JsonValueKind.Object)
            {
                if (value.TryGetProperty("_path", out var path) || value.TryGetProperty("path", out path))
                    name = path.GetString();
                if (value.TryGetProperty("type", out var kind))
                {
                    group = kind.GetString() switch
                    {
                        "mdl_" or "model" => 1,
                        "stgs" or "settings" => 2,
                        "generic" => 0,
                        _ => throw Invalid(input, $"invalid RSEQ dependency type '{kind}'")
                    };
                    name = null;
                }
            }
            if (name is not null)
                group = DependencyGroup(name);
            var guid = input.Reference(value);
            if (guid != 0)
                sets[group].Add(guid);
        }
    }

    private static int DependencyGroup(string path)
    {
        if (path.StartsWith("mdl", StringComparison.Ordinal))
            return 1;
        return path.StartsWith("set", StringComparison.Ordinal) ? 2 : 0;
    }

    private static byte[] ReadStudio(AssetInput input, string extension)
    {
        RequireExtension(input, extension);
        var studio = input.Read(input.Path);
        if (studio.Length < StudioHeaderSize || !studio.AsSpan(0, 4).SequenceEqual("IDST"u8) || ReadI32(studio, 4) != 54)
            throw Invalid(input, "expected an IDST 54 studio payload");
        var length = ReadI32(studio, 80);
        if (length < StudioHeaderSize || length > studio.Length)
            throw Invalid(input, $"declared studio length {length} is outside the loose file");
        if (length != studio.Length)
            Array.Resize(ref studio, length);
        return studio;
    }

    private static byte[] ReadVertexGroup(AssetInput input, string extension)
    {
        var path = WithExtension(input.Path, extension);
        var data = input.Read(path);
        if (data.Length < VgHeaderSize || !data.AsSpan(0, 4).SequenceEqual("0tVG"u8) || ReadI32(data, 4) != 1)
            throw Invalid(input, $"'{path}' must contain a VG revision 1 payload");
        var length = ReadI32(data, 12);
        if (length < VgHeaderSize || length > data.Length)
            throw Invalid(input, $"'{path}' declares a VG length outside the loose file");
        return data;
    }

    // The engine loads the mesh table of the VG as it is, and a mesh of the studio header draws the entry its number says,
    // wherever it stands in its list. A VG has no checksum, so these counts are what ties it to its model.
    private static void RequireSameModel(AssetInput input, byte[] studio, byte[] group, string extension)
    {
        const int lodSize = 8, meshSize = 72, studioMeshSize = 92, studioModelSize = 136, bodyPartSize = 16;
        var path = WithExtension(input.Path, extension);
        InvalidDataException Other(string reason) => Invalid(input, $"'{path}' belongs to another model: {reason}");
        (int Offset, int Count) Section(int at, int width)
        {
            var offset = BinaryPrimitives.ReadInt64LittleEndian(group.AsSpan(at));
            var count = BinaryPrimitives.ReadInt64LittleEndian(group.AsSpan(at + 8));
            if (count < 0 || count > group.Length / width || (count > 0 && (offset < VgHeaderSize || offset > group.Length - count * width)))
                throw Invalid(input, $"'{path}' has a table outside the file");
            return ((int)offset, (int)count);
        }

        var vertices = new List<(int Number, int Counts)>();
        var (bodyCount, bodyStart) = (ReadI32(studio, 236), ReadI32(studio, 240));
        RequireTable(input, studio, bodyStart, bodyCount, bodyPartSize, StudioHeaderSize, "studio bodypart");
        for (var body = bodyStart; body < bodyStart + bodyCount * bodyPartSize; body += bodyPartSize)
        {
            var (modelCount, modelStart) = (ReadI32(studio, body + 4), checked(body + ReadI32(studio, body + 12)));
            RequireTable(input, studio, modelStart, modelCount, studioModelSize, StudioHeaderSize, "studio model");
            for (var model = modelStart; model < modelStart + modelCount * studioModelSize; model += studioModelSize)
            {
                var (meshCount, meshStart) = (ReadI32(studio, model + 76), checked(model + ReadI32(studio, model + 80)));
                RequireTable(input, studio, meshStart, meshCount, studioMeshSize, StudioHeaderSize, "studio mesh");
                for (var mesh = 0; mesh < meshCount; ++mesh)
                    vertices.Add((ReadI32(studio, meshStart + mesh * studioMeshSize + 32), meshStart + mesh * studioMeshSize + 52));
            }
        }

        var (boneStart, boneCount) = Section(16, 1);
        var (tableStart, tableCount) = Section(32, meshSize);
        var (lodStart, lodCount) = Section(112, lodSize);
        var bones = ReadI32(studio, 160);
        foreach (var bone in group.AsSpan(boneStart, boneCount))
            if (bone >= bones)
                throw Other($"it uses bone {bone} and the model has {bones}");
        // The engine makes room for as many meshes in each LOD as there are streaming rows, and frees that many: fewer rows
        // than meshes write past that room, more of them free entries that nothing filled.
        var (_, rowCount) = Section(96, 48);
        if (lodCount > 0 && rowCount < vertices.Count)
            throw Invalid(input, $"'{path}' has {rowCount} texture streaming rows for {vertices.Count} meshes. Compile the model again");
        if (lodCount > 0 && rowCount > vertices.Count)
        {
            BinaryPrimitives.WriteInt64LittleEndian(group.AsSpan(104), vertices.Count);
            Console.WriteLine($"note: {path} had {rowCount} texture streaming rows for {vertices.Count} meshes, which ends the game when the model is unloaded. The pak gets {vertices.Count}");
        }
        for (var lod = 0; lod < lodCount; ++lod)
        {
            var first = BinaryPrimitives.ReadUInt16LittleEndian(group.AsSpan(lodStart + lod * lodSize));
            var count = BinaryPrimitives.ReadUInt16LittleEndian(group.AsSpan(lodStart + lod * lodSize + 2));
            if (count != vertices.Count)
                throw Other($"it has {count} meshes and the model has {vertices.Count}");
            if (first + count > tableCount)
                throw Invalid(input, $"'{path}' has a LOD outside its mesh table");
            // The studio header has room for the vertex counts of 8 LODs. Equal vertices may be merged in the VG.
            foreach (var (mesh, counts) in vertices)
            {
                if (mesh < 0 || mesh >= count)
                    throw Other($"it has {count} meshes and the model draws mesh {mesh}");
                if (lod >= 8)
                    continue;
                var (found, most) = (ReadI32(group, tableStart + (first + mesh) * meshSize + 16), ReadI32(studio, counts + lod * 4));
                if (found > most)
                    throw Other($"mesh {mesh} has {found} vertices and the model has {most}");
            }
        }
    }

    // A PHY has the checksum of its model. The engine does not compare them, and some models of the game differ, so a
    // difference is only said.
    private static void RequirePhysics(AssetInput input, byte[] studio, byte[] physics, string path)
    {
        // Season 3 PHY has a header of 20 bytes and id 1, the older form 16 bytes and id 0.
        if (physics.Length < 20 || (ReadI32(physics, 0), ReadI32(physics, 4)) is not ((20, 1) or (16, 0)))
            throw Invalid(input, $"'{path}' is not a PHY file that Season 3 loads");
        if (ReadI32(physics, 12) != ReadI32(studio, 8))
            Console.WriteLine($"note: {path} was made for another version of its model. Look at the collision in the game");
    }

    private static ushort AddNameAndGuids(PakBuilder builder, string path, ulong[] first, ulong[] second, out uint firstOffset)
    {
        var name = Encoding.UTF8.GetBytes(path);
        firstOffset = Align((uint)name.Length + 1, 8);
        var secondOffset = checked(firstOffset + (uint)first.Length * 8);
        var data = new byte[checked(secondOffset + (uint)second.Length * 8)];
        name.CopyTo(data, 0);
        WriteGuids(data, firstOffset, first);
        WriteGuids(data, secondOffset, second);
        var page = builder.AddPage(data, Cpu);
        RegisterGuids(builder, page, firstOffset, first);
        RegisterGuids(builder, page, secondOffset, second);
        return page;
    }

    private static JsonElement[] ReadArray(AssetInput input, JsonElement owner, string property)
    {
        if (owner.ValueKind != JsonValueKind.Object)
            throw Invalid(input, $"expected an object containing '{property}'");
        if (!owner.TryGetProperty(property, out var value))
            return [];
        if (value.ValueKind != JsonValueKind.Array)
            throw Invalid(input, $"'{property}' must be an array");
        return value.EnumerateArray().ToArray();
    }

    private static ulong[] ReadGuids(AssetInput input, string property)
    {
        var values = ReadArray(input, input.Entry, property).Select(input.Reference).ToArray();
        if (values.Contains(0UL))
            throw Invalid(input, $"'{property}' must contain nonzero GUIDs");
        return values;
    }

    private static ulong[] ReadSequences(AssetInput input, byte[] studio) =>
        SequenceOrder.Read(input, ReadArray(input, input.Entry, "$sequences"), ReadGuids(input, "$sequences"), studio);

    private static void WriteGuids(byte[] bytes, uint offset, ulong[] guids)
    {
        for (var index = 0; index < guids.Length; ++index)
            BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(checked((int)offset + index * 8)), guids[index]);
    }

    private static void RegisterGuids(PakBuilder builder, ushort page, uint offset, ulong[] guids)
    {
        for (var index = 0; index < guids.Length; ++index)
            builder.Reference(new(page, offset + (uint)index * 8), guids[index]);
    }

    private static void RequireExtension(AssetInput input, string extension)
    {
        if (!input.Path.EndsWith(extension, StringComparison.OrdinalIgnoreCase))
            throw Invalid(input, $"expected a '{extension}' path for '{input.Type}'");
    }

    private static void RequireCString(AssetInput input, byte[] data, int offset, int minimum, string label)
    {
        if (offset < minimum || offset >= data.Length || data.AsSpan(offset).IndexOf((byte)0) < 0)
            throw Invalid(input, $"{label} lies outside the payload or lacks a terminator");
    }

    private static void RequireTable(AssetInput input, byte[] data, int offset, int count, int width, int minimum, string label)
    {
        if (count < 0 || (count > 0 && (offset < minimum || offset + (long)count * width > data.Length)))
            throw Invalid(input, $"{label} table lies outside the payload");
    }

    private static uint Align(uint value, uint alignment) => checked(value + alignment - 1) & ~(alignment - 1);
    private static string WithExtension(string path, string extension) => Path.ChangeExtension(path, extension);
    private static int ReadI32(byte[] data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(offset));
    private static void PutU32(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
    private static InvalidDataException Invalid(AssetInput input, string message) => new($"{input.Path}: {message}.");
}
