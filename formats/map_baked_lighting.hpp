#pragma once
#include "formats/map_bsp.hpp"
#include "formats/map_bsp_job.hpp"
namespace rsr::map
{
struct BakedLightingOptions
{
    unsigned workers{};
    // memory_budget 0: RAM available at bake time. max_samples/max_light_tests 0: no work cap (memory admission bounds
    // the bake).
    std::size_t memory_budget{}, max_samples{}, max_light_tests{};
    const std::atomic_bool *cancel{};
    double luxel_size{32}, ambient{.04};
    // Directions sampled over the sky hemisphere for the sky plane and probe sky rows. 0 bakes no sky.
    std::size_t sky_directions{128};
    std::uint16_t page_limit{256};
    std::filesystem::path cube_samples; // Ordered raw L2A rows matching the supplied native texture array.
    // Folder that keeps the last bakes of 1 map (modules/ReBuild/map_baked_cache.hpp). A build whose bake inputs are
    // the same takes the kept lumps back instead of baking again. Empty: every build bakes. Read by
    // make_candidate_baked_lighting_callback only.
    std::filesystem::path cache;
};
struct BakedLightingChart
{
    std::size_t triangle{}, mesh{};
    std::uint16_t page{}, x{}, y{}, width{}, height{};
    std::array<std::array<float, 2>, 3> uv{};
};
struct BakedLightingInfo
{
    ParallelStats parallel;
    std::vector<BakedLightingChart> charts;
    std::shared_ptr<const SurfaceLight> surface_light; // the light surfaces send on, for the probes of the same map
    std::size_t bounces{}, bounce_cells{}, bounce_points{}, bounce_texels{}; // texels lit by a gather of their own
    std::size_t samples{}, shadow_rays{}, shadowed_rays{}, saturated_texels{};
    std::size_t original_normal_count{}, solid_vertices{}, original_atlas_pages{}, original_atlas_bytes{};
    std::uint16_t added_pages{};
    bool structural_ready{}, baked{}, engine_ready{};
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    std::vector<PhaseTiming> phases; // where the time of the bake went
};
// Original direct-light/shadow bake into real S3 native32 vertices and planar
// type1 BSP lightmap pages. Existing overlay pages remain intact. Atomic.
// The original admitted container is retained by the caller for independent
// readback validation; no provenance/witness bytes are inserted into the BSP.
bool bake_native_lighting(const CompileResult &scene, const bsp::Container &base, const bsp::GeometryInfo &geometry,
                          bsp::Container &output, bsp::GeometryInfo &output_geometry, BakedLightingInfo &info,
                          std::string &error, BakedLightingOptions options = {});
bool validate_baked_lighting(const bsp::Container &base, const bsp::Container &baked, const BakedLightingInfo &info,
                             std::string &error);
// Standalone disk-readback validator. Reconstructs and validates the strict
// canonical authored profile without requiring an in-memory bake receipt.
bool validate_baked_candidate(const bsp::Container &baked, std::string &error);
bsp::CandidateBakedLightingCallback make_candidate_baked_lighting_callback(BakedLightingOptions options = {});
// Actual native first-plane SRGB sampling, alpha multiplier (A+1)/64.
std::array<std::uint8_t, 4> encode_native_lightmap_color(std::array<double, 3> linear);
std::array<double, 3> decode_native_lightmap_color(std::array<std::uint8_t, 4> pixel);
// Second plane: rgb = sky direction x sky visibility (127 = 0, 254 = 1), alpha = sun visibility.
std::array<std::uint8_t, 4> encode_native_lightmap_sky(Vec3 sky, double sun_visibility);
// Irradiance the world pixel shader adds from the second plane on a surface with this normal.
std::array<double, 3> native_lightmap_sky_irradiance(std::array<std::uint8_t, 4> pixel, Vec3 normal,
                                                     Vec3 sun_direction, std::array<double, 3> sun,
                                                     std::array<double, 3> sky);
void test_map_baked_lighting();
// Light is continuous across a split flat surface and free of black texels where solids touch.
void test_map_baked_contacts();
}
