#include "formats/asset_profiles.hpp"
#include "formats/datapoint_animation.hpp"
#include "formats/animation_preview.hpp"
#include "formats/material.hpp"
#include "formats/rig_profile.hpp"
#include "formats/sequence.hpp"
#include "formats/sequence_context.hpp"
#include <bit>
#include <cstdio>
#include <cmath>
#include <functional>
#include <numbers>
#include <map>
#include <set>

// Original implementation from declarative ReSource catalogs006/017/071 and
// S3 engine value decoding. Format research: r-ex/rexx and rika.
namespace rsr
{
namespace
{
using U = std::uint64_t;
[[noreturn]] void bad(std::string_view why)
{
    throw Error("animation preview: " + std::string(why));
}
int si(View v, U at)
{
    return std::bit_cast<std::int32_t>(v.u32(at));
}
float real(View v, U at)
{
    const auto value = std::bit_cast<float>(v.u32(at));
    if (!std::isfinite(value))
        bad("nonfinite stored float");
    return value;
}
U relative(View v, U base, U field)
{
    const auto delta = si(v, field);
    const auto result = static_cast<std::int64_t>(base) + delta;
    if (result < 0)
        bad("relative pointer precedes buffer");
    v.require(result, 1);
    return static_cast<U>(result);
}
std::string text(View v, U base, U field)
{
    return v.u32(field) ? v.cstring(relative(v, base, field), 65536) : std::string{};
}
float half(std::uint16_t bits)
{
    const auto sign = (bits & 0x8000) ? -1.f : 1.f;
    const auto exponent = (bits >> 10) & 31, mantissa = bits & 1023;
    if (exponent == 31)
        bad("nonfinite packed half");
    return sign * (exponent ? std::ldexp(1.f + float(mantissa) / 1024.f, int(exponent) - 15)
                            : std::ldexp(float(mantissa), -24));
}
PreviewVec3 half3(View v, U at)
{
    return {half(v.u16(at)), half(v.u16(at + 2)), half(v.u16(at + 4))};
}
std::array<float, 4> normalized(std::array<float, 4> q)
{
    float norm = 0;
    for (auto x : q)
        norm += x * x;
    if (!std::isfinite(norm) || norm < 1e-12f)
        bad("invalid quaternion");
    const auto inverse = 1.f / std::sqrt(norm);
    for (auto &x : q)
        x *= inverse;
    return q;
}
std::array<float, 4> quat64(View v, U at)
{
    const auto packed = v.u64(at);
    std::array<float, 4> q{};
    float sum = 0;
    for (unsigned a = 0; a < 3; ++a)
    {
        q[a] = (float((packed >> (a * 21)) & 0x1fffff) - 1048576.f) / 1048576.5f;
        sum += q[a] * q[a];
    }
    if (sum > 1.00001f)
        bad("packed quaternion exceeds unit sphere");
    q[3] = std::sqrt(std::max(0.f, 1.f - sum)) * ((packed >> 63) ? -1.f : 1.f);
    return normalized(q);
}
std::array<float, 4> blend_quat(std::array<float, 4> a, std::array<float, 4> b, float f)
{
    float dot = 0;
    for (unsigned i = 0; i < 4; ++i)
        dot += a[i] * b[i];
    if (dot < 0)
        for (auto &x : b)
            x = -x;
    for (unsigned i = 0; i < 4; ++i)
        a[i] = (1 - f) * a[i] + f * b[i];
    return normalized(a);
}
PreviewMatrix product(const PreviewMatrix &a, const PreviewMatrix &b)
{
    PreviewMatrix out{};
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 4; ++col)
        {
            for (unsigned k = 0; k < 3; ++k)
                out[row * 4 + col] += a[row * 4 + k] * b[k * 4 + col];
            if (col == 3)
                out[row * 4 + col] += a[row * 4 + 3];
        }
    return out;
}
PreviewMatrix matrix(const AnimationTransform &t)
{
    const auto q = normalized(t.rotation);
    const auto x = q[0], y = q[1], z = q[2], w = q[3];
    PreviewMatrix out{1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),     t.position[0],
                      2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),     t.position[1],
                      2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y), t.position[2]};
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col)
            out[row * 4 + col] *= t.scale[col];
    return out;
}
struct Descriptor
{
    AnimationInfo info;
    U anim = 0, seq = 0;
    unsigned flags = 0, section_frames = 0, profile = 7, stall_frames = 0;
    bool stall = false, compact = false;
    unsigned shared_weights = 0, flag_width = 4;
    bool asqd = false;
    U anim_data_guid = 0, movement = 0, movement_array = 0;
    unsigned movement_count = 0;
};
// Bones of a v7 weight list. The list has no count of its own: the rig that owns the sequence supplies it, as in the
// game. Without a rig only a modifier table right after the list tells the count; 0 when it is not known. For a rig that
// does not fit, the count that the sequence itself shows.
unsigned sequence_weight_bones(View v, unsigned rig_bones)
{
    const U weights = v.u32(156), modifiers = v.u32(184);
    if (modifiers && (modifiers < weights || (modifiers - weights) % 4))
        bad("invalid packed weight span");
    const U span = modifiers ? (modifiers - weights) / 4 : 0;
    if (!rig_bones || span == rig_bones)
        return unsigned(std::min<U>(span, UINT32_MAX));
    // Another table may follow the list first. The closest one ends it, so the bones of the rig have to fit before it,
    // and fill it when there is a modifier table to compare with.
    U end = v.size();
    for (const U field : {4, 8, 28, 60, 152, 160, 168, 172, 184, 200})
        if (const U at = v.u32(field); at > weights)
            end = std::min(end, at);
    const U room = end > weights ? (end - weights) / 4 : 0;
    if (modifiers ? room == rig_bones : room >= rig_bones)
        return rig_bones;
    return unsigned(std::min<U>(modifiers ? span : room, UINT32_MAX));
}
// A rate of 0 is a still: the game takes a duration of 0 for it and never moves its cycle on (Studio_Duration, 1401d6100).
void set_clip_timing(AnimationInfo &info, const char *fault)
{
    if (info.fps < 0 || info.fps > 10000 || !info.frames || info.frames > 1000000)
        bad(fault);
    info.duration = info.fps > 0 ? (info.frames - 1) / double(info.fps) : 0;
}
Descriptor describe(View v, unsigned blend, unsigned rig_bones = 0)
{
    v.require(0, 208);
    Descriptor d;
    d.info.name = text(v, 0, 4);
    d.info.activity = text(v, 0, 8);
    d.info.looping = (v.u32(12) & 1) != 0;
    d.info.sequence_flags = v.u32(12);
    d.info.blends = v.u32(56);
    d.info.grid = {v.u32(68), v.u32(72)};
    d.info.events = v.u32(24);
    d.info.autolayers = v.u32(148);
    if (!d.info.blends || d.info.blends > 65536 || blend >= d.info.blends)
        bad("blend selection outside sequence grid");
    if (U(v.u32(68)) * v.u32(72) != d.info.blends)
        bad("invalid blend grid");
    d.info.bones = sequence_weight_bones(v, rig_bones);
    if (d.info.bones > 4096)
        bad("bone count exceeds supported limit");
    v.require(v.u32(156), U(d.info.bones) * 4);
    const auto blends = relative(v, 0, 60);
    v.require(blends, U(d.info.blends) * 4);
    if (!v.u32(blends + U(blend) * 4))
        bad("native sequence has a missing animation descriptor (zero blend offset); Alpha also skips playback");
    d.anim = relative(v, 0, blends + U(blend) * 4);
    v.require(d.anim, 52);
    d.info.clip = text(v, d.anim, d.anim + 4);
    d.info.fps = real(v, d.anim + 8);
    d.flags = v.u32(d.anim + 12);
    d.info.animation_flags = d.flags;
    d.info.frames = v.u32(d.anim + 16);
    set_clip_timing(d.info, "invalid frame count or rate");
    d.info.delta = (d.flags & 4) != 0;
    d.movement_count = v.u32(d.anim + 20);
    if (d.movement_count)
    {
        if (d.movement_count > 65536)
            bad("movement array count exceeds limit");
        d.movement_array = relative(v, d.anim, d.anim + 24);
        v.require(d.movement_array, U(d.movement_count) * 44);
    }
    if ((d.flags & 0x40000) && v.u32(d.anim + 28))
        d.movement = relative(v, d.anim, d.anim + 28);
    d.section_frames = (d.flags & 0x20000) ? v.u32(d.anim + 48) : 0;
    if (d.section_frames > 1000000)
        bad("invalid section frame count");
    return d;
}
Descriptor describe_studio(View v, unsigned sequence, unsigned blend)
{
    v.require(0, 408);
    const auto version = v.u32(4);
    const bool tf1 = version == 52;
    if (v.u32(0) != 0x54534449 || (version != 52 && version != 53) || v.u32(tf1 ? 76 : 80) != v.size())
        bad("native sequence playback requires complete IDST52/53");
    const auto count = v.u32(tf1 ? 188 : 192), table = v.u32(tf1 ? 192 : 196), anim_count = v.u32(tf1 ? 180 : 184),
               anim_table = v.u32(tf1 ? 184 : 188), bones = v.u32(tf1 ? 156 : 160);
    const U seq_stride = tf1 ? 212 : 232, anim_stride = tf1 ? 100 : 92;
    if (count > 10000 || anim_count > 100000 || !bones || bones > 4096 || sequence >= count)
        bad("invalid embedded sequence selection/counts");
    v.require(table, U(count) * seq_stride);
    v.require(anim_table, U(anim_count) * anim_stride);
    const U seq = table + U(sequence) * seq_stride;
    Descriptor d;
    d.profile = version;
    d.seq = seq;
    d.info.name = text(v, seq, seq + 4);
    d.info.activity = text(v, seq, seq + 8);
    d.info.looping = (v.u32(seq + 12) & 1) != 0;
    d.info.sequence_flags = v.u32(seq + 12);
    d.info.bones = bones;
    d.info.blends = v.u32(seq + 56);
    d.info.grid = {v.u32(seq + 68), v.u32(seq + 72)};
    d.info.events = v.u32(seq + 24);
    d.info.autolayers = v.u32(seq + 148);
    if (!d.info.blends || d.info.blends > 10000 || blend >= d.info.blends ||
        U(v.u32(seq + 68)) * v.u32(seq + 72) != d.info.blends)
        bad("invalid embedded animation blend grid");
    const auto indices = relative(v, seq, seq + 60);
    v.require(indices, U(d.info.blends) * 2);
    const auto index = std::bit_cast<std::int16_t>(v.u16(indices + U(blend) * 2));
    if (index < 0 || unsigned(index) >= anim_count)
        bad("embedded blend animation index outside table");
    d.anim = anim_table + U(index) * anim_stride;
    d.info.clip = text(v, d.anim, d.anim + 4);
    d.info.fps = real(v, d.anim + 8);
    d.flags = v.u32(d.anim + 12);
    d.info.animation_flags = d.flags;
    d.info.frames = v.u32(d.anim + 16);
    d.info.delta = (d.flags & 4) != 0;
    set_clip_timing(d.info, "invalid embedded animation frame count/rate");
    d.movement_count = v.u32(d.anim + 20);
    if (d.movement_count)
    {
        if (d.movement_count > 65536)
            bad("embedded movement array count exceeds limit");
        d.movement_array = relative(v, d.anim, d.anim + 24);
        v.require(d.movement_array, U(d.movement_count) * 44);
    }
    d.section_frames = v.u32(d.anim + (tf1 ? 84 : 56));
    if (d.section_frames > 1000000)
        bad("invalid embedded section length");
    if (tf1 && v.u32(d.anim + 52))
        bad("TF1 animation requires an external ANI block");
    if (tf1 && (d.flags & 0x40))
        bad("TF1 frame-animation compression is not implemented");
    if (v.u32(d.anim + (tf1 ? 72 : 44)))
        d.info.warnings.push_back("Stored local hierarchy animation is not applied by this bone-track preview");
    return d;
}
std::vector<AnimationPoseParameter> pose_parameters(View v, U count_field, U table_field)
{
    const auto count = v.u32(count_field);
    if (count > 4096)
        bad("pose parameter count exceeds limit");
    std::vector<AnimationPoseParameter> out;
    if (!count)
        return out;
    const auto table = relative(v, 0, table_field);
    v.require(table, U(count) * 20);
    out.reserve(count);
    std::set<std::string> names;
    for (unsigned i = 0; i < count; ++i)
    {
        const U at = table + U(i) * 20;
        AnimationPoseParameter parameter;
        parameter.name = text(v, at, at);
        parameter.flags = v.u32(at + 4);
        parameter.start = real(v, at + 8);
        parameter.end = real(v, at + 12);
        parameter.loop = real(v, at + 16);
        if (!parameter.name.empty() && !names.insert(lower(parameter.name)).second)
            bad("ambiguous stored pose parameter name");
        out.push_back(std::move(parameter));
    }
    return out;
}
struct SequenceBuffers
{
    Bytes studio, external, anim_data;
    unsigned version = 7, header = 48, bones = 0;
    bool modern = false;
};
SequenceBuffers sequence_bytes(const Package &p, const Asset &a, unsigned bones = 0,
                               std::span<const Package> loaded = {}, U rig_guid = 0, unsigned blend = 0)
{
    if (!((a.version == 7 && (a.header.size == 48 || a.header.size == 56)) ||
          ((a.version == 8 || a.version == 10 || a.version == 11 || a.version == 12 || a.version == 13 ||
            a.version == 14 || a.version == 16) &&
           a.header.size == 64)))
        bad("native ASEQ playback profile is not established");
    if (a.version == 12 && p.source_header.size() < 16)
        bad("ASEQ12 playback requires native timestamp provenance");
    SequenceBuffers data;
    data.bones = bones;
    data.version = a.version;
    data.header = unsigned(a.header.size);
    data.modern = a.version >= 13 || (a.version == 12 && View{p.source_header}.u64(8) >= 0x01DC1DF805C28000ull);
    SequenceExportContext context;
    context.bone_count = bones;
    context.anim_data_profile = data.modern;
    auto exported = export_sequence(p, a, context);
    for (auto &file : exported.files)
    {
        auto ext = lower(path_text(path_utf8(file.path).extension()));
        if (ext == ".rseq")
            data.studio = std::move(file.bytes);
        else if (ext == ".rseq_extn")
            data.external = std::move(file.bytes);
    }
    if (data.studio.empty())
        bad("sequence export did not produce native RSEQ bytes");
    if (data.modern && bones)
    {
        if (loaded.empty() || !rig_guid)
            bad("ASQD playback requires loaded declared source-rig context");
        View v{data.studio};
        auto offset = [](unsigned raw) {
            return U(raw & 0xfffe) << (4 * (raw & 1));
        };
        const auto blends = v.u16(40);
        if (blend >= blends)
            bad("ASQD blend selection exceeds native grid");
        const auto table = offset(v.u16(42));
        v.require(table, U(blends) * 2);
        const auto anim = offset(v.u16(table + U(blend) * 2));
        v.require(anim, 48);
        const auto guid = v.u64(anim + 24);
        if (v.u32(anim + 4) & 0x20000)
        {
            if (!guid)
                bad("ASQD-backed animation has null data GUID");
            // Copies of one GUID in several loaded packages are one asset: the shared canonical copy.
            const Package *owner = nullptr;
            const Asset *asset = nullptr;
            const auto refs = loaded_guid_index(loaded)->find(guid);
            if (const auto chosen = canonical_provider(loaded, refs); chosen != SIZE_MAX)
            {
                owner = &loaded[refs[chosen].first];
                asset = &owner->assets[refs[chosen].second];
            }
            if (!asset || asset->type != "asqd")
                bad("ASQD animation-data dependency is not loaded");
            const auto proof = inspect_sequence_data(loaded, *owner, *asset);
            const SequenceDataContext *selected = nullptr;
            for (const auto &c : proof.contexts)
                if (c.sequence_guid == a.guid && c.rig_guid == rig_guid && c.bones == bones)
                {
                    if (!selected || c.payload.size > selected->payload.size)
                        selected = &c;
                }
            if (!selected || !selected->payload.size)
                bad("ASQD byte extent is not proven for selected source rig");
            const auto source = owner->view().slice(selected->payload.offset, selected->payload.size).bytes;
            data.anim_data.assign(source.begin(), source.end());
        }
    }
    return data;
}
U compact_relative(View v, U base, U field)
{
    const auto encoded = v.u16(field);
    const U offset = U(encoded & 0xfffe) << (4 * (encoded & 1));
    v.require(base + offset, 1);
    return base + offset;
}
std::string compact_text(View v, U base, U field)
{
    return v.u16(field) ? v.cstring(compact_relative(v, base, field), 65536) : std::string{};
}
Descriptor describe_profiled(const SequenceBuffers &data, unsigned blend)
{
    if (data.version >= 11)
    {
        View v{data.studio};
        v.require(0, data.version >= 12 ? 116 : 112);
        Descriptor d;
        d.profile = data.version;
        d.compact = true;
        d.info.name = compact_text(v, 0, 0);
        d.info.activity = compact_text(v, 0, 2);
        d.info.looping = (v.u32(4) & 1) != 0;
        d.info.sequence_flags = v.u32(4);
        d.info.blends = v.u16(40);
        d.info.grid = {v.u8(84), v.u8(85)};
        d.info.events = v.u16(12);
        d.info.autolayers = v.u16(78);
        if (!d.info.blends || blend >= d.info.blends || U(v.u8(84)) * v.u8(85) != d.info.blends)
            bad("compact native blend grid differs from selection");
        const auto weight = v.u16(82);
        if (weight == 1 || weight == 3)
        {
            if (data.version < 12 || !data.bones)
                bad("compact native shared weights require explicit associated rig context");
            d.shared_weights = weight;
            d.info.bones = data.bones;
        }
        else
        {
            const auto weights = compact_relative(v, 0, 82), modifiers = compact_relative(v, 0, 96);
            if (modifiers < weights || (modifiers - weights) % 4)
                bad("compact native weight extent differs from modifier table");
            d.info.bones = unsigned((modifiers - weights) / 4);
            v.require(weights, U(d.info.bones) * 4);
        }
        if (!d.info.bones || d.info.bones > 4096)
            bad("compact native bone count outside admitted range");
        const auto table = compact_relative(v, 0, 42);
        v.require(table, U(d.info.blends) * 2);
        const auto encoded = v.u16(table + U(blend) * 2);
        d.anim = U(encoded & 0xfffe) << (4 * (encoded & 1));
        v.require(d.anim, data.modern ? 48 : 40);
        d.asqd = data.modern;
        d.flag_width = data.version >= 13 ? 6 : 4;
        d.anim_data_guid = data.modern ? v.u64(d.anim + 24) : 0;
        d.info.clip = compact_text(v, d.anim, d.anim + 12);
        d.info.fps = real(v, d.anim);
        d.flags = v.u32(d.anim + 4);
        d.info.animation_flags = d.flags;
        d.info.frames = v.u32(d.anim + 8);
        set_clip_timing(d.info, "compact native frame count/rate exceeds profile");
        d.info.delta = (d.flags & 4) != 0;
        if ((d.flags & 0x40000) && v.u16(d.anim + 14))
            d.movement = compact_relative(v, d.anim, d.anim + 14);
        d.section_frames = v.u16(d.anim + (data.modern ? 46 : 38));
        d.stall_frames = v.u16(d.anim + (data.modern ? 44 : 36));
        if (d.stall_frames >= d.info.frames)
            bad("compact native stall frame count exceeds animation");
        d.stall = d.section_frames != 0;
        if (d.stall && !d.stall_frames)
            bad("compact sectioned animation without initial stall section is not established");
        return d;
    }
    auto d = describe(View{data.studio}, blend, data.bones);
    d.profile = data.version;
    d.stall = data.header != 48;
    if (d.stall)
    {
        View v{data.studio};
        v.require(d.anim, 76);
        d.stall_frames = v.u32(d.anim + 48);
        d.section_frames = v.u32(d.anim + 52);
        if (d.section_frames > 1000000 || d.stall_frames >= d.info.frames)
            bad("native stall descriptor frame counts exceed animation");
        if (d.section_frames && !d.stall_frames)
            bad("sectioned native stall descriptor without initial stall section is not established");
    }
    return d;
}
// Immutable source buffer shared by clip copies (blend variants, bindings, autolayer siblings of one model):
// clips never mutate their bytes, so copies reference one allocation instead of duplicating whole models.
class SharedBytes
{
  public:
    SharedBytes() = default;
    SharedBytes(Bytes bytes) : data_(std::make_shared<const Bytes>(std::move(bytes)))
    {
    }
    SharedBytes &operator=(Bytes bytes)
    {
        data_ = std::make_shared<const Bytes>(std::move(bytes));
        return *this;
    }
    template <class It> void assign(It first, It last)
    {
        data_ = std::make_shared<const Bytes>(first, last);
    }
    operator std::span<const std::uint8_t>() const
    {
        return data_ ? std::span<const std::uint8_t>(*data_) : std::span<const std::uint8_t>{};
    }

