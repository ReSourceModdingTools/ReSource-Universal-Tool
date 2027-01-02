#include "foundation/core.hpp"
#include "formats/material.hpp"
#include "foundation/guid.hpp"
#include "foundation/text_out.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <mutex>

// Original bounded profile adapters. Field facts from saved declarative
// MaterialAssetHeader_v12/v15/v16/v22/v23_{1,2} and msnp-v1 layouts.
// No stock material parser/exporter implementation is incorporated.
namespace rsr
{
namespace
{
using U = std::uint64_t;
// code, native type, v12 suffix, model surface, unlit, world space, vertex modulation
constexpr MaterialShaderFamily shaderFamilies[] = {{"rgdu", 0, false, true, true, false, true},
                                                   {"rgdp", 1, false, true, false, false, true},
                                                   {"rgdc", 2, false, true, false, false, true},
                                                   {"sknu", 3, false, true, true, false, true},
                                                   {"sknp", 4, false, true, false, false, true},
                                                   {"sknc", 5, false, true, false, false, true},
                                                   {"wldu", 6, false, true, true, true, false},
                                                   {"wldc", 7, false, true, false, true, false},
                                                   {"ptcu", 8, false, false},
                                                   {"ptcs", 9, false, false},
                                                   {"rgbs", 10, false, true},
                                                   {"skn", 12, true, true, false, false, true},
                                                   {"fix", 13, true, true, false, false, true},
                                                   {"wld", 14, true, true, false, true, false},
                                                   {"gen", 15, true, true},
                                                   {"rgd", 16, true, true, false, false, true}};
struct Profile
{
    unsigned shader = 88, handles = 96, streamed = 104, count = 112, dimensions = 114, samplers = 120, features = 128,
             flags = 136, state = 144, states = 2, targets = 8, state_size = 48, animation = 240, type = 242,
             uber_flags = 243, texture_animation = 248;
    bool legacy = false, snapshot = false;
};
Profile profile(const Asset &a)
{
    Profile p;
    if (a.version == 12 && a.header.size == 208)
    {
        p.legacy = true;
        p.shader = 144;
        p.handles = 152;
        p.streamed = 160;
        p.count = 168;
        p.dimensions = 200;
        p.samplers = 170;
        p.features = 184;
        p.flags = 192;
        p.state = 80;
        p.targets = 4;
        p.state_size = 32;
        p.animation = p.type = p.uber_flags = p.texture_animation = 0;
        return p;
    }
    if (a.version == 15 && a.header.size == 256)
        return p;
    if (a.version >= 16 && a.version <= 21 && a.header.size == 240 ||
        a.version >= 22 && a.version <= 23 && a.header.size == 256)
    {
        p.states = 1;
        p.animation = 200;
        p.type = 202;
        p.uber_flags = 203;
        p.texture_animation = 208;
        return p;
    }
    if (a.version >= 22 && a.version <= 23 && (a.header.size == 192 || a.header.size == 200))
    {
        p.snapshot = true;
        p.flags = 132;
        p.states = 0;
        p.state = 0;
        p.animation = 156;
        p.type = 158;
        p.uber_flags = 159;
        p.texture_animation = 168;
        return p;
    }
    throw Error("Unsupported MATL version/header-size profile");
}
struct Material
{
    std::string name, logical, shader;
    U shader_set = 0, snapshot = 0;
    Range uber;
    Profile layout;
    std::vector<U> textures;
    struct State
    {
        const Package *package;
        Range bytes;
    };
    std::vector<State> states;
    std::vector<std::string> warnings;
};
Range resolve(const Package &p, U record, U length)
{
    auto v = p.view();
    const U page = v.u32(record), offset = v.u32(record + 4);
    if (page >= p.segments.size())
        throw Error("MATL PagePtr page is out of range");
    const auto &block = p.segments[size_t(page)];
    if (offset > block.size || length > block.size - offset)
        throw Error("MATL PagePtr extent exceeds its page");
    v.require(block.file_offset + offset, length);
    return {block.file_offset + offset, length};
}
void local_extent(const Package &p, U offset, U length)
{
    for (const auto &page : p.segments)
        if (offset >= page.file_offset && offset - page.file_offset <= page.size &&
            length <= page.size - (offset - page.file_offset))
        {
            p.view().require(offset, length);
            return;
        }
    throw Error("MATL extent is outside a complete page range");
}
std::string name_at(const Package &p, U record)
{
    auto r = resolve(p, record, 1);
    const auto &page = p.segments[p.view().u32(record)];
    return p.view().cstring(r.offset, size_t(std::min<U>(65536, page.file_offset + page.size - r.offset)));
}
std::string hex(U value)
{
    std::array<char, 16> digits;
    const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value, 16).ptr;
    return "\"0x" + std::string(digits.data(), end) + '"';
}
std::string hex_bytes(View v, Range r)
{
    constexpr char digits[] = "0123456789abcdef";
    const auto bytes = v.slice(r.offset, r.size).bytes;
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto b : bytes)
    {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}
void naming(Material &m, U guid)
{
    if (m.name.empty())
        throw Error("Material stored logical name is empty");
    if (lower(path_utf8(m.name).extension().string()) == ".rpak")
    {
        m.logical = m.name;
        if (m.layout.legacy)
        {
            const auto stem = lower(path_text(path_utf8(m.name).stem()));
            for (const auto &family : shaderFamilies)
                if (family.legacy_suffix && stem.ends_with("_" + std::string(family.code)) &&
                    string_to_guid(m.name) == guid)
                {
                    m.shader = family.code;
                    break;
                }
        }
    }
    else
    {
        const std::string base = "material/" + m.name;
        if (m.layout.legacy)
        {
            for (const auto &family : shaderFamilies)
            {
                if (!family.legacy_suffix)
                    continue;
                const auto candidate = base + "_" + std::string(family.code) + ".rpak";
                if (string_to_guid(candidate) == guid)
                {
                    m.shader = family.code;
                    m.logical = candidate;
                    break;
                }
            }
            if (m.logical.empty())
                throw Error("MATL12 stored partial name has no GUID-matching skn/fix/wld/gen/rgd suffix");
        }
        else
        {
            // The engine's own materials store their whole name: only the GUID says whether the suffix is in it already.
            m.logical = base + ".rpak";
            if (string_to_guid(m.logical) != guid)
                m.logical = base + "_" + m.shader + ".rpak";
        }
    }
    if (m.layout.legacy && m.shader.empty())
        m.warnings.push_back("Legacy full material name preserved; no GUID-verified shader suffix was found.");
    (void)checked_relative(m.logical);
}
Material decode(const Package &p, const Asset &a, std::span<const Package> loaded = {})
{
    if (p.format != "rpak" || a.type != "matl")
        throw Error("Material requires an RPAK MATL asset");
    Material m;
    m.layout = profile(a);
    const auto q = m.layout;
    const U h = a.header.offset;
    local_extent(p, h, a.header.size);
    auto v = p.view();
    if (v.u64(h + 16) != a.guid)
        throw Error("MATL header GUID does not match asset record");
    m.name = name_at(p, h + 24);
    if (!q.legacy)
    {
        const auto type = v.u8(h + q.type);
        const auto family = std::find_if(std::begin(shaderFamilies), std::end(shaderFamilies),
                                         [&](const MaterialShaderFamily &f) { return f.native_type == type; });
        if (family == std::end(shaderFamilies))
            throw Error("Unsupported MATL shader family enum");
        m.shader = family->code;
    }
    naming(m, a.guid);
    m.shader_set = v.u64(h + q.shader);
    const auto handles = resolve(p, h + q.handles, 0), streamed = resolve(p, h + q.streamed, 0);
    if (v.u32(h + q.handles) != v.u32(h + q.streamed) || streamed.offset < handles.offset ||
        (streamed.offset - handles.offset) % 8)
        throw Error("MATL texture array delimiters are inconsistent");
    // Slot count is bounded by the page extents checked below; no fixed cap.
    const U count = (streamed.offset - handles.offset) / 8;
    (void)resolve(p, h + q.handles, count * 8);
    (void)resolve(p, h + q.streamed, count * 8);
    if (v.u16(h + q.count) > count)
        throw Error("MATL streaming texture count exceeds slot count");
    m.textures.reserve(static_cast<std::size_t>(count));
    for (U i = 0; i < count; ++i)
        m.textures.push_back(v.u64(handles.offset + i * 8));
    for (unsigned i = 0; i < q.states; ++i)
        m.states.push_back({&p, {h + q.state + U(i) * q.state_size, q.state_size}});
    if (q.snapshot)
    {
        m.snapshot = v.u64(h + 8);
        if (m.snapshot)
        {
            bool found = false;
            auto use_snapshot = [&](const Package &context, const Asset &asset) {
                if (found)
                    throw Error("MATL linked snapshot GUID is ambiguous");
                if (asset.type != "msnp" || asset.version != 1 || asset.header.size != 64)
                    throw Error("MATL linked snapshot has unsupported type/version/header");
                local_extent(context, asset.header.offset, 64);
                m.states.push_back({&context, {asset.header.offset, 48}});
                found = true;
            };
            if (loaded.empty())
            {
                for (const auto &asset : p.assets)
                    if (asset.guid == m.snapshot)
                        use_snapshot(p, asset);
            }
            else
            {
                // Indexed once per loaded set: every material otherwise rescans all loaded assets.
                const auto index = loaded_guid_index(loaded);
                for (const auto &[package, asset] : index->find(m.snapshot))
                    if (loaded[package].format == "rpak")
                        use_snapshot(loaded[package], loaded[package].assets[asset]);
            }
            if (!found)
                m.warnings.push_back(
                    "Linked material snapshot is not in this package; native DX state remains unresolved.");
        }
        else
            m.warnings.push_back("Snapshot-layout material has no snapshot GUID; native DX state is absent.");
    }
    U cpu = a.data.offset;
    if (!cpu && q.snapshot)
    {
        if (!v.u64(h + 184) || v.u32(h + 184) == UINT32_MAX)
            throw Error("MATL CPU descriptor and inline fallback are absent");
        cpu = resolve(p, h + 184, 16).offset;
    }
    if (!cpu)
        throw Error("MATL CPU descriptor is absent; Uber extent cannot be established");
    local_extent(p, cpu, 16);
    const U size = v.u32(cpu + 8);
    if (size > 0x7fffffffU)
        throw Error("MATL Uber size is negative");
    m.uber = resolve(p, cpu, size);
    return m;
}
std::string identities(const Material &m)
{
    TextOut out;
    out << "{";
    bool comma = false;
    for (size_t i = 0; i < m.textures.size(); ++i)
        if (m.textures[i])
        {
            if (comma)
                out << ',';
            comma = true;
            out << json_string(std::to_string(i)) << ":" << json_string("0x" + hex64(m.textures[i]));
        }
    out << '}';
    return out.str();
}
std::string state_json(View v, Range state, unsigned targets)
{
    const U at = state.offset, flags = targets * 4;
    TextOut s;
    s << "{\"blendStates\":[";
    for (unsigned i = 0; i < targets; ++i)
    {
        if (i)
            s << ',';
        s << hex(v.u32(at + i * 4));
    }
    s << "],\"blendStateMask\":" << hex(v.u32(at + flags)) << ",\"depthStencilFlags\":" << hex(v.u16(at + flags + 4))
      << ",\"rasterizerFlags\":" << hex(v.u16(at + flags + 6)) << ",\"reserved\":" << hex(v.u64(at + flags + 8)) << '}';
    return s.str();
}
}
bool LoadedGuidIndex::matches(std::span<const Package> loaded) const
{
    if (loaded.size() != storages.size())
        return false;
    for (std::size_t i = 0; i < loaded.size(); ++i)
    {
        const auto owner = storages[i].lock();
        if (!owner || owner != loaded[i].storage || asset_counts[i] != loaded[i].assets.size())
            return false;
    }
    return true;
}
std::span<const LoadedGuidIndex::Ref> LoadedGuidIndex::find(std::uint64_t guid) const
{
    const auto it = guids.find(guid);
    return it == guids.end() ? std::span<const Ref>{} : std::span<const Ref>(it->second);
}
std::uint64_t package_creation_time(const Package &package)
{
    return package.source_header.size() >= 16 ? View{package.source_header}.u64(8) : 0;
}
bool package_supersedes(const Package &a, std::size_t a_index, const Package &b, std::size_t b_index)
{
    if (a.version != b.version)
        return a.version > b.version;
    const auto at = package_creation_time(a), bt = package_creation_time(b);
    if (at != bt)
        return at > bt;
    return a_index < b_index;
}
std::size_t canonical_provider(std::span<const Package> loaded, std::span<const LoadedGuidIndex::Ref> refs)
{
    std::size_t best = SIZE_MAX;
    for (std::size_t i = 0; i < refs.size(); ++i)
    {
        const auto p = refs[i].first;
        if (p >= loaded.size())
            continue;
        if (best == SIZE_MAX ||
            package_supersedes(loaded[p], p, loaded[refs[best].first], refs[best].first))
            best = i;
    }
    return best;
}
std::size_t dependency_provider(std::span<const Package> loaded, std::span<const LoadedGuidIndex::Ref> refs,
                                std::size_t owner)
{
    if (owner < loaded.size())
    {
        const auto copy_in = [&](auto &&holds) {
            for (std::size_t i = 0; i < refs.size(); ++i)
            {
                const auto [p, a] = refs[i];
                if (p >= loaded.size() || a >= loaded[p].assets.size() || !holds(p))
                    continue;
                const auto &type = loaded[p].assets[a].type;
                if (type == "shds" || type == "shdr")
                    return i;
            }
            return SIZE_MAX;
        };
        if (const auto own = copy_in([&](std::size_t p) { return p == owner; }); own != SIZE_MAX)
            return own;
        for (const auto &[guid, storage] : loaded[owner].dependency_origins)
            if (const auto origin = storage.lock())
                if (const auto named = copy_in([&](std::size_t p) { return loaded[p].storage == origin; });
                    named != SIZE_MAX && loaded[refs[named].first].assets[refs[named].second].guid == guid)
                    return named;
    }
    return canonical_provider(loaded, refs);
}
std::shared_ptr<const LoadedGuidIndex> loaded_guid_index(std::span<const Package> loaded)
{
    static std::mutex mutex;
    static std::vector<std::shared_ptr<const LoadedGuidIndex>> cache;
    {
        std::lock_guard lock(mutex);
        for (const auto &entry : cache)
            if (entry->matches(loaded))
                return entry;
    }
    auto index = std::make_shared<LoadedGuidIndex>();
    index->storages.reserve(loaded.size());
    index->asset_counts.reserve(loaded.size());
    for (std::size_t p = 0; p < loaded.size(); ++p)
    {
        index->storages.push_back(loaded[p].storage);
        index->asset_counts.push_back(loaded[p].assets.size());
        for (std::size_t a = 0; a < loaded[p].assets.size(); ++a)
            if (!loaded[p].assets[a].part)
                index->guids[loaded[p].assets[a].guid].emplace_back(p, a);
    }
    // A package without storage cannot be recognised again, so its index is not kept.
    if (std::any_of(loaded.begin(), loaded.end(), [](const Package &p) { return !p.storage; }))
        return index;
    std::lock_guard lock(mutex);
    // Drop sets whose packages were unloaded; a set is kept only while all of them live.
    std::erase_if(cache, [](const auto &entry) {
        return std::any_of(entry->storages.begin(), entry->storages.end(), [](const auto &s) { return s.expired(); });
    });
    for (const auto &entry : cache)
        if (entry->matches(loaded))
            return entry;
    cache.push_back(index);
    return index;
}
MaterialSurfaceProps material_surface_props(const Package &p, const Asset &a)
{
    const auto v = p.view();
    const auto h = a.header.offset;
    auto name = [&](decltype(a.header.offset) at) {
        return v.u64(at) == 0 || v.u32(at) == UINT32_MAX ? std::string{} : name_at(p, at);
    };
    return {name(h + 32), name(h + 40)};
}
std::string material_report(const Package &p)
{
    if (p.format != "rpak")
        throw Error("Material report requires an RPAK package");
    TextOut out;
    out << "{\"schema\":\"resource-material-report-v1\",\"materials\":[";
    bool comma = false;
    for (const auto &a : p.assets)
        if (a.type == "matl")
        {
            const auto m = decode(p, a);
            const auto surface = material_surface_props(p, a);
            if (comma)
                out << ',';
            comma = true;
            out << "{\"guid\":" << json_string("0x" + hex64(a.guid)) << ",\"name\":" << json_string(m.logical)
                << ",\"version\":" << a.version << ",\"shader_type\":" << json_string(m.shader)
                << ",\"shader_set\":" << json_string("0x" + hex64(m.shader_set)) << ",\"uber_bytes\":" << m.uber.size
                << ",\"surfaceProp\":" << json_string(surface.primary)
                << ",\"surfaceProp2\":" << json_string(surface.secondary) << ",\"texture_guids\":" << identities(m)
                << '}';
        }
    out << "]}\n";
    return out.str();
}
// MATL per-pass material reference i (MaterialPass order); legacy headers have no tight-shadow slot and store the
// colpass reference in its place.
template <class Layout, class View, class Offset>
static std::uint64_t pass_material_guid(const Layout &q, const View &v, Offset h, unsigned i)
{
    return q.legacy ? (i == 3 ? 0 : v.u64(h + 48 + (i == 4 ? 3 : i) * 8)) : v.u64(h + 48 + i * 8);
}
std::uint32_t material_glue_flags(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "matl")
        throw Error("Material requires an RPAK MATL asset");
    const auto q = profile(a);
    local_extent(p, a.header.offset, a.header.size);
    return p.view().u32(a.header.offset + q.flags);
}
MaterialPreviewInfo material_preview_info(const Package &p, const Asset &a)
{
    return material_preview_info({}, p, a);
}
MaterialPreviewInfo material_preview_info(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    const auto m = decode(p, a, loaded);
    const auto q = m.layout;
    const auto v = p.view();
    const auto h = a.header.offset;
    MaterialPreviewInfo info;
    info.name = m.logical;
    info.shader_family = m.shader;
    info.shader_set = m.shader_set;
    auto surface = material_surface_props(p, a);
    info.surface_prop = std::move(surface.primary);
    info.surface_prop2 = std::move(surface.secondary);
    info.snapshot = m.snapshot;
    info.textures = m.textures;
    info.warnings = m.warnings;
    info.width = v.u16(h + q.dimensions);
    info.height = v.u16(h + q.dimensions + 2);
    info.depth = v.u16(h + q.dimensions + 4);
    info.samplers = v.u32(h + q.samplers);
    info.glue_flags = v.u32(h + q.flags);
    info.glue_flags2 = v.u32(h + q.flags + 4);
    info.animation_frames = q.animation ? v.u16(h + q.animation) : 0;
    info.texture_animation = q.texture_animation ? v.u64(h + q.texture_animation) : 0;
    const auto bytes = v.slice(m.uber.offset, m.uber.size).bytes;
    info.uber.assign(bytes.begin(), bytes.end());
    for (unsigned i = 0; i < info.pass_materials.size(); ++i)
        info.pass_materials[i] = pass_material_guid(q, v, h, i);
    for (const auto &native : m.states)
    {
        const auto state = native.package->view();
        const auto at = native.bytes.offset;
        MaterialRenderState decoded;
        decoded.targets = q.targets;
        for (unsigned i = 0; i < q.targets; ++i)
            decoded.blend_states[i] = state.u32(at + i * 4);
        const auto flags = at + q.targets * 4;
        decoded.blend_mask = state.u32(flags);
        decoded.depth_stencil_flags = state.u16(flags + 4);
        decoded.rasterizer_flags = state.u16(flags + 6);
        decoded.reserved = state.u64(flags + 8);
        info.render_states.push_back(decoded);
    }
    return info;
}
bool material_draws_alone(const MaterialPreviewInfo &info)
{
    if (info.render_states.empty())
        return true;
    // Native depth-stencil bits: 0 depth test on, 1-3 comparison (D3D11_COMPARISON_FUNC - 1), 4 depth write.
    constexpr unsigned enabled = 1, equal = 2, write = 1u << 4;
    const unsigned flags = info.render_states.front().depth_stencil_flags;
    return !(flags & enabled) || ((flags >> 1) & 7) != equal || (flags & write);
}
std::unordered_map<std::uint64_t, std::vector<LoadedGuidIndex::Ref>>
colour_pass_owners(std::span<const Package> loaded)
{
    std::unordered_map<std::uint64_t, std::vector<LoadedGuidIndex::Ref>> owners;
    for (std::size_t p = 0; p < loaded.size(); ++p)
        for (std::size_t a = 0; a < loaded[p].assets.size(); ++a)
        {
            const auto &asset = loaded[p].assets[a];
            if (asset.type != "matl")
                continue;
            try
            {
                const auto info = material_preview_info(loaded, loaded[p], asset);
                const auto pass = info.pass_materials[unsigned(MaterialPass::colpass)];
                if (pass && pass != asset.guid && material_draws_alone(info))
                    owners[pass].emplace_back(p, a);
            }
            catch (const std::exception &)
            {
                // Unreadable material: owns nothing.
            }
        }
    return owners;
}
std::string material_name(const Package &p, const Asset &a)
{
    return decode(p, a).logical;
}
ExportResult export_material(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Material does not belong to this package");
    const auto m = decode(p, a);
    const auto q = m.layout;
    auto v = p.view();
    const U h = a.header.offset;
    const auto route = path_text(checked_relative(m.logical));
    const auto stem = route.substr(0, route.size() - 5);
    const auto surface = material_surface_props(p, a);
    TextOut out;
    out << "{\"name\":" << json_string(m.name) << ",\"version\":" << a.version << ",\"headerBytes\":" << a.header.size
        << ",\"nativeHeaderHex\":" << json_string(hex_bytes(v, a.header)) << ",\"width\":" << v.u16(h + q.dimensions)
        << ",\"height\":" << v.u16(h + q.dimensions + 2) << ",\"depth\":" << v.u16(h + q.dimensions + 4)
        << ",\"glueFlags\":" << hex(v.u32(h + q.flags)) << ",\"glueFlags2\":" << hex(v.u32(h + q.flags + 4))
        << ",\"blendStates\":[";
    // The first native state may live in a linked snapshot's package, so read it through that package's view.
    const bool has_state = !m.states.empty();
    const auto sv = has_state ? m.states[0].package->view() : v;
    const U s0 = has_state ? m.states[0].bytes.offset : 0, sflags = s0 + q.targets * 4;
    if (has_state)
        for (unsigned i = 0; i < q.targets; ++i)
        {
            if (i)
                out << ',';
            out << hex(sv.u32(s0 + i * 4));
        }
    out << "],\"blendStateMask\":" << (has_state ? hex(sv.u32(sflags)) : "null")
        << ",\"depthStencilFlags\":" << (has_state ? hex(sv.u16(sflags + 4)) : "null")
        << ",\"rasterizerFlags\":" << (has_state ? hex(sv.u16(sflags + 6)) : "null")
        << ",\"uberBufferFlags\":" << (q.uber_flags ? hex(v.u8(h + q.uber_flags)) : "null")
        << ",\"features\":" << hex(v.u32(h + q.features)) << ",\"samplers\":" << hex(v.u32(h + q.samplers))
        << ",\"surfaceProp\":" << json_string(surface.primary) << ",\"surfaceProp2\":" << json_string(surface.secondary)
        << ",\"shaderType\":" << json_string(m.shader) << ",\"shaderSet\":" << json_string("0x" + hex64(m.shader_set))
        << ",\"$textures\":" << identities(m);
    constexpr std::array<std::string_view, 5> passNames = {"$depthShadowMaterial", "$depthPrepassMaterial",
                                                           "$depthVSMMaterial", "$depthShadowTightMaterial",
                                                           "$colpassMaterial"};
    for (unsigned i = 0; i < 5; ++i)
    {
        U guid = pass_material_guid(q, v, h, i);
        out << ',' << json_string(passNames[i]) << ':' << hex(guid);
    }
    out << ",\"$textureAnimation\":" << (q.texture_animation ? hex(v.u64(h + q.texture_animation)) : "null")
        << ",\"snapshotMaterial\":" << hex(m.snapshot) << ",\"nativeDXStates\":[";
    bool comma = false;
    for (const auto &state : m.states)
    {
        if (comma)
            out << ',';
        comma = true;
        out << state_json(state.package->view(), state.bytes, q.targets);
    }
    out << "],\"numAnimationFrames\":" << (q.animation ? std::to_string(v.u16(h + q.animation)) : "null") << "}\n";
    const auto text = out.str();
    const auto bytes = v.slice(m.uber.offset, m.uber.size).bytes;
    ExportResult result;
    result.files.push_back({stem + ".json", Bytes(text.begin(), text.end())});
    result.files.push_back({stem + ".uber", Bytes(bytes.begin(), bytes.end())});
    result.warnings = m.warnings;
    return result;
}
std::span<const MaterialShaderFamily> material_shader_families()
{
    return shaderFamilies;
}
const MaterialShaderFamily *material_shader_family(std::string_view code)
{
    for (const auto &family : shaderFamilies)
        if (family.code == code)
            return &family;
    return nullptr;
}
}
