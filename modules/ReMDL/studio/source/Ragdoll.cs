using System.Globalization;
using System.Text;

sealed record StudioRagdollSolid(int Bone, float? Mass = null, float Inertia = 1,
    float Damping = 0, float RotDamping = 0, string Surface = "default", int? Parent = null,
    float? MassBias = null);
sealed record StudioJointConstraint(int Bone, int Parent, int Axis, float Min, float Max, float Friction);
sealed record StudioJointPair(int First, int Second);
sealed record StudioRagdoll(int RootBone, StudioRagdollSolid[] Solids, StudioJointConstraint[] Constraints,
    bool NoSelfCollisions = false, StudioJointPair[]? Pairs = null, StudioJointPair[]? Merges = null,
    float[]? AnimatedFriction = null)
{
    /// <summary>False when no root is stated. The first parentless solid then stands in RootBone.</summary>
    public bool RootStated { get; init; } = true;
    /// <summary>A joint may have more than 1 shape, stated also when none has.</summary>
    public bool Concave { get; init; }
}

static partial class StudioCompiler
{
    private static readonly string[] JointAxes = ["x", "y", "z"];
    private static readonly string[] AnimatedFrictionKeys =
        ["animfrictiontimein", "animfrictiontimeout", "animfrictiontimehold", "animfrictionmin", "animfrictionmax"];

    private static Matrix4x4 CollisionBoneToModel(StudioBone[] bones, int bone)
    {
        var transform = Matrix4x4.Identity;
        int steps = 0;
        for (int index = bone; index >= 0; index = bones[index].Parent)
        {
            if ((uint)index >= bones.Length || ++steps > bones.Length)
                throw new FormatException("Collision bone has an invalid hierarchy.");
            StudioPose bind = bones[index].Bind;
            transform *= Matrix4x4.CreateScale(bind.Scale ?? Vector3.One) *
                Matrix4x4.CreateFromQuaternion(bind.Rotation) * Matrix4x4.CreateTranslation(bind.Position);
        }
        return transform;
    }

    private static int PhysicsSolidForBone(StudioCollision collision, int bone, StudioBone[] bones)
    {
        var ragdoll = collision.Ragdoll;
        if (ragdoll is null)
            return 0;
        for (int ancestor = bone; ancestor >= 0; ancestor = bones[ancestor].Parent)
        {
            int solid = Array.FindIndex(ragdoll.Solids, solid => solid.Bone == ancestor);
            if (solid >= 0)
                return solid;
        }
        return Array.FindIndex(ragdoll.Solids, solid => solid.Bone == ragdoll.RootBone);
    }

