#include "scene_view_internal.hpp"
namespace rsr
{
namespace
{
SceneUiTestHook g_uiTestHook = nullptr;
}
void set_scene_ui_test_hook(SceneUiTestHook hook)
{
    g_uiTestHook = hook;
}
void run_scene_ui_test(const char *png)
{
    if (!g_uiTestHook)
        throw Error("No UI test registered");
    g_uiTestHook(png);
}
const char *scene_creation_error() noexcept
{
    return scene_detail::creationError;
}
HWND create_offscreen_scene_view(HWND parent, int id, ID3D11Device *device) noexcept
{
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    if (device)
        device->GetImmediateContext(&context);
    SceneCreateOptions options{};
    options.shared_device = device;
    options.shared_context = context.Get();
    options.offscreen = true;
    return create_scene_view(parent, id, options);
}
HWND create_scene_view(HWND parent, int id, const SceneCreateOptions &options) noexcept
{
    using scene_detail::creation_failure;
    scene_detail::creationError[0] = 0;
    // A viewport can lack a native owner. Never attach a child to another
    // thread's input queue. Offscreen scenes only need a message target.
    if (!parent || GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId())
    {
        if (!options.offscreen)
        {
            creation_failure("Preview parent unavailable");
            return nullptr;
        }
        parent = HWND_MESSAGE;
    }
    static std::atomic<bool> registered{false};
    if (!registered)
    {
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
        if (!InitCommonControlsEx(&controls))
        {
            creation_failure("Cannot initialize preview controls");
            return nullptr;
        }
        WNDCLASSW c{};
        c.lpfnWndProc = scene_detail::procedure;
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"ReSourceReSearchScene";
        c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32515));
        if (!RegisterClassW(&c) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            creation_failure("Cannot register preview", GetLastError());
            return nullptr;
        }
        registered = true;
    }
    SetLastError(0);
    const auto window = CreateWindowExW(options.offscreen ? WS_EX_NOPARENTNOTIFY : 0, L"ReSourceReSearchScene", L"",
                                        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_TABSTOP, 0, 0, 1, 1, parent,
                                        reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr),
                                        const_cast<SceneCreateOptions *>(&options));
    if (!window && !scene_detail::creationError[0])
        creation_failure("Cannot create preview", GetLastError());
    return window;
}
// Unresolved particle materials preview as neutral additive placeholders (non-fatal note).
// Each entry carries the binding's own blocker (not found, ambiguous, unsupported contract, ...).
static void note_placeholder(std::vector<std::string> &missing, const std::string &material, const std::string &blocker)
{
    auto name = material.empty() ? std::string("<unnamed>") : material;
    name += " (" + (blocker.empty() ? std::string("not resolved") : blocker) + ")";
    if (std::find(missing.begin(), missing.end(), name) == missing.end())
        missing.push_back(name);
}
static std::string placeholder_note(const std::vector<std::string> &missing)
{
    if (missing.empty())
        return {};
    std::string out = missing.size() == 1 ? "material " : std::to_string(missing.size()) + " materials ";
    for (std::size_t i = 0; i < missing.size() && i < 4; ++i)
        out += (i ? ", " : "") + missing[i];
    if (missing.size() > 4)
        out += ", ...";
    return out + " - placeholder";
}
SceneStatus set_scene_effect(HWND window, std::shared_ptr<const EfctProgram> program, std::shared_ptr<const void> owner,
                             std::span<const Package> packages, std::uint64_t guid,
                             const std::shared_ptr<const SceneEffectPreparation> &prepared)
{
    auto &s = scene_detail::get(window);
    // A changed version of the effect on show is seen from where the user stands.
    const bool stays = s.program && guid && s.status.source_guid == guid;
    const auto center = s.center;
    const float fit = s.info.fit_distance;
    s.effectPoses.clear();
    s.diagnostics = {};
    s.program.reset();
    s.model.reset();
    s.modelGpu.reset();
    s.companion.reset();
    s.companionGpu.reset();
    s.actors.clear();
    s.center = {};
    s.status.model = false;
    s.bindings.clear();
    s.status.ready = false;
    s.status.blocker.clear();
    s.status.live_particles = s.status.geometry_candidates = s.status.material_layers = 0;
    s.status.source_guid = guid;
    s.status.time = 0;
    try
    {
        if (!program || !owner)
            throw Error("Scene requires a program and a strong immutable package snapshot owner");
        s.initialize();
        if (!s.library || s.owner.get() != owner.get() || s.packages.data() != packages.data() ||
            s.packages.size() != packages.size())
        {
            // Models of the same packages stay: a changed setting does not load them again.
            s.forgetEffectModels();
            s.modelLibrary.reset();
            s.library.reset();
            s.owner = std::move(owner);
            s.packages = packages;
            if (prepared && prepared->device == s.device.Get() && prepared->packages.data() == packages.data() &&
                prepared->packages.size() == packages.size())
                s.library = prepared->library;
            else
            {
                s.library = std::make_shared<EfctMaterialLibrary>(packages, s.device.Get());
                ++s.status.library_builds;
            }
        }
        std::vector<std::string> missing;
        s.info = efct_program_info(*program);
        for (std::size_t index = 0; index < s.info.layers.size(); ++index)
        {
            const auto &layer = s.info.layers[index];
            auto binding =
                s.library->resolve(layer.material, layer.trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite);
            if (!binding && !efct_layer_material_optional(*program, index))
                note_placeholder(missing, layer.material, binding.blocker);
            s.bindings.push_back(std::move(binding));
        }
        s.particleLighting = {1, 1, 1};
        s.sizeScale = s.brightness = 1;
        s.visualizationTint = {1, 1, 1, 1};
        s.seed = 0;
        s.program = std::move(program);
        s.status.source_guid = guid;
        s.status.material_layers = s.bindings.size();
        s.status.time = 0;
        s.status.window = effect_window(s.info);
        if (!std::isfinite(s.status.window) || s.status.window <= 0)
            throw Error("Scene has no admitted playback window");
        s.status.playing = true;
        s.status.ready = true;
        s.status.blocker = placeholder_note(missing);
        s.tick = s.lastRender = std::chrono::steady_clock::now();
        if (stays)
        {
            s.center = center;
            s.info.fit_distance = fit;
            s.epoch();
            s.updateEye();
        }
        else
            s.cameraReset();
        s.modelControls();
        s.captions();
        s.draw();
        InvalidateRect(window, nullptr, FALSE);
    }
    catch (const std::exception &error)
    {
        s.fail(error.what());
    }
    return s.status;
}
SceneStatus set_scene_effect_prepared(HWND window, std::shared_ptr<const EfctProgram> program,
                                      std::shared_ptr<const void> owner, std::span<const EfctMaterialBinding> bindings,
                                      std::uint64_t guid)
{
    auto &s = scene_detail::get(window);
    s.release();
    s.diagnostics = {};
    s.status.blocker.clear();
    s.status.source_guid = guid;
    s.status.time = 0;
    try
    {
        if (!program || !owner)
            throw Error("Prepared effect requires a program and immutable owner");
        s.initialize();
        auto info = efct_program_info(*program);
        std::vector<std::string> missing;
        if (bindings.size() != info.layers.size())
            throw Error("Prepared effect material-layer count mismatch");
        for (std::size_t i = 0; i < bindings.size(); ++i)
        {
            const auto &binding = bindings[i];
            if (!binding)
            {
                if (!efct_layer_material_optional(*program, i))
                    note_placeholder(missing, info.layers[i].material, binding.blocker);
                continue;
            }
            if (!binding.matches_reference(info.layers[i].material,
                                           info.layers[i].trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite))
                throw Error("Prepared effect material identity does not match its program layer");
            for (const auto &texture : {binding.facade().texture, binding.facade().rampTexture})
                if (texture && texture->GetSRV())
                {
                    Microsoft::WRL::ComPtr<ID3D11Device> owner_device;
                    texture->GetSRV()->GetDevice(&owner_device);
                    if (owner_device.Get() != s.device.Get())
                        throw Error("Prepared effect material belongs to another GPU device");
                }
        }
        s.owner = std::move(owner);
        s.info = std::move(info);
        s.bindings.assign(bindings.begin(), bindings.end());
        s.particleLighting = {1, 1, 1};
        s.sizeScale = s.brightness = 1;
        s.visualizationTint = {1, 1, 1, 1};
        s.seed = 0;
        s.program = std::move(program);
        s.status.material_layers = s.bindings.size();
        s.status.window = effect_window(s.info);
        if (!std::isfinite(s.status.window) || s.status.window <= 0)
            throw Error("Prepared effect has no admitted playback window");
        s.status.playing = true;
        s.status.ready = true;
        s.status.blocker = placeholder_note(missing);
        s.tick = s.lastRender = std::chrono::steady_clock::now();
        s.cameraReset();
        s.modelControls();
        s.captions();
        s.draw();
    }
    catch (const std::exception &e)
    {
        s.fail(e.what());
    }
    return s.status;
}
SceneStatus set_scene_model(HWND window, std::shared_ptr<const ModelPreview> model, std::shared_ptr<const void> owner,
                            std::span<const Package> packages, std::uint64_t guid)
{
    auto &s = scene_detail::get(window);
    s.forgetEffectModels();
    s.adsClip.reset();
    s.adsGrid.clear();
    s.adsBase.reset();
    s.adsSampler = {};
    s.adsMotionClip = nullptr;
    s.diagnostics = {};
    s.program.reset();
    s.bindings.clear();
    s.model.reset();
    s.modelGpu.reset();
    s.companion.reset();
    s.companionGpu.reset();
    s.renderer.Reset();
    s.status.ready = false;
    s.status.model = false;
    s.status.playing = false;
    s.status.time = 0;
    s.status.source_guid = guid;
    s.status.live_particles = s.status.geometry_candidates = s.status.material_layers = 0;
    s.status.model_vertices = s.status.model_triangles = s.status.model_bones = 0;
    s.status.model_materials = s.status.model_textured = 0;
    try
    {
        // Loose previews own the model itself and can render without a package library.
        if (!model || !owner || (packages.empty() && owner.get() != model.get()))
            throw Error("Model scene requires an owned model and immutable package snapshot owner");
        s.initialize();
        if (s.owner.get() != owner.get() || s.packages.data() != packages.data() ||
            s.packages.size() != packages.size())
        {
            s.gameEnvironment = {};
            s.environments.clear();
            s.environmentOwner = nullptr;
            s.cachedEnvironment = UINT64_MAX;
            s.library.reset();
            s.modelLibrary.reset();
            s.owner = std::move(owner);
            s.packages = packages;
        }
        auto gpu = std::make_unique<scene_detail::ModelGpu>();
        gpu->initialize(s.device.Get(), *model);
        if (!s.modelLibrary)
            s.modelLibrary = std::make_unique<ModelMaterialLibrary>(packages, s.device.Get());
        size_t textured = 0;
        std::string firstMaterialBlocker;
        for (const auto &material : model->materials)
        {
            auto binding = material.guid ? s.modelLibrary->resolve(material.guid)
                                         : s.modelLibrary->resolve_vpk(material.name, model->material_search_paths);
            if (binding)
                ++textured;
            else if (firstMaterialBlocker.empty())
                firstMaterialBlocker = binding.blocker;
            gpu->materials.push_back(std::move(binding));
        }
        // Bind pose stood upright by the root from the model's own sequence data (shared with every thumbnail).
        std::optional<PreviewMatrix> rest;
        if (!model->bones.empty() && guid && gpu->palette)
        {
            const Package *restPackage = nullptr;
            const Asset *restAsset = nullptr;
            for (const auto &p : packages)
            {
                for (const auto &a : p.assets)
                    if (a.guid == guid)
                    {
                        restPackage = &p;
                        restAsset = &a;
                        break;
                    }
                if (restAsset)
                    break;
            }
            if (restAsset)
            {
                std::string note;
                try
                {
                    rest = ::rsr::map::model_reference_root(packages, *restPackage, *restAsset, *model, note);
                }
                catch (const std::exception &)
                {
                    rest.reset();
                }
            }
        }
        auto restPoint = [&](const std::array<float, 3> &p) {
            if (!rest)
                return p;
            const auto &m = *rest;
            std::array<float, 3> q{};
            for (unsigned r = 0; r < 3; ++r)
                q[r] = m[r * 4] * p[0] + m[r * 4 + 1] * p[1] + m[r * 4 + 2] * p[2] + m[r * 4 + 3];
            return q;
        };
        std::array<float, 3> minimum{}, maximum{};
        if (!model->vertices.empty())
        {
            minimum = maximum = restPoint(model->vertices.front().position);
            for (const auto &v : model->vertices)
            {
                const auto q = restPoint(v.position);
                for (size_t i = 0; i < 3; ++i)
                {
                    minimum[i] = std::min(minimum[i], q[i]);
                    maximum[i] = std::max(maximum[i], q[i]);
                }
            }
        }
        else
        {
            minimum = maximum = {model->bones.front().world[3], model->bones.front().world[7],
                                 model->bones.front().world[11]};
            for (const auto &bone : model->bones)
                for (size_t i = 0; i < 3; ++i)
                {
                    minimum[i] = std::min(minimum[i], bone.world[i * 4 + 3]);
                    maximum[i] = std::max(maximum[i], bone.world[i * 4 + 3]);
                }
        }
        s.info = {};
        {
            /* The model's box in preview space, framed by the shared FOV-aware fit (the effect and actor rule):
               its bounding sphere fills the shorter side of the view at any model size. */
            std::array<float, 3> low{}, high{};
            for (int corner = 0; corner < 8; ++corner)
            {
                DirectX::XMFLOAT3 c;
                DirectX::XMStoreFloat3(
                    &c, DirectX::XMVector3TransformCoord(
                            DirectX::XMVectorSet(corner & 1 ? maximum[0] : minimum[0], corner & 2 ? maximum[1] : minimum[1],
                                                 corner & 4 ? maximum[2] : minimum[2], 1),
                            scene_detail::SourceToPreview()));
                const float p[3]{c.x, c.y, c.z};
                for (int i = 0; i < 3; ++i)
                {
                    low[i] = corner ? std::min(low[i], p[i]) : p[i];
                    high[i] = corner ? std::max(high[i], p[i]) : p[i];
                }
            }
            s.fitBounds(low, high, 0);
        }
        if (!(s.info.fit_distance > 0) || !std::isfinite(s.info.fit_distance))
            throw Error("Model camera fit is not finite");
        s.model = std::move(model);
        s.modelGpu = std::move(gpu);
        s.restPalette.clear();
        s.modelPalette.clear();
        if (rest)
        {
            s.restPalette.assign(s.model->bones.size(), *rest);
            s.modelGpu->pose(s.context.Get(), *s.model, s.restPalette);
            s.modelPalette = s.restPalette;
        }
        s.bodies.clear();
        s.showBones = s.model->vertices.empty();
        s.status.model = true;
        s.status.model_skin = 0;
        s.status.model_vertices = s.model->vertices.size();
        s.status.model_bones = s.model->bones.size();
        s.status.model_materials = s.model->materials.size();
        s.status.model_textured = textured;
        s.status.window = 0;
        s.status.ready = true;
        s.status.blocker =
            "Textured model materials: " + std::to_string(textured) + " / " +
            std::to_string(s.model->materials.size()) +
            ". Loaded texture semantics and local lighting; native game shading and animation are not asserted.";
        if (s.model->vertices.empty())
            s.status.blocker = "Bone hierarchy and joint markers; no mesh is present in this rig.";
        if (!firstMaterialBlocker.empty())
            s.status.blocker += " Unresolved surfaces use neutral geometry: " + firstMaterialBlocker;
        std::set<uint32_t> lods;
        for (const auto &mesh : s.model->submeshes)
            lods.insert(mesh.lod);
        s.status.model_lod = lods.empty() ? 0 : *lods.begin();
        SendMessageW(s.lodControl, CB_RESETCONTENT, 0, 0);
        for (auto lod : lods)
        {
            const auto label = L"LOD " + std::to_wstring(lod);
            const auto index = SendMessageW(s.lodControl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            SendMessageW(s.lodControl, CB_SETITEMDATA, index, lod);
        }
        SendMessageW(s.lodControl, CB_SETCURSEL, 0, 0);
        SendMessageW(s.skinControl, CB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < std::max<size_t>(1, s.model->skin_families.size()); ++i)
        {
            const auto label = L"Skin " + std::to_wstring(i);
            SendMessageW(s.skinControl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(s.skinControl, CB_SETCURSEL, 0, 0);
        SendMessageW(s.bonesControl, BM_SETCHECK, s.showBones ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(s.seek, TBM_SETPOS, TRUE, 0);
        s.cameraReset();
        s.modelControls();
        s.draw();
        InvalidateRect(window, nullptr, FALSE);
    }
    catch (const std::exception &error)
    {
        s.fail(error.what());
    }
    return s.status;
}
void set_scene_model_lod(HWND window, std::uint32_t lod)
{
    auto &s = scene_detail::get(window);
    if (!s.model)
        throw Error("No model is selected");
    if (std::none_of(s.model->submeshes.begin(), s.model->submeshes.end(),
                     [&](const PreviewSubmesh &mesh) { return mesh.lod == lod; }))
        throw Error("Selected model LOD is absent");
    s.status.model_lod = lod;
    const auto count = SendMessageW(s.lodControl, CB_GETCOUNT, 0, 0);
    for (LRESULT i = 0; i < count; ++i)
        if (uint32_t(SendMessageW(s.lodControl, CB_GETITEMDATA, i, 0)) == lod)
            SendMessageW(s.lodControl, CB_SETCURSEL, i, 0);
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_model_skin(HWND window, std::uint32_t skin)
{
    auto &s = scene_detail::get(window);
    if (!s.model || skin >= std::max<size_t>(1, s.model->skin_families.size()))
        throw Error("Selected model skin is absent");
    s.status.model_skin = skin;
    SendMessageW(s.skinControl, CB_SETCURSEL, skin, 0);
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_model_body(HWND window, std::uint32_t part, std::uint32_t body)
{
    auto &s = scene_detail::get(window);
    if (!s.model)
        throw Error("No model is selected");
    const bool declared =
        !s.model->bodyparts.empty()
            ? part < s.model->bodyparts.size() && body < s.model->bodyparts[part].models.size()
            : std::any_of(
                  s.model->submeshes.begin(), s.model->submeshes.end(),
                  [&](const PreviewSubmesh &mesh) { return mesh.bodypart == part && mesh.bodymodel == body; });
    if (!declared)
        throw Error("Selected model body is absent");
    s.bodies[part] = body;
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
SceneShading scene_model_shading(HWND window)
{
    const auto &scene = scene_detail::get(window);
    return scene.modelGpu ? scene.modelGpu->shading : SceneShading::Textured;
}
void set_scene_model_shading(HWND window, SceneShading mode)
{
    auto &s = scene_detail::get(window);
    if (!s.modelGpu)
        return;
    auto &gpu = *s.modelGpu;
    if (mode == SceneShading::Wire && !gpu.wire)
    {
        D3D11_RASTERIZER_DESC desc{};
        gpu.raster->GetDesc(&desc);
        desc.FillMode = D3D11_FILL_WIREFRAME;
        if (FAILED(s.device->CreateRasterizerState(&desc, &gpu.wire)))
            throw Error("Wireframe raster state failed");
    }
    gpu.shading = mode;
}
void set_scene_model_bones(HWND window, bool visible)
{
    auto &s = scene_detail::get(window);
    if (!s.model)
        throw Error("No model is selected");
    s.showBones = visible;
    SendMessageW(s.bonesControl, BM_SETCHECK, visible ? BST_CHECKED : BST_UNCHECKED, 0);
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_model_mesh(HWND window, bool visible)
{
    auto &s = scene_detail::get(window);
    if (!s.modelGpu || s.modelGpu->meshVisible == visible)
        return;
    s.modelGpu->meshVisible = visible;
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_companion_model(HWND window, std::shared_ptr<const ModelPreview> model)
{
    auto &s = scene_detail::get(window);
    /* Clearing is valid in any state (a scene that never had a primary model, or whose model failed to bind). */
    if (!model)
    {
        s.companion.reset();
        s.companionGpu.reset();
        return;
    }
    if (!s.model || !s.modelLibrary)
        throw Error("Select a primary model before adding a preview companion");
    auto gpu = std::make_unique<scene_detail::ModelGpu>();
    gpu->initialize(s.device.Get(), *model);
    for (const auto &material : model->materials)
        gpu->materials.push_back(material.guid
                                     ? s.modelLibrary->resolve(material.guid)
                                     : s.modelLibrary->resolve_vpk(material.name, model->material_search_paths));
    /* Hiding and showing the same hands keeps their skin; different hands start at their default family. */
    if (s.companionSkinModel != model.get() || s.companionSkin >= std::max<size_t>(1, model->skin_families.size()))
        s.companionSkin = 0;
    s.companionSkinModel = model.get();
    s.companion = std::move(model);
    s.companionGpu = std::move(gpu);
}
void set_scene_companion_skin(HWND window, std::uint32_t skin)
{
    auto &s = scene_detail::get(window);
    if (!s.companion || skin >= std::max<size_t>(1, s.companion->skin_families.size()))
        throw Error("Selected hands skin is absent");
    s.companionSkin = skin;
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
std::uint32_t scene_companion_skin(HWND window)
{
    return scene_detail::get(window).companionSkin;
}
void set_scene_companion_pose(HWND window, std::span<const PreviewMatrix> skinning)
{
    auto &s = scene_detail::get(window);
    if (!s.companion || !s.companionGpu)
        throw Error("No preview companion is selected");
    s.companionGpu->pose(s.context.Get(), *s.companion, skinning);
}
void set_scene_actors(HWND window, std::span<const std::shared_ptr<const ModelPreview>> models,
                      std::shared_ptr<const void> owner, std::span<const Package> packages,
                      std::shared_ptr<const std::vector<Package>> actorPackages)
{
    auto &s = scene_detail::get(window);
    try
    {
        if (!owner)
            throw Error("Scene actors require an immutable snapshot owner");
        s.initialize();
        if (s.owner.get() != owner.get() || s.packages.data() != packages.data() ||
            s.packages.size() != packages.size())
        {
            s.gameEnvironment = {};
            s.environments.clear();
            s.environmentOwner = nullptr;
            s.cachedEnvironment = UINT64_MAX;
            s.library.reset();
            s.modelLibrary.reset();
            s.owner = std::move(owner);
            s.packages = packages;
        }
        if (models.empty() || (actorPackages && actorPackages->data() == packages.data()))
            actorPackages.reset();
        if (s.actorPackages != actorPackages)
        {
            s.actors.clear(); // their materials are read from the packages that go
            s.actorLibrary.reset();
            s.actorPackages = actorPackages;
        }
        if (s.actorPackages && !s.actorLibrary)
            s.actorLibrary = std::make_unique<ModelMaterialLibrary>(*s.actorPackages, s.device.Get());
        if (!s.actorPackages && !s.modelLibrary)
            s.modelLibrary = std::make_unique<ModelMaterialLibrary>(packages, s.device.Get());
        auto &library = s.actorPackages ? *s.actorLibrary : *s.modelLibrary;
        std::vector<scene_detail::State::Actor> actors;
        std::size_t materials = 0, textured = 0;
        std::string firstMaterialBlocker;
        for (const auto &source : models)
        {
            if (!source)
                throw Error("Scene actor model is missing");
            scene_detail::State::Actor actor;
            actor.bones = source->bones.size();
            /* Vertices without influences follow the actor through one rigid palette entry, so every vertex is placed
             * by the actor world matrix. */
            actor.rigid =
                source->bones.empty() || std::any_of(source->vertices.begin(), source->vertices.end(),
                                                     [](const PreviewVertex &v) { return v.influences.empty(); });
            if (actor.rigid)
            {
                auto copy = std::make_shared<ModelPreview>(*source);
                PreviewBone rigid;
                rigid.scale = {1, 1, 1};
                rigid.rotation = {0, 0, 0, 1};
                rigid.local = rigid.world = rigid.inverse_bind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
                const auto index = std::uint32_t(copy->bones.size());
                copy->bones.push_back(std::move(rigid));
                for (auto &v : copy->vertices)
                    if (v.influences.empty())
                        v.influences.push_back({index, 1});
                actor.model = std::move(copy);
            }
            else
                actor.model = source;
            actor.gpu = std::make_unique<scene_detail::ModelGpu>();
            actor.gpu->initialize(s.device.Get(), *actor.model);
            for (const auto &material : actor.model->materials)
            {
                auto binding = material.guid
                                   ? library.resolve(material.guid)
                                   : library.resolve_vpk(material.name, actor.model->material_search_paths);
                if (binding)
                    ++textured;
                else if (firstMaterialBlocker.empty())
                    firstMaterialBlocker = binding.blocker;
                actor.gpu->materials.push_back(std::move(binding));
            }
            materials += actor.model->materials.size();
            std::set<std::uint32_t> lods;
            for (const auto &mesh : actor.model->submeshes)
                lods.insert(mesh.lod);
            actor.lod = lods.empty() ? 0 : *lods.begin();
            actors.push_back(std::move(actor));
        }
        s.actors = std::move(actors);
        /* An actor stage is ready with any number of actors: an empty stage still shows the grid and free camera. */
        s.status.ready = true;
        /* Actors beside an effect leave its playback and what it reports alone. */
        if (s.program)
        {
            InvalidateRect(window, nullptr, FALSE);
            return;
        }
        s.status.window = 0;
        s.status.blocker = "Scene actors: " + std::to_string(s.actors.size()) +
                           ". Textured materials: " + std::to_string(textured) + " / " + std::to_string(materials) +
                           ".";
        if (!firstMaterialBlocker.empty())
            s.status.blocker += " Unresolved surfaces use neutral geometry: " + firstMaterialBlocker;
        s.draw();
        InvalidateRect(window, nullptr, FALSE);
    }
    catch (const std::exception &error)
    {
        s.actors.clear();
        if (s.program)
            throw;
        s.fail(error.what());
    }
}
void set_scene_actor_pose(HWND window, std::size_t index, const PreviewMatrix &world,
                          std::span<const PreviewMatrix> skinning, bool visible)
{
    auto &s = scene_detail::get(window);
    if (index >= s.actors.size())
        throw Error("Scene actor index is outside the actor list");
    auto &actor = s.actors[index];
    if (!skinning.empty() && skinning.size() != actor.bones)
        throw Error("Scene actor pose differs from its skeleton");
    for (float value : world)
        if (!std::isfinite(value))
            throw Error("Scene actor transform is not finite");
    /* Palette = actor world * skinning (Source column-vector 3x4); an empty skinning is the bind pose. */
    const PreviewMatrix identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::vector<PreviewMatrix> palette(actor.model->bones.size());
    for (std::size_t b = 0; b < palette.size(); ++b)
    {
        const auto &m = b < skinning.size() ? skinning[b] : identity;
        auto &out = palette[b];
        for (unsigned r = 0; r < 3; ++r)
        {
            for (unsigned c = 0; c < 4; ++c)
                out[r * 4 + c] = world[r * 4] * m[c] + world[r * 4 + 1] * m[4 + c] + world[r * 4 + 2] * m[8 + c];
            out[r * 4 + 3] += world[r * 4 + 3];
        }
    }
    actor.gpu->pose(s.context.Get(), *actor.model, palette);
    actor.palette = std::move(palette);
    actor.world = world;
    actor.visible = visible;
    actor.posedMeasured = false;
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
bool scene_actor_bounds(HWND window, std::size_t index, std::array<float, 3> &low, std::array<float, 3> &high)
{
    auto &s = scene_detail::get(window);
    if (index >= s.actors.size())
        return false;
    auto &actor = s.actors[index];
    if (!actor.posedMeasured)
    {
        /* The same posing as the renderer and frame_scene_actors: palette-weighted, else the actor's world. */
        bool found = false;
        for (const auto &vertex : actor.model->vertices)
        {
            const auto &p = vertex.position;
            std::array<float, 3> posed{};
            float total = 0;
            auto add = [&](const PreviewMatrix &m, float weight) {
                for (unsigned row = 0; row < 3; ++row)
                    posed[row] += weight * (m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2] +
                                            m[row * 4 + 3]);
                total += weight;
            };
            for (const auto &influence : vertex.influences)
                if (influence.bone < actor.palette.size())
                    add(actor.palette[influence.bone], influence.weight);
            if (total == 0)
                add(actor.world, 1);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                actor.posedLow[axis] = found ? (std::min)(actor.posedLow[axis], posed[axis]) : posed[axis];
                actor.posedHigh[axis] = found ? (std::max)(actor.posedHigh[axis], posed[axis]) : posed[axis];
            }
            found = true;
        }
        if (!found)
            return false;
        actor.posedMeasured = true;
    }
    low = actor.posedLow;
    high = actor.posedHigh;
    return true;
}
void frame_scene_actors(HWND window)
{
    auto &s = scene_detail::get(window);
    s.frameActors();
    InvalidateRect(window, nullptr, FALSE);
}
std::array<std::size_t, 2> scene_world_chunk_limits()
{
    using Gpu = scene_detail::ModelGpu;
    return {(std::min)(Gpu::kGpuReferenceLimit, std::size_t(UINT_MAX) / sizeof(Gpu::Vertex)),
            (std::min)(Gpu::kGpuReferenceLimit, std::size_t(UINT_MAX) / sizeof(std::uint32_t))};
}
std::shared_ptr<const SceneWorld> prepare_scene_world(ID3D11Device *device, std::vector<ModelPreview> chunks,
                                                      std::span<const ModelMaterialBinding> materials,
                                                      std::shared_ptr<const void> owner)
{
    if (!device)
        throw Error("World geometry requires an active D3D11 device");
    if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
        throw Error("World geometry uploads in the background and requires a thread-safe D3D11 device");
    auto world = std::make_shared<SceneWorld>();
    world->device = device;
    world->owner = std::move(owner);
    world->chunks.reserve(chunks.size());
    for (auto &source : chunks)
    {
        if (source.vertices.empty())
            continue;
        if (!source.bones.empty() || !source.skin_families.empty())
            throw Error("World geometry chunks are static: no bones or skins");
        for (auto &mesh : source.submeshes)
        {
            if (mesh.material_slot >= materials.size() && !materials.empty())
                throw Error("World geometry submesh references an absent material");
            mesh.lod = mesh.bodypart = mesh.bodymodel = 0;
        }
        SceneWorld::Chunk chunk;
        chunk.gpu = std::make_unique<scene_detail::ModelGpu>();
        chunk.gpu->initialize(device, source);
        chunk.gpu->materials.assign(materials.begin(), materials.end());
        for (const auto &mesh : source.submeshes)
            world->triangles += mesh.index_count / 3;
        source.vertices = {};
        source.indices = {};
        chunk.model = std::move(source);
        world->chunks.push_back(std::move(chunk));
    }
    return world;
}
std::size_t scene_world_triangles(const SceneWorld &world)
{
    return world.triangles;
}
void set_scene_world(HWND window, std::shared_ptr<const SceneWorld> world)
{
    auto &s = scene_detail::get(window);
    if (world)
    {
        s.initialize();
        if (world->device != s.device.Get())
            throw Error("World geometry was prepared on a different D3D11 device than this view");
    }
    s.world = std::move(world);
    InvalidateRect(window, nullptr, FALSE);
}
bool scene_view_ray(HWND window, std::array<float, 2> minimum, std::array<float, 2> screen,
                    std::array<float, 3> &origin, std::array<float, 3> &direction)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    if (!s.status.ready || s.overlaySize[0] <= 0 || s.overlaySize[1] <= 0)
        return false;
    const float x = (screen[0] - minimum[0] - s.overlayOffset[0]) / s.overlaySize[0] * 2 - 1,
                y = 1 - (screen[1] - minimum[1] - s.overlayOffset[1]) / s.overlaySize[1] * 2;
    const auto inverse =
        XMMatrixInverse(nullptr, XMLoadFloat4x4(&s.overlayView) * XMLoadFloat4x4(&s.overlayProjection));
    /* Reverse-Z: depth 1 is the near plane; a small depth lies far along the same ray for a precise direction. */
    const auto nearPoint = XMVector3TransformCoord(XMVectorSet(x, y, 1, 1), inverse),
               farPoint = XMVector3TransformCoord(XMVectorSet(x, y, .001f, 1), inverse);
    const auto delta = XMVectorSubtract(farPoint, nearPoint);
    const float length = XMVectorGetX(XMVector3Length(delta));
    if (!std::isfinite(length) || length <= 1e-9f)
        return false;
    XMFLOAT3 a, d;
    XMStoreFloat3(&a, nearPoint);
    XMStoreFloat3(&d, XMVectorScale(delta, 1 / length));
    origin = {a.x, a.y, a.z};
    direction = {d.x, d.y, d.z};
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(origin[i]) || !std::isfinite(direction[i]))
            return false;
    return true;
}
void scene_attachment_controls(HWND window)
{
    auto &s = scene_detail::get(window);
    if (!s.model)
        return;
    if (s.diagnostics.bones.size() != s.model->bones.size())
        s.updateDiagnostics();
    ImGui::PushID(window);
    alpha::Preview_AttachmentControls(s.diagnostics);
    ImGui::PopID();
}
void set_scene_orientation_helpers(HWND window, bool grid, bool axes)
{
    auto &s = scene_detail::get(window);
    s.showGrid = grid;
    s.showAxes = axes;
}
void set_scene_bone_overlay(HWND window, const SceneBoneOverlay &overlay)
{
    if (!std::isfinite(overlay.joint_radius) || !std::isfinite(overlay.line_width) || overlay.joint_radius < 0 ||
        overlay.line_width < 0)
        throw Error("Bone overlay marker sizes must be finite screen pixels");
    scene_detail::get(window).boneOverlay = overlay;
}
int scene_pick_bone(HWND window, std::array<float, 2> minimum, std::array<float, 2> maximum, std::array<float, 2> point,
                    float radius)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    if (!s.model || !s.status.ready || !std::isfinite(radius) || radius <= 0)
        return -1;
    if (s.diagnostics.bones.size() != s.model->bones.size())
        s.updateDiagnostics();
    return alpha::PreviewDebug::PickBone(s.diagnostics, {minimum[0], minimum[1]}, {maximum[0], maximum[1]},
                                         {s.overlayOffset[0], s.overlayOffset[1]}, {s.overlaySize[0], s.overlaySize[1]},
                                         XMLoadFloat4x4(&s.overlayView), XMLoadFloat4x4(&s.overlayProjection),
                                         {point[0], point[1]}, radius);
}
bool scene_overlay_wants_mouse(HWND window, std::array<float, 2> minimum, std::array<float, 2> maximum)
{
    auto &s = scene_detail::get(window);
    if (!s.showAxes || !s.status.ready || s.viewmodel.firstPerson)
        return false;
    auto mouse = ImGui::GetIO().MousePos;
    return mouse.x >= std::max(minimum[0], maximum[0] - 112) && mouse.x < maximum[0] && mouse.y >= minimum[1] &&
           mouse.y < std::min(maximum[1], minimum[1] + 112);
}
void draw_scene_overlay(HWND window, std::array<float, 2> minimum, std::array<float, 2> maximum)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    if (!s.status.ready)
        return;
    if (s.showAxes && !s.viewmodel.firstPerson)
    {
        auto *draw = ImGui::GetWindowDrawList();
        const auto view = XMLoadFloat4x4(&s.overlayView);
        const float radius = std::min({30.f, (maximum[0] - minimum[0]) * .15f, (maximum[1] - minimum[1]) * .15f});
        const ImVec2 center{maximum[0] - radius - 18, minimum[1] + radius + 18};
        struct Axis
        {
            unsigned index;
            float sign, depth;
            ImVec2 point;
        };
        std::vector<Axis> axes;
        for (unsigned axis = 0; axis < 3; ++axis)
            for (float sign : {-1.f, 1.f})
            {
                XMFLOAT3 world{};
                (&world.x)[axis] = sign;
                XMFLOAT3 projected;
                XMStoreFloat3(&projected, XMVector3TransformNormal(XMLoadFloat3(&world), view));
                axes.push_back(
                    {axis, sign, projected.z, {center.x + projected.x * radius, center.y - projected.y * radius}});
            }
        std::sort(axes.begin(), axes.end(), [](const Axis &a, const Axis &b) { return a.depth > b.depth; });
        draw->PushClipRect({minimum[0], minimum[1]}, {maximum[0], maximum[1]}, true);
        constexpr ImU32 colors[]{IM_COL32(255, 55, 88, 255), IM_COL32(150, 230, 0, 255), IM_COL32(30, 150, 255, 255)};
        for (const auto &axis : axes)
        {
            const bool positive = axis.sign > 0;
            auto color = colors[axis.index];
            if (axis.depth > .01f)
                color = (color & 0x00ffffff) | 0x88000000;
            draw->AddLine(center, axis.point, color, positive ? 2.f : 1.f);
            draw->AddCircleFilled(axis.point, positive ? 8.f : 5.f, color);
            if (positive)
            {
                const char label[]{char('X' + axis.index), 0};
                auto extent = ImGui::CalcTextSize(label);
                draw->AddText({axis.point.x - extent.x * .5f, axis.point.y - extent.y * .5f}, IM_COL32(15, 15, 20, 255),
                              label);
            }
            const auto mouse = ImGui::GetIO().MousePos;
            if (ImGui::IsWindowHovered() && std::hypot(mouse.x - axis.point.x, mouse.y - axis.point.y) < 9)
            {
                ImGui::SetTooltip("View along %s%c", positive ? "+" : "-", char('X' + axis.index));
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    std::array<float, 3> forward{};
                    {
                        XMFLOAT3 d;
                        XMStoreFloat3(&d, XMVector3TransformNormal(XMVectorSet(axis.index == 0 ? -axis.sign : 0,
                                                                               axis.index == 1 ? -axis.sign : 0,
                                                                               axis.index == 2 ? -axis.sign : 0, 0),
                                                                   scene_detail::SourceToPreview()));
                        forward = {d.x, d.y, d.z};
                    }
                    s.free.yaw = std::atan2(forward[0], forward[2]);
                    s.free.pitch = std::clamp(std::asin(forward[1]), -1.553343f, 1.553343f);
                    const float distance =
                        std::clamp(std::hypot(s.status.eye[0] - s.center[0], s.status.eye[1] - s.center[1],
                                              s.status.eye[2] - s.center[2]),
                                   .1f, (std::numeric_limits<float>::max)());
                    const auto direction = s.free.Forward();
                    s.orbitDistance = distance;
                    for (unsigned i = 0; i < 3; ++i)
                        s.free.position[i] = s.center[i] - direction[i] * distance;
                    s.viewmodel.firstPerson = false;
                    s.updateEye();
                    s.epoch();
                }
            }
        }
        draw->PopClipRect();
    }
    if (!s.model)
        return;
    if (s.diagnostics.bones.size() != s.model->bones.size())
        s.updateDiagnostics();
    const auto &o = s.boneOverlay;
    const int count = int(s.diagnostics.bones.size());
    s.diagnostics.showBones = o.skeleton;
    s.diagnostics.boneAxes = o.axes;
    s.diagnostics.boneLabels = o.names;
    s.diagnostics.selectedBone = o.selected < count ? o.selected : -1;
    s.diagnostics.hoveredBone = o.hovered < count ? o.hovered : -1;
    s.diagnostics.jointRadius = o.joint_radius;
    s.diagnostics.lineWidth = o.line_width;
    alpha::PreviewDebug::Overlay(s.diagnostics, {minimum[0], minimum[1]}, {maximum[0], maximum[1]},
                                 {s.overlayOffset[0], s.overlayOffset[1]}, {s.overlaySize[0], s.overlaySize[1]},
                                 XMLoadFloat4x4(&s.overlayView), XMLoadFloat4x4(&s.overlayProjection));
}
void set_scene_model_pose(HWND window, std::span<const PreviewMatrix> skinning)
{
    auto &s = scene_detail::get(window);
    if (!s.model || !s.modelGpu)
        throw Error("No model is selected for animation");
    // Empty skinning is the bind pose: the rest palette when the model's root is stood upright from its sequences.
    const std::span<const PreviewMatrix> used =
        skinning.empty() ? std::span<const PreviewMatrix>(s.restPalette) : skinning;
    s.modelGpu->pose(s.context.Get(), *s.model, used);
    s.modelPalette.assign(used.begin(), used.end());
    s.updateDiagnostics();
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_three_quarter(HWND window, bool enabled)
{
    scene_detail::get(window).threeQuarter = enabled;
}
void clear_scene_view(HWND window)
{
    if (!window)
        return;
    auto &s = scene_detail::get(window);
    s.release();
    s.status.blocker.clear();
    s.status.time = 0;
    s.epoch();
    s.modelControls();
    s.captions();
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_background(HWND window, COLORREF color)
{
    if (!window)
        return;
    auto &s = scene_detail::get(window);
    s.background[0] = scene_detail::linear(GetRValue(color));
    s.background[1] = scene_detail::linear(GetGValue(color));
    s.background[2] = scene_detail::linear(GetBValue(color));
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_background_alpha(HWND window, float alpha)
{
    if (!window)
        return;
    auto &s = scene_detail::get(window);
    alpha = std::clamp(alpha, 0.f, 1.f);
    if (s.background[3] == alpha)
        return;
    s.background[3] = alpha;
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_playing(HWND window, bool playing)
{
    auto &s = scene_detail::get(window);
    s.status.playing = playing && s.status.ready && !s.model;
    s.tick = std::chrono::steady_clock::now();
    s.captions();
}
void set_scene_loop(HWND window, bool loop)
{
    auto &s = scene_detail::get(window);
    s.status.loop = loop;
    SendMessageW(s.loop, BM_SETCHECK, loop ? BST_CHECKED : BST_UNCHECKED, 0);
}
void restart_scene_view(HWND window)
{
    scene_detail::get(window).setTime(0);
}
void seek_scene_view(HWND window, double seconds)
{
    scene_detail::get(window).setTime(seconds);
}
void set_scene_still(HWND window, const SceneStill &still)
{
    scene_detail::get(window).still = still;
    InvalidateRect(window, nullptr, FALSE);
}
SceneEffectModelInfo scene_effect_model(HWND window, const std::string &model)
{
    const auto &entry = scene_detail::get(window).effectModel(model);
    SceneEffectModelInfo out{0, entry.asset != nullptr, entry.error};
    if (entry.model)
        for (const auto &v : entry.model->vertices)
            out.radius = std::max(out.radius, std::hypot(v.position[0], v.position[1], v.position[2]));
    return out;
}
void set_scene_seed(HWND window, std::uint32_t seed)
{
    auto &s = scene_detail::get(window);
    s.seed = seed;
    s.epoch();
    InvalidateRect(window, nullptr, FALSE);
}
void reset_scene_camera(HWND window, const std::shared_ptr<const SceneEffectPreparation> &prepared)
{
    auto &s = scene_detail::get(window);
    const bool known = prepared && prepared->framing && prepared->program == s.program && s.status.time <= 0;
    s.fitEffect(known ? &*prepared->framing : nullptr);
    s.cameraReset();
    InvalidateRect(window, nullptr, FALSE);
}
void frame_scene_sphere(HWND window, std::array<double, 3> middle, double radius)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    XMFLOAT3 p;
    XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(float(middle[0]), float(middle[1]), float(middle[2]), 1),
                                              scene_detail::SourceToPreview()));
    const float half = float(radius / std::sqrt(3.)); // the box whose corners lie on the sphere
    s.fitBounds({p.x - half, p.y - half, p.z - half}, {p.x + half, p.y + half, p.z + half}, 0);
    s.cameraReset();
    InvalidateRect(window, nullptr, FALSE);
}
void set_scene_camera(HWND window, SceneCameraMode mode)
{
    scene_detail::get(window).cameraMode(mode);
}
void set_scene_camera_pose(HWND window, std::array<float, 3> origin, std::array<float, 3> angles, float fov_degrees)
{
    scene_detail::get(window).cameraPose(origin, angles, fov_degrees);
}
bool project_scene_point(HWND window, std::array<float, 2> minimum, std::array<float, 3> point,
                         std::array<float, 2> &screen)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    if (!s.status.ready || s.overlaySize[0] <= 0 || s.overlaySize[1] <= 0)
        return false;
    const auto clip = XMVector4Transform(XMVectorSet(point[0], point[1], point[2], 1),
                                         XMLoadFloat4x4(&s.overlayView) * XMLoadFloat4x4(&s.overlayProjection));
    XMFLOAT4 c;
    XMStoreFloat4(&c, clip);
    if (c.w <= 1e-4f)
        return false;
    screen = {minimum[0] + s.overlayOffset[0] + (c.x / c.w + 1) * .5f * s.overlaySize[0],
              minimum[1] + s.overlayOffset[1] + (1 - c.y / c.w) * .5f * s.overlaySize[1]};
    return std::isfinite(screen[0]) && std::isfinite(screen[1]);
}
bool unproject_scene_point(HWND window, std::array<float, 2> minimum, std::array<float, 2> screen, float plane_z,
                           std::array<float, 3> &point)
{
    using namespace DirectX;
    auto &s = scene_detail::get(window);
    if (!s.status.ready || s.overlaySize[0] <= 0 || s.overlaySize[1] <= 0)
        return false;
    const float x = (screen[0] - minimum[0] - s.overlayOffset[0]) / s.overlaySize[0] * 2 - 1,
                y = 1 - (screen[1] - minimum[1] - s.overlayOffset[1]) / s.overlaySize[1] * 2;
    const auto inverse =
        XMMatrixInverse(nullptr, XMLoadFloat4x4(&s.overlayView) * XMLoadFloat4x4(&s.overlayProjection));
    XMFLOAT3 a, b;
    XMStoreFloat3(&a, XMVector3TransformCoord(XMVectorSet(x, y, .25f, 1), inverse));
    XMStoreFloat3(&b, XMVector3TransformCoord(XMVectorSet(x, y, .75f, 1), inverse));
    const float dz = b.z - a.z;
    if (!(std::abs(dz) > 1e-9f))
        return false;
    const float t = (plane_z - a.z) / dz;
    point = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, plane_z};
    std::array<float, 2> back{};
    if (!project_scene_point(window, minimum, point, back))
        return false;
    return std::abs(back[0] - screen[0]) < 2 && std::abs(back[1] - screen[1]) < 2;
}
bool scene_actor_attachment(HWND window, std::size_t index, const std::string &name, PreviewMatrix &world)
{
    auto &s = scene_detail::get(window);
    if (index >= s.actors.size())
        return false;
    const auto &actor = s.actors[index];
    if (!actor.model)
        return false;
    const auto mul = [](const PreviewMatrix &a, const PreviewMatrix &b) {
        PreviewMatrix r{};
        for (unsigned i = 0; i < 3; ++i)
        {
            for (unsigned j = 0; j < 4; ++j)
                r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j];
            r[i * 4 + 3] += a[i * 4 + 3];
        }
        return r;
    };
    for (const auto &item : actor.model->attachments)
    {
        if (item.name != name || item.bone >= actor.model->bones.size())
            continue;
        const auto &base = item.bone < actor.palette.size() ? actor.palette[item.bone] : actor.world;
        world = mul(mul(base, actor.model->bones[item.bone].world), item.local);
        return true;
    }
    return false;
}
SceneViewmodelSettings scene_viewmodel_settings(HWND window)
{
    return scene_detail::get(window).viewmodel;
}
void set_scene_viewmodel_settings(HWND window, const SceneViewmodelSettings &settings)
{
    auto &s = scene_detail::get(window);
    auto checked = settings;
    alpha::VisitViewmodelControls(
        checked, [](const char *, bool &) {},
        [](const char *, auto &value, auto minimum, auto maximum) {
            if (!std::isfinite(double(value)) || value < minimum || value > maximum)
                throw Error("Viewmodel settings exceed their authored finite bounds");
        });
    static_cast<SceneViewmodelSettings &>(s.viewmodel) = std::move(checked);
}
void set_scene_viewmodel_animation_clip(HWND window, std::shared_ptr<const AnimationClip> clip)
{
    auto &s = scene_detail::get(window);
    if (s.adsClip.get() != clip.get() || s.adsSampler)
    {
        s.adsGrid.clear();
        s.adsBase.reset();
        s.adsSampler = {};
        s.adsClip = std::move(clip);
        s.adsMotionClip = nullptr;
    }
}
void set_scene_viewmodel_animation_grid(HWND window, std::span<const std::shared_ptr<const AnimationClip>> variants,
                                        const std::array<float, 2> &parameters,
                                        std::shared_ptr<const AnimationClip> base, float weight, unsigned selected)
{
    auto &s = scene_detail::get(window);
    if (variants.empty())
    {
        set_scene_viewmodel_animation_clip(window, {});
        return;
    }
    if (selected >= variants.size() || !std::isfinite(parameters[0]) || !std::isfinite(parameters[1]) ||
        !std::isfinite(weight) || weight < 0 || weight > 1)
        throw Error("ADS pose-grid timing parameters are invalid");
    for (const auto &clip : variants)
        if (!clip)
            throw Error("ADS pose-grid timing contains an absent animation corner");
    if (s.adsSampler && s.adsGrid.size() == variants.size() &&
        std::equal(s.adsGrid.begin(), s.adsGrid.end(), variants.begin()) && s.adsParameters == parameters &&
        s.adsBase == base && s.adsWeight == weight && s.adsSelected == selected)
        return;
    auto timeline = animation_timeline_variant(variants, selected);
    auto info = animation_info(*variants[timeline]);
    std::vector<std::shared_ptr<const AnimationClip>> owned(variants.begin(), variants.end());
    auto sampler = [owned, parameters, base, weight, duration = info.duration](double seconds) {
        std::optional<AnimationPose> basePose;
        if (base)
            basePose = sample_animation(*base, seconds, false);
        return sample_animation_grid(owned, parameters, duration > 0 ? seconds / duration : 0,
                                     basePose ? &*basePose : nullptr, weight);
    };
    if (base)
        info.delta = false;
    s.adsGrid = std::move(owned);
    s.adsClip = s.adsGrid[timeline];
    s.adsParameters = parameters;
    s.adsBase = std::move(base);
    s.adsWeight = weight;
    s.adsSelected = selected;
    s.adsSampleInfo = std::move(info);
    s.adsSampler = std::move(sampler);
    s.adsMotionClip = nullptr;
}
void load_scene_viewmodel_config(HWND window, const fs::path &path)
{
    auto absolute = fs::absolute(path);
    auto bytes = read_file(absolute);
    auto doc = AlphaConfig::Parse(path_text(absolute), std::string(bytes.begin(), bytes.end()));
    auto fetch = [](const std::string &current, const std::string &base) {
        auto path = path_utf8(current).parent_path() / path_utf8(base);
        auto bytes = read_file(path);
        return AlphaConfig::Parse(path_text(fs::absolute(path)), std::string(bytes.begin(), bytes.end()));
    };
    apply_scene_viewmodel_config(window, doc, fetch);
}
void clear_scene_viewmodel_config(HWND window, std::string status)
{
    auto &a = scene_detail::get(window).viewmodel;
    a.resolvedValues.clear();
    a.configValues.clear();
    a.adsBaselines.clear();
    a.adsBaseline = -1;
    a.adsModifiers.clear();
    a.alternateOpticZoom = false;
    a.configStatus = std::move(status);
}
void apply_scene_viewmodel_config(HWND window, const AlphaConfig::Document &doc, const AlphaConfig::Fetch &fetch)
{
    /* Replacing a selection never keeps stale baseline or modifier state from the previous source. */
    clear_scene_viewmodel_config(window);
    auto &a = scene_detail::get(window).viewmodel;
    try
    {
        auto resolved = AlphaConfig::Resolve(doc, fetch);
        auto baseline = alpha::ConfigBaseline(doc, resolved, false);
        a.resolvedValues = std::move(resolved);
        a.adsBaselines = {std::move(baseline)};
        a.adsBaseline = 0;
        const auto &b = a.adsBaselines.front();
        a.configStatus = "Selected: " + doc.name;
        if (b.entry < 0 || b.exit < 0)
            a.configStatus += "\nMissing or conflicting ADS timing: animation fallback";
    }
    catch (const std::exception &e)
    {
        clear_scene_viewmodel_config(window, doc.name + ": " + e.what() + "\nTiming fallback: animation duration");
    }
}
std::string scene_viewmodel_config_model(HWND window)
{
    const auto &a = scene_detail::get(window).viewmodel;
    if (a.adsBaseline >= 0 && size_t(a.adsBaseline) < a.adsBaselines.size())
        return a.adsBaselines[a.adsBaseline].viewmodel;
    return {};
}
void set_scene_viewmodel_animation(HWND window, std::string_view name, std::string_view activity, double seconds,
                                   double duration)
{
    if (!std::isfinite(seconds) || !std::isfinite(duration) || seconds < 0 || duration < 0)
        throw Error("Viewmodel animation clock is invalid");
    auto &a = scene_detail::get(window).viewmodel;
    if (a.name != name || a.activity != activity)
    {
        a.adsClipRole = 0;
        a.name = name;
        a.activity = activity;
    }
    a.seconds = seconds;
    a.duration = duration;
}
void scene_capture_preview_settings(HWND window, PreviewSettings &settings)
{
    auto &s = scene_detail::get(window);
    settings.free_roam = s.status.camera == SceneCameraMode::free_roam;
    settings.free_roam_speed = s.free.speed;
    settings.free_roam_pose =
        std::array<float, 5>{s.free.position[0], s.free.position[1], s.free.position[2], s.free.yaw, s.free.pitch};
    settings.orbit = std::array<float, 4>{s.free.pitch, s.free.yaw, s.orbitRoll, s.orbitDistance};
    auto &l = s.lighting;
    auto save = [&](const char *key, auto value) {
        settings.additional_fields[std::string("lighting_") + key] = std::to_string(value);
    };
    save("bloom", l.bloom);
    save("exposure", l.exposure);
    save("bloom_strength", l.bloomStrength);
    save("bloom_threshold", l.bloomThreshold);
    save("bloom_radius", l.bloomRadius);
    save("reflections", l.reflections);
    save("game_environment", l.useGameEnvironment);
    save("environment_guid", l.environmentGuid);
    save("reflection_strength", l.reflectionStrength);
    save("ambient", l.ambient);
    save("key_intensity", l.keyIntensity);
    save("fill_intensity", l.fillIntensity);
    for (int i = 0; i < 3; ++i)
    {
        save(("key_direction_" + std::to_string(i)).c_str(), l.keyDirection[i]);
        save(("key_color_" + std::to_string(i)).c_str(), l.keyColor[i]);
        save(("ambient_color_" + std::to_string(i)).c_str(), l.ambientColor[i]);
    }
    alpha::VisitViewmodelControls(
        s.viewmodel, [&](const char *key, bool value) { settings.additional_fields[key] = value ? "true" : "false"; },
        [&](const char *key, auto value, auto, auto) { settings.additional_fields[key] = std::to_string(value); });
}
void scene_restore_preview_settings(HWND window, const PreviewSettings &settings)
{
    auto &s = scene_detail::get(window);
    auto lights = scene_lighting_settings(window);
    auto restore = [&](const char *key, auto &value) {
        auto it = settings.additional_fields.find(std::string("lighting_") + key);
        if (it == settings.additional_fields.end())
            return;
        std::istringstream input(it->second);
        std::string tail;
        if (!(input >> value) || (input >> tail))
            throw Error("Invalid saved lighting value");
    };
    restore("bloom", lights.bloom);
    restore("exposure", lights.exposure);
    restore("bloom_strength", lights.bloom_strength);
    restore("bloom_threshold", lights.bloom_threshold);
    restore("bloom_radius", lights.bloom_radius);
    restore("reflections", lights.reflections);
    restore("game_environment", lights.use_game_environment);
    restore("environment_guid", lights.environment_guid);
    restore("reflection_strength", lights.reflection_strength);
    restore("ambient", lights.ambient);
    restore("key_intensity", lights.key_intensity);
    restore("fill_intensity", lights.fill_intensity);
    for (int i = 0; i < 3; ++i)
    {
        restore(("key_direction_" + std::to_string(i)).c_str(), lights.key_direction[i]);
        restore(("key_color_" + std::to_string(i)).c_str(), lights.key_color[i]);
        restore(("ambient_color_" + std::to_string(i)).c_str(), lights.ambient_color[i]);
    }
    set_scene_lighting(window, lights);
    if (settings.free_roam)
        s.status.camera = *settings.free_roam ? SceneCameraMode::free_roam : SceneCameraMode::orbit;
    if (settings.free_roam_speed)
    {
        if (!std::isfinite(*settings.free_roam_speed) || *settings.free_roam_speed < .25f ||
            *settings.free_roam_speed > 1000)
            throw Error("Saved camera speed is outside finite bounds");
        s.free.speed = *settings.free_roam_speed;
    }
    if (settings.free_roam_pose)
    {
        const auto &p = *settings.free_roam_pose;
        for (float v : p)
            if (!std::isfinite(v))
                throw Error("Saved free-roam camera is not finite");
        s.free.position = {p[0], p[1], p[2]};
        s.free.yaw = p[3];
        s.free.pitch = p[4];
    }
    if (settings.orbit && s.status.camera == SceneCameraMode::orbit)
    {
        const auto &o = *settings.orbit;
        for (float v : o)
            if (!std::isfinite(v))
                throw Error("Saved orbit camera is not finite");
        if (o[3] < .1f)
            throw Error("Saved orbit distance is outside finite bounds");
        s.free.pitch = o[0];
        s.free.yaw = o[1];
        s.orbitRoll = o[2];
        s.orbitDistance = o[3];
    }
    alpha::VisitViewmodelControls(
        s.viewmodel,
        [&](const char *key, bool &value) {
            auto it = settings.additional_fields.find(key);
            if (it != settings.additional_fields.end())
            {
                if (it->second == "true")
                    value = true;
                else if (it->second == "false")
                    value = false;
            }
        },
        [&](const char *key, auto &value, auto minimum, auto maximum) {
            auto it = settings.additional_fields.find(key);
            if (it == settings.additional_fields.end())
                return;
            std::istringstream input(it->second);
            double raw;
            std::string extra;
            if (!(input >> raw) || (input >> extra) || !std::isfinite(raw))
                throw Error("Saved viewmodel field is not a finite number");
            value = static_cast<std::remove_reference_t<decltype(value)>>(
                std::clamp(raw, double(minimum), double(maximum)));
        });
    s.updateEye();
}
}
