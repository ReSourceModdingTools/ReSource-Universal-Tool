#include "formats/model_preview.hpp"
#include "formats/tf2_model_preview.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <functional>

namespace rsr
{
namespace
{
[[noreturn]] void bad(std::string_view why)
{
    throw Error("model preview: " + std::string(why));
}
std::int32_t si(View v, std::uint64_t p)
{
    return std::bit_cast<std::int32_t>(v.u32(p));
}
float fl(View v, std::uint64_t p)
{
    float f = std::bit_cast<float>(v.u32(p));
    if (!std::isfinite(f))
        bad("nonfinite float");
    return f;
}
std::uint64_t relative(View v, std::uint64_t base, std::int32_t delta)
{
    auto target = static_cast<std::int64_t>(base) + delta;
    if (target < 0)
        bad("negative relative pointer");
    v.require(target, 1);
    return target;
}
std::string str(View v, std::uint64_t base, std::uint64_t field)
{
    auto n = si(v, field);
    // Bounded by the view itself; cstring throws when the name is unterminated.
    return n ? v.cstring(relative(v, base, n), std::numeric_limits<std::size_t>::max()) : std::string{};
}
std::string fixed_name(View v, std::uint64_t p, std::size_t n)
{
    v.require(p, n);
    std::string s;
    for (std::size_t i = 0; i < n && v.u8(p + i); ++i)
        s.push_back(static_cast<char>(v.u8(p + i)));
    return s;
}
std::uint32_t count(View v, std::uint64_t at, std::uint32_t limit)
{
    auto c = si(v, at);
    if (c < 0 || static_cast<std::uint32_t>(c) > limit)
        bad("count outside supported bounds");
    return c;
}
std::uint64_t table(View v, std::uint64_t base, std::uint64_t field, std::uint64_t n, std::uint64_t stride)
{
    if (!n)
        return 0;
    auto p = relative(v, base, si(v, field));
    v.require(p, n * stride);
    return p;
}
PreviewMatrix product(const PreviewMatrix &a, const PreviewMatrix &b)
{
    PreviewMatrix r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
        {
            for (int k = 0; k < 3; ++k)
                r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
            if (j == 3)
                r[i * 4 + j] += a[i * 4 + 3];
            if (!std::isfinite(r[i * 4 + j]))
                bad("nonfinite composed transform");
        }
    return r;
}
PreviewMatrix local_matrix(const PreviewBone &b)
{
    auto q = b.rotation;
    float d = 0;
    for (auto x : q)
        d += x * x;
    if (std::abs(d - 1) > 0.01f)
        bad("bone quaternion is not normalized");
    float x = q[0], y = q[1], z = q[2], w = q[3];
    PreviewMatrix m = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),     b.position[0],
                       2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),     b.position[1],
                       2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y), b.position[2]};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i * 4 + j] *= b.scale[j];
    return m;
}
struct MeshIdentity
{
    std::uint32_t part, model, material, native_mesh = UINT32_MAX;
};
std::uint32_t narrow(std::size_t n)
{
    if (n > UINT32_MAX)
        bad("scene exceeds uint32 indexing");
    return static_cast<std::uint32_t>(n);
}
PreviewVec3 unpack_normal(std::uint32_t p)
{
    float a = float((p >> 10) & 511) - 256.f, b = float((p >> 19) & 511) - 256.f, c = (p & (1u << 28)) ? -255.f : 255.f;
    float inv = 1 / std::sqrt(a * a + b * b + c * c);
    a *= inv;
    b *= inv;
    c *= inv;
    switch ((p >> 29) & 3)
    {
    case 0:
        return {c, b, a};
    case 1:
        return {a, c, b};
    case 2:
        return {b, a, c};
    default:
        bad("invalid packed normal dominant axis");
    }
}
}

