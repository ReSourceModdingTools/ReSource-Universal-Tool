// Original source sky atlas/UV transfer. Source direct/realtime lights are
// explicitly unconverted; this opt-in analysis profile is never a full port.
#include "modules/ReBuild/map_bsp_source_sky_transfer.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t mib = 1024u * 1024u;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t d(std::span<const std::uint8_t> b, std::size_t at)
{
    need(at <= b.size() && 4 <= b.size() - at, "Truncated source sky target dword");
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8 | std::uint32_t(b[at + 2]) << 16 |
           std::uint32_t(b[at + 3]) << 24;
}
std::uint16_t w(std::span<const std::uint8_t> b, std::size_t at)
{
    need(at <= b.size() && 2 <= b.size() - at, "Truncated source sky target word");
    return std::uint16_t(b[at]) | std::uint16_t(b[at + 1]) << 8;
}
void put(Bytes &b, std::size_t at, std::uint32_t n, unsigned count = 4)
{
    need(at <= b.size() && count <= b.size() - at, "Source sky patch escaped owned record");
    for (unsigned j = 0; j < count; ++j)
        b[at + j] = std::uint8_t(n >> (j * 8));
}
void cancel(const SourceSkyTransferOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Source sky transfer cancelled");
}
struct VertexPatch
{
    std::size_t offset{};
    std::array<std::uint32_t, 2> uv{};
};
struct Plan
{
    std::vector<VertexPatch> vertices;
    std::vector<std::pair<std::size_t, std::uint16_t>> sorts;
    std::size_t texels{}, unused_vertices{};
    Bytes sky, realtime, local_light_tables, world_lights;
    std::size_t world_light_count{}, active_light_references{}, placeholder_light_references{};
    double maximum_visibility_error{};
};
Plan plan(const BspSourceRenderBindings &bindings, const SourceLightmapBinding &lighting, const bsp::Container &image,
          const SourceSkyTransferOptions &o, std::span<const std::uint8_t> source_bytes)
{
    need(o.allow_sky_only_analysis && o.wldc_native32_verified,
         "Source sky-only transfer requires explicit analysis consent and verified native32 material ABI");
    need(o.memory_budget > 0, "Source sky transfer needs a memory budget");
    need(lighting.source_bound && !lighting.pages.empty() && lighting.pages.size() <= lightmap_format().max_pages,
         "Source sky page binding is incomplete");
    Plan p;
    std::size_t realtime_bytes = 0;
    for (const auto &page : lighting.pages)
    {
        need(page.type == 1 && page.width && page.height,
             "Source sky transfer requires type1 pages with nonzero dimensions");
        const auto n = std::size_t(page.width) * page.height;
        const auto companion = realtime_lightmap_companion_bytes(page.width, page.height);
        need(companion <= lightmap_format().max_component_bytes - realtime_bytes &&
                 n * 8 <= lightmap_format().max_component_bytes - p.texels * 8,
             "Source sky target atlas exceeds the BSP lump size");
        p.texels += n;
        realtime_bytes += companion;
    }
    need(realtime_bytes <= o.memory_budget / 4 && lighting.sky.size() <= o.memory_budget / 4,
         "Source sky atlas staging exceeds selected memory budget");
    p.realtime.reserve(realtime_bytes);
    for (const auto &page : lighting.pages)
    {
        const auto n = std::size_t(page.width) * page.height;
        p.realtime.insert(p.realtime.end(), n * 4, 255);
        p.realtime.resize(p.realtime.size() + realtime_lightmap_companion_bytes(page.width, page.height) - n * 4, 0);
    }
    need(image.lumps[80].bytes.size() % 28 == 0 && image.lumps[82].bytes.size() % 12 == 0 &&
             image.lumps[73].bytes.size() % 32 == 0,
         "Source sky target stream/mesh/sort stride invalid");
    std::set<std::size_t> sorts;
    std::size_t cursor = 0, ordinary = 0;
    const auto attrs = bindings.source_attributes();
    need(bool(attrs), "Source sky attributes absent");
    for (std::size_t mp = 0; mp < image.lumps[80].bytes.size(); mp += 28)
    {
        cancel(o);
        const auto n = std::size_t(w(image.lumps[80].bytes, mp + 4));
        need(n && cursor < bindings.triangles_view().size() && n <= bindings.triangles_view().size() - cursor,
             "Source sky triangle ownership invalid");
        const auto sp = std::size_t(w(image.lumps[80].bytes, mp + 22)) * 12;
        need(sp <= image.lumps[82].bytes.size() && 12 <= image.lumps[82].bytes.size() - sp && (sorts.insert(sp), true),
             "Source sky transfer material sort is outside the sort table");
        const auto flags = d(image.lumps[80].bytes, mp + 24);
        const auto owner = bindings.triangles_view()[cursor].mesh_binding;
        need(owner < bindings.meshes_view().size(), "Source sky mesh owner outside binding");
        const auto &bound = bindings.meshes_view()[owner];
        need(bound.attribute_mesh < attrs->meshes.size(), "Source sky attribute owner outside binding");
        const auto &source = attrs->meshes[bound.attribute_mesh];
        for (std::size_t t = 0; t < n; ++t)
            need(bindings.triangles_view()[cursor + t].mesh_binding == owner,
                 "Target sky transfer batch crosses source objects/pages");
        if ((flags & 0x600u) == 0x400u)
        {
            need((source.mesh_flags & 0x600u) == 0x400u && flags == source.mesh_flags &&
                     bound.lightmap.raw_header_index < 0,
                 "Source sky marker must remain its unlit native20 record");
            cursor += n;
            continue;
        }
        need((flags & 0x600u) == 0x200u, "Source sky transfer encountered unsupported ordinary target vertex ABI");
        const bool unused = bound.lightmap.raw_header_index < 0;
        const auto material = lower(source.source_material);
        if (unused)
        {
            need((source.vertex_lump == 71 || source.vertex_lump == 74) &&
                     std::any_of(o.unlit_no_atlas_materials.begin(), o.unlit_no_atlas_materials.end(),
                                 [&](const auto &s) { return lower(s) == material; }),
                 "Ordinary source-unlit mesh requires hash-bound proof that its target pixel shader does not use atlas "
                 "resources");
        }
        else
            need(std::size_t(bound.lightmap.raw_header_index) < lighting.pages.size(),
                 "Ordinary source page is outside actual atlas");
        need(std::uint64_t(d(image.lumps[82].bytes, sp + 8)) + w(image.lumps[80].bytes, mp + 6) == ordinary,
             "Source sky native32 vertex base is not independently owned");
        p.sorts.emplace_back(sp + 2, unused ? 0 : std::uint16_t(bound.lightmap.raw_header_index));
        for (std::size_t t = 0; t < n; ++t)
        {
            const auto &triangle = bindings.triangles_view()[cursor + t];
            for (unsigned j = 0; j < 3; ++j)
            {
                need(triangle.local_vertices[j] < source.native_vertex_indices.size(),
                     "Source sky local vertex escaped source object");
                BspImportRenderVertex vertex;
                std::string error;
                if (!decode_import_render_vertex(source, triangle.local_vertices[j], vertex, error))
                    throw Error(error);
                VertexPatch patch;
                patch.offset = (ordinary + t * 3 + j) * 32 + 20;
                if (unused)
                {
                    need(!vertex.lightmap_uv.has_value(),
                         "Declared source-unlit record unexpectedly contains actual atlas UVs");
                    ++p.unused_vertices;
                }
                else
                {
                    need(vertex.lightmap_uv.has_value(), "Ordinary native32 source vertex has no source lightmap UV");
                    for (unsigned a = 0; a < 2; ++a)
                    {
                        const auto uv = (*vertex.lightmap_uv)[a];
                        need(std::isfinite(uv) && uv >= 0 && uv <= 1,
                             "Source normalized lightmap UV exceeds admitted atlas domain");
                        patch.uv[a] = std::bit_cast<std::uint32_t>(uv);
                    }
                }
                p.vertices.push_back(patch);
            }
        }
        ordinary += n * 3;
        cursor += n;
    }
    need(cursor == bindings.triangles_view().size() && ordinary * 32 == image.lumps[73].bytes.size(),
         "Source sky transfer omitted source triangles/native32 vertices");
    if (o.transfer_source_realtime_lights)
    {
        SourceRealtimeLightmapTransfer direct;
        std::string error;
        if (!convert_source_realtime_lightmaps(source_bytes, lighting, direct, error))
            throw std::runtime_error(error);
        p.sky = lighting.sky;
        apply_source_sun_visibility(p.sky, lighting, direct.sun_visibility);
        p.realtime = std::move(direct.realtime);
        p.local_light_tables = std::move(direct.local_light_tables);
        p.world_lights = std::move(direct.world_lights);
        p.world_light_count = direct.world_light_count;
        p.active_light_references = direct.active_light_references;
        p.placeholder_light_references = direct.placeholder_light_references;
        p.maximum_visibility_error = direct.maximum_visibility_error;
    }
    return p;
}
void fullbright_projection(bsp::Container &image, const Plan &p)
{
    for (const auto &v : p.vertices)
    {
        put(image.lumps[73].bytes, v.offset, 0x3f000000);
        put(image.lumps[73].bytes, v.offset + 4, 0x3f000000);
    }
    for (const auto &s : p.sorts)
        put(image.lumps[82].bytes, s.first, 0, 2);
    image.lumps[83].bytes = {1, 0, 0, 0, 4, 0, 4, 0};
    image.lumps[98].bytes.clear();
    for (unsigned i = 0; i < 16; ++i)
        image.lumps[98].bytes.insert(image.lumps[98].bytes.end(), {255, 255, 255, 63});
    for (unsigned i = 0; i < 16; ++i)
        image.lumps[98].bytes.insert(image.lumps[98].bytes.end(), {127, 127, 127, 0});
    // 16 texels without local lights, then BC5 visibility and a BC4 plane.
    image.lumps[105].bytes.clear();
    for (unsigned i = 0; i < 16; ++i)
        image.lumps[105].bytes.insert(image.lumps[105].bytes.end(), {255, 255, 255, 0});
    image.lumps[105].bytes.resize(104, 0);
    image.lumps[122] = {};
    image.lumps[54] = {};
}
SourceSkyTransferInfo info(const SourceLightmapBinding &b, const Plan &p, const SourceSkyTransferOptions &o)
{
    SourceSkyTransferInfo r;
    r.source_sha256 = b.source_sha256;
    r.sky_sha256 = b.sky_sha256;
    r.pages = b.pages.size();
    r.texels = b.texels;
    r.compared_vertices = p.vertices.size() - p.unused_vertices;
    r.unused_unlit_padding_vertices = p.unused_vertices;
    r.source_realtime_bytes_unconverted = o.transfer_source_realtime_lights ? 0 : b.realtime.size();
    r.source_realtime_preserved = o.transfer_source_realtime_lights;
    r.world_lights = p.world_light_count;
    r.active_light_references = p.active_light_references;
    r.placeholder_light_references = p.placeholder_light_references;
    r.maximum_visibility_error = p.maximum_visibility_error;
    if (o.transfer_source_realtime_lights)
        r.profile = "s3-source-realtime-lightmaps-analysis";
    r.source_sky_preserved = r.source_uvs_preserved = true;
    r.warnings = {
        "Only actual source sky color/direction planes and lit source atlas UVs are transferred. Source "
        "direct/realtime lights and directional world environment are not converted.",
        "Source-unlit records admitted by target shader evidence have zero unused UV padding and valid converter "
        "dimensions, not invented source lightmap coordinates.",
        "Target realtime companions intentionally contain no-light IDs with matching page dimensions; this opt-in "
        "analysis result is not a full lighting port or engine-ready map."};
    if (o.transfer_source_realtime_lights)
        r.warnings = {
            "Source sky RGB, direction RGB and UVs are retained. Realtime sun visibility moves to direction alpha. Sun "
            "slots become empty local selectors.",
            "Source SRGB RGB visibility channels are linearized; alpha remains linear. Native BC5 storage is lossy; "
            "reported visibility error describes this compression.",
            "Environment/shadow-volume and runtime shading parity remain separate; this is not a full playable-port "
            "fidelity claim."};
    return r;
}
}
bool validate_source_sky_lightmaps_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                            const SourceWorldRenderAdmission &admission,
                                            std::span<const std::uint8_t> source, const bsp::Container &image,
                                            SourceSkyTransferInfo &output, std::string &error,
                                            SourceSkyTransferOptions o)
{
    error.clear();
    try
    {
        SourceLightmapBinding b;
        SourceLightmapOptions limits;
        limits.memory_budget = o.memory_budget / 2;
        limits.cancel = o.cancel;
        if (!bind_source_lightmaps(source, bindings, b, error, limits))
            return false;
        const auto p = plan(bindings, b, image, o, source);
        for (unsigned id : {83u, 98u, 105u})
            need(image.lumps[id].version == 0 && !image.lumps[id].four_cc,
                 "Target source-sky atlas descriptor is compressed/versioned");
        need(image.lumps[83].bytes == b.headers && image.lumps[98].bytes == (p.sky.empty() ? b.sky : p.sky) &&
                 image.lumps[105].bytes == p.realtime,
             "Target source sky/companion bytes differ from bound actual pages");
        // S3 stores version 0 and does not read it. A lump copied with its descriptor keeps the source version.
        const auto light_version = image.lumps[54].version;
        if (o.transfer_source_realtime_lights)
            need(image.lumps[122].bytes == p.local_light_tables && image.lumps[122].version == 0 &&
                     !image.lumps[122].four_cc && image.lumps[54].bytes == p.world_lights &&
                     (light_version == 0 || light_version == d(source, 16 + 54 * 16 + 8)) &&
                     !image.lumps[54].four_cc,
                 "Target realtime lookup/worldlight bytes differ from actual source");
        for (const auto &v : p.vertices)
            need(d(image.lumps[73].bytes, v.offset) == v.uv[0] && d(image.lumps[73].bytes, v.offset + 4) == v.uv[1],
                 "Target secondary UV differs from exact source atlas UV");
        for (const auto &s : p.sorts)
            need(w(image.lumps[82].bytes, s.first) == s.second,
                 "Target atlas page differs from source object material sort");
        bsp::Container normalized = image;
        fullbright_projection(normalized, p);
        SourceWorldNative32Info proof;
        if (!validate_source_world_native32_analysis(document, bindings, admission, normalized, proof, error, o))
            return false;
        output = info(b, p, o);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool transfer_source_sky_lightmaps_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                            const SourceWorldRenderAdmission &admission,
                                            std::span<const std::uint8_t> source, const bsp::Container &base,
                                            bsp::Container &output, SourceSkyTransferInfo &result, std::string &error,
                                            SourceSkyTransferOptions o)
{
    error.clear();
    try
    {
        need(o.allow_sky_only_analysis,
             "Source sky transfer must be explicitly opted into; complete lighting transfer remains unsupported");
        SourceWorldNative32Info before;
        if (!validate_source_world_native32_analysis(document, bindings, admission, base, before, error, o))
            return false;
        SourceLightmapBinding lighting;
        SourceLightmapOptions limits;
        limits.memory_budget = o.memory_budget / 2;
        limits.cancel = o.cancel;
        if (!bind_source_lightmaps(source, bindings, lighting, error, limits))
            return false;
        const auto p = plan(bindings, lighting, base, o, source);
        bsp::Container next = base;
        for (const auto &v : p.vertices)
        {
            put(next.lumps[73].bytes, v.offset, v.uv[0]);
            put(next.lumps[73].bytes, v.offset + 4, v.uv[1]);
        }
        for (const auto &s : p.sorts)
            put(next.lumps[82].bytes, s.first, s.second, 2);
        next.lumps[83].bytes = lighting.headers;
        next.lumps[83].version = 0;
        next.lumps[83].four_cc = 0;
        next.lumps[98].bytes = p.sky.empty() ? lighting.sky : p.sky;
        next.lumps[105].bytes = p.realtime;
        if (o.transfer_source_realtime_lights)
        {
            next.lumps[122] = {p.local_light_tables, 0, 0};
            next.lumps[54] = {p.world_lights, 0, 0};
            output = std::move(next);
            result = info(lighting, p, o);
            return true;
        }
        SourceSkyTransferInfo proof;
        if (!validate_source_sky_lightmaps_analysis(document, bindings, admission, source, next, proof, error, o))
            return false;
        output = std::move(next);
        result = std::move(proof);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
