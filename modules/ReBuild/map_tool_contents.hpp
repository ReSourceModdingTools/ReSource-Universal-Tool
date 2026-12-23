#pragma once
// Collision contents of the editor's tool surfaces, as the game's own maps store them
// (profiles/rebuild/tool-surface-contents.json).
#include <cstdint>
#include <string>
#include <string_view>

namespace rsr::map
{
constexpr std::uint32_t contents_player_clip = 0x10000u, contents_monster_clip = 0x20000u;
struct ToolContents
{
    std::uint32_t contents{};
    bool surface_from_below{}; // takes the surface type of the drawn geometry it covers
};
// Null for every material that collides as a solid.
const ToolContents *tool_contents(std::string_view material);
struct StairRules
{
    std::string ramp_material; // empty when the profile is missing or its material is not a clip
    double step_height{};
};
const StairRules &stair_rules();
}
