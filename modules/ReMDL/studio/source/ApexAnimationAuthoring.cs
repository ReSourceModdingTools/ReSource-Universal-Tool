using System.Buffers.Binary;
using System.Runtime.ExceptionServices;
using System.Security.Cryptography;
using System.Text.Json;

static partial class StudioCompiler
{
    private static void CompileApexAnimationSources(string input, string output, int jobs, bool rigOnly)
    {
        var (name, source) = ReadQc(input, jobs, allowEmptyGeometry: true);
        WriteOutputs(output, Path.ChangeExtension(name, null)!,
            EmitApexAnimationSources(name, source, rigOnly, jobs: jobs));
    }

    // jobs <= 0 lets the runtime choose the clip-encoding parallelism.
    private static IReadOnlyDictionary<string, byte[]> EmitApexAnimationSources(string name, StudioAsset source,
        bool rigOnly, bool emitRig = true, int jobs = -1)
    {
        ValidateAnimationLayers(source);
        ValidateNativeOwnership(source);
        if (source.StaticProp)
            throw new FormatException("Animation rigs cannot use $staticprop.");
        if (source.Bones.Length is < 1 or > MaxBones)
            throw new FormatException($"Apex Season 3 rigs require 1 to {MaxBones} bones.");
        if (!rigOnly && source.Clips.Length == 0)
            throw new FormatException("Animation compilation requires at least one QC $sequence.");

        // Skeleton, IK, pose-parameter and transition tables use the same v54 writer
        // as RMDL. Geometry, materials, physics and inline sequences are omitted.
        var asset = source with { Corners = [], BodyGroups = [], Materials = [], SkinGroup = null,
            MaterialPaths = [], Collision = null, EmbeddedBvh = null };
        Vector3 min = Vector3.Zero, max = Vector3.Zero;
        foreach (var corner in source.Corners)
        {
            min = Vector3.Min(min, corner.Position);
            max = Vector3.Max(max, corner.Position);
        }
        string stem = Path.ChangeExtension(name, null)!;
        string route = stem + ".rrig";
        if (!route.StartsWith("mdl/", StringComparison.OrdinalIgnoreCase)) route = "mdl/" + route;
        var files = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        if (emitRig)
        {
            var rig = ApexModel(route, asset, [], [], min, max, false, 0, 0, animationRig: true);
            int checksum = BinaryPrimitives.ReadInt32LittleEndian(SHA256.HashData(rig));
            BinaryPrimitives.WriteInt32LittleEndian(rig.AsSpan(8), checksum);
            files.Add(".rrig", rig);
        }
        var parameters = ResolvePoseParameters(asset).Select((axis, id) => (axis.Name, id))
            .ToDictionary(item => item.Name, item => item.id, StringComparer.OrdinalIgnoreCase);
        var layerGuids = AnimationLayerGuids(name, asset.Clips);
        var sequences = new List<object>();
        if (!rigOnly)
        {
            // Clips encode independently into private buffers; results are added in clip order and
            // the first failing clip (by index) is rethrown unwrapped, so output and errors stay deterministic.
            var encoded = new byte[asset.Clips.Length][];
            var boxes = SequenceBoneBoxes(source.Bones, source.Corners);
            var errors = new ExceptionDispatchInfo?[asset.Clips.Length];
            Parallel.For(0, asset.Clips.Length, new ParallelOptions { MaxDegreeOfParallelism = jobs > 0 ? jobs : -1 },
                i =>
                {
                    try
                    {
                        var clip = asset.Clips[i];
                        using var buffer = new ApexBuffer();
                        buffer.Reserve(ApexSeqSize);
                        int x = clip.Blend?.X is { } xAxis ? parameters[xAxis.Name] : -1;
                        int y = clip.Blend?.Y is { } yAxis ? parameters[yAxis.Name] : -1;
                        WriteApexClip(buffer, 0, asset.Bones, asset.IkChains?.Length ?? 0, clip, boxes, x, y, asset.Transitions, layerGuids,
                            parameters);
                        encoded[i] = buffer.ToArray();
                    }
                    catch (Exception error)
                    {
                        errors[i] = ExceptionDispatchInfo.Capture(error);
                    }
                });
            Array.Find(errors, error => error is not null)?.Throw();
            for (int i = 0; i < asset.Clips.Length; i++)
            {
                var clip = asset.Clips[i];
                // Numeric route suffixes avoid collisions and unsafe sequence-label paths.
                string suffix = $".sequence-{i:D3}.rseq";
                files.Add(suffix, encoded[i]);
                sequences.Add(new { index = i, name = clip.Name, path = Path.GetFileName(stem) + suffix,
                    fps = clip.Fps, frames = clip.Frames.Length, loop = clip.Loop,
                    assetPath = AnimationSequenceRoute(name, i), guid = layerGuids[clip.Name].ToString("X16"),
                    dependencies = (clip.Layers ?? []).Select(layer => new { sequence = layer.Sequence,
                        guid = ResolveLayerGuid(layer.Sequence, layerGuids).ToString("X16") }).ToArray() });
            }
        }
        files.Add(".animations.json", JsonSerializer.SerializeToUtf8Bytes(new {
            schema = "resource-apex-animation-sources-v1", target = "apex-s3",
            rig = Path.GetFileName(stem) + ".rrig", rigWritten = emitRig, sequences
        }, new JsonSerializerOptions { WriteIndented = true }));
        return files;
    }
}
