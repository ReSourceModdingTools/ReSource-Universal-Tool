// Season 3 stops players, shots and traces on the tree inside the model. The physics file only moves bodies. So the
// collision a QC states is written to both, as Respawn's own compiler does: a solid of a joint is bound to its bone, any
// other solid belongs to the model as a whole.
static partial class StudioCompiler
{
    private static StudioAsset AddAuthoredCollision(StudioAsset asset, string name)
    {
        if (asset.EmbeddedBvh is not null)
            return asset;
        if (asset.Collision is not { Hulls.Length: > 0 } collision)
        {
            Note($"{name} has no collision: players, shots and traces pass through it. State it with $collisionmodel or "
                + "$collisionjoints, or take it from the mesh with --bvh render or --bvh bones.");
            return asset;
        }

        var metadata = asset.Metadata ?? new QcModelMetadata();
        var groups = new List<StudioApexBvhGroup>();
        var bindings = new List<StudioApexBvhBinding>();
        var surfaces = new CollisionSurfaces(metadata);
        Vector3 low = new(float.PositiveInfinity), high = new(float.NegativeInfinity);
        foreach (var part in collision.Hulls.GroupBy(hull => collision.Ragdoll is null ? -1 : hull.Bone))
        {
            string? bone = part.Key < 0 ? null : asset.Bones[part.Key].Name;
            var toBone = Matrix4x4.Identity;
            if (bone is not null && !Matrix4x4.Invert(CollisionBoneToModel(asset.Bones, part.Key), out toBone))
                throw new FormatException($"The rest pose of bone '{bone}' is singular.");
            string stated = bone is null ? collision.Solid.Surface
                : collision.Ragdoll!.Solids.FirstOrDefault(solid => solid.Bone == part.Key)?.Surface ?? "";
            var (surface, contents) = surfaces.Row(bone, stated);
            if (bone is not null)
                bindings.Add(new StudioApexBvhBinding(bone, groups.Count));
            groups.Add(MakeHullBvhGroup(part.Select(hull => hull with
            {
                Vertices = hull.Vertices.Select(point => Vector3.Transform(point, toBone)).ToArray()
            }).ToArray(), surface, contents));
            var box = PointsBounds(part.SelectMany(hull => hull.Vertices).ToArray());
            (low, high) = (Vector3.Min(low, box.Min), Vector3.Max(high, box.Max));
        }

        // Shots on a static prop ask only for the second selector, so both name the same tree.
        short main = (short)(bindings.Count == 0 ? 0 : -1);
        return asset with
        {
            EmbeddedBvh = new StudioApexBvh([], MainGroup: main, TraceGroup: main, Native: new StudioApexBvhNative(
                ToArray(low), ToArray(high), surfaces.Contents.ToArray(), surfaces.Rows.ToArray(), groups.ToArray(),
                bindings.ToArray()))
        };

    }

    /// <summary>The surfaces and contents of a model's collision, each once.</summary>
    private sealed class CollisionSurfaces(QcModelMetadata metadata)
    {
        public readonly List<uint> Contents = [];
        public readonly List<StudioApexBvhSurface> Rows = [];

        /// <summary>The rows of a bone, or of the whole model. A surface stated for the solid comes first.</summary>
        public (int Surface, byte Contents) Row(string? bone, string stated = "")
        {
            string surface = stated.Length != 0 && !stated.Equals("default", StringComparison.OrdinalIgnoreCase) ? stated
                : bone is not null && metadata.Surfaces.TryGetValue(bone, out string? own) ? own : metadata.Surface;
            int mask = bone is null ? metadata.Contents : metadata.Masks.GetValueOrDefault(bone, metadata.Contents);
            byte contents = checked((byte)IndexOf(Contents, unchecked((uint)mask)));
            return (IndexOf(Rows, new StudioApexBvhSurface(0, 0, contents, surface)), contents);
        }

        private static int IndexOf<T>(List<T> rows, T row)
        {
            int index = rows.IndexOf(row);
            if (index < 0)
            {
                index = rows.Count;
                rows.Add(row);
            }
            return index;
        }
    }

    /// <summary>1 tree of closed hulls. A hull the packed form cannot hold keeps its exact triangles.</summary>
    private static StudioApexBvhGroup MakeHullBvhGroup(StudioCollisionHull[] hulls, int surface, byte contents)
    {
        var leaves = new List<StudioApexBvhLeaf>();
        var bounds = new List<ApexBvhBox>();
        var thin = new List<Corner>();
        foreach (var hull in hulls)
        {
            Corner[] corners = HullCorners(hull);
            if ((Pack(corners) ?? (Repacked(hull) is { } rebuilt ? Pack(HullCorners(rebuilt)) : null)) is { } built)
            {
                leaves.AddRange(built.Group.Leaves);
                bounds.AddRange(built.Bounds);
            }
            else
                thin.AddRange(corners);
        }
        float[]? vertices = null;
        if (thin.Count != 0)
        {
            Vector3[] points = thin.Select(corner => corner.Position).ToArray();
            var (faces, boxes) = BuildTriangleLeaves(thin.ToArray(), points, surface, ApexBvhTriangle, 0);
            leaves.AddRange(faces);
            bounds.AddRange(boxes);
            vertices = FlattenPoints(points);
        }
        var (origin, scale) = QuantizationFor(bounds.Aggregate((a, b) => a.Include(b)));
        return new StudioApexBvhGroup(0, ToArray(origin), scale, vertices, null, BuildRecipeNodes(bounds.ToArray(),
            origin, scale, contents, 0, leaves.Select(leaf => leaf.Kind).ToArray()), leaves.ToArray());

        static Corner[] HullCorners(StudioCollisionHull hull) => hull.Indices.Select(index =>
            new Corner(hull.Vertices[index], Vector3.UnitZ, Vector2.Zero, "collision")).ToArray();

        BvhLocalGroup? Pack(Corner[] corners)
        {
            try
            {
                return MakeConvexBvhGroup(corners, surface, contents, float.PositiveInfinity);
            }
            catch (Exception error) when (error is FormatException or NotSupportedException)
            {
                return null;
            }
        }

        // Rounding bends the faces of a round hull. The hull around the rounded corners has faces that hold them.
        static StudioCollisionHull? Repacked(StudioCollisionHull hull)
        {
            var (origin, scale) = QuantizationFor(PointsBounds(hull.Vertices));
            QuantizeBvhPoints(hull.Vertices, origin, scale, float.PositiveInfinity, out Vector3[] rounded);
            return ConvexCollisionHull(hull.Indices.Select(index => rounded[index]).ToArray(), 0);
        }
    }
}
