#include "formats/rpak_codec.hpp"
#include "formats/rpak.hpp"
#include <algorithm>
#include <fstream>
#include <optional>
#include <zstd.h>
namespace rsr
{
// Direct adapter of our Alpha CPakFile Zstandard branch: same single-frame,
// exact input/output sizes, optional content-size and checksum validation.
Bytes decode_zstd_rpak(std::span<const uint8_t> source)
{
    View header{source};
    header.require(0, 8);
    const auto version = header.u16(4);
    if (header.u32(0) != 0x6b615052 || (version != 7 && version != 8))
        throw Error("ZSTD RPAK requires a verified v7/v8 header");
    const size_t size = version == 7 ? 88 : 128;
    header.require(0, size);
    const auto flags = header.u16(6);
    if ((flags & uint16_t(0x8300)) != 0x8000)
        throw Error("ZSTD RPAK has conflicting compression flags");
    const auto expanded = header.u64(version == 7 ? 40 : 48);
    if (header.u64(24) != source.size() || source.size() <= size || expanded <= size ||
        expanded > (uint64_t{1} << 33) || source.size() > (uint64_t{1} << 33))
        throw Error("ZSTD RPAK size fields do not match the input file or size limit");
    const auto *compressed = source.data() + size;
    const auto compressedSize = source.size() - size;
    const auto decodedSize = size_t(expanded) - size;
    const auto frameSize = ZSTD_getFrameContentSize(compressed, compressedSize);
    const auto frameCompressedSize = ZSTD_findFrameCompressedSize(compressed, compressedSize);
    if (frameSize == ZSTD_CONTENTSIZE_ERROR || ZSTD_isError(frameCompressedSize) ||
        frameCompressedSize != compressedSize || (frameSize != ZSTD_CONTENTSIZE_UNKNOWN && frameSize != decodedSize))
        throw Error("Invalid ZSTD frame, trailing data, or decompressed-size mismatch");
    Bytes decoded(size_t(expanded), 0);
    const auto result = ZSTD_decompress(decoded.data() + size, decodedSize, compressed, compressedSize);
    if (ZSTD_isError(result) || result != decodedSize)
        throw Error(std::string("ZSTD decompression failed: ") +
                    (ZSTD_isError(result) ? ZSTD_getErrorName(result) : "decoded size differs from pak header"));
    std::copy_n(source.begin(), size, decoded.begin());
    return decoded;
}

namespace
{
// Where the plain header of a package says that its parts are.
struct HeadPlaces
{
    std::uint64_t header, unpacked, // size of the header, total size of the unpacked file
        lists, mandatory, optional, // the lists of stream paths and their sizes
        assets, count, stride;      // the asset table
};
// header: the first bytes of the package, as many as the shortest header has or more. Nothing for a version that is not
// known or a file that is cut off.
std::optional<HeadPlaces> head_places(const View &header)
{
    if (header.size() < 88 || header.u32(0) != 0x6b615052)
        return std::nullopt;
    const auto version = header.u16(4);
    if ((version != 7 && version != 8) || (version == 8 && header.size() < 128))
        return std::nullopt;
    const bool old = version == 7;
    HeadPlaces at{};
    at.header = old ? 88 : 128;
    at.unpacked = header.u64(old ? 40 : 48);
    at.stride = old ? 72 : 80;
    const std::uint64_t patches = header.u16(old ? 62 : 80);
    at.lists = at.header + (patches ? 8 + 18 * patches : 0);
    at.mandatory = header.u16(old ? 56 : 72);
    at.optional = old ? 0 : header.u16(74);
    at.assets = at.lists + at.mandatory + at.optional + 16ull * header.u16(old ? 58 : 76) +
                12ull * header.u16(old ? 60 : 78) + 8ull * header.u32(old ? 64 : 84);
    at.count = header.u32(old ? 68 : 88);
    return at;
}
// The unpacked bytes [from, to) of a package, without unpacking what is behind them. The places are chosen from its
// plain header. Nothing where they cannot be read alone; that says nothing about the contents.
template <class Places> std::optional<Bytes> leading_bytes(const fs::path &path, Places &&places)
{
    const auto stored = fs::file_size(path);
    const auto bytes = read_range(path, 0, std::min<std::uint64_t>(stored, 128));
    const View header{bytes};
    const auto head = head_places(header);
    if (!head)
        return std::nullopt;
    const auto headerSize = head->header;
    const auto flags = header.u16(6);
    if ((flags & ~0x8101U) || ((flags & 0x8100U) == 0x8100U))
        return std::nullopt;
    const auto [from, to] = places(*head);
    if (to > head->unpacked || to > 32ull * 1024 * 1024 || stored != header.u64(24))
        return std::nullopt;
    if (from == to)
        return Bytes{};
    if (flags & 0x100U)
    {
        try
        {
            auto prefix = read_rtech_rpak_prefix(path, to);
            if (prefix.size() < to)
                return std::nullopt;
            return Bytes(prefix.begin() + static_cast<std::ptrdiff_t>(from), prefix.end());
        }
        catch (const Error &)
        {
            // A prefix that cannot be decoded says nothing about the package.
            return std::nullopt;
        }
    }
    if (!(flags & 0x8000U))
    {
        if (to > stored)
            return std::nullopt;
        return read_range(path, from, to - from);
    }
    // The metadata tables precede the pages. A prefix is sufficient.
    std::ifstream input(path, std::ios::binary);
    if (!input.seekg(headerSize))
        return std::nullopt;
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!context || ZSTD_isError(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax, 27)))
        return std::nullopt;
    Bytes compressed(ZSTD_DStreamInSize());
    Bytes prefix(static_cast<std::size_t>(to - headerSize));
    ZSTD_outBuffer decoded{prefix.data(), prefix.size(), 0};
    while (decoded.pos < decoded.size)
    {
        input.read(reinterpret_cast<char *>(compressed.data()), static_cast<std::streamsize>(compressed.size()));
        if (input.gcount() <= 0)
            return std::nullopt;
        ZSTD_inBuffer chunk{compressed.data(), static_cast<std::size_t>(input.gcount()), 0};
        while (chunk.pos < chunk.size && decoded.pos < decoded.size)
        {
            const auto result = ZSTD_decompressStream(context.get(), &decoded, &chunk);
            if (ZSTD_isError(result) || (!result && decoded.pos < decoded.size))
                return std::nullopt;
        }
    }
    return Bytes(prefix.begin() + static_cast<std::ptrdiff_t>(from - headerSize), prefix.end());
}
// The asset table, and the size of its rows; the last 4 bytes of a row are the type. The table of a patch names every asset of its chain.
std::optional<Bytes> asset_table(const fs::path &path, std::size_t &stride)
{
    stride = 0;
    return leading_bytes(path, [&](const HeadPlaces &at) {
        stride = at.stride;
        return std::pair{at.assets, at.assets + at.stride * at.count};
    });
}
} // namespace

