#pragma once
#include "imgui.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr
{
struct PreviewCanvasItem
{
    bool hovered = false, active = false;
};

// The canvas must own its mouse drag. A passive Image lets ImGui start moving
// the docked window instead, which also blocks keyboard movement via ActiveId.
inline PreviewCanvasItem preview_scene_canvas(ImTextureID texture, ImVec2 size)
{
    const auto position = ImGui::GetCursorScreenPos();
    // Controls drawn over the canvas are submitted after it and must get their own clicks.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##scene-camera-canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const PreviewCanvasItem result{ImGui::IsItemHovered(), ImGui::IsItemActive()};
    ImGui::GetWindowDrawList()->AddImage(texture, position, {position.x + size.x, position.y + size.y});
    return result;
}

// Free-roam mouse look: the cursor is hidden, confined to the window and returned to where the drag
// began every frame, so it cannot leave the window between slow frames and stays over the same view.
struct FreeRoamLock
{
    POINT anchor{};
    int frame = -2;
    bool locked = false;
};
inline FreeRoamLock &free_roam_lock()
{
    static FreeRoamLock lock;
    return lock;
}
inline void free_roam_release()
{
    auto &lock = free_roam_lock();
    if (!lock.locked)
        return;
    ClipCursor(nullptr);
    SetCursorPos(lock.anchor.x, lock.anchor.y);
    lock.locked = false;
    lock.frame = -2;
}
// Called by the shell once per frame after NewFrame: a frame without a look call ends the lock.
inline void free_roam_new_frame()
{
    if (free_roam_lock().frame < ImGui::GetFrameCount() - 1)
        free_roam_release();
}

// Called once per frame while the look button is held.
inline ImVec2 free_roam_look_delta()
{
    auto &lock = free_roam_lock();
    const auto &io = ImGui::GetIO();
    // The window that shows this canvas, not the foreground window: an editor embedded as a WS_CHILD of
    // another process (ReBuild inside RUT) is never the foreground window itself, only part of its tree.
    const HWND window = static_cast<HWND>(ImGui::GetWindowViewport()->PlatformHandleRaw);
    POINT now{};
    RECT client{};
    if (!window || GetAncestor(window, GA_ROOT) != GetForegroundWindow() || !GetCursorPos(&now) ||
        !GetClientRect(window, &client))
    {
        free_roam_release();
        return io.MouseDelta;
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT *>(&client), 2);
    const bool fresh = !lock.locked;
    if (fresh)
        lock.anchor = now;
    lock.locked = true;
    lock.frame = ImGui::GetFrameCount();
    // Reapplied every frame: Windows drops the clip when the window moves or loses focus.
    ClipCursor(&client);
    SetCursorPos(lock.anchor.x, lock.anchor.y);
    return {float(now.x - lock.anchor.x), float(now.y - lock.anchor.y)};
}

inline bool preview_scene_keyboard_allowed(bool canvasActive)
{
    const auto &io = ImGui::GetIO();
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput &&
           (!ImGui::IsAnyItemActive() || canvasActive) && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper;
}
}
