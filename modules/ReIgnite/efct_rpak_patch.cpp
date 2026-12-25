// Save edited EFCT definitions into an existing S3 RPak8 (see rsr/efct_rpak_patch.hpp).
//
// Strategy (incremental, same model as PatchDocument's grown-text pages):
//  * Obtain the normalized standalone v8 image the same way the package loader does
//    (raw, RTech/Zstd decode, or reconstruct_rpak_chain for patch chains).
//  * Encode every edited definition with the shared encoder (rsr::efct_edit::encode_efct_asset,
//    shipped effects.rpak layout) and pack the blocks into new data pages of the segment that
//    already holds EFCT data (16-aligned, <= 64 KiB per page unless one asset is larger).
//  * Replaced assets keep their 16-byte head in place; only the head's data PagePtr is
//    repointed (its pointer descriptor already exists) and pageEnd is raised. Added assets get
//    heads in one new page of the segment that holds EFCT heads and a cloned EFCT asset entry.
//  * Old element data is left orphaned; every other byte of every page is preserved.
//  * Pointer descriptors for new pages are appended (logical page order kept), table counts,
//    segment sizes and file sizes are fixed, and the result is written uncompressed (flags 0).
#include "modules/ReIgnite/efct_rpak_patch.hpp"
#include "formats/efct_edit.hpp"
#include "formats/rpak.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/rpak_codec.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <string_view>
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace rsr::efct_edit
{
namespace
{
using U = std::uint64_t;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void require(bool ok, const char *message)
{
    if (!ok)
        throw Error("EFCT RPak save: " + std::string(message));
}
void require(bool ok, const std::string &message)
{
    if (!ok)
        throw Error("EFCT RPak save: " + std::string(message));
}
template <class T> T get(std::span<const std::uint8_t> b, U at)
{
    require(at <= b.size() && sizeof(T) <= b.size() - at, "read outside image");
    T v;
    std::memcpy(&v, b.data() + at, sizeof(T));
    return v;
}
template <class T> void put(Bytes &b, U at, T v)
{
    require(at <= b.size() && sizeof(T) <= b.size() - at, "write outside image");
    std::memcpy(b.data() + at, &v, sizeof(T));
}
std::string guid_text(U guid)
{
    return "0x" + hex64(guid);
}

// ---- package layout ------------------------------------------------------------------------
struct Layout
{
    U segments = 0, pages = 0, relocs = 0, assets = 0, guids = 0, dependents = 0, data = 0;
    U segment_count = 0, page_count = 0, reloc_count = 0, asset_count = 0, guid_count = 0, dependent_count = 0;
    std::vector<U> page_offset;
    std::vector<std::uint32_t> page_segment, page_size;
};
Layout layout(std::span<const std::uint8_t> b)
{
    Layout l;
    l.segment_count = get<std::uint16_t>(b, 76);
    l.page_count = get<std::uint16_t>(b, 78);
    l.reloc_count = get<std::uint32_t>(b, 84);
    l.asset_count = get<std::uint32_t>(b, 88);
    l.guid_count = get<std::uint32_t>(b, 92);
    l.dependent_count = get<std::uint32_t>(b, 96);
    l.segments = 128 + U(get<std::uint16_t>(b, 72)) + get<std::uint16_t>(b, 74);
    l.pages = l.segments + 16 * l.segment_count;
    l.relocs = l.pages + 12 * l.page_count;
    l.assets = l.relocs + 8 * l.reloc_count;
    l.guids = l.assets + 80 * l.asset_count;
    l.dependents = l.guids + 8 * l.guid_count;
    l.data = l.dependents + 4 * l.dependent_count;
    U at = l.data;
    for (U i = 0; i < l.page_count; ++i)
    {
        l.page_segment.push_back(get<std::uint32_t>(b, l.pages + i * 12));
        l.page_size.push_back(get<std::uint32_t>(b, l.pages + i * 12 + 8));
        l.page_offset.push_back(at);
        at += l.page_size.back();
    }
    require(at == b.size(), "page data does not end at the image end");
    return l;
}
U resolve(const Layout &l, std::span<const std::uint8_t> b, U field)
{
    const auto page = get<std::uint32_t>(b, field), offset = get<std::uint32_t>(b, field + 4);
    require(page < l.page_count && offset <= l.page_size[page], "page pointer out of range");
    return l.page_offset[page] + offset;
}
bool absent(std::span<const std::uint8_t> b, U at)
{
    return get<std::uint32_t>(b, at) == 0xffffffffU || get<U>(b, at) == 0;
}
std::string cstring(const Layout &l, std::span<const std::uint8_t> b, U field)
{
    if (absent(b, field))
        return {};
    const auto at = resolve(l, b, field);
    std::string s;
    for (U i = at; i < b.size() && b[i]; ++i)
        s.push_back(static_cast<char>(b[i]));
    return s;
}
std::string element_id(const Bytes &header)
{
    return header.size() >= 24 ? std::string(header.begin() + 8, header.begin() + 24) : std::string();
}

// Normalized standalone v8 image of `source`, as the package loader produces it.
Bytes load_image(const fs::path &source, std::vector<std::string> &warnings)
{
    auto bytes = read_file(source);
    const View v{bytes};
    v.require(0, 128);
    require(v.u32(0) == 0x6b615052, "not an RPak: " + path_text(source));
    require(v.u16(4) == 8, "EFCT2 saving requires an S3 RPak v8 source");
    if (v.u16(80))
    {
        auto chain = reconstruct_rpak_chain(source);
        warnings.push_back(
            "Patch chain (" + std::to_string(chain.inputs.size()) +
            " inputs) flattened: output is a standalone v8 RPak holding the merged chain plus the edits; "
            "the lower chain files are not modified.");
        return std::move(chain.image);
    }
    if (!(v.u16(6) & 0x8300))
        return bytes;
    auto image = decode_rpak_storage(bytes);
    const auto flags = static_cast<std::uint16_t>(v.u16(6) & ~0x8300U);
    put<std::uint16_t>(image, 6, flags);
    put<U>(image, 24, image.size());
    warnings.push_back("Compressed source expanded; output is written uncompressed.");
    return image;
}
}

// ---- in-memory patch ----------------------------------------------------------------------
Bytes patch_rpak_image(Bytes image, std::span<const EfctDefinition> definitions, const RpakSaveOptions &options,
                       RpakSaveResult *report)
{
    RpakSaveResult local;
    auto &result = report ? *report : local;
    require(!definitions.empty(), "no definitions to save");
    const auto src = parse_normalized_rpak_metadata("efct-rpak-patch-source.rpak", std::move(image));
    const std::span<const std::uint8_t> b{*src.storage};
    require(get<std::uint16_t>(b, 6) == 0 || get<std::uint16_t>(b, 6) == 1, "source image is not normalized");
    const auto l = layout(b);
    std::unordered_map<U, std::size_t> by_guid;
    for (const auto &a : src.assets)
        by_guid[a.guid] = a.index;
    // Segment roles are inferred from an existing EFCT2 asset (head page / data block page).
    const Asset *exemplar = nullptr;
    for (const auto &a : src.assets)
        if (a.type == "efct" && a.version == 2 && a.header.size == 16 && get<U>(b, a.header.offset + 8) == 1)
        {
            exemplar = &a;
            break;
        }
    require(exemplar != nullptr, "package holds no EFCT2 asset to infer head/data segments from");
    const U exemplar_entry = l.assets + exemplar->index * 80;
    const auto head_segment = l.page_segment.at(get<std::uint32_t>(b, exemplar_entry + 16)),
               data_segment = l.page_segment.at(get<std::uint32_t>(b, exemplar->header.offset));
    auto segment_align = [&](U s) {
        return U(get<std::uint32_t>(b, l.segments + s * 16 + 4));
    };

    struct Plan
    {
        const EfctDefinition *definition;
        std::size_t asset;
        bool added;
    };
    std::vector<Plan> plans;
    std::unordered_set<U> seen;
    for (const auto &d : definitions)
    {
        require(d.guid != 0, "definition '" + d.name + "' has no GUID");
        require(seen.insert(d.guid).second, "duplicate definition GUID " + guid_text(d.guid));
        const auto found = by_guid.find(d.guid);
        if (found != by_guid.end())
        {
            const auto &a = src.assets[found->second];
            require(a.type == "efct" && a.version == 2 && a.header.size == 16 && get<U>(b, a.header.offset + 8) == 1,
                    "asset " + guid_text(d.guid) + " is not a single-collection EFCT2 asset");
            plans.push_back({&d, found->second, false});
        }
        else if (options.add_missing)
            plans.push_back({&d, SIZE_MAX, true});
        else
            result.warnings.push_back("skipped " + guid_text(d.guid) + " (" + d.name +
                                      "): not in package and add_missing is off");
    }
    require(!plans.empty(), "nothing to write");
    // Fallback strings (element header +128) are not part of EfctDefinition: recover them by
    // element id, preferring the replaced asset, then any EFCT asset of this package.
    std::map<std::string, std::string> fallback_by_id;
    std::set<std::string> wanted;
    for (const auto &p : plans)
        for (const auto &e : p.definition->elements)
            if (auto id = element_id(e.header); !id.empty() && id != std::string(16, '\0'))
                wanted.insert(id);
    auto each_element = [&](const Asset &a, const auto &visit) {
        if (a.type != "efct" || a.version != 2 || a.header.size != 16 || get<U>(b, a.header.offset + 8) != 1)
            return;
        const auto data = resolve(l, b, a.header.offset);
        const auto count = get<U>(b, data + 16);
        if (!count)
            return;
        const auto base = resolve(l, b, data + 8);
        if (base > b.size() || count > (b.size() - base) / 416) // every element must lie inside the image
            return;
        for (U i = 0; i < count; ++i)
            visit(base + i * 416);
    };
    auto element_names = [&](const Asset &a, std::set<std::string> &names) {
        each_element(a, [&](U e) { names.insert(cstring(l, b, e)); });
    };
    auto scan = [&](const Asset &a) {
        each_element(a, [&](U e) {
            std::string id(reinterpret_cast<const char *>(b.data() + e + 8), 16);
            if (wanted.contains(id) && !fallback_by_id.contains(id))
                fallback_by_id[id] = cstring(l, b, e + 128);
        });
    };
    for (const auto &p : plans)
        if (!p.added)
            scan(src.assets[p.asset]);
    if (std::any_of(wanted.begin(), wanted.end(), [&](const auto &id) { return !fallback_by_id.contains(id); }))
        for (const auto &a : src.assets)
            scan(a);
    auto fallback = [&](const EfctElement &e) {
        const auto found = fallback_by_id.find(element_id(e.header));
        return found == fallback_by_id.end() ? std::string() : found->second;
    };

    const std::size_t added =
        static_cast<std::size_t>(std::count_if(plans.begin(), plans.end(), [](const Plan &p) { return p.added; }));
    struct NewPage
    {
        std::uint32_t segment, align;
        Bytes bytes;
    };
    std::vector<NewPage> pages;
    std::vector<U> new_relocs;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> data_at; // per plan: page, block offset
    const auto data_align = static_cast<std::uint32_t>(std::max<U>(16, segment_align(data_segment)));
    EfctEncodeOptions encode;
    encode.fallback = fallback;
    // Elements register in table order: replaced effects keep their place, added ones follow the table.
    std::vector<EfctDefinition> ordered(plans.size());
    std::set<std::string> registered;
    std::unordered_map<std::size_t, std::size_t> plan_of;
    for (std::size_t i = 0; i < plans.size(); ++i)
    {
        ordered[i] = *plans[i].definition;
        if (!plans[i].added)
            plan_of[plans[i].asset] = i;
    }
    for (const auto &a : src.assets)
        if (const auto found = plan_of.find(a.index); found != plan_of.end())
            order_for_registration(ordered[found->second], registered);
        else
            element_names(a, registered);
    for (std::size_t i = 0; i < plans.size(); ++i)
        if (plans[i].added)
            order_for_registration(ordered[i], registered);
    for (std::size_t i = 0; i < plans.size(); ++i)
    {
        const auto encoded = encode_efct_asset(ordered[i], encode);
        if (pages.empty() || !efct_page_fits(pages.back().bytes.size(), encoded))
            pages.push_back({static_cast<std::uint32_t>(data_segment), data_align, {}});
        const auto page = static_cast<std::uint32_t>(l.page_count + pages.size() - 1);
        std::vector<std::uint32_t> fields;
        const auto at = place_efct_asset(encoded, page, pages.back().bytes, fields);
        for (auto f : fields)
            new_relocs.push_back(U(page) << 32 | f);
        data_at.emplace_back(page, at);
    }
    pages.back().bytes.resize((pages.back().bytes.size() + 15) & ~std::size_t(15), 0);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> head_at(plans.size()); // added plans: head page, offset
    for (std::size_t i = 0, k = 0; i < plans.size(); ++i)
        if (plans[i].added)
        {
            if (k % kEfctHeadsPerPage == 0)
                pages.push_back({static_cast<std::uint32_t>(head_segment),
                                 static_cast<std::uint32_t>(std::max<U>(8, segment_align(head_segment))),
                                 {}});
            const auto page = static_cast<std::uint32_t>(l.page_count + pages.size() - 1);
            auto &heads = pages.back().bytes;
            head_at[i] = {page, static_cast<std::uint32_t>(heads.size())};
            new_relocs.push_back(U(page) << 32 | heads.size());
            const auto head = efct_head(data_at[i].first, data_at[i].second);
            heads.insert(heads.end(), head.begin(), head.end());
            ++k;
        }
    require(l.page_count + pages.size() <= 0xffff, "no free page indices");
    const U total_pages = l.page_count + pages.size();

    // Pointer descriptors: existing order kept; replaced heads must already own a descriptor.
    std::vector<U> relocs(static_cast<std::size_t>(l.reloc_count));
    for (U i = 0; i < l.reloc_count; ++i)
        relocs[i] = U(get<std::uint32_t>(b, l.relocs + i * 8)) << 32 | get<std::uint32_t>(b, l.relocs + i * 8 + 4);
    const bool sorted = std::is_sorted(relocs.begin(), relocs.end());
    std::unordered_set<U> lookup;
    if (!sorted)
        lookup.insert(relocs.begin(), relocs.end());
    bool inserted_old = false;
    for (const auto &p : plans)
        if (!p.added)
        {
            const U entry = l.assets + U(p.asset) * 80;
            const U key = U(get<std::uint32_t>(b, entry + 16)) << 32 | get<std::uint32_t>(b, entry + 20);
            if (!(sorted ? std::binary_search(relocs.begin(), relocs.end(), key) : lookup.contains(key)))
            {
                relocs.push_back(key);
                inserted_old = true;
            }
        }
    std::sort(new_relocs.begin(), new_relocs.end());
    relocs.insert(relocs.end(), new_relocs.begin(), new_relocs.end());
    if (sorted)
        std::sort(relocs.begin(), relocs.end());
    else if (inserted_old)
        result.warnings.push_back("source pointer descriptors were unsorted; head descriptors appended");
    require(relocs.size() <= 0xffffffffULL && src.assets.size() + added <= 0xffffffffULL, "table count overflow");

    // Assemble: header/paths/segments/pages(+new) | relocs | assets(+new) | guids | dependents | page data(+new).
    Bytes out;
    U new_data_bytes = 0;
    for (const auto &p : pages)
        new_data_bytes += p.bytes.size();
    out.reserve(static_cast<std::size_t>(b.size() + 12 * pages.size() + 8 * (relocs.size() - l.reloc_count) +
                                         80 * added + new_data_bytes));
    out.insert(out.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(l.relocs));
    for (const auto &p : pages)
    {
        const auto at = out.size();
        out.resize(at + 12);
        put<std::uint32_t>(out, at, p.segment);
        put<std::uint32_t>(out, at + 4, p.align);
        put<std::uint32_t>(out, at + 8, static_cast<std::uint32_t>(p.bytes.size()));
    }
    for (auto r : relocs)
    {
        const auto at = out.size();
        out.resize(at + 8);
        put<std::uint32_t>(out, at, static_cast<std::uint32_t>(r >> 32));
        put<std::uint32_t>(out, at + 4, static_cast<std::uint32_t>(r));
    }
    const U asset_table = out.size();
    out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(l.assets),
               b.begin() + static_cast<std::ptrdiff_t>(l.guids));
    for (std::size_t i = 0; i < plans.size(); ++i)
        if (plans[i].added)
            out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(exemplar_entry),
                       b.begin() + static_cast<std::ptrdiff_t>(exemplar_entry + 80));
    out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(l.guids),
               b.begin() + static_cast<std::ptrdiff_t>(l.data));
    const U data_start = out.size();
    out.insert(out.end(), b.begin() + static_cast<std::ptrdiff_t>(l.data), b.end());
    for (const auto &p : pages)
        out.insert(out.end(), p.bytes.begin(), p.bytes.end());
    auto page_at = [&](U page) {
        return page < l.page_count ? data_start + (l.page_offset[page] - l.data) : 0;
    };

    // Asset entries and heads.
    std::size_t k = 0;
    for (std::size_t i = 0; i < plans.size(); ++i)
    {
        const auto &d = *plans[i].definition;
        const auto page = data_at[i].first;
        if (!plans[i].added)
        {
            const U entry = asset_table + U(plans[i].asset) * 80;
            const auto hp = get<std::uint32_t>(out, entry + 16), ho = get<std::uint32_t>(out, entry + 20);
            const auto head = efct_head(page, data_at[i].second);
            require(hp < l.page_count && U(ho) + head.size() <= l.page_size[hp],
                    "asset " + guid_text(d.guid) + " head lies outside its page");
            std::copy(head.begin(), head.end(), out.begin() + static_cast<std::ptrdiff_t>(page_at(hp) + ho));
            put<std::uint16_t>(out, entry + 48,
                               static_cast<std::uint16_t>(std::max<U>(get<std::uint16_t>(out, entry + 48), page + 1)));
            result.replaced.push_back(guid_text(d.guid) + " " + d.name);
        }
        else
        {
            const U entry = asset_table + (l.asset_count + k) * 80;
            put<U>(out, entry, d.guid);
            put<U>(out, entry + 8, 0);
            put<std::uint32_t>(out, entry + 16, head_at[i].first);
            put<std::uint32_t>(out, entry + 20, head_at[i].second);
            put<std::uint32_t>(out, entry + 24, 0xffffffffU);
            put<std::uint32_t>(out, entry + 28, 0);
            put<std::int64_t>(out, entry + 32, -1);
            put<std::int64_t>(out, entry + 40, -1);
            put<std::uint16_t>(out, entry + 48, static_cast<std::uint16_t>(std::max(head_at[i].first, page) + 1));
            put<std::uint16_t>(out, entry + 50, 1);
            put<std::uint32_t>(out, entry + 52, 0);
            put<std::uint32_t>(out, entry + 56, 0);
            put<std::uint32_t>(out, entry + 60, 0);
            put<std::uint16_t>(out, entry + 64, 0);
            put<std::uint32_t>(out, entry + 68, 16);
            ++k;
            result.added.push_back(guid_text(d.guid) + " " + d.name);
        }
    }
    // Segment capacities follow the in-order page packing the loader performs.
    std::vector<U> used(static_cast<std::size_t>(l.segment_count), 0);
    for (U i = 0; i < total_pages; ++i)
    {
        const U at = l.pages + i * 12;
        const auto s = get<std::uint32_t>(out, at), align = get<std::uint32_t>(out, at + 4),
                   size = get<std::uint32_t>(out, at + 8);
        require(s < l.segment_count && align && !(align & (align - 1)), "page descriptor invalid");
        used[s] = ((used[s] + align - 1) & ~U(align - 1)) + size;
    }
    for (U s = 0; s < l.segment_count; ++s)
    {
        const U at = l.segments + s * 16 + 8;
        put<U>(out, at, std::max(get<U>(out, at), used[s]));
    }
    put<std::uint16_t>(out, 6, static_cast<std::uint16_t>(get<std::uint16_t>(out, 6) & ~0x8300U));
    put<std::uint16_t>(out, 78, static_cast<std::uint16_t>(total_pages));
    put<std::uint32_t>(out, 84, static_cast<std::uint32_t>(relocs.size()));
    put<std::uint32_t>(out, 88, static_cast<std::uint32_t>(l.asset_count + added));
    put<U>(out, 24, out.size());
    put<U>(out, 48, out.size());
    return out;
}

