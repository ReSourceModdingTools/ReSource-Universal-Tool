/* What the Camo tab works on: the camo design of the project, the models and camos of the installed game, the pictures
   of the camos, the packages of the models on screen, and the job that makes the mod. */
namespace camo
{
namespace kit = ui;
/* A camo as the list and the preview use it: a picture file of the design or a texture of a package. */
struct Pattern
{
    std::string name;
    const CamoPattern *own = nullptr;
    const CamoEntry *entry = nullptr;
    fs::path package; // of the entry
    explicit operator bool() const { return own || entry; }
};
/* The full picture of a camo, for the model view. */
struct Picture
{
    std::shared_ptr<const ui::RgbaImage> image;
    bool srgb = false;
    std::string error;
};
/* The packages a model is drawn from. */
struct ModelSet
{
    std::shared_ptr<const std::vector<Package>> packages;
    const Package *package = nullptr;
    const Asset *asset = nullptr;
    std::string error;
};
/* A material of skin 0 as the camo mask shows it. */
struct MaskRow
{
    std::uint64_t guid = 0;
    std::string name;
    bool fits = false, standard = false; // can show a camo; shows it in the camo skin of the model
};
template <class T> struct Kept
{
    std::shared_future<T> job;
    int used = 0; // the last frame that asked for it
};
struct LibraryJob
{
    std::shared_ptr<const CamoLibrary> library;
    std::unordered_map<std::uint64_t, fs::path> textures; // the package of each camo of the list
    std::string error;
};
/* A mod that is being prepared off the UI thread: the arguments of the worker. */
struct Prepared
{
    std::vector<std::string> args;
    fs::path scratch;
    std::string error;
};
struct Ui
{
    CamoDesign design, before; // before = what Undo of the last notice brings back
    std::string stored; // the text of the design as it is in the project
    std::string saved;  // the text of the design as its file or the opened project holds it
    bool opened = false;

    LibraryJob library;
    std::uint64_t version = 0; // of the index the library was read from
    std::future<LibraryJob> reading;
    std::stop_source stop;
    std::shared_ptr<std::pair<std::atomic<std::size_t>, std::atomic<std::size_t>>> progress;

    std::map<std::string, Kept<ModelSet>> sets;
    std::map<std::string, Kept<Picture>> pictures;
    std::map<std::string, Kept<std::vector<MaskRow>>> masks;
    int startedFrame = -1;

