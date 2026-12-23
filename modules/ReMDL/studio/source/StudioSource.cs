using System.Runtime.ExceptionServices;
using System.Buffers;
using System.Globalization;
using System.Text.RegularExpressions;

readonly record struct StudioPose(Vector3 Position, Quaternion Rotation, Vector3? Scale = null);
sealed record StudioBone(string Name, int Parent, StudioPose Bind, NativeBoneProcedure? Procedure = null);
readonly record struct BoneWeight(int Bone, float Weight);
sealed record StudioAutoLayer(string Sequence, string? Pose, uint Flags, float Start, float Peak, float Tail, float End);
sealed record StudioPoseParameter(string Name, float Start, float End, float Loop = 0);
sealed record StudioBlendAxis(string Name, float Start, float End, float[]? Keys = null, float Loop = 0);
sealed record StudioBlend(int Width, int Height, StudioPose[][][] AdditionalFrames,
    StudioBlendAxis? X = null, StudioBlendAxis? Y = null);
sealed record StudioTransitionEdge(ushort Destination, ushort Sequence);
sealed record StudioTransitions(string[] Nodes, byte[] Matrix, StudioTransitionEdge[][]? ApexRows = null);
sealed record StudioSequenceTransition(string? Entry, string? Exit, int Flags = 0,
    float EntryPhase = 0, float ExitPhase = 0);
sealed record StudioSequenceActivity(string? Name, int Id, int Weight);
sealed record StudioActivityModifier(string Name, bool Negated = false);
sealed record StudioAnimEvent(float Cycle, int Id, int Type, string? Name, string Options);
sealed record StudioClip(string Name, float Fps, bool Loop, StudioPose[][] Frames,
    bool Additive = false, StudioBlend? Blend = null, bool Post = false, Vector4[]? RootMotion = null,
    StudioIkLock[]? IkLocks = null, StudioSequenceTransition? Transition = null,
    StudioSequenceActivity? Activity = null, StudioActivityModifier[]? Modifiers = null,
    StudioAnimEvent[]? Events = null, float[]? BoneWeights = null, float FadeIn = .2f, float FadeOut = .2f,
    StudioAutoLayer[]? Layers = null, NativeSequenceFeatures? Native = null);
sealed record StudioAsset(StudioBone[] Bones, Corner[] Corners, StudioClip[] Clips, bool StaticProp = false,
    StudioIkChain[]? IkChains = null, StudioTransitions? Transitions = null, StudioCollision? Collision = null,
    StudioBodyGroup[]? BodyGroups = null, StudioSkinGroup? SkinGroup = null, string[]? MaterialPaths = null,
    StudioMaterialInfo[]? Materials = null, StudioApexBvh? EmbeddedBvh = null,
    StudioPoseParameter[]? PoseParameters = null, NativeAttachment[]? Attachments = null,
    QcModelMetadata? Metadata = null, StudioLod[]? Lods = null);

static partial class StudioCompiler
{
    private const int MaxBones = 256;
    // Decoded element counts are bounded by host memory and the CLR array length, never by preset numbers.
    private static int poseSampleCapacity, decodedCornerCapacity;
    private static int MaxPoseSamples => poseSampleCapacity != 0 ? poseSampleCapacity
        : poseSampleCapacity = MemoryBoundCount(System.Runtime.CompilerServices.Unsafe.SizeOf<StudioPose>());
    private static int MaxDecodedCorners => decodedCornerCapacity != 0 ? decodedCornerCapacity
        : decodedCornerCapacity = MemoryBoundCount(System.Runtime.CompilerServices.Unsafe.SizeOf<Corner>());

    private static int MemoryBoundCount(long bytesPerItem)
    {
        var memory = GC.GetGCMemoryInfo();
        long available = Math.Max(0, memory.TotalAvailableMemoryBytes - memory.MemoryLoadBytes);
        return (int)Math.Clamp(available / Math.Max(1, bytesPerItem), 1, Array.MaxLength);
    }

    // Aggregate QC-library work reserves for parsed poses, source text and compiler copies per sample.
    private static int QcLibraryPoseBudget() => MemoryBoundCount(192L * 4);

