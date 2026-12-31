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
void assign(MapAudioPanelState &s, std::string_view key, const std::string &value)
{
    s.dirty = true;
    for (auto &[k, v] : s.draft.properties)
        if (k == key)
        {
            v = value;
            return;
        }
    s.draft.properties.emplace_back(key, value);
}
void field(const char *label, std::string &text)
{
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    ImGui::PushID(label);
    ImGui::InputText("##input", &text);
    ImGui::PopID();
}
}

bool draw_audio_zones(Editor &editor, MapAudioPanelState &s, bool can_edit)
{
    const auto &cls = s.draft.classname;
    const bool point = cls == "env_soundscape" || cls == "env_soundscape_triggerable";
    const bool environment = cls == "trigger_soundscape" || cls == "ambient_generic";
    if (!point && !environment && cls != "env_soundscape_proxy")
        return false;
    if (!rsr::ui::section_header("Map soundscapes and listener test", -1, false))
        return false;
    ImGui::PushID("rb_audio_zones");
    auto &p = s.zones;
    bool changed = false;
    field("Read the game's lists from another scripts/audio folder", p.folder);
    ImGui::BeginDisabled(s.library_job.valid());
    if (ImGui::Button(p.folder.empty() ? "Read the game's lists again" : "Read this folder"))
        read_audio_library(s);
    ImGui::EndDisabled();
    for (const auto &problem : s.library.problems)
        ImGui::TextWrapped("%s", problem.c_str());
    if (!s.library_job.valid() && (!p.environments.empty() || !p.stock.empty()))
        ImGui::TextWrapped("%zu environments and %zu soundscapes from %s", p.environments.size(), p.stock.size(),
                           path_text(s.library.folder).c_str());
    if (cls == "trigger_soundscape")
    {
        ImGui::TextWrapped(
            "Higher priority wins. At equal priority the smaller sum of box dimensions wins for environments. Fade distance affects events. The client uses play_event first, then soundscape_name.");
        for (const auto &[key, value] : s.draft.properties)
            if ((key == "play_event" || key == "environment" || key == "soundscape_name" || key == "soundscape" ||
                 key == "targetname") &&
                value.size() > 63)
                ImGui::TextWrapped("%s is too long: the game reads the first 63 characters. Use a shorter name.", key.c_str());
        if (ImGui::TreeNode("Listener preview"))
        {
            ImGui::TextWrapped(
                "Saved static boxes, assuming all active. Event targets rise by up to 0.5 per second and fall by up to 0.25 per second. Playback and legacy environment fallbacks are excluded.");
            if (ImGui::InputFloat3("Listener XYZ", p.listener))
                p.report.clear();
            if (ImGui::Button("Calculate target gains"))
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
            ImGui::TreePop();
        }
    }
    if (cls == "env_soundscape_proxy")
        ImGui::TextWrapped("Use the main point's entity name for the proxy target.");
    std::vector<audio_zones::Definition> rows;
    try
    {
        rows = audio_zones::definitions(editor.document());
    }
    catch (const std::exception &e)
    {
        ImGui::TextWrapped("%s", e.what());
        ImGui::PopID();
        return false;
    }
    ImGui::TextUnformatted("Project scripts");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##project", p.original.empty() ? "New definition" : p.original.c_str()))
    {
        if (ImGui::Selectable("New definition"))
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
    if (point && !p.original.empty() && ImGui::Button("Use saved name on point"))
        assign(s, "soundscape", p.original);
    if (!p.installed.empty() && ImGui::BeginCombo("##copy", "Copy installed settings into draft"))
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
    field("Definition name", p.draft.name);
    ImGui::Checkbox("Automatic DSP", &p.draft.automatic);
    if (!p.draft.automatic)
        ImGui::TextWrapped("DSP 0 writes only the DSP setting. Clear the loop before saving.");
    ImGui::BeginDisabled(!p.draft.automatic);
    field("Automatic DSP mix (0 to 1)", p.draft.mix);
    ImGui::EndDisabled();
    field("Loop event (optional)", p.draft.loop);
    if (p.draft.automatic && s.bank && s.event_index < s.bank->assets.size() &&
        ImGui::Button("Use selected Miles event as loop"))
        p.draft.loop = s.bank->assets[s.event_index].name;
    ImGui::TextWrapped(
        "Saving updates the project. Renames update placed points. Compile writes a script for this map; the game's own list stays as it is. Use a name no other soundscape has.");
    const bool exists = !p.original.empty();
    const bool conflict = std::any_of(p.stock.begin(), p.stock.end(),
                                      [&](const auto &name) { return lower(name) == lower(p.draft.name); });
    if (conflict)
        ImGui::TextWrapped("This name occurs in the installed script. Choose a unique name.");
    ImGui::BeginDisabled(!can_edit || conflict);
    const bool save = ImGui::Button(exists ? "Update definition" : "Create definition");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!can_edit || !exists);
    const bool remove = ImGui::Button("Remove unused definition");
    ImGui::EndDisabled();
    if (save || remove)
    {
        const auto before = editor.revision();
        const auto old = p.original;
        changed = audio_zones::update(editor, p, remove, s.status);
        if (changed)
        {
            if (point && !old.empty())
                for (auto &[key, v] : s.draft.properties)
                    if (key == "soundscape" && lower(v) == lower(old))
                        v = remove ? std::string{} : p.draft.name;
            if (s.inspected && s.revision == before)
                s.revision = editor.revision();
            if (remove)
                p.draft = {};
            p.original = p.draft.name;
            p.revision = editor.revision();
            s.status = remove ? "Removed soundscape definition." : "Saved soundscape definition.";
        }
    }
    ImGui::PopID();
    return changed;
}
}
