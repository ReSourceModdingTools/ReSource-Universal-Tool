// Pictures ReIgnite shows, all made at run time from the loaded packages: sprite textures of elements, stills of whole
// effects, and the start page's showcase. Included inside EfctEditorWorkspace.
template <class T> using Com = Microsoft::WRL::ComPtr<T>;

// ---- facts about a definition ----------------------------------------------------------------------------------------
std::size_t operator_count(const EfctElement &el)
{
    std::size_t n = 0;
    for (const auto &group : el.groups)
        n += group.size();
    return n;
}
// Seconds after the start of the effect at which each element first lights: the parent at 0, others through child links.
std::vector<double> light_times(const EfctDefinition &def)
{
    std::vector<double> out(def.elements.size(), -1);
    std::vector<bool> linked(def.elements.size(), false);
    for (const auto &el : def.elements)
        for (const auto &child : el.children)
            if (child.index < linked.size())
                linked[child.index] = true;
    for (std::size_t i = 0; i < out.size(); ++i)
        if (!linked[i])
            out[i] = 0;
    // A chain is at most as long as the element list; links that loop settle on the first time found.
    for (std::size_t pass = 0; pass < out.size(); ++pass)
        for (std::size_t i = 0; i < out.size(); ++i)
            if (out[i] >= 0)
                for (const auto &child : def.elements[i].children)
                    if (child.index < out.size() && child.index != i && out[child.index] < 0)
                        out[child.index] = out[i] + child.time;
    return out;
}
// The strongest authored colour among an element's operators, for its tint strip and sprite.
ImU32 element_tint(const EfctElement &el)
{
    const auto *sc = schema();
    float best = -1;
    ImU32 out = art::rgb(0xe2e4e8);
    if (sc)
        for (int g = 0; g < kGroups; ++g)
            for (const auto &op : el.groups[std::size_t(g)])
                if (const auto *os = sc->find(op.name, g))
                    for (const auto &f : os->fields)
                        if (f.kind == ee::FieldKind::Rgba8)
                            try
                            {
                                const auto v = ee::read_field(f, op);
                                const float r = v.f[0], gr = v.f[1], b = v.f[2], high = std::max({r, gr, b});
                                const float score = high + (high - std::min({r, gr, b}));
                                if (high > 0 && score > best)
                                {
                                    best = score;
                                    const float k = 255 / high; // hue only; brightness belongs to the effect
                                    out = IM_COL32(int(r * k), int(gr * k), int(b * k), 255);
                                }
                            }
                            catch (const std::exception &)
                            {
                                continue; // a truncated payload has no colour here; the inspector reports it
                            }
    return out;
}
struct ElementLook
{
    ImU32 tint;
    double light;
};
// Looks of the open definition, rebuilt when it changes.
const std::vector<ElementLook> &element_looks()
{
    static std::vector<ElementLook> looks;
    static std::uint64_t revision = 0;
    static int doc = -2;
    auto &s = ui();
    const auto *d = current();
    if (revision != s.revision || doc != s.sel.doc || looks.size() != (d ? d->def.elements.size() : 0))
    {
        looks.clear();
        revision = s.revision;
        doc = s.sel.doc;
        if (d)
        {
            const auto times = light_times(d->def);
            for (std::size_t i = 0; i < times.size(); ++i)
                looks.push_back({element_tint(d->def.elements[i]), times[i]});
        }
    }
    return looks;
}

