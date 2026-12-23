// VTF disk-layout reader written for RSX. Layout/format references: Valve Source SDK 2013
// public/vtf/vtf.h and public/bitmap/imageformat.h. No Valve implementation is bundled.
#pragma once
#include <bit>
#include <span>
#include <vector>
#include <stdexcept>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <dxgiformat.h>
namespace VPKTexture
{
struct Image
{
    uint32_t width = 0, height = 0, frames = 1, faces = 1, depth = 1, mips = 1, sourceFormat = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    std::vector<uint8_t> pixels;
};
inline void ApplyAlpha(std::span<uint8_t> rgba, bool show, bool invert)
{
    if (rgba.size() % 4)
        throw std::runtime_error("Invalid RGBA preview buffer");
    for (size_t i = 3; i < rgba.size(); i += 4)
        rgba[i] = !show ? 255 : invert ? uint8_t(255 - rgba[i]) : rgba[i];
}
template <class T> T Read(std::span<const uint8_t> bytes, size_t at)
{
    if (at > bytes.size() || sizeof(T) > bytes.size() - at)
        throw std::runtime_error("Truncated VTF header/data");
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}
inline size_t ImageBytes(uint32_t format, uint32_t w, uint32_t h)
{
    const size_t pixels = size_t(w) * h;
    switch (format)
    {
    case 13:
    case 20:
    case 38:
        return size_t((w + 3) / 4) * ((h + 3) / 4) * 8;
    case 14:
    case 15:
    case 37:
    case 66:
        return size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
    case 0:
    case 1:
    case 11:
    case 12:
    case 16:
    case 23:
    case 26:
    case 27:
        return pixels * 4;
    case 2:
    case 3:
    case 9:
    case 10:
        return pixels * 3;
    case 4:
    case 6:
    case 17:
    case 18:
    case 19:
    case 21:
    case 22:
        return pixels * 2;
    case 5:
    case 8:
        return pixels;
    case 24:
    case 25:
        return pixels * 8;
    case 28:
        return pixels * 12;
    case 29:
        return pixels * 16;
    default:
        throw std::runtime_error("This VTF pixel format is not supported");
    }
}
inline Image Decode(std::span<const uint8_t> bytes, uint32_t mip = 0, uint32_t frame = 0, uint32_t face = 0,
                    uint32_t slice = 0)
{
    if (Read<uint32_t>(bytes, 0) != 0x00465456)
        throw std::runtime_error("Not a PC VTF texture");
    const auto major = Read<uint32_t>(bytes, 4), minor = Read<uint32_t>(bytes, 8), header = Read<uint32_t>(bytes, 12);
    if (major != 7 || minor > 5)
        throw std::runtime_error("Only PC VTF versions 7.0 through 7.5 are supported");
    if (header < (minor >= 3 ? 80u : minor >= 2 ? 65u : 63u) || header > bytes.size())
        throw std::runtime_error("Invalid VTF header size");
    Image image;
    image.width = Read<uint16_t>(bytes, 16);
    image.height = Read<uint16_t>(bytes, 18);
    image.frames = Read<uint16_t>(bytes, 24);
    image.depth = minor >= 2 ? Read<uint16_t>(bytes, 63) : 1;
    image.sourceFormat = Read<uint32_t>(bytes, 52);
    image.mips = Read<uint8_t>(bytes, 56);
    // Dimension bounds are the D3D11 texture limits the preview uploads into (16384 2D, 2048 3D); the mip
    // count may not exceed the full chain of the largest dimension; frame count is a 16-bit field and every
    // frame is bounds-checked against the file below.
    if (!image.width || !image.height || image.width > 16384 || image.height > 16384 || !image.depth ||
        image.depth > 2048 || !image.frames || !image.mips ||
        image.mips > unsigned(std::bit_width(std::max({image.width, image.height, image.depth}))))
        throw std::runtime_error("Invalid or excessive VTF dimensions/mip count");
    if (Read<uint32_t>(bytes, 20) & 0x4000)
        image.faces = minor < 5 && Read<uint16_t>(bytes, 26) != 0xffff ? 7 : 6;
    if (mip >= image.mips || frame >= image.frames || face >= image.faces)
        throw std::runtime_error("VTF selection outside image");
    size_t at = header;
    if (minor >= 3)
    {
        const auto count = Read<uint32_t>(bytes, 68);
        if (count > 32 || count > (header - 80) / 8)
            throw std::runtime_error("Invalid VTF resource dictionary");
        bool found = false;
        for (uint32_t n = 0; n < count; ++n)
        {
            const auto type = Read<uint32_t>(bytes, 80 + size_t(n) * 8);
            if ((type & 0xffffff) == 0x30)
            {
                if (found || (type & 0xff000000))
                    throw std::runtime_error("Invalid VTF image resource");
                at = Read<uint32_t>(bytes, 84 + size_t(n) * 8);
                found = true;
            }
        }
        if (!found)
            throw std::runtime_error("VTF high-resolution image resource missing");
    }
    else
    {
        const auto lowW = Read<uint8_t>(bytes, 61), lowH = Read<uint8_t>(bytes, 62);
        if (lowW && lowH)
            at += ImageBytes(Read<uint32_t>(bytes, 57), lowW, lowH);
    }
    if (at < header || at > bytes.size())
        throw std::runtime_error("VTF image offset outside file");
    auto advance = [&](uint64_t n) {
        if (n > bytes.size() - at)
            throw std::runtime_error("Truncated VTF image/mip data");
        at += size_t(n);
    };
    for (uint32_t level = image.mips - 1; level > mip; --level)
    {
        const auto w = std::max(1u, image.width >> level), h = std::max(1u, image.height >> level),
                   d = std::max(1u, image.depth >> level);
        advance(uint64_t(ImageBytes(image.sourceFormat, w, h)) * d * image.frames * image.faces);
    }
    image.width = std::max(1u, image.width >> mip);
    image.height = std::max(1u, image.height >> mip);
    const auto depth = std::max(1u, image.depth >> mip);
    if (slice >= depth)
        throw std::runtime_error("VTF depth slice outside mip");
    const size_t size = ImageBytes(image.sourceFormat, image.width, image.height);
    advance(uint64_t(size) * ((uint64_t(frame) * image.faces + face) * depth + slice));
    if (size > bytes.size() - at)
        throw std::runtime_error("Truncated VTF image");
    auto raw = bytes.subspan(at, size);
    switch (image.sourceFormat)
    {
    case 13:
    case 20:
        image.format = DXGI_FORMAT_BC1_UNORM;
        break;
    case 14:
        image.format = DXGI_FORMAT_BC2_UNORM;
        break;
    case 15:
        image.format = DXGI_FORMAT_BC3_UNORM;
        break;
    case 37:
        image.format = DXGI_FORMAT_BC5_UNORM;
        break;
    case 38:
        image.format = DXGI_FORMAT_BC4_UNORM;
        break;
    // TF|2 identifies image format 66 as BC6H.
    case 66:
        image.format = DXGI_FORMAT_BC6H_UF16;
        break;
    case 24:
        image.format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        break;
    case 25:
        image.format = DXGI_FORMAT_R16G16B16A16_UNORM;
        break;
    case 27:
        image.format = DXGI_FORMAT_R32_FLOAT;
        break;
    case 28:
        image.format = DXGI_FORMAT_R32G32B32_FLOAT;
        break;
    case 29:
        image.format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        break;
    default:
        break;
    }
    if (image.format != DXGI_FORMAT_UNKNOWN)
    {
        image.pixels.assign(raw.begin(), raw.end());
        return image;
    }
    image.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    image.pixels.resize(size_t(image.width) * image.height * 4);
    const auto stride = ImageBytes(image.sourceFormat, 1, 1);
    for (size_t i = 0; i < size_t(image.width) * image.height; ++i)
    {
        const auto *in = raw.data() + i * stride;
        auto *out = image.pixels.data() + i * 4;
        out[3] = 255;
        switch (image.sourceFormat)
        {
        case 0:
        case 23:
        case 26:
            std::memcpy(out, in, 4);
            break;
        case 1:
            out[0] = in[3];
            out[1] = in[2];
            out[2] = in[1];
            out[3] = in[0];
            break;
        case 11:
            out[0] = in[1];
            out[1] = in[2];
            out[2] = in[3];
            out[3] = in[0];
            break;
        case 2:
        case 9:
            out[0] = in[0];
            out[1] = in[1];
            out[2] = in[2];
            break;
        case 3:
        case 10:
        case 12:
        case 16:
            out[0] = in[2];
            out[1] = in[1];
            out[2] = in[0];
            if (image.sourceFormat == 12)
                out[3] = in[3];
            break;
        case 5:
        case 6:
            out[0] = out[1] = out[2] = in[0];
            if (image.sourceFormat == 6)
                out[3] = in[1];
            break;
        case 8:
            out[0] = out[1] = out[2] = 255;
            out[3] = in[0];
            break;
        case 22:
            out[0] = in[0];
            out[1] = in[1];
            out[2] = 255;
            break;
        default: {
            const uint16_t value = uint16_t(in[0]) | (uint16_t(in[1]) << 8);
            if (image.sourceFormat == 19)
            {
                out[0] = uint8_t(((value >> 8) & 15) * 17);
                out[1] = uint8_t(((value >> 4) & 15) * 17);
                out[2] = uint8_t((value & 15) * 17);
                out[3] = uint8_t((value >> 12) * 17);
            }
            else if (image.sourceFormat == 18 || image.sourceFormat == 21)
            {
                out[0] = uint8_t(((value >> 10) & 31) * 255 / 31);
                out[1] = uint8_t(((value >> 5) & 31) * 255 / 31);
                out[2] = uint8_t((value & 31) * 255 / 31);
                if (image.sourceFormat == 21)
                    out[3] = (value & 0x8000) ? 255 : 0;
            }
            else
            {
                out[0] = uint8_t(((value >> 11) & 31) * 255 / 31);
                out[1] = uint8_t(((value >> 5) & 63) * 255 / 63);
                out[2] = uint8_t((value & 31) * 255 / 31);
                if (image.sourceFormat == 4)
                    std::swap(out[0], out[2]);
            }
            break;
        }
        }
        if ((image.sourceFormat == 9 || image.sourceFormat == 10) && out[0] == 0 && out[1] == 0 && out[2] == 255)
            out[3] = 0;
    }
    return image;
}
}
