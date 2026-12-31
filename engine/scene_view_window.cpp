#include "scene_view_internal.hpp"
#include "engine/scene_effect_models.hpp"
// Split from scene_view.cpp (build speed); see scene_view_internal.hpp.
namespace rsr::scene_detail
{
void State::advance()
    {
        /* ReBuild hibernation: no animation, camera or redraw work while ReBuild is the active module. */
        if (!options.offscreen && rsr::ui::hibernate::rebuild_active())
        {
            tick = std::chrono::steady_clock::now();
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - tick).count();
        tick = now;
        effectActivity(now);
        if (status.effect_sleeping)
            return;
        if (program && effectEfficiency.enabled && dt > effectEfficiency.max_step_seconds)
        {
            dt = effectEfficiency.max_step_seconds;
            ++status.effect_clock_clamps;
        }
        if (!options.offscreen && !IsWindowVisible(window))
            return;
        if (!options.offscreen && GetFocus() == window && status.camera == SceneCameraMode::free_roam)
        {
            const float boost = keys[VK_SHIFT] ? 4.f : 1.f;
            const float speed = free.speed;
            free.speed = std::min(1000.f, speed * boost);
            free.Move(float(int(keys['W']) - int(keys['S'])), float(int(keys['D']) - int(keys['A'])),
                      float(int(keys['Q']) - int(keys['E'])), float(dt));
            free.speed = speed;
            updateEye();
        }
        if (status.ready && status.playing && !model)
        {
            status.time += dt;
            if (status.time >= status.window)
            {
                if (status.loop && status.window > 0)
                {
                    status.time = std::fmod(status.time, status.window);
                    epoch();
                }
                else
                {
                    status.time = status.window;
                    status.playing = false;
                }
            }
            captions();
        }
        InvalidateRect(window, nullptr, FALSE);
    }
SceneReadback State::draw(bool capture)
    {
        effectActivity(std::chrono::steady_clock::now());
        if (!capture && program && effectEfficiency.enabled)
        {
            if (status.effect_sleeping)
            {
                ++status.effect_skipped_frames;
                return {};
            }
            if (status.effect_throttled && effectEvaluation.time_since_epoch().count() != 0 &&
                std::chrono::duration<double>(std::chrono::steady_clock::now() - effectEvaluation).count() <
                    1. / effectEfficiency.throttled_hz)
            {
                ++status.effect_skipped_frames;
                return {};
            }
        }
        SceneReadback result;
        if (!device || !target || !status.width || !status.height)
            return result;
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration<double>(now - lastRender).count();
        const auto frameSeconds =
            float(program && effectEfficiency.enabled ? std::min(elapsed, double(effectEfficiency.max_step_seconds))
                                                      : elapsed);
        lastRender = now;
        context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView *empty[8]{};
        context->PSSetShaderResources(0, 8, empty);
        post.Ensure(device.Get(), context.Get(), status.width, status.height);
        depth.Ensure(device.Get(), status.width, status.height);
        context->ClearDepthStencilView(depth.writeView.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        auto *hdr = post.SceneRTV();
        context->OMSetRenderTargets(1, &hdr, depth.readOnlyView.Get());
        context->ClearRenderTargetView(hdr, background);
        if (still && still->checks)
        {
            ComPtr<ID3D11DeviceContext1> context1;
            hr(context.As(&context1), "Scene backdrop needs Direct3D 11.1");
            std::vector<D3D11_RECT> squares;
            const auto edge = [&](unsigned i) { return LONG(std::uint64_t(status.height) * i / still->checks); };
            const unsigned across = unsigned(std::uint64_t(status.width) * still->checks / status.height) + 1;
            for (unsigned y = 0; y < still->checks; ++y)
                for (unsigned x = y % 2; x < across; x += 2)
                    if (edge(x) < LONG(status.width))
                        squares.push_back({edge(x), edge(y), std::min(edge(x + 1), LONG(status.width)), edge(y + 1)});
            const float bright[4]{background[0] * 16, background[1] * 16, background[2] * 16, background[3]};
            context1->ClearView(hdr, bright, squares.data(), UINT(squares.size()));
        }
        D3D11_VIEWPORT viewport{0, 0, float(status.width), float(status.height), 0, 1};
        context->RSSetViewports(1, &viewport);
        updateEye();
        const XMVECTOR eye = XMVectorSet(status.eye[0], status.eye[1], status.eye[2], 1),
                       forward = XMVectorSet(status.forward[0], status.forward[1], status.forward[2], 0);
        const auto right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), forward));
        auto up = XMVector3Cross(forward, right);
        if (status.camera == SceneCameraMode::orbit && orbitRoll != 0)
            up = XMVector3Rotate(up, XMQuaternionRotationAxis(forward, orbitRoll));
        else if (status.camera == SceneCameraMode::free_roam && poseRoll != 0)
            up = XMVector3Rotate(up, XMQuaternionRotationAxis(forward, poseRoll));
        auto view = XMMatrixLookToLH(eye, forward, up);
        bool firstPerson = false;
        auto modelOffset = XMVectorZero();
        float frameWidth = float(status.width), frameHeight = float(status.height);
        /* The camera bone of the shown model, or of the first actor an effect is shown with. */
        const auto cameraBone = [](const std::vector<PreviewBone> &bones) {
            for (const auto *name : {"jx_c_camera", "jx_c_pov"})
                for (size_t i = 0; i < bones.size(); ++i)
                    if (_stricmp(bones[i].name.c_str(), name) == 0)
                        return int(i);
            return -1;
        };
        const bool holds = !model && program && !actors.empty() && actors.front().model;
        if ((model || holds) && viewmodel.firstPerson)
        {
            std::optional<XMMATRIX> cameraWorld;
            if (model)
            {
                refreshAdsMotion();
                if (diagnostics.bones.size() != model->bones.size())
                    updateDiagnostics();
                if (const int camera = cameraBone(model->bones); camera >= 0)
                {
                    std::vector<bool> valid;
                    auto worlds = alpha::PreviewDebug::BoneWorld(diagnostics.bones, valid);
                    if (valid[camera])
                        cameraWorld = worlds[camera];
                }
            }
            else if (const int camera = cameraBone(actors.front().model->bones); camera >= 0)
            {
                /* The actor stands at the origin of its own placement: palette (placement and pose) after the bind pose. */
                const auto matrix = [](const PreviewMatrix &m) {
                    return XMMatrixSet(m[0], m[4], m[8], 0, m[1], m[5], m[9], 0, m[2], m[6], m[10], 0, m[3], m[7], m[11], 1);
                };
                const auto &actor = actors.front();
                cameraWorld = matrix(actor.model->bones[size_t(camera)].world) *
                              matrix(size_t(camera) < actor.palette.size() ? actor.palette[size_t(camera)] : actor.world);
            }
            {
                if (cameraWorld)
                {
                    const auto &world = *cameraWorld;
                    view = XMMatrixLookToLH(world.r[3], XMVector3Normalize(world.r[1]), XMVector3Normalize(world.r[2]));
                    firstPerson = true;
                    if (viewmodel.widescreenFrame)
                    {
                        frameWidth = std::min(frameWidth, frameHeight * (16.f / 9.f));
                        frameHeight = frameWidth * (9.f / 16.f);
                    }
                    if (viewmodel.gameHipFireProjection)
                    {
                        float v[3];
                        alpha::CurrentOffset(viewmodel, alpha::CurrentAdsFraction(viewmodel), v);
                        modelOffset =
                            XMVector3TransformNormal(XMVectorSet(v[0], v[2], v[1], 0), XMMatrixInverse(nullptr, view));
                    }
                }
            }
        }
        /* Source-space draws (model, skeleton overlay) use sourceView; the first-person camera bone is already Source
         * space. */
        const XMMATRIX sourceView = firstPerson ? view : SourceToPreview() * view;
        if (firstPerson)
            view = SourceToPreview() * view;
        D3D11_VIEWPORT modelViewport{
            (status.width - frameWidth) * .5f, (status.height - frameHeight) * .5f, frameWidth, frameHeight, 0, 1};
        context->RSSetViewports(1, &modelViewport);
        overlayOffset = {modelViewport.TopLeftX, modelViewport.TopLeftY};
        overlaySize = {frameWidth, frameHeight};
        XMFLOAT3 offset;
        XMStoreFloat3(&offset, modelOffset);
        diagnostics.viewmodelOffset = {offset.x, offset.y, offset.z};
        const float nearPlane = firstPerson ? .01f : .1f;
        float verticalAngle =
            !firstPerson && status.camera == SceneCameraMode::free_roam && poseFov > 0 ? poseFov : XM_PI / 3;
        if (firstPerson)
        {
            verticalAngle =
                XMConvertToRadians(std::clamp(viewmodel.gameHipFireProjection ? alpha::CurrentGameProjection(viewmodel)
                                                                              : float(viewmodel.verticalFov),
                                              30.f, 120.f));
            int convention = viewmodel.gameHipFireProjection ? 1 : viewmodel.fovConvention;
            if (convention != 0)
                verticalAngle =
                    2 * std::atan(std::tan(verticalAngle * .5f) / (convention == 1   ? 4.f / 3.f
                                                                   : convention == 3 ? 16.f / 9.f
                                                                                     : frameWidth / frameHeight));
        }
        XMFLOAT4X4 projection{};
        projection._22 = 1.f / std::tan(verticalAngle * .5f);
        projection._11 = projection._22 * frameHeight / frameWidth;
        projection._34 = 1;
        projection._43 = nearPlane;
        XMFLOAT4X4 matrix, alternate;
        XMStoreFloat4x4(&matrix, XMMatrixTranslationFromVector(modelOffset) * view * XMLoadFloat4x4(&projection));
        XMFLOAT4X4 modelMatrix;
        XMStoreFloat4x4(&modelMatrix,
                        XMMatrixTranslationFromVector(modelOffset) * sourceView * XMLoadFloat4x4(&projection));
        XMStoreFloat4x4(&overlayView, sourceView);
        overlayProjection = projection;
        const auto alt = EfctAlternateView::Projection(projection, {}, nearPlane);
        XMStoreFloat4x4(&alternate, view * XMLoadFloat4x4(&alt));
        if (showGrid && status.ready && !firstPerson)
        {
            XMFLOAT4X4
            gridMatrix; // Unit cells are scaled to a power of 2 that follows the viewing distance, centred on the orbit
                        // point (or below the free camera).
            const bool orbiting = status.camera == SceneCameraMode::orbit;
            const float x = orbiting ? center[0] : status.eye[0], z = orbiting ? center[2] : status.eye[2];
            const float reach = std::max(std::abs(status.eye[1]), orbiting                ? orbitDistance
                                                                  : info.fit_distance > 0 ? info.fit_distance
                                                                                          : 25.f),
                        step = std::exp2(std::floor(std::log2(reach / 8)));
            XMStoreFloat4x4(&gridMatrix,
                            XMMatrixScaling(step, 1, step) *
                                XMMatrixTranslation(std::round(x / step) * step, 0, std::round(z / step) * step) *
                                view * XMLoadFloat4x4(&projection));
            grid.draw(device.Get(), context.Get(), gridMatrix, status.eye[1] > 0);
        }
        if (effectLoader)
            effectLoader->adopt(*this);
        // Models still loading need no light: what the light needs is made with them.
        const bool effectDrawsModels =
            program && efct_program_draws_models(*program) && (!backgroundLoading || !effectModels.empty());
        if (status.ready && ((model && modelGpu) || !actors.empty() || world || effectDrawsModels))
        {
            updateEnvironment();
            if (!lightConstants)
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = sizeof(SceneLightConstants);
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                hr(device->CreateBuffer(&desc, nullptr, &lightConstants), "Scene lighting constant allocation failed");
            }
            SceneLightConstants lights{};
            XMFLOAT3 camera;
            XMStoreFloat3(&camera, XMMatrixInverse(nullptr, sourceView).r[3] - modelOffset);
            lights.eye[0] = camera.x;
            lights.eye[1] = camera.y;
            lights.eye[2] = camera.z;
            for (int i = 0; i < 3; ++i)
            {
                lights.direction[i] = lighting.keyDirection[i];
                lights.key[i] = lighting.keyColor[i] * lighting.keyIntensity;
                lights.ambient[i] = lighting.ambientColor[i] * lighting.ambient;
            }
            lights.direction[3] = lighting.fillIntensity;
            lights.environment[0] = lighting.reflections ? lighting.reflectionStrength : 0;
            /* A cubemap of a loaded package wins. Without one the model stands in the preview studio, its key side
               turned to the scene's key light. Everything here is Source space, Z up. */
            const auto toStudio =
                preview_studio::orientation_for_key(lighting.keyDirection[0], lighting.keyDirection[1]);
            auto *studio = gameEnvironment.GetSRV() ? nullptr : studioCube.get(device.Get(), context.Get(), toStudio);
            if (!gameEnvironment.GetSRV() && !studio && environmentError.empty())
                environmentError = studioCube.last_error();
            lights.environment[1] = gameEnvironment.GetSRV() ? float(gameEnvironment.mips - 1)
                                    : studio                 ? float(preview_studio::cube_mips - 1)
                                                             : 6.f;
            context->UpdateSubresource(lightConstants.Get(), 0, nullptr, &lights, 0, 0);
            context->PSSetConstantBuffers(2, 1, lightConstants.GetAddressOf());
            auto *environment = gameEnvironment.GetSRV() ? gameEnvironment.GetSRV()
                                : studio                 ? studio
                                                         : post.Environment();
            context->PSSetShaderResources(4, 1, &environment);
            auto *environmentSampler = post.EnvironmentSampler();
            context->PSSetSamplers(1, 1, &environmentSampler);
            materialFrame = {};
            materialFrame.time =
                capture_material_time() >= 0
                    ? capture_material_time()
                    : std::chrono::duration<double>(std::chrono::steady_clock::now() - materialEpoch).count();
            materialFrame.reference = modelMatrix;
            XMStoreFloat4x4(&materialFrame.inverseReference, XMMatrixInverse(nullptr, XMLoadFloat4x4(&modelMatrix)));
            materialFrame.lights = lightConstants.Get();
            materialFrame.environment = environment;
            materialFrame.environmentSampler = environmentSampler;
            // Game pixel shaders (ReBuild's native path) for every drawn material that has one: same camera,
            // key/ambient light and game reflection cube as the editor shader.
            bool native = (model && modelGpu && hasNative(modelGpu->materials)) ||
                          (companion && companionGpu && hasNative(companionGpu->materials));
            for (const auto &actor : actors)
                native = native || (actor.visible && actor.gpu && hasNative(actor.gpu->materials));
            if (world)
                for (const auto &chunk : world->chunks)
                    native = native || hasNative(chunk.gpu->materials);
            /* effect models resolve their materials lazily while drawing, so an effect that draws models keeps the game
             * pass ready */
            native = native || effectDrawsModels;
            if (native)
                ensureNative();
            if (native && nativeStages)
            {
                map::NativeFrame nf;
                for (int i = 0; i < 3; ++i)
                {
                    nf.camera_origin[i] = lights.eye[i];
                    /* Game shaders take engine radiance, not the studio shader's light scale: the default scene
                       lights map onto the shared engine default (as the material previews and the map editor
                       light them), or in the studio onto the studio's own, and every change to key or ambient scales
                       from there. */
                    const bool inStudio = lighting.reflections && studio;
                    const float sun = inStudio ? preview_studio::key_color : map::kNativeDefaultSun;
                    const float sky = inStudio ? preview_studio::studio_ambient().mean[i] : map::kNativeDefaultSky;
                    nf.sun_color[i] = lights.key[i] * (sun / SceneLighting{}.key_intensity);
                    nf.sky_color[i] = lights.ambient[i] * (sky / SceneLighting{}.ambient);
                }
                const XMVECTOR sun = XMVector3Normalize(
                    XMVectorSet(lighting.keyDirection[0], lighting.keyDirection[1], lighting.keyDirection[2], 0));
                nf.sun_direction[0] = XMVectorGetX(sun);
                nf.sun_direction[1] = XMVectorGetY(sun);
                nf.sun_direction[2] = XMVectorGetZ(sun);
                nf.render_target_size[0] = float(status.width);
                nf.render_target_size[1] = float(status.height);
                nf.z_near = nearPlane;
                nf.z_far = 0;
                nf.time = float(materialFrame.time);
                if (lighting.reflections)
                {
                    nf.environment_cube = studio ? studio : gameEnvironment.GetSRV();
                    if (studio)
                        preview_studio::ambient_gradient(toStudio, nf.sky_color, nf.ambient_gradient);
                }
                /* The game shaders have 1 sun and an ambient with a gradient, no 2nd light: the fill light goes into
                   that ambient as the first 2 terms of its cosine lobe (1/4 even, 1/2 along the light). Like key and
                   ambient it counts from the default, and it never takes away more light than there is. */
                const float fillDirection[3]{.74f, .21f, -.64f}; // unit length, as in the editor's own shader
                for (int i = 0; i < 3; ++i)
                {
                    const float sky = lighting.reflections && studio ? preview_studio::studio_ambient().mean[i]
                                                                     : map::kNativeDefaultSky;
                    const float fill =
                        std::max((lighting.fillIntensity - SceneLighting{}.fill_intensity) * sky / SceneLighting{}.ambient,
                                 -nf.sky_color[i] / .75f);
                    nf.sky_color[i] += fill * .25f;
                    for (int axis = 0; axis < 3; ++axis)
                        nf.ambient_gradient[i][axis] += fill * .5f * fillDirection[axis];
                }
                nativeEngine->update(context.Get(), nf);
                nativeStages->update(context.Get(), nf);
                materialFrame.stages = nativeStages.get();
                materialFrame.engine = nativeEngine.get();
                materialFrame.layout = nativeLayout.Get();
                materialFrame.selected = nativeSelected.Get();
            }
        }
        if (model && modelGpu && status.ready)
        {
            context->OMSetRenderTargets(1, &hdr, depth.writeView.Get());
            status.model_triangles = modelGpu->draw(context.Get(), *model, modelMatrix, status.model_lod,
                                                    status.model_skin, bodies, showBones, &materialFrame);
            if (companion && companionGpu)
                status.model_triangles +=
                    companionGpu->draw(context.Get(), *companion, modelMatrix, 0, companionSkin, {}, showBones,
                                       &materialFrame);
        }
        /* Static world geometry is Source space like the actors' palettes, so it shares the Source camera matrix. */
        if (!model && status.ready && (world || !actors.empty()))
            status.model_triangles = 0;
        if (status.ready && world)
        {
            context->OMSetRenderTargets(1, &hdr, depth.writeView.Get());
            for (const auto &chunk : world->chunks)
                status.model_triangles +=
                    chunk.gpu->draw(context.Get(), chunk.model, modelMatrix, 0, 0, {}, false, &materialFrame);
        }
        /* Scene actors: world placement and pose live in each palette (set_scene_actor_pose), so they share the Source
         * camera matrix. */
        if (status.ready && !actors.empty())
        {
            context->OMSetRenderTargets(1, &hdr, depth.writeView.Get());
            for (auto &actor : actors)
                if (actor.visible)
                    status.model_triangles += actor.gpu->draw(context.Get(), *actor.model, modelMatrix, actor.lod, 0,
                                                              {}, false, &materialFrame);
        }
        setCompiling(materialFrame.stages && materialFrame.stages->pending());
        if (program && status.ready)
        {
            effectEvaluation = std::chrono::steady_clock::now();
            ++status.effect_evaluations;
            EfctRenderOptions renderOptions;
            renderOptions.placeholder_materials = !still;
            renderOptions.skip_unresolved_materials = bool(still);
            if (still)
            {
                renderOptions.other_points = still->other_points;
                renderOptions.velocity = still->velocity;
            }
            renderOptions.time = status.time;
            renderOptions.seed = seed;
            renderOptions.lighting = particleLighting;
            renderOptions.size = sizeScale;
            renderOptions.brightness = still ? brightness * still->brightness : brightness;
            renderOptions.tint = visualizationTint;
            renderOptions.control_points = controlPoints;
            renderOptions.source_revision = status.source_guid;
            renderOptions.visibility_epoch = status.visibility_epoch;
            renderOptions.camera_source = std::array<float, 3>{status.eye[0], status.eye[2], status.eye[1]};
            renderOptions.camera_forward_source =
                std::array<float, 3>{status.forward[0], status.forward[2], status.forward[1]};
            ensureEffectTextures();
            renderOptions.glow_texture = efctGlow;
            renderOptions.strip_texture = efctStrip;
            {
                const XMMATRIX sourceToPreview = SourceToPreview();
                XMFLOAT4X4 toView, toClip;
                XMStoreFloat4x4(&toView, sourceToPreview * XMMatrixTranslationFromVector(modelOffset) * view);
                XMStoreFloat4x4(&toClip, sourceToPreview * XMLoadFloat4x4(&matrix));
                renderOptions.has_view = true;
                for (int row = 0; row < 4; ++row)
                    for (int column = 0; column < 4; ++column)
                    {
                        renderOptions.world_to_view[size_t(row * 4 + column)] = toView.m[column][row];
                        renderOptions.world_to_clip[size_t(row * 4 + column)] = toClip.m[column][row];
                    }
                renderOptions.screen_width = frameWidth;
                renderOptions.screen_height = frameHeight;
                renderOptions.fov_degrees =
                    XMConvertToDegrees(2 * std::atan(std::tan(verticalAngle * .5f) * frameWidth / frameHeight));
            }
            const auto frame = make_efct_render_frame(*program, bindings, renderOptions);
            status.live_particles = frame.live_particles;
            status.geometry_candidates = 0;
            for (const auto &batch : frame.snapshot.batches)
                if (!batch.suppressDraw)
                    status.geometry_candidates += batch.sprites.size() + batch.trails.size();
            if (!frame.extra.models.empty())
            {
                context->OMSetRenderTargets(1, &hdr, depth.writeView.Get());
                status.model_triangles =
                    drawEffectModels(loadedEffectModels(frame.extra.models), XMLoadFloat4x4(&matrix));
                setCompiling(nativeCompiling || (effectLoading && effectLoading->load()));
                context->OMSetRenderTargets(1, &hdr, depth.readOnlyView.Get());
            }
            XMFLOAT3 r, u;
            XMStoreFloat3(&r, right);
            XMStoreFloat3(&u, up);
            const EfctPreviewGeometry::Basis basis{{r.x, r.y, r.z}, {u.x, u.y, u.z}};
            const EfctPreviewDraw::DepthInput depthInput{depth.srv.Get(), projection._33, projection._43};
            renderer.assumeVisible = bool(still);
            renderer.Draw(device.Get(), context.Get(), frame.snapshot, basis, matrix, true, &depthInput, &status.eye,
                          &alternate, &status.forward, frameSeconds);
        }
        post.Finish(context.Get(), target.Get(), lighting, background[3] < 1 ? depth.srv.Get() : nullptr);
        if (capture)
        {
            D3D11_TEXTURE2D_DESC desc{};
            back->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> copy;
            hr(device->CreateTexture2D(&desc, nullptr, &copy), "Scene readback allocation failed");
            context->CopyResource(copy.Get(), back.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Scene readback failed");
            result.width = status.width;
            result.height = status.height;
            result.rgba.resize(size_t(result.width) * result.height * 4);
            for (UINT row = 0; row < result.height; ++row)
                std::memcpy(result.rgba.data() + size_t(row) * result.width * 4,
                            static_cast<const uint8_t *>(mapped.pData) + size_t(row) * mapped.RowPitch,
                            size_t(result.width) * 4);
            context->Unmap(copy.Get(), 0);
        }
        if (!options.offscreen)
            hr(swap->Present(0, 0), "Scene presentation failed");
        ++status.frames;
        if (debug)
        {
            status.debug_errors = 0;
            const auto count = debug->GetNumStoredMessagesAllowedByRetrievalFilter();
            for (UINT64 i = 0; i < count; ++i)
            {
                SIZE_T n = 0;
                debug->GetMessage(i, nullptr, &n);
                std::vector<uint8_t> bytes(n);
                auto *message = reinterpret_cast<D3D11_MESSAGE *>(bytes.data());
                if (SUCCEEDED(debug->GetMessage(i, message, &n)) &&
                    (message->Severity == D3D11_MESSAGE_SEVERITY_CORRUPTION ||
                     message->Severity == D3D11_MESSAGE_SEVERITY_ERROR))
                    ++status.debug_errors;
            }
        }
        return result;
    }
