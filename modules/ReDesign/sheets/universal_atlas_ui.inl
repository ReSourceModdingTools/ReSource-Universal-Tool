// Original, native ImGui atlas workspace. Image decoding and packing run off the UI thread.
namespace AtlasWorkspace
{
struct JobProgress
{
    std::atomic<unsigned> done{0}, total{1};
    std::mutex mutex;
    std::string label;
};
struct SourceStamp
{
    fs::path path;
    std::uint64_t bytes = 0;
    fs::file_time_type modified;
    std::string sha256;
    bool operator==(const SourceStamp &) const = default;
};
struct PreviewRun
{
    AtlasResult atlas;
    std::vector<SourceStamp> sources;
};
SourceStamp fingerprint_source(const fs::path &input)
{
    const auto path = fs::canonical(input);
    if (!fs::is_regular_file(path))
        throw Error("This image is not a file: " + path_text(input));
    const auto size = fs::file_size(path);
    const auto modified = fs::last_write_time(path);
    auto bytes = read_file(path);
    if (bytes.size() != size || fs::file_size(path) != size || fs::last_write_time(path) != modified ||
        fs::canonical(input) != path)
        throw Error("An image changed while it was read: " + path_text(input) + ". Try again");
    return {path, size, modified, sha256_hex(bytes)};
}
// Sources are read and hashed in parallel. Results keep input order and the first failing input (by order) is
// reported, so the stamps and errors are identical to a sequential pass.
std::vector<SourceStamp> fingerprint_sources(const std::vector<fs::path> &paths)
{
    if (paths.empty())
        throw Error("Add images before building"); // per-format count limits are enforced by the atlas builder
    std::vector<SourceStamp> result(paths.size());
    std::vector<std::exception_ptr> failures(paths.size());
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t i; (i = next.fetch_add(1)) < paths.size();)
            try
            {
                result[i] = fingerprint_source(paths[i]);
            }
            catch (...)
            {
                failures[i] = std::current_exception();
            }
    };
    {
        const auto workers = std::min<std::size_t>(paths.size(), std::max(1u, std::thread::hardware_concurrency()));
        std::vector<std::jthread> pool;
        pool.reserve(workers - 1);
        for (std::size_t k = 1; k < workers; ++k)
            pool.emplace_back(rsr::job_log::carried(work));
        work();
    }
    for (auto &failure : failures)
        if (failure)
            std::rethrow_exception(failure);
    return result;
}
void write_source_evidence(const fs::path &output, const std::vector<SourceStamp> &stamps)
{
    J evidence;
    evidence.SetObject();
    auto &allocator = evidence.GetAllocator();
    evidence.AddMember("schema", "resource-native-source-evidence-v1", allocator);
    V inputs(rapidjson::kArrayType);
    for (const auto &stamp : stamps)
    {
        V input(rapidjson::kObjectType);
        auto path = path_text(stamp.path, false);
        input.AddMember("path", V(path.c_str(), allocator), allocator);
        input.AddMember("sha256", V(stamp.sha256.c_str(), allocator), allocator);
        inputs.PushBack(input, allocator);
    }
    evidence.AddMember("inputs", inputs, allocator);
    // A sheet that is saved again into its own folder replaces its files, this one too.
    write(output / ".atlas-source-evidence.json", json(evidence));
}
namespace kit = rsr::ui;
/* ui3 M6 Atlas (design 4.8, mockup atlas_d): frames panel with auto-grouped folders and real thumbnails, atlas canvas
   beside a Flipbook or Texture inspector pane, Frame, Sheet and Export tabs on the right. Multiple sheets are kept as a
   stash of inactive sheets; the active sheet always lives in Ui so the packing and export jobs stay unchanged. */
struct FrameMeta
{
    std::string folder;
    int tag = 0;
    kit::ThumbKey thumb = 0;
};
struct Group
{
    std::string name;
    bool autoGrouped = false, open = true;
    std::vector<int> items, shown;
};
struct Row
{
    int group = 0, first = 0, count = 0;
    bool header = false;
    float y = 0, h = 0;
};
/* Whose sheet it is while a tutorial runs: the user's, the tutorial's own, or the user's sheet to go back to. */
enum class SheetRole
{
    User,
    Tutorial,
    Return
};
/* What an export writes: a sheet with images is unsaved while it differs from its last export. */
struct Arrangement
{
    std::vector<fs::path> sources;
    std::vector<std::string> names;
    AtlasOptions options;
    std::string name;
    bool operator==(const Arrangement &) const = default;
};
struct Sheet
{
    Arrangement exported;
    int lastJob = 0;
    std::string lastJobText, lastExport, status, error;
    std::vector<fs::path> sources;
    std::vector<std::string> names;
    std::vector<FrameMeta> meta;
    std::vector<AtlasImage> cache;
    AtlasOptions options;
    bool limitChosen = false; // the person set the UI image limit, so it no longer follows the game
    std::optional<AtlasResult> result;
    GpuTexture texture;
    std::vector<SourceStamp> sourceStamps;
    bool dirty = true;
    SheetRole role = SheetRole::User;
    std::string name = "my_atlas", output;
};
enum class Panel
{
    None,
    Images,
    Pack,
    View,
    Sheets,
    Purpose,
    Size,
    Log,
    Rename,
    Group,
    Clear
};
struct Ui
{
    Panel panel = Panel::None;
    bool filters = false, folders = false, tags = false, scrollPanel = false;
    std::vector<fs::path> sources;
    std::vector<std::string> names;
    std::vector<AtlasImage> cache;
    AtlasOptions options;
    bool limitChosen = false; // the person set the UI image limit, so it no longer follows the game
    std::optional<AtlasResult> result;
    std::future<PreviewRun> worker;
    std::future<void> exporter;
    std::future<std::vector<SourceStamp>> exportVerifier;
    std::shared_ptr<JobProgress> progress;
    std::vector<std::string> pendingNames;
    std::vector<std::string> exportInputs, exportOutputs;
    std::vector<SourceStamp> sourceStamps, exportStamps;
    std::vector<fs::path> exportSourcePaths;
    GpuTexture texture;
    int selected = -1;
    bool dirty = true, outlines = true, checker = true, playing = false;
    bool details = false;  // the full workspace instead of the short view
    bool autoBuild = true; // the short view packs the sheet again; off after a try, so a failure is not repeated
    bool saveRequest = false; // Yes was answered when RUT was closed
    float initialInspectorZoom = 0;
    bool captureLoaded = false;
    SheetRole role = SheetRole::User;
    float zoom = 1;
    double clock = 0;
    unsigned frame = 0;
    std::string name = "my_atlas", output, error, status;
    Arrangement exported, exporting; /* the sheet as last exported, and as the running export writes it */
    /* M6 organisation and view state */
    std::vector<FrameMeta> meta;
    std::vector<char> picked;
    int pickedCount = 0;
    std::vector<int> srcRect, rectSrc;
    std::vector<Group> groups;
    std::vector<Row> rows;
    std::vector<std::string> closedGroups;
    bool layoutDirty = true, rowsDirty = true;
    int rowsCols = 0;
    float rowsTotal = 0, rowsWidth = 0, rowsHeight = 0, rowsScale = 0;
    char filter[96]{};
    int tagMask = 0;
    std::vector<Sheet> sheets;
    int sheet = 0;
    int previewMode = 0, propTab = 0;
    bool onion = false, padOverlay = true;
    ImVec2 pan{0, 0};
    unsigned buildRev = 1;
    kit::TextureView inspect, previous;
    kit::TexturePlacement placement;
    int inspectSource = -2;
    unsigned inspectRev = 0;
    bool openRename = false, openGroup = false, openClear = false;
    char renameBuf[128]{};
    int renameStart = 0;
    char groupBuf[96]{};
    std::string lastExport;
    ImTextureData *testTex = nullptr;
    int pressSrc = -1;
    int lastJob = 0;
    std::string lastJobText;
    float testJob = -2;
};
Ui &ui()
{
    static Ui s;
    return s;
}
/* A tutorial works on its own sheets. Everything it changes in the view is kept here and put back when it ends. */
struct TutorialDisclosure
{
    int want = -1, before = -1; /* -1: nothing to do, nothing remembered */
};
struct TutorialSession
{
    bool active = false, closing = false;
    TutorialDisclosure more, registry, sizes[2];
    std::map<std::string, std::vector<fs::path>> files; /* images of each example folder */
    std::set<std::string> complete;                     /* example folders that were loaded in full */
    int reveal = -1;
    Panel confirm = Panel::None; /* the open rename or group panel to confirm */
    bool details = false;
    bool searchBack = false;     /* the user's search text goes back once more after the field has drawn */
    /* the user's view */
    Panel panel = Panel::None;
    bool filters = false, outlines = true, checker = true, onion = false, padOverlay = true, maximized = false;
    std::string filter;
    int tagMask = 0, previewMode = 0, propTab = 0, selected = -1;
    unsigned frame = 0;
    float zoom = 1;
    ImVec2 pan{0, 0};
    std::vector<char> picked;
    std::vector<std::string> closedGroups;
};
TutorialSession &tutorial()
{
    static TutorialSession q;
    return q;
}
bool tutorial_sheet(const Ui &s)
{
    return s.role == SheetRole::Tutorial;
}
const char *panel_key(Panel panel)
{
    static const char *const keys[] = {"none", "images", "pack",   "view",  "sheets", "purpose",
                                       "size", "log",    "rename", "group", "confirm"};
    return keys[int(panel)];
}
/* Opens or closes a chevron or size list for a tutorial and remembers how the user had it. Call before the widget. */
void tutorial_disclose(TutorialDisclosure &x, ImGuiID key)
{
    auto &q = tutorial();
    if (!q.active && x.before < 0)
        return;
    auto *storage = ImGui::GetStateStorage();
    if (q.active && x.before < 0)
        x.before = storage->GetBool(key);
    if (x.want >= 0)
        storage->SetBool(key, x.want != 0);
    x.want = -1;
    if (!q.active)
    {
        storage->SetBool(key, x.before != 0);
        x.before = -1;
    }
}
/* True once when a tutorial confirms this panel, as Enter in its text field would. */
bool tutorial_confirms(const Ui &s, Panel panel)
{
    auto &q = tutorial();
    if (q.confirm != panel)
        return false;
    q.confirm = Panel::None;
    return tutorial_sheet(s);
}
bool busy()
{
    auto &s = ui();
    return s.worker.valid() || s.exporter.valid() || s.exportVerifier.valid();
}
void shutdown()
{
    auto &s = ui();
    if (s.worker.valid())
        s.worker.wait();
    if (s.exporter.valid())
        s.exporter.wait();
    if (s.exportVerifier.valid())
        s.exportVerifier.wait();
    s.texture = {};
    for (auto &sheet : s.sheets)
        sheet.texture = {};
}
bool supported(const fs::path &p)
{
    auto ext = lower(path_text(p.extension()));
    return ext == ".png" || ext == ".tga" || ext == ".bmp" || ext == ".jpg" || ext == ".jpeg" || ext == ".tif" ||
           ext == ".tiff" || ext == ".dds" || ext == ".vtf";
}
kit::ThumbKey file_thumb_key(const fs::path &p)
{
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return kit::thumb_key(path_text(p, false), ec ? 0 : std::uint64_t(t.time_since_epoch().count()));
}
/* Keeps the per-frame metadata parallel to sources (other modules call add() directly). */
void sync_meta(Ui &s)
{
    const auto n = s.sources.size();
    if (s.meta.size() != n)
    {
        const auto old = s.meta.size();
        s.meta.resize(n);
        for (auto i = old; i < n; ++i)
            s.meta[i].thumb = file_thumb_key(s.sources[i]);
        s.layoutDirty = true;
    }
    if (s.picked.size() != n)
    {
        s.picked.resize(n, 0);
        s.pickedCount = 0;
        for (char c : s.picked)
            s.pickedCount += c ? 1 : 0;
    }
    if (s.selected >= int(n))
        s.selected = -1;
}
/* Files and folders (dropped folders are expanded recursively). */
void add(std::vector<fs::path> paths)
{
    auto &s = ui();
    std::vector<fs::path> files;
    for (auto &p : paths)
    {
        std::error_code ec;
        if (fs::is_directory(p, ec))
        {
            for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (it->is_regular_file(ec) && supported(it->path()))
                    files.push_back(it->path());
        }
        else
            files.push_back(p);
    }
    std::sort(files.begin(), files.end());
    std::set<std::wstring> known;
    for (const auto &source : s.sources)
        known.insert(source.lexically_normal().native());
    const auto before = s.sources.size();
    for (auto &p : files)
    {
        if (!supported(p))
            continue;
        p = fs::absolute(p).lexically_normal();
        if (known.insert(p.native()).second)
        {
            s.sources.push_back(p);
            s.names.push_back(path_text(p.stem()));
            s.dirty = s.autoBuild = true;
            s.cache.clear();
        }
    }
    sync_meta(s);
    if (s.sources.size() > before)
        RSR_TUT_EVENT("atlas.frames_added");
    if (s.selected < 0 && !s.sources.empty())
    {
        s.selected = 0;
        s.picked[0] = 1;
        s.pickedCount = 1;
        s.propTab = 0;
    }
}
/* Whether the detected game loads the plugin that raises the UI image limit. Read again for another game and before
   each build. */
const map::PluginState &limit_plugin(bool again = false)
{
    static fs::path game;
    static std::optional<map::PluginState> found;
    if (auto now = map::watched_game_folder(); again || !found || now != game)
    {
        try
        {
            found = map::plugin_state(now, UiImageLimitPlugin::file);
        }
        catch (const std::exception &e)
        {
            found = map::PluginState{now, false, e.what()};
        }
        game = std::move(now);
    }
    return *found;
}
/* The number of UI images this sheet can count on: the raised limit when it is on, or when the game has the plugin and
   nobody said otherwise. */
unsigned image_limit(const Ui &s)
{
    return atlas_ui_capacity(s.options.expanded_ui_registry || !s.limitChosen && limit_plugin().loads);
}
void build()
{
    auto &s = ui();
    if (busy() || s.sources.empty())
        return;
    // A sheet asks for the plugin only when it does not fit without it.
    if (s.options.mode == AtlasMode::ui && !s.limitChosen && !s.options.expanded_ui_registry &&
        std::uint64_t(s.options.existing_ui_entries) + s.sources.size() > atlas_ui_capacity(false))
        s.options.expanded_ui_registry = limit_plugin(true).loads;
    s.error.clear();
    s.autoBuild = false;
    s.progress = std::make_shared<JobProgress>();
    auto paths = s.sources;
    s.pendingNames = s.names;
    auto names = s.names;
    auto cached = s.cache;
    auto cachedStamps = s.sourceStamps;
    auto options = s.options;
    auto progress = s.progress;
    s.worker =
        std::async(std::launch::async, [paths = std::move(paths), names = std::move(names), images = std::move(cached),
                                        cachedStamps = std::move(cachedStamps), options, progress,
                                        name = s.name]() mutable {
            return rsr::job_log::run("atlas", "preview of " + name, nullptr, [&] {
            {
                std::scoped_lock lock(progress->mutex);
                progress->label = "Checking the images";
            }
            rsr::job_log::step("Check images");
            auto stamps = fingerprint_sources(paths);
            if (stamps != cachedStamps)
                images.clear();
            if (images.empty())
            {
                rsr::job_log::step("Read images", paths.size());
                images = load_atlas_images(paths, [&](unsigned done, unsigned total, std::string_view label) {
                    progress->done = done;
                    progress->total = std::max(1u, total);
                    std::scoped_lock lock(progress->mutex);
                    progress->label = label;
                });
            }
            if (fingerprint_sources(paths) != stamps)
                throw Error("An image changed while it was read. Build the sheet again");
            // Single-plane images have editable logical identities. Expanded DDS/VTF planes retain unique suffixes.
            std::map<std::wstring, std::size_t> sourceIndex;
            for (std::size_t i = 0; i < paths.size(); ++i)
                sourceIndex.emplace(paths[i].lexically_normal().native(), i);
            for (auto &image : images)
                if (const auto it = sourceIndex.find(image.source.lexically_normal().native());
                    it != sourceIndex.end())
                {
                    const auto i = it->second;
                    auto original = path_text(paths[i].stem());
                    if (image.name == original)
                        image.name = names[i];
                    else if (image.name.starts_with(original))
                        image.name = names[i] + image.name.substr(original.size());
                }
            {
                std::scoped_lock lock(progress->mutex);
                progress->label = "Packing the sheet";
            }
            rsr::job_log::step("Pack");
            return rsr::job_log::item("atlas", name, [&] {
                return PreviewRun{create_atlas(std::move(images), options), std::move(stamps)};
            }, false);
            });
        });
}
/* The folder this sheet was saved to or opened from, empty when it has none. A sheet with another name is another
   sheet. */
std::string own_folder(const Ui &s)
{
    std::error_code ec;
    return !s.lastExport.empty() && fs::is_regular_file(path_utf8(s.lastExport) / path_utf8(s.name + ".atlas.json"), ec)
               ? s.lastExport
               : std::string();
}
/* Where a save into `folder` goes: the own folder of the sheet is brought up to date, any other folder that exists stays
   as it is and the next free number is used. */
