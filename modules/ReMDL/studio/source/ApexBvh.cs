sealed record StudioApexBvh(Corner[] Corners, int Surface = 0, int Contents = 1,
    short MainGroup = 0, short TraceGroup = -1, short SurfaceFlags = 0,
    string SurfaceName = "", byte[]? EdgeMasks = null, StudioApexBvhNative? Native = null);

sealed record StudioApexBvhNative(float[] Min, float[] Max, uint[] Contents, StudioApexBvhSurface[] Surfaces,
    StudioApexBvhGroup[] Groups, StudioApexBvhBinding[] BoneGroups);
sealed record StudioApexBvhSurface(short Flags, byte Id, byte Contents, string Name,
    string[]? Bases = null);
sealed record StudioApexBvhBinding(string Bone, int Group);
sealed record StudioApexBvhGroup(int Flags, float[] Origin, float Scale, float[]? FloatVertices,
    ushort[]? PackedVertices, StudioApexBvhNode[] Nodes, StudioApexBvhLeaf[] Leaves,
    StudioApexBvhFloatBits[]? FloatPadding = null);
sealed record StudioApexBvhFloatBits(int Component, uint Bits);
sealed record StudioApexBvhNode(short[] Bounds, byte Contents, byte Padding, StudioApexBvhChild[] Children);
sealed record StudioApexBvhChild(int Kind, int Index);
sealed record StudioApexBvhLeaf(int Kind, StudioApexBvhBatch? Batch = null,
    StudioApexBvhSubleaf[]? Parts = null, StudioApexBvhConvex? Convex = null);
sealed record StudioApexBvhSubleaf(byte Contents, StudioApexBvhLeaf Primitive);
sealed record StudioApexBvhBatch(int Surface, int VertexBlock, StudioApexBvhPolygon[] Polygons);
sealed record StudioApexBvhPolygon(int ADelta, int BDelta, int CDelta, byte EdgeMask);
sealed record StudioApexBvhConvex(float[] Origin, float Scale, ushort[] Vertices, byte[] Faces,
    StudioApexBvhBatch[] Triangles, StudioApexBvhBatch[] Quads);

static partial class StudioCompiler
{
    private const int ApexBvhOffset = 0x214;
    private const int ApexBvhTriangle = 4;
    private const int ApexBvhCompound = 3;
    private const int ApexBvhQuad = 6;
    private const int ApexBvhNodeBytes = 64;
    private static int ApexBvhMaxNodes => MaxDecodedCorners / 3;
    // The combined vertex stream is one byte array, so the CLR array length is its real bound.
    private static int ApexBvhMaxVertexBytes => Array.MaxLength;
    // Scheduling granularity only (not a limit): smaller ranges are ordered on the calling thread.
    private const int ApexBvhParallelRange = 8192;

    private readonly record struct ApexBvhBox(Vector3 Min, Vector3 Max)
    {
        public ApexBvhBox Include(ApexBvhBox other) =>
            new(Vector3.Min(Min, other.Min), Vector3.Max(Max, other.Max));
    }

    private readonly record struct ApexBvhEdge(Vector3 A, Vector3 B);
    private readonly record struct ApexBvhEdgeUse(int Triangle, int Edge, bool Forward);
    private readonly record struct ApexBvhChild(int Kind, int Index, ApexBvhBox Bounds);

