#pragma once
#include "formats/rpak.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rsr::map
{
// Whether an image is a plain texture that repeats, judged from its pixels alone. A trim sheet or an atlas holds
// different things in different parts, so either its opposite edges do not meet or some bands of it carry far more
// detail than others. RGBA8, tightly packed. False for an image too small to judge.
bool image_tiles(const std::uint8_t *rgba, std::size_t width, std::size_t height);
// The same for a colour texture of the first package that has it. No value: none has it or it cannot be decoded.
std::optional<bool> texture_tiles(std::span<const Package> packages, std::uint64_t texture);
} // namespace rsr::map
