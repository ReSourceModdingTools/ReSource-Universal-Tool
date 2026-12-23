#pragma once
// Original ReSource editable decal geometry. No Radiant implementation copied.
#include "formats/map_document.hpp"

namespace rsr::map
{
struct DecalOptions
{
    double width{64}, height{64}, rotation_degrees{}, surface_offset{.25};
    // Must be selected explicitly. A name alone does not establish an Apex
    // decal-compatible alpha shader or a resident material provider.
    std::string material;
    double stretch_limit{.707};
    std::array<double, 2> uv_origin{}, uv_extent{1, 1};
    Vec3 s_axis{}; // Optional retail flag 0x80, zero selects automatic basis.
    // World units per texture repeat along width/height (material mapping size x texture scale). With tile on, a
    // decal larger than this repeats the image (vertex UVs past 1, wrap sampling) instead of stretching it; 0 or
    // tile off spans the image once over the decal. Atlas sub-rectangles (uv_origin/uv_extent) never repeat.
    std::array<double, 2> texture_size{};
    bool tile{true};
};
// The provider emits front-wound triangles intersecting the conservative query.
// Positions, hit and axes must all be in the same receiver coordinate space.
using DecalReceiver = std::array<TerrainVertex, 3>;
using DecalEmit = std::function<void(const DecalReceiver &)>;
using DecalQuery = std::function<void(Vec3 low, Vec3 high, const DecalEmit &)>;
std::array<Vec3, 2> decal_axes(Vec3 normal, const DecalOptions &);
bool project_decal(Vec3 hit, Vec3 normal, const DecalOptions &, const DecalQuery &, TerrainMesh &output,
                   std::string &error);
// Projector record for a placed decal and the options that re-project it (rotation from the stored axis).
TerrainDecalSource decal_source(Vec3 hit, Vec3 normal, const DecalOptions &);
DecalOptions decal_options(const TerrainDecalSource &, std::string material);
// Applies a point transform to the record (translate, rotate, scale, mirror alike); false when it degenerates.
bool transform_decal_source(TerrainDecalSource &, const std::function<Vec3(Vec3)> &position);
bool decal_mapping_size(DecalOptions &, unsigned width, unsigned height, float scale, float request_scale = 1,
                        float variation = 0, float signed_sample = 0);
// Makes one planar quad aligned to the requested outward surface normal.
// Four independent UV corners and two front-wound triangles; no solid brush.
// Transactional. The caller allocates the stable object ID through Editor.
// Decals remain explicitly marked and must not enter ordinary terrain collision.
bool generate_decal_mesh(Vec3 hit, Vec3 surface_normal, const DecalOptions &options, TerrainMesh &output,
                         std::string &error);
void test_map_decal_tool();
}
