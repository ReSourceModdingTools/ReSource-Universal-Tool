#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct VtfPreviewInfo
{
    unsigned width = 0, height = 0, frames = 0, faces = 0, depth = 0, mips = 0;
};
VtfPreviewInfo inspect_vtf_preview(std::span<const std::uint8_t>);
// Selects the authored original subresource and emits one 2D DX10 DDS. With
// default alpha options, compressed bytes remain unchanged. CPU alpha override
// is supported for decoded RGBA8 only; compressed/float formats require the
// TextureCanvas alpha shader override and must use default arguments here.
Bytes vtf_preview_dds(std::span<const std::uint8_t>, unsigned mip, unsigned frame, unsigned face, unsigned slice,
                      bool show_alpha = true, bool invert_alpha = false);
}
