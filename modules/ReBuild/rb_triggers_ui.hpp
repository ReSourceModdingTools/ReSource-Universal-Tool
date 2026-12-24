#pragma once
#include "formats/rb_triggers_io.hpp"
#include "modules/ReBuild/rb_triggers_flags.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"

namespace rsr::map::rb_triggers
{
inline void spawn_bits(MapTriggerDesignerState &state)
{
    auto field = state.draft.properties.find("spawnflags");
    if (field == state.draft.properties.end() || !ImGui::TreeNode("Spawn flag bits"))
        return;
    auto &text = field->second;
    unsigned mask{};
    auto end = text.data() + text.size();
    auto r = std::from_chars(text.data(), end, mask);
    if (r.ec == std::errc{} && r.ptr == end && mask <= 2147483647u)
    {
        ImGui::TextWrapped("Masks are decimal. Unknown bits are preserved. Legacy actor tests depend on filter mode.");
        if (const auto *note = trigger_profile().note(state.draft.classname); note && !note->spawnflags_note.empty())
            ImGui::TextWrapped("%.*s", int(note->spawnflags_note.size()), note->spawnflags_note.data());
        for (unsigned bit = 0; bit < 31; ++bit)
        {
            const auto meaning = spawn_meaning(state.draft.classname, bit);
            const auto label = std::to_string(bit) + "  (" + std::to_string(1u << bit) + ")";
            if (ImGui::CheckboxFlags(label.c_str(), &mask, 1u << bit))
            {
                text = std::to_string(mask);
                state.dirty = true;
            }
            ImGui::SameLine();
            const auto shown = meaning.empty() ? Name{"Unknown"} : meaning; // string_view: not NUL-terminated
            ImGui::TextWrapped("%.*s", int(shown.size()), shown.data());
        }
    }
    else
        ImGui::TextWrapped("Enter an integer from 0 to 2147483647.");
    ImGui::TreePop();
}
inline void connections(MapTriggerDesignerState &state)
{
    auto &draft = state.draft;
    const auto &c = draft.classname;
    if (!client_class(c) && ImGui::TreeNode("GUID links"))
    {
        ImGui::InputText("Link suffix", &state.trigger_link_suffix);
        const auto key = std::string(rb_entity_semantics_s3().link.prefix) + state.trigger_link_suffix;
        ImGui::BeginDisabled(!link_key(c, key) || draft.properties.contains(key));
        if (ImGui::Button("Add GUID link"))
        {
            draft.properties.emplace(key, "");
            state.trigger_link_suffix.clear();
            state.dirty = true;
        }
        ImGui::EndDisabled();
        for (auto it = draft.properties.begin(); it != draft.properties.end();)
        {
            if (!link_key(c, it->first))
            {
                ++it;
                continue;
            }
            ImGui::PushID(it->first.c_str());
            ImGui::TextUnformatted(it->first.c_str());
            if (ImGui::InputText("Hex GUID", &it->second))
                state.dirty = true;
            if (ImGui::SmallButton("Remove link"))
            {
                it = draft.properties.erase(it);
                state.dirty = true;
            }
            else
                ++it;
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
    if (draft_only(c))
    {
        ImGui::TextWrapped("Server script export uses the center of the bounds. Cylinder origin Z can override its "
                           "height reference. Supply gameplay callbacks and heavy trigger behavior in your script.");
        std::string script;
        if (server_script(draft, script))
        {
            if (ImGui::Button("Copy server script"))
                ImGui::SetClipboardText(script.c_str());
            if (ImGui::TreeNode("Preview server script"))
            {
                ImGui::TextUnformatted(script.c_str());
                ImGui::TreePop();
            }
        }
        else
            ImGui::TextWrapped("%s", script.c_str());
    }
    if (const auto *note = trigger_profile().note(c); note && !note->io_note.empty())
        ImGui::TextWrapped("%.*s", int(note->io_note.size()), note->io_note.data());
    if (!ImGui::TreeNodeEx("Inputs and outputs", draft.outputs.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (auto *cls = rb_find_entity_s3(c))
    {
        std::string inputs;
        for (const auto &f : cls->fields)
            if (f.is_input())
            {
                if (!inputs.empty())
                    inputs += ", ";
                inputs += f.name;
            }
        ImGui::TextWrapped("Inputs  %s", inputs.c_str());
    }
    else
        ImGui::TextWrapped("No verified server inputs for this client class.");
    ImGui::TextWrapped(
        "Use target,input,parameter,delay,count. Target names and input compatibility require runtime verification.");
    auto choose = [&](std::string *key) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##event", key ? key->c_str() : "Add output..."))
        {
            for (auto event : event_names())
                if (output(c, event) && ImGui::Selectable(std::string(event).c_str(), key && *key == event))
                {
                    if (key)
                        *key = event;
                    else
                        draft.outputs.emplace_back(event, "example_target,Enable,,0,-1");
                    state.dirty = true;
                }
            ImGui::EndCombo();
        }
    };
    int remove = -1;
    for (int i = 0; i < int(draft.outputs.size()); ++i)
    {
        auto &[key, value] = draft.outputs[i];
        ImGui::PushID(i);
        choose(&key);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##connection", &value))
            state.dirty = true;
        if (ImGui::SmallButton("Remove output"))
            remove = i;
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        draft.outputs.erase(draft.outputs.begin() + remove);
        state.dirty = true;
    }
    choose(nullptr);
    ImGui::TreePop();
}
}
