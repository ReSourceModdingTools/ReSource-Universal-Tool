using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

static partial class StudioCompiler
{

    private static void AppendModelTriangle(List<Corner> corners, Corner a, Corner b, Corner c)
    {
        if (corners.Count >= MaxDecodedCorners)
            throw new FormatException("Model exceeds available memory for decoded triangles.");
        corners.Add(a);
        corners.Add(c);
        corners.Add(b);
    }

    private static (ModelInput Model, int Version, StudioBone[] Bones, bool StaticProp) ReadModel(string path)
    {
        var model = ModelInput.Open(LocalPath(path));
        int version = Path.GetExtension(path).ToLowerInvariant() switch
        {
            ".mdl" => 53,
            ".rmdl" => 54,
            _ => throw new FormatException("Expected a TF|2 .mdl or Apex Season 3 .rmdl.")
        };
        ValidateModelLayout(model, version);
        int size = model.I32(0x50);
        int minimum = version == 53 ? 0x1cc : 0x224;
        if (size < minimum || size != model.Length)
            throw new FormatException($"{Path.GetFileName(path)} is cut off or has extra bytes: its header says "
                + $"{size} bytes and the file has {model.Length}.");
        var bones = ReadBinaryBones(model, model.I32(0xa4), model.I32(0xa0), version == 53 ? 244 : 184, minimum);
        return (model, version, bones, (model.I32(0x9c) & 0x10) != 0);
    }

    // Every version has its own tables, so the version found decides which tool can read the file.
    private static void ValidateModelLayout(ModelInput model, int version)
    {
        string file = Path.GetFileName(model.Path);
        if (model.Length < 8 || model.U32(0) != 0x54534449)
            throw new FormatException($"{file} does not start as a Source model (IDST). "
                + "It is damaged or is not a loose model file.");
        int found = model.I32(4);
        if (found != version)
            throw new FormatException(found switch
            {
                53 => $"{file} is a TF|2 model (v53). Give it the .mdl extension.",
                54 => $"{file} is an Apex model (v54). Give it the .rmdl extension.",
                52 => $"{file} is a Titanfall 1 model (v52). RePort converts it, and Decompile in RUT does it by itself.",
                48 or 49 => $"{file} is a Source model (v{found}) from before Titanfall. RePort converts it, and "
                    + "Decompile in RUT does it by itself.",
                _ => $"{file} is a model of version {found}. ReMDL reads TF|2 (v53) and Apex Season 3 (v54)."
            });
        if (version == 54 && LaterApexLayout(model) is { } later)
            throw new FormatException($"{file} is an Apex model of studio layout {later}, which is newer than Season 3. "
                + "The file is not damaged. ReMDL reads the Season 3 layout only.");
    }

    // All Apex layouts say v54. The later ones have a shorter header with the source file name right behind it, and
    // the offset of that name is in the header. In the Season 3 layout these places hold values below its own
    // header size of 548 that cannot be the same: a table offset (404, 416) or a count of bones (408).
    private static string? LaterApexLayout(ModelInput model)
    {
        foreach (var (field, header, name) in new[]
        {
            (404, 520, "12.1"), (408, 524, "12.2 or 12.3"), (408, 532, "12.4"), (408, 536, "12.5 to 13.1"),
            (416, 544, "14 or 15")
        })
            if (model.Length >= header && model.I32(field) == header)
                return name;
        return null;
    }

    private static StudioBone[] ReadBinaryBones(ModelInput model, int start, int count, int stride, int minimum)
    {
        if (count is < 1 or > MaxBones || start < minimum)
            throw new FormatException("Invalid bone table size or offset.");
        model.Check(start, checked(count * stride));
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var bones = new StudioBone[count];
        for (int i = 0; i < count; i++)
        {
            int bone = start + i * stride;
            int parent = model.I32(bone + 4);
            if (parent < -1 || parent >= count || parent == i)
                throw new FormatException("Invalid parent in bone table.");
            string name = model.CString(checked(bone + model.I32(bone)));
            ValidateBoneName(name);
            if (!names.Add(name))
                throw new FormatException($"Duplicate bone name: {name}");
            Vector3 position = model.Vec3(bone + 0x20);
            Vector3 vector = model.Vec3(bone + 0x2c);
            var rotation = new Quaternion(vector, model.F32(bone + 0x38));
            Vector3 scale = model.Vec3(bone + 0x48);
            if (!float.IsFinite(position.LengthSquared()) || !float.IsFinite(rotation.LengthSquared())
                || rotation.LengthSquared() < 1e-8f
                || !float.IsFinite(scale.LengthSquared()) || scale.X == 0 || scale.Y == 0 || scale.Z == 0)
                throw new FormatException($"Unsupported bind transform for bone {name}.");
            var bind = new StudioPose(position, Quaternion.Normalize(rotation), scale == Vector3.One ? null : scale);
            bones[i] = new StudioBone(name, parent, bind,
                ReadBoneProcedure(model, bone, stride == 184 ? 54 : 53, count, model.I32(0xf4)));
        }
        for (int i = 0; i < count; i++)
        {
            int steps = 0;
            for (int parent = i; parent >= 0; parent = bones[parent].Parent)
                if (++steps > count)
                    throw new FormatException("Bone hierarchy contains a parent cycle.");
        }
        return bones;
    }

