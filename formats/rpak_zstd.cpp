#include "formats/rpak_codec.hpp"
#include "formats/rpak.hpp"
#include <fstream>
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

bool rpak_may_contain_type(const fs::path &path, std::string_view type)
{
    constexpr std::uint64_t headerSize = 128, assetStride = 80, typeOffset = 76;
    if (type.size() != 4)
        return true;
    const auto bytes = read_range(path, 0, headerSize);
    const View header{bytes};
    if (header.u32(0) != 0x6b615052 || header.u16(4) != 8 || header.u16(80))
        return true;
    const auto flags = header.u16(6);
    if ((flags & ~0x8101U) || ((flags & 0x8100U) == 0x8100U))
        return true;
    const auto offset = headerSize + header.u16(72) + header.u16(74) + 16ull * header.u16(76) + 12ull * header.u16(78) +
                        8ull * header.u32(84);
    const auto span = assetStride * header.u32(88);
    const auto end = offset + span;
    const auto stored = fs::file_size(path);
    if (end > header.u64(48) || end > 32ull * 1024 * 1024 || stored != header.u64(24))
        return true;

    Bytes table;
    if (flags & 0x100U)
    {
        try
        {
            auto prefix = read_rtech_rpak_prefix(path, end);
            if (prefix.size() < end)
                return true;
            table.assign(prefix.begin() + static_cast<std::ptrdiff_t>(offset), prefix.end());
        }
        catch (const Error &)
        {
            // A prefix that cannot be decoded is not proof the type is absent.
            return true;
        }
    }
    else if (!(flags & 0x8000U))
    {
        if (end > stored)
            return true;
        table = read_range(path, offset, span);
    }
    else
    {
        // The metadata tables precede the pages. A prefix is sufficient for
        // rejection, while candidates still go through the full decoder.
        std::ifstream input(path, std::ios::binary);
        if (!input.seekg(headerSize))
            return true;
        std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> context(ZSTD_createDCtx(), ZSTD_freeDCtx);
        if (!context || ZSTD_isError(ZSTD_DCtx_setParameter(context.get(), ZSTD_d_windowLogMax, 27)))
            return true;
        Bytes compressed(ZSTD_DStreamInSize());
        Bytes prefix(static_cast<std::size_t>(end - headerSize));
        ZSTD_outBuffer decoded{prefix.data(), prefix.size(), 0};
        while (decoded.pos < decoded.size)
        {
            input.read(reinterpret_cast<char *>(compressed.data()), static_cast<std::streamsize>(compressed.size()));
            if (input.gcount() <= 0)
                return true;
            ZSTD_inBuffer chunk{compressed.data(), static_cast<std::size_t>(input.gcount()), 0};
            while (chunk.pos < chunk.size && decoded.pos < decoded.size)
            {
                const auto result = ZSTD_decompressStream(context.get(), &decoded, &chunk);
                if (ZSTD_isError(result) || (!result && decoded.pos < decoded.size))
                    return true;
            }
        }
        const auto start = prefix.begin() + static_cast<std::ptrdiff_t>(offset - headerSize);
        table.assign(start, prefix.end());
    }
    for (std::size_t at = typeOffset; at + type.size() <= table.size(); at += assetStride)
    {
        if (std::equal(type.begin(), type.end(), table.begin() + static_cast<std::ptrdiff_t>(at)))
            return true;
    }
    return false;
}
}