// ---- sprite textures -------------------------------------------------------------------------------------------------
// A layer of a sprite sheet with something on it: the one whose pixels vary most at a tiny size.
kit::RgbaImage material_image(const std::vector<Package> &packages, const std::string &material, unsigned side)
{
    auto found = efct_material_picture(packages, material);
    if (!found)
        found = efct_material_picture(packages, material, true);
    if (!found)
        throw Error("the texture of " + material + " is not in the loaded packages");
    const auto &package = packages[found->package];
    auto files = export_contextual_rpak(packages, package, package.assets[found->asset]).files;
    kit::ThumbSource source;
    for (auto &file : files)
        if (lower(file.path).ends_with(".dds"))
        {
            source.dds = std::make_shared<const std::vector<std::uint8_t>>(file.bytes.begin(), file.bytes.end());
            break;
        }
    if (!source.dds)
        throw Error("the texture of " + material + " has no image");
    const kit::TextureDecodeSession session;
    const auto info = kit::texture_source_info(source);
    unsigned mip = 0, tiny = 0;
    for (unsigned i = 0; i < info.mips; ++i)
    {
        const unsigned now = std::max(info.width >> i, info.height >> i);
        if (now >= side)
            mip = i;
        if (now >= 16)
            tiny = i;
    }
    unsigned layer = 0;
    double best = -1;
    for (unsigned i = 0; i < info.layers && info.layers > 1; ++i)
    {
        const auto tinyMip = kit::decode_texture_mip(source, tiny, i);
        double sum = 0, squares = 0;
        const std::size_t n = tinyMip.rgba.size() / 4;
        for (std::size_t k = 0; k < n; ++k)
        {
            const double v = (tinyMip.rgba[k * 4] + tinyMip.rgba[k * 4 + 1] + tinyMip.rgba[k * 4 + 2]) * tinyMip.rgba[k * 4 + 3];
            sum += v;
            squares += v * v;
        }
        const double spread = n ? squares / double(n) - sum / double(n) * (sum / double(n)) : 0;
        if (spread > best)
        {
            best = spread;
            layer = i;
        }
    }
    auto image = kit::decode_texture_mip(source, mip, layer);
    if (std::all_of(image.rgba.begin(), image.rgba.end(),
                    [&, k = std::size_t(0)](std::uint8_t v) mutable { return v == image.rgba[k++ % 4]; }))
        throw Error("the texture of " + material + " is 1 plain colour");
    if (found->normal_map) // how far the surface leans, light on dark
    {
        for (std::size_t k = 0; k + 3 < image.rgba.size(); k += 4)
        {
            const double x = image.rgba[k] / 127.5 - 1, y = image.rgba[k + 1] / 127.5 - 1;
            const auto lean = std::uint8_t(255 * std::min(1., std::sqrt(x * x + y * y)));
            image.rgba[k] = image.rgba[k + 1] = image.rgba[k + 2] = lean;
        }
        return image;
    }
    // Sprites carry their shape in red, in alpha, or in colour over black. Show every kind as light on dark.
    bool redOnly = true;
    for (std::size_t k = 0; k + 3 < image.rgba.size() && redOnly; k += 4)
        redOnly = !image.rgba[k + 1] && !image.rgba[k + 2];
    if (redOnly)
        for (std::size_t k = 0; k + 3 < image.rgba.size(); k += 4)
            image.rgba[k + 1] = image.rgba[k + 2] = image.rgba[k];
    return image;
}
struct Picture
{
    ImTextureRef texture{};
    bool ready = false, pending = false;
    float width = 1, height = 1; // source size: a thumbnail is fitted in a square
    bool fitted = false;
};
Picture material_picture(const PackageSet &set, const std::string &material)
{
    if (!set || set->empty() || material.empty())
        return {};
    const auto key = kit::thumb_key("efct sprite " + material, std::uint64_t(reinterpret_cast<std::uintptr_t>(set.get())));
    const auto r = kit::thumbnail(
        key,
        [&] {
            kit::ThumbSource source;
            source.label = material;
            source.render = [set, material](unsigned side) { return material_image(*set, material, side); };
            return source;
        },
        kit::ThumbSize::Large);
    return {r.texture, r.ready, r.pending, float(std::max(1u, r.width)), float(std::max(1u, r.height)), true};
}
// Fills the rectangle with the picture, cropped to its shape. False when there is nothing to draw yet.
bool draw_picture(const Picture &picture, ImVec2 a, ImVec2 b, ImU32 tint = IM_COL32_WHITE)
{
    if (!picture.ready || b.x <= a.x || b.y <= a.y)
        return false;
    const float w = picture.width, h = picture.height, high = std::max(w, h);
    // Part of the texture the image covers, then the part of the image the rectangle shows.
    ImVec2 half{picture.fitted ? w / high * .5f : .5f, picture.fitted ? h / high * .5f : .5f};
    const float want = (b.x - a.x) / (b.y - a.y), have = w / h;
    if (have > want)
        half.x *= want / have;
    else
        half.y *= have / want;
    ImGui::GetWindowDrawList()->AddImage(picture.texture, a, b, {.5f - half.x, .5f - half.y}, {.5f + half.x, .5f + half.y},
                                         tint);
    return true;
}