    private static void WriteApexEmbeddedBvh(ApexBuffer model, StudioApexBvh? source, StudioBone[] bones, int boneTable)
    {
        if (source is null)
            return;
        if (source.Native is { } native)
        {
            WriteNativeApexBvh(model, native, source.MainGroup, source.TraceGroup, bones, boneTable);
            return;
        }
        ValidateApexBvhSelectors(source.MainGroup, source.TraceGroup);
        if (source.Surface is < 0 or > 255 || source.SurfaceName.Length > 255
            || source.SurfaceName.Any(char.IsControl))
            throw new FormatException("Apex embedded BVH surface metadata is outside its native range.");
        int verticesCount = source.Corners.Length;
        if (verticesCount < 3 || verticesCount > MaxDecodedCorners || verticesCount % 3 != 0)
            throw new FormatException("Apex embedded BVH requires complete triangles within the geometry limit.");
        int trianglesCount = verticesCount / 3;
        if (source.EdgeMasks is { } explicitMasks
            && (explicitMasks.Length != trianglesCount || explicitMasks.Any(mask => mask > 7)))
            throw new FormatException("Apex embedded BVH requires one 3-bit edge mask per triangle.");

        var faceBounds = new ApexBvhBox[trianglesCount];
        var normals = new Vector3[trianglesCount];
        for (int triangle = 0; triangle < trianglesCount; triangle++)
        {
            int start = triangle * 3;
            Vector3 a = source.Corners[start].Position;
            Vector3 b = source.Corners[start + 1].Position;
            Vector3 c = source.Corners[start + 2].Position;
            CheckCollisionVertex(a);
            CheckCollisionVertex(b);
            CheckCollisionVertex(c);
            Vector3 normal = Vector3.Cross(b - a, c - a);
            if (!(normal.LengthSquared() > 0) || !float.IsFinite(normal.LengthSquared()))
                throw new FormatException($"Apex embedded BVH triangle {triangle + 1} is degenerate.");
            normals[triangle] = Vector3.Normalize(normal);
            faceBounds[triangle] = new ApexBvhBox(Vector3.Min(a, Vector3.Min(b, c)),
                Vector3.Max(a, Vector3.Max(b, c)));
        }

        byte[] masks = source.EdgeMasks ?? BuildApexBvhEdgeMasks(source.Corners, normals);
        var bounds = faceBounds.Aggregate((current, next) => current.Include(next));
        Vector3 extent = Vector3.Max(Vector3.Abs(bounds.Min), Vector3.Abs(bounds.Max));
        double largest = Math.Max(extent.X, Math.Max(extent.Y, extent.Z));
        double required = largest / 32766.0;
        double quantum = Math.Max(Math.ScaleB(1.0, -100), Math.ScaleB(1.0, (int)Math.Ceiling(Math.Log2(required))));
        float scale = (float)(quantum / 65536);
        if (!(scale > 0) || !float.IsFinite(scale))
            throw new FormatException("Apex embedded BVH bounds scale is out of range.");

        model.Align(64);
        int table = model.Reserve(16 + 32);
        int surface = model.Reserve(8);
        int contents = model.Reserve(4);
        int name = model.String(source.SurfaceName);
        model.Int(table, contents - table);
        model.Int(table + 4, surface - table);
        model.Int(table + 8, name - table);
        model.Int(table + 12, 1);
        model.UShort(surface, unchecked((ushort)source.SurfaceFlags));
        model.Byte(surface + 2, (byte)source.Surface);
        model.Int(contents, source.Contents);

        model.Align(16);
        int verts = model.Reserve(verticesCount * 12);
        int leaves = model.Reserve(trianglesCount * 8);
        for (int vertex = 0; vertex < verticesCount; vertex++)
            model.Vec(verts + vertex * 12, source.Corners[vertex].Position);
        for (int triangle = 0; triangle < trianglesCount; triangle++)
        {
            int vertex = triangle * 3;
            model.Int(leaves + triangle * 8, (vertex / 1024) << 16);
            model.Int(leaves + triangle * 8 + 4,
                (vertex % 1024) | (1 << 20) | (masks[triangle] << 29));
        }

        model.Align(ApexBvhNodeBytes);
        int nodes = model.Length;
        int[] order = Enumerable.Range(0, trianglesCount).ToArray();

        // Pass 1 orders triangles: each split sorts its range by doubled box centre along the longest axis,
        // ties broken by triangle index. That is a strict total order, so the result is unique and the
        // disjoint child ranges can be sorted in parallel without changing the output.
        var centres = new float[3][];
        for (int axis = 0; axis < 3; axis++)
        {
            float[] keys = centres[axis] = new float[trianglesCount];
            for (int triangle = 0; triangle < trianglesCount; triangle++)
                keys[triangle] = faceBounds[triangle].Min[axis] + faceBounds[triangle].Max[axis];
        }
        var comparers = centres.Select(keys => Comparer<int>.Create((left, right) =>
        {
            int compare = keys[left].CompareTo(keys[right]);
            return compare == 0 ? left.CompareTo(right) : compare;
        })).ToArray();
        void OrderRange(int start, int length)
        {
            if (length <= 4)
                return;
            ApexBvhBox all = BoundsOf(start, length);
            Vector3 size = all.Max - all.Min;
            int axis = size.X >= size.Y && size.X >= size.Z ? 0 : size.Y >= size.Z ? 1 : 2;
            Array.Sort(order, start, length, comparers[axis]);
            void Child(int child) =>
                OrderRange(start + length * child / 4, length * (child + 1) / 4 - length * child / 4);
            // Fork only where a subtree carries enough sorting work to outweigh scheduling.
            if (length >= ApexBvhParallelRange)
                SharedCores.For(4, Child);
            else
                for (int child = 0; child < 4; child++)
                    Child(child);
        }
        OrderRange(0, trianglesCount);

        // Pass 2 emits nodes depth-first in the same layout, reusing the order from pass 1.
        int BuildNode(int start, int length)
        {
            int nodeOffset = model.Reserve(ApexBvhNodeBytes);
            var children = new ApexBvhChild[4];
            for (int i = 0; i < children.Length; i++)
                children[i] = new ApexBvhChild(1, 0, default);
            if (length <= 4)
            {
                for (int i = 0; i < length; i++)
                {
                    int triangle = order[start + i];
                    children[i] = new ApexBvhChild(ApexBvhTriangle, triangle * 2, faceBounds[triangle]);
                }
            }
            else
            {
                for (int child = 0; child < 4; child++)
                {
                    int from = start + length * child / 4;
                    int next = start + length * (child + 1) / 4;
                    children[child] = new ApexBvhChild(0, BuildNode(from, next - from),
                        BoundsOf(from, next - from));
                }
            }

            for (int axis = 0; axis < 3; axis++)
            {
                for (int child = 0; child < 4; child++)
                {
                    ApexBvhBox box = children[child].Bounds;
                    int at = nodeOffset + axis * 16 + child * 2;
                    short low = checked((short)Math.Floor(box.Min[axis] / quantum));
                    short high = checked((short)Math.Ceiling(box.Max[axis] / quantum));
                    model.UShort(at, unchecked((ushort)low));
                    model.UShort(at + 8, unchecked((ushort)high));
                }
            }

            for (int child = 0; child < 4; child++)
            {
                int types = child < 2 ? 0
                    : children[(child - 2) * 2].Kind | (children[(child - 2) * 2 + 1].Kind << 4);
                model.Int(nodeOffset + 48 + child * 4, types | (children[child].Index << 8));
            }
            return (nodeOffset - nodes) / ApexBvhNodeBytes;
        }

        ApexBvhBox BoundsOf(int start, int length)
        {
            var box = faceBounds[order[start]];
            for (int i = start + 1; i < start + length; i++)
                box = box.Include(faceBounds[order[i]]);
            return box;
        }

        BuildNode(0, trianglesCount);
        int group = table + 16;
        // Stock float triangle/quad profile uses group flags 0 and blob-relative streams.
        model.Int(group + 4, nodes - table);
        model.Int(group + 8, verts - table);
        model.Int(group + 12, leaves - table);
        model.Float(group + 28, scale);
        model.Vec(0x1f0, bounds.Min);
        model.Vec(0x1fc, bounds.Max);
        model.Int(ApexBvhOffset, table);
        model.UShort(ApexBvhOffset + 4, unchecked((ushort)source.MainGroup));
        model.UShort(ApexBvhOffset + 6, unchecked((ushort)source.TraceGroup));
    }

    private static byte[] BuildApexBvhEdgeMasks(Corner[] corners, Vector3[] normals)
    {
        byte[] result = new byte[normals.Length];
        Array.Fill(result, (byte)7);
        var uses = new Dictionary<ApexBvhEdge, (ApexBvhEdgeUse First, ApexBvhEdgeUse Second, int Count)>();
        for (int triangle = 0; triangle < normals.Length; triangle++)
        {
            for (int edge = 0; edge < 3; edge++)
            {
                Vector3 a = corners[triangle * 3 + edge].Position;
                Vector3 b = corners[triangle * 3 + (edge + 1) % 3].Position;
                bool forward = a.X != b.X ? a.X < b.X : a.Y != b.Y ? a.Y < b.Y : a.Z < b.Z;
                var key = forward ? new ApexBvhEdge(a, b) : new ApexBvhEdge(b, a);
                var use = new ApexBvhEdgeUse(triangle, edge, forward);
                if (!uses.TryGetValue(key, out var known))
                    uses.Add(key, (use, default, 1));
                else
                    uses[key] = (known.First, use, known.Count + 1);
            }
        }
        foreach (var (first, second, count) in uses.Values)
        {
            if (count != 2 || first.Forward == second.Forward
                || Vector3.Dot(normals[first.Triangle], normals[second.Triangle]) < 0.999999f)
                continue;
            result[first.Triangle] &= (byte)(7 ^ (1 << first.Edge));
            result[second.Triangle] &= (byte)(7 ^ (1 << second.Edge));
        }
        return result;
    }