    private static (float Mass, StudioRagdoll? Ragdoll, StudioRagdollSolid Solid, CollisionTextBlock[]? Blocks)
        ReadRagdollProperties(string text,
        StudioBone[] bones, int solidCount, int[]? nativeBoneIds = null)
    {
        // 32 solids: the native ragdoll collision masks are 32-bit. The text itself is already in memory and is
        // parsed linearly, so no separate size or block-count budget applies.
        if (solidCount is < 1 or > 32)
            throw new FormatException("Physics solid count is outside the native 1 to 32 range.");
        var fields = text.Replace("\0", "").Split('\n').SelectMany(Tokenize).ToArray();
        var blocks = ReadCollisionBlocks(fields);
        var sections = blocks.Select(block => (Name: block.Name.ToLowerInvariant(), Fields: block.Fields
            .Select(pair => new KeyValuePair<string, string>(pair.Key.ToLowerInvariant(), pair.Value)).ToArray()))
            .ToList();
        // Everything the compiler does not generate is kept in order.
        CollisionTextBlock[]? kept = blocks.Where(block => !IsGeneratedCollisionBlock(block.Name)).ToArray();
        if (kept.Length == 0)
            kept = null;

        string? Value(KeyValuePair<string, string>[] values, string key) =>
            values.FirstOrDefault(pair => pair.Key == key).Value;
        float? NumberOrNull(KeyValuePair<string, string>[] values, string key) =>
            Value(values, key) is { } value ? Number(value) : null;
        var solidRows = sections.Where(section => section.Name == "solid")
            .Select(section => section.Fields).ToArray();
        var edit = sections.FirstOrDefault(section => section.Name == "editparams").Fields ?? [];
        var constraints = sections.Where(section => section.Name == "ragdollconstraint")
            .Select(section => section.Fields).ToArray();
        bool articulated = solidCount > 1 || constraints.Length > 0 || !string.IsNullOrEmpty(Value(edit, "rootname"))
            || nativeBoneIds?.Any(index => index > 0) == true;
        // A total of 0 means that none was set. The solids then have their own.
        float mass = NumberOrNull(edit, "totalmass") is { } total && total != 0 ? total
            : solidRows.Length == 0 ? 1 : solidRows.Sum(row => NumberOrNull(row, "mass") ?? 1);
        if (!float.IsFinite(mass) || mass <= 0)
            throw new FormatException("Invalid PHY mass.");
        StudioRagdollSolid Solid(int bone, int? parent, KeyValuePair<string, string>[] row) =>
            new(bone, NumberOrNull(row, "mass"), NumberOrNull(row, "inertia") ?? 1, NumberOrNull(row, "damping") ?? 0,
                NumberOrNull(row, "rotdamping") ?? 0, Value(row, "surfaceprop") ?? "default", parent,
                NumberOrNull(row, "massbias"));
        var single = Solid(0, null, solidRows.FirstOrDefault() ?? []);
        if (!articulated)
            return (mass, null, single, kept);
        // A ragdoll is a tree: at most one constraint per non-root solid.
        if (solidRows.Length != solidCount || constraints.Length > solidCount - 1)
            throw new FormatException("PHY ragdoll solids or constraints do not match its binary geometry.");
        var boneIds = bones.Select((bone, index) => (bone.Name, index))
            .ToDictionary(item => item.Name, item => item.index, StringComparer.OrdinalIgnoreCase);
        int FindBone(string? name) => name is not null && boneIds.TryGetValue(name, out int index)
            ? index : throw new FormatException($"PHY references unknown skeleton bone {name}.");
        var solids = new StudioRagdollSolid[solidCount];
        foreach (var row in solidRows)
        {
            int index = ReadIntField(Value(row, "index") ?? "", "physics solid index");
            if ((uint)index >= solidCount || solids[index] is not null)
                throw new FormatException("Invalid or duplicate PHY solid index.");
            int bone = FindBone(Value(row, "name"));
            if (nativeBoneIds is not null && nativeBoneIds[index] >= 0 && nativeBoneIds[index] != bone)
                throw new FormatException("Physics solid bone differs between compact ledge and properties.");
            // A solid that names itself as its parent is a root.
            solids[index] = Solid(bone,
                Value(row, "parent") is { Length: > 0 } parent && FindBone(parent) != bone ? FindBone(parent) : null, row);
        }
        int SolidBone(string? value)
        {
            int index = ReadIntField(value ?? "", "physics solid index");
            return (uint)index < solidCount ? solids[index].Bone
                : throw new FormatException("Constraint references a missing physics solid.");
        }
        var joints = new List<StudioJointConstraint>();
        foreach (var row in constraints)
        {
            int child = SolidBone(Value(row, "child"));
            int parent = SolidBone(Value(row, "parent"));
            for (int axis = 0; axis < 3; axis++)
            {
                string key = JointAxes[axis];
                joints.Add(new StudioJointConstraint(child, parent, axis,
                    NumberOrNull(row, key + "min") ?? 0, NumberOrNull(row, key + "max") ?? 0,
                    NumberOrNull(row, key + "friction") ?? 0));
            }
        }
        var rules = sections.FirstOrDefault(section => section.Name == "collisionrules").Fields ?? [];
        var pairs = new List<StudioJointPair>();
        foreach (var entry in rules.Where(pair => pair.Key == "collisionpair"))
        {
            string[] pair = entry.Value.Split(',');
            if (pair.Length != 2)
                throw new FormatException("Malformed native collision pair.");
            pairs.Add(new StudioJointPair(SolidBone(pair[0]), SolidBone(pair[1])));
        }
        var merges = new List<StudioJointPair>();
        foreach (var entry in edit.Where(pair => pair.Key == "jointmerge"))
        {
            string[] pair = entry.Value.Split(',');
            if (pair.Length != 2)
                throw new FormatException("Malformed native joint merge.");
            merges.Add(new StudioJointPair(FindBone(pair[0]), FindBone(pair[1])));
        }
        var friction = sections.FirstOrDefault(section => section.Name == "animatedfriction").Fields;
        float[]? animated = friction is null ? null : AnimatedFrictionKeys
            .Select(key => NumberOrNull(friction, key) ?? 0).ToArray();
        bool noSelf = Value(rules, "selfcollisions") is "0" or "false"
            || Value(rules, "noselfcollisions") is "1" or "true"
            || Value(edit, "noselfcollisions") is "1" or "true";
        string? label = Value(edit, "rootname");
        bool rootStated = !string.IsNullOrEmpty(label);
        int root = rootStated ? FindBone(label) : (solids.FirstOrDefault(solid => solid.Parent is null) ?? solids[0]).Bone;
        var ragdoll = new StudioRagdoll(root, solids, joints.ToArray(), noSelf, pairs.ToArray(), merges.ToArray(),
            animated) { RootStated = rootStated, Concave = Value(edit, "concave") is "1" or "true" };
        ValidateRagdoll(ragdoll, bones);
        return (mass, ragdoll, single, kept);
    }