// ---- stills of whole effects -----------------------------------------------------------------------------------------
struct Still
{
    Com<ID3D11Texture2D> texture;
    Com<ID3D11ShaderResourceView> view;
    float width = 1, height = 1;
    Picture picture() const
    {
        return {view ? ImTextureRef((ImTextureID)(uintptr_t)view.Get()) : ImTextureRef{}, view != nullptr, !view, width,
                height, false};
    }
};
struct StillRequest
{
    std::string key;
    std::shared_ptr<const EfctProgram> program;
    PackageSet owner;
    std::uint64_t guid = 0;
    double time = 0;
    bool grid = false;
    std::shared_ptr<const SceneEffectPreparation> prepared;
};
// Points the camera at what the effect shows at a time: the middle of its light, as wide as most of it reaches.
// The scene's own fit covers the furthest particle of the whole effect, which leaves the burst small.
void frame_effect(HWND view, const EfctProgram &program, double time, float pitch)
{
    const auto sample = sample_efct(program, time);
    double total = 0, middle[3]{}, spread = 0, radius = 0;
    const auto weight = [](const EfctParticle &p) {
        const double w = double(p.radius) * p.radius * p.color[3] * p.render_opacity *
                         std::clamp(std::max({p.color[0], p.color[1], p.color[2]}), 0.f, 1.f);
        return std::isfinite(w) && w > 0 ? w : 0.;
    };
    for (const auto &p : sample.particles)
    {
        const double w = weight(p);
        total += w;
        radius += w * p.radius;
        for (int i = 0; i < 3; ++i)
            middle[i] += w * p.center[i];
    }
    if (total <= 0)
        return; // nothing lit at that time: the scene keeps its own fit
    for (auto &v : middle)
        v /= total;
    for (const auto &p : sample.particles)
        for (int i = 0; i < 3; ++i)
            spread += weight(p) * (p.center[i] - middle[i]) * (p.center[i] - middle[i]);
    constexpr double fov = 50, degree = 3.14159265358979 / 180, yaw = 35;
    const double half = std::atan(std::tan(fov * .5 * degree) * .75);
    const double distance = (std::sqrt(spread / total) * 1.5 + radius / total * .75) / std::sin(half);
    const double sp = std::sin(pitch * degree), cp = std::cos(pitch * degree);
    const double forward[3]{cp * std::cos(yaw * degree), cp * std::sin(yaw * degree), -sp};
    std::array<float, 3> origin{};
    for (int i = 0; i < 3; ++i)
        origin[std::size_t(i)] = float(middle[i] - forward[i] * distance);
    set_scene_camera_pose(view, origin, {pitch, float(yaw), 0}, float(fov));
}
// The preview's own simulation, sampled over the whole effect.
Peak effect_peak(const EfctProgram &program)
{
    Peak out;
    std::vector<std::pair<double, std::size_t>> counts;
    for (const double t : efct_sample_times(program))
    {
        counts.push_back({t, sample_efct(program, t).particles.size()});
        if (counts.back().second > out.particles)
        {
            out.particles = counts.back().second;
            out.time = t;
        }
    }
    out.first = out.last = out.time;
    for (const auto &[t, n] : counts)
        if (n * 4 >= out.particles && n)
        {
            out.first = std::min(out.first, t);
            out.last = std::max(out.last, t);
        }
    return out;
}
struct Shown
{
    EfctDefinition def;
    fs::path package;
    std::shared_ptr<const EfctProgram> program;
    EfctProgramInfo info;
    Peak peak;
    std::set<std::string> materials;
};
// How well a still shows its effect: the part of the picture that is lit, its average colour, and how much
// its brightness changes from pixel to pixel where it is lit.
struct Impression
{
    double lit = 0, detail = 0;
    std::array<double, 3> color{};
    // Best when about a third is lit; better with colour than in grey, and with sharp detail than as a glow.
    double appeal() const
    {
        const double high = std::max({color[0], color[1], color[2]}), low = std::min({color[0], color[1], color[2]});
        return detail * lit * (1 - lit) * (1 - lit) * (.25 + (high > 0 ? (high - low) / high : 0));
    }
};
struct Showcase
{
    PackageSet packages;
    std::string package;     // the file most of the effects are in
    fs::path file;           // the installed package read for this page, empty for the loaded ones
    std::size_t effects = 0; // in that file
    std::vector<Shown> shown; // the first is the hero
    std::string error;
};
constexpr std::size_t kGalleryPictures = 6; // the gallery card is 3 by 2
constexpr std::size_t kAuditions = 8 * kGalleryPictures; // effects drawn to choose the pictures from
using Prepared = std::shared_ptr<const SceneEffectPreparation>;
// An effect that has played keeps thousands of small blocks. Freeing them is no work for the window.
void let_go(std::shared_ptr<const void> gone)
{
    if (gone)
        background::post([gone = std::move(gone)] {});
}
// Null when it fails: the scene does the work itself then and reports what it cannot show.
std::future<Prepared> prepare_picture(ID3D11Device *device, std::shared_ptr<const EfctProgram> program, PackageSet set,
                                      Prepared previous)
{
    return std::async(std::launch::async, [device = Microsoft::WRL::ComPtr<ID3D11Device>(device),
                                           program = std::move(program), set = std::move(set),
                                           previous = std::move(previous)]() -> Prepared {
        try
        {
            return prepare_scene_effect(device.Get(), program, set, *set, false, previous);
        }
        catch (const std::exception &)
        {
            return nullptr;
        }
    });
}
bool ready(const std::future<Prepared> &work)
{
    return work.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
struct Studio
{
    HWND view = nullptr, hero = nullptr;
    bool failed = false, heroSet = false;
    std::deque<StillRequest> queue;
    std::optional<StillRequest> active;
    // The materials of the next picture and of the hero, read on a worker; the last ones lend their library.
    std::future<Prepared> preparing, heroPreparing;
    Prepared prepared;
    int settled = 0;
    std::map<std::string, Still> stills;
    std::future<Showcase> worker;
    std::shared_ptr<const Showcase> showcase;
    std::shared_ptr<Showcase> audition; // read, waiting for its stills to choose the best
    std::map<std::string, Impression> impressions;
    const void *showcaseFor = nullptr;
    bool showcaseTried = false;
    std::stop_source stop;
};
Studio &studio()
{
    static Studio s;
    return s;
}
bool studio_busy()
{
    auto &q = studio();
    return q.worker.valid() || q.preparing.valid() || q.heroPreparing.valid() || q.audition || q.active || !q.queue.empty();
}
void studio_shutdown()
{
    auto &q = studio();
    q.stop.request_stop();
    if (q.worker.valid())
        q.worker.wait();
    for (auto *work : {&q.preparing, &q.heroPreparing})
        if (work->valid())
            work->wait();
    for (HWND view : {q.view, q.hero})
        if (view)
        {
            clear_scene_view(view);
            DestroyWindow(view);
        }
    q = Studio{};
}
void request_still(StillRequest request)
{
    auto &q = studio();
    std::erase_if(q.queue, [&](const auto &r) { return r.key == request.key; });
    q.queue.push_back(std::move(request));
}
Picture still(const std::string &key)
{
    auto &q = studio();
    const auto it = q.stills.find(key);
    if (it != q.stills.end())
        return it->second.picture();
    Picture none;
    none.pending = studio_busy();
    return none;
}
HWND studio_view(HWND &view, unsigned id, ID3D11Device *device)
{
    auto &q = studio();
    if (!view && !q.failed && device)
    {
        view = create_offscreen_scene_view(owner_window(), id, device);
        if (!view)
        {
            q.failed = true;
            return nullptr;
        }
        set_scene_background(view, RGB(10, 11, 14));
        set_scene_background_loading(view, true);
        set_scene_camera(view, SceneCameraMode::orbit);
        set_scene_orientation_helpers(view, false, false);
        set_scene_loop(view, true);
    }
    return view;
}
std::optional<Impression> impression(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture)
{
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
        desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS)
        return std::nullopt;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Com<ID3D11Texture2D> copy;
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy)))
        return std::nullopt;
    context->CopyResource(copy.Get(), texture);
    if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map)))
        return std::nullopt;
    Impression out;
    std::size_t lit = 0;
    for (UINT y = 0; y < desc.Height; ++y)
    {
        const auto *row = static_cast<const std::uint8_t *>(map.pData) + std::size_t(y) * map.RowPitch;
        for (UINT x = 0; x < desc.Width; ++x, row += 4)
            if (std::max({row[0], row[1], row[2]}) >= 64) // clearly above the backdrop
            {
                ++lit;
                if (x)
                    out.detail += std::abs(int(row[0]) + row[1] + row[2] - row[-4] - row[-3] - row[-2]) / 765.;
                for (std::size_t i = 0; i < 3; ++i)
                    out.color[i] += row[i] / 255.;
            }
    }
    context->Unmap(copy.Get(), 0);
    for (auto &v : out.color)
        v /= double(std::max<std::size_t>(1, lit));
    out.detail /= double(std::max<std::size_t>(1, lit));
    out.lit = double(lit) / double(std::max<std::size_t>(1, std::size_t(desc.Width) * desc.Height));
    return out;
}
// Makes at most 1 still per frame. A still waits until the scene has its shaders and textures.
void studio_frame(ID3D11Device *device)
{
    auto &q = studio();
    if (!q.active)
    {
        if (q.queue.empty())
        {
            if (q.heroSet)
                q.prepared.reset();
            if (q.view)
            {
                clear_scene_view(q.view);
                DestroyWindow(q.view);
                q.view = nullptr;
            }
            return;
        }
        if (!studio_view(q.view, 0xEFC8, device))
        {
            q.queue.clear();
            return;
        }
        if (!q.queue.front().prepared)
        {
            const auto &next = q.queue.front();
            if (!q.preparing.valid())
                q.preparing = prepare_picture(device, next.program, next.owner, q.prepared);
            if (!ready(q.preparing))
                return;
            const auto made = q.preparing.get();
            if (made)
                q.prepared = made;
            if (made && made->program != next.program)
                return; // the queue changed meanwhile
            q.queue.front().prepared = made;
        }
        q.active = std::move(q.queue.front());
        q.queue.pop_front();
        q.settled = 0;
        try
        {
            set_scene_orientation_helpers(q.view, q.active->grid, false);
            set_scene_effect(q.view, q.active->program, q.active->owner, *q.active->owner, q.active->guid,
                             q.active->prepared);
            set_scene_playing(q.view, false);
            frame_effect(q.view, *q.active->program, q.active->time, q.active->grid ? 16.f : 8.f);
            seek_scene_view(q.view, q.active->time);
        }
        catch (const std::exception &e)
        {
            ui().log.push_back("Picture of an effect was skipped: " + std::string(e.what()));
            q.active.reset();
            return;
        }
    }
    constexpr unsigned kWidth = 512, kHeight = 320; // twice the largest card picture
    ID3D11ShaderResourceView *srv = nullptr;
    try
    {
        srv = render_scene_canvas(q.view, kWidth, kHeight);
    }
    catch (const std::exception &e)
    {
        ui().log.push_back("Picture of an effect was skipped: " + std::string(e.what()));
        q.active.reset();
        return;
    }
    q.settled = srv && !scene_views_compiling() ? q.settled + 1 : 0;
    if (q.settled < 3)
        return;
    Com<ID3D11Resource> resource;
    Com<ID3D11Texture2D> source;
    Com<ID3D11DeviceContext> context;
    srv->GetResource(&resource);
    device->GetImmediateContext(&context);
    Still out;
    if (SUCCEEDED(resource.As(&source)))
    {
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        D3D11_SHADER_RESOURCE_VIEW_DESC shape{};
        srv->GetDesc(&shape);
        out.width = float(desc.Width);
        out.height = float(desc.Height);
        if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &out.texture)))
        {
            context->CopyResource(out.texture.Get(), source.Get());
            device->CreateShaderResourceView(out.texture.Get(), &shape, &out.view);
        }
    }
    if (out.texture)
        if (const auto seen = impression(device, context.Get(), out.texture.Get()))
            q.impressions[q.active->key] = *seen;
    if (out.view)
        q.stills[q.active->key] = std::move(out);
    q.active.reset();
}