    private static void ValidateApexBvhSelectors(short main, short trace)
    {
        if (main is < -1 or > 0 || trace is < -1 or > 0 || (main == -1 && trace == -1))
            throw new FormatException("Apex editable BVH requires one static group with selectors 0 or -1.");
    }
    private static StudioApexBvh? DecodeApexEmbeddedBvh(ModelInput model)
    {
        int start = model.I32(ApexBvhOffset);
        if (start == 0)
            return null;
        if (start < 0x224)
            throw new FormatException("Invalid embedded Apex BVH offset.");
        ModelInput table = model.Slice(start, model.Length - start);
        int count = table.I32(12);
        if (count == 0x3f8000)
            return null; // Observed no-BVH descriptor sentinel in S3.
        // Each group row is 32 bytes after the 16-byte header; the count is bounded by the bytes present.
        if (count < 1 || count > (table.Length - 16) / 32)
            throw new FormatException("Apex embedded BVH group count does not fit its table.");

        table.Check(16, count * 32);
        int headerSize = 16 + count * 32;
        short main = unchecked((short)model.U16(ApexBvhOffset + 4));
        short trace = unchecked((short)model.U16(ApexBvhOffset + 6));
        ValidateNativeApexBvhSelectors(main, trace, count);
        int masks = table.I32(0);
        int surfaces = table.I32(4);
        int names = table.I32(8);
        var offsets = new List<int> { masks, surfaces, names };
        for (int group = 0; group < count; group++)
        {
            int row = 16 + group * 32;
            offsets.Add(table.I32(row + 4));
            offsets.Add(table.I32(row + 8));
            offsets.Add(table.I32(row + 12));
        }
        if (offsets.Any(offset => offset < headerSize || offset > table.Length))
            throw new FormatException("Invalid embedded Apex BVH stream offset.");
        int[] streamStarts = offsets.Distinct().Order().ToArray();

        ModelInput Stream(int offset)
        {
            int i = Array.BinarySearch(streamStarts, offset);
            return table.Slice(offset, (i + 1 == streamStarts.Length ? table.Length : streamStarts[i + 1]) - offset);
        }

        var groups = new StudioApexBvhGroup[count];
        var budget = new ApexBvhReadBudget();
        for (int group = 0; group < count; group++)
        {
            int row = 16 + group * 32;
            var nodes = Stream(table.I32(row + 4));
            var vertices = Stream(table.I32(row + 8));
            var leaves = Stream(table.I32(row + 12));
            float[] origin = ReadApexBvhVector(table, row + 16);
            float scale = table.F32(row + 28);
            if (!(scale > 0) || !float.IsFinite(scale))
                throw new FormatException("Invalid embedded Apex BVH group scale.");
            groups[group] = ReadApexBvhGroup(table.I32(row), origin, scale, nodes, vertices, leaves, budget);
        }

        ModelInput maskStream = Stream(masks);
        ModelInput surfaceStream = Stream(surfaces);
        ModelInput nameStream = Stream(names);
        int surfaceCount = Math.Max(budget.Surface + 1, Math.Min(4096, surfaceStream.Length / 8));
        if (surfaceCount is < 1 or > 4096)
            throw new FormatException("Invalid embedded Apex BVH surface count.");
        var materialRows = new StudioApexBvhSurface[surfaceCount];
        for (int i = 0; i < surfaceCount; i++)
        {
            int row = i * 8;
            byte contents = surfaceStream.U8(row + 3);
            materialRows[i] = new StudioApexBvhSurface(unchecked((short)surfaceStream.U16(row)),
                surfaceStream.U8(row + 2), contents, nameStream.CString(surfaceStream.I32(row + 4)));
            budget.Contents = Math.Max(budget.Contents, contents);
        }
        int maskCount = Math.Max(budget.Contents + 1, Math.Min(256, maskStream.Length / 4));
        if (maskCount is < 1 or > 256)
            throw new FormatException("Invalid embedded Apex BVH contents count.");
        var contentsMasks = new uint[maskCount];
        for (int i = 0; i < maskCount; i++)
            contentsMasks[i] = maskStream.U32(i * 4);

        int bones = model.I32(0xa0);
        int boneTable = model.I32(0xa4);
        if (bones is < 0 or > MaxBones)
            throw new FormatException("Invalid embedded Apex BVH bone count.");
        var bindings = new List<StudioApexBvhBinding>();
        if (bones != 0)
        {
            model.Check(boneTable, bones * 184);
            for (int i = 0; i < bones; i++)
            {
                int row = boneTable + i * 184;
                int group = model.I32(row + 0xb4);
                if (group == -1)
                    continue;
                if (group < 0 || group >= groups.Length)
                    throw new FormatException("Embedded Apex BVH bone references a missing group.");
                string bone = model.CString(checked(row + model.I32(row)));
                bindings.Add(new StudioApexBvhBinding(bone, group));
            }
        }
        var native = new StudioApexBvhNative(ReadApexBvhVector(model, 0x1f0), ReadApexBvhVector(model, 0x1fc),
            contentsMasks, materialRows, groups, bindings.ToArray());
        return new StudioApexBvh([], MainGroup: main, TraceGroup: trace, Native: native);
    }

    private sealed class ApexBvhReadBudget
    {
        public int Nodes;
        public int Leaves;
        public int Polygons;
        public int VertexBytes;
        public int Surface = -1;
        public int Contents = -1;
    }

