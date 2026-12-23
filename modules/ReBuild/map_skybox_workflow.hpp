// ReBuild Skybox workflow state: 3D-skybox content found from the map's own data
// (saved sky region, BSP sky cells, or the region connected to the sky_camera).
#pragma once
#include <array>
#include "modules/ReBuild/map_skybox.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
namespace rsr::map
{
enum class SkyContentSource
{
    None,
    Region,
    Cells,
    Connected
};
struct SkyPresetProp
{
    std::string model, offset, angles, modelscale;
};
struct SkyPreset
{
    std::string name, source, description;
    std::vector<std::pair<std::string, std::string>> sky_camera, light_environment;
    std::vector<SkyPresetProp> sky_props;
    // Read from an installed game map (map_sky_presets.hpp), never saved to skybox.json.
    std::string game;
    bool generated{};
    // Read from an installed game map: per-axis median world origin of its player spawns (the first class kind
    // present of player_start, human_spawn, spawn_point), where players see the sky from; spawns false: none
    // (the view stays at the camera).
    bool spawns{};
    std::array<double, 3> spawn_origin{};
};
struct SkyboxWorkflow
{
    // Detection cache, keyed on the document revision, prop set and BSP source.
    std::uint64_t revision{~std::uint64_t{0}}, prop_serial{~std::uint64_t{0}};
    std::filesystem::path cells_path;
    bool cells_read{};
    std::size_t bsp_cells{}, bsp_sky_cells{}, bsp_sky_meshes{};
    std::uint64_t sprp_row_base{};
    std::vector<std::uint32_t> sky_ordinals;
    std::string cells_note;
    ObjectId camera{};
    std::size_t cameras{};
    Vec3 origin{};
    std::uint32_t scale{};
    std::vector<ObjectId> members;
    SkyContentSource source{};
    Vec3 low{}, high{};
    bool has_bounds{};
    bool isolated{}, place_in_sky{};
    float world_scale{1};
    std::vector<ObjectId> hidden_before;
    // Presets: modules/ReBuild/res/rebuild/presets/skybox.json (data only).
    bool presets_loaded{};
    std::uint64_t generated_revision{};
    std::vector<SkyPreset> presets;
    int preset{-1};
    std::string capture_name, status;
};
}