    private static void Decompile(string input, string output, string? vgPath, string? modelName, bool defineBone,
        int jobs, bool meshOnly, string? phyPath, bool noCollision, bool noBvh)
    {
        var (model, version, bones, staticProp) = ReadModel(input);
        if (version == 53 && vgPath is not null)
            throw new FormatException("--vg is valid only for Apex Season 3 RMDL.");
        var vg = version == 53 || model.I32(0xec) == 0 ? null
            : ModelInput.Open(LocalPath(vgPath ?? Path.ChangeExtension(input, ".vg")));
        StudioBodyGroup[] Level(int lod) => version == 53 ? DecodeTfBodyGroups(model, bones, lod)
            : vg is null ? [] : DecodeApexBodyGroups(model, vg, bones, lod);
        StudioBodyGroup[] groups = Level(0);
        float[] distances = version == 53 ? TfLodDistances(model) : vg is null ? [] : ApexLodDistances(vg);
        bool hasMesh = groups.SelectMany(group => group.Options).Any(option => option.Corners.Length != 0);
        string stem = Path.GetFileNameWithoutExtension(input);
        ValidateModelName(stem + ".mdl");
        var transitions = ReadTransitionTable(model, version);
        var clips = staticProp || meshOnly ? []
            : version == 53 ? DecodeTfClips(model, bones, transitions)
            : DecodeApexClips(model, bones);
        if (!staticProp && !meshOnly && version == 54 && clips.Length == 0)
            Console.Error.WriteLine(
                "The model holds no animations. An Apex model keeps them in separate files.");
        if (!hasMesh && clips.Length == 0)
            throw new FormatException("The model has no mesh and no animation, so there is nothing to export.");

        var files = new Dictionary<string, byte[]>();
        var qc = new StringBuilder(CreateQc(modelName ?? stem + ".mdl", stem + ".smd", bones, staticProp, defineBone,
            includeBody: false));
        if (hasMesh)
            AppendEditableBodies(qc, files, stem, bones, groups,
                distances.Skip(1).Select((distance, i) => new StudioLod(distance, Level(i + 1))), jobs);
        AppendPoseParameterQc(qc, ReadPoseParameters(model, version));
        var attachments = ReadNativeAttachments(model, version, bones);
        AppendNativeRigQc(qc, files, stem, bones, attachments);
        var metadata = ReadModelMetadata(model, version, bones, attachments);
        AppendModelMetadataQc(qc, metadata);
        AppendMaterialQc(qc, version == 53 ? DecodeTfSkinGroup(model) : DecodeApexSkinGroup(model),
            version == 53 ? DecodeTfMaterialPaths(model) : DecodeApexMaterialPaths(model),
            version == 54 ? DecodeApexMaterialInfo(model) : null);
        if (transitions is { Nodes.Length: > 0 })
        {
            foreach (string[] batch in transitions.Nodes.Chunk(24))
            {
                qc.Append("$transitionnodes");
                foreach (string node in batch)
                {
                    ValidateBoneName(node);
                    qc.Append($" \"{node}\"");
                }
                qc.Append('\n');
            }
            for (int row = 0; row < transitions.Nodes.Length; row++)
            {
                if (transitions.Matrix.Length != 0)
                {
                    qc.Append($"$transitionrow \"{transitions.Nodes[row]}\"");
                    for (int column = 0; column < transitions.Nodes.Length; column++)
                        qc.Append(CultureInfo.InvariantCulture,
                            $" {transitions.Matrix[row * transitions.Nodes.Length + column]}");
                    qc.Append('\n');
                }
                if (transitions.ApexRows is { } sparse)
                {
                    string prefix = "$apextransitionrow";
                    if (sparse[row].Length == 0)
                        qc.Append($"{prefix} \"{transitions.Nodes[row]}\"\n");
                    foreach (var batch in sparse[row].Chunk(255))
                    {
                        qc.Append($"{prefix} \"{transitions.Nodes[row]}\"");
                        foreach (var edge in batch)
                            qc.Append(CultureInfo.InvariantCulture, $" {edge.Destination} {edge.Sequence}");
                        qc.Append('\n');
                        prefix = "$apextransitionappend";
                    }
                }
            }
        }
        if (noCollision && phyPath is not null)
            throw new FormatException("--phy and --no-collision cannot be combined.");
        if (!noCollision)
        {
            var collision = ReadModelCollision(model, version, bones, phyPath);
            if (collision is not null)
            {
                files.Add(".collision.smd", Encoding.UTF8.GetBytes(WriteCollisionSmd(bones, collision)));
                qc.Append(collision.Ragdoll is null ? CollisionQc(stem + ".collision.smd", collision.Mass, collision.Solid, metadata.Surface)
                    : ArticulatedQc(stem + ".collision.smd", collision, bones));
                qc.Append(CollisionTextQc(collision));
                int field = version == 54 ? 488 : 468;
                if (collision.Ragdoll is { } parts && model.I32(field) is > 0 and var followers)
                    qc.Append("$bonefollowers").AppendJoin("", Enumerable.Range(0, followers)
                        .Select(i => bones[model.I32(model.I32(field + 4) + 4 * i)].Name)
                        .Where(name => parts.Solids.Any(solid => bones[solid.Bone].Name == name))
                        .Select(name => $" \"{name}\"")).Append('\n');
            }
        }
        if (!noBvh && version == 54 && model.I32(0x214) != 0)
        {
            try
            {
                if (DecodeApexEmbeddedBvh(model) is { } tree)
                    AppendEditableBvh(qc, files, stem, tree);
            }
            catch (NotSupportedException error)
            {
                Console.Error.WriteLine($"Warning: embedded BVH omitted: {error.Message}");
            }
        }
        var ikChains = ReadIkChains(model, version, bones.Length);
        foreach (var chain in ikChains)
        {
            ValidateBoneName(chain.Name);
            if (chain.LinkType == 0 && chain.LinkKnees is [_, Vector3 _, Vector3 _]
                && chain.LinkKnees[1] == Vector3.Zero && chain.LinkKnees[2] == Vector3.Zero
                && chain.Links is [var start, var middle, var end]
                && bones[middle].Parent == start && bones[end].Parent == middle)
            {
                qc.Append(CultureInfo.InvariantCulture,
                    $"$ikchain \"{chain.Name}\" \"{bones[end].Name}\" knee "
                    + $"{chain.Knee.Y:R} {-chain.Knee.X:R} {chain.Knee.Z:R} cosine {chain.Cosine:R}\n");
                continue;
            }

            qc.Append($"$ikchainlinks \"{chain.Name}\"");
            foreach (int link in chain.Links)
            {
                string name = bones[link].Name;
                if (name.ToLowerInvariant() is "knee" or "cosine" or "knees" or "type")
                    throw new FormatException($"IK link bone {name} conflicts with the explicit QC syntax.");
                qc.Append($" \"{name}\"");
            }
            qc.Append(CultureInfo.InvariantCulture, $" type {chain.LinkType} cosine {chain.Cosine:R} knees");
            foreach (Vector3 knee in chain.LinkKnees!)
                qc.Append(CultureInfo.InvariantCulture, $" {knee.Y:R} {-knee.X:R} {knee.Z:R}");
            qc.Append('\n');
        }
        for (int i = 0; i < clips.Length; i++)
            AppendEditableSequence(qc, files, stem, $".anim-{i:D3}", bones, clips[i], ikChains);
        files.Add(".qc", Encoding.UTF8.GetBytes(qc.ToString()));
        WriteOutputs(output, stem, files);
    }

