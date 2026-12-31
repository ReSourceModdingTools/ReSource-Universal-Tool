using System.Globalization;
using System.Text.RegularExpressions;

// $animation and $sequence share one option grammar. A $animation is a sequence input that other statements may name,
// so everything it states (frames, rate, subtraction, IK rules) reaches each sequence that uses it.
static partial class StudioCompiler
{
    private sealed record SequenceInput(string Name, string[] Paths, SequenceInput?[] Sources, float Fps, bool Loop,
        bool FpsAuthored, bool Additive, bool Post, int Width, StudioBlendAxis[] Axes, StudioBlendAxis[] UnusedAxes,
        string[]? Motion, IkLockInput[] Locks, StudioSequenceTransition? Transition, StudioSequenceActivity? Activity,
        StudioActivityModifier[] Modifiers, EventInput[] Events, string? WeightList,
        float FadeIn, float FadeOut, string? SubtractSource, SequenceInput? SubtractAnimation, int SubtractFrame,
        int? FirstFrame, int? LastFrame, bool Reverse, LayerInput[] Layers, string? NativeFile,
        NativeSequenceFeatures? NativeOptions, bool NoAnimation, IkRuleInput[] IkRules);
    private sealed record EventInput(float? Cycle, int? Frame, int Id, int Type, string? Name, string Options);
    private sealed record IkLockInput(string Name, float Position, float Rotation, int Flags);
    private sealed record LayerInput(StudioAutoLayer Layer, bool InFrames);
    private sealed class IkRuleInput
    {
        public required string Chain;
        public required int Type;
        public string? Bone, Attachment;
        public int? Slot, Contact;
        public float? Height, Radius, Floor;
        public int?[] Range = [null, null, null, null];
    }

    private const uint LayerPost = 0x10, LayerSpline = 0x40, LayerCrossfade = 0x80, LayerNoBlend = 0x200,
        LayerLocal = 0x1000, LayerPose = 0x4000;

    // Source options with no counterpart in the output, with the fields they take. -1 takes the rest of the line.
    private static readonly Dictionary<string, int> SkippedAnimationOptions = new(StringComparer.OrdinalIgnoreCase)
    {
        ["autoik"] = 0, ["align"] = -1, ["alignto"] = -1, ["alignbone"] = -1, ["alignboneto"] = -1, ["match"] = 1,
        ["matchblend"] = 5, ["worldspaceblend"] = 1, ["worldspaceblendloop"] = 1, ["rotateto"] = 1,
        ["counterrotateto"] = -1, ["counterrotate"] = 1, ["walkalign"] = -1, ["walkalignto"] = -1,
        ["walkframe"] = -1, ["localhierarchy"] = -1, ["forceboneposrot"] = -1, ["compress"] = 1,
        ["animblocksize"] = 1, ["derivative"] = 1, ["lineardelta"] = 0, ["splinedelta"] = 0, ["fixuploop"] = 2,
        ["calcblend"] = 2, ["blendref"] = 1, ["blendcomp"] = 1, ["blendcenter"] = 1, ["posecycle"] = 1,
        ["numframes"] = 1, ["startloop"] = 1, ["ikfixup"] = -1, ["origin"] = 3, ["rotate"] = 1, ["angles"] = 3,
        ["scale"] = 1, ["x"] = 0, ["y"] = 0, ["z"] = 0, ["xr"] = 0, ["yr"] = 0, ["zr"] = 0, ["lx"] = 0, ["ly"] = 0,
        ["lz"] = 0, ["lxr"] = 0, ["lyr"] = 0, ["lzr"] = 0, ["lm"] = 0, ["lq"] = 0
    };

    // Statements about the source compiler itself. Leaving them out changes nothing in the output.
    private static readonly HashSet<string> CompilerAnimationHints = new(StringComparer.OrdinalIgnoreCase)
        { "noautoik", "noanimblock", "noanimblockstall", "nostallframes" };

    private static SequenceInput ParseSequence(string[] fields, string qc,
        Dictionary<string, SequenceInput> animations) => ParseSequence(new QcLine(fields, qc), animations);

