// Studio images of a preview job (engine/studio_render.hpp). Included by material_preview.cpp before render_job.
struct StudioParams
{
    studio_render::View view;
    unsigned width = 0, height = 0, styles = 0;
    std::array<studio_render::Image, 3> *images = nullptr;
    // Results.
    unsigned drawn = 0, untextured = 0;
    std::string untextured_reason;
    studio_render::Projection projection;
};
constexpr std::array<studio_render::Style, 3> kStudioStyles{studio_render::Textured, studio_render::Wire,
                                                            studio_render::Clay};
std::string studio_identity(unsigned style)
{
    std::uint64_t revision = 0;
    try
    {
        revision = studio_render::rig()->revision;
    }
    catch (const std::exception &)
    { // the render reports it
    }
    return ":studio:" + std::to_string(style) + ":" + std::to_string(revision);
}
// Outline of the studio meshes, for the camera fit (both rest on the floor around the z axis).
std::vector<float> studio_shape_points(const MaterialPreviewRequest &r)
{
    std::vector<float> out;
    if (r.shape == MaterialPreviewShape::Cube)
    {
        for (int i = 0; i < 8; ++i)
            out.insert(out.end(), {float(i & 1 ? kCubeHalf : -kCubeHalf), float(i & 2 ? kCubeHalf : -kCubeHalf),
                                   float(i & 4 ? kCubeHalf * 2 : 0)});
        return out;
    }
    constexpr int kRings = 32;
    for (int y = 0; y <= kRings; ++y)
        for (int x = 0; x < kRings * 2; ++x)
        {
            const double a = 3.14159265358979 * y / kRings, b = 3.14159265358979 * x / kRings;
            out.insert(out.end(), {float(std::sin(a) * std::cos(b) * kSphereRadius),
                                   float(std::sin(a) * std::sin(b) * kSphereRadius),
                                   float((1 - std::cos(a)) * kSphereRadius)});
        }
    return out;
}
Step studio_job(Service &s, Gpu &g, Job &job, const Mesh &mesh, const std::vector<ModelRange> &ranges,
                const std::vector<std::shared_ptr<BindingEntry>> &entries,
                const std::shared_ptr<const ModelMesh> &model, bool waiting, bool blocking,
                const std::string &material_error, const SurfaceViews &loose, std::string &error)
{
    if (job.req.program || job.req.layer)
    {
        error = "The studio view draws game materials and loose textures";
        return Step::Failed;
    }
    auto &ctx = *g.context.Get();
    StudioParams still;
    std::array<studio_render::Image, 3> still_images;
    if (!job.studio)
    {
        still.width = still.height = std::max(1u, job.req.side);
        still.styles = job.req.studio;
        still.images = &still_images;
    }
    StudioParams &p = job.studio ? *job.studio : still;
    if (!job.studio && waiting && (p.styles & studio_render::Textured))
        return Step::Retry;
    // The textured image waits until every mip it samples is resident.
    bool textured = (p.styles & studio_render::Textured) && !waiting;
    if (textured && tex_stream::active())
    {
        const unsigned limit = request_limit(job.req);
        for (const auto &e : entries)
            if (e)
                tex_stream::request_binding(e->binding, limit ? limit : 0xFFFFFFFFu);
        if (!tex_stream::settled())
        {
            if (blocking)
                tex_stream::frame_tick();
            textured = false;
        }
    }
    const unsigned wanted = p.styles & ~(textured ? 0u : unsigned(studio_render::Textured));
    if (!job.studio && wanted != p.styles)
        return Step::Retry;
    const auto rig = studio_render::rig();
    if (!g.studio_renderer)
    {
        if (!g.studio_start.valid())
            g.studio_start = std::async(std::launch::async, [device = g.device] {
                return std::make_unique<studio_render::Renderer>(device.Get());
            });
        if (!blocking && g.studio_start.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return Step::Retry;
        g.studio_renderer = g.studio_start.get();
    }
    const auto shape = model ? std::vector<float>{} : studio_shape_points(job.req);
    p.projection = studio_render::fit(model ? std::span<const float>(model->points) : std::span<const float>(shape), *rig,
                                      p.view, p.width, p.height);
    p.untextured = 0;
    p.untextured_reason.clear();
    studio_render::Surface surface;
    if (const auto *f = job.req.surface.get())
    {
        surface = {loose.srv[kSurfaceAlbedo].Get(),   loose.srv[kSurfaceNormal].Get(), loose.srv[kSurfaceGloss].Get(),
                   loose.srv[kSurfaceSpecular].Get(), loose.srv[kSurfaceAo].Get(),     loose.srv[kSurfaceEmissive].Get(),
                   {f->tint[0], f->tint[1], f->tint[2]}, f->gloss_scale, f->flat};
    }
    std::vector<studio_render::Range> draws;
    for (size_t i = 0; i < ranges.size(); ++i)
    {
        const auto *binding = entries[i] && textured ? &entries[i]->binding : nullptr;
        draws.push_back({ranges[i].first, ranges[i].count, binding, job.req.surface ? &surface : nullptr});
        if (textured && !binding && !job.req.surface)
            ++p.untextured;
    }
    if (p.untextured)
        p.untextured_reason = material_error;
    ComPtr<ID3D11RenderTargetView> saved_rtv;
    ComPtr<ID3D11DepthStencilView> saved_dsv;
    ctx.OMGetRenderTargets(1, &saved_rtv, &saved_dsv);
    UINT saved_vp_count = 1;
    D3D11_VIEWPORT saved_vp{};
    ctx.RSGetViewports(&saved_vp_count, &saved_vp);
    struct RestoreOnExit
    {
        ID3D11DeviceContext &ctx;
        ID3D11RenderTargetView *rtv;
        ID3D11DepthStencilView *dsv;
        const D3D11_VIEWPORT *vp;
        ~RestoreOnExit()
        {
            ID3D11ShaderResourceView *none[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
            ctx.PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, none);
            ctx.OMSetRenderTargets(1, &rtv, dsv);
            if (vp)
                ctx.RSSetViewports(1, vp);
            ctx.OMSetBlendState(nullptr, nullptr, 0xffffffff);
            ctx.OMSetDepthStencilState(nullptr, 0);
        }
    } restore{ctx, saved_rtv.Get(), saved_dsv.Get(), saved_vp_count ? &saved_vp : nullptr};
    const studio_render::Geometry geometry{mesh.vertices.Get(), UINT(sizeof(V)), UINT(offsetof(V, p)),
                                           UINT(offsetof(V, n)), UINT(offsetof(V, uv))};
    for (size_t i = 0; i < kStudioStyles.size(); ++i)
        if ((wanted & kStudioStyles[i]) && !(p.drawn & kStudioStyles[i]))
        {
            g.studio_renderer->draw(&ctx, *rig, p.projection, geometry, draws, kStudioStyles[i], (*p.images)[i]);
            p.drawn |= kStudioStyles[i];
            ++s.renders;
        }
    g.native->engine().invalidate();
    if (model) // callers project model-space points
        for (int k = 0; k < 3; ++k)
            p.projection.centre[size_t(k)] += model->origin[size_t(k)];
    if (job.studio)
        return p.drawn == p.styles ? Step::Done : Step::Retry;
    for (size_t i = 0; i < kStudioStyles.size(); ++i)
        if (p.drawn & kStudioStyles[i])
        {
            D3D11_TEXTURE2D_DESC d{};
            still_images[i].texture->GetDesc(&d);
            d.Usage = D3D11_USAGE_STAGING;
            d.BindFlags = 0;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            job.staging.Reset();
            hr_check(g.device->CreateTexture2D(&d, nullptr, &job.staging), "Create studio readback");
            ctx.CopyResource(job.staging.Get(), still_images[i].texture.Get());
            job.readback = true;
            return Step::Done;
        }
    error = "No studio style was asked for";
    return Step::Failed;
}