// ---- file save ----------------------------------------------------------------------------
namespace
{
void verify_output(std::span<const std::uint8_t> bytes, std::span<const EfctDefinition> definitions,
                   const RpakSaveResult &result, const fs::path &label)
{
    // Independent readback through the package parser and the EFCT reader.
    auto p = parse_normalized_rpak_metadata(label, Bytes(bytes.begin(), bytes.end()));
    std::unordered_map<U, std::size_t> by_guid;
    for (const auto &a : p.assets)
        by_guid[a.guid] = a.index;
    for (const auto &d : definitions)
    {
        const auto found = by_guid.find(d.guid);
        if (found == by_guid.end())
        {
            require(std::none_of(result.added.begin(), result.added.end(),
                                 [&](const auto &s) { return s.rfind(guid_text(d.guid) + " ", 0) == 0; }),
                    "added asset missing on readback");
            continue;
        }
        const auto back = inspect_efct(p, p.assets[found->second]);
        auto totals = [](const EfctDefinition &x) {
            std::array<std::size_t, 8> t{};
            for (const auto &e : x.elements)
            {
                t[6] += e.children.size();
                for (std::size_t g = 0; g < 6; ++g)
                    t[g] += e.groups[g].size();
            }
            t[7] = x.elements.size();
            return t;
        };
        require(back.name == d.name && totals(back) == totals(d),
                "readback of " + guid_text(d.guid) + " differs from the definition");
    }
}
void write_new_file(const fs::path &path, std::span<const std::uint8_t> bytes)
{
    struct Handle
    {
        HANDLE h;
        ~Handle()
        {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
    } f{CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    require(f.h != INVALID_HANDLE_VALUE, "cannot create temporary file " + path_text(path));
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto n = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - at, 16u << 20));
        DWORD written = 0;
        require(WriteFile(f.h, bytes.data() + at, n, &written, nullptr) && written == n, "temporary write failed");
        at += n;
    }
    require(FlushFileBuffers(f.h) != 0, "temporary flush failed");
}
}

