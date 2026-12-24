#pragma once
#include "formats/map_document.hpp"
#include "formats/map_environment_lights.hpp"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
// What the viewport draws for an entity from its own keys (foundation/profiles/rebuild/entity-previews.json). The
// classes are found by the keys the installed game reads for them.
namespace rsr::map::entity_previews
{
struct Beam
{
    std::string texture_key, texture; // key that names the material, or the material the engine always uses
    std::string width_key, end_target_key, length_key;
    double width_default{}, width_limit{}, length_default{};
    double width(const Entity &) const;
    double length(const Entity &) const;
};
// How the editor marks an entity type (entity-previews.json type_colors). Null: the class belongs to none of them.
struct TypeStyle
{
    std::string label;
    Vec3 color;
    double fill{}; // opacity of a volume's faces
    std::string source;
    std::vector<std::string> kinds;
};
const TypeStyle *type_style(std::string_view classname);
// The style of a row's source ("audio"), or of a class kind ("zipline"), for lines that belong to no single class.
const TypeStyle *type_style_of(std::string_view source_or_kind);

// Null when the class is no beam with its own end.
const Beam *beam(std::string_view classname);

// The material a sprite model name loads, as <folder>/<name> in lower case without materials/ and extension. Empty when
// the game does not load the name as a sprite material.
std::string sprite_material(std::string_view model);
// Every sprite material the game loads for the entity: its model, the keys that name one, and those fixed in the game.
std::vector<std::string> sprite_materials(const Entity &);

bool light(std::string_view classname);
enum class LightState
{
    lit,
    dark, // no range or no color: the game shows no light either
    invalid
};
LightState read_light(const Entity &, environment_lights::Light &out);

bool wind(std::string_view classname);
struct Segment
{
    Vec3 from, to, color;
};
std::vector<Segment> wind_arrows(const Entity &);

// The middle of a beam of fixed length, so its reach shows without its material too. Empty for every other class.
std::vector<Segment> beam_guide(const Entity &);

// Shape of a rope from its start to its end entity, both included.
std::vector<Vec3> rope_path(const Entity &start, Vec3 end);

void test_entity_previews();
}
