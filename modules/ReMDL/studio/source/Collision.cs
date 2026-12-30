using System.Buffers.Binary;
using System.Globalization;
using System.Text;

sealed record StudioCollisionHull(Vector3[] Vertices, int[] Indices, int Bone = 0);
sealed record StudioCollision(StudioCollisionHull[] Hulls, float Mass = 1f, StudioRagdoll? Ragdoll = null,
    CollisionTextBlock[]? TextBlocks = null);

static partial class StudioCompiler
{
    private const int ApexPhyHeaderSize = 20;
    private const int PhyRelocationHeaderSize = 32;
    private const int PhySolidSize = 144;
    private const int PhyHullSize = 64;
    private const int PhyFaceSize = 32;
    private const int PhyEdgeSize = 4;
    private const int PhyMaxHulls = 256;

    private static StudioCollision DecodeApexCollision(ModelInput phy, StudioBone[] bones)
    {
        if (bones.Length == 0)
            throw new FormatException("A collision mesh requires a model skeleton.");
        if (phy.I32(0) != ApexPhyHeaderSize || phy.I32(4) != 1)
            throw new NotSupportedException("Expected an Apex Season 3 Respawn physics file.");
        int solidCount = phy.I32(8);
        if (solidCount is < 1 or > PhyMaxHulls)
            throw new FormatException("Invalid Apex physics solid count.");
        int properties = phy.I32(16);
        if (properties <= ApexPhyHeaderSize + PhyRelocationHeaderSize || properties >= phy.Length)
            throw new FormatException("Invalid Apex physics property offset.");
        ModelInput body = phy.Slice(ApexPhyHeaderSize, properties - ApexPhyHeaderSize);
        if (body.U64(8) != (ulong)solidCount || body.U64(24) != (ulong)body.Length)
            throw new FormatException("Invalid Apex physics solid table header.");
        int solids = PhyOffset(body, 0, solidCount * PhySolidSize);
        var (mass, ragdoll, blocks) = ReadRagdollProperties(PhyProperties(phy, properties), bones, solidCount);
        if (ragdoll is null && solidCount != 1)
            throw new FormatException("Multi-solid Apex PHY has no ragdoll properties.");
        if (ragdoll is not null && ragdoll.Solids.Length != solidCount)
            throw new FormatException("Apex physics properties do not cover every solid.");
        ValidateCollisionMass(mass);

        var output = new List<StudioCollisionHull>();
        for (int i = 0; i < solidCount; i++)
        {
            int solid = solids + i * PhySolidSize;
            int count = PhyCount(body, solid + 8, 1, PhyMaxHulls);
            if (count > PhyMaxHulls - output.Count)
                throw new FormatException("Apex physics exceeds the combined hull limit.");
            int hulls = PhyOffset(body, solid, count * PhyHullSize);
            int bone = ragdoll?.Solids[i].Bone ?? 0;
            Matrix4x4 toModel = ragdoll is null ? Matrix4x4.Identity : CollisionBoneToModel(bones, bone);
            for (int j = 0; j < count; j++)
                output.Add(DecodeApexHull(body, hulls + j * PhyHullSize, bone, toModel));
        }
        return new StudioCollision(output.ToArray(), mass, ragdoll, blocks);
    }

