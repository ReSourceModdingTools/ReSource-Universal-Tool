#include "formats/datapoint_animation.hpp"
#include <bit>
#include <cmath>
#include <limits>
namespace rsr
{
namespace
{
// Independent bounded adapter from the native declared AnimQuat32, AnimPos64,
// AxisFixup and DP track layouts (format research: r-ex/rexx and rika). No stock
// CalcBone*_DP/Unpack implementation bodies are incorporated.
using Q = std::array<float, 4>;
using V = PreviewVec3;
[[noreturn]] void bad(const char *why)
{
    throw Error(std::string("Datapoint animation: ") + why);
}
int signed_bits(std::uint32_t value, unsigned bits)
{
    const auto sign = 1u << (bits - 1);
    return int((value ^ sign) - sign);
}
int signed_byte(std::uint8_t value)
{
    return value < 128 ? int(value) : int(value) - 256;
}
int signed_word(std::uint16_t value)
{
    return value < 32768 ? int(value) : int(value) - 65536;
}
float half(std::uint16_t value)
{
    const unsigned sign = value >> 15, exp = (value >> 10) & 31, mantissa = value & 1023;
    if (exp == 31)
        bad("nonfinite half component");
    float out = exp ? std::ldexp(1.f + float(mantissa) / 1024, int(exp) - 15) : std::ldexp(float(mantissa), -24);
    return sign ? -out : out;
}
Q normalized(Q q)
{
    float n = 0;
    for (float x : q)
    {
        if (!std::isfinite(x))
            bad("nonfinite quaternion");
        n += x * x;
    }
    if (n < 1e-20f)
        bad("zero quaternion");
    const float factor = 1 / std::sqrt(n);
    for (auto &x : q)
        x *= factor;
    return q;
}
Q product(const Q &a, const Q &b)
{
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
Q slerp(Q a, Q b, float t)
{
    float dot = 0;
    for (unsigned i = 0; i < 4; ++i)
        dot += a[i] * b[i];
    if (dot < 0)
    {
        for (auto &x : b)
            x = -x;
        dot = -dot;
    }
    dot = std::clamp(dot, 0.f, 1.f);
    float one = 1 - t, two = t;
    if (dot < .9995f)
    {
        const float angle = std::acos(dot), den = std::sin(angle);
        one = std::sin((1 - t) * angle) / den;
        two = std::sin(t * angle) / den;
    }
    for (unsigned i = 0; i < 4; ++i)
        a[i] = a[i] * one + b[i] * two;
    return normalized(a);
}
V lerp(V a, const V &b, float t)
{
    for (unsigned i = 0; i < 3; ++i)
        a[i] += t * (b[i] - a[i]);
    return a;
}
struct Cursor
{
    View bytes;
    std::uint64_t at = 0;
    std::uint64_t take(std::uint64_t size)
    {
        bytes.require(at, size);
        auto old = at;
        at += size;
        return old;
    }
};
struct Selection
{
    unsigned a = 0, b = 0;
    float blend = 0;
};
Selection points(Cursor &c, unsigned total, unsigned frames, float frame)
{
    if (!total)
        bad("empty datapoint set");
    Selection out;
    if (total >= frames)
    {
        out.a = unsigned(std::min(std::floor(frame), float(frames - 1)));
        out.b = std::min(out.a + 1, frames - 1);
        out.blend = frame - float(out.a);
        if (out.blend < 1.1920929e-7f)
            out.b = out.a;
        return out;
    }
    const auto index = c.take(total);
    for (unsigned i = 0; i < total; ++i)
    {
        auto value = c.bytes.u8(index + i);
        if (value >= frames || (i && value <= c.bytes.u8(index + i - 1)))
            bad("sparse frame indices are not increasing in section");
    }
    if (frame <= float(c.bytes.u8(index)))
        return {};
    if (frame >= float(c.bytes.u8(index + total - 1)))
    {
        out.a = out.b = total - 1;
        return out;
    }
    unsigned high = 1;
    while (high < total && float(c.bytes.u8(index + high)) < frame)
        ++high;
    out.a = high - 1;
    out.b = high;
    out.blend =
        (frame - float(c.bytes.u8(index + out.a))) / float(c.bytes.u8(index + out.b) - c.bytes.u8(index + out.a));
    return out;
}
unsigned base_record(View v, std::uint64_t packed, unsigned valid, unsigned stride, unsigned target, bool quat)
{
    unsigned covered = 0;
    for (unsigned i = 0; i < valid; ++i)
    {
        const unsigned gap =
            quat ? v.u32(packed + std::uint64_t(i) * stride) >> 26 : v.u16(packed + std::uint64_t(i) * stride + 6) >> 9;
        if (target - covered <= gap)
            return i;
        covered += gap + 1;
    }
    bad("packed base runs do not cover selected datapoint");
}
Q unpack_q(View v, std::uint64_t record, std::uint64_t fixup)
{
    const auto packed = v.u32(record);
    const unsigned scale = (packed >> 21) & 7, drop = (packed >> 24) & 3;
    float values[3]{};
    float sum = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        values[i] = (float(signed_bits((packed >> (i * 7)) & 127, 7)) + .5f) * (scale ? .011048543f : .0055242716f) +
                    float(signed_byte(v.u8(fixup + i))) * std::ldexp(.000021924432f, int(scale));
        sum += values[i] * values[i];
    }
    Q result{};
    unsigned source = 0;
    for (unsigned i = 0; i < 4; ++i)
        result[i] = i == drop ? std::sqrt(std::max(0.f, 1 - sum)) : values[source++];
    return result;
}
V unpack_p(View v, std::uint64_t record, std::uint64_t fixup)
{
    V out{};
    const float scale = float((v.u16(record + 6) & 511) + 1);
    for (unsigned i = 0; i < 3; ++i)
        out[i] = (float(signed_word(v.u16(record + i * 2))) + float(signed_byte(v.u8(fixup + i))) / 100.f) * scale;
    return out;
}
Q rotation(Cursor &c, unsigned frames, float frame)
{
    auto header = c.take(2);
    const auto valid = c.bytes.u8(header), total = c.bytes.u8(header + 1);
    if (!valid || !total || valid > total)
        bad("invalid quaternion datapoint counts");
    auto choice = points(c, total, frames, frame);
    const auto data = c.take(std::uint64_t(valid) * 4), fix = c.take(std::uint64_t(total) * 3);
    auto a = unpack_q(c.bytes, data + 4 * base_record(c.bytes, data, valid, 4, choice.a, true), fix + 3 * choice.a);
    if (choice.a == choice.b)
        return a;
    auto b = unpack_q(c.bytes, data + 4 * base_record(c.bytes, data, valid, 4, choice.b, true), fix + 3 * choice.b);
    return slerp(a, b, choice.blend);
}
V position(Cursor &c, unsigned frames, float frame, bool virtual_position)
{
    if (virtual_position)
    {
        auto header = c.take(3);
        const auto total = c.bytes.u8(header);
        if (!total)
            bad("empty virtual position datapoints");
        const float scale = half(c.bytes.u16(header + 1)) / 127.f;
        auto choice = points(c, total, frames, frame);
        const auto data = c.take(std::uint64_t(total) * 3);
        auto value = [&](unsigned point) {
            V out{};
            for (unsigned i = 0; i < 3; ++i)
                out[i] = float(signed_byte(c.bytes.u8(data + point * 3 + i))) * scale;
            return out;
        };
        return lerp(value(choice.a), value(choice.b), choice.blend);
    }
    auto header = c.take(2);
    const auto valid = c.bytes.u8(header), total = c.bytes.u8(header + 1);
    if (!total)
        return {};
    if (!valid || valid > total)
        bad("invalid position datapoint counts");
    auto choice = points(c, total, frames, frame);
    const auto data = c.take(std::uint64_t(valid) * 8), fix = c.take(std::uint64_t(total) * 3);
    return lerp(unpack_p(c.bytes, data + 8 * base_record(c.bytes, data, valid, 8, choice.a, false), fix + 3 * choice.a),
                unpack_p(c.bytes, data + 8 * base_record(c.bytes, data, valid, 8, choice.b, false), fix + 3 * choice.b),
                choice.blend);
}
V scale(Cursor &c, unsigned frames, float frame)
{
    const auto total = c.bytes.u8(c.take(1));
    auto choice = points(c, total, frames, frame);
    const auto data = c.take(std::uint64_t(total) * 6);
    auto value = [&](unsigned point) {
        V out{};
        for (unsigned i = 0; i < 3; ++i)
            out[i] = half(c.bytes.u16(data + point * 6 + i * 2));
        return out;
    };
    return lerp(value(choice.a), value(choice.b), choice.blend);
}
}
DatapointBoneSample decode_datapoint_bone(std::span<const std::uint8_t> payload, unsigned flags, unsigned frames,
                                          float frame)
{
    if (!frames || !std::isfinite(frame) || frame < 0 || frame > float(frames - 1))
        bad("sample frame outside declared section");
    if (flags & ~15u)
        bad("optimized datapoint flag10/20 profile is not established");
    Cursor cursor{View{payload}};
    DatapointBoneSample out;
    if (flags & 2)
        out.transform.rotation = rotation(cursor, frames, frame);
    if (flags & 1)
        out.transform.position = position(cursor, frames, frame, (flags & 8) != 0);
    if (flags & 4)
        out.transform.scale = scale(cursor, frames, frame);
    out.consumed = std::size_t(cursor.at);
    return out;
}
std::vector<AnimationTransform> sample_datapoint_block(std::span<const std::uint8_t> bytes,
                                                       std::span<const AnimationTransform> bind, unsigned frames,
                                                       float frame, bool delta, unsigned width)
{
    if (!frames || !std::isfinite(frame) || frame < 0 || frame > float(frames - 1))
        bad("sample frame outside declared section");
    if ((width != 4 && width != 6) || bind.empty() || bind.size() > 65535)
        bad("bone count or packed flag width exceeds profile");
    View v{bytes};
    const auto flag_bytes = (bind.size() * width + 7) / 8;
    v.require(0, flag_bytes);
    std::uint64_t cursor = (flag_bytes + 1) & ~std::uint64_t(1);
    std::vector<AnimationTransform> output;
    output.reserve(bind.size());
    for (std::size_t bone = 0; bone < bind.size(); ++bone)
    {
        unsigned flags = 0;
        for (unsigned bit = 0; bit < width; ++bit)
        {
            const auto index = bone * width + bit;
            flags |= ((v.u8(index / 8) >> (index % 8)) & 1) << bit;
        }
        AnimationTransform value;
        if (flags & 7)
        {
            v.require(cursor, 2);
            const auto length = v.u16(cursor) & 8191;
            if (length < 2)
                bad("declared bone record is shorter than header");
            v.require(cursor, length);
            value = decode_datapoint_bone(v.slice(cursor + 2, length - 2).bytes, flags, frames, frame).transform;
            cursor += length;
        }
        else if (flags & ~15u)
            bad("optimized datapoint flags require a distinct decoder");
        if (!delta)
        {
            const auto q = normalized(bind[bone].rotation);
            value.rotation = product(q, value.rotation);
            const Q vector{value.position[0], value.position[1], value.position[2], 0},
                inverse{-q[0], -q[1], -q[2], q[3]};
            const auto rotated = product(product(q, vector), inverse);
            for (unsigned i = 0; i < 3; ++i)
                value.position[i] = rotated[i] + bind[bone].position[i];
        }
        output.push_back(value);
    }
    return output;
}
}

