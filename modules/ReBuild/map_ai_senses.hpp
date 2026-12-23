#pragma once
// What the selected NPCs see and hear, drawn in the viewport: the sight cone of 1 state from the NPC's effective
// settings (this map's changes first, then the game's files, then the engine default) and, for a chosen sound
// radius, the range at which the NPC hears it. Keys: foundation/profiles/ai/senses.json. Defaults: schema.json there.
#include "map_editor_internal.hpp"

namespace rsr::map_editor_detail
{
void draw_ai_senses_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size);
// Panel rows for a selected NPC: state picker, the values in use, sound radius. Draws nothing for other entities.
void draw_ai_senses_panel(const State &s, ObjectId id);
// The settings profile an NPC entity uses; empty for other entities and while the game data loads.
std::string ai_settings_name(const Entity &e);
// Values the AI data panel shows for 1 profile (lower-case keys): unsaved edits win over this map's changes, values
// saved to a mod come after them. The overlay uses them at once.
struct AiSettingsPreview
{
    std::string profile;
    std::unordered_map<std::string, std::string> edits, mod;
};
AiSettingsPreview &ai_settings_preview();
} // namespace rsr::map_editor_detail
