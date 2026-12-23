#pragma once
#include "foundation/core.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_water_render.hpp"
#include <optional>

namespace rsr::map::bsp
{
struct WaterRenderVertexBinding
{
    std::array<double, 2> uv_at20;
    Vec3 tangent;
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    bool tangent_sign{};
};
struct WaterRenderMeshBinding
{
    // Ordinal of the three cumulative LevelInfo ranges. Its engine semantic name
    // is deliberately not inferred. The caller must provide a verified choice.
    unsigned range_ordinal{3};
    std::int16_t lightmap_index{-1};
    std::optional<std::array<WaterRenderVertexBinding, 4>> vertices;
    // Preserved/explicit measured metadata; semantic meaning is not guessed.
    // Disk byte10 low byte must be selector2. Sort words are disk offsets4/6;
    // word6 is the inclusive vertex span and must be3 for this four-vertex quad.
    std::optional<std::array<std::uint8_t, 12>> mesh_bytes10_21;
    std::optional<std::array<std::uint16_t, 2>> sort_words4_6;
};
struct WaterBspRenderInfo
{
    std::size_t first_mesh{}, added_meshes{}, added_vertices{};
    std::vector<std::uint32_t> surface_mesh_indices;
    bool engine_ready{};
    std::vector<std::string> warnings;
};
// Original experimental stock-profile append. Fixed measured disk flags
// 0x103210 require selector2/lump49/32B; texture flags0x3210. Explicit per-vertex
// second UV/tangent and fully validated type1 lightmap pages/data are mandatory.
// Mesh byte8 stores the inclusive last-vertex offset3, not vertex count4. Initial world
// must contain only the original opaque group. Collision lumps/base survive.
// This does not populate cells or establish native material/engine readiness.
bool append_water_bsp_render(const WaterRenderPlan &plan, std::span<const WaterRenderMeshBinding> bindings,
                             Container &image, GeometryInfo &geometry, WaterBspRenderInfo &out, std::string &error,
                             std::size_t max_output_bytes = std::size_t(rsr::available_physical_memory()));
void test_map_water_bsp_render();
}