State &get(HWND window)
{
    auto *state = reinterpret_cast<State *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state || state->thread != GetCurrentThreadId())
        throw Error("Scene control must be accessed on its owning window thread");
    return *state;
}
std::mutex &views_mutex()
{
    static std::mutex m;
    return m;
}
std::vector<HWND> &windowed_views()
{
    static std::vector<HWND> v;
    return v;
}
std::atomic<unsigned> parked_timers{0};
thread_local char creationError[320]{};
void creation_failure(const char *reason, DWORD code) noexcept
{
    if (code)
        std::snprintf(creationError, sizeof creationError, "%s (Win32 %lu). Retrying...", reason, code);
    else
        std::snprintf(creationError, sizeof creationError, "%.290s. Retrying...", reason);
}
LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto *s = reinterpret_cast<State *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        try
        {
            const auto *create = reinterpret_cast<const CREATESTRUCTW *>(l);
            const auto *options = static_cast<const SceneCreateOptions *>(create->lpCreateParams);
            auto state = std::make_unique<State>(options ? *options : SceneCreateOptions{});
            state->window = window;
            SetLastError(0);
            if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state.get())) && GetLastError())
            {
                creation_failure("Cannot attach preview state", GetLastError());
                return FALSE;
            }
            s = state.release();
        }
        catch (...)
        {
            creation_failure("Cannot allocate preview state");
            return FALSE;
        }
    }
    if (message == WM_NCDESTROY)
    {
        {
            std::lock_guard lock(views_mutex());
            auto &v = windowed_views();
            v.erase(std::remove(v.begin(), v.end(), window), v.end());
        }
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        delete s;
        return DefWindowProcW(window, message, w, l);
    }
    if (s)
        try
        {
            switch (message)
            {
            case WM_CREATE:
                s->controls();
                s->initialize();
                if (!s->options.offscreen)
                {
                    std::lock_guard lock(views_mutex());
                    windowed_views().push_back(window);
                    if (rsr::ui::hibernate::rebuild_active())
                    {
                        KillTimer(window, 1);
                        ++parked_timers;
                    }
                }
                return 0;
            case kHibernateMessage:
                if (s->options.offscreen)
                    return 0;
                if (w)
                {
                    if (KillTimer(window, 1))
                        ++parked_timers;
                }
                else if (SetTimer(window, 1, 16, nullptr) && parked_timers)
                    --parked_timers;
                return 0;
            case WM_SIZE:
                s->layout();
                s->resize();
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_TIMER:
                if (w == 1)
                {
                    s->advance();
                    return 0;
                }
                break;
            case WM_SHOWWINDOW:
                s->tick = s->lastRender = std::chrono::steady_clock::now();
                break;
            case WM_PAINT: {
                PAINTSTRUCT p{};
                BeginPaint(window, &p);
                if (!s->status.ready)
                {
                    RECT r{};
                    GetClientRect(window, &r);
                    r.bottom = std::max<LONG>(0, r.bottom - s->toolbarHeight);
                    auto brush = CreateSolidBrush(RGB(18, 20, 26));
                    FillRect(p.hdc, &r, brush);
                    DeleteObject(brush);
                    SetTextColor(p.hdc, RGB(235, 190, 135));
                    SetBkMode(p.hdc, TRANSPARENT);
                    const auto text =
                        wide(s->status.blocker.empty() ? "Select a supported EFCT asset" : s->status.blocker);
                    DrawTextW(p.hdc, text.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
                }
                EndPaint(window, &p);
                if (s->status.ready)
                    s->draw();
                return 0;
            }
            case WM_COMMAND:
                switch (LOWORD(w))
                {
                case Play:
                    s->status.playing = s->status.ready && !s->model && !s->status.playing;
                    s->tick = std::chrono::steady_clock::now();
                    s->captions();
                    break;
                case Restart:
                    s->setTime(0);
                    break;
                case Loop:
                    s->status.loop = SendMessageW(s->loop, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    break;
                case Camera:
                    s->cameraMode(s->status.camera == SceneCameraMode::free_roam ? SceneCameraMode::orbit
                                                                                 : SceneCameraMode::free_roam);
                    break;
                case ResetCamera:
                    s->cameraReset();
                    break;
                case Bloom:
                    s->lighting.bloom = SendMessageW(s->bloom, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    InvalidateRect(window, nullptr, FALSE);
                    break;
                case Lod:
                    if (HIWORD(w) == CBN_SELCHANGE)
                    {
                        const auto index = SendMessageW(s->lodControl, CB_GETCURSEL, 0, 0);
                        set_scene_model_lod(window, uint32_t(SendMessageW(s->lodControl, CB_GETITEMDATA, index, 0)));
                    }
                    break;
                case Skin:
                    if (HIWORD(w) == CBN_SELCHANGE)
                    {
                        const auto index = SendMessageW(s->skinControl, CB_GETCURSEL, 0, 0);
                        set_scene_model_skin(window, uint32_t(index));
                    }
                    break;
                case Bones:
                    set_scene_model_bones(window, SendMessageW(s->bonesControl, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    break;
                }
                return 0;
            case WM_HSCROLL:
                if (reinterpret_cast<HWND>(l) == s->seek)
                {
                    s->setTime(s->status.window * double(SendMessageW(s->seek, TBM_GETPOS, 0, 0)) / 10000);
                    return 0;
                }
                break;
            case WM_KEYDOWN:
                if (w < 256)
                    s->keys[w] = true;
                if (w == VK_SPACE)
                {
                    if (!(l & (LPARAM(1) << 30)))
                    {
                        s->status.playing = s->status.ready && !s->model && !s->status.playing;
                        s->tick = std::chrono::steady_clock::now();
                        s->captions();
                    }
                    return 0;
                }
                if (w == VK_HOME)
                {
                    s->cameraReset();
                    return 0;
                }
                break;
            case WM_KEYUP:
                if (w < 256)
                    s->keys[w] = false;
                break;
            case WM_KILLFOCUS:
                std::fill(std::begin(s->keys), std::end(s->keys), false);
                s->dragging = false;
                if (GetCapture() == window)
                    ReleaseCapture();
                break;
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
                if (GET_Y_LPARAM(l) < int(s->status.height))
                {
                    SetFocus(window);
                    s->dragging = true;
                    s->previous = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    SetCapture(window);
                    return 0;
                }
                break;
            case WM_MOUSEMOVE:
                if (s->dragging && GetCapture() == window)
                {
                    POINT now{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    const bool roam = s->status.camera == SceneCameraMode::free_roam;
                    if (roam && now.x == s->previous.x && now.y == s->previous.y)
                    {
                        SetCursor(nullptr);
                        return 0;
                    }
                    s->free.Look(float(now.x - s->previous.x), float(now.y - s->previous.y));
                    if (roam)
                    {
                        POINT anchor = s->previous;
                        ClientToScreen(window, &anchor);
                        SetCursorPos(anchor.x, anchor.y);
                        SetCursor(nullptr);
                    }
                    else
                        s->previous = now;
                    s->updateEye();
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }
                break;
            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
                s->dragging = false;
                if (GetCapture() == window)
                    ReleaseCapture();
                return 0;
            case WM_CAPTURECHANGED:
                s->dragging = false;
                break;
            case WM_MOUSEWHEEL:
                if (GetFocus() == window)
                {
                    const float factor = std::exp(-float(GET_WHEEL_DELTA_WPARAM(w)) * .001f);
                    if (s->status.camera == SceneCameraMode::orbit)
                        s->orbitDistance =
                            std::clamp(s->orbitDistance * factor, .1f, (std::numeric_limits<float>::max)());
                    else
                        s->free.speed = std::clamp(s->free.speed / factor, .25f, 1000.f);
                    s->updateEye();
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }
                break;
            }
        }
        catch (const std::exception &error)
        {
            if (message == WM_CREATE)
            {
                creation_failure(error.what());
                return -1;
            }
            s->fail(error.what());
            return 0;
        }
        catch (...)
        {
            if (message == WM_CREATE)
            {
                creation_failure("Cannot initialize preview");
                return -1;
            }
            return 0;
        }
    return DefWindowProcW(window, message, w, l);
}
}
