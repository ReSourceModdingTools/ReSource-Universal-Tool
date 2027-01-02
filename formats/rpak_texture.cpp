#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shared_mutex>
#include "foundation/core.hpp"
#include "formats/file_stat_cache.hpp"
#include <unordered_map>
#include "formats/rpak_other_codecs.hpp"
#include "formats/wrap.hpp"
#include <array>
#include <atomic>
#include <map>
#include <limits>
#include <mutex>
#include <sstream>

// Original S3 texture implementation. Header/STARPAK declarations derive from
// ReSource catalogs057/065 (research credit r-ex/rexx and rika). Format mappings,
// ascending mip allocation order and 16-byte mip allocation alignment were
// independently checked against genuine data and selected Alpha DDS outputs.
namespace rsr
{
namespace
{
struct Companion
{
    HANDLE handle = INVALID_HANDLE_VALUE;
    CachedFileStat stat;
    StoragePtr image;
    ~Companion()
    {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
};
std::shared_mutex companion_mutex;
unsigned batches = 0;
// A null entry is a file that could not be opened for shared reading: callers fall back to direct access.
std::unordered_map<std::wstring, std::shared_ptr<Companion>> companions;
std::unordered_map<std::wstring, fs::path> companion_paths;
std::unordered_map<std::wstring, bool> companion_present;
std::atomic_size_t companion_probes{0};

std::shared_ptr<Companion> companion(const fs::path &path)
{
    {
        std::shared_lock lock(companion_mutex);
        if (!batches)
            return {};
        if (auto it = companions.find(path.native()); it != companions.end())
            return it->second;
    }
    std::unique_lock lock(companion_mutex);
    if (!batches)
        return {};
    if (auto it = companions.find(path.native()); it != companions.end())
        return it->second;
    auto file = std::make_shared<Companion>();
    file->handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file->handle == INVALID_HANDLE_VALUE)
    {
        companions.emplace(path.native(), nullptr);
        return {};
    }
    file->stat = {fs::file_size(path), fs::last_write_time(path)};
    file->image = map_file_storage(path);
    companions.emplace(path.native(), file);
    return file;
}
}
CompanionReadScope::CompanionReadScope()
{
    std::unique_lock lock(companion_mutex);
    ++batches;
}
CompanionReadScope::~CompanionReadScope()
{
    std::unique_lock lock(companion_mutex);
    if (!--batches)
    {
        companions.clear();
        companion_paths.clear();
        companion_present.clear();
    }
}
fs::path cached_companion_path(const std::wstring &key, const std::function<fs::path()> &resolve)
{
    {
        std::shared_lock lock(companion_mutex);
        if (batches)
            if (auto it = companion_paths.find(key); it != companion_paths.end())
                return it->second;
    }
    auto path = resolve(); // outside the lock: it probes the filesystem, and its errors are never kept
    std::unique_lock lock(companion_mutex);
    if (batches)
        companion_paths.emplace(key, path);
    return path;
}
// Whether the file is there, asked of the disk once per batch and file: each texture of a package asks for the same few files,
// and every question goes through the file system and whatever watches it.
bool companion_exists(const fs::path &path)
{
    {
        std::shared_lock lock(companion_mutex);
        if (batches)
            if (const auto it = companion_present.find(path.native()); it != companion_present.end())
                return it->second;
    }
    std::unique_lock lock(companion_mutex); // the others wait for the answer instead of asking too
    if (batches)
        if (const auto it = companion_present.find(path.native()); it != companion_present.end())
            return it->second;
    ++companion_probes;
    std::error_code failed;
    const bool there = fs::exists(path, failed) || failed;
    if (batches && !failed)
        companion_present.emplace(path.native(), there);
    return there;
}
std::size_t companion_probe_count()
{
    return companion_probes;
}
fs::path cached_streaming_companion(const fs::path &package, std::string_view declared)
{
    // NUL cannot occur in a path, so it separates the package from the declared name unambiguously.
    auto key = package.native();
    key += L'\0';
    for (const unsigned char c : declared)
        key += wchar_t(c);
    return cached_companion_path(key, [&] { return streaming_companion(package, declared); });
}
CachedFileStat cached_file_stat(const fs::path &path)
{
    if (auto file = companion(path))
        return file->stat;
    return {fs::file_size(path), fs::last_write_time(path)};
}
Bytes read_companion_range(const fs::path &path, std::uint64_t offset, std::uint64_t length)
{
    if (auto file = companion(path); file && file->image)
    {
        auto bytes = View{file->image->span()}.slice(offset, length).bytes;
        return Bytes(bytes.begin(), bytes.end());
    }
    return read_range(path, offset, length);
}
void read_companion_range_into(const fs::path &path, std::uint64_t offset, std::span<std::uint8_t> out)
{
    if (auto file = companion(path); file && file->image)
    {
        const auto bytes = View{file->image->span()}.slice(offset, out.size()).bytes;
        std::copy(bytes.begin(), bytes.end(), out.begin());
        return;
    }
    const auto bytes = read_range(path, offset, out.size());
    if (bytes.size() != out.size())
        throw Error("Companion read returned a wrong length: " + path_text(path));
    std::copy(bytes.begin(), bytes.end(), out.begin());
}
namespace
{
using U = std::uint64_t;
struct Format
{
    unsigned dxgi, block, bytes;
};
Format pixel_format(unsigned index)
{
    static constexpr std::array<Format, 62> formats{
        {{71, 8, 0},  {72, 8, 0},  {74, 16, 0}, {75, 16, 0}, {77, 16, 0}, {78, 16, 0}, {80, 8, 0}, {81, 8, 0},
         {83, 16, 0}, {84, 16, 0}, {95, 16, 0}, {96, 16, 0}, {98, 16, 0}, {99, 16, 0}, {2, 0, 16}, {3, 0, 16},
         {4, 0, 16},  {6, 0, 12},  {7, 0, 12},  {8, 0, 12},  {10, 0, 8},  {11, 0, 8},  {12, 0, 8}, {13, 0, 8},
         {14, 0, 8},  {16, 0, 8},  {17, 0, 8},  {18, 0, 8},  {24, 0, 4},  {25, 0, 4},  {26, 0, 4}, {28, 0, 4},
         {29, 0, 4},  {30, 0, 4},  {31, 0, 4},  {32, 0, 4},  {34, 0, 4},  {35, 0, 4},  {36, 0, 4}, {37, 0, 4},
         {38, 0, 4},  {41, 0, 4},  {42, 0, 4},  {43, 0, 4},  {49, 0, 2},  {50, 0, 2},  {51, 0, 2}, {52, 0, 2},
         {54, 0, 2},  {56, 0, 2},  {57, 0, 2},  {58, 0, 2},  {59, 0, 2},  {61, 0, 1},  {62, 0, 1}, {63, 0, 1},
         {64, 0, 1},  {65, 0, 1},  {67, 0, 4},  {89, 0, 4},  {40, 0, 4},  {55, 0, 2}}};
    if (index >= formats.size())
        throw Error("Unsupported S3 texture image format " + std::to_string(index));
    return formats[index];
}
U mip_bytes(unsigned w, unsigned h, Format f)
{
    return f.block ? U((w + 3) / 4) * ((h + 3) / 4) * f.block : U(w) * h * f.bytes;
}
U align16(U n)
{
    return (n + 15) & ~U(15);
}
struct Source
{
    fs::path path;
    Range range;
};
struct MipSource
{
    Source source;
    unsigned codec = 0;
};
struct Plan
{
    bool direct = false;
    std::vector<MipSource> mip_sources;
    unsigned width = 0, height = 0, depth = 1, mips = 0, slices = 1;
    bool cube = false, volume = false;
    Format format{};
    std::vector<U> lengths;
    std::vector<Source> sources;
    std::string absent; // why the largest mips of the asset are not in this plan
};
struct Directory
{
    U size = 0;
    fs::file_time_type time{};
    std::map<U, U> chunks;
};
std::map<fs::path, std::shared_ptr<const Directory>> directories;
std::mutex directoriesMutex;
// Cached footer directory for one STARPAK. The file reads run outside the lock
// so concurrent texture loads from other STARPAKs never wait on this I/O.
std::shared_ptr<const Directory> starpak_directory(const fs::path &path, const CachedFileStat &current)
{
    const U size = current.size;
    const auto time = current.time;
    {
        std::lock_guard lock(directoriesMutex);
        if (auto it = directories.find(path); it != directories.end() && it->second->size == size &&
                                              it->second->time == time && !it->second->chunks.empty())
            return it->second;
    }
    if (size < 16)
        throw Error("Truncated STARPAK file");
    const auto head = read_companion_range(path, 0, 8);
    const View hv{head};
    if (hv.u32(0) != 0x6b505253 || hv.u32(4) != 1)
        throw Error("Unsupported STARPAK signature/version");
    const auto footer = read_companion_range(path, size - 8, 8);
    const U count = View{footer}.u64(0);
    if (count > (size - 16) / 16)
        throw Error("Invalid STARPAK footer count");
    const U tableStart = size - 8 - count * 16;
    const auto table = read_companion_range(path, tableStart, count * 16);
    const View tv{table};
    auto next = std::make_shared<Directory>();
    next->size = size;
    next->time = time;
    U lastEnd = 4096;
    for (U i = 0; i < count; ++i)
    {
        const U offset = tv.u64(i * 16), length = tv.u64(i * 16 + 8);
        if (offset < lastEnd || (offset & 4095) || (length & 4095) || !length || offset > tableStart ||
            length > tableStart - offset)
            throw Error("Invalid or overlapping STARPAK chunk range");
        if (!next->chunks.emplace(offset, length).second)
            throw Error("Duplicate STARPAK chunk offset");
        lastEnd = offset + length;
    }
    if (fs::file_size(path) != size || fs::last_write_time(path) != time)
        throw Error("STARPAK changed while its directory was read");
    std::lock_guard lock(directoriesMutex);
    return directories[path] = std::move(next);
}
fs::path external_path(const Package &p, const std::vector<std::string> &paths, U handle)
{
    if (handle == UINT64_MAX || (handle & 4095) >= paths.size())
        throw Error("Texture STARPAK namespace/handle is invalid");
    return cached_streaming_companion(p.path, paths[static_cast<std::size_t>(handle & 4095)]);
}
// The engine runs without an optional STARPAK: it shows the texture from the largest mip it has, and some games come
// without these files. The plan then starts at that mip too. Returns how many mips it left out.
unsigned drop_absent_mips(Plan &r, const Package &p, const Asset &a, unsigned optional)
{
    if (!optional || optional >= r.mips)
        return 0;
    const auto path = external_path(p, p.optional_streaming_paths, a.optional_streaming_offset);
    if (companion_exists(path))
        return 0;
    const auto size = [&] { return std::to_string(r.width) + " x " + std::to_string(r.height); };
    r.absent = size();
    r.width = std::max(1u, r.width >> optional);
    r.height = std::max(1u, r.height >> optional);
    r.depth = std::max(1u, r.depth >> optional);
    r.mips -= optional;
    r.lengths.erase(r.lengths.begin(), r.lengths.begin() + optional);
    r.absent = "Exported at " + size() + " instead of " + r.absent + ": the larger sizes are in " +
               path_text(path.filename()) + ", which this game does not have.";
    return optional;
}
Source external(const Package &p, const std::vector<std::string> &paths, U handle, U bytes)
{
    const auto path = external_path(p, paths, handle);
    handle &= ~U(4095);
    CachedFileStat current;
    try
    {
        current = cached_file_stat(path);
    }
    catch (const fs::filesystem_error &)
    {
        throw Error("Required texture STARPAK companion is missing: " + path_text(path));
    }
    const auto directory = starpak_directory(path, current);
    const auto &cache = *directory;
    // A footer entry authenticates a physical stream region, not necessarily
    // one texture. common_early/pc_all coalesces several logical allocations
    // into one entry, and native handles may begin inside that entry.
    auto next = cache.chunks.upper_bound(handle);
    if (next == cache.chunks.begin())
        throw Error("STARPAK directory has no region containing texture offset " + std::to_string(handle) + ": " +
                    path_text(path));
    auto chunk = std::prev(next);
    U cursor = handle, remaining = bytes;
    // A logical mip allocation may also cross physical footer boundaries.
    // Prove EVERY byte through adjacent authenticated intervals; any gap,
    // missing region or overrun still rejects the texture before reading it.
    while (remaining)
    {
        if (chunk == cache.chunks.end() || cursor < chunk->first || cursor - chunk->first >= chunk->second)
            throw Error("STARPAK authenticated regions do not fully cover requested texture bytes: " + path_text(path));
        const U available = chunk->second - (cursor - chunk->first), step = std::min(remaining, available);
        remaining -= step;
        cursor += step;
        if (remaining)
        {
            ++chunk;
            if (chunk == cache.chunks.end() || chunk->first != cursor)
                throw Error("STARPAK authenticated texture allocation crosses a directory gap: " + path_text(path));
        }
    }
    return {path, {handle, bytes}};
}
Plan plan_v8(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "txtr" || a.version != 8 || a.header.size != 56)
        throw Error("Native RPAK texture export supports only S3 txtr v8/header56");
    auto v = p.view();
    v.require(a.header.offset, 56);
    const U h = a.header.offset;
    if (v.u64(h) != a.guid)
        throw Error("Texture header GUID disagrees with its asset record");
    Plan result;
    result.width = v.u16(h + 16);
    result.height = v.u16(h + 18);
    result.format = pixel_format(v.u16(h + 22));
    if (!result.width || !result.height)
        throw Error("Texture dimensions are zero");
    result.depth = std::max(1u, unsigned(v.u16(h + 20)));
    result.volume = result.depth > 1;
    const auto resourceFlags = v.u8(h + 31);
    if (resourceFlags & ~2u)
        throw Error("Unknown texture resource flags");
    result.cube = (resourceFlags & 2) != 0;
    if (result.volume && result.cube)
        throw Error("Texture cannot be both cube and volume");
    if (result.volume && result.format.block)
        throw Error("Block-compressed volume textures have no supported DX11 resource profile");
    result.slices = std::max(1u, unsigned(v.u8(h + 30)));
    if (result.cube && (result.width != result.height || result.slices % 6))
        throw Error("Cubemap requires square faces and a multiple of six physical slices");
    if (result.volume && result.slices != 1)
        throw Error("Volume texture arrays are unsupported");
    const unsigned permanent = v.u8(h + 33), regular = v.u8(h + 34), optional = v.u8(h + 29);
    result.mips = permanent + regular + optional;
    unsigned maximum = 1;
    for (auto n = std::max({result.width, result.height, result.depth}); n > 1; n >>= 1)
        ++maximum;
    if (!result.mips || result.mips > maximum)
        throw Error("Texture mip count is invalid for its dimensions");
    U total = 0;
    for (unsigned i = 0; i < result.mips; ++i)
    {
        const U bytes = mip_bytes(std::max(1u, result.width >> i), std::max(1u, result.height >> i), result.format) *
                        std::max(1u, result.depth >> i);
        result.lengths.push_back(bytes);
        total += align16(bytes) * result.slices;
    }
    if (total != v.u32(h + 24))
        throw Error("Texture dataSize does not match the supported raw mip allocation layout");
    U residentBytes = 0, regularBytes = 0, optionalBytes = 0;
    for (unsigned i = 0; i < result.mips; ++i)
    {
        if (i < optional)
            optionalBytes += align16(result.lengths[i]) * result.slices;
        else if (i < optional + regular)
            regularBytes += align16(result.lengths[i]) * result.slices;
        else
            residentBytes += align16(result.lengths[i]) * result.slices;
    }
    if (residentBytes)
    {
        bool valid = false;
        for (const auto &page : p.segments)
            if (a.data.offset >= page.file_offset && a.data.offset - page.file_offset <= page.size &&
                residentBytes <= page.size - (a.data.offset - page.file_offset))
            {
                valid = true;
                break;
            }
        if (!valid)
            throw Error("Resident texture mip allocation exceeds its page");
        v.require(a.data.offset, residentBytes);
        result.sources.push_back({{}, {a.data.offset, residentBytes}});
    }
    if (regularBytes)
        result.sources.push_back(external(p, p.streaming_paths, a.streaming_offset, regularBytes));
    if (optionalBytes && !drop_absent_mips(result, p, a, optional))
        result.sources.push_back(external(p, p.optional_streaming_paths, a.optional_streaming_offset, optionalBytes));
    return result;
}

// Later PC profiles are decoded in their own native field positions. Streamed
// mips use large-to-small allocation order while resident mips remain reversed.
Plan plan_later(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.type != "txtr" || (a.version != 9 && a.version != 10) || a.header.size != 56)
        throw Error("TXTR9/10 requires its native 56-byte header");
    auto v = p.view();
    const U h = a.header.offset;
    v.require(h, 56);
    const bool v10 = a.version == 10;
    Plan r;
    r.direct = true;
    r.width = v.u16(h + 10);
    r.height = v.u16(h + 12);
    r.depth = std::max(1u, unsigned(v.u16(h + 14)));
    r.volume = r.depth > 1;
    r.format = pixel_format(v.u16(h + 8));
    r.slices = std::max(1u, unsigned(v.u8(h + 16)));
    const unsigned resource = v.u8(h + 17);
    if (resource & ~2u)
        throw Error("Unknown TXTR9/10 resource flags");
    r.cube = (resource & 2) != 0;
    if (v.u8(h + 18))
        throw Error("TXTR9/10 console-swizzled allocation requires its native platform adapter");
    if (v10 && v.u8(h + 28))
        throw Error("TXTR10 extra mip namespace remains unhandled by saved Alpha baseline");
    if (!r.width || !r.height || !r.depth)
        throw Error("TXTR9/10 dimensions are zero");
    if (r.volume && (r.cube || r.slices != 1 || r.format.block))
        throw Error("TXTR9/10 volume/cube/array combination is unsupported");
    if (r.cube && (r.width != r.height || r.slices % 6))
        throw Error("TXTR9/10 cube requires square multiple-of-six faces");
    const unsigned permanent = v.u8(h + 24), regular = v.u8(h + 25), optional = v.u8(h + 26),
                   streamed = regular + optional;
    r.mips = permanent + streamed;
    unsigned maximum = 1;
    for (auto n = std::max({r.width, r.height, r.depth}); n > 1; n >>= 1)
        ++maximum;
    if (!r.mips || r.mips > maximum)
        throw Error("TXTR9/10 mip count exceeds native dimension chain");
    if (streamed > 7)
        throw Error("TXTR9/10 streamed mip count exceeds packed seven-entry compression table");
    if (streamed && r.slices != 1)
        throw Error("TXTR9/10 streamed texture arrays are not supported by Alpha's packed mip contract");
    const unsigned packed = v.u16(h + (v10 ? 30 : 28));
    if ((packed >> (2 * streamed)) != 0)
        throw Error("TXTR9/10 compression flags exist outside streamed mip table");
    std::vector<U> allocation(r.mips);
    std::vector<unsigned> codecs(r.mips);
    U raw = 0, resident = 0, regularStored = 0, optionalStored = 0;
    for (unsigned mip = 0; mip < r.mips; ++mip)
    {
        const U bytes = mip_bytes(std::max(1u, r.width >> mip), std::max(1u, r.height >> mip), r.format) *
                        std::max(1u, r.depth >> mip);
        r.lengths.push_back(bytes);
        raw += align16(bytes) * r.slices;
        unsigned codec = mip < streamed ? ((packed >> (mip * 2)) & 3) : 0;
        codecs[mip] = codec;
        if (codec == 1 || codec == 2)
            throw Error(codec == 1 ? "TXTR headerless RTech mip codec is not yet verified"
                                   : "TXTR Snowflake mip codec remains unfinished in Alpha baseline");
        if (codec == 3 && !oodle_decoder_available())
            throw Error("TXTR streamed Oodle mip requires explicit user-owned Oodle decoder");
        const U size = codec ? (U(v.u16(h + (v10 ? 32 : 30) + mip * 2)) + 1) * 4096 : align16(bytes) * r.slices;
        allocation[mip] = size;
        if (mip < optional)
            optionalStored += size;
        else if (mip < streamed)
            regularStored += size;
        else
            resident += size;
    }
    Source regularSource, optionalSource;
    if (regularStored)
        regularSource = external(p, p.streaming_paths, a.streaming_offset, regularStored);
    const unsigned absent = optionalStored ? drop_absent_mips(r, p, a, optional) : 0;
    if (optionalStored && !absent)
        optionalSource = external(p, p.optional_streaming_paths, a.optional_streaming_offset, optionalStored);
    if (resident)
    {
        bool valid = false;
        for (const auto &page : p.segments)
            if (a.data.offset >= page.file_offset && a.data.offset - page.file_offset <= page.size &&
                resident <= page.size - (a.data.offset - page.file_offset))
            {
                valid = true;
                break;
            }
        if (!valid)
            throw Error("Resident TXTR9/10 allocation exceeds owning page");
        v.require(a.data.offset, resident);
    }
    r.mip_sources.resize(allocation.size());
    U rpos = 0, opos = 0, ppos = 0;
    for (unsigned mip = 0; mip < streamed; ++mip)
    {
        auto source = mip < optional ? optionalSource : regularSource;
        auto &offset = mip < optional ? opos : rpos;
        source.range.offset += offset;
        source.range.size = allocation[mip];
        offset += allocation[mip];
        r.mip_sources[mip] = {source, codecs[mip]};
    }
    for (unsigned mip = unsigned(allocation.size()); mip > streamed;)
    {
        --mip;
        r.mip_sources[mip] = {{{}, {a.data.offset + ppos, allocation[mip]}}, 0};
        ppos += allocation[mip];
    }
    r.mip_sources.erase(r.mip_sources.begin(), r.mip_sources.begin() + absent);
    return r;
}
Plan plan(const Package &p, const Asset &a)
{
    return a.version == 8 ? plan_v8(p, a) : plan_later(p, a);
}
void put(Bytes &b, std::size_t offset, unsigned value)
{
    for (unsigned i = 0; i < 4; ++i)
        b[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
// Append one resident or STARPAK range straight from the mapped image (no
// intermediate buffer) and reject a companion that changed during the copy.
void append_source(Bytes &out, const Package &p, const Source &source, std::string_view changed)
{
    if (source.path.empty())
    {
        const auto bytes = p.view().slice(source.range.offset, source.range.size).bytes;
        out.insert(out.end(), bytes.begin(), bytes.end());
        return;
    }
    const auto before = cached_file_stat(source.path);
    // Keep the mapping alive while copying directly into the mip assembly.
    if (auto file = companion(source.path); file && file->image)
    {
        const auto bytes = View{file->image->span()}.slice(source.range.offset, source.range.size).bytes;
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    else
    {
        const auto bytes = read_range(source.path, source.range.offset, source.range.size);
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    if (cached_file_stat(source.path) != before)
        throw Error(std::string(changed));
}
}
std::string rpak_texture_blocker(const Package &p, const Asset &a)
{
    try
    {
        (void)plan(p, a);
        return {};
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
}
ExportResult export_rpak_texture(const Package &p, const Asset &a)
{
    if (a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("Texture does not belong to this package");
    const auto info = plan(p, a);
    Bytes stored;
    std::vector<U> offsets(info.mips);
    U cursor = 0, outputBytes = 148;
    for (unsigned i = info.mips; i > 0; --i)
    {
        offsets[i - 1] = cursor;
        cursor += align16(info.lengths[i - 1]) * info.slices;
        outputBytes += info.lengths[i - 1] * info.slices;
    }
    // The assembly buffer and the DDS coexist; bound them by the RAM actually available.
    if (cursor > available_physical_memory() || outputBytes > available_physical_memory() - cursor)
        throw Error("Texture export exceeds available memory");
    stored.reserve(static_cast<std::size_t>(cursor));
    if (info.direct)
    {
        for (unsigned mip = info.mips; mip > 0;)
        {
            --mip;
            const auto &entry = info.mip_sources[mip];
            const U allocation = align16(info.lengths[mip]) * info.slices;
            const auto start = stored.size();
            if (!entry.codec)
            {
                append_source(stored, p, entry.source, "TXTR9/10 STARPAK changed during export");
                if (stored.size() - start > allocation)
                    throw Error("TXTR9/10 native raw mip size exceeds allocation");
            }
            else
            {
                Bytes packed;
                append_source(packed, p, entry.source, "TXTR9/10 STARPAK changed during export");
                const auto value =
                    decode_profile_stream(packed, size_t(info.lengths[mip]), ProfileStreamCodec(entry.codec));
                stored.insert(stored.end(), value.begin(),
                              value.begin() + static_cast<std::ptrdiff_t>(std::min<U>(value.size(), allocation)));
            }
            stored.resize(start + size_t(allocation), 0);
        }
    }
    else
    {
        for (const auto &source : info.sources)
            append_source(stored, p, source, "Texture STARPAK changed during export");
    }
    if (cursor != stored.size() || outputBytes > std::numeric_limits<std::size_t>::max())
        throw Error("Texture mip assembly size mismatch");
    Bytes dds(static_cast<std::size_t>(outputBytes));
    put(dds, 0, 0x20534444);
    put(dds, 4, 124);
    put(dds, 8,
        0x1007 | (info.format.block ? 0x80000 : 8) | (info.mips > 1 ? 0x20000 : 0) | (info.volume ? 0x800000 : 0));
    put(dds, 12, info.height);
    put(dds, 16, info.width);
    put(dds, 20, static_cast<unsigned>(info.format.block ? info.lengths[0] : U(info.width) * info.format.bytes));
    if (info.volume)
        put(dds, 24, info.depth);
    put(dds, 28, info.mips);
    put(dds, 76, 32);
    put(dds, 80, 4);
    put(dds, 84, 0x30315844);
    put(dds, 108, 0x1000 | (info.mips > 1 ? 0x400008 : (info.slices > 1 || info.volume) ? 8 : 0));
    put(dds, 112, info.cube ? 0xfe00 : info.volume ? 0x200000 : 0);
    put(dds, 128, info.format.dxgi);
    put(dds, 132, info.volume ? 4 : 3);
    put(dds, 136, info.cube ? 4 : 0);
    put(dds, 140, info.cube ? info.slices / 6 : info.slices);
    cursor = 148;
    for (unsigned slice = 0; slice < info.slices; ++slice)
        for (unsigned i = 0; i < info.mips; ++i)
        {
            const auto start =
                stored.begin() + static_cast<std::ptrdiff_t>(offsets[i] + slice * align16(info.lengths[i]));
            std::copy_n(start, static_cast<std::size_t>(info.lengths[i]),
                        dds.begin() + static_cast<std::ptrdiff_t>(cursor));
            cursor += info.lengths[i];
        }
    ExportResult result;
    if (!info.absent.empty())
        result.warnings.push_back(info.absent);
    result.files.push_back({"texture/0x" + hex64(a.guid) + ".dds", std::move(dds)});
    return result;
}
namespace
{
// Where a streamed allocation of an asset lies, after the checks every reader of it makes.
Source asset_stream_source(const Package &p, const Asset &a, std::uint64_t bytes, bool optional)
{
    if (!bytes || bytes > available_physical_memory())
        throw Error("Stream preview exceeds available memory");
    return external(p, optional ? p.optional_streaming_paths : p.streaming_paths,
                    optional ? a.optional_streaming_offset : a.streaming_offset, bytes);
}
}
Bytes read_asset_stream(const Package &p, const Asset &a, std::uint64_t bytes, bool optional)
{
    const auto source = asset_stream_source(p, a, bytes, optional);
    const auto before = cached_file_stat(source.path);
    auto data = read_companion_range(source.path, source.range.offset, source.range.size);
    if (cached_file_stat(source.path) != before)
        throw Error("STARPAK changed during preview decode");
    return data;
}
void read_asset_stream_into(const Package &p, const Asset &a, std::span<std::uint8_t> out, bool optional)
{
    const auto source = asset_stream_source(p, a, out.size(), optional);
    if (source.range.size != out.size())
        throw Error("Authenticated STARPAK range differs from the requested allocation: " + path_text(source.path));
    const auto before = cached_file_stat(source.path);
    read_companion_range_into(source.path, source.range.offset, out);
    if (cached_file_stat(source.path) != before)
        throw Error("STARPAK changed during preview decode");
}

}
