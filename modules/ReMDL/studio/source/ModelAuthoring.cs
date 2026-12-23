using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

sealed record StudioBodyOption(string Name, Corner[] Corners);
sealed record StudioBodyGroup(string Name, StudioBodyOption[] Options);
sealed record StudioSkinGroup(string Name, string[][] Families, string?[]? FamilyNames = null);
sealed record StudioMaterialInfo(string Name, ulong? Guid = null, byte? Type = null);

static partial class StudioCompiler
{
    private static string AuthoringFileStem(string value)
    {
        string stem = Regex.Replace(value, "[^A-Za-z0-9_.-]", "_").Trim('.');
        return stem.Length == 0 ? "model" : stem;
    }

    private sealed record BodyOptionInput(string Name, string? Path);
    private sealed record BodyInput(string Name, BodyOptionInput[] Options);

    private static BodyInput ParseBody(string[] fields, string qc)
    {
        ValidateBoneName(fields[1]);
        var options = new List<BodyOptionInput>();
        for (int i = 2; i < fields.Length; i++)
        {
            switch (fields[i].ToLowerInvariant())
            {
                case "studio" when i + 1 < fields.Length:
                    options.Add(StudioOption(qc, fields[++i]));
                    break;
                case "studiomodel" when i + 2 < fields.Length:
                    string name = fields[++i];
                    ValidateBoneName(name);
                    options.Add(new BodyOptionInput(name, ResolveSmd(qc, fields[++i])));
                    break;
                case "blank":
                    options.Add(new BodyOptionInput("", null));
                    break;
                case "blankmodel" when i + 1 < fields.Length:
                    string label = fields[++i];
                    if (label.Length != 0)
                        ValidateBoneName(label);
                    options.Add(new BodyOptionInput(label, null));
                    break;
                default:
                    throw new FormatException($"Unsupported $bodygroup option: {fields[i]}");
            }
            if (options.Count > 256)
                throw new FormatException("Bodygroup has too many alternatives.");
        }
        if (options.Count == 0)
            throw new FormatException("Bodygroup has no alternatives.");
        return new BodyInput(fields[1], options.ToArray());
    }

    private static BodyOptionInput StudioOption(string qc, string source)
    {
        string path = ResolveSmd(qc, source);
        string name = Path.GetFileNameWithoutExtension(path);
        ValidateBoneName(name);
        return new BodyOptionInput(name, path);
    }

    private static StudioSkinGroup ParseTextureGroup(string[] fields)
    {
        ValidateBoneName(fields[1]);
        var families = new List<string[]>();
        int i = 2;
        while (i < fields.Length)
        {
            if (fields[i++] != OpenBrace)
                throw new FormatException("$texturegroup needs one braced row per skin family.");
            int close = Array.IndexOf(fields, CloseBrace, i);
            if (close < i || close - i > 256 || families.Count >= 256)
                throw new FormatException("Invalid or oversized skin family.");
            families.Add(fields[i..close].Select(NormalizeMaterial).ToArray());
            i = close + 1;
        }
        if (families.Count == 0 || families.Any(family => family.Length != families[0].Length)
            || families[0].Distinct(StringComparer.OrdinalIgnoreCase).Count() != families[0].Length)
            throw new FormatException("Skin families need equal widths and unique base material slots.");
        return new StudioSkinGroup(fields[1], families.ToArray());
    }

    private static string NormalizeMaterial(string name)
    {
        name = name.Replace('\\', '/');
        if (name.Length is < 1 or > 255 || !Regex.IsMatch(name, @"\A[a-zA-Z0-9_./-]+\z")
            || name.Split('/').Any(part => part is "" or "." or ".."))
            throw new FormatException($"Invalid model material reference: {name}");
        return name;
    }

    private static string NormalizeMaterialPath(string name)
    {
        name = name.Replace('\\', '/');
        if (name.Length == 0)
            return name;
        string trimmed = name.TrimEnd('/');
        NormalizeMaterial(trimmed);
        return name;
    }

    private static StudioMaterialInfo ParseMaterialOverride(string[] fields)
    {
        string name = NormalizeMaterial(fields[1]);
        string guidText = fields[2];
        ulong? guid = null;
        if (guidText != "-")
        {
            bool hexadecimal = guidText.StartsWith("0x", StringComparison.OrdinalIgnoreCase);
            if (!ulong.TryParse(hexadecimal ? guidText[2..] : guidText,
                    hexadecimal ? NumberStyles.HexNumber : NumberStyles.None,
                    CultureInfo.InvariantCulture, out ulong parsed))
                throw new FormatException("Invalid Apex material GUID.");
            guid = parsed;
        }
        byte? type = null;
        if (fields[3] != "-")
        {
            if (!byte.TryParse(fields[3], NumberStyles.None, CultureInfo.InvariantCulture, out byte parsed))
                throw new FormatException("Invalid Apex material type.");
            type = parsed;
        }
        return new StudioMaterialInfo(name, guid, type);
    }

