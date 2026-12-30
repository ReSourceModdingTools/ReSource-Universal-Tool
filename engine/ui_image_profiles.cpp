#include "formats/ui_image_profiles.hpp"
#include "formats/settings.hpp"
#include "formats/auxiliary.hpp"
#include "formats/native_blocks.hpp"
#include "engine/texture_gpu.hpp"
#include "foundation/resource_pool.hpp"
#include "formats/rpak_other_codecs.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>
#include <map>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
namespace rsr
{
namespace
{
using U = uint64_t;
using Microsoft::WRL::ComPtr;
// Independent bounded readers; offsets follow the documented native profiles.
struct Reader
{
    const Package &p;
    View v;
    Reader(const Package &package) : p(package), v(p.view()) {}
    Range at(U offset, U size) const
    {
        for (const auto &segment : p.segments)
            if (offset >= segment.file_offset && offset - segment.file_offset <= segment.size &&
                size <= segment.size - (offset - segment.file_offset))
            {
                v.require(offset, size);
                return {offset, size};
            }
        throw Error("UI image extent exceeds owning page");
    }
    Range ptr(U field, U size) const
    {
        v.require(field, 8);
        auto page = v.u32(field), offset = v.u32(field + 4);
        if (page >= p.segments.size())
            throw Error("UI image pointer page is absent");
        const auto &segment = p.segments[page];
        if (offset > segment.size || size > segment.size - offset)
            throw Error("UI image pointer extent exceeds owning page");
        return at(segment.file_offset + offset, size);
    }
    std::string text(U field) const
    {
        // An empty pointer has no text; its bytes would read as page 0 offset 0.
        if (!std::ranges::binary_search(*relocation_table(p), field))
            return {};
        auto begin = ptr(field, 1).offset;
        for (const auto &segment : p.segments)
            if (begin >= segment.file_offset && begin < segment.file_offset + segment.size)
                return v.cstring(begin, size_t(segment.file_offset + segment.size - begin));
        throw Error("UI image string exceeds page");
    }
    float f(U offset) const
    {
        auto value = std::bit_cast<float>(v.u32(offset));
        if (!std::isfinite(value))
            throw Error("UI image coordinate is nonfinite");
        return value;
    }
};
void owns(const Package &p, const Asset &a)
{
    if (p.format != "rpak" || a.index >= p.assets.size() || p.assets[a.index].guid != a.guid)
        throw Error("UI image asset does not belong to package");
}
void put(Bytes &out, size_t offset, U value, unsigned width = 4)
{
    for (unsigned i = 0; i < width; ++i)
        out.at(offset + i) = uint8_t(value >> (i * 8));
}
Bytes dds(unsigned width, unsigned height, unsigned format, std::span<const uint8_t> pixels)
{
    Bytes bytes(148 + pixels.size());
    put(bytes, 0, 0x20534444);
    put(bytes, 4, 124);
    put(bytes, 8, 0x1007 | (format == 28 ? 8 : 0x80000));
    put(bytes, 12, height);
    put(bytes, 16, width);
    put(bytes, 20, format == 28 ? width * 4 : pixels.size());
    put(bytes, 28, 1);
    put(bytes, 76, 32);
    put(bytes, 80, 4);
    put(bytes, 84, 0x30315844);
    put(bytes, 108, 0x1000);
    put(bytes, 128, format);
    put(bytes, 132, 3);
    put(bytes, 140, 1);
    std::copy(pixels.begin(), pixels.end(), bytes.begin() + 148);
    return bytes;
}
void check(HRESULT hr, const char *why)
{
    if (FAILED(hr))
        throw Error(why);
}
struct ImageGpu
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11RasterizerState> raster;
    ImageGpu()
    {
        D3D_FEATURE_LEVEL level;
        auto create = [&](D3D_DRIVER_TYPE type) {
            return D3D11CreateDevice(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level,
                                     &context);
        };
        check(create(D3D_DRIVER_TYPE_HARDWARE), "Cannot create native UI image GPU device");
        // Each 32-pixel tile carries 31 unique pixels; drop the shared seam column/row.
        const char *shader = R"(
Texture2D<float4> source : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position
{
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 ps(float4 p : SV_Position) : SV_Target
{
    uint2 destination = uint2(p.xy);
    uint2 location = (destination / 31) * 32 + destination % 31;
    return source.Load(int3(location, 0));
})";
        ComPtr<ID3DBlob> vertex, pixel, error;
        check(D3DCompile(shader, strlen(shader), "Original UIIA tile reconstruction", nullptr, nullptr, "vs", "vs_5_0",
                         0, 0, &vertex, &error),
              "UIIA vertex shader compilation failed");
        check(D3DCompile(shader, strlen(shader), "Original UIIA tile reconstruction", nullptr, nullptr, "ps", "ps_5_0",
                         0, 0, &pixel, &error),
              "UIIA pixel shader compilation failed");
        check(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs),
              "UIIA vertex shader creation failed");
        check(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ps),
              "UIIA pixel shader creation failed");
        D3D11_RASTERIZER_DESC description{};
        description.FillMode = D3D11_FILL_SOLID;
        description.CullMode = D3D11_CULL_NONE;
        description.DepthClipEnable = true;
        check(device->CreateRasterizerState(&description, &raster), "UIIA raster state creation failed");
    }
    Bytes reconstruct(std::span<const uint8_t> input, unsigned width, unsigned height)
    {
        auto source = upload_dds(device.Get(), input);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> output, read;
        ComPtr<ID3D11RenderTargetView> target;
        check(device->CreateTexture2D(&desc, nullptr, &output), "UIIA output image allocation failed");
        check(device->CreateRenderTargetView(output.Get(), nullptr, &target), "UIIA output view creation failed");
        auto *rtv = target.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        context->OMSetBlendState(nullptr, nullptr, UINT_MAX);
        context->RSSetState(raster.Get());
        D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
        context->RSSetViewports(1, &viewport);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        auto *srv = source.GetSRV();
        context->PSSetShaderResources(0, 1, &srv);
        context->Draw(3, 0);
        srv = nullptr;
        context->PSSetShaderResources(0, 1, &srv);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&desc, nullptr, &read), "UIIA readback allocation failed");
        context->CopyResource(read.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &mapped), "UIIA readback failed");
        Bytes pixels(size_t(width) * height * 4);
        for (unsigned y = 0; y < height; ++y)
            memcpy(pixels.data() + size_t(y) * width * 4,
                   static_cast<const uint8_t *>(mapped.pData) + size_t(y) * mapped.RowPitch, size_t(width) * 4);
        context->Unmap(read.Get(), 0);
        return pixels;
    }
};
}

