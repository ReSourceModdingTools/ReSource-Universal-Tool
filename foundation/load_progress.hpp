#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <utility>

namespace rsr
{
enum class LoadStage
{
    reading,
    decompressing,
    assets,
    references
};
using LoadProgress = std::function<void(LoadStage, std::uint64_t, std::uint64_t)>;
inline thread_local LoadProgress package_load_progress;
inline thread_local std::filesystem::path package_load_path;
struct ScopedLoadProgress
{
    LoadProgress previous;
    std::filesystem::path previous_path;
    ScopedLoadProgress(std::filesystem::path path, LoadProgress callback)
        : previous(std::move(package_load_progress)), previous_path(std::move(package_load_path))
    {
        package_load_path = std::move(path);
        package_load_progress = std::move(callback);
    }
    ~ScopedLoadProgress()
    {
        package_load_progress = std::move(previous);
        package_load_path = std::move(previous_path);
    }
    ScopedLoadProgress(const ScopedLoadProgress &) = delete;
};
inline void report_load_progress(LoadStage stage, std::uint64_t done, std::uint64_t total)
{
    if (package_load_progress)
        package_load_progress(stage, std::min(done, total), total);
}
}
