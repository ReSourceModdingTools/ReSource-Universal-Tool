using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private static StudioCollision ReadRagdollSmd(
        string sourcePath, string[] options, StudioBone[] bones, bool staticProp,
        QcModelMetadata? metadata = null)
    {
        if (staticProp)
            throw new FormatException("$collisionjoints requires an animated or rigged model.");
        var mesh = ReadMeshSmd(sourcePath, 1);
        int[] map = BoneRemap(mesh.Bones, bones);
        var names = bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(x => x.Name, x => x.i, StringComparer.OrdinalIgnoreCase);
        const int Missing = -1;
        int Bone(string name)
        {
            if (names.TryGetValue(name, out int id))
                return id;
            Note($"the collision names bone {name}, which the model does not have.");
            return Missing;
        }

        float mass = 1, inertia = 1, damping = 0, rotationDamping = 0;
        string? surface = null;
        int? requestedRoot = null;
        int[]? order = null;
        bool noSelfCollisions = false;
        bool allowSeparate = false;
        float[]? animated = null;
        var skip = new HashSet<int>();
        var merges = new List<StudioJointPair>();
        var pairs = new List<StudioJointPair>();
        var solidProperties = new Dictionary<(int, string), float>();
        var surfaces = new Dictionary<int, string>();
        var parents = new Dictionary<int, int>();
        var axes = new Dictionary<(int, int), (float Min, float Max, float Friction)>();
        for (int next = 0; next < options.Length;)
        {
            string command = options[next++].ToLowerInvariant();
            string Take() => next < options.Length && !options[next].StartsWith('$') ? options[next++]
                : throw new FormatException($"Missing value for {command}.");
            switch (command)
            {
                case "$mass": mass = Number(Take()); break;
                case "$inertia": inertia = Number(Take()); break;
                case "$damping": damping = Number(Take()); break;
                case "$rotdamping": rotationDamping = Number(Take()); break;
                case "$surfaceprop": surface = Take(); break;
                case "$rootbone": requestedRoot = Bone(Take()) is var named and >= 0 ? named : null; break;
                case "$concaveperjoint" or "$concave": allowSeparate = true; break;
                case "$noselfcollisions": noSelfCollisions = true; break;
                case "$jointskip": skip.Add(Bone(Take())); break;
                case "$jointmerge": merges.Add(new StudioJointPair(Bone(Take()), Bone(Take()))); break;
                case "$jointcollide": pairs.Add(new StudioJointPair(Bone(Take()), Bone(Take()))); break;
                case "$jointparent":
                    parents[Bone(Take())] = Bone(Take());
                    break;
                case "$jointsurfaceprop":
                    surfaces[Bone(Take())] = Take();
                    break;
                case "$jointmass" or "$jointmassbias" or "$jointinertia" or "$jointdamping" or "$jointrotdamping":
                    solidProperties[(Bone(Take()), command)] = Number(Take());
                    break;
                case "$animatedfriction":
                    animated = [Number(Take()), Number(Take()), Number(Take()), Number(Take()), Number(Take())];
                    break;
                case "$solidorder":
                    int count = BoneId(Take());
                    order = new int[count];
                    for (int i = 0; i < count; i++)
                        order[i] = Bone(Take());
                    break;
                case "$jointconstrain" or "$jointconstraintnative":
                    int bone = Bone(Take());
                    int axis = Array.IndexOf(JointAxes, Take().ToLowerInvariant());
                    if (axis < 0)
                        throw new FormatException("Ragdoll axis must be x, y or z.");
                    bool native = command == "$jointconstraintnative";
                    string mode = native ? "limit" : Take().ToLowerInvariant();
                    float min = Number(Take()), max = Number(Take()), friction = Number(Take());
                    if (mode == "fixed")
                        min = max = 0;
                    else if (mode == "free")
                        (min, max) = (-360, 360);
                    else if (mode != "limit")
                        throw new FormatException("Ragdoll constraint mode must be limit, fixed or free.");
                    if (min > max)
                        (min, max) = (max, min);
                    axes[(bone, axis)] = (min, max, native ? friction : friction * .2f);
                    break;
                default:
                    if (!command.StartsWith('$'))
                        throw new FormatException($"Unexpected collision value: {command}");
                    while (next < options.Length && !options[next].StartsWith('$')) next++;
                    if (command is not ("$maxconvexpieces" or "$remove2d" or "$assumeworldspace"))
                        Note($"collision option {command} has no counterpart in the output and is not used.");
                    break;
            }
        }
        if (!float.IsFinite(mass) || mass <= 0)
            throw new FormatException("Ragdoll mass must be finite and positive.");

        var mergedTo = new Dictionary<int, int>();
        merges.RemoveAll(pair => pair.First == Missing || pair.Second == Missing || pair.First == pair.Second);
        foreach (var pair in merges)
            mergedTo[pair.Second] = pair.First;
        int Resolve(int bone)
        {
            for (int step = 0; mergedTo.TryGetValue(bone, out int target); step++)
            {
                if (step >= bones.Length)
                    throw new FormatException("Ragdoll joint merges contain a cycle.");
                bone = target;
            }
            return bone;
        }

        int Assign(Corner item)
        {
            // A solid moves with 1 bone, so a blended vertex goes to the bone that holds most of it.
            return Resolve(item.Weights is { Length: > 0 } links ? map[links.MaxBy(link => link.Weight).Bone] : map[0]);
        }

        var groups = new Dictionary<(int Bone, string Material), List<Vector3>>();
        for (int i = 0; i < mesh.Corners.Length; i += 3)
        {
            int bone = Assign(mesh.Corners[i]);
            int second = Assign(mesh.Corners[i + 1]);
            if (second == Assign(mesh.Corners[i + 2]))
                bone = second;
            if (skip.Contains(bone))
                continue;
            var key = (bone, allowSeparate ? mesh.Corners[i].Material.ToLowerInvariant() : "");
            if (!groups.TryGetValue(key, out var points))
                groups.Add(key, points = []);
            for (int j = 0; j < 3; j++)
                points.Add(mesh.Corners[i + j].Position);
        }
        // Without $concaveperjoint every joint is 1 hull around all of its triangles.
        var hullsByBone = groups.GroupBy(group => group.Key.Bone).Select(group => (Bone: group.Key,
            Hulls: group.SelectMany(item => CollisionPieces(item.Value.ToArray(), allowSeparate))
                .Select(piece => ConvexCollisionHull(piece, group.Key)).OfType<StudioCollisionHull>().ToArray()))
            .Where(item => item.Hulls.Length != 0).ToDictionary(item => item.Bone, item => item.Hulls);
        var physical = hullsByBone.Keys.ToHashSet();
        // The collision masks of a ragdoll have 32 bits.
        if (physical.Count is < 1 or > 32)
            throw new FormatException($"The collision has solids on {physical.Count} bones. A ragdoll holds 1 to 32. "
                + "$jointmerge and $jointskip reduce them.");
        int? PhysicalParent(int bone)
        {
            for (int parent = bones[bone].Parent; parent >= 0; parent = bones[parent].Parent)
                if (physical.Contains(Resolve(parent)) && Resolve(parent) != bone)
                    return Resolve(parent);
            return null;
        }
        int root;
        if (requestedRoot is int specified)
            root = Resolve(specified);
        else
        {
            var roots = physical.Where(bone => parents.TryGetValue(bone, out int stated) && physical.Contains(stated)
                ? stated == bone : !PhysicalParent(bone).HasValue).ToArray();
            if (roots.Length == 0)
                throw new FormatException("The $jointparent lines form a loop, so the collision has no root.");
            root = roots.Min();
            // A joint that names itself as its parent is a root on purpose.
            if (roots.Count(bone => !parents.ContainsKey(bone)) > 1)
                Note($"the collision has {roots.Length} separate roots. $rootbone is not stated, so "
                    + $"{bones[root].Name} is the root.");
        }
        if (!physical.Contains(root))
        {
            // The nearest solid below the stated root carries the ragdoll.
            bool Below(int bone)
            {
                for (int at = bone; at >= 0; at = bones[at].Parent)
                    if (at == root) return true;
                return false;
            }
            var under = physical.Where(Below).Order().ToArray();
            int stand = under.Length != 0 ? under[0] : physical.Min();
            Note($"the collision root {bones[root].Name} has no solid. {bones[stand].Name} is used.");
            root = stand;
        }
        parents.Remove(root);

        order ??= new[] { root }.Concat(physical.Where(bone => bone != root).Order()).ToArray();
        order = order.Where(physical.Contains).Distinct().ToArray();
        order = order.Concat(physical.Except(order).Order()).ToArray();
        float? Property(int bone, string command) =>
            solidProperties.TryGetValue((bone, command), out float value) ? value : null;
        var solids = order.Select(bone => new StudioRagdollSolid(bone, Property(bone, "$jointmass"),
            Property(bone, "$jointinertia") ?? inertia, Property(bone, "$jointdamping") ?? damping,
            Property(bone, "$jointrotdamping") ?? rotationDamping, surfaces.GetValueOrDefault(bone) ?? surface
                ?? metadata?.Surfaces.GetValueOrDefault(bones[bone].Name, metadata.Surface) ?? "default",
            // As in the PHY text, a solid that names itself as its parent hangs on nothing.
            bone == root ? null : !parents.TryGetValue(bone, out int parent) || !physical.Contains(parent)
                ? PhysicalParent(bone) ?? root : parent == bone ? null : parent,
            Property(bone, "$jointmassbias"))).ToArray();
        var solidsByBone = solids.ToDictionary(solid => solid.Bone);
        var constraints = new List<StudioJointConstraint>();
        foreach (var ((bone, axis), values) in axes)
        {
            // A limit works between a solid and its parent. The root and bones without a solid have none.
            if (!solidsByBone.TryGetValue(bone, out var solid) || solid.Parent is not int parent)
                continue;
            constraints.Add(new StudioJointConstraint(bone, parent, axis, values.Min, values.Max, values.Friction));
        }
        var ragdoll = new StudioRagdoll(root, solids, constraints.ToArray(), noSelfCollisions,
            pairs.Where(pair => physical.Contains(pair.First) && physical.Contains(pair.Second)
                && pair.First != pair.Second).ToArray(), merges.ToArray(), animated)
            { RootStated = requestedRoot.HasValue, Concave = allowSeparate };
        ValidateRagdoll(ragdoll, bones);
        return new StudioCollision(solids.SelectMany(solid => hullsByBone[solid.Bone]).ToArray(), mass, ragdoll);
    }

    private static string ArticulatedQc(string relative, StudioCollision collision, StudioBone[] bones)
    {
        if (relative.Any(ch => ch is '"' or '\r' or '\n'))
            throw new FormatException("Collision SMD path cannot be quoted in QC.");
        var ragdoll = collision.Ragdoll ?? throw new FormatException("Missing ragdoll data.");
        var output = new StringBuilder($"$collisionjoints \"{relative}\" {{\n");
        string Name(int bone) => $"\"{bones[bone].Name}\"";
        output.Append(CultureInfo.InvariantCulture,
            $"  $mass {collision.Mass:R}\n");
        if (ragdoll.RootStated)
            output.Append($"  $rootbone {Name(ragdoll.RootBone)}\n");
        if (ragdoll.Concave || collision.Hulls.GroupBy(hull => hull.Bone).Any(group => group.Count() > 1))
            output.Append("  $concaveperjoint\n");
        output.Append(CultureInfo.InvariantCulture, $"  $solidorder {ragdoll.Solids.Length}");
        foreach (var solid in ragdoll.Solids)
            output.Append(' ').Append(Name(solid.Bone));
        output.Append('\n');
        foreach (var solid in ragdoll.Solids)
        {
            string name = Name(solid.Bone);
            if (solid.Parent is int parent)
                output.Append($"  $jointparent {name} {Name(parent)}\n");
            else if (solid.Bone != ragdoll.RootBone || !ragdoll.RootStated)
                output.Append($"  $jointparent {name} {name}\n");
            if (solid.Mass is float mass)
                output.Append(CultureInfo.InvariantCulture, $"  $jointmass {name} {mass:R}\n");
            if (solid.MassBias is float bias)
                output.Append(CultureInfo.InvariantCulture, $"  $jointmassbias {name} {bias:R}\n");
            output.Append(CultureInfo.InvariantCulture,
                $"  $jointinertia {name} {solid.Inertia:R}\n  $jointdamping {name} {solid.Damping:R}\n"
                + $"  $jointrotdamping {name} {solid.RotDamping:R}\n  $jointsurfaceprop {name} \"{solid.Surface}\"\n");
        }
        foreach (var rule in ragdoll.Constraints)
            output.Append(CultureInfo.InvariantCulture,
                $"  $jointconstraintnative {Name(rule.Bone)} {JointAxes[rule.Axis]} "
                + $"{rule.Min:R} {rule.Max:R} {rule.Friction:R}\n");
        if (ragdoll.NoSelfCollisions)
            output.Append("  $noselfcollisions\n");
        foreach (var pair in ragdoll.Pairs ?? [])
            output.Append($"  $jointcollide {Name(pair.First)} {Name(pair.Second)}\n");
        foreach (var merge in ragdoll.Merges ?? [])
            output.Append($"  $jointmerge {Name(merge.First)} {Name(merge.Second)}\n");
        if (ragdoll.AnimatedFriction is { } values)
            output.Append("  $animatedfriction ")
                .AppendJoin(' ', values.Select(value => value.ToString("R", CultureInfo.InvariantCulture)))
                .Append('\n');
        return output.Append("}\n").ToString();
    }
}
