#pragma once
// Original explicit analysis composition. This does not publish a playable mod.
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_bsp_source_categories.hpp"
namespace rsr::map
{
struct SourceWorldRenderAdmission;
bool inspect_source_scene_render_geometry(const bsp::Container &, bsp::GeometryInfo &, std::string &,
                                          const SourceWorldRenderCategories * = nullptr,
                                          bool source_sky_lighting = false);
bool assemble_source_scene_analysis(const bsp::Container &, const bsp::GeometryInfo &,
                                    const bsp::StaticPropDictionary &, std::span<const bsp::StaticPropModelBounds>,
                                    const Document &, bsp::Container &, std::vector<bsp::EntitySidecar> &,
                                    std::string &, const SourceWorldRenderCategories * = nullptr,
                                    bool source_sky_lighting = false, bool source_particles_verified = false,
                                    // Props whose model has no readable provider bounds are culled as a point at
                                    // their origin and reported here (bsp::resolve_static_prop_providers).
                                    std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
bool verify_source_scene_categories(std::span<const std::uint8_t> source, std::string_view expected_source_sha256,
                                    const bsp::Container &, bsp::GeometryInfo &, SourceWorldRenderCategories &,
                                    std::string &,
                                    const std::filesystem::path *sky_lighting_material_bindings = nullptr,
                                    // Admission the caller already loaded from sky_lighting_material_bindings;
                                    // its payloads are then not hashed again (receipt identity still checked).
                                    const SourceWorldRenderAdmission *verified_admission = nullptr);
bool verify_source_scene_sky_bindings(const std::filesystem::path &, const bsp::Container &,
                                      const SourceWorldRenderCategories &, std::string &);
int run_map_source_scene_assembly_cli(const std::vector<std::string> &);
void test_map_source_scene_assembly();
}
