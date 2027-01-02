using System.Text.Json;

static partial class StudioCompiler
{
    private const string BvhRecipeSchema = "remdl.apex-bvh-recipe.v1";
    // Recipes written before the ReMDL rename; still read unchanged.
    private const string LegacyBvhRecipeSchema = "studiomdl.apex-bvh-recipe.v1";
    private sealed record BvhRecipe(string Schema, BvhRecipeGroup[] Groups, short? MainGroup = null,
        short? TraceGroup = null);
    private sealed record BvhRecipeGroup(string Source, string Encoding, string? Bone = null, bool BoneSpace = false,
        uint Contents = 1, byte Surface = 0, short SurfaceFlags = 0, string SurfaceName = "", float MaxError = 0.01f,
        string? PackedSource = null);
    private sealed record BvhLocalGroup(StudioApexBvhGroup Group, ApexBvhBox[] Bounds);

    private static StudioApexBvh ReadBvhRecipe(string path, StudioBone[] bones)
    {
        path = LocalPath(path);
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        if (stream.Length <= 0)
            throw new FormatException("BVH recipe is empty.");
        var recipe = JsonSerializer.Deserialize<BvhRecipe>(stream, BvhJsonSettings)
            ?? throw new FormatException("BVH recipe is empty.");
        if (recipe.Schema is not (BvhRecipeSchema or LegacyBvhRecipeSchema) || recipe.Groups is not { Length: >= 1 })
            throw new FormatException($"Expected {BvhRecipeSchema} with at least 1 group.");

        var groups = new List<StudioApexBvhGroup>();
        var bindings = new List<StudioApexBvhBinding>();
        var boundBones = new HashSet<int>();
        var contents = new List<uint>();
        var surfaces = new List<StudioApexBvhSurface>();
        Vector3 worldMin = new(float.PositiveInfinity);
        Vector3 worldMax = new(float.NegativeInfinity);
        int cornersRemaining = MaxDecodedCorners;
        short defaultMain = -1;

        for (int i = 0; i < recipe.Groups.Length; i++)
        {
            var entry = recipe.Groups[i];
            if (entry?.Source is null || entry.Encoding is not ("float" or "packed" or "convex" or "mixed")
                || entry.SurfaceName is null || !float.IsFinite(entry.MaxError) || entry.MaxError < 0
                || (entry.Encoding == "mixed") != (entry.PackedSource is not null))
                throw new FormatException($"Invalid BVH recipe group {i}.");
            if (entry.SurfaceName.Length != 0)
                ValidateBoneName(entry.SurfaceName);
            var source = ReadMeshSmd(ResolveSmd(path, entry.Source), 1);
            ParsedSmd? packedSource = entry.PackedSource is { } packedPath
                ? ReadMeshSmd(ResolveSmd(path, packedPath), 1) : null;
            cornersRemaining -= checked(source.Corners.Length + (packedSource?.Corners.Length ?? 0));
            if (cornersRemaining < 0)
                throw new FormatException("BVH recipe exceeds the model-wide triangle limit.");

            Matrix4x4 toModel = Matrix4x4.Identity;
            Matrix4x4 toLocal = Matrix4x4.Identity;
            if (entry.Bone is { } name)
            {
                int bone = Array.FindIndex(bones, item => item.Name.Equals(name, StringComparison.OrdinalIgnoreCase));
                if (bone < 0 || !boundBones.Add(bone))
                    throw new FormatException($"Unknown or duplicate BVH recipe bone: {name}");
                bindings.Add(new StudioApexBvhBinding(bones[bone].Name, i));
                toModel = CollisionBoneToModel(bones, bone);
                if (!entry.BoneSpace && !Matrix4x4.Invert(toModel, out toLocal))
                    throw new FormatException("BVH recipe bone transform is singular.");
            }
            else
            {
                if (entry.BoneSpace)
                    throw new FormatException("boneSpace requires a named bone.");
                if (defaultMain == -1)
                    defaultMain = checked((short)i);
            }

            int contentsIndex = contents.IndexOf(entry.Contents);
            if (contentsIndex < 0)
            {
                contentsIndex = contents.Count;
                contents.Add(entry.Contents);
            }
            var surface = new StudioApexBvhSurface(entry.SurfaceFlags, entry.Surface, checked((byte)contentsIndex),
                entry.SurfaceName);
            int surfaceIndex = surfaces.IndexOf(surface);
            if (surfaceIndex < 0)
            {
                surfaceIndex = surfaces.Count;
                surfaces.Add(surface);
            }

            Corner[] Localize(Corner[] input) => input.Select(corner =>
            {
                Vector3 point = Vector3.Transform(corner.Position, toLocal);
                CheckCollisionVertex(point);
                return corner with { Position = point };
            }).ToArray();
            Corner[] local = Localize(source.Corners);
            BvhLocalGroup built = entry.Encoding switch
            {
                "convex" => MakeConvexBvhGroup(local, surfaceIndex, (byte)contentsIndex, entry.MaxError),
                "mixed" => MakeMixedBvhGroup(local, Localize(packedSource!.Corners), surfaceIndex,
                    (byte)contentsIndex, entry.MaxError),
                _ => MakeTriangleBvhGroup(local, entry.Encoding == "packed", surfaceIndex,
                    (byte)contentsIndex, entry.MaxError)
            };
            groups.Add(built.Group);
            foreach (var box in built.Bounds)
                for (int corner = 0; corner < 8; corner++)
                {
                    var point = new Vector3((corner & 1) == 0 ? box.Min.X : box.Max.X,
                        (corner & 2) == 0 ? box.Min.Y : box.Max.Y, (corner & 4) == 0 ? box.Min.Z : box.Max.Z);
                    point = Vector3.Transform(point, toModel);
                    worldMin = Vector3.Min(worldMin, point);
                    worldMax = Vector3.Max(worldMax, point);
                }
        }

        return new StudioApexBvh([], MainGroup: recipe.MainGroup ?? defaultMain, TraceGroup: recipe.TraceGroup ?? recipe.MainGroup ?? defaultMain,
            Native: new StudioApexBvhNative(ToArray(worldMin), ToArray(worldMax), contents.ToArray(),
                surfaces.ToArray(), groups.ToArray(), bindings.ToArray()));
    }