    private static void AppendEditableBodies(StringBuilder qc, Dictionary<string, byte[]> files,
        string stem, StudioBone[] bones, StudioBodyGroup[] groups, IEnumerable<StudioLod> lods, int jobs)
    {
        bool first = true;
        var written = new Dictionary<(int Group, int Option), List<(string Suffix, Corner[] Corners)>>();
        for (int group = 0; group < groups.Length; group++)
        {
            var body = groups[group];
            string bodyName = body.Name.Length == 0 ? $"body_{group:D3}" : body.Name.Replace('\\', '/');
            ValidateBoneName(bodyName);
            qc.Append($"$bodygroup \"{bodyName}\" {{\n");
            for (int option = 0; option < body.Options.Length; option++)
            {
                var entry = body.Options[option];
                string name = entry.Name.Replace('\\', '/');
                if (entry.Corners.Length == 0)
                {
                    if (name.Length == 0)
                        qc.Append("  blank\n");
                    else
                    {
                        ValidateBoneName(name);
                        qc.Append($"  blankmodel \"{name}\"\n");
                    }
                    continue;
                }
                if (name.Length == 0)
                    name = $"model_{option:D3}";
                ValidateBoneName(name);
                string suffix = first ? ".smd" : $".body-{group:D3}-{option:D3}.smd";
                first = false;
                files.Add(suffix, Encoding.UTF8.GetBytes(WriteEditableMesh(bones, entry.Corners, jobs)));
                written.Add((group, option), [(suffix, entry.Corners)]);
                qc.Append($"  studiomodel \"{name}\" \"{stem}{suffix}\"\n");
            }
            qc.Append("}\n");
        }

        int number = 0;
        float last = -1;
        foreach (var lod in lods)
        {
            number++;
            if (lod.Distance <= last || lod.Distance < 0)
            {
                Note(FormattableString.Invariant(
                    $"LOD {number} is left out: its distance {lod.Distance} is not above the one before it."));
                continue;
            }
            last = lod.Distance;
            qc.Append(CultureInfo.InvariantCulture, $"$lod {lod.Distance:R} {{\n");
            for (int group = 0; group < groups.Length; group++)
                for (int option = 0; option < groups[group].Options.Length; option++)
                {
                    var corners = lod.Bodies[group].Options[option].Corners;
                    if (!written.TryGetValue((group, option), out var meshes))
                    {
                        if (corners.Length != 0)
                            Note($"LOD {number} has a mesh for a body that is blank up close. It is left out.");
                        continue;
                    }
                    string model = meshes[0].Suffix;
                    if (corners.Length == 0)
                    {
                        qc.Append($"  removemodel \"{stem}{model}\"\n");
                        continue;
                    }
                    // A level can show the mesh of another one again.
                    string? suffix = meshes.Find(mesh => SameCorners(mesh.Corners, corners)).Suffix;
                    if (suffix is null)
                    {
                        suffix = $"{Path.ChangeExtension(model, null)}.lod{number}.smd";
                        files.Add(suffix, Encoding.UTF8.GetBytes(WriteEditableMesh(bones, corners, jobs)));
                        meshes.Add((suffix, corners));
                    }
                    if (suffix != model)
                        qc.Append($"  replacemodel \"{stem}{model}\" \"{stem}{suffix}\"\n");
                }
            qc.Append("}\n");
        }
    }

