using System.Globalization;
using System.Text.Json;

internal static class Program
{
    // Repack a complete, non-streaming source asset without changing its ABI.
    private static void NativeGraph(AssetInput input, PakBuilder builder)
    {
        var g = input.Entry.GetProperty("nativeGraph");
        var type = g.RequiredString("type");
        var blocks = g.GetProperty("blocks").EnumerateArray().ToArray();
        var pages = new ushort[blocks.Length];
        for (int i = 0; i < blocks.Length; i++)
        {
            var b = blocks[i];
            pages[i] = builder.AddPage(b.GetProperty("data").GetBytesFromBase64(),
                b.GetProperty("flags").GetUInt32(), b.GetProperty("alignment").GetUInt32());
        }
        PakPtr Address(JsonElement item) => new(pages[item[0].GetInt32()], item[1].GetUInt32());
        foreach (var link in g.GetProperty("links").EnumerateArray())
            builder.Relocate(Address(link[0]), Address(link[1]));
        foreach (var field in g.GetProperty("references").EnumerateArray())
            builder.Reference(Address(field[0]), AssetGuid.Parse(field[1]));
        var cpu = g.GetProperty("cpu");
        builder.AddAsset(input.Guid, type, g.GetProperty("version").GetUInt32(),
            Address(g.GetProperty("header")), g.GetProperty("size").GetUInt32(),
            cpu.ValueKind == JsonValueKind.Null ? null : Address(cpu));
    }

    internal const string Version = "0.3.0";
    private static readonly JsonDocumentOptions JsonOptions = new()
    {
        AllowTrailingCommas = true,
        CommentHandling = JsonCommentHandling.Skip
    };

    private static int Main(string[] args)
    {
        try
        {
            if (args is ["--version"])
                Console.WriteLine($"RePackage {Version}");
            else if (args.Length == 0 || args is ["--help" or "-h"])
                PrintHelp();
            else if (args[0] is "-pakguid" or "-uimghash")
                PrintIdentity(args);
            else if (args[0] == "-created")
                CreatedTime(args);
            else if (args[0] == "-sort-clips")
                return SortClips(args) ? 0 : 1;
            else if (args[0] == "-bind-physics")
                BindPhysics(args);
            else if (args[0] == "-assets")
            {
                using var package = new FinishedPackage(args[1]);
                package.Describe(Console.Out);
            }
            else if (args[0] == "-edit")
                EditPackage(args);
            else if (args[0] == "-name-skins")
                return NameSkins(args) ? 0 : 1;
            else if (args[0] == "-identities")
                Identities(args);
            else if (args[0] == "-recover")
                Recover(args);
            else if (args[0] is "-compress" or "-decompress")
                Compress(args);
            else
                Build(args);
            return 0;
        }
        catch (Exception error)
        {
            if (!IsInputError(error.InnerException ?? error))
                Console.Error.WriteLine(error); // The last line is what the user reads.
            Console.Error.WriteLine($"RePackage: {error.Message}");
            return 1;
        }
    }

    private static void PrintHelp()
    {
        Console.WriteLine($"RePackage {Version} — RPak v7 and v8 asset packer");
        Console.WriteLine("RePackage.exe BUILD.json [--output DIRECTORY] [--check]");
        Console.WriteLine("RePackage.exe STARPAK_DIRECTORY");
        Console.WriteLine("RePackage.exe -pakguid STRING | -uimghash STRING");
        Console.WriteLine("RePackage.exe -compress PACKAGE [LEVEL [WORKERS]]");
        Console.WriteLine("RePackage.exe -decompress PACKAGE");
        Console.WriteLine("RePackage.exe -created PACKAGE [now | TIME]");
        Console.WriteLine("RePackage.exe -identities BUILD.json");
        Console.WriteLine("RePackage.exe -recover DIRECTORY");
        Console.WriteLine("RePackage.exe -sort-clips PACKAGE [--output FILE] [--names PACKAGE]...");
        Console.WriteLine("RePackage.exe -bind-physics PACKAGE PHY... --output FILE");
        Console.WriteLine("RePackage.exe -assets PACKAGE");
        Console.WriteLine("RePackage.exe -edit PACKAGE [--put PACKAGE [GUID[=GUID]]...]... [--take GUID...] [--streams COUNT] --output FILE | @ARGUMENTS");
        Console.WriteLine("RePackage.exe -name-skins PACKAGE [--output FILE]");
        Console.WriteLine("RePackage.exe --version");
    }

