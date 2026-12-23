// Native layouts retained from the r-ex/RSX studio v8 declarations and the
// shared resource_model animation codec. No process addresses are serialized.
using System.Text;

sealed record NativeWeightFixup(float Weight, int Bone, float Start, float Peak, float Tail, float End);
sealed record NativeMovement(int EndFrame, int Flags, float V0, float V1, float Angle, float[] Vector,
    float[] Position);
sealed record NativeCompressedIk(float[] Scales, int Interval, byte[][] Sections, int FirstSection = 0);
sealed record NativeIkRule(int Index, int Type, int Chain, int Bone, int Slot,
    float Height, float Radius, float Floor, float[] Position, float[] Rotation,
    int FirstFrame, float Start, float Peak, float Tail, float End, float Contact, float Drop, float Top,
    string Attachment = "", float EndHeight = 0, float[][]? RawErrors = null, NativeCompressedIk? Compressed = null,
    byte[]? SourceCompressed = null);
sealed record NativeAnimationFeatures(NativeIkRule[]? IkRules = null, NativeMovement[]? Movements = null);
sealed record NativeSequenceFeatures(int Flags = 0, string? CyclePose = null, int NextSequence = 0,
    int Pose = 0, int ParameterParent = 0, int IkResetMask = 0, int UnknownC4 = 0,
    string? KeyValues = null, NativeWeightFixup[]? WeightFixups = null, NativeAnimationFeatures[]? Animations = null);

static partial class StudioCompiler
{
    private static NativeSequenceFeatures? MergeNativeOptions(NativeSequenceFeatures? inline, string? file)
    {
        var native = file is null ? null : ReadAnimationOptions<NativeSequenceFeatures>(file);
        if (inline is null) return native;
        if (native is null) return inline;
        if (inline.CyclePose is not null && native.CyclePose is not null && inline.CyclePose != native.CyclePose
            || inline.KeyValues is not null && native.KeyValues is not null)
            throw new FormatException("Conflicting QC and sidecar native sequence options.");
        return native with { Flags = native.Flags | inline.Flags, CyclePose = inline.CyclePose ?? native.CyclePose,
            KeyValues = inline.KeyValues ?? native.KeyValues };
    }
    private static void NativeFinite(IEnumerable<float> values)
    {
        if (values.Any(value => !float.IsFinite(value))) throw new FormatException("Nonfinite native animation value.");
    }
    private static void NativeArray(float[] values, int count)
    {
        if (values is null || values.Length != count)
            throw new FormatException("Native animation vector has the wrong length.");
        NativeFinite(values);
    }
    private static int NativeBytes(ApexBuffer buffer, byte[] bytes)
    {
        buffer.Align(4);
        int offset = buffer.Reserve(bytes.Length);
        for (int i = 0; i < bytes.Length; i++) buffer.Byte(offset + i, bytes[i]);
        return offset;
    }
    private static void WriteNativeSequence(ApexBuffer buffer, int sequence, StudioClip clip, int bones,
        IReadOnlyDictionary<string, int>? parameters)
    {
        if (clip.Native is not { } native) return;
        int cells = (clip.Blend?.Width ?? 1) * (clip.Blend?.Height ?? 1);
        if (native.Animations is { } animations && animations.Length != cells)
            throw new FormatException("Native animation metadata must have one entry per blend cell.");
        if ((native.Flags & (1 | 4 | 16 | 0x20000 | 0x80000)) != 0)
            throw new FormatException("Use normal QC options for loop, delta, post and encoding flags.");
        buffer.Int(sequence + 0x64, native.ParameterParent);
        buffer.Int(sequence + 0x88, native.NextSequence);
        buffer.Int(sequence + 0x8c, native.Pose);
        buffer.Int(sequence + 0xc0, native.IkResetMask);
        buffer.Int(sequence + 0xc4, native.UnknownC4);
        if (native.CyclePose is { } name)
        {
            if (parameters is null || !parameters.TryGetValue(name, out int index))
                throw new FormatException("Cycle pose must name a declared pose parameter.");
            buffer.Int(sequence + 0xb4, index);
        }
        else if ((native.Flags & 0x80) != 0)
            throw new FormatException("CYCLEPOSE requires a named cycle pose parameter.");
        if (native.KeyValues is { } text)
        {
            byte[] data = Encoding.UTF8.GetBytes(text + '\0');
            if (text.Contains('\0') || data.Length > 1024 * 1024)
                throw new FormatException("Invalid native sequence keyvalues.");
            buffer.Int(sequence + 0xac, NativeBytes(buffer, data) - sequence);
            buffer.Int(sequence + 0xb0, data.Length);
        }
        if (native.WeightFixups is { Length: > 0 } fixups)
        {
            if (fixups.Length > 65536) throw new FormatException("Too many sequence weight fixups.");
            buffer.Align(4);
            int table = buffer.Reserve(fixups.Length * 24);
            buffer.Int(sequence + 0xc8, table - sequence); buffer.Int(sequence + 0xcc, fixups.Length);
            for (int i = 0; i < fixups.Length; i++)
            {
                var fixup = fixups[i];
                NativeFinite([fixup.Weight, fixup.Start, fixup.Peak, fixup.Tail, fixup.End]);
                if (fixup.Bone >= bones) throw new FormatException("Sequence weight fixup references an absent bone.");
                int row = table + 24 * i;
                buffer.Float(row, fixup.Weight); buffer.Int(row + 4, fixup.Bone);
                buffer.Float(row + 8, fixup.Start); buffer.Float(row + 12, fixup.Peak);
                buffer.Float(row + 16, fixup.Tail); buffer.Float(row + 20, fixup.End);
            }
        }
        buffer.Int(sequence + 0x90,
            native.Animations?.Select(value => value.IkRules?.Length ?? 0).DefaultIfEmpty().Max() ?? 0);
    }

