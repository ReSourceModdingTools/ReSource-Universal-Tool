// Common renderer visibility outputs. Active queries use the
// persistent draw context and actual view/depth. No-CP playback follows the
// native early bypass; fixed identity CP0/CP1 retain bounded query metadata.
#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
#include <foundation/core/render/preview/efct_pixel_visibility_history.h>
namespace EfctSpriteCommonView
{
struct Config
{
    float alphaMinimum = 0, alphaMaximum = 1, sizeMinimum = 1, sizeMaximum = 1, distanceMinimum = 0,
          distanceMaximum = 0;
    int32_t controlPoint = 0;
    float queryMinimum = 1, queryMaximum = 1, queryRadius = 0, queryThreshold = 0;
    bool queryReset = false, queryPixels = false;
};
struct Outputs
{
    float opacity = 1, size = 1;
};
inline bool NeedsQuery(const Config &c)
{
    return c.controlPoint >= 0 && c.queryMinimum != c.queryMaximum;
}
inline void Need(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
template <class T> inline T Read(std::span<const uint8_t> bytes, size_t offset)
{
    Need(offset <= bytes.size() && sizeof(T) <= bytes.size() - offset, "Truncated common view fields");
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}
inline void Validate(const Config &c)
{
    Need(c.controlPoint == -1 || c.controlPoint == 0 || c.controlPoint == 1,
         "Common view requires no CP or fixed identity CP0/CP1");
    for (float value : {c.alphaMinimum, c.alphaMaximum, c.sizeMinimum, c.sizeMaximum, c.distanceMinimum,
                        c.distanceMaximum, c.queryMinimum, c.queryMaximum, c.queryRadius, c.queryThreshold})
        Need(std::isfinite(value) && std::abs(value) <= 1000000, "Common view field exceeds finite metadata bounds");
    Need(c.sizeMinimum >= 0 && c.sizeMaximum >= 0, "Common view size endpoints must be nonnegative");
    Need(c.queryRadius >= 0, "Common view query radius must be nonnegative");
    if (NeedsQuery(c))
    {
        const float queryDifference = c.queryMaximum - c.queryMinimum;
        Need(std::isfinite(queryDifference) && std::abs(queryDifference) >= std::numeric_limits<float>::min(),
             "Common view query interval is below the normal-float budget");
    }
    const float difference = c.distanceMaximum - c.distanceMinimum;
    Need((c.controlPoint < 0 || (c.distanceMinimum == c.distanceMaximum && NeedsQuery(c))) ||
             (c.distanceMinimum != c.distanceMaximum && std::isfinite(difference) &&
              std::abs(difference) >= std::numeric_limits<float>::min()),
         "Common view distance interval is below the normal-float budget");
}
inline std::optional<Config> Decode(std::span<const uint8_t> prefix, std::span<const uint8_t> header)
{
    if (prefix.size() != 160 || header.size() != 0x140 || header[0x129] || header[0x12a] ||
        Read<float>(prefix, 0x78) != 0)
        return {};
    const int32_t point = Read<int32_t>(prefix, 0x98);
    if (point != -1 && point != 0 && point != 1)
        return {};
    // Equal query endpoints bypass the native query branch. CP=-1 bypasses
    // both query and CP-facing/distance branches before any query callback.
    const bool activeQuery = point >= 0 && Read<float>(prefix, 0x60) != Read<float>(prefix, 0x64);
    if (point >= 0 && (Read<float>(prefix, 0x88) != Read<float>(prefix, 0x8c) ||
                       (!activeQuery && Read<float>(prefix, 0x80) == Read<float>(prefix, 0x84))))
        return {};
    // Synthetic camera/query packing needs its own scene binding proof.
    if (activeQuery && header[0xff])
        return {};
    for (size_t offset = 0x60; offset <= 0x8c; offset += 4)
    {
        const float value = Read<float>(prefix, offset);
        Need(std::isfinite(value) && std::abs(value) <= 1000000, "Common view metadata exceeds finite bounds");
    }
    Need(Read<float>(prefix, 0x7c) >= 0 && prefix[0x90] <= 1, "Common view dormant query/filter metadata is invalid");
    const float filter = Read<float>(prefix, 0x94);
    Need(std::isfinite(filter) && std::abs(filter) <= 1000000, "Common view dormant filter threshold is invalid");
    Config c{Read<float>(prefix, 0x68),
             Read<float>(prefix, 0x6c),
             Read<float>(prefix, 0x70),
             Read<float>(prefix, 0x74),
             Read<float>(prefix, 0x80),
             Read<float>(prefix, 0x84),
             point};
    c.queryMinimum = Read<float>(prefix, 0x60);
    c.queryMaximum = Read<float>(prefix, 0x64);
    c.queryRadius = Read<float>(prefix, 0x7c);
    c.queryThreshold = filter;
    c.queryReset = prefix[0x90] != 0;
    c.queryPixels = header[0xff] != 0;
    Validate(c);
    return c;
}
inline constexpr float kCameraReach = 1000000; // furthest the camera may be from the origin, on each axis
inline Outputs Evaluate(const Config &c, const std::array<float, 3> &previewEye, float filteredQuery)
{
    Validate(c);
    for (float value : previewEye)
        Need(std::isfinite(value) && std::abs(value) <= kCameraReach, "Common view camera exceeds finite geometry bounds");
    // PreviewXYZ=(SourceX,SourceZ,SourceY). Preserve native Y²+X²+Z² order.
    const float yy = previewEye[2] * previewEye[2], xx = previewEye[0] * previewEye[0],
                zz = previewEye[1] * previewEye[1];
    const float distance = std::sqrt((yy + xx) + zz);
    const auto outputs = c.controlPoint < 0
                             ? EfctPixelVisibilityHistory::Remap(0, 1, 1, c.alphaMinimum, c.alphaMaximum, c.sizeMinimum,
                                                                 c.sizeMaximum, 0, 0, 0)
                             : EfctPixelVisibilityHistory::Remap(
                                   filteredQuery, c.queryMinimum, c.queryMaximum, c.alphaMinimum, c.alphaMaximum,
                                   c.sizeMinimum, c.sizeMaximum, distance, c.distanceMinimum, c.distanceMaximum);
    Need(std::isfinite(outputs.opacity) && std::isfinite(outputs.size) && outputs.size >= 0 && outputs.size <= 1000000,
         "Common view output exceeds finite geometry bounds");
    return {outputs.opacity, outputs.size};
}
inline Outputs Evaluate(const Config &c, const std::array<float, 3> &previewEye)
{
    Need(!NeedsQuery(c), "Active common query requires the native draw context");
    return Evaluate(c, previewEye, 0);
}
inline float MaximumSize(const Config &c)
{
    Validate(c);
    return std::max(c.sizeMinimum, (c.sizeMaximum - c.sizeMinimum) * 1.f + c.sizeMinimum);
}
inline bool Canonicalize(std::vector<uint8_t> &prefix, const std::vector<uint8_t> &reference,
                         std::span<const uint8_t> header)
{
    if (!Decode(prefix, header) || reference.size() != 160)
        return false;
    // A no-CP unit-output reference remains the existing guarded common envelope.
    if (Read<int32_t>(reference, 0x98) != -1 || Read<float>(reference, 0x78) != 0)
        return false;
    const float alpha =
        (Read<float>(reference, 0x6c) - Read<float>(reference, 0x68)) * 1.f + Read<float>(reference, 0x68);
    const float size =
        (Read<float>(reference, 0x74) - Read<float>(reference, 0x70)) * 1.f + Read<float>(reference, 0x70);
    if (!std::isfinite(alpha) || !std::isfinite(size) || std::clamp(alpha, 0.f, 1.f) != 1 || size != 1)
        return false;
    for (size_t offset = 0x60; offset <= 0x8c; offset += 4)
        std::copy(reference.begin() + offset, reference.begin() + offset + 4, prefix.begin() + offset);
    prefix[0x90] = reference[0x90];
    std::copy(reference.begin() + 0x94, reference.begin() + 0x9c, prefix.begin() + 0x94);
    // Common strengths0..5F, padding91..93 and uncopied9C stay strictly compared.
    return true;
}
}
