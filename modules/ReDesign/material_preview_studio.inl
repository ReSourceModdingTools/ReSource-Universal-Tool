// Live studio view over the material preview service. Included at the end of material_preview.cpp.
namespace rsr
{
MaterialPreviewStudio material_preview_studio(const char *id, const MaterialPreviewRequest &request,
                                              const studio_render::View &camera, unsigned width, unsigned height,
                                              unsigned styles)
{
    MaterialPreviewStudio result;
    material_preview_tick();
    auto &s = service();
    const int frame = ImGui::GetFrameCount();
    char key[32];
    std::snprintf(key, sizeof key, "studio:%08x", unsigned(ImGui::GetID(id)));
    std::shared_ptr<LiveView> view;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(s.mu);
        generation = s.generation;
        if (s.awake)
        {
            auto &v = s.live_views[key];
            if (!v)
                v = std::make_shared<LiveView>();
            v->last_frame = frame;
            view = v;
        }
    }
    if (!view || !s.gpu)
    { // hibernated (ReBuild active) or no device
        result.pending = true;
        return result;
    }
    MaterialPreviewRequest r = request;
    r.full_mips = true;
    r.side = 0;
    r.studio = 0;
    std::uint64_t sig = live_mix(1469598103934665603ull, material_preview_key(r));
    for (const double f : {camera.yaw, camera.pitch, camera.zoom, camera.light})
        sig = live_mix(sig, live_bits(float(f)));
    sig = live_mix(live_mix(live_mix(sig, width), height), generation);
    try
    {
        sig = live_mix(sig, studio_render::rig()->revision);
        if (sig != view->signature)
        {
            view->signature = sig;
            view->studio_ready = 0;
            view->error.clear();
        }
        if ((view->studio_ready & styles) != styles && view->error.empty())
        {
            StudioParams p;
            p.view = camera;
            p.width = std::max(1u, width);
            p.height = std::max(1u, height);
            p.styles = styles;
            p.images = &view->studio;
            p.drawn = view->studio_ready & styles;
            Job job;
            job.req = r;
            job.studio = &p;
            std::string error;
            const auto before = p.drawn;
            const auto step = render_job(s, job, false, error);
            view->studio_ready |= p.drawn;
            if (p.drawn != before || step == Step::Done)
            {
                view->projection = p.projection;
                view->name = job.name;
                if (p.drawn & studio_render::Textured)
                {
                    view->untextured = p.untextured;
                    view->untextured_reason = p.untextured_reason;
                }
            }
            if (step == Step::Failed)
                view->error = error.empty() ? "Preview failed" : error;
            else if (step == Step::Retry)
                result.pending = true;
            retain_large_bindings(s, job.binding_keys);
        }
    }
    catch (const std::exception &e)
    {
        view->error = e.what();
    }
    result.error = view->error;
    result.name = view->name;
    result.ready = view->studio_ready;
    result.untextured = view->untextured;
    result.untextured_reason = view->untextured_reason;
    result.projection = view->projection;
    for (size_t i = 0; i < kStudioStyles.size(); ++i)
        if (result.ready & kStudioStyles[i])
        {
            auto *srv = view->studio[i].view.Get();
            live_keep(srv);
            result.images[i] = ImTextureRef(ImTextureID(reinterpret_cast<std::uintptr_t>(srv)));
        }
    return result;
}
}
