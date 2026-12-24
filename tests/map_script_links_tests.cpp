#include "formats/map_script_links.hpp"
#include "formats/map_scripts.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace rsr
{
namespace
{
namespace links = rsr::map::script_links;
using links::Section;
using links::State;

void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("Script outliner selftest: " + reason);
}
constexpr char kServer[] = R"(global function CodeCallback_MapInit
global function Sample_Open
global const string SAMPLE_CRATE = "crate"
const DOOR = "sample_door"

void function CodeCallback_MapInit()
{
    // GetEntByScriptName( "in_a_comment" )
    RegisterSignal( "SampleDone" )
    FlagInit( "sample_flag" )
    AddCallback_EntitiesDidLoad( OnLoad )
    HandleByName( "sample_button", OnButton )
    Remote_RegisterClientFunction( "Sample_Show", "int", 0, 5 )
    Remote_RegisterClientFunction( "Sample_Nowhere" )
}
void function HandleByName( string scriptName, void functionref( entity ) callback )
{
}
entity function FindSample( string wanted )
{
    return GetEntByScriptName( wanted )
}
void function OnButton( entity button )
{
    button.ConnectOutput( "OnPressed", OnPressed )
}
void function OnPressed( entity button, entity user, entity caller, var value )
{
    FlagSet( "sample_flag" )
    FlagSet( "other_flag" )
    user.Signal( "SampleDone" )
    user.EndSignal( "SampleDone", "NotRegistered" )
}
void function OnLoad()
{
    string built = SAMPLE_CRATE + "_1"
    entity door = GetEntByScriptName( DOOR )
    door.Fire( "Open" )
    GetEntByScriptName( built )
    GetEntByScriptName( "twice" )
    GetEntByScriptName( "missing_name" )
    FindSample( "missing_through_function" )
    GetEntByScriptName( RandomName() )
    foreach ( string name in [ "listed_a", "listed_b" ] )
        GetEntArrayByScriptName( name )
    entity made = CreateEntity( "prop_dynamic" )
    made.kv.script_name = "made_here"
    GetEntArrayByScriptName( "made_here" )
    GetEntArrayByScriptName( "Sample_Door" )
    vector v = < 1, 2, 3 >
    Place( < 1, 2, 3 >, "x" )
    Remote_CallFunction_NonReplay( made, "Sample_Show", 1 )
    Remote_CallFunction_NonReplay( made, "Sample_Unregistered" )
    Sample_FromOther()
    Sample_Private()
}
void function Place( vector at, string name )
{
}
string function RandomName()
{
    return ""
}
void function Sample_Open()
{
}
)";
constexpr char kOther[] = R"(#if SERVER
global function Sample_FromOther
#endif
#if CLIENT
global function Sample_Show
#endif

