#pragma once
// Application-wide keyboard shortcut registry. Every RUT module looks its shortcuts up here by stable id,
// so users can rebind them, save overrides and exchange presets.
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace rsr::keys
{
enum Flags : unsigned
{
    BlockWhileTyping = 1u, // ignored while an ImGui text field has keyboard focus
    BlockWhileActive = 2u, // ignored while an ImGui item is active (dragging a slider and so on)
    Reserved = 4u,         // shown in the settings page but cannot be rebound
    Hold = 8u // held action: extra modifiers in tolerate_mods (and tolerate_from's modifiers) do not block it
};
struct Action
{
    std::string id, label, module, scope;
    std::vector<std::string> defaults; // chords such as "Ctrl+Shift+S", "MouseRight", "Shift+WheelUp"; empty = unbound
    unsigned flags = 0;
    int tolerate_mods = 0;     // ImGuiMod_* mask
    std::string tolerate_from; // action whose bound modifiers are also tolerated (e.g. a boost key)
};
struct Chord
{
    int key = 0, mods = 0, wheel = 0;
    bool operator==(const Chord &) const = default;
};
struct Preset
{
    std::string_view name, json;
};
struct Report
{
    std::vector<std::string> unknown, invalid, conflicts;
    int applied = 0;
    std::string error;
    bool ok() const { return error.empty(); }
};

// Registry. Built-in actions of every RUT module are registered on first use.
void register_action(Action action);
const std::vector<Action> &actions();
int find(std::string_view id);
// Scopes: actions are live unless their scope is contextual; contextual scopes must be activated each frame.
// Scopes overlap (for conflicts) when equal, prefix-related at a dot, either is "global", or declared overlapping.
void declare_scope(std::string_view scope, bool contextual, std::vector<std::string> overlaps = {});
void set_scope(std::string_view scope, bool active);
bool scopes_overlap(std::string_view a, std::string_view b);

// Queries: cost is one hash lookup plus a check of each binding.
bool pressed(std::string_view id, bool repeat = false);
bool down(std::string_view id);
// Bound modifiers/key physically held, independent of scope, focus or extra modifiers (for click modifiers).
bool held(std::string_view id);
float wheel(std::string_view id);        // positive amount when bound to WheelUp/WheelDown and active, else 0
std::string label(std::string_view id);  // primary binding ("" when unbound), for menus and tooltips
std::string labels(std::string_view id); // all bindings joined by ", " ("Unbound" when none)
std::string hint(std::string_view text, std::string_view id); // "text (Ctrl+S)", or just text when unbound

// Bindings.
bool parse(std::string_view text, Chord &out);
std::string format(Chord chord);
const std::vector<Chord> &bindings(std::string_view id);
std::vector<Chord> defaults(std::string_view id);
bool set_bindings(std::string_view id, std::vector<Chord> chords, std::string &error);
bool set_binding_text(std::string_view id, std::string_view chords, std::string &error); // "Ctrl+Z, Ctrl+Shift+Z"
void reset(std::string_view id);
void reset_all();
std::vector<std::string> conflicts(std::string_view id); // other actions sharing a chord in an overlapping scope
std::vector<std::pair<std::string, std::string>> all_conflicts();

// Persistence: overrides of the RUT defaults only, JSON in the settings folder.
void set_user_file(std::filesystem::path path); // loads it now; later changes save to it
const std::filesystem::path &user_file();
bool user_file_existed();
bool save_user(std::string &error);
bool load_user(std::string &error);
std::string export_json(std::string_view name); // full bindings, usable as a preset
Report import_json(std::string_view json);      // resets to RUT defaults, then applies the preset's entries
bool export_file(const std::filesystem::path &path, std::string_view name, std::string &error);
Report import_file(const std::filesystem::path &path);
std::vector<Preset> builtin_presets();
const std::string &active_preset();
// Maps an action id saved under a former module name (bindings, presets, palette state) to its current id.
std::string current_action_id(std::string id);
// Runs an action from code (command palette): the first frame that queries pressed(id) within `seconds`
// sees it pressed (every query in that frame), regardless of focus, typing or scope.
void trigger(std::string_view id, double seconds = 2.0);
bool trigger_pending();
// True when another action's pressed() consumed one of id's key chords this frame (fallback bindings such as
// the palette's Space yield to a module that uses the same key).
bool chord_claimed(std::string_view id);
// A module that reads a key straight from ImGui claims it, so fallback actions (the palette) leave it alone.
void claim_chord(int chord); // an ImGuiKeyChord
// Block every shortcut this frame and the next (used while capturing a new binding).
void suspend_frame();
bool capturing();

// Settings page contents. module_filter preselects a module ("" shows all).
void draw_settings(std::string_view module_filter = "");
int self_test(); // headless; returns 0 on success, prints JSON
}
