// Original UI control/scope regression checks; no renderer or game needed.
#include "modules/ReBuild/map_geometry_transform_ui.hpp"
#include "modules/ReBuild/map_number_fields.hpp"
#include "formats/map_project_io.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <stdexcept>

namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
std::string snapshot(const Editor &editor)
{
    std::string text, error;
    need(serialize_project(editor.document(), text, error), error);
    return text;
}
// The wheel steps the number under the mouse, except while another item is held. A row that lets other items overlap it
// keeps them hovered while it is held, and an edit reported for them then stops the program.
void test_number_field_wheel()
{
    auto &io = ImGui::GetIO();
    float value = 0;
    ImVec2 row, field;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 300});
        ImGui::Begin("Number field fixture");
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("row", {200, 40});
        row = ImGui::GetItemRectMin() + ImVec2{5, 5};
        const bool held = ImGui::IsItemActive();
        ImGui::SetNextItemWidth(200);
        number_fields::drag("##number", ImGuiDataType_Float, &value, 1, nullptr, nullptr, "%.0f", 0, 1);
        field = ImGui::GetItemRectMin() + ImVec2{5, 5};
        ImGui::End();
        ImGui::Render();
        return held;
    };
    auto rest = [&](ImVec2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        return frame();
    };
    auto turn = [&] {
        io.AddMouseWheelEvent(0, 1);
        frame();
        frame();
    };
    frame();
    rest(field);
    turn();
    need(value == 1, "The wheel did not step the number under the mouse");
    rest(row);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame();
    need(rest(field), "Number field fixture: the row is not held");
    turn();
    need(value == 1, "The wheel changed a number while another item was held");
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    turn();
    need(value == 2, "The wheel did not step the number after the other item was let go");
    io.AddMousePosEvent(-10000, -10000);
    frame();
}
}
void test_map_geometry_transform_ui()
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
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = {1600, 1600};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int fw{}, fh{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.AddMousePosEvent(-10000, -10000);
    Editor editor;
    auto id = editor.add_box({10, 20, 30}, {30, 40, 50});
    std::string error;
    need(id && editor.load_document(editor.document(), error), "Transform UI fixture failed");
    editor.select(id);
    GeometryTransformPanelState state;
    auto frame = [&](float width, float height, const char *activate = nullptr, bool can_edit = true) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({width, height});
        ImGui::Begin("Transform UI fixture");
        ImGui::BeginChild("Nested transform pane");
        auto *window = ImGui::GetCurrentWindow();
        auto id_depth = window->IDStack.Size;
        auto groups = ImGui::GetCurrentContext()->GroupStack.Size;
        auto disabled = ImGui::GetCurrentContext()->DisabledStackSize;
        auto *table = ImGui::GetCurrentContext()->CurrentTable;
        if (activate)
        {
            ImGui::PushID("geometry-numerical-transform");
            auto button = ImGui::GetID(activate);
            ImGui::PopID();
            auto &g = *ImGui::GetCurrentContext();
            ImGui::ClearActiveID();
            g.NavInputSource = ImGuiInputSource_Keyboard;
            g.NavActivateId = button;
            g.NavActivateDownId = button;
            g.NavActivateFlags = ImGuiActivateFlags_PreferTweak;
        }
        GeometryTransformPanelAction action;
        try
        {
            action = draw_geometry_transform_panel(editor, state, can_edit);
        }
        catch (...)
        {
            ImGui::EndChild();
            ImGui::End();
            ImGui::EndFrame();
            throw;
        }
        need(ImGui::GetCurrentWindow() == window && window->IDStack.Size == id_depth &&
                 ImGui::GetCurrentContext()->GroupStack.Size == groups &&
                 ImGui::GetCurrentContext()->DisabledStackSize == disabled &&
                 ImGui::GetCurrentContext()->CurrentTable == table,
             "Transform UI leaked ID/group/disabled/table scopes");
        ImGui::EndChild();
        ImGui::End();
        ImGui::Render();
        return action;
    };
    const auto before = snapshot(editor);
    auto revision = editor.revision();
    need(frame(420, 1200) == GeometryTransformPanelAction::None && snapshot(editor) == before &&
             editor.revision() == revision,
         "Passive transform panel modified document");
    state.options.rotation_degrees = {0, 0, 90};
    need(frame(420, 1200, "Apply transform") == GeometryTransformPanelAction::None && snapshot(editor) == before,
         "Uncaptured center allowed a transform");
    need(frame(420, 1200, "Use selection center") == GeometryTransformPanelAction::None && state.center_ready &&
             length(state.selection_center - Vec3{20, 30, 40}) < 1e-10 && snapshot(editor) == before,
         "Selection center control failed or changed document");
    need(frame(420, 1200, "Apply transform", false) == GeometryTransformPanelAction::None && snapshot(editor) == before,
         "Disabled transform control applied geometry");
    need(frame(420, 1200, "Apply transform") == GeometryTransformPanelAction::Changed &&
             editor.revision() != revision && state.stats.changed_brushes == 1,
         "Apply control did not call transform backend");
    const auto transformed = snapshot(editor);
    need(frame(420, 1200, "Apply transform") == GeometryTransformPanelAction::None && snapshot(editor) == transformed,
         "Stale selection center allowed a repeat transform");
    need(editor.undo() && snapshot(editor) == before && !editor.can_undo(),
         "UI apply did not create exactly one undo edit");
    editor.select(id); // Undo intentionally clears selection; test the enabled control.
    state.pivot_mode = GeometryTransformPivotMode::Custom;
    state.options.pivot = {0, 0, 0};
    state.options.scale = {0, 1, 1};
    revision = editor.revision();
    frame(420, 1200);
    const auto invalid_action = frame(420, 1200, "Apply transform");
    if (invalid_action != GeometryTransformPanelAction::None || editor.revision() != revision ||
        state.status.find("refused") == std::string::npos)
        throw std::runtime_error("Invalid scale UI check failed: action=" + std::to_string(int(invalid_action)) +
                                 ", revision=" + std::to_string(editor.revision()) +
                                 ", expected=" + std::to_string(revision) + ", status=" + state.status +
                                 ", scaleX=" + std::to_string(state.options.scale.x));
    state.options.scale = {1, 1, 1};
    state.options.rotation_degrees = {};
    state.pivot_mode = GeometryTransformPivotMode::WorldOrigin;
    frame(420, 1200);
    need(frame(420, 1200, "Apply transform") == GeometryTransformPanelAction::None &&
             state.status == "No geometry changed.",
         "Identity apply falsely claimed a change");
    auto point = editor.add_point_entity("info_player_start", {1, 2, 3});
    editor.select(point);
    state.pivot_mode = GeometryTransformPivotMode::SelectionCenter;
    state.center_ready = false;
    revision = editor.revision();
    // Whole entities rotate like brushes (origin and angles); scale stays brush/mesh-only.
    need(frame(420, 1200, "Use selection center") == GeometryTransformPanelAction::None && state.center_ready &&
             editor.revision() == revision,
         "Center capture refused an entity selection: " + state.status);
    editor.select(id, true);
    state.pivot_mode = GeometryTransformPivotMode::WorldOrigin;
    state.options.rotation_degrees.z = 45;
    frame(420, 1200, "Apply transform");
    need(editor.revision() != revision, "Mixed brush and entity selection did not rotate through UI: " + state.status);
    state.options.rotation_degrees = {};
    revision = editor.revision();
    editor.clear_selection();
    need(frame(420, 1200, "Apply transform") == GeometryTransformPanelAction::None && editor.revision() == revision,
         "Empty selection allowed UI apply");
    // Layout must remain balanced in a narrow pane and when its lower controls
    // are clipped. These frames intentionally do not scan/copy document geometry.
    for (auto mode : {GeometryTransformPivotMode::SelectionCenter, GeometryTransformPivotMode::WorldOrigin,
                      GeometryTransformPivotMode::Custom})
    {
        state.pivot_mode = mode;
        frame(160, 160);
        frame(900, 1200);
    }
    test_number_field_wheel();
}
}