// ---- the start page's showcase ---------------------------------------------------------------------------------------
// The installed package holding the most effects, for a start page with nothing loaded. Empty when none is indexed.
fs::path richest_effect_package(const AssetLocator &index)
{
    std::map<fs::path, std::size_t> counts;
    const auto names = index.names_of_type("efct");
    index.each_holder(names, [&](std::size_t, const fs::path &package, std::string_view, std::string_view type) {
        if (type == "efct")
            ++counts[package];
    });
    const auto best =
        std::max_element(counts.begin(), counts.end(), [](auto &a, auto &b) { return a.second < b.second; });
    return best == counts.end() ? fs::path{} : best->first;
}
// `index` is given when nothing is loaded: the effects then come from the installed package that holds the most.
Showcase make_showcase(PackageSet set, const std::shared_ptr<const AssetLocator> &index, fs::path common, std::stop_token stop)
{
    Showcase out;
    const auto file = index ? richest_effect_package(*index) : fs::path{};
    if (index && file.empty())
        return out;
    std::error_code ec;
    if (common.empty() && !file.empty() && fs::is_regular_file(file.parent_path() / "common.rpak", ec))
        common = file.parent_path() / "common.rpak";
    out.file = file;
    if (!file.empty())
    {
        auto own = std::make_shared<std::vector<Package>>();
        own->push_back(open_rpak_mapped(file));
        if (!common.empty() && common != file)
            own->push_back(open_rpak_mapped(common));
        set = own;
    }
    else if (!common.empty()) // the loaded packages, completed with the materials they share
    {
        auto whole = std::make_shared<std::vector<Package>>(*set);
        whole->push_back(open_rpak_mapped(common));
        set = whole;
    }
    out.packages = set;
    struct Candidate
    {
        std::size_t package, asset, score;
    };
    std::vector<Candidate> candidates;
    std::map<std::size_t, std::size_t> perPackage;
    std::mutex lock;
    std::vector<std::pair<std::size_t, std::size_t>> all;
    for (std::size_t p = 0; p < set->size(); ++p)
        if ((*set)[p].format == "rpak")
            for (std::size_t a = 0; a < (*set)[p].assets.size(); ++a)
                if ((*set)[p].assets[a].type == "efct")
                {
                    all.push_back({p, a});
                    ++perPackage[p];
                }
    if (all.empty())
        return out;
    const auto most = std::max_element(perPackage.begin(), perPackage.end(),
                                       [](auto &a, auto &b) { return a.second < b.second; });
    out.package = path_text((*set)[most->first].path.filename());
    out.effects = most->second;
    // The richest effects first: many different sprites set off by one parent.
    std::atomic<std::size_t> next{0};
    std::vector<std::jthread> threads;
    for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
        threads.emplace_back([&] {
            for (std::size_t k; (k = next++) < all.size() && !stop.stop_requested();)
                try
                {
                    const auto def = inspect_efct((*set)[all[k].first], (*set)[all[k].first].assets[all[k].second]);
                    std::set<std::string> materials;
                    std::size_t links = 0;
                    for (const auto &el : def.elements)
                    {
                        links += el.children.size();
                        if (!el.material.empty() && !el.groups[2].empty())
                            materials.insert(el.material);
                    }
                    std::lock_guard hold(lock);
                    candidates.push_back({all[k].first, all[k].second, materials.size() * std::min(links, def.elements.size())});
                }
                catch (const std::exception &)
                {
                    continue; // unreadable effects are reported when they are opened, not on the start page
                }
        });
    threads.clear();
    std::sort(candidates.begin(), candidates.end(), [](auto &a, auto &b) {
        return std::tuple(b.score, a.package, a.asset) < std::tuple(a.score, b.package, b.asset);
    });
    for (const auto &c : candidates)
    {
        if (stop.stop_requested() || out.shown.size() >= kAuditions)
            break;
        try
        {
            Shown item;
            const auto &asset = (*set)[c.package].assets[c.asset];
            item.def = inspect_efct((*set)[c.package], asset);
            item.package = (*set)[c.package].path;
            if (!item.def.guid)
                item.def.guid = asset.guid;
            for (const auto &el : item.def.elements)
                if (!el.material.empty() && !el.groups[2].empty())
                    item.materials.insert(el.material);
            // Variants of one effect share their sprites; show different effects.
            const bool repeats = std::any_of(out.shown.begin(), out.shown.end(), [&](const Shown &other) {
                const auto same = std::count_if(item.materials.begin(), item.materials.end(),
                                                [&](const auto &m) { return other.materials.contains(m); });
                return std::size_t(same) * 2 > std::min(item.materials.size(), other.materials.size());
            });
            if (repeats)
                continue;
            auto compiled = compile_efct(item.def, *set);
            if (!compiled.program)
                continue;
            item.info = efct_program_info(*compiled.program);
            // Only effects whose sprites are all in the loaded packages can be shown as they look in the game.
            if (item.materials.empty() ||
                !std::all_of(item.materials.begin(), item.materials.end(), [&](const auto &m) {
                    return efct_material_picture(*set, m) || efct_material_picture(*set, m, true);
                }))
                continue;
            item.program = std::move(compiled.program);
            item.peak = effect_peak(*item.program);
            if (item.peak.particles)
                out.shown.push_back(std::move(item));
        }
        catch (const std::exception &)
        {
            continue;
        }
    }
    return out;
}
std::string shown_key(std::size_t i)
{
    return "shown " + std::to_string(i);
}
constexpr const char *kFireKeys[] = {"fire first", "fire peak", "fire last"};
constexpr const char *kGridKey = "hero grid";
double fire_time(const Peak &peak, int i)
{
    return i == 0 ? peak.first : i == 1 ? peak.time : peak.last;
}
// Every effect has been drawn: the hero is the one that shows best, the gallery the best of different colours.
void choose_shown()
{
    auto &q = studio();
    auto made = std::exchange(q.audition, nullptr);
    std::vector<std::size_t> left(made->shown.size()), order;
    std::iota(left.begin(), left.end(), std::size_t(0));
    const auto seen = [&](std::size_t i) { return q.impressions[shown_key(i)]; };
    while (!left.empty() && order.size() <= kGalleryPictures)
    {
        const auto worth = [&](std::size_t i) {
            const auto a = seen(i);
            double apart = 1;
            for (const auto other : order)
            {
                const auto b = seen(other);
                double d = 0;
                for (std::size_t c = 0; c < 3; ++c)
                    d += (a.color[c] - b.color[c]) * (a.color[c] - b.color[c]);
                apart = std::min(apart, std::sqrt(d));
            }
            // The hero is fired and scrubbed, so it has to be a burst with an end.
            return a.appeal() * apart * (order.empty() && made->shown[i].info.indefinite ? 0 : 1);
        };
        const auto best = std::max_element(left.begin(), left.end(), [&](auto a, auto b) { return worth(a) < worth(b); });
        order.push_back(*best);
        left.erase(best);
    }
    auto rest = std::make_shared<std::vector<Shown>>();
    std::vector<Shown> shown;
    std::map<std::string, Still> stills;
    for (std::size_t i = 0; i < order.size(); ++i)
    {
        shown.push_back(std::move(made->shown[order[i]]));
        if (const auto it = q.stills.find(shown_key(order[i])); it != q.stills.end())
            stills[shown_key(i)] = std::move(it->second);
    }
    std::erase_if(q.stills, [](const auto &item) { return !item.first.starts_with("doc "); });
    q.stills.merge(stills);
    q.impressions.clear();
    *rest = std::exchange(made->shown, std::move(shown));
    let_go(std::move(rest));
    let_go(std::exchange(q.showcase, made));
    q.heroSet = false;
    if (made->shown.empty())
        return;
    const auto &hero = made->shown.front();
    for (int i = 0; i < int(std::size(kFireKeys)); ++i)
        request_still({kFireKeys[i], hero.program, made->packages, hero.def.guid, fire_time(hero.peak, i), false});
    request_still({kGridKey, hero.program, made->packages, hero.def.guid, hero.peak.time, true});
}
fs::path configured_common_rpak(const State &st);
// Keeps the showcase in step with the loaded packages while the start page is open.
void showcase_frame(const State &st)
{
    auto &q = studio();
    if (q.worker.valid())
    {
        if (q.worker.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            auto made = std::make_shared<Showcase>(q.worker.get());
            let_go(std::exchange(q.audition, made));
            q.impressions.clear();
            std::erase_if(q.stills, [](const auto &item) { return !item.first.starts_with("doc "); });
            for (std::size_t i = 0; i < made->shown.size(); ++i)
            {
                const auto &item = made->shown[i];
                request_still({shown_key(i), item.program, made->packages, item.def.guid, item.peak.time, false});
            }
        }
        catch (const std::exception &e)
        {
            ui().log.push_back(std::string("Start page effects could not be read: ") + e.what());
        }
        return;
    }
    if (q.audition && !q.active && q.queue.empty())
        choose_shown();
    const auto set = active_packages(st);
    rebuild_assets(set);
    const bool loaded = !ui().efctAssets.empty();
    const void *want = loaded ? static_cast<const void *>(set.get()) : nullptr;
    if ((q.showcaseTried && want == q.showcaseFor) || ui().loader.valid())
        return;
    fs::path common;
    std::shared_ptr<const AssetLocator> index;
    std::error_code ec;
    if (loaded && !has_common(set))
    {
        for (const auto &p : *set)
            if (common.empty() && fs::is_regular_file(p.path.parent_path() / "common.rpak", ec))
                common = p.path.parent_path() / "common.rpak";
        if (common.empty())
            common = configured_common_rpak(st);
    }
    if (!loaded)
    {
        index = installed_asset_index();
        if (!index)
            return; // still loading, or not built yet
        common = configured_common_rpak(st);
    }
    q.showcaseTried = true;
    q.showcaseFor = want;
    q.worker = std::async(std::launch::async, [set, index, common, stop = q.stop.get_token()] {
        return make_showcase(set, index, common, stop);
    });
}
// The hero effect, playing. Null until its scene can draw.
ID3D11ShaderResourceView *hero_canvas(ID3D11Device *device, unsigned width, unsigned height)
{
    auto &q = studio();
    if (!q.showcase || q.showcase->shown.empty() || !studio_view(q.hero, 0xEFC9, device))
        return nullptr;
    if (!q.heroSet)
    {
        const auto &hero = q.showcase->shown.front();
        if (!q.heroPreparing.valid())
            q.heroPreparing = prepare_picture(device, hero.program, q.showcase->packages, q.prepared);
        if (!ready(q.heroPreparing))
            return nullptr;
        const auto made = q.heroPreparing.get();
        if (made && made->program != hero.program)
            return nullptr; // the page changed meanwhile
        q.heroSet = true;
        try
        {
            set_scene_effect(q.hero, hero.program, q.showcase->packages, *q.showcase->packages, hero.def.guid, made);
            frame_effect(q.hero, *hero.program, hero.peak.time, 8);
        }
        catch (const std::exception &e)
        {
            ui().log.push_back(std::string("Start page effect could not play: ") + e.what());
            return nullptr;
        }
    }
    try
    {
        return render_scene_canvas(q.hero, width, height);
    }
    catch (const std::exception &e)
    {
        if (ui().log.empty() || !ui().log.back().ends_with(e.what()))
            ui().log.push_back(std::string("Start page effect could not play: ") + e.what());
        return nullptr;
    }
}
void close_hero()
{
    auto &q = studio();
    if (!q.hero)
        return;
    clear_scene_view(q.hero);
    DestroyWindow(q.hero);
    q.hero = nullptr;
    q.heroSet = false;
}