    private static void WriteNativeAnimation(ApexBuffer buffer, int animation, NativeAnimationFeatures? native,
        int frames, int bones)
    {
        if (native is null) return;
        if (native.Movements is { Length: > 0 } movements)
        {
            if (movements.Length > frames) throw new FormatException("Too many piecewise movement records.");
            int table = buffer.Reserve(movements.Length * 44), previous = -1;
            buffer.Int(animation + 20, movements.Length); buffer.Int(animation + 24, table - animation);
            for (int i = 0; i < movements.Length; i++)
            {
                var move = movements[i]; NativeArray(move.Vector, 3); NativeArray(move.Position, 3);
                NativeFinite([move.V0, move.V1, move.Angle]);
                if (move.EndFrame < previous || move.EndFrame < 0 || move.EndFrame >= frames)
                    throw new FormatException("Piecewise movement frames are outside their clip or out of order.");
                previous = move.EndFrame; int row = table + 44 * i;
                buffer.Int(row, move.EndFrame); buffer.Int(row + 4, move.Flags);
                float[] values = [move.V0, move.V1, move.Angle, .. move.Vector, .. move.Position];
                for (int j = 0; j < values.Length; j++) buffer.Float(row + 8 + 4 * j, values[j]);
            }
        }
        if (native.IkRules is not { Length: > 0 } rules) return;
        if ((long)frames * rules.Length > MaxPoseSamples)
            throw new FormatException("Sampled IK exceeds the animation resource budget.");
        int ruleTable = buffer.Reserve(136 * rules.Length);
        buffer.Int(animation + 36, rules.Length); buffer.Int(animation + 40, ruleTable - animation);
        for (int i = 0; i < rules.Length; i++)
        {
            var rule = rules[i]; int row = ruleTable + 136 * i;
            NativeArray(rule.Position, 3); NativeArray(rule.Rotation, 4);
            if (rule.Bone < -1 || rule.Bone >= bones || rule.Chain < 0 || rule.Chain >= 256
                || rule.FirstFrame < 0 || rule.FirstFrame >= frames)
                throw new FormatException("Sampled IK refers to an invalid bone, chain or frame.");
            int[] integers = [rule.Index, rule.Type, rule.Chain, rule.Bone, rule.Slot];
            float[] values = [rule.Height, rule.Radius, rule.Floor, .. rule.Position, .. rule.Rotation];
            NativeFinite(values);
            for (int j = 0; j < 5; j++) buffer.Int(row + 4 * j, integers[j]);
            for (int j = 0; j < 10; j++) buffer.Float(row + 20 + 4 * j, values[j]);
            buffer.Int(row + 92, rule.FirstFrame);
            float[] timing = [rule.Start, rule.Peak, rule.Tail, rule.End, rule.Contact, rule.Drop, rule.Top];
            NativeFinite(timing); NativeFinite([rule.EndHeight]);
            for (int j = 0; j < 7; j++) buffer.Float(row + 100 + 4 * j, timing[j]);
            if (rule.Attachment.Length != 0)
            {
                ValidateBoneName(rule.Attachment);
                buffer.Int(row + 128, buffer.String(rule.Attachment) - row);
            }
            buffer.Float(row + 132, rule.EndHeight);
            if (rule.RawErrors is { } errors)
            {
                int count = RawIkCount(frames, rule.FirstFrame, rule.Start, rule.End);
                if (errors.Length != count)
                    throw new FormatException("Raw IK sample count differs from its influence window.");
                buffer.Align(4);
                int samples = buffer.Reserve(count * 28); buffer.Int(row + 96, samples - row);
                for (int sample = 0; sample < count; sample++)
                {
                    ValidateIkSample(errors[sample]);
                    for (int j = 0; j < 7; j++) buffer.Float(samples + sample * 28 + j * 4, errors[sample][j]);
                }
            }
            var compressed = rule.Compressed
                ?? (rule.SourceCompressed is null ? null : ConvertSourceIk(rule, frames));
            if (compressed is not null)
            {
                NativeArray(compressed.Scales, 6);
                var (count, first) =
                    CompressedIkShape(frames, rule.FirstFrame, rule.Start, rule.Peak, rule.Tail, rule.End);
                int expected = (count - 1) / Math.Max(1, compressed.Interval) + 1 - first;
                if (compressed.Interval <= 0 || compressed.Interval > 65536 || compressed.FirstSection != first
                    || compressed.Sections.Length != expected)
                    throw new FormatException("Compressed IK sections do not match their influence window.");
                buffer.Align(4);
                int table = buffer.Reserve(expected * 4);
                buffer.Int(row + 84, compressed.Interval); buffer.Int(row + 88, table - first * 4 - row);
                for (int j = 0; j < 6; j++) buffer.Float(row + 60 + j * 4, compressed.Scales[j]);
                for (int section = first; section <= (count - 1) / compressed.Interval; section++)
                {
                    byte[] data = compressed.Sections[section - first];
                    int wanted = Math.Min(count - section * compressed.Interval, compressed.Interval + 1);
                    ValidateAuxSection(data, wanted);
                    buffer.Int(table + (section - first) * 4, NativeBytes(buffer, data) - row);
                }
            }
        }
    }

