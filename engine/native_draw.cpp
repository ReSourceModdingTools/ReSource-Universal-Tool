// Shared game-shader drawing (native_draw.hpp). Built from material_preview's native path: generated game vertex
// stages over editor vertex records, engine PS bindings, opaque -> scene depth copy -> sorted translucent.
#include "engine/native_draw.hpp"
#include "engine/map_viewport_source.hpp"
#include "engine/model_material.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace rsr::native_draw
{
namespace
{
using Microsoft::WRL::ComPtr;

// The editor vertex contract map::NativeVertexStages compiles against (struct In / InstIn / Out, vs, vsinstanced,
// editorProject, the Gizmo transform it reads for selections), projecting through a general row-vector matrix so
// off-centre and orthographic cameras draw exactly as the caller frames them.
constexpr char kContract[] = R"HLSL(
cbuffer Camera:register(b0){row_major float4x4 viewProjection;float4 eye;};
cbuffer Gizmo:register(b6){float4 transformX,transformY,transformZ,normalX,normalY,normalZ,pivotActive;};
struct In{float3 position:POSITION;float3 color:COLOR;float selected:TEXCOORD0;float3 normal:NORMAL;float2 uv:TEXCOORD2;
float4 weights:TEXCOORD3;};
struct Out{float4 position:SV_POSITION;float3 color:COLOR;float3 normal:NORMAL;float3 world:TEXCOORD0;
float selected:TEXCOORD1;float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;};
float4 editorProject(float3 w){return mul(float4(w,1),viewProjection);}
Out vs(In v){Out o;o.world=v.position;o.position=editorProject(o.world);o.color=v.color;o.normal=v.normal;
o.selected=v.selected;o.uv=v.uv;o.weights=v.weights;return o;}
struct InstIn{float3 position:POSITION;float3 color:COLOR;float selected:TEXCOORD0;float3 normal:NORMAL;
float2 uv:TEXCOORD2;float4 weights:TEXCOORD3;float4 row0:TEXCOORD4;float4 row1:TEXCOORD5;float4 row2:TEXCOORD6;
float4 extra:TEXCOORD7;};
Out vsinstanced(InstIn i){In v;float4 p=float4(i.position,1);
v.position=float3(dot(i.row0,p),dot(i.row1,p),dot(i.row2,p));
float3 n=float3(dot(i.row0.xyz,i.normal),dot(i.row1.xyz,i.normal),dot(i.row2.xyz,i.normal));
v.normal=dot(n,n)>1e-12?normalize(n):n;v.color=i.color;v.selected=i.extra.x;v.uv=i.uv;v.weights=i.weights;return vs(v);}
)HLSL";
// Opaque depth (any sample count, sample 0) -> R32 scene depth for depthBuffer (t73) readers.
constexpr char kDepthCopyMs[] = R"(Texture2DMS<float> src:register(t0);RWTexture2D<float> dst:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){uint w,h;dst.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
dst[id.xy]=src.Load(int2(id.xy),0);})";
constexpr char kDepthCopy[] = R"(Texture2D<float> src:register(t0);RWTexture2D<float> dst:register(u0);
[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){uint w,h;dst.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
dst[id.xy]=src.Load(int3(id.xy,0));})";

ComPtr<ID3DBlob> compile(const char *source, const char *entry, const char *profile)
{
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(source, std::char_traits<char>::length(source), "native_draw", nullptr, nullptr, entry,
                          profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
        throw std::runtime_error(std::string("Native draw shader failed: ") +
                                 (errors ? static_cast<const char *>(errors->GetBufferPointer()) : entry));
    return code;
}
void require(HRESULT hr, const char *what)
{
    if (FAILED(hr))
        throw std::runtime_error(what);
}
struct CameraConstants
{
    float view_projection[16];
    float eye[4];
};
bool reads_depth(const ModelMaterialBinding *m)
{
    return drawable(m) && std::any_of(m->native->resources.begin(), m->native->resources.end(),
                                      [](const auto &r) { return r.name == "depthBuffer"; });
}
}

Vertex vertex(const float position[3], const float normal[3], const float uv[2], std::uint32_t rgba8)
{
    Vertex v;
    std::copy_n(position, 3, v.position);
    std::copy_n(normal, 3, v.normal);
    std::copy_n(uv, 2, v.uv);
    for (unsigned c = 0; c < 3; ++c)
        v.color[c] = 2 + float((rgba8 >> (8 * c)) & 0xff) / 255.f; // the native VS decodes 2 + gamma RGB
    v.weights[0] = float(rgba8 >> 24) / 255.f;
    return v;
}

