// Bounded render_sprite_trail payload. Follows the native copier, CPU renderer
// and array-frame contract. CPU geometry is explicitly a reference path,
// not a claim of parity with the selected modern spline vertex shader.
#pragma once
#include <formats/core/render/preview/trail_geometry.h>
#include <foundation/core/render/preview/efct_sheet_timing.h>
#include <cstring>
namespace EfctTrailRenderer
{
struct Config
{
    EfctTrailGeometry::Config geometry;
    EfctSheetTiming::Renderer animation;
    float erosionHardness = 0;
    bool erosionEnabled = false;
    float dormantScalar32 = 1;
};
template <class T> inline T Read(std::span<const uint8_t> bytes, size_t at)
{
    EfctTrailGeometry::Need(at <= bytes.size() && sizeof(T) <= bytes.size() - at, "Truncated trail renderer payload");
    T out;
    std::memcpy(&out, bytes.data() + at, sizeof(T));
    return out;
}
inline Config Decode(std::span<const uint8_t> bytes)
{
    using EfctTrailGeometry::Need;
    Need(bytes.size() == 56, "Native trail renderer requires its56-byte payload");
    Config c;
    c.animation = {Read<float>(bytes, 0), false};
    Need(std::isfinite(c.animation.rate) && c.animation.rate >= 0 && c.animation.rate <= 1000000,
         "Invalid trail animation rate");
    c.geometry.rampSeconds = Read<float>(bytes, 4);
    c.geometry.maximumLength = Read<float>(bytes, 8);
    c.geometry.minimumLength = Read<float>(bytes, 12);
    Need(bytes[16] <= 1 && bytes[17] <= 1, "Invalid native trail width/time flag");
    c.geometry.constrainWidth = bytes[16] != 0;
    c.geometry.inverseDtDisabled = bytes[17] != 0;
    EfctTrailGeometry::Validate(c.geometry);
    for (size_t a = 0; a < 3; ++a)
        c.geometry.tailColorScale[a] = Read<float>(bytes, 20 + 4 * a);
    EfctTrailGeometry::Validate(c.geometry);
    // The native copier preserves this float at instanceD0. It is not read by the
    // CPU renderer, render key, binder, or the
    // guarded default modern packer; no value reaches shader inputs.
    // Preserve authored metadata instead of replacing the payload with 1.
    // Other modern packing/UV/direction modes remain independently guarded.
    c.dormantScalar32 = Read<float>(bytes, 32);
    Need(std::isfinite(c.dormantScalar32), "Invalid dormant trail renderer scalar32");
    Need(bytes[36] <= 1 && bytes[37] <= 1, "Invalid modern trail UV flip flag");
    c.geometry.flipU = bytes[36] != 0;
    c.geometry.flipV = bytes[37] != 0;
    Need(Read<int32_t>(bytes, 40) == -1 && Read<int32_t>(bytes, 44) == -1,
         "Trail observer-facing CP culling is not simulated");
    const float rawHardness = Read<float>(bytes, 48);
    Need(std::isfinite(rawHardness) && rawHardness >= 0 && rawHardness <= 1, "Invalid trail erosion hardness");
    // The engine stores the low byte of float(raw*255+2^23);
    // enables shader bit5 iff that byte is nonzero and uploads byte/255.
    const float packed = rawHardness * 255.f + 8388608.f;
    const auto quantized = std::bit_cast<uint32_t>(packed) & 255u;
    c.erosionEnabled = quantized != 0;
    c.erosionHardness = float(quantized) * .003921569f;
    Need(bytes[52] == 0, "Alternate trail frame-packing mode is not implemented");
    Need(bytes[53] <= 1 && bytes[54] <= 1, "Invalid modern trail length/direction mode");
    c.geometry.unitLength = bytes[53] != 0;
    c.geometry.reverseDirection = bytes[54] != 0;
    if (EfctTrailGeometry::ModernParameters(c.geometry))
        c.geometry.backend = EfctTrailGeometry::Backend::NativeModernParameterReference;
    // 18..19,38..39,55 are not read by the native payload copier.
    return c;
}
inline EfctSheetTiming::FramePair SelectValidated(std::span<const EfctSheetTiming::Sequence> sequences,
                                                  std::span<const uint8_t> slots, const Config &renderer, double age,
                                                  uint32_t sequence, uint32_t slices)
{
    const auto frame = EfctSheetTiming::SelectValidated(sequences, slots, renderer.animation, age, sequence, slices);
    return {frame.first, frame.first, 0};
}
}
