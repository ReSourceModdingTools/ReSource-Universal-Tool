// SPDX-License-Identifier: MIT
#include "formats/rpak_chain.hpp"
#include "foundation/demand_image.hpp"
#include "foundation/job_log.hpp"
#include "formats/parallel_open.hpp"
#include "formats/scratch.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/publish_rename.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/rpak_legacy.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <deque>
#include <format>
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>
// Patch format research credit to r-ex / RSX contributors.
// https://github.com/r-ex/rsx/blob/main/LICENSE
// Local bounded raw-page adapter; never compacts headers or relocates pointers.

namespace rsr::chain_decode
{
inline void Require(bool good, const char *message)
{
    if (!good)
        throw std::runtime_error(message);
}
struct Result
{
    struct Copy
    {
        size_t output = 0, source = 0, count = 0;
    };
    std::vector<Copy> copies; // output taken from the source as it is
    size_t sourceConsumed = 0, replacementConsumed = 0, commandBitsConsumed = 0, tableBytesConsumed = 0, operations = 0;
};
namespace Detail
{
struct Code
{
    uint8_t symbol = 0, bits = 0;
};
struct Table
{
    std::array<Code, 256> values{};
    size_t consumed = 0;
};
inline uint32_t ReverseByte(uint32_t value)
{
    uint32_t result = 0;
    for (unsigned int i = 0; i < 8; ++i)
    {
        result = (result << 1) | (value & 1);
        value >>= 1;
    }
    return result;
}
inline Table ReadTable(std::span<const uint8_t> input, unsigned int depth)
{
    Require(depth == 6 || depth == 8, "Unsupported patch lookup-table depth");
    Table table;
    std::array<bool, 256> assigned{};
    const size_t count = size_t(1) << depth;
    size_t remaining = count;
    uint32_t canonical = 0;
    unsigned int previousLength = 0;
    while (remaining)
    {
        Require(table.consumed < input.size() && table.consumed < 256, "Truncated or excessive patch lookup table");
        const uint8_t descriptor = input[table.consumed++];
        const unsigned int length = (descriptor & 7u) + 1u;
        Require(length <= depth, "Patch code exceeds lookup-table bit depth");
        if (previousLength)
        {
            Require(length >= previousLength, "Patch code lengths are not canonical");
            canonical = (canonical + 1u) << (length - previousLength);
        }
        Require(canonical < (1u << length), "Oversubscribed patch lookup table");
        const uint32_t first = ReverseByte(canonical << (8u - length));
        for (size_t index = first; index < count; index += size_t(1) << length)
        {
            Require(!assigned[index], "Overlapping patch lookup-table codes");
            assigned[index] = true;
            table.values[index] = {uint8_t(descriptor >> 3), uint8_t(length)};
            --remaining;
        }
        previousLength = length;
    }
    return table;
}
struct Bits
{
    std::span<const uint8_t> input;
    size_t position = 24, limit = 0;
    uint64_t Peek(unsigned int count) const
    {
        Require(count <= 32, "Excessive patch bit request");
        // One little-endian load covers 32 bits at any bit offset; bytes past the end read as zero.
        const size_t at = position / 8;
        uint64_t word = 0;
        if (at < input.size())
            std::memcpy(&word, input.data() + at, std::min<size_t>(sizeof word, input.size() - at));
        return (word >> (position & 7)) & ((uint64_t{1} << count) - 1);
    }
    void Consume(unsigned int count)
    {
        Require(position <= limit && size_t(count) <= limit - position, "Patch command overlaps replacement data");
        position += count;
    }
    uint64_t Read(unsigned int count)
    {
        const auto value = Peek(count);
        Consume(count);
        return value;
    }
};
}

// sourceConcat begins at the top file's first contained page. Its remaining bytes
// include the bodies (metadata included, version-specific headers excluded) of referenced
// chain files in the exact order recorded by the top package.
// Collects what goes where and copies it on every core: each byte of the output is written once, straight from the file
// that has it. With pieces given nothing is copied; they get what would be, in order.
class Output
{
    using Piece = rsr::DemandPiece;
    static constexpr size_t part = size_t(4) << 20, held_pieces = size_t(1) << 18;
    std::span<uint8_t> out_;
    size_t lead_, size_;
    std::vector<Piece> pieces_, *given_;

  public:
    Output(std::span<uint8_t> out, size_t size, size_t lead, std::vector<Piece> *pieces)
        : out_(out), lead_(lead), size_(size), given_(pieces)
    {
    }
    // at counts from the first page that the commands write; the pages before it follow at the end.
    void add(size_t at, std::span<const uint8_t> bytes)
    {
        const size_t behind = size_ - lead_;
        while (!bytes.empty())
        {
            const size_t count = std::min({bytes.size(), part, at < behind ? behind - at : SIZE_MAX});
            const size_t place = at < behind ? at + lead_ : at - behind;
            if (!pieces_.empty() && pieces_.back().at + pieces_.back().count == place &&
                pieces_.back().from + pieces_.back().count == bytes.data() && pieces_.back().count + count <= part)
                pieces_.back().count += count;
            else
                pieces_.push_back({place, bytes.data(), count});
            at += count;
            bytes = bytes.subspan(count);
        }
        if (pieces_.size() >= held_pieces && !given_)
            write();
    }
    void write()
    {
        if (given_)
        {
            std::ranges::sort(pieces_, {}, &Piece::at);
            *given_ = std::move(pieces_);
            return;
        }
        std::vector<size_t> cuts{0};
        size_t bytes = 0;
        for (size_t i = 0; i < pieces_.size(); ++i)
            if ((bytes += pieces_[i].count) >= part)
                cuts.push_back(i + 1), bytes = 0;
        if (cuts.back() != pieces_.size())
            cuts.push_back(pieces_.size());
        rsr::parallel_for_budgeted(cuts.size() - 1, {}, UINT64_MAX, [&](size_t job) {
            for (size_t i = cuts[job]; i < cuts[job + 1]; ++i)
                memcpy(out_.data() + pieces_[i].at, pieces_[i].from, pieces_[i].count);
        });
        pieces_.clear();
    }
};
// sources: the files one after the other. output: every page, in the order of the table. pieces: instead of output, what
// each part of it is a copy of.
inline Result Decode(std::span<const uint8_t> patchStream, std::span<const std::span<const uint8_t>> sources,
                     size_t initialCopyCount, std::span<const uint32_t> pageSizes, size_t firstPageIdx,
                     std::span<uint8_t> output, std::vector<rsr::DemandPiece> *pieces = nullptr)
{
    Require(!pageSizes.empty() && pageSizes.size() <= std::numeric_limits<uint16_t>::max() &&
                firstPageIdx < pageSizes.size(),
            "Invalid flattened page order");
    size_t total = 0;
    for (auto size : pageSizes)
    {
        Require(size <= std::numeric_limits<size_t>::max() - total, "Flattened page sizes overflow");
        total += size;
    }
    Require(pieces || output.size() == total, "Flattened pages have another size than their table says");
    size_t source_size = 0;
    for (const auto &file : sources)
    {
        Require(file.size() <= std::numeric_limits<size_t>::max() - source_size, "Patch source sizes overflow");
        source_size += file.size();
    }
    Require(initialCopyCount <= total && initialCopyCount <= source_size,
            "Contained patch pages exceed source/output");
    const auto commands = Detail::ReadTable(patchStream, 6);
    const auto lengths = Detail::ReadTable(patchStream.subspan(commands.consumed), 8);
    const size_t tableBytes = commands.consumed + lengths.consumed;
    const auto encoded = patchStream.subspan(tableBytes);
    Require(encoded.size() >= 8, "Truncated patch bitstream header");
    const size_t literalOffset = size_t(encoded[0]) | (size_t(encoded[1]) << 8) | (size_t(encoded[2]) << 16);
    Require(literalOffset >= 3 && literalOffset <= encoded.size(), "Invalid patch replacement-data offset");
    Detail::Bits bits{encoded, 24, literalOffset * 8};
    const auto literals = encoded.subspan(literalOffset);
    Result result;
    result.tableBytesConsumed = tableBytes;
    size_t written = 0, source = 0, replacement = 0;
    Output place(output, total, std::accumulate(pageSizes.begin(), pageSizes.begin() + firstPageIdx, size_t(0)), pieces);
    auto append = [&](std::span<const uint8_t> bytes) {
        Require(bytes.size() <= total - written, "Patch operation exceeds final raw-page extent");
        place.add(written, bytes);
        written += bytes.size();
    };
    size_t file = 0, file_begin = 0; // the commands only go forward through the sources
    auto copy = [&](size_t from, size_t count) {
        if (!count)
            return;
        if (!result.copies.empty() && result.copies.back().output + result.copies.back().count == written &&
            result.copies.back().source + result.copies.back().count == from)
            result.copies.back().count += count;
        else
            result.copies.push_back({written, from, count});
        while (count)
        {
            while (from - file_begin >= sources[file].size())
                file_begin += sources[file++].size();
            const auto bytes = sources[file].subspan(from - file_begin);
            const auto here = std::min(count, bytes.size());
            append(bytes.first(here));
            from += here;
            count -= here;
        }
    };
    copy(0, initialCopyCount);
    source = initialCopyCount;
    while (written < total)
    {
        // Every command consumes at least one bit before replacement data, so the loop is bounded.
        ++result.operations;
        const auto command = commands.values[size_t(bits.Peek(6))];
        Require(command.bits && command.symbol <= 6, "Invalid patch command");
        bits.Consume(command.bits);
        uint64_t length = 0;
        if (command.symbol <= 3)
        {
            const auto code = lengths.values[size_t(bits.Peek(8))];
            Require(code.bits && code.symbol <= 31, "Invalid patch operand code");
            bits.Consume(code.bits);
            length = (uint64_t(1) << code.symbol) + bits.Read(code.symbol);
        }
        else
            length = command.symbol == 4 ? 3 : command.symbol == 5 ? 7 : 6;
        const size_t count = static_cast<size_t>(length);
        const size_t prefix = command.symbol == 6 ? 2 : command.symbol >= 4 ? 1 : 0;
        const size_t sourceNeeded = command.symbol == 2 ? 0 : count + prefix;
        const size_t literalNeeded = command.symbol == 2 || command.symbol == 3 ? count : prefix;
        Require(source <= source_size && sourceNeeded <= source_size - source,
                "Patch source is truncated");
        Require(replacement <= literals.size() && literalNeeded <= literals.size() - replacement,
                "Patch replacement data is truncated");
        if (command.symbol == 1)
        {
            source += count;
            continue;
        }
        const size_t outputNeeded = count + prefix;
        Require(outputNeeded <= total - written, "Patch command has unfinished output beyond final pages");
        if (command.symbol == 0)
            copy(source, count);
        else if (command.symbol == 2 || command.symbol == 3)
            append(literals.subspan(replacement, count));
        else
        {
            append(literals.subspan(replacement, prefix));
            copy(source + prefix, count);
        }
        source += sourceNeeded;
        replacement += literalNeeded;
    }
    place.write();
    result.sourceConsumed = source;
    result.replacementConsumed = replacement;
    result.commandBitsConsumed = bits.position;
    return result;
}
}

