using System.Globalization;
using System.Text;
using System.Text.Json;

static partial class StudioCompiler
{
    private sealed record SequenceEventSource(int? Frame = null, float? Cycle = null, int Id = 0,
        int Type = 0, string? Name = null, string Options = "");
    private sealed record SequenceBlendSource(int Width, string[] Sources, StudioBlendAxis? X = null,
        StudioBlendAxis? Y = null);
    private static readonly JsonSerializerOptions AnimationJsonOptions = new() { PropertyNameCaseInsensitive = true };

    private static T ReadAnimationOptions<T>(string file)
    {
        // Streamed from disk; the contents are validated by each caller, not by file size.
        using var stream = File.OpenRead(LocalPath(file));
        return JsonSerializer.Deserialize<T>(stream, AnimationJsonOptions)
            ?? throw new FormatException("Empty animation settings.");
    }

    private static void AppendSequenceAuthoringOptions(List<string> tokens, Dictionary<string, string> options,
        string input, string directory, int sourceFrames)
    {
        if (options.ContainsKey("--delta") && options.ContainsKey("--predelta"))
            throw new FormatException("Choose delta or predelta, not both.");
        foreach (var flag in new[] { "delta", "predelta", "reverse", "snap", "autoplay", "hidden", "realtime" })
            if (options.ContainsKey("--" + flag)) tokens.Add(flag);
        if (options.TryGetValue("--cycle-pose", out var cyclePose)) tokens.AddRange(["cyclepose", cyclePose]);
        foreach (var value in new[] { "fadein", "fadeout" })
            if (options.TryGetValue("--" + value, out var text)) tokens.AddRange([value, text]);
        if (options.TryGetValue("--subtract", out var reference))
        {
            string mode = options.ContainsKey("--predelta") ? "presubtract" : "subtract";
            tokens.AddRange([mode, Path.GetRelativePath(directory, LocalPath(reference)).Replace('\\', '/'),
                options.GetValueOrDefault("--subtract-frame", "0")]);
        }
        else if (options.ContainsKey("--subtract-frame"))
            throw new FormatException("--subtract-frame requires --subtract.");
        int outputFrames = sourceFrames;
        if (options.ContainsKey("--frames-start") || options.ContainsKey("--frames-end"))
        {
            string first = options.GetValueOrDefault("--frames-start", "0");
            string last = options.GetValueOrDefault("--frames-end",
                (sourceFrames - 1).ToString(CultureInfo.InvariantCulture));
            tokens.AddRange(["frames", first, last]);
            outputFrames = ReadIntField(last, "last frame") - ReadIntField(first, "first frame") + 1;
        }
        if (options.TryGetValue("--blend", out var blendPath))
        {
            var blend = ReadAnimationOptions<SequenceBlendSource>(blendPath);
            if (blend.Sources is null || blend.Sources.Length > 63)
                throw new FormatException("Blend needs at most 63 additional sources.");
            foreach (var source in blend.Sources)
            {
                string path = Path.GetFullPath(source, Path.GetDirectoryName(LocalPath(blendPath))!);
                tokens.Add(Path.GetRelativePath(directory, path).Replace('\\', '/'));
            }
            tokens.AddRange(["blendwidth", blend.Width.ToString(CultureInfo.InvariantCulture)]);
            foreach (var axis in new[] { blend.X, blend.Y }.OfType<StudioBlendAxis>())
            {
                string F(float value) => value.ToString("R", CultureInfo.InvariantCulture);
                tokens.AddRange(["blend", axis.Name, F(axis.Start), F(axis.End)]);
                if (axis.Loop != 0) tokens.AddRange(["blendloop", axis.Name, F(axis.Loop)]);
                if (axis.Keys is { } keys)
                {
                    tokens.AddRange(["blendkeys", axis.Name,
                        keys.Length.ToString(CultureInfo.InvariantCulture)]);
                    tokens.AddRange(keys.Select(F));
                }
            }
        }
        if (options.TryGetValue("--native", out var nativeFile))
            tokens.AddRange(["native", Path.GetRelativePath(directory, LocalPath(nativeFile)).Replace('\\', '/')]);
        if (options.TryGetValue("--layers", out var layerFile))
        {
            var layers = ReadAnimationOptions<StudioAutoLayer[]>(layerFile);
            if (layers.Length > 256) throw new FormatException("Too many animation layers.");
            foreach (var layer in layers)
                tokens.AddRange(["autolayer", layer.Sequence, layer.Pose ?? "",
                    layer.Flags.ToString(CultureInfo.InvariantCulture),
                    layer.Start.ToString("R", CultureInfo.InvariantCulture),
                    layer.Peak.ToString("R", CultureInfo.InvariantCulture),
                    layer.Tail.ToString("R", CultureInfo.InvariantCulture),
                    layer.End.ToString("R", CultureInfo.InvariantCulture)]);
        }
        if (options.TryGetValue("--events", out var eventPath))
        {
            var events = ReadAnimationOptions<SequenceEventSource[]>(eventPath);
            foreach (var item in events)
            {
                if ((item.Frame is null) == (item.Cycle is null))
                    throw new FormatException("Each event needs exactly one frame or cycle.");
                if (item.Frame is { } frame && (frame < 0 || frame >= outputFrames))
                    throw new FormatException("Event frame exceeds sequence.");
                float cycle = item.Cycle ?? (outputFrames > 1 ? item.Frame!.Value / (float)(outputFrames - 1) : 0);
                ValidateEventCycle(cycle); ValidateEventOptions(item.Options);
                tokens.AddRange(["eventcycle64", cycle.ToString("R", CultureInfo.InvariantCulture),
                    item.Id.ToString(CultureInfo.InvariantCulture),
                    item.Type.ToString(CultureInfo.InvariantCulture),
                    item.Name ?? "", Convert.ToBase64String(Encoding.Latin1.GetBytes(item.Options))]);
            }
        }
        if (options.TryGetValue("--modifiers", out var modifierPath))
        {
            var modifiers = ReadAnimationOptions<StudioActivityModifier[]>(modifierPath);
            foreach (var modifier in modifiers)
                tokens.AddRange(["activitymodifiermeta", modifier.Name, modifier.Negated ? "1" : "0"]);
        }
    }
    private static StudioPoseParameter[] MergePoseParameters(StudioAsset first, StudioAsset second)
    {
        var merged = new Dictionary<string, StudioPoseParameter>(StringComparer.OrdinalIgnoreCase);
        foreach (var parameter in ResolvePoseParameters(first).Concat(ResolvePoseParameters(second)))
        {
            if (merged.TryGetValue(parameter.Name, out var previous))
            {
                if (previous.Loop != parameter.Loop)
                    throw new FormatException($"Conflicting appended pose loop: {parameter.Name}");
                merged[parameter.Name] = previous with { Start = MathF.Min(previous.Start, parameter.Start),
                    End = MathF.Max(previous.End, parameter.End) };
            }
            else merged.Add(parameter.Name, parameter);
        }
        return merged.Values.ToArray();
    }
    private static StudioPoseParameter ParsePoseParameter(string[] fields)
    {
        ValidateBoneName(fields[1]);
        float start = Number(fields[2]), end = Number(fields[3]), loop = 0;
        if (start >= end) throw new FormatException("Pose parameter start must precede its end.");
        for (int i = 4; i < fields.Length; i++)
        {
            if (fields[i].Equals("wrap", StringComparison.OrdinalIgnoreCase) && loop == 0)
                loop = end - start;
            else if (fields[i].Equals("loop", StringComparison.OrdinalIgnoreCase) && i + 1 < fields.Length && loop == 0)
            {
                loop = Number(fields[++i]);
                if (loop <= 0) throw new FormatException("Pose loop period must be positive.");
            }
            else throw new FormatException("Unsupported or repeated pose parameter option.");
        }
        return new StudioPoseParameter(fields[1], start, end, loop);
    }

