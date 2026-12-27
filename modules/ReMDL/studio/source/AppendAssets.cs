using System.Globalization;

static partial class StudioCompiler
{
    private sealed class ModelInputBudget
    {
        private int remaining = 256;
        private long qcRemaining = 64L * 1024 * 1024;

        public void ConsumeQc(long bytes)
        {
            if (bytes < 0 || bytes > qcRemaining)
                throw new FormatException("Total QC and QCI byte budget exceeded.");
            qcRemaining -= bytes;
        }

        public void Consume()
        {
            if (--remaining < 0)
                throw new FormatException("Total QC include and append input limit exceeded.");
        }
    }

    private sealed record AppendInput(string Path, string? AnimationName = null, float? Fps = null);

    private static string ResolveAppend(string qc, string value) =>
        LocalPath(Path.GetFullPath(value, Path.GetDirectoryName(qc)!));

    private static StudioAsset AppendToAsset(StudioAsset destination, AppendInput input, int jobs,
        HashSet<string> active, bool skeletonOnly, ModelInputBudget budget)
    {
        budget.Consume();
        string path = input.Path;
        StudioAsset source;
        switch (Path.GetExtension(path).ToLowerInvariant())
        {
            case ".qc":
                source = ReadQc(path, jobs, skeletonOnly, appendStack: active, allowEmptyGeometry: true,
                    inputBudget: budget).Asset;
                break;
            case ".smd":
            case ".dmx":
                source = ReadAppendSource(path, input, destination, jobs, skeletonOnly);
                break;
            case ".rrig":
                var (rigFile, rigBones) = OpenApexRig(path);
                source = new StudioAsset(rigBones, [], [], IkChains: ReadIkChains(rigFile, 54, rigBones.Length),
                    PoseParameters: ReadPoseParameters(rigFile, 54),
                    Attachments: ReadNativeAttachments(rigFile, 54, rigBones));
                break;
            case ".mdl":
            case ".rmdl":
                source = ReadAppendCompiled(path, skeletonOnly);
                break;
            default:
                throw new FormatException("Append expects QC, QCI, SMD, supported DMX, MDL, RMDL, or RRIG.");
        }

        StudioBone[] bones = MergeSkeletons([destination.Bones, source.Bones]);
        if (skeletonOnly)
            return destination with { Bones = bones };

        if (destination.Lods is { Length: > 0 } || source.Lods is { Length: > 0 })
            throw new FormatException("Appending authored LOD geometry requires matching body slots.");
        int[] first = BoneRemap(destination.Bones, bones);
        int[] second = BoneRemap(source.Bones, bones);
        var attachments = MergeNativeAttachments(destination, source);
        bones = RemapNativeBoneProcedures(destination, source, bones, attachments);
        var groups = AdaptGroups(destination, first).Concat(AdaptGroups(source, second)).ToArray();
        int corners = groups.Sum(group => group.Options.Sum(option => option.Corners.Length));
        if (corners > MaxDecodedCorners)
            throw new FormatException("Appended assets exceed available memory for geometry.");
        var geometry = groups.SelectMany(group => group.Options).SelectMany(option => option.Corners).ToArray();
        var chains = AdaptChains(destination.IkChains, first)
            .Concat(AdaptChains(source.IkChains, second)).ToArray();
        if (chains.Length != chains.Select(chain => chain.Name).Distinct(StringComparer.OrdinalIgnoreCase).Count())
            throw new FormatException("Appended assets have a conflicting IK chain name.");
        long sampleCount = 0;
        foreach (var clip in destination.Clips.Concat(source.Clips))
            sampleCount += (long)bones.Length * (clip.Frames.Length
                + (clip.Blend?.AdditionalFrames.Sum(frames => (long)frames.Length) ?? 0));
        if (sampleCount > MaxPoseSamples)
            throw new FormatException("Appended assets exceed the animation pose budget.");
        var clips = AdaptClips(destination, bones, first, 0)
            .Concat(AdaptClips(source, bones, second, destination.IkChains?.Length ?? 0)).ToArray();
        if (clips.Length > 256
            || clips.Length != clips.Select(clip => clip.Name).Distinct(StringComparer.OrdinalIgnoreCase).Count())
            throw new FormatException("Appended assets have duplicate sequence names or exceed 256 sequences.");
        if (destination.Transitions is not null && source.Transitions is not null)
            throw new FormatException(
                "Appending two independent transition graphs requires a combined authored graph.");
        StudioTransitions? transitions = destination.Transitions
            ?? RebaseAppendedTransitions(source.Transitions, destination.Clips.Length, source.Clips.Length);
        if (destination.Collision is not null && source.Collision is not null)
            throw new FormatException(
                "Appending two independent physics solids requires a combined collision SMD.");
        StudioCollision? collision = destination.Collision is { } baseCollision ? RemapCollision(baseCollision, first)
            : source.Collision is { } importedCollision ? RemapCollision(importedCollision, second) : null;
        bool staticProp = destination.StaticProp && bones.Length == 1 && clips.Length == 0 && collision?.Ragdoll is null;
        if (collision is { Ragdoll: null } && !staticProp)
            throw new FormatException("Merged rigid collision needs one static root and no animated sequences.");
        if (destination.EmbeddedBvh is not null && source.EmbeddedBvh is not null)
            throw new FormatException(
                "Appending two embedded BVHs requires a combined authored BVH surface.");
        var materials = new Dictionary<string, StudioMaterialInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (var material in (destination.Materials ?? []).Concat(source.Materials ?? []))
        {
            if (materials.TryGetValue(material.Name, out var existing)
                && (existing.Guid != material.Guid || existing.Type != material.Type))
                throw new FormatException($"Conflicting native material records: {material.Name}");
            materials.TryAdd(material.Name, material);
        }
        var paths = (destination.MaterialPaths ?? []).Concat(source.MaterialPaths ?? [])
            .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        var skins = MergeSkins(destination.SkinGroup, source.SkinGroup, geometry);
        return new StudioAsset(bones, geometry, clips, staticProp, chains, transitions, collision,
            groups, skins, paths, materials.Values.ToArray(), destination.EmbeddedBvh ?? source.EmbeddedBvh,
            MergePoseParameters(destination, source), attachments, destination.Metadata);
    }