    private static BvhLocalGroup MakeTriangleBvhGroup(Corner[] corners, bool packed, int surface, byte contents,
        float maxError)
    {
        Vector3[] points = corners.Select(corner => corner.Position).ToArray();
        var (origin, scale) = QuantizationFor(PointsBounds(points));
        ushort[]? words = packed ? QuantizeBvhPoints(points, origin, scale, maxError, out points) : null;
        int kind = packed ? 5 : 4;
        var (leaves, bounds) = BuildTriangleLeaves(corners, points, surface, kind, 0);
        float[]? floats = packed ? null : FlattenPoints(points);
        return new BvhLocalGroup(new StudioApexBvhGroup(packed ? 1 : 0, ToArray(origin), scale, floats, words,
            BuildRecipeNodes(bounds, origin, scale, contents, kind), leaves), bounds);
    }

    private static BvhLocalGroup MakeMixedBvhGroup(Corner[] floating, Corner[] packed,
        int surface, byte contents, float maxError)
    {
        Vector3[] floatPoints = floating.Select(corner => corner.Position).ToArray();
        Vector3[] packedPoints = packed.Select(corner => corner.Position).ToArray();
        var (origin, scale) = QuantizationFor(PointsBounds(floatPoints).Include(PointsBounds(packedPoints)));
        ushort[] data = QuantizeBvhPoints(packedPoints, origin, scale, maxError, out Vector3[] unfolded);
        float[] floatComponents = FlattenPoints(floatPoints);
        // Both encodings address the same bytes, in 12- or 6-byte vertex units respectively.
        int prefix = checked(floatComponents.Length * 2);
        var packedComponents = new ushort[prefix + data.Length];
        for (int i = 0; i < floatComponents.Length; i++)
        {
            uint bits = BitConverter.SingleToUInt32Bits(floatComponents[i]);
            packedComponents[2 * i] = (ushort)bits;
            packedComponents[2 * i + 1] = (ushort)(bits >> 16);
        }
        data.CopyTo(packedComponents, prefix);
        var (floatLeaves, floatBounds) = BuildTriangleLeaves(floating, floatPoints, surface, 4, 0);
        var (packedLeaves, packedBounds) = BuildTriangleLeaves(packed, unfolded, surface, 5, 2 * floatPoints.Length);
        var leaves = floatLeaves.Concat(packedLeaves).ToArray();
        var bounds = floatBounds.Concat(packedBounds).ToArray();
        var nodes = BuildRecipeNodes(bounds, origin, scale, contents, 0, leaves.Select(leaf => leaf.Kind).ToArray());
        return new BvhLocalGroup(new StudioApexBvhGroup(1, ToArray(origin), scale, floatComponents, packedComponents,
            nodes, leaves), bounds);
    }