    /// <summary>The properties of a model whose collision is 1 solid without joints.</summary>
    private static string WriteSolidProperties(StudioCollision collision, string modelSurface, float volume,
        bool apex)
    {
        var solid = collision.Solid;
        string surface = solid.Surface.Length != 0 ? solid.Surface : modelSurface;
        return FormattableString.Invariant($"solid {{\n\"index\" \"0\"\n\"name\" \"collision\"\n")
            + FormattableString.Invariant($"\"mass\" \"{collision.Mass:R}\"\n\"surfaceprop\" \"{surface}\"\n")
            + FormattableString.Invariant($"\"damping\" \"{solid.Damping:R}\"\n\"rotdamping\" \"{solid.RotDamping:R}\"\n")
            + FormattableString.Invariant($"\"inertia\" \"{solid.Inertia:R}\"\n\"volume\" \"{volume:R}\"\n}}\n")
            + FormattableString.Invariant($"editparams {{\n\"rootname\" \"\"\n\"totalmass\" \"{collision.Mass:R}\"\n")
            // Season 3 states it for every model, TF|2 only when it is set.
            + (collision.Hulls.Length > 1 ? "\"concave\" \"1\"\n" : apex ? "\"concave\" \"0\"\n" : "") + "}\n";
    }

    private static string WriteRagdollProperties(StudioCollision collision, StudioBone[] bones, float[] volumes)
    {
        var ragdoll = collision.Ragdoll ?? throw new FormatException("Missing articulated physics metadata.");
        ValidateRagdoll(ragdoll, bones);
        if (volumes.Length != ragdoll.Solids.Length || volumes.Any(volume => !float.IsFinite(volume) || volume <= 0))
            throw new FormatException("Invalid ragdoll solid volume.");
        var ordinals = ragdoll.Solids.Select((solid, index) => (solid.Bone, index))
            .ToDictionary(item => item.Bone, item => item.index);
        double unassignedVolume = 0;
        double explicitMass = 0;
        for (int i = 0; i < volumes.Length; i++)
        {
            if (ragdoll.Solids[i].Mass is float specified)
                explicitMass += specified;
            else
                unassignedVolume += volumes[i] * (ragdoll.Solids[i].MassBias ?? 1);
        }
        if (unassignedVolume > 0 && collision.Mass <= explicitMass)
            throw new FormatException("Explicit ragdoll solid masses exhaust the requested total mass.");
        var text = new StringBuilder();
        void Pair(string key, string value) => text.Append($"\"{key}\" \"{value}\"\n");
        void Float(string key, float value) => Pair(key, value.ToString("R", CultureInfo.InvariantCulture));
        void Integer(string key, int value) => Pair(key, value.ToString(CultureInfo.InvariantCulture));
        for (int i = 0; i < ragdoll.Solids.Length; i++)
        {
            var solid = ragdoll.Solids[i];
            text.Append("solid {\n");
            Integer("index", i);
            Pair("name", bones[solid.Bone].Name);
            if (solid.Parent is int parent)
                Pair("parent", bones[parent].Name);
            Float("mass", solid.Mass ?? (float)((collision.Mass - explicitMass)
                * volumes[i] * (solid.MassBias ?? 1) / unassignedVolume));
            Pair("surfaceprop", solid.Surface);
            Float("damping", solid.Damping);
            Float("rotdamping", solid.RotDamping);
            Float("inertia", solid.Inertia);
            Float("volume", volumes[i]);
            if (solid.MassBias is float bias)
                Float("massbias", bias);
            text.Append("}\n");
        }
        foreach (var solid in ragdoll.Solids)
        {
            if (solid.Parent is not int parent)
                continue;
            var axes = ragdoll.Constraints.Where(rule => rule.Bone == solid.Bone)
                .ToDictionary(rule => rule.Axis);
            text.Append("ragdollconstraint {\n");
            Integer("parent", ordinals[parent]);
            Integer("child", ordinals[solid.Bone]);
            for (int axis = 0; axis < 3; axis++)
            {
                var constraint = axes.GetValueOrDefault(axis);
                string key = JointAxes[axis];
                Float(key + "min", constraint?.Min ?? 0);
                Float(key + "max", constraint?.Max ?? 0);
                Float(key + "friction", constraint?.Friction ?? 0);
            }
            text.Append("}\n");
        }
        if (ragdoll.NoSelfCollisions || ragdoll.Pairs is { Length: > 0 })
        {
            text.Append("collisionrules {\n");
            if (ragdoll.NoSelfCollisions)
                Pair("selfcollisions", "0");
            foreach (var pair in ragdoll.Pairs ?? [])
                Pair("collisionpair", FormattableString.Invariant($"{ordinals[pair.First]},{ordinals[pair.Second]}"));
            text.Append("}\n");
        }
        if (ragdoll.AnimatedFriction is { } values)
        {
            text.Append("animatedfriction {\n");
            for (int i = 0; i < values.Length; i++)
                Float(AnimatedFrictionKeys[i], values[i]);
            text.Append("}\n");
        }
        text.Append("editparams {\n");
        Pair("rootname", ragdoll.RootStated ? bones[ragdoll.RootBone].Name : "");
        Float("totalmass", collision.Mass);
        if (ragdoll.Concave)
            Pair("concave", "1");
        foreach (var merge in ragdoll.Merges ?? [])
            Pair("jointmerge", $"{bones[merge.First].Name},{bones[merge.Second].Name}");
        text.Append("}\n");
        return text.ToString();
    }

