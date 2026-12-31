// Bounded local RSX sprite rendering with evidenced base material math.
// Native packed vertex/shader ABI replay and other particle branches are separate work.
#pragma once
#include <foundation/core/render/preview/efct_synthetic_2d.h>
#include <formats/core/render/preview/trail_geometry.h>
#include <formats/core/render/preview/efct_sprite_common_view.h>
#include <engine/core/render/preview/efct_pixel_visibility_context.h>
#include <formats/core/render/preview/efct_sprite_modern.h>
#include <engine/core/render/preview/particle_refraction.h>
#include <engine/shader_compile_cache.hpp>
#include <optional>
#include <formats/core/render/preview/efct_sorted_alpha.h>
#include <foundation/core/render/preview/particle_billboard.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <cstring>
#include <string>
#include <limits>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
namespace EfctPreviewDraw
{
using EfctPreviewGeometry::Basis;
using EfctPreviewGeometry::Sprite;
using EfctPreviewGeometry::Vertex;
using Microsoft::WRL::ComPtr;
// Explicit local blend equations; matching these to an authored MATL is a separate gate.
enum class Blend
{
    PremultipliedOver,
    PremultipliedAdd
};
enum class Family
{
    Sprite,
    Trail
};
struct SnapshotBatch
{
    uint64_t visibilityCollectionKey = 1;
    double visibilityClock = 0;
    // Preview-axes position of the control point the common view and its visibility query measure from.
    EfctPreviewGeometry::Vec3 origin{0, 0, 0};
    bool suppressDraw = false;
    std::optional<EfctSpriteCommonView::Config> commonView;
    std::optional<EfctSpriteModern::Params> modernSprite;
    std::shared_ptr<EfctRefraction::Resources> refraction;
    std::optional<std::array<float, 6>> uvAffine;
    std::vector<Sprite> sprites;                  // caller-proven/render-world snapshot, never simulated here
    ComPtr<ID3D11ShaderResourceView> rgbaTexture; // owned reference; caller proves suitable RGBA semantic
    ComPtr<ID3D11ShaderResourceView> colorRamp;   // optional scalar-density material ramp
    unsigned rampChannels = 1; // EfctMaterialFacade
    Blend blend = Blend::PremultipliedOver;
    bool nativeSortedAlpha2 = false;
    EfctSortedAlpha::Bounds collectionBounds;
    bool alternateView = false, depthEnabled = true,
         synthetic2D = false;     // FE adapter validates its material before selecting this camera pass.
    bool sortBackToFront = false; // explicit local translucent-sprite rendering policy
    Family family = Family::Sprite;
    std::vector<EfctTrailGeometry::Particle> trails;
    EfctTrailGeometry::Config trailConfig;
    bool trailNativeSorted = false;
    bool trailErosionEnabled = false;
    bool trailDepthFeatherUsed = false;
    bool trailTargetAlphaMaxRgb = true;
    bool spriteNativeErosion = false, spriteNativePixelProgram = false, spriteTargetAlphaMaxRgb = true,
         spriteDepthFeatherUsed = false;
    float spriteAdditiveBlendWeight = 0;
    float spriteErosionHardness = 0;
    float trailErosionHardness = 0, trailAdditiveBlendWeight = 0;
    float overbrightFactor = 1.f, alphaTestRef = 0.f, depthFeatherScale = 0.f;
};
struct Snapshot
{
    std::vector<SnapshotBatch> batches; // already in required painter order; adapter does not infer sorting
    uint64_t sourceRevision = 0;        // invalidation identity only, not a borrowed asset pointer
    uint64_t visibilityEpoch = 1;       // restart/seek/seed lifetime; stable between draws
};
inline void Hr(HRESULT value, const char *message)
{
    if (FAILED(value))
        throw std::runtime_error(message);
}
// Perspective reverse-Z input. The caller owns the SRV for the complete Draw call;
// projection33/projection43 are the untransposed projection matrix's _33/_43.
struct DepthInput
{
    ID3D11ShaderResourceView *srv = nullptr;
    float projection33 = 0, projection43 = 0;
};
// Owned by the particle scene, independently of the model-preview depth target.
struct DepthSurface
{
    ComPtr<ID3D11Device> owner;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11DepthStencilView> writeView, readOnlyView;
    ComPtr<ID3D11ShaderResourceView> srv;
    UINT width = 0, height = 0;
    void Reset()
    {
        srv.Reset();
        readOnlyView.Reset();
        writeView.Reset();
        texture.Reset();
        owner.Reset();
        width = height = 0;
    }
    void Ensure(ID3D11Device *device, UINT w, UINT h)
    {
        if (!device || !w || !h || w > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || h > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
            throw std::runtime_error("Invalid particle depth dimensions/device");
        if (owner.Get() == device && width == w && height == h && texture && writeView && readOnlyView && srv)
            return;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> next;
        ComPtr<ID3D11DepthStencilView> write, read;
        ComPtr<ID3D11ShaderResourceView> view;
        Hr(device->CreateTexture2D(&td, nullptr, &next), "Cannot create particle scene depth texture");
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        Hr(device->CreateDepthStencilView(next.Get(), &dd, &write), "Cannot create particle scene depth write view");
        dd.Flags = D3D11_DSV_READ_ONLY_DEPTH;
        Hr(device->CreateDepthStencilView(next.Get(), &dd, &read), "Cannot create particle scene read-only depth view");
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        Hr(device->CreateShaderResourceView(next.Get(), &sd, &view),
           "Cannot create particle scene depth sampling view");
        texture = std::move(next);
        writeView = std::move(write);
        readOnlyView = std::move(read);
        srv = std::move(view);
        owner = device;
        width = w;
        height = h;
    }
};
// A particle scene temporarily owns its depth targets. Restore the caller's targets,
// viewport and t0/t1 even when grid setup, upload or sprite rendering throws.
inline void ValidateSampledOutput(ID3D11DeviceContext *context, ID3D11ShaderResourceView *srv)
{
    ComPtr<ID3D11Resource> sampled;
    srv->GetResource(&sampled);
    ID3D11RenderTargetView *raw[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ComPtr<ID3D11DepthStencilView> dsv;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, raw, &dsv);
    for (auto *item : raw)
    {
        ComPtr<ID3D11RenderTargetView> target;
        target.Attach(item);
        if (target)
        {
            ComPtr<ID3D11Resource> resource;
            target->GetResource(&resource);
            if (resource.Get() == sampled.Get())
                throw std::runtime_error("Particle sampled texture aliases an active render target");
        }
    }
    if (dsv)
    {
        ComPtr<ID3D11Resource> resource;
        dsv->GetResource(&resource);
        if (resource.Get() == sampled.Get())
            throw std::runtime_error("Particle image texture aliases the active depth target");
    }
}
class DepthTargetScope
{
    ID3D11DeviceContext *context;
    ComPtr<ID3D11RenderTargetView> targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11ShaderResourceView> textures[4];
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;

