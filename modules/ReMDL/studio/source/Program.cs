global using System.Numerics;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

readonly record struct Corner(Vector3 Position, Vector3 Normal, Vector2 Uv, string Material,
    BoneWeight[]? Weights = null);

static partial class StudioCompiler
{
    private const string OpenBrace = "\0{";
    private const string CloseBrace = "\0}";
    private static readonly Regex Tokens = new("\\G\\s*(?:(//[^\\r\\n]*)|\"([^\"\\r\\n]*)\"|([^\\s\"{}]+)|([{}]))",
        RegexOptions.Compiled | RegexOptions.CultureInvariant);

    public static int Main(string[] arguments)
    {
        // The programs that start ReMDL read its output as UTF-8. The console's own code page drops letters of paths.
        if (Console.IsOutputRedirected)
            Console.SetOut(new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true });
        if (Console.IsErrorRedirected)
            Console.SetError(new StreamWriter(Console.OpenStandardError(), new UTF8Encoding(false)) { AutoFlush = true });
        if (arguments.Length == 0 || arguments is ["--help"] or ["-h"]
            || arguments.Length == 2 && arguments[1] is "--help" or "-h")
        {
            Console.WriteLine("""
                remdl gui
                remdl append --target tf2|apex-s3|both --out DIR [--jobs N]
                    [--outputs rmdl,rrig,rseq | --animation-assets]
                    [--collision-proxy box|kdop18|kdop26 [--collision-padding N] | --collision-file FILE.smd]
                    [--bvh render|collision|bones|none | --bvh-file FILE.bvh.json|FILE.bvh-recipe.json]
                    [--surface-list surfaceproperties_manifest.txt] input.qc -- SOURCES...
                remdl compile --target tf2|apex-s3|both --out DIR [--jobs N]
                    [--outputs rmdl,rrig,rseq | --animation-assets]
                    [--collision-proxy box|kdop18|kdop26 [--collision-padding N] | --collision-file FILE.smd]
                    [--bvh render|collision|bones|none | --bvh-file FILE.bvh.json|FILE.bvh-recipe.json]
                    [--surface-list surfaceproperties_manifest.txt] input.qc
                remdl decompile --out DIR [--jobs N] [--vg FILE] [--phy FILE] [--modelname PATH] [--definebone]
                    [--mesh-only] [--no-collision] [--no-bvh] input.mdl|input.rmdl
                Add --update to compile/append/compile-rig/compile-animation to replace the files an earlier --update
                run wrote from the same input. Any other file stays: the output then goes to DIR_2, DIR_3 and so on.
                Use --outputs rmdl,rrig,rseq on compile/append to select any combination of native outputs.
                Add --animation-assets to compile/append with apex-s3 or both to also emit the RRIG and RSEQ companions
                of a model that is not a $staticprop.
                remdl compile-rig --out DIR [--jobs N] input.qc
                remdl compile-animation --out DIR [--jobs N] input.qc
                remdl decompile-animation --out DIR --rig input.rrig input.rseq
                remdl qc --out DIR [--modelname PATH] [--definebone] [--collision HULL.smd] [--mass N]
                    input.smd|input.dmx
                remdl bvh-export --out DIR [--json] input.rmdl
                remdl bvh-inspect input.rmdl
                remdl bvh-mixed-create --out DIR --name NAME --packed FILE.smd|FILE.dmx [--bone NAME] [--max-error N]
                    FLOAT_FILE.smd|FLOAT_FILE.dmx
                remdl ragdoll-create --out DIR --name NAME [--rig FILE] input.smd|input.dmx [-- QC_JOINT_OPTIONS]
                remdl collision-export --out DIR [--phy FILE] input.mdl|input.rmdl
                remdl collision-simplify --out DIR [--name NAME] [--shape box|kdop18|kdop26] [--padding N] [--vg FILE]
                    input.smd|input.dmx|input.mdl|input.rmdl
                remdl model-metadata [--vg FILE] input.mdl|input.rmdl
                remdl bodygroup-create --out DIR --name NAME first.smd|first.dmx [-- FILE blank ...]
                remdl texturegroup-create --out DIR --name NAME skins.json
                remdl materials-create --out DIR --name NAME materials.json
                remdl sequence-metadata [--rig input.rrig] input.mdl|input.rmdl|input.rseq
                remdl sequence-create --out DIR [--name NAME] [--fps N] [--loop] [--weightlist NAME]
                    [--activity NAME] [--activity-weight N] [--activity-id N] [--modifiers FILE.json]
                    [--delta | --predelta] [--subtract FILE.smd [--subtract-frame N]]
                    [--fadein SECONDS] [--fadeout SECONDS] [--frames-start N] [--frames-end N] [--reverse]
                    [--snap] [--autoplay] [--hidden] [--realtime] [--cycle-pose NAME]
                    [--events FILE.json] [--blend FILE.json] [--pose-parameters FILE.json] [--layers FILE.json]
                    [--native FILE.json] input.smd|input.dmx [-- QC_SEQUENCE_OPTIONS]
                remdl weightlist-create --out DIR --name NAME
                    input.qc|input.smd|input.dmx|input.mdl|input.rmdl|input.rrig [-- BONE WEIGHT ...]
                remdl -definebones input.qc|input.smd|input.dmx|input.mdl|input.rmdl|input.rrig
                """);
            return arguments.Length == 0 ? 1 : 0;
        }