// ---- pictures of the open document -----------------------------------------------------------------------------------
// By asset ID: a place in the list belongs to another effect as soon as one is opened or removed.
std::string document_key(std::uint64_t guid)
{
    return "doc " + hex64(guid);
}
// Still of the open definition at its fullest. Asked for when it first compiles, and by the save panel for its edits.
void request_document_still()
{
    auto &s = ui();
    const auto *shown = current();
    std::erase_if(studio().stills, [&](const auto &item) {
        return item.first.starts_with("doc ") && std::ranges::none_of(s.docs, [&](const Doc &d) {
                   return item.first == document_key(d.def.guid) && (&d != shown || s.peak.particles);
               });
    });
    if (s.program && s.compiledPackages && s.peak.particles && shown)
        request_still({document_key(shown->def.guid), s.program, s.compiledPackages, shown->def.guid, s.peak.time, false,
                       s.prepared});
}
Picture document_picture()
{
    const auto *d = current();
    return d ? still(document_key(d->def.guid)) : Picture{};
}
// Picture box of an element: its sprite in its own colour, the whole effect for a parent without a sprite, or a symbol.
void element_picture(const PackageSet &set, const EfctElement &el, ImU32 tint, ImVec2 a, ImVec2 b)
{
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, b, art::kStage);
    // A parent that renders nothing itself stands for the whole effect.
    if (!el.children.empty() && el.groups[2].empty() && draw_picture(document_picture(), a, b))
        return;
    if (!el.material.empty())
    {
        const auto picture = material_picture(set, el.material);
        if (draw_picture(picture, a, b, tint) || picture.pending)
            return;
    }
    const auto icon = !el.children.empty() ? kit::Icon::Layers : el.material.empty() ? kit::Icon::Cube : kit::Icon::Image;
    kit::draw_icon(d, icon, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, std::min(b.x - a.x, b.y - a.y) * .5f, art::kDim);
}
