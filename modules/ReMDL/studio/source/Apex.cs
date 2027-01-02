using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

static partial class StudioCompiler
{
    private const int MaxApexMeshCorners = ushort.MaxValue;
    private const int MaxApexMeshExtraWeights = ushort.MaxValue + 1;

    private sealed record ApexMesh(string Material, Corner[] Corners)
    {
        public List<int> LodCounts {get;} = new();
    }
    private sealed record ApexBody(string Name, ApexBodyOption[] Options);
    private sealed record ApexBodyOption(string Name, ApexMesh[] Meshes);

    private static IReadOnlyDictionary<string, byte[]> EmitApex(string modelName, StudioAsset asset,
        bool autoAnimationAssets = true)
    {
        string route = modelName[..^4] + ".rmdl";
        if (!route.StartsWith("mdl/", StringComparison.OrdinalIgnoreCase))
            route = "mdl/" + route;

        asset = LimitVertexWeights(asset, MaxVertexInfluences, "Season 3");
        Corner[] corners = asset.Corners;
        var bodyGroups = asset.BodyGroups
            ?? [new StudioBodyGroup("body", [new StudioBodyOption(Path.GetFileName(route), corners)])];
        if (bodyGroups.Length < 1 || bodyGroups.Any(part => part.Options.Length < 1))
            throw new FormatException("Apex Season 3 requires at least one bodygroup and one model per bodygroup.");
        int totalCorners = bodyGroups.Sum(part => part.Options.Sum(option => option.Corners.Length));
        if (totalCorners == 0 || totalCorners > MaxDecodedCorners || totalCorners != corners.Length)
            throw new FormatException("Apex Season 3 requires consistent, nonempty geometry within available memory.");
        var lods = asset.Lods ?? [];
        var geometry = corners.Concat(lods.SelectMany(l=>l.Bodies).SelectMany(b=>b.Options).SelectMany(o=>o.Corners));
        bool extendedWeights = geometry.Any(corner => (corner.Weights?.Length ?? 1) > 3);
        foreach (var lod in lods)
            if (lod.Bodies.Length != bodyGroups.Length
                || lod.Bodies.Where((part, index) => part.Options.Length != bodyGroups[index].Options.Length).Any())
                throw new FormatException($"LOD {lod.Distance} does not match the base bodygroup layout.");
        ApexBody[] bodies = bodyGroups.Select((part, b) => new ApexBody(part.Name,
            part.Options.Select((option, o) => new ApexBodyOption(option.Name,
                AddLodMeshes(SplitApexMeshes(option.Corners, extendedWeights),
                    lods.Select(lod => SplitApexMeshes(lod.Bodies[b].Options[o].Corners, extendedWeights))))).ToArray()))
            .ToArray();
        ApexMesh[] meshes = bodies.SelectMany(body => body.Options).SelectMany(option => option.Meshes).ToArray();
        // VG LOD headers store mesh counts and mesh offsets as 16-bit fields.
        if (meshes.Length is 0 or > ushort.MaxValue)
            throw new FormatException($"Apex Season 3 VG supports up to {ushort.MaxValue} meshes after splitting.");

        var allMeshes=new List<ApexMesh>(meshes);
        var distances=new List<float>{0};
        foreach(var lod in lods){
            distances.Add(lod.Distance);
            for(int b=0;b<bodies.Length;b++)for(int o=0;o<bodies[b].Options.Length;o++){
                var original=bodies[b].Options[o].Meshes;
                var replacements=SplitApexMeshes(lod.Bodies[b].Options[o].Corners,extendedWeights)
                    .GroupBy(m=>m.Material,StringComparer.OrdinalIgnoreCase)
                    .ToDictionary(g=>g.Key,g=>new Queue<ApexMesh>(g),StringComparer.OrdinalIgnoreCase);
                foreach(var slot in original){
                    var next=replacements.TryGetValue(slot.Material,out var queue)&&queue.Count>0
                        ?queue.Dequeue():new ApexMesh(slot.Material,[]);
                    slot.LodCounts.Add(next.Corners.Length);
                    allMeshes.Add(next);
                }
            }
        }
        Vector3 min = corners[0].Position;
        Vector3 max = min;
        foreach (Corner corner in geometry)
        {
            min = Vector3.Min(min, corner.Position);
            max = Vector3.Max(max, corner.Position);
            if (MathF.Max(MathF.Abs(corner.Position.X),
                MathF.Max(MathF.Abs(corner.Position.Y), MathF.Abs(corner.Position.Z))) > 1_000_000)
                throw new FormatException("Apex Season 3 vertex position exceeds the supported range.");
        }

        if (asset.Bones.Length is < 1 or > 256)
            throw new FormatException("Apex Season 3 requires between 1 and 256 bones.");
        if (asset.StaticProp && (asset.Bones.Length != 1 || extendedWeights || asset.Clips.Length != 0))
            throw new FormatException("An Apex static prop requires one rigid bone and has no animation clips.");
        byte[] vg = ApexVertexGroup(allMeshes.ToArray(), distances.ToArray(), min, max, asset.Bones.Length,
            !asset.StaticProp, extendedWeights);
        byte[]? phy = asset.Collision is null ? null : EncodeApexCollision(asset.Collision, asset.Bones,
            asset.Metadata?.Surface ?? "default");
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData(vg);
        if (phy is not null)
            hash.AppendData(phy);
        int checksum = BinaryPrimitives.ReadInt32LittleEndian(hash.GetHashAndReset());
        byte[] rmdl = ApexModel(route, asset, bodies, meshes, min, max, extendedWeights, checksum, phy?.Length ?? 0);
        var files = new Dictionary<string, byte[]> { [".rmdl"] = rmdl, [".vg"] = vg };
        if (autoAnimationAssets && asset.Clips.Any(clip => clip.Layers is { Length: > 0 }))
            foreach (var file in EmitApexAnimationSources(modelName, asset, false)) files.Add(file.Key, file.Value);
        if (phy is not null)
        {
            BinaryPrimitives.WriteInt32LittleEndian(phy.AsSpan(12), checksum);
            files.Add(".phy", phy);
        }
        return files;
    }

