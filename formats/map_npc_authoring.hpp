#pragma once
#include "formats/map_document.hpp"
#include <filesystem>
#include <functional>
namespace rsr::map
{
enum class NpcPointReadiness
{
    PointDataExperimental,
    ManualCoverData,
    RequiresAiGraph
};
struct NpcPointProfile
{
    std::string_view classname, label, description, requirements;
    NpcPointReadiness readiness;
};
std::span<const NpcPointProfile> npc_point_catalog();
// Retail TF|2 settings grouped by inherited BaseClass. Target packages vary.
std::span<const std::string_view> npc_ai_settings(std::string_view classname);
const NpcPointProfile *find_npc_point_profile(std::string_view classname);
// True for a placeable NPC class (an entity schema factory built on the NPC base class).
bool npc_actor_class(std::string_view classname);
// Stage names of rb_npc_squad_cycle, each backed by a stage of the generated map script.
const std::vector<std::string> &npc_squad_stages();
struct NpcPointDraft
{
    std::string classname{"assault_assaultpoint"}, targetname{"assault_goal"}, script_name;
    Vec3 origin{}, angles{};
    double diversion_radius{64}, arrival_tolerance{16};
    bool face_angles{}, final_destination{};
    std::vector<std::pair<std::string, std::string>> fields;
};
std::span<const std::pair<std::string_view, std::string_view>> npc_point_fields(std::string_view classname);
// Starting field values for a new point at origin (foundation/profiles/rebuild/npc-points.json draft_defaults).
std::vector<std::pair<std::string, std::string>> npc_point_defaults(std::string_view classname, const Vec3 &origin);
// True when a new point of this class starts with a suggested unique targetname.
bool npc_point_named(std::string_view classname);
bool validate_npc_point_draft(const NpcPointDraft &, std::string &);
// Source authoring is independent of the graph bake and runtime spawn requirements.
bool npc_point_placement_readiness(const NpcPointDraft &, std::string &);
bool encode_npc_point(const NpcPointDraft &, ObjectId, Entity &, std::string &);
bool inspect_npc_point(const Document &, ObjectId, NpcPointDraft &, std::string &);
bool place_npc_point(Editor &, const NpcPointDraft &, std::uint64_t expected_revision, ObjectId &created,
                     std::string &);
bool edit_npc_point(Editor &, ObjectId, const NpcPointDraft &, std::uint64_t expected_revision, std::string &);
void test_map_npc_authoring();

// NPC data of the installed game (foundation/profiles/rebuild/npc-game-data.json says where and which keys): every AI settings
// file the game's aisettings index imports, keys inherited through BaseClass, and the engine hull table (HULL_*
// constants from the game's code constants, records read from the game executable, including the NavMesh each hull
// walks on).
struct NpcHullInfo
{
    std::string name;             // engine constant, e.g. HULL_HUMAN
    int id = -1;                  // constant value
    float radius = 0, height = 0; // world units: half width, full height
    int nav_hull = -1;            // NavHull index of the NavMesh this hull walks on; -1 when the record has none
};
struct NpcSettingsInfo
{
    std::string name, classname, model, hull; // settings file stem, BaseClass, DefaultModelName, HullType (resolved)
    int nav_hull = -1;
};
struct NpcGameData
{
    std::filesystem::path game;
    std::vector<NpcSettingsInfo> settings; // index order
    std::vector<NpcSettingsInfo> available; // npc_settings_with_mods: what the game can spawn with the mods it has on
    std::string mods;                       // the state of its mods when they were read
    std::vector<NpcHullInfo> hulls;
    std::string error; // plain words: why settings or hulls are missing
    // A settings key of a profile as the game files give it (own file, its includes, then BaseClass); empty when no
    // file sets it. Unset until the settings were read.
    std::function<std::string(std::string_view profile, std::string_view key)> value;
};
// Loaded off the UI thread for the current game folder; null until the first load finishes. Cheap every frame.
std::shared_ptr<const NpcGameData> npc_game_data();
// The model an NPC entity shows: DefaultModelName of its aisettings (else the settings named after its class, else
// the first settings built on the class), inherited through BaseClass. Empty while loading or when the game has none.
std::string npc_model(std::string_view classname, std::string_view aisettings = {});
// Every model the game's settings name for an NPC entity, best first: its aisettings, the settings named after its
// class, then every settings built on the class (BaseClass, through includes) in index order. A preview shows the first
// one an installed package holds (the game's own default may name a model the install does not ship).
std::vector<std::string> npc_models(std::string_view classname, std::string_view aisettings = {});
// The settings of the game, then those every enabled mod puts over them, so 1 name can come more than once: a mod's
// character is another variant beside the game's. Reads the files anew; not for the UI thread.
std::vector<NpcSettingsInfo> npc_settings_with_mods(const std::filesystem::path &game);
// Whether the chosen game, with the mods it has on, can spawn this NPC: it has the AI settings, or without a name of
// settings any for the class. Anything that is no NPC, and every NPC while the game is not read, counts as there.
bool npc_in_game(std::string_view classname, std::string_view aisettings = {});
// Models of a character in groups, best first: those of its aisettings, of the settings named after its class, and of
// every settings built on the class. A model is in the first group that has it.
std::vector<std::vector<std::string>> npc_role_models(const std::vector<NpcSettingsInfo> &, std::string_view classname,
                                                      std::string_view aisettings);
// Installed package that holds an asset of this exact name, from the shared asset index (resource-assets.cache
// beside the executable, the index every RUT module uses). Empty while the index loads or when no package has it.
std::filesystem::path npc_asset_package(std::string_view asset_name);
// True when the game has the asset loaded on every map: a package holding it is part of the engine's common set, or is
// listed in the preload.rson of a mod that is turned on. An NPC whose model is installed but not loaded is invisible.
bool npc_asset_loaded(std::string_view asset_name);
// The same, with who loads it: mods lists the enabled mods that do, and is empty when the game does by itself.
struct NpcAssetSource
{
    bool installed{}, loaded{};
    std::vector<std::filesystem::path> mods;
};
// With a map, a mod's list for that map counts as well.
NpcAssetSource npc_asset_source(std::string_view asset_name, std::string_view map = {});
// A settings class name without the namespace every NPC class of the game shares (the longest common '_'-ended
// prefix of all their class names), e.g. the part that names the kind of NPC.
inline std::string_view npc_class_word(const NpcGameData &data, std::string_view classname)
{
    std::string_view first;
    std::size_t shared = std::string_view::npos;
    for (const auto &s : data.settings)
    {
        if (s.classname.empty())
            continue;
        if (first.empty())
            first = s.classname;
        std::size_t i = 0;
        while (i < s.classname.size() && i < first.size() && i < shared && s.classname[i] == first[i])
            ++i;
        shared = i;
    }
    const auto cut = shared == std::string_view::npos ? std::string_view::npos : first.substr(0, shared).rfind('_');
    const auto prefix = cut == std::string_view::npos ? 0 : cut + 1;
    return classname.size() > prefix && classname.substr(0, prefix) == first.substr(0, prefix)
               ? classname.substr(prefix)
               : classname;
}
}
