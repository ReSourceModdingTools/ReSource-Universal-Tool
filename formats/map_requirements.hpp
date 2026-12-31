#pragma once
// What a player needs beside the map's own mod: plugins, other mods, models and materials the map does not carry, and
// settings. Everything is read from the map and the installed game by the rules of foundation/profiles/rebuild/map-requirements.json.
#include "formats/map_document.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>
namespace rsr::map
{
// An asset the map names but does not carry in its private package.
struct UnpackedAsset
{
    std::string type, name; // type: model or material
    ObjectId first{};
    std::size_t uses{};
};
struct MapRequirement
{
    std::string id, need, affects;
    ObjectId object{}; // first part it affects, 0 for the whole map
    bool basic{};      // true for every map
};
// Where the model of an NPC comes from; empty model: the entity makes no NPC.
struct NpcModelUse
{
    std::string model;
    NpcAssetSource source;
};
using NpcModelLookup = std::function<NpcModelUse(const Entity &)>;
// Reads the installed game's AI settings and asset index, waiting for both to load. With a map, what mods load for that
// map counts as loaded.
NpcModelLookup installed_npc_models(const std::atomic_bool *cancel = nullptr, std::string map = {});
// Where a model named by a script comes from; empty when nothing can be said (no asset index).
using ModelSourceLookup = std::function<std::optional<NpcAssetSource>(const std::string &model)>;
ModelSourceLookup installed_model_sources(const std::atomic_bool *cancel = nullptr, std::string map = {});
struct MapRequirements
{
    std::vector<MapRequirement> needs;                       // rule order
    std::vector<std::pair<ObjectId, std::string>> problems; // models that are installed but never loaded here
};
MapRequirements collect_map_requirements(const Document &, const std::vector<UnpackedAsset> &unpacked,
                                         const NpcModelLookup &, const ModelSourceLookup & = {});
// The text of the in-game label, 1 line. Empty when the map needs nothing beyond the basic rules or its label is off.
std::string map_requirements_label(const Document &, const MapRequirements &);
// The label at the player start for the text stored on worldspawn (map_scripts::requirements_key); empty without a text,
// a spawn or a label style.
std::optional<Entity> map_requirements_entity(const Document &);
// The signals and flags in every animation the map can play: the sequences of its models, of its NPCs' models and of the
// models, rigs and sequences its scripts name, as the installed packages hold them. problems: what could not be read.
// keep: the folder the names are kept in for the next build (baked_cache::folder_of), empty for none.
std::set<map_scripts::EventName> collect_event_names(const Document &, const std::vector<map_scripts::File> &scripts,
                                                     const NpcModelLookup &, std::vector<std::string> &problems,
                                                     const std::atomic_bool *cancel = nullptr,
                                                     const std::filesystem::path &keep = {});
void test_map_requirements();
}
