/* Models on the RePort stage: page data (report_view.json), the installed source game the example pictures come from,
   and loading 1 model with its materials off the UI thread. Declared in foundation/port_stage.inl.
   Included inside rsr::universal_internal by universal_porting.cpp. */
namespace report_view
{
fs::path file()
{
    return root() / "modules/RePort/report_view.json";
}
struct Data
{
    J doc;
    std::string error;
    fs::file_time_type time{};
    double checked = -1;
    bool read = false;
};
/* Page data, read again when the file changes. */
const Data &data()
{
    static Data d;
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
    if (d.checked >= 0 && now - d.checked < 1)
        return d;
    d.checked = now;
    std::error_code ec;
    const auto time = fs::last_write_time(file(), ec);
    if (d.read && (ec || time == d.time))
        return d;
    d.read = true;
    d.time = time;
    try
    {
        const auto bytes = rsr::read_file(file());
        J next;
        next.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (next.HasParseError() || !next.IsObject())
            throw Error("not a JSON object");
        d.doc.Swap(next);
        d.error.clear();
    }
    catch (const std::exception &e)
    {
        d.error = "RePort view file " + path_text(file(), false) + ": " + e.what();
    }
    return d;
}
const V *find(std::initializer_list<const char *> path)
{
    const V *v = &data().doc;
    for (const char *key : path)
    {
        if (!v->IsObject() || !v->HasMember(key))
            return nullptr;
        v = &(*v)[key];
    }
    return v;
}
float number(const char *group, const char *key)
{
    const V *v = find({group, key});
    return v && v->IsNumber() ? v->GetFloat() : 0;
}
std::string words(std::initializer_list<const char *> path)
{
    const V *v = find(path);
    return v && v->IsString() ? v->GetString() : "";
}
std::array<float, 2> range(const char *group, const char *key)
{
    const V *v = find({group, key});
    if (!v || !v->IsArray() || v->Size() != 2 || !(*v)[0].IsNumber() || !(*v)[1].IsNumber())
        return {};
    return {(*v)[0].GetFloat(), (*v)[1].GetFloat()};
}
/* What a card says. "ranged" is used when the converters offer the option named by "choices": {first} and {last} are
   the ends of what they accept. */
std::string card_text(const V &card, const V &catalog)
{
    const auto option = str(card, "choices");
    if (option.empty() || !catalog.IsObject() || !catalog.HasMember("tools") || !catalog["tools"].IsArray())
        return str(card, "text");
    for (const auto &tool : catalog["tools"].GetArray())
        if (tool.HasMember("actions") && tool["actions"].IsArray())
            for (const auto &action : tool["actions"].GetArray())
                if (action.HasMember("fields") && action["fields"].IsArray())
                    for (const auto &field : action["fields"].GetArray())
                    {
                        if (str(field, "key") != option || !field.HasMember("choices") || !field["choices"].IsArray() ||
                            field["choices"].Empty())
                            continue;
                        const auto &choices = field["choices"];
                        auto text = str(card, "ranged");
                        for (const auto &[token, end] : {std::pair{"{first}", &choices[0]},
                                                         std::pair{"{last}", &choices[choices.Size() - 1]}})
                            if (const auto at = text.find(token); at != std::string::npos && end->IsString())
                                text.replace(at, std::string_view(token).size(), end->GetString());
                        return text;
                    }
    return str(card, "text");
}
} // namespace report_view

