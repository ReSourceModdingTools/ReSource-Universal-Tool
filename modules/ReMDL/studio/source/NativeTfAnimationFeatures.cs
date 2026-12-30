using System.Buffers.Binary;
using System.Text;

static partial class StudioCompiler
{
    private static void WriteTfNativeSequence(TfBuffer output, int sequence, StudioClip clip,
        StudioAsset asset)
    {
        if (clip.Native is not { } native) return;
        if (native.WeightFixups is { Length: > 0 })
            throw new FormatException("Sequence weight fixups have no TF|2 native representation; "
                + "target Apex Season 3 to preserve them.");
        var parameters = ResolvePoseParameters(asset).Select((value, index) => (value.Name, index))
            .ToDictionary(item => item.Name, item => item.index, StringComparer.OrdinalIgnoreCase);
        using var buffer = new ApexBuffer(); buffer.Reserve(208);
        WriteNativeSequence(buffer, 0, clip, asset.Bones.Length, parameters);
        var data = ModelInput.FromBytes(buffer.ToArray());
        foreach (int field in new[] { 0x64, 0x88, 0x8c, 0x90, 0xb4, 0xc0, 0xc4 })
            output.Int(sequence + field, data.I32(field));
        if (native.KeyValues is { } text)
        {
            // Both native versions use a sequence-relative NUL-terminated block.
            var bytes = Encoding.UTF8.GetBytes(text + '\0'); int block = output.Reserve(bytes.Length);
            for (int i = 0; i < bytes.Length; i++) output.Byte(block + i, bytes[i]);
            output.Int(sequence + 0xac, block - sequence); output.Int(sequence + 0xb0, bytes.Length);
        }
    }
    private static void WriteTfNativeAnimation(TfBuffer output, int animation, NativeAnimationFeatures? native,
        int frames, int bones)
    {
        if (native is null) return;
        using var buffer = new ApexBuffer(); buffer.Reserve(52);
        WriteNativeAnimation(buffer, 0, native, frames, bones); // shared ownership/range checks
        var data = ModelInput.FromBytes(buffer.ToArray());
        int movementCount = data.I32(20);
        if (movementCount != 0)
        {
            byte[] payload = data.CopyBytes(data.I32(24), movementCount * 44);
            int table = output.Reserve(payload.Length);
            for (int i = 0; i < payload.Length; i++) output.Byte(table + i, payload[i]);
            output.Int(animation + 20, movementCount); output.Int(animation + 24, table - animation);
        }
        var rules = native.IkRules ?? []; if (rules.Length == 0) return;
        int ruleTable = output.Reserve(rules.Length * 140);
        output.Int(animation + 36, rules.Length); output.Int(animation + 40, ruleTable - animation);
        for (int i = 0; i < rules.Length; i++)
        {
            var rule = rules[i]; int row = ruleTable + i * 140;
            int[] integers = [rule.Index, rule.Type, rule.Chain, rule.Bone, rule.Slot];
            float[] values = [rule.Height, rule.Radius, rule.Floor, .. rule.Position, .. rule.Rotation];
            for (int j = 0; j < 5; j++) output.Int(row + 4 * j, integers[j]);
            for (int j = 0; j < 10; j++) output.Float(row + 20 + 4 * j, values[j]);
            output.Int(row + 64, rule.FirstFrame);
            float[] timing = [rule.Start, rule.Peak, rule.Tail, rule.End, rule.Contact, rule.Drop, rule.Top];
            for (int j = 0; j < 7; j++) output.Float(row + 72 + 4 * j, timing[j]);
            output.Float(row + 104, rule.EndHeight);
            if (rule.Attachment.Length != 0) output.Int(row + 100, output.String(rule.Attachment) - row);
            if (rule.RawErrors is { } raw)
            {
                int table = output.Reserve(raw.Length * 28); output.Int(row + 68, table - row);
                for (int sample = 0; sample < raw.Length; sample++)
                    for (int j = 0; j < 7; j++) output.Float(table + sample * 28 + j * 4, raw[sample][j]);
            }
            var compressed = rule.SourceCompressed
                ?? (rule.Compressed is null ? null : ConvertApexIkToSource(rule, frames));
            if (compressed is not null)
            {
                int table = output.Reserve(compressed.Length); output.Int(row + 60, table - row);
                for (int j = 0; j < compressed.Length; j++) output.Byte(table + j, compressed[j]);
            }
        }
    }
    private static int SourceIkCount(int frames, NativeIkRule rule)
    {
        int expected = CompressedIkShape(frames, rule.FirstFrame, rule.Start, rule.Peak, rule.Tail, rule.End).Count;
        if (frames <= 1) return expected;
        int first = (int)MathF.Round(rule.Start * (frames - 1)), last = (int)MathF.Round(rule.End * (frames - 1));
        if (first == rule.FirstFrame && first / (float)(frames - 1) == rule.Start
            && last / (float)(frames - 1) == rule.End)
        {
            int stored = last - first + 1;
            if (stored >= 1 && expected - stored is 0 or 1) return stored;
        }
        return expected;
    }
    private static NativeCompressedIk ConvertSourceIk(NativeIkRule rule, int frames)
    {
        var source = ModelInput.FromBytes(rule.SourceCompressed!); source.Check(0, 36);
        var shape = CompressedIkShape(frames, rule.FirstFrame, rule.Start, rule.Peak, rule.Tail, rule.End);
        // A window that ends before it starts never gives the rule any weight, so its errors are never read. Season 3
        // still finds the table through the window: every section it can name holds zeros.
        if (shape.First != 0)
            return new NativeCompressedIk(new float[6], ApexSectionFrames,
                Enumerable.Range(0, 1 - shape.First).Select(_ => new byte[12]).ToArray(), shape.First);
        int count = SourceIkCount(frames, rule);
        var scales = Enumerable.Range(0, 6).Select(i => source.F32(i * 4)).ToArray(); NativeFinite(scales);
        var axes = new float[6][];
        for (int axis = 0; axis < 6; axis++)
        {
            int offset = source.U16(24 + axis * 2);
            axes[axis] = offset == 0
                ? new float[count]
                : TfReadRuns(source, 0, offset, count, 1, source.Length, 36);
            if (count < shape.Count) axes[axis] = [.. axes[axis], axes[axis][^1]];
        }
        var sections = new List<byte[]>();
        for (int first = 0; first < shape.Count; first += ApexSectionFrames)
        {
            int samples = Math.Min(ApexSectionFrames + 1, shape.Count - first);
            using var section = new ApexBuffer(); section.Reserve(12);
            for (int axis = 0; axis < 6; axis++)
            {
                int channel = section.Reserve(2 + samples * 2);
                section.UShort(axis * 2, checked((ushort)channel)); section.Byte(channel + 1, (byte)samples);
                for (int i = 0; i < samples; i++)
                    section.UShort(channel + 2 + i * 2, unchecked((ushort)checked((short)axes[axis][first + i])));
            }
            sections.Add(section.ToArray());
        }
        return new NativeCompressedIk(scales, ApexSectionFrames, sections.ToArray());
    }
    private static byte[] ConvertApexIkToSource(NativeIkRule rule, int frames)
    {
        var compressed = rule.Compressed!;
        var shape = CompressedIkShape(frames, rule.FirstFrame, rule.Start, rule.Peak, rule.Tail, rule.End);
        if (shape.First != 0)
            throw new FormatException("Backwards S3 IK auxiliary tables cannot be represented losslessly in TF|2.");
        var axes = Enumerable.Range(0, 6).Select(_ => new float[shape.Count]).ToArray();
        for (int part = 0; part < compressed.Sections.Length; part++)
        {
            var data = ModelInput.FromBytes(compressed.Sections[part]); int first = part * compressed.Interval;
            int count = Math.Min(compressed.Interval, shape.Count - first);
            for (int axis = 0; axis < 6; axis++)
            {
                int offset = data.U16(axis * 2); if (offset == 0) continue;
                var samples = new Vector3[count]; ReadApexTrack(data, offset, samples, 0, 1, 0);
                for (int i = 0; i < count; i++) axes[axis][first + i] = samples[i].X;
            }
        }
        using var output = new ApexBuffer(); output.Reserve(36);
        for (int axis = 0; axis < 6; axis++)
        {
            output.Float(axis * 4, compressed.Scales[axis]);
            output.UShort(24 + axis * 2, checked((ushort)output.Length));
            for (int first = 0; first < shape.Count; first += 255)
            {
                int count = Math.Min(255, shape.Count - first), run = output.Reserve(2 + count * 2);
                output.Byte(run, (byte)count); output.Byte(run + 1, (byte)count);
                for (int i = 0; i < count; i++)
                {
                    float value = axes[axis][first + i];
                    if (value != MathF.Truncate(value) || value < short.MinValue || value > short.MaxValue)
                        throw new FormatException("S3 polynomial IK samples require a lossy bake to fit TF|2; "
                            + "automatic loss is disabled.");
                    output.UShort(run + 2 + i * 2, unchecked((ushort)(short)value));
                }
            }
        }
        return output.ToArray();
    }