    private static SequenceInput ParseSequence(QcLine line, Dictionary<string, SequenceInput> animations)
    {
        string[] fields = line.Fields;
        string qc = line.Path;
        if (fields.Length < 2)
            throw new FormatException($"{fields[0]} needs a name.");
        ValidateBoneName(fields[1]);
        string owner = $"{fields[0]} {fields[1]}";
        float fps = 30;
        bool loop = false, fpsSet = false, delta = false, post = false, noAnimation = false, reverse = false;
        int width = 0;
        string[]? motion = null;
        string? entry = null, exit = null, nativeFile = null, cyclePose = null, nativeKeyValues = null;
        int transitionFlags = 0, nativeFlags = 0;
        float? entryPhase = null, exitPhase = null;
        var layers = new List<LayerInput>();
        bool hasTransition = false;
        float fadeIn = .2f, fadeOut = .2f;
        string? subtractSource = null;
        SequenceInput? subtractAnimation = null;
        int subtractFrame = 0;
        int? firstFrame = null, lastFrame = null;
        StudioSequenceActivity? activity = null;
        var modifiers = new List<StudioActivityModifier>();
        var events = new List<EventInput>();
        var axes = new List<StudioBlendAxis>();
        var paths = new List<string>();
        var sources = new List<SequenceInput?>();
        string? weightList = null;
        var keys = new Dictionary<string, float[]>(StringComparer.OrdinalIgnoreCase);
        var loops = new Dictionary<string, float>(StringComparer.OrdinalIgnoreCase);
        var locks = new List<IkLockInput>();
        var rules = new List<IkRuleInput>();
        int i = 2;

        string Take(string option) => i + 1 < fields.Length && fields[i + 1] is not (OpenBrace or CloseBrace)
            ? fields[++i] : throw new FormatException($"{owner}: {option} is missing a value.");
        bool OnLine() => i + 1 < fields.Length && line.Rows[i + 1] == line.Rows[i]
            && fields[i + 1] is not (OpenBrace or CloseBrace);
        int? RangeFrame(string option)
        {
            string value = Take(option);
            return value == ".." ? null : (int)MathF.Round(Number(value));
        }

        for (; i < fields.Length; i++)
        {
            string option = fields[i].ToLowerInvariant();
            switch (option)
            {
                case OpenBrace or CloseBrace:
                    break;
                case "loop":
                    loop = true;
                    break;
                case "fps":
                    fps = Number(Take(option));
                    fpsSet = true;
                    break;
                case "delta" or "predelta":
                    post = option == "delta";
                    delta = true;
                    break;
                case "noanimation": noAnimation = true; break;
                case "snap": nativeFlags |= 2; break;
                case "autoplay": nativeFlags |= 8; break;
                case "realtime": nativeFlags |= 0x100; break;
                case "local": nativeFlags |= 0x200; break;
                case "hidden": nativeFlags |= 0x400; break;
                case "cyclepose":
                    cyclePose = Take(option);
                    ValidateBoneName(cyclePose);
                    nativeFlags |= 0x80;
                    break;
                case "keyvalues" when i + 1 < fields.Length && fields[i + 1] == OpenBrace:
                    int nesting = 0;
                    var keyText = new System.Text.StringBuilder();
                    for (i++; i < fields.Length; i++)
                    {
                        string token = fields[i];
                        if (token == OpenBrace) { nesting++; keyText.Append("{ "); }
                        else if (token == CloseBrace) { keyText.Append("} "); if (--nesting == 0) break; }
                        else keyText.Append(System.Text.Json.JsonSerializer.Serialize(token)).Append(' ');
                    }
                    if (nesting != 0) throw new FormatException("Unterminated sequence keyvalues block.");
                    nativeKeyValues = keyText.ToString();
                    break;
                case "native":
                    nativeFile = LocalPath(Path.GetFullPath(Take(option), Path.GetDirectoryName(qc)!));
                    break;
                case "addlayer":
                {
                    string target = Take(option);
                    uint flags = 0;
                    while (OnLine() && fields[i + 1].Equals("local", StringComparison.OrdinalIgnoreCase))
                    {
                        i++;
                        flags |= LayerLocal;
                    }
                    layers.Add(new LayerInput(new StudioAutoLayer(target, null, flags, 0, 0, 1, 1), false));
                    break;
                }
                case "blendlayer":
                {
                    string target = Take(option);
                    float start = Number(Take(option)), peak = Number(Take(option)), tail = Number(Take(option)),
                        end = Number(Take(option));
                    uint flags = 0;
                    string? pose = null;
                    for (bool more = true; more && i + 1 < fields.Length;)
                        switch (fields[i + 1].ToLowerInvariant())
                        {
                            case "xfade": flags |= LayerCrossfade; i++; break;
                            case "spline": flags |= LayerSpline; i++; break;
                            case "noblend": flags |= LayerNoBlend; i++; break;
                            case "post": flags |= LayerPost; i++; break;
                            case "local" when OnLine(): flags |= LayerLocal; i++; break;
                            case "poseparameter":
                                i++;
                                pose = Take("poseparameter");
                                flags |= LayerPose;
                                break;
                            default: more = false; break;
                        }
                    layers.Add(new LayerInput(new StudioAutoLayer(target, pose, flags, start, peak, tail, end),
                        pose is null));
                    break;
                }
                case "autolayer":
                {
                    string target = Take(option), pose = Take(option);
                    if (!uint.TryParse(Take(option), NumberStyles.Integer, CultureInfo.InvariantCulture,
                            out uint flags))
                        throw new FormatException("Invalid autolayer flags.");
                    layers.Add(new LayerInput(new StudioAutoLayer(target, pose.Length == 0 ? null : pose, flags,
                        Number(Take(option)), Number(Take(option)), Number(Take(option)), Number(Take(option))),
                        false));
                    break;
                }
                case "fadein":
                    fadeIn = Number(Take(option));
                    if (fadeIn < 0) throw new FormatException("fadein must be nonnegative.");
                    break;
                case "fadeout":
                    fadeOut = Number(Take(option));
                    if (fadeOut < 0) throw new FormatException("fadeout must be nonnegative.");
                    break;
                case "subtract" or "presubtract":
                    post = option == "subtract";
                    delta = true;
                    string subtract = Take(option);
                    subtractAnimation = animations.GetValueOrDefault(subtract);
                    subtractSource = subtractAnimation?.Paths[0] ?? ResolveSmd(qc, subtract);
                    subtractFrame = OnLine() || line.Rows[i] == 0 ? ReadIntField(Take(option), "subtraction frame") : 0;
                    if (subtractFrame < 0) throw new FormatException("Subtraction frame must be nonnegative.");
                    break;
                case "frames" or "frame":
                    firstFrame = ReadIntField(Take(option), "first frame");
                    lastFrame = ReadIntField(Take(option), "last frame");
                    if (firstFrame < 0 || lastFrame < firstFrame) throw new FormatException("Invalid frame range.");
                    break;
                case "reverse":
                    reverse = true;
                    break;
                case "weightlist":
                    weightList = Take(option);
                    ValidateBoneName(weightList);
                    break;
                case "activity":
                    activity = ParseActivity(Take(option), -1, ReadIntField(Take(option), "activity weight"));
                    break;
                case "activitymeta":
                    activity = ParseActivity(Take(option), ReadIntField(Take(option), "activity ID"),
                        ReadIntField(Take(option), "activity weight"));
                    break;
                case var token when token.StartsWith("act_", StringComparison.Ordinal)
                    && token.All(ch => char.IsAsciiLetterOrDigit(ch) || ch == '_') && i + 1 < fields.Length
                    && int.TryParse(fields[i + 1], NumberStyles.Integer, CultureInfo.InvariantCulture, out _):
                    activity = ParseActivity(fields[i], -1, ReadIntField(Take(option), "activity weight"));
                    break;
                case "activitymodifier" or "activitymodifier_not":
                    bool negated = option == "activitymodifier_not";
                    string modifier = Take(option);
                    if (!negated && modifier.StartsWith('!'))
                    {
                        negated = true;
                        modifier = modifier[1..];
                    }
                    if (i + 1 < fields.Length && fields[i + 1].Equals("negate", StringComparison.OrdinalIgnoreCase))
                    {
                        negated = true;
                        i++;
                    }
                    ValidateBoneName(modifier);
                    modifiers.Add(new StudioActivityModifier(modifier, negated));
                    break;
                case "activitymodifiermeta":
                    string exactModifier = Take(option);
                    ValidateBoneName(exactModifier);
                    modifiers.Add(new StudioActivityModifier(exactModifier, Take(option) switch
                    {
                        "0" => false,
                        "1" => true,
                        _ => throw new FormatException("Modifier negation must be 0 or 1.")
                    }));
                    break;
                case "event":
                {
                    // The options of an event end with its line, or with the braces around it.
                    bool enclosed = fields[i - 1] == OpenBrace;
                    string identity = Take(option), frame = Take(option);
                    string text = i + 1 < fields.Length && fields[i + 1] is not (OpenBrace or CloseBrace)
                        && (enclosed || OnLine() && (i + 2 == fields.Length || line.Rows[i + 2] != line.Rows[i]
                            || fields[i + 2] == CloseBrace)) ? fields[++i] : "";
                    // An event without a name does nothing. Some exporters write it for an empty record.
                    if (identity.Length != 0)
                        events.Add(ParseFrameEvent(identity, frame, text));
                    break;
                }
                case "eventcycle" or "eventcycle64":
                    float cycle = Number(Take(option));
                    int eventId = ReadIntField(Take(option), "event ID");
                    int eventType = ReadIntField(Take(option), "event type");
                    string eventName = Take(option);
                    if (eventName.Length != 0)
                        ValidateBoneName(eventName);
                    string options = Take(option);
                    if (option == "eventcycle64")
                        options = System.Text.Encoding.Latin1.GetString(Convert.FromBase64String(options));
                    else
                        options = EventBytes(options);
                    ValidateEventOptions(options);
                    events.Add(new EventInput(cycle, null, eventId, eventType,
                        eventName.Length == 0 ? null : eventName, options));
                    break;
                case "node":
                    entry = exit = Take(option);
                    hasTransition = true;
                    break;
                case "transition" or "rtransition":
                    transitionFlags = option == "rtransition" ? 1 : 0;
                    // 1 value is the node the sequence ends in, and it starts from any node.
                    entry = Take(option);
                    exit = i + 1 < fields.Length && fields[i + 1] is not (OpenBrace or CloseBrace) ? fields[++i] : null;
                    if (exit is null) (entry, exit) = (null, entry);
                    hasTransition = true;
                    break;
                case "transitionmeta":
                    entry = Take(option);
                    exit = Take(option);
                    if (!int.TryParse(Take(option), NumberStyles.Integer, CultureInfo.InvariantCulture,
                            out transitionFlags))
                        throw new FormatException("Invalid transition node flags.");
                    entryPhase = Number(Take(option));
                    exitPhase = Number(Take(option));
                    hasTransition = true;
                    break;
                case "entryphase": entryPhase = Number(Take(option)); break;
                case "exitphase": exitPhase = Number(Take(option)); break;
                case "blendwidth":
                    width = BoneId(Take(option));
                    if (width == 0)
                        throw new FormatException("Blend width must be positive.");
                    break;
                case "blend":
                    string axisName = Take(option);
                    ValidateBoneName(axisName);
                    var axis = new StudioBlendAxis(axisName, Number(Take(option)), Number(Take(option)));
                    int same = axes.FindIndex(one => one.Name.Equals(axisName, StringComparison.OrdinalIgnoreCase));
                    if (same >= 0) axes[same] = axis;
                    else if (axes.Count == 2) throw new FormatException($"{owner}: a blend grid has 2 axes at most.");
                    else axes.Add(axis);
                    break;
                case "blendloop":
                    string loopAxis = Take(option);
                    loops[loopAxis] = Number(Take(option));
                    if (loops[loopAxis] < 0)
                        throw new FormatException("A blend loop period cannot be negative.");
                    break;
                case "blendkeys":
                    string keyAxis = Take(option);
                    var values = new float[BoneId(Take(option))];
                    for (int key = 0; key < values.Length; key++)
                        values[key] = Number(Take(option));
                    keys[keyAxis] = values;
                    break;
                case "iklock":
                    string chain = Take(option);
                    ValidateBoneName(chain);
                    float posWeight = Number(Take(option));
                    float rotWeight = Number(Take(option));
                    int lockFlags = 0;
                    if (i + 2 < fields.Length && fields[i + 1].Equals("flags", StringComparison.OrdinalIgnoreCase))
                    {
                        i += 2;
                        lockFlags = ReadIntField(fields[i], "IK lock flags");
                    }
                    locks.RemoveAll(item => item.Name.Equals(chain, StringComparison.OrdinalIgnoreCase));
                    locks.Add(new IkLockInput(chain, posWeight, rotWeight, lockFlags));
                    break;
                case "ikrule":
                {
                    var rule = new IkRuleInput { Chain = Take(option), Type = 0 };
                    string type = Take(option);
                    rule.Type = type.ToLowerInvariant() switch
                    {
                        "touch" => 1, "footstep" => 3, "release" => 4, "attachment" => 5, "unlatch" => 6,
                        _ => throw new FormatException($"{owner}: unknown ikrule type {type}.")
                    };
                    if (rule.Type == 1) rule.Bone = Take("touch");
                    if (rule.Type == 5) rule.Attachment = Take("attachment");
                    for (bool more = true; more && i + 1 < fields.Length;)
                    {
                        string detail = fields[i + 1].ToLowerInvariant();
                        switch (detail)
                        {
                            case "height": i++; rule.Height = Number(Take(detail)); break;
                            case "target": i++; rule.Slot = ReadIntField(Take(detail), "IK target"); break;
                            case "range":
                                i++;
                                for (int at = 0; at < 4; at++) rule.Range[at] = RangeFrame(detail);
                                break;
                            case "floor": i++; rule.Floor = Number(Take(detail)); break;
                            case "pad": i++; rule.Radius = Number(Take(detail)) / 2; break;
                            case "radius": i++; rule.Radius = Number(Take(detail)); break;
                            case "contact": i++; rule.Contact = RangeFrame(detail); break;
                            case "bone": i++; rule.Bone = Take(detail); break;
                            case "usesequence" or "usesource":
                                i++;
                                Note($"ikrule option {detail} is not used. The rule reads the compiled animation.");
                                break;
                            case "fakeorigin" or "fakerotate":
                                i++;
                                for (int at = 0; at < 3; at++) Number(Take(detail));
                                Note($"ikrule option {detail} is not used.");
                                break;
                            default: more = false; break;
                        }
                    }
                    rules.Add(rule);
                    break;
                }
                case "rootmotion":
                {
                    // 1 file for every animation, or 1 file per animation of a blend.
                    var files = new List<string>();
                    do
                    {
                        string file = LocalPath(Path.GetFullPath(Take(option), Path.GetDirectoryName(qc)!));
                        if (!file.EndsWith(".motion", StringComparison.OrdinalIgnoreCase))
                            throw new FormatException($"rootmotion needs a .motion file instead of {file}.");
                        files.Add(file);
                    }
                    while (i + 1 < fields.Length
                        && fields[i + 1].EndsWith(".motion", StringComparison.OrdinalIgnoreCase));
                    motion = files.ToArray();
                    break;
                }
                default:
                    if (animations.TryGetValue(fields[i], out var animation))
                    {
                        paths.Add(animation.Paths[0]);
                        sources.Add(animation);
                        break;
                    }
                    string clip = ResolveSmd(qc, fields[i]);
                    if (!File.Exists(clip) && CompilerAnimationHints.Contains(option))
                        break;
                    if (!File.Exists(clip) && SkippedAnimationOptions.TryGetValue(option, out int count))
                    {
                        Note($"animation option {option} has no counterpart in the output and is not used.");
                        for (; (count < 0 || count > 0) && OnLine(); count--) i++;
                        break;
                    }
                    if (!File.Exists(clip))
                        throw new FormatException(
                            $"{owner}: {fields[i]} is neither an option nor a file. The file would be {clip}.");
                    paths.Add(clip);
                    sources.Add(null);
                    break;
            }
        }
        if (paths.Count == 0)
            throw new FormatException($"{owner} names no animation.");
        foreach (var source in sources.OfType<SequenceInput>())
        {
            loop |= source.Loop;
            if (source.Additive && !delta)
            {
                delta = true;
                post = source.Post;
            }
        }
        // A sequence made only of animations without samples has none either.
        noAnimation |= sources.All(source => source is { NoAnimation: true });
        weightList ??= sources.Select(source => source?.WeightList).FirstOrDefault(value => value is not null);
        if (sources.Any(source => source?.WeightList is { } own
            && !own.Equals(weightList, StringComparison.OrdinalIgnoreCase)))
            Note($"{owner} blends animations with different weight lists. The sequence uses {weightList}.");
        if (fps <= 0)
            throw new FormatException($"{owner}: fps must be above 0.");
        if (width == 0)
        {
            int root = (int)MathF.Round(MathF.Sqrt(paths.Count));
            width = axes.Count < 2 ? paths.Count : root * root == paths.Count ? root
                : throw new FormatException($"{owner} blends {paths.Count} animations over 2 axes and needs blendwidth.");
        }
        // An axis with 1 value selects nothing.
        axes.RemoveAll(axis => axis.Start == axis.End);
        if (axes.Count == 0 && paths.Count > 1)
        {
            Note($"{owner} blends {paths.Count} animations and names no pose parameter. Only the first one can play.");
            paths.RemoveRange(1, paths.Count - 1);
            sources.RemoveRange(1, sources.Count - 1);
            width = 1;
        }
        if (paths.Count % width != 0)
            throw new FormatException($"{owner}: {paths.Count} animations do not fill rows of blendwidth {width}.");
        int height = paths.Count / width;
        // An axis along a side with 1 animation selects nothing. It still declares its pose parameter.
        var active = new List<StudioBlendAxis>();
        var unused = new List<StudioBlendAxis>();
        int needed = (width > 1 ? 1 : 0) + (height > 1 ? 1 : 0);
        for (int at = 0; at < axes.Count; at++)
        {
            bool used = axes.Count == needed || (at == 0 ? width : height) > 1;
            (used && active.Count < needed ? active : unused).Add(axes[at]);
        }
        if (active.Count != needed)
        {
            // The only axis goes along the rows. Without a second one the other rows can never play.
            Note($"{owner} is a grid of {width} by {height} animations with 1 pose parameter. The first row is used.");
            paths.RemoveRange(width, paths.Count - width);
            sources.RemoveRange(width, sources.Count - width);
            height = 1;
        }
        for (int at = 0; at < active.Count; at++)
        {
            var axis = active[at];
            if (axis.Start == axis.End)
                throw new FormatException($"{owner}: blend {axis.Name} starts and ends at the same value.");
            loops.Remove(axis.Name, out float period);
            if (!keys.Remove(axis.Name, out float[]? positions))
            {
                active[at] = axis with { Loop = period };
                continue;
            }
            int dimension = at == 0 && width > 1 ? width : height;
            if (positions.Length != dimension
                || Enumerable.Range(1, positions.Length - 1).Any(index =>
                    axis.End > axis.Start ? positions[index] <= positions[index - 1]
                        : positions[index] >= positions[index - 1]))
                throw new FormatException("Blend keys must be strictly ordered, and have one value per sample.");
            active[at] = axis with { Keys = positions, Loop = period };
        }
        foreach (var axis in unused)
        {
            keys.Remove(axis.Name);
            loops.Remove(axis.Name);
        }
        if (keys.Count != 0 || loops.Count != 0)
            throw new FormatException("Blend keys or loop refer to an unknown axis.");
        foreach (string? node in new[] { entry, exit })
            if (!string.IsNullOrEmpty(node))
                ValidateBoneName(node);
        StudioSequenceTransition? transition = hasTransition || entryPhase.HasValue || exitPhase.HasValue
            ? new StudioSequenceTransition(string.IsNullOrEmpty(entry) ? null : entry,
                string.IsNullOrEmpty(exit) ? null : exit, transitionFlags, entryPhase ?? 0, exitPhase ?? 0)
            : null;
        var nativeOptions = nativeFlags == 0 && nativeKeyValues is null ? null
            : new NativeSequenceFeatures(Flags: nativeFlags, CyclePose: cyclePose, KeyValues: nativeKeyValues);
        return new SequenceInput(fields[1], paths.ToArray(), sources.ToArray(), fps, loop, fpsSet, delta, post, width,
            active.ToArray(), unused.ToArray(), motion, locks.ToArray(), transition, activity, modifiers.ToArray(),
            events.ToArray(), weightList, fadeIn, fadeOut, subtractSource, subtractAnimation, subtractFrame,
            firstFrame, lastFrame, reverse, layers.ToArray(), nativeFile, nativeOptions, noAnimation, rules.ToArray());
    }