/* The installed source game: its shared packages and the models that show the most of what a port carries. */
namespace report_game
{
using Packages = std::shared_ptr<const std::vector<Package>>;
struct Pick
{
    std::string name;
    std::size_t skins = 0, bodygroups = 0, bones = 0;
    std::uint64_t triangles = 0;
    float aspect = 0;
    std::vector<std::string> materials;
};
struct Picks
{
    std::optional<Pick> hero, second, rig;
    std::string error;
};
struct Opened
{
    Packages packages;
    fs::path root;
    std::string error;
};
bool matches(std::string_view text, std::string_view pattern)
{
    std::size_t t = 0, p = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size())
        if (p < pattern.size() && pattern[p] == '*')
            star = p++, mark = t;
        else if (p < pattern.size() && std::tolower((unsigned char)pattern[p]) == std::tolower((unsigned char)text[t]))
            ++p, ++t;
        else if (star != std::string_view::npos)
            p = star + 1, t = ++mark;
        else
            return false;
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}
/* Package files of the first installed game that has a file for every pattern. */
std::vector<fs::path> package_files(const std::vector<std::string> &patterns, fs::path &found)
{
    for (const auto &candidate : universal_game_candidates())
    {
        std::vector<fs::path> files;
        bool all = !patterns.empty();
        for (const auto &pattern : patterns)
        {
            const auto folder = path_utf8(candidate) / path_utf8(pattern).parent_path();
            const auto name = path_text(path_utf8(pattern).filename(), false);
            std::vector<fs::path> hits;
            std::error_code ec;
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && matches(path_text(it->path().filename(), false), name))
                    hits.push_back(it->path());
            std::sort(hits.begin(), hits.end());
            hits = newest_patches(hits);
            all = all && !hits.empty();
            files.insert(files.end(), hits.begin(), hits.end());
        }
        if (all)
        {
            found = path_utf8(candidate);
            return files;
        }
    }
    return {};
}
std::vector<std::string> patterns()
{
    std::vector<std::string> list;
    if (const V *v = report_view::find({"game", "packages"}); v && v->IsArray())
        for (const auto &p : v->GetArray())
            if (p.IsString())
                list.push_back(p.GetString());
    return list;
}
Opened open(const std::vector<std::string> &patterns)
{
    Opened r;
    const auto files = package_files(patterns, r.root);
    if (files.empty())
        return r; // the game is not installed: the pages go without its pictures
    std::vector<std::optional<Package>> opened(files.size());
    std::vector<std::string> errors(files.size());
    parallel_for_budgeted(
        files.size(), [&](std::size_t i) { return package_memory_cost(files[i]); }, available_physical_memory() / 8,
        [&](std::size_t i) {
            try
            {
                opened[i] = lower(path_text(files[i].extension(), false)) == ".vpk" ? open_vpk(files[i])
                                                                                     : open_rpak_mapped(files[i]);
            }
            catch (const std::exception &e)
            {
                errors[i] = path_text(files[i], false) + ": " + e.what();
            }
        });
    auto packages = std::make_shared<std::vector<Package>>();
    for (std::size_t i = 0; i < files.size(); ++i)
        if (opened[i])
            packages->push_back(std::move(*opened[i]));
        else
            r.error += (r.error.empty() ? "" : "\n") + errors[i];
    r.packages = std::move(packages);
    return r;
}
/* Every model of the VPK packages by what a port would carry over; all cores, once per game version (kept in the
   workspace cache). */
