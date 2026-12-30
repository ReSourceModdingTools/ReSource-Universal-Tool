#include "formats/patch_document.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/rpak_legacy.hpp"
#include "formats/scratch.hpp"
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#include <algorithm>
#include <format>
#include <cstddef>
#include <climits>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// Fresh declarative disk structs: ReSource catalogs044/047, original RPak8
// bytes and the independently implemented package reader. No CPak source.
namespace rsr::patch_detail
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
constexpr unsigned PAK_MAX_SEGMENTS = 20, SF_CPU = 1;
enum class AssetType_t : uint32_t
{
    WEPN = 0x6e706577,
    IMPA = 0x61706d69,
    STGS = 0x73677473,
    STLT = 0x746c7473,
    DTBL = 0x6c627464,
    WRAP = 0x70617277
};
std::string fourcc(uint32_t code)
{
    std::string value;
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto c = char(code >> (8 * i));
        if (c)
            value += c;
    }
    return value;
}
}
// Original disk layouts/readers: r-ex / RSX contributors. Local preserving editor.
// Uses an immutable pre-relocation image, never serialized preview pointers.
#include <fstream>
#include <charconv>
#include <map>
#include <set>
#include <chrono>
#include <filesystem>
#include <limits>
#include <cmath>
#include <cctype>
#include <cstring>
#include <array>

