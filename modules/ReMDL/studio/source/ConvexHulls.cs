// Convex pieces of a collision mesh. The physics formats store closed convex hulls, while a collision source may hold any
// mesh: a piece that is already a clean hull is kept as it is, and every other piece gets the hull around its points.
static partial class StudioCompiler
{
    /// <summary>Triangles that share points form 1 piece. Without the split the whole mesh is 1 piece.</summary>
    private static IEnumerable<Vector3[]> CollisionPieces(Vector3[] points, bool split)
    {
        if (!split)
            return [points];
        var ids = new Dictionary<Vector3, int>();
        int[] vertices = points.Select(point =>
        {
            ids.TryAdd(point, ids.Count);
            return ids[point];
        }).ToArray();
        int[] owner = Enumerable.Range(0, ids.Count).ToArray();
        int Find(int id)
        {
            while (owner[id] != id)
                id = owner[id] = owner[owner[id]];
            return id;
        }
        for (int i = 0; i < vertices.Length; i += 3)
            for (int j = 1; j < 3; j++)
                owner[Find(vertices[i + j])] = Find(vertices[i]);
        return Enumerable.Range(0, points.Length / 3).GroupBy(triangle => Find(vertices[3 * triangle]))
            .Select(piece => piece.SelectMany(triangle => points[(3 * triangle)..(3 * triangle + 3)]).ToArray())
            .ToArray();
    }

    /// <summary>A closed convex hull for 1 piece, or null for a flat piece, which has no volume to collide with.
    /// </summary>
    private static StudioCollisionHull? ConvexCollisionHull(Vector3[] points, int bone)
    {
        var vertices = new List<Vector3>();
        var lookup = new Dictionary<Vector3, int>();
        int[] indices = points.Select(point =>
        {
            CheckCollisionVertex(point);
            if (lookup.TryAdd(point, vertices.Count))
                vertices.Add(point);
            return lookup[point];
        }).ToArray();
        var authored = new StudioCollisionHull(vertices.ToArray(), indices, bone);
        if (IsConvexHull(authored))
            return authored;
        // A hull keeps at most 255 vertices and 255 faces. Points closer together than the weld distance count as 1, and
        // the distance grows until the hull fits the format.
        Vector3 min = vertices.Aggregate(Vector3.Min), max = vertices.Aggregate(Vector3.Max);
        float span = (max - min).Length();
        for (float weld = MathF.Max(span * 1e-4f, 1e-4f); weld < span; weld *= 2)
        {
            // Built as exact as the check is, a hull keeps every corner. The coarser one is for points that the exact
            // one turns into slivers.
            foreach (float tolerance in new[] { ConvexHullTolerance(span) * 0.5f, weld * 0.5f })
                if (BuildConvexHull(vertices, weld, tolerance) is { } built && built with { Bone = bone } is var hull
                    && IsConvexHull(hull))
                    return hull;
        }
        Note("a flat piece of the collision mesh has no volume and is left out.");
        return null;
    }

    /// <summary>How far a point may lie outside a face of a hull with this diagonal.</summary>
    private static float ConvexHullTolerance(float span) => MathF.Max(1.0e-5f, 1.0e-6f * span);

    private static bool IsConvexHull(StudioCollisionHull hull)
    {
        try
        {
            BuildApexCollisionShape(hull);
            return true;
        }
        catch (Exception error) when (error is FormatException or NotSupportedException)
        {
            return false;
        }
    }

    private static StudioCollisionHull? BuildConvexHull(List<Vector3> source, float weld, double tolerance)
    {
        var points = new List<ProxyPoint>();
        foreach (var point in source)
        {
            var one = new ProxyPoint(point.X, point.Y, point.Z);
            if (!points.Any(other => (other - one).Dot(other - one) <= (double)weld * weld))
                points.Add(one);
        }
        if (points.Count < 4)
            return null;
        // Start with a tetrahedron of far apart points.
        int a = 0;
        int b = Farthest(point => (point - points[a]).Dot(point - points[a]));
        ProxyPoint line = points[b] - points[a];
        int c = Farthest(point => { var cross = line.Cross(point - points[a]); return cross.Dot(cross); });
        ProxyPoint plane = line.Cross(points[c] - points[a]);
        if (plane.Dot(plane) <= 0)
            return null;
        plane = plane.Unit();
        int d = Farthest(point => Math.Abs(plane.Dot(point - points[a])));
        if (Math.Abs(plane.Dot(points[d] - points[a])) <= weld)
            return null;
        ProxyPoint inside = (points[a] + points[b] + points[c] + points[d]) * 0.25;
        var faces = new List<(int A, int B, int C, ProxyPoint Normal)>();
        void Add(int x, int y, int z)
        {
            var normal = (points[y] - points[x]).Cross(points[z] - points[x]);
            if (normal.Dot(normal) <= 0)
                return;
            normal = normal.Unit();
            if (normal.Dot(inside - points[x]) > 0)
                ((y, z), normal) = ((z, y), normal * -1);
            faces.Add((x, y, z, normal));
        }
        Add(a, b, c); Add(a, b, d); Add(a, c, d); Add(b, c, d);
        // Farther points first, so a point within the tolerance of the finished hull never shapes it.
        foreach (int next in Enumerable.Range(0, points.Count).Where(i => i != a && i != b && i != c && i != d)
            .OrderByDescending(i => (points[i] - inside).Dot(points[i] - inside)))
        {
            var height = faces.Select(face => face.Normal.Dot(points[next] - points[face.A])).ToArray();
            int highest = Array.IndexOf(height, height.Max());
            if (height[highest] <= tolerance)
                continue;
            // Only the faces joined to the one the point rises above most. On a nearly flat part, rounding also lets it
            // see single faces apart from those, and a hull sewn to both would cross itself.
            var owner = new Dictionary<(int, int), int>();
            for (int face = 0; face < faces.Count; face++)
                foreach (var edge in Edges(faces[face]))
                    owner[edge] = face;
            var seen = new HashSet<int> { highest };
            var open = new Stack<int>(seen);
            while (open.TryPop(out int face))
                foreach (var (from, to) in Edges(faces[face]))
                    if (owner.TryGetValue((to, from), out int beside) && height[beside] > tolerance && seen.Add(beside))
                        open.Push(beside);
            var visible = seen.Select(face => faces[face]).ToHashSet();
            var rim = new HashSet<(int, int)>();
            foreach (var face in visible)
                foreach (var edge in Edges(face))
                    if (!rim.Remove((edge.Item2, edge.Item1)))
                        rim.Add(edge);
            faces.RemoveAll(visible.Contains);
            foreach (var (from, to) in rim)
                Add(from, to, next);
        }
        int[] used = faces.SelectMany(face => new[] { face.A, face.B, face.C }).Distinct().ToArray();
        var remap = used.Select((point, i) => (point, i)).ToDictionary(one => one.point, one => one.i);
        return new StudioCollisionHull(used.Select(point => points[point].ToVector3()).ToArray(),
            faces.SelectMany(face => new[] { remap[face.A], remap[face.B], remap[face.C] }).ToArray());

        static (int, int)[] Edges((int A, int B, int C, ProxyPoint Normal) face) =>
            [(face.A, face.B), (face.B, face.C), (face.C, face.A)];

        int Farthest(Func<ProxyPoint, double> distance)
        {
            int best = 0;
            for (int i = 1; i < points.Count; i++)
                if (distance(points[i]) > distance(points[best]))
                    best = i;
            return best;
        }
    }
}
