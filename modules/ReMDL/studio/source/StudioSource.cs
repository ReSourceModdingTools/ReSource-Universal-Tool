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
    StudioBlendAxis? X = null, StudioBlendAxis? Y = null, Vector4[][]? AdditionalMotion = null);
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
    StudioAutoLayer[]? Layers = null, NativeSequenceFeatures? Native = null, bool NoSequence = false);
sealed record StudioAsset(StudioBone[] Bones, Corner[] Corners, StudioClip[] Clips, bool StaticProp = false,
    StudioIkChain[]? IkChains = null, StudioTransitions? Transitions = null, StudioCollision? Collision = null,
    StudioBodyGroup[]? BodyGroups = null, StudioSkinGroup? SkinGroup = null, string[]? MaterialPaths = null,
    StudioMaterialInfo[]? Materials = null, StudioApexBvh? EmbeddedBvh = null,
    StudioPoseParameter[]? PoseParameters = null, NativeAttachment[]? Attachments = null,
    QcModelMetadata? Metadata = null, StudioLod[]? Lods = null);

static partial class StudioCompiler
{
    // Vertices, animation tracks and hitboxes store the bone in 1 byte.
    private const int MaxBones = 256;
    // Bones a vertex can follow in each target format.
    private const int MaxVertexInfluences = 16;
    private const int TfVertexInfluences = 3;

    /// <summary>Keeps the strongest weights where a vertex follows more bones than the target stores, and says so.</summary>
    private static StudioAsset LimitVertexWeights(StudioAsset asset, int limit, string target)
    {
        int cut = 0;
        float lost = 0;
        Corner Limited(Corner corner)
        {
            if (corner.Weights is not { } weights || weights.Length <= limit)
                return corner;
            BoneWeight[] kept = weights.OrderByDescending(link => link.Weight).Take(limit).ToArray();
            float total = kept.Sum(link => link.Weight);
            cut++;
            lost = MathF.Max(lost, 1 - total / weights.Sum(link => link.Weight));
            return corner with { Weights = kept.Select(link => link with { Weight = link.Weight / total }).ToArray() };
        }
        StudioBodyGroup[] Groups(StudioBodyGroup[] groups) => groups.Select(group => group with
        {
            Options = group.Options.Select(option => option with { Corners = option.Corners.Select(Limited).ToArray() })
                .ToArray()
        }).ToArray();
        static bool Over(Corner[] corners, int limit) => corners.Any(corner => corner.Weights?.Length > limit);

        var levels = asset.Lods ?? [];
        if (!Over(asset.Corners, limit) && !levels.Any(level => level.Bodies.Any(body =>
                body.Options.Any(option => Over(option.Corners, limit)))))
            return asset;
        var bodies = asset.BodyGroups is null ? null : Groups(asset.BodyGroups);
        asset = asset with
        {
            BodyGroups = bodies,
            Corners = bodies is null ? asset.Corners.Select(Limited).ToArray()
                : bodies.SelectMany(body => body.Options).SelectMany(option => option.Corners).ToArray(),
            Lods = asset.Lods?.Select(level => level with { Bodies = Groups(level.Bodies) }).ToArray()
        };
        Console.Error.WriteLine($"Warning: {cut} triangle corners follow more than {limit} bones. A {target} vertex holds "
            + $"{limit}, so the weakest weights are left out, up to {lost * 100:0.#}% of a corner.");
        return asset;
    }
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
    private sealed record IkInput(string Name, string[] Bones, bool Explicit, Vector3 Knee,
        float? Cosine, int LinkType, Vector3[]? LinkKnees,
        float Height = 18, float Radius = 0, float Floor = 0);

    private static (string Name, StudioAsset Asset) ReadQc(string path, int jobs, bool skeletonOnly = false,
        string[]? extraSources = null, HashSet<string>? appendStack = null, bool allowEmptyGeometry = false)
    {
        path = LocalPath(path);
        appendStack ??= new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (!appendStack.Add(path))
            throw new FormatException($"{path} appends itself.");
        // Every reference may also be stated from the folder of the main QC.
        string[] folders = SourceFolders.ToArray();
        float scale = SourceScale;
        SourceFolders.Insert(0, Path.GetDirectoryName(path)!);
        SourceScale = 1;
        try
        {
            var result = ReadQcCore(path, jobs, skeletonOnly, extraSources ?? [], appendStack, allowEmptyGeometry);
            return appendStack.Count > 1 ? result : (result.Name, DropUnknownLayers(result.Asset));
        }
        finally
        {
            appendStack.Remove(path);
            SourceFolders.Clear();
            SourceFolders.AddRange(folders);
            SourceScale = scale;
        }
    }

    // $scale of the QC being read. It applies to every source file and attachment the QC names.
    private static float SourceScale = 1;

    // Commands this compiler reads. Any other command is reported and left out.
    private static readonly HashSet<string> QcCommands = new(StringComparer.OrdinalIgnoreCase)
    {
        "$jigglebone", "$lod", "$modelname", "$staticprop", "$model", "$body", "$native-rig", "$rig", "$append",
        "$appendanimation", "$bodygroup", "$texturegroup", "$skinname", "$cdmaterials", "$renamematerial", "$material",
        "$animation", "$weightlist", "$defaultweightlist", "$sequence", "$apexbvh", "$collisionjoints",
        "$collisionmodel", "$collisiontext", "$transitionnodes", "$transitionrow", "$apextransitionrow",
        "$apextransitionappend", "$skiptransition", "$ikchain", "$ikchainlinks", "$poseparameter", "$attachment",
        "$definebone", "$scale", "$unlockdefinebones", "$include", "$eyeposition", "$illumposition", "$bbox", "$cbox",
        "$surfaceprop", "$contents", "$jointsurfaceprop", "$jointcontents", "$bonemerge", "$includemodel",
        "$casttextureshadows", "$sectionframes", "$opaque", "$mostlyopaque", "$noforcedfade",
        "$forcephonemecrossfade", "$ambientboost", "$donotcastshadows", "$hboxset", "$hbox", "$skipboneinbbox",
        "$bonefollowers", "$keyvalues", "$maxverts"
    };