RpakSaveResult save_into_rpak(const fs::path &source, std::span<const EfctDefinition> definitions, const fs::path &out,
                              const RpakSaveOptions &options)
{
    RpakSaveResult result;
    require(fs::is_regular_file(source), "source package not found: " + path_text(source));
    const auto canonical_source = fs::weakly_canonical(source);
    const auto source_size = fs::file_size(source);
    const auto source_time = fs::last_write_time(source);
    fs::path target = options.overwrite_original ? canonical_source : out;
    require(!target.empty(), "choose an output path");
    if (!options.overwrite_original)
        require(fs::weakly_canonical(target) != canonical_source,
                "output equals the source; use overwrite_original to replace it");
    auto backup = canonical_source;
    backup += ".rut-backup";
    require(fs::weakly_canonical(target) != fs::weakly_canonical(backup), "output may not be the backup file");
    // A base package with numbered patches is shadowed by them at load; say so.
    if (!View{read_range(source, 0, 128)}.u16(80))
    {
        // Native (wide) comparison: package names need not be representable in the ANSI code page.
        const auto stem = canonical_source.stem().native() + L"(";
        std::error_code ec;
        for (fs::directory_iterator it(canonical_source.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        {
            const auto name = it->path().filename().native();
            if (name.size() > stem.size() && name.starts_with(stem) && it->path().extension() == ".rpak")
            {
                result.warnings.push_back(
                    "patch package " + path_text(it->path().filename()) +
                    " exists beside the source and may override these effects at load; "
                    "edit (and save from) the top patch instead");
                break;
            }
        }
    }
    auto output = patch_rpak_image(load_image(source, result.warnings), definitions, options, &result);
    verify_output(output, definitions, result, target);
    if (!target.parent_path().empty())
        fs::create_directories(target.parent_path());
    auto temporary = target;
    temporary += ".rut-tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    write_new_file(temporary, output);
    try
    {
        require(read_file(temporary) == output, "temporary readback differs");
        require(fs::file_size(source) == source_size && fs::last_write_time(source) == source_time,
                "source changed while saving");
        if (options.overwrite_original)
        {
            if (options.keep_backup && !fs::exists(backup))
            {
                require(fs::copy_file(canonical_source, backup, fs::copy_options::none), "backup was not created");
                require(fs::file_size(backup) == source_size && read_file(backup) == read_file(canonical_source),
                        "backup verification failed");
            }
            if (fs::exists(backup))
                result.backup = backup;
            require(ReplaceFileW(canonical_source.c_str(), temporary.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS,
                                 nullptr, nullptr) != 0,
                    "replacing the source failed (Windows " + std::to_string(GetLastError()) + ")");
        }
        else if (fs::exists(target))
        {
            require(ReplaceFileW(target.c_str(), temporary.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr,
                                 nullptr) != 0,
                    "replacing the output failed (Windows " + std::to_string(GetLastError()) + ")");
        }
        else
            require(MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
                    "renaming the temporary output failed (Windows " + std::to_string(GetLastError()) + ")");
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove(temporary, ec);
        throw;
    }
    result.written = fs::weakly_canonical(target);
    return result;
}

// ---- efct-encode-check ---------------------------------------------------------------------
int efct_encode_check(const fs::path &source)
{
    std::vector<std::string> warnings;
    auto image = load_image(source, warnings);
    const auto pkg = parse_normalized_rpak_metadata("efct-encode-check.rpak", std::move(image));
    const std::span<const std::uint8_t> b{*pkg.storage};
    const auto l = layout(b);
    std::map<std::string, std::size_t> classes;
    std::map<std::string, std::vector<std::string>> examples;
    std::size_t total = 0, exact = 0;
    const auto started = std::chrono::steady_clock::now();
    for (const auto &a : pkg.assets)
    {
        if (a.type != "efct")
            continue;
        ++total;
        std::set<std::string> found;
        std::string name = guid_text(a.guid);
        try
        {
            const auto d = inspect_efct(pkg, a);
            name = d.name;
            EfctEncodeOptions options;
            options.fallback = [&](const EfctElement &e) {
                return cstring(l, b, e.source.offset + 0x80);
            };
            const auto e = encode_efct_asset(d, options);
            const auto &x = e.data;
            const U head = a.header.offset;
            const auto hp = get<std::uint32_t>(b, head), ho = get<std::uint32_t>(b, head + 4);
            if (get<U>(b, head + 8) != 1)
                found.insert("head: data block count != 1");
            if (ho % 16)
                found.insert("head: data block not 16-aligned");
            const U at = resolve(l, b, head), page_end = l.page_offset[hp] + l.page_size[hp];
            if (at + x.size() > page_end)
            {
                found.insert("size: encoded block runs past the original page");
            }
            auto kind = [&](U i) -> std::string {
                auto it = std::upper_bound(e.allocations.begin(), e.allocations.end(), i,
                                           [](U v, const EfctAllocation &z) { return v < z.offset; });
                if (it == e.allocations.begin())
                    return "?";
                --it;
                const U rel = i - it->offset;
                if (rel >= it->size)
                    return "alignment padding";
                const std::string k = it->kind;
                char t[32];
                if (k == "elements")
                {
                    std::snprintf(t, sizeof t, " +0x%03llx", static_cast<unsigned long long>(rel % 416 & ~U(7)));
                    return "element header" + std::string(t);
                }
                if (k == "record")
                {
                    const U ps = get<std::uint16_t>(x, it->offset + 8), pl = get<std::uint16_t>(x, it->offset + 2);
                    if (rel < ps)
                    {
                        std::snprintf(t, sizeof t, " +0x%02llx", static_cast<unsigned long long>(rel & ~U(7)));
                        return "record prefix" + std::string(t);
                    }
                    return rel < ps + pl ? "record payload" : "record padding";
                }
                return k;
            };
            // Map every allocation to its position in the original by following pointers from the
            // data block; content is compared at the mapped position, so a pointer field matches
            // when it resolves to equal content. Moved allocations are reported as layout classes.
            const auto &allocs = e.allocations;
            const std::size_t n = allocs.size();
            require(n != 0, "encoder produced no allocations");
            auto index_of = [&](U i) {
                auto it = std::upper_bound(allocs.begin(), allocs.end(), i,
                                           [](U v, const EfctAllocation &z) { return v < z.offset; });
                return it == allocs.begin() ? n : static_cast<std::size_t>(it - allocs.begin() - 1);
            };
            std::vector<U> origin(n, ~U(0));
            std::vector<std::size_t> queue{0};
            origin[0] = at;
            std::vector<std::vector<std::uint32_t>> fields(n);
            for (auto f : e.pointers)
                if (auto k = index_of(f); k < n)
                    fields[k].push_back(f);
            for (std::size_t q = 0; q < queue.size(); ++q)
            {
                const auto k = queue[q];
                const auto &z = allocs[k];
                if (origin[k] + z.size > page_end)
                {
                    found.insert(std::string("size: ") + z.kind + " runs past the original page");
                    continue;
                }
                std::vector<bool> pointer_byte(z.size, false);
                for (auto p : fields[k])
                    for (U i = p - z.offset; i < std::min<U>(z.size, p - z.offset + 8); ++i)
                        pointer_byte[i] = true;
                for (std::size_t i = 0; i < z.size; ++i)
                    if (!pointer_byte[i] && b[origin[k] + i] != x[z.offset + i])
                        found.insert("bytes: " + kind(z.offset + i));
                for (auto f : fields[k])
                {
                    const U field = origin[k] + (f - z.offset);
                    const auto op = get<std::uint32_t>(b, field), oo = get<std::uint32_t>(b, field + 4);
                    const U target = get<std::uint32_t>(x, f + 4);
                    if (op == 0 && oo == 0)
                    {
                        found.insert("pointer: original null at " + kind(f));
                        continue;
                    }
                    if (op != hp)
                    {
                        found.insert("pointer: original targets another page at " + kind(f));
                        continue;
                    }
                    const auto t = index_of(target);
                    if (t >= n)
                    {
                        found.insert("pointer: target outside allocations");
                        continue;
                    }
                    if (oo < target - allocs[t].offset)
                    {
                        found.insert("pointer: target starts before the original page");
                        continue;
                    }
                    const U mapped = l.page_offset[hp] + oo - (target - allocs[t].offset);
                    if (origin[t] == ~U(0))
                    {
                        origin[t] = mapped;
                        queue.push_back(t);
                        if (mapped != at + allocs[t].offset)
                            found.insert(std::string("layout: ") + allocs[t].kind + " at a different offset");
                    }
                    else if (origin[t] != mapped)
                        found.insert(std::string("pointer: ") + allocs[t].kind +
                                     " reached at two different places");
                }
            }
            if (queue.size() != n)
                found.insert("layout: unreachable allocation");
            // Trailing alignment padding of the block (next asset starts 16-aligned) must be zero
            // in the original.
            const U end = allocs.back().offset + allocs.back().size;
            if (origin[n - 1] == at + allocs.back().offset)
                for (U i = end; i < x.size() && at + i < page_end; ++i)
                    if (b[at + i])
                    {
                        found.insert("bytes: tail padding");
                        break;
                    }
        }
        catch (const std::exception &ex)
        {
            found.insert(std::string("error: ") + ex.what());
        }
        if (found.empty())
            ++exact;
        for (const auto &c : found)
        {
            ++classes[c];
            auto &ex = examples[c];
            if (ex.size() < 3)
                ex.push_back(name);
        }
    }
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::cout << "{\"schema\":\"resource-efct-encode-check-v1\",\"package\":" << json_string(path_text(source))
              << ",\"assets\":" << total << ",\"exact\":" << exact << ",\"mismatched\":" << total - exact
              << ",\"seconds\":" << seconds << ",\"classes\":[";
    bool first = true;
    for (const auto &[c, n] : classes)
    {
        if (!first)
            std::cout << ',';
        first = false;
        std::cout << "\n {\"class\":" << json_string(c) << ",\"assets\":" << n << ",\"examples\":[";
        for (std::size_t i = 0; i < examples[c].size(); ++i)
        {
            if (i)
                std::cout << ',';
            std::cout << json_string(examples[c][i]);
        }
        std::cout << "]}";
    }
    std::cout << "]}\n";
    return total && exact == total ? 0 : 1;
}

// ---- self-test ----------------------------------------------------------------------------
namespace
{
EfctOperator test_operator(std::string name, std::uint32_t value)
{
    EfctOperator op;
    op.name = std::move(name);
    op.prefix.assign(0x60, 0);
    op.payload.assign(8, 0);
    std::memcpy(op.payload.data(), &value, 4);
    return op;
}
EfctDefinition test_definition(U guid, std::string name)
{
    EfctDefinition d;
    d.guid = guid;
    d.name = std::move(name);
    for (int i = 0; i < 2; ++i)
    {
        EfctElement e;
        e.name = d.name + "_e" + std::to_string(i);
        e.material = "effects/test_" + std::to_string(i);
        e.maximum_particles = 16;
        e.header.assign(0x140, 0);
        e.header[8] = static_cast<std::uint8_t>(guid);
        e.header[9] = static_cast<std::uint8_t>(i + 1);
        e.header[200] = 0x5a;
        e.groups[0].push_back(test_operator("Alpha Fade In Random", 0x11 + i));
        e.groups[2].push_back(test_operator("Render Sprites", 0x22));
        d.elements.push_back(std::move(e));
    }
    d.elements[0].children.push_back({0.5f, 0, 1}); // parent first, as shipped (element 0 spawns element 1)
    return d;
}
// Minimal two-segment package (head segment flags 0x40, data segment 0x43 as in effects.rpak)
// with one EFCT2 asset, plus an unrelated opaque page that must survive byte-for-byte.
Bytes test_package(const EfctDefinition &d, const Bytes &opaque)
{
    EfctEncodeOptions options;
    options.fallback = [](const EfctElement &) {
        return std::string("fallback");
    };
    struct
    {
        Bytes bytes;
        std::vector<std::uint32_t> pointers;
    } encoded;
    const auto at = place_efct_asset(encode_efct_asset(d, options), 1, encoded.bytes, encoded.pointers);
    const auto head = efct_head(1, at);
    const std::vector<std::pair<std::uint32_t, const Bytes *>> pages{{0, &head}, {1, &encoded.bytes}, {1, &opaque}};
    Bytes b(128);
    put<std::uint32_t>(b, 0, 0x6b615052);
    put<std::uint16_t>(b, 4, 8);
    put<std::uint16_t>(b, 76, 2);
    put<std::uint16_t>(b, 78, 3);
    put<std::uint32_t>(b, 84, static_cast<std::uint32_t>(1 + encoded.pointers.size()));
    put<std::uint32_t>(b, 88, 1);
    auto add = [&](std::initializer_list<std::uint32_t> words) {
        for (auto w : words)
        {
            const auto at = b.size();
            b.resize(at + 4);
            put<std::uint32_t>(b, at, w);
        }
    };
    add({0x40, 8, 16, 0});
    add({0x43, 16, static_cast<std::uint32_t>(((encoded.bytes.size() + 15) & ~std::size_t(15)) + opaque.size()), 0});
    for (const auto &[s, bytes] : pages)
        add({s, s ? 16u : 8u, static_cast<std::uint32_t>(bytes->size())});
    add({0, 0});
    for (auto f : encoded.pointers)
        add({1, f});
    Bytes asset(80);
    put<U>(asset, 0, d.guid);
    put<std::uint32_t>(asset, 16, 0);
    put<std::uint32_t>(asset, 24, 0xffffffffU);
    put<std::int64_t>(asset, 32, -1);
    put<std::int64_t>(asset, 40, -1);
    put<std::uint16_t>(asset, 48, 2);
    put<std::uint16_t>(asset, 50, 1);
    put<std::uint32_t>(asset, 68, 16);
    asset[72] = 2;
    std::memcpy(asset.data() + 76, "efct", 4);
    b.insert(b.end(), asset.begin(), asset.end());
    for (const auto &[s, bytes] : pages)
        b.insert(b.end(), bytes->begin(), bytes->end());
    put<U>(b, 24, b.size());
    put<U>(b, 48, b.size());
    return b;
}
}
void test_efct_rpak_patch()
{
    auto check = [](bool ok, const char *what) {
        if (!ok)
            throw Error(std::string("efct_rpak_patch self-test: ") + what);
    };
    Bytes opaque(48);
    for (std::size_t i = 0; i < opaque.size(); ++i)
        opaque[i] = static_cast<std::uint8_t>(i * 7 + 1);
    const auto original = test_definition(0x1111222233334444ULL, "effects/test/original");
    const auto source = test_package(original, opaque);
    const auto before = parse_normalized_rpak_metadata("test.rpak", source);
    const auto parsed = inspect_efct(before, before.assets.at(0));
    check(parsed.elements.size() == 2 && parsed.elements[0].children.size() == 1, "synthetic source parses");
    // Edit: change a field, add an operator; add a second effect. Neither effect has its child earlier
    // in the table, so both are written with the child first.
    auto edited = parsed;
    edited.elements[0].maximum_particles = 77;
    edited.elements[1].groups[1].push_back(test_operator("Movement Basic", 0x33));
    auto extra = test_definition(0x5555666677778888ULL, "effects/test/added");
    const std::vector<EfctDefinition> definitions{edited, extra};
    RpakSaveResult result;
    const auto patched = patch_rpak_image(source, definitions, {}, &result);
    check(result.replaced.size() == 1 && result.added.size() == 1, "replace/add bookkeeping");
    const auto after = parse_normalized_rpak_metadata("patched.rpak", patched);
    check(after.assets.size() == 2 && after.segments.size() == 5, "patched tables");
    const auto back = inspect_efct(after, after.assets.at(0));
    check(back.name == edited.name && back.elements.size() == 2 && back.elements[1].maximum_particles == 77,
          "edited scalar round trip");
    check(back.elements[0].groups[1].size() == 1 && back.elements[0].groups[1][0].name == "Movement Basic" &&
              back.elements[0].groups[1][0].payload == edited.elements[1].groups[1][0].payload,
          "added operator round trip");
    check(back.elements[1].groups[0][0].payload == parsed.elements[0].groups[0][0].payload &&
              back.elements[1].children.size() == 1 && back.elements[1].children[0].index == 0,
          "untouched content preserved");
    check(std::equal(back.elements[1].header.begin() + 160, back.elements[1].header.end(),
                     parsed.elements[0].header.begin() + 160),
          "header scalars preserved");
    const auto added = inspect_efct(after, after.assets.at(1));
    check(added.guid == extra.guid && added.elements.size() == 2 && added.elements[0].material == "effects/test_1",
          "added effect round trip");
    const auto &opaque_page = after.segments.at(2);
    check(std::equal(opaque.begin(), opaque.end(),
                     after.storage->begin() + static_cast<std::ptrdiff_t>(opaque_page.file_offset)),
          "unrelated page preserved");
    // Fallback text (not part of EfctDefinition) is recovered from the source by element id.
    const std::span<const std::uint8_t> image{*after.storage};
    check(cstring(layout(image), image, back.elements[0].source.offset + 128) == "fallback",
          "fallback string recovered");
    // Missing assets are skipped when add_missing is off; a cycle is rejected.
    RpakSaveOptions no_add;
    no_add.add_missing = false;
    RpakSaveResult skipped;
    (void)patch_rpak_image(source, std::span<const EfctDefinition>(&edited, 1), no_add, &skipped);
    check(skipped.added.empty() && skipped.replaced.size() == 1, "add_missing=false");
    auto cyclic = edited;
    cyclic.elements[1].children.push_back({0, 0, 0});
    bool threw = false;
    try
    {
        (void)patch_rpak_image(source, std::span<const EfctDefinition>(&cyclic, 1), {}, nullptr);
    }
    catch (const Error &)
    {
        threw = true;
    }
    check(threw, "cyclic child graph rejected");
}
}
