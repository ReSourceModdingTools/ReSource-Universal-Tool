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
#include "formats/rpak_legacy.hpp"
#include "formats/companion.hpp"
#include "formats/efct.hpp"
#include "formats/asset_profiles.hpp"
#include <limits>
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
Range pointer(const Package &p, U at, U size, bool optional = false)
{
    const auto v = p.view();
    if (optional && absent(v, at))
        return {};
    const auto page = v.u32(at), off = v.u32(at + 4);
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
void inspect_heavy(const Package &p, Asset &a, const std::function<std::string(const Asset &)> &shader_check)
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
            a.blocker = rpak_texture_blocker(p, a);
        }
        else if (a.type == "shdr" || a.type == "shds")
        {
            a.name = (a.type == "shdr" ? "shader/0x" : "shaderset/0x") + hex64(a.guid) + ".rpak";
            a.blocker = shader_check(a);
        }
        else if (a.type == "arig")
            a.blocker = model_blocker(p, a);
        else if (a.type == "aseq")
            a.blocker = sequence_blocker(p, a);
        else if (a.type == "dtbl")
        {
            a.name = datatable_name(a);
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
        // A segment is allocated in whole units of its own alignment, so its pages may use the declared size
        // rounded up to that alignment (packers write the unrounded sum).
        const U segmentAlign = v.u32(seg + segment * 16 + 4), declared = v.u64(seg + segment * 16 + 8);
        const U capacity = (declared + segmentAlign - 1) & ~(segmentAlign - 1);
        if (padded > capacity || size > capacity - padded)
            throw Error("RPAK pages exceed segment capacity");
        segmentUsed[segment] = padded + size;
        const U offset = take(size, 1);
        p.segments.push_back({offset, size});
    }
    if (cursor != v.size())
        throw Error("RPAK trailing or embedded data is unsupported");
    for (U i = 0; i < pointerCount; ++i)
    {
        auto source = pointer(p, relocs + i * 8, 8);
        if (!absent(v, source.offset))
            (void)pointer(p, source.offset, 0);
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
    if (inspect_native)
        companion_reads.emplace();
    // Resolve cross-asset routes only after the inventory is complete.
    std::size_t inspected = 0;
    const auto trace_inventory = std::chrono::steady_clock::now();
    std::map<std::string, double> trace_types;
    std::vector<Asset *> heavy;
    if (inspect_native)
        for (auto &a : p.assets)
        {
            const auto trace_asset = std::chrono::steady_clock::now();
            struct TraceAsset
            {
                std::map<std::string, double> &m;
                const std::string &type;
                std::chrono::steady_clock::time_point t;
                ~TraceAsset()
                {
                    m[type] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
                }
            } trace_guard{trace_types, a.type, trace_asset};
            if ((inspected++ & 255) == 0)
                report_load_progress(LoadStage::references, inspected, p.assets.size());
            if (companion_type(a.type))
            {
                try
                {
                    const auto value = inspect_companion(p, a);
                    if (!value.name.empty())
                        a.name = value.name;
                    a.native_export = value.native_export;
                    a.blocker = value.blocker;
                }
                catch (const std::exception &e)
                {
                    a.blocker = e.what();
                }
            }
            else if (a.type == "wrap")
            {
                try
                {
                    const auto info = inspect_wrap(p, a);
                    a.name = info.name;
                    a.blocker = wrap_blocker(p, a);
                    a.native_export = a.blocker.empty();
                }
                catch (const std::exception &e)
                {
                    a.blocker = e.what();
                }
            }
            else if (a.type == "ui")
            {
                try
                {
                    const auto value = preview_ui(p, a);
                    a.name = value.name;
                    a.native_export = true;
                    a.blocker.clear();
                }
                catch (const std::exception &e)
                {
                    a.blocker = e.what();
                }
            }
            else if (structured_type(a.type))
            {
                try
                {
                    const auto value = preview_structured(p, a);
                    a.name = value.name;
                    a.native_export = true;
                    a.blocker.clear();
                }
                catch (const std::exception &e)
                {
                    a.blocker = e.what();
                }
            }
            else if (a.type == "locl" || a.type == "subt" || a.type == "rtk" || a.type == "uimg" || a.type == "font" ||
                     a.type == "uiia")
            {
                try
                {
                    const auto value = inspect_auxiliary(p, a);
                    if (!value.name.empty())
                        a.name = value.name;
                    a.native_export = true;
                    a.blocker.clear();
                }
                catch (const std::exception &e)
                {
                    a.blocker = e.what();
                }
            }
            else if (heavy_inspection(a))
            {
                heavy.push_back(&a);
            }
        }
    std::function<std::string(const Asset &)> shader_check;
    if (std::any_of(heavy.begin(), heavy.end(), [](const Asset *a) { return a->type == "shdr" || a->type == "shds"; }))
        shader_check = shader_checker(p);
    // Per-asset native route checks are independent read-only walks of the
    // immutable image; run the expensive families across cores.
    constexpr std::size_t slice = 64;
    // Summed worker time per asset type of the parallel pass, for the load trace below.
    std::mutex trace_heavy_mutex;
    std::map<std::string, double> trace_heavy;
    parallel_for_budgeted((heavy.size() + slice - 1) / slice, {}, parallel_package_budget, [&](std::size_t i) {
        std::map<std::string, double> local;
        for (std::size_t j = i * slice; j < std::min(heavy.size(), (i + 1) * slice); ++j)
        {
            const auto begin = std::chrono::steady_clock::now();
            inspect_heavy(p, *heavy[j], shader_check);
            local[heavy[j]->type] +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        }
        std::lock_guard lock(trace_heavy_mutex);
        for (auto &[t, ms] : local)
            trace_heavy[t] += ms;
    });
    {
        std::string text = "rpak: " + path_text(p.path.filename()) + " inspect pass " +
                           std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now() - trace_inventory)
                                              .count()) +
                           " ms:";
        for (auto &[t, ms] : trace_types)
            if (ms > 50)
                text += " " + t + "=" + std::to_string(int(ms));
        for (auto &[t, ms] : trace_heavy)
            if (ms > 50)
                text += " " + t + "(workers)=" + std::to_string(int(ms));
        rsr::load_trace(text);
    }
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
static Bytes expand_rpak_image(std::span<const std::uint8_t> source)
{
    const View header{source};
    const auto flags = header.u16(6) & ~0x8300U;
    auto image = decode_rpak_storage(source);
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
        // The compressed file is read through a mapping: no private copy of it, and none at all when the image is open.
        auto image = expanded_image(path, [&] { return expand_rpak_image(file_view(path)->span()); });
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
    auto source = read_file(path);
    trace("read");
    const View header{source};
    header.require(0, 6);
    if (header.u16(4) == 6 || header.u16(4) == 7)
        return open_legacy_rpak(path, std::move(source));
    header.require(0, 128);
    if (header.u16(80))
    {
        auto chain = reconstruct_rpak_chain(path, std::move(source));
        auto package = parse_profiled_rpak(path, std::move(chain.image));
        package.storage_encoding = "patch-chain";
        const auto &original = chain.inputs.front().source_header;
        package.source_header.assign(original.begin(), original.end());
        package.warnings.push_back("Patch chain reconstructed in memory. Diagnostic ranges address the normalized "
                                   "image; source packages are preserved.");
        return package;
    }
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
                package = parse_shared(path, expanded_image(path, [&] { return expand_rpak_image(file_view(path)->span()); }), false);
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
        if (a.guid)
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
}