#if SERVER
void function Sample_FromOther()
{
    Sample_Open()
}
void function Sample_Private()
{
}
#endif
#if CLIENT
void function Sample_Show( int count )
{
}
#endif
#if UI
void function NeverHere()
{
    GetEntByScriptName( "only_on_ui" )
}
#endif
)";
map::Entity entity(map::ObjectId id, std::vector<std::pair<std::string, std::string>> properties)
{
    map::Entity e;
    e.id = id;
    e.properties = std::move(properties);
    return e;
}
map::Document sample()
{
    map::Document d;
    d.entities = {
        entity(1, {{"classname", "prop_door"}, {"script_name", "sample_door"}, {"targetname", "door_target"}}),
        entity(2, {{"classname", "prop_dynamic"}, {"script_name", "crate_1"}}),
        entity(3, {{"classname", "prop_dynamic"}, {"script_name", "twice"}}),
        entity(4, {{"classname", "prop_dynamic"}, {"script_name", "twice"}, {"parentname", "door_target,ATTACH"}}),
        entity(5, {{"classname", "trigger_multiple"},
                   {"script_name", "sample_button"},
                   {"OnTrigger", "door_target,Open,,0,-1"},
                   {"OnStartTouch", "no_such_target,Open,,0,-1"},
                   {"OnEndTouch", "!activator,Kill,,0,-1"}}),
        entity(6, {{"classname", "info_target"},
                   {"script_name", "attached"},
                   {std::string(map::map_scripts::script_key), "other.gnut"},
                   {std::string(map::map_scripts::bind_key), "script_name"},
                   {std::string(map::map_scripts::server_callback_key), "Sample_Gone"}}),
        entity(7, {{"classname", "info_target"}, {std::string(map::map_scripts::script_key), "deleted.gnut"}}),
    };
    map::MapScript level;
    level.level = true;
    level.realm = "SERVER";
    level.text = kServer;
    map::MapScript other;
    other.name = "other.gnut";
    other.realm = "SERVER || CLIENT";
    other.text = kOther;
    d.scripts = {level, other};
    return d;
}
const links::Link *find(const std::vector<links::Link> &all, Section section, std::string_view name,
                        std::string_view action = {})
{
    const auto it = std::ranges::find_if(all, [&](const links::Link &l) {
        return l.section == section && l.name == name && l.action.starts_with(action);
    });
    return it == all.end() ? nullptr : &*it;
}
const links::Link &need(const std::vector<links::Link> &all, Section section, std::string_view name, State state,
                        std::string_view action = {})
{
    const auto *l = find(all, section, name, action);
    check(l, std::string(links::section_title(section)) + " lists " + std::string(name) + " " + std::string(action));
    check(l->state == state, std::string(name) + " has the wrong state: " + l->note);
    return *l;
}
void write(const std::filesystem::path &path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("rut-script-links-" +
                                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Folder()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
}

void test_map_script_links()
{
    Folder folder;
    const auto scripts = folder.path / "platform" / "scripts";
    write(scripts / "vscripts" / "scripts.rson", "When: \"SERVER\"\nScripts:\n[\n\tshared.gnut\n]\n");
    write(scripts / "levels" / "mp_rr_sample.rson",
          "When: \"SERVER\"\nScripts:\n[\n\tmp/levels/shipped.nut\n]\n");
    write(scripts / "levels" / "mp_rr_elsewhere.rson",
          "When: \"SERVER\"\nScripts:\n[\n\tmp/levels/elsewhere.nut\n]\n");
    write(scripts / "vscripts" / "shared.gnut",
          "globalize_all_functions\nvoid function AddCallback_EntitiesDidLoad( void functionref() callback )\n{\n}\n"
          "void function Shared_Init()\n{\n\tGetEntArrayByScriptName( \"attached\" )\n\tRegisterSignal( \"GameSignal\" )\n}\n");
    write(scripts / "vscripts" / "mp" / "levels" / "shipped.nut",
          "void function Shipped()\n{\n\tGetEntByScriptName( \"sample_door\" )\n\tGetEntByScriptName( \"shipped_missing\" )\n}\n");
    write(scripts / "vscripts" / "mp" / "levels" / "elsewhere.nut",
          "globalize_all_functions\nvoid function OnlyElsewhere()\n{\n}\n");
    const auto game = links::game_index(folder.path);
    check(game && links::game_stats(*game).files == 3, "the game's script lists are read");
    check(links::game_index(folder.path) == game, "the game's scripts are read once");
    check(!links::game_index(folder.path / "nothing"), "a folder without scripts gives no index");

    const auto document = sample();
    const auto report = links::analyze(document, "mp_rr_sample", game.get());
    check(report.scripts.size() == 4 && report.scripts[2].name == "mp/levels/shipped.nut" &&
              !report.scripts[2].references_only && report.scripts[3].name == "shared.gnut" &&
              report.scripts[3].references_only,
          "map scripts come first, then the game's that name its entities");
    const auto &server = report.scripts[0].links, &other = report.scripts[1].links;

    // Entities
    const auto &door = need(server, Section::Entities, "sample_door", State::Found);
    check(door.entities == std::vector<map::ObjectId>{1}, "a name in a constant finds its entity");
    const auto offset = std::string_view(kServer).find("DOOR )");
    check(door.at.size() == 1 && door.at.front().first == offset &&
              door.at.front().line == 1 + std::count(kServer, kServer + offset, '\n'),
          "the place in the script is exact");
    need(server, Section::Entities, "crate_1", State::Found);
    need(server, Section::Entities, "twice", State::Problem);
    need(server, Section::Entities, "missing_name", State::Problem);
    need(server, Section::Entities, "missing_through_function", State::Problem);
    need(server, Section::Entities, "RandomName()", State::Runtime);
    need(server, Section::Entities, "wanted", State::Runtime);
    need(server, Section::Entities, "listed_a", State::Problem);
    need(server, Section::Entities, "listed_b", State::Problem);
    need(server, Section::Entities, "made_here", State::Found, "Set");
    need(server, Section::Entities, "made_here", State::Note, "Find");
    need(server, Section::Entities, "Sample_Door", State::Note);
    need(server, Section::Entities, "sample_button", State::Found, "Handle");
    check(!find(server, Section::Entities, "in_a_comment"), "comments are not code");
    check(!find(other, Section::Entities, "only_on_ui"), "code of a side the script does not load on is left out");

    // Inputs and outputs
    check(need(server, Section::Outputs, "Open", State::Note).entities == std::vector<map::ObjectId>{1} ||
              find(server, Section::Outputs, "Open")->state == State::Found,
          "an input goes to the entity the variable holds");
    check(find(server, Section::Outputs, "OnPressed") &&
              find(server, Section::Outputs, "OnPressed")->entities == std::vector<map::ObjectId>{5},
          "a handler's entity is the one it was registered for");

    // Callbacks, signals, flags, network
    need(server, Section::Callbacks, "OnLoad", State::Found);
    need(server, Section::Callbacks, "OnButton", State::Found);
    check(!find(server, Section::Calls, "RegisterSignal"), "functions of the engine are not connections");
    check(std::ranges::none_of(report.scripts, [](const links::Script &script) {
              return std::ranges::any_of(script.links, [](const links::Link &l) { return l.name.empty(); });
          }),
          "every connection has a name");
    need(server, Section::Signals, "SampleDone", State::Found, "Register");
    need(server, Section::Signals, "SampleDone", State::Found, "Send");
    need(server, Section::Signals, "NotRegistered", State::Problem);
    need(server, Section::Signals, "sample_flag", State::Found, "Change");
    need(server, Section::Signals, "other_flag", State::Problem);
    need(server, Section::Network, "Sample_Show", State::Found, "Register");
    need(server, Section::Network, "Sample_Show", State::Found, "Call");
    need(server, Section::Network, "Sample_Nowhere", State::Problem);
    need(server, Section::Network, "Sample_Unregistered", State::Problem);

    // Between scripts
    need(server, Section::Calls, "Sample_FromOther", State::Found);
    need(server, Section::Calls, "Sample_Private", State::Problem);
    need(server, Section::Calls, "AddCallback_EntitiesDidLoad", State::Found);
    check(need(server, Section::Offers, "Sample_Open", State::Found).others.size() == 1, "an offered function knows its callers");
    check(!find(server, Section::Calls, "RandomName"), "calls inside a script are not connections");
    check(!find(server, Section::Callbacks, "Sample_Open"), "a call is not a callback");

    // Attached scripts and connections between entities
    check(need(other, Section::Attached, "attached", State::Found).entities == std::vector<map::ObjectId>{6}, "attached entity");
    need(other, Section::Callbacks, "Sample_Gone", State::Problem);
    need(report.map, Section::Attached, "deleted.gnut", State::Problem);
    need(report.map, Section::Outputs, "trigger_multiple", State::Problem, "OnStartTouch");
    need(report.map, Section::Outputs, "trigger_multiple", State::Runtime, "OnEndTouch");
    const auto *output = find(report.map, Section::Outputs, "trigger_multiple", "OnTrigger");
    check(output && output->entities == std::vector<map::ObjectId>{5, 1}, "an output reaches its target");
    check(need(report.map, Section::Entities, "prop_dynamic", State::Found, "parentname").entities.back() == 1,
          "parentname without its attachment");

    // Game scripts
    need(report.scripts[2].links, Section::Entities, "shipped_missing", State::Problem);
    check(find(report.scripts[3].links, Section::Entities, "attached"), "a shared script that names an entity of the map");
    std::size_t problems = 0;
    for (const auto &l : server)
        problems += l.state == State::Problem;
    check(problems == report.scripts[0].problems && problems > 0, "problems are counted");

    // Without the game nothing it could register is called a dead end.
    const auto alone = links::analyze(document, "mp_rr_sample", nullptr);
    check(!alone.game_scripts && alone.scripts.size() == 2, "only the project's scripts");
    need(alone.scripts[0].links, Section::Signals, "NotRegistered", State::Note);
    need(alone.scripts[0].links, Section::Entities, "missing_name", State::Problem);

    // Sheets
    const auto row = [](const std::vector<links::SheetRow> &sheet, std::string_view name) {
        const auto it = std::ranges::find(sheet, name, &links::SheetRow::name);
        check(it != sheet.end(), "sheet lists " + std::string(name));
        return *it;
    };
    check(row(report.classnames, "prop_dynamic").entities.size() == 3 && report.classnames.size() == 4, "classnames");
    check(report.targetnames.size() == 1 && row(report.targetnames, "door_target").detail == "prop_door", "targetnames");
    check(row(report.script_names, "twice").entities == std::vector<map::ObjectId>{3, 4}, "duplicate script names");
    check(std::ranges::is_sorted(report.script_names, {}, &links::SheetRow::name), "sheets are sorted");
    check(report.game_classes.size() > 100 && row(report.game_classes, "trigger_multiple").entities.size() == 1,
          "the game's classes with how many are placed");

    // The page reads again only after an edit that can change a connection.
    map::Editor editor;
    const auto id = editor.add_point_entity("info_target", {0, 0, 0});
    check(id && editor.set_entity_property(id, "script_name", "placed"), "a test entity");
    const auto revision = editor.revision();
    check(!links::changed_since(editor, revision), "nothing changed");
    check(editor.set_entity_property(id, "origin", "1 2 3") && !links::changed_since(editor, revision), "a move changes no connection");
    check(editor.set_entity_property(id, "script_name", "renamed") && links::changed_since(editor, revision), "a new name does");

    // Large map.
    auto large = document;
    for (map::ObjectId id = 100; id < 40100; ++id)
        large.entities.push_back(entity(id, {{"classname", id % 2 ? "prop_dynamic" : "info_target"},
                                             {"script_name", "bulk_" + std::to_string(id % 5000)},
                                             {"targetname", "bulk_target_" + std::to_string(id)},
                                             {"OnUser1", "bulk_target_" + std::to_string(id - 1) + ",Kill,,0,-1"}}));
    for (int i = 0; i < 60; ++i)
    {
        map::MapScript s;
        s.name = "bulk_" + std::to_string(i) + ".gnut";
        s.realm = "SERVER";
        for (int f = 0; f < 50; ++f)
            s.text += "void function Bulk" + std::to_string(f) + "()\n{\n\tGetEntArrayByScriptName( \"bulk_" +
                      std::to_string(i * 50 + f) + "\" )\n}\n";
        large.scripts.push_back(std::move(s));
    }
    const auto start = std::chrono::steady_clock::now();
    const auto big = links::analyze(large, "mp_rr_sample", game.get());
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    check(big.scripts.size() == 64 && need(big.scripts[2].links, Section::Entities, "bulk_7", State::Found).entities.size() == 8,
          "a large map keeps every connection");
    std::cout << "{\"suite\":\"map-script-links\",\"large_map_ms\":" << ms << "}\n";
}
}