Pick measure(const Package &p, const Asset &a)
{
    const auto model = preview_tf2_model(p, a);
    Pick r;
    r.name = a.name;
    r.skins = model.skin_families.size();
    r.bodygroups = model.bodyparts.size();
    r.bones = model.bones.size();
    r.triangles = model.indices.size() / 3;
    std::array<float, 3> size{};
    for (std::size_t i = 0; i < 3; ++i)
        size[i] = model.bounds_max[i] - model.bounds_min[i];
    std::sort(size.begin(), size.end());
    r.aspect = size[2] / std::max(1e-3f, size[1]); // seen from the side, whichever way the model points
    for (const auto &m : model.materials)
        r.materials.push_back(lower(m.name));
    return r;
}
fs::path cache_file()
{
    return rsr::workspace_root() / "cache/report/examples.json";
}
std::string stamp_of(const Opened &game, const std::array<float, 2> &hero, const std::array<float, 2> &card)
{
    std::string s;
    for (const auto &p : *game.packages)
    {
        std::error_code ec;
        s += path_text(p.path, false) + "\n" + std::to_string(fs::file_size(p.path, ec)) + "\n" +
             std::to_string(fs::last_write_time(p.path, ec).time_since_epoch().count()) + "\n";
    }
    for (const float f : {hero[0], hero[1], card[0], card[1]})
        s += std::to_string(f) + "\n";
    return s;
}
Picks choose(const Opened &game, std::array<float, 2> heroShape, std::array<float, 2> cardShape)
{
    Picks r;
    const auto stamp = stamp_of(game, heroShape, cardShape);
    const auto known = [&](const std::string &name) -> std::optional<Pick> {
        for (const auto &p : *game.packages)
            if (is_vpk_package(p))
                for (const auto &a : p.assets)
                    if (a.name == name)
                        return measure(p, a);
        return std::nullopt;
    };
    try
    {
        std::error_code ec;
        if (fs::is_regular_file(cache_file(), ec))
        {
            const auto bytes = rsr::read_file(cache_file());
            J d;
            d.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            if (!d.HasParseError() && d.IsObject() && str(d, "stamp") == stamp)
            {
                if (auto name = str(d, "hero"); !name.empty())
                    r.hero = known(name);
                if (auto name = str(d, "second"); !name.empty())
                    r.second = known(name);
                if (auto name = str(d, "rig"); !name.empty())
                    r.rig = known(name);
                return r;
            }
        }
    }
    catch (const std::exception &)
    {
        r = {}; // an unreadable cache is measured again below
    }
    std::vector<std::pair<const Package *, const Asset *>> models;
    for (const auto &p : *game.packages)
        if (is_vpk_package(p))
            for (const auto &a : p.assets)
                if (lower(path_text(path_utf8(a.name).extension(), false)) == ".mdl")
                    models.push_back({&p, &a});
    std::vector<std::optional<Pick>> measured(models.size());
    map::ParallelOptions options;
    options.memory_budget_bytes = std::size_t(rsr::available_physical_memory() / 8);
    options.bytes_per_worker = 64 * 1024 * 1024;
    const auto begun = std::chrono::steady_clock::now();
    map::map_parallel_for(models.size(), options, [&](std::size_t i) {
        try
        {
            measured[i] = measure(*models[i].first, *models[i].second);
        }
        catch (const std::exception &)
        {
            // a model the reader refuses is not an example
        }
    });
    std::vector<const Pick *> order;
    for (const auto &m : measured)
        if (m && m->triangles)
            order.push_back(&*m);
    const auto rank = [](const Pick *a) { return double(a->skins) * double(a->materials.size()) * double(a->triangles); };
    std::sort(order.begin(), order.end(), [&](const Pick *a, const Pick *b) {
        return rank(a) != rank(b) ? rank(a) > rank(b) : a->name < b->name;
    });
    const auto within = [](const Pick &p, const std::array<float, 2> &r) { return p.aspect >= r[0] && p.aspect <= r[1]; };
    for (const Pick *p : order)
        if (!r.hero && within(*p, heroShape))
            r.hero = *p;
    for (const Pick *p : order)
        if (!r.second && within(*p, cardShape) && (!r.hero || p->name != r.hero->name))
            r.second = *p;
    for (const Pick *p : order)
        if (!r.rig || std::tuple{p->bones, p->triangles} > std::tuple{r.rig->bones, r.rig->triangles})
            r.rig = *p;
    std::fprintf(stderr, "[report] example models: %zu measured in %lld ms\n", order.size(),
                 (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begun)
                     .count());
    try
    {
        fs::create_directories(cache_file().parent_path());
        const auto name = [](const std::optional<Pick> &p) { return json_string(p ? p->name : std::string()); };
        std::ofstream out(cache_file(), std::ios::binary);
        out << "{\"stamp\":" << json_string(stamp) << ",\"hero\":" << name(r.hero) << ",\"second\":" << name(r.second)
            << ",\"rig\":" << name(r.rig) << "}\n";
    }
    catch (const std::exception &e)
    {
        r.error = std::string("The chosen example models could not be remembered: ") + e.what();
    }
    return r;
}
/* 1 material of the first example model that shows many texture slots, with its first textures as DDS. */
struct Swatch
{
    std::string name, asset; // what the shader calls it, and the texture itself
    ui::ThumbKey key = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> dds;
};
struct Surface
{
    std::uint64_t guid = 0;
    std::string name, error;
    std::vector<Swatch> textures;
};
Surface surface_of(const Opened &game, const Pick &pick, std::size_t wanted)
{
    Surface r;
    const auto &set = *game.packages;
    const Package *owner = nullptr;
    const Asset *material = nullptr;
    std::vector<MaterialTextureSlot> slots;
    try
    {
        for (const auto &name : pick.materials)
        {
            const auto names = model_material_candidates(name, {});
            for (const auto &p : set)
                if (!is_vpk_package(p))
                    for (const auto &a : p.assets)
                        if (a.type == "matl" &&
                            std::find(names.begin(), names.end(), material_asset_key(a.name)) != names.end())
                        {
                            auto found = material_texture_slots(set, p, a);
                            std::erase_if(found, [](const MaterialTextureSlot &t) { return !t.guid || t.name.empty(); });
                            if (found.size() > slots.size())
                                owner = &p, material = &a, slots = std::move(found);
                        }
        }
        if (!material)
            return r;
        r.guid = material->guid;
        r.name = path_text(path_utf8(material->name).stem(), false);
        for (const auto &slot : slots)
            for (const auto &p : set)
                for (const auto &a : p.assets)
                {
                    if (r.textures.size() == wanted)
                        return r;
                    if (a.guid != slot.guid || a.type != "txtr" ||
                        std::any_of(r.textures.begin(), r.textures.end(),
                                    [&](const Swatch &t) { return t.key == ui::thumb_key(a.name); }))
                        continue;
                    for (auto &f : export_rpak_texture(p, a).files)
                        if (lower(f.path).ends_with(".dds"))
                        {
                            r.textures.push_back({slot.name, path_text(path_utf8(a.name).stem(), false), ui::thumb_key(a.name),
                                                  std::make_shared<const std::vector<std::uint8_t>>(f.bytes.begin(),
                                                                                                    f.bytes.end())});
                            break;
                        }
                }
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
    }
    return r;
}
struct Game
{
    std::shared_future<Opened> opened;
    std::shared_future<Picks> picks;
    std::shared_future<Surface> surface;
};
Game &game()
{
    static Game g;
    return g;
}
/* The source game's shared packages; opened on first use. */
std::shared_future<Opened> packages()
{
    auto &g = game();
    if (!g.opened.valid())
        g.opened = std::async(std::launch::async, open, patterns()).share();
    return g.opened;
}
/* The example models, or null while they are being found. */
const Picks *picks()
{
    auto &g = game();
    if (!g.picks.valid())
        g.picks = std::async(std::launch::async,
                             [opened = packages(), hero = report_view::range("picks", "hero_aspect"),
                              card = report_view::range("picks", "card_aspect")] {
                                 const auto &o = opened.get();
                                 return o.packages ? choose(o, hero, card) : Picks{};
                             })
                      .share();
    return skit::ready(g.picks) ? &g.picks.get() : nullptr;
}
/* The example material, or null while it is being read. */
const Surface *surface(std::size_t textures)
{
    auto &g = game();
    const auto *p = picks();
    if (!p || !p->hero)
        return nullptr;
    if (!g.surface.valid())
        g.surface = std::async(std::launch::async, [opened = packages(), pick = *p->hero, textures] {
                        return surface_of(opened.get(), pick, textures);
                    }).share();
    return skit::ready(g.surface) ? &g.surface.get() : nullptr;
}
} // namespace report_game

