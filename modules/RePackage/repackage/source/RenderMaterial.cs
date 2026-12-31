using System.Globalization;
using System.Text.Json;

internal static partial class RenderAssets
{
    private static readonly string[] MaterialFamilies =
        ["rgdu", "rgdp", "rgdc", "sknu", "sknp", "sknc", "wldu", "wldc", "ptcu", "ptcs", "rgbs"];

    private const uint SkinModFlag = 0x2000;

    private static readonly string[] LegacyMaterialFamilies = ["skn", "fix", "wld", "gen", "rgd", "legacy"];

    private static readonly string[] MaterialReferences =
    [
        "depthShadowMaterial", "depthPrepassMaterial", "depthVSMMaterial",
        "depthShadowTightMaterial", "colpassMaterial", "shaderSet"
    ];

    internal static IEnumerable<(JsonElement Reference, string Type, string Extension)> MaterialDependencies(AssetInput input)
    {
        JsonElement meta = ReadSidecar(input, true);
        JsonElement textures = Option(input, meta, "textures");
        IEnumerable<JsonElement> textureReferences = textures.ValueKind switch
        {
            JsonValueKind.Array => textures.EnumerateArray(),
            JsonValueKind.Object => textures.EnumerateObject().Select(property => property.Value),
            JsonValueKind.Undefined or JsonValueKind.Null => [],
            _ => throw new InvalidDataException($"Textures in '{input.Path}' must be an array or object.")
        };
        foreach (var texture in textureReferences)
            yield return (texture, "txtr", ".dds");
        for (int i = 0; i < MaterialReferences.Length - 1; i++)
            if (i != 3 || input.Version != 7)
                yield return (Option(input, meta, MaterialReferences[i]), "matl", ".json");
        yield return (Option(input, meta, "shaderSet"), "shds", ".msw");
        if (input.Version == 8)
            yield return (Option(input, meta, "textureAnimation"), "txan", ".txan");
    }

    private static string MaterialFamily(AssetInput input, JsonElement meta)
    {
        string family = StringValue(Option(input, meta, "shaderType"), "shaderType").ToLowerInvariant();
        if (family.Length != 0)
            return family;
        string route = PartialName(input.Path, "material/");
        int marker = route.LastIndexOf('_');
        string suffix = marker < 0 ? "" : route[(marker + 1)..].ToLowerInvariant();
        // A material of TF|2 stores no family, and the game's own ones (code_private/ui) have none.
        return input.Version != 7 || LegacyMaterialFamilies.Contains(suffix) ? suffix : "";
    }

    internal static bool IsParticleMaterial(AssetInput input) =>
        MaterialFamily(input, ReadSidecar(input, true)) is "ptcu" or "ptcs";