  private:
    std::shared_ptr<const Bytes> data_;
};
}
class AnimationClip
{
  public:
    SharedBytes bytes, external, anim_data;
    Descriptor desc;
    std::uint64_t sequence_guid = 0;
    int studio_sequence = -1;
    std::uint64_t source_rig_guid = 0;
    std::string source_rig_name;
    std::vector<PreviewBone> skeleton, target;
    std::vector<float> weights;
    std::vector<int> remap;
    std::vector<AnimationPoseParameter> parameters;
};
AnimationInfo inspect_animation(std::span<const std::uint8_t> rseq, unsigned blend)
{
    return describe(View{rseq}, blend).info;
}
AnimationInfo inspect_animation(const Package &p, const Asset &a, unsigned blend)
{
    const auto bytes = sequence_bytes(p, a);
    return describe_profiled(bytes, blend).info;
}
AnimationInfo inspect_sequence_header(const Package &p, const Asset &a, unsigned rig_bones)
{
    // Header fields only: no ASQD track resolution, so the rig's bone count is applied after export.
    auto bytes = sequence_bytes(p, a);
    bytes.bones = rig_bones;
    return describe_profiled(bytes, 0).info;
}
std::vector<std::string> animation_flag_names(std::uint32_t flags)
{
    static constexpr std::pair<std::uint32_t, const char *> names[]{
        {0x1, "Looping"},        {0x2, "Snap"},           {0x4, "Delta"},         {0x8, "Autoplay"},
        {0x10, "Post"},          {0x20, "All zeros"},     {0x40, "Frame anim"},   {0x80, "Cycle pose"},
        {0x100, "Realtime"},     {0x200, "Local"},        {0x400, "Hidden"},      {0x800, "Override"},
        {0x1000, "Activity"},    {0x2000, "Event"},       {0x4000, "World"},      {0x8000, "No force loop"},
        {0x10000, "Client event"}};
    std::vector<std::string> out;
    std::uint32_t known = 0;
    for (const auto &[bit, name] : names)
    {
        known |= bit;
        if (flags & bit)
            out.emplace_back(name);
    }
    for (std::uint32_t bit = 1; bit; bit <<= 1)
        if ((flags & bit) && !(known & bit))
        {
            char text[16];
            std::snprintf(text, sizeof text, "0x%X", bit);
            out.emplace_back(text);
        }
    return out;
}
unsigned shown_frames(const AnimationInfo &info)
{
    if (!info.frames || !std::isfinite(info.fps) || info.fps < 0)
        bad("invalid frame count or rate");
    return info.fps > 0 ? info.frames : 1;
}
double shown_frame_time(const AnimationInfo &info, std::size_t frame)
{
    return info.fps > 0 ? double(frame) / info.fps : 0;
}
const AnimationInfo &animation_info(const AnimationClip &clip)
{
    return clip.desc.info;
}
bool animation_same_source_rig(const AnimationClip &a, const AnimationClip &b)
{
    if (a.source_rig_guid || b.source_rig_guid)
        return a.source_rig_guid && a.source_rig_guid == b.source_rig_guid;
    if (a.source_rig_name != b.source_rig_name || a.skeleton.size() != b.skeleton.size())
        return false;
    for (std::size_t i = 0; i < a.skeleton.size(); ++i)
    {
        const auto &x = a.skeleton[i];
        const auto &y = b.skeleton[i];
        if (x.name != y.name || x.parent != y.parent || x.position != y.position || x.rotation != y.rotation ||
            x.scale != y.scale)
            return false;
    }
    return true;
}