  public:
    explicit DepthTargetScope(ID3D11DeviceContext *value) : context(value)
    {
        ID3D11RenderTargetView *raw[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, raw, &depth);
        for (size_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            targets[i].Attach(raw[i]);
        ID3D11ShaderResourceView *srvs[4]{};
        context->PSGetShaderResources(0, 4, srvs);
        for (size_t i = 0; i < 4; ++i)
            textures[i].Attach(srvs[i]);
        context->RSGetViewports(&viewportCount, viewports);
    }
    ~DepthTargetScope()
    {
        ID3D11ShaderResourceView *empty[4]{};
        context->PSSetShaderResources(0, 4, empty);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11RenderTargetView *raw[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        for (size_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            raw[i] = targets[i].Get();
        context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, raw, depth.Get());
        context->RSSetViewports(viewportCount, viewports);
        ID3D11ShaderResourceView *srvs[] = {textures[0].Get(), textures[1].Get(), textures[2].Get(), textures[3].Get()};
        context->PSSetShaderResources(0, 4, srvs);
    }
    DepthTargetScope(const DepthTargetScope &) = delete;
    DepthTargetScope &operator=(const DepthTargetScope &) = delete;
};
inline constexpr const char *Shader = R"HLSL(
cbuffer Preview : register(b0) { row_major float4x4 viewProjection;float4 renderFlags;float4 materialParams;
float4 depthParams;float4 trailParams;float4 familyParams;float4 uvParamsX;float4 uvParamsY; };
struct Input {float3 position:POSITION;float2 uv:TEXCOORD;float4 rgba:COLOR;float3 frames:TEXCOORD1;};
struct Pixel {float4 position:SV_POSITION;float2 uv:TEXCOORD;float4 rgba:COLOR;float viewDepth:TEXCOORD1;
float3 frames:TEXCOORD2;};
Pixel vs_main(Input input){Pixel output;output.position=mul(float4(input.position,1),viewProjection);
output.viewDepth=output.position.w;output.uv=input.uv;output.rgba=input.rgba;output.frames=input.frames;return output;}
struct ClipInput {float4 position:POSITION;float2 uv:TEXCOORD;float4 rgba:COLOR;float3 frames:TEXCOORD1;};
Pixel vs_clip(ClipInput input){Pixel output;output.position=input.position;output.viewDepth=input.position.w;
output.uv=input.uv;output.rgba=input.rgba;output.frames=input.frames;return output;}
Texture2D rgbaTexture:register(t0);SamplerState rgbaSampler:register(s0);
Texture2D<float> sceneDepth:register(t1);
Texture2DArray frameTexture:register(t2);
Texture2D colorRampTexture:register(t3);
float4 ps_main(Pixel input):SV_Target{
 float4 texel;float2 uv=input.uv;
 if(uvParamsX.w>0.5)uv=float2(dot(input.uv,uvParamsX.xy)+uvParamsX.z,dot(input.uv,uvParamsY.xy)+uvParamsY.z);
 [branch] if(renderFlags.z>0.5)texel=lerp(frameTexture.Sample(rgbaSampler,float3(uv,input.frames.x)),
   frameTexture.Sample(rgbaSampler,float3(uv,input.frames.y)),input.frames.z);
 else texel=rgbaTexture.Sample(rgbaSampler,uv);
 // Every game sprite and trail shader reads a texture of 1 channel as both its brightness and its alpha.
 if(renderFlags.w>2.5)texel=float4(colorRampTexture.Sample(rgbaSampler,texel.rg).rgb,renderFlags.w>3.5?texel.a:texel.r);
 else if(renderFlags.w>1.5)texel=texel.rrrr;
 else [branch] if(renderFlags.w>0.5){float density=texel.r;
 texel=float4(colorRampTexture.Sample(rgbaSampler,float2(density,density)).rgb,density);}
 float fade=1;
 if(renderFlags.y>0.5 && (materialParams.z>0 || trailParams.x>1.5 || depthParams.z>0.5)){
  if((trailParams.x>1.5||depthParams.z>0.5) && materialParams.z==0)fade=0;
  else{
  float sampled=sceneDepth.Load(int3(int2(input.position.xy),0));
  // Empty reverse-Z depth is explicitly no occlusion, including finite-far projections.
  if(sampled>0 && sampled<=1){
   float sceneZ=depthParams.y/(sampled-depthParams.x);
   fade=saturate(abs(sceneZ-input.viewDepth)*materialParams.z);
  }
  }
 }
 float alpha=saturate(texel.a*input.rgba.a*fade);
 if((trailParams.x>0.5 && trailParams.z>0.5)||familyParams.y>0.5){
  float width=clamp(1-(trailParams.x>0.5?trailParams.y:familyParams.z),.00001,1);
  float lo=texel.a-width,hi=texel.a+width;
  float q=saturate(((1-input.rgba.a*fade)-lo)/(hi-lo));
  alpha=(1-(q*q)*(3-2*q))*min(texel.a*10,1);
 }
 clip(alpha-materialParams.y);
 float authoredAlpha=alpha;
 if(trailParams.x>0.5||familyParams.w>0.5)alpha*=1+trailParams.w;
 float3 rgb=max(texel.rgb*input.rgba.rgb*materialParams.x,0);
 if(renderFlags.x<0.5)rgb=pow(saturate(rgb),1.0/2.2);
 float3 premultiplied=rgb*alpha;
 return float4(premultiplied,(trailParams.x>0.5||familyParams.w>0.5)?(familyParams.x>0.5?max(premultiplied.r,max(
   premultiplied.g,premultiplied.b)):authoredAlpha):alpha);
}
)HLSL";
struct Constants
{
    DirectX::XMFLOAT4X4 viewProjection;
    float flags[4], material[4], depth[4], trail[4], family[4], uvX[4], uvY[4];
};
static_assert(sizeof(Constants) == 176);
template <class T> struct ShaderState
{
    ComPtr<T> shader;
    ID3D11ClassInstance *classes[256]{};
    UINT count = 256;
    ~ShaderState()
    {
        for (UINT i = 0; i < count && i < 256; ++i)
            if (classes[i])
                classes[i]->Release();
    }
};
// Scope changes only graphics draw state. The caller owns targets/viewports/postprocessing.
class DrawScope
{
    ID3D11DeviceContext *context;
    ShaderState<ID3D11VertexShader> vs;
    ShaderState<ID3D11PixelShader> ps;
    ShaderState<ID3D11GeometryShader> gs;
    ShaderState<ID3D11HullShader> hs;
    ShaderState<ID3D11DomainShader> ds;
    ComPtr<ID3D11InputLayout> layout, clipLayout;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    ComPtr<ID3D11Buffer> vb, ib;
    ComPtr<ID3D11Buffer> savedVS[4], savedPS[3];
    UINT stride = 0, vbOffset = 0, ibOffset = 0;
    DXGI_FORMAT ibFormat{};
    ComPtr<ID3D11ShaderResourceView> savedViews[7];
    ComPtr<ID3D11SamplerState> savedSamplers[3];
    ComPtr<ID3D11BlendState> blend;
    float factors[4]{};
    UINT mask = 0;
    ComPtr<ID3D11DepthStencilState> depth;
    UINT stencil = 0;
    ComPtr<ID3D11RasterizerState> raster;

