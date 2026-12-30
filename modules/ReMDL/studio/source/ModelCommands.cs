using System.Globalization;
using System.Text;
using System.Text.Json;

static partial class StudioCompiler
{
    private sealed record SkinInput(string[][] Families, string?[]? FamilyNames = null);
    private sealed record MaterialInput(string Name, string? Guid, byte? Type);
    private sealed record MaterialFile(
        string[]? Paths, Dictionary<string, string>? Renames, MaterialInput[]? Materials);

    private static readonly JsonSerializerOptions AuthoringJson = new()
    {
        PropertyNameCaseInsensitive = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true
    };

    private static void InspectModelMetadata(string input, string? vgPath)
    {
        var (model, version, bones, staticProp) = ReadModel(input);
        if (vgPath is not null && version == 53)
            throw new FormatException("--vg applies only to Apex RMDL.");
        StudioBodyGroup[] bodies = model.I32(0xec) == 0 ? [] : version == 53
            ? DecodeTfBodyGroups(model, bones)
            : DecodeApexBodyGroups(
                model, ModelInput.Open(LocalPath(vgPath ?? Path.ChangeExtension(input, ".vg"))), bones);
        var report = new
        {
            Version = version,
            StaticProp = staticProp,
            BoneCount = bones.Length,
            BodyGroups = bodies.Select(body => new
            {
                body.Name,
                Options = body.Options.Select(option => new
                {
                    option.Name,
                    Blank = option.Corners.Length == 0,
                    Triangles = option.Corners.Length / 3,
                    Materials = option.Corners.Select(corner => corner.Material)
                        .Distinct(StringComparer.OrdinalIgnoreCase)
                })
            }),
            SkinGroup = model.I32(0xd0) == 0 ? null
                : version == 53 ? DecodeTfSkinGroup(model) : DecodeApexSkinGroup(model),
            MaterialPaths = version == 53 ? DecodeTfMaterialPaths(model) : DecodeApexMaterialPaths(model),
            MaterialMetadata = version == 54 && model.I32(0xd0) != 0
                ? DecodeApexMaterialInfo(model)?.Select(material => new
                {
                    material.Name,
                    Guid = material.Guid is ulong value ? $"0x{value:x16}" : null,
                    material.Type
                })
                : null,
            CollisionBytes = model.I32(version == 53 ? 0x1c8 : 0x1dc),
            HasEmbeddedBvh = version == 54 && model.I32(0x214) != 0
        };
        Console.WriteLine(JsonSerializer.Serialize(report, AuthoringJson));
    }

    private static void GenerateBodyGroupQci(string input, string output, string name, string[] options)
    {
        if (!IsModelSource(input))
            throw new FormatException("Bodygroup creation expects an SMD or DMX render mesh.");
        var text = new StringBuilder($"$bodygroup \"{name}\" {{\n");
        foreach (string source in new[] { input }.Concat(options))
        {
            if (source.Equals("blank", StringComparison.OrdinalIgnoreCase))
            {
                text.Append("  blank\n");
                continue;
            }
            string path = LocalPath(source);
            ReadMeshSmd(path, 1);
            string reference = Path.GetRelativePath(LocalPath(output), path).Replace('\\', '/');
            if (reference.Any(ch => ch is '"' or '\r' or '\n'))
                throw new FormatException("The bodygroup path cannot be quoted in QC.");
            text.Append($"  studio \"{reference}\"\n");
        }
        WriteModelQci(output, name, text.Append("}\n").ToString());
    }

    private static void GenerateTextureGroupQci(string input, string output, string name)
    {
        var skin = JsonSerializer.Deserialize<SkinInput>(ReadAuthoringJson(input), AuthoringJson)
            ?? throw new FormatException("Expected an object with skin families.");
        if (skin.Families is null || skin.Families.Any(family => family is null || family.Any(name => name is null)))
            throw new FormatException("A texturegroup JSON document needs a families array.");
        var tokens = new List<string> { "$texturegroup", name };
        foreach (string[] row in skin.Families)
        {
            tokens.Add(OpenBrace);
            tokens.AddRange(row);
            tokens.Add(CloseBrace);
        }
        var group = (ParseTextureGroup(tokens.ToArray())
            ?? throw new FormatException("A texture group needs at least 1 material.")) with { FamilyNames = skin.FamilyNames };
        if (group.FamilyNames is { } labels && (labels.Length != group.Families.Length || labels[0] is not null))
            throw new FormatException("familyNames must align with families, with null at index zero.");
        var text = new StringBuilder();
        AppendMaterialQc(text, group, null, null);
        WriteModelQci(output, name, text.ToString());
    }

    private static void GenerateMaterialsQci(string input, string output, string name)
    {
        var source = JsonSerializer.Deserialize<MaterialFile>(ReadAuthoringJson(input), AuthoringJson)
            ?? throw new FormatException("Expected a material-reference JSON object.");
        // Reference counts are enforced once, by the compiler that consumes the QCI (per target format).
        if (source.Paths?.Any(path => path is null) == true
            || source.Materials?.Any(material => material?.Name is null) == true
            || source.Renames?.Values.Any(name => name is null) == true)
            throw new FormatException("Material manifest entries need names and paths.");
        var entries = (source.Materials ?? []).Select(material => ParseMaterialOverride(
            ["$material", material.Name, material.Guid ?? "-",
             material.Type?.ToString(CultureInfo.InvariantCulture) ?? "-"])).ToArray();
        var text = new StringBuilder();
        AppendMaterialQc(text, null, source.Paths?.Select(NormalizeMaterialPath).ToArray(), entries);
        foreach (var (from, to) in source.Renames ?? [])
            text.Append($"$renamematerial \"{NormalizeMaterial(from)}\" \"{NormalizeMaterial(to)}\"\n");
        WriteModelQci(output, name, text.ToString());
    }

    private static string ReadAuthoringJson(string input)
    {
        if (!Path.GetExtension(input).Equals(".json", StringComparison.OrdinalIgnoreCase))
            throw new FormatException("Expected an authoring JSON input.");
        return string.Join('\n', ReadText(input));
    }

    private static void WriteModelQci(string output, string name, string text)
    {
        ValidateModelName(name + ".mdl");
        if (name.Contains('/') || name.Contains('\\'))
            throw new FormatException("--name needs a filename stem without directories.");
        WriteOutputs(output, name, new Dictionary<string, byte[]> { [".qci"] = Encoding.UTF8.GetBytes(text) });
    }
}
