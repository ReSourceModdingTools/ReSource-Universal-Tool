// Facade over our original texture GPU uploader/subresource selector and WIC
// snapshot writer. No new BC/VTF decoder or stock RSX exporter is incorporated.
#include "formats/texture_export_options.hpp"
#include "formats/settings.hpp"
#include "engine/texture_gpu.hpp"
#include "foundation/resource_pool.hpp"
#include "engine/map_graphics_device.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <d3dcompiler.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <sstream>
#include <cstring>
#include <iomanip>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
namespace rsr
{
namespace
{
using U = std::uint64_t;
using Microsoft::WRL::ComPtr;
U limit()
{
    return available_physical_memory();
} // decoded planes are held in memory
void check(HRESULT h, const char *message)
{
    if (FAILED(h))
        throw Error(std::string(message) + " (HRESULT " + std::to_string(unsigned(h)) + ")");
}
void put(Bytes &b, std::size_t at, unsigned value)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
// Same normalization as our original TextureCanvas; native DX10 bytes stay exact.
Bytes normalized(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    v.require(0, 128);
    if (v.u32(0) != 0x20534444 || v.u32(4) != 124 || v.u32(76) != 32)
        throw Error("Invalid DDS header");
    if ((v.u32(80) & 4) && v.u32(84) == 0x30315844)
    {
        v.require(128, 20);
        return Bytes(bytes.begin(), bytes.end());
    }
    const bool cube = (v.u32(112) & 0x200) != 0, volume = (v.u32(112) & 0x200000) != 0 || v.u32(24) > 1;
    if (cube && volume || cube && ((v.u32(112) & 0xfe00) != 0xfe00 || v.u32(12) != v.u32(16)))
        throw Error("Legacy DDS cube/volume declaration invalid");
    unsigned format = 0;
    if (v.u32(80) & 4)
        switch (v.u32(84))
        {
        case 0x31545844:
            format = 71;
            break;
        case 0x33545844:
            format = 74;
            break;
        case 0x35545844:
            format = 77;
            break;
        case 0x31495441:
        case 0x55344342:
            format = 80;
            break;
        case 0x32495441:
        case 0x55354342:
            format = 83;
            break;
        }
    else if ((v.u32(80) & 0x40) && v.u32(88) == 32 && v.u32(96) == 0xff00 && v.u32(104) == 0xff000000)
    {
        if (v.u32(92) == 0xff && v.u32(100) == 0xff0000)
            format = 28;
        else if (v.u32(92) == 0xff0000 && v.u32(100) == 0xff)
            format = 87;
    }
    if (!format)
        throw Error("Unsupported legacy DDS format");
    Bytes out(bytes.size() + 20);
    std::copy_n(bytes.begin(), 128, out.begin());
    std::copy(bytes.begin() + 128, bytes.end(), out.begin() + 148);
    put(out, 80, 4);
    put(out, 84, 0x30315844);
    put(out, 128, format);
    put(out, 132, volume ? 4 : 3);
    put(out, 136, cube ? 4 : 0);
    put(out, 140, 1);
    return out;
}
struct Pixel
{
    unsigned block = 0, bytes = 0;
};
Pixel pixel(unsigned f)
{
    switch (f)
    {
    case 71:
    case 72:
    case 80:
    case 81:
        return {8, 0};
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
        return {16, 0};
    case 2:
    case 3:
    case 4:
        return {0, 16};
    case 6:
    case 7:
    case 8:
        return {0, 12};
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
    case 16:
    case 17:
    case 18:
        return {0, 8};
    case 24:
    case 25:
    case 26:
    case 28:
    case 29:
    case 30:
    case 31:
    case 32:
    case 34:
    case 35:
    case 36:
    case 37:
    case 38:
    case 40:
    case 41:
    case 42:
    case 43:
    case 67:
    case 87:
    case 89:
    case 91:
        return {0, 4};
    case 49:
    case 50:
    case 51:
    case 52:
    case 54:
    case 55:
    case 56:
    case 57:
    case 58:
    case 59:
        return {0, 2};
    case 61:
    case 62:
    case 63:
    case 64:
    case 65:
        return {0, 1};
    default:
        throw Error("DDS metadata unsupported DXGI byte layout");
    }
}
TextureExportMetadata inspect_normalized(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    v.require(0, 148);
    TextureExportMetadata m;
    m.width = v.u32(16);
    m.height = v.u32(12);
    m.dxgi_format = v.u32(128);
    m.volume = v.u32(132) == 4;
    m.cube = (v.u32(136) & 4) != 0;
    m.faces = m.cube ? 6 : 1;
    m.layers = v.u32(140);
    m.depth = m.volume ? v.u32(24) : 1;
    m.mips = std::max(1u, v.u32(28));
    m.srgb = m.dxgi_format == 72 || m.dxgi_format == 75 || m.dxgi_format == 78 || m.dxgi_format == 99 ||
             m.dxgi_format == 29 || m.dxgi_format == 91;
    const auto f = pixel(m.dxgi_format);
    if ((v.u32(132) != 3 && !m.volume) || (v.u32(136) & ~4u) || !m.width || !m.height || !m.depth || !m.layers ||
        m.volume && (m.cube || m.layers != 1) || m.cube && m.width != m.height || bytes.size() > limit())
        throw Error("DDS dimensions/resource declarations exceed native profile");
    unsigned maximum = 1;
    for (auto n = std::max({m.width, m.height, m.depth}); n > 1; n >>= 1)
        ++maximum;
    if (m.mips > maximum)
        throw Error("DDS mip count exceeds dimensions");
    U cursor = 148;
    for (unsigned layer = 0; layer < m.layers; ++layer)
        for (unsigned face = 0; face < m.faces; ++face)
            for (unsigned mip = 0; mip < m.mips; ++mip)
            {
                const auto w = std::max(1u, m.width >> mip), h = std::max(1u, m.height >> mip),
                           d = std::max(1u, m.depth >> mip);
                // 64-bit block math: (w + 3) in 32 bits would wrap for widths near UINT_MAX.
                const U pitch = f.block ? (U(w) + 3) / 4 * f.block : U(w) * f.bytes,
                        rows = f.block ? (U(h) + 3) / 4 : U(h);
                if (pitch > bytes.size() / rows)
                    throw Error("DDS subresource exceeds the file");
                const U plane = pitch * rows;
                for (unsigned slice = 0; slice < d; ++slice)
                {
                    v.require(cursor, plane);
                    m.subresources.push_back({layer, face, mip, slice, w, h, cursor, plane, pitch});
                    cursor += plane;
                }
            }
    if (cursor != bytes.size())
        throw Error("DDS native subresource byte count mismatch");
    return m;
}
std::string metadata(const TextureExportMetadata &m, std::span<const std::uint8_t> original)
{
    View v{original};
    const auto header = (v.u32(80) & 4) && v.u32(84) == 0x30315844 ? 148u : 128u;
    std::ostringstream out;
    out << R"({"schema":"resource-texture-native-dds-v1","width":)" << m.width << R"(,"height":)" << m.height
        << R"(,"depth":)" << m.depth << R"(,"mips":)" << m.mips << R"(,"layers":)" << m.layers << R"(,"faces":)"
        << m.faces << R"(,"dxgiFormat":)" << m.dxgi_format << R"(,"cube":)" << (m.cube ? "true" : "false")
        << R"(,"volume":)" << (m.volume ? "true" : "false") << R"(,"srgb":)" << (m.srgb ? "true" : "false")
        << R"(,"ddsHeaderHex":")";
    for (auto b : v.slice(0, header).bytes)
        out << std::hex << std::setw(2) << std::setfill('0') << unsigned(b);
    out << std::dec << R"(","subresources":[)";
    bool comma = false;
    for (auto &s : m.subresources)
    {
        if (comma)
            out << ',';
        comma = true;
        out << R"({"layer":)" << s.layer << R"(,"face":)" << s.face << R"(,"mip":)" << s.mip << R"(,"slice":)"
            << s.slice << R"(,"width":)" << s.width << R"(,"height":)" << s.height << R"(,"offset":)" << s.offset
            << R"(,"bytes":)" << s.bytes << R"(,"rowPitch":)" << s.row_pitch << '}';
    }
    out << "]}\n";
    return out.str();
}
constexpr char shader[] = R"HLSL(
Texture2DArray image:register(t0);Texture3D volume:register(t1);
cbuffer Selection:register(b0){uint isVolume;uint zSlice;uint srgb;uint alphaMode;};
float4 vs(uint id:SV_VertexID):SV_POSITION{float2 uv=float2(id==2?2:0,id==1?2:0);return float4(uv.x*2-1,1-uv.y*2,0,1);}
float4 ps(float4 pos:SV_POSITION):SV_Target{
  int2 pixel=int2(pos.xy);
  float4 c=isVolume?volume.Load(int4(pixel,zSlice,0)):image.Load(int4(pixel,0,0));
  if(srgb)c.rgb=lerp(12.92*c.rgb,1.055*pow(max(c.rgb,0),1.0/2.4)-.055,step(.0031308,c.rgb));
  if(alphaMode==1)c.a=1;else if(alphaMode==2)c.a=1-c.a;
  return c;}
)HLSL";
Bytes png(unsigned width, unsigned height, std::span<const std::uint8_t> rgba)
{
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        check(apartment, "PNG COM apartment");
    struct Apartment
    {
        bool owned;
        ~Apartment()
        {
            if (owned)
                CoUninitialize();
        }
    } guard{SUCCEEDED(apartment)};
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
          "PNG factory");
    ComPtr<IStream> stream;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &stream), "PNG memory stream");
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "PNG encoder");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "PNG encoder initialize");
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    check(encoder->CreateNewFrame(&frame, &properties), "PNG frame");
    check(frame->Initialize(properties.Get()), "PNG frame initialize");
    check(frame->SetSize(width, height), "PNG size");
    check(frame->SetResolution(96, 96), "PNG resolution");
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppRGBA;
    check(frame->SetPixelFormat(&format), "PNG pixel format");
    Bytes converted;
    auto *pixels = const_cast<BYTE *>(rgba.data());
    if (IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA))
    {
        converted.assign(rgba.begin(), rgba.end());
        for (size_t i = 0; i < converted.size(); i += 4)
            std::swap(converted[i], converted[i + 2]);
        pixels = converted.data();
    }
    else if (!IsEqualGUID(format, GUID_WICPixelFormat32bppRGBA))
        throw Error("PNG encoder did not accept lossless RGBA/BGRA input");
    // WIC takes UINT strides and buffer sizes; write in row bands so planes above 4 GiB stay exact.
    const U stride = U(width) * 4;
    if (stride > UINT_MAX || rgba.size() != stride * height)
        throw Error("PNG pixel extent does not match its RGBA buffer");
    const U band = std::max<U>(1, UINT_MAX / stride);
    for (U row = 0; row < height;)
    {
        const auto rows = static_cast<UINT>(std::min<U>(band, height - row));
        check(frame->WritePixels(rows, UINT(stride), UINT(stride * rows), pixels + row * stride), "PNG pixels");
        row += rows;
    }
    check(frame->Commit(), "PNG frame commit");
    check(encoder->Commit(), "PNG commit");
    STATSTG stat{};
    check(stream->Stat(&stat, STATFLAG_NONAME), "PNG stream size");
    if (stat.cbSize.QuadPart > limit())
        throw Error("PNG exceeds available memory");
    Bytes output;
    output.resize(size_t(stat.cbSize.QuadPart));
    LARGE_INTEGER zero{};
    check(stream->Seek(zero, STREAM_SEEK_SET, nullptr), "PNG rewind");
    // IStream::Read takes a ULONG count; read in chunks so outputs above 4 GiB are not truncated.
    for (std::size_t done = 0; done < output.size();)
    {
        const auto want = static_cast<ULONG>(std::min<std::size_t>(output.size() - done, ULONG_MAX));
        ULONG got = 0;
        check(stream->Read(output.data() + done, want, &got), "PNG read");
        if (!got)
            throw Error("Incomplete PNG memory read");
        done += got;
    }
    return output;
}
class Decoder
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;

  public:
    Decoder()
    {
        {
            auto gpu = create_map_hardware_device();
            device = gpu.device;
            context = gpu.context;
        }
        ComPtr<ID3DBlob> vertex, pixel, error;
        check(D3DCompile(shader, sizeof(shader) - 1, "ReSource native texture export", nullptr, nullptr, "vs", "vs_4_0",
                         D3DCOMPILE_ENABLE_STRICTNESS, 0, &vertex, &error),
              "PNG vertex shader");
        check(D3DCompile(shader, sizeof(shader) - 1, "ReSource native texture export", nullptr, nullptr, "ps", "ps_4_0",
                         D3DCOMPILE_ENABLE_STRICTNESS, 0, &pixel, &error),
              "PNG pixel shader");
        check(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs),
              "PNG vertex shader creation");
        check(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ps),
              "PNG pixel shader creation");
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 16;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device->CreateBuffer(&cb, nullptr, &constants), "PNG constants");
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode = D3D11_FILL_SOLID;
        rs.CullMode = D3D11_CULL_NONE;
        rs.DepthClipEnable = TRUE;
        check(device->CreateRasterizerState(&rs, &raster), "PNG raster");
        D3D11_DEPTH_STENCIL_DESC ds{};
        check(device->CreateDepthStencilState(&ds, &depth), "PNG depth state");
    }
    ExportResult convert(const Bytes &dds, const TextureExportMetadata &metadata,
                         const std::vector<TextureSubresource> &selections, std::string_view stem,
                         TextureExportAlpha alpha)
    {
        NativeResourceRequest request;
        request.device = device.Get();
        request.wait =
            std::chrono::milliseconds(std::int64_t(rsr::runtime_setting("exportLeaseWaitSeconds", 5) * 1000));
        request.vram_bytes =
            std::uint64_t(dds.size()) + std::uint64_t(metadata.width) * metadata.height * 16 + 32ull * 1024 * 1024;
        NativeResourceLease resources(request);
        auto texture = upload_dds(device.Get(), dds, true);
        ExportResult result;
        // GPU decode and readback stay serial on this device; PNG encoding of the read-back planes runs in parallel.
        std::vector<Bytes> planes;
        planes.reserve(selections.size());
        U staged = 0, largest = 0;
        for (const auto &s : selections)
        {
            auto view = texture_subresource_view(device.Get(), texture.GetSRV(),
                                                 metadata.volume ? s.slice : s.layer * metadata.faces + s.face, s.mip);
            const U pixel_bytes = U(s.width) * s.height * 4, available = limit();
            if (pixel_bytes > available || staged > available - pixel_bytes)
                throw Error("PNG planes exceed available memory");
            staged += pixel_bytes;
            largest = std::max(largest, pixel_bytes);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = s.width;
            desc.Height = s.height;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> target;
            ComPtr<ID3D11RenderTargetView> rtv;
            check(device->CreateTexture2D(&desc, nullptr, &target), "PNG target");
            check(device->CreateRenderTargetView(target.Get(), nullptr, &rtv), "PNG target view");
            auto *draw = rtv.Get();
            context->OMSetRenderTargets(1, &draw, nullptr);
            context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            context->OMSetDepthStencilState(depth.Get(), 0);
            context->RSSetState(raster.Get());
            D3D11_VIEWPORT viewport{0, 0, float(s.width), float(s.height), 0, 1};
            context->RSSetViewports(1, &viewport);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(vs.Get(), nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(ps.Get(), nullptr, 0);
            const unsigned selection[] = {metadata.volume ? 1u : 0u, s.slice, metadata.srgb ? 1u : 0u, unsigned(alpha)};
            context->UpdateSubresource(constants.Get(), 0, nullptr, selection, 0, 0);
            auto *cb = constants.Get();
            context->PSSetConstantBuffers(0, 1, &cb);
            ID3D11ShaderResourceView *views[] = {metadata.volume ? nullptr : view.Get(),
                                                 metadata.volume ? view.Get() : nullptr};
            context->PSSetShaderResources(0, 2, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView *empty[2]{};
            context->PSSetShaderResources(0, 2, empty);
            context->OMSetRenderTargets(0, nullptr, nullptr);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> staging;
            check(device->CreateTexture2D(&desc, nullptr, &staging), "PNG readback allocation");
            context->CopyResource(staging.Get(), target.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "PNG GPU readback");
            Bytes rgba(static_cast<size_t>(pixel_bytes));
            const U row_bytes = U(s.width) * 4;
            const auto *source = static_cast<const std::uint8_t *>(mapped.pData);
            if (mapped.RowPitch == row_bytes)
                std::memcpy(rgba.data(), source, size_t(pixel_bytes));
            else
                for (unsigned row = 0; row < s.height; ++row)
                    std::memcpy(rgba.data() + U(row) * row_bytes, source + U(row) * mapped.RowPitch, row_bytes);
            context->Unmap(staging.Get(), 0);
            planes.push_back(std::move(rgba));
        }
        context->ClearState();
        std::vector<Bytes> encoded(selections.size());
        map::ParallelOptions parallel;
        parallel.memory_budget_bytes = map::map_memory_budget(0);
        parallel.bytes_per_worker = std::max<std::size_t>(1, size_t(largest));
        map::map_parallel_for(selections.size(), parallel, [&](std::size_t i) {
            encoded[i] = png(selections[i].width, selections[i].height, planes[i]);
            Bytes().swap(planes[i]);
        });
        U total = 0;
        for (std::size_t i = 0; i < selections.size(); ++i)
        {
            const auto &s = selections[i];
            const U available = limit();
            if (total > available || encoded[i].size() > available - total)
                throw Error("PNG selection exceeds available memory aggregate output");
            total += encoded[i].size();
            std::string path(stem);
            if (selections.size() > 1 || metadata.layers > 1 || metadata.faces > 1 || metadata.volume ||
                metadata.mips > 1)
                path += "_layer" + std::to_string(s.layer) + "_face" + std::to_string(s.face) + "_mip" +
                        std::to_string(s.mip) + "_slice" + std::to_string(s.slice);
            result.files.push_back({path + ".png", std::move(encoded[i])});
        }
        return result;
    }
};
thread_local std::unique_ptr<Decoder> thread_decoder;
std::vector<TextureSubresource> select(const TextureExportMetadata &metadata, const TextureExportOptions &o)
{
    if (o.mip && *o.mip >= metadata.mips || o.layer && *o.layer >= metadata.layers ||
        o.face && *o.face >= metadata.faces || o.slice && !metadata.volume && *o.slice)
        throw Error("Texture export selector outside resource");
    if (o.face && !metadata.cube && *o.face != 0)
        throw Error("Nonzero texture face selection requires cubemap");
    std::vector<TextureSubresource> out;
    for (const auto &s : metadata.subresources)
    {
        if (o.mip ? s.mip != *o.mip : !o.all_mips && s.mip != 0)
            continue;
        if (o.layer && s.layer != *o.layer || o.face && s.face != *o.face || o.slice && s.slice != *o.slice)
            continue;
        out.push_back(s);
    }
    if (out.empty())
        throw Error("Texture export selection is empty or volume slice is out of range");
    return out;
}
std::string stem(std::string_view name)
{
    auto path = checked_relative(name);
    path.replace_extension();
    return path_text(path);
}
}
Bytes encode_texture_png(unsigned width, unsigned height, std::span<const std::uint8_t> rgba)
{
    if (!width || !height || std::uint64_t(width) * height * 4 != rgba.size())
        throw Error("Invalid atlas PNG pixel extent");
    if (rgba.size() > limit())
        throw Error("Atlas PNG exceeds available memory");
    return png(width, height, rgba);
}
void release_texture_export_thread_resources()
{
    thread_decoder.reset();
}
TextureExportMetadata inspect_texture_dds(std::span<const std::uint8_t> bytes)
{
    auto image = normalized(bytes);
    auto result = inspect_normalized(image);
    if (image.size() != bytes.size())
        for (auto &s : result.subresources)
            s.offset -= 20;
    return result;
}
std::string texture_dds_metadata_json(std::span<const std::uint8_t> bytes)
{
    return metadata(inspect_texture_dds(bytes), bytes);
}
ExportResult export_texture_dds_options(std::span<const std::uint8_t> bytes, std::string_view output_name,
                                        TextureExportOptions options)
{
    const auto base = stem(output_name);
    auto image = normalized(bytes);
    auto info = inspect_normalized(image);
    const auto selection = select(info, options);
    ExportResult result;
    if (options.format == TextureExportFormat::png)
    {
        if (!thread_decoder)
            thread_decoder = std::make_unique<Decoder>();
        result = thread_decoder->convert(image, info, selection, base, options.alpha);
    }
    else if (options.format == TextureExportFormat::dds)
    {
        if (options.all_mips && !options.mip && !options.layer && !options.face && !options.slice)
            result.files.push_back({base + ".dds", Bytes(bytes.begin(), bytes.end())});
        else
            for (const auto &s : selection)
            {
                Bytes plane(image.begin(), image.begin() + 148);
                put(plane, 8, 0x1007 | (pixel(info.dxgi_format).block ? 0x80000 : 8));
                put(plane, 12, s.height);
                put(plane, 16, s.width);
                put(plane, 20, unsigned(pixel(info.dxgi_format).block ? s.bytes : s.row_pitch));
                put(plane, 24, 0);
                put(plane, 28, 1);
                put(plane, 108, 0x1000);
                put(plane, 112, 0);
                put(plane, 132, 3);
                put(plane, 136, 0);
                put(plane, 140, 1);
                plane.insert(plane.end(), image.begin() + size_t(s.offset), image.begin() + size_t(s.offset + s.bytes));
                auto path = base + "_layer" + std::to_string(s.layer) + "_face" + std::to_string(s.face) + "_mip" +
                            std::to_string(s.mip) + "_slice" + std::to_string(s.slice) + ".dds";
                result.files.push_back({std::move(path), std::move(plane)});
            }
    }
    if (options.include_metadata || options.format == TextureExportFormat::metadata)
    {
        auto json = texture_dds_metadata_json(bytes);
        result.files.push_back({base + ".json", Bytes(json.begin(), json.end())});
    }
    if (options.format == TextureExportFormat::png)
        result.warnings.push_back("PNG stores native decoded RGBA8 with straight alpha; sRGB sources retain encoded "
                                  "RGB. HDR/signed values are clamped to PNG8 range without invented tonemapping. "
                                  "Native DDS preserves full original precision.");
    return result;
}
ExportResult export_vtf_options(std::span<const std::uint8_t> bytes, std::string_view name,
                                TextureExportOptions options)
{
    auto path = checked_relative(name);
    path.replace_extension(".dds");
    auto native = export_vtf_dds(bytes, path_text(path));
    if (native.files.size() != 1)
        throw Error("VTF conversion did not produce one DDS");
    auto result = export_texture_dds_options(native.files[0].bytes, native.files[0].path, options);
    result.warnings.insert(result.warnings.end(), native.warnings.begin(), native.warnings.end());
    return result;
}
ExportResult export_texture_asset_options(const Package &p, const Asset &a, TextureExportOptions options)
{
    if (p.format == "rpak" && a.type == "txtr")
    {
        auto native = export_rpak_texture(p, a);
        if (native.files.size() != 1)
            throw Error("Native TXTR export did not produce one DDS");
        auto result = export_texture_dds_options(native.files[0].bytes, native.files[0].path, options);
        if (options.include_metadata || options.format == TextureExportFormat::metadata)
        {
            if (a.version != 8 || a.header.size < 48)
                throw Error("Native texture metadata requires verified TXTRv8 header");
            const auto v = p.view();
            const auto h = a.header.offset;
            v.require(h, a.header.size);
            for (auto &f : result.files)
                if (path_utf8(f.path).extension() == ".json")
                {
                    std::string json(f.bytes.begin(), f.bytes.end());
                    const auto end = json.find_last_of('}');
                    std::string fields = R"(,"guid":)" + json_string("0x" + hex64(a.guid)) + R"(,"resourceFlags":)" +
                                         json_string("0x" + hex64(v.u8(h + 31))) + R"(,"usageFlags":)" +
                                         json_string("0x" + hex64(v.u8(h + 32))) + R"(,"streamLayout":[)";
                    const unsigned optional = v.u8(h + 29), mandatory = v.u8(h + 34),
                                   mips = v.u8(h + 33) + mandatory + optional;
                    for (unsigned i = 1; i < mips; ++i)
                    {
                        if (i > 1)
                            fields += ',';
                        const unsigned mip = mips - 1 - i;
                        fields += json_string(mip < optional               ? "optional"
                                              : mip < optional + mandatory ? "mandatory"
                                                                           : "permanent");
                    }
                    fields += ']';
                    // 13 bytes the format keeps after the mip counts. RePackage writes them back as they are.
                    if (const auto kept = v.slice(h + 35, 13).bytes; std::ranges::any_of(kept, [](auto b) { return b != 0; }))
                    {
                        fields += R"(,"mipInfo":[)";
                        for (std::size_t i = 0; i < kept.size(); ++i)
                            fields += (i ? "," : "") + std::to_string(unsigned(kept[i]));
                        fields += ']';
                    }
                    json.insert(end, fields);
                    f.bytes.assign(json.begin(), json.end());
                }
        }
        return result;
    }
    if (lower(p.format).find("vpk") != std::string::npos)
    {
        auto native = export_vpk(p, a, false);
        if (native.files.size() != 1)
            throw Error("Texture VPK member did not produce one file");
        const auto &file = native.files[0];
        if (lower(path_utf8(a.name).extension().string()) == ".vtf")
            return export_vtf_options(file.bytes, file.path, options);
        if (lower(path_utf8(a.name).extension().string()) == ".dds")
            return export_texture_dds_options(file.bytes, file.path, options);
    }
    throw Error("Selected asset is not a supported native TXTR/VTF/DDS texture");
}
}