    private static (StudioApexBvhLeaf[] Leaves, ApexBvhBox[] Bounds) BuildTriangleLeaves(
        Corner[] corners, Vector3[] points, int surface, int kind, int firstVertex)
    {
        var effective = new Corner[corners.Length];
        var normals = new Vector3[corners.Length / 3];
        var bounds = new ApexBvhBox[normals.Length];
        for (int i = 0; i < points.Length; i++)
            effective[i] = corners[i] with { Position = points[i] };
        for (int i = 0; i < normals.Length; i++)
        {
            int t = i * 3;
            Vector3 normal = Vector3.Cross(points[t + 1] - points[t], points[t + 2] - points[t]);
            if (!(normal.LengthSquared() > 0) || !float.IsFinite(normal.LengthSquared()))
                throw new FormatException("A BVH triangle is degenerate after quantization.");
            normals[i] = Vector3.Normalize(normal);
            bounds[i] = PointsBounds(points.AsSpan(t, 3));
        }
        byte[] masks = BuildApexBvhEdgeMasks(effective, normals);
        var leaves = new StudioApexBvhLeaf[masks.Length];
        for (int i = 0; i < leaves.Length; i++)
        {
            int index = checked(firstVertex + 3 * i);
            leaves[i] = new StudioApexBvhLeaf(kind, new StudioApexBvhBatch(surface, index / 1024,
                [new StudioApexBvhPolygon(index % 1024, 0, 1, masks[i])]));
        }
        return (leaves, bounds);
    }

    private static BvhLocalGroup MakeConvexBvhGroup(Corner[] corners, int surface, byte contents, float maxError)
    {
        var leaves = new List<StudioApexBvhLeaf>();
        var bounds = new List<ApexBvhBox>();
        // Distinct collision material labels identify separate closed hulls within a group.
        foreach (var hull in corners.GroupBy(corner => corner.Material, StringComparer.OrdinalIgnoreCase))
        {
            var vertices = new List<Vector3>();
            var indices = new Dictionary<Vector3, int>();
            int[] rows = hull.Select(corner =>
            {
                if (indices.TryAdd(corner.Position, vertices.Count))
                    vertices.Add(corner.Position);
                return indices[corner.Position];
            }).ToArray();
            Vector3[] points = vertices.ToArray();
            var shape = BuildApexCollisionShape(new StudioCollisionHull(points, rows));
            var (origin, scale) = QuantizationFor(PointsBounds(points));
            ushort[] words = QuantizeBvhPoints(points, origin, scale, maxError, out Vector3[] effective);
            if (effective.Distinct().Count() != points.Length)
                throw new FormatException("BVH convex quantization collapses hull vertices.");
            var quantizedShape = BuildApexCollisionShape(new StudioCollisionHull(effective, rows));
            if (quantizedShape.Faces.Length != shape.Faces.Length)
                throw new FormatException("BVH convex quantization changes hull topology.");
            var representative = new List<byte>();
            var triangles = new List<(int A, int B, int C, byte Mask)>();
            foreach (int[] polygon in quantizedShape.Faces)
            {
                representative.AddRange(polygon.Take(3).Select(index => (byte)index));
                for (int i = 1; i < polygon.Length - 1; i++)
                {
                    int a = polygon[0], b = polygon[i], c = polygon[i + 1];
                    int mask = (i == 1 ? 1 : 0) | 2 | (i == polygon.Length - 2 ? 4 : 0);
                    if (b < a && b < c)
                    {
                        (a, b, c) = (b, c, a);
                        mask = ((mask >> 1) | (mask << 2)) & 7;
                    }
                    else if (c < a)
                    {
                        (a, b, c) = (c, a, b);
                        mask = ((mask >> 2) | (mask << 1)) & 7;
                    }
                    triangles.Add((a, b, c, (byte)mask));
                }
            }
            var batches = triangles.OrderBy(value => value.A).ThenBy(value => value.B).ThenBy(value => value.C)
                .Chunk(16).Select(batch =>
                {
                    int prior = 0;
                    var polygons = new StudioApexBvhPolygon[batch.Length];
                    for (int i = 0; i < batch.Length; i++)
                    {
                        var face = batch[i];
                        polygons[i] = new StudioApexBvhPolygon(face.A - prior,
                            face.B - face.A - 1, face.C - face.A - 1, face.Mask);
                        prior = face.A;
                    }
                    return new StudioApexBvhBatch(surface, 0, polygons);
                }).ToArray();
            leaves.Add(new StudioApexBvhLeaf(8, Convex: new StudioApexBvhConvex(ToArray(origin), scale, words,
                representative.ToArray(), batches, [])));
            bounds.Add(PointsBounds(effective));
        }
        ApexBvhBox[] boxes = bounds.ToArray();
        var (groupOrigin, groupScale) = QuantizationFor(boxes.Aggregate((a, b) => a.Include(b)));
        return new BvhLocalGroup(new StudioApexBvhGroup(0, ToArray(groupOrigin), groupScale, null, null,
            BuildRecipeNodes(boxes, groupOrigin, groupScale, contents, 8), leaves.ToArray()), boxes);
    }