std::array<float, 16> reverse_depth(const std::array<float, 16> &m)
{
    auto out = m;
    for (unsigned row = 0; row < 4; ++row)
        out[row * 4 + 2] = m[row * 4 + 3] - m[row * 4 + 2];
    return out;
}

bool front_counter_clockwise(const std::array<float, 16> &m)
{
    // Linear parts of clip x, y and the viewing depth (w for perspective, the reverse-Z depth falling away from the
    // eye for orthographic). The editor camera (right, up, forward with right = forward x Z) has determinant -1 and
    // draws game-front triangles clockwise.
    auto column = [&](unsigned c) { return std::array<double, 3>{m[c], m[4 + c], m[8 + c]}; };
    const auto x = column(0), y = column(1), w = column(3);
    auto depth = w;
    if (std::abs(w[0]) + std::abs(w[1]) + std::abs(w[2]) < 1e-12)
    {
        const auto z = column(2);
        depth = {-z[0], -z[1], -z[2]};
    }
    const double det = x[0] * (y[1] * depth[2] - y[2] * depth[1]) - x[1] * (y[0] * depth[2] - y[2] * depth[0]) +
                       x[2] * (y[0] * depth[1] - y[1] * depth[0]);
    return det > 0;
}

bool drawable(const ModelMaterialBinding *m)
{
    return m && *m && m->native && !m->depth_only && !m->shadow_only;
}
bool translucent(const ModelMaterialBinding *m)
{
    return m && *m && (m->transparent || m->additive || m->decal || reads_depth(m));
}

struct Renderer::Impl
{
    ComPtr<ID3D11Device> device;
    std::unique_ptr<map::NativeVertexStages> stages;
    std::unique_ptr<map::NativeEngineState> engine;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> camera;
    ComPtr<ID3D11DepthStencilState> depth_write, depth_read, depth_equal;
    ComPtr<ID3D11BlendState> depth_only; // depth-prepass cut draws: no colour writes
    // [cull none/front/back][front counter-clockwise][decal bias]
    ComPtr<ID3D11RasterizerState> raster[3][2][2];
    ComPtr<ID3D11ComputeShader> copy_ms, copy_single;
    struct DepthCopy
    {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11UnorderedAccessView> access;
    };
    DepthCopy copy;          // one scene-depth copy, at the size of the last pass that needed it
    unsigned copy_size[2]{}; // (recreated when the pass size changes, so resized views never accumulate copies)
    std::string error;

    ID3D11RasterizerState *raster_state(D3D11_CULL_MODE cull, bool ccw, bool decal)
    {
        auto &s = raster[std::size_t(cull) - 1][ccw][decal];
        if (!s)
        {
            D3D11_RASTERIZER_DESC rs{};
            rs.FillMode = D3D11_FILL_SOLID;
            rs.CullMode = cull;
            rs.FrontCounterClockwise = ccw;
            rs.DepthClipEnable = TRUE;
            rs.MultisampleEnable = TRUE;
            if (decal)
            {
                // The map viewport's coplanar overlay bias (reverse-Z pulls toward the viewer).
                rs.DepthBias = 16;
                rs.SlopeScaledDepthBias = 1;
                rs.DepthBiasClamp = .0001f;
            }
            require(device->CreateRasterizerState(&rs, &s), "Native draw rasterizer failed");
        }
        return s.Get();
    }
    // Copies the pass depth into a single-sample R32 texture of the pass size; null when the device cannot.
    ID3D11ShaderResourceView *copy_depth(ID3D11DeviceContext *ctx, const Pass &pass)
    {
        if (!pass.depth_view || !copy_ms || !copy_single)
            return nullptr;
        ComPtr<ID3D11Resource> resource;
        pass.depth_view->GetResource(&resource);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        pass.depth_view->GetDesc(&sd);
        auto &c = copy;
        if (c.texture && (copy_size[0] != pass.width || copy_size[1] != pass.height))
            c = {};
        if (!c.texture)
        {
            copy_size[0] = pass.width;
            copy_size[1] = pass.height;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = pass.width;
            td.Height = pass.height;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_FLOAT;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &c.texture)) ||
                FAILED(device->CreateShaderResourceView(c.texture.Get(), nullptr, &c.view)) ||
                FAILED(device->CreateUnorderedAccessView(c.texture.Get(), nullptr, &c.access)))
            {
                c = {};
                return nullptr;
            }
        }
        ID3D11RenderTargetView *color = pass.color;
        ctx->OMSetRenderTargets(1, &color, nullptr); // the depth target cannot be read while bound
        ID3D11ShaderResourceView *src = pass.depth_view;
        ID3D11UnorderedAccessView *dst = c.access.Get();
        ctx->CSSetShader(sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS ? copy_ms.Get() : copy_single.Get(),
                         nullptr, 0);
        ctx->CSSetShaderResources(0, 1, &src);
        ctx->CSSetUnorderedAccessViews(0, 1, &dst, nullptr);
        ctx->Dispatch((pass.width + 7) / 8, (pass.height + 7) / 8, 1);
        ID3D11ShaderResourceView *no_src = nullptr;
        ID3D11UnorderedAccessView *no_dst = nullptr;
        ctx->CSSetShaderResources(0, 1, &no_src);
        ctx->CSSetUnorderedAccessViews(0, 1, &no_dst, nullptr);
        ctx->CSSetShader(nullptr, nullptr, 0);
        ctx->OMSetRenderTargets(1, &color, pass.depth);
        return c.view.Get();
    }
};

