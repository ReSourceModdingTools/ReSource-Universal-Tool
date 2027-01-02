#pragma once
// Collision contents of the editor's tool surfaces, as the game's own maps store them
// (profiles/rebuild/tool-surface-contents.json).
#include <cstdint>
#include <string>
#include <string_view>

namespace rsr::map
{
constexpr std::uint32_t contents_solid = 0x1u, contents_player_clip = 0x10000u, contents_monster_clip = 0x20000u;
struct ToolContents
{
    std::uint32_t contents{};
    bool surface_from_below{}; // takes the surface type of the drawn geometry it covers
};
// Null for every material that collides as a solid.
const ToolContents *tool_contents(std::string_view material);
// What a tool surface does in a compiled map and how it is used, in plain words. Empty when the profile says nothing.
const std::string &tool_about(std::string_view material);
struct StairRules
{
    std::string ramp_material; // empty when the profile is missing or its material is not a clip
    double step_height{};
};
const StairRules &stair_rules();
// The sky surface that closes every compiled world at the engine's coordinate limit, so that no trace leaves it.
struct WorldShell
{
    std::string material; // empty when the profile is missing or incomplete
    std::uint32_t contents{};
    std::uint16_t surface_flags{};
    std::uint8_t surface_id{};
    double coordinate_limit{};
};
const WorldShell &world_shell();
}
