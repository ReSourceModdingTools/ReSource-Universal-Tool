// Native C_OP_RenderSprites erosion parameter and render-key contract.
// Copier -> instanceF0; key -> key8..15;
// binder -> shader bit5 plus byte/255 hardness.
// The key and binder apply only when the native material selects the modern
// sprite route (definition +0x93 bit 0). The legacy route does not upload this
// erosion feature. Callers must establish the modern resource contract.
// This is not a decoder for every sprite renderer field or shader family.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace EfctSpriteRenderer
{
struct Config
{
    uint8_t erosionByte = 0;
    bool erosionEnabled = false;
    float erosionHardness = 0;
    uint32_t orientation = 0, axisEnum = 0;
    bool requiresModern = false, fitToLifetime = false, sizeFade = true, animateInFps = false;
};
inline void Need(bool value, const char *why)
{
    if (!value)
        throw std::runtime_error(why);
}
inline Config Decode(std::span<const uint8_t> payload)
{
    Need(payload.size() == 68, "Expected the complete 68-byte sprite renderer payload");
    float raw;
    std::memcpy(&raw, payload.data() + 56, sizeof(raw));
    Need(std::isfinite(raw) && raw >= 0 && raw <= 1,
         "Sprite erosion hardness exceeds the bounded native parameter route");
    // Separate scalar multiply/add preserves the native float magic-rounding
    // operation. Low8 float bits equal the native key byte in this bounded range.
    const float multiplied = raw * 255.f;
    const float packed = multiplied + 8388608.f;
    Config result;
    std::memcpy(&result.orientation, payload.data() + 8, 4);
    std::memcpy(&result.axisEnum, payload.data() + 24, 4);
    result.fitToLifetime = payload[4] != 0;
    result.erosionByte = uint8_t(std::bit_cast<uint32_t>(packed) & 255u);
    result.erosionEnabled = result.erosionByte != 0;
    result.erosionHardness = float(result.erosionByte) * .003921569f;
    return result;
}
inline Config CanonicalizeErosion(std::span<uint8_t> candidate, std::span<const uint8_t> reference)
{
    Need(reference.size() == 68, "Expected a complete reference sprite renderer payload");
    const auto config = Decode(candidate);
    // Owning compiler must preserve every other unknown byte, then require a
    // proven native erosion pixel program before drawing an enabled parameter.
    std::copy(reference.begin() + 56, reference.begin() + 60, candidate.begin() + 56);
    return config;
}
inline Config CanonicalizeModern(std::span<uint8_t> candidate, std::span<const uint8_t> reference)
{
    Need(reference.size() == 68, "Expected a complete reference sprite renderer payload");
    auto config = Decode(candidate);
    Need(config.orientation == 0 || config.orientation == 2,
         "Modern sprite normalization requires screen or world2 orientation");
    Need(config.axisEnum <= 2, "Unsupported modern sprite world-axis enum");
    uint32_t lighting = 0;
    std::memcpy(&lighting, candidate.data() + 12, 4);
    Need(lighting == 0 && candidate[60] == 0, "Modern sprite requires unlit mode8 payload");
    Need(candidate[4] <= 1 && candidate[5] == reference[5] && candidate[6] == reference[6] &&
             candidate[7] == reference[7],
         "Unsupported modern sprite lifetime animation flag");
    if (candidate[4] != reference[4])
    {
        Need(reference[4] == 0 && candidate[4] == 1, "Unsupported sprite lifetime animation normalization");
        candidate[4] = reference[4];
        config.requiresModern = true;
    }
    if (!std::equal(candidate.begin() + 56, candidate.begin() + 60, reference.begin() + 56))
    {
        float base;
        std::memcpy(&base, reference.data() + 56, 4);
        Need(base == 0, "Modern sprite erosion normalization requires zero reference hardness");
        std::copy(reference.begin() + 56, reference.begin() + 60, candidate.begin() + 56);
        config.requiresModern = true;
    }
    return config;
}
}
