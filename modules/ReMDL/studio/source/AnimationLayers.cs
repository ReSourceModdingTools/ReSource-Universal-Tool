using System.Globalization;

static partial class StudioCompiler
{
    private static string AnimationSequenceRoute(string model, int index)
    {
        string stem = Path.ChangeExtension(model.Replace('\\', '/'), null)!;
        if (stem.StartsWith("mdl/", StringComparison.OrdinalIgnoreCase)) stem = stem[4..];
        return $"animseq/{stem}.sequence-{index:D3}.rseq";
    }

    private static Dictionary<string, ulong> AnimationLayerGuids(string model, StudioClip[] clips) =>
        clips.Select((clip, index) => (clip.Name, Guid: ApexMaterialGuid(AnimationSequenceRoute(model, index))))
            .ToDictionary(item => item.Name, item => item.Guid, StringComparer.OrdinalIgnoreCase);

    private static ulong ResolveLayerGuid(string sequence, IReadOnlyDictionary<string, ulong>? routes)
    {
        if (routes is not null && routes.TryGetValue(sequence, out ulong guid)) return guid;
        if (sequence.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
            && ulong.TryParse(sequence.AsSpan(2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out guid)
            && guid != 0)
            return guid;
        throw new FormatException($"Autolayer references unknown sequence {sequence}.");
    }

    private static void ValidateAnimationLayers(StudioAsset asset)
    {
        ValidateNativeOwnership(asset);
        var clips = asset.Clips.ToDictionary(clip => clip.Name, StringComparer.OrdinalIgnoreCase);
        var parameters = ResolvePoseParameters(asset)
            .ToDictionary(parameter => parameter.Name, StringComparer.OrdinalIgnoreCase);
        var active = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var done = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        void Visit(StudioClip clip)
        {
            if (!float.IsFinite(clip.FadeIn) || !float.IsFinite(clip.FadeOut) || clip.FadeIn < 0 || clip.FadeOut < 0)
                throw new FormatException("Sequence fades must be finite nonnegative durations.");
            if (done.Contains(clip.Name)) return;
            if (!active.Add(clip.Name)) throw new FormatException("Cyclic animation layers are not supported.");
            foreach (var layer in clip.Layers ?? [])
            {
                if (!float.IsFinite(layer.Start) || !float.IsFinite(layer.Peak) || !float.IsFinite(layer.Tail)
                    || !float.IsFinite(layer.End) || layer.Start > layer.Peak || layer.Peak > layer.Tail
                    || layer.Tail > layer.End)
                    throw new FormatException(
                        "Autolayer envelope must have finite ordered start/peak/tail/end values.");
                if (layer.Pose is { } pose)
                {
                    if (!parameters.ContainsKey(pose))
                        throw new FormatException($"Unknown layer pose parameter {pose}.");
                }
                else if ((layer.Flags & 0x4000) != 0 || layer.Start < 0 || layer.End > 1)
                    throw new FormatException(
                        "Cycle layers need an envelope in [0,1]; pose layers need a pose parameter.");
                if (clips.TryGetValue(layer.Sequence, out var target)) Visit(target);
                else ResolveLayerGuid(layer.Sequence, null);
            }
            active.Remove(clip.Name); done.Add(clip.Name);
        }
        foreach (var clip in asset.Clips) Visit(clip);
    }

    private static void WriteApexLayers(ApexBuffer buffer, int sequence, StudioClip clip,
        IReadOnlyDictionary<string, ulong>? routes, IReadOnlyDictionary<string, int>? parameters)
    {
        if (clip.Layers is not { Length: > 0 } layers) return;
        buffer.Align(8);
        int table = buffer.Reserve(layers.Length * 32);
        buffer.Int(sequence + 0x94, layers.Length);
        buffer.Int(sequence + 0x98, table - sequence);
        for (int i = 0; i < layers.Length; i++)
        {
            var layer = layers[i]; int row = table + 32 * i;
            buffer.ULong(row, ResolveLayerGuid(layer.Sequence, routes));
            int pose = layer.Pose is null ? -1
                : parameters is not null && parameters.TryGetValue(layer.Pose, out int id)
                    ? id : throw new FormatException("Missing autolayer pose parameter.");
            buffer.Int(row + 8, pose);
            buffer.Int(row + 12, unchecked((int)(layer.Flags | (pose < 0 ? 0u : 0x4000u))));
            buffer.Float(row + 16, layer.Start); buffer.Float(row + 20, layer.Peak);
            buffer.Float(row + 24, layer.Tail); buffer.Float(row + 28, layer.End);
        }
    }

    private static void WriteTfLayers(TfBuffer buffer, int sequence, StudioClip clip, StudioAsset asset)
    {
        if (clip.Layers is not { Length: > 0 } layers) return;
        var parameters = ResolvePoseParameters(asset);
        buffer.Align(4);
        int table = buffer.Reserve(layers.Length * 24);
        buffer.Int(sequence + 0x94, layers.Length); buffer.Int(sequence + 0x98, table - sequence);
        for (int i = 0; i < layers.Length; i++)
        {
            var layer = layers[i]; int row = table + 24 * i;
            int target = Array.FindIndex(asset.Clips,
                value => value.Name.Equals(layer.Sequence, StringComparison.OrdinalIgnoreCase));
            if (target < 0)
                throw new FormatException("TF2 autolayers need a local named sequence, not an external GUID.");
            int pose = layer.Pose is null ? -1 : Array.FindIndex(parameters,
                value => value.Name.Equals(layer.Pose, StringComparison.OrdinalIgnoreCase));
            buffer.Short(row, checked((ushort)target)); buffer.Short(row + 2, unchecked((ushort)pose));
            buffer.Int(row + 4, unchecked((int)(layer.Flags | (pose < 0 ? 0u : 0x4000u))));
            buffer.Float(row + 8, layer.Start); buffer.Float(row + 12, layer.Peak);
            buffer.Float(row + 16, layer.Tail); buffer.Float(row + 20, layer.End);
        }
    }

    private static StudioAutoLayer[] ReadAnimationLayers(ModelInput model, int version, int sequence, ModelInput rig)
    {
        int count = model.I32(sequence + 0x94);
        int stride = version == 54 ? 32 : 24;
        if (count < 0 || (long)count * stride > model.Length) throw new FormatException("Invalid animation layer count.");
        if (count == 0) return [];
        int table = checked(sequence + model.I32(sequence + 0x98));
        model.Check(table, count * stride);
        var parameters = ReadPoseParameters(rig, version);
        var layers = new StudioAutoLayer[count];
        for (int i = 0; i < count; i++)
        {
            int row = table + stride * i;
            string target;
            int pose; uint flags; int times;
            if (version == 54)
            {
                target = $"0x{model.U64(row):X16}"; pose = model.I32(row + 8);
                flags = model.U32(row + 12); times = row + 16;
            }
            else
            {
                int index = model.U16(row);
                if (index >= model.I32(0xc0)) throw new FormatException("Invalid autolayer sequence index.");
                int descriptor = checked(model.I32(0xc4) + index * 232);
                target = model.CString(checked(descriptor + model.I32(descriptor + 4)));
                pose = (short)model.U16(row + 2); flags = model.U32(row + 4); times = row + 8;
            }
            string? poseName = null;
            if ((flags & 0x4000) != 0)
                poseName = (uint)pose < parameters.Length ? parameters[pose].Name
                    : throw new FormatException("Invalid autolayer pose index.");
            layers[i] = new StudioAutoLayer(target, poseName, flags, model.F32(times), model.F32(times + 4),
                model.F32(times + 8), model.F32(times + 12));
        }
        return layers;
    }
}
