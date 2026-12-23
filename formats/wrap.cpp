#include "foundation/map_vpk_source.hpp"
#include "formats/wrap.hpp"
#include "foundation/guid.hpp"
#include <algorithm>
#include <limits>
#include <mutex>
#include <set>
#include <map>
#include <memory>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace rsr
{
namespace
{
using U = std::uint64_t;
U limit()
{
    return available_physical_memory();
} // WRAP payloads are decoded in memory

std::mutex codec_mutex;
WrapDecode decoder;
fs::path decoder_path;
struct Library
{
    HMODULE module = nullptr;
    ~Library()
    {
        if (module)
            FreeLibrary(module);
    }
};
U page_pointer(const Package &p, U at, U bytes)
{
    auto v = p.view();
    v.require(at, 8);
    auto page = v.u32(at), offset = v.u32(at + 4);
    if (page >= p.segments.size())
        throw Error("WRAP page index is invalid");
    const auto &s = p.segments[page];
    if (offset > s.size || bytes > s.size - offset)
        throw Error("WRAP payload exceeds page");
    v.require(s.file_offset + offset, bytes);
    return s.file_offset + offset;
}
std::string page_text(const Package &p, U at)
{
    auto offset = page_pointer(p, at, 1);
    const auto &page = p.segments[p.view().u32(at)];
    return p.view().cstring(offset, std::size_t(page.file_offset + page.size - offset)); // bounded by the page
}
void belongs(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "wrap" || a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("WRAP does not belong to package");
}
std::string portable(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    return path_text(checked_relative(name));
}
bool text_extension(std::string path)
{
    const auto ext = lower(path_text(path_utf8(path).extension()));
    return ext == ".nut" || ext == ".gnut" || ext == ".txt" || ext == ".cfg" || ext == ".json" || ext == ".rson" ||
           ext == ".csv" || ext == ".res" || ext == ".vdf" || ext == ".ini";
}
// Validated STARPAK entry table. Exporting every WRAP of a package hits the same STARPAK repeatedly, so the
// footer read and validation run once per file revision (path, size, write time) instead of once per asset.
struct StarpakIndex
{
    U length = 0;
    fs::file_time_type time{};
    std::map<U, U> entries;
};
std::shared_ptr<const StarpakIndex> starpak_index(const fs::path &path, U length, fs::file_time_type time)
{
    static std::mutex cache_mutex;
    static std::map<fs::path, std::shared_ptr<const StarpakIndex>> cache;
    {
        std::lock_guard lock(cache_mutex);
        if (const auto hit = cache.find(path);
            hit != cache.end() && hit->second->length == length && hit->second->time == time)
            return hit->second;
    }
    if (length < 4104)
        throw Error("WRAP STARPAK is truncated");
    const auto head = read_range(path, 0, 8);
    const View header{head};
    if (header.u32(0) != 0x6b505253 || header.u32(4) != 1)
        throw Error("WRAP STARPAK requires SRPk/version1");
    const auto footer = read_range(path, length - 8, 8);
    const auto count = View{footer}.u64(0);
    if (count > (length - 4104) / 16)
        throw Error("WRAP STARPAK footer count is invalid");
    const auto start = length - 8 - count * 16;
    const auto table = read_range(path, start, count * 16);
    const View view{table};
    auto index = std::make_shared<StarpakIndex>();
    index->length = length;
    index->time = time;
    auto &entries = index->entries;
    for (U i = 0; i < count; ++i)
    {
        const auto at = view.u64(i * 16), size = view.u64(i * 16 + 8);
        if (at < 4096 || (at & 4095) || !size || at > start || size > start - at || !entries.emplace(at, size).second)
            throw Error("WRAP STARPAK entry range is invalid");
    }
    U end = 4096;
    for (const auto &[at, size] : entries)
    {
        if (at < end)
            throw Error("WRAP STARPAK entries overlap");
        end = at + size;
    }
    std::lock_guard lock(cache_mutex);
    cache[path] = index;
    return index;
}
Bytes streamed(const Package &p, const std::vector<std::string> &paths, U handle, U skip, U bytes)
{
    if (handle == UINT64_MAX)
        throw Error("WRAP has no stream handle");
    const auto file = handle & 4095, offset = handle & ~U(4095);
    if (file >= paths.size() || offset < 4096)
        throw Error("WRAP stream namespace/handle is invalid");
    auto reference = paths[std::size_t(file)];
    std::replace(reference.begin(), reference.end(), '\\', '/');
    const auto path = streaming_companion(p.path, reference);
    if (!fs::is_regular_file(path))
        throw Error("WRAP STARPAK is missing: " + path_text(path));
    const auto length = fs::file_size(path);
    const auto time = fs::last_write_time(path);
    const auto index = starpak_index(path, length, time);
    const auto &entries = index->entries;
    const auto found = entries.find(offset);
    if (found == entries.end() || skip > found->second || bytes > found->second - skip)
        throw Error("WRAP stream payload exceeds authenticated entry");
    auto out = read_range(path, offset + skip, bytes);
    if (fs::file_size(path) != length || fs::last_write_time(path) != time)
        throw Error("WRAP STARPAK changed during export");
    return out;
}
}
WrapInfo inspect_wrap(const Package &p, const Asset &a)
{
    belongs(p, a);
    auto v = p.view();
    v.require(a.header.offset, a.header.size);
    const auto h = a.header.offset;
    WrapInfo out;
    if (a.version == 1)
    {
        if (a.header.size != 16)
            throw Error("WRAP v1 requires header16");
        out.stored_size = out.decoded_size = v.u32(h);
        out.path = out.name = out.export_name = "0x" + hex64(a.guid) + ".bin";
    }
    else if (a.version == 7)
    {
        if (a.header.size != 40)
            throw Error("WRAP v7 requires header40");
        out.path = page_text(p, h);
        const auto declared_path_size = v.u16(h + 28), skip = v.u16(h + 30);
        const auto path_size = declared_path_size == out.path.size() + 1 ? declared_path_size - 1 : declared_path_size;
        if (skip > path_size || path_size > out.path.size())
            throw Error("WRAP path boundaries are invalid");
        out.name = portable(out.path.substr(skip));
        out.export_name = out.name;
        if (path_size < out.path.size())
        {
            const auto suffix = out.path.substr(path_size);
            if (suffix.empty() || suffix.front() != '.' || suffix.find_first_of("/\\") != std::string::npos)
                throw Error("WRAP VM suffix is invalid");
            auto base = path_utf8(out.path.substr(skip, path_size - skip));
            const auto extension = base.extension();
            base.replace_extension(path_utf8(suffix));
            base += extension;
            out.export_name = portable(path_text(base));
        }
        out.stored_size = v.u32(h + 20);
        out.decoded_size = v.u32(h + 24);
        out.flags = v.u16(h + 34);
        if (out.flags & ~0x15u)
            throw Error("WRAP has unknown flag bits");
        out.compressed = (out.flags & 1) && out.stored_size < out.decoded_size;
        out.streamed = (out.flags & 16) != 0;
        out.prefix_size = out.compressed ? 0
                          : out.streamed
                              ? (out.stored_size >= out.decoded_size ? out.stored_size - out.decoded_size : 0)
                              : ((out.flags & 5) == 5 ? 2 : 0);
        const auto source = path_utf8(out.path.substr(0, path_size));
        const auto ext = lower(path_text(source.extension()));
        out.script = ext == ".nut" || ext == ".gnut";
    }
    else
        throw Error("WRAP version is unsupported");
    if (out.decoded_size > limit() || out.stored_size > limit())
        throw Error("WRAP payload exceeds available memory");
    if (out.compressed && !out.stored_size)
        throw Error("Compressed WRAP has an empty payload");
    return out;
}
Bytes read_wrap(const Package &p, const Asset &a)
{
    const auto info = inspect_wrap(p, a);
    const U bytes = info.compressed ? info.stored_size : info.decoded_size;
    Bytes data;
    auto v = p.view();
    if (info.streamed)
    {
        std::string errors;
        bool found = false;
        if (a.streaming_offset != UINT64_MAX)
            try
            {
                data = streamed(p, p.streaming_paths, a.streaming_offset, info.prefix_size, bytes);
                found = true;
            }
            catch (const std::exception &e)
            {
                errors = e.what();
            }
        if (!found && a.optional_streaming_offset != UINT64_MAX)
            try
            {
                data = streamed(p, p.optional_streaming_paths, a.optional_streaming_offset, info.prefix_size, bytes);
                found = true;
            }
            catch (const std::exception &e)
            {
                if (!errors.empty())
                    errors += "; ";
                errors += e.what();
            }
        if (!found)
            throw Error(errors.empty() ? "WRAP has no usable STARPAK payload" : errors);
    }
    else
    {
        const auto at = page_pointer(p, a.header.offset + 8, bytes + info.prefix_size) + info.prefix_size;
        const auto span = v.slice(at, bytes).bytes;
        if (info.compressed) // decode straight from the mapped page, no staging copy
            return decode_oodle_payload(span, info.decoded_size);
        data.assign(span.begin(), span.end());
    }
    if (info.compressed)
        return decode_oodle_payload(data, info.decoded_size);
    return data;
}
ExportResult export_wrap(const Package &p, const Asset &a, WrapExportOptions options)
{
    const auto info = inspect_wrap(p, a);
    auto bytes = read_wrap(p, a);
    ExportResult result;
    if (options.strip_text_terminator && text_extension(info.export_name) && !bytes.empty() && !bytes.back())
    {
        bytes.pop_back();
        result.warnings.push_back("Removed one text storage terminator by explicit export option.");
    }
    result.files.push_back({"wrap/" + (options.original_extensions ? info.name : info.export_name), std::move(bytes)});
    return result;
}
Bytes write_wrap_pak(std::span<const WrapSource> sources, std::uint64_t created)
{
    constexpr std::uint32_t data_page = 0, head_page = 1, head_size = 16, alignment = 16;
    constexpr U field_limit = (std::numeric_limits<std::uint32_t>::max)(); // page sizes and offsets are 32-bit fields
    if (sources.empty() || sources.size() > field_limit / head_size)
        throw Error("WRAP package needs at least 1 file and at most what 1 header page addresses");
    const auto put = [](Bytes &to, std::size_t at, U value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            to[at + i] = std::uint8_t(value >> (8 * i));
    };
    Bytes data, heads(sources.size() * head_size, 0), pointers, assets;
    std::set<U> guids;
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        const auto &source = sources[i];
        const auto guid = string_to_guid(portable(source.path));
        if (!guids.insert(guid).second)
            throw Error("WRAP path is used twice: " + source.path);
        const auto at = data.size(), head = i * head_size;
        // 1 zero byte outside the declared size ends text for readers that expect it.
        const auto end = (U(at) + source.data.size() + 1 + alignment - 1) / alignment * alignment;
        if (end > field_limit)
            throw Error("WRAP payloads exceed the 32-bit page size");
        data.insert(data.end(), source.data.begin(), source.data.end());
        data.resize(std::size_t(end), 0);
        put(heads, head, source.data.size(), 4);
        put(heads, head + 8, data_page, 4), put(heads, head + 12, at, 4);
        const auto pointer = pointers.size(), row = assets.size();
        pointers.resize(pointer + 8, 0);
        put(pointers, pointer, head_page, 4), put(pointers, pointer + 4, head + 8, 4);
        assets.resize(row + 80, 0);
        put(assets, row, guid, 8);
        put(assets, row + 16, head_page, 4), put(assets, row + 20, head, 4);
        put(assets, row + 24, UINT32_MAX, 4);
        put(assets, row + 32, UINT64_MAX, 8), put(assets, row + 40, UINT64_MAX, 8);
        put(assets, row + 48, head_page + 1, 2), put(assets, row + 50, 1, 2);
        put(assets, row + 68, head_size, 4), put(assets, row + 72, 1, 4);
        std::copy_n("wrap", 4, assets.begin() + std::ptrdiff_t(row + 76));
    }
    Bytes out(128, 0);
    const auto add = [&](U value, unsigned width) {
        out.resize(out.size() + width);
        put(out, out.size() - width, value, width);
    };
    // Same segment and page shape as the game's own 16-byte header assets (rson in common_early.rpak).
    add(0, 4), add(alignment, 4), add(heads.size(), 8);
    add(1, 4), add(alignment, 4), add(data.size(), 8);
    add(1, 4), add(alignment, 4), add(data.size(), 4);
    add(0, 4), add(alignment, 4), add(heads.size(), 4);
    for (const auto *part : {&pointers, &assets, &data, &heads})
        out.insert(out.end(), part->begin(), part->end());
    put(out, 0, 0x6b615052, 4), put(out, 4, 8, 2), put(out, 8, created, 8);
    put(out, 24, out.size(), 8), put(out, 48, out.size(), 8);
    put(out, 76, 2, 2), put(out, 78, 2, 2);
    put(out, 84, sources.size(), 4), put(out, 88, sources.size(), 4);
    return out;
}
std::string wrap_blocker(const Package &p, const Asset &a)
{
    try
    {
        auto info = inspect_wrap(p, a);
        if (info.compressed)
        {
            std::lock_guard lock(codec_mutex);
            if (!decoder)
                return "Compressed WRAP requires an explicitly selected Oodle decoder DLL";
        }
        if (info.streamed)
        {
            const bool mandatory = a.streaming_offset != UINT64_MAX && !p.streaming_paths.empty(),
                       optional = a.optional_streaming_offset != UINT64_MAX && !p.optional_streaming_paths.empty();
            if (!mandatory && !optional)
                return "WRAP has no matching STARPAK reference";
        }
        else
            page_pointer(p, a.header.offset + 8,
                         U(info.compressed ? info.stored_size : info.decoded_size) + info.prefix_size);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
bool oodle_decoder_available()
{
    std::lock_guard lock(codec_mutex);
    return bool(decoder);
}
namespace
{
// Later games ship the decoder as a DLL. The first payload that needs one looks for it in the game folder by the function
// it exports.
void find_oodle_library()
{
    static std::once_flag once;
    std::call_once(once, [] {
        const auto game = map::environment_game_folder();
        std::error_code ec;
        if (game.empty())
            return;
        for (fs::recursive_directory_iterator at(game, fs::directory_options::skip_permission_denied, ec), end;
             !ec && at != end; at.increment(ec))
        {
            std::error_code file;
            if (!at->is_regular_file(file) || lower(at->path().extension().string()) != ".dll")
                continue;
            try
            {
                const auto bytes = read_file(at->path());
                const std::string_view name = "OodleLZ_Decompress";
                if (std::search(bytes.begin(), bytes.end(), name.begin(), name.end()) == bytes.end())
                    continue;
                set_wrap_oodle_library(fs::absolute(at->path()));
                return;
            }
            catch (const std::exception &)
            {
                // Not a decoder that loads here; another file may be one.
            }
        }
    });
}
}
Bytes decode_oodle_payload(std::span<const std::uint8_t> source, std::size_t size)
{
    if (source.empty() || !size || size > static_cast<std::size_t>(INTPTR_MAX) ||
        source.size() > static_cast<std::size_t>(INTPTR_MAX))
        throw Error("Oodle payload dimensions exceed the supported bounded profile");
    const auto current = [] {
        std::lock_guard lock(codec_mutex);
        return decoder;
    };
    auto decode = current();
    if (!decode)
    {
        find_oodle_library();
        decode = current();
    }
    if (!decode)
        throw Error("This file is packed with Oodle and the game folder holds no Oodle decoder. Season 3 files do not "
                    "need one");
    auto result = decode(source, size);
    if (result.size() != size)
        throw Error("Oodle decoder returned a different payload size");
    return result;
}
void set_wrap_decoder(WrapDecode value)
{
    std::lock_guard lock(codec_mutex);
    decoder = std::move(value);
    decoder_path.clear();
}
void set_wrap_oodle_library(const fs::path &path)
{
    if (path.empty())
    {
        set_wrap_decoder({});
        return;
    }
    if (!path.is_absolute() || !fs::is_regular_file(path))
        throw Error("Oodle dependency must be an explicit absolute DLL path");
    auto library = std::make_shared<Library>();
    library->module =
        LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library->module)
        throw Error("Could not load the selected Oodle dependency");
    using Decode = std::intptr_t(__cdecl *)(const void *, std::intptr_t, void *, std::intptr_t, int, int, int, void *,
                                            std::intptr_t, void *, void *, void *, std::intptr_t, int);
    auto function = reinterpret_cast<Decode>(GetProcAddress(library->module, "OodleLZ_Decompress"));
    if (!function)
        throw Error("Selected DLL does not export OodleLZ_Decompress");
    WrapDecode value = [library, function](std::span<const std::uint8_t> source, std::size_t size) {
        Bytes out(size);
        const auto received =
            function(source.data(), static_cast<std::intptr_t>(source.size()), out.data(),
                     static_cast<std::intptr_t>(out.size()), 1, 0, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, 3);
        if (received != static_cast<std::intptr_t>(out.size()))
            throw Error("Oodle rejected the compressed WRAP payload");
        return out;
    };
    std::lock_guard lock(codec_mutex);
    decoder = std::move(value);
    decoder_path = path;
}
fs::path wrap_oodle_library()
{
    std::lock_guard lock(codec_mutex);
    return decoder_path;
}
}