        try
        {
            if (arguments is ["gui"])
            {
                string launcher = Path.Combine(AppContext.BaseDirectory, "remdl-gui.exe");
                if (!File.Exists(launcher))
                    throw new FormatException("The GUI executable is not beside remdl.exe.");
                using var process = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(launcher)
                {
                    UseShellExecute = false,
                    WorkingDirectory = Environment.CurrentDirectory
                });
                if (process is null)
                    throw new InvalidOperationException("Could not launch remdl-gui.exe.");
                return 0;
            }
            string mode = arguments[0] switch
            {
                "compile-rig" or "compile-animation" or "compile" or "append" or "decompile"
                    or "decompile-animation" or "qc" or "sequence-metadata" or "sequence-create"
                    or "weightlist-create" or "collision-export" or "bvh-inspect" or "bvh-mixed-create"
                    or "bvh-export" or "ragdoll-create" or "model-metadata" or "bodygroup-create"
                    or "texturegroup-create" or "materials-create" or "collision-simplify"
                    or "-definebones" => arguments[0],
                "--target" => "compile",
                _ => throw new FormatException("Unknown command. See --help.")
            };
            string? input = null;
            var options = new Dictionary<string, string>(StringComparer.Ordinal);
            string[] accepted = mode switch
            {
                "compile" or "append" => ["--target", "--out", "--jobs", "--bvh", "--bvh-file",
                    "--collision-proxy", "--collision-padding", "--collision-file", "--surface-list",
                    "--animation-assets", "--outputs"],
                "decompile" => ["--out", "--vg", "--modelname", "--definebone", "--jobs", "--mesh-only", "--phy",
                    "--no-collision", "--no-bvh"],
                "decompile-animation" => ["--out", "--rig"],
                "compile-rig" or "compile-animation" => ["--out", "--jobs"],
                "qc" => ["--out", "--modelname", "--definebone", "--collision", "--mass"],
                "collision-export" => ["--out", "--phy"],
                "collision-simplify" => ["--out", "--name", "--shape", "--padding", "--vg"],
                "bvh-export" => ["--out", "--json"],
                "bvh-mixed-create" => ["--out", "--name", "--packed", "--bone", "--max-error"],
                "ragdoll-create" => ["--out", "--name", "--rig"],
                "model-metadata" => ["--vg"],
                "bodygroup-create" or "texturegroup-create" or "materials-create" => ["--out", "--name"],
                "sequence-metadata" => ["--rig"],
                "sequence-create" => ["--out", "--name", "--fps", "--loop", "--weightlist", "--activity",
                    "--activity-weight", "--delta", "--predelta", "--subtract", "--subtract-frame", "--fadein",
                    "--fadeout", "--frames-start", "--frames-end", "--reverse", "--events", "--modifiers", "--blend",
                    "--pose-parameters", "--activity-id", "--layers", "--native", "--snap", "--autoplay", "--hidden",
                    "--realtime", "--cycle-pose"],
                "weightlist-create" => ["--out", "--name"],
                _ => []
            };
            if (mode is "compile" or "append" or "compile-rig" or "compile-animation")
                accepted = [.. accepted, "--update"];
            string[] tail = [];
            for (int i = arguments[0] == "--target" ? 0 : 1; i < arguments.Length; i++)
            {
                string token = arguments[i];
                if (token == "--" && mode is "sequence-create" or "weightlist-create" or "bodygroup-create"
                    or "ragdoll-create" or "append" or "compile")
                {
                    tail = arguments[(i + 1)..];
                    break;
                }
                if (!token.StartsWith('-') && input is null)
                {
                    input = LocalPath(token);
                    continue;
                }
                if (!accepted.Contains(token) || options.ContainsKey(token))
                    throw new FormatException($"Unknown or repeated option: {token}");
                if (token is "--definebone" or "--mesh-only" or "--loop" or "--no-collision" or "--no-bvh" or "--json"
                    or "--delta" or "--predelta" or "--reverse" or "--snap" or "--autoplay" or "--hidden"
                    or "--realtime" or "--animation-assets" or "--update")
                {
                    options.Add(token, "");
                    continue;
                }
                if (++i == arguments.Length || arguments[i].StartsWith("--", StringComparison.Ordinal))
                    throw new FormatException($"Missing value for {token}.");
                options.Add(token, arguments[i]);
            }
            if (input is null)
                throw new FormatException("An input file is required.");
            if (mode == "model-metadata")
            {
                InspectModelMetadata(input, options.GetValueOrDefault("--vg"));
                return 0;
            }
            if (mode == "sequence-metadata")
            {
                InspectSequenceMetadata(input, options.GetValueOrDefault("--rig"));
                return 0;
            }
            if (mode == "-definebones")
            {
                StudioBone[] skeleton = Path.GetExtension(input).ToLowerInvariant() switch
                {
                    ".qc" => ReadQc(input, 1, skeletonOnly: true).Asset.Bones,
                    ".smd" or ".dmx" => ReadSmdSource(input, false, 1).Bones,
                    ".rrig" => ReadApexRig(input),
                    _ => ReadModel(input).Bones
                };
                Console.WriteLine(DefineBones(skeleton));
                return 0;
            }