    /// <summary>
    /// Every LOD stores the same list of meshes. A mesh that only a lower LOD draws, for example a glow card that
    /// replaces details, is an empty mesh in the others.
    /// </summary>
    private static ApexMesh[] AddLodMeshes(ApexMesh[] meshes, IEnumerable<ApexMesh[]> lodMeshes)
    {
        var all = meshes.ToList();
        foreach (var lod in lodMeshes)
            foreach (var group in lod.GroupBy(mesh => mesh.Material, StringComparer.OrdinalIgnoreCase))
            {
                int missing = group.Count()
                    - all.Count(mesh => mesh.Material.Equals(group.Key, StringComparison.OrdinalIgnoreCase));
                for (int i = 0; i < missing; i++)
                    all.Add(new ApexMesh(group.Key, []));
            }
        return all.ToArray();
    }

    private static ApexMesh[] SplitApexMeshes(Corner[] corners, bool extended)
    {
        if (corners.Length % 3 != 0)
            throw new FormatException("Apex Season 3 mesh ends with an incomplete triangle.");
        for (int i = 0; i < corners.Length; i += 3)
        {
            if (!string.Equals(corners[i].Material, corners[i + 1].Material, StringComparison.OrdinalIgnoreCase)
                || !string.Equals(corners[i].Material, corners[i + 2].Material, StringComparison.OrdinalIgnoreCase))
                throw new FormatException("Apex Season 3 triangle corners must share a material.");
        }

        var chunks = new List<ApexMesh>();
        foreach (var material in corners.GroupBy(corner => corner.Material, StringComparer.OrdinalIgnoreCase))
        {
            Corner[] vertices = material.ToArray();
            int first = 0;
            int extra = 0;
            for (int i = 0; i < vertices.Length; i += 3)
            {
                int triangleExtra = 0;
                if (extended)
                {
                    for (int corner = i; corner < i + 3; corner++)
                        triangleExtra += Math.Max(0, (vertices[corner].Weights?.Length ?? 1) - 2);
                }

                if (i - first + 3 > MaxApexMeshCorners || extra + triangleExtra > MaxApexMeshExtraWeights)
                {
                    chunks.Add(new ApexMesh(material.Key, vertices[first..i]));
                    first = i;
                    extra = 0;
                }
                extra += triangleExtra;
            }
            chunks.Add(new ApexMesh(material.Key, first == 0 ? vertices : vertices[first..]));
        }
        return chunks.ToArray();
    }

