using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private static StudioCollision ReadRagdollSmd(
        string sourcePath, string[] options, StudioBone[] bones, bool staticProp)
    {
        if (staticProp)
            throw new FormatException("$collisionjoints requires an animated or rigged model.");
        var mesh = ReadMeshSmd(sourcePath, 1);
        int[] map = BoneRemap(mesh.Bones, bones);
        var names = bones.Select((bone, i) => (bone.Name, i))
            .ToDictionary(x => x.Name, x => x.i, StringComparer.OrdinalIgnoreCase);
        int Bone(string name) => names.TryGetValue(name, out int id) ? id
            : throw new FormatException($"Unknown ragdoll bone: {name}");

        float mass = 1, inertia = 1, damping = 0, rotationDamping = 0;
        string surface = "default";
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
                case "$rootbone": requestedRoot = Bone(Take()); break;
                case "$concaveperjoint": allowSeparate = true; break;
                case "$noselfcollisions": noSelfCollisions = true; break;
                case "$jointskip": skip.Add(Bone(Take())); break;
                case "$jointmerge": merges.Add(new StudioJointPair(Bone(Take()), Bone(Take()))); break;
                case "$jointcollide": pairs.Add(new StudioJointPair(Bone(Take()), Bone(Take()))); break;
                case "$jointparent":
                    if (!parents.TryAdd(Bone(Take()), Bone(Take())))
                        throw new FormatException("Duplicate exact ragdoll parent.");
                    break;
                case "$jointsurfaceprop":
                    if (!surfaces.TryAdd(Bone(Take()), Take()))
                        throw new FormatException("Duplicate joint surface property.");
                    break;
                case "$jointmass" or "$jointmassbias" or "$jointinertia" or "$jointdamping" or "$jointrotdamping":
                    if (!solidProperties.TryAdd((Bone(Take()), command), Number(Take())))
                        throw new FormatException("Duplicate joint physics property.");
                    break;
                case "$animatedfriction" when animated is null:
                    animated = [Number(Take()), Number(Take()), Number(Take()), Number(Take()), Number(Take())];
                    break;
                case "$solidorder" when order is null:
                    int count = BoneId(Take());
                    if (count is < 1 or > 32)
                        throw new FormatException("Invalid ragdoll solid order size.");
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
                    if (!axes.TryAdd((bone, axis), (min, max, native ? friction : friction * .2f)))
                        throw new FormatException("Duplicate ragdoll bone/axis constraint.");
                    break;
                default:
                    throw new FormatException($"Unsupported ragdoll option: {command}");
            }
        }
        if (!float.IsFinite(mass) || mass <= 0)
            throw new FormatException("Ragdoll mass must be finite and positive.");
        if (mesh.Corners.Length > 12_288)
            throw new FormatException("Collision SMD exceeds the supported triangle budget.");

        var mergedTo = new Dictionary<int, int>();
        foreach (var pair in merges)
            if (pair.First == pair.Second || !mergedTo.TryAdd(pair.Second, pair.First))
                throw new FormatException("Invalid or duplicate merged ragdoll bone.");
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
            int bone = item.Weights switch
            {
                null => map[0],
                [var link] when MathF.Abs(link.Weight - 1) <= .0001f => map[link.Bone],
                _ => throw new FormatException("Each ragdoll collision vertex must be rigidly weighted.")
            };
            return Resolve(bone);
        }

        var groups = new Dictionary<(int Bone, string Material), List<Vector3>>();
        for (int i = 0; i < mesh.Corners.Length; i += 3)
        {
            int bone = Assign(mesh.Corners[i]);
            if (Assign(mesh.Corners[i + 1]) != bone || Assign(mesh.Corners[i + 2]) != bone)
                throw new FormatException("A ragdoll collision triangle spans multiple physical bones.");
            if (skip.Contains(bone))
                continue;
            var key = (bone, allowSeparate ? mesh.Corners[i].Material.ToLowerInvariant() : "");
            if (!groups.TryGetValue(key, out var points))
                groups.Add(key, points = []);
            for (int j = 0; j < 3; j++)
                points.Add(mesh.Corners[i + j].Position);
        }
        var physical = groups.Keys.Select(key => key.Bone).ToHashSet();
        if (physical.Count is < 1 or > 32)
            throw new FormatException("Ragdoll needs 1–32 active physical bones.");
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
            var roots = physical.Where(bone => !PhysicalParent(bone).HasValue).ToArray();
            if (roots.Length != 1)
                throw new FormatException("Specify $rootbone when the collision skeleton has multiple physical roots.");
            root = roots[0];
        }
        if (!physical.Contains(root) || parents.ContainsKey(root))
            throw new FormatException("Ragdoll root has no solid or incorrectly declares a parent.");

        order ??= new[] { root }.Concat(physical.Where(bone => bone != root).Order()).ToArray();
        if (!physical.SetEquals(order) || order.Length != physical.Count || order[0] != root)
            throw new FormatException("Ragdoll solid order does not match its active physical bones.");
        float? Property(int bone, string command) =>
            solidProperties.TryGetValue((bone, command), out float value) ? value : null;
        var solids = order.Select(bone => new StudioRagdollSolid(bone, Property(bone, "$jointmass"),
            Property(bone, "$jointinertia") ?? inertia, Property(bone, "$jointdamping") ?? damping,
            Property(bone, "$jointrotdamping") ?? rotationDamping, surfaces.GetValueOrDefault(bone) ?? surface,
            bone == root ? null : parents.TryGetValue(bone, out int parent) ? parent : PhysicalParent(bone) ?? root,
            Property(bone, "$jointmassbias"))).ToArray();
        if (solidProperties.Keys.Any(key => !physical.Contains(key.Item1))
            || parents.Keys.Any(bone => !physical.Contains(bone))
            || surfaces.Keys.Any(bone => !physical.Contains(bone)))
            throw new FormatException("Joint properties refer to a bone without a collision solid.");
        var solidsByBone = solids.ToDictionary(solid => solid.Bone);
        var constraints = new List<StudioJointConstraint>();
        foreach (var ((bone, axis), values) in axes)
        {
            if (!solidsByBone.TryGetValue(bone, out var solid) || solid.Parent is not int parent)
                throw new FormatException("Joint constraints require a nonroot collision solid.");
            constraints.Add(new StudioJointConstraint(bone, parent, axis, values.Min, values.Max, values.Friction));
        }
        var ragdoll = new StudioRagdoll(root, solids, constraints.ToArray(), noSelfCollisions,
            pairs.ToArray(), merges.ToArray(), animated);
        ValidateRagdoll(ragdoll, bones);
        var hulls = new List<StudioCollisionHull>();
        foreach (var solid in solids)
        {
            foreach (var group in groups.Where(item => item.Key.Bone == solid.Bone))
            {
                var vertices = new List<Vector3>();
                var lookup = new Dictionary<Vector3, int>();
                int[] indices = group.Value.Select(point =>
                {
                    if (lookup.TryAdd(point, vertices.Count))
                        vertices.Add(point);
                    return lookup[point];
                }).ToArray();
                hulls.Add(new StudioCollisionHull(vertices.ToArray(), indices, solid.Bone));
            }
        }
        return new StudioCollision(hulls.ToArray(), mass, ragdoll);
    }

    private static string ArticulatedQc(string relative, StudioCollision collision, StudioBone[] bones)
    {
        if (relative.Any(ch => ch is '"' or '\r' or '\n'))
            throw new FormatException("Collision SMD path cannot be quoted in QC.");
        var ragdoll = collision.Ragdoll ?? throw new FormatException("Missing ragdoll data.");
        var output = new StringBuilder($"$collisionjoints \"{relative}\" {{\n");
        string Name(int bone) => $"\"{bones[bone].Name}\"";
        output.Append(CultureInfo.InvariantCulture,
            $"  $mass {collision.Mass:R}\n  $rootbone {Name(ragdoll.RootBone)}\n");
        if (collision.Hulls.GroupBy(hull => hull.Bone).Any(group => group.Count() > 1))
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
