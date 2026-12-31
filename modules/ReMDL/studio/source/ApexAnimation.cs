using System.Text;

static partial class StudioCompiler
{
    private const int ApexSeqSize = 208;
    private const int ApexAnimValid = 0x20000;
    private const float ApexRotationStep = 0.00019175345f;
    private const int ApexSectionFrames = 61;

    private const int ApexAdditiveFlag = 0x4;
    /// <summary>An animation without any track. Its flags do not say "additive": the sequence decides.</summary>
    private const int AnimAllZerosFlag = 0x20;
    private const int ApexPostFlag = 0x10;
    private const int ApexFrameMovementFlag = 0x40000;
    private const float ApexScaleStep = 0.0030518509f;

    private static Dictionary<string, int> WriteApexPoseParameters(ApexBuffer model, StudioAsset asset)
    {
        var parameters = ResolvePoseParameters(asset);
        var ids = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        if (parameters.Length == 0) return ids;
        model.Align(4);
        int table = model.Reserve(20 * parameters.Length);
        model.Int(0x134, parameters.Length);
        model.Int(0x138, table);
        for (int i = 0; i < parameters.Length; i++)
        {
            var parameter = parameters[i]; ids.Add(parameter.Name, i);
            int row = table + 20 * i;
            model.Int(row, model.String(parameter.Name) - row);
            model.Int(row + 4, parameter.Loop == 0 ? 0 : 1);
            model.Float(row + 8, parameter.Start);
            model.Float(row + 12, parameter.End);
            model.Float(row + 16, parameter.Loop);
        }
        return ids;
    }

    // S3 uses inline v7-style sequence descriptors and nibble-flag RLE.
    private static void WriteApexClip(ApexBuffer model, int seq, StudioBone[] bones, int ikChainCount,
        StudioClip clip, BoneBox[] boxes, int xParameter = -1, int yParameter = -1,
        StudioTransitions? transitions = null, IReadOnlyDictionary<string, ulong>? layerGuids = null,
        IReadOnlyDictionary<string, int>? poseParameters = null)
    {
        int width = clip.Blend?.Width ?? 1;
        int height = clip.Blend?.Height ?? 1;
        int variants = checked(width * height);
        if (width < 1 || height < 1
            || (clip.Blend?.AdditionalFrames.Length ?? 0) != variants - 1
            || (width > 1 && xParameter < 0) || (height > 1 && yParameter < 0))
            throw new FormatException("Invalid Apex clip blend grid.");
        StudioPose[][][] samples = [clip.Frames, .. clip.Blend?.AdditionalFrames ?? []];
        int frames = clip.Frames.Length;
        if (frames < 1 || (long)frames * bones.Length * variants > MaxPoseSamples
            || samples.Any(variant => variant.Length != frames || variant.Any(frame => frame.Length != bones.Length))
            || !float.IsFinite(clip.Fps) || clip.Fps <= 0
            || (clip.RootMotion is not null && clip.RootMotion.Length != frames)
            || clip.Blend?.AdditionalMotion is { } moves && moves.Any(one => one.Length != frames))
            throw new FormatException("Unsupported Apex clip size or frame rate.");

        bool hasScale = samples.Any(variant => variant.Any(frame => frame.Any(pose => pose.Scale.HasValue)));
        int label = model.String(clip.Name);
        int empty = model.String("");
        model.Align(4);
        int weights = model.Reserve(bones.Length * 4);
        // The weight list has no count. Respawn's modifier table always follows it, also when it is empty, so the
        // distance between the 2 tells how many bones the clip has.
        model.Int(seq + 0xb8, model.Length - seq);
        WriteActivityModifiers(seq, clip.Modifiers, model.Reserve, model.Int, model.Byte, model.String);
        model.Align(4);
        int blend = model.Reserve(variants * 4);
        // The base pointer at +0 stays 0, also inside a model. Any other value tells the engine that the blend table holds
        // 16-bit indices into the model's own animation table, which these models do not have: it then reads the model
        // header as an animation. With 0 the table holds 32-bit offsets, as written here.
        model.Int(seq + 4, label - seq);
        model.Int(seq + 8, empty - seq);
        int flags = (clip.Loop ? 1 : 0) | (clip.Additive ? ApexAdditiveFlag : 0);
        model.Int(seq + 0x0c, flags | (frames == 1 ? 0x80000 : 0)
            | (hasScale ? ApexAnimValid : 0) | (clip.Post ? ApexPostFlag : 0) | (clip.Native?.Flags ?? 0)
            | (clip.Native?.CyclePose is null ? 0 : 0x80));
        model.Int(seq + 0x10, -1);
        var (min, max) = SequenceBounds(bones, boxes, clip);
        model.Vec(seq + 0x20, min);
        model.Vec(seq + 0x2c, max);
        model.Int(seq + 0x38, variants);
        model.Int(seq + 0x3c, blend - seq);
        model.Int(seq + 0x44, width);
        model.Int(seq + 0x48, height);
        model.Int(seq + 0x4c, xParameter);
        model.Int(seq + 0x50, yParameter);
        model.Float(seq + 0x68, clip.FadeIn);
        model.Float(seq + 0x6c, clip.FadeOut);
        if (clip.Transition is { } transition)
        {
            if (!float.IsFinite(transition.EntryPhase) || !float.IsFinite(transition.ExitPhase))
                throw new FormatException("Apex sequence transition phases must be finite.");
            model.Int(seq + 0x70, TransitionNodeId(transitions, transition.Entry));
            model.Int(seq + 0x74, TransitionNodeId(transitions, transition.Exit));
            model.Int(seq + 0x78, transition.Flags);
            model.Float(seq + 0x7c, transition.EntryPhase);
            model.Float(seq + 0x80, transition.ExitPhase);
        }
        model.Float(seq + 0x84, frames - 1);
        model.Int(seq + 0x9c, weights - seq);
        if (variants > 1)
        {
            int keys = model.Reserve(4 * (width + height));
            model.Int(seq + 0xa0, keys - seq);
            WriteApexBlendKeys(model, seq, keys, width, clip.Blend?.X, 0);
            WriteApexBlendKeys(model, seq, keys + 4 * width, height, clip.Blend?.Y, 1);
        }
        if (clip.BoneWeights is { } authoredWeights && (authoredWeights.Length != bones.Length
            || authoredWeights.Any(value => !float.IsFinite(value))))
            throw new FormatException("Apex sequence weight list does not match its skeleton.");
        for (int i = 0; i < bones.Length; i++)
            model.Float(weights + 4 * i, clip.BoneWeights?[i] ?? 1);

        WriteNativeSequence(model, seq, clip, bones.Length, poseParameters);
        WriteApexLayers(model, seq, clip, layerGuids, poseParameters);
        WriteSequenceLabels(54, seq, clip, model.Reserve, model.Int, model.Byte, model.String);
        WriteIkLocks(54, seq, clip.IkLocks, model.Reserve, model.Int, model.Float, ikChainCount);
        int motion = clip.RootMotion is null ? 0 : WriteApexFrameMovement(model, clip.RootMotion);
        int[] motions = Enumerable.Range(0, variants).Select(i => i == 0 || motion == 0
            || clip.Blend?.AdditionalMotion is not { } others || others[i - 1].SequenceEqual(clip.RootMotion!)
            ? motion : WriteApexFrameMovement(model, others[i - 1])).ToArray();
        for (int i = 0; i < variants; i++)
        {
            string name = "@" + clip.Name
                + (i == 0 ? "" : "_" + i.ToString(System.Globalization.CultureInfo.InvariantCulture));
            int anim = WriteApexAnimation(model, bones, samples[i], name, clip.Fps, flags, motions[i],
                clip.Native?.Animations is { } nativeAnimations ? nativeAnimations[i] : null);
            model.Int(blend + i * 4, anim - seq);
        }
    }