namespace
{
struct UiPayload
{
    fs::path file;
    U offset = 0, bytes = 0;
};
UiPayload stream_payload(const Package &p, const Asset &a, U expected)
{
    if (a.streaming_offset == UINT64_MAX || (a.streaming_offset & 4095) >= p.streaming_paths.size())
        return {};
    const auto path = streaming_companion(p.path, p.streaming_paths[size_t(a.streaming_offset & 4095)]);
    if (!fs::is_regular_file(path))
        return {};
    const U size = fs::file_size(path), offset = a.streaming_offset & ~U(4095);
    if (size < 16)
        throw Error("Truncated UIIA STARPAK");
    auto head = read_range(path, 0, 8), tail = read_range(path, size - 8, 8);
    if (View{head}.u32(0) != 0x6b505253 || View{head}.u32(4) != 1)
        throw Error("Unsupported UIIA STARPAK profile");
    const U count = View{tail}.u64(0);
    if (count > (size - 16) / 16)
        throw Error("Invalid UIIA STARPAK directory count");
    const U begin = size - 8 - count * 16;
    auto table = read_range(path, begin, count * 16);
    View entries{table};
    for (U i = 0; i < count; ++i)
        if (entries.u64(i * 16) == offset)
        {
            const U bytes = entries.u64(i * 16 + 8);
            if (offset < 4096 || offset > begin || bytes > begin - offset || !expected || expected > bytes ||
                bytes - expected >= 4096)
                throw Error("UIIA STARPAK chunk does not authenticate packed stream size");
            return {path, offset, expected};
        }
    throw Error("UIIA STARPAK stream offset has no directory entry");
}
struct UiTile
{
    unsigned opcode = 0;
    U offset = 0;
};
std::vector<UiTile> tile_table(std::span<const uint8_t> source, unsigned count, unsigned flags)
{
    std::vector<UiTile> result(count);
    View v{source};
    if (flags == 3)
    {
        v.require(0, U(count) * 4);
        for (unsigned i = 0; i < count; ++i)
        {
            const auto raw = v.u32(U(i) * 4);
            result[i] = {raw >> 24, raw & 0xffffff};
        }
        for (unsigned i = 0; i < count; ++i)
        {
            unsigned at = i;
            std::vector<unsigned> visited;
            while (result[at].opcode == 0xc0)
            {
                if (result[at].offset >= count || std::find(visited.begin(), visited.end(), at) != visited.end())
                    throw Error("UIIA tile reference is cyclic or outside table");
                visited.push_back(at);
                at = unsigned(result[at].offset);
            }
            result[i] = result[at];
        }
    }
    else
    {
        const unsigned codec = flags == 2 ? 0x41 : 0x40, bytes = codec == 0x41 ? 1024 : 512;
        for (unsigned i = 0; i < count; ++i)
            result[i] = {codec, U(i) * bytes};
    }
    for (const auto &tile : result)
        if (tile.opcode == 0x40 || tile.opcode == 0x41)
            v.require(tile.offset, tile.opcode == 0x40 ? 512 : 1024);
    return result;
}
}
UiImageProfile inspect_ui_image_profile(const Package &p, const Asset &a)
{
    owns(p, a);
    if (a.type != "uiia" || a.version != 2 || a.header.size != 64 || a.data.size < 64)
        throw Error("UIIA requires native v2 header64 and data64");
    Reader r(p);
    r.at(a.header.offset, 64);
    r.at(a.data.offset, 64);
    auto h = a.header.offset, d = a.data.offset;
    UiImageProfile info;
    info.name = r.text(d + 48);
    if (info.name.empty())
        info.name = "0x" + hex64(a.guid);
    const auto flags = r.v.u16(h + 18);
    info.compression = (flags >> 4) & 3;
    auto stream = stream_payload(p, a, U(r.v.u16(h + 16)) << 12);
    info.high_quality = !stream.file.empty();
    info.width = r.v.u16(d + (info.high_quality ? 32 : 36));
    info.height = r.v.u16(d + (info.high_quality ? 34 : 38));
    const auto codecs = (flags >> (info.high_quality ? 2 : 0)) & 3;
    info.codec = codecs == 1 ? 71 : codecs == 2 ? 98 : 28;
    info.mixed = codecs == 3;
    info.tiles_x = (info.width + ((~(flags >> 5)) & 2) + 29) / 31;
    info.tiles_y = (info.height + ((~(flags >> 6)) & 2) + 29) / 31;
    // The tiled source texture (32 pixels per tile) must fit a D3D11 2D texture.
    constexpr unsigned maximumTiles = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 32;
    if (!info.width || !info.height || !info.tiles_x || !info.tiles_y || info.tiles_x > maximumTiles ||
        info.tiles_y > maximumTiles || info.width > info.tiles_x * 31 || info.height > info.tiles_y * 31)
        throw Error("UIIA image dimensions exceed native bounded tile profile");
    if (info.high_quality && (info.compression == 1 || info.compression == 2))
    {
        info.blocker = info.compression == 1
                           ? "UIIA headerless RTech stream framing is not yet verified"
                           : "UIIA Snowflake stream remains guarded, matching unfinished Alpha decoder";
        return info;
    }
    if (!info.high_quality)
    {
        r.ptr(d + 40, codecs == 3 ? U(info.tiles_x) * info.tiles_y * 4
                                  : U(info.tiles_x) * info.tiles_y * (codecs == 2 ? 1024 : 512));
        info.inline_low = true;
    }
    return info;
}
Bytes decode_ui_image_dds(const Package &p, const Asset &a)
{
    auto info = inspect_ui_image_profile(p, a);
    if (!info.blocker.empty())
        throw Error(info.blocker);
    Reader r(p);
    const auto flags = r.v.u16(a.header.offset + 18);
    Bytes streamed;
    std::span<const uint8_t> source;
    if (info.high_quality)
    {
        auto input = stream_payload(p, a, U(r.v.u16(a.header.offset + 16)) << 12);
        const auto before = fs::last_write_time(input.file);
        const auto size = fs::file_size(input.file);
        streamed = read_range(input.file, input.offset, input.bytes);
        if (size != fs::file_size(input.file) || before != fs::last_write_time(input.file))
            throw Error("UIIA STARPAK changed during read");
        if (info.compression == 3)
            streamed = decode_profile_stream(streamed, size_t(input.bytes), ProfileStreamCodec::oodle);
        source = streamed;
    }
    else
    {
        auto begin = r.ptr(a.data.offset + 40, 0).offset;
        for (const auto &page : p.segments)
            if (begin >= page.file_offset && begin < page.file_offset + page.size)
            {
                source = r.v.slice(begin, page.file_offset + page.size - begin).bytes;
                break;
            }
        if (source.empty())
            throw Error("UIIA inline data page is absent");
    }
    const unsigned codecFlags = (flags >> (info.high_quality ? 2 : 0)) & 3, count = info.tiles_x * info.tiles_y;
    const auto tiles = tile_table(source, count, codecFlags);
    Bytes pixels(size_t(info.width) * info.height * 4);
    thread_local ImageGpu gpu;
    NativeResourceRequest request;
    request.device = gpu.device.Get();
    request.wait = std::chrono::milliseconds(std::int64_t(rsr::runtime_setting("exportLeaseWaitSeconds", 5) * 1000));
    request.vram_bytes = std::uint64_t(info.width) * info.height * 16 + 32ull * 1024 * 1024;
    NativeResourceLease resources(request);
    for (const unsigned codec : {0x40u, 0x41u})
    {
        if (std::none_of(tiles.begin(), tiles.end(), [&](const UiTile &t) { return t.opcode == codec; }))
            continue;
        const unsigned block = codec == 0x40 ? 8 : 16, row = info.tiles_x * 8;
        Bytes linear(size_t(count) * 64 * block);
        for (unsigned y = 0; y < info.tiles_y; ++y)
            for (unsigned x = 0; x < info.tiles_x; ++x)
            {
                const auto &tile = tiles[size_t(y) * info.tiles_x + x];
                if (tile.opcode != codec)
                    continue;
                for (unsigned by = 0; by < 8; ++by)
                    for (unsigned bx = 0; bx < 8; ++bx)
                    {
                        unsigned morton = 0;
                        for (unsigned bit = 0; bit < 3; ++bit)
                            morton |= ((bx >> bit) & 1) << (bit * 2) | ((by >> bit) & 1) << (bit * 2 + 1);
                        const size_t from = size_t(tile.offset) + size_t(morton) * block,
                                     to = (size_t(y * 8 + by) * row + x * 8 + bx) * block;
                        std::copy_n(source.begin() + from, block, linear.begin() + to);
                    }
            }
        auto tiled = dds(info.tiles_x * 32, info.tiles_y * 32, codec == 0x40 ? 71 : 98, linear);
        auto decoded = gpu.reconstruct(tiled, info.width, info.height);
        for (unsigned y = 0; y < info.height; ++y)
            for (unsigned x = 0; x < info.width; ++x)
                if (tiles[size_t(y / 31) * info.tiles_x + x / 31].opcode == codec)
                {
                    const size_t at = (size_t(y) * info.width + x) * 4;
                    std::copy_n(decoded.begin() + at, 4, pixels.begin() + at);
                }
    }
    return dds(info.width, info.height, 28, pixels);
}
ExportResult export_ui_image(const Package &p, const Asset &a)
{
    auto info = inspect_ui_image_profile(p, a);
    auto name = path_text(checked_relative(info.name.empty() ? "0x" + hex64(a.guid) : info.name));
    std::ostringstream json;
    json << "{\"schema\":\"resource-uiia-v2-tiled\",\"name\":" << json_string(info.name) << ",\"width\":" << info.width
         << ",\"height\":" << info.height << ",\"codec\":" << info.codec
         << ",\"quality\":" << json_string(info.high_quality ? "high" : "low")
         << ",\"mixed\":" << (info.mixed ? "true" : "false") << "}\n";
    auto text = json.str();
    return {{{"uiia/" + name + ".dds", decode_ui_image_dds(p, a)},
             {"uiia/" + name + ".json", Bytes(text.begin(), text.end())}},
            {info.high_quality ? "Native HQ STARPAK tiled image reconstructed."
                               : "Native inline low-resolution tiled image reconstructed; HQ STARPAK absent."}};
}
UiPreview preview_font_atlas(const Package &p, const Asset &a)
{
    owns(p, a);
    if (a.type != "font" || (a.version != 7 && a.version != 10) || a.header.size != 40)
        throw Error("Graphical FONT preview requires v7/10 header40 atlas container");
    auto document = inspect_auxiliary(p, a);
    Reader r(p);
    const U h = a.header.offset;
    UiPreview result;
    result.name = document.name;
    result.type = "font";
    result.image_gallery = true;
    result.width = float(r.v.u16(h + 4));
    result.height = float(r.v.u16(h + 6));
    const auto texture = r.v.u64(h + 32);
    const U count = r.v.u16(h);
    // The descriptor table extent below is page-checked; no fixed font count cap.
    if (!result.width || !result.height || !texture || !count)
        throw Error("FONT atlas dimensions/GUID/font count are invalid");
    auto descriptors = r.ptr(h + 16, count * 96);
    for (U i = 0; i < count; ++i)
    {
        U font = descriptors.offset + i * 96;
        auto name = r.text(font);
        U proportions = r.v.u16(font + 10), glyph_count = r.v.u32(font + 24);
        auto scales = r.ptr(font + 72, proportions * 8), glyphs = r.ptr(font + 80, glyph_count * 32);
        float scale_x = r.f(font + 28), scale_y = r.f(font + 32);
        for (const auto &row : document.rows)
            if (row.size() >= 12 && std::stoull(row[11]) == i)
            {
                auto glyph = std::stoull(row[3]);
                if (glyph >= glyph_count)
                    throw Error("FONT glyph row " + std::to_string(glyph) + " exceeds native table count " +
                                std::to_string(glyph_count) + " for " + name);
                auto at = glyphs.offset + glyph * 32;
                auto proportion = r.v.u8(at + 7);
                if (proportion >= proportions)
                    throw Error("FONT glyph proportion exceeds native table");
                const float bounds = r.f(scales.offset + proportion * 8),
                            size = r.f(scales.offset + proportion * 8 + 4);
                const float bx = r.f(at + 8), by = r.f(at + 12), min_x = r.f(at + 16), min_y = r.f(at + 20),
                            max_x = r.f(at + 24), max_y = r.f(at + 28);
                if (min_x == max_x)
                    continue;
                UiQuad q;
                q.texture_guid = texture;
                q.hash = uint32_t(glyph);
                q.name =
                    (name.empty() ? "font " + std::to_string(i) : name) + " / " +
                    (row[1].empty() ? "glyph " + row[3] : "U+" + hex64(std::stoull(row[1])).substr(10) + " " + row[2]);
                q.uv0 = {bx + bounds * scale_x * (min_x - size), by + bounds * scale_y * (min_y - size)};
                q.uv1 = {bx + bounds * scale_x * (max_x + size), by + bounds * scale_y * (max_y + size)};
                q.size = {std::round((q.uv1[0] - q.uv0[0]) * result.width),
                          std::round((q.uv1[1] - q.uv0[1]) * result.height)};
                if (q.uv0[0] < -1 || q.uv0[1] < -1 || q.uv1[0] > 2 || q.uv1[1] > 2 || q.size[0] <= 0 || q.size[1] <= 0)
                    q.blocker = "Native glyph bounds exceed atlas or are empty";
                result.images.push_back(std::move(q));
            }
    }
    return result;
}
}