    private static bool SameCorners(Corner[] first, Corner[] second) => first.Length == second.Length
        && first.AsSpan().SequenceEqual(second, EqualityComparer<Corner>.Create((a, b) =>
            a! with { Weights = null } == b! with { Weights = null }
            && (a.Weights ?? []).AsSpan().SequenceEqual(b.Weights ?? [])));

    private static string WriteEditableMesh(StudioBone[] bones, Corner[] corners, int jobs)
    {
        if (corners.Length % 3 != 0)
            throw new FormatException("Model contains incomplete render triangles.");
        var smd = new StringBuilder(WriteSkeletonSmd(bones, [bones.Select(bone => bone.Bind).ToArray()]));
        smd.Append("triangles\n");
        int triangles = corners.Length / 3;
        if (jobs > 1 && triangles >= 4096)
        {
            int workers = Math.Min(jobs, triangles / 1024);
            var tasks = new Task<StringBuilder>[workers];
            for (int part = 0; part < workers; part++)
            {
                int begin = 3 * (triangles * part / workers);
                int end = 3 * (triangles * (part + 1) / workers);
                tasks[part] = Task.Run(() => WriteTriangles(new StringBuilder(), corners, begin, end));
            }
            foreach (var text in Task.WhenAll(tasks).GetAwaiter().GetResult())
                smd.Append(text);
        }
        else
        {
            WriteTriangles(smd, corners, 0, corners.Length);
        }
        return smd.Append("end\n").ToString();
    }

    private static void ExportCollision(string input, string output, string? phyPath)
    {
        var (model, version, bones, staticProp) = ReadModel(input);
        var collision = ReadModelCollision(model, version, bones, phyPath)
            ?? throw new FormatException("The model has no supported native PHY collision.");
        string stem = Path.GetFileNameWithoutExtension(input);
        ValidateModelName(stem + ".mdl");
        string name = stem + ".collision.smd";
        WriteOutputs(output, stem, new Dictionary<string, byte[]>
        {
            [".collision.smd"] = Encoding.UTF8.GetBytes(WriteCollisionSmd(bones, collision)),
            [".collision.qci"] = Encoding.UTF8.GetBytes((collision.Ragdoll is null
                ? CollisionQc(name, collision.Mass, collision.Solid)
                : ArticulatedQc(name, collision, bones)) + CollisionTextQc(collision))
        });
    }

    private static string CollisionQc(string relative, float mass, StudioRagdollSolid? solid = null,
        string? modelSurface = null)
    {
        if (relative.Any(ch => ch is '"' or '\r' or '\n'))
            throw new FormatException("Collision SMD path cannot be quoted in QC.");
        // Only what differs from the default of a solid is stated.
        string more = "";
        if (solid is not null)
            foreach (var (option, value, usual) in new[] { ("$inertia", solid.Inertia, 1), ("$damping", solid.Damping, 0),
                ("$rotdamping", solid.RotDamping, 0) })
                if (value != usual)
                    more += FormattableString.Invariant($" {option} {value:R}");
        if (solid is { Surface.Length: > 0 } && !solid.Surface.Equals(modelSurface, StringComparison.OrdinalIgnoreCase))
            more += $" $surfaceprop \"{solid.Surface}\"";
        return FormattableString.Invariant($"$collisionmodel \"{relative}\" {{ $mass {mass:R}{more} }}\n");
    }

