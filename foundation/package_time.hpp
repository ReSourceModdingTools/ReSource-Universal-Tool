#pragma once
// The created time of a game package (RPak header, offset 8, a Windows file time). When 2 loaded packages hold the same
// asset, the game uses the one of the package with the newer time. So every package that is written gets the time it is
// written at, and a changed copy is never older than the package it was made from.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <span>

namespace rsr
{
inline constexpr std::size_t package_time_offset = 8;

inline std::uint64_t package_time_now()
{
    using Ticks = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;
    constexpr std::uint64_t unix_epoch = 116444736000000000; // 1970 as a Windows file time
    return unix_epoch + std::uint64_t(std::chrono::duration_cast<Ticks>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}
inline std::uint64_t package_time(std::span<const std::uint8_t> package)
{
    std::uint64_t time = 0;
    if (package.size() >= package_time_offset + sizeof time)
        std::memcpy(&time, package.data() + package_time_offset, sizeof time);
    return time;
}
inline std::uint64_t package_time_after(std::uint64_t older)
{
    return std::max(package_time_now(), older + 1);
}
// For a changed copy: its header still has the time of the package it was made from.
inline void renew_package_time(std::span<std::uint8_t> package)
{
    const auto time = package_time_after(package_time(package));
    if (package.size() >= package_time_offset + sizeof time)
        std::memcpy(package.data() + package_time_offset, &time, sizeof time);
}
} // namespace rsr