    private static void WriteApexBlendKeys(ApexBuffer model, int seq, int table, int count,
        StudioBlendAxis? axis, int dimension)
    {
        if (axis is null)
            return;
        if (!float.IsFinite(axis.Start) || !float.IsFinite(axis.End))
            throw new FormatException("Non-finite Apex blend range.");
        model.Float(seq + 0x54 + 4 * dimension, axis.Start);
        model.Float(seq + 0x5c + 4 * dimension, axis.End);
        float[]? explicitKeys = axis.Keys;
        if (explicitKeys is not null
            && (explicitKeys.Length != count || explicitKeys.Any(value => !float.IsFinite(value))))
            throw new FormatException("Apex pose key count or values are invalid.");
        for (int i = 0; i < count; i++)
            model.Float(table + 4 * i, explicitKeys?[i]
                ?? axis.Start + (axis.End - axis.Start) * (i / (float)Math.Max(1, count - 1)));
    }

    private static int WriteApexAnimation(ApexBuffer model, StudioBone[] bones, StudioPose[][] samples,
        string name, float fps, int flags, int motion, NativeAnimationFeatures? native = null)
    {
        int animName = model.String(name);
        model.Align(4);
        int anim = model.Reserve(52);
        int frames = samples.Length;
        model.Int(anim, -anim);
        model.Int(anim + 4, animName - anim);
        model.Float(anim + 8, fps);
        model.Int(anim + 12, ApexAnimValid | flags | (motion == 0 ? 0 : ApexFrameMovementFlag));
        model.Int(anim + 16, frames);
        if (motion != 0)
            model.Int(anim + 0x1c, motion - anim);

        WriteNativeAnimation(model, anim, native, frames, bones.Length);
        bool additive = (flags & ApexAdditiveFlag) != 0;
        if (frames <= ApexSectionFrames)
        {
            model.Int(anim + 0x20, WriteApexRle(model, bones, samples, additive, 0, frames) - anim);
            return anim;
        }

        int ordinarySections = (frames - 1) / ApexSectionFrames + 1;
        int sections = model.Reserve(4 * (ordinarySections + 1));
        model.Int(anim + 0x2c, sections - anim);
        model.Int(anim + 0x30, ApexSectionFrames);
        for (int section = 0; section < ordinarySections; section++)
        {
            int first = section * ApexSectionFrames;
            int sectionOffset = WriteApexRle(model, bones, samples, additive, first,
                Math.Min(ApexSectionFrames + 1, frames - first));
            model.Int(sections + 4 * section, sectionOffset - anim);
            if (section == 0)
                model.Int(anim + 0x20, sectionOffset - anim);
        }
        // Readers count the final static frame's section like the others, by its last index: 1 means 2 samples.
        int last = WriteApexRle(model, bones, [samples[^1], samples[^1]], additive, 0, 2);
        model.Int(sections + 4 * ordinarySections, last - anim);
        return anim;
    }

