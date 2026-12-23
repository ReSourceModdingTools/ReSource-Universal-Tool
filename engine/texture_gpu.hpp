#pragma once
#include "foundation/core.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <cstdlib>
namespace rsr
{
namespace tex_stream
{
struct Slot;
ID3D11ShaderResourceView *slot_srv(Slot *);
} // texture_streaming.cpp
struct GpuTexture
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view; // empty for auto-full slots; bind via GetSRV()
    std::shared_ptr<tex_stream::Slot> stream;              // set when streamed (texture_streaming.hpp)
    bool has_view() const { return stream || view; }
    ID3D11ShaderResourceView *GetSRV() const { return stream ? tex_stream::slot_srv(stream.get()) : view.Get(); }
    unsigned width = 0, height = 0, slices = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    unsigned depth = 1, mips = 1;
    bool cube = false, volume = false;
    std::uint64_t bytes = 0; // uploaded payload bytes (selected subresources)
};
// Bounded DDS DX10 2D/array upload. Caller can request a singleton-array view.
GpuTexture upload_dds(ID3D11Device *device, std::span<const uint8_t> dds, bool array_view = false,
                      bool highest_mip_only = false, unsigned max_dimension = 0, bool require_shared = false);
// Shared mip-cap rule used by upload_dds and the streamer: leading mips dropped so
// max(w,h)<=max_dimension (block formats keep 4-multiples).
unsigned dds_cap_skip(unsigned width, unsigned height, unsigned mips, bool block, unsigned max_dimension);
bool dds_format_is_block(unsigned dxgi_format);
std::uint64_t texture_shared_failures();
/* Large GPU-only buffers (DEFAULT/IMMUTABLE, no CPU access): WDDM charges every non-shared D3D11
   allocation to process private commit (sysmem backing reservation); MISC_SHARED allocations are
   not charged (measured: 256 MiB VB -> 286 vs 4 MiB).
   Same VRAM, same data, same binding; falls back to a plain buffer if the driver rejects sharing. */
inline HRESULT create_gpu_buffer(ID3D11Device *device, const D3D11_BUFFER_DESC &desc,
                                 const D3D11_SUBRESOURCE_DATA *data, ID3D11Buffer **out)
{
    static const bool shared_ok = [] {
        const char *e = std::getenv("RUT_BUFFER_NO_SHARED");
        return !(e && *e == '1');
    }();
    if (shared_ok && desc.ByteWidth >= (1u << 20) && !desc.CPUAccessFlags && !desc.MiscFlags &&
        (desc.Usage == D3D11_USAGE_DEFAULT || desc.Usage == D3D11_USAGE_IMMUTABLE))
    {
        D3D11_BUFFER_DESC shared = desc;
        shared.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        if (SUCCEEDED(device->CreateBuffer(&shared, data, out)))
            return S_OK;
    }
    return device->CreateBuffer(&desc, data, out);
}
// Texture size maxima of the device's feature level (D3D spec values, queried, never tuned).
struct GpuTextureLimits
{
    unsigned dimension_2d = 0, dimension_3d = 0, array_slices = 0, cube_dimension = 0;
};
inline GpuTextureLimits gpu_texture_limits(ID3D11Device *device)
{
    const auto level = device->GetFeatureLevel();
    if (level >= D3D_FEATURE_LEVEL_11_0)
        return {D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION,
                D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION, D3D11_REQ_TEXTURECUBE_DIMENSION};
    if (level >= D3D_FEATURE_LEVEL_10_0)
        // D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION, _TEXTURE3D_U_V_OR_W_, _TEXTURE2D_ARRAY_AXIS_, _TEXTURECUBE_
        return {8192, 2048, 512, 8192};
    if (level >= D3D_FEATURE_LEVEL_9_3)
        return {D3D_FL9_3_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D_FL9_1_REQ_TEXTURE3D_U_V_OR_W_DIMENSION, 1,
                D3D_FL9_3_REQ_TEXTURECUBE_DIMENSION};
    return {D3D_FL9_1_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D_FL9_1_REQ_TEXTURE3D_U_V_OR_W_DIMENSION, 1,
            D3D_FL9_1_REQ_TEXTURECUBE_DIMENSION};
}
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_subresource_view(ID3D11Device *, ID3D11ShaderResourceView *,
                                                                          unsigned layer, unsigned mip);
}
