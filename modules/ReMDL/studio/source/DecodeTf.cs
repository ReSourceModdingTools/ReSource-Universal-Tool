static partial class StudioCompiler
{
    private const int TfIdsv = 0x56534449;
    private const int TfVertexSize = 48;

    private static Corner[] DecodeTf(ModelInput mdl, StudioBone[] bones) =>
        DecodeTfBodyGroups(mdl, bones).SelectMany(group => group.Options[0].Corners).ToArray();

    private static StudioBodyGroup[] DecodeTfBodyGroups(ModelInput mdl, StudioBone[] bones, int lod = 0)
    {
        if (mdl.I32(0x50) != mdl.Length)
            throw new FormatException("The TF|2 MDL header length does not match the file.");
        if (mdl.I32(0xec) == 0)
            return [];
        ModelInput vtx = mdl.Slice(mdl.I32(0x1ac), mdl.I32(0x1bc));
        ModelInput vvd = mdl.Slice(mdl.I32(0x1b0), mdl.I32(0x1c0));
        if (vtx.I32(0) != 7 || vvd.I32(0) != TfIdsv || vvd.I32(4) != 4)
            throw new FormatException("Expected embedded VTX v7 and VVD v4 in the TF|2 MDL.");
        if (mdl.I32(8) != vtx.I32(16) || mdl.I32(8) != vvd.I32(8))
            throw new FormatException("The TF|2 MDL, VTX and VVD checksums differ.");

        int vertexData = vvd.I32(56);
        int vertexCount = vvd.I32(16);
        TfTable(vvd, vertexData, vertexCount, TfVertexSize);
        int lodCount = vvd.I32(12);
        if (lodCount is < 1 or > 8 || lodCount != vtx.I32(20))
            throw new FormatException("The TF|2 embedded geometry has an invalid or inconsistent LOD count.");
        int[]? remap = TfReadVvdFixups(vvd, lodCount, vertexCount);
        string[][] skinRows = TfReadSkinRows(mdl, out _);
        if (skinRows.Length == 0)
            throw new FormatException("A TF|2 model with geometry needs a default skin.");
        string[] materials = skinRows[0];
        // Record counts come from file tables already checked against the file; decoded records
        // are bounded by the CLR array length, decoded corners by available memory.
        int remainingRecords = Array.MaxLength;
        int remainingCorners = MaxDecodedCorners;
        // Table sizes are bounded by TfTable against the file; decoded output by the record/corner budgets.
        int bodyCount = mdl.I32(0xec);
        if (bodyCount != vtx.I32(28))
            throw new FormatException("The TF|2 MDL and VTX body part counts differ.");
        int bodyTable = mdl.I32(0xf0);
        int vtxBodyTable = vtx.I32(32);
        TfTable(mdl, bodyTable, bodyCount, 16);
        TfTable(vtx, vtxBodyTable, bodyCount, 8);
        var groups = new StudioBodyGroup[bodyCount];
        for (int part = 0; part < bodyCount; part++)
        {
            int body = bodyTable + 16 * part;
            int vtxBody = vtxBodyTable + 8 * part;
            int modelCount = mdl.I32(checked(body + 4));
            if (modelCount != vtx.I32(vtxBody) || modelCount < 1)
                throw new FormatException("The TF|2 MDL and VTX model counts differ or are invalid.");
            int model = TfRelative(mdl, body, 12);
            int vtxModel = TfRelative(vtx, vtxBody, 4);
            TfTable(mdl, model, modelCount, 148);
            TfTable(vtx, vtxModel, modelCount, 8);
            string bodyName = mdl.CString(TfRelative(mdl, body, 0));
            var options = new StudioBodyOption[modelCount];
            for (int i = 0; i < modelCount; i++)
            {
                int option = model + 148 * i;
                string name = mdl.FixedName(option, 64);
                var triangles = new List<Corner>();
                TfReadBodyModel(mdl, vtx, vvd, bones.Length, option, vtxModel + 8 * i, lodCount, lod,
                    vertexData, vertexCount, remap, materials, triangles, ref remainingRecords, ref remainingCorners);
                options[i] = new StudioBodyOption(name, triangles.ToArray());
            }
            groups[part] = new StudioBodyGroup(bodyName, options);
        }
        return groups;
    }

    /// <summary>The distance of every LOD. All body models of a file share them.</summary>
    private static float[] TfLodDistances(ModelInput mdl)
    {
        if (mdl.I32(0xec) == 0)
            return [];
        ModelInput vtx = mdl.Slice(mdl.I32(0x1ac), mdl.I32(0x1bc));
        int body = vtx.I32(32);
        int model = TfRelative(vtx, body, 4);
        int lod = TfRelative(vtx, model, 4);
        TfTable(vtx, lod, vtx.I32(model), 12);
        return Enumerable.Range(0, vtx.I32(model)).Select(i => vtx.F32(lod + 12 * i + 8)).ToArray();
    }

    private static void TfReadBodyModel(ModelInput mdl, ModelInput vtx, ModelInput vvd, int boneCount,
        int model, int vtxModel, int lodCount, int level, int vertexData, int vertexCount, int[]? remap,
        string[] materials, List<Corner> triangles, ref int remainingRecords, ref int remainingCorners)
    {
        if (lodCount != vtx.I32(vtxModel))
            throw new FormatException("The TF|2 body model has an inconsistent LOD count.");
        int lod = TfRelative(vtx, vtxModel, 4);
        TfTable(vtx, lod, lodCount, 12);
        lod += 12 * level;
        int meshCount = mdl.I32(checked(model + 0x48));
        if (meshCount != vtx.I32(lod))
            throw new FormatException("The TF|2 MDL and VTX mesh counts differ.");
        int modelVertexBytes = mdl.I32(checked(model + 0x54));
        if (modelVertexBytes < 0 || modelVertexBytes % TfVertexSize != 0)
            throw new FormatException("The TF|2 model vertex offset is misaligned.");
        int modelStart = modelVertexBytes / TfVertexSize;
        int modelVertices = mdl.I32(checked(model + 0x50));
        int studioMeshes = TfRelative(mdl, model, 0x4c);
        int vtxMeshes = TfRelative(vtx, lod, 4);
        TfTable(mdl, studioMeshes, meshCount, 116);
        TfConsumeRecords(meshCount, ref remainingRecords);
        TfTable(vtx, vtxMeshes, meshCount, 9);
        TfSubrange(modelStart, modelVertices, vertexCount, "model vertex");
        for (int i = 0; i < meshCount; i++)
        {
            int studioMesh = studioMeshes + i * 116;
            int vtxMesh = vtxMeshes + i * 9;
            int groups = vtx.I32(vtxMesh);
            if (groups == 0)
                continue;

            int materialSlot = mdl.I32(studioMesh);
            if ((uint)materialSlot >= (uint)materials.Length)
                throw new FormatException("A TF|2 mesh references an invalid default skin slot.");
            int meshStart = mdl.I32(studioMesh + 12);
            int meshVertices = mdl.I32(studioMesh + 52);
            TfSubrange(meshStart, meshVertices, modelVertices, "mesh vertex");
            int groupTable = TfRelative(vtx, vtxMesh, 4);
            TfTable(vtx, groupTable, groups, 33);
            TfConsumeRecords(groups, ref remainingRecords);
            for (int groupIndex = 0; groupIndex < groups; groupIndex++)
            {
                int group = groupTable + groupIndex * 33;
                TfReadStripGroup(vtx, vvd, group, vertexData, remap, modelStart + meshStart, meshVertices,
                    materials[materialSlot], triangles, boneCount, ref remainingRecords, ref remainingCorners);
            }
        }
    }

    private static StudioSkinGroup? DecodeTfSkinGroup(ModelInput mdl)
    {
        string[][] skinRows = TfReadSkinRows(mdl, out bool identity);
        return identity || skinRows.Length == 0 ? null : new StudioSkinGroup("skinfamilies", skinRows);
    }

    private static string[]? DecodeTfMaterialPaths(ModelInput mdl)
    {
        int count = mdl.I32(0xd8);
        int table = mdl.I32(0xdc);
        TfTable(mdl, table, count, 4);
        var result = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < count; i++)
        {
            string path = mdl.CString(mdl.I32(table + i * 4)).Replace('\\', '/');
            if (seen.Add(path))
                result.Add(path);
        }
        return result.All(path => path.Length == 0) ? null : result.ToArray();
    }

    private static string[][] TfReadSkinRows(ModelInput mdl, out bool identity)
    {
        int textureCount = mdl.I32(0xd0);
        int textureStart = mdl.I32(0xd4);
        int slots = mdl.I32(0xe0);
        int families = mdl.I32(0xe4);
        int skins = mdl.I32(0xe8);
        identity = true;
        if (textureCount == 0 && slots == 0 && families == 0)
            return [];
        // Counts are bounded by the file through TfTable; no extra caps.
        if (textureCount == 0 && slots == 0)
            return []; // a model of animations
        if (families < 1 || slots < 1 || textureCount < 1)
            throw new FormatException("Invalid TF|2 material catalog or texturegroup.");
        TfTable(mdl, textureStart, textureCount, 44);
        TfTable(mdl, skins, checked(families * slots), 2);
        var catalog = new string[textureCount];
        for (int i = 0; i < catalog.Length; i++)
        {
            int texture = textureStart + i * 44;
            catalog[i] = mdl.CString(TfRelative(mdl, texture, 0)).Replace('\\', '/');
            if (catalog[i].Length == 0)
                throw new FormatException("The TF|2 material catalog contains an empty name.");
        }

        var rows = new string[families][];
        identity = families == 1 && slots == textureCount;
        for (int f = 0; f < families; f++)
        {
            rows[f] = new string[slots];
            for (int i = 0; i < slots; i++)
            {
                int index = mdl.U16(skins + 2 * (f * slots + i));
                if (index >= textureCount)
                    throw new FormatException("The TF|2 skin references an invalid material.");
                rows[f][i] = catalog[index];
                identity &= index == i;
            }
        }
        return rows;
    }

    private static int[]? TfReadVvdFixups(ModelInput vvd, int lodCount, int vertexCount)
    {
        int count = vvd.I32(48);
        if (count == 0)
            return null;
        int table = vvd.I32(52);
        TfTable(vvd, table, count, 12);
        var remap = new int[vertexCount];
        int target = 0;
        for (int i = 0; i < count; i++)
        {
            int entry = table + i * 12;
            int lod = vvd.I32(entry);
            if ((uint)lod >= (uint)lodCount)
                throw new FormatException("The TF|2 VVD fixup references an invalid LOD.");
            int source = vvd.I32(entry + 4);
            int vertices = vvd.I32(entry + 8);
            TfSubrange(source, vertices, vertexCount, "VVD fixup source");
            TfSubrange(target, vertices, vertexCount, "VVD fixup destination");
            // LOD 0 uses all fixups; their order restores the logical mesh vertex stream.
            for (int j = 0; j < vertices; j++)
                remap[target++] = source + j;
        }
        if (target != vertexCount)
            throw new FormatException("The TF|2 VVD fixups do not cover every LOD 0 vertex.");
        return remap;
    }

    private static void TfReadStripGroup(ModelInput vtx, ModelInput vvd, int group, int vertexData,
        int[]? remap, int meshStart, int meshVertices, string material, List<Corner> triangles, int boneCount,
        ref int remainingRecords, ref int remainingCorners)
    {
        int vertexCount = vtx.I32(group);
        int vertexTable = TfRelative(vtx, group, 4);
        int indexCount = vtx.I32(group + 8);
        int indexTable = TfRelative(vtx, group, 12);
        int stripCount = vtx.I32(group + 16);
        int strips = TfRelative(vtx, group, 20);
        TfTable(vtx, vertexTable, vertexCount, 9);
        TfTable(vtx, indexTable, indexCount, 2);
        TfTable(vtx, strips, stripCount, 35);
        if (vertexCount > 65536)
            throw new FormatException("A TF|2 strip group exceeds the index range.");
        TfConsumeRecords(vertexCount, ref remainingRecords);
        TfConsumeRecords(stripCount, ref remainingRecords);
        var vertices = new Corner[vertexCount];
        for (int i = 0; i < vertices.Length; i++)
        {
            int meshIndex = vtx.U16(vertexTable + i * 9 + 4);
            if (meshIndex >= meshVertices)
                throw new FormatException("A TF|2 VTX vertex points outside its MDL mesh.");
            int logicalIndex = meshStart + meshIndex;
            int physicalIndex = remap is null ? logicalIndex : remap[logicalIndex];
            int vertex = vertexData + physicalIndex * TfVertexSize;
            int influences = vvd.U8(vertex + 15);
            if (influences is < 1 or > 3)
                throw new FormatException("A TF|2 VVD vertex has an invalid influence count.");
            var weights = new BoneWeight[influences];
            float sum = 0;
            for (int j = 0; j < influences; j++)
            {
                float weight = vvd.F32(vertex + 4 * j);
                int bone = vvd.U8(vertex + 12 + j);
                bool duplicate = false;
                for (int k = 0; k < j; k++)
                    duplicate |= weights[k].Bone == bone;
                if (bone >= boneCount || !float.IsFinite(weight) || weight <= 0 || weight > 1.001f || duplicate)
                    throw new FormatException("A TF|2 VVD vertex has an invalid bone influence.");
                weights[j] = new(bone, weight);
                sum += weight;
            }
            if (MathF.Abs(sum - 1) > 0.002f)
                throw new FormatException("TF|2 VVD vertex influences do not sum to one.");
            vertices[i] = new Corner(vvd.Vec3(vertex + 16), vvd.Vec3(vertex + 28),
                new Vector2(vvd.F32(vertex + 40), vvd.F32(vertex + 44)), material,
                influences == 1 && weights[0].Bone == 0 && weights[0].Weight == 1 ? null : weights);
        }

        for (int i = 0; i < stripCount; i++)
        {
            int strip = strips + i * 35;
            int count = vtx.I32(strip);
            int start = vtx.I32(strip + 4);
            TfSubrange(start, count, indexCount, "strip index");
            if (vtx.U8(strip + 18) != 1 || count % 3 != 0)
                throw new FormatException("Only TF|2 VTX triangle-list strips are supported.");
            if (count > remainingCorners)
                throw new FormatException("TF|2 bodygroup alternatives exceed the triangle export budget.");
            remainingCorners -= count;
            for (int j = start; j < start + count; j += 3)
            {
                int address = indexTable + 2 * j;
                int a = vtx.U16(address);
                int b = vtx.U16(address + 2);
                int c = vtx.U16(address + 4);
                if (a >= vertices.Length || b >= vertices.Length || c >= vertices.Length)
                    throw new FormatException("A TF|2 VTX triangle references a vertex outside its strip group.");
                AppendModelTriangle(triangles, vertices[a], vertices[b], vertices[c]);
            }
        }
    }

    private static StudioClip[] DecodeTfClips(ModelInput mdl, StudioBone[] bones, StudioTransitions? transitions = null)
    {
        transitions ??= ReadTransitionTable(mdl, 53);
        int animCount = mdl.I32(0xb8);
        int animTable = mdl.I32(0xbc);
        int sequenceCount = mdl.I32(0xc0);
        int sequenceTable = mdl.I32(0xc4);
        // Table counts are bounded by the file; decoded output by the shared pose budget.
        TfTable(mdl, animTable, animCount, 92);
        TfTable(mdl, sequenceTable, sequenceCount, 232);
        int poseParameterCount = mdl.I32(0x130);
        int poseParameters = mdl.I32(0x134);
        TfTable(mdl, poseParameters, poseParameterCount, 20);

        var clips = new List<StudioClip>();
        int remainingPoses = MaxPoseSamples;
        int boneTable = mdl.I32(0xa4);
        TfTable(mdl, boneTable, bones.Length, 244);
        var baseEuler = new Vector3[bones.Length];
        var rotScale = new Vector3[bones.Length];
        var scaleScale = new Vector3[bones.Length];
        for (int i = 0; i < bones.Length; i++)
        {
            int bone = boneTable + i * 244;
            baseEuler[i] = mdl.Vec3(bone + 0x3c);
            rotScale[i] = mdl.Vec3(bone + 0x60);
            scaleScale[i] = mdl.Vec3(bone + 0x6c);
        }
        var decoded = new StudioClip?[animCount];
        var visited = new bool[animCount];
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        StudioClip? Read(int index)
        {
            if ((uint)index >= (uint)animCount)
                throw new FormatException("TF|2 sequence has an invalid animation index.");
            if (!visited[index])
            {
                decoded[index] = TfDecodeClip(mdl, animTable + 92 * index, index, bones,
                    baseEuler, rotScale, scaleScale, ref remainingPoses);
                visited[index] = true;
            }
            return decoded[index];
        }

        int exportedPoses = 0;
        for (int i = 0; i < sequenceCount; i++)
        {
            int sequence = sequenceTable + i * 232;
            string name = mdl.CString(TfRelative(mdl, sequence, 4));
            int width = mdl.I32(sequence + 0x44);
            int height = mdl.I32(sequence + 0x48);
            if (width < 1 || height < 1 || mdl.I32(sequence + 0x38) != checked(width * height))
                throw new FormatException("Invalid TF|2 sequence blend grid.");
            int cellCount = width * height;
            int flags = mdl.I32(sequence + 0x0c);
            int grid = TfRelative(mdl, sequence, 0x3c);
            TfTable(mdl, grid, cellCount, 2);
            bool additive = (flags & 4) != 0;
            StudioClip? Cell(int cell)
            {
                int index = mdl.U16(grid + 2 * cell);
                StudioClip? clip = Read(index);
                if (clip is null || clip.Additive == additive
                    || (mdl.I32(animTable + 92 * index + 12) & AnimAllZerosFlag) == 0)
                    return clip;
                // No track means no change to an additive sequence and the rest pose to any other.
                StudioPose[] rest = bones.Select(bone => additive
                    ? new StudioPose(Vector3.Zero, Quaternion.Identity) : bone.Bind).ToArray();
                return clip with { Additive = additive, Frames = clip.Frames.Select(_ => rest.ToArray()).ToArray() };
            }
            StudioClip? primary = Cell(0);
            if (primary is null)
                continue;
            var otherFrames = new StudioPose[cellCount - 1][][];
            var cellAnimations = new NativeAnimationFeatures[cellCount];
            cellAnimations[0] = primary.Native!.Animations![0];
            var motions = new Vector4[]?[cellCount];
            motions[0] = primary.RootMotion;
            bool supported = true;
            for (int cell = 1; cell < cellCount; cell++)
            {
                StudioClip? animation = Cell(cell);
                if (animation is null || animation.Additive != primary.Additive)
                {
                    supported = false;
                    break;
                }
                motions[cell] = animation.RootMotion;
                otherFrames[cell - 1] = animation.Frames;
                cellAnimations[cell] = animation.Native!.Animations![0];
            }
            if (!supported)
            {
                Console.Error.WriteLine($"Warning: {name} blends an animation with a pose and is left out.");
                continue;
            }
            int length = otherFrames.Append(primary.Frames).Max(frames => frames.Length);
            if (otherFrames.Append(primary.Frames).Any(frames => frames.Length != length))
            {
                Note($"$sequence {name} blends animations of different lengths. All get {length} frames.");
                primary = primary with { Frames = ResampleFrames(primary.Frames, length) };
                otherFrames = otherFrames.Select(frames => ResampleFrames(frames, length)).ToArray();
            }
            // An animation that stays in place takes part in a moving blend with no movement.
            Vector4[][]? moving = motions.All(one => one is null) ? null
                : motions.Select(one => one is null ? new Vector4[length] : ResampleMotion(one, length)).ToArray();
            primary = primary with { RootMotion = moving?[0] };
            if (additive != primary.Additive)
            {
                Console.Error.WriteLine($"Warning: {name} does not agree with its animation on being added to a pose and is left out.");
                continue;
            }
            exportedPoses = checked(exportedPoses + primary.Frames.Length * bones.Length * cellCount);
            if (exportedPoses > MaxPoseSamples)
                throw new FormatException("TF|2 model exceeds the exported animation pose limit.");
            int keysOffset = mdl.I32(sequence + 0xa0);
            int? keys = keysOffset == 0 ? null : checked(sequence + keysOffset);
            if (keys is { } keyTable)
                TfTable(mdl, keyTable, width + height, 4);
            StudioBlend? blend = cellCount == 1 ? null : new StudioBlend(width, height, otherFrames,
                TfReadBlendAxis(mdl, sequence, 0, width, poseParameters, poseParameterCount, keys),
                TfReadBlendAxis(mdl, sequence, 1, height, poseParameters, poseParameterCount,
                    keys is { } keyStart ? keyStart + 4 * width : null), moving?[1..]);
            name = name.Length == 0 ? primary.Name : name;
            if (!names.Add(name))
                name = TfUniqueAnimationName(name, names);
            StudioIkLock[] locks = ReadIkLocks(mdl, 53, sequence, mdl.I32(0x120));
            var (activity, modifiers, events) = ReadSequenceLabels(mdl, 53, sequence);
            clips.Add(primary with { Name = name, Loop = (flags & 1) != 0, Post = (flags & 0x10) != 0,
                Blend = blend, IkLocks = locks.Length == 0 ? null : locks,
                Transition = ReadSequenceTransition(mdl, sequence, transitions),
                Activity = activity, Modifiers = modifiers, Events = events,
                BoneWeights = TfReadSequenceWeights(mdl, sequence, bones.Length),
                FadeIn = mdl.F32(sequence + 0x68), FadeOut = mdl.F32(sequence + 0x6c),
                Layers = ReadAnimationLayers(mdl, 53, sequence, mdl),
                Native = ReadNativeSequence(mdl, sequence, mdl, cellAnimations, bones.Length, 53) });
        }
        for (int i = 0; i < animCount; i++)
        {
            if (visited[i])
                continue;
            // No sequence plays this one: it is a $animation of the source, not one more sequence.
            StudioClip? loose = Read(i);
            if (loose is null)
                continue;
            loose = loose with { NoSequence = true };
            exportedPoses = checked(exportedPoses + loose.Frames.Length * bones.Length);
            if (exportedPoses > MaxPoseSamples)
                throw new FormatException("TF|2 model exceeds the exported animation pose limit.");
            if (!names.Add(loose.Name))
                loose = loose with { Name = TfUniqueAnimationName(loose.Name, names) };
            clips.Add(loose);
        }
        return clips.ToArray();
    }

    private static float[]? TfReadSequenceWeights(ModelInput mdl, int sequence, int boneCount)
    {
        int offset = mdl.I32(sequence + 0x9c);
        if (offset == 0)
            return null;
        int weightTable = checked(sequence + offset);
        TfTable(mdl, weightTable, boneCount, 4);
        var weights = new float[boneCount];
        bool isDefault = true;
        for (int i = 0; i < boneCount; i++)
        {
            float value = mdl.F32(weightTable + 4 * i);
            if (!float.IsFinite(value))
                throw new FormatException("TF|2 sequence weight list contains a non-finite value.");
            weights[i] = value;
            isDefault &= value == 1;
        }
        return isDefault ? null : weights;
    }

    private static string TfUniqueAnimationName(string name, HashSet<string> names)
    {
        for (int suffix = 2; ; suffix++)
        {
            string candidate = $"{name}_{suffix}";
            if (names.Add(candidate))
                return candidate;
        }
    }

    private static StudioBlendAxis? TfReadBlendAxis(ModelInput mdl, int sequence, int axis, int dimension,
        int poseParameters, int poseParameterCount, int? keysStart)
    {
        int index = mdl.I32(sequence + 0x4c + 4 * axis);
        if (index == -1)
        {
            if (dimension <= 1)
                return null;
            throw new FormatException("TF|2 grid dimension has no pose parameter.");
        }
        if ((uint)index >= (uint)poseParameterCount)
            throw new FormatException("TF|2 sequence references an invalid pose parameter.");
        int descriptor = poseParameters + 20 * index;
        string name = mdl.CString(TfRelative(mdl, descriptor, 0));
        float start = mdl.F32(sequence + 0x54 + 4 * axis);
        float end = mdl.F32(sequence + 0x5c + 4 * axis);
        float loop = mdl.F32(descriptor + 16);
        if (!float.IsFinite(start) || !float.IsFinite(end) || start == end || !float.IsFinite(loop) || loop < 0)
            throw new FormatException("Invalid TF|2 blend pose parameter range or loop.");
        float[]? keys = null;
        if (keysStart is int table)
        {
            keys = new float[dimension];
            for (int i = 0; i < keys.Length; i++)
                keys[i] = mdl.F32(table + 4 * i);
            TfValidatePoseKeys(keys, dimension);
        }
        return new StudioBlendAxis(name, start, end, keys, loop);
    }

    private static StudioClip? TfDecodeClip(ModelInput mdl, int entry, int index, StudioBone[] bones,
        Vector3[] baseEuler, Vector3[] rotScale, Vector3[] scaleScale, ref int remainingPoses)
    {
        int frameCount = mdl.I32(entry + 16);
        int flags = mdl.I32(entry + 12);
        string name = mdl.CString(TfRelative(mdl, entry, 4)).TrimStart('@');
        if (frameCount == 1 && name.Equals("ref", StringComparison.OrdinalIgnoreCase)
            && (flags & AnimAllZerosFlag) == 0 && mdl.I32(entry + 32) != 0
            && mdl.U8(checked(TfRelative(mdl, entry, 32) + 4)) == 0xff)
            return null;
        if (frameCount <= 0 || frameCount > remainingPoses / bones.Length)
            throw new FormatException("TF|2 model exceeds the decoded animation pose limit.");
        remainingPoses -= frameCount * bones.Length;
        float fps = mdl.F32(entry + 8);
        if (!float.IsFinite(fps) || fps <= 0)
            throw new FormatException("TF|2 clip has an invalid FPS.");
        if (name.Length == 0)
            name = $"animation_{index}";
        if (mdl.I32(entry + 44) != 0)
            throw new FormatException($"TF|2 clip {name} has animated hierarchy data requiring an explicit bake.");

        bool additive = (flags & 4) != 0;
        bool hasScale = (flags & 0x20000) != 0;
        var frames = new StudioPose[frameCount][];
        StudioPose[] reference = bones
            .Select(bone => additive ? new StudioPose(Vector3.Zero, Quaternion.Identity) : bone.Bind).ToArray();
        for (int j = 0; j < frameCount; j++)
            frames[j] = (StudioPose[])reference.Clone();

        if ((flags & AnimAllZerosFlag) == 0)
        {
            int size = mdl.I32(entry + 56);
            if (size < 0)
                throw new FormatException("TF|2 clip has an invalid section size.");
            if (size == 0)
            {
                int offset = mdl.I32(entry + 32);
                if (offset != 0)
                    TfDecodeSection(mdl, checked(entry + offset), frames, 0, frameCount,
                        baseEuler, rotScale, scaleScale, additive, hasScale);
            }
            else
            {
                int sections = TfRelative(mdl, entry, 52);
                int start = 0;
                while (start < frameCount)
                {
                    bool tail = frameCount > size && start == frameCount - 1;
                    int slot = start / size + (tail ? 1 : 0);
                    int end = tail ? frameCount :
                        Math.Min(frameCount > size ? frameCount - 1 : frameCount, checked(start + size));
                    int offset = mdl.I32(checked(sections + 4 * slot));
                    if (offset == 0)
                        throw new FormatException("TF|2 clip references an empty animation section.");
                    TfDecodeSection(mdl, checked(entry + offset), frames, start, end,
                        baseEuler, rotScale, scaleScale, additive, hasScale);
                    start = end;
                }
            }
        }

        int movement = mdl.I32(entry + 28);
        Vector4[]? rootMotion = (flags & 0x40000) == 0 || movement == 0 ? null :
            TfReadFrameMovement(mdl, checked(entry + movement), frameCount);
        return new StudioClip(name, fps, (flags & 1) != 0, frames, additive, null, (flags & 0x10) != 0, rootMotion,
            Native: new NativeSequenceFeatures(
                Animations: [ReadTfNativeAnimation(mdl, entry, frameCount, bones.Length)]));
    }

    private static void TfDecodeSection(ModelInput mdl, int track, StudioPose[][] frames,
        int first, int end, Vector3[] baseEuler, Vector3[] rotScale, Vector3[] scaleScale, bool additive, bool hasScale)
    {
        int previous = -1;
        while (true)
        {
            mdl.Check(track, 8);
            int bone = mdl.U8(track + 4);
            if (bone == 255)
                return;
            mdl.Check(track, 32);
            if (bone <= previous || bone >= baseEuler.Length)
                throw new FormatException("TF|2 animation section contains an invalid bone track order.");
            previous = bone;
            int flags = mdl.U8(track + 5);
            if ((flags & ~0x1f) != 0 || ((flags & 1) != 0) != additive)
                throw new FormatException("Unsupported TF|2 track flags or mixed delta tracks.");
            int next = mdl.I32(track + 28);
            if (next is > 0 and < 32 || next < 0)
                throw new FormatException("Invalid TF|2 animation track stride.");
            int trackEnd = next == 0 ? mdl.Length : checked(track + next);
            if (trackEnd > mdl.Length)
                throw new FormatException("TF|2 animation track exceeds its file.");
            int duration = end - first;
            StudioPose bind = frames[first][bone];
            bool rawPosition = (flags & 2) != 0;
            bool rawRotation = (flags & 4) != 0;
            bool rawScale = (flags & 8) != 0;
            bool noRotation = (flags & 16) != 0;
            Vector3[]? positions = rawPosition ? null : TfReadChannels(mdl, track + 16, duration,
                bind.Position, new Vector3(mdl.F32(track)), trackEnd, track + 32);
            Vector3[]? angles = rawRotation || noRotation ? null : TfReadChannels(mdl, track + 8, duration,
                additive ? Vector3.Zero : baseEuler[bone], rotScale[bone], trackEnd, track + 32);
            Vector3[]? scales = rawScale || !hasScale ? null : TfReadChannels(mdl, track + 22, duration,
                additive ? Vector3.Zero : bind.Scale ?? Vector3.One, scaleScale[bone], trackEnd, track + 32);
            Vector3 position = rawPosition ? TfVector48(mdl, track + 16) : bind.Position;
            Quaternion rotation = rawRotation ? TfQuaternion64(mdl.U64(track + 8)) : bind.Rotation;
            Vector3? scale = rawScale ? TfVector48(mdl, track + 22) : bind.Scale;
            for (int i = 0; i < duration; i++)
            {
                Vector3 currentPos = positions is null ? position : positions[i];
                Quaternion currentRot = angles is null ? rotation : TfEulerQuaternion(angles[i]);
                Vector3? currentScale = scales is null ? scale : scales[i];
                if (!float.IsFinite(currentPos.LengthSquared()) || !float.IsFinite(currentRot.LengthSquared())
                    || currentScale is { } s && !float.IsFinite(s.LengthSquared()))
                    throw new FormatException("TF|2 animation contains a non-finite transform.");
                frames[first + i][bone] = new(currentPos, currentRot, currentScale);
            }
            if (next == 0)
                return;
            track = checked(track + next);
        }
    }

    private static Vector4[] TfReadFrameMovement(ModelInput mdl, int origin, int frames)
    {
        mdl.Check(origin, 24);
        var output = new Vector4[frames];
        for (int axis = 0; axis < 4; axis++)
        {
            int offset = mdl.U16(origin + 16 + 2 * axis);
            if (offset == 0)
                continue;
            float scale = mdl.F32(origin + 4 * axis);
            if (axis == 3)
                scale *= MathF.PI / 180;
            float[] samples = TfReadRuns(mdl, origin, offset, frames, scale, mdl.Length, origin + 24);
            for (int i = 0; i < frames; i++)
                output[i][axis] = samples[i];
        }
        return output;
    }

    private static Vector3[] TfReadChannels(ModelInput mdl, int pointers, int count, Vector3 bind,
        Vector3 scales, int trackEnd, int dataStart)
    {
        var result = new Vector3[count];
        Array.Fill(result, bind);
        for (int axis = 0; axis < 3; axis++)
        {
            int relative = mdl.U16(pointers + 2 * axis);
            if (relative == 0)
                continue;
            float[] samples = TfReadRuns(mdl, pointers, relative, count, scales[axis], trackEnd, dataStart);
            for (int i = 0; i < count; i++)
                result[i][axis] += samples[i];
        }
        return result;
    }

    private static float[] TfReadRuns(ModelInput mdl, int origin, int offset, int count, float scale, int end,
        int dataStart)
    {
        if (offset > short.MaxValue || !float.IsFinite(scale))
            throw new FormatException("TF|2 animation has an invalid channel offset or scale.");
        int address = checked(origin + offset);
        if (address < dataStart)
            throw new FormatException("TF|2 animation channel overlaps its track header.");
        var result = new float[count];
        int frame = 0;
        while (frame < count)
        {
            if (address >= end - 1)
                throw new FormatException("TF|2 animation channel exceeds its bone track.");
            int valid = mdl.U8(address);
            int total = mdl.U8(address + 1);
            if (valid == 0 || total < valid || address > end - (2 + 2 * valid))
                throw new FormatException("TF|2 animation has an invalid RLE run.");
            int limit = Math.Min(count, frame + total);
            short sample = 0;
            for (int i = 0; frame < limit; i++, frame++)
            {
                if (i < valid)
                    sample = unchecked((short)mdl.U16(address + 2 + 2 * i));
                result[frame] = sample * scale;
                if (!float.IsFinite(result[frame]))
                    throw new FormatException("TF|2 animation channel sample is not finite.");
            }
            address += 2 + 2 * valid;
        }
        return result;
    }

    private static Vector3 TfVector48(ModelInput mdl, int address) => new(
        (float)BitConverter.UInt16BitsToHalf(mdl.U16(address)),
        (float)BitConverter.UInt16BitsToHalf(mdl.U16(address + 2)),
        (float)BitConverter.UInt16BitsToHalf(mdl.U16(address + 4)));

    private static Quaternion TfQuaternion64(ulong packed)
    {
        static float Component(ulong value) => ((int)(value & 0x1fffff) - 1048576) / 1048576.5f;
        var xyz = new Vector3(Component(packed), Component(packed >> 21), Component(packed >> 42));
        float remainder = 1 - xyz.LengthSquared();
        if (remainder < -0.00001f)
            throw new FormatException("TF|2 animation includes a malformed Quaternion64.");
        float w = MathF.Sqrt(MathF.Max(0, remainder));
        return Quaternion.Normalize(new Quaternion(xyz, (packed >> 63) == 0 ? w : -w));
    }

    private static Quaternion TfEulerQuaternion(Vector3 euler) => Quaternion.Normalize(
        Quaternion.CreateFromAxisAngle(Vector3.UnitZ, euler.Z)
        * Quaternion.CreateFromAxisAngle(Vector3.UnitY, euler.Y)
        * Quaternion.CreateFromAxisAngle(Vector3.UnitX, euler.X));

    private static void TfConsumeRecords(int count, ref int remaining)
    {
        if (count < 0 || count > remaining)
            throw new FormatException("TF|2 model has an invalid geometry record count.");
        remaining -= count;
    }

    private static int TfRelative(ModelInput file, int owner, int field) =>
        checked(owner + file.I32(checked(owner + field)));

    private static void TfTable(ModelInput file, int start, int count, int stride)
    {
        if (count < 0)
            throw new FormatException("A TF|2 geometry table has a negative count.");
        file.Check(start, checked(count * stride));
    }

    private static void TfSubrange(int start, int count, int capacity, string description)
    {
        if (start < 0 || count < 0 || start > capacity || count > capacity - start)
            throw new FormatException($"A TF|2 {description} range is outside its parent table.");
    }
}
