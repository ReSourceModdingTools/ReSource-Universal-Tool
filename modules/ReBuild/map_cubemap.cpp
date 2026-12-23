// Original hardware HDR cubemap capture and standard DDS DX10 serialization.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "modules/ReBuild/map_cubemap.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "engine/map_graphics_device.hpp"
#include "formats/parallel_open.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <span>
#include <stdexcept>

namespace rsr
{
namespace
{
// Video memory the capture may use: the adapter's dedicated memory, else its shared system memory.
std::size_t video_memory(ID3D11Device *device)
{
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)))
        return 0;
    return desc.DedicatedVideoMemory ? desc.DedicatedVideoMemory : desc.SharedSystemMemory;
}
using Microsoft::WRL::ComPtr;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void check(HRESULT result, const char *why)
{
    if (FAILED(result))
        throw std::runtime_error(std::string(why) + " (HRESULT " + std::to_string(unsigned(result)) + ")");
}
unsigned levels(unsigned resolution)
{
    unsigned count = 0;
    do
    {
        ++count;
        resolution >>= 1;
    } while (resolution);
    return count;
}
std::size_t cube_bytes(unsigned resolution)
{
    std::size_t count = 0;
    for (auto size = resolution; size; size >>= 1)
        count += std::size_t(size) * size * 8 * 6;
    return count;
}
void put32(std::vector<std::uint8_t> &data, std::size_t offset, std::uint32_t value)
{
    for (unsigned byte = 0; byte < 4; ++byte)
        data.at(offset + byte) = std::uint8_t(value >> (byte * 8));
}
std::uint32_t get32(const std::vector<std::uint8_t> &data, std::size_t offset)
{
    std::uint32_t value{};
    std::memcpy(&value, data.data() + offset, 4);
    return value;
}
MapCubemapFace orientation(unsigned index, map::Vec3 origin, unsigned resolution, ID3D11RenderTargetView *target,
                           ID3D11DepthStencilView *depth)
{
    const map::Vec3 forward[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const map::Vec3 right[] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
    const map::Vec3 up[] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
    return {origin, forward[index], right[index], up[index], index, resolution, target, depth};
}
// Radiance of an RGBA16F channel. Light is never negative, and a half that is not finite reads as the largest one.
float radiance(const std::uint8_t *at)
{
    const unsigned half = at[0] | unsigned(at[1]) << 8, exponent = half >> 10 & 31, mantissa = half & 1023;
    if (half & 0x8000)
        return 0;
    if (exponent == 31)
        return 65504.f;
    return exponent ? std::ldexp(1.f + float(mantissa) / 1024.f, int(exponent) - 15)
                    : std::ldexp(float(mantissa) / 1024.f, -14);
}
void put_radiance(std::uint8_t *at, float value)
{
    value = std::clamp(value, 0.f, 65504.f);
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const int exponent = int(bits >> 23 & 255) - 112;
    // Rounded to nearest; a carry out of the mantissa steps the exponent, as it should.
    const auto half = exponent > 0 ? (std::uint32_t(exponent) << 10 | (bits >> 13 & 1023)) + (bits >> 12 & 1)
                                   : std::uint32_t(std::lround(std::ldexp(value, 24)));
    at[0] = std::uint8_t(half);
    at[1] = std::uint8_t(half >> 8);
}
// 1 captured cube (dds_bytes) with the reflection mips the engine makes for its own cubemaps: the
// world shader reads a rougher surface from a higher mip, and mip n >= 1 holds the capture seen through a Phong lobe
// of exponent 0.025 * 4^(8 - n). Plain halved mips keep hard 90-degree box edges there instead of a rough reflection.
// `drop` leaves out the largest mips: the engine also captures at twice the size and halves it once.
std::vector<std::uint8_t> filtered_cube(const std::vector<std::uint8_t> &source, unsigned drop)
{
    need(source.size() > 148 && drop < get32(source, 28), "Cubemap to filter is incomplete");
    const unsigned captured = get32(source, 16), resolution = captured >> drop, mips = levels(resolution);
    need(source.size() == 148 + cube_bytes(captured), "Cubemap to filter has another size");
    const std::size_t source_face = cube_bytes(captured) / 6, face_bytes = cube_bytes(resolution) / 6;
    auto mip_offset = [](unsigned size, unsigned mip) {
        std::size_t at = 0;
        for (unsigned i = 0; i < mip; ++i)
            at += std::size_t(size >> i) * (size >> i) * 8;
        return at;
    };
    std::array<MapCubemapFace, 6> bases;
    for (unsigned face = 0; face < 6; ++face)
        bases[face] = orientation(face, {}, resolution, nullptr, nullptr);
    struct Ray
    {
        std::array<float, 3> direction;
        float solid{};
    };
    auto texel_ray = [&](unsigned face, unsigned size, unsigned x, unsigned y) {
        const double u = (2. * x + 1) / size - 1, v = 1 - (2. * y + 1) / size, square = 1 + u * u + v * v,
                     inverse = 1 / std::sqrt(square);
        const auto d = (bases[face].forward + bases[face].right * u + bases[face].up * v) * inverse;
        return Ray{{float(d.x), float(d.y), float(d.z)}, float(4. / (double(size) * size) * inverse / square)};
    };
    auto dot3 = [](const std::array<float, 3> &a, const std::array<float, 3> &b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    std::vector<std::uint8_t> out(148 + face_bytes * 6);
    std::copy_n(source.begin(), 148, out.begin());
    put32(out, 12, resolution);
    put32(out, 16, resolution);
    put32(out, 20, resolution * 8);
    put32(out, 28, mips);
    for (unsigned face = 0; face < 6; ++face)
        std::copy_n(source.begin() + 148 + face * source_face + mip_offset(captured, drop),
                    std::size_t(resolution) * resolution * 8, out.begin() + 148 + face * face_bytes);
    struct Sample
    {
        Ray ray;
        std::array<float, 3> color;
    };
    struct Tile // neighboring samples a lobe can skip together
    {
        std::array<float, 3> axis;
        double radius{};
        std::size_t first{}, count{};
        float reach{}; // smallest cosine to the axis at which the lobe touches the tile
    };
    std::vector<Sample> samples;
    std::vector<Tile> tiles;
    unsigned loaded = mips;
    for (unsigned mip = 1; mip < mips; ++mip)
    {
        // Every lobe covers up to 4 times the solid angle of the one before, so a source half as fine per 2 mips still
        // resolves it.
        if (const unsigned level = (mip - 1) / 2; level != loaded)
        {
            loaded = level;
            samples.clear();
            tiles.clear();
            const unsigned size = resolution >> level, edge = std::min(size, 8u);
            for (unsigned face = 0; face < 6; ++face)
            {
                const auto *texels = source.data() + 148 + face * source_face + mip_offset(captured, drop + level);
                for (unsigned ty = 0; ty < size; ty += edge)
                    for (unsigned tx = 0; tx < size; tx += edge)
                    {
                        Tile tile;
                        tile.first = samples.size();
                        std::array<double, 3> sum{};
                        for (unsigned y = ty; y < ty + edge; ++y)
                            for (unsigned x = tx; x < tx + edge; ++x)
                            {
                                Sample s{texel_ray(face, size, x, y), {}};
                                for (unsigned k = 0; k < 3; ++k)
                                {
                                    s.color[k] = radiance(texels + (std::size_t(y) * size + x) * 8 + k * 2);
                                    sum[k] += s.ray.direction[k];
                                }
                                samples.push_back(s);
                            }
                        tile.count = samples.size() - tile.first;
                        const double length = std::hypot(sum[0], sum[1], sum[2]);
                        for (unsigned k = 0; k < 3; ++k)
                            tile.axis[k] = float(sum[k] / length);
                        for (std::size_t i = tile.first; i < samples.size(); ++i)
                            tile.radius = std::max(
                                tile.radius,
                                std::acos(std::clamp(double(dot3(tile.axis, samples[i].ray.direction)), -1., 1.)));
                        tiles.push_back(tile);
                    }
            }
        }
        const double exponent = .025 * std::exp2(2. * std::max(0, 8 - int(mip)));
        // cutoff^(exponent + 1) is the share of the lobe outside the cutoff cosine: less than a half float resolves.
        const double cutoff = std::exp2(-11 / (exponent + 1));
        for (auto &tile : tiles)
            tile.reach = float(std::cos(std::min(std::numbers::pi, std::acos(cutoff) + tile.radius)));
        std::array<float, 4097> lobe;
        for (std::size_t i = 0; i < lobe.size(); ++i)
            lobe[i] = float(std::pow(cutoff + (1 - cutoff) * double(i) / double(lobe.size() - 1), exponent));
        const float low = float(cutoff), scale = float(double(lobe.size() - 1) / (1 - cutoff));
        const unsigned size = resolution >> mip;
        const auto at = mip_offset(resolution, mip);
        parallel_for_budgeted(std::size_t(size) * 6, nullptr, 0, [&](std::size_t row) {
            const unsigned face = unsigned(row / size), y = unsigned(row % size);
            for (unsigned x = 0; x < size; ++x)
            {
                const auto axis = texel_ray(face, size, x, y).direction;
                std::array<double, 3> sum{};
                double total = 0;
                for (const auto &tile : tiles)
                {
                    if (dot3(axis, tile.axis) < tile.reach)
                        continue;
                    std::array<float, 3> part{};
                    float weights = 0;
                    for (std::size_t i = tile.first; i < tile.first + tile.count; ++i)
                    {
                        const auto &s = samples[i];
                        const float cosine = dot3(axis, s.ray.direction);
                        if (cosine <= low)
                            continue;
                        const float place = std::min((cosine - low) * scale, float(lobe.size() - 1));
                        const auto cell = std::min(std::size_t(place), lobe.size() - 2);
                        const float weight =
                            (lobe[cell] + (lobe[cell + 1] - lobe[cell]) * (place - float(cell))) * s.ray.solid;
                        weights += weight;
                        for (unsigned k = 0; k < 3; ++k)
                            part[k] += s.color[k] * weight;
                    }
                    total += weights;
                    for (unsigned k = 0; k < 3; ++k)
                        sum[k] += part[k];
                }
                need(total > 0, "Cubemap reflection lobe is empty");
                auto *texel = out.data() + 148 + face * face_bytes + at + (std::size_t(y) * size + x) * 8;
                for (unsigned k = 0; k < 3; ++k)
                    put_radiance(texel + k * 2, float(sum[k] / total));
                put_radiance(texel + 6, 1);
            }
        });
    }
    return out;
}
void publish_file(const std::filesystem::path &destination, std::span<const std::uint8_t> bytes)
{
    static std::atomic_uint64_t serial{};
    auto stage = destination;
    stage += L".resource-stage-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++serial);
    HANDLE file = CreateFileW(stage.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(file != INVALID_HANDLE_VALUE, "Cannot reserve cubemap export staging file");
    struct Close
    {
        HANDLE handle;
        ~Close()
        {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        }
    } close{file};
    std::size_t offset = 0;
    while (offset < bytes.size())
    {
        DWORD written = 0;
        auto count = DWORD(std::min<std::size_t>(bytes.size() - offset, 1024 * 1024));
        need(WriteFile(file, bytes.data() + offset, count, &written, nullptr) && written == count,
             "Cannot write cubemap export; staging retained");
        offset += written;
    }
    need(FlushFileBuffers(file) != FALSE, "Cannot flush cubemap export; staging retained");
    need(CloseHandle(file) != FALSE, "Cannot close cubemap export");
    close.handle = INVALID_HANDLE_VALUE;
    need(MoveFileExW(stage.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE,
         "Cannot publish cubemap without replacement; staging retained");
}
}
struct MapCubemapService::Impl
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> pending, published, depth;
    ComPtr<ID3D11ShaderResourceView> pending_view, published_view;
    std::array<ComPtr<ID3D11RenderTargetView>, 6> faces;
    ComPtr<ID3D11DepthStencilView> depth_view;
    MapCubemapOptions active_options, published_options;
    MapCubemapStatus state;
    std::uint64_t capture_revision{}, published_revision{};
    void discard()
    {
        pending.Reset();
        pending_view.Reset();
        depth.Reset();
        depth_view.Reset();
        for (auto &face : faces)
            face.Reset();
        state.busy = false;
    }
};
MapCubemapService::MapCubemapService(ID3D11Device *device) : impl(std::make_unique<Impl>())
{
    need(device != nullptr, "Cubemap needs a hardware D3D11 device");
    impl->device = device;
    device->GetImmediateContext(&impl->context);
}
MapCubemapService::~MapCubemapService() = default;
const MapCubemapStatus &MapCubemapService::status() const
{
    return impl->state;
}
ID3D11ShaderResourceView *MapCubemapService::texture() const
{
    return impl->published_view.Get();
}
void MapCubemapService::cancel()
{
    impl->discard();
    impl->state.ready = bool(impl->published);
    impl->state.message = "Capture cancelled; the last complete cubemap is retained.";
}
bool MapCubemapService::begin(const MapCubemapOptions &options, std::uint64_t revision, std::string &error)
{
    error.clear();
    try
    {
        need(!impl->state.busy, "A cubemap capture is already in progress");
        need(options.profile == MapCubemapProfile::ApexSeason3 || options.profile == MapCubemapProfile::Titanfall2,
             "Cubemap profile is invalid");
        need(options.resolution && options.resolution <= D3D11_REQ_TEXTURECUBE_DIMENSION &&
                 std::has_single_bit(options.resolution),
             "Cubemap resolution must be a power of two within the D3D11 cube dimension");
        need(std::isfinite(options.position.x) && std::isfinite(options.position.y) &&
                 std::isfinite(options.position.z) &&
                 std::max({std::abs(options.position.x), std::abs(options.position.y), std::abs(options.position.z)}) <=
                     map::ai_navigation_profile().extent,
             "Cubemap position is invalid");
        auto bytes = cube_bytes(options.resolution),
             old = impl->published ? cube_bytes(impl->published_options.resolution) : 0;
        need(bytes + old + std::size_t(options.resolution) * options.resolution * 4 <=
                 (options.memory_budget ? options.memory_budget : video_memory(impl->device.Get())),
             "Cubemap capture exceeds the GPU memory");
        UINT support{};
        check(impl->device->CheckFormatSupport(DXGI_FORMAT_R16G16B16A16_FLOAT, &support), "Check HDR cube format");
        need((support & (D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE |
                         D3D11_FORMAT_SUPPORT_MIP_AUTOGEN)) ==
                 (D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE |
                  D3D11_FORMAT_SUPPORT_MIP_AUTOGEN),
             "GPU does not support HDR cube rendering and mip generation");
        impl->active_options = options;
        impl->capture_revision = revision;
        impl->state.completed_faces = 0;
        impl->state.resolution = options.resolution;
        impl->state.mip_levels = levels(options.resolution);
        impl->state.texture_bytes = bytes;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = options.resolution;
        desc.MipLevels = impl->state.mip_levels;
        desc.ArraySize = 6;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
        check(impl->device->CreateTexture2D(&desc, nullptr, &impl->pending), "Allocate HDR cubemap");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = desc.Format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        view.TextureCube.MipLevels = desc.MipLevels;
        check(impl->device->CreateShaderResourceView(impl->pending.Get(), &view, &impl->pending_view),
              "Create HDR cubemap sampling view");
        for (unsigned face = 0; face < 6; ++face)
        {
            D3D11_RENDER_TARGET_VIEW_DESC target{};
            target.Format = desc.Format;
            target.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            target.Texture2DArray.FirstArraySlice = face;
            target.Texture2DArray.ArraySize = 1;
            check(impl->device->CreateRenderTargetView(impl->pending.Get(), &target, &impl->faces[face]),
                  "Create HDR cubemap face target");
        }
        desc.ArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_D32_FLOAT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        desc.MiscFlags = 0;
        check(impl->device->CreateTexture2D(&desc, nullptr, &impl->depth), "Allocate cubemap depth");
        check(impl->device->CreateDepthStencilView(impl->depth.Get(), nullptr, &impl->depth_view),
              "Create cubemap depth view");
        impl->state.busy = true;
        impl->state.ready = bool(impl->published);
        impl->state.message = "Capturing one HDR GPU face per frame.";
        return true;
    }
    catch (const std::exception &exception)
    {
        impl->discard();
        error = exception.what();
        impl->state.message = error;
        return false;
    }
}
bool MapCubemapService::capture_next(std::uint64_t revision, const std::function<void(const MapCubemapFace &)> &render,
                                     std::string &error)
{
    error.clear();
    if (!impl->state.busy)
        return true;
    try
    {
        need(revision == impl->capture_revision, "Cubemap capture cancelled because source geometry changed");
        check(impl->device->GetDeviceRemovedReason(), "Cubemap GPU availability");
        need(bool(render), "Cubemap render callback is missing");
        auto face = impl->state.completed_faces;
        render(orientation(face, impl->active_options.position, impl->active_options.resolution,
                           impl->faces[face].Get(), impl->depth_view.Get()));
        ++impl->state.completed_faces;
        if (impl->state.completed_faces == 6)
        {
            impl->context->GenerateMips(impl->pending_view.Get());
            impl->published = std::move(impl->pending);
            impl->published_view = std::move(impl->pending_view);
            impl->published_options = impl->active_options;
            impl->published_revision = impl->capture_revision;
            impl->discard();
            impl->state.ready = true;
            impl->state.published_mip_levels = levels(impl->published_options.resolution);
            impl->state.message = "Six GPU faces captured; reflection mip chain is ready.";
        }
        return true;
    }
    catch (const std::exception &exception)
    {
        impl->discard();
        impl->state.ready = bool(impl->published);
        error = exception.what();
        impl->state.message = error;
        return false;
    }
}
bool MapCubemapService::dds_bytes(std::vector<std::uint8_t> &output, std::string &error)
{
    error.clear();
    try
    {
        need(!impl->state.busy && impl->published, "Finish cubemap capture before exporting");
        auto bytes = cube_bytes(impl->published_options.resolution);
        need(bytes * 3 <= (impl->published_options.memory_budget ? impl->published_options.memory_budget
                                                                 : video_memory(impl->device.Get())),
             "DDS GPU readback/output exceeds the cubemap memory budget");
        D3D11_TEXTURE2D_DESC desc{};
        impl->published->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> readback;
        check(impl->device->CreateTexture2D(&desc, nullptr, &readback), "Allocate HDR cube readback");
        impl->context->CopyResource(readback.Get(), impl->published.Get());
        {
            MapGpuCompletion completion(impl->device.Get(), impl->context.Get());
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            completion.wait(completion.mark(), [&] {
                need(std::chrono::steady_clock::now() < deadline, "Cubemap GPU readback timed out or failed");
            });
        }
        std::vector<std::uint8_t> data(148 + bytes);
        put32(data, 0, 0x20534444);
        put32(data, 4, 124);
        put32(data, 8, 0x2100f);
        put32(data, 12, desc.Height);
        put32(data, 16, desc.Width);
        put32(data, 20, desc.Width * 8);
        put32(data, 28, desc.MipLevels);
        put32(data, 76, 32);
        put32(data, 80, 4);
        put32(data, 84, 0x30315844);
        put32(data, 108, 0x401008);
        put32(data, 112, 0xfe00);
        put32(data, 128, DXGI_FORMAT_R16G16B16A16_FLOAT);
        put32(data, 132, D3D11_RESOURCE_DIMENSION_TEXTURE2D);
        put32(data, 136, D3D11_RESOURCE_MISC_TEXTURECUBE);
        put32(data, 140, 1);
        std::size_t cursor = 148;
        for (unsigned face = 0; face < 6; ++face)
            for (unsigned mip = 0; mip < desc.MipLevels; ++mip)
            {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                auto sub = D3D11CalcSubresource(mip, face, desc.MipLevels);
                check(impl->context->Map(readback.Get(), sub, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped),
                      "Read GPU cubemap face");
                auto size = std::max(1u, desc.Width >> mip);
                if (mapped.RowPitch < std::size_t(size) * 8)
                {
                    impl->context->Unmap(readback.Get(), sub);
                    throw std::runtime_error("Cubemap readback row pitch is invalid");
                }
                for (unsigned row = 0; row < size; ++row)
                {
                    std::memcpy(data.data() + cursor,
                                static_cast<const std::uint8_t *>(mapped.pData) + std::size_t(row) * mapped.RowPitch,
                                std::size_t(size) * 8);
                    cursor += std::size_t(size) * 8;
                }
                impl->context->Unmap(readback.Get(), sub);
            }
        need(cursor == data.size(), "DDS cube byte count mismatch");
        output = std::move(data);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool MapCubemapService::export_dds(const std::filesystem::path &destination, std::string &error)
{
    error.clear();
    try
    {
        need(!destination.empty() && destination.extension() == L".dds", "Choose a .dds destination");
        auto metadata = destination;
        metadata += L".resource.json";
        need(!std::filesystem::exists(destination) && !std::filesystem::exists(metadata),
             "Cubemap export destination already exists; choose a fresh filename");
        std::vector<std::uint8_t> data;
        if (!dds_bytes(data, error))
            return false;
        data = filtered_cube(data, 0);
        std::ostringstream json;
        json.imbue(std::locale::classic());
        const auto &options = impl->published_options;
        json << std::setprecision(17) << "{\"schema\":\"resource-editor-cubemap-v1\",\"profile\":\""
             << (options.profile == MapCubemapProfile::ApexSeason3 ? "apex-s3" : "titanfall2")
             << "\",\"engine_ready\":false,\"native_rpak_ready\":false,\"format\":\"DDS DX10 RGBA16F "
                "cube\",\"resolution\":"
             << options.resolution << ",\"mips\":" << levels(options.resolution) << ",\"position\":["
             << options.position.x << ',' << options.position.y << ',' << options.position.z
             << "],\"source_revision\":" << impl->published_revision << "}\n";
        auto text = json.str();
        publish_file(destination, data);
        try
        {
            publish_file(metadata, {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
        }
        catch (const std::exception &exception)
        {
            throw std::runtime_error(
                std::string("DDS was exported, but its metadata could not be published; the DDS is preserved at ") +
                destination.string() + ": " + exception.what());
        }
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
namespace
{
// Appends one single-cube DX10 DDS as the next cube-array layer. The first
// layer supplies the header; later layers must match it byte for byte.
void append_cube_layer(std::vector<std::uint8_t> &array, const std::vector<std::uint8_t> &cube)
{
    need(cube.size() > 148 && get32(cube, 0) == 0x20534444 && get32(cube, 84) == 0x30315844 &&
             get32(cube, 132) == D3D11_RESOURCE_DIMENSION_TEXTURE2D &&
             (get32(cube, 136) & D3D11_RESOURCE_MISC_TEXTURECUBE) && get32(cube, 140) == 1,
         "Cubemap layer is not a single DX10 cube DDS");
    if (array.empty())
    {
        array = cube;
        return;
    }
    const std::size_t layer = cube.size() - 148, layers = get32(array, 140);
    need(std::equal(cube.begin(), cube.begin() + 140, array.begin()) && layers < UINT32_MAX &&
             array.size() - 148 == layer * layers,
         "Cubemap layers differ in format, size or mips");
    need(cube.size() - 148 <= array.max_size() - array.size(), "Cubemap array size overflow");
    array.insert(array.end(), cube.begin() + 148, cube.end());
    put32(array, 140, get32(array, 140) + 1);
}
}
std::vector<map::Vec3> map_cubemap_markers(const map::Document &document)
{
    std::vector<map::Vec3> points;
    for (const auto &entity : document.entities)
        if (entity.property("classname") == "env_cubemap")
            points.push_back(entity.origin());
    return points;
}
bool map_cubemap_samples(std::span<const map::Vec3> points, std::vector<std::uint8_t> &rows, std::string &error)
{
    error.clear();
    std::vector<std::uint8_t> out(points.size() * 16);
    for (std::size_t i = 0; i < points.size(); ++i)
    {
        const double axes[3] = {points[i].x, points[i].y, points[i].z};
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const double rounded = std::round(axes[axis]);
            if (!std::isfinite(rounded) || rounded < double(INT32_MIN) || rounded > double(INT32_MAX))
            {
                error = "env_cubemap " + std::to_string(i) + " origin is outside the int32 sample range";
                return false;
            }
            const auto value = std::uint32_t(std::int32_t(rounded));
            for (unsigned b = 0; b < 4; ++b)
                out[i * 16 + axis * 4 + b] = std::uint8_t(value >> (8 * b));
        }
    }
    rows = std::move(out);
    return true;
}
bool map_cubemap_array_dds(std::span<const std::vector<std::uint8_t>> cubes, std::vector<std::uint8_t> &array,
                           std::string &error)
{
    error.clear();
    try
    {
        need(!cubes.empty(), "No cubemaps to merge");
        std::vector<std::uint8_t> out;
        for (const auto &cube : cubes)
            append_cube_layer(out, cube);
        array = std::move(out);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool capture_map_cubemap_array(MapCubemapService &service, std::span<const map::Vec3> points, unsigned resolution,
                               std::uint64_t revision, const std::function<void(const MapCubemapFace &)> &render,
                               std::vector<std::uint8_t> &array, std::string &error)
{
    error.clear();
    try
    {
        need(!points.empty(), "No env_cubemap markers to capture");
        std::vector<std::uint8_t> out, cube;
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            MapCubemapOptions options;
            options.position = points[i];
            options.profile = MapCubemapProfile::ApexSeason3;
            // Captured at twice the size like the engine's own, or at the size itself where the GPU cannot.
            unsigned halvings = 1;
            options.resolution = resolution <= UINT_MAX / 2 ? resolution * 2 : resolution;
            if (options.resolution == resolution || !service.begin(options, revision, error))
            {
                halvings = 0;
                options.resolution = resolution;
                if (!service.begin(options, revision, error))
                    throw std::runtime_error(error);
            }
            for (unsigned face = 0; face < 6; ++face)
                if (!service.capture_next(revision, render, error))
                {
                    service.cancel();
                    throw std::runtime_error(error);
                }
            if (service.status().busy || !service.status().ready)
                throw std::runtime_error("env_cubemap " + std::to_string(i) + " capture did not complete");
            if (!service.dds_bytes(cube, error))
                throw std::runtime_error(error);
            append_cube_layer(out, filtered_cube(cube, halvings));
        }
        array = std::move(out);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = "Cubemap capture failed: " + std::string(exception.what());
        return false;
    }
}
void test_map_cubemap()
{
    test_map_cubemap_vtf();
    auto graphics = create_map_hardware_device();
    MapCubemapService service(graphics.device.Get());
    MapCubemapOptions options;
    options.resolution = 64;
    std::string error;
    need(service.begin(options, 17, error), "Authored cube capture admission failed");
    for (unsigned expected = 0; expected < 6; ++expected)
        need(service.capture_next(
                 17,
                 [&](const MapCubemapFace &face) {
                     need(face.index == expected && face.resolution == 64, "Cube face order changed");
                     float color[] = {float(face.index + 1) / 8, .25f, .5f, 1};
                     graphics.context->ClearRenderTargetView(face.target, color);
                 },
                 error),
             "Authored GPU cube capture failed");
    need(service.status().ready && !service.status().busy && service.texture(),
         "GPU cube did not publish after six faces");
    std::vector<std::uint8_t> dds;
    need(service.dds_bytes(dds, error) && dds.size() == 148 + cube_bytes(64) && dds[0] == 'D' && dds[1] == 'D' &&
             dds[2] == 'S',
         "GPU cube DDS serialization failed");
    std::size_t cursor = 148;
    auto per_face = cube_bytes(64) / 6;
    for (unsigned face = 0; face < 6; ++face)
    {
        std::uint16_t half = std::uint16_t(dds[cursor]) | std::uint16_t(dds[cursor + 1]) << 8;
        auto value =
            std::bit_cast<float>((std::uint32_t((half >> 10) & 31) + 112) << 23 | std::uint32_t(half & 1023) << 13);
        need(std::abs(value - float(face + 1) / 8) < .001f, "GPU cube face data/order was lost");
        cursor += per_face;
    }
    // Reflection mips: an even surround stays even at every roughness, and an uneven one spreads over the faces.
    auto even = dds;
    for (std::size_t at = 148; at < even.size(); at += 2)
        put_radiance(even.data() + at, .5f);
    for (const unsigned drop : {0u, 1u})
    {
        const auto filtered = filtered_cube(even, drop);
        need(filtered.size() == 148 + cube_bytes(64 >> drop) && get32(filtered, 28) == levels(64 >> drop),
             "Filtered cube has a wrong size");
        for (std::size_t at = 148; at < filtered.size(); at += 8)
            need(std::abs(radiance(filtered.data() + at) - .5f) < .001f, "Cube filter changed an even surround");
    }
    const auto uneven = filtered_cube(dds, 0);
    const auto dimmest = radiance(uneven.data() + 148 + per_face - 8),
               brightest = radiance(uneven.data() + 148 + per_face * 6 - 8);
    need(dimmest > 1.f / 8 + .01f && brightest < 6.f / 8 - .01f && std::equal(dds.begin(), dds.begin() + 148 + 64 * 64 * 8,
                                                                              uneven.begin()),
         "Cube filter did not spread rough reflections or changed the sharp mip");
    auto *previous = service.texture();
    need(service.begin(options, 18, error), "Cube recapture admission failed");
    need(!service.capture_next(
             19, [](const MapCubemapFace &) {}, error) &&
             service.texture() == previous && !service.status().busy,
         "Stale cube capture replaced a published texture");
    options.resolution = D3D11_REQ_TEXTURECUBE_DIMENSION * 2u;
    need(!service.begin(options, 20, error) && service.texture() == previous,
         "Oversize cube capture altered the published texture");
    options.resolution = 3;
    need(!service.begin(options, 21, error) && service.texture() == previous,
         "Non-power-of-two cube capture altered the published texture");
}
}