    /// <summary>The frames of one blend cell after every step its animation and its sequence state.</summary>
    private static StudioPose[][] PrepareSequenceFrames(SequenceInput sequence, int cell, ParsedSmd animation,
        StudioBone[] bones, Dictionary<(string, SequenceInput?, int), StudioPose[]>? subtractions = null)
    {
        var frames = sequence.Sources[cell] is { } source
            ? PrepareSequenceFrames(source, 0, animation, bones, subtractions) : RemapFrames(animation, bones);
        if (sequence.FirstFrame is { } first)
        {
            int last = sequence.LastFrame!.Value;
            if (first >= frames.Length)
                throw new FormatException($"{sequence.Name}: frame {first} is past the last of {frames.Length} frames.");
            if (last >= frames.Length)
            {
                Note($"{sequence.Name}: the frame range ends at the last frame of its source, {frames.Length - 1}.");
                last = frames.Length - 1;
            }
            frames = frames[first..(last + 1)];
        }
        if (sequence.Reverse) Array.Reverse(frames);
        if (sequence.SubtractSource is not { } path)
            return frames;
        var key = (path, sequence.SubtractAnimation, sequence.SubtractFrame);
        if (subtractions is null || !subtractions.TryGetValue(key, out var basis))
        {
            var parsed = ReadSmdSource(path, false, 1);
            var reference = sequence.SubtractAnimation is { } named
                ? PrepareSequenceFrames(named, 0, parsed, bones, subtractions) : RemapFrames(parsed, bones);
            if (sequence.SubtractFrame >= reference.Length)
                throw new FormatException($"{sequence.Name}: subtraction frame {sequence.SubtractFrame} is past the "
                    + $"last of {reference.Length} frames.");
            basis = reference[sequence.SubtractFrame];
            subtractions?.Add(key, basis);
        }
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
        return frames;
    }