    private static void PrintIdentity(string[] args)
    {
        if (args.Length != 2)
            throw new ArgumentException($"{args[0]} requires one text argument.");
        ulong guid = AssetGuid.HashCommandArgument(args[1]);
        if (args[0] == "-pakguid")
            Console.WriteLine($"0x{guid:X}");
        else
            Console.WriteLine($"0x{(uint)(guid ^ (guid >> 32)):X}");
    }

    // The entries a build refuses because of their type, path or GUID, all at once: [{"row": 1, "message": "..."}]. Reads no asset.
    private static void Identities(string[] args)
    {
        if (args.Length != 2)
            throw new ArgumentException("-identities requires a build manifest path.");
        string path = Path.GetFullPath(args[1]);
        using var document = ReadDocument(path);
        var faults = new List<(int Row, string Message)>();
        _ = new BuildManifest(path, document.RootElement, null, faults: faults);
        using var output = Console.OpenStandardOutput();
        using var writer = new Utf8JsonWriter(output);
        writer.WriteStartArray();
        foreach (var (row, message) in faults)
        {
            writer.WriteStartObject();
            writer.WriteNumber("row", row);
            writer.WriteString("message", message);
            writer.WriteEndObject();
        }
        writer.WriteEndArray();
    }

    // For the caller that stopped a build. The next build in the folder does the same.
    private static void Recover(string[] args)
    {
        if (args.Length != 2)
            throw new ArgumentException("-recover requires the output directory of the build that was stopped.");
        if (Directory.Exists(args[1]))
            BatchOutput.Recover(Path.GetFullPath(args[1]));
    }

    private static void CreatedTime(string[] args)
    {
        if (args.Length is < 2 or > 3)
            throw new ArgumentException("-created requires a package pathname and an optional time.");
        if (args.Length == 3)
            PackageTime.Write(args[1], PackageTime.Parse(args[2]));
        DateTime time = PackageTime.Read(args[1]);
        Console.WriteLine($"{time.ToString("O", CultureInfo.InvariantCulture)} {time.ToFileTimeUtc()}");
    }

    // Without --output it only checks. False: a list is out of order and nothing was written.
    private static bool SortClips(string[] args)
    {
        string? package = null, output = null;
        var names = new List<string>();
        for (int index = 1; index < args.Length; index++)
        {
            if (args[index] == "--output" && output is null && index + 1 < args.Length)
                output = args[++index];
            else if (args[index] == "--names" && index + 1 < args.Length)
                names.Add(args[++index]);
            else if (!args[index].StartsWith('-') && package is null)
                package = args[index];
            else
                throw new ArgumentException($"Unexpected argument '{args[index]}'. Use --help for usage.");
        }
        if (package is null)
            throw new ArgumentException("-sort-clips requires a package pathname.");
        return PackageClips.Sort(package, output, names, Console.Out) || output is not null;
    }

    private static void BindPhysics(string[] args)
    {
        string? output = null;
        var files = new List<string>();
        for (int index = 1; index < args.Length; index++)
        {
            if (args[index] == "--output" && output is null && index + 1 < args.Length)
                output = args[++index];
            else if (!args[index].StartsWith('-'))
                files.Add(args[index]);
            else
                throw new ArgumentException($"Unexpected argument '{args[index]}'. Use --help for usage.");
        }
        if (files.Count < 2 || output is null)
            throw new ArgumentException("-bind-physics requires a package, its PHY files and --output.");
        PackagePhysics.Bind(files[0], files.Skip(1).ToArray(), output, Console.Out);
    }

