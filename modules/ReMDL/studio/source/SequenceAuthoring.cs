using System.Globalization;
using System.Text;

static partial class StudioCompiler
{
    private static void GenerateSequenceQci(string input, string output, string? name,
        Dictionary<string, string> options, string[] arguments)
    {
        name ??= Path.GetFileNameWithoutExtension(input);
        ValidateModelName(name + ".mdl");
        if (name.Contains('/') || name.Contains('\\'))
            throw new FormatException("--name needs a filename stem without directories.");
        if (!IsModelSource(input))
            throw new FormatException("Sequence creation expects an animation SMD or DMX.");
        var reference = ReadSmdSource(input, false, 1);
        string directory = LocalPath(output);
        string relative = Path.GetRelativePath(directory, input).Replace('\\', '/');
        var tokens = new List<string> { "$sequence", name, relative };
        if (options.TryGetValue("--fps", out string? fps))
            tokens.AddRange(["fps", fps]);
        if (options.ContainsKey("--loop"))
            tokens.Add("loop");
        if (options.TryGetValue("--weightlist", out string? weights))
            tokens.AddRange(["weightlist", weights]);
        if (options.TryGetValue("--activity", out string? activity))
        {
            string activityWeight = options.GetValueOrDefault("--activity-weight", "1");
            if (options.TryGetValue("--activity-id", out var activityId))
                tokens.AddRange(["activitymeta", activity, activityId, activityWeight]);
            else
                tokens.AddRange(["activity", activity, activityWeight]);
        }
        else if (options.ContainsKey("--activity-weight") || options.ContainsKey("--activity-id"))
            throw new FormatException("--activity-weight and --activity-id require --activity.");
        AppendSequenceAuthoringOptions(tokens, options, input, directory, reference.Frames.Length);
        tokens.AddRange(arguments.Select(arg => arg switch
        {
            "{" => OpenBrace,
            "}" => CloseBrace,
            _ => arg
        }));

        var sequence = ParseSequence(tokens.ToArray(), Path.Combine(directory, name + ".qci"),
            new Dictionary<string, AnimationAlias>(StringComparer.OrdinalIgnoreCase));
        int poseBudget = MaxPoseSamples;
        foreach (string path in sequence.Paths)
        {
            var animation = string.Equals(path, input, StringComparison.OrdinalIgnoreCase)
                ? reference : ReadSmdSource(path, false, 1);
            if (animation.Frames.Length != reference.Frames.Length)
                throw new FormatException("Blend clips have different frame counts.");
            poseBudget -= checked(animation.Frames.Length * animation.Bones.Length);
            if (poseBudget < 0)
                throw new FormatException("Sequence exceeds the animation pose budget.");
            PrepareSequenceFrames(sequence, animation, reference.Bones, new Dictionary<string, AnimationAlias>());
        }
        int eventFrames = sequence.FirstFrame is { } first
            ? sequence.LastFrame!.Value - first + 1
            : reference.Frames.Length;
        CheckAnimationWindows(name, sequence.Events.Select(item => ResolveEvent(item, eventFrames)).ToArray(),
            eventFrames);
        if (sequence.Motion is not null)
            ReadRootMotion(sequence.Motion, reference.Frames.Length);

        var text = new StringBuilder($"$sequence \"{name}\" {{\n");
        if (options.TryGetValue("--pose-parameters", out var parameterFile))
        {
            var parameters = ReadAnimationOptions<StudioPoseParameter[]>(parameterFile);
            var poseAsset = new StudioAsset(reference.Bones, [], [], PoseParameters: parameters);
            var declarations = new StringBuilder();
            AppendPoseParameterQc(declarations, ResolvePoseParameters(poseAsset));
            text.Insert(0, declarations.ToString());
        }
        foreach (string token in tokens.Skip(2))
        {
            bool brace = token is OpenBrace or CloseBrace;
            if (token.Any(ch => ch is '"' or '\r' or '\n') || (token.Contains('\0') && !brace))
                throw new FormatException("QC token cannot be quoted. Use eventcycle64 for raw payloads.");
            text.Append("  ").Append(brace ? token[1..] : $"\"{token}\"").Append('\n');
        }
        text.Append("\n}\n");
        WriteOutputs(directory, name,
            new Dictionary<string, byte[]> { [".qci"] = Encoding.UTF8.GetBytes(text.ToString()) });
    }

    private static void GenerateWeightListQci(string input, string output, string name, string[] entries)
    {
        ValidateModelName(name + ".mdl");
        if (name.Contains('/') || name.Contains('\\'))
            throw new FormatException("--name needs a filename stem without directories.");
        StudioBone[] bones = Path.GetExtension(input).ToLowerInvariant() switch
        {
            ".qc" => ReadQc(input, 1, skeletonOnly: true).Asset.Bones,
            ".smd" or ".dmx" => ReadSmdSource(input, false, 1).Bones,
            ".rrig" => ReadApexRig(input),
            _ => ReadModel(input).Bones
        };
        var text = new StringBuilder();
        AppendWeightList(text, name, bones, ResolveBoneWeights(ParseWeightEntries(entries, 0), bones));
        WriteOutputs(output, name,
            new Dictionary<string, byte[]> { [".qci"] = Encoding.UTF8.GetBytes(text.ToString()) });
    }
}
