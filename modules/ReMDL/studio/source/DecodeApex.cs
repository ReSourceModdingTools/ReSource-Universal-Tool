using System.Text.RegularExpressions;

static partial class StudioCompiler
{
    private const ulong ApexVertexColor = 0x10;
    private const ulong ApexPackedNormal = 0x200;
    private const ulong ApexBlendIndices = 0x1000;
    private const ulong ApexPackedWeights = 0x4000;
    private const ulong ApexUvFormatMask = 0x0f000000;
    private const ulong ApexUvFloat2 = 0x02000000;
    private const ulong ApexOtherUvFormats = 0xfffffffff0000000;

    private static Corner[] DecodeApex(ModelInput mdl, ModelInput vg, StudioBone[] bones) =>
        DecodeApexBodyGroups(mdl, vg, bones).SelectMany(body => body.Options)
            .SelectMany(option => option.Corners).ToArray();

    private static StudioBodyGroup[] DecodeApexBodyGroups(ModelInput mdl, ModelInput vg, StudioBone[] bones,
        int lod = 0)
    {
        const int modelHeaderSize = 0x224;
        const int vgHeaderSize = 224;
        const int vgMeshSize = 72;
        const int vgLodSize = 8;

        mdl.Check(0, modelHeaderSize);
        int mdlSize = mdl.I32(0x50);
        if (mdlSize < modelHeaderSize)
            throw new InvalidDataException("Apex Season 3 RMDL has an invalid declared size.");
        mdl = mdl.Slice(0, mdlSize);
        vg.Check(0, vgHeaderSize);
        if (vg.U32(0) != 0x47567430)
            throw new InvalidDataException($"{Path.GetFileName(vg.Path)} does not start as Apex model geometry (0tVG).");
        if (vg.I32(4) != 1)
            throw new InvalidDataException($"{Path.GetFileName(vg.Path)} holds geometry of revision {vg.I32(4)}. "
                + "ReMDL reads revision 1, the one of Apex Season 3.");
        int vgSize = vg.I32(12);
        if (vgSize < vgHeaderSize)
            throw new InvalidDataException("Apex Season 3 VG has an invalid declared size.");
        vg = vg.Slice(0, vgSize);

        ModelInput meshes = ApexVgSection(vg, 32, vgMeshSize);
        ModelInput indices = ApexVgSection(vg, 48, 2);
        ModelInput vertices = ApexVgSection(vg, 64, 1);
        ModelInput lods = ApexVgSection(vg, 112, vgLodSize);
        ModelInput strips = ApexVgSection(vg, 144, 35);
        ModelInput boneMap = ApexVgSection(vg, 16, 1);
        ModelInput extraWeights = ApexVgSection(vg, 80, 1);
        bool extended = (mdl.I32(0x9c) & 0x4000) != 0;
        if (lods.Length == 0)
            throw new InvalidDataException("Apex Season 3 VG contains no LODs.");
        int lodMeshCount = lods.U16(vgLodSize * lod + 2);
        if (lodMeshCount == 0)
            throw new InvalidDataException("Apex Season 3 VG LOD contains no meshes.");
        ModelInput lodMeshes = meshes.Slice(lods.U16(vgLodSize * lod) * vgMeshSize, lodMeshCount * vgMeshSize);

        StudioMaterialInfo[] materials = DecodeApexMaterialInfo(mdl) ?? [];
        var (skinWidth, families, skinStart) = ReadApexSkinTable(mdl, materials.Length);
        int bodyCount = mdl.I32(0xec);
        int bodyStart = mdl.I32(0xf0);
        // Table extents are bounds-checked against the declared model size; no fixed count caps.
        if (bodyCount < 1 || bodyStart < modelHeaderSize)
            throw new FormatException("Invalid Apex Season 3 bodypart table.");
        mdl.Check(bodyStart, checked(bodyCount * 16));
        var bodies = new StudioBodyGroup[bodyCount];
        var seenMeshes = new HashSet<int>();
        ulong usedLayoutFlags = 0;
        int totalCorners = 0;
        for (int i = 0; i < bodyCount; i++)
        {
            int body = bodyStart + i * 16;
            string bodyName = mdl.CString(checked(body + mdl.I32(body)));
            int modelCount = mdl.I32(body + 4);
            int modelStart = checked(body + mdl.I32(body + 12));
            if (modelCount < 1)
                throw new InvalidDataException("Invalid Apex Season 3 bodygroup option count.");
            mdl.Check(modelStart, checked(modelCount * 136));
            var options = new StudioBodyOption[modelCount];
            for (int option = 0; option < modelCount; option++)
            {
                int model = modelStart + option * 136;
                int meshCount = mdl.I32(model + 76);
                if (meshCount < 0 || meshCount > lodMeshCount)
                    throw new InvalidDataException("Invalid Apex Season 3 model mesh count.");
                if (meshCount == 0)
                {
                    options[option] = new StudioBodyOption("blank", []);
                    continue;
                }
                string name = mdl.FixedName(model, 64);
                int meshStart = checked(model + mdl.I32(model + 80));
                mdl.Check(meshStart, checked(meshCount * 92));
                var corners = new List<Corner>();
                for (int j = 0; j < meshCount; j++)
                {
                    int mesh = meshStart + j * 92;
                    int meshId = mdl.I32(mesh + 32);
                    if ((uint)meshId >= lodMeshCount || !seenMeshes.Add(meshId))
                        throw new InvalidDataException("RMDL references an invalid or repeated VG mesh ID.");
                    int vgMesh = meshId * vgMeshSize;
                    ulong flags = lodMeshes.U64(vgMesh);
                    if (flags == 0)
                        continue;
                    int material = mdl.I32(mesh);
                    int texture = material;
                    if (families > 0)
                    {
                        if ((uint)material >= skinWidth)
                            throw new InvalidDataException("RMDL mesh references an invalid material slot.");
                        texture = mdl.U16(skinStart + material * 2);
                    }
                    if ((uint)texture >= materials.Length)
                        throw new InvalidDataException("RMDL mesh references an invalid texture index.");
                    DecodeApexMesh(lodMeshes, vgMesh, flags, materials[texture].Name, vertices, indices, strips,
                        boneMap, extraWeights, extended, bones.Length, corners, ref totalCorners);
                    usedLayoutFlags |= flags;
                }
                options[option] = new StudioBodyOption(string.IsNullOrEmpty(name) ? $"studio{option}" : name,
                    corners.ToArray());
            }
            bodies[i] = new StudioBodyGroup(bodyName, options);
        }

        if (seenMeshes.Count != lodMeshCount)
            throw new InvalidDataException($"RMDL mesh mapping does not cover LOD {lod} of the companion VG.");
        if (totalCorners == 0 && lod == 0)
            throw new InvalidDataException("Apex Season 3 model contains no LOD0 triangles.");
        if (lod == 0 && (usedLayoutFlags & (ApexOtherUvFormats | ApexVertexColor)) != 0)
            Console.Error.WriteLine(
                "Apex Season 3 export preserves primary UVs. SMD omits additional UVs and vertex colors.");
        return bodies;
    }

