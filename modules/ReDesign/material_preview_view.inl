// Real-time orbit viewport over the material preview service. Included at the end of material_preview.cpp.
namespace rsr
{
namespace
{
// Output textures drawn this frame stay referenced until ImGui's draw data was rendered (start of the next frame),
// even if the service hibernates mid-frame. The hook only drops references and does no preview work.
std::vector<ComPtr<ID3D11ShaderResourceView>> g_live_drawn;
ImGuiID g_live_hook = 0;
ImGuiContext *g_live_hook_context = nullptr;
void live_release_drawn(ImGuiContext *, ImGuiContextHook *)
{
    g_live_drawn.clear();
}
void live_keep(ID3D11ShaderResourceView *srv)
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    if (ctx && g_live_hook_context != ctx)
    {
        ImGuiContextHook h{};
        h.Type = ImGuiContextHookType_NewFramePre;
        h.Callback = &live_release_drawn;
        g_live_hook = ImGui::AddContextHook(ctx, &h);
        g_live_hook_context = ctx;
    }
    g_live_drawn.emplace_back(srv);
}
std::uint64_t live_mix(std::uint64_t h, std::uint64_t v)
{
    return (h ^ v) * 1099511628211ull;
}
std::uint64_t live_bits(float f)
{
    std::uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
// Bindings used by live views stay resident like large previews (most recent first).
void retain_large_bindings(Service &s, const std::vector<std::string> &keys)
{
    std::vector<std::shared_ptr<BindingEntry>> dropped; // released after the lock
    std::lock_guard lock(s.mu);
    for (const auto &b : keys)
    {
        s.large_mru.remove(b);
        s.large_mru.push_front(b);
    }
    while (s.large_mru.size() > kLargeBindings * 8)
    {
        if (auto it = s.bindings.find(s.large_mru.back()); it != s.bindings.end())
        {
            dropped.push_back(std::move(it->second));
            s.bindings.erase(it);
        }
        s.large_mru.pop_back();
    }
}
// The camera can approach the bounding sphere and back off by the same ratio.
constexpr float kFov = 26.f * 3.14159265f / 180.f;
const float kZoomRange = 1.f / (std::sin(kFov * .5f) * 1.02f);
}

MaterialPreviewViewResult material_preview_view(const char *id, const MaterialPreviewRequest &request,
                                                MaterialPreviewOrbit &orbit, float width, float height,
                                                const MaterialPreviewViewOptions &options)
{
    MaterialPreviewViewResult result;
    auto &io = ImGui::GetIO();
    ImGui::PushID(id);
    // Whole-pixel placement and size: the output texel grid matches the screen exactly.
    ImVec2 pos = ImGui::GetCursorScreenPos();
    pos = {std::floor(pos.x + .5f), std::floor(pos.y + .5f)};
    ImGui::SetCursorScreenPos(pos);
    const ImVec2 size{std::max(1.f, std::floor(width)), std::max(1.f, std::floor(height))};
    // The canvas owns its drags (a passive image would let ImGui move the window instead).
    ImGui::InvisibleButton("##material-view", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    result.hovered = ImGui::IsItemHovered();
    result.active = ImGui::IsItemActive();
    const ImGuiID state_id = ImGui::GetItemID();
    // Mouse: dragging the shorter side of the view turns half a revolution.
    const float k = 3.14159265f / std::max(1.f, std::min(size.x, size.y));
    if (result.active)
    {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            orbit.yaw += io.MouseDelta.x * k;
            orbit.pitch = std::clamp(orbit.pitch + io.MouseDelta.y * k, -1.5f, 1.5f);
        }
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right))
            orbit.light += io.MouseDelta.x * k;
    }
    if (result.hovered)
    {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (io.MouseWheel != 0)
            orbit.zoom = std::clamp(orbit.zoom * std::pow(1.1f, io.MouseWheel), 1.f / kZoomRange, kZoomRange);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            orbit = MaterialPreviewOrbit{};
        if (result.active)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    // Render when anything that changes the picture changed.
    material_preview_tick();
    auto &s = service();
    const ImVec2 fb{io.DisplayFramebufferScale.x > 0 ? io.DisplayFramebufferScale.x : 1.f,
                    io.DisplayFramebufferScale.y > 0 ? io.DisplayFramebufferScale.y : 1.f};
    const unsigned pw = unsigned(std::lround(size.x * fb.x)), ph = unsigned(std::lround(size.y * fb.y));
    const int frame = ImGui::GetFrameCount();
    char key[32];
    std::snprintf(key, sizeof key, "view:%08x", unsigned(state_id));
    std::shared_ptr<LiveView> view;
    bool awake = false;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(s.mu);
        awake = s.awake;
        generation = s.generation;
        if (awake)
        {
            auto &v = s.live_views[key];
            if (!v)
                v = std::make_shared<LiveView>();
            v->last_frame = frame;
            view = v;
        }
    }
    if (view && s.gpu)
    {
        MaterialPreviewRequest r = request;
        r.full_mips = true;
        r.side = 0;
        LiveParams lp{orbit, pw, ph, 0.0, options.transparent, &view->targets};
        std::uint64_t sig = live_mix(1469598103934665603ull, material_preview_key(r));
        if (r.program)
        { // designer surfaces that read RutSurfaceInput.time re-render every frame with the UI clock
            bool animated = false;
            {
                std::lock_guard lock(s.mu);
                if (auto it = s.programs.find(program_key(*r.program)); it != s.programs.end())
                    animated = it->second->animated;
            }
            if (animated)
            {
                lp.time = ImGui::GetTime();
                sig = live_mix(sig, std::uint64_t(frame) + 1);
            }
        }
        for (float f : {orbit.yaw, orbit.pitch, orbit.zoom, orbit.light})
            sig = live_mix(sig, live_bits(f));
        sig = live_mix(live_mix(live_mix(live_mix(sig, pw), ph), options.transparent ? 1 : 0), generation);
        if (sig != view->signature || !view->has_image)
        {
            Job job;
            job.req = r;
            job.live = &lp;
            std::string error;
            try
            {
                const auto step = render_job(s, job, false, error);
                if (step == Step::Done)
                {
                    view->signature = sig;
                    view->has_image = true;
                    view->error.clear();
                    view->name = job.name;
                    view->family = job.family;
                }
                else if (step == Step::Failed)
                {
                    view->signature = sig;
                    view->has_image = false;
                    view->error = error.empty() ? "Preview failed" : error;
                }
                else
                    result.pending = true;
            }
            catch (const std::exception &e)
            {
                view->signature = sig;
                view->has_image = false;
                view->error = e.what();
            }
            retain_large_bindings(s, job.binding_keys);
        }
        result.error = view->error;
        result.name = view->name;
        result.family = view->family;
    }
    else
        result.pending = true; // hibernated (ReBuild active) or no device
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 end{pos.x + size.x, pos.y + size.y};
    if (view && view->has_image && view->targets.ldr_srv)
    {
        ID3D11ShaderResourceView *srv = view->targets.ldr_srv.Get();
        live_keep(srv);
        result.ready = true;
        d->AddImage(ImTextureRef(ImTextureID(reinterpret_cast<std::uintptr_t>(srv))), pos, end);
    }
    else if (result.pending)
    {
        const ImVec2 c{(pos.x + end.x) * .5f, (pos.y + end.y) * .5f};
        const float r = std::max(4.f, std::min(size.x, size.y) * .04f);
        const float a = float(std::fmod(ImGui::GetTime() * 4.0, 6.2831853));
        d->PathArcTo(c, r, a, a + 1.9f);
        d->PathStroke(ImGui::GetColorU32(ImGuiCol_TextDisabled), 0, std::max(1.f, r * .18f));
    }
    else if (!result.error.empty())
    {
        const float wrap = std::max(1.f, size.x * .8f);
        const ImVec2 ts = ImGui::CalcTextSize(result.error.c_str(), nullptr, false, wrap);
        d->AddText(nullptr, 0, {std::floor(pos.x + (size.x - ts.x) * .5f), std::floor(pos.y + (size.y - ts.y) * .5f)},
                   ImGui::GetColorU32(ImGuiCol_TextDisabled), result.error.c_str(), nullptr, wrap);
    }
    ImGui::PopID();
    return result;
}
}
