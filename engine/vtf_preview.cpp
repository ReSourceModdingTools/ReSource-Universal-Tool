// Original adapter around our authored Alpha vtf_preview.h (vtf_decode.hpp).
// No upstream stock model/texture parser or decoder source is copied here.
#include "formats/vtf_preview.hpp"
#include "engine/vtf_decode.hpp"
namespace rsr
{
VtfPreviewInfo inspect_vtf_preview(std::span<const std::uint8_t> bytes)
{
    using VPKTexture::Read;
    const auto magic = Read<std::uint32_t>(bytes, 0), major = Read<std::uint32_t>(bytes, 4),
               minor = Read<std::uint32_t>(bytes, 8), header = Read<std::uint32_t>(bytes, 12);
    if (magic != 0x00465456 || major != 7 || minor > 5)
        throw Error("VTF preview requires a PC VTF 7.0 through 7.5");
    if (header < (minor >= 3 ? 80u : minor >= 2 ? 65u : 63u) || header > bytes.size())
        throw Error("VTF preview header extent is invalid");
    VtfPreviewInfo out;
    out.width = Read<std::uint16_t>(bytes, 16);
    out.height = Read<std::uint16_t>(bytes, 18);
    out.frames = Read<std::uint16_t>(bytes, 24);
    out.depth = minor >= 2 ? Read<std::uint16_t>(bytes, 63) : 1;
    out.mips = Read<std::uint8_t>(bytes, 56);
    out.faces = 1;
    if (Read<std::uint32_t>(bytes, 20) & 0x4000)
        out.faces = minor < 5 && Read<std::uint16_t>(bytes, 26) != 0xffff ? 7 : 6;
    // 16384 is D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION, the largest side the preview's GPU texture accepts.
    // Frame, face and slice counts are bounded by the resource data Decode validates, not by a fixed cap.
    if (!out.width || !out.height || out.width > 16384 || out.height > 16384 || !out.frames || !out.depth ||
        !out.mips)
        throw Error("VTF dimensions/counts exceed preview profile");
    unsigned maximum = 1;
    for (auto size = std::max({out.width, out.height, out.depth}); size > 1; size >>= 1)
        ++maximum;
    if (out.mips > maximum)
        throw Error("VTF mip count exceeds dimensions");
    // The original reader validates resource tables/offsets without allocating a
    // full-resolution image. Other selected frames/faces are checked on demand.
    (void)VPKTexture::Decode(bytes, out.mips - 1, 0, 0, 0);
    return out;
}
Bytes vtf_preview_dds(std::span<const std::uint8_t> bytes, unsigned mip, unsigned frame, unsigned face, unsigned slice,
                      bool show_alpha, bool invert_alpha)
{
    const auto info = inspect_vtf_preview(bytes);
    if (mip >= info.mips || frame >= info.frames || face >= info.faces || slice >= std::max(1u, info.depth >> mip))
        throw Error("VTF subresource selection exceeds authored bounds");
    auto image = VPKTexture::Decode(bytes, mip, frame, face, slice);
    if (!show_alpha || invert_alpha)
    {
        if (image.format != DXGI_FORMAT_R8G8B8A8_UNORM)
            throw Error("This VTF alpha override requires the GPU canvas alpha shader; use unmodified DDS blocks");
        VPKTexture::ApplyAlpha(image.pixels, show_alpha, invert_alpha);
    }
    Bytes dds(148 + image.pixels.size());
    auto put = [&](unsigned at, unsigned value) {
        for (unsigned n = 0; n < 4; ++n)
            dds[at + n] = static_cast<std::uint8_t>(value >> (8 * n));
    };
    put(0, 0x20534444);
    put(4, 124);
    put(8, 0x1007);
    put(12, image.height);
    put(16, image.width);
    put(28, 1);
    put(76, 32);
    put(80, 4);
    put(84, 0x30315844);
    put(108, 0x1000);
    put(128, image.format);
    put(132, 3);
    put(140, 1);
    std::copy(image.pixels.begin(), image.pixels.end(), dds.begin() + 148);
    return dds;
}
}