    private static int RawIkCount(int frames, int first, float start, float end)
    {
        float span = (frames - 1) * (end - start);
        if (first < 0 || first >= frames || !float.IsFinite(span) || start < 0 || start > 1 || end < start
            || end > start + 1 || span != MathF.Truncate(span))
            throw new FormatException("Raw IK needs an exact-grid influence window of at most one cycle.");
        return checked((int)span + 1);
    }
    private static (int Count, int First) CompressedIkShape(int frames, int first, float start, float peak,
        float tail, float end)
    {
        NativeFinite([start, peak, tail, end]);
        if (first < 0 || first >= frames || start < 0 || start > 1 || end < 0 || end > 2)
            throw new FormatException("Invalid compressed IK influence window.");
        if (end >= start) return (checked((int)MathF.Ceiling((frames - 1) * (end - start)) + 1), 0);
        int index = (int)((end - start) * (frames - 1) + first) - first;
        if (peak > start || tail > start || end > 1 || peak < 0 || tail < 0 || index < -65536 || index >= 0)
            throw new FormatException("Invalid backwards compressed IK window.");
        return (1, index);
    }
    private static void ValidateIkSample(float[] sample)
    {
        NativeArray(sample, 7);
        if (MathF.Abs(sample.Skip(3).Sum(value => value * value) - 1) > .001f)
            throw new FormatException("IK error sample quaternion must be normalized.");
    }
    private static int AuxSectionEnd(ModelInput input, int section, int wanted)
    {
        input.Check(section, 12); int end = section + 12;
        for (int channel = 0; channel < 6; channel++)
        {
            int offset = (short)input.U16(section + 2 * channel);
            if (offset == 0) continue;
            if (offset < 12) throw new FormatException("IK auxiliary channel overlaps its offset table.");
            int cursor = checked(section + offset), samples = 0;
            while (samples < wanted)
            {
                int type = input.U8(cursor), count = input.U8(cursor + 1);
                if (type > 19 || count == 0) throw new FormatException("Invalid compressed IK value block.");
                int degree = type < 2 ? 0 : (type - 2) % 6;
                int bits = type < 8 ? 0 : type < 14 ? 2 : 4;
                int bytes = type == 0 ? 2 + count * 2 : type == 1 ? 2 * (2 + count / 2)
                    : 4 + 2 * degree + 2 * ((bits * count + 15) / 16);
                input.Check(cursor, bytes); cursor += bytes; samples += count;
            }
            end = Math.Max(end, cursor);
        }
        return end;
    }
    private static void ValidateAuxSection(byte[] data, int wanted)
    {
        if (data.Length > 1024 * 1024 || AuxSectionEnd(ModelInput.FromBytes(data), 0, wanted) != data.Length)
            throw new FormatException("IK auxiliary section has unowned or invalid bytes.");
    }

