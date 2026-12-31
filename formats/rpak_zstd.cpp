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
constexpr std::uint64_t headerSize = 128, assetStride = 80, typeOffset = 76;

// The asset table of a v8 package, without unpacking the pages behind it. The table of a patch names every asset of its
// chain. Nothing where the table cannot be read alone; that says nothing about its contents.
std::optional<Bytes> asset_table(const fs::path &path)
{
    if (fs::file_size(path) < headerSize)
        return std::nullopt;
    const auto bytes = read_range(path, 0, headerSize);
    const View header{bytes};
    if (header.u32(0) != 0x6b615052 || header.u16(4) != 8)
        return std::nullopt;
    const auto flags = header.u16(6);
    if ((flags & ~0x8101U) || ((flags & 0x8100U) == 0x8100U))
        return std::nullopt;
    const std::uint64_t patches = header.u16(80);
    const auto offset = headerSize + (patches ? 8 + 18 * patches : 0) + header.u16(72) + header.u16(74) +
                        16ull * header.u16(76) + 12ull * header.u16(78) + 8ull * header.u32(84);
    const auto span = assetStride * header.u32(88);
    const auto end = offset + span;
    const auto stored = fs::file_size(path);
    if (end > header.u64(48) || end > 32ull * 1024 * 1024 || stored != header.u64(24))
        return std::nullopt;

    Bytes table;
    if (flags & 0x100U)
    {
        try
        {
            auto prefix = read_rtech_rpak_prefix(path, end);
            if (prefix.size() < end)
                return std::nullopt;
            table.assign(prefix.begin() + static_cast<std::ptrdiff_t>(offset), prefix.end());
        }
        catch (const Error &)
        {
            // A prefix that cannot be decoded says nothing about the table.
            return std::nullopt;
        }
    }
    else if (!(flags & 0x8000U))
    {
        if (end > stored)
            return std::nullopt;
        table = read_range(path, offset, span);
    }
    else
    {
        // The metadata tables precede the pages. A prefix is sufficient.
        std::ifstream input(path, std::ios::binary);
        if (!input.seekg(headerSize))
            return std::nullopt;
        std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
        if (!context || ZSTD_isError(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax, 27)))
            return std::nullopt;
        Bytes compressed(ZSTD_DStreamInSize());
        Bytes prefix(static_cast<std::size_t>(end - headerSize));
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
        const auto start = prefix.begin() + static_cast<std::ptrdiff_t>(offset - headerSize);
        table.assign(start, prefix.end());
    }
    return table;
}
} // namespace

bool rpak_may_contain_type(const fs::path &path, std::string_view type)
{
    const auto table = type.size() == 4 ? asset_table(path) : std::nullopt;
    if (!table)
        return true;
    for (std::size_t at = typeOffset; at + type.size() <= table->size(); at += assetStride)
    {
        if (std::equal(type.begin(), type.end(), table->begin() + static_cast<std::ptrdiff_t>(at)))
            return true;
    }
    return false;
}

std::vector<RpakAssetId> rpak_asset_ids(const fs::path &path)
{
    std::vector<RpakAssetId> ids;
    if (const auto table = asset_table(path))
    {
        const View view{*table};
        for (std::size_t at = 0; at + assetStride <= table->size(); at += assetStride)
        {
            const auto *type = reinterpret_cast<const char *>(table->data() + at + typeOffset);
            ids.push_back({view.u64(at), std::string(type, std::find(type, type + 4, '\0'))});
        }
        return ids;
    }
    for (const auto &asset : open_rpak_metadata(path).assets)
        ids.push_back({asset.guid, asset.type});
    return ids;
}
}
