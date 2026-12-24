// What a soldier's body goes through: blasts and stuns that disorient him, what kind of damage he took and where, and
// how often he looks for his dead. All of it is rows of knowledge.json. Engine-free.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"
#include "settings_section.hpp"

namespace npci
{
enum class ShakeCause
{
    ordnance, // something that was thrown, by the purpose or the kind the thrower's side gave it
    danger,   // a zone of the world module, by its kind
    hurt      // damage to the soldier himself, by its row of damage_kinds
};

enum class ShakeReach
{
    all,  // walls do not help
    line, // nothing solid in between
    eyes  // and he looks that way
};

struct ShakeRow
{
    std::string id;
    ShakeCause from = ShakeCause::danger;
    std::string kind;
    double radius = 0; // 0: that of the danger
    double after = 0;  // seconds from the event to the effect
    double seconds = 0;
    double strength = 0; // in the middle, falls to 0 at the radius
    ShakeReach reach = ShakeReach::all;
    std::string observed; // row of observations a squad notes for an opponent it sees in there, empty for none
};

struct DisorientationSettings
{
    double memory_blur = 0; // units a place he perceives is off at full strength
    std::vector<ShakeRow> rows;
};

struct DamageKindRow
{
    std::string id;
    std::vector<std::string> types; // names of damage_type in bindings.json
    std::vector<std::string> flags; // names of damage_flag in bindings.json
    std::string stimulus;           // row of alert.json, empty for none
    double strength = 1;
    // Set by the glue from the names.
    std::int64_t type_bits = 0;
    std::int64_t flag_bits = 0;
};

struct DamageKindSettings
{
    std::string replaces; // stimulus of alert.json the game's own conditions raise when no hit can be read
    std::vector<DamageKindRow> rows;
};

struct BodyPart
{
    std::string id;
    std::vector<int> groups; // hit group numbers of the game
};

struct DiscoverySettings
{
    double interval = 1; // seconds between 2 looks for the dead
    double range = 0;    // units
};

void read_disorientation_settings(const Json* object, DisorientationSettings& out, SettingsReport& report);
void read_damage_kind_settings(const Json* object, DamageKindSettings& out, SettingsReport& report);
void read_body_parts(const Json* list, std::vector<BodyPart>& out, SettingsReport& report);
void read_discovery_settings(const Json* object, DiscoverySettings& out, SettingsReport& report);

// Turns the names into bits. Returns 1 line for each name `value` does not know; the row goes on without it.
std::vector<std::string> bind_damage_kinds(
    DamageKindSettings& settings,
    const std::function<bool(const std::string& group, const std::string& name, std::int64_t& out)>& value);

// The first row that fits. A row without names fits everything. Null when none does.
const DamageKindRow* damage_kind(const DamageKindSettings& settings, std::int64_t type, std::int64_t flags);
// Empty when no row has the group.
std::string_view body_part(const std::vector<BodyPart>& parts, int group);
} // namespace npci