    private static StudioCollision RemapCollision(StudioCollision collision, int[] map)
    {
        StudioJointPair[]? RemapPairs(StudioJointPair[]? pairs) => pairs?.Select(pair =>
            new StudioJointPair(map[pair.First], map[pair.Second])).ToArray();
        var ragdoll = collision.Ragdoll;
        if (ragdoll is not null)
            ragdoll = ragdoll with
            {
                RootBone = map[ragdoll.RootBone],
                Solids = ragdoll.Solids.Select(solid => solid with
                {
                    Bone = map[solid.Bone],
                    Parent = solid.Parent.HasValue ? map[solid.Parent.Value] : null
                }).ToArray(),
                Constraints = ragdoll.Constraints.Select(rule => rule with
                {
                    Bone = map[rule.Bone], Parent = map[rule.Parent]
                }).ToArray(),
                Pairs = RemapPairs(ragdoll.Pairs),
                Merges = RemapPairs(ragdoll.Merges)
            };
        return collision with
        {
            Ragdoll = ragdoll,
            Hulls = collision.Hulls.Select(hull => hull with { Bone = map[hull.Bone] }).ToArray()
        };
    }

    private static StudioAsset ReadAppendCompiled(string path, bool skeletonOnly)
    {
        var (model, version, bones, staticProp) = ReadModel(path);
        if (skeletonOnly)
            return new StudioAsset(bones, [], []);
        var graph = ReadTransitionTable(model, version);
        var groups = model.I32(0xec) == 0 ? [] : version == 53
            ? DecodeTfBodyGroups(model, bones)
            : DecodeApexBodyGroups(model, ModelInput.Open(LocalPath(Path.ChangeExtension(path, ".vg"))), bones);
        var clips = staticProp ? [] : version == 53
            ? DecodeTfClips(model, bones, graph) : DecodeApexClips(model, bones);
        if (!staticProp && clips.Length != model.I32(0xc0) && graph?.ApexRows is not null)
            throw new FormatException(
                "Apex append cannot reindex a sparse graph with unavailable sequence slots.");
        var geometry = groups.SelectMany(group => group.Options).SelectMany(option => option.Corners).ToArray();
        StudioCollision? collision = ReadModelCollision(model, version, bones, null);
        StudioApexBvh? bvh = null;
        if (version == 54 && model.I32(0x214) != 0)
        {
            try { bvh = DecodeApexEmbeddedBvh(model); }
            catch (NotSupportedException error)
            {
                Console.Error.WriteLine($"Warning: appended BVH omitted: {error.Message}");
            }
        }
        bool hasSkins = model.I32(0xd0) != 0;
        StudioSkinGroup? skins = !hasSkins ? null
            : version == 53 ? DecodeTfSkinGroup(model) : DecodeApexSkinGroup(model);
        return new StudioAsset(bones, geometry, clips, staticProp, ReadIkChains(model, version, bones.Length), graph,
            collision, groups, skins,
            version == 53 ? DecodeTfMaterialPaths(model) : DecodeApexMaterialPaths(model),
            version == 54 && hasSkins ? DecodeApexMaterialInfo(model) : null, bvh, ReadPoseParameters(model, version),
            ReadNativeAttachments(model, version, bones));
    }

