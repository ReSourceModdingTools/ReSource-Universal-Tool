#include "engine/texture_streaming_internal.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
namespace rsr
{
namespace
{
std::atomic<std::uint64_t> g_shared_fail{0}, g_upload_bytes{0}, g_upload_count{0}, g_dup_bytes{0}, g_dup_count{0};
// Diagnostic: content key = size + FNV over header and payload samples; counts byte-identical re-uploads.
void note_upload(std::span<const uint8_t> dds, std::uint64_t bytes)
{
    std::uint64_t h = 1469598103934665603ull ^ dds.size();
    auto mix = [&](std::size_t from, std::size_t n) {
        for (std::size_t i = from; i < std::min(dds.size(), from + n); ++i)
        {
            h ^= dds[i];
            h *= 1099511628211ull;
        }
    };
    mix(0, 4096);
    if (dds.size() > 8192)
        mix(dds.size() / 2, 4096);
    mix(dds.size() > 4096 ? dds.size() - 4096 : 0, 4096);
    static std::mutex m;
    static std::unordered_map<std::uint64_t, unsigned> seen;
    bool dup;
    {
        std::lock_guard lock(m);
        dup = seen[h]++ > 0;
    }
    g_upload_bytes += bytes;
    ++g_upload_count;
    if (dup)
    {
        g_dup_bytes += bytes;
        ++g_dup_count;
    }
}
D3D11_USAGE upload_usage()
{
    static const D3D11_USAGE u = [] {
        const char *e = std::getenv("RUT_TEXTURE_USAGE_DEFAULT");
        return e && *e == '1' ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
    }();
    return u;
}
}
std::string texture_upload_stats()
{
    return "tex uploads=" + std::to_string(g_upload_count.load()) +
           " MiB=" + std::to_string(g_upload_bytes.load() >> 20) + " dup=" + std::to_string(g_dup_count.load()) +
           " dupMiB=" + std::to_string(g_dup_bytes.load() >> 20);
}
unsigned dds_cap_skip(unsigned width, unsigned height, unsigned mips, bool block, unsigned max_dimension)
{
    unsigned skip = 0;
    if (max_dimension)
        while (skip + 1 < mips && std::max(width >> skip, height >> skip) > max_dimension &&
               (!block || ((width >> (skip + 1)) % 4 == 0 && (height >> (skip + 1)) % 4 == 0)))
            ++skip;
    return skip;
}
bool dds_format_is_block(unsigned f)
{
    return (f >= 70 && f <= 84) || (f >= 94 && f <= 99);
}
std::uint64_t texture_shared_failures()
{
    return g_shared_fail.load();
}
namespace
{
struct Layout
{
    unsigned block = 0, bytes = 0;
    explicit Layout(unsigned format)
    {
        switch (format)
        {
        case 71:
        case 72:
        case 80:
        case 81:
            block = 8;
            break;
        case 74:
        case 75:
        case 77:
        case 78:
        case 83:
        case 84:
        case 95:
        case 96:
        case 98:
        case 99:
            block = 16;
            break;
        case 2:
            bytes = 16;
            break;
        case 6:
            bytes = 12;
            break;
        case 10:
        case 11:
        case 13:
        case 16:
            bytes = 8;
            break;
        case 24:
        case 26:
        case 28:
        case 29:
        case 31:
        case 34:
        case 35:
        case 37:
        case 40:
        case 41:
        case 67:
        case 87:
        case 88:
        case 89:
        case 91:
        case 93:
            bytes = 4;
            break;
        case 49:
        case 51:
        case 54:
        case 55:
        case 56:
        case 58:
            bytes = 2;
            break;
        case 61:
        case 63:
        case 65:
            bytes = 1;
            break;
        default:
            throw Error("GPU upload unsupported DDS format (integer texture sampling requires its own shader)");
        }
    }
    unsigned pitch(unsigned w) const { return block ? ((w + 3) / 4) * block : w * bytes; }
    size_t plane(unsigned w, unsigned h) const { return size_t(pitch(w)) * (block ? (h + 3) / 4 : h); }
};
}
std::uint64_t tex_stream::mip_payload(unsigned format, unsigned width, unsigned height, unsigned mips, unsigned skip)
{
    const Layout layout(format);
    std::uint64_t n = 0;
    for (unsigned i = skip; i < mips; ++i)
        n += layout.plane(std::max(1u, width >> i), std::max(1u, height >> i));
    return n;
}
GpuTexture upload_dds(ID3D11Device *device, std::span<const uint8_t> dds, bool array_view, bool highest_mip_only,
                      unsigned max_dimension, bool require_shared)
{
    if (!device)
        throw Error("Texture upload requires a D3D11 device");
    View v{dds};
    v.require(0, 148);
    if (v.u32(0) != 0x20534444 || v.u32(4) != 124 || v.u32(76) != 32 || v.u32(84) != 0x30315844)
        throw Error("GPU upload requires DX10 DDS");
    const auto dimension = v.u32(132), misc = v.u32(136);
    const bool volume = dimension == 4, cube = (misc & 4) != 0;
    if ((dimension != 3 && !volume) || (volume && cube))
        throw Error("GPU DDS resource dimension or flags are unsupported");
    const auto limits = gpu_texture_limits(device);
    auto declaredSlices = v.u32(140);
    if (!declaredSlices || declaredSlices > limits.array_slices || (volume && declaredSlices != 1))
        throw Error("GPU DDS array size exceeds supported profile");
    auto width = v.u32(16), height = v.u32(12), depth = volume ? v.u32(24) : 1, mips = std::max(1u, v.u32(28)),
         format = v.u32(128);
    const Layout layout(format);
    const unsigned block = layout.block;
    unsigned maximum = 1;
    for (auto n = std::max({width, height, depth}); n > 1; n >>= 1)
        ++maximum;
    if (!width || !height || !depth ||
        width > (cube     ? limits.cube_dimension
                 : volume ? limits.dimension_3d
                          : limits.dimension_2d) ||
        height > (cube     ? limits.cube_dimension
                  : volume ? limits.dimension_3d
                           : limits.dimension_2d) ||
        depth > limits.dimension_3d || mips > maximum || cube && width != height || volume && block)
        throw Error("GPU texture dimensions/mips exceed the device limits");
    const unsigned slices = cube ? declaredSlices * 6 : declaredSlices;
    if (slices > limits.array_slices)
        throw Error("GPU array exceeds D3D11 slice capacity");
    // max_dimension: drop leading mips (preview memory cap); at least one mip stays.
    const unsigned skip = volume ? 0u : dds_cap_skip(width, height, mips, block != 0, max_dimension);
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    data.reserve(std::size_t(volume ? 1 : slices) * (highest_mip_only ? 1 : mips - skip));
    size_t cursor = 148;
    // Uploaded bytes: each kept subresource, with volume mips at their own depth.
    std::uint64_t payload = 0;
    for (unsigned slice = 0; slice < (volume ? 1 : slices); ++slice)
        for (unsigned i = 0; i < mips; ++i)
        {
            auto w = std::max(1u, width >> i), h = std::max(1u, height >> i), d = std::max(1u, depth >> i);
            auto pitch = layout.pitch(w);
            auto plane = layout.plane(w, h), size = plane * d;
            v.require(cursor, size);
            if (i >= skip && (!highest_mip_only || i == skip))
            {
                data.push_back({dds.data() + cursor, pitch, static_cast<UINT>(plane)});
                payload += size;
            }
            cursor += size;
        }
    if (cursor != dds.size())
        throw Error("GPU DDS payload size mismatch");
    width = std::max(1u, width >> skip);
    height = std::max(1u, height >> skip);
    mips -= skip;
    note_upload(dds, payload);
    const auto gpuFormat = DXGI_FORMAT(format == 40 ? 41 : format == 55 ? 56 : format);
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    if (volume)
    {
        D3D11_TEXTURE3D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Depth = depth;
        desc.MipLevels = highest_mip_only ? 1 : mips;
        desc.Format = gpuFormat;
        desc.Usage = upload_usage();
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        Microsoft::WRL::ComPtr<ID3D11Texture3D> texture;
        if (FAILED(device->CreateTexture3D(&desc, data.data(), &texture)))
            throw Error("D3D11 rejected volume upload");
        resource = texture;
    }
    else
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = highest_mip_only ? 1 : mips;
        desc.ArraySize = slices;
        desc.Format = gpuFormat;
        desc.SampleDesc.Count = 1;
        desc.Usage = upload_usage();
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        // WDDM charges every non-shared D3D11 texture to process private commit (sysmem backing
        // reservation, never resident); MISC_SHARED allocations are not charged. Same VRAM, same data.
        {
            static const bool shared_ok = [] {
                const char *e = std::getenv("RUT_TEXTURE_NO_SHARED");
                return !(e && *e == '1');
            }();
            if (shared_ok)
            {
                D3D11_TEXTURE2D_DESC sd = desc;
                sd.Usage = D3D11_USAGE_DEFAULT;
                sd.MiscFlags |= D3D11_RESOURCE_MISC_SHARED;
                const HRESULT hr = device->CreateTexture2D(&sd, data.data(), &texture);
                if (FAILED(hr))
                {
                    texture.Reset();
                    if (g_shared_fail++ == 0)
                        std::fprintf(stderr,
                                     "tex-upload: shared allocation rejected (hr=0x%08lx, %ux%u mips %u fmt %u)\n",
                                     (unsigned long)hr, width, height, mips, format);
                    if (require_shared)
                        throw Error("D3D11 rejected shared texture allocation");
                }
            }
        }
        if (!texture && FAILED(device->CreateTexture2D(&desc, data.data(), &texture)))
            throw Error("D3D11 rejected texture upload");
        resource = texture;
    }
    GpuTexture result;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = gpuFormat;
    if (volume)
    {
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
        srv.Texture3D.MipLevels = highest_mip_only ? 1 : mips;
    }
    else if (cube && !array_view)
    {
        if (declaredSlices == 1)
        {
            srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            srv.TextureCube.MipLevels = highest_mip_only ? 1 : mips;
        }
        else
        {
            srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
            srv.TextureCubeArray.MipLevels = highest_mip_only ? 1 : mips;
            srv.TextureCubeArray.NumCubes = declaredSlices;
        }
    }
    else if (array_view || slices > 1)
    {
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Texture2DArray.MipLevels = highest_mip_only ? 1 : mips;
        srv.Texture2DArray.ArraySize = slices;
    }
    else
    {
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MipLevels = highest_mip_only ? 1 : mips;
    }
    if (FAILED(device->CreateShaderResourceView(resource.Get(), &srv, &result.view)))
        throw Error("D3D11 rejected texture view");
    result.width = width;
    result.height = height;
    result.slices = volume ? depth : slices;
    result.format = DXGI_FORMAT(format);
    result.depth = depth;
    result.mips = highest_mip_only ? 1 : mips;
    result.cube = cube;
    result.volume = volume;
    result.bytes = payload;
    return result;
}
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_subresource_view(ID3D11Device *device,
                                                                          ID3D11ShaderResourceView *source,
                                                                          unsigned layer, unsigned mip)
{
    if (!device || !source)
        throw Error("Texture subresource selection requires device/view");
    Microsoft::WRL::ComPtr<ID3D11Device> owner;
    source->GetDevice(&owner);
    if (owner.Get() != device)
        throw Error("Texture subresource device mismatch");
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    source->GetResource(&resource);
    D3D11_SHADER_RESOURCE_VIEW_DESC old{};
    source->GetDesc(&old);
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> result;
    if (old.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE3D)
    {
        Microsoft::WRL::ComPtr<ID3D11Texture3D> texture;
        if (FAILED(resource.As(&texture)))
            throw Error("Volume selection requires Texture3D");
        D3D11_TEXTURE3D_DESC td{};
        texture->GetDesc(&td);
        const auto first = old.Texture3D.MostDetailedMip,
                   mips = old.Texture3D.MipLevels == UINT_MAX ? td.MipLevels - first : old.Texture3D.MipLevels;
        if (first >= td.MipLevels || mip >= mips || layer >= std::max(1u, td.Depth >> (first + mip)))
            throw Error("Volume layer/mip selection is out of range");
        D3D11_SHADER_RESOURCE_VIEW_DESC selected{};
        selected.Format = old.Format;
        selected.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
        selected.Texture3D = {first + mip, 1};
        if (FAILED(device->CreateShaderResourceView(resource.Get(), &selected, &result)))
            throw Error("D3D11 rejected volume subresource view");
        return result;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture)))
        throw Error("Texture selection requires Texture2D");
    D3D11_TEXTURE2D_DESC td{};
    texture->GetDesc(&td);
    unsigned first_layer = 0, layers = 1, first_mip = 0, mips = 0;
    if (old.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        first_mip = old.Texture2D.MostDetailedMip;
        mips = old.Texture2D.MipLevels;
    }
    else if (old.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
    {
        first_layer = old.Texture2DArray.FirstArraySlice;
        layers = old.Texture2DArray.ArraySize;
        first_mip = old.Texture2DArray.MostDetailedMip;
        mips = old.Texture2DArray.MipLevels;
    }
    else if (old.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE)
    {
        layers = 6;
        first_mip = old.TextureCube.MostDetailedMip;
        mips = old.TextureCube.MipLevels;
    }
    else if (old.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY)
    {
        first_layer = old.TextureCubeArray.First2DArrayFace;
        layers = old.TextureCubeArray.NumCubes * 6;
        first_mip = old.TextureCubeArray.MostDetailedMip;
        mips = old.TextureCubeArray.MipLevels;
    }
    else
        throw Error("Texture selection requires 2D/array/cube/volume view");
    if (first_mip >= td.MipLevels || first_layer >= td.ArraySize)
        throw Error("Texture view has invalid base subresource");
    if (mips == UINT_MAX)
        mips = td.MipLevels - first_mip;
    if (!layers || layers > td.ArraySize - first_layer || !mips || mips > td.MipLevels - first_mip || layer >= layers ||
        mip >= mips)
        throw Error("Texture layer/mip selection is out of range");
    D3D11_SHADER_RESOURCE_VIEW_DESC selected{};
    selected.Format = old.Format;
    selected.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    selected.Texture2DArray = {first_mip + mip, 1, first_layer + layer, 1};
    if (FAILED(device->CreateShaderResourceView(resource.Get(), &selected, &result)))
        throw Error("D3D11 rejected selected texture subresource");
    return result;
}
}
