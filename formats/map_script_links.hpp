#pragma once
#include "formats/map_document.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// What the scripts of a map and its entities are connected to, read from the script sources with ReWire's lexer:
// entities they find or handle, inputs and outputs, callbacks, signals and flags, network variables and remote
// functions, and the functions they offer and call. foundation/profiles/rebuild/script-links.json says what the
// arguments of the game's functions stand for; functions that pass a parameter on are worked out from their source.
// A name that a script puts together while it runs is reported as such, never guessed.
namespace rsr::map::script_links
{
enum class State : unsigned char
{
    Found,
    Note,    // worth knowing, not wrong
    Runtime, // known only while the script runs
    Problem  // leads nowhere, or breaks what the function asks for
};
enum class Section : unsigned char
{
    Attached,
    Entities,
    Outputs,
    Callbacks,
    Signals,
    Network,
    Offers,
    Calls,
    Count
};
const char *section_title(Section section);

struct Place
{
    int document = -1;          // index into Document::scripts, or
    std::filesystem::path file; // a script of the game
    std::string script;         // name to show
    std::size_t first = 0, last = 0;
    int line = 0; // one based
    bool operator==(const Place &o) const { return document == o.document && first == o.first && script == o.script; }
};
struct Link
{
    Section section = Section::Entities;
    State state = State::Found;
    std::string name, action, via, note; // via: the function called with the name
    std::vector<Place> at;               // where this script does it
    std::vector<Place> others;           // the other end, in any script
    std::vector<ObjectId> entities;
};
struct Script
{
    std::string name, realm;
    int document = -1;
    std::filesystem::path file;
    bool references_only = false; // a shared game script: only what it has to do with this map's entities
    std::vector<Link> links;      // by section, then in script order
    std::size_t problems = 0;
};
struct SheetRow
{
    std::string name, detail; // detail: what the entities are, or what the class is for
    std::vector<ObjectId> entities;
};
struct Report
{
    std::vector<Script> scripts; // the map's own, then game scripts that refer to its entities
    std::vector<Link> map;       // outputs and links between entities; at is empty
    std::size_t map_problems = 0;
    std::vector<SheetRow> classnames, targetnames, script_names, game_classes; // by name
    bool game_scripts = false; // false: names could not be compared with the game's scripts
};

// Functions, constants and names of the scripts the installed game loads. Reads them once per folder; blocking.
struct Game;
std::shared_ptr<const Game> game_index(const std::filesystem::path &folder);

// map: the name the map is built with; it decides which level scripts of the game belong to it.
Report analyze(const Document &document, std::string_view map, const Game *game);

// Whether an analysis of an earlier revision can be out of date: false when the edits since only moved entities.
bool changed_since(const Editor &editor, std::uint64_t revision);

struct GameStats // for the self-test and the command line
{
    std::size_t files = 0, functions = 0, names = 0, runtime = 0, calls = 0, unknown_calls = 0;
    std::vector<std::string> unknown; // most frequent first
};
GameStats game_stats(const Game &game);
}
