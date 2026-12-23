#pragma once
// Original explicit analysis-only world render assembly. Never map publication.
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_source_categories.hpp"
namespace rsr::map
{
struct SourceWorldRenderMaterial
{
    std::string source_material, runtime_material;
};
struct SourceWorldRenderAdmission
{
    std::string source_sha256, material_receipt_sha256, private_receipt_sha256;
    std::vector<SourceWorldRenderMaterial> materials;
    // Set only by the receipt/hash verifier or an already verified native host.
    bool providers_verified{};
};
struct SourceWorldRenderOptions
{
    std::size_t memory_budget{SIZE_MAX};
    const std::atomic_bool *cancel{};
    std::shared_ptr<const SourceWorldRenderCategories> categories;
};
struct SourceWorldRenderInfo
{
    std::size_t triangles{}, vertices{}, meshes{}, materials{}, compared_vertices{};
    std::string binding_lineage, material_receipt_sha256;
    bool structural_ready{}, collision_emitted{}, lighting_preserved{}, engine_ready{};
};
bool load_source_world_render_admission(const std::filesystem::path &, std::string_view source_sha256,
                                        SourceWorldRenderAdmission &, std::string &,
                                        SourceWorldRenderOptions options = {});
bool assemble_source_world_render_analysis(const Document &, const BspSourceRenderBindings &,
                                           const SourceWorldRenderAdmission &, bsp::Container &, bsp::GeometryInfo &,
                                           SourceWorldRenderInfo &, std::string &,
                                           SourceWorldRenderOptions options = {});
// Independently compares native20/positions/normals/index/material spans to the
// bound imported source. Does not call the geometry producer or compile_scene.
bool validate_source_world_render_analysis(const Document &, const BspSourceRenderBindings &,
                                           const SourceWorldRenderAdmission &, const bsp::Container &,
                                           SourceWorldRenderInfo &, std::string &,
                                           SourceWorldRenderOptions options = {});
int run_map_source_world_render_analysis_cli(const std::vector<std::string> &);
void test_map_source_world_render_analysis();
struct RenderBatchReport
{
    std::size_t sorts_before{}, sorts_after{}, meshes{};
};
// Folds per-mesh material sorts into shared sorts (see definition).
RenderBatchReport merge_render_batches(bsp::Container &image);
}
