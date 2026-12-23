#pragma once
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace rsr::map
{
// Lightmap page, cubemap and probe-tree bounds of the target BSP format (formats/profiles/formats/rbsp47.json).
struct LightmapFormat
{
    std::size_t max_pages{}, max_cubemaps{}, max_component_bytes{}, max_page_dimension{}, alignment{}, light_handles{};
    unsigned probe_tree_depth{};
};
inline const LightmapFormat &lightmap_format()
{
    static const LightmapFormat format = [] {
        auto need = [](bool ok, const std::string &m) {
            if (!ok)
                throw std::runtime_error(m);
        };
        namespace P = rb_profile;
        const auto *doc = rb_profile_json("formats/rbsp47.json");
        need(doc && doc->IsObject(), "rBSP format profile (formats/profiles/formats/rbsp47.json) is missing or invalid");
        auto value = [&](const rapidjson::Value *v, const char *what) {
            need(v != nullptr, std::string("rBSP format profile lacks ") + what);
            const auto n = P::number(*v);
            need(n != 0, std::string("rBSP format profile has an invalid ") + what);
            return std::size_t(n);
        };
        const auto *pages = P::member(doc, "lightmap_pages");
        LightmapFormat f;
        // Page count: the smaller of the signed page index field (sentinel -1, 2^(bits-1) pages) and the engine's
        // fixed page tables (the engine writes entry page + 1 unchecked; cleared_bytes / entry_stride pages).
        const auto index_bits = value(P::member(pages, "page_index_bits"), "lightmap_pages.page_index_bits");
        need(index_bits >= 2 && index_bits <= 32, "rBSP format profile has an invalid lightmap_pages.page_index_bits");
        const auto *table = P::member(pages, "page_table");
        const auto table_bytes = value(P::member(table, "cleared_bytes"), "lightmap_pages.page_table.cleared_bytes");
        const auto table_stride = value(P::member(table, "entry_stride"), "lightmap_pages.page_table.entry_stride");
        need(table_bytes >= table_stride && !(table_bytes % table_stride),
             "rBSP format profile has an invalid lightmap_pages.page_table");
        f.max_pages = (std::min)(std::size_t(1) << (index_bits - 1), table_bytes / table_stride);
        // Per-component bytes: the sky/realtime lumps are bounded by the i32 lump length.
        f.max_component_bytes = bsp::HierarchyFieldWidths::lump_bytes;
        f.alignment = value(P::member(pages, "dimension_alignment"), "lightmap_pages.dimension_alignment");
        need(!(f.alignment & (f.alignment - 1)), "rBSP format profile has an invalid lightmap_pages.dimension_alignment");
        // Page edge: u16 header field and the D3D11 Texture2D edge of the taller BC5 visibility plane.
        const auto texture_edge = value(P::member(pages, "texture_max_dimension"), "lightmap_pages.texture_max_dimension");
        const auto height_factor =
            value(P::member(pages, "visibility_height_factor"), "lightmap_pages.visibility_height_factor");
        f.max_page_dimension =
            (std::min)(std::size_t((std::numeric_limits<std::uint16_t>::max)()), texture_edge / height_factor) &
            ~(f.alignment - 1);
        need(f.max_page_dimension >= 2 * f.alignment, "rBSP format profile admits no lightmap page edge");
        const auto cube_bits = value(P::member(P::member(P::member(doc, "lumps"), "cubemaps"), "index_bits"),
                                     "cubemaps.index_bits");
        need(cube_bits >= 2 && cube_bits <= 32, "rBSP format profile has an invalid cubemaps.index_bits");
        f.max_cubemaps = std::size_t(1) << (cube_bits - 1); // signed cube index, -1 none
        f.light_handles =
            value(P::member(P::member(doc, "encoded_world_light_handle"), "limit"), "encoded_world_light_handle.limit");
        f.probe_tree_depth =
            unsigned(value(P::member(P::member(P::member(doc, "lumps"), "light_probe_tree"), "max_depth"),
                           "light_probe_tree.max_depth"));
        return f;
    }();
    return format;
}
// Realtime-light companion (lump 0x69). Size contract from the S3 loader ("Odd
// LUMP_LIGHTMAP_DATA_REAL_TIME_LIGHTS lump size"): for every page whose 0x53 type low byte is 1, with
// T = W*H and A = align4(W)*align4(H), it expects 4T + 2A + A/2 bytes, pages contiguous: a W*H R32 light-ID
// plane (4T), a W x 2H BC5 visibility image (2A), and an A/2-byte third block plane. Pages of other types own none.
inline constexpr std::uint32_t realtime_lightmap_no_light = 0x00ffffffu; // retail value of unlit texels
inline constexpr bool realtime_lightmap_page(std::uint32_t type)
{
    return (type & 0xff) == 1;
}
inline std::size_t realtime_lightmap_companion_bytes(std::size_t width, std::size_t height)
{
    const std::size_t texels = width * height, aligned = ((width + 3) & ~std::size_t(3)) * ((height + 3) & ~std::size_t(3));
    return texels * 4 + aligned * 2 + aligned / 2;
}
// The third plane (A/2) is never uploaded. The engine steps over it only when lump 0x62 came from the .bsp
// (flag world+0xF8 clear); when 0x62 comes from its own .bsp_lump file, the 0x69 data must hold 4T + 2A bytes per
// page while the header length still counts all three planes.
inline std::size_t realtime_lightmap_third_plane_bytes(std::size_t width, std::size_t height)
{
    return ((width + 3) & ~std::size_t(3)) * ((height + 3) & ~std::size_t(3)) / 2;
}
struct RealtimeLightmapBytes
{
    std::size_t full{}, without_third_plane{};
};
inline RealtimeLightmapBytes realtime_lightmap_bytes(std::span<const std::uint8_t> headers)
{
    if (headers.size() % 8)
        throw std::runtime_error("Lightmap header table stride is not 8 bytes");
    RealtimeLightmapBytes total;
    for (std::size_t at = 0; at < headers.size(); at += 8)
        if (realtime_lightmap_page(headers[at]))
        {
            const std::size_t width = headers[at + 4] | std::size_t(headers[at + 5]) << 8,
                              height = headers[at + 6] | std::size_t(headers[at + 7]) << 8,
                              full = realtime_lightmap_companion_bytes(width, height);
            total.full += full;
            total.without_third_plane += full - realtime_lightmap_third_plane_bytes(width, height);
        }
    return total;
}
// Converts lump 0x69 between its two forms. keep_third_plane false: full form in, third planes left out.
// keep_third_plane true: file form in, third planes restored as zeros.
inline std::vector<std::uint8_t> convert_realtime_lightmap(std::span<const std::uint8_t> headers,
                                                           std::span<const std::uint8_t> data, bool keep_third_plane)
{
    const auto size = realtime_lightmap_bytes(headers);
    if (data.size() != (keep_third_plane ? size.without_third_plane : size.full))
        throw std::runtime_error("Realtime lightmap lump 0x69 does not match the lightmap pages of lump 0x53");
    std::vector<std::uint8_t> out;
    out.reserve(keep_third_plane ? size.full : size.without_third_plane);
    std::size_t cursor = 0;
    for (std::size_t at = 0; at < headers.size(); at += 8)
        if (realtime_lightmap_page(headers[at]))
        {
            const std::size_t width = headers[at + 4] | std::size_t(headers[at + 5]) << 8,
                              height = headers[at + 6] | std::size_t(headers[at + 7]) << 8,
                              third = realtime_lightmap_third_plane_bytes(width, height),
                              uploaded = realtime_lightmap_companion_bytes(width, height) - third;
            const auto page = data.subspan(cursor, uploaded);
            out.insert(out.end(), page.begin(), page.end());
            if (keep_third_plane)
                out.resize(out.size() + third, 0);
            cursor += keep_third_plane ? uploaded : uploaded + third;
        }
    return out;
}
// Companion bytes for every page in a lump-0x53 header table, with no realtime lights assigned.
inline std::vector<std::uint8_t> empty_realtime_lightmap_companions(const std::vector<std::uint8_t> &headers)
{
    if (headers.size() % 8)
        throw std::runtime_error("Lightmap header table stride is not 8 bytes");
    std::vector<std::uint8_t> bytes;
    for (std::size_t at = 0; at < headers.size(); at += 8)
    {
        if (!realtime_lightmap_page(headers[at]))
            continue;
        const std::size_t width = headers[at + 4] | std::size_t(headers[at + 5]) << 8,
                          height = headers[at + 6] | std::size_t(headers[at + 7]) << 8, texels = width * height;
        for (std::size_t i = 0; i < texels; ++i)
            for (unsigned k = 0; k < 4; ++k)
                bytes.push_back(std::uint8_t(realtime_lightmap_no_light >> (8 * k)));
        bytes.resize(bytes.size() + realtime_lightmap_companion_bytes(width, height) - texels * 4, 0);
    }
    return bytes;
}
}
