using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using System.Text.Json;

internal static class AssetGuid
{
    internal static ulong Parse(string identity)
    {
        if (identity.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
        {
            if (ulong.TryParse(identity.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ulong numeric))
                return numeric;
            throw new InvalidDataException($"Invalid hexadecimal GUID '{identity}'.");
        }

        if (ulong.TryParse(identity.AsSpan(), NumberStyles.None, CultureInfo.InvariantCulture, out ulong value))
            return value;
        return Hash(identity);
    }

    internal static ulong Parse(JsonElement identity) => identity.ValueKind switch
    {
        JsonValueKind.String => Parse(identity.GetString()!),
        JsonValueKind.Number when identity.TryGetUInt64(out ulong number) => number,
        _ => throw new InvalidDataException("A GUID must be a route, a 0x-prefixed string, or an unsigned integer.")
    };

    private static readonly UTF8Encoding Utf8 = new(false, true);

    internal static ulong Hash(string route)
    {
        if (route.Length is 0 or > 1048576 || route.Contains('\0'))
            throw new InvalidDataException("Engine identities require nonempty, terminated text within the route length limit.");
        return HashBytes(Utf8.GetBytes(route.Replace('\\', '/')));
    }

    internal static ulong HashCommandArgument(string text)
    {
        if (text.Length == 0)
            return 0;
        if (!OperatingSystem.IsWindows())
            return Hash(text);

        // The reference CLI receives narrow argv through the Windows CRT.
        // Build maps instead hash the UTF-8 bytes from the JSON parser.
        string normalized = text.Replace('\\', '/');
        int length = WideCharToMultiByte(0, 0, normalized, normalized.Length, null, 0, IntPtr.Zero, IntPtr.Zero);
        if (length <= 0)
            throw new InvalidDataException("Unable to encode the command string in the Windows ANSI code page.");
        byte[] bytes = new byte[length];
        if (WideCharToMultiByte(0, 0, normalized, normalized.Length, bytes, bytes.Length, IntPtr.Zero, IntPtr.Zero) != length)
            throw new InvalidDataException("Unable to encode the command string in the Windows ANSI code page.");
        return HashBytes(bytes);
    }

    [System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode,
        ExactSpelling = true)]
    private static extern int WideCharToMultiByte(uint codePage, uint flags, string characters, int characterCount,
        [System.Runtime.InteropServices.Out] byte[]? bytes, int byteCount, IntPtr defaultCharacter, IntPtr usedDefaultCharacter);

    private static ulong HashBytes(ReadOnlySpan<byte> bytes)
    {
        ulong state = 0;
        Span<byte> tail = stackalloc byte[4];
        int completeBytes = bytes.Length & ~3;
        for (int offset = 0; offset < completeBytes; offset += 4)
        {
            ulong sum = Combine(BinaryPrimitives.ReadUInt32LittleEndian(bytes[offset..]), state);
            state = sum ^ (sum >> 61);
        }
        tail.Clear();
        bytes[completeBytes..].CopyTo(tail);
        return unchecked(Combine(BinaryPrimitives.ReadUInt32LittleEndian(tail), state)
            - 0xAE502812AA7333UL * (ulong)bytes.Length);
    }

    private static ulong Combine(uint word, ulong previous)
    {
        ulong product = unchecked((word & 0xDFDFDFDFU) * 0xFB8C4D96501UL);
        return unchecked(previous * 0x633D5F1UL + (product >> 24));
    }
}