    private static StudioAsset ReadAppendSource(string path, AppendInput input, StudioAsset destination, int jobs,
        bool skeletonOnly)
    {
        ParsedSmd source = ReadSmdSource(path, false, 1);
        if (input.AnimationName is null
            && (source.HasMesh && skeletonOnly || !source.HasMesh && source.Frames.Length == 1))
            return new StudioAsset(source.Bones, [], []);
        if (source.HasMesh && input.AnimationName is null)
        {
            source = ReadMeshSmd(path, jobs);
            string name = Path.GetFileNameWithoutExtension(path);
            ValidateBoneName(name);
            return new StudioAsset(source.Bones, source.Corners, [],
                BodyGroups: [new StudioBodyGroup(name, [new StudioBodyOption(name, source.Corners)])]);
        }

        string clipName = input.AnimationName ?? Path.GetFileNameWithoutExtension(path);
        ValidateBoneName(clipName);
        var host = destination.Bones.ToDictionary(bone => bone.Name, StringComparer.OrdinalIgnoreCase);
        StudioBone[] bind = source.Bones.Select(bone => host.TryGetValue(bone.Name, out var target)
            ? bone with { Bind = target.Bind } : bone).ToArray();
        return new StudioAsset(bind, [], skeletonOnly ? []
            : [new StudioClip(clipName, input.Fps ?? source.SourceFps ?? 30, false, source.Frames)]);
    }

    private static IEnumerable<StudioBodyGroup> AdaptGroups(StudioAsset asset, int[] map)
    {
        if (asset.BodyGroups is null)
            yield break;
        foreach (StudioBodyGroup group in asset.BodyGroups)
            yield return group with
            {
                Options = group.Options
                    .Select(option => option with { Corners = RemapCorners(option.Corners, map) }).ToArray()
            };
    }

    private static IEnumerable<StudioIkChain> AdaptChains(StudioIkChain[]? chains, int[] map) =>
        (chains ?? []).Select(chain => chain with { Links = chain.Links.Select(link => map[link]).ToArray() });

