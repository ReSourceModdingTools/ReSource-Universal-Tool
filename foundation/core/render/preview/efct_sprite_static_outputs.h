// As in the engine, CP<0 with no parent visibility source jumps directly to
// opacity/size remaps with weight1. Identity CP0/CP1 with equal query/distance/angular
// endpoints also retains weight1. FOV scaling remains unsupported.
// These are collection-render outputs, never replacements for particle channels.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
namespace EfctSpriteStaticOutputs
{
struct Config
{
    float opacity = 1, size = 1;
    int32_t controlPoint = -1;
};
inline void Need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
template <class T> inline T Read(std::span<const uint8_t> bytes, size_t offset)
{
    Need(offset <= bytes.size() && sizeof(T) <= bytes.size() - offset, "Truncated static sprite output fields");
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}
inline std::optional<Config> Decode(std::span<const uint8_t> prefix, std::span<const uint8_t> header)
{
    if (prefix.size() != 160 || header.size() != 0x140 || header[0x129] || header[0x12a] ||
        Read<float>(prefix, 0x78) != 0)
        return {};
    const int32_t point = Read<int32_t>(prefix, 0x98);
    if (point >= 0 && ((point != 0 && point != 1) || Read<float>(prefix, 0x60) != Read<float>(prefix, 0x64) ||
                       Read<float>(prefix, 0x80) != Read<float>(prefix, 0x84) ||
                       Read<float>(prefix, 0x88) != Read<float>(prefix, 0x8c)))
        return {};
    for (size_t offset : {size_t(0x60), size_t(0x64)})
    {
        const float value = Read<float>(prefix, offset);
        Need(std::isfinite(value) && value >= 0 && value <= 1,
             "Dormant static sprite visibility threshold exceeds metadata bounds");
    }
    for (size_t offset = 0x68; offset <= 0x8c; offset += 4)
    {
        const float value = Read<float>(prefix, offset);
        Need(std::isfinite(value) && std::abs(value) <= 1000000, "Static sprite remap metadata exceeds finite bounds");
    }
    const float queryRadius = Read<float>(prefix, 0x7c);
    Need(queryRadius >= 0, "Negative dormant static sprite query radius");
    const float threshold = Read<float>(prefix, 0x94);
    Need(std::isfinite(threshold) && std::abs(threshold) <= 1000000 && prefix[0x90] <= 1,
         "Static sprite filter metadata exceeds finite bounds");
    // Keep native subtraction/multiply/add ordering. Cancellation may make this
    // differ from simply taking the maximum endpoint, even though weight is 1.
    const float alphaDifference = Read<float>(prefix, 0x6c) - Read<float>(prefix, 0x68),
                alphaScaled = alphaDifference * 1.f;
    float alpha = alphaScaled + Read<float>(prefix, 0x68);
    if (alpha <= 0)
        alpha = 0;
    if (alpha >= 1)
        alpha = 1;
    const float sizeDifference = Read<float>(prefix, 0x74) - Read<float>(prefix, 0x70),
                sizeScaled = sizeDifference * 1.f;
    const float size = sizeScaled + Read<float>(prefix, 0x70);
    Need(std::isfinite(alpha) && std::isfinite(size) && size >= 0 && size <= 1000000,
         "Static sprite output exceeds nonnegative local geometry bounds");
    return Config{alpha, size, point};
}
inline bool Canonicalize(std::vector<uint8_t> &prefix, const std::vector<uint8_t> &reference,
                         std::span<const uint8_t> header)
{
    const auto actual = Decode(prefix, header), canonical = Decode(reference, header);
    if (!actual || !canonical || canonical->opacity != 1 || canonical->size != 1)
        return false;
    for (size_t offset = 0x60; offset <= 0x8c; offset += 4)
        std::copy(reference.begin() + offset, reference.begin() + offset + 4, prefix.begin() + offset);
    prefix[0x90] = reference[0x90];
    std::copy(reference.begin() + 0x94, reference.begin() + 0x98, prefix.begin() + 0x94);
    std::copy(reference.begin() + 0x98, reference.begin() + 0x9c, prefix.begin() + 0x98);
    // Preserve common envelope0..5F, unknown9C and padding91..93 exactly.
    // The authored CP selector survives in Config before typed canonicalization.
    return true;
}
}
