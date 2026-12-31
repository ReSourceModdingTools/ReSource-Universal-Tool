static partial class StudioCompiler
{
    private const float TfInchToMeter = 0.0254f;
    private const int TfPhyHeaderBytes = 16;
    private const int TfCompactHeaderBytes = 32;
    private const int TfLegacyHeaderBytes = 48;
    private const int TfPhysicsTriangleBytes = 16;
    private const int TfPhysicsNodeBytes = 28;
    // IVP compact triangles store 12-bit triangle/pierce indices and 16-bit point indices.
    private const int TfMaxCompactTriangles = 1 << 12;
    private const int TfMaxCompactPoints = 1 << 16;

    private static Vector3 TfIvpPoint(Vector3 point) => new Vector3(point.X, -point.Z, point.Y) * TfInchToMeter;
    private static Vector3 TfModelPoint(Vector3 point) => new Vector3(point.X, point.Z, -point.Y) / TfInchToMeter;

    private static byte[] EncodeTfCollision(StudioCollision model, StudioBone[] bones)
    {
        if (!float.IsFinite(model.Mass) || model.Mass <= 0)
            throw new FormatException("TF|2 collision mass must be finite and positive.");

        bool articulated = model.Ragdoll is not null;
        StudioCollisionHull[][] ordered;
        if (model.Ragdoll is { } ragdoll)
        {
            if (ragdoll.Solids.Length is < 1 or > 32 )
                throw new FormatException("A TF|2 ragdoll has between 1 and 32 parts.");
            var byBone = model.Hulls.GroupBy(hull => hull.Bone).ToDictionary(group => group.Key, group => group.ToArray());
            if (byBone.Keys.Any(bone => (uint)bone >= bones.Length) || byBone.Count != ragdoll.Solids.Length)
                throw new FormatException("The ragdoll parts do not match the bones of the collision mesh.");
            var seen = new HashSet<int>();
            ordered = new StudioCollisionHull[ragdoll.Solids.Length][];
            for (int i = 0; i < ordered.Length; i++)
            {
                int bone = ragdoll.Solids[i].Bone;
                if (!seen.Add(bone) || !byBone.TryGetValue(bone, out var hulls))
                    throw new FormatException("TF|2 ragdoll solid list does not match its collision mesh bones.");
                ordered[i] = hulls;
            }
        }
        else
        {
            if (model.Hulls.Length == 0)
                throw new FormatException("The collision has no shape.");
            ordered = [model.Hulls];
        }

        using var phy = new TfBuffer();
        phy.Reserve(TfPhyHeaderBytes);
        phy.Int(0, TfPhyHeaderBytes);
        phy.Int(8, ordered.Length);
        var volumes = new float[ordered.Length];
        for (int i = 0; i < ordered.Length; i++)
            volumes[i] = TfWriteCollisionSolid(phy, ordered[i], bones, articulated);
        string blocks = WriteCollisionText(model.TextBlocks, apex: false);
        phy.String((articulated ? WriteRagdollProperties(model, bones, volumes)
            : FormattableString.Invariant(
            $$"""
solid {
"index" "0"
"name" "collision"
"mass" "{{model.Mass:R}}"
"surfaceprop" "default"
"damping" "0"
"rotdamping" "0"
"inertia" "1"
"volume" "{{volumes[0]:R}}"
}
editparams {
"rootname" ""
"totalmass" "{{model.Mass:R}}"
{{(model.Hulls.Length > 1 ? "\"concave\" \"1\"\n" : "")}}}
""") + (blocks.Length != 0 ? "\n" : "")) + blocks);
        return phy.ToArray();
    }

    // 1 convex piece in physics space, with what the solid needs to combine its pieces.
    private sealed record TfPiece(Vector3[] Points, int[] Triangles, Vector3[] Normals, int[] Opposite,
        float Tolerance, Vector3 Min, Vector3 Max, double Volume, Vector3 Centroid, Vector3 Variance, Vector3 Areas);

    private static TfPiece TfMeasureHull(StudioCollisionHull hull, StudioBone[] bones, bool articulated)
    {
        if (hull.Vertices.Length is < 4 or > TfMaxCompactPoints || hull.Indices.Length < 12
            || hull.Indices.Length > 3 * TfMaxCompactTriangles || hull.Indices.Length % 3 != 0)
            throw new FormatException("TF|2 convex collision shape exceeds its supported face or point range.");

        // The parts of a ragdoll are stated in the space of their bone, a single rigid shape in model space.
        var inverse = Matrix4x4.Identity;
        if (articulated && !Matrix4x4.Invert(CollisionBoneToModel(bones, hull.Bone), out inverse))
            throw new FormatException("TF|2 collision bone bind matrix is singular.");
        Vector3[] points = hull.Vertices.Select(point => TfIvpPoint(Vector3.Transform(point, inverse))).ToArray();
        var center = Vector3.Zero;
        Vector3 min = points[0];
        Vector3 max = min;
        foreach (Vector3 point in points)
        {
            if (!float.IsFinite(point.LengthSquared()) || Vector3.Abs(point).Length() > 30000f)
                throw new FormatException("TF|2 hull point exceeds the supported coordinate range.");
            min = Vector3.Min(min, point);
            max = Vector3.Max(max, point);
            center += point / points.Length;
        }
        Vector3 span = max - min;
        if (span.X <= 1e-6f || span.Y <= 1e-6f || span.Z <= 1e-6f)
            throw new FormatException("TF|2 convex collision requires positive volume.");
        // The points were rounded in model space, so a small part far from the origin is less exact than its size says.
        float reach = hull.Vertices.Max(point => TfIvpPoint(point).Length());
        float planeTolerance = MathF.Max(1e-6f, (span.Length() + reach) * 1e-6f);
        int[] triangles = (int[])hull.Indices.Clone();
        var normals = new Vector3[triangles.Length / 3];
        var edgeSlots = new Dictionary<(int Start, int End), int>();
        var included = new bool[points.Length];
        double totalVolume = 0;
        var centroidIntegral = Vector3.Zero;
        var momentIntegral = Vector3.Zero;
        var areaSums = Vector3.Zero;
        for (int i = 0; i < triangles.Length; i += 3)
        {
            int a = triangles[i];
            int b = triangles[i + 1];
            int c = triangles[i + 2];
            if ((uint)a >= points.Length || (uint)b >= points.Length || (uint)c >= points.Length)
                throw new FormatException("TF|2 collision triangle refers to a missing point.");
            Vector3 cross = Vector3.Cross(points[b] - points[a], points[c] - points[a]);
            float length = cross.Length();
            if (!float.IsFinite(length) || length < 1e-12f)
                throw new FormatException("TF|2 collision triangle is degenerate.");
            if (Vector3.Dot(cross, center - points[a]) > 0)
            {
                (b, c) = (c, b);
                (triangles[i + 1], triangles[i + 2]) = (b, c);
                cross = -cross;
            }
            Vector3 normal = cross / length;
            normals[i / 3] = normal;
            foreach (Vector3 point in points)
                if (Vector3.Dot(normal, point - points[a]) > planeTolerance)
                    throw new FormatException("TF|2 collision mesh must be convex.");
            included[a] = included[b] = included[c] = true;
            if (!edgeSlots.TryAdd((a, b), i) || !edgeSlots.TryAdd((b, c), i + 1) ||
                !edgeSlots.TryAdd((c, a), i + 2))
                throw new FormatException("TF|2 collision topology has duplicate oriented edges.");
            Vector3 x = points[a] - center;
            Vector3 y = points[b] - center;
            Vector3 z = points[c] - center;
            double volume = Vector3.Dot(x, Vector3.Cross(y, z)) / 6.0;
            totalVolume += volume;
            centroidIntegral += (x + y + z) * (float)(volume / 4);
            momentIntegral += (x * x + y * y + z * z + x * y + y * z + z * x) * (float)(volume / 10);
            areaSums += Vector3.Abs(cross);
        }
        if (included.Any(value => !value) || !double.IsFinite(totalVolume) || totalVolume < 1e-15)
            throw new FormatException("TF|2 convex collision hull requires closed positive-volume geometry.");
        int[] opposite = new int[triangles.Length];
        foreach (var (edge, slot) in edgeSlots)
        {
            if (!edgeSlots.TryGetValue((edge.End, edge.Start), out int peer))
                throw new FormatException("TF|2 collision hull has an open edge.");
            opposite[slot] = peer;
        }

        float inverseVolume = (float)(1 / totalVolume);
        Vector3 centroidDelta = centroidIntegral * inverseVolume;
        Vector3 centroid = center + centroidDelta;
        Vector3 variance = Vector3.Max(Vector3.Zero, momentIntegral * inverseVolume - centroidDelta * centroidDelta);
        return new(points, triangles, normals, opposite, planeTolerance, min, max, totalVolume, centroid, variance,
            areaSums);
    }

    private static float TfWriteCollisionSolid(TfBuffer phy, StudioCollisionHull[] hulls, StudioBone[] bones,
        bool articulated)
    {
        TfPiece[] pieces = hulls.Select(hull => TfMeasureHull(hull, bones, articulated)).ToArray();
        double totalVolume = pieces.Sum(piece => piece.Volume);
        var centroid = Vector3.Zero;
        foreach (var piece in pieces)
            centroid += piece.Centroid * (float)(piece.Volume / totalVolume);
        var variance = Vector3.Zero;
        var areas = Vector3.Zero;
        Vector3 min = pieces[0].Min;
        Vector3 max = pieces[0].Max;
        float upperRadius = 0;
        foreach (var piece in pieces)
        {
            Vector3 shift = piece.Centroid - centroid;
            variance += (piece.Variance + shift * shift) * (float)(piece.Volume / totalVolume);
            areas += piece.Areas;
            min = Vector3.Min(min, piece.Min);
            max = Vector3.Max(max, piece.Max);
            foreach (Vector3 point in piece.Points)
                upperRadius = MathF.Max(upperRadius, Vector3.Distance(point, centroid));
        }
        Vector3 inertia = new(variance.Y + variance.Z, variance.X + variance.Z, variance.X + variance.Y);
        if (!float.IsFinite(inertia.LengthSquared()) || inertia.X <= 0 || inertia.Y <= 0 || inertia.Z <= 0)
            throw new FormatException("TF|2 collision rotational inertia is invalid.");

        int solid = phy.Reserve(TfCompactHeaderBytes);
        int legacy = phy.Reserve(TfLegacyHeaderBytes);
        int client = articulated ? hulls[0].Bone + 1 : 0;
        int[] ledges = pieces.Select(piece => TfWriteLedge(phy, piece, client)).ToArray();
        // The hull around all pieces lets a trace skip the whole solid. It is optional.
        int around = -1;
        if (pieces.Length > 1 && ConvexCollisionHull(hulls.SelectMany(hull => hull.Vertices).ToArray(), hulls[0].Bone)
            is { } outer && outer.Indices.Length <= 3 * TfMaxCompactTriangles)
            around = TfWriteLedge(phy, TfMeasureHull(outer, bones, articulated), 0);
        int node = phy.Length;
        TfWriteHullTree(phy, pieces, ledges, Enumerable.Range(0, pieces.Length).ToArray());
        if (around != -1)
        {
            phy.Int(node + 4, around - node);
            phy.Int(around + 4, node - around);
            phy.Byte(around + 8, 5); // compact, with children
        }
        int surfaceSize = phy.Length - legacy;
        phy.Int(solid, phy.Length - solid - 4);
        phy.Int(solid + 4, 0x59485056); // VPHY
        phy.Short(solid + 8, 0x100);
        phy.Int(solid + 12, surfaceSize);
        Vector3 span = max - min;
        phy.Vector(solid + 16, Vector3.Clamp(areas /
            new Vector3(4 * span.Y * span.Z, 4 * span.X * span.Z, 4 * span.X * span.Y),
            Vector3.Zero, Vector3.One));
        phy.Vector(legacy, centroid);
        phy.Vector(legacy + 12, inertia);
        phy.Float(legacy + 24, upperRadius);
        phy.Int(legacy + 28, checked(surfaceSize << 8) | 255);
        phy.Int(legacy + 32, node - legacy);
        phy.Int(legacy + 44, 0x53505649); // IVPS
        return (float)(totalVolume / Math.Pow(TfInchToMeter, 3));
    }

    private static int TfWriteLedge(TfBuffer phy, TfPiece piece, int client)
    {
        var (points, triangles, normals) = (piece.Points, piece.Triangles, piece.Normals);
        int ledge = phy.Reserve(16);
        int faces = phy.Reserve(TfPhysicsTriangleBytes * normals.Length);
        int pointTable = phy.Reserve(16 * points.Length);
        phy.Int(ledge, pointTable - ledge);
        phy.Int(ledge + 4, client);
        phy.Int(ledge + 8, ((phy.Length - ledge) / 16 << 8) | 4);
        phy.Short(ledge + 12, checked((ushort)normals.Length));
        for (int i = 0; i < normals.Length; i++)
        {
            int row = faces + TfPhysicsTriangleBytes * i;
            phy.Int(row, i | (TfPierceFace(i, points, triangles, normals, piece.Tolerance) << 12));
            for (int j = 0; j < 3; j++)
            {
                int edge = i * 3 + j;
                int peer = piece.Opposite[edge];
                int offset = (peer / 3 - i) * 4 + peer % 3 - j;
                if (offset is < -16384 or > 16383)
                    throw new FormatException("TF|2 compact hull edge exceeds the signed 15-bit range.");
                phy.Int(row + 4 * (j + 1), triangles[edge] | ((offset & 0x7fff) << 16));
            }
        }
        for (int i = 0; i < points.Length; i++)
            phy.Vector(pointTable + 16 * i, points[i]);
        return ledge;
    }

    // Each node holds the box around its pieces. The first child follows its node, the other one is at an offset.
    private static void TfWriteHullTree(TfBuffer phy, TfPiece[] pieces, int[] ledges, int[] members)
    {
        int node = phy.Reserve(TfPhysicsNodeBytes);
        Vector3 min = pieces[members[0]].Min;
        Vector3 max = pieces[members[0]].Max;
        foreach (int member in members)
        {
            min = Vector3.Min(min, pieces[member].Min);
            max = Vector3.Max(max, pieces[member].Max);
        }
        Vector3 half = (max - min) * 0.5f;
        float radius = half.Length();
        phy.Vector(node + 8, (min + max) * 0.5f);
        phy.Float(node + 20, radius);
        for (int axis = 0; axis < 3; axis++)
            phy.Byte(node + 24 + axis, (byte)Math.Clamp((int)MathF.Ceiling(250 * half[axis] / radius), 0, 255));
        if (members.Length == 1)
        {
            phy.Int(node + 4, ledges[members[0]] - node);
            return;
        }
        int split = half.X >= half.Y && half.X >= half.Z ? 0 : half.Y >= half.Z ? 1 : 2;
        int[] ordered = members.OrderBy(member => pieces[member].Min[split] + pieces[member].Max[split]).ToArray();
        TfWriteHullTree(phy, pieces, ledges, ordered[..(ordered.Length / 2)]);
        phy.Int(node, phy.Length - node);
        TfWriteHullTree(phy, pieces, ledges, ordered[(ordered.Length / 2)..]);
    }

    private static int TfPierceFace(int own, Vector3[] points, int[] triangles, Vector3[] normals, float epsilon)
    {
        int start = 3 * own;
        Vector3 origin = (points[triangles[start]] + points[triangles[start + 1]] + points[triangles[start + 2]]) / 3;
        Vector3 direction = -normals[own];
        int best = -1;
        float bestDistance = float.PositiveInfinity;
        for (int candidate = 0; candidate < normals.Length; candidate++)
        {
            float slope = Vector3.Dot(normals[candidate], direction);
            if (candidate == own || slope <= 1e-6f)
                continue;
            Vector3 planePoint = points[triangles[3 * candidate]];
            float distance = Vector3.Dot(normals[candidate], planePoint - origin) / slope;
            if (distance >= epsilon && distance < bestDistance)
            {
                best = candidate;
                bestDistance = distance;
            }
        }
        if (best < 0)
            throw new FormatException("TF|2 convex collision could not derive a paired surface triangle.");
        return best;
    }

    private static StudioCollision? DecodeTfCollision(ModelInput mdl, StudioBone[] bones)
    {
        int offset = mdl.I32(0x1b8);
        int length = mdl.I32(0x1c8);
        if (offset == 0 && length == 0)
            return null;
        ModelInput phy = mdl.Slice(offset, length);
        if (!IsCompactPhysics(phy) || phy.I32(12) != mdl.I32(8))
            throw new FormatException("Unsupported TF|2 embedded PHY or mismatched checksum.");
        return DecodeCompactCollision(phy, bones);
    }

    // The physics format of Source and Titanfall. Season 3 loads it too, beside its own.
    private static bool IsCompactPhysics(ModelInput phy)
    {
        return phy.I32(0) == TfPhyHeaderBytes && phy.I32(4) == 0;
    }

    private static StudioCollision DecodeCompactCollision(ModelInput phy, StudioBone[] bones)
    {
        int solidCount = phy.I32(8);
        if (solidCount is < 1 or > 32)
            throw new FormatException("Invalid TF|2 PHY solid count.");

        var world = new Matrix4x4[bones.Length];
        var resolved = new bool[bones.Length];
        for (int i = 0; i < bones.Length; i++)
            TfBindMatrix(i, bones, world, resolved);
        int solidOffset = TfPhyHeaderBytes;
        // Every decoded face needs its own 16-byte record, so the file bounds the total.
        int triangleBudget = phy.Length / TfPhysicsTriangleBytes;
        var hulls = new List<StudioCollisionHull>();
        var nativeBones = new int[solidCount];
        for (int solid = 0; solid < solidCount; solid++)
        {
            int size = checked(4 + phy.I32(solidOffset));
            ModelInput piece = phy.Slice(solidOffset, size);
            if (piece.I32(4) != 0x59485056 || piece.U16(8) != 0x100 || piece.U16(10) != 0)
                throw new FormatException("Unsupported TF|2 PHY compact surface type.");
            ModelInput compact = piece.Slice(TfCompactHeaderBytes, piece.I32(12));
            if (compact.Length < TfLegacyHeaderBytes || compact.U32(44) != 0x53505649
                || (compact.U32(28) >> 8) != compact.Length)
                throw new FormatException("Invalid TF|2 IVPS compact surface.");
            var pending = new Stack<int>();
            var visited = new HashSet<int>();
            pending.Push(compact.I32(32));
            int solidBone = -1;
            while (pending.TryPop(out int node))
            {
                if (node < TfLegacyHeaderBytes || !visited.Add(node))
                    throw new FormatException("Invalid TF|2 IVPS hull-tree node.");
                compact.Check(node, TfPhysicsNodeBytes);
                int right = compact.I32(node);
                int ledge = compact.I32(node + 4);
                if (right != 0)
                {
                    if (right <= TfPhysicsNodeBytes)
                        throw new FormatException("Invalid TF|2 IVPS hull-tree branch offset.");
                    pending.Push(checked(node + right));
                    pending.Push(checked(node + TfPhysicsNodeBytes));
                    continue;
                }
                if (ledge == 0)
                    throw new FormatException("Missing TF|2 IVPS leaf hull.");
                StudioCollisionHull hull = TfDecodeCollisionHull(compact, checked(node + ledge), world,
                    ref triangleBudget);
                if (solidBone != -1 && solidBone != hull.Bone)
                    throw new FormatException("TF|2 PHY solid has incompatible ledge bone identifiers.");
                solidBone = hull.Bone;
                hulls.Add(hull);
            }
            if (solidBone == -1)
                throw new FormatException("TF|2 PHY solid contains no terminal hull.");
            nativeBones[solid] = solidBone;
            solidOffset = checked(solidOffset + size);
        }

        phy.Check(solidOffset, 1);
        string settings = phy.Text(solidOffset);
        var (mass, ragdoll, blocks) = ReadRagdollProperties(settings, bones, solidCount, nativeBones);
        return new StudioCollision(hulls.ToArray(), mass, ragdoll, blocks);
    }

    private static StudioCollisionHull TfDecodeCollisionHull(ModelInput compact, int ledge, Matrix4x4[] world,
        ref int remaining)
    {
        if (ledge < TfLegacyHeaderBytes)
            throw new FormatException("Invalid TF|2 IVPS leaf ledge offset.");
        compact.Check(ledge, 16);
        int clientData = compact.I32(ledge + 4);
        int bone = clientData == 0 ? 0 : checked(clientData - 1);
        int faces = compact.U16(ledge + 12);
        if ((uint)bone >= world.Length || faces is < 4 or > TfMaxCompactTriangles || faces > remaining
            || (compact.U8(ledge + 8) & 3) != 0)
            throw new FormatException("Unsupported TF|2 IVPS leaf ledge.");
        remaining -= faces;
        int pointTable = checked(ledge + compact.I32(ledge));
        if (pointTable < TfLegacyHeaderBytes)
            throw new FormatException("Invalid TF|2 IVPS point table offset.");
        compact.Check(ledge + 16, 16 * faces);
        var points = new List<Vector3>();
        var byIndex = new Dictionary<int, int>();
        var indices = new List<int>();
        for (int i = 0; i < faces; i++)
        {
            int row = ledge + 16 + i * 16;
            if ((compact.U32(row) & 0x80000000) != 0)
                continue; // virtual faces are an acceleration structure detail
            for (int j = 0; j < 3; j++)
            {
                int vertex = compact.U16(row + 4 + 4 * j);
                if (!byIndex.TryGetValue(vertex, out int index))
                {
                    Vector3 local = TfModelPoint(compact.Vec3(checked(pointTable + 16 * vertex)));
                    // Without a bone the shape is in model space.
                    Vector3 point = clientData == 0 ? local : Vector3.Transform(local, world[bone]);
                    if (!float.IsFinite(point.LengthSquared()))
                        throw new FormatException("TF|2 collision contains a non-finite point.");
                    index = points.Count;
                    byIndex.Add(vertex, index);
                    points.Add(point);
                }
                indices.Add(index);
            }
        }
        if (points.Count < 4 || indices.Count < 12)
            throw new FormatException("TF|2 IVPS leaf has no closed visible hull.");
        return new StudioCollisionHull(points.ToArray(), indices.ToArray(), bone);
    }
}
