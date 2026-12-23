#pragma once
// Original read-only inspection of the compiler's actual baked BSP lightmaps.
#include "formats/map_bsp.hpp"
#include <atomic>
#include "foundation/map_parallel.hpp"
#include <limits>
namespace rsr::map
{
struct BakedPreviewOptions
{
    // 0 derives each bound: memory from available RAM, source bytes from the memory budget,
    // triangles/texels unbounded (memory admission still applies).
    std::size_t memory_budget{}, source_limit{};
    std::size_t max_triangles{}, max_texels{};
    const std::atomic_bool *cancel{};
};
inline BakedPreviewOptions resolve_baked_preview_options(BakedPreviewOptions o)
{
    o.memory_budget = map_memory_budget(o.memory_budget);
    if (!o.source_limit)
        o.source_limit = o.memory_budget;
    if (!o.max_triangles)
        o.max_triangles = (std::numeric_limits<std::size_t>::max)();
    if (!o.max_texels)
        o.max_texels = (std::numeric_limits<std::size_t>::max)();
    return o;
}
struct BakedPreviewPage
{
    std::uint16_t width{}, height{};
    bool baked_surface{};
    // Decoded linear irradiance, including the native (alpha+1)/64 HDR gain.
    std::vector<std::array<float, 3>> linear;
};
struct BakedPreviewChart
{
    std::array<std::array<float, 2>, 3> uv{};
    std::uint32_t mesh{};
    std::uint16_t page{}, material{};
};
struct BakedLightingPreview
{
    std::vector<BakedPreviewPage> pages;
    std::vector<BakedPreviewChart> charts;
    std::string source_sha256, source_path;
    std::uint32_t map_revision{};
    std::size_t source_bytes{}, texels{}, retained_bytes{};
    bool structural_ready{}, engine_ready{};
};
// Our strict authored S3 direct-bake profile only. Existing output survives any
// refusal/cancellation. The receipt binds the preview to the supplied BSP bytes.
bool decode_baked_lighting_preview(const bsp::Container &, BakedLightingPreview &, std::string &error,
                                   BakedPreviewOptions options = {});
bool load_baked_lighting_preview(const std::filesystem::path &, BakedLightingPreview &, std::string &error,
                                 BakedPreviewOptions options = {});
// CPU display conversion is one bounded selected-page operation, not scene
// rendering. Exposure is -8..8 stops; optional Reinhard preserves HDR contrast.
bool make_baked_preview_rgba(const BakedLightingPreview &, std::size_t page, double exposure_stops, bool tonemap,
                             std::vector<std::uint8_t> &rgba, std::string &error);
void test_map_baked_preview();
}
