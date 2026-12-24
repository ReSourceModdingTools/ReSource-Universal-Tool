// Original width-fitting native zipline endpoint panel.
#include "modules/ReBuild/map_zipline_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "map_zipline_gameplay_keys.hpp"
#include "formats/map_entity_output.hpp"
#include "engine/ui_kit.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <unordered_set>
namespace rsr::map
{
namespace
{
struct Id
{
    explicit Id(const char *name) { ImGui::PushID(name); }
    ~Id() { ImGui::PopID(); }
};
struct Disabled
{
    explicit Disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
    ~Disabled() { ImGui::EndDisabled(); }
};
void heading(const char *text)
{
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored({.36f, .78f, .94f, 1}, "%s", text);
}
void help(const char *text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
void refresh(Editor &editor, MapZiplinePanelState &state)
{
    if (state.document_revision == editor.revision())
        return;
    std::string error;
    std::vector<ZiplinePair> next;
    state.cache_valid = inspect_zipline_pairs(editor.document(), next, error);
    state.pairs = std::move(next);
    state.document_revision = editor.revision();
    if (!state.cache_valid)
        state.status = error;
    if (state.selectedStart && !std::any_of(state.pairs.begin(), state.pairs.end(),
                                            [&](const auto &pair) { return pair.start == state.selectedStart; }))
        state.selectedStart = 0;
}
bool coordinates(const char *label, Vec3 &p)
{
    auto shown = std::string(label);
    if (auto p = shown.find("##"); p != shown.npos)
        shown.resize(p);
    ImGui::TextUnformatted(shown.c_str());
    double values[] = {p.x, p.y, p.z};
    ImGui::SetNextItemWidth(-1);
    bool changed = ImGui::InputScalarN((std::string("##") + label).c_str(), ImGuiDataType_Double, values, 3, nullptr,
                                       nullptr, "%.3f");
    if (changed)
        p = {values[0], values[1], values[2]};
    return changed;
}
bool scalar(const char *label, double &value)
{
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    return ImGui::InputDouble((std::string("##") + label).c_str(), &value, 0, 0, "%.3f");
}
const ZiplinePair *selected(Editor &editor, const MapZiplinePanelState &state)
{
    const ZiplinePair *found = nullptr;
    // One hashed view of the selection keeps this per-frame scan linear in pairs + selection.
    const std::unordered_set<ObjectId> chosen(editor.selection().begin(), editor.selection().end());
    for (const auto &pair : state.pairs)
    {
        if (chosen.contains(pair.start) || chosen.contains(pair.end))
        {
            if (found)
                return nullptr;
            found = &pair;
        }
    }
    if (found)
        return found;
    auto i = std::find_if(state.pairs.begin(), state.pairs.end(),
                          [&](const auto &pair) { return pair.start == state.selectedStart; });
    return i == state.pairs.end() ? nullptr : &*i;
}
bool select(Editor &editor, const ZiplinePair &pair, std::string &status)
{
    std::string error;
    const std::array<ObjectId, 2> ids = {pair.start, pair.end};
    if (!editor.select_many(ids, error))
    {
        status = error;
        return false;
    }
    status = "Selected both native zipline endpoints.";
    return true;
}
}
#include "map_zipline_gameplay_ui.inl"
ZiplinePanelAction draw_map_zipline_gameplay_panel(Editor &editor, MapZiplinePanelState &state, Vec3 camera,
                                                   bool can_edit)
{
    Id id("native-zipline-panel");
    refresh(editor, state);
    return gameplay_panel(editor, state, camera, can_edit);
}
ZiplinePanelAction draw_map_zipline_panel(Editor &editor, MapZiplinePanelState &state, Vec3 camera, bool can_edit)
{
    Id id("native-zipline-panel");
    refresh(editor, state);
    ZiplinePanelAction action = ZiplinePanelAction::None;
    if (ImGui::CollapsingHeader("Traversal and survival entities"))
    {
        action = gameplay_panel(editor, state, camera, can_edit);
        if (action != ZiplinePanelAction::None)
            return action;
    }
    else
        state.gameplay.guide = false;
    ImGui::TextColored({.36f, .78f, .94f, 1}, "Native zipline tool");
    ImGui::TextWrapped(
        "Create a zipline between two editable endpoints. Native linking and cable output are implemented; game "
        "travel, dismount and material residency remain unverified.");
    if (!can_edit)
        ImGui::TextColored({1, .72f, .28f, 1}, "Finish the active viewport gesture before changing the map.");
    heading("Endpoint positions");
    state.draft_dirty |= coordinates("Start (X / Y / Z)##start", state.draft.start);
    help(
        "World-space start endpoint. Compiler output regenerates the native rest path from current endpoint "
        "positions.");
    if (ImGui::Button("Set start to camera", {-1, 0}))
    {
        state.draft.start = camera;
        state.draft_dirty = true;
        state.status = "Draft start set to camera; the map is unchanged until Add or Apply.";
    }
    state.draft_dirty |= coordinates("End (X / Y / Z)##end", state.draft.end);
    help("World-space end endpoint. A valid pair must remain16..16384 units apart after native float32 encoding.");
    if (ImGui::Button("Set end to camera", {-1, 0}))
    {
        state.draft.end = camera;
        state.draft_dirty = true;
        state.status = "Draft end set to camera; the map is unchanged until Add or Apply.";
    }
    if (ImGui::CollapsingHeader("Cable and movement settings"))
    {
        heading("Cable and movement");
        state.draft_dirty |= scalar("Cable width", state.draft.width);
        help("Native Width,0.1..16. Defaults to cable/zipline.vmt. Edit Material on the start entity.");
        state.draft_dirty |= scalar("Travel speed scale", state.draft.speed_scale);
        help("Native positive ZiplineSpeedScale,0.05..10. Actual movement behavior requires runtime validation.");
        state.draft_dirty |= scalar("Cable length scale", state.draft.length_scale);
        help("Native ZiplineLengthScale. Above 1, a cable without intermediate points hangs down.");
        ImGui::TextUnformatted("Automatic detach distance");
        ImGui::SetNextItemWidth(-1);
        state.draft_dirty |= ImGui::InputScalar("##detach-distance", ImGuiDataType_U32, &state.draft.detach_distance);
        help("Start distance in world units, 1 to 4096.");
        ImGui::TextUnformatted("End distance (0 follows start)");
        ImGui::SetNextItemWidth(-1);
        state.draft_dirty |= ImGui::InputScalar("##end-distance", ImGuiDataType_U32, &state.draft.end_detach_distance);
        state.draft_dirty |= ImGui::Checkbox("Vertical zipline mode", &state.draft.vertical);
        state.draft_dirty |= ImGui::Checkbox("Preserve player velocity", &state.draft.preserve_velocity);
        state.draft_dirty |= ImGui::Checkbox("Drop to bottom", &state.draft.drop_to_bottom);
        state.draft_dirty |= ImGui::Checkbox("Push off along local X", &state.draft.push_off_direction_x);
    }
    if (ImGui::CollapsingHeader("Rest path"))
    {
        auto &bends = state.draft.bends;
        ImGui::TextWrapped(
            "Offsets from evenly spaced samples between the endpoints. Zero offsets give a straight cable. "
            "A zipline holds up to 16 points in game, both ends included.");
        if (ImGui::Button("16 evenly spaced points", {-1, 0}))
        {
            bends.assign(zipline_interior_points, Vec3{});
            state.draft_dirty = true;
        }
        if (ImGui::Button("Endpoints only", {-1, 0}))
        {
            bends.clear();
            state.draft_dirty = true;
        }
        ImGui::BeginDisabled(bends.size() >= zipline_interior_points);
        if (ImGui::Button("Add intermediate point", {-1, 0}))
        {
            bends.emplace_back();
            state.draft_dirty = true;
        }
        ImGui::EndDisabled();
        if (!bends.empty() && ImGui::Button("Remove last intermediate point", {-1, 0}))
        {
            bends.pop_back();
            state.draft_dirty = true;
        }
        for (std::size_t i = 0; i < bends.size(); ++i)
            state.draft_dirty |= coordinates(("Offset " + std::to_string(i + 1)).c_str(), bends[i]);
    }
    std::string validation;
    const bool valid = validate_zipline_draft(state.draft, validation);
    if (!valid)
        ImGui::TextWrapped("Cannot apply: %s", validation.c_str());
    const auto span = state.draft.end - state.draft.start;
    ImGui::TextWrapped("Straight distance %.1f   Rise %.1f", length(span), span.z);
    if (ImGui::Button("Reverse draft endpoints", {-1, 0}))
    {
        std::swap(state.draft.start, state.draft.end);
        std::reverse(state.draft.bends.begin(), state.draft.bends.end());
        if (state.draft.end_detach_distance)
            std::swap(state.draft.detach_distance, state.draft.end_detach_distance);
        state.draft_dirty = true;
    }
    heading("Place or update");
    {
        Disabled disabled(!can_edit || !valid || !state.cache_valid);
        if (ImGui::Button("Add new zipline pair", {-1, 0}))
        {
            std::string error;
            ObjectId a{}, b{};
            if (place_zipline(editor, state.draft, a, b, error))
            {
                state.selectedStart = a;
                state.draft_dirty = false;
                state.status = "Added native zipline endpoints as one undo edit.";
                refresh(editor, state);
                auto i = std::find_if(state.pairs.begin(), state.pairs.end(),
                                      [&](const auto &pair) { return pair.start == a; });
                if (i != state.pairs.end())
                    select(editor, *i, state.status);
                action = ZiplinePanelAction::Changed;
            }
            else
                state.status = error;
        }
    }
    const auto *pair = selected(editor, state);
    {
        Disabled disabled(!pair);
        if (ImGui::Button("Load selected pair for editing", {-1, 0}))
        {
            state.selectedStart = pair->start;
            state.draft = pair->draft;
            state.draft_dirty = false;
            state.status = "Loaded current endpoint positions and native settings into the draft.";
        }
    }
    {
        Disabled disabled(!can_edit || !valid || !state.draft_dirty || !state.selectedStart);
        if (ImGui::Button("Apply edit to loaded pair", {-1, 0}))
        {
            std::string error;
            if (edit_zipline(editor, state.selectedStart, state.draft, error))
            {
                state.draft_dirty = false;
                state.status = "Updated both endpoints as one undo edit.";
                refresh(editor, state);
                action = ZiplinePanelAction::Changed;
            }
            else
                state.status = error.empty() ? "The loaded pair already has these values." : error;
        }
    }
    pair = selected(editor, state);
    {
        Disabled disabled(!can_edit || !pair);
        if (ImGui::Button("Select both endpoints", {-1, 0}) && select(editor, *pair, state.status))
            action = ZiplinePanelAction::Selected;
    }
    heading("Map zipline pairs");
    if (state.pairs.empty())
        ImGui::TextWrapped(
            "No supported native zipline pair is present. Enter two positions and choose Add new zipline pair.");
    std::size_t row = 0;
    for (const auto &item : state.pairs)
    {
        const auto label = "Zipline " + std::to_string(++row) + "##pair-" + std::to_string(item.start);
        Disabled disabled(!can_edit);
        if (ImGui::Selectable(label.c_str(), item.start == state.selectedStart))
        {
            state.selectedStart = item.start;
            if (select(editor, item, state.status))
                action = ZiplinePanelAction::Selected;
        }
    }
    if (!state.status.empty())
    {
        ImGui::Separator();
        ImGui::TextWrapped("%s", state.status.c_str());
    }
    return action;
}
void test_map_zipline_ui()
{
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *current;
        ImGuiContext *previous;
        ~Cleanup()
        {
            ImGui::DestroyContext(current);
            ImGui::SetCurrentContext(previous);
        }
    } cleanup{context, previous};
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1200, 900};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Editor editor;
    MapZiplinePanelState state;
    ObjectId a, b;
    std::string error;
    if (!place_zipline(editor, state.draft, a, b, error))
        throw std::runtime_error(error);
    auto frame = [&](float w, float h, bool can_edit) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({w, h});
        ImGui::Begin("Native zipline panel fixture");
        auto action = draw_map_zipline_panel(editor, state, {0, 0, 64}, can_edit);
        if (action != ZiplinePanelAction::None)
            throw std::runtime_error("Inactive zipline UI frame mutated editor");
        ImGui::End();
        ImGui::Render();
    };
    frame(420, 820, true);
    const auto *cached = state.pairs.data();
    const auto revision = editor.revision();
    frame(420, 120, false);
    frame(900, 820, true);
    if (editor.revision() != revision || state.pairs.data() != cached || state.document_revision != revision ||
        state.pairs.size() != 1)
        throw std::runtime_error("Unchanged zipline UI frames rebuilt document cache or mutated source");
    state.draft.end = state.draft.start;
    frame(420, 820, true);
}
}
