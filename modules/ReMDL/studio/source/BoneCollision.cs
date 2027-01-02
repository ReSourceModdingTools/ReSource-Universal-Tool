using System.Numerics;

static partial class StudioCompiler
{
    // The physics masks of the engine have 1 bit per solid.
    private const int MaxPhysicsSolids = 32;

    /// <summary>
    /// Collision that moves with the animation, laid out like the game's own animated models: per bone a triangle
    /// tree (bullets, players), a physics solid with the bone's name and an entry in the bone follower list.
    /// </summary>
    private static StudioAsset AddBoneCollision(StudioAsset asset)
    {
        if (asset.Collision is not null || asset.EmbeddedBvh is not null || asset.Metadata?.Followers.Count > 0)
            throw new FormatException("--bvh bones makes all collision itself. The QC already supplies some.");
        if (asset.StaticProp || asset.Bones.Length == 0)
            throw new FormatException("--bvh bones needs a model with a skeleton. Use --bvh render for a $staticprop.");
        Corner[] corners = asset.BodyGroups is null ? asset.Corners
            : asset.BodyGroups.SelectMany(group => group.Options.Take(1)).SelectMany(option => option.Corners).ToArray();

        // A triangle belongs to the bone that moves it most.
        var parts = new SortedDictionary<int, List<Corner>>();
        for (int i = 0; i < corners.Length; i += 3)
        {
            int bone = corners.Skip(i).Take(3)
                .SelectMany(corner => corner.Weights ?? [new(0, 1)])
                .GroupBy(link => link.Bone, link => link.Weight)
                .OrderByDescending(weights => weights.Sum()).ThenBy(weights => weights.Key).First().Key;
            if (!parts.TryGetValue(bone, out var part))
                parts.Add(bone, part = []);
            part.AddRange(corners.AsSpan(i, 3));
        }

        int? Above(int bone)
        {
            for (int parent = asset.Bones[bone].Parent; parent >= 0; parent = asset.Bones[parent].Parent)
                if (parts.ContainsKey(parent))
                    return parent;
            return null;
        }
        float Size(int bone)
        {
            var box = PointsBounds(parts[bone].Select(corner => corner.Position).ToArray());
            return (box.Max - box.Min).Length();
        }
        int found = parts.Count;
        while (parts.Count > MaxPhysicsSolids)
        {
            // The smallest part moves along with the nearest bone above it.
            int[] joinable = parts.Keys.Where(bone => Above(bone) is not null).ToArray();
            if (joinable.Length == 0)
                throw new FormatException($"--bvh bones: {parts.Count} separate bones carry geometry, "
                    + $"the engine moves at most {MaxPhysicsSolids}. Give some of them a parent.");
            int smallest = joinable.MinBy(Size);
            parts[Above(smallest)!.Value].AddRange(parts[smallest]);
            parts.Remove(smallest);
        }
        if (found > parts.Count)
            Console.Error.WriteLine($"Note: collision of {found - parts.Count} small parts follows the bone above them, "
                + $"the engine moves at most {MaxPhysicsSolids}.");

        var metadata = asset.Metadata ?? new QcModelMetadata();
        var surfaces = new CollisionSurfaces(metadata);
        var groups = new List<StudioApexBvhGroup>();
        var bindings = new List<StudioApexBvhBinding>();
        var hulls = new List<StudioCollisionHull>();
        Vector3 low = new(float.PositiveInfinity), high = new(float.NegativeInfinity);
        foreach (int bone in parts.Keys.ToArray())
        {
            if (!Matrix4x4.Invert(CollisionBoneToModel(asset.Bones, bone), out Matrix4x4 toBone))
                throw new FormatException($"The rest pose of bone '{asset.Bones[bone].Name}' is singular.");
            var local = new List<Corner>();
            var model = parts[bone];
            for (int i = 0; i < model.Count; i += 3)
            {
                Corner[] face = model.Slice(i, 3)
                    .Select(corner => corner with { Position = Vector3.Transform(corner.Position, toBone) }).ToArray();
                Vector3 a = face[0].Position, b = face[1].Position, c = face[2].Position;
                // Faces without an area stop nothing.
                if (!(Vector3.Cross(b - a, c - a).LengthSquared() > 0))
                    continue;
                foreach (Corner corner in face)
                    CheckCollisionVertex(corner.Position);
                local.AddRange(face);
            }
            if (local.Count == 0)
            {
                parts.Remove(bone);
                continue;
            }
            bindings.Add(new(asset.Bones[bone].Name, groups.Count));
            var (surface, contents) = surfaces.Row(asset.Bones[bone].Name);
            groups.Add(MakeTriangleBvhGroup(local.ToArray(), false, surface, contents, 0).Group);
            hulls.Add(BuildCollisionProxy(model, asset.Bones, 9, 0, bone));
            var box = PointsBounds(model.Select(corner => corner.Position).ToArray());
            (low, high) = (Vector3.Min(low, box.Min), Vector3.Max(high, box.Max));
        }
        if (groups.Count == 0)
            throw new FormatException("--bvh bones: the model has no faces to collide with.");

        int root = parts.Keys.First(bone => Above(bone) is null);
        int[] order = [root, .. parts.Keys.Where(bone => bone != root)];
        var solids = order.Select(bone => new StudioRagdollSolid(bone,
            Surface: metadata.Surfaces.GetValueOrDefault(asset.Bones[bone].Name, metadata.Surface),
            Parent: bone == root ? null : Above(bone) ?? root)).ToArray();
        var ragdoll = new StudioRagdoll(root, solids, []);
        ValidateRagdoll(ragdoll, asset.Bones);
        metadata.Followers.AddRange(order.Order().Select(bone => asset.Bones[bone].Name));

        // Only a lone bone at the origin has a tree that also fits the model as a whole, for uses without followers.
        short whole = (short)(asset.Bones.Length == 1 && CollisionBoneToModel(asset.Bones, 0).IsIdentity ? 0 : -1);
        return asset with
        {
            Metadata = metadata,
            Collision = new StudioCollision(order.Select(bone => hulls.First(hull => hull.Bone == bone)).ToArray(),
                Ragdoll: ragdoll),
            EmbeddedBvh = new StudioApexBvh([], MainGroup: whole, TraceGroup: whole, Native: new StudioApexBvhNative(
                ToArray(low), ToArray(high), surfaces.Contents.ToArray(), surfaces.Rows.ToArray(),
                groups.ToArray(), bindings.ToArray()))
        };
    }
}