    private static StudioCollision? ReadModelCollision(ModelInput model, int version, StudioBone[] bones,
        string? phyPath)
    {
        if (version == 53)
        {
            if (phyPath is not null)
                throw new FormatException("TF|2 collision is embedded in MDL. --phy applies to Apex.");
            return model.I32(0x1c8) == 0 ? null : DecodeTfCollision(model, bones);
        }

        int size = model.I32(0x1dc);
        if (size == 0)
        {
            if (phyPath is not null)
                throw new FormatException("The Apex RMDL declares no companion collision.");
            return null;
        }
        if (size < 0 || model.I32(0x1cc) != -123456)
            throw new FormatException("Expected a loose Apex RMDL external PHY reference.");
        string path = LocalPath(phyPath ?? Path.ChangeExtension(model.Path, ".phy"));
        if (!File.Exists(path))
            throw new FormatException(
                "Apex RMDL declares a missing PHY companion. Supply --phy or use --no-collision.");
        var physics = ModelInput.Open(path);
        if (physics.Length != size)
            throw new FormatException($"{Path.GetFileName(path)} is {physics.Length} bytes, but the RMDL expects {size}. "
                + "It belongs to another model.");
        // The game never compares the checksum, and shipped models exist where it differs.
        if (physics.I32(12) != model.I32(8))
            Console.Error.WriteLine($"{Path.GetFileName(path)} has another checksum than the RMDL. Its size fits, so it is used.");
        return IsCompactPhysics(physics) ? DecodeCompactCollision(physics, bones)
            : DecodeApexCollision(physics, bones);
    }

    private static string WriteCollisionSmd(StudioBone[] bones, StudioCollision collision)
    {
        var text = new StringBuilder(WriteSkeletonSmd(bones, [bones.Select(bone => bone.Bind).ToArray()]));
        text.Append("triangles\n");
        for (int slot = 0; slot < collision.Hulls.Length; slot++)
        {
            var hull = collision.Hulls[slot];
            if ((uint)hull.Bone >= bones.Length || hull.Indices.Length == 0 || hull.Indices.Length % 3 != 0)
                throw new FormatException("Unsupported rigid collision hull.");
            for (int i = 0; i < hull.Indices.Length; i += 3)
            {
                Vector3 a = Point(i);
                Vector3 b = Point(i + 1);
                Vector3 c = Point(i + 2);
                Vector3 normal = Vector3.Cross(b - a, c - a);
                if (!float.IsFinite(normal.LengthSquared()) || normal.LengthSquared() < 1e-16f)
                    throw new FormatException("Degenerate collision triangle.");
                normal = Vector3.Normalize(normal);
                text.Append(CultureInfo.InvariantCulture, $"collision_{slot:D3}\n");
                EmitPoint(a);
                EmitPoint(b);
                EmitPoint(c);

                Vector3 Point(int index)
                {
                    int vertex = hull.Indices[index];
                    if ((uint)vertex >= (uint)hull.Vertices.Length)
                        throw new FormatException("Invalid collision vertex index.");
                    return hull.Vertices[vertex];
                }
                void EmitPoint(Vector3 point) => text.Append(CultureInfo.InvariantCulture,
                    $"{hull.Bone} {point.Y:R} {-point.X:R} {point.Z:R} {normal.Y:R} {-normal.X:R} {normal.Z:R} 0 0\n");
            }
        }
        return text.Append("end\n").ToString();
    }