    private static byte[] ApexModel(string route, StudioAsset asset, ApexBody[] bodies, ApexMesh[] meshes,
        Vector3 min, Vector3 max, bool extendedWeights, int checksum, int physicsSize, bool animationRig = false)
    {
        const int headerSize = 0x224;
        const int boneSize = 184;
        const int sequenceSize = 208;
        const int animationSize = 60;

        using var model = new ApexBuffer();
        model.Reserve(headerSize);
        int empty = model.String("");
        int name = model.String(route);
        int[] boneNames = asset.Bones.Select(bone => model.String(bone.Name)).ToArray();
        int surface = model.String(asset.Metadata?.Surface ?? "default");
        int seqName = model.String("idle");
        int animName = model.String("@idle");
        model.Align(4);

        int boneTable = model.Reserve(checked(boneSize * asset.Bones.Length));
        int boneByName = model.Reserve((asset.Bones.Length + 3) & ~3);
        int linear = asset.StaticProp ? 0 : model.Reserve(28);
        int count = asset.Bones.Length;
        int[] linearBlocks = asset.StaticProp ? [] :
            new[] { 4, 4, 12, 16, 12, 48 }.Select(size => model.Reserve(size * count)).ToArray();
        if (!asset.StaticProp)
        {
            model.Int(linear, count);
            for (int field = 0; field < linearBlocks.Length; field++)
                model.Int(linear + 4 + field * 4, linearBlocks[field] - linear);
        }

        bool[] ikBones = CollectIkBones(asset.Bones, asset.IkChains);
        int[] usage = BoneUsage(asset);
        var solidIds = asset.Collision?.Ragdoll?.Solids.Select((solid, ordinal) => (solid.Bone, ordinal))
            .ToDictionary(item => item.Bone, item => item.ordinal);
        Matrix4x4[] world = new Matrix4x4[count];
        bool[] resolved = new bool[count];
        for (int i = 0; i < count; i++)
        {
            StudioBone source = asset.Bones[i];
            int bone = boneTable + i * boneSize;
            model.Int(bone, boneNames[i] - bone);
            model.Int(bone + 4, source.Parent);
            for (int field = 8; field <= 0x1c; field += 4)
                model.Int(bone + field, -1);
            model.Vec(bone + 0x20, source.Bind.Position);
            model.Quat(bone + 0x2c, source.Bind.Rotation);
            Vector3 angles = EulerFromQuaternion(source.Bind.Rotation);
            model.Vec(bone + 0x3c, angles);
            model.Vec(bone + 0x48, source.Bind.Scale ?? Vector3.One);
            if (!Matrix4x4.Invert(ApexWorld(asset.Bones, i, world, resolved, 0), out Matrix4x4 inverse))
                throw new FormatException("Apex Season 3 bone bind transform is not invertible.");
            model.Matrix(bone + 0x54, inverse);
            int flags = 0x400 | (ikBones[i] ? 0x20 : 0) | usage[i];
            model.Int(bone + 0x94, flags);
            if (solidIds is not null)
            {
                int solid = 0;
                for (int ancestor = i; ancestor != -1; ancestor = asset.Bones[ancestor].Parent)
                    if (solidIds.TryGetValue(ancestor, out int owner))
                    {
                        solid = owner;
                        break;
                    }
                model.Int(bone + 0xa0, solid);
            }
            int boneSurface = asset.Metadata?.Surfaces.TryGetValue(source.Name, out var prop) == true
                ? model.String(prop) : surface;
            model.Int(bone + 0xa4, boneSurface - bone);
            model.Int(bone + 0xa8,
                asset.Metadata?.Masks.GetValueOrDefault(source.Name, asset.Metadata.Contents) ?? 1);
            model.Int(bone + 0xb4, -1);
            if (!asset.StaticProp)
            {
                model.Int(linearBlocks[0] + i * 4, flags);
                model.Int(linearBlocks[1] + i * 4, source.Parent);
                model.Vec(linearBlocks[2] + i * 12, source.Bind.Position);
                model.Quat(linearBlocks[3] + i * 16, source.Bind.Rotation);
                model.Vec(linearBlocks[4] + i * 12, angles);
                model.Matrix(linearBlocks[5] + i * 48, inverse);
            }
        }
        int sorted = 0;
        foreach (int index in Enumerable.Range(0, count)
                     .OrderBy(index => asset.Bones[index].Name, GameNameOrder))
            model.Byte(boneByName + sorted++, (byte)index);

        WriteApexBoneProcedures(model, asset, boneTable, animationRig, linearBlocks);
        WriteNativeAttachments(asset, model.Reserve, model.Int, model.Float, model.String, 54);
        WriteIkChains(54, asset.IkChains, asset.Bones.Length, model.Reserve, model.Int, model.Float, model.String);
        model.Align(4);


        if (asset.Transitions?.ApexRows is { } transitionRows &&
            transitionRows.Any(row => row.Any(edge => edge.Sequence >= asset.Clips.Length)))
            throw new FormatException(
                "An Apex transition references a sequence outside the authored inline clip table.");
        WriteTransitionTable(54, asset.Transitions, model.Reserve, model.Int, model.Byte, model.String);
        model.Align(4);
        var poseParameters = WriteApexPoseParameters(model, asset);
        ValidateAnimationLayers(asset);
        var layerGuids = AnimationLayerGuids(route, asset.Clips);
        model.Align(4);
        int sequenceCount = animationRig ? 0 : Math.Max(1, asset.Clips.Length);
        int seq = model.Reserve(checked(sequenceSize * sequenceCount));
        if (!animationRig && asset.Clips.Length > 0)
        {
            var boxes = SequenceBoneBoxes(asset.Bones, asset.Corners);
            for (int i = 0; i < asset.Clips.Length; i++)
            {
                StudioClip clip = asset.Clips[i];
                int x = clip.Blend?.X is { } xAxis ? poseParameters[xAxis.Name] : -1;
                int y = clip.Blend?.Y is { } yAxis ? poseParameters[yAxis.Name] : -1;
                WriteApexClip(model, seq + i * sequenceSize, asset.Bones, asset.IkChains?.Length ?? 0, clip, boxes, x, y,
                    asset.Transitions, layerGuids, poseParameters);
            }
        }
        else if (!animationRig)
        {
            int blend = model.Reserve(4);
            int anim = model.Reserve(animationSize);
            int track = model.Reserve((count + 7) / 8 * 4);
            int weight = model.Reserve(4 * count);
            model.Int(seq + 0x04, seqName - seq);
            model.Int(seq + 0x08, empty - seq);
            model.Int(seq + 0x0c, 0x80000);
            model.Int(seq + 0x10, -1);
            model.Int(seq + 0x1c, blend - seq);
            model.Vec(seq + 0x20, min);
            model.Vec(seq + 0x2c, max);
            model.Int(seq + 0x3c, blend - seq);
            model.Int(seq + 0x44, 1);
            model.Int(seq + 0x48, 1);
            model.Int(seq + 0x4c, -1);
            model.Int(seq + 0x50, -1);
            model.Float(seq + 0x68, 0.2f);
            model.Float(seq + 0x6c, 0.2f);
            model.Int(seq + 0x98, blend - seq);
            model.Int(seq + 0x9c, weight - seq);
            model.Int(blend, anim - seq);
            model.Int(anim + 0x04, animName - anim);
            model.Float(anim + 0x08, 30);
            model.Int(anim + 0x10, 1);
            model.Int(anim + 0x20, track - anim);
            for (int i = 0; i < count; i++)
                model.Float(weight + i * 4, 1);
        }

        var materialNames = (asset.Materials ?? []).Select(material => material.Name)
            .Concat(meshes.Select(mesh => mesh.Material))
            .Concat(asset.SkinGroup?.Families.SelectMany(row => row) ?? [])
            .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        // Skin-family references are stored as 16-bit material indices.
        if ((!animationRig && materialNames.Length < 1) || materialNames.Length > ushort.MaxValue + 1)
            throw new FormatException($"Apex Season 3 supports up to {ushort.MaxValue + 1} material references.");
        var materialIds = materialNames.Select((material, id) => (material, id))
            .ToDictionary(item => item.material, item => item.id, StringComparer.OrdinalIgnoreCase);
        int body = animationRig ? 0 : WriteApexBodies(model, bodies, materialIds);
        if (!animationRig) WriteApexMaterials(model, asset, materialNames, materialIds, empty);
        int keyValues = model.String("mdlkeyvalue{prop_data{base \"\"}}\n");
        int keyValueSize = model.Length - keyValues;
        model.Align(4);

        model.Text(0, "IDST", 4);
        model.Int(0x04, 54);
        model.Int(0x08, checksum);
        if (physicsSize != 0)
        {
            model.Int(0x1cc, -123456);
            model.Int(0x1dc, physicsSize);
        }
        model.Int(0x0c, name);
        model.Text(0x10, route, 63);
        model.Vec(0x60, (min + max) * 0.5f);
        model.Vec(0x6c, min);
        model.Vec(0x78, max);
        model.Vec(0x84, min);
        model.Vec(0x90, max);
        model.Int(0x9c, 0x800080 | (asset.Metadata?.Flags ?? 0) | (asset.StaticProp ? 0x10 : 0)
            | (extendedWeights ? 0x4000 : 0));
        model.Int(0xa0, count);
        model.Int(0xa4, boneTable);
        model.Int(0xc0, sequenceCount);
        model.Int(0xc4, animationRig ? 0 : seq);
        model.Int(0xec, bodies.Length);
        model.Int(0xf0, body);
        model.Int(0x13c, surface);
        model.Int(0x140, keyValues);
        model.Int(0x144, keyValueSize);
        model.Int(0x154, 1);
        model.Int(0x158, -1); // No included models.
        model.Int(0x164, boneByName);
        model.Float(0x16c, -1);
        model.Int(0x184, empty);
        model.Int(0x18c, linear);
        model.Int(0x194, linear);
        model.Int(0x1bc, empty);
        model.Vec(0x1f0, min);
        model.Vec(0x1fc, max);
        model.Align(4);
        WriteModelMetadata(asset, 54, size => { model.Align(4); return model.Reserve(size); },
            model.Int, model.Vec, model.String);
        WriteHitboxSets(asset, 54, size => { model.Align(4); return model.Reserve(size); },
            model.Int, model.Vec, model.String);
        model.Align(4);
        WriteApexEmbeddedBvh(model, asset.EmbeddedBvh, asset.Bones, boneTable);
        model.Int(0x50, model.Length);
        return model.ToArray();
    }

