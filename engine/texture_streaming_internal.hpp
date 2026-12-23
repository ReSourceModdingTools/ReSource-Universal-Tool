#pragma once
// Internal glue between texture_streaming.cpp and the texture loaders (model_material.cpp).
#include "engine/texture_gpu.hpp"
#include <functional>
#include <span>
#include <vector>
namespace rsr::tex_stream
{
// Single-slice 2D payload including all mips from skip onward.
std::uint64_t mip_payload(unsigned format, unsigned width, unsigned height, unsigned mips, unsigned skip);
// Uploads one chain (full or small) for eligible textures. The
// returned GpuTexture carries a stream slot (GetSRV() then returns the current, possibly upgraded, view).
// reread must return the same full DDS again (called on a worker thread).
GpuTexture make_streamed(ID3D11Device *device, std::span<const std::uint8_t> dds, unsigned max_dimension,
                         std::function<std::vector<std::uint8_t>()> reread);
// The texture was uploaded whole and stays so unless memory runs short: its source is not needed meanwhile.
bool holds_every_mip(const GpuTexture &texture);
// Upload worker only. Caller verifies that the preview profile kept the authored top mip.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pin_full_view(const GpuTexture &texture);
void request_slot(Slot *slot, std::uint32_t wanted_dim);
}
