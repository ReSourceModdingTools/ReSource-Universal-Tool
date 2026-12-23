// Autolayer + IK simulation for the sequence preview. Included at the end of animation_preview.cpp so it shares that
// translation unit's bounded decoders (View helpers, R5 and classic scalar tracks, frame sampling, world composition).
//
// Mirrors Source CStudioHdr pose accumulation for one entity:
//   AccumulatePose: sequence pose -> AddLocalLayers (STUDIO_LOCAL) -> SlerpBones / additive -> AddDependencies (IK
//   rules x weight) -> AddSequenceLayers (non-local, recursive) -> SolveSequenceLocks; then CIKContext solves the
//   collected rules on the model's IK chains (Studio_SolveIK, 2-bone).
// Everything is derived from the stored sequence, autolayer, IK rule/lock and IK chain records. Game state that a
// preview has no source for is replaced by the closest stored data and noted at the point of use:
//   - ground traces (rule height/radius/floor/drop/top): the stored entity-relative target is used, i.e. flat ground
//     at the model origin carried by the clip's own stored root movement;
//   - IK_ATTACHMENT targets on other entities: the model's own attachment of that name, when it has one;
//   - latch/unlatch footplant state across frames: release/unlatch return the chain toward its animated pose.
#include "formats/model_metadata.hpp"
namespace rsr
{
namespace
{
// ---- small vector/quaternion helpers (xyzw, Source conventions as used by matrix()/quat_product()) ----
using SimQ = std::array<float, 4>;
struct SimFrame
{
    PreviewVec3 position{};
    SimQ rotation{0, 0, 0, 1};
};
PreviewVec3 sim_add(const PreviewVec3 &a, const PreviewVec3 &b)
{
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
PreviewVec3 sim_sub(const PreviewVec3 &a, const PreviewVec3 &b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
PreviewVec3 sim_scale(const PreviewVec3 &a, float f)
{
    return {a[0] * f, a[1] * f, a[2] * f};
}
float sim_dot(const PreviewVec3 &a, const PreviewVec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
PreviewVec3 sim_cross(const PreviewVec3 &a, const PreviewVec3 &b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float sim_length(const PreviewVec3 &a)
{
    return std::sqrt(sim_dot(a, a));
}
PreviewVec3 sim_lerp(const PreviewVec3 &a, const PreviewVec3 &b, float t)
{
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}
SimQ sim_conjugate(const SimQ &q)
{
    return {-q[0], -q[1], -q[2], q[3]};
}
PreviewVec3 sim_rotate(const SimQ &q, const PreviewVec3 &v)
{
    const auto r = quat_product(quat_product(q, {v[0], v[1], v[2], 0}), sim_conjugate(q));
    return {r[0], r[1], r[2]};
}
// Unit quaternion or identity when the stored value is degenerate (zeroed built-in rules).
SimQ sim_unit(const SimQ &q, bool *valid = nullptr)
{
    float norm = 0;
    for (auto x : q)
        norm += x * x;
    const bool ok = std::isfinite(norm) && norm > 1e-12f;
    if (valid)
        *valid = ok;
    return ok ? normalized(q) : SimQ{0, 0, 0, 1};
}
PreviewVec3 sim_origin(const PreviewMatrix &m)
{
    return {m[3], m[7], m[11]};
}
// Rotation of a (possibly scaled) row-major 3x4 bone matrix: columns are normalized first.
SimQ sim_matrix_rotation(const PreviewMatrix &m)
{
    float r[3][3];
    for (unsigned col = 0; col < 3; ++col)
    {
        const float length =
            std::sqrt(m[col] * m[col] + m[4 + col] * m[4 + col] + m[8 + col] * m[8 + col]);
        if (!std::isfinite(length) || length < 1e-12f)
            return {0, 0, 0, 1};
        for (unsigned row = 0; row < 3; ++row)
            r[row][col] = m[row * 4 + col] / length;
    }
    SimQ q{};
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0)
    {
        const float s = std::sqrt(trace + 1) * 2;
        q = {(r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s, .25f * s};
    }
    else if (r[0][0] > r[1][1] && r[0][0] > r[2][2])
    {
        const float s = std::sqrt(1 + r[0][0] - r[1][1] - r[2][2]) * 2;
        q = {.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s};
    }
    else if (r[1][1] > r[2][2])
    {
        const float s = std::sqrt(1 + r[1][1] - r[0][0] - r[2][2]) * 2;
        q = {(r[0][1] + r[1][0]) / s, .25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s};
    }
    else
    {
        const float s = std::sqrt(1 + r[2][2] - r[0][0] - r[1][1]) * 2;
        q = {(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, .25f * s, (r[1][0] - r[0][1]) / s};
    }
    return sim_unit(q);
}
SimFrame sim_frame(const PreviewMatrix &m)
{
    return {sim_origin(m), sim_matrix_rotation(m)};
}
SimFrame sim_concat(const SimFrame &a, const SimFrame &b)
{
    return {sim_add(a.position, sim_rotate(a.rotation, b.position)), sim_unit(quat_product(a.rotation, b.rotation))};
}
// Shortest-arc rotation taking direction `from` onto direction `to`.
SimQ sim_arc(const PreviewVec3 &from, const PreviewVec3 &to)
{
    const float lf = sim_length(from), lt = sim_length(to);
    if (!(lf > 1e-12f) || !(lt > 1e-12f))
        return {0, 0, 0, 1};
    const auto f = sim_scale(from, 1 / lf), t = sim_scale(to, 1 / lt);
    const float d = sim_dot(f, t);
    if (d < -0.999999f)
    {
        auto axis = sim_cross(f, {1, 0, 0});
        if (sim_length(axis) < 1e-6f)
            axis = sim_cross(f, {0, 1, 0});
        axis = sim_scale(axis, 1 / sim_length(axis));
        return {axis[0], axis[1], axis[2], 0};
    }
    const auto c = sim_cross(f, t);
    return sim_unit({c[0], c[1], c[2], 1 + d});
}

// ---- IK rule stream decoding ----
// Samples of a rule's error stream: Studio_IKRuleWeight indexes (frames - 1) * (cycle - start) from the rule's
// first stored frame, so the stream spans ceil((frames - 1) * (end - start)) + 1 samples. Stored cycles outside the
// format's range (start in [0, 1], start <= end <= 2) carry no forward stream (S3 signed tables are backwards,
// inactive windows), so their rule keeps its static target.
unsigned ik_sample_count(const AnimationIkRule &r, unsigned frames)
{
    if (!frames || !(r.start >= 0 && r.start <= 1 && r.end >= r.start && r.end <= 2))
        return 0;
    const float span = float(frames - 1) * (r.end - r.start);
    if (!std::isfinite(span))
        return 0;
    return unsigned(std::ceil(span)) + 1;
}
void ik_raw_errors(View v, U at, AnimationIkRule &r, unsigned frames)
{
    const auto count = ik_sample_count(r, frames);
    if (!count)
    {
        r.note = "uncompressed IK error stream has no forward sample window";
        return;
    }
    v.require(at, U(count) * 28);
    r.error.reserve(count);
    for (unsigned k = 0; k < count; ++k)
    {
        const U p = at + U(k) * 28;
        AnimationTransform t;
        t.position = {real(v, p), real(v, p + 4), real(v, p + 8)};
        t.scale = {1, 1, 1};
        t.rotation = sim_unit({real(v, p + 12), real(v, p + 16), real(v, p + 20), real(v, p + 24)});
        r.error.push_back(t);
    }
    r.error_rotation = true;
}
// R5 sectioned compressed stream (RSEQ v7/v10 table of i32 rule-relative section pointers, compact v11+ table of
// u16 compact offsets): each section holds 6 u16 section-relative track offsets of R5 scalar tracks. Retail S3
// rotation channels are not valid rotations, so only positions are used.
void ik_r5_errors(View v, U rule, U table, unsigned interval, const float (&scale)[6], bool compact,
                  AnimationIkRule &r, unsigned frames)
{
    const auto count = ik_sample_count(r, frames);
    if (!count || !interval)
    {
        r.note = "compressed IK error stream has no forward sample window";
        return;
    }
    const U sections = U(count - 1) / interval + 1;
    v.require(table, sections * (compact ? 2 : 4));
    r.error.reserve(count);
    for (unsigned k = 0; k < count; ++k)
    {
        const U index = k / interval, local = k % interval;
        const U section = compact ? compact_relative(v, rule, table + index * 2) : relative(v, rule, table + index * 4);
        v.require(section, 12);
        AnimationTransform t;
        t.scale = {1, 1, 1};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const U offset = v.u16(section + axis * 2);
            if (offset && offset < 12)
                bad("compressed IK track overlaps its offset table");
            t.position[axis] = offset ? scalar(v, section + offset, unsigned(local), v.size()) * scale[axis] : 0;
        }
        r.error.push_back(t);
    }
    r.error_rotation = false;
}
// Classic IDST52/53 mstudiocompressedikerror_t: scale[6] then 6 s16 header-relative RLE tracks, unsectioned.
void ik_studio_errors(View v, U header, AnimationIkRule &r, unsigned frames)
{
    const auto count = ik_sample_count(r, frames);
    if (!count)
    {
        r.note = "compressed IK error stream has no forward sample window";
        return;
    }
    v.require(header, 36);
    float scale[6];
    for (unsigned i = 0; i < 6; ++i)
        scale[i] = real(v, header + i * 4);
    r.error.reserve(count);
    for (unsigned k = 0; k < count; ++k)
    {
        float channel[6]{};
        for (unsigned i = 0; i < 6; ++i)
        {
            const auto offset = std::bit_cast<std::int16_t>(v.u16(header + 24 + i * 2));
            if (offset < 0)
                bad("negative compressed IK track offset");
            if (offset)
                channel[i] = studio_scalar(v, header + unsigned(offset), k, v.size()) * scale[i];
        }
        AnimationTransform t;
        t.position = {channel[0], channel[1], channel[2]};
        t.scale = {1, 1, 1};
        t.rotation = euler_quat({channel[3], channel[4], channel[5]});
        r.error.push_back(t);
    }
    r.error_rotation = true;
}
// Decodes one stream, keeping the rule (static target) when its stream is malformed.
template <class Decode> void ik_stream(AnimationIkRule &r, Decode &&decode)
{
    try
    {
        decode();
    }
    catch (const std::exception &e)
    {
        r.error.clear();
        r.error_rotation = false;
        r.note = std::string("IK error stream unreadable, static target used: ") + e.what();
    }
}
void ik_timing(View v, U at, AnimationIkRule &r)
{
    r.start = real(v, at);
    r.peak = real(v, at + 4);
    r.tail = real(v, at + 8);
    r.end = real(v, at + 12);
}
void ik_static(View v, U at, AnimationIkRule &r)
{
    r.position = {real(v, at), real(v, at + 4), real(v, at + 8)};
    r.rotation = {real(v, at + 12), real(v, at + 16), real(v, at + 20), real(v, at + 24)};
}
}

const char *animation_ik_rule_type_name(int type)
{
    switch (type)
    {
    case animation_ik_self:
        return "Self";
    case animation_ik_world:
        return "World";
    case animation_ik_ground:
        return "Ground";
    case animation_ik_release:
        return "Release";
    case animation_ik_attachment:
        return "Attachment";
    case animation_ik_unlatch:
        return "Unlatch";
    default:
        return "Unknown";
    }
}
std::vector<AnimationIkRule> animation_ik_rules(const AnimationClip &clip)
{
    const View v{clip.bytes};
    const auto &d = clip.desc;
    const unsigned frames = d.info.frames;
    std::vector<AnimationIkRule> out;
    if (d.compact)
    {
        v.require(d.anim, 24);
        const unsigned count = v.u16(d.anim + (d.asqd ? 16 : 20)), word = v.u16(d.anim + 22);
        // ikruleindex 3 / 5 select the engine's built-in release rules (chain 0, chains 0 and 1; full cycle).
        if (word == 3 || word == 5)
        {
            for (unsigned chain = 0; chain < (word == 3 ? 1u : 2u); ++chain)
            {
                AnimationIkRule r;
                r.type = animation_ik_release;
                r.chain = int(chain);
                r.bone = 0;
                r.slot = 0;
                r.tail = r.end = 1;
                r.builtin = true;
                r.note = "built-in release rule";
                out.push_back(std::move(r));
            }
            return out;
        }
        if (!count || word < 2)
            return out;
        const U table = compact_relative(v, d.anim, d.anim + 22);
        v.require(table, U(count) * 112);
        for (unsigned i = 0; i < count; ++i)
        {
            const U q = table + U(i) * 112;
            AnimationIkRule r;
            r.chain = std::bit_cast<std::int16_t>(v.u16(q));
            r.bone = std::bit_cast<std::int16_t>(v.u16(q + 2));
            r.type = std::bit_cast<std::int8_t>(v.u8(q + 4));
            r.slot = std::bit_cast<std::int8_t>(v.u8(q + 5));
            const unsigned interval = v.u16(q + 6);
            float scale[6];
            for (unsigned c = 0; c < 6; ++c)
                scale[c] = real(v, q + 8 + c * 4);
            r.first_frame = std::bit_cast<std::int16_t>(v.u16(q + 34));
            r.attachment = compact_text(v, q, q + 38);
            ik_timing(v, q + 40, r);
            r.contact = real(v, q + 56);
            r.drop = real(v, q + 60);
            r.top = real(v, q + 64);
            r.height = real(v, q + 68);
            r.end_height = real(v, q + 72);
            r.radius = real(v, q + 76);
            r.floor = real(v, q + 80);
            ik_static(v, q + 84, r);
            if (v.u16(q + 36))
                ik_stream(r, [&] { ik_raw_errors(v, compact_relative(v, q, q + 36), r, frames); });
            else if (interval && v.u16(q + 32))
                ik_stream(r, [&] {
                    ik_r5_errors(v, q, compact_relative(v, q, q + 32), interval, scale, true, r, frames);
                });
            out.push_back(std::move(r));
        }
        return out;
    }
    const bool studio = d.profile == 52 || d.profile == 53;
    if (studio)
    {
        const bool tf1 = d.profile == 52;
        v.require(d.anim, tf1 ? 68 : 44);
        const unsigned count = v.u32(d.anim + (tf1 ? 60 : 36));
        if (!count)
            return out;
        const U stride = tf1 ? 152 : 140;
        const U table = relative(v, d.anim, d.anim + (tf1 ? 64 : 40));
        v.require(table, U(count) * stride);
        for (unsigned i = 0; i < count; ++i)
        {
            const U q = table + U(i) * stride;
            AnimationIkRule r;
            r.type = si(v, q + 4);
            r.chain = si(v, q + 8);
            r.bone = si(v, q + 12);
            r.slot = si(v, q + 16);
            r.height = real(v, q + 20);
            r.radius = real(v, q + 24);
            r.floor = real(v, q + 28);
            ik_static(v, q + 32, r);
            r.first_frame = si(v, q + (tf1 ? 68 : 64));
            ik_timing(v, q + (tf1 ? 76 : 72), r);
            r.contact = real(v, q + (tf1 ? 96 : 88));
            r.drop = real(v, q + (tf1 ? 100 : 92));
            r.top = real(v, q + (tf1 ? 104 : 96));
            r.attachment = text(v, q, q + (tf1 ? 120 : 100));
            r.end_height = real(v, q + (tf1 ? 124 : 104));
            if (v.u32(q + (tf1 ? 72 : 68)))
                ik_stream(r, [&] { ik_raw_errors(v, relative(v, q, q + (tf1 ? 72 : 68)), r, frames); });
            else if (v.u32(q + 60))
                ik_stream(r, [&] { ik_studio_errors(v, relative(v, q, q + 60), r, frames); });
            out.push_back(std::move(r));
        }
        return out;
    }
    v.require(d.anim, 44);
    const unsigned count = v.u32(d.anim + 36);
    if (!count)
        return out;
    const U table = relative(v, d.anim, d.anim + 40);
    v.require(table, U(count) * 136);
    for (unsigned i = 0; i < count; ++i)
    {
        const U q = table + U(i) * 136;
        AnimationIkRule r;
        r.type = si(v, q + 4);
        r.chain = si(v, q + 8);
        r.bone = si(v, q + 12);
        r.slot = si(v, q + 16);
        r.height = real(v, q + 20);
        r.radius = real(v, q + 24);
        r.floor = real(v, q + 28);
        ik_static(v, q + 32, r);
        float scale[6];
        for (unsigned c = 0; c < 6; ++c)
            scale[c] = real(v, q + 60 + c * 4);
        const int interval = si(v, q + 84);
        r.first_frame = si(v, q + 92);
        ik_timing(v, q + 100, r);
        r.contact = real(v, q + 116);
        r.drop = real(v, q + 120);
        r.top = real(v, q + 124);
        r.attachment = text(v, q, q + 128);
        r.end_height = real(v, q + 132);
        if (v.u32(q + 96))
            ik_stream(r, [&] { ik_raw_errors(v, relative(v, q, q + 96), r, frames); });
        else if (interval > 0 && v.u32(q + 88))
            ik_stream(r, [&] { ik_r5_errors(v, q, relative(v, q, q + 88), unsigned(interval), scale, false, r, frames); });
        out.push_back(std::move(r));
    }
    return out;
}
std::vector<AnimationIkLock> animation_ik_locks(const AnimationClip &clip)
{
    const View v{clip.bytes};
    const U seq = clip.desc.seq;
    std::vector<AnimationIkLock> out;
    if (clip.desc.compact)
    {
        v.require(seq, 92);
        const unsigned count = v.u16(seq + 88);
        if (!count)
            return out;
        const U table = compact_relative(v, seq, seq + 90);
        v.require(table, U(count) * 12);
        for (unsigned i = 0; i < count; ++i)
        {
            const U at = table + U(i) * 12;
            out.push_back({v.u16(at), real(v, at + 4), real(v, at + 8), int(v.u16(at + 2))});
        }
        return out;
    }
    v.require(seq, 172);
    const unsigned count = v.u32(seq + 164);
    if (!count)
        return out;
    const bool studio = clip.desc.profile == 52 || clip.desc.profile == 53;
    const U stride = studio ? 32 : 16, table = relative(v, seq, seq + 168);
    v.require(table, U(count) * stride);
    for (unsigned i = 0; i < count; ++i)
    {
        const U at = table + U(i) * stride;
        out.push_back({v.u32(at), real(v, at + 4), real(v, at + 8), si(v, at + 12)});
    }
    return out;
}
float animation_ik_rule_weight(const AnimationIkRule &r, const AnimationInfo &info, double cycle, double *error_frame)
{
    // Source Studio_IKRuleWeight.
    if (r.end > 1 && cycle < r.start)
        cycle += 1;
    const double last = info.frames ? double(info.frames - 1) : 0;
    if (error_frame)
        *error_frame = std::max(0., last * (cycle - r.start));
    double value = 0;
    if (cycle < r.start)
    {
        if (error_frame)
            *error_frame = 0;
        return 0;
    }
    if (cycle < r.peak)
        value = r.peak > r.start ? (cycle - r.start) / (r.peak - r.start) : 1;
    else if (cycle < r.tail)
        return 1;
    else if (cycle < r.end)
        value = r.end > r.tail ? 1 - (cycle - r.tail) / (r.end - r.tail) : 0;
    else if (error_frame)
        *error_frame = std::max(0., last * (r.end - r.start));
    return float(3 * value * value - 2 * value * value * value);
}
const std::vector<PreviewBone> &animation_target_skeleton(const AnimationClip &clip)
{
    return clip.target;
}
std::vector<float> animation_target_weights(const AnimationClip &clip)
{
    std::vector<float> out(clip.target.size());
    for (std::size_t i = 0; i < out.size() && i < clip.remap.size(); ++i)
    {
        const auto source = clip.remap[i];
        out[i] = source >= 0 && std::size_t(source) < clip.weights.size() ? clip.weights[std::size_t(source)] : 0.f;
    }
    return out;
}
int animation_target_bone(const AnimationClip &clip, int source_bone)
{
    for (std::size_t i = 0; i < clip.remap.size(); ++i)
        if (clip.remap[i] == source_bone)
            return int(i);
    return -1;
}
AnimationPose animation_compose_pose(const AnimationClip &clip, AnimationPose pose)
{
    if (pose.local.size() != clip.target.size())
        bad("composed pose skeleton differs from clip target");
    return compose_world(clip, std::move(pose));
}
std::uint64_t animation_sequence_guid(const AnimationClip &clip)
{
    return clip.sequence_guid;
}
int animation_studio_sequence_index(const AnimationClip &clip)
{
    return clip.studio_sequence;
}
std::span<const std::uint8_t> animation_studio_source(const AnimationClip &clip)
{
    return clip.desc.profile == 52 || clip.desc.profile == 53 ? std::span<const std::uint8_t>(clip.bytes)
                                                               : std::span<const std::uint8_t>{};
}
std::shared_ptr<const AnimationClip> load_studio_sibling_animation(const AnimationClip &sibling, unsigned sequence,
                                                                   unsigned blend)
{
    if (sibling.desc.profile != 52 && sibling.desc.profile != 53)
        bad("studio sibling sequence requires an embedded IDST52/53 clip");
    auto clip = std::make_shared<AnimationClip>(sibling);
    const View v{clip->bytes};
    clip->desc = describe_studio(v, sequence, blend);
    clip->studio_sequence = int(sequence);
    if (clip->desc.info.bones != clip->skeleton.size())
        bad("studio sibling sequence and source skeleton counts differ");
    const U seq = clip->desc.seq, weights = relative(v, seq, seq + 156);
    v.require(weights, U(clip->skeleton.size()) * 4);
    clip->weights.clear();
    for (std::size_t i = 0; i < clip->skeleton.size(); ++i)
        clip->weights.push_back(std::clamp(real(v, weights + i * 4), 0.f, 1.f));
    (void)frame_pose(*clip, 0);
    (void)frame_pose(*clip, clip->desc.info.frames - 1);
    return clip;
}

// ---- simulation loading ----
namespace
{
AnimationSimulationSequence simulation_sequence(const AnimationClip &clip, std::vector<std::string> &warnings)
{
    AnimationSimulationSequence s;
    s.name = clip.desc.info.name;
    s.guid = clip.sequence_guid;
    s.studio_index = clip.studio_sequence;
    s.sequence_flags = clip.desc.info.sequence_flags;
    auto attempt = [&](const char *what, auto &&read) {
        try
        {
            read();
        }
        catch (const std::exception &e)
        {
            warnings.push_back(s.name + ": " + what + " unreadable: " + e.what());
        }
    };
    attempt("autolayers", [&] { s.autolayers = animation_autolayers(clip); });
    attempt("IK rules", [&] { s.ik_rules = animation_ik_rules(clip); });
    attempt("IK locks", [&] { s.ik_locks = animation_ik_locks(clip); });
    s.layer_targets.assign(s.autolayers.size(), -1);
    s.layer_blockers.assign(s.autolayers.size(), std::string{});
    return s;
}
std::map<std::string, int> simulation_target_names(const AnimationClip &clip)
{
    std::map<std::string, int> names;
    for (std::size_t i = 0; i < clip.target.size(); ++i)
        names.emplace(lower(clip.target[i].name), int(i));
    return names;
}
}
std::shared_ptr<const AnimationSimulation> load_animation_simulation(std::span<const Package> loaded,
                                                                     const AnimationClip &selected,
                                                                     const ModelPreview &rig, const AnimationClip *base)
{
    auto sim = std::make_shared<AnimationSimulation>();
    sim->sequences.push_back(simulation_sequence(selected, sim->warnings));
    if (base)
        sim->sequences.push_back(simulation_sequence(*base, sim->warnings));
    const bool studio = selected.desc.profile == 52 || selected.desc.profile == 53;
    // Layer clips are decoded against `rig` exactly like the selected clip, then bound to the selected clip's
    // target skeleton when that differs (explicit companion binding).
    bool rebind = rig.bones.size() != selected.target.size();
    for (std::size_t i = 0; !rebind && i < rig.bones.size(); ++i)
        rebind = lower(rig.bones[i].name) != lower(selected.target[i].name);
    ModelPreview target_model;
    if (rebind)
        target_model.bones = selected.target;
    std::shared_ptr<const LoadedGuidIndex> index;
    for (std::size_t slot = 0; slot < sim->sequences.size(); ++slot)
        for (std::size_t layer = 0; layer < sim->sequences[slot].autolayers.size(); ++layer)
        {
            const auto reference = sim->sequences[slot].autolayers[layer];
            try
            {
                if (studio ? reference.sequence_index < 0 : !reference.sequence_guid)
                    bad("autolayer references no sequence");
                int found = -1;
                for (std::size_t s = 0; s < sim->sequences.size() && found < 0; ++s)
                    if (studio ? sim->sequences[s].studio_index == reference.sequence_index
                               : sim->sequences[s].guid == reference.sequence_guid)
                        found = int(s);
                if (found < 0)
                {
                    std::vector<std::shared_ptr<const AnimationClip>> variants;
                    if (studio)
                    {
                        variants.push_back(load_studio_sibling_animation(selected, unsigned(reference.sequence_index)));
                        for (unsigned b = 1; b < variants[0]->desc.info.blends; ++b)
                            variants.push_back(
                                load_studio_sibling_animation(selected, unsigned(reference.sequence_index), b));
                    }
                    else
                    {
                        if (!index)
                            index = loaded_guid_index(loaded);
                        const auto refs = index->find(reference.sequence_guid);
                        const auto chosen = canonical_provider(loaded, refs);
                        if (chosen == SIZE_MAX)
                            bad("layer sequence " + hex64(reference.sequence_guid) + " is not loaded");
                        const auto &package = loaded[refs[chosen].first];
                        const auto &asset = package.assets[refs[chosen].second];
                        auto load = [&](unsigned b) {
                            auto clip = load_animation(loaded, package, asset, rig, b);
                            return rebind ? bind_animation_model(*clip, target_model) : clip;
                        };
                        variants.push_back(load(0));
                        for (unsigned b = 1; b < variants[0]->desc.info.blends; ++b)
                            variants.push_back(load(b));
                    }
                    if (variants[0]->target.size() != selected.target.size())
                        bad("layer sequence binds a different skeleton");
                    auto entry = simulation_sequence(*variants[0], sim->warnings);
                    entry.variants = std::move(variants);
                    found = int(sim->sequences.size());
                    sim->sequences.push_back(std::move(entry));
                }
                sim->sequences[slot].layer_targets[layer] = found;
            }
            catch (const std::exception &e)
            {
                sim->sequences[slot].layer_blockers[layer] = e.what();
            }
        }
    // IK chains: model/rig metadata (embedded IDST for studio clips, the source mdl_/arig asset for RPAK clips).
    const auto names = simulation_target_names(selected);
    try
    {
        ModelMetadata metadata;
        bool have = false;
        if (studio)
        {
            metadata = inspect_model_metadata(animation_studio_source(selected));
            have = true;
        }
        else
        {
            if (!index)
                index = loaded_guid_index(loaded);
            for (const auto guid : {rig.source_guid, selected.source_rig_guid})
            {
                if (have || !guid)
                    continue;
                const auto refs = index->find(guid);
                if (const auto chosen = canonical_provider(loaded, refs); chosen != SIZE_MAX)
                {
                    metadata = model_metadata(loaded[refs[chosen].first],
                                              loaded[refs[chosen].first].assets[refs[chosen].second]);
                    have = true;
                }
            }
            if (!have)
                sim->warnings.push_back("IK chains unavailable: the model/rig asset is not loaded");
        }
        for (const auto &chain : metadata.ik_chains)
        {
            AnimationIkChainBinding binding;
            binding.name = chain.name;
            binding.usable = chain.links.size() >= 3;
            for (unsigned k = 0; k < 3 && k < chain.links.size(); ++k)
            {
                const auto bone = chain.links[k].bone;
                if (bone < metadata.bones.size())
                    if (const auto it = names.find(lower(metadata.bones[bone].name)); it != names.end())
                        binding.bones[k] = it->second;
                binding.usable = binding.usable && binding.bones[k] >= 0;
            }
            if (!chain.links.empty())
                binding.knee = chain.links[0].knee;
            sim->chains.push_back(std::move(binding));
        }
    }
    catch (const std::exception &e)
    {
        sim->warnings.push_back(std::string("IK chains unreadable: ") + e.what());
    }
    for (const auto &attachment : rig.attachments)
    {
        if (attachment.bone >= rig.bones.size())
            continue;
        const auto it = names.find(lower(rig.bones[attachment.bone].name));
        if (it == names.end())
            continue;
        auto bound = attachment;
        bound.bone = std::uint32_t(it->second);
        sim->attachments.push_back(std::move(bound));
    }
    return sim;
}

// ---- autolayer accumulation ----
namespace
{
constexpr std::uint32_t al_post = 0x10, al_spline = 0x40, al_xfade = 0x80, al_noblend = 0x200, al_local = 0x1000,
                        al_skip = 0x2000, al_pose = 0x4000, al_realtime = 0x8000, sequence_local = 0x200;
std::array<float, 2> simulation_axes(const AnimationClip &clip, std::span<const float> parameters)
{
    const auto grid = animation_blend_grid(clip);
    std::array<float, 2> values{};
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        const auto &a = grid.axes[axis];
        values[axis] = a.parameter >= 0 && std::size_t(a.parameter) < parameters.size()
                           ? parameters[std::size_t(a.parameter)]
                           : std::clamp(0.f, std::min(a.start, a.end), std::max(a.start, a.end));
    }
    return values;
}
// Sequence pose at `cycle`: blended across its grid; additive clips are applied onto `onto` at `weight`.
AnimationPose simulation_sequence_pose(const AnimationSimulationSequence &s, std::span<const float> parameters,
                                       double cycle, const AnimationPose *onto, float weight)
{
    const auto &anchor = *s.variants.front();
    cycle = std::clamp(cycle, 0., 1.);
    if (s.variants.size() > 1)
        return sample_animation_grid(s.variants, simulation_axes(anchor, parameters), cycle, onto, weight);
    const double time = cycle * anchor.desc.info.duration;
    return anchor.desc.info.delta && onto ? sample_animation_additive(anchor, time, *onto, weight, false)
                                          : sample_animation(anchor, time, false);
}
// Source SlerpBones for a non-additive layer: per-bone sequence weight times layer weight.
void simulation_blend(AnimationPose &pose, const AnimationPose &layer, const std::vector<float> &bone_weights,
                      float weight)
{
    for (std::size_t i = 0; i < pose.local.size(); ++i)
    {
        const float w = weight * (i < bone_weights.size() ? bone_weights[i] : 0.f);
        if (w <= 0)
            continue;
        auto &a = pose.local[i];
        const auto &b = layer.local[i];
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            a.position[axis] += (b.position[axis] - a.position[axis]) * w;
            a.scale[axis] += (b.scale[axis] - a.scale[axis]) * w;
        }
        a.rotation = blend_quat(a.rotation, b.rotation, std::min(w, 1.f));
    }
}
struct SimulationContext
{
    const AnimationSimulation &sim;
    const AnimationClip &root; // composition clip (target skeleton for world composition)
    const AnimationSimulationFrame &frame;
    AnimationSimulationResult &result;
    std::vector<unsigned> stack;
};
void simulation_solve_lock(const AnimationClip &root, const AnimationIkChainBinding &chain, AnimationPose &pose,
                           const PreviewVec3 &target, const SimQ *foot);
void simulation_rules(SimulationContext &c, unsigned slot, const AnimationClip &anchor, double cycle, float weight)
{
    const auto &s = c.sim.sequences[slot];
    for (unsigned i = 0; i < s.ik_rules.size(); ++i)
    {
        const auto &rule = s.ik_rules[i];
        AnimationIkRuleState state;
        state.sequence = s.name;
        state.type = animation_ik_rule_type_name(rule.type);
        state.slot = rule.slot;
        state.attachment = rule.attachment;
        state.chain = rule.chain >= 0 && std::size_t(rule.chain) < c.sim.chains.size()
                          ? c.sim.chains[std::size_t(rule.chain)].name
                          : "chain " + std::to_string(rule.chain);
        state.note = rule.note;
        state.weight = animation_ik_rule_weight(rule, anchor.desc.info, cycle) * weight;
        state.active = state.weight > 0;
        c.result.state.rules.push_back(state);
        if (state.active)
            c.result.rules.push_back({&s, &anchor, i, state.weight, cycle, c.result.state.rules.size() - 1});
    }
}
void simulation_layers(SimulationContext &c, unsigned slot, AnimationPose *pose, double cycle, float weight,
                       bool local_pass, unsigned depth);
// Source AccumulatePose for one resolved layer sequence.
void simulation_accumulate(SimulationContext &c, unsigned slot, AnimationPose *pose, double cycle, float weight,
                           unsigned depth)
{
    const auto &s = c.sim.sequences[slot];
    const auto &anchor = *s.variants.front();
    c.stack.push_back(slot);
    // SolveSequenceLocks: chain end positions before this sequence is blended in.
    struct Locked
    {
        const AnimationIkLock *lock;
        PreviewVec3 position;
        SimQ local;
    };
    std::vector<Locked> locked;
    if (pose && !s.ik_locks.empty())
    {
        const auto before = animation_compose_pose(c.root, *pose);
        for (const auto &lock : s.ik_locks)
            if (lock.chain < c.sim.chains.size() && c.sim.chains[lock.chain].usable)
            {
                const auto foot = std::size_t(c.sim.chains[lock.chain].bones[2]);
                locked.push_back({&lock, sim_origin(before.world[foot]), before.local[foot].rotation});
            }
    }
    if (pose)
    {
        const bool local_layers = (s.sequence_flags & sequence_local) != 0;
        if (anchor.desc.info.delta)
        {
            *pose = simulation_sequence_pose(s, c.frame.pose_parameters, cycle, pose, weight);
            if (local_layers) // additive sequence: its local layers act on the layered result at the same weight
                simulation_layers(c, slot, pose, cycle, weight, true, depth);
        }
        else
        {
            auto own = simulation_sequence_pose(s, c.frame.pose_parameters, cycle, nullptr, 1);
            if (own.local.size() != pose->local.size())
                bad("layer sequence pose skeleton differs");
            if (local_layers) // AddLocalLayers onto the sequence's own pose at full weight
                simulation_layers(c, slot, &own, cycle, 1, true, depth);
            simulation_blend(*pose, own, animation_target_weights(anchor), weight);
        }
    }
    else if (s.sequence_flags & sequence_local)
        simulation_layers(c, slot, nullptr, cycle, weight, true, depth);
    simulation_rules(c, slot, anchor, cycle, weight);
    simulation_layers(c, slot, pose, cycle, weight, false, depth);
    if (pose && !locked.empty())
    {
        for (const auto &l : locked)
        {
            const auto &chain = c.sim.chains[l.lock->chain];
            auto now = animation_compose_pose(c.root, *pose);
            const auto foot = std::size_t(chain.bones[2]);
            const auto target = sim_lerp(sim_origin(now.world[foot]), l.position, std::clamp(l.lock->position, 0.f, 1.f));
            simulation_solve_lock(c.root, chain, now, target, nullptr);
            now.local[foot].rotation =
                blend_quat(now.local[foot].rotation, l.local, std::clamp(l.lock->rotation, 0.f, 1.f));
            *pose = std::move(now);
        }
    }
    c.stack.pop_back();
}
float simulation_pose_fraction(const AnimationClip &anchor, int pose, std::span<const float> parameters, bool &valid)
{
    valid = pose >= 0 && std::size_t(pose) < parameters.size();
    if (!valid)
        return 0;
    const auto &metadata = animation_pose_parameters(anchor);
    float value = parameters[std::size_t(pose)];
    if (std::size_t(pose) < metadata.size() && metadata[std::size_t(pose)].end != metadata[std::size_t(pose)].start)
        value = (value - metadata[std::size_t(pose)].start) /
                (metadata[std::size_t(pose)].end - metadata[std::size_t(pose)].start);
    return std::clamp(value, 0.f, 1.f);
}
// Source AddSequenceLayers (local_pass false) / AddLocalLayers (local_pass true).
void simulation_layers(SimulationContext &c, unsigned slot, AnimationPose *pose, double cycle, float weight,
                       bool local_pass, unsigned depth)
{
    const auto &s = c.sim.sequences[slot];
    for (std::size_t i = 0; i < s.autolayers.size(); ++i)
    {
        const auto &layer = s.autolayers[i];
        if (((layer.flags & al_local) != 0) != local_pass)
            continue;
        AnimationLayerState state;
        state.parent = s.name;
        state.depth = depth + 1;
        state.flags = layer.flags;
        const int target = i < s.layer_targets.size() ? s.layer_targets[i] : -1;
        state.name = target >= 0 ? c.sim.sequences[std::size_t(target)].name
                                 : (layer.sequence_guid ? hex64(layer.sequence_guid)
                                                        : "sequence " + std::to_string(layer.sequence_index));
        if (target < 0)
        {
            state.note = i < s.layer_blockers.size() ? s.layer_blockers[i] : std::string{};
            c.result.state.layers.push_back(state);
            continue;
        }
        if (layer.flags & al_skip)
        {
            state.note = "flag 0x2000 layer is not evaluated";
            c.result.state.layers.push_back(state);
            continue;
        }
        if (std::find(c.stack.begin(), c.stack.end(), unsigned(target)) != c.stack.end() ||
            c.sim.sequences[std::size_t(target)].variants.empty())
        {
            state.note = "recursive layer reference skipped";
            c.result.state.layers.push_back(state);
            continue;
        }
        const auto &child = c.sim.sequences[std::size_t(target)];
        const auto &child_anchor = *child.variants.front();
        double index = cycle;
        if (layer.flags & al_pose)
        {
            bool valid = false;
            // Pose indices address the model's pose parameter table, which the composition clip carries.
            index = simulation_pose_fraction(c.root, layer.pose, c.frame.pose_parameters, valid);
            if (!valid)
            {
                state.note = "pose parameter " + std::to_string(layer.pose) + " is not available";
                c.result.state.layers.push_back(state);
                continue;
            }
        }
        float layer_weight = weight;
        double layer_cycle = cycle;
        if (layer.start != layer.end)
        {
            if (index < layer.start || index >= layer.end)
            {
                state.note = "outside its window";
                c.result.state.layers.push_back(state);
                continue;
            }
            double scale = 1;
            if (index < layer.peak && layer.start != layer.peak)
                scale = (index - layer.start) / (layer.peak - layer.start);
            else if (index > layer.tail && layer.end != layer.tail)
                scale = (layer.end - index) / (layer.end - layer.tail);
            if (layer.flags & al_spline)
                scale = 3 * scale * scale - 2 * scale * scale * scale;
            if ((layer.flags & al_xfade) && index > layer.tail)
                layer_weight = float((scale * weight) / (1 - weight + scale * weight));
            else if (layer.flags & al_noblend)
                layer_weight = float(scale);
            else
                layer_weight = float(weight * scale);
            if (!(layer.flags & al_pose))
                layer_cycle = (cycle - layer.start) / (layer.end - layer.start);
        }
        if (layer.flags & al_realtime)
        {
            const double duration = child_anchor.desc.info.duration;
            layer_cycle = duration > 0 ? std::fmod(std::max(0., c.frame.seconds) / duration, 1.) : 0.;
        }
        layer_cycle = std::clamp(layer_cycle, 0., 1.);
        state.weight = layer_weight;
        state.cycle = float(layer_cycle);
        state.active = layer_weight > 0;
        if (layer.flags & al_post)
            state.note = "post layer";
        c.result.state.layers.push_back(state);
        if (layer_weight <= 0)
            continue;
        try
        {
            simulation_accumulate(c, unsigned(target), pose, layer_cycle, layer_weight, depth + 1);
        }
        catch (const std::exception &e)
        {
            while (!c.stack.empty() && c.stack.back() != slot)
                c.stack.pop_back();
            c.result.state.warnings.push_back(child.name + ": " + e.what());
        }
    }
}

// ---- IK solving (Source Studio_SolveIK, 2 bones + foot alignment) ----
void simulation_rotate_bone(const AnimationClip &root, AnimationPose &pose, std::size_t bone, const SimQ &delta)
{
    const auto parent = root.target[bone].parent;
    const SimQ p = parent >= 0 ? sim_matrix_rotation(pose.world[std::size_t(parent)]) : SimQ{0, 0, 0, 1};
    pose.local[bone].rotation =
        sim_unit(quat_product(quat_product(quat_product(sim_conjugate(p), delta), p), pose.local[bone].rotation));
    pose = animation_compose_pose(root, std::move(pose));
}
void simulation_solve_lock(const AnimationClip &root, const AnimationIkChainBinding &chain, AnimationPose &pose,
                           const PreviewVec3 &target, const SimQ *foot_rotation)
{
    const auto thigh = std::size_t(chain.bones[0]), knee = std::size_t(chain.bones[1]),
               foot = std::size_t(chain.bones[2]);
    const auto a = sim_origin(pose.world[thigh]), b = sim_origin(pose.world[knee]), f = sim_origin(pose.world[foot]);
    const float l1 = sim_length(sim_sub(b, a)), l2 = sim_length(sim_sub(f, b));
    auto direction = sim_sub(target, a);
    const float distance = sim_length(direction);
    if (l1 > 1e-6f && l2 > 1e-6f && distance > 1e-6f)
    {
        // Studio_SolveIK reach limits: never fully straight, never folded through the thigh.
        const float longest = (l1 + l2) * 0.9998f,
                    shortest = std::min(longest, std::max(std::fabs(l1 - l2) * 1.15f, std::min(l1, l2) * 0.15f));
        const float d = std::clamp(distance, shortest, longest);
        const auto u = sim_scale(direction, 1 / distance);
        const auto goal = sim_add(a, sim_scale(u, d));
        PreviewVec3 pole = sim_dot(chain.knee, chain.knee) > 0
                               ? sim_rotate(sim_matrix_rotation(pose.world[thigh]), chain.knee)
                               : sim_sub(b, a);
        pole = sim_sub(pole, sim_scale(u, sim_dot(pole, u)));
        if (sim_length(pole) < 1e-6f)
        {
            pole = sim_sub(sim_sub(b, a), sim_scale(u, sim_dot(sim_sub(b, a), u)));
            if (sim_length(pole) < 1e-6f)
            {
                pole = sim_cross(u, {0, 0, 1});
                if (sim_length(pole) < 1e-6f)
                    pole = sim_cross(u, {1, 0, 0});
            }
        }
        pole = sim_scale(pole, 1 / sim_length(pole));
        const float along = (l1 * l1 - l2 * l2 + d * d) / (2 * d), height = std::sqrt(std::max(0.f, l1 * l1 - along * along));
        const auto knee_goal = sim_add(a, sim_add(sim_scale(u, along), sim_scale(pole, height)));
        simulation_rotate_bone(root, pose, thigh, sim_arc(sim_sub(b, a), sim_sub(knee_goal, a)));
        const auto b2 = sim_origin(pose.world[knee]), f2 = sim_origin(pose.world[foot]);
        simulation_rotate_bone(root, pose, knee, sim_arc(sim_sub(f2, b2), sim_sub(goal, b2)));
    }
    if (foot_rotation)
        simulation_rotate_bone(root, pose, foot,
                               sim_unit(quat_product(*foot_rotation, sim_conjugate(sim_matrix_rotation(pose.world[foot])))));
}
}
void apply_animation_autolayers(const AnimationSimulation &sim, unsigned slot, const AnimationClip &anchor,
                                AnimationPose *pose, const AnimationSimulationFrame &frame,
                                AnimationSimulationResult &result)
{
    if (slot >= sim.sequences.size())
        bad("simulation sequence slot outside simulation");
    if (pose && pose->local.size() != anchor.target.size())
        bad("simulated pose skeleton differs from anchor");
    SimulationContext c{sim, anchor, frame, result, {slot}};
    const auto &s = sim.sequences[slot];
    if (s.sequence_flags & sequence_local)
        simulation_layers(c, slot, pose, frame.cycle, frame.weight, true, 0);
    simulation_rules(c, slot, anchor, frame.cycle, frame.weight);
    simulation_layers(c, slot, pose, frame.cycle, frame.weight, false, 0);
}
AnimationPose solve_animation_ik(const AnimationSimulation &sim, const AnimationClip &anchor, AnimationPose pose,
                                 AnimationSimulationResult &result, const AnimationClip *timeline, double seconds)
{
    if (result.rules.empty())
        return pose;
    pose = animation_compose_pose(anchor, std::move(pose));
    // Entity frame: the preview re-applies stored root movement to the root bone, so entity-relative targets
    // (world/ground/attachment) follow that same movement (apply_origin: translation plus yaw).
    SimFrame entity;
    if (timeline && !timeline->desc.info.delta)
    {
        const auto origin = sample_animation_origin(*timeline, std::max(0., seconds), false);
        if (origin.present)
        {
            const float angle = origin.yaw_degrees * float(std::numbers::pi) / 360;
            entity = {origin.position, {0, 0, std::sin(angle), std::cos(angle)}};
        }
    }
    struct Goal
    {
        PreviewVec3 position{};
        SimQ rotation{0, 0, 0, 1};
        float weight = 0;
        bool started = false;
        std::vector<std::size_t> states;
    };
    std::vector<Goal> goals(sim.chains.size());
    auto note = [&](const AnimationActiveIkRule &active, std::string text) {
        if (active.state < result.state.rules.size())
            result.state.rules[active.state].note = std::move(text);
    };
    for (const auto &active : result.rules)
    {
        if (!active.sequence || active.rule >= active.sequence->ik_rules.size() || !active.clip)
            continue;
        const auto &rule = active.sequence->ik_rules[active.rule];
        if (rule.chain < 0 || std::size_t(rule.chain) >= sim.chains.size())
        {
            note(active, "IK chain " + std::to_string(rule.chain) + " is not in the model");
            continue;
        }
        const auto &chain = sim.chains[std::size_t(rule.chain)];
        if (!chain.usable)
        {
            note(active, "IK chain " + chain.name + " does not map onto the previewed skeleton");
            continue;
        }
        auto &goal = goals[std::size_t(rule.chain)];
        const auto foot = std::size_t(chain.bones[2]);
        const auto current = sim_frame(pose.world[foot]);
        if (!goal.started)
        {
            goal.position = current.position;
            goal.rotation = current.rotation;
            goal.started = true;
        }
        const float w = std::clamp(active.weight, 0.f, 1.f);
        if (rule.type == animation_ik_release || rule.type == animation_ik_unlatch)
        {
            // No latched game state: release returns the chain toward its animated pose.
            goal.position = sim_lerp(goal.position, current.position, w);
            goal.rotation = blend_quat(goal.rotation, current.rotation, w);
            goal.weight *= 1 - w;
            goal.states.push_back(active.state);
            continue;
        }
        // Rule target relative to its reference frame at the rule's cycle.
        double error_frame = 0;
        (void)animation_ik_rule_weight(rule, active.clip->desc.info, active.cycle, &error_frame);
        bool oriented = true;
        SimFrame local{rule.position, sim_unit(rule.rotation, &oriented)};
        if (!rule.error.empty())
        {
            const double f = std::clamp(error_frame, 0., double(rule.error.size() - 1));
            const auto i = std::size_t(f), j = std::min(i + 1, rule.error.size() - 1);
            const float t = float(f - double(i));
            local.position = sim_lerp(rule.error[i].position, rule.error[j].position, t);
            oriented = rule.error_rotation;
            if (oriented)
                local.rotation = blend_quat(rule.error[i].rotation, rule.error[j].rotation, t);
        }
        SimFrame reference = entity;
        if (rule.type == animation_ik_self)
        {
            const int bone = rule.bone >= 0 ? animation_target_bone(*active.clip, rule.bone) : -1;
            if (bone < 0 || std::size_t(bone) >= pose.world.size())
            {
                note(active, "rule bone is not in the previewed skeleton");
                continue;
            }
            reference = sim_frame(pose.world[std::size_t(bone)]);
        }
        else if (rule.type == animation_ik_attachment)
        {
            const PreviewAttachment *found = nullptr;
            for (const auto &a : sim.attachments)
                if (lower(a.name) == lower(rule.attachment))
                    found = &a;
            if (!found || found->bone >= pose.world.size())
            {
                note(active, "attachment target '" + rule.attachment + "' belongs to another entity");
                continue;
            }
            reference = sim_frame(product(pose.world[found->bone], found->local));
        }
        else if (rule.type != animation_ik_world && rule.type != animation_ik_ground)
        {
            note(active, "unknown IK rule type " + std::to_string(rule.type));
            continue;
        }
        else if (rule.type == animation_ik_ground && rule.note.empty())
            note(active, "ground trace unavailable: stored footplant target on flat ground");
        const auto world = sim_concat(reference, local);
        goal.position = sim_lerp(goal.position, world.position, w);
        if (oriented)
            goal.rotation = blend_quat(goal.rotation, world.rotation, w);
        goal.weight = goal.weight * (1 - w) + w;
        goal.states.push_back(active.state);
    }
    for (std::size_t chain = 0; chain < goals.size(); ++chain)
    {
        const auto &goal = goals[chain];
        if (!goal.started || goal.weight <= 0)
            continue;
        simulation_solve_lock(anchor, sim.chains[chain], pose, goal.position, &goal.rotation);
        for (const auto state : goal.states)
            if (state < result.state.rules.size())
                result.state.rules[state].applied = true;
    }
    return pose;
}
}