    private static int WriteApexBodies(ApexBuffer model, ApexBody[] bodies, Dictionary<string, int> materialIds)
    {
        const int bodySize = 16;
        const int modelSize = 136;
        const int meshSize = 92;
        int bodyTable = model.Reserve(bodySize * bodies.Length);
        int modelBase = 1;
        int meshId = 0;
        int allVertices = 0;
        for (int i = 0; i < bodies.Length; i++)
        {
            ApexBody body = bodies[i];
            ValidateBoneName(body.Name);
            int bodyName = model.String(body.Name);
            model.Align(4);
            int submodels = model.Reserve(modelSize * body.Options.Length);
            int row = bodyTable + i * bodySize;
            model.Int(row, bodyName - row);
            model.Int(row + 4, body.Options.Length);
            model.Int(row + 8, modelBase);
            model.Int(row + 12, submodels - row);
            modelBase = checked(modelBase * body.Options.Length);
            for (int option = 0; option < body.Options.Length; option++)
            {
                ApexBodyOption value = body.Options[option];
                int submodel = submodels + option * modelSize;
                model.Int(submodel + 88, checked(allVertices * 48));
                model.Int(submodel + 92, checked(allVertices * 16));
                model.Int(submodel + 128, checked(allVertices * 4));
                model.Int(submodel + 132, checked(allVertices * 8));
                if (value.Meshes.Length == 0)
                    continue;
                int meshTable = model.Reserve(value.Meshes.Length * meshSize);
                if (meshId == 0)
                    model.Int(0x110, meshTable);
                model.Text(submodel, value.Name, 64);
                model.Float(submodel + 72, MathF.Sqrt(value.Meshes.SelectMany(mesh => mesh.Corners)
                    .Select(corner => corner.Position.LengthSquared()).DefaultIfEmpty().Max()));
                model.Int(submodel + 76, value.Meshes.Length);
                model.Int(submodel + 80, meshTable - submodel);
                model.Int(submodel + 84, value.Meshes.Sum(mesh => mesh.Corners.Length));
                int firstVertex = 0;
                for (int k = 0; k < value.Meshes.Length; k++)
                {
                    ApexMesh mesh = value.Meshes[k];
                    int at = meshTable + k * meshSize;
                    model.Int(at, materialIds[mesh.Material]);
                    model.Int(at + 4, submodel - at);
                    model.Int(at + 8, mesh.Corners.Length);
                    model.Int(at + 12, firstVertex);
                    model.Int(at + 32, meshId++);
                    Vector3 center = Vector3.Zero;
                    foreach (Corner corner in mesh.Corners)
                        center += corner.Position;
                    model.Vec(at + 36, center / Math.Max(1, mesh.Corners.Length));
                    for (int lod = 0; lod < 8; lod++)
                    {
                        int lodCorners = lod == 0 || mesh.LodCounts.Count == 0 ? mesh.Corners.Length
                            : mesh.LodCounts[Math.Min(lod, mesh.LodCounts.Count) - 1];
                        model.Int(at + 52 + 4 * lod, lodCorners);
                    }
                    firstVertex += mesh.Corners.Length;
                }
                allVertices += firstVertex;
            }
        }
        return bodyTable;
    }

