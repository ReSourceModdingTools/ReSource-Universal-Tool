#pragma once
#include "foundation/core.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
namespace rsr
{
struct CachedFileStat
{
    std::uintmax_t size{};
    std::filesystem::file_time_type time{};
    bool operator==(const CachedFileStat &) const = default;
};
// Keep a read-only handle and optional mapped view per companion (STARPAK, VPK archive part) while
// a batch of reads runs: package inspection, preview decoding, export. Scopes nest and overlap across
// threads; the files are released with the last scope. Outside a batch (or when write sharing is
// required), stat afresh.
struct CompanionReadScope
{
    CompanionReadScope();
    ~CompanionReadScope();
    CompanionReadScope(const CompanionReadScope &) = delete;
    CompanionReadScope &operator=(const CompanionReadScope &) = delete;
};
Bytes read_companion_range(const fs::path &path, std::uint64_t offset, std::uint64_t length);
// The same range written into memory the caller owns: all of `out` is filled or the call throws. Inside a batch the
// bytes are copied once, from the mapped view to `out`.
void read_companion_range_into(const fs::path &path, std::uint64_t offset, std::span<std::uint8_t> out);
// resolve() probes the filesystem for a companion; inside a batch its result is kept under `key`.
fs::path cached_companion_path(const std::wstring &key, const std::function<fs::path()> &resolve);
// streaming_companion() with its result kept for the running batch.
fs::path cached_streaming_companion(const fs::path &package, std::string_view declared);
// Whether a companion is there, and how often the disk was asked for that.
bool companion_exists(const fs::path &path);
std::size_t companion_probe_count();
CachedFileStat cached_file_stat(const std::filesystem::path &path); // defined in rpak_texture.cpp
}
