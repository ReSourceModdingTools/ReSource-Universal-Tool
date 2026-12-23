// App-wide command palette and command registry (ui3 S1 + ui1 WP4).
// One palette for every RUT module, opened by the keybinding action app.command_palette (default Space when no
// text field, active item or viewport navigation owns the key, plus F3; rebindable in Keyboard Shortcuts).
// Sources: every keybinding-registry action, modules, panels, settings with live values, assets and recent.
// Modules add entries once (or whenever their set changes); the palette keeps a prebuilt lowercase index,
// searches only on keystrokes and draws clipped rows, so it costs nothing while closed.
#pragma once
#include "engine/ui_kit.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::ui::palette
{
enum class Kind : std::uint8_t
{
    Recent,
    Tool,
    Command,
    Panel,
    Setting,
    Module,
    Asset,
    Count
};
const char *kind_name(Kind kind);

struct Entry
{
    std::string id;       // stable id (recent and pin key); adding the same id replaces the entry
    std::string label;    // short text, searched and shown
    std::string group;    // where it lives ("ReBuild", "View", "Preferences"), searched as metadata
    std::string keywords; // extra search words, not shown
    std::string action;   // keybinding action: its shortcut is shown, and run() defaults to keys::trigger(action)
    std::string context;  // "" = always listed; else listed (and ranked first) only while set_context(context) is live
    Kind kind = Kind::Command;
    Icon icon = Icon::None;
    std::function<void()> run;
    std::function<bool()> enabled; // optional; disabled rows are dim and do not run
    std::function<void(char *text, int size)>
        value;                          // optional live value ("On", "Studio"); written into a fixed buffer
    bool keep_open = false;             // Enter applies in place (toggle settings)
    std::function<void()> open_panel;   // Ctrl+Enter reveals the owning controls
    std::function<bool()> current_mode; // priority within Tools
};
void add(Entry entry);
void remove(std::string_view id);
void remove_prefix(std::string_view prefix);
bool run(std::string_view id); // runs an entry by id (header pins); false when unknown or disabled

// A module calls this every frame it is visible ("rebuild"); entries of a context that was ever set are
// listed only while it is live, and rank first then.
void set_context(std::string_view context);
// The shell opens modules (universal.cpp registers it once).
void set_module_opener(void (*open)(Module module));

// Quick-open over the loaded asset index. Copy-cheap; the shell sets it each frame. The palette rebuilds its
// lowercase name index only when revision or count change and the palette searches assets.
struct AssetSource
{
    const void *revision = nullptr;
    std::size_t count = 0;
    void *user = nullptr;
    std::string (*name)(void *user, std::size_t index) = nullptr;
    std::string (*type)(void *user, std::size_t index) = nullptr;
    void (*open)(void *user, std::size_t index) = nullptr;
};
void set_assets(const AssetSource &source);
// Active editor supplies this each frame. @ falls back to assets outside an editor.
void set_entities(const AssetSource &source, std::uint64_t revision, void (*inspect)(void *, std::size_t));

void open(std::string_view query = {});
void close();
bool is_open();
// Pins (Alt+Enter in the palette) for module headers: ids in pin order; draw with run(id).
const std::vector<std::string> &pins();
// Recent and pins persist next to the keybindings file unless set here ("" disables).
void set_state_file(std::string path);

// Once per ImGui frame after the module UI: handles app.command_palette and draws the palette when open.
void frame();
// An explicit search button can host results in a panel. Keyboard opens always overlay the viewport.
void open_docked();
bool wants_dock();
void dock_for_frame(ImVec2 pos, ImVec2 size);
// Headless: registry, fuzzy search timing, Space/F3 gating, run and trigger, zero steady allocations; PNG optional.
void self_test(const char *png_path = nullptr);
}