    private static StudioCollisionHull DecodeApexHull(ModelInput body, int hull, int bone, Matrix4x4 toModel)
    {
        int vertexCount = PhyCount(body, hull + 0x18, 4, byte.MaxValue);
        int faceCount = PhyCount(body, hull + 0x28, 4, byte.MaxValue);
        int edgeCount = PhyCount(body, hull + 0x38, 6, byte.MaxValue * PhyFaceSize / 2);
        int vertexTable = PhyOffset(body, hull + 0x10, vertexCount * 12);
        int faceTable = PhyOffset(body, hull + 0x20, faceCount * PhyFaceSize);
        int edgeTable = PhyOffset(body, hull + 0x30, edgeCount * PhyEdgeSize);
        var vertices = new Vector3[vertexCount];
        for (int j = 0; j < vertexCount; j++)
        {
            vertices[j] = body.Vec3(vertexTable + j * 12);
            CheckCollisionVertex(vertices[j]);
        }
        var indices = new List<int>(faceCount * 6);
        for (int j = 0; j < faceCount; j++)
        {
            int at = faceTable + j * PhyFaceSize;
            int first = body.U8(at);
            int previous = body.U8(at + 1);
            if (first >= vertexCount || previous >= vertexCount || previous == first)
                throw new FormatException("Invalid Apex physics polygon index.");
            int corners = 2;
            while (corners < PhyFaceSize)
            {
                int current = body.U8(at + corners);
                if (current == byte.MaxValue)
                    break;
                if (current >= vertexCount || current == previous || current == first)
                    throw new FormatException("Invalid Apex physics polygon index.");
                indices.Add(first);
                indices.Add(previous);
                indices.Add(current);
                previous = current;
                corners++;
            }
            if (corners < 3)
                throw new FormatException("Apex physics polygon has fewer than three vertices.");
        }
        for (int j = 0; j < edgeCount; j++)
        {
            int at = edgeTable + j * PhyEdgeSize;
            if (body.U8(at) >= vertexCount || body.U8(at + 1) >= vertexCount
                || body.U8(at + 2) >= faceCount || body.U8(at + 3) >= faceCount)
                throw new FormatException("Invalid Apex physics edge reference.");
        }
        for (int i = 0; i < vertices.Length; i++)
        {
            vertices[i] = Vector3.Transform(vertices[i], toModel);
            CheckCollisionVertex(vertices[i]);
        }
        return new StudioCollisionHull(vertices, indices.ToArray(), bone);
    }

    private sealed record ApexCollisionPlane(Vector3 Normal, Vector3 Point, List<(int A, int B, int C)> Triangles);
    private sealed record ApexCollisionShape(Vector3[] Vertices, int[][] Faces,
        (byte A, byte B, byte Left, byte Right)[] Edges, Vector3 Center, float Radius, float Volume,
        Vector3 InertiaX, Vector3 InertiaY, Vector3 InertiaZ, Vector3 Min, Vector3 Max);

    private sealed record ApexCollisionSolidShape(ApexCollisionShape[] Hulls, float Volume, Vector3 Center,
        Vector3 Min, Vector3 Max, Vector3 InertiaX, Vector3 InertiaY, Vector3 InertiaZ);