    private static StudioApexBvhGroup ReadApexBvhGroup(int flags, float[] origin, float scale,
        ModelInput nodeStream, ModelInput vertexStream, ModelInput leafStream, ApexBvhReadBudget budget)
    {
        var nodes = new List<StudioApexBvhNode>();
        var leaves = new List<StudioApexBvhLeaf>();
        var nodeIds = new Dictionary<int, int>();
        var leafIds = new Dictionary<(int Kind, int Offset), int>();
        var active = new HashSet<int>();
        int maxFloatVertex = -1;
        int maxPackedVertex = -1;

        int VisitNode(int original, int depth)
        {
            if (depth >= 64 || !active.Add(original))
                throw new FormatException("Embedded Apex BVH contains a cyclic or excessively deep node tree.");
            if (nodeIds.TryGetValue(original, out int existing))
            {
                active.Remove(original);
                return existing;
            }
            if (++budget.Nodes > ApexBvhMaxNodes)
                throw new FormatException("Embedded Apex BVH exceeds the node budget.");
            int index = nodes.Count;
            nodeIds.Add(original, index);
            nodes.Add(null!);

            int at = checked(original * ApexBvhNodeBytes);
            nodeStream.Check(at, ApexBvhNodeBytes);
            var bounds = new short[24];
            for (int i = 0; i < bounds.Length; i++)
                bounds[i] = unchecked((short)nodeStream.U16(at + i * 2));
            byte contents = nodeStream.U8(at + 48);
            budget.Contents = Math.Max(budget.Contents, contents);
            var children = new StudioApexBvhChild[4];
            for (int child = 0; child < 4; child++)
            {
                int types = nodeStream.U8(at + 56 + 4 * (child / 2));
                int kind = (types >> ((child & 1) * 4)) & 15;
                int address = (int)(nodeStream.U32(at + 48 + child * 4) >> 8);
                int stored = kind switch
                {
                    0 => VisitNode(address, depth + 1),
                    1 => address,
                    >= 3 and <= 8 => VisitLeaf(kind, checked(address * 4)),
                    _ => throw new NotSupportedException($"Unsupported embedded Apex BVH child type {kind}.")
                };
                children[child] = new StudioApexBvhChild(kind, stored);
            }
            nodes[index] = new StudioApexBvhNode(bounds, contents, nodeStream.U8(at + 52), children);
            active.Remove(original);
            return index;
        }

        int VisitLeaf(int kind, int byteOffset)
        {
            if (leafIds.TryGetValue((kind, byteOffset), out int existing))
                return existing;
            int index = leaves.Count;
            leafIds.Add((kind, byteOffset), index);
            (StudioApexBvhLeaf leaf, _) = ReadLeaf(kind, byteOffset, 0);
            leaves.Add(leaf);
            return index;
        }

        (StudioApexBvhLeaf Leaf, int Bytes) ReadLeaf(int kind, int at, int depth)
        {
            if (++budget.Leaves > MaxDecodedCorners || depth >= 16)
                throw new FormatException("Embedded Apex BVH exceeds the leaf count or depth budget.");
            if (kind == ApexBvhCompound)
            {
                int count = leafStream.I32(at);
                if (count < 1 || count > (leafStream.Length - at - 4) / 4)
                    throw new FormatException("Embedded Apex BVH compound leaf has an invalid size.");
                leafStream.Check(at + 4, count * 4);
                int next = checked(at + 4 + count * 4);
                var parts = new StudioApexBvhSubleaf[count];
                for (int i = 0; i < count; i++)
                {
                    int row = at + 4 + 4 * i;
                    byte contents = leafStream.U8(row);
                    budget.Contents = Math.Max(budget.Contents, contents);
                    int childKind = leafStream.U8(row + 1);
                    int bytes = leafStream.U16(row + 2) * 4;
                    if (childKind is < 3 or > 8 || bytes < 4)
                        throw new NotSupportedException(
                            "Embedded Apex BVH compound contains an unsupported primitive.");
                    leafStream.Check(next, bytes);
                    var decoded = ReadLeaf(childKind, next, depth + 1);
                    if (decoded.Bytes > bytes)
                        throw new FormatException("Embedded Apex BVH subleaf exceeds its declared size.");
                    parts[i] = new StudioApexBvhSubleaf(contents, decoded.Leaf);
                    next += bytes;
                }
                return (new StudioApexBvhLeaf(kind, Parts: parts), next - at);
            }
            if (kind == 8)
            {
                leafStream.Check(at, 20);
                int vertexCount = leafStream.U8(at);
                int faceCount = leafStream.U8(at + 1);
                int triangleBatches = leafStream.U8(at + 2);
                int quadBatches = leafStream.U8(at + 3);
                if (vertexCount < 4 || faceCount < 4 || triangleBatches + quadBatches == 0)
                    throw new FormatException("Invalid embedded Apex convex leaf counts.");
                var convexOrigin = ReadApexBvhVector(leafStream, at + 4);
                float convexScale = leafStream.F32(at + 16);
                if (!(convexScale > 0) || !float.IsFinite(convexScale))
                    throw new FormatException("Invalid embedded Apex convex leaf scale.");
                int data = at + 20;
                int bytes = (vertexCount * 6 + faceCount * 3 + 3) & ~3;
                leafStream.Check(data, bytes);
                var localVertices = new ushort[3 * vertexCount];
                for (int i = 0; i < localVertices.Length; i++)
                    localVertices[i] = leafStream.U16(data + i * 2);
                var faces = new byte[3 * faceCount];
                for (int i = 0; i < faces.Length; i++)
                {
                    faces[i] = leafStream.U8(data + vertexCount * 6 + i);
                    if (faces[i] >= vertexCount)
                        throw new FormatException("Apex convex face references an invalid local vertex.");
                }
                int next = data + bytes;
                var triangles = new StudioApexBvhBatch[triangleBatches];
                var quads = new StudioApexBvhBatch[quadBatches];
                for (int i = 0; i < triangles.Length; i++)
                    (triangles[i], next) = ReadBatch(next, false, vertexCount);
                for (int i = 0; i < quads.Length; i++)
                    (quads[i], next) = ReadBatch(next, true, vertexCount);
                return (new StudioApexBvhLeaf(8, Convex: new StudioApexBvhConvex(convexOrigin,
                    convexScale, localVertices, faces, triangles, quads)), next - at);
            }

            var (batch, end) = ReadBatch(at, kind is 6 or 7, -1, kind is 5 or 7);
            return (new StudioApexBvhLeaf(kind, Batch: batch), end - at);
        }

        (StudioApexBvhBatch Batch, int End) ReadBatch(int at, bool quad, int localVertexCount, bool packed = false)
        {
            uint header = leafStream.U32(at);
            int count = (int)((header >> 12) & 15) + 1;
            int baseBlock = (int)(header >> 16);
            int vertex = baseBlock * 1024;
            int surface = (int)(header & 4095);
            budget.Surface = Math.Max(budget.Surface, surface);
            budget.Polygons += count * (quad ? 2 : 1);
            if (budget.Polygons > MaxDecodedCorners / 3)
                throw new FormatException("Embedded Apex BVH exceeds the polygon budget.");
            var polygons = new StudioApexBvhPolygon[count];
            int firstBits = quad ? 10 : 11;
            leafStream.Check(at + 4, count * 4);
            for (int i = 0; i < polygons.Length; i++)
            {
                uint word = leafStream.U32(at + 4 + i * 4);
                int a = (int)(word & ((1u << firstBits) - 1));
                int b = (int)((word >> firstBits) & 511);
                int c = (int)((word >> (firstBits + 9)) & 511);
                byte edges = (byte)(word >> (firstBits + 18));
                polygons[i] = new StudioApexBvhPolygon(a, b, c, edges);
                vertex = checked(vertex + a);
                int largest = checked(vertex + 1 + Math.Max(b, c));
                if (localVertexCount >= 0)
                {
                    if (largest >= localVertexCount)
                        throw new FormatException("Apex convex batch references an invalid local vertex.");
                }
                else if (packed)
                    maxPackedVertex = Math.Max(maxPackedVertex, largest);
                else
                    maxFloatVertex = Math.Max(maxFloatVertex, largest);
            }
            return (new StudioApexBvhBatch(surface, baseBlock, polygons), at + 4 + polygons.Length * 4);
        }

        VisitNode(0, 0);
        int floatCount = maxFloatVertex + 1;
        int packedCount = maxPackedVertex + 1;
        ReserveApexBvhVertexBudget(floatCount, packedCount, budget);
        vertexStream.Check(0, Math.Max(floatCount * 12, packedCount * 6));
        float[]? floatVertices = null;
        ushort[]? packedVertices = null;
        List<StudioApexBvhFloatBits>? floatPadding = null;
        if (floatCount != 0)
        {
            floatVertices = new float[floatCount * 3];
            for (int i = 0; i < floatVertices.Length; i++)
            {
                uint bits = vertexStream.U32(i * 4);
                float value = BitConverter.UInt32BitsToSingle(bits);
                if (float.IsFinite(value))
                    floatVertices[i] = value;
                else
                {
                    ReserveApexBvhFloatPaddingBudget(budget);
                    (floatPadding ??= []).Add(new StudioApexBvhFloatBits(i, bits));
                }
            }
        }
        if (packedCount != 0)
        {
            packedVertices = new ushort[packedCount * 3];
            for (int i = 0; i < packedVertices.Length; i++)
                packedVertices[i] = vertexStream.U16(i * 2);
        }
        if (floatPadding is not null)
            ValidateApexBvhFloatPaddingReferences(leaves, floatPadding);
        return new StudioApexBvhGroup(flags, origin, scale, floatVertices, packedVertices,
            nodes.ToArray(), leaves.ToArray(), floatPadding?.ToArray());
    }