namespace rsr::patch_detail
{
enum class Kind
{
    Bool,
    Int,
    Float,
    String,
    Script
};
struct Field
{
    std::string assetName, name, value;
    uint64_t assetGuid = 0;
    Kind kind = Kind::String;
    size_t capacity = 0;
    bool growable = false, streamed = false;
};
class Document
{
    using Bytes = std::vector<uint8_t>;
    struct Page
    {
        size_t offset = 0, size = 0;
    };
    struct Stream
    {
        std::filesystem::path path;
        uint64_t size = 0;
        std::filesystem::file_time_type time;
        std::map<uint64_t, uint64_t> entries;
        std::vector<std::pair<uint64_t, uint64_t>> footerEntries;
        bool aliasConflict = false;
    };
    enum class Encoding
    {
        Bool8,
        Bool32,
        I32,
        U64,
        F32,
        Text,
        Script
    };
    struct Edit
    {
        int stream = -1;
        uint64_t offset = 0;
        Encoding encoding;
        Bytes original, replacement;
        std::string originalValue;
        size_t growthPointer = SIZE_MAX, scriptHead = SIZE_MAX;
        Bytes prefix;
        uint32_t scriptDelta = 0;
        bool moveCpuDescriptor = false, streamOptional = false;
        uint64_t streamEntry = UINT64_MAX;
        size_t assetGuidSite = SIZE_MAX;
    };
    struct StreamAddition
    {
        size_t edit = 0;
        uint64_t offset = 0, size = 0;
    };
    struct StreamPlan
    {
        std::vector<StreamAddition> additions;
        uint64_t footer = 0, size = 0;
    };
    std::filesystem::path source;
    Bytes original, decoded;
    std::optional<rsr::RpakChain> chain;
    std::array<std::uint8_t, 128> sourceHeader{};
    std::uint16_t sourceVersion = 8;
    std::string sourceSha256;
    std::span<const uint8_t> image;
    PakHdr_v8_t header{};
    size_t segmentTable = 0, pageTable = 0, assetTable = 0, guidTable = 0, dependentTable = 0;
    std::vector<size_t> guidSites;
    std::map<size_t, size_t> guidSiteOwners;
    std::set<size_t> claimedAssetGuidSites;
    std::map<std::pair<uint64_t, uint64_t>, std::vector<size_t>> guidCandidates;
    std::map<std::pair<uint64_t, uint64_t>, size_t> guidClaimCursor;
    std::vector<std::set<size_t>> originalLocalDependencies;
    std::vector<std::vector<uint32_t>> originalDependents;
    std::string referenceGraphError;
    std::set<size_t> guidLocations;
    std::multimap<size_t, size_t> cpuTargets;
    struct HeaderSpan
    {
        size_t begin = 0, end = 0, owner = 0, prefixEnd = 0;
    };
    std::vector<HeaderSpan> headerSpans;
    std::multimap<size_t, size_t> headerStarts;
    mutable int growthSegmentCache = -2;
    std::vector<Page> pages;
    std::vector<PakAsset_v8_t> assets;
    std::map<uint64_t, size_t> byGuid;
    std::vector<Stream> streams;
    std::vector<size_t> mandatory, optional;
    std::map<std::pair<size_t, uint64_t>, size_t> streamOwners;
    std::vector<Field> fields;
    std::vector<Edit> edits;
    std::vector<std::string> notes;
    std::set<size_t> pointerLocations;
    std::vector<std::pair<size_t, size_t>> protectedRanges;
    std::map<size_t, size_t> targetRefs;
    std::map<size_t, std::vector<size_t>> targetSources;
    static constexpr size_t Limit = size_t(8) * 1024 * 1024 * 1024, TextLimit = 16 * 1024 * 1024;
    static void Require(bool good, std::string_view error)
    {
        if (!good)
            throw std::runtime_error(std::string(error));
    }
    static bool Range(uint64_t at, uint64_t n, uint64_t length) { return at <= length && n <= length - at; }
    template <class T> T Read(size_t at) const
    {
        Require(Range(at, sizeof(T), image.size()), "RPAK field outside disk image");
        T value;
        memcpy(&value, image.data() + at, sizeof(T));
        return value;
    }
    template <class T> static void Put(Bytes &data, size_t at, T value)
    {
        Require(Range(at, sizeof(T), data.size()), "Write outside package");
        memcpy(data.data() + at, &value, sizeof(T));
    }
    size_t PageRange(PagePtr_t ptr, size_t count) const
    {
        Require(ptr.index >= 0 && size_t(ptr.index) < pages.size() && ptr.offset >= 0, "Invalid page reference");
        const auto p = pages[ptr.index];
        Require(Range(ptr.offset, count, p.size), "Page reference exceeds page payload");
        return p.offset + ptr.offset;
    }
    size_t End(size_t at) const
    {
        auto it = std::upper_bound(pages.begin(), pages.end(), at,
                                   [](size_t value, const Page &p) { return value < p.offset; });
        if (it != pages.begin())
        {
            --it;
            if (at >= it->offset && at < it->offset + it->size)
                return it->offset + it->size;
        }
        throw std::runtime_error("Value is outside page payloads");
    }
    size_t Pointer(size_t location, size_t bytes = 1) const
    {
        Require(pointerLocations.contains(location), "Required pointer missing from relocation table");
        return PageRange(Read<PagePtr_t>(location), bytes);
    }
    std::string String(size_t at) const
    {
        const auto end = End(at);
        auto terminator = static_cast<const uint8_t *>(memchr(image.data() + at, 0, std::min(end - at, TextLimit)));
        Require(terminator, "Unterminated or excessive string");
        return {reinterpret_cast<const char *>(image.data() + at), size_t(terminator - (image.data() + at))};
    }
    std::string PointerString(size_t location) const { return String(Pointer(location)); }
    static Bytes ReadFile(const std::filesystem::path &path, size_t maximum = Limit)
    {
        const auto size = std::filesystem::file_size(path);
        Require(size <= maximum, "File exceeds editor size limit");
        Bytes bytes(static_cast<size_t>(size));
        std::ifstream in(path, std::ios::binary);
        Require(bool(in), "Cannot open file: " + path.string());
        if (size)
            in.read(reinterpret_cast<char *>(bytes.data()), size);
        Require(bool(in) || size == 0, "Incomplete file read");
        return bytes;
    }
    static Bytes ReadPart(const std::filesystem::path &path, uint64_t at, size_t n)
    {
        Require(n <= TextLimit && Range(at, n, std::filesystem::file_size(path)), "Stream text exceeds source bounds");
        Bytes bytes(n);
        std::ifstream in(path, std::ios::binary);
        in.seekg(at);
        if (n)
            in.read(reinterpret_cast<char *>(bytes.data()), n);
        Require(bool(in), "Cannot read stream payload");
        return bytes;
    }
    static bool Overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) { return a < b + m && b < a + n; }
    bool HeaderOverlap(size_t at, size_t size, uint64_t exceptGuid = 0, bool hasException = false) const
    {
        auto end = std::lower_bound(headerSpans.begin(), headerSpans.end(), at + size,
                                    [](const HeaderSpan &span, size_t limit) { return span.begin < limit; });
        while (end != headerSpans.begin())
        {
            --end;
            if (end->prefixEnd <= at)
                break;
            if (end->end > at && (!hasException || assets[end->owner].guid != exceptGuid))
                return true;
        }
        return false;
    }
    void OwnedRange(const PakAsset_v8_t &owner, size_t at, size_t size, size_t ownerPointer) const
    {
        Require(Range(at, size, End(at)), "Owned value range exceeds page");
        for (auto it = targetSources.lower_bound(at); it != targetSources.end() && it->first < at + size; ++it)
            for (auto location : it->second)
                Require(location == ownerPointer || (location >= at && Range(location, 8, at + size)),
                        "Foreign pointer aliases editable value buffer");
        // Descriptor references are not relocation-table entries.
        const auto head = headerStarts.lower_bound(at);
        Require(head == headerStarts.end() || head->first >= at + size, "Asset header aliases editable value buffer");
        for (auto cpu = cpuTargets.lower_bound(at); cpu != cpuTargets.end() && cpu->first < at + size; ++cpu)
            Require(assets[cpu->second].guid == owner.guid && cpu->first == at,
                    "Asset CPU descriptor aliases editable value buffer");
    }
    static void VerifyCopy(const std::filesystem::path &sourcePath, const std::filesystem::path &targetPath)
    {
        Require(std::filesystem::file_size(sourcePath) == std::filesystem::file_size(targetPath),
                "STARPAK copy size differs");
        std::ifstream left(sourcePath, std::ios::binary), right(targetPath, std::ios::binary);
        Require(bool(left) && bool(right), "Cannot verify STARPAK copy");
        std::vector<char> a(1024 * 1024), b(a.size());
        auto remaining = std::filesystem::file_size(sourcePath);
        while (remaining)
        {
            auto n = static_cast<std::streamsize>(std::min<uint64_t>(remaining, a.size()));
            left.read(a.data(), n);
            right.read(b.data(), n);
            Require(left.gcount() == n && right.gcount() == n && std::equal(a.begin(), a.begin() + n, b.begin()),
                    "STARPAK copy differs from source");
            remaining -= n;
        }
    }
    void Add(const PakAsset_v8_t &asset, const std::string &label, size_t offset, size_t size, Encoding encoding,
             int stream = -1)
    {
        if (stream < 0)
        {
            Require(Range(offset, size, End(offset)), "Editable range exceeds page");
            auto protectedAt = std::lower_bound(protectedRanges.begin(), protectedRanges.end(), offset,
                                                [](const auto &range, size_t value) { return range.first < value; });
            if (protectedAt != protectedRanges.begin())
            {
                auto previous = std::prev(protectedAt);
                Require(!Overlap(offset, size, previous->first, previous->second),
                        "Editable value overlaps protected metadata");
            }
            Require(protectedAt == protectedRanges.end() ||
                        !Overlap(offset, size, protectedAt->first, protectedAt->second),
                    "Editable value overlaps protected metadata");
            auto target = targetRefs.upper_bound(offset);
            Require(target == targetRefs.end() || target->first >= offset + size,
                    "Editable value contains another referenced target");
        }
        Bytes bytes = stream < 0 ? Bytes(image.begin() + offset, image.begin() + offset + size)
                                 : ReadPart(streams.at(stream).path, offset, size);
        Field field;
        field.streamed = stream >= 0;
        field.assetGuid = asset.guid;
        field.assetName = std::format("{} {:016X}", fourcc(asset.type), asset.guid);
        field.name = label;
        std::string value;
        switch (encoding)
        {
        case Encoding::Bool8:
            field.kind = Kind::Bool;
            value = bytes.at(0) ? "true" : "false";
            break;
        case Encoding::Bool32:
            field.kind = Kind::Bool;
            {
                uint32_t v;
                memcpy(&v, bytes.data(), 4);
                value = v ? "true" : "false";
            }
            break;
        case Encoding::I32: {
            field.kind = Kind::Int;
            int32_t v;
            memcpy(&v, bytes.data(), 4);
            value = std::to_string(v);
            break;
        }
        case Encoding::U64: {
            field.kind = Kind::Int;
            int64_t v;
            memcpy(&v, bytes.data(), 8);
            value = std::to_string(v);
            break;
        }
        case Encoding::F32: {
            field.kind = Kind::Float;
            float v;
            memcpy(&v, bytes.data(), 4);
            Require(std::isfinite(v), "Nonfinite float is preserved but not editable");
            value = std::format("{:.9g}", v);
            break;
        }
        case Encoding::Text:
            field.kind = Kind::String;
            value.assign(reinterpret_cast<char *>(bytes.data()), size - 1);
            field.capacity = value.size();
            break;
        case Encoding::Script: {
            field.kind = Kind::Script;
            size_t length = bytes.size();
            while (length && bytes[length - 1] == 0)
                --length;
            Require(!memchr(bytes.data(), 0, length), "Binary wrapper is not an editable VScript");
            value.assign(reinterpret_cast<char *>(bytes.data()), length);
            field.capacity = length;
            break;
        }
        }
        field.value = value;
        fields.push_back(std::move(field));
        edits.push_back({stream, offset, encoding, bytes, {}, value});
    }
    void Text(const PakAsset_v8_t &asset, const std::string &label, size_t pointer)
    {
        const auto target = Pointer(pointer);
        const auto value = String(target);
        const auto descriptor = cpuTargets.lower_bound(target);
        Require(descriptor == cpuTargets.end() || descriptor->first >= target + value.size() + 1,
                "String aliases an asset CPU descriptor and is retained read-only");
        auto found = targetRefs.find(target);
        Require(found != targetRefs.end() && found->second == 1, "Shared string target is preserved but not editable");
        const auto next = targetRefs.upper_bound(target);
        Require(next == targetRefs.end() || next->first > target + value.size(),
                "String contains another referenced target");
        auto previous = targetRefs.lower_bound(target);
        if (previous != targetRefs.begin())
        {
            --previous;
            if (End(previous->first) == End(target))
                Require(memchr(image.data() + previous->first, 0, target - previous->first) != nullptr,
                        "String is an alias into another referenced string");
        }
        Add(asset, label, target, value.size() + 1, Encoding::Text);
        ConfigureGrowth(fields.size() - 1, asset, pointer, target, value.size() + 1);
    }
    // ST_ASSET stores a visible path and a separate registered precache GUID.
    // GUID slots follow authoring order, not layout-field order. Matching equal
    // old hashes as a multiset is sufficient even when several paths are equal.
    void SettingsAssetReference(const PakAsset_v8_t &asset, const std::string &label, size_t pointer)
    {
        Require(referenceGraphError.empty(), "Asset reference retained read-only: " + referenceGraphError);
        const auto path = PointerString(pointer);
        Require(!path.empty(), "Empty precached asset has no verified active GUID slot; retained read-only");
        const auto hash = rsr::string_to_guid(path.c_str());
        size_t site = SIZE_MAX;
        const auto key = std::make_pair(asset.guid, hash);
        const auto candidates = guidCandidates.find(key);
        if (candidates != guidCandidates.end())
        {
            auto &cursor = guidClaimCursor[key];
            while (cursor < candidates->second.size() && claimedAssetGuidSites.contains(candidates->second[cursor]))
                ++cursor;
            if (cursor < candidates->second.size())
                site = candidates->second[cursor];
        }
        Require(site != SIZE_MAX, "Precached asset path has no matching registered GUID slot; retained read-only");
        Require(guidSiteOwners.at(site) == 1, "Precache GUID slot is shared by dependency records; retained read-only");
        const size_t first = site > 7 ? site - 7 : 0;
        for (auto it = pointerLocations.lower_bound(first); it != pointerLocations.end() && *it < site + 8; ++it)
            Require(!Overlap(site, 8, *it, 8), "Precache GUID overlaps relocation metadata");
        for (auto it = guidLocations.lower_bound(first); it != guidLocations.end() && *it < site + 8; ++it)
            Require(*it == site || !Overlap(site, 8, *it, 8), "Overlapping precache GUID slots");
        Require(!HeaderOverlap(site, 8), "Precache GUID overlaps an asset header");
        auto cpu = cpuTargets.lower_bound(site);
        Require(cpu == cpuTargets.end() || cpu->first >= site + 8, "Precache GUID aliases a CPU descriptor");
        auto target = targetRefs.lower_bound(site);
        Require(target == targetRefs.end() || target->first >= site + 8, "Precache GUID aliases a pointer target");
        Text(asset, label, pointer);
        edits.back().assetGuidSite = site;
        claimedAssetGuidSites.insert(site);
    }
    void InspectReferenceGraph()
    {
        originalLocalDependencies.resize(assets.size());
        originalDependents.resize(assets.size());
        // Count all ownership records, including duplicate registrations, so a
        // selected slot can never silently alter a second asset's reference.
        for (size_t owner = 0; owner < assets.size(); ++owner)
        {
            const auto &asset = assets[owner];
            for (size_t i = 0; i < asset.dependenciesCount; ++i)
            {
                const auto site = guidSites.at(size_t(asset.dependenciesIndex) + i);
                ++guidSiteOwners[site];
                guidCandidates[{asset.guid, Read<uint64_t>(site)}].push_back(site);
                const auto found = byGuid.find(Read<uint64_t>(site));
                if (found != byGuid.end())
                    originalLocalDependencies[owner].insert(found->second);
            }
        }
        try
        {
            std::vector<std::vector<uint32_t>> expected(assets.size());
            std::vector<uint8_t> tableOwners(header.numDependencies);
            for (size_t owner = 0; owner < assets.size(); ++owner)
            {
                const auto &asset = assets[owner];
                Require(originalLocalDependencies[owner].size() < std::numeric_limits<uint16_t>::max() &&
                            asset.remainingDependencyCount == originalLocalDependencies[owner].size() + 1,
                        "Original dependency counter differs from registered local references");
                for (auto target : originalLocalDependencies[owner])
                    expected[target].push_back(static_cast<uint32_t>(owner));
                auto &actual = originalDependents[owner];
                actual.reserve(asset.dependentsCount);
                for (size_t i = 0; i < size_t(asset.dependentsCount); ++i)
                {
                    const size_t index = size_t(asset.dependentsIndex) + i;
                    Require(!tableOwners[index]++, "Original reverse dependency slices overlap");
                    actual.push_back(Read<uint32_t>(dependentTable + index * 4));
                }
            }
            Require(std::all_of(tableOwners.begin(), tableOwners.end(), [](uint8_t count) { return count == 1; }),
                    "Original reverse dependency table contains unowned entries");
            for (size_t target = 0; target < assets.size(); ++target)
            {
                auto actual = originalDependents[target];
                std::sort(actual.begin(), actual.end());
                Require(actual == expected[target],
                        "Original reverse dependency graph differs from registered local references");
            }
        }
        catch (const std::exception &e)
        {
            referenceGraphError = e.what();
        }
    }
    void Tree(const PakAsset_v8_t &asset, size_t node, const std::string &parent, std::set<size_t> &visited, int depth)
    {
        Require(visited.insert(node).second, "Cyclic config tree");
        Require(Range(node, 48, End(node)), "Truncated config tree");
        const auto path = parent + PointerString(node) + "/";
        const auto count = Read<uint16_t>(node + 12), children = Read<uint16_t>(node + 14);
        if (count)
        {
            auto kv = Pointer(node + 16, size_t(count) * 24);
            Require(targetRefs[kv] == 1, "Shared config values retained read-only");
            OwnedRange(asset, kv, size_t(count) * 24, node + 16);
            for (size_t i = 0; i < count; ++i)
            {
                auto entry = kv + i * 24;
                const auto key = path + PointerString(entry);
                switch (Read<uint32_t>(entry + 12))
                {
                case 0:
                    Add(asset, key, entry + 16, 8, Encoding::U64);
                    break;
                case 1:
                    Add(asset, key, entry + 16, 4, Encoding::F32);
                    break;
                case 2:
                    try
                    {
                        Text(asset, key, entry + 16);
                    }
                    catch (const std::exception &e)
                    {
                        notes.push_back(key + ": " + e.what());
                    }
                    break;
                default:
                    notes.push_back(key + ": unknown config value preserved");
                    break;
                }
            }
        }
        if (children)
        {
            auto data = Pointer(node + 24, size_t(children) * 48);
            Require(targetRefs[data] == 1, "Shared config children retained read-only");
            OwnedRange(asset, data, size_t(children) * 48, node + 24);
            for (size_t i = 0; i < children; ++i)
                Tree(asset, data + i * 48, path, visited, depth + 1);
        }
    }
    // DTBL column records exist in 2 layouts: {name ptr, type i32, offset i32} (16 bytes) and the same
    // record with 8 more bytes after the name pointer (24 bytes). The layout is read from the package itself:
    // a candidate is valid only if every record's name is a relocated pointer, its type/offset words are not
    // relocations, the type is a known DTBL cell type and the cell fits the declared row stride.
    static constexpr size_t DatatableColumnLayouts[] = {16, 24};
    bool DatatableColumnLayoutFits(const PakAsset_v8_t &asset, size_t head, size_t cols, int32_t stride,
                                   size_t columnSize) const
    {
        try
        {
            const auto column = Pointer(head + 8, cols * columnSize);
            for (size_t c = 0; c < cols; ++c)
            {
                const auto entry = column + c * columnSize;
                if (!pointerLocations.contains(entry) || pointerLocations.contains(entry + columnSize - 8))
                    return false;
                const auto type = Read<int32_t>(entry + columnSize - 8), offset = Read<int32_t>(entry + columnSize - 4);
                const size_t sizes[] = {asset.version ? 4u : 1u, 4, 4, 12, 8, 8, 8};
                if (type < 0 || type >= int32_t(std::size(sizes)) || offset < 0 ||
                    !Range(uint64_t(offset), sizes[type], uint64_t(stride)))
                    return false;
            }
            return true;
        }
        catch (const std::exception &)
        {
            return false;
        }
    }
    size_t DatatableColumnSize(const PakAsset_v8_t &asset, size_t head, size_t cols, int32_t stride) const
    {
        size_t chosen = 0, matches = 0;
        for (const auto size : DatatableColumnLayouts)
            if ((asset.version == 1 || size == DatatableColumnLayouts[0]) &&
                DatatableColumnLayoutFits(asset, head, cols, stride, size))
            {
                chosen = size;
                ++matches;
            }
        Require(matches == 1, matches ? "Ambiguous datatable column layout" : "Unrecognized datatable column layout");
        return chosen;
    }
    void Datatable(const PakAsset_v8_t &asset, size_t head)
    {
        Require(asset.version <= 1 && asset.headerStructSize == (asset.version ? 40u : 32u),
                "Unsupported datatable layout");
        const auto cols = Read<int32_t>(head), rows = Read<int32_t>(head + 4),
                   stride = Read<int32_t>(head + (asset.version ? 32 : 24));
        Require(cols > 0 && rows >= 0 && stride > 0, "Invalid datatable dimensions");
        const size_t columnSize = DatatableColumnSize(asset, head, size_t(cols), stride);
        auto column = Pointer(head + 8, size_t(cols) * columnSize);
        if (!rows)
            return;
        auto data = Pointer(head + 16, size_t(rows) * stride);
        Require(targetRefs[data] == 1, "Shared datatable rows retained read-only");
        OwnedRange(asset, data, size_t(rows) * stride, head + 16);
        for (int c = 0; c < cols; ++c)
        {
            auto entry = column + c * columnSize;
            auto name = PointerString(entry);
            auto type = Read<int32_t>(entry + columnSize - 8), offset = Read<int32_t>(entry + columnSize - 4);
            const size_t sizes[] = {asset.version ? 4u : 1u, 4, 4, 12, 8, 8, 8};
            Require(type >= 0 && type <= 6 && offset >= 0 && Range(offset, sizes[type], stride),
                    "Invalid datatable column");
            for (int r = 0; r < rows; ++r)
            {
                auto at = data + size_t(r) * stride + offset;
                auto label = std::format("row[{}]/{}", r, name);
                if (type == 0)
                    Add(asset, label, at, asset.version ? 4u : 1u, asset.version ? Encoding::Bool32 : Encoding::Bool8);
                else if (type == 1)
                    Add(asset, label, at, 4, Encoding::I32);
                else if (type == 2)
                    Add(asset, label, at, 4, Encoding::F32);
                else if (type == 3)
                    for (int k = 0; k < 3; ++k)
                        Add(asset, label + "." + "xyz"[k], at + k * 4, 4, Encoding::F32);
                else if (type == 4)
                    try
                    {
                        Text(asset, label, at);
                    }
                    catch (const std::exception &e)
                    {
                        notes.push_back(label + ": " + e.what());
                    }
                else if (r == 0)
                    notes.push_back(label + ": asset-reference strings remain read-only");
            }
        }
    }
    void SettingsFields(const PakAsset_v8_t &asset, size_t layout, size_t values, size_t valueBegin, size_t valueEnd,
                        const std::string &prefix, int depth)
    {
        Require(depth < 16 && Range(layout, StltProfile::headerBytes, End(layout)), "Invalid settings sublayout");
        auto buckets = Read<uint32_t>(layout + 24), count = Read<uint32_t>(layout + 28);
        Require(count <= buckets && buckets <= 65536, "Invalid settings field map");
        if (!count)
            return;
        auto data = Pointer(layout + 8, size_t(buckets) * 8), map = Pointer(layout + 16, size_t(count) * 4),
             strings = Pointer(layout + 56);
        for (size_t i = 0; i < count; ++i)
        {
            auto bucket = Read<uint16_t>(map + i * 4);
            Require(bucket < buckets, "Settings bucket outside layout");
            auto field = data + bucket * 8;
            auto type = Read<uint16_t>(field), nameOffset = Read<uint16_t>(field + 2);
            auto packed = Read<uint32_t>(field + 4);
            auto offset = packed & 0xffffff, sub = packed >> 24;
            Require(Range(strings, size_t(nameOffset) + 1, End(strings)), "Settings name offset leaves string page");
            const auto name = prefix + String(strings + nameOffset);
            Require(Range(values, offset, valueEnd), "Settings value offset outside buffer");
            auto at = values + offset;
            size_t width = type == 0                ? 1
                           : type == 1 || type == 2 ? 4
                           : type == 3              ? 8
                           : type == 4              ? 12
                           : type == 8              ? 0
                                                    : 8;
            Require(Range(at, width, valueEnd), "Settings value exceeds original value buffer");
            if (type == 0)
                Add(asset, name, at, 1, Encoding::Bool8);
            else if (type == 1)
                Add(asset, name, at, 4, Encoding::I32);
            else if (type >= 2 && type <= 4)
            {
                int components = type == 2 ? 1 : type == 3 ? 2 : 3;
                for (int k = 0; k < components; ++k)
                    Add(asset, components == 1 ? name : name + "." + "xyz"[k], at + k * 4, 4, Encoding::F32);
            }
            else if (type == 5 || type == 6 || type == 7)
                try
                {
                    if (type == 6)
                        SettingsAssetReference(asset, name, at);
                    else
                        Text(asset, name, at);
                }
                catch (const std::exception &e)
                {
                    notes.push_back(name + ": " + e.what());
                }
            else if (type == 8 || type == 9)
            {
                auto sublayout =
                    Pointer(layout + 64, size_t(sub + 1) * StltProfile::headerBytes) + sub * StltProfile::headerBytes;
                auto stride = Read<uint32_t>(sublayout + 48);
                uint32_t n = Read<uint32_t>(sublayout + 44);
                size_t base = at;
                if (type == 9)
                {
                    n = Read<uint32_t>(at);
                    if (n)
                    {
                        const auto relative = Read<int32_t>(at + 4);
                        if (relative < 0)
                        {
                            const uint64_t delta = uint64_t(-int64_t(relative));
                            Require(values >= valueBegin && delta <= values - valueBegin,
                                    "Dynamic settings array precedes original value buffer");
                            base = values - size_t(delta);
                        }
                        else
                        {
                            Require(Range(values, uint32_t(relative), valueEnd),
                                    "Dynamic settings array offset invalid");
                            base = values + uint32_t(relative);
                        }
                    }
                }
                Require((stride || !n) && base >= valueBegin && Range(base, uint64_t(n) * stride, valueEnd),
                        "Invalid settings array extent");
                for (uint32_t j = 0; j < n; ++j)
                    SettingsFields(asset, sublayout, base + j * stride, valueBegin, valueEnd,
                                   name + std::format("[{}]/", j), depth + 1);
            }
            else
                notes.push_back(name + ": reference/unsupported settings value remains read-only");
        }
    }
    // Editable STGS/STLT layouts: the header sizes are the on-disk struct sizes of these asset versions.
    struct StgsProfile
    {
        static constexpr uint32_t version = 1, headerBytes = 72;
    };
    struct StltProfile
    {
        static constexpr uint32_t version = 0, headerBytes = 72;
    };
    void SettingsAsset(const PakAsset_v8_t &asset, size_t head)
    {
        Require(asset.version == StgsProfile::version && asset.headerStructSize == StgsProfile::headerBytes,
                "Only STGS v1 72-byte headers admitted");
        auto guid = Read<uint64_t>(head);
        auto found = byGuid.find(guid);
        Require(found != byGuid.end(),
                "Settings layout is external; open a package containing its STLT before editing");
        auto layout = assets[found->second];
        Require(layout.type == static_cast<uint32_t>(AssetType_t::STLT) && layout.version == StltProfile::version &&
                    layout.headerStructSize == StltProfile::headerBytes,
                "Unsupported linked settings layout");
        auto size = Read<int32_t>(head + 56);
        Require(size > 0, "Empty settings value buffer");
        auto data = Pointer(head + 8, size);
        Require(targetRefs[data] == 1, "Shared settings value buffer retained read-only");
        OwnedRange(asset, data, size, head + 8);
        SettingsFields(asset, PageRange(layout.headPagePtr, StltProfile::headerBytes), data, data, data + size, "", 0);
    }
    size_t AddStream(const std::string &reference)
    {
        auto normalized = reference;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        auto name = std::filesystem::path(normalized).filename();
        Require(!name.empty() && name != "." && name != "..", "Invalid STARPAK reference");
        auto path = source.parent_path() / name;
        for (size_t i = 0; i < streams.size(); ++i)
        {
            std::error_code ec;
            if (streams[i].path == path || std::filesystem::equivalent(streams[i].path, path, ec))
            {
                if (_wcsicmp(streams[i].path.filename().c_str(), path.filename().c_str()) != 0)
                    streams[i].aliasConflict = true;
                return i;
            }
        }
        Stream stream;
        stream.path = path;
        if (std::filesystem::is_regular_file(path))
        {
            stream.size = std::filesystem::file_size(path);
            stream.time = std::filesystem::last_write_time(path);
            Require(stream.size >= 4104 && stream.size <= uint64_t(std::numeric_limits<int64_t>::max()),
                    "Truncated or excessive STARPAK");
            {
                auto countBytes = ReadPart(path, stream.size - 8, 8);
                uint64_t count;
                memcpy(&count, countBytes.data(), 8);
                Require(count <= (stream.size - 4104) / 16, "Invalid STARPAK footer");
                auto tableStart = stream.size - 8 - count * 16;
                std::ifstream in(path, std::ios::binary);
                in.seekg(tableStart);
                for (uint64_t i = 0; i < count; ++i)
                {
                    uint64_t entry[2];
                    in.read(reinterpret_cast<char *>(entry), 16);
                    Require(bool(in) && entry[0] >= 4096 && Range(entry[0], entry[1], tableStart),
                            "Invalid STARPAK entry");
                    Require(stream.entries.emplace(entry[0], entry[1]).second, "Duplicate STARPAK offset");
                    stream.footerEntries.emplace_back(entry[0], entry[1]);
                }
                uint64_t end = 4096;
                for (const auto &[at, size] : stream.entries)
                {
                    Require(at >= end, "Overlapping STARPAK entries");
                    end = at + size;
                }
            }
        }
        else
            notes.push_back("Missing STARPAK: " + path.string() + " (save requires all referenced streams)");
        streams.push_back(std::move(stream));
        return streams.size() - 1;
    }
    void Wrap(const PakAsset_v8_t &asset, size_t head)
    {
        Require(asset.version == 7 && asset.headerStructSize == 40, "Only path-identified WRAP v7 VScripts admitted");
        auto path = PointerString(head);
        auto pathSize = Read<uint16_t>(head + 28);
        Require(pathSize <= path.size(), "Invalid wrapped path length");
        path.resize(pathSize);
        auto ext = std::filesystem::path(path).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext != ".nut" && ext != ".gnut")
            return;
        auto compressed = Read<uint32_t>(head + 20), size = Read<uint32_t>(head + 24);
        auto flags = Read<uint16_t>(head + 34);
        Require(size > 0 && size <= TextLimit, "VScript exceeds editor text limit");
        Require(!((flags & 1) && compressed < size),
                "Oodle-compressed VScript retained read-only; encoder not implemented");
        if (flags & 16)
        {
            Require(asset.starpakOffset == -1 || asset.optStarpakOffset == -1,
                    "Dual mandatory/optional VScript payloads are retained read-only");
            auto offset = asset.starpakOffset;
            const auto *paths = &mandatory;
            if (offset == -1)
            {
                offset = asset.optStarpakOffset;
                paths = &optional;
            }
            Require(offset >= 0 && size_t(offset & 4095) < paths->size(), "VScript has no matching stream reference");
            auto index = paths->at(offset & 4095);
            auto &stream = streams[index];
            auto entry = uint64_t(offset) & ~uint64_t(4095);
            auto found = stream.entries.find(entry);
            Require(found != stream.entries.end(), "VScript STARPAK entry missing");
            const auto ownership = streamOwners.find({index, entry});
            Require(ownership != streamOwners.end() && ownership->second == 1,
                    "Shared streamed VScript retained read-only");
            Require(compressed >= size && Range(compressed - size, size, found->second),
                    "VScript exceeds stream entry");
            Add(asset, "VScript: " + path, entry + compressed - size, size, Encoding::Script, int(index));
            auto &edit = edits.back();
            if ((flags & 17) == 17 && compressed == size + 2 &&
                (asset.starpakOffset == -1 || asset.optStarpakOffset == -1) && !stream.aliasConflict &&
                edit.original.size() < TextLimit && fields.back().capacity < MaximumTextBytes() &&
                CanWriteKnown(asset, head + 20, 8, SIZE_MAX, false))
            {
                const auto identity = ReadPart(stream.path, 0, 8);
                uint32_t magic = 0, version = 0;
                memcpy(&magic, identity.data(), 4);
                memcpy(&version, identity.data() + 4, 4);
                if (magic == 0x6b505253 && version == 1)
                {
                    edit.scriptHead = head;
                    edit.scriptDelta = 2;
                    edit.prefix = ReadPart(stream.path, entry, 2);
                    edit.streamEntry = entry;
                    edit.streamOptional = paths == &optional;
                    fields.back().growable = true;
                }
            }
        }
        else
        {
            size_t skip = (flags & 5) == 5 ? 2 : 0;
            auto data = Pointer(head + 8, size + skip);
            Require(targetRefs[data] == 1, "Shared inline VScript retained read-only");
            OwnedRange(asset, data, size + skip, head + 8);
            Add(asset, "VScript: " + path, data + skip, size, Encoding::Script);
            if (skip == 2 && compressed == size + 2)
                ConfigureGrowth(fields.size() - 1, asset, head + 8, data, size + skip, head, skip, compressed - size);
        }
    }
    void Parse()
    {
        header = Read<PakHdr_v8_t>(0);
        Require(header.patchCount == 0, "Internal editor image must be reconstructed before field parsing");
        Require(!header.unkDataSize_74 && !header.unkDataSize_78, "Unknown auxiliary package sections not admitted");
        uint64_t embeddedOffset = 0, embeddedSize = 0;
        memcpy(&embeddedOffset, header.gap_20, 8);
        memcpy(&embeddedSize, header.gap_38, 8);
        Require(!embeddedOffset && !embeddedSize, "Embedded STARPAKs are not admitted");
        Require(header.numSegments > 0 && header.numSegments <= 20 && header.numPages > 0 && header.numPointers >= 0 &&
                    header.numAssets >= 0 && header.numGuidRefs >= 0 && header.numDependencies >= 0 &&
                    header.numExternalAssetRefs >= 0 && header.externalAssetRefsSize >= 0 &&
                    header.streamingFilesBufSize >= 0 && header.optStreamingFilesBufSize >= 0,
                "Invalid package counts");
        size_t cursor = 128;
        auto strings = [&](size_t length, std::vector<size_t> &refs) {
            Require(Range(cursor, length, image.size()), "Invalid stream paths section");
            size_t end = cursor + length;
            while (cursor < end)
            {
                if (image[cursor] == 0)
                {
                    Require(std::all_of(image.begin() + cursor, image.begin() + end, [](uint8_t b) { return b == 0; }),
                            "Nonzero data after stream path padding");
                    cursor = end;
                    break;
                }
                auto zero = static_cast<const uint8_t *>(memchr(image.data() + cursor, 0, end - cursor));
                Require(zero, "Unterminated STARPAK reference");
                std::string path(reinterpret_cast<const char *>(image.data() + cursor), zero - (image.data() + cursor));
                refs.push_back(AddStream(path));
                cursor = size_t(zero - image.data()) + 1;
            }
            Require(refs.size() <= 4, "Too many stream handles for S3");
        };
        strings(header.streamingFilesBufSize, mandatory);
        strings(header.optStreamingFilesBufSize, optional);
        auto take = [&](uint64_t count, size_t stride) {
            Require(count <= (image.size() - std::min(cursor, image.size())) / stride &&
                        Range(cursor, count * stride, image.size()),
                    "Metadata count exceeds package");
            size_t at = cursor;
            cursor += size_t(count) * stride;
            return at;
        };
        auto segmentsAt = take(header.numSegments, 16), pagesAt = take(header.numPages, 12),
             pointersAt = take(header.numPointers, 8), assetsAt = take(header.numAssets, 80),
             guidsAt = take(header.numGuidRefs, 8), dependentsAt = take(header.numDependencies, 4);
        segmentTable = segmentsAt;
        pageTable = pagesAt;
        assetTable = assetsAt;
        guidTable = guidsAt;
        dependentTable = dependentsAt;
        take(header.numExternalAssetRefs, 4);
        take(header.externalAssetRefsSize, 1);
        for (size_t i = 0; i < header.numPages; ++i)
        {
            auto p = Read<PakPageHdr_t>(pagesAt + i * 12);
            Require(p.segment >= 0 && p.segment < header.numSegments && p.align > 0 && (p.align & (p.align - 1)) == 0 &&
                        Range(cursor, p.size, image.size()),
                    "Invalid page descriptor");
            pages.push_back({cursor, p.size});
            cursor += p.size;
        }
        Require(cursor == image.size(), "Uncharacterized trailing package data");
        std::vector<uint64_t> segmentUsed(header.numSegments);
        for (size_t i = 0; i < header.numPages; ++i)
        {
            auto p = Read<PakPageHdr_t>(pagesAt + i * 12);
            auto &used = segmentUsed[p.segment];
            used = (used + uint64_t(p.align) - 1) & ~(uint64_t(p.align) - 1);
            used += p.size;
            Require(used <= Limit, "Excessive segment runtime allocation");
        }
        for (size_t i = 0; i < header.numSegments; ++i)
        {
            auto s = Read<PakSegmentHdr_t>(segmentsAt + i * 16);
            Require(s.size >= 0 && uint64_t(s.size) >= segmentUsed[i] && uint64_t(s.size) <= Limit && s.align > 0 &&
                        (s.align & (s.align - 1)) == 0,
                    "Invalid segment descriptor/allocation size");
        }
        for (int i = 0; i < header.numPointers; ++i)
        {
            auto location = PageRange(Read<PagePtr_t>(pointersAt + i * 8), 8);
            Require(pointerLocations.insert(location).second, "Duplicate relocation location");
            protectedRanges.push_back({location, 8});
            auto target = Read<PagePtr_t>(location);
            if (target.index == -1 && target.offset == 0)
                continue;
            auto dest = PageRange(target, 1);
            ++targetRefs[dest];
            targetSources[dest].push_back(location);
        }
        for (int i = 0; i < header.numGuidRefs; ++i)
        {
            auto location = PageRange(Read<PagePtr_t>(guidsAt + i * 8), 8);
            guidSites.push_back(location);
            guidLocations.insert(location);
            protectedRanges.push_back({location, 8});
        }
        for (int i = 0; i < header.numAssets; ++i)
        {
            auto a = Read<PakAsset_v8_t>(assetsAt + i * 80);
            Require(byGuid.emplace(a.guid, assets.size()).second, "Duplicate asset GUID");
            PageRange(a.headPagePtr, a.headerStructSize);
            if (!(a.dataPagePtr.index == -1 || a.dataPagePtr.offset == -1))
                PageRange(a.dataPagePtr, 1);
            Require(a.pageEnd <= pages.size() && a.dependentsCount >= 0 &&
                        Range(a.dependentsIndex, a.dependentsCount, header.numDependencies) &&
                        Range(a.dependenciesIndex, a.dependenciesCount, header.numGuidRefs),
                    "Asset metadata exceeds package tables");
            assets.push_back(a);
        }
        for (size_t i = 0; i < assets.size(); ++i)
        {
            const auto cpu = assets[i].dataPagePtr;
            if (cpu.index != -1 && cpu.offset != -1)
                cpuTargets.emplace(PageRange(cpu, 1), i);
            const auto start = PageRange(assets[i].headPagePtr, assets[i].headerStructSize);
            headerStarts.emplace(start, i);
            headerSpans.push_back({start, start + assets[i].headerStructSize, i, 0});
        }
        std::sort(headerSpans.begin(), headerSpans.end(),
                  [](const HeaderSpan &a, const HeaderSpan &b) { return a.begin < b.begin; });
        size_t maximumEnd = 0;
        for (auto &span : headerSpans)
        {
            maximumEnd = std::max(maximumEnd, span.end);
            span.prefixEnd = maximumEnd;
        }
        for (const auto &asset : assets)
        {
            const auto registerStream = [&](int64_t encoded, const std::vector<size_t> &refs) {
                if (encoded < 0)
                    return;
                const auto handle = size_t(uint64_t(encoded) & 4095);
                if (handle < refs.size())
                    ++streamOwners[{refs[handle], uint64_t(encoded) & ~uint64_t(4095)}];
            };
            registerStream(asset.starpakOffset, mandatory);
            registerStream(asset.optStarpakOffset, optional);
        }
        for (const auto &a : assets)
            protectedRanges.push_back({PageRange(a.headPagePtr, a.headerStructSize), a.headerStructSize});
        std::sort(protectedRanges.begin(), protectedRanges.end());
        std::vector<std::pair<size_t, size_t>> merged;
        for (const auto &p : protectedRanges)
            if (!merged.empty() && p.first <= merged.back().first + merged.back().second)
                merged.back().second =
                    std::max(merged.back().first + merged.back().second, p.first + p.second) - merged.back().first;
            else
                merged.push_back(p);
        protectedRanges = std::move(merged);
        for (int i = 0; i < header.numDependencies; ++i)
        {
            auto index = Read<int32_t>(dependentsAt + i * 4);
            Require(index >= 0 && size_t(index) < assets.size(), "Dependent asset index invalid");
        }
        InspectReferenceGraph();
        for (const auto &asset : assets)
        {
            auto before = fields.size();
            try
            {
                auto head = PageRange(asset.headPagePtr, asset.headerStructSize);
                switch (static_cast<AssetType_t>(asset.type))
                {
                case AssetType_t::WEPN:
                case AssetType_t::IMPA: {
                    Require(asset.version == 1 && asset.headerStructSize == 32, "Unsupported config/impact layout");
                    std::set<size_t> visited;
                    auto root = Pointer(head + 8, 48);
                    Require(targetRefs[root] == 1, "Shared config root retained read-only");
                    Tree(asset, root, "", visited, 0);
                    break;
                }
                case AssetType_t::STGS:
                    SettingsAsset(asset, head);
                    break;
                case AssetType_t::DTBL:
                    Datatable(asset, head);
                    break;
                case AssetType_t::WRAP:
                    Wrap(asset, head);
                    break;
                default:
                    break;
                }
                std::string display;
                try
                {
                    if (asset.type == static_cast<uint32_t>(AssetType_t::STGS))
                        display = PointerString(head + 16);
                    else if (asset.type == static_cast<uint32_t>(AssetType_t::WEPN) ||
                             asset.type == static_cast<uint32_t>(AssetType_t::IMPA) ||
                             asset.type == static_cast<uint32_t>(AssetType_t::WRAP))
                        display = PointerString(head);
                }
                catch (...)
                {
                }
                if (!display.empty())
                    for (size_t i = before; i < fields.size(); ++i)
                        fields[i].assetName = display;
            }
            catch (const std::exception &e)
            {
                fields.resize(before);
                edits.resize(before);
                notes.push_back(std::format("{} {:016X}: {}", fourcc(asset.type), asset.guid, e.what()));
            }
        }
        // Refuse aliased editable ranges rather than silently editing another asset.
        std::map<std::pair<int, uint64_t>, size_t> ranges;
        std::set<size_t> aliased;
        for (size_t i = 0; i < edits.size(); ++i)
        {
            const auto &e = edits[i];
            auto key = std::make_pair(e.stream, e.offset);
            auto [it, inserted] = ranges.emplace(key, i);
            if (!inserted)
            {
                aliased.insert(i);
                aliased.insert(it->second);
            }
        }
        int currentStream = -2;
        uint64_t rangeEnd = 0;
        size_t endOwner = 0;
        for (const auto &[key, index] : ranges)
        {
            const auto &e = edits[index];
            if (e.stream == currentStream && e.offset < rangeEnd)
            {
                aliased.insert(index);
                aliased.insert(endOwner);
            }
            if (e.stream != currentStream || e.offset + e.original.size() > rangeEnd)
            {
                currentStream = e.stream;
                rangeEnd = e.offset + e.original.size();
                endOwner = index;
            }
        }
        for (auto i : aliased)
            notes.push_back(fields[i].name + ": shared value range retained read-only");
        // One stable compaction pass over the parallel edit/field arrays instead of an erase per alias.
        size_t keep = 0;
        for (size_t i = 0; i < edits.size(); ++i)
            if (!aliased.contains(i))
            {
                if (keep != i)
                {
                    edits[keep] = std::move(edits[i]);
                    fields[keep] = std::move(fields[i]);
                }
                ++keep;
            }
        edits.erase(edits.begin() + keep, edits.end());
        fields.erase(fields.begin() + keep, fields.end());
    }
    bool CanWriteKnown(const PakAsset_v8_t &owner, size_t at, size_t bytes, size_t permittedPointer = SIZE_MAX,
                       bool checkHeaders = true) const
    {
        const size_t first = at > 7 ? at - 7 : 0;
        for (auto it = guidLocations.lower_bound(first); it != guidLocations.end() && *it < at + bytes; ++it)
            if (Overlap(at, bytes, *it, 8))
                return false;
        for (auto it = pointerLocations.lower_bound(first); it != pointerLocations.end() && *it < at + bytes; ++it)
            if (*it != permittedPointer && Overlap(at, bytes, *it, 8))
                return false;
        for (auto it = cpuTargets.lower_bound(at); it != cpuTargets.end() && it->first < at + bytes; ++it)
            if (assets[it->second].guid != owner.guid || owner.type == static_cast<uint32_t>(AssetType_t::WRAP))
                return false;
        if (checkHeaders && HeaderOverlap(at, bytes, owner.guid, true))
            return false;
        return true;
    }
    // Reusing only the last CPU segment, without changing its alignment, keeps
    // all existing CPU-collection-relative page positions unchanged.
    int GrowthSegment() const
    {
        if (growthSegmentCache != -2)
            return growthSegmentCache;
        int candidate = -1;
        for (size_t i = 0; i < header.numSegments; ++i)
            if ((Read<PakSegmentHdr_t>(segmentTable + i * 16).flags & SF_CPU) != 0)
                candidate = static_cast<int>(i);
        if (candidate < 0)
            return growthSegmentCache = -1;
        const auto segment = Read<PakSegmentHdr_t>(segmentTable + size_t(candidate) * 16);
        if (segment.flags != SF_CPU || segment.align < 8)
            return growthSegmentCache = -1;
        for (size_t i = 0; i < pages.size(); ++i)
        {
            auto page = Read<PakPageHdr_t>(pageTable + i * 12);
            if (page.segment == candidate && uint32_t(page.align) > segment.align)
                return growthSegmentCache = -1;
        }
        return growthSegmentCache = candidate;
    }
    void ConfigureGrowth(size_t index, const PakAsset_v8_t &asset, size_t pointer, size_t oldBase, size_t oldSize,
                         size_t scriptHead = SIZE_MAX, size_t prefixSize = 0, uint32_t scriptDelta = 0)
    {
        if (fields[index].capacity >= MaximumTextBytes() || header.numPages == std::numeric_limits<uint16_t>::max() ||
            (GrowthSegment() < 0 && header.numSegments == PAK_MAX_SEGMENTS))
            return;
        if (!CanWriteKnown(asset, pointer, 8, pointer, false) ||
            (scriptHead != SIZE_MAX && !CanWriteKnown(asset, scriptHead + 20, 8, SIZE_MAX, false)))
            return;
        bool moveCpu = false;
        // The payload itself may not cover relocation/GUID/header bytes, including
        // the two-byte permanent WRAP prefix outside the editable source span.
        auto protectedAt = std::lower_bound(protectedRanges.begin(), protectedRanges.end(), oldBase,
                                            [](const auto &range, size_t value) { return range.first < value; });
        if (protectedAt != protectedRanges.begin())
        {
            const auto previous = std::prev(protectedAt);
            if (Overlap(oldBase, oldSize, previous->first, previous->second))
                return;
        }
        if (protectedAt != protectedRanges.end() && Overlap(oldBase, oldSize, protectedAt->first, protectedAt->second))
            return;
        for (auto it = cpuTargets.lower_bound(oldBase); it != cpuTargets.end() && it->first < oldBase + oldSize; ++it)
        {
            const auto &other = assets[it->second];
            if (scriptHead != SIZE_MAX && other.guid == asset.guid && it->first == oldBase)
                moveCpu = true;
            else
                return;
        }
        auto &edit = edits[index];
        edit.growthPointer = pointer;
        edit.scriptHead = scriptHead;
        edit.scriptDelta = scriptDelta;
        edit.moveCpuDescriptor = moveCpu;
        if (prefixSize)
            edit.prefix.assign(image.begin() + oldBase, image.begin() + oldBase + prefixSize);
        fields[index].growable = true;
    }
    static size_t OutputPageCount(const Bytes &bytes)
    {
        const rsr::View view{bytes};
        return view.u16(view.u16(4) == 7 ? 60 : 78);
    }
    static uint64_t StreamAlign(uint64_t size)
    {
        constexpr auto maximum = uint64_t(std::numeric_limits<int64_t>::max());
        Require(size <= maximum - 4095, "STARPAK alignment exceeds signed file offsets");
        return (size + 4095) & ~uint64_t(4095);
    }
    std::vector<StreamPlan> BuildStreamPlans() const
    {
        std::vector<StreamPlan> plans(streams.size());
        for (size_t i = 0; i < streams.size(); ++i)
            plans[i].size = streams[i].size;
        for (size_t i = 0; i < edits.size(); ++i)
        {
            const auto &edit = edits[i];
            if (!Changed(i) || edit.stream < 0 || edit.replacement.size() <= edit.original.size())
                continue;
            Require(fields[i].growable && edit.streamEntry != UINT64_MAX && edit.scriptHead != SIZE_MAX &&
                        edit.prefix.size() == 2,
                    "Stream growth has no verified owner");
            const auto &owner = assets[byGuid.at(fields[i].assetGuid)];
            Require(CanWriteKnown(owner, edit.scriptHead + 20, 8),
                    "Stream growth metadata aliases another asset/reference");
            auto &plan = plans.at(edit.stream);
            const auto offset = StreamAlign(plan.size),
                       payload = uint64_t(edit.prefix.size()) + edit.replacement.size(),
                       allocated = StreamAlign(payload);
            Require(allocated <= uint64_t(std::numeric_limits<int64_t>::max()) - offset,
                    "STARPAK entry end exceeds signed file offsets");
            plan.additions.push_back({i, offset, allocated});
            plan.size = offset + allocated;
        }
        for (size_t i = 0; i < plans.size(); ++i)
        {
            auto &plan = plans[i];
            if (plan.additions.empty())
                continue;
            plan.footer = plan.size;
            const auto count = streams[i].footerEntries.size() + plan.additions.size();
            const uint64_t tableBytes = uint64_t(count) * 16 + 8;
            Require(tableBytes <= uint64_t(std::numeric_limits<int64_t>::max()) - plan.size,
                    "STARPAK footer exceeds signed file offsets");
            plan.size += tableBytes;
        }
        return plans;
    }
    static void WriteZeros(std::fstream &out, uint64_t count)
    {
        const std::array<char, 4096> zeros{};
        while (count)
        {
            const auto chunk = static_cast<std::streamsize>(std::min<uint64_t>(count, zeros.size()));
            out.write(zeros.data(), chunk);
            Require(bool(out), "STARPAK padding write failed");
            count -= chunk;
        }
    }
    void ValidateEditedStreams() const
    {
        for (size_t i = 0; i < edits.size(); ++i)
            if (Changed(i) && edits[i].stream >= 0)
            {
                const auto &edit = edits[i];
                const auto &stream = streams.at(edit.stream);
                Require(ReadPart(stream.path, edit.offset, edit.original.size()) == edit.original,
                        "Streamed VScript source changed since opening");
                if (edit.streamEntry != UINT64_MAX)
                    Require(ReadPart(stream.path, edit.streamEntry, edit.prefix.size()) == edit.prefix,
                            "Streamed VScript prefix changed since opening");
            }
    }
    void WriteStream(const std::filesystem::path &target, size_t streamIndex, const StreamPlan &plan) const
    {
        const auto &stream = streams[streamIndex];
        std::fstream out(target, std::ios::binary | std::ios::in | std::ios::out);
        Require(bool(out), "Cannot open copied STARPAK");
        for (size_t i = 0; i < edits.size(); ++i)
            if (Changed(i) && edits[i].stream == static_cast<int>(streamIndex) &&
                edits[i].replacement.size() <= edits[i].original.size())
            {
                out.seekp(static_cast<std::streamoff>(edits[i].offset));
                out.write(reinterpret_cast<const char *>(edits[i].replacement.data()), edits[i].replacement.size());
                Require(bool(out), "STARPAK fixed patch write failed");
            }
        if (!plan.additions.empty())
        {
            out.seekp(static_cast<std::streamoff>(stream.size));
            Require(bool(out), "Cannot seek STARPAK append position");
            uint64_t cursor = stream.size;
            for (const auto &addition : plan.additions)
            {
                const auto &edit = edits[addition.edit];
                Require(addition.offset >= cursor, "Invalid STARPAK append order");
                WriteZeros(out, addition.offset - cursor);
                out.write(reinterpret_cast<const char *>(edit.prefix.data()), edit.prefix.size());
                out.write(reinterpret_cast<const char *>(edit.replacement.data()), edit.replacement.size());
                Require(bool(out), "STARPAK grown payload write failed");
                WriteZeros(out, addition.size - edit.prefix.size() - edit.replacement.size());
                cursor = addition.offset + addition.size;
            }
            Require(cursor == plan.footer, "STARPAK footer placement differs");
            for (const auto &entry : stream.footerEntries)
            {
                uint64_t values[] = {entry.first, entry.second};
                out.write(reinterpret_cast<const char *>(values), 16);
            }
            for (const auto &addition : plan.additions)
            {
                uint64_t values[] = {addition.offset, addition.size};
                out.write(reinterpret_cast<const char *>(values), 16);
            }
            const uint64_t count = stream.footerEntries.size() + plan.additions.size();
            out.write(reinterpret_cast<const char *>(&count), 8);
        }
        out.flush();
        Require(bool(out), "STARPAK patch flush failed");
        out.close();
        Require(!out.fail(), "STARPAK close failed");
        Require(std::filesystem::file_size(target) == plan.size, "Saved STARPAK size differs");
        for (size_t i = 0; i < edits.size(); ++i)
            if (Changed(i) && edits[i].stream == static_cast<int>(streamIndex) &&
                edits[i].replacement.size() <= edits[i].original.size())
                Require(ReadPart(target, edits[i].offset, edits[i].replacement.size()) == edits[i].replacement,
                        "STARPAK fixed edit readback differs");
        if (plan.additions.empty())
            return;
        // Compare every original byte, allowing only explicitly queued fixed edits.
        std::ifstream originalStream(stream.path, std::ios::binary), saved(target, std::ios::binary);
        Require(bool(originalStream) && bool(saved), "Cannot verify STARPAK preserved prefix");
        Bytes expected(1024 * 1024), actual(expected.size());
        uint64_t position = 0;
        while (position < stream.size)
        {
            const auto count = static_cast<size_t>(std::min<uint64_t>(expected.size(), stream.size - position));
            originalStream.read(reinterpret_cast<char *>(expected.data()), count);
            saved.read(reinterpret_cast<char *>(actual.data()), count);
            Require(originalStream.gcount() == static_cast<std::streamsize>(count) &&
                        saved.gcount() == static_cast<std::streamsize>(count),
                    "Incomplete STARPAK prefix readback");
            for (size_t i = 0; i < edits.size(); ++i)
            {
                const auto &edit = edits[i];
                if (!Changed(i) || edit.stream != static_cast<int>(streamIndex) ||
                    edit.replacement.size() > edit.original.size())
                    continue;
                const auto begin = std::max(position, edit.offset),
                           end = std::min(position + count, edit.offset + edit.replacement.size());
                if (begin < end)
                    std::copy(edit.replacement.begin() + size_t(begin - edit.offset),
                              edit.replacement.begin() + size_t(end - edit.offset),
                              expected.begin() + size_t(begin - position));
            }
            Require(std::equal(expected.begin(), expected.begin() + count, actual.begin()),
                    "Original STARPAK prefix changed outside queued edits");
            position += count;
        }
        for (const auto &addition : plan.additions)
        {
            const auto &edit = edits[addition.edit];
            Require(ReadPart(target, addition.offset, edit.prefix.size()) == edit.prefix &&
                        ReadPart(target, addition.offset + edit.prefix.size(), edit.replacement.size()) ==
                            edit.replacement,
                    "Grown STARPAK payload readback differs");
        }
        saved.clear();
        saved.seekg(static_cast<std::streamoff>(plan.footer));
        Require(bool(saved), "Cannot verify STARPAK footer");
        auto verifyEntry = [&](uint64_t offset, uint64_t size) {
            uint64_t values[2]{};
            saved.read(reinterpret_cast<char *>(values), 16);
            Require(bool(saved) && values[0] == offset && values[1] == size, "STARPAK footer entry differs");
        };
        for (const auto &entry : stream.footerEntries)
            verifyEntry(entry.first, entry.second);
        for (const auto &addition : plan.additions)
            verifyEntry(addition.offset, addition.size);
        uint64_t count = 0;
        saved.read(reinterpret_cast<char *>(&count), 8);
        Require(bool(saved) && count == stream.footerEntries.size() + plan.additions.size(),
                "STARPAK footer count differs");
    }
    void RewriteAssetDependencies(Bytes &output, PakHdr_v8_t &resultHeader,
                                  const std::map<size_t, uint64_t> &replacements) const
    {
        if (replacements.empty())
            return;
        Require(referenceGraphError.empty(), "Cannot rewrite unverified asset dependency graph");
        auto dependencies = originalLocalDependencies;
        std::set<size_t> changedOwners;
        for (size_t owner = 0; owner < assets.size(); ++owner)
        {
            const auto &asset = assets[owner];
            bool changed = false;
            for (size_t i = 0; i < asset.dependenciesCount; ++i)
                changed |= replacements.contains(guidSites.at(size_t(asset.dependenciesIndex) + i));
            if (!changed)
                continue;
            changedOwners.insert(owner);
            dependencies[owner].clear();
            for (size_t i = 0; i < asset.dependenciesCount; ++i)
            {
                const auto site = guidSites.at(size_t(asset.dependenciesIndex) + i);
                const auto replacement = replacements.find(site);
                const auto guid = replacement == replacements.end() ? Read<uint64_t>(site) : replacement->second;
                const auto target = byGuid.find(guid);
                if (target != byGuid.end())
                    dependencies[owner].insert(target->second);
            }
            Require(dependencies[owner].size() < std::numeric_limits<uint16_t>::max(),
                    "Local asset dependency counter overflows");
        }
        if (dependencies == originalLocalDependencies)
            return;
        // Text growth may have inserted segment/page descriptors before these
        // tables. GUID-use table entries remain unchanged page-relative sites.
        const size_t shift = size_t(resultHeader.numSegments - header.numSegments) * 16 +
                             size_t(resultHeader.numPages - header.numPages) * 12;
        const size_t newAssetTable = assetTable + shift, newDependentTable = dependentTable + shift;
        std::vector<std::set<uint32_t>> wanted(assets.size());
        for (size_t owner = 0; owner < dependencies.size(); ++owner)
            for (auto target : dependencies[owner])
                wanted[target].insert(static_cast<uint32_t>(owner));
        Bytes table;
        for (size_t target = 0; target < assets.size(); ++target)
        {
            std::vector<uint32_t> owners;
            // Keep surviving entries in their original order, then append new
            // owners deterministically. Only graph membership has semantics.
            for (auto owner : originalDependents[target])
                if (wanted[target].erase(owner))
                    owners.push_back(owner);
            owners.insert(owners.end(), wanted[target].begin(), wanted[target].end());
            Require(owners.size() <= size_t(std::numeric_limits<int32_t>::max()) &&
                        table.size() / 4 <= size_t(std::numeric_limits<int32_t>::max()) - owners.size(),
                    "Reverse asset dependency table overflows");
            Put(output, newAssetTable + target * 80 + 52, static_cast<uint32_t>(table.size() / 4));
            Put(output, newAssetTable + target * 80 + 60, static_cast<int32_t>(owners.size()));
            for (uint32_t owner : owners)
            {
                const auto start = table.size();
                table.resize(start + 4);
                Put(table, start, owner);
            }
        }
        for (auto owner : changedOwners)
            Put(output, newAssetTable + owner * 80 + 50, static_cast<uint16_t>(dependencies[owner].size() + 1));
        const size_t oldSize = size_t(header.numDependencies) * 4;
        Require(Range(newDependentTable, oldSize, output.size()) && output.size() - oldSize <= Limit &&
                    table.size() <= Limit - (output.size() - oldSize),
                "Rewritten dependency table exceeds package bounds");
        output.erase(output.begin() + newDependentTable, output.begin() + newDependentTable + oldSize);
        output.insert(output.begin() + newDependentTable, table.begin(), table.end());
        resultHeader.numDependencies = static_cast<int32_t>(table.size() / 4);
    }
    Bytes BuildOutput(const std::vector<StreamPlan> &streamPlans) const
    {
        bool imageChanged = false;
        for (size_t i = 0; i < edits.size(); ++i)
            imageChanged |= Changed(i) && edits[i].stream < 0;
        for (const auto &plan : streamPlans)
            imageChanged |= !plan.additions.empty();
        if (!imageChanged)
        {
            Bytes output = chain ? Bytes(image.begin(), image.end()) : original;
            if (ChangeCount() > 0) // Only the text in a STARPAK changed.
                rsr::renew_package_time(output);
            return output;
        }
        Bytes output(image.begin(), image.end());
        Bytes appended;
        std::set<size_t> affected;
        std::map<size_t, uint64_t> assetReferences;
        for (size_t i = 0; i < edits.size(); ++i)
            if (Changed(i) && edits[i].assetGuidSite != SIZE_MAX)
            {
                const auto site = edits[i].assetGuidSite;
                Require(guidSiteOwners.at(site) == 1 && claimedAssetGuidSites.contains(site),
                        "Precache GUID ownership changed");
                const auto guid = rsr::string_to_guid(fields[i].value.c_str());
                Require(guid != 0 && !fields[i].value.empty(),
                        "Clearing an active precache reference is not supported");
                Require(assetReferences.emplace(site, guid).second, "Multiple edits target one precache GUID slot");
                Put(output, site, guid);
            }
        Require(
            header.numPages < std::numeric_limits<uint16_t>::max() ||
                std::none_of(
                    edits.begin(), edits.end(),
                    [](const Edit &edit) { return edit.stream < 0 && edit.replacement.size() > edit.original.size(); }),
            "No page index available for grown text");
        for (size_t i = 0; i < edits.size(); ++i)
            if (Changed(i) && edits[i].stream < 0)
            {
                const auto &edit = edits[i];
                if (edit.replacement.size() <= edit.original.size())
                {
                    std::copy(edit.replacement.begin(), edit.replacement.end(), output.begin() + edit.offset);
                    continue;
                }
                Require(fields[i].growable && edit.growthPointer != SIZE_MAX, "Text growth has no verified owner");
                const auto &owner = assets[byGuid.at(fields[i].assetGuid)];
                Require(CanWriteKnown(owner, edit.growthPointer, 8, edit.growthPointer) &&
                            (edit.scriptHead == SIZE_MAX || CanWriteKnown(owner, edit.scriptHead + 20, 8)),
                        "Growth metadata aliases another asset/reference");
                const auto aligned = appended.empty() ? size_t(0) : (appended.size() + 8) & ~size_t(7);
                Require(aligned <= Limit && edit.prefix.size() + edit.replacement.size() <= Limit - aligned,
                        "Grown text page exceeds editor allocation limit");
                appended.resize(aligned, 0);
                PagePtr_t pointer{};
                pointer.index = header.numPages;
                pointer.offset = static_cast<int>(aligned);
                appended.insert(appended.end(), edit.prefix.begin(), edit.prefix.end());
                appended.insert(appended.end(), edit.replacement.begin(), edit.replacement.end());
                Put(output, edit.growthPointer, pointer);
                const auto assetIndex = byGuid.at(fields[i].assetGuid);
                affected.insert(assetIndex);
                if (edit.scriptHead != SIZE_MAX)
                {
                    Require(edit.replacement.size() <= std::numeric_limits<uint32_t>::max() - edit.scriptDelta,
                            "WRAP size overflow");
                    Put(output, edit.scriptHead + 24, static_cast<uint32_t>(edit.replacement.size()));
                    Put(output, edit.scriptHead + 20,
                        static_cast<uint32_t>(edit.replacement.size() + edit.scriptDelta));
                }
                if (edit.moveCpuDescriptor)
                    Put(output, assetTable + assetIndex * 80 + 24, pointer);
            }
        for (const auto &plan : streamPlans)
            for (const auto &addition : plan.additions)
            {
                const auto &edit = edits[addition.edit];
                const auto assetIndex = byGuid.at(fields[addition.edit].assetGuid);
                const auto &asset = assets[assetIndex];
                const auto encoded = edit.streamOptional ? asset.optStarpakOffset : asset.starpakOffset;
                Require(encoded >= 0, "Missing stream descriptor for grown VScript");
                const auto rewritten = addition.offset | (uint64_t(encoded) & 4095);
                Require(rewritten <= uint64_t(std::numeric_limits<int64_t>::max()), "Encoded STARPAK offset overflows");
                Put(output, assetTable + assetIndex * 80 + (edit.streamOptional ? 40 : 32),
                    static_cast<int64_t>(rewritten));
                Put(output, edit.scriptHead + 24, static_cast<uint32_t>(edit.replacement.size()));
                Put(output, edit.scriptHead + 20, static_cast<uint32_t>(edit.replacement.size() + edit.scriptDelta));
            }
        auto resultHeader = header;
        if (!appended.empty())
        {
            Require(header.numPages < std::numeric_limits<uint16_t>::max(), "No page index available for grown text");
            for (auto index : affected)
                Put(output, assetTable + index * 80 + 48, static_cast<uint16_t>(header.numPages + 1));
            int segmentIndex = GrowthSegment();
            const bool addSegment = segmentIndex < 0;
            if (addSegment)
            {
                Require(header.numSegments < PAK_MAX_SEGMENTS, "No plain CPU segment available for grown text");
                segmentIndex = header.numSegments;
            }
            else
            {
                uint64_t used = 0;
                for (size_t i = 0; i < pages.size(); ++i)
                {
                    const auto page = Read<PakPageHdr_t>(pageTable + i * 12);
                    if (page.segment == segmentIndex)
                    {
                        used = (used + uint64_t(page.align) - 1) & ~(uint64_t(page.align) - 1);
                        used += page.size;
                    }
                }
                used = (used + 7) & ~uint64_t(7);
                Require(used <= Limit && appended.size() <= Limit - used, "Extended CPU segment exceeds editor limit");
                auto segment = Read<PakSegmentHdr_t>(segmentTable + size_t(segmentIndex) * 16);
                segment.size = std::max<int64_t>(segment.size, static_cast<int64_t>(used + appended.size()));
                Put(output, segmentTable + size_t(segmentIndex) * 16, segment);
            }
            Require(appended.size() <= size_t(INT32_MAX), "Grown text page exceeds signed PagePtr offset capacity");
            PakPageHdr_t page{};
            page.segment = segmentIndex;
            page.align = 8;
            page.size = static_cast<uint32_t>(appended.size());
            Bytes pageDescriptor(sizeof(page));
            memcpy(pageDescriptor.data(), &page, sizeof(page));
            const auto pageEnd = pageTable + size_t(header.numPages) * 12;
            output.insert(output.begin() + pageEnd, pageDescriptor.begin(), pageDescriptor.end());
            if (addSegment)
            {
                PakSegmentHdr_t segment{};
                segment.flags = SF_CPU;
                segment.align = 8;
                segment.size = appended.size();
                Bytes descriptor(sizeof(segment));
                memcpy(descriptor.data(), &segment, sizeof(segment));
                output.insert(output.begin() + pageTable, descriptor.begin(), descriptor.end());
                ++resultHeader.numSegments;
            }
            Require(output.size() <= Limit && appended.size() <= Limit - output.size(),
                    "Grown package exceeds editor size limit");
            output.insert(output.end(), appended.begin(), appended.end());
            ++resultHeader.numPages;
        }
        RewriteAssetDependencies(output, resultHeader, assetReferences);
        resultHeader.flags &= ~PAK_HEADER_FLAGS_COMPRESSED;
        resultHeader.cmpSize = resultHeader.dcmpSize = output.size();
        Put(output, 0, resultHeader);
        rsr::renew_package_time(output);
        return output;
    }

  public:
    Document() = default;
    Document(const Document &) = delete;
    Document &operator=(const Document &) = delete;
    Document(Document &&) noexcept = default;
    Document &operator=(Document &&) noexcept = default;
    static constexpr size_t MaximumTextBytes() { return TextLimit - 1; }
    static bool RawSource(const Bytes &bytes)
    {
        Require(bytes.size() >= 128, "Truncated RPAK header");
        Require(bytes.size() <= Limit, "RPAK exceeds editor size limit");
        PakHdr_v8_t hdr;
        memcpy(&hdr, bytes.data(), 128);
        Require(hdr.magic == 0x6b615052 && hdr.version == 8, "Editor requires S3 RPAK v8");
        Require((hdr.cmpSize == int64_t(bytes.size()) ||
                 ((hdr.flags & 0x200) && hdr.cmpSize + 128 == int64_t(bytes.size()))) &&
                    hdr.dcmpSize >= 128 && uint64_t(hdr.dcmpSize) <= Limit,
                "Invalid encoded/decoded RPAK length");
        if (!(hdr.flags & 0x8300))
        {
            Require(hdr.cmpSize == hdr.dcmpSize, "Unsupported raw RPAK flags or size mismatch");
            return true;
        }
        return false;
    }
    static std::vector<uint8_t> DecodeImage(const std::vector<uint8_t> &bytes)
    {
        if (RawSource(bytes))
            return bytes;
        return rsr::decode_rpak_storage(bytes);
    }
    void Open(const std::filesystem::path &path)
    {
        Document next;
        next.source = std::filesystem::weakly_canonical(path);
        next.original = ReadFile(next.source);
        const rsr::View raw{next.original};
        raw.require(0, 88);
        Require(raw.u32(0) == 0x6b615052, "Invalid RPAK signature");
        next.sourceVersion = raw.u16(4);
        Require(next.sourceVersion == 7 || next.sourceVersion == 8, "Editor requires a native v7/v8 RPAK");
        const auto headerSize = next.sourceVersion == 7 ? 88u : 128u;
        raw.require(0, headerSize);
        std::copy_n(next.original.begin(), headerSize, next.sourceHeader.begin());
        next.sourceSha256 = rsr::sha256_hex(next.original);
        const auto patchCount = raw.u16(next.sourceVersion == 7 ? 62 : 80);
        if (patchCount)
        {
            next.chain = rsr::reconstruct_rpak_chain(next.source);
            next.image = next.chain->image;
        }
        else if (next.sourceVersion == 7)
        {
            next.decoded = rsr::normalize_legacy_rpak(next.original).image;
            next.image = next.decoded;
        }
        else if (RawSource(next.original))
            next.image = next.original;
        else
        {
            next.decoded = DecodeImage(next.original);
            next.image = next.decoded;
        }
        next.Parse();
        if (next.chain)
            next.notes.insert(
                next.notes.begin(),
                "Patch-chain editing: all " + std::to_string(next.chain->inputs.size()) +
                    " source identities are retained and rechecked. Saved output is a self-contained standalone RPAK"
                    " in native version " +
                    std::to_string(next.sourceVersion) + "; stream paths and handles are preserved.");
        *this = std::move(next);
    }
    const std::vector<Field> &Fields() const { return fields; }
    std::string OriginalText(size_t i) const { return edits.at(i).originalValue; }
    bool IsAssetReference(size_t i) const { return edits.at(i).assetGuidSite != SIZE_MAX; }
    uint64_t ReferenceGuid(size_t i) const
    {
        const auto &e = edits.at(i);
        Require(e.assetGuidSite != SIZE_MAX, "Field is not a registered asset reference");
        return Changed(i) ? rsr::string_to_guid(fields.at(i).value) : Read<uint64_t>(e.assetGuidSite);
    }
    const std::vector<std::string> &Notes() const { return notes; }
    const std::filesystem::path &Source() const { return source; }
    bool Changed(size_t i) const
    {
        return !edits.at(i).replacement.empty() && edits[i].replacement != edits[i].original;
    }
    size_t ChangeCount() const
    {
        size_t n = 0;
        for (size_t i = 0; i < fields.size(); ++i)
            n += Changed(i);
        return n;
    }
    void Reset(size_t i)
    {
        edits.at(i).replacement.clear();
        fields.at(i).value = edits[i].originalValue;
    }
    void Set(size_t i, const std::string &value)
    {
        auto &e = edits.at(i);
        auto bytes = e.original;
        const auto &field = fields.at(i);
        Require(value.find('\0') == value.npos, "Embedded NUL is not editable text");
        if (value == e.originalValue)
        {
            e.replacement.clear();
            fields[i].value = e.originalValue;
            return;
        }
        if (e.assetGuidSite != SIZE_MAX)
            Require(!value.empty() && rsr::string_to_guid(value.c_str()) != 0,
                    "Clearing an active precache asset reference is not supported; use a nonempty asset path");
        if (e.encoding == Encoding::Text || e.encoding == Encoding::Script)
        {
            if (value.size() > field.capacity)
            {
                Require(value.size() <= MaximumTextBytes(), "Replacement exceeds editor text limit");
                Require(field.growable,
                        "This text allocation cannot grow safely; keep within its original byte capacity");
                const auto &owner = assets[byGuid.at(field.assetGuid)];
                Require((e.stream >= 0 ||
                         (e.growthPointer != SIZE_MAX && CanWriteKnown(owner, e.growthPointer, 8, e.growthPointer))) &&
                            (e.scriptHead == SIZE_MAX || CanWriteKnown(owner, e.scriptHead + 20, 8)),
                        "Growth metadata aliases another asset/reference");
                const size_t trailing = e.encoding == Encoding::Text ? 1 : e.original.size() - field.capacity;
                Require(value.size() <= TextLimit - trailing,
                        "Replacement plus original terminators exceeds text limit");
                bytes.assign(value.begin(), value.end());
                bytes.insert(bytes.end(), trailing, 0);
            }
            else
            {
                std::fill(bytes.begin(), bytes.end(), uint8_t(e.encoding == Encoding::Script ? ' ' : 0));
                memcpy(bytes.data(), value.data(), value.size());
                if (e.encoding == Encoding::Script)
                    for (size_t j = field.capacity; j < bytes.size(); ++j)
                        bytes[j] = e.original[j];
            }
        }
        else if (e.encoding == Encoding::Bool32)
        {
            Require(value == "true" || value == "false" || value == "1" || value == "0",
                    "Boolean must be true/false or 1/0");
            uint32_t v = (value == "true" || value == "1") ? 1 : 0;
            memcpy(bytes.data(), &v, 4);
        }
        else if (e.encoding == Encoding::Bool8)
        {
            Require(value == "true" || value == "false" || value == "1" || value == "0",
                    "Boolean must be true/false or 1/0");
            bytes[0] = (value == "true" || value == "1") ? 1 : 0;
        }
        else if (e.encoding == Encoding::F32)
        {
            float v;
            auto parsed = std::from_chars(value.data(), value.data() + value.size(), v);
            Require(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && std::isfinite(v),
                    "Invalid finite float");
            memcpy(bytes.data(), &v, 4);
        }
        else if (e.encoding == Encoding::I32)
        {
            int32_t v;
            auto parsed = std::from_chars(value.data(), value.data() + value.size(), v);
            Require(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(), "Invalid 32-bit integer");
            memcpy(bytes.data(), &v, 4);
        }
        else
        {
            uint64_t v;
            if (!value.empty() && value[0] == '-')
            {
                int64_t s;
                auto p = std::from_chars(value.data(), value.data() + value.size(), s);
                Require(p.ec == std::errc{} && p.ptr == value.data() + value.size(), "Invalid 64-bit integer");
                v = uint64_t(s);
            }
            else
            {
                auto p = std::from_chars(value.data(), value.data() + value.size(), v);
                Require(p.ec == std::errc{} && p.ptr == value.data() + value.size(), "Invalid 64-bit integer");
            }
            memcpy(bytes.data(), &v, 8);
        }
        e.replacement = std::move(bytes);
        fields[i].value = value;
    }
    void VerifySources() const
    {
        // sourceSha256 was hashed from `original` at open; the byte comparison alone proves the source is unchanged.
        Require(ReadFile(source) == original, "Original package changed since opening; reopen before saving");
        if (chain)
            rsr::verify_rpak_chain_sources(*chain);
    }
    Bytes SerializeOutput(Bytes output) const
    {
        if (sourceVersion == 8 || rsr::View{output}.u16(4) == 7)
            return output;
        rsr::RpakChain standalone;
        standalone.image = std::move(output);
        rsr::ChainInputIdentity identity;
        identity.path = source;
        identity.stored_bytes = original.size();
        identity.sha256 = sourceSha256;
        identity.source_header = sourceHeader;
        standalone.inputs.push_back(std::move(identity));
        return rsr::serialize_flattened_rpak_chain(standalone);
    }
    std::filesystem::path SaveCopy(const std::filesystem::path &directory)
    {
        Require(!source.empty(), "Open an original package first");
        VerifySources();
        for (const auto &stream : streams)
            Require(std::filesystem::is_regular_file(stream.path) &&
                        std::filesystem::file_size(stream.path) == stream.size &&
                        std::filesystem::last_write_time(stream.path) == stream.time,
                    "Referenced STARPAK is absent or changed: " + stream.path.string());
        for (const auto &stream : streams)
            Require(!stream.aliasConflict, "Equivalent STARPAKs with different filenames cannot be saved safely yet");
        ValidateEditedStreams();
        const auto streamPlans = BuildStreamPlans();
        auto output = SerializeOutput(BuildOutput(streamPlans));
        Require(!directory.empty(), "Choose an output folder");
        std::filesystem::create_directories(directory);
        auto parent = std::filesystem::canonical(directory);
        const auto token = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        auto stage = parent / (".rsr-patch-" + token),
             destination = parent / (source.stem().string() + "_patched_" + token);
        Require(!std::filesystem::exists(stage) && !std::filesystem::exists(destination), "Output already exists");
        Require(std::filesystem::create_directory(stage), "Could not create exclusive staging directory");
        rsr::own_scratch(stage);
        try
        {
            auto pakPath = stage / source.filename();
            {
                std::ofstream out(pakPath, std::ios::binary | std::ios::trunc);
                Require(bool(out), "Cannot create output package");
                out.write(reinterpret_cast<const char *>(output.data()), output.size());
                out.flush();
                Require(bool(out), "Output package write failed");
            }
            Require(ReadFile(pakPath) == output, "Saved package readback differs");
            for (size_t s = 0; s < streams.size(); ++s)
            {
                auto target = stage / streams[s].path.filename();
                Require(target.filename() != source.filename(), "Output stream/package name collision");
                Require(std::filesystem::copy_file(streams[s].path, target), "STARPAK copy was not created");
                VerifyCopy(streams[s].path, target);
                WriteStream(target, s, streamPlans[s]);
            }
            // Parse an independent readback without loading or executing asset data.
            Document checked;
            checked.Open(pakPath);
            Require(checked.assets.size() == assets.size() && checked.pages.size() == OutputPageCount(output),
                    "Saved package metadata differs");
            ValidateEditedStreams();
            VerifySources();
            for (const auto &stream : streams)
                Require(std::filesystem::file_size(stream.path) == stream.size &&
                            std::filesystem::last_write_time(stream.path) == stream.time,
                        "Source STARPAK changed during save");
            std::filesystem::rename(stage, destination);
            return destination / source.filename();
        }
        catch (...)
        {
            std::error_code ec;
            std::filesystem::remove_all(stage, ec);
            throw;
        }
    }
    std::filesystem::path OverwriteOriginal()
    {
        Require(!source.empty() && ChangeCount() > 0, "No pending changes to overwrite");
        for (size_t i = 0; i < edits.size(); ++i)
            Require(!Changed(i) || edits[i].stream < 0,
                    "Streamed VScript edits require Save patched copy; overwriting shared STARPAKs is not supported");
        VerifySources();
        for (const auto &stream : streams)
            Require(std::filesystem::is_regular_file(stream.path) &&
                        std::filesystem::file_size(stream.path) == stream.size &&
                        std::filesystem::last_write_time(stream.path) == stream.time,
                    "Referenced STARPAK is absent or changed");
        auto output = SerializeOutput(BuildOutput(BuildStreamPlans()));
        const auto token = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        auto temporary = source;
        temporary += ".rsr-write-" + token;
        auto backup = source;
        backup += ".bak-" + token;
        Require(!std::filesystem::exists(temporary) && !std::filesystem::exists(backup),
                "Overwrite staging/backup already exists");
        bool replacementAttempted = false, temporaryCreated = false;
        try
        {
            {
                struct Handle
                {
                    HANDLE value;
                    ~Handle()
                    {
                        if (value != INVALID_HANDLE_VALUE)
                            CloseHandle(value);
                    }
                } out{CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                                  nullptr)};
                Require(out.value != INVALID_HANDLE_VALUE, "Cannot create exclusive temporary RPAK beside original");
                temporaryCreated = true;
                DWORD written = 0;
                for (size_t at = 0; at < output.size();)
                {
                    const auto n = static_cast<DWORD>(std::min<size_t>(output.size() - at, 16 * 1024 * 1024));
                    Require(WriteFile(out.value, output.data() + at, n, &written, nullptr) && written == n,
                            "Temporary RPAK write failed");
                    at += n;
                }
                Require(FlushFileBuffers(out.value), "Temporary RPAK flush failed");
            }
            Require(ReadFile(temporary) == output, "Temporary RPAK readback differs");
            Document checked;
            checked.Open(temporary);
            Require(checked.assets.size() == assets.size() && checked.pages.size() == OutputPageCount(output),
                    "Temporary RPAK validation failed");
            VerifySources();
            replacementAttempted = true;
            if (!ReplaceFileW(source.c_str(), temporary.c_str(), backup.c_str(), 0, nullptr, nullptr))
            {
                const auto error = GetLastError();
                std::error_code ec;
                if (!std::filesystem::exists(source) && std::filesystem::exists(backup))
                    std::filesystem::copy_file(backup, source, std::filesystem::copy_options::none, ec);
                throw std::runtime_error("Overwrite failed (Windows " + std::to_string(error) +
                                         "). Recovery files retained: " + backup.string() + " and " +
                                         temporary.string());
            }
            Require(ReadFile(backup) == original && ReadFile(source) == output,
                    "Overwrite readback differs; keep backup: " + backup.string());
            return backup;
        }
        catch (...)
        {
            if (temporaryCreated && !replacementAttempted)
            {
                std::error_code ec;
                std::filesystem::remove(temporary, ec);
            }
            throw;
        }
    }
};
}

