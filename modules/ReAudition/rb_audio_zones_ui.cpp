#include "formats/map_audio_entities.hpp"
#include "foundation/core.hpp"
#include "engine/ui_kit.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void field(const char *label, std::string &text)
{
    rsr::ui::prop_label(label);
    ImGui::PushID(label);
    ImGui::InputText("##input", &text);
    ImGui::PopID();
}
void wrapped(const char *text)
{
    rsr::ui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().dim);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    rsr::ui::pop_font();
}
bool definitions_editor(Editor &editor, MapAudioPanelState &s, bool can_edit)
{
    namespace kit = rsr::ui;
    auto &p = s.zones;
    bool changed = false;
    std::vector<audio_zones::Definition> rows;
    try
    {
        rows = audio_zones::definitions(editor.document());
    }
    catch (const std::exception &e)
    {
        ImGui::TextWrapped("%s", e.what());
        return false;
    }
    wrapped("Ambient sound made for this map. A soundscape made here is in the list of soundscapes of the Sound tab.");
    kit::prop_label("Edit");
    if (ImGui::BeginCombo("##project", p.original.empty() ? "New soundscape" : p.original.c_str()))
    {
        if (ImGui::Selectable("New soundscape"))
        {
            p.original.clear();
            p.draft = {};
        }
        for (const auto &row : rows)
            if (ImGui::Selectable(row.name.c_str()))
            {
                p.original = row.name;
                p.draft = row;
                p.revision = editor.revision();
            }
        ImGui::EndCombo();
    }
    field("Name", p.draft.name);
    if (!p.installed.empty())
        kit::prop_label("Start from");
    if (!p.installed.empty() && ImGui::BeginCombo("##copy", "A soundscape of the game"))
    {
        for (const auto &row : p.installed)
        {
            if (ImGui::Selectable(row.name.c_str()))
            {
                p.draft.mix = row.mix;
                p.draft.loop = row.loop;
                p.draft.automatic = row.automatic;
            }
        }
        ImGui::EndCombo();
    }
    field("Loop event", p.draft.loop);
    wrapped("The Miles event that repeats. Optional.");
    if (p.draft.automatic && s.bank && s.event_index < s.bank->assets.size() &&
        kit::secondary_button("Use the event selected in the bank file", kit::Icon::Check, {-FLT_MIN, 0}))
        p.draft.loop = s.bank->assets[s.event_index].name;
    kit::prop_label("Automatic DSP");
    ImGui::Checkbox("##automatic", &p.draft.automatic);
    if (!p.draft.automatic)
        wrapped("DSP 0 writes only the DSP setting. Clear the loop event before saving.");
    ImGui::BeginDisabled(!p.draft.automatic);
    field("DSP mix", p.draft.mix);
    ImGui::EndDisabled();
    wrapped("DSP mix goes from 0 to 1. A new name also changes the soundscapes already placed in the map."
            " Use a name no other soundscape has.");
    const bool exists = !p.original.empty();
    const bool conflict = std::any_of(p.stock.begin(), p.stock.end(),
                                      [&](const auto &name) { return lower(name) == lower(p.draft.name); });
    if (conflict)
        ImGui::TextWrapped("The game already has a soundscape with this name. Choose another name.");
    const bool save = kit::secondary_button(exists ? "Save soundscape" : "Create soundscape", kit::Icon::Check,
                                            {-FLT_MIN, 0}, can_edit && !conflict);
    const bool remove = exists && kit::secondary_button("Remove soundscape", kit::Icon::Trash, {-FLT_MIN, 0}, can_edit);
    if (save || remove)
    {
        const auto before = editor.revision();
        const auto old = p.original;
        changed = audio_zones::update(editor, p, remove, s.status);
        if (changed)
        {
            if (audio_role_is(s.draft.classname, AudioRole::Soundscape) && !old.empty())
                for (auto &[key, v] : s.draft.properties)
                    if (key == "soundscape" && lower(v) == lower(old))
                        v = remove ? std::string{} : p.draft.name;
            if (s.inspected && s.revision == before)
                s.revision = editor.revision();
            if (remove)
                p.draft = {};
            p.original = p.draft.name;
            p.revision = editor.revision();
            s.status = remove ? "Removed the soundscape." : "Saved the soundscape.";
        }
    }
    return changed;
}
}

bool draw_audio_zones(Editor &editor, MapAudioPanelState &s, bool can_edit)
{
    namespace kit = rsr::ui;
    ImGui::PushID("rb_audio_zones");
    auto &p = s.zones;
    bool changed = false;
    if (kit::section_header("Soundscapes of this map", -1, false))
        changed = definitions_editor(editor, s, can_edit);
    if (kit::section_header("Listener test", -1, false))
    {
        wrapped("What a listener at 1 position hears from the soundscape volumes of the saved map.");
        kit::prop_label("Position");
        if (ImGui::InputFloat3("##listener", p.listener))
            p.report.clear();
        if (kit::secondary_button("Calculate", kit::Icon::Play, {-FLT_MIN, 0}))
        {
            try
            {
                p.report = audio_zones::preview(editor.document(), {p.listener[0], p.listener[1], p.listener[2]},
                                                p.environments);
            }
            catch (const std::exception &e)
            {
                p.report = e.what();
            }
            p.report_revision = editor.revision();
        }
        if (p.report_revision == editor.revision() && !p.report.empty())
            ImGui::TextWrapped("%s", p.report.c_str());
        wrapped("Assumes that every volume is active. A sound rises by up to 0.5 per second and falls by up to 0.25 per "
                "second. Moving volumes, playback and older environment names are left out.");
    }
    if (kit::section_header("Lists read from the game", -1, false))
    {
        field("Folder", p.folder);
        wrapped("Empty reads the installed game. A scripts/audio folder of another game or mod can be used instead.");
        if (kit::secondary_button(p.folder.empty() ? "Read the game's lists again" : "Read this folder",
                                  kit::Icon::Refresh, {-FLT_MIN, 0}, !s.library_job.valid()))
            read_audio_library(s);
        for (const auto &problem : s.library.problems)
            ImGui::TextWrapped("%s", problem.c_str());
        if (!s.library_job.valid() && (!p.environments.empty() || !p.stock.empty()))
            ImGui::TextWrapped("%zu environments and %zu soundscapes from %s", p.environments.size(), p.stock.size(),
                               path_text(s.library.folder).c_str());
    }
    ImGui::PopID();
    return changed;
}
}