    private static void ReserveApexBvhVertexBudget(int floatCount, int packedCount, ApexBvhReadBudget budget)
    {
        // Both leaf encodings address the same stream using native Vector or PackedVector strides.
        long packedLimit = floatCount == 0 ? MaxDecodedCorners : 2L * MaxDecodedCorners;
        if (floatCount > MaxDecodedCorners || packedCount > packedLimit)
            throw new FormatException("Embedded Apex BVH exceeds available memory for vertices.");
        long bytes = floatCount * 12L + packedCount * 6L;
        if (bytes > ApexBvhMaxVertexBytes - budget.VertexBytes)
            throw new FormatException("Embedded Apex BVH exceeds the combined vertex stream budget.");
        budget.VertexBytes += (int)bytes;
    }

    private static void ReserveApexBvhFloatPaddingBudget(ApexBvhReadBudget budget)
    {
        const int EntryBytes = 40;
        if (EntryBytes > ApexBvhMaxVertexBytes - budget.VertexBytes)
            throw new FormatException("Embedded Apex BVH exceeds the combined vertex stream budget.");
        budget.VertexBytes += EntryBytes;
    }

    private static void ValidateApexBvhFloatPaddingReferences(IEnumerable<StudioApexBvhLeaf> leaves,
        IEnumerable<StudioApexBvhFloatBits> padding)
    {
        var nonFiniteVertices = new HashSet<int>(padding.Select(entry => entry.Component / 3));
        void CheckLeaf(StudioApexBvhLeaf leaf)
        {
            if (leaf.Kind == ApexBvhCompound)
            {
                foreach (var part in leaf.Parts!)
                    CheckLeaf(part.Primitive);
            }
            if (leaf.Kind is not (4 or 6))
                return;
            StudioApexBvhBatch batch = leaf.Batch!;
            int a = batch.VertexBlock * 1024;
            foreach (var polygon in batch.Polygons)
            {
                a += polygon.ADelta;
                if (nonFiniteVertices.Contains(a) || nonFiniteVertices.Contains(a + 1 + polygon.BDelta)
                    || nonFiniteVertices.Contains(a + 1 + polygon.CDelta))
                    throw new FormatException("An Apex BVH polygon references a non-finite float vertex.");
            }
        }

        foreach (var leaf in leaves)
            CheckLeaf(leaf);
    }

    private static float[] ReadApexBvhVector(ModelInput buffer, int at)
    {
        Vector3 vector = buffer.Vec3(at);
        if (!float.IsFinite(vector.X) || !float.IsFinite(vector.Y) || !float.IsFinite(vector.Z))
            throw new FormatException("Invalid embedded Apex BVH vector.");
        return [vector.X, vector.Y, vector.Z];
    }

