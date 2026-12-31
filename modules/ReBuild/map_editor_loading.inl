
BackgroundLoading background_loading(const State &s)
{
    using rb_jobs::mix;
    BackgroundLoading out;
    auto compact = [](std::size_t n) {
        char b[32];
        if (n >= 10000)
            std::snprintf(b, sizeof b, "%zuk", n / 1000);
        else
            std::snprintf(b, sizeof b, "%zu", n);
        return std::string(b);
    };
    // Every unfinished stage, in pipeline order. The first one is the text on screen; the rest keep the load open and
    // feed the stall watch. progress: known done / total of the stage. left: items still to do (total unknown).
    auto add = [&](const char *name, std::string text, std::uint64_t signature, float progress = -1,
                   std::size_t left = 0) {
        out.stages.push_back({name, std::move(text), signature, progress, left});
    };
    auto ratio = [](std::size_t done, std::size_t total) {
        return total ? float(double(done) / double(total)) : -1.f;
    };
    auto counted = [&](const char *name, const char *text, std::size_t left, std::uint64_t signature) {
        add(name, std::string(text) + ", " + compact(left) + " left", mix(signature, left), -1, left);
    };
    const auto geometry_revision = map_assets_geometry_revision();
    if (s.vpk_job.valid() || !s.pending_vpk.empty())
        add("Map file", "Extracting the map from its VPK", s.vpk_job_request);
    const auto &host = map_editor_host_load;
    if (host.loading)
        add("Packages",
            host.total ? "Loading packages " + std::to_string(host.done) + " / " + std::to_string(host.total)
                       : std::string("Loading packages"),
            mix(host.done, std::uint64_t(double(host.fraction) * 10000.)), host.total ? host.fraction : -1.f);
    else if (universal_map_packages_pending())
        add("Packages", "Loading packages", 0); // queued, or running without host numbers
    const auto assets = map_assets_progress();
    if (assets.indexing)
        add("Asset index", "Indexing assets", map_assets_catalog_revision());
    if (const auto wanted = preset_pool::missing_models_waiting())
    {
        std::size_t done = 0, total = 0;
        const bool scanning = preset_pool::library_indexing(done, total);
        add("Missing models",
            "Finding packages for " + compact(wanted) + (wanted == 1 ? " model" : " models") +
                (scanning && total ? ", " + std::to_string(done) + " / " + std::to_string(total) + " searched" : ""),
            mix(mix(wanted, done), total), scanning ? ratio(done, total) : -1.f);
    }
    if (const auto wanted = preset_pool::missing_effects_waiting())
        add("Missing effects",
            "Finding packages for " + compact(wanted) + (wanted == 1 ? " effect" : " effects"), wanted, -1.f);
    if (std::size_t done = 0, total = 0; reference_map_progress(s.editor, done, total))
        add("Map items", "Placing map items " + std::to_string(done) + " / " + std::to_string(total), mix(done, total),
            ratio(done, total));
    if (empty_map_pending(s.editor))
        add("Map items", "Reading the skybox", s.editor.load_generation(), -1.f);
    if (s.build_job || s.rebuild || s.asset_marker_rebuild)
    {
        out.edit = out.stages.empty();
        add("Viewport build", s.geometry_generation == 0 ? "Building viewport" : "Rebuilding geometry",
            mix(s.geometry_generation, s.rendered_revision));
    }
    // model_pending also keeps instances whose model never arrives ("loading/unavailable"): they count only while
    // model decode or appends are still running, so a settled map shows no indicator.
    if (assets.models || s.asset_append_more || s.asset_preview_revision != geometry_revision)
    {
        const std::size_t placed = s.geometry_owner ? s.geometry().props.size() : 0,
                          waiting = s.geometry_owner ? std::size_t(s.geometry().model_pending) : 0;
        const auto signature = mix(mix(s.asset_preview_revision, geometry_revision), placed);
        if (waiting)
            add("Props", "Placing props " + compact(placed) + " of " + compact(placed + waiting), signature,
                ratio(placed, placed + waiting));
        else if (s.asset_append_more || s.asset_preview_revision != geometry_revision)
        {
            out.edit |= out.stages.empty();
            add("Props", "Placing props", signature);
        }
    }
    if (assets.models)
        counted("Models", "Loading models", assets.models, geometry_revision);
    if (assets.materials)
        counted("Materials", "Loading materials", assets.materials, geometry_revision);
    if (assets.particles)
        counted("Particles", "Loading particles", assets.particles, geometry_revision);
    if (const auto pending = map_assets_pending(); pending && !assets.models && !assets.materials && !assets.particles)
        counted("Assets", "Loading assets", pending, geometry_revision);
    if (const auto variants = map::animated::pending())
        counted("Animated props", "Preparing animated props", variants, 0);
    if (s.auto_sky_job.valid() && s.effects.projected_sky && !s.wire && !s.sky_preview_active)
        add("Skybox geometry", "Loading skybox geometry", s.auto_sky_job_serial);
    // Every resolved material's native VS/GS variants (world, terrain layers, props, sky) are compiled and created on
    // the worker pool before the loading screen dismisses.
    const bool shaders = (s.canvas && s.canvas->shaders_pending()) || (s.sky_canvas && s.sky_canvas->shaders_pending());
    if (shaders)
        add("Shaders", "Preparing shaders", s.geometry_generation);
    if (s.canvas && s.canvas->native_pending() && !shaders)
    {
        // Residency work on a scene that is already drawn; it recurs whenever the camera moves.
        out.streaming = out.stages.empty();
        add("GPU uploads", "Uploading to the GPU", s.geometry_generation);
    }
    if (s.sky_canvas && s.sky_canvas->props_pending())
    {
        out.streaming = false;
        add("Skybox models", "Loading skybox models", s.geometry_generation);
    }
    if (::rsr::tex_stream::enabled())
    {
        const auto ts = ::rsr::tex_stream::stats();
        const auto left = std::size_t(ts.pending) + ts.in_flight;
        // While a map loads, requests the streamer has not queued yet also hold it open.
        if (left || (loading_screen.armed && !::rsr::tex_stream::settled()))
        {
            out.streaming |= out.stages.empty();
            add("Textures", "Streaming textures" + (left ? ", " + compact(left) + " left" : std::string()),
                mix(mix(ts.resident_bytes, ts.pending), ts.in_flight), -1, left);
        }
    }
    if (!out.stages.empty())
    {
        out.active = true;
        out.text = out.stages.front().text;
        out.progress = out.stages.front().progress;
    }
    return out;
}
// Package folders where a map's own files can be: the open game's, those above the map's source file (a mod or another
// install) and those of the mounted packages.
std::vector<std::filesystem::path> loading_folders(const std::filesystem::path &source,
                                                   const std::vector<std::filesystem::path> &providers)
{
    std::vector<std::filesystem::path> out;
    auto add = [&](const std::filesystem::path &folder) {
        auto p = folder.lexically_normal();
        std::error_code ec;
        if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end() && std::filesystem::is_directory(p, ec))
            out.push_back(std::move(p));
    };
    auto above = [&](std::filesystem::path dir) {
        for (; !dir.empty(); dir = dir.parent_path())
        {
            for (const auto &folder : game_install_layout().rpak_directories)
                add(dir / path_utf8(folder));
            if (dir == dir.parent_path())
                break;
        }
    };
    above(source.parent_path());
    for (const auto &p : providers)
        add(p.parent_path());
    if (const auto root = environment_game_folder(); !root.empty())
        for (const auto &folder : game_install_layout().rpak_directories)
            add(root / path_utf8(folder));
    return out;
}
// The package called name in a folder and its patches (name.rpak, name(01).rpak, ...), newest first.
std::vector<std::filesystem::path> package_patches(const std::filesystem::path &folder, const std::string &name)
{
    std::vector<std::pair<int, std::filesystem::path>> found;
    const auto wanted = rsr::lower(name);
    const auto &extensions = game_install_layout().rpak_extensions;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto extension = rsr::lower(path_text(it->path().extension(), false));
        if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end())
            continue;
        const auto stem = rsr::lower(path_text(it->path().stem(), false));
        if (!stem.starts_with(wanted))
            continue;
        const std::string_view rest = std::string_view(stem).substr(wanted.size());
        int patch = 0;
        if (!rest.empty())
        {
            if (rest.size() < 3 || rest.front() != '(' || rest.back() != ')')
                continue;
            const auto digits = rest.substr(1, rest.size() - 2);
            const auto [at, error] = std::from_chars(digits.data(), digits.data() + digits.size(), patch);
            if (error != std::errc{} || at != digits.data() + digits.size())
                continue;
        }
        found.emplace_back(patch, it->path());
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::vector<std::filesystem::path> out;
    for (auto &[_, path] : found)
        out.push_back(std::move(path));
    return out;
}
// A map of the game itself: its package is in a folder that also holds the packages every map of that game loads.
bool is_game_map(const std::vector<std::filesystem::path> &folders, const std::string &map_name)
{
    return !map_name.empty() && std::any_of(folders.begin(), folders.end(), [&](const auto &folder) {
        const auto &shared = game_install_layout().shared_rpaks;
        return !package_patches(folder, map_name).empty() &&
               std::any_of(shared.begin(), shared.end(),
                           [&](const auto &name) { return !package_patches(folder, name).empty(); });
    });
}
std::vector<std::filesystem::path> find_loadscreens(const std::vector<std::filesystem::path> &folders,
                                                    const std::string &map_name)
{
    std::vector<std::filesystem::path> out;
    if (!map_name.empty())
        for (const auto &folder : folders)
            for (auto &path : package_patches(folder, map_name + "_loadscreen"))
                out.push_back(std::move(path));
    return out;
}
Bytes decode_loadscreen(const std::vector<std::filesystem::path> &candidates)
{
    for (const auto &path : candidates)
    {
        try
        {
            const auto package = open_rpak(path);
            Bytes best;
            std::uint64_t best_area = 0;
            for (const auto &asset : package.assets)
            {
                if (asset.type != "txtr")
                    continue;
                try
                {
                    auto files = export_rpak(package, asset, false);
                    if (files.files.empty())
                        continue;
                    auto &bytes = files.files.front().bytes;
                    if (bytes.size() < 148)
                        continue;
                    const std::uint64_t area = std::uint64_t(View{bytes}.u32(12)) * View{bytes}.u32(16);
                    if (area > best_area)
                    {
                        best_area = area;
                        best = std::move(bytes);
                    }
                }
                catch (const std::exception &)
                {
                }
            }
            if (!best.empty())
            {
                rsr::load_trace("editor: loading screen image " + path_text(path.filename(), false));
                return best;
            }
        }
        catch (const std::exception &e)
        {
            rsr::load_trace(std::string("editor: loading screen pak failed: ") + e.what());
        }
    }
    return {};
}
bool decode_spinner_vtf(const Bytes &vtf, LoadingIconJob &job)
{
    const View v{vtf};
    if (vtf.size() < 80 || v.u32(0) != 0x00465456u || v.u32(4) != 7)
        return false;
    const unsigned minor = v.u32(8), header = v.u32(12), width = v.u16(16), height = v.u16(18), flags = v.u32(20),
                   frames = std::max(1u, unsigned(v.u16(24))), mips = vtf[56],
                   depth = std::max(1u, unsigned(v.u16(63)));
    const int format = int(v.u32(52));
    if (format != 0 && format != 12)
        return false; /* RGBA8888 or BGRA8888 */
    if (!width || !height || width > 4096 || height > 4096 || !mips || depth != 1 || (flags & 0x4000u) ||
        std::size_t(height) * frames > 16384)
        return false;
    std::size_t offset = 0;
    if (minor >= 3)
    {
        const unsigned count = v.u32(68);
        for (unsigned i = 0; i < count && 88 + std::size_t(i) * 8 <= vtf.size(); ++i)
            if ((v.u32(80 + i * 8) & 0xffffffu) == 0x30u)
                offset = v.u32(84 + i * 8);
    }
    else
    {
        const unsigned lw = vtf[61], lh = vtf[62];
        offset = header + (int(v.u32(57)) == 13 && lw && lh ? std::size_t((lw + 3) / 4) * ((lh + 3) / 4) * 8 : 0);
    }
    if (!offset)
        return false;
    /* Mips are stored smallest first; skip every smaller mip to reach mip 0. */
    for (unsigned m = 1; m < mips; ++m)
        offset += std::size_t(std::max(1u, width >> m)) * std::max(1u, height >> m) * 4 * frames;
    const std::size_t frame_bytes = std::size_t(width) * height * 4;
    if (offset + frame_bytes * frames > vtf.size())
        return false;
    Bytes dds(148, 0);
    auto put = [&](std::size_t at, std::uint32_t value) {
        for (unsigned b = 0; b < 4; ++b)
            dds[at + b] = std::uint8_t(value >> (b * 8));
    };
    put(0, 0x20534444u);
    put(4, 124);
    put(8, 0x100Fu);
    put(12, height * frames);
    put(16, width);
    put(20, width * 4);
    put(28, 1);
    put(76, 32);
    put(80, 4);
    put(84, 0x30315844u);
    put(108, 0x1000u);
    put(128, 28);
    put(132, 3);
    put(140, 1); /* R8G8B8A8_UNORM: ImGui composites display-encoded colors. */
    dds.reserve(148 + frame_bytes * frames);
    dds.insert(dds.end(), vtf.begin() + std::ptrdiff_t(offset),
               vtf.begin() + std::ptrdiff_t(offset + frame_bytes * frames));
    if (format == 12)
        for (std::size_t i = 148; i + 3 < dds.size(); i += 4)
            std::swap(dds[i], dds[i + 2]);
    job.dds = std::move(dds);
    job.frames = frames;
    job.width = width;
    job.height = height;
    return true;
}
void find_loading_icon(const std::vector<std::filesystem::path> &folders, LoadingIconJob &job,
                       const std::atomic<bool> &cancel)
{
    /* Frontend VPKs (install layout) sit in a folder above the packages: search every folder above each one. */
    const auto &layout = game_install_layout();
    std::vector<std::filesystem::path> candidates;
    for (auto dir : folders)
        while (!dir.empty())
        {
            for (const auto &vpk : layout.frontend_vpks)
            {
                auto c = dir / path_utf8(vpk);
                if (std::find(candidates.begin(), candidates.end(), c) == candidates.end())
                    candidates.push_back(std::move(c));
            }
            const auto parent = dir.parent_path();
            if (parent == dir)
                break;
            dir = parent;
        }
    for (const auto &path : candidates)
    {
        if (cancel.load())
            return;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
            continue;
        try
        {
            const auto package = open_vpk(path);
            for (const auto &asset : package.assets)
            {
                std::string name = asset.name;
                for (auto &c : name)
                    c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
                if (std::none_of(layout.loading_spinners.begin(), layout.loading_spinners.end(),
                                 [&](const std::string &spinner) { return rsr::lower(spinner) == name; }))
                    continue;
                auto files = export_vpk(package, asset, false);
                if (!files.files.empty() && decode_spinner_vtf(files.files.front().bytes, job))
                {
                    rsr::load_trace("editor: loading icon " + std::to_string(job.frames) + " frames from " +
                                    path_text(path.filename(), false));
                    return;
                }
            }
        }
        catch (const std::exception &e)
        {
            rsr::load_trace(std::string("editor: loading icon vpk failed: ") + e.what());
        }
    }
}
void arm_loading_screen(const State &s, std::string title, std::filesystem::path source)
{
    loading_worker.stop();
    ui_create_trace_seen_load = true;
    // The same map continuing to its next step (extraction, then opening) keeps its image, spinner and clock.
    LoadingScreen next;
    if (loading_screen.armed && loading_screen.title == title)
    {
        next.started = loading_screen.started;
        next.own = loading_screen.own;
        next.looked_up = loading_screen.looked_up;
        next.image = std::move(loading_screen.image);
        next.spinner = std::move(loading_screen.spinner);
        next.spinner_frames = loading_screen.spinner_frames;
        next.spinner_width = loading_screen.spinner_width;
        next.spinner_height = loading_screen.spinner_height;
    }
    loading_screen = std::move(next);
    loading_screen.armed = true;
    loading_screen.title = std::move(title);
    loading_screen.source = std::move(source);
    loading_screen_generation = s.editor.load_generation();
}
// Packages opened for placed assets close as soon as nothing has been loading for the frames a view needs to settle.
void close_unused_sources(const State &s)
{
    static int quiet = 0;
    if (!map_assets_sources_open() || background_loading(s).active)
        quiet = 0;
    else if (++quiet > map_editor_settle_frames())
        map_assets_close_sources();
}
void draw_loading_screen(const State &s, ID3D11Device *device)
{
    close_unused_sources(s);
    // Every document load shows the screen, whatever opened it (startup or new map, project, compiled map, retail map,
    // recovery copy, drop, recent map): the editor's load generation changes with each one.
    if (loading_screen_generation != s.editor.load_generation())
    {
        const auto &source = s.path.empty() ? s.import_source : s.path;
        arm_loading_screen(s, source.empty() ? "Untitled map" : path_text(source.stem(), false), source);
    }
    auto &ls = loading_screen;
    if (!ls.armed)
        return;
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (ls.started < 0)
        ls.started = now;
    // The map's own loading screen decides the look: its image with the game's loading spinner, or RUT's progress ring
    // when it has none. Looked up as soon as the map opens, and again when more packages mount while it is missing.
    if (const auto packages = map_assets_packages();
        !ls.job && !ls.icon_job && !ls.image.GetSRV() && (!ls.searched || packages != ls.requested))
    {
        ls.searched = true;
        ls.requested = packages;
        std::vector<std::filesystem::path> paths;
        if (packages)
            for (const auto &p : *packages)
                paths.push_back(p.path);
        auto job = std::make_shared<LoadingScreenImage>();
        ls.job = job;
        std::shared_ptr<LoadingIconJob> icon;
        if (!ls.spinner.GetSRV())
            ls.icon_job = icon = std::make_shared<LoadingIconJob>();
        loading_worker.stop();
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        loading_worker.cancel = cancel;
        loading_worker.thread = std::thread([job, icon, cancel, paths = std::move(paths), name = ls.title,
                                             source = ls.source] {
            // Shared job state: both results always complete, whatever the decoders throw.
            rb_jobs::JobState state;
            rb_jobs::run(state, "loading screen of " + name, [&](rb_jobs::JobState &) {
                const auto folders = loading_folders(source, paths);
                const auto screens = find_loadscreens(folders, name);
                job->own = !screens.empty() || is_game_map(folders, name);
                if (job->own && icon)
                    find_loading_icon(folders, *icon, *cancel);
                if (icon)
                    icon->done = true;
                if (!cancel->load())
                    job->dds = decode_loadscreen(screens);
            });
            if (state.get() == rb_jobs::Phase::Failed)
                rsr::load_trace("editor: loading screen assets failed: " + state.error());
            if (icon)
                icon->done = true;
            job->done = true;
        });
    }
    if (ls.job && ls.job->done.load())
    {
        ls.own |= ls.job->own;
        ls.looked_up = true;
        auto &dds = ls.job->dds;
        // ImGui composites display-encoded colors into a UNORM target: keep the encoded texels (no second sRGB decode).
        if (dds.size() >= 148 && device && View{dds}.u32(84) == 0x30315844u)
        {
            unsigned format = View{dds}.u32(128);
            switch (format)
            {
            case 29:
                format = 28;
                break;
            case 72:
                format = 71;
                break;
            case 75:
                format = 74;
                break;
            case 78:
                format = 77;
                break;
            case 91:
                format = 87;
                break;
            case 99:
                format = 98;
                break;
            default:
                break;
            }
            for (unsigned b = 0; b < 4; ++b)
                dds[128 + b] = std::uint8_t(format >> (b * 8));
            try
            {
                ls.image = upload_dds(device, dds, false, false, 2048);
                rsr::load_trace("editor: loading screen image " + std::to_string(ls.image.width) + "x" +
                                std::to_string(ls.image.height));
            }
            catch (const std::exception &e)
            {
                rsr::load_trace(std::string("editor: loading screen upload failed: ") + e.what());
            }
        }
        ls.job.reset();
    }
    if (ls.icon_job && ls.icon_job->done.load() && device)
    {
        const auto &job = *ls.icon_job;
        if (!job.dds.empty())
            try
            {
                ls.spinner = upload_dds(device, job.dds);
                ls.spinner_frames = job.frames;
                ls.spinner_width = job.width;
                ls.spinner_height = job.height;
            }
            catch (const std::exception &e)
            {
                rsr::load_trace(std::string("editor: loading icon upload failed: ") + e.what());
            }
        ls.icon_job.reset();
    }
    const auto assets = map_assets_progress();
    const auto bg = background_loading(s);
    // Stall watch: every pending stage reports a progress signature each frame; a stage that stops changing while the
    // process goes quiet is named on screen and the user can continue (the work keeps running behind the status bar).
    ls.watch.begin(now);
    for (const auto &stage : bg.stages)
        ls.watch.observe(stage.name, stage.signature);
    if (auto stalled = ls.watch.end(); stalled != ls.stalled)
    {
        if (!stalled.empty())
            rsr::load_trace("editor: loading stalled at " + stalled);
        ls.stalled = std::move(stalled);
    }
    // Ready is work state, not time: nothing pending in any stage for as many drawn frames as the view needs to settle.
    ls.quiet_frames = bg.active ? 0 : ls.quiet_frames + 1;
    const bool ready = ls.quiet_frames > map_editor_settle_frames();
    if (bg.active && !ls.dismissed)
        ls.fade_start = -1;
    if (ready && !ls.reported)
    {
        ls.reported = true;
        // Map open complete: memory state for map-switch leak checks (RUT_LOADTIME_LOG).
        rsr::load_trace("editor: map open complete " + ls.title + " after " +
                        std::to_string(int((now - ls.started) * 1000)) + " ms; " + map_assets_memory_report());
        rsr::alloc_trace_report("open-complete");
    }
    if (ready && ls.fade_start < 0)
        ls.fade_start = now;
    constexpr double fade_seconds = .4;
    const float alpha = ls.fade_start < 0 ? 1.f : float(std::clamp(1. - (now - ls.fade_start) / fade_seconds, 0., 1.));
    if (alpha <= 0)
    {
        if (!ready)
            return; // continued past: the menu bar keeps reporting until the rest has loaded
        if (loading_worker.cancel)
            loading_worker.cancel->store(true);
        loading_screen = LoadingScreen{};
        return;
    }
    // Progress of the stage on screen, from its own counts. Work without a known total counts down from the most seen.
    float target = ls.fade_start >= 0 ? 1.f : -1.f;
    if (ls.fade_start < 0 && bg.active)
    {
        const auto &stage = bg.stages.front();
        if (ls.stage != stage.name)
        {
            ls.stage = stage.name;
            ls.stage_most = 0;
            ls.shown = 0;
            rsr::load_trace("editor: loading stage " + ls.stage);
        }
        ls.stage_most = std::max(ls.stage_most, stage.left);
        target = stage.progress >= 0 ? std::clamp(stage.progress, 0.f, 1.f)
                 : ls.stage_most     ? 1.f - float(double(stage.left) / double(ls.stage_most))
                                     : -1.f;
    }
    if (target >= 0)
        ls.shown = std::max(ls.shown, target);
    // Own child window, submitted after the viewport's toolbars and overlays, so none of them draws over the screen.
    const ImVec2 p0 = s.viewport_origin, size = s.viewport_size, p1{p0.x + size.x, p0.y + size.y};
    if (size.x < 1 || size.y < 1)
        return;
    ImGui::SetCursorScreenPos(p0);
    ImGui::BeginChild("map-loading", size, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBackground | (ls.fade_start < 0 ? 0 : ImGuiWindowFlags_NoInputs));
    auto *draw = ImGui::GetWindowDrawList();
    auto fade = [&](int r, int g, int b, float a) {
        return IM_COL32(r, g, b, int(255.f * a * alpha));
    };
    draw->PushClipRect(p0, p1, false);
    if (ls.image.GetSRV() && ls.image.width && ls.image.height)
    {
        const float sa = size.x / std::max(1.f, size.y), ia = float(ls.image.width) / float(ls.image.height);
        ImVec2 uv0{0, 0}, uv1{1, 1};
        if (ia > sa)
        {
            const float w = sa / ia;
            uv0.x = .5f - w * .5f;
            uv1.x = .5f + w * .5f;
        }
        else
        {
            const float h = ia / sa;
            uv0.y = .5f - h * .5f;
            uv1.y = .5f + h * .5f;
        }
        draw->AddImage((ImTextureID)(intptr_t)ls.image.GetSRV(), p0, p1, uv0, uv1, fade(255, 255, 255, 1));
    }
    else
        draw->AddRectFilledMultiColor(p0, p1, fade(24, 28, 34, 1), fade(24, 28, 34, 1), fade(8, 9, 12, 1),
                                      fade(8, 9, 12, 1));
    // Bottom band: title, stage text, progress bar and the load's statistics; the spinner at the right.
    const float line = ImGui::GetTextLineHeight(), band = std::min(size.y * .45f, line * 8.5f), top = p1.y - band;
    draw->AddRectFilledMultiColor({p0.x, top - line * 2}, p1, fade(0, 0, 0, 0), fade(0, 0, 0, 0), fade(0, 0, 0, .82f),
                                  fade(0, 0, 0, .82f));
    const float margin = std::max(16.f, size.x * .035f);
    auto *font = ImGui::GetFont();
    const float title_size = ui::met().type_body;
    ImGui::PushFont(font, title_size);
    ui::text_fit(draw, {p0.x + margin, top}, p1.x - margin, fade(240, 240, 240, 1), ls.title.c_str());
    ImGui::PopFont();
    const bool stalled = ls.fade_start < 0 && !ls.stalled.empty();
    const std::string stage = stalled        ? ls.stalled + " stopped progressing"
                              : bg.active    ? bg.text
                              : ls.fade_start < 0 ? "Warming up the view"
                                                  : "Ready";
    const ImVec2 stage_pos{p0.x + margin, top + title_size + line * .3f};
    ui::text_fit(draw, stage_pos, p1.x - margin, fade(200, 205, 210, 1), stage.c_str());
    if (!stalled && ls.fade_start < 0 && map_editor_host_load.loading && !map_editor_host_load.file.empty())
        ui::text_fit(draw, {stage_pos.x + ImGui::CalcTextSize(stage.c_str()).x + line, stage_pos.y}, p1.x - margin,
                     fade(150, 155, 160, 1),
                     path_text(path_utf8(map_editor_host_load.file).filename(), false).c_str());
    // User cancel of the wait, always available: Esc over the viewport, or the button shown once a stage stalls. The
    // screen fades and the remaining work continues in the background (status bar), so nothing is lost.
    if (ls.fade_start < 0)
    {
        bool cont =
            ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (stalled)
        {
            ImGui::SetCursorScreenPos({stage_pos.x + ImGui::CalcTextSize(stage.c_str()).x + line,
                                       stage_pos.y - ImGui::GetStyle().FramePadding.y});
            cont |= rsr::ui::secondary_button("Continue##loading-stalled");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Use the editor now. Loading keeps going in the background.");
        }
        if (cont)
        {
            rsr::load_trace("editor: loading screen dismissed by user" +
                            (ls.stalled.empty() ? std::string() : " at " + ls.stalled));
            ls.dismissed = true;
            ls.fade_start = now;
        }
    }
    const bool spinner = ls.own && ls.spinner.GetSRV() && ls.spinner_frames && ls.spinner_height;
    const float icon_h = line * 3.4f,
                icon_w = spinner ? icon_h * float(ls.spinner_width) / float(ls.spinner_height) : 0.f;
    const float ring = line * 6.f, bar_y = p1.y - line * 3.9f, bar_x0 = p0.x + margin,
                bar_x1 = p1.x - margin - std::max(ring, icon_w) - line, bar_w = bar_x1 - bar_x0;
    const ImU32 orange = ui::with_alpha(ui::brand_tok().orange, alpha);
    draw->AddRectFilled({bar_x0, bar_y}, {bar_x1, bar_y + 4}, fade(255, 255, 255, .18f));
    if (target >= 0)
    {
        char percent[16];
        std::snprintf(percent, sizeof percent, "%d%%", int(ls.shown * 100.f));
        draw->AddRectFilled({bar_x0, bar_y}, {bar_x0 + bar_w * std::clamp(ls.shown, 0.f, 1.f), bar_y + 4}, orange);
        draw->AddText({bar_x1 - ImGui::CalcTextSize(percent).x, bar_y - line - 2}, fade(240, 240, 240, 1), percent);
    }
    else
    {
        // Unknown total: a quarter-width segment sweeps the track (as the viewport loading card).
        const float seg = bar_w / 4, x = bar_x0 - seg + float(std::fmod(now * .75, 1.)) * (bar_w + seg);
        draw->AddRectFilled({std::max(bar_x0, x), bar_y}, {std::min(bar_x1, x + seg), bar_y + 4}, orange);
    }
    // Statistics: only what the loaders count themselves. Cells have one fixed width so changing numbers do not shift them.
    std::vector<std::pair<const char *, std::string>> stats;
    const auto of = [](std::size_t done, std::size_t total) {
        return std::to_string(done) + " / " + std::to_string(total);
    };
    const auto seconds = std::uint64_t(now - ls.started);
    stats.push_back({"Elapsed", (seconds >= 60 ? std::to_string(seconds / 60) + " min " : std::string()) +
                                    std::to_string(seconds % 60) + " s"});
    stats.push_back({"Stages left", std::to_string(bg.stages.size())});
    if (map_editor_host_load.total)
        stats.push_back({"Packages", of(map_editor_host_load.done, map_editor_host_load.total)});
    // The geometry still belongs to the previous map until this one's first build is in.
    const bool built = std::none_of(bg.stages.begin(), bg.stages.end(), [](const LoadStage &x) {
        return std::string_view(x.name) == "Map file" || std::string_view(x.name) == "Viewport build";
    });
    if (const std::size_t placed = s.geometry_owner ? s.geometry().props.size() : 0,
        waiting = s.geometry_owner ? std::size_t(s.geometry().model_pending) : 0;
        built && placed + waiting)
        stats.push_back({"Props", of(placed, placed + waiting)});
    stats.push_back({"Assets left", std::to_string(map_assets_pending())});
    if (::rsr::tex_stream::enabled())
    {
        const auto ts = ::rsr::tex_stream::stats();
        stats.push_back({"Textures left", std::to_string(std::size_t(ts.pending) + ts.in_flight)});
        stats.push_back({"Texture memory", std::to_string(ts.resident_bytes >> 20) + " MB"});
    }
    float cell = ImGui::CalcTextSize("00000 / 00000").x;
    for (const auto &[label, value] : stats)
        cell = std::max(cell, ImGui::CalcTextSize(label).x);
    cell += line;
    float x = bar_x0;
    for (const auto &[label, value] : stats)
    {
        if (x + cell > bar_x1)
            break;
        draw->AddText(font, ui::met().type_small, {x, bar_y + line * .7f}, fade(150, 155, 160, 1), label);
        draw->AddText({x, bar_y + line * 1.6f}, fade(240, 240, 240, 1), value.c_str());
        x += cell;
    }
    if (spinner)
    {
        // The game's level-load spinner, frames advanced at 30 fps, looping.
        const unsigned frame = unsigned((now - ls.started) * 30.) % ls.spinner_frames;
        const float rows = float(ls.spinner_height) * float(ls.spinner_frames);
        const float v0 = (float(frame * ls.spinner_height) + .5f) / rows,
                    v1 = (float((frame + 1) * ls.spinner_height) - .5f) / rows, x1 = p1.x - margin,
                    y1 = p1.y - line * .9f - (ring - icon_h) * .5f;
        draw->AddImage((ImTextureID)(intptr_t)ls.spinner.GetSRV(), {x1 - icon_w, y1 - icon_h}, {x1, y1}, {0, v0},
                       {1, v1}, fade(255, 255, 255, 1));
    }
    else if (ls.looked_up)
    {
        // Any other map: RUT's progress ring turns while work is pending and is full once everything is ready. It draws opaque: the fade
        // is applied to the vertices it added.
        const int first = draw->VtxBuffer.Size;
        ui::draw_progress_ring(draw, {p1.x - margin - ring * .5f, p1.y - line * .9f - ring * .5f}, ring,
                               ls.fade_start < 0 ? -1.f : 1.f, 1);
        for (int i = first; alpha < 1 && i < draw->VtxBuffer.Size; ++i)
            draw->VtxBuffer[i].col = ui::with_alpha(draw->VtxBuffer[i].col,
                                                    float(draw->VtxBuffer[i].col >> IM_COL32_A_SHIFT) / 255.f * alpha);
    }
    draw->PopClipRect();
    ImGui::EndChild();
}
