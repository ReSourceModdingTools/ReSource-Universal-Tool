// Original trigger browser / designer. No runtime entity is synthesized here.
#include "modules/ReBuild/rb_triggers_ui.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>

namespace rsr::map
{
namespace
{
bool matches(std::string_view text, std::string_view search)
{
    return std::search(text.begin(), text.end(), search.begin(), search.end(), [](unsigned char a, unsigned char b) {
               return std::tolower(a) == std::tolower(b);
           }) != text.end();
}
void heading(const char *label)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored({0.36f, 0.78f, 0.94f, 1}, "%s", label);
}
void help(std::string_view text)
{
    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
struct ScopedId
{
    explicit ScopedId(const char *label) { ImGui::PushID(label); }
    ~ScopedId() { ImGui::PopID(); }
};
struct ScopedTable
{
    bool active{};
    ~ScopedTable()
    {
        if (active)
            ImGui::EndTable();
    }
};
void apply_template(MapTriggerDesignerState &state, std::string_view id, bool approved)
{
    std::string error;
    if (request_trigger_template(state, id, approved, error) == TriggerTemplateApplyResult::Failed)
        state.status = error;
}
}
TriggerDesignerAction draw_map_trigger_designer(MapTriggerDesignerState &state, bool can_place,
                                                std::string_view placement_status)
{
    const char *phase = "begin";
    try
    {
        TriggerDesignerAction action = TriggerDesignerAction::None;
        ScopedId panel_id("trigger-browser-designer");
        ImGui::TextColored({0.36f, 0.78f, 0.94f, 1}, "Trigger browser / designer");
        ImGui::TextWrapped(
            state.editing_entity
                ? "Editing a placed trigger. Change its bounds or behavior, then apply once to update the existing "
                  "object."
                : "Choose a template, position its preview, then add it to your map.");
        heading("1. Choose a trigger");
        ImGui::SetNextItemWidth(-1);
        const auto *selected_class = find_trigger_class(state.draft.classname);
        const TriggerTemplateSpec *active_template = nullptr;
        for (const auto &item : trigger_templates())
            if (item.id == state.active_template)
                active_template = &item;
        if (ImGui::BeginCombo("##trigger-template", active_template  ? active_template->label.data()
                                                    : selected_class ? selected_class->label.data()
                                                                     : "Choose a trigger"))
        {
            for (const auto &item : trigger_templates())
            {
                if (ImGui::Selectable(item.label.data(), state.active_template == item.id))
                    apply_template(state, item.id, false);
                help(item.description);
            }
            ImGui::EndCombo();
        }
        if (active_template)
            ImGui::TextWrapped("%s", active_template->description.data());
        if (selected_class)
            for (const auto &field : selected_class->fields)
                if (field.kind == TriggerFieldKind::FlagList)
                {
                    auto value = state.draft.properties.find(std::string(field.key));
                    if (value == state.draft.properties.end())
                        continue;
                    ScopedId flag_id(field.key.data());
                    ImGui::TextWrapped("%s", field.label.data());
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::InputText("##primary-flag", &value->second))
                        state.dirty = true;
                    help(field.description);
                }
        heading("2. Position the preview");
        ImGui::TextWrapped(
            "New previews start where you are looking. Drag the colored X/Y/Z arrows to move them; grid snapping "
            "applies.");
        if (ImGui::Button("Move preview to view", {-1, 0}))
            action = TriggerDesignerAction::MovePreviewToView;
        help(
            "Move the bottom center to the surface under the center of the viewport, or 256 units ahead when no "
            "surface is hit.");
        if (ImGui::Button("Frame preview", {-1, 0}))
            action = TriggerDesignerAction::FramePreview;
        heading(state.editing_entity ? "3. Apply to the placed trigger" : "3. Add to your map");
        std::string validation;
        bool valid = validate_trigger_draft(state.draft, validation);
        ImGui::BeginDisabled(!can_place || !valid || rb_triggers::draft_only(state.draft.classname));
        ImGui::PushStyleColor(ImGuiCol_Button, {.08f, .38f, .46f, 1});
        if (ImGui::Button(state.editing_entity ? "Apply changes to placed trigger" : "Add trigger to map",
                          {-1, ImGui::GetFontSize() * 2.2f}))
            action = state.editing_entity ? TriggerDesignerAction::UpdatePlaced : TriggerDesignerAction::PlaceDraft;
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        help(state.editing_entity
                 ? "Update this existing volume in one undo step; its entity and brush IDs are preserved."
                 : "Finalize this preview as a selectable map object. Save and build the map normally afterward.");
        ImGui::TextWrapped(
            state.editing_entity
                ? "The placed volume changes only when you apply. Moving the draft preview does not move the existing "
                  "object."
                : "The preview is not part of the map until you click Add trigger to map.");
        if (!valid)
            ImGui::TextWrapped("Fix before adding: %s", validation.c_str());
        else if (!can_place && !placement_status.empty())
            ImGui::TextWrapped("%.*s", int(placement_status.size()), placement_status.data());
        if (!state.status.empty())
            ImGui::TextWrapped("%s", state.status.c_str());
        bool details = ImGui::CollapsingHeader("Volume and behavior settings");
        if (details)
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##trigger-class-search", "Search trigger classes...", &state.search);
            const bool columns = false;
            ScopedTable table{columns};
            phase = "class browser";
            if (columns)
            {
                ImGui::TableSetupColumn("Classes", ImGuiTableColumnFlags_WidthStretch, .36f);
                ImGui::TableSetupColumn("Draft", ImGuiTableColumnFlags_WidthStretch, .64f);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
            }
            ImGui::TextUnformatted("Native S3 trigger classes");
            std::size_t visible = 0;
            for (const auto &item : trigger_catalog())
            {
                if (!state.search.empty() && !matches(item.label, state.search) &&
                    !matches(item.classname, state.search))
                    continue;
                ++visible;
                ScopedId class_id(item.classname.data());
                if (ImGui::Selectable(item.label.data(), state.draft.classname == item.classname))
                {
                    std::string error;
                    if (set_trigger_draft_class(state.draft, item.classname, error))
                    {
                        state.active_template.clear();
                        state.dirty = true;
                        state.status = "Class changed. Only compatible fields and outputs were retained.";
                    }
                    else if (!error.empty())
                        state.status = error;
                }
                help(item.description);
                ImGui::TextDisabled("%s", item.classname.data());
            }
            if (!visible)
                ImGui::TextWrapped("No matching class. Clear the search to see the catalog.");
            if (columns)
                ImGui::TableSetColumnIndex(1);
            phase = "volume draft";
            const auto *spec = find_trigger_class(state.draft.classname);
            heading("Volume draft");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##trigger-label", "Draft name", &state.draft.label))
                state.dirty = true;
            if (spec)
            {
                ImGui::TextWrapped("%s", spec->description.data());
                ImGui::TextDisabled("%s", spec->classname.data());
            }
            else
                ImGui::TextColored({1, .5f, .2f, 1}, "Unsupported class");
            double low[] = {state.draft.minimum.x, state.draft.minimum.y, state.draft.minimum.z},
                   high[] = {state.draft.maximum.x, state.draft.maximum.y, state.draft.maximum.z};
            ImGui::TextUnformatted("Bounds in world units (X / Y / Z)");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputScalarN("##trigger-minimum", ImGuiDataType_Double, low, 3, nullptr, nullptr, "%.3f"))
            {
                state.draft.minimum = {low[0], low[1], low[2]};
                state.dirty = true;
            }
            help("Minimum corner. Draft bounds must have positive extent on all axes.");
            ImGui::TextDisabled("Minimum corner");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputScalarN("##trigger-maximum", ImGuiDataType_Double, high, 3, nullptr, nullptr, "%.3f"))
            {
                state.draft.maximum = {high[0], high[1], high[2]};
                state.dirty = true;
            }
            help("Maximum corner of the trigger volume.");
            ImGui::TextDisabled("Maximum corner");
            phase = "property fields";
            heading("Properties");
            ImGui::TextWrapped(
                "Enable only fields you need. Unchecked fields remain absent; suggested values are not claims about "
                "game defaults.");
            if (spec)
                for (const auto &field : spec->fields)
                {
                    ScopedId field_id(field.key.data());
                    auto found = state.draft.properties.find(std::string(field.key));
                    bool enabled = found != state.draft.properties.end();
                    if (ImGui::Checkbox(field.label.data(), &enabled))
                    {
                        if (enabled)
                            state.draft.properties.emplace(field.key, field.suggested_value);
                        else
                            state.draft.properties.erase(std::string(field.key));
                        state.dirty = true;
                    }
                    help(field.description);
                    if (enabled)
                    {
                        auto &value = state.draft.properties.at(std::string(field.key));
                        ImGui::Indent();
                        if (field.kind == TriggerFieldKind::Boolean)
                        {
                            bool checked = value == "1";
                            if (ImGui::Checkbox("Enabled##value", &checked))
                            {
                                value = checked ? "1" : "0";
                                state.dirty = true;
                            }
                        }
                        else if (field.kind == TriggerFieldKind::Choice)
                        {
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::BeginCombo("##value", value.c_str()))
                            {
                                for (auto choice : field.choices)
                                    if (ImGui::Selectable(choice.data(), value == choice))
                                    {
                                        value = choice;
                                        state.dirty = true;
                                    }
                                ImGui::EndCombo();
                            }
                        }
                        else
                        {
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::InputText("##value", &value))
                                state.dirty = true;
                            if (field.kind == TriggerFieldKind::FlagList && !state.flag_links.empty())
                            {
                                ImGui::SetNextItemWidth(-1);
                                if (ImGui::BeginCombo("##map-flag", "Use a flag from this map..."))
                                {
                                    for (const auto &row : state.flag_links)
                                        if (ImGui::Selectable(row.flag.c_str()))
                                        {
                                            value = row.flag;
                                            state.dirty = true;
                                        }
                                    ImGui::EndCombo();
                                }
                                help(
                                    "Replace this field with one existing shared flag name. Comma-separated lists may "
                                    "also be entered directly.");
                            }
                            if (field.kind == TriggerFieldKind::Integer || field.kind == TriggerFieldKind::Real)
                                ImGui::TextDisabled("Range: %.0f to %.0f", field.minimum, field.maximum);
                        }
                        ImGui::TextDisabled("%s", field.key.data());
                        ImGui::Unindent();
                    }
                    ImGui::Spacing();
                }
            rb_triggers::spawn_bits(state);
            rb_triggers::connections(state);
        } // Volume and behavior settings
        valid = validate_trigger_draft(state.draft, validation);
        phase = "draft validation";
        heading("Templates");
        ImGui::BeginDisabled(!valid);
        if (ImGui::Button("Save trigger draft...", {-1, 0}))
            action = TriggerDesignerAction::SaveDraft;
        ImGui::EndDisabled();
        if (ImGui::Button("Open trigger draft...", {-1, 0}))
            action = TriggerDesignerAction::LoadDraft;
        ImGui::TextDisabled("%s", state.dirty ? "Unsaved draft changes" : "Draft unchanged");
        if (!valid)
            ImGui::TextWrapped("Cannot save: %s", validation.c_str());
        phase = "native readiness";
        heading("Native compilation");
        ImGui::TextColored({1, .69f, .25f, 1}, "Runtime behavior validation pending");
        if (!placement_status.empty())
            ImGui::TextWrapped("%.*s", int(placement_status.size()), placement_status.data());

        for (const auto &item : trigger_templates())
            if ((!state.active_template.empty() && item.id == state.active_template) ||
                (state.active_template.empty() && item.classname == state.draft.classname))
            {
                heading("Profile requirements");
                for (auto requirement : item.requirements)
                    ImGui::TextWrapped("- %s", requirement.data());
                break;
            }
        if (const auto *spec = find_trigger_class(state.draft.classname))
        {
            heading("Class evidence");
            ImGui::TextWrapped("%s", spec->evidence.data());
            ImGui::TextDisabled("Untested in game");
        }
        return action;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Trigger designer draw failed during %s: %s\n", phase, e.what());
        throw std::runtime_error(std::string("Trigger designer ") + phase + ": " + e.what());
    }
}
namespace
{
std::filesystem::path draft_dialog(bool save, const std::filesystem::path &existing, std::string &error)
{
    std::array<wchar_t, 32768> path{};
    auto initial = existing.wstring();
    if (initial.size() < path.size())
        std::copy(initial.begin(), initial.end(), path.begin());
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = DWORD(path.size());
    dialog.lpstrTitle = save ? L"Save trigger draft (not a compiled map entity)" : L"Open trigger draft";
    dialog.lpstrFilter = L"ReSource trigger draft (*.rtrigger)\0*.rtrigger\0\0";
    dialog.lpstrDefExt = L"rtrigger";
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))
        return std::filesystem::path(path.data());
    auto code = CommDlgExtendedError();
    if (code)
        error = "Draft file dialog failed (Windows error " + std::to_string(code) + ")";
    return {};
}
void open_draft(MapTriggerDesignerState &state)
{
    std::string error;
    auto path = draft_dialog(false, {}, error);
    if (path.empty())
    {
        if (!error.empty())
            state.status = error;
        return;
    }
    TriggerDraft next;
    if (!read_trigger_draft_file(path, next, error))
    {
        state.status = "Open failed: " + error;
        return;
    }
    state.draft = std::move(next);
    state.active_template.clear();
    state.editing_entity = 0;
    state.editing_revision = 0;
    state.draft_path = std::move(path);
    state.dirty = false;
    state.status = "Opened trigger draft. It has not been placed in the map.";
}
}
TriggerDesignerAction draw_map_trigger_designer_panel(MapTriggerDesignerState &state, bool can_place,
                                                      std::string_view placement_status, Editor *editor, bool can_edit)
{
    auto edit_selected = [&](ObjectId selected) {
        TriggerDraft next;
        ObjectId identity{};
        std::string error;
        if (!editor || !read_placed_trigger(editor->document(), selected, next, identity, error))
        {
            state.status = "Cannot edit selected trigger: " + error;
            return;
        }
        state.draft = std::move(next);
        state.editing_entity = identity;
        state.editing_revision = editor->revision();
        state.active_template.clear();
        state.draft_path.clear();
        state.dirty = false;
        ++state.template_generation;
        state.status = "Loaded placed trigger " + std::to_string(identity) +
                       ". Apply changes updates this object without creating a duplicate.";
    };
    if (editor)
    {
        if (state.flag_links_revision != editor->revision())
        {
            std::vector<TriggerFlagConnection> next;
            std::string error;
            if (inspect_trigger_flag_connections(editor->document(), next, error))
                state.flag_links = std::move(next);
            else
                state.flag_links.clear();
            state.flag_links_error = error;
            state.flag_links_revision = editor->revision();
        }
        heading("Edit an existing trigger");
        ImGui::BeginDisabled(!can_edit || editor->selection().size() != 1);
        if (ImGui::Button("Edit selected trigger", {-1, 0}))
        {
            if (state.dirty)
            {
                state.pending_edit = editor->selection().front();
                ImGui::OpenPopup("Replace current trigger draft?");
            }
            else
                edit_selected(editor->selection().front());
        }
        ImGui::EndDisabled();
        help(
            "Select one placed trigger in the scene or Scene Outline, then load its exact compiled box and supported "
            "properties here.");
        if (ImGui::BeginPopupModal("Replace current trigger draft?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextWrapped(
                "Loading the selected trigger replaces your unsaved draft. The map is unchanged until Apply.");
            if (ImGui::Button("Load selected trigger"))
            {
                edit_selected(state.pending_edit);
                state.pending_edit = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Keep draft"))
            {
                state.pending_edit = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (state.editing_entity)
        {
            ImGui::Text("Editing trigger #%llu", static_cast<unsigned long long>(state.editing_entity));
            if (ImGui::Button("Finish editing / new draft", {-1, 0}))
            {
                state.editing_entity = 0;
                state.editing_revision = 0;
                state.status = "Editing finished. The current draft can be added as a new trigger.";
            }
        }
    }
    bool stale = editor && state.editing_entity && state.editing_revision != editor->revision();
    const auto reason = stale ? std::string_view("Map changed. Reload the selected trigger before applying changes.")
                              : placement_status;
    auto action = draw_map_trigger_designer(state, can_place && can_edit && !stale, reason);
    if (editor && ImGui::CollapsingHeader("Shared script flag connections"))
    {
        ImGui::TextWrapped(
            "Volumes connect through shared flag names: a set/clear action changes a flag, and another volume can use "
            "that flag as its activation condition. These are TriggerInit bindings, not arbitrary entity inputs.");
        if (!state.flag_links_error.empty())
            ImGui::TextWrapped("Cannot inspect flag links: %s", state.flag_links_error.c_str());
        else if (state.flag_links.empty())
            ImGui::TextWrapped(
                "No placed trigger flag bindings. Use a Set script flags template and a Touch area enabled by flags "
                "template with the same flag name.");
        else
        {
            std::size_t shown = 0;
            for (const auto &row : state.flag_links)
            {
                if (shown++ == 32)
                {
                    ImGui::TextWrapped("%zu more in the property list",
                                       state.flag_links.size() - 32);
                    break;
                }
                ImGui::Separator();
                ImGui::TextColored({.36f, .78f, .94f, 1}, "%s", row.flag.c_str());
                ImGui::TextWrapped("Set by %zu trigger(s), cleared by %zu, enables %zu.", row.setters.size(),
                                   row.clearers.size(), row.conditions.size());
                if (row.setters.empty() && !row.conditions.empty())
                    ImGui::TextDisabled("Set outside this map");
            }
        }
    }

    if (action == TriggerDesignerAction::UpdatePlaced)
    {
        std::string error;
        if (editor && can_edit &&
            update_placed_trigger(*editor, state.editing_entity, state.editing_revision, state.draft, error))
        {
            state.editing_revision = editor->revision();
            state.dirty = false;
            state.status = "Updated placed trigger in one undo step; existing identities preserved.";
            return action;
        }
        state.status = error.empty() ? "No trigger changes to apply." : error;
        return TriggerDesignerAction::None;
    }

    if (action == TriggerDesignerAction::SaveDraft)
    {
        std::string error;
        auto path = draft_dialog(true, state.draft_path, error);
        if (!path.empty())
        {
            if (write_trigger_draft_file(path, state.draft, error))
            {
                state.draft_path = std::move(path);
                state.dirty = false;
                state.status = "Saved trigger draft. It is not a compiled trigger volume.";
            }
            else
                state.status = "Save failed: " + error;
        }
        else if (!error.empty())
            state.status = error;
    }
    else if (action == TriggerDesignerAction::LoadDraft)
    {
        if (state.dirty)
        {
            state.confirm_open = true;
            ImGui::OpenPopup("Discard trigger draft changes?");
        }
        else
            open_draft(state);
    }
    if (ImGui::BeginPopupModal("Discard trigger draft changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped(
            "Opening another draft will discard the current unsaved trigger draft changes. The map is unaffected.");
        if (ImGui::Button("Discard draft and open..."))
        {
            state.confirm_open = false;
            ImGui::CloseCurrentPopup();
            open_draft(state);
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep current draft"))
        {
            state.confirm_open = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!state.pending_template.empty())
        ImGui::OpenPopup("Apply trigger template?");
    if (ImGui::BeginPopupModal("Apply trigger template?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped(
            "Applying this template replaces the active draft, including bounds and properties. Unsaved draft changes "
            "will be discarded; the map is unaffected.");
        if (ImGui::Button("Replace draft with template"))
        {
            auto id = state.pending_template;
            apply_template(state, id, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep current draft"))
        {
            state.pending_template.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    return action == TriggerDesignerAction::PlaceDraft || action == TriggerDesignerAction::MovePreviewToView ||
                   action == TriggerDesignerAction::FramePreview
               ? action
               : TriggerDesignerAction::None;
}
void test_map_trigger_designer_ui()
{
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *context;
        ImGuiContext *previous;
        ~Cleanup()
        {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
    } cleanup{context, previous};
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600, 900};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels = nullptr;
    int texture_width = 0, texture_height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &texture_width, &texture_height);
    io.AddMousePosEvent(-10000, -10000);
    MapTriggerDesignerState state;
    auto frame = [&](float width, float height) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({width, height});
        ImGui::Begin("Trigger designer UI fixture");
        ImGui::BeginChild("Nested right pane");
        auto *window = ImGui::GetCurrentWindow();
        auto id_depth = window->IDStack.Size;
        auto *table = ImGui::GetCurrentContext()->CurrentTable;
        auto groups = ImGui::GetCurrentContext()->GroupStack.Size;
        auto disabled = ImGui::GetCurrentContext()->DisabledStackSize;
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        try
        {
            draw_map_trigger_designer_panel(state);
        }
        catch (...)
        {
            ImGui::EndChild();
            ImGui::End();
            ImGui::EndFrame();
            throw;
        }
        if (ImGui::GetCurrentWindow() != window || window->IDStack.Size != id_depth ||
            ImGui::GetCurrentContext()->CurrentTable != table ||
            ImGui::GetCurrentContext()->GroupStack.Size != groups ||
            ImGui::GetCurrentContext()->DisabledStackSize != disabled)
            throw std::runtime_error("Trigger designer UI leaked an ImGui ID/table/group/disabled scope");
        ImGui::EndChild();
        ImGui::End();
        ImGui::Render();
    };
    // The actual host's initial state has zero enabled fields. Also exercise the
    // table layout, short/clipped pane, all typed fields and empty class search.
    frame(420, 820);
    frame(900, 820);
    frame(900, 120);
    for (const auto &item : trigger_catalog())
    {
        state.draft.classname = item.classname;
        state.draft.properties.clear();
        for (const auto &field : item.fields)
            if (field.key != "scr_flagTrueAny" && field.key != "scr_flagFalseAny")
                state.draft.properties.emplace(field.key, field.suggested_value);
        frame(420, 820);
        frame(900, 820);
    }
    state.search = "no matching trigger";
    frame(420, 820);
    state.search.clear();
    state.draft.classname = "unsupported";
    frame(420, 820);
}
}
