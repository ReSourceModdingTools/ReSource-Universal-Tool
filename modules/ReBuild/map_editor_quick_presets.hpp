#pragma once
// ReBuild quick presets: JSON data in <RUT>/res/rebuild/presets/*.json.
// File format = the R5 SDK platform/entities/entity_presets.json format
// ({"version":1,"presets":[{name,category,description?,entity:{kv}} or
// {...,entities:[{name,entity:{kv}}]}]}) plus optional ReBuild fields:
// top-level "rebuilder":{"rail","icon"}, per preset "icon","source","maps","count".
// A top-level or per-preset "kind" (default "entity") names the preset kind;
// presets of other kinds keep their JSON object as is and are applied by the
// workflow registered for that kind.
// Entity origins inside a preset are offsets from the preset's anchor (the
// centre of its entity origins); a single entity is placed at the anchor.
#include "formats/map_document.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace rsr::map
{
// Respawn BSP inputs are recognised by their header ident ("rBSP", little-endian 0x50534272), not by file extension;
// the importer then dispatches on the header version.
inline bool has_rbsp_header(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    unsigned char ident[4]{};
    return bool(file.read(reinterpret_cast<char *>(ident), 4)) && ident[0] == 'r' && ident[1] == 'B' &&
           ident[2] == 'S' && ident[3] == 'P';
}
}
namespace rsr::map_editor_detail::preset_pool
{
// Every map and shared package of the game install at `game` (the material library's package list; no UI).
// Defined in map_editor_game_presets.inl.
std::vector<std::filesystem::path> installed_packages(const std::filesystem::path &game, bool automatic);
}
namespace rsr::map::quick_presets
{
using KeyValues = std::vector<std::pair<std::string, std::string>>;
struct Member
{
    std::string name;
    KeyValues keyvalues;
};
struct Preset
{
    std::string name, category, description, icon, rail, source;
    std::string kind{"entity"};
    std::string raw; // JSON object of a non-entity preset
    std::vector<std::string> maps;
    std::size_t count{};
    std::vector<Member> entities; // at least one for the entity kind
    std::filesystem::path file;   // file it was loaded from
    std::size_t index{};          // position in that file
    std::string thumbnail;        // model drawn on the tile (empty: the icon)
    bool provided{};              // listed by its kind's workflow, not stored in a preset file
};
struct Library
{
    std::filesystem::path directory;
    std::vector<Preset> presets;
    std::vector<std::string> errors;
    std::vector<std::string> categories() const; // file order, first appearance
};

std::filesystem::path directory(); // <RUT>/res/rebuild/presets
Library load(const std::filesystem::path &dir);
bool parse(std::string_view json, const std::filesystem::path &file, std::vector<Preset> &out, std::string &error);
std::string serialize(std::span<const Preset> presets, std::string_view rail = {}, std::string_view icon = {});
std::string file_stem_for(std::string_view category); // lower-case, [a-z0-9_]
std::string value(const KeyValues &kv, std::string_view key);
Vec3 origin_of(const KeyValues &kv);
std::string vec_text(Vec3 v);                        // "x y z", shortest round-trip numbers
bool iequal(std::string_view a, std::string_view b); // ASCII case-insensitive

bool add(Preset preset, const std::filesystem::path &dir, std::string &error);
bool rename(const Preset &preset, std::string name, std::string &error);
bool remove(const Preset &preset, std::string &error);
bool export_file(std::span<const Preset> presets, const std::filesystem::path &path, std::string &error);
// Copies an entity_presets.json-format file into dir (keeps its categories).
bool import_file(const std::filesystem::path &source, const std::filesystem::path &dir, std::size_t &count,
                 std::string &error);

// Builds a preset from document entities: origins become offsets from their centre.
Preset from_entities(const Document &doc, std::span<const ObjectId> ids, std::string name, std::string category);

// Harvest: rules in <dir>/_harvest.json pick classes per category (schema
// native-class regex and classnames). Map entities of matched classes are
// clustered by every key except the rules' instance keys; clusters are
// emitted by frequency until they cover the rules' coverage fraction of
// that class. Matched schema classes absent from the maps get a preset of
// their declared key defaults. Results replace earlier harvest presets of
// the same map set and keep every other preset in the category file.
struct HarvestRule
{
    std::string file, category, rail, icon, native;
    std::vector<std::string> classnames;
};
struct HarvestReport
{
    std::size_t entities{}, presets{}, files{};
    std::vector<std::string> lines;
};
struct Harvest
{
    struct Instance
    {
        std::size_t map;
        KeyValues keyvalues;
    };
    std::filesystem::path dir;
    double coverage{};
    std::vector<std::string> instance_keys, instance_prefixes, modal_keys;
    // Preset names: words rendered from distinguishing keys (see _harvest.json "name_keys").
    struct NameKey
    {
        std::string key, type, unit;
        int component{-1};
        std::vector<std::string> words;
    };
    std::vector<NameKey> name_keys;
    std::size_t max_name_words{}; // _harvest.json "max_name_words": longest preset name in words; 0 = no limit
    struct HueWord
    {
        double hue{};
        std::string word;
    };
    std::vector<HueWord> hue_words, white_words; // white_words: hue = kelvin upper bound
    double white_saturation{}, dark_value{};
    std::string dark_word;
    std::set<std::string> designer_keys; // "key\x1fdeclaring class" set on real map entities
    std::vector<HarvestRule> rules;
    std::vector<std::string> maps;
    std::vector<std::pair<std::string, std::vector<Instance>>> classes; // matched classname -> instances
    std::size_t entities{};
    // Zipline posts: the static prop below each zipline anchor and the anchor's height above it.
    struct PostSample
    {
        std::string model;
        double height{};
    };
    std::vector<PostSample> posts;
    std::set<std::string> cables;               // Material keys of real zipline entities
    std::set<std::filesystem::path> game_roots; // game folders of the inputs; their scripts name more cable materials
    bool begin(const std::filesystem::path &dir, std::string &error); // reads dir/_harvest.json
    void add(std::string map, const Document &doc);
    bool write(HarvestReport &report, std::string &error);
    int rule_of(std::string_view classname) const; // -1 when unmatched
    bool instance_key(std::string_view key) const;
};
// Zipline data harvested from real maps (ziplines.json): the post model, how high cables
// attach above the post base, and the cable materials maps use.
struct ZiplineData
{
    std::string post_model;
    double post_height{};
    std::vector<std::string> cables;
};
const ZiplineData &zipline_data();
// map-harvest-presets MAP... [--game DIR] [--out DIR] [--coverage F]  (MAP = .bsp, map .vpk, .rmap or .map)
int run_cli(const std::vector<std::string> &args);

// Colour temperature: Planck spectrum through the CIE 1931 observer (Wyman,
// Sloan and Shirley 2013 analytic fit) to sRGB, normalised to the brightest channel.
std::array<double, 3> kelvin_to_srgb(double kelvin); // 0..1 sRGB-encoded
double srgb_to_kelvin(std::array<double, 3> srgb);   // nearest blackbody temperature
}