    private static StudioPoseParameter[] ResolvePoseParameters(StudioAsset asset)
    {
        var result = new Dictionary<string, StudioPoseParameter>(StringComparer.OrdinalIgnoreCase);
        foreach (var parameter in asset.PoseParameters ?? [])
        {
            if (!float.IsFinite(parameter.Start) || !float.IsFinite(parameter.End) || parameter.Start >= parameter.End
                || !float.IsFinite(parameter.Loop) || parameter.Loop < 0 || !result.TryAdd(parameter.Name, parameter))
                throw new FormatException("Invalid or conflicting declared pose parameter.");
        }
        var declared = result.Keys.ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var axis in asset.Clips.SelectMany(clip => new[] { clip.Blend?.X, clip.Blend?.Y })
            .OfType<StudioBlendAxis>())
        {
            float start = MathF.Min(axis.Start, axis.End), end = MathF.Max(axis.Start, axis.End);
            if (!float.IsFinite(start) || !float.IsFinite(end) || start == end || !float.IsFinite(axis.Loop)
                || axis.Loop < 0)
                throw new FormatException("Invalid pose blend axis.");
            if (result.TryGetValue(axis.Name, out var current))
            {
                if (declared.Contains(axis.Name) && (start < current.Start || end > current.End))
                    throw new FormatException($"Blend exceeds declared pose parameter {axis.Name}.");
                if (current.Loop != 0 && axis.Loop != 0 && current.Loop != axis.Loop)
                    throw new FormatException($"Conflicting pose loop period for {axis.Name}.");
                result[axis.Name] = current with { Start = MathF.Min(start, current.Start),
                    End = MathF.Max(end, current.End), Loop = current.Loop != 0 ? current.Loop : axis.Loop };
            }
            else result.Add(axis.Name, new StudioPoseParameter(axis.Name, start, end, axis.Loop));
        }
        if (result.Count > 256) throw new FormatException("Pose parameter count exceeds 256.");
        return result.Values.ToArray();
    }

    private static StudioPoseParameter[] ReadPoseParameters(ModelInput model, int version)
    {
        int countOffset = version == 54 ? 0x134 : 0x130;
        int count = model.I32(countOffset), table = model.I32(countOffset + 4);
        if (count is < 0 or > 256) throw new FormatException("Invalid pose parameter count.");
        model.Check(count == 0 ? 0 : table, count * 20);
        var result = new StudioPoseParameter[count];
        for (int i = 0; i < count; i++)
        {
            int row = table + i * 20;
            result[i] = new StudioPoseParameter(model.CString(checked(row + model.I32(row))),
                model.F32(row + 8), model.F32(row + 12), model.F32(row + 16));
        }
        return result;
    }

    private static void AppendPoseParameterQc(StringBuilder qc, StudioPoseParameter[] parameters)
    {
        foreach (var parameter in parameters)
        {
            ValidateBoneName(parameter.Name);
            qc.Append(CultureInfo.InvariantCulture,
                $"$poseparameter \"{parameter.Name}\" {parameter.Start:R} {parameter.End:R}");
            if (parameter.Loop > 0) qc.Append(CultureInfo.InvariantCulture, $" loop {parameter.Loop:R}");
            qc.Append('\n');
        }
    }

    private static StudioPose[][] PrepareSequenceFrames(SequenceInput sequence, ParsedSmd animation,
        StudioBone[] bones, Dictionary<string, AnimationAlias> aliases)
    {
        var frames = RemapFrames(animation, bones);
        if (sequence.FirstFrame is { } first)
        {
            int last = sequence.LastFrame!.Value;
            if (last >= frames.Length) throw new FormatException("Sequence frame range exceeds its source.");
            frames = frames[first..(last + 1)];
        }
        if (sequence.Reverse) Array.Reverse(frames);
        if (sequence.SubtractSource is { } path)
        {
            var reference = RemapFrames(ReadSmdSource(path, false, 1), bones);
            if (sequence.SubtractFrame >= reference.Length)
                throw new FormatException("Subtraction frame exceeds its source.");
            var basis = reference[sequence.SubtractFrame];
            foreach (var frame in frames)
                for (int bone = 0; bone < bones.Length; bone++)
                {
                    var sample = frame[bone]; var rest = basis[bone];
                    Quaternion inverse = Quaternion.Inverse(rest.Rotation);
                    Quaternion delta = sequence.Post ? inverse * sample.Rotation : sample.Rotation * inverse;
                    Vector3? scale = null;
                    if (sample.Scale.HasValue || rest.Scale.HasValue)
                    {
                        Vector3 divisor = rest.Scale ?? Vector3.One;
                        if (divisor.X == 0 || divisor.Y == 0 || divisor.Z == 0)
                            throw new FormatException("Cannot subtract a pose with zero scale.");
                        scale = (sample.Scale ?? Vector3.One) / divisor;
                    }
                    frame[bone] = new StudioPose(sample.Position - rest.Position, Quaternion.Normalize(delta), scale);
                }
        }
        return frames;
    }
}
