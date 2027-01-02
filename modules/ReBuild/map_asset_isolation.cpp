#include "formats/package_parts.hpp"
#include "formats/file_stat_cache.hpp"
#include "formats/rpak_resident_models.hpp"
#include "formats/map_asset_isolation.hpp"
#include "foundation/map_naming.hpp"
#include "formats/native_package_revision.hpp"
#include "foundation/guid.hpp"
#include "foundation/private_names.hpp"
#include "formats/rpak.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/studio_model.hpp"
#include "formats/material.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/sequence.hpp"
#include "formats/sequence_root_repair.hpp"
#include <algorithm>
#include <exception>
#include <optional>
#include <string_view>
#include <formats/core/render/preview/efct_sheet_data.h>
#include <map>
#include <array>
#include <mutex>
#include <set>
#include <sstream>
#include <limits>
#include <rapidjson/document.h>

namespace rsr::map
{
namespace
{
using U = std::uint64_t;
// S3 PakHdr_v8_t and PakPageHdr_t (see patch_document.cpp and rpak_chain.cpp).
// Each typed block is emitted as a page. File sizes are independent of page sizes.

// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool x, const char *s)
{
    if (!x)
        throw Error(std::string(s));
}
void need(bool x, const std::string &s)
{
    if (!x)
        throw Error(std::string(s));
}
// Season 3 (RPak version 8) header size and engine segment array length from formats/profiles/formats/rpak-container.json.
struct RpakLayout
{
    unsigned header_bytes{}, max_segments{};
};
const RpakLayout &rpak8_layout()
{
    static const RpakLayout layout = [] {
        namespace P = rb_profile;
        const auto *h = P::member(rb_profile_json("formats/rpak-container.json"), "header");
        auto value = [&](const char *key) {
            const auto *v = P::member(P::member(h, key), "8");
            const auto n = v ? P::number(*v) : 0;
            need(n > 0, std::string("RPak container profile lacks header.") + key + " for version 8");
            return unsigned(n);
        };
        return RpakLayout{value("size"), value("max_segments")};
    }();
    return layout;
}
void put(Bytes &b, U at, U x, unsigned n = 4)
{
    need(at <= b.size() && n <= b.size() - at, "Isolation write exceeds block");
    need(n <= 8 && (n == 8 || (x >> (8 * n)) == 0), "Isolation value exceeds serialized field");
    for (unsigned i = 0; i < n; ++i)
        b[std::size_t(at + i)] = std::uint8_t(x >> (i * 8));
}
void append(Bytes &b, U x, unsigned n = 4)
{
    auto at = b.size();
    need(n <= b.max_size() - at, "Isolation metadata size overflow");
    b.resize(at + n);
    put(b, at, x, n);
}
void append(Bytes &b, std::span<const std::uint8_t> x)
{
    need(x.size() <= b.max_size() - b.size(), "Isolation buffer size overflow");
    b.insert(b.end(), x.begin(), x.end());
}
Bytes string_bytes(std::string_view s)
{
    need(s.size() < UINT32_MAX && s.find('\0') == s.npos, "Invalid NUL-terminated page string");
    Bytes b(s.begin(), s.end());
    b.push_back(0);
    return b;
}
std::array<U, 3> texture_allocations(View v, U h)
{
    auto format = v.u16(h + 22);
    static constexpr unsigned pixelBytes[] = {16, 16, 16, 12, 12, 12, 8, 8, 8, 8, 8, 8, 8, 8, 4, 4, 4,
                                              4,  4,  4,  4,  4,  4,  4, 4, 4, 4, 4, 4, 4, 2, 2, 2, 2,
                                              2,  2,  2,  2,  2,  1,  1, 1, 1, 1, 1, 4, 4, 4, 2};
    need(format < 62, "Texture format exceeds native profile");
    unsigned op = v.u8(h + 29), reg = v.u8(h + 34), perm = v.u8(h + 33), mips = op + reg + perm,
             slices = std::max(1u, unsigned(v.u8(h + 30)));
    unsigned width = v.u16(h + 16), height = v.u16(h + 18), depth = std::max(1u, unsigned(v.u16(h + 20))),
             flags = v.u8(h + 31);
    need(width && height && !(flags & ~2u), "Invalid native texture dimensions/flags");
    need(!(depth > 1 && (format < 14 || slices != 1 || (flags & 2))), "Unsupported native volume texture");
    if (flags & 2)
        need(width == height && slices % 6 == 0, "Invalid native cubemap extent");
    unsigned maximum = 1;
    for (auto size = std::max({width, height, depth}); size > 1; size >>= 1)
        ++maximum;
    need(mips && mips <= maximum, "Texture mip chain exceeds dimensions");
    std::array<U, 3> sizes{};
    for (unsigned mip = 0; mip < mips; ++mip)
    {
        U w = std::max(1u, width >> mip), ht = std::max(1u, height >> mip), d = std::max(1u, depth >> mip);
        U bytes = format < 14 ? ((w + 3) / 4) * ((ht + 3) / 4) *
                                    (format == 0 || format == 1 || format == 6 || format == 7 ? 8 : 16)
                              : w * ht * pixelBytes[format - 14];
        bytes = ((bytes * d + 15) & ~U(15)) * slices;
        sizes[mip < op ? 2 : mip < op + reg ? 1 : 0] += bytes;
    }
    need(sizes[0] + sizes[1] + sizes[2] == v.u32(h + 24), "Texture allocation sum differs from dataSize");
    return sizes;
}
// MATL shaderType enum (header +242), also the engine's index into its material name suffix table.
constexpr std::array<std::string_view, 11> material_families{"rgdu", "rgdp", "rgdc", "sknu", "sknp", "sknc",
                                                             "wldu", "wldc", "ptcu", "ptcs", "rgbs"};
constexpr unsigned model_families = 6; // 0-2 rigid (rgd*), 3-5 skinned (skn*), in the same lighting order
unsigned material_family(const Package &p, const Asset &a)
{
    need(a.type == "matl" && a.version == 15 && a.header.size == 256, "Model material is not a MATL15 asset");
    const unsigned family = p.view().u8(a.header.offset + 242);
    need(family < material_families.size(), "Unknown material shader family");
    return family;
}
// The family the engine draws a VG mesh with, from its vertex format flags.
unsigned mesh_family(U flags)
{
    if ((flags & 3) == 2)
        return flags & 0x7000 ? 4 : 1;
    if ((flags & 0x6000) == 0x4000)
        return 5;
    if (flags & 0x7000)
        return 3;
    return (flags & 0x300) == 0x200 ? 2 : 0;
}
std::string material_base(std::string_view full)
{
    need(full.starts_with("material/") && full.ends_with(".rpak"), "Private material path is malformed");
    auto last = full.rfind('_');
    need(last != full.npos && last >= 9, "Private material family suffix is absent");
    return std::string(full.substr(9, last - 9));
}
void validate_vg(View v)
{
    v.require(0, 224);
    need(v.u32(0) == 0x47567430 && v.u32(4) == 1, "Invalid isolated VG1 header");
    U size = v.u32(12);
    need(size >= 224 && size <= v.size() && v.size() - size < 4096, "Isolated VG1 allocation length mismatch");
    constexpr U strides[] = {1, 72, 2, 1, 1, 48, 8, 16, 35};
    for (unsigned i = 0; i < 9; ++i)
    {
        U offset = v.u64(16 + U(i) * 16), count = v.u64(24 + U(i) * 16);
        if (!count)
            continue;
        need(offset >= 224 && offset <= size && count <= (size - offset) / strides[i],
             "Isolated VG1 buffer exceeds declared allocation");
    }
}
struct Key
{
    std::size_t package{};
    U offset{};
    auto operator<=>(const Key &) const = default;
};
struct Node
{
    std::size_t package{}, asset{};
};
struct Layout
{
    std::vector<U> pointers;
    std::vector<std::vector<U>> guids;
    std::vector<unsigned> flags, align;
    // The registered pointer fields by the page they point at. Only the ownership check of a sequence asks for them,
    // so they are read from the package when the first one does. The copies of a layout share them.
    struct Targets
    {
        std::once_flag once;
        std::vector<U> fields;         // grouped by page, in the order of `pointers` within a page
        std::vector<std::size_t> from; // page to the first of its fields, with the end as a last entry
    };
    std::shared_ptr<Targets> targets = std::make_shared<Targets>();
    std::span<const U> pointing_at(const Package &p, U page) const
    {
        std::call_once(targets->once, [&] {
            const auto v = p.view();
            const std::size_t pages = p.segments.size();
            std::vector<std::size_t> from(pages + 1, 0);
            for (const U field : pointers)
                if (const U target = v.u32(field); target < pages)
                    ++from[std::size_t(target) + 1];
            for (std::size_t i = 0; i < pages; ++i)
                from[i + 1] += from[i];
            std::vector<U> fields(from[pages]);
            auto next = from;
            for (const U field : pointers)
                if (const U target = v.u32(field); target < pages)
                    fields[next[std::size_t(target)]++] = field;
            targets->fields = std::move(fields);
            targets->from = std::move(from);
        });
        if (page >= targets->from.size() - 1)
            return {};
        const auto first = targets->from[std::size_t(page)];
        return std::span<const U>(targets->fields).subspan(first, targets->from[std::size_t(page) + 1] - first);
    }
};
U pointer(const Package &p, U at, U bytes)
{
    auto v = p.view();
    auto page = v.u32(at);
    auto off = v.u32(at + 4);
    need(off <= INT32_MAX && page < p.segments.size(), "Invalid isolation PagePtr index/offset");
    const auto &s = p.segments[page];
    need(off <= s.size && bytes <= s.size - off, "Isolation PagePtr exceeds page");
    return s.file_offset + off;
}
// Validate the native TXAN allocations without materializing preview rows or JSON.
std::pair<U, U> sheet_sizes(const Package &p, const Asset &a)
{
    need(a.index < p.assets.size() && p.assets[a.index].guid == a.guid && a.version == 1 && a.header.size == 24,
         "Invalid TXAN owner/header");
    auto v = p.view();
    const U h = a.header.offset;
    const auto count = v.u32(h + 16);
    const U bytes = U(count) * 12;
    const auto descriptors = pointer(p, h, bytes);
    const U slots = EfctSheetData::SlotExtent(v.slice(descriptors, bytes).bytes, count);
    v.require(pointer(p, h + 8, slots), slots);
    return {bytes, slots};
}
unsigned page_of(const Package &p, U at, U bytes)
{
    for (std::size_t i = 0; i < p.segments.size(); ++i)
    {
        auto &s = p.segments[i];
        if (at >= s.file_offset && at - s.file_offset <= s.size && bytes <= s.size - (at - s.file_offset))
            return unsigned(i);
    }
    throw Error("Isolation typed block exceeds its owning page");
}
void check_header(View v)
{
    v.require(0, rpak8_layout().header_bytes);
    need(v.u16(76) <= rpak8_layout().max_segments, "RPAK exceeds S3 segment array");
    need(v.u16(72) <= INT16_MAX && v.u16(74) <= INT16_MAX, "Negative RPAK stream path length");
    for (U field : {84, 88, 92, 96})
        need(v.u32(field) <= INT32_MAX, "Negative RPAK table count");
}
Layout layout(const Package &p)
{
    need(p.format == "rpak" && p.version == 8 && p.storage, "Isolation requires normalized RPAK8 snapshots");
    auto v = p.view();
    check_header(v);
    need(v.u16(80) == 0 && v.u32(100) == 0 && v.u32(104) == 0, "Isolation does not admit patch/external metadata");
    const U ns = v.u16(76), np = v.u16(78), nr = v.u32(84), na = v.u32(88), ng = v.u32(92);
    need(na == whole_assets(p) && np == p.segments.size(), "Isolation metadata count mismatch");
    U segments = 128 + U(v.u16(72)) + v.u16(74), pages = segments + ns * 16, relocs = pages + np * 12,
      assets = relocs + nr * 8, guids = assets + na * 80;
    v.require(guids, ng * 8);
    Layout l;
    for (U i = 0; i < np; ++i)
    {
        auto si = v.u32(pages + i * 12);
        need(si < ns, "Isolation page segment is invalid");
        l.flags.push_back(v.u32(segments + si * 16));
        auto a = v.u32(pages + i * 12 + 4);
        need(a && !(a & (a - 1)) && a <= INT32_MAX, "Isolation page alignment unsupported");
        l.align.push_back(a);
    }
    for (U i = 0; i < nr; ++i)
        l.pointers.push_back(pointer(p, relocs + i * 8, 8));
    std::sort(l.pointers.begin(), l.pointers.end());
    need(std::adjacent_find(l.pointers.begin(), l.pointers.end()) == l.pointers.end(),
         "Duplicate source PagePtr registration");
    l.guids.resize(std::size_t(na));
    for (U i = 0; i < na; ++i)
    {
        auto begin = v.u32(assets + i * 80 + 56);
        auto count = v.u16(assets + i * 80 + 64);
        need(begin <= ng && count <= ng - begin, "Isolation GUID registration exceeds table");
        for (U j = 0; j < count; ++j)
            l.guids[std::size_t(i)].push_back(pointer(p, guids + (begin + j) * 8, 8));
    }
    return l;
}
// The layout of a package is the same for every builder that reads it, so it is read once per package content and kept
// while a package with that content is open. The key is the SHA256 of the whole image, which a builder takes anyway
// and which follows the bytes even where a test changes them in place. What the caller's Package says beside the
// image (its pages and asset count) is compared again.
std::shared_ptr<const Layout> shared_layout(const Package &p, const std::string &sha256)
{
    struct Entry
    {
        std::weak_ptr<const ByteStorage> storage;
        std::vector<Segment> segments;
        std::size_t assets{};
        std::shared_ptr<const Layout> layout;
    };
    static std::mutex mutex;
    static std::map<std::string, Entry> kept;
    const auto same_page = [](const Segment &a, const Segment &b) {
        return a.file_offset == b.file_offset && a.size == b.size;
    };
    const auto same = [&](const Entry &e) {
        return e.assets == whole_assets(p) && e.segments.size() == p.segments.size() &&
               std::equal(e.segments.begin(), e.segments.end(), p.segments.begin(), same_page);
    };
    {
        std::lock_guard lock(mutex);
        if (const auto found = kept.find(sha256); found != kept.end() && same(found->second))
        {
            found->second.storage = p.storage;
            return found->second.layout;
        }
    }
    auto read = std::make_shared<const Layout>(layout(p));
    std::lock_guard lock(mutex);
    std::erase_if(kept, [](const auto &entry) { return entry.second.storage.expired(); });
    kept.insert_or_assign(sha256, Entry{p.storage, p.segments, whole_assets(p), read});
    return read;
}
// What a package holds as the owner of private names, without the time it was written at. Kept by its whole hash, so each
// package is read for it once.
std::string package_owner(const ByteStorage &package, const std::string &sha256)
{
    static std::mutex mutex;
    static std::map<std::string, std::string> kept;
    {
        std::lock_guard lock(mutex);
        if (const auto found = kept.find(sha256); found != kept.end())
            return found->second;
    }
    auto made = private_names::package_digest(package.span());
    std::lock_guard lock(mutex);
    return kept.emplace(sha256, std::move(made)).first->second;
}
// The layouts of the loaded packages by package index; a package that was not read has an empty one.
struct Layouts
{
    std::vector<std::shared_ptr<const Layout>> held;
    const Layout &operator[](std::size_t i) const
    {
        static const Layout none;
        return held[i] ? *held[i] : none;
    }
};
struct Block
{
    Key source;
    U source_size{};
    Bytes bytes;
    unsigned flags{}, align = 16;
};
struct SequenceAllocation
{
    Range studio;
    U generic{}, generic_count{}, models{}, model_count{}, settings{}, setting_count{};
};
SequenceAllocation sequence_allocation(const Package &p, const Asset &a, const Layout &metadata,
                                       bool separated_owned_pages = false)
{
    need(a.type == "aseq" && a.version == 7 && a.header.size == 48 && !a.data.offset,
         "Sequence isolation requires owned ASEQ7/header48");
    need(a.index < p.assets.size() && p.assets[a.index].guid == a.guid, "Sequence allocation owner differs");
    need(a.streaming_offset == UINT64_MAX && a.optional_streaming_offset == UINT64_MAX,
         "Sequence extension streams need a separate native profile");
    auto v = p.view();
    U h = a.header.offset;
    const auto studio = pointer(p, h, 208), named = pointer(p, h + 8, 1);
    const auto page = v.u32(h);
    // A filename on its own page is the typed one-allocation-per-page layout (exact ownership checked below),
    // whoever wrote the package: the source bytes pick the profile, not the package's position.
    separated_owned_pages = separated_owned_pages || v.u32(h + 8) != page;
    const auto &segment = p.segments.at(std::size_t(page));
    const U begin = segment.file_offset, end = begin + segment.size;
    const auto &name_segment = p.segments.at(std::size_t(v.u32(h + 8)));
    const U name_end = name_segment.file_offset + name_segment.size;
    auto name = v.cstring(named, std::size_t(name_end - named));
    need(name == a.name && name.ends_with(".rseq"), "Sequence source filename ownership mismatch");
    // RePackage coalesces logical allocations into physical pages. The original
    // native sequence walker establishes reachable bytes; a page tail is not an extent.
    // Its extent is not rounded up: the bytes after it belong to the next allocation when a packer left no gap.
    const auto extent = sequence_studio(p, a);
    need(extent.offset == studio && extent.size >= 208 && extent.size <= end - studio,
         "Sequence native owned extent exceeds its source page");
    SequenceAllocation result;
    result.studio = extent;
    result.model_count = v.u64(h + 24);
    result.setting_count = v.u64(h + 40);
    need(result.model_count <= metadata.guids.at(a.index).size() &&
             result.setting_count <= metadata.guids.at(a.index).size() - result.model_count,
         "Sequence references exceed registered GUIDs");
    result.models = result.model_count ? pointer(p, h + 16, result.model_count * 8) : named;
    result.settings = result.setting_count ? pointer(p, h + 32, result.setting_count * 8) : named;
    if (separated_owned_pages)
    {
        // The typed clone writer gives Studio, filename and reference arrays their
        // own registered pages. Their explicit extents remain independently bounded;
        // no physical page tail or cross-page name distance is used as Studio size.
        need(studio == begin &&
                 (result.studio.size == segment.size || sequence_file_size(a, result.studio.size) == segment.size),
             "Revision sequence Studio must retain its exact owned native page");
        need(named == name_segment.file_offset && name.size() + 1 == name_segment.size,
             "Revision sequence filename must own its exact registered page");
        auto owned = [&](U at, U count) {
            if (!count)
                return;
            const auto &s = p.segments.at(page_of(p, at, count * 8));
            need(at == s.file_offset && s.size == count * 8,
                 "Revision sequence reference table must own its exact page");
        };
        owned(result.models, result.model_count);
        owned(result.settings, result.setting_count);
        auto in = [](U at, U start, U count) {
            return at >= start && at - start < count * 8;
        };
        std::vector<U> generic;
        for (U field : metadata.guids.at(a.index))
            if (!in(field, result.models, result.model_count) && !in(field, result.settings, result.setting_count) &&
                !(field >= studio && field - studio < result.studio.size))
                generic.push_back(field);
        std::sort(generic.begin(), generic.end());
        need(std::adjacent_find(generic.begin(), generic.end()) == generic.end(),
             "Revision sequence generic GUID rows are duplicate");
        result.generic_count = generic.size();
        if (!generic.empty())
        {
            result.generic = generic.front();
            for (U j = 0; j < generic.size(); ++j)
                need(generic[std::size_t(j)] == result.generic + j * 8,
                     "Revision sequence generic GUID allocation is not contiguous");
            owned(result.generic, result.generic_count);
        }
        auto sv = v.slice(studio, result.studio.size);
        auto events = sv.u32(24), event_offset = sv.u32(28);
        need(event_offset <= sv.size() && U(events) * 272 <= sv.size() - event_offset,
             "Revision sequence events exceed owned Studio data");
        return result;
    }
    auto first = result.model_count ? result.models : result.setting_count ? result.settings : named;
    need(first >= begin && first <= named, "Sequence reference prefix escapes the Studio ownership page");
    auto in = [](U at, U start, U count) {
        return at >= start && at - start < count * 8;
    };
    std::vector<U> generic;
    for (U field : metadata.guids.at(a.index))
    {
        if (in(field, result.models, result.model_count) || in(field, result.settings, result.setting_count) ||
            (field >= studio && field - studio < result.studio.size))
            continue;
        need(field >= begin && field < first, "Sequence generic GUID is outside its registered metadata prefix");
        generic.push_back(field);
    }
    std::sort(generic.begin(), generic.end());
    need(std::adjacent_find(generic.begin(), generic.end()) == generic.end(),
         "Sequence generic GUID prefix is duplicate");
    result.generic_count = generic.size();
    need(result.generic_count <= (first - begin) / 8, "Sequence generic GUID prefix exceeds its source owner");
    result.generic = first - U(generic.size()) * 8;
    need(result.generic >= begin, "Sequence generic metadata prefix underflows its source page");
    for (U j = 0; j < generic.size(); ++j)
        need(generic[std::size_t(j)] == result.generic + j * 8,
             "Sequence generic GUID prefix is not contiguous and owned");
    need((!result.model_count || result.models == first) &&
             (!result.setting_count || result.settings == first + result.model_count * 8) &&
             named == first + (result.model_count + result.setting_count) * 8,
         "Sequence reference tables are not the declared contiguous source prefix");
    // Studio follows the filename, padded with zeros to the Studio allocation's own alignment (derived
    // from its page offset, not a fixed packer constant).
    {
        const U name_end = named + U(name.size()) + 1, offset = studio - begin;
        if (studio < name_end || !offset)
            throw Error("Sequence Studio allocation overlaps its filename: " + std::string(name));
        const U gap = studio - name_end, alignment = offset & (~offset + 1);
        auto padding = v.slice(name_end, gap).bytes;
        if (gap >= alignment || !std::all_of(padding.begin(), padding.end(), [](std::uint8_t b) { return !b; }))
            throw Error("Sequence Studio allocation is not the zero-padded aligned successor of its filename: " +
                        std::string(name) + " (gap " + std::to_string(gap) + ", alignment " +
                        std::to_string(alignment) + ")");
    }
    for (U field : metadata.pointing_at(p, page))
    {
        auto target = pointer(p, field, 1);
        if (target >= result.generic && target < studio + result.studio.size)
            need(field >= h && field - h < 48, "Sequence typed allocation has a foreign incoming PagePtr owner");
    }
    auto sv = v.slice(studio, result.studio.size);
    auto events = sv.u32(24), event_offset = sv.u32(28);
    need(event_offset <= sv.size() && U(events) * 272 <= sv.size() - event_offset,
         "Sequence event table exceeds owned Studio data");
    return result;
}
// The options of a sequence event (mstudioevent_t: 272 bytes, options[256] at +12) are words, and an event that uses
// an asset names it by its path as 1 of them.
constexpr U event_stride = 272, event_options = 12, event_options_size = 256;
// Calls use(offset of the options, options) for every event of a sequence.
template <class Use> void each_event(View studio, Use &&use)
{
    const U count = studio.u32(24), table = studio.u32(28);
    need(table <= studio.size() && count <= (studio.size() - table) / event_stride,
         "Sequence event table exceeds its Studio data");
    for (U i = 0; i < count; ++i)
    {
        const U at = table + i * event_stride + event_options;
        const auto field = studio.slice(at, event_options_size).bytes;
        const auto end = std::find(field.begin(), field.end(), std::uint8_t(0));
        use(at, std::string(field.begin(), end));
    }
}
// Calls use(first, length) for every word of the options; a word may stand in quotes.
template <class Use> void each_word(std::string_view options, Use &&use)
{
    constexpr std::string_view breaks = " \t\r\n\"";
    for (auto at = options.find_first_not_of(breaks); at != options.npos;)
    {
        const auto end = std::min(options.find_first_of(breaks, at), options.size());
        use(at, end - at);
        at = options.find_first_not_of(breaks, end);
    }
}
// The asset types an isolation writes, with the only version and header size it knows of each.
bool isolated_type(const Asset &a)
{
    struct Row
    {
        std::string_view type;
        unsigned version, header;
    };
    static constexpr Row rows[] = {{"mdl_", 10, 120}, {"matl", 15, 256}, {"txtr", 8, 56}, {"shds", 11, 64},
                                   {"shdr", 12, 32},  {"arig", 4, 40},   {"aseq", 7, 48}, {"txan", 1, 24},
                                   {"stgs", 1, 72},   {"stlt", 0, 72}};
    return std::any_of(std::begin(rows), std::end(rows), [&](const Row &row) {
        return a.type == row.type && a.version == row.version && a.header.size == row.header;
    });
}
// Types whose assets other files and scripts find by their shipped name, so a packed copy keeps it.
bool keeps_name(std::string_view type)
{
    return type == "aseq" || type == "stgs" || type == "stlt";
}

struct RevisionProfile
{
    const MapAssetIsolationResult *base{};
    std::map<U, Node> replacements;
    std::map<std::pair<std::size_t, U>, std::size_t> retained;
    std::vector<std::string> original_hashes;
};
struct Builder
{
    std::span<const Package> packages;
    const MapAssetIsolationOptions &o;
    const RevisionProfile *revision{};
    // Set by a caller that times the parts of graph(); null otherwise.
    PhaseClock *clock{};
    Layouts layouts;
    std::vector<std::string> source_hashes;
    std::vector<Node> nodes;
    std::map<std::pair<std::size_t, U>, std::size_t> selected;
    std::vector<Block> blocks;
    std::map<Key, std::size_t> block_index;
    std::vector<std::size_t> heads, cpus;
    std::map<Key, std::size_t> strings;
    std::map<std::pair<Key, std::string>, std::size_t> private_strings;
    std::map<Key, std::pair<unsigned, U>> pointer_overrides;
    std::set<Key> allowed_pointers, allowed_guids;
    // Source GUID/pointer fields a static-prop model version does not write (its animation tables).
    std::set<Key> dropped;
    // Pointer fields that are null in the source but point at a block RUT writes (field -> block index).
    std::map<Key, std::size_t> synthetic_pointers;
    std::map<std::pair<std::size_t, U>, U> remap;
    // Patched GUID fields (material_patches): source field -> replacement source GUID.
    std::map<Key, U> guid_overrides;
    // Model streams read while the graph is built, handed to add_stream so each is read once.
    std::map<std::pair<std::size_t, U>, Bytes> model_streams;
    std::map<std::pair<std::size_t, U>, Bytes> mesh_ahead; // mesh streams read before the walk reached their model
    std::vector<std::string> warnings, notes;
    // Sequences written with the root rotation they lost, by source package and GUID.
    struct RootRotation
    {
        unsigned bones{}, root{};
        std::array<float, 4> rotation{};
        bool operator==(const RootRotation &) const = default;
    };
    std::map<std::pair<std::size_t, U>, RootRotation> root_rotations;
    std::shared_ptr<const LoadedGuidIndex> guid_index;
    std::vector<MapAssetPrivateIdentity> identities;
    std::vector<std::string> identity_hashes;
    std::vector<U> mandatory, optional;
    // The STARPAK images. They are empty while the blocks are collected: collect_all allocates each once, at its full
    // size, when the place of every stream is known.
    Bytes stream, optstream;
    std::vector<std::pair<U, U>> stream_chunks, opt_chunks;
    // Where the next streamed allocation starts in each image (0: the image has none yet).
    U stream_end{}, optstream_end{};
    // Streams nothing looks at while the blocks are collected: their place is taken in order, their bytes read together.
    struct PendingStream
    {
        std::size_t package{};
        const Asset *asset{};
        U count{}, at{};
        bool optional{};
    };
    std::vector<PendingStream> pending_streams;
    // What collect() needs from a node that depends on nothing but the source packages. prepare() works it out for
    // every node on all workers; collect() takes each result, or meets its failure, where it always did.
    struct Prepared
    {
        std::exception_ptr error;
        std::optional<SequenceAllocation> sequence;
        std::optional<ExportResult> rig;
        std::optional<std::string> blocker;
    };
    std::vector<Prepared> prepared; // by node
    // Streams that had to be read while the blocks were collected, kept until their image is allocated.
    struct PlacedStream
    {
        Bytes bytes;
        U at{};
        bool optional{};
    };
    std::vector<PlacedStream> placed_streams;
    // What an asset that cannot be packed takes with it (MapAssetIsolationOptions::dropped): the asset of each root,
    // which asset uses which, the blocks each asset asked for in that order, and the assets that failed with the reason.
    struct Link
    {
        std::size_t user{}, used{};
        bool registered{}; // a GUID field, which the engine waits for; otherwise a path in an event
    };
    std::vector<std::pair<MapAssetRoot, std::size_t>> root_nodes;
    std::vector<Link> links;
    std::vector<std::vector<std::size_t>> touched;
    std::map<std::size_t, std::string> failed;
    std::vector<std::string> unread; // by package: why it cannot be read
    // Warnings and notes about 1 asset, kept only while that asset is packed.
    std::vector<std::pair<std::pair<std::size_t, U>, std::string>> asset_warnings, asset_notes;
    Builder(std::span<const Package> p, const MapAssetIsolationOptions &v, const RevisionProfile *r = nullptr)
        : packages(p), o(v), revision(r)
    {
    }
    void check()
    {
        if (o.cancel && o.cancel->load())
            throw Error("Asset isolation cancelled");
    }
    // A model root placed only as a static prop whose Studio header lacks STUDIOHDR_FLAGS_STATIC_PROP is
    // written as its static-prop version (see MapAssetIsolationOptions::static_prop_models).
    bool static_version(Node n) const
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        if (a.type != "mdl_" || !o.static_prop_models.contains(a.guid) || (revision && n.package == 0))
            return false;
        auto studio = native_model_studio_bytes(p, a);
        need(studio.size() >= 548, "Static-prop model Studio header is truncated");
        return (View{studio}.u32(156) & 0x10) == 0;
    }
    // Its rig (+56, count +64) and sequence (+104, count +100) GUID tables are not written.
    void drop_animation(Node n)
    {
        const auto &p = packages[n.package];
        const auto h = p.assets[n.asset].header.offset;
        auto v = p.view();
        for (auto [field, count] : {std::pair<U, U>{h + 56, v.u32(h + 64)}, std::pair<U, U>{h + 104, v.u32(h + 100)}})
        {
            dropped.insert({n.package, field});
            if (!count)
                continue;
            need(count <= layouts[n.package].guids.at(n.asset).size(), "Animation references exceed registered GUIDs");
            auto table = pointer(p, field, count * 8);
            for (U j = 0; j < count; ++j)
                dropped.insert({n.package, table + j * 8});
        }
    }
    // Static-prop draws bind a rigid vertex layout and supply no bone palette. Native rigid VGs carry no
    // blend weight/index attribute (mesh flags 0x1000/0x4000), no extra or legacy weights and no bone
    // remap, so a skinned model's static version is rewritten to that form: every LOD mesh keeps its
    // bind-pose model-space attributes and loses only the 8-byte blend block that follows the position.
    static void bind_vg_to_root(Bytes &vg)
    {
        View v{vg};
        v.require(0, 224);
        need(v.u32(0) == 0x47567430 && v.u32(4) == 1, "Static-prop model VG is not VG revision 1");
        const U size = vg.size();
        auto table = [&](U field, U stride) {
            U at = v.u64(field), count = v.u64(field + 8);
            need(at <= size && count <= (size - at) / stride, "Static-prop model VG table exceeds VG");
            return std::pair<U, U>{at, count};
        };
        table(16, 1); // bone remap
        const auto [meshes, nmesh] = table(32, 72);
        const auto [vertices, nbytes] = table(64, 1);
        struct Range
        {
            U at, count, stride, drop;
        };
        std::map<U, Range> ranges; // by source vertex byte offset
        for (U m = 0; m < nmesh; ++m)
        {
            const U p = meshes + m * 72, flags = v.u64(p);
            const U vo = v.u32(p + 8), stride = v.u32(p + 12), nv = v.u32(p + 16);
            if (!nv)
                continue;
            const bool weighted = flags & 0x1000;
            need(weighted == bool(flags & 0x4000), "Static-prop model VG mesh has unpaired blend weight/index flags");
            const U position = (flags & 3) == 2 ? 8 : (flags & 3) == 1 ? 12 : 0;
            need(!weighted || (position && stride >= position + 8), "Static-prop model VG mesh blend layout unsupported");
            need(vo <= nbytes && stride && nv <= (nbytes - vo) / stride, "Static-prop model VG mesh vertices exceed VG");
            Range r{vo, nv, stride, weighted ? position : U(0)};
            auto [it, fresh] = ranges.emplace(vo, r);
            need(fresh || (it->second.count == nv && it->second.stride == stride && it->second.drop == r.drop),
                 "Static-prop model VG meshes share vertices with different layouts");
        }
        // Repack the vertex table in source order (native VGs place mesh vertices back to back).
        Bytes packed;
        std::map<U, U> moved;
        U end = 0;
        for (const auto &[vo, r] : ranges)
        {
            need(vo >= end, "Static-prop model VG mesh vertex ranges overlap");
            end = vo + r.count * r.stride;
            moved[vo] = packed.size();
            for (U j = 0; j < r.count; ++j)
            {
                auto src = vg.begin() + std::ptrdiff_t(vertices + vo + j * r.stride);
                if (r.drop)
                {
                    packed.insert(packed.end(), src, src + std::ptrdiff_t(r.drop));
                    packed.insert(packed.end(), src + std::ptrdiff_t(r.drop + 8), src + std::ptrdiff_t(r.stride));
                }
                else
                    packed.insert(packed.end(), src, src + std::ptrdiff_t(r.stride));
            }
        }
        std::fill(vg.begin() + std::ptrdiff_t(vertices), vg.begin() + std::ptrdiff_t(vertices + nbytes), std::uint8_t{0});
        std::copy(packed.begin(), packed.end(), vg.begin() + std::ptrdiff_t(vertices));
        put(vg, 72, packed.size(), 8);
        for (U m = 0; m < nmesh; ++m)
        {
            const U p = meshes + m * 72, flags = v.u64(p);
            if (v.u32(p + 16))
            {
                put(vg, p + 8, moved.at(v.u32(p + 8)));
                if (flags & 0x1000)
                    put(vg, p + 12, v.u32(p + 12) - 8);
            }
            put(vg, p, flags & ~U(0x5000), 8);
            for (U field : {U(24), U(28), U(40), U(44)}) // extra and legacy weight spans
                put(vg, p + field, 0);
        }
        for (U field : {U(24), U(88), U(136)}) // bone remap, extra and legacy weight counts
            put(vg, field, 0, 8);
    }
    // Families of the vertex formats a model's meshes are written with (all LODs); empty without mesh data.
    std::set<unsigned> geometry_families(Node n)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const auto v = p.view();
        const U h = a.header.offset;
        std::set<unsigned> out;
        const bool rigid = static_version(n); // bind_vg_to_root drops the weights
        const auto read = [&](View vg) {
            vg.require(0, 224);
            need(vg.u32(0) == 0x47567430 && vg.u32(4) == 1, "Model VG is not VG revision 1");
            const U at = vg.u64(32), count = vg.u64(40);
            need(at <= vg.size() && count <= (vg.size() - at) / 72, "Model VG mesh table exceeds VG");
            for (U m = 0; m < count; ++m)
                if (vg.u32(at + m * 72 + 16))
                    out.insert(mesh_family(vg.u64(at + m * 72) & (rigid ? ~U(0x5000) : ~U(0))));
        };
        if (registered(n.package, h + 48))
        {
            const auto at = pointer(p, h + 48, 224);
            read(v.slice(at, v.u32(at + 12)));
        }
        else if (const U length = v.u32(h + 72); length && a.streaming_offset != UINT64_MAX && o.read_stream)
        {
            auto &bytes = model_streams[{n.package, a.guid}];
            if (const auto ahead = mesh_ahead.find({n.package, a.guid}); ahead != mesh_ahead.end())
            {
                bytes = std::move(ahead->second);
                mesh_ahead.erase(ahead);
            }
            else
                bytes = o.read_stream(n.package, a, length, false);
            read(View{bytes});
        }
        return out;
    }
    // The length of the mesh stream geometry_families() reads for a model the closure walk binds; 0 when it reads none.
    U mesh_stream_length(Node n) const
    {
        if (!unread[n.package].empty())
            return 0; // the walk refuses every asset of a package that cannot be read
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        // Only a model of the admitted profile has these fields; the walk refuses any other when it reaches it.
        if (a.type != "mdl_" || a.version != 10 || a.header.size != 120 || (revision && n.package == 0) ||
            !o.read_stream || a.streaming_offset == UINT64_MAX || registered(n.package, a.header.offset + 48))
            return 0;
        return p.view().u32(a.header.offset + 72);
    }
    // The closure walk reads the mesh stream of every model it binds, one model after another. The nodes known when it
    // gets here are read together instead, each stream by its own worker, and geometry_families() takes them from
    // mesh_ahead. A read that fails here is left to the walk, which meets the same failure at the model it belongs to.
    // Returns the node count read ahead.
    std::size_t read_mesh_streams(std::size_t from)
    {
        const auto until = nodes.size();
        std::vector<Bytes> streams(until - from);
        ParallelOptions reading;
        reading.cancel = o.cancel;
        map_parallel_for(streams.size(), reading, [&](std::size_t i) {
            try
            {
                const auto n = nodes[from + i];
                if (const auto length = mesh_stream_length(n))
                    streams[i] = o.read_stream(n.package, packages[n.package].assets[n.asset], length, false);
            }
            catch (...)
            {
            }
        });
        for (std::size_t i = 0; i < streams.size(); ++i)
            if (!streams[i].empty())
            {
                const auto n = nodes[from + i];
                mesh_ahead[{n.package, packages[n.package].assets[n.asset].guid}] = std::move(streams[i]);
            }
        return until;
    }
    // The loaded material of the same name on the other side (rigid/skinned): the same lighting kind first, then the
    // families of the vertex formats. 0 when there is none.
    U matching_material(const Asset &material, unsigned family, const std::set<unsigned> &geometry)
    {
        const auto name = lower(material.name);
        const auto suffix = "_" + std::string(material_families[family]) + ".rpak";
        if (!name.ends_with(suffix))
            return 0;
        std::vector<unsigned> order{family >= 3 ? family - 3 : family + 3};
        order.insert(order.end(), geometry.begin(), geometry.end());
        if (!guid_index)
            guid_index = loaded_guid_index(packages);
        for (const auto wanted : order)
        {
            const auto sibling = string_to_guid(name.substr(0, name.size() - suffix.size()) + "_" +
                                                std::string(material_families[wanted]) + ".rpak");
            const auto refs = guid_index->find(sibling);
            const auto chosen = canonical_provider(packages, refs);
            if (chosen == SIZE_MAX)
                continue;
            const auto &provider = packages[refs[chosen].first];
            const auto &found = provider.assets[refs[chosen].second];
            if (found.type == "matl" && found.version == material.version && material_family(provider, found) == wanted)
                return sibling;
        }
        return 0;
    }
    // Whether the static-prop version of a model lacks a rigid material (models_without_static_materials).
    bool lacks_static_material(U guid)
    {
        const auto n = resolve(0, guid);
        if (!static_version(n))
            return false;
        const auto &p = packages[n.package];
        if (layouts[n.package].guids.empty())
        {
            // Read once for every builder (shared_layout): the models are judged side by side, each with its own.
            need(p.format == "rpak" && p.version == 8 && p.storage, "Isolation requires normalized RPAK8 snapshots");
            layouts.held[n.package] = shared_layout(p, p.storage->sha256());
        }
        const auto studio = native_model_studio_bytes(p, p.assets[n.asset]);
        const View sv{studio};
        const U count = sv.u32(208), start = sv.u32(212);
        need(start <= studio.size() && count * 12 <= studio.size() - start, "Model material rows exceed Studio data");
        std::set<unsigned> geometry;
        for (U j = 0; j < count; ++j)
        {
            const U row = sv.u64(start + j * 12 + 4);
            if (!row)
                continue;
            const auto target = resolve(n.package, row);
            const auto &material = packages[target.package].assets[target.asset];
            const auto family = material_family(packages[target.package], material);
            if (family < 3 || family >= model_families || matching_material(material, family, {}))
                continue;
            // The mesh data is read only for a material without its direct counterpart.
            if (geometry.empty())
            {
                geometry = geometry_families(n);
                model_streams.clear();
                if (geometry.empty())
                    return false;
            }
            if (!matching_material(material, family, geometry))
                return true;
        }
        return false;
    }
    // Skinned meshes draw with skinned materials and rigid meshes with rigid ones. A row on the other side
    // (skinned material on a model written as its static version, or a wrong reference in the source) takes the
    // material of the same name made for the meshes, when a loaded package has it.
    void bind_model_materials(Node n)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const auto geometry = geometry_families(n);
        if (geometry.empty())
            return;
        const auto studio = native_model_studio_bytes(p, a);
        const View sv{studio};
        need(studio.size() >= 548, "Model Studio header is truncated");
        const U count = sv.u32(208), start = sv.u32(212);
        need(start <= studio.size() && count * 12 <= studio.size() - start, "Model material rows exceed Studio data");
        const U base = pointer(p, a.header.offset, studio.size());
        std::set<U> reported;
        for (U j = 0; j < count; ++j)
        {
            const U row = start + j * 12 + 4, guid = sv.u64(row);
            if (!guid)
                continue; // a slot without a material
            const auto target = resolve(n.package, guid);
            const auto &material = packages[target.package].assets[target.asset];
            const auto family = material_family(packages[target.package], material);
            const bool skinned = family >= 3;
            if (family >= model_families || std::any_of(geometry.begin(), geometry.end(),
                                                        [&](unsigned x) { return (x >= 3) == skinned; }))
                continue;
            const U replacement = matching_material(material, family, geometry);
            if (!replacement)
            {
                if (reported.insert(guid).second)
                    asset_warnings.push_back(
                        {{n.package, a.guid},
                         "Model \"" + a.name + "\" has " + (skinned ? "rigid" : "skinned") +
                             " meshes, but its material \"" + material.name + "\" is made for " +
                             (skinned ? "skinned" : "rigid") +
                             " ones and no loaded package has the matching version, so it can look wrong in "
                             "game. Fix: load the package that has it, or place the model as another class."});
                continue;
            }
            const auto &fields = layouts[n.package].guids[n.asset];
            need(std::find(fields.begin(), fields.end(), base + row) != fields.end(),
                 "Model material reference is not a relocated GUID field");
            guid_overrides[{n.package, base + row}] = replacement;
        }
    }
    U source_u64(std::size_t pi, U field) const
    {
        auto it = guid_overrides.find({pi, field});
        return it == guid_overrides.end() ? packages[pi].view().u64(field) : it->second;
    }
    const MapAssetMaterialPatch *patch_for(const Asset &a) const
    {
        for (const auto &patch : o.material_patches)
            if (patch.material == a.guid && a.type == "matl")
                return &patch;
        return nullptr;
    }
    const MapAssetTextureContent *content_for(const Asset &a) const
    {
        for (const auto &content : o.texture_contents)
            if (content.texture == a.guid && a.type == "txtr")
                return &content;
        return nullptr;
    }
    // Header and resident allocation of a texture written with other texels (texture_contents).
    void replace_texture(std::size_t i, const MapAssetTextureContent &content)
    {
        const auto n = nodes[i];
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const U h = a.header.offset;
        auto v = p.view();
        need(v.u16(h + 20) <= 1 && v.u8(h + 30) <= 1 && v.u8(h + 31) == 0,
             "Replacement texels need a plain 2D texture");
        need(!content.mips.empty() && content.mips.size() <= UINT8_MAX, "Replacement texture has no valid mip chain");
        Bytes resident; // native order: smallest mip first, each aligned to 16 bytes
        for (std::size_t mip = content.mips.size(); mip-- > 0;)
        {
            const U w = std::max(1u, unsigned(v.u16(h + 16)) >> mip), ht = std::max(1u, unsigned(v.u16(h + 18)) >> mip);
            need(content.mips[mip].size() == w * ht * 4, "Replacement mip size differs from the texture");
            append(resident, content.mips[mip]);
            resident.resize((resident.size() + 15) & ~std::size_t(15));
        }
        need(resident.size() <= UINT32_MAX, "Replacement texture exceeds the native size field");
        auto &head = blocks[heads[i]].bytes;
        put(head, 22, content.srgb ? 32u : 31u, 2); // native R8G8B8A8_UNORM_SRGB / R8G8B8A8_UNORM
        put(head, 24, resident.size());
        put(head, 29, 0, 1);
        put(head, 33, content.mips.size(), 1);
        put(head, 34, 0, 1);
        need(texture_allocations(View{head}, 0)[0] == resident.size(), "Replacement texture allocation is inconsistent");
        // The page class of the source's own resident texels; a fully streamed source has none, so it takes the
        // class native packs give client CPU data released after load (CPU 0x1 | TEMP 0x2 | CLIENT 0x40).
        unsigned flags = 0x43u, align = 16;
        if (a.data.offset)
        {
            const auto page = page_of(p, a.data.offset, 1);
            flags = layouts[n.package].flags[page];
            align = std::max(align, unsigned(layouts[n.package].align[page]));
        }
        need(blocks.size() < UINT16_MAX, "Output page count exceeds native field");
        blocks.push_back({{n.package, h}, 0, std::move(resident), flags, align});
        cpus[i] = touch(blocks.size() - 1);
    }
    // Texture-table overrides of a patched material; every replaced slot must be a relocated GUID field.
    void apply_patch(Node n)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const auto *patch = patch_for(a);
        if (!patch)
            return;
        auto v = p.view();
        U h = a.header.offset;
        auto at = pointer(p, h + 96, 0), end = pointer(p, h + 104, 0);
        need(end >= at && (end - at) % 8 == 0, "Material handle table extent unsupported");
        const auto &fields = layouts[n.package].guids[n.asset];
        for (auto [slot, guid] : patch->textures)
        {
            need(U(slot) < (end - at) / 8, "Material patch texture slot is outside the template's texture table");
            auto field = at + U(slot) * 8;
            need(std::find(fields.begin(), fields.end(), field) != fields.end(),
                 "Material patch texture slot " + std::to_string(slot) + " is not a relocated GUID field");
            if (guid)
            {
                auto t = resolve(n.package, guid);
                need(packages[t.package].assets[t.asset].type == "txtr", "Material patch texture is not a texture");
            }
            else
                need(v.u64(field) == 0, "Material patch cannot clear a relocated texture slot");
            guid_overrides[{n.package, field}] = guid;
        }
    }
    bool registered(std::size_t p, U field) const
    {
        return std::binary_search(layouts[p].pointers.begin(), layouts[p].pointers.end(), field);
    }
    // Notes that the asset being collected uses a block.
    std::size_t touch(std::size_t index)
    {
        if (!touched.empty())
            touched.back().push_back(index);
        return index;
    }
    std::size_t block(std::size_t pi, U at, U size)
    {
        check();
        need(size && size <= UINT32_MAX, "Invalid isolation page size");
        auto &p = packages[pi];
        auto page = page_of(p, at, size);
        auto key = Key{pi, at};
        auto it = block_index.lower_bound(key);
        if (it != block_index.end() && it->first == key)
        {
            need(blocks[it->second].source_size == size, "Overlapping typed blocks have conflicting extents");
            return touch(it->second);
        }
        if (it != block_index.end() && it->first.package == pi)
            need(size <= it->first.offset - at, "Typed block overlaps another admitted allocation");
        if (it != block_index.begin())
        {
            auto prior = std::prev(it);
            if (prior->first.package == pi)
                need(prior->first.offset + blocks[prior->second].source_size <= at,
                     "Typed block overlaps another admitted allocation");
        }
        need(blocks.size() < UINT16_MAX, "Output page count exceeds native field");
        auto s = p.view().slice(at, size).bytes;
        Block b{{pi, at}, size, Bytes(s.begin(), s.end()), layouts[pi].flags[page], layouts[pi].align[page]};
        blocks.push_back(std::move(b));
        block_index.emplace(key, blocks.size() - 1);
        return touch(blocks.size() - 1);
    }
    std::size_t text(std::size_t pi, U field, const std::string *replacement = nullptr)
    {
        need(registered(pi, field), "Required source string pointer is not registered");
        allowed_pointers.insert({pi, field});
        auto &p = packages[pi];
        auto at = pointer(p, field, 1);
        auto page = page_of(p, at, 1);
        auto n = p.view().cstring(at, std::size_t(p.segments[page].file_offset + p.segments[page].size - at));
        auto k = Key{pi, at};
        if (replacement && *replacement == n)
            replacement = nullptr;
        if (replacement)
        {
            auto cache_key = std::pair(k, *replacement);
            auto it = private_strings.find(cache_key);
            std::size_t index;
            if (it != private_strings.end())
                index = it->second;
            else
            {
                auto bytes = string_bytes(*replacement);
                need(blocks.size() < UINT16_MAX, "Output page count exceeds native field");
                index = blocks.size();
                blocks.push_back({{pi, at}, 0, std::move(bytes), layouts[pi].flags[page], 1});
                private_strings.emplace(std::move(cache_key), index);
            }
            pointer_overrides[{pi, field}] = {unsigned(index), 0};
            return touch(index);
        }
        auto it = strings.find(k);
        if (it != strings.end())
            return touch(it->second);
        auto index = block(pi, at, n.size() + 1);
        strings.emplace(k, index);
        return index;
    }

    void pointed(std::size_t pi, U field, U size)
    {
        if (registered(pi, field))
        {
            allowed_pointers.insert({pi, field});
            need(size > 0, "Registered nonempty pointer has zero typed extent");
            block(pi, pointer(packages[pi], field, size), size);
        }
        else
            need(packages[pi].view().u64(field) == 0 || packages[pi].view().u32(field) == UINT32_MAX,
                 "Unregistered nonnull source pointer refused");
    }
    Node resolve(std::size_t owner, U guid)
    {
        if (revision)
        {
            auto it = revision->replacements.find(guid);
            if (it != revision->replacements.end())
                return it->second;
        }
        // Shared per-package-set GUID index; copies of one GUID in several loaded packages are
        // one asset, resolved to the shared canonical copy (the same rule as the map pipeline); shaders
        // resolve to the copy the requesting package's materials were made for.
        if (!guid_index)
            guid_index = loaded_guid_index(packages);
        const auto refs = guid_index->find(guid);
        const auto chosen = dependency_provider(packages, refs, owner);
        if (chosen == SIZE_MAX)
            throw Error("Isolation dependency provider is missing: " + hex64(guid));
        return {refs[chosen].first, refs[chosen].second};
    }
    std::size_t select(Node n)
    {
        auto &a = packages[n.package].assets[n.asset];
        auto key = std::pair(n.package, a.guid);
        if (const auto known = selected.find(key); known != selected.end())
            return known->second;
        need(nodes.size() < INT32_MAX, "Isolation asset count exceeds native field");
        selected[key] = nodes.size();
        nodes.push_back(n);
        return nodes.size() - 1;
    }
    // Runs the work on 1 asset. A caller that takes the roots that cannot be packed
    // (MapAssetIsolationOptions::dropped) has the failure noted and the work goes on with the next asset;
    // drop_failed() then takes it out. Any other failure, and a cancelled one, ends the isolation.
    template <class Work> void on_asset(std::size_t i, Work &&work)
    {
        if (!o.dropped)
        {
            work();
            return;
        }
        if (failed.contains(i))
            return;
        try
        {
            work();
        }
        catch (const std::bad_alloc &)
        {
            throw;
        }
        catch (const std::exception &problem)
        {
            check();
            failed.emplace(i, problem.what());
        }
    }
    void readable(Node n) const
    {
        need(unread[n.package].empty(), unread[n.package]);
    }
    // Takes the assets that failed out, with every root whose closure needs one of them and everything only those
    // roots needed. What stays is in the order an isolation without those roots gives it. False when nothing failed.
    bool drop_failed()
    {
        if (failed.empty())
            return false;
        std::vector<std::vector<std::size_t>> uses(nodes.size()), users(nodes.size());
        for (const auto &link : links)
        {
            uses[link.user].push_back(link.used);
            users[link.used].push_back(link.user);
        }
        std::vector<char> doomed(nodes.size(), 0);
        std::vector<std::size_t> open;
        for (const auto &[i, why] : failed)
        {
            doomed[i] = 1;
            open.push_back(i);
        }
        while (!open.empty())
        {
            const auto i = open.back();
            open.pop_back();
            for (const auto user : users[i])
                if (!doomed[user])
                {
                    doomed[user] = 1;
                    open.push_back(user);
                }
        }
        const auto reason = [&](std::size_t root) {
            std::string text;
            std::vector<std::size_t> way{root};
            std::set<std::size_t> seen{root};
            for (std::size_t at = 0; at < way.size(); ++at)
            {
                const auto i = way[at];
                if (const auto why = failed.find(i); why != failed.end())
                {
                    const auto &a = packages[nodes[i].package].assets[nodes[i].asset];
                    text += (text.empty() ? "" : "; ") +
                            (i == root ? "" : "its " + a.type + " \"" + (a.name.empty() ? hex64(a.guid) : a.name) + "\": ") +
                            why->second;
                }
                for (const auto used : uses[i])
                    if (doomed[used] && seen.insert(used).second)
                        way.push_back(used);
            }
            return text;
        };
        std::vector<std::size_t> moved(nodes.size(), SIZE_MAX), order;
        const auto take = [&](std::size_t i) {
            if (moved[i] == SIZE_MAX)
            {
                moved[i] = order.size();
                order.push_back(i);
            }
            return moved[i];
        };
        std::vector<std::pair<MapAssetRoot, std::size_t>> kept_roots;
        for (const auto &[root, i] : root_nodes)
            if (doomed[i])
                o.dropped->push_back({root, reason(i)});
            else
                kept_roots.emplace_back(root, take(i));
        for (std::size_t at = 0; at < order.size(); ++at)
            for (const auto used : uses[order[at]])
                take(used);
        root_nodes = std::move(kept_roots);
        failed.clear();
        const auto keep = [&](auto &rows) {
            if (rows.empty())
                return;
            std::remove_reference_t<decltype(rows)> next;
            next.reserve(order.size());
            for (const auto i : order)
                next.push_back(std::move(rows[i]));
            rows = std::move(next);
        };
        keep(nodes);
        keep(identities);
        keep(identity_hashes);
        keep(heads);
        keep(cpus);
        keep(mandatory);
        keep(optional);
        keep(touched);
        std::erase_if(links, [&](const Link &link) { return moved[link.user] == SIZE_MAX; });
        for (auto &link : links)
            link = {moved[link.user], moved[link.used], link.registered};
        selected.clear();
        for (std::size_t i = 0; i < nodes.size(); ++i)
            selected.emplace(std::pair{nodes[i].package, packages[nodes[i].package].assets[nodes[i].asset].guid}, i);
        const auto gone = [&](const auto &row) { return !selected.contains(row.first); };
        std::erase_if(remap, gone);
        std::erase_if(root_rotations, gone);
        std::erase_if(model_streams, gone);
        drop_blocks();
        drop_streams(false);
        drop_streams(true);
        return true;
    }
    // Keeps the blocks the packed assets use, in the order they first asked for them.
    void drop_blocks()
    {
        std::vector<std::size_t> moved(blocks.size(), SIZE_MAX);
        std::vector<Block> kept;
        for (auto &asset : touched)
            for (auto &index : asset)
            {
                if (moved[index] == SIZE_MAX)
                {
                    moved[index] = kept.size();
                    kept.push_back(std::move(blocks[index]));
                }
                index = moved[index];
            }
        blocks = std::move(kept);
        for (auto *rows : {&heads, &cpus})
            for (auto &index : *rows)
                if (index != SIZE_MAX)
                    index = moved[index];
        for (auto *rows : {&block_index, &synthetic_pointers})
        {
            std::erase_if(*rows, [&](const auto &row) { return moved[row.second] == SIZE_MAX; });
            for (auto &[key, index] : *rows)
                index = moved[index];
        }
        std::erase_if(pointer_overrides, [&](const auto &row) { return moved[row.second.first] == SIZE_MAX; });
        for (auto &[key, target] : pointer_overrides)
            target.first = unsigned(moved[target.first]);
        strings.clear();
        private_strings.clear();
    }
    void drop_streams(bool opt)
    {
        auto &bytes = opt ? optstream : stream;
        auto &chunks = opt ? opt_chunks : stream_chunks;
        auto &end = opt ? optstream_end : stream_end;
        if (!end)
            return;
        const std::map<U, U> sizes(chunks.begin(), chunks.end());
        std::map<U, U> moved;
        // Until collect_all has allocated the image a stream is only a place, and only the places move. After that
        // (a stream that could not be read) the bytes move with them.
        const bool allocated = !bytes.empty();
        Bytes kept;
        chunks.clear();
        end = 0;
        for (auto &place : opt ? optional : mandatory)
        {
            if (place == UINT64_MAX)
                continue;
            const U at = end ? end : 4096, size = sizes.at(place);
            if (allocated)
            {
                if (kept.empty())
                    kept.assign(bytes.begin(), bytes.begin() + 4096);
                kept.insert(kept.end(), bytes.begin() + std::ptrdiff_t(place),
                            bytes.begin() + std::ptrdiff_t(place + size));
            }
            chunks.push_back({at, size});
            moved.emplace(place, at);
            place = at;
            end = at + size;
        }
        if (allocated)
            bytes = std::move(kept);
        const auto gone = [&](const auto &p) { return p.optional == opt && !moved.contains(p.at); };
        std::erase_if(pending_streams, gone);
        std::erase_if(placed_streams, gone);
        for (auto &p : pending_streams)
            if (p.optional == opt)
                p.at = moved.at(p.at);
        for (auto &p : placed_streams)
            if (p.optional == opt)
                p.at = moved.at(p.at);
    }
    // Takes back what an asset that failed had begun: it is the last one collected, so its new blocks are at the end.
    void forget(std::size_t i, std::size_t first)
    {
        const auto fresh = [&](const auto &row) { return row.second >= first; };
        std::erase_if(block_index, fresh);
        std::erase_if(synthetic_pointers, fresh);
        std::erase_if(strings, fresh);
        std::erase_if(private_strings, fresh);
        std::erase_if(pointer_overrides, [&](const auto &row) { return row.second.first >= first; });
        blocks.erase(blocks.begin() + std::ptrdiff_t(first), blocks.end());
        touched[i].clear();
        heads.resize(i);
        cpus.resize(i);
        mandatory.resize(i);
        optional.resize(i);
        heads.push_back(SIZE_MAX);
        cpus.push_back(SIZE_MAX);
        mandatory.push_back(UINT64_MAX);
        optional.push_back(UINT64_MAX);
    }
    // The engine loads an asset after everything its GUID fields name, so assets that need each other never load.
    void refuse_cycles()
    {
        std::vector<char> gone(nodes.size(), 0);
        for (const bool users : {false, true}) // first those that wait for nothing left, then those nothing waits for
        {
            std::vector<std::vector<std::size_t>> next(nodes.size());
            std::vector<std::size_t> waits(nodes.size(), 0), open;
            for (const auto &link : links)
                if (link.registered && link.user != link.used && !gone[link.user] && !gone[link.used])
                {
                    next[users ? link.user : link.used].push_back(users ? link.used : link.user);
                    ++waits[users ? link.used : link.user];
                }
            for (std::size_t i = 0; i < nodes.size(); ++i)
                if (!gone[i] && !waits[i])
                    open.push_back(i);
            while (!open.empty())
            {
                const auto i = open.back();
                open.pop_back();
                gone[i] = 1;
                for (const auto other : next[i])
                    if (!--waits[other])
                        open.push_back(other);
            }
        }
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (!gone[i])
                failed.try_emplace(i, "it needs itself through the assets it uses, so the game could never load it");
    }
    // Checks each asset on its own for what finish() needs, so that a failure is known to be that asset's.
    void admit()
    {
        std::vector<std::string> problems(nodes.size());
        ParallelOptions checking;
        checking.cancel = o.cancel;
        map_parallel_for(nodes.size(), checking, [&](std::size_t i) {
            if (failed.contains(i))
                return;
            const auto n = nodes[i];
            try
            {
                U fields = 0;
                for (const U at : layouts[n.package].guids[n.asset])
                {
                    if (dropped.contains({n.package, at}))
                        continue;
                    (void)guid_target(n, at);
                    if (const auto value = source_u64(n.package, at); value && !o.external_references)
                        (void)private_guid(n.package, value);
                    ++fields;
                }
                need(fields <= UINT16_MAX, "Output asset GUID-use count exceeds native field");
                for (const auto index : touched[i])
                    if (const auto &b = blocks[index]; b.source_size)
                        each_pointer(b.source, index, [&](U at) {
                            const auto dst = locate({b.source.package, at}, 8);
                            if (!dropped.contains({b.source.package, at}))
                                (void)pointer_target(b.source.package, at, dst);
                        });
            }
            catch (const std::bad_alloc &)
            {
                throw;
            }
            catch (const std::exception &problem)
            {
                problems[i] = problem.what();
            }
        });
        check();
        for (std::size_t i = 0; i < nodes.size(); ++i)
            if (!problems[i].empty())
                failed.emplace(i, std::move(problems[i]));
    }
    // Until everything that stays stands without what was taken out.
    void drop_unpackable()
    {
        if (!o.dropped)
            return;
        do
            admit();
        while (drop_failed());
    }
    bool provided(U guid)
    {
        if (!guid_index)
            guid_index = loaded_guid_index(packages);
        return guid && !guid_index->find(guid).empty();
    }
    // The packed name of the asset a path in the data of a package names; null when it names none that is packed
    // under another name.
    const std::string *renamed(std::size_t package, std::string_view path)
    {
        const auto guid = string_to_guid(path);
        if (path.empty() || !provided(guid))
            return nullptr;
        const auto found = selected.find({resolve(package, guid).package, guid});
        return found == selected.end() || identities[found->second].private_guid == guid
                   ? nullptr
                   : &identities[found->second].private_name;
    }
    // The assets the events of a sequence name. A type the isolation does not write stays the game's own.
    std::vector<Node> event_assets(Node n)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const U studio = pointer(p, a.header.offset, 208);
        const auto &page = p.segments[p.view().u32(a.header.offset)];
        std::vector<Node> out;
        each_event(p.view().slice(studio, page.file_offset + page.size - studio), [&](U, const std::string &options) {
            each_word(options, [&](std::size_t at, std::size_t size) {
                const auto guid = string_to_guid(std::string_view(options).substr(at, size));
                if (!provided(guid))
                    return;
                const auto used = resolve(n.package, guid);
                if (isolated_type(packages[used.package].assets[used.asset]))
                    out.push_back(used);
            });
        });
        return out;
    }
    // Puts the packed names into the events of a sequence that name assets by their path.
    void rename_event_assets(Node n, Bytes &studio)
    {
        std::vector<std::pair<U, std::string>> changed;
        each_event(View{studio}, [&](U field, const std::string &options) {
            std::string text;
            std::size_t done = 0;
            each_word(options, [&](std::size_t at, std::size_t size) {
                if (const auto *name = renamed(n.package, std::string_view(options).substr(at, size)))
                {
                    text += options.substr(done, at - done) + *name;
                    done = at + size;
                }
            });
            if (!done)
                return;
            text += options.substr(done);
            need(text.size() < event_options_size,
                 "a sequence event does not fit its " + std::to_string(event_options_size) +
                     " bytes with the packed asset name: \"" + text + "\"");
            text.resize(event_options_size, '\0');
            changed.emplace_back(field, std::move(text));
        });
        for (const auto &[field, text] : changed)
            std::copy(text.begin(), text.end(), studio.begin() + std::ptrdiff_t(field));
    }
    // A settings layout (stlt) and the layouts of its arrays, which stand in 1 table of the same 72-byte headers.
    void collect_settings_layout(std::size_t pi, U h, const std::string *name = nullptr)
    {
        const auto &p = packages[pi];
        const auto v = p.view();
        text(pi, h, name);
        const U buckets = v.u32(h + 24), count = v.u32(h + 28);
        need(count <= buckets, "Settings layout has more fields than places for them");
        pointed(pi, h + 8, buckets * 8);
        pointed(pi, h + 16, count * 4);
        if (!count)
        {
            pointed(pi, h + 56, 0);
            pointed(pi, h + 64, 0);
            return;
        }
        const U fields = pointer(p, h + 8, buckets * 8), places = pointer(p, h + 16, count * 4),
                names = pointer(p, h + 56, 1);
        const auto &page = p.segments[v.u32(h + 56)];
        const U end = page.file_offset + page.size;
        U text_bytes = 0, layouts_used = 0;
        for (U i = 0; i < count; ++i)
        {
            const U place = v.u16(places + i * 4);
            need(place < buckets, "Settings layout field is outside its table");
            const U field = fields + place * 8;
            for (const U at : {U(v.u16(field + 2)), U(v.u16(places + i * 4 + 2))}) // its name and its help text
            {
                need(names + at < end, "Settings layout text exceeds its page");
                text_bytes = std::max(text_bytes, at + v.cstring(names + at, std::size_t(end - names - at)).size() + 1);
            }
            if (const auto type = v.u16(field); type == 8 || type == 9) // fixed and dynamic array
                layouts_used = std::max(layouts_used, U(v.u32(field + 4) >> 24) + 1);
        }
        pointed(pi, h + 56, text_bytes);
        const U inner = layouts_used ? pointer(p, h + 64, layouts_used * 72) : 0;
        need(!layouts_used || !block_index.contains({pi, inner}), "Settings layouts use 1 table of layouts twice");
        pointed(pi, h + 64, layouts_used * 72);
        for (U i = 0; i < layouts_used; ++i)
            collect_settings_layout(pi, inner + i * 72);
    }
    // Settings values (stgs): 1 buffer whose text values are pointers. The GUIDs of the assets the values name are
    // fields of their own beside it, which no pointer reaches.
    void collect_settings(Node n, const std::string &name)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const auto v = p.view();
        const U h = a.header.offset, size = v.u32(h + 56);
        need(!v.u32(h + 64) && !v.u32(h + 68), "settings with modifiers cannot be packed");
        allowed_guids.insert({n.package, h});
        pointed(n.package, h + 8, size);
        text(n.package, h + 16, &name);
        if (registered(n.package, h + 24))
            text(n.package, h + 24); // where its text values begin; only modifiers count from here
        const U values = size ? pointer(p, h + 8, size) : 0;
        const auto &pointers = layouts[n.package].pointers;
        for (auto field = std::lower_bound(pointers.begin(), pointers.end(), values);
             field != pointers.end() && *field < values + size; ++field)
        {
            const auto &page = p.segments[v.u32(*field)];
            const U at = pointer(p, *field, 1);
            text(n.package, *field,
                 renamed(n.package, v.cstring(at, std::size_t(page.file_offset + page.size - at))));
        }
        std::vector<U> beside;
        for (const U field : layouts[n.package].guids[n.asset])
        {
            allowed_guids.insert({n.package, field});
            if (field != h && !(field >= values && field - values < size))
                beside.push_back(field);
        }
        std::sort(beside.begin(), beside.end());
        for (std::size_t first = 0; first < beside.size();)
        {
            auto last = first + 1;
            while (last < beside.size() && beside[last] == beside[last - 1] + 8)
                ++last;
            block(n.package, beside[first], U(last - first) * 8);
            first = last;
        }
    }
    U private_guid(std::size_t p, U g)
    {
        auto it = remap.find({p, g});
        if (it != remap.end())
            return it->second;
        auto n = resolve(p, g);
        auto jt = remap.find({n.package, packages[n.package].assets[n.asset].guid});
        need(jt != remap.end(), "Registered dependency escaped selected closure");
        return jt->second;
    }
    // The sequence GUID table of a rig or model: its first field and count.
    std::pair<U, U> sequence_table(Node n)
    {
        const auto &p = packages[n.package];
        const auto &a = p.assets[n.asset];
        const auto v = p.view();
        const U h = a.header.offset;
        if (a.type != "arig" && (a.type != "mdl_" || static_version(n)))
            return {};
        const bool rig = a.type == "arig";
        const U count = v.u32(h + (rig ? 20 : 100));
        return {count ? pointer(p, h + (rig ? 24 : 104), count * 8) : 0, count};
    }
    // Sequences of the packed rigs that lost their root rotation (sequence_root_repair.hpp). One that several rigs
    // list is changed only when all of them give the same answer.
    void find_lost_roots()
    {
        std::map<std::pair<std::size_t, U>, std::optional<RootRotation>> found;
        const auto look = [&](Node n) {
            check();
            const auto &a = packages[n.package].assets[n.asset];
            const auto note = [&](std::string text) { asset_notes.push_back({{n.package, a.guid}, std::move(text)}); };
            if (a.type != "arig")
                return;
            const auto report = check_sequence_roots(packages, n.package, a);
            const auto [table, count] = sequence_table(n);
            for (U i = 0; i < count; ++i)
            {
                const auto guid = source_u64(n.package, table + i * 8);
                if (!guid)
                    continue;
                std::optional<RootRotation> mine;
                const auto clip = std::find_if(report->clips.begin(), report->clips.end(),
                                               [&](const auto &c) { return c.guid == guid; });
                if (clip != report->clips.end() && clip->lost)
                    mine = RootRotation{report->bones, report->root, report->rotation};
                else if (clip != report->clips.end())
                    note("Animation \"" + clip->name + "\" has no root rotation and is packed unchanged, because " +
                         clip->note + ".");
                const auto [known, first] = found.emplace(std::pair{resolve(n.package, guid).package, guid}, mine);
                if (!first && known->second != mine)
                {
                    known->second.reset();
                    note("Animation " + hex64(guid) + " has no root rotation and is packed unchanged, because the rigs "
                         "that use it need different ones.");
                }
            }
        };
        for (std::size_t i = 0; i < nodes.size(); ++i)
            on_asset(i, [&] { look(nodes[i]); });
        for (const auto &[key, rotation] : found)
            if (rotation)
                root_rotations.emplace(key, *rotation);
    }
    // The engine finds a name in a rig's or model's sequence list by binary search, so a list that holds a renamed
    // sequence is put in the order of the new names.
    void sort_renamed_sequences()
    {
        std::map<std::pair<std::size_t, U>, std::string> names;
        for (const auto &id : identities)
            names.emplace(std::pair{id.package_index, id.source_guid}, lower(id.private_name));
        for (const auto n : nodes)
        {
            const auto [table, count] = sequence_table(n);
            std::vector<std::pair<std::string, U>> rows;
            bool renamed = false;
            for (U i = 0; i < count; ++i)
            {
                const auto guid = source_u64(n.package, table + i * 8);
                if (!guid)
                {
                    rows.push_back({});
                    continue;
                }
                const std::pair key{resolve(n.package, guid).package, guid};
                renamed |= root_rotations.contains(key);
                rows.emplace_back(names.at(key), guid);
            }
            if (!renamed)
                continue;
            std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            for (U i = 0; i < count; ++i)
                guid_overrides[{n.package, table + i * 8}] = rows[std::size_t(i)].second;
        }
    }
    void graph()
    {
        need(!o.roots.empty(), "Isolation requires roots");
        need(!packages.empty(), "Isolation requires source packages");
        // Whole-package SHA256 and the layout are pure and per-package independent; each job writes only its own
        // slots, so they are identical to the former serial order. The hash is the key the layout is kept under
        // (shared_layout), so only the first builder of a package reads its tables. A package that cannot be read
        // is reported as before: the first one in package order.
        source_hashes.resize(packages.size());
        layouts.held.resize(packages.size());
        unread.resize(packages.size());
        ParallelOptions hashing;
        hashing.cancel = o.cancel;
        map_parallel_for(packages.size(), hashing, [&](std::size_t i) {
            try
            {
                const auto &p = packages[i];
                need(p.format == "rpak" && p.version == 8 && p.storage,
                     "Isolation requires normalized RPAK8 snapshots");
                source_hashes[i] = p.storage->sha256();
                layouts.held[i] = shared_layout(p, source_hashes[i]);
            }
            catch (const std::exception &problem)
            {
                unread[i] = problem.what();
            }
        });
        check();
        if (clock)
            clock->mark("package hashes and layouts");
        for (std::size_t i = 0; i < packages.size(); ++i)
            if (!unread[i].empty() && !o.dropped)
                throw Error(unread[i]);
        for (auto r : o.roots)
        {
            need(r.package_index < packages.size(), "Isolation root package is invalid");
            try
            {
                auto n = resolve(r.package_index, r.guid);
                need(n.package == r.package_index ||
                         (revision && r.package_index == 0 && revision->replacements.contains(r.guid)),
                     "Isolation root does not belong to selected provider");
                root_nodes.emplace_back(r, select(n));
            }
            catch (const Error &problem)
            {
                if (!o.dropped)
                    throw;
                o.dropped->push_back({r, problem.what()});
            }
        }
        // The roots as they are selected here; applying a patch can select more assets.
        const auto patched_roots = nodes.size();
        for (std::size_t i = 0; i < patched_roots; ++i)
            on_asset(i, [&] {
                readable(nodes[i]);
                apply_patch(nodes[i]);
            });
        for (const auto &patch : o.material_patches)
        {
            bool rooted = false;
            for (auto n : nodes)
                rooted |= packages[n.package].assets[n.asset].guid == patch.material;
            // An isolation patches a material when its closure packs it (below); a derived package has only roots.
            need(rooted || !o.external_references, "Material patch does not name an isolation root");
        }
        const auto rooted_nodes = nodes.size();
        const auto expand = [&](std::size_t i) {
            check();
            auto n = nodes[i];
            const auto &a = packages[n.package].assets[n.asset];
            readable(n);
            need(isolated_type(a),
                 "Unsupported isolation type/version (" + a.type + " v" + std::to_string(a.version) + " \"" +
                     a.name + "\")");
            if (static_version(n))
                drop_animation(n);
            if (a.type == "mdl_" && !(revision && n.package == 0))
                bind_model_materials(n);
            // Derived packages keep references external: only the roots are written.
            if (o.external_references)
                return;
            if (i >= rooted_nodes)
                apply_patch(n);
            for (auto field : layouts[n.package].guids[n.asset])
            {
                if (dropped.contains({n.package, field}))
                    continue;
                auto g = source_u64(n.package, field);
                if (g)
                {
                    const auto used = select(resolve(n.package, g));
                    links.push_back({i, used, true});
                }
            }
            if (a.type == "aseq")
                for (const auto named : event_assets(n))
                {
                    const auto used = select(named);
                    links.push_back({i, used, false});
                    if (static_version(named))
                        asset_warnings.push_back(
                            {{n.package, a.guid},
                             "Animation \"" + a.name + "\" creates the model \"" +
                                 packages[named.package].assets[named.asset].name +
                                 "\", which this map packs as a static prop, so that model does not animate there."});
                }
        };
        std::size_t read_ahead = 0; // the mesh streams of the nodes before this index were read ahead
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            if (i == read_ahead)
                read_ahead = read_mesh_streams(i);
            on_asset(i, [&] { expand(i); });
        }
        mesh_ahead.clear(); // what an asset that could not be packed did not take
        if (o.dropped)
        {
            refuse_cycles();
            drop_failed();
        }
        if (!revision && !o.external_references)
            find_lost_roots();
        if (clock)
            clock->mark("asset closure");
        // A private identity must not be one a loaded package has (the shared index holds every GUID of the loaded
        // packages) nor one given to another asset here.
        if (!guid_index)
            guid_index = loaded_guid_index(packages);
        if (clock)
            clock->mark("loaded GUID index");
        // The owner part of a private name: what the source package holds. Its own hash also covers the time it was
        // written at, so the same package made on another PC would give other names.
        std::vector<std::string> owners(packages.size());
        {
            std::vector<std::size_t> used;
            for (std::size_t i = 0; i < packages.size(); ++i)
                if (std::any_of(nodes.begin(), nodes.end(), [&](const auto &n) { return n.package == i; }))
                    used.push_back(i);
            ParallelOptions naming;
            naming.cancel = o.cancel;
            map_parallel_for(used.size(), naming, [&](std::size_t i) {
                owners[used[i]] = package_owner(*packages[used[i]].storage, source_hashes[used[i]]);
            });
            check();
            // Copies of 1 package that were written at different times hold the same: each keeps names of its own.
            std::map<std::string, std::size_t> copies;
            for (const auto i : used)
                if (const auto copy = copies[owners[i]]++)
                    owners[i] = private_names::digest({owners[i], std::to_string(copy)});
        }
        if (clock)
            clock->mark("package contents for names");
        std::set<U> given;
        const auto &space = o.identity_namespace.empty() ? o.map_name : o.identity_namespace;
        const auto ns = sha256_hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(space.data()),
                                                                space.size()))
                            .substr(0, 16);
        std::set<U> kept;
        const auto must = [&](bool holds, const char *why) { // for the asset whose identity is made
            on_asset(identities.size(), [&] { need(holds, why); });
        };
        for (auto n : nodes)
        {
            auto &a = packages[n.package].assets[n.asset];
            if (revision)
            {
                auto found = revision->retained.find({n.package, a.guid});
                if (found != revision->retained.end())
                {
                    auto id = revision->base->identities.at(found->second);
                    id.package_index = n.package;
                    remap[{n.package, a.guid}] = id.private_guid;
                    identities.push_back(id);
                    identity_hashes.push_back(n.package == 0 ? revision->original_hashes.at(found->second)
                                                             : source_hashes[n.package]);
                    continue;
                }
            }
            std::string prefix = a.type == "mdl_"   ? "mdl"
                                 : a.type == "matl" ? "material"
                                 : a.type == "txtr" ? "texture"
                                 : a.type == "shds" ? "shaderset"
                                 : a.type == "arig" ? "animrig"
                                 : a.type == "aseq" ? "animseq"
                                 : a.type == "txan" ? "texture_anim"
                                 : a.type == "stgs" ? "settings"
                                 : a.type == "stlt" ? "settings_layout"
                                                    : "shader";
            // A kept model stays the shipped definition's identity; the game's own paks repeat a model GUID across
            // simultaneously loaded paks in the same way.
            // Every sequence stays it too: the engine finds a sequence by its label (the shipped path, inside the
            // sequence) or by the file name of its asset path, then looks that path up as a
            // label, and it searches a rig's sequence names as a sorted list. Another name breaks all of that.
            // One that gets its lost root rotation back differs from the shipped one, so it cannot share its identity:
            // it keeps the file name, its label becomes its own path, and the lists are sorted again.
            const bool named = string_to_guid(a.name) == a.guid;
            const bool rotated = a.type == "aseq" && root_rotations.contains({n.package, a.guid});
            if (a.type == "aseq" && !named && !rotated)
                asset_warnings.push_back({{n.package, a.guid},
                                          "Animation \"" + a.name +
                                              "\" does not carry the name its GUID is made from, so it is packed under "
                                              "another name and scripts cannot play it by its short name."});
            // Settings and their layouts are found by their path as well, from scripts and from animation events.
            if (named && !rotated && (keeps_name(a.type) || (a.type == "mdl_" && o.kept_models.contains(a.guid))) &&
                !static_version(n) && remap.emplace(std::pair<std::size_t, U>{n.package, a.guid}, a.guid).second)
            {
                must(kept.insert(a.guid).second, "An asset that keeps its shipped name has 2 source packages");
                identities.push_back({n.package, a.guid, a.guid, a.type, a.name, a.name});
                identity_hashes.push_back(source_hashes[n.package]);
                continue;
            }
            const auto owner = owners[n.package].substr(0, 8);
            std::string route = prefix + "/mrvn/i_" + ns + "/" + owner + "/" + hex64(a.guid);
            if (a.type == "matl")
            {
                route += "_" + std::string(material_families[material_family(packages[n.package], a)]);
            }
            if (rotated)
            {
                route += "/" + a.name.substr(a.name.find_last_of("/\\") + 1);
                asset_notes.push_back({{n.package, a.guid},
                                       "Animation \"" + a.name +
                                           "\" lost the rotation of its root bone, so the model would lie on its side. "
                                           "The map uses a repaired copy."});
            }
            else
                route += a.type == "mdl_" ? ".rmdl" : a.type == "arig" ? ".rrig" : a.type == "aseq" ? ".rseq" : ".rpak";
            auto g = string_to_guid(route);
            must(g && guid_index->find(g).empty() && given.insert(g).second,
                 "Private asset identity collides with existing definition");
            remap[{n.package, a.guid}] = g;
            identities.push_back({n.package, a.guid, g, a.type, a.name, route});
            identity_hashes.push_back(source_hashes[n.package]);
        }
        if (o.dropped)
            drop_failed();
        if (!root_rotations.empty())
            sort_renamed_sequences();
    }
    // The packed texture starts at the largest mip the game has: its header says so, and nothing streams the rest.
    void drop_optional_mips(std::size_t i, U bytes)
    {
        const auto n = nodes[i];
        const auto &a = packages[n.package].assets[n.asset];
        auto &head = blocks[heads[i]].bytes;
        const View v{head};
        const unsigned mips = v.u8(29), width = v.u16(16), height = v.u16(18), depth = v.u16(20);
        put(head, 16, std::max(1u, width >> mips), 2);
        put(head, 18, std::max(1u, height >> mips), 2);
        if (depth)
            put(head, 20, std::max(1u, depth >> mips), 2);
        put(head, 24, v.u32(24) - bytes, 4);
        put(head, 29, 0, 1);
        asset_notes.push_back(
            {{n.package, a.guid},
             "Texture \"" + a.name + "\" is packed at " + std::to_string(std::max(1u, width >> mips)) + " x " +
                 std::to_string(std::max(1u, height >> mips)) + " instead of " + std::to_string(width) + " x " +
                 std::to_string(height) + ", because this game does not have the file with the larger size."});
    }
    U add_stream(std::size_t pi, const Asset &a, U count, bool opt, bool root_bound_vg = false,
                 Bytes *resident = nullptr)
    {
        need(count && count <= UINT32_MAX && bool(o.read_stream),
             "Streamed isolation requires explicit bounded companion reader");
        auto &out = opt ? optstream : stream;
        auto &chunks = opt ? opt_chunks : stream_chunks;
        // Only the place is taken here. The image is not grown stream by stream, which copied it at every growth:
        // collect_all allocates it once.
        auto &end = opt ? optstream_end : stream_end;
        const U at = end ? end : 4096, padded = (count + 4095) & ~U(4095);
        // TXTR dataSize and MDL stream lengths are u32, so rounding is safe in U.
        const U footer = 8 + 16 * (U(chunks.size()) + 1);
        need(at <= INT64_MAX && padded <= out.max_size() - at && footer <= out.max_size() - at - padded,
             "STARPAK size overflow");
        auto held = opt ? model_streams.end() : model_streams.find({pi, a.guid});
        if (held == model_streams.end() && !root_bound_vg && !resident)
        {
            end = at + padded;
            chunks.push_back({at, padded});
            pending_streams.push_back({pi, &a, count, at, opt});
            return at;
        }
        auto data = held == model_streams.end() ? o.read_stream(pi, a, count, opt) : std::move(held->second);
        if (held != model_streams.end())
            model_streams.erase(held);
        need(data.size() == count, "Explicit stream reader returned wrong allocation length");
        if (root_bound_vg)
            bind_vg_to_root(data);
        if (a.type == "mdl_")
            validate_vg(View{data});
        if (resident)
            *resident = data;
        end = at + padded;
        chunks.push_back({at, padded});
        placed_streams.push_back({std::move(data), at, opt});
        return at;
    }
    // collect() spends most of its time in checks that read one asset and the source packages and nothing of the
    // transaction: decoding a sequence, exporting a rig, profiling a texture or a shader. They run here for every node
    // on all workers. collect() then takes each result, or meets its failure, at the place and in the node order it
    // always did, so the blocks, the warnings and the error reported stay the same.
    void prepare()
    {
        prepared.clear();
        prepared.resize(nodes.size());
        ParallelOptions preparing;
        preparing.cancel = o.cancel;
        map_parallel_for(nodes.size(), preparing, [&](std::size_t i) {
            const auto n = nodes[i];
            const auto &p = packages[n.package];
            const auto &a = p.assets[n.asset];
            auto &out = prepared[i];
            try
            {
                if (a.type == "aseq")
                    out.sequence = sequence_allocation(p, a, layouts[n.package], revision && n.package == 0);
                else if (a.type == "arig")
                {
                    // collect() refuses a rig with other allocations before it exports it.
                    if (!a.data.offset && a.streaming_offset == UINT64_MAX &&
                        a.optional_streaming_offset == UINT64_MAX)
                        out.rig = export_model(p, a);
                }
                else if (a.type == "txtr")
                    out.blocker = rpak_texture_blocker(p, a);
                else if (a.type == "shdr")
                    out.blocker = shader_blocker(p, a);
            }
            catch (...)
            {
                out.error = std::current_exception();
            }
        });
    }
    // The prepared value of node i, or the failure its preparation met; `direct()` when none was prepared.
    template <class T, class Direct> T take_prepared(std::size_t i, std::optional<T> Prepared::*slot, Direct &&direct)
    {
        if (i < prepared.size())
        {
            auto &ready = prepared[i];
            if (ready.error)
                std::rethrow_exception(ready.error);
            if (auto &value = ready.*slot)
            {
                T taken = std::move(*value);
                value.reset();
                return taken;
            }
        }
        return direct();
    }
    void collect_all()
    {
        prepare();
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            const auto first = blocks.size();
            touched.emplace_back();
            on_asset(i, [&] { collect(i); });
            if (failed.contains(i))
                forget(i, first);
        }
        prepared.clear(); // by node, and the nodes change when the failed ones leave
        drop_unpackable();
        // Each image is allocated once: its data, then room for the directory that the caller appends (16 bytes for
        // each allocation and their count), so that appending does not copy the image either. The bytes behind a
        // stream up to its page boundary stay zero.
        for (const bool opt : {false, true})
            if (const U end = opt ? optstream_end : stream_end)
            {
                auto &out = opt ? optstream : stream;
                out.reserve(std::size_t(end + 16 * U((opt ? opt_chunks : stream_chunks).size()) + 8));
                out.resize(std::size_t(end));
                put(out, 0, 0x6b505253);
                put(out, 4, 1);
            }
        const CompanionReadScope files; // each companion is opened once for all its streams
        ParallelOptions reading;
        reading.cancel = o.cancel;
        std::vector<std::string> problems(pending_streams.size());
        // Every stream is written straight to its place; no two places overlap.
        map_parallel_for(placed_streams.size() + pending_streams.size(), reading, [&](std::size_t i) {
            if (i < placed_streams.size())
            {
                const auto &p = placed_streams[i];
                std::copy(p.bytes.begin(), p.bytes.end(),
                          (p.optional ? optstream : stream).begin() + std::ptrdiff_t(p.at));
                return;
            }
            const std::size_t pending = i - placed_streams.size();
            const auto &p = pending_streams[pending];
            const std::span<std::uint8_t> place((p.optional ? optstream : stream).data() + std::size_t(p.at),
                                                std::size_t(p.count));
            try
            {
                if (o.read_stream_into)
                    o.read_stream_into(p.package, *p.asset, place, p.optional);
                else
                {
                    const auto data = o.read_stream(p.package, *p.asset, p.count, p.optional);
                    need(data.size() == p.count, "Explicit stream reader returned wrong allocation length");
                    std::copy(data.begin(), data.end(), place.begin());
                }
                if (p.asset->type == "mdl_")
                    validate_vg(View{std::span<const std::uint8_t>(place)});
            }
            catch (const std::bad_alloc &)
            {
                throw;
            }
            catch (const std::exception &problem)
            {
                if (!o.dropped)
                    throw;
                problems[pending] = problem.what();
            }
        });
        check();
        for (std::size_t i = 0; i < problems.size(); ++i)
            if (!problems[i].empty())
                failed.emplace(selected.at({pending_streams[i].package, pending_streams[i].asset->guid}),
                               std::move(problems[i]));
        pending_streams.clear();
        placed_streams.clear();
        if (!failed.empty())
            drop_unpackable();
        touched.clear();
        const auto say = [&](auto &rows, std::vector<std::string> &out, bool once) {
            std::set<std::string> said;
            for (auto &[asset, text] : rows)
                if (selected.contains(asset) && (!once || said.insert(text).second))
                    out.push_back(std::move(text));
            rows.clear();
        };
        say(asset_warnings, warnings, false);
        say(asset_notes, notes, true);
    }
    void guid_fields(std::size_t pi, std::size_t ai, U at, U count, std::string_view expected = {})
    {
        auto &fields = layouts[pi].guids.at(ai);
        need(count <= fields.size(), "Typed table exceeds registered GUIDs");
        for (U j = 0; j < count; ++j)
        {
            auto field = at + j * 8;
            need(std::find(fields.begin(), fields.end(), field) != fields.end(),
                 "Typed GUID table field lacks its exact asset registration");
            auto guid = packages[pi].view().u64(field);
            need(guid != 0, "Typed animation reference is null");
            if (!expected.empty())
            {
                auto owner = resolve(pi, guid);
                need(packages[owner.package].assets[owner.asset].type == expected,
                     "Typed animation reference has the wrong provider type");
            }
            allowed_guids.insert({pi, field});
        }
    }
    void guid_table(std::size_t pi, std::size_t ai, U field, U count, std::string_view expected = {})
    {
        need(count <= layouts[pi].guids.at(ai).size(), "Animation references exceed registered GUIDs");
        pointed(pi, field, count * 8);
        if (count)
            guid_fields(pi, ai, pointer(packages[pi], field, count * 8), count, expected);
    }
    void collect(std::size_t i)
    {
        check();
        auto n = nodes[i];
        auto &p = packages[n.package];
        auto &a = p.assets[n.asset];
        auto v = p.view();
        U h = a.header.offset;
        heads.push_back(block(n.package, h, a.header.size));
        cpus.push_back(SIZE_MAX);
        mandatory.push_back(UINT64_MAX);
        optional.push_back(UINT64_MAX);
        auto &name = identities[i].private_name;
        if (a.type == "mdl_")
        {
            const bool static_prop = static_version(n);
            if (static_prop)
            {
                // Static-prop version: empty rig/sequence tables (pointers nulled in finish()).
                auto &head = blocks[heads.back()].bytes;
                put(head, 64, 0u);
                put(head, 100, 0u);
            }
            else
            {
                guid_table(n.package, n.asset, h + 56, v.u32(h + 64), "arig");
                guid_table(n.package, n.asset, h + 104, v.u32(h + 100), "aseq");
            }
            auto studio = native_model_studio_bytes(p, a);
            need(studio.size() >= 548 && View{studio}.u32(0) == 0x54534449 && View{studio}.u32(4) == 54,
                 "Only S3 IDST54 is admitted");
            allowed_pointers.insert({n.package, h});
            auto st = block(n.package, pointer(p, h, studio.size()), studio.size());
            text(n.package, h + 16, &name);
            auto phy = v.u32(pointer(p, h, studio.size()) + 476);
            if (phy)
                pointed(n.package, h + 32, phy);
            else
                pointed(n.package, h + 32, 0);
            const bool resident_vg = registered(n.package, h + 48);
            // r5apex's mdl_ loader copies a STUDIOHDR_FLAGS_STATIC_PROP model's resident VG (+48) for the
            // stream allocation length (+72) into static-prop vertex memory, so a flagged model must carry
            // it; animated sources keep their VG only in the starpak (+48 null: null read on map load).
            const bool needs_resident_vg =
                !resident_vg && !(revision && n.package == 0) &&
                (static_prop || (View{studio}.u32(156) & 0x10)) && a.streaming_offset != UINT64_MAX;
            if (resident_vg)
            {
                auto at = pointer(p, h + 48, 224);
                auto size = v.u32(at + 12);
                need(v.u32(at) == 0x47567430 && v.u32(at + 4) == 1 && size >= 224, "Invalid permanent VG1 allocation");
                allowed_pointers.insert({n.package, h + 48});
                auto vg = block(n.package, at, size);
                if (static_prop)
                    bind_vg_to_root(blocks[vg].bytes);
                validate_vg(View{blocks[vg].bytes});
            }
            else
                pointed(n.package, h + 48, 0);
            auto allocation = v.u32(h + 72);
            if (a.streaming_offset != UINT64_MAX)
            {
                Bytes resident;
                mandatory[i] =
                    add_stream(n.package, a, allocation, false, static_prop, needs_resident_vg ? &resident : nullptr);
                if (needs_resident_vg)
                {
                    View rv{resident};
                    rv.require(0, 224);
                    need(rv.u32(0) == 0x47567430 && rv.u32(4) == 1 && rv.u32(12) <= resident.size(),
                         "Static-prop model stream is not a VG revision 1 allocation");
                    need(blocks.size() < UINT16_MAX, "Output page count exceeds native field");
                    // Same page class the native packs give a resident VG: client CPU data released after
                    // load (RPAK page flags CPU 0x1 | TEMP 0x2 | CLIENT 0x40), byte aligned.
                    blocks.push_back({{n.package, h + 48}, 0, std::move(resident), 0x43u, 1});
                    synthetic_pointers[{n.package, h + 48}] = touch(blocks.size() - 1);
                }
            }
            else
                need(!allocation, "Model declares stream bytes without stream handle");
            need(a.optional_streaming_offset == UINT64_MAX, "Optional model stream profile unsupported");
            auto original = blocks[st].bytes;
            auto sv = View{original};
            auto count = sv.u32(208), start = sv.u32(212);
            need(start <= original.size() && U(count) * 12 <= original.size() - start,
                 "Model material rows exceed Studio data");
            auto type_offset = sv.u32(204);
            need(type_offset <= original.size() && count <= original.size() - type_offset &&
                     (!count || type_offset > 0),
                 "Model shader-family table is missing/outside Studio data");
            Bytes family_types(sv.slice(type_offset, count).bytes.begin(), sv.slice(type_offset, count).bytes.end());
            if (revision && n.package == 0)
            {
                for (U j = 0; j < count; ++j)
                {
                    auto field = start + j * 12;
                    allowed_guids.insert({n.package, blocks[st].source.offset + field + 4});
                    auto g = sv.u64(field + 4);
                    need(!g || private_guid(n.package, g) == g,
                         "Revision would alter a retained model material identity");
                }
            }
            else
            {
                Bytes rewritten = original;
                if (static_prop)
                    // STUDIOHDR_FLAGS_STATIC_PROP; USES_EXTRA_BONE_WEIGHTS (0x4000) cleared with the VG blend data.
                    put(rewritten, 156, (sv.u32(156) | 0x10u) & ~0x4000u);
                for (U j = 0; j < count; ++j)
                {
                    auto field = start + j * 12;
                    allowed_guids.insert({n.package, blocks[st].source.offset + field + 4});
                    auto g = source_u64(n.package, blocks[st].source.offset + field + 4);
                    if (!g)
                        continue; // a slot without a material: it stays as the game has it, with its own name
                    auto target = resolve(n.package, g);
                    // The engine looks a model material up by name plus this family, so it is the bound material's.
                    family_types[std::size_t(j)] = static_cast<std::uint8_t>(
                        material_family(packages[target.package], packages[target.package].assets[target.asset]));
                    auto it = selected.find({target.package, g});
                    need(it != selected.end(), "Model material GUID is not registered in source closure");
                    auto mat = material_base(identities[it->second].private_name);
                    auto relative = rewritten.size() - field;
                    need(relative <= INT32_MAX, "Studio material name relative offset exceeds profile");
                    put(rewritten, field, relative);
                    put(rewritten, field + 4, private_guid(n.package, g), 8);
                    append(rewritten, string_bytes(mat));
                }
                put(rewritten, 12, rewritten.size());
                append(rewritten, string_bytes(name));
                while (rewritten.size() % 4)
                    rewritten.push_back(0);
                auto private_types = rewritten.size();
                append(rewritten, family_types);
                while (rewritten.size() % 4)
                    rewritten.push_back(0);
                put(rewritten, 204, private_types);
                std::fill(rewritten.begin() + 16, rewritten.begin() + 80, 0);
                // The full name is the string at +12; a kept shipped name may be longer than the fixed field.
                need(name.size() < 64 || identities[i].private_guid == a.guid,
                     "Private model name exceeds Studio fixed name");
                std::copy_n(name.begin(), std::min<std::size_t>(name.size(), 63), rewritten.begin() + 16);
                need(rewritten.size() <= INT32_MAX, "Model exceeds signed Studio length");
                put(rewritten, 80, rewritten.size());
                blocks[st].bytes = std::move(rewritten);
            }
        }
        else if (a.type == "arig")
        {
            need(!a.data.offset && a.streaming_offset == UINT64_MAX && a.optional_streaming_offset == UINT64_MAX,
                 "Rig isolation does not admit unexplained CPU/stream allocations");
            auto exported = take_prepared(i, &Prepared::rig, [&] { return export_model(p, a); });
            auto rig = std::find_if(exported.files.begin(), exported.files.end(),
                                    [](const auto &f) { return f.path.ends_with(".rrig"); });
            need(rig != exported.files.end() && rig->path == a.name && rig->bytes.size() >= 548,
                 "Rig native decoder/source filename ownership mismatch");
            auto at = pointer(p, h, rig->bytes.size());
            need(std::equal(rig->bytes.begin(), rig->bytes.end(), v.slice(at, rig->bytes.size()).bytes.begin()),
                 "Rig native decoded extent differs from source storage");
            need(registered(n.package, h), "Rig Studio pointer lacks registration");
            allowed_pointers.insert({n.package, h});
            auto st = block(n.package, at, rig->bytes.size());
            text(n.package, h + 8, &name);
            guid_table(n.package, n.asset, h + 24, v.u32(h + 20), "aseq");
            if (!(revision && n.package == 0))
            {
                auto &bytes = blocks[st].bytes;
                need(name.size() < 64, "Private rig name exceeds Studio fixed name");
                put(bytes, 12, bytes.size());
                append(bytes, string_bytes(name));
                std::fill(bytes.begin() + 16, bytes.begin() + 80, 0);
                std::copy(name.begin(), name.end(), bytes.begin() + 16);
                need(bytes.size() <= INT32_MAX, "Rig exceeds signed Studio length");
                put(bytes, 80, bytes.size());
            }
        }
        else if (a.type == "aseq")
        {
            auto allocation = take_prepared(i, &Prepared::sequence, [&] {
                return sequence_allocation(p, a, layouts[n.package], revision && n.package == 0);
            });
            need(registered(n.package, h), "Sequence Studio pointer lacks registration");
            allowed_pointers.insert({n.package, h});
            const auto st = block(n.package, allocation.studio.offset, allocation.studio.size);
            blocks[st].bytes.resize(std::size_t(sequence_file_size(a, allocation.studio.size)), 0);
            if (const auto r = root_rotations.find({n.package, a.guid}); r != root_rotations.end())
                blocks[st].bytes =
                    repair_sequence_root(blocks[st].bytes, r->second.bones, r->second.root, r->second.rotation, name);
            rename_event_assets(n, blocks[st].bytes);
            text(n.package, h + 8, &name);
            if (allocation.generic_count)
            {
                block(n.package, allocation.generic, allocation.generic_count * 8);
                guid_fields(n.package, n.asset, allocation.generic, allocation.generic_count);
            }
            guid_table(n.package, n.asset, h + 16, allocation.model_count, "mdl_");
            guid_table(n.package, n.asset, h + 32, allocation.setting_count, "stgs");
            auto sv = v.slice(allocation.studio.offset, allocation.studio.size);
            auto count = sv.u32(148), offset = sv.u32(152);
            need(offset <= sv.size() && U(count) * 32 <= sv.size() - offset,
                 "Sequence autolayer table exceeds Studio data");
            for (U j = 0; j < count; ++j)
            {
                auto field = allocation.studio.offset + offset + j * 32;
                if (v.u64(field))
                    guid_fields(n.package, n.asset, field, 1, "aseq");
            }
        }
        else if (a.type == "matl")
        {
            for (U f : {16ull, 48ull, 56ull, 64ull, 72ull, 80ull, 88ull, 248ull})
                allowed_guids.insert({n.package, h + f});
            put(blocks[heads[i]].bytes, 16, identities[i].private_guid, 8);
            auto stored_name = material_base(name);
            text(n.package, h + 24, &stored_name);
            for (U f : {32ull, 40ull})
                if (registered(n.package, h + f))
                    text(n.package, h + f);
            auto at = pointer(p, h + 96, 0), end = pointer(p, h + 104, 0);
            need(end >= at && (end - at) % 8 == 0, "Material handle table extent unsupported");
            auto size = end - at;
            if (size)
            {
                need(registered(n.package, h + 96) && registered(n.package, h + 104),
                     "Material texture table delimiters must both be registered");
                need(v.u32(h + 96) == v.u32(h + 104), "Material texture table delimiters must share one source page");
                block(n.package, at, size * 2);
                for (U f = at; f < end; f += 8)
                    allowed_guids.insert({n.package, f});
                allowed_pointers.insert({n.package, h + 96});
                allowed_pointers.insert({n.package, h + 104});
            }
            else
            {
                need(!registered(n.package, h + 96) && !registered(n.package, h + 104),
                     "Empty registered material table unsupported");
            }
            need(a.data.offset != 0, "Material CPU descriptor missing");
            cpus[i] = block(n.package, a.data.offset, 16);
            pointed(n.package, a.data.offset, v.u32(a.data.offset + 8));
            // The private copy of a volume material (a clip hull a model carries as a mesh) writes no colour and no depth.
            // The model's collision is separate data and stays as it is.
            if (material_marks_volume(v.u32(h + 140)))
                for (const U state : {144ull, 192ull}) // MaterialDXState_t: 8 blend words, blend mask, depth-stencil
                {
                    auto &header = blocks[heads[i]].bytes;
                    for (U word = state; word < state + 32; word += 4)
                        put(header, word, v.u32(h + word) & 0x0fffffffu, 4); // bits 28-31: colour write mask
                    put(header, state + 36, v.u16(h + state + 36) & ~0x10u, 2); // bit 4: depth write
                }
            if (const auto *patch = patch_for(a); patch && patch->width && patch->height)
            {
                put(blocks[heads[i]].bytes, 114, patch->width, 2);
                put(blocks[heads[i]].bytes, 116, patch->height, 2);
            }
            if (const auto *patch = patch_for(a); patch && !patch->constants.empty())
            {
                const U bytes = v.u32(a.data.offset + 8);
                need(registered(n.package, a.data.offset) && patch->constants.size() == bytes,
                     "Material patch constants must replace the whole source constant buffer");
                auto &target = blocks[block_index.at(Key{n.package, pointer(p, a.data.offset, bytes)})].bytes;
                need(target.size() == bytes, "Material constant buffer block size mismatch");
                std::copy(patch->constants.begin(), patch->constants.end(), target.begin());
            }
        }
        else if (a.type == "txan")
        {
            auto [descriptors, slots] = sheet_sizes(p, a);
            pointed(n.package, h, descriptors);
            pointed(n.package, h + 8, slots);
            need(a.data.offset == 0 && a.streaming_offset == UINT64_MAX && a.optional_streaming_offset == UINT64_MAX,
                 "TXAN has unexplained CPU/stream allocation");
        }
        else if (a.type == "stgs" || a.type == "stlt")
        {
            need(a.data.offset == 0 && a.streaming_offset == UINT64_MAX && a.optional_streaming_offset == UINT64_MAX,
                 "Settings have unexplained CPU/stream allocation");
            if (a.type == "stgs")
                collect_settings(n, name);
            else
                collect_settings_layout(n.package, h, &name);
        }
        else if (a.type == "txtr")
        {
            const auto blocker = take_prepared(i, &Prepared::blocker, [&] { return rpak_texture_blocker(p, a); });
            if (!blocker.empty())
                throw Error("its texture cannot be read: " + blocker);
            allowed_guids.insert({n.package, h});
            put(blocks[heads[i]].bytes, 0, identities[i].private_guid, 8);
            if (registered(n.package, h + 8))
                text(n.package, h + 8, &name);
            else
                need(v.u64(h + 8) == 0 || v.u32(h + 8) == UINT32_MAX,
                     "Texture name pointer lacks relocation registration");
            if (const auto *content = content_for(a))
            {
                replace_texture(i, *content);
                return;
            }
            auto sizes = texture_allocations(v, h);
            auto resident = sizes[0], regular = sizes[1], opt = sizes[2];
            if (resident)
            {
                need(a.data.offset != 0, "Resident texture allocation missing");
                cpus[i] = block(n.package, a.data.offset, resident);
            }
            if (regular)
                mandatory[i] = add_stream(n.package, a, regular, false);
            else
                need(a.streaming_offset == UINT64_MAX, "Texture has unexplained mandatory stream handle");
            if (opt && resident + regular && o.optional_absent && o.optional_absent(n.package, a))
                drop_optional_mips(i, opt);
            else if (opt)
                optional[i] = add_stream(n.package, a, opt, true);
            else
                need(a.optional_streaming_offset == UINT64_MAX, "Texture has unexplained optional stream handle");
        }
        else if (a.type == "shds")
        {
            allowed_guids.insert({n.package, h + 48});
            allowed_guids.insert({n.package, h + 56});
            if (registered(n.package, h + 8))
                text(n.package, h + 8, &name);
            else
                need(v.u64(h + 8) == 0 || v.u32(h + 8) == UINT32_MAX,
                     "Shader-set dev name pointer lacks relocation registration");
            if (registered(n.package, h))
                text(n.package, h, &name);
            else
                need(v.u64(h) == 0 || v.u32(h) == UINT32_MAX, "Shader name pointer lacks relocation registration");
            need(!a.data.offset, "Unexpected shader-set CPU payload");
        }
        else
        {
            need(take_prepared(i, &Prepared::blocker, [&] { return shader_blocker(p, a); }).empty(),
                 "Source shader does not satisfy native SHDR12 profile");
            if (registered(n.package, h))
                text(n.package, h, &name);
            else
                need(v.u64(h) == 0 || v.u32(h) == UINT32_MAX, "Shader name pointer lacks relocation registration");
            unsigned count = v.u8(h + 9);
            if (count == 255)
            {
                count = v.u8(h + 10) ? 2 : 1;
                for (U f : {11ull, 12ull, 15ull})
                    if (v.u8(h + f))
                        count *= 2;
            }
            if (count)
            {
                auto stride = v.u8(h + 8) == 1 ? 24u : 16u;
                cpus[i] = block(n.package, a.data.offset, U(count) * stride);
                need(registered(n.package, h + 16), "Nonempty SHDR12 lacks its registered runtime object-slot array");
                auto slots = pointer(p, h + 16, U(count) * 16);
                for (U j = 0; j < U(count) * 16; ++j)
                    need(v.u8(slots + j) == 0,
                         "Serialized SHDR12 runtime object slots are not fresh zero-initialized storage");
                pointed(n.package, h + 16, U(count) * 16);
                pointed(n.package, h + 24, U(count) * 16);
                for (unsigned j = 0; j < count; ++j)
                {
                    auto at = a.data.offset + U(j) * stride;
                    auto length = v.u32(at + 8);
                    if (length && length <= INT32_MAX && registered(n.package, at))
                        pointed(n.package, at, length);
                    if (stride == 24 && registered(n.package, at + 16))
                    {
                        auto auxiliary = pointer(p, at + 16, 32);
                        need(v.u32(auxiliary) == 0x43425844 && v.u32(auxiliary + 20) == 1,
                             "Unsupported auxiliary vertex-layout blob: expected bounded DXBC");
                        auto bytes = v.u32(auxiliary + 24);
                        need(bytes >= 32, "Truncated auxiliary vertex-layout DXBC");
                        pointed(n.package, at + 16, bytes);
                    }
                }
            }
        }
    }
    // Writes the projection boxes into the packed copy of every pixel shader program that reads the map cubemaps.
    // Runs after collect_all, when every program has its block.
    void project_cubemaps(std::size_t &patched, std::size_t &refused)
    {
        if (o.cubemap_projections.empty())
            return;
        std::map<std::size_t, bool> done; // block to "was patched"
        std::map<std::string, std::vector<std::string>> flat;
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            const auto n = nodes[i];
            const auto &p = packages[n.package];
            const auto &a = p.assets[n.asset];
            auto v = p.view();
            if (a.type != "shdr" || v.u8(a.header.offset + 8) != 0 || cpus[i] == SIZE_MAX)
                continue;
            constexpr U stride = 16; // pixel shader row: program pointer, size, reserved
            for (U row = 0; row + stride <= blocks[cpus[i]].source_size; row += stride)
            {
                check();
                const U at = a.data.offset + row;
                const auto length = v.u32(at + 8);
                if (!length || length > INT32_MAX || !registered(n.package, at))
                    continue; // a reference to another program of this shader
                const auto index = block(n.package, pointer(p, at, length), length);
                auto [state, first] = done.try_emplace(index, false);
                if (first)
                {
                    Bytes code;
                    std::string reason;
                    const auto result = project_cubemap_shader(blocks[index].bytes, o.cubemap_projections, code, reason);
                    if (result == CubemapShaderPatch::Patched)
                    {
                        need(code.size() <= INT32_MAX, "Patched shader exceeds the native size field");
                        blocks[index].bytes = std::move(code);
                        state->second = true;
                        ++patched;
                    }
                    else if (result == CubemapShaderPatch::Mismatch)
                    {
                        auto &names = flat[reason];
                        const auto name = a.name.empty() ? hex64(a.guid) : a.name;
                        if (std::find(names.begin(), names.end(), name) == names.end())
                            names.push_back(name);
                        ++refused;
                    }
                }
                if (state->second)
                    put(blocks[cpus[i]].bytes, row + 8, blocks[index].bytes.size());
            }
        }
        for (const auto &[reason, names] : flat)
        {
            std::string text;
            for (const auto &name : names)
                text += (text.empty() ? "" : ", ") + name;
            warnings.push_back("Cubemap projection boxes do not reach these shaders, so surfaces that use them keep "
                               "flat reflections: " + text + ". Reason: " + reason + ".");
        }
        if (patched)
            notes.push_back("Cubemap projection boxes are written into " + std::to_string(patched) +
                            " packed shader programs. Not yet checked in game.");
        else
            warnings.push_back("Cubemap projection boxes have no effect: no packed shader reads the map cubemaps.");
    }
    std::pair<unsigned, U> locate(Key key, U size = 1, bool required = true) const
    {
        auto it = block_index.upper_bound(key);
        if (it != block_index.begin())
        {
            --it;
            auto &b = blocks[it->second];
            if (it->first.package == key.package && key.offset >= b.source.offset &&
                key.offset - b.source.offset < b.source_size)
            {
                auto delta = key.offset - b.source.offset;
                need(size <= b.source_size - delta && delta + size <= b.bytes.size(),
                     "Relocation field exceeds admitted typed block");
                need(delta <= INT32_MAX, "PagePtr offset exceeds signed field");
                return {unsigned(it->second), delta};
            }
        }
        if (required)
            throw Error("Unknown pointer target/relocation escaped admitted typed blocks");
        return {UINT32_MAX, 0};
    }

    // Where a GUID field of an asset is written.
    std::pair<unsigned, U> guid_target(Node n, U at) const
    {
        need(allowed_guids.contains({n.package, at}), "Source GUID relocation has no admitted typed field");
        return locate({n.package, at}, 8);
    }
    // Calls use(field) for the registered pointer fields inside an admitted block, in their order.
    template <class Use> void each_pointer(Key admitted, std::size_t index, Use &&use) const
    {
        const auto &fields = layouts[admitted.package].pointers;
        const U end = admitted.offset + blocks[index].source_size;
        for (auto field = std::lower_bound(fields.begin(), fields.end(), admitted.offset);
             field != fields.end() && *field < end; ++field)
            use(*field);
    }
    // What the pointer field `at`, written at `dst`, points at.
    std::pair<unsigned, U> pointer_target(std::size_t pi, U at, std::pair<unsigned, U> dst) const
    {
        if (!allowed_pointers.contains({pi, at}))
        {
            std::string owner;
            for (std::size_t i = 0; i < nodes.size(); ++i)
                if (heads[i] == dst.first || cpus[i] == dst.first)
                    owner = packages[nodes[i].package].assets[nodes[i].asset].type + ":" +
                            hex64(packages[nodes[i].package].assets[nodes[i].asset].guid);
            throw Error("Source PagePtr relocation has no admitted typed field: " + owner +
                        " block=" + std::to_string(dst.first) + " relative=" + std::to_string(dst.second) +
                        " bytes=" + std::to_string(blocks[dst.first].source_size));
        }
        const auto override = pointer_overrides.find({pi, at});
        return override == pointer_overrides.end() ? locate({pi, pointer(packages[pi], at, 1)}, 1) : override->second;
    }
    Bytes finish()
    {
        std::vector<std::pair<unsigned, U>> ptrs, guids;
        std::vector<U> starts;
        std::vector<unsigned> counts;
        for (auto n : nodes)
        {
            starts.push_back(guids.size());
            auto &p = packages[n.package];
            for (U at : layouts[n.package].guids[n.asset])
            {
                if (dropped.contains({n.package, at}))
                    continue;
                auto dst = guid_target(n, at);
                auto value = source_u64(n.package, at);
                (void)p;
                if (value)
                    put(blocks[dst.first].bytes, dst.second,
                        o.external_references && !remap.contains({n.package, value}) ? value
                                                                                     : private_guid(n.package, value),
                        8);
                guids.push_back(dst);
            }
            need(guids.size() - starts.back() <= UINT16_MAX, "Output asset GUID-use count exceeds native field");
            counts.push_back(unsigned(guids.size() - starts.back()));
        }
        // Only a field inside an admitted block is relocated. The blocks are in source order and do not overlap, so
        // going through them visits those fields in the order of the pointer tables, without asking for every other
        // registered field of every loaded package.
        for (const auto &[admitted, index] : block_index)
        {
            each_pointer(admitted, index, [&, pi = admitted.package](U at) {
                auto dst = locate({pi, at}, 8);
                if (dropped.contains({pi, at}))
                {
                    put(blocks[dst.first].bytes, dst.second, 0, 8); // not written: null PagePtr, no relocation
                    return;
                }
                const auto target = pointer_target(pi, at, dst);
                put(blocks[dst.first].bytes, dst.second, target.first);
                put(blocks[dst.first].bytes, dst.second + 4, target.second);
                ptrs.push_back(dst);
            });
        }
        for (const auto &[field, index] : synthetic_pointers)
        {
            need(!registered(field.package, field.offset), "Synthetic PagePtr collides with a source relocation");
            auto dst = locate(field, 8);
            put(blocks[dst.first].bytes, dst.second, unsigned(index));
            put(blocks[dst.first].bytes, dst.second + 4, 0u);
            ptrs.push_back(dst);
        }
        std::sort(ptrs.begin(), ptrs.end());
        need(std::adjacent_find(ptrs.begin(), ptrs.end()) == ptrs.end(), "Duplicate output PagePtr relocation");
        std::string stem = "resource_" + o.map_name + "_assets";
        Bytes mandatoryPaths, optPaths;
        if (!stream.empty())
            mandatoryPaths = string_bytes(stem + ".starpak");
        if (!optstream.empty())
            optPaths = string_bytes(stem + "_optional.starpak");
        std::vector<std::vector<unsigned>> dependents(nodes.size());
        std::vector<unsigned> remaining(nodes.size(), 1);
        for (unsigned user = 0; user < nodes.size(); ++user)
        {
            auto n = nodes[user];
            std::set<unsigned> unique;
            for (auto field : layouts[n.package].guids[n.asset])
            {
                if (dropped.contains({n.package, field}))
                    continue;
                auto g = source_u64(n.package, field);
                if (g)
                {
                    auto target = resolve(n.package, g);
                    auto found = selected.find({target.package, g});
                    if (found == selected.end())
                    {
                        need(o.external_references, "Dependency escaped the selected closure");
                        continue; // resolved by the isolation that consumes this derived package
                    }
                    auto index = found->second;
                    if (index != user)
                        unique.insert(unsigned(index));
                }
            }
            need(unique.size() < UINT16_MAX, "Isolated dependency readiness counter exceeds native range");
            remaining[user] += unsigned(unique.size());
            for (auto index : unique)
                dependents[index].push_back(user);
        }
        U dependent_count = 0;
        for (auto &ds : dependents)
            dependent_count += ds.size();
        // Pages with the same allocation flags can share a slab aligned for its strictest page.
        struct Segment
        {
            unsigned flags, align;
            U capacity;
        };
        std::vector<Segment> segments;
        std::vector<unsigned> segment_for_page;
        for (const auto &block : blocks)
        {
            auto it = std::find_if(segments.begin(), segments.end(),
                                   [&](const Segment &s) { return s.flags == block.flags; });
            if (it == segments.end())
            {
                need(segments.size() < rpak8_layout().max_segments, "Output exceeds S3 segment array");
                segments.push_back({block.flags, block.align, 0});
                it = std::prev(segments.end());
            }
            it->align = std::max(it->align, block.align);
            // At most UINT16_MAX pages, each with u32 size and positive i32 alignment.
            it->capacity = ((it->capacity + block.align - 1) & ~U(block.align - 1)) + block.bytes.size();
            segment_for_page.push_back(unsigned(it - segments.begin()));
        }
        need(mandatoryPaths.size() <= INT16_MAX && optPaths.size() <= INT16_MAX,
             "STARPAK path exceeds signed RPAK length");
        need(ptrs.size() <= INT32_MAX && guids.size() <= INT32_MAX && dependent_count <= INT32_MAX,
             "Output table count exceeds signed RPAK field");
        Bytes out(128);
        // The file size follows from the tables: it is allocated once instead of growing with every append. A size
        // the buffer cannot hold is left to the checks of the appends below.
        U total = 128 + mandatoryPaths.size() + optPaths.size() + 16 * U(segments.size()) + 12 * U(blocks.size()) +
                  8 * U(ptrs.size()) + 80 * U(nodes.size()) + 8 * U(guids.size()) + 4 * dependent_count;
        for (const auto &block : blocks)
            total += block.bytes.size();
        if (total <= out.max_size())
            out.reserve(std::size_t(total));
        put(out, 0, 0x6b615052);
        put(out, 4, 8, 2);
        put(out, 8, o.created, 8);
        put(out, 72, mandatoryPaths.size(), 2);
        put(out, 74, optPaths.size(), 2);
        put(out, 76, segments.size(), 2);
        put(out, 78, blocks.size(), 2);
        put(out, 84, ptrs.size());
        put(out, 88, nodes.size());
        put(out, 92, guids.size());
        put(out, 96, dependent_count);
        append(out, mandatoryPaths);
        append(out, optPaths);
        for (const auto &segment : segments)
        {
            append(out, segment.flags);
            append(out, segment.align);
            append(out, segment.capacity, 8);
        }
        for (unsigned i = 0; i < blocks.size(); ++i)
        {
            append(out, segment_for_page[i]);
            append(out, blocks[i].align);
            append(out, blocks[i].bytes.size());
        }
        for (auto [page, off] : ptrs)
        {
            append(out, page);
            append(out, off);
        }
        U dependent_start = 0;
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            auto n = nodes[i];
            auto &a = packages[n.package].assets[n.asset];
            Bytes row(80);
            put(row, 0, identities[i].private_guid, 8);
            put(row, 16, heads[i]);
            put(row, 24, cpus[i] == SIZE_MAX ? UINT32_MAX : cpus[i]);
            put(row, 32, mandatory[i], 8);
            put(row, 40, optional[i], 8);
            put(row, 48, blocks.size(), 2);
            put(row, 50, remaining[i], 2);
            put(row, 52, dependent_start);
            put(row, 60, dependents[i].size());
            dependent_start += dependents[i].size();
            put(row, 56, starts[i]);
            put(row, 64, counts[i], 2);
            put(row, 68, a.header.size);
            put(row, 72, a.version, 1);
            for (unsigned j = 0; j < 4; ++j)
                row[76 + j] = std::uint8_t(a.type[j]);
            append(out, row);
        }
        for (auto [page, off] : guids)
        {
            append(out, page);
            append(out, off);
        }
        for (auto &ds : dependents)
            for (auto index : ds)
                append(out, index);
        for (auto &b : blocks)
            append(out, b.bytes);
        put(out, 24, out.size(), 8);
        put(out, 48, out.size(), 8);
        give_resident_model_room(out);
        return out;
    }
};
// SHA256 of every output file, 1 per worker.
template <class Files> std::vector<std::string> file_hashes(const Files &files)
{
    std::vector<std::string> out(files.size());
    map_parallel_for(files.size(), {}, [&](std::size_t i) { out[i] = sha256_hex(files[i].bytes); });
    return out;
}
// Stores each streamed byte of a finished package once (files: the RPAK, then its STARPAKs). Returns the receipt field
// that names the game files the package now streams from.
std::string share_streams(MapAssetIsolationResult &next, const GameStreams *game, const std::atomic_bool *cancel)
{
    std::vector<StreamBank> banks;
    for (std::size_t i = 1; i < next.files.size(); ++i)
    {
        StreamBank bank;
        bank.leaf = next.files[i].path;
        bank.data = next.files[i].bytes;
        banks.push_back(std::move(bank));
    }
    Bytes *const package = &next.files[0].bytes;
    const auto report = deduplicate_streams(std::span(&package, 1), banks, game, cancel);
    next.warnings.insert(next.warnings.end(), report.notes.begin(), report.notes.end());
    for (std::size_t i = 0; i < banks.size(); ++i)
        compact_stream_bank(next.files[i + 1].bytes, banks[i]);
    std::erase_if(next.files, [](const auto &file) { return file.bytes.empty(); });
    std::string out = ",\"game_streams\":[";
    for (std::size_t i = 0; i < report.game_files.size(); ++i)
    {
        const auto &file = report.game_files[i];
        out += std::string(i ? "," : "") + "{\"path\":" + json_string(file.declared) +
               ",\"bytes\":" + std::to_string(file.bytes) + ",\"optional\":" + (file.optional ? "true" : "false") + '}';
    }
    return out + ']';
}
} // namespace
bool optional_stream_absent(const Package &p, const Asset &a)
{
    const auto slot = std::size_t(a.optional_streaming_offset & 4095);
    if (a.optional_streaming_offset == UINT64_MAX || slot >= p.optional_streaming_paths.size())
        return false;
    std::error_code failed;
    return !fs::exists(cached_streaming_companion(p.path, p.optional_streaming_paths[slot]), failed) && !failed;
}
void read_streams_of(std::span<const Package> packages, MapAssetIsolationOptions &o)
{
    o.read_stream = [packages](std::size_t i, const Asset &a, std::uint64_t bytes, bool optional) {
        need(i < packages.size(), "Isolation stream provider is outside the loaded packages");
        return read_asset_stream(packages[i], a, bytes, optional);
    };
    o.read_stream_into = [packages](std::size_t i, const Asset &a, std::span<std::uint8_t> out, bool optional) {
        need(i < packages.size(), "Isolation stream provider is outside the loaded packages");
        read_asset_stream_into(packages[i], a, out, optional);
    };
    o.optional_absent = [packages](std::size_t i, const Asset &a) {
        return i < packages.size() && optional_stream_absent(packages[i], a);
    };
}
std::set<std::uint64_t> models_without_static_materials(
    std::span<const Package> packages, const std::set<std::uint64_t> &models,
    const std::function<Bytes(std::size_t, const Asset &, std::uint64_t, bool)> &read_stream)
{
    std::set<std::uint64_t> out;
    MapAssetIsolationOptions o;
    o.static_prop_models = models;
    o.read_stream = read_stream;
    // Each model is judged on its own from the source packages (its Studio data, its materials, its meshes), so the
    // models are judged on all workers, each with a reader of its own; the GUID index and the layouts are shared.
    const std::vector<std::uint64_t> guids(models.begin(), models.end());
    const auto index = loaded_guid_index(packages);
    std::vector<char> lacks(guids.size());
    map_parallel_for(guids.size(), {}, [&](std::size_t i) {
        try
        {
            Builder b{packages, o};
            b.guid_index = index;
            b.layouts.held.resize(packages.size());
            lacks[i] = b.lacks_static_material(guids[i]);
        }
        catch (const std::exception &)
        {
            // Unreadable here is unreadable to the isolation, which names the model and the reason.
        }
    });
    for (std::size_t i = 0; i < guids.size(); ++i)
        if (lacks[i])
            out.insert(guids[i]);
    return out;
}
bool isolate_map_assets(std::span<const Package> packages, const MapAssetIsolationOptions &o,
                        MapAssetIsolationResult &out, std::string &error)
{
    if (o.dropped)
        o.dropped->clear();
    try
    {
        need(map_name_valid(o.map_name), map_name_problem(o.map_name));
        const CompanionReadScope companions; // 1 probe per streaming companion for the whole pack
        std::vector<PhaseTiming> phases;
        PhaseClock clock{phases};
        Builder b{packages, o};
        b.clock = &clock;
        b.graph();
        clock.mark("private identities");
        b.collect_all();
        clock.mark("asset data");
        MapAssetIsolationResult next;
        if (b.nodes.empty()) // every root was left out
        {
            out = std::move(next);
            error.clear();
            return true;
        }
        b.project_cubemaps(next.projected_shaders, next.flat_shaders);
        clock.mark("cubemap boxes");
        next.identities = b.identities;
        next.warnings = std::move(b.warnings);
        next.notes = std::move(b.notes);
        auto name = "resource_" + o.map_name + "_assets.rpak";
        next.files.push_back({name, b.finish()});
        clock.mark("package image");
        auto finish_stream = [&](Bytes &bytes, const std::vector<std::pair<U, U>> &chunks, const std::string &path) {
            if (bytes.empty())
                return;
            for (auto [offset, size] : chunks)
            {
                append(bytes, offset, 8);
                append(bytes, size, 8);
            }
            append(bytes, chunks.size(), 8);
            next.files.push_back({path, std::move(bytes)});
        };
        auto stem = "resource_" + o.map_name + "_assets";
        finish_stream(b.stream, b.stream_chunks, stem + ".starpak");
        finish_stream(b.optstream, b.opt_chunks, stem + "_optional.starpak");
        const auto game_streams = share_streams(next, o.game_streams.get(), o.cancel);
        clock.mark("streamed data");
        std::ostringstream receipt;
        receipt << "{\"schema\":\"resource-map-asset-isolation-v1\",\"map\":" << json_string(o.map_name)
                << ",\"engine_ready\":false,\"profile\":\"s3-static-typed-subset-v1\",\"files\":[";
        const auto hashes = file_hashes(next.files);
        clock.mark("output hashes");
        for (std::size_t i = 0; i < next.files.size(); ++i)
        {
            if (i)
                receipt << ',';
            auto &f = next.files[i];
            receipt << "{\"path\":" << json_string(f.path) << ",\"bytes\":" << f.bytes.size()
                    << ",\"sha256\":" << json_string(hashes[i]) << '}';
        }
        receipt << "],\"identities\":[";
        for (std::size_t i = 0; i < next.identities.size(); ++i)
        {
            auto &x = next.identities[i];
            if (i)
                receipt << ',';
            receipt << "{\"source_guid\":" << json_string(hex64(x.source_guid))
                    << ",\"private_guid\":" << json_string(hex64(x.private_guid))
                    << ",\"source_sha256\":" << json_string(b.source_hashes[x.package_index])
                    << ",\"source_name\":" << json_string(x.source_name)
                    << ",\"private_name\":" << json_string(x.private_name) << ",\"type\":" << json_string(x.type)
                    << '}';
        }
        receipt << ']' << game_streams << '}';
        next.receipt_json = receipt.str();
        need(validate_map_asset_isolation(next, error, {}, hashes), error);
        clock.mark("receipt and validation");
        next.phases = std::move(phases);
        next.structurally_valid = true;
        out = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        if (o.dropped)
            o.dropped->clear();
        error = e.what();
        return false;
    }
}
bool derive_map_asset_package(std::span<const Package> packages, MapAssetIsolationOptions o, OutputFile &out,
                              std::vector<MapAssetPrivateIdentity> &identities, std::string &error)
{
    try
    {
        need(map_name_valid(o.map_name), map_name_problem(o.map_name));
        o.external_references = true;
        Builder b{packages, o};
        b.graph();
        b.collect_all();
        need(b.stream.empty() && b.optstream.empty(), "Derived packages cannot carry streamed data");
        auto ns = sha256_hex(std::span<const std::uint8_t>(
                                 reinterpret_cast<const std::uint8_t *>(o.identity_namespace.data()),
                                 o.identity_namespace.size()))
                      .substr(0, 16);
        out = {"resource_" + o.map_name + "_derived_" + ns + ".rpak", b.finish()};
        identities = b.identities;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool revise_native_package(std::span<const Package> packages, const MapAssetIsolationResult &base,
                           std::span<const NativePackageReplacement> replacements,
                           const MapAssetIsolationOptions &options, MapAssetIsolationResult &out, std::string &error)
{
    try
    {
        if (!validate_map_asset_isolation(base, error))
            throw Error(error);
        need(packages.size() >= 2 && packages[0].storage &&
                 packages[0].storage->sha256() == sha256_hex(base.files[0].bytes),
             "Revision base snapshot differs from validated isolation");
        need(!replacements.empty(), "Revision requires explicit replacements");
        rapidjson::Document prior;
        prior.Parse(base.receipt_json.data(), base.receipt_json.size());
        need(!prior.HasParseError() && prior.IsObject() && prior.HasMember("map") && prior["map"].IsString() &&
                 options.map_name == prior["map"].GetString(),
             "Revision scope differs from base isolation");
        RevisionProfile revision;
        revision.base = &base;
        std::map<U, std::size_t> old;
        for (std::size_t i = 0; i < base.identities.size(); ++i)
        {
            const auto &id = base.identities[i];
            need(old.emplace(id.private_guid, i).second, "Duplicate base revision identity");
            revision.retained[{0, id.private_guid}] = i;
            revision.original_hashes.push_back(prior["identities"][unsigned(i)]["source_sha256"].GetString());
        }
        std::set<std::pair<std::size_t, U>> providers;
        for (const auto &row : replacements)
        {
            need(old.contains(row.existing_guid) && row.provider_package > 0 && row.provider_package < packages.size(),
                 "Revision replacement owner is absent");
            const auto &id = base.identities[old.at(row.existing_guid)];
            const auto &p = packages[row.provider_package];
            auto it = std::find_if(p.assets.begin(), p.assets.end(),
                                   [&](const auto &a) { return a.guid == row.provider_guid; });
            need(it != p.assets.end() && id.type == "matl" && it->type == id.type && it->version == 15 &&
                     it->header.size == 256,
                 "Revision replacement type/version differs from MATL15 base");
            need(row.provider_guid == row.existing_guid && it->name == id.private_name,
                 "Revision requires exact existing private material GUID/name from the replacement provider");
            need(revision.replacements
                         .emplace(row.existing_guid, Node{row.provider_package, std::size_t(it - p.assets.begin())})
                         .second &&
                     providers.insert({row.provider_package, row.provider_guid}).second,
                 "Duplicate revision replacement");
            revision.retained[{row.provider_package, row.provider_guid}] = old.at(row.existing_guid);
        }
        // An explicit replacement is the only allowed duplicate definition. New data
        // is restricted to shader closure; textures/models and all streams come from base.
        std::map<U, std::size_t> occupied;
        for (const auto &a : packages[0].assets)
            occupied.emplace(a.guid, 0);
        for (std::size_t pi = 1; pi < packages.size(); ++pi)
            for (const auto &a : packages[pi].assets)
            {
                need(a.type == "shdr" || a.type == "shds" || (a.type == "matl" && providers.contains({pi, a.guid})),
                     "Revision provider has unrelated/unsupported nonshader asset");
                auto [it, inserted] = occupied.emplace(a.guid, pi);
                if (!inserted)
                    need(it->second == 0 && providers.contains({pi, a.guid}),
                         "Unrelated duplicate GUID across revision providers");
            }
        auto o = options;
        o.roots.clear();
        for (const auto &a : std::span(packages[0].assets).first(whole_assets(packages[0])))
            o.roots.push_back({0, a.guid});
        Builder b{packages, o, &revision};
        b.graph();
        for (std::size_t pi = 1; pi < packages.size(); ++pi)
            for (const auto &a : packages[pi].assets)
                need(b.selected.contains({pi, a.guid}),
                     "Revision provider contains assets outside the replacement dependency closure");
        b.collect_all();
        U retained_allocations = 0, retained_bytes = 0;
        for (const auto &block : b.blocks)
            if (block.source.package == 0)
            {
                need(block.source_size == block.bytes.size(), "Revision expanded an unchanged source allocation");
                auto source = packages[0].view().slice(block.source.offset, block.source_size).bytes;
                need(std::equal(source.begin(), source.end(), block.bytes.begin()),
                     "Revision changed an unselected native payload before pointer relocation");
                ++retained_allocations;
                retained_bytes += block.bytes.size();
            }
        MapAssetIsolationResult next;
        next.identities = b.identities;
        next.files.push_back({base.files[0].path, b.finish()});
        auto finish_stream = [&](Bytes &bytes, const std::vector<std::pair<U, U>> &chunks, const std::string &name) {
            if (bytes.empty())
                return;
            for (auto [offset, size] : chunks)
            {
                append(bytes, offset, 8);
                append(bytes, size, 8);
            }
            append(bytes, chunks.size(), 8);
            next.files.push_back({name, std::move(bytes)});
        };
        auto stem = "resource_" + o.map_name + "_assets";
        finish_stream(b.stream, b.stream_chunks, stem + ".starpak");
        finish_stream(b.optstream, b.opt_chunks, stem + "_optional.starpak");
        // A base made before streams were shared keeps them as they are.
        std::string game_streams;
        if (const auto shared = prior.FindMember("game_streams");
            shared != prior.MemberEnd() && shared->value.IsArray())
        {
            need(shared->value.Empty() || o.game_streams,
                 "The base package streams from the game's own files; set the game folder to revise it");
            game_streams = share_streams(next, shared->value.Empty() ? nullptr : o.game_streams.get(), o.cancel);
        }
        need(next.files.size() == base.files.size(), "Revision stream output set differs from base");
        for (std::size_t i = 1; i < next.files.size(); ++i)
            need(next.files[i].path == base.files[i].path && next.files[i].bytes == base.files[i].bytes,
                 "Revision changed an existing native stream allocation/file");
        std::ostringstream receipt;
        receipt << "{\"schema\":\"resource-map-asset-isolation-v1\",\"map\":" << json_string(o.map_name)
                << ",\"engine_ready\":false,\"profile\":\"s3-static-typed-subset-v1\",\"files\":[";
        const auto hashes = file_hashes(next.files);
        for (std::size_t i = 0; i < next.files.size(); ++i)
        {
            if (i)
                receipt << ',';
            const auto &f = next.files[i];
            receipt << "{\"path\":" << json_string(f.path) << ",\"bytes\":" << f.bytes.size()
                    << ",\"sha256\":" << json_string(hashes[i]) << '}';
        }
        receipt << "],\"identities\":[";
        for (std::size_t i = 0; i < next.identities.size(); ++i)
        {
            if (i)
                receipt << ',';
            const auto &x = next.identities[i];
            receipt << "{\"source_guid\":" << json_string(hex64(x.source_guid))
                    << ",\"private_guid\":" << json_string(hex64(x.private_guid))
                    << ",\"source_sha256\":" << json_string(b.identity_hashes.at(i))
                    << ",\"source_name\":" << json_string(x.source_name)
                    << ",\"private_name\":" << json_string(x.private_name) << ",\"type\":" << json_string(x.type)
                    << '}';
        }
        receipt << ']' << game_streams
                << ",\"revision\":{\"schema\":\"resource-native-package-revision-v1\",\"base_isolation_sha256\":"
                << json_string(sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(base.receipt_json.data()),
                                                    base.receipt_json.size())))
                << ",\"base_package_sha256\":" << json_string(sha256_hex(base.files[0].bytes))
                << ",\"retained_allocations\":" << retained_allocations
                << ",\"retained_allocation_bytes\":" << retained_bytes
                << ",\"streams_byte_identical\":true,\"identity_aliases_inherited_from_base\":true,\"replacements\":[";
        for (std::size_t i = 0; i < replacements.size(); ++i)
        {
            if (i)
                receipt << ',';
            const auto &r = replacements[i];
            receipt << "{\"existing_guid\":" << json_string(hex64(r.existing_guid))
                    << ",\"provider_guid\":" << json_string(hex64(r.provider_guid))
                    << ",\"provider_package_sha256\":" << json_string(b.source_hashes.at(r.provider_package)) << '}';
        }
        receipt << "],\"added_shader_assets\":" << next.identities.size() - base.identities.size() << "}}";
        next.receipt_json = receipt.str();
        if (!validate_map_asset_isolation(next, error, {}, hashes))
            throw Error(error);
        // Compare the same native inventory view used to load the base. Metadata-only
        // parsing intentionally leaves SHDR/SHDS names unresolved and retains TXTR
        // header names, whereas native inventory normalizes these to their GUID route.
        auto parsed = parse_normalized_rpak(path_utf8(next.files[0].path), next.files[0].bytes);
        for (const auto &old_asset : std::span(packages[0].assets).first(whole_assets(packages[0])))
        {
            auto it = std::find_if(parsed.assets.begin(), parsed.assets.end(),
                                   [&](const auto &a) { return a.guid == old_asset.guid; });
            need(it != parsed.assets.end() && it->name == old_asset.name && it->type == old_asset.type,
                 "Revision existing native identity differs: " + old_asset.type + ":" + hex64(old_asset.guid) +
                     " old=" + old_asset.name +
                     " new=" + (it == parsed.assets.end() ? std::string("<missing>") : it->name));
            if (old_asset.type == "mdl_")
            {
                auto before = native_model_studio_bytes(packages[0], old_asset),
                     after = native_model_studio_bytes(parsed, *it);
                need(std::equal(before.begin(), before.end(), after.begin(), after.end()),
                     "Revision altered unchanged Studio model payload");
            }
        }
        next.structurally_valid = true;
        out = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

bool validate_map_asset_isolation(const MapAssetIsolationResult &input, std::string &error,
                                  std::span<const StoragePtr> mappings, std::span<const std::string> known_sha256)
{
    try
    {
        need(!input.files.empty() && !input.identities.empty() && input.identities.size() <= INT32_MAX,
             "Isolation output set is outside supported profile");
        rapidjson::Document receipt;
        receipt.Parse(input.receipt_json.data(), input.receipt_json.size());
        need(!receipt.HasParseError() && receipt.IsObject(), "Malformed isolation receipt");
        auto text = [](const rapidjson::Value &v, const char *key) -> std::string {
            need(v.IsObject() && v.HasMember(key) && v[key].IsString(), "Isolation receipt string field is absent");
            return {v[key].GetString(), v[key].GetStringLength()};
        };
        need(text(receipt, "schema") == "resource-map-asset-isolation-v1" &&
                 text(receipt, "profile") == "s3-static-typed-subset-v1",
             "Unsupported isolation receipt schema/profile");
        need(receipt.HasMember("files") && receipt["files"].IsArray() && receipt["files"].Size() == input.files.size(),
             "Isolation receipt file set differs");
        need(receipt.HasMember("identities") && receipt["identities"].IsArray() &&
                 receipt["identities"].Size() == input.identities.size(),
             "Isolation receipt identity set differs");
        need(mappings.empty() || mappings.size() == input.files.size(), "Isolation mapping count differs");
        std::map<std::string, std::span<const std::uint8_t>> files;
        const auto contents = [&](std::size_t i) {
            return !mappings.empty() && mappings[i] ? mappings[i]->span()
                                                    : std::span<const std::uint8_t>(input.files[i].bytes);
        };
        std::vector<std::string> hashes(input.files.size());
        need(known_sha256.empty() || known_sha256.size() == hashes.size(), "Isolation hash count differs");
        map_parallel_for(hashes.size(), {}, [&](std::size_t i) {
            hashes[i] = known_sha256.empty() || known_sha256[i].empty() ? sha256_hex(contents(i)) : known_sha256[i];
        });
        for (std::size_t i = 0; i < input.files.size(); ++i)
        {
            auto &f = input.files[i];
            const auto bytes = contents(i);
            need(checked_relative(f.path).filename() == path_utf8(f.path) && files.emplace(f.path, bytes).second,
                 "Isolation file path is nonlocal/duplicate");
            auto &r = receipt["files"][unsigned(i)];
            need(text(r, "path") == f.path && text(r, "sha256") == hashes[i] && r.HasMember("bytes") &&
                     r["bytes"].IsUint64() && r["bytes"].GetUint64() == bytes.size(),
                 "Isolation receipt file identity mismatch");
        }
        auto &pfile = input.files[0];
        check_header(View{files.at(pfile.path)});
        auto p = !mappings.empty() && mappings[0] ? parse_normalized_rpak_metadata(path_utf8(pfile.path), mappings[0])
                                                  : parse_normalized_rpak_metadata(path_utf8(pfile.path), pfile.bytes);
        need(whole_assets(p) == input.identities.size(), "Isolation identity inventory differs from native output");
        auto stream_file = [&](const std::string &path) {
            auto route = checked_relative(path);
            auto root = route.parent_path();
            if (!root.empty())
            {
                std::vector<std::string> parts;
                for (const auto &part : root)
                    parts.push_back(path_text(part));
                need(parts.size() == 4 && parts[0] == "mods" && !parts[1].empty() && parts[2] == "paks" &&
                         parts[3] == "Win64",
                     "Isolated stream path has an unsupported runtime root");
            }
            auto found = files.find(path_text(route.filename()));
            need(found != files.end(), "Isolated STARPAK is missing");
            return found->second;
        };
        // Files of the game itself: only their size is known here, not their entries.
        std::map<std::pair<std::string, bool>, U> game_files;
        if (const auto shared = receipt.FindMember("game_streams"); shared != receipt.MemberEnd())
        {
            need(shared->value.IsArray(), "Isolation receipt game stream list is malformed");
            for (const auto &row : shared->value.GetArray())
            {
                const auto path = text(row, "path");
                need(row.HasMember("bytes") && row["bytes"].IsUint64() && row.HasMember("optional") &&
                         row["optional"].IsBool() && checked_relative(path).has_parent_path() &&
                         game_files.try_emplace({path, row["optional"].GetBool()}, row["bytes"].GetUint64()).second,
                     "Isolation receipt game stream is malformed");
            }
        }
        std::map<std::string, std::map<U, U>> chunks;
        for (const bool optional : {false, true})
            for (auto &path : optional ? p.optional_streaming_paths : p.streaming_paths)
            {
                if (game_files.contains({path, optional}))
                    continue;
                auto v = View{stream_file(path)};
                need(v.size() >= 4104 && v.u32(0) == 0x6b505253 && v.u32(4) == 1, "Invalid isolated STARPAK header");
                auto n = v.u64(v.size() - 8);
                need(n <= (v.size() - 4104) / 16, "Invalid isolated STARPAK footer");
                auto table = v.size() - 8 - n * 16;
                U end = 4096;
                for (U i = 0; i < n; ++i)
                {
                    auto off = v.u64(table + i * 16), size = v.u64(table + i * 16 + 8);
                    need(off == end && !(off & 4095) && size && !(size & 4095) && off <= table && size <= table - off,
                         "Invalid isolated STARPAK allocation");
                    need(chunks[path].emplace(off, size).second, "Duplicate isolated stream allocation");
                    end = off + size;
                }
                need(end == table, "Isolated STARPAK has unowned payload/trailing bytes");
            }
        need(files.size() == 1 + chunks.size(), "Unreferenced isolated output file");
        std::set<U> ids, old;
        for (std::size_t i = 0; i < input.identities.size(); ++i)
        {
            auto &x = input.identities[i];
            auto &r = receipt["identities"][unsigned(i)];
            // Only a model or a type found by its name may keep the shipped identity, and then both its name and GUID.
            const bool kept = x.private_guid == x.source_guid;
            need(x.private_guid == string_to_guid(x.private_name) &&
                     (!kept || ((x.type == "mdl_" || keeps_name(x.type)) && x.private_name == x.source_name)),
                 "Private identity hash mismatch");
            need(ids.insert(x.private_guid).second, "Duplicate private identity");
            if (!kept)
                old.insert(x.source_guid);
            need(text(r, "private_guid") == hex64(x.private_guid) && text(r, "source_guid") == hex64(x.source_guid) &&
                     text(r, "source_name") == x.source_name && text(r, "private_name") == x.private_name &&
                     text(r, "type") == x.type && text(r, "source_sha256").size() == 64,
                 "Isolation receipt mapping mismatch");
        }
        // The engine consumes one readiness credit for the asset itself;
        // The engine consumes one for each completed provider relation. Final GUID
        // pointer binding must not run while a required shader/texture is incomplete.
        {
            auto v = p.view();
            U table = 128 + U(v.u16(72)) + v.u16(74) + U(v.u16(76)) * 16 + U(v.u16(78)) * 12 + U(v.u32(84)) * 8;
            U relations = table + U(whole_assets(p)) * 80 + U(v.u32(92)) * 8;
            std::map<U, std::size_t> index;
            for (std::size_t i = 0; i < whole_assets(p); ++i)
                index.emplace(p.assets[i].guid, i);
            std::vector<std::set<std::size_t>> users(whole_assets(p));
            std::vector<unsigned> pending(whole_assets(p));
            for (std::size_t user = 0; user < whole_assets(p); ++user)
            {
                std::set<std::size_t> providers;
                for (U guid : p.assets[user].dependencies)
                    if (guid)
                    {
                        auto found = index.find(guid);
                        need(found != index.end(), "Isolated readiness graph has an external provider");
                        if (found->second != user)
                            providers.insert(found->second);
                    }
                pending[user] = unsigned(providers.size());
                need(v.u16(table + U(user) * 80 + 50) == providers.size() + 1,
                     "Isolated native readiness counter does not wait for all dependencies");
                for (auto provider : providers)
                    users[provider].insert(user);
            }
            for (std::size_t i = 0; i < whole_assets(p); ++i)
            {
                auto row = table + U(i) * 80;
                auto start = v.u32(row + 52), count = v.u32(row + 60);
                need(count == users[i].size(), "Isolated native dependent relation count differs from GUID graph");
                std::set<std::size_t> actual;
                for (U j = 0; j < count; ++j)
                    need(actual.insert(v.u32(relations + (U(start) + j) * 4)).second,
                         "Duplicate isolated native dependent relation");
                need(actual == users[i], "Isolated native dependent relation points to the wrong consumer");
            }
            std::vector<std::size_t> ready;
            for (std::size_t i = 0; i < pending.size(); ++i)
                if (!pending[i])
                    ready.push_back(i);
            for (std::size_t at = 0; at < ready.size(); ++at)
                for (auto user : users[ready[at]])
                    if (--pending[user] == 0)
                        ready.push_back(user);
            need(ready.size() == whole_assets(p), "Isolated dependency cycle cannot reach native ready state");
        }
        // Each asset is checked on its own against tables that are complete by now, so the assets are checked on all
        // workers. The failure reported is that of the first asset in order, as when they were checked one by one.
        map_parallel_for_ordered(whole_assets(p), {}, [&](std::size_t i) {
            auto &a = p.assets[i];
            auto &x = input.identities[i];
            need(a.guid == x.private_guid && a.type == x.type && !old.contains(a.guid),
                 "Native private inventory mismatch");
            for (U g : a.dependencies)
                need(!g || ids.contains(g), "Isolated output has unresolved/nonprivate dependency");
            std::array<U, 2> stream_lengths{};
            auto v = p.view();
            auto h = a.header.offset;
            if (a.type == "txtr")
            {
                need(a.version == 8 && a.header.size == 56 && v.u64(h) == a.guid,
                     "Isolated TXTR8 header identity mismatch");
                auto sizes = texture_allocations(v, h);
                if (sizes[0])
                {
                    need(a.data.offset != 0, "Isolated resident texture CPU allocation missing");
                    (void)page_of(p, a.data.offset, sizes[0]);
                }
                else
                    need(!a.data.offset, "Isolated texture has unexplained CPU allocation");
                stream_lengths = {sizes[1], sizes[2]};
            }
            else if (a.type == "mdl_")
            {
                need(a.version == 10 && a.header.size == 120, "Isolated model is outside MDL10 profile");
                auto studio = native_model_studio_bytes(p, a);
                auto sv = View{studio};
                need(sv.u32(0) == 0x54534449 && sv.u32(4) == 54 && sv.cstring(16, 64) == x.private_name.substr(0, 63),
                     "Isolated Studio identity/header mismatch");
                auto count = sv.u32(208), start = sv.u32(212);
                need(start <= studio.size() && U(count) * 12 <= studio.size() - start,
                     "Isolated Studio material table is invalid");
                auto types = sv.u32(204);
                need(types <= studio.size() && count <= studio.size() - types && (!count || types > 0),
                     "Isolated Studio shader-family table is invalid");
                for (U j = 0; j < count; ++j)
                    need(!sv.u64(start + j * 12 + 4) || ids.contains(sv.u64(start + j * 12 + 4)),
                         "Isolated Studio material escaped private closure");
                auto phy = sv.u32(476);
                if (phy)
                    (void)pointer(p, h + 32, phy);
                if (v.u32(h + 48) != UINT32_MAX && v.u64(h + 48) != 0)
                {
                    auto at = pointer(p, h + 48, 224);
                    validate_vg(v.slice(at, v.u32(at + 12)));
                }
                stream_lengths[0] = v.u32(h + 72);
            }
            else if (a.type == "arig")
            {
                need(a.version == 4 && a.header.size == 40, "Isolated rig type/version mismatch");
                auto exported = export_model(p, a);
                need(!exported.files.empty() && exported.files.front().path == x.private_name,
                     "Isolated rig private filename ownership mismatch");
                auto sv = View{exported.files.front().bytes};
                need(sv.cstring(16, 64) == x.private_name, "Isolated rig Studio identity mismatch");
            }
            else if (a.type == "aseq")
            {
                need(a.version == 7 && a.header.size == 48, "Isolated sequence type/version mismatch");
                auto exported = export_sequence(p, a, {});
                need(exported.files.size() == 1 && exported.files[0].path == x.private_name,
                     "Isolated sequence private filename ownership mismatch");
            }
            else if (a.type == "txan")
            {
                (void)sheet_sizes(p, a);
            }
            else if (a.type == "stgs" || a.type == "stlt")
            {
                need(isolated_type(a) && a.name == x.private_name, "Isolated settings identity mismatch");
            }
            else if (a.type == "shdr" || a.type == "shds")
            {
                need(shader_blocker(p, a).empty(), "Isolated shader does not pass its native typed decoder");
                if (a.type == "shdr")
                {
                    unsigned count = v.u8(h + 9);
                    if (count == 255)
                    {
                        count = v.u8(h + 10) ? 2 : 1;
                        for (U f : {11ull, 12ull, 15ull})
                            if (v.u8(h + f))
                                count *= 2;
                    }
                    if (count)
                    {
                        auto slots = pointer(p, h + 16, U(count) * 16);
                        for (U j = 0; j < U(count) * 16; ++j)
                            need(v.u8(slots + j) == 0,
                                 "Isolated SHDR12 runtime object slots are not fresh zeroed storage");
                    }
                }
            }
            else if (!a.blocker.empty())
                throw Error("Isolated native typed decoder refused " + a.type + ":" + hex64(a.guid) + ": " + a.blocker);
            for (bool optional : {false, true})
            {
                auto handle = optional ? a.optional_streaming_offset : a.streaming_offset;
                auto count = stream_lengths[optional ? 1 : 0];
                if (handle == UINT64_MAX)
                {
                    need(count == 0, "Isolated native header expects missing stream allocation");
                    continue;
                }
                auto &paths = optional ? p.optional_streaming_paths : p.streaming_paths;
                need(count > 0 && (handle & 4095) < paths.size(), "Isolated asset has an unexplained stream handle");
                auto &path = paths[std::size_t(handle & 4095)];
                auto off = handle & ~U(4095);
                if (const auto game = game_files.find({path, optional}); game != game_files.end())
                {
                    need(off >= 4096 && off <= game->second && ((count + 4095) & ~U(4095)) <= game->second - off,
                         "Isolated asset streams from outside the game file");
                    continue;
                }
                const auto allocated = chunks.find(path); // read only: the assets are checked side by side
                need(allocated != chunks.end() && allocated->second.contains(off) &&
                         allocated->second.at(off) == ((count + 4095) & ~U(4095)),
                     "Isolated asset stream allocation length mismatch");
                if (a.type == "mdl_")
                    validate_vg(View{stream_file(path)}.slice(off, count));
            }
        });
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
} // namespace rsr::map