    private static ushort[] QuantizeBvhPoints(Vector3[] points, Vector3 origin, float scale, float tolerance,
        out Vector3[] decoded)
    {
        double quantum = (double)scale * 65536;
        decoded = new Vector3[points.Length];
        var words = new ushort[3 * points.Length];
        for (int i = 0; i < points.Length; i++)
        {
            for (int axis = 0; axis < 3; axis++)
            {
                short value = checked((short)Math.Round(((double)points[i][axis] - origin[axis]) / quantum));
                words[i * 3 + axis] = unchecked((ushort)value);
                decoded[i][axis] = (float)(value * quantum) + origin[axis];
            }
            if (Vector3.Distance(points[i], decoded[i]) > tolerance)
                throw new FormatException("BVH packed vertex error exceeds maxError in the recipe.");
        }
        return words;
    }

    private static StudioApexBvhNode[] BuildRecipeNodes(ApexBvhBox[] bounds, Vector3 origin, float scale,
        byte contents, int kind, int[]? kinds = null)
    {
        var nodes = new List<StudioApexBvhNode>();
        var order = Enumerable.Range(0, bounds.Length).ToArray();
        double quantum = (double)scale * 65536;
        // Sort keys are box centers (times 2); computing them once keeps each split's sort cheap.
        var centers = new Vector3[bounds.Length];
        for (int i = 0; i < bounds.Length; i++)
            centers[i] = bounds[i].Min + bounds[i].Max;

        int Build(int begin, int count)
        {
            int index = nodes.Count;
            nodes.Add(null!);
            var children = new StudioApexBvhChild[4];
            var quantized = new short[24];
            for (int i = 0; i < 4; i++)
            {
                children[i] = new StudioApexBvhChild(1, 0);
                for (int axis = 0; axis < 3; axis++)
                {
                    quantized[axis * 8 + i] = short.MaxValue;
                    quantized[axis * 8 + 4 + i] = short.MinValue;
                }
            }
            if (count > 4)
            {
                ApexBvhBox bound = Region(begin, count);
                Vector3 span = bound.Max - bound.Min;
                int axis = span.X >= span.Y && span.X >= span.Z ? 0 : span.Y >= span.Z ? 1 : 2;
                Array.Sort(order, begin, count, Comparer<int>.Create((a, b) =>
                {
                    int result = centers[a][axis].CompareTo(centers[b][axis]);
                    return result != 0 ? result : a.CompareTo(b);
                }));
            }
            for (int j = 0; j < Math.Min(4, count); j++)
            {
                int first = count <= 4 ? begin + j : begin + count * j / 4;
                int length = count <= 4 ? 1 : begin + count * (j + 1) / 4 - first;
                ApexBvhBox region = Region(first, length);
                children[j] = count <= 4 ? new StudioApexBvhChild(kinds?[order[first]] ?? kind, order[first])
                    : new StudioApexBvhChild(0, Build(first, length));
                for (int axis = 0; axis < 3; axis++)
                {
                    double low = ((double)region.Min[axis] - origin[axis]) / quantum;
                    double high = ((double)region.Max[axis] - origin[axis]) / quantum;
                    quantized[axis * 8 + j] = checked((short)Math.Floor(low));
                    quantized[axis * 8 + 4 + j] = checked((short)Math.Ceiling(high));
                }
            }
            nodes[index] = new StudioApexBvhNode(quantized, contents, 0, children);
            return index;
        }

        ApexBvhBox Region(int begin, int count)
        {
            var box = bounds[order[begin]];
            for (int i = begin + 1; i < begin + count; i++)
                box = box.Include(bounds[order[i]]);
            return box;
        }
        Build(0, bounds.Length);
        return nodes.ToArray();
    }