  public:
    explicit DrawScope(ID3D11DeviceContext *value) : context(value)
    {
        context->VSGetShader(vs.shader.GetAddressOf(), vs.classes, &vs.count);
        context->PSGetShader(ps.shader.GetAddressOf(), ps.classes, &ps.count);
        context->GSGetShader(gs.shader.GetAddressOf(), gs.classes, &gs.count);
        context->HSGetShader(hs.shader.GetAddressOf(), hs.classes, &hs.count);
        context->DSGetShader(ds.shader.GetAddressOf(), ds.classes, &ds.count);
        context->IAGetInputLayout(&layout);
        context->IAGetPrimitiveTopology(&topology);
        context->IAGetVertexBuffers(0, 1, &vb, &stride, &vbOffset);
        context->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
        ID3D11Buffer *v[4]{}, *p[3]{};
        context->VSGetConstantBuffers(0, 4, v);
        context->PSGetConstantBuffers(0, 3, p);
        for (size_t i = 0; i < 4; ++i)
            savedVS[i].Attach(v[i]);
        for (size_t i = 0; i < 3; ++i)
            savedPS[i].Attach(p[i]);
        ID3D11ShaderResourceView *views[7]{};
        context->PSGetShaderResources(0, 7, views);
        for (size_t i = 0; i < 7; ++i)
            savedViews[i].Attach(views[i]);
        ID3D11SamplerState *samplers[3]{};
        context->PSGetSamplers(0, 3, samplers);
        for (size_t i = 0; i < 3; ++i)
            savedSamplers[i].Attach(samplers[i]);
        context->OMGetBlendState(&blend, factors, &mask);
        context->OMGetDepthStencilState(&depth, &stencil);
        context->RSGetState(&raster);
    }
    ~DrawScope()
    {
        context->VSSetShader(vs.shader.Get(), vs.classes, vs.count);
        context->PSSetShader(ps.shader.Get(), ps.classes, ps.count);
        context->GSSetShader(gs.shader.Get(), gs.classes, gs.count);
        context->HSSetShader(hs.shader.Get(), hs.classes, hs.count);
        context->DSSetShader(ds.shader.Get(), ds.classes, ds.count);
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(topology);
        auto vertex = vb.Get();
        context->IASetVertexBuffers(0, 1, &vertex, &stride, &vbOffset);
        context->IASetIndexBuffer(ib.Get(), ibFormat, ibOffset);
        ID3D11Buffer *v[4]{}, *p[3]{};
        for (size_t i = 0; i < 4; ++i)
            v[i] = savedVS[i].Get();
        for (size_t i = 0; i < 3; ++i)
            p[i] = savedPS[i].Get();
        ID3D11ShaderResourceView *views[7]{};
        for (size_t i = 0; i < 7; ++i)
            views[i] = savedViews[i].Get();
        ID3D11SamplerState *samplers[3]{};
        for (size_t i = 0; i < 3; ++i)
            samplers[i] = savedSamplers[i].Get();
        context->VSSetConstantBuffers(0, 4, v);
        context->PSSetConstantBuffers(0, 3, p);
        context->PSSetShaderResources(0, 7, views);
        context->PSSetSamplers(0, 3, samplers);
        context->OMSetBlendState(blend.Get(), factors, mask);
        context->OMSetDepthStencilState(depth.Get(), stencil);
        context->RSSetState(raster.Get());
    }
    DrawScope(const DrawScope &) = delete;
    DrawScope &operator=(const DrawScope &) = delete;
};
class Renderer
{
    ComPtr<ID3D11Device> owner;
    ComPtr<ID3D11VertexShader> vertex, clipVertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11InputLayout> layout, clipLayout;
    ComPtr<ID3D11Buffer> constants, vb, clipVb, ib, refractionCamera, refractionModel;
    EfctRefraction::SceneColor opaqueScene;
    size_t vertexCapacity = 0, clipVertexCapacity = 0, indexCapacity = 0;
    ComPtr<ID3D11SamplerState> sampler, refractionClamp, refractionWrap, repeatSampler;
    ComPtr<ID3D11BlendState> overBlend, addBlend, trailBlend, trailOverBlend, refractionBlend;
    ComPtr<ID3D11DepthStencilState> depth, noDepth;
    ComPtr<ID3D11RasterizerState> raster;
    std::unique_ptr<EfctPixelVisibilityContext::Context> visibility;
    uint64_t visibilityEpoch = 0;
    std::array<float, 4> visibilityViewport{};
    std::map<uint64_t, double> visibilityClocks;
    static ComPtr<ID3DBlob> Compile(const char *entry, const char *profile)
    {
        ComPtr<ID3DBlob> code, errors;
        auto result = rsr::compile_shader_cached(Shader, strlen(Shader), "RSX explicit sprite preview", nullptr,
                                                 nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code,
                                                 &errors);
        if (FAILED(result))
            throw std::runtime_error(
                errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize())
                       : "Sprite shader compilation failed");
        return code;
    }
    void EnsureBuffer(ID3D11Device *device, ComPtr<ID3D11Buffer> &buffer, size_t &capacity, size_t needed,
                      size_t stride, UINT bind)
    {
        if (needed <= capacity && buffer)
            return;
        // Geometric growth bounded only by the D3D11 ByteWidth range (UINT).
        const size_t limit = (std::numeric_limits<UINT>::max)() / stride;
        if (needed > limit)
            throw std::runtime_error("Sprite buffer size overflow");
        size_t count = std::max<size_t>(256, capacity);
        while (count < needed)
            count = count > limit / 2 ? limit : count * 2;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(count * stride);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = bind;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> next;
        Hr(device->CreateBuffer(&desc, nullptr, &next), "Cannot create sprite GPU buffer");
        buffer = std::move(next);
        capacity = count;
    }
    static void ValidateDepth(ID3D11Device *device, ID3D11DeviceContext *context, const DepthInput &input)
    {
        if (!input.srv || !std::isfinite(input.projection33) || input.projection33 > 0 ||
            !std::isfinite(input.projection43) || input.projection43 <= 0)
            throw std::runtime_error("Invalid perspective reverse-Z sprite depth input");
        ComPtr<ID3D11Device> inputDevice;
        input.srv->GetDevice(&inputDevice);
        if (inputDevice.Get() != device)
            throw std::runtime_error("Sprite depth texture belongs to another device");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        input.srv->GetDesc(&view);
        if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || view.Format != DXGI_FORMAT_R32_FLOAT ||
            view.Texture2D.MostDetailedMip != 0 || view.Texture2D.MipLevels != 1)
            throw std::runtime_error("Sprite depth requires a single R32_FLOAT Texture2D mip");
        ComPtr<ID3D11Resource> resource;
        input.srv->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        Hr(resource.As(&texture), "Sprite depth is not a Texture2D");
        D3D11_TEXTURE2D_DESC td{};
        texture->GetDesc(&td);
        if (td.SampleDesc.Count != 1 || td.ArraySize != 1 || td.MipLevels != 1)
            throw std::runtime_error("Unsupported sprite depth texture layout");
        UINT viewportCount = 1;
        D3D11_VIEWPORT viewport{};
        context->RSGetViewports(&viewportCount, &viewport);
        if (viewportCount != 1 || !std::isfinite(viewport.TopLeftX) || !std::isfinite(viewport.TopLeftY) ||
            !std::isfinite(viewport.Width) || !std::isfinite(viewport.Height) || viewport.TopLeftX < 0 ||
            viewport.TopLeftY < 0 || viewport.Width <= 0 || viewport.Height <= 0 ||
            double(viewport.TopLeftX) + viewport.Width > td.Width ||
            double(viewport.TopLeftY) + viewport.Height > td.Height)
            throw std::runtime_error("Sprite depth does not cover the active viewport");
        ID3D11RenderTargetView *rawTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        ComPtr<ID3D11DepthStencilView> depthView;
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rawTargets, &depthView);
        ComPtr<ID3D11RenderTargetView> targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
        for (size_t i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            targets[i].Attach(rawTargets[i]);
        for (const auto &target : targets)
            if (target)
            {
                ComPtr<ID3D11Resource> bound;
                target->GetResource(&bound);
                if (bound.Get() == resource.Get())
                    throw std::runtime_error("Sprite depth aliases an active render target");
            }
        if (depthView)
        {
            ComPtr<ID3D11Resource> bound;
            depthView->GetResource(&bound);
            if (bound.Get() == resource.Get())
            {
                D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
                depthView->GetDesc(&dd);
                if ((dd.Flags & D3D11_DSV_READ_ONLY_DEPTH) == 0)
                    throw std::runtime_error("Sampled particle depth requires a read-only depth view");
            }
        }
    }

