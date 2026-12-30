using System.Text.Json;

static partial class StudioCompiler
{
    private sealed record SequenceMetadataReport(int Index, string Name, StudioSequenceActivity? Activity,
        StudioActivityModifier[] Modifiers, StudioAnimEvent[] Events, SequenceBoneWeight[]? BoneWeights);
    private sealed record SequenceBoneWeight(string Bone, float Weight);

    private static void InspectSequenceMetadata(string path, string? rigPath)
    {
        var model = ModelInput.Open(path);
        string extension = Path.GetExtension(path).ToLowerInvariant();
        int version;
        int count;
        int table;
        int stride;
        string[]? bones = null;
        if (extension == ".rseq")
        {
            version = 54;
            count = 1;
            table = 0;
            stride = 208;
            if (rigPath is not null)
            {
                bones = ReadApexRig(LocalPath(rigPath)).Select(bone => bone.Name).ToArray();
                CheckApexSequenceRig(model, bones.Length);
            }
        }
        else
        {
            if (rigPath is not null)
                throw new FormatException("--rig is only needed for loose Apex Season 3 RSEQ.");
            version = extension switch
            {
                ".mdl" => 53,
                ".rmdl" => 54,
                _ => throw new FormatException("Sequence metadata expects an MDL, RMDL or Apex Season 3 RSEQ.")
            };
            ValidateModelLayout(model, version);
            if (model.I32(0x50) != model.Length)
                throw new FormatException($"{Path.GetFileName(path)} is cut off or has extra bytes: its header says "
                    + $"{model.I32(0x50)} bytes and the file has {model.Length}.");
            int headerBytes = version == 53 ? 0x2cc : 0x224;
            model.Check(0, headerBytes);
            stride = version == 53 ? 232 : 208;
            count = model.I32(0xc0);
            if (count < 0 || count > model.Length / stride)
                throw new FormatException("Invalid local sequence count.");
            table = count == 0 ? 0 : model.I32(0xc4);
            if (count != 0 && table < headerBytes)
                throw new FormatException("Invalid local sequence table offset.");
            int boneCount = model.I32(0xa0);
            int boneTable = model.I32(0xa4);
            if (boneCount is < 0 or > MaxBones || (boneCount != 0 && boneTable < headerBytes))
                throw new FormatException("Invalid model bone table.");
            int boneStride = version == 53 ? 244 : 184;
            model.Check(boneCount == 0 ? 0 : boneTable, boneCount * boneStride);
            bones = new string[boneCount];
            for (int i = 0; i < bones.Length; i++)
            {
                int bone = boneTable + i * boneStride;
                bones[i] = model.CString(checked(bone + model.I32(bone)));
            }
        }
        model.Check(table, count * stride);
        var entries = new SequenceMetadataReport[count];
        for (int i = 0; i < entries.Length; i++)
        {
            int row = table + i * stride;
            string name = model.CString(checked(row + model.I32(row + 4)));
            var (activity, modifiers, events) = ReadSequenceLabels(model, version, row);
            SequenceBoneWeight[]? reportWeights = null;
            if (bones is not null)
            {
                var weights = version == 53 ? TfReadSequenceWeights(model, row, bones.Length)
                    : ReadApexSequenceWeights(model, row, bones.Length, name);
                reportWeights = new SequenceBoneWeight[bones.Length];
                for (int b = 0; b < bones.Length; b++)
                    reportWeights[b] = new SequenceBoneWeight(bones[b], weights?[b] ?? 1);
            }
            entries[i] = new SequenceMetadataReport(i, name, activity, modifiers, events, reportWeights);
        }

        Console.WriteLine(JsonSerializer.Serialize(entries, new JsonSerializerOptions
        {
            WriteIndented = true,
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase
        }));
    }
}