namespace rsr::chain_detail
{

#pragma pack(push, 1)
struct PagePtr_t
{
    int32_t index = 0, offset = 0;
};
struct PakSegmentHdr_t
{
    uint32_t flags = 0, align = 0;
    int64_t size = 0;
};
struct PakPageHdr_t
{
    int32_t segment = 0, align = 0;
    uint32_t size = 0;
};
struct PakHdr_v8_t
{
    uint32_t magic;
    uint16_t version, flags;
    uint64_t createdTime, checksum;
    int64_t cmpSize;
    uint8_t gap_20[16];
    int64_t dcmpSize;
    uint8_t gap_38[16];
    int16_t streamingFilesBufSize, optStreamingFilesBufSize;
    uint16_t numSegments, numPages, patchCount, padding52;
    int32_t numPointers, numAssets, numGuidRefs, numDependencies, numExternalAssetRefs, externalAssetRefsSize;
    uint32_t unknown6c, unknown70, unkDataSize_74, unkDataSize_78, unknown7c;
};
struct PakAsset_v8_t
{
    uint64_t guid, unknown8;
    PagePtr_t headPagePtr, dataPagePtr;
    int64_t starpakOffset, optStarpakOffset;
    uint16_t pageEnd, remainingDependencyCount;
    uint32_t dependentsIndex, dependenciesIndex;
    int32_t dependentsCount;
    uint16_t dependenciesCount, unknown42;
    uint32_t headerStructSize, version, type;
};
#pragma pack(pop)
static_assert(sizeof(PagePtr_t) == 8 && sizeof(PakHdr_v8_t) == 128 && sizeof(PakAsset_v8_t) == 80);
static_assert(sizeof(PakSegmentHdr_t) == 16 && sizeof(PakPageHdr_t) == 12);
static_assert(offsetof(PakHdr_v8_t, cmpSize) == 24 && offsetof(PakHdr_v8_t, dcmpSize) == 48 &&
              offsetof(PakHdr_v8_t, numPointers) == 84);
static_assert(offsetof(PakAsset_v8_t, remainingDependencyCount) == 50 && offsetof(PakAsset_v8_t, type) == 76);
constexpr uint16_t PAK_HEADER_FLAGS_COMPRESSED = 0x8F00;

struct PakPatchDataHdr_t
{
    int32_t patchDataStreamSize, patchPageCount;
};
struct PakPatchFileHdr_t
{
    int64_t cmpSize, dcmpSize;
};
using Bytes = std::vector<uint8_t>;
// Overflow guard for size arithmetic only; allocations are bounded by available RAM.
inline constexpr size_t Limit = std::numeric_limits<size_t>::max();
inline void Need(bool ok, std::string_view why)
{
    if (!ok)
        throw Error(std::string(why));
}
inline bool Fits(size_t at, size_t n, size_t length)
{
    return at <= length && n <= length - at;
}
template <class T> inline T Get(std::span<const uint8_t> bytes, size_t at)
{
    Need(Fits(at, sizeof(T), bytes.size()), "Truncated flattening metadata");
    T value;
    memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}
template <class T> inline void Put(Bytes &bytes, size_t at, const T &value)
{
    Need(Fits(at, sizeof(T), bytes.size()), "Flattening write exceeds image");
    memcpy(bytes.data() + at, &value, sizeof(value));
}
// Walks a null-separated STARPAK path table: add(stored path, file name) for each entry.
template <class Add> void ForEachStreamPath(std::span<const uint8_t> image, size_t begin, size_t bytes, Add &&add)
{
    const auto end = begin + bytes;
    while (begin < end)
    {
        if (!image[begin])
        {
            Need(std::all_of(image.begin() + begin, image.begin() + end, [](uint8_t c) { return c == 0; }),
                 "Invalid stream path padding");
            break;
        }
        const auto *zero = static_cast<const uint8_t *>(std::memchr(image.data() + begin, 0, end - begin));
        Need(zero, "Unterminated stream path");
        const std::string name(reinterpret_cast<const char *>(image.data() + begin),
                               size_t(zero - (image.data() + begin)));
        auto normalized = name;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        const auto filename = path_utf8(normalized).filename();
        Need(!filename.empty() && filename != "." && filename != "..", "Invalid stream filename");
        add(name, filename);
        begin = size_t(zero - image.data()) + 1;
    }
}
inline Bytes Read(const std::filesystem::path &path)
{
    const auto n = std::filesystem::file_size(path);
    Need(n <= available_physical_memory(), "RPAK exceeds available memory: " + path.string());
    Bytes bytes(static_cast<size_t>(n));
    std::ifstream file(path, std::ios::binary);
    Need(bool(file), "Cannot open chain file: " + path.string());
    if (n)
        file.read(reinterpret_cast<char *>(bytes.data()), n);
    Need(bool(file), "Incomplete chain read");
    return bytes;
}
// Normalize only header declarations here. Patch command input remains in the
// original version-specific byte layout until all raw pages are reconstructed.
PakHdr_v8_t ReadHeader(std::span<const uint8_t> bytes)
{
    const auto version = Get<uint16_t>(bytes, 4);
    if (version == 8)
        return Get<PakHdr_v8_t>(bytes, 0);
    Need(version == 7 && bytes.size() >= 88, "Patch chain requires RPAK version 7 or 8");
    PakHdr_v8_t h{};
    memcpy(&h, bytes.data(), 32);
    h.dcmpSize = Get<int64_t>(bytes, 40);
    Need(!Get<uint64_t>(bytes, 32) && !Get<uint64_t>(bytes, 48), "Auxiliary legacy chain storage is unsupported");
    h.streamingFilesBufSize = Get<int16_t>(bytes, 56);
    h.numSegments = Get<uint16_t>(bytes, 58);
    h.numPages = Get<uint16_t>(bytes, 60);
    h.patchCount = Get<uint16_t>(bytes, 62);
    h.numPointers = Get<int32_t>(bytes, 64);
    h.numAssets = Get<int32_t>(bytes, 68);
    h.numGuidRefs = Get<int32_t>(bytes, 72);
    h.numDependencies = Get<int32_t>(bytes, 76);
    h.numExternalAssetRefs = Get<int32_t>(bytes, 80);
    h.externalAssetRefsSize = Get<int32_t>(bytes, 84);
    return h;
}
PakAsset_v8_t ReadAsset(std::span<const uint8_t> bytes, size_t at, size_t stride)
{
    if (stride == 80)
        return Get<PakAsset_v8_t>(bytes, at);
    Need(stride == 72 && Fits(at, 72, bytes.size()), "Invalid legacy chain asset record");
    PakAsset_v8_t a{};
    memcpy(&a, bytes.data() + at, 40);
    a.optStarpakOffset = -1;
    memcpy(reinterpret_cast<uint8_t *>(&a) + 48, bytes.data() + at + 40, 32);
    Need(Get<uint32_t>(bytes, at + 56) <= 65535, "Legacy dependency count exceeds normalized representation");
    return a;
}
struct ChainView
{
    PakHdr_v8_t header;
    size_t headerSize = 128, assetStride = 80, patchEnd = 128, segments = 0, pages = 0, pointers = 0, assets = 0,
           metadataEnd = 0, patchBytes = 0, first = 0;
    std::vector<uint32_t> sizes;
    std::vector<PakPageHdr_t> pageHeaders;
    std::vector<PakSegmentHdr_t> segmentHeaders;
    explicit ChainView(std::span<const uint8_t> bytes) : header(ReadHeader(bytes))
    {
        headerSize = header.version == 7 ? 88 : 128;
        assetStride = header.version == 7 ? 72 : 80;
        patchEnd = headerSize;
        Need(header.patchCount <= 256, "Unsupported chain length");
        Need(header.streamingFilesBufSize >= 0 && header.optStreamingFilesBufSize >= 0 && header.numSegments > 0 &&
                 header.numSegments <= 20 && header.numPages > 0,
             "Invalid chain container counts");
        Need(header.numPointers >= 0 && header.numAssets >= 0 && header.numGuidRefs >= 0 &&
                 header.numDependencies >= 0 && header.numExternalAssetRefs >= 0 && header.externalAssetRefsSize >= 0,
             "Invalid chain metadata counts");
        Need(!header.unkDataSize_74 && !header.unkDataSize_78 && !Get<uint64_t>(bytes, 32) &&
                 (header.version == 7 || !Get<uint64_t>(bytes, 56)),
             "Auxiliary sections or embedded STARPAKs cannot be flattened yet");
        size_t cursor = headerSize;
        auto take = [&](size_t count, size_t stride) {
            Need(count <= (bytes.size() - std::min(cursor, bytes.size())) / stride &&
                     Fits(cursor, count * stride, bytes.size()),
                 "Chain metadata exceeds file");
            const auto at = cursor;
            cursor += count * stride;
            return at;
        };
        if (header.patchCount)
        {
            const auto ph = Get<PakPatchDataHdr_t>(bytes, take(1, 8));
            Need(ph.patchDataStreamSize > 0 && ph.patchPageCount >= 0 && ph.patchPageCount <= header.numPages,
                 "Invalid patch stream/page boundary");
            patchBytes = ph.patchDataStreamSize;
            first = ph.patchPageCount;
            take(header.patchCount, 16);
            take(header.patchCount, 2);
            patchEnd = cursor;
        }
        take(header.streamingFilesBufSize, 1);
        take(header.optStreamingFilesBufSize, 1);
        segments = take(header.numSegments, 16);
        pages = take(header.numPages, 12);
        pointers = take(header.numPointers, 8);
        assets = take(header.numAssets, assetStride);
        take(header.numGuidRefs, 8);
        take(header.numDependencies, 4);
        take(header.numExternalAssetRefs, 4);
        take(header.externalAssetRefsSize, 1);
        metadataEnd = cursor;
        Need(Fits(metadataEnd, patchBytes, bytes.size()), "Patch stream exceeds decoded package");
        size_t total = 0;
        for (size_t i = 0; i < header.numSegments; ++i)
            segmentHeaders.push_back(Get<PakSegmentHdr_t>(bytes, segments + i * 16));
        for (size_t i = 0; i < header.numPages; ++i)
        {
            auto page = Get<PakPageHdr_t>(bytes, pages + i * 12);
            Need(page.segment >= 0 && page.segment < header.numSegments && page.align > 0 &&
                     (page.align & (page.align - 1)) == 0,
                 "Invalid chain page");
            Need(page.size <= Limit - total, "Flattened page sizes overflow");
            total += page.size;
            sizes.push_back(page.size);
            pageHeaders.push_back(page);
        }
        size_t contained = 0;
        for (size_t i = first; i < sizes.size(); ++i)
            contained += sizes[i];
        Need(contained == bytes.size() - metadataEnd - patchBytes, "Declared contained pages differ from file payload");
    }
};
// 1 file of a chain, read, hashed and unpacked. Revisions of a package share the files they have in common.
struct Input
{
    std::filesystem::path path;
    std::uint64_t stored_bytes = 0;
    std::string digest;
    std::array<std::uint8_t, 128> header{};
    std::shared_ptr<const Bytes> image;
};
Input LoadInput(const std::filesystem::path &path, Bytes bytes, bool digest = !rsr::PackageListScope::active())
{
    Input file;
    file.path = path;
    if (bytes.empty())
        bytes = Read(path);
    file.stored_bytes = bytes.size();
    count_package_read(bytes.size());
    const auto hdr = ReadHeader(bytes);
    const size_t header_size = hdr.version == 7 ? 88 : 128;
    Need(hdr.magic == 0x6b615052 && (hdr.version == 7 || hdr.version == 8) &&
             (hdr.cmpSize == int64_t(bytes.size()) ||
              ((hdr.flags & 0x200) && hdr.cmpSize + header_size == bytes.size())) &&
             hdr.dcmpSize >= int64_t(header_size),
         "Invalid chain storage header");
    std::copy_n(bytes.begin(), header_size, file.header.begin());
    const bool raw = !(hdr.flags & 0x8300);
    if (raw)
        Need(hdr.cmpSize == hdr.dcmpSize, "Unsupported raw chain flags/sizes");
    // The digest of the stored bytes and their unpacking, side by side.
    parallel_for_budgeted(2, {}, 0, [&](size_t i) {
        if (i && digest)
            file.digest = sha256_hex(bytes);
        else if (!i && !raw)
            file.image = std::make_shared<const Bytes>(decode_rpak_storage(bytes));
    });
    if (raw)
        file.image = std::make_shared<const Bytes>(std::move(bytes));
    return file;
}
void ValidateImage(std::span<const uint8_t> bytes)
{
    const ChainView v(bytes);
    const auto &h = v.header;
    Need(h.magic == 0x6b615052 && h.version == 8 && !h.patchCount && !(h.flags & uint16_t(0x8300)) &&
             h.cmpSize == int64_t(bytes.size()) && h.dcmpSize == h.cmpSize,
         "Invalid normalized chain header");
    std::vector<size_t> starts;
    size_t cursor = v.metadataEnd;
    for (const auto &p : v.pageHeaders)
    {
        starts.push_back(cursor);
        Need(Fits(cursor, p.size, bytes.size()), "Normalized page exceeds image");
        cursor += p.size;
        const auto &segment = v.segmentHeaders[p.segment];
        Need(segment.align && (segment.align & (segment.align - 1)) == 0 && segment.size >= 0 &&
                 uint64_t(segment.size) <= Limit,
             "Invalid chain segment allocation");
    }
    const auto resolve = [&](PagePtr_t p, size_t n) {
        Need(p.index >= 0 && size_t(p.index) < starts.size() && p.offset >= 0 && Fits(p.offset, n, v.sizes[p.index]),
             "Normalized PagePtr is out of bounds");
        return starts[p.index] + size_t(p.offset);
    };
    std::vector<std::pair<int32_t, int32_t>> locations;
    locations.reserve(size_t(h.numPointers));
    for (int32_t i = 0; i < h.numPointers; ++i)
    {
        const auto p = Get<PagePtr_t>(bytes, v.pointers + size_t(i) * 8);
        locations.emplace_back(p.index, p.offset);
    }
    if (!std::ranges::is_sorted(locations)) // packers write them in order
        std::ranges::sort(locations);
    const rsr::ImageReader image(bytes); // the pointers are all over it
    Need(std::ranges::adjacent_find(locations) == locations.end(), "Duplicate normalized relocation location");
    for (int32_t i = 0; i < h.numPointers; ++i)
    {
        const auto p = Get<PagePtr_t>(bytes, v.pointers + size_t(i) * 8);
        const auto at = resolve(p, 8);
        PagePtr_t target;
        image.copy(at, &target, sizeof target);
        if (target.index == -1 && target.offset == 0)
            continue;
        (void)resolve(target, 1);
    }
    const size_t guids = v.assets + size_t(h.numAssets) * 80, dependents = guids + size_t(h.numGuidRefs) * 8;
    std::set<uint64_t> identities;
    for (int32_t i = 0; i < h.numGuidRefs; ++i)
        (void)resolve(Get<PagePtr_t>(bytes, guids + size_t(i) * 8), 8);
    for (int32_t i = 0; i < h.numDependencies; ++i)
    {
        const auto index = Get<int32_t>(bytes, dependents + size_t(i) * 4);
        Need(index >= 0 && index < h.numAssets, "Normalized dependent asset is out of bounds");
    }
    for (int32_t i = 0; i < h.numAssets; ++i)
    {
        const auto a = Get<PakAsset_v8_t>(bytes, v.assets + size_t(i) * 80);
        Need(identities.insert(a.guid).second, "Duplicate normalized asset GUID");
        (void)resolve(a.headPagePtr, a.headerStructSize);
        if (a.dataPagePtr.index != -1 && a.dataPagePtr.offset != -1)
            (void)resolve(a.dataPagePtr, 1);
        Need(a.pageEnd <= h.numPages && a.dependentsCount >= 0 &&
                 Fits(a.dependentsIndex, a.dependentsCount, h.numDependencies) &&
                 Fits(a.dependenciesIndex, a.dependenciesCount, h.numGuidRefs),
             "Normalized asset metadata exceeds package tables");
    }
}
}
namespace rsr
{
namespace
{
thread_local ChainDecodeCache *active_cache = nullptr;
thread_local bool list_only = false;
thread_local const PackageWantScope::Wanted *want_only = nullptr;
}
PackageWantScope::PackageWantScope(const Wanted *wanted) : previous(std::exchange(want_only, wanted))
{
}
PackageWantScope::~PackageWantScope()
{
    want_only = previous;
}
const PackageWantScope::Wanted *PackageWantScope::active()
{
    return want_only;
}
PackageListScope::PackageListScope(bool only) : previous(std::exchange(list_only, only))
{
}
PackageListScope::~PackageListScope()
{
    list_only = previous;
}
bool PackageListScope::active()
{
    return list_only;
}
ChainDecodeScope::ChainDecodeScope(ChainDecodeCache &cache) : previous(active_cache)
{
    active_cache = &cache;
}
ChainDecodeScope::~ChainDecodeScope()
{
    active_cache = previous;
}
std::wstring package_family_name(const fs::path &path, unsigned long *patch)
{
    auto name = path.stem().wstring();
    unsigned long number = 0;
    if (const auto open = name.rfind(L'('); open != std::wstring::npos && open && name.ends_with(L')'))
        if (const auto digits = name.substr(open + 1, name.size() - open - 2);
            !digits.empty() && std::ranges::all_of(digits, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        {
            number = std::wcstoul(digits.c_str(), nullptr, 10);
            name.resize(open);
        }
    if (patch)
        *patch = number;
    std::ranges::transform(name, name.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return name;
}
namespace
{
std::wstring family_folder(const fs::path &package)
{
    load_trace("rpak: folder of a family resolved");
    auto folder = (fs::weakly_canonical(package.parent_path()) / L"").wstring();
    std::ranges::transform(folder, folder.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return folder;
}
}
std::wstring package_family(const fs::path &path, unsigned long *patch)
{
    return family_folder(path) + package_family_name(path, patch);
}
std::vector<std::wstring> package_families(std::span<const fs::path> packages)
{
    std::map<fs::path, std::wstring> folders;
    std::vector<std::wstring> result;
    result.reserve(packages.size());
    for (const auto &package : packages)
    {
        const auto [at, first] = folders.try_emplace(package.parent_path());
        if (first)
            at->second = family_folder(package);
        result.push_back(at->second + package_family_name(package));
    }
    return result;
}
std::vector<fs::path> newest_patches(std::span<const fs::path> packages)
{
    std::map<std::wstring, std::pair<unsigned long, std::size_t>> newest;
    const auto families = package_families(packages);
    for (std::size_t i = 0; i < packages.size(); ++i)
    {
        unsigned long patch = 0;
        (void)package_family_name(packages[i], &patch);
        const auto [at, first] = newest.try_emplace(families[i], patch, i);
        if (!first && patch > at->second.first)
            at->second = {patch, i};
    }
    std::vector<std::size_t> kept;
    for (const auto &[family, slot] : newest)
        kept.push_back(slot.second);
    std::ranges::sort(kept);
    std::vector<fs::path> result;
    for (const auto i : kept)
        result.push_back(packages[i]);
    return result;
}
struct ChainDecodeCache::Impl
{
    struct Entry
    {
        std::once_flag once;
        std::atomic_bool taken{};
        chain_detail::Input file;
        std::wstring family;
    };
    using Key = std::tuple<fs::path, std::uint64_t, fs::file_time_type>;
    std::mutex mutex;
    std::map<Key, std::shared_ptr<Entry>> entries;
    std::deque<Key> ready;
    std::uint64_t used = 0, limit = 0;
    std::map<std::wstring, std::size_t> unread;   // packages still to be read, by family
    std::map<fs::path, std::wstring> family_of; // of these packages
    std::map<std::wstring, std::size_t> members; // packages of each family, not changed after the start
    std::vector<std::size_t> order;
    static Key key(const fs::path &path)
    {
        return {path, fs::file_size(path), fs::last_write_time(path)};
    }
    std::deque<Key>::iterator drop(std::deque<Key>::iterator at)
    {
        const auto entry = entries.find(*at);
        used -= entry->second->file.image->size();
        entries.erase(entry);
        return ready.erase(at);
    }
    // The bytes, when given, were just read from this file.
    std::shared_ptr<const chain_detail::Input> load(const fs::path &path, Bytes bytes,
                                                    bool digest = !PackageListScope::active())
    {
        const auto name = key(path);
        std::shared_ptr<Entry> entry;
        {
            std::lock_guard lock(mutex);
            auto &slot = entries[name];
            if (!slot)
                slot = std::make_shared<Entry>();
            entry = slot;
        }
        // Whoever comes later only waits, so its core goes to others, the reader of this file among them.
        std::optional<map::PermitPause> waits;
        if (entry->taken.exchange(true))
            waits.emplace();
        std::call_once(entry->once, [&] {
            entry->file = chain_detail::LoadInput(path, std::move(bytes), digest);
            chain_detail::Need(key(path) == name && entry->file.stored_bytes == std::get<1>(name),
                               "A chain source changed while it was read");
            const auto listed = family_of.find(path); // written before the first reading only
            entry->family = listed != family_of.end() ? listed->second : family_of.empty() ? std::wstring() : package_family(path);
            std::lock_guard lock(mutex);
            ready.push_back(name);
            used += entry->file.image->size();
            while (used > limit)
                drop(ready.begin());
        });
        return {entry, &entry->file};
    }
};
ChainDecodeCache::ChainDecodeCache(std::uint64_t budget) : impl(std::make_shared<Impl>())
{
    impl->limit = budget;
}
ChainDecodeCache::ChainDecodeCache(std::uint64_t budget, std::span<const fs::path> packages) : ChainDecodeCache(budget)
{
    std::map<std::wstring, std::vector<std::size_t>> families;
    std::vector<const std::vector<std::size_t> *> seen; // in the order of their first package
    const auto names = package_families(packages);
    for (std::size_t i = 0; i < packages.size(); ++i)
    {
        const auto &name = names[i];
        impl->family_of.emplace(packages[i], name);
        auto &members = families[name];
        if (members.empty())
            seen.push_back(&members);
        members.push_back(i);
        ++impl->unread[name];
        ++impl->members[name];
    }
    for (const auto *members : seen)
        impl->order.insert(impl->order.end(), members->begin(), members->end());
}
const std::vector<std::size_t> &ChainDecodeCache::reading_order() const
{
    return impl->order;
}
void ChainDecodeCache::finished(const fs::path &package)
{
    const auto listed = impl->family_of.find(package);
    if (listed == impl->family_of.end())
        return;
    const auto &name = listed->second;
    std::lock_guard lock(impl->mutex);
    const auto left = impl->unread.find(name);
    if (left == impl->unread.end() || --left->second)
        return;
    impl->unread.erase(left);
    for (auto at = impl->ready.begin(); at != impl->ready.end();)
        at = impl->entries.at(*at)->family == name ? impl->drop(at) : std::next(at);
}
void ChainDecodeCache::hold_at_least(std::uint64_t bytes)
{
    std::lock_guard lock(impl->mutex);
    impl->limit = std::max(impl->limit, bytes);
}
std::shared_ptr<const Bytes> shared_package_file(const fs::path &package)
{
    if (!active_cache)
        return {};
    auto &state = active_cache->state();
    const auto listed = state.family_of.find(package);
    if (listed == state.family_of.end() || state.members.at(listed->second) < 2)
        return {};
    try
    {
        return state.load(fs::canonical(package), {})->image;
    }
    catch (const std::exception &)
    {
        return {}; // the reader of the package itself says what is wrong with it
    }
}
namespace
{
std::atomic_uint64_t read_whole{};
}
std::uint64_t package_bytes_read()
{
    return read_whole;
}
void count_package_read(std::uint64_t stored_bytes)
{
    read_whole += stored_bytes;
}
std::uint64_t ChainDecodeCache::held_bytes() const
{
    std::lock_guard lock(impl->mutex);
    return impl->used;
}
ChainDecodeCache::Impl &ChainDecodeCache::state()
{
    return *impl;
}
namespace
{
struct PackageSize
{
    std::uint64_t unpacked = 0;
    bool packed = false, patch = false;
};
PackageSize package_size(const fs::path &file)
{
    const auto bytes = read_range(file, 0, std::min<std::uint64_t>(128, fs::file_size(file)));
    const View v{bytes};
    const auto size = std::uint64_t(fs::file_size(file));
    if (v.size() < 88 || v.u32(0) != 0x6b615052 || (v.u16(4) != 7 && (v.u16(4) != 8 || v.size() < 128)))
        return {size};
    const bool legacy = v.u16(4) == 7;
    const bool packed = (v.u16(6) & 0x8300) != 0;
    return {packed ? v.u64(legacy ? 40 : 48) : size, packed || legacy, v.u16(legacy ? 62 : 80) != 0};
}
}
std::uint64_t package_family_memory(const fs::path &path)
{
    // Which files a patch names is in its packed part. Any file of the family can be one, also with a higher number, and
    // a file without a number can be a patch too.
    std::uint64_t files = 0;
    const auto family = package_family_name(path);
    std::error_code ec;
    for (fs::directory_iterator it(path.parent_path().empty() ? fs::path(".") : path.parent_path(), ec), end; !ec && it != end;
         it.increment(ec))
        if (!_wcsicmp(it->path().extension().c_str(), L".rpak") && package_family_name(it->path()) == family)
            files += package_size(it->path()).unpacked;
    return files;
}
std::uint64_t package_memory_cost(const fs::path &path)
{
    try
    {
        const auto own = package_size(path);
        if (!own.patch)
            return own.packed ? own.unpacked * 2 : own.unpacked; // the unpacked file and its normalized image
        return package_family_memory(path) * 2; // the files and the patched image
    }
    catch (const std::exception &)
    {
        return package_file_cost(path); // opening it reports what is wrong
    }
}
fs::path beside_package(const fs::path &package, const fs::path &name)
{
    // The folder as the game names it: paks/<platform>. A STARPAK is found the same way.
    fs::path inside;
    for (auto at = package.parent_path(); at.has_relative_path(); at = at.parent_path())
    {
        inside = at.filename() / inside;
        if (!_wcsicmp(at.filename().c_str(), L"paks"))
            return streaming_companion(package, path_text(inside / name));
    }
    return package.parent_path() / name;
}
fs::path stream_file(const fs::path &package, const std::string &name)
{
    const auto declared = path_utf8(name);
    return declared.has_parent_path() ? streaming_companion(package, name) : beside_package(package, declared);
}
std::vector<std::uint64_t> patch_asset_guids(const fs::path &path, const Bytes &top)
{
    using namespace chain_detail;
    std::shared_ptr<const Bytes> decoded;
    if (ReadHeader(top).flags & 0x8300)
        decoded = active_cache ? active_cache->state().load(fs::canonical(path), top)->image
                               : std::make_shared<const Bytes>(decode_rpak_storage(top));
    const auto &image = decoded ? *decoded : top;
    const ChainView view(image);
    std::vector<std::uint64_t> ids;
    ids.reserve(view.header.numAssets);
    for (int i = 0; i < view.header.numAssets; ++i)
        ids.push_back(Get<std::uint64_t>(image, view.assets + size_t(i) * view.assetStride));
    return ids;
}
Package open_patch_table(const fs::path &path, const std::string &cause)
{
    using namespace chain_detail;
    const auto source = fs::canonical(path);
    const auto file = active_cache ? *active_cache->state().load(source, {}) : LoadInput(source, {});
    const auto &image = *file.image;
    const ChainView view(image);
    Package package;
    package.path = path;
    package.format = package_format::rpak;
    package.version = view.header.version;
    package.storage = make_storage({});
    package.storage_encoding = patch_table_only;
    package.source_header.assign(file.header.begin(), file.header.begin() + view.headerSize);
    package.warnings.push_back(cause);
    package.assets.reserve(view.header.numAssets);
    for (int i = 0; i < view.header.numAssets; ++i)
    {
        const auto at = view.assets + size_t(i) * view.assetStride;
        const auto raw = ReadAsset(image, at, view.assetStride);
        Asset asset;
        asset.index = size_t(i);
        asset.guid = Get<std::uint64_t>(image, at);
        asset.name = "0x" + hex64(asset.guid);
        asset.version = std::uint8_t(raw.version);
        for (std::size_t c = 0; c < 4; ++c) // the last 4 bytes of the row, in every version
            if (const auto letter = image[at + view.assetStride - 4 + c])
                asset.type.push_back(static_cast<char>(letter));
        asset.blocker = cause;
        package.assets.push_back(std::move(asset));
    }
    return package;
}
RpakChain reconstruct_rpak_chain(const fs::path &topPath, Bytes top_bytes, bool digests)
{
    using namespace chain_detail;
    // With its bytes given the top file does not have to exist yet.
    const bool unsaved = !top_bytes.empty() && !fs::exists(topPath);
    const auto source = unsaved ? fs::weakly_canonical(topPath) : fs::canonical(topPath);
    // With a cache its files are bound to their size and time, so that revisions need not read them all again. Without
    // one their digests show whether a file changed meanwhile.
    const bool cached = active_cache, listed = list_only && !digests;
    digests = digests && !(cached && list_only);
    std::vector<Input> inputs;
    size_t budget = 0;
    auto load = [cache = active_cache, &source, digest = digests || !cached](const std::filesystem::path &path, Bytes bytes) {
        const auto file = path == source ? source : fs::canonical(path);
        return cache ? *cache->state().load(file, std::move(bytes), digest) : LoadInput(file, std::move(bytes), digest);
    };
    auto accept = [&](Input file) {
        for (const auto &old : inputs)
        {
            std::error_code ec;
            const bool same = fs::exists(old.path) && fs::equivalent(old.path, file.path, ec);
            Need(!ec, "Cannot verify chain file identity");
            Need(!same, "Patch chain repeats the same physical file");
        }
        Need(file.image->size() <= Limit - budget, "Combined chain size overflows");
        budget += file.image->size();
        inputs.push_back(std::move(file));
    };
    accept(load(source, std::move(top_bytes)));
    const ChainView top(*inputs.front().image);
    Need(top.header.patchCount > 0, "Select a numbered patch RPAK; this file has no patch chain");
    // The game opens the file its patch list names, or the plain name, and then the files that one declares. So a file
    // without a number can be the top of a chain too: it is number 0.
    unsigned long selected = 0;
    (void)package_family_name(source, &selected);
    Need(selected <= 65535, "Invalid patch file index");
    auto family = source.stem().native();
    if (selected)
        family.resize(family.rfind(L'('));
    std::set<uint16_t> indices;
    std::vector<fs::path> names;
    for (size_t i = 0; i < size_t(top.header.patchCount); ++i)
    {
        const auto index =
            Get<uint16_t>(*inputs[0].image, top.headerSize + 8 + size_t(top.header.patchCount) * 16 + i * 2);
        Need(index != selected && indices.insert(index).second, "Patch chain contains self or duplicate indices");
        names.push_back(
            beside_package(source, index ? std::format(L"{}({:02}).rpak", family, index) : family + L".rpak"));
    }
    std::vector<Input> loaded(names.size());
    parallel_for_budgeted(
        names.size(), [&](size_t i) { return package_file_cost(names[i]); }, parallel_package_budget,
        [&](size_t i) { loaded[i] = load(names[i], {}); });
    for (size_t i = 0; i < loaded.size(); ++i)
    {
        auto &file = loaded[i];
        const auto expected = Get<PakPatchFileHdr_t>(*inputs[0].image, top.headerSize + 8 + i * 16);
        const auto hdr = ReadHeader(*file.image);
        if (expected.cmpSize != int64_t(file.stored_bytes) || expected.dcmpSize != int64_t(file.image->size()) ||
            hdr.version != top.header.version)
            throw ChainMismatch(path_text(source.filename()) + " is a patch for another " +
                                path_text(file.path.filename()) + ": it needs " + std::to_string(expected.cmpSize) +
                                " bytes (" + std::to_string(expected.dcmpSize) + " unpacked, version " +
                                std::to_string(top.header.version) + "), the file there has " +
                                std::to_string(file.stored_bytes) + " (" + std::to_string(file.image->size()) +
                                " unpacked, version " + std::to_string(hdr.version) + ")");
        ChainView checked(*file.image);
        (void)checked;
        accept(std::move(file));
    }
    rsr::load_trace("rpak: " + path_text(source.filename()) + " chain files ready");
    const auto start = top.metadataEnd + top.patchBytes;
    size_t initial = 0;
    for (size_t i = top.first; i < top.sizes.size(); ++i)
        initial += top.sizes[i];
    const auto patch = std::span<const uint8_t>(*inputs[0].image).subspan(top.metadataEnd, top.patchBytes);
    const size_t table_size = 128 + top.metadataEnd - top.patchEnd + size_t(top.header.numAssets) * (80 - top.assetStride);
    size_t output_size = table_size;
    for (const auto size : top.sizes)
    {
        Need(size <= Limit - output_size, "Flattened output size overflows");
        output_size += size;
    }
    Need(output_size <= rsr::available_physical_memory(), "Flattened pages exceed available memory");
    // Who lists reads the tables, the headers and what points somewhere, not the contents. So nothing else is copied.
    Bytes result(listed ? table_size : output_size);
    std::vector<DemandPiece> pieces;
    std::vector<std::span<const uint8_t>> sources{std::span<const uint8_t>(*inputs[0].image).subspan(start)};
    for (size_t i = 1; i < inputs.size(); ++i)
        sources.push_back(std::span<const uint8_t>(*inputs[i].image).subspan(top.headerSize));
    const auto decoded = chain_decode::Decode(patch, sources, initial, top.sizes, top.first % top.sizes.size(),
                                              std::span<uint8_t>(result).subspan(table_size), listed ? &pieces : nullptr);
    rsr::load_trace("rpak: " + path_text(source.filename()) + " chain commands applied");
    size_t filled = 128;
    const auto fill = [&](std::span<const uint8_t> bytes) {
        std::ranges::copy(bytes, result.begin() + filled);
        filled += bytes.size();
    };
    const std::span<const uint8_t> first_file(*inputs[0].image);
    fill(first_file.subspan(top.patchEnd, top.assets - top.patchEnd));
    const size_t ptrAt = 128 + top.pointers - top.patchEnd, assetAt = filled;
    for (int32_t i = 0; i < top.header.numAssets; ++i)
    {
        const auto asset = ReadAsset(*inputs[0].image, top.assets + size_t(i) * top.assetStride, top.assetStride);
        fill({reinterpret_cast<const uint8_t *>(&asset), sizeof(asset)});
    }
    const size_t behind_assets = top.assets + size_t(top.header.numAssets) * top.assetStride;
    fill(first_file.subspan(behind_assets, top.metadataEnd - behind_assets));
    Need(filled == table_size, "Flattened tables have another size than computed");
    std::vector<PagePtr_t> pointers;
    for (int i = 0; i < top.header.numPointers; ++i)
    {
        auto ptr = Get<PagePtr_t>(result, ptrAt + size_t(i) * 8);
        Need(ptr.index >= 0 && size_t(ptr.index) < top.sizes.size() && ptr.offset >= 0 &&
                 Fits(ptr.offset, 8, top.sizes[ptr.index]),
             "Invalid relocation location in merged chain");
        pointers.push_back(ptr);
    }
    std::sort(pointers.begin(), pointers.end(),
              [](auto a, auto b) { return a.index != b.index ? a.index < b.index : a.offset < b.offset; });
    for (size_t i = 0; i < pointers.size(); ++i)
    {
        if (i)
            Need(pointers[i].index != pointers[i - 1].index || pointers[i].offset != pointers[i - 1].offset,
                 "Duplicate chain relocation location");
        Put(result, ptrAt + i * 8, pointers[i]);
    }
    size_t maxEnd = 0;
    std::set<int32_t> headerPages;
    for (int i = 0; i < top.header.numAssets; ++i)
    {
        const auto at = assetAt + size_t(i) * 80;
        auto asset = Get<PakAsset_v8_t>(result, at);
        Need(asset.pageEnd <= top.header.numPages && asset.headPagePtr.index >= 0 &&
                 size_t(asset.headPagePtr.index) < top.sizes.size(),
             "Invalid merged asset page range");
        headerPages.insert(asset.headPagePtr.index);
        size_t pageEnd = asset.pageEnd;
        if (top.first && top.first < top.sizes.size() && pageEnd)
            pageEnd = pageEnd <= top.sizes.size() - top.first ? top.first + pageEnd : top.sizes.size();
        pageEnd = std::max(pageEnd, size_t(asset.headPagePtr.index) + 1);
        if (asset.dataPagePtr.index != -1 && asset.dataPagePtr.offset != -1)
        {
            Need(asset.dataPagePtr.index >= 0 && size_t(asset.dataPagePtr.index) < top.sizes.size(),
                 "Invalid asset CPU page");
            pageEnd = std::max(pageEnd, size_t(asset.dataPagePtr.index) + 1);
        }
        asset.pageEnd = static_cast<uint16_t>(pageEnd);
        Put(result, at, asset);
        maxEnd = std::max(maxEnd, pageEnd);
    }
    for (size_t i = 0; i < maxEnd; ++i)
        Need((top.segmentHeaders[top.pageHeaders[i].segment].flags & 1) != 0 ||
                 headerPages.contains(static_cast<int32_t>(i)),
             "A required header page has no asset headers; this chain layout cannot be flattened safely yet");
    auto hdr = top.header;
    hdr.version = 8;
    hdr.patchCount = 0;
    hdr.flags = static_cast<uint16_t>(hdr.flags & ~PAK_HEADER_FLAGS_COMPRESSED);
    hdr.cmpSize = hdr.dcmpSize = output_size;
    Put(result, 0, hdr);
    RpakChain output;
    std::shared_ptr<DemandImage> parts;
    if (listed)
    {
        struct Kept
        {
            Bytes tables;
            std::vector<std::shared_ptr<const Bytes>> files;
        };
        const auto kept = std::make_shared<Kept>(Kept{std::move(result), {}});
        for (const auto &input : inputs)
            kept->files.push_back(input.image);
        for (auto &piece : pieces)
            piece.at += table_size;
        pieces.insert(pieces.begin(), {0, kept->tables.data(), table_size});
        parts = std::make_shared<DemandImage>(output_size, std::move(pieces), kept);
        output.listed = std::make_shared<const ByteStorage>(parts->span().data(), output_size, parts);
    }
    else
        output.image = std::move(result);
    const auto image = listed ? output.listed->span() : std::span<const std::uint8_t>(output.image);
    output.selected_path = source;
    output.family = path_text(fs::path(family));
    output.operations = decoded.operations;
    output.source_consumed = decoded.sourceConsumed;
    output.replacement_consumed = decoded.replacementConsumed;
    const size_t lead = std::accumulate(top.sizes.begin(), top.sizes.begin() + top.first % top.sizes.size(), size_t(0));
    const size_t behind = std::accumulate(top.sizes.begin(), top.sizes.end(), size_t(0)) - lead;
    for (auto part : decoded.copies)
        while (part.count)
        {
            ChainRange range;
            size_t left = initial;
            range.offset = start + part.source;
            if (part.source >= initial)
            {
                size_t at = part.source - initial;
                for (range.file = 1; at >= inputs[range.file].image->size() - top.headerSize; ++range.file)
                    at -= inputs[range.file].image->size() - top.headerSize;
                range.offset = top.headerSize + at;
                left = inputs[range.file].image->size() - range.offset;
            }
            else
                left -= part.source;
            if (part.output < behind)
                left = std::min(left, behind - part.output);
            range.count = std::min(left, part.count);
            range.place = part.output < behind ? part.output + lead : part.output - behind;
            output.ranges.push_back(range);
            part.output += range.count;
            part.source += range.count;
            part.count -= range.count;
        }
    std::ranges::sort(output.ranges, {}, &ChainRange::place);
    for (const auto &input : inputs)
    {
        ChainInputIdentity identity;
        identity.path = input.path;
        identity.stored_bytes = input.stored_bytes;
        identity.expanded_bytes = input.image->size();
        identity.sha256 = digests && input.digest.empty() ? sha256_hex(Read(input.path)) : input.digest;
        identity.encoding = (View{input.header}.u16(6) & 0x8000)  ? "zstd"
                            : (View{input.header}.u16(6) & 0x200) ? "oodle"
                            : (View{input.header}.u16(6) & 0x100) ? "rtech"
                                                                         : "raw";
        std::copy_n(input.header.begin(), top.headerSize, identity.source_header.begin());
        output.inputs.push_back(std::move(identity));
    }
    const auto paths = [&](size_t begin, size_t bytes, bool optional) {
        size_t handle = 0;
        ForEachStreamPath(*inputs[0].image, begin, bytes, [&](const std::string &name, const fs::path &) {
            (optional ? output.optional_streams : output.mandatory_streams).push_back(name);
            output.streams.push_back({name, stream_file(source, name), handle++, optional});
        });
        Need(handle <= 4096, "Chain stream handle count exceeds encoded 12-bit namespace");
    };
    paths(top.patchEnd, top.header.streamingFilesBufSize, false);
    paths(top.patchEnd + top.header.streamingFilesBufSize, top.header.optStreamingFilesBufSize, true);
    rsr::load_trace("rpak: " + path_text(source.filename()) + " chain image built");
    // Source content fingerprints identify the bytes actually selected, while
    // top metadata itself verifies sizes/order rather than intended hashes.
    ValidateImage(image);
    rsr::load_trace("rpak: " + path_text(source.filename()) + " chain image checked, " +
                    std::to_string(parts ? parts->filled_bytes() : output_size) + " of " + std::to_string(output_size) +
                    " bytes made");
    parallel_for_budgeted(2, {}, 0, [&](size_t i) {
        if (i && !cached)
            verify_rpak_chain_sources(output, unsaved);
        else if (!i && digests)
            output.normalized_sha256 = sha256_hex(image);
    });
    rsr::load_trace("rpak: " + path_text(source.filename()) + " chain image hashed");
    return output;
}
StoragePtr chain_storage(RpakChain &chain)
{
    return chain.listed ? chain.listed : make_storage(std::move(chain.image));
}
RpakChain open_rpak_family(const fs::path &path)
{
    using namespace chain_detail;
    const auto source = fs::canonical(path);
    auto bytes = Read(source);
    Need(bytes.size() >= 88 && Get<uint32_t>(bytes, 0) == 0x6b615052, "This is not an RPak: " + path_text(source));
    if (ReadHeader(bytes).patchCount)
        return reconstruct_rpak_chain(source, std::move(bytes));
    auto input = LoadInput(source, std::move(bytes));
    const auto &file = *input.image;
    const ChainView view(file);
    RpakChain result;
    result.image = file;
    if (view.header.version == 7)
    {
        // The header still says how the file was stored; its data is out of that already.
        Put(result.image, 6, uint16_t(view.header.flags & ~0x8300));
        Put(result.image, 24, uint64_t(file.size()));
        result.image = normalize_legacy_rpak(std::move(result.image)).image;
    }
    auto header = Get<PakHdr_v8_t>(result.image, 0);
    header.flags = static_cast<uint16_t>(header.flags & ~PAK_HEADER_FLAGS_COMPRESSED);
    header.cmpSize = header.dcmpSize = result.image.size();
    Put(result.image, 0, header);
    ValidateImage(result.image);
    result.selected_path = source;
    result.family = path_text(source.stem());
    ChainInputIdentity identity;
    identity.path = source;
    identity.stored_bytes = input.stored_bytes;
    identity.expanded_bytes = file.size();
    identity.sha256 = input.digest;
    identity.source_header = input.header;
    result.inputs.push_back(std::move(identity));
    result.ranges.push_back({0, file.size() - view.metadataEnd, view.metadataEnd, 0});
    const auto paths = [&](size_t begin, size_t size, bool optional) {
        size_t handle = 0;
        ForEachStreamPath(result.image, begin, size, [&](const std::string &name, const fs::path &) {
            (optional ? result.optional_streams : result.mandatory_streams).push_back(name);
            result.streams.push_back({name, stream_file(source, name), handle++, optional});
        });
    };
    paths(128, header.streamingFilesBufSize, false);
    paths(128 + header.streamingFilesBufSize, header.optStreamingFilesBufSize, true);
    result.normalized_sha256 = sha256_hex(result.image);
    return result;
}
namespace
{
// Equal bytes of 2 states of 1 page, in order. A pointer that changed leaves everything behind it in place; data that
// was taken out moves it up.
struct Equal
{
    std::size_t now = 0, before = 0, count = 0;
};
std::vector<Equal> equal_parts(std::span<const std::uint8_t> before, std::span<const std::uint8_t> now)
{
    constexpr std::size_t field = 8, block = 32; // a pointer, and what is enough to find a place again
    std::vector<Equal> result;
    std::unordered_map<std::string_view, std::vector<std::size_t>> places;
    const auto text = [&](std::span<const std::uint8_t> bytes, std::size_t at) {
        return std::string_view(reinterpret_cast<const char *>(bytes.data()) + at, block);
    };
    const auto same = [&](std::size_t p, std::size_t q) {
        return p + block <= now.size() && q + block <= before.size() && !std::memcmp(&now[p], &before[q], block);
    };
    std::size_t p = 0, q = 0, used = 0; // used: what of before is behind the last equal part
    while (p < now.size())
    {
        std::size_t count = 0;
        while (p + count < now.size() && q + count < before.size() && now[p + count] == before[q + count])
            ++count;
        if (count)
            result.push_back({p, q, count});
        p += count;
        q += count;
        if (count)
            used = q;
        if (p >= now.size())
            break;
        const auto step = std::min(field - p % field, now.size() - p);
        if (!same(p + step, q + step) && p + block <= now.size())
        {
            if (places.empty())
                for (std::size_t at = 0; at + block <= before.size(); at += field)
                    places[text(before, at)].push_back(at);
            if (const auto found = places.find(text(now, p)); found != places.end())
            {
                // The nearest one: data that was put in moves what follows it down.
                const auto &all = found->second;
                auto next = std::ranges::lower_bound(all, q);
                if (next != all.begin() && *std::prev(next) >= used && (next == all.end() || q - *std::prev(next) < *next - q))
                    --next;
                // Going on in place is better while most of it is equal there: what is passed over cannot be used again.
                std::size_t there = 0, here = 0;
                for (; next != all.end() && p + there < now.size() && *next + there < before.size() && now[p + there] == before[*next + there]; ++there)
                    here += q + there < before.size() && now[p + there] == before[q + there];
                if (here * 2 < there)
                {
                    q = *next;
                    continue;
                }
            }
        }
        p += step;
        q = std::min(q + step, before.size());
    }
    return result;
}
// The commands of a patch file: copy, skip, insert and replace, with codes of 1 length each.
class PatchStream
{
    Bytes bits, literals;
    std::uint64_t word = 0;
    unsigned used = 0;
    void put(std::uint64_t value, unsigned count)
    {
        word |= value << used;
        for (used += count; used >= 8; used -= 8, word >>= 8)
            bits.push_back(std::uint8_t(word));
    }
    static unsigned reversed(unsigned value, unsigned count)
    {
        return chain_decode::Detail::ReverseByte(value << (8 - count));
    }
    void command(unsigned kind, std::uint64_t count)
    {
        while (count)
        {
            const auto symbol = std::min(31U, unsigned(std::bit_width(count)) - 1);
            const auto part = std::min(count, (std::uint64_t(2) << symbol) - 1);
            put(reversed(kind, 2), 2);
            put(reversed(symbol, 5), 5);
            put(part - (std::uint64_t(1) << symbol), symbol);
            count -= part;
        }
    }

  public:
    std::uint64_t source = 0;
    std::uint64_t written() const
    {
        return literals.size();
    }
    // changed: new bytes in front of the count bytes at from.
    void add(std::span<const std::uint8_t> changed, std::uint64_t from, std::uint64_t count)
    {
        literals.insert(literals.end(), changed.begin(), changed.end());
        if (!count)
            from = source;
        chain_detail::Need(from >= source, "The data of the package is not in the order of its files");
        const bool inplace = from - source >= changed.size() && count;
        command(inplace ? 3 : 2, changed.size());
        if (inplace)
            source += changed.size();
        command(1, from - source);
        command(0, count);
        source = from + count;
    }
    Bytes finish()
    {
        if (used)
            put(0, 8 - used);
        Bytes result;
        for (unsigned symbol = 0; symbol < 4; ++symbol)
            result.push_back(std::uint8_t(symbol << 3 | (2 - 1)));
        for (unsigned symbol = 0; symbol < 32; ++symbol)
            result.push_back(std::uint8_t(symbol << 3 | (5 - 1)));
        const auto offset = 3 + bits.size();
        chain_detail::Need(offset < 1U << 24, "The package changed in too many places for a patch file. Save the whole package");
        for (unsigned i = 0; i < 3; ++i)
            result.push_back(std::uint8_t(offset >> (8 * i)));
        result.insert(result.end(), bits.begin(), bits.end());
        result.insert(result.end(), literals.begin(), literals.end());
        result.resize(std::max(result.size(), std::size_t(4 + 32 + 8))); // the game reads 8 bytes at once
        return result;
    }
};
}
NextPatch next_rpak_patch(const RpakChain &base, std::span<const std::uint8_t> image)
{
    using namespace chain_detail;
    ValidateImage(image);
    const ChainView before(base.image), now(image);
    NextPatch result;
    const auto family = package_family_name(base.selected_path);
    unsigned long selected = 0;
    (void)package_family_name(base.selected_path, &selected);
    auto newest = base.selected_path;
    result.number = selected;
    for (const auto &entry : fs::directory_iterator(base.selected_path.parent_path()))
    {
        unsigned long number = 0;
        if (_wcsicmp(entry.path().extension().c_str(), L".rpak") == 0 && package_family_name(entry.path(), &number) == family &&
            number > result.number)
        {
            result.number = number;
            newest = entry.path();
        }
    }
    Need(result.number == selected, "A newer patch exists. Open " + path_text(newest.filename()) + " instead");
    ++result.number;
    Need(result.number <= 255, "A package can have at most 255 patch files. Save the whole package");
    result.name = std::format("{}({:02}).rpak", base.family, result.number);

    // What of the new image lies in which file.
    struct Piece
    {
        size_t target = 0, file = 0;
        uint64_t offset = 0, count = 0; // in the file, behind its header
    };
    std::vector<Piece> pieces;
    const size_t header_size = View{base.inputs.front().source_header}.u16(4) == 7 ? 88 : 128;
    uint64_t old_place = 0;
    size_t new_at = now.metadataEnd, old_at = before.metadataEnd;
    auto range = base.ranges.begin();
    for (size_t page = 0; page < now.sizes.size(); ++page)
    {
        const auto bytes = image.subspan(new_at, now.sizes[page]);
        if (page < before.sizes.size())
        {
            const auto old = std::span<const uint8_t>(base.image).subspan(old_at, before.sizes[page]);
            for (const auto &part : equal_parts(old, bytes))
            {
                const auto begin = old_place + part.before, end = begin + part.count;
                while (range != base.ranges.end() && range->place + range->count <= begin)
                    ++range;
                for (auto at = range; at != base.ranges.end() && at->place < end; ++at)
                {
                    const auto from = std::max(begin, at->place), to = std::min(end, at->place + at->count);
                    pieces.push_back({new_at + part.now + size_t(from - begin), at->file,
                                      at->offset - header_size + (from - at->place), to - from});
                }
            }
            old_at += old.size();
            old_place += old.size();
        }
        new_at += bytes.size();
    }
    // The game reads the files 1 time, front to back: the first one, then each patch. What lies behind something that is
    // needed later is written again; the heaviest set of pieces in reading order stays where it is.
    const auto earlier = [&](size_t a, size_t b) {
        const auto &x = pieces[a], &y = pieces[b];
        const auto rank = [&](size_t file) { return (file + base.inputs.size() - 1) % base.inputs.size(); };
        return std::pair(rank(x.file), x.offset) < std::pair(rank(y.file), y.offset);
    };
    {
        std::vector<size_t> sorted(pieces.size()), place(pieces.size()), previous(pieces.size(), SIZE_MAX);
        std::iota(sorted.begin(), sorted.end(), size_t(0));
        std::ranges::sort(sorted, earlier);
        for (size_t i = 0; i < sorted.size(); ++i)
            place[sorted[i]] = i + 1;
        std::vector<uint64_t> weight(pieces.size());
        std::vector<size_t> best(pieces.size() + 1, SIZE_MAX); // a Fenwick tree of the heaviest set up to a place
        const auto heavier = [&](size_t a, size_t b) { return b == SIZE_MAX || (a != SIZE_MAX && weight[a] > weight[b]); };
        size_t last = SIZE_MAX;
        for (size_t i = 0; i < pieces.size(); ++i)
        {
            size_t from = SIZE_MAX;
            for (auto at = place[i] - 1; at; at &= at - 1)
                if (heavier(best[at], from))
                    from = best[at];
            previous[i] = from;
            weight[i] = pieces[i].count + (from == SIZE_MAX ? 0 : weight[from]);
            for (auto at = place[i]; at < best.size(); at += at & (~at + 1))
                if (heavier(i, best[at]))
                    best[at] = i;
            if (heavier(i, last))
                last = i;
        }
        std::vector<Piece> kept;
        for (; last != SIZE_MAX; last = previous[last])
            kept.push_back(pieces[last]);
        std::ranges::reverse(kept);
        pieces = std::move(kept);
    }
    // The files that are still read, in that order.
    std::vector<size_t> order;
    for (size_t i = 1; i <= base.inputs.size(); ++i)
        if (const auto file = i % base.inputs.size();
            std::ranges::any_of(pieces, [&](const Piece &piece) { return piece.file == file; }))
            order.push_back(file);
    if (order.empty())
        order.push_back(0);
    // The game keeps 8 files of a package open.
    Need(order.size() < 8, "The package has too many patch files for 1 more. Save the whole package");
    std::vector<uint64_t> begins(base.inputs.size());
    uint64_t begin = 0;
    for (const auto file : order)
    {
        begins[file] = begin;
        begin += base.inputs[file].expanded_bytes - header_size;
    }
    PatchStream stream;
    size_t pending = now.metadataEnd;
    for (const auto &piece : pieces)
    {
        stream.add(image.subspan(pending, piece.target - pending), begins[piece.file] + piece.offset, piece.count);
        pending = piece.target + size_t(piece.count);
    }
    stream.add(image.subspan(pending), 0, 0);
    result.written = stream.written();
    const auto commands = stream.finish();
    Need(commands.size() <= size_t(std::numeric_limits<int32_t>::max()), "A patch file can hold at most 2 GB of new data");

    // The tables as the whole package has them, with the list of files in front.
    RpakChain native;
    native.image.assign(image.begin(), image.end());
    native.inputs.push_back(base.inputs.front());
    const auto whole = serialize_flattened_rpak_chain(native);
    const ChainView tables(whole);
    Bytes &file = result.file;
    file.assign(whole.begin(), whole.begin() + header_size);
    const auto set = [&](uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            file.push_back(uint8_t(value >> (8 * i)));
    };
    set(commands.size(), 4);
    set(now.sizes.size(), 4); // no page lies in the file as it is
    for (const auto input : order)
    {
        set(base.inputs[input].stored_bytes, 8);
        set(base.inputs[input].expanded_bytes, 8);
    }
    for (const auto input : order)
    {
        unsigned long number = 0;
        (void)package_family_name(base.inputs[input].path, &number);
        set(number, 2);
        result.needs.push_back(base.inputs[input].path);
    }
    file.insert(file.end(), whole.begin() + header_size, whole.begin() + tables.metadataEnd);
    file.insert(file.end(), commands.begin(), commands.end());
    Put(file, header_size == 88 ? 62 : 80, uint16_t(order.size()));
    Put(file, 24, uint64_t(file.size()));
    Put(file, header_size == 88 ? 40 : 48, uint64_t(file.size()));

    // Read it back the way the game does.
    std::vector<std::shared_ptr<const Bytes>> files;
    std::vector<std::span<const uint8_t>> sources;
    for (const auto input : order)
    {
        const auto loaded = LoadInput(base.inputs[input].path, {});
        Need(loaded.digest == base.inputs[input].sha256, "A chain source changed since it was opened: " + path_text(loaded.path));
        files.push_back(loaded.image);
        sources.push_back(std::span<const uint8_t>(*loaded.image).subspan(header_size));
    }
    const auto expected = image.subspan(now.metadataEnd);
    Bytes back(expected.size());
    (void)chain_decode::Decode(commands, sources, 0, now.sizes, 0, back);
    Need(std::ranges::equal(back, expected), "The patch file does not give the package back");
    return result;
}
void verify_rpak_chain_sources(const RpakChain &chain, bool unsaved)
{
    using namespace chain_detail;
    Need(!chain.inputs.empty() && chain.inputs.size() <= 257 && chain.inputs.front().path == chain.selected_path,
         "Chain input identities are absent or inconsistent");
    parallel_for_budgeted(
        chain.inputs.size(), [&](size_t i) { return std::uint64_t(chain.inputs[i].stored_bytes); },
        parallel_package_budget, [&](size_t i) {
            const auto &input = chain.inputs[i];
            if (unsaved && !i)
                return;
            const auto bytes = Read(input.path);
            Need(bytes.size() == input.stored_bytes && sha256_hex(bytes) == input.sha256,
                 "A chain source changed since reconstruction: " + path_text(input.path));
            const size_t headerSize = Get<uint16_t>(bytes, 4) == 7 ? 88 : 128;
            Need(bytes.size() >= headerSize &&
                     std::equal(input.source_header.begin(), input.source_header.begin() + headerSize, bytes.begin()),
                 "Chain source header identity changed");
        });
}
Bytes serialize_flattened_rpak_chain(const RpakChain &chain)
{
    using namespace chain_detail;
    ValidateImage(chain.image);
    Need(!chain.inputs.empty(), "Missing original chain container identity");
    const auto version = View{chain.inputs.front().source_header}.u16(4);
    if (version == 8)
        return chain.image;
    Need(version == 7, "Unsupported original flattened RPAK version");
    const ChainView view(chain.image);
    const auto &h = view.header;
    Need(!h.optStreamingFilesBufSize && !h.numExternalAssetRefs && !h.externalAssetRefsSize && !h.unknown6c &&
             !h.unknown70 && !h.unkDataSize_74 && !h.unkDataSize_78 && !h.unknown7c,
         "Normalized metadata cannot be represented as native v7");
    Bytes result(88);
    memcpy(result.data(), chain.image.data(), 24);
    const auto set = [&](size_t at, uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            result.at(at + i) = uint8_t(value >> (8 * i));
    };
    set(4, 7, 2);
    set(6, h.flags, 2);
    set(56, uint16_t(h.streamingFilesBufSize), 2);
    set(58, h.numSegments, 2);
    set(60, h.numPages, 2);
    set(64, h.numPointers, 4);
    set(68, h.numAssets, 4);
    set(72, h.numGuidRefs, 4);
    set(76, h.numDependencies, 4);
    result.insert(result.end(), chain.image.begin() + 128, chain.image.begin() + view.assets);
    for (int32_t i = 0; i < h.numAssets; ++i)
    {
        const auto at = view.assets + size_t(i) * 80;
        const auto a = Get<PakAsset_v8_t>(chain.image, at);
        Need(a.optStarpakOffset == -1 && !a.unknown42, "Asset metadata cannot be represented as native v7");
        result.insert(result.end(), chain.image.begin() + at, chain.image.begin() + at + 40);
        result.insert(result.end(), chain.image.begin() + at + 48, chain.image.begin() + at + 80);
    }
    result.insert(result.end(), chain.image.begin() + view.assets + size_t(h.numAssets) * 80, chain.image.end());
    set(24, result.size(), 8);
    set(40, result.size(), 8);
    // Exact roundtrip establishes every PagePtr/table/version survived inverse
    // normalization, without interpreting diagnostic offsets as file offsets.
    auto normalized = normalize_legacy_rpak(result);
    Need(normalized.image == chain.image, "Native v7 serialization changed normalized content");
    return result;
}
fs::path save_flattened_rpak_chain(const RpakChain &chain, const fs::path &outputDirectory, std::string_view word)
{
    using namespace chain_detail;
    ValidateImage(chain.image);
    Need(!chain.normalized_sha256.empty() && sha256_hex(chain.image) == chain.normalized_sha256,
         "Reconstructed chain image was modified");
    verify_rpak_chain_sources(chain);
    const auto outputImage = serialize_flattened_rpak_chain(chain);
    const auto filename = checked_relative(chain.family + ".rpak");
    Need(filename == filename.filename(), "Flattened family must be a single filename");
    struct Bank
    {
        fs::path path;
        uint64_t size;
        fs::file_time_type time;
        std::set<uint64_t> wanted;
    };
    std::vector<Bank> banks;
    std::vector<size_t> mandatory, optional;
    const ChainView top(chain.image);
    const auto paths = [&](size_t begin, size_t bytes, std::vector<size_t> &refs) {
        ForEachStreamPath(chain.image, begin, bytes, [&](const std::string &name, const fs::path &) {
            const auto stream = std::ranges::find(chain.streams, name, &ChainStreamReference::reference);
            auto path = stream != chain.streams.end() ? stream->path : stream_file(chain.selected_path, name);
            Need(fs::is_regular_file(path), "Missing referenced STARPAK: " + path_text(path));
            size_t index = 0;
            for (; index < banks.size(); ++index)
                if (_wcsicmp(banks[index].path.filename().c_str(), path.filename().c_str()) == 0)
                {
                    std::error_code ec;
                    Need(fs::equivalent(banks[index].path, path, ec) && !ec,
                         "Conflicting case-aliased STARPAK filenames");
                    break;
                }
            if (index == banks.size())
                banks.push_back({path, fs::file_size(path), fs::last_write_time(path), {}});
            refs.push_back(index);
        });
        Need(refs.size() <= 4096, "Stream handle count exceeds encoded 12-bit namespace");
    };
    paths(128, top.header.streamingFilesBufSize, mandatory);
    paths(128 + top.header.streamingFilesBufSize, top.header.optStreamingFilesBufSize, optional);
    for (int32_t i = 0; i < top.header.numAssets; ++i)
    {
        const auto a = Get<PakAsset_v8_t>(chain.image, top.assets + size_t(i) * 80);
        const auto reference = [&](int64_t encoded, const std::vector<size_t> &refs) {
            if (encoded == -1 || (encoded >= 0 && (uint64_t(encoded) & ~uint64_t(4095)) == 0))
                return;
            Need(encoded >= 0 && size_t(encoded & 4095) < refs.size(), "Merged asset has an invalid STARPAK handle");
            banks[refs[size_t(encoded & 4095)]].wanted.insert(uint64_t(encoded) & ~uint64_t(4095));
        };
        reference(a.starpakOffset, mandatory);
        reference(a.optStarpakOffset, optional);
    }
    for (const auto &bank : banks)
    {
        Need(bank.size >= 4104, "Truncated referenced STARPAK");
        std::ifstream in(bank.path, std::ios::binary);
        uint32_t identity[2]{};
        in.read(reinterpret_cast<char *>(identity), 8);
        Need(bool(in) && identity[0] == 0x6b505253 && identity[1] == 1, "Unsupported referenced STARPAK header");
        in.seekg(static_cast<std::streamoff>(bank.size - 8));
        uint64_t count = 0;
        in.read(reinterpret_cast<char *>(&count), 8);
        Need(bool(in) && count <= (bank.size - 4104) / 16, "Invalid STARPAK footer");
        const auto table = bank.size - 8 - count * 16;
        in.seekg(static_cast<std::streamoff>(table));
        std::vector<std::array<uint64_t, 2>> extents(static_cast<size_t>(count)); // offset, size
        in.read(reinterpret_cast<char *>(extents.data()), static_cast<std::streamsize>(count * 16));
        Need(bool(in), "Invalid STARPAK entry");
        for (const auto &[at, size] : extents)
            Need(at >= 4096 && at <= table && size <= table - at, "Invalid STARPAK entry");
        std::sort(extents.begin(), extents.end());
        Need(std::adjacent_find(extents.begin(), extents.end(),
                                [](const auto &a, const auto &b) { return a[0] == b[0]; }) == extents.end(),
             "Duplicate STARPAK entry offset");
        uint64_t end = 4096;
        for (const auto &[at, size] : extents)
        {
            Need(at >= end, "Overlapping STARPAK entries");
            end = at + size;
        }
        for (const auto offset : bank.wanted)
        {
            const auto found = std::lower_bound(extents.begin(), extents.end(), std::array<uint64_t, 2>{offset, 0});
            Need(found != extents.end() && (*found)[0] == offset, "Referenced STARPAK entry is missing");
        }
    }
    Need(!outputDirectory.empty(), "Choose a flattened output directory");
    fs::create_directories(outputDirectory);
    const auto parent = fs::canonical(outputDirectory);
    const auto token = std::chrono::system_clock::now().time_since_epoch().count();
    const auto stage = parent / (".rsr-flatten-" + std::to_string(token)),
               destination = parent / path_utf8(chain.family + std::string(word) + std::to_string(token));
    Need(!fs::exists(destination) && fs::create_directory(stage), "Cannot create exclusive flattening directory");
    rsr::own_scratch(stage);
    try
    {
        const auto pak = stage / filename;
        {
            std::ofstream out(pak, std::ios::binary | std::ios::trunc);
            Need(bool(out), "Cannot create flattened RPAK");
            out.write(reinterpret_cast<const char *>(outputImage.data()),
                      static_cast<std::streamsize>(outputImage.size()));
            out.flush();
            Need(bool(out), "Flattened RPAK write failed");
        }
        const auto readback = Read(pak);
        Need(readback == outputImage, "Flattened RPAK readback differs");
        if (Get<uint16_t>(readback, 4) == 7)
            ValidateImage(normalize_legacy_rpak(readback).image);
        else
            ValidateImage(readback);
        for (const auto &bank : banks)
        {
            const auto target = stage / bank.path.filename();
            Need(_wcsicmp(target.filename().c_str(), pak.filename().c_str()) != 0,
                 "Output package/stream filename collision");
            Need(fs::copy_file(bank.path, target), "Cannot copy required STARPAK");
            Need(fs::file_size(target) == bank.size, "STARPAK copy size differs");
            std::ifstream source(bank.path, std::ios::binary), copy(target, std::ios::binary);
            Need(bool(source) && bool(copy), "Cannot verify STARPAK copy");
            std::vector<char> a(1024 * 1024), b(a.size());
            uint64_t left = bank.size;
            while (left)
            {
                const auto n = static_cast<std::streamsize>(std::min<uint64_t>(left, a.size()));
                source.read(a.data(), n);
                copy.read(b.data(), n);
                Need(source.gcount() == n && copy.gcount() == n && std::equal(a.begin(), a.begin() + n, b.begin()),
                     "STARPAK copy bytes differ");
                left -= n;
            }
        }
        verify_rpak_chain_sources(chain);
        for (const auto &bank : banks)
            Need(fs::file_size(bank.path) == bank.size && fs::last_write_time(bank.path) == bank.time,
                 "A STARPAK changed during flattening");
        rsr::publish_rename(stage, destination);
        return destination / filename;
    }
    catch (...)
    {
        std::error_code ec;
        Need(stage.parent_path() == parent && stage.filename().wstring().starts_with(L".rsr-flatten-"),
             "Owned flatten stage path changed");
        fs::remove_all(stage, ec);
        throw;
    }
}
}