    private static int WriteApexRle(ApexBuffer model, StudioBone[] bones,
        StudioPose[][] frames, bool additive, int first, int count)
    {
        model.Align(2);
        int flagsSize = ((bones.Length + 3) / 4) * 2;
        int flags = model.Reserve(flagsSize);
        var boneFlags = new byte[flagsSize];

        var positions = new Vector3[count];
        var rotations = new Vector3[count];
        var scales = new Vector3[count];
        for (int bone = 0; bone < bones.Length; bone++)
        {
            float maxPosition = 0;
            bool hasScale = false;
            Vector3 baseScale = additive ? Vector3.One : bones[bone].Bind.Scale ?? Vector3.One;
            for (int k = 0; k < count; k++)
            {
                StudioPose pose = frames[first + k][bone];
                Vector3 position = additive ? pose.Position : pose.Position - bones[bone].Bind.Position;
                if (!float.IsFinite(position.LengthSquared()) || !float.IsFinite(pose.Rotation.LengthSquared())
                    || pose.Rotation.LengthSquared() < 1e-10f)
                    throw new FormatException("Apex clip contains an invalid bone pose.");
                Vector3 scale = pose.Scale ?? baseScale;
                scales[k] = scale - baseScale;
                Vector3 scaleMagnitude = Vector3.Abs(scales[k]);
                if (!float.IsFinite(scales[k].LengthSquared())
                    || MathF.Max(scaleMagnitude.X, MathF.Max(scaleMagnitude.Y, scaleMagnitude.Z))
                        > ApexScaleStep * short.MaxValue)
                    throw new FormatException("Apex clip scale exceeds native range.");
                hasScale |= pose.Scale.HasValue;
                positions[k] = position;
                rotations[k] = ApexClipEuler(Quaternion.Normalize(pose.Rotation));
                Vector3 abs = Vector3.Abs(position);
                maxPosition = Math.Max(maxPosition, Math.Max(abs.X, Math.Max(abs.Y, abs.Z)));
            }
            float positionStep = Math.Max(1f / 4096, maxPosition / 32767);
            boneFlags[bone / 2] |= (byte)((hasScale ? 7 : 3) << ((bone & 1) * 4));
            int record = model.Reserve(hasScale ? 18 : 14);
            model.Float(record + 2, positionStep);
            WriteApexAxisTracks(model, record + 6, positions, positionStep);
            WriteApexAxisTracks(model, record + 10, rotations, ApexRotationStep);
            if (hasScale)
                WriteApexAxisTracks(model, record + 14, scales, ApexScaleStep);
            int size = model.Length - record;
            // The record header stores a 13-bit byte size beneath the 3 animated-channel bits.
            if (size > 0x1fff)
                throw new FormatException("Apex animation bone record exceeds its 13-bit size field.");
            model.UShort(record, (ushort)(size | ((hasScale ? 7 : 6) << 13)));
        }
        for (int i = 0; i < boneFlags.Length; i++)
            model.Byte(flags + i, boneFlags[i]);
        return flags;
    }

    private static void WriteApexAxisTracks(ApexBuffer model, int pointer, Vector3[] values, float scale)
    {
        int stride = values.Length + 1;
        int target = model.Reserve(6 * stride);
        int delta = target - pointer;
        if (delta > 0x1fff || 2 * stride > byte.MaxValue)
            throw new FormatException("Apex animation channel is too large.");
        model.UShort(pointer, (ushort)(delta | (7 << 13)));
        model.Byte(pointer + 2, (byte)stride);
        model.Byte(pointer + 3, (byte)(2 * stride));
        for (int axis = 0; axis < 3; axis++)
        {
            int track = target + 2 * axis * stride;
            model.Byte(track + 1, (byte)values.Length);
            for (int k = 0; k < values.Length; k++)
            {
                int sample = Math.Clamp((int)MathF.Round(values[k][axis] / scale), short.MinValue, short.MaxValue);
                model.UShort(track + 2 * (k + 1), unchecked((ushort)(short)sample));
            }
        }
    }

