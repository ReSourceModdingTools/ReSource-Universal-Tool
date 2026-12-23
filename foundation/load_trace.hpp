#pragma once
// Optional load-time tracing: set RUT_LOADTIME_LOG=<file> to append timestamped phase markers.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>
namespace rsr
{
inline void load_trace(std::string_view text)
{
    static const char *path = std::getenv("RUT_LOADTIME_LOG");
    if (!path || !*path)
        return;
    static const auto start = std::chrono::steady_clock::now();
    static std::mutex mutex;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::lock_guard lock(mutex);
    // Opened once and kept for the process: an open/close per line blocks the calling frame (file system and
    // scanner work on every close). Flushed per line so the log is complete if the process dies.
    static FILE *file = std::fopen(path, "ab");
    if (file)
    {
        std::fprintf(file, "%10.1f ms  %.*s\n", ms, int(text.size()), text.data());
        std::fflush(file);
    }
}
}