    private static readonly Quaternion SourceBasis = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2);

    private sealed record ParsedSmd(StudioBone[] Bones, Corner[] Corners, StudioPose[][] Frames,
        bool HasMesh = false, float? SourceFps = null);
    private sealed record QcLine(string[] Fields, string Path);
    private sealed record SequenceInput(string Name, string[] Paths, float Fps, bool Loop, bool FpsAuthored,
        bool Additive, bool Post, int Width, StudioBlendAxis[] Axes, string? Motion, IkLockInput[] Locks,
        StudioSequenceTransition? Transition, StudioSequenceActivity? Activity,
        StudioActivityModifier[] Modifiers, EventInput[] Events, string? WeightList, string?[] AnimationWeightLists,
        float FadeIn, float FadeOut, string? SubtractSource, int SubtractFrame, int? FirstFrame, int? LastFrame,
        bool Reverse, StudioAutoLayer[] Layers, string? NativeFile, NativeSequenceFeatures? NativeOptions,
        bool NoAnimation = false);
    private sealed record AnimationAlias(string Path, string? WeightList);
    private sealed record EventInput(float? Cycle, int? Frame, int Id, int Type, string? Name, string Options);
    private sealed record IkLockInput(string Name, float Position, float Rotation, int Flags);
    private sealed record IkInput(string Name, string[] Bones, bool Explicit, Vector3 Knee,
        float? Cosine, int LinkType, Vector3[]? LinkKnees);

    private static (string Name, StudioAsset Asset) ReadQc(string path, int jobs, bool skeletonOnly = false,
        string[]? extraSources = null, HashSet<string>? appendStack = null, bool allowEmptyGeometry = false,
        ModelInputBudget? inputBudget = null)
    {
        path = LocalPath(path);
        appendStack ??= new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (appendStack.Count >= 16 || !appendStack.Add(path))
            throw new FormatException("QC append cycle or nesting limit reached.");
        try
        {
            return ReadQcCore(path, jobs, skeletonOnly, extraSources ?? [], appendStack, allowEmptyGeometry,
                inputBudget ?? new ModelInputBudget());
        }
        finally
        {
            appendStack.Remove(path);
        }
    }

    private static (string Name, StudioAsset Asset) ReadQcCore(string path, int jobs, bool skeletonOnly,
        string[] extraSources, HashSet<string> appendStack, bool allowEmptyGeometry, ModelInputBudget budget)
    {
        string? name = null;
        string? mesh = null;
        string? rigSource = null;
        var jiggles = new List<string[]>();
        string? nativeRigFile = null;
        static bool IsQci(string file) => Path.GetExtension(file).Equals(".qci", StringComparison.OrdinalIgnoreCase);
        var appends = new List<AppendInput>(extraSources.Where(file => !IsQci(file))
            .Select(file => new AppendInput(file)));
        var bodies = new List<BodyInput>();
        var materialPaths = new List<string>();
        var materialOverrides = new List<StudioMaterialInfo>();
        var materialRenames = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var skinNames = new Dictionary<int, string>();
        StudioSkinGroup? skinGroup = null;
        string? collisionMesh = null;
        string[]? ragdollOptions = null;
        CollisionTextBlock[]? collisionText = null;
        BvhInput? bvh = null;
        float collisionMass = 1;
        bool staticProp = false;
        var declarations = new List<string[]>();
        var attachments = new List<NativeAttachment>();
        var metadata = new QcModelMetadata();
        var levels = new List<LodSource>();
        var sequences = new List<(string[] Fields, string Source)>();
        var ikInputs = new List<IkInput>();
        var transitionNodes = new List<string>();
        var apexRows = new Dictionary<string, StudioTransitionEdge[]>(StringComparer.OrdinalIgnoreCase);
        var transitionRows = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        var skips = new List<string[]>();
        var poseParameters = new Dictionary<string, StudioPoseParameter>(StringComparer.OrdinalIgnoreCase);
        var aliases = new Dictionary<string, AnimationAlias>(StringComparer.OrdinalIgnoreCase);
        var weightLists = new Dictionary<string, Dictionary<string, float>>(StringComparer.OrdinalIgnoreCase);
        Dictionary<string, float>? defaultWeights = null;
        int fileCount = 0;
        void VisitQc(string included)
        {
            budget.Consume();
            budget.ConsumeQc(new FileInfo(included).Length);
            if (++fileCount > 64)
                throw new FormatException("QC include count exceeds 64.");
        }
        var includes = extraSources.Where(IsQci);
        var activeIncludes = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        IEnumerable<QcLine> Primary()
        {
            if (Path.GetExtension(path).ToLowerInvariant() is not (".smd" or ".dmx"))
                return ReadQcLines(path, activeIncludes, VisitQc);
            string stem = Regex.Replace(Path.GetFileNameWithoutExtension(path), @"[^A-Za-z0-9_-]", "_");
            return new QcLine[]
            {
                new(["$modelname", stem + ".mdl"], path),
                new(["$body", "mesh", Path.GetFileName(path)], path)
            };
        }
        var statements = Primary().Concat(includes.SelectMany(file => ReadQcLines(file, activeIncludes, VisitQc)));
        foreach (var statement in statements)
        {
            string[] fields = statement.Fields;
            switch (fields[0].ToLowerInvariant())
            {
                case "$jigglebone" when fields.Length >= 5:
                    jiggles.Add(fields); break;
                case "$lod" when fields.Length>=2 && levels.Count<7:
                    levels.Add(ParseLod(statement.Path,fields));
                    break;
                case "$modelname" when fields.Length == 2 && name is null:
                    name = fields[1].Replace('\\', '/');
                    break;
                case "$staticprop" when fields.Length == 1 && !staticProp:
                    staticProp = true;
                    break;
                case "$model" or "$body" when fields.Length == 3 && bodies.Count < 256:
                    ValidateBoneName(fields[1]);
                    bodies.Add(new BodyInput(fields[1], [StudioOption(statement.Path, fields[2])]));
                    break;
                case "$native-rig" when fields.Length == 2 && nativeRigFile is null:
                    nativeRigFile = LocalPath(Path.GetFullPath(fields[1], Path.GetDirectoryName(statement.Path)!));
                    break;
                case "$rig" when fields.Length == 2 && rigSource is null:
                    rigSource = ResolveSmd(statement.Path, fields[1]);
                    break;
                case "$append" when fields.Length == 2 && appends.Count < 64:
                    appends.Add(new AppendInput(ResolveAppend(statement.Path, fields[1])));
                    break;
                case "$appendanimation" when fields.Length is 3 or 4 && appends.Count < 64:
                    ValidateBoneName(fields[1]);
                    float appendRate = fields.Length == 4 ? Number(fields[3]) : 30;
                    if (appendRate is <= 0 or > 1000)
                        throw new FormatException("Appended animation FPS must be in (0,1000].");
                    appends.Add(new AppendInput(ResolveSmd(statement.Path, fields[2]), fields[1], appendRate));
                    break;
                case "$bodygroup" when fields.Length >= 3 && bodies.Count < 256:
                    bodies.Add(ParseBody(fields, statement.Path));
                    break;
                case "$texturegroup" when fields.Length >= 5 && skinGroup is null:
                    skinGroup = ParseTextureGroup(fields);
                    break;
                case "$skinname" when fields.Length == 3 && skinNames.Count < 255:
                    ValidateBoneName(fields[2]);
                    if (!skinNames.TryAdd(BoneId(fields[1]), fields[2]))
                        throw new FormatException("Duplicate skin family name.");
                    break;
                case "$cdmaterials" when fields.Length >= 2 && materialPaths.Count + fields.Length <= 65:
                    materialPaths.AddRange(fields.Skip(1).Select(NormalizeMaterialPath));
                    break;
                case "$renamematerial" when fields.Length == 3 && materialRenames.Count < 256:
                    if (!materialRenames.TryAdd(NormalizeMaterial(fields[1]), NormalizeMaterial(fields[2])))
                        throw new FormatException("Duplicate material rename.");
                    break;
                case "$material" when fields.Length == 4 && materialOverrides.Count < 256:
                    var material = ParseMaterialOverride(fields);
                    if (materialOverrides.Any(item =>
                        item.Name.Equals(material.Name, StringComparison.OrdinalIgnoreCase)))
                        throw new FormatException($"Duplicate material override: {material.Name}");
                    materialOverrides.Add(material);
                    break;
                case "$animation" when fields.Length == 3 || fields.Length == 5
                    && fields[3].Equals("weightlist", StringComparison.OrdinalIgnoreCase):
                    ValidateBoneName(fields[1]);
                    if (fields.Length == 5)
                        ValidateBoneName(fields[4]);
                    if (!aliases.TryAdd(fields[1], new AnimationAlias(ResolveSmd(statement.Path, fields[2]),
                        fields.Length == 5 ? fields[4] : null)))
                        throw new FormatException($"Duplicate animation name: {fields[1]}");
                    break;
                case "$weightlist" when fields.Length >= 2 && weightLists.Count < 128:
                    ValidateBoneName(fields[1]);
                    if (!weightLists.TryAdd(fields[1], ParseWeightEntries(fields, 2)))
                        throw new FormatException($"Duplicate weight list: {fields[1]}");
                    break;
                case "$defaultweightlist" when defaultWeights is null:
                    defaultWeights = ParseWeightEntries(fields, 1);
                    break;
                case "$sequence" when fields.Length >= 3:
                    sequences.Add((fields, statement.Path));
                    break;
                case "$apexbvh" when fields.Length >= 2 && bvh is null:
                    string bvhPath = IsBvhDocument(fields[1])
                        ? ResolveAppend(statement.Path, fields[1]) : ResolveSmd(statement.Path, fields[1]);
                    bvh = new BvhInput(bvhPath, fields[2..], statement.Path);
                    break;
                case "$collisionjoints" when fields.Length >= 2 && collisionMesh is null:
                    collisionMesh = ResolveSmd(statement.Path, fields[1]);
                    ragdollOptions = fields[2..];
                    break;
                case "$collisionmodel" when collisionMesh is null && fields.Length is 2 or 4:
                    collisionMesh = ResolveSmd(statement.Path, fields[1]);
                    if (fields.Length == 4)
                    {
                        if (!fields[2].Equals("$mass", StringComparison.OrdinalIgnoreCase))
                            throw new FormatException("Only $mass is supported in a $collisionmodel block.");
                        collisionMass = Number(fields[3]);
                    }
                    if (!float.IsFinite(collisionMass) || collisionMass <= 0)
                        throw new FormatException("Collision mass must be finite and positive.");
                    break;
                case "$collisiontext" when collisionText is null:
                    collisionText = ReadCollisionText(fields[1..], statement.Path);
                    break;
                case "$transitionnodes" when fields.Length >= 2 && transitionNodes.Count + fields.Length - 1 <= 255:
                    transitionNodes.AddRange(fields[1..]);
                    break;
                case "$transitionrow" when fields.Length is >= 3 and <= 257:
                    if (transitionRows.Count >= 255
                        || !transitionRows.TryAdd(fields[1], fields[2..].Select(text =>
                            byte.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out byte id)
                                ? id : throw new FormatException("Invalid transition cell.")).ToArray()))
                        throw new FormatException("Invalid or repeated transition row.");
                    break;
                case "$apextransitionrow" or "$apextransitionappend"
                    when fields.Length is >= 2 and <= 512 && fields.Length % 2 == 0:
                    var row = new StudioTransitionEdge[(fields.Length - 2) / 2];
                    for (int i = 0; i < row.Length; i++)
                    {
                        if (!ushort.TryParse(fields[2 + 2 * i], NumberStyles.None, CultureInfo.InvariantCulture,
                                out ushort node)
                            || !ushort.TryParse(fields[3 + 2 * i], NumberStyles.None, CultureInfo.InvariantCulture,
                                out ushort sequence))
                            throw new FormatException("Invalid Apex transition edge.");
                        row[i] = new StudioTransitionEdge(node, sequence);
                    }
                    if (fields[0].Equals("$apextransitionappend", StringComparison.OrdinalIgnoreCase))
                    {
                        if (!apexRows.TryGetValue(fields[1], out var oldRow) || oldRow.Length + row.Length > 65536)
                            throw new FormatException("Invalid Apex transition row continuation.");
                        apexRows[fields[1]] = oldRow.Concat(row).ToArray();
                    }
                    else if (apexRows.Count >= 255 || !apexRows.TryAdd(fields[1], row))
                    {
                        throw new FormatException("Repeated or excessive Apex transition row.");
                    }
                    break;
                case "$skiptransition" when fields.Length is >= 3 and <= 256:
                    if (skips.Count >= 256)
                        throw new FormatException("Too many $skiptransition groups.");
                    skips.Add(fields[1..]);
                    break;
                case "$ikchain" or "$ikchainlinks" when fields.Length >= 3:
                    if (ikInputs.Count >= 256)
                        throw new FormatException("QC defines too many IK chains.");
                    ikInputs.Add(ParseIk(fields));
                    break;
                case "$poseparameter" when fields.Length >= 4:
                    var parameter = ParsePoseParameter(fields);
                    if (!poseParameters.TryAdd(parameter.Name, parameter))
                        throw new FormatException("Duplicate QC pose parameter.");
                    break;
                case "$attachment" when attachments.Count < 4096 && (fields.Length == 6 ||
                    fields.Length == 10 && fields[6].Equals("rotate", StringComparison.OrdinalIgnoreCase)):
                {
                    var pose = ReadPose([fields[3], fields[4], fields[5],
                        .. (fields.Length == 10 ? fields[7..] : new[] {"0","0","0"})], 0, true);
                    var m = Matrix4x4.CreateFromQuaternion(pose.Rotation);
                    var attachment = new NativeAttachment(fields[1], fields[2],
                        [m.M11, m.M21, m.M31, pose.Position.X,
                         m.M12, m.M22, m.M32, pose.Position.Y,
                         m.M13, m.M23, m.M33, pose.Position.Z]);
                    var previous = attachments.Find(a =>
                        a.Name.Equals(attachment.Name, StringComparison.OrdinalIgnoreCase));
                    if (previous is null)
                        attachments.Add(attachment);
                    else if (!EquivalentAttachment(previous, attachment))
                        throw new FormatException($"Conflicting attachment definitions for '{attachment.Name}'.");
                    break;
                }
                case "$definebone" when fields.Length is 9 or 12 or 15:
                    declarations.Add(fields);
                    break;
                default:
                    if (!ReadModelDirective(metadata, fields))
                        throw new FormatException(
                            $"{statement.Path}: unsupported, malformed or repeated QC command: {fields[0]}");
                    break;
            }
        }
        var optionPaths = bodies.SelectMany(body => body.Options).Select(option => option.Path).OfType<string>();
        mesh = optionPaths.FirstOrDefault();
        if (allowEmptyGeometry && rigSource is null && mesh is null && sequences.Count != 0)
            rigSource = ParseSequence(sequences[0].Fields, sequences[0].Source, aliases).Paths[0];
        if (name is null || (mesh is null && rigSource is null))
            throw new FormatException("QC requires $modelname and a render mesh or $rig source.");
        if (name.EndsWith(".rmdl", StringComparison.OrdinalIgnoreCase)) name = name[..^5] + ".mdl";
        ValidateModelName(name);
        if (bodies.Sum(body => body.Options.Length) > 256)
            throw new FormatException("QC has too many body alternatives.");
        var parsedBodies = new Dictionary<string, ParsedSmd>(StringComparer.OrdinalIgnoreCase);
        int geometryBudget = MaxDecodedCorners;
        foreach (string sourcePath in optionPaths)
        {
            if (!parsedBodies.TryGetValue(sourcePath, out var parsed))
            {
                parsed = ReadSmdSource(sourcePath, !skeletonOnly, jobs);
                parsedBodies.Add(sourcePath, parsed);
            }
            geometryBudget -= parsed.Corners.Length;
            if (geometryBudget < 0)
                throw new FormatException("Bodygroups exceed the total geometry budget.");
        }
        var sourceSkeletons = parsedBodies.Values.Select(file => file.Bones);
        if (rigSource is not null)
            sourceSkeletons = new[] { ReadSmdSource(rigSource, false, 1).Bones }.Concat(sourceSkeletons);
        StudioBone[] mergedBones = MergeSkeletons(sourceSkeletons);
        var groups = bodies.Select(group => new StudioBodyGroup(group.Name, group.Options.Select(option =>
        {
            if (option.Path is null)
                return new StudioBodyOption(option.Name, []);
            var parsed = parsedBodies[option.Path];
            return new StudioBodyOption(option.Name,
                RemapCorners(parsed.Corners, BoneRemap(parsed.Bones, mergedBones), materialRenames));
        }).ToArray())).ToArray();
        var allCorners = groups.SelectMany(group => group.Options).SelectMany(option => option.Corners).ToArray();
        var reference = new ParsedSmd(mergedBones, allCorners, [mergedBones.Select(bone => bone.Bind).ToArray()]);
        if (skinGroup is not null && materialRenames.Count > 0)
            skinGroup = skinGroup with { Families = skinGroup.Families.Select(family =>
                family.Select(material => materialRenames.GetValueOrDefault(material) ?? material).ToArray())
                .ToArray() };
        skinGroup = NormalizeSkinGroup(skinGroup, allCorners, skinNames);
        ValidateDeclarations(declarations, reference.Bones);
        ResolveMetadata(metadata, reference.Bones, attachments);
        var resolvedWeights = weightLists.ToDictionary(item => item.Key,
            item => ResolveBoneWeights(item.Value, reference.Bones), StringComparer.OrdinalIgnoreCase);
        float[]? defaultBoneWeights = defaultWeights is null ? null
            : ResolveBoneWeights(defaultWeights, reference.Bones);

        if (staticProp && (reference.Bones.Length != 1 || reference.Bones[0].Bind.Position != Vector3.Zero
            || MathF.Abs(reference.Bones[0].Bind.Rotation.W) < 0.999999f))
            throw new FormatException("$staticprop requires one root with an identity bind pose.");
        if (skeletonOnly)
        {
            var skeleton = new StudioAsset(reference.Bones, [], [], staticProp);
            foreach (var input in appends)
                skeleton = AppendToAsset(skeleton, input, jobs, appendStack, true, budget);
            return (name, skeleton);
        }
        var inputClips = sequences.Select(one => ParseSequence(one.Fields, one.Source, aliases)).ToArray();
        if (inputClips.Length > 256
            || inputClips.DistinctBy(one => one.Name, StringComparer.OrdinalIgnoreCase).Count() != inputClips.Length)
            throw new FormatException("QC contains too many sequences or duplicate sequence names.");
        var ikChains = ResolveIk(ikInputs, reference.Bones);
        var ikIndices = ikChains.Select((chain, index) => (chain.Name, index))
            .ToDictionary(one => one.Name, one => one.index, StringComparer.OrdinalIgnoreCase);
        if (staticProp && ikChains.Length != 0)
            throw new FormatException("$staticprop cannot define IK chains.");
        var clips = new List<StudioClip>();
        int samples = 0;
        int libraryPoseBudget = QcLibraryPoseBudget();
        var animationSources = new AnimationSourceCache(staticProp ? []
            : inputClips.Where(clip => !clip.NoAnimation).SelectMany(clip => clip.Paths), jobs);
        foreach (var sequence in inputClips)
        {
            if (staticProp)
            {
                if (sequence.Paths is [var bindPath] && !sequence.Additive && sequence.Motion is null
                    && !sequence.Loop && sequence.Locks.Length == 0 && sequence.Transition is null
                    && sequence.Activity is null && sequence.Modifiers.Length == 0 && sequence.Events.Length == 0
                    && sequence.WeightList is null && sequence.AnimationWeightLists.All(value => value is null)
                    && sequence.Layers.Length == 0
                    && sequence.NativeOptions is null && sequence.NativeFile is null
                    && sequence.FirstFrame is null && sequence.SubtractSource is null
                    && (string.Equals(bindPath, mesh, StringComparison.OrdinalIgnoreCase)
                        || RemapFrames(ReadSmdSource(bindPath, false, 1), reference.Bones).Length == 1))
                    continue;
                throw new FormatException("$staticprop cannot include animated sequences.");
            }
            foreach (var axis in sequence.Axes)
                if (poseParameters.TryGetValue(axis.Name, out StudioPoseParameter? declared)
                    && (MathF.Min(axis.Start, axis.End) < declared.Start
                        || MathF.Max(axis.Start, axis.End) > declared.End))
                    throw new FormatException($"Blend range exceeds pose parameter {axis.Name}.");
            var variants = new List<StudioPose[][]>();
            float? rate = sequence.FpsAuthored ? sequence.Fps : null;
            foreach (string animationPath in sequence.Paths)
            {
                // noanimation has no pose samples, even when an exporter names an empty SMD.
                var animation = sequence.NoAnimation
                    ? new ParsedSmd(reference.Bones, [], [reference.Bones.Select(b => b.Bind).ToArray()])
                    : animationSources.Take(animationPath);
                float clipRate = sequence.FpsAuthored ? sequence.Fps : animation.SourceFps ?? sequence.Fps;
                if (rate.HasValue && rate.Value != clipRate)
                    throw new FormatException(
                        "Blend sources have different playback rates. Set a common QC fps explicitly.");
                rate = clipRate;
                var frames = PrepareSequenceFrames(sequence, animation, reference.Bones, aliases);
                samples = checked(samples + frames.Length * reference.Bones.Length);
                if (samples > libraryPoseBudget)
                    throw new FormatException($"QC animation pose budget exceeded "
                        + $"({libraryPoseBudget} samples available for this memory pool).");
                if (variants.Count > 0 && variants[0].Length != frames.Length)
                    throw new FormatException("All animations of a blend grid must have the same frame count.");
                variants.Add(frames);
            }
            StudioBlend? blend = variants.Count > 1 ? new StudioBlend(sequence.Width,
                variants.Count / sequence.Width, variants.Skip(1).ToArray(),
                sequence.Width > 1 ? sequence.Axes[0] : null,
                variants.Count / sequence.Width > 1 ? sequence.Axes[^1] : null) : null;
            if (sequence.Motion is not null && (sequence.Additive || blend is not null))
                throw new FormatException("Explicit root movement currently requires a single non-additive clip.");
            var events = sequence.Events.Select(item => ResolveEvent(item, variants[0].Length)).ToArray();
            CheckAnimationWindows(sequence.Name, events, variants[0].Length);
            clips.Add(new StudioClip(sequence.Name, rate ?? sequence.Fps, sequence.Loop, variants[0],
                sequence.Additive, blend, sequence.Post,
                sequence.Motion is null ? null : ReadRootMotion(sequence.Motion, variants[0].Length),
                sequence.Locks.Select(one => new StudioIkLock(ikIndices.TryGetValue(one.Name, out int chain)
                    ? chain : throw new FormatException($"Unknown IK lock chain: {one.Name}"),
                    one.Position, one.Rotation, one.Flags)).ToArray(), sequence.Transition,
                sequence.Activity, sequence.Modifiers,
                events,
                sequence.NoAnimation ? new float[reference.Bones.Length]
                    : ResolveSequenceWeights(sequence, resolvedWeights, defaultBoneWeights),
                sequence.FadeIn, sequence.FadeOut, sequence.Layers,
                MergeNativeOptions(sequence.NativeOptions, sequence.NativeFile)));
        }

        var transitions = BuildTransitions(transitionNodes.Count == 0 ? null : transitionNodes.ToArray(),
            transitionRows, apexRows, skips, clips);
        if (staticProp && transitions is not null)
            throw new FormatException("$staticprop cannot define a transition matrix.");
        if (collisionText is { Length: > 0 } && collisionMesh is null)
            throw new FormatException("$collisiontext needs $collisionmodel or $collisionjoints in the same QC. "
                + "Its blocks are stored with the physics data.");
        var asset = new StudioAsset(reference.Bones, reference.Corners, clips.ToArray(), staticProp, ikChains,
            transitions,
            collisionMesh is null ? null : (ragdollOptions is null
                ? ReadCollisionSmd(collisionMesh, reference.Bones, collisionMass, staticProp)
                : ReadRagdollSmd(collisionMesh, ragdollOptions, reference.Bones, staticProp))
                with { TextBlocks = collisionText },
            groups, skinGroup, materialPaths.Count == 0 ? null : materialPaths.ToArray(),
            materialOverrides.Count == 0 ? null : materialOverrides.ToArray(),
            bvh is null ? null : ReadBvhInput(bvh, reference.Bones));
        if (appends.Count > 64)
            throw new FormatException("Too many appended assets.");
        asset = asset with
        {
            PoseParameters = poseParameters.Values.ToArray(),
            Metadata = metadata,
            Attachments = attachments.Count == 0 ? null : attachments.ToArray()
        };
        if (levels.Count > 0)
            asset = asset with
            {
                Lods = ResolveLods(levels, bodies, parsedBodies, mergedBones, materialRenames, jobs, geometryBudget)
            };
        if (jiggles.Count > 0)
            asset = ApplyNativeRig(asset,
                new NativeRigFeatures(jiggles.Select(f => ParseJiggle(f, asset.Bones)).ToArray()));
        if (nativeRigFile is not null)
            asset = ApplyNativeRig(asset, ReadAnimationOptions<NativeRigFeatures>(nativeRigFile));
        foreach (var input in appends)
            asset = AppendToAsset(asset, input, jobs, appendStack, false, budget);
        ResolveBoneFollowers(metadata, asset.Bones, asset.Collision);
        if (!allowEmptyGeometry && asset.Corners.Length == 0)
            throw new FormatException("The output model needs at least one render mesh.");
        return (name, asset);
    }

    private static IEnumerable<QcLine> ReadQcLines(string path, HashSet<string> active, Action<string> visit)
    {
        path = LocalPath(path);
        visit(path);
        if (active.Count >= 16 || !active.Add(path))
            throw new FormatException("QC include cycle or nesting limit reached.");
        try
        {
            var lines = ReadText(path).Select(Tokenize)
                .Where(fields => fields.Length != 0).ToArray();
            for (int i = 0; i < lines.Length; i++)
            {
                string[] fields = lines[i];
                if (fields.Length == 2 && (fields[0].Equals("$include", StringComparison.OrdinalIgnoreCase)
                    || fields[0].Equals("$append", StringComparison.OrdinalIgnoreCase)
                    && Path.GetExtension(fields[1]).Equals(".qci", StringComparison.OrdinalIgnoreCase)))
                {
                    string include = LocalPath(Path.GetFullPath(fields[1], Path.GetDirectoryName(path)!));
                    if (Path.GetExtension(include).ToLowerInvariant() is not (".qc" or ".qci"))
                        throw new FormatException("QC includes require .qc or .qci files.");
                    foreach (var line in ReadQcLines(include, active, visit))
                        yield return line;
                    continue;
                }

                string command = fields[0].ToLowerInvariant();
                if (command is "$jigglebone" or "$lod" or "$keyvalues" or "$sequence" or "$weightlist"
                    or "$defaultweightlist" or "$collisionmodel" or "$collisionjoints" or "$apexbvh" or "$bodygroup"
                    or "$texturegroup" or "$collisiontext")
                {
                    if (!fields.Contains(OpenBrace) && i + 1 < lines.Length && lines[i + 1][0] == OpenBrace)
                        fields = fields.Concat(lines[++i]).ToArray();
                    int opening = Array.IndexOf(fields, OpenBrace);
                    if (opening >= 0)
                    {
                        var block = fields.ToList();
                        int nesting = 0;
                        int closing = -1;
                        for (int token = opening; ; token++)
                        {
                            if (token == block.Count)
                            {
                                if (block.Count > 70_000 || ++i >= lines.Length)
                                    throw new FormatException("Sequence block is too large or unterminated.");
                                block.AddRange(lines[i]);
                            }
                            string value = block[token];
                            if (value == OpenBrace)
                                nesting++;
                            else if (value == CloseBrace && --nesting == 0)
                            {
                                closing = token;
                                break;
                            }
                            int maxNesting = command == "$keyvalues" ? 32
                                : command is "$jigglebone" or "$sequence" or "$texturegroup" or "$collisiontext" ? 2 : 1;
                            if (nesting > maxNesting)
                                throw new FormatException($"{command} braces are nested too deeply.");
                        }
                        bool validOpening = command switch
                        {
                            "$sequence" => opening is 2 or 3,
                            "$jigglebone" or "$lod" or "$weightlist" or "$collisionmodel" or "$collisionjoints"
                                or "$apexbvh" or "$bodygroup" or "$texturegroup" => opening == 2,
                            _ => opening == 1
                        };
                        if (closing != block.Count - 1 || !validOpening)
                            throw new FormatException($"Expected one {command} block.");
                        block.RemoveAt(closing);
                        block.RemoveAt(opening);
                        fields = block.ToArray();
                    }
                }
                yield return new QcLine(fields, path);
            }
        }
        finally
        {
            active.Remove(path);
        }
    }

    private static SequenceInput ParseSequence(string[] fields, string qc, Dictionary<string, AnimationAlias> aliases)
    {
        ValidateBoneName(fields[1]);
        float fps = 30;
        bool loop = false;
        bool fpsSet = false;
        bool delta = false;
        bool post = false;
        int width = 0;
        string? motion = null;
        string? entry = null;
        string? exit = null;
        int transitionFlags = 0;
        float? entryPhase = null;
        float? exitPhase = null;
        string? nativeFile = null, cyclePose = null, nativeKeyValues = null;
        int nativeFlags = 0;
        bool noAnimation = false;
        var layers = new List<StudioAutoLayer>();
        bool hasTransition = false;
        float fadeIn = .2f, fadeOut = .2f;
        string? subtractSource = null; int subtractFrame = 0;
        int? firstFrame = null, lastFrame = null; bool reverse = false;
        StudioSequenceActivity? activity = null;
        var modifiers = new List<StudioActivityModifier>();
        var events = new List<EventInput>();
        var axes = new List<StudioBlendAxis>();
        var paths = new List<string>();
        var sourceLists = new List<string?>();
        string? weightList = null;
        var keys = new Dictionary<string, float[]>(StringComparer.OrdinalIgnoreCase);
        var loops = new Dictionary<string, float>(StringComparer.OrdinalIgnoreCase);
        var locks = new List<IkLockInput>();
        for (int i = 2; i < fields.Length; i++)
        {
            switch (fields[i].ToLowerInvariant())
            {
                case "loop" when !loop:
                    loop = true;
                    break;
                case "fps" when !fpsSet && i + 1 < fields.Length:
                    fps = Number(fields[++i]);
                    fpsSet = true;
                    break;
                case "delta" or "predelta" when !delta:
                    post = fields[i].Equals("delta", StringComparison.OrdinalIgnoreCase);
                    delta = true;
                    break;
                case "noanimation" when !noAnimation: noAnimation = true; break;
                case "snap": nativeFlags |= 2; break;
                case "autoplay": nativeFlags |= 8; break;
                case "realtime": nativeFlags |= 0x100; break;
                case "local": nativeFlags |= 0x200; break;
                case "hidden": nativeFlags |= 0x400; break;
                case "cyclepose" when cyclePose is null && i + 1 < fields.Length:
                    cyclePose = fields[++i]; ValidateBoneName(cyclePose); nativeFlags |= 0x80; break;
                case "keyvalues" when nativeKeyValues is null && i + 1 < fields.Length && fields[i + 1] == OpenBrace:
                    int nesting = 0; var keyText = new System.Text.StringBuilder();
                    for (i++; i < fields.Length; i++)
                    {
                        string token = fields[i];
                        if (token == OpenBrace) { nesting++; keyText.Append("{ "); }
                        else if (token == CloseBrace) { keyText.Append("} "); if (--nesting == 0) break; }
                        else keyText.Append(System.Text.Json.JsonSerializer.Serialize(token)).Append(' ');
                    }
                    if (nesting != 0) throw new FormatException("Unterminated sequence keyvalues block.");
                    nativeKeyValues = keyText.ToString(); break;
                case "native" when nativeFile is null && i + 1 < fields.Length:
                    nativeFile = LocalPath(Path.GetFullPath(fields[++i], Path.GetDirectoryName(qc)!));
                    break;
                case "addlayer" when i + 1 < fields.Length && layers.Count < 256:
                    layers.Add(new StudioAutoLayer(fields[++i], null, 0, 0, 0, 1, 1));
                    break;
                case "autolayer" when i + 7 < fields.Length && layers.Count < 256:
                    string layerSequence = fields[++i], layerPose = fields[++i];
                    if (!uint.TryParse(fields[++i], NumberStyles.Integer, CultureInfo.InvariantCulture,
                            out uint layerFlags))
                        throw new FormatException("Invalid autolayer flags.");
                    layers.Add(new StudioAutoLayer(layerSequence, layerPose.Length == 0 ? null : layerPose,
                        layerFlags, Number(fields[++i]), Number(fields[++i]), Number(fields[++i]), Number(fields[++i])));
                    break;
                case "fadein" when i + 1 < fields.Length:
                    fadeIn = Number(fields[++i]);
                    if (fadeIn < 0) throw new FormatException("fadein must be nonnegative.");
                    break;
                case "fadeout" when i + 1 < fields.Length:
                    fadeOut = Number(fields[++i]);
                    if (fadeOut < 0) throw new FormatException("fadeout must be nonnegative.");
                    break;
                case "subtract" or "presubtract" when subtractSource is null && i + 2 < fields.Length:
                    post = fields[i].Equals("subtract", StringComparison.OrdinalIgnoreCase);
                    delta = true;
                    string subtract = fields[++i];
                    subtractSource = aliases.TryGetValue(subtract, out var subtractAlias) ? subtractAlias.Path
                        : ResolveSmd(qc, subtract);
                    subtractFrame = ReadIntField(fields[++i], "subtraction frame");
                    if (subtractFrame < 0) throw new FormatException("Subtraction frame must be nonnegative.");
                    break;
                case "frames" when firstFrame is null && i + 2 < fields.Length:
                    firstFrame = ReadIntField(fields[++i], "first frame");
                    lastFrame = ReadIntField(fields[++i], "last frame");
                    if (firstFrame < 0 || lastFrame < firstFrame) throw new FormatException("Invalid frame range.");
                    break;
                case "reverse" when !reverse:
                    reverse = true;
                    break;
                case "weightlist" when weightList is null && i + 1 < fields.Length:
                    weightList = fields[++i];
                    ValidateBoneName(weightList);
                    break;
                case "activity" when activity is null && i + 2 < fields.Length:
                    activity = ParseActivity(fields[++i], -1, ReadIntField(fields[++i], "activity weight"));
                    break;
                case "activitymeta" when activity is null && i + 3 < fields.Length:
                    activity = ParseActivity(fields[++i], ReadIntField(fields[++i], "activity ID"),
                        ReadIntField(fields[++i], "activity weight"));
                    break;
                case var token when activity is null && token.StartsWith("act_", StringComparison.Ordinal)
                    && token.All(ch => char.IsAsciiLetterOrDigit(ch) || ch == '_') && i + 1 < fields.Length:
                    activity = ParseActivity(fields[i], -1, ReadIntField(fields[++i], "activity weight"));
                    break;
                case "activitymodifier" or "activitymodifier_not"
                    when i + 1 < fields.Length:
                    bool negated = fields[i].Equals("activitymodifier_not", StringComparison.OrdinalIgnoreCase);
                    string modifier = fields[++i];
                    if (!negated && modifier.StartsWith('!'))
                    {
                        negated = true;
                        modifier = modifier[1..];
                    }
                    if (i + 1 < fields.Length && fields[i + 1].Equals("negate", StringComparison.OrdinalIgnoreCase))
                    {
                        negated = true;
                        i++;
                    }
                    ValidateBoneName(modifier);
                    modifiers.Add(new StudioActivityModifier(modifier, negated));
                    break;
                case "activitymodifiermeta" when i + 2 < fields.Length:
                    string exactModifier = fields[++i];
                    ValidateBoneName(exactModifier);
                    modifiers.Add(new StudioActivityModifier(exactModifier, fields[++i] switch
                    {
                        "0" => false,
                        "1" => true,
                        _ => throw new FormatException("Modifier negation must be 0 or 1.")
                    }));
                    break;
                case OpenBrace:
                    int endToken = Array.IndexOf(fields, CloseBrace, i + 1);
                    if (endToken < 0 || endToken - i is < 4 or > 5
                        || !fields[i + 1].Equals("event", StringComparison.OrdinalIgnoreCase))
                        throw new FormatException("Expected { event ID_OR_NAME FRAME [OPTIONS] }.");
                    events.Add(ParseFrameEvent(fields[i + 2], fields[i + 3],
                        endToken - i == 5 ? fields[i + 4] : ""));
                    i = endToken;
                    break;
                case "event" when i + 2 < fields.Length:
                    events.Add(ParseFrameEvent(fields[++i], fields[++i], ""));
                    break;
                case "eventcycle" or "eventcycle64" when i + 5 < fields.Length:
                    bool encoded = fields[i].Equals("eventcycle64", StringComparison.OrdinalIgnoreCase);
                    float cycle = Number(fields[++i]);
                    int eventId = ReadIntField(fields[++i], "event ID");
                    int eventType = ReadIntField(fields[++i], "event type");
                    string eventName = fields[++i];
                    if (eventName.Length != 0)
                        ValidateBoneName(eventName);
                    string options = fields[++i];
                    if (encoded)
                    {
                        if (options.Length > 344)
                            throw new FormatException("Encoded event options exceed 255 bytes.");
                        options = System.Text.Encoding.Latin1.GetString(Convert.FromBase64String(options));
                    }
                    ValidateEventOptions(options);
                    events.Add(new EventInput(cycle, null, eventId, eventType,
                        eventName.Length == 0 ? null : eventName, options));
                    break;
                case "node" when !hasTransition && i + 1 < fields.Length:
                    entry = exit = fields[++i];
                    hasTransition = true;
                    break;
                case "transition" or "rtransition" when !hasTransition && i + 2 < fields.Length:
                    transitionFlags = fields[i].Equals("rtransition", StringComparison.OrdinalIgnoreCase) ? 1 : 0;
                    entry = fields[++i];
                    exit = fields[++i];
                    hasTransition = true;
                    break;
                case "transitionmeta"
                    when !hasTransition && entryPhase is null && exitPhase is null && i + 5 < fields.Length:
                    entry = fields[++i];
                    exit = fields[++i];
                    if (!int.TryParse(fields[++i], NumberStyles.Integer, CultureInfo.InvariantCulture,
                            out transitionFlags))
                        throw new FormatException("Invalid transition node flags.");
                    entryPhase = Number(fields[++i]);
                    exitPhase = Number(fields[++i]);
                    hasTransition = true;
                    break;
                case "entryphase" when entryPhase is null && i + 1 < fields.Length:
                    entryPhase = Number(fields[++i]);
                    break;
                case "exitphase" when exitPhase is null && i + 1 < fields.Length:
                    exitPhase = Number(fields[++i]);
                    break;
                case "blendwidth" when width == 0 && i + 1 < fields.Length:
                    width = BoneId(fields[++i]);
                    if (width == 0)
                        throw new FormatException("Blend width must be positive.");
                    break;
                case "blend" when axes.Count < 2 && i + 3 < fields.Length:
                    string name = fields[++i];
                    ValidateBoneName(name);
                    float start = Number(fields[++i]);
                    float end = Number(fields[++i]);
                    if (start == end || axes.Any(axis => axis.Name.Equals(name, StringComparison.OrdinalIgnoreCase)))
                        throw new FormatException("Invalid or duplicate blend axis.");
                    axes.Add(new StudioBlendAxis(name, start, end));
                    break;
                case "blendloop" when i + 2 < fields.Length && loops.Count < 2:
                    string loopAxis = fields[++i];
                    float period = Number(fields[++i]);
                    if (period <= 0 || !loops.TryAdd(loopAxis, period))
                        throw new FormatException("Invalid or duplicate blend loop.");
                    break;
                case "blendkeys" when i + 3 < fields.Length && keys.Count < 2:
                    string axisName = fields[++i];
                    int keyCount = BoneId(fields[++i]);
                    if (keyCount is < 2 or > 64 || i + keyCount >= fields.Length)
                        throw new FormatException("Invalid blend key count.");
                    var values = new float[keyCount];
                    for (int key = 0; key < keyCount; key++)
                        values[key] = Number(fields[++i]);
                    if (!keys.TryAdd(axisName, values))
                        throw new FormatException("Duplicate blend keys.");
                    break;
                case "iklock" when i + 3 < fields.Length:
                    string chain = fields[++i];
                    ValidateBoneName(chain);
                    float posWeight = Number(fields[++i]);
                    float rotWeight = Number(fields[++i]);
                    int flags = 0;
                    if (i + 2 < fields.Length && fields[i + 1].Equals("flags", StringComparison.OrdinalIgnoreCase))
                    {
                        i += 2;
                        if (!int.TryParse(fields[i], NumberStyles.Integer, CultureInfo.InvariantCulture, out flags))
                            throw new FormatException("Invalid IK lock flags.");
                    }
                    if (posWeight is < 0 or > 1 || rotWeight is < 0 or > 1
                        || locks.Any(item => item.Name.Equals(chain, StringComparison.OrdinalIgnoreCase)))
                        throw new FormatException("Invalid weights or duplicate IK lock chain.");
                    locks.Add(new IkLockInput(chain, posWeight, rotWeight, flags));
                    break;
                case "rootmotion" when motion is null && i + 1 < fields.Length:
                    motion = LocalPath(Path.GetFullPath(fields[++i], Path.GetDirectoryName(qc)!));
                    if (!motion.EndsWith(".motion", StringComparison.OrdinalIgnoreCase))
                        throw new FormatException("Explicit root motion requires a .motion file.");
                    break;
                default:
                    if (paths.Count >= 64)
                        throw new FormatException("Blend grid exceeds the 64-clip limit.");
                    if (aliases.TryGetValue(fields[i], out var alias))
                    {
                        paths.Add(alias.Path);
                        sourceLists.Add(alias.WeightList);
                    }
                    else
                    {
                        paths.Add(ResolveSmd(qc, fields[i]));
                        sourceLists.Add(null);
                    }
                    break;
            }
        }
        if (fps <= 0 || fps > 1000 || paths.Count == 0)
            throw new FormatException("Sequence needs clips and FPS in the range (0, 1000].");
        if (width == 0)
            width = paths.Count;
        int height = paths.Count / width;
        if (paths.Count % width != 0 || axes.Count != (width > 1 ? 1 : 0) + (height > 1 ? 1 : 0))
            throw new FormatException(
                "Blend grid needs a rectangular clip list and an axis for every active dimension.");
        for (int i = 0; i < axes.Count; i++)
        {
            var axis = axes[i];
            loops.Remove(axis.Name, out float period);
            if (!keys.Remove(axis.Name, out float[]? positions))
            {
                axes[i] = axis with { Loop = period };
                continue;
            }
            int dimension = i == 0 && width > 1 ? width : height;
            if (positions.Length != dimension
                || Enumerable.Range(1, positions.Length - 1).Any(index =>
                    axis.End > axis.Start ? positions[index] <= positions[index - 1]
                        : positions[index] >= positions[index - 1]))
                throw new FormatException("Blend keys must be strictly ordered, and have one value per sample.");
            axes[i] = axis with { Keys = positions, Loop = period };
        }
        if (keys.Count != 0 || loops.Count != 0)
            throw new FormatException("Blend keys or loop refer to an unknown axis.");
        foreach (string? node in new[] { entry, exit })
            if (!string.IsNullOrEmpty(node))
                ValidateBoneName(node);
        StudioSequenceTransition? transition = hasTransition || entryPhase.HasValue || exitPhase.HasValue
            ? new StudioSequenceTransition(string.IsNullOrEmpty(entry) ? null : entry,
                string.IsNullOrEmpty(exit) ? null : exit, transitionFlags, entryPhase ?? 0, exitPhase ?? 0)
            : null;
        var nativeOptions = nativeFlags == 0 && nativeKeyValues is null ? null
            : new NativeSequenceFeatures(Flags: nativeFlags, CyclePose: cyclePose, KeyValues: nativeKeyValues);
        return new SequenceInput(fields[1], paths.ToArray(), fps, loop, fpsSet, delta, post, width, axes.ToArray(),
            motion, locks.ToArray(), transition, activity, modifiers.ToArray(), events.ToArray(),
            weightList, sourceLists.ToArray(), fadeIn, fadeOut, subtractSource, subtractFrame, firstFrame, lastFrame,
            reverse, layers.ToArray(), nativeFile, nativeOptions, noAnimation);
    }

    private static StudioCollision ReadCollisionSmd(string path, StudioBone[] bones, float mass, bool staticProp)
    {
        var source = ReadMeshSmd(path, 1);
        if (!staticProp || bones.Length != 1 || source.Bones.Length != 1
            || source.Bones[0].Bind.Position != Vector3.Zero
            || MathF.Abs(source.Bones[0].Bind.Rotation.W) < 0.999999f
            || source.Corners.Any(corner => corner.Weights is not null))
            throw new FormatException("$collisionmodel requires a rigid static prop and one identity root.");
        if (source.Corners.Length > 12_288)
            throw new FormatException("Collision SMD exceeds the supported triangle budget.");
        var groups = new Dictionary<string, List<Corner>>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < source.Corners.Length; i += 3)
        {
            string material = source.Corners[i].Material;
            if (!groups.TryGetValue(material, out var group))
                groups.Add(material, group = []);
            group.Add(source.Corners[i]);
            group.Add(source.Corners[i + 1]);
            group.Add(source.Corners[i + 2]);
        }
        var hulls = new List<StudioCollisionHull>();
        foreach (var group in groups.Values)
        {
            var vertices = new List<Vector3>();
            var byPoint = new Dictionary<Vector3, int>();
            var indices = new int[group.Count];
            for (int i = 0; i < group.Count; i++)
            {
                Vector3 point = group[i].Position;
                if (point.LengthSquared() > 3e12f)
                    throw new FormatException("Collision vertex is outside the supported range.");
                if (!byPoint.TryGetValue(point, out int index))
                {
                    byPoint.Add(point, index = vertices.Count);
                    vertices.Add(point);
                }
                indices[i] = index;
            }
            hulls.Add(new StudioCollisionHull(vertices.ToArray(), indices));
        }
        return new StudioCollision(hulls.ToArray(), mass);
    }

    private static Dictionary<string, float> ParseWeightEntries(string[] fields, int first)
    {
        if ((fields.Length - first) % 2 != 0 || (fields.Length - first) / 2 > MaxBones)
            throw new FormatException("A weight list needs bone/weight pairs.");
        var entries = new Dictionary<string, float>(StringComparer.OrdinalIgnoreCase);
        for (int i = first; i < fields.Length; i += 2)
        {
            ValidateBoneName(fields[i]);
            if (!entries.TryAdd(fields[i], Number(fields[i + 1])))
                throw new FormatException($"Duplicate weight for bone {fields[i]}.");
        }
        return entries;
    }

    private static float[] ResolveBoneWeights(Dictionary<string, float> entries, StudioBone[] bones)
    {
        var names = new HashSet<string>(bones.Select(bone => bone.Name), StringComparer.OrdinalIgnoreCase);
        foreach (string name in entries.Keys)
            if (!names.Contains(name))
                throw new FormatException($"Unknown weight-list bone: {name}");
        var weights = new float[bones.Length];
        for (int i = 0; i < weights.Length; i++)
            weights[i] = entries.TryGetValue(bones[i].Name, out float value)
                ? value : bones[i].Parent >= 0 ? weights[bones[i].Parent] : 0;
        return weights;
    }

    private static float[]? ResolveSequenceWeights(SequenceInput sequence,
        Dictionary<string, float[]> lists, float[]? defaultWeights)
    {
        float[]? Lookup(string? name) => name is null ? defaultWeights
            : lists.TryGetValue(name, out float[]? result) ? result
                : throw new FormatException($"Unknown sequence weight list: {name}");

        if (sequence.WeightList is not null)
            return Lookup(sequence.WeightList);
        float[]? weights = Lookup(sequence.AnimationWeightLists[0]);
        foreach (string? name in sequence.AnimationWeightLists.Skip(1))
        {
            var candidate = Lookup(name);
            bool equal = weights is null
                ? candidate is null || candidate.All(value => value == 1)
                : candidate is null ? weights.All(value => value == 1) : weights.SequenceEqual(candidate);
            if (!equal)
                throw new FormatException("All animations in a blend grid need the same sequence weight list.");
        }
        return weights;
    }

    private static int ReadIntField(string text, string field)
    {
        int value;
        if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            && int.TryParse(text.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out value))
            return value;
        if (int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out value))
            return value;
        throw new FormatException($"Invalid {field}.");
    }

    private static StudioSequenceActivity ParseActivity(string name, int id, int weight)
    {
        if (name.Length != 0)
            ValidateBoneName(name);
        return new StudioSequenceActivity(name.Length == 0 ? null : name, id, weight);
    }

    private static EventInput ParseFrameEvent(string identity, string frame, string options)
    {
        ValidateEventOptions(options);
        if (int.TryParse(identity, NumberStyles.Integer, CultureInfo.InvariantCulture, out int id)
            || identity.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            && int.TryParse(identity.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out id))
            return new EventInput(null, BoneId(frame), id, 0, null, options);
        ValidateBoneName(identity);
        return new EventInput(null, BoneId(frame), 0, 0x400, identity, options);
    }

    private static StudioAnimEvent ResolveEvent(EventInput item, int frames)
    {
        if (item.Cycle is float cycle)
            return new StudioAnimEvent(cycle, item.Id, item.Type, item.Name, item.Options);
        int frame = item.Frame!.Value;
        if (frame >= frames)
            throw new FormatException($"Animation event frame {frame} exceeds its {frames}-frame sequence.");
        return new StudioAnimEvent(frames == 1 ? 0 : (float)frame / (frames - 1),
            item.Id, item.Type, item.Name, item.Options);
    }

    private static void ValidateEventOptions(string options)
    {
        if (options.Length > 255 || options.Any(value => value is '\0' or > '\u00ff'))
            throw new FormatException("Event options must fit in 255 non-NUL bytes.");
    }

    private static StudioTransitions? BuildTransitions(string[]? declared,
        Dictionary<string, byte[]> rows, Dictionary<string, StudioTransitionEdge[]> sparse,
        List<string[]> skips, List<StudioClip> clips)
    {
        var names = new List<string>();
        var ordinals = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        void Add(string? name, bool allowExisting)
        {
            if (name is null)
                return;
            ValidateBoneName(name);
            if (ordinals.TryAdd(name, names.Count))
                names.Add(name);
            else if (!allowExisting)
                throw new FormatException($"Duplicate transition node: {name}");
            if (names.Count > 255)
                throw new FormatException("Transition matrix exceeds 255 nodes.");
        }

        if (declared is not null)
            foreach (string name in declared)
                Add(name, false);
        foreach (StudioClip clip in clips)
        {
            foreach (string? name in new[] { clip.Transition?.Entry, clip.Transition?.Exit })
            {
                if (name is not null && declared is not null && !ordinals.ContainsKey(name))
                    throw new FormatException($"Unknown declared transition node: {name}");
                Add(name, true);
            }
        }
        foreach (string[] skip in skips)
            foreach (string name in skip)
            {
                if (declared is not null && !ordinals.ContainsKey(name))
                    throw new FormatException($"Unknown declared transition node: {name}");
                Add(name, true);
            }
        int count = names.Count;
        if (count == 0 && rows.Count == 0 && sparse.Count == 0)
            return null;
        var matrix = new byte[count * count];
        if ((rows.Count != 0 || sparse.Count != 0) && declared is null)
            throw new FormatException("Explicit transition rows need $transitionnodes.");
        if (rows.Count != 0 && (rows.Count != count || skips.Count != 0))
            throw new FormatException("An explicit matrix needs one row per declared node and no $skiptransition.");
        for (int i = 0; i < count && rows.Count != 0; i++)
        {
            if (!rows.TryGetValue(names[i], out byte[]? row) || row.Length != count || row.Any(cell => cell > count))
                throw new FormatException($"Invalid transition row: {names[i]}");
            row.CopyTo(matrix, i * count);
        }

        var edges = new bool[count, count];
        var apex = Enumerable.Range(0, count).Select(_ => new List<StudioTransitionEdge>()).ToArray();
        for (int seq = 0; seq < clips.Count; seq++)
        {
            var transition = clips[seq].Transition;
            if (transition?.Entry is not { } entry || transition.Exit is not { } exit)
                continue;
            int from = ordinals[entry];
            int to = ordinals[exit];
            if (from == to)
                continue;
            AddEdge(from, to, seq);
            if ((transition.Flags & 1) != 0)
                AddEdge(to, from, seq);
        }
        void AddEdge(int from, int to, int sequence)
        {
            edges[from, to] = true;
            if (!apex[from].Any(edge => edge.Destination == to + 1))
                apex[from].Add(new StudioTransitionEdge((ushort)(to + 1), (ushort)sequence));
        }

        StudioTransitionEdge[][] apexOutput;
        if (sparse.Count != 0)
        {
            if (sparse.Count != count)
                throw new FormatException("Explicit Apex transitions need one row per declared node.");
            apexOutput = new StudioTransitionEdge[count][];
            for (int i = 0; i < count; i++)
            {
                if (!sparse.TryGetValue(names[i], out var row)
                    || row.Any(edge => edge.Destination == 0 || edge.Destination > count))
                    throw new FormatException($"Invalid Apex transition row: {names[i]}");
                apexOutput[i] = row;
            }
        }
        else
        {
            apexOutput = apex.Select(row => row.OrderBy(edge => edge.Destination).ToArray()).ToArray();
        }
        if (rows.Count != 0)
            return new StudioTransitions(names.ToArray(), matrix, apexOutput);

        foreach (string[] skip in skips)
            foreach (string from in skip)
                foreach (string to in skip)
                    if (ordinals[from] != ordinals[to])
                        edges[ordinals[from], ordinals[to]] = true;

        for (int origin = 0; origin < count; origin++)
        {
            var visited = new bool[count];
            var queue = new Queue<int>();
            visited[origin] = true;
            queue.Enqueue(origin);
            while (queue.TryDequeue(out int from))
            {
                for (int to = 0; to < count; to++)
                {
                    if (!edges[from, to] || visited[to])
                        continue;
                    visited[to] = true;
                    matrix[origin * count + to] = from == origin ? (byte)(to + 1) : matrix[origin * count + from];
                    queue.Enqueue(to);
                }
            }
        }
        return new StudioTransitions(names.ToArray(), matrix, apexOutput);
    }

    private static Vector4[] ReadRootMotion(string path, int count)
    {
        var result = new List<Vector4>();
        foreach (string line in ReadText(path))
        {
            var fields = Tokenize(line);
            if (fields.Length == 0)
                continue;
            if (fields.Length != 5 || result.Count >= count || BoneId(fields[0]) != result.Count)
                throw new FormatException("Root motion needs one numbered XYZ/yaw row per animation frame.");
            Vector3 point = RotateFromSmd(new Vector3(Number(fields[1]), Number(fields[2]), Number(fields[3])));
            float yaw = Number(fields[4]);
            if (point.LengthSquared() > 3e12f || MathF.Abs(yaw) > 100_000)
                throw new FormatException("Root motion sample is outside the supported range.");
            result.Add(new Vector4(point, yaw));
        }
        if (result.Count != count)
            throw new FormatException("Root motion sample count does not match its sequence.");
        return result.ToArray();
    }

    private static IkInput ParseIk(string[] fields)
    {
        ValidateBoneName(fields[1]);
        bool explicitLinks = fields[0].Equals("$ikchainlinks", StringComparison.OrdinalIgnoreCase);
        int next = explicitLinks ? Array.FindIndex(fields, 2, token =>
            token.ToLowerInvariant() is "knee" or "cosine" or "knees" or "type") : 3;
        if (next < 0)
            next = fields.Length;
        if (next < 3)
            throw new FormatException("IK chain is missing its bones.");
        var bones = fields[2..next];
        Vector3 knee = Vector3.Zero;
        float? cosine = null;
        Vector3[]? knees = null;
        int? type = null;
        bool kneeSet = false;
        while (next < fields.Length)
        {
            switch (fields[next++].ToLowerInvariant())
            {
                case "knee" when !kneeSet && next + 2 < fields.Length:
                    knee = ReadSmdVector(fields, next);
                    next += 3;
                    kneeSet = true;
                    break;
                case "cosine" when cosine is null && next < fields.Length:
                    cosine = Number(fields[next++]);
                    break;
                case "type" when explicitLinks && type is null && next < fields.Length:
                    if (!int.TryParse(fields[next++], NumberStyles.Integer, CultureInfo.InvariantCulture,
                            out int parsedType))
                        throw new FormatException("Invalid IK link type.");
                    type = parsedType;
                    break;
                case "knees" when explicitLinks && !kneeSet && next + 3 * bones.Length <= fields.Length:
                    knees = new Vector3[bones.Length];
                    for (int i = 0; i < knees.Length; i++, next += 3)
                        knees[i] = ReadSmdVector(fields, next);
                    knee = knees[0];
                    kneeSet = true;
                    break;
                default:
                    throw new FormatException("Unsupported or repeated IK chain option.");
            }
        }
        if (cosine is < -1 or > 1 || !float.IsFinite(knee.LengthSquared()))
            throw new FormatException("Invalid IK direction or cosine.");
        return new IkInput(fields[1], bones, explicitLinks, knee, cosine, type ?? 0, knees);
    }

    private static Vector3 ReadSmdVector(string[] fields, int at) =>
        RotateFromSmd(new Vector3(Number(fields[at]), Number(fields[at + 1]), Number(fields[at + 2])));

    private static StudioIkChain[] ResolveIk(List<IkInput> inputs, StudioBone[] bones)
    {
        var ordinals = bones.Select((bone, index) => (bone.Name, index))
            .ToDictionary(one => one.Name, one => one.index, StringComparer.OrdinalIgnoreCase);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var results = new List<StudioIkChain>();
        foreach (var input in inputs)
        {
            if (!names.Add(input.Name))
                throw new FormatException($"Duplicate IK chain: {input.Name}");
            int[] links = input.Bones.Select(name => ordinals.TryGetValue(name, out int index)
                ? index : throw new FormatException($"Unknown IK chain bone: {name}")).ToArray();
            if (!input.Explicit)
            {
                int end = links[0];
                int middle = bones[end].Parent;
                int start = middle < 0 ? -1 : bones[middle].Parent;
                if (start < 0)
                    throw new FormatException("IK chain end needs a parent and grandparent.");
                links = [start, middle, end];
            }
            if (!input.Explicit && (links.Length != 3 || bones[links[1]].Parent != links[0]
                || bones[links[2]].Parent != links[1]))
                throw new FormatException("IK chain requires three consecutive bones.");
            results.Add(new StudioIkChain(input.Name, links, input.Knee, input.Cosine ?? 0)
            {
                HasNativeCosine = input.Cosine.HasValue,
                LinkType = input.LinkType,
                LinkKnees = input.LinkKnees
            });
        }
        return results.ToArray();
    }

    private static string ResolveSmd(string qc, string reference)
    {
        if (Path.GetExtension(reference).Length == 0)
            reference += ".smd";
        if (!IsModelSource(reference))
            throw new FormatException("Expected SMD or supported DMX input.");
        return LocalPath(Path.GetFullPath(reference, Path.GetDirectoryName(qc)!));
    }

    private static string LocalPath(string path)
    {
        path = Path.GetFullPath(path);
        if (OperatingSystem.IsWindows())
        {
            if (path.StartsWith(@"\\", StringComparison.Ordinal) || path.AsSpan(2).Contains(':'))
                throw new FormatException("UNC, device and alternate stream paths are unsupported.");
            string root = Path.GetPathRoot(path)!;
            foreach (string part in path[root.Length..].Split(Path.DirectorySeparatorChar))
                if (Regex.IsMatch(part.Split('.')[0], @"\A(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])\z",
                    RegexOptions.IgnoreCase | RegexOptions.CultureInvariant))
                    throw new FormatException("Device names are unsupported.");
        }
        return path;
    }

    // Parses distinct animation sources ahead of use on up to `jobs` threads. A source shared by several
    // sequences is read once and released after its last use; a parse failure surfaces at its first use.
    private sealed class AnimationSourceCache
    {
        private readonly Dictionary<string, int> uses = new(StringComparer.Ordinal);
        private readonly Dictionary<string, (ParsedSmd? Parsed, ExceptionDispatchInfo? Error)> ready =
            new(StringComparer.Ordinal);
        private readonly string[] order;
        private readonly int jobs;
        private int next;

        public AnimationSourceCache(IEnumerable<string> paths, int jobs)
        {
            foreach (string path in paths)
                uses[path] = uses.GetValueOrDefault(path) + 1;
            order = uses.Keys.ToArray();
            this.jobs = Math.Max(1, jobs);
        }

        public ParsedSmd Take(string path)
        {
            // Sources are first requested in `order`, so a miss is always the next unparsed one.
            if (!ready.ContainsKey(path))
            {
                string[] batch = order.Skip(next).Take(jobs).ToArray();
                next += batch.Length;
                var results = new (ParsedSmd? Parsed, ExceptionDispatchInfo? Error)[batch.Length];
                Parallel.For(0, batch.Length, new ParallelOptions { MaxDegreeOfParallelism = jobs }, index =>
                {
                    try { results[index] = (ReadSmdSource(batch[index], false, 1), null); }
                    catch (Exception error) { results[index] = (null, ExceptionDispatchInfo.Capture(error)); }
                });
                for (int i = 0; i < batch.Length; i++)
                    ready.Add(batch[i], results[i]);
            }
            var (parsed, failure) = ready[path];
            failure?.Throw();
            if (--uses[path] == 0)
                ready.Remove(path);
            return parsed!;
        }
    }

    private static ParsedSmd ReadMeshSmd(string path, int jobs) => ReadSmdSource(path, true, jobs);

    private static bool IsModelSource(string path) =>
        Path.GetExtension(path).ToLowerInvariant() is ".smd" or ".dmx";

    private static ParsedSmd ReadSmdSource(string path, bool mesh, int jobs)
    {
        if (Path.GetExtension(path).Equals(".dmx", StringComparison.OrdinalIgnoreCase))
            return ReadDmxSource(LocalPath(path), mesh, jobs);
        using var lines = ReadText(LocalPath(path)).Select(Tokenize)
            .Where(line => line.Length != 0).GetEnumerator();
        string[]? Next() => lines.MoveNext() ? lines.Current : null;
        if (Next() is not ["version", "1"] || Next() is not ["nodes"])
            throw new FormatException("Expected SMD v1 nodes and skeleton sections.");

        var nodes = new Dictionary<int, (string Name, int Parent)>();
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string[]? current = Next();
        while (current is not ["end"])
        {
            if (nodes.Count >= MaxBones || current is not [var id, var name, var parent])
                throw new FormatException("SMD bone table is malformed or too large.");
            ValidateBoneName(name);
            if (!nodes.TryAdd(BoneId(id), (name, parent == "-1" ? -1 : BoneId(parent))) || !names.Add(name))
                throw new FormatException($"Duplicate SMD bone ID or name: {name}");
            current = Next();
        }
        var byId = new Dictionary<int, int>();
        var hierarchy = new List<(string Name, int Parent)>();
        var visiting = new HashSet<int>();
        foreach (int id in nodes.Keys)
            Visit(id);
        if (hierarchy.Count == 0 || Next() is not ["skeleton"])
            throw new FormatException("SMD is missing a bone table or skeleton.");
        current = Next();

        var frames = new List<StudioPose[]>();
        var present = new HashSet<int>();
        while (current is not ["end"])
        {
            if ((long)(frames.Count + 1) * hierarchy.Count > MaxPoseSamples
                || (mesh && frames.Count != 0)
                || current is not ["time", var frame] || BoneId(frame) != frames.Count)
                throw new FormatException(
                    "SMD frames must start at zero and be contiguous. Reference meshes need exactly one frame.");
            var pose = frames.Count == 0 ? new StudioPose[hierarchy.Count] : (StudioPose[])frames[^1].Clone();
            present.Clear();
            current = Next();
            while (current is { } row && row[0] is not ("end" or "time"))
            {
                if (row.Length is not (7 or 10) || !byId.TryGetValue(BoneId(row[0]), out int id) || !present.Add(id))
                    throw new FormatException("Unexpected or duplicate bone in SMD frame.");
                pose[id] = ReadPose(row, 1, false);
                current = Next();
            }
            if (frames.Count == 0 && present.Count != hierarchy.Count)
                throw new FormatException("SMD frame zero must contain every detected bone.");
            frames.Add(pose);
        }
        if (frames.Count == 0)
            throw new FormatException("SMD skeleton is empty.");

        var bones = hierarchy.Select((bone, i) => new StudioBone(bone.Name, bone.Parent, frames[0][i])).ToArray();
        current = Next();
        bool hasMesh = current is ["triangles"];
        if (!mesh)
        {
            if (current is not null && !hasMesh)
                throw new FormatException("Unexpected section following SMD skeleton.");
            return new ParsedSmd(bones, [], frames.ToArray(), hasMesh);
        }
        if (!hasMesh)
            throw new FormatException("SMD is missing a triangles section.");

        const int BatchTriangles = 4096;
        var blocks = new List<Corner[]>();
        var batch = new string[BatchTriangles * 4][];
        int totalCorners = 0;
        current = Next();
        while (current is not ["end"])
        {
            int count = 0;
            while (count < BatchTriangles && current is not ["end"])
            {
                if ((long)totalCorners + 3L * (count + 1) > MaxDecodedCorners)
                    throw new FormatException("SMD exceeds available memory for decoded triangles.");
                int row = 4 * count++;
                batch[row] = current ?? throw new FormatException("SMD triangles are unterminated.");
                for (int i = 1; i < 4; i++)
                    batch[row + i] = Next() ?? throw new FormatException("SMD triangle is incomplete.");
                current = Next();
            }
            var corners = new Corner[3 * count];
            if (count >= 2048 && jobs > 1)
            {
                var errors = new FormatException?[count];
                Parallel.For(0, count, new ParallelOptions { MaxDegreeOfParallelism = jobs }, index =>
                {
                    try { ReadWeightedTriangle(batch, 4 * index, corners, 3 * index, byId); }
                    catch (FormatException error) { errors[index] = error; }
                });
                if (errors.FirstOrDefault(error => error is not null) is { } first)
                    throw first;
            }
            else
            {
                for (int i = 0; i < count; i++)
                    ReadWeightedTriangle(batch, 4 * i, corners, 3 * i, byId);
            }
            blocks.Add(corners);
            totalCorners += corners.Length;
        }
        if (totalCorners == 0 || Next() is not null)
            throw new FormatException("SMD triangles are empty or have trailing sections.");
        var combined = new Corner[totalCorners];
        int output = 0;
        foreach (var block in blocks)
        {
            block.CopyTo(combined, output);
            output += block.Length;
        }
        return new ParsedSmd(bones, combined, frames.ToArray(), true);

        void Visit(int id)
        {
            if (byId.ContainsKey(id))
                return;
            if (!nodes.TryGetValue(id, out var node) || !visiting.Add(id))
                throw new FormatException("SMD bone hierarchy contains an unknown parent or a cycle.");
            if (node.Parent >= 0)
                Visit(node.Parent);
            byId.Add(id, hierarchy.Count);
            hierarchy.Add((node.Name, node.Parent < 0 ? -1 : byId[node.Parent]));
            visiting.Remove(id);
        }
    }

    private static readonly SearchValues<char> MaterialPathCharacters =
        SearchValues.Create("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./\\-");

    private static void ReadWeightedTriangle(string[][] lines, int start, Corner[] corners, int output,
        Dictionary<int, int> byId)
    {
        if (lines[start] is not [var material] || material.Length == 0
            || material.AsSpan().ContainsAnyExcept(MaterialPathCharacters))
            throw new FormatException("Triangle requires an ASCII SMD material path.");
        material = material.Replace('\\', '/');
        // One slot per link plus the implicit primary remainder; insertion order is preserved.
        Span<int> linkBones = stackalloc int[17];
        Span<float> linkWeights = stackalloc float[17];
        for (int i = 0; i < 3; i++)
        {
            string[] row = lines[start + 1 + i];
            if (row.Length < 9 || !byId.TryGetValue(BoneId(row[0]), out int primary))
                throw new FormatException("SMD corner refers to an unknown bone or lacks vertex fields.");
            int links = row.Length == 9 ? 0 : BoneId(row[9]);
            if (links > 16 || (row.Length != 9 && row.Length != 10 + 2 * links))
                throw new FormatException("SMD corner has an invalid weight link count.");
            BoneWeight[]? weights = primary == 0 ? null : [new BoneWeight(primary, 1)];
            if (links != 0)
            {
                int used = 0;
                float sum = 0;
                for (int j = 0; j < links; j++)
                {
                    if (!byId.TryGetValue(BoneId(row[10 + j * 2]), out int target))
                        throw new FormatException("SMD weight refers to an unknown bone.");
                    float weight = Number(row[11 + j * 2]);
                    if (weight < 0 || weight > 1 || linkBones[..used].Contains(target))
                        throw new FormatException("SMD weight is outside [0, 1] or duplicates a bone.");
                    linkBones[used] = target;
                    linkWeights[used++] = weight;
                    sum += weight;
                }
                if (sum > 1.0001f)
                    throw new FormatException("SMD weights exceed one.");
                if (sum < 0.9999f)
                {
                    int slot = linkBones[..used].IndexOf(primary);
                    if (slot < 0)
                    {
                        linkBones[used] = primary;
                        linkWeights[used++] = 1 - sum;
                    }
                    else
                        linkWeights[slot] += 1 - sum;
                }
                else if (sum != 1)
                    for (int j = 0; j < used; j++)
                        linkWeights[j] /= sum;
                int positive = 0;
                for (int j = 0; j < used; j++)
                    if (linkWeights[j] > 0)
                        positive++;
                weights = new BoneWeight[positive];
                for (int j = 0, k = 0; j < used; j++)
                    if (linkWeights[j] > 0)
                        weights[k++] = new BoneWeight(linkBones[j], linkWeights[j]);
                if (weights.Length > 16)
                    throw new FormatException("SMD corner uses more than sixteen influences.");
                if (weights is [BoneWeight { Bone: 0, Weight: 1 }])
                    weights = null;
            }
            var position = new Vector3(Number(row[1]), Number(row[2]), Number(row[3]));
            var normal = new Vector3(Number(row[4]), Number(row[5]), Number(row[6]));
            float length = normal.Length();
            if (!float.IsFinite(length) || length < 0.000001f)
                throw new FormatException("SMD vertex normal has invalid length.");
            corners[output + i] = new Corner(RotateFromSmd(position), RotateFromSmd(normal / length),
                new Vector2(Number(row[7]), 1 - Number(row[8])), material, weights);
        }
    }

    private static StudioPose[][] RemapFrames(ParsedSmd animation, StudioBone[] reference)
    {
        var map = animation.Bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(row => row.Name, row => row.i, StringComparer.OrdinalIgnoreCase);
        if (map.Count != reference.Length)
            throw new FormatException("Animation SMD and reference SMD have different bone counts.");
        var order = new int[reference.Length];
        for (int i = 0; i < order.Length; i++)
        {
            var bone = reference[i];
            if (!map.TryGetValue(bone.Name, out order[i]))
                throw new FormatException($"Animation is missing bone {bone.Name}.");
            int parent = animation.Bones[order[i]].Parent;
            if (parent < 0 ? bone.Parent >= 0 : (bone.Parent < 0
                || !animation.Bones[parent].Name.Equals(reference[bone.Parent].Name,
                    StringComparison.OrdinalIgnoreCase)))
                throw new FormatException($"Animation parent differs for bone {bone.Name}.");
        }
        return animation.Frames.Select(frame => order.Select(index => frame[index]).ToArray()).ToArray();
    }

    private static void ValidateDeclarations(List<string[]> declarations, StudioBone[] bones)
    {
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var byName = bones.ToDictionary(bone => bone.Name, StringComparer.OrdinalIgnoreCase);
        foreach (string[] fields in declarations)
        {
            if (!seen.Add(fields[1]) || !byName.TryGetValue(fields[1], out var bone))
                throw new FormatException($"$definebone repeats or refers to an unknown bone: {fields[1]}");
            string declaredParent = bone.Parent < 0 ? "" : bones[bone.Parent].Name;
            if (!string.Equals(fields[2], declaredParent, StringComparison.OrdinalIgnoreCase))
                throw new FormatException($"$definebone parent differs for bone {bone.Name}.");
            // Short Source declarations store pitch/yaw/roll. SMD bind poses use X/Y/Z.
            // Source QC stores pitch/yaw/roll. Native exports may use XYZ.
            // Only accept an ordering that agrees with the actual SMD bind.
            var sourcePose = ReadPose([fields[3], fields[4], fields[5], fields[8], fields[6], fields[7]], 0, true);
            var xyzPose = ReadPose(fields, 3, true);
            bool Matches(StudioPose pose) => Vector3.Distance(pose.Position, bone.Bind.Position) <= 0.001f
                && MathF.Abs(Quaternion.Dot(pose.Rotation, bone.Bind.Rotation)) >= 0.99999f;
            if ((!Matches(sourcePose) && !Matches(xyzPose))
                || fields.Skip(9).Any(field => MathF.Abs(Number(field)) > 0.001f))
                throw new FormatException($"$definebone bind transform or fixup differs for bone {bone.Name}.");
        }
    }

    private static StudioPose ReadPose(string[] fields, int at, bool degrees)
    {
        var position = new Vector3(Number(fields[at]), Number(fields[at + 1]), Number(fields[at + 2]));
        var euler = new Vector3(Number(fields[at + 3]), Number(fields[at + 4]), Number(fields[at + 5]));
        if (Vector3.Abs(position).LengthSquared() > 3e12f || Vector3.Abs(euler).LengthSquared() > 3e12f)
            throw new FormatException("SMD/QC bone transform is outside the supported range.");
        if (degrees)
            euler *= MathF.PI / 180;
        Quaternion rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, euler.Z)
            * Quaternion.CreateFromAxisAngle(Vector3.UnitY, euler.Y)
            * Quaternion.CreateFromAxisAngle(Vector3.UnitX, euler.X);
        Vector3? scale = null;
        if (!degrees && fields.Length == 10)
        {
            scale = new Vector3(Number(fields[at + 7]), Number(fields[at + 6]), Number(fields[at + 8]));
            if (scale.Value.LengthSquared() > 3e8f)
                throw new FormatException("Bone scale exceeds the supported range.");
            if (scale == Vector3.One)
                scale = null;
        }
        return new StudioPose(RotateFromSmd(position),
            Quaternion.Normalize(SourceBasis * rotation * Quaternion.Conjugate(SourceBasis)), scale);
    }

    private static Vector3 EulerFromQuaternion(Quaternion rotation)
    {
        rotation = Quaternion.Normalize(rotation);
        var (x, y, z, w) = (rotation.X, rotation.Y, rotation.Z, rotation.W);
        float pitch = Math.Clamp(2 * (w * y - z * x), -1, 1);
        if (MathF.Abs(pitch) >= 0.9999999f)
            return new Vector3(0, MathF.CopySign(MathF.PI / 2, pitch), 2 * MathF.Atan2(z, w));
        return new Vector3(MathF.Atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)),
            MathF.Asin(pitch), MathF.Atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)));
    }
}
