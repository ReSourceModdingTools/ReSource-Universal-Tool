#include "formats/map_cubemap_projection.hpp"
#include "foundation/model_material_indexed.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
void require(bool v, const std::string &text)
{
    if (!v)
        throw Error("Cubemap projection: " + text);
}
void gpu(HRESULT hr, const char *text)
{
    require(SUCCEEDED(hr), text);
}
Bytes compile(const std::string &source, const char *entry, const char *target)
{
    ComPtr<ID3DBlob> code, messages;
    const auto hr = D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
    require(SUCCEEDED(hr), messages ? static_cast<const char *>(messages->GetBufferPointer()) : "test shader failed");
    const auto *at = static_cast<const std::uint8_t *>(code->GetBufferPointer());
    return Bytes(at, at + code->GetBufferSize());
}
// The same shader with an instruction that does nothing after its first declaration.
Bytes pad_declarations(const Bytes &code)
{
    const auto get = [&](std::size_t at) {
        std::uint32_t v;
        std::memcpy(&v, code.data() + at, 4);
        return v;
    };
    Bytes out = code;
    const auto put = [&](std::size_t at, std::uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
    std::size_t program = 0;
    for (std::uint32_t i = 0; i < get(28); ++i)
        if (get(32 + i * 4) != 0 && get(get(32 + i * 4)) == 0x58454853) // SHEX
            program = get(32 + i * 4);
    require(program != 0, "the test shader has no program");
    for (std::uint32_t i = 0; i < get(28); ++i)
        if (get(32 + i * 4) > program)
            put(32 + i * 4, get(32 + i * 4) + 4);
    put(program + 4, get(program + 4) + 4);
    put(program + 12, get(program + 12) + 1);
    put(24, get(24) + 4);
    const auto at = program + 16 + (get(program + 16) >> 24 & 127) * 4;
    const std::uint8_t nop[4]{58, 0, 0, 1};
    out.insert(out.begin() + std::ptrdiff_t(at), nop, nop + 4);
    std::uint32_t digest[4];
    dxbc_checksum(out.data(), out.size(), digest);
    std::memcpy(out.data() + 4, digest, sizeof digest);
    return out;
}
// The cubemap read of the native map shaders: position is TEXCOORD4 plus cb2[0].yzw, the cube number is the fourth
// coordinate. `table` adds a constant table the shader already has.
std::string source(bool table, const std::string &position, const std::string &read)
{
    return std::string(R"(
struct Row { float4 point_id, ray; };
StructuredBuffer<Row> rows : register(t0);
cbuffer Camera : register(b2) { float4 camera; };
TextureCubeArray<float4> cubes : register(t40);
SamplerState linear_clamp : register(s1);
struct V { float4 position : SV_Position; float4 ray : TEXCOORD0; float3 local : TEXCOORD4; };
V vertex(uint i : SV_VertexID)
{
    V o;
    o.position = float4((i + .5) / COUNT * 2 - 1, 0, 0, 1);
    o.ray = float4(rows[i].ray.xyz, rows[i].point_id.w);
    o.local = rows[i].point_id.xyz - camera.yzw;
    return o;
}
)") + (table ? "static const float4 known[3] = {{1,2,3,4},{5,6,7,8},{9,10,11,12}};\n" : "") +
           "struct P { float4 color : SV_Target0; float4 world : SV_Target1; };\n"
           "P pixel(V v)\n{\n    P o;\n    float3 world = " + position + ";\n    o.color = " + read +
           ";\n    o.world = float4(world, " + (table ? "known[uint(v.ray.w) % 3].z" : "0") + ");\n    return o;\n}\n";
}
struct Case
{
    float point[3], id, ray[3], pad;
};
struct Pixel
{
    float color[4], world[4];
};
// Draws 1 pixel per case and returns what the shader wrote. Texels of cube n hold their own direction and n.
class Bench
{
  public:
    Bench(std::vector<Case> cases_, unsigned cubes) : cases(std::move(cases_))
    {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        gpu(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr,
                              &context),
            "no software device");
        const UINT count = UINT(cases.size());
        D3D11_BUFFER_DESC b{UINT(count * sizeof(Case)), D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Case)};
        D3D11_SUBRESOURCE_DATA data{cases.data(), 0, 0};
        ComPtr<ID3D11Buffer> buffer, camera;
        gpu(device->CreateBuffer(&b, &data, &buffer), "case buffer");
        gpu(device->CreateShaderResourceView(buffer.Get(), nullptr, &rows), "case view");
        const float origin[4]{77, 120, -340, 65};
        b = {sizeof origin, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        data.pSysMem = origin;
        gpu(device->CreateBuffer(&b, &data, &camera), "camera buffer");
        std::vector<float> texels;
        for (unsigned cube = 0; cube < cubes; ++cube)
            for (unsigned face = 0; face < 6; ++face)
                for (unsigned y = 0; y < size; ++y)
                    for (unsigned x = 0; x < size; ++x)
                    {
                        const float u = (x + .5f) / size * 2 - 1, v = (y + .5f) / size * 2 - 1;
                        const float d[6][3]{{1, -v, -u}, {-1, -v, u}, {u, 1, v}, {u, -1, -v}, {u, -v, 1}, {-u, -v, -1}};
                        texels.insert(texels.end(), {d[face][0], d[face][1], d[face][2], float(cube)});
                    }
        D3D11_TEXTURE2D_DESC t{size, size, 1, cubes * 6, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_TEXTURECUBE};
        std::vector<D3D11_SUBRESOURCE_DATA> layers(cubes * 6);
        for (std::size_t i = 0; i < layers.size(); ++i)
            layers[i] = {texels.data() + i * size * size * 4, size * 16, 0};
        ComPtr<ID3D11Texture2D> texture;
        gpu(device->CreateTexture2D(&t, layers.data(), &texture), "cube texture");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = t.Format;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
        view.TextureCubeArray = {0, 1, 0, cubes};
        gpu(device->CreateShaderResourceView(texture.Get(), &view, &images), "cube view");
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        gpu(device->CreateSamplerState(&s, &sampler), "sampler");
        t = {count, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11RenderTargetView *targets[2]{};
        for (int i = 0; i < 2; ++i)
        {
            gpu(device->CreateTexture2D(&t, nullptr, &color[i]), "target");
            gpu(device->CreateRenderTargetView(color[i].Get(), nullptr, &target[i]), "target view");
            targets[i] = target[i].Get();
        }
        t.Usage = D3D11_USAGE_STAGING;
        t.BindFlags = 0;
        t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        gpu(device->CreateTexture2D(&t, nullptr, &staging), "readback");
        const D3D11_VIEWPORT port{0, 0, float(count), 1, 0, 1};
        context->RSSetViewports(1, &port);
        context->OMSetRenderTargets(2, targets, nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        context->VSSetShaderResources(0, 1, rows.GetAddressOf());
        context->VSSetConstantBuffers(2, 1, camera.GetAddressOf());
        context->PSSetConstantBuffers(2, 1, camera.GetAddressOf());
        context->PSSetShaderResources(40, 1, images.GetAddressOf());
        context->PSSetSamplers(1, 1, sampler.GetAddressOf());
    }
    std::vector<Pixel> run(const Bytes &vertex, const Bytes &pixel)
    {
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        gpu(device->CreateVertexShader(vertex.data(), vertex.size(), nullptr, &vs), "vertex shader refused");
        gpu(device->CreatePixelShader(pixel.data(), pixel.size(), nullptr, &ps), "pixel shader refused");
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->Draw(UINT(cases.size()), 0);
        std::vector<Pixel> out(cases.size());
        for (int i = 0; i < 2; ++i)
        {
            context->CopyResource(staging.Get(), color[i].Get());
            D3D11_MAPPED_SUBRESOURCE map{};
            gpu(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "readback map");
            for (std::size_t k = 0; k < out.size(); ++k)
                std::memcpy(i ? out[k].world : out[k].color, static_cast<const char *>(map.pData) + k * 16, 16);
            context->Unmap(staging.Get(), 0);
        }
        return out;
    }
    static constexpr unsigned size = 128;
    std::vector<Case> cases;

  private:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ShaderResourceView> rows, images;
    ComPtr<ID3D11Texture2D> color[2], staging;
    ComPtr<ID3D11RenderTargetView> target[2];
};
Brush block(const std::array<Vec3, 3> &axes, Vec3 lo, Vec3 hi, ObjectId id)
{
    Brush brush;
    brush.id = id;
    const auto at = [&](double x, double y, double z) { return axes[0] * x + axes[1] * y + axes[2] * z; };
    const double low[3]{lo.x, lo.y, lo.z}, high[3]{hi.x, hi.y, hi.z};
    for (int axis = 0; axis < 3; ++axis)
        for (int side = 0; side < 2; ++side)
        {
            const auto corner = [&](int u, int v) {
                double p[3];
                p[axis] = side ? high[axis] : low[axis];
                p[(axis + 1) % 3] = u ? high[(axis + 1) % 3] : low[(axis + 1) % 3];
                p[(axis + 2) % 3] = v ? high[(axis + 2) % 3] : low[(axis + 2) % 3];
                return at(p[0], p[1], p[2]);
            };
            Face face;
            face.material = "world/test_wall";
            // cross(p2-p0,p1-p0) points outward.
            face.points = side ? std::array<Vec3, 3>{corner(0, 0), corner(0, 1), corner(1, 0)}
                               : std::array<Vec3, 3>{corner(0, 0), corner(1, 0), corner(0, 1)};
            brush.faces.push_back(std::move(face));
        }
    return brush;
}
Bytes sample_rows(std::initializer_list<Vec3> points)
{
    Bytes out;
    for (const auto &p : points)
        for (double v : {p.x, p.y, p.z, 0.})
        {
            const auto value = std::uint32_t(std::int32_t(std::round(v)));
            for (int b = 0; b < 4; ++b)
                out.push_back(std::uint8_t(value >> (8 * b)));
        }
    return out;
}
Entity cubemap(ObjectId id, const std::string &origin, std::vector<std::pair<std::string, std::string>> keys = {})
{
    Entity e;
    e.id = id;
    e.set_property("classname", "env_cubemap");
    e.set_property("origin", origin);
    for (auto &[key, value] : keys)
        e.set_property(key, value);
    return e;
}
bool near_to(double a, double b, double by)
{
    return std::abs(a - b) <= by;
}
void test_boxes()
{
    // A 400 x 240 x 160 room turned by 30 degrees, with a pillar that must not become a wall.
    const double c = std::sqrt(.75), s = .5;
    const std::array<Vec3, 3> axes{Vec3{c, s, 0}, Vec3{-s, c, 0}, Vec3{0, 0, 1}};
    Entity world;
    world.id = 1;
    world.set_property("classname", "worldspawn");
    const Vec3 lo{-100, -120, 0}, hi{300, 120, 160};
    for (const auto &[a, b] : {std::pair{Vec3{-110, -130, -10}, Vec3{310, 130, 0}}, {Vec3{-110, -130, 0}, Vec3{-100, 130, 160}},
                               {Vec3{300, -130, 0}, Vec3{310, 130, 160}}, {Vec3{-100, -130, 0}, Vec3{300, -120, 160}},
                               {Vec3{-100, 120, 0}, Vec3{300, 130, 160}}, {Vec3{100, 60, 0}, Vec3{120, 80, 160}},
                               {Vec3{-110, -130, 160}, Vec3{310, 130, 170}}})
        world.brushes.push_back(block(axes, a, b, 100 + world.brushes.size()));
    Document document;
    document.entities = {world, cubemap(2, "0 0 64"), cubemap(3, "0 0 64", {{cubemap_projection_fit_key, "1"}}),
                         cubemap(4, "10 20 30", {{"mins", "-50 -60 -30"}, {"maxs", "150 60 98"}, {"angles", "0 90 0"}}),
                         cubemap(5, "1 1 1", {{"mins", "10 -60 -30"}, {"maxs", "150 60 98"}}),
                         cubemap(6, "9 9 9", {{"mins", "-1 -1 -1"}, {"maxs", "1 1 1"}})};
    require(cubemap_projection_authored(document), "an authored box is not seen");
    CubemapProjectionReport report;
    const auto rows = sample_rows({{0, 0, 64}, {0, 0, 64}, {10, 20, 30}, {1, 1, 1}});
    auto boxes = resolve_cubemap_projections(document, rows, report);
    require(boxes.size() == 4 && !boxes[0].enabled && boxes[1].enabled && boxes[2].enabled && !boxes[3].enabled,
            "boxes are on the wrong cubemaps");
    require(report.problems.size() == 2 && report.problems[0].first == 5 && report.problems[1].first == 6 &&
                report.notes.size() == 1,
            "an unusable box is not reported on its entity");
    const auto &fit = boxes[1];
    const Vec3 middle = axes[0] * 100 + axes[2] * 80;
    require(near_to(fit.half.x, 200, 1) && near_to(fit.half.y, 120, 1) && near_to(fit.half.z, 80, 1) &&
                length(fit.center - middle) < 2 && near_to(dot(fit.axes[0], axes[0]), 1, 1e-4),
            "the fitted box is not the room: " + (report.notes.empty() ? std::string{} : report.notes[0]));
    const auto &turned = boxes[2]; // +X of the box is world +Y
    require(near_to(turned.center.x, 10, 1e-6) && near_to(turned.center.y, 70, 1e-6) &&
                near_to(turned.center.z, 64, 1e-6) && near_to(turned.half.x, 100, 1e-6),
            "an authored box is turned the wrong way");
    // Without its ceiling the room has no box.
    document.entities[0].brushes.pop_back();
    report = {};
    boxes = resolve_cubemap_projections(document, rows, report);
    require(!boxes[1].enabled && report.problems.size() == 3 &&
                report.problems[0].second.find("top") != std::string::npos,
            "an open room got a box or the open side is not named");
    document.entities = {world, cubemap(2, "0 0 64")};
    require(!cubemap_projection_authored(document) && resolve_cubemap_projections(document, rows, report).empty(),
            "a map without boxes got one");
    (void)lo;
    (void)hi;
}
std::vector<CubemapProjection> test_projections()
{
    std::vector<CubemapProjection> boxes(3);
    const double c = std::cos(.6), s = std::sin(.6);
    boxes[1].enabled = true;
    boxes[1].axes = {Vec3{c, s, 0}, Vec3{-s, c, 0}, Vec3{0, 0, 1}};
    boxes[1].center = {1000, -500, 200};
    boxes[1].half = {300, 200, 120};
    boxes[1].origin = {900, -450, 150};
    boxes[2].enabled = true;
    boxes[2].center = {0, 0, 0};
    boxes[2].half = {64, 512, 256};
    boxes[2].origin = {10, 100, -30};
    return boxes;
}
std::vector<Case> test_cases(const std::vector<CubemapProjection> &boxes)
{
    std::vector<Case> out;
    std::uint32_t state = 12345;
    const auto random = [&] {
        state = state * 1664525 + 1013904223;
        return double(state >> 8) / double(1 << 24) * 2 - 1;
    };
    for (int i = 0; i < 1500; ++i)
    {
        const auto &b = boxes[i % 3];
        Vec3 local{random() * 1.2, random() * 1.2, random() * 1.2}, ray{random(), random(), random()};
        if (i % 5 == 0)
            local.x = 1; // on a wall
        if (i % 7 == 0)
            ray = {0, i % 2 ? 1. : -1., 0}; // along 1 axis
        const Vec3 half = b.enabled ? b.half : Vec3{500, 500, 500};
        const Vec3 p = b.center + b.axes[0] * (local.x * half.x) + b.axes[1] * (local.y * half.y) +
                       b.axes[2] * (local.z * half.z);
        out.push_back({{float(p.x), float(p.y), float(p.z)}, float(i % 3), {float(ray.x), float(ray.y), float(ray.z)}, 0});
    }
    return out;
}
// Largest angle between what the shader read and the expected direction; a wrong cube or table value counts as 1.
double worst_error(const std::vector<Case> &cases, const std::vector<CubemapProjection> &boxes,
                   const std::vector<Pixel> &pixels, bool table, std::size_t &projected)
{
    double worst = 0;
    projected = 0;
    for (std::size_t i = 0; i < cases.size(); ++i)
    {
        const auto &k = cases[i];
        const auto &b = boxes[std::size_t(k.id)];
        const Vec3 p{k.point[0], k.point[1], k.point[2]}, r{k.ray[0], k.ray[1], k.ray[2]};
        // Points within a rounding step of the edge of the box can fall on either side.
        bool edge = false;
        for (int a = 0; a < 3; ++a)
        {
            const double h[3]{b.half.x, b.half.y, b.half.z};
            edge = edge || std::abs(std::abs(dot(b.axes[a], p - b.center)) - h[a] - 1) < .01;
        }
        if (b.enabled && edge)
            continue;
        const auto want = cubemap_projection_direction(b, p, r);
        projected += !(want == r);
        const auto &got = pixels[i].color;
        const double angle = length(normalized(want) - normalized({got[0], got[1], got[2]}));
        worst = std::max(worst, std::isfinite(angle) ? angle : 1.);
        const float known[3]{3, 7, 11};
        if (!near_to(got[3], k.id, 1e-3) || !near_to(pixels[i].world[3], table ? known[int(k.id)] : 0, 1e-6))
            worst = std::max(worst, 1.);
    }
    return worst;
}
void test_shaders()
{
    const auto boxes = test_projections();
    auto cases = test_cases(boxes);
    const auto count = "#define COUNT " + std::to_string(cases.size()) + "\n";
    Bench bench(cases, 3);
    const std::string world = "v.local + camera.yzw", read = "cubes.SampleLevel(linear_clamp, v.ray, 0)";
    // A texel of the test cube is 2/size wide; filtering across a cube edge can be off by about 1.
    const double tolerance = 2. / Bench::size;
    for (const bool table : {false, true})
        for (const auto &sample : {read, std::string("cubes.Sample(linear_clamp, v.ray)"),
                                   std::string("cubes.SampleBias(linear_clamp, v.ray, 0)")})
        {
            const auto text = count + source(table, world, sample);
            const auto vertex = compile(text, "vertex", "vs_5_0"), pixel = compile(text, "pixel", "ps_5_0");
            Bytes patched, again, other;
            std::string reason;
            require(project_cubemap_shader(pixel, boxes, patched, reason) == CubemapShaderPatch::Patched, reason);
            std::uint32_t digest[4];
            dxbc_checksum(patched.data(), patched.size(), digest);
            require(!std::memcmp(digest, patched.data() + 4, sizeof digest), "wrong container checksum");
            const auto original = bench.run(vertex, pixel), result = bench.run(vertex, patched);
            std::size_t projected = 0;
            const double worst = worst_error(cases, boxes, result, table, projected);
            require(projected > cases.size() / 5, "the test reaches too few projected points");
            require(worst < tolerance, "the shader reads the wrong direction (off by " + std::to_string(worst) + ")");
            // Cubes without a box, and points outside theirs, read bit for bit what the original reads.
            for (std::size_t i = 0; i < cases.size(); ++i)
            {
                const auto &k = cases[i];
                const Vec3 p{k.point[0], k.point[1], k.point[2]}, r{k.ray[0], k.ray[1], k.ray[2]};
                const auto &b = boxes[std::size_t(k.id)];
                const bool flat = !b.enabled || (std::abs(dot(b.axes[0], p - b.center)) > b.half.x + 1.01);
                require(!flat || !std::memcmp(&original[i], &result[i], sizeof(Pixel)),
                        "a point without a box changed");
            }
            // Boxes from an earlier map are replaced, not applied on top.
            auto moved = boxes;
            moved[1].half = moved[1].half * 3;
            moved[2].enabled = false;
            require(project_cubemap_shader(pixel, moved, other, reason) == CubemapShaderPatch::Patched &&
                        project_cubemap_shader(other, boxes, again, reason) == CubemapShaderPatch::Patched,
                    reason);
            const auto twice = bench.run(vertex, again);
            require(!std::memcmp(twice.data(), result.data(), twice.size() * sizeof(Pixel)),
                    "boxes of an earlier map stay in the shader");
            // Padding between declarations, as edited shaders have it, is not the start of the code.
            const auto padded = pad_declarations(pixel);
            require(project_cubemap_shader(padded, boxes, other, reason) == CubemapShaderPatch::Patched, reason);
            const auto spaced = bench.run(vertex, other);
            require(!std::memcmp(spaced.data(), result.data(), spaced.size() * sizeof(Pixel)),
                    "a padded shader reads something else");
            // The bench must notice a wrong program: 1 instruction of the block (distance = the smaller of 2) swapped.
            Bytes broken = patched;
            std::size_t swapped = 0;
            for (std::size_t at = broken.size() - 4; at-- > 36 && !swapped;)
                if (at % 4 == 0)
                {
                    std::uint32_t v;
                    std::memcpy(&v, broken.data() + at, 4);
                    if (v == (51u | 7u << 24)) // min with 3 plain temporaries
                    {
                        v = 52u | 7u << 24; // max
                        std::memcpy(broken.data() + at, &v, 4);
                        swapped = at;
                    }
                }
            require(swapped, "the block has no minimum to break");
            dxbc_checksum(broken.data(), broken.size(), digest);
            std::memcpy(broken.data() + 4, digest, sizeof digest);
            require(worst_error(cases, boxes, bench.run(vertex, broken), table, projected) > tolerance * 4,
                    "a broken shader passes the test");
        }
    // Shaders the patch does not cover are named, never changed.
    const auto status = [&](const std::string &position, const std::string &sample, std::string &reason) {
        Bytes out;
        const auto result =
            project_cubemap_shader(compile(count + source(false, position, sample), "pixel", "ps_5_0"), boxes, out, reason);
        require(out.empty() || result == CubemapShaderPatch::Patched, "a refused shader was written");
        return result;
    };
    std::string reason;
    require(status(world, "v.ray", reason) == CubemapShaderPatch::Unrelated && reason.empty(),
            "a shader without cubemaps is not left alone");
    require(status("v.local + camera.xyz", read, reason) == CubemapShaderPatch::Mismatch && !reason.empty(),
            "another world position is accepted");
    require(status(world, "cubes.SampleGrad(linear_clamp, v.ray, v.ray.xyz, v.ray.yzx)", reason) ==
                    CubemapShaderPatch::Mismatch && !reason.empty(),
            "another kind of cubemap read is accepted");
    auto damaged = compile(count + source(false, world, read), "pixel", "ps_5_0");
    damaged.back() ^= 1;
    Bytes out;
    require(project_cubemap_shader(damaged, boxes, out, reason) == CubemapShaderPatch::Mismatch && out.empty(),
            "a damaged shader is accepted");
}
}
void test_map_cubemap_projection()
{
    test_boxes();
    test_shaders();
}
}
