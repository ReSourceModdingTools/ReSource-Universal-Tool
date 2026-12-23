// Original bounded contextual exporter from declarative ASEQ13/ARIG7/ASQD1
// layouts. Adapts Alpha's referencing descriptor + packed record-size contract;
// no upstream traversal implementation or inferred whole-page payload is copied.
#include "formats/sequence_context.hpp"
#include "formats/rig_profile.hpp"
#include <algorithm>
#include <optional>
#include <set>
namespace rsr
{
namespace
{
using U = std::uint64_t;
struct Native
{
    const Package &p;
    View v;
    explicit Native(const Package &x) : p(x), v(x.view()) {}
    Range pointer(U at, U bytes) const
    {
        v.require(at, 8);
        const auto page = v.u32(at), offset = v.u32(at + 4);
        if (page >= p.segments.size())
            throw Error("Sequence context PagePtr page absent");
        const auto &s = p.segments[page];
        if (offset > s.size || bytes > s.size - offset)
            throw Error("Sequence context PagePtr crosses source page");
        v.require(s.file_offset + offset, bytes);
        return {s.file_offset + offset, bytes};
    }
    View tail(U field) const
    {
        const auto at = pointer(field, 0);
        const auto &s = p.segments[v.u32(field)];
        return v.slice(at.offset, s.file_offset + s.size - at.offset);
    }
};
U compressed_offset(unsigned raw)
{
    return U(raw & 0xfffe) << (4 * (raw & 1));
}
U section_extent(View payload, U start, unsigned bones, unsigned width)
{
    const U flags = (((U(bones) * width + 7) / 8) + 1) & ~U(1);
    payload.require(start, flags);
    U end = start + flags;
    for (unsigned bone = 0; bone < bones; ++bone)
    {
        const U bit = U(bone) * width, byte = start + bit / 8;
        unsigned raw = payload.u8(byte);
        if (bit % 8 + width > 8)
        {
            payload.require(byte, 2);
            raw |= unsigned(payload.u8(byte + 1)) << 8;
        }
        const unsigned value = (raw >> (bit % 8)) & ((1u << width) - 1);
        if (!(value & 7))
            continue;
        payload.require(end, 2);
        const U size = payload.u16(end) & 0x1fff;
        if (size < 2)
            throw Error("ASQD contextual bone record has zero/truncated declared extent");
        payload.require(end, size);
        end += size;
    }
    return end;
}
std::vector<std::pair<const Package *, const Asset *>> rigs(std::span<const Package> loaded, const Package &sp,
                                                            const Asset &seq)
{
    Native reader(sp);
    // Reference tables are range-checked against their owning page by pointer().
    const U count = reader.v.u16(seq.header.offset + 24);
    std::set<U> refs;
    if (count)
    {
        auto table = reader.pointer(seq.header.offset + 32, count * 8);
        for (U i = 0; i < count; ++i)
            refs.insert(reader.v.u64(table.offset + i * 8));
    }
    std::vector<std::pair<const Package *, const Asset *>> result;
    for (const auto &p : loaded)
        for (const auto &a : p.assets)
            if (a.type == "arig" && a.header.size == 40 && (a.version >= 4 && a.version <= 7))
            {
                Native r(p);
                const U n = a.version == 4 ? r.v.u32(a.header.offset + 20) : r.v.u16(a.header.offset + 18);
                bool referenced = refs.contains(a.guid);
                if (n)
                {
                    auto table = r.pointer(a.header.offset + 24, n * 8);
                    for (U i = 0; i < n; ++i)
                        referenced |= r.v.u64(table.offset + i * 8) == seq.guid;
                }
                if (referenced)
                    result.emplace_back(&p, &a);
            }
    return result;
}
unsigned rig_bones(const Package &p, const Asset &a)
{
    Native r(p);
    if (a.version == 4)
    {
        auto view = r.tail(a.header.offset);
        view.require(0, 168);
        if (view.u32(0) != 0x54534449 || view.u32(4) != 54)
            throw Error("ASQD context ARIG4 lacks native IDST54");
        return view.u32(160);
    }
    return inspect_native_rig_profile(p, a).bones;
}
}
static SequenceDataExport evaluate_sequence_data(std::span<const Package> loaded, const Package &p, const Asset &a,
                                                 bool materialize)
{
    if (p.format != "rpak" || a.type != "asqd" || a.version != 1 || a.header.size != 8 || a.index >= p.assets.size() ||
        p.assets[a.index].guid != a.guid)
        throw Error("Contextual ASQD export requires owned ASQD1/header8");
    Native reader(p);
    auto payload = reader.tail(a.header.offset);
    const U start = reader.pointer(a.header.offset, 0).offset;
    U extent = 0;
    SequenceDataExport result;
    bool bound = false;
    for (const auto &sp : loaded)
        for (const auto &seq : sp.assets)
        {
            if (seq.type != "aseq")
                continue;
            const bool dependency =
                std::find(seq.dependencies.begin(), seq.dependencies.end(), a.guid) != seq.dependencies.end();
            const bool late12 = seq.version == 12 && sp.source_header.size() >= 16 &&
                                View{sp.source_header}.u64(8) >= 0x01DC1DF805C28000ull;
            const bool profile = late12 || seq.version == 13 || seq.version == 14 || seq.version == 16;
            if (!profile || seq.header.size != 64)
            {
                if (dependency)
                    throw Error(
                        "ASQD referencing sequence profile is outside contextual late12.1/13/14/16/header64 support");
                continue;
            }
            Native sr(sp);
            auto studio = sr.tail(seq.header.offset);
            studio.require(0, 116);
            const unsigned blends = studio.u16(40), x = studio.u8(84), y = studio.u8(85);
            if (!blends || !x || !y || U(x) * y != blends)
            {
                if (dependency)
                    throw Error("ASQD referencing sequence blend grid is invalid");
                continue;
            }
            const U table = compressed_offset(studio.u16(42));
            studio.require(table, U(blends) * 2);
            // Rig contexts depend only on the sequence; resolve them once for all its bound blends.
            std::optional<std::vector<std::pair<const Package *, const Asset *>>> sequenceRigs;
            for (unsigned i = 0; i < blends; ++i)
            {
                const U at = compressed_offset(studio.u16(table + U(i) * 2));
                studio.require(at, 48);
                if (studio.u64(at + 24) != a.guid)
                    continue;
                bound = true;
                if (!sequenceRigs)
                    sequenceRigs = rigs(loaded, sp, seq);
                const auto &contexts = *sequenceRigs;
                if (contexts.empty())
                    throw Error("ASQD referencing sequence has no loaded declared ARIG context");
                const U flags = studio.u32(at + 4), frames = studio.u32(at + 8), sections = studio.u16(at + 46),
                        stall = studio.u16(at + 44);
                if (!frames || stall >= frames)
                    throw Error("ASQD contextual frame/stall count is invalid");
                if (!(flags & 0x20000))
                    throw Error("ASQD external reference lacks native animation-valid flag");
                std::vector<U> offsets{0};
                if (sections)
                {
                    // The section table is range-checked against the sequence page below.
                    const U count = (frames - stall - 1) / sections + ((flags & 0x200000) ? 0 : 1) + (stall ? 1 : 0);
                    const U sectionTable = at + compressed_offset(studio.u16(at + 42));
                    studio.require(sectionTable, count * 4);
                    for (U j = 0; j < count; ++j)
                    {
                        const U value = studio.u32(sectionTable + j * 4);
                        if (value <= INT32_MAX)
                            offsets.push_back(value);
                    }
                }
                for (const auto &[rp, rig] : contexts)
                {
                    const unsigned bones = rig_bones(*rp, *rig);
                    if (!bones)
                        throw Error("ASQD declared rig has no bones");
                    U end = 0;
                    for (U offset : offsets)
                        end = std::max(end, section_extent(payload, offset, bones, late12 ? 4 : 6));
                    if (!end)
                        throw Error("ASQD context produced empty reachable extent");
                    extent = std::max(extent, end);
                    result.contexts.push_back({seq.guid, rig->guid, bones, late12 ? 4u : 6u, {start, end}});
                }
            }
        }
    if (!bound)
    {
        result.skipped_unbound = true;
        result.reason = "ASQD has no loaded supported referencing sequence; Alpha skips size-zero unbound export.";
        result.output.warnings.push_back(result.reason);
        return result;
    }
    if (!extent)
        throw Error("Bound ASQD has no proven payload extent");
    if (materialize)
    {
        auto safe = checked_relative(a.name.empty() ? "0x" + hex64(a.guid) : a.name);
        if (lower(path_text(safe.extension())) == ".rpak")
            safe.replace_extension();
        const auto bytes = payload.slice(0, extent).bytes;
        result.output.files.push_back({"animseq_data/" + path_text(safe) + ".asqd", Bytes(bytes.begin(), bytes.end())});
    }
    result.output.warnings.push_back("ASQD extent proven by native external GUID, declared rig bone count, "
                                     "profiled four/six-bit flags and bounded native record sizes.");
    return result;
}
SequenceDataExport inspect_sequence_data(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    return evaluate_sequence_data(loaded, p, a, false);
}
SequenceDataExport export_sequence_data(std::span<const Package> loaded, const Package &p, const Asset &a)
{
    return evaluate_sequence_data(loaded, p, a, true);
}
}