const std::vector<AnimationPoseParameter> &animation_pose_parameters(const AnimationClip &clip)
{
    return clip.parameters;
}
static std::vector<AnimationEvent> event_table(View v, U seq, bool compact, unsigned profile, bool names_only)
{
    const auto count = compact ? unsigned(v.u16(seq + 12)) : v.u32(seq + 24);
    if (count > 4096)
        bad("sequence event count exceeds preview limit");
    if (!count)
        return {};
    const auto table = compact ? compact_relative(v, seq, seq + 14) : relative(v, seq, seq + 28);
    const U stride = compact ? 20 : profile == 52 || profile == 53 ? 80 : 272,
            options_size = stride - 16;
    v.require(table, U(count) * stride);
    std::vector<AnimationEvent> events;
    events.reserve(count);
    for (unsigned i = 0; i < count; ++i)
    {
        const U at = table + U(i) * stride;
        AnimationEvent e;
        e.cycle = names_only ? std::bit_cast<float>(v.u32(at)) : real(v, at); // some shipped events hold no number
        e.event = v.u32(at + 4);
        e.type = v.u32(at + 8);
        if (compact)
        {
            e.options = compact_text(v, at, at + 16);
            e.name = compact_text(v, at, at + 18);
        }
        else
        {
            e.options = v.cstring(at + 12, size_t(options_size));
            e.name = text(v, at, at + stride - 4);
        }
        events.push_back(std::move(e));
    }
    return events;
}
std::vector<AnimationEvent> animation_events(const AnimationClip &clip)
{
    return event_table(View{clip.bytes}, clip.desc.seq, clip.desc.compact, clip.desc.profile, false);
}
static View sequence_data(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "aseq" || a.version < 7 || a.version > 16)
        bad("a native ASEQ is required");
    const auto v = p.view();
    const auto page = v.u32(a.header.offset), offset = v.u32(a.header.offset + 4);
    if (page >= p.segments.size() || offset >= p.segments[page].size)
        bad("sequence data page absent");
    const auto &segment = p.segments[page];
    return v.slice(segment.file_offset + offset, segment.size - offset);
}
std::vector<AnimationEvent> sequence_events(const Package &p, const Asset &a)
{
    return event_table(sequence_data(p, a), 0, a.version >= 11, a.version, true);
}
std::string sequence_label(const Package &p, const Asset &a)
{
    const auto v = sequence_data(p, a);
    return a.version >= 11 ? compact_text(v, 0, 0) : text(v, 0, 4);
}
std::vector<AnimationAutolayerReference> animation_autolayers(const AnimationClip &clip)
{
    const View v{clip.bytes};
    const U seq = clip.desc.seq;
    const auto count = clip.desc.compact ? unsigned(v.u16(seq + 78)) : v.u32(seq + 148);
    if (count > 4096)
        bad("autolayer reference count exceeds limit");
    std::vector<AnimationAutolayerReference> out;
    if (!count)
        return out;
    const auto table = clip.desc.compact ? compact_relative(v, seq, seq + 80) : relative(v, seq, seq + 152);
    const bool studio = clip.desc.profile == 52 || clip.desc.profile == 53;
    const U stride = studio ? 24 : 32;
    v.require(table, U(count) * stride);
    for (unsigned i = 0; i < count; ++i)
    {
        const U at = table + U(i) * stride;
        AnimationAutolayerReference layer;
        if (studio)
        {
            layer.sequence_index = std::bit_cast<std::int16_t>(v.u16(at));
            layer.pose = std::bit_cast<std::int16_t>(v.u16(at + 2));
            layer.flags = v.u32(at + 4);
        }
        else
        {
            layer.sequence_guid = v.u64(at);
            layer.pose = si(v, at + 8);
            layer.flags = v.u32(at + 12);
        }
        const U timing = at + (studio ? 8 : 16);
        layer.start = real(v, timing);
        layer.peak = real(v, timing + 4);
        layer.tail = real(v, timing + 8);
        layer.end = real(v, timing + 12);
        out.push_back(layer);
    }
    return out;
}
std::shared_ptr<const AnimationClip> animation_with_studio_pose_parameters(const AnimationClip &source,
                                                                           std::span<const std::uint8_t> bytes)
{
    const View v{bytes};
    v.require(0, 316);
    if (v.u32(0) != 0x54534449 || v.u32(4) != 54 || v.u32(80) != bytes.size())
        bad("pose metadata requires complete classic Studio54 rig");
    auto clip = std::make_shared<AnimationClip>(source);
    clip->parameters = pose_parameters(v, 308, 312);
    return clip;
}
std::shared_ptr<const AnimationClip> bind_animation_model(const AnimationClip &source, const ModelPreview &model)
{
    if (model.bones.empty())
        bad("companion has no bones");
    auto clip = std::make_shared<AnimationClip>(source);
    clip->target = model.bones;
    clip->remap.clear();
    std::map<std::string, int> names;
    for (std::size_t i = 0; i < clip->skeleton.size(); ++i)
        if (!names.emplace(lower(clip->skeleton[i].name), int(i)).second)
            bad("ambiguous animation source bone name");
    std::size_t mapped = 0;
    for (const auto &bone : model.bones)
    {
        const auto it = names.find(lower(bone.name));
        clip->remap.push_back(it == names.end() ? -1 : it->second);
        if (it != names.end())
            ++mapped;
    }
    if (!mapped)
        bad("companion has no named bones matching source rig");
    clip->desc.info.warnings.push_back("Explicit companion binding: " + std::to_string(mapped) + " of " +
                                       std::to_string(model.bones.size()) +
                                       " bones; unmatched bones retain local reference transforms");
    return clip;
}
std::vector<PreviewAttachment> posed_attachments(const ModelPreview &model, const AnimationPose &pose)
{
    if (pose.world.size() != model.bones.size())
        bad("attachment pose skeleton differs from model");
    auto out = model.attachments;
    for (auto &a : out)
    {
        if (a.bone >= pose.world.size())
            bad("attachment parent bone outside posed rig");
        a.world = product(pose.world[a.bone], a.local);
    }
    return out;
}