    private static byte[] EncodeApexCollision(StudioCollision collision, StudioBone[]? bones = null)
    {
        ValidateCollisionMass(collision.Mass);
        if (collision.Hulls.Length is < 1 or > PhyMaxHulls)
            throw new NotSupportedException("Apex Season 3 collision requires 1–256 convex hulls.");

        ApexCollisionSolidShape[] shapes;
        if (collision.Ragdoll is not { } ragdoll)
        {
            if (collision.Hulls.Any(hull => hull.Bone != 0))
                throw new FormatException("A nonarticulated Apex collision solid must use the root bone.");
            shapes = [BuildApexSolid(collision.Hulls)];
        }
        else
        {
            if (bones is null || ragdoll.Solids.Length is < 1 or > PhyMaxHulls)
                throw new FormatException("An Apex ragdoll needs a skeleton and solid definitions.");
            if (ragdoll.Solids.Select(solid => solid.Bone).Distinct().Count() != ragdoll.Solids.Length)
                throw new FormatException("Apex ragdoll has duplicate solid bones.");
            var hullsByBone = collision.Hulls.GroupBy(hull => hull.Bone)
                .ToDictionary(group => group.Key, group => group.ToArray());
            shapes = new ApexCollisionSolidShape[ragdoll.Solids.Length];
            for (int i = 0; i < shapes.Length; i++)
            {
                int bone = ragdoll.Solids[i].Bone;
                if (!hullsByBone.Remove(bone, out var hulls))
                    throw new FormatException("An Apex ragdoll solid has no hull.");
                Matrix4x4 toModel = CollisionBoneToModel(bones, bone);
                if (!Matrix4x4.Invert(toModel, out Matrix4x4 local))
                    throw new FormatException("An Apex physics solid has a singular bone transform.");
                var boneHulls = hulls.Select(hull => new StudioCollisionHull(
                        hull.Vertices.Select(vertex => Vector3.Transform(vertex, local)).ToArray(), hull.Indices, bone))
                    .ToArray();
                shapes[i] = BuildApexSolid(boneHulls);
            }
            if (hullsByBone.Count != 0)
                throw new FormatException("Some Apex physics hulls do not belong to a declared ragdoll solid.");
        }

        int bodySize = checked(PhyRelocationHeaderSize + PhySolidSize * shapes.Length + shapes.Sum(solid =>
            solid.Hulls.Sum(shape => PhyHullSize + shape.Vertices.Length * 12
                + shape.Faces.Length * PhyFaceSize + shape.Edges.Length * PhyEdgeSize)));
        int properties = ApexPhyHeaderSize + bodySize;
        string text;
        if (collision.Ragdoll is not null)
            text = WriteRagdollProperties(collision, bones!, shapes.Select(shape => shape.Volume).ToArray());
        else
            text = string.Create(CultureInfo.InvariantCulture,
                $"solid {{\n\"index\" \"0\"\n\"name\" \"collision\"\n\"mass\" \"{collision.Mass:R}\"\n" +
                $"\"surfaceprop\" \"default\"\n\"damping\" \"0\"\n\"rotdamping\" \"0\"\n\"inertia\" \"1\"\n" +
                $"\"volume\" \"{shapes[0].Volume:R}\"\n}}\neditparams {{\n\"rootname\" \"\"\n" +
                $"\"totalmass\" \"{collision.Mass:R}\"\n\"concave\" \"{(shapes[0].Hulls.Length > 1 ? 1 : 0)}\"\n}}\n");
        text += WriteCollisionText(collision.TextBlocks, apex: true);
        byte[] body = new byte[properties + Encoding.ASCII.GetByteCount(text) + 1];
        void Int(int at, int value) => BinaryPrimitives.WriteInt32LittleEndian(body.AsSpan(at, 4), value);
        void Word(int at, int value) =>
            BinaryPrimitives.WriteInt64LittleEndian(body.AsSpan(ApexPhyHeaderSize + at, 8), value);
        void Float(int at, float value) => Int(ApexPhyHeaderSize + at, BitConverter.SingleToInt32Bits(value));
        void Vector(int at, Vector3 value)
        {
            Float(at, value.X); Float(at + 4, value.Y); Float(at + 8, value.Z);
        }

        Int(0, ApexPhyHeaderSize);
        Int(4, 1);
        Int(8, shapes.Length);
        Int(16, properties);
        Word(0, PhyRelocationHeaderSize);
        Word(8, shapes.Length);
        Word(24, bodySize);
        int data = PhyRelocationHeaderSize + PhySolidSize * shapes.Length;
        for (int solidIndex = 0; solidIndex < shapes.Length; solidIndex++)
        {
            ApexCollisionSolidShape shape = shapes[solidIndex];
            int solid = PhyRelocationHeaderSize + solidIndex * PhySolidSize;
            Word(solid, data);
            Word(solid + 8, shape.Hulls.Length);
            Float(solid + 0x10, 1f);
            Vector(solid + 0x20, shape.Center);
            Vector(solid + 0x30, shape.InertiaX);
            Vector(solid + 0x40, shape.InertiaY);
            Vector(solid + 0x50, shape.InertiaZ);
            Vector(solid + 0x60, shape.Center);
            Vector(solid + 0x70, shape.Min);
            Vector(solid + 0x7c, shape.Max);
            int convex = data;
            data += PhyHullSize * shape.Hulls.Length;
            foreach (ApexCollisionShape hull in shape.Hulls)
            {
                int vertices = data;
                int faces = vertices + hull.Vertices.Length * 12;
                int edges = faces + hull.Faces.Length * PhyFaceSize;
                Vector(convex, hull.Center);
                Float(convex + 0x0c, hull.Radius);
                Word(convex + 0x10, vertices);
                Word(convex + 0x18, hull.Vertices.Length);
                Word(convex + 0x20, faces);
                Word(convex + 0x28, hull.Faces.Length);
                Word(convex + 0x30, edges);
                Word(convex + 0x38, hull.Edges.Length);
                for (int i = 0; i < hull.Vertices.Length; i++)
                    Vector(vertices + i * 12, hull.Vertices[i]);
                for (int i = 0; i < hull.Faces.Length; i++)
                {
                    Span<byte> face = body.AsSpan(ApexPhyHeaderSize + faces + i * PhyFaceSize, PhyFaceSize);
                    face.Fill(byte.MaxValue);
                    for (int j = 0; j < hull.Faces[i].Length; j++)
                        face[j] = (byte)hull.Faces[i][j];
                }
                for (int i = 0; i < hull.Edges.Length; i++)
                {
                    int at = ApexPhyHeaderSize + edges + i * PhyEdgeSize;
                    (body[at], body[at + 1], body[at + 2], body[at + 3]) = hull.Edges[i];
                }
                convex += PhyHullSize;
                data = edges + hull.Edges.Length * PhyEdgeSize;
            }
        }
        Encoding.ASCII.GetBytes(text, body.AsSpan(properties));
        return body;
    }