    private static void ValidateNativeApexBvhSelectors(short main, short trace, int groups)
    {
        if (main < -1 || main >= groups || trace < -1 || trace >= groups)
            throw new FormatException("Apex BVH selector references an invalid group.");
    }
    private static void WriteNativeApexBvh(ApexBuffer model, StudioApexBvhNative source, short main, short trace,
        StudioBone[] bones, int boneTable)
    {
        // Contents ids are bytes and surface ids are 12-bit batch fields; groups need at least one node
        // each, so their count is bounded by the shared node budget.
        if (source.Groups is null || source.Groups.Length < 1
            || source.Contents is null || source.Contents.Length is < 1 or > 256
            || source.Surfaces is null || source.Surfaces.Length is < 1 or > 4096
            || source.BoneGroups is null || source.BoneGroups.Length > bones.Length)
            throw new FormatException("Invalid authored Apex BVH table counts.");
        ValidateNativeApexBvhSelectors(main, trace, source.Groups.Length);
        Vector3 min = ApexBvhVector(source.Min);
        Vector3 max = ApexBvhVector(source.Max);
        if (min.X > max.X || min.Y > max.Y || min.Z > max.Z)
            throw new FormatException("Invalid authored Apex BVH model bounds.");

        var budget = new ApexBvhReadBudget();
        foreach (var group in source.Groups)
            ValidateNativeApexBvhGroup(group, source.Contents.Length, source.Surfaces.Length, budget);

        model.Align(64);
        int baseAt = model.Reserve(16 + source.Groups.Length * 32);
        int surfaces = model.Reserve(source.Surfaces.Length * 8);
        int masks = model.Reserve(source.Contents.Length * 4);
        int names = model.Length;
        for (int i = 0; i < source.Contents.Length; i++)
            model.Int(masks + i * 4, unchecked((int)source.Contents[i]));
        for (int i = 0; i < source.Surfaces.Length; i++)
        {
            StudioApexBvhSurface row = source.Surfaces[i];
            if (row is null || row.Contents >= source.Contents.Length || row.Name is null
                || row.Name.Length > 255 || row.Name.Any(char.IsControl))
                throw new FormatException("Invalid authored Apex BVH surface metadata.");
            int at = surfaces + i * 8;
            model.UShort(at, unchecked((ushort)row.Flags));
            model.Byte(at + 2, row.Id);
            model.Byte(at + 3, row.Contents);
            model.Int(at + 4, model.String(row.Name) - names);
        }
        model.Int(baseAt, masks - baseAt);
        model.Int(baseAt + 4, surfaces - baseAt);
        model.Int(baseAt + 8, names - baseAt);
        model.Int(baseAt + 12, source.Groups.Length);

        for (int groupIndex = 0; groupIndex < source.Groups.Length; groupIndex++)
        {
            StudioApexBvhGroup group = source.Groups[groupIndex];
            model.Align(16);
            int floatBytes = (group.FloatVertices?.Length ?? 0) * 4;
            int packedBytes = (group.PackedVertices?.Length ?? 0) * 2;
            int vertexAt = model.Reserve(Math.Max(floatBytes, packedBytes));
            if (group.PackedVertices is { } packedVertices)
            {
                for (int i = floatBytes / 2; i < packedVertices.Length; i++)
                    model.UShort(vertexAt + i * 2, packedVertices[i]);
            }
            if (group.FloatVertices is { } floatVertices)
            {
                int nextPadding = 0;
                for (int i = 0; i < floatVertices.Length; i++)
                {
                    uint bits = ApexBvhFloatComponentBits(floatVertices, i, group.FloatPadding, ref nextPadding);
                    model.Int(vertexAt + i * 4, unchecked((int)bits));
                }
            }

            model.Align(4);
            int leafAt = model.Length;
            var leafAddresses = new int[group.Leaves.Length];
            for (int i = 0; i < group.Leaves.Length; i++)
            {
                leafAddresses[i] = (model.Length - leafAt) / 4;
                WriteApexBvhLeaf(model, group.Leaves[i]);
            }
            model.Align(ApexBvhNodeBytes);
            int nodeAt = model.Reserve(group.Nodes.Length * ApexBvhNodeBytes);
            for (int i = 0; i < group.Nodes.Length; i++)
            {
                var node = group.Nodes[i];
                int at = nodeAt + i * ApexBvhNodeBytes;
                for (int j = 0; j < node.Bounds.Length; j++)
                    model.UShort(at + j * 2, unchecked((ushort)node.Bounds[j]));
                for (int j = 0; j < 4; j++)
                {
                    StudioApexBvhChild child = node.Children[j];
                    int address = child.Kind < 2 ? child.Index : leafAddresses[child.Index];
                    if ((uint)address >= 1 << 24)
                        throw new FormatException("Apex BVH child address exceeds the 24-bit native range.");
                    int attributes = j switch
                    {
                        0 => node.Contents,
                        1 => node.Padding,
                        2 => node.Children[0].Kind | (node.Children[1].Kind << 4),
                        _ => node.Children[2].Kind | (node.Children[3].Kind << 4)
                    };
                    model.Int(at + 48 + j * 4, attributes | (address << 8));
                }
            }
            int row = baseAt + 16 + groupIndex * 32;
            model.Int(row, group.Flags);
            model.Int(row + 4, nodeAt - baseAt);
            model.Int(row + 8, vertexAt - baseAt);
            model.Int(row + 12, leafAt - baseAt);
            model.Vec(row + 16, ApexBvhVector(group.Origin));
            model.Float(row + 28, group.Scale);
        }

        var boneIds = bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(item => item.Name, item => item.i, StringComparer.OrdinalIgnoreCase);
        var seen = new HashSet<int>();
        foreach (var binding in source.BoneGroups)
        {
            if (binding is null || binding.Bone is null
                || !boneIds.TryGetValue(binding.Bone, out int bone) || !seen.Add(bone)
                || (uint)binding.Group >= source.Groups.Length)
                throw new FormatException(
                    "Apex BVH bone binding is unknown, duplicated, or references a missing group.");
            model.Int(boneTable + bone * 184 + 0xb4, binding.Group);
        }

        model.Int(ApexBvhOffset, baseAt);
        model.UShort(ApexBvhOffset + 4, unchecked((ushort)main));
        model.UShort(ApexBvhOffset + 6, unchecked((ushort)trace));
        model.Vec(0x1f0, min);
        model.Vec(0x1fc, max);
    }

