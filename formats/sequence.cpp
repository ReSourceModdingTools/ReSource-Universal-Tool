#include "formats/sequence.hpp"
#include "foundation/package_cache.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <set>
#include <sstream>
#include <map>

// Original serializer from declarative ReSource catalogs006/008/016/017/046.
// Binary-format research credit: r-ex/rexx and rika. No existing exporter or
// decoder implementation is incorporated. Animation bytes are preserved;
// the visitor proves reachable byte spans rather than decoding motion.
namespace rsr
{
namespace
{
using U = std::uint64_t;
U relative(View v, U base, U field)
{
    const auto encoded = v.u32(field);
    const auto value = static_cast<std::int64_t>(static_cast<std::int32_t>(encoded));
    if (value < 0 && static_cast<U>(-value) > base)
        throw Error("RSEQ relative pointer precedes Studio buffer");
    const auto result = value < 0 ? base - static_cast<U>(-value) : base + static_cast<U>(value);
    v.require(result, 0);
    return result;
}
Range page_pointer(const Package &p, U field, U count)
{
    const auto v = p.view();
    const auto page = v.u32(field), offset = v.u32(field + 4);
    if (page >= p.segments.size())
        throw Error("ASEQ PagePtr page index is invalid");
    const auto &segment = p.segments[page];
    if (offset > segment.size || count > segment.size - offset)
        throw Error("ASEQ PagePtr crosses its page");
    v.require(segment.file_offset + offset, count);
    return {segment.file_offset + offset, count};
}
// Legacy descriptors have no explicit weight count. The owning ARIG supplies
// it; a zero modifier pointer is legal and does not delimit the weight list.
// Build the reference index once per immutable loaded package, not per take.
// Season 3 decodes a sequence with the bone count of the
// virtual-model group header that owns it and maps group bones to model bones
// through the group's bone map; the descriptor weight list (+0x9c) is indexed
// by that group bone. When several rigs with different bone counts own one
// sequence, only the rig whose count equals the descriptor's packed weight span
// (weights..modifiers, 4 bytes per bone) decodes it aligned; every
// single-owner v7 sequence across the S3 paks satisfies that equality.
// Bone count implied by a legacy descriptor's packed weight list when its
// modifier pointer delimits it; 0 when the span does not determine a count.
unsigned legacy_weight_span_bones(View d)
{
    if (d.size() < 188)
        return 0;
    const U weights = d.u32(156), modifiers = d.u32(184);
    if (weights < 208 || modifiers <= weights || (modifiers - weights) % 4 || (modifiers - weights) / 4 > 65535)
        return 0;
    return unsigned((modifiers - weights) / 4);
}
unsigned local_sequence_bones(const Package &p, U sequence, unsigned weight_span_bones)
{
    using Index = std::map<U, unsigned>;
    using Conflicts = std::map<U, std::set<unsigned>>;
    auto build = [&] {
        std::pair<Index, Conflicts> built;
        auto &[index, conflicts] = built;
        const auto v = p.view();
        for (const auto &rig : p.assets)
            if (rig.type == "arig" && rig.version == 4 && rig.header.size == 40)
            {
                v.require(rig.header.offset, 40);
                const U count = v.u32(rig.header.offset + 20);
                if (count > 65536)
                    throw Error("ARIG sequence count exceeds contextual bound");
                if (!count)
                    continue;
                const auto refs = page_pointer(p, rig.header.offset + 24, count * 8);
                const auto studio = page_pointer(p, rig.header.offset, 168);
                if (v.u32(studio.offset) != 0x54534449 || v.u32(studio.offset + 4) != 54)
                    throw Error("Legacy sequence owner lacks IDST54 rig");
                const auto bones = v.u32(studio.offset + 160);
                if (!bones || bones > 65535)
                    throw Error("Legacy sequence owner bone count exceeds bounds");
                for (U i = 0; i < count; ++i)
                {
                    const U guid = v.u64(refs.offset + i * 8);
                    auto [at, inserted] = index.emplace(guid, bones);
                    if (!inserted && at->second != bones)
                    {
                        if (at->second)
                            conflicts[guid].insert(at->second);
                        at->second = 0;
                        conflicts[guid].insert(bones);
                    }
                }
            }
        return built;
    };
    auto lookup = [&](const std::pair<Index, Conflicts> &built) {
        const auto &[index, conflicts] = built;
        auto found = index.find(sequence);
        if (found == index.end())
            return 0u;
        if (found->second)
            return found->second;
        const auto counts = conflicts.find(sequence);
        if (weight_span_bones && counts != conflicts.end() && counts->second.contains(weight_span_bones))
            return weight_span_bones;
        throw Error("Legacy sequence has conflicting owning rig bone counts");
    };
    // Small synthetic/editable fixtures are deliberately not cached.
    if (p.assets.size() < 1024)
        return lookup(build());
    // One index per loaded package, shared by every thread: sequences are exported on all workers, and an index per
    // thread was built again by each of them (and again whenever a thread went through more packages than it kept).
    // Never destroyed: worker threads outlive static destruction.
    static auto &cache = *new PackageCache<std::pair<Index, Conflicts>>;
    return lookup(*cache.get(p, [&](const Package &) { return build(); }));
}
struct Walk
{
    View data;
    U extent = 208, bones = 0, animations = 0, sections = 0, records = 0;
    bool stall_profile = false;
    U external_size = 0;
    static constexpr U ik_error_rule_type = 3; // runtime-sampled compressed IK error
    std::set<U> visited_anim;
    void span(U at, U size)
    {
        data.require(at, size);
        extent = std::max(extent, at + size);
    }
    U count(U field, U maximum = 65536)
    {
        const U n = data.u32(field);
        if (n > maximum)
            throw Error("RSEQ count is negative or exceeds admitted bounds");
        return n;
    }
    U array(U base, U field, U n, U stride)
    {
        if (!n)
            return 0;
        if (!data.u32(field))
            throw Error("RSEQ nonempty array has a null offset");
        const U at = relative(data, base, field);
        if (n > data.size() / stride)
            throw Error("RSEQ array count exceeds Studio bounds");
        span(at, n * stride);
        return at;
    }
    void string(U base, U field, bool required = false)
    {
        if (!data.u32(field))
        {
            if (required)
                throw Error("RSEQ required string has a null offset");
            return;
        }
        const U at = relative(data, base, field);
        const auto value = data.cstring(at, static_cast<std::size_t>(std::min<U>(65536, data.size() - at)));
        span(at, value.size() + 1);
    }
    void track(U at, unsigned last_frame, U limit, bool native_consumed = true)
    {
        // The RLE header explicitly describes a block's frame coverage and its
        // word stride. No texel/pose decoding or end-of-asset inference occurs.
        constexpr std::array<unsigned, 20> fixed_words{1, 2, 2, 3, 4, 5, 6, 7, 2, 3, 4, 5, 6, 7, 2, 3, 4, 5, 6, 7};
        constexpr std::array<unsigned, 20> bits_per_frame{16, 8, 0, 0, 0, 0, 0, 0, 2, 2, 2, 2, 2, 2, 4, 4, 4, 4, 4, 4};
        U remaining = U(last_frame) + 1;
        while (remaining)
        {
            span(at, 2);
            const auto valid = data.u8(at), total = data.u8(at + 1);
            if (valid >= fixed_words.size() || !total)
            {
                // Tracks the runtime never samples (see ik()) may be placeholder
                // pointers at a section tail; stop at the first non-run header.
                if (!native_consumed)
                    return;
                throw Error("RSEQ RLE block has an unsupported encoding or zero frame coverage");
            }
            // valid1 stores one int16 base plus total-1 signed-byte deltas.
            const U words = fixed_words[valid] + ((valid == 1 ? 7u : 15u) + U(total) * bits_per_frame[valid]) / 16;
            const U bytes = words * 2;
            if (at > limit || bytes > limit - at)
            {
                if (!native_consumed)
                    return;
                throw Error("RSEQ RLE value block exceeds its declared containing record");
            }
            span(at, bytes);
            at += bytes;
            if (total >= remaining)
                return;
            remaining -= total;
        }
    }
    void value_pointer(U at, unsigned frames, U bone_end)
    {
        span(at, 4);
        const auto packed = data.u16(at);
        const unsigned flags = packed >> 13;
        const U target = at + (packed & 0x1fff);
        const auto index1 = data.u8(at + 2), index2 = data.u8(at + 3);
        const std::array<U, 3> values{target, target + U(index1) * 2, target + U(index2) * 2};
        for (unsigned axis = 0; axis < 3; ++axis)
            if (flags & (4u >> axis))
                track(values[axis], frames, bone_end);
    }
    void bone_block(U at, unsigned frames, bool datapoint)
    {
        if (!bones)
            throw Error("RSEQ animated bone block lacks a nonempty packed weight span");
        const U flag_bytes = (bones + 1) / 2;
        span(at, flag_bytes);
        U cursor = at + ((((4 * bones + 7) / 8) + 1) & ~U(1));
        for (U i = 0; i < bones; ++i)
        {
            const unsigned flags = (data.u8(at + i / 2) >> (4 * (i % 2))) & 15;
            if (!(flags & 7))
                continue;
            span(cursor, 2);
            const auto packed = data.u16(cursor);
            const U size = packed & 0x1fff;
            const unsigned animated = packed >> 13;
            if (size < 2)
                throw Error("RSEQ bone record has an invalid 13-bit byte size");
            span(cursor, size);
            const U end = cursor + size;
            U field = cursor + 2;
            // The native stall profiles retain inline records with declared
            // extents. Structural export preserves them without applying S3
            // frame-codec traversal to later datapoint record internals.
            if (stall_profile)
            {
                cursor = end;
                ++records;
                continue;
            }
            if (!datapoint)
            {
                if (flags & 1)
                {
                    if (animated & 4)
                    {
                        span(field, 8);
                        value_pointer(field + 4, frames, end);
                        field += 8;
                    }
                    else
                    {
                        span(field, 6);
                        field += 6;
                    }
                }
                if (flags & 2)
                {
                    if (animated & 2)
                    {
                        value_pointer(field, frames, end);
                        field += 4;
                    }
                    else
                    {
                        span(field, 8);
                        field += 8;
                    }
                }
                if (flags & 4)
                {
                    if (animated & 1)
                    {
                        value_pointer(field, frames, end);
                        field += 4;
                    }
                    else
                    {
                        span(field, 6);
                        field += 6;
                    }
                }
                if (field > end)
                    throw Error("RSEQ fixed bone fields exceed declared record size");
            }
            else
            {
                if (flags & 2)
                {
                    span(field, 2);
                    const U valid = data.u8(field), total = data.u8(field + 1);
                    field += 2 + (total < frames ? total : 0) + valid * 4 + total * 3;
                }
                if (flags & 1)
                {
                    if (flags & 8)
                    {
                        span(field, 3);
                        const U total = data.u8(field);
                        field += 3 + (total < frames ? total : 0) + total * 3;
                    }
                    else
                    {
                        span(field, 2);
                        const U valid = data.u8(field), total = data.u8(field + 1);
                        field += 2;
                        if (total)
                            field += (total < frames ? total : 0) + valid * 8 + total * 3;
                    }
                }
                if (flags & 4)
                {
                    span(field, 1);
                    const U total = data.u8(field);
                    field += 1 + (total < frames ? total : 0) + total * 6;
                }
                if (field > end)
                    throw Error("RSEQ inline datapoint fields exceed declared record size");
                span(cursor, end - cursor);
            }
            // v7 datapoint record fields are inline; their declared record size
            // bounds the preserved packed positions/rotations/scales.
            cursor = end;
            ++records;
        }
    }
    void movement(U anim, U field, unsigned frames, bool datapoint)
    {
        const U at = relative(data, anim, field);
        span(at, 20);
        const U section_frames = count(at + 16, 1000000);
        if (!section_frames)
            throw Error("RSEQ frame-movement section length is zero");
        const U n = (frames - 1) / section_frames + 1;
        span(at + 20, n * 4);
        if (datapoint)
            throw Error("RSEQ datapoint frame-movement profile is not yet admitted");
        for (U i = 0; i < n; ++i)
        {
            const U target = relative(data, at, at + 20 + i * 4);
            span(target, 8);
            const auto length = static_cast<unsigned>(i + 1 == n ? (frames - 1) % section_frames : section_frames);
            for (unsigned axis = 0; axis < 4; ++axis)
            {
                const auto raw = data.u16(target + axis * 2);
                const auto offset =
                    raw <= INT16_MAX ? static_cast<std::int64_t>(raw) : static_cast<std::int64_t>(raw) - 65536;
                if (!offset)
                    continue;
                if (offset < 0 && static_cast<U>(-offset) > target)
                    throw Error("RSEQ movement track precedes Studio buffer");
                const U track_at = offset < 0 ? target - static_cast<U>(-offset) : target + static_cast<U>(offset);
                track(track_at, length, data.size());
            }
        }
    }
    void ik(U anim, U field, U n, unsigned frames)
    {
        const U start = array(anim, field, n, 136);
        for (U i = 0; i < n; ++i)
        {
            const U rule = start + i * 136;
            string(rule, rule + 128);
            const U section_frames = count(rule + 84, 1000000);
            if (data.u32(rule + 96))
                throw Error("RSEQ uncompressed IK error buffer is not yet admitted");
            if (!section_frames)
                continue;
            // S3 IK rule types 1,2,3,5
            // decode the compressed error sections only
            // for rule type 3; other types return a zero error without reading
            // them. Their tracks (e.g. type-1 rules whose rotation axes point
            // at the section tail) are bounded leniently, never rejected.
            const bool error_consumed = data.u32(rule + 4) == ik_error_rule_type;
            U sample_count = frames;
            std::int64_t first_section = 0;
            if (!stall_profile)
            {
                // S3 indexes IK errors by their influence window,
                // not by the full animation length. Signed prefixes are used
                // by bounded TF2 conversions with original backwards timing.
                auto value = [&](U at) {
                    return std::bit_cast<float>(data.u32(at));
                };
                const float start_cycle = value(rule + 100), peak = value(rule + 104), tail = value(rule + 108),
                            end_cycle = value(rule + 112);
                const U first = count(rule + 92, 1000000);
                if (first >= frames || !std::isfinite(start_cycle) || !std::isfinite(peak) || !std::isfinite(tail) ||
                    !std::isfinite(end_cycle) || start_cycle < 0 || start_cycle > 1)
                    throw Error("RSEQ IK influence window is invalid");
                if (end_cycle < start_cycle)
                {
                    if (section_frames != 1 || end_cycle < 0 || peak < 0 || peak > start_cycle || tail < 0 ||
                        tail > start_cycle)
                        throw Error("RSEQ signed IK profile is unverified");
                    const float difference = end_cycle - start_cycle, scaled = difference * float(frames - 1),
                                coordinate = scaled + float(first);
                    first_section = static_cast<std::int64_t>(coordinate) - static_cast<std::int64_t>(first);
                    if (first_section >= 0 || first_section < -65536)
                        throw Error("RSEQ signed IK prefix exceeds bound");
                    sample_count = 1;
                }
                else
                {
                    if (end_cycle > 2)
                        throw Error("RSEQ IK influence end exceeds bounded profile");
                    const float difference = end_cycle - start_cycle, scaled = difference * float(frames - 1);
                    sample_count = static_cast<U>(std::ceil(scaled)) + 1;
                }
            }
            const U parts = (sample_count - 1) / section_frames + 1;
            const U table = relative(data, rule, rule + 88);
            const U prefix = static_cast<U>(-first_section);
            if (!data.u32(rule + 88) || table < prefix * 4)
                throw Error("RSEQ IK table prefix precedes Studio buffer");
            span(table - prefix * 4, (parts + prefix) * 4);
            if (prefix && table - prefix * 4 < rule + 136)
                throw Error("RSEQ signed IK table overlaps its rule metadata");
            for (std::int64_t part = first_section; part < static_cast<std::int64_t>(parts); ++part)
            {
                const U entry = part < 0 ? table - U(-part) * 4 : table + U(part) * 4;
                const U section = relative(data, rule, entry);
                span(section, 12);
                const unsigned length = static_cast<unsigned>(
                    part < 0 ? section_frames : std::min(section_frames, sample_count - 1 - U(part) * section_frames));
                for (unsigned axis = 0; axis < 6; ++axis)
                {
                    const auto raw = data.u16(section + axis * 2);
                    const auto offset =
                        raw <= INT16_MAX ? static_cast<std::int64_t>(raw) : static_cast<std::int64_t>(raw) - 65536;
                    if (!offset)
                        continue;
                    if (offset < 0 && static_cast<U>(-offset) > section)
                        throw Error("RSEQ IK track precedes Studio buffer");
                    track(offset < 0 ? section - static_cast<U>(-offset) : section + static_cast<U>(offset), length,
                          data.size(), error_consumed);
                }
            }
        }
    }
    void animation(U at)
    {
        if (!visited_anim.insert(at).second)
            return;
        ++animations;
        span(at, stall_profile ? 76 : 52);
        // baseptr is an unused baked Studio word. Alpha binds the descriptor
        // address itself; packed native records may overlap this unused word.
        string(at, at + 4, true);
        const U frames = count(at + 16, 1000000);
        if (!frames)
            throw Error("RSEQ animation frame count is zero");
        const U moves = count(at + 20);
        if (moves)
            array(at, at + 24, moves, 44);
        const auto flags = data.u32(at + 12);
        const bool dp = (flags & 0x200000) != 0;
        const U section_frames = (flags & 0x20000) ? count(at + (stall_profile ? 52 : 48), 1000000) : 0;
        if (flags & 0x20000)
        {
            if (section_frames)
            {

                const U stall = stall_profile ? count(at + 48, 1000000) : 0;
                if (stall >= frames)
                    throw Error("RSEQ stall frame count exceeds animation");
                const U n = stall_profile ? (frames - stall - 1) / section_frames + (dp ? 1 : 2) + (stall ? 1 : 0)
                                          : (frames - 1) / section_frames + (dp ? 0 : 1) + 1;
                const U table = array(at, at + 44, n, 4);
                sections += n;
                for (U i = 0; i < n; ++i)
                {
                    const auto raw = data.u32(table + i * 4);
                    if (stall_profile && (raw & 0x80000000u))
                    {
                        if (U(std::uint32_t(~raw)) >= external_size)
                            throw Error("RSEQ external section exceeds declared extension buffer");
                        continue;
                    }
                    const U target = relative(data, at, table + i * 4);
                    const U left = frames - i * section_frames - (dp ? 0 : 1);
                    const unsigned length =
                        static_cast<unsigned>(!dp && i + 1 == n ? 1 : std::min(section_frames, left));
                    bone_block(target, length, dp);
                }
            }
            else
                bone_block(relative(data, at, at + 32), static_cast<unsigned>(dp ? frames : frames - 1), dp);
        }
        const U rules = count(at + 36);
        const auto rule_offset = data.u32(at + 40);
        if (rules && rule_offset != 3 && rule_offset != 5)
            ik(at, at + 40, rules, static_cast<unsigned>(frames));
        if ((flags & 0x40000) && data.u32(at + 28))
            movement(at, at + 28, static_cast<unsigned>(frames), dp);
    }
    void sequence()
    {
        span(0, 208); // Native runtime derives base from this descriptor, not baseptr.
        string(0, 4, true);
        string(0, 8);
        if (data.u32(64))
            throw Error("RSEQ sequence movement-index profile is not yet admitted");
        const U x = count(68, 65536), y = count(72, 65536), blend_count = count(56, 65536);
        if (!x || !y || x > 65536 / y || x * y != blend_count)
            throw Error("RSEQ blend count does not match its declared grid");
        const U event_count = count(24);
        const U events = array(0, 28, event_count, 272);
        for (U i = 0; i < event_count; ++i)
            string(events + i * 272, events + i * 272 + 268);
        array(0, 152, count(148), 32);
        array(0, 168, count(164), 32);
        array(0, 172, count(176, 16 * 1024 * 1024), 1);
        const U weights = data.u32(156), modifiers = data.u32(184);
        if (weights < 208)
            throw Error("RSEQ packed weight offset precedes descriptor");
        if (!bones)
        {
            if (modifiers < weights || (modifiers - weights) % 4)
                throw Error("RSEQ packed weight/modifier span is invalid; owning rig required");
            bones = (modifiers - weights) / 4;
        }
        if (bones > 65535)
            throw Error("RSEQ packed weight span exceeds admitted bone count");
        span(weights, bones * 4);
        if (data.u32(160))
            span(relative(data, 0, 160), (x + y) * 4);
        const U modifier_count = count(188);
        const U list = array(0, 184, modifier_count, 8);
        for (U i = 0; i < modifier_count; ++i)
            string(list + i * 8, list + i * 8, true);
        array(0, 200, count(204), 24);
        const U blends = array(0, 60, blend_count, 4);
        for (U i = 0; i < blend_count; ++i)
            if (data.u32(blends + i * 4))
                animation(relative(data, 0, blends + i * 4));
    }
};
U compact_offset(unsigned encoded)
{
    return U(encoded & 0xfffe) << (4 * (encoded & 1));
}
void compact_ik_walk(Walk &w, U start, U count, U frames)
{
    for (U i = 0; i < count; ++i)
    {
        const U rule = start + i * 112;
        w.span(rule, 112);
        const auto v = w.data;
        if (v.u16(rule + 38))
        {
            const U at = rule + compact_offset(v.u16(rule + 38));
            const auto name = v.cstring(at, 65536);
            w.span(at, name.size() + 1);
        }
        if (v.u16(rule + 36))
            throw Error("Compact IK uncompressed error-buffer decoding is not implemented by Alpha");
        const U sf = v.u16(rule + 6);
        if (!sf)
            continue;
        const U n = (frames - 1) / sf + 1, table = rule + v.u16(rule + 32);
        if (!v.u16(rule + 32))
            throw Error("Compact IK section table is null");
        w.span(table, n * 2);
        for (U j = 0; j < n; ++j)
        {
            const U section = rule + v.u16(table + j * 2);
            w.span(section, 12);
            const auto length = unsigned(j + 1 == n ? (frames - 1) % sf : sf);
            for (unsigned axis = 0; axis < 6; ++axis)
            {
                const auto offset = v.u16(section + axis * 2);
                if (offset)
                    w.track(section + offset, length, v.size());
            }
        }
    }
}
void compact_movement_walk(Walk &w, U at, unsigned frames, bool dp)
{
    const auto v = w.data;
    w.span(at, 20);
    const U sf = v.u32(at + 16);
    if (!sf || sf > 1000000)
        throw Error("Compact movement section frame count exceeds profile");
    const U n = (frames - 1) / sf + 1;
    w.span(at + 20, n * 2);
    if (dp)
    {
        if (n != 1)
            throw Error("Alpha DP frame movement only establishes one section");
        U cursor = at + 22;
        w.span(cursor, 4);
        const U valid = v.u16(cursor), total = v.u16(cursor + 2);
        cursor += 4;
        if (valid > total)
            throw Error("DP movement valid count exceeds datapoints");
        if (total)
        {
            w.span(cursor, (total < frames ? total * 2 : 0) + valid * 8 + total * 3);
            cursor += (total < frames ? total * 2 : 0) + valid * 8 + total * 3;
        }
        w.span(cursor, 2);
        const U yaw = v.u16(cursor);
        cursor += 2;
        w.span(cursor, (yaw < frames ? yaw * 2 : 0) + yaw * 2);
        return;
    }
    for (U j = 0; j < n; ++j)
    {
        const U section = at + compact_offset(v.u16(at + 20 + j * 2));
        w.span(section, 8);
        const auto length = unsigned(j + 1 == n ? (frames - 1) % sf : sf);
        for (unsigned axis = 0; axis < 4; ++axis)
        {
            const auto offset = v.u16(section + axis * 2);
            if (offset)
                w.track(section + offset, length, v.size());
        }
    }
}
void walk_compact_sequence(Walk &w, unsigned version, const SequenceExportContext &context)
{
    w.extent = version >= 12 ? 116 : 112;
    w.span(0, w.extent);
    const auto v = w.data;
    auto target = [&](U base, U field, U size) {
        const U offset = compact_offset(v.u16(field));
        if (!offset && size)
            throw Error("Compact RSEQ nonempty field has null offset");
        w.span(base + offset, size);
        return base + offset;
    };
    auto text = [&](U base, U field, bool required = false) {
        if (!v.u16(field))
        {
            if (required)
                throw Error("Compact RSEQ required string is null");
            return;
        }
        const auto at = target(base, field, 1);
        const auto s = v.cstring(at, std::size_t(std::min<U>(65536, v.size() - at)));
        w.span(at, s.size() + 1);
    };
    text(0, 0, true);
    text(0, 2);
    const U x = v.u8(84), y = v.u8(85), blends = v.u16(40);
    if (!x || !y || x * y != blends)
        throw Error("Compact RSEQ blend grid differs from descriptor count");
    const U weights = compact_offset(v.u16(82)), modifiers = compact_offset(v.u16(96));
    if (v.u16(82) == 1 || v.u16(82) == 3)
    {
        if (!context.bone_count)
            throw Error("Compact RSEQ shared/sentinel weights require contextual rig bone count");
        w.bones = context.bone_count;
    }
    else
    {
        if (modifiers < weights || (modifiers - weights) % 4)
            throw Error("Compact RSEQ bone weight extent is invalid");
        w.bones = (modifiers - weights) / 4;
        w.span(weights, w.bones * 4);
    }
    if (w.bones > 65535)
        throw Error("Compact RSEQ bone count exceeds profile");
    const auto events = v.u16(12);
    if (events)
    {
        const auto at = target(0, 14, U(events) * 20);
        for (U i = 0; i < events; ++i)
        {
            text(at + i * 20, at + i * 20 + 16);
            text(at + i * 20, at + i * 20 + 18);
        }
    }
    if (v.u16(78))
        target(0, 80, U(v.u16(78)) * 32);
    if (v.u16(88))
        target(0, 90, U(v.u16(88)) * 12);
    if (v.u16(86))
        target(0, 86, (x + y) * 4);
    const U mods = v.u16(98);
    if (mods)
    {
        const auto at = target(0, 96, mods * 4);
        for (U i = 0; i < mods; ++i)
            text(at + i * 4, at + i * 4, true);
    }
    if (v.u16(110))
        target(0, 108, U(v.u16(110)) * 24);
    if (version >= 12 && v.u16(114))
    {
        const U count = v.u16(114), at = target(0, 112, count * 8);
        for (U i = 0; i < count; ++i)
        {
            const auto first = v.u32(at + i * 8), last = v.u32(at + i * 8 + 4);
            if (first > last || last > 1000000)
                throw Error("Native no-interp frame pair is outside admitted range");
        }
    }
    const auto table = target(0, 42, blends * 2);
    for (U i = 0; i < blends; ++i)
    {
        const U at = compact_offset(v.u16(table + i * 2));
        if (!w.visited_anim.insert(at).second)
            continue;
        ++w.animations;
        const bool modern = version >= 13 || context.anim_data_profile;
        w.span(at, modern ? 48 : 40);
        text(at, at + 12, true);
        const auto frames = v.u32(at + 8), flags = v.u32(at + 4);
        if (!frames || frames > 1000000)
            throw Error("Compact RSEQ animation frame count exceeds profile");
        if (!(flags & 0x20000))
            continue;
        // Later ASQD-backed and 6-bit bone flags are preserved through the
        // owner's declared extent, never traversed as legacy nibble records.
        if (modern)
        {
            if (!v.u64(at + 24))
                throw Error("ASQD-backed sequence has no native animation-data GUID");
            const U sf = v.u16(at + 46), stall = v.u16(at + 44);
            if (stall >= frames)
                throw Error("ASQD-backed sequence stall count exceeds frames");
            if (sf)
            {
                const U n = (frames - stall - 1) / sf + ((flags & 0x200000) ? 0 : 1) + (stall ? 1 : 0);
                if (n)
                    target(at, at + 42, n * 4);
                w.sections += n;
            }
            if (v.u16(at + 16) && v.u16(at + 22) != 3 && v.u16(at + 22) != 5)
                compact_ik_walk(w, target(at, at + 22, U(v.u16(at + 16)) * 112), v.u16(at + 16), frames);
            if ((flags & 0x40000) && v.u16(at + 14))
                compact_movement_walk(w, target(at, at + 14, 20), unsigned(frames), (flags & 0x200000) != 0);
            continue;
        }
        const U section_frames = v.u16(at + 38), stall = v.u16(at + 36);
        if (stall >= frames)
            throw Error("Compact RSEQ stall frames exceed animation");
        if (v.u16(at + 20) && v.u16(at + 22) != 3 && v.u16(at + 22) != 5)
            compact_ik_walk(w, target(at, at + 22, U(v.u16(at + 20)) * 112), v.u16(at + 20), frames);
        if ((flags & 0x40000) && v.u16(at + 14))
            compact_movement_walk(w, target(at, at + 14, 20), unsigned(frames), (flags & 0x200000) != 0);
        auto block = [&](U position) {
            if (!w.bones)
                throw Error("Compact RSEQ animated block requires contextual bones");
            w.span(position, (w.bones + 1) / 2);
            U cursor = position + ((((4 * w.bones + 7) / 8) + 1) & ~U(1));
            for (U bone = 0; bone < w.bones; ++bone)
            {
                const auto flag = (v.u8(position + bone / 2) >> (4 * (bone % 2))) & 15;
                if (!(flag & 7))
                    continue;
                w.span(cursor, 2);
                const U size = v.u16(cursor) & 0x1fff;
                if (size < 2)
                    throw Error("Compact RSEQ declared bone record size is invalid");
                w.span(cursor, size);
                cursor += size;
                ++w.records;
            }
        };
        if (section_frames)
        {
            const U n = (frames - stall - 1) / section_frames + ((flags & 0x200000) ? 1 : 2) + (stall ? 1 : 0);
            const auto sections = target(at, at + 34, n * 4);
            w.sections += n;
            for (U j = 0; j < n; ++j)
            {
                auto raw = v.u32(sections + j * 4);
                if (raw & 0x80000000u)
                {
                    if (U(std::uint32_t(~raw)) >= w.external_size)
                        throw Error("Compact RSEQ external section exceeds extension buffer");
                }
                else
                    block(at + raw);
            }
        }
        else
            block(at + v.u32(at + 16));
    }
}
Bytes streamed(const Package &p, const std::vector<std::string> &paths, U handle, U skip, U bytes)
{
    if (handle == UINT64_MAX)
        throw Error("ASEQ has no stream handle");
    const auto file = handle & 4095, offset = handle & ~U(4095);
    if (file >= paths.size() || offset < 4096)
        throw Error("ASEQ stream namespace/handle is invalid");
    auto reference = paths[std::size_t(file)];
    std::replace(reference.begin(), reference.end(), '\\', '/');
    const auto path = streaming_companion(p.path, reference);
    if (!fs::is_regular_file(path))
        throw Error("ASEQ STARPAK is missing: " + path_text(path));
    const auto length = fs::file_size(path);
    const auto time = fs::last_write_time(path);
    if (length < 4104)
        throw Error("ASEQ STARPAK is truncated");
    const auto head = read_range(path, 0, 8);
    const View header{head};
    if (header.u32(0) != 0x6b505253 || header.u32(4) != 1)
        throw Error("ASEQ STARPAK requires SRPk/version1");
    const auto footer = read_range(path, length - 8, 8);
    const auto count = View{footer}.u64(0);
    if (count > 10000000 || count > (length - 4104) / 16)
        throw Error("ASEQ STARPAK footer count is invalid");
    const auto start = length - 8 - count * 16;
    const auto table = read_range(path, start, count * 16);
    const View view{table};
    std::map<U, U> entries;
    for (U i = 0; i < count; ++i)
    {
        const auto at = view.u64(i * 16), size = view.u64(i * 16 + 8);
        if (at < 4096 || (at & 4095) || !size || at > start || size > start - at || !entries.emplace(at, size).second)
            throw Error("ASEQ STARPAK entry range is invalid");
    }
    U end = 4096;
    for (const auto &[at, size] : entries)
    {
        if (at < end)
            throw Error("ASEQ STARPAK entries overlap");
        end = at + size;
    }
    const auto found = entries.find(offset);
    if (found == entries.end() || skip > found->second || bytes > found->second - skip)
        throw Error("ASEQ stream payload exceeds authenticated entry");
    auto out = read_range(path, offset + skip, bytes);
    if (fs::file_size(path) != length || fs::last_write_time(path) != time)
        throw Error("ASEQ STARPAK changed during export");
    return out;
}
struct Sequence
{
    Range studio, extra;
    std::string name;
    U bones = 0, animations = 0, sections = 0, extra_size = 0;
    bool external_stream = false;
};
Sequence inspect(const Package &p, const Asset &a, const SequenceExportContext &context = {})
{
    if (p.format != "rpak" || a.type != "aseq")
        throw Error("Native RSEQ requires ASEQ context");
    const bool legacy = a.version == 7 || a.version == 8 || a.version == 10;
    if (a.version == 9 || a.version == 15 || a.version < 7 || a.version > 16)
        throw Error("ASEQ version has no implemented Alpha structural export profile");
    const bool v71 = a.version == 7 && a.header.size == 56;
    const U header = a.version == 7 ? (v71 ? 56 : 48) : 64;
    if (a.header.size != header)
        throw Error("ASEQ header size differs from native version profile");
    if (a.data.offset)
        throw Error("ASEQ CPU data is not an admitted Studio allocation owner");
    const auto v = p.view();
    v.require(a.header.offset, header);
    const auto studio = page_pointer(p, a.header.offset, legacy ? 208 : 112);
    const auto page = v.u32(a.header.offset);
    const auto &segment = p.segments[page];
    const U available = segment.file_offset + segment.size - studio.offset;
    if (available > 128 * 1024 * 1024)
        throw Error("ASEQ Studio page exceeds admitted 128MiB traversal window");
    const auto name_start = page_pointer(p, a.header.offset + 8, 1);
    const auto name_page = v.u32(a.header.offset + 8);
    const auto &names = p.segments[name_page];
    const auto name =
        v.cstring(name_start.offset,
                  static_cast<std::size_t>(std::min<U>(65536, names.file_offset + names.size - name_start.offset)));
    const auto safe = path_text(checked_relative(name));
    if (!lower(safe).ends_with(".rseq"))
        throw Error("ASEQ native name must end in .rseq");
    // Model/settings lists are external GUID references, never animation bytes.
    Sequence result;
    result.name = safe;
    if (a.version == 7)
    {
        for (U at : {U(16), U(32)})
        {
            const U n = v71 && at == 16 ? v.u32(a.header.offset + 24) : v.u64(a.header.offset + at + 8);
            if (n > 65536)
                throw Error("ASEQ model/settings reference count exceeds bounds");
            if (n)
                page_pointer(p, a.header.offset + at, n * 8);
        }
    }
    else
    {
        for (auto [at, n] : {std::pair{32u, unsigned(v.u16(a.header.offset + 24))},
                             std::pair{48u, unsigned(v.u16(a.header.offset + 26))}})
            if (n)
                page_pointer(p, a.header.offset + at, U(n) * 8);
    }
    result.extra_size = v71 || a.version != 7 ? v.u32(a.header.offset + 28) : 0;
    if (result.extra_size > 128 * 1024 * 1024)
        throw Error("ASEQ external buffer exceeds 128MiB budget");
    const bool streamed = a.streaming_offset != UINT64_MAX || a.optional_streaming_offset != UINT64_MAX;
    if (streamed && !result.extra_size)
        throw Error("ASEQ declares a stream without external payload size");
    result.external_stream = streamed;
    if (result.extra_size && !streamed)
        result.extra = page_pointer(p, a.header.offset + (v71 ? 48 : 56), result.extra_size);
    U bound = available;
    if (context.studio_allocation.size)
    {
        if (context.studio_allocation.offset != studio.offset || context.studio_allocation.size > available)
            throw Error("Contextual ASEQ Studio allocation differs from native owning page/pointer");
        bound = context.studio_allocation.size;
    }
    Walk walk{v.slice(studio.offset, bound)};
    walk.stall_profile = v71 || a.version == 8 || a.version == 10;
    walk.external_size = result.extra_size;
    if (legacy)
    {
        walk.bones = context.bone_count ? context.bone_count
                                        : local_sequence_bones(p, a.guid, legacy_weight_span_bones(walk.data));
        walk.sequence();
    }
    else
        walk_compact_sequence(walk, a.version, context);
    // This is the exact reachable-data extent, without reading undeclared
    // package tail bytes. Standalone DWORD padding is serialized separately.
    result.studio = {studio.offset, context.studio_allocation.size ? bound : walk.extent};
    result.bones = walk.bones;
    result.animations = walk.animations;
    result.sections = walk.sections;
    return result;
}
}
std::string sequence_blocker(const Package &p, const Asset &a)
{
    try
    {
        (void)inspect(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
std::uint64_t sequence_file_size(const Asset &a, std::uint64_t studio_size)
{
    const std::uint64_t alignment = a.version >= 11 ? 2 : 4;
    return (studio_size + alignment - 1) & ~(alignment - 1);
}
Range sequence_studio(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Sequence asset does not belong to this package");
    return inspect(p, a).studio;
}
ExportResult export_sequence(const Package &p, const Asset &a, const SequenceExportContext &context)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Sequence asset does not belong to this package");
    const auto seq = inspect(p, a, context);
    const auto bytes = p.view().slice(seq.studio.offset, seq.studio.size).bytes;
    Bytes standalone(bytes.begin(), bytes.end());
    // Verified loose S3 RSEQ convention: zero-fill to a DWORD boundary. Source
    // package padding can be absent or contain another allocation; never copy it.
    standalone.resize(std::size_t(sequence_file_size(a, standalone.size())), 0);
    ExportResult result;
    result.files.push_back({seq.name, std::move(standalone)});
    if (seq.extra_size)
    {
        Bytes extra;
        if (seq.external_stream)
        {
            std::string errors;
            bool found = false;
            if (a.streaming_offset != UINT64_MAX)
                try
                {
                    extra = streamed(p, p.streaming_paths, a.streaming_offset, 0, seq.extra_size);
                    found = true;
                }
                catch (const std::exception &e)
                {
                    errors = e.what();
                }
            if (!found && a.optional_streaming_offset != UINT64_MAX)
                try
                {
                    extra = streamed(p, p.optional_streaming_paths, a.optional_streaming_offset, 0, seq.extra_size);
                    found = true;
                }
                catch (const std::exception &e)
                {
                    errors += "; ";
                    errors += e.what();
                }
            if (!found)
                throw Error(errors.empty() ? "ASEQ extension STARPAK is missing" : errors);
        }
        else
        {
            auto source = p.view().slice(seq.extra.offset, seq.extra.size).bytes;
            extra.assign(source.begin(), source.end());
        }
        auto path = path_utf8(seq.name);
        path.replace_extension(".rseq_extn");
        result.files.push_back({path_text(path), std::move(extra)});
    }
    if (!seq.animations)
        result.warnings.push_back("Native sequence has no animation descriptor (zero blend offsets); preserved "
                                  "metadata/label is exportable, but Alpha also skips its animation playback.");
    result.warnings.push_back("RSEQ preserves admitted local Studio byte spans and relative offsets; animation "
                              "playback and rig compatibility are not established by export.");
    return result;
}
ExportResult export_sequence(const Package &p, const Asset &a)
{
    return export_sequence(p, a, {});
}
unsigned sequence_weight_span_bones(const Package &p, const Asset &a)
{
    if (a.type != "aseq" || a.version != 7 || a.header.size == 56)
        return 0;
    try
    {
        const auto studio = page_pointer(p, a.header.offset, 208);
        return legacy_weight_span_bones(p.view().slice(studio.offset, 208));
    }
    catch (const std::exception &)
    {
        return 0;
    }
}
std::string sequence_blocker(const Package &p, const Asset &a, const SequenceExportContext &context)
{
    try
    {
        (void)inspect(p, a, context);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}

}
