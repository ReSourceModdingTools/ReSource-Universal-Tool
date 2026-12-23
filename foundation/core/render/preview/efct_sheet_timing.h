// Bounded S3 structured-sprite frame selection, as the game's packers do.
// Source/layout credits: r-ex / RSX, r-ex/rexx and rika. No game code is executed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
namespace EfctSheetTiming
{
struct Sequence
{
    uint32_t start = 0, count = 0;
    float duration = 0;
    bool loop = false;
};
// singleSlice: native non-packer sprite samplers (MATL+0xF3 != 4: afe8e0/afec90/aff330/aff980)
// and trails draw one slice with no blend. countScaledFps: variants 4/7 FPS mode uses
// rate*frameCount/frameSpan (an extra x frameCount compared with the packers b007f0/b00450/b00090).
struct Renderer
{
    float rate = 0;
    bool divideByDuration = false;
    bool singleSlice = false;
    bool countScaledFps = false;
};
struct FramePair
{
    uint32_t first = 0, second = 0;
    float blend = 0;
};
inline void Need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
// Equal to D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION; kept literal so this header stays free of <d3d11.h>.
inline constexpr uint32_t kTextureArraySliceLimit = 2048;
inline void Validate(std::span<const Sequence> sequences, std::span<const uint8_t> slots, uint32_t arraySlices)
{
    // Counts are bounded by the data; 2048 is the D3D11 Texture2DArray slice limit the preview samples.
    Need(!sequences.empty(), "Invalid particle sheet sequence count");
    Need(!slots.empty(), "Invalid particle sheet slot count");
    Need(arraySlices > 0 && arraySlices <= kTextureArraySliceLimit, "Invalid particle texture array size");
    for (const auto &sequence : sequences)
    {
        Need(sequence.count > 0 && sequence.count <= 65535 && sequence.start <= slots.size() &&
                 sequence.count <= slots.size() - sequence.start,
             "Particle sheet sequence leaves its slot table");
        Need(std::isfinite(sequence.duration) && sequence.duration >= 0, "Invalid particle sheet sequence duration");
        // Slice IDs >= arraySlices are not rejected: the native samplers do no validation and the GPU
        // clamps the Texture2DArray index (shipped exp_burst/electric_arc_anim reference up to 128).
    }
}
inline FramePair SelectValidated(std::span<const Sequence> sequences, std::span<const uint8_t> slots,
                                 const Renderer &renderer, double ageSeconds, uint32_t requestedSequence,
                                 uint32_t arraySlices)
{
    Need(!sequences.empty() && arraySlices > 0 && arraySlices <= kTextureArraySliceLimit,
         "Invalid validated particle sheet");
    Need(std::isfinite(renderer.rate) && renderer.rate >= 0 && renderer.rate <= 1000000,
         "Invalid sprite animation rate");
    Need(std::isfinite(ageSeconds) && ageSeconds >= 0 && ageSeconds <= 3600000, "Invalid sprite animation age");
    const auto &sequence = sequences[std::min<size_t>(requestedSequence, sequences.size() - 1)];
    Need(sequence.count > 0 && sequence.start <= slots.size() && sequence.count <= slots.size() - sequence.start,
         "Invalid validated sequence extent");
    float rate = renderer.rate;
    if (renderer.divideByDuration)
    {
        Need(sequence.duration > 0, "Duration-scaled sprite animation needs positive sequence duration");
        rate /= sequence.duration;
        if (renderer.countScaledFps)
            rate *= static_cast<float>(sequence.count);
    }
    // The native packer performs these operations as float before conversion.
    // Local bounds avoid negative/overflow casts and loss of fractional precision;
    // the game's eventual huge-coordinate integer wrapping is not reproduced.
    const float coordinate = (rate * static_cast<float>(ageSeconds)) * static_cast<float>(sequence.count);
    Need(std::isfinite(coordinate) && coordinate >= 0 && coordinate <= 16777214.f,
         "Sprite animation frame coordinate exceeds preview precision budget");
    const uint32_t current = static_cast<uint32_t>(coordinate), next = current + 1;
    const uint32_t a = sequence.loop ? current % sequence.count : std::min(current, sequence.count - 1);
    const uint32_t b = sequence.loop ? next % sequence.count : std::min(next, sequence.count - 1);
    // Nonlooping native playback keeps the fractional coefficient after its end;
    // both slice IDs then point at the final frame, so the coefficient is harmless.
    // D3D11 clamps an out-of-range Texture2DArray slice to the last slice.
    const uint32_t sa = std::min<uint32_t>(slots[sequence.start + a], arraySlices - 1),
                   sb = std::min<uint32_t>(slots[sequence.start + b], arraySlices - 1);
    if (renderer.singleSlice)
        return {sa, sa, 0.f};
    return {sa, sb, coordinate - static_cast<float>(current)};
}
inline FramePair Select(std::span<const Sequence> sequences, std::span<const uint8_t> slots, const Renderer &renderer,
                        double ageSeconds, uint32_t requestedSequence, uint32_t arraySlices)
{
    Validate(sequences, slots, arraySlices);
    return SelectValidated(sequences, slots, renderer, ageSeconds, requestedSequence, arraySlices);
}
}