  public:
    // Compiles what the first Draw() needs into the shader cache, for a worker.
    static void PrepareShaders()
    {
        Compile("vs_main", "vs_5_0");
        Compile("ps_main", "ps_5_0");
        Compile("vs_clip", "vs_5_0");
    }
    void Reset()
    {
        visibility.reset();
        visibilityClocks.clear();
        visibilityEpoch = 0;
        owner.Reset();
        vertex.Reset();
        clipVertex.Reset();
        pixel.Reset();
        layout.Reset();
        clipLayout.Reset();
        constants.Reset();
        refractionCamera.Reset();
        refractionModel.Reset();
        opaqueScene.Reset();
        vb.Reset();
        clipVb.Reset();
        ib.Reset();
        sampler.Reset();
        refractionClamp.Reset();
        refractionWrap.Reset();
        refractionBlend.Reset();
        overBlend.Reset();
        addBlend.Reset();
        trailBlend.Reset();
        trailOverBlend.Reset();
        depth.Reset();
        noDepth.Reset();
        raster.Reset();
        vertexCapacity = clipVertexCapacity = indexCapacity = 0;
    }
    void Ensure(ID3D11Device *device)
    {
        if (owner.Get() == device && vertex && pixel)
            return;
        Reset();
        if (!device)
            throw std::runtime_error("No sprite preview device");
        try
        {
            auto vs = Compile("vs_main", "vs_5_0"), ps = Compile("ps_main", "ps_5_0");
            Hr(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex),
               "Cannot create sprite vertex shader");
            Hr(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel),
               "Cannot create sprite pixel shader");
            const D3D11_INPUT_ELEMENT_DESC elements[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            Hr(device->CreateInputLayout(elements, static_cast<UINT>(std::size(elements)), vs->GetBufferPointer(),
                                         vs->GetBufferSize(), &layout),
               "Cannot create sprite vertex layout");
            auto clipVs = Compile("vs_clip", "vs_5_0");
            Hr(device->CreateVertexShader(clipVs->GetBufferPointer(), clipVs->GetBufferSize(), nullptr, &clipVertex),
               "Cannot create modern sprite clip vertex shader");
            const D3D11_INPUT_ELEMENT_DESC clipElements[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            static_assert(sizeof(EfctSpriteModern::ClipVertex) == 52);
            Hr(device->CreateInputLayout(clipElements, static_cast<UINT>(std::size(clipElements)),
                                         clipVs->GetBufferPointer(), clipVs->GetBufferSize(), &clipLayout),
               "Cannot create modern sprite clip vertex layout");
            D3D11_BUFFER_DESC cb{};
            cb.ByteWidth = sizeof(Constants);
            cb.Usage = D3D11_USAGE_DYNAMIC;
            cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            Hr(device->CreateBuffer(&cb, nullptr, &constants), "Cannot create sprite constants");
            D3D11_BUFFER_DESC nativeCb{};
            nativeCb.ByteWidth = 47 * 16;
            nativeCb.Usage = D3D11_USAGE_DYNAMIC;
            nativeCb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            nativeCb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            Hr(device->CreateBuffer(&nativeCb, nullptr, &refractionCamera),
               "Cannot create refraction camera constants");
            const float identity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            nativeCb.ByteWidth = 48;
            nativeCb.Usage = D3D11_USAGE_IMMUTABLE;
            nativeCb.CPUAccessFlags = 0;
            D3D11_SUBRESOURCE_DATA model{identity, 0, 0};
            Hr(device->CreateBuffer(&nativeCb, &model, &refractionModel),
               "Cannot create native refraction identity model");
            D3D11_SAMPLER_DESC sd{};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxAnisotropy = 1;
            sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            Hr(device->CreateSamplerState(&sd, &sampler), "Cannot create sprite sampler");
            // Particle materials name native sampler 29, which repeats: a texture that is mirrored, turned or moved
            // leaves 0 to 1.
            sd.AddressU = sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
            Hr(device->CreateSamplerState(&sd, &repeatSampler), "Cannot create repeating sprite sampler");
            sd.AddressU = sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            // Exact native selector policy: standalone viewer cap0/filter enabled.
            sd.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            sd.MaxAnisotropy = 0;
            Hr(device->CreateSamplerState(&sd, &refractionClamp), "Cannot create native refraction sampler2");
            sd.AddressU = sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
            Hr(device->CreateSamplerState(&sd, &refractionWrap), "Cannot create native refraction sampler29");
            D3D11_BLEND_DESC bd{};
            auto &target = bd.RenderTarget[0];
            target.BlendEnable = TRUE;
            target.SrcBlend = D3D11_BLEND_ONE;
            target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            target.BlendOp = D3D11_BLEND_OP_ADD;
            target.SrcBlendAlpha = D3D11_BLEND_ONE;
            target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            Hr(device->CreateBlendState(&bd, &overBlend), "Cannot create sprite alpha blend");
            target.DestBlend = target.DestBlendAlpha = D3D11_BLEND_ONE;
            Hr(device->CreateBlendState(&bd, &addBlend), "Cannot create sprite additive blend");
            target.SrcBlendAlpha = D3D11_BLEND_INV_DEST_ALPHA;
            Hr(device->CreateBlendState(&bd, &trailBlend), "Cannot create native trail additive/alpha blend");
            target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            Hr(device->CreateBlendState(&bd, &trailOverBlend), "Cannot create native trail over/alpha blend");
            target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            Hr(device->CreateBlendState(&bd, &refractionBlend), "Cannot create native straight-alpha refraction blend");
            D3D11_DEPTH_STENCIL_DESC dd{};
            dd.DepthEnable = TRUE;
            dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
            Hr(device->CreateDepthStencilState(&dd, &depth), "Cannot create reverse-Z sprite depth state");
            dd.DepthEnable = FALSE;
            Hr(device->CreateDepthStencilState(&dd, &noDepth), "Cannot create validated depth-free sprite state");
            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode = D3D11_FILL_SOLID;
            rd.CullMode = D3D11_CULL_NONE;
            rd.DepthClipEnable = TRUE;
            Hr(device->CreateRasterizerState(&rd, &raster), "Cannot create sprite rasterizer");
            owner = device;
        }
        catch (...)
        {
            Reset();
            throw;
        }
    }
    // Caller supplies the current target/viewport, cleared reverse-Z depth0, row-vector
    // view*projection matrix and explicitly chosen HDR mode. No camera/targets are changed.
    // For a single picture: glows that fade in while nothing hides them are drawn fully faded in, without a query.
    bool assumeVisible = false;
    void Draw(ID3D11Device *device, ID3D11DeviceContext *context, const Snapshot &snapshot, const Basis &camera,
              const DirectX::XMFLOAT4X4 &viewProjection, bool hdr, const DepthInput *depthInput = nullptr,
              const EfctPreviewGeometry::Vec3 *cameraEye = nullptr,
              const DirectX::XMFLOAT4X4 *alternateViewProjection = nullptr,
              const EfctPreviewGeometry::Vec3 *cameraForward = nullptr, float frameSeconds = 0)
    {
        if (!device || !context)
            throw std::runtime_error("No sprite preview device/context");
        ComPtr<ID3D11Device> contextDevice;
        context->GetDevice(&contextDevice);
        if (contextDevice.Get() != device)
            throw std::runtime_error("Sprite device/context mismatch");
        for (const auto &row : viewProjection.m)
            for (float value : row)
                if (!std::isfinite(value))
                    throw std::runtime_error("Invalid sprite projection");
        if (alternateViewProjection)
            for (const auto &row : alternateViewProjection->m)
                for (float value : row)
                    if (!std::isfinite(value))
                        throw std::runtime_error("Invalid alternate sprite projection");
        if (depthInput)
            ValidateDepth(device, context, *depthInput);
        D3D11_VIEWPORT syntheticViewport{};
        UINT viewportCount = 1;
        context->RSGetViewports(&viewportCount, &syntheticViewport);
        const bool needsSynthetic =
            std::any_of(snapshot.batches.begin(), snapshot.batches.end(), [](const auto &b) { return b.synthetic2D; });
        DirectX::XMFLOAT4X4 syntheticProjection{};
        if (needsSynthetic)
        {
            if (viewportCount != 1)
                throw std::runtime_error("Synthetic2D requires one explicit viewport");
            syntheticProjection = EfctSynthetic2D::Projection(syntheticViewport.Width, syntheticViewport.Height);
        }
        const EfctPreviewGeometry::Vec3 syntheticEye{0, 0, 0};
        const Basis syntheticBasis{{1, 0, 0}, {0, 0, 1}};
        const bool needsQuery = std::any_of(snapshot.batches.begin(), snapshot.batches.end(), [](const auto &batch) {
            return batch.commonView && EfctSpriteCommonView::NeedsQuery(*batch.commonView);
        });
        std::vector<std::optional<float>> queryResults(snapshot.batches.size());
        if (needsQuery && assumeVisible)
            std::fill(queryResults.begin(), queryResults.end(), 1.f);
        else if (needsQuery)
        {
            if (!depthInput || !cameraEye || viewportCount != 1 || !std::isfinite(frameSeconds) || frameSeconds < 0 ||
                !snapshot.visibilityEpoch)
                throw std::runtime_error("Scene visibility requires actual depth/camera/frame identity");
            const std::array<float, 4> viewport{syntheticViewport.TopLeftX, syntheticViewport.TopLeftY,
                                                syntheticViewport.Width, syntheticViewport.Height};
            Ensure(device);
            if (!visibility || visibilityEpoch != snapshot.visibilityEpoch || visibilityViewport != viewport)
            {
                visibility = std::make_unique<EfctPixelVisibilityContext::Context>(device, context);
                visibilityClocks.clear();
                visibilityEpoch = snapshot.visibilityEpoch;
                visibilityViewport = viewport;
            }
            try
            {
                visibility->BeginCpuFrame(frameSeconds);
                visibility->BeginRenderFrame();
                // Native query points are SourceXYZ; snapshot geometry uses PreviewXZY.
                constexpr size_t sourceToPreview[]{0, 2, 1, 3};
                EfctPixelVisibilityProjection::Matrix ordinary{}, alternate{};
                for (size_t row = 0; row < 4; ++row)
                    for (size_t col = 0; col < 4; ++col)
                    {
                        ordinary[row * 4 + col] = viewProjection.m[sourceToPreview[col]][row];
                        alternate[row * 4 + col] = alternateViewProjection
                                                       ? alternateViewProjection->m[sourceToPreview[col]][row]
                                                       : ordinary[row * 4 + col];
                    }
                const float scaleX = std::sqrt(ordinary[0] * ordinary[0] + ordinary[1] * ordinary[1] +
                                               ordinary[2] * ordinary[2]) *
                                     viewport[2],
                            scaleY = std::sqrt(ordinary[4] * ordinary[4] + ordinary[5] * ordinary[5] +
                                               ordinary[6] * ordinary[6]) *
                                     viewport[3];
                EfctPixelVisibilityProjection::View queryView{
                    &ordinary, &alternate, scaleX, scaleY, .70710677f / viewport[2], .70710677f / viewport[3]};
                for (size_t index = 0; index < snapshot.batches.size(); ++index)
                {
                    const auto &batch = snapshot.batches[index];
                    if (!batch.commonView || !EfctSpriteCommonView::NeedsQuery(*batch.commonView) ||
                        batch.suppressDraw || batch.sprites.empty() && batch.trails.empty())
                        continue;
                    if (batch.synthetic2D || !std::isfinite(batch.visibilityClock) || batch.visibilityClock < 0)
                        throw std::runtime_error("Unsupported visibility collection camera/clock");
                    const uint64_t key =
                        batch.visibilityCollectionKey ? batch.visibilityCollectionKey : uint64_t(index) + 1;
                    auto old = visibilityClocks.find(key);
                    if (old != visibilityClocks.end() && batch.visibilityClock < old->second)
                        visibility->RestartCollection(key);
                    visibilityClocks[key] = batch.visibilityClock;
                    const auto &config = *batch.commonView;
                    EfctPixelVisibilityPool::Parameters parameters;
                    parameters.radius = config.queryPixels ? config.queryRadius / 200.f : config.queryRadius;
                    parameters.aspect = 1;
                    parameters.fadeSeconds = .0625f;
                    parameters.pixelUnits = config.queryPixels;
                    parameters.alternateProjection = batch.alternateView;
                    parameters.direct = true;
                    queryResults[index] =
                        visibility->Request(key, 1, {batch.origin[0], batch.origin[2], batch.origin[1]}, parameters, config.queryThreshold, config.queryReset);
                }
                {
                    DrawScope restoreDraw(context);
                    DepthTargetScope restore(context);
                    if (!visibility->SubmitView(1, queryView, viewport, depthInput->srv))
                        throw std::runtime_error("Visibility staging capacity did not retire");
                }
                visibility->EndRenderFrame();
            }
            catch (...)
            {
                visibility.reset();
                visibilityClocks.clear();
                throw;
            }
        }
        else if (visibility)
        {
            visibility.reset();
            visibilityClocks.clear();
        }
        struct Range
        {
            UINT firstIndex, indexCount;
            INT firstVertex;
            const SnapshotBatch *batch;
        };
        std::vector<Vertex> vertices;
        std::vector<EfctSpriteModern::ClipVertex> clipVertices;
        std::vector<uint32_t> indices;
        std::vector<Range> ranges;
        std::vector<SnapshotBatch> cameraBatches;
        cameraBatches.reserve(snapshot.batches.size());
        // Validate/build ALL geometry before any GPU state mutation or draw submission.
        for (size_t batchIndex = 0; batchIndex < snapshot.batches.size(); ++batchIndex)
        {
            const auto &storedBatch = snapshot.batches[batchIndex];
            if (storedBatch.suppressDraw)
                continue;
            const SnapshotBatch *activeBatch = &storedBatch;
            if (storedBatch.commonView && (!storedBatch.sprites.empty() || !storedBatch.trails.empty()))
            {
                if (!cameraEye)
                    throw std::runtime_error("Authored particle visibility requires camera position");
                const auto &base = storedBatch.origin;
                const EfctPreviewGeometry::Vec3 relativeEye{(*cameraEye)[0] - base[0], (*cameraEye)[1] - base[1],
                                                            (*cameraEye)[2] - base[2]};
                const auto outputs =
                    EfctSpriteCommonView::NeedsQuery(*storedBatch.commonView)
                        ? EfctSpriteCommonView::Evaluate(*storedBatch.commonView, relativeEye,
                                                         queryResults[batchIndex].value())
                        : EfctSpriteCommonView::Evaluate(*storedBatch.commonView,
                                                         storedBatch.synthetic2D ? syntheticEye : relativeEye);
                cameraBatches.push_back(storedBatch);
                auto &adjusted = cameraBatches.back();
                for (auto &sprite : adjusted.sprites)
                {
                    if (outputs.size != 1)
                    {
                        sprite.halfWidth *= outputs.size;
                        sprite.halfHeight *= outputs.size;
                        sprite.minimumCameraDistance *= outputs.size;
                    }
                    if (outputs.opacity != 1)
                    {
                        sprite.rgba[3] *= outputs.opacity;
                        if (sprite.insideBoundsAlpha)
                            *sprite.insideBoundsAlpha *= outputs.opacity;
                    }
                }
                for (auto &particle : adjusted.trails)
                {
                    if (outputs.size != 1)
                        particle.fullWidth *= outputs.size;
                    if (outputs.opacity != 1)
                    {
                        particle.rgba[3] *= outputs.opacity;
                        if (particle.insideBoundsAlpha)
                            *particle.insideBoundsAlpha *= outputs.opacity;
                    }
                }
                activeBatch = &adjusted;
            }
            const auto &batch = *activeBatch;
            if (batch.family != Family::Sprite && batch.family != Family::Trail)
                throw std::runtime_error("Unknown particle renderer family");
            const bool trail = batch.family == Family::Trail;
            if (batch.uvAffine)
                for (float value : *batch.uvAffine)
                    if (!std::isfinite(value))
                        throw std::runtime_error("Nonfinite material UV transform");
            if (batch.refraction &&
                (!batch.refraction->vertex || !batch.refraction->pixel || !batch.refraction->layout ||
                 !batch.refraction->material || !batch.refraction->normal || !batch.refraction->opacity))
                throw std::runtime_error("Native refraction resource packet is incomplete");
            if (batch.refraction && (trail || batch.modernSprite))
                throw std::runtime_error("Refraction requires the verified legacy sprite geometry route");
            if (batch.modernSprite && (trail || !batch.spriteNativePixelProgram))
                throw std::runtime_error("Modern sprite geometry requires its verified complete native pixel program");
            if (batch.spriteNativeErosion && !batch.spriteNativePixelProgram)
                throw std::runtime_error("Sprite erosion requires its independent native pixel program proof");
            if (trail && (!std::isfinite(batch.trailErosionHardness) || batch.trailErosionHardness < 0 ||
                          batch.trailErosionHardness > 1 || !std::isfinite(batch.trailAdditiveBlendWeight) ||
                          batch.trailAdditiveBlendWeight < 0 || batch.trailAdditiveBlendWeight > 1000000))
                throw std::runtime_error("Invalid native trail material parameters");
            if (trail && batch.blend != Blend::PremultipliedAdd && batch.blend != Blend::PremultipliedOver)
                throw std::runtime_error("Native trail material requires its verified over/add blend equation");
            if ((trail && !batch.sprites.empty()) || (!trail && !batch.trails.empty()))
                throw std::runtime_error("Particle batch mixes renderer families");
            const size_t particleCount = trail ? batch.trails.size() : batch.sprites.size();
            if (batch.alternateView && (!alternateViewProjection || batch.depthEnabled || batch.depthFeatherScale != 0))
                throw std::runtime_error(
                    "Alternate sprite pass requires a supplied projection and a validated depth-free material");
            if (batch.synthetic2D &&
                (trail || batch.alternateView || batch.depthEnabled || batch.spriteDepthFeatherUsed ||
                 batch.refraction || batch.nativeSortedAlpha2 || batch.sortBackToFront))
                throw std::runtime_error("Unverified synthetic2D particle resource or ordering path");
            const auto &batchProjection = batch.synthetic2D     ? syntheticProjection
                                          : batch.alternateView ? *alternateViewProjection
                                                                : viewProjection;
            if (!std::isfinite(batch.overbrightFactor) || batch.overbrightFactor < 0 ||
                !std::isfinite(batch.alphaTestRef) || batch.alphaTestRef < 0 ||
                !std::isfinite(batch.depthFeatherScale) || batch.depthFeatherScale < 0)
                throw std::runtime_error("Invalid sprite material appearance parameters");
            if (batch.depthFeatherScale > 0 && !depthInput && particleCount)
                throw std::runtime_error("Depth-feathered sprites require scene depth input");
            if (trail && batch.trailDepthFeatherUsed && !depthInput && particleCount)
                throw std::runtime_error("Native depth-feathered trails require scene depth even at zero scale");
            for (const auto &sprite : batch.sprites)
                for (size_t channel = 0; channel < 3; ++channel)
                    if (double(sprite.rgba[channel]) * double(batch.overbrightFactor) >
                        (std::numeric_limits<float>::max)())
                        throw std::runtime_error("Sprite tint and overbright product exceeds float range");
            for (const auto &particle : batch.trails)
                for (size_t channel = 0; channel < 3; ++channel)
                    if (double(particle.rgba[channel]) * std::abs(double(particle.colorScale23)) *
                            double(batch.overbrightFactor) >
                        (std::numeric_limits<float>::max)())
                        throw std::runtime_error("Trail tint and overbright product exceeds float range");
            if (!particleCount)
                continue;
            if (!batch.rgbaTexture)
                throw std::runtime_error("Sprite RGBA texture is unavailable");
            D3D11_SHADER_RESOURCE_VIEW_DESC textureDesc{};
            batch.rgbaTexture->GetDesc(&textureDesc);
            if (textureDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D &&
                textureDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
                throw std::runtime_error("Local sprite shader requires a Texture2D or Texture2DArray RGBA view");
            const UINT slices = textureDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                                    ? textureDesc.Texture2DArray.ArraySize
                                    : 1;
            if (!slices)
                throw std::runtime_error("Particle texture has no slices");
            for (const auto &sprite : batch.sprites)
                for (size_t i = 0; i < 2; ++i)
                    if (sprite.frames[i] >= slices)
                        throw std::runtime_error("Particle frame slice exceeds texture array");
            for (const auto &particle : batch.trails)
                for (size_t i = 0; i < 2; ++i)
                    if (particle.frames[i] >= slices)
                        throw std::runtime_error("Trail frame slice exceeds texture array");
            if (batch.blend != Blend::PremultipliedOver && batch.blend != Blend::PremultipliedAdd)
                throw std::runtime_error("Unsupported local sprite blend equation");
            if (batch.colorRamp)
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC rampView{};
                batch.colorRamp->GetDesc(&rampView);
                if (rampView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
                    throw std::runtime_error("Particle color ramp requires Texture2D");
                ComPtr<ID3D11Device> rampDevice;
                batch.colorRamp->GetDevice(&rampDevice);
                if (rampDevice.Get() != device)
                    throw std::runtime_error("Particle color ramp belongs to another device");
            }
            ComPtr<ID3D11Device> textureDevice;
            batch.rgbaTexture->GetDevice(&textureDevice);
            if (textureDevice.Get() != device)
                throw std::runtime_error("Sprite texture belongs to another device");
            ValidateSampledOutput(context, batch.rgbaTexture.Get());
            if (batch.colorRamp)
                ValidateSampledOutput(context, batch.colorRamp.Get());
            EfctPreviewGeometry::Batch geometry;
            if (trail)
            {
                if (!cameraEye)
                    throw std::runtime_error("Native trail geometry requires camera position");
                geometry = EfctTrailGeometry::Build(batch.trails, batch.trailConfig, *cameraEye,
                                                    batch.trailNativeSorted, batch.collectionBounds, cameraForward);
            }
            else
            {
                std::vector<Sprite> ordered;
                std::span<const Sprite> sprites = batch.sprites;
                if (batch.nativeSortedAlpha2)
                {
                    if (!cameraEye || !cameraForward)
                        throw std::runtime_error("Native sorted alpha requires camera position and forward vector");
                    ordered =
                        EfctSortedAlpha::Prepare(batch.sprites, batch.collectionBounds, *cameraEye, *cameraForward);
                    sprites = ordered;
                }
                else if (batch.sortBackToFront && batch.blend == Blend::PremultipliedOver)
                {
                    // Clip w is computed once per sprite, then a stable index sort keeps equal depths in order.
                    std::vector<std::pair<double, size_t>> keys(batch.sprites.size());
                    for (size_t i = 0; i < keys.size(); ++i)
                    {
                        const auto &p = batch.sprites[i].center;
                        const double w = double(p[0]) * batchProjection._14 + double(p[1]) * batchProjection._24 +
                                         double(p[2]) * batchProjection._34 + batchProjection._44;
                        if (!std::isfinite(w))
                            throw std::runtime_error("Invalid particle sort depth");
                        keys[i] = {w, i};
                    }
                    std::stable_sort(keys.begin(), keys.end(),
                                     [](const auto &a, const auto &b) { return a.first > b.first; });
                    ordered.reserve(keys.size());
                    for (const auto &key : keys)
                        ordered.push_back(batch.sprites[key.second]);
                    sprites = ordered;
                }
                if (batch.modernSprite)
                {
                    if (!cameraEye)
                        throw std::runtime_error("Modern sprite geometry requires camera position");
                    EfctSpriteModern::Matrix4 matrix{};
                    for (size_t row = 0; row < 4; ++row)
                        for (size_t col = 0; col < 4; ++col)
                            matrix[row][col] = batchProjection.m[row][col];
                    auto modern = EfctSpriteModern::Build(
                        sprites, matrix, batch.synthetic2D ? syntheticEye : *cameraEye, *batch.modernSprite);
                    ranges.push_back({static_cast<UINT>(indices.size()), static_cast<UINT>(modern.indices.size()),
                                      static_cast<INT>(clipVertices.size()), &batch});
                    clipVertices.insert(clipVertices.end(), modern.vertices.begin(), modern.vertices.end());
                    indices.insert(indices.end(), modern.indices.begin(), modern.indices.end());
                    continue;
                }
                geometry = EfctPreviewGeometry::Build(sprites, batch.synthetic2D ? syntheticBasis : camera,
                                                      batch.synthetic2D ? &syntheticEye : cameraEye);
            }
            if (batch.refraction)
            {
                ComPtr<ID3D11Device> resourceDevice;
                batch.refraction->normal->GetDevice(&resourceDevice);
                if (resourceDevice.Get() != device)
                    throw std::runtime_error("Native refraction resources belong to another device");
                ValidateSampledOutput(context, batch.refraction->normal.Get());
                ValidateSampledOutput(context, batch.refraction->opacity.Get());
                for (auto &v : geometry.vertices)
                    for (size_t lane = 0; lane < 4; ++lane)
                    {
                        const float encoded = lane < 3 ? std::sqrt(std::min(v.rgba[lane], 4.f)) * .5f : v.rgba[lane];
                        v.rgba[lane] = float(EfctSpriteModern::Quantize(encoded)) * .003921569f;
                    }
            }
            ranges.push_back({static_cast<UINT>(indices.size()), static_cast<UINT>(geometry.indices.size()),
                              static_cast<INT>(vertices.size()), &batch});
            vertices.insert(vertices.end(), geometry.vertices.begin(), geometry.vertices.end());
            indices.insert(indices.end(), geometry.indices.begin(), geometry.indices.end());
        }
        if (vertices.empty() && clipVertices.empty())
            return;
        Ensure(device);
        EnsureBuffer(device, vb, vertexCapacity, vertices.size(), sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER);
        EnsureBuffer(device, ib, indexCapacity, indices.size(), sizeof(uint32_t), D3D11_BIND_INDEX_BUFFER);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (!vertices.empty())
        {
            Hr(context->Map(vb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Cannot upload sprite vertices");
            memcpy(mapped.pData, vertices.data(), vertices.size() * sizeof(Vertex));
            context->Unmap(vb.Get(), 0);
        }
        if (!clipVertices.empty())
        {
            EnsureBuffer(device, clipVb, clipVertexCapacity, clipVertices.size(), sizeof(EfctSpriteModern::ClipVertex),
                         D3D11_BIND_VERTEX_BUFFER);
            Hr(context->Map(clipVb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped),
               "Cannot upload modern sprite clip vertices");
            memcpy(mapped.pData, clipVertices.data(), clipVertices.size() * sizeof(EfctSpriteModern::ClipVertex));
            context->Unmap(clipVb.Get(), 0);
        }
        Hr(context->Map(ib.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped), "Cannot upload sprite indices");
        memcpy(mapped.pData, indices.data(), indices.size() * sizeof(uint32_t));
        context->Unmap(ib.Get(), 0);
        const bool needsOpaque = std::any_of(ranges.begin(), ranges.end(),
                                             [](const auto &r) { return r.indexCount && bool(r.batch->refraction); });
        if (needsOpaque)
            opaqueScene.Capture(device, context);
        Constants data{};
        data.viewProjection = viewProjection;
        data.flags[0] = hdr ? 1.f : 0.f;
        data.flags[1] = depthInput ? 1.f : 0.f;
        if (depthInput)
        {
            data.depth[0] = depthInput->projection33;
            data.depth[1] = depthInput->projection43;
        }
        DrawScope state(context);
        const UINT stride = sizeof(Vertex), offset = 0;
        auto vertexBuffer = vb.Get();
        auto cb = constants.Get();
        auto textureSampler = sampler.Get();
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
        context->IASetIndexBuffer(ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        context->PSSetSamplers(0, 1, &textureSampler);
        context->OMSetDepthStencilState(depth.Get(), 0);
        context->RSSetState(raster.Get());
        ID3D11ShaderResourceView *sampledDepth = depthInput ? depthInput->srv : nullptr;
        context->PSSetShaderResources(1, 1, &sampledDepth);
        // Native world bucket precedes the alternate camera bucket; preserve DFS
        // collection order within each pass, without material regrouping.
        for (unsigned pass = 0; pass < 2; ++pass)
            for (const auto &range : ranges)
            {
                if (unsigned(range.batch->alternateView) != pass || !range.indexCount)
                    continue;
                if (range.batch->refraction)
                {
                    const auto &native = *range.batch->refraction;
                    const auto &matrix = range.batch->alternateView ? *alternateViewProjection : viewProjection;
                    std::array<float, 47 * 4> cameraData{};
                    for (size_t col = 0; col < 4; ++col)
                        for (size_t row = 0; row < 4; ++row)
                            cameraData[(1 + col) * 4 + row] = matrix.m[row][col];
                    cameraData[38 * 4] = float(opaqueScene.width);
                    cameraData[38 * 4 + 1] = float(opaqueScene.height);
                    cameraData[38 * 4 + 2] = 1.f / float(opaqueScene.width);
                    cameraData[38 * 4 + 3] = 1.f / float(opaqueScene.height);
                    cameraData[43 * 4] = cameraData[43 * 4 + 1] = 1.f;
                    Hr(context->Map(refractionCamera.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped),
                       "Cannot upload native refraction camera");
                    memcpy(mapped.pData, cameraData.data(), sizeof(cameraData));
                    context->Unmap(refractionCamera.Get(), 0);
                    const UINT nativeStride = sizeof(Vertex);
                    auto nativeVb = vb.Get();
                    context->IASetInputLayout(native.layout.Get());
                    context->IASetVertexBuffers(0, 1, &nativeVb, &nativeStride, &offset);
                    context->VSSetShader(native.vertex.Get(), nullptr, 0);
                    context->PSSetShader(native.pixel.Get(), nullptr, 0);
                    ID3D11Buffer *vertexCbs[] = {refractionCamera.Get(), refractionModel.Get()};
                    context->VSSetConstantBuffers(2, 2, vertexCbs);
                    auto materialCb = native.material.Get();
                    context->PSSetConstantBuffers(0, 1, &materialCb);
                    auto cameraCb = refractionCamera.Get();
                    context->PSSetConstantBuffers(2, 1, &cameraCb);
                    auto scene = opaqueScene.view.Get();
                    auto normal = native.normal.Get();
                    auto opacity = native.opacity.Get();
                    context->PSSetShaderResources(0, 1, &scene);
                    context->PSSetShaderResources(1, 1, &normal);
                    context->PSSetShaderResources(6, 1, &opacity);
                    auto clamp = refractionClamp.Get();
                    auto wrap = refractionWrap.Get();
                    context->PSSetSamplers(0, 1, &clamp);
                    context->PSSetSamplers(2, 1, &wrap);
                    context->OMSetBlendState(refractionBlend.Get(), nullptr, 0xffffffff);
                    context->OMSetDepthStencilState(range.batch->depthEnabled ? depth.Get() : noDepth.Get(), 0);
                    context->DrawIndexed(range.indexCount, range.firstIndex, range.firstVertex);
                    continue;
                }
                context->PSSetShader(pixel.Get(), nullptr, 0);
                context->PSSetConstantBuffers(0, 1, &cb);
                context->PSSetSamplers(0, 1, &textureSampler);
                context->PSSetShaderResources(1, 1, &sampledDepth);
                const bool modern = bool(range.batch->modernSprite);
                const UINT rangeStride = modern ? sizeof(EfctSpriteModern::ClipVertex) : sizeof(Vertex);
                auto rangeVb = modern ? clipVb.Get() : vb.Get();
                context->IASetInputLayout(modern ? clipLayout.Get() : layout.Get());
                context->IASetVertexBuffers(0, 1, &rangeVb, &rangeStride, &offset);
                context->VSSetShader(modern ? clipVertex.Get() : vertex.Get(), nullptr, 0);
                data.viewProjection = range.batch->synthetic2D     ? syntheticProjection
                                      : range.batch->alternateView ? *alternateViewProjection
                                                                   : viewProjection;
                context->OMSetDepthStencilState(range.batch->depthEnabled ? depth.Get() : noDepth.Get(), 0);
                D3D11_SHADER_RESOURCE_VIEW_DESC rangeTexture{};
                range.batch->rgbaTexture->GetDesc(&rangeTexture);
                data.flags[2] = rangeTexture.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY ? 1.f : 0.f;
                const bool oneChannel =
                    rangeTexture.Format == DXGI_FORMAT_R8_UNORM || rangeTexture.Format == DXGI_FORMAT_BC4_UNORM;
                data.flags[3] = range.batch->colorRamp ? (range.batch->rampChannels > 1 ? 1.f + range.batch->rampChannels : 1.f) : oneChannel ? 2.f : 0.f;
                data.material[0] = range.batch->overbrightFactor;
                data.material[1] = range.batch->alphaTestRef;
                data.material[2] = range.batch->depthFeatherScale;
                data.trail[0] =
                    range.batch->family == Family::Trail ? (range.batch->trailDepthFeatherUsed ? 3.f : 1.f) : 0.f;
                data.trail[1] = range.batch->trailErosionHardness;
                data.trail[2] = range.batch->trailErosionEnabled ? 1.f : 0.f;
                data.trail[3] = range.batch->family == Family::Trail ? range.batch->trailAdditiveBlendWeight
                                                                     : range.batch->spriteAdditiveBlendWeight;
                data.family[0] = (range.batch->family == Family::Trail ? range.batch->trailTargetAlphaMaxRgb
                                                                       : range.batch->spriteTargetAlphaMaxRgb)
                                     ? 1.f
                                     : 0.f;
                data.family[1] = range.batch->spriteNativeErosion ? 1.f : 0.f;
                data.family[2] = range.batch->spriteErosionHardness;
                data.family[3] = range.batch->spriteNativePixelProgram ? 1.f : 0.f;
                data.depth[2] =
                    range.batch->spriteNativePixelProgram && range.batch->spriteDepthFeatherUsed ? 1.f : 0.f;
                data.uvX[3] = range.batch->uvAffine ? 1.f : 0.f;
                if (range.batch->uvAffine)
                {
                    const auto &uv = *range.batch->uvAffine;
                    data.uvX[0] = uv[0];
                    data.uvX[1] = uv[1];
                    data.uvX[2] = uv[4];
                    data.uvY[0] = uv[2];
                    data.uvY[1] = uv[3];
                    data.uvY[2] = uv[5];
                }
                Hr(context->Map(constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped),
                   "Cannot upload sprite material constants");
                memcpy(mapped.pData, &data, sizeof(data));
                context->Unmap(constants.Get(), 0);
                auto texture = range.batch->rgbaTexture.Get();
                ID3D11ShaderResourceView *image2D = data.flags[2] ? nullptr : texture;
                ID3D11ShaderResourceView *imageArray = data.flags[2] ? texture : nullptr;
                context->PSSetShaderResources(0, 1, &image2D);
                context->PSSetShaderResources(2, 1, &imageArray);
                auto ramp = range.batch->colorRamp.Get();
                context->PSSetShaderResources(3, 1, &ramp);
                auto rangeSampler = range.batch->uvAffine ? repeatSampler.Get() : textureSampler;
                context->PSSetSamplers(0, 1, &rangeSampler);
                context->OMSetBlendState(
                    (range.batch->family == Family::Trail || range.batch->spriteNativePixelProgram)
                        ? (range.batch->blend == Blend::PremultipliedOver ? trailOverBlend.Get() : trailBlend.Get())
                        : (range.batch->blend == Blend::PremultipliedOver ? overBlend.Get() : addBlend.Get()),
                    nullptr, 0xffffffff);
                context->DrawIndexed(range.indexCount, range.firstIndex, range.firstVertex);
            }
    }
};
}