    private static StudioSkinGroup? NormalizeSkinGroup(StudioSkinGroup? group, IEnumerable<Corner> corners,
        Dictionary<int, string>? labels = null)
    {
        if (group is null)
        {
            if (labels?.Count > 0)
                throw new FormatException("$skinname requires $texturegroup.");
            return null;
        }
        var used = new HashSet<string>(group.Families[0], StringComparer.OrdinalIgnoreCase);
        if (used.Count != group.Families[0].Length)
            throw new FormatException("Skin group aliases collapse two default slots to the same material.");
        string[] remainder = corners.Select(c => c.Material).Where(used.Add).ToArray();
        string[][] families = group.Families.Select(family => family.Concat(remainder).ToArray()).ToArray();
        if (families[0].Length > 256)
            throw new FormatException("Skin families exceed 256 base slots.");
        string?[]? names = group.FamilyNames;
        if (labels?.Count > 0)
        {
            names ??= new string?[families.Length];
            foreach (var (index, label) in labels)
            {
                if (index < 1 || index >= names.Length)
                    throw new FormatException("Skin family label index does not exist.");
                names[index] = label;
            }
        }
        return group with { Families = families, FamilyNames = names };
    }

    private static StudioBone[] MergeSkeletons(IEnumerable<StudioBone[]> sources)
    {
        var result = new List<StudioBone>();
        var ordinals = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        foreach (StudioBone[] bones in sources)
        {
            int[] map = Enumerable.Repeat(-1, bones.Length).ToArray();
            var visiting = new bool[bones.Length];
            for (int i = 0; i < bones.Length; i++)
                Add(i);

            int Add(int index)
            {
                if (map[index] >= 0)
                    return map[index];
                if (visiting[index])
                    throw new FormatException("Source bone hierarchy contains a cycle.");
                visiting[index] = true;
                StudioBone bone = bones[index];
                int parent = bone.Parent < 0 ? -1 : Add(bone.Parent);
                if (ordinals.TryGetValue(bone.Name, out int existing))
                {
                    StudioBone original = result[existing];
                    if (parent != original.Parent
                        || Vector3.DistanceSquared(original.Bind.Position, bone.Bind.Position) > 1e-6f
                        || MathF.Abs(Quaternion.Dot(original.Bind.Rotation, bone.Bind.Rotation)) < 0.99999f
                        || Vector3.DistanceSquared(original.Bind.Scale ?? Vector3.One,
                            bone.Bind.Scale ?? Vector3.One) > 1e-8f)
                        throw new FormatException($"Incompatible parent or bind pose for bone {bone.Name}.");
                }
                else
                {
                    if (result.Count >= MaxBones)
                        throw new FormatException("Merged sources exceed the bone limit.");
                    existing = result.Count;
                    ordinals.Add(bone.Name, existing);
                    result.Add(bone with { Parent = parent });
                }
                return map[index] = existing;
            }
        }
        return result.ToArray();
    }

    private static int[] BoneRemap(StudioBone[] source, StudioBone[] destination)
    {
        var names = destination.Select((bone, index) => (bone.Name, index))
            .ToDictionary(item => item.Name, item => item.index, StringComparer.OrdinalIgnoreCase);
        return source.Select(bone => names.TryGetValue(bone.Name, out int index)
            ? index : throw new FormatException($"Cannot remap bone {bone.Name}.")).ToArray();
    }

    private static Corner[] RemapCorners(Corner[] corners, int[] map, Dictionary<string, string>? renames = null)
    {
        var output = new Corner[corners.Length];
        for (int i = 0; i < corners.Length; i++)
        {
            Corner corner = corners[i];
            BoneWeight[]? weights = corner.Weights is { } links
                ? links.Select(link => new BoneWeight(map[link.Bone], link.Weight)).ToArray()
                : map[0] == 0 ? null : [new BoneWeight(map[0], 1)];
            string material = renames?.GetValueOrDefault(corner.Material) ?? corner.Material;
            output[i] = corner with { Weights = weights, Material = material };
        }
        return output;
    }

    private static void AppendMaterialQc(StringBuilder output, StudioSkinGroup? skins, string[]? paths,
        StudioMaterialInfo[]? materials)
    {
        foreach (string path in paths ?? [])
        {
            output.Append($"$cdmaterials \"{NormalizeMaterialPath(path)}\"\n");
        }
        foreach (var material in materials ?? [])
        {
            string name = NormalizeMaterial(material.Name);
            string guid = material.Guid is ulong value ? $"0x{value:x16}" : "-";
            string type = material.Type?.ToString(CultureInfo.InvariantCulture) ?? "-";
            output.Append($"$material \"{name}\" {guid} {type}\n");
        }
        if (skins is null)
            return;
        ValidateBoneName(skins.Name);
        output.Append($"$texturegroup \"{skins.Name}\" {{\n");
        foreach (var family in skins.Families)
        {
            output.Append("  {\n");
            foreach (string material in family)
                output.Append($"    \"{NormalizeMaterial(material)}\"\n");
            output.Append("  }\n");
        }
        output.Append("}\n");
        for (int i = 1; i < (skins.FamilyNames?.Length ?? 0); i++)
        {
            if (skins.FamilyNames![i] is not { Length: > 0 } label)
                continue;
            ValidateBoneName(label);
            output.Append(CultureInfo.InvariantCulture, $"$skinname {i} \"{label}\"\n");
        }
    }
}