    private static ApexBvhBox PointsBounds(ReadOnlySpan<Vector3> points)
    {
        Vector3 min = points[0], max = min;
        foreach (var point in points)
        {
            min = Vector3.Min(min, point);
            max = Vector3.Max(max, point);
        }
        return new ApexBvhBox(min, max);
    }

    private static (Vector3 Origin, float Scale) QuantizationFor(ApexBvhBox bounds)
    {
        Vector3 origin = bounds.Min / 2 + bounds.Max / 2;
        Vector3 radius = Vector3.Max(Vector3.Abs(bounds.Min - origin), Vector3.Abs(bounds.Max - origin));
        double width = Math.Max(radius.X, Math.Max(radius.Y, radius.Z));
        double step = width > 0 ? Math.ScaleB(1, Math.Max(-100, (int)Math.Ceiling(Math.Log2(width / 32760)))) : 1;
        return (origin, (float)(step / 65536));
    }

    private static void CreateMixedBvhRecipe(string input, string packed, string output,
        string stem, string? bone, float maxError)
    {
        ValidateModelName(stem + ".mdl");
        if (stem.Contains('/') || stem.Contains('\\'))
            throw new FormatException("--name needs a filename stem without directories.");
        if (!IsModelSource(input) || !IsModelSource(packed))
            throw new FormatException("Mixed BVH sources must be SMD or supported DMX.");
        if (!float.IsFinite(maxError) || maxError < 0)
            throw new FormatException("--max-error must be finite and nonnegative.");
        if (bone is not null)
            ValidateBoneName(bone);
        packed = LocalPath(packed);
        int floatCount = ReadMeshSmd(input, 1).Corners.Length;
        if ((long)floatCount + ReadMeshSmd(packed, 1).Corners.Length > MaxDecodedCorners)
            throw new FormatException("Mixed BVH sources exceed the model-wide triangle limit.");
        string directory = LocalPath(output);
        string Rel(string path) => Path.GetRelativePath(directory, path).Replace('\\', '/');
        var entry = new BvhRecipeGroup(Rel(input), "mixed", Bone: bone, MaxError: maxError, PackedSource: Rel(packed));
        var recipe = new BvhRecipe(BvhRecipeSchema, [entry], MainGroup: bone is null ? (short)0 : (short)-1);
        WriteOutputs(output, stem, new Dictionary<string, byte[]>
        {
            [".bvh-recipe.json"] = JsonSerializer.SerializeToUtf8Bytes(recipe, BvhJsonSettings)
        });
    }

    private static float[] ToArray(Vector3 value) => [value.X, value.Y, value.Z];

    // Vector3 is three contiguous floats, so one bulk copy replaces a per-point array allocation.
    private static float[] FlattenPoints(Vector3[] points) =>
        System.Runtime.InteropServices.MemoryMarshal.Cast<Vector3, float>(points.AsSpan()).ToArray();
}
