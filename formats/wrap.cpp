#include "foundation/map_vpk_source.hpp"
#include "formats/wrap.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/rpak_codec.hpp"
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
namespace
{
constexpr std::uint32_t wrap_head_size = 16, wrap_alignment = 16;
// Page sizes and PagePtr offsets are 32-bit and unsigned in the engine: r5apex.exe 0x14043e082 and 0x14043e08b load the
// offset zero-extended and add it to a 64-bit page address. Segment sizes and file offsets are 64-bit (0x140439d1f), so
// neither a segment nor the package has a bound of its own.
constexpr U page_limit = (std::numeric_limits<std::uint32_t>::max)();
constexpr std::size_t page_count_limit = (std::numeric_limits<std::uint16_t>::max)(); // u16 at 0x4E and in each asset
constexpr std::size_t segment_limit = 20;  // the loader keeps segment offsets in an array of 20 (0x14043fb90)
constexpr U tracked_asset_limit = 0x20000; // asset records of the engine for all packages (0x14043d3c0)
constexpr U stream_alignment = 4096;       // streamed offsets keep a file index in their low 12 bits

U aligned(U value, U alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}
void put(Bytes &to, std::size_t at, U value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        to[at + i] = std::uint8_t(value >> (8 * i));
}
// The tables of a package that new assets can be appended to.
struct WrapBase
{
    struct Segment
    {
        std::uint32_t flags = 0, alignment = 0;
        U size = 0, used = 0; // used: what its pages take, with the padding between them
    };
    std::span<const std::uint8_t> bytes;
    std::vector<Segment> segments;
    std::set<U> guids;
    U pointer_count = 0, asset_count = 0, page_count = 0;
    std::size_t segment_table = 128, page_table = 128, pointers = 128, assets = 128, references = 128, pages = 128,
                tail = 128; // tail: embedded streaming data
};
WrapBase read_wrap_base(std::span<const std::uint8_t> bytes)
{
    WrapBase base;
    base.bytes = bytes;
    const View v{bytes};
    v.require(0, 128);
    if (v.u32(0) != 0x6b615052 || v.u16(4) != 8)
        throw Error("Files can only be added to an RPak version 8");
    if ((v.u16(6) & 0x8300) || v.u16(80))
        throw Error("Files can only be added to an RPak that is uncompressed and not a patch");
    if (v.u64(24) != v.u64(48) || v.u64(24) > bytes.size())
        throw Error("The RPak header does not match the file size");
    // Readers disagree on what these 2 fields place in front of the page data, and the loader skips neither.
    if (v.u32(116) || v.u32(120))
        throw Error("The RPak has extra data sections that the engine loader does not support");
    U cursor = 128;
    const auto take = [&](U count, U stride) {
        const auto at = cursor;
        v.require(at, count * stride);
        cursor += count * stride;
        return std::size_t(at);
    };
    take(U(v.u16(72)) + v.u16(74), 1);
    const U segment_count = v.u16(76);
    base.page_count = v.u16(78), base.pointer_count = v.u32(84), base.asset_count = v.u32(88);
    base.segment_table = take(segment_count, 16);
    base.page_table = take(base.page_count, 12);
    base.pointers = take(base.pointer_count, 8);
    base.assets = take(base.asset_count, 80);
    base.references = take(v.u32(92), 8);
    take(v.u32(96), 4), take(v.u32(100), 4), take(v.u32(104), 1);
    base.pages = std::size_t(cursor);
    for (U i = 0; i < segment_count; ++i)
    {
        const auto at = base.segment_table + i * 16;
        base.segments.push_back({v.u32(at), v.u32(at + 4), v.u64(at + 8), 0});
    }
    for (U i = 0; i < base.page_count; ++i)
    {
        const auto at = base.page_table + i * 12;
        const U segment = v.u32(at), alignment = v.u32(at + 4), size = v.u32(at + 8);
        if (segment >= segment_count || !alignment || (alignment & (alignment - 1)))
            throw Error("The RPak has an invalid page " + std::to_string(i));
        auto &used = base.segments[std::size_t(segment)].used;
        used = aligned(used, alignment) + size;
        take(size, 1);
    }
    for (U i = 0; i < base.asset_count; ++i)
        base.guids.insert(v.u64(base.assets + i * 80));
    base.tail = std::size_t(cursor);
    for (const auto field : {U(32), U(40)})
        if (const auto at = v.u64(field), size = v.u64(field + 24);
            (at || size) && (at < cursor || at > bytes.size() || size > bytes.size() - at))
            throw Error("The RPak has embedded streaming data outside the file");
    if (cursor != bytes.size() && !v.u64(32) && !v.u64(40))
        throw Error("The RPak has data after its last page that no table describes");
    return base;
}
}
WrapPages layout_wrap_pages(std::span<const std::uint64_t> sizes)
{
    WrapPages out;
    out.payloads.reserve(sizes.size());
    U used = 0;
    for (const auto size : sizes)
    {
        // 1 zero byte outside the declared size ends text for readers that expect it.
        if (size >= page_limit)
            throw Error("A file of " + std::to_string(size) + " bytes does not fit in 1 RPak page");
        auto at = aligned(used, wrap_alignment);
        if (out.sizes.empty() || at + size + 1 > page_limit)
        {
            out.sizes.push_back(0);
            at = 0;
        }
        out.payloads.push_back({std::uint32_t(out.sizes.size() - 1), std::uint32_t(at)});
        used = (std::min)(aligned(at + size + 1, wrap_alignment), page_limit);
        out.sizes.back() = std::uint32_t(used);
    }
    return out;
}
WrapPakLayout write_wrap_pak(std::span<const std::uint8_t> base_bytes, std::span<const WrapStream> streams,
                             std::uint64_t created, const std::function<void(std::span<const std::uint8_t>)> &sink)
{
    Bytes empty;
    if (base_bytes.empty())
    {
        empty.resize(128, 0);
        put(empty, 0, 0x6b615052, 4), put(empty, 4, 8, 2);
        put(empty, 24, empty.size(), 8), put(empty, 48, empty.size(), 8);
        base_bytes = empty;
    }
    auto base = read_wrap_base(base_bytes);
    if (streams.empty())
        throw Error("WRAP package needs at least 1 file");
    const U asset_count = base.asset_count + streams.size();
    if (asset_count > tracked_asset_limit)
        throw Error("The RPak would have " + std::to_string(asset_count) + " assets; the engine tracks at most " +
                    std::to_string(tracked_asset_limit));
    std::vector<U> sizes;
    sizes.reserve(streams.size());
    for (const auto &stream : streams)
    {
        if (stream.size >= page_limit)
            throw Error("File is too large for 1 RPak page: " + stream.path);
        sizes.push_back(stream.size);
    }
    const auto data = layout_wrap_pages(sizes);
    // The headers go in 1 page: the asset limit keeps it far below the page limit.
    const U head_page = base.page_count + data.sizes.size(), page_count = head_page + 1;
    if (page_count > page_count_limit)
        throw Error("The RPak would have " + std::to_string(page_count) + " pages; its format holds at most " +
                    std::to_string(page_count_limit));

    Bytes heads(streams.size() * wrap_head_size, 0), pointers(streams.size() * 8, 0), assets(streams.size() * 80, 0);
    for (std::size_t i = 0; i < streams.size(); ++i)
    {
        const auto guid = string_to_guid(portable(streams[i].path));
        if (!base.guids.insert(guid).second)
            throw Error("WRAP path is used twice or already in the package: " + streams[i].path);
        const auto head = i * wrap_head_size, pointer = i * 8, row = i * 80;
        put(heads, head, streams[i].size, 4);
        put(heads, head + 8, base.page_count + data.payloads[i].page, 4);
        put(heads, head + 12, data.payloads[i].offset, 4);
        put(pointers, pointer, head_page, 4), put(pointers, pointer + 4, head + 8, 4);
        put(assets, row, guid, 8);
        put(assets, row + 16, head_page, 4), put(assets, row + 20, head, 4);
        put(assets, row + 24, UINT32_MAX, 4);
        put(assets, row + 32, UINT64_MAX, 8), put(assets, row + 40, UINT64_MAX, 8);
        put(assets, row + 48, page_count, 2), put(assets, row + 50, 1, 2);
        put(assets, row + 68, wrap_head_size, 4), put(assets, row + 72, 1, 4);
        std::copy_n("wrap", 4, assets.begin() + std::ptrdiff_t(row + 76));
    }

    // Same segment and page shape as the game's own 16-byte header assets (rson in common_early.rpak). A header segment
    // (flags 0) holds headers only: the engine copies them out 1 by 1.
    const auto segment = [&](std::uint32_t flags) {
        const auto found = std::find_if(base.segments.begin(), base.segments.end(),
                                        [&](const WrapBase::Segment &s) { return s.flags == flags; });
        if (found != base.segments.end())
        {
            found->alignment = (std::max)(found->alignment, wrap_alignment); // at least that of its pages
            return std::size_t(found - base.segments.begin());
        }
        if (base.segments.size() >= segment_limit)
            throw Error("The RPak already has " + std::to_string(base.segments.size()) +
                        " memory segments and none fits the new files; the engine loads at most " +
                        std::to_string(segment_limit));
        base.segments.push_back({flags, wrap_alignment, 0, 0});
        return base.segments.size() - 1;
    };
    const auto head_segment = segment(0), data_segment = segment(1);
    Bytes pages;
    const auto add_page = [&](std::size_t index, U size) {
        auto &to = base.segments[index];
        to.used = aligned(to.used, wrap_alignment) + size;
        to.size = (std::max)(to.size, to.used);
        const auto at = pages.size();
        pages.resize(at + 12);
        put(pages, at, index, 4), put(pages, at + 4, wrap_alignment, 4), put(pages, at + 8, size, 4);
    };
    for (const auto size : data.sizes)
        add_page(data_segment, size);
    add_page(head_segment, heads.size());
    Bytes segments(base.segments.size() * 16);
    for (std::size_t i = 0; i < base.segments.size(); ++i)
    {
        const auto &from = base.segments[i];
        put(segments, i * 16, from.flags, 4), put(segments, i * 16 + 4, from.alignment, 4);
        put(segments, i * 16 + 8, from.size, 8);
    }

    U growth = segments.size() - (base.page_table - base.segment_table) + pages.size() + pointers.size() +
               assets.size() + heads.size();
    for (const auto size : data.sizes)
        growth += size;
    // Embedded streaming data moves by whole blocks, so the offsets of its entries stay aligned in the file.
    const U gap = base.tail == base_bytes.size() ? 0 : aligned(growth, stream_alignment) - growth;
    growth += gap;
    const View old{base_bytes};
    Bytes header(base_bytes.begin(), base_bytes.begin() + 128);
    put(header, 8, created, 8);
    put(header, 24, old.u64(24) + growth, 8), put(header, 48, old.u64(48) + growth, 8);
    for (const auto field : {std::size_t(32), std::size_t(40)})
        if (const auto at = old.u64(field))
            put(header, field, at + growth, 8);
    put(header, 76, base.segments.size(), 2), put(header, 78, page_count, 2);
    put(header, 84, base.pointer_count + streams.size(), 4), put(header, 88, asset_count, 4);

    WrapPakLayout layout{0, streams.size(), std::size_t(page_count)};
    const auto give = [&](std::span<const std::uint8_t> part) {
        if (part.empty())
            return;
        sink(part);
        layout.bytes += part.size();
    };
    const auto keep = [&](std::size_t begin, std::size_t end) { give(base_bytes.subspan(begin, end - begin)); };
    const auto zeros = [&](U count) { give(Bytes(std::size_t(count), 0)); };
    give(header);
    keep(128, base.segment_table), give(segments);
    keep(base.page_table, base.pointers), give(pages);
    keep(base.pointers, base.assets), give(pointers);
    keep(base.assets, base.references), give(assets);
    keep(base.references, base.tail);
    for (std::size_t i = 0; i < streams.size(); ++i)
    {
        const auto &stream = streams[i];
        U got = 0;
        stream.read([&](std::span<const std::uint8_t> part) {
            if (part.size() > stream.size - got)
                throw Error("File is larger than its declared " + std::to_string(stream.size) +
                            " bytes: " + stream.path);
            got += part.size();
            give(part);
        });
        if (got != stream.size)
            throw Error("File ended after " + std::to_string(got) + " of its declared " + std::to_string(stream.size) +
                        " bytes: " + stream.path);
        const auto place = data.payloads[i];
        const bool last = i + 1 == streams.size() || data.payloads[i + 1].page != place.page;
        zeros((last ? data.sizes[place.page] : data.payloads[i + 1].offset) - place.offset - stream.size);
    }
    give(heads);
    zeros(gap);
    keep(base.tail, base_bytes.size());
    return layout;
}
Bytes write_wrap_pak(std::span<const WrapSource> sources, std::uint64_t created)
{
    std::vector<WrapStream> streams;
    streams.reserve(sources.size());
    for (const auto &source : sources)
        streams.push_back({source.path, source.data.size(), [&source](const auto &give) { give(source.data); }});
    Bytes out;
    write_wrap_pak({}, streams, created,
                   [&](std::span<const std::uint8_t> part) { out.insert(out.end(), part.begin(), part.end()); });
    return out;
}
Bytes empty_pak(std::uint64_t created)
{
    Bytes pak(128);
    const auto put = [&](std::size_t at, std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            pak[at + i] = std::uint8_t(value >> (8 * i));
    };
    put(0, 0x6b615052, 4);
    put(4, 8, 2);
    put(8, created, 8);
    put(24, pak.size(), 8);
    put(48, pak.size(), 8);
    return pak;
}
Bytes wrap_pak_base(const fs::path &pak)
{
    try
    {
        const auto head = read_range(pak, 0, std::min<U>(128, fs::file_size(pak)));
        const View h{head};
        h.require(0, 128);
        if (h.u32(0) != 0x6b615052 || h.u16(4) != 8)
            throw Error("it is not an RPak version 8");
        Bytes image;
        if (h.u16(80))
            image = reconstruct_rpak_chain(pak).image;
        else if (const auto flags = h.u16(6); flags & 0x8300)
        {
            image = decode_rpak_storage(file_view(pak)->span());
            put(image, 6, flags & ~0x8300U, 2);
            put(image, 24, image.size(), 8);
        }
        else
            image = read_file(pak);
        (void)read_wrap_base(image);
        return image;
    }
    catch (const std::exception &e)
    {
        throw Error("Files cannot be added to " + path_text(pak) + ": " + e.what());
    }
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