    private static float[] ApexLodDistances(ModelInput vg)
    {
        ModelInput lods = ApexVgSection(vg, 112, 8);
        return Enumerable.Range(0, lods.Length / 8).Select(i => lods.F32(8 * i + 4)).ToArray();
    }

    private static ModelInput ApexVgSection(ModelInput vg, int offset, int stride)
    {
        ulong start = vg.U64(offset);
        ulong count = vg.U64(offset + 8);
        if (count == 0)
            return vg.Slice(0, 0);
        if (start < 224 || start > (ulong)vg.Length ||
            count > ((ulong)vg.Length - start) / (uint)stride)
            throw new InvalidDataException(
                $"Apex Season 3 VG section at header offset {offset} exceeds the declared data range.");
        return vg.Slice((int)start, (int)count * stride);
    }

    private static StudioMaterialInfo[]? DecodeApexMaterialInfo(ModelInput mdl)
    {
        int count = mdl.I32(0xd0);
        if (count == 0)
            return null;
        int table = mdl.I32(0xd4);
        int types = mdl.I32(0xcc);
        if (count < 0 || table < 0x224 || (types != 0 && types < 0x224))
            throw new FormatException("Invalid Apex Season 3 material table.");
        mdl.Check(table, checked(count * 12));
        if (types != 0)
            mdl.Check(types, count);
        var result = new StudioMaterialInfo[count];
        var used = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < count; i++)
        {
            int row = table + i * 12;
            int relativeName = mdl.I32(row);
            string name = relativeName == 0 ? "" : mdl.CString(checked(row + relativeName));
            ulong guid = mdl.U64(row + 4);
            if (!Regex.IsMatch(name, @"\A[a-zA-Z0-9_./\\-]+\z") || name.StartsWith("//", StringComparison.Ordinal))
                name = ApexMaterialGuidName(guid, 1);
            name = name.Replace('\\', '/');
            // 2 slots may hold the same material and differ only in what the other skins put there.
            for (int slot = 1; !used.Add(name); slot++)
                name = ApexMaterialGuidName(guid, slot);
            result[i] = new StudioMaterialInfo(name, guid, types == 0 ? null : mdl.U8(types + i));
        }
        return result;
    }

    private const string ApexMaterialGuidPrefix = "material_guid_";

    // The QC name of a material that has only a GUID: material_guid_<16 digits>, then _2, _3 for further slots.
    private static string ApexMaterialGuidName(ulong guid, int slot) =>
        $"{ApexMaterialGuidPrefix}{guid:x16}" + (slot > 1 ? $"_{slot}" : "");

    private static bool TryParseApexMaterialGuidName(string name, out ulong guid)
    {
        guid = 0;
        int digits = ApexMaterialGuidPrefix.Length;
        return name.StartsWith(ApexMaterialGuidPrefix, StringComparison.OrdinalIgnoreCase) &&
               name.Length >= digits + 16 &&
               ulong.TryParse(name.AsSpan(digits, 16), System.Globalization.NumberStyles.AllowHexSpecifier, null,
                   out guid) &&
               (name.Length == digits + 16 || name[digits + 16] == '_' &&
                   int.TryParse(name.AsSpan(digits + 17), System.Globalization.NumberStyles.None, null, out _));
    }

    private static string[]? DecodeApexMaterialPaths(ModelInput mdl)
    {
        int count = mdl.I32(0xd8);
        if (count == 0)
            return null;
        int table = mdl.I32(0xdc);
        if (count < 0 || table < 0x224)
            throw new FormatException("Invalid Apex Season 3 material search-path table.");
        mdl.Check(table, checked(count * 4));
        var paths = new string[count];
        for (int i = 0; i < paths.Length; i++)
        {
            int name = mdl.I32(table + i * 4);
            paths[i] = name == 0 ? "" : mdl.CString(name).Replace('\\', '/');
        }
        return paths is [""] ? null : paths;
    }

    private static StudioSkinGroup? DecodeApexSkinGroup(ModelInput mdl)
    {
        StudioMaterialInfo[] materials = DecodeApexMaterialInfo(mdl) ?? [];
        var (width, families, table) = ReadApexSkinTable(mdl, materials.Length);
        if (families <= 1)
            return null;
        var rows = new string[families][];
        for (int family = 0; family < families; family++)
        {
            rows[family] = new string[width];
            for (int slot = 0; slot < width; slot++)
            {
                int texture = mdl.U16(table + (family * width + slot) * 2);
                if (texture >= materials.Length)
                    throw new FormatException("Apex Season 3 skin family references a missing material.");
                rows[family][slot] = materials[texture].Name;
            }
        }
        int names = table + families * width * 2;
        string?[]? labels = TryReadApexSkinNames(mdl, names, families);
        if (labels is null && (names & 3) != 0)
            labels = TryReadApexSkinNames(mdl, (names + 3) & ~3, families);
        return new StudioSkinGroup("skinfamilies", rows, labels);
    }

    private static (int Width, int Families, int Table) ReadApexSkinTable(ModelInput mdl, int materialCount)
    {
        int width = mdl.I32(0xe0);
        int families = mdl.I32(0xe4);
        int table = mdl.I32(0xe8);
        if (families < 0 || width < 0 ||
            (families > 0 && (width == 0 || table < 0x224 || materialCount == 0)))
            throw new InvalidDataException("Invalid Apex Season 3 skin table.");
        if (families > 0)
            mdl.Check(table, checked(width * families * 2));
        return (width, families, table);
    }

    private static string?[]? TryReadApexSkinNames(ModelInput mdl, int table, int families)
    {
        if (table < 0x224 || table > mdl.Length - (families - 1) * 4)
            return null;
        var names = new string?[families];
        try
        {
            for (int family = 1; family < families; family++)
            {
                int offset = mdl.I32(table + (family - 1) * 4);
                if (offset == 0)
                    continue;
                if (offset < 0x224)
                    return null;
                string label = mdl.CString(offset);
                if (label.Length > 255)
                    return null;
                if (label.Length != 0)
                    names[family] = label;
            }
            return names;
        }
        catch (FormatException)
        {
            return null;
        }
    }

    private static void DecodeApexMesh(ModelInput meshes, int mesh, ulong flags, string material,
        ModelInput vertices, ModelInput indices, ModelInput strips, ModelInput boneMap, ModelInput extraWeights,
        bool extended, int boneCount, List<Corner> corners, ref int totalCorners)
    {
        int positionSize = (flags & 3) switch
        {
            1 => 12,
            2 => 8,
            _ => throw new NotSupportedException("Apex Season 3 VG position encoding must be float3 or packed 64-bit.")
        };
        if ((flags & ApexPackedNormal) == 0 || (flags & 0x500) != 0 ||
            (flags & ApexUvFormatMask) != ApexUvFloat2 || (flags & 0x2000) != 0)
            throw new NotSupportedException("Apex Season 3 VG requires packed normals and float2 primary UVs.");

        ulong blendFlags = flags & (ApexBlendIndices | ApexPackedWeights);
        bool weighted = blendFlags != 0;
        if (weighted && blendFlags != (ApexBlendIndices | ApexPackedWeights))
            throw new NotSupportedException("Apex Season 3 VG mesh has an unsupported blend-weight layout.");

        int normalOffset = positionSize + (weighted ? 8 : 0);
        int uvOffset = normalOffset + 4 + ((flags & ApexVertexColor) != 0 ? 4 : 0);
        int vertexStart = checked((int)meshes.U32(mesh + 8));
        int stride = checked((int)meshes.U32(mesh + 12));
        int vertexCount = checked((int)meshes.U32(mesh + 16));
        if (stride < uvOffset + 8 || vertexCount is < 1 or > 65536)
            throw new InvalidDataException("Apex Season 3 VG mesh has an invalid vertex stride or count.");
        ModelInput localVertices = vertices.Slice(vertexStart, checked(vertexCount * stride));
        int indexCount = meshes.I32(mesh + 36);
        ModelInput localIndices = indices.Slice(checked(meshes.I32(mesh + 32) * 2), checked(indexCount * 2));
        int stripCount = meshes.I32(mesh + 52);
        ModelInput localStrips = strips.Slice(checked(meshes.I32(mesh + 48) * 35), checked(stripCount * 35));
        if (indexCount == 0 || stripCount == 0 || indexCount % 3 != 0)
            throw new InvalidDataException("Apex Season 3 VG mesh has invalid triangle indices or strips.");
        if (indexCount > MaxDecodedCorners - totalCorners)
            throw new InvalidDataException("Apex Season 3 model exceeds available memory for decoded corners.");
        totalCorners += indexCount;

        ModelInput meshWeights = extraWeights;
        if (weighted && extended)
        {
            int offset = meshes.I32(mesh + 24);
            int length = meshes.I32(mesh + 28);
            if (offset < 0 || offset % 4 != 0 || length < 0 || length % 4 != 0)
                throw new InvalidDataException("Apex Season 3 VG has an unaligned extended-weight section.");
            meshWeights = extraWeights.Slice(offset, length == 0 ? extraWeights.Length - offset : length);
        }

        var decoded = new Corner[vertexCount];
        for (int i = 0; i < vertexCount; i++)
        {
            int vertex = i * stride;
            BoneWeight[]? weights = weighted ? ApexDecodeWeights(localVertices, vertex + positionSize,
                boneMap, meshWeights, extended, boneCount) : null;
            Vector3 position = positionSize == 12 ? localVertices.Vec3(vertex)
                : ApexDecodePosition(localVertices.U64(vertex));
            Vector3 normal = ApexDecodeNormal(localVertices.U32(vertex + normalOffset));
            Vector2 uv = new(localVertices.F32(vertex + uvOffset), localVertices.F32(vertex + uvOffset + 4));
            if (!float.IsFinite(position.X) || !float.IsFinite(position.Y) || !float.IsFinite(position.Z) ||
                !float.IsFinite(uv.X) || !float.IsFinite(uv.Y))
                throw new InvalidDataException("Apex Season 3 VG mesh contains non-finite geometry.");
            decoded[i] = new Corner(position, normal, uv, material, weights);
        }

        int consumed = 0;
        for (int i = 0; i < stripCount; i++)
        {
            int strip = i * 35;
            int count = localStrips.I32(strip);
            if (localStrips.U8(strip + 18) != 1)
                throw new NotSupportedException("Apex Season 3 decompilation supports triangle-list strips.");
            if (count <= 0 || count % 3 != 0 || localStrips.I32(strip + 4) != consumed ||
                count > indexCount - consumed)
                throw new InvalidDataException("Apex Season 3 VG contains an invalid triangle-list range.");
            int limit = consumed + count;
            while (consumed < limit)
            {
                int a = localIndices.U16(consumed * 2);
                int b = localIndices.U16(consumed * 2 + 2);
                int c = localIndices.U16(consumed * 2 + 4);
                if (a >= vertexCount || b >= vertexCount || c >= vertexCount)
                    throw new InvalidDataException("Apex Season 3 VG index references a vertex outside its mesh.");
                AppendModelTriangle(corners, decoded[a], decoded[b], decoded[c]);
                consumed += 3;
            }
        }
        if (consumed != indexCount)
            throw new InvalidDataException("Apex Season 3 VG contains indices outside a triangle-list strip.");
    }

    private static BoneWeight[] ApexDecodeWeights(ModelInput vertices, int blend, ModelInput boneMap,
        ModelInput extra, bool extended, int boneCount)
    {
        int count = vertices.U8(blend + 7) + 1;
        if (count > (extended ? 16 : 3))
            throw new InvalidDataException("Apex Season 3 VG vertex has too many bone weights.");
        Span<BoneWeight> influences = stackalloc BoneWeight[16];
        int remaining = 32767;
        int extraStart = extended && count > 2 ? vertices.U16(blend + 2) * 4 : 0;
        if (extended && count > 2)
            extra.Check(extraStart, (count - 2) * 4);
        int unique = 0;
        float total = 0;
        for (int i = 0; i < count; i++)
        {
            bool last = i == count - 1;
            bool external = extended && i > 0 && !last;
            int rawBone = external ? extra.U16(extraStart + (i - 1) * 4 + 2)
                : vertices.U8(blend + 4 + (extended && i > 0 ? 1 : i));
            int bone = boneMap.Length == 0 ? rawBone : boneMap.U8(rawBone);
            if ((uint)bone >= boneCount)
                throw new InvalidDataException("Apex Season 3 VG vertex references a bone outside the RMDL skeleton.");
            int weight = external ? extra.U16(extraStart + (i - 1) * 4)
                : last && (!extended || i > 0) ? remaining : vertices.U16(blend + (extended ? 0 : i * 2));
            if (weight > remaining)
                throw new InvalidDataException("Apex Season 3 VG packed weights exceed one.");
            remaining -= weight;

            float decoded = (weight + 1) / 32768f;
            total += decoded;
            int slot = 0;
            while (slot < unique && influences[slot].Bone != bone)
                slot++;
            if (slot == unique)
                influences[unique++] = new BoneWeight(bone, decoded);
            else
                influences[slot] = new BoneWeight(bone, influences[slot].Weight + decoded);
        }

        var result = new BoneWeight[unique];
        for (int i = 0; i < unique; i++)
            result[i] = new BoneWeight(influences[i].Bone, influences[i].Weight / total);
        return result;
    }

    private static Vector3 ApexDecodePosition(ulong packed) => new(
        (packed & 0x1fffff) / 1024f - 1024f,
        ((packed >> 21) & 0x1fffff) / 1024f - 1024f,
        (packed >> 42) / 1024f - 2048f);

    private static Vector3 ApexDecodeNormal(uint packed)
    {
        int axis = (int)((packed >> 29) & 3);
        if (axis == 3)
            throw new InvalidDataException("Apex Season 3 VG packed normal has an invalid axis.");
        Vector3 normal = default;
        normal[axis] = (packed & 0x10000000) == 0 ? 255f : -255f;
        normal[(axis + 1) % 3] = ((packed >> 19) & 0x1ff) - 256f;
        normal[(axis + 2) % 3] = ((packed >> 10) & 0x1ff) - 256f;
        return Vector3.Normalize(normal);
    }
}