    private static StudioAsset DropUnknownLayers(StudioAsset asset)
    {
        var known = asset.Clips.Select(clip => clip.Name).ToHashSet(StringComparer.OrdinalIgnoreCase);
        return asset with { Clips = asset.Clips.Select(clip => clip.Layers is not { Length: > 0 } layers ? clip
            : clip with { Layers = layers.Where(layer =>
            {
                if (known.Contains(layer.Sequence) || layer.Sequence.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                    return true;
                Note($"$sequence {clip.Name}: layer {layer.Sequence} is not a sequence of this model and is left out.");
                return false;
            }).ToArray() }).ToArray() };
    }

    private static NativeAttachment ParseAttachment(string[] fields)
    {
        var pose = ReadPose([fields[3], fields[4], fields[5], "0", "0", "0"], 0, true);
        int flags = 0;
        for (int i = 6; i < fields.Length; i++)
            switch (fields[i].ToLowerInvariant())
            {
                case "rotate" when i + 3 < fields.Length:
                    pose = ReadPose([fields[3], fields[4], fields[5], .. fields[(i + 1)..(i + 4)]], 0, true);
                    i += 3;
                    break;
                case "world_align": flags |= 0x10000; break;
                case "rigid": break;
                case var option:
                    throw new FormatException($"attachment {fields[1]}: unsupported option {option}.");
            }
        var m = Matrix4x4.CreateFromQuaternion(pose.Rotation);
        var at = pose.Position * SourceScale;
        return new NativeAttachment(fields[1], fields[2],
            [m.M11, m.M21, m.M31, at.X, m.M12, m.M22, m.M32, at.Y, m.M13, m.M23, m.M33, at.Z]) { Flags = flags };
    }

    private static (string Name, StudioAsset Asset) ReadQcCore(string path, int jobs, bool skeletonOnly,
        string[] extraSources, HashSet<string> appendStack, bool allowEmptyGeometry)
    {
        string? name = null;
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
        string[] collisionOptions = [];
        bool ragdollCollision = false;
        CollisionTextBlock[]? collisionText = null;
        BvhInput? bvh = null;
        bool staticProp = false, unlockedBones = false;
        var declarations = new List<string[]>();
        var attachments = new List<NativeAttachment>();
        var attachmentLines = new List<string[]>();
        var metadata = new QcModelMetadata();
        var levels = new List<LodSource>();
        var sequenceLines = new List<QcLine>();
        var animationLines = new List<QcLine>();
        var ikInputs = new List<IkInput>();
        var transitionNodes = new List<string>();
        var apexRows = new Dictionary<string, StudioTransitionEdge[]>(StringComparer.OrdinalIgnoreCase);
        var transitionRows = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        var skips = new List<string[]>();
        var poseParameters = new Dictionary<string, StudioPoseParameter>(StringComparer.OrdinalIgnoreCase);
        var animations = new Dictionary<string, SequenceInput>(StringComparer.OrdinalIgnoreCase);
        var weightLists = new Dictionary<string, Dictionary<string, float>>(StringComparer.OrdinalIgnoreCase);
        Dictionary<string, float>? defaultWeights = null;
        var scope = new QcScope();
        IEnumerable<QcLine> Primary()
        {
            if (!IsModelSource(path))
                return ReadQcLines(path, scope);
            string stem = Regex.Replace(Path.GetFileNameWithoutExtension(path), @"[^A-Za-z0-9_-]", "_");
            var modelName = new QcLine(["$modelname", stem + ".mdl"], path);
            return ReadSmdSource(path, false, 1).HasMesh
                ? [modelName, new(["$body", "mesh", Path.GetFileName(path)], path)]
                : [modelName, new(["$sequence", stem, Path.GetFileName(path)], path)];
        }

        // A command that holds 1 value may be stated again, and the last one counts.
        void Once<T>(string command, T? current, T value) where T : class
        {
            if (current is not null && !(current is string[] row && value is string[] other ? row.SequenceEqual(other)
                : current.Equals(value)))
                Note($"{command} is stated more than once. The last one is used.");
        }

        void Read(QcLine statement)
        {
            string[] fields = statement.Fields;
            string command = fields[0].ToLowerInvariant();
            switch (command)
            {
                case "$jigglebone" when fields.Length >= 5:
                    jiggles.Add(fields); break;
                case "$lod" when fields.Length >= 2:
                    // The model header has 8 levels, the first of which is the model itself.
                    if (levels.Count == 7)
                        throw new FormatException("A model holds 7 $lod levels at most.");
                    levels.Add(ParseLod(statement.Path, fields));
                    break;
                case "$modelname" when fields.Length >= 2:
                    string stated = fields[1].Replace('\\', '/');
                    Once(command, name, stated);
                    name = stated;
                    break;
                case "$staticprop":
                    staticProp = true;
                    break;
                case "$scale" when fields.Length == 2:
                    SourceScale = Number(fields[1]);
                    if (SourceScale <= 0) throw new FormatException("The scale must be above 0.");
                    break;
                case "$unlockdefinebones":
                    unlockedBones = true;
                    break;
                case "$model" or "$body" when fields.Length >= 3:
                    ValidateBoneName(fields[1]);
                    bodies.Add(new BodyInput(fields[1], [StudioOption(statement.Path, fields[2])]));
                    if (fields.Length > 3)
                        Note($"{command} options after the mesh (faces, eyes, scale) are not used.");
                    break;
                case "$native-rig" when fields.Length == 2:
                    nativeRigFile = LocalPath(Path.GetFullPath(fields[1], Path.GetDirectoryName(statement.Path)!));
                    break;
                case "$rig" when fields.Length == 2:
                    string rig = ResolveSmd(statement.Path, fields[1]);
                    Once(command, rigSource, rig);
                    rigSource = rig;
                    break;
                case "$append" or "$include" when fields.Length == 2:
                    appends.Add(new AppendInput(ResolveAppend(statement.Path, fields[1])));
                    break;
                case "$appendanimation" when fields.Length is 3 or 4:
                    ValidateBoneName(fields[1]);
                    float appendRate = fields.Length == 4 ? Number(fields[3]) : 30;
                    if (appendRate <= 0)
                        throw new FormatException("Appended animation FPS must be above 0.");
                    appends.Add(new AppendInput(ResolveSmd(statement.Path, fields[2]), fields[1], appendRate));
                    break;
                case "$bodygroup" when fields.Length >= 3:
                    bodies.Add(ParseBody(fields, statement.Path));
                    break;
                case "$texturegroup" when fields.Length >= 4:
                    if (skinGroup is not null)
                        Note($"{command} is stated more than once. The last one is used.");
                    skinGroup = ParseTextureGroup(fields);
                    break;
                case "$skinname" when fields.Length == 3:
                    ValidateBoneName(fields[2]);
                    skinNames[BoneId(fields[1])] = fields[2];
                    break;
                case "$cdmaterials":
                    materialPaths.AddRange(fields.Skip(1).Select(NormalizeMaterialPath));
                    break;
                case "$renamematerial" when fields.Length == 3:
                    materialRenames[NormalizeMaterial(fields[1])] = NormalizeMaterial(fields[2]);
                    break;
                case "$material" when fields.Length == 4:
                    var material = ParseMaterialOverride(fields);
                    materialOverrides.RemoveAll(item =>
                        item.Name.Equals(material.Name, StringComparison.OrdinalIgnoreCase));
                    materialOverrides.Add(material);
                    break;
                case "$animation" when fields.Length >= 3:
                    if (animations.ContainsKey(fields[1]))
                        Note($"$animation {fields[1]} is stated more than once. The last one is used.");
                    animations[fields[1]] = ParseSequence(statement, animations);
                    animationLines.Add(statement);
                    break;
                case "$weightlist" when fields.Length >= 2:
                    ValidateBoneName(fields[1]);
                    if (weightLists.ContainsKey(fields[1]))
                        Note($"$weightlist {fields[1]} is stated more than once. The last one is used.");
                    weightLists[fields[1]] = ParseWeightEntries(fields, 2);
                    break;
                case "$defaultweightlist":
                    defaultWeights = ParseWeightEntries(fields, 1);
                    break;
                case "$sequence" when fields.Length >= 3:
                    sequenceLines.Add(statement);
                    break;
                case "$apexbvh" when fields.Length >= 2:
                    string bvhPath = IsBvhDocument(fields[1])
                        ? ResolveAppend(statement.Path, fields[1]) : ResolveSmd(statement.Path, fields[1]);
                    bvh = new BvhInput(bvhPath, fields[2..], statement.Path);
                    break;
                case "$collisionjoints" or "$collisionmodel" when fields.Length >= 2:
                    string solid = ResolveSmd(statement.Path, fields[1]);
                    Once("The collision of the model", collisionMesh, solid);
                    collisionMesh = solid;
                    collisionOptions = fields[2..];
                    ragdollCollision = command == "$collisionjoints";
                    break;
                case "$collisiontext":
                    collisionText = ReadCollisionText(fields[1..], statement.Path);
                    break;
                case "$transitionnodes" when fields.Length >= 2:
                    transitionNodes.AddRange(fields[1..]);
                    break;
                case "$transitionrow" when fields.Length >= 3:
                    if (!transitionRows.TryAdd(fields[1], fields[2..].Select(text =>
                            byte.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out byte id)
                                ? id : throw new FormatException("Invalid transition cell.")).ToArray()))
                        throw new FormatException("Invalid or repeated transition row.");
                    break;
                case "$apextransitionrow" or "$apextransitionappend"
                    when fields.Length >= 2 && fields.Length % 2 == 0:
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
                    if (command == "$apextransitionappend")
                    {
                        if (!apexRows.TryGetValue(fields[1], out var oldRow))
                            throw new FormatException("Invalid Apex transition row continuation.");
                        apexRows[fields[1]] = oldRow.Concat(row).ToArray();
                    }
                    else if (!apexRows.TryAdd(fields[1], row))
                    {
                        throw new FormatException("Repeated Apex transition row.");
                    }
                    break;
                case "$skiptransition" when fields.Length >= 3:
                    skips.Add(fields[1..]);
                    break;
                case "$ikchain" or "$ikchainlinks" when fields.Length >= 3:
                    var chain = ParseIk(fields);
                    int known = ikInputs.FindIndex(one =>
                        one.Name.Equals(chain.Name, StringComparison.OrdinalIgnoreCase));
                    if (known < 0)
                        ikInputs.Add(chain);
                    else
                    {
                        Note($"$ikchain {chain.Name} is stated more than once. The last one is used.");
                        ikInputs[known] = chain;
                    }
                    break;
                case "$poseparameter" when fields.Length >= 4:
                    var parameter = ParsePoseParameter(fields);
                    if (poseParameters.TryGetValue(parameter.Name, out var earlier) && earlier != parameter)
                        Note($"$poseparameter {parameter.Name} is stated more than once. The last one is used.");
                    poseParameters[parameter.Name] = parameter;
                    break;
                case "$attachment" when fields.Length >= 6:
                    attachmentLines.Add(fields);
                    break;
                case "$definebone" when fields.Length is 9 or 12 or 15:
                    declarations.Add(fields);
                    break;
                default:
                    if (ReadModelDirective(metadata, fields))
                        break;
                    if (QcCommands.Contains(command))
                        throw new FormatException("its values are missing or do not fit the command.");
                    Note($"{fields[0]} has no counterpart in the output and is not used.");
                    break;
            }
        }
        foreach (var statement in Primary().Concat(extraSources.Where(IsQci)
            .SelectMany(file => ReadQcLines(file, scope))))
        {
            try { Read(statement); }
            catch (FormatException error)
            {
                throw new FormatException($"{statement.Path}({statement.Rows[0]}): {statement.Fields[0]}: "
                    + error.Message, error);
            }
        }
        var sequences = new List<SequenceInput>();
        foreach (var line in sequenceLines)
        {
            try { sequences.Add(ParseSequence(line, animations)); }
            catch (FormatException error)
            {
                throw new FormatException($"{line.Path}({line.Rows[0]}): {error.Message}", error);
            }
        }
        // The game reaches an animation through a sequence only. An animation another one is made from is in use too.
        var used = sequenceLines.Concat(animationLines).SelectMany(line => line.Fields.Skip(2))
            .ToHashSet(StringComparer.OrdinalIgnoreCase);
        var loose = animations.Keys.Where(name => !used.Contains(name)).ToArray();
        if (loose.Length != 0)
            Note($"No $sequence uses {string.Join(", ", loose)}. The model does not get {(loose.Length == 1 ? "this animation" : "these animations")}.");
        attachments.AddRange(attachmentLines.Select(ParseAttachment));
        if (attachments.Count > 1)
        {
            // The engine finds an attachment by its first match, so a later one of the same name only takes a slot.
            var distinct = new List<NativeAttachment>();
            foreach (var item in attachments)
                if (!distinct.Any(one => one.Name.Equals(item.Name, StringComparison.OrdinalIgnoreCase)
                    && EquivalentAttachment(one, item)))
                    distinct.Add(item);
            attachments = distinct;
        }

        var optionPaths = bodies.SelectMany(body => body.Options).Select(option => option.Path).OfType<string>()
            .ToArray();
        string? mesh = optionPaths.FirstOrDefault();
        if (allowEmptyGeometry && rigSource is null && mesh is null && sequences.Count != 0)
            rigSource = sequences[0].Paths[0];
        if (mesh is null && rigSource is null)
            throw new FormatException("The QC names no mesh, rig or animation. $body, $bodygroup or $sequence add one.");
        if (name is null)
        {
            name = Regex.Replace(Path.GetFileNameWithoutExtension(path), @"[^A-Za-z0-9_-]", "_");
            Note($"the QC has no $modelname. The model is named {name}.");
        }
        if (name.EndsWith(".rmdl", StringComparison.OrdinalIgnoreCase)) name = name[..^5] + ".mdl";
        else if (!name.EndsWith(".mdl", StringComparison.OrdinalIgnoreCase)) name += ".mdl";
        ValidateModelName(name);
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
                throw new FormatException("Bodygroups exceed the memory available for geometry.");
        }
        var sourceSkeletons = parsedBodies.Values.Select(file => file.Bones);
        if (rigSource is not null)
            sourceSkeletons = new[] { ReadSmdSource(rigSource, false, 1).Bones }.Concat(sourceSkeletons);
        StudioBone[] modelBones = ApplyDeclarations(declarations, MergeSkeletons(sourceSkeletons), unlockedBones);
        StudioBone[] mergedBones = staticProp ? StaticSkeleton(modelBones, attachments, metadata) : modelBones;
        // The single bone of a static model is the model itself, so its geometry keeps its place in the world.
        Corner[] Place(Corner[] corners, StudioBone[] bones)
        {
            var placed = AdaptCorners(corners, bones, modelBones, materialRenames);
            return ReferenceEquals(modelBones, mergedBones) ? placed
                : placed.Select(corner => corner with { Weights = null }).ToArray();
        }
        var groups = bodies.Select(group => new StudioBodyGroup(group.Name, group.Options.Select(option =>
            option.Path is null ? new StudioBodyOption(option.Name, [])
                : new StudioBodyOption(option.Name,
                    Place(parsedBodies[option.Path].Corners, parsedBodies[option.Path].Bones))).ToArray())).ToArray();
        var allCorners = groups.SelectMany(group => group.Options).SelectMany(option => option.Corners).ToArray();
        if (skinGroup is not null && materialRenames.Count > 0)
            skinGroup = skinGroup with { Families = skinGroup.Families.Select(family =>
                family.Select(material => materialRenames.GetValueOrDefault(material) ?? material).ToArray())
                .ToArray() };
        skinGroup = NormalizeSkinGroup(skinGroup, allCorners, skinNames);
        ResolveMetadata(metadata, mergedBones);
        var resolvedWeights = weightLists.ToDictionary(item => item.Key,
            item => ResolveBoneWeights(item.Value, mergedBones), StringComparer.OrdinalIgnoreCase);
        float[]? defaultBoneWeights = defaultWeights is null ? null
            : ResolveBoneWeights(defaultWeights, mergedBones);

