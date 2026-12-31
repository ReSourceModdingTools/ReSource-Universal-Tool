#include "engine/scene_effect_models.hpp"
#include "scene_view_internal.hpp"
#include <d3d11_1.h>
#include <mutex>
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
SceneCreateOptions windowless()
{
    SceneCreateOptions options;
    options.offscreen = true;
    return options;
}
// Everything of an item that decides what has to be loaded for it.
std::string load_key(const EfctNativeDraw::Model &item)
{
    if (!(item.rate > 0))
        return item.model;
    return item.model + '\n' + std::to_string(item.sequence) + '\n' + item.activity + '\n' + item.sequenceName;
}
}
struct SceneEffectModels::Impl
{
    using Entry = scene_detail::State::EffectModel;
    // loader keeps the decoded models (without GPU data) so a further animation of a model decodes only that.
    scene_detail::State loader{windowless()}, view{windowless()};
    std::set<std::string> requested, drawable; // load keys: worker side, UI side
    struct Ready
    {
        std::map<std::string, Entry> models;
        std::set<std::string> keys;
        std::unique_ptr<map::NativeVertexStages> stages;
        std::unique_ptr<map::NativeEngineState> engine;
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11Buffer> selected;
    };
    mutable std::mutex mutex; // ready, radii
    Ready ready;
    std::map<std::string, float> radii;
    ComPtr<ID3DDeviceContextState> state;
    static void copy_animations(Entry &to, const Entry &from)
    {
        to.listed = from.listed;
        to.sequences = from.sequences;
        to.named = from.named;
        to.clips = from.clips;
        to.failed = from.failed;
    }
};
SceneEffectModels::SceneEffectModels(ID3D11Device *device, std::shared_ptr<const std::vector<Package>> packages)
    : SceneEffectModels(device, packages, packages ? std::span<const Package>(*packages) : std::span<const Package>())
{
}
SceneEffectModels::SceneEffectModels(ID3D11Device *device, std::shared_ptr<const void> owner,
                                     std::span<const Package> packages)
    : impl_(std::make_unique<Impl>())
{
    auto &s = *impl_;
    for (auto *side : {&s.loader, &s.view})
    {
        side->device = device;
        side->owner = owner;
        side->packages = packages;
    }
}
SceneEffectModels::~SceneEffectModels() = default;
void SceneEffectModels::prepare(const std::vector<EfctNativeDraw::Model> &items)
{
    auto &s = *impl_;
    Impl::Ready next;
    std::map<std::string, float> radii;
    for (const auto &item : items)
    {
        auto key = load_key(item);
        if (!s.requested.insert(key).second)
            continue;
        auto &entry = s.loader.effectModel(item.model);
        if (entry.model)
        {
            s.loader.effectPose(entry, item.model, item);
            s.loader.effectPoses.clear();
            float radius = 0;
            for (const auto &v : entry.model->vertices)
                radius = std::max(radius, std::sqrt(v.position[0] * v.position[0] + v.position[1] * v.position[1] +
                                                    v.position[2] * v.position[2]));
            radii[item.model] = radius;
        }
        auto &out = next.models[item.model];
        out.model = entry.model;
        out.lod = entry.lod;
        out.error = entry.error;
        out.package = entry.package;
        out.asset = entry.asset;
        Impl::copy_animations(out, entry);
        if (entry.gpu)
            out.gpu = std::move(entry.gpu);
        next.keys.insert(std::move(key));
    }
    if (next.keys.empty())
        return;
    if (s.loader.nativeError.empty())
    {
        s.loader.ensureNative();
        next.stages = std::move(s.loader.nativeStages);
        next.engine = std::move(s.loader.nativeEngine);
        next.layout = std::move(s.loader.nativeLayout);
        next.selected = std::move(s.loader.nativeSelected);
        // Handed over once: an error text keeps the loader from compiling the stages again.
        if (next.stages)
            s.loader.nativeError = "handed to the viewport";
    }
    std::lock_guard lock(s.mutex);
    for (auto &[name, entry] : next.models)
    {
        auto &to = s.ready.models[name];
        if (!entry.gpu)
            entry.gpu = std::move(to.gpu);
        to = std::move(entry);
    }
    s.ready.keys.merge(next.keys);
    for (const auto &[name, radius] : radii)
        s.radii[name] = radius;
    if (next.stages)
    {
        s.ready.stages = std::move(next.stages);
        s.ready.engine = std::move(next.engine);
        s.ready.layout = std::move(next.layout);
        s.ready.selected = std::move(next.selected);
    }
}
void SceneEffectModels::adopt()
{
    adopt(impl_->view);
}
void SceneEffectModels::adopt(scene_detail::State &view)
{
    auto &s = *impl_;
    std::lock_guard lock(s.mutex);
    for (auto &[name, entry] : s.ready.models)
    {
        auto &to = view.effectModels[name];
        if (!entry.gpu)
            entry.gpu = std::move(to.gpu);
        to = std::move(entry);
    }
    s.ready.models.clear();
    s.drawable.merge(s.ready.keys);
    s.ready.keys.clear();
    // A view that drew a model before has its stages already.
    if (s.ready.stages && !view.nativeStages)
    {
        view.nativeStages = std::move(s.ready.stages);
        view.nativeEngine = std::move(s.ready.engine);
        view.nativeLayout = std::move(s.ready.layout);
        view.nativeSelected = std::move(s.ready.selected);
    }
}
std::vector<EfctNativeDraw::Model> SceneEffectModels::missing(const std::vector<EfctNativeDraw::Model> &items) const
{
    std::vector<EfctNativeDraw::Model> out;
    for (const auto &item : items)
        if (!impl_->drawable.contains(load_key(item)))
            out.push_back(item);
    return out;
}
float SceneEffectModels::radius(const std::string &model) const
{
    std::lock_guard lock(impl_->mutex);
    const auto found = impl_->radii.find(model);
    return found == impl_->radii.end() ? 0.f : found->second;
}
std::string SceneEffectModels::problem(const std::string &model) const
{
    const auto found = impl_->view.effectModels.find(model);
    return found == impl_->view.effectModels.end() ? std::string() : found->second.error;
}
std::vector<EfctNativeDraw::Model> SceneEffectModels::draw(ID3D11DeviceContext *context,
                                                           const std::vector<EfctNativeDraw::Model> &items,
                                                           const DirectX::XMFLOAT4X4 &view_projection,
                                                           const map::NativeFrame &frame,
                                                           ID3D11RenderTargetView *color,
                                                           ID3D11DepthStencilView *depth)
{
    using namespace scene_detail;
    auto &s = *impl_;
    auto &v = s.view;
    std::vector<EfctNativeDraw::Model> missing, drawable;
    for (const auto &item : items)
        if (!s.drawable.contains(load_key(item)))
            missing.push_back(item);
        else if (v.effectModels.at(item.model).gpu)
            drawable.push_back(item);
    if (drawable.empty())
        return missing;
    ComPtr<ID3D11Device1> device1;
    ComPtr<ID3D11DeviceContext1> context1;
    hr(v.device.As(&device1), "Effect models need a D3D11.1 device");
    hr(context->QueryInterface(IID_PPV_ARGS(&context1)), "Effect models need a D3D11.1 device context");
    if (!s.state)
    {
        const auto level = v.device->GetFeatureLevel();
        const UINT flags = v.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        hr(device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                             &s.state),
           "Effect model draw state creation failed");
    }
    v.context = context;
    D3D11_VIEWPORT viewport{};
    UINT viewports = 1;
    context->RSGetViewports(&viewports, &viewport);
    struct Restore
    {
        ID3D11DeviceContext1 *context;
        ComPtr<ID3DDeviceContextState> old;
        ~Restore()
        {
            ID3D11RenderTargetView *none = nullptr;
            context->OMSetRenderTargets(1, &none, nullptr);
            context->SwapDeviceContextState(old.Get(), nullptr);
        }
    } restore{context1.Get(), {}};
    context1->SwapDeviceContextState(s.state.Get(), &restore.old);
    context->OMSetRenderTargets(1, &color, depth);
    context->RSSetViewports(1, &viewport);
    if (!v.lightConstants)
    {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(State::SceneLightConstants);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr(v.device->CreateBuffer(&desc, nullptr, &v.lightConstants), "Effect model lighting allocation failed");
    }
    // The engine radiance of the map, on the scale the editor model shader takes (the inverse of what the scene
    // window does for its game shader frame).
    State::SceneLightConstants lights{};
    for (int i = 0; i < 3; ++i)
    {
        lights.eye[i] = frame.camera_origin[i];
        lights.direction[i] = frame.sun_direction[i];
        lights.key[i] = frame.sun_color[i] * (SceneLighting{}.key_intensity / map::kNativeDefaultSun);
        lights.ambient[i] = frame.sky_color[i] * (SceneLighting{}.ambient / map::kNativeDefaultSky);
    }
    lights.direction[3] = v.lighting.fillIntensity;
    lights.environment[0] = v.lighting.reflectionStrength;
    lights.environment[1] = 6.f;
    context->UpdateSubresource(v.lightConstants.Get(), 0, nullptr, &lights, 0, 0);
    context->PSSetConstantBuffers(2, 1, v.lightConstants.GetAddressOf());
    v.post.Ensure(v.device.Get(), context, 1, 1);
    context->OMSetRenderTargets(1, &color, depth);
    context->RSSetViewports(1, &viewport);
    auto *environment = v.post.Environment();
    auto *sampler = v.post.EnvironmentSampler();
    context->PSSetShaderResources(4, 1, &environment);
    context->PSSetSamplers(1, 1, &sampler);
    const XMMATRIX clip = XMLoadFloat4x4(&view_projection);
    v.materialFrame = {};
    v.materialFrame.time = frame.time;
    XMStoreFloat4x4(&v.materialFrame.reference, SourceToPreview() * clip);
    XMStoreFloat4x4(&v.materialFrame.inverseReference, XMMatrixInverse(nullptr, SourceToPreview() * clip));
    v.materialFrame.lights = v.lightConstants.Get();
    v.materialFrame.environment = environment;
    v.materialFrame.environmentSampler = sampler;
    if (v.nativeStages)
    {
        v.nativeEngine->update(context, frame);
        v.nativeStages->update(context, frame);
        v.materialFrame.stages = v.nativeStages.get();
        v.materialFrame.engine = v.nativeEngine.get();
        v.materialFrame.layout = v.nativeLayout.Get();
        v.materialFrame.selected = v.nativeSelected.Get();
    }
    v.drawEffectModels(drawable, clip);
    return missing;
}
void scene_effect_textures(ID3D11Device *device, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> &glow,
                           Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> &strip)
{
    scene_detail::State state(windowless());
    state.device = device;
    state.ensureEffectTextures();
    glow = state.efctGlow;
    strip = state.efctStrip;
}
}