    private static void AppendEditableSequence(StringBuilder qc, Dictionary<string, byte[]> files,
        string stem, string clipSuffix, StudioBone[] bones, StudioClip clip, StudioIkChain[]? ikChains = null)
    {
        ValidateBoneName(clip.Name);
        if (clip.Native is { } native)
        {
            string suffix = clipSuffix + ".native-animation.json";
            files.Add(suffix, System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(native, IndentedJson));
        }
        string? weightList = null;
        if (clip.BoneWeights is { } weights)
        {
            weightList = $"weights_{stem}{clipSuffix}";
            AppendWeightList(qc, weightList, bones, weights);
        }
        qc.Append($"{(clip.NoSequence ? "$animation" : "$sequence")} \"{clip.Name}\" {{\n");
        WriteVariant(clipSuffix, clip.Frames);
        if (clip.Blend is { } grid)
        {
            for (int i = 0; i < grid.AdditionalFrames.Length; i++)
                WriteVariant($"{clipSuffix}-blend-{i + 1:D2}", grid.AdditionalFrames[i]);
            qc.Append(CultureInfo.InvariantCulture, $"  blendwidth {grid.Width}\n");
            foreach (StudioBlendAxis? axis in new[] { grid.X, grid.Y })
            {
                if (axis is null)
                    continue;
                ValidateBoneName(axis.Name);
                qc.Append(CultureInfo.InvariantCulture, $"  blend \"{axis.Name}\" {axis.Start:R} {axis.End:R}\n");
                if (axis.Loop > 0)
                    qc.Append(CultureInfo.InvariantCulture, $"  blendloop \"{axis.Name}\" {axis.Loop:R}\n");
                if (axis.Keys is { Length: > 1 } positions)
                {
                    qc.Append(CultureInfo.InvariantCulture, $"  blendkeys \"{axis.Name}\" {positions.Length}");
                    foreach (float position in positions)
                        qc.Append(CultureInfo.InvariantCulture, $" {position:R}");
                    qc.Append('\n');
                }
            }
        }
        qc.Append(CultureInfo.InvariantCulture, $"  fps {clip.Fps:R}\n");
        if (weightList is not null)
            qc.Append($"  weightlist \"{weightList}\"\n");
        qc.Append(CultureInfo.InvariantCulture, $"  fadein {clip.FadeIn:R}\n  fadeout {clip.FadeOut:R}\n");
        if (clip.Native is not null) qc.Append($"  native \"{stem}{clipSuffix}.native-animation.json\"\n");
        if (clip.Loop)
            qc.Append("  loop\n");
        if (clip.Additive)
            qc.Append(clip.Post ? "  delta\n" : "  predelta\n");
        foreach (var layer in clip.Layers ?? [])
            qc.Append(CultureInfo.InvariantCulture,
                $"  autolayer \"{layer.Sequence}\" \"{layer.Pose ?? ""}\" {layer.Flags} "
                + $"{layer.Start:R} {layer.Peak:R} {layer.Tail:R} {layer.End:R}\n");
        if (clip.RootMotion is { } primaryMotion)
        {
            qc.Append("  rootmotion");
            Vector4[][] cells = [primaryMotion, .. clip.Blend?.AdditionalMotion ?? []];
            for (int cell = 0; cell < cells.Length; cell++)
            {
                var text = new StringBuilder();
                for (int i = 0; i < cells[cell].Length; i++)
                {
                    var sample = cells[cell][i];
                    text.Append(CultureInfo.InvariantCulture,
                        $"{i} {sample.Y:R} {-sample.X:R} {sample.Z:R} {sample.W:R}\n");
                }
                string suffix = clipSuffix + (cell == 0 ? "" : $"-blend-{cell:D2}") + ".motion";
                files.Add(suffix, Encoding.UTF8.GetBytes(text.ToString()));
                qc.Append($" \"{stem}{suffix}\"");
            }
            qc.Append('\n');
        }
        if (clip.IkLocks is { } locks)
        {
            foreach (var item in locks)
            {
                if (ikChains is null || (uint)item.Chain >= (uint)ikChains.Length)
                    throw new FormatException("IK lock refers to a missing chain.");
                qc.Append(CultureInfo.InvariantCulture,
                    $"  iklock \"{ikChains[item.Chain].Name}\" {item.PositionWeight:R} {item.RotationWeight:R} "
                    + $"flags {item.Flags}\n");
            }
        }
        if (clip.Activity is { } activity)
        {
            if (activity.Name is not null)
                ValidateBoneName(activity.Name);
            qc.Append(CultureInfo.InvariantCulture,
                $"  activitymeta \"{activity.Name ?? ""}\" {activity.Id} {activity.Weight}\n");
        }
        foreach (var modifier in clip.Modifiers ?? [])
        {
            ValidateBoneName(modifier.Name);
            qc.Append($"  activitymodifiermeta \"{modifier.Name}\" {(modifier.Negated ? 1 : 0)}\n");
        }
        foreach (var item in clip.Events ?? [])
        {
            if (item.Name is not null)
                ValidateBoneName(item.Name);
            ValidateEventOptions(item.Options);
            string? plain = EventPlainText(item.Options);
            bool encode = plain is null;
            string text = plain ?? Convert.ToBase64String(Encoding.Latin1.GetBytes(item.Options));
            string keyword = encode ? "eventcycle64" : "eventcycle";
            qc.Append(CultureInfo.InvariantCulture,
                $"  {keyword} {item.Cycle:R} {item.Id} 0x{item.Type:x8} \"{item.Name ?? ""}\" \"{text}\"\n");
        }
        if (clip.Transition is { } transition)
        {
            if (transition.Entry is not null)
                ValidateBoneName(transition.Entry);
            if (transition.Exit is not null)
                ValidateBoneName(transition.Exit);
            qc.Append(CultureInfo.InvariantCulture,
                $"  transitionmeta \"{transition.Entry ?? ""}\" \"{transition.Exit ?? ""}\" {transition.Flags} "
                + $"{transition.EntryPhase:R} {transition.ExitPhase:R}\n");
        }
        qc.Append("}\n");

        void WriteVariant(string suffix, StudioPose[][] frames)
        {
            string extension = suffix + ".smd";
            files.Add(extension, Encoding.UTF8.GetBytes(WriteSkeletonSmd(bones, frames)));
            qc.Append($"  \"{stem}{extension}\"\n");
        }
    }

