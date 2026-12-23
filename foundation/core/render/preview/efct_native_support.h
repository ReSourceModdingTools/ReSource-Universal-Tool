// Native EFCT runtime support: particle default channels, collection seeds and the
// shared work ledger. Moved verbatim from the retired preview core
// (efct_channel_runtime.h / efct_collection_seed.h / efct_work_budget.h).
#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace EfctNative
{
// ---- Particle default channels; 25 attributes ----
namespace Channels
{
using Words = std::array<uint32_t, 3>;
inline constexpr uint32_t ChannelCount = 25, VectorMask = 0x228045;
inline void Need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
inline uint32_t Components(uint32_t channel)
{
    Need(channel < ChannelCount, "Unknown particle channel");
    return VectorMask & (1u << channel) ? 3 : 1;
}
struct Defaults
{
    std::array<Words, ChannelCount> words{};
    void Scalar(uint32_t channel, float value)
    {
        Need(Components(channel) == 1, "Scalar write to vector default");
        words[channel][0] = std::bit_cast<uint32_t>(value);
    }
    void Vector(uint32_t channel, const std::array<float, 3> &value)
    {
        Need(Components(channel) == 3, "Vector write to scalar default");
        for (size_t axis = 0; axis < 3; ++axis)
            words[channel][axis] = std::bit_cast<uint32_t>(value[axis]);
    }
};
template <class T> inline T ReadHeader(std::span<const uint8_t> bytes, size_t offset)
{
    Need(offset <= bytes.size() && sizeof(T) <= bytes.size() - offset, "Truncated native particle defaults");
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}
inline Defaults NativeDefaults(std::span<const uint8_t> header)
{
    Need(header.size() == 0x140, "Missing native particle defaults header");
    Defaults out;
    out.Scalar(1, 1);
    out.Scalar(3, ReadHeader<float>(header, 0xa4));
    out.Scalar(4, ReadHeader<float>(header, 0xb0));
    out.Scalar(5, ReadHeader<float>(header, 0xb4));
    const float scale = ReadHeader<float>(header, 0xac);
    std::array<float, 3> color{};
    for (size_t axis = 0; axis < 3; ++axis)
    {
        const float v = (float(header[0xa8 + axis]) / 255.f) * scale;
        color[axis] = v * v;
    }
    out.Vector(6, color);
    out.Scalar(7, float(header[0xab]) / 255.f);
    out.Scalar(9, float(ReadHeader<int32_t>(header, 0xc8)));
    out.Scalar(10, .1f);
    out.Scalar(13, float(ReadHeader<int32_t>(header, 0xcc)));
    out.Scalar(16, 1);
    out.Scalar(19, ReadHeader<float>(header, 0xc4) * .017453292f);
    out.Vector(21, {ReadHeader<float>(header, 0xb8), ReadHeader<float>(header, 0xbc), ReadHeader<float>(header, 0xc0)});
    out.Scalar(23, 1);
    for (uint32_t channel = 0; channel < ChannelCount; ++channel)
        for (uint32_t axis = 0; axis < Components(channel); ++axis)
            Need(std::isfinite(std::bit_cast<float>(out.words[channel][axis])), "Native default channel is nonfinite");
    return out;
}
}
// ---- Collection seeds (S3 constructor) ----
// Definition +0x12c overrides the supplied seed when nonzero. The direct-child loop
// increments its own configured seed by 129 per link; recursion does not return a
// changed seed to its parent. Zero is absorbing. Native automatic allocation for a
// zero configured seed is an external input; the viewer's seed is supplied separately.
namespace Seed
{
inline uint32_t Authored(std::span<const uint8_t> header)
{
    if (header.size() != 0x140)
        throw std::runtime_error("Missing native collection seed header");
    uint32_t value;
    std::memcpy(&value, header.data() + 0x12c, 4);
    return value;
}
inline constexpr uint32_t Effective(uint32_t authored, uint32_t supplied)
{
    return authored ? authored : supplied;
}
inline constexpr uint32_t NextChildInput(uint32_t preceding)
{
    return preceding ? preceding + uint32_t(0x81) : 0;
}
struct Binding
{
    uint32_t configured = 0, runtime = 0;
    bool anchored = false;
};
inline constexpr Binding Root(uint32_t authored, uint32_t viewerSupplied)
{
    return {authored, authored ? authored : viewerSupplied, authored != 0};
}
// incoming is the per-link value produced by NextChildInput on the parent's sibling
// iterator, BEFORE the child's own authored override is applied.
inline constexpr Binding Child(uint32_t authored, uint32_t incoming, bool parentAnchored, uint32_t viewerFallback)
{
    const uint32_t configured = Effective(authored, parentAnchored ? incoming : 0);
    return {configured, configured ? configured : viewerFallback, parentAnchored || authored != 0};
}
}
// ---- Shared local work accounting for independently simulated collections ----
// The game has no such budget; these guards only keep the preview/report responsive.
// Limits are per evaluation call (incremental evaluation charges only the ticks it
// actually advances) and are sized per program from native caps by the runtime
// (Program::workTicks/workPool: preview window + warm-up steps x instances / x particle
// capacity clamp [1,5000]); the defaults below apply when no program sizing is given.
struct WorkLedger
{
    uint64_t replay = 0, pool = 0, poolTicks = 0;
    uint64_t maxReplay = 1000000, maxPool = 2000000, maxTicks = 120000;
    static void Add(uint64_t &current, uint64_t amount, uint64_t maximum, const char *why)
    {
        if (current > maximum || amount > maximum - current)
            throw std::runtime_error(why);
        current += amount;
    }
    void ChargeReplay(uint64_t amount)
    {
        Add(replay, amount, maxReplay, "Composed replay exceeds aggregate work budget");
    }
    void ChargePool(uint64_t amount) { Add(pool, amount, maxPool, "Composed pool exceeds aggregate work budget"); }
    void ChargeTicks(uint64_t amount)
    {
        Add(poolTicks, amount, maxTicks, "Composed pool exceeds aggregate update budget");
    }
};
}