Renderer::Renderer(ID3D11Device *device) : impl_(std::make_unique<Impl>())
{
    auto &i = *impl_;
    i.device = device;
    i.stages = std::make_unique<map::NativeVertexStages>(device, kContract);
    i.engine = std::make_unique<map::NativeEngineState>(device);
    const auto vs = compile(kContract, "vs", "vs_5_0");
    const auto layout = map_viewport_vertex_layout();
    require(device->CreateInputLayout(layout.data(), UINT(layout.size()), vs->GetBufferPointer(), vs->GetBufferSize(),
                                      &i.layout),
            "Native draw input layout failed");
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(CameraConstants);
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    require(device->CreateBuffer(&cb, nullptr, &i.camera), "Native draw camera buffer failed");
    D3D11_DEPTH_STENCIL_DESC ds{};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    require(device->CreateDepthStencilState(&ds, &i.depth_write), "Native draw depth state failed");
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    require(device->CreateDepthStencilState(&ds, &i.depth_read), "Native draw depth state failed");
    ds.DepthFunc = D3D11_COMPARISON_EQUAL;
    require(device->CreateDepthStencilState(&ds, &i.depth_equal), "Native draw depth state failed");
    {
        D3D11_BLEND_DESC bd{}; // RenderTargetWriteMask 0
        require(device->CreateBlendState(&bd, &i.depth_only), "Native draw blend state failed");
    }
    try
    { // optional: without compute, depthBuffer readers keep the engine's far placeholder
        auto ms = compile(kDepthCopyMs, "main", "cs_5_0"), single = compile(kDepthCopy, "main", "cs_5_0");
        if (FAILED(device->CreateComputeShader(ms->GetBufferPointer(), ms->GetBufferSize(), nullptr, &i.copy_ms)) ||
            FAILED(device->CreateComputeShader(single->GetBufferPointer(), single->GetBufferSize(), nullptr,
                                               &i.copy_single)))
            i.copy_ms.Reset(), i.copy_single.Reset();
    }
    catch (const std::exception &)
    {
    }
}
Renderer::~Renderer() = default;
map::NativeEngineState &Renderer::engine()
{
    return *impl_->engine;
}
map::NativeVertexStages &Renderer::stages()
{
    return *impl_->stages;
}
const std::string &Renderer::last_error() const
{
    return impl_->error.empty() ? impl_->stages->last_error() : impl_->error;
}