    private static int WriteApexFrameMovement(ApexBuffer model, Vector4[] frames)
    {
        model.Align(4);
        int sections = (frames.Length - 1) / ApexSectionFrames + 1;
        int movement = model.Reserve(20 + sections * 4);
        model.Int(movement + 16, ApexSectionFrames);
        var scale = new float[4];
        for (int axis = 0; axis < 4; axis++)
        {
            float largest = 0;
            foreach (Vector4 pose in frames)
            {
                float value = ApexMotionSample(pose, axis);
                if (!float.IsFinite(value))
                    throw new FormatException("Non-finite Apex root-motion sample.");
                largest = Math.Max(largest, MathF.Abs(value));
            }
            scale[axis] = Math.Max(1f / 4096, largest / short.MaxValue);
            model.Float(movement + axis * 4, scale[axis]);
        }
        for (int part = 0; part < sections; part++)
        {
            int first = part * ApexSectionFrames;
            int count = Math.Min(ApexSectionFrames + 1, frames.Length - first);
            int section = model.Reserve(8);
            model.Int(movement + 20 + 4 * part, section - movement);
            for (int axis = 0; axis < 4; axis++)
            {
                int channel = model.Reserve(2 * (count + 1));
                model.UShort(section + 2 * axis, checked((ushort)(channel - section)));
                model.Byte(channel + 1, checked((byte)count));
                for (int frame = 0; frame < count; frame++)
                {
                    int value = Math.Clamp((int)MathF.Round(
                        ApexMotionSample(frames[first + frame], axis) / scale[axis]), short.MinValue, short.MaxValue);
                    model.UShort(channel + 2 + 2 * frame, unchecked((ushort)(short)value));
                }
            }
        }
        return movement;
    }

    private static float ApexMotionSample(Vector4 value, int axis) =>
        axis == 3 ? value.W * (180 / MathF.PI) : value[axis];

    private static Vector4[] ReadApexFrameMovement(ModelInput model, int movement, int count)
    {
        model.Check(movement, 20);
        int framesPerSection = model.I32(movement + 16);
        if (framesPerSection <= 0)
            throw new FormatException("Invalid Apex root-motion section length.");
        int sectionCount = (count - 1) / framesPerSection + 1;
        model.Check(movement + 20, sectionCount * 4);
        var output = new Vector4[count];
        for (int part = 0; part < sectionCount; part++)
        {
            int first = part * framesPerSection;
            int partFrames = Math.Min(framesPerSection, count - first);
            int relativeSection = model.I32(movement + 20 + 4 * part);
            if (relativeSection < 20 + sectionCount * 4)
                throw new FormatException("Invalid Apex root-motion section offset.");
            int section = checked(movement + relativeSection);
            model.Check(section, 8);
            var axisValues = new Vector3[partFrames];
            for (int axis = 0; axis < 4; axis++)
            {
                int relativeChannel = model.U16(section + 2 * axis);
                if (relativeChannel == 0)
                    continue;
                if (relativeChannel < 8)
                    throw new FormatException("Invalid Apex root-motion channel offset.");
                float scale = model.F32(movement + 4 * axis);
                if (!float.IsFinite(scale))
                    throw new FormatException("Invalid Apex root-motion scale.");
                ReadApexTrack(model, checked(section + relativeChannel), axisValues, 0, scale, 0);
                for (int frame = 0; frame < partFrames; frame++)
                {
                    float value = axisValues[frame].X;
                    if (!float.IsFinite(value))
                        throw new FormatException("Invalid Apex root-motion sample.");
                    output[first + frame][axis] = axis == 3 ? value * (MathF.PI / 180) : value;
                }
            }
        }
        return output;
    }

    private static void DecompileApexAnimation(string input, string rig, string output)
    {
        if (!Path.GetExtension(input).Equals(".rseq", StringComparison.OrdinalIgnoreCase))
            throw new FormatException("Expected an Apex Season 3 .rseq input.");
        var (rigFile, bones) = OpenApexRig(rig);
        var model = ModelInput.Open(input);
        CheckApexSequenceRig(model, bones.Length);

        int budget = MaxPoseSamples;
        var clip = DecodeApexSequence(model, 0, bones, ref budget, rigFile,
                ReadTransitionTable(rigFile, 54))
            ?? throw new FormatException("The RSEQ contains no supported animation clip.");
        string stem = Path.GetFileNameWithoutExtension(input);
        ValidateModelName(stem + ".mdl");
        var qc = new StringBuilder();
        var files = new Dictionary<string, byte[]>();
        StudioIkChain[] chains = clip.IkLocks is { Length: > 0 } ? ReadIkChains(rigFile, 54, bones.Length) : [];
        AppendPoseParameterQc(qc, ReadPoseParameters(rigFile, 54));
        AppendEditableSequence(qc, files, stem, "", bones, clip, chains);
        files.Add(".qci", Encoding.UTF8.GetBytes(qc.ToString()));
        WriteOutputs(output, stem, files);
    }

    private static void CheckApexSequenceRig(ModelInput model, int boneCount)
    {
        int weightList = model.I32(0x9c);
        if (weightList < ApexSeqSize)
            throw new FormatException("The RSEQ has no identifiable full rig weight table.");
        int nextTable = new[] { 4, 8, 0x1c, 0x3c, 0x98, 0xa0, 0xa8, 0xac, 0xb8, 0xc8 }
            .Select(model.I32).Where(offset => offset > weightList).DefaultIfEmpty(model.Length).Min();
        if (nextTable - weightList != boneCount * 4)
            throw new FormatException("The RSEQ bone count does not match the supplied rig layout.");
        model.Check(weightList, boneCount * 4);
    }

