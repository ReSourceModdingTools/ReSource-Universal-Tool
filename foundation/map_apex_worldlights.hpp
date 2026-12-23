#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace rsr::map::worldlights
{
using Bytes = std::span<const std::uint8_t>;
inline constexpr unsigned reserved = 32, capacity = 0x4000;

// S3 0x36. Copy unaligned bytes before accessing floats.
struct Record
{
    float position[3], rgb[3], direction[3], unused[2], shadow_bias, unused48;
    std::uint32_t type, style;
    float inner, outer, exponent, radius, constant, linear, quadratic;
    std::uint32_t flags, unused92, unused96;
    float emitter_radius, highlight_size, specular;
};
static_assert(sizeof(Record) == 112 && offsetof(Record, type) == 52 && offsetof(Record, flags) == 88);

// HardwareLight, asm6/10101769237052759022.asm.txt:236-262.
struct alignas(16) HardwareLight
{
    std::uint32_t properties;
    float emitter_radius;
    std::uint32_t shader_flags;
    float highlight_size, position[3], inverse_radius, inverse_radius_sq, linear, quadratic, specular;
    float spot_dir[3], spot_bias, axis_x[3], exponent_select, axis_y[3];
    std::uint32_t shadowed;
    float rgb[3], shadow_bias, shadow_rect[4];
};
static_assert(sizeof(HardwareLight) == 128 && offsetof(HardwareLight, shadowed) == 92);

inline Record read(Bytes bytes, std::size_t index)
{
    Record r;
    std::memcpy(&r, bytes.data() + index * sizeof r, sizeof r);
    return r;
}

inline bool valid(Bytes bytes)
{
    if (bytes.size() % sizeof(Record) || bytes.size() / sizeof(Record) > capacity - reserved)
        return false;
    bool started = false;
    for (std::size_t i = 0; i < bytes.size() / sizeof(Record); ++i)
    {
        if (read(bytes, i).type != 5)
            started = true;
        else if (started)
            return false; // never silently renumber non-prefix ambient records
    }
    return true;
}

// The zero-radius retry is included.
inline float radius(const Record &r, float fallback)
{
    const auto &c = r.rgb;
    const float threshold = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]) / 0.03f;
    const float l = r.linear, q = r.quadratic;
    if (q == 0)
        return l == 0 ? fallback : (threshold - r.constant) / l;
    const float d = l * l - (r.constant - threshold) * q * 4.f;
    if (!(d >= 0))
        return fallback;
    return (std::max)(0.f, (std::sqrt(d) - l) / (q + q));
}

inline HardwareLight convert(Record r, float min_cos)
{
    HardwareLight h{};
    std::copy_n(r.rgb, 3, h.rgb);
    // The converter's +92 bit is a CPU presence bit. The engine replaces
    // it with actual atlas residency (zero after).
    if (r.type == 3)
    {
        h.properties = 3;
        h.highlight_size = r.highlight_size;
        for (unsigned i = 0; i < 3; ++i)
            h.position[i] = -r.direction[i];
        h.spot_bias = 1;
        return h;
    }
    if (r.type != 1 && r.type != 2)
        return h;
    if (r.constant == 0 && r.linear == 0 && r.quadratic == 0)
        r.quadratic = 1;
    if (r.radius == 0)
        r.radius = radius(r, 2000.f);
    if (r.radius == 0)
        r.radius = radius(r, std::sqrt((std::numeric_limits<float>::max)()));
    h.properties = (r.flags >> 2) & 2;
    h.shader_flags = (r.flags >> 5) & 1;
    h.emitter_radius = r.emitter_radius;
    h.specular = r.specular;
    h.shadow_bias = r.shadow_bias;
    std::copy_n(r.position, 3, h.position);
    h.inverse_radius = 1.f / r.radius;
    h.inverse_radius_sq = h.inverse_radius * h.inverse_radius;
    // Preserve FXC-era engine arithmetic, including IEEE results for singular inputs.
    const float a = r.radius * r.quadratic * r.radius;
    const float k = -1.0000005f / (r.radius * r.linear + a);
    h.linear = k * r.radius * r.linear;
    h.quadratic = k * a;
    h.spot_bias = 1;
    if (r.type == 2)
    {
        if (r.exponent == 0)
            r.exponent = 1;
        if (r.outer < min_cos)
            r.outer = min_cos;
        const float delta = r.inner - r.outer;
        const float scale = r.exponent <= .5f || delta < 1e-10f ? 100000.f : 1.f / delta;
        h.shader_flags |= 2;
        for (unsigned i = 0; i < 3; ++i)
            h.spot_dir[i] = -(scale * r.direction[i]);
        h.spot_bias = -(r.outer * scale);
        h.exponent_select = std::clamp(r.exponent - 1.f, 0.f, 1.f);
    }
    return h;
}

// For a resident local shadow atlas entry.
inline void set_shadow(HardwareLight &h, std::span<const float, 8> basis, std::span<const float, 4> rect)
{
    std::copy_n(rect.data(), 4, h.shadow_rect);
    h.shadowed = rect[0] != 0 || rect[1] != 0 || rect[2] != 0 || rect[3] != 0;
    if (!h.shadowed)
        return;
    const auto &d = h.spot_dir;
    const float scale = -.5f * std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (unsigned i = 0; i < 3; ++i)
    {
        h.axis_x[i] = scale * basis[i];
        h.axis_y[i] = -(scale * basis[i + 4]);
    }
}

inline std::vector<HardwareLight> build(Bytes bytes, float max_cone_degrees = 85.f)
{
    if (bytes.empty() || !valid(bytes))
        return {};
    std::vector<HardwareLight> rows(capacity);
    for (unsigned i = 0; i < reserved; ++i)
        rows[i].shadowed = 0x4001;
    const float min_cos = std::cos((max_cone_degrees / 180.f) * 3.1415927f);
    unsigned next = reserved;
    for (std::size_t i = 0; i < bytes.size() / sizeof(Record); ++i)
    {
        auto r = read(bytes, i);
        if (r.type != 5)
            rows[next++] = convert(r, min_cos);
    }
    // The retired tail is marked after the full reset.
    for (; next < capacity; ++next)
        rows[next].shadowed = 0x4001;
    return rows;
}
}