    private static void ValidateNativeApexBvhGroup(StudioApexBvhGroup group, int contentsCount,
        int surfaceCount, ApexBvhReadBudget budget)
    {
        if (group is null || group.Nodes is null || group.Leaves is null
            || group.Nodes.Length == 0 || group.Nodes.Length > ApexBvhMaxNodes - budget.Nodes
            || group.Leaves.Length == 0 || group.Leaves.Length > MaxDecodedCorners - budget.Leaves)
            throw new FormatException("Invalid authored Apex BVH group counts.");
        ApexBvhVector(group.Origin);
        if (!(group.Scale > 0) || !float.IsFinite(group.Scale) || !float.IsFinite(group.Scale * 65536))
            throw new FormatException("Invalid authored Apex BVH group scale.");
        int floatCount = (group.FloatVertices?.Length ?? 0) / 3;
        int packedCount = (group.PackedVertices?.Length ?? 0) / 3;
        ReserveApexBvhVertexBudget(floatCount, packedCount, budget);
        if ((group.FloatVertices?.Length ?? 0) % 3 != 0
            || (group.PackedVertices?.Length ?? 0) % 3 != 0
            || group.FloatVertices?.Any(value => !float.IsFinite(value)) == true)
            throw new FormatException("Invalid authored Apex BVH vertex stream.");

        budget.Nodes += group.Nodes.Length;
        byte[] nodeState = new byte[group.Nodes.Length];
        bool[] usedLeaves = new bool[group.Leaves.Length];
        void Visit(int at, int depth)
        {
            if (depth >= 64 || nodeState[at] == 1)
                throw new FormatException("An authored Apex BVH tree is cyclic or excessively deep.");
            if (nodeState[at] == 2)
                return;
            nodeState[at] = 1;
            var node = group.Nodes[at];
            if (node is null || node.Bounds is not { Length: 24 } || node.Children is not { Length: 4 }
                || node.Contents >= contentsCount)
                throw new FormatException("Invalid authored Apex BVH node.");
            for (int i = 0; i < 4; i++)
            {
                var child = node.Children[i];
                if (child is null || child.Index < 0 || child.Index >= 1 << 24)
                    throw new FormatException("Invalid authored Apex BVH child address.");
                if (child.Kind == 1)
                    continue;
                for (int axis = 0; axis < 3; axis++)
                    if (node.Bounds[axis * 8 + i] > node.Bounds[axis * 8 + i + 4])
                        throw new FormatException("Invalid authored Apex BVH bounds for an active child.");
                if (child.Kind == 0)
                {
                    if (child.Index >= group.Nodes.Length)
                        throw new FormatException("Apex BVH child references a missing node.");
                    Visit(child.Index, depth + 1);
                    continue;
                }
                if (child.Kind is < 3 or > 8 || child.Index >= group.Leaves.Length
                    || group.Leaves[child.Index]?.Kind != child.Kind)
                    throw new FormatException("Apex BVH child references a missing or mismatched primitive.");
                usedLeaves[child.Index] = true;
            }
            nodeState[at] = 2;
        }
        Visit(0, 0);
        if (nodeState.Any(value => value == 0) || usedLeaves.Any(value => !value))
            throw new FormatException("Authored Apex BVH trees must use all declared nodes and primitives.");
        foreach (var leaf in group.Leaves)
            ValidateNativeApexBvhLeaf(leaf, floatCount, packedCount, contentsCount, surfaceCount, budget, 0);
        ValidateApexBvhVertexAlias(group, budget);
    }

    private static uint ApexBvhFloatComponentBits(float[] values, int component, StudioApexBvhFloatBits[]? padding,
        ref int nextPadding)
    {
        if (padding is not null && nextPadding < padding.Length && padding[nextPadding].Component == component)
            return padding[nextPadding++].Bits;
        return BitConverter.SingleToUInt32Bits(values[component]);
    }

    private static void ValidateApexBvhVertexAlias(StudioApexBvhGroup group, ApexBvhReadBudget budget)
    {
        float[] floats = group.FloatVertices ?? [];
        if (group.FloatPadding is { Length: > 0 } padding)
        {
            int previous = -1;
            foreach (var entry in padding)
            {
                ReserveApexBvhFloatPaddingBudget(budget);
                if (entry is null || entry.Component <= previous || entry.Component >= floats.Length
                    || BitConverter.SingleToUInt32Bits(floats[entry.Component]) != 0
                    || float.IsFinite(BitConverter.UInt32BitsToSingle(entry.Bits)))
                    throw new FormatException("Invalid authored Apex BVH float padding bit pattern.");
                previous = entry.Component;
            }
            ValidateApexBvhFloatPaddingReferences(group.Leaves, padding);
        }

        if (group.PackedVertices is not { } packed)
            return;
        int nextPadding = 0;
        int overlap = Math.Min(floats.Length, packed.Length / 2);
        for (int i = 0; i < overlap; i++)
        {
            uint bits = ApexBvhFloatComponentBits(floats, i, group.FloatPadding, ref nextPadding);
            if ((ushort)bits != packed[i * 2])
                throw new FormatException($"Apex BVH shared vertex encodings disagree at byte {i * 4}.");
            if ((ushort)(bits >> 16) != packed[i * 2 + 1])
                throw new FormatException($"Apex BVH shared vertex encodings disagree at byte {i * 4 + 2}.");
        }
        if (packed.Length % 2 != 0 && overlap < floats.Length
            && (ushort)ApexBvhFloatComponentBits(floats, overlap, group.FloatPadding, ref nextPadding) != packed[^1])
            throw new FormatException($"Apex BVH shared vertex encodings disagree at byte {overlap * 4}.");
    }