internal sealed class AssetInput(BuildManifest manifest, JsonElement entry)
{
    internal JsonElement Entry { get; } = entry;
    // The parsed companion file, once a step has read it.
    internal JsonElement? Sidecar { get; set; }
    // What the job log says about the asset once it is encoded.
    internal string? Note { get; set; }
    internal string Type => Entry.RequiredString("_type");
    internal string Path => Entry.RequiredString("_path").Replace('\\', '/');
    internal ulong Guid => Entry.TryGetProperty("$guid", out JsonElement guid) ? AssetGuid.Parse(guid) : AssetGuid.Hash(Path);
    internal int Version => manifest.Version;
    internal bool KeepDevOnly => manifest.KeepDevOnly;
    internal bool KeepClientOnly => manifest.KeepClientOnly;
    internal bool KeepServerOnly => manifest.KeepServerOnly;
    // The file that the asset is made from, when it has another name than the asset. The files next to it follow it.
    private string? Source => Entry.OptionalString("$source")?.Replace('\\', '/');
    internal string Resolve(string packageRelativePath)
    {
        string route = packageRelativePath.Replace('\\', '/');
        if (Source is not string source || !Stem(route).Equals(Stem(Path), StringComparison.OrdinalIgnoreCase))
            return manifest.Resolve(route);
        return manifest.Resolve(route == Path ? source : System.IO.Path.ChangeExtension(source, System.IO.Path.GetExtension(route)));
    }
    private static string Stem(string route) => System.IO.Path.ChangeExtension(route, null);
    internal byte[] Read(string packageRelativePath) => File.ReadAllBytes(Resolve(packageRelativePath));
    internal ulong Reference(JsonElement value) => manifest.Reference(value);
    internal ulong Reference(string path) => manifest.Reference(JsonSerializer.SerializeToElement(path));
    internal AssetInput? FindAsset(ulong guid) => manifest.FindAsset(guid);
    // The name of a referenced asset, null when only its GUID is known.
    internal string? ReferenceName(JsonElement value, ulong guid) =>
        manifest.FindAsset(guid)?.Path ?? BuildManifest.ReferencePath(value)?.Replace('\\', '/');
}

internal sealed class BuildManifest
{
    private readonly Dictionary<string, AssetInput> routes = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<ulong, AssetInput> identities = [];
    private readonly List<AssetInput> declared = [];
    private readonly List<AssetInput> planned = [];
    private readonly HashSet<ulong> visited = [];
    private readonly HashSet<ulong> visiting = [];
    private readonly HashSet<ulong> particleTextures = [];

    internal string AssetRoot { get; }
    internal string OutputPath { get; }
    internal string? MandatoryStream { get; }
    internal string? OptionalStream { get; }
    internal int Version { get; }
    internal bool KeepDevOnly { get; }
    internal bool KeepClientOnly { get; }
    internal bool KeepServerOnly { get; }
    internal bool HasDynamicLibrary { get; }
    internal string? StreamCachePath { get; }
    internal string[]? StreamCacheFilter { get; }
    internal int CompressLevel { get; }
    internal int CompressWorkers { get; }
    internal bool ShowDebugInfo { get; }
    internal bool ExpandedUiRegistry { get; }
    internal int ReservedUiEntries { get; }
    internal DateTime? CreatedTime { get; }