std::string save_folder(const Ui &s, const fs::path &folder)
{
    const auto own = own_folder(s);
    std::error_code ec;
    return !own.empty() && fs::equivalent(folder, path_utf8(own), ec) ? own : free_folder(folder);
}
void start_export()
{
    auto &s = ui();
    if (busy() || !s.result || s.dirty)
        return;
    auto out = path_utf8(s.output);
    if (out.empty())
        throw Error("Choose a folder for the sheet");
    s.output = save_folder(s, out);
    out = path_utf8(s.output);
    auto result = *s.result;
    auto name = s.name;
    s.exporting = {s.sources, s.names, s.options, s.name};
    s.exportInputs.clear();
    s.exportOutputs.clear();
    s.exportStamps = s.sourceStamps;
    if (s.exportStamps.empty())
        throw Error("Build the sheet before you save it");
    s.exportSourcePaths = s.sources;
    for (const auto &source : s.exportStamps)
        s.exportInputs.push_back(path_text(source.path, false));
    for (const auto &relative : {std::string("build.json"), std::string(".atlas-source-evidence.json"), name + ".png",
                                 name + ".atlas.json", "texture/atlases/" + name + ".dds",
                                 result.options.mode == AtlasMode::ui ? "ui_image/atlases/" + name + ".json"
                                                                      : "texture_anim/" + name + ".txan"})
        s.exportOutputs.push_back(path_text(fs::absolute(out / path_utf8(relative)), false));
    auto expected = s.exportStamps;
    auto paths = s.sources;
    s.exporter = std::async(std::launch::async, [result = std::move(result), out, name, expected = std::move(expected),
                                                 paths = std::move(paths)] {
        rsr::job_log::run("atlas", "export " + name, nullptr, [&] {
        rsr::job_log::step("Check images");
        if (fingerprint_sources(paths) != expected)
            throw Error("An image changed after the sheet was built. Build it again, then save");
        rsr::job_log::step("Write", 1);
        rsr::job_log::item("atlas", name, [&] { export_atlas(result, out, name); });
        if (fingerprint_sources(paths) != expected)
            throw Error("An image changed while the sheet was saved. Build the sheet again, then save");
        write_source_evidence(out, expected);
        });
    });
}
void remember_sheet(const std::string &folder);
void finish_export(bool passed)
{
    auto &s = ui();
    s.lastJob = passed ? 3 : 4;
    s.lastJobText = passed ? s.output : s.error;
    if (!passed)
    {
        s.dirty = true;
        s.cache.clear();
        s.sourceStamps.clear();
    }
    else
    {
        s.status = "Saved in " + s.output;
        s.lastExport = s.output;
        s.exported = std::move(s.exporting);
        if (!tutorial_sheet(s))
            remember_sheet(s.output);
        kit::notify(kit::NotifyKind::Ok, "The sheet is saved", s.name.c_str());
    }
    universal_record_outputs("atlas", "export", s.exportInputs, passed ? s.exportOutputs : std::vector<std::string>{},
                             passed ? 0 : 2);
    s.exportInputs.clear();
    s.exportOutputs.clear();
    s.exportStamps.clear();
    s.exportSourcePaths.clear();
}
void collect_exports()
{
    auto &s = ui();
    if (s.exporter.valid() && s.exporter.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            s.exporter.get();
            auto paths = s.exportSourcePaths;
            s.exportVerifier =
                std::async(std::launch::async, [paths = std::move(paths)] { return fingerprint_sources(paths); });
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
            finish_export(false);
        }
    }
    if (s.exportVerifier.valid() && s.exportVerifier.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        bool passed = false;
        try
        {
            if (s.exportVerifier.get() != s.exportStamps)
                throw Error("An image changed while the sheet was saved. Build the sheet again, then save");
            passed = true;
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
        finish_export(passed);
    }
}
void collect(ID3D11Device *device)
{
    auto &s = ui();
    if (s.worker.valid() && s.worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto run = s.worker.get();
            s.result = std::move(run.atlas);
            s.sourceStamps = std::move(run.sources);
            s.cache = s.result->images;
            s.texture = upload_dds(device, atlas_dds(s.result->width, s.result->height, s.result->rgba, false));
            s.dirty = s.pendingNames != s.names;
            s.autoBuild |= s.dirty;
            s.pendingNames.clear();
            s.result->options.duration = s.options.duration;
            s.result->options.loop = s.options.loop;
            s.status = s.dirty ? "Changed while it was packed" : "Ready";
            s.frame = 0;
            s.clock = 0;
            ++s.buildRev;
            s.layoutDirty = true;
            s.lastJob = 1;
            s.lastJobText = "Packed " + std::to_string(s.result->rects.size()) + " frames";
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
            s.dirty = true;
            s.cache.clear();
            s.sourceStamps.clear();
            s.lastJob = 2;
            s.lastJobText = e.what();
        }
    }
    collect_exports();
}

/* ---------------------------------------------------------------- helpers */
bool particles(const Ui &s)
{
    return s.options.mode == AtlasMode::particles;
}
ImU32 identity()
{
    return kit::module_info(kit::Module::ReDesign).color;
}
ImU32 tag_color(int tag)
{
    static const ImU32 c[6] = {0,
                               IM_COL32(224, 95, 95, 255),
                               IM_COL32(217, 164, 65, 255),
                               IM_COL32(124, 196, 106, 255),
                               IM_COL32(76, 141, 255, 255),
                               IM_COL32(176, 120, 230, 255)};
    return c[std::clamp(tag, 0, 5)];
}
const char *tag_name(int tag)
{
    static const char *const n[6] = {"None", "Red", "Amber", "Green", "Blue", "Violet"};
    return n[std::clamp(tag, 0, 5)];
}
bool has_tex(Ui &s)
{
    return s.texture.GetSRV() || s.testTex;
}
ImTextureRef atlas_tex(Ui &s)
{
    if (auto *srv = s.texture.GetSRV())
        return ImTextureRef((ImTextureID)(intptr_t)srv);
    ImTextureRef r;
    r._TexData = s.testTex;
    return r;
}
unsigned frame_count(const Ui &s)
{
    return s.result ? unsigned(s.result->rects.size()) : unsigned(s.sources.size());
}
bool rect_uv(const Ui &s, int r, ImVec2 &uv0, ImVec2 &uv1)
{
    if (!s.result || r < 0 || r >= int(s.result->rects.size()))
        return false;
    const auto &a = *s.result;
    const auto &q = a.rects[r];
    uv0 = {float(q.x) / a.width, float(q.y) / a.height};
    uv1 = {float(q.x + q.width) / a.width, float(q.y + q.height) / a.height};
    return true;
}
/* Aspect-fit image rect inside a box. */
void fit(ImVec2 lo, ImVec2 hi, float w, float h, ImVec2 &a, ImVec2 &b)
{
    const float bw = hi.x - lo.x, bh = hi.y - lo.y;
    const float k = std::min(bw / std::max(1.f, w), bh / std::max(1.f, h));
    const ImVec2 sz{w * k, h * k};
    a = {lo.x + (bw - sz.x) * .5f, lo.y + (bh - sz.y) * .5f};
    b = {a.x + sz.x, a.y + sz.y};
}
bool contains_nocase(const std::string &text, const char *needle)
{
    if (!*needle)
        return true;
    const size_t n = std::strlen(needle);
    if (n > text.size())
        return false;
    for (size_t i = 0; i + n <= text.size(); ++i)
    {
        size_t k = 0;
        while (k < n && std::tolower((unsigned char)text[i + k]) == std::tolower((unsigned char)needle[k]))
            ++k;
        if (k == n)
            return true;
    }
    return false;
}
std::string auto_key(std::string_view n)
{
    size_t e = n.size();
    while (e && std::isdigit((unsigned char)n[e - 1]))
        --e;
    if (e == n.size())
        return {};
    while (e && (n[e - 1] == '_' || n[e - 1] == '-' || n[e - 1] == ' ' || n[e - 1] == '.'))
        --e;
    return std::string(n.substr(0, e));
}
void remap(Ui &s)
{
    s.inspectSource = -2;
    s.srcRect.assign(s.sources.size(), -1);
    s.rectSrc.clear();
    if (!s.result)
        return;
    std::map<std::wstring, int> index;
    for (int i = 0; i < int(s.sources.size()); ++i)
        index.emplace(s.sources[i].native(), i);
    s.rectSrc.assign(s.result->rects.size(), -1);
    for (int r = 0; r < int(s.result->rects.size()); ++r)
    {
        const auto &image = s.result->images[s.result->rects[r].input];
        auto it = index.find(image.source.native());
        if (it == index.end())
            continue;
        s.rectSrc[r] = it->second;
        if (s.srcRect[it->second] < 0)
            s.srcRect[it->second] = r;
    }
}
void rebuild_groups(Ui &s)
{
    for (const auto &g : s.groups)
    {
        auto it = std::find(s.closedGroups.begin(), s.closedGroups.end(), g.name);
        if (!g.open && it == s.closedGroups.end())
            s.closedGroups.push_back(g.name);
        else if (g.open && it != s.closedGroups.end())
            s.closedGroups.erase(it);
    }
    s.groups.clear();
    std::vector<int> loose;
    std::map<std::string, std::size_t> byName;
    for (int i = 0; i < int(s.sources.size()); ++i)
    {
        const bool manual = !s.meta[i].folder.empty();
        std::string key = manual ? s.meta[i].folder : auto_key(s.names[i]);
        if (key.empty())
        {
            loose.push_back(i);
            continue;
        }
        const auto [slot, created] = byName.try_emplace(key, s.groups.size());
        if (created)
            s.groups.push_back({std::move(key), !manual});
        auto &group = s.groups[slot->second];
        if (!created && manual)
            group.autoGrouped = false;
        group.items.push_back(i);
    }
    for (auto it = s.groups.begin(); it != s.groups.end();)
    {
        if (it->autoGrouped && it->items.size() < 2)
        {
            loose.insert(loose.end(), it->items.begin(), it->items.end());
            it = s.groups.erase(it);
        }
        else
            ++it;
    }
    if (!loose.empty())
    {
        std::sort(loose.begin(), loose.end());
        s.groups.push_back({"unsorted", false});
        s.groups.back().items = std::move(loose);
    }
    for (auto &g : s.groups)
        g.open = std::find(s.closedGroups.begin(), s.closedGroups.end(), g.name) == s.closedGroups.end();
    remap(s);
    s.layoutDirty = false;
    s.rowsDirty = true;
}
void rebuild_rows(Ui &s, int cols, float card, float gap, float headerH)
{
    s.rows.clear();
    float y = 0;
    const bool filtering = s.filter[0] || s.tagMask;
    for (int g = 0; g < int(s.groups.size()); ++g)
    {
        auto &group = s.groups[g];
        group.shown.clear();
        for (int i : group.items)
            if (contains_nocase(s.names[i], s.filter) && (!s.tagMask || ((s.tagMask >> s.meta[i].tag) & 1)))
                group.shown.push_back(i);
        if (group.shown.empty() && filtering)
            continue;
        s.rows.push_back({g, 0, 0, true, y, headerH});
        y += headerH;
        if (group.open)
            for (int k = 0; k < int(group.shown.size()); k += cols)
            {
                s.rows.push_back({g, k, std::min(cols, int(group.shown.size()) - k), false, y, card + gap});
                y += card + gap;
            }
    }
    s.rowsTotal = y;
    s.rowsCols = cols;
    s.rowsDirty = false;
}
void count_picked(Ui &s)
{
    s.pickedCount = 0;
    for (char c : s.picked)
        s.pickedCount += c ? 1 : 0;
}
void pick_item(Ui &s, int i, bool ctrl, bool shift)
{
    if (i < 0 || i >= int(s.sources.size()))
        return;
    if (s.panel == Panel::Group || s.panel == Panel::Rename)
        s.panel = Panel::None;
    s.folders = s.tags = false;
    if (shift && s.selected >= 0)
    {
        const int lo = std::min(i, s.selected), hi = std::max(i, s.selected);
        if (!ctrl)
            std::fill(s.picked.begin(), s.picked.end(), char(0));
        for (int k = lo; k <= hi; ++k)
            s.picked[k] = 1;
    }
    else if (ctrl)
        s.picked[i] ^= 1;
    else
    {
        std::fill(s.picked.begin(), s.picked.end(), char(0));
        s.picked[i] = 1;
    }
    s.selected = i;
    count_picked(s);
    RSR_TUT_EVENT("atlas.selection_changed");
    if (i < int(s.srcRect.size()) && s.srcRect[i] >= 0)
    {
        s.frame = unsigned(s.srcRect[i]);
        s.playing = false;
    }
}
template <class V> void permute(V &v, const std::vector<int> &order)
{
    V out;
    out.reserve(order.size());
    for (int i : order)
        out.push_back(std::move(v[i]));
    v = std::move(out);
}
void apply_order(Ui &s, const std::vector<int> &order)
{
    if (s.panel == Panel::Group || s.panel == Panel::Rename)
        s.panel = Panel::None;
    const int sel = s.selected;
    permute(s.sources, order);
    permute(s.names, order);
    permute(s.meta, order);
    permute(s.picked, order);
    s.selected = -1;
    for (int k = 0; k < int(order.size()); ++k)
        if (order[k] == sel)
        {
            s.selected = k;
            break;
        }
    count_picked(s);
    s.cache.clear();
    s.dirty = s.autoBuild = true;
    s.layoutDirty = true;
    remap(s);
}
/* Moves the dragged frame (or the whole selection when the dragged frame is selected) before target. */
void move_to(Ui &s, int dragged, int target)
{
    if (busy())
        return;
    const int n = int(s.sources.size());
    if (dragged < 0 || dragged >= n || target < 0 || target > n)
        return;
    std::vector<char> moving(n, 0);
    if (s.picked[dragged])
        moving = s.picked;
    else
        moving[dragged] = 1;
    if (target < n && moving[target])
        return;
    std::vector<int> order;
    order.reserve(n);
    for (int i = 0; i <= n; ++i)
    {
        if (i == target)
            for (int j = 0; j < n; ++j)
                if (moving[j])
                    order.push_back(j);
        if (i < n && !moving[i])
            order.push_back(i);
    }
    apply_order(s, order);
    RSR_TUT_EVENT("atlas.order_changed");
}
void set_folder(Ui &s, int dragged, const std::string &folder)
{
    const int n = int(s.sources.size());
    if (dragged < 0 || dragged >= n)
        return;
    for (int i = 0; i < n; ++i)
        if (i == dragged || (s.picked[dragged] && s.picked[i]))
            s.meta[i].folder = folder;
    s.layoutDirty = true;
    RSR_TUT_EVENT("atlas.folder_changed");
}
void clear_all(Ui &s);
void remove_picked(Ui &s)
{
    if (busy())
        return;
    if (!s.pickedCount && s.selected >= 0)
        s.picked[s.selected] = 1;
    std::vector<int> order;
    for (int i = 0; i < int(s.sources.size()); ++i)
        if (!s.picked[i])
            order.push_back(i);
    if (order.size() == s.sources.size())
        return;
    RSR_TUT_EVENT("atlas.frames_removed");
    if (order.empty())
    {
        clear_all(s);
        return;
    }
    apply_order(s, order);
    s.selected = -1;
    std::fill(s.picked.begin(), s.picked.end(), char(0));
    s.pickedCount = 0;
}
void sort_by_name(Ui &s)
{
    if (busy())
        return;
    std::vector<int> order(s.sources.size());
    for (int i = 0; i < int(order.size()); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return s.names[a] < s.names[b]; });
    apply_order(s, order);
    RSR_TUT_EVENT("atlas.sorted");
}
void clear_all(Ui &s)
{
    if (busy())
        return;
    s.panel = Panel::None;
    s.playing = false;
    s.lastJob = 0;
    s.status.clear();
    s.error.clear();
    s.inspect = {};
    s.previous = {};
    s.inspectSource = -2;
    s.sources.clear();
    s.names.clear();
    s.meta.clear();
    s.picked.clear();
    s.pickedCount = 0;
    s.cache.clear();
    s.result.reset();
    s.texture = {};
    s.testTex = nullptr;
    s.dirty = true;
    s.selected = -1;
    s.sourceStamps.clear();
    s.layoutDirty = true;
}
void add_images_dialog()
{
    auto paths = porting_pick_files();
    std::vector<fs::path> files;
    for (auto &p : paths)
        files.push_back(path_utf8(p));
    add(std::move(files));
}
void add_folder_dialog()
{
    auto folder = pick(true);
    if (!folder.empty())
        add({path_utf8(folder)});
}
void export_now();
void export_dialog()
{
    auto &s = ui();
    if (busy() || !s.result || s.dirty)
        return;
    const auto parent = pick(true);
    if (parent.empty())
        return;
    // The folder of the sheet itself is taken as it is; in any other folder the sheet gets one of its own.
    std::error_code ec;
    const auto own = own_folder(s);
    s.output = !own.empty() && fs::equivalent(path_utf8(parent), path_utf8(own), ec)
                   ? own
                   : path_text(path_utf8(parent) / path_utf8(s.name), false);
    export_now();
}
void export_now()
{
    auto &s = ui();
    try
    {
        start_export();
    }
    catch (const std::exception &e)
    {
        s.error = s.lastJobText = e.what();
        s.lastJob = 4;
    }
}
constexpr const char *kSaveTip =
    "Saves into the folder of this sheet. A new sheet asks where to save and gets a folder of its own";
/* Saves into the folder the sheet has already, else asks for one. */
void save_sheet()
{
    auto &s = ui();
    if (busy() || !s.result || s.dirty)
        return;
    if (const auto own = own_folder(s); !own.empty())
    {
        s.output = own;
        export_now();
    }
    else
        export_dialog();
}
/* The files of a sheet carry its name, so what a file of the game cannot be called becomes an underscore. */
bool sheet_name_field(const char *id, Ui &s)
{
    return ImGui::InputText(id, &s.name, ImGuiInputTextFlags_CallbackCharFilter, [](ImGuiInputTextCallbackData *d) {
        const auto c = d->EventChar;
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '-')
            d->EventChar = '_';
        return 0;
    });
}
/* Saves the sheet for closing RUT: packs it first when it changed, and asks for a folder when it has none yet. */
void save_for_closing()
{
    auto &s = ui();
    if (!s.saveRequest || busy())
        return;
    if (s.dirty && s.autoBuild)
        return build();
    s.saveRequest = false;
    if (s.dirty || !s.result)
        return; // the page shows why it could not be packed
    save_sheet();
}
/* Duration and loop only reach the TXAN at export, so they apply to the built result without a rebuild. */
void set_duration(Ui &s, float seconds)
{
    // The TXAN stores any positive finite float; that is the only constraint the builder enforces.
    if (!std::isfinite(seconds) || seconds <= 0)
        return;
    s.options.duration = seconds;
    if (s.result)
        s.result->options.duration = seconds;
    RSR_TUT_EVENT("atlas.duration_changed");
}
void set_loop(Ui &s, bool loop)
{
    s.options.loop = loop;
    if (s.result)
        s.result->options.loop = loop;
    RSR_TUT_EVENT("atlas.loop_changed");
}
void mark(Ui &s)
{
    s.dirty = s.autoBuild = true;
}

