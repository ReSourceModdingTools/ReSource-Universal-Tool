#pragma once
// Names and IDs that RUT makes up for what it writes: foundation/scripts/private_names.py in C++, with equal results.
// Such a name is made only from what the thing is (its source, its content, the mod or map that owns it), so every PC
// gives the same thing the same name and a different thing another one. Never from the time, a random value, a path of
// this PC or what else is installed.
#include "foundation/core.hpp"
#include "foundation/package_time.hpp"
#include <array>
#include <initializer_list>

namespace rsr::private_names
{
inline std::string_view text(std::span<const std::uint8_t> bytes)
{
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
// SHA-256 (hex) of the parts. Each one is preceded by its size, so "ab" + "c" is not "a" + "bc".
inline std::string digest(std::initializer_list<std::string_view> parts)
{
    return sha256_stream([&](const Sha256Sink &sink) {
        for (const auto part : parts)
        {
            std::array<std::uint8_t, 8> size{};
            for (std::size_t i = 0; i < size.size(); ++i)
                size[i] = std::uint8_t(std::uint64_t(part.size()) >> (8 * i));
            sink(size);
            sink({reinterpret_cast<const std::uint8_t *>(part.data()), part.size()});
        }
    });
}
// SHA-256 (hex) of what a game package holds. Its created time says only when it was written: 2 PCs that make the same
// package get different times.
inline std::string package_digest(std::span<const std::uint8_t> package)
{
    constexpr auto after = package_time_offset + sizeof(std::uint64_t);
    if (package.size() < after)
        return sha256_hex(package);
    return sha256_stream([&](const Sha256Sink &sink) {
        constexpr std::array<std::uint8_t, sizeof(std::uint64_t)> no_time{};
        sink(package.first(package_time_offset));
        sink(no_time);
        sink(package.subspan(after));
    });
}
} // namespace rsr::private_names