    private static void EncodeMaterial(AssetInput input, PakBuilder builder)
    {
        JsonElement meta = ReadSidecar(input, true);
        bool legacy = input.Version == 7;
        string name = StringValue(Option(input, meta, "name"), "name");
        string family = MaterialFamily(input, meta);
        int familyIndex = Array.IndexOf(legacy ? LegacyMaterialFamilies : MaterialFamilies, family);
        if (familyIndex < 0 && !(legacy && family.Length == 0))
            throw new InvalidDataException($"Unsupported material shader family '{family}' for RPak v{input.Version}.");
        if (name.Length == 0)
            name = PartialName(input.Path, "material/", family.Length == 0 ? "" : "_" + family);
        byte[] nameBytes = NameBytes(name);
        byte[] surface1 = NameBytes(StringValue(Option(input, meta, "surfaceProp"), "surfaceProp", "default"));
        string surface2Name = StringValue(Option(input, meta, "surfaceProp2"), "surfaceProp2");
        byte[] surface2 = NameBytes(surface2Name);

        byte[] header = new byte[legacy ? 208 : 256];
        int shaderSetOffset = legacy ? 144 : 88;
        int textureHandlesOffset = legacy ? 152 : 96;
        int dimensionsOffset = legacy ? 200 : 114;
        int stateOffset = legacy ? 80 : 144;
        int stateStride = legacy ? 32 : 48;
        int flagsOffset = legacy ? 192 : 136;
        Put64(header, 16, input.Guid);
        Put16(header, dimensionsOffset, Dimension("width"));
        Put16(header, dimensionsOffset + 2, Dimension("height"));
        Put16(header, dimensionsOffset + 4, Dimension("depth"));
        if (legacy)
            Put32(header, 170, (uint)Number("samplers", uint.MaxValue, 0x001d0300));
        else
            Put64(header, 120, Number("samplers", ulong.MaxValue, 0x001d0300));
        Put32(header, legacy ? 184 : 128, (uint)Number("features", uint.MaxValue, legacy ? 0x40d33e8fU : 0x1f5a92bdU));
        Put32(header, flagsOffset, (uint)Number("glueFlags", uint.MaxValue));
        Put32(header, flagsOffset + 4, (uint)Number("glueFlags2", uint.MaxValue));
        if (!legacy)
        {
            Put16(header, 240, (ushort)Number("numAnimationFrames", ushort.MaxValue));
            header[242] = (byte)familyIndex;
            header[243] = (byte)Number("uberBufferFlags", byte.MaxValue);
        }

        JsonElement nativeStates = Option(input, meta, "nativeDXStates");
        if (Missing(nativeStates) || (nativeStates.ValueKind == JsonValueKind.Array && nativeStates.GetArrayLength()==0))
        {
            WriteMaterialState(header, stateOffset, legacy, name => Option(input, meta, name));
            header.AsSpan(stateOffset, stateStride).CopyTo(header.AsSpan(stateOffset + stateStride, stateStride));
        }
        else if(nativeStates.ValueKind == JsonValueKind.Array && nativeStates.GetArrayLength()==1 && nativeStates[0].ValueKind == JsonValueKind.Object)
        {
            WriteMaterialState(header, stateOffset, legacy, name => Field(nativeStates[0], name));
            header.AsSpan(stateOffset,stateStride).CopyTo(header.AsSpan(stateOffset+stateStride,stateStride));
        }
        else
        {
            if (nativeStates.ValueKind != JsonValueKind.Array || nativeStates.GetArrayLength() != 2 ||
                nativeStates[0].ValueKind != JsonValueKind.Object || nativeStates[1].ValueKind != JsonValueKind.Object)
                throw new InvalidDataException("Material nativeDXStates requires exactly two state objects.");
            WriteMaterialState(header, stateOffset, legacy, name => Field(nativeStates[0], name));
            WriteMaterialState(header, stateOffset + stateStride, legacy, name => Field(nativeStates[1], name));
        }
        var textures = new SortedDictionary<int, ulong>();
        int definedSlots = 0;
        JsonElement textureInputs = Option(input, meta, "textures");
        if (textureInputs.ValueKind == JsonValueKind.Object)
        {
            foreach (JsonProperty property in textureInputs.EnumerateObject())
            {
                if (!int.TryParse(property.Name, NumberStyles.None, CultureInfo.InvariantCulture, out int slot) || slot > 4095)
                    throw new InvalidDataException($"Invalid material texture slot '{property.Name}'.");
                AddSlot(slot, property.Value);
            }
        }
        else if (textureInputs.ValueKind == JsonValueKind.Array)
        {
            if (textureInputs.GetArrayLength() > 4096)
                throw new InvalidDataException("Material texture array exceeds 4096 slots.");
            int slot = 0;
            foreach (JsonElement value in textureInputs.EnumerateArray())
                AddSlot(slot++, value);
        }
        else if (!Missing(textureInputs))
            throw new InvalidDataException("Material textures require an array or a numeric slot map.");

        int slotCount = Math.Max(1, Math.Max(definedSlots, (int)Number("textureSlotCount", 4096)));
        ulong[] references = new ulong[MaterialReferences.Length];
        ushort culling = Get16(header, stateOffset + (legacy ? 22 : 38));
        for (int i = 0; i < references.Length; i++)
        {
            JsonElement value = Option(input, meta, MaterialReferences[i]);
            references[i] = value.ValueKind == JsonValueKind.Undefined && family.Length != 0 && i < 4 && (!legacy || i != 3)
                ? DefaultDepthMaterial(i, family, culling)
                : OptionalReference(input, value);
        }
        if (Missing(Option(input, meta, "shaderSet")))
            throw new InvalidDataException("A material requires a shaderSet GUID or route.");
        if (input.FindAsset(references[^1]) is AssetInput shaderSet)
        {
            if (shaderSet.Type != "shds")
                throw new InvalidDataException($"Material shaderSet references local {shaderSet.Type} '{shaderSet.Path}'.");
            // Some stock materials store fewer slots than their shaders have. An empty slot more is safe, a missing one is not.
            slotCount = Math.Max(slotCount, ReadShaderSetTextureCount(shaderSet));
        }
        int handlesOffset = Align(nameBytes.Length, 8);
        int streamsOffset = handlesOffset + slotCount * 8;
        int surface1Offset = streamsOffset + slotCount * 8;
        int surface2Offset = surface1Offset + surface1.Length;
        var namesAndHandles = new byte[surface2Offset + (surface2Name.Length == 0 ? 0 : surface2.Length)];
        nameBytes.CopyTo(namesAndHandles, 0);
        surface1.CopyTo(namesAndHandles, surface1Offset);
        if (surface2Name.Length != 0)
            surface2.CopyTo(namesAndHandles, surface2Offset);

        string uberPath = StringValue(Option(input, meta, "uber"), "uber");
        if (uberPath.Length != 0 && !uberPath.EndsWith(".uber", StringComparison.OrdinalIgnoreCase))
            uberPath += ".uber";
        if (uberPath.Length == 0)
            uberPath = StringValue(Option(input, meta, "uberPath"), "uberPath", Path.ChangeExtension(input.Path, ".uber"));
        if (new FileInfo(input.Resolve(uberPath)).Length > System.Array.MaxLength - 32)
            throw new InvalidDataException("Material Uber payload and descriptor exceed array extent.");
        byte[] uber = input.Read(uberPath);
        // A material can stand in for another one on every entity that has a skin mod of this name.
        ulong skinModBase = OptionalReference(input, Option(input, meta, "skinModBase"));
        string skinMod = StringValue(Option(input, meta, "skinMod"), "skinMod");
        if ((skinModBase != 0) != (skinMod.Length != 0))
            throw new InvalidDataException($"'{input.Path}' needs both a skin mod and the material that it replaces, or neither.");
        if (legacy && skinModBase != 0)
            throw new InvalidDataException("MATL v12 has no skin mods.");
        int uberOffset = skinModBase != 0 ? 32 : 16;
        // Even a zero-length payload needs an addressable relocation target.
        byte[] cpu = new byte[uberOffset + Math.Max(1, uber.Length)];
        Put32(cpu, 8, (uint)uber.Length);
        Put32(cpu, 12, (uint)Number("uberVersion", uint.MaxValue, 3));
        uber.CopyTo(cpu, uberOffset);
        if (skinModBase != 0)
        {
            ushort mod = (ushort)AssetGuid.Hash(skinMod);
            builder.AddSkinMod(input.Guid, skinModBase, mod);
            Put64(cpu, 16, skinModBase);
            Put16(cpu, 24, mod);
            Put32(header, flagsOffset, (uint)Number("glueFlags", uint.MaxValue) | SkinModFlag);
        }

        ulong textureAnimation = OptionalReference(input, Option(input, meta, "textureAnimation"));
        if (legacy && (references[3] != 0 || textureAnimation != 0 ||
            Number("numAnimationFrames", ushort.MaxValue) != 0 || Number("uberBufferFlags", byte.MaxValue) != 0))
            throw new InvalidDataException("MATL v12 does not store a tight-shadow pass, texture animation, animation-frame count or Uber buffer flags.");

        ushort headerPage = builder.AddPage(header, 0, 16);
        ushort namesPage = builder.AddPage(namesAndHandles, 1, 8);
        ushort cpuPage = builder.AddPage(cpu, 3, 16);
        builder.Relocate(At(headerPage, 24), At(namesPage));
        if (surface1.Length > 1 || !legacy)
            builder.Relocate(At(headerPage, 32), At(namesPage, surface1Offset));
        if (surface2Name.Length != 0)
            builder.Relocate(At(headerPage, 40), At(namesPage, surface2Offset));
        builder.Relocate(At(headerPage, textureHandlesOffset), At(namesPage, handlesOffset));
        builder.Relocate(At(headerPage, textureHandlesOffset + 8), At(namesPage, streamsOffset));
        builder.Relocate(At(cpuPage), At(cpuPage, uberOffset));
        foreach ((int slot, ulong guid) in textures)
            if (guid != 0)
                builder.Reference(At(namesPage, handlesOffset + slot * 8), guid);
        for (int i = 0; i < references.Length - 1; i++)
            if (references[i] != 0)
            {
                int pass = legacy && i == 4 ? 3 : i;
                builder.Reference(At(headerPage, 48 + pass * 8), references[i]);
            }
        if (references[^1] != 0)
            builder.Reference(At(headerPage, shaderSetOffset), references[^1]);
        if (textureAnimation != 0)
            builder.Reference(At(headerPage, 248), textureAnimation);
        builder.AddAsset(input.Guid, "matl", legacy ? 12U : 15U, At(headerPage), (uint)header.Length, At(cpuPage));
        return;

        ulong Number(string field, ulong maximum, ulong fallback = 0) =>
            Unsigned(Option(input, meta, field), field, maximum, fallback);

        ushort Dimension(string field)
        {
            JsonElement value = Option(input, meta, field);
            if (value.ValueKind == JsonValueKind.Number && value.TryGetInt16(out short signed))
                return unchecked((ushort)signed);
            return (ushort)Unsigned(value, field, ushort.MaxValue);
        }

        void AddSlot(int slot, JsonElement value)
        {
            if (!textures.TryAdd(slot, OptionalReference(input, value)))
                throw new InvalidDataException($"Duplicate material texture slot {slot}.");
            definedSlots = Math.Max(definedSlots, slot + 1);
        }
    }

