#pragma once
#include <windows.h>
#include <cstdint>
struct RSCPUDOptions
{
    uint32_t size = sizeof(RSCPUDOptions), version = 1;
    uint32_t sampleIntervalMs = 10, durationMs = 5000, maxStackDepth = 48, maxThreads = 256;
    uint32_t maxPayloadMiB = 128, suspendBudgetUs = 1000;
    uint32_t mode = 0, frameCount = 3, staggerDelayMs = 100;
    uint32_t resolveLocalSymbols = 1;
};
struct RSCPUDStatus
{
    uint32_t size = sizeof(RSCPUDStatus), version = 1, active = 0, samples = 0, threads = 0, frames = 0;
    uint32_t dropped = 0, errors = 0;
    uint64_t bytes = 0, elapsedMs = 0;
    double processCpuPercent = 0, workingSetMiB = 0, lastFrameMs = 0;
    char outputPath[1024]{};
    char message[256]{};
};
using RSCPUDGetStatusFn = bool (*)(RSCPUDStatus *);
using RSCPUDGetOptionsFn = bool (*)(RSCPUDOptions *);
using RSCPUDSetOptionsFn = bool (*)(const RSCPUDOptions *);
using RSCPUDStartFn = bool (*)();
using RSCPUDStopFn = void (*)();
using RSCPUDFrameFn = void (*)(uint64_t);

using RSCPUDGetWatchdogFn = bool (*)(bool *, uint32_t *);
using RSCPUDSetWatchdogFn = bool (*)(bool, uint32_t);
using RSCPUDSuppressWatchdogFn = void (*)(bool);
