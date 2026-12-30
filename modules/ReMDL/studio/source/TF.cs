using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

static partial class StudioCompiler
{
    // The v53 MDL embeds VTX v7 and VVD v4. Their respective offset bases
    // remain at the beginning of each embedded file.
    static IReadOnlyDictionary<string, byte[]> EmitTf(string modelName, StudioAsset asset, bool parallel)
    {
        asset = OmitAnimationWindows(asset);
        ValidateAnimationLayers(asset);
        if (asset.Clips.Length > 0 && asset.Bones.Length > 255)
            throw new FormatException("TF|2 animation tracks support at most 255 bones.");
        StudioBodyGroup[] groups = asset.BodyGroups ??
            [new StudioBodyGroup("body", [new StudioBodyOption("reference.smd", asset.Corners)])];
        var (geometry, materials, corners) = TfBuildGeometry(groups, asset.Lods ?? [],
            asset.SkinGroup, asset.MaterialPaths);
        TfMesh[] meshes = geometry.SelectMany(group => group.Options)
            .SelectMany(option => option.Meshes).ToArray();

        string internalName = modelName.Replace('\\', '/');
        if (internalName.StartsWith("models/", StringComparison.OrdinalIgnoreCase))
            internalName = internalName[7..];
        if (!internalName.EndsWith(".mdl", StringComparison.OrdinalIgnoreCase))
            internalName += ".mdl";
        float[] distances = [0, .. (asset.Lods ?? []).Select(level => level.Distance)];
        if (corners.Length == 0)
        {
            // A model of animations has no bodies, materials or vertex data, the same as the game's own ones.
            var posed = new Matrix4x4[asset.Bones.Length];
            var resolved = new bool[asset.Bones.Length];
            for (int i = 0; i < posed.Length; i++)
                TfBindMatrix(i, asset.Bones, posed, resolved);
            var joints = TfBounds(posed.Select(bone => new Corner(bone.Translation, Vector3.UnitZ, default, ""))
                .ToArray());
            return new Dictionary<string, byte[]>
            {
                [".mdl"] = TfMdl(internalName, asset, geometry, materials, joints.Low, joints.High, [], [])
            };
        }
        var bounds = TfBounds(corners);
        byte[] vtx;
        byte[] vvd;
        if (corners.Length >= 4096 && parallel)
        {
            Task<byte[]> topology = Task.Run(() => TfVtx(geometry, distances, asset.StaticProp));
            Task<byte[]> vertices = Task.Run(() => TfVvd(meshes, corners.Length, distances.Length));
            Task.WhenAll(topology, vertices).GetAwaiter().GetResult();
            vtx = topology.Result;
            vvd = vertices.Result;
        }
        else
        {
            vtx = TfVtx(geometry, distances, asset.StaticProp);
            vvd = TfVvd(meshes, corners.Length, distances.Length);
        }
        byte[] mdl = TfMdl(internalName, asset, geometry, materials, bounds.Low, bounds.High, vtx, vvd);
        return new Dictionary<string, byte[]> { [".mdl"] = mdl };
    }

    // The vertices of every detail level follow each other. A range per level says which ones it draws.
    private sealed record TfMesh(int Slot, Corner[] Corners, (int Start, int Count)[] Levels);
    private sealed record TfOption(string Name, TfMesh[] Meshes, int VertexStart, int VertexCount);
    private sealed record TfGroup(string Name, TfOption[] Options, int SelectionBase);
    private sealed record TfMaterials(string[] Names, string[] Paths, ushort[][] Families);

    private static (TfGroup[] Groups, TfMaterials Materials, Corner[] Corners) TfBuildGeometry(
        StudioBodyGroup[] bodies, StudioLod[] lods, StudioSkinGroup? skins, string[]? paths)
    {
        if (lods.Any(level => level.Bodies.Length != bodies.Length))
            throw new FormatException("A detail level does not have the same body groups as the model.");

        static string MaterialName(string name)
        {
            if (string.IsNullOrEmpty(name))
                throw new FormatException("TF|2 material names must be nonempty.");
            return name.Replace('\\', '/');
        }

        string[][] families = skins?.Families ?? [Array.Empty<string>()];
        int explicitSlots = families[0].Length;
        if (families.Any(row => row.Length != explicitSlots))
            throw new FormatException("TF|2 skin rows must have matching slot counts.");
        var order = families[0].Select(MaterialName).ToList();
        var slots = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < order.Count; i++)
            if (!slots.TryAdd(order[i], i))
                throw new FormatException("TF|2 texturegroup repeats a default material slot.");

        var groups = new TfGroup[bodies.Length];
        var corners = new List<Corner>();
        int selection = 1;
        for (int b = 0; b < bodies.Length; b++)
        {
            StudioBodyGroup body = bodies[b];
            if (body.Options.Length == 0)
                throw new FormatException($"Body group {body.Name} is empty.");
            var options = new TfOption[body.Options.Length];
            for (int m = 0; m < options.Length; m++)
            {
                StudioBodyOption option = body.Options[m];
                Corner[][] levels = [option.Corners, .. lods.Select(level => level.Bodies[b].Options[m].Corners)];
                if (levels.Any(level => level.Length % 3 != 0)
                    || levels.Sum(level => (long)level.Length) > MaxDecodedCorners - corners.Count)
                    throw new FormatException($"{option.Name} has more triangles than fit in memory.");
                var grouped = new Dictionary<int, List<(List<Corner> Corners, (int Start, int Count)[] Levels)>>();
                for (int level = 0; level < levels.Length; level++)
                    for (int i = 0; i < levels[level].Length; i += 3)
                    {
                        string material = MaterialName(levels[level][i].Material);
                        if (!slots.TryGetValue(material, out int slot))
                        {
                            slot = order.Count;
                            slots.Add(material, slot);
                            order.Add(material);
                        }
                        if (!grouped.TryGetValue(slot, out var parts))
                            grouped.Add(slot, parts = []);
                        // Triangles state their vertices in 16 bits, so a larger mesh continues in another one.
                        if (parts.Count == 0 || parts[^1].Corners.Count + 3 > ushort.MaxValue)
                            parts.Add(([], new (int, int)[levels.Length]));
                        var (list, ranges) = parts[^1];
                        if (ranges[level].Count == 0)
                            ranges[level].Start = list.Count;
                        ranges[level].Count += 3;
                        list.Add(levels[level][i]);
                        list.Add(levels[level][i + 1]);
                        list.Add(levels[level][i + 2]);
                    }
                TfMesh[] meshes = grouped.SelectMany(entry => entry.Value
                    .Select(part => new TfMesh(entry.Key, part.Corners.ToArray(), part.Levels))).ToArray();
                int first = corners.Count;
                foreach (var mesh in meshes)
                    corners.AddRange(mesh.Corners);
                options[m] = new TfOption(option.Name, meshes, first, corners.Count - first);
            }
            groups[b] = new TfGroup(body.Name, options, selection);
            selection = checked(selection * options.Length);
        }
        if (corners.Count == 0)
            groups = [];