Mesh Renderer::make_mesh(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices, bool dynamic) const
{
    Mesh m;
    if (vertices.empty())
        throw std::runtime_error("Native draw mesh is empty");
    std::vector<std::uint32_t> listed; // no indices: a non-indexed triangle list (Draw)
    if (indices.empty())
    {
        listed.resize(vertices.size());
        for (std::size_t k = 0; k < listed.size(); ++k)
            listed[k] = std::uint32_t(k);
    }
    const std::span<const std::uint32_t> faces = indices.empty() ? std::span<const std::uint32_t>(listed) : indices;
    const auto tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(vertices.data()),
                                                      kMapViewportVertexFloats, vertices.size(), faces.data(),
                                                      faces.size());
    auto buffer = [&](const void *data, std::size_t bytes, UINT bind, bool writable, ComPtr<ID3D11Buffer> &out) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = UINT(bytes);
        bd.Usage = writable ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = bind;
        D3D11_SUBRESOURCE_DATA init{data, 0, 0};
        require(impl_->device->CreateBuffer(&bd, &init, &out), "Native draw mesh buffer failed");
    };
    buffer(vertices.data(), vertices.size_bytes(), D3D11_BIND_VERTEX_BUFFER, dynamic, m.vertices);
    buffer(tangents.data(), tangents.size() * sizeof(map::NativeTangent), D3D11_BIND_VERTEX_BUFFER, dynamic,
           m.tangents);
    if (!indices.empty())
        buffer(indices.data(), indices.size_bytes(), D3D11_BIND_INDEX_BUFFER, false, m.indices);
    m.vertex_count = std::uint32_t(vertices.size());
    m.index_count = std::uint32_t(indices.size());
    m.bytes = vertices.size_bytes() + tangents.size() * sizeof(map::NativeTangent) + indices.size_bytes();
    return m;
}
void Renderer::update(ID3D11DeviceContext *ctx, Mesh &mesh, std::span<const Vertex> vertices,
                      std::span<const std::uint32_t> indices) const
{
    if (vertices.size() != mesh.vertex_count)
        throw std::runtime_error("Native draw mesh update changes the vertex count");
    std::vector<std::uint32_t> listed;
    if (indices.empty())
    {
        listed.resize(vertices.size());
        for (std::size_t k = 0; k < listed.size(); ++k)
            listed[k] = std::uint32_t(k);
    }
    const std::span<const std::uint32_t> faces = indices.empty() ? std::span<const std::uint32_t>(listed) : indices;
    const auto tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(vertices.data()),
                                                      kMapViewportVertexFloats, vertices.size(), faces.data(),
                                                      faces.size());
    ctx->UpdateSubresource(mesh.vertices.Get(), 0, nullptr, vertices.data(), 0, 0);
    ctx->UpdateSubresource(mesh.tangents.Get(), 0, nullptr, tangents.data(), 0, 0);
}

bool Renderer::ready(std::span<const Range> ranges)
{
    for (const auto &r : ranges)
        if (drawable(r.material))
            impl_->stages->prepare(*r.material->native, true, 0);
    return !impl_->stages->pending();
}

