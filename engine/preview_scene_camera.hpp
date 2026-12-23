#pragma once
// Scene preview camera input shared by every module that shows a scene view canvas (ReSearch's rules): left drag
// orbits; in free roam the look button (Settings, free_roam_look_button) looks around and, while held, the camera
// keys fly; the wheel zooms while hovered. Call once per frame right after preview_scene_canvas.
#include "foundation/keybindings.hpp"
#include "engine/preview_canvas_input.hpp"
#include "engine/scene_view.hpp"
#include "formats/settings.hpp"

namespace rsr
{
struct PreviewCameraState
{
    bool focus = false, drag = false;
};

inline void preview_scene_camera_input(HWND view, const PreviewCanvasItem &item, bool hovered, PreviewCameraState &c)
{
    auto &io = ImGui::GetIO();
    const bool freeRoam = scene_view_status(view).camera == SceneCameraMode::free_roam;
    const ImGuiMouseButton roamButton = free_roam_look_button() ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
    if (hovered && (ImGui::IsMouseClicked(roamButton) || (!freeRoam && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
    {
        c.focus = true;
        ImGui::SetWindowFocus();
        c.drag = true;
    }
    if (!ImGui::IsMouseDown(roamButton) && (freeRoam || !ImGui::IsMouseDown(ImGuiMouseButton_Left)))
        c.drag = false;
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        ((ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) && !hovered))
        c.focus = false;
    const bool keyboard = preview_scene_keyboard_allowed(item.active);
    SceneCanvasInput input{};
    input.seconds = io.DeltaTime;
    input.boost = keys::held("camera.boost");
    if (hovered)
        input.wheel = io.MouseWheel;
    if (c.drag && c.focus && !io.WantTextInput)
    {
        const ImVec2 look = freeRoam ? free_roam_look_delta() : io.MouseDelta;
        input.look_x = look.x;
        input.look_y = look.y;
    }
    if (c.focus && keyboard && ImGui::IsMouseDown(roamButton))
    {
        input.forward = float(keys::down("camera.forward")) - float(keys::down("camera.backward"));
        input.right = float(keys::down("camera.right")) - float(keys::down("camera.left"));
        input.up = float(keys::down("camera.up")) - float(keys::down("camera.down"));
    }
    scene_canvas_input(view, input);
}
}
