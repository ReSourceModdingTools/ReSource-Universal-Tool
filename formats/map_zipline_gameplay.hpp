#pragma once
#include "formats/map_document.hpp"

namespace rsr::map
{
enum class GameplayKind
{
    JumpPad,
    Rope,
    Bin,
    PlainDoor,
    Door,
    DoubleDoor,
    VaultPanel,
    VaultDoor,
    VaultRight,
    Lift,
    VaultSet,
    ModelDoor,
    SlidingDoor,
    VerticalDoor,
    LabDoor,
    LabPanel,
    VaultKey,
    SupportBin,
    Music,
    HoverTank
};
// A part a preset adds to its harvested assembly (foundation/profiles/rebuild/assemblies.json).
struct GameplayPart
{
    std::vector<std::pair<std::string, std::string>> properties; // classname and script_name included
    Vec3 offset{};                                               // in the seed's frame; z from the ground for ground parts
    bool ground{};                                               // stands at the placement point's height, not the seed's
    bool linked{};                                               // the seed links to it
    std::string property(std::string_view key) const
    {
        for (const auto &[k, v] : properties)
            if (k == key)
                return v;
        return {};
    }
};
// Set on the mover of a placed hover tank: the script_name of its zipline ground points.
inline constexpr const char *hover_tank_ground_key = "rut_hover_tank_ground";
// One row of foundation/profiles/rebuild/gameplay-presets.json. kind selects the
// placement behavior; classes, script names, models and properties are data.
struct GameplayPreset
{
    GameplayKind kind;
    const char *label;
    const char *classname;
    const char *script;
    const char *model;
    const char *note;
    const char *editorclass{""};
    const char *name_prefix{""};
    std::vector<std::string> alt_classnames;
    std::vector<std::pair<std::string, std::string>> properties;
    double pivot_offset{};
    double yaw_offsets[2]{};
    Vec3 panel_offset{};
    double door_radius_sqr{};
    bool fallback{};
    double lift{};                                  // height of a rope's ends or an assembly's seed above the placement point
    std::vector<GameplayPart> parts;                // added to the assembly
    const char *script_file{""}, *script_function{""}; // shipped function the generated map script copies
};
std::span<const GameplayPreset> zipline_gameplay_presets();
const GameplayPreset *identify_zipline_gameplay(const Entity &);
struct ZiplineGameplayState
{
    GameplayKind kind{GameplayKind::JumpPad};
    Vec3 origin{}, end{256, 0, 0}, angles{};
    std::array<char, 512> model{};
    std::string status;
    bool guide{}, dynamic_vault{}, custom_vault_model{};
    std::string edit_key;
    ObjectId edit_id{};
    std::uint64_t edit_revision{};
    std::array<char, 4097> edit_value{};
    std::uint64_t revision{~std::uint64_t{0}};
    std::vector<std::pair<ObjectId, std::string>> rows;
};
// platform/scripts/vscripts/mp/sh_space_elevator.gnut, SPACEELEVATOR_TUNING_*
inline constexpr double lift_guide_radius = 70, lift_guide_height = 1200;
bool place_zipline_gameplay(Editor &, const ZiplineGameplayState &, std::string &);
struct RopeLine
{
    ObjectId start, end;
    std::vector<Vec3> path; // as the rope hangs, both ends included
};
std::vector<RopeLine> zipline_rope_lines(const Document &);
// Entities zipline_rope_lines reads (the rope preset's classes).
bool zipline_rope_entity(const Entity &);
void test_zipline_gameplay();
}