        if (skeletonOnly)
        {
            var skeleton = new StudioAsset(mergedBones, [], [], staticProp);
            foreach (var input in appends)
                skeleton = AppendToAsset(skeleton, input, jobs, appendStack, true);
            return (name, skeleton);
        }
        var sequenceNames = new HashSet<string>(sequences.Select(one => one.Name), StringComparer.OrdinalIgnoreCase);
        foreach (var group in sequences.GroupBy(one => one.Name, StringComparer.OrdinalIgnoreCase)
            .Where(one => one.Count() > 1).ToArray())
        {
            // The game finds the first one by name. The others play through their activities, so they stay in the model.
            int number = 2;
            foreach (var later in group.Skip(1))
            {
                string unique;
                do unique = FormattableString.Invariant($"{group.Key}_{number++}"); while (!sequenceNames.Add(unique));
                sequences[sequences.FindIndex(one => ReferenceEquals(one, later))] = later with { Name = unique };
                Note($"2 sequences have the name {group.Key}. The later one is now {unique}.");
            }
        }
        if (staticProp && sequences.Count != 0)
        {
            // A static model has no animation data. Its rest pose sequence says nothing new.
            if (sequences.Any(one => !one.NoAnimation && one.Paths.Length + one.Events.Length > 1
                || one.Additive || one.Motion is not null))
                Note("$staticprop leaves out the animated sequences of the QC.");
            sequences.Clear();
        }
        if (staticProp)
            ikInputs.Clear();
        var ikChains = ResolveIk(ikInputs, mergedBones);
        var ikIndices = ikChains.Select((chain, index) => (chain.Name, index))
            .ToDictionary(one => one.Name, one => one.index, StringComparer.OrdinalIgnoreCase);
        var clips = new List<StudioClip>();
        long samples = 0;
        int libraryPoseBudget = QcLibraryPoseBudget();
        static bool Empty(SequenceInput sequence, int cell) =>
            sequence.NoAnimation || sequence.Sources[cell] is { } source && Empty(source, 0);
        static float? AuthoredRate(SequenceInput? sequence, int cell) => sequence is null ? null
            : sequence.FpsAuthored ? sequence.Fps : AuthoredRate(sequence.Sources[cell], 0);
        var animationSources = new AnimationSourceCache(sequences.SelectMany(sequence =>
            sequence.Paths.Where((_, cell) => !Empty(sequence, cell))), jobs);
        var subtractions = new Dictionary<(string, SequenceInput?, int), StudioPose[]>();
        foreach (var sequence in sequences)
        {
            foreach (var axis in sequence.Axes.Concat(sequence.UnusedAxes))
            {
                // A blend wider than its parameter widens the parameter.
                float low = MathF.Min(axis.Start, axis.End), high = MathF.Max(axis.Start, axis.End);
                poseParameters[axis.Name] = poseParameters.TryGetValue(axis.Name, out var declared)
                    ? declared with { Start = MathF.Min(low, declared.Start), End = MathF.Max(high, declared.End),
                        Loop = declared.Loop != 0 ? declared.Loop : axis.Loop }
                    : new StudioPoseParameter(axis.Name, low, high, axis.Loop);
            }
            var variants = new List<StudioPose[][]>();
            float? rate = null;
            for (int cell = 0; cell < sequence.Paths.Length; cell++)
            {
                float clipRate;
                StudioPose[][] frames;
                if (Empty(sequence, cell))
                {
                    // noanimation has no pose samples, even when an exporter names an empty SMD.
                    clipRate = AuthoredRate(sequence, cell) ?? sequence.Fps;
                    frames = [mergedBones.Select(bone => sequence.Additive
                        ? new StudioPose(Vector3.Zero, Quaternion.Identity) : bone.Bind).ToArray()];
                }
                else
                {
                    var animation = animationSources.Take(sequence.Paths[cell]);
                    clipRate = AuthoredRate(sequence, cell) ?? animation.SourceFps ?? sequence.Fps;
                    try { frames = PrepareSequenceFrames(sequence, cell, animation, mergedBones, subtractions); }
                    catch (FormatException error)
                    {
                        throw new FormatException($"$sequence {sequence.Name}: {error.Message}", error);
                    }
                }
                if (rate.HasValue && rate.Value != clipRate)
                    Note($"$sequence {sequence.Name} blends animations of different rates. It plays at {rate} fps.");
                rate ??= clipRate;
                samples += (long)frames.Length * mergedBones.Length;
                if (samples > libraryPoseBudget)
                    throw new FormatException($"The animations need more memory than is free "
                        + $"({libraryPoseBudget} poses fit).");
                variants.Add(frames);
            }
            int length = variants.Max(frames => frames.Length);
            if (variants.Any(frames => frames.Length != length))
            {
                // A blend grid holds 1 length. Its animations play over the same cycle, so shorter ones are spread.
                Note($"$sequence {sequence.Name} blends animations of different lengths. All get {length} frames.");
                variants = variants.Select(frames => ResampleFrames(frames, length)).ToList();
            }
            StudioBlend? blend = variants.Count > 1 ? new StudioBlend(sequence.Width,
                variants.Count / sequence.Width, variants.Skip(1).ToArray(),
                sequence.Width > 1 ? sequence.Axes[0] : null,
                variants.Count / sequence.Width > 1 ? sequence.Axes[^1] : null) : null;
            Vector4[][] motions = [];
            if (sequence.Motion is { } motionFiles)
            {
                if (motionFiles.Length != 1 && motionFiles.Length != variants.Count)
                    throw new FormatException($"$sequence {sequence.Name} has {variants.Count} animations and "
                        + $"{motionFiles.Length} rootmotion files. Give 1 file, or 1 per animation.");
                motions = variants.Select((_, cell) => ResampleMotion(
                    ReadRootMotion(motionFiles[motionFiles.Length == 1 ? 0 : cell]), length)).ToArray();
                if (blend is not null)
                    blend = blend with { AdditionalMotion = motions[1..] };
            }
            var events = sequence.Events.Select(item => ResolveEvent(item, length)).ToArray();
            CheckAnimationWindows(sequence.Name, events, length);
            clips.Add(new StudioClip(sequence.Name, rate ?? sequence.Fps, sequence.Loop, variants[0],
                sequence.Additive, blend, sequence.Post,
                motions.FirstOrDefault(),
                sequence.Locks.Select(one => new StudioIkLock(ikIndices.TryGetValue(one.Name, out int chain)
                    ? chain : throw new FormatException($"Unknown IK lock chain: {one.Name}"),
                    one.Position, one.Rotation, one.Flags)).ToArray(), sequence.Transition,
                sequence.Activity, sequence.Modifiers,
                events,
                sequence.NoAnimation ? new float[mergedBones.Length]
                    : ResolveSequenceWeights(sequence, resolvedWeights, defaultBoneWeights),
                sequence.FadeIn, sequence.FadeOut, ResolveLayers(sequence, length),
                AddIkRules(MergeNativeOptions(sequence.NativeOptions, sequence.NativeFile), sequence, variants,
                    mergedBones, ikChains, ikInputs)));
        }

