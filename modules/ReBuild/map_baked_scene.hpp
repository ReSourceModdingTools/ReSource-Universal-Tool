#pragma once
// Original read-only projection of our validated native baked SOLID profile.
#include "modules/ReBuild/map_baked_preview.hpp"
#include "foundation/map_material_binding.hpp"
namespace rsr::map
{
struct BakedSceneVertex
{
    std::array<float, 3> position{}, normal{};
    std::array<float, 2> uv{}, lightmap_uv{};
};
static_assert(sizeof(BakedSceneVertex) == 40);
struct BakedSceneRange
{
    std::uint32_t first{}, count{};
    std::uint16_t material{}, page{};
};
struct BakedSceneSnapshot
{
    BakedLightingPreview lighting;
    std::vector<BakedSceneVertex> vertices;
    std::vector<BakedSceneRange> ranges;
    WorldMaterialBindingPlan materials;
    CompileBounds bounds;
    std::size_t omitted_meshes{};
};
// CPU input + validation + decoded geometry admission is bounded before copies.
// Only authored, independently validated native32 baked solids are admitted.
// Overlays and entity/static-prop models are deliberately not reconstructed.
bool decode_baked_scene(const bsp::Container &, BakedSceneSnapshot &, std::string &, BakedPreviewOptions options = {});
bool load_baked_scene(const std::filesystem::path &, BakedSceneSnapshot &, std::string &,
                      BakedPreviewOptions options = {});
void test_map_baked_scene();
}