/* ---------------------------------------------------------------- sheets */
void swap_sheet(Ui &s, Sheet &o)
{
    std::swap(s.lastJob, o.lastJob);
    std::swap(s.lastJobText, o.lastJobText);
    std::swap(s.lastExport, o.lastExport);
    std::swap(s.exported, o.exported);
    std::swap(s.status, o.status);
    std::swap(s.error, o.error);
    std::swap(s.sources, o.sources);
    std::swap(s.names, o.names);
    std::swap(s.meta, o.meta);
    std::swap(s.cache, o.cache);
    std::swap(s.options, o.options);
    std::swap(s.limitChosen, o.limitChosen);
    std::swap(s.result, o.result);
    std::swap(s.texture, o.texture);
    std::swap(s.sourceStamps, o.sourceStamps);
    std::swap(s.dirty, o.dirty);
    std::swap(s.name, o.name);
    std::swap(s.output, o.output);
    std::swap(s.role, o.role);
}
void ensure_sheets(Ui &s)
{
    if (s.sheets.empty())
        s.sheets.resize(1);
    s.sheet = std::clamp(s.sheet, 0, int(s.sheets.size()) - 1);
}
void switch_sheet(Ui &s, int k)
{
    ensure_sheets(s);
    if (busy() || k == s.sheet || k < 0 || k >= int(s.sheets.size()))
        return;
    s.panel = Panel::None;
    s.autoBuild = true;
    swap_sheet(s, s.sheets[s.sheet]);
    swap_sheet(s, s.sheets[k]);
    s.sheet = k;
    s.picked.clear();
    s.selected = -1;
    s.frame = 0;
    s.clock = 0;
    s.playing = false;
    s.layoutDirty = true;
    s.tags = s.folders = false;
    ++s.buildRev;
    sync_meta(s);
    if (!s.sources.empty())
    {
        s.selected = 0;
        s.picked[0] = 1;
        s.pickedCount = 1;
    }
}
const std::string &sheet_name(Ui &s, int k)
{
    return k == s.sheet ? s.name : s.sheets[k].name;
}
/* Closing RUT with a sheet that was not exported as it is now. 1 sheet is asked about at a time. */
bool confirm_close(HWND owner)
{
    auto &s = ui();
    ensure_sheets(s);
    const auto unsaved = [](const auto &sheet) {
        return sheet.role != SheetRole::Tutorial && !sheet.sources.empty() &&
               sheet.exported != Arrangement{sheet.sources, sheet.names, sheet.options, sheet.name};
    };
    int found = unsaved(s) ? s.sheet : -1;
    for (int i = 0; i < int(s.sheets.size()) && found < 0; ++i)
        if (i != s.sheet && unsaved(s.sheets[i]))
            found = i;
    if (found < 0)
        return true;
    const int answer = rsr::dialogs::message(owner,
                                             (L"The sheet " + wide(sheet_name(s, found)) +
                                              L" is not saved as it is now. Save it first?")
                                                 .c_str(),
                                             L"ReDesign", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDNO)
        return true;
    if (answer == IDYES)
    {
        state().page = AtlasPage;
        state().workspace = true;
        return close_when_saved(owner, [found, unsaved, started = false]() mutable {
            auto &s = ui();
            if (busy())
                return CloseAnswer::Waiting;
            if (!std::exchange(started, true))
            {
                switch_sheet(s, found);
                s.propTab = 2;
                s.autoBuild = s.saveRequest = true;
            }
            return s.saveRequest ? CloseAnswer::Waiting : unsaved(s) ? CloseAnswer::Stopped : CloseAnswer::Done;
        });
    }
    return false;
}
void new_sheet(Ui &s)
{
    ensure_sheets(s);
    if (busy())
        return;
    Sheet sheet;
    char buf[32];
    std::snprintf(buf, sizeof buf, "atlas_%d", int(s.sheets.size()) + 1);
    sheet.name = buf;
    if (s.role == SheetRole::Tutorial)
        sheet.role = SheetRole::Tutorial;
    s.sheets.push_back(std::move(sheet));
    switch_sheet(s, int(s.sheets.size()) - 1);
    RSR_TUT_EVENT("atlas.sheet_added");
}
void delete_sheet(Ui &s)
{
    ensure_sheets(s);
    if (busy())
        return;
    if (s.sheets.size() < 2)
    {
        clear_all(s);
        return;
    }
    const int k = s.sheet;
    switch_sheet(s, k > 0 ? k - 1 : 1);
    s.sheets.erase(s.sheets.begin() + k);
    if (s.sheet > k)
        --s.sheet;
}

/* ---------------------------------------------------------------- inspector */
void sync_inspector(Ui &s)
{
    if (s.selected == s.inspectSource && s.inspectRev == s.buildRev)
        return;
    s.inspectSource = s.selected;
    s.inspectRev = s.buildRev;
    s.inspect = kit::TextureView{};
    s.previous = kit::TextureView{};
    const int i = s.selected;
    if (i < 0 || i >= int(s.sources.size()))
        return;
    const int r = i < int(s.srcRect.size()) ? s.srcRect[i] : -1;
    if (s.result && r >= 0)
    {
        const auto &a = *s.result;
        const auto &q = a.rects[r];
        const auto &image = a.images[q.input];
        auto bind = [&](kit::TextureView &view, const AtlasImage &frame) {
            auto rgba = std::make_shared<kit::RgbaImage>();
            rgba->width = frame.width;
            rgba->height = frame.height;
            rgba->rgba.assign(frame.rgba.begin(), frame.rgba.end());
            view.source.rgba = std::move(rgba);
            view.key = kit::thumb_key(path_text(frame.source, false) + "#" + frame.name, s.buildRev);
        };
        bind(s.inspect, image);
        if (a.rects.size() > 1)
        {
            const auto &previous = a.rects[r ? r - 1 : a.rects.size() - 1];
            bind(s.previous, a.images[previous.input]);
            s.inspect.compare = &s.previous;
            s.inspect.compare_label = "Previous frame";
        }
        s.placement = {{float(q.x) / a.width, float(q.y) / a.height, float(q.x + q.width) / a.width,
                        float(q.y + q.height) / a.height},
                       int(a.options.padding),
                       int(a.options.extrusion)};
        s.inspect.placement = &s.placement;
    }
    else
    {
        s.inspect.source.file = s.sources[i];
        s.inspect.key = s.meta[i].thumb;
    }
    s.inspect.source.label = path_text(s.sources[i], false);
}
void open_inspector(Ui &s, int i)
{
    if (i >= 0 && i < int(s.sources.size()))
    {
        if (!s.picked[i])
            pick_item(s, i, false, false);
        s.selected = i;
        s.previewMode = 1;
    }
}

