#include "foundation/core.hpp"
#include <limits>
#include <optional>
#include "engine/vtf_decode.hpp"

namespace rsr
{
namespace
{
// Format facts: saved VDC VTF study and r-ex/rexx + rika binary-template
// field catalog 070. DDS fields/flags: Microsoft Learn DDS_HEADER and
// DDS_PIXELFORMAT specifications. This serializer is independently authored.
// https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dds-header
// https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dds-pixelformat
void texture_require(bool ok, std::string_view why)
{
    if (!ok)
        throw Error("VTF to DDS: " + std::string(why));
}
void dword(Bytes &out, std::size_t offset, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        out[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}
std::uint64_t block_bytes(std::uint32_t width, std::uint32_t height, unsigned block)
{
    return static_cast<std::uint64_t>((width + 3) / 4) * ((height + 3) / 4) * block;
}
}

ExportResult export_vtf_dds(std::span<const std::uint8_t> bytes, std::string_view output_name)
try
{
    const auto target = path_text(checked_relative(output_name));
    texture_require(lower(fs::path(target).extension().string()) == ".dds", "output name must end in .dds");
    View v{bytes};
    v.require(0, 63);
    texture_require(v.u32(0) == 0x00465456, "missing VTF signature");
    const auto major = v.u32(4), minor = v.u32(8), header = v.u32(12);
    texture_require(major == 7 && minor <= 5, "unsupported VTF version (requires 7.0 through 7.5)");
    const std::uint32_t minimum = minor >= 3 ? 80 : minor >= 2 ? 65 : 63;
    texture_require(header >= minimum, "header size is smaller than the version's fields");
    v.require(0, header);
    const auto width = v.u16(16), height = v.u16(18);
    texture_require(width && height, "zero texture dimension");
    const bool cube = (v.u32(20) & 0x4000) != 0;
    const auto frames = v.u16(24);
    // Cube frame payloads are bounded below by the stored-bytes check against the file.
    texture_require(frames && (cube || frames == 1), "zero-frame or animated non-cube VTF is unsupported");
    texture_require(!cube || (width == height && (minor >= 5 || v.u16(26) == 0xffff)),
                    "Cubemap must have six square faces; legacy seventh-face layouts are not discarded");
    if (minor >= 2)
        texture_require(v.u16(63) == 1, "volume or zero-depth VTF is unsupported");
    const auto format = v.u32(52);
    unsigned block = 0;
    std::uint32_t fourcc = 0;
    if (format == 13 || format == 20)
    {
        block = 8;
        fourcc = 0x31545844;
    }
    else if (format == 14)
    {
        block = 16;
        fourcc = 0x33545844;
    }
    else if (format == 15)
    {
        block = 16;
        fourcc = 0x35545844;
    }
    else
        (void)VPKTexture::ImageBytes(format, 1, 1);
    const auto mip_count = v.u8(56);
    unsigned maximum_mips = 1;
    for (auto dimension = std::max(width, height); dimension > 1; dimension >>= 1)
        ++maximum_mips;
    texture_require(mip_count && mip_count <= maximum_mips, "invalid mip count for dimensions");

    std::uint64_t start = header, limit = bytes.size();
    if (minor >= 3)
    {
        const auto resources = v.u32(68);
        texture_require(resources <= (header - 80) / 8, "resource dictionary exceeds header");
        bool found_image = false;
        std::vector<std::uint64_t> offsets;
        std::vector<std::uint32_t> tags;
        for (std::uint32_t i = 0; i < resources; ++i)
        {
            const auto entry = 80ull + i * 8ull;
            const auto tagged = v.u32(entry), tag = tagged & 0xffffff;
            const auto flags = tagged >> 24, value = v.u32(entry + 4);
            texture_require(std::find(tags.begin(), tags.end(), tag) == tags.end(), "duplicate resource tag");
            tags.push_back(tag);
            texture_require(tag != 0x435841, "AXC compressed image resource is unsupported");
            if (tag == 0x30)
            {
                texture_require(flags == 0, "high-resolution image resource must have an external data offset");
                found_image = true;
                start = value;
            }
            if (!(flags & 2))
            {
                texture_require(value >= header && value <= bytes.size(), "resource offset lies outside data region");
                offsets.push_back(value);
            }
        }
        texture_require(found_image, "resource dictionary lacks a high-resolution image entry");
        for (auto offset : offsets)
            if (offset > start)
                limit = std::min(limit, offset);
        texture_require(std::count(offsets.begin(), offsets.end(), start) == 1,
                        "image resource aliases another resource");
    }
    else
    {
        const auto low_width = v.u8(61), low_height = v.u8(62);
        texture_require((low_width == 0) == (low_height == 0), "inconsistent thumbnail dimensions");
        if (low_width)
        {
            texture_require(v.u32(57) == 13, "unsupported classic thumbnail format");
            start += block_bytes(low_width, low_height, 8);
        }
    }

    if (cube)
    {
        // VTF: mip(smallest first), frame/cube, face. DDS: cube, face, mip.
        // Keep all original compressed blocks/float samples; no face filtering.
        std::uint64_t stored = 0;
        for (unsigned mip = 0; mip < mip_count; ++mip)
            stored += VPKTexture::ImageBytes(format, std::max(1u, unsigned(width) >> mip),
                                             std::max(1u, unsigned(height) >> mip));
        texture_require(start <= limit &&
                            stored <= std::numeric_limits<std::uint64_t>::max() / (std::uint64_t(frames) * 6) &&
                            stored * frames * 6 <= limit - start,
                        "Cubemap faces/mips cross image resource boundary");
        const auto first = VPKTexture::Decode(bytes, 0, 0, 0);
        auto dxgi = first.format;
        texture_require(first.faces == 6 && first.frames == frames, "Cubemap decoder topology differs from header");
        if (v.u32(20) & 0x40)
        {
            switch (dxgi)
            {
            case DXGI_FORMAT_BC1_UNORM:
                dxgi = DXGI_FORMAT_BC1_UNORM_SRGB;
                break;
            case DXGI_FORMAT_BC2_UNORM:
                dxgi = DXGI_FORMAT_BC2_UNORM_SRGB;
                break;
            case DXGI_FORMAT_BC3_UNORM:
                dxgi = DXGI_FORMAT_BC3_UNORM_SRGB;
                break;
            case DXGI_FORMAT_R8G8B8A8_UNORM:
                dxgi = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                break;
            default:
                texture_require(false, "Cubemap SRGB flag has no matching typed DDS format");
            }
        }
        const bool compressed = first.format == DXGI_FORMAT_BC1_UNORM || first.format == DXGI_FORMAT_BC2_UNORM ||
                                first.format == DXGI_FORMAT_BC3_UNORM || first.format == DXGI_FORMAT_BC4_UNORM ||
                                first.format == DXGI_FORMAT_BC5_UNORM || first.format == DXGI_FORMAT_BC6H_UF16;
        Bytes dds(148, 0);
        dword(dds, 0, 0x20534444);
        dword(dds, 4, 124);
        dword(dds, 8, 0x1007 | (compressed ? 0x80000 : 8) | (mip_count > 1 ? 0x20000 : 0));
        dword(dds, 12, height);
        dword(dds, 16, width);
        dword(dds, 20, std::uint32_t(compressed ? first.pixels.size() : first.pixels.size() / height));
        dword(dds, 28, mip_count);
        dword(dds, 76, 32);
        dword(dds, 80, 4);
        dword(dds, 84, 0x30315844);
        dword(dds, 108, 0x1008 | (mip_count > 1 ? 0x400000 : 0));
        dword(dds, 112, 0xfe00);
        dword(dds, 128, std::uint32_t(dxgi));
        dword(dds, 132, 3);
        dword(dds, 136, 4);
        dword(dds, 140, frames);
        for (unsigned frame = 0; frame < frames; ++frame)
            for (unsigned face = 0; face < 6; ++face)
                for (unsigned mip = 0; mip < mip_count; ++mip)
                {
                    const auto image = VPKTexture::Decode(bytes, mip, frame, face);
                    texture_require(image.format == first.format && image.faces == 6 && image.frames == frames,
                                    "Cubemap subresource format/topology differs");
                    dds.insert(dds.end(), image.pixels.begin(), image.pixels.end());
                }
        ExportResult result;
        result.files.push_back({target, std::move(dds)});
        result.warnings.push_back("DDS retains all cube frames/faces/mips in native DX10 cube-array order; "
                                  "VTF auxiliary resources remain in the source.");
        return result;
    }
    if (!block)
    {
        uint64_t stored = 0;
        for (unsigned mip = 0; mip < mip_count; ++mip)
            stored += VPKTexture::ImageBytes(format, std::max(1u, unsigned(width) >> mip),
                                             std::max(1u, unsigned(height) >> mip));
        texture_require(start <= limit && stored <= limit - start, "image mips cross a resource boundary");
        const auto image = VPKTexture::Decode(bytes);
        Bytes dds(148, 0);
        dword(dds, 0, 0x20534444);
        dword(dds, 4, 124);
        const bool compressed = image.format == DXGI_FORMAT_BC4_UNORM || image.format == DXGI_FORMAT_BC5_UNORM ||
                                image.format == DXGI_FORMAT_BC6H_UF16;
        dword(dds, 8, 0x1007 | (compressed ? 0x80000 : 8) | (mip_count > 1 ? 0x20000 : 0));
        dword(dds, 12, height);
        dword(dds, 16, width);
        dword(dds, 20, unsigned(compressed ? image.pixels.size() : image.pixels.size() / height));
        dword(dds, 28, mip_count);
        dword(dds, 76, 32);
        dword(dds, 80, 4);
        dword(dds, 84, 0x30315844);
        dword(dds, 108, 0x1000 | (mip_count > 1 ? 0x400008 : 0));
        dword(dds, 128, unsigned(image.format));
        dword(dds, 132, 3);
        dword(dds, 140, 1);
        for (unsigned mip = 0; mip < mip_count; ++mip)
        {
            // Mip 0 was already decoded for the header; do not copy it again.
            std::optional<decltype(image)> later;
            if (mip)
                later.emplace(VPKTexture::Decode(bytes, mip));
            const auto &decoded = later ? *later : image;
            texture_require(decoded.format == image.format, "mip formats disagree");
            dds.insert(dds.end(), decoded.pixels.begin(), decoded.pixels.end());
        }
        ExportResult result;
        result.files.push_back({target, std::move(dds)});
        result.warnings.push_back("DDS uses the authored VTF format decoder; "
                                  "sampling flags and auxiliary resources remain in the source VTF.");
        return result;
    }
    // VTF stores the smallest mip first; DDS stores the main surface first.
    std::vector<Range> mip_ranges(mip_count);
    std::uint64_t cursor = start;
    for (unsigned i = mip_count; i-- > 0;)
    {
        const auto count = block_bytes(std::max(1u, static_cast<unsigned>(width) >> i),
                                       std::max(1u, static_cast<unsigned>(height) >> i), block);
        texture_require(cursor <= limit && count <= limit - cursor,
                        "truncated mip chain or overlap with another resource");
        v.require(cursor, count);
        mip_ranges[i] = {cursor, count};
        cursor += count;
    }
    const auto payload = cursor - start;
    texture_require(payload <= std::numeric_limits<std::size_t>::max() - 128, "DDS output size overflow");
    Bytes dds(128, 0);
    dword(dds, 0, 0x20534444);
    dword(dds, 4, 124);
    dword(dds, 8, 0x81007 | (mip_count > 1 ? 0x20000 : 0));
    dword(dds, 12, height);
    dword(dds, 16, width);
    texture_require(mip_ranges[0].size <= std::numeric_limits<std::uint32_t>::max(),
                    "top mip exceeds DDS linear size");
    dword(dds, 20, static_cast<std::uint32_t>(mip_ranges[0].size));
    dword(dds, 28, mip_count);
    dword(dds, 76, 32);
    dword(dds, 80, 4);
    dword(dds, 84, fourcc);
    dword(dds, 108, 0x1000 | (mip_count > 1 ? 0x400008 : 0));
    dds.reserve(128 + static_cast<std::size_t>(payload));
    for (const auto &mip : mip_ranges)
    {
        const auto data = v.slice(mip.offset, mip.size).bytes;
        dds.insert(dds.end(), data.begin(), data.end());
    }
    ExportResult result;
    result.files.push_back({target, std::move(dds)});
    result.warnings.push_back("DDS preserves compressed image blocks and mip levels; "
                              "VTF sampling flags and auxiliary resources are not carried into legacy DDS.");
    return result;
}
catch (const Error &)
{
    throw;
}
catch (const std::exception &error)
{
    throw Error("VTF to DDS: " + std::string(error.what()));
}
}