    private static void WriteApexMaterials(ApexBuffer model, StudioAsset asset, string[] names,
        Dictionary<string, int> ids, int empty)
    {
        const int textureSize = 12;
        var nativeInfo = (asset.Materials ?? [])
            .ToDictionary(material => material.Name, StringComparer.OrdinalIgnoreCase);
        string[] paths = asset.MaterialPaths ?? [""];
        var skin = asset.SkinGroup;
        int count = skin?.Families.Length ?? 1;
        if (count < 1
            || (skin is not null && (skin.Families[0].Length == 0
                || skin.Families.Any(family => family.Length != skin.Families[0].Length)
                || skin.FamilyNames is { } familyNames && familyNames.Length != count)))
            throw new FormatException("Invalid Apex Season 3 texture-group dimensions.");

        int textureTable = model.Reserve(names.Length * textureSize);
        int materialTypes = model.Reserve(names.Length);
        model.Align(4);
        int pathsOffset = model.Reserve(paths.Length * 4);
        for (int i = 0; i < paths.Length; i++)
            model.Int(pathsOffset + i * 4, paths[i].Length == 0 ? empty : model.String(paths[i]));
        model.Align(4);
        int skinBytes = count * names.Length * 2;
        int skins = model.Reserve(skinBytes + (count - 1) * 4);
        for (int family = 0; family < count; family++)
        {
            var familyRefs = new ushort[names.Length];
            for (int i = 0; i < names.Length; i++)
                familyRefs[i] = (ushort)i;
            if (family != 0 && skin is not null)
            {
                var substituted = new Dictionary<int, ushort>();
                for (int i = 0; i < skin.Families[0].Length; i++)
                {
                    int source = ids[skin.Families[0][i]];
                    ushort replacement = (ushort)ids[skin.Families[family][i]];
                    if (substituted.TryGetValue(source, out ushort prior) && prior != replacement)
                        throw new FormatException("Repeated base material has conflicting skin replacements.");
                    substituted[source] = replacement;
                    familyRefs[source] = replacement;
                }
                string? label = skin.FamilyNames?[family];
                if (!string.IsNullOrEmpty(label))
                    ValidateBoneName(label);
                model.Int(skins + skinBytes + (family - 1) * 4,
                    string.IsNullOrEmpty(label) ? empty : model.String(label));
            }
            for (int i = 0; i < names.Length; i++)
                model.UShort(skins + (family * names.Length + i) * 2, familyRefs[i]);
        }

        for (int i = 0; i < names.Length; i++)
        {
            string name = names[i];
            var info = nativeInfo.GetValueOrDefault(name);
            int texture = textureTable + i * textureSize;
            bool unnamed = TryParseApexMaterialGuidName(name, out ulong named);
            ulong guid = info?.Guid ?? (unnamed ? named
                : ApexMaterialGuid(ApexMaterialAssetPath(name, paths)));
            // The game finds a material by this name, so it holds the folder that $cdmaterials gave.
            string route = ApexMaterialAssetPath(name, paths);
            bool joined = !name.Contains('/') && !name.Contains('\\') && ApexMaterialGuid(route) == guid;
            int text = unnamed ? empty : model.String(joined ? route["material/".Length..^".rpak".Length] : name);
            model.Int(texture, text - texture);
            model.ULong(texture + 4, guid);
            model.Byte(materialTypes + i, info?.Type ?? (asset.StaticProp ? (byte)1 : (byte)4));
        }
        model.Int(0xcc, materialTypes);
        model.Int(0xd0, names.Length);
        model.Int(0xd4, textureTable);
        model.Int(0xd8, paths.Length);
        model.Int(0xdc, pathsOffset);
        model.Int(0xe0, names.Length);
        model.Int(0xe4, count);
        model.Int(0xe8, skins);
    }

    private static string ApexMaterialAssetPath(string name, string[] searchPaths)
    {
        if (!name.Contains('/') && searchPaths.FirstOrDefault(path => path.Length > 0) is { } first)
            name = first.TrimEnd('/', '\\') + "/" + name;
        name = name.Replace('\\', '/');
        if (!name.StartsWith("material/", StringComparison.OrdinalIgnoreCase))
            name = "material/" + name;
        return name.EndsWith(".rpak", StringComparison.OrdinalIgnoreCase) ? name : name + ".rpak";
    }