Stats Renderer::draw(ID3D11DeviceContext *ctx, const map::NativeFrame &frame, const Camera &camera, const Mesh &mesh,
                     std::span<const Range> ranges, const Pass &pass, const Hooks &hooks)
{
    auto &i = *impl_;
    Stats stats;
    CameraConstants cc{};
    std::copy(camera.view_projection.begin(), camera.view_projection.end(), cc.view_projection);
    std::copy(camera.eye.begin(), camera.eye.end(), cc.eye);
    cc.eye[3] = 1;
    ctx->UpdateSubresource(i.camera.Get(), 0, nullptr, &cc, 0, 0);
    map::NativeFrame nf = frame;
    std::copy(camera.eye.begin(), camera.eye.end(), nf.camera_origin);
    nf.render_target_size[0] = float(pass.width);
    nf.render_target_size[1] = float(pass.height);
    nf.z_near = camera.z_near;
    nf.z_far = camera.z_far;
    i.engine->update(ctx, nf);
    i.stages->update(ctx, nf);
    ID3D11RenderTargetView *color = pass.color;
    auto bind_pass = [&] {
        ctx->OMSetRenderTargets(1, &color, pass.depth);
        D3D11_VIEWPORT vp{0, 0, float(pass.width), float(pass.height), 0, 1};
        ctx->RSSetViewports(1, &vp);
    };
    auto setup = [&] {
        ctx->IASetInputLayout(i.layout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT stride = sizeof(Vertex), tstride = sizeof(map::NativeTangent), offset = 0;
        ID3D11Buffer *vb = mesh.vertices.Get(), *tb = mesh.tangents.Get();
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->IASetVertexBuffers(map::kNativeTangentSlot, 1, &tb, &tstride, &offset);
        ctx->IASetIndexBuffer(mesh.indices.Get(), DXGI_FORMAT_R32_UINT, 0); // null: non-indexed (Draw)
        ID3D11Buffer *cb = i.camera.Get();
        ctx->VSSetConstantBuffers(0, 1, &cb);
        ctx->GSSetShader(nullptr, nullptr, 0);
        ctx->HSSetShader(nullptr, nullptr, 0);
        ctx->DSSetShader(nullptr, nullptr, 0);
        i.engine->invalidate();
    };
    const bool ccw = front_counter_clockwise(camera.view_projection);
    auto fallback = [&](const Range &r, bool blended) {
        ++stats.fallback;
        stats.fallback_materials.push_back(r.material && !r.material->name.empty() ? r.material->name : "untextured");
        if (hooks.fallback)
        {
            hooks.fallback(r, blended);
            bind_pass();
        }
        setup();
    };
    auto draw_one = [&](const Range &r, bool blended) {
        const auto *m = r.material;
        if (m && *m && (m->depth_only || m->shadow_only))
        {
            if (hooks.draw_non_color)
                return fallback(r, blended);
            ++stats.skipped; // never drawn in a retail camera view
            return;
        }
        auto issue = [&](D3D11_CULL_MODE cull) {
            ctx->RSSetState(i.raster_state(cull, ccw != r.mirrored, m->decal));
            if (mesh.indices)
                ctx->DrawIndexed(r.count, r.first, 0);
            else
                ctx->Draw(r.count, r.first);
        };
        // Retail alpha test in the depth prepass (ModelMaterialBinding::prepass): depth from the cut material's game
        // PS with colour writes off, then the colour PS at equal depth. Without the cut's game PS the range takes the
        // fallback, whose editor shader clips it (alpha_tested). Other materials draw once.
        const bool cut = !blended && drawable(m) && m->prepass;
        if (cut)
        {
            const auto *p = m->prepass.get();
            if (!drawable(p) || !i.stages->bind(ctx, *p->native, false, true))
                return fallback(r, blended);
            ctx->OMSetBlendState(i.depth_only.Get(), nullptr, 0xffffffff);
            p->bind_native(ctx);
            i.engine->invalidate();
            i.engine->bind(ctx, *p->native);
            ctx->OMSetDepthStencilState(i.depth_write.Get(), 0);
            issue(m->cull);
        }
        if (!drawable(m) || !i.stages->bind(ctx, *m->native, false, true))
            return fallback(r, blended);
        m->bind_blend(ctx);
        m->bind_native(ctx);
        i.engine->invalidate();
        i.engine->bind(ctx, *m->native);
        ctx->OMSetDepthStencilState(cut ? i.depth_equal.Get() : blended ? i.depth_read.Get() : i.depth_write.Get(), 0);
        if (blended && r.convex)
        { // a closed convex blended surface: its far faces first, then its near faces
            issue(D3D11_CULL_FRONT);
            issue(D3D11_CULL_BACK);
        }
        else
            issue(m->cull);
        ++stats.native;
    };
    bind_pass();
    setup();
    for (const auto &r : ranges)
        if (!translucent(r.material))
            draw_one(r, false);
    if (hooks.after_opaque)
    {
        hooks.after_opaque();
        bind_pass();
        setup();
    }
    std::vector<std::size_t> order;
    bool depth_readers = false;
    for (std::size_t k = 0; k < ranges.size(); ++k)
        if (translucent(ranges[k].material))
        {
            order.push_back(k);
            depth_readers |= reads_depth(ranges[k].material);
        }
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return ranges[a].distance > ranges[b].distance; });
    ID3D11ShaderResourceView *scene_depth = depth_readers ? i.copy_depth(ctx, pass) : nullptr;
    if (scene_depth)
        i.engine->set_depth_buffer(scene_depth);
    for (const auto k : order)
        draw_one(ranges[k], true);
    if (scene_depth)
    {
        // Unbind the copy at every reader's slot: the next draw rewrites it as a UAV.
        ID3D11ShaderResourceView *none = nullptr;
        for (const auto k : order)
            if (reads_depth(ranges[k].material))
                for (const auto &res : ranges[k].material->native->resources)
                    if (res.name == "depthBuffer")
                        ctx->PSSetShaderResources(res.slot, 1, &none);
        i.engine->set_depth_buffer(nullptr);
    }
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    return stats;
}
}
