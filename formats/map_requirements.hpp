#pragma once
// What a player needs beside the map's own mod: plugins, other mods, models and materials the map does not carry, and
// settings. Everything is read from the map and the installed game by the rules of foundation/profiles/rebuild/map-requirements.json.
#include "formats/map_document.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <span>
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
// A name the finished map uses that neither its own packages nor the game by itself deliver on this map.
struct OutsideAsset
{
    std::string type, name;             // type: the asset type of its package, aisettings-like folder name, or sound
    std::vector<std::string> used_in;   // script files, and entities as class and key
    std::vector<std::string> mods;      // titles of the enabled mods that deliver it here; empty: none does
    std::string package;                // without a mod: the installed package that holds it but is not loaded here
    ObjectId object{};                  // first entity that names it, 0 for a script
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
    std::string unknown; // the AI settings or class that neither the game nor a mod it has on knows
};
using NpcModelLookup = std::function<NpcModelUse(const Entity &)>;
// Reads the installed game's AI settings and asset index, waiting for both to load. With a map, what mods load for that
// map counts as loaded.
NpcModelLookup installed_npc_models(const std::atomic_bool *cancel = nullptr, std::string map = {});
// Where a model named by a script comes from; empty when nothing can be said (no asset index).
using ModelSourceLookup = std::function<std::optional<NpcAssetSource>(const std::string &model)>;
ModelSourceLookup installed_model_sources(const std::atomic_bool *cancel = nullptr, std::string map = {});
// The models of the map's scripts (normalized) that are installed, but that the game alone does not load on this map:
// they come from a mod or from a package of another level, so the map packs them.
std::set<std::string> script_models_to_carry(const Document &, const ModelSourceLookup &);
// Everything the finished map names, in its entities and scripts, and has to get from somewhere else: from a mod, or from
// a package that this map does not load. packed: source and packed names of the map's own assets. Names that no installed
// package, text file or sound bank holds are listed only when they say what they are (a model).
std::vector<OutsideAsset> collect_outside_assets(const Document &, const std::vector<map_scripts::File> &scripts,
                                                 const std::set<std::string> &packed, std::string_view map,
                                                 const ModelSourceLookup &, std::vector<std::string> &problems,
                                                 const std::atomic_bool *cancel = nullptr);
std::string outside_assets_json(const std::vector<OutsideAsset> &);
struct MapRequirements
{
    std::vector<MapRequirement> needs;                       // rule order
    std::vector<std::pair<ObjectId, std::string>> problems; // models that are installed but never loaded here
};
MapRequirements collect_map_requirements(const Document &, const std::vector<UnpackedAsset> &unpacked,
                                         const NpcModelLookup &, const ModelSourceLookup & = {},
                                         const std::vector<OutsideAsset> &outside = {},
                                         const std::set<std::string> &packed = {});
// The text of the in-game label, 1 line. Empty when the map needs nothing beyond the basic rules or its label is off.
std::string map_requirements_label(const Document &, const MapRequirements &);
// The label at the player start for the text stored on worldspawn (map_scripts::requirements_key); empty without a text,
// a spawn or a label style.
std::optional<Entity> map_requirements_entity(const Document &);
// How many different models the installed game can hold on 1 map, as its own programs say, and how many it needs itself
// (foundation/profiles/rebuild/model-slots.json).
struct ModelSlots
{
    std::size_t limit{}, game{};
    bool read{}; // from the game; false: no program of this folder says it
};
ModelSlots installed_model_slots(const std::filesystem::path &game);
// The different models that the finished map makes the game hold: 1 for each of its brush models without the world, and
// each model its entities and scripts name.
std::size_t count_map_models(std::size_t brush_models, std::span<const std::string_view> texts);
// What to say when a map needs more models than the game has room for; empty when they fit.
std::string model_slots_problem(std::size_t map_models, const ModelSlots &);
// The signals and flags in every animation the map can play: the sequences of its models, of its NPCs' models and of the
// models, rigs and sequences its scripts name, as the installed packages hold them. problems: what could not be read.
// keep: the folder the names are kept in for the next build (baked_cache::folder_of), empty for none.
std::set<map_scripts::EventName> collect_event_names(const Document &, const std::vector<map_scripts::File> &scripts,
                                                     const NpcModelLookup &, std::vector<std::string> &problems,
                                                     const std::atomic_bool *cancel = nullptr,
                                                     const std::filesystem::path &keep = {});
void test_map_requirements();
}