    private static byte[] ApexVertexGroup(ApexMesh[] meshes, float[] distances, Vector3 min, Vector3 max,
        int boneCount, bool weighted, bool extended)
    {
        const int headerSize = 224;
        const int meshSize = 72;
        const int stripSize = 35;
        bool packed = min.X >= -1024 && max.X < 1024 && min.Y >= -1024 && max.Y < 1024
            && min.Z >= -2048 && max.Z < 2048;
        int stride = (packed ? 20 : 24) + (weighted ? 8 : 0);
        long flags = 0x02000A40 | (packed ? 2 : 1) | (weighted ? 0x5000 : 0);
        int count = meshes.Sum(mesh => mesh.Corners.Length);

        using var vg = new ApexBuffer();
        vg.Reserve(headerSize);
        int boneMap = vg.Reserve(weighted ? boneCount : 0);
        for (int i = 0; weighted && i < boneCount; i++)
            vg.Byte(boneMap + i, (byte)i);
        int meshTable = vg.Reserve(meshSize * meshes.Length);
        int indexTable = vg.Reserve(2 * count);
        int vertexTable = vg.Reserve(stride * count);
        int extraBytes = extended ? checked(4 * meshes.Sum(mesh =>
            mesh.Corners.Sum(corner => Math.Max(0, (corner.Weights?.Length ?? 1) - 2)))) : 0;
        int extraTable = vg.Reserve(extraBytes);
        // 1 row for each mesh of a LOD, shared by all LODs: the engine makes room for that many meshes in every LOD and
        // frees that many, also those no LOD filled.
        int slots = meshes.Length / distances.Length;
        int meshMetadata = vg.Reserve(48 * slots);
        int lod = vg.Reserve(8*distances.Length);
        int legacy = vg.Reserve(weighted ? checked(16 * count) : 0);
        int strips = vg.Reserve(stripSize * meshes.Length);
        int rawSize = vg.Length;

        vg.Text(0, "0tVG", 4);
        vg.Int(4, 1);
        vg.Int(12, rawSize);
        vg.Section(16, boneMap, weighted ? boneCount : 0);
        vg.Section(32, meshTable, meshes.Length);
        vg.Section(48, indexTable, count);
        vg.Section(64, vertexTable, stride * count);
        vg.Section(80, extraTable, extraBytes);
        vg.Section(96, meshMetadata, slots);
        vg.Section(112, lod, distances.Length);
        vg.Section(128, legacy, weighted ? count : 0);
        vg.Section(144, strips, meshes.Length);
        for(int level=0;level<distances.Length;level++){
            vg.UShort(lod+8*level,checked((ushort)(slots*level)));
            vg.UShort(lod+8*level+2,checked((ushort)slots));
            vg.Float(lod+8*level+4,distances[level]);
        }

        int first = 0;
        int extraPosition = extraTable;
        for (int i = 0; i < meshes.Length; ++i)
        {
            Corner[] vertices = meshes[i].Corners;
            int mesh = meshTable + meshSize * i;
            if(vertices.Length==0)continue;
            vg.ULong(mesh, (ulong)flags);
            vg.Int(mesh + 8, stride * first);
            vg.Int(mesh + 12, stride);
            vg.Int(mesh + 16, vertices.Length);
            int meshExtraStart = extraPosition;
            if (weighted)
            {
                vg.Int(mesh + 24, meshExtraStart - extraTable);
                vg.Int(mesh + 40, first);
                vg.Int(mesh + 44, vertices.Length);
            }
            vg.Int(mesh + 32, first);
            vg.Int(mesh + 36, vertices.Length);
            vg.Int(mesh + 48, i);
            vg.Int(mesh + 52, 1);

            int strip = strips + stripSize * i;
            vg.Int(strip, vertices.Length);
            vg.Int(strip + 8, vertices.Length);
            vg.Byte(strip + 18, 1); // Triangle list.
            vg.UShort(strip + 16, (ushort)vertices.Max(corner => corner.Weights?.Length ?? 1));

            for (int vertex = 0; vertex < vertices.Length; vertex += 3)
            {
                ApexWriteTriangle(vg, vertices.AsSpan(vertex, 3), packed,
                    vertexTable + stride * (first + vertex), stride, weighted);
                for (int j = 0; weighted && j < 3; j++)
                {
                    int globalVertex = first + vertex + j;
                    ApexWriteWeights(vg, vertices[vertex + j].Weights,
                        vertexTable + stride * globalVertex + (packed ? 8 : 12), legacy + 16 * globalVertex,
                        meshExtraStart, ref extraPosition, extended, boneCount);
                }
                int index = indexTable + 2 * (first + vertex);
                vg.UShort(index, (ushort)vertex);
                vg.UShort(index + 2, (ushort)(vertex + 2));
                vg.UShort(index + 4, (ushort)(vertex + 1));
            }
            vg.Int(mesh + 28, extraPosition - meshExtraStart);
            first += vertices.Length;
        }

        // Season 3's static-prop preload copies the 4 KiB-aligned stream length.
        vg.Align(4096);
        return vg.ToArray();
    }