    private static void AppendWeightList(StringBuilder output, string name, StudioBone[] bones, float[] weights)
    {
        ValidateBoneName(name);
        if (weights.Length != bones.Length || weights.Any(weight => !float.IsFinite(weight)))
            throw new FormatException("Sequence weight list does not match the skeleton.");
        output.Append($"$weightlist \"{name}\" {{\n");
        for (int i = 0; i < bones.Length; i++)
            output.Append(CultureInfo.InvariantCulture, $"  \"{bones[i].Name}\" {weights[i]:R}\n");
        output.Append("}\n");
    }

    private static string WriteSkeletonSmd(StudioBone[] bones, StudioPose[][] frames)
    {
        if (frames.Length == 0 || (long)frames.Length * bones.Length > MaxPoseSamples
            || frames.Any(frame => frame.Length != bones.Length))
            throw new FormatException("Animation frames do not match the skeleton or exceed the pose budget.");
        var text = new StringBuilder("version 1\nnodes\n");
        for (int bone = 0; bone < bones.Length; bone++)
            text.Append(CultureInfo.InvariantCulture, $"{bone} \"{bones[bone].Name}\" {bones[bone].Parent}\n");
        text.Append("end\nskeleton\n");
        for (int frame = 0; frame < frames.Length; frame++)
        {
            text.Append(CultureInfo.InvariantCulture, $"time {frame}\n");
            for (int bone = 0; bone < bones.Length; bone++)
            {
                StudioPose pose = frames[frame][bone];
                text.Append(CultureInfo.InvariantCulture, $"{bone} {SourcePoseText(pose, false)}");
                if (pose.Scale is { } scale)
                    text.Append(CultureInfo.InvariantCulture, $" {scale.Y:R} {scale.X:R} {scale.Z:R}");
                text.Append('\n');
            }
        }
        return text.Append("end\n").ToString();
    }

    private static string SourcePoseText(StudioPose pose, bool degrees)
    {
        Vector3 point = pose.Position;
        Vector3 euler = EulerFromQuaternion(Quaternion.Conjugate(SourceBasis) * pose.Rotation * SourceBasis);
        if (degrees)
            euler *= 180 / MathF.PI;
        return string.Create(CultureInfo.InvariantCulture,
            $"{point.Y:R} {-point.X:R} {point.Z:R} {euler.X:R} {euler.Y:R} {euler.Z:R}");
    }

    private static StringBuilder WriteTriangles(StringBuilder smd, Corner[] corners, int begin, int end)
    {
        string? validMaterial = null;
        for (int i = begin; i < end; i += 3)
        {
            string material = corners[i].Material;
            // Triangles arrive grouped by mesh, so validate each run of the same material once.
            if (!string.Equals(material, validMaterial, StringComparison.Ordinal))
            {
                ValidatePathLetters("The material path", material);
                if (material.StartsWith("//", StringComparison.Ordinal) || !SafeQcPath().IsMatch(material))
                    throw new FormatException(
                        $"Material cannot be expressed in the supported SMD dialect: {material}");
                validMaterial = material;
            }
            smd.Append(material).Append('\n');
            for (int j = i; j < i + 3; j++)
            {
                var (position, normal, uv, _, weights) = corners[j];
                if (!float.IsFinite(position.X) || !float.IsFinite(position.Y) || !float.IsFinite(position.Z)
                    || !float.IsFinite(normal.LengthSquared())
                    || !float.IsFinite(uv.X) || !float.IsFinite(uv.Y))
                    throw new FormatException("Model contains an invalid vertex.");
                // Some stock vertices have no normal. They get the one of their triangle, as a source file without normals does.
                if (normal.LengthSquared() < 1e-12f)
                    normal = FaceNormal(corners[i].Position, corners[i + 1].Position, corners[i + 2].Position);
                int parentBone = weights is { Length: > 0 } ? weights[0].Bone : 0;
                smd.Append(CultureInfo.InvariantCulture,
                    $"{parentBone} {position.Y:R} {-position.X:R} {position.Z:R} ");
                smd.Append(CultureInfo.InvariantCulture,
                    $"{normal.Y:R} {-normal.X:R} {normal.Z:R} {uv.X:R} {1f - uv.Y:R}");
                if (weights is { Length: > 0 })
                {
                    smd.Append(CultureInfo.InvariantCulture, $" {weights.Length}");
                    foreach (var weight in weights)
                        smd.Append(CultureInfo.InvariantCulture, $" {weight.Bone} {weight.Weight:R}");
                }
                smd.Append('\n');
            }
        }
        return smd;
    }

