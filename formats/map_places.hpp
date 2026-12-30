#pragma once
// Named places. The author draws a Location trigger and types a name; the game shows the name (and plays the sound) of
// the zone triggers whose rows are in the zone table given to MapZones_RegisterDataTable (sh_map_zones.nut). The build
// writes the zone trigger, its links and the table; the map's scripts register it. Data: "places" in triggers.json.
#include "formats/map_document.hpp"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace rsr::map
{
struct Place
{
    ObjectId entity{};
    std::string zone; // zone_name of the trigger, the key of its row
    std::string name; // what players read
    int tier{};
    bool operator==(const Place &) const = default;
};
struct PlacePlan
{
    std::vector<Place> places; // row order of the table when the build writes it
    bool own_table{};          // a script of the map registers a zone table, so the build writes none
};
using PlaceWarnings = std::vector<std::pair<ObjectId, std::string>>;
PlacePlan plan_places(const Document &, const std::vector<MapScript> &scripts, PlaceWarnings *warnings = nullptr);
// Turns the triggers of the plan into zone triggers, links the ones that touch and adds the point that gives a zone its
// tier. Returns false, with output untouched, when the document has none.
bool apply_places(const Document &, const PlacePlan &, Document &output);
// The path scripts give to GetDataTable, and the package that holds that table. Empty when the map needs none.
std::string place_table_name(const std::string &map);
std::vector<std::uint8_t> write_place_table_pak(const std::string &map, const PlacePlan &, std::uint64_t created);
void test_map_places();
}
