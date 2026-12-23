#pragma once
#include "rscpud_api.hpp"
#include "imgui.h"
inline void DrawRSCPUDPanel(HMODULE backend)
{
    if (!backend)
    {
        ImGui::TextDisabled("RSCPUD backend is not loaded.");
        return;
    }
    auto status = reinterpret_cast<RSCPUDGetStatusFn>(GetProcAddress(backend, "RSCPUD_GetStatus"));
    auto get = reinterpret_cast<RSCPUDGetOptionsFn>(GetProcAddress(backend, "RSCPUD_GetOptions"));
    auto set = reinterpret_cast<RSCPUDSetOptionsFn>(GetProcAddress(backend, "RSCPUD_SetOptions"));
    auto start = reinterpret_cast<RSCPUDStartFn>(GetProcAddress(backend, "RSCPUD_Start"));
    auto stop = reinterpret_cast<RSCPUDStopFn>(GetProcAddress(backend, "RSCPUD_Stop"));
    if (!status || !get || !set || !start || !stop)
    {
        ImGui::TextColored(ImVec4(1, .4f, .3f, 1), "RSCPUD API is incomplete.");
        return;
    }
    RSCPUDStatus s;
    status(&s);
    RSCPUDOptions o;
    get(&o);
    bool changed = false;
    ImGui::TextUnformatted("ReSource CPU Debug (RSCPUD)");
    ImGui::TextWrapped(
        "Samples this game's threads with bounded native stack unwinding. Symbols use local modules/PDBs only. "
        "Captures contain process addresses and stay local.");
    if (s.active)
        ImGui::BeginDisabled();
    int mode = int(o.mode);
    const char *modes[] = {"Duration", "Consecutive presented frames", "Staggered presented frames"};
    if (ImGui::Combo("Capture mode##cpu", &mode, modes, 3))
    {
        o.mode = uint32_t(mode);
        changed = true;
    }
    int interval = int(o.sampleIntervalMs);
    if (ImGui::InputInt("Sampling interval (ms)##cpu", &interval) && (interval = std::max(interval, 1), true))
    {
        o.sampleIntervalMs = uint32_t(interval);
        changed = true;
    }
    if (o.mode == 0)
    {
        int duration = int(o.durationMs);
        if (ImGui::InputInt("Duration (ms)##cpu", &duration) && (duration = std::max(duration, 1), true))
        {
            o.durationMs = uint32_t(duration);
            changed = true;
        }
    }
    else
    {
        int frames = int(o.frameCount);
        if (ImGui::InputInt("Frame count##cpu", &frames) && (frames = std::max(frames, 1), true))
        {
            o.frameCount = uint32_t(frames);
            changed = true;
        }
        if (o.mode == 2)
        {
            int delay = int(o.staggerDelayMs);
            if (ImGui::InputInt("Frame delay (ms)##cpu", &delay))
            {
                o.staggerDelayMs = uint32_t(std::max(delay, 1));
                changed = true;
            }
        }
    }
    int depth = int(o.maxStackDepth);
    if (ImGui::InputInt("Maximum stack depth##cpu", &depth) && (depth = std::max(depth, 1), true))
    {
        o.maxStackDepth = uint32_t(depth);
        changed = true;
    }
    int memory = int(o.maxPayloadMiB);
    if (ImGui::InputInt("Output budget (MiB)##cpu", &memory) && (memory = std::max(memory, 1), true))
    {
        o.maxPayloadMiB = uint32_t(memory);
        changed = true;
    }
    bool symbols = o.resolveLocalSymbols != 0;
    if (ImGui::Checkbox("Resolve available local symbols##cpu", &symbols))
    {
        o.resolveLocalSymbols = symbols;
        changed = true;
    }
    if (changed)
        set(&o);
    if (ImGui::Button("Start CPU capture##cpu"))
        start();
    if (s.active)
        ImGui::EndDisabled();
    ImGui::SameLine();
    if (!s.active)
        ImGui::BeginDisabled();
    if (ImGui::Button("Stop CPU capture##cpu"))
        stop();
    if (!s.active)
        ImGui::EndDisabled();
    auto getWatchdog = reinterpret_cast<RSCPUDGetWatchdogFn>(GetProcAddress(backend, "RSCPUD_GetWatchdog"));
    auto setWatchdog = reinterpret_cast<RSCPUDSetWatchdogFn>(GetProcAddress(backend, "RSCPUD_SetWatchdog"));
    if (getWatchdog && setWatchdog)
    {
        bool enabled = true;
        uint32_t delay = 5000;
        getWatchdog(&enabled, &delay);
        bool edited = ImGui::Checkbox("Automatically capture CPU stacks after a presentation stall##cpu", &enabled);
        int milliseconds = int(delay);
        if (ImGui::InputInt("Presentation stall threshold (ms)##cpu", &milliseconds) &&
            (milliseconds = std::max(milliseconds, 1), true))
            edited = true;
        if (edited)
            setWatchdog(enabled, uint32_t(milliseconds));
        ImGui::TextDisabled(
            "One bounded capture per stall; rearms after three normal presented frames. "
            "GPU capture readback is excluded.");
    }
    ImGui::Separator();
    ImGui::Text("%s | %llu ms | %u samples | %u frames", s.active ? "Capturing" : "Idle", s.elapsedMs, s.samples,
                s.frames);
    ImGui::Text("Process CPU %.1f%% | working set %.1f MiB | last frame %.3f ms", s.processCpuPercent, s.workingSetMiB,
                s.lastFrameMs);
    ImGui::Text("%llu bytes | %u dropped | %u diagnostic errors", s.bytes, s.dropped, s.errors);
    ImGui::TextWrapped("%s", s.message);
    if (s.outputPath[0])
    {
        ImGui::TextWrapped("%s", s.outputPath);
        if (ImGui::Button("Copy capture path##cpu"))
            ImGui::SetClipboardText(s.outputPath);
    }
    ImGui::TextDisabled(
        "Sampling perturbs scheduling. CPU stacks identify sampled execution, "
        "not lock ownership or a complete event trace.");
}