    private static void ValidateNativeApexBvhLeaf(StudioApexBvhLeaf leaf, int floatCount, int packedCount,
        int contentsCount, int surfaceCount, ApexBvhReadBudget budget, int depth)
    {
        if (leaf is null || depth >= 16 || ++budget.Leaves > MaxDecodedCorners)
            throw new FormatException("Invalid authored Apex BVH leaf count or depth.");
        if (leaf.Kind == ApexBvhCompound)
        {
            if (leaf.Batch is not null || leaf.Convex is not null || leaf.Parts is not { Length: >= 1 })
                throw new FormatException("Invalid authored Apex BVH compound primitive.");
            foreach (var part in leaf.Parts)
            {
                if (part is null || part.Contents >= contentsCount)
                    throw new FormatException("Invalid authored Apex BVH compound contents.");
                ValidateNativeApexBvhLeaf(part.Primitive, floatCount, packedCount, contentsCount, surfaceCount,
                    budget, depth + 1);
            }
            return;
        }
        if (leaf.Kind == 8)
        {
            StudioApexBvhConvex? shape = leaf.Convex;
            if (leaf.Batch is not null || leaf.Parts is not null || shape is null
                || shape.Vertices is not { Length: >= 12 and <= 765 } || shape.Vertices.Length % 3 != 0
                || shape.Faces is not { Length: >= 12 and <= 765 } || shape.Faces.Length % 3 != 0
                || shape.Triangles is not { Length: <= 255 } || shape.Quads is not { Length: <= 255 }
                || shape.Triangles.Length + shape.Quads.Length == 0
                || !(shape.Scale > 0) || !float.IsFinite(shape.Scale * 65536))
                throw new FormatException("Invalid authored Apex BVH convex primitive.");
            ApexBvhVector(shape.Origin);
            int vertices = shape.Vertices.Length / 3;
            for (int i = 0; i < shape.Faces.Length; i += 3)
            {
                int a = shape.Faces[i];
                int b = shape.Faces[i + 1];
                int c = shape.Faces[i + 2];
                if (a >= vertices || b >= vertices || c >= vertices || a == b || b == c || c == a)
                    throw new FormatException("Apex BVH convex face does not reference three distinct vertices.");
            }
            foreach (var batch in shape.Triangles)
                ValidateApexBvhBatch(batch, false, vertices, surfaceCount, budget);
            foreach (var batch in shape.Quads)
                ValidateApexBvhBatch(batch, true, vertices, surfaceCount, budget);
            return;
        }
        if (leaf.Kind is < 4 or > 7 || leaf.Convex is not null || leaf.Parts is not null)
            throw new FormatException("Invalid authored Apex BVH polygon primitive.");
        ValidateApexBvhBatch(leaf.Batch, leaf.Kind is 6 or 7, leaf.Kind is 5 or 7 ? packedCount : floatCount,
            surfaceCount, budget);
    }

    private static void ValidateApexBvhBatch(StudioApexBvhBatch? batch, bool quad, int vertexCount, int surfaceCount,
        ApexBvhReadBudget budget)
    {
        if (batch is null || (uint)batch.Surface >= surfaceCount || (uint)batch.VertexBlock > ushort.MaxValue
            || batch.Polygons is not { Length: >= 1 and <= 16 })
            throw new FormatException("Invalid authored Apex BVH polygon batch.");
        budget.Polygons += batch.Polygons.Length * (quad ? 2 : 1);
        if (budget.Polygons > MaxDecodedCorners / 3)
            throw new FormatException("Authored Apex BVH exceeds the polygon budget.");
        int vertex = batch.VertexBlock * 1024;
        int maxA = quad ? 1023 : 2047;
        int mask = quad ? 15 : 7;
        foreach (var polygon in batch.Polygons)
        {
            if (polygon is null || (uint)polygon.ADelta > maxA || (uint)polygon.BDelta > 511
                || (uint)polygon.CDelta > 511 || polygon.EdgeMask > mask)
                throw new FormatException("Invalid authored Apex BVH packed polygon fields.");
            vertex += polygon.ADelta;
            if (vertex + 1 + Math.Max(polygon.BDelta, polygon.CDelta) >= vertexCount)
                throw new FormatException("Authored Apex BVH polygon references a missing vertex.");
        }
    }

    private static Vector3 ApexBvhVector(float[]? vector)
    {
        if (vector is not { Length: 3 } || vector.Any(value => !float.IsFinite(value)))
            throw new FormatException("Invalid authored Apex BVH vector.");
        return new Vector3(vector[0], vector[1], vector[2]);
    }

    private static void WriteApexBvhLeaf(ApexBuffer model, StudioApexBvhLeaf leaf)
    {
        if (leaf.Parts is { } parts)
        {
            int at = model.Reserve(4 + parts.Length * 4);
            model.Int(at, parts.Length);
            for (int i = 0; i < parts.Length; i++)
            {
                int from = model.Length;
                WriteApexBvhLeaf(model, parts[i].Primitive);
                int words = (model.Length - from) / 4;
                if ((uint)words > ushort.MaxValue)
                    throw new FormatException("Authored Apex BVH compound constituent exceeds its 16-bit word length.");
                int row = at + 4 + i * 4;
                model.Byte(row, parts[i].Contents);
                model.Byte(row + 1, (byte)parts[i].Primitive.Kind);
                model.UShort(row + 2, (ushort)words);
            }
            return;
        }
        if (leaf.Convex is { } shape)
        {
            int rawBytes = shape.Vertices.Length * 2 + shape.Faces.Length;
            int at = model.Reserve(20 + ((rawBytes + 3) & ~3));
            model.Byte(at, (byte)(shape.Vertices.Length / 3));
            model.Byte(at + 1, (byte)(shape.Faces.Length / 3));
            model.Byte(at + 2, (byte)shape.Triangles.Length);
            model.Byte(at + 3, (byte)shape.Quads.Length);
            model.Vec(at + 4, ApexBvhVector(shape.Origin));
            model.Float(at + 16, shape.Scale);
            for (int i = 0; i < shape.Vertices.Length; i++)
                model.UShort(at + 20 + i * 2, shape.Vertices[i]);
            for (int i = 0; i < shape.Faces.Length; i++)
                model.Byte(at + 20 + shape.Vertices.Length * 2 + i, shape.Faces[i]);
            foreach (var batch in shape.Triangles)
                WriteApexBvhBatch(model, batch, 11);
            foreach (var batch in shape.Quads)
                WriteApexBvhBatch(model, batch, 10);
            return;
        }
        WriteApexBvhBatch(model, leaf.Batch!, leaf.Kind is 6 or 7 ? 10 : 11);
    }

    private static void WriteApexBvhBatch(ApexBuffer model, StudioApexBvhBatch batch, int firstBits)
    {
        int at = model.Reserve(4 + batch.Polygons.Length * 4);
        model.Int(at, batch.Surface | ((batch.Polygons.Length - 1) << 12) | (batch.VertexBlock << 16));
        for (int i = 0; i < batch.Polygons.Length; i++)
        {
            var polygon = batch.Polygons[i];
            model.Int(at + 4 + i * 4, polygon.ADelta | (polygon.BDelta << firstBits)
                | (polygon.CDelta << (firstBits + 9)) | (polygon.EdgeMask << (firstBits + 18)));
        }
    }
}