namespace
{
// Signed scalar tracks are selected by bounded record-relative value pointers.
float scalar(View v, U at, unsigned frame, U end)
{
    constexpr unsigned fixed[] = {1, 2, 2, 3, 4, 5, 6, 7, 2, 3, 4, 5, 6, 7, 2, 3, 4, 5, 6, 7};
    constexpr unsigned bits[] = {16, 8, 0, 0, 0, 0, 0, 0, 2, 2, 2, 2, 2, 2, 4, 4, 4, 4, 4, 4};
    for (unsigned runs = 0; runs < 1000000; ++runs)
    {
        if (at > end || end - at < 2)
            bad("track header exceeds bone record");
        const auto code = v.u8(at), total = v.u8(at + 1);
        if (code >= 20 || !total)
            bad("invalid scalar encoding/coverage");
        const auto words = fixed[code] + ((code == 1 ? 7u : 15u) + total * bits[code]) / 16;
        const auto bytes = U(words) * 2;
        if (bytes > end - at)
            bad("track values exceed bone record");
        if (frame >= total)
        {
            frame -= total;
            at += bytes;
            continue;
        }
        auto signed16 = [&](U p) {
            return std::bit_cast<std::int16_t>(v.u16(p));
        };
        if (code == 0)
            return float(signed16(at + 2 + U(frame) * 2));
        if (code == 1)
        {
            const auto delta = frame ? std::bit_cast<std::int8_t>(v.u8(at + 3 + frame)) : 0;
            const auto word = static_cast<std::uint16_t>(v.u16(at + 2) + delta);
            return float(std::bit_cast<std::int16_t>(word));
        }
        const unsigned group = (code - 2) / 6, degree = (code - 2) % 6;
        float value = float(signed16(at + 2)), power = 1;
        const auto t = total > 1 ? float(frame) / float(total - 1) : 0.f;
        for (unsigned i = 1; i <= degree; ++i)
        {
            power *= t;
            value += float(signed16(at + 2 + U(i) * 2)) * power;
        }
        if (group)
        {
            const unsigned width = group == 1 ? 2 : 4, bit = frame * width;
            const auto residual = v.u16(at + 4 + U(degree + bit / 16) * 2);
            const auto sample = (residual >> (bit % 16)) & ((1u << width) - 1);
            value += float(sample * 2) - (group == 1 ? 3.f : 15.f);
        }
        return value;
    }
    bad("scalar run iteration limit");
}
PreviewVec3 values(View v, U ptr, unsigned frame, U end)
{
    v.require(ptr, 4);
    const auto packed = v.u16(ptr);
    const unsigned flags = packed >> 13;
    const U base = ptr + (packed & 0x1fff);
    const U targets[] = {base, base + U(v.u8(ptr + 2)) * 2, base + U(v.u8(ptr + 3)) * 2};
    PreviewVec3 out{};
    for (unsigned axis = 0; axis < 3; ++axis)
        if (flags & (4 >> axis))
            out[axis] = scalar(v, targets[axis], frame, end);
    return out;
}
std::array<float, 4> euler_quat(const PreviewVec3 &e)
{
    const auto sx = std::sin(e[0] * .5f), cx = std::cos(e[0] * .5f), sy = std::sin(e[1] * .5f),
               cy = std::cos(e[1] * .5f), sz = std::sin(e[2] * .5f), cz = std::cos(e[2] * .5f);
    return normalized({sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz, cx * cy * sz - sx * sy * cz,
                       cx * cy * cz + sx * sy * sz});
}
float studio_scalar(View v, U at, unsigned frame, U end)
{
    for (unsigned runs = 0; runs < 1000000; ++runs)
    {
        if (at > end || end - at < 2)
            bad("native scalar header exceeds track extent");
        const unsigned valid = v.u8(at), total = v.u8(at + 1);
        if (!valid || !total || valid > total || U(valid) * 2 + 2 > end - at)
            bad("invalid native RLE valid/total run");
        if (frame < total)
        {
            const unsigned sample = std::min(frame, valid - 1);
            return float(std::bit_cast<std::int16_t>(v.u16(at + 2 + U(sample) * 2)));
        }
        frame -= total;
        at += 2 + U(valid) * 2;
    }
    bad("native scalar run iteration limit");
}
PreviewVec3 studio_values(View v, U ptr, unsigned frame, U end)
{
    v.require(ptr, 6);
    PreviewVec3 out{};
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        const auto offset = std::bit_cast<std::int16_t>(v.u16(ptr + axis * 2));
        if (offset < 0)
            bad("negative native value pointer");
        if (offset)
            out[axis] = studio_scalar(v, ptr + unsigned(offset), frame, end);
    }
    return out;
}
std::array<float, 4> quat48(View v, U at)
{
    std::array<float, 4> q{(float(v.u16(at)) - 32768.f) / 32768.5f, (float(v.u16(at + 2)) - 32768.f) / 32768.5f,
                           (float(v.u16(at + 4) & 32767) - 16384.f) / 16384.5f, 0};
    float length = 0;
    for (unsigned i = 0; i < 3; ++i)
        length += q[i] * q[i];
    if (length > 1.00001f)
        bad("native Quaternion48 exceeds unit sphere");
    q[3] = std::sqrt(std::max(0.f, 1 - length)) * ((v.u16(at + 4) & 0x8000) ? -1.f : 1.f);
    return normalized(q);
}
std::vector<AnimationTransform> tf1_frame(const AnimationClip &clip, unsigned frame)
{
    const View v{clip.bytes};
    const auto &d = clip.desc;
    std::vector<AnimationTransform> out;
    for (const auto &bone : clip.skeleton)
        out.push_back(d.info.delta ? AnimationTransform{}
                                   : AnimationTransform{bone.position, bone.scale, bone.rotation});
    if (d.flags & 0x20)
        return out;
    unsigned local_frame = frame;
    U block = 0;
    if (d.section_frames)
    {
        const auto parts = (d.info.frames - 1) / d.section_frames + 2;
        const auto table = relative(v, d.anim, d.anim + 80);
        v.require(table, U(parts) * 8);
        unsigned section = frame / d.section_frames;
        if (frame == d.info.frames - 1)
            section = parts - 1;
        else
            section = std::min(section, parts - 2);
        local_frame = frame == d.info.frames - 1 ? 0 : frame - section * d.section_frames;
        const U entry = table + U(section) * 8;
        if (v.u32(entry))
            bad("TF1 section requires an external ANI block");
        block = relative(v, d.anim, entry + 4);
    }
    else
    {
        if (!v.u32(d.anim + 56))
            bad("TF1 animation has no inline bone tracks");
        block = relative(v, d.anim, d.anim + 56);
    }
    const auto bone_table = v.u32(160);
    v.require(bone_table, U(out.size()) * 216);
    std::set<unsigned> seen;
    U record = block;
    for (std::size_t visited = 0; visited < out.size(); ++visited)
    {
        v.require(record, 4);
        const unsigned bone = v.u8(record), flags = v.u8(record + 1);
        const auto next = std::bit_cast<std::int16_t>(v.u16(record + 2));
        if (bone >= out.size() || !seen.insert(bone).second || next < 0 || (next && next < 4) ||
            (flags & 2 && flags & 32) || (flags & 8 && flags & 34) || (flags & 4 && flags & 1) ||
            (flags & 128 && flags & 64))
            bad("invalid TF1 linked bone flags/index");
        const U end = next ? record + unsigned(next) : v.size();
        v.require(record, end - record);
        U field = record + 4, rotation_ptr = 0, position_ptr = 0, scale_ptr = 0;
        auto &t = out[bone];
        const auto &bind = clip.skeleton[bone];
        const U source = bone_table + U(bone) * 216;
        const bool delta = (flags & 16) != 0;
        if (flags & 8)
        {
            rotation_ptr = field;
            field += 6;
        }
        if (flags & 4)
        {
            position_ptr = field;
            field += 6;
        }
        if (flags & 128)
        {
            scale_ptr = field;
            field += 6;
        }
        if (flags & 2)
        {
            t.rotation = quat48(v, field);
            field += 6;
        }
        if (flags & 32)
        {
            t.rotation = quat64(v, field);
            field += 8;
        }
        if (flags & 1)
        {
            t.position = half3(v, field);
            field += 6;
        }
        if (flags & 64)
        {
            t.scale = half3(v, field);
            field += 6;
        }
        if (field > end)
            bad("TF1 component fields cross linked record");
        if (rotation_ptr)
        {
            auto angles = studio_values(v, rotation_ptr, local_frame, end);
            for (unsigned axis = 0; axis < 3; ++axis)
                angles[axis] = angles[axis] * real(v, source + 84 + axis * 4) + (delta ? 0 : bind.euler[axis]);
            t.rotation = euler_quat(angles);
        }
        if (position_ptr)
        {
            auto values = studio_values(v, position_ptr, local_frame, end);
            for (unsigned axis = 0; axis < 3; ++axis)
                t.position[axis] = (delta ? 0 : bind.position[axis]) + values[axis] * real(v, source + 72 + axis * 4);
        }
        if (scale_ptr)
        {
            auto values = studio_values(v, scale_ptr, local_frame, end);
            for (unsigned axis = 0; axis < 3; ++axis)
                t.scale[axis] = (delta ? 1.f : bind.scale[axis]) + values[axis] * real(v, source + 200 + axis * 4);
        }
        if (!next)
            return out;
        record = end;
    }
    bad("TF1 linked bone tracks do not terminate");
}
std::vector<AnimationTransform> studio_frame(const AnimationClip &clip, unsigned frame)
{
    auto v = View{clip.bytes};
    const auto &d = clip.desc;
    std::vector<AnimationTransform> out;
    for (const auto &bone : clip.skeleton)
        out.push_back(d.info.delta ? AnimationTransform{}
                                   : AnimationTransform{bone.position, bone.scale, bone.rotation});
    if (d.flags & 0x20)
        return out;
    if (d.flags & 0x200000)
        bad("native datapoint profile is not established");
    U block = 0;
    unsigned local_frame = frame;
    if (d.section_frames)
    {
        const auto parts = (d.info.frames - 1) / d.section_frames + 2;
        const auto table = relative(v, d.anim, d.anim + 52);
        v.require(table, U(parts) * 4);
        unsigned section = frame / d.section_frames;
        if (frame == d.info.frames - 1)
            section = parts - 1;
        else
            section = std::min(section, parts - 2);
        local_frame = frame == d.info.frames - 1 ? 0 : frame - section * d.section_frames;
        block = relative(v, d.anim, table + U(section) * 4);
    }
    else
    {
        if (!v.u32(d.anim + 32))
            bad("native sequence has no inline track data");
        block = relative(v, d.anim, d.anim + 32);
    }
    const auto bone_table = v.u32(164);
    v.require(bone_table, U(clip.skeleton.size()) * 244);
    std::set<unsigned> seen;
    U record = block;
    for (std::size_t visited = 0; visited < clip.skeleton.size(); ++visited)
    {
        v.require(record, 32);
        const auto bone = v.u8(record + 4), flags = v.u8(record + 5);
        if (bone >= out.size() || !seen.insert(bone).second || flags & ~31u)
            bad("invalid or duplicate native track bone");
        const auto next = si(v, record + 28);
        if (next < 0 || (next && next < 32))
            bad("invalid native linked track displacement");
        const U end = next ? record + unsigned(next) : v.size();
        v.require(record, end - record);
        auto &t = out[bone];
        const auto &bind = clip.skeleton[bone];
        const bool delta = (flags & 1) != 0;
        const U source = bone_table + U(bone) * 244;
        if (!(flags & 16))
        {
            if (flags & 4)
                t.rotation = quat64(v, record + 8);
            else
            {
                auto angles = studio_values(v, record + 8, local_frame, end);
                for (unsigned axis = 0; axis < 3; ++axis)
                    angles[axis] = angles[axis] * real(v, source + 96 + axis * 4) + (delta ? 0 : bind.euler[axis]);
                t.rotation = euler_quat(angles);
            }
        }
        if (flags & 2)
            t.position = half3(v, record + 16);
        else
        {
            const auto scale = real(v, record);
            auto values = studio_values(v, record + 16, local_frame, end);
            for (unsigned axis = 0; axis < 3; ++axis)
                t.position[axis] = (delta ? 0 : bind.position[axis]) + values[axis] * scale;
        }
        if (flags & 8)
            t.scale = half3(v, record + 22);
        else
        {
            auto values = studio_values(v, record + 22, local_frame, end);
            for (unsigned axis = 0; axis < 3; ++axis)
                t.scale[axis] = (delta ? 1.f : bind.scale[axis]) + values[axis] * real(v, source + 108 + axis * 4);
        }
        if (!next)
            return out;
        record = end;
    }
    bad("native linked tracks do not terminate");
}
AnimationOriginSample origin_frame(const AnimationClip &clip, float frame)
{
    const auto &d = clip.desc;
    const View v{clip.bytes};
    AnimationOriginSample out;
    if (d.movement)
    {
        out.present = true;
        const U base = d.movement;
        v.require(base, 20);
        const U sf = v.u32(base + 16);
        if (!sf || sf > 1000000)
            bad("frame movement section length invalid");
        const U count = (d.info.frames - 1) / sf + 1;
        const bool dp = (d.flags & 0x200000) != 0;
        if (dp)
        {
            if (count != 1)
                bad("Alpha DP movement establishes one section only");
            U cursor = base + 22;
            auto take = [&](U size) {
                v.require(cursor, size);
                U at = cursor;
                cursor += size;
                return at;
            };
            struct Pair
            {
                unsigned a = 0, b = 0;
                float f = 0;
            };
            auto select = [&](unsigned total) {
                if (!total)
                    bad("empty DP movement data");
                Pair pair;
                if (total >= d.info.frames)
                {
                    pair.a = unsigned(std::min(std::floor(frame), float(d.info.frames - 1)));
                    pair.b = std::min(pair.a + 1, d.info.frames - 1);
                    pair.f = frame - float(pair.a);
                    return pair;
                }
                const auto table = take(U(total) * 2);
                for (unsigned i = 0; i < total; ++i)
                    if (v.u16(table + i * 2) >= d.info.frames ||
                        (i && v.u16(table + i * 2) <= v.u16(table + (i - 1) * 2)))
                        bad("DP movement sparse indices invalid");
                if (frame <= v.u16(table))
                    return pair;
                if (frame >= v.u16(table + (total - 1) * 2))
                {
                    pair.a = pair.b = total - 1;
                    return pair;
                }
                unsigned hi = 1;
                while (v.u16(table + hi * 2) < frame)
                    ++hi;
                pair.a = hi - 1;
                pair.b = hi;
                pair.f =
                    (frame - v.u16(table + pair.a * 2)) / float(v.u16(table + pair.b * 2) - v.u16(table + pair.a * 2));
                return pair;
            };
            const auto pos_header = take(4);
            const unsigned valid = v.u16(pos_header), total = v.u16(pos_header + 2);
            if (valid > total)
                bad("DP movement base count exceeds points");
            if (total)
            {
                if (!valid)
                    bad("DP movement has no packed base records");
                const auto pair = select(total);
                const auto packed = take(U(valid) * 8), fix = take(U(total) * 3);
                auto point = [&](unsigned target) {
                    unsigned covered = 0, index = 0;
                    for (; index < valid; ++index)
                    {
                        const unsigned gap = unsigned(v.u16(packed + U(index) * 8 + 6)) >> 9;
                        if (target - covered <= gap)
                            break;
                        covered += gap + 1;
                    }
                    if (index == valid)
                        bad("DP movement base runs do not cover points");
                    PreviewVec3 value{};
                    const auto at = packed + U(index) * 8;
                    const float scale = float((v.u16(at + 6) & 511) + 1);
                    for (unsigned a = 0; a < 3; ++a)
                        value[a] = (float(std::bit_cast<std::int16_t>(v.u16(at + a * 2))) +
                                    float(std::bit_cast<std::int8_t>(v.u8(fix + U(target) * 3 + a))) / 100.f) *
                                   scale;
                    return value;
                };
                auto a = point(pair.a), b = point(pair.b);
                for (unsigned i = 0; i < 3; ++i)
                    out.position[i] = a[i] + pair.f * (b[i] - a[i]);
            }
            const auto yaw_total = v.u16(take(2));
            if (yaw_total)
            {
                const auto pair = select(yaw_total);
                const auto data = take(U(yaw_total) * 2);
                const auto a = half(v.u16(data + pair.a * 2)), b = half(v.u16(data + pair.b * 2));
                out.yaw_degrees = a + pair.f * std::remainder(b - a, 360.f);
            }
            return out;
        }
        auto integer = [&](unsigned frame_index) {
            AnimationOriginSample value;
            value.present = true;
            const U section_index = frame_index / sf, local = frame_index % sf;
            v.require(base + 20, count * (d.compact ? 2 : 4));
            const U section = d.compact ? compact_relative(v, base, base + 20 + section_index * 2)
                                        : relative(v, base, base + 20 + section_index * 4);
            v.require(section, 8);
            for (unsigned axis = 0; axis < 4; ++axis)
            {
                const U offset = v.u16(section + axis * 2);
                const float sample =
                    offset ? scalar(v, section + offset, unsigned(local), v.size()) * real(v, base + axis * 4) : 0;
                if (axis < 3)
                    value.position[axis] = sample;
                else
                    value.yaw_degrees = sample;
            }
            return value;
        };
        // Clamp like local_sample: float rounding of time * fps must not select a
        // frame (and movement section) past the clip.
        const unsigned first = unsigned(std::min(std::floor(frame), float(d.info.frames - 1))),
                       second = std::min(first + 1, d.info.frames - 1);
        const float blend = frame - first;
        auto a = integer(first), b = integer(second);
        for (unsigned i = 0; i < 3; ++i)
            out.position[i] = a.position[i] + blend * (b.position[i] - a.position[i]);
        out.yaw_degrees = a.yaw_degrees + blend * std::remainder(b.yaw_degrees - a.yaw_degrees, 360.f);
        return out;
    }
    if (d.movement_count)
    {
        out.present = true;
        float previous = 0;
        PreviewVec3 base{};
        float yaw = 0;
        for (unsigned i = 0; i < d.movement_count; ++i)
        {
            const U at = d.movement_array + U(i) * 44;
            const auto end = v.u32(at);
            if (float(end) <= previous || end >= d.info.frames)
                bad("legacy movement end frames are not increasing in clip");
            if (frame <= float(end))
            {
                const float f = (frame - previous) / (float(end) - previous), v0 = real(v, at + 8),
                            v1 = real(v, at + 12), distance = v0 * f + .5f * (v1 - v0) * f * f;
                for (unsigned axis = 0; axis < 3; ++axis)
                    out.position[axis] = base[axis] + real(v, at + 20 + axis * 4) * distance;
                out.yaw_degrees = yaw * (1 - f) + real(v, at + 16) * f;
                return out;
            }
            previous = float(end);
            for (unsigned axis = 0; axis < 3; ++axis)
                base[axis] = real(v, at + 32 + axis * 4);
            yaw = real(v, at + 16);
        }
        bad("legacy movement array does not cover sampled frame");
    }
    return out;
}
void apply_origin(const AnimationClip &clip, unsigned frame, std::vector<AnimationTransform> &pose)
{
    if (pose.empty())
        return;
    const auto movement = origin_frame(clip, float(frame));
    if (!movement.present)
        return;
    auto &root = pose.front();
    for (unsigned i = 0; i < 3; ++i)
        root.position[i] += movement.position[i];
    const auto q = root.rotation;
    const float angle = movement.yaw_degrees * float(std::numbers::pi) / 360, c = std::cos(angle), s = std::sin(angle);
    root.rotation = normalized({c * q[0] - s * q[1], c * q[1] + s * q[0], c * q[2] + s * q[3], c * q[3] - s * q[2]});
}
// The pose of 1 frame. Without movement the root stays where the frame itself puts it.
std::vector<AnimationTransform> frame_pose(const AnimationClip &clip, unsigned frame, bool movement = true)
{
    if (clip.desc.profile == 52)
    {
        auto out = tf1_frame(clip, frame);
        if (movement)
            apply_origin(clip, frame, out);
        return out;
    }
    if (clip.desc.profile == 53)
    {
        auto out = studio_frame(clip, frame);
        if (movement)
            apply_origin(clip, frame, out);
        return out;
    }
    auto v = View{clip.bytes};
    const auto &d = clip.desc;
    std::vector<AnimationTransform> out;
    for (const auto &bone : clip.skeleton)
        out.push_back(d.info.delta ? AnimationTransform{}
                                   : AnimationTransform{bone.position, bone.scale, bone.rotation});
    if (!(d.flags & 0x20000))
    {
        if (movement)
            apply_origin(clip, frame, out);
        return out;
    }
    const bool dp = (d.flags & 0x200000) != 0;
    U block = 0;
    unsigned local_frame = frame, section_frames = d.info.frames;
    if (d.asqd)
    {
        const auto studio = v;
        v = View{clip.anim_data};
        v.require(0, 1);
        if (d.section_frames)
        {
            unsigned section = 0;
            section_frames = d.stall_frames;
            if (frame >= d.stall_frames)
            {
                const unsigned base = (frame - d.stall_frames) / d.section_frames;
                section = base + 1;
                const unsigned start = d.stall_frames + base * d.section_frames;
                local_frame = frame - start;
                section_frames = std::min(d.section_frames, d.info.frames - start);
            }
            if (section)
            {
                const unsigned count = (d.info.frames - d.stall_frames - 1) / d.section_frames + (dp ? 0u : 1u) +
                                       (d.stall_frames ? 1u : 0u);
                const auto table = compact_relative(studio, d.anim, d.anim + 42);
                studio.require(table, U(count) * 4);
                if (section - 1 >= count)
                    bad("ASQD section selection exceeds descriptor");
                const auto encoded = studio.u32(table + U(section - 1) * 4);
                if (encoded & 0x80000000u)
                {
                    block = U(std::uint32_t(~encoded));
                    v = View{clip.external};
                }
                else
                    block = encoded;
                v.require(block, 1);
            }
        }
    }
    else if (d.stall && d.section_frames)
    {
        const unsigned remaining = d.info.frames - d.stall_frames;
        const unsigned parts = (remaining - 1) / d.section_frames + (dp ? 1u : 2u) + 1;
        const auto table = d.compact ? compact_relative(v, d.anim, d.anim + 34) : relative(v, d.anim, d.anim + 44);
        v.require(table, U(parts) * 4);
        unsigned section = 0;
        section_frames = d.stall_frames;
        if (frame >= d.stall_frames)
        {
            if (!dp && frame == d.info.frames - 1)
            {
                section = parts - 1;
                local_frame = 0;
                section_frames = 1;
            }
            else
            {
                const unsigned base = (frame - d.stall_frames) / d.section_frames;
                section = base + 1;
                const unsigned start = d.stall_frames + base * d.section_frames;
                local_frame = frame - start;
                section_frames = std::min(d.section_frames, d.info.frames - start);
            }
        }
        const auto encoded = v.u32(table + U(section) * 4);
        if (encoded & 0x80000000u)
        {
            block = U(std::uint32_t(~encoded));
            v = View{clip.external};
            v.require(block, 1);
        }
        else
        {
            block = d.anim + encoded;
            v.require(block, 1);
        }
    }
    else if (d.section_frames)
    {
        const auto parts = (d.info.frames - 1) / d.section_frames + (dp ? 1 : 2);
        const auto table = relative(v, d.anim, d.anim + 44);
        v.require(table, U(parts) * 4);
        unsigned section = frame / d.section_frames;
        if (dp)
        {
            section = std::min(section, parts - 1);
            local_frame = frame - section * d.section_frames;
            section_frames = std::min(d.section_frames, d.info.frames - section * d.section_frames);
        }
        else
        {
            if (frame == d.info.frames - 1)
                section = parts - 1;
            else
                section = std::min(section, parts - 2);
            local_frame = frame == d.info.frames - 1 ? 0 : frame - section * d.section_frames;
        }
        block = relative(v, d.anim, table + U(section) * 4);
    }
    else
        block = relative(v, d.anim, d.anim + (d.compact ? 16 : 32));
    if (dp)
    {
        std::vector<AnimationTransform> bind;
        for (const auto &bone : clip.skeleton)
            bind.push_back({bone.position, bone.scale, bone.rotation});
        auto output = sample_datapoint_block(v.bytes.subspan(std::size_t(block)), bind, section_frames,
                                             float(local_frame), d.info.delta, d.flag_width);
        if (movement)
            apply_origin(clip, frame, output);
        return output;
    }
    const auto bones = clip.skeleton.size();
    const U flag_bytes = (bones * d.flag_width + 7) / 8;
    v.require(block, flag_bytes);
    U record = block + ((flag_bytes + 1) & ~U(1));
    for (std::size_t i = 0; i < bones; ++i)
    {
        unsigned flags = 0;
        for (unsigned b = 0; b < d.flag_width; ++b)
        {
            const U bit = i * d.flag_width + b;
            flags |= ((v.u8(block + bit / 8) >> (bit % 8)) & 1) << b;
        }
        if (flags & ~15u)
            bad("unknown optimized six-bit RLE flags are not established");
        if (!(flags & 7))
            continue;
        const auto packed = v.u16(record);
        const auto bytes = packed & 0x1fff;
        const unsigned animated = packed >> 13;
        if (bytes < 2)
            bad("bone record has no size");
        v.require(record, bytes);
        const auto end = record + bytes;
        U field = record + 2;
        auto &transform = out[i];
        if (flags & 1)
        {
            if (animated & 4)
            {
                const auto scale = real(v, field);
                const auto value = values(v, field + 4, local_frame, end);
                for (unsigned a = 0; a < 3; ++a)
                    transform.position[a] += value[a] * scale;
                field += 8;
            }
            else
            {
                transform.position = half3(v, field);
                field += 6;
            }
        }
        if (flags & 2)
        {
            if (animated & 2)
            {
                auto value = values(v, field, local_frame, end);
                const auto mask = v.u16(field) >> 13;
                for (unsigned a = 0; a < 3; ++a)
                    value[a] = (mask & (4u >> a)) ? value[a] * std::bit_cast<float>(0x3949116du)
                                                  : (d.info.delta ? 0.f : clip.skeleton[i].euler[a]);
                transform.rotation = euler_quat(value);
                field += 4;
            }
            else
            {
                transform.rotation = quat64(v, field);
                field += 8;
            }
        }
        if (flags & 4)
        {
            if (animated & 1)
            {
                auto value = values(v, field, local_frame, end);
                for (unsigned a = 0; a < 3; ++a)
                    transform.scale[a] += value[a] * std::bit_cast<float>(0x3b480190u);
                field += 4;
            }
            else
            {
                transform.scale = half3(v, field);
                field += 6;
            }
        }
        if (field > end)
            bad("component fields cross bone record");
        record = end;
    }
    if (movement)
        apply_origin(clip, frame, out);
    return out;
}
}
std::vector<StudioAnimationEntry> inspect_studio_animations(std::span<const std::uint8_t> bytes)
{
    const View v{bytes};
    v.require(0, 408);
    const auto version = v.u32(4);
    const bool tf1 = version == 52;
    if (v.u32(0) != 0x54534449 || (version != 52 && version != 53) || v.u32(tf1 ? 76 : 80) != v.size())
        bad("native sequence list requires complete IDST52/53");
    const auto count = v.u32(tf1 ? 188 : 192), table = v.u32(tf1 ? 192 : 196);
    if (count > 10000)
        bad("native sequence count exceeds limit");
    v.require(table, U(count) * (tf1 ? 212 : 232));
    std::vector<StudioAnimationEntry> out;
    for (unsigned i = 0; i < count; ++i)
    {
        StudioAnimationEntry entry;
        entry.index = i;
        try
        {
            entry.info = describe_studio(v, i, 0).info;
        }
        catch (const Error &e)
        {
            entry.info.name = "sequence " + std::to_string(i);
            entry.blocker = e.what();
        }
        out.push_back(std::move(entry));
    }
    return out;
}
std::shared_ptr<const AnimationClip> load_studio_animation(std::span<const std::uint8_t> bytes,
                                                           const ModelPreview &skeleton, unsigned sequence,
                                                           unsigned blend)
{
    auto clip = std::make_shared<AnimationClip>();
    clip->bytes.assign(bytes.begin(), bytes.end());
    const View v{clip->bytes};
    clip->desc = describe_studio(v, sequence, blend);
    clip->studio_sequence = int(sequence);
    clip->parameters = pose_parameters(v, clip->desc.profile == 52 ? 300 : 304, clip->desc.profile == 52 ? 304 : 308);
    clip->source_rig_guid = skeleton.source_guid;
    clip->source_rig_name = skeleton.name;
    clip->skeleton = skeleton.bones;
    clip->target = skeleton.bones;
    if (clip->desc.info.bones != skeleton.bones.size())
        bad("native model and preview skeleton counts differ");
    const U seq = clip->desc.seq, weights = relative(v, seq, seq + 156);
    v.require(weights, U(skeleton.bones.size()) * 4);
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
    {
        clip->remap.push_back(int(i));
        clip->weights.push_back(std::clamp(real(v, weights + i * 4), 0.f, 1.f));
    }
    (void)frame_pose(*clip, 0);
    (void)frame_pose(*clip, clip->desc.info.frames - 1);
    return clip;
}
std::shared_ptr<const AnimationClip> load_animation(std::span<const std::uint8_t> rseq, const ModelPreview &skeleton,
                                                    unsigned blend)
{
    auto clip = std::make_shared<AnimationClip>();
    clip->bytes.assign(rseq.begin(), rseq.end());
    clip->desc = describe(View{clip->bytes}, blend, unsigned(skeleton.bones.size()));
    clip->source_rig_guid = skeleton.source_guid;
    clip->source_rig_name = skeleton.name;
    clip->skeleton = skeleton.bones;
    clip->target = skeleton.bones;
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
        clip->remap.push_back(static_cast<int>(i));
    if (clip->desc.info.bones != clip->skeleton.size())
        bad("sequence and selected rig have different bone counts: " + std::to_string(clip->desc.info.bones) + " and " +
            std::to_string(clip->skeleton.size()) + ". Use the rig or model this sequence was made for.");
    const auto view = View{clip->bytes};
    const auto weight_start = view.u32(156);
    for (std::size_t i = 0; i < clip->skeleton.size(); ++i)
        clip->weights.push_back(std::clamp(real(view, weight_start + i * 4), 0.f, 1.f));
    (void)frame_pose(*clip, 0);
    (void)frame_pose(*clip, clip->desc.info.frames - 1);
    return clip;
}
std::shared_ptr<const AnimationClip> load_profiled_animation(SequenceBuffers data, const ModelPreview &skeleton,
                                                             unsigned blend)
{
    if (data.header == 48)
        return load_animation(data.studio, skeleton, blend);
    auto clip = std::make_shared<AnimationClip>();
    clip->desc = describe_profiled(data, blend);
    clip->bytes = std::move(data.studio);
    clip->external = std::move(data.external);
    clip->anim_data = std::move(data.anim_data);
    clip->skeleton = clip->target = skeleton.bones;
    clip->source_rig_guid = skeleton.source_guid;
    clip->source_rig_name = skeleton.name;
    if (clip->desc.info.bones != skeleton.bones.size())
        bad("native sequence and selected rig bone counts differ");
    const View v{clip->bytes};
    const auto weights = clip->desc.shared_weights ? 0
                         : clip->desc.compact      ? compact_relative(v, 0, 82)
                                                   : U(v.u32(156));
    if (!clip->desc.shared_weights)
        v.require(weights, U(skeleton.bones.size()) * 4);
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
    {
        clip->remap.push_back(int(i));
        clip->weights.push_back(clip->desc.shared_weights ? (clip->desc.shared_weights == 3 ? 1.f : 0.f)
                                                          : std::clamp(real(v, weights + i * 4), 0.f, 1.f));
    }
    (void)frame_pose(*clip, 0);
    (void)frame_pose(*clip, clip->desc.info.frames - 1);
    return clip;
}
std::shared_ptr<const AnimationClip> load_animation(const Package &p, const Asset &a, const ModelPreview &skeleton,
                                                    unsigned blend)
{
    return load_animation(std::span<const Package>(&p, 1), p, a, skeleton, blend);
}
namespace
{
std::array<float, 4> quat_product(const std::array<float, 4> &a, const std::array<float, 4> &b)
{
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
std::array<float, 4> weighted_delta(std::array<float, 4> q, float weight)
{
    q = normalized(q);
    if (q[3] < 0)
        for (auto &x : q)
            x = -x;
    const auto angle = std::acos(std::clamp(q[3], -1.f, 1.f));
    if (angle < .00001f)
        return blend_quat({0, 0, 0, 1}, q, weight);
    const auto amount = std::sin(angle * weight) / std::sin(angle);
    for (unsigned i = 0; i < 3; ++i)
        q[i] *= amount;
    q[3] = std::cos(angle * weight);
    return normalized(q);
}
AnimationPose local_sample(const AnimationClip &clip, double seconds, bool loop, bool movement)
{
    if (!std::isfinite(seconds) || seconds < 0)
        bad("sample time must be finite and nonnegative");
    const auto duration = clip.desc.info.duration;
    double time = loop && duration > 0 ? std::fmod(seconds, duration) : std::min(seconds, duration);
    const double frame = time * clip.desc.info.fps;
    const auto first = static_cast<unsigned>(std::min<double>(std::floor(frame), clip.desc.info.frames - 1)),
               second = std::min(first + 1, clip.desc.info.frames - 1);
    const auto alpha = static_cast<float>(frame - first);
    AnimationPose out;
    out.time = time;
    out.local = frame_pose(clip, first, movement);
    // The second frame only contributes when it differs and has nonzero weight.
    if (second == first || alpha == 0)
    {
        for (auto &transform : out.local)
            transform.rotation = normalized(transform.rotation);
        return out;
    }
    const auto next = frame_pose(clip, second, movement);
    for (std::size_t i = 0; i < out.local.size(); ++i)
    {
        for (unsigned a = 0; a < 3; ++a)
        {
            out.local[i].position[a] += alpha * (next[i].position[a] - out.local[i].position[a]);
            out.local[i].scale[a] += alpha * (next[i].scale[a] - out.local[i].scale[a]);
        }
        out.local[i].rotation = blend_quat(out.local[i].rotation, next[i].rotation, alpha);
    }
    return out;
}
AnimationPose mapped_sample(const AnimationClip &clip, double seconds, bool loop, bool movement)
{
    auto source = local_sample(clip, seconds, loop, movement);
    AnimationPose target;
    target.time = source.time;
    target.local.reserve(clip.target.size());
    for (std::size_t i = 0; i < clip.target.size(); ++i)
    {
        const auto mapped = clip.remap[i];
        target.local.push_back(mapped >= 0 ? source.local.at(mapped)
                                           : (clip.desc.info.delta
                                                  ? AnimationTransform{}
                                                  : AnimationTransform{clip.target[i].position, clip.target[i].scale,
                                                                       clip.target[i].rotation}));
    }
    return target;
}
AnimationPose compose_world(const AnimationClip &clip, AnimationPose out)
{
    const auto count = out.local.size();
    out.world.resize(count);
    out.skinning.resize(count);
    // Parent-first composition without recursion: walk each unvisited bone's
    // ancestor chain up to a composed (or root) bone, then compose it top-down.
    std::vector<unsigned char> state(count);
    std::vector<std::size_t> chain;
    for (std::size_t start = 0; start < count; ++start)
    {
        chain.clear();
        for (std::size_t i = start; state[i] != 2;)
        {
            if (state[i] == 1)
                bad("rig parent cycle");
            state[i] = 1;
            chain.push_back(i);
            const auto parent = clip.target[i].parent;
            if (parent < -1 || parent >= static_cast<int>(count))
                bad("invalid rig parent");
            if (parent < 0)
                break;
            i = std::size_t(parent);
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        {
            const auto i = *it;
            const auto parent = clip.target[i].parent;
            const auto local = matrix(out.local[i]);
            out.world[i] = parent >= 0 ? product(out.world[std::size_t(parent)], local) : local;
            out.skinning[i] = product(out.world[i], clip.target[i].inverse_bind);
            state[i] = 2;
        }
    }
    return out;
}
}
AnimationPose sample_animation_additive(const AnimationClip &clip, double seconds, const AnimationPose &base,
                                        float user_weight, bool loop, bool movement)
{
    if (!clip.desc.info.delta)
        bad("selected clip is not additive");
    if (base.local.size() != clip.target.size())
        bad("additive base skeleton differs");
    if (!std::isfinite(user_weight))
        bad("nonfinite additive weight");
    auto delta = mapped_sample(clip, seconds, loop, movement);
    auto out = base;
    out.time = delta.time;
    user_weight = std::clamp(user_weight, 0.f, 1.f);
    if (user_weight == 0)
        return out;
    // Reuses our authored Alpha selected-base composition contract. This decoder
    // remains in native Source space, so the old export-yaw undo is unnecessary.
    for (std::size_t i = 0; i < out.local.size(); ++i)
    {
        const auto source = clip.remap[i];
        const auto weight = source < 0 ? 0.f : user_weight * clip.weights.at(source);
        if (weight == 0)
            continue;
        auto &target = out.local[i];
        const auto &change = delta.local[i];
        const auto original = target;
        const auto q = normalized(original.rotation);
        const std::array<float, 4> point{change.position[0] * weight, change.position[1] * weight,
                                         change.position[2] * weight, 0},
            inverse{-q[0], -q[1], -q[2], q[3]};
        const auto translated = quat_product(quat_product(q, point), inverse);
        for (unsigned a = 0; a < 3; ++a)
        {
            target.position[a] = original.position[a] + translated[a];
            target.scale[a] = original.scale[a] * (1 + (change.scale[a] - 1) * weight);
        }
        target.rotation = normalized(quat_product(q, weighted_delta(change.rotation, weight)));
    }
    return compose_world(clip, std::move(out));
}
AnimationPose animation_reference_pose(const AnimationClip &clip)
{
    AnimationPose pose;
    for (std::size_t i = 0; i < clip.target.size(); ++i)
    {
        const auto source = i < clip.remap.size() ? clip.remap[i] : -1;
        const auto &bone = source >= 0 && std::size_t(source) < clip.skeleton.size()
                               ? clip.skeleton[std::size_t(source)]
                               : clip.target[i];
        pose.local.push_back({bone.position, bone.scale, bone.rotation});
    }
    return compose_world(clip, std::move(pose));
}
AnimationPose sample_animation(const AnimationClip &clip, double seconds, bool loop, bool movement)
{
    if (!clip.desc.info.delta)
        return compose_world(clip, mapped_sample(clip, seconds, loop, movement));
    auto base = animation_reference_pose(clip);
    return sample_animation_additive(clip, seconds, base, 1, loop, movement);
}
AnimationBlendGrid animation_blend_grid(const AnimationClip &clip)
{
    const View v{clip.bytes};
    const U seq = clip.desc.seq;
    AnimationBlendGrid grid;
    const auto width = clip.desc.compact ? unsigned(v.u8(seq + 84)) : v.u32(seq + 68),
               height = clip.desc.compact ? unsigned(v.u8(seq + 85)) : v.u32(seq + 72);
    if (!width || !height || width > 64 || height > 64 || U(width) * height != clip.desc.info.blends ||
        U(width) * height > 64 || U(width) * height < 2)
        bad("unsupported variant blend grid");
    U key_table = 0;
    if (clip.desc.compact ? v.u16(seq + 86) != 0 : v.u32(seq + 160) != 0)
    {
        key_table = clip.desc.compact ? compact_relative(v, seq, seq + 86) : relative(v, seq, seq + 160);
        v.require(key_table, (U(width) + height) * 4);
    }
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        auto &a = grid.axes[axis];
        a.count = axis ? height : width;
        a.parameter = clip.desc.compact ? int(std::bit_cast<std::int16_t>(v.u16(seq + 44 + axis * 2)))
                                        : si(v, seq + 76 + axis * 4);
        a.start = real(v, seq + (clip.desc.compact ? 48 : 84) + axis * 4);
        a.end = real(v, seq + (clip.desc.compact ? 56 : 92) + axis * 4);
        if (a.parameter >= 0 && std::size_t(a.parameter) < clip.parameters.size())
            a.name = clip.parameters[a.parameter].name;
        if (key_table)
        {
            const auto at = key_table + (axis ? U(width) * 4 : 0);
            for (unsigned i = 0; i < a.count; ++i)
                a.keys.push_back(real(v, at + U(i) * 4));
            if (a.count > 1)
            {
                const bool increasing = a.keys.back() > a.keys.front();
                for (unsigned i = 1; i < a.count; ++i)
                    if (increasing ? !(a.keys[i] > a.keys[i - 1]) : !(a.keys[i] < a.keys[i - 1]))
                        bad("nonuniform pose keys must be strictly monotonic");
                a.start = a.keys.front();
                a.end = a.keys.back();
            }
        }
        if (a.count > 1 && (a.parameter < 0 || a.start == a.end))
            bad("missing mapped pose parameter or invalid range");
    }
    return grid;
}
unsigned animation_timeline_variant(std::span<const std::shared_ptr<const AnimationClip>> variants, unsigned selected)
{
    if (variants.empty())
        bad("no animation variants");
    if (selected >= variants.size())
        return 0;
    if (!variants[selected])
        bad("selected timeline variant is missing");
    const auto neutral = [](const AnimationClip &clip) {
        return (clip.desc.flags & 0x24) == 0x24;
    };
    if (neutral(*variants[selected]))
        for (unsigned i = 0; i < variants.size(); ++i)
            if (variants[i] && !neutral(*variants[i]) && variants[i]->desc.info.frames > 1)
                return i;
    return selected;
}
AnimationPose sample_animation_grid(std::span<const std::shared_ptr<const AnimationClip>> variants,
                                    const std::array<float, 2> &parameters, double cycle, const AnimationPose *base,
                                    float weight)
{
    if (variants.empty() || !variants[0] || !std::isfinite(cycle))
        bad("invalid grid variants/cycle");
    const auto &anchor = *variants[0];
    const auto grid = animation_blend_grid(anchor);
    const auto width = grid.axes[0].count, height = grid.axes[1].count;
    if (variants.size() != std::size_t(width) * height)
        bad("grid variant count differs from sequence");
    float coordinates[2]{};
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        const auto &a = grid.axes[axis];
        if (a.count > 1)
        {
            if (!std::isfinite(parameters[axis]))
                bad("nonfinite pose parameter");
            if (a.keys.empty())
                coordinates[axis] =
                    std::clamp((parameters[axis] - a.start) / (a.end - a.start), 0.f, 1.f) * (a.count - 1);
            else
            {
                const bool increasing = a.keys.back() > a.keys.front();
                const float value = parameters[axis];
                if (increasing ? value <= a.keys.front() : value >= a.keys.front())
                    coordinates[axis] = 0;
                else if (increasing ? value >= a.keys.back() : value <= a.keys.back())
                    coordinates[axis] = float(a.count - 1);
                else
                    for (unsigned i = 1; i < a.count; ++i)
                        if (increasing ? value <= a.keys[i] : value >= a.keys[i])
                        {
                            coordinates[axis] = float(i - 1) + (value - a.keys[i - 1]) / (a.keys[i] - a.keys[i - 1]);
                            break;
                        }
            }
        }
    }
    const auto x0 = unsigned(coordinates[0]), y0 = unsigned(coordinates[1]), x1 = std::min(x0 + 1, width - 1),
               y1 = std::min(y0 + 1, height - 1);
    const unsigned corners[] = {y0 * width + x0, y0 * width + x1, y1 * width + x0, y1 * width + x1};
    const float x = coordinates[0] - x0, y = coordinates[1] - y0;
    std::array<AnimationPose, 4> poses;
    if (!variants[corners[0]])
        bad("missing first grid corner");
    const bool delta = variants[corners[0]]->desc.info.delta;
    for (unsigned c = 0; c < 4; ++c)
    {
        const auto &clip = variants[corners[c]];
        if (!clip || clip->desc.info.delta != delta || clip->target.size() != anchor.target.size())
            bad("unavailable or mixed additive grid corners");
        for (std::size_t b = 0; b < anchor.target.size(); ++b)
            if (clip->target[b].name != anchor.target[b].name || clip->target[b].parent != anchor.target[b].parent)
                bad("grid corners target different skeletons");
        bool duplicate = false;
        for (unsigned previous = 0; previous < c; ++previous)
            if (corners[c] == corners[previous])
            {
                poses[c] = poses[previous];
                duplicate = true;
                break;
            }
        if (duplicate)
            continue;
        const auto time = std::clamp(cycle, 0., 1.) * clip->desc.info.duration;
        poses[c] = base && clip->desc.info.delta ? sample_animation_additive(*clip, time, *base, weight, false)
                                                 : sample_animation(*clip, time, false);
    }
    const auto slerp = [](std::array<float, 4> a, std::array<float, 4> b, float t) {
        a = normalized(a);
        b = normalized(b);
        float dot = 0;
        for (unsigned i = 0; i < 4; ++i)
            dot += a[i] * b[i];
        if (dot < 0)
        {
            dot = -dot;
            for (auto &v : b)
                v = -v;
        }
        dot = std::clamp(dot, -1.f, 1.f);
        if (dot > .9995f)
            return blend_quat(a, b, t);
        const auto angle = std::acos(dot), sine = std::sin(angle), left = std::sin((1 - t) * angle) / sine,
                   right = std::sin(t * angle) / sine;
        for (unsigned i = 0; i < 4; ++i)
            a[i] = a[i] * left + b[i] * right;
        return normalized(a);
    };
    auto out = poses[0];
    for (std::size_t bone = 0; bone < out.local.size(); ++bone)
    {
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const auto mix = [&](auto field) {
                const float a = field(poses[0].local[bone]), b = field(poses[1].local[bone]),
                            c = field(poses[2].local[bone]), d = field(poses[3].local[bone]);
                return ((1 - x) * a + x * b) * (1 - y) + ((1 - x) * c + x * d) * y;
            };
            out.local[bone].position[axis] = mix([&](const auto &t) { return t.position[axis]; });
            out.local[bone].scale[axis] = mix([&](const auto &t) { return t.scale[axis]; });
        }
        out.local[bone].rotation = slerp(slerp(poses[0].local[bone].rotation, poses[1].local[bone].rotation, x),
                                         slerp(poses[2].local[bone].rotation, poses[3].local[bone].rotation, x), y);
    }
    return compose_world(anchor, std::move(out));
}
ModelPreview skin_model_preview(const ModelPreview &bind, const AnimationPose &pose)
{
    if (pose.skinning.size() != bind.bones.size())
        bad("pose skeleton differs from model");
    auto result = bind;
    for (std::size_t i = 0; i < result.vertices.size(); ++i)
    {
        const auto &source = bind.vertices[i];
        auto &target = result.vertices[i];
        if (source.influences.empty())
            continue;
        PreviewVec3 p{}, n{};
        float sum = 0;
        for (const auto influence : source.influences)
        {
            if (influence.bone >= pose.skinning.size() || !std::isfinite(influence.weight) || influence.weight < 0)
                bad("invalid vertex influence");
            const auto &m = pose.skinning[influence.bone];
            for (unsigned row = 0; row < 3; ++row)
            {
                float position = m[row * 4 + 3], normal = 0;
                for (unsigned col = 0; col < 3; ++col)
                {
                    position += m[row * 4 + col] * source.position[col];
                    normal += m[row * 4 + col] * source.normal[col];
                }
                p[row] += influence.weight * position;
                n[row] += influence.weight * normal;
            }
            sum += influence.weight;
        }
        if (sum < 1e-8f)
            bad("zero vertex weight sum");
        float norm = 0;
        for (unsigned a = 0; a < 3; ++a)
        {
            target.position[a] = p[a] / sum;
            norm += n[a] * n[a];
        }
        if (norm > 1e-12f)
            for (unsigned a = 0; a < 3; ++a)
                target.normal[a] = n[a] / std::sqrt(norm);
    }
    for (std::size_t i = 0; i < result.bones.size(); ++i)
    {
        result.bones[i].position = pose.local[i].position;
        result.bones[i].rotation = pose.local[i].rotation;
        result.bones[i].scale = pose.local[i].scale;
        result.bones[i].local = matrix(pose.local[i]);
        result.bones[i].world = pose.world[i];
    }
    for (auto &attachment : result.attachments)
        attachment.world = product(pose.world.at(attachment.bone), attachment.local);
    return result;
}
namespace
{
Range package_pointer(const Package &p, U field, U bytes)
{
    auto v = p.view();
    const auto page = v.u32(field), offset = v.u32(field + 4);
    if (page >= p.segments.size())
        bad("rig PagePtr is absent");
    const auto &segment = p.segments[page];
    if (offset > segment.size || bytes > segment.size - offset)
        bad("rig PagePtr crosses page");
    return {segment.file_offset + offset, bytes};
}
std::vector<U> guid_list(const Package &p, U field, U count)
{
    if (count > 1000000)
        bad("excessive rig references");
    std::vector<U> out;
    if (!count)
        return out;
    const auto where = package_pointer(p, field, count * 8).offset;
    for (U i = 0; i < count; ++i)
        out.push_back(p.view().u64(where + i * 8));
    return out;
}
// The sequence is listed by the rig, or by the model itself (a model can carry sequences made for its own bones).
bool rig_references(const Package &p, const Asset &rig, U sequence)
{
    if (rig.type == "mdl_" && asset_version_profile(rig))
    {
        const auto refs = guid_list(p, rig.header.offset + 104, p.view().u32(rig.header.offset + 100));
        return std::find(refs.begin(), refs.end(), sequence) != refs.end();
    }
    if (rig.type != "arig" || rig.version < 4 || rig.version > 7 || rig.header.size != 40)
        return false;
    const auto refs =
        guid_list(p, rig.header.offset + 24,
                  rig.version == 4 ? p.view().u32(rig.header.offset + 20) : p.view().u16(rig.header.offset + 18));
    return std::find(refs.begin(), refs.end(), sequence) != refs.end();
}
}