std::optional<std::array<Bytes, 2>> rpak_stream_lists(const fs::path &path)
{
    std::uint64_t mandatory = 0;
    const auto lists = leading_bytes(path, [&](const HeadPlaces &at) {
        mandatory = at.mandatory;
        return std::pair{at.lists, at.lists + at.mandatory + at.optional};
    });
    if (!lists)
        return std::nullopt;
    const auto middle = lists->begin() + static_cast<std::ptrdiff_t>(mandatory);
    return std::array{Bytes(lists->begin(), middle), Bytes(middle, lists->end())};
}

bool rpak_may_contain_type(const fs::path &path, std::string_view type)
{
    std::size_t stride = 0;
    const auto table = type.size() == 4 ? asset_table(path, stride) : std::nullopt;
    if (!table)
        return true;
    for (std::size_t at = stride - 4; at + 4 <= table->size(); at += stride)
    {
        if (std::equal(type.begin(), type.end(), table->begin() + static_cast<std::ptrdiff_t>(at)))
            return true;
    }
    return false;
}

std::vector<RpakAssetId> rpak_asset_ids(const fs::path &path)
{
    std::vector<RpakAssetId> ids;
    std::size_t stride = 0;
    if (const auto table = asset_table(path, stride))
    {
        const View view{*table};
        for (std::size_t at = 0; at + stride <= table->size(); at += stride)
        {
            const auto *type = reinterpret_cast<const char *>(table->data() + at + stride - 4);
            ids.push_back({view.u64(at), std::string(type, std::find(type, type + 4, '\0'))});
        }
        return ids;
    }
    for (const auto &asset : open_rpak_metadata(path).assets)
        if (!asset.part)
            ids.push_back({asset.guid, asset.type});
    return ids;
}
}