    private static NativeAnimationFeatures ReadNativeAnimation(ModelInput input, int animation, int frames, int bones)
    {
        int movements = input.I32(animation + 20), rules = input.I32(animation + 36);
        if (movements < 0 || movements > frames || rules < 0 || (long)rules * 136 > input.Length || (long)frames * rules > MaxPoseSamples)
            throw new FormatException("Invalid native animation metadata count.");
        var movement = new NativeMovement[movements];
        int table = movements == 0 ? 0 : checked(animation + input.I32(animation + 24));
        input.Check(table, movements * 44);
        float[] Floats(int at, int count) => Enumerable.Range(0, count).Select(i => input.F32(at + 4 * i)).ToArray();
        for (int i = 0; i < movements; i++)
        {
            int row = table + 44 * i;
            movement[i] = new NativeMovement(input.I32(row), input.I32(row + 4), input.F32(row + 8),
                input.F32(row + 12), input.F32(row + 16), Floats(row + 20, 3), Floats(row + 32, 3));
        }
        var result = new NativeIkRule[rules];
        table = rules == 0 ? 0 : checked(animation + input.I32(animation + 40)); input.Check(table, rules * 136);
        for (int i = 0; i < rules; i++)
        {
            int row = table + 136 * i, first = input.I32(row + 92);
            float start = input.F32(row + 100), peak = input.F32(row + 104);
            float tail = input.F32(row + 108), end = input.F32(row + 112);
            float[][]? raw = null; NativeCompressedIk? compressed = null;
            if (input.I32(row + 96) != 0)
            {
                int count = RawIkCount(frames, first, start, end), samples = checked(row + input.I32(row + 96));
                input.Check(samples, count * 28);
                raw = Enumerable.Range(0, count).Select(sample => Floats(samples + sample * 28, 7)).ToArray();
                foreach (var sample in raw) ValidateIkSample(sample);
            }
            int interval = input.I32(row + 84);
            if (interval != 0)
            {
                var shape = CompressedIkShape(frames, first, start, peak, tail, end);
                if (interval < 0 || interval > 65536) throw new FormatException("Invalid compressed IK interval.");
                int pointer = checked(row + input.I32(row + 88));
                var sections = new List<byte[]>();
                for (int section = shape.First; section <= (shape.Count - 1) / interval; section++)
                {
                    int block = checked(row + input.I32(checked(pointer + section * 4)));
                    int wanted = Math.Min(shape.Count - section * interval, interval + 1);
                    int extent = AuxSectionEnd(input, block, wanted) - block;
                    sections.Add(input.CopyBytes(block, extent));
                }
                compressed = new NativeCompressedIk(Floats(row + 60, 6), interval, sections.ToArray(), shape.First);
            }
            string attachment = input.I32(row + 128) == 0 ? "" : input.CString(checked(row + input.I32(row + 128)));
            result[i] = new NativeIkRule(input.I32(row), input.I32(row + 4), input.I32(row + 8), input.I32(row + 12),
                input.I32(row + 16), input.F32(row + 20), input.F32(row + 24), input.F32(row + 28),
                Floats(row + 32, 3), Floats(row + 44, 4), first,
                start, peak, tail, end, input.F32(row + 116), input.F32(row + 120), input.F32(row + 124),
                attachment, input.F32(row + 132), raw, compressed);
        }
        return new NativeAnimationFeatures(result, movement);
    }

