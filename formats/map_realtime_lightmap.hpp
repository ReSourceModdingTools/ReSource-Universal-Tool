// The 2 forms of lump 0x69 (realtime lights of the lightmap pages) of an rBSP v47 map, and the rule that picks one.
// Shared by everything that moves lumps between a .bsp and its .bsp_lump files.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
namespace rsr::map
{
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
}
