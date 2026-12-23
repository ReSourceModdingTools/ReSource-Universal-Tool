#pragma once
#include "modules/ReBuild/map_water_format.hpp"
#include "formats/map_compile.hpp"
#include <span>

namespace rsr::map
{
// Host-side render plan only. These fields are not an engine mesh layout.
struct WaterRenderSource
{
    ObjectId object{};
    CompileBounds bounds;
    std::uint32_t water_row{}, texture_data_index{};
};
struct WaterRenderSurface
{
    ObjectId object{};
    std::uint32_t water_row{}, texture_data_index{};
    std::array<CompileVertex, 4> vertices;
    std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
};
struct WaterRenderPlan
{
    std::vector<WaterRenderSurface> surfaces;
    // Intentionally no collision primitives, native mesh flags or leaf-water
    // row bytes. The emitter must establish those independent contracts first.
    bool engine_ready{}, native_mesh_profile_verified{};
    std::vector<std::string> unresolved;
};
// Bounded deterministic upward top faces with texture-dimension-based UVs.
// Output changes only on success. Never inserts water into SOLID triangles.
bool plan_water_render_surfaces(std::span<const WaterRenderSource> sources, std::span<const CompileMaterial> materials,
                                WaterRenderPlan &out, std::string &error,
                                std::size_t max_surfaces = std::size_t(water_format::s16_max));
// Uses compile water order as the explicit leaf-water row order.
bool plan_water_render_surfaces(const CompileResult &scene, WaterRenderPlan &out, std::string &error,
                                std::size_t max_surfaces = std::size_t(water_format::s16_max));
// Plan indices are authored outward counterclockwise (front side = stored normal). S3 draws a triangle's front
// face clockwise against its stored normal: every retail world/water mesh and the solid-world emitter
// (map_bsp_geometry.cpp native_draw_order) follow it, and back faces are culled. Derives the native draw index
// order per triangle from the surface's positions and stored normals; fails on degenerate or edge-on triangles.
bool water_native_draw_indices(const WaterRenderSurface &surface, std::array<std::uint16_t, 6> &out,
                               std::string &error);
void test_map_water_render();
}
