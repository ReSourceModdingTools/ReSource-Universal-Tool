#pragma once
#include "formats/map_bsp_job.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_baked_lighting.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>
namespace rsr
{
struct MapCompileCompletion
{
    map::bsp::CandidateJobResult result;
    std::filesystem::path source_map_path, source_project_path;
    std::string source_project_fingerprint, error;
    std::uint64_t source_revision{};
};
// Call on the main thread. The context is copied only when Build is clicked.
void set_map_compile_project_path(std::string path, std::string fingerprint = {});
std::vector<MapCompileCompletion> take_map_compile_completions();
using MapLightingPreviewCallback =
    std::function<bool(map::CompileResult &, const std::atomic_bool *cancel, std::string &backend, std::string &error)>;
// Register only a real, available preview accelerator. The callback must own
// its worker-safe resources; no borrowed editor/device-context references.
void set_map_compile_lighting_preview(MapLightingPreviewCallback callback, std::string device_label = {});
// env_cubemap capture: one DX10 cube-array DDS whose layer i is points[i].
// Called synchronously on the main thread when a build with baked lighting
// starts, so it may use the editor's renderer and device context.
using MapCubemapCaptureCallback =
    std::function<bool(std::span<const map::Vec3> points, std::vector<std::uint8_t> &dds, std::string &error)>;
void set_map_compile_cubemap_capture(MapCubemapCaptureCallback callback);
void set_map_compile_particle_precache(map::bsp::CandidatePrecacheCallback callback, std::string provider_label = {});
void set_map_compile_asset_isolation(map::bsp::CandidateAssetIsolationCallback callback,
                                     std::string provider_label = {});
void draw_map_build_messages();
bool map_compile_running();
bool cancel_map_compile();
// Enables cover-graph baking for the next explicit build, including the
// required Large NavMesh. Does not launch a build or change the current job.
void set_map_compile_ai_graph_enabled(bool enabled);
// Build tool settings. The Build and NavMesh tool panels edit these directly; defaults come
// from the compiler, lighting and navigation option types.
struct MapBuildSettings
{
    std::string name;             // mp_ map name; empty uses the open map's file name
    std::filesystem::path output; // folder the map folder is made in; empty uses the open map's folder
    bool make_mod{};              // also package a game mod next to the map
    // Retail S3 maps ship baked lightmaps, world lights and captured cubemaps; world, water and
    // prop shaders read them, so a game build bakes unless the user picks Unlit.
    bool bake_lighting = true;
    double luxel_size = map::BakedLightingOptions{}.luxel_size, ambient = map::BakedLightingOptions{}.ambient;
    // Empty: every env_cubemap marker is captured. Else a Season 3 lump 42 samples file and the cubemaps.hdr.vtf
    // whose frames it indexes; both are needed.
    std::filesystem::path cube_samples, cube_vtf;
    bool isolate_assets = true, gpu_preview{};
    unsigned workers = map::bsp::CandidateJobOptions{}.workers;
    int scratch_mib = int(map::bsp::CandidateJobOptions{}.parallel_memory_budget >> 20);
    bool navmesh{}, nav_gpu{}, ai_graph{}, discover_jumps{};
    std::uint32_t nav_hulls = map::NavMeshOptions{}.hull_mask;
    int nav_memory_mib = int(map::NavMeshOptions{}.memory_budget_bytes >> 20);
    float nav_slope = map::NavMeshOptions{}.max_slope_degrees;
    unsigned jump_type{}, drop_type{};
};
// Live test: build a mod, install it into <game_root>/mods, launch the game on the map.
struct MapLiveTestSettings
{
    std::filesystem::path game_root; // folder that owns mods/; empty uses the default install
    std::filesystem::path mods_folder; // where the mod is installed; empty uses <game>/mods
    std::string executable = "r5apex.exe";
    std::string launch_arguments = "+map {map}"; // {map} is the built map name
};
struct MapLiveTestStatus
{
    bool busy{}, has_result{}, succeeded{};
    float progress = -1; // 0..1 of the current step; below 0 while unknown
    int step{}, steps{};  // current step of build, mod, install and start
    std::string message, stage;
};
MapLiveTestSettings &map_live_test_settings();
// The folder a build of this map goes into, and the mod made from it; empty when there is none to use.
std::filesystem::path map_build_parent(const std::filesystem::path &source_map_path);
// The game folder (holds the program) and the mods folder Test in game will use; empty when none is known.
std::filesystem::path map_live_game_folder(const MapLiveTestSettings &settings);
std::filesystem::path map_live_mods_folder(const MapLiveTestSettings &settings);
MapLiveTestStatus map_live_test_status();
void start_map_live_test(const std::filesystem::path &source_map_path);
struct MapBuildStatus
{
    bool busy{}, cancelling{}, has_result{}, succeeded{};
    float progress = -1; // 0..1; below 0 while the stage count is unknown
    double seconds{};
    std::string message; // 1 line
    std::string stage;   // current job stage reported by the build or mod job
    int step{}, steps{}; // map build, then the mod when one is made
    std::filesystem::path output;
};
MapBuildSettings &map_build_settings();
MapBuildStatus map_build_status();
std::string map_build_default_name(const std::filesystem::path &source_map_path);
bool map_build_preview_available();
// Snapshots the open document and starts the build; problems land in the status message.
void start_map_build(const std::filesystem::path &source_map_path);
// Errors and warnings of the last build that point at the source map.
void draw_map_build_issues();
// Details of the last build and mod, drawn inside a collapsible log.
void draw_map_build_log();
// Opens the last build's output folder in the file browser.
void open_map_build_output();
// Walkable-area preview of the open map with the current NavMesh settings, without a build.
struct MapNavPreviewHull
{
    map::NavHullSpec spec;
    std::size_t polygons{}, islands{};
    map::NavMeshPolygons shape;
    std::vector<map::Vec3> cells; // AI battle locations
};
struct MapNavPreview
{
    bool busy{}, has_result{}, succeeded{};
    float progress{};
    std::string message;
    std::uint64_t source_revision{};
    std::shared_ptr<const std::vector<MapNavPreviewHull>> hulls;
};
void start_map_navmesh_preview();
void cancel_map_navmesh_preview();
MapNavPreview map_navmesh_preview();
void shutdown_map_compile_panel();
void test_map_compile_panel();
}
