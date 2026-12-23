// Original positive-data checks: actual native bake bytes and real GPU pixels.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "modules/ReBuild/map_baked_scene.hpp"
#include "modules/ReBuild/map_baked_scene_gpu.hpp"
#include "formats/map_baked_lighting.hpp"
#include "foundation/core.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(why);
}
std::pair<bsp::Container, BakedSceneSnapshot> fixture()
{
    Editor editor;
    editor.add_box({-128, -128, -16}, {128, 128, 0}, "authored/__baked_scene_floor");
    editor.add_box({48, 16, 0}, {80, 48, 64}, "authored/__baked_scene_post");
    const auto light = editor.add_point_entity("light", {-32, -32, 96});
    editor.set_entity_property(light, "_light", "255 128 64 1020");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    const auto compiled = compile_scene(editor.document(), options);
    need(compiled.success, "Baked scene fixture compilation failed");
    std::string error;
    bsp::Container base, baked;
    bsp::GeometryInfo geometry, baked_geometry;
    need(bsp::emit_geometry(compiled, base, geometry, error), error);
    need(bsp::emit_single_cell_world(geometry, base, error), error);
    std::vector<bsp::EntitySidecar> entities;
    need(bsp::emit_entities(editor.document(), base, entities, error), error);
    BakedLightingOptions lighting;
    lighting.workers = 1;
    lighting.luxel_size = 16;
    BakedLightingInfo info;
    need(bake_native_lighting(compiled, base, geometry, baked, baked_geometry, info, error, lighting), error);
    BakedSceneSnapshot scene;
    need(decode_baked_scene(baked, scene, error), error);
    return {std::move(baked), std::move(scene)};
}
Vec3 point(const std::array<float, 3> &p)
{
    return {p[0], p[1], p[2]};
}
std::array<double, 3> sample(const BakedSceneSnapshot &scene, const BakedSceneView &view, unsigned pixel_x,
                             unsigned pixel_y)
{
    const double sx = ((pixel_x + .5) / 128. * 2 - 1) / 1.7320508, sy = (1 - (pixel_y + .5) / 128. * 2) / 1.7320508;
    const auto ray = normalized(view.forward + view.right * sx + view.up * sy);
    double nearest = INFINITY;
    std::array<double, 3> result{};
    bool hit = false;
    for (const auto &range : scene.ranges)
        for (std::size_t i = range.first; i < range.first + range.count; i += 3)
        {
            const auto &a = scene.vertices[i];
            const auto &b = scene.vertices[i + 1];
            const auto &c = scene.vertices[i + 2];
            const auto e1 = point(b.position) - point(a.position), e2 = point(c.position) - point(a.position),
                       h = cross(ray, e2);
            const auto det = dot(e1, h);
            if (std::abs(det) < 1e-10)
                continue;
            const auto s = view.eye - point(a.position);
            const auto u = dot(s, h) / det;
            if (u < 0 || u > 1)
                continue;
            const auto q = cross(s, e1);
            const auto v = dot(ray, q) / det;
            if (v < 0 || u + v > 1)
                continue;
            const auto distance = dot(e2, q) / det;
            if (distance < 1 || distance >= nearest)
                continue;
            nearest = distance;
            hit = true;
            const double lu = a.lightmap_uv[0] * (1 - u - v) + b.lightmap_uv[0] * u + c.lightmap_uv[0] * v,
                         lv = a.lightmap_uv[1] * (1 - u - v) + b.lightmap_uv[1] * u + c.lightmap_uv[1] * v;
            const auto &page = scene.lighting.pages[range.page];
            const double x = lu * page.width - .5, y = lv * page.height - .5, tx = x - std::floor(x),
                         ty = y - std::floor(y);
            const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
            auto at = [&](int px, int py, unsigned channel) {
                return double(page.linear[std::size_t(std::clamp(py, 0, int(page.height) - 1)) * page.width +
                                          std::clamp(px, 0, int(page.width) - 1)][channel]);
            };
            for (unsigned channel = 0; channel < 3; ++channel)
                result[channel] = (at(x0, y0, channel) * (1 - tx) + at(x0 + 1, y0, channel) * tx) * (1 - ty) +
                                  (at(x0, y0 + 1, channel) * (1 - tx) + at(x0 + 1, y0 + 1, channel) * tx) * ty;
        }
    need(hit, "CPU independent baked pixel oracle missed geometry");
    return result;
}
unsigned display(double value)
{
    value = std::clamp(value, 0., 1.);
    return unsigned(std::lround((value <= .0031308 ? 12.92 * value : 1.055 * std::pow(value, 1 / 2.4) - .055) * 255));
}
}
void test_map_baked_scene()
{
    auto [bsp, scene] = fixture();
    need(scene.vertices.size() == 72 && scene.ranges.size() == 2 && scene.materials.requirements.size() == 2 &&
             scene.lighting.structural_ready && !scene.lighting.engine_ready,
         "Baked scene projection counts/readiness differ");
    need(scene.bounds.minimum.x == -128 && scene.bounds.maximum.z == 64 && scene.omitted_meshes == 0,
         "Baked scene bounds/overlay classification differ");
    std::string error;
    Bytes bytes;
    need(bsp::encode_container(bsp, bytes, error), error);
    need(scene.lighting.source_sha256 == sha256_hex(bytes), "Baked scene identity lost exact compiled bytes");
    for (std::size_t i = 0; i < scene.vertices.size(); ++i)
    {
        const auto &v = scene.vertices[i];
        const auto &chart = scene.lighting.charts[i / 3];
        need(v.lightmap_uv == chart.uv[i % 3], "Baked scene GPU source did not preserve actual secondary UV");
        need(std::isfinite(v.position[0]) && std::abs(length(point(v.normal)) - 1) < 1e-6,
             "Baked scene lost finite unit source normals");
    }
    const auto before = scene.lighting.source_sha256;
    auto corrupt = bsp;
    corrupt.lumps[0x69].bytes.clear();
    need(!decode_baked_scene(corrupt, scene, error) && scene.lighting.source_sha256 == before &&
             scene.vertices.size() == 72,
         "Invalid BSP replaced last-good baked scene");
    BakedPreviewOptions bounded;
    bounded.memory_budget = 1024 * 1024;
    bounded.max_triangles = 1;
    need(!decode_baked_scene(bsp, scene, error, bounded) && scene.lighting.source_sha256 == before,
         "Baked scene ignored triangle admission");
    std::atomic_bool cancelled{true};
    bounded = {};
    bounded.cancel = &cancelled;
    need(!decode_baked_scene(bsp, scene, error, bounded) && scene.lighting.source_sha256 == before,
         "Cancelled baked scene published geometry");
}
void test_map_baked_scene_gpu(ID3D11Device *device)
{
    auto [bsp, decoded] = fixture();
    auto scene = std::make_shared<const BakedSceneSnapshot>(std::move(decoded));
    MapBakedSceneCanvas canvas(device);
    canvas.set_scene(scene);
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    BakedSceneView view;
    view.eye = {0, -220, 180};
    view.forward = normalized(Vec3{0, 220, -180});
    view.right = {1, 0, 0};
    view.up = cross(view.right, view.forward);
    view.irradiance_only = true;
    view.tonemap = false;
    auto read = [&](const BakedSceneView &input) {
        auto *image = canvas.render(128, 128, input);
        ComPtr<ID3D11Resource> resource;
        image->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        need(SUCCEEDED(resource.As(&texture)), "Baked scene output is not2D");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        need(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)),
             "Baked scene GPU readback allocation failed");
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        need(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "Baked scene GPU readback failed");
        std::array<std::uint8_t, 4> pixel{};
        std::memcpy(pixel.data(), static_cast<const std::uint8_t *>(mapped.pData) + 64 * mapped.RowPitch + 64 * 4, 4);
        context->Unmap(staging.Get(), 0);
        return pixel;
    };
    const auto expected = sample(*scene, view, 64, 64);
    const auto irradiance = read(view);
    for (unsigned c = 0; c < 3; ++c)
        need(std::abs(int(irradiance[c]) - int(display(expected[c]))) <= 3,
             "GPU baked irradiance disagrees with independent secondary-UV bilinear sample");
    need(irradiance[3] == 255, "Baked scene alpha is not opaque");
    view.irradiance_only = false;
    const auto albedo = read(view);
    for (unsigned c = 0; c < 3; ++c)
        need(std::abs(int(albedo[c]) - int(display(expected[c] * .5))) <= 3,
             "Baked scene double-lit its neutral albedo or failed actual bake multiplication");
    need(canvas.status().textured_ranges == 0 && canvas.status().missing_albedo_ranges == 2,
         "Missing exact albedo provider was not disclosed");
    view.tonemap = true;
    const auto mapped = read(view);
    for (unsigned c = 0; c < 3; ++c)
    {
        const auto value = expected[c] * .5;
        need(std::abs(int(mapped[c]) - int(display(value / (1 + value)))) <= 3,
             "GPU baked HDR tone mapping differs from sampled irradiance");
    }
    view.exposure = 1;
    const auto exposed = read(view);
    need(exposed[1] > mapped[1], "Baked scene exposure did not update GPU display constants");
    auto broken = std::make_shared<BakedSceneSnapshot>(*scene);
    broken->vertices[0].lightmap_uv[0] = NAN;
    bool refused = false;
    try
    {
        canvas.set_scene(broken);
    }
    catch (const Error &)
    {
        refused = true;
    }
    need(refused && read(view) == exposed, "Failed GPU source admission discarded last-good baked geometry");
    view.forward = {NAN, 0, 1};
    refused = false;
    try
    {
        canvas.render(128, 128, view);
    }
    catch (const Error &)
    {
        refused = true;
    }
    need(refused, "Nonfinite baked camera reached GPU constants");
}
}