        var names = new List<string>();
        var materialIds = new Dictionary<string, ushort>(StringComparer.OrdinalIgnoreCase);
        var refs = new ushort[families.Length][];
        for (int f = 0; f < families.Length; f++)
        {
            refs[f] = new ushort[order.Count];
            for (int slot = 0; slot < order.Count; slot++)
            {
                string name = f == 0 || slot >= explicitSlots ? order[slot] : MaterialName(families[f][slot]);
                if (!materialIds.TryGetValue(name, out ushort materialId))
                {
                    if (names.Count > ushort.MaxValue)
                        throw new FormatException("A TF|2 model can name up to 65,536 materials.");
                    materialIds.Add(name, materialId = (ushort)names.Count);
                    names.Add(name);
                }
                refs[f][slot] = materialId;
            }
        }
        string[] folders = (paths ?? []).Select(path => path.Replace('\\', '/'))
            .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        return (groups, new TfMaterials(names.ToArray(), folders.Length == 0 ? [string.Empty] : folders, refs),
            corners.ToArray());
    }


    static (Vector3 Low, Vector3 High) TfBounds(ReadOnlySpan<Corner> corners)
    {
        Vector3 low = corners[0].Position;
        Vector3 high = low;
        foreach (var corner in corners)
        {
            low = Vector3.Min(low, corner.Position);
            high = Vector3.Max(high, corner.Position);
        }
        return (low, high);
    }

    static byte[] TfMdl(string modelName, StudioAsset asset, TfGroup[] geometry, TfMaterials materials,
        Vector3 low, Vector3 high, byte[] vtx, byte[] vvd)
    {
        using var mdl = new TfBuffer();
        const int headerBytes = 716;
        const int boneBytes = 244;
        const int animBytes = 92;
        const int sequenceBytes = 232;
        const int modelBytes = 148;
        const int meshBytes = 116;
        const int materialBytes = 44;

        mdl.Reserve(headerBytes);
        mdl.Int(0x00, 0x54534449); // IDST
        mdl.Int(0x04, 53);
        mdl.FixedString(0x10, modelName, 64);
        mdl.Vector(0x60, low * 0.5f + high * 0.5f);
        mdl.Vector(0x6c, low);
        mdl.Vector(0x78, high);
        mdl.Vector(0x84, low);
        mdl.Vector(0x90, high);
        mdl.Int(0x9c, (asset.StaticProp ? 0x11 : 0x01) | (asset.Metadata?.Flags ?? 0));
        mdl.Float(0x14c, asset.Collision?.Mass ?? 1);
        mdl.Int(0x150, 1); // CONTENTS_SOLID
        mdl.Float(0x168, -1);

        int sourceNames = mdl.Reserve(4);
        mdl.Int(0x17c, sourceNames);
        StudioBone[] bones = asset.Bones;
        var boneEuler = bones.Select(bone => TfEuler(bone.Bind.Rotation)).ToArray();
        StudioClip[] animations = TfFlattenClips(asset.Clips);
        Vector3[][][] rotationTracks = TfPrepareRotations(animations, bones, boneEuler,
            out Vector3[] rotationScales, out Vector3[] scaleScales);
        int boneTable = mdl.Reserve(checked(bones.Length * boneBytes));
        int byName = mdl.Reserve(bones.Length);
        mdl.Align(4);
        mdl.Int(0xa0, bones.Length);
        mdl.Int(0xa4, boneTable);
        mdl.Int(0x160, byName);

        var world = new Matrix4x4[bones.Length];
        var visited = new bool[bones.Length];
        for (int i = 0; i < bones.Length; i++)
            TfBindMatrix(i, bones, world, visited);
        int sorted = 0;
        foreach (int index in Enumerable.Range(0, bones.Length)
                     .OrderBy(i => bones[i].Name, StringComparer.OrdinalIgnoreCase))
            mdl.Byte(byName + sorted++, (byte)index);

        bool[] ikBones = CollectIkBones(bones, asset.IkChains);
        int[] usage = BoneUsage(asset);
        for (int i = 0; i < bones.Length; i++)
        {
            StudioBone source = bones[i];
            int bone = boneTable + i * boneBytes;
            mdl.Int(bone + 4, source.Parent);
            for (int offset = 8; offset <= 28; offset += 4)
                mdl.Int(bone + offset, -1);
            mdl.Vector(bone + 0x20, source.Bind.Position);
            mdl.Quaternion(bone + 0x2c, source.Bind.Rotation);
            mdl.Vector(bone + 0x3c, boneEuler[i]);
            mdl.Vector(bone + 0x48, source.Bind.Scale ?? Vector3.One);
            mdl.Vector(bone + 0x60, rotationScales[i]);
            mdl.Vector(bone + 0x6c, scaleScales[i]);
            if (!Matrix4x4.Invert(world[i], out Matrix4x4 inv))
                throw new FormatException("TF|2 bind matrices must be invertible.");
            mdl.Vector(bone + 0x78, new(inv.M11, inv.M21, inv.M31));
            mdl.Float(bone + 0x84, inv.M41);
            mdl.Vector(bone + 0x88, new(inv.M12, inv.M22, inv.M32));
            mdl.Float(bone + 0x94, inv.M42);
            mdl.Vector(bone + 0x98, new(inv.M13, inv.M23, inv.M33));
            mdl.Float(bone + 0xa4, inv.M43);
            mdl.Quaternion(bone + 0xa8, source.Bind.Rotation);
            // 0x0003fc00: all vertex LOD use bits.
            mdl.Int(bone + 0xb8,
                0x0003fc00 | usage[i] | (ikBones[i] ? 0x20 : 0));
            int physicsSolid = asset.Collision is { } physics ? PhysicsSolidForBone(physics, i, bones) : -1;
            mdl.Int(bone + 0xc4, physicsSolid);
            mdl.Int(bone + 0xcc, asset.Metadata?.Masks.GetValueOrDefault(source.Name, asset.Metadata.Contents) ?? 1);
            mdl.Short(bone + 0xd4, ushort.MaxValue); // no collision shape
        }

        WriteTfBoneProcedures(mdl, asset, boneTable);
        WriteNativeAttachments(asset, mdl.Reserve, mdl.Int, mdl.Float, mdl.String, 53);
        int hitboxSet = mdl.Reserve(12);
        mdl.Int(0xac, hitboxSet);
        mdl.Int(0xb0, 1);
        mdl.Int(0xb4, hitboxSet);
        mdl.Int(hitboxSet + 8, 12);
        WriteIkChains(53, asset.IkChains, asset.Bones.Length, mdl.Reserve, mdl.Int, mdl.Float, mdl.String);
        WriteTransitionTable(53, asset.Transitions, mdl.Reserve, mdl.Int, mdl.Byte, mdl.String);
        mdl.Align(4);
        TfWriteAnimations(mdl, asset, animations, animBytes, sequenceBytes,
            rotationTracks, rotationScales, scaleScales);

        int bodies = mdl.Reserve(checked(geometry.Length * 16));
        mdl.Int(0xec, geometry.Length);
        mdl.Int(0xf0, bodies);
        int meshId = 0;
        for (int groupIndex = 0; groupIndex < geometry.Length; groupIndex++)
        {
            TfGroup group = geometry[groupIndex];
            int body = bodies + 16 * groupIndex;
            int models = mdl.Reserve(checked(group.Options.Length * modelBytes));
            mdl.Int(body, mdl.String(group.Name) - body);
            mdl.Align(4);
            mdl.Int(body + 4, group.Options.Length);
            mdl.Int(body + 8, group.SelectionBase);
            mdl.Int(body + 12, models - body);
            for (int modelIndex = 0; modelIndex < group.Options.Length; modelIndex++)
            {
                TfOption option = group.Options[modelIndex];
                int model = models + modelBytes * modelIndex;
                int meshTable = mdl.Reserve(checked(option.Meshes.Length * meshBytes));
                mdl.FixedString(model, option.Name, 64, reserveTerminator: false);
                mdl.Int(model + 0x48, option.Meshes.Length);
                mdl.Int(model + 0x4c, meshTable - model);
                mdl.Int(model + 0x50, option.VertexCount);
                mdl.Int(model + 0x54, checked(option.VertexStart * 48));
                mdl.Int(model + 0x58, checked(option.VertexStart * 16));
                int meshVertexBase = 0;
                for (int i = 0; i < option.Meshes.Length; i++)
                {
                    int mesh = meshTable + i * meshBytes;
                    TfMesh section = option.Meshes[i];
                    var vertices = section.Corners;
                    var meshBounds = TfBounds(vertices);
                    mdl.Int(mesh, section.Slot);
                    mdl.Int(mesh + 4, model - mesh);
                    mdl.Int(mesh + 8, vertices.Length);
                    mdl.Int(mesh + 12, meshVertexBase);
                    mdl.Int(mesh + 32, meshId++);
                    mdl.Vector(mesh + 36, meshBounds.Low * 0.5f + meshBounds.High * 0.5f);
                    for (int lod = 0; lod < 8; lod++)
                        mdl.Int(mesh + 52 + lod * 4, vertices.Length); // every level keeps all vertices loaded
                    meshVertexBase += vertices.Length;
                }
            }
        }

        int materialTable = mdl.Reserve(checked(materials.Names.Length * materialBytes));
        int searchFolders = mdl.Reserve(checked(materials.Paths.Length * 4));
        int slots = materials.Families[0].Length;
        int skins = mdl.Reserve(checked(materials.Families.Length * slots * 2));
        mdl.Align(4);
        mdl.Int(0xd0, materials.Names.Length);
        mdl.Int(0xd4, materialTable);
        mdl.Int(0xd8, materials.Paths.Length);
        mdl.Int(0xdc, searchFolders);
        mdl.Int(0xe0, slots);
        mdl.Int(0xe4, materials.Families.Length);
        mdl.Int(0xe8, skins);
        for (int f = 0; f < materials.Families.Length; f++)
            for (int j = 0; j < slots; j++)
                mdl.Short(skins + 2 * (f * slots + j), materials.Families[f][j]);
        mdl.Int(0x13c, mdl.Length);
        mdl.Int(0x184, mdl.Length);

        int empty = mdl.String("");
        int surface = mdl.String(asset.Metadata?.Surface ?? "default");
        mdl.Int(0x0c, mdl.String(modelName));
        mdl.Int(0x138, surface);
        mdl.Int(0x1a8, empty);
        for (int i = 0; i < bones.Length; i++)
        {
            int bone = boneTable + i * boneBytes;
            mdl.Int(bone, mdl.String(bones[i].Name) - bone);
            int boneSurface = asset.Metadata?.Surfaces.TryGetValue(bones[i].Name, out var prop) == true
                ? mdl.String(prop) : surface;
            mdl.Int(bone + 0xc8, boneSurface - bone);
        }
        mdl.Int(hitboxSet, surface - hitboxSet);
        for (int i = 0; i < materials.Paths.Length; i++)
            mdl.Int(searchFolders + 4 * i, mdl.String(materials.Paths[i]));
        for (int i = 0; i < materials.Names.Length; i++)
        {
            int material = materialTable + i * materialBytes;
            mdl.Int(material, mdl.String(materials.Names[i]) - material);
        }
        mdl.Align(4);

        WriteModelMetadata(asset, 53, size => { mdl.Align(4); return mdl.Reserve(size); },
            mdl.Int, mdl.Vector, mdl.String);
        mdl.Align(4);
        int physicsOffset = 0;
        if (asset.Collision is { } collision)
        {
            byte[] physics = EncodeTfCollision(collision, bones);
            physicsOffset = mdl.Append(physics);
            mdl.Int(0x1b8, physicsOffset);
            mdl.Int(0x1c8, physics.Length);
            mdl.Align(4);
        }

        int vtxOffset = mdl.Append(vtx);
        int vvdOffset = mdl.Append(vvd);
        if (vtx.Length != 0)
        {
            mdl.Int(0x1ac, vtxOffset);
            mdl.Int(0x1b0, vvdOffset);
            mdl.Int(0x1bc, vtx.Length);
            mdl.Int(0x1c0, vvd.Length);
        }
        mdl.Int(0x1cc, vtxOffset);
        if (asset.Metadata is not { Followers.Count: > 0 })
            mdl.Int(0x1d8, vtxOffset); // Empty bone follower list.
        mdl.Int(0x50, mdl.Length);

        byte[] output = mdl.ToArray();
        int checksum = BinaryPrimitives.ReadInt32LittleEndian(SHA256.HashData(output));
        BinaryPrimitives.WriteInt32LittleEndian(output.AsSpan(8), checksum);
        if (vtx.Length != 0)
        {
            BinaryPrimitives.WriteInt32LittleEndian(output.AsSpan(vtxOffset + 16), checksum);
            BinaryPrimitives.WriteInt32LittleEndian(output.AsSpan(vvdOffset + 8), checksum);
        }
        if (physicsOffset != 0)
            BinaryPrimitives.WriteInt32LittleEndian(output.AsSpan(physicsOffset + 12), checksum);
        return output;
    }

    static byte[] TfVtx(TfGroup[] geometry, float[] distances, bool staticProp)
    {
        using var vtx = new TfBuffer();
        vtx.Reserve(36);
        int bodies = vtx.Reserve(checked(geometry.Length * 8));
        vtx.Int(0, 7);
        vtx.Int(4, 24);
        vtx.Short(8, 160);
        vtx.Short(10, 9);
        vtx.Int(12, 3);
        vtx.Int(20, distances.Length);
        vtx.Int(28, geometry.Length);
        vtx.Int(32, bodies);
        for (int group = 0; group < geometry.Length; group++)
        {
            int body = bodies + group * 8;
            TfOption[] options = geometry[group].Options;
            int models = vtx.Reserve(checked(options.Length * 8));
            vtx.Int(body, options.Length);
            vtx.Int(body + 4, models - body);
            for (int i = 0; i < options.Length; i++)
            {
                int model = models + i * 8;
                int lods = vtx.Reserve(12 * distances.Length);
                vtx.Int(model, distances.Length);
                vtx.Int(model + 4, lods - model);
                for (int level = 0; level < distances.Length; level++)
                {
                    vtx.Float(lods + 12 * level + 8, distances[level]);
                    TfWriteVtxMeshes(vtx, lods + 12 * level, options[i].Meshes, level, staticProp);
                }
            }
        }
        vtx.Int(24, vtx.Reserve(8 * distances.Length)); // an empty material replacement list per level
        return vtx.ToArray();
    }

    private static void TfWriteVtxMeshes(TfBuffer vtx, int lod, TfMesh[] meshes, int level, bool staticProp)
    {
        const int meshBytes = 9;
        const int stripGroupBytes = 33;
        const int stripBytes = 35;
        const int stripVertexBytes = 9;
        int meshTable = vtx.Reserve(checked(meshes.Length * meshBytes));
        int groupTable = vtx.Reserve(checked(meshes.Length * stripGroupBytes));
        int stripTable = vtx.Reserve(checked(meshes.Length * stripBytes));
        vtx.Int(lod, meshes.Length);
        vtx.Int(lod + 4, meshTable - lod);
        for (int i = 0; i < meshes.Length; i++)
        {
            var (start, count) = meshes[i].Levels[level];
            if (count == 0)
                continue; // the level does not draw this mesh
            int mesh = meshTable + i * meshBytes;
            int group = groupTable + i * stripGroupBytes;
            int strip = stripTable + i * stripBytes;
            int vertices = vtx.Reserve(checked(count * stripVertexBytes));
            int indices = vtx.Reserve(checked(count * 2));

            vtx.Int(mesh, 1);
            vtx.Int(mesh + 4, group - mesh);
            vtx.Int(group, count);
            vtx.Int(group + 4, vertices - group);
            vtx.Int(group + 8, count);
            vtx.Int(group + 12, indices - group);
            vtx.Int(group + 16, 1);
            vtx.Int(group + 20, strip - group);
            if (staticProp)
                vtx.Byte(group + 24, 2); // hardware group
            vtx.Int(strip, count);
            vtx.Int(strip + 8, count);
            vtx.Byte(strip + 18, 1); // triangle list
            for (int vertexIndex = 0; vertexIndex < count; vertexIndex++)
            {
                int vertex = vertices + vertexIndex * stripVertexBytes;
                vtx.Short(vertex + 4, (ushort)(start + vertexIndex));
                BoneWeight[] weights = TfWeights(meshes[i].Corners[start + vertexIndex]);
                vtx.Byte(vertex + 3, (byte)weights.Length);
                for (int j = 0; j < weights.Length; j++)
                {
                    vtx.Byte(vertex + j, (byte)j);
                    vtx.Byte(vertex + 6 + j, checked((byte)weights[j].Bone));
                }
            }
            for (int vertexIndex = 0; vertexIndex < count; vertexIndex += 3)
            {
                int index = indices + vertexIndex * 2;
                vtx.Short(index, (ushort)vertexIndex);
                vtx.Short(index + 2, (ushort)(vertexIndex + 2));
                vtx.Short(index + 4, (ushort)(vertexIndex + 1));
            }
        }
    }

    static byte[] TfVvd(TfMesh[] meshes, int vertexCount, int levels)
    {
        using var vvd = new TfBuffer();
        const int vertexBytes = 48;
        const int tangentBytes = 16;
        vvd.Reserve(64);
        int vertices = vvd.Reserve(checked(vertexCount * vertexBytes));
        int tangents = vvd.Reserve(checked(vertexCount * tangentBytes));
        vvd.Int(0, 0x56534449); // IDSV
        vvd.Int(4, 4);
        vvd.Int(12, levels);
        for (int lod = 0; lod < 8; lod++)
            vvd.Int(16 + lod * 4, vertexCount);
        vvd.Int(52, vertices);
        vvd.Int(56, vertices);
        vvd.Int(60, tangents);

        int vertexIndex = 0;
        foreach (var mesh in meshes)
        {
            for (int i = 0; i < mesh.Corners.Length; i += 3)
            {
                var a = mesh.Corners[i];
                var b = mesh.Corners[i + 1];
                var c = mesh.Corners[i + 2];
                Vector3 edge1 = b.Position - a.Position;
                Vector3 edge2 = c.Position - a.Position;
                Vector2 uv1 = b.Uv - a.Uv;
                Vector2 uv2 = c.Uv - a.Uv;
                float determinant = uv1.X * uv2.Y - uv1.Y * uv2.X;
                Vector3 tangent = Vector3.Zero;
                Vector3 bitangent = Vector3.Zero;
                if (float.IsFinite(determinant) && MathF.Abs(determinant) > 1e-12f)
                {
                    tangent = (edge1 * uv2.Y - edge2 * uv1.Y) / determinant;
                    bitangent = (edge2 * uv1.X - edge1 * uv2.X) / determinant;
                }
                for (int j = 0; j < 3; j++, vertexIndex++)
                {
                    var corner = mesh.Corners[i + j];
                    Vector3 normal = Vector3.Normalize(corner.Normal);
                    Vector3 projected = tangent - normal * Vector3.Dot(normal, tangent);
                    float length = projected.LengthSquared();
                    if (!float.IsFinite(length) || length <= 1e-12f)
                    {
                        Vector3 axis = MathF.Abs(normal.Z) < 0.9f ? Vector3.UnitZ : Vector3.UnitY;
                        projected = Vector3.Cross(normal, axis);
                    }
                    projected = Vector3.Normalize(projected);
                    float sign = Vector3.Dot(Vector3.Cross(normal, projected), bitangent) < 0 ? -1 : 1;

                    int vertex = vertices + vertexIndex * vertexBytes;
                    BoneWeight[] weights = TfWeights(corner);
                    vvd.Byte(vertex + 15, (byte)weights.Length);
                    for (int k = 0; k < weights.Length; k++)
                    {
                        vvd.Float(vertex + 4 * k, weights[k].Weight);
                        vvd.Byte(vertex + 12 + k, checked((byte)weights[k].Bone));
                    }
                    vvd.Vector(vertex + 16, corner.Position);
                    vvd.Vector(vertex + 28, normal);
                    vvd.Float(vertex + 40, corner.Uv.X);
                    vvd.Float(vertex + 44, corner.Uv.Y);
                    int tangentIndex = tangents + vertexIndex * tangentBytes;
                    vvd.Vector(tangentIndex, projected);
                    vvd.Float(tangentIndex + 12, sign);
                }
            }
        }
        return vvd.ToArray();
    }

    private static readonly BoneWeight[] TfRootWeight = [new(0, 1)];

    private static BoneWeight[] TfWeights(Corner corner)
    {
        BoneWeight[] weights = corner.Weights ?? TfRootWeight;
        if (weights.Length == 0)
            throw new FormatException("A vertex follows no bone.");
        if (weights.Length <= 3)
            return weights;
        // A TF|2 vertex stores 3 bones, so the strongest ones share the whole weight.
        BoneWeight[] kept = weights.OrderByDescending(weight => weight.Weight).Take(3).ToArray();
        float total = kept.Sum(weight => weight.Weight);
        return kept.Select(weight => weight with { Weight = weight.Weight / total }).ToArray();
    }

    private static void TfBindMatrix(int index, StudioBone[] bones, Matrix4x4[] world, bool[] written)
    {
        if (written[index])
            return;
        StudioBone bone = bones[index];
        Matrix4x4 local = Matrix4x4.CreateScale(bone.Bind.Scale ?? Vector3.One)
            * Matrix4x4.CreateFromQuaternion(bone.Bind.Rotation)
            * Matrix4x4.CreateTranslation(bone.Bind.Position);
        if (bone.Parent >= 0)
        {
            TfBindMatrix(bone.Parent, bones, world, written);
            local *= world[bone.Parent];
        }
        world[index] = local;
        written[index] = true;
    }

    private static Vector3 TfEuler(Quaternion q)
    {
        float sinY = 2 * (q.W * q.Y - q.Z * q.X);
        if (MathF.Abs(sinY) >= 0.9999999f)
            return new(2 * MathF.Atan2(q.X, q.W), MathF.CopySign(MathF.PI / 2, sinY), 0);
        return new(
            MathF.Atan2(2 * (q.W * q.X + q.Y * q.Z), 1 - 2 * (q.X * q.X + q.Y * q.Y)),
            MathF.Asin(sinY),
            MathF.Atan2(2 * (q.W * q.Z + q.X * q.Y), 1 - 2 * (q.Y * q.Y + q.Z * q.Z)));
    }

    private static StudioClip[] TfFlattenClips(StudioClip[] clips)
    {
        var animations = new List<StudioClip>();
        foreach (StudioClip clip in clips)
        {
            animations.Add(clip with
            {
                Blend = null,
                Native = clip.Native is { } primary
                    ? primary with { Animations = primary.Animations is { } rows ? [rows[0]] : null }
                    : null
            });
            if (clip.Blend is not { } blend)
                continue;
            int cellCount = checked(blend.Width * blend.Height);
            if (blend.Width < 1 || blend.Height < 1 || cellCount < 1
                || blend.AdditionalFrames.Length != cellCount - 1)
                throw new FormatException("Invalid TF|2 blend grid.");
            if (blend.AdditionalFrames.Any(cell => cell.Length != clip.Frames.Length))
                throw new FormatException("All TF|2 blend grid cells must have the same frame count.");
            for (int i = 0; i < blend.AdditionalFrames.Length; i++)
                animations.Add(clip with
                {
                    Name = $"{clip.Name}_blend_{i + 1}",
                    Frames = blend.AdditionalFrames[i],
                    RootMotion = blend.AdditionalMotion?[i] ?? clip.RootMotion,
                    Blend = null,
                    Native = clip.Native is { } native
                        ? native with { Animations = native.Animations is { } cellRows ? [cellRows[i + 1]] : null }
                        : null
                });
        }
        // Sequences state their animations in 16 bits.
        if (animations.Count > short.MaxValue)
            throw new FormatException("A TF|2 model holds up to 32,767 animations.");
        return animations.ToArray();
    }

    private static void TfWriteAnimations(TfBuffer mdl, StudioAsset asset, StudioClip[] authoredAnimations,
        int animBytes, int sequenceBytes, Vector3[][][] rotationTracks,
        Vector3[] rotationScales, Vector3[] scaleScales)
    {
        const int framesPerSection = 1024;
        StudioClip[] clips = asset.Clips.Length == 0
            ? [new("ref", 30, false, [asset.Bones.Select(bone => bone.Bind).ToArray()])]
            : asset.Clips;
        var boxes = SequenceBoneBoxes(asset.Bones, asset.Corners);
        StudioClip[] anims = authoredAnimations.Length == 0 ? clips : authoredAnimations;
        int animations = mdl.Reserve(checked(animBytes * anims.Length));
        int sequences = mdl.Reserve(checked(sequenceBytes * clips.Length));
        mdl.Int(0xb8, anims.Length);
        mdl.Int(0xbc, animations);
        mdl.Int(0xc0, clips.Length);
        mdl.Int(0xc4, sequences);
        var axisByName = new Dictionary<string, (int Index, float Min, float Max, float Loop)>(
            StringComparer.OrdinalIgnoreCase);
        foreach (var parameter in ResolvePoseParameters(asset))
            axisByName.Add(parameter.Name, (axisByName.Count, parameter.Start, parameter.End, parameter.Loop));
        int paramsTable = mdl.Reserve(checked(axisByName.Count * 20));
        mdl.Int(0x130, axisByName.Count);
        if (axisByName.Count != 0)
            mdl.Int(0x134, paramsTable);
        foreach (var (name, parameter) in axisByName)
        {
            int record = paramsTable + parameter.Index * 20;
            mdl.Int(record, mdl.String(name) - record);
            mdl.Int(record + 4, parameter.Loop == 0 ? 0 : 1);
            mdl.Float(record + 8, parameter.Min);
            mdl.Float(record + 12, parameter.Max);
            mdl.Float(record + 16, parameter.Loop);
        }
        mdl.Align(4);

        for (int index = 0; index < anims.Length; index++)
        {
            StudioClip clip = anims[index];
            int animation = animations + index * animBytes;
            bool hasScale = clip.Frames.Any(frame => frame.Any(pose => pose.Scale is not null));
            mdl.Int(animation, -animation);
            mdl.Int(animation + 4, mdl.String("@" + clip.Name) - animation);
            mdl.Float(animation + 8, clip.Fps);
            mdl.Int(animation + 12, TfClipFlags(clip) | (hasScale ? 0x20000 : 0)
                | (clip.RootMotion is null ? 0 : 0x40000));
            mdl.Int(animation + 16, clip.Frames.Length);
            WriteTfNativeAnimation(mdl, animation, clip.Native?.Animations?[0], clip.Frames.Length,
                asset.Bones.Length);
            mdl.Align(4);
            if (clip.RootMotion is not null)
                TfWriteRootMotion(mdl, animation, clip);

            if (authoredAnimations.Length == 0)
            {
                int track = mdl.Reserve(8);
                mdl.Int(animation + 32, track - animation);
                mdl.Byte(track + 4, 0xff);
            }
            else if (clip.Frames.Length <= framesPerSection)
            {
                mdl.Int(animation + 32, mdl.Length - animation);
                TfWriteAnimatedSection(mdl, asset.Bones, clip, rotationTracks[index], rotationScales, scaleScales,
                    hasScale, 0, clip.Frames.Length);
            }
            else
            {
                // v53 section lookup gives the final frame a dedicated slot.
                int final = clip.Frames.Length - 1;
                int finalSlot = final / framesPerSection + 1;
                int table = mdl.Reserve(checked(4 * (finalSlot + 1)));
                mdl.Int(animation + 52, table - animation);
                mdl.Int(animation + 56, framesPerSection);
                for (int frame = 0; frame < final; frame += framesPerSection)
                {
                    mdl.Int(table + 4 * (frame / framesPerSection), mdl.Length - animation);
                    TfWriteAnimatedSection(mdl, asset.Bones, clip, rotationTracks[index], rotationScales, scaleScales,
                        hasScale, frame, Math.Min(final, frame + framesPerSection));
                }
                if (final % framesPerSection == 0)
                    mdl.Int(table + 4 * (finalSlot - 1), mdl.Length - animation);
                mdl.Int(table + 4 * finalSlot, mdl.Length - animation);
                TfWriteAnimatedSection(mdl, asset.Bones, clip, rotationTracks[index], rotationScales, scaleScales,
                    hasScale, final, clip.Frames.Length);
            }
        }

        int nextAnimation = 0;
        for (int index = 0; index < clips.Length; index++)
        {
            StudioClip clip = clips[index];
            int sequence = sequences + index * sequenceBytes;
            int width = clip.Blend?.Width ?? 1;
            int height = clip.Blend?.Height ?? 1;
            int cells = checked(width * height);
            mdl.Int(sequence, -sequence);
            mdl.Int(sequence + 4, mdl.String(clip.Name) - sequence);
            mdl.Int(sequence + 8, mdl.String("") - sequence);
            mdl.Align(4);
            mdl.Int(sequence + 0x0c, TfClipFlags(clip) |
                (anims.Skip(nextAnimation).Take(cells).Any(animation =>
                    animation.Frames.Any(frame => frame.Any(pose => pose.Scale is not null))) ? 0x20000 : 0) |
                (clip.RootMotion is null ? 0 : 0x40000));
            mdl.Int(sequence + 0x10, -1);
            var (low, high) = SequenceBounds(asset.Bones, boxes, clip);
            mdl.Vector(sequence + 0x20, low);
            mdl.Vector(sequence + 0x2c, high);
            mdl.Int(sequence + 0x38, cells);
            mdl.Int(sequence + 0x44, width);
            mdl.Int(sequence + 0x48, height);
            for (int axis = 0; axis < 2; axis++)
            {
                StudioBlendAxis? param = axis == 0 ? clip.Blend?.X : clip.Blend?.Y;
                mdl.Int(sequence + 0x4c + axis * 4, param is null ? -1 : axisByName[param.Name].Index);
                if (param is not null)
                {
                    mdl.Float(sequence + 0x54 + axis * 4, param.Start);
                    mdl.Float(sequence + 0x5c + axis * 4, param.End);
                }
            }
            mdl.Float(sequence + 0x68, clip.FadeIn);
            mdl.Float(sequence + 0x6c, clip.FadeOut);
            if (clip.Transition is { } transition)
            {
                if (!float.IsFinite(transition.EntryPhase) || !float.IsFinite(transition.ExitPhase))
                    throw new FormatException("TF|2 sequence transition phases must be finite.");
                mdl.Int(sequence + 0x70, TransitionNodeId(asset.Transitions, transition.Entry));
                mdl.Int(sequence + 0x74, TransitionNodeId(asset.Transitions, transition.Exit));
                mdl.Int(sequence + 0x78, transition.Flags);
                mdl.Float(sequence + 0x7c, transition.EntryPhase);
                mdl.Float(sequence + 0x80, transition.ExitPhase);
            }
            mdl.Float(sequence + 0x84, clip.Frames.Length - 1);
            int weight = mdl.Reserve(checked(4 * asset.Bones.Length));
            if (clip.BoneWeights is { } sequenceWeights &&
                (sequenceWeights.Length != asset.Bones.Length || sequenceWeights.Any(value => !float.IsFinite(value))))
                throw new FormatException("TF|2 sequence weight list must contain a finite value for each bone.");
            for (int i = 0; i < asset.Bones.Length; i++)
                mdl.Float(weight + 4 * i, clip.BoneWeights?[i] ?? 1);
            int blend = mdl.Reserve(2 * cells);
            for (int cell = 0; cell < cells; cell++)
                mdl.Short(blend + 2 * cell, checked((ushort)nextAnimation++));
            mdl.Align(4);
            mdl.Int(sequence + 0x1c, weight - sequence);
            mdl.Int(sequence + 0x3c, blend - sequence);
            mdl.Int(sequence + 0x98, weight - sequence);
            mdl.Int(sequence + 0x9c, weight - sequence);
            if (clip.Blend?.X?.Keys is not null || clip.Blend?.Y?.Keys is not null)
            {
                int poseKeys = mdl.Reserve(4 * (width + height));
                mdl.Int(sequence + 0xa0, poseKeys - sequence);
                TfWritePoseKeys(mdl, poseKeys, clip.Blend?.X, width);
                TfWritePoseKeys(mdl, poseKeys + 4 * width, clip.Blend?.Y, height);
            }
            WriteTfNativeSequence(mdl, sequence, clip, asset);
            WriteTfLayers(mdl, sequence, clip, asset);
            WriteIkLocks(53, sequence, clip.IkLocks, mdl.Reserve, mdl.Int, mdl.Float, asset.IkChains?.Length ?? 0);
            if (clip.Native?.KeyValues is null) mdl.Int(sequence + 0xac, mdl.Length - sequence);
            WriteSequenceLabels(53, sequence, clip, mdl.Reserve, mdl.Int, mdl.Byte, mdl.String);
            mdl.Align(4);
        }
    }

    private static void TfWritePoseKeys(TfBuffer mdl, int table, StudioBlendAxis? axis, int count)
    {
        if (axis is null)
            return;
        TfValidatePoseKeys(axis.Keys, count);
        for (int i = 0; i < count; i++)
        {
            float value = axis.Keys is { } keys ? keys[i] :
                count == 1 ? axis.Start : float.Lerp(axis.Start, axis.End, i / (float)(count - 1));
            mdl.Float(table + 4 * i, value);
        }
    }

    private static void TfValidatePoseKeys(float[]? keys, int expected)
    {
        if (keys is null)
            return;
        if (expected < 1 || keys.Length != expected || keys.Any(value => !float.IsFinite(value)))
            throw new FormatException("Invalid TF|2 explicit pose keys.");
        bool ascending = keys[^1] > keys[0];
        for (int i = 1; i < keys.Length; i++)
            if (ascending ? keys[i] <= keys[i - 1] : keys[i] >= keys[i - 1])
                throw new FormatException("TF|2 explicit pose keys must be strictly monotonic.");
    }

    private static int TfClipFlags(StudioClip clip) => (clip.Loop ? 1 : 0)
        | (clip.Additive ? 4 : 0) | (clip.Post ? 0x10 : 0) | (clip.Frames.Length == 1 ? 0x80000 : 0)
        | (clip.Native?.Flags ?? 0) | (clip.Native?.CyclePose is null ? 0 : 0x80);

    private static Vector3[][][] TfPrepareRotations(StudioClip[] clips, StudioBone[] bones, Vector3[] boneEuler,
        out Vector3[] scales, out Vector3[] scaleScales)
    {
        scales = new Vector3[bones.Length];
        scaleScales = new Vector3[bones.Length];
        var tracks = new Vector3[clips.Length][][];
        for (int clipIndex = 0; clipIndex < tracks.Length; clipIndex++)
        {
            StudioClip clip = clips[clipIndex];
            StudioPose[][] frames = clip.Frames;
            bool hasScale = frames.Any(frame => frame.Any(pose => pose.Scale is not null));
            if (frames.Length is 0)
                throw new FormatException("TF|2 animations need at least 1 frame.");
            Vector3[][] eulers = tracks[clipIndex] = new Vector3[frames.Length][];
            Vector3[] previous = clip.Additive ? new Vector3[bones.Length] : (Vector3[])boneEuler.Clone();
            for (int i = 0; i < frames.Length; i++)
            {
                var frame = eulers[i] = new Vector3[bones.Length];
                for (int bone = 0; bone < frame.Length; bone++)
                {
                    Vector3 angles = TfEuler(frames[i][bone].Rotation);
                    for (int axis = 0; axis < 3; axis++)
                        angles[axis] = previous[bone][axis]
                            + MathF.IEEERemainder(angles[axis] - previous[bone][axis], MathF.Tau);
                    previous[bone] = angles;
                    frame[bone] = clip.Additive ? angles : angles - boneEuler[bone];
                    scales[bone] = Vector3.Max(scales[bone], Vector3.Abs(frame[bone]));
                    if (hasScale)
                        scaleScales[bone] = Vector3.Max(scaleScales[bone],
                            Vector3.Abs(TfScaleDelta(clip, bones[bone], frames[i][bone])));
                }
            }
        }
        for (int i = 0; i < scales.Length; i++)
        {
            scales[i] /= 32766;
            scaleScales[i] /= 32766;
        }
        return tracks;
    }

    private static Vector3 TfScaleDelta(StudioClip clip, StudioBone bone, StudioPose pose)
    {
        Vector3 bind = bone.Bind.Scale ?? Vector3.One;
        return clip.Additive ? pose.Scale ?? Vector3.One : (pose.Scale ?? bind) - bind;
    }

    private static void TfWriteAnimatedSection(TfBuffer mdl, StudioBone[] bones, StudioClip clip,
        Vector3[][] rotation, Vector3[] rotScales, Vector3[] scaleScales, bool hasScale, int first, int end)
    {
        StudioPose[][] frames = clip.Frames;
        // Include one following sample so native interpolation can read
        // the last authored sample's successor without leaving the track.
        int count = end - first + 1;
        var positions = new Vector3[count];
        var angles = new Vector3[count];
        var scales = hasScale ? new Vector3[count] : null;
        var samples = new short[count];
        for (int bone = 0; bone < bones.Length; bone++)
        {
            mdl.Align(4);
            int track = mdl.Reserve(32);
            mdl.Byte(track + 4, checked((byte)bone));
            if (clip.Additive)
                mdl.Byte(track + 5, 1);
            Vector3 basePosition = clip.Additive ? Vector3.Zero : bones[bone].Bind.Position;
            float peak = 0;
            for (int entry = 0; entry < count; entry++)
            {
                int frame = Math.Min(first + entry, frames.Length - 1);
                Vector3 position = Vector3.Abs(positions[entry] = frames[frame][bone].Position - basePosition);
                peak = MathF.Max(peak, MathF.Max(position.X, MathF.Max(position.Y, position.Z)));
                angles[entry] = rotation[frame][bone];
                if (scales is not null)
                    scales[entry] = TfScaleDelta(clip, bones[bone], frames[frame][bone]);
            }
            float posScale = peak / 32766;
            mdl.Float(track, posScale);
            TfWriteChannels(mdl, track + 8, angles, rotScales[bone], samples);
            TfWriteChannels(mdl, track + 16, positions, new Vector3(posScale), samples);
            if (scales is not null)
                TfWriteChannels(mdl, track + 22, scales, scaleScales[bone], samples);
            mdl.Align(4);
            if (bone + 1 < bones.Length)
                mdl.Int(track + 28, mdl.Length - track);
        }
    }

    private static void TfWriteRootMotion(TfBuffer mdl, int animation, StudioClip clip)
    {
        Vector4[] motion = clip.RootMotion!;
        if (motion.Length != clip.Frames.Length)
            throw new FormatException($"The movement of {clip.Name} does not have 1 row per frame.");
        int track = mdl.Reserve(24);
        mdl.Int(animation + 28, track - animation);
        var values = new float[motion.Length + 1];
        var samples = new short[values.Length];
        for (int axis = 0; axis < 4; axis++)
        {
            float peak = 0;
            for (int i = 0; i < values.Length; i++)
            {
                float value = motion[Math.Min(i, motion.Length - 1)][axis];
                if (axis == 3)
                    value *= 180 / MathF.PI;
                if (!float.IsFinite(value))
                    throw new FormatException("TF|2 frame movement contains a non-finite sample.");
                values[i] = value;
                peak = MathF.Max(peak, MathF.Abs(value));
            }
            float scale = peak / 32766;
            mdl.Float(track + axis * 4, scale);
            if (scale == 0)
                continue;
            for (int i = 0; i < values.Length; i++)
                samples[i] = TfQuantize(values[i] / scale);
            TfWriteRuns(mdl, track, track + 16 + axis * 2, samples);
        }
        mdl.Align(4);
    }

    private static void TfWriteChannels(TfBuffer mdl, int pointers, Vector3[] values, Vector3 scales, short[] samples)
    {
        for (int axis = 0; axis < 3; axis++)
        {
            if (scales[axis] == 0)
                continue;
            bool any = false;
            for (int i = 0; i < samples.Length; i++)
            {
                samples[i] = TfQuantize(values[i][axis] / scales[axis]);
                any |= samples[i] != 0;
            }
            if (any)
                TfWriteRuns(mdl, pointers, pointers + axis * 2, samples);
        }
    }

    private static short TfQuantize(float value) => (short)Math.Clamp((int)MathF.Round(value), -32767, 32767);

    private static void TfWriteRuns(TfBuffer mdl, int origin, int pointer, short[] samples)
    {
        int offset = mdl.Length - origin;
        if (offset > short.MaxValue)
            throw new FormatException("TF|2 RLE channel offset exceeds its signed 16-bit range.");
        mdl.Short(pointer, (ushort)offset);
        for (int first = 0; first < samples.Length; )
        {
            int total = Math.Min(255, samples.Length - first);
            int valid = total;
            while (valid > 1 && samples[first + valid - 1] == samples[first + valid - 2])
                valid--;
            int run = mdl.Reserve(2 + 2 * valid);
            mdl.Byte(run, (byte)valid);
            mdl.Byte(run + 1, (byte)total);
            for (int i = 0; i < valid; i++)
                mdl.Short(run + 2 + 2 * i, unchecked((ushort)samples[first + i]));
            first += total;
        }
    }

    sealed class TfBuffer : IDisposable
    {
        readonly MemoryStream stream = new();
        public int Length => checked((int)stream.Length);

        public int Reserve(int count)
        {
            int position = Length;
            stream.SetLength(checked(position + count));
            return position;
        }

        public int Append(ReadOnlySpan<byte> data)
        {
            int position = Reserve(data.Length);
            data.CopyTo(stream.GetBuffer().AsSpan(position, data.Length));
            return position;
        }

        public void Align(int alignment)
        {
            Reserve((alignment - Length % alignment) % alignment);
        }

        public void Int(int offset, int value) =>
            BinaryPrimitives.WriteInt32LittleEndian(stream.GetBuffer().AsSpan(offset, 4), value);

        public void Short(int offset, ushort value) =>
            BinaryPrimitives.WriteUInt16LittleEndian(stream.GetBuffer().AsSpan(offset, 2), value);

        public void Float(int offset, float value) => Int(offset, BitConverter.SingleToInt32Bits(value));

        public void Byte(int offset, byte value) => stream.GetBuffer()[offset] = value;

        public void Vector(int offset, Vector3 value)
        {
            Float(offset, value.X);
            Float(offset + 4, value.Y);
            Float(offset + 8, value.Z);
        }

        public void Quaternion(int offset, Quaternion value)
        {
            Vector(offset, new(value.X, value.Y, value.Z));
            Float(offset + 12, value.W);
        }

        public int String(string value)
        {
            int offset = Append(Encoding.UTF8.GetBytes(value));
            Reserve(1);
            return offset;
        }

        public void FixedString(int offset, string value, int size, bool reserveTerminator = true)
        {
            var encoder = Encoding.UTF8.GetEncoder();
            encoder.Convert(value.AsSpan(), stream.GetBuffer().AsSpan(offset, size - (reserveTerminator ? 1 : 0)), true,
                out _, out _, out _);
        }

        public byte[] ToArray() => stream.ToArray();

        public void Dispose() => stream.Dispose();
    }
}

