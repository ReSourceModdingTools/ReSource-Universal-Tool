#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "foundation/load_progress.hpp"
#include "foundation/core.hpp"
#include "formats/file_stat_cache.hpp"
#include "foundation/load_trace.hpp"
#include "formats/parallel_open.hpp"
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <algorithm>
#include "formats/datatable.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/shader.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/structured.hpp"
#include "formats/auxiliary.hpp"
#include "formats/ui_preview.hpp"
#include "formats/wrap.hpp"
#include "formats/rpak.hpp"
#include "foundation/demand_image.hpp"
#include "formats/rpak_legacy.hpp"
#include "formats/companion.hpp"
#include "formats/efct.hpp"
#include "formats/asset_profiles.hpp"
#include <limits>
#include <set>
#include <sstream>
#include <unordered_set>

// Original implementation of the RPAK container.
// Binary-template research credit: r-ex/rexx and rika; no template or application
// implementation code is included, translated, or linked here.
namespace rsr
{
namespace
{
using U = std::uint64_t;
bool absent(View v, U at)
{
    return v.u32(at) == 0xffffffffU || v.u64(at) == 0;
}
Range page_range(const Package &p, std::uint32_t page, std::uint32_t off, U size);
Range pointer(const Package &p, U at, U size, bool optional = false)
{
    const auto v = p.view();
    if (optional && absent(v, at))
        return {};
    return page_range(p, v.u32(at), v.u32(at + 4), size);
}
Range page_range(const Package &p, std::uint32_t page, std::uint32_t off, U size)
{
    if (page >= p.segments.size())
        throw Error("RPAK page pointer index out of range");
    const auto &s = p.segments[page];
    if (off > s.size || size > s.size - off)
        throw Error("RPAK page pointer extent out of range");
    return {s.file_offset + off, size};
}
std::string page_string(const Package &p, U at)
{
    if (absent(p.view(), at))
        return {};
    auto r = pointer(p, at, 1);
    const auto page = p.view().u32(at);
    const auto end = p.segments[page].file_offset + p.segments[page].size;
    return p.view().cstring(r.offset, static_cast<std::size_t>(end - r.offset));
}
Bytes copy(const Package &p, Range r)
{
    auto s = p.view().slice(r.offset, r.size).bytes;
    return Bytes(s.begin(), s.end());
}
std::string base(const Asset &a)
{
    return "raw/" + hex64(a.guid) + "_" + std::to_string(a.index);
}
ExportResult export_catalogue(const Package &p, const Asset &a)
{
    auto v = p.view();
    const auto h = a.header.offset;
    std::ostringstream text;
    if (a.type == "hsys")
    {
        if (!a.header.size || a.header.size % 8)
            throw Error("Unaligned highlight slot table");
        text << "{\"_type\":\"hsys\",\"version\":" << a.version << ",\"slots\":[";
        for (U i = 0; i < a.header.size; i += 8)
        {
            if (i)
                text << ',';
            text << json_string("0x" + hex64(v.u64(h + i)));
        }
    }
    else if (a.type == "mt4a")
    {
        if (a.version != 3 || a.header.size != 80)
            throw Error("Invalid MT4A v3 slot table");
        text << "{\"_type\":\"mt4a\",\"materials\":[";
        for (U i = 0; i < a.header.size; i += 8)
        {
            if (i)
                text << ',';
            const auto guid = v.u64(h + i);
            text << (guid ? json_string("0x" + hex64(guid)) : "null");
        }
    }
    else
    {
        if (a.type != "Ptch" || a.version != 1 || a.header.size != 24)
            throw Error("Invalid patch catalogue layout");
        const U count = v.u32(h + 4);
        const auto names = pointer(p, h + 8, count * 8), versions = pointer(p, h + 16, count);
        text << "{\"_type\":\"Ptch\",\"entries\":[";
        for (U i = 0; i < count; ++i)
        {
            const auto name = page_string(p, names.offset + 8 * i);
            if (name.empty())
                throw Error("Empty patch catalogue package");
            if (i)
                text << ',';
            text << "{\"name\":" << json_string(name) << ",\"version\":" << unsigned(v.u8(versions.offset + i))
                 << '}';
        }
    }
    text << "]}";
    const auto json = text.str();
    ExportResult out;
    out.files.push_back({a.type + "/0x" + hex64(a.guid) + ".json", Bytes(json.begin(), json.end())});
    return out;
}
bool heavy_inspection(const Asset &a)
{
    return a.type == "efct" || a.type == "Ptch" || a.type == "mt4a" || a.type == "hsys" ||
           (a.type == "txtr" && (a.version == 8 || a.version == 9 || a.version == 10)) || a.type == "shdr" ||
           a.type == "shds" || (a.type == "arig" && a.version >= 4 && a.version <= 7) || a.type == "aseq" ||
           (a.type == "dtbl" && (a.version == 0 || a.version == 1)) ||
           (a.type == "mdl_" && model_version_profile(a.version));
}
// Scripts and maps ask for an effect by its own name. A particle file with several effects gets a row for each, after
// all assets, so that the number of an asset stays its place in the package.
void list_effects(Package &p)
{
    for (std::size_t i = 0, assets = p.assets.size(); i < assets; ++i)
    {
        if (p.assets[i].type != "efct")
            continue;
        std::vector<std::string> names;
        try
        {
            names = efct_effect_names(p, p.assets[i]);
        }
        catch (const std::exception &e)
        {
            p.warnings.push_back("The effects of " + p.assets[i].name + " cannot be listed: " + e.what());
        }
        std::set<std::string_view> listed;
        for (std::size_t n = 0; n < names.size(); ++n)
            if (!names[n].empty() && listed.insert(names[n]).second)
            {
                auto effect = p.assets[i];
                effect.name = names[n];
                effect.part = std::uint32_t(n + 1);
                p.assets.push_back(std::move(effect));
            }
    }
}
bool named_by_inspection(const Asset &a)
{
    return a.type == "efct" || a.type == "txtr" || a.type == "shdr" || a.type == "shds" || a.type == "dtbl";
}
bool auxiliary_type(std::string_view type)
{
    return type == "locl" || type == "subt" || type == "rtk" || type == "uimg" || type == "font" || type == "uiia";
}
std::atomic_uint64_t export_checks{};
void inspect_heavy(const Package &p, Asset &a, const std::function<std::string(const Asset &)> &shader_check,
                   bool name_only)
{
    try
    {
        if (a.type == "efct")
        {
            a.name = inspect_efct(p, a).name;
            a.blocker.clear();
        }
        else if (a.type == "Ptch" || a.type == "mt4a" || a.type == "hsys")
        {
            (void)export_catalogue(p, a);
            a.blocker.clear();
        }
        else if (a.type == "txtr")
        {
            a.name = "texture/0x" + hex64(a.guid) + ".rpak";
            if (!name_only)
                a.blocker = rpak_texture_blocker(p, a);
        }
        else if (a.type == "shdr" || a.type == "shds")
        {
            a.name = (a.type == "shdr" ? "shader/0x" : "shaderset/0x") + hex64(a.guid) + ".rpak";
            if (!name_only)
                a.blocker = shader_check(a);
        }
        else if (a.type == "arig")
            a.blocker = model_blocker(p, a);
        else if (a.type == "aseq")
            a.blocker = sequence_blocker(p, a);
        else if (a.type == "dtbl")
        {
            a.name = datatable_name(a);
            if (!name_only)
                a.blocker = datatable_blocker(p, a);
        }
        else
            a.blocker = studio_model_blocker(p, a);
        a.native_export = a.blocker.empty();
    }
    catch (const std::exception &e)
    {
        a.blocker = e.what();
        a.native_export = false;
    }
}
Package parse_shared(fs::path path, StoragePtr storage, bool inspect_native = true)
{
    Package p;
    p.path = std::move(path);
    p.format = "rpak";
    p.version = 8;
    p.storage = std::move(storage);
    const auto v = p.view();
    v.require(0, 128);
    if (v.u32(0) != 0x6b615052)
        throw Error("Invalid RPAK magic");
    if (v.u16(4) != 8)
        throw Error("Unsupported RPAK version (only S3 v8 supported)");
    if (v.u16(6) & 0x8300U)
        throw Error("Unsupported normalized RPAK storage flags");
    p.source_header.assign(p.storage->begin(), p.storage->begin() + 128);
    if (v.u16(80))
        throw Error("RPAK patch chains are not implemented");
    if (v.u64(24) != v.size() || v.u64(48) != v.size())
        throw Error("RPAK declared file size mismatch or compressed input");
    if (v.u64(32) || v.u64(40) || v.u64(56) || v.u64(64))
        throw Error("Embedded/auxiliary RPAK data routes are unsupported");
    if (v.u32(100) || v.u32(104) || v.u32(116) || v.u32(120))
        throw Error("RPAK auxiliary metadata sections are unsupported");
    const U segmentCount = v.u16(76), pageCount = v.u16(78);
    const U pointerCount = v.u32(84), assetCount = v.u32(88), guidCount = v.u32(92), dependentCount = v.u32(96);
    U cursor = 128;
    auto take = [&](U count, U stride) {
        if (stride && count > (v.size() / stride))
            throw Error("RPAK table count overflow");
        const U start = cursor;
        v.require(cursor, count * stride);
        cursor += count * stride;
        return start;
    };
    const U paths = take(v.u16(72) + U(v.u16(74)), 1);
    if (cursor > paths)
    {
        auto collect = [&](U begin, U end, std::vector<std::string> &names) {
            while (begin < end)
            {
                const auto name = v.cstring(begin, static_cast<std::size_t>(end - begin));
                begin += name.size() + 1;
                if (!name.empty())
                    names.push_back(name);
            }
        };
        collect(paths, paths + v.u16(72), p.streaming_paths);
        collect(paths + v.u16(72), cursor, p.optional_streaming_paths);
        p.warnings.push_back("STARPAK texture export requires matching companion files; "
                             "other streamed asset routes remain unsupported.");
    }
    const U seg = take(segmentCount, 16), pages = take(pageCount, 12), relocs = take(pointerCount, 8),
            assets = take(assetCount, 80), guids = take(guidCount, 8), dependents = take(dependentCount, 4);
    std::vector<U> segmentUsed(static_cast<std::size_t>(segmentCount));
    for (U i = 0; i < segmentCount; ++i)
    {
        const U align = v.u32(seg + i * 16 + 4);
        if (!align || (align & (align - 1)))
            throw Error("Invalid RPAK segment alignment");
        if (v.u64(seg + i * 16 + 8) > static_cast<U>(std::numeric_limits<std::int64_t>::max()))
            throw Error("Negative RPAK segment size");
    }
    p.segments.reserve(static_cast<std::size_t>(pageCount));
    for (U i = 0; i < pageCount; ++i)
    {
        const U at = pages + i * 12, segment = v.u32(at), align = v.u32(at + 4), size = v.u32(at + 8);
        if (segment >= segmentCount)
            throw Error("Invalid RPAK page segment index");
        if (!align || (align & (align - 1)))
            throw Error("Invalid RPAK page alignment");
        const U padded = (segmentUsed[segment] + align - 1) & ~(align - 1);
        segmentUsed[segment] = padded + size;
        const U offset = take(size, 1);
        p.segments.push_back({offset, size});
    }
    if (cursor != v.size())
        throw Error("RPAK trailing or embedded data is unsupported");
    // The sizes of the segments only tell the game how much memory to set aside. It does not hold the pages against
    // them, and it never reads that of a header segment (neither flag: its headers go into the tables of their types).
    // Nothing here depends on them either, so a wrong one is said, not refused.
    for (U i = 0; i < segmentCount; ++i)
    {
        constexpr std::uint32_t cpu = 1, temporary = 2;
        const auto flags = v.u32(seg + i * 16);
        // Memory is set aside in whole units of the alignment (packers write the unrounded sum).
        const U align = v.u32(seg + i * 16 + 4), declared = v.u64(seg + i * 16 + 8);
        if ((flags & (cpu | temporary)) && segmentUsed[i] > ((declared + align - 1) & ~(align - 1)))
            p.warnings.push_back("Segment " + std::to_string(i) + " (flags " + std::to_string(flags) + ") declares " +
                                 std::to_string(declared) + " bytes, its pages need " + std::to_string(segmentUsed[i]));
    }
    const ImageReader reader(p.storage->span()); // the pointers are all over the image
    for (U i = 0; i < pointerCount; ++i)
    {
        const auto source = pointer(p, relocs + i * 8, 8);
        std::uint32_t target[2];
        reader.copy(std::size_t(source.offset), target, sizeof target);
        if (target[0] != 0xffffffffU && (target[0] || target[1]))
            (void)page_range(p, target[0], target[1], 0);
    }
    for (U i = 0; i < guidCount; ++i)
        (void)pointer(p, guids + i * 8, 8);
    for (U i = 0; i < dependentCount; ++i)
        if (v.u32(dependents + i * 4) >= assetCount)
            throw Error("RPAK dependent asset index out of range");
    p.assets.reserve(static_cast<std::size_t>(assetCount));
    std::unordered_set<U> identities;
    for (U i = 0; i < assetCount; ++i)
    {
        if ((i & 255) == 0)
            report_load_progress(LoadStage::assets, i, assetCount);
        const U at = assets + i * 80;
        Asset a;
        a.index = static_cast<std::size_t>(i);
        a.guid = v.u64(at);
        a.version = v.u8(at + 72);
        a.streaming_offset = v.u64(at + 32);
        a.optional_streaming_offset = v.u64(at + 40);
        if (!identities.insert(a.guid).second)
            throw Error("Duplicate RPAK asset GUID");
        for (U j = 0; j < 4; ++j)
        {
            const auto c = v.u8(at + 76 + j);
            if (c)
                a.type.push_back(static_cast<char>(c));
        }
        if (v.u16(at + 48) > pageCount)
            throw Error("RPAK asset pageEnd out of range");
        a.header = pointer(p, at + 16, v.u32(at + 68));
        if (!absent(v, at + 24))
        {
            auto start = pointer(p, at + 24, 0);
            a.data = {start.offset, 0};
        }
        const U dependencyIndex = v.u32(at + 56), dependencyN = v.u16(at + 64);
        const U dependentIndex = v.u32(at + 52), dependentN = v.u32(at + 60);
        if (dependencyIndex > guidCount || dependencyN > guidCount - dependencyIndex ||
            dependentIndex > dependentCount || dependentN > dependentCount - dependentIndex)
            throw Error("RPAK asset dependency range out of bounds");
        a.dependencies.reserve(static_cast<std::size_t>(dependencyN));
        for (U j = 0; j < dependencyN; ++j)
            a.dependencies.push_back(v.u64(pointer(p, guids + (dependencyIndex + j) * 8, 8).offset));
        a.blocker = "Native export is not implemented for this asset type/version; raw output is a header fragment, "
                    "not a conversion-ready asset.";
        if (const auto nameOffset = asset_name_offset(a.type, a.version);
            nameOffset && a.header.size >= U(*nameOffset) + 8)
            a.name = page_string(p, a.header.offset + *nameOffset);
        // EFCT v2 catalog108: 16-byte collection header -> 40-byte
        // EffectData_v2 -> pFileName. Only a single named collection has
        // an unambiguous inventory name. This does not decode its elements.
        if (a.type == "efct" && a.version == 2 && a.header.size == 16 && v.u64(a.header.offset + 8) == 1)
        {
            const auto collection = pointer(p, a.header.offset, 40);
            a.name = page_string(p, collection.offset);
        }
        if (a.type == "matl")
        {
            try
            {
                a.name = material_name(p, a);
                a.native_export = true;
                a.blocker.clear();
            }
            catch (const Error &error)
            {
                a.native_export = false;
                a.blocker = std::string("MATL native route: ") + error.what();
            }
        }
        p.assets.push_back(std::move(a));
    }
    // Inspection reads the STARPAK companions once or more per texture and model: open each file once for the pass.
    std::optional<CompanionReadScope> companion_reads;
    const bool list_only = PackageListScope::active();
    const auto *wanted = PackageWantScope::active();
    const auto name_only = [&](const Asset &a) { return list_only || (wanted && !(*wanted)(a)); };
    if (inspect_native)
        companion_reads.emplace();
    // Resolve cross-asset routes only after the inventory is complete.
    std::atomic_size_t inspected{0};
    const auto trace_inventory = std::chrono::steady_clock::now();
    std::map<std::string, double> trace_types;
    std::vector<Asset *> light, heavy;
    if (inspect_native)
        for (auto &a : p.assets)
        {
            if (companion_type(a.type) || a.type == "wrap" || a.type == "ui" || structured_type(a.type) ||
                auxiliary_type(a.type))
                light.push_back(&a);
            else if (heavy_inspection(a) && (named_by_inspection(a) || !name_only(a)))
                heavy.push_back(&a);
        }
    // Summed worker time per asset type, for the load trace below.
    std::mutex trace_mutex;
    const auto add_times = [&](const std::map<std::string, double> &own) {
        std::lock_guard lock(trace_mutex);
        for (const auto &[type, ms] : own)
            trace_types[type] += ms;
    };
    // What is read of each asset is written down when all are read: an asset may name the others that refer to it.
    struct Made
    {
        std::string name, blocker;
        bool native = false;
    };
    std::vector<Made> made(light.size());
    std::optional<LayoutIndex> layouts;
    if (std::ranges::any_of(light, [](const Asset *a) { return a->type == "stgs"; }))
        layouts.emplace(std::span<const Package>(&p, 1));
    const FindLayout find_layout = [&](std::uint64_t guid) { return (*layouts)(guid); };
    constexpr std::size_t light_slice = 64;
    parallel_for_budgeted((light.size() + light_slice - 1) / light_slice, {}, parallel_package_budget, [&](std::size_t i) {
        std::map<std::string, double> own;
        for (std::size_t j = i * light_slice; j < std::min(light.size(), (i + 1) * light_slice); ++j)
        {
            const Asset &a = *light[j];
            auto &out = made[j];
            out = {a.name, a.blocker, a.native_export};
            if ((inspected++ & 255) == 0)
                report_load_progress(LoadStage::references, inspected, light.size());
            const auto begin = std::chrono::steady_clock::now();
            try
            {
                const auto named = [&](const std::string &name) {
                    if (!name.empty())
                        out.name = name;
                };
                if (companion_type(a.type))
                {
                    const auto value = inspect_companion(p, a);
                    named(value.name);
                    out.native = value.native_export;
                    out.blocker = value.blocker;
                }
                else if (a.type == "wrap")
                {
                    out.name = inspect_wrap(p, a).name;
                    if (!list_only)
                        out.blocker = wrap_blocker(p, a);
                    out.native = out.blocker.empty();
                }
                else
                {
                    if (a.type == "ui")
                        out.name = preview_ui(p, a).name;
                    else if (structured_type(a.type))
                        out.name = preview_structured(std::span<const Package>(&p, 1), p, a, layouts ? find_layout : FindLayout{}).name;
                    else
                        named(inspect_auxiliary(p, a).name);
                    out.native = true;
                    out.blocker.clear();
                }
            }
            catch (const std::exception &e)
            {
                out.blocker = e.what();
            }
            own[a.type] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        }
        add_times(own);
    });
    for (std::size_t i = 0; i < light.size(); ++i)
    {
        light[i]->name = std::move(made[i].name);
        light[i]->native_export = made[i].native;
        light[i]->blocker = std::move(made[i].blocker);
    }
    std::function<std::string(const Asset &)> shader_check;
    if (std::any_of(heavy.begin(), heavy.end(),
                    [&](const Asset *a) { return (a->type == "shdr" || a->type == "shds") && !name_only(*a); }))
        shader_check = shader_checker(p);
    // Per-asset native route checks are independent read-only walks of the
    // immutable image; run the expensive families across cores.
    constexpr std::size_t slice = 64;
    parallel_for_budgeted((heavy.size() + slice - 1) / slice, {}, parallel_package_budget, [&](std::size_t i) {
        std::map<std::string, double> local;
        for (std::size_t j = i * slice; j < std::min(heavy.size(), (i + 1) * slice); ++j)
        {
            const auto begin = std::chrono::steady_clock::now();
            const bool only_name = name_only(*heavy[j]);
            inspect_heavy(p, *heavy[j], shader_check, only_name);
            export_checks.fetch_add(!only_name, std::memory_order_relaxed);
            local[heavy[j]->type] +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        }
        add_times(local);
    });
    {
        std::string text = "rpak: " + path_text(p.path.filename()) + " inspect pass " +
                           std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now() - trace_inventory)
                                              .count()) +
                           " ms:";
        for (auto &[t, ms] : trace_types)
            if (ms > 50)
                text += " " + t + "(workers)=" + std::to_string(int(ms));
        rsr::load_trace(text);
    }
    list_effects(p);
    p.warnings.push_back(
        "Names are read only for explicitly recognized header layouts; empty names are unresolved, not guessed.");
    return p;
}
}
Package parse(fs::path path, Bytes bytes, bool inspect_native = true)
{
    return parse_shared(std::move(path), make_storage(std::move(bytes)), inspect_native);
}
Package parse_normalized_rpak(fs::path path, Bytes image)
{
    return parse(std::move(path), std::move(image));
}
Package parse_normalized_rpak(fs::path path, StoragePtr image)
{
    if (!image)
        throw Error("Missing normalized RPAK storage");
    return parse_shared(std::move(path), std::move(image));
}
Package parse_normalized_rpak_metadata(fs::path path, StoragePtr image)
{
    if (!image)
        throw Error("Missing normalized RPAK storage");
    return parse_shared(std::move(path), std::move(image), false);
}
Package parse_normalized_rpak_metadata(fs::path path, Bytes image)
{
    return parse(std::move(path), std::move(image), false);
}
// Decompresses stored RPAK bytes and rewrites the header to describe the expanded image
// (compression flags cleared, stored size = expanded size).
static Bytes expand_rpak_image(const fs::path &path)
{
    // The compressed file is read through a mapping: no private copy of it.
    const auto shared = shared_package_file(path);
    const auto file = file_view(path);
    const auto source = file->span();
    const View header{source};
    const auto flags = header.u16(6) & ~0x8300U;
    if (!shared)
        count_package_read(source.size());
    Bytes image;
    if (shared)
        image = *shared;
    else
        image = decode_rpak_storage(source);
    image[6] = static_cast<std::uint8_t>(flags);
    image[7] = static_cast<std::uint8_t>(flags >> 8);
    for (unsigned i = 0; i < 8; ++i)
        image[24 + i] = static_cast<std::uint8_t>(std::uint64_t(image.size()) >> (i * 8));
    return image;
}
// The decompressed image of a package file exists once per process while anything holds it: every opener (map
// providers, dependency packs, metadata searches) shares it, concurrent openers wait for the first expansion, and it is
// freed with its last holder. A file changed on disk is a different image.
namespace
{
struct ExpandedSlot
{
    std::mutex mutex; // held while the image is expanded
    fs::path path;
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::weak_ptr<const ByteStorage> image;
};
struct ExpandedRegistry
{
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<ExpandedSlot>> slots;
};
ExpandedRegistry &expanded_registry()
{
    static auto *registry = new ExpandedRegistry; // detached readers may outlive static destruction
    return *registry;
}
StoragePtr expanded_image(const fs::path &path, const std::function<Bytes()> &expand)
{
    std::shared_ptr<ExpandedSlot> slot;
    {
        auto &registry = expanded_registry();
        std::lock_guard lock(registry.mutex);
        auto &entry = registry.slots[lower(path_text(fs::absolute(path).lexically_normal()))];
        if (!entry)
            entry = std::make_shared<ExpandedSlot>();
        slot = entry;
    }
    std::lock_guard lock(slot->mutex);
    const auto size = std::uint64_t(fs::file_size(path));
    const auto time = std::int64_t(fs::last_write_time(path).time_since_epoch().count());
    if (slot->size == size && slot->time == time)
        if (auto live = slot->image.lock())
            return live;
    // Exposed as foreign memory: the shared image is never editable, not even by fixtures.
    auto bytes = std::make_shared<const Bytes>(expand());
    const auto data = bytes->data();
    const auto count = bytes->size();
    // Not make_shared: the image's memory must not wait for the registry's weak reference.
    StoragePtr image(new ByteStorage(data, count, std::move(bytes)));
    slot->path = path;
    slot->size = size;
    slot->time = time;
    slot->image = image;
    return image;
}
}
std::vector<ExpandedImage> expanded_images()
{
    std::vector<std::shared_ptr<ExpandedSlot>> slots;
    {
        auto &registry = expanded_registry();
        std::lock_guard lock(registry.mutex);
        for (const auto &[key, slot] : registry.slots)
            slots.push_back(slot);
    }
    std::vector<ExpandedImage> out;
    for (const auto &slot : slots)
    {
        std::unique_lock lock(slot->mutex, std::try_to_lock);
        if (!lock)
            continue; // being expanded now
        if (const auto image = slot->image.lock())
            out.push_back({slot->path, image->size(), image.use_count() - 1});
    }
    return out;
}
std::string rpak_head_problem(std::span<const std::uint8_t> head)
{
    if (head.empty())
        return "The file is empty";
    const View h{head};
    if (h.size() < 4 || h.u32(0) != 0x6b615052)
        return "This is not an RPak: it does not start with RPak";
    if (h.size() < 6)
        return "The RPak is cut off in its header";
    const auto version = h.u16(4);
    if (version < 6 || version > 8)
        return "RPak version " + std::to_string(version) + " is not supported, RUT reads 6, 7 and 8";
    if (h.size() < (version == 8 ? 128U : 88U))
        return "The RPak is cut off in its header";
    return {};
}
Package open_rpak(const fs::path &path)
{
    const auto trace_start = std::chrono::steady_clock::now();
    auto trace = [&](const char *what) {
        rsr::load_trace("rpak: " + path_text(path.filename()) + " " + what + " at +" +
                        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - trace_start)
                                           .count()) +
                        " ms");
    };
    const auto head = read_range(path, 0, std::min<std::uint64_t>(128, fs::file_size(path)));
    if (const auto problem = rpak_head_problem(head); !problem.empty())
        throw Error(problem);
    if (const View h{head}; h.size() >= 128 && h.u32(0) == 0x6b615052 && h.u16(4) == 8 && !h.u16(80) &&
                            (h.u16(6) & 0x8300))
    {
        report_load_progress(LoadStage::decompressing, 0, h.u64(48));
        auto image = expanded_image(path, [&] { return expand_rpak_image(path); });
        report_load_progress(LoadStage::decompressing, image->size(), image->size());
        trace("decompressed");
        const auto encoding = h.u16(6);
        auto package = parse_profiled_rpak(path, std::move(image));
        trace("parsed");
        package.storage_encoding = (encoding & 0x8000) ? "zstd" : (encoding & 0x200) ? "oodle" : "rtech";
        package.source_header = head;
        package.warnings.push_back("Expanded package image: diagnostic ranges are decoded-image offsets, not "
                                   "compressed-file offsets. Original source header is retained separately.");
        return package;
    }
    if (const View h{head}; h.size() >= 128 && h.u16(4) == 8 && h.u16(80))
    {
        auto chain = reconstruct_rpak_chain(path, {}, false);
        auto package = parse_profiled_rpak(path, chain_storage(chain));
        package.storage_encoding = "patch-chain";
        const auto &original = chain.inputs.front().source_header;
        package.source_header.assign(original.begin(), original.end());
        package.warnings.push_back("Patch chain reconstructed in memory. Diagnostic ranges address the normalized "
                                   "image; source packages are preserved.");
        return package;
    }
    if (const View h{head}; h.u16(4) == 6 || h.u16(4) == 7)
        return open_legacy_rpak(path);
    auto source = read_file(path);
    count_package_read(source.size());
    trace("read");
    View{source}.require(0, 128);
    return parse_profiled_rpak(path, std::move(source));
}
// Map-provider open: uncompressed, unpatched v8 packages are memory-mapped (only the tables are
// touched while indexing; asset pages fault in on demand and are file-backed, so they cost no
// private commit). Compressed, patched, legacy or externally-profiled packages decode as before.
Package open_rpak_mapped(const fs::path &path)
{
    auto head = read_range(path, 0, std::min<std::uint64_t>(128, fs::file_size(path)));
    const View h{head};
    if (h.size() < 128 || h.u32(0) != 0x6b615052 || h.u16(4) != 8 || h.u16(80) || (h.u16(6) & 0x8300))
        return open_rpak(path);
    auto mapped = map_file_storage(path);
    if (!mapped)
        return open_rpak(path);
    if (!external_asset_metadata(mapped->span()).references.empty())
        return open_rpak(path);
    const auto start = std::chrono::steady_clock::now();
    auto package = parse_shared(path, std::move(mapped));
    package.storage_encoding = "mapped";
    rsr::load_trace(
        "rpak: " + path_text(path.filename()) + " mapped+indexed in " +
        std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()) +
        " ms");
    return package;
}
// Asset GUIDs of one package for directory-wide GUID indexes: metadata only (no native
// inspection pass); uncompressed packages are mapped so only their tables are touched.
Package open_rpak_metadata(const fs::path &path)
{
    auto head = read_range(path, 0, std::min<std::uint64_t>(128, fs::file_size(path)));
    const View h{head};
    Package package;
    if (h.size() >= 128 && h.u32(0) == 0x6b615052 && h.u16(4) == 8 && !h.u16(80))
        try
        {
            if (!(h.u16(6) & 0x8300))
            {
                if (auto mapped = map_file_storage(path))
                    package = parse_shared(path, std::move(mapped), false);
                else
                    package = parse(path, read_file(path), false);
            }
            else
            {
                package = parse_shared(path, expanded_image(path, [&] { return expand_rpak_image(path); }), false);
            }
        }
        catch (const std::exception &)
        {
            package = open_rpak(path);
        }
    else
        package = open_rpak(path);
    return package;
}
std::vector<std::uint64_t> rpak_asset_guids(const fs::path &path)
{
    auto package = open_rpak_metadata(path);
    std::vector<std::uint64_t> out;
    out.reserve(package.assets.size());
    for (const auto &a : package.assets)
        if (a.guid && !a.part)
            out.push_back(a.guid);
    return out;
}
ExportResult export_rpak(const Package &p, const Asset &a, bool raw)
{
    if (p.format != "rpak" || a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Asset does not belong to this RPAK");
    ExportResult result;
    if (raw)
    {
        const auto stem = base(a);
        result.files.push_back({stem + ".header.raw.bin", copy(p, a.header)});
        std::ostringstream m;
        m << "{\"kind\":\"rpak-raw-header-fragment\",\"conversion_ready\":false,\"guid\":" << json_string(hex64(a.guid))
          << ",\"type\":" << json_string(a.type) << ",\"version\":" << a.version << ",\"name\":" << json_string(a.name)
          << ",\"file_offset\":" << a.header.offset << ",\"size\":" << a.header.size
          << ",\"limitation\":\"Only exact declared header bytes; referenced pages and STARPAKs are not included.\"}\n";
        const auto text = m.str();
        result.files.push_back({stem + ".json", Bytes(text.begin(), text.end())});
        result.warnings.push_back(
            "Raw header fragment preserves stored PagePtrs and is not a standalone native asset.");
        return result;
    }
    if (!a.native_export)
        throw Error(a.blocker.empty() ? "Unsupported RPAK native export" : a.blocker);
    if (a.type == "Ptch" || a.type == "mt4a" || a.type == "hsys")
        return export_catalogue(p, a);
    if (a.type == "efct")
    {
        const std::pair<std::size_t, std::size_t> item{0, a.index};
        auto json = efct_interchange_json({&p, 1}, {&item, 1});
        result.files.push_back({"efct/0x" + hex64(a.guid) + ".json", Bytes(json.begin(), json.end())});
        return result;
    }
    if (companion_type(a.type))
        return export_companion(p, a);
    if (a.type == "wrap")
        return export_wrap(p, a);
    if (a.type == "ui")
        return export_ui(p, a);
    if (structured_type(a.type))
        return export_structured(p, a);
    if (a.type == "locl" || a.type == "subt" || a.type == "rtk" || a.type == "uimg" || a.type == "font" ||
        a.type == "uiia")
        return export_auxiliary(p, a);
    if (a.type == "matl")
        return export_material(p, a);
    if (a.type == "txtr" && (a.version == 8 || a.version == 9 || a.version == 10))
        return export_rpak_texture(p, a);
    if (a.type == "shdr" || a.type == "shds")
        return export_shader(p, a);
    if (a.type == "arig" && (a.version >= 4 && a.version <= 7))
        return export_model(p, a);
    if (a.type == "aseq")
        return export_sequence(p, a);
    if (a.type == "dtbl" && (a.version == 0 || a.version == 1))
        return export_datatable(p, a);
    if (a.type == "mdl_" && model_version_profile(a.version))
        return export_studio_model(p, a);
    throw Error("Unsupported RPAK native export type/version");
}
std::uint64_t inspected_for_export()
{
    return export_checks.load(std::memory_order_relaxed);
}
}
