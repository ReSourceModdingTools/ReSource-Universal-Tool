// Pointer-clean native procedure layouts reuse the retained resource_model.rigs
// mappings. Credits: r-ex/RSX.
using System.Buffers.Binary;
using System.Text;
using System.Text.Json;

sealed record NativeBoneProcedure(int Type, byte[] Data, int Flags = 4);
sealed record NativeNamedProcedure(string Bone, NativeBoneProcedure Procedure);
sealed record NativeAttachment(string Name, string Bone, float[] Matrix, int Flags = 0);
sealed record NativeRigFeatures(NativeNamedProcedure[]? Procedures = null, NativeAttachment[]? Attachments = null);

static partial class StudioCompiler
{
    // Exported transforms accumulate round-off across matrix / angle conversions.
    private static bool EquivalentAttachment(NativeAttachment a, NativeAttachment b) =>
        a.Bone.Equals(b.Bone, StringComparison.OrdinalIgnoreCase) && a.Flags == b.Flags
        && a.Matrix.Length == b.Matrix.Length
        && a.Matrix.Zip(b.Matrix).All(pair => MathF.Abs(pair.First - pair.Second) <= 1e-5f);

    private static NativeAttachment[] MergeNativeAttachments(StudioAsset first, StudioAsset second)
    {
        var merged = new Dictionary<string, NativeAttachment>(StringComparer.OrdinalIgnoreCase);
        foreach (var attachment in (first.Attachments ?? []).Concat(second.Attachments ?? []))
        {
            if (merged.TryGetValue(attachment.Name, out var previous) &&
                !EquivalentAttachment(previous, attachment))
                throw new FormatException("Conflicting appended attachment definitions.");
            merged[attachment.Name] = attachment;
        }
        return merged.Values.ToArray();
    }
    private static StudioBone[] RemapNativeBoneProcedures(StudioAsset first, StudioAsset second, StudioBone[] bones,
        NativeAttachment[] attachments)
    {
        var result = bones.Select(bone => bone with { Procedure = null }).ToArray();
        foreach (var source in new[] { first, second })
        {
            int[] map = BoneRemap(source.Bones, bones);
            int MapBone(int old) => (uint)old < map.Length
                ? map[old] : throw new FormatException("Procedural bone references an absent source bone.");
            for (int i = 0; i < source.Bones.Length; i++)
            {
                if (source.Bones[i].Procedure is not { } native) continue;
                byte[] data = (byte[])native.Data.Clone();
                void Bone(int field) => BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(field),
                    MapBone(BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(field))));
                switch (native.Type)
                {
                    case 1: case 2: Bone(0); break;
                    case 3: Bone(0); Bone(4); break;
                    case 4:
                        Bone(0); int index = BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(4));
                        if ((uint)index >= (source.Attachments?.Length ?? 0))
                            throw new FormatException("Missing source procedural attachment.");
                        string attachment = source.Attachments![index].Name;
                        int target = Array.FindIndex(attachments,
                            value => value.Name.Equals(attachment, StringComparison.OrdinalIgnoreCase));
                        if (target < 0)
                            throw new FormatException("Procedural attachment is absent from the merged rig.");
                        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(4), target); break;
                    case 5:
                        int jiggleBone = MapBone(data[1]);
                        if ((uint)jiggleBone > byte.MaxValue)
                            throw new FormatException("Merged jiggle bone index exceeds the native byte field.");
                        data[1] = (byte)jiggleBone; break;
                    case 6:
                        Bone(16); Bone(36); int count = BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(40));
                        for (int j = 0; j < count; j++) Bone(48 + j * 36); break;
                }
                var procedure = native with { Data = data }; int owner = map[i];
                if (result[owner].Procedure is { } previous && (previous.Type != procedure.Type
                    || previous.Flags != procedure.Flags || !previous.Data.SequenceEqual(data)))
                    throw new FormatException("Conflicting appended procedural bone definitions.");
                result[owner] = result[owner] with { Procedure = procedure };
            }
        }
        return result;
    }
    private static NativeSequenceFeatures? RemapNativeSequence(NativeSequenceFeatures? native, int[] map,
        int chainBase, int chains)
    {
        if (native is null) return null;
        // Negative bones are "none" sentinels; any other index must exist in the source skeleton.
        int MapBone(int bone) => bone < 0 ? bone : bone < map.Length
            ? map[bone] : throw new FormatException("Native sequence references an absent source bone.");
        return native with {
            WeightFixups = native.WeightFixups?.Select(value => value with { Bone = MapBone(value.Bone) }).ToArray(),
            Animations = native.Animations?.Select(animation => animation with {
                IkRules = animation.IkRules?.Select(rule => rule with { Bone = MapBone(rule.Bone),
                    Chain = checked(rule.Chain + chainBase),
                    Slot = (uint)rule.Slot < chains ? checked(rule.Slot + chainBase) : rule.Slot }).ToArray()
            }).ToArray()
        };
    }
    // Source mstudiojigglebone_t fields, normalized to the S3 procedure
    // representation used by both writers (bone byte and tip friction).
    private static NativeNamedProcedure ParseJiggle(string[] fields, StudioBone[] bones)
    {
        if (fields.Length < 2) throw new FormatException("$jigglebone requires a bone name.");
        int bone = Array.FindIndex(bones, b => b.Name.Equals(fields[1], StringComparison.OrdinalIgnoreCase));
        if ((uint)bone > byte.MaxValue) throw new FormatException($"Invalid jiggle bone '{fields[1]}'.");
        byte[] data = new byte[124];
        data[1] = (byte)bone;
        void Set(int at, float value) => BinaryPrimitives.WriteSingleLittleEndian(data.AsSpan(at), value);
        Set(4, 10);
        Set(16, 100); Set(24, 100); Set(32, 100);
        int i = 2;
        string Read() => i < fields.Length ? fields[i++].ToLowerInvariant()
            : throw new FormatException("Incomplete jiggle bone parameters.");
        float Angle() => Number(Read()) * (MathF.PI / 180);
        var seen = new HashSet<string>();
        while (i < fields.Length)
        {
            string mode = Read();
            if (mode == "has_base_spring" && (data[0] & 64) == 0)
                data[0] |= 64;
            else if ((data[0] & 3) == 0 && mode is "is_flexible" or "is_rigid")
                data[0] |= (byte)(mode == "is_flexible" ? 33 : 34);
            else throw new FormatException($"Invalid or repeated jiggle mode '{mode}'.");
            if (Read() != OpenBrace) throw new FormatException("Expected jiggle parameter block.");
            while (Read() is var key && key != CloseBrace)
            {
                if (!seen.Add(key)) throw new FormatException($"Repeated jiggle parameter '{key}'.");
                if (key == "allow_length_flex") { data[0] &= 0xdf; continue; }
                if (key == "angle_constraint") { data[0] |= 16; Set(40, Angle()); continue; }
                if (key is "yaw_constraint" or "pitch_constraint")
                {
                    bool yaw = key == "yaw_constraint";
                    data[0] |= (byte)(yaw ? 4 : 8);
                    float min = Angle(), max = Angle();
                    if (min > max) throw new FormatException("Reversed jiggle constraint.");
                    Set(yaw ? 44 : 60, min); Set(yaw ? 48 : 64, max);
                    continue;
                }
                int at = key switch
                {
                    "length" => 4, "tip_mass" => 8, "tip_friction" => 12,
                    "yaw_stiffness" => 16, "yaw_damping" => 20,
                    "pitch_stiffness" => 24, "pitch_damping" => 28,
                    "along_stiffness" => 32, "along_damping" => 36,
                    "yaw_friction" => 52, "yaw_bounce" => 56,
                    "pitch_friction" => 68, "pitch_bounce" => 72,
                    "base_mass" => 76, "stiffness" => 80, "damping" => 84,
                    "left_constraint" => 88, "left_friction" => 96,
                    "up_constraint" => 100, "up_friction" => 108,
                    "forward_constraint" => 112, "forward_friction" => 120,
                    _ => throw new FormatException($"Unsupported jiggle parameter '{key}'.")
                };
                Set(at, Number(Read()));
                if (at is 88 or 100 or 112) Set(at + 4, Number(Read()));
            }
        }
        return new(fields[1], new NativeBoneProcedure(5, data));
    }

    private static StudioAsset ApplyNativeRig(StudioAsset asset, NativeRigFeatures features)
    {
        var bones = (StudioBone[])asset.Bones.Clone();
        var seen = new HashSet<int>();
        foreach (var item in features.Procedures ?? [])
        {
            int bone = Array.FindIndex(bones,
                value => value.Name.Equals(item.Bone, StringComparison.OrdinalIgnoreCase));
            if (bone < 0 || bones[bone].Procedure is not null || !seen.Add(bone))
                throw new FormatException("Unknown or repeated procedural bone.");
            bones[bone] = bones[bone] with { Procedure = item.Procedure };
        }
        var result = asset with { Bones = bones, Attachments = features.Attachments ?? asset.Attachments };
        foreach (var bone in bones) if (bone.Procedure is { } procedure)
            ValidateBoneProcedure(procedure, bones.Length, result.Attachments?.Length ?? 0);
        return result;
    }
    private static void ValidateBoneProcedure(NativeBoneProcedure procedure, int bones, int attachments)
    {
        var data = ModelInput.FromBytes(procedure.Data);
        void Bone(int index)
        {
            if ((uint)index >= bones) throw new FormatException("Procedure references an absent bone.");
        }
        void Finite(int offset, int count) =>
            NativeFinite(Enumerable.Range(0, count).Select(i => data.F32(offset + 4 * i)));
        // The payload size is checked before any field is read, so every read stays inside the owned bytes.
        void Size(long required)
        {
            if (procedure.Data.Length != required)
                throw new FormatException("Procedure payload has unowned bytes or is truncated.");
        }
        switch (procedure.Type)
        {
            case 1:
                Size(176); Bone(data.I32(0));
                if ((uint)data.I32(4) > 2) throw new FormatException("Axis interpolation axis must be 0..2.");
                Finite(8, 42); break;
            case 2:
                if (procedure.Data.Length < 12) Size(12);
                Bone(data.I32(0)); int count = data.I32(4);
                if (count < 1 || data.I32(8) != 12)
                    throw new FormatException("Invalid normalized quaternion trigger table.");
                Size(12 + count * 48L); Finite(12, count * 12); break;
            case 3:
            case 4:
                Size(44); Bone(data.I32(0));
                if (procedure.Type == 3) Bone(data.I32(4));
                else if ((uint)data.I32(4) >= attachments)
                    throw new FormatException("Aim-at-attachment references an absent attachment.");
                Finite(8, 9); break;
            case 5:
                Size(124);
                if ((data.U8(0) & ~127) != 0 || data.U16(2) != 0)
                    throw new FormatException("Invalid S3 jiggle flags or padding.");
                Bone(data.U8(1)); Finite(4, 30); break;
            case 6:
                if (procedure.Data.Length < 48) Size(48);
                Bone(data.I32(16)); Bone(data.I32(36)); int targets = data.I32(40);
                if (targets < 0 || data.I32(44) != (targets == 0 ? 0 : 48))
                    throw new FormatException("Invalid normalized twist target table.");
                Size(48 + targets * 36L); Finite(4, 3); Finite(20, 4);
                for (int i = 0; i < targets; i++) { Bone(data.I32(48 + 36 * i)); Finite(52 + 36 * i, 8); }
                break;
            case 7: Size(0); break;
            default: throw new FormatException("Unknown native procedural bone type.");
        }
    }
    private static NativeBoneProcedure? ReadBoneProcedure(ModelInput model, int bone, int version, int bones,
        int attachments)
    {
        int fields = version == 54 ? 0x94 : 0xb8;
        int flags = model.I32(bone + fields), type = model.I32(bone + fields + 4);
        int relative = model.I32(bone + fields + 8);
        if (type == 0) return null;
        int start = checked(bone + relative); byte[] data;
        if (type == 7)
        {
            if (relative != 0) throw new FormatException("Twist slave has unexpected procedure data.");
            data = [];
        }
        else
        {
            if (relative == 0) throw new FormatException("Missing procedural bone descriptor.");
            int size = type switch { 1 => 176, 2 => 12, 3 or 4 => 44, 5 => version == 54 ? 124 : 120, 6 => 48,
                _ => throw new FormatException("Unknown native procedure type.") };
            data = model.CopyBytes(start, size);
            if (type == 2)
            {
                // Trigger and target counts are bounded by the model bytes they must occupy.
                int count = model.I32(start + 4);
                if (count < 1 || count > model.Length / 48)
                    throw new FormatException("Invalid procedural quaternion trigger count.");
                data = [.. data, .. model.CopyBytes(checked(start + model.I32(start + 8)), count * 48)];
                BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(8), 12);
            }
            if (type == 6)
            {
                int count = model.I32(start + 40);
                if (count < 0 || count > model.Length / 36) throw new FormatException("Invalid twist target count.");
                if (count != 0)
                    data = [.. data, .. model.CopyBytes(checked(start + model.I32(start + 44)), count * 36)];
                BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(44), count == 0 ? 0 : 48);
            }
            if (type == 5 && version == 53)
            {
                if (model.U32(start) > 127) throw new FormatException("Unsupported Source jiggle flags.");
                data = [(byte)model.U32(start), checked((byte)((bone - model.I32(0xa4)) / 244)), 0, 0,
                    .. model.CopyBytes(start + 4, 8), 0, 0, 0, 0, .. model.CopyBytes(start + 12, 108)];
            }
        }
        var procedure = new NativeBoneProcedure(type, data, flags & ~0x7ff00);
        ValidateBoneProcedure(procedure, bones, attachments); return procedure;
    }
    private static void WriteApexBoneProcedures(ApexBuffer model, StudioAsset asset, int table, bool animationRig,
        int[] linearBlocks)
    {
        var ik = CollectIkBones(asset.Bones, asset.IkChains);
        int[] usage = BoneUsage(asset);
        var jiggle = new List<int>();
        for (int i = 0; i < asset.Bones.Length; i++)
        {
            if (asset.Bones[i].Procedure is not { } procedure || animationRig && procedure.Type == 5) continue;
            ValidateBoneProcedure(procedure, asset.Bones.Length, asset.Attachments?.Length ?? 0);
            int bone = table + 184 * i;
            int flags = 0x400 | procedure.Flags | usage[i]
                | (ik[i] ? 0x20 : 0);
            model.Int(bone + 0x94, flags); model.Int(bone + 0x98, procedure.Type);
            if (procedure.Data.Length != 0) model.Int(bone + 0x9c, NativeBytes(model, procedure.Data) - bone);
            if (linearBlocks.Length != 0) model.Int(linearBlocks[0] + i * 4, flags);
            if (procedure.Type == 5 && (procedure.Flags & 4) != 0) jiggle.Add(i);
        }
        if (jiggle.Count == 0) return;
        if (jiggle.Count > 128) throw new FormatException("S3 supports up to 128 signed jiggle lookup entries.");
        int list = model.Reserve(jiggle.Count), lookup = model.Reserve(asset.Bones.Length);
        for (int i = 0; i < asset.Bones.Length; i++) model.Byte(lookup + i, 255);
        for (int i = 0; i < jiggle.Count; i++)
        {
            model.Byte(list + i, (byte)jiggle[i]);
            model.Byte(lookup + jiggle[i], (byte)i);
        }
        model.Int(0x198, jiggle.Count); model.Int(0x19c, list); model.Int(0x1a0, lookup);
        model.Align(4);
    }
    private static void WriteTfBoneProcedures(TfBuffer model, StudioAsset asset, int table)
    {
        var ik = CollectIkBones(asset.Bones, asset.IkChains);
        int[] usage = BoneUsage(asset);
        for (int i = 0; i < asset.Bones.Length; i++)
        {
            if (asset.Bones[i].Procedure is not { } procedure) continue;
            ValidateBoneProcedure(procedure, asset.Bones.Length, asset.Attachments?.Length ?? 0);
            byte[] data = procedure.Data;
            if (procedure.Type == 5)
            {
                if (BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(12)) != 0)
                    throw new FormatException("TF|2 jiggle has no S3 tip-friction field; it cannot be discarded.");
                data = [data[0], 0, 0, 0, .. data.AsSpan(4, 8), .. data.AsSpan(16)];
            }
            int bone = table + 244 * i;
            model.Int(bone + 0xb8, 0x3fc00 | procedure.Flags
                | usage[i] | (ik[i] ? 0x20 : 0));
            model.Int(bone + 0xbc, procedure.Type);
            if (data.Length != 0)
            {
                model.Align(4);
                model.Int(bone + 0xc0, model.Append(data) - bone);
            }
        }
    }
    private static void WriteNativeAttachments(StudioAsset asset, Func<int,int> reserve, Action<int,int> integer,
        Action<int,float> scalar, Func<string,int> text, int version)
    {
        var attachments = asset.Attachments ?? []; if (attachments.Length == 0) return;
        int stride = version == 54 ? 60 : 92, table = reserve(checked(stride * attachments.Length));
        integer(0xf4, attachments.Length); integer(0xf8, table);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < attachments.Length; i++)
        {
            var attachment = attachments[i];
            // Shipped models have attachments without a name; this file, unlike a QC line, can hold them.
            if (attachment.Name.Length != 0) ValidateBoneName(attachment.Name);
            // A repeated name is valid native data. The game takes the first one, and the rest keep their numbers.
            names.Add(attachment.Name);
            int bone = Array.FindIndex(asset.Bones,
                item => item.Name.Equals(attachment.Bone, StringComparison.OrdinalIgnoreCase));
            if (bone < 0) throw new FormatException(
                $"$attachment {attachment.Name} is on bone {attachment.Bone}, which the model does not have.");
            NativeArray(attachment.Matrix, 12); int row = table + stride * i;
            integer(row, text(attachment.Name) - row); integer(row + 4, attachment.Flags); integer(row + 8, bone);
            for (int j = 0; j < 12; j++) scalar(row + 12 + j * 4, attachment.Matrix[j]);
        }
    }
    private static NativeAttachment[] ReadNativeAttachments(ModelInput model, int version, StudioBone[] bones)
    {
        int count = model.I32(0xf4), table = model.I32(0xf8), stride = version == 54 ? 60 : 92;
        // The count is bounded by the rows the model can actually hold.
        if (count < 0 || count > model.Length / stride) throw new FormatException("Invalid attachment count.");
        model.Check(count == 0 ? 0 : table, count * stride); var result = new NativeAttachment[count];
        for (int i = 0; i < count; i++)
        {
            int row = table + stride * i, bone = model.I32(row + 8);
            if ((uint)bone >= bones.Length) throw new FormatException("Invalid attachment bone.");
            if (version == 53)
                for (int j = 60; j < 92; j += 4)
                    if (model.I32(row + j) != 0)
                        throw new FormatException("Source attachment has unsupported nonzero reserved data.");
            result[i] = new NativeAttachment(model.CString(checked(row + model.I32(row))), bones[bone].Name,
                Enumerable.Range(0, 12).Select(j => model.F32(row + 12 + j * 4)).ToArray(), model.I32(row + 4));
        }
        return result;
    }
    private static void AppendNativeRigQc(StringBuilder qc, Dictionary<string,byte[]> files, string stem,
        StudioBone[] bones, NativeAttachment[] attachments)
    {
        var procedures = bones.Where(bone => bone.Procedure is not null)
            .Select(bone => new NativeNamedProcedure(bone.Name, bone.Procedure!)).ToArray();
        if (procedures.Length == 0 && attachments.Length == 0) return;
        files.Add(".native-rig.json", JsonSerializer.SerializeToUtf8Bytes(
            new NativeRigFeatures(procedures, attachments), new JsonSerializerOptions { WriteIndented = true }));
        qc.Append($"$native-rig \"{stem}.native-rig.json\"\n");
    }
    private static void ValidateNativeOwnership(StudioAsset asset)
    {
        foreach (var clip in asset.Clips)
        {
            int cells = (clip.Blend?.Width ?? 1) * (clip.Blend?.Height ?? 1);
            if (clip.Native?.Animations is { } variants && variants.Length != cells)
                throw new FormatException("Native animation metadata must have one entry per blend cell.");
            foreach (var animation in clip.Native?.Animations ?? [])
                foreach (var rule in animation.IkRules ?? [])
                    if ((uint)rule.Chain >= (asset.IkChains?.Length ?? 0))
                        throw new FormatException("Sampled IK rule references an absent IK chain.");
        }
    }
}