    // --put without a GUID puts in every asset of that package. GUID=GUID: the asset gets the second GUID.
    // @FILE stands for the lines of a file: a command line has no room for thousands of GUIDs.
    private static void EditPackage(string[] args)
    {
        static ulong Guid(string text) => text.StartsWith("0x", StringComparison.OrdinalIgnoreCase) &&
            ulong.TryParse(text.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ulong guid)
            ? guid : throw new ArgumentException($"'{text}' is not a GUID. Write it as 0x and 16 digits.");
        var puts = new List<(string Package, List<string> Guids)>();
        var takes = new List<ulong>();
        string? output = null;
        int streams = 4;
        args = args.SelectMany(text => text.StartsWith('@') ? File.ReadAllLines(text[1..]) : [text]).ToArray();
        if (args.Length < 2)
            throw new ArgumentException("-edit requires a package.");
        for (int index = 2; index < args.Length;)
        {
            string option = args[index++];
            var values = new List<string>();
            for (; index < args.Length && !args[index].StartsWith("--", StringComparison.Ordinal); ++index)
                values.Add(args[index]);
            if (option == "--put" && values.Count > 0)
                puts.Add((values[0], values[1..]));
            else if (option == "--take" && values.Count > 0)
                takes.AddRange(values.Select(Guid));
            else if (option == "--output" && values.Count == 1)
                output = values[0];
            else if (option == "--streams" && values.Count == 1)
                streams = int.Parse(values[0], CultureInfo.InvariantCulture);
            else
                throw new ArgumentException($"Unexpected argument '{option}'. Use --help for usage.");
        }
        if (output is null)
            throw new ArgumentException("-edit requires --output.");
        using var package = new FinishedPackage(args[1]);
        var sources = new List<FinishedPackage>();
        try
        {
            var incoming = new List<FinishedPackage.Incoming>();
            foreach (var put in puts)
            {
                var source = new FinishedPackage(put.Package);
                sources.Add(source);
                if (put.Guids.Count == 0)
                    incoming.AddRange(source.Assets.Select(asset => new FinishedPackage.Incoming(source, asset.Guid, asset.Guid)));
                foreach (string pair in put.Guids)
                {
                    string[] sides = pair.Split('=', 2);
                    incoming.Add(new(source, Guid(sides[0]), Guid(sides[^1])));
                }
            }
            package.Change(output, incoming, takes, streams);
            Console.WriteLine(Path.GetFullPath(output));
        }
        finally
        {
            sources.ForEach(source => source.Dispose());
        }
    }

    // Without --output it only checks. False: a model has skins without names and nothing was written.
    private static bool NameSkins(string[] args)
    {
        if (args.Length != 2 && (args.Length != 4 || args[2] != "--output"))
            throw new ArgumentException("-name-skins requires a package pathname and can have --output.");
        return PackageSkins.Name(args[1], args.Length == 4 ? args[3] : null, Console.Out);
    }

    private static void Compress(string[] args)
    {
        bool encode = args[0] == "-compress";
        if (args.Length < 2 || args.Length > (encode ? 4 : 2))
            throw new ArgumentException($"{args[0]} requires a package pathname.");
        int level = args.Length > 2 ? int.Parse(args[2], CultureInfo.InvariantCulture) : 6;
        int workers = args.Length > 3 ? int.Parse(args[3], CultureInfo.InvariantCulture) : 0;
        PakCompression.Rewrite(args[1], encode, level, workers);
        Console.WriteLine(Path.GetFullPath(args[1]));
    }