            if (mode == "bvh-inspect")
            {
                InspectBvh(input);
                return 0;
            }

            updateSource = options.ContainsKey("--update") ? input : null;
            string output = options.GetValueOrDefault("--out")
                ?? throw new FormatException("--out is required.");
            if (mode is "bodygroup-create" or "texturegroup-create" or "materials-create")
            {
                string fragmentName = options.GetValueOrDefault("--name")
                    ?? throw new FormatException("--name is required.");
                switch (mode)
                {
                    case "bodygroup-create":
                        GenerateBodyGroupQci(input, output, fragmentName, tail);
                        break;
                    case "texturegroup-create":
                        GenerateTextureGroupQci(input, output, fragmentName);
                        break;
                    default:
                        GenerateMaterialsQci(input, output, fragmentName);
                        break;
                }
                return 0;
            }
            if (mode == "sequence-create")
            {
                GenerateSequenceQci(input, output, options.GetValueOrDefault("--name"), options, tail);
                return 0;
            }
            if (mode == "weightlist-create")
            {
                GenerateWeightListQci(input, output, options.GetValueOrDefault("--name")
                    ?? throw new FormatException("--name is required for weight-list creation."), tail);
                return 0;
            }
            bool defineBone = options.ContainsKey("--definebone");
            string? modelName = options.GetValueOrDefault("--modelname");
            int jobs = SharedCores.Count;
            if (options.TryGetValue("--jobs", out string? jobText)
                && (!int.TryParse(jobText, NumberStyles.None, CultureInfo.InvariantCulture, out jobs) || jobs < 1))
                throw new FormatException("--jobs must be a positive integer.");
            SharedCores.AtMost(jobs);
            if (mode is "compile-rig" or "compile-animation")
            {
                CompileApexAnimationSources(input, output, jobs, mode == "compile-rig");
                return 0;
            }
            if (mode == "decompile-animation")
            {
                string rig = options.GetValueOrDefault("--rig")
                    ?? throw new FormatException("--rig is required for an external Apex RSEQ.");
                DecompileApexAnimation(input, LocalPath(rig), output);
                return 0;
            }
            if (mode == "decompile")
            {
                Decompile(input, output, options.GetValueOrDefault("--vg"), modelName, defineBone, jobs,
                    options.ContainsKey("--mesh-only"), options.GetValueOrDefault("--phy"),
                    options.ContainsKey("--no-collision"), options.ContainsKey("--no-bvh"));
                return 0;
            }
            if (mode == "bvh-mixed-create")
            {
                string mixedName = options.GetValueOrDefault("--name")
                    ?? throw new FormatException("--name is required.");
                string packed = options.GetValueOrDefault("--packed")
                    ?? throw new FormatException("--packed is required.");
                float error = options.TryGetValue("--max-error", out string? value) ? Number(value) : .01f;
                CreateMixedBvhRecipe(input, packed, output, mixedName, options.GetValueOrDefault("--bone"), error);
                return 0;
            }
            if (mode == "bvh-export")
            {
                ExportBvh(input, output, options.ContainsKey("--json"));
                return 0;
            }
            if (mode == "ragdoll-create")
            {
                string? rig = options.GetValueOrDefault("--rig");
                GenerateRagdollQci(input, output, options.GetValueOrDefault("--name")
                    ?? throw new FormatException("--name is required for ragdoll creation."),
                    rig is null ? null : LocalPath(rig), tail);
                return 0;
            }
            if (mode == "collision-export")
            {
                ExportCollision(input, output, options.GetValueOrDefault("--phy"));
                return 0;
            }
            if (mode == "collision-simplify")
            {
                GenerateCollisionProxy(input, output, options.GetValueOrDefault("--name"),
                    options.GetValueOrDefault("--shape"), options.GetValueOrDefault("--padding"),
                    options.GetValueOrDefault("--vg"));
                return 0;
            }
            if (mode == "qc")
            {
                string? hullPath = options.GetValueOrDefault("--collision");
                string? mass = options.GetValueOrDefault("--mass");
                if (mass is not null && hullPath is null)
                    throw new FormatException("--mass requires --collision.");
                GenerateQc(input, output, modelName, defineBone, hullPath, mass is null ? 1 : Number(mass));
                return 0;
            }