namespace rsr
{
void test_datapoint_animation()
{
    auto need = [](bool okay, const char *why) {
        if (!okay)
            throw Error(std::string("DP selftest: ") + why);
    };
    auto close = [](float a, float b) {
        return std::abs(a - b) < 1e-4f;
    };
    Bytes position{1, 2, 2, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 100, 0, 0};
    auto p = decode_datapoint_bone(position, 1, 2, .5f);
    need(close(p.transform.position[0], 2.5f) && p.consumed == position.size(),
         "packed run position and signed per-point fixup");
    Bytes virtual_pos{2, 0, 0x3c, 0, 2, 129, 0, 0, 127, 0, 0};
    auto vp = decode_datapoint_bone(virtual_pos, 9, 3, 1);
    need(close(vp.transform.position[0], 0) && vp.consumed == virtual_pos.size(),
         "sparse virtual-position half scale and midpoint");
    Bytes scaling{2, 0, 0x3c, 0, 0x3c, 0, 0x3c, 0, 0x42, 0, 0x42, 0, 0x42};
    auto s = decode_datapoint_bone(scaling, 4, 2, .5f);
    need(close(s.transform.scale[0], 2) && s.consumed == scaling.size(), "dense half scale interpolation");
    Bytes quaternion{1, 1, 0, 0, 0, 3, 0, 0, 0};
    auto q = decode_datapoint_bone(quaternion, 2, 1, 0);
    float norm = 0;
    for (float x : q.transform.rotation)
        norm += x * x;
    need(close(norm, 1) && q.transform.rotation[3] > .99f, "dropped-axis quaternion unpack");
    Bytes empty_pos{0, 0};
    auto zero = decode_datapoint_bone(empty_pos, 1, 1, 0);
    need(zero.consumed == 2 && zero.transform.position == PreviewVec3{}, "explicit empty position offset");
    std::vector<AnimationTransform> bind(2);
    bind[0].position = {10, 0, 0};
    bind[0].rotation = {0, 0, .7071067812f, .7071067812f};
    bind[0].scale = {4, 5, 6};
    bind[1].position = {0, 8, 0};
    Bytes block{1, 0, 18, 0};
    block.insert(block.end(), position.begin(), position.end());
    auto pose = sample_datapoint_block(block, bind, 2, .5f, false, 6);
    need(close(pose[0].position[0], 10) && close(pose[0].position[1], 2.5f) && pose[0].scale == PreviewVec3{1, 1, 1} &&
             pose[1].position == bind[1].position,
         "6-bit flags and native DP rest orientation/scale semantics");
    auto delta = sample_datapoint_block(block, bind, 2, .5f, true, 6);
    need(close(delta[0].position[0], 2.5f) && close(delta[0].position[1], 0), "delta samples omit rest composition");
    auto reject = [&](auto fn) {
        bool failed = false;
        try
        {
            fn();
        }
        catch (const Error &)
        {
            failed = true;
        }
        need(failed, "malformed DP payload accepted");
    };
    reject([&] { decode_datapoint_bone(std::span<const std::uint8_t>(position).first(15), 1, 2, 0); });
    reject([&] { decode_datapoint_bone(position, 17, 2, 0); });
    reject([&] { decode_datapoint_bone(position, 1, 2, 2); });
    reject([&] { decode_datapoint_bone(position, 1, 0, 0); });
    auto indices = virtual_pos;
    indices[4] = 0;
    reject([&] { decode_datapoint_bone(indices, 9, 3, 1); });
    auto short_run = position;
    short_run[9] = 0;
    reject([&] { decode_datapoint_bone(short_run, 1, 2, 1); });
    auto size = block;
    size[2] = 255;
    reject([&] { sample_datapoint_block(size, bind, 2, 0, false, 6); });
}
}
