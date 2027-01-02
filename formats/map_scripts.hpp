#pragma once
#include "formats/map_document.hpp"
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Map scripts, loaded the way shipped Apex S3 maps load theirs (platform/scripts/levels/<map>.rson):
//   scripts/levels/<map>.rson                     per-level compile list, one When: block per realm; the engine reads
//                                                  it only for <map>, so nothing here loads on any other map
//   scripts/vscripts/mp/levels/<map>.nut           server level script  (defines CodeCallback_MapInit)
//   scripts/vscripts/mp/levels/cl_<map>.nut        client level script  (defines ClientCodeCallback_MapInit)
//   scripts/vscripts/mp/levels/sh_<map>.nut        shared level script
//   scripts/vscripts/mp/levels/<map>/<name>        any other project script
//   scripts/vscripts/mp/levels/<map>_resource.gnut generated from the document: entity bindings, companion inits,
//                                                  model precache, world RUIs
// The project owns every script text (Document::scripts); compile only reads it, so user edits are never replaced.
namespace rsr::map::map_scripts
{
// rson When: expressions a level VM evaluates (platform/scripts/levels/*.rson use these).
inline constexpr std::array<std::string_view, 3> realms{"SERVER", "CLIENT", "SERVER || CLIENT"};

// Binding of an entity to a user function, generated with the registration shipped scripts use for that key:
//   script_name  server AddSpawnCallback_ScriptName, client AddCreateCallback(classname) + GetScriptName()
//   editorclass  server AddSpawnCallbackEditorClass(classname, editorclass)
//   classname    server AddSpawnCallback(classname), client AddCreateCallback(classname)
//   targetname   server/client GetEntArrayByName_Expensive after entities load
inline constexpr std::array<std::string_view, 4> binding_kinds{"script_name", "editorclass", "classname",
                                                               "targetname"};
// Entity metadata (any classname; never read by the engine).
inline constexpr std::string_view script_key = "_resource_script";          // attached Document script name
inline constexpr std::string_view bind_key = "_resource_script_bind";       // one of binding_kinds
inline constexpr std::string_view server_callback_key = "_resource_script_server";
inline constexpr std::string_view client_callback_key = "_resource_script_client";
// World RUI on any entity: RuiTopology_CreatePlane at the entity origin/angles and RuiCreate(asset, RUI_DRAW_WORLD),
// as client/cl_utility.gnut CreateOrientedTopology does. Args: _resource_world_rui_arg_<name> = <type>:<value>,
// type one of string, float, int, bool, float3 ("x y z"), image (asset path).
inline constexpr std::string_view world_rui_key = "_resource_world_rui";            // e.g. ui/info_debug_text.rpak
inline constexpr std::string_view world_rui_size_key = "_resource_world_rui_size";  // "<width> <height>" units
inline constexpr std::string_view world_rui_arg_prefix = "_resource_world_rui_arg_";
// Everything below is optional; a panel without any of it compiles to the plain plane. More argument types: float2,
// color ("r g b a", RuiSetColorAlpha), gametime (seconds from the moment it is set, RuiSetGameTime).
// Shape. plane (default, size key), vectors (RuiTopology_CreatePlane with free edges, entity origin = top left corner)
// or sphere (RuiTopology_CreateSphere, entity origin = sphere centre, panel straight ahead at the radius).
inline constexpr std::string_view world_rui_topology_key = "_resource_world_rui_topology";
inline constexpr std::string_view world_rui_right_key = "_resource_world_rui_right"; // vectors: "forward right up" units
inline constexpr std::string_view world_rui_down_key = "_resource_world_rui_down";   // vectors: "forward right up" units
inline constexpr std::string_view world_rui_sphere_key = "_resource_world_rui_sphere"; // "radius arcH arcV subdivision"
inline constexpr std::string_view world_rui_clip_key = "_resource_world_rui_clip";     // plane clip flag, default 1
// Resolution the RUI lays itself out at, "<width> <height>" (RuiSetResolution), default the RUI's own canvas. It does not
// scale a nested RUI: that keeps its authored size, so its canvas must fit in the authored canvas of the host.
inline constexpr std::string_view world_rui_resolution_key = "_resource_world_rui_resolution";
inline constexpr std::string_view world_rui_sort_key = "_resource_world_rui_sort";     // RuiCreate sort, default 0
// Parent: script_name of 1 networked entity, optionally an attachment. The panel is authored in world space.
inline constexpr std::string_view world_rui_parent_key = "_resource_world_rui_parent";
inline constexpr std::string_view world_rui_attachment_key = "_resource_world_rui_attachment";
// Motion: there and back by "x y z" every move_time seconds, "pitch yaw roll" degrees per second, sphere arcs to
// "arcH arcV" and back every sphere_time seconds; repeat sets the gametime arguments again every that many seconds.
inline constexpr std::string_view world_rui_move_key = "_resource_world_rui_move";
inline constexpr std::string_view world_rui_move_time_key = "_resource_world_rui_move_time";
inline constexpr std::string_view world_rui_spin_key = "_resource_world_rui_spin";
inline constexpr std::string_view world_rui_sphere_to_key = "_resource_world_rui_sphere_to";
inline constexpr std::string_view world_rui_sphere_time_key = "_resource_world_rui_sphere_time";
inline constexpr std::string_view world_rui_repeat_key = "_resource_world_rui_repeat";
// Nested RUI: _resource_world_rui_nest_<slot> = asset, _resource_world_rui_nestarg_<slot>.<name> = <type>:<value>.
inline constexpr std::string_view world_rui_nest_prefix = "_resource_world_rui_nest_";
inline constexpr std::string_view world_rui_nest_arg_prefix = "_resource_world_rui_nestarg_";
// Interaction: near (player within radius) or use (use key within radius while looking at the panel; toggles), and the
// values the arguments take while it is on.
inline constexpr std::string_view world_rui_on_key = "_resource_world_rui_on";
inline constexpr std::string_view world_rui_on_radius_key = "_resource_world_rui_on_radius";
inline constexpr std::string_view world_rui_on_arg_prefix = "_resource_world_rui_on_arg_";
// "1": a label. The panel exists only while the player is within world_rui_on_radius_key of it and turns to face them,
// so any number of labels costs nothing from far away. Its entity is a carrier for the script and is not shipped.
inline constexpr std::string_view world_rui_face_key = "_resource_world_rui_face";
// worldspawn "1": draw every volume of the map in game (map_volume_script.inl).
inline constexpr std::string_view show_volumes_key = "_resource_show_volumes";
// worldspawn "1": the server console tells which triggers exist, who enters and leaves them and which outputs fire
// (map_trigger_script.inl).
inline constexpr std::string_view log_triggers_key = "_resource_log_triggers";
// worldspawn "1": draw the NavMesh, AI nodes, navigation jumps and what each NPC does (map_scripts_npcnav.inl).
inline constexpr std::string_view show_ai_key = "_resource_show_ai";
// worldspawn "0": no label with what the map needs at the player start (map_requirements.hpp). The build writes the
// label's text to requirements_key of the packaged project only, so the scripts can always be made again from it.
inline constexpr std::string_view show_requirements_key = "_resource_show_requirements";
inline constexpr std::string_view requirements_key = "_resource_requirements";
// Signals and flags in the animations the map can play, 1 per worldspawn key: "<SERVER or CLIENT> <signal or flag> <name>".
// The build writes them to the packaged project only, for the same reason as requirements_key.
inline constexpr std::string_view event_name_prefix = "_resource_event_name_";
// Title of a drawn volume (show_volumes_key), in the packaged project only: there it stands in for the editor's note.
// World keys written by the build: "<original> <packed>", a model its scene scripts name by the packed name.
inline constexpr std::string_view packed_model_prefix = "_resource_packed_model_";
inline constexpr std::string_view volume_title_key = "_resource_volume_title";
inline constexpr double volume_draw_reach = 1024; // a volume is drawn within this distance of its bounds
// Live camera on any entity, seen from its origin and angles: CreateClientSidePointCamera on each client. The key holds the
// name screens use. fov is needed; far (units) and exposure are optional. pan "pitch yaw roll" and move "x y z" go there
// and back every pan_time and move_time seconds. range: only screens within that many units show it, empty for any.
// The game draws PIP_NUM_MONITORS cameras at a time, shared with its banner cards through its capture rooms: the nearest
// screens are live, the others take turns and show stills in between. A screen without a picture shows its layout's image.
inline constexpr std::string_view camera_key = "_resource_camera";
inline constexpr std::string_view camera_fov_key = "_resource_camera_fov";
inline constexpr std::string_view camera_far_key = "_resource_camera_far";
inline constexpr std::string_view camera_exposure_key = "_resource_camera_exposure";
inline constexpr std::string_view camera_pan_key = "_resource_camera_pan";
inline constexpr std::string_view camera_pan_time_key = "_resource_camera_pan_time";
inline constexpr std::string_view camera_move_key = "_resource_camera_move";
inline constexpr std::string_view camera_move_time_key = "_resource_camera_move_time";
inline constexpr std::string_view camera_range_key = "_resource_camera_range";
// VGUI screen on any entity: CreateClientsideVGuiScreen(name from scripts/vgui_screens.txt), centred on the entity and
// facing like a world RUI plane. _resource_vgui_set_<element>.<property> sets an element of the screen's .res layout:
// text, image (material path under vgui/), color "r g b a" 0-255, visible 0 or 1, x, y, width, height (pixels), or
// camera (name of a live camera above, the nearest one when several share it). Material elements the layout stacks over a
// camera picture are hidden unless a key sets them (<element>.visible 1 keeps one).
// A world screen paints only the elements that draw a material: the game crashes on VGUI text in the world. Text
// elements are hidden and their words drawn by a world RUI at the same place; that RUI has its own colour.
inline constexpr std::string_view vgui_key = "_resource_vgui";
inline constexpr std::string_view vgui_size_key = "_resource_vgui_size"; // "<width> <height>" units
inline constexpr std::string_view vgui_set_prefix = "_resource_vgui_set_";
// Static prop whose model carries a RUI panel: the RUI it shows (default: the panel's own) and its text arguments.
// Together with script_name these go to maps/<map>_props.rson (rsr/map_static_prop_rui.hpp).
inline constexpr std::string_view prop_rui_key = "_resource_prop_rui";
inline constexpr std::string_view prop_rui_arg_prefix = "_resource_prop_rui_arg_";
// Horizontal Apex Screens: the RUI registered for the prop's script_name, args <type>:<value>. The game sets its screen
// arguments (screenWorldPos, uvMin, ...) on it, so it must be a RUI made for Apex Screens. The game
// does not drive its pages: these arguments choose what it shows.
inline constexpr std::string_view prop_rui_override_key = "_resource_prop_rui_override";
inline constexpr std::string_view prop_rui_override_arg_prefix = "_resource_prop_rui_override_arg_";
// Arrivals that come again (foundation/map_scripts_deploy.inl), on the entity they arrive at: the anchor of a scene with a
// loop, or a scripted prop. Empty keys use the arrival's own values (DeployNode).
inline constexpr std::string_view deploy_trigger_key = "rb_deploy_trigger"; // a deploy_triggers() value
inline constexpr std::string_view deploy_delay_key = "rb_deploy_delay";     // seconds from an arrival's end to the next
inline constexpr std::string_view deploy_button_key = "rb_deploy_button";   // "x y z" from the entity, turned with it

std::size_t bytes(const std::vector<MapScript> &);
bool validate(const std::vector<MapScript> &, std::string &error);
// Path under scripts/vscripts/ a script compiles to for map `map`.
std::string compiled_path(const MapScript &, std::string_view map);
std::string display_name(const MapScript &);
// New level script for `realm` with the shipped init callback calling the generated map init.
MapScript level_template(std::string_view realm);
bool identifier(std::string_view);
// Attaches script `name` to entity `id` bound by `kind` (binding_kinds): creates the script from a template when the
// project lacks it, sets the callback keys (derived from the script name) and, for script_name/targetname, a value
// derived from the entity id when the entity has none. One undo step.
bool attach_entity_script(Editor &, ObjectId id, std::string name, std::string_view kind, std::string &error);
bool detach_entity_script(Editor &, ObjectId id, std::string &error);

// Every entity binding the installed game's shipped scripts register, read from platform/scripts/vscripts and the
// script lists (scripts.rson, levels/*.rson). Nothing is listed by hand.
struct Binding
{
    std::string kind;                  // binding_kinds entry
    std::string classname, editorclass, value; // value: script_name or targetname
    std::string file;                  // vscripts-relative handler file
    std::string function;              // function holding the registration
    std::string realm;                 // realms entry the registration runs in
    std::string init;                  // global no-argument function that performs the registration ("" unknown)
    std::string init_realm;            // realms entry init is defined in (where the map init must call it)
    std::string api;                   // shipped call: AddSpawnCallback_ScriptName, GetEntArrayByScriptName, ...
    std::string handler;               // callback passed to an Add* registration ("" for lookups)
    bool base{};                       // file is in the global scripts.rson (loaded on every map)
    bool init_global{};                // a script loaded on every map calls init (else the map init must call it)
    // Functions init runs that register something once (itself included); calling it is safe only while none of them
    // runs twice. init_blocked: the one the game's own scripts already run.
    std::set<std::string> init_runs;
    std::string init_blocked;
    bool map_entry{};                  // file defines a level entry callback (a map's own level script): not reusable
    std::vector<std::pair<std::string, std::string>> levels; // shipped <map>, realm listing a level-only file
};
struct Catalog
{
    std::set<std::string> level_only_globals; // global functions defined only by level-only scripts
    std::set<std::string> words, literals;    // names and "texts" in the code of the scripts loaded on every map
    std::filesystem::path root;        // <game>/platform/scripts
    std::vector<Binding> bindings;
    bool matches(const Binding &, const Entity &) const;
    std::vector<const Binding *> for_entity(const Entity &) const;
};
// Cached per game folder; null when the folder has no shipped scripts.
std::shared_ptr<const Catalog> shipped_catalog(const std::filesystem::path &game);
std::shared_ptr<const Catalog> shipped_catalog();
// Applies a catalog binding's keys to entity `id` (classname, editorclass, script_name/targetname). One undo step.
bool apply_binding(Editor &, ObjectId id, const Binding &, std::string &error);

// A scene exported from ReDirect and attached to the map: the setup function it needs called when the map starts, the
// entities it looks up by script_name, and the models it uses. Read from the script itself; empty for any other script.
struct DeployNode
{
    std::string title, trigger;   // what the arrival does while the entity's deploy keys are empty
    double delay{};
    std::vector<double> button;   // x y z
};
struct SceneScript
{
    std::string init;
    std::vector<std::string> anchors, models;
    std::optional<DeployNode> repeat; // a scene with a loop whose export takes a driver
};
std::optional<SceneScript> scene_script(const MapScript &);
// Starts the name an export writes for a model that is looked up when the map is built (ROLE in
// modules/ReDirect/scripts/universal_redirect_managed.py).
inline constexpr std::string_view scene_role_prefix = "role/";
// The document with the current export of every scene that holds an unedited earlier one; nothing when none does.
std::optional<Document> with_current_exports(const Document &,
                                             std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// The arrival at entity `e`; empty when nothing that repeats arrives there.
std::optional<DeployNode> deploy_node(const Document &, const Entity &e);
// Ways to start an arrival: value and name.
std::vector<std::pair<std::string, std::string>> deploy_triggers();

struct File
{
    std::string path, text; // path relative to the mod root
};
// Deterministic; empty when the document has no scripts, scripted entities, catalog-matched entities needing a
// level-only companion, or world RUIs. Throws std::runtime_error on invalid input.
// warnings receives what the scripts cannot carry into the game, by entity.
std::vector<File> compile(const Document &, std::string_view map, const Catalog *catalog,
                          std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
std::vector<File> compile(const Document &, std::string_view map);
// A signal or flag an animation event names. The rules are in profiles/rebuild/map-script-names.json.
struct EventName
{
    std::string realm, kind, name; // realm: SERVER or CLIENT, kind: signal or flag
    auto operator<=>(const EventName &) const = default;
};
// Whether the game can use the text as a signal or flag name.
bool valid_script_name(std::string_view);
std::vector<EventName> event_names(std::string_view event_options);
// Replaces the names stored on worldspawn; true when that changed it.
bool store_event_names(Entity &world, const std::set<EventName> &);
// Replaces the packed-model keys of the world; true when they changed.
bool store_packed_models(Entity &world, const std::map<std::string, std::string> &);
// Models the scene scripts of a map create, as compile() writes those scripts.
std::set<std::string> scene_models(const Document &);
// The models named by the map's scripts that are no scenes, as written.
std::set<std::string> plain_script_models(const Document &);
// Every string a script holds outside its comments.
std::set<std::string> script_literals(std::string_view script);
// Start of the client script line that shows this label (world_rui_face_key).
std::string label_start(const Entity &label);
// The project to package: without the editor's notes, with what the scripts take from them.
Document packaged_project(const Document &);
void test_map_scripts();
}