        var transitions = staticProp ? null : BuildTransitions(
            transitionNodes.Count == 0 ? null : transitionNodes.ToArray(), transitionRows, apexRows, skips, clips);
        var friction = collisionText?.FirstOrDefault(block =>
            block.Name.Equals("animatedfriction", StringComparison.OrdinalIgnoreCase));
        if (friction is not null && ragdollCollision && !collisionOptions.Contains("$animatedfriction",
            StringComparer.OrdinalIgnoreCase))
            collisionOptions = [.. collisionOptions, "$animatedfriction", .. AnimatedFrictionKeys.Select(key =>
                friction.Fields.LastOrDefault(pair => pair.Key.Equals(key, StringComparison.OrdinalIgnoreCase)).Value
                    ?? "0")];
        collisionText = collisionText?.Where(block => !IsGeneratedCollisionBlock(block.Name)).ToArray();
        if (collisionText is { Length: > 0 } && collisionMesh is null)
            throw new FormatException("$collisiontext needs $collisionmodel or $collisionjoints in the same QC. "
                + "Its blocks are stored with the physics data.");
        var asset = new StudioAsset(mergedBones, allCorners, clips.ToArray(), staticProp, ikChains,
            transitions,
            collisionMesh is null ? null : (ragdollCollision && !staticProp
                ? ReadRagdollSmd(collisionMesh, collisionOptions, mergedBones, staticProp, metadata)
                : ReadCollisionSmd(collisionMesh, mergedBones, collisionOptions, staticProp))
                with { TextBlocks = collisionText },
            groups, skinGroup, materialPaths.Count == 0 ? null : materialPaths.ToArray(),
            materialOverrides.Count == 0 ? null : materialOverrides.ToArray(),
            bvh is null ? null : ReadBvhInput(bvh, mergedBones));
        if (asset.Collision is { Hulls.Length: 0 })
            asset = asset with { Collision = null };
        asset = asset with
        {
            PoseParameters = poseParameters.Values.ToArray(),
            Metadata = metadata,
            Attachments = attachments.Count == 0 ? null : attachments.ToArray()
        };
        if (levels.Count > 0)
            asset = asset with
            {
                Lods = ResolveLods(levels, bodies, parsedBodies, modelBones, materialRenames, jobs, geometryBudget)
            };
        if (levels.Count > 0 && !ReferenceEquals(modelBones, mergedBones))
            asset = asset with { Lods = asset.Lods!.Select(level => level with { Bodies = level.Bodies.Select(body =>
                body with { Options = body.Options.Select(option => option with { Corners = option.Corners.Select(
                    corner => corner with { Weights = null }).ToArray() }).ToArray() }).ToArray() }).ToArray() };
        if (jiggles.Count > 0 && !staticProp)
            asset = ApplyNativeRig(asset,
                new NativeRigFeatures(jiggles.Select(f => ParseJiggle(f, asset.Bones)).ToArray()));
        if (nativeRigFile is not null)
            asset = ApplyNativeRig(asset, ReadAnimationOptions<NativeRigFeatures>(nativeRigFile));
        asset = ResolveIllumination(metadata, asset);
        foreach (var input in appends)
            asset = AppendToAsset(asset, input, jobs, appendStack, false);
        if (asset.Bones.Length > MaxBones)
            throw new FormatException($"The model has {asset.Bones.Length} bones. The format holds {MaxBones}.");
        ResolveBoneFollowers(metadata, asset.Bones, asset.Collision);
        if (!allowEmptyGeometry && asset.Corners.Length == 0)
            throw new FormatException("The output model needs at least one render mesh.");
        return (name, asset);
    }

    /// <summary>The 1 bone of a static model. Whatever is stated from another bone moves over to it.</summary>
    private static StudioBone[] StaticSkeleton(StudioBone[] bones, List<NativeAttachment> attachments,
        QcModelMetadata metadata)
    {
        if (bones is [var only] && only.Bind.Position == Vector3.Zero && MathF.Abs(only.Bind.Rotation.W) >= 0.999999f)
            return bones;
        var root = new StudioBone(bones[0].Name, -1, new StudioPose(Vector3.Zero, Quaternion.Identity));
        var world = RestMatrices(bones);
        var index = bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(one => one.Name, one => one.i, StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < attachments.Count; i++)
        {
            var item = attachments[i];
            if (!index.TryGetValue(item.Bone, out int bone))
                continue;
            var a = item.Matrix;
            var local = new Matrix4x4(a[0], a[4], a[8], 0, a[1], a[5], a[9], 0, a[2], a[6], a[10], 0,
                a[3], a[7], a[11], 1) * world[bone];
            attachments[i] = item with { Bone = root.Name, Matrix = [local.M11, local.M21, local.M31, local.M41,
                local.M12, local.M22, local.M32, local.M42, local.M13, local.M23, local.M33, local.M43] };
        }
        foreach (var set in metadata.Sets)
            for (int i = 0; i < set.Boxes.Count; i++)
            {
                var box = set.Boxes[i];
                if (!index.TryGetValue(box.Bone, out int bone))
                    continue;
                var points = Enumerable.Range(0, 8).Select(corner => Vector3.Transform(new Vector3(
                    (corner & 1) == 0 ? box.Bounds.Min.X : box.Bounds.Max.X,
                    (corner & 2) == 0 ? box.Bounds.Min.Y : box.Bounds.Max.Y,
                    (corner & 4) == 0 ? box.Bounds.Min.Z : box.Bounds.Max.Z), world[bone])).ToArray();
                set.Boxes[i] = box with { Bone = root.Name,
                    Bounds = new QcBounds(points.Aggregate(Vector3.Min), points.Aggregate(Vector3.Max)) };
            }
        if (metadata.HitBones.Count != 0)
        {
            metadata.HitBones.Clear();
            metadata.HitBones.Add(root.Name);
        }
        if (metadata.Surfaces.TryGetValue(root.Name, out string? surface) && metadata.Surface == "default")
            metadata.Surface = surface;
        metadata.Surfaces.Clear();
        metadata.Masks.Clear();
        metadata.Merge.Clear();
        return [root];
    }

    private static StudioCollision ReadCollisionSmd(string path, StudioBone[] bones, float mass, bool staticProp) =>
        ReadCollisionSmd(path, bones, ["$mass", mass.ToString("R", CultureInfo.InvariantCulture)], staticProp);

    /// <summary>1 solid that belongs to the whole model. Its shape stands in model space, so the skeleton of the
    /// collision source does not matter.</summary>
    private static StudioCollision ReadCollisionSmd(string path, StudioBone[] bones, string[] options, bool staticProp)
    {
        float mass = 1;
        bool concave = false;
        var solid = new StudioRagdollSolid(0, Surface: "");
        for (int next = 0; next < options.Length;)
        {
            string option = options[next++].ToLowerInvariant();
            int first = next;
            while (next < options.Length && !options[next].StartsWith('$')) next++;
            string[] values = options[first..next];
            switch (option)
            {
                case "$mass" when values.Length == 1: mass = Number(values[0]); break;
                case "$concave" or "$concaveperjoint" when values.Length == 0: concave = true; break;
                case "$maxconvexpieces" or "$remove2d" or "$assumeworldspace": break;
                case "$inertia" when values.Length == 1: solid = solid with { Inertia = Number(values[0]) }; break;
                case "$damping" when values.Length == 1: solid = solid with { Damping = Number(values[0]) }; break;
                case "$rotdamping" when values.Length == 1: solid = solid with { RotDamping = Number(values[0]) }; break;
                case "$surfaceprop" when values.Length == 1: solid = solid with { Surface = values[0] }; break;
                case "$mass" or "$inertia" or "$damping" or "$rotdamping" or "$surfaceprop":
                    throw new FormatException($"{option} needs 1 value.");
                default:
                    Note($"collision option {option} has no counterpart in a solid without joints and is not used.");
                    break;
            }
        }
        ValidateCollisionMass(mass);
        var corners = ReadMeshSmd(path, 1).Corners;
        var hulls = corners.Chunk(3).GroupBy(triangle => triangle[0].Material, StringComparer.OrdinalIgnoreCase)
            .SelectMany(group => CollisionPieces(group.SelectMany(triangle => triangle)
                .Select(corner => corner.Position).ToArray(), concave))
            .Select(piece => ConvexCollisionHull(piece, 0)).OfType<StudioCollisionHull>().ToArray();
        if (hulls.Length == 0)
            Note($"{Path.GetFileName(path)} has no shape with a volume. The model gets no collision.");
        return new StudioCollision(hulls, mass) { Solid = solid };
    }

    private static Dictionary<string, float> ParseWeightEntries(string[] fields, int first)
    {
        var entries = new Dictionary<string, float>(StringComparer.OrdinalIgnoreCase);
        for (int i = first; i < fields.Length;)
        {
            if (fields[i].Equals("posweight", StringComparison.OrdinalIgnoreCase) && i + 1 < fields.Length)
            {
                Note("weight list option posweight has no counterpart in the output and is not used.");
                i += 2;
                continue;
            }
            if (i + 1 == fields.Length)
                throw new FormatException($"Weight list bone {fields[i]} has no weight.");
            ValidateBoneName(fields[i]);
            entries[fields[i]] = Number(fields[i + 1]);
            i += 2;
        }
        return entries;
    }

    private static float[] ResolveBoneWeights(Dictionary<string, float> entries, StudioBone[] bones)
    {
        var names = new HashSet<string>(bones.Select(bone => bone.Name), StringComparer.OrdinalIgnoreCase);
        foreach (string name in entries.Keys)
            if (!names.Contains(name))
                Note($"a weight list names bone {name}, which the model does not have.");
        var weights = new float[bones.Length];
        for (int i = 0; i < weights.Length; i++)
            weights[i] = entries.TryGetValue(bones[i].Name, out float value)
                ? value : bones[i].Parent >= 0 ? weights[bones[i].Parent] : 0;
        return weights;
    }

    private static float[]? ResolveSequenceWeights(SequenceInput sequence,
        Dictionary<string, float[]> lists, float[]? defaultWeights) =>
        sequence.WeightList is null ? defaultWeights
            : lists.TryGetValue(sequence.WeightList, out float[]? result) ? result
                : throw new FormatException($"{sequence.Name}: unknown weight list {sequence.WeightList}.");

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

    private static Vector4[] ReadRootMotion(string path)
    {
        var result = new List<Vector4>();
        foreach (string line in ReadText(path))
        {
            var fields = Tokenize(line);
            if (fields.Length == 0)
                continue;
            if (fields.Length != 5 || BoneId(fields[0]) != result.Count)
                throw new FormatException("Root motion needs one numbered XYZ/yaw row per animation frame.");
            Vector3 point = RotateFromSmd(new Vector3(Number(fields[1]), Number(fields[2]), Number(fields[3])));
            float yaw = Number(fields[4]);
            if (point.LengthSquared() > 3e12f || MathF.Abs(yaw) > 100_000)
                throw new FormatException("Root motion sample is outside the supported range.");
            result.Add(new Vector4(point, yaw));
        }
        if (result.Count == 0)
            throw new FormatException($"{path} holds no movement.");
        return result.ToArray();
    }

    // Spreads movement over another number of frames, the same way as the poses of a blended animation.
    private static Vector4[] ResampleMotion(Vector4[] motion, int count) => motion.Length == count ? motion
        : Enumerable.Range(0, count).Select(frame =>
        {
            float at = count == 1 ? 0 : frame * (motion.Length - 1) / (float)(count - 1);
            int low = Math.Min((int)at, motion.Length - 1);
            return Vector4.Lerp(motion[low], motion[Math.Min(low + 1, motion.Length - 1)], at - low);
        }).ToArray();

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
        float height = 18, radius = 0, floor = 0;
        void Need(string option, int count)
        {
            if (next + count > fields.Length)
                throw new FormatException($"IK chain {fields[1]}: {option} needs {count} values.");
        }
        while (next < fields.Length)
        {
            string option = fields[next++].ToLowerInvariant();
            switch (option)
            {
                case "knee":
                    Need(option, 3);
                    knee = ReadSmdVector(fields, next);
                    next += 3;
                    break;
                case "cosine":
                    Need(option, 1);
                    cosine = Number(fields[next++]);
                    break;
                case "height":
                    Need(option, 1);
                    height = Number(fields[next++]);
                    break;
                case "pad" or "radius":
                    Need(option, 1);
                    radius = Number(fields[next++]) / (option == "pad" ? 2 : 1);
                    break;
                case "floor":
                    Need(option, 1);
                    floor = Number(fields[next++]);
                    break;
                case "center":
                    Need(option, 3);
                    next += 3;
                    Note("IK chain option center has no counterpart in the output and is not used.");
                    break;
                case "type" when explicitLinks:
                    Need(option, 1);
                    type = ReadIntField(fields[next++], "IK link type");
                    break;
                case "knees" when explicitLinks:
                    Need(option, 3 * bones.Length);
                    knees = new Vector3[bones.Length];
                    for (int i = 0; i < knees.Length; i++, next += 3)
                        knees[i] = ReadSmdVector(fields, next);
                    knee = knees[0];
                    break;
                default:
                    throw new FormatException($"IK chain {fields[1]}: unknown option {fields[next - 1]}.");
            }
        }
        if (cosine is < -1 or > 1 || !float.IsFinite(knee.LengthSquared()))
            throw new FormatException("Invalid IK direction or cosine.");
        return new IkInput(fields[1], bones, explicitLinks, knee, cosine, type ?? 0, knees,
            height, radius, floor);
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

    /// <summary>Applies $definebone. A declared bind replaces the one of the mesh, and a declared bone the meshes do
    /// not have is added.</summary>
    private static StudioBone[] ApplyDeclarations(List<string[]> declarations, StudioBone[] source, bool unlocked)
    {
        int moved = 0;
        var bones = source.ToList();
        var index = bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(one => one.Name, one => one.i, StringComparer.OrdinalIgnoreCase);
        foreach (string[] fields in declarations)
        {
            string name = fields[1];
            ValidateBoneName(name);
            // Source QC stores pitch/yaw/roll. Native exports may use XYZ.
            var pose = ReadPose([fields[3], fields[4], fields[5], fields[8], fields[6], fields[7]], 0, true);
            var other = ReadPose(fields, 3, true);
            if (fields.Skip(9).Any(field => MathF.Abs(Number(field)) > 0.001f))
                Note("$definebone realignment values have no counterpart in the output and are not used.");
            int parent = -1;
            if (fields[2].Length != 0 && !index.TryGetValue(fields[2], out parent))
                throw new FormatException($"$definebone {name} names the unknown parent {fields[2]}.");
            if (!index.TryGetValue(name, out int bone))
            {
                index.Add(name, bones.Count);
                bones.Add(new StudioBone(name, parent, pose));
                continue;
            }
            var current = bones[bone];
            if (current.Parent != parent)
            {
                Note($"$definebone {name} has another parent than the mesh. The parent of the mesh is used.");
                continue;
            }
            float Turn(StudioPose one) => MathF.Abs(Quaternion.Dot(one.Rotation, current.Bind.Rotation));
            if (Turn(other) > Turn(pose))
                pose = other;
            if (unlocked || Vector3.Distance(pose.Position, current.Bind.Position) <= 0.001f && Turn(pose) >= 0.99999f)
                continue;
            moved++;
            bones[bone] = current with { Bind = pose with { Scale = current.Bind.Scale } };
        }
        if (moved != 0)
            Note($"$definebone gives {moved} bones another rest pose than the mesh. The mesh moves to the declared one.");
        return bones.ToArray();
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