    private static NativeSequenceFeatures ReadNativeSequence(ModelInput input, int sequence, ModelInput rig,
        NativeAnimationFeatures[] animations, int bones, int version = 54)
    {
        int count = version == 54 ? input.I32(sequence + 0xcc) : 0;
        if (count is < 0 or > 65536) throw new FormatException("Invalid sequence weight fixup count.");
        int table = count == 0 ? 0 : checked(sequence + input.I32(sequence + 0xc8));
        input.Check(table, count * 24); var fixups = new NativeWeightFixup[count];
        for (int i = 0; i < count; i++)
        {
            int row = table + 24 * i;
            fixups[i] = new NativeWeightFixup(input.F32(row), input.I32(row + 4), input.F32(row + 8),
                input.F32(row + 12), input.F32(row + 16), input.F32(row + 20));
        }
        int flags = input.I32(sequence + 12); string? cyclePose = null;
        if ((flags & 0x80) != 0)
        {
            var parameters = ReadPoseParameters(rig, version); int index = input.I32(sequence + 0xb4);
            cyclePose = (uint)index < parameters.Length
                ? parameters[index].Name
                : throw new FormatException("Invalid cycle pose index.");
        }
        int size = input.I32(sequence + 0xb0); string? keyvalues = null;
        if (size < 0 || size > 1024 * 1024) throw new FormatException("Invalid native keyvalue size.");
        if (size != 0)
        {
            var bytes = input.CopyBytes(checked(sequence + input.I32(sequence + 0xac)), size);
            if (bytes[^1] != 0) throw new FormatException("Unterminated native keyvalues.");
            keyvalues = Encoding.UTF8.GetString(bytes.AsSpan(0, bytes.Length - 1));
        }
        return new NativeSequenceFeatures(flags & ~(1 | 4 | 16 | 0x20000 | 0x80000), cyclePose,
            input.I32(sequence + 0x88), input.I32(sequence + 0x8c), input.I32(sequence + 0x64),
            input.I32(sequence + 0xc0), input.I32(sequence + 0xc4), keyvalues, fixups, animations);
    }
}