    internal BuildManifest(string manifestPath, JsonElement document, string? outputDirectory, JsonElement batch = default,
        List<(int Row, string Message)>? faults = null)
    {
        string basePath = Path.GetDirectoryName(manifestPath)!;
        if (document.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("The build manifest must be a JSON object.");
        JsonElement profile = batch.ValueKind == JsonValueKind.Object ? batch : document;
        Version = profile.IntOr("version", 8);
        if (Version is not (7 or 8))
            throw new InvalidDataException("RPak version 7 or 8 is required.");

        string name = document.OptionalString("name") ?? "new";
        if (name.Length > 120 || name.Any(character => !(char.IsAsciiLetterOrDigit(character) || character is '_' or '-')) ||
            DeviceName(name))
            throw new InvalidDataException("Package names require 1 to 120 ASCII letters, digits, underscores or hyphens, and must be valid Windows filenames.");
        AssetRoot = Path.GetFullPath(document.OptionalString("assetsDir") ?? ".", basePath);
        if (!Directory.Exists(AssetRoot))
            throw new DirectoryNotFoundException($"Asset root does not exist: {AssetRoot}");
        var output = outputDirectory is null
            ? Path.GetFullPath(profile.OptionalString("outputDir") ?? ".", basePath)
            : Path.GetFullPath(outputDirectory);
        OutputPath = Path.Combine(output, name + ".rpak");
        KeepDevOnly = profile.Flag("keepDevOnly");
        ShowDebugInfo = profile.Flag("showDebugInfo");
        KeepClientOnly = profile.Flag("keepClientOnly", true);
        KeepServerOnly = profile.Flag("keepServerOnly", true);
        MandatoryStream = KeepClientOnly ? profile.OptionalString("streamFileMandatory") : null;
        OptionalStream = KeepClientOnly ? profile.OptionalString("streamFileOptional") : null;
        if (KeepClientOnly && profile.OptionalString("streamCache") is string cache)
            StreamCachePath = Path.GetFullPath(cache, basePath);
        if (KeepClientOnly && profile.TryGetProperty("streamCacheFilter", out JsonElement filter))
            StreamCacheFilter = filter.EnumerateArray().Select(route => route.GetString() ??
                throw new InvalidDataException("Stream cache filter entries must be paths.")).ToArray();
        HasDynamicLibrary = document.Flag("hasDynamicLibrary");
        CompressLevel = document.IntOr("compressLevel", 0);
        CompressWorkers = document.IntOr("compressWorkers", 0);
        if (CompressLevel is < -5 or > 22 || CompressWorkers is < 0 or > 256)
            throw new InvalidDataException("Compression level requires -5 through 22 and worker count 0 through 256.");
        ExpandedUiRegistry = document.Flag("requiresAtlasLimitPlugin");
        ReservedUiEntries = document.IntOr("reservedExistingUiEntries", 0);
        CreatedTime = PackageTime.Parse(document, basePath) ?? PackageTime.Parse(profile, basePath);
        if (!document.TryGetProperty("files", out JsonElement entries))
            return;
        if (entries.ValueKind != JsonValueKind.Array)
            throw new InvalidDataException("The files member must be an array.");

        int row = -1;
        foreach (JsonElement entry in entries.EnumerateArray())
        {
            row++;
            try
            {
                Declare(entry);
            }
            catch (InvalidDataException error) when (faults is not null)
            {
                faults.Add((row, error.Message));
            }
        }
        if (faults is null)
            OpenSources();
    }

    private void Declare(JsonElement entry)
    {
        if (entry.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("Each files entry must be an object.");
        var input = new AssetInput(this, entry);
        _ = Resolve(input.Path);
        _ = input.Resolve(input.Path);
        if (input.Type == "anir" && !KeepServerOnly || IsClientAsset(input.Type) && !KeepClientOnly)
            return;
        if (!Supports(input.Type, Version))
            throw new InvalidDataException($"Asset type '{input.Type}' does not support RPak v{Version} ({input.Path}).");
        Add(input);
        declared.Add(input);
    }

    // Windows and antivirus programs check a file the first time it is opened. Encoding opens one file after
    // another and would wait for each check, so all sources and their companions are opened on every core first.
    private void OpenSources()
    {
        var folders = declared.Select(input => input.Resolve(input.Path)).GroupBy(path => Path.GetDirectoryName(path)!,
            path => Path.GetFileNameWithoutExtension(path), StringComparer.OrdinalIgnoreCase);
        var sources = new System.Collections.Concurrent.ConcurrentBag<string>();
        SharedCores.ForEach(folders, folder =>
        {
            var stems = folder.ToHashSet(StringComparer.OrdinalIgnoreCase);
            if (Directory.Exists(folder.Key))
                foreach (string file in Directory.EnumerateFiles(folder.Key))
                    if (stems.Contains(Path.GetFileNameWithoutExtension(file)))
                        sources.Add(file);
        });
        SharedCores.ForEach(sources, file =>
        {
            try
            {
                using var source = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1);
                source.ReadByte();
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            {
                // The encoder reports a source that it needs and cannot read.
            }
        });
    }

    private static bool DeviceName(string name) =>
        new[] { "CON", "PRN", "AUX", "NUL" }.Contains(name, StringComparer.OrdinalIgnoreCase) ||
        (name.Length == 4 && (name.StartsWith("COM", StringComparison.OrdinalIgnoreCase) ||
            name.StartsWith("LPT", StringComparison.OrdinalIgnoreCase)) && name[3] is >= '1' and <= '9');

    private static bool IsClientAsset(string type) =>
        type is "txtr" or "matl" or "shdr" or "shds" or "txan" or "uimg" or "font" or "rlcd" or "mt4a" or "ui";

    internal static bool Supports(string type, int version) => type switch
    {
        "nativeGraph" => version == 8,
        "ui" => version == 7,
        "mdl_" or "arig" or "aseq" or "txan" or "txls" or "mt4a" or "stlt" or "stgs" or "wrap" or "subt" => version == 8,
        "txtr" or "matl" or "shdr" or "shds" or "uimg" or "font" or "dtbl" or "rlcd" or "Ptch" or "anir" or "hsys" or "rson" => true,
        _ => false
    };

    internal AssetInput? FindAsset(ulong guid) => identities.GetValueOrDefault(guid);

    internal string Resolve(string route)
    {
        string normalized = route.Replace('\\', '/');
        if (normalized.Split('/').Any(piece => piece is "" or "." or ".." || piece.Contains(':') ||
            piece.Any(character => character < 32 || character is '<' or '>' or '"' or '|' or '?' or '*') ||
            piece.EndsWith(' ') || piece.EndsWith('.') || DeviceName(piece.Split('.')[0])))
            throw new InvalidDataException($"Invalid asset-root-relative path '{route}'.");
        return Path.GetFullPath(normalized, AssetRoot);
    }

    internal ulong Reference(JsonElement argument)
    {
        if (argument.ValueKind == JsonValueKind.Object)
        {
            if (TryIdentity(argument, out JsonElement guid))
                return AssetGuid.Parse(guid);
            return Reference(JsonSerializer.SerializeToElement(ReferencePath(argument) ??
                throw new InvalidDataException("A reference object requires a path or GUID.")));
        }
        if (argument.ValueKind == JsonValueKind.String &&
            routes.TryGetValue(argument.GetString()!.Replace('\\', '/'), out AssetInput? existing))
            return existing.Guid;
        return AssetGuid.Parse(argument);
    }

    private static bool TryIdentity(JsonElement entry, out JsonElement guid) =>
        entry.TryGetProperty("$guid", out guid) || entry.TryGetProperty("guid", out guid) || entry.TryGetProperty("_guid", out guid);

    internal static string? ReferencePath(JsonElement reference) => reference.ValueKind switch
    {
        JsonValueKind.String when !NumericRoute(reference.GetString()!) => reference.GetString(),
        JsonValueKind.Object => reference.OptionalString("_path") ?? reference.OptionalString("path") ?? reference.OptionalString("$path"),
        _ => null
    };

    private static bool NumericRoute(string value) =>
        value.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ||
        ulong.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out _);

    private void Add(AssetInput input)
    {
        if (input.Guid == 0)
            throw new InvalidDataException($"Asset '{input.Path}' cannot use GUID zero.");
        if (!routes.TryAdd(input.Path, input))
            throw new InvalidDataException($"Duplicate asset route '{input.Path}'.");
        if (!identities.TryAdd(input.Guid, input))
            throw new InvalidDataException($"Assets '{identities[input.Guid].Path}' and '{input.Path}' share GUID 0x{input.Guid:X16}.");
    }

    private AssetInput? Link(JsonElement reference, string type, string extension, bool required = false)
    {
        string? route = ReferencePath(reference)?.Replace('\\', '/');
        if (route is null)
        {
            ulong guid = Reference(reference);
            if (identities.TryGetValue(guid, out AssetInput? entry) && entry.Type == type)
                return entry;
            if (required)
                throw new InvalidDataException($"Missing local {type} reference 0x{guid:X16}.");
            return null;
        }
        if (routes.TryGetValue(route, out AssetInput? known))
        {
            if (known.Type != type || (reference.ValueKind == JsonValueKind.Object && TryIdentity(reference, out _) &&
                Reference(reference) != known.Guid))
                throw new InvalidDataException($"Conflicting {type} reference for '{route}'.");
            return known;
        }

        if (!File.Exists(Resolve(Path.ChangeExtension(route, extension))))
        {
            if (required)
                throw new InvalidDataException($"Missing {type} source for '{route}'.");
            return null;
        }

        var fields = new Dictionary<string, object> { ["_type"] = type, ["_path"] = route };
        if (reference.ValueKind == JsonValueKind.Object && TryIdentity(reference, out JsonElement overrideGuid))
            fields["$guid"] = overrideGuid;
        var implicitAsset = new AssetInput(this, JsonSerializer.SerializeToElement(fields));
        Add(implicitAsset);
        return implicitAsset;
    }

    private void LinkList(AssetInput input, string field, string type, string extension)
    {
        if (!input.Entry.TryGetProperty(field, out JsonElement list))
            return;
        if (list.ValueKind != JsonValueKind.Array)
            throw new InvalidDataException($"'{field}' in '{input.Path}' must be an array.");
        foreach (JsonElement entry in list.EnumerateArray())
        {
            AssetInput? child = Link(entry, type, extension, required: ReferencePath(entry) is not null);
            if (child is not null)
                Visit(child);
        }
    }

    private void Visit(AssetInput input)
    {
        if (visited.Contains(input.Guid))
            return;
        if (!visiting.Add(input.Guid))
            throw new InvalidDataException($"Circular build dependency at '{input.Path}'.");
        switch (input.Type)
        {
            case "mdl_":
                LinkList(input, "$sequences", "aseq", ".rseq");
                break;
            case "arig":
                LinkList(input, "$sequences", "aseq", ".rseq");
                break;
            case "font":
                // Only the reference is written: an atlas named by GUID alone may be in another package.
                JsonElement fontAtlas = input.Entry.GetProperty("atlas");
                if (Link(fontAtlas, "txtr", ".dds", required: ReferencePath(fontAtlas) is not null) is AssetInput atlas)
                    Visit(atlas);
                break;
            case "uimg":
                Visit(Link(input.Entry.GetProperty("atlas"), "txtr", ".dds", true)!);
                break;
            case "matl":
                bool particle = RenderAssets.IsParticleMaterial(input);
                foreach (var dependency in RenderAssets.MaterialDependencies(input))
                {
                    var reference = dependency.Reference;
                    if (reference.ValueKind is JsonValueKind.Null or JsonValueKind.Undefined ||
                        (reference.ValueKind == JsonValueKind.String && string.IsNullOrEmpty(reference.GetString())))
                        continue;
                    AssetInput? asset = Link(reference, dependency.Type, dependency.Extension);
                    if (asset is null)
                        continue;
                    if (particle && asset.Type == "txtr")
                        particleTextures.Add(asset.Guid);
                    Visit(asset);
                }
                break;
        }
        visiting.Remove(input.Guid);
        visited.Add(input.Guid);
        planned.Add(input);
    }

    internal IReadOnlyList<AssetInput> Plan()
    {
        // Planning and encoding both need the material files: every core reads them once.
        SharedCores.ForEach(declared.Where(input => input.Type == "matl"), RenderAssets.PrepareMaterial);
        // An explicitly declared stage owns its GUID before embedded MSW stages are visited.
        foreach (AssetInput input in declared.OrderBy(input => input.Type == "shdr" ? 0 : 1))
            Visit(input);
        return planned;
    }

    internal bool IsUiAtlasTexture(ulong guid) => declared.Any(input =>
        input.Type == "uimg" && Reference(input.Entry.GetProperty("atlas")) == guid);

    // A streamed mip can arrive after its short particle is gone, so these stay whole like nearly all of stock Season 3.
    internal bool IsParticleTexture(ulong guid) => particleTextures.Contains(guid);

    internal AssetInput AtlasTexture(JsonElement reference) => Link(reference, "txtr", ".dds", true)!;
}

internal static class JsonFields
{
    internal static string RequiredString(this JsonElement value, string key) =>
        value.OptionalString(key) ?? throw new InvalidDataException($"Missing '{key}'.");

    internal static string? OptionalString(this JsonElement value, string key)
    {
        if (!value.TryGetProperty(key, out JsonElement field))
            return null;
        if (field.ValueKind != JsonValueKind.String || string.IsNullOrWhiteSpace(field.GetString()))
            throw new InvalidDataException($"'{key}' requires a nonempty string.");
        return field.GetString();
    }

    internal static bool Flag(this JsonElement value, string key, bool fallback = false)
    {
        if (!value.TryGetProperty(key, out JsonElement field))
            return fallback;
        if (field.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            throw new InvalidDataException($"'{key}' requires a boolean.");
        return field.GetBoolean();
    }

    internal static int IntOr(this JsonElement value, string key, int fallback)
    {
        if (!value.TryGetProperty(key, out JsonElement field))
            return fallback;
        if (field.ValueKind != JsonValueKind.Number || !field.TryGetInt32(out int number))
            throw new InvalidDataException($"'{key}' requires an integer.");
        return number;
    }
}
