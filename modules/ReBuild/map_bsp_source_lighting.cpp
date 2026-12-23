// Original bounded TF2 source lighting binding, based on the native loader
// and independent geometry associations.
#include "modules/ReBuild/map_bsp_source_lighting.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_worldlight_rows.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void cancelled(const SourceLightmapOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Source lighting binding cancelled");
}
std::uint32_t dword(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated source lighting integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t word(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated source lighting short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::span<const std::uint8_t> lump(std::span<const std::uint8_t> b, unsigned id, unsigned version)
{
    const auto at = 16 + id * 16, offset = dword(b, at), size = dword(b, at + 4);
    need(dword(b, at + 8) == version && !dword(b, at + 12) && offset <= b.size() && size <= b.size() - offset &&
             (!size || offset >= 2064),
         "Unsupported/compressed/out-of-range source lighting descriptor");
    return b.subspan(offset, size);
}
struct Measured
{
    std::span<const std::uint8_t> headers, sky, realtime, page_ids;
    std::vector<SourceLightmapPage> pages;
    std::vector<SourceLightmapMesh> meshes;
    std::size_t texels{}, lit{}, unlit{}, source_lights{};
    std::array<std::size_t, 5> light_counts{};
};
Measured measure(std::span<const std::uint8_t> bytes, const BspSourceRenderBindings &binding,
                 const SourceLightmapOptions &o)
{
    need(o.memory_budget && o.texel_budget, "Source lighting budget invalid");
    cancelled(o);
    need(binding.ready() && binding.source_attributes() && bytes.size() >= 2064 && bytes.size() <= 0x7fffffffu,
         "Source lighting binding/source extent invalid");
    const auto &attrs = *binding.source_attributes();
    need(dword(bytes, 0) == 0x50534272 && dword(bytes, 4) == 37 && dword(bytes, 12) == 127 &&
             attrs.source_version == 37 && bytes.size() == attrs.source_bytes &&
             sha256_hex(bytes) == attrs.source_sha256,
         "Source lighting BSP differs from exact geometry source identity");
    Measured m;
    m.headers = lump(bytes, 83, 1);
    m.sky = lump(bytes, 98, 0);
    m.realtime = lump(bytes, 105, 0);
    m.page_ids = lump(bytes, 122, 0);
    need(!m.headers.empty() && m.headers.size() % 8 == 0 && m.headers.size() / 8 <= lightmap_format().max_pages,
         "Source lighting page headers are empty or exceed the format page count");
    need(m.page_ids.size() % 126 == 0 && m.page_ids.size() / 126 <= lightmap_format().max_pages,
         "Source realtime ID table must contain 63-u16 rows");
    std::size_t owned = 0;
    for (auto b : {m.headers, m.sky, m.realtime, m.page_ids})
    {
        need(b.size() <= o.memory_budget - owned, "Source lighting payload exceeds selected memory budget");
        owned += b.size();
    }
    for (std::size_t p = 0; p < m.headers.size(); p += 8)
    {
        cancelled(o);
        SourceLightmapPage page;
        page.type = dword(m.headers, p);
        page.width = word(m.headers, p + 4);
        page.height = word(m.headers, p + 6);
        need(page.type == 1 && page.width && page.height,
             "Only measured uncompressed type1 source lighting pages are supported");
        const auto n = std::size_t(page.width) * page.height;
        need(n <= o.texel_budget - m.texels, "Source lightmap texel budget exceeded");
        page.sky_offset = m.texels * 8;
        page.sky_bytes = n * 8;
        page.realtime_offset = m.texels * 9;
        page.realtime_bytes = m.realtime.empty() ? 0 : n * 9;
        m.texels += n;
        m.pages.push_back(page);
    }
    need(m.sky.size() == m.texels * 8,
         "Source sky/directional planes must contain exactly8bytes per texel"); /* realtime texels carry 4 light-ID
                                                                                   bytes and 4 visibility bytes; some
                                                                                   BSPs (mp_eden) omit the 9th trailing
                                                                                   byte */
    const std::size_t rt_stride = m.texels && m.realtime.size() == m.texels * 8 ? 8 : 9;
    need(m.realtime.empty() || m.realtime.size() == m.texels * rt_stride,
         "Source realtime data must contain 8 or 9 bytes per texel");
    if (!m.realtime.empty())
        for (auto &page : m.pages)
        {
            page.realtime_offset = page.realtime_offset / 9 * rt_stride;
            page.realtime_bytes = page.realtime_bytes / 9 * rt_stride;
        }
    need(m.realtime.empty() == m.page_ids.empty(), "Source realtime texture/table pair is incomplete");
    if (!m.realtime.empty())
    {
        std::set<std::uint16_t> lights;
        for (const auto &page : m.pages)
        {
            const auto n = std::size_t(page.width) * page.height;
            for (std::size_t pixel = 0; pixel < n; ++pixel)
            {
                if ((pixel & 4095) == 0)
                    cancelled(o);
                const auto ids = dword(m.realtime, page.realtime_offset + pixel * 4), table = ids >> 24;
                unsigned active = 0;
                for (unsigned slot = 0; slot < 4; ++slot)
                {
                    const auto local = (ids >> (slot * 6)) & 63;
                    if (local == 63)
                        continue;
                    need(table < m.page_ids.size() / 126, "Source realtime pixel selects absent63-ID table");
                    lights.insert(word(m.page_ids, std::size_t(table) * 126 + local * 2));
                    ++active;
                }
                ++m.light_counts[active];
            }
        }
        m.source_lights = lights.size();
    }
    std::set<ObjectId> seen;
    for (const auto &associated : binding.meshes_view())
    {
        cancelled(o);
        need(associated.attribute_mesh < attrs.meshes.size() && seen.insert(associated.object).second,
             "Source lighting mesh ownership invalid");
        const auto &mesh = attrs.meshes[associated.attribute_mesh];
        SourceLightmapMesh row;
        row.object = associated.object;
        row.source_mesh = mesh.source_mesh;
        row.page = associated.lightmap.raw_header_index;
        row.vertices = mesh.native_vertex_indices.size();
        need(row.page < 0 || std::size_t(row.page) < m.pages.size(),
             "Source material sort lightmap header is outside actual source pages");
        for (std::size_t v = 0; v < row.vertices; ++v)
        {
            if ((v & 4095) == 0)
                cancelled(o);
            BspImportRenderVertex vertex;
            std::string error;
            if (!decode_import_render_vertex(mesh, v, vertex, error))
                throw Error(error);
            if (vertex.lightmap_uv)
            {
                need(row.page >= 0, "Lit source vertex has no actual material-sort page");
                for (float uv : *vertex.lightmap_uv)
                    need(std::isfinite(uv), "Nonfinite source atlas UV");
                need(vertex.lightmap_step.has_value(), "Lit source record lost its source step metadata");
                for (float step : *vertex.lightmap_step)
                    need(std::isfinite(step), "Nonfinite source atlas step");
                ++row.lit_vertices;
                ++m.lit;
            }
            else
            {
                need(row.page < 0, "Unlit source record unexpectedly selects a lightmap page");
                ++m.unlit;
            }
        }
        m.meshes.push_back(row);
    }
    need(m.meshes.size() == attrs.meshes.size(), "Source lighting binding omitted imported meshes");
    return m;
}
bool match(const std::vector<std::uint8_t> &a, std::span<const std::uint8_t> b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
}
}
bool bind_source_lightmaps(std::span<const std::uint8_t> bytes, const BspSourceRenderBindings &binding,
                           SourceLightmapBinding &output, std::string &error, SourceLightmapOptions o)
{
    error.clear();
    try
    {
        const auto m = measure(bytes, binding, o);
        SourceLightmapBinding out;
        out.source_sha256 = binding.source_attributes()->source_sha256;
        out.binding_lineage = binding.lineage();
        out.headers.assign(m.headers.begin(), m.headers.end());
        out.sky.assign(m.sky.begin(), m.sky.end());
        out.realtime.assign(m.realtime.begin(), m.realtime.end());
        out.page_ids.assign(m.page_ids.begin(), m.page_ids.end());
        out.headers_sha256 = sha256_hex(m.headers);
        out.sky_sha256 = sha256_hex(m.sky);
        out.realtime_sha256 = sha256_hex(m.realtime);
        out.page_ids_sha256 = sha256_hex(m.page_ids);
        out.pages = m.pages;
        out.meshes = m.meshes;
        out.texels = m.texels;
        out.lit_vertices = m.lit;
        out.unlit_vertices = m.unlit;
        out.page_id_tables = m.page_ids.size() / 126;
        out.realtime_texels_by_light_count = m.light_counts;
        out.referenced_source_light_ids = m.source_lights;
        out.source_bound = true;
        out.target_blockers = {
            "Source directional sky response depends on source camera/world lighting constants; preserve source "
            "environment before claiming equivalent illumination."};
        if (!m.realtime.empty())
            out.target_blockers.push_back(
                "TF|2 and S3 both support four 6-bit page-local light IDs and 63-u16 lookup tables. Source "
                "9-byte/texel RGBA visibility must be converted to the native 6.5-byte/texel BC5 layout; use the "
                "source realtime transfer mode.");
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_source_lightmap_binding(std::span<const std::uint8_t> bytes, const BspSourceRenderBindings &binding,
                                      const SourceLightmapBinding &candidate, std::string &error,
                                      SourceLightmapOptions o)
{
    error.clear();
    try
    {
        const auto m = measure(bytes, binding, o);
        need(candidate.source_bound && !candidate.target_ready &&
                 candidate.source_sha256 == binding.source_attributes()->source_sha256 &&
                 candidate.binding_lineage == binding.lineage(),
             "Source lighting identity/readiness mismatch");
        need(match(candidate.headers, m.headers) && match(candidate.sky, m.sky) &&
                 match(candidate.realtime, m.realtime) && match(candidate.page_ids, m.page_ids),
             "Source lighting payload differs from actual pinned source");
        need(candidate.headers_sha256 == sha256_hex(m.headers) && candidate.sky_sha256 == sha256_hex(m.sky) &&
                 candidate.realtime_sha256 == sha256_hex(m.realtime) &&
                 candidate.page_ids_sha256 == sha256_hex(m.page_ids),
             "Source lighting component hash mismatch");
        need(candidate.texels == m.texels && candidate.lit_vertices == m.lit && candidate.unlit_vertices == m.unlit &&
                 candidate.page_id_tables == m.page_ids.size() / 126 &&
                 candidate.realtime_texels_by_light_count == m.light_counts &&
                 candidate.referenced_source_light_ids == m.source_lights && candidate.pages.size() == m.pages.size() &&
                 candidate.meshes.size() == m.meshes.size(),
             "Source lighting coverage mismatch");
        for (std::size_t p = 0; p < m.pages.size(); ++p)
        {
            const auto &a = candidate.pages[p];
            const auto &b = m.pages[p];
            need(a.type == b.type && a.width == b.width && a.height == b.height && a.sky_offset == b.sky_offset &&
                     a.sky_bytes == b.sky_bytes && a.realtime_offset == b.realtime_offset &&
                     a.realtime_bytes == b.realtime_bytes,
                 "Source lightmap page descriptor/ownership mismatch");
        }
        for (std::size_t p = 0; p < m.meshes.size(); ++p)
        {
            const auto &a = candidate.meshes[p];
            const auto &b = m.meshes[p];
            need(a.object == b.object && a.source_mesh == b.source_mesh && a.page == b.page &&
                     a.vertices == b.vertices && a.lit_vertices == b.lit_vertices,
                 "Source lightmap object/page/UV association mismatch");
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool require_source_lightmap_target_transfer(const SourceLightmapBinding &binding, std::string &error)
{
    error =
        "Source lighting is bound but target transfer remains unsupported: use the source realtime lightmap transfer "
        "stage for native visibility compression and lookup/worldlight publication. Directional environment fidelity "
        "remains separate.";
    return false;
}
bool convert_source_realtime_lightmaps(std::span<const std::uint8_t> source, const SourceLightmapBinding &binding,
                                       SourceRealtimeLightmapTransfer &output, std::string &error)
{
    error.clear();
    try
    {
        need(binding.source_bound && source.size() >= 2064 && source.size() <= 0x7fffffffu &&
                 sha256_hex(source) == binding.source_sha256,
             "Realtime lightmap source identity differs from bound source");
        SourceRealtimeLightmapTransfer result;
        result.local_light_tables = binding.page_ids;
        const auto lights = lump(source, 54, dword(source, 16 + 54 * 16 + 8));
        need((lights.empty() || dword(source, 16 + 54 * 16 + 8) == 3) && lights.size() % 112 == 0 &&
                 lights.size() / 112 <= 0x3fe0,
             "Realtime lights require bounded native 112-byte worldlight v3 records");
        result.world_lights.assign(lights.begin(), lights.end());
        result.world_light_count = lights.size() / 112;
        need(binding.page_ids.size() % 126 == 0,
             "Realtime63-ID lookup table extent is invalid");
        const auto tables = binding.page_ids.size() / 126;
        // Hardware rows omit the ambient prefix. Table entries already use this compact space.
        need(worldlights::valid(lights), "Invalid source worldlight ambient prefix");
        std::size_t ambient = 0;
        while (ambient < result.world_light_count && worldlights::read(lights, ambient).type == 5)
            ++ambient;
        const auto handle_count = result.world_light_count - ambient;
        std::array<std::uint8_t, 256> linear{};
        for (unsigned i = 0; i < 256; ++i)
        {
            const double x = i / 255.;
            linear[i] = std::uint8_t(std::lround(255 * (x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4))));
        }
        auto bc4 = [](const std::array<std::uint8_t, 16> &values, double &maximum_error) {
            std::array<std::uint8_t, 8> block{};
            const auto [low, high] = std::minmax_element(values.begin(), values.end());
            block[0] = *high;
            block[1] = *low;
            if (*high == *low)
                return block;
            std::array<double, 8> palette{};
            palette[0] = *high;
            palette[1] = *low;
            for (unsigned i = 2; i < 8; ++i)
                palette[i] = *high == *low ? *high : ((8 - i) * double(*high) + (i - 1) * double(*low)) / 7;
            std::uint64_t selectors = 0;
            for (unsigned i = 0; i < 16; ++i)
            {
                unsigned best = 0;
                for (unsigned p = 1; p < 8; ++p)
                    if (std::abs(palette[p] - values[i]) < std::abs(palette[best] - values[i]))
                        best = p;
                selectors |= std::uint64_t(best) << (3 * i);
                maximum_error = std::max(maximum_error, std::abs(palette[best] - values[i]) / 255.);
            }
            for (unsigned i = 0; i < 6; ++i)
                block[i + 2] = std::uint8_t(selectors >> (i * 8));
            return block;
        };
        for (const auto &page : binding.pages)
        {
            const std::size_t width = page.width, height = page.height, n = width * height;
            need(width && height, "Realtime target pages require nonzero dimensions");
            // 4 ID bytes per texel, then the visibility planes in whole 4x4 blocks.
            const auto companion = realtime_lightmap_companion_bytes(width, height);
            need(result.realtime.size() <= 0x7fffffffu && companion <= 0x7fffffffu - result.realtime.size(),
                 "Realtime conversion output exceeds signed BSP extent");
            const auto start = result.realtime.size();
            result.realtime.resize(start + companion, 0);
            if (binding.realtime.empty())
            {
                std::fill(result.realtime.begin() + start, result.realtime.begin() + start + n * 4, 255);
                continue;
            }
            need(page.realtime_offset <= binding.realtime.size() &&
                     n * 8 <= binding.realtime.size() - page.realtime_offset,
                 "Source realtime page escapes bound payload");
            std::copy_n(binding.realtime.begin() + page.realtime_offset, n * 4, result.realtime.begin() + start);
            const auto sun_base = result.sun_visibility.size();
            result.sun_visibility.resize(sun_base + n, 0);
            for (std::size_t pixel = 0; pixel < n; ++pixel)
            {
                const auto ids = dword(binding.realtime, page.realtime_offset + pixel * 4), table = ids >> 24;
                auto encoded = ids;
                for (unsigned slot = 0; slot < 4; ++slot)
                {
                    const auto local = (ids >> (slot * 6)) & 63;
                    if (local == 63)
                        continue;
                    need(table < tables, "Source realtime texel references an absent light table");
                    const auto handle = word(binding.page_ids, std::size_t(table) * 126 + local * 2);
                    need(handle < handle_count, "Source realtime texel references an absent worldlight");
                    // S3's local shader subtracts world position even for zero-radius rows.
                    // Directional lighting is handled separately by the sun pass.
                    if (dword(lights, (ambient + handle) * 112 + 52) == 3)
                    {
                        // TF|2 isSun (+104) selects the first matching visibility slot.
                        // The shader floors matches to 1e-5, so reserve zero for no match.
                        auto &sun = result.sun_visibility[sun_base + pixel];
                        if (!sun)
                        {
                            const auto v = binding.realtime[page.realtime_offset + 4 * n + 4 * pixel + slot];
                            sun = std::max<std::uint8_t>(1, slot == 3 ? v : linear[v]);
                        }
                        encoded |= 63u << (slot * 6);
                        ++result.placeholder_light_references;
                        continue;
                    }
                    ++result.active_light_references;
                }
                for (unsigned byte = 0; byte < 4; ++byte)
                    result.realtime[start + pixel * 4 + byte] = std::uint8_t(encoded >> (byte * 8));
            }
            const auto visibility = page.realtime_offset + n * 4;
            // Each strip owns a row of blocks in each BC5 half. Keep the original
            // half-major layout regardless of worker order, and reduce errors after join.
            // Blocks past the page edge repeat its last column and row.
            const std::size_t strips = (height + 3) / 4, columns = (width + 3) / 4;
            std::vector<double> strip_errors(strips);
            auto encode_strip = [&](std::size_t strip) {
                double maximum_error = 0;
                for (unsigned half = 0; half < 2; ++half)
                {
                    const auto first_block = (half * strips + strip) * columns;
                    for (std::size_t col = 0; col < columns; ++col)
                    {
                        for (unsigned channel = 0; channel < 2; ++channel)
                        {
                            std::array<std::uint8_t, 16> values{};
                            const unsigned source_channel = half * 2 + channel;
                            for (unsigned dy = 0; dy < 4; ++dy)
                                for (unsigned dx = 0; dx < 4; ++dx)
                                {
                                    const auto texel = std::min(strip * 4 + dy, height - 1) * width +
                                                       std::min(col * 4 + dx, width - 1);
                                    const auto value = binding.realtime[visibility + texel * 4 + source_channel];
                                    values[dy * 4 + dx] = source_channel == 3 ? value : linear[value];
                                }
                            const auto encoded = bc4(values, maximum_error);
                            std::copy(encoded.begin(), encoded.end(),
                                      result.realtime.begin() + start + n * 4 + (first_block + col) * 16 + channel * 8);
                        }
                    }
                }
                strip_errors[strip] = maximum_error;
            };
            if (n >= 65536)
            {
                const auto stats = map_parallel_for(strips, {}, encode_strip);
                need(stats.completed == strips, "Realtime BC5 strip encoding incomplete");
            }
            else
            {
                for (std::size_t strip = 0; strip < strips; ++strip)
                    encode_strip(strip);
            }
            for (std::size_t strip = 0; strip < strips; ++strip)
                result.maximum_visibility_error = std::max(result.maximum_visibility_error, strip_errors[strip]);
        }
        if (tables)
            worldlights::complete_light_pages(result.local_light_tables, handle_count);
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
void apply_source_sun_visibility(std::vector<std::uint8_t> &sky, const SourceLightmapBinding &binding,
                                 std::span<const std::uint8_t> visibility)
{
    if (visibility.empty())
        return;
    need(sky.size() % 8 == 0 && sky.size() / 8 == visibility.size(), "Sun visibility and sky extent differ");
    std::size_t cursor = 0;
    for (const auto &page : binding.pages)
    {
        const auto n = std::size_t(page.width) * page.height;
        need(n <= visibility.size() - cursor, "Sun visibility page outside sky atlas");
        const auto alpha = cursor * 8 + n * 4 + 3;
        for (std::size_t i = 0; i < n; ++i)
            sky[alpha + i * 4] = visibility[cursor + i];
        cursor += n;
    }
    need(cursor == visibility.size(), "Unused sun visibility texels");
}
int run_map_source_lightmap_bindings_cli(const std::vector<std::string> &args)
{
    need(args.size() == 4 && args[0] == "map-source-lightmap-bindings",
         "Usage: map-source-lightmap-bindings INPUT.rmap INPUT.rattrs PINNED_SOURCE.bsp");
    const auto project_storage = file_view(path_utf8(args[1]));
    const auto project = project_storage->span();
    const auto sidecar_storage = file_view(path_utf8(args[2]));
    const auto sidecar = sidecar_storage->span();
    const auto source_storage = file_view(path_utf8(args[3]));
    const auto source = source_storage->span();
    Document document;
    std::string error;
    if (!parse_project(std::string_view(reinterpret_cast<const char *>(project.data()), project.size()), document,
                       error))
        throw Error(error);
    auto attrs = std::make_shared<BspImportRenderAttributes>();
    if (!parse_bsp_import_render_attributes(sidecar, *attrs, error))
        throw Error(error);
    BspSourceRenderBindings bindings;
    if (!build_bsp_source_render_bindings(document, attrs, bindings, error))
        throw Error(error);
    SourceLightmapBinding lighting;
    if (!bind_source_lightmaps(source, bindings, lighting, error) ||
        !validate_source_lightmap_binding(source, bindings, lighting, error))
        throw Error(error);
    std::cout << "{\"schema\":\"resource-source-lightmap-bindings-v1\",\"source_sha256\":"
              << json_string(lighting.source_sha256) << ",\"binding_lineage\":" << json_string(lighting.binding_lineage)
              << ",\"pages\":" << lighting.pages.size() << ",\"texels\":" << lighting.texels
              << ",\"sky_bytes\":" << lighting.sky.size() << ",\"realtime_bytes\":" << lighting.realtime.size()
              << ",\"page_id_tables\":" << lighting.page_id_tables
              << ",\"referenced_source_light_ids\":" << lighting.referenced_source_light_ids
              << ",\"realtime_texels_by_light_count\":[" << lighting.realtime_texels_by_light_count[0] << ','
              << lighting.realtime_texels_by_light_count[1] << ',' << lighting.realtime_texels_by_light_count[2] << ','
              << lighting.realtime_texels_by_light_count[3] << ',' << lighting.realtime_texels_by_light_count[4]
              << "],\"lit_vertices\":" << lighting.lit_vertices << ",\"unlit_vertices\":" << lighting.unlit_vertices
              << ",\"source_bound\":true,\"target_ready\":false,\"engine_ready\":false,\"target_blockers\":[";
    bool comma = false;
    for (const auto &blocker : lighting.target_blockers)
    {
        if (comma)
            std::cout << ',';
        comma = true;
        std::cout << json_string(blocker);
    }
    std::cout << "]}\n";
    return 0;
}
}