    private static ApexCollisionSolidShape BuildApexSolid(StudioCollisionHull[] hulls)
    {
        // Moving a hull into the space of its bone rounds its points, which can bend a flat face. The hull is then built
        // again from the moved points.
        ApexCollisionShape[] shapes = hulls
            .Select(hull => IsConvexHull(hull) ? hull
                : ConvexCollisionHull(hull.Indices.Select(index => hull.Vertices[index]).ToArray(), hull.Bone))
            .OfType<StudioCollisionHull>().Select(BuildApexCollisionShape).ToArray();
        if (shapes.Length == 0)
            throw new FormatException("A collision solid has no volume.");
        double volume = shapes.Sum(shape => (double)shape.Volume);
        Vector3 MassAverage(Func<ApexCollisionShape, Vector3> get)
        {
            Vector3 sum = default;
            foreach (ApexCollisionShape shape in shapes)
                sum += get(shape) * (float)(shape.Volume / volume);
            return sum;
        }
        return new ApexCollisionSolidShape(shapes, (float)volume, MassAverage(shape => shape.Center),
            shapes.Select(shape => shape.Min).Aggregate(Vector3.Min),
            shapes.Select(shape => shape.Max).Aggregate(Vector3.Max),
            MassAverage(shape => shape.InertiaX), MassAverage(shape => shape.InertiaY),
            MassAverage(shape => shape.InertiaZ));
    }

