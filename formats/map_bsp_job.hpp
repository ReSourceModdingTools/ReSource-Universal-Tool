#pragma once
#include <map>
#include <set>
#include "formats/map_bsp.hpp"
#include "formats/map_cubemap_projection.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_requirements.hpp"
#include <string_view>
#include <atomic>
#include <functional>
#include <utility>
namespace rsr::map::bsp
{
struct CandidateArtifact
{
    std::string name;
    std::uint64_t bytes{};
    std::uint32_t crc32{};
};
struct CandidateGeneratedFile
{
    std::string path;
    std::vector<std::uint8_t> bytes;
};
struct CandidatePrecacheOutput
{
    std::vector<CandidateGeneratedFile> files;
    std::string manifest_json, map_name, mod_id;
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    std::size_t effects{};
    bool providers_ready{}, scripts_ready{};
};
using CandidatePrecacheCallback =
    std::function<bool(const Document &, std::string_view, CandidatePrecacheOutput &, std::string &)>;
struct CandidateAssetIsolationOutput
{
    Document runtime_document;
    // Entities compiled under another class than authored (id to compiled class).
    std::map<ObjectId, std::string> reclassed;
    // Models the map's scene scripts must name by their packed name (normalized original name to packed name).
    std::map<std::string, std::string> script_models;
    std::vector<CompileMaterial> material_dimensions;
    // Surface types of names that keep their original material (tool surfaces, unpackable materials): not packaged.
    std::vector<CompileMaterial> surface_only_materials;
    std::vector<StaticPropModelBounds> static_prop_models;
    std::vector<ModelLighting> model_lighting; // every model an entity of runtime_document names
    std::vector<CompileModelSurface> model_surfaces; // shape and colour of the static prop models, by packed name
    std::vector<CandidateGeneratedFile> files;
    std::string manifest_json;
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    // Author-facing problems tied to objects (shown with the build issues, selectable).
    std::vector<CompileDiagnostic> diagnostics;
    // Models and materials that keep their name because no installed package provides them.
    std::vector<UnpackedAsset> unpacked;
    std::size_t assets{};
    // Generated two-layer terrain blend materials in the private package (CompileOptions::terrain_blend_providers).
    std::vector<CompileTerrainBlendProvider> terrain_blend_providers;
    // Input set by the caller: the world path can bind the blend input (COLOR.a on native32 baked vertices).
    // When false no blend material is generated, so the private package and its runtime references only name
    // materials the BSP texture data uses.
    bool bind_terrain_blends = true;
    // Input set by the caller: static props that must stay static props (the sky cell's members).
    std::set<ObjectId> keep_static;
    // Input set by the caller: projection boxes by cubemap sample row, written into the packed shaders.
    std::vector<CubemapProjection> cubemap_projections;
    // Models of the map's scripts that the game alone does not load on this map (script_models_to_carry). Set by the
    // isolation itself before it asks for kept assets.
    std::set<std::string> carried_models;
    std::size_t projected_shaders{}; // packed shader programs that follow them
    // Where the time of the stage went, in order; the stage report lists it.
    std::vector<PhaseTiming> phases;
};
using CandidateAssetIsolationCallback = std::function<bool(
    const Document &, std::string_view, CandidateAssetIsolationOutput &, std::string &, const std::atomic_bool *)>;
struct CandidateNavmeshOutput
{
    std::vector<CandidateGeneratedFile> files;
    std::string manifest_json, backend;
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    std::size_t hulls{}, tiles{}, polygons{}, islands{};
    ParallelStats parallel;
};
using CandidateNavmeshCallback = std::function<bool(const CompileResult &, std::string_view, CandidateNavmeshOutput &,
                                                    std::string &, const std::atomic_bool *)>;
struct CandidateAiGraphOutput
{
    std::vector<std::uint8_t> bytes;
    std::string manifest_json, profile;
    std::vector<std::string> warnings;
    std::size_t nodes{}, hints{};
    std::uint32_t map_files_crc{}, navmesh_crc{};
    std::size_t links{}, traverses{};
};
using CandidateAiGraphCallback =
    std::function<bool(const Document &source, const Document &runtime, const Container &,
                       std::span<const EntitySidecar>, const CandidateNavmeshOutput &, std::string_view map_name,
                       CandidateAiGraphOutput &, std::string &, const std::atomic_bool *)>;
// Native entity stream assembly, BSP body first then descriptor-order partition
// bodies. Headers/trailing NULs are removed; no separators or terminal NUL added.
// Refuses missing/duplicate/unlisted sidecars, embedded NULs and >16MiB text.
bool assemble_candidate_ai_graph_entities(const Container &, std::span<const EntitySidecar>, std::string &output,
                                          std::string &error);
// Independent graph/NavMesh readback and native entity-CRC binding. Admits the
// measured manual stand/crouch/vantage profile only; never repairs byte streams.
bool validate_candidate_ai_graph(const Container &, std::span<const EntitySidecar>, const CandidateNavmeshOutput &,
                                 std::string_view, const CandidateAiGraphOutput &, std::string &error,
                                 const std::atomic_bool *cancel = nullptr);
CandidateAiGraphCallback make_candidate_ai_graph_callback();
void test_map_ai_graph_candidate();
struct CandidateBakedLightingOutput
{
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    std::size_t samples{}, shadow_rays{}, shadowed_rays{}, pages{};
    ParallelStats parallel;
    // The lumps are the kept bake of the same inputs (BakedLightingOptions::cache): nothing was baked again.
    bool reused{};
    // The light the world's surfaces send on. The scene of later bakes on the same map (probes, brush entities) carries
    // it as its surface_light.
    std::shared_ptr<const SurfaceLight> surface_light;
    // Finalize after sprp serialization so indices follow the actual dictionary.
    std::function<bool(const CompileResult &, const StaticPropDictionary &, Container &, std::size_t &, std::string &,
                       const std::atomic_bool *)>
        bake_probes;
    // What bake_probes has to tell the user of how it traced (why the GPU did less than it could); filled by its call.
    std::shared_ptr<std::vector<std::string>> probe_notes;
    // Where the time of the bake went, and that of bake_probes, which its call fills.
    std::vector<PhaseTiming> phases;
    std::shared_ptr<std::vector<PhaseTiming>> probe_phases;
};
using CandidateBakedLightingCallback =
    std::function<bool(const CompileResult &, Container &, GeometryInfo &, CandidateBakedLightingOutput &,
                       std::string &, const std::atomic_bool *)>;
// Explicit bindings take precedence over generated probes and the neutral fallback.
using CandidateStaticPropLightingCallback =
    std::function<bool(const StaticPropDictionary &, Container &, std::string &, const std::atomic_bool *)>;
// Stable SDK-compatible identifier, independent of the chosen folder name.
std::string default_map_mod_id(std::string_view map_name);
struct CandidateJobResult
{
    bool published{}, engine_ready{}, full_physics_parity{};
    std::filesystem::path output_dir, retained_staging;
    std::string stage, profile, receipt_json;
    std::vector<std::string> warnings;
    std::vector<CandidateArtifact> files;
    // Retain source object identity; frontend may select only at this build's
    // unchanged source revision, never reinterpret IDs from a later document.
    std::vector<CompileDiagnostic> diagnostics;
    std::size_t triangles{}, meshes{};
    std::size_t static_prop_instances{};
    bool static_prop_lighting_ready{};
    std::size_t water_volumes{};
    bool water_collision_ready{}, water_spatial_ready{}, water_render_ready{};
    std::size_t decal_triangles{}, decal_meshes{};
    bool decal_render_ready{};
    std::size_t particle_effects{};
    bool particle_providers_ready{}, particle_precache_ready{};
    // Entities compiled under another class than authored (id to compiled class).
    std::map<ObjectId, std::string> reclassed;
    std::set<ObjectId> scripted; // entities no entity file can hold: the map's server script creates them
    std::vector<OutsideAsset> outside_assets; // what the map names and only other mods, or nothing, can give it
    std::size_t isolated_assets{}, navmesh_hulls{}, navmesh_tiles{}, navmesh_polygons{}, navmesh_islands{};
    bool baked_lighting{};
    bool lighting_reused{}; // BakedLighting took the kept bake of the same inputs instead of baking again
    std::size_t lighting_samples{}, lighting_shadow_rays{}, lighting_shadowed_rays{}, lighting_pages{};
    std::size_t lighting_probes{};
    std::string navmesh_backend;
    bool ai_graph_ready{};
    std::size_t ai_graph_nodes{}, ai_graph_hints{}, ai_graph_links{}, ai_graph_traverses{};
    std::string ai_graph_profile;
    std::uint32_t ai_graph_map_files_crc{}, ai_graph_navmesh_crc{};
    ParallelStats lighting_parallel, navmesh_parallel;
    ParallelStats parallel;
    std::string preview_backend;
    // Frozen before file staging so the on-disk and returned receipts agree.
    // Durations exclude staging writes, CRC verification and publication.
    std::vector<std::pair<std::string, double>> stage_timings;
    // Stages that ran on a worker beside the main stage chain: own wall time.
    // The same-named stage_timings entry is the critical-path wait at its join.
    // A name with no stage of its own is side work that another stage joins.
    std::vector<std::pair<std::string, double>> concurrent_stage_timings;
    // Parallel staged-file writes and CRC, before the receipt itself is written.
    double staging_write_ms{};
    // The measured parts of the stages that report them: stage name, then its phases in order.
    std::vector<std::pair<std::string, std::vector<PhaseTiming>>> stage_phases;
};
struct CandidateJobOptions
{
    unsigned workers{};
    std::size_t parallel_memory_budget{map_memory_budget(0)}; // RAM available when the job options are made
    const std::atomic_bool *cancel{};
    // Where this map's names of animation events are kept for its next build (baked_cache::folder_of); empty: nowhere.
    std::filesystem::path keep;
    // Optional frontend accelerator. Headless compiler stays independent of D3D.
    // Must stage its output and refuse on cancellation; this is preview only.
    std::function<bool(CompileResult &, std::string &backend, std::string &error)> preview_lighting;
    // Provider inspection/script generation is a frontend service. Compiler
    // core does not link package readers or copy source RPaks implicitly.
    CandidatePrecacheCallback particle_precache;
    CandidateAssetIsolationCallback asset_isolation;
    CandidateNavmeshCallback navmesh;
    CandidateAiGraphCallback ai_graph;
    CandidateBakedLightingCallback baked_lighting;
    CandidateStaticPropLightingCallback static_prop_lighting;
    // The map cubemap texture (rsr/map_cubemap_vtf.hpp), staged as mod/materials/maps/<map>/cubemaps.hdr.vtf for
    // the mod packager's map VPK. Its frames are the lump 42 samples baked lighting writes, in the same order, so
    // it requires baked lighting and must be set together with BakedLightingOptions::cube_samples.
    // runtime_cubemap_bake_ambient rewrites its per-cube ambient table from the baked light probes (a capture of
    // this build); a supplied VTF keeps its own table.
    std::vector<std::uint8_t> runtime_cubemap_vtf;
    bool runtime_cubemap_bake_ambient{};
    // The same lump 42 rows as BakedLightingOptions::cube_samples (16 bytes each). They tell which cube of the texture
    // an env_cubemap is, so its projection box reaches the right one. Set together with runtime_cubemap_vtf.
    std::vector<std::uint8_t> runtime_cubemap_samples;
    bool s3_gameplay{};
    // Called on the job thread as each stage starts, with the stages started so far and the stage name (a literal).
    std::function<void(std::size_t started, const char *name)> on_stage;
    // Explicitly certified opaque world objects only. Empty disables occluders.
    std::vector<ObjectId> occluder_objects;
};
// True when the folder holds an earlier build of this map (its receipt names it).
bool previous_build(const std::filesystem::path &folder, std::string_view map_name);
// After a build is published: removes the earlier numbered builds of the same map beside it and the staging an
// interrupted build left there. A folder that holds `open_file`, or any file the build did not write, is kept.
void remove_superseded_builds(const std::filesystem::path &published, std::string_view map_name,
                              const std::filesystem::path &open_file, std::vector<std::string> &warnings);
// Original offline experimental candidate job. Parent directory must exist;
// an earlier build of the same map in the output directory is replaced, anything
// else there is left alone and fails the job. Failed owned staging
// directories remain for diagnosis. No game installation or execution occurs.
bool compile_candidate(const Document &document, const std::filesystem::path &fresh_output_dir,
                       std::string_view mp_name, CandidateJobResult &result, std::string &error,
                       CandidateJobOptions options = {});
}
