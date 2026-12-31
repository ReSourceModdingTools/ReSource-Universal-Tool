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
// Elements of the hero with a sprite, one for each different sprite, in the order they light.
std::vector<std::size_t> hero_parts(const EfctDefinition &def)
{
    std::vector<std::size_t> out;
    std::set<std::string> seen;
    const auto times = light_times(def);
    for (std::size_t i = 0; i < def.elements.size(); ++i)
        if (!def.elements[i].material.empty() && !def.elements[i].groups[2].empty() && seen.insert(def.elements[i].material).second)
            out.push_back(i);
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) { return times[a] < times[b]; });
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
    std::shared_ptr<const SceneReadback> pixels; // of the start page's own, until they are kept on disk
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
    unsigned width = 512, height = 320; // twice the largest card picture
};
struct Shown
{
    EfctDefinition def;
    fs::path package;
    std::shared_ptr<const EfctProgram> program;
    EfctProgramInfo info;
    EffectPeak peak;
    std::set<std::string> materials;
};
struct Showcase
{
    PackageSet packages;
    std::string package;     // the file most of the effects are in
    fs::path file;           // the installed package read for this page, empty for the loaded ones
    std::size_t effects = 0; // in that file
    std::vector<Shown> shown; // the first is the hero
    bool chosen = false;      // these are the ones kept from before, with their pictures
    std::string error;
};
// What the start page showed last, kept on disk: there at once, and the choice is not made again while the packages
// are the same.
struct StartPictures
{
    struct Part // of the hero, for the card about chains
    {
        double time = 0;
        ImU32 tint = 0;
    };
    fs::path file; // the installed package it came from, empty for the loaded ones
    std::vector<std::pair<std::uint64_t, fs::path>> chosen; // the first is the hero
    std::string hero;
    std::size_t elements = 0;
    std::array<double, 3> fire{};
    std::vector<Part> parts;
    std::vector<kit::RgbaImage> pictures; // in the order of start_keys
};
// Pictures asked for by the worker while it still looks for more.
struct StillFeed
{
    std::mutex mutex;
    std::vector<StillRequest> asked;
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
    std::map<std::string, EffectImpression> impressions;
    const void *showcaseFor = nullptr;
    bool showcaseTried = false;
    std::shared_ptr<StillFeed> feed;
    std::future<std::optional<StartPictures>> recall;
    std::shared_ptr<const StartPictures> kept;
    const void *keptFor = nullptr;
    bool keptTried = false, keepNext = false;
    ImVec2 stage{};    // the size the hero was last drawn at
    std::string first; // the first picture that shows something, for the stage while the hero is being chosen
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
    return q.worker.valid() || q.recall.valid() || q.preparing.valid() || q.heroPreparing.valid() || q.audition || q.active || !q.queue.empty();
}
void studio_shutdown()
{
    auto &q = studio();
    q.stop.request_stop();
    if (q.worker.valid())
        q.worker.wait();
    if (q.recall.valid())
        q.recall.wait();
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
    ID3D11ShaderResourceView *srv = nullptr;
    try
    {
        srv = render_scene_canvas(q.view, q.active->width, q.active->height);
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
    if (out.texture && !q.active->key.starts_with("doc "))
        if (auto pixels = read_picture(device, context.Get(), out.texture.Get()))
        {
            const auto seen = effect_impression(*pixels);
            if (q.first.empty() && seen.appeal() > 0)
                q.first = q.active->key;
            q.impressions[q.active->key] = seen;
            out.pixels = std::make_shared<const SceneReadback>(std::move(*pixels));
        }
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
std::string shown_key(std::size_t i)
{
    return "shown " + std::to_string(i);
}
// One of the effects the choice is made from.
std::string try_key(std::size_t i)
{
    return "try " + std::to_string(i);
}
std::string part_key(std::size_t i)
{
    return "part " + std::to_string(i);
}
constexpr const char *kFireKeys[] = {"fire first", "fire peak", "fire last"};
constexpr const char *kGridKey = "hero grid";
constexpr const char *kHeroKey = "hero";
bool of_document(const std::string &key)
{
    return key.starts_with("doc ");
}
// The pictures of the start page in the order they are kept in.
std::vector<std::string> start_keys(std::size_t shown, std::size_t parts)
{
    std::vector<std::string> out;
    for (std::size_t i = 0; i < shown; ++i)
        out.push_back(shown_key(i));
    out.insert(out.end(), std::begin(kFireKeys), std::end(kFireKeys));
    out.push_back(kGridKey);
    out.push_back(kHeroKey);
    for (std::size_t i = 0; i < parts; ++i)
        out.push_back(part_key(i));
    return out;
}
// An effect with everything the start page needs to play it. Empty when it cannot be shown as it looks in the game.
std::optional<Shown> show_effect(const PackageSet &set, std::size_t package, std::size_t at, const std::vector<Shown> &others)
{
    Shown item;
    const auto &asset = (*set)[package].assets[at];
    item.def = inspect_efct((*set)[package], asset);
    item.package = (*set)[package].path;
    if (!item.def.guid)
        item.def.guid = asset.guid;
    for (const auto &el : item.def.elements)
        if (!el.material.empty() && !el.groups[2].empty())
            item.materials.insert(el.material);
    // Variants of one effect share their sprites; show different effects.
    const bool repeats = std::any_of(others.begin(), others.end(), [&](const Shown &other) {
        const auto same = std::count_if(item.materials.begin(), item.materials.end(),
                                        [&](const auto &m) { return other.materials.contains(m); });
        return std::size_t(same) * 2 > std::min(item.materials.size(), other.materials.size());
    });
    if (repeats)
        return {};
    auto compiled = compile_efct(item.def, *set);
    if (!compiled.program)
        return {};
    item.info = efct_program_info(*compiled.program);
    // Only effects whose sprites are all in the loaded packages can be shown as they look in the game.
    if (item.materials.empty() || !std::all_of(item.materials.begin(), item.materials.end(), [&](const auto &m) {
            return efct_material_picture(*set, m) || efct_material_picture(*set, m, true);
        }))
        return {};
    item.program = std::move(compiled.program);
    item.peak = effect_peak(*item.program);
    if (!item.peak.particles)
        return {};
    return item;
}
// `index` is given when nothing is loaded: the effects then come from the installed package that holds the most.
Showcase make_showcase(PackageSet set, const std::shared_ptr<const AssetLocator> &index, fs::path common,
                       const std::shared_ptr<const StartPictures> &kept, const std::shared_ptr<StillFeed> &feed,
                       std::stop_token stop)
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
    if (kept && kept->file == file)
        try
        {
            for (const auto &[guid, package] : kept->chosen)
            {
                const auto at = std::find_if(all.begin(), all.end(), [&](const auto &one) {
                    return (*set)[one.first].path == package && (*set)[one.first].assets[one.second].guid == guid;
                });
                auto item = at == all.end() ? std::nullopt : show_effect(set, at->first, at->second, {});
                if (!item)
                    break;
                out.shown.push_back(std::move(*item));
            }
            if (!kept->chosen.empty() && out.shown.size() == kept->chosen.size())
            {
                out.chosen = true;
                return out;
            }
            out.shown.clear();
        }
        catch (const std::exception &)
        {
            out.shown.clear(); // chosen again below
        }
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
            if (auto item = show_effect(set, c.package, c.asset, out.shown))
            {
                {
                    std::lock_guard hold(feed->mutex);
                    feed->asked.push_back({try_key(out.shown.size()), item->program, set, item->def.guid, item->peak.time});
                }
                out.shown.push_back(std::move(*item));
            }
        }
        catch (const std::exception &)
        {
            continue;
        }
    }
    return out;
}
// The hero's elements for the card about chains: up to 3, at different moments when there are enough.
std::vector<std::size_t> chain_parts(const EfctDefinition &def)
{
    const auto times = light_times(def);
    auto parts = hero_parts(def);
    std::erase_if(parts, [&](std::size_t i) { return times[i] < 0; });
    // Different moments say more than 3 sprites that light together.
    std::vector<std::size_t> pick;
    for (const bool fresh : {true, false})
        for (const auto i : parts)
        {
            const bool have = std::find(pick.begin(), pick.end(), i) != pick.end();
            const bool same = std::any_of(pick.begin(), pick.end(), [&](std::size_t k) { return times[k] == times[i]; });
            if (pick.size() < 3 && !have && (!fresh || !same))
                pick.push_back(i);
        }
    std::sort(pick.begin(), pick.end(), [&](std::size_t x, std::size_t y) { return times[x] < times[y]; });
    return pick;
}
// The name the pictures of a source are kept under: the installed game, or the loaded packages.
std::string start_name(const PackageSet &loaded)
{
    std::string out = "start page";
    if (loaded)
        for (const auto &p : *loaded)
            out += '|' + path_text(p.path);
    return out;
}
// 1 line, fields apart by '|', which no path has; the hero's name is last because it may have one.
std::string start_line(const StartPictures &p)
{
    std::ostringstream out;
    out << path_text(p.file) << '|' << p.elements << '|' << p.fire[0] << '|' << p.fire[1] << '|' << p.fire[2] << '|'
        << p.chosen.size();
    for (const auto &[guid, package] : p.chosen)
        out << '|' << guid << '|' << path_text(package);
    out << '|' << p.parts.size();
    for (const auto &part : p.parts)
        out << '|' << part.time << '|' << part.tint;
    out << '|' << p.hero;
    return out.str();
}
std::optional<StartPictures> recall_start(const std::string &name)
{
    const auto kept = kit::kept_effect_pictures(name);
    if (!kept)
        return {};
    try
    {
        StartPictures out;
        std::istringstream in(kept->about);
        const auto next = [&] {
            std::string field;
            if (!std::getline(in, field, '|'))
                throw Error("the kept start page is cut short");
            return field;
        };
        out.file = path_utf8(next());
        out.elements = std::stoull(next());
        for (auto &t : out.fire)
            t = std::stod(next());
        for (auto n = std::stoull(next()); n; --n)
        {
            const auto guid = std::stoull(next());
            out.chosen.emplace_back(guid, path_utf8(next()));
        }
        for (auto n = std::stoull(next()); n; --n)
        {
            const auto time = std::stod(next());
            out.parts.push_back({time, ImU32(std::stoul(next()))});
        }
        std::getline(in, out.hero);
        if (start_keys(out.chosen.size(), out.parts.size()).size() != kept->files.size())
            return {};
        for (const auto &file : kept->files)
        {
            kit::ThumbSource source;
            source.file = file;
            out.pictures.push_back(kit::decode_texture_mip(source, 0));
        }
        return out;
    }
    catch (const std::exception &e)
    {
        load_trace(std::string("start page pictures are made again: ") + e.what());
        return {};
    }
}
void show_kept(ID3D11Device *device, const StartPictures &kept)
{
    const auto keys = start_keys(kept.chosen.size(), kept.parts.size());
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        const auto &image = kept.pictures[i];
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, image.width, image.height, 1, 1,
                                         D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        const D3D11_SUBRESOURCE_DATA data{image.rgba.data(), image.width * 4, 0};
        Still out;
        out.width = float(image.width);
        out.height = float(image.height);
        if (SUCCEEDED(device->CreateTexture2D(&desc, &data, &out.texture)) &&
            SUCCEEDED(device->CreateShaderResourceView(out.texture.Get(), nullptr, &out.view)))
            studio().stills[keys[i]] = std::move(out);
    }
}
// Everything on the page is drawn: it goes to disk for the next start.
void keep_start(const PackageSet &loaded)
{
    auto &q = studio();
    q.keepNext = false;
    const auto page = q.showcase;
    if (!page || page->shown.empty())
        return;
    StartPictures about;
    const auto &hero = page->shown.front();
    about.file = page->file;
    about.hero = hero.def.name;
    about.elements = hero.def.elements.size();
    about.fire = {hero.peak.first, hero.peak.time, hero.peak.last};
    for (const auto &item : page->shown)
        about.chosen.emplace_back(item.def.guid, item.package);
    std::vector<std::shared_ptr<const SceneReadback>> drawn;
    for (const auto &key : start_keys(page->shown.size(), 0))
    {
        const auto it = q.stills.find(key);
        if (it == q.stills.end() || !it->second.pixels)
            return; // one could not be drawn: nothing whole to keep
        drawn.push_back(std::exchange(it->second.pixels, nullptr));
    }
    background::post([page, about = std::move(about), drawn = std::move(drawn), name = start_name(loaded)]() mutable {
        try
        {
            std::vector<SceneReadback> pictures;
            for (const auto &one : drawn)
                pictures.push_back(*one);
            const auto &def = page->shown.front().def;
            const auto times = light_times(def);
            for (const auto i : chain_parts(def))
                try
                {
                    auto image = material_image(*page->packages, def.elements[i].material, 256);
                    pictures.push_back({image.width, image.height, Bytes(image.rgba.begin(), image.rgba.end())});
                    about.parts.push_back({times[i], element_tint(def.elements[i])});
                }
                catch (const std::exception &)
                {
                    continue; // the card shows its symbol for this one
                }
            std::vector<fs::path> packages;
            for (const auto &p : *page->packages)
                packages.push_back(p.path);
            kit::keep_effect_pictures(name, start_line(about), packages, pictures);
        }
        catch (const std::exception &e)
        {
            load_trace(std::string("start page pictures not kept: ") + e.what());
        }
    });
}
double fire_time(const EffectPeak &peak, int i)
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
    const auto seen = [&](std::size_t i) { return q.impressions[try_key(i)]; };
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
        if (const auto it = q.stills.find(try_key(order[i])); it != q.stills.end())
            stills[shown_key(i)] = std::move(it->second);
    }
    std::erase_if(q.stills, [](const auto &item) { return !of_document(item.first); });
    q.stills.merge(stills);
    q.first.clear();
    let_go(std::exchange(q.kept, nullptr));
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
    StillRequest stage{kHeroKey, hero.program, made->packages, hero.def.guid, hero.peak.time};
    if (q.stage.x >= 1 && q.stage.y >= 1)
    {
        stage.width = unsigned(q.stage.x);
        stage.height = unsigned(q.stage.y);
    }
    request_still(std::move(stage));
    q.keepNext = true;
}
fs::path configured_common_rpak(const State &st);
// Keeps the showcase in step with the loaded packages while the start page is open.
void showcase_frame(const State &st, ID3D11Device *device)
{
    auto &q = studio();
    if (q.feed)
    {
        std::lock_guard hold(q.feed->mutex);
        for (auto &one : q.feed->asked)
            request_still(std::move(one));
        q.feed->asked.clear();
    }
    if (q.worker.valid())
    {
        if (q.worker.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try
        {
            auto made = std::make_shared<Showcase>(q.worker.get());
            q.feed.reset();
            if (made->chosen)
            {
                let_go(std::exchange(q.showcase, made));
                q.heroSet = false;
            }
            else
                let_go(std::exchange(q.audition, made));
        }
        catch (const std::exception &e)
        {
            ui().log.push_back(std::string("Start page effects could not be read: ") + e.what());
        }
        return;
    }
    const auto set = active_packages(st);
    rebuild_assets(set);
    const bool loaded = !ui().efctAssets.empty();
    const void *want = loaded ? static_cast<const void *>(set.get()) : nullptr;
    if (q.audition && !q.active && q.queue.empty())
        choose_shown();
    if (q.keepNext && !q.active && q.queue.empty())
    {
        if (want == q.showcaseFor)
            keep_start(loaded ? set : nullptr);
        q.keepNext = false;
    }
    if (q.recall.valid())
    {
        if (q.recall.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        if (auto kept = q.recall.get())
        {
            q.kept = std::make_shared<const StartPictures>(std::move(*kept));
            let_go(std::exchange(q.showcase, nullptr)); // the pictures now belong to another choice
            q.heroSet = false;
            show_kept(device, *q.kept);
        }
    }
    if ((!q.keptTried || want != q.keptFor) && !ui().loader.valid())
    {
        q.keptTried = true;
        q.keptFor = want;
        q.recall = std::async(std::launch::async, recall_start, start_name(loaded ? set : nullptr));
        return;
    }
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
    q.impressions.clear();
    q.first.clear();
    std::erase_if(q.stills, [](const auto &item) { return item.first.starts_with("try "); });
    q.feed = std::make_shared<StillFeed>();
    q.worker = std::async(std::launch::async, [set, index, common, kept = q.kept, feed = q.feed, stop = q.stop.get_token()] {
        return make_showcase(set, index, common, kept, feed, stop);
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
        // It burns again once hardly any light is left, not after a dark stage.
        if (const auto dark = q.showcase->shown.front().peak.dark; dark > 0 && scene_view_status(q.hero).time > dark)
            restart_scene_view(q.hero);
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
        return of_document(item.first) && std::ranges::none_of(s.docs, [&](const Doc &d) {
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