    /// <summary>Spreads a clip over another frame count at the same cycle positions.</summary>
    private static StudioPose[][] ResampleFrames(StudioPose[][] frames, int count)
    {
        if (frames.Length == count)
            return frames;
        var result = new StudioPose[count][];
        for (int i = 0; i < count; i++)
        {
            float at = count == 1 ? 0 : (float)i * (frames.Length - 1) / (count - 1);
            int low = Math.Min((int)at, frames.Length - 1), high = Math.Min(low + 1, frames.Length - 1);
            float part = at - low;
            result[i] = frames[low].Zip(frames[high], (a, b) => new StudioPose(Vector3.Lerp(a.Position, b.Position, part),
                Quaternion.Slerp(a.Rotation, b.Rotation, part), a.Scale is null && b.Scale is null ? null
                    : Vector3.Lerp(a.Scale ?? Vector3.One, b.Scale ?? Vector3.One, part))).ToArray();
        }
        return result;
    }

    private static (Vector3 Position, Quaternion Rotation) WorldPose(StudioPose[] frame, StudioBone[] bones, int bone)
    {
        var position = Vector3.Zero;
        var rotation = Quaternion.Identity;
        for (int at = bone; at >= 0; at = bones[at].Parent)
        {
            position = frame[at].Position + Vector3.Transform(position, frame[at].Rotation);
            rotation = Quaternion.Normalize(frame[at].Rotation * rotation);
        }
        return (position, rotation);
    }

