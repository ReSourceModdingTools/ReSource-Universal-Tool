#include "formats/tf2_model_preview.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <limits>
// Original decoder. Offset/stride sources: the assistant-authored
// Asset Porting Tool port_models.py and the declarative TF2 Studio/VVD/VTX
// catalogs (research credits r-ex/rexx, rika). No SourceModel implementation.
namespace rsr
{
namespace
{
using U = std::uint64_t;
[[noreturn]] void bad(std::string why)
{
    throw Error("Source model preview: " + why);
}
std::int32_t integer(View v, U at)
{
    return std::bit_cast<std::int32_t>(v.u32(at));
}
float real(View v, U at)
{
    const auto f = std::bit_cast<float>(v.u32(at));
    if (!std::isfinite(f))
        bad("nonfinite floating point field");
    return f;
}
U relative(View v, U base, U field)
{
    const auto delta = integer(v, field);
    if (base > INT64_MAX || std::int64_t(base) + delta < 0)
        bad("negative relative offset");
    const auto at = U(std::int64_t(base) + delta);
    v.require(at, 1);
    return at;
}
// Counts are only required to be non-negative; table() bounds every table against the file, and
// callers pass a maximum only where the format or a sibling declaration fixes one.
unsigned number(View v, U at, unsigned maximum = INT32_MAX)
{
    const auto n = integer(v, at);
    if (n < 0 || unsigned(n) > maximum)
        bad("count exceeds its declared range");
    return unsigned(n);
}
U table(View v, U base, U field, U n, U stride)
{
    if (!n)
        return 0;
    if (stride && n > v.size() / stride)
        bad("table count exceeds file");
    auto at = relative(v, base, field);
    v.require(at, n * stride);
    return at;
}
std::string text(View v, U base, U field)
{
    if (!integer(v, field))
        return {};
    return v.cstring(relative(v, base, field));
}
std::string fixed(View v, U at, unsigned size)
{
    v.require(at, size);
    std::string out;
    for (unsigned i = 0; i < size && v.u8(at + i); ++i)
        out.push_back(char(v.u8(at + i)));
    return out;
}
unsigned narrow(std::size_t n)
{
    if (n > UINT32_MAX)
        bad("global mesh index exceeds 32 bits");
    return unsigned(n);
}
PreviewMatrix multiply(const PreviewMatrix &a, const PreviewMatrix &b)
{
    PreviewMatrix out{};
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 4; ++c)
        {
            for (unsigned k = 0; k < 3; ++k)
                out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
            if (c == 3)
                out[r * 4 + c] += a[r * 4 + 3];
            if (!std::isfinite(out[r * 4 + c]))
                bad("bone matrix composition is nonfinite");
        }
    return out;
}
PreviewMatrix local(const PreviewBone &b)
{
    const auto &q = b.rotation;
    float norm = 0;
    for (float x : q)
        norm += x * x;
    if (std::abs(norm - 1) > 0.01f)
        bad("bone quaternion is not normalized");
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    PreviewMatrix m{1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),     b.position[0],
                    2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),     b.position[1],
                    2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y), b.position[2]};
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 3; ++c)
            m[r * 4 + c] *= b.scale[c];
    return m;
}
std::span<const std::uint8_t> section(View mdl, U offset_field, U size_field, std::span<const std::uint8_t> external,
                                      const char *suffix)
{
    const auto size = integer(mdl, size_field);
    const auto at = integer(mdl, offset_field);
    if (size < 0 || at < 0)
        bad(std::string("negative embedded ") + suffix + " extent");
    if (size)
    {
        mdl.require(U(at), U(size));
        return mdl.bytes.subspan(std::size_t(at), std::size_t(size));
    }
    if (external.empty())
        bad(std::string("missing embedded or companion ") + suffix);
    return external;
}
struct StudioMesh
{
    unsigned material = 0, vertices = 0, offset = 0;
};
struct StudioModel
{
    unsigned first_vertex = 0, vertices = 0, color = 0, uv2 = 0;
    std::vector<StudioMesh> meshes;
};
std::string portable(std::string value)
{
    std::replace(value.begin(), value.end(), '\\', '/');
    return lower(value);
}
Bytes extract_member(const Package &p, std::string_view name)
{
    const auto key = portable(std::string(name));
    const Asset *found = nullptr;
    for (const auto &a : p.assets)
        if (portable(a.name) == key)
        {
            if (found)
                bad("ambiguous VPK companion name");
            found = &a;
        }
    if (!found)
        return {};
    auto exported = export_vpk(p, *found, false);
    if (exported.files.size() != 1)
        bad("VPK companion did not produce exactly one file");
    return std::move(exported.files.front().bytes);
}
}
namespace
{
ModelPreview parse_component_model(std::span<const std::uint8_t> bytes, const Tf2ModelCompanions &companions,
                                   bool native8, bool materialsOnly = false)
{
    View m{bytes};
    m.require(0, 84);
    const auto version = m.u32(4);
    if (m.u32(0) != 0x54534449)
        bad("the file is not a model");
    if (native8 ? version != 54 : version != 52 && version != 53)
        bad("model version " + std::to_string(version) + " is not supported");
    if (m.u32(version == 52 ? 76 : 80) != m.size())
        bad("the file is cut off or has extra bytes. Its header says " +
            std::to_string(m.u32(version == 52 ? 76 : 80)) + " bytes and it has " + std::to_string(m.size()));
    const bool tf1 = version == 52;
    m.require(0, native8 ? 548 : tf1 ? 408 : 716);
    const auto H = [&](U offset) {
        return offset - (tf1 ? 4 : 0);
    };
    const U boneStride = native8 ? 184 : tf1 ? 216 : 244, textureStride = native8 ? 12 : tf1 ? 64 : 44;
    const auto checksum = m.u32(8);
    const auto flags = m.u32(H(156));
    ModelPreview out;
    out.name = fixed(m, tf1 ? 12 : 16, 64);
    const auto bones = number(m, H(160));
    const auto boneAt = table(m, 0, H(164), bones, boneStride);
    out.bones.resize(bones);
    for (unsigned i = 0; i < bones; ++i)
    {
        auto at = boneAt + U(i) * boneStride;
        auto &b = out.bones[i];
        b.name = text(m, at, at);
        b.parent = integer(m, at + 4);
        if (b.parent < -1 || b.parent >= int(bones) || b.parent == int(i))
            bad("invalid bone parent");
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            b.position[axis] = real(m, at + 32 + axis * 4);
            b.euler[axis] = real(m, at + 60 + axis * 4);
            b.scale[axis] = real(m, at + (tf1 ? 188 : 72) + axis * 4);
        }
        for (unsigned k = 0; k < 4; ++k)
            b.rotation[k] = real(m, at + 44 + k * 4);
        for (unsigned k = 0; k < 12; ++k)
            b.inverse_bind[k] = real(m, at + (native8 ? 84 : tf1 ? 96 : 120) + k * 4);
        b.local = local(b);
    }
    std::vector<unsigned char> state(bones);
    for (unsigned i = 0; i < bones; ++i)
    {
        std::vector<unsigned> chain;
        int index = int(i);
        while (index >= 0 && state[index] != 2)
        {
            if (state[index] == 1)
                bad("bone parent cycle");
            state[index] = 1;
            chain.push_back(unsigned(index));
            index = out.bones[index].parent;
        }
        while (!chain.empty())
        {
            const auto boneIndex = chain.back();
            chain.pop_back();
            auto &b = out.bones[boneIndex];
            b.world = b.parent < 0 ? b.local : multiply(out.bones[b.parent].world, b.local);
            state[boneIndex] = 2;
        }
    }
    const auto attachments = number(m, H(244));
    const auto attachmentAt = table(m, 0, H(248), attachments, native8 ? 60 : 92);
    for (unsigned i = 0; i < attachments; ++i)
    {
        const auto at = attachmentAt + U(i) * (native8 ? 60 : 92);
        PreviewAttachment a;
        a.name = text(m, at, at);
        a.flags = m.u32(at + 4);
        a.bone = m.u32(at + 8);
        if (a.bone >= bones)
            bad("attachment references missing bone");
        for (unsigned k = 0; k < 12; ++k)
            a.local[k] = real(m, at + 12 + k * 4);
        a.world = multiply(out.bones[a.bone].world, a.local);
        out.attachments.push_back(std::move(a));
    }
    const auto materials = number(m, H(208));
    const auto materialAt = table(m, 0, H(212), materials, textureStride);
    for (unsigned i = 0; i < materials; ++i)
    {
        auto at = materialAt + U(i) * textureStride;
        out.materials.push_back({text(m, at, at), native8 ? m.u64(at + 4) : 0});
    }
    const auto folders = number(m, H(216));
    const auto folderAt = table(m, 0, H(220), folders, 4);
    for (unsigned i = 0; i < folders; ++i)
    {
        const auto name = text(m, 0, folderAt + U(i) * 4);
        if (!name.empty())
            out.material_search_paths.push_back(name);
    }
    if (materialsOnly)
        return out;
    const auto skinColumns = number(m, H(224));
    const auto skins = number(m, H(228));
    const auto skinAt = table(m, 0, H(232), U(skinColumns) * skins, 2);
    for (unsigned f = 0; f < skins; ++f)
    {
        std::vector<std::uint16_t> skin;
        skin.reserve(skinColumns);
        for (unsigned c = 0; c < skinColumns; ++c)
        {
            const auto index = m.u16(skinAt + (U(f) * skinColumns + c) * 2);
            if (index >= materials)
                bad("skin material is outside texture table");
            skin.push_back(index);
        }
        out.skin_families.push_back(std::move(skin));
    }
    const auto parts = number(m, H(236));
    const auto partAt = table(m, 0, H(240), parts, 16);
    std::vector<std::vector<StudioModel>> studio;
    studio.resize(parts);
    for (unsigned p = 0; p < parts; ++p)
    {
        const auto at = partAt + U(p) * 16;
        PreviewBodypart part;
        part.name = text(m, at, at);
        part.base = integer(m, at + 8);
        const auto models = number(m, at + 4);
        const auto modelAt = table(m, at, at + 12, models, native8 ? 136 : 148);
        studio[p].reserve(models);
        for (unsigned j = 0; j < models; ++j)
        {
            const auto q = modelAt + U(j) * (native8 ? 136 : 148);
            part.models.push_back(fixed(m, q, 64));
            StudioModel model;
            model.vertices = number(m, q + (native8 ? 84 : 80));
            const auto vertexByte = number(m, q + (native8 ? 88 : 84));
            if (vertexByte % 48)
                bad("model vertex byte offset is not VVD48 aligned");
            model.first_vertex = vertexByte / 48;
            model.color = number(m, q + (native8 ? 128 : 124));
            model.uv2 = number(m, q + (native8 ? 132 : 128));
            const auto meshes = number(m, q + (native8 ? 76 : 72));
            const auto meshAt = table(m, q, q + (native8 ? 80 : 76), meshes, native8 ? 92 : 116);
            for (unsigned k = 0; k < meshes; ++k)
            {
                const auto mesh = meshAt + U(k) * (native8 ? 92 : 116);
                StudioMesh value{number(m, mesh), number(m, mesh + 8), number(m, mesh + 12)};
                if (value.material >= (skins ? skinColumns : materials) || value.offset > model.vertices ||
                    value.vertices > model.vertices - value.offset)
                    bad("Studio mesh range/material outside model");
                model.meshes.push_back(value);
            }
            studio[p].push_back(std::move(model));
        }
        out.bodyparts.push_back(std::move(part));
    }
    if (studio.empty() || std::all_of(studio.begin(), studio.end(), [](const auto &part) {
            return std::all_of(part.begin(), part.end(), [](const auto &model) { return model.vertices == 0; });
        }))
    {
        out.warnings.push_back("Rig-only model has no embedded mesh vertices.");
        return out;
    }
    const auto payload = [&](U offset, U size, std::span<const std::uint8_t> external, const char *suffix) {
        if (!tf1 && !native8)
            return section(m, offset, size, external, suffix);
        if (external.empty())
            bad(std::string("missing native component companion ") + suffix);
        return external;
    };
    const auto vvdBytes = payload(432, 448, companions.vvd, ".vvd");
    const auto vtxBytes = payload(428, 444, companions.vtx, ".vtx (.dx11.vtx, .dx90.vtx)");
    View v{vvdBytes}, x{vtxBytes};
    v.require(0, 64);
    x.require(0, 36);
    if (v.u32(0) != 0x56534449 || v.u32(4) != 4 || v.u32(8) != checksum)
        bad("VVD4 signature/version/checksum differs from MDL");
    if (x.u32(0) != 7 || x.u32(16) != checksum)
        bad("VTX7 version/checksum differs from MDL");
    const auto lods = number(v, 12, 8);
    const auto totalVertices = number(v, 16);
    if (!lods || !totalVertices || number(x, 20, 8) != lods || number(x, 28) != parts)
        bad("VTX/VVD LOD/bodypart declarations disagree");
    const auto vertexAt = U(number(v, 56, UINT32_MAX));
    v.require(vertexAt, U(totalVertices) * 48);
    const auto fixes = number(v, 48);
    const auto fixAt = table(v, 0, 52, fixes, 12);
    std::vector<unsigned> logical;
    logical.reserve(totalVertices);
    if (!fixes)
    {
        for (unsigned i = 0; i < totalVertices; ++i)
            logical.push_back(i);
    }
    else
    {
        for (unsigned i = 0; i < fixes; ++i)
        {
            const auto q = fixAt + U(i) * 12;
            const auto lod = number(v, q, 8);
            const auto first = number(v, q + 4, totalVertices);
            const auto n = number(v, q + 8, totalVertices);
            if (lod >= lods || first > totalVertices || n > totalVertices - first || logical.size() > totalVertices - n)
                bad("VVD fixup range outside vertex block");
            for (unsigned k = 0; k < n; ++k)
                logical.push_back(first + k);
        }
        if (logical.size() != totalVertices)
            bad("VVD fixups do not account for LOD0 vertices");
    }
    std::span<const std::uint8_t> vvcBytes;
    if (flags & 0x3000000)
        vvcBytes = payload(436, 452, companions.vvc, ".vvc");
    View colors{vvcBytes};
    U colorAt = 0, uv2At = 0;
    if (!vvcBytes.empty())
    {
        colors.require(0, 56);
        if (colors.u32(0) != 0x56434449 || colors.u32(4) != 1 || colors.u32(8) != checksum ||
            number(colors, 12, 8) != lods || number(colors, 16) != totalVertices)
            bad("VVC1 declarations differ from MDL/VVD");
        colorAt = number(colors, 48, UINT32_MAX);
        uv2At = number(colors, 52, UINT32_MAX);
        if (flags & 0x1000000)
            colors.require(colorAt, U(totalVertices) * 4);
        if (flags & 0x2000000)
            colors.require(uv2At, U(totalVertices) * 8);
        if (fixes)
            for (unsigned i = 0; i < logical.size(); ++i)
                if (logical[i] != i)
                    bad("VVC with reordered VVD fixups needs a separately verified color mapping");
    }
    std::vector<std::map<unsigned, unsigned>> replacements(lods);
    const auto replacementAt = table(x, 0, 24, lods, 8);
    for (unsigned lod = 0; lod < lods; ++lod)
    {
        const auto q = replacementAt + U(lod) * 8;
        const auto n = number(x, q);
        const auto at = table(x, q, q + 4, n, 6);
        for (unsigned i = 0; i < n; ++i)
        {
            const auto r = at + U(i) * 6;
            const auto material = x.u16(r);
            if (material >= materials)
                bad("LOD replacement references absent material");
            auto name = text(x, r, r + 2);
            if (name.empty())
                bad("empty LOD replacement name");
            // Skin families store u16 material indices.
            if (out.materials.size() > UINT16_MAX)
                bad("LOD replacement material index exceeds u16 skin entries");
            const auto index = narrow(out.materials.size());
            out.materials.push_back({std::move(name), 0});
            if (!replacements[lod].emplace(material, index).second)
                bad("duplicate LOD material replacement");
        }
    }
    std::map<std::pair<unsigned, unsigned>, unsigned> lodSlots;
    auto materialSlot = [&](unsigned lod, unsigned slot) {
        if (replacements[lod].empty())
            return slot;
        if (!skins)
        {
            const auto found = replacements[lod].find(slot);
            return found == replacements[lod].end() ? slot : found->second;
        }
        const auto key = std::pair{lod, slot};
        if (const auto found = lodSlots.find(key); found != lodSlots.end())
            return found->second;
        const auto column = narrow(out.skin_families.front().size());
        for (auto &skin : out.skin_families)
        {
            auto source = skin[slot];
            const auto found = replacements[lod].find(source);
            skin.push_back(static_cast<std::uint16_t>(found == replacements[lod].end() ? source : found->second));
        }
        lodSlots.emplace(key, column);
        return column;
    };
    View extraWeights{companions.vvw};
    U extraAt = 0;
    const bool packedWeights = native8 && (flags & 0x4000);
    if (!companions.vvw.empty())
    {
        if (!native8)
            bad("VVW component is admitted only by the native MDL8 facade");
        extraWeights.require(0, 44);
        if (extraWeights.u32(0) != checksum || extraWeights.u32(4) != 1)
            bad("VVW1 checksum/version differs from RMDL");
        if (extraWeights.u32(8) != totalVertices)
            bad("VVW1 LOD0 vertex count differs from VVD");
        extraAt = extraWeights.u32(40);
        extraWeights.require(extraAt, 0);
    }
    const auto xp = table(x, 0, 32, parts, 8);
    out.lod_distances.assign(lods, 0);
    std::vector<bool> distanceSet(lods);
    bool bounds = false;
    for (unsigned part = 0; part < parts; ++part)
    {
        const auto p = xp + U(part) * 8;
        const auto models = number(x, p);
        const auto mp = table(x, p, p + 4, models, 8);
        if (models != studio[part].size())
            bad("VTX body model count differs from MDL");
        for (unsigned modelIndex = 0; modelIndex < models; ++modelIndex)
        {
            const auto modelAt = mp + U(modelIndex) * 8;
            const auto modelLods = number(x, modelAt, 8);
            const auto lp = table(x, modelAt, modelAt + 4, modelLods, 12);
            const auto &model = studio[part][modelIndex];
            if (modelLods != lods && model.vertices)
                bad("VTX model LOD count differs from VVD");
            for (unsigned lod = 0; lod < modelLods; ++lod)
            {
                const auto l = lp + U(lod) * 12;
                const auto meshes = number(x, l);
                const auto meshesAt = table(x, l, l + 4, meshes, 9);
                if (meshes != model.meshes.size())
                    bad("VTX LOD mesh count differs from MDL");
                const auto distance = real(x, l + 8);
                if (!distanceSet[lod])
                {
                    out.lod_distances[lod] = distance;
                    distanceSet[lod] = true;
                }
                else if (std::abs(out.lod_distances[lod] - distance) > 1e-4f)
                    bad("VTX model LOD switch distances disagree");
                for (unsigned meshIndex = 0; meshIndex < meshes; ++meshIndex)
                {
                    const auto meshAt = meshesAt + U(meshIndex) * 9;
                    const auto groups = number(x, meshAt);
                    const auto groupsAt = table(x, meshAt, meshAt + 4, groups, 33);
                    const auto &mesh = model.meshes[meshIndex];
                    for (unsigned group = 0; group < groups; ++group)
                    {
                        const auto g = groupsAt + U(group) * 33;
                        const auto vertices = number(x, g);
                        const auto vertsAt = table(x, g, g + 4, vertices, 9);
                        const auto indices = number(x, g + 8);
                        const auto indexAt = table(x, g, g + 12, indices, 2);
                        const auto strips = number(x, g + 16);
                        const auto stripsAt = table(x, g, g + 20, strips, 35);
                        PreviewSubmesh sub;
                        sub.first_vertex = narrow(out.vertices.size());
                        sub.vertex_count = vertices;
                        sub.first_index = narrow(out.indices.size());
                        sub.lod = lod;
                        sub.bodypart = part;
                        sub.bodymodel = modelIndex;
                        sub.material_slot = materialSlot(lod, mesh.material);
                        for (unsigned k = 0; k < vertices; ++k)
                        {
                            const auto q = vertsAt + U(k) * 9;
                            const auto original = x.u16(q + 4);
                            if (original >= mesh.vertices)
                                bad("VTX original mesh vertex ID exceeds Studio mesh");
                            const U logicalIndex = U(model.first_vertex) + mesh.offset + original;
                            if (logicalIndex >= logical.size())
                                bad("VTX/VVD logical vertex index out of range");
                            const auto source = vertexAt + U(logical[logicalIndex]) * 48;
                            PreviewVertex vertex;
                            const auto weights = v.u8(source + 15);
                            if (weights > (packedWeights ? 64u : 3u))
                                bad("VVD influence count exceeds native weight profile");
                            const U extraIndex = packedWeights ? v.u32(source + 8) : 0;
                            if (packedWeights && weights > 3)
                            {
                                if (companions.vvw.empty())
                                    bad("Packed VVD influences require the declared VVW component");
                                extraWeights.require(extraAt + extraIndex * 4, U(weights - 3) * 4);
                            }
                            for (unsigned i = 0; i < weights; ++i)
                            {
                                float weight = 0;
                                unsigned bone = 0;
                                if (packedWeights)
                                {
                                    const auto at = i < 3 ? source + U(i) * 2 : extraAt + (extraIndex + i - 3) * 4;
                                    const auto value = i < 3 ? v.u16(at) : extraWeights.u16(at);
                                    if (value > 32767)
                                        bad("Packed VVD/VVW weight is negative/outside signed15-bit range");
                                    weight = float(value) / 32767.f;
                                    bone = i < 3 ? v.u8(source + 12 + i) : extraWeights.u16(at + 2);
                                }
                                else
                                {
                                    weight = real(v, source + i * 4);
                                    bone = v.u8(source + 12 + i);
                                }
                                if (weight < 0 || weight > 1 || bone >= bones)
                                    bad("VVD/VVW influence references absent bone or invalid weight");
                                vertex.influences.push_back({bone, weight});
                            }
                            for (unsigned i = 0; i < 3; ++i)
                            {
                                vertex.position[i] = real(v, source + 16 + i * 4);
                                vertex.normal[i] = real(v, source + 28 + i * 4);
                            }
                            vertex.uv = {real(v, source + 40), real(v, source + 44)};
                            if (flags & 0x1000000)
                                vertex.color = colors.u32(colorAt + model.color + U(mesh.offset + original) * 4);
                            if (flags & 0x2000000)
                                vertex.uv2 = {real(colors, uv2At + model.uv2 + U(mesh.offset + original) * 8),
                                              real(colors, uv2At + model.uv2 + U(mesh.offset + original) * 8 + 4)};
                            if (!bounds)
                            {
                                out.bounds_min = out.bounds_max = vertex.position;
                                bounds = true;
                            }
                            else
                                for (unsigned i = 0; i < 3; ++i)
                                {
                                    out.bounds_min[i] = std::min(out.bounds_min[i], vertex.position[i]);
                                    out.bounds_max[i] = std::max(out.bounds_max[i], vertex.position[i]);
                                }
                            out.vertices.push_back(std::move(vertex));
                        }
                        for (unsigned strip = 0; strip < strips; ++strip)
                        {
                            const auto q = stripsAt + U(strip) * 35;
                            const auto n = number(x, q);
                            const auto first = number(x, q + 4, indices);
                            const auto stripVertices = number(x, q + 8, vertices);
                            const auto firstVertex = number(x, q + 12, vertices);
                            if (x.u8(q + 18) != 1 || n % 3 || first > indices || n > indices - first ||
                                firstVertex > vertices || stripVertices > vertices - firstVertex)
                                bad("unsupported VTX strip topology/range");
                            const auto changes = number(x, q + 19);
                            (void)table(x, q, q + 23, changes, 8);
                            for (unsigned i = 0; i < n; ++i)
                            {
                                const auto index = x.u16(indexAt + U(first + i) * 2);
                                if (index >= vertices)
                                    bad("strip index references absent group vertex");
                                out.indices.push_back(sub.first_vertex + index);
                            }
                        }
                        sub.index_count = narrow(out.indices.size()) - sub.first_index;
                        out.submeshes.push_back(sub);
                    }
                }
            }
        }
    }
    out.warnings.push_back(
        std::string(native8 ? "Native MDL8 IDST54 component geometry and complete VVD/VVW influences."
                    : tf1   ? "TF1 IDST52 companion geometry and original VVD weights."
                            : "TF|2 IDST53 native geometry and original VVD weights.") +
        " Procedural bones, flex drivers and included animation composition are not simulated by this parser.");
    return out;
}
} // shared original component decoder
ModelPreview parse_tf2_model_preview(std::span<const std::uint8_t> bytes, const Tf2ModelCompanions &companions)
{
    return parse_component_model(bytes, companions, false);
}
ModelPreview parse_rpak_mdl8_components(std::span<const std::uint8_t> bytes, const Tf2ModelCompanions &companions)
{
    return parse_component_model(bytes, companions, true);
}
std::string tf2_model_preview_blocker(std::span<const std::uint8_t> mdl, const Tf2ModelCompanions &companions)
{
    try
    {
        (void)parse_tf2_model_preview(mdl, companions);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ModelPreview tf2_model_material_references(const Package &p, const Asset &a)
{
    if (!is_vpk_package(p) || a.index >= p.assets.size() || p.assets[a.index].name != a.name)
        bad("selected MDL does not belong to VPK");
    auto exported = export_vpk(p, a, false);
    if (exported.files.size() != 1)
        bad("MDL member did not export one file");
    return parse_component_model(exported.files[0].bytes, {}, false, true);
}
ModelPreview preview_tf2_model(const Package &p, const Asset &a, Bytes *source_output)
{
    if (!is_vpk_package(p) || a.index >= p.assets.size() || p.assets[a.index].name != a.name)
        bad("selected MDL does not belong to VPK");
    auto exported = export_vpk(p, a, false);
    if (exported.files.size() != 1)
        bad("MDL VPK member did not produce one file");
    auto &mdl = exported.files.front().bytes;
    View v{mdl};
    v.require(0, 84);
    const bool tf1 = v.u32(4) == 52;
    if (!tf1)
        v.require(0, 460);
    auto stem = path_utf8(a.name);
    stem.replace_extension();
    const auto name = path_text(stem);
    Bytes vtx, vvd, vvc;
    if (tf1 || !v.u32(444))
    {
        for (std::size_t i = 0; vtx.empty() && i < kStripFileSuffixes.size(); ++i)
            vtx = extract_member(p, name + std::string(kStripFileSuffixes[i]));
    }
    if (tf1 || !v.u32(448))
        vvd = extract_member(p, name + ".vvd");
    if ((v.u32(tf1 ? 152 : 156) & 0x3000000) && (tf1 || !v.u32(452)))
        vvc = extract_member(p, name + ".vvc");
    auto preview = parse_tf2_model_preview(mdl, {vtx, vvd, vvc});
    if (source_output)
        *source_output = std::move(mdl);
    return preview;
}
ModelPreview preview_tf2_model_file(const fs::path &path)
{
    auto mdl = read_file(path);
    View v{mdl};
    v.require(0, 84);
    const bool tf1 = v.u32(4) == 52;
    if (!tf1)
        v.require(0, 460);
    auto stem = path;
    stem.replace_extension();
    auto companion = [&](std::string_view extension) {
        auto candidate = stem;
        candidate += extension;
        if (!fs::is_regular_file(candidate))
            return Bytes{};
        return read_file(candidate);
    };
    Bytes vtx, vvd, vvc;
    if (tf1 || !v.u32(444))
    {
        for (std::size_t i = 0; vtx.empty() && i < kStripFileSuffixes.size(); ++i)
            vtx = companion(kStripFileSuffixes[i]);
    }
    if (tf1 || !v.u32(448))
        vvd = companion(".vvd");
    if ((v.u32(tf1 ? 152 : 156) & 0x3000000) && (tf1 || !v.u32(452)))
        vvc = companion(".vvc");
    return parse_tf2_model_preview(mdl, {vtx, vvd, vvc});
}
}