    std::string model, tried;        // the model in the view and the camo it tries on
    std::vector<std::uint64_t> mask; // of that model; empty = its camo skin
    int skin = 0;                    // the skin in the view while no camo is tried on
    int show = 0;                    // Show
    char findModel[128]{}, findCamo[128]{};
    int lighting = 0;
    bool full = false;
    MaterialPreviewOrbit orbit;
    std::string rename;
    bool openRename = false, openSave = false;
    std::string saveFolder, saveId, lastMod;
    bool choseFolder = false;
    bool ownId = false; // the id was typed, so it no longer follows the author and the name
    std::future<Prepared> preparing;
    fs::path scratch; // of the job that runs
    std::string output;
    bool waiting = false;
    std::string failure;
    std::string captureSelect;
    std::unique_ptr<std::tuple<CamoDesign, std::string, std::string, std::vector<std::uint64_t>>> lesson; // the user's, while a tutorial has the page
};
Ui &ui_state()
{
    static Ui u;
    return u;
}
constexpr const char *kDesignKey = "camos/design";
enum Show
{
    WithCamos,
    AllModels,
    InThisMod
};
std::string short_name(std::string_view asset)
{
    const auto from = asset.find_last_of("/\\");
    auto name = std::string(from == std::string_view::npos ? asset : asset.substr(from + 1));
    if (const auto dot = name.rfind('.'); dot != std::string::npos)
        name.resize(dot);
    return name;
}
std::string count_text(std::size_t n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

/* ---------------------------------------------------------------- the design in the project */
void store(State &s, Ui &u)
{
    if (u.lesson)
        return; // the practice camos of a tutorial never reach the project
    u.stored = write_camo_design(u.design, {});
    s.values[kDesignKey] = u.stored;
}
/* A name that neither the design nor the list of the game has, so that a name always means 1 camo. */
std::string free_name(const Ui &u, const std::string &wanted, std::size_t self = SIZE_MAX)
{
    auto name = camo_pattern_name(u.design, wanted, self);
    for (int n = 2; u.library.library && u.library.library->camo(camo_list_name(name)); ++n)
        name = camo_pattern_name(u.design, wanted + " " + std::to_string(n), self);
    return name;
}
/* Adds the pictures to the list. A texture array gives 1 camo for each layer. Returns what could not be read. */
std::string add_pictures(Ui &u, const std::vector<std::string> &paths)
{
    std::string refused;
    for (const auto &text : paths)
        try
        {
            const auto file = fs::absolute(path_utf8(text)).lexically_normal();
            if (!ui::thumbnail_file_supported(file))
                throw Error("not a picture RUT can read");
            ui::ThumbSource source;
            source.file = file;
            const auto info = ui::texture_source_info(source);
            if (info.cube || info.volume)
                throw Error("a camo needs a flat texture");
            const auto stem = path_text(file.stem());
            for (unsigned layer = 0; layer < std::max(1u, info.layers); ++layer)
            {
                const auto name = free_name(u, info.layers > 1 ? stem + " " + std::to_string(layer + 1) : stem);
                u.design.patterns.push_back({name, file, layer});
                u.tried = name;
            }
        }
        catch (const std::exception &e)
        {
            refused += (refused.empty() ? "" : "\n") + text + ": " + e.what();
        }
    return refused;
}
void add_or_say(State &s, Ui &u, const std::vector<std::string> &paths)
{
    const auto before = u.design.patterns.size();
    const auto refused = add_pictures(u, paths);
    if (u.design.patterns.size() != before)
        store(s, u);
    if (!refused.empty())
        kit::notify(kit::NotifyKind::Err, "Some pictures were not added", refused.c_str());
}
/* Takes the design over when the project changed. A project of the older screen, which made 1 material for each camo,
   opens with the pictures of its palette. */
void sync(State &s, Ui &u)
{
    const auto it = s.values.find(kDesignKey);
    if (u.lesson || u.opened && (it != s.values.end() ? it->second == u.stored : u.stored.empty()))
        return;
    u.opened = true;
    u.saved.clear();
    u.design = {};
    u.model.clear();
    u.tried.clear();
    u.mask.clear();
    u.ownId = false;
    if (it != s.values.end())
    {
        u.stored = it->second;
        try
        {
            if (!u.stored.empty())
                u.design = read_camo_design(u.stored, {});
            u.saved = write_camo_design(u.design, {});
        }
        catch (const std::exception &e)
        {
            kit::notify(kit::NotifyKind::Err, "The camos of this project did not open", e.what());
        }
        return;
    }
    u.stored.clear();
    const auto old = s.values.find("source-customization/palette/source");
    if (old == s.values.end())
        return;
    std::vector<std::string> paths;
    std::string line;
    for (std::istringstream in(old->second); std::getline(in, line);)
    {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
            line.pop_back();
        if (!line.empty())
            paths.push_back(line);
    }
    if (!paths.empty())
        add_or_say(s, u, paths);
}

/* ---------------------------------------------------------------- the installed game */
bool reading_library(const Ui &u)
{
    return u.reading.valid();
}
void read_library(Ui &u)
{
    const auto status = installed_asset_index_status();
    if (skit::ready(u.reading))
    {
        auto next = u.reading.get();
        if (next.library || !u.library.library)
        {
            u.library = std::move(next);
            // The packages may have changed too.
            std::erase_if(u.sets, [](const auto &each) { return skit::ready(each.second.job); });
            std::erase_if(u.masks, [](const auto &each) { return skit::ready(each.second.job); });
        }
        else
            u.library.error = next.error;
    }
    if (u.reading.valid() || status.reading || !status.version || status.version == u.version)
    {
        if (!status.version && !status.reading)
            (void)installed_asset_index(); // starts reading it
        return;
    }
    u.version = status.version;
    u.stop = {};
    u.progress = std::make_shared<std::pair<std::atomic<std::size_t>, std::atomic<std::size_t>>>();
    u.reading = std::async(std::launch::async, [stop = u.stop.get_token(), progress = u.progress] {
        LibraryJob r;
        job_log::Job log("camos", "read models and camos");
        try
        {
            const auto index = skit::scene_locator();
            auto library = std::make_shared<CamoLibrary>(
                read_camo_library(*index, stop, [&](std::size_t done, std::size_t total) {
                    progress->first = done;
                    progress->second = total;
                }));
            std::vector<std::uint64_t> guids;
            for (const auto &each : library->camos)
                guids.push_back(each.guid);
            const auto found = index->find_guids(guids);
            for (std::size_t i = 0; i < found.size() && i < guids.size(); ++i)
                for (const auto &each : found[i].candidates)
                    if (each.source.format == "rpak")
                    {
                        r.textures.emplace(guids[i], each.source.package);
                        break;
                    }
            r.library = std::move(library);
        }
        catch (const std::exception &e)
        {
            r.error = e.what();
            log.fail(r.error);
        }
        return r;
    });
}
/* An open package, shared by every picture and model that needs it while 1 of them is in use. */
std::shared_ptr<const Package> open_shared(const fs::path &path)
{
    static std::mutex mutex;
    static std::map<fs::path, std::shared_ptr<std::pair<std::mutex, std::weak_ptr<const Package>>>> files;
    std::shared_ptr<std::pair<std::mutex, std::weak_ptr<const Package>>> file;
    {
        std::scoped_lock lock(mutex);
        auto &slot = files[path];
        if (!slot)
            slot = std::make_shared<std::pair<std::mutex, std::weak_ptr<const Package>>>();
        file = slot;
    }
    std::scoped_lock lock(file->first);
    if (auto open = file->second.lock())
        return open;
    auto open = std::make_shared<const Package>(open_rpak_mapped(path));
    file->second = open;
    return open;
}

/* ---------------------------------------------------------------- camo pictures */
Pattern find_pattern(const Ui &u, const std::string &name)
{
    Pattern p{name};
    if ((p.own = u.design.pattern(name)) || !u.library.library)
        return p;
    if ((p.entry = u.library.library->camo(name)))
        if (const auto it = u.library.textures.find(p.entry->guid); it != u.library.textures.end())
            p.package = it->second;
    return p;
}
/* The DDS of a camo of a package. */
ui::ThumbSource packed_source(const fs::path &package, std::uint64_t guid)
{
    if (package.empty())
        throw Error("The texture of this camo is not in the installed game");
    const auto open = open_shared(package);
    for (const auto &asset : open->assets)
        if (asset.guid == guid && asset.type == "txtr")
            for (const auto &file : export_contextual_rpak(std::span(open.get(), 1), *open, asset, false).files)
                if (lower(path_text(path_utf8(file.path).extension())) == ".dds")
                {
                    ui::ThumbSource source;
                    source.dds = std::make_shared<const Bytes>(file.bytes);
                    return source;
                }
    throw Error("The texture of this camo cannot be read");
}
ui::RgbaImage decode(const ui::ThumbSource &source, unsigned layer, unsigned side)
{
    const auto info = ui::texture_source_info(source);
    unsigned mip = 0;
    while (side && mip + 1 < info.mips && std::max(info.width >> (mip + 1), info.height >> (mip + 1)) >= side)
        ++mip;
    return ui::decode_texture_mip(source, mip, layer);
}
ui::ThumbKey pattern_key(const Pattern &p)
{
    if (p.own)
        return ui::thumb_key("camo layer " + std::to_string(p.own->layer), ui::thumb_key_file(p.own->file));
    return ui::thumb_key("camo " + path_text(p.package, false), p.entry->guid);
}
std::function<ui::ThumbSource()> pattern_source(const Pattern &p)
{
    if (p.own)
        return [file = p.own->file] {
            ui::ThumbSource source;
            source.file = file;
            return source;
        };
    return [package = p.package, guid = p.entry->guid] { return packed_source(package, guid); };
}
void draw_pattern(const Pattern &p, ImVec2 a, ImVec2 b)
{
    if (!p)
    {
        kit::missing_picture(look::dl(), a, b);
        return;
    }
    const auto result = ui::thumbnail(
        pattern_key(p),
        [&] {
            ui::ThumbSource source;
            source.label = p.name;
            source.render = [from = pattern_source(p), layer = p.own ? p.own->layer : 0](unsigned side) {
                return decode(from(), layer, side);
            };
            return source;
        },
        ui::ThumbSize::Large);
    if (result.failed)
        kit::missing_picture(look::dl(), a, b);
    if (!result.ready)
        return;
    // The picture fills the box. The thumbnail holds it centred in a square.
    const float w = float(std::max(1u, result.width)), h = float(std::max(1u, result.height)), most = std::max(w, h);
    float u = w / most, v = h / most;
    const float box = (b.x - a.x) / std::max(1.f, b.y - a.y);
    if (u / v > box)
        u = v * box;
    else
        v = u / box;
    look::dl()->AddImage(result.texture, a, b, {.5f - u * .5f, .5f - v * .5f}, {.5f + u * .5f, .5f + v * .5f});
}
/* What was not on screen for a while is let go. Called once per frame. */
template <class T> void let_go(std::map<std::string, Kept<T>> &kept)
{
    const int now = ImGui::GetFrameCount(), patience = int(ImGui::GetIO().Framerate * 10) + 1;
    std::erase_if(kept, [&](const auto &each) { return now - each.second.used > patience && skit::ready(each.second.job); });
}
const Picture *full_picture(Ui &u, const Pattern &p)
{
    if (!p)
        return nullptr;
    auto &kept = u.pictures[std::to_string(pattern_key(p))];
    kept.used = ImGui::GetFrameCount();
    if (!kept.job.valid())
        kept.job = std::async(std::launch::async, [from = pattern_source(p), layer = p.own ? p.own->layer : 0] {
                       Picture r;
                       try
                       {
                           const auto source = from();
                           r.srgb = ui::texture_source_info(source).srgb;
                           r.image = std::make_shared<const ui::RgbaImage>(decode(source, layer, 0));
                       }
                       catch (const std::exception &e)
                       {
                           r.error = e.what();
                       }
                       return r;
                   }).share();
    return skit::ready(kept.job) ? &kept.job.get() : nullptr;
}

/* ---------------------------------------------------------------- models */
ModelSet open_model(const fs::path &file, std::uint64_t guid)
{
    ModelSet r;
    try
    {
        auto base = std::make_shared<std::vector<Package>>();
        base->push_back(*open_shared(file));
        auto set = skit::package_closure(base, {guid});
        r.packages = set.packages;
        r.error = set.error;
        if (r.packages)
            for (const auto &package : *r.packages)
                for (const auto &asset : package.assets)
                    if (!r.asset && asset.guid == guid && asset.type == "mdl_")
                    {
                        r.package = &package;
                        r.asset = &asset;
                    }
        if (!r.asset && r.error.empty())
            r.error = "The model is not in " + path_text(file.filename());
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
    }
    return r;
}
/* The packages of a model on screen; null while they open. At most 1 starts in a frame, so a fast scroll stays smooth. */
const ModelSet *model_set(Ui &u, const CamoModel &model)
{
    const auto key = model.name + '\n' + path_text(model.package, false);
    auto it = u.sets.find(key);
    if (it == u.sets.end())
    {
        if (u.startedFrame == ImGui::GetFrameCount())
            return nullptr;
        u.startedFrame = ImGui::GetFrameCount();
        it = u.sets.emplace(key, Kept<ModelSet>{}).first;
        it->second.job = std::async(std::launch::async, open_model, model.package, model.guid).share();
    }
    it->second.used = ImGui::GetFrameCount();
    return skit::ready(it->second.job) ? &it->second.job.get() : nullptr;
}
MaterialPreviewRequest model_request(const CamoModel &model, const ModelSet &set, const Picture *picture,
                                     const std::vector<std::uint64_t> &mask, int skin, int lighting)
{
    MaterialPreviewRequest r;
    r.package_set = set.packages;
    r.model_package = set.package;
    r.model_asset = set.asset;
    r.skin = unsigned(skin);
    r.lighting = lighting;
    if (!picture || !picture->image)
        return r;
    r.camo = picture->image;
    r.camo_srgb = picture->srgb;
    r.camo_materials = mask;
    r.skin = mask.empty() && model.camo_skin >= 0 ? unsigned(model.camo_skin) : 0;
    return r;
}
const std::vector<MaskRow> *mask_rows(Ui &u, const CamoModel &model, const ModelSet &set)
{
    auto &kept = u.masks[model.name];
    kept.used = ImGui::GetFrameCount();
    if (!kept.job.valid())
        kept.job = std::async(std::launch::async, [model, set, library = u.library.library] {
                       std::vector<MaskRow> rows;
                       const auto find = [&](std::uint64_t guid) -> std::pair<const Package *, const Asset *> {
                           for (const auto &package : *set.packages)
                               for (const auto &asset : package.assets)
                                   if (asset.guid == guid && asset.type == "matl")
                                       return {&package, &asset};
                           return {};
                       };
                       for (std::size_t i = 0; i < model.plain.size(); ++i)
                       {
                           const auto guid = model.plain[i];
                           bool standard = false;
                           if (i < model.camo.size())
                               if (const auto [package, asset] = find(model.camo[i]); asset)
                                   standard = material_takes_camo(material_glue_flags(*package, *asset));
                           if (const auto same = std::find_if(rows.begin(), rows.end(),
                                                              [&](const MaskRow &row) { return row.guid == guid; });
                               same != rows.end())
                           {
                               same->standard |= standard;
                               continue;
                           }
                           MaskRow row{guid};
                           row.standard = standard;
                           const auto name = library->materials.find(guid);
                           row.name =
                               name == library->materials.end() ? "Material without a name" : short_name(name->second);
                           try
                           {
                               if (const auto [package, asset] = find(guid); asset)
                               {
                                   int named = 0, filled = 0;
                                   for (const auto &slot : material_texture_slots(*set.packages, *package, *asset))
                                       if (material_detail_texture(slot.name))
                                       {
                                           ++named;
                                           filled += slot.guid != 0;
                                       }
                                   row.fits = named == 1 && filled == 1;
                               }
                           }
                           catch (const std::exception &)
                           {
                               row.fits = false; // shown as a material that cannot be added
                           }
                           rows.push_back(std::move(row));
                       }
                       return rows;
                   }).share();
    return skit::ready(kept.job) ? &kept.job.get() : nullptr;
}

/* ---------------------------------------------------------------- the mod */
Prepared prepare_mod(CamoDesign design, std::shared_ptr<const CamoLibrary> library, fs::path game, std::string output)
{
    Prepared r;
    job_log::Job log("camos", "prepare " + design.id);
    try
    {
        r.scratch = new_scratch_folder("camos");
        const ui::TextureDecodeSession session;
        for (std::size_t i = 0; i < design.patterns.size(); ++i)
        {
            auto &pattern = design.patterns[i];
            ui::ThumbSource source;
            source.file = pattern.file;
            const auto info = ui::texture_source_info(source);
            if (lower(path_text(pattern.file.extension())) == ".dds" && info.layers <= 1 && !info.cube && !info.volume)
                continue;
            const auto image = ui::decode_texture_mip(source, 0, pattern.layer);
            const auto file = r.scratch / (std::to_string(i) + ".dds");
            const auto bytes = camo_pattern_dds(image.width, image.height, image.rgba);
            write(file, std::string(bytes.begin(), bytes.end()));
            pattern.file = file;
            pattern.layer = 0;
        }
        std::vector<std::string> packages;
        for (const auto &worn : design.worn)
        {
            const auto *model = library ? library->model(worn.model) : nullptr;
            if (!model)
                throw Error(short_name(worn.model) + " is not in the installed game. Take its camo off or install its mod");
            const auto set = open_model(model->package, model->guid);
            if (!set.asset)
                throw Error(short_name(worn.model) + ": " + set.error);
            for (const auto &package : *set.packages)
                if (const auto path = path_text(package.path, false);
                    std::find(packages.begin(), packages.end(), path) == packages.end())
                    packages.push_back(path);
        }
        const auto file = r.scratch / "design.json";
        write(file, write_camo_design(design, {}));
        r.args = {"camos", "mod", "--source", path_text(file, false), "--output", output};
        if (!design.worn.empty())
            r.args.insert(r.args.end(), {"--game", path_text(game, false)});
        for (const auto &package : packages)
            r.args.insert(r.args.end(), {"--package", package});
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
        log.fail(r.error);
    }
    return r;
}
void clear_scratch(fs::path &folder)
{
    std::error_code ec;
    if (!folder.empty())
        fs::remove_all(folder, ec);
    folder.clear();
}
bool making_mod(const Ui &u)
{
    return u.preparing.valid() || u.waiting;
}
/* The jobs of this page carry the id of their action; it is found in the catalog of the worker. */
void enqueue_mod(State &s, std::vector<std::string> args)
{
    if (s.catalog.IsObject() && s.catalog.HasMember("tools"))
    {
        const auto &tools = s.catalog["tools"];
        for (int tool = 0; tool < int(tools.Size()); ++tool)
            for (int action = 0; str(tools[tool], "id") == args[0] && action < int(tools[tool]["actions"].Size()); ++action)
                if (str(tools[tool]["actions"][action], "id") == args[1])
                {
                    const auto was = std::pair{s.tool, s.action};
                    s.tool = tool;
                    s.action = action;
                    enqueue(s, std::move(args));
                    std::tie(s.tool, s.action) = was;
                    return;
                }
    }
    throw Error("RUT is still starting. Try again in a moment");
}
void fail_mod(Ui &u, const std::string &why)
{
    u.failure = why;
    kit::notify(kit::NotifyKind::Err, "The mod was not saved", why.c_str());
}
void watch_mod(State &s, Ui &u)
{
    if (skit::ready(u.preparing))
    {
        auto ready = u.preparing.get();
        u.scratch = ready.scratch;
        try
        {
            if (!ready.error.empty())
                throw Error(ready.error);
            s.systemResults.erase("camos/mod");
            {
                std::scoped_lock lock(s.mutex);
                s.systemsOutput.erase("camos");
            }
            enqueue_mod(s, std::move(ready.args));
            u.waiting = true;
        }
        catch (const std::exception &e)
        {
            clear_scratch(u.scratch);
            fail_mod(u, e.what());
        }
    }
    if (!u.waiting)
        return;
    const auto result = s.systemResults.find("camos/mod");
    if (result == s.systemResults.end())
    {
        // Cancelled before its turn: jobs of other pages may still run or wait.
        if (!jobs_active(s, RePaintPage) && !(s.activeSystem && s.current.page == RePaintPage))
        {
            u.waiting = false;
            clear_scratch(u.scratch);
        }
        return;
    }
    u.waiting = false;
    clear_scratch(u.scratch);
    if (result->second.second == 0)
    {
        u.lastMod = u.output;
        u.failure.clear();
        kit::notify(kit::NotifyKind::Ok, "The mod is saved", u.output.c_str());
        return;
    }
    std::string last, line;
    {
        std::scoped_lock lock(s.mutex);
        for (std::istringstream in(s.systemsOutput["camos"]); std::getline(in, line);)
            if (line.find_first_not_of(" \t\r") != std::string::npos)
                last = line;
    }
    fail_mod(u, last.empty() ? "See the log" : last);
}
bool loading()
{
    auto &u = ui_state();
    const auto busy = [](const auto &kept) {
        return std::any_of(kept.begin(), kept.end(), [](const auto &each) { return !skit::ready(each.second.job); });
    };
    return installed_asset_index_status().reading || reading_library(u) || busy(u.sets) || busy(u.pictures) ||
           busy(u.masks) || making_mod(u);
}
void shutdown()
{
    auto &u = ui_state();
    u.stop.request_stop();
    if (u.reading.valid())
        u.reading.wait();
    if (u.preparing.valid())
        clear_scratch(u.scratch = u.preparing.get().scratch);
    u.pictures.clear();
    u.masks.clear();
    u.sets.clear();
}