    // The engine reads an IK rule from sampled errors: where the end of the chain is, relative to the rule's target.
    private static NativeIkRule ResolveIkRule(IkRuleInput rule, int index, StudioPose[][] frames, StudioBone[] bones,
        StudioIkChain[] chains, List<IkInput> declared)
    {
        int chain = Array.FindIndex(chains, one => one.Name.Equals(rule.Chain, StringComparison.OrdinalIgnoreCase));
        if (chain < 0)
            throw new FormatException($"ikrule names the unknown chain {rule.Chain}.");
        var defaults = declared[chain];
        int last = frames.Length - 1;
        int start = rule.Range[0] ?? 0, peak = rule.Range[1] ?? start, tail = rule.Range[2] ?? last,
            end = rule.Range[3] ?? last;
        // A window over the loop point counts on into the next cycle.
        if (peak < start) peak += last;
        if (tail < peak) tail += last;
        if (end < tail) end += last;
        start = Math.Clamp(start, 0, last);
        end = Math.Clamp(end, start, start + last);
        peak = Math.Clamp(peak, start, end);
        tail = Math.Clamp(tail, peak, end);
        int Wrap(int frame) => frame <= last ? frame : frame - last;
        int contact = Math.Clamp(rule.Contact ?? Wrap(peak), 0, last);
        int foot = chains[chain].Links[^1];
        int bone = -1;
        if (rule.Bone is { Length: > 0 } name)
        {
            bone = Array.FindIndex(bones, one => one.Name.Equals(name, StringComparison.OrdinalIgnoreCase));
            if (bone < 0)
                throw new FormatException($"ikrule names the unknown bone {name}.");
        }
        float floor = rule.Floor ?? defaults.Floor;
        var target = Vector3.Zero;
        if (rule.Type == 3)
            target = WorldPose(frames[contact], bones, foot).Position with { Z = floor };
        var errors = new float[end - start + 1][];
        for (int i = 0; i < errors.Length; i++)
        {
            if (rule.Type is 4 or 6)
            {
                errors[i] = [0, 0, 0, 0, 0, 0, 1];
                continue;
            }
            var frame = frames[Wrap(start + i)];
            var (position, rotation) = WorldPose(frame, bones, foot);
            var (origin, facing) = bone >= 0 ? WorldPose(frame, bones, bone) : (target, Quaternion.Identity);
            var inverse = Quaternion.Inverse(facing);
            position = Vector3.Transform(position - origin, inverse);
            rotation = Quaternion.Normalize(inverse * rotation);
            errors[i] = [position.X, position.Y, position.Z, rotation.X, rotation.Y, rotation.Z, rotation.W];
        }
        float Cycle(int frame) => last == 0 ? 0 : (float)frame / last;
        return new NativeIkRule(index, rule.Type, chain, bone, rule.Slot ?? chain, rule.Height ?? defaults.Height,
            rule.Radius ?? defaults.Radius, floor, [target.X, target.Y, target.Z], [0, 0, 0, 1], start, Cycle(start),
            Cycle(peak), Cycle(tail), Cycle(end), Cycle(contact), 0, 0, rule.Attachment ?? "", RawErrors: errors);
    }