    private static ApexCollisionShape BuildApexCollisionShape(StudioCollisionHull hull)
    {
        if (hull.Vertices.Length is < 4 or > byte.MaxValue || hull.Indices.Length is < 12 or > 1536
            || hull.Indices.Length % 3 != 0)
            throw new FormatException("Apex convex collision requires 4–255 vertices and 4–512 triangles.");
        if (hull.Vertices.Distinct().Count() != hull.Vertices.Length
            || hull.Indices.Distinct().Count() != hull.Vertices.Length)
            throw new FormatException("Apex collision hull must use distinct referenced vertices.");
        Vector3 min = hull.Vertices[0], max = min, mean = default;
        foreach (Vector3 vertex in hull.Vertices)
        {
            CheckCollisionVertex(vertex);
            min = Vector3.Min(min, vertex);
            max = Vector3.Max(max, vertex);
            mean += vertex;
        }
        mean /= hull.Vertices.Length;
        float scale = (max - min).Length();
        float tolerance = MathF.Max(1.0e-5f, 1.0e-6f * scale);
        var planes = new List<ApexCollisionPlane>();
        var adjacency = new Dictionary<(int A, int B), int>();
        for (int i = 0; i < hull.Indices.Length; i += 3)
        {
            int a = hull.Indices[i], b = hull.Indices[i + 1], c = hull.Indices[i + 2];
            if ((uint)a >= hull.Vertices.Length || (uint)b >= hull.Vertices.Length || (uint)c >= hull.Vertices.Length)
                throw new FormatException("Apex collision triangle references a missing vertex.");
            Vector3 p = hull.Vertices[a];
            Vector3 normal = Vector3.Cross(hull.Vertices[b] - p, hull.Vertices[c] - p);
            if (normal.LengthSquared() <= tolerance * tolerance)
                throw new FormatException("Apex collision hull contains a degenerate triangle.");
            normal = Vector3.Normalize(normal);
            if (Vector3.Dot(normal, mean - p) > 0)
            {
                (b, c) = (c, b);
                normal = -normal;
            }
            if (Vector3.Dot(normal, p - mean) <= tolerance ||
                hull.Vertices.Any(vertex => Vector3.Dot(normal, vertex - p) > tolerance))
                throw new NotSupportedException("Apex collision requires one closed convex hull.");
            foreach (var edge in new[] { (a, b), (b, c), (c, a) })
                if (!adjacency.TryAdd(edge, i / 3))
                    throw new FormatException("Apex hull contains duplicate directed edges.");
            var plane = planes.Find(x => Vector3.Dot(x.Normal, normal) > 0.9999995f
                && Vector3.Dot(x.Normal, p - x.Point) is var distance && MathF.Abs(distance) <= tolerance
                && MathF.Abs(Vector3.Dot(x.Normal, hull.Vertices[b] - x.Point)) <= tolerance
                && MathF.Abs(Vector3.Dot(x.Normal, hull.Vertices[c] - x.Point)) <= tolerance);
            if (plane is null)
            {
                plane = new ApexCollisionPlane(normal, p, []);
                planes.Add(plane);
            }
            plane.Triangles.Add((a, b, c));
        }
        if (adjacency.Keys.Any(edge => !adjacency.ContainsKey((edge.B, edge.A))))
            throw new FormatException("Apex hull has open or nonmanifold edges.");
        if (planes.Count is < 4 or > byte.MaxValue)
            throw new FormatException("Apex hull exceeds its convex face layout.");
        var fullFaces = planes.Select(ApexCollisionFace).ToArray();
        var faceEdges = new Dictionary<(int A, int B), int>();
        for (int face = 0; face < fullFaces.Length; face++)
        {
            int[] polygon = fullFaces[face];
            for (int i = 0; i < polygon.Length; i++)
                if (!faceEdges.TryAdd((polygon[i], polygon[(i + 1) % polygon.Length]), face))
                    throw new FormatException("Apex hull has duplicate polygon edges.");
        }
        var edges = new List<(byte A, byte B, byte Left, byte Right)>();
        foreach (var (edge, left) in faceEdges)
        {
            if (!faceEdges.TryGetValue((edge.B, edge.A), out int right))
                throw new FormatException("Apex hull has an unpaired polygon edge.");
            if (left < right)
                edges.Add(((byte)edge.A, (byte)edge.B, (byte)left, (byte)right));
        }
        var (center, volume, inertiaX, inertiaY, inertiaZ) = ComputeApexMassProperties(hull.Vertices, planes, mean);
        float radius = planes.Min(plane => Vector3.Dot(plane.Normal, plane.Point - center));
        if (!float.IsFinite(radius) || radius <= tolerance)
            throw new FormatException("Apex collision hull has no positive interior radius.");
        return new ApexCollisionShape(hull.Vertices, fullFaces, edges.ToArray(), center, radius, volume,
            inertiaX, inertiaY, inertiaZ, min, max);
    }

    private static int[] ApexCollisionFace(ApexCollisionPlane plane)
    {
        var boundary = new HashSet<(int A, int B)>();
        foreach (var (a, b, c) in plane.Triangles)
        {
            foreach (var edge in new[] { (A: a, B: b), (A: b, B: c), (A: c, B: a) })
            {
                if (!boundary.Remove((edge.B, edge.A)) && !boundary.Add(edge))
                    throw new FormatException("Invalid coplanar Apex collision triangles.");
            }
        }
        if (boundary.Count is < 3 or > PhyFaceSize)
            throw new FormatException("Apex hull faces require 3–32 boundary vertices.");
        var next = new Dictionary<int, int>();
        foreach (var edge in boundary)
            if (!next.TryAdd(edge.A, edge.B))
                throw new FormatException("Apex hull face boundary branches.");
        int start = next.Keys.Min();
        int current = start;
        var polygon = new List<int>(boundary.Count);
        while (next.Remove(current, out int end))
        {
            polygon.Add(current);
            current = end;
        }
        if (current != start || polygon.Count != boundary.Count)
            throw new FormatException("Apex hull face has a disconnected boundary.");
        return polygon.ToArray();
    }