    private static void GenerateQc(string input, string output, string? modelName, bool defineBone,
        string? hullPath, float mass)
    {
        if (!IsModelSource(input))
            throw new FormatException("QC generation expects SMD or DMX input.");
        string stem = AuthoringFileStem(Path.GetFileNameWithoutExtension(input));
        ValidateModelName(stem + ".mdl");
        string reference = Path.GetRelativePath(Path.GetFullPath(output), input).Replace('\\', '/');
        StudioBone[] bones = ReadMeshSmd(input, 1).Bones;
        bool isStatic = bones is [StudioBone { Bind.Position: var position, Bind.Rotation: var rotation }]
            && position == Vector3.Zero && MathF.Abs(rotation.W) >= 0.999999f;
        string qc = CreateQc(modelName ?? stem + ".mdl", reference, bones, isStatic, defineBone);
        if (hullPath is not null)
        {
            string collision = LocalPath(hullPath);
            if (!Path.GetExtension(collision).Equals(".smd", StringComparison.OrdinalIgnoreCase)
                || !float.IsFinite(mass) || mass <= 0)
                throw new FormatException("Collision requires an SMD and a finite positive mass.");
            ReadCollisionSmd(collision, bones, mass, isStatic);
            qc += CollisionQc(Path.GetRelativePath(LocalPath(output), collision).Replace('\\', '/'), mass);
        }
        WriteOutputs(output, stem, new Dictionary<string, byte[]> { [".qc"] = Encoding.UTF8.GetBytes(qc) });
    }

    private static readonly System.Text.Json.JsonSerializerOptions IndentedJson = new() { WriteIndented = true };

    private static string CreateQc(string name, string smd, StudioBone[] bones, bool isStatic, bool defineBone,
        bool includeBody = true)
    {
        name = name.Replace('\\', '/');
        ValidateModelName(name);
        if (smd.Any(character => character is '"' or '\r' or '\n'))
            throw new FormatException("The SMD path cannot be quoted in QC.");
        return $"$modelname \"{name}\"\n" + (isStatic ? "$staticprop\n" : "")
            + (defineBone ? DefineBones(bones) + "\n" : "")
            + (includeBody ? $"$body \"mesh\" \"{smd}\"\n" : "")
            + (includeBody && isStatic ? $"$sequence \"idle\" \"{smd}\"\n" : "");
    }

    private static string DefineBones(StudioBone[] bones) => string.Join('\n', bones.Select(bone =>
    {
        string parent = bone.Parent >= 0 ? bones[bone.Parent].Name : "";
        return $"$definebone \"{bone.Name}\" \"{parent}\" {SourcePoseText(bone.Bind, true)} 0 0 0 0 0 0";
    }));

    // Names inside a model are bytes to the game, so a name may hold any letter; UTF-8 is what the files are written in.
    private static void ValidateBoneName(string name)
    {
        if (name.Length == 0)
            throw new FormatException("A name in the model or its source is empty.");
        int bad = Array.FindIndex(name.ToCharArray(), character => char.IsControl(character) || character is '"' or '\\');
        if (bad >= 0)
            throw new FormatException($"The name \"{PrintableText(name)}\" has {LetterText(name, bad)}. "
                + "QC and SMD files cannot hold it in a name.");
        if (Encoding.UTF8.GetByteCount(name) > 255)
            throw new FormatException($"The name \"{name}\" has {Encoding.UTF8.GetByteCount(name)} bytes. "
                + "A name has up to 255.");
    }

    // The game opens files by paths of plain letters and makes the asset GUID from the same bytes.
    private static void ValidatePathLetters(string what, string path)
    {
        int at = path.AsSpan().IndexOfAnyExceptInRange(' ', '~');
        if (at >= 0)
            throw new FormatException($"{what} \"{PrintableText(path)}\" has {LetterText(path, at)}. "
                + "The game finds files only by names of the letters a to z, digits and ASCII signs.");
    }

    private static string LetterText(string text, int at)
    {
        int code = Rune.TryGetRuneAt(text, at, out Rune rune) ? rune.Value : text[at];
        return char.IsControl(text[at]) ? $"the control character U+{code:X4}" : $"the character {rune} (U+{code:X4})";
    }

    private static string PrintableText(string text) =>
        string.Concat(text.Select(character => char.IsControl(character) ? '?' : character));

    private static int BoneId(string value)
    {
        if (!int.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out int id) || id < 0)
            throw new FormatException("Invalid SMD bone ID.");
        return id;
    }

    [GeneratedRegex(@"\A[a-zA-Z0-9_./-]+\z")]
    private static partial Regex SafeQcPath();

    private static void ValidateModelName(string name)
    {
        ValidatePathLetters("The model path", name);
        if (!name.EndsWith(".mdl", StringComparison.OrdinalIgnoreCase)
            || Path.GetFileNameWithoutExtension(name).Length == 0
            || !SafeQcPath().IsMatch(name)
            || name.Split('/').Any(segment => segment is "" or "." or ".." || segment.EndsWith('.')
                || Regex.IsMatch(segment.Split('.')[0], @"\A(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\z",
                    RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)))
            throw new FormatException("$modelname must be a safe relative .mdl path.");
    }

    // Lines stream from the file, so the file itself bounds every line and the total text.
    private static IEnumerable<string> ReadText(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        using var reader = new StreamReader(stream, new UTF8Encoding(false, true));
        while (reader.ReadLine() is { } line)
            yield return line;
    }
}