    private static void ValidateRagdoll(StudioRagdoll ragdoll, StudioBone[] bones)
    {
        if (ragdoll.Solids.Length is < 1 or > 32)
            throw new FormatException($"The ragdoll has {ragdoll.Solids.Length} solids. The format holds 1 to 32.");
        var byBone = new Dictionary<int, StudioRagdollSolid>();
        foreach (var solid in ragdoll.Solids)
        {
            if ((uint)solid.Bone >= bones.Length || !byBone.TryAdd(solid.Bone, solid))
                throw new FormatException("Invalid or duplicate ragdoll solid bone.");
            ValidateBoneName(bones[solid.Bone].Name);
            ValidateBoneName(solid.Surface);
            if (solid.Mass is float mass && (!float.IsFinite(mass) || mass <= 0)
                || solid.MassBias is float bias && (!float.IsFinite(bias) || bias <= 0)
                || !float.IsFinite(solid.Inertia) || solid.Inertia <= 0
                || !float.IsFinite(solid.Damping) || solid.Damping < 0
                || !float.IsFinite(solid.RotDamping) || solid.RotDamping < 0)
                throw new FormatException("Ragdoll inertia, mass or damping is invalid.");
            if (solid.Parent is int parent && (parent == solid.Bone || solid.Bone == ragdoll.RootBone))
                throw new FormatException($"The ragdoll part {bones[solid.Bone].Name} cannot hang on another part.");
        }
        var keys = new HashSet<(int Bone, int Axis)>();
        foreach (var rule in ragdoll.Constraints)
        {
            if (!byBone.TryGetValue(rule.Bone, out var solid) || solid.Parent != rule.Parent
                || rule.Axis is < 0 or > 2 || !keys.Add((rule.Bone, rule.Axis))
                || !float.IsFinite(rule.Min) || !float.IsFinite(rule.Max) || rule.Min > rule.Max
                || !float.IsFinite(rule.Friction) || rule.Friction < 0)
                throw new FormatException("Invalid or duplicate ragdoll axis constraint.");
        }
        foreach (var pair in ragdoll.Pairs ?? [])
            if (!byBone.ContainsKey(pair.First) || !byBone.ContainsKey(pair.Second) || pair.First == pair.Second)
                throw new FormatException("Ragdoll collision pair references an invalid solid.");
        foreach (var merge in ragdoll.Merges ?? [])
            if ((uint)merge.First >= bones.Length || (uint)merge.Second >= bones.Length || merge.First == merge.Second
                || bones[merge.First].Name.Contains(',') || bones[merge.Second].Name.Contains(','))
                throw new FormatException("Ragdoll merge references an invalid named bone.");
        if (ragdoll.AnimatedFriction is { } values
            && (values.Length != 5 || values.Any(value => !float.IsFinite(value)) || values[3] > values[4]))
            throw new FormatException("Invalid animated ragdoll friction.");
    }
}
