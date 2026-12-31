#pragma once
// What Properties shows for an object and in which order, without drawing anything. Labels, help and controls come from
// profiles/rebuild/entity-key-labels.json, the order from profiles/rebuild/entity-key-use.json (how the maps of the game
// use each key), types and defaults from the entity schema.
#include "formats/map_document.hpp"
#include "foundation/rb_entity_schema_s3.hpp"

#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::map::property_sheet
{
enum class Control
{
    Text,
    Toggle,
    Number,
    Whole,
    Vector,
    Colour,      // R G B or R G B A, 0 to 255
    ColourLight, // R G B and a brightness
    Choice,
    Bits
};
struct Choice
{
    std::string value, label;
};
struct KeyInfo
{
    std::string key, label, help, unit;
    std::optional<std::string> fallback; // what the game uses when the key is not set
    S3FieldType type{S3FieldType::Unknown};
    Control control{Control::Text};
    std::vector<Choice> choices;
    std::vector<std::pair<unsigned, std::string>> bits; // bit number and meaning
    double used{}, varies{};                            // % of the objects of this class in the maps of the game
    int first{-1};                                      // position in "order" of the profile, -1 when not listed
    bool known{};                                       // the class takes this key
    bool machine{};                                     // written by tools
    bool shortcut{};                                    // the schema names it as an editor key of this class
    bool offered{};                                     // shown when it is not set
};
// Cached until the entity schema changes. For the editing thread.
std::shared_ptr<const KeyInfo> key_info(std::string_view classname, std::string_view key);
// "fogdistoffset" as written, "_inner_cone" as "Inner cone", "maxHealth" as "Max health".
std::string words(std::string_view key);
// Every key the class takes, in display order.
std::vector<std::shared_ptr<const KeyInfo>> class_keys(std::string_view classname);

// Where the 1 row of a property is.
enum class Place
{
    Header,      // what the object is, name, model, position, rotation, scale
    List,        // the editable list
    Form,        // a form of this class shows it
    Connections, // inputs and outputs
    Data         // what RUT stores with the object
};
constexpr std::size_t unset = ~std::size_t{};
struct Row
{
    std::size_t index{unset}; // in Entity::properties, unset for a key that is offered
    std::string key;
    Place place{Place::List};
};
// A studio model drawn at the entity origin (not an inline brush model "*N").
bool model_entity(const Entity &);
// The compiled map keeps a uniform model scale for this class.
bool scale_kept(std::string_view classname);
// Keys that a form of Properties shows for this entity: its script, its arrival, its colours.
std::set<std::string, std::less<>> form_keys(const Document &, const Entity &);
// Every property of the entity exactly once, and the offered keys that are not set. In display order.
std::vector<Row> rows(const Entity &, const std::set<std::string, std::less<>> &forms = {});
// List keys that all of the entities have or take, in display order of the first.
std::vector<std::string> shared_keys(std::span<const Entity *const>);
// The value all of them have; nothing when they differ.
std::optional<std::string> shared_value(std::span<const Entity *const>, std::string_view key);
// Whether the control can show this text without losing any of it.
bool fits(const KeyInfo &, std::string_view value);
// Numbers of a value separated by blanks; empty when any part is not a finite number.
std::vector<double> numbers(std::string_view value);
// Shortest text that reads back as the same number.
std::string number_text(double);
// Rounded for display to at most `digits` decimals, without zeros at the end.
std::string rounded(double, int digits = 2);
// Problems in the 2 profiles; empty when they are good.
std::vector<std::string> profile_problems();
} // namespace rsr::map::property_sheet
namespace rsr::map
{
void test_map_property_sheet();
}