    private static IEnumerable<StudioClip> AdaptClips(StudioAsset source, StudioBone[] bones, int[] map, int chainBase)
    {
        foreach (StudioClip clip in source.Clips)
        {
            // Unmapped bones hold the bind pose (or identity for additive clips); build that row once per clip.
            StudioPose[] rest = bones.Select(bone => clip.Additive
                ? new StudioPose(Vector3.Zero, Quaternion.Identity) : bone.Bind).ToArray();
            StudioPose[][] Expand(StudioPose[][] frames)
            {
                var result = new StudioPose[frames.Length][];
                for (int i = 0; i < frames.Length; i++)
                {
                    var row = (StudioPose[])rest.Clone();
                    for (int bone = 0; bone < map.Length; bone++)
                        row[map[bone]] = frames[i][bone];
                    result[i] = row;
                }
                return result;
            }

            float[]? weights = null;
            if (clip.BoneWeights is not null || map.Length != bones.Length)
            {
                weights = new float[bones.Length];
                for (int i = 0; i < map.Length; i++)
                    weights[map[i]] = clip.BoneWeights?[i] ?? 1;
            }
            StudioBlend? blend = clip.Blend is null ? null
                : clip.Blend with { AdditionalFrames = clip.Blend.AdditionalFrames.Select(Expand).ToArray() };
            yield return clip with
            {
                Frames = Expand(clip.Frames), Blend = blend, BoneWeights = weights,
                IkLocks = clip.IkLocks?
                    .Select(item => item with { Chain = checked(item.Chain + chainBase) }).ToArray(),
                Native = RemapNativeSequence(clip.Native, map, chainBase, source.IkChains?.Length ?? 0)
            };
        }
    }

    private static StudioTransitions? RebaseAppendedTransitions(StudioTransitions? graph, int offset, int count)
    {
        if (graph?.ApexRows is not { } rows)
            return graph;
        return graph with
        {
            ApexRows = rows.Select(row => row.Select(edge =>
            {
                if (edge.Sequence >= count)
                    throw new FormatException(
                        "Appended Apex transition uses an external or omitted sequence slot.");
                return edge with { Sequence = checked((ushort)(edge.Sequence + offset)) };
            }).ToArray()).ToArray()
        };
    }

    private static StudioSkinGroup? MergeSkins(StudioSkinGroup? first, StudioSkinGroup? second, Corner[] geometry)
    {
        if (first is null || second is null)
            return NormalizeSkinGroup(first ?? second, geometry);
        int count = Math.Max(first.Families.Length, second.Families.Length);
        if (first.Families.Length != 1 && first.Families.Length != count
            || second.Families.Length != 1 && second.Families.Length != count)
            throw new FormatException("Appended skin families need compatible family counts.");
        string[][] families = new string[count][];
        for (int i = 0; i < count; i++)
        {
            var row = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            Add(first);
            Add(second);
            families[i] = row.Values.ToArray();

            void Add(StudioSkinGroup group)
            {
                string[] values = group.Families[group.Families.Length == 1 ? 0 : i];
                if (values.Length != group.Families[0].Length)
                    throw new FormatException("Skin family rows must match the base family length.");
                for (int j = 0; j < values.Length; j++)
                {
                    string key = group.Families[0][j];
                    if (!row.TryAdd(key, values[j]) && !row[key].Equals(values[j], StringComparison.OrdinalIgnoreCase))
                        throw new FormatException($"Conflicting skin replacement for {key}.");
                }
            }
        }
        string?[] names = new string?[count];
        for (int i = 1; i < count; i++)
        {
            string? primary = first.FamilyNames is { } a && a.Length > i ? a[i] : null;
            string? secondary = second.FamilyNames is { } b && b.Length > i ? b[i] : null;
            if (primary is not null && secondary is not null && primary != secondary)
                throw new FormatException($"Conflicting skin labels in family {i}.");
            names[i] = primary ?? secondary;
        }
        return NormalizeSkinGroup(new StudioSkinGroup(first.Name, families, names), geometry);
    }
}