    private static (Vector3 Center, float Volume, Vector3 X, Vector3 Y, Vector3 Z) ComputeApexMassProperties(
        Vector3[] vertices, List<ApexCollisionPlane> planes, Vector3 interior)
    {
        double volume = 0;
        var moment = new double[3];
        var product = new double[3, 3];
        foreach (var plane in planes)
        {
            foreach (var (ia, ib, ic) in plane.Triangles)
            {
                Vector3 a = vertices[ia], b = vertices[ib], c = vertices[ic];
                double v = Vector3.Dot(a - interior, Vector3.Cross(b - interior, c - interior)) / 6d;
                volume += v;
                for (int x = 0; x < 3; x++)
                {
                    double vx = (double)a[x] + b[x] + c[x] + interior[x];
                    moment[x] += v * vx / 4;
                    for (int y = x; y < 3; y++)
                    {
                        double vy = (double)a[y] + b[y] + c[y] + interior[y];
                        double pairs = (double)a[x] * a[y] + (double)b[x] * b[y]
                            + (double)c[x] * c[y] + (double)interior[x] * interior[y];
                        product[x, y] += v * (vx * vy + pairs) / 20;
                    }
                }
            }
        }
        if (!double.IsFinite(volume) || volume <= 0)
            throw new FormatException("Apex collision hull has no positive volume.");
        Vector3 center = new((float)(moment[0] / volume), (float)(moment[1] / volume),
            (float)(moment[2] / volume));
        float ixx = (float)((product[1, 1] + product[2, 2]) / volume);
        float iyy = (float)((product[0, 0] + product[2, 2]) / volume);
        float izz = (float)((product[0, 0] + product[1, 1]) / volume);
        float ixy = (float)(-product[0, 1] / volume);
        float ixz = (float)(-product[0, 2] / volume);
        float iyz = (float)(-product[1, 2] / volume);
        return (center, (float)volume, new(ixx, ixy, ixz), new(ixy, iyy, iyz), new(ixz, iyz, izz));
    }

    private static int PhyCount(ModelInput file, int at, int min, int max)
    {
        ulong count = file.U64(at);
        if (count < (ulong)min || count > (ulong)max)
            throw new FormatException("Invalid Apex physics record count.");
        return (int)count;
    }

    private static int PhyOffset(ModelInput file, int at, int size)
    {
        ulong raw = file.U64(at);
        if (raw is < PhyRelocationHeaderSize or > int.MaxValue)
            throw new FormatException("Invalid Apex physics data offset.");
        int offset = (int)raw;
        file.Check(offset, size);
        return offset;
    }

    private static string PhyProperties(ModelInput file, int at)
    {
        // Scan to the terminator or the end of the file; the text length is defined by the data, not a cap.
        int end = file.Length;
        var data = new StringBuilder(Math.Min(end - at, 4096));
        for (int i = at; i < end; i++)
        {
            byte value = file.U8(i);
            if (value == 0)
                return data.ToString();
            if (value > 126 || (value < 32 && value is not (9 or 10 or 13)))
                throw new FormatException("Apex physics properties contain invalid text.");
            data.Append((char)value);
        }
        throw new FormatException("Apex physics properties are not terminated.");
    }

    private static void CheckCollisionVertex(Vector3 value)
    {
        if (!float.IsFinite(value.X) || !float.IsFinite(value.Y) || !float.IsFinite(value.Z)
            || MathF.Max(MathF.Abs(value.X), MathF.Max(MathF.Abs(value.Y), MathF.Abs(value.Z))) > 1_000_000)
            throw new FormatException("Invalid collision vertex.");
    }

    private static void ValidateCollisionMass(float mass)
    {
        if (!float.IsFinite(mass) || mass <= 0)
            throw new FormatException("Collision mass must be finite and positive.");
    }
}
