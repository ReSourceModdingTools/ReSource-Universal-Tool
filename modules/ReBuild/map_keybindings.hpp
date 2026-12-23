#pragma once
// ReBuild shortcut helpers: thin wrappers over the application-wide registry (rsr/keybindings.hpp).
// Ids here omit the "rebuild." prefix, e.g. shortcut_pressed("edit.undo") queries "rebuild.edit.undo".
#include <string>
#include <string_view>
namespace rsr::map
{
// Register before the host's first NewFrame: also imports bindings saved in the legacy ImGui INI section.
void initialize_map_keybindings();
// Set before evaluating viewport input; flags are valid only for this frame.
void map_shortcuts_set_context(bool viewport_active, bool flying = false);
// Modal move/rotate keys (axis/plane locks, confirm, cancel): live only while a modal edit runs.
void map_shortcuts_set_modal(bool active);
// Activates a contextual sub-scope for this frame, e.g. "viewport.clip" -> "rebuild.viewport.clip".
void map_shortcuts_set_scope(std::string_view scope, bool active);
bool shortcut_pressed(std::string_view action, bool repeat = false);
bool shortcut_down(std::string_view action);
// Bound modifier or key physically held (click and drag modifiers such as "select.toggle").
bool shortcut_held(std::string_view action);
std::string shortcut_label(std::string_view action);
// "text (chord)" for tooltips; just text when unbound.
std::string shortcut_hint(std::string_view text, std::string_view action);
// Positive wheel amount for an action bound to WheelUp / WheelDown; zero otherwise.
float shortcut_wheel(std::string_view action);
// Contents only: parent opens its preferred settings window/menu.
void draw_map_keybindings_settings();
}