    private static NativeSequenceFeatures? AddIkRules(NativeSequenceFeatures? native, SequenceInput sequence,
        List<StudioPose[][]> variants, StudioBone[] bones, StudioIkChain[] chains, List<IkInput> declared)
    {
        IEnumerable<IkRuleInput> Rules(SequenceInput input, int cell) =>
            (input.Sources[cell] is { } source ? Rules(source, 0) : []).Concat(input.IkRules);
        if (sequence.NoAnimation || native?.Animations is not null
            || !Enumerable.Range(0, variants.Count).Any(cell => Rules(sequence, cell).Any()))
            return native;
        return (native ?? new NativeSequenceFeatures()) with
        {
            Animations = variants.Select((frames, cell) => new NativeAnimationFeatures(Rules(sequence, cell)
                .Select((rule, index) => ResolveIkRule(rule, index, frames, bones, chains, declared)).ToArray()))
                .ToArray()
        };
    }

    private static StudioAutoLayer[] ResolveLayers(SequenceInput sequence, int frames)
    {
        var result = new List<StudioAutoLayer>();
        foreach (var (layer, inFrames) in sequence.Layers)
        {
            float scale = !inFrames ? 1 : frames > 1 ? 1f / (frames - 1) : 0;
            result.Add(layer with { Start = layer.Start * scale, Peak = layer.Peak * scale, Tail = layer.Tail * scale,
                End = layer.End * scale });
        }
        return result.ToArray();
    }