/* ---------------------------------------------------------------- drawing helpers */
void drag_source(Ui &s, int i)
{
    if (busy() ||
        !ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID | ImGuiDragDropFlags_SourceNoPreviewTooltip))
        return;
    ImGui::SetDragDropPayload("RUT_ATLAS_FRAME", &i, sizeof(int));
    const auto &m = kit::met();
    const ImVec2 p = ImGui::GetMousePos();
    const float half = 48 * m.scale;
    auto *d = ImGui::GetForegroundDrawList();
    const ImVec2 a{p.x - half, p.y - half}, b{p.x + half, p.y + half};
    d->AddRectFilled(a, b, kit::tok().bg, m.radius_s);
    ImVec2 uv0, uv1;
    if (has_tex(s) && i < int(s.srcRect.size()) && rect_uv(s, s.srcRect[i], uv0, uv1))
    {
        const auto &q = s.result->rects[s.srcRect[i]];
        ImVec2 lo, hi;
        fit(a, b, float(q.width), float(q.height), lo, hi);
        d->AddImage(atlas_tex(s), lo, hi, uv0, uv1);
    }
    else
        kit::draw_icon(d, kit::Icon::Image, p, half, identity());
    d->AddRect(a, b, identity(), m.radius_s, 0, 2 * m.scale);
    if (s.picked[i] && s.pickedCount > 1)
    {
        char count[24];
        std::snprintf(count, sizeof count, "%d frames", s.pickedCount);
        d->AddText({a.x, b.y}, identity(), count);
    }
    else
        d->AddText({a.x, b.y}, identity(), s.names[i].c_str());
    ImGui::EndDragDropSource();
}
int accept_frame()
{
    int dragged = -1;
    if (ImGui::BeginDragDropTarget())
    {
        if (auto *p = ImGui::AcceptDragDropPayload("RUT_ATLAS_FRAME", ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
            dragged = *static_cast<const int *>(p->Data);
        ImGui::EndDragDropTarget();
    }
    return dragged;
}
bool frame_dragging()
{
    auto *p = ImGui::GetDragDropPayload();
    return p && p->IsDataType("RUT_ATLAS_FRAME");
}
/* Draws frame i (atlas region when built, cached file thumbnail otherwise) into [lo,hi]. */
void draw_frame_image(Ui &s, ImDrawList *d, int i, ImVec2 lo, ImVec2 hi, ImU32 tint = IM_COL32_WHITE)
{
    ImVec2 uv0, uv1;
    const int r = i < int(s.srcRect.size()) ? s.srcRect[i] : -1;
    if (has_tex(s) && rect_uv(s, r, uv0, uv1))
    {
        const auto &q = s.result->rects[r];
        ImVec2 a, b;
        fit(lo, hi, float(q.width), float(q.height), a, b);
        d->AddImage(atlas_tex(s), a, b, uv0, uv1, tint);
        return;
    }
    auto t = kit::thumbnail(s.meta[i].thumb, [&] {
        kit::ThumbSource src;
        src.file = s.sources[i];
        return src;
    });
    if (t.ready)
    {
        d->AddImage(t.texture, lo, hi, {0, 0}, {1, 1}, tint);
        return;
    }
    const float sz = std::min(hi.x - lo.x, hi.y - lo.y) * .4f;
    kit::draw_icon(d, kit::Icon::Image, {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f}, sz,
                   t.failed ? kit::tok().err : kit::tok().faint);
}
void frame_card(Ui &s, int i, ImVec2 pos, float size)
{
    const auto &t = kit::tok();
    auto *d = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(i);
    const bool clicked = ImGui::InvisibleButton("card", {size, size});
    RSR_TUT_TARGET_N("atlas.frame_card.", s.names[i]);
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked())
    {
        auto &io = ImGui::GetIO();
        if (io.KeyCtrl || io.KeyShift || !s.picked[i] || s.pickedCount < 2)
            pick_item(s, i, io.KeyCtrl, io.KeyShift);
    }
    else if (clicked && s.picked[i] && s.pickedCount > 1 && !frame_dragging() && !ImGui::GetIO().KeyCtrl &&
             !ImGui::GetIO().KeyShift)
        pick_item(s, i, false, false);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        open_inspector(s, i);
    drag_source(s, i);
    if (int dragged = accept_frame(); dragged >= 0)
        move_to(s, dragged, i);
    const ImVec2 hi{pos.x + size, pos.y + size};
    const bool sel = s.picked[i] != 0;
    d->AddRectFilled(pos, hi, t.bg, kit::met().radius_s);
    const float inset = kit::met().scale;
    draw_frame_image(s, d, i, {pos.x + inset, pos.y + inset}, {hi.x - inset, hi.y - inset});
    if (sel)
        d->AddRect(pos, hi, identity(), kit::met().radius_s, 0, 2 * kit::met().scale);
    else
        d->AddRect(pos, hi, hovered ? t.hover : t.line, kit::met().radius_s);
    if (hovered && frame_dragging())
        d->AddLine({pos.x - 3, pos.y}, {pos.x - 3, hi.y}, identity(), 2 * kit::met().scale);
    if (s.meta[i].tag)
        d->AddCircleFilled({hi.x - 6 * kit::met().scale, pos.y + 6 * kit::met().scale}, 3.5f * kit::met().scale,
                           tag_color(s.meta[i].tag));
    if (hovered && !frame_dragging())
        ImGui::SetTooltip("%s", s.names[i].c_str());
    ImGui::PopID();
}

/* ---------------------------------------------------------------- frames panel (left) */
void frames_panel(Ui &s, ImVec2 size)
{
    const auto &t = kit::tok();
    const auto &m = kit::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    ImGui::BeginChild("atlas-frames", size, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("FRAMES");
    kit::same_line_right(2 * m.icon_button + m.space_xs);
    if (kit::icon_button("filter", kit::Icon::Filter, "Filter by tag", s.filters || s.tagMask))
        s.filters = !s.filters;
    ImGui::SameLine(0, m.space_xs);
    if (kit::icon_button("order", kit::Icon::Sliders, "Sort frames by name") && !busy() && s.sources.size() > 1)
        sort_by_name(s);
    if (s.filters)
    {
        kit::section_title("TAGS");
        for (int tag = 1; tag < 6; ++tag)
        {
            bool on = (s.tagMask >> tag) & 1;
            ImGui::PushID(tag);
            ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(tag_color(tag)), ImGuiColorEditFlags_NoTooltip,
                               {12 * m.scale, 12 * m.scale});
            ImGui::SameLine();
            if (ImGui::Checkbox(tag_name(tag), &on))
            {
                s.tagMask ^= 1 << tag;
                s.rowsDirty = true;
            }
            RSR_TUT_CONTROL_N("atlas.filter_tag.", tag_name(tag));
            ImGui::PopID();
        }
        {
            bool on = s.tagMask & 1;
            if (ImGui::Checkbox("Untagged", &on))
            {
                s.tagMask ^= 1;
                s.rowsDirty = true;
            }
        }
        if (s.tagMask && [&] {
                const bool hit = ImGui::MenuItem("Show all tags");
                RSR_TUT_CONTROL("atlas.filter_show_all");
                return hit;
            }())
        {
            s.tagMask = 0;
            s.rowsDirty = true;
        }
    }
    char selBuf[32]{};
    const float chipW =
        s.pickedCount > 1
            ? (std::snprintf(selBuf, sizeof selBuf, "%d selected", s.pickedCount),
               ImGui::CalcTextSize(selBuf).x * m.type_small / ImGui::GetFontSize() + m.space_l + m.space_s)
            : 0;
    if (kit::search_field("##atlas-filter", s.filter, int(sizeof s.filter), "Filter frames", nullptr,
                          ImGui::GetContentRegionAvail().x - chipW))
        s.rowsDirty = true;
    if (auto &back = tutorial(); back.searchBack)
    {
        back.searchBack = false;
        std::snprintf(s.filter, sizeof s.filter, "%s", back.filter.c_str());
        s.rowsDirty = true;
    }
    if (chipW > 0)
    {
        ImGui::SameLine(0, m.space_s);
        if (kit::chip(selBuf, kit::Tone::Accent, false, "Click to clear the selection"))
        {
            std::fill(s.picked.begin(), s.picked.end(), char(0));
            s.pickedCount = 0;
            s.selected = -1;
            RSR_TUT_EVENT("atlas.selection_cleared");
        }
        RSR_TUT_TARGET("atlas.frames.selected");
    }
    const float addH = m.button_h + m.space_s;
    const float listMax = std::max(40.f, ImGui::GetContentRegionAvail().y - addH);
    const float card = std::round(54 * m.scale), gap = std::round(4 * m.scale), headerH = std::round(30 * m.scale);
    const float widthAvailable = ImGui::GetContentRegionAvail().x;
    if (s.layoutDirty)
        rebuild_groups(s);
    if (s.rowsDirty || s.rowsWidth != widthAvailable || s.rowsHeight != listMax || s.rowsScale != m.scale)
    {
        s.rowsWidth = widthAvailable;
        s.rowsHeight = listMax;
        s.rowsScale = m.scale;
        const auto columns = [&](float w) {
            return std::max(1, int((w - m.space_l + gap) / (card + gap)));
        };
        rebuild_rows(s, columns(widthAvailable), card, gap, headerH);
        const int fitCols = columns(widthAvailable - ImGui::GetStyle().ScrollbarSize);
        if (s.rowsTotal > listMax && fitCols != s.rowsCols)
            rebuild_rows(s, fitCols, card, gap, headerH);
    }
    const ImVec2 listSize{widthAvailable, std::min(listMax, std::max(headerH, s.rowsTotal))};
    ImGui::BeginChild("atlas-frame-list", listSize, 0, 0);
    {
        if (int &want = tutorial().reveal; want >= 0)
        {
            for (const auto &row : s.rows)
                if (!row.header)
                {
                    const auto first = s.groups[row.group].shown.begin() + row.first;
                    if (std::find(first, first + row.count, want) != first + row.count)
                        ImGui::SetScrollY(row.y);
                }
            want = -1;
        }
        const float width = ImGui::GetContentRegionAvail().x;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float scroll = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
        auto *d = ImGui::GetWindowDrawList();
        auto first = std::lower_bound(s.rows.begin(), s.rows.end(), scroll,
                                      [](const Row &row, float y) { return row.y + row.h < y; });
        for (auto it = first; it != s.rows.end() && it->y < scroll + view; ++it)
        {
            auto &g = s.groups[it->group];
            const ImVec2 p{origin.x, origin.y + it->y};
            if (it->header)
            {
                ImGui::SetCursorScreenPos(p);
                ImGui::PushID(it->group);
                if (ImGui::InvisibleButton("hdr", {std::max(1.f, width), it->h - gap}))
                {
                    g.open = !g.open;
                    s.rowsDirty = true;
                    RSR_TUT_EVENT("atlas.folder_toggled");
                }
                RSR_TUT_TARGET_N("atlas.folder_row.", g.name);
                const bool hov = ImGui::IsItemHovered();
                if (int dragged = accept_frame(); dragged >= 0)
                    set_folder(s, dragged, g.name);
                if (hov)
                    d->AddRectFilled(p, {p.x + width, p.y + it->h - gap},
                                     frame_dragging() ? kit::with_alpha(identity(), .18f) : t.hover, m.radius_s);
                const float cy = p.y + (it->h - gap) * .5f, fs = ImGui::GetFontSize();
                float x = p.x + m.space_xs;
                kit::draw_icon(d, g.open ? kit::Icon::ChevronDown : kit::Icon::ChevronRight, {x + fs * .3f, cy},
                               fs * .6f, t.dim);
                x += fs * .6f + m.space_s;
                kit::draw_icon(d, kit::Icon::Folder, {x + fs * .4f, cy}, fs * .8f, t.dim);
                x += fs * .8f + m.space_s;
                d->PushClipRect(p, {p.x + width - 36 * m.scale, p.y + it->h}, true);
                d->AddText({x, cy - fs * .5f}, t.text, g.name.c_str());
                x += ImGui::CalcTextSize(g.name.c_str()).x + m.space_s;
                if (g.autoGrouped)
                {
                    kit::push_font_small();
                    d->AddText({x, cy - ImGui::GetFontSize() * .5f}, t.faint, "auto grouped");
                    kit::pop_font();
                }
                d->PopClipRect();
                char count[16];
                std::snprintf(count, sizeof count, "%d", int(g.items.size()));
                const float cw = ImGui::CalcTextSize(count).x;
                d->AddText({p.x + width - cw - m.space_xs, cy - fs * .5f}, t.dim, count);
                bool built = !s.dirty && s.result;
                for (int i : g.items)
                    if (i >= int(s.srcRect.size()) || s.srcRect[i] < 0)
                    {
                        built = false;
                        break;
                    }
                d->AddCircleFilled({p.x + width - cw - m.space_m, cy}, 3.5f * m.scale, built ? t.ok : t.warn);
                if (hov && !frame_dragging())
                    ImGui::SetTooltip(built ? "In the current preview"
                                            : "Not in the preview yet. Click Build preview");
                ImGui::PopID();
            }
            else
                for (int k = 0; k < it->count; ++k)
                    frame_card(s, g.shown[it->first + k], {p.x + m.space_l + k * (card + gap), p.y}, card);
        }
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy({width, std::max(1.f, s.rowsTotal)});
        if (s.sources.empty())
        {
            ImGui::SetCursorScreenPos({origin.x, origin.y + m.space_s});
            ImGui::TextDisabled("No frames yet. Drop images here");
        }
        else if (s.rows.empty())
        {
            ImGui::SetCursorScreenPos({origin.x, origin.y + m.space_s});
            ImGui::TextDisabled("No frame matches the filter. Clear it to see all");
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(busy());
    if (kit::secondary_button("Add images", kit::Icon::Plus, {-1, 0}))
        add_images_dialog();
    RSR_TUT_TARGET("atlas.frames.add");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Add image files. Drop images or folders anywhere on the page too");
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- atlas canvas (centre left) */
void ruler(ImDrawList *d, ImVec2 a, ImVec2 b, float scale, unsigned w, unsigned h)
{
    const ImU32 c = kit::tok().faint;
    unsigned step = 8;
    while (step * scale < 10 && step < std::max(w, h))
        step *= 2;
    for (unsigned x = 0, k = 0; x <= w; x += step, ++k)
    {
        const float px = a.x + x * scale, len = (k % 4 == 0) ? 7.f : 3.f;
        d->AddLine({px, a.y - 2}, {px, a.y - 2 - len}, c);
    }
    for (unsigned y = 0, k = 0; y <= h; y += step, ++k)
    {
        const float py = a.y + y * scale, len = (k % 4 == 0) ? 7.f : 3.f;
        d->AddLine({a.x - 2, py}, {a.x - 2 - len, py}, c);
    }
    (void)b;
}
void canvas_panel(Ui &s, ImVec2 size)
{
    const auto &t = kit::tok();
    const auto &m = kit::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    ImGui::BeginChild("atlas-canvas", size, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (s.details)
    {
        kit::chip("Sheet", kit::Tone::Dim);
        ImGui::SameLine(0, m.space_xs);
        kit::chip("Drag frames to reorder", kit::Tone::Dim);
    }
    else if (kit::secondary_button("Fit", kit::Icon::Maximize))
    {
        s.zoom = 1;
        s.pan = {0, 0};
    }
    if (s.details && s.result && s.dirty && size.x >= 450 * m.scale)
    {
        ImGui::SameLine(0, m.space_xs);
        kit::chip("Settings changed", kit::Tone::Warn, true, "Build the preview to apply the changes");
    }
    const float footH = s.details ? m.chip_h + m.space_s : 0;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.x = std::max(1.f, avail.x);
    avail.y = std::max(1.f, avail.y - footH);
    const ImVec2 lo = ImGui::GetCursorScreenPos(), hi{lo.x + avail.x, lo.y + avail.y};
    if (!s.result || !has_tex(s))
    {
        ImGui::SetCursorScreenPos({lo.x, lo.y + avail.y * .4f});
        if (busy())
            ImGui::TextDisabled("Packing the preview...");
        else if (!s.sources.empty())
        {
            ImGui::TextDisabled(s.details ? "Build the preview to see the packed sheet" : "The sheet is not built");
            if (kit::primary_button(s.details ? "Build preview" : "Build again", kit::Icon::Play))
                build();
        }
        ImGui::EndChild();
        return;
    }
    auto &a = *s.result;
    auto *d = ImGui::GetWindowDrawList();
    auto &io = ImGui::GetIO();
    const float base = .8f * std::min(avail.x / float(a.width), avail.y / float(a.height));
    const float scale = std::max(.01f, base * s.zoom);
    const ImVec2 sz{a.width * scale, a.height * scale};
    const ImVec2 p0{std::floor(lo.x + (avail.x - sz.x) * .5f + s.pan.x),
                    std::floor(lo.y + (avail.y - sz.y) * .5f + s.pan.y)},
        p1{p0.x + sz.x, p0.y + sz.y};
    ImGui::SetCursorScreenPos(lo);
    const bool clicked =
        ImGui::InvisibleButton("canvas", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    RSR_TUT_TARGET("atlas.canvas.sheet");
    const bool hovered = ImGui::IsItemHovered();
    if (hovered && io.MouseWheel != 0 && io.KeyCtrl)
        s.zoom = std::clamp(s.zoom * (io.MouseWheel > 0 ? 1.15f : 1 / 1.15f), .25f, 16.f);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
    {
        s.pan.x += io.MouseDelta.x;
        s.pan.y += io.MouseDelta.y;
    }
    int hoverRect = -1;
    if (hovered || frame_dragging())
    {
        const ImVec2 mp = io.MousePos;
        if (mp.x >= p0.x && mp.y >= p0.y && mp.x < p1.x && mp.y < p1.y)
            for (int r = 0; r < int(a.rects.size()); ++r)
            {
                const auto &q = a.rects[r];
                if (mp.x >= p0.x + q.x * scale && mp.y >= p0.y + q.y * scale && mp.x < p0.x + (q.x + q.width) * scale &&
                    mp.y < p0.y + (q.y + q.height) * scale)
                {
                    hoverRect = r;
                    break;
                }
            }
    }
    const int hoverSrc = hoverRect >= 0 && hoverRect < int(s.rectSrc.size()) ? s.rectSrc[hoverRect] : -1;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        s.pressSrc = hoverSrc;
        if (hoverSrc >= 0 && (io.KeyCtrl || io.KeyShift || !s.picked[hoverSrc] || s.pickedCount < 2))
            pick_item(s, hoverSrc, io.KeyCtrl, io.KeyShift);
    }
    if (clicked && hoverSrc >= 0 && s.pressSrc == hoverSrc && s.pickedCount > 1 && !frame_dragging() && !io.KeyCtrl &&
        !io.KeyShift)
        pick_item(s, hoverSrc, false, false);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hoverSrc >= 0)
        open_inspector(s, hoverSrc);
    if (ImGui::IsItemActive() && s.pressSrc >= 0 && s.pressSrc < int(s.sources.size()) &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        drag_source(s, s.pressSrc);
    if (hoverSrc >= 0 && frame_dragging() &&
        ImGui::BeginDragDropTargetCustom(ImRect(p0, p1), ImGui::GetID("canvas-drop")))
    {
        if (auto *pl = ImGui::AcceptDragDropPayload("RUT_ATLAS_FRAME", ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
            move_to(s, *static_cast<const int *>(pl->Data), hoverSrc);
        ImGui::EndDragDropTarget();
    }
    d->PushClipRect(lo, hi, true);
    if (s.checker)
    {
        const float cell = 10 * m.scale;
        const ImVec2 c0{std::max(p0.x, lo.x), std::max(p0.y, lo.y)}, c1{std::min(p1.x, hi.x), std::min(p1.y, hi.y)};
        d->AddRectFilled(c0, c1, IM_COL32(38, 40, 46, 255));
        for (float y = std::floor((c0.y - p0.y) / cell) * cell; p0.y + y < c1.y; y += cell)
            for (float x = std::floor((c0.x - p0.x) / cell) * cell; p0.x + x < c1.x; x += cell)
                if ((int(x / cell) + int(y / cell)) & 1)
                    d->AddRectFilled({std::max(c0.x, p0.x + x), std::max(c0.y, p0.y + y)},
                                     {std::min(c1.x, p0.x + x + cell), std::min(c1.y, p0.y + y + cell)},
                                     IM_COL32(31, 33, 37, 255));
    }
    else
        d->AddRectFilled(p0, p1, IM_COL32(20, 21, 24, 255));
    d->AddImage(atlas_tex(s), p0, p1);
    const float pad = float(a.options.padding) * scale, ext = float(a.options.extrusion) * scale;
    const ImU32 idc = identity();
    for (int r = 0; r < int(a.rects.size()); ++r)
    {
        const auto &q = a.rects[r];
        const ImVec2 qa{p0.x + q.x * scale, p0.y + q.y * scale}, qb{qa.x + q.width * scale, qa.y + q.height * scale};
        if (qb.x < lo.x || qa.x > hi.x || qb.y < lo.y || qa.y > hi.y)
            continue;
        if (s.padOverlay && pad >= 2)
        {
            d->AddRect({qa.x - pad, qa.y - pad}, {qb.x + pad, qb.y + pad}, kit::with_alpha(t.dim, .35f));
            if (ext >= 2)
                d->AddRect({qa.x - ext, qa.y - ext}, {qb.x + ext, qb.y + ext}, kit::with_alpha(idc, .35f));
        }
        const int src = r < int(s.rectSrc.size()) ? s.rectSrc[r] : -1;
        const bool sel = src >= 0 && src < int(s.picked.size()) && s.picked[src];
        if (sel && !s.details)
        {
            d->AddRectFilled(qa, qb, kit::with_alpha(idc, .18f));
            d->AddRect(qa, qb, IM_COL32_WHITE, 0, 0, 3 * m.scale);
        }
        else if (sel)
            d->AddRect(qa, qb, idc, 0, 0, 2 * m.scale);
        else if (r == hoverRect)
            d->AddRect(qa, qb, kit::with_alpha(idc, .7f));
        else if (s.outlines)
            d->AddRect(qa, qb, kit::with_alpha(idc, .34f));
        if (r == hoverRect && frame_dragging())
            d->AddLine({qa.x - 2, qa.y}, {qa.x - 2, qb.y}, idc, 3 * m.scale);
    }
    if (s.zoom > 1 || hovered)
        ruler(d, p0, p1, scale, a.width, a.height);
    d->PopClipRect();
    if (hoverRect >= 0 && !frame_dragging())
    {
        const auto &q = a.rects[hoverRect];
        ImGui::SetTooltip("%s\n%u x %u at %u, %u", a.images[q.input].name.c_str(), q.width, q.height, q.x, q.y);
    }
    if (!s.details)
    {
        ImGui::EndChild();
        return;
    }
    ImGui::SetCursorScreenPos({lo.x, hi.y + m.space_s});
    char buf[64];
    std::snprintf(buf, sizeof buf, "%u frames", unsigned(a.rects.size()));
    kit::chip(buf, kit::Tone::Dim);
    ImGui::SameLine(0, m.space_xs);
    ImVec2 uv0, uv1;
    const int r =
        s.selected >= 0 && s.selected < int(s.srcRect.size()) ? s.srcRect[s.selected] : (a.rects.empty() ? -1 : 0);
    if (rect_uv(s, r, uv0, uv1))
    {
        std::snprintf(buf, sizeof buf, particles(s) ? "UV %.3f x %.3f each" : "UV %.3f x %.3f", uv1.x - uv0.x,
                      uv1.y - uv0.y);
        kit::chip(buf, kit::Tone::Dim);
        ImGui::SameLine(0, m.space_xs);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%u x %u", a.width, a.height);
    RSR_TUT_TARGET_RECT("atlas.canvas.footer", (ImVec2{lo.x, hi.y + m.space_s}),
                        (ImVec2{hi.x, hi.y + m.space_s + m.chip_h}));
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- flipbook and inspector (centre right) */
void advance(Ui &s)
{
    if (!s.result || s.result->rects.empty())
    {
        s.playing = false;
        return;
    }
    const unsigned n = unsigned(s.result->rects.size());
    if (s.frame >= n)
        s.frame = 0;
    if (!s.playing)
        return;
    s.clock += ImGui::GetIO().DeltaTime;
    const double fps = n / std::max(.001, double(s.options.duration));
    const unsigned step = unsigned(s.clock * fps);
    if (step)
    {
        s.clock -= step / fps;
        unsigned next = s.frame + step;
        if (next >= n)
        {
            if (s.options.loop)
                next %= n;
            else
            {
                next = n - 1;
                s.playing = false;
            }
        }
        s.frame = next;
    }
}
/* The current frame between lo and hi, filling `share` of the shorter side. */
void flipbook_picture(Ui &s, ImVec2 lo, ImVec2 hi, float share)
{
    auto *d = ImGui::GetWindowDrawList();
    auto &a = *s.result;
    const unsigned n = unsigned(a.rects.size());
    const auto &q = a.rects[s.frame];
    const float box = std::max(1.f, std::min(hi.x - lo.x, hi.y - lo.y) * share);
    const ImVec2 c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    const ImVec2 bl{c.x - box * .5f, c.y - box * .5f}, bh{c.x + box * .5f, c.y + box * .5f};
    d->AddRectFilled(bl, bh, IM_COL32(20, 18, 16, 255));
    ImVec2 uv0, uv1, ia, ib;
    if (s.onion && n > 1)
    {
        const int prev = int((s.frame + n - 1) % n);
        rect_uv(s, prev, uv0, uv1);
        const auto &pq = a.rects[prev];
        fit(bl, bh, float(pq.width), float(pq.height), ia, ib);
        d->AddImage(atlas_tex(s), ia, ib, uv0, uv1, IM_COL32(255, 255, 255, 80));
    }
    rect_uv(s, int(s.frame), uv0, uv1);
    fit(bl, bh, float(q.width), float(q.height), ia, ib);
    d->AddImage(atlas_tex(s), ia, ib, uv0, uv1, s.onion && n > 1 ? IM_COL32(255, 255, 255, 190) : IM_COL32_WHITE);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ia, ib))
    {
        ImGui::SetTooltip("%s", a.images[q.input].name.c_str());
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && s.frame < s.rectSrc.size())
            open_inspector(s, s.rectSrc[s.frame]);
    }
}
void flipbook(Ui &s, ImVec2 size)
{
    const auto &t = kit::tok();
    const auto &m = kit::met();
    auto *d = ImGui::GetWindowDrawList();
    if (!s.result || !has_tex(s) || s.result->rects.empty())
    {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + size.y * .4f);
        ImGui::TextWrapped("%s", s.sources.empty() ? "Frames play here once the sheet is built"
                                                   : "Build the preview to play the frames");
        return;
    }
    auto &a = *s.result;
    const unsigned n = unsigned(a.rects.size());
    const float stripH = std::round(30 * m.scale);
    const bool wrap = size.x < 430 * m.scale;
    const float controlsH = m.control_h + m.space_s + stripH + m.space_s + (wrap ? m.control_h + m.space_xs : 0);
    const ImVec2 lo = ImGui::GetCursorScreenPos(), hi{lo.x + size.x, lo.y + size.y - controlsH};
    flipbook_picture(s, lo, hi, .60f);
    ImGui::SetCursorScreenPos({lo.x, hi.y + m.space_s});
    if (kit::icon_button("play", s.playing ? kit::Icon::Pause : kit::Icon::Play,
                         s.playing ? "Pause  Shift+Space" : "Play  Shift+Space", s.playing, kit::Tone::Accent))
    {
        s.playing = !s.playing;
        s.clock = 0;
    }
    ImGui::SameLine(0, m.space_xs);
    static const char *const fpsLabels[] = {"12 fps", "24 fps", "30 fps"};
    static const float fpsValues[] = {12, 24, 30};
    const float fps = n / std::max(.001f, s.options.duration);
    int fpsIndex = -1;
    for (int k = 0; k < 3; ++k)
        if (std::abs(fps - fpsValues[k]) < .05f)
            fpsIndex = k;
    int chosen = fpsIndex;
    if (kit::segmented("fps", &chosen, fpsLabels, 3) && chosen >= 0)
        set_duration(s, n / fpsValues[chosen]);
    if (wrap)
        ImGui::SetCursorScreenPos({lo.x, hi.y + m.space_s + m.control_h + m.space_xs});
    else
        ImGui::SameLine(0, m.space_s);
    if (kit::chip("Loop", s.options.loop ? kit::Tone::Accent : kit::Tone::Dim, false,
                  "Start again after the last frame"))
        set_loop(s, !s.options.loop);
    RSR_TUT_TARGET("atlas.flipbook.loop");
    ImGui::SameLine(0, m.space_xs);
    if (kit::chip("Onion skin", s.onion ? kit::Tone::Accent : kit::Tone::Dim, false, "Show the previous frame faintly"))
        s.onion = !s.onion;
    if (tutorial().active)
        (void)RSR_TUT_BOOL("atlas.flipbook.onion", &s.onion);
    {
        char info[64];
        std::snprintf(info, sizeof info, "Frame %u of %u, %.2f s", s.frame + 1, n, (s.frame) * s.options.duration / n);
        kit::push_font_small();
        const float w = ImGui::CalcTextSize(info).x;
        const float x = lo.x + size.x - w;
        const float y = x > ImGui::GetItemRectMax().x + m.space_s
                            ? ImGui::GetItemRectMin().y + (m.chip_h - ImGui::GetFontSize()) * .5f
                            : hi.y - m.space_xs - ImGui::GetFontSize();
        d->AddText({std::max(lo.x, x), y}, t.dim, info);
        kit::pop_font();
    }
    const ImVec2 sl{lo.x, lo.y + size.y - stripH}, sh{lo.x + size.x, sl.y + stripH};
    ImGui::SetCursorScreenPos(sl);
    ImGui::InvisibleButton("strip", {std::max(1.f, sh.x - sl.x), stripH});
    RSR_TUT_TARGET("atlas.flipbook.strip");
    if (ImGui::IsItemActive())
    {
        const float f = (ImGui::GetIO().MousePos.x - sl.x) / std::max(1.f, sh.x - sl.x);
        s.frame = unsigned(std::clamp(int(f * n), 0, int(n) - 1));
        s.playing = false;
        s.clock = 0;
        RSR_TUT_EVENT("atlas.scrubbed");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Click or drag to scrub");
    const float cw = (sh.x - sl.x) / n;
    const float g = cw > 6 ? 2.f : 0.f;
    const ImU32 idc = identity();
    for (unsigned k = 0; k < n; ++k)
    {
        const ImVec2 ca{sl.x + k * cw, sl.y}, cb{sl.x + (k + 1) * cw - g, sh.y};
        d->AddRectFilled(ca, cb, k == s.frame ? idc : k < s.frame ? kit::with_alpha(idc, .35f) : t.raised, 3 * m.scale);
    }
}
void preview_panel(Ui &s, ImVec2 size)
{
    if (s.previewMode == 1 && s.selected >= 0)
    {
        sync_inspector(s);
        s.inspect.name = s.names[s.selected].c_str();
        s.inspect.export_name = s.inspect.name;
        kit::atlas_inspector(s.inspect, size, s.previewMode, s.initialInspectorZoom);
        return;
    }
    const auto &m = kit::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(18, 19, 21, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14 * m.scale, m.space_s});
    ImGui::BeginChild("atlas-preview", size, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    static const char *const modes[] = {"Flipbook", "Inspector"};
    kit::segmented("mode", &s.previewMode, modes, 2);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (s.previewMode == 1)
        ImGui::TextWrapped("Select a frame");
    else
        flipbook(s, avail);
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- properties (right) */
void sheet_tab(Ui &s);
void frame_tab(Ui &s)
{
    const auto &t = kit::tok();
    const auto &m = kit::met();
    const int i = s.selected;
    if (i < 0 || i >= int(s.sources.size()))
    {
        ImGui::TextDisabled(s.sources.empty() ? "Add images to start a sheet" : "Select a frame to see its details");
        return;
    }
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x), h = std::round(w * .55f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    auto *d = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("frame-preview", {w, h});
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        open_inspector(s, i);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Double-click to open the Texture inspector");
    d->AddRectFilled(p, {p.x + w, p.y + h}, IM_COL32(20, 18, 16, 255), m.radius_m);
    draw_frame_image(s, d, i, {p.x + m.space_s, p.y + m.space_s}, {p.x + w - m.space_s, p.y + h - m.space_s});
    ImGui::Dummy({0, m.space_xs});
    kit::push_font_semibold();
    ImGui::TextWrapped("%s", s.names[i].c_str());
    kit::pop_font();
    if (s.pickedCount > 1 && ImGui::IsItemHovered())
        ImGui::SetTooltip("%d selected", s.pickedCount);
    ImGui::Dummy({0, m.space_xs});
    kit::prop_label("Image name");
    ImGui::SetNextItemWidth(-1);
    bool identityEdited = ImGui::InputText("##identity", &s.names[i]);
    if (tutorial_sheet(s))
        identityEdited |= RSR_TUT_STRING("atlas.frame.identity", &s.names[i]);
    if (identityEdited)
    {
        s.cache.clear();
        mark(s);
        s.layoutDirty = true;
    }
    kit::prop_label("Folder");
    ImGui::SetNextItemWidth(-1);
    {
        const std::string &current = s.meta[i].folder;
        const char *shown = current.empty() ? "Auto" : current.c_str();
        if (current.empty())
            for (const auto &group : s.groups)
                if (std::find(group.items.begin(), group.items.end(), i) != group.items.end())
                {
                    shown = group.name.c_str();
                    break;
                }
        ImGui::PushID("frame-folder");
        if (ImGui::Button(
                shown, {std::min(ImGui::GetContentRegionAvail().x, ImGui::CalcTextSize(shown).x + m.space_l * 2), 0}))
        {
            s.folders = !s.folders;
            s.tags = false;
        }
        RSR_TUT_CONTROL("atlas.frame.folder");
        if (s.folders)
        {
            ImGui::PushID("folders");
            if (ImGui::Selectable("Auto", current.empty()))
                set_folder(s, i, {});
            for (const auto &g : s.groups)
                if (!g.autoGrouped && g.name != "unsorted" && ImGui::Selectable(g.name.c_str(), current == g.name))
                    set_folder(s, i, g.name);
            for (const auto &g : s.groups)
                if (g.autoGrouped && ImGui::Selectable(g.name.c_str(), current == g.name))
                    set_folder(s, i, g.name);
            if (ImGui::Selectable("unsorted", current == "unsorted"))
                set_folder(s, i, "unsorted");
            if (ImGui::Selectable("New folder..."))
                s.openGroup = true;
            if (s.layoutDirty || s.openGroup)
                s.folders = false;
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    kit::prop_label("Tag");
    const int tagId = s.meta[i].tag;
    const auto tagPos = ImGui::GetCursorScreenPos();
    if (kit::chip(tag_name(tagId), kit::Tone::Dim, true, "Change tag"))
    {
        s.tags = !s.tags;
        s.folders = false;
    }
    RSR_TUT_CONTROL("atlas.frame.tag");
    if (tagId)
        d->AddCircleFilled({tagPos.x + m.space_s + 3.5f * m.scale, tagPos.y + m.chip_h * .5f}, 3.5f * m.scale,
                           tag_color(tagId));
    if (s.tags)
    {
        const ImVec2 dotsMin = ImGui::GetCursorScreenPos();
        for (int tag = 0; tag < 6; ++tag)
        {
            ImGui::PushID(tag);
            const float r = 7 * m.scale;
            const ImVec2 c = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("tag", {r * 2 + 4, r * 2 + 4});
            const ImVec2 cc{c.x + r + 2, c.y + r + 2};
            if (tag)
                d->AddCircleFilled(cc, r, tag_color(tag));
            else
                d->AddCircle(cc, r, t.dim, 0, 1.5f);
            if (s.meta[i].tag == tag)
                d->AddCircle(cc, r + 2.5f, t.text, 0, 1.5f);
            if (ImGui::IsItemClicked())
            {
                for (int k = 0; k < int(s.sources.size()); ++k)
                    if (k == i || (s.picked[i] && s.picked[k]))
                        s.meta[k].tag = tag;
                s.rowsDirty = true;
                s.tags = false;
                RSR_TUT_EVENT("atlas.tag_changed");
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tag_name(tag));
            ImGui::PopID();
            if (tag < 5)
                ImGui::SameLine(0, m.space_xs);
        }
        RSR_TUT_TARGET_RECT("atlas.frame.tag_colours", dotsMin, ImGui::GetItemRectMax());
    }
    kit::prop_label("Order");
    ImGui::SetNextItemWidth(130 * m.scale);
    {
        int order = i + 1;
        if (ImGui::InputInt("##order", &order) && !busy())
        {
            const int to = std::clamp(order - 1, 0, int(s.sources.size()) - 1);
            if (to != i)
            {
                std::fill(s.picked.begin(), s.picked.end(), char(0));
                s.picked[i] = 1;
                s.pickedCount = 1;
                move_to(s, i, to > i ? to + 1 : to);
            }
        }
        RSR_TUT_TARGET("atlas.frame.order");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Frame order is the flipbook order. Drag frames in the list or on the canvas too");
    if (particles(s))
    {
        kit::prop_label("Duration");
        ImGui::SetNextItemWidth(80 * m.scale);
        const float n = float(std::max(1u, frame_count(s)));
        float each = s.options.duration / n;
        if (ImGui::DragFloat("##frame-duration", &each, .001f, .001f, FLT_MAX, "%.3f s"))
            set_duration(s, each * n);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Time per frame. The whole sequence lasts %.3f s", s.options.duration);
    }
    tutorial_disclose(tutorial().more, ImGui::GetID("frame-more"));
    const bool more = kit::more_options("frame-more", -1, "More options");
    RSR_TUT_CONTROL("atlas.frame.more");
    RSR_TUT_STATE("atlas.more_open", more);
    if (!more)
    {
        const char *detail = particles(s) ? "" : "UI image limit";
        if (w > ImGui::CalcTextSize("More options").x + ImGui::CalcTextSize(detail).x + m.space_xl)
            ImGui::SameLine();
        ImGui::TextDisabled("%s", detail);
    }
    if (more)
    {
        const int r = i < int(s.srcRect.size()) ? s.srcRect[i] : -1;
        if (s.result && r >= 0)
        {
            const auto &q = s.result->rects[r];
            const ImVec2 placementMin = ImGui::GetCursorScreenPos();
            kit::prop_label("Placement");
            ImGui::TextDisabled("%u x %u at %u, %u", q.width, q.height, q.x, q.y);
            RSR_TUT_TARGET_RECT("atlas.frame.placement", placementMin,
                                (ImVec2{placementMin.x + w, ImGui::GetCursorScreenPos().y}));
        }
        ImGui::Dummy({0, m.space_xs});
        const ImVec2 actionsMin = ImGui::GetCursorScreenPos();
        if (kit::icon_button("inspect", kit::Icon::Eye, "Inspect"))
            open_inspector(s, i);
        ImGui::SameLine();
        ImGui::BeginDisabled(busy());
        const bool remove = kit::icon_button("remove", kit::Icon::Trash, "Remove");
        ImGui::EndDisabled();
        if (remove)
        {
            remove_picked(s);
            return;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(s.pickedCount > 1 ? "Remove the selected frames  Del" : "Remove this frame  Del");
        ImGui::SameLine();
        if (kit::icon_button("rename", kit::Icon::Edit, s.pickedCount > 1 ? "Batch rename  F2" : "Rename  F2"))
            s.openRename = true;
        ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x * .5f);
        if (kit::icon_button("group", kit::Icon::Folder, "Group into a folder"))
            s.openGroup = true;
        RSR_TUT_TARGET_RECT("atlas.frame.actions", actionsMin, ImGui::GetItemRectMax());

        const ImVec2 sourceMin = ImGui::GetCursorScreenPos();
        kit::prop_label("Source");
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", path_text(s.sources[i], false).c_str());
        ImGui::PopTextWrapPos();
        RSR_TUT_TARGET_RECT("atlas.frame.source", sourceMin, (ImVec2{sourceMin.x + w, ImGui::GetCursorScreenPos().y}));
        if (!particles(s))
        {
            const ImVec2 registryMin = ImGui::GetCursorScreenPos();
            kit::prop_label("UI image limit");
            ImGui::TextDisabled(s.options.expanded_ui_registry ? "Raised by a plugin" : "Limit of the game");
            RSR_TUT_TARGET_RECT("atlas.frame.registry", registryMin,
                                (ImVec2{registryMin.x + w, ImGui::GetCursorScreenPos().y}));
        }
    }
}
// Keep size choices inside the property rail, including on narrow displays. Choices are automatic plus every
// power of two from the builder's 64 start size up to the D3D11 texture dimension limit the builder enforces.
constexpr unsigned sheetSizeLimit = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
constexpr auto sheetSizes = [] {
    std::array<unsigned, std::bit_width(sheetSizeLimit / 64u) + 1> sizes{};
    for (std::size_t k = 1; k < sizes.size(); ++k)
        sizes[k] = 64u << (k - 1);
    return sizes;
}();
void choose_size(Ui &s, unsigned value, bool maximum)
{
    if (maximum)
    {
        s.options.maximum = value;
        if (s.options.size > value)
            s.options.size = 0;
    }
    else
    {
        s.options.size = value;
        s.options.custom_width = s.options.custom_height = 0;
        s.options.maximum = std::max(value, s.options.maximum);
    }
    mark(s);
}
void size_field(Ui &s, bool maximum)
{
    const auto &m = kit::met();
    ImGui::PushID(maximum ? "maximum" : "sheet-size");
    const unsigned current = maximum ? s.options.maximum : s.options.size;
    const std::string label = current ? std::to_string(current) : "Automatic";
    const ImGuiID key = ImGui::GetID("expanded");
    auto *storage = ImGui::GetStateStorage();
    tutorial_disclose(tutorial().sizes[maximum], key);
    if (ImGui::Button(label.c_str(), {-1, 0}))
        storage->SetBool(key, !storage->GetBool(key));
    if (maximum)
        RSR_TUT_TARGET("atlas.sheet.maximum");
    else
    {
        RSR_TUT_CONTROL("atlas.sheet.size");
        RSR_TUT_STATE("atlas.size_list_open", storage->GetBool(key));
    }
    if (storage->GetBool(key))
    {
        ImGui::PushID("choices");
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        bool first = true;
        for (unsigned value : sheetSizes)
        {
            if (!value && maximum)
                continue;
            const std::string choice = value ? std::to_string(value) : "Automatic";
            const float width = ImGui::CalcTextSize(choice.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
            if (!first && ImGui::GetItemRectMax().x + m.space_s + width <= right)
                ImGui::SameLine(0, m.space_s);
            first = false;
            if (ImGui::Button(choice.c_str()))
            {
                choose_size(s, value, maximum);
                storage->SetBool(key, false);
            }
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}
void sheet_tab(Ui &s)
{
    const auto &m = kit::met();
    ImGui::BeginDisabled(busy());
    kit::section_title("SHEET");
    kit::prop_label("Name");
    ImGui::SetNextItemWidth(-1);
    sheet_name_field("##export-name", s);
    if (tutorial_sheet(s))
        (void)RSR_TUT_STRING("atlas.sheet.name", &s.name);
    kit::prop_label("Texture profile");
    if (ImGui::GetContentRegionAvail().x < 190 * m.scale)
        ImGui::NewLine();
    {
        int mode = particles(s) ? 1 : 0;
        static const char *const purposes[] = {"UI images", "Flipbook"};
        if (kit::segmented("purpose", &mode, purposes, 2))
        {
            s.options.mode = mode ? AtlasMode::particles : AtlasMode::ui;
            mark(s);
        }
    }
    kit::prop_label("Sheet size");
    size_field(s, false);
    kit::prop_label("Maximum");
    size_field(s, true);
    tip(("The largest size Automatic may use. A texture can be at most " + std::to_string(sheetSizeLimit) +
         " pixels wide or high")
            .c_str());
    {
        bool custom = s.options.custom_width || s.options.custom_height;
        bool customEdited = ImGui::Checkbox("Custom width and height", &custom);
        if (tutorial_sheet(s))
            customEdited |= RSR_TUT_BOOL("atlas.sheet.custom", &custom);
        if (customEdited)
        {
            s.options.custom_width = custom ? 512 : 0;
            s.options.custom_height = custom ? 256 : 0;
            mark(s);
        }
        if (custom)
        {
            kit::prop_label("Width, height");
            ImGui::SetNextItemWidth(-1);
            int dimensions[2] = {int(s.options.custom_width), int(s.options.custom_height)};
            if (ImGui::InputInt2("##custom-size", dimensions))
            {
                s.options.custom_width = unsigned(std::clamp(dimensions[0], 1, int(sheetSizeLimit)));
                s.options.custom_height = unsigned(std::clamp(dimensions[1], 1, int(sheetSizeLimit)));
                mark(s);
            }
            RSR_TUT_TARGET("atlas.sheet.custom_size");
        }
    }
    if (ImGui::Checkbox("Uncompressed (sRGB)", &s.options.srgb))
        mark(s);
    if (particles(s))
    {
        kit::section_title("SEQUENCE");
        kit::prop_label("Duration");
        ImGui::SetNextItemWidth(-1);
        float dur = s.options.duration;
        if (ImGui::DragFloat("##duration", &dur, .05f, .001f, FLT_MAX, "%.3f s"))
            set_duration(s, dur);
        RSR_TUT_TARGET("atlas.sheet.duration");
        bool loop = s.options.loop;
        if (ImGui::Checkbox("Loop", &loop))
            set_loop(s, loop);
        rsr::ui::hint("Up to 256 frames, in the order of the list");
    }
    else if ([&] {
                 tutorial_disclose(tutorial().registry, ImGui::GetID("registry"));
                 const bool open = kit::more_options("registry", -1, "UI image limit");
                 RSR_TUT_CONTROL("atlas.sheet.registry");
                 RSR_TUT_STATE("atlas.registry_open", open);
                 return open;
             }())
    {
        if (ImGui::Checkbox("Limit raised by a plugin", &s.options.expanded_ui_registry))
        {
            s.limitChosen = true;
            mark(s);
        }
        RSR_TUT_TARGET("atlas.sheet.registry_expanded");
        tip(("The game holds " + std::to_string(atlas_ui_capacity(false)) +
             " UI images, with the plugin of Asset Limit Expansion " + std::to_string(atlas_ui_capacity(true)) +
             (limit_plugin().loads ? ". Your game has it" : ". Your game does not load it") +
             ". This goes on by itself when the sheet needs it and your game has the plugin. Everyone who uses the mod then "
             "needs that plugin")
                .c_str());
        kit::prop_label("Used by other sheets");
        ImGui::SetNextItemWidth(-1);
        int used = int(s.options.existing_ui_entries);
        bool usedEdited = ImGui::InputInt("##existing-ui-images", &used);
        if (tutorial_sheet(s))
            usedEdited |= RSR_TUT_INT("atlas.sheet.registry_used", &used);
        if (usedEdited)
        {
            // The builder checks the count against the selected registry capacity and reports overflow.
            s.options.existing_ui_entries = unsigned(std::max(used, 0));
            mark(s);
        }
        tip("All UI images that are loaded at the same time share this limit, those of the game too");
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kit::tok().ok), "Works in development mode only");
        RSR_TUT_TARGET("atlas.sheet.registry_mode");
    }
    ImGui::EndDisabled();
    if (kit::section_title("SHEETS", int(std::max<size_t>(1, s.sheets.size())), kit::Icon::Plus, "New sheet"))
        new_sheet(s);
    ensure_sheets(s);
    for (int k = 0; k < int(s.sheets.size()); ++k)
    {
        ImGui::PushID(k);
        const auto &nm = sheet_name(s, k);
        if (ImGui::Selectable(nm.c_str(), k == s.sheet, 0, {0, m.row_h * .75f}) && !busy())
            switch_sheet(s, k);
        if (k == s.sheet)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%d frames", int(s.sources.size()));
        }
        ImGui::PopID();
    }
    RSR_TUT_TARGET_RECT(
        "atlas.sheet.list",
        (ImVec2{ImGui::GetCursorScreenPos().x,
                ImGui::GetCursorScreenPos().y -
                    float(s.sheets.size()) * (m.row_h * .75f + ImGui::GetStyle().ItemSpacing.y)}),
        (ImVec2{ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y}));
    ImGui::BeginDisabled(busy());
    if (kit::secondary_button("New sheet", kit::Icon::Plus))
        new_sheet(s);
    ImGui::SameLine();
    if (kit::secondary_button(s.sheets.size() > 1 ? "Delete sheet" : "Clear sheet", kit::Icon::Trash))
        s.openClear = true;
    RSR_TUT_TARGET("atlas.sheet.delete");
    ImGui::EndDisabled();
}
/* Current pack or export job for the brand-kit job card and ring; false when idle. */
bool job_view(Ui &s, const char *&title, char *detail, int size, float &fraction)
{
    fraction = -1;
    title = "Saving";
    std::snprintf(detail, size_t(size), "Writing the files of the sheet");
    if (s.testJob > -2)
    {
        title = "Packing";
        fraction = s.testJob;
        std::snprintf(detail, size_t(size), "Packing the sheet");
        return true;
    }
    if (s.worker.valid() && s.progress)
    {
        title = "Packing";
        fraction = float(s.progress->done) / std::max(1u, s.progress->total.load());
        std::scoped_lock lock(s.progress->mutex);
        std::snprintf(detail, size_t(size), "%s", s.progress->label.c_str());
        return true;
    }
    if (s.exportVerifier.valid())
    {
        title = "Saving";
        std::snprintf(detail, size_t(size), "Checking the images once more");
        return true;
    }
    return s.exporter.valid();
}
void export_tab(Ui &s)
{
    const auto &m = kit::met();
    {
        const char *title;
        char detail[96];
        float fraction;
        const float w = ImGui::GetContentRegionAvail().x;
        if (job_view(s, title, detail, int(sizeof detail), fraction))
        {
            const float d = std::round(112 * m.scale);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - d) * .5f);
            kit::progress_ring("ring", fraction, 0, d, kit::Icon::Atlas);
            ImGui::Dummy({0, m.space_s});
            kit::JobCard card;
            card.title = title;
            card.subtitle = detail;
            card.state = kit::JobState::Running;
            card.progress = fraction;
            card.module = kit::Module::Atlas;
            card.style = kit::JobStyle::TwoColour;
            card.tooltip = detail;
            kit::job_card("job", card, {w, 0});
            RSR_TUT_TARGET("atlas.export.job");
            ImGui::Dummy({0, m.space_s});
        }
        else if (s.lastJob)
        {
            static const char *const titles[] = {"", "The preview is ready", "The sheet was not built",
                                                 "The sheet is saved", "The sheet was not saved"};
            kit::JobCard card;
            card.title = titles[s.lastJob];
            card.subtitle = s.lastJobText.c_str();
            const bool failed = s.lastJob == 2 || s.lastJob == 4;
            card.state = failed ? kit::JobState::Failed : kit::JobState::Done;
            card.progress = 1;
            card.module = kit::Module::Atlas;
            card.style = failed ? kit::JobStyle::Alert : kit::JobStyle::Tinted;
            card.tooltip = s.lastJobText.c_str();
            if (kit::job_card("last-job", card, {w, 0}) && failed)
                s.error.clear();
            RSR_TUT_TARGET("atlas.export.job");
            ImGui::Dummy({0, m.space_s});
        }
    }
    kit::section_title("SAVE");
    kit::prop_label("Folder");
    ImGui::SetNextItemWidth(-1 - kit::met().icon_button - m.space_xs);
    ImGui::InputText("##output", &s.output);
    RSR_TUT_TARGET("atlas.export.folder");
    ImGui::SameLine(0, m.space_xs);
    if (rsr::browse_icon(true, "atlas-output", "Choose the folder that gets the folder of the sheet"))
    {
        auto p = pick(true);
        if (!p.empty())
            s.output = path_text(path_utf8(p) / path_utf8(s.name), false);
    }
    const bool ready = s.result && !s.dirty && !busy();
    if (kit::primary_button("Save sheet##export", kit::Icon::Upload, {-1, 0}, ready && !s.output.empty()))
        export_now();
    redesign_tip(!ready || !s.output.empty(), "Choose a folder first");
    if (s.dirty && s.result)
    {
        kit::hint_box("The sheet changed. Build the preview, then save");
        if (kit::secondary_button("Build preview", kit::Icon::Play, {0, 0}, !busy()))
            build();
    }
    else if (!s.result && !s.sources.empty())
        kit::hint_box("Build the preview first", kit::Tone::Neutral, kit::Icon::Info);
    const ImVec2 writesMin = ImGui::GetCursorScreenPos();
    const float writesW = ImGui::GetContentRegionAvail().x;
    kit::section_title("FILES");
    ImGui::PushTextWrapPos(0);
    {
        // Same list and order as start_export, without truncating long sheet names.
        kit::push_font_mono();
        for (const auto &relative :
             {std::string("build.json"), s.name + ".png", s.name + ".atlas.json", "texture/atlases/" + s.name + ".dds",
              particles(s) ? "texture_anim/" + s.name + ".txan" : "ui_image/atlases/" + s.name + ".json",
              std::string(".atlas-source-evidence.json")})
            ImGui::TextDisabled("%s", relative.c_str());
        kit::pop_font();
    }
    ImGui::PopTextWrapPos();
    RSR_TUT_TARGET_RECT("atlas.export.writes", writesMin,
                        (ImVec2{writesMin.x + writesW, ImGui::GetCursorScreenPos().y}));

    if (!s.lastExport.empty())
    {
        const ImVec2 lastMin = ImGui::GetCursorScreenPos();
        const float lastW = ImGui::GetContentRegionAvail().x;
        kit::section_title("LAST SAVED");
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", s.lastExport.c_str());
        ImGui::PopTextWrapPos();
        RSR_TUT_TARGET_RECT("atlas.export.last", lastMin, (ImVec2{lastMin.x + lastW, ImGui::GetCursorScreenPos().y}));
    }
}

#include "universal_atlas_panels.inl"
#include "universal_atlas_simple.inl"
/* A tab of the full workspace, for F3. */
void show_tab(int tab)
{
    ui().details = true;
    ui().propTab = tab;
}
void register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = rsr::ui::palette;
    auto add = [](const char *id, const char *label, kit::Icon icon, std::function<void()> run, const char *keywords) {
        pal::Entry e;
        e.id = id;
        e.label = label;
        e.group = "Atlas";
        e.icon = icon;
        e.run = std::move(run);
        e.context = "atlas";
        e.keywords = keywords;
        pal::add(std::move(e));
    };
    add("atlas.add_images", "Add images", kit::Icon::Image, [] { add_images_dialog(); }, "import files frames png dds");
    add("atlas.add_folder", "Add folder", kit::Icon::Folder, [] { add_folder_dialog(); }, "import directory frames");
    add("atlas.build", "Build preview", kit::Icon::Play, [] { build(); }, "pack sheet rebuild");
    add("atlas.export", "Save sheet", kit::Icon::Upload, [] { save_sheet(); }, "export atlas write txan dds build.json");
    add("atlas.clear", "Clear sheet", kit::Icon::Trash, [] { ui().openClear = true; }, "remove all frames");
    add("atlas.new_sheet", "New sheet", kit::Icon::Plus, [] { new_sheet(ui()); }, "atlas sheet add");
    add("atlas.rename", "Rename selected frames", kit::Icon::Edit, [] { ui().openRename = true; }, "batch rename F2");
    add("atlas.group", "Group selected frames", kit::Icon::Folder, [] { ui().details = ui().openGroup = true; }, "folder move");
    add("atlas.remove", "Remove selected frames", kit::Icon::Trash, [] { remove_picked(ui()); }, "delete frames");
    add("atlas.sort", "Sort frames by name", kit::Icon::List, [] { sort_by_name(ui()); }, "order alphabetical");
    add(
        "atlas.play", "Play or pause flipbook", kit::Icon::Play,
        [] {
            auto &s = ui();
            s.playing = !s.playing;
            s.previewMode = 0;
        },
        "flipbook animation");
    add(
        "atlas.inspector", "Open Texture inspector", kit::Icon::Eye,
        [] {
            auto &s = ui();
            s.previewMode = s.previewMode ? 0 : 1;
        },
        "inspect frame pixels mips");
    add(
        "atlas.checker", "Toggle checkerboard", kit::Icon::Grid,
        [] {
            auto &s = ui();
            s.checker = !s.checker;
        },
        "view background");
    add(
        "atlas.bounds", "Toggle image bounds", kit::Icon::Maximize,
        [] {
            auto &s = ui();
            s.outlines = !s.outlines;
        },
        "view outlines");
    add(
        "atlas.padding", "Toggle padding overlay", kit::Icon::Layers,
        [] {
            auto &s = ui();
            s.padOverlay = !s.padOverlay;
        },
        "view extrude");
    add("atlas.tab_frame", "Frame properties", kit::Icon::Image, [] { show_tab(0); }, "tab");
    add("atlas.tab_sheet", "Sheet settings", kit::Icon::Grid, [] { show_tab(1); },
        "tab purpose texture profile size padding");
    add("atlas.tab_export", "Save settings", kit::Icon::Upload, [] { show_tab(2); }, "tab export output folder");
}
/* Rows of the header of the full workspace: what does not fit in the first row gets rows of its own. */
bool header_compact(float width)
{
    return width < 1400 * kit::met().scale;
}
bool header_narrow(float width)
{
    return width < 1160 * kit::met().scale;
}
float header_height(float width)
{
    const auto &m = kit::met();
    return m.header_h + m.strip_h + m.header2_h * float(1 + header_compact(width) + header_narrow(width));
}
void header(Ui &s)
{
    const auto &m = kit::met();
    kit::Module next = kit::Module::Atlas;
    const bool b = busy();
    const float width = ImGui::GetContentRegionAvail().x;
    kit::area_header_begin("atlas-hdr", kit::Module::ReDesign, &next);
    RSR_TUT_TARGET("atlas.modules");
    redesign_tabs(kit::Module::Atlas, next);
    const bool compact = header_compact(width), narrow = header_narrow(width);
    auto commands = [&] {
        panel_button(s, Panel::Images, "Images");
        panel_button(s, Panel::Pack, "Pack");
        panel_button(s, Panel::View, "View");
    };
    if (!narrow)
        commands();
    if (!compact)
        sheet_controls(s);
    /* Status for the log chip, then Build preview right before the tail. */
    char status[96];
    kit::Tone tone = kit::Tone::Dim;
    if (s.worker.valid() || s.testJob > -2)
    {
        std::snprintf(status, sizeof status, "Packing");
        tone = kit::Tone::Accent;
    }
    else if (s.exportVerifier.valid())
    {
        std::snprintf(status, sizeof status, "Saving");
        tone = kit::Tone::Accent;
    }
    else if (s.exporter.valid())
    {
        std::snprintf(status, sizeof status, "Saving");
        tone = kit::Tone::Accent;
    }
    else if (!s.error.empty())
    {
        std::snprintf(status, sizeof status, "Failed");
        tone = kit::Tone::Err;
    }
    else if (s.result && s.dirty)
    {
        std::snprintf(status, sizeof status, "Changed");
        tone = kit::Tone::Warn;
    }
    else if (s.result)
    {
        std::snprintf(status, sizeof status, "Ready");
        tone = kit::Tone::Ok;
    }
    else
        std::snprintf(status, sizeof status, s.sources.empty() ? "No frames" : "Not built");
    const bool exportReady = s.result && !s.dirty;
    const char *primary = exportReady ? "Save sheet" : "Build first";
    {
        const float fs = ImGui::GetFontSize();
        const float logW =
            m.space_s + fs * .85f + m.space_xs + ImGui::CalcTextSize(status).x + m.space_xs + fs * .6f + m.space_s;
        kit::push_font_semibold();
        const float priW = m.space_m + fs * .85f + m.space_s + ImGui::CalcTextSize(primary).x + m.space_m;
        kit::pop_font();
        const float buildW = m.space_l * 2 + fs * .85f + m.space_s + ImGui::CalcTextSize("Build preview").x;
        auto *window = ImGui::GetCurrentWindow();
        const float right = window->WorkRect.Max.x - m.space_s - priW - m.space_s - logW - m.space_m - buildW;
        if (right > window->DC.CursorPos.x)
            window->DC.CursorPos.x = right;
    }
    if (kit::chip(status, tone, true, "Open the log of the sheet"))
        toggle_panel(s, Panel::Log);
    RSR_TUT_CONTROL("atlas.status");
    if (kit::secondary_button("Build preview", kit::Icon::Play, {0, 0}, !b && !s.sources.empty()))
        build();
    RSR_TUT_TARGET("atlas.build");
    kit::HeaderTail tail;
    tail.primary_label = primary;
    tail.primary_icon = exportReady ? kit::Icon::Upload : kit::Icon::Play;
    tail.primary_enabled = !b && !s.sources.empty();
    tail.primary_tooltip = s.sources.empty() ? "Add images first"
                           : b               ? "The sheet is being built or saved"
                           : exportReady     ? kSaveTip
                                             : "Only a sheet that is built can be saved";
    const int r = kit::area_header_end(tail);
    if (r & kit::HeaderPrimaryClicked)
    {
        if (exportReady)
            save_sheet();
        else
            build();
    }
    if (next != kit::Module::Atlas)
        switch_module(state(), next);
    if (compact)
    {
        kit::area_header_row2_begin("atlas-sheets");
        if (narrow)
            commands();
        sheet_controls(s);
        kit::area_header_row2_end();
    }
    /* Row 2: edges, colour space, loop, efficiency, view toggles and zoom. */
    kit::area_header_row2_begin("atlas-row2");
    if (kit::chip("Fewer settings", kit::Tone::Accent, false, "Back to the short view of the sheet"))
        s.details = false;
    ImGui::BeginDisabled(b);
    {
        int padding = int(s.options.padding), extrusion = int(s.options.extrusion);
        // Padding is bounded only by the builder rule that a 1 px frame plus padding on both sides fits the maximum.
        const int maxPadding = int((std::max(1u, s.options.maximum) - 1) / 2);
        ImGui::TextDisabled("Padding");
        ImGui::SetNextItemWidth(56 * m.scale);
        bool padEdited =
            ImGui::DragInt("##pad", &padding, 1, 0, maxPadding, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (tutorial_sheet(s))
            padEdited |= RSR_TUT_INT("atlas.padding", &padding);
        if (padEdited)
        {
            s.options.padding = unsigned(std::clamp(padding, 0, maxPadding));
            s.options.extrusion = std::min(s.options.extrusion, s.options.padding);
            mark(s);
        }
        ImGui::TextDisabled("Extrude");
        ImGui::SetNextItemWidth(56 * m.scale);
        bool extrudeEdited =
            ImGui::DragInt("##ext", &extrusion, 1, 0, int(s.options.padding), "%d", ImGuiSliderFlags_AlwaysClamp);
        if (tutorial_sheet(s))
            extrudeEdited |= RSR_TUT_INT("atlas.extrude", &extrusion);
        if (extrudeEdited)
        {
            s.options.extrusion = unsigned(std::clamp(extrusion, 0, int(s.options.padding)));
            mark(s);
        }
        tip("Repeats the edge pixels of each image in the padding, so the colours of its neighbours do not show at the "
            "edge");
    }
    if (kit::chip("sRGB", s.options.srgb ? kit::Tone::Accent : kit::Tone::Dim, false,
                  "Uncompressed (sRGB), for colours. Off for data such as masks"))
    {
        s.options.srgb = !s.options.srgb;
        mark(s);
    }
    RSR_TUT_TARGET("atlas.srgb");
    ImGui::EndDisabled();
    if (particles(s) && kit::chip("Loop", s.options.loop ? kit::Tone::Accent : kit::Tone::Dim, false,
                                   "Start again after the last frame"))
        set_loop(s, !s.options.loop);
    if (narrow)
    {
        kit::area_header_row2_end();
        kit::area_header_row2_begin("atlas-view");
    }
    else
        kit::header_gap();
    {
        const char *title;
        char detail[96];
        float fraction;
        if (job_view(s, title, detail, int(sizeof detail), fraction))
        {
            const float g = kit::met().control_h;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({g, g});
            kit::draw_job_glyph(ImGui::GetWindowDrawList(), {p.x + g * .5f, p.y + g * .5f}, g * .8f,
                                kit::JobState::Running, fraction, identity());
            if (fraction >= 0)
                ImGui::TextDisabled("%s %d%%", title, int(fraction * 100 + .5f));
            else
                ImGui::TextDisabled("%s", title);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", detail);
        }
        else if (s.result)
        {
            char pct[16];
            std::snprintf(pct, sizeof pct, "%d%%", int(s.result->occupancy * 100 + .5));
            ImGui::TextDisabled("Efficiency");
            {
                const float w = (width < 740 * m.scale ? 80 : 180) * m.scale, h = 9 * m.scale;
                ImGui::Dummy({w, ImGui::GetFrameHeight()});
                RSR_TUT_TARGET("atlas.efficiency");
                auto *d = ImGui::GetWindowDrawList();
                const auto a = ImGui::GetItemRectMin();
                const float y = a.y + (ImGui::GetFrameHeight() - h) * .5f;
                d->AddRectFilled({a.x, y}, {a.x + w, y + h}, kit::tok().raised, h * .5f);
                d->AddRectFilled({a.x, y}, {a.x + w * float(s.result->occupancy), y + h}, identity(), h * .5f);
            }
            ImGui::TextDisabled("%s", pct);
        }
    }
    {
        char zoom[16];
        std::snprintf(zoom, sizeof zoom, "%d%%", int(s.zoom * 100 + .5f));
        const float zw = ImGui::CalcTextSize(zoom).x + m.space_l + m.space_s;
        auto *window = ImGui::GetCurrentWindow();
        const float x = window->WorkRect.Max.x - m.space_m - zw - 3 * (m.icon_button + m.space_s);
        if (x > window->DC.CursorPos.x)
            window->DC.CursorPos.x = x;
        kit::icon_toggle("checker", kit::Icon::Grid, &s.checker, "Checkerboard");
        kit::icon_toggle("bounds", kit::Icon::Maximize, &s.outlines, "Image bounds");
        kit::icon_toggle("padov", kit::Icon::Layers, &s.padOverlay, "Padding and extrude overlay");
        if (kit::chip(zoom, kit::Tone::Neutral, false, "Click to fit. Ctrl and wheel zooms, middle drag pans"))
        {
            s.zoom = 1;
            s.pan = {0, 0};
        }
        if (tutorial().active)
            (void)RSR_TUT_FLOAT("atlas.zoom", &s.zoom);
    }
    kit::area_header_row2_end();
}
bool shellFooter = false;
void hint_row(Ui &s, float h)
{
    if (!s.details)
    {
        simple_hint_row(s, h);
        return;
    }
    const auto &m = kit::met();
    const auto &t = kit::tok();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, t.panel);
    d->AddLine(p, {p.x + w, p.y}, t.line);
    RSR_TUT_TARGET_RECT("atlas.hints", p, (ImVec2{p.x + w, p.y + h}));
    ImGui::SetCursorScreenPos({p.x + m.space_m, p.y + (h - ImGui::GetFontSize()) * .5f - 2});
    kit::push_font_small();
    if (s.previewMode == 1)
    {
        kit::status_hint("Dbl click", "Inspect frame");
        ImGui::SameLine(0, m.space_l);
        kit::status_hint("Wheel", "Zoom to pixels");
    }
    else
    {
        kit::status_hint("Shift+Space", "Play flipbook");
        ImGui::SameLine(0, m.space_l);
        kit::status_hint("Dbl click", "Inspect frame");
        if (w > 780 * m.scale)
        {
            ImGui::SameLine(0, m.space_l);
            kit::status_hint("Drag", "Reorder or add");
        }
        if (w > 940 * m.scale)
        {
            ImGui::SameLine(0, m.space_l);
            kit::status_hint("F2", "Rename");
        }
    }
    char info[160];
    if (s.result)
        std::snprintf(info, sizeof info, "%s     %u frames     %d%% used", s.name.c_str(),
                      unsigned(s.result->rects.size()), int(s.result->occupancy * 100 + .5));
    else
        std::snprintf(info, sizeof info, "%s     %d frames", s.name.c_str(), int(s.sources.size()));
    if (s.previewMode == 1 && s.selected >= 0 && s.selected < int(s.names.size()))
        std::snprintf(info, sizeof info, "%s", s.names[s.selected].c_str());
    const float iw = ImGui::CalcTextSize(info).x;
    ImGui::SameLine(0, 0);
    const float x = p.x + w - iw - m.space_m;
    if (x > ImGui::GetCursorScreenPos().x)
    {
        ImGui::SetCursorScreenPos({x, ImGui::GetCursorScreenPos().y});
        ImGui::TextDisabled("%s", info);
    }
    kit::pop_font();
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({0, 0});
}
// The standard shell still handles shortcuts, module menus, pins and the grid.
bool captureRequested = false;
int captureVariant = 0;
void prepare_demo(int variant, ID3D11Device *device);
void tutorial_finish(Ui &s, bool &maximized)
{
    auto &q = tutorial();
    if (!q.closing || busy())
        return;
    ensure_sheets(s);
    for (int k = int(s.sheets.size()); k-- > 0;)
    {
        auto &role = k == s.sheet ? s.role : s.sheets[k].role;
        if (role != SheetRole::Tutorial)
            continue;
        const auto &sources = k == s.sheet ? s.sources : s.sheets[k].sources;
        /* a sheet that holds the user's own images stays */
        if (std::any_of(sources.begin(), sources.end(),
                        [](const fs::path &p) { return !rsr::ui::tutorial::in_workspace(p); }))
        {
            role = SheetRole::User;
            continue;
        }
        const bool last = s.sheets.size() == 1;
        switch_sheet(s, k);
        delete_sheet(s);
        if (last)
            s.role = SheetRole::User; /* the last sheet is only emptied */
    }
    s.sheet = std::clamp(s.sheet, 0, int(s.sheets.size()) - 1);
    bool home = s.role == SheetRole::Return;
    for (int k = 0; !home && k < int(s.sheets.size()); ++k)
        if (k != s.sheet && s.sheets[k].role == SheetRole::Return)
        {
            switch_sheet(s, k);
            home = true;
        }
    s.role = SheetRole::User;
    s.panel = q.panel;
    s.details = q.details;
    s.filters = q.filters;
    s.outlines = q.outlines;
    s.checker = q.checker;
    s.onion = q.onion;
    s.padOverlay = q.padOverlay;
    maximized = q.maximized;
    std::snprintf(s.filter, sizeof s.filter, "%s", q.filter.c_str());
    q.searchBack = true;
    s.tagMask = q.tagMask;
    s.previewMode = q.previewMode;
    s.propTab = q.propTab;
    s.zoom = q.zoom;
    s.pan = q.pan;
    if (home && q.picked.size() == s.sources.size())
    {
        s.picked = q.picked;
        s.selected = q.selected;
        s.frame = q.frame;
        count_picked(s);
    }
    s.groups.clear();
    s.closedGroups = q.closedGroups;
    s.folders = s.tags = false;
    s.layoutDirty = true;
    q.active = q.closing = false;
    q.reveal = -1;
    q.confirm = Panel::None;
    q.files.clear();
    q.complete.clear();
}
/* Makes a tutorial sheet current; the user's sheet stays untouched next to it. */
void tutorial_begin(Ui &s, bool &maximized)
{
    auto &q = tutorial();
    ensure_sheets(s);
    if (!q.active)
    {
        rebuild_groups(s);
        q.active = true;
        q.panel = s.panel;
        q.details = s.details;
        q.filters = s.filters;
        q.outlines = s.outlines;
        q.checker = s.checker;
        q.onion = s.onion;
        q.padOverlay = s.padOverlay;
        q.maximized = maximized;
        q.filter = s.filter;
        q.tagMask = s.tagMask;
        q.previewMode = s.previewMode;
        q.propTab = s.propTab;
        q.selected = s.selected;
        q.frame = s.frame;
        q.zoom = s.zoom;
        q.pan = s.pan;
        q.picked = s.picked;
        q.closedGroups = s.closedGroups;
        s.role = SheetRole::Return;
        rsr::ui::tutorial::on_exit([&maximized] { /* draw()'s static, alive for the whole run of the program */
            tutorial().closing = true;
            tutorial_finish(ui(), maximized); /* while a build runs, draw() calls it again when the build is done */
        });
    }
    if (tutorial_sheet(s))
        return;
    for (int k = 0; k < int(s.sheets.size()); ++k)
        if (k != s.sheet && s.sheets[k].role == SheetRole::Tutorial)
        {
            switch_sheet(s, k);
            return;
        }
    new_sheet(s);
    s.role = SheetRole::Tutorial;
}
fs::path tutorial_file(const char *relative)
{
    return fs::absolute(rsr::ui::tutorial::example(relative)).lexically_normal();
}
bool tutorial_holds(const std::vector<fs::path> &sources, const char *folder)
{
    const auto root = tutorial_file(folder);
    return std::any_of(sources.begin(), sources.end(), [&](const fs::path &p) { return p.parent_path() == root; });
}
/* The example folder was loaded in full in this run and the current tutorial sheet still holds images from it. */
bool tutorial_has(const Ui &s, const char *folder)
{
    auto &q = tutorial();
    if (!tutorial_sheet(s) || !tutorial_holds(s.sources, folder))
        return false;
    if (q.complete.contains(folder))
        return true;
    auto &files = q.files[folder];
    if (files.empty())
    {
        std::error_code ec;
        for (fs::directory_iterator it(tutorial_file(folder), ec), end; !ec && it != end; it.increment(ec))
            if (supported(it->path()))
                files.push_back(it->path().lexically_normal());
    }
    for (const auto &file : files)
        if (std::find(s.sources.begin(), s.sources.end(), file) == s.sources.end())
            return false;
    if (files.empty())
        return false;
    q.complete.insert(folder);
    return true;
}
int tutorial_frame(const Ui &s, const std::string &name)
{
    const auto it = std::find(s.names.begin(), s.names.end(), name);
    return it == s.names.end() ? -1 : int(it - s.names.begin());
}
/* Opens the frame's folder, clears a filter that hides it and asks the list to scroll to it. */
void tutorial_reveal(Ui &s, int i)
{
    if (i < 0)
        return;
    if (s.layoutDirty)
        rebuild_groups(s);
    for (auto &g : s.groups)
        if (std::find(g.items.begin(), g.items.end(), i) != g.items.end())
            g.open = true;
    if (!contains_nocase(s.names[i], s.filter))
        s.filter[0] = 0;
    if (s.tagMask && !((s.tagMask >> s.meta[i].tag) & 1))
        s.tagMask = 0;
    s.rowsDirty = true;
    tutorial().reveal = i;
}
void tutorial_requests(Ui &s, bool &maximized)
{
    if (busy())
        return;
    const auto words = [](const char *text) {
        std::istringstream in(text);
        std::vector<std::string> out;
        for (std::string word; in >> word;)
            out.push_back(word);
        return out;
    };
    const auto frame_at = [&](const std::vector<std::string> &names, std::size_t k) {
        return k < names.size() ? tutorial_frame(s, names[k]) : -1;
    };
    if (const char *arg = RSR_TUT_REQUEST("atlas.show"))
    {
        tutorial_begin(s, maximized);
        maximized = false;
        for (const auto &word : words(arg))
        {
            if (word == "all")
            {
                s.panel = Panel::None;
                s.filters = false;
                s.filter[0] = 0;
                s.tagMask = 0;
                s.rowsDirty = true;
            }
            else if (word == "frame" || word == "sheet" || word == "export")
            {
                s.panel = Panel::None;
                s.propTab = word == "frame" ? 0 : word == "sheet" ? 1 : 2;
                if (word == "frame" && s.selected < 0)
                    pick_item(s, 0, false, false);
            }
            else if (word == "flipbook")
                s.previewMode = 0;
            else if (word == "inspector")
            {
                s.previewMode = 1;
                if (s.selected < 0)
                    pick_item(s, 0, false, false);
            }
            else if (word == "filters" || word == "nofilters")
                s.filters = word == "filters";
            else if (word == "tags")
            {
                s.tags = true;
                s.folders = false;
            }
            else if (word == "more")
                tutorial().more.want = 1;
            else if (word == "registry")
                tutorial().registry.want = 1;
            else
                for (int k = 0; k <= int(Panel::Log); ++k)
                    if (word == panel_key(Panel(k)))
                    {
                        s.panel = Panel(k);
                        s.scrollPanel = true;
                    }
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.load"))
    {
        tutorial_begin(s, maximized);
        add({tutorial_file(arg)});
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.new_sheet"); arg)
    {
        tutorial_begin(s, maximized);
        new_sheet(s);
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.switch_sheet"))
    {
        tutorial_begin(s, maximized);
        for (int k = 0; k < int(s.sheets.size()); ++k)
            if (k != s.sheet && s.sheets[k].role == SheetRole::Tutorial && tutorial_holds(s.sheets[k].sources, arg))
            {
                switch_sheet(s, k);
                break;
            }
    }
    /* Everything below edits frames, options or the view of a tutorial sheet, never one of the user's. */
    const auto on_sheet = [&](const char *arg) {
        if (arg)
            tutorial_begin(s, maximized);
        return arg != nullptr;
    };
    if (const char *arg = RSR_TUT_REQUEST("atlas.reveal"); on_sheet(arg))
        tutorial_reveal(s, tutorial_frame(s, arg));
    if (const char *arg = RSR_TUT_REQUEST("atlas.select_file"); on_sheet(arg))
    {
        const auto it = std::find(s.sources.begin(), s.sources.end(), tutorial_file(arg));
        if (it != s.sources.end())
        {
            pick_item(s, int(it - s.sources.begin()), false, false);
            tutorial_reveal(s, s.selected);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.select"); on_sheet(arg))
    {
        bool first = true;
        for (const auto &name : words(arg))
            if (const int i = tutorial_frame(s, name); i >= 0)
            {
                pick_item(s, i, !first, false);
                first = false;
            }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.select_range"); on_sheet(arg))
    {
        const auto names = words(arg);
        const int a = frame_at(names, 0), b = frame_at(names, 1);
        if (a >= 0 && b >= 0)
        {
            pick_item(s, a, false, false);
            pick_item(s, b, false, true);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.clear_selection"); on_sheet(arg))
    {
        std::fill(s.picked.begin(), s.picked.end(), char(0));
        s.pickedCount = 0;
        s.selected = -1;
        RSR_TUT_EVENT("atlas.selection_cleared");
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.fold"); on_sheet(arg))
    {
        if (s.layoutDirty)
            rebuild_groups(s);
        for (auto &g : s.groups)
            if (g.name == arg)
            {
                g.open = !g.open;
                s.rowsDirty = true;
                RSR_TUT_EVENT("atlas.folder_toggled");
            }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.folder"); on_sheet(arg))
    {
        const auto names = words(arg);
        if (const int i = frame_at(names, 0); i >= 0 && names.size() > 1)
        {
            pick_item(s, i, false, false);
            set_folder(s, i, names[1]);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.tag"); on_sheet(arg))
        for (int tag = 0; tag < 6; ++tag)
            if (std::string_view(tag_name(tag)) == arg)
            {
                for (int k = 0; k < int(s.sources.size()); ++k)
                    if (s.picked[k])
                        s.meta[k].tag = tag;
                s.rowsDirty = true;
                s.tags = false;
                RSR_TUT_EVENT("atlas.tag_changed");
            }
    if (const char *arg = RSR_TUT_REQUEST("atlas.move_before"); on_sheet(arg))
    {
        const auto names = words(arg);
        const int a = frame_at(names, 0), b = frame_at(names, 1);
        if (a >= 0 && b >= 0)
        {
            pick_item(s, a, false, false);
            move_to(s, a, b);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.move_last"); on_sheet(arg))
        if (const int i = tutorial_frame(s, arg); i >= 0)
        {
            pick_item(s, i, false, false);
            move_to(s, i, int(s.sources.size()));
        }
    if (const char *arg = RSR_TUT_REQUEST("atlas.purpose"); on_sheet(arg))
    {
        s.options.mode = std::string_view(arg) == "flipbook" ? AtlasMode::particles : AtlasMode::ui;
        mark(s);
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.custom_size"); on_sheet(arg))
    {
        std::istringstream in(arg);
        if (int width = 0, height = 0; in >> width >> height)
        {
            s.options.custom_width = unsigned(std::clamp(width, 1, int(sheetSizeLimit)));
            s.options.custom_height = unsigned(std::clamp(height, 1, int(sheetSizeLimit)));
            mark(s);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.fps"); on_sheet(arg))
    {
        std::istringstream in(arg);
        if (float fps = 0; in >> fps && fps > 0 && s.result)
            set_duration(s, float(s.result->rects.size()) / fps);
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.sort"); on_sheet(arg))
        sort_by_name(s);
    if (const char *arg = RSR_TUT_REQUEST("atlas.confirm"); on_sheet(arg))
    {
        const Panel panel = std::string_view(arg) == "rename" ? Panel::Rename : Panel::Group;
        if (s.panel == panel)
            tutorial().confirm = panel;
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.play"); on_sheet(arg))
    {
        s.previewMode = 0;
        s.playing = true;
        s.clock = 0;
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.loop"); on_sheet(arg))
        set_loop(s, !s.options.loop);
    if (const char *arg = RSR_TUT_REQUEST("atlas.scrub"); on_sheet(arg))
        if (const int i = tutorial_frame(s, arg); i >= 0 && i < int(s.srcRect.size()) && s.srcRect[i] >= 0)
        {
            s.previewMode = 0;
            s.frame = unsigned(s.srcRect[i]);
            s.playing = false;
            s.clock = 0;
            RSR_TUT_EVENT("atlas.scrubbed");
        }
    if (const char *arg = RSR_TUT_REQUEST("atlas.pan"); on_sheet(arg))
    {
        std::istringstream in(arg);
        if (float x = 0, y = 0; in >> x >> y)
            s.pan = {s.pan.x + x, s.pan.y + y};
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.fit"); on_sheet(arg))
    {
        s.zoom = 1;
        s.pan = {0, 0};
    }
    if (const char *arg = RSR_TUT_REQUEST("atlas.maximize"); on_sheet(arg))
        maximized = std::string_view(arg) == "on";
    if (const char *arg = RSR_TUT_REQUEST("atlas.output"); on_sheet(arg))
    {
        /* a new folder every time, always inside the tutorial workspace; nothing is written here */
        s.output = free_folder(rsr::ui::tutorial::workspace() / "atlas" / "out" / path_utf8(s.name));
    }
}
void tutorial_states(const Ui &s, bool maximized)
{
    const bool live = rsr::ui::tutorial::g_live, own = live && tutorial_sheet(s), idle = !busy();
    const bool built = own && idle && s.result && !s.dirty;
    const bool icons = own && tutorial_has(s, "atlas/icons"), spark = own && tutorial_has(s, "atlas/spark");
    const bool inside = own && !s.output.empty() && rsr::ui::tutorial::in_workspace(path_utf8(s.output));
    const bool unique = own && std::set<std::string>(s.names.begin(), s.names.end()).size() == s.names.size();
    const bool custom = s.options.custom_width || s.options.custom_height;
    RSR_TUT_STATE("atlas.idle", live && idle);
    RSR_TUT_STATE("atlas.has_icons", icons);
    RSR_TUT_STATE("atlas.has_spark", spark);
    RSR_TUT_STATE("atlas.has_icons_and_spark", icons && spark);
    RSR_TUT_STATE("atlas.has_odd_frame", spark && tutorial_holds(s.sources, "atlas/odd"));
    RSR_TUT_STATE("atlas.names_repeat", own && !unique);
    RSR_TUT_STATE("atlas.names_unique", unique && !s.names.empty());
    RSR_TUT_STATE("atlas.several_selected", own && s.pickedCount > 1);
    RSR_TUT_STATE("atlas.is_flipbook", own && particles(s));
    RSR_TUT_STATE("atlas.custom_on", own && custom);
    RSR_TUT_STATE("atlas.custom_off", own && !custom);
    RSR_TUT_STATE("atlas.size_automatic", own && !s.options.size && !custom);
    RSR_TUT_STATE("atlas.size_fixed", own && s.options.size);
    RSR_TUT_STATE("atlas.built", built);
    RSR_TUT_STATE("atlas.build_failed", own && idle && s.lastJob == 2 && !s.error.empty());
    RSR_TUT_STATE("atlas.no_error", own && idle && s.error.empty());
    RSR_TUT_STATE("atlas.icons_ready", icons && built);
    RSR_TUT_STATE("atlas.spark_ready", spark && built && particles(s));
    RSR_TUT_STATE("atlas.output_in_workspace", inside);
    RSR_TUT_STATE("atlas.export_ready", built && inside);
    RSR_TUT_STATE("atlas.exported", own && idle && s.lastJob == 3);
    RSR_TUT_STATE("atlas.playing", own && s.playing);
    RSR_TUT_STATE("atlas.canvas_zoomed", s.zoom != 1);
    RSR_TUT_STATE("atlas.canvas_panned", s.pan.x != 0 || s.pan.y != 0);
    RSR_TUT_STATE("atlas.canvas_fitted", s.zoom == 1 && s.pan.x == 0 && s.pan.y == 0);
    RSR_TUT_STATE("atlas.search_active", s.filter[0] != 0);
    RSR_TUT_STATE("atlas.search_empty", s.filter[0] == 0);
    RSR_TUT_STATE("atlas.filters_open", s.filters);
    RSR_TUT_STATE("atlas.tag_filter_on", s.tagMask != 0);
    RSR_TUT_STATE("atlas.tag_filter_off", s.tagMask == 0);
    RSR_TUT_STATE("atlas.folder_list_open", s.folders);
    RSR_TUT_STATE("atlas.tag_list_open", s.tags);
    RSR_TUT_STATE("atlas.flipbook_shown", s.previewMode == 0);
    RSR_TUT_STATE("atlas.inspector_shown", s.previewMode == 1);
    RSR_TUT_STATE("atlas.sheet_tab_open", s.propTab == 1 && s.panel == Panel::None);
    RSR_TUT_STATE("atlas.export_tab_open", s.propTab == 2 && s.panel == Panel::None);
    RSR_TUT_STATE("atlas.panel_closed", s.panel == Panel::None);
    RSR_TUT_STATE("atlas.images_open", s.panel == Panel::Images);
    RSR_TUT_STATE("atlas.pack_open", s.panel == Panel::Pack);
    RSR_TUT_STATE("atlas.view_open", s.panel == Panel::View);
    RSR_TUT_STATE("atlas.sheets_open", s.panel == Panel::Sheets);
    RSR_TUT_STATE("atlas.purpose_open", s.panel == Panel::Purpose);
    RSR_TUT_STATE("atlas.size_open", s.panel == Panel::Size);
    RSR_TUT_STATE("atlas.log_open", s.panel == Panel::Log);
    RSR_TUT_STATE("atlas.rename_open", s.panel == Panel::Rename);
    RSR_TUT_STATE("atlas.group_open", s.panel == Panel::Group);
    RSR_TUT_STATE("atlas.confirm_open", s.panel == Panel::Clear);
    RSR_TUT_STATE("atlas.maximized", maximized);
    RSR_TUT_STATE("atlas.panes_visible", !maximized);
}
void draw(ID3D11Device *device)
{
    auto &s = ui();
    if (!s.captureLoaded)
    {
        s.captureLoaded = true;
        if (captureRequested || rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0))
        {
            wchar_t input[32768]{};
            // RUT_CAPTURE_OPEN=<file|folder>[;...] goes through add(), the Add images / Add folder / drop route.
            const auto open = rsr::env_setting_text("RUT_CAPTURE_OPEN");
            if (!open.empty())
            {
                std::vector<fs::path> paths;
                for (std::size_t at = 0; at <= open.size();)
                {
                    auto end = open.find(';', at);
                    if (end == std::string::npos)
                        end = open.size();
                    if (end > at)
                        paths.push_back(path_utf8(open.substr(at, end - at)));
                    at = end + 1;
                }
                add(std::move(paths));
                // RUT_CAPTURE_SELECT=<text>: the first frame whose name contains it, picked as a click would.
                const auto want = lower(rsr::env_setting_text("RUT_CAPTURE_SELECT"));
                for (int i = 0; !want.empty() && i < int(s.names.size()); ++i)
                    if (lower(s.names[i]).find(want) != std::string::npos)
                    {
                        pick_item(s, i, false, false);
                        break;
                    }
                if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_ATLAS_PARTICLES", nullptr, 0))
                    s.options.mode = AtlasMode::particles;
                s.previewMode = captureVariant == 2 ? 1 : 0;
                build();
            }
            else if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_ATLAS_INPUT", input, 32768))
            {
                std::vector<fs::path> files;
                std::error_code ec;
                for (fs::directory_iterator it(fs::path(input), ec), end; !ec && it != end; it.increment(ec))
                    if (it->is_regular_file(ec) && supported(it->path()))
                        files.push_back(it->path());
                add(std::move(files));
                if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_ATLAS_PARTICLES", nullptr, 0))
                    s.options.mode = AtlasMode::particles;
                s.previewMode = captureVariant == 2 ? 1 : 0;
                build();
            }
            else if (captureVariant && device)
                prepare_demo(captureVariant, device);
        }
    }
    collect(device);
    save_for_closing();
    register_palette();
    rsr::ui::palette::set_context("atlas");
    ensure_sheets(s);
    sync_meta(s);
    if (s.layoutDirty)
        rebuild_groups(s);
    advance(s);
    const auto &m = kit::met();
    auto &io = ImGui::GetIO();
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput;
    static bool maximized = false;
    tutorial_finish(s, maximized);
    tutorial_requests(s, maximized);
    if (tutorial().active)
        s.details = true; // the tutorials explain the full workspace
    tutorial_states(s, maximized);
    if (s.layoutDirty)
        rebuild_groups(s);
    if (focused && s.details && rsr::keys::pressed("atlas.maximize"))
        maximized = !maximized;
    if (focused && s.result && rsr::keys::pressed("atlas.play_pause"))
    {
        s.previewMode = 0;
        s.playing = !s.playing;
        s.clock = 0;
    }
    if (focused && ImGui::IsKeyPressed(ImGuiKey_F2, false) && s.selected >= 0)
        s.openRename = true;
    if (focused && ImGui::IsKeyPressed(ImGuiKey_Delete, false) && s.selected >= 0)
        remove_picked(s);
    ImGui::PushID("atlas-page");
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {m.space_s, 6 * m.scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, 6 * m.scale});
    const ImVec2 origin = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const float hintH = shellFooter ? 0.f : std::round(24 * m.scale), bodyH = std::max(120.f, avail.y - hintH);
    if (!s.details)
    {
        draw_simple(s, origin, {avail.x, bodyH});
        if (hintH > 0)
        {
            ImGui::SetCursorScreenPos({origin.x, origin.y + bodyH});
            simple_hint_row(s, hintH);
        }
        shellFooter = false;
        ImGui::PopStyleVar(2);
        if (!ImGui::GetDragDropPayload() && kit::drag_active())
            kit::drop_overlay("Drop images or folders to add them");
        ImGui::PopID();
        return;
    }
    const kit::PaneSpec framesPane{maximized ? nullptr : "atlas.frames",
                                   std::clamp(avail.x * .182f, 220 * m.scale, 340 * m.scale), kit::pane_list_least()};
    const kit::PaneSpec propsPane{maximized ? nullptr : "atlas.props",
                                  std::clamp(avail.x * .205f, 310 * m.scale, 382 * m.scale), kit::pane_props_least()};
    const float centreLeast = kit::pane_form_least();
    const bool fullHeader = kit::pane_fit(avail, framesPane, propsPane, centreLeast).rest < 620 * m.scale;
    const float sideTop = fullHeader ? header_height(avail.x) : 0;
    const auto panes = kit::pane_sides({origin.x, origin.y + sideTop}, {avail.x, std::max(1.f, bodyH - sideTop)},
                                       framesPane, propsPane, centreLeast);
    const float leftW = panes.first, rightW = panes.second, centreW = panes.rest;
    const float headerW = fullHeader ? avail.x : centreW;
    const float headerH = header_height(headerW);
    ImGui::SetCursorScreenPos({origin.x + (fullHeader ? 0 : leftW), origin.y});
    ImGui::BeginChild("atlas-toolbar", {headerW, headerH}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    header(s);
    ImGui::EndChild();
    RSR_TUT_TARGET("atlas.toolbar");
    const float sideY = origin.y + (fullHeader ? headerH : 0), sideH = std::max(1.f, bodyH - (sideY - origin.y));
    ImGui::SetCursorScreenPos({origin.x, sideY});
    if (!maximized)
    {
        frames_panel(s, {leftW, sideH});
        RSR_TUT_TARGET_RECT("atlas.frames", (ImVec2{origin.x, sideY}), (ImVec2{origin.x + leftW, sideY + sideH}));
    }
    const float workH = std::max(1.f, bodyH - headerH);
    const ImVec2 work{origin.x + leftW, origin.y + headerH};
    ImGui::SetCursorScreenPos(work);
    const bool stacked = centreW < 800 * m.scale;
    float canvasW = centreW, canvasH = workH;
    if (!maximized && stacked)
        canvasH = kit::pane_sides(work, {centreW, workH}, {"atlas.canvas.height", workH * .45f, 4 * m.row_h}, {},
                                  4 * m.row_h, 0, true)
                      .first;
    else if (!maximized)
        canvasW = kit::pane_sides(work, {centreW, workH},
                                  {"atlas.canvas.width", centreW * (s.previewMode == 1 ? .5f : .535f), 2 * m.label_w},
                                  {}, 2 * m.label_w)
                      .first;
    if (s.sources.empty() && !busy())
    {
        const auto &t = kit::tok();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
        ImGui::BeginChild("atlas-empty", {canvasW, canvasH}, 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor();
        static const char *const buttons[] = {"Add images", "Add folder"};
        const int r = kit::empty_state(
            "atlas-empty-state", kit::Icon::Atlas, "Put images on 1 sheet",
            "UI images for menus and icons, or the frames of a flipbook for particles. "
            "Your image files stay as they are.",
            buttons, 2, "Drop images or folders here");
        if (r == 0)
            add_images_dialog();
        else if (r == 1)
            add_folder_dialog();
        ImGui::EndChild();
        RSR_TUT_TARGET("atlas.empty");
    }
    else
    {
        canvas_panel(s, {canvasW, canvasH});
        RSR_TUT_TARGET_RECT("atlas.canvas", work, (ImVec2{work.x + canvasW, work.y + canvasH}));
    }
    if (!maximized)
    {
        ImGui::SetCursorScreenPos(stacked ? ImVec2{work.x, work.y + canvasH} : ImVec2{work.x + canvasW, work.y});
        preview_panel(s, stacked ? ImVec2{centreW, workH - canvasH} : ImVec2{centreW - canvasW, workH});
        RSR_TUT_TARGET("atlas.preview");
    }
    if (!maximized)
    {
        ImGui::SetCursorScreenPos({work.x + centreW, sideY});
        {
            static const kit::PropTab tabs[] = {
                {kit::Icon::Image, "Frame"}, {kit::Icon::Grid, "Sheet"}, {kit::Icon::Upload, "Save"}};
            const int previous = s.propTab;
            kit::properties_column_begin("atlas-props", tabs, 3, &s.propTab, {rightW, sideH});
            if (previous != s.propTab)
                s.panel = Panel::None;
            inline_panel(s);
            if (s.propTab == 0)
                frame_tab(s);
            else if (s.propTab == 1)
                sheet_tab(s);
            else
                export_tab(s);
            kit::properties_column_end();
            RSR_TUT_TARGET_RECT("atlas.properties", (ImVec2{work.x + centreW, sideY}),
                                (ImVec2{work.x + centreW + rightW, sideY + sideH}));
            RSR_TUT_TARGET_RECT("atlas.tabs", (ImVec2{work.x + centreW, sideY}),
                                (ImVec2{work.x + centreW + m.tab_strip_w, sideY + sideH}));
        }
    }
    auto *d = ImGui::GetWindowDrawList();
    const float bottom = origin.y + bodyH;
    for (float x : {work.x, work.x + centreW})
        d->AddLine({x, sideY}, {x, bottom}, kit::tok().line);
    if (!maximized)
    {
        if (stacked)
            d->AddLine({work.x, work.y + canvasH}, {work.x + centreW, work.y + canvasH}, kit::tok().line);
        else
            d->AddLine({work.x + canvasW, work.y}, {work.x + canvasW, bottom}, kit::tok().line);
    }
    if (hintH > 0)
    {
        ImGui::SetCursorScreenPos({origin.x, bottom});
        hint_row(s, hintH);
    }
    shellFooter = false;
    ImGui::PopStyleVar(2);
    if (!ImGui::GetDragDropPayload() && kit::drag_active())
        kit::drop_overlay("Drop images or folders to add frames");
    ImGui::PopID();
}

/* ---------------------------------------------------------------- headless page
   ui-kit-self-test, RSR_UI_KIT_PAGE=atlas. Variant 0: empty sheet. 1: particle flipbook with folders, tags and a
   selection. 2: the same with the Texture inspector. 3: UI image sheet. Frames are synthetic (muzzle flash rings)
   so no files or GPU are needed. */
AtlasImage test_frame(const char *name, unsigned size, float outer, float inner, std::uint32_t ring, std::uint32_t core)
{
    AtlasImage image;
    image.name = name;
    image.source = fs::path(L"C:/atlas_test") / (std::string(name) + ".png");
    image.width = image.height = size;
    image.rgba.resize(size_t(size) * size * 4);
    const float c = (size - 1) * .5f;
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x)
        {
            const float d = std::hypot(x - c, y - c) / c;
            std::uint32_t col = 0xff0c0f14u;
            if (d < inner)
            {
                const float glow = std::clamp(d / inner, 0.f, 1.f);
                col = 0xff000000u;
                for (int shift : {0, 8, 16})
                {
                    const float value = float((core >> shift) & 255);
                    col |= unsigned(value * (1.f - .22f * glow)) << shift;
                }
            }
            else if (d < outer)
            {
                const float k = (outer - d) / std::max(.001f, outer - inner);
                col = 0xff000000u;
                for (int shift : {0, 8, 16})
                {
                    const float value = float((ring >> shift) & 255);
                    col |= unsigned(value * (.85f + .3f * k)) << shift;
                }
            }
            auto *p = &image.rgba[(size_t(y) * size + x) * 4];
            p[0] = col & 0xff;
            p[1] = (col >> 8) & 0xff;
            p[2] = (col >> 16) & 0xff;
            p[3] = 0xff;
        }
    return image;
}
void prepare_demo(int variant, ID3D11Device *device)
{
    auto &s = ui();
    s = Ui{};
    s.captureLoaded = true;
    static ImTextureData texture;
    if (variant > 0)
    {
        std::vector<AtlasImage> images;
        char name[32];
        for (int set = 0; set < 2; ++set)
            for (int i = 0; i < 8; ++i)
            {
                std::snprintf(name, sizeof name, "flash_%c_%02d", set ? 'b' : 'a', i);
                const float o = .14f + i * .092f, in = o * .55f;
                images.push_back(test_frame(name, device ? 112 : 64, std::min(.96f, o), in,
                                            set ? 0xff3a8ad6u : 0xff2a78d0u, 0xffd8f4fdu));
            }
        if (variant == 3)
            for (int i = 0; i < 4; ++i)
            {
                std::snprintf(name, sizeof name, "core_glow_%c", 'a' + i);
                images.push_back(test_frame(name, 96, .8f, .3f + .1f * i, 0xff4fa2e8u, 0xffffffffu));
            }
        s.options.mode = variant == 3 ? AtlasMode::ui : AtlasMode::particles;
        s.options.padding = 4;
        s.options.extrusion = 2;
        s.options.duration = 16.f / 24.f;
        s.name = "muzzle_sheet";
        for (auto &image : images)
        {
            s.sources.push_back(image.source);
            s.names.push_back(image.name);
        }
        s.result = create_atlas(images, s.options);
        s.cache = s.result->images;
        s.dirty = false;
        s.status = "Ready";
        if (device)
            s.texture = upload_dds(device, atlas_dds(s.result->width, s.result->height, s.result->rgba, false));
        else
        {
            texture.DestroyPixels();
            texture.Create(ImTextureFormat_RGBA32, int(s.result->width), int(s.result->height));
            std::memcpy(texture.Pixels, s.result->rgba.data(),
                        std::min(s.result->rgba.size(), size_t(texture.GetSizeInBytes())));
            texture.SetTexID((ImTextureID)2);
            texture.SetStatus(ImTextureStatus_OK);
            s.testTex = &texture;
        }
        sync_meta(s);
        for (int i = 0; i < int(s.sources.size()); ++i)
            s.meta[i].thumb = kit::thumb_key(path_text(s.sources[i], false), 1);
        if (variant == 3)
        {
            for (int i = 16; i < 20; ++i)
                s.meta[i].folder = "core";
        }
        s.meta[5].tag = 3;
        s.meta[6].tag = 3;
        s.meta[13].tag = 2;
        rebuild_groups(s);
        pick_item(s, 2, false, false);
        pick_item(s, 4, false, true);
        pick_item(s, 5, true, false);
        s.frame = 5;
        s.initialInspectorZoom = variant == 2 ? 8.f : 0.f;
        s.previewMode = variant == 2 ? 1 : 0;
        s.propTab = variant == 4 ? 2 : 0;
        if (variant == 4)
            s.testJob = .62f;
        else
        {
            s.lastJob = 1;
            s.lastJobText = "Packed " + std::to_string(s.result->rects.size()) + " frames";
        }
        ensure_sheets(s);
        s.sheets.resize(2);
        s.sheets[1].name = "impact_sparks";
    }
}
void test_page(int variant, int frame)
{
    if (frame == 0)
        prepare_demo(variant, nullptr);
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    draw(nullptr);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (frame == 0)
    {
        total = worst = 0;
    }
    else if (frame >= 4)
    {
        total += ms;
        worst = std::max(worst, ms);
    }
    if (frame == 11)
        std::fprintf(stderr, "atlas page variant %d: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", variant,
                     total / 8, worst);
}
const bool testPageRegistered = (kit::register_test_page("atlas", &test_page), true);
}