    private static StudioBone[] ReadApexRig(string path) => OpenApexRig(path).Bones;

    private static (ModelInput Rig, StudioBone[] Bones) OpenApexRig(string path)
    {
        if (!Path.GetExtension(path).Equals(".rrig", StringComparison.OrdinalIgnoreCase))
            throw new FormatException("Expected a loose Apex Season 3 .rrig.");
        var rig = ModelInput.Open(path);
        ValidateModelLayout(rig, 54);
        if (rig.I32(0x50) != rig.Length || rig.I32(0xec) != 0)
            throw new FormatException("Expected a loose Apex Season 3 IDST v54 animation rig.");
        return (rig, ReadBinaryBones(rig, rig.I32(0xa4), rig.I32(0xa0), 184, 0x224));
    }

    private static StudioClip[] DecodeApexClips(ModelInput model, StudioBone[] bones)
    {
        int count = model.I32(0xc0);
        if (count < 0)
            throw new FormatException("Invalid Apex local sequence count.");
        if (count == 0)
            return [];
        int table = model.I32(0xc4);
        model.Check(table, count * ApexSeqSize);
        var clips = new List<StudioClip>();
        int posesBudget = MaxPoseSamples;
        var transitions = ReadTransitionTable(model, 54);
        for (int i = 0; i < count; i++)
        {
            StudioClip? clip = DecodeApexSequence(model, table + i * ApexSeqSize, bones, ref posesBudget,
                transitions: transitions);
            if (clip is not null)
                clips.Add(clip);
        }
        // A layer names its sequence by asset hash. One of this model's own is written by name, which any target
        // and any new model path can resolve; a sequence of another file keeps its hash.
        string modelPath = model.CString(model.I32(12));
        var own = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < count; i++)
        {
            int row = table + i * ApexSeqSize;
            own[$"0x{ApexMaterialGuid(AnimationSequenceRoute(modelPath, i)):X16}"] =
                model.CString(checked(row + model.I32(row + 4)));
        }
        return clips.Select(clip => clip.Layers is not { Length: > 0 } ? clip : clip with
        {
            Layers = clip.Layers.Select(layer => own.TryGetValue(layer.Sequence, out string? name)
                ? layer with { Sequence = name } : layer).ToArray()
        }).ToArray();
    }

    private static StudioClip? DecodeApexSequence(ModelInput model, int seq, StudioBone[] bones,
        ref int posesBudget, ModelInput? poseParameterSource = null,
        StudioTransitions? transitions = null)
    {
        model.Check(seq, ApexSeqSize);
        string label = model.CString(checked(seq + model.I32(seq + 4)));
        int width = model.I32(seq + 0x44);
        int height = model.I32(seq + 0x48);
        if (width == 0 || height == 0)
            return null;
        int count = checked(width * height);
        if (width < 1 || height < 1)
            throw new FormatException($"Apex sequence {label} has an invalid blend grid.");
        int blend = checked(seq + model.I32(seq + 0x3c));
        model.Check(blend, count * 4);
        int flags = model.I32(seq + 0x0c);
        var variants = new StudioPose[count][][];
        var motions = new Vector4[]?[count];
        bool additive = false;
        var nativeAnimations = new List<NativeAnimationFeatures>();
        float fps = 0;
        for (int i = 0; i < count; i++)
        {
            int anim = checked(seq + model.I32(blend + i * 4));
            model.Check(anim, 52);
            int animFlags = model.I32(anim + 12);
            int ikRules = model.I32(anim + 0x24);
            int ikRuleOffset = model.I32(anim + 0x28);
            if (ikRules is < 0 or > 256)
                throw new FormatException($"Apex sequence {label} has an invalid animation IK rule count.");
            if (ikRules != 0 && ikRuleOffset != 0)
                model.Check(checked(anim + ikRuleOffset), ikRules * 136);
            int frames = model.I32(anim + 16);
            float rate = model.F32(anim + 8);
            if (frames == 0 && (animFlags & ApexAnimValid) == 0)
                return null;
            if (frames < 1 || !float.IsFinite(rate) || rate <= 0)
                throw new FormatException("Invalid Apex animation frame count or rate.");
            if (count == 1 && frames == 1 && (animFlags & ApexAnimValid) == 0
                && ((flags & 0x80000) != 0 || label == "@ref")
                && model.I32(seq + 0x10) is 0 or -1 && model.I32(seq + 0x14) == 0
                && model.I32(seq + 0x18) == 0 && model.I32(seq + 0xbc) == 0)
            {
                int activityName = model.I32(seq + 8);
                if (activityName == 0 || model.CString(checked(seq + activityName)).Length == 0)
                    return null;
            }
            if ((animFlags & 0x200000) != 0)
                throw new FormatException($"Apex sequence {label} uses datapoint animation.");

            bool variantAdditive = (animFlags & ApexAdditiveFlag) != 0
                || ((animFlags & AnimAllZerosFlag) != 0 && (flags & ApexAdditiveFlag) != 0);
            Vector4[]? variantMotion = (animFlags & ApexFrameMovementFlag) == 0 ? null
                : ReadApexFrameMovement(model, checked(anim + model.I32(anim + 0x1c)), frames);
            if (i == 0)
            {
                additive = variantAdditive;
                fps = rate;
            }
            else if (variantAdditive != additive)
                throw new FormatException($"{label} blends an animation with a pose, which is not supported.");
            else if (rate != fps)
                Note($"$sequence {label} blends animations of different rates. It plays at {fps} fps.");
            motions[i] = variantMotion;
            int poseCount = checked(frames * bones.Length);
            if (poseCount > posesBudget)
                throw new FormatException("Apex model exceeds the animation pose limit.");
            posesBudget -= poseCount;
            StudioPose[] bind = variantAdditive
                ? Enumerable.Repeat(new StudioPose(Vector3.Zero, Quaternion.Identity), bones.Length).ToArray()
                : bones.Select(bone => bone.Bind).ToArray();
            var samples = new StudioPose[frames][];
            for (int frame = 0; frame < frames; frame++)
                samples[frame] = (StudioPose[])bind.Clone();
            if ((animFlags & ApexAnimValid) != 0)
                DecodeApexAnimation(model, anim, bind, samples);
            variants[i] = samples;
            nativeAnimations.Add(ReadNativeAnimation(model, anim, frames, bones.Length));
        }

        int length = variants.Max(frames => frames.Length);
        if (variants.Any(frames => frames.Length != length))
        {
            Note($"$sequence {label} blends animations of different lengths. All get {length} frames.");
            variants = variants.Select(frames => ResampleFrames(frames, length)).ToArray();
        }
        // An animation that stays in place takes part in a moving blend with no movement.
        Vector4[][]? moving = motions.All(one => one is null) ? null
            : motions.Select(one => one is null ? new Vector4[length] : ResampleMotion(one, length)).ToArray();
        StudioBlend? grid = count == 1 ? null : new StudioBlend(width, height, variants[1..],
            ReadApexBlendAxis(model, poseParameterSource ?? model, seq, 0, width),
            ReadApexBlendAxis(model, poseParameterSource ?? model, seq, 1, height), moving?[1..]);
        int chainCount = (poseParameterSource ?? model).I32(0x124);
        if (chainCount is < 0 or > 256)
            throw new FormatException("Invalid Apex IK chain count.");
        var locks = ReadIkLocks(model, 54, seq, chainCount);

        var (activity, modifiers, events) = ReadSequenceLabels(model, 54, seq);
        float[]? weights = ReadApexSequenceWeights(model, seq, bones.Length, label);
        ModelInput parameterSource = poseParameterSource ?? model;
        return new StudioClip(label, fps, (flags & 1) != 0, variants[0],
            additive || (flags & ApexAdditiveFlag) != 0, grid,
            (flags & ApexPostFlag) != 0, moving?[0], locks, ReadSequenceTransition(model, seq, transitions),
            Activity: activity, Modifiers: modifiers, Events: events, BoneWeights: weights,
            FadeIn: model.F32(seq + 0x68), FadeOut: model.F32(seq + 0x6c),
            Layers: ReadAnimationLayers(model, 54, seq, parameterSource),
            Native: ReadNativeSequence(model, seq, parameterSource, nativeAnimations.ToArray(), bones.Length));
    }

    private static float[]? ReadApexSequenceWeights(ModelInput model, int seq, int boneCount, string label)
    {
        int fixups = model.I32(seq + 0xcc);
        if (fixups is < 0 or > 65536)
            throw new FormatException("Invalid Apex weight fixup count.");
        if (fixups != 0)
        {
            int relativeFixups = model.I32(seq + 0xc8);
            if (relativeFixups == 0)
                throw new FormatException("Missing Apex weight fixup table.");
            model.Check(checked(seq + relativeFixups), fixups * 24);

        }

        int offset = model.I32(seq + 0x9c);
        if (offset == 0)
            return null;
        int table = checked(seq + offset);
        model.Check(table, 4 * boneCount);
        var weights = new float[boneCount];
        bool hasNonUnitWeight = false;
        for (int i = 0; i < weights.Length; i++)
        {
            float value = model.F32(table + i * 4);
            if (!float.IsFinite(value))
                throw new FormatException("Invalid Apex sequence bone weight.");
            weights[i] = value;
            hasNonUnitWeight |= value != 1f;
        }
        return hasNonUnitWeight ? weights : null;
    }

    private static StudioBlendAxis? ReadApexBlendAxis(ModelInput seqFile, ModelInput model, int seq, int axis,
        int width)
    {
        if (width == 1)
            return null;
        int index = seqFile.I32(seq + 0x4c + 4 * axis);
        int count = model.I32(0x134);
        if (count is < 0 or > 256 || (uint)index >= (uint)count)
            throw new FormatException("Apex blend references an invalid pose parameter.");
        int table = model.I32(0x138);
        model.Check(table, count * 20);
        int parameter = table + 20 * index;
        string name = model.CString(checked(parameter + model.I32(parameter)));
        float start = seqFile.F32(seq + 0x54 + axis * 4);
        float end = seqFile.F32(seq + 0x5c + axis * 4);
        if (!float.IsFinite(start) || !float.IsFinite(end))
            throw new FormatException("Invalid Apex blend range.");
        float[]? keys = null;
        int relative = seqFile.I32(seq + 0xa0);
        if (relative != 0)
        {
            int keyTable = checked(seq + relative + (axis == 0 ? 0 : seqFile.I32(seq + 0x44) * 4));
            seqFile.Check(keyTable, width * 4);
            keys = new float[width];
            for (int i = 0; i < width; i++)
            {
                keys[i] = seqFile.F32(keyTable + 4 * i);
                if (!float.IsFinite(keys[i]))
                    throw new FormatException("Invalid Apex pose key sample.");
            }
        }
        float loop = model.F32(parameter + 16);
        if (!float.IsFinite(loop) || loop < 0)
            throw new FormatException("Invalid Apex pose parameter wrap range.");
        return new StudioBlendAxis(name, start, end, keys, loop);
    }

    private static void DecodeApexAnimation(ModelInput model, int anim, StudioPose[] bind, StudioPose[][] frames)
    {
        int sectionFrames = model.I32(anim + 0x30);
        if (sectionFrames < 0)
            throw new FormatException("Invalid Apex animation section length.");
        if (sectionFrames == 0)
        {
            DecodeApexRle(model, checked(anim + model.I32(anim + 0x20)), bind, frames, 0, frames.Length);
            return;
        }
        int ordinarySections = (frames.Length - 1) / sectionFrames + 1;
        int table = checked(anim + model.I32(anim + 0x2c));
        model.Check(table, (ordinarySections + 1) * 4);
        bool separateLast = frames.Length > sectionFrames;
        int ordinaryFrames = frames.Length - (separateLast ? 1 : 0);
        for (int frame = 0; frame < ordinaryFrames;)
        {
            int count = Math.Min(sectionFrames, ordinaryFrames - frame);
            int section = frame / sectionFrames;
            DecodeApexRle(model, checked(anim + model.I32(table + 4 * section)), bind, frames, frame, count);
            frame += count;
        }
        if (separateLast)
            DecodeApexRle(model, checked(anim + model.I32(table + 4 * ordinarySections)), bind, frames,
                frames.Length - 1, 1);
    }

    private static void DecodeApexRle(ModelInput model, int start, StudioPose[] bind, StudioPose[][] frames,
        int first, int count)
    {
        int flagBytes = ((bind.Length + 3) / 4) * 2;
        model.Check(start, flagBytes);
        int cursor = start + flagBytes;
        for (int bone = 0; bone < bind.Length; bone++)
        {
            int flags = (model.U8(start + bone / 2) >> ((bone & 1) * 4)) & 15;
            if ((flags & 7) == 0)
                continue;
            if ((flags & 8) != 0)
                throw new FormatException("Unsupported Apex virtual animation flags.");
            int header = model.U16(cursor);
            int size = header & 0x1fff;
            if (size < 2)
                throw new FormatException("Invalid Apex RLE bone record.");
            ModelInput record = model.Slice(cursor, size);
            cursor = checked(cursor + size);
            int at = 2;
            Vector3[]? positions = null;
            Quaternion[]? rotations = null;
            if ((flags & 1) != 0)
            {
                if ((header & 0x8000) != 0)
                {
                    float scale = record.F32(at);
                    if (!float.IsFinite(scale))
                        throw new FormatException("Invalid Apex position scale.");
                    positions = ReadApexAxisTracks(record, at + 4, count, scale, bind[bone].Position, additive: true);
                    at += 8;
                }
                else
                {
                    positions = Enumerable.Repeat(ReadApexHalfVector(record, at), count).ToArray();
                    at += 6;
                }
            }
            if ((flags & 2) != 0)
            {
                if ((header & 0x4000) != 0)
                {
                    rotations = ReadApexAxisTracks(record, at, count, ApexRotationStep,
                        ApexClipEuler(bind[bone].Rotation), additive: false).Select(ApexClipQuaternion).ToArray();
                    at += 4;
                }
                else
                {
                    rotations = Enumerable.Repeat(ReadApexQuat64(record, at), count).ToArray();
                    at += 8;
                }
            }
            Vector3[]? scales = null;
            if ((flags & 4) != 0)
            {
                scales = (header & 0x2000) != 0
                    ? ReadApexAxisTracks(record, at, count, ApexScaleStep, bind[bone].Scale ?? Vector3.One,
                        additive: true)
                    : Enumerable.Repeat(ReadApexHalfVector(record, at), count).ToArray();
            }
            for (int frame = 0; frame < count; frame++)
            {
                Vector3 pos = positions is null ? bind[bone].Position : positions[frame];
                Quaternion rot = rotations is null ? bind[bone].Rotation : rotations[frame];
                Vector3? scale = scales is null ? bind[bone].Scale : scales[frame];
                if (!float.IsFinite(pos.LengthSquared()) || !float.IsFinite(rot.LengthSquared())
                    || (scale is { } value && !float.IsFinite(value.LengthSquared())))
                    throw new FormatException("Invalid Apex animation pose.");
                frames[first + frame][bone] = new StudioPose(pos, rot, scale);
            }
        }
    }

    private static Vector3[] ReadApexAxisTracks(ModelInput record, int pointer, int count,
        float scale, Vector3 basis, bool additive)
    {
        var values = new Vector3[count];
        Array.Fill(values, basis);
        int tag = record.U16(pointer);
        int flags = tag >> 13;
        int stream = pointer + (tag & 0x1fff);
        for (int axis = 0; axis < 3; axis++)
        {
            if ((flags & (4 >> axis)) == 0)
                continue;
            int offset = axis == 0 ? 0 : 2 * record.U8(pointer + 1 + axis);
            ReadApexTrack(record, stream + offset, values, axis, scale, additive ? basis[axis] : 0);
        }
        return values;
    }

    private static void ReadApexTrack(ModelInput record, int start, Vector3[] values,
        int axis, float scale, float bias)
    {
        for (int output = 0; output < values.Length;)
        {
            int type = record.U8(start);
            int total = record.U8(start + 1);
            if (total == 0 || type > 19)
                throw new FormatException("Invalid Apex animation value block.");
            int extras = type < 2 ? 0 : (type - 2) % 6;
            int bits = type < 8 ? 0 : type < 14 ? 2 : 4;
            int bytes = type switch
            {
                0 => 2 + 2 * total,
                1 => 2 * (2 + total / 2),
                _ => 4 + (2 * extras) + 2 * ((bits * total + 15) / 16)
            };
            record.Check(start, bytes);
            int take = Math.Min(total, values.Length - output);
            for (int sample = 0; sample < take; sample++)
            {
                float value;
                if (type == 0)
                    value = unchecked((short)record.U16(start + 2 * (sample + 1)));
                else if (type == 1)
                    value = unchecked((short)(record.U16(start + 2)
                        + (sample == 0 ? 0 : unchecked((sbyte)record.U8(start + 3 + sample)))));
                else
                {
                    value = unchecked((short)record.U16(start + 2));
                    float cycle = total == 1 ? 0 : (float)sample / (total - 1);
                    float power = cycle;
                    for (int i = 0; i < extras; i++, power *= cycle)
                        value += unchecked((short)record.U16(start + 4 + 2 * i)) * power;
                    if (bits != 0)
                    {
                        int bit = sample * bits;
                        int mask = (1 << bits) - 1;
                        int packed = (record.U16(start + 4 + 2 * extras + 2 * (bit / 16)) >> (bit % 16)) & mask;
                        value += 2 * packed - mask;
                    }
                }
                values[output + sample][axis] = bias + value * scale;
            }
            output += take;
            start += bytes;
        }
    }

    private static Vector3 ReadApexHalfVector(ModelInput record, int at) =>
        new((float)BitConverter.UInt16BitsToHalf(record.U16(at)),
            (float)BitConverter.UInt16BitsToHalf(record.U16(at + 2)),
            (float)BitConverter.UInt16BitsToHalf(record.U16(at + 4)));

    private static Quaternion ReadApexQuat64(ModelInput record, int at)
    {
        ulong bits = record.U64(at);
        float x = ApexQuatComponent(bits);
        float y = ApexQuatComponent(bits >> 21);
        float z = ApexQuatComponent(bits >> 42);
        float w = MathF.Sqrt(MathF.Max(0, 1 - x * x - y * y - z * z));
        return Quaternion.Normalize(new Quaternion(x, y, z, (bits >> 63) == 0 ? w : -w));
    }

    private static float ApexQuatComponent(ulong bits) => ((int)(bits & 0x1fffff) - 1048576) / 1048576.5f;

    private static Quaternion ApexClipQuaternion(Vector3 euler) =>
        Quaternion.CreateFromAxisAngle(Vector3.UnitZ, euler.Z)
        * Quaternion.CreateFromAxisAngle(Vector3.UnitY, euler.Y)
        * Quaternion.CreateFromAxisAngle(Vector3.UnitX, euler.X);

    private static Vector3 ApexClipEuler(Quaternion q)
    {
        float sinY = 2 * (q.W * q.Y - q.Z * q.X);
        if (MathF.Abs(sinY) >= 0.999999f)
            return new Vector3(0, MathF.CopySign(MathF.PI / 2, sinY),
                MathF.IEEERemainder(2 * MathF.Atan2(q.Z, q.W), MathF.Tau));
        return new Vector3(
            MathF.Atan2(2 * (q.W * q.X + q.Y * q.Z), 1 - 2 * (q.X * q.X + q.Y * q.Y)),
            MathF.Asin(sinY),
            MathF.Atan2(2 * (q.W * q.Z + q.X * q.Y), 1 - 2 * (q.Y * q.Y + q.Z * q.Z)));
    }
}