namespace stage
{
namespace
{
struct Loaded
{
    std::shared_ptr<const ModelPreview> model; // in its reference pose
    std::shared_ptr<const ModelFacts> facts;
    std::shared_ptr<const std::vector<Package>> packages;
    std::string error;
};
std::uint32_t header_version(std::span<const std::uint8_t> b)
{
    return b.size() < 8 ? 0 : std::uint32_t(b[4]) | std::uint32_t(b[5]) << 8 | std::uint32_t(b[6]) << 16 |
                                  std::uint32_t(b[7]) << 24;
}
ModelFacts facts_of(const ModelPreview &m)
{
    ModelFacts f;
    f.vertices = m.vertices.size();
    f.triangles = m.indices.size() / 3;
    f.bones = m.bones.size();
    f.materials = m.materials.size();
    f.skins = m.skin_families.size();
    f.bodygroups = m.bodyparts.size();
    f.attachments = m.attachments.size();
    return f;
}
/* The packages a model's materials come from: its own set, or the installed source game's shared packages. */
Loaded load(ModelSource source, std::shared_ptr<const std::vector<Package>> base, std::shared_future<report_game::Opened> game)
{
    Loaded r;
    try
    {
        ModelFacts facts;
        std::string note;
        std::vector<PreviewMatrix> palette;
        std::shared_ptr<const ModelPreview> model;
        const auto studio = [&](std::span<const std::uint8_t> bytes) {
            facts = facts_of(*model);
            facts.format = "MDL v" + std::to_string(header_version(bytes));
            facts.sequences = inspect_studio_animations(bytes).size();
            auto posed = map::studio_reference_pose(bytes, *model, note, &palette);
            r.model = posed ? posed : model;
        };
        const auto package_model = [&](const std::vector<Package> &set, const Package &p, const Asset &a) {
            model = std::make_shared<const ModelPreview>(preview_model(p, a));
            facts = facts_of(*model);
            facts.format = "RMDL asset v" + std::to_string(a.version);
            auto posed = map::model_reference_pose(set, p, a, *model, note);
            r.model = posed ? posed : model;
        };
        r.packages = source.packages;
        if (!source.path.empty())
        {
            const auto file = path_utf8(source.path);
            const auto bytes = rsr::read_file(file);
            if (lower(path_text(file.extension(), false)) == ".mdl")
            {
                model = std::make_shared<const ModelPreview>(preview_tf2_model_file(file));
                studio(bytes);
                if (!r.packages && game.valid())
                    r.packages = game.get().packages;
            }
            else
            {
                auto loose = skit::load_actor_model(source.path, file, base);
                if (!loose.model)
                    throw Error(loose.error);
                model = loose.model;
                facts = facts_of(*model);
                facts.format = "RMDL v" + std::to_string(header_version(bytes));
                r.model = model;
                std::vector<std::uint64_t> seeds;
                for (const auto &m : model->materials)
                    if (m.guid)
                        seeds.push_back(m.guid);
                r.packages = skit::package_closure(base, seeds).packages;
            }
            facts.name = path_text(file.filename(), false);
        }
        else
        {
            const auto set = source.packages ? source.packages : base;
            const Package *owner = nullptr;
            const Asset *asset = nullptr;
            for (const auto &p : *set)
                for (const auto &a : p.assets)
                    if (!asset && (source.guid ? a.guid == source.guid && a.type == "mdl_" : a.name == source.name))
                        owner = &p, asset = &a;
            if (!asset)
                throw Error((source.name.empty() ? "The model" : source.name) + " is not in the opened packages");
            facts.name = path_text(path_utf8(asset->name).filename(), false);
            const auto name = facts.name;
            if (is_vpk_package(*owner))
            {
                Bytes bytes;
                model = std::make_shared<const ModelPreview>(preview_tf2_model(*owner, *asset, &bytes));
                studio(bytes);
                r.packages = set;
            }
            else
            {
                package_model(*set, *owner, *asset);
                r.packages = skit::package_closure(set, {asset->guid}).packages;
            }
            facts.name = name;
        }
        /* The bones follow the mesh into its reference pose. */
        if (r.model && palette.size() == r.model->bones.size() && !palette.empty())
        {
            auto posed = std::make_shared<ModelPreview>(*r.model);
            for (std::size_t i = 0; i < palette.size(); ++i)
            {
                const auto w = model->bones[i].world;
                const auto &m = palette[i];
                for (std::size_t row = 0; row < 3; ++row)
                    for (std::size_t col = 0; col < 4; ++col)
                        posed->bones[i].world[row * 4 + col] = m[row * 4] * w[col] + m[row * 4 + 1] * w[4 + col] +
                                                               m[row * 4 + 2] * w[8 + col] +
                                                               (col == 3 ? m[row * 4 + 3] : 0);
            }
            r.model = std::move(posed);
        }
        r.facts = std::make_shared<const ModelFacts>(std::move(facts));
    }
    catch (const std::exception &e)
    {
        r = {};
        r.error = e.what();
    }
    return r;
}
struct Slot
{
    ModelSource source;
    std::shared_ptr<const std::vector<Package>> base;
    std::shared_future<Loaded> job;
    int frame = 0;
};
/* A loose Source model brings its own materials with it or takes them from the game; others use the loaded packages. */
bool uses_loaded_packages(const ModelSource &source)
{
    return source.path.empty() ? !source.packages
                               : lower(path_text(path_utf8(source.path).extension(), false)) != ".mdl";
}
std::shared_future<Loaded> begin_load(const ModelSource &source)
{
    auto base = state().ruiPackages ? state().ruiPackages : std::make_shared<const std::vector<Package>>();
    std::shared_future<report_game::Opened> game;
    if (!source.packages && !uses_loaded_packages(source))
        game = report_game::packages();
    return std::async(std::launch::async, load, source, base, game).share();
}
struct SmallPicture
{
    std::shared_future<Loaded> job;
    int used = 0;
};
} // namespace
std::string model_format(const std::string &path)
{
    const auto file = path_utf8(path);
    const auto ext = lower(path_text(file.extension(), false));
    if (ext != ".mdl" && ext != ".rmdl")
        return {};
    std::array<char, 8> head{};
    std::ifstream in(file, std::ios::binary);
    if (!in.read(head.data(), head.size()) || std::memcmp(head.data(), "IDST", 4))
        return {};
    return (ext == ".mdl" ? "MDL v" : "RMDL v") +
           std::to_string(header_version({reinterpret_cast<const std::uint8_t *>(head.data()), head.size()}));
}
ui::ThumbResult model_thumb(const ModelSource &source, ImVec2 size)
{
    static std::map<std::string, SmallPicture> pictures;
    const auto name = source.path + '\n' + std::to_string(source.guid) + '\n' + source.name;
    static int swept = -1;
    const int now = ImGui::GetFrameCount();
    if (now != swept)
    {
        swept = now;
        std::erase_if(pictures, [now](const auto &e) {
            return now - e.second.used > 1 && (!e.second.job.valid() || skit::ready(e.second.job));
        });
    }
    auto &p = pictures[name];
    p.used = now;
    ui::ThumbResult out;
    if (!p.job.valid())
        p.job = begin_load(source);
    if (!skit::ready(p.job))
    {
        out.pending = true;
        return out;
    }
    const auto &loaded = p.job.get();
    if (!loaded.model)
    {
        out.failed = true;
        return out;
    }
    MaterialPreviewRequest request;
    request.model = loaded.model;
    request.package_set = loaded.packages ? loaded.packages : std::make_shared<const std::vector<Package>>();
    request.studio = studio_render::Textured;
    /* The picture is square and covers the box, so its side is the longer one of the box. */
    const float scale = std::max(1.f, ImGui::GetIO().DisplayFramebufferScale.x);
    return material_preview_thumb(request, unsigned(std::ceil(std::max({1.f, size.x, size.y}) * scale)));
}
ModelView model_view(const char *id, const ModelSource &source, const studio_render::View &view, ImVec2 size,
                     unsigned styles)
{
    static std::map<std::string, Slot> slots;
    ModelView out;
    const int now = ImGui::GetFrameCount();
    /* A model nobody asked for since the last drawn frame lets go of its data. */
    std::erase_if(slots, [&](const auto &entry) { return entry.first != id && entry.second.frame + 2 < now &&
                                                         skit::ready(entry.second.job); });
    if (source.empty())
        return out;
    auto &slot = slots[id];
    slot.frame = now;
    if (!slot.job.valid() || !(slot.source == source) ||
        (uses_loaded_packages(source) && state().ruiPackages && slot.base != state().ruiPackages))
    {
        slot.source = source;
        slot.base = state().ruiPackages;
        slot.job = begin_load(source);
    }
    if (!skit::ready(slot.job))
    {
        out.pending = true;
        return out;
    }
    const auto &loaded = slot.job.get();
    out.error = loaded.error;
    out.model = loaded.model;
    out.facts = loaded.facts;
    if (!loaded.model || size.x < 1 || size.y < 1)
        return out;
    MaterialPreviewRequest request;
    request.model = loaded.model;
    request.package_set = loaded.packages ? loaded.packages : std::make_shared<const std::vector<Package>>();
    out.image = material_preview_studio(id, request, view, unsigned(size.x), unsigned(size.y), styles);
    out.pending = out.image.pending;
    if (out.error.empty())
        out.error = out.image.error;
    return out;
}
void draw_bones(const ModelPreview &model, const studio_render::Projection &projection, ImVec2 a, ImVec2 b)
{
    if (!projection.width || !projection.height)
        return;
    std::shared_ptr<const studio_render::Rig> rig;
    try
    {
        rig = studio_render::rig();
    }
    catch (const std::exception &)
    {
        return; // the picture itself already reports the light rig file
    }
    const auto place = [&](const PreviewBone &bone) {
        const auto p = projection.pixel({bone.world[3], bone.world[7], bone.world[11]});
        return ImVec2{a.x + p[0] * (b.x - a.x) / float(projection.width), a.y + p[1] * (b.y - a.y) / float(projection.height)};
    };
    const auto color = [](const std::array<float, 3> &c) { return ImGui::ColorConvertFloat4ToU32({c[0], c[1], c[2], 1}); };
    // Marks keep their size on a full stage and shrink with a small picture.
    const float marks = sc() * std::clamp((b.y - a.y) / (480 * sc()), .3f, 1.f);
    dl()->PushClipRect(a, b, true);
    for (const auto &bone : model.bones)
        if (bone.parent >= 0 && std::size_t(bone.parent) < model.bones.size())
            dl()->AddLine(place(model.bones[std::size_t(bone.parent)]), place(bone), color(rig->bone_color),
                          rig->bone_width * marks);
    for (const auto &bone : model.bones)
        dl()->AddCircleFilled(place(bone), rig->joint_radius * marks, color(rig->joint_color));
    dl()->PopClipRect();
}
std::vector<Figure> figures_of(const ModelFacts &f)
{
    std::vector<Figure> list{{grouped(f.vertices), "Vertices"},          {grouped(f.triangles), "Triangles"},
                             {grouped(f.bones), "Bones"},                {grouped(f.materials), "Materials"},
                             {grouped(f.skins), "Skins"},                {grouped(f.bodygroups), "Bodygroups"},
                             {grouped(f.attachments), "Attachments"}};
    if (f.sequences)
        list.push_back({grouped(*f.sequences), "Sequences"});
    return list;
}
/* Orbit and zoom of the studio camera over a..b; the page's own controls lie over this item. */
static void orbit(Camera &camera, ImVec2 a, ImVec2 b)
{
    ImGui::SetCursorScreenPos(a);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("orbit", {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)});
    const auto &io = ImGui::GetIO();
    if (ImGui::IsItemActive() && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0))
    {
        const double step = report_view::number("stage", "orbit_degrees_per_pixel") * IM_PI / 180 / sc();
        camera.view.yaw += io.MouseDelta.x * step;
        camera.view.pitch = std::clamp(camera.view.pitch + io.MouseDelta.y * step, -IM_PI * .5, IM_PI * .5);
    }
    if (ImGui::IsItemHovered())
    {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const auto zoom = report_view::range("stage", "zoom");
        if (io.MouseWheel != 0 && zoom[1] > zoom[0])
            camera.view.zoom =
                std::clamp(camera.view.zoom * std::pow(double(report_view::number("stage", "zoom_step")), io.MouseWheel),
                           double(zoom[0]), double(zoom[1]));
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            camera.view = {};
    }
}
/* A line in the middle of the stage. */
static void stage_line(const std::string &line, bool error, ImVec2 a, ImVec2 b)
{
    if (line.empty())
        return;
    const auto t = type(Face::Body, 18);
    const auto lines = plate::wrap(t, line, (b.x - a.x) * .6f);
    float y = (a.y + b.y - 26 * sc() * float(lines.size())) * .5f, wide = 0;
    for (const auto &l : lines)
        wide = std::max(wide, width(t, l));
    const float x = (a.x + b.x - wide) * .5f;
    fill({x - 16 * sc(), y - 10 * sc()}, {x + wide + 16 * sc(), y + 26 * sc() * float(lines.size()) + 10 * sc()}, kInkPlate,
         4 * sc());
    for (const auto &l : lines)
        text(t, {x, y}, 26 * sc(), error ? rgb(0xffb4a8) : kText, l), y += 26 * sc();
}
ModelView crossing(const char *id, const Crossing &c, Camera &camera, ImVec2 a, ImVec2 b)
{
    ImGui::PushID(id);
    const float w = b.x - a.x, h = b.y - a.y;
    const float reach = c.wide * sc() * .5f + h * .25f + 4 * sc();
    Gate gate{a, b, 0, c.wide * sc()};
    gate.x = c.shown == ShowSource   ? b.x + reach
             : c.shown == ShowTarget ? a.x - reach
                                     : a.x + w * c.position;
    dl()->PushClipRect(a, b, true);
    gate_ground(gate);
    if (!c.fixed)
        orbit(camera, a, b);
    const ImVec2 pa{std::round(a.x + w * c.left), a.y}, room{b.x - pa.x, h};
    const unsigned styles = (c.style == StyleWire ? 0u : unsigned(c.style == StyleBones ? studio_render::Clay
                                                                                         : studio_render::Textured)) |
                            unsigned(studio_render::Wire);
    const auto source = model_view((std::string(id) + "/source").c_str(), c.source, camera.view, room, styles);
    ModelView target;
    if (!c.target.empty())
        target = model_view((std::string(id) + "/target").c_str(), c.target, camera.view, room, styles);
    const auto all = box(pa, b);
    const auto solid = [&](const ModelView &v, const Points &shape, ImU32 wire) {
        const auto style = c.style == StyleWire   ? studio_render::Wire
                           : c.style == StyleBones ? studio_render::Clay
                                                   : studio_render::Textured;
        const bool own = v.image.ready & unsigned(style);
        /* Until every texture is in, the wireframe stands in for the finished picture. */
        if (own || (v.image.ready & unsigned(studio_render::Wire)))
            picture(v.image.image(own ? style : studio_render::Wire), pa, b, shape,
                    own && style != studio_render::Wire ? plate::kWhite : wire);
    };
    if (source.model)
    {
        solid(source, part(all, gate, Side::Source), rgb(0x3b3f42));
        if (source.image.ready & unsigned(studio_render::Wire))
            picture(source.image.image(studio_render::Wire), pa, b, part(all, gate, Side::Band), kMint);
        solid(target.model ? target : source, part(all, gate, Side::Target), rgb(0xe9fbf7));
        if (c.style == StyleBones)
            draw_bones(*source.model, source.image.projection, pa, b);
    }
    gate_edges(gate, c.blocked);
    dl()->PopClipRect();
    const auto &error = source.error.empty() ? target.error : source.error;
    const std::string line = !error.empty()              ? error
                             : source.pending && !source.image.ready ? "Loading the model"
                             : c.source.empty()          ? c.empty
                                                         : "";
    stage_line(line, !error.empty(), a, b);
    ImGui::PopID();
    return source;
}
SurfaceView crossing(const char *id, const SurfaceCrossing &c, Camera &camera, ImVec2 a, ImVec2 b)
{
    ImGui::PushID(id);
    const float w = b.x - a.x, h = b.y - a.y;
    const Gate gate{a, b, a.x + w * c.position, c.wide * sc()};
    dl()->PushClipRect(a, b, true);
    gate_ground(gate);
    orbit(camera, a, b);
    SurfaceView out;
    const auto view = [&](const char *name, const std::optional<MaterialPreviewRequest> &request, float side, unsigned styles) {
        MaterialPreviewStudio image;
        if (request && side >= 1)
            image = material_preview_studio((std::string(id) + name).c_str(), *request, camera.view, unsigned(side), unsigned(side),
                                            styles);
        out.pending |= image.pending;
        if (out.error.empty())
            out.error = image.error;
        return image;
    };
    const auto place = [&](const MaterialPreviewStudio &image, studio_render::Style style, ImVec2 centre, float side,
                           const Points *shape, ImU32 tint) {
        if (!(image.ready & unsigned(style)))
            return;
        const ImVec2 p{std::round(centre.x - side * .5f), std::round(centre.y - side * .5f)}, q{p.x + side, p.y + side};
        picture(image.image(style), p, q, shape ? *shape : box(p, q), tint);
    };
    const float middle = (a.y + b.y) * .5f;
    if (c.pair)
    {
        // 1 picture in the middle of each side, and the wireframe of the same shape inside the gate.
        const float left = gate.x - gate.wide * .5f - a.x, right = b.x - gate.x - gate.wide * .5f;
        const float side = std::floor(std::min({h * report_view::number("stage", "pair_height"), left, right}));
        const float small_side = std::floor(gate.wide * report_view::number("stage", "pair_wire"));
        place(view("/source", c.source, side, studio_render::Textured), studio_render::Textured, {a.x + left * .5f, middle}, side,
              nullptr, plate::kWhite);
        place(view("/target", c.target, side, studio_render::Textured), studio_render::Textured, {b.x - right * .5f, middle}, side,
              nullptr, plate::kWhite);
        gate_edges(gate, c.blocked);
        place(view("/wire", c.source ? c.source : c.target, small_side, studio_render::Wire), studio_render::Wire,
              {gate.x, middle}, small_side, nullptr, c.blocked ? kRed : kMint);
    }
    else
    {
        const float side = std::floor(std::min(h, w)), half = side * .5f;
        const ImVec2 centre{gate.x, middle}, p{std::round(centre.x - half), std::round(centre.y - half)};
        const auto shape = box(p, {p.x + side, p.y + side});
        const auto from = part(shape, gate, Side::Source), band = part(shape, gate, Side::Band),
                   to = part(shape, gate, Side::Target);
        const auto source = view("/source", c.source, side, studio_render::Textured | studio_render::Wire);
        const auto target = view("/target", c.target, side, studio_render::Textured | studio_render::Wire);
        place(source, studio_render::Textured, centre, side, &from, plate::kWhite);
        place(target, studio_render::Textured, centre, side, &to, plate::kWhite);
        place(c.source ? source : target, studio_render::Wire, centre, side, &band, kMint);
        gate_edges(gate, c.blocked);
    }
    dl()->PopClipRect();
    stage_line(!out.error.empty() ? out.error : !c.source && !c.target ? c.empty : "", !out.error.empty(), a, b);
    ImGui::PopID();
    return out;
}
} // namespace stage