    private static void ApexWriteTriangle(ApexBuffer vg, ReadOnlySpan<Corner> corners, bool packed,
        int offset, int stride, bool weighted)
    {
        Vector3 edgeA = corners[1].Position - corners[0].Position;
        Vector3 edgeB = corners[2].Position - corners[0].Position;
        Vector2 uvA = corners[1].Uv - corners[0].Uv;
        Vector2 uvB = corners[2].Uv - corners[0].Uv;
        float determinant = uvA.X * uvB.Y - uvB.X * uvA.Y;
        Vector3 tangent = Vector3.Zero;
        Vector3 bitangent = Vector3.Zero;
        if (float.IsFinite(determinant) && MathF.Abs(determinant) > 1e-8f)
        {
            tangent = (uvB.Y * edgeA - uvA.Y * edgeB) / determinant;
            bitangent = (uvA.X * edgeB - uvB.X * edgeA) / determinant;
        }

        for (int i = 0; i < corners.Length; ++i)
        {
            Corner corner = corners[i];
            int target = offset + i * stride;
            if (packed)
            {
                ulong x = (ulong)((corner.Position.X + 1024.0) * 1024);
                ulong y = (ulong)((corner.Position.Y + 1024.0) * 1024);
                ulong z = (ulong)((corner.Position.Z + 2048.0) * 1024);
                vg.ULong(target, x | y << 21 | z << 42);
            }
            else
            {
                vg.Vec(target, corner.Position);
            }

            int normal = target + (packed ? 8 : 12) + (weighted ? 8 : 0);
            vg.Int(normal, unchecked((int)ApexPackNormal(corner.Normal, tangent, bitangent)));
            vg.Float(normal + 4, corner.Uv.X);
            vg.Float(normal + 8, corner.Uv.Y);
        }
    }

    private static Matrix4x4 ApexWorld(StudioBone[] bones, int index, Matrix4x4[] world, bool[] resolved, int depth)
    {
        if (depth >= bones.Length || (uint)index >= bones.Length)
            throw new FormatException("Apex Season 3 has an invalid or cyclic bone hierarchy.");
        if (resolved[index])
            return world[index];
        StudioBone bone = bones[index];
        Matrix4x4 transform = Matrix4x4.CreateScale(bone.Bind.Scale ?? Vector3.One)
            * Matrix4x4.CreateFromQuaternion(bone.Bind.Rotation);
        transform.Translation = bone.Bind.Position;
        if (bone.Parent != -1)
            transform *= ApexWorld(bones, bone.Parent, world, resolved, depth + 1);
        resolved[index] = true;
        return world[index] = transform;
    }

    private static void ApexWriteWeights(ApexBuffer vg, BoneWeight[]? source, int packed, int legacy,
        int meshExtraStart, ref int extraPosition, bool extended, int boneCount)
    {
        ReadOnlySpan<BoneWeight> weights = source is null ? [new BoneWeight(0, 1)] : source;
        if (weights.Length is < 1 or > 16)
            throw new FormatException("Apex Season 3 supports 1–16 bone weights per vertex.");
        // The shader reads both stored weights as (value + 1) / 32768 and gives the rest to the third bone,
        // so vertices with 1 or 2 bones must store weights that leave no rest.
        if (weights.Length == 1)
        {
            vg.UShort(packed, 32767);
            if (!extended)
                vg.UShort(packed + 2, ushort.MaxValue);
        }
        int remaining = 32767;
        int firstExtra = (extraPosition - meshExtraStart) / 4;
        if (extended && weights.Length > 2 && firstExtra > ushort.MaxValue)
            throw new FormatException("An Apex Season 3 mesh exceeds the 16-bit extended-weight offset limit.");
        for (int i = 0; i < weights.Length; i++)
        {
            var influence = weights[i];
            if ((uint)influence.Bone >= boneCount || !float.IsFinite(influence.Weight) || influence.Weight <= 0)
                throw new FormatException("Apex Season 3 vertex has an invalid bone weight.");
            if (i < 3)
            {
                vg.Byte(legacy + 12 + i, (byte)influence.Bone);
                if (extended)
                    vg.UShort(legacy + i * 2, (ushort)Math.Clamp((int)MathF.Round(influence.Weight * 32767), 0, 32767));
                else
                    vg.Float(legacy + i * 4, influence.Weight);
            }
            if (!extended)
                vg.Byte(packed + 4 + i, (byte)influence.Bone);
            else if (i == 0 || i == weights.Length - 1)
                vg.Byte(packed + (i == 0 ? 4 : 5), (byte)influence.Bone);

            int later = weights.Length - i - 1;
            if (later == 0)
            {
                if (!extended && i == 1)
                    vg.UShort(packed + 2, (ushort)(remaining - 1));
                break;
            }
            int quantized = Math.Clamp((int)MathF.Round(influence.Weight * 32768) - 1, 0, remaining - later);
            remaining -= quantized;
            if (i == 0 || !extended)
                vg.UShort(packed + i * 2, (ushort)quantized);
            else
            {
                vg.UShort(extraPosition, (ushort)quantized);
                vg.UShort(extraPosition + 2, (ushort)influence.Bone);
                extraPosition += 4;
            }
        }
        if (extended && weights.Length > 2)
            vg.UShort(packed + 2, (ushort)firstExtra);
        vg.Byte(packed + 7, (byte)(weights.Length - 1));
        vg.Byte(legacy + 15, (byte)weights.Length);
    }

