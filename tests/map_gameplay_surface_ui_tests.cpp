#include "modules/ReBuild/map_gameplay_surface_ui.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include <stdexcept>
namespace rsr::map
{
void test_map_gameplay_surface_ui()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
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
    io.DisplaySize = {1400, 1400};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels{};
    int w{}, h{};
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.AddMousePosEvent(-10000, -10000);
    Editor editor;
    auto id = editor.add_box({0, 0, 0}, {16, 16, 16});
    std::string error;
    need(id && editor.load_document(editor.document(), error), "Gameplay UI fixture failed");
    editor.select(id);
    GameplaySurfacePanelState state;
    auto frame = [&](float width, float height, const char *press = nullptr, bool can_edit = true, std::optional<FaceRef> face = std::nullopt, std::uint64_t revision = 0) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({width, height});
        ImGui::Begin("Gameplay surface UI fixture");
        ImGui::BeginChild("Surface nested pane");
        auto *window = ImGui::GetCurrentWindow();
        auto ids = window->IDStack.Size;
        auto groups = ImGui::GetCurrentContext()->GroupStack.Size;
        auto disabled = ImGui::GetCurrentContext()->DisabledStackSize;
        if (press)
        {
            ImGui::PushID("gameplay-surface-contents");
            auto button = ImGui::GetID(press);
            ImGui::PopID();
            auto &g = *ImGui::GetCurrentContext();
            ImGui::ClearActiveID();
            g.NavInputSource = ImGuiInputSource_Keyboard;
            g.NavActivateId = button;
            g.NavActivateDownId = button;
            g.NavActivateFlags = ImGuiActivateFlags_PreferTweak;
        }
        const bool changed = draw_gameplay_surface_panel(editor, state, can_edit, face, revision);
        need(ImGui::GetCurrentWindow() == window && window->IDStack.Size == ids &&
                 ImGui::GetCurrentContext()->GroupStack.Size == groups &&
                 ImGui::GetCurrentContext()->DisabledStackSize == disabled,
             "Gameplay UI leaked ID/group/disabled scope");
        ImGui::EndChild();
        ImGui::End();
        ImGui::Render();
        return changed;
    };
    auto revision = editor.revision();
    need(!frame(420, 1000) && editor.revision() == revision, "Passive gameplay panel edited document");
    editor.clear_selection();
    need(!frame(420, 1000, "Grapple") && editor.revision() == revision && state.grapple == 0,
         "Gameplay panel without a selection or picked face allowed edit");
    editor.select(id);
    need(!frame(420, 1000, "Grapple", false) && editor.revision() == revision && state.grapple == 1,
         "Busy gameplay panel allowed edit");
    need(frame(420, 1000, "Grapple") && state.grapple == 2 && state.stats.changed_faces == 6,
         "Unchecking did not block the selection");
    need(editor.undo() && !editor.can_undo(), "Gameplay UI did not create one undo");
    editor.select(id);
    revision = editor.revision();
    FaceRef face{id, 0};
    editor.clear_selection();
    need(frame(420, 1000, "Grapple", true, face, revision) && state.stats.changed_faces == 1 &&
             editor.document().entities[0].brushes[0].faces[0].gameplay_contents == GameplayContents::NoGrapple &&
             editor.document().entities[0].brushes[0].faces[1].gameplay_contents == GameplayContents::None,
         "Precise gameplay face UI edited other faces or required object selection");
    auto current = editor.revision();
    need(!frame(420, 1000, "Climb", true, face, revision) && editor.revision() == current &&
             state.status.find("stale") != std::string::npos,
         "Gameplay UI accepted stale picked face");
    need(frame(420, 1000, "Grapple", true, face, current) && state.grapple == 1 &&
             editor.document().entities[0].brushes[0].faces[0].gameplay_contents == GameplayContents::None,
         "Checking did not clear only the picked face's restriction");
    need(frame(420, 1000, "Grapple", true, face, editor.revision()) && state.grapple == 2,
         "Unchecking did not block the picked face again");
    editor.select(id);
    frame(420, 1000);
    need(state.grapple == 3 && state.climb == 1, "Mixed selection was not shown as mixed");
    need(frame(420, 1000, "Grapple") && state.grapple == 1 && state.stats.changed_faces == 1,
         "Clicking a mixed checkbox did not allow the whole selection");
    frame(150, 120);
    frame(900, 1000);
}
}