    private static NativeAnimationFeatures ReadTfNativeAnimation(ModelInput model, int animation, int frames, int bones)
    {
        int count = model.I32(animation + 36), movements = model.I32(animation + 20);
        if (count < 0 || (long)count * 140 > model.Length || movements < 0 || movements > frames || (long)frames * count > MaxPoseSamples)
            throw new FormatException("Invalid TF|2 native animation counts.");
        float[] Floats(int at, int n) => Enumerable.Range(0, n).Select(i => model.F32(at + 4 * i)).ToArray();
        var movement = new NativeMovement[movements];
        int table = movements == 0 ? 0 : checked(animation + model.I32(animation + 24));
        model.Check(table, movements * 44);
        for (int i = 0; i < movements; i++)
        {
            int row = table + 44 * i;
            movement[i] = new NativeMovement(model.I32(row), model.I32(row + 4), model.F32(row + 8),
                model.F32(row + 12), model.F32(row + 16), Floats(row + 20, 3), Floats(row + 32, 3));
        }
        var rules = new NativeIkRule[count];
        table = count == 0 ? 0 : checked(animation + model.I32(animation + 40));
        model.Check(table, count * 140);
        for (int i = 0; i < count; i++)
        {
            int row = table + i * 140;
            if (model.CopyBytes(row + 108, 32).Any(value => value != 0))
                throw new FormatException("TF|2 IK rule has nonzero reserved data.");
            string attachment = model.I32(row + 100) == 0 ? "" : model.CString(checked(row + model.I32(row + 100)));
            var rule = new NativeIkRule(model.I32(row), model.I32(row + 4), model.I32(row + 8), model.I32(row + 12),
                model.I32(row + 16), model.F32(row + 20), model.F32(row + 24), model.F32(row + 28),
                Floats(row + 32, 3), Floats(row + 44, 4), model.I32(row + 64),
                model.F32(row + 72), model.F32(row + 76), model.F32(row + 80), model.F32(row + 84),
                model.F32(row + 88), model.F32(row + 92), model.F32(row + 96),
                attachment, model.F32(row + 104));
            if (model.I32(row + 68) != 0)
            {
                int samples = RawIkCount(frames, rule.FirstFrame, rule.Start, rule.End);
                int data = checked(row + model.I32(row + 68));
                model.Check(data, samples * 28);
                rule = rule with
                {
                    RawErrors = Enumerable.Range(0, samples).Select(j => Floats(data + j * 28, 7)).ToArray()
                };
                foreach (var sample in rule.RawErrors) ValidateIkSample(sample);
            }
            if (model.I32(row + 60) != 0)
            {
                int start = checked(row + model.I32(row + 60));
                model.Check(start, 36);
                int end = start + 36, wanted = SourceIkCount(frames, rule);
                for (int axis = 0; axis < 6; axis++)
                {
                    int offset = (short)model.U16(start + 24 + axis * 2); if (offset == 0) continue;
                    if (offset < 36) throw new FormatException("TF|2 IK channel overlaps header.");
                    int cursor = checked(start + offset), samples = 0;
                    while (samples < wanted)
                    {
                        int valid = model.U8(cursor), total = model.U8(cursor + 1);
                        if (valid < 1 || total < valid) throw new FormatException("Invalid TF|2 IK RLE run.");
                        model.Check(cursor, 2 + valid * 2); cursor += 2 + valid * 2; samples += total;
                    }
                    end = Math.Max(end, cursor);
                }
                rule = rule with { SourceCompressed = model.CopyBytes(start, end - start) };
            }
            rules[i] = rule;
        }
        return new NativeAnimationFeatures(rules, movement);
    }
}
