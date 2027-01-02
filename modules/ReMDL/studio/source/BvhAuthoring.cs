using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private sealed record BvhInput(string Path, string[] Options, string Qc);

    private static StudioApexBvh ReadBvhInput(BvhInput input, StudioBone[] bones)
    {
        if (IsBvhDocument(input.Path))
        {
            if (input.Options.Length != 0)
                throw new FormatException("A BVH document already contains its selectors and surface data.");
            return ReadBvhFile(input.Path, bones);
        }
        var mesh = ReadMeshSmd(input.Path, 1);
        if (mesh.Bones.Length != 1 || mesh.Corners.Any(corner => corner.Weights is not null))
            throw new FormatException("Editable Apex BVH requires a single rigid triangle surface.");
        if (bones.Length == 0)
            throw new FormatException("Apex BVH needs a model skeleton.");
        int surface = 0, contents = 1;
        short main = 0, flags = 0;
        short? trace = null;
        string surfaceName = "";
        byte[]? masks = null;
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < input.Options.Length;)
        {
            string option = input.Options[i++];
            if (!seen.Add(option) || i == input.Options.Length)
                throw new FormatException($"Missing or repeated Apex BVH option: {option}");
            string value = input.Options[i++];
            switch (option.ToLowerInvariant())
            {
                case "$surface": surface = ReadIntField(value, "BVH surface"); break;
                case "$contents": contents = ReadIntField(value, "BVH contents"); break;
                case "$maingroup": main = checked((short)ReadIntField(value, "BVH main selector")); break;
                case "$tracegroup": trace = checked((short)ReadIntField(value, "BVH trace selector")); break;
                case "$surfaceflags": flags = checked((short)ReadIntField(value, "BVH surface flags")); break;
                case "$surfacename":
                    if (value.Length != 0)
                        ValidateBoneName(value);
                    surfaceName = value;
                    break;
                case "$edgemasks":
                    string file = ResolveAppend(input.Qc, value);
                    if (!Path.GetExtension(file).Equals(".bvhmask", StringComparison.OrdinalIgnoreCase))
                        throw new FormatException("BVH masks must use .bvhmask.");
                    masks = ReadBvhMasks(file, mesh.Corners.Length / 3);
                    break;
                default: throw new FormatException($"Unsupported Apex BVH option: {option}");
            }
        }
        return new StudioApexBvh(mesh.Corners, surface, contents, main, trace ?? main, flags, surfaceName, masks);
    }

    private static byte[] ReadBvhMasks(string path, int count)
    {
        var mask = new byte[count];
        int index = 0;
        // Streamed line by line into the triangle-sized array, so the file size needs no cap.
        foreach (string line in ReadText(path))
        {
            var fields = Tokenize(line);
            if (fields.Length == 0)
                continue;
            if (fields.Length != 1 || index >= count || !byte.TryParse(fields[0], NumberStyles.None,
                    CultureInfo.InvariantCulture, out mask[index]))
                throw new FormatException("BVH needs one byte mask per triangle.");
            index++;
        }
        if (index != count)
            throw new FormatException("BVH edge mask count does not match the triangle count.");
        return mask;
    }

    private static StudioAsset GenerateApexBvh(StudioAsset asset, string source)
    {
        if (asset.EmbeddedBvh is not null)
            throw new FormatException("--bvh cannot override an explicit $apexbvh surface.");
        Corner[] sourceCorners;
        if (source == "collision")
            return asset.Collision is { Hulls.Length: > 0 } ? AddAuthoredCollision(asset, "The model")
                : throw new FormatException("--bvh collision needs a $collisionmodel or $collisionjoints in the QC.");
        if (source == "render")
        {
            sourceCorners = asset.BodyGroups is null ? asset.Corners
                : asset.BodyGroups.SelectMany(group => group.Options.Take(1))
                    .SelectMany(option => option.Corners).ToArray();
            if (sourceCorners.Any(corner => corner.Weights is not null))
                throw new FormatException(
                    "Render-derived Apex BVH requires rigid root-weighted geometry. Use --bvh bones or an explicit $apexbvh surface.");
        }
        else
        {
            throw new FormatException("--bvh must be render, collision, bones or none.");
        }
        if (sourceCorners.Length == 0)
            throw new FormatException("No triangles available for Apex BVH generation.");
        var metadata = asset.Metadata ?? new QcModelMetadata();
        return asset with
        {
            EmbeddedBvh = new StudioApexBvh(sourceCorners, Contents: metadata.Contents, TraceGroup: 0,
                SurfaceName: metadata.Surface.Equals("default", StringComparison.OrdinalIgnoreCase) ? "" : metadata.Surface)
        };
    }

    private static void ExportBvh(string input, string output, bool asJson)
    {
        var tree = ReadEmbeddedBvhFromFile(input);
        string stem = Path.GetFileNameWithoutExtension(input);
        ValidateModelName(stem + ".mdl");
        var text = new StringBuilder();
        var files = new Dictionary<string, byte[]>();
        if (asJson)
            AppendNativeBvh(text, files, stem, tree);
        else
            AppendEditableBvh(text, files, stem, tree);
        files.Add(".bvh.qci", Encoding.UTF8.GetBytes(text.ToString()));
        WriteOutputs(output, stem, files);
    }

    private static void AppendEditableBvh(StringBuilder qc, Dictionary<string, byte[]> files, string stem,
        StudioApexBvh tree)
    {
        if (tree.Native is not null)
        {
            AppendNativeBvh(qc, files, stem, tree);
            if (ProjectFloatTriangleBvh(tree) is { } preview)
                AppendEditableBvh(new StringBuilder(), files, stem, preview);
            return;
        }
        if (tree.SurfaceName.Length != 0)
            ValidateBoneName(tree.SurfaceName);
        var bones = new[] { new StudioBone("root", -1, new StudioPose(Vector3.Zero, Quaternion.Identity)) };
        var geometry = new Corner[tree.Corners.Length];
        for (int i = 0; i < geometry.Length; i += 3)
        {
            Vector3 normal = Vector3.Cross(tree.Corners[i + 1].Position - tree.Corners[i].Position,
                tree.Corners[i + 2].Position - tree.Corners[i].Position);
            if (normal.LengthSquared() == 0 || !float.IsFinite(normal.LengthSquared()))
                throw new FormatException("Embedded BVH has a degenerate editable triangle.");
            normal = Vector3.Normalize(normal);
            for (int j = i; j < i + 3; j++)
                geometry[j] = tree.Corners[j] with
                {
                    Normal = normal, Uv = Vector2.Zero, Material = "bvh", Weights = null
                };
        }
        files.Add(".bvh.smd", Encoding.UTF8.GetBytes(WriteEditableMesh(bones, geometry, 1)));
        qc.Append(CultureInfo.InvariantCulture,
            $"$apexbvh \"{stem}.bvh.smd\" {{\n  $surface {tree.Surface}\n  $contents {tree.Contents}\n"
            + $"  $maingroup {tree.MainGroup}\n  $tracegroup {tree.TraceGroup}\n"
            + $"  $surfaceflags {tree.SurfaceFlags}\n  $surfacename \"{tree.SurfaceName}\"\n");
        if (tree.EdgeMasks is { } masks)
        {
            var text = new StringBuilder();
            foreach (byte mask in masks)
                text.Append(CultureInfo.InvariantCulture, $"{mask}\n");
            files.Add(".bvhmask", Encoding.UTF8.GetBytes(text.ToString()));
            qc.Append($"  $edgemasks \"{stem}.bvhmask\"\n");
        }
        qc.Append("}\n");
    }

    private static StudioApexBvh? ProjectFloatTriangleBvh(StudioApexBvh tree)
    {
        if (tree.Native is not { Groups: [var group], BoneGroups.Length: 0, Surfaces: [var surface] } native
            || group.FloatVertices is not { } vertices || group.PackedVertices is not null
            || group.Leaves.Any(leaf => leaf.Kind != 4 || leaf.Batch is null)
            || tree.MainGroup is < -1 or > 0 || tree.TraceGroup is < -1 or > 0)
            return null;

        var corners = new List<Corner>();
        var masks = new List<byte>();
        foreach (var leaf in group.Leaves)
        {
            var batch = leaf.Batch!;
            if (batch.Surface != 0)
                return null;
            int previous = checked(batch.VertexBlock * 1024);
            foreach (var face in batch.Polygons)
            {
                previous = checked(previous + face.ADelta);
                if (!Add(previous) || !Add(checked(previous + 1 + face.BDelta))
                    || !Add(checked(previous + 1 + face.CDelta)))
                    return null;
                masks.Add(face.EdgeMask);
            }
        }
        if (corners.Count == 0 || surface.Contents >= native.Contents.Length)
            return null;
        return new StudioApexBvh(corners.ToArray(), surface.Id, unchecked((int)native.Contents[surface.Contents]),
            tree.MainGroup, tree.TraceGroup, surface.Flags, surface.Name, masks.ToArray());

        bool Add(int vertex)
        {
            if ((uint)vertex >= (uint)(vertices.Length / 3))
                return false;
            int at = vertex * 3;
            corners.Add(new Corner(new Vector3(vertices[at], vertices[at + 1], vertices[at + 2]),
                Vector3.UnitZ, Vector2.Zero, "bvh"));
            return true;
        }
    }

    private static void GenerateRagdollQci(string input, string output, string name, string? rig, string[] options)
    {
        if (!IsModelSource(input))
            throw new FormatException("Ragdoll creation expects an SMD or supported DMX collision mesh.");
        StudioBone[] bones = rig is null ? ReadSmdSource(input, false, 1).Bones
            : Path.GetExtension(rig).ToLowerInvariant() switch
            {
                ".qc" => ReadQc(rig, 1, skeletonOnly: true).Asset.Bones,
                ".rrig" => ReadApexRig(rig),
                ".smd" or ".dmx" => ReadSmdSource(rig, false, 1).Bones,
                _ => ReadModel(rig).Bones
            };
        var collision = ReadRagdollSmd(input, options, bones, false);
        string relative = Path.GetRelativePath(LocalPath(output), input).Replace('\\', '/');
        WriteModelQci(output, name, ArticulatedQc(relative, collision, bones));
    }
}