    private static uint ApexPackNormal(Vector3 normal, Vector3 tangent, Vector3 bitangent)
    {
        Vector3 abs = Vector3.Abs(normal);
        int dominant = abs.X >= abs.Y && abs.X >= abs.Z ? 0 : abs.Y >= abs.Z ? 1 : 2;
        uint second = (uint)Math.Clamp((int)(256 + normal[(dominant + 1) % 3] * (255 / abs[dominant])), 0, 511);
        uint third = (uint)Math.Clamp((int)(256 + normal[(dominant + 2) % 3] * (255 / abs[dominant])), 0, 511);
        uint sign = normal[dominant] < 0 ? 1u : 0u;

        // Project the tangent onto the engine's normal-dependent orthogonal basis.
        Vector3 basisX = -Vector3.UnitY;
        Vector3 basisY = -Vector3.UnitX;
        if (normal.Z >= -0.9999f)
        {
            float scale = -1 / (1 + normal.Z);
            float cross = normal.X * normal.Y * scale;
            basisX = new Vector3(1 + normal.X * normal.X * scale, cross, -normal.X);
            basisY = new Vector3(cross, 1 + normal.Y * normal.Y * scale, -normal.Y);
        }

        float projectionX = Vector3.Dot(tangent, basisX);
        float projectionY = Vector3.Dot(tangent, basisY);
        float angle = MathF.Atan2(projectionY, projectionX);
        if (!float.IsFinite(angle))
            angle = 0;
        if (angle < 0)
            angle += MathF.Tau;
        uint phase = Math.Min(1023u, (uint)(angle / 0.00614192151f));
        uint handedness = Vector3.Dot(Vector3.Cross(normal, tangent), bitangent) < 0 ? 1u : 0u;
        return handedness << 31 | (uint)dominant << 29 | sign << 28 | second << 19 | third << 10 | phase;
    }

    /// The order of both games' name lists: letters A-Z as a-z, then by byte. They are searched by halves, so a name
    /// in another place is not found. OrdinalIgnoreCase folds to capitals, which puts _ after the letters.
    private static readonly IComparer<string> GameNameOrder = Comparer<string>.Create(static (left, right) =>
        GameNameBytes(left).AsSpan().SequenceCompareTo(GameNameBytes(right)));

    private static byte[] GameNameBytes(string name) => Encoding.UTF8.GetBytes(string.Create(name.Length, name,
        static (folded, source) =>
        {
            for (int i = 0; i < folded.Length; i++)
                folded[i] = char.IsAsciiLetterUpper(source[i]) ? (char)(source[i] | 0x20) : source[i];
        }));

    private static ulong ApexMaterialGuid(string route)
    {
        byte[] bytes = Encoding.ASCII.GetBytes(route);
        ulong state = 0;
        ulong total = 0;
        unchecked
        {
            for (int offset = 0; offset <= bytes.Length; offset += 4)
            {
                uint word = 0;
                for (int i = 0; i < 4 && offset + i < bytes.Length; ++i)
                    word |= (uint)bytes[offset + i] << (i * 8);
                ulong mix = 0xFB8C4D96501UL * (word & 0xDFDFDFDFu) >> 24;
                total = 0x633D5F1UL * state + mix;
                state = total ^ (total >> 61);
            }
            return total - 0xAE502812AA7333UL * (ulong)bytes.Length;
        }
    }

    private sealed class ApexBuffer : IDisposable
    {
        private readonly MemoryStream data = new();
        public int Length => checked((int)data.Length);

        public int Reserve(int size)
        {
            int start = Length;
            data.SetLength(checked(start + size));
            return start;
        }

        public void Align(int boundary) => Reserve((-Length) & (boundary - 1));

        public int String(string value)
        {
            int size = Encoding.UTF8.GetByteCount(value);
            int start = Reserve(checked(size + 1));
            Encoding.UTF8.GetBytes(value.AsSpan(), data.GetBuffer().AsSpan(start, size));
            return start;
        }

        public void Text(int offset, string value, int limit)
        {
            Encoding.UTF8.GetEncoder().Convert(value, data.GetBuffer().AsSpan(offset, limit), true, out _, out _, out _);
        }

        public void Byte(int offset, byte value) => data.GetBuffer()[offset] = value;
        public void UShort(int offset, ushort value) =>
            BinaryPrimitives.WriteUInt16LittleEndian(data.GetBuffer().AsSpan(offset), value);
        public void Int(int offset, int value) =>
            BinaryPrimitives.WriteInt32LittleEndian(data.GetBuffer().AsSpan(offset), value);
        public void ULong(int offset, ulong value) =>
            BinaryPrimitives.WriteUInt64LittleEndian(data.GetBuffer().AsSpan(offset), value);
        public void Float(int offset, float value) => Int(offset, BitConverter.SingleToInt32Bits(value));

        public void Vec(int offset, Vector3 value)
        {
            Float(offset, value.X);
            Float(offset + 4, value.Y);
            Float(offset + 8, value.Z);
        }

        public void Quat(int offset, Quaternion value)
        {
            Vec(offset, new Vector3(value.X, value.Y, value.Z));
            Float(offset + 12, value.W);
        }

        public void Matrix(int offset, Matrix4x4 m)
        {
            Float(offset, m.M11); Float(offset + 4, m.M21); Float(offset + 8, m.M31); Float(offset + 12, m.M41);
            Float(offset + 16, m.M12); Float(offset + 20, m.M22); Float(offset + 24, m.M32); Float(offset + 28, m.M42);
            Float(offset + 32, m.M13); Float(offset + 36, m.M23); Float(offset + 40, m.M33); Float(offset + 44, m.M43);
        }

        public void Section(int offset, int start, int count)
        {
            ULong(offset, (ulong)start);
            ULong(offset + 8, (ulong)count);
        }

        public byte[] ToArray() => data.ToArray();
        public void Dispose() => data.Dispose();
    }
}