namespace
{
std::pair<ModelPreview, std::vector<MeshIdentity>> compact_metadata(View v, const NativeModelProfile &profile)
{
    // Reuses the field extraction and TRS contract of our authored compact rig
    // preview. Rest positions/scales/inverse binds all come from native data.
    auto offset = [](unsigned raw) {
        return std::uint64_t(raw & 0xfffe) << (4 * (raw & 1));
    };
    auto string = [&](std::uint64_t base, std::uint64_t field) {
        return v.u16(field) ? v.cstring(base + offset(v.u16(field)), std::numeric_limits<std::size_t>::max())
                            : std::string{};
    };
    ModelPreview out;
    out.name = fixed_name(v, 10, 33);
    const unsigned bones = v.u16(116);
    if (bones > 4096)
        bad("Compact model bone count exceeds 4096");
    const auto headers = offset(v.u16(118)), data = offset(v.u16(120));
    const bool linear = profile.studio_header >= 228 && profile.bone_stride == 16;
    v.require(headers, std::uint64_t(bones) * 12);
    v.require(data, std::uint64_t(bones) * (linear ? 16 : 128));
    const auto linear_field = profile.studio_header == 244 ? 218u : 202u;
    const auto linear_table = linear ? offset(v.u16(linear_field)) : 0;
    if (linear && bones)
    {
        v.require(linear_table, 18);
        if (v.u16(linear_table) != bones)
            bad("Compact linear-bone count differs from native skeleton");
    }
    out.bones.resize(bones);
    for (unsigned i = 0; i < bones; ++i)
    {
        const auto h = headers + std::uint64_t(i) * 12, d = data + std::uint64_t(i) * (linear ? 16 : 128);
        auto &b = out.bones[i];
        b.name = string(h, h + 10);
        b.parent = std::bit_cast<std::int16_t>(v.u16(d + (linear ? 0 : 116)));
        if (b.parent < -1 || b.parent >= int(bones))
            bad("Compact model bone parent invalid");
        auto table = [&](unsigned field, unsigned stride) {
            const auto at = linear_table + offset(v.u16(linear_table + field));
            v.require(at, std::uint64_t(bones) * stride);
            return at + std::uint64_t(i) * stride;
        };
        for (unsigned c = 0; c < 12; ++c)
            b.inverse_bind[c] = fl(v, (linear ? table(12, 48) : d) + c * 4);
        for (unsigned c = 0; c < 3; ++c)
        {
            b.position[c] = fl(v, (linear ? table(6, 12) : d + 64) + c * 4);
            b.euler[c] = fl(v, (linear ? table(10, 12) : d + 92) + c * 4);
            b.scale[c] = fl(v, (linear ? table(16, 12) : d + 104) + c * 4);
        }
        for (unsigned c = 0; c < 4; ++c)
            b.rotation[c] = fl(v, (linear ? table(8, 16) : d + 76) + c * 4);
        b.local = local_matrix(b);
    }
    std::vector<unsigned char> state(bones);
    for (unsigned i = 0; i < bones; ++i)
    {
        std::vector<unsigned> chain;
        int at = int(i);
        while (at >= 0 && state[unsigned(at)] != 2)
        {
            if (state[unsigned(at)] == 1)
                bad("Compact model bone hierarchy cycle");
            state[unsigned(at)] = 1;
            chain.push_back(unsigned(at));
            at = out.bones[unsigned(at)].parent;
        }
        while (!chain.empty())
        {
            const auto index = chain.back();
            chain.pop_back();
            auto &b = out.bones[index];
            b.world = b.parent < 0 ? b.local : product(out.bones[unsigned(b.parent)].world, b.local);
            state[index] = 2;
        }
    }
    const unsigned attachments = v.u8(131);
    const auto attachment_table = offset(v.u16(132));
    v.require(attachment_table, std::uint64_t(attachments) * 56);
    for (unsigned i = 0; i < attachments; ++i)
    {
        const auto at = attachment_table + std::uint64_t(i) * 56;
        PreviewAttachment a;
        a.name = string(at, at);
        a.bone = v.u16(at + 2);
        a.flags = v.u32(at + 4);
        if (a.bone >= bones)
            bad("Compact model attachment parent invalid");
        for (unsigned c = 0; c < 12; ++c)
            a.local[c] = fl(v, at + 8 + c * 4);
        a.world = product(out.bones[a.bone].world, a.local);
        out.attachments.push_back(std::move(a));
    }
    const unsigned textures = v.u16(144), columns = v.u16(148), families = v.u16(150);
    const auto texture_table = offset(v.u16(146)), skins = offset(v.u16(152));
    v.require(texture_table, std::uint64_t(textures) * 8);
    if (std::uint64_t(columns) * families > 16777216)
        bad("Compact model skin table exceeds bounds");
    v.require(skins, std::uint64_t(columns) * families * 2);
    for (unsigned i = 0; i < textures; ++i)
        out.materials.push_back({{}, v.u64(texture_table + std::uint64_t(i) * 8)});
    for (unsigned f = 0; f < families; ++f)
    {
        std::vector<std::uint16_t> skin;
        for (unsigned c = 0; c < columns; ++c)
        {
            const auto material = v.u16(skins + (std::uint64_t(f) * columns + c) * 2);
            if (material >= textures)
                bad("Compact model skin material absent");
            skin.push_back(material);
        }
        out.skin_families.push_back(std::move(skin));
    }
    const unsigned parts = v.u16(154);
    const auto part_table = offset(v.u16(156));
    v.require(part_table, std::uint64_t(parts) * 16);
    std::vector<MeshIdentity> identities;
    for (unsigned i = 0; i < parts; ++i)
    {
        const auto p = part_table + std::uint64_t(i) * 16;
        PreviewBodypart part;
        part.name = string(p, p);
        part.base = si(v, p + 4);
        const auto n = count(v, p + 8, 65536);
        const auto models = p + offset(v.u16(p + 2));
        v.require(models, std::uint64_t(n) * 10);
        for (unsigned j = 0; j < n; ++j)
        {
            const auto model = models + std::uint64_t(j) * 10;
            part.models.push_back(string(model, model));
            const unsigned total = v.u16(model + 2), base = v.u16(model + 4), blend = v.u16(model + 6);
            if (base > total || blend > total - base)
                bad("Compact bodymodel mesh counts disagree");
            if (blend)
                out.warnings.push_back("Neutral base meshes shown; native blend-shape controls are not simulated, "
                                       "matching Alpha preview.");
            const auto meshes = model + offset(v.u16(model + 8));
            v.require(meshes, std::uint64_t(base) * 20);
            for (unsigned k = 0; k < base; ++k)
            {
                const auto material = v.u16(meshes + std::uint64_t(k) * 20);
                if (material >= (families ? columns : textures))
                    bad("Compact mesh material slot is outside native skin table");
                identities.push_back({i, j, material, v.u16(meshes + std::uint64_t(k) * 20 + 2)});
            }
        }
        out.bodyparts.push_back(std::move(part));
    }
    return {std::move(out), std::move(identities)};
}
// Convert only the declared self-relative VG2/3 stream layout into the common
// table view consumed by our existing vertex/index/weight decoder. Native
// exports remain unmodified. This does not reinterpret serialized page tails.
Bytes normalized_group_geometry(View studio, View source, const NativeModelProfile &profile, unsigned bones,
                                std::span<const MeshIdentity> selected)
{
    if (profile.vg_revision < 2 || profile.vg_revision > 4)
        bad("unsupported native VG normalization profile");
    const auto offset = [](unsigned raw) {
        return std::uint64_t(raw & 0xfffe) << (4 * (raw & 1));
    };
    const auto field = profile.group_offset_field;
    const auto groups = profile.compact ? unsigned(studio.u16(profile.group_count_field))
                                        : count(studio, profile.group_count_field, 256);
    if (!groups || groups > 256)
        bad("Native VG group count invalid");
    const auto group_table =
        profile.compact ? field + offset(studio.u16(field)) : relative(studio, field, si(studio, field));
    studio.require(group_table, std::uint64_t(groups) * 16);
    struct Mesh
    {
        std::uint64_t flags = 0;
        unsigned vertices = 0, stride = 0;
        Bytes vertex, index, extra, legacy, strips;
    };
    struct Lod
    {
        unsigned level = 0;
        float distance = 0;
        std::vector<Mesh> meshes;
    };
    std::vector<Lod> lods;
    std::uint64_t cursor = 0, decoded_bytes = 0;
    auto read = [&](View v, std::uint64_t at, std::uint64_t n) {
        if (n > 512ull * 1024 * 1024 - decoded_bytes)
            bad("Normalized VG expanded stream budget exceeds 512MiB");
        decoded_bytes += n;
        const auto bytes = v.slice(at, n).bytes;
        return Bytes(bytes.begin(), bytes.end());
    };
    for (unsigned group = 0; group < groups; ++group)
    {
        const auto size = studio.u32(group_table + group * 16 + (profile.compact ? 8 : 4));
        const auto g = source.slice(cursor, size);
        g.require(0, profile.compact ? 8 : 32);
        if (!profile.compact && (g.u32(0) != 0x47567430 || g.u32(4) != 1))
            bad("Native VG group signature invalid");
        const auto n = profile.compact ? unsigned(g.u8(1)) : count(g, 12, 8);
        if (!n || n > 8)
            bad("Native VG group LOD count invalid");
        const auto lod_delta = profile.compact ? std::int64_t(g.u32(4)) : std::bit_cast<std::int64_t>(g.u64(24));
        const auto lod_base = profile.compact ? 4u : 24u;
        if (lod_delta < 0 || std::uint64_t(lod_delta) > g.size())
            bad("Native VG LOD pointer invalid");
        const auto lod_table = lod_base + std::uint64_t(lod_delta);
        const unsigned lod_stride = profile.compact ? 8 : 24;
        g.require(lod_table, std::uint64_t(n) * lod_stride);
        for (unsigned l = 0; l < n; ++l)
        {
            if (lods.size() >= 8)
                bad("Native model has more than 8 LOD records");
            const auto at = lod_table + l * lod_stride;
            Lod lod;
            lod.level = g.u8(at + (profile.compact ? 2 : 10));
            if (profile.compact)
            {
                const auto thresholds = profile.group_offset_field + 4;
                const auto count = studio.u16(thresholds + 2);
                if (lod.level >= count)
                    bad("Native compact LOD has no declared switch threshold");
                lod.distance = fl(studio, thresholds + offset(studio.u16(thresholds)) + std::uint64_t(lod.level) * 4);
            }
            else
                lod.distance = fl(g, at + 12);
            const unsigned meshes = g.u8(at + (profile.compact ? 0 : 8));
            const auto mesh_base = at + (profile.compact ? 4 : 16);
            const auto mesh_delta =
                profile.compact ? std::int64_t(g.u32(mesh_base)) : std::bit_cast<std::int64_t>(g.u64(mesh_base));
            if (mesh_delta < 0 || std::uint64_t(mesh_delta) > g.size())
                bad("Native VG mesh pointer invalid");
            const auto table = mesh_base + std::uint64_t(mesh_delta);
            const unsigned stride = profile.compact ? 48 : profile.vg_revision == 3 ? 112 : 96;
            g.require(table, std::uint64_t(meshes) * stride);
            for (unsigned j = 0; j < meshes; ++j)
            {
                const auto m = table + std::uint64_t(j) * stride;
                Mesh mesh;
                // Alpha selects only Studio base-mesh IDs; blend-only VG slots are not
                // interpreted as ordinary vertex records or silently relabeled as base.
                const bool selected_mesh = std::any_of(selected.begin(), selected.end(),
                                                       [&](const MeshIdentity &item) { return item.native_mesh == j; });
                if (profile.vg_revision >= 3)
                {
                    const auto blend_size = profile.compact ? std::uint64_t(g.u32(m + 44)) : g.u64(m + 104);
                    if (blend_size)
                    {
                        const auto blend_field = profile.compact ? 40u : 96u;
                        const auto delta = profile.compact ? std::int64_t(g.u32(m + blend_field))
                                                           : std::bit_cast<std::int64_t>(g.u64(m + blend_field));
                        if (delta < 0 || std::uint64_t(delta) > g.size())
                            bad("Native blend-shape stream offset invalid");
                        g.require(m + blend_field + std::uint64_t(delta), blend_size);
                    }
                }
                if (!selected_mesh)
                {
                    lod.meshes.push_back(std::move(mesh));
                    continue;
                }
                mesh.flags = g.u64(m);
                mesh.vertices = g.u32(m + (profile.compact ? 8 : 12));
                const auto encoded = profile.compact ? std::uint64_t(g.u32(m + 20)) : g.u64(m + 24);
                const auto indices = profile.compact ? encoded & 0x0fffffffull : encoded & 0x00ffffffffffffffull,
                           type = encoded >> (profile.compact ? 28 : 56);
                if (type > 1)
                    bad("Native VG index topology is not verified triangle-list");
                if (indices > UINT32_MAX || indices % 3)
                    bad("Native VG index count invalid");
                auto buffer = [&](unsigned field, std::uint64_t bytes) {
                    if (!bytes)
                        return Bytes{};
                    const auto delta = profile.compact ? std::int64_t(g.u32(m + field))
                                                       : std::bit_cast<std::int64_t>(g.u64(m + field));
                    if (delta < 0 || std::uint64_t(delta) > g.size())
                        bad("Native VG stream relative offset invalid");
                    return read(g, m + field + std::uint64_t(delta), bytes);
                };
                mesh.index = buffer(16, indices * 2);
                const auto bytes = profile.compact ? std::uint64_t(g.u32(m + 28)) : g.u64(m + 40);
                if (bytes > 512 * 1024 * 1024 || mesh.vertices && !bytes || mesh.vertices && bytes % mesh.vertices)
                    bad("Native VG vertex byte count/stride invalid");
                mesh.stride = mesh.vertices ? unsigned(bytes / mesh.vertices) : 0;
                mesh.vertex = buffer(profile.compact ? 24 : 32, bytes);
                mesh.extra = buffer(profile.compact ? 32 : 48, profile.compact ? g.u32(m + 36) : g.u64(m + 56));
                if (profile.vg_revision == 2)
                {
                    const auto weights = g.u64(m + 72), strips = g.u64(m + 88);
                    if (weights > UINT32_MAX || strips > UINT32_MAX)
                        bad("Native VG legacy stream count too large");
                    mesh.legacy = buffer(64, weights * 16);
                    mesh.strips = buffer(80, strips * 35);
                }
                lod.meshes.push_back(std::move(mesh));
            }
            lods.push_back(std::move(lod));
        }
        cursor += size;
    }
    if (cursor != source.size())
        bad("native VG concatenation differs from declared complete group sizes");
    std::sort(lods.begin(), lods.end(), [](const Lod &a, const Lod &b) { return a.level < b.level; });
    if (lods.empty() || lods.size() > 8)
        bad("native VG has no bounded LOD table");
    Bytes out(224);
    auto put = [&](std::uint64_t at, std::uint64_t value, unsigned n = 4) {
        if (at + n > out.size())
            bad("normalized VG output field overflow");
        for (unsigned i = 0; i < n; ++i)
            out[size_t(at + i)] = std::uint8_t(value >> (8 * i));
    };
    auto append = [&](const Bytes &bytes) {
        if (bytes.size() > 512ull * 1024 * 1024 - out.size())
            bad("normalized VG exceeds 512MiB");
        const auto at = out.size();
        out.insert(out.end(), bytes.begin(), bytes.end());
        return std::uint64_t(at);
    };
    Bytes mesh_table, index_buffer, vertex_buffer, extra_buffer, legacy_buffer, strip_buffer, lod_table;
    auto field_put = [](Bytes &bytes, std::size_t at, std::uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            bytes.at(at + i) = std::uint8_t(value >> (8 * i));
    };
    unsigned total_meshes = 0;
    for (unsigned l = 0; l < lods.size(); ++l)
    {
        const auto &lod = lods[l];
        if (lod.level != l || total_meshes + lod.meshes.size() > 65535)
            bad("native VG LOD indices/mesh counts invalid");
        const auto lp = lod_table.size();
        lod_table.resize(lp + 8);
        field_put(lod_table, lp, total_meshes, 2);
        field_put(lod_table, lp + 2, lod.meshes.size(), 2);
        field_put(lod_table, lp + 4, std::bit_cast<std::uint32_t>(lod.distance), 4);
        for (const auto &mesh : lod.meshes)
        {
            const auto at = mesh_table.size();
            mesh_table.resize(at + 72);
            field_put(mesh_table, at, mesh.flags, 8);
            field_put(mesh_table, at + 8, vertex_buffer.size(), 4);
            field_put(mesh_table, at + 12, mesh.stride, 4);
            field_put(mesh_table, at + 16, mesh.vertices, 4);
            field_put(mesh_table, at + 24, extra_buffer.size(), 4);
            field_put(mesh_table, at + 28, mesh.extra.size(), 4);
            field_put(mesh_table, at + 32, index_buffer.size() / 2, 4);
            field_put(mesh_table, at + 36, mesh.index.size() / 2, 4);
            field_put(mesh_table, at + 40, legacy_buffer.size() / 16, 4);
            field_put(mesh_table, at + 44, mesh.legacy.size() / 16, 4);
            field_put(mesh_table, at + 48, strip_buffer.size() / 35, 4);
            field_put(mesh_table, at + 52, mesh.strips.size() / 35, 4);
            for (auto pair : {std::pair{&vertex_buffer, &mesh.vertex}, std::pair{&index_buffer, &mesh.index},
                              std::pair{&extra_buffer, &mesh.extra}, std::pair{&legacy_buffer, &mesh.legacy},
                              std::pair{&strip_buffer, &mesh.strips}})
                pair.first->insert(pair.first->end(), pair.second->begin(), pair.second->end());
            ++total_meshes;
        }
    }
    // Remaps are declared in Studio for VG2–4; an absent table uses the
    // native identity palette. Later compact profiles widen its entries to16bit.
    const unsigned map_stride = profile.bone_map_16 ? 2 : 1;
    const auto map_field = profile.compact ? 176u : profile.group_offset_field - 24;
    const auto map_count = profile.compact ? unsigned(studio.u16(map_field + 2)) : count(studio, map_field + 4, 4096);
    Bytes remap;
    if (map_count)
    {
        const auto at = map_field + (profile.compact ? offset(studio.u16(map_field)) : studio.u32(map_field));
        const auto bytes = studio.slice(at, std::uint64_t(map_count) * map_stride).bytes;
        remap.assign(bytes.begin(), bytes.end());
        for (unsigned i = 0; i < map_count; ++i)
            if (unsigned(map_stride == 2 ? View{remap}.u16(i * 2) : View{remap}.u8(i)) >= bones)
                bad("Native VG bone palette references absent skeleton bone");
    }
    else
    {
        const auto entries = std::min(bones, profile.bone_map_16 ? 1024u : 256u);
        remap.resize(entries * map_stride);
        for (unsigned i = 0; i < entries; ++i)
            for (unsigned b = 0; b < map_stride; ++b)
                remap[i * map_stride + b] = std::uint8_t(i >> (b * 8));
    }
    auto table = [&](unsigned field, const Bytes &bytes, unsigned stride) {
        put(field, append(bytes), 8);
        put(field + 8, bytes.size() / stride, 8);
    };
    out.reserve(out.size() + remap.size() + mesh_table.size() + index_buffer.size() + vertex_buffer.size() +
                extra_buffer.size() + lod_table.size() + legacy_buffer.size() + strip_buffer.size());
    table(16, remap, map_stride);
    table(32, mesh_table, 72);
    table(48, index_buffer, 2);
    table(64, vertex_buffer, 1);
    table(80, extra_buffer, 1);
    table(112, lod_table, 8);
    table(128, legacy_buffer, 16);
    table(144, strip_buffer, 35);
    put(0, 0x47567430);
    put(4, 1);
    put(12, out.size());
    return out;
}
}

