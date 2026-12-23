// Local RSX preview display settings; uses the existing ImGui settings file.
#pragma once
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstring>
#include "foundation/ui_tutorial.hpp"
#include <imgui_internal.h>

namespace PreviewFrameRate
{
struct Options
{
    bool vsync = false;
    bool limit = false;
    int fps = 144;
    bool Limited(bool modelPreview) const { return modelPreview && !vsync && limit; }
    int FPS() const { return std::clamp(fps, 15, 1000); }
};
inline Options &Settings()
{
    static Options options;
    return options;
}
inline void Register()
{
    if (ImGui::FindSettingsHandler("PreviewDisplay"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "PreviewDisplay";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return strcmp(name, "Settings") == 0 ? &Settings() : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        auto &options = *static_cast<Options *>(entry);
        int value = 0;
        if (sscanf_s(line, "VSync=%d", &value) == 1)
            options.vsync = value != 0;
        else if (sscanf_s(line, "LimitFPS=%d", &value) == 1)
            options.limit = value != 0;
        else if (sscanf_s(line, "FPS=%d", &value) == 1)
            options.fps = std::clamp(value, 15, 1000);
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        const auto &options = Settings();
        out->appendf("[PreviewDisplay][Settings]\nVSync=%d\nLimitFPS=%d\nFPS=%d\n\n", options.vsync, options.limit,
                     options.FPS());
    };
    ImGui::AddSettingsHandler(&handler);
}
inline void DrawSettings()
{
    auto &options = Settings();
    bool changed = ImGui::Checkbox("VSync", &options.vsync);
    changed |= RSR_TUT_BOOL("settings.preview.vsync", &options.vsync);
    ImGui::BeginDisabled(options.vsync);
    changed |= ImGui::Checkbox("Limit animation preview FPS", &options.limit);
    changed |= RSR_TUT_BOOL("settings.preview.limit", &options.limit);
    ImGui::BeginDisabled(!options.limit);
    changed |= ImGui::DragInt("Maximum FPS", &options.fps, 1.f, 15, 1000, "%d FPS", ImGuiSliderFlags_AlwaysClamp);
    changed |= RSR_TUT_INT("settings.preview.fps", &options.fps);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (changed)
        ImGui::MarkIniSettingsDirty();
}
using Clock = std::chrono::steady_clock;
inline void Wait(Clock::time_point frameStart, bool modelPreview)
{
    const auto &options = Settings();
    if (!options.Limited(modelPreview))
        return;
    const auto deadline =
        frameStart + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / options.FPS()));
    const auto remaining = deadline - Clock::now();
    if (remaining <= Clock::duration::zero())
        return;
    struct Timer
    {
        HANDLE handle =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        Timer()
        {
            if (!handle)
                handle = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        }
        ~Timer()
        {
            if (handle)
                CloseHandle(handle);
        }
    };
    static Timer timer;
    if (timer.handle)
    {
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<long long>(
            1,
            std::chrono::duration_cast<std::chrono::duration<long long, std::ratio<1, 10000000>>>(remaining).count());
        if (SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE))
        {
            WaitForSingleObject(timer.handle, INFINITE);
            return;
        }
    }
    std::this_thread::sleep_until(deadline);
}
}