    private static StudioSequenceActivity ParseActivity(string name, int id, int weight)
    {
        if (name.Length != 0)
            ValidateBoneName(name);
        return new StudioSequenceActivity(name.Length == 0 ? null : name, id, weight);
    }

    private static EventInput ParseFrameEvent(string identity, string frame, string options)
    {
        options = EventBytes(options);
        ValidateEventOptions(options);
        int at = (int)MathF.Round(Number(frame));
        if (int.TryParse(identity, NumberStyles.Integer, CultureInfo.InvariantCulture, out int id)
            || identity.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            && int.TryParse(identity.AsSpan(2), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out id))
            return new EventInput(null, at, id, 0, null, options);
        ValidateBoneName(identity);
        return new EventInput(null, at, 0, 0x400, identity, options);
    }

    private static StudioAnimEvent ResolveEvent(EventInput item, int frames)
    {
        if (item.Cycle is float cycle)
            return new StudioAnimEvent(cycle, item.Id, item.Type, item.Name, item.Options);
        int frame = Math.Clamp(item.Frame!.Value, 0, frames - 1);
        if (frame != item.Frame)
            Note($"event {item.Name ?? item.Id.ToString(CultureInfo.InvariantCulture)} at frame {item.Frame} is outside "
                + $"its sequence of {frames} frames and moves to frame {frame}.");
        return new StudioAnimEvent(frames == 1 ? 0 : (float)frame / (frames - 1),
            item.Id, item.Type, item.Name, item.Options);
    }

    // The event record holds char[256], terminator included.
    // Event options are bytes in the game; they are kept as 1 character per byte, so nothing in them is lost.
    private static string EventBytes(string text) =>
        System.Text.Encoding.Latin1.GetString(System.Text.Encoding.UTF8.GetBytes(text));

    // The options as text for a QC file, or null when only their bytes can say them.
    private static string? EventPlainText(string options)
    {
        try
        {
            string text = new System.Text.UTF8Encoding(false, true)
                .GetString(System.Text.Encoding.Latin1.GetBytes(options));
            return text.Any(character => char.IsControl(character) || character == '"') ? null : text;
        }
        catch (System.Text.DecoderFallbackException)
        {
            return null;
        }
    }

    private static void ValidateEventOptions(string options)
    {
        if (options.Length > 255 || options.Any(value => value is '\0' or > '\u00ff'))
            throw new FormatException("Event options must fit in 255 non-NUL bytes.");
    }
}