ModelPreview parse_studio_model_preview(std::span<const std::uint8_t> rmdl, std::span<const std::uint8_t> vg)
{
    return parse_studio_model_preview(rmdl, vg, NativeModelProfile{});
}
ModelPreview parse_studio_model_preview(std::span<const std::uint8_t> rmdl, std::span<const std::uint8_t> vg,
                                        const NativeModelProfile &profile)
{
    if (!profile.model_stride)
        bad("Native MDL13 model-record minor cannot be established from declared mesh/table offsets");
    View r{rmdl};
    r.require(0, profile.studio_header);
    Bytes normalized;
    if (!profile.compact && (r.u32(0) != 0x54534449 || r.u32(4) != 54 || r.u32(80) != r.size()))
        bad("requires complete S3 IDST54 native model");
    ModelPreview out;
    std::vector<MeshIdentity> identities;
    const unsigned nb = profile.compact ? r.u16(116) : count(r, 160, 4096);
    const bool packed_legacy_weights = (r.u32(profile.compact ? 0 : 156) & 0x4000) != 0;
    if (profile.compact)
    {
        auto decoded = compact_metadata(r, profile);
        out = std::move(decoded.first);
        identities = std::move(decoded.second);
    }
    else
    {
        out.name = fixed_name(r, 16, 64);
        // studiohdr flags (+0x9C, 0x800 = no forced fade) and fadeDistance (+0x16C):
        // retail static-prop fade.
        out.studio_flags = r.u32(156);
        PreviewVec3 eye{};
        for (int k = 0; k < 3; ++k)
            eye[k] = std::bit_cast<float>(r.u32(84 + 4 * k));
        if (std::all_of(eye.begin(), eye.end(), [](float x) { return std::isfinite(x); }) && eye != PreviewVec3{})
            out.eye_position = eye;
        if (r.size() >= 0x170)
        {
            const float fade = std::bit_cast<float>(r.u32(0x16c));
            out.fade_distance = std::isfinite(fade) ? fade : 0.f;
        }
        auto bp = table(r, 0, 164, nb, profile.bone_stride);
        out.bones.resize(nb);
        for (std::uint32_t i = 0; i < nb; ++i)
        {
            auto p = bp + i * profile.bone_stride;
            auto &b = out.bones[i];
            b.name = str(r, p, p);
            b.parent = si(r, p + 4);
            if (b.parent < -1 || b.parent >= static_cast<std::int32_t>(nb))
                bad("invalid bone parent");
            for (int k = 0; k < 3; ++k)
            {
                b.position[k] = fl(r, p + 32 + k * 4);
                b.scale[k] = fl(r, p + 72 + k * 4);
                b.euler[k] = fl(r, p + 60 + k * 4);
            }
            for (int k = 0; k < 4; ++k)
                b.rotation[k] = fl(r, p + 44 + k * 4);
            for (int k = 0; k < 12; ++k)
                b.inverse_bind[k] = fl(r, p + 84 + k * 4);
            b.local = local_matrix(b);
        }
        std::vector<unsigned char> state(nb);
        // Iterative parent traversal handles unsorted native bone tables without recursive stack growth.
        for (std::uint32_t i = 0; i < nb; ++i)
        {
            std::vector<std::uint32_t> chain;
            auto n = static_cast<std::int32_t>(i);
            while (n >= 0 && state[n] != 2)
            {
                if (state[n] == 1)
                    bad("bone parent cycle");
                state[n] = 1;
                chain.push_back(n);
                n = out.bones[n].parent;
            }
            while (!chain.empty())
            {
                auto j = chain.back();
                chain.pop_back();
                auto &b = out.bones[j];
                b.world = b.parent < 0 ? b.local : product(out.bones[b.parent].world, b.local);
                state[j] = 2;
            }
        }
        const unsigned shifted = profile.vg_revision == 3 ? 8 : 0;
        auto na = count(r, 244 + shifted, 65536);
        auto ap = table(r, 0, 248 + shifted, na, 60);
        for (std::uint32_t i = 0; i < na; ++i)
        {
            auto p = ap + i * 60;
            PreviewAttachment a;
            a.name = str(r, p, p);
            a.flags = r.u32(p + 4);
            a.bone = r.u32(p + 8);
            if (a.bone >= nb)
                bad("attachment bone outside skeleton");
            for (int k = 0; k < 12; ++k)
                a.local[k] = fl(r, p + 12 + k * 4);
            a.world = product(out.bones[a.bone].world, a.local);
            out.attachments.push_back(std::move(a));
        }
        auto nt = count(r, 208 + shifted, 65536);
        auto tp = table(r, 0, 212 + shifted, nt, 12);
        for (std::uint32_t i = 0; i < nt; ++i)
        {
            auto p = tp + i * 12;
            out.materials.push_back({str(r, p, p), r.u64(p + 4)});
        }
        auto ns = count(r, 224 + shifted, 65536), nf = count(r, 228 + shifted, 65536);
        if (std::uint64_t(ns) * nf > 16777216)
            bad("skin table too large");
        auto sp = table(r, 0, 232 + shifted, std::uint64_t(ns) * nf, 2);
        for (std::uint32_t f = 0; f < nf; ++f)
        {
            std::vector<std::uint16_t> skin;
            for (std::uint32_t i = 0; i < ns; ++i)
            {
                auto m = r.u16(sp + (std::uint64_t(f) * ns + i) * 2);
                if (m >= nt)
                    bad("skin material outside table");
                skin.push_back(m);
            }
            out.skin_families.push_back(std::move(skin));
        }
        out.skin_names.resize(nf);
        if (nf)
            out.skin_names[0] = "Default";
        // IDST54 stores file-relative name pointers after the aligned skin matrix.
        const auto name_table = (sp + std::uint64_t(ns) * nf * 2 + 3) & ~std::uint64_t(3);
        for (unsigned f = 1; f < nf; ++f)
        {
            auto &name = out.skin_names[f];
            name = "Skin " + std::to_string(f);
            const auto field = name_table + std::uint64_t(f - 1) * 4;
            if (field + 4 <= r.size())
                try
                {
                    const auto target = r.u32(field);
                    if (target > field && target < r.size())
                    {
                        auto authored = r.cstring(target, std::numeric_limits<std::size_t>::max());
                        if (!authored.empty() &&
                            std::all_of(authored.begin(), authored.end(), [](unsigned char c) { return c >= 32; }))
                            name = std::move(authored);
                    }
                }
                catch (const Error &)
                {
                }
        }
        auto np = count(r, 236 + shifted, 65536);
        auto pp = table(r, 0, 240 + shifted, np, profile.bodypart_stride);
        for (std::uint32_t i = 0; i < np; ++i)
        {
            auto p = pp + i * profile.bodypart_stride;
            PreviewBodypart part;
            part.name = str(r, p, p);
            part.base = si(r, p + 8);
            auto nm = count(r, p + 4, 65536);
            auto mp = table(r, p, p + 12, nm, profile.model_stride);
            for (std::uint32_t j = 0; j < nm; ++j)
            {
                auto m = mp + j * profile.model_stride;
                part.models.push_back(fixed_name(r, m, 64));
                if (profile.vg_revision == 3 && count(r, m + 84, 65536))
                    out.warnings.push_back("Neutral base meshes shown; native blend-shape controls are not "
                                           "simulated, matching Alpha preview.");
                auto nmsh = count(r, m + (profile.vg_revision == 3 ? 80 : 76), 65536);
                auto msh = table(r, m, m + (profile.vg_revision == 3 ? 88 : 80), nmsh, profile.mesh_stride);
                for (std::uint32_t k = 0; k < nmsh; ++k)
                {
                    auto slot = profile.vg_revision == 3 ? r.u16(msh + k * profile.mesh_stride)
                                                         : r.u32(msh + k * profile.mesh_stride);
                    if (nf ? slot >= ns : slot >= nt)
                        bad("mesh material slot outside skin table");
                    identities.push_back(
                        {i, j, slot, profile.vg_revision > 1 ? r.u32(msh + k * profile.mesh_stride + 16) : UINT32_MAX});
                }
            }
            out.bodyparts.push_back(std::move(part));
        }
    }
    if (profile.vg_revision > 1)
    {
        normalized = normalized_group_geometry(r, View{vg}, profile, nb, identities);
        vg = normalized;
    }
    View v{vg};
    v.require(0, 224);
    if (v.u32(0) != 0x47567430 || v.u32(4) != 1 || v.u32(12) != v.size())
        bad("requires complete normalized VG revision1");
    auto range = [&](std::uint64_t o, std::uint64_t c, std::uint64_t stride) {
        auto p = v.u64(o), n = v.u64(c);
        if (n > v.size() / stride)
            bad("VG table count exceeds file");
        v.require(p, n * stride);
        return std::pair{p, n};
    };
    auto [remap, nremap] = range(16, 24, profile.bone_map_16 ? 2 : 1);
    auto [meshes, nmesh] = range(32, 40, 72);
    auto [indices, nindices] = range(48, 56, 2);
    auto [vertices, nvertices] = range(64, 72, 1);
    auto [extra, nextra] = range(80, 88, 1);
    auto [lods, nlod] = range(112, 120, 8);
    auto [legacy, nlegacy] = range(128, 136, 16);
    auto [strips, nstrips] = range(144, 152, 35);
    if (!nlod || nlod > 8)
        bad("unsupported LOD count");
    std::vector<unsigned char> used(nmesh);
    bool have_bounds = false;
    for (std::uint32_t lod = 0; lod < nlod; ++lod)
    {
        auto lp = lods + lod * 8;
        auto first = v.u16(lp), num = v.u16(lp + 2);
        out.lod_distances.push_back(fl(v, lp + 4));
        if (std::uint64_t(first) + num > nmesh || (profile.vg_revision == 1 && num != identities.size()))
            bad("VG LOD mesh order cannot be mapped to Studio bodygroups");
        for (std::uint32_t mi = 0; mi < identities.size(); ++mi)
        {
            const auto native_index = profile.vg_revision > 1 ? identities[mi].native_mesh : mi;
            if (native_index >= num)
                bad("Studio base mesh ID is outside native VG LOD slots");
            auto mesh_index = first + native_index;
            if (used[mesh_index]++ && profile.vg_revision == 1)
                bad("overlapping LOD mesh ranges");
            auto p = meshes + mesh_index * 72;
            auto flags = v.u64(p);
            auto vo = v.u32(p + 8), stride = v.u32(p + 12), nv = v.u32(p + 16), io = v.u32(p + 32), ni = v.u32(p + 36),
                 so = v.u32(p + 48), sn = v.u32(p + 52);
            if (std::uint64_t(vo) + std::uint64_t(stride) * nv > nvertices || std::uint64_t(io) + ni > nindices ||
                std::uint64_t(so) + sn > nstrips)
                bad("mesh buffer range outside VG table");
            if (ni % 3)
                bad("non-triangle index buffer");
            for (std::uint32_t s = 0; s < sn; ++s)
            {
                // Strip bone-state-change count/offset (q+19/q+23) are vestigial VTX fields: VG vertex
                // bone indices address the header-level bone remap, and ported VGs carry stale
                // source-VTX offsets with no record data, so they are not drawn or read.
                auto q = strips + (std::uint64_t(so) + s) * 35;
                if (v.u8(q + 18) != 1 || si(v, q + 19) < 0 || si(v, q + 27) != 0)
                    bad("unsupported strip topology");
                if (si(v, q) < 0 || si(v, q + 4) < 0 || std::uint64_t(v.u32(q)) + v.u32(q + 4) > ni)
                    bad("strip index span outside mesh");
            }
            auto identity = identities[mi];
            PreviewSubmesh sub{
                narrow(out.vertices.size()), nv,   narrow(out.indices.size()), ni, lod, identity.part, identity.model,
                identity.material,           flags};
            // Native empty bodygroup/LOD placeholders have zero flags and stride.
            // Preserve their identity without pretending they contain vertex attributes.
            if (!nv)
            {
                if (ni)
                    bad("empty mesh has indices");
                out.submeshes.push_back(sub);
                continue;
            }
            if ((flags & 3) != 1 && (flags & 3) != 2)
                bad("unsupported position packing (flags=" + hex64(flags) + ", vertices=" + std::to_string(nv) + ")");
            const auto frame = flags & 0xf00;
            const bool float_frame = frame == 0x900;
            if (frame != 0x200 && frame != 0xa00 && !float_frame)
                bad("unsupported vertex attribute flags");
            auto uv0 = (flags >> 24) & 15, uv2 = (flags >> 32) & 15, uv3 = (flags >> 36) & 15;
            if (uv0 != 2 || (uv2 && uv2 != 2) || (uv3 && uv3 != 2) ||
                ((flags & 0x1000) != 0) != ((flags & 0x4000) != 0))
                bad("unsupported UV or weight encoding");
            std::uint32_t expected = ((flags & 3) == 2 ? 8 : 12) + (float_frame ? 28 : 4) + ((flags & 0x10) ? 4 : 0) +
                                     8 + (uv2 ? 8 : 0) + (uv3 ? 8 : 0) + ((flags & 0x1000) ? 8 : 0);
            // The stride decides what a vertex stores: some exports declare trailing UV sets their vertices leave out.
            // The attributes before them are unaffected, so those sets are read as absent.
            if (!float_frame)
                for (auto *set : {&uv3, &uv2})
                    if (*set && stride < expected)
                    {
                        *set = 0;
                        expected -= 8;
                    }
            if (stride != expected)
                bad("vertex stride disagrees with attribute profile (flags=" + hex64(flags) + ", stride=" +
                    std::to_string(stride) + ", expected=" + std::to_string(expected) + ", LOD " + std::to_string(lod) +
                    ", mesh " + std::to_string(native_index) + ")");
            auto legacy_start = v.u32(p + 40), legacy_count = v.u32(p + 44);
            auto legacy_influences = [&](std::uint32_t vertex) {
                if (legacy_count != nv || std::uint64_t(legacy_start) + nv > nlegacy)
                    bad("legacy float weight span outside declared table");
                auto w = legacy + (std::uint64_t(legacy_start) + vertex) * 16;
                auto n = v.u8(w + 15);
                // No influences on a 1-bone skeleton: the vertex can only follow that bone.
                if (!n && nb == 1)
                    return std::vector<PreviewInfluence>{{0, 1}};
                if (!n || n > 3)
                    bad("unsupported legacy float influence count (" + std::to_string(n) + " at vertex " +
                        std::to_string(vertex) + " of " + std::to_string(nv) + ", flags=" + hex64(flags) + ", LOD " +
                        std::to_string(lod) + ", mesh " + std::to_string(native_index) + ", bones " +
                        std::to_string(nb) + ")");
                if (packed_legacy_weights)
                {
                    // STUDIOHDR_FLAGS_USES_EXTRA_BONE_WEIGHTS selects the legacy
                    // short/extra-index union. Only its proven neutral rigid form
                    // is needed for unweighted native S3 meshes.
                    if (n != 1 || v.u16(w) != 32767 || v.u16(w + 2) || v.u32(w + 4) || v.u32(w + 8) || v.u8(w + 13) ||
                        v.u8(w + 14))
                        bad("unsupported packed legacy influence profile");
                    auto bone = v.u8(w + 12);
                    if (bone >= nb)
                        bad("packed legacy bone outside skeleton");
                    return std::vector<PreviewInfluence>{{bone, 1}};
                }
                std::vector<PreviewInfluence> result;
                float sum = 0;
                for (std::uint32_t k = 0; k < n; ++k)
                {
                    auto weight = fl(v, w + k * 4);
                    auto bone = v.u8(w + 12 + k);
                    if (bone >= nb || weight < 0 || weight > 1)
                        bad("invalid legacy float influence");
                    result.push_back({bone, weight});
                    sum += weight;
                }
                if (std::abs(sum - 1) > 0.0002f)
                    bad("legacy float weights are not normalized");
                return result;
            };
            for (std::uint32_t j = 0; j < nv; ++j)
            {
                auto q = vertices + vo + std::uint64_t(j) * stride;
                PreviewVertex a;
                if ((flags & 3) == 2)
                {
                    auto xyz = v.u64(q);
                    a.position = {float(xyz & 0x1fffff) / 1024 - 1024, float((xyz >> 21) & 0x1fffff) / 1024 - 1024,
                                  float(xyz >> 42) / 1024 - 2048};
                    q += 8;
                }
                else
                {
                    for (int k = 0; k < 3; ++k)
                        a.position[k] = fl(v, q + k * 4);
                    q += 12;
                }
                if (flags & 0x1000)
                {
                    if (profile.vg_revision > 1)
                    {
                        const auto w0 = v.u16(q), w1 = v.u16(q + 2);
                        const auto packed = v.u32(q + 4);
                        const unsigned count = packed >> 24;
                        const bool complex = packed_legacy_weights;
                        if (count > (complex ? 15u : 2u) || w0 > 32767)
                            bad("Native grouped blend count/weight invalid");
                        auto add = [&](unsigned index, unsigned weight) {
                            if (index >= nremap || weight > 32767)
                                bad("Native grouped bone palette/weight outside range");
                            const unsigned bone = profile.bone_map_16
                                                      ? unsigned(v.u16(remap + std::uint64_t(index) * 2))
                                                      : unsigned(v.u8(remap + index));
                            if (bone >= nb)
                                bad("Native grouped palette maps outside skeleton");
                            a.influences.push_back({bone, float(weight + 1) / 32768.f});
                        };
                        int remaining = 32767;
                        if (complex)
                        {
                            const unsigned first_bone = profile.bone_map_16 ? packed & 1023u : packed & 255u,
                                           last = profile.bone_map_16 ? (packed >> 10) & 1023u : (packed >> 8) & 255u;
                            add(first_bone, w0);
                            remaining -= w0;
                            if (count > 1)
                            {
                                const auto start = std::uint64_t(v.u32(p + 24)) + std::uint64_t(w1) * 4;
                                if (start > nextra || std::uint64_t(count - 1) * 4 > nextra - start)
                                    bad("Native grouped extra weights exceed declared stream");
                                for (unsigned k = 0; k < count - 1; ++k)
                                {
                                    const auto at = extra + start + std::uint64_t(k) * 4;
                                    const auto weight = v.u16(at);
                                    add(v.u16(at + 2), weight);
                                    remaining -= weight;
                                }
                            }
                            if (remaining < 0)
                                bad("Native grouped blend weights exceed total");
                            if (count)
                                add(last, unsigned(remaining));
                        }
                        else
                        {
                            for (unsigned k = 0; k < count; ++k)
                            {
                                const auto weight = v.u16(q + k * 2);
                                add((packed >> (k * 8)) & 255u, weight);
                                remaining -= weight;
                            }
                            if (remaining < 0)
                                bad("Native grouped blend weights exceed total");
                            add((packed >> (count * 8)) & 255u, unsigned(remaining));
                        }
                        q += 8;
                    }
                    else
                    {
                        auto w0 = v.u16(q), w1 = v.u16(q + 2);
                        auto b0 = v.u8(q + 4), b1 = v.u8(q + 5), nc = v.u8(q + 7);
                        q += 8;
                        if (nc > 15 || w0 > 32767)
                            bad("invalid packed bone weights");
                        float remaining = 1;
                        auto add = [&](std::uint32_t bi, float w) {
                            if (bi >= nremap)
                                bad("bone remap index outside table");
                            auto bone = v.u8(remap + bi);
                            if (bone >= nb || w < 0 || !std::isfinite(w))
                                bad("invalid vertex influence");
                            a.influences.push_back({bone, w});
                        };
                        if (!nc)
                            add(b0, 1);
                        else
                        {
                            add(b0, float(w0 + 1) / 32768);
                            remaining -= float(w0) / 32768;
                            if (nc > 1 && !nextra)
                            {
                                // Native no-extra profile stores all three remap indices and
                                // both explicit weights inline. Confirm against its declared
                                // float legacy records instead of interpreting w1 as an offset.
                                if (nc != 2 || w1 > 32767)
                                    bad("unsupported inline influence count");
                                add(b1, float(w1 + 1) / 32768);
                                remaining -= float(w1) / 32768;
                                if (remaining < -0.0002f)
                                    bad("bone weights exceed one");
                                add(v.u8(q - 2), std::max(0.f, remaining));
                                auto reference = legacy_influences(j);
                                if (reference.size() != a.influences.size())
                                    bad("inline and legacy influence counts disagree");
                                for (std::size_t k = 0; k < reference.size(); ++k)
                                    if (reference[k].bone != a.influences[k].bone ||
                                        std::abs(reference[k].weight - a.influences[k].weight) > 0.0001f)
                                        bad("inline and legacy influences disagree");
                            }
                            else
                            {
                                if (nc > 1)
                                {
                                    auto eo = std::uint64_t(v.u32(p + 24)) + std::uint64_t(w1) * 4;
                                    if (eo + std::uint64_t(nc - 1) * 4 > nextra)
                                        bad("extra weight span outside table");
                                    for (std::uint32_t k = 0; k < std::uint32_t(nc - 1); ++k)
                                    {
                                        auto z = extra + eo + k * 4;
                                        auto w = v.u16(z);
                                        if (w > 32767)
                                            bad("invalid extra weight");
                                        add(v.u16(z + 2), float(w + 1) / 32768);
                                        remaining -= float(w) / 32768;
                                    }
                                }
                                if (remaining < -0.0002f)
                                    bad("bone weights exceed one");
                                add(b1, std::max(0.f, remaining));
                            }
                        }
                    }
                }
                else if (nlegacy)
                    a.influences = legacy_influences(j);
                else if (nb == 1)
                    a.influences.push_back({0, 1});
                else if (nb > 1)
                    bad("unweighted mesh with ambiguous rigid bone");
                if (float_frame)
                {
                    a.native_float_frame = true;
                    for (unsigned k = 0; k < 3; ++k)
                        a.normal[k] = fl(v, q + k * 4);
                    q += 12;
                }
                else
                {
                    a.packed_tbn = v.u32(q);
                    a.normal = unpack_normal(a.packed_tbn);
                    q += 4;
                }
                if (flags & 0x10)
                {
                    a.color = v.u32(q);
                    q += 4;
                }
                a.uv = {fl(v, q), fl(v, q + 4)};
                q += 8;
                if (uv2)
                {
                    a.uv2 = {fl(v, q), fl(v, q + 4)};
                    q += 8;
                }
                if (uv3)
                {
                    a.uv3 = {fl(v, q), fl(v, q + 4)};
                    q += 8;
                }
                if (float_frame)
                {
                    for (unsigned k = 0; k < 4; ++k)
                        a.native_float_tangent[k] = fl(v, q + k * 4);
                    q += 16;
                }
                if (q != vertices + vo + std::uint64_t(j + 1) * stride)
                    bad("Decoded vertex stride disagreement");
                for (int k = 0; k < 3; ++k)
                {
                    if (!have_bounds)
                        out.bounds_min[k] = out.bounds_max[k] = a.position[k];
                    else
                    {
                        out.bounds_min[k] = std::min(out.bounds_min[k], a.position[k]);
                        out.bounds_max[k] = std::max(out.bounds_max[k], a.position[k]);
                    }
                }
                have_bounds = true;
                out.vertices.push_back(std::move(a));
            }
            for (std::uint32_t j = 0; j < ni; ++j)
            {
                auto idx = v.u16(indices + (std::uint64_t(io) + j) * 2);
                if (idx >= nv)
                    bad("index outside mesh vertex buffer");
                out.indices.push_back(sub.first_vertex + idx);
            }
            out.submeshes.push_back(sub);
        }
    }
    if (profile.vg_revision == 1)
        for (auto n : used)
            if (!n)
                bad("VG mesh is not assigned to a LOD");
    out.warnings.push_back("Packed tangent word is preserved; tangent-space normal mapping is not decoded.");
    return out;
}
ModelPreview preview_model(const Package &p, const Asset &a)
{
    if (a.type != "mdl_")
        bad("only native mdl_ assets are supported");
    auto exported = export_studio_model(p, a);
    const Bytes *mdl = nullptr;
    const Bytes *vg = nullptr;
    Tf2ModelCompanions components;
    for (const auto &f : exported.files)
    {
        auto ext = fs::path(f.path).extension();
        if (ext == ".rmdl")
            mdl = &f.bytes;
        else if (ext == ".vg" || ext == ".vg_static")
            vg = &f.bytes;
        else if (ext == ".vvd")
            components.vvd = f.bytes;
        else if (ext == ".vvc")
            components.vvc = f.bytes;
        else if (ext == ".vvw")
            components.vvw = f.bytes;
        else if (ext == ".vtx")
            components.vtx = f.bytes;
    }
    if (!mdl)
        bad("Complete native RMDL export is unavailable");
    if (a.version == 8)
    {
        auto result = parse_rpak_mdl8_components(*mdl, components);
        result.source_guid = a.guid;
        return result;
    }
    if (!vg)
        bad("Complete native VG export is unavailable");
    auto result = parse_studio_model_preview(*mdl, *vg, native_model_profile(a, *mdl));
    result.source_guid = a.guid;
    return result;
}
std::string model_preview_blocker(const Package &p, const Asset &a)
{
    try
    {
        (void)preview_model(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
}