            string? target = options.GetValueOrDefault("--target");
            if (target is not ("tf2" or "apex-s3" or "both"))
                throw new FormatException("--target must be tf2, apex-s3, or both.");
            HashSet<string>? selectedOutputs = null;
            if (options.TryGetValue("--outputs", out var outputsText))
            {
                selectedOutputs = outputsText
                    .Split(',', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries)
                    .ToHashSet(StringComparer.OrdinalIgnoreCase);
                if (selectedOutputs.Count == 0
                    || selectedOutputs.Any(value => value is not ("rmdl" or "rrig" or "rseq")))
                    throw new FormatException("--outputs needs a nonempty combination of rmdl,rrig,rseq.");
                if (options.ContainsKey("--animation-assets"))
                    throw new FormatException("Use --outputs or --animation-assets, not both.");
                if (target == "tf2")
                    throw new FormatException("RMDL/RRIG/RSEQ selection requires apex-s3 or both.");
            }
            bool emitModel = selectedOutputs is null || selectedOutputs.Contains("rmdl");
            if (options.ContainsKey("--animation-assets") && target == "tf2")
                throw new FormatException("RRIG/RSEQ companions require apex-s3 or both as the target.");
            if (mode == "append" && tail.Length == 0)
                throw new FormatException("append requires at least one source after --.");
            var (name, asset) = ReadQc(input, jobs, extraSources: tail.Select(LocalPath).ToArray(),
                allowEmptyGeometry: selectedOutputs is null || !emitModel);
            if (selectedOutputs is null && asset.Corners.Length == 0 && target != "tf2")
            {
                // The QC decides what is made: without a mesh there is a rig, and its animations when it has any.
                if (target == "both")
                    throw new FormatException("The model has no mesh. A model for both games needs at least one mesh.");
                emitModel = false;
                selectedOutputs = asset.Clips.Length == 0 ? ["rrig"] : ["rrig", "rseq"];
            }
            if (emitModel)
            {
                asset = AddCompileCollision(asset, options.GetValueOrDefault("--collision-proxy"),
                    options.GetValueOrDefault("--collision-padding"), options.GetValueOrDefault("--collision-file"));
                if (options.TryGetValue("--bvh-file", out string? bvhFile))
                {
                    if (target == "tf2" || options.ContainsKey("--bvh") || asset.EmbeddedBvh is not null)
                        throw new FormatException(
                            "--bvh-file needs Apex output and cannot override another BVH source.");
                    asset = asset with { EmbeddedBvh = ReadBvhFile(bvhFile, asset.Bones) };
                }
                if (options.TryGetValue("--bvh", out string? bvhMode))
                {
                    if (target == "tf2")
                        throw new FormatException("--bvh applies only to Apex Season 3 output.");
                    if (bvhMode == "bones" && target == "both")
                        throw new FormatException("--bvh bones applies only to Apex Season 3 output.");
                    asset = bvhMode switch
                    {
                        "bones" => AddBoneCollision(asset),
                        "none" => asset with { EmbeddedBvh = null },
                        _ => GenerateApexBvh(asset, bvhMode)
                    };
                }
                else if (target != "tf2")
                    asset = AddAuthoredCollision(asset, name);
                if (target != "tf2" && asset.EmbeddedBvh is { } collision)
                    asset = asset with
                    {
                        EmbeddedBvh = ResolveSurfaces(collision, options.GetValueOrDefault("--surface-list"))
                    };
            }
            IReadOnlyDictionary<string, byte[]> files = emitModel
                ? Emit(target, name, asset, jobs, autoAnimationAssets: selectedOutputs is null)
                : new Dictionary<string, byte[]>();
            if (selectedOutputs is not null)
            {
                var selectedFiles = files.ToDictionary(item => item.Key, item => item.Value);
                bool rig = selectedOutputs.Contains("rrig"), sequences = selectedOutputs.Contains("rseq");
                if (rig || sequences)
                    foreach (var item in EmitApexAnimationSources(name, asset, !sequences, emitRig: rig))
                        selectedFiles.Add(item.Key, item.Value);
                // The schema string is a file contract read by other tools; keep it unchanged.
                selectedFiles.Add(".outputs.json", System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(new
                {
                    schema = "resource-studio-output-selection-v1",
                    outputs = selectedOutputs.Order().ToArray(),
                    externalRig = sequences && !rig ? Path.ChangeExtension(Path.GetFileName(name), ".rrig") : null,
                    externalSequences = emitModel && !sequences
                        && asset.Clips.Any(clip => clip.Layers is { Length: > 0 })
                        ? asset.Clips.Select((clip, index) => AnimationSequenceRoute(name, index)).ToArray()
                        : []
                }));
                files = selectedFiles;
            }
            // Only what the model has: no rig with $staticprop, no sequences without $sequence.
            if (options.ContainsKey("--animation-assets") && !asset.StaticProp && !files.ContainsKey(".rrig"))
            {
                var combined = files.ToDictionary(item => item.Key, item => item.Value);
                foreach (var item in EmitApexAnimationSources(name, asset, asset.Clips.Length == 0))
                    combined.Add(item.Key, item.Value);
                files = combined;
            }
            if (emitModel && options.ContainsKey("--collision-proxy") && asset.Collision is not null)
            {
                var withCollision = files.ToDictionary(item => item.Key, item => item.Value);
                withCollision.Add(".collision.smd",
                    Encoding.UTF8.GetBytes(WriteCollisionSmd(asset.Bones, asset.Collision)));
                files = withCollision;
            }
            WriteOutputs(output, Path.ChangeExtension(name, null)!, files);
            return 0;
        }
        catch (Exception error) when (
            error is FormatException or InvalidDataException or IOException or UnauthorizedAccessException
            or ArgumentException or OverflowException or NotSupportedException or InvalidOperationException
            or InsufficientExecutionStackException or System.Text.Json.JsonException)
        {
            // The readers calculate with overflow checks, so an overflow is a number of the input file.
            Console.Error.WriteLine("ReMDL: " + error switch
            {
                OverflowException => "A count or an offset in the input file is out of range. The file is damaged.",
                // The name comes first: a window shows the start of a long line.
                FileNotFoundException { FileName: { Length: > 0 } file } =>
                    $"{Path.GetFileName(file)} is missing. It should be in {Path.GetDirectoryName(file)}.",
                _ => error.Message
            });
            return 1;
        }
        catch (Exception error) when (error is not OutOfMemoryException)
        {
            Console.Error.WriteLine($"ReMDL: unexpected {error.GetType().Name}: {error.Message}");
            return 2;
        }
    }

    // The input of a run with --update, else null.
    private static string? updateSource;

    // What --update runs wrote into a folder, by file name. A file that was changed since is not theirs any more.
    private const string OutputRecordName = "remdl-outputs.json";
    private sealed record OutputRecord(string Schema, SortedDictionary<string, OutputFile> Files);
    private sealed record OutputFile(string Source, string Sha256);

    private static void WriteOutputs(string output, string stem, IReadOnlyDictionary<string, byte[]> files)
    {
        string root = LocalPath(output);
        string folder = root;
        for (int number = 2; !WriteOutputFolder(folder, stem, files); number++)
            folder = $"{Path.TrimEndingDirectorySeparator(root)}_{number}";
    }

    private static SortedDictionary<string, OutputFile> ReadOutputRecord(string folder)
    {
        string path = Path.Combine(folder, OutputRecordName);
        var files = new SortedDictionary<string, OutputFile>(StringComparer.OrdinalIgnoreCase);
        if (!File.Exists(path))
            return files;
        try
        {
            var record = System.Text.Json.JsonSerializer.Deserialize<OutputRecord>(File.ReadAllBytes(path));
            foreach (var (name, file) in record?.Files ?? [])
                if (file is { Source: not null, Sha256: not null } && Path.GetFileName(name) == name)
                    files[name] = file;
        }
        catch (System.Text.Json.JsonException)
        {
            Note($"{path} cannot be read. The files beside it are treated as files of somebody else.");
        }
        return files;
    }

    // False when --update finds a file in the way that no earlier run wrote from the same input. Nothing is changed then.
    private static bool WriteOutputFolder(string outputRoot, string stem, IReadOnlyDictionary<string, byte[]> files)
    {
        if (string.IsNullOrWhiteSpace(stem))
            throw new FormatException("Output file stem is empty.");
        string baseName = Path.GetFullPath(stem.Replace('/', Path.DirectorySeparatorChar), outputRoot);
        string relative = Path.GetRelativePath(outputRoot, baseName);
        if (relative is "." or ".." || Path.IsPathRooted(relative)
            || relative.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal))
            throw new FormatException("Output filename escapes its directory.");
        string folder = Path.GetDirectoryName(baseName)!;
        var parents = new Stack<DirectoryInfo>();
        for (var current = new DirectoryInfo(folder); current is not null; current = current.Parent)
            parents.Push(current);
        foreach (var directory in parents)
        {
            if (!directory.Exists)
                directory.Create();
            if ((directory.Attributes & FileAttributes.ReparsePoint) != 0)
                throw new IOException($"Output directory contains a reparse point: {directory.FullName}");
        }

        string lockKey = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(
            Path.TrimEndingDirectorySeparator(folder).ToUpperInvariant())));
        using var outputLock = new Mutex(false, "ReSourceReMDL-" + lockKey);
        try
        {
            if (!outputLock.WaitOne(0))
                throw new IOException("Another ReMDL process is writing to this directory.");
        }
        catch (AbandonedMutexException)
        {
            // The previous owner exited. The normal collision checks still apply.
        }

        string? source = updateSource;
        string runId = Guid.NewGuid().ToString("N");
        var staged = new Dictionary<string, string>();
        var committed = new List<string>();
        var replaced = new Dictionary<string, string>();
        var outdated = new List<string>();
        bool complete = false;

        void SetAside(string path)
        {
            string aside = $"{path}.{runId}.old";
            File.Move(path, aside);
            replaced.Add(path, aside);
        }

        try
        {
            if (source is not null)
            {
                var record = ReadOutputRecord(folder);
                bool Own(string name) => record.TryGetValue(name, out var file)
                    && Path.GetFullPath(file.Source, folder).Equals(source, StringComparison.OrdinalIgnoreCase)
                    && Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(Path.Combine(folder, name)))) == file.Sha256;
                var names = files.Keys.Select(extension => Path.GetFileName(baseName + extension))
                    .ToHashSet(StringComparer.OrdinalIgnoreCase);
                if (names.Any(name => Directory.Exists(Path.Combine(folder, name))
                    || File.Exists(Path.Combine(folder, name)) && !Own(name)))
                    return false;
                // Files of these types that the model had and has no longer, such as the sequence of a removed clip.
                string prefix = Path.GetFileName(baseName);
                var types = names.Select(Path.GetExtension).ToHashSet(StringComparer.OrdinalIgnoreCase);
                foreach (string name in record.Keys.ToArray())
                    if (!File.Exists(Path.Combine(folder, name)))
                        record.Remove(name);
                    else if (!names.Contains(name) && name.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)
                        && types.Contains(Path.GetExtension(name)) && Own(name))
                    {
                        outdated.Add(Path.Combine(folder, name));
                        record.Remove(name);
                    }
                foreach (var (extension, bytes) in files)
                    record[Path.GetFileName(baseName + extension)] = new(Path.GetRelativePath(folder, source),
                        Convert.ToHexString(SHA256.HashData(bytes)));
                string recordPath = Path.Combine(folder, OutputRecordName);
                string temporary = $"{recordPath}.{runId}.tmp";
                staged.Add(recordPath, temporary);
                File.WriteAllBytes(temporary, System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(
                    new OutputRecord("resource-remdl-outputs-v1", record)));
            }
            foreach (var (extension, bytes) in files)
            {
                string destination = baseName + extension;
                if (source is null && (File.Exists(destination) || Directory.Exists(destination)))
                    throw new IOException($"Output already exists: {destination}");
                string temporary = $"{destination}.{runId}.tmp";
                using var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None);
                staged.Add(destination, temporary);
                stream.Write(bytes);
            }
            // The earlier files stay beside the new ones until all of these are in place.
            foreach (string path in outdated)
                SetAside(path);
            foreach (var (destination, temporary) in staged)
            {
                if (source is not null && File.Exists(destination))
                    SetAside(destination);
                File.Move(temporary, destination);
                committed.Add(destination);
            }
            complete = true;
        }
        catch
        {
            foreach (string destination in committed)
                File.Delete(destination);
            foreach (var (path, aside) in replaced)
                File.Move(aside, path);
            throw;
        }
        finally
        {
            try
            {
                foreach (string temporary in staged.Values)
                    File.Delete(temporary);
                if (complete)
                    foreach (string aside in replaced.Values)
                        File.Delete(aside);
            }
            finally
            {
                outputLock.ReleaseMutex();
            }
        }
        foreach (string destination in committed)
            if (Path.GetFileName(destination) != OutputRecordName)
                Console.WriteLine(destination);
        return true;
    }

    private static IReadOnlyDictionary<string, byte[]> Emit(string target, string name, StudioAsset asset, int jobs,
        bool autoAnimationAssets = true)
    {
        if (target == "tf2")
            return EmitTf(name, asset, jobs > 1);
        if (target == "apex-s3")
            return EmitApex(name, asset, autoAnimationAssets);
        if (jobs == 1)
            return EmitTf(name, asset, false).Concat(EmitApex(name, asset, autoAnimationAssets)).ToDictionary();

        IReadOnlyDictionary<string, byte[]>? tf = null, apex = null;
        SharedCores.Together(() => tf = EmitTf(name, asset, jobs > 2), () => apex = EmitApex(name, asset, autoAnimationAssets));
        return tf!.Concat(apex!).ToDictionary();
    }

    // Characters that need the token grammar: quoting, braces and comments.
    private static readonly System.Buffers.SearchValues<char> TokenSyntax = System.Buffers.SearchValues.Create("\"{}/");

    private static string[] Tokenize(string line)
    {
        // Plain rows (nearly every SMD line) are only whitespace-separated words.
        if (!line.AsSpan().ContainsAny(TokenSyntax))
            return line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
        var result = new List<string>();
        int end = 0;
        foreach (Match match in Tokens.Matches(line))
        {
            end = match.Index + match.Length;
            if (match.Groups[1].Success)
                return result.ToArray();
            if (match.Groups[4].Success)
                result.Add(match.Groups[4].Value == "{" ? OpenBrace : CloseBrace);
            else
                result.Add(match.Groups[2].Success ? match.Groups[2].Value : match.Groups[3].Value);
        }
        // A quote without its pair opens a value that ends with the line. One at the very end closes nothing.
        string rest = line[end..].Trim().TrimStart('"').Trim();
        if (rest is "}" or "{")
            result.Add(rest == "{" ? OpenBrace : CloseBrace);
        else if (rest.Length != 0)
            result.Add(rest);
        return result.ToArray();
    }

    private static Vector3 RotateFromSmd(Vector3 value) => new(-value.Y, value.X, value.Z);

    private static float Number(string value)
    {
        if (value.TrimStart('-', '+').StartsWith("nan", StringComparison.OrdinalIgnoreCase))
        {
            Note("a value is not a number (nan). 0 is used.");
            return 0;
        }
        if (!float.TryParse(value, NumberStyles.Float, CultureInfo.InvariantCulture, out float result)
            || !float.IsFinite(result))
            throw new FormatException($"A number is expected instead of {value}.");
        return result;
    }
}
