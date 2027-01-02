#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <utility>
struct ID3D11Device;
namespace rsr::target_games
{
struct Target;
}
namespace rsr
{
bool universal_command(const std::vector<std::string> &args);
int universal_run(const std::vector<std::string> &args);
// Same worker command, output returned instead of printed.
int universal_run_capture(const std::vector<std::string> &args, std::string &output);
std::string universal_python(); // the Python that runs the worker commands
void universal_draw(const std::function<void()> &application_settings = {}, ID3D11Device *device = nullptr);
void universal_settings();
bool universal_packing_active();
const char *universal_packing_footer();
// Shell (S3) Window menu: open a workspace page by id (negative opens ReSearch).
void universal_open_page(int page);
// Workspace page of a ui::Module id (the shell module table); negative for ReSearch.
int universal_module_page(int module);
// Stable key of a ui::Module id for saved per-module state (shell table brand id); "home" for ui::kModuleCount.
const char *universal_module_key(int module);
// Module shown now in this process: ui::Module id, ui::kModuleCount for Home, -1 while the host hibernates
// behind the ReBuild process.
int universal_current_module();
// Opens a module as the ribbon does: ui::Module id, or ui::kModuleCount for Home. Used by tutorials.
void universal_show_module(int module);
// Listed module whose workspace shows this module's page: itself when it has a ribbon entry, RePort for the
// Converter lane, and so on. ui::kModuleCount (Home) maps to itself; -1 for an unknown id.
int universal_module_host(int module);
// True while this module's page is on screen in this process (false while the host hibernates).
bool universal_module_showing(int module);
// Preferences > Paths (S3): external tool paths owned by the universal settings. Bound by the
// SettingsPage while application_settings draws; null outside it.
struct PreferencePathsHost
{
    std::string *python = nullptr;             // the chosen one, empty while RUT chooses
    const std::string *python_found = nullptr; // the one in use
    bool *backups = nullptr;                   // keep a backup of each install
    std::function<std::string *(const char *key)> dep;
    std::function<std::string(bool folder)> pick;
    std::function<void()> save;
};
const PreferencePathsHost *preference_paths_host();
void set_preference_paths_host(const PreferencePathsHost *host);
bool universal_capture_ready();
void universal_navigation();
bool universal_modules_collapsed();
void universal_toggle_modules();
void universal_show_module_grid();
bool universal_project_status(bool &openJobs);
bool universal_tools_active();
bool universal_reshader_compact();
bool universal_reshader_pending();
// True while the captured page still loads what it shows (--ui-capture waits for it).
bool universal_capture_loading();
bool universal_atlas_status(float height);
bool universal_camo_status(float height);
bool universal_map_editor_active();
bool universal_compact_studio();
// True in the host process while the embedded ReBuild is the active module (ui_hibernate.hpp).
bool universal_host_hibernating();
// Shared compact map menu for the live host and offscreen layout preview.
void universal_map_menu();
// Offscreen previews perform drawing only, never queued background work.
void universal_set_map_preview(bool enabled);
bool universal_drop_files(const std::vector<std::string> &paths);
void universal_preview();
void universal_open();
// map-editor process mode: ReBuild owns the whole window.
void universal_open_map_editor();
void universal_selection(const std::string &request);
struct Package;
void universal_rui_packages(std::shared_ptr<const std::vector<Package>> packages);
void universal_decompile_rui(const std::string &package, const std::string &asset);
// ReSearch -> ReIgnite handoff: package path + asset GUID (hex) resolved in the shared
// ReSearch package set (universal_rui_packages).
// part: Asset::part, the effect of a particle file that is shown first.
void universal_edit_efct(const std::string &package, const std::string &asset_guid, std::uint32_t part = 0);
// UI-thread completion hooks for native producers which do not use the worker.
void universal_record_outputs(const std::string &module, const std::string &action,
                              const std::vector<std::string> &inputs, const std::vector<std::string> &outputs,
                              int exit_code = 0, const std::string &captured_project = {});
// Package loading for an editor document keeps the editor workspace active.
void universal_add_map_providers(std::vector<std::string> paths);
// Any module that previews game assets through the shared map asset loader (models, thumbnails, effects) asks for
// it each frame it needs it; the app then mounts the ReSearch package set into that loader as it does for ReBuild.
void universal_want_game_assets();
bool universal_game_assets_wanted(); // asked this frame or the previous one
bool universal_append_map_providers();
std::string universal_pick_game_install();
void universal_save_game_install(std::string path);
// The game that is built for (foundation/target_game.hpp): chooses it with its own folder, which is found by itself. False
// when it is not installed; it is the chosen one all the same.
bool universal_choose_game(std::string_view id);
void universal_keep_game_folder(const std::string &path); // remembers it for the game it holds; changes no choice
std::string universal_game_folder(const target_games::Target &game); // its saved folder, else the installed game
std::string universal_find_game(const target_games::Target &game);   // the installed game
std::string universal_game_label(); // name of the game that counts here
// Once a frame: follows a choice made in another window of RUT, and takes a chosen game that was installed meanwhile.
void universal_follow_game();
// The folder of the game before and of the game now, once after each change.
std::optional<std::pair<std::filesystem::path, std::filesystem::path>> universal_take_game_move();
// The choice in the menu bar: what it takes of the width, and the control. True: the folders are asked for.
float universal_game_choice_width();
// Once a frame while a project or map is open: asks what to do when it was made for another game than the chosen one.
// `file` is the JSON file that remembers it, `what` its name in a sentence ("project"), `changed` runs after it was changed.
void universal_ask_game_of(const std::filesystem::path &file, const char *what, const std::function<void()> &changed);
bool universal_game_choice();
void universal_game_settings(const std::function<std::string()> &pick_folder); // its rows on the Settings page
// Finds and saves the game folder when none is saved or the saved one is gone. Every start does this first.
void universal_find_game_install();
// setup [--game FOLDER] [--python FILE]: checks and saves them, then shows what RUT uses.
int universal_setup(const std::vector<std::string> &args);
// Asks for the game folder when none is saved and none is found on this PC. Drawn before the next window is placed.
void universal_game_folder_prompt();
// chosen: of the chosen game only its folder, and also the folders the user chose for the source games.
std::vector<std::string> universal_game_candidates(bool chosen = true);
void universal_queue_map_providers(std::vector<std::string> paths);
// nullopt: nothing queued; a (possibly empty) list: mount exactly these providers (replace unless appending).
std::optional<std::vector<std::string>> universal_take_map_providers();
std::vector<std::string> universal_take_preview_files();
void universal_set_research_busy(bool busy, bool opening_packages = false, std::size_t done = 0,
                                  std::size_t total = 0);
bool universal_map_packages_pending();
// Packages opened so far in the current open; both 0 when nothing is being opened.
void universal_map_package_progress(std::size_t &done, std::size_t &total);
void universal_shutdown();
// Exit path: persists module state and finishes in-flight document saves, ends child editors and cancels module
// jobs; memory teardown is left to process exit.
void universal_persist_for_exit();
}
