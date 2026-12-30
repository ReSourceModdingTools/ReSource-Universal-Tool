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
        }
        if (options.Count == 0)
            throw new FormatException("Bodygroup has no alternatives.");
        return new BodyInput(fields[1], options.ToArray());
    }

    private static BodyOptionInput StudioOption(string qc, string source)
    {
        string path = ResolveSmd(qc, source);
        string name = Path.GetFileNameWithoutExtension(source.Replace('\\', '/'));
        ValidateBoneName(name);
        return new BodyOptionInput(name, path);
    }

    private static StudioSkinGroup? ParseTextureGroup(string[] fields)
    {
        ValidateBoneName(fields[1]);
        var families = new List<string[]>();
        int i = 2;
        while (i < fields.Length)
        {
            if (fields[i++] != OpenBrace)
                throw new FormatException("$texturegroup needs one braced row per skin family.");
            int close = Array.IndexOf(fields, CloseBrace, i);
            if (close < i)
                throw new FormatException("Unterminated skin family.");
            if (close > i)
                families.Add(fields[i..close].Where(name => name != OpenBrace).Select(NormalizeMaterial).ToArray());
            i = close + 1;
        }
        if (families.Count == 0)
            return null;
        return CompactSkinGroup(new StudioSkinGroup(fields[1], families.ToArray()));
    }

    // Each column replaces 1 material of the model. A row that ends early keeps the base material, and a column whose
    // base material already has a column can never be reached.
    private static StudioSkinGroup CompactSkinGroup(StudioSkinGroup group)
    {
        string[] basis = group.Families[0];
        if (group.Families.Any(family => family.Length != basis.Length))
            Note($"$texturegroup {group.Name} has skin families of different lengths. "
                + "Missing entries keep the material of the first family.");
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        int[] columns = Enumerable.Range(0, basis.Length).Where(at => seen.Add(basis[at])).ToArray();
        if (columns.Length != basis.Length)
            Note($"$texturegroup {group.Name} lists a base material more than once. The first column is used.");
        return group with { Families = group.Families.Select(family =>
            columns.Select(at => at < family.Length ? family[at] : basis[at]).ToArray()).ToArray() };
    }

    private static string NormalizeMaterial(string name)
    {
        string path = string.Join('/', name.Replace('\\', '/').Split('/').Where(part => part is not ("" or ".")));
        ValidatePathLetters("The material path", path);
        if (path.Length is < 1 or > 255 || path.Contains('"')
            || path.Split('/').Contains(".."))
            throw new FormatException($"Invalid model material reference: {name}");
        return path;
    }

    private static string NormalizeMaterialPath(string name)
    {
        name = name.Replace('\\', '/');
        if (name.Length == 0)
            return name;
        string trimmed = name.Trim('/');
        return trimmed.Length == 0 ? "" : NormalizeMaterial(trimmed) + (name.EndsWith('/') ? "/" : "");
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
        group = CompactSkinGroup(group);
        var used = new HashSet<string>(group.Families[0], StringComparer.OrdinalIgnoreCase);
        string[] remainder = corners.Select(c => c.Material).Where(used.Add).ToArray();
        string[][] families = group.Families.Select(family => family.Concat(remainder).ToArray()).ToArray();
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
                    if (parent != original.Parent)
                        Note($"bone {bone.Name} has different parents in the sources. The first one is used.");
                    else if (!SameBind(original.Bind, bone.Bind))
                        Note($"bone {bone.Name} has different rest poses in the sources. "
                            + "Every mesh moves to the first one.");
                }
                else
                {
                    existing = result.Count;
                    ordinals.Add(bone.Name, existing);
                    result.Add(bone with { Parent = parent });
                }
                return map[index] = existing;
            }
        }
        return result.ToArray();
    }

    private static bool SameBind(StudioPose first, StudioPose second) =>
        Vector3.DistanceSquared(first.Position, second.Position) <= 1e-6f
        && MathF.Abs(Quaternion.Dot(first.Rotation, second.Rotation)) >= 0.99999f
        && Vector3.DistanceSquared(first.Scale ?? Vector3.One, second.Scale ?? Vector3.One) <= 1e-8f;

    private static Matrix4x4[] RestMatrices(StudioBone[] bones)
    {
        var world = new Matrix4x4[bones.Length];
        var ready = new bool[bones.Length];
        for (int i = 0; i < bones.Length; i++)
            Resolve(i);
        return world;

        Matrix4x4 Resolve(int bone)
        {
            if (ready[bone])
                return world[bone];
            var bind = bones[bone].Bind;
            var local = Matrix4x4.CreateScale(bind.Scale ?? Vector3.One)
                * Matrix4x4.CreateFromQuaternion(bind.Rotation) * Matrix4x4.CreateTranslation(bind.Position);
            world[bone] = bones[bone].Parent < 0 ? local : local * Resolve(bones[bone].Parent);
            ready[bone] = true;
            return world[bone];
        }
    }

    /// <summary>Geometry of a source on the model's skeleton. A mesh made on another rest pose is carried over to the
    /// model's by its own weights, so it deforms the way it was weighted.</summary>
    private static Corner[] AdaptCorners(Corner[] corners, StudioBone[] source, StudioBone[] destination,
        Dictionary<string, string>? renames = null)
    {
        int[] map = BoneRemap(source, destination);
        bool same = Enumerable.Range(0, source.Length).All(i => SameBind(source[i].Bind, destination[map[i]].Bind)
            && (source[i].Parent < 0 ? -1 : map[source[i].Parent]) == destination[map[i]].Parent);
        if (!same)
        {
            var from = RestMatrices(source);
            var to = RestMatrices(destination);
            var move = new Matrix4x4[source.Length];
            for (int i = 0; i < move.Length; i++)
                move[i] = Matrix4x4.Invert(from[i], out var inverse) ? inverse * to[map[i]]
                    : throw new FormatException($"Bone {source[i].Name} has no usable rest pose.");
            var moved = new Corner[corners.Length];
            for (int i = 0; i < corners.Length; i++)
            {
                Vector3 position = Vector3.Zero, normal = Vector3.Zero;
                foreach (var link in corners[i].Weights ?? [new BoneWeight(0, 1)])
                {
                    position += link.Weight * Vector3.Transform(corners[i].Position, move[link.Bone]);
                    normal += link.Weight * Vector3.TransformNormal(corners[i].Normal, move[link.Bone]);
                }
                moved[i] = corners[i] with { Position = position,
                    Normal = normal.LengthSquared() > 1e-12f ? Vector3.Normalize(normal) : corners[i].Normal };
            }
            corners = moved;
        }
        return RemapCorners(corners, map, renames);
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
