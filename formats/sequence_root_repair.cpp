#include "formats/sequence_root_repair.hpp"
#include "formats/material.hpp"
#include "formats/sequence.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace rsr
{
namespace
{
using U = std::uint64_t;
using Quat = std::array<float, 4>;
[[noreturn]] void bad(const std::string &why)
{
    throw Error("Sequence root rotation: " + why);
}
// S3 RSEQ (ASEQ version 7) fields, as read by formats/sequence.cpp.
constexpr unsigned sequence_version = 7;
constexpr U sequence_name_offset = 4, sequence_flags = 12, blend_count = 56, blend_table = 60, bone_weights = 156;
constexpr U animation_flags = 12, animation_frames = 16, animation_data = 32, section_table = 44, section_frames = 48;
constexpr unsigned flag_delta = 4, flag_bone_data = 0x20000, flag_datapoint = 0x200000;
constexpr unsigned channel_position = 1, channel_rotation = 2, channel_any = 7;
constexpr unsigned animated_position = 4; // of the 3 bits above a record's 13-bit size
constexpr unsigned record_size_mask = 0x1fff;
constexpr U packed_quaternion = 8;
constexpr float quaternion_step = 1048576.5f; // 3 x 21 bits, offset 0x100000

U target_of(View v, U base, U field)
{
    const auto offset = static_cast<std::int32_t>(v.u32(field));
    const auto at = static_cast<std::int64_t>(base) + offset;
    if (at < 0 || U(at) >= v.size())
        bad("an offset points outside the sequence");
    return U(at);
}
void put(Bytes &b, U at, U value, unsigned bytes)
{
    if (at > b.size() || bytes > b.size() - at)
        bad("a field lies outside the sequence");
    for (unsigned i = 0; i < bytes; ++i)
        b[std::size_t(at + i)] = std::uint8_t(value >> (8 * i));
}
void put_offset(Bytes &b, U field, U base, U target)
{
    const auto offset = static_cast<std::int64_t>(target) - static_cast<std::int64_t>(base);
    if (offset > std::numeric_limits<std::int32_t>::max() || offset < std::numeric_limits<std::int32_t>::min())
        bad("the sequence is too large for its offsets");
    put(b, field, std::uint32_t(std::int32_t(offset)), 4);
}
unsigned channels(View v, U block, unsigned bone)
{
    return (v.u8(block + bone / 2) >> (4 * (bone & 1))) & 15;
}
struct Section
{
    U field{}, block{}; // the offset that points at the block, and the block
};
struct Animation
{
    U at{};
    unsigned blend{}, flags{};
    std::vector<Section> sections;
};
// Animations of the blend grid that store bone data, each once.
std::vector<Animation> animations(View v)
{
    std::vector<Animation> out;
    const U count = v.u32(blend_count);
    if (!count)
        return out;
    const U table = target_of(v, 0, blend_table);
    v.require(table, count * 4);
    std::set<U> seen;
    for (U i = 0; i < count; ++i)
    {
        if (!v.u32(table + i * 4))
            continue;
        Animation a;
        a.at = target_of(v, 0, table + i * 4);
        a.blend = unsigned(i);
        a.flags = v.u32(a.at + animation_flags);
        if (!seen.insert(a.at).second || !(a.flags & flag_bone_data))
            continue;
        const U frames = v.u32(a.at + animation_frames), per_section = v.u32(a.at + section_frames);
        if (!frames)
            bad("an animation has no frames");
        if (per_section)
        {
            const U sections = (frames - 1) / per_section + (a.flags & flag_datapoint ? 1 : 2);
            const U at = target_of(v, a.at, a.at + section_table);
            v.require(at, sections * 4);
            for (U s = 0; s < sections; ++s)
                a.sections.push_back({at + s * 4, target_of(v, a.at, at + s * 4)});
        }
        else
            a.sections.push_back({a.at + animation_data, target_of(v, a.at, a.at + animation_data)});
        out.push_back(std::move(a));
    }
    return out;
}
float bone_weight(View v, unsigned bone)
{
    const auto bits = v.u32(target_of(v, 0, bone_weights) + U(bone) * 4);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
float turn(const Quat &a, const Quat &b)
{
    float dot = 0;
    for (unsigned i = 0; i < 4; ++i)
        dot += a[i] * b[i];
    return 2 * std::acos(std::min(1.f, std::abs(dot)));
}
// The stored form rounds each component by up to half a step, for 2 rotations; the angle is twice the half-angle error,
// and acos near 1 keeps only the root of the float precision.
float same_turn()
{
    return 2 * std::sqrt(2 * std::numeric_limits<float>::epsilon() * 4) + 4 / quaternion_step;
}
PreviewVec3 rotate(const Quat &q, const PreviewVec3 &p)
{
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float tx = 2 * (y * p[2] - z * p[1]), ty = 2 * (z * p[0] - x * p[2]), tz = 2 * (x * p[1] - y * p[0]);
    return {p[0] + w * tx + y * tz - z * ty, p[1] + w * ty + z * tx - x * tz, p[2] + w * tz + x * ty - y * tx};
}
float distance(const PreviewVec3 &a, const PreviewVec3 &b)
{
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
// One animation of one sequence: its root rotation when it stores one, and where the body starts under the root.
struct Sample
{
    std::size_t clip{};
    bool keyed{}, datapoint{};
    Quat rotation{};
    PreviewVec3 body{};
};
struct Evidence
{
    Quat rotation{};
    PreviewVec3 stored{}, turned{};
    float spread{};
};
enum class Fit
{
    Lost,
    Unclear,
    Authored
};
// What the animations that key the root agree on; nothing when they do not, or when rest and the turned root cannot be
// told apart by where the body is.
std::optional<Evidence> evidence(const std::vector<Sample> &samples, const Quat &rest)
{
    std::vector<const Sample *> keyed;
    for (const auto &s : samples)
        if (s.keyed)
            keyed.push_back(&s);
    std::size_t most = 0;
    const Sample *shared = nullptr;
    for (const auto *s : keyed)
    {
        const auto agree = std::size_t(std::count_if(keyed.begin(), keyed.end(), [&](const Sample *o) {
            return turn(s->rotation, o->rotation) <= same_turn();
        }));
        if (agree > most)
            most = agree, shared = s;
        if (most * 2 > keyed.size())
            break; // no other rotation can be shared by more
    }
    if (!shared || most * 2 <= keyed.size() || turn(shared->rotation, rest) <= same_turn())
        return {};
    Evidence out;
    out.rotation = shared->rotation;
    std::vector<PreviewVec3> bodies;
    for (const auto *s : keyed)
        if (turn(s->rotation, shared->rotation) <= same_turn())
            bodies.push_back(s->body);
    for (const auto &b : bodies)
        for (unsigned i = 0; i < 3; ++i)
            out.stored[i] += b[i] / float(bodies.size());
    float squares = 0;
    for (const auto &b : bodies)
        squares += std::pow(distance(b, out.stored), 2.f);
    out.spread = std::sqrt(squares / float(bodies.size()));
    // Seen from rest, a body authored without the channel would start at the turned place.
    Quat inverse{-rest[0], -rest[1], -rest[2], rest[3]};
    out.turned = rotate(inverse, rotate(out.rotation, out.stored));
    if (distance(out.stored, out.turned) <= out.spread)
        return {};
    return out;
}
Fit fit(const Evidence &e, const PreviewVec3 &body)
{
    const float margin = distance(body, e.turned) - distance(body, e.stored);
    return margin > e.spread ? Fit::Lost : margin < -e.spread ? Fit::Authored : Fit::Unclear;
}
struct Loaded
{
    U guid{};
    std::string name;
    Bytes bytes;
    std::vector<Animation> animations;
};
std::shared_ptr<const SequenceRootReport> read_report(std::span<const Package> packages, const LoadedGuidIndex &index,
                                                      std::size_t package, const Asset &asset)
{
    auto report = std::make_shared<SequenceRootReport>();
    const auto rig = preview_rig(packages[package], asset);
    report->bones = unsigned(rig.bones.size());
    // Bones follow their parents, so sizes add up from the end.
    std::vector<std::size_t> size(rig.bones.size(), 1);
    for (std::size_t i = rig.bones.size(); i-- > 0;)
        if (const auto parent = rig.bones[i].parent; parent >= 0 && std::size_t(parent) < i)
            size[std::size_t(parent)] += size[i];
    std::optional<std::size_t> root, body;
    for (std::size_t i = 0; i < rig.bones.size(); ++i)
        if (rig.bones[i].parent < 0 && (!root || size[i] > size[*root]))
            root = i;
    for (std::size_t i = 0; root && i < rig.bones.size(); ++i)
        if (rig.bones[i].parent == int(*root) && (!body || size[i] > size[*body]))
            body = i;
    if (!body)
        return report;
    report->root = unsigned(*root);

    const auto guids = model_animation_guids(packages, packages[package], asset);
    std::vector<Loaded> clips(guids.size());
    rsr::map::map_parallel_for(guids.size(), {}, [&](std::size_t i) {
        const auto refs = index.find(guids[i]);
        const auto chosen = canonical_provider(packages, refs);
        if (chosen == SIZE_MAX)
            return;
        const auto &owner = packages[refs[chosen].first];
        const auto &sequence = owner.assets[refs[chosen].second];
        if (sequence.type != "aseq" || sequence.version != sequence_version)
            return;
        try
        {
            SequenceExportContext context;
            context.bone_count = report->bones;
            auto exported = export_sequence(owner, sequence, context);
            if (exported.files.empty())
                return;
            Loaded clip{guids[i], sequence.name, std::move(exported.files.front().bytes), {}};
            const View v{clip.bytes};
            // An additive sequence stores differences, and one that does not weigh the root leaves it to another.
            if ((v.u32(sequence_flags) & flag_delta) || !(bone_weight(v, report->root) > 0))
                return;
            clip.animations = animations(v);
            std::erase_if(clip.animations, [](const Animation &a) { return (a.flags & flag_delta) != 0; });
            clips[i] = std::move(clip);
        }
        catch (const std::exception &)
        {
            // Not readable: it gives no evidence and is not changed. The writer reports it when the map packs it.
        }
    });
    struct Job
    {
        std::size_t clip{};
        const Animation *animation{};
        bool keyed{};
    };
    std::vector<Job> jobs;
    bool missing = false;
    for (std::size_t i = 0; i < clips.size(); ++i)
        for (const auto &a : clips[i].animations)
        {
            const View v{clips[i].bytes};
            const auto stored = std::count_if(a.sections.begin(), a.sections.end(), [&](const Section &s) {
                return (channels(v, s.block, report->root) & channel_rotation) != 0;
            });
            if (stored && std::size_t(stored) != a.sections.size())
                continue; // stored where the root moves, so the rest was left out on purpose
            missing |= !stored;
            jobs.push_back({i, &a, stored != 0});
        }
    if (!missing)
        return report;
    std::vector<std::optional<Sample>> read(jobs.size());
    rsr::map::map_parallel_for(jobs.size(), {}, [&](std::size_t i) {
        const auto &job = jobs[i];
        try
        {
            const auto clip = load_animation(clips[job.clip].bytes, rig, job.animation->blend);
            const auto pose = sample_animation(*clip, 0);
            read[i] = Sample{job.clip, job.keyed, (job.animation->flags & flag_datapoint) != 0,
                             pose.local.at(*root).rotation, pose.local.at(*body).position};
        }
        catch (const std::exception &)
        {
            // As above.
        }
    });
    std::vector<Sample> samples;
    for (auto &s : read)
        if (s)
            samples.push_back(std::move(*s));
    const auto known = evidence(samples, rig.bones[*root].rotation);
    if (!known)
        return report;
    report->rotation = known->rotation;
    struct Verdict
    {
        bool lost{}, unclear{}, authored{}, datapoint{};
    };
    std::map<std::size_t, Verdict> verdicts;
    for (const auto &s : samples)
        if (!s.keyed)
        {
            auto &verdict = verdicts[s.clip];
            const auto now = fit(*known, s.body);
            (now == Fit::Lost ? verdict.lost : now == Fit::Unclear ? verdict.unclear : verdict.authored) = true;
            verdict.datapoint |= s.datapoint;
        }
    for (const auto &[clip, verdict] : verdicts)
    {
        if (!verdict.lost && !verdict.unclear)
            continue;
        SequenceRootClip row{clips[clip].guid, clips[clip].name, false, {}};
        if (verdict.unclear || verdict.authored)
            row.note = "its pose fits with and without the rotation";
        else if (verdict.datapoint)
            row.note = "its poses are stored in a form the rotation cannot be added to";
        else
            row.lost = true;
        report->clips.push_back(std::move(row));
    }
    return report;
}
// A block with the constant rotation added to one bone.
Bytes with_rotation(View v, U block, unsigned bones, unsigned root, const Quat &rotation)
{
    const U flags = (((U(4) * bones + 7) / 8) + 1) & ~U(1);
    U at = block + flags, insert = 0, record = 0;
    for (unsigned bone = 0; bone < bones; ++bone)
    {
        const auto stored = channels(v, block, bone);
        if (bone == root)
            record = at;
        if (stored & channel_any)
        {
            const U size = v.u16(at) & record_size_mask;
            if (size < 2)
                bad("a bone record has no size");
            v.require(at, size);
            at += size;
        }
    }
    const auto source = v.slice(block, at - block).bytes;
    Bytes out(source.begin(), source.end());
    record -= block;
    U packed = 0;
    for (unsigned i = 0; i < 3; ++i)
        packed |= U(std::clamp<long>(std::lround(rotation[i] * quaternion_step) + 0x100000, 0, 0x1fffff)) << (i * 21);
    if (rotation[3] < 0)
        packed |= U(1) << 63;
    Bytes added;
    const auto append = [&](U value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            added.push_back(std::uint8_t(value >> (8 * i)));
    };
    const auto stored = channels(v, block, root);
    if (stored & channel_any)
    {
        // Channels of a record are in the order position, rotation, scale. An animated position keeps its values after
        // the fields, so they move with everything else behind the rotation.
        const auto head = View{out}.u16(record);
        const bool moving = (stored & channel_position) && ((head >> 13) & animated_position);
        if (U(head & record_size_mask) + packed_quaternion > record_size_mask)
            bad("the root record has no room for the rotation");
        put(out, record, head + packed_quaternion, 2);
        insert = record + 2 + (stored & channel_position ? (moving ? 8 : 6) : 0);
        if (moving)
        {
            const auto values = View{out}.u16(record + 6);
            if (U(values & record_size_mask) + packed_quaternion > record_size_mask)
                bad("the root record has no room for the rotation");
            put(out, record + 6, values + packed_quaternion, 2);
        }
    }
    else
    {
        insert = record;
        append(2 + packed_quaternion, 2);
    }
    append(packed, packed_quaternion);
    out[root / 2] |= std::uint8_t(channel_rotation << (4 * (root & 1)));
    out.insert(out.begin() + std::ptrdiff_t(insert), added.begin(), added.end());
    return out;
}
} // namespace

std::shared_ptr<const SequenceRootReport> check_sequence_roots(std::span<const Package> packages, std::size_t package,
                                                               const Asset &rig)
{
    struct Entry
    {
        std::weak_ptr<const LoadedGuidIndex> index;
        std::map<std::pair<std::size_t, U>, std::shared_ptr<const SequenceRootReport>> rigs;
    };
    static std::mutex mutex;
    static std::vector<Entry> kept;
    const auto index = loaded_guid_index(packages);
    const std::pair key{package, rig.guid};
    {
        std::lock_guard lock(mutex);
        std::erase_if(kept, [](const Entry &e) { return e.index.expired(); });
        for (const auto &e : kept)
            if (e.index.lock() == index)
                if (const auto found = e.rigs.find(key); found != e.rigs.end())
                    return found->second;
    }
    auto report = read_report(packages, *index, package, rig);
    std::lock_guard lock(mutex);
    auto entry = std::find_if(kept.begin(), kept.end(), [&](const Entry &e) { return e.index.lock() == index; });
    if (entry == kept.end())
        entry = kept.insert(kept.end(), Entry{index, {}});
    return entry->rigs.emplace(key, std::move(report)).first->second;
}
bool model_lost_sequence_root(std::span<const Package> packages, std::size_t package, const Asset &model)
{
    const auto index = loaded_guid_index(packages);
    for (const auto guid : model.dependencies)
    {
        const auto refs = index->find(guid);
        const auto chosen = canonical_provider(packages, refs);
        if (chosen == SIZE_MAX)
            continue;
        const auto &asset = packages[refs[chosen].first].assets[refs[chosen].second];
        if (asset.type != "arig")
            continue;
        const auto report = check_sequence_roots(packages, refs[chosen].first, asset);
        if (std::any_of(report->clips.begin(), report->clips.end(), [](const auto &c) { return c.lost; }))
            return true;
    }
    return false;
}
Bytes repair_sequence_root(std::span<const std::uint8_t> rseq, unsigned bones, unsigned root, const Quat &rotation,
                           std::string_view label)
{
    if (root >= bones)
        bad("the root is not a bone of the rig");
    const View v{rseq};
    Bytes out(rseq.begin(), rseq.end());
    std::map<U, U> moved;
    for (const auto &a : animations(v))
    {
        if (a.flags & (flag_delta | flag_datapoint))
            continue;
        for (const auto &s : a.sections)
        {
            if (channels(v, s.block, root) & channel_rotation)
                continue;
            auto place = moved.find(s.block);
            if (place == moved.end())
            {
                const auto block = with_rotation(v, s.block, bones, root, rotation);
                out.resize((out.size() + 3) & ~std::size_t(3));
                place = moved.emplace(s.block, out.size()).first;
                out.insert(out.end(), block.begin(), block.end());
            }
            put_offset(out, s.field, a.at, place->second);
        }
    }
    if (!label.empty())
    {
        put_offset(out, sequence_name_offset, 0, out.size());
        out.insert(out.end(), label.begin(), label.end());
        out.push_back(0);
    }
    return out;
}
void test_sequence_root_repair()
{
    const auto check = [](bool ok, const char *what) {
        if (!ok)
            bad(std::string("self-test: ") + what);
    };
    const Quat rest{0, 0, 0, 1}, upright{.5f, .5f, .5f, .5f};
    // The rule: bodies stored under a turned root, one that lost it, one posed for the rest root, one in between.
    {
        std::vector<Sample> samples;
        for (const float x : {38.f, 40.f, 42.f})
            samples.push_back({0, true, false, upright, {0, x, 0}});
        const auto known = evidence(samples, rest);
        check(known && turn(known->rotation, upright) <= same_turn(), "the shared rotation is not found");
        check(fit(*known, {0, 39, 0}) == Fit::Lost, "a lost rotation is not seen");
        check(fit(*known, rotate(upright, {0, 39, 0})) == Fit::Authored, "a pose made for the rest root is changed");
        check(fit(*known, {}) == Fit::Unclear, "a pose that fits both is called lost");
        check(!evidence(samples, upright), "a rig whose rest is the shared rotation needs nothing");
        samples.push_back({0, true, false, rest, {}});
        samples.push_back({0, true, false, {1, 0, 0, 0}, {}});
        samples.push_back({0, true, false, {0, 1, 0, 0}, {}});
        check(!evidence(samples, rest), "a rotation without a majority is used");
    }
    // The writer: 2 bones, 5 frames in sections of 2. The root holds nothing, a constant or an animated position.
    const auto sequence = [](unsigned root_channels, bool moving) {
        Bytes b(208);
        const auto text = [&](std::string_view s) {
            const auto at = b.size();
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
            b.resize((b.size() + 3) & ~std::size_t(3));
            return at;
        };
        put(b, 4, text("label"), 4);
        put(b, 8, text(""), 4);
        put(b, 56, 1, 4);
        put(b, 68, 1, 4);
        put(b, 72, 1, 4);
        const auto weights = b.size();
        b.resize(weights + 8);
        put(b, weights, 0x3f800000, 4);
        put(b, weights + 4, 0x3f800000, 4);
        put(b, 156, weights, 4);
        put(b, 184, weights + 8, 4);
        const auto table = b.size();
        b.resize(table + 4);
        put(b, 60, table, 4);
        const auto at = b.size();
        put(b, table, at, 4);
        b.resize(at + 52);
        put_offset(b, at + 4, at, text("clip"));
        put(b, at + 8, 0x41f00000, 4);
        put(b, at + 12, flag_bone_data, 4);
        put(b, at + 16, 5, 4);
        put(b, at + 48, 2, 4);
        const auto sections = b.size();
        b.resize(sections + 16);
        put_offset(b, at + 44, at, sections);
        for (unsigned s = 0; s < 4; ++s)
        {
            const auto block = b.size();
            put_offset(b, sections + s * 4, at, block);
            const auto word = [&](unsigned value) {
                b.push_back(std::uint8_t(value));
                b.push_back(std::uint8_t(value >> 8));
            };
            b.push_back(std::uint8_t(root_channels | channel_position << 4));
            b.push_back(0);
            if (root_channels && !moving)
                for (const unsigned value : {8u, 0x4000u, 0u, 0u}) // half floats: 2 0 0
                    word(value);
            else if (root_channels)
            {
                word(18 | animated_position << 13);
                word(0), word(0x3f80);          // scale 1
                word(4 | 4 << 13), word(0);     // x has values, 4 bytes on
                word(1 | 3 << 8), word(7);      // 3 frames: base 7, deltas 0 0
                word(0), word(0);
            }
            for (const unsigned value : {8u, 0u, 0x4400u, 0u}) // half floats: 0 4 0
                word(value);
        }
        return b;
    };
    ModelPreview rig;
    rig.bones.resize(2);
    rig.bones[0].name = "root", rig.bones[0].parent = -1;
    rig.bones[1].name = "body", rig.bones[1].parent = 0;
    for (auto &bone : rig.bones)
    {
        bone.rotation = rest;
        bone.scale = {1, 1, 1};
    }
    const std::string label = "animseq/test/clip.rseq";
    for (const auto &[stored, moving] :
         {std::pair{0u, false}, std::pair{unsigned(channel_position), false}, std::pair{unsigned(channel_position), true}})
    {
        const auto source = sequence(stored, moving);
        const auto fixed = repair_sequence_root(source, 2, 0, upright, label);
        const auto before = load_animation(source, rig), after = load_animation(fixed, rig);
        check(View{fixed}.cstring(View{fixed}.u32(sequence_name_offset)) == label, "the label is not replaced");
        for (unsigned frame = 0; frame < 5; ++frame)
        {
            const auto a = sample_animation(*before, frame / 30.0, false), b = sample_animation(*after, frame / 30.0, false);
            check(turn(b.local[0].rotation, upright) <= same_turn(), "the root is not turned in every section");
            for (unsigned bone = 0; bone < 2; ++bone)
                check(distance(a.local[bone].position, b.local[bone].position) == 0, "a stored position changes");
            check(turn(a.local[1].rotation, b.local[1].rotation) <= same_turn(), "another bone turns");
        }
        const auto again = repair_sequence_root(fixed, 2, 0, rest, {});
        check(again == fixed, "a stored rotation is replaced");
    }
}
}
