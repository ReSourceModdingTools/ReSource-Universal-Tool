using System.Numerics;

static partial class StudioCompiler
{
    // The game unions the box of the playing sequence with the box of the model to decide what is
    // drawn, so each sequence needs the space its own poses fill, not the space of the bind pose.
    private readonly record struct BoneBox(Vector3 Center, Vector3 Extent, bool Used);

    private static Matrix4x4 PoseMatrix(StudioPose pose) =>
        Matrix4x4.CreateScale(pose.Scale ?? Vector3.One) * Matrix4x4.CreateFromQuaternion(pose.Rotation)
        * Matrix4x4.CreateTranslation(pose.Position);

    // The part of the mesh each bone carries, in the space of the bone. Without a mesh (animation-only
    // sources) every joint reaches as far as its nearest neighbour in the skeleton.
    private static BoneBox[] SequenceBoneBoxes(StudioBone[] bones, IReadOnlyList<Corner> corners)
    {
        var boxes = new BoneBox[bones.Length];
        if (corners.Count == 0)
        {
            var reach = new float[bones.Length];
            Array.Fill(reach, float.PositiveInfinity);
            for (int i = 0; i < bones.Length; i++)
            {
                float length = bones[i].Bind.Position.Length();
                if (bones[i].Parent < 0 || length < 1e-3f)
                    continue;
                reach[i] = MathF.Min(reach[i], length);
                reach[bones[i].Parent] = MathF.Min(reach[bones[i].Parent], length);
            }
            for (int i = 0; i < bones.Length; i++)
                boxes[i] = new(Vector3.Zero, new Vector3(float.IsFinite(reach[i]) ? reach[i] : 0), true);
            return boxes;
        }
        var toBone = new Matrix4x4[bones.Length];
        var low = new Vector3[bones.Length];
        var high = new Vector3[bones.Length];
        Array.Fill(low, new Vector3(float.PositiveInfinity));
        Array.Fill(high, new Vector3(float.NegativeInfinity));
        for (int i = 0; i < bones.Length; i++)
            if (!Matrix4x4.Invert(CollisionBoneToModel(bones, i), out toBone[i]))
                throw new FormatException($"Bone '{bones[i].Name}' has a singular bind pose.");
        foreach (Corner corner in corners)
        {
            foreach (BoneWeight weight in corner.Weights ?? [new BoneWeight(0, 1)])
            {
                if (weight.Weight <= 0 || (uint)weight.Bone >= bones.Length)
                    continue;
                Vector3 point = Vector3.Transform(corner.Position, toBone[weight.Bone]);
                low[weight.Bone] = Vector3.Min(low[weight.Bone], point);
                high[weight.Bone] = Vector3.Max(high[weight.Bone], point);
            }
        }
        for (int i = 0; i < bones.Length; i++)
            if (low[i].X <= high[i].X)
                boxes[i] = new((low[i] + high[i]) * 0.5f, (high[i] - low[i]) * 0.5f, true);
        return boxes;
    }

    private static int[] ParentsFirst(StudioBone[] bones)
    {
        var depth = new int[bones.Length];
        for (int i = 0; i < bones.Length; i++)
            for (int at = bones[i].Parent; at >= 0; at = bones[at].Parent)
                if ((uint)at >= bones.Length || ++depth[i] > bones.Length)
                    throw new FormatException($"Bone '{bones[i].Name}' has an invalid hierarchy.");
        return Enumerable.Range(0, bones.Length).OrderBy(i => depth[i]).ToArray();
    }

    private static (Vector3 Min, Vector3 Max) SequenceBounds(StudioBone[] bones, BoneBox[] boxes, StudioClip clip)
    {
        var min = new Vector3(float.PositiveInfinity);
        var max = new Vector3(float.NegativeInfinity);
        var world = new Matrix4x4[bones.Length];
        int[] order = ParentsFirst(bones);
        foreach (StudioPose[][] variant in (StudioPose[][][])[clip.Frames, .. clip.Blend?.AdditionalFrames ?? []])
            foreach (StudioPose[] frame in variant)
            {
                if (frame.Length != bones.Length)
                    throw new FormatException($"Sequence '{clip.Name}' does not match its skeleton.");
                foreach (int i in order)
                {
                    // An additive clip holds offsets from the pose under it.
                    StudioPose pose = clip.Additive
                        ? new(bones[i].Bind.Position + frame[i].Position,
                            Quaternion.Normalize(bones[i].Bind.Rotation * frame[i].Rotation), frame[i].Scale)
                        : frame[i];
                    int parent = bones[i].Parent;
                    world[i] = parent < 0 ? PoseMatrix(pose) : PoseMatrix(pose) * world[parent];
                    if (!boxes[i].Used)
                        continue;
                    Matrix4x4 m = world[i];
                    Vector3 center = Vector3.Transform(boxes[i].Center, m), size = boxes[i].Extent;
                    var extent = new Vector3(
                        MathF.Abs(m.M11) * size.X + MathF.Abs(m.M21) * size.Y + MathF.Abs(m.M31) * size.Z,
                        MathF.Abs(m.M12) * size.X + MathF.Abs(m.M22) * size.Y + MathF.Abs(m.M32) * size.Z,
                        MathF.Abs(m.M13) * size.X + MathF.Abs(m.M23) * size.Y + MathF.Abs(m.M33) * size.Z);
                    min = Vector3.Min(min, center - extent);
                    max = Vector3.Max(max, center + extent);
                }
            }
        return min.X <= max.X ? (min, max) : (Vector3.Zero, Vector3.Zero);
    }
}