namespace
{
ModelPreview preview_compact_rig(const Package &p, const Asset &a)
{
    const auto profile = inspect_native_rig_profile(p, a);
    const auto v = p.view().slice(profile.studio.offset, profile.studio.size);
    auto offset = [](unsigned raw) {
        return U(raw & 0xfffe) << (4 * (raw & 1));
    };
    ModelPreview out;
    out.source_guid = a.guid;
    const auto name = package_pointer(p, a.header.offset + 8, 1);
    out.name = p.view().cstring(name.offset, 4096);
    out.bones.resize(profile.bones);
    for (unsigned i = 0; i < profile.bones; ++i)
    {
        const U header = profile.bone_headers + U(i) * 12,
                data = profile.bone_data + U(i) * (profile.studio_profile < 19 ? 128 : 16);
        auto &bone = out.bones[i];
        bone.name = v.cstring(header + offset(v.u16(header + 10)), 65536);
        bone.parent = std::bit_cast<int16_t>(v.u16(data + (profile.studio_profile < 19 ? 116 : 0)));
        if (profile.studio_profile < 19)
        {
            for (unsigned c = 0; c < 12; ++c)
                bone.inverse_bind[c] = real(v, data + c * 4);
            for (unsigned c = 0; c < 3; ++c)
            {
                bone.position[c] = real(v, data + 64 + c * 4);
                bone.euler[c] = real(v, data + 92 + c * 4);
                bone.scale[c] = real(v, data + 104 + c * 4);
            }
            for (unsigned c = 0; c < 4; ++c)
                bone.rotation[c] = real(v, data + 76 + c * 4);
        }
        else
        {
            auto table = [&](unsigned field, U stride) {
                return profile.linear_bones + offset(v.u16(profile.linear_bones + field)) + U(i) * stride;
            };
            for (unsigned c = 0; c < 12; ++c)
                bone.inverse_bind[c] = real(v, table(12, 48) + c * 4);
            for (unsigned c = 0; c < 3; ++c)
            {
                bone.position[c] = real(v, table(6, 12) + c * 4);
                bone.euler[c] = real(v, table(10, 12) + c * 4);
                bone.scale[c] = real(v, table(16, 12) + c * 4);
            }
            for (unsigned c = 0; c < 4; ++c)
                bone.rotation[c] = real(v, table(8, 16) + c * 4);
        }
        bone.rotation = normalized(bone.rotation);
    }
    AnimationClip reference;
    reference.target = out.bones;
    AnimationPose base;
    for (const auto &bone : out.bones)
        base.local.push_back({bone.position, bone.scale, bone.rotation});
    base = compose_world(reference, std::move(base));
    for (unsigned i = 0; i < profile.bones; ++i)
    {
        out.bones[i].world = base.world[i];
        out.bones[i].local = matrix(base.local[i]);
        for (unsigned c = 0; c < 3; ++c)
        {
            const auto value = base.world[i][c * 4 + 3];
            if (!i)
                out.bounds_min[c] = out.bounds_max[c] = value;
            else
            {
                out.bounds_min[c] = std::min(out.bounds_min[c], value);
                out.bounds_max[c] = std::max(out.bounds_max[c], value);
            }
        }
    }
    for (unsigned i = 0; i < profile.attachment_count; ++i)
    {
        const U at = profile.attachments + U(i) * 56;
        PreviewAttachment item;
        item.name = v.cstring(at + offset(v.u16(at)), 65536);
        item.bone = v.u16(at + 2);
        if (item.bone >= profile.bones)
            bad("compact rig attachment bone out of range");
        item.flags = v.u32(at + 4);
        for (unsigned j = 0; j < 12; ++j)
            item.local[j] = real(v, at + 8 + j * 4);
        item.world = product(out.bones[item.bone].world, item.local);
        out.attachments.push_back(std::move(item));
    }
    out.warnings.push_back("Native compact Studio" + std::to_string(profile.studio_profile) +
                           " rig; later sequence/datapoint playback remains separately profiled.");
    return out;
}
}
ModelPreview preview_rig(const Package &p, const Asset &a)
{
    if (a.version >= 5 && a.version <= 7)
    {
        if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
            bad("compact rig does not belong to package");
        return preview_compact_rig(p, a);
    }
    if (p.format != "rpak" || a.type != "arig" || a.version != 4 || a.header.size != 40 || a.index >= p.assets.size() ||
        p.assets[a.index].guid != a.guid)
        bad("requires owned S3 ARIG v4/header40");
    const auto minimum = package_pointer(p, a.header.offset, 84);
    const auto length = p.view().u32(minimum.offset + 80);
    if (length < 548 || length > 128 * 1024 * 1024)
        bad("invalid rig Studio length");
    const auto studio = package_pointer(p, a.header.offset, length);
    const auto v = p.view().slice(studio.offset, studio.size);
    if (v.u32(0) != 0x54534449 || v.u32(4) != 54)
        bad("requires IDST54 rig layout");
    ModelPreview out;
    out.source_guid = a.guid;
    const auto name = package_pointer(p, a.header.offset + 8, 1);
    out.name = p.view().cstring(name.offset, 4096);
    const auto count = v.u32(160), table = v.u32(164);
    if (!count || count > 4096)
        bad("invalid rig bone count");
    v.require(table, U(count) * 184);
    out.bones.resize(count);
    for (unsigned i = 0; i < count; ++i)
    {
        const U bone = table + U(i) * 184;
        auto &target = out.bones[i];
        target.name = text(v, bone, bone);
        target.parent = si(v, bone + 4);
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            target.position[axis] = real(v, bone + 32 + axis * 4);
            target.euler[axis] = real(v, bone + 60 + axis * 4);
            target.scale[axis] = real(v, bone + 72 + axis * 4);
        }
        for (unsigned q = 0; q < 4; ++q)
            target.rotation[q] = real(v, bone + 44 + q * 4);
        for (unsigned j = 0; j < 12; ++j)
            target.inverse_bind[j] = real(v, bone + 84 + j * 4);
    }
    AnimationClip reference;
    reference.target = out.bones;
    AnimationPose base;
    for (const auto &bone : out.bones)
        base.local.push_back({bone.position, bone.scale, bone.rotation});
    base = compose_world(reference, std::move(base));
    bool bounds = false;
    for (std::size_t i = 0; i < out.bones.size(); ++i)
    {
        out.bones[i].world = base.world[i];
        out.bones[i].local = matrix(base.local[i]);
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const auto value = base.world[i][axis * 4 + 3];
            if (!bounds)
                out.bounds_min[axis] = out.bounds_max[axis] = value;
            else
            {
                out.bounds_min[axis] = std::min(out.bounds_min[axis], value);
                out.bounds_max[axis] = std::max(out.bounds_max[axis], value);
            }
        }
        bounds = true;
    }
    const auto attachments = v.u32(244), attachment_table = v.u32(248);
    if (attachments > 65536)
        bad("excessive rig attachments");
    v.require(attachment_table, U(attachments) * 60);
    for (U i = 0; i < attachments; ++i)
    {
        const auto at = attachment_table + i * 60;
        PreviewAttachment item;
        item.name = text(v, at, at);
        item.flags = v.u32(at + 4);
        item.bone = v.u32(at + 8);
        if (item.bone >= count)
            bad("rig attachment bone out of range");
        for (unsigned j = 0; j < 12; ++j)
            item.local[j] = real(v, at + 12 + j * 4);
        item.world = product(out.bones[item.bone].world, item.local);
        out.attachments.push_back(std::move(item));
    }
    return out;
}
std::shared_ptr<const AnimationClip> load_animation(std::span<const Package> loaded, const Package &sequence_package,
                                                    const Asset &sequence, const ModelPreview &model, unsigned blend)
{
    std::vector<U> preferred;
    if (model.source_guid)
        for (const auto &p : loaded)
            for (const auto &asset : p.assets)
                if (asset.guid == model.source_guid)
                {
                    if (asset.type == "arig")
                        preferred.push_back(asset.guid);
                    else if (asset.type == "mdl_" && asset_version_profile(asset))
                    {
                        const auto refs =
                            guid_list(p, asset.header.offset + 56, p.view().u32(asset.header.offset + 64));
                        preferred.insert(preferred.end(), refs.begin(), refs.end());
                    }
                }
    // A sequence decodes only with the bones of the rig it was made for. Several rigs can list it, and the one the
    // model declares need not be it: the number of bones the sequence itself was written for decides (0 when it
    // does not tell). First the declared rigs, then every loaded rig and model that lists the sequence.
    const auto read = [&](const Package &p, const Asset &candidate,
                          unsigned bones) -> std::shared_ptr<const AnimationClip> {
        auto rig = candidate.type == "arig" ? preview_rig(p, candidate) : preview_model(p, candidate);
        if (bones && rig.bones.size() != bones)
            return nullptr;
        auto bytes =
            sequence_bytes(sequence_package, sequence, unsigned(rig.bones.size()), loaded, candidate.guid, blend);
        const auto info = describe_profiled(bytes, blend).info;
        if (rig.bones.size() != info.bones)
            return nullptr;
        auto clip = std::const_pointer_cast<AnimationClip>(load_profiled_animation(bytes, rig, blend));
        clip->sequence_guid = sequence.guid;
        if (candidate.type == "arig" && candidate.version == 4)
        {
            const auto studio_min = package_pointer(p, candidate.header.offset, 84);
            const auto studio_length = p.view().u32(studio_min.offset + 80);
            const auto studio = package_pointer(p, candidate.header.offset, studio_length);
            clip->parameters = pose_parameters(p.view().slice(studio.offset, studio.size), 308, 312);
        }
        clip->target = model.bones;
        clip->remap.clear();
        std::map<std::string, int> names;
        for (std::size_t i = 0; i < rig.bones.size(); ++i)
            if (!names.emplace(lower(rig.bones[i].name), static_cast<int>(i)).second)
                bad("ambiguous source rig bone name");
        std::size_t mapped = 0;
        for (const auto &bone : model.bones)
        {
            const auto found = names.find(lower(bone.name));
            clip->remap.push_back(found == names.end() ? -1 : found->second);
            if (found != names.end())
                ++mapped;
        }
        if (!mapped)
            bad("selected model has no named bones matching its declared animation rig");
        clip->desc.info.warnings.push_back("Declared rig name mapping: " + std::to_string(mapped) + " of " +
                                           std::to_string(model.bones.size()) +
                                           " model bones; unmatched bones retain base transforms");
        return clip;
    };
    const auto declared = [&](unsigned bones) -> std::shared_ptr<const AnimationClip> {
        for (const auto rig_guid : preferred)
            for (const auto &p : loaded)
                for (const auto &candidate : p.assets)
                    if (candidate.guid == rig_guid && rig_references(p, candidate, sequence.guid))
                        if (auto clip = read(p, candidate, bones))
                            return clip;
        return nullptr;
    };
    const auto layout = sequence_weight_span_bones(sequence_package, sequence);
    if (auto clip = declared(layout))
        return clip;
    if (layout && layout != model.bones.size())
    {
        for (const auto &p : loaded)
            for (const auto &candidate : p.assets)
                if (rig_references(p, candidate, sequence.guid))
                    if (auto clip = read(p, candidate, layout))
                        return clip;
        if (auto clip = declared(0))
            return clip;
    }
    auto clip = std::const_pointer_cast<AnimationClip>(load_profiled_animation(
        sequence_bytes(sequence_package, sequence, unsigned(model.bones.size()), loaded, model.source_guid, blend),
        model, blend));
    clip->sequence_guid = sequence.guid;
    return clip;
}
std::vector<std::uint64_t> model_animation_guids(std::span<const Package> loaded, const Package &p, const Asset &asset)
{
    if (p.format != "rpak" || asset.index >= p.assets.size() || p.assets[asset.index].guid != asset.guid)
        bad("animation references require an owned RPAK asset");
    if (asset.type == "arig" && asset.version >= 4 && asset.version <= 7 && asset.header.size == 40)
    {
        p.view().require(asset.header.offset, 40);
        return guid_list(p, asset.header.offset + 24,
                         asset.version == 4 ? p.view().u32(asset.header.offset + 20)
                                            : p.view().u16(asset.header.offset + 18));
    }
    if (asset.type != "mdl_" || asset.version != 10 || asset.header.size != 120)
        bad("animation references require MDL v10/header120 or ARIG v4/header40");
    auto list = [](const Package &package, U field, U count) {
        if (count > 1000000)
            bad("animation reference count exceeds bound");
        std::vector<U> result;
        if (!count)
            return result;
        const auto v = package.view();
        const auto page = v.u32(field), offset = v.u32(field + 4);
        if (page >= package.segments.size())
            bad("animation reference page absent");
        const auto &segment = package.segments[page];
        if (offset > segment.size || count * 8 > segment.size - offset)
            bad("animation references cross page");
        for (U i = 0; i < count; ++i)
            result.push_back(v.u64(segment.file_offset + offset + i * 8));
        return result;
    };
    const auto v = p.view();
    v.require(asset.header.offset, 120);
    const auto h = asset.header.offset;
    auto direct = list(p, h + 104, v.u32(h + 100));
    const auto rigs = list(p, h + 56, v.u32(h + 64));
    std::set<U> seen;
    std::vector<U> result;
    auto add = [&](U guid) {
        if (seen.insert(guid).second)
            result.push_back(guid);
    };
    for (auto guid : direct)
        add(guid);
    std::map<U, std::pair<const Package *, const Asset *>> available;
    for (const auto &package : loaded)
        for (const auto &candidate : package.assets)
            if (candidate.type == "arig" && candidate.version >= 4 && candidate.version <= 7 &&
                candidate.header.size == 40)
                available.try_emplace(candidate.guid, &package, &candidate);
    for (auto guid : rigs)
    {
        const auto found = available.find(guid);
        if (found == available.end())
            continue;
        const auto &package = *found->second.first;
        const auto &rig = *found->second.second;
        package.view().require(rig.header.offset, 40);
        for (auto sequence : list(package, rig.header.offset + 24,
                                  rig.version == 4 ? package.view().u32(rig.header.offset + 20)
                                                   : package.view().u16(rig.header.offset + 18)))
            add(sequence);
    }
    return result;
}
std::vector<std::uint64_t> model_animation_guids(const Package &p, const Asset &asset)
{
    return model_animation_guids(std::span<const Package>(&p, 1), p, asset);
}
AnimationInfo inspect_animation(std::span<const Package> loaded, const Package &p, const Asset &a,
                                const ModelPreview &model, unsigned blend)
{
    return animation_info(*load_animation(loaded, p, a, model, blend));
}
AnimationOriginSample sample_animation_origin(const AnimationClip &clip, double seconds, bool loop)
{
    if (!std::isfinite(seconds) || seconds < 0)
        bad("origin sample time must be finite/nonnegative");
    const auto duration = clip.desc.info.duration;
    const auto time = loop && duration > 0 ? std::fmod(seconds, duration) : std::min(seconds, duration);
    return origin_frame(clip, float(time * clip.desc.info.fps));
}
std::vector<AnimationNoInterpRange> animation_no_interp_ranges(const AnimationClip &clip)
{
    if (!clip.desc.compact || clip.desc.profile < 12)
        return {};
    const View v{clip.bytes};
    const unsigned count = v.u16(114);
    std::vector<AnimationNoInterpRange> out;
    if (!count)
        return out;
    const auto table = compact_relative(v, 0, 112);
    v.require(table, U(count) * 8);
    for (unsigned i = 0; i < count; ++i)
    {
        const unsigned first = v.u32(table + U(i) * 8), last = v.u32(table + U(i) * 8 + 4);
        if (first > last || last >= clip.desc.info.frames)
            bad("no-interp metadata range exceeds clip");
        out.push_back({first, last});
    }
    return out;
}
std::size_t animation_matched_bones(const AnimationClip &clip)
{
    return std::size_t(std::count_if(clip.remap.begin(), clip.remap.end(), [](int bone) { return bone >= 0; }));
}
}
// Autolayer + IK simulation (shares this translation unit's decoders).
#include "animation_simulation.inl"