    private static void Build(string[] args)
    {
        string? manifestPath = null;
        string? outputDirectory = null;
        bool check = false;
        for (int index = 0; index < args.Length; index++)
        {
            string argument = args[index];
            switch (argument)
            {
                case "--check" when !check:
                    check = true;
                    break;
                case "--output" or "-o" when outputDirectory is null && index + 1 < args.Length:
                    outputDirectory = args[++index];
                    break;
                default:
                    if (argument.StartsWith('-') || manifestPath is not null)
                        throw new ArgumentException($"Unexpected argument '{argument}'. Use --help for usage.");
                    manifestPath = Path.GetFullPath(argument);
                    break;
            }
        }
        if (manifestPath is null)
            throw new ArgumentException("Supply a build manifest path.");
        if (Directory.Exists(manifestPath))
        {
            if (check || outputDirectory is not null)
                throw new ArgumentException("Directory mode takes only a STARPAK directory.");
            Console.WriteLine(StarMap.BuildDirectory(manifestPath));
            return;
        }

        using var document = ReadDocument(manifestPath);
        var root = document.RootElement;
        if (root.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("The build manifest must be a JSON object.");
        var jobs = new List<(BuildManifest Manifest, PakBuilder Builder)>();
        bool batch = root.TryGetProperty("paks", out var members);
        if (batch)
        {
            string folder = Path.GetDirectoryName(manifestPath)!;
            int count = members.GetArrayLength();
            if (count < 1)
                throw new InvalidDataException("The paks list is empty.");
            foreach (JsonElement listed in members.EnumerateArray())
            {
                string child = Path.GetFullPath(listed.GetString()!, folder);
                using var definition = ReadDocument(child);
                var manifest = new BuildManifest(manifestPath, definition.RootElement, outputDirectory, root);
                jobs.Add((manifest, Encode(manifest)));
            }
        }
        else
        {
            var manifest = new BuildManifest(manifestPath, root, outputDirectory);
            jobs.Add((manifest, Encode(manifest)));
        }

        if (jobs.Select(job => job.Manifest.OutputPath).Distinct(StringComparer.OrdinalIgnoreCase).Count() != jobs.Count)
            throw new InvalidDataException("The build lists more than one package with the same output path.");
        if (batch && check)
        {
            string[] streamNames = jobs.SelectMany(job => job.Builder.PotentialArchiveNames(job.Manifest.MandatoryStream, job.Manifest.OptionalStream)).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
            foreach (var job in jobs)
                job.Builder.ExcludedCacheArchiveNames = streamNames;
        }
        if (check)
        {
            foreach (var job in jobs)
                job.Builder.Validate(job.Manifest.OutputPath, job.Manifest.MandatoryStream, job.Manifest.OptionalStream);
            Console.WriteLine($"Validated {jobs.Count} package(s).");
            return;
        }

        var first = jobs[0];
        IReadOnlyList<string> outputs = [];
        JobLog.Item("write package", 0, 0, string.Join(", ", jobs.Select(job => Path.GetFileName(job.Manifest.OutputPath))), () =>
            outputs = BatchOutput.Write(Path.GetDirectoryName(first.Manifest.OutputPath)!, jobs),
            () => string.Join(", ", outputs.Select(file => $"{Path.GetFileName(file)} {new FileInfo(file).Length} bytes")));
        foreach (string file in outputs)
            Console.WriteLine(file);
    }

    private static JsonDocument ReadDocument(string path) => JsonDocument.Parse(File.ReadAllText(path), JsonOptions);

    private static PakBuilder Encode(BuildManifest manifest)
    {
        IReadOnlyList<AssetInput> inputs = [];
        JobLog.Timed("read the list of " + Path.GetFileName(manifest.OutputPath), () => inputs = manifest.Plan());
        if (manifest.ShowDebugInfo)
            Console.WriteLine($"RPak v{manifest.Version} | {manifest.OutputPath} | {inputs.Count} source entries");
        // The code of a Titanfall 2 RUI is in a DLL with the name of the pack. The game looks for it when the pack says so.
        bool hasUi = inputs.Any(input => input.Type == "ui");
        string library = Path.ChangeExtension(manifest.OutputPath, ".dll");
        if (hasUi && !File.Exists(library))
            Console.WriteLine($"note: The game needs {Path.GetFileName(library)} beside this pack. It has the code of the ui assets");
        var builder = new PakBuilder(manifest.Version)
        {
            HasDynamicLibrary = manifest.HasDynamicLibrary || hasUi,
            StreamCache = manifest.StreamCachePath is string cache
                ? StarMap.Load(cache, manifest.StreamCacheFilter) : null
        };
        if (manifest.CreatedTime is DateTime created)
            builder.TimestampUtc = created;
        JobLog.Step($"pack {Path.GetFileName(manifest.OutputPath)}", inputs.Count);
        int started = 0;
        void Logged(AssetInput input, PakBuilder part) =>
            JobLog.Item(input.Type, Interlocked.Increment(ref started), inputs.Count, input.Path, () => EncodeAsset(input, manifest, part), () => input.Note);
        var parts = new (PakBuilder? Builder, Exception? Error)[inputs.Count];
        JobLog.Timed("encode " + Path.GetFileName(manifest.OutputPath), () => SharedCores.For(inputs.Count, index =>
        {
            if (DependsOnPackage(inputs[index].Type))
                return;
            var part = new PakBuilder(manifest.Version);
            try
            {
                Logged(inputs[index], part);
                parts[index] = (part, null);
            }
            catch (Exception error)
            {
                parts[index] = (null, error);
            }
        }));
        for (int index = 0; index < inputs.Count; index++)
        {
            AssetInput input = inputs[index];
            if (manifest.ShowDebugInfo)
                Console.WriteLine($"  {input.Type} 0x{input.Guid:X16} {input.Path}");
            if (builder.HasAsset(input.Guid))
            {
                JobLog.Info($"{input.Type} 0x{input.Guid:X16} \"{input.Path}\" has the identifier of an earlier asset, which stays");
                continue;
            }
            var (part, failure) = parts[index];
            parts[index] = default;
            if (failure is not null)
                System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(failure);
            if (part is null)
            {
                Logged(input, builder);
                continue;
            }
            try
            {
                builder.Append(part);
            }
            catch (Exception error) when (IsInputError(error))
            {
                throw new InvalidDataException($"'{input.Path}' ({input.Type}): {error.Message}", error);
            }
        }
        return builder;
    }

    // These encoders ask the package which assets it already holds, so they run in order on the package itself.
    // Every other asset depends on its own sources only and is encoded on any core.
    private static bool DependsOnPackage(string type) => type is "shds" or "stlt" or "stgs";

    private static void EncodeAsset(AssetInput input, BuildManifest manifest, PakBuilder builder)
    {
        try
        {
            switch (input.Type)
            {
                case "nativeGraph":
                    NativeGraph(input, builder);
                    break;
                case "mdl_" or "arig" or "aseq":
                    Geometry.Encode(input, builder);
                    break;
                case "txtr":
                    RenderAssets.EncodeTexture(input, builder,
                        manifest.IsUiAtlasTexture(input.Guid), manifest.IsParticleTexture(input.Guid));
                    break;
                case "matl" or "shdr" or "shds":
                    RenderAssets.Encode(input, builder);
                    break;
                case "font":
                    FontAssets.Encode(input, manifest, builder);
                    break;
                case "dtbl":
                    DataTable.Encode(input, builder);
                    break;
                case "txls" or "rlcd" or "Ptch" or "mt4a":
                    CompanionAssets.Encode(input, builder);
                    break;
                case "wrap" or "hsys" or "subt":
                    EngineAssets.Encode(input, builder);
                    break;
                case "rson":
                    RsonAssets.Encode(input, builder);
                    break;
                case "stlt" or "stgs":
                    SettingsAssets.Encode(input, builder);
                    break;
                case "anir" or "ui":
                    LegacyAssets.Encode(input, builder);
                    break;
                default:
                    AtlasAssets.Encode(input, manifest, builder);
                    break;
            }
        }
        catch (Exception error) when (error is not OutOfMemoryException)
        {
            throw new InvalidDataException($"'{input.Path}' ({input.Type}): {error.Message}", error);
        }
    }

    private static bool IsInputError(Exception error) => error is IOException or InvalidDataException
        or UnauthorizedAccessException or JsonException or ArgumentException or FormatException or OverflowException
        or InvalidOperationException or NotSupportedException or KeyNotFoundException or AggregateException
        or Microsoft.VisualBasic.FileIO.MalformedLineException;
}