    private static ulong DefaultDepthMaterial(int slot, string family, ushort culling)
    {
        string variant = slot switch
        {
            0 => (culling & 6) == 4 ? "shadow_frontculled" : "shadow",
            1 => (culling & 6) == 2 ? "prepass_twosided" : "prepass",
            2 => "vsm",
            _ => "shadow_tight"
        };
        return AssetGuid.Hash($"material/code_private/depth_{variant}_{family}.rpak");
    }

    private static void WriteMaterialState(byte[] header, int offset, bool legacy, Func<string, JsonElement> field)
    {
        int targets = legacy ? 4 : 8;
        JsonElement blend = field("blendStates");
        if (!Missing(blend))
        {
            if (blend.ValueKind != JsonValueKind.Array || blend.GetArrayLength() > 8)
                throw new InvalidDataException("A material DX state can contain at most eight blend state words.");
            int index = 0;
            foreach (JsonElement value in blend.EnumerateArray())
            {
                uint word = (uint)Unsigned(value, "blendStates");
                if (index >= targets && word != 0)
                    throw new InvalidDataException($"This material profile supports only {targets} render-target blend states.");
                if (index < targets)
                    Put32(header, offset + index * 4, word);
                index++;
            }
        }
        int flags = offset + targets * 4;
        Put32(header, flags, (uint)Unsigned(field("blendStateMask"), "blendStateMask"));
        Put16(header, flags + 4, (ushort)Unsigned(field("depthStencilFlags"), "depthStencilFlags", ushort.MaxValue));
        Put16(header, flags + 6, (ushort)Unsigned(field("rasterizerFlags"), "rasterizerFlags", ushort.MaxValue));
        Put64(header, flags + 8, Unsigned(field("reserved"), "reserved", ulong.MaxValue));
    }


}