namespace rsr
{
class PatchDocument::Impl
{
  public:
    patch_detail::Document document;
    std::vector<PatchField> fields;
    std::map<std::uint64_t, std::vector<std::size_t>> by_asset;
    std::map<std::size_t, PatchDraft> drafts;
    std::set<std::size_t> changed_fields;
    std::size_t invalid_count = 0;
    PatchField make_field(std::size_t i) const
    {
        const auto &f = document.Fields().at(i);
        PatchField field;
        field.asset_guid = f.assetGuid;
        field.asset_name = f.assetName;
        field.name = f.name;
        field.original_text = document.OriginalText(i);
        field.text = f.value;
        switch (f.kind)
        {
        case patch_detail::Kind::Bool:
            field.kind = PatchKind::boolean;
            break;
        case patch_detail::Kind::Int:
            field.kind = PatchKind::integer;
            break;
        case patch_detail::Kind::Float:
            field.kind = PatchKind::real;
            break;
        case patch_detail::Kind::Script:
            field.kind = PatchKind::script;
            break;
        default:
            field.kind = PatchKind::string;
            break;
        }
        field.capacity = f.capacity;
        field.growable = f.growable;
        field.streamed = f.streamed;
        field.changed = document.Changed(i);
        if (document.IsAssetReference(i))
        {
            field.kind = PatchKind::asset_reference;
            field.reference_guid = document.ReferenceGuid(i);
        }
        return field;
    }
    void refresh()
    {
        fields.clear();
        by_asset.clear();
        const auto size = document.Fields().size();
        fields.reserve(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            fields.push_back(make_field(i));
            by_asset[fields.back().asset_guid].push_back(i);
        }
    }
    void refresh_one(std::size_t i)
    {
        fields.at(i) = make_field(i);
        if (fields[i].changed)
            changed_fields.insert(i);
        else
            changed_fields.erase(i);
    }
    void draft(PatchDraft value)
    {
        const auto found = drafts.find(value.field);
        if (found != drafts.end() && !found->second.valid)
            --invalid_count;
        if (!value.valid)
            ++invalid_count;
        drafts[value.field] = std::move(value);
    }
    void require_valid() const
    {
        for (const auto &[index, draft] : drafts)
            if (!draft.valid)
                throw Error("Invalid draft for field " + std::to_string(index) + ": " + draft.error);
    }
};
namespace
{
PatchValue typed(PatchKind kind, const std::string &value)
{
    if (kind == PatchKind::boolean)
        return value == "true" || value == "1";
    if (kind == PatchKind::integer)
    {
        std::int64_t signed_value = 0;
        const auto result = std::from_chars(value.data(), value.data() + value.size(), signed_value);
        if (result.ec == std::errc{} && result.ptr == value.data() + value.size())
            return signed_value;
        std::uint64_t unsigned_value = 0;
        const auto other = std::from_chars(value.data(), value.data() + value.size(), unsigned_value);
        if (other.ec != std::errc{} || other.ptr != value.data() + value.size())
            throw Error("Validated integer could not be represented in typed draft");
        return unsigned_value;
    }
    if (kind == PatchKind::real)
    {
        float f = 0;
        const auto result = std::from_chars(value.data(), value.data() + value.size(), f);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
            throw Error("Validated float could not be represented in typed draft");
        return f;
    }
    return value;
}
}
PatchDocument::PatchDocument() : impl_(std::make_unique<Impl>()) {}
PatchDocument::~PatchDocument() = default;
PatchDocument::PatchDocument(PatchDocument &&) noexcept = default;
PatchDocument &PatchDocument::operator=(PatchDocument &&) noexcept = default;
void PatchDocument::open(const fs::path &path)
{
    auto next = std::make_unique<Impl>();
    next->document.Open(path);
    next->refresh();
    impl_ = std::move(next);
}
const fs::path &PatchDocument::source() const
{
    return impl_->document.Source();
}
const std::vector<PatchField> &PatchDocument::fields() const
{
    return impl_->fields;
}
std::span<const std::size_t> PatchDocument::field_indices(std::uint64_t guid) const
{
    const auto found = impl_->by_asset.find(guid);
    return found == impl_->by_asset.end() ? std::span<const std::size_t>{}
                                          : std::span<const std::size_t>{found->second};
}
const std::vector<std::string> &PatchDocument::notes() const
{
    return impl_->document.Notes();
}
std::vector<PatchDraft> PatchDocument::drafts() const
{
    std::vector<PatchDraft> result;
    for (const auto &[index, draft] : impl_->drafts)
    {
        (void)index;
        result.push_back(draft);
    }
    return result;
}
bool PatchDocument::stage(std::size_t index, std::string_view text)
{
    const auto kind = impl_->fields.at(index).kind;
    PatchDraft draft;
    draft.field = index;
    draft.kind = kind;
    if (text.size() > maximum_text_bytes())
    {
        draft.error = "Draft exceeds the admitted text limit; oversized bytes were not copied";
        impl_->draft(std::move(draft));
        return false;
    }
    draft.text = text;
    try
    {
        impl_->document.Set(index, draft.text);
        draft.value = typed(kind, draft.text);
        draft.valid = true;
        draft.changed = impl_->document.Changed(index);
    }
    catch (const std::exception &e)
    {
        draft.error = e.what();
    }
    impl_->draft(std::move(draft));
    impl_->refresh_one(index);
    return impl_->drafts.at(index).valid;
}
void PatchDocument::reset(std::size_t index)
{
    impl_->document.Reset(index);
    const auto found = impl_->drafts.find(index);
    if (found != impl_->drafts.end() && !found->second.valid)
        --impl_->invalid_count;
    impl_->drafts.erase(index);
    impl_->refresh_one(index);
}
std::size_t PatchDocument::change_count() const
{
    return impl_->changed_fields.size();
}
bool PatchDocument::has_invalid_drafts() const
{
    return impl_->invalid_count != 0;
}
fs::path PatchDocument::save_copy(const fs::path &directory)
{
    impl_->require_valid();
    return impl_->document.SaveCopy(directory);
}
fs::path PatchDocument::overwrite_original()
{
    impl_->require_valid();
    return impl_->document.OverwriteOriginal();
}
std::size_t PatchDocument::maximum_text_bytes()
{
    return patch_detail::Document::MaximumTextBytes();
}
}
