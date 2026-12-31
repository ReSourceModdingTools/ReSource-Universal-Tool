
// map_editor_tool_kit.inl: included once, earlier
// Game assets tool: browse the installed game's models and materials as a thumbnail grid
// with search, load the owning packages, then place or apply the pick.
namespace preset_pool
{
Browser &browser()
{
    static Browser b;
    return b;
}
std::vector<fs::path> library_packages()
{
    std::vector<fs::path> paths;
    auto &b = browser();
    if (!b.started)
        b.start(environment_game_folder(), false);
    b.finish();
    for (const auto &source : b.library.sources)
        paths.push_back(source.path);
    return paths;
}
bool library_indexing(std::size_t &done, std::size_t &total)
{
    auto &b = browser();
    done = std::size_t(b.progress.done);
    total = std::size_t(b.progress.total);
    return b.job.valid();
}
// Models no loaded package has, while the packages that hold them are being looked up.
struct MissingModels
{
    std::uint64_t load_generation = 0; // the map the sets belong to
    std::set<std::string> tried;       // answered: mounted, or found in no installed package
    std::set<std::string> unindexed;   // not in the installed asset index: needs the game library scan
    std::size_t waiting = 0;
    std::string failure;
};
MissingModels &missing_models()
{
    static MissingModels m;
    return m;
}
std::size_t missing_models_waiting() { return missing_models().waiting; }
const std::string &missing_models_failure() { return missing_models().failure; }
// Loads the game packages that hold models a tool asked for but no loaded package has (any tool, any model). The
// installed asset index answers at once; the game library scan only runs for models the index has in no package of the install.
void mount_missing_models(std::uint64_t load_generation)
{
    auto &m = missing_models();
    if (m.load_generation != load_generation)
    {
        m = {};
        m.load_generation = load_generation; // another map: its packages were replaced, so every answer is stale
    }
    if (universal_map_packages_pending() || map_assets_progress().indexing)
        return;
    std::vector<std::string> wanted;
    for (const auto &name : map_assets_missing_models())
        if (auto key = rsr::lower(name); !m.tried.contains(key))
            wanted.push_back(std::move(key));
    m.waiting = wanted.size();
    if (wanted.empty())
        return;
    std::string why;
    const auto index = installed_asset_index(&why);
    if (!index && why.empty())
        return; // still being read
    std::set<std::string> paths;
    if (index && std::any_of(wanted.begin(), wanted.end(), [&](const auto &n) { return !m.unindexed.contains(n); }))
    {
        std::set<std::string> folders;
        const auto folder_key = [](const fs::path &p) { return rsr::lower(path_text(p.lexically_normal(), false)); };
        const auto root = environment_game_folder();
        const auto root_key = root.empty() ? std::string{} : folder_key(root / "");
        if (!root.empty())
            for (const auto &folder : game_install_layout().rpak_directories)
                folders.insert(folder_key(root / path_utf8(folder)));
        for (const auto &name : wanted)
        {
            if (m.unindexed.contains(name))
                continue;
            // The game's own package first, then one of its installed mods; within either, a package already chosen.
            std::string package;
            int best = 0;
            for (const auto &c : index->find_name(name).candidates)
            {
                if (c.type != "mdl_" || root_key.empty() || !folder_key(c.source.package).starts_with(root_key))
                    continue;
                auto path = path_text(c.source.package, false);
                const int rank = 1 + 2 * folders.contains(folder_key(c.source.package.parent_path())) +
                                 int(paths.contains(path));
                if (rank > best)
                {
                    best = rank;
                    package = std::move(path);
                }
            }
            if (package.empty())
            {
                m.unindexed.insert(name);
                rsr::load_trace("editor: no indexed package of the game install holds " + name);
            }
            else
            {
                paths.insert(std::move(package));
                m.tried.insert(name);
            }
        }
    }
    else if (!index)
        m.unindexed.insert(wanted.begin(), wanted.end());
    if (paths.empty())
    {
        auto &b = browser();
        if (!b.started)
            b.start(environment_game_folder(), false);
        b.finish();
        if (b.job.valid())
            return;
        std::set<std::string> found;
        for (const auto &row : b.library.rows)
            if (row.model)
                if (auto name = rsr::lower(row.name); std::find(wanted.begin(), wanted.end(), name) != wanted.end())
                {
                    paths.insert(path_text(b.library.sources[row.source].path, false));
                    found.insert(std::move(name));
                }
        // Models the game library does not index (mod packages): the installed asset index names their package.
        for (const auto &name : wanted)
            if (!found.contains(name))
                if (const auto package = rsr::map::npc_asset_package(name); !package.empty())
                    paths.insert(path_text(package, false));
        m.tried.insert(wanted.begin(), wanted.end());
        m.failure = !b.message.empty() ? "Game library: " + b.message : !index ? "Installed assets: " + why : "";
    }
    m.waiting = 0;
    for (const auto &name : wanted)
        m.waiting += !m.tried.contains(name);
    if (!paths.empty())
        universal_add_map_providers({paths.begin(), paths.end()});
}
// The same for effects: the packages an effect draws from (its own, its materials, textures and models) are looked up on
// a thread of their own, because the asset index and the packages are read for it.
struct MissingEffects
{
    std::uint64_t load_generation = 0;
    std::set<std::string> tried;
    std::size_t waiting = 0;
    std::future<std::vector<std::string>> job;
};
MissingEffects &missing_effects()
{
    static MissingEffects m;
    return m;
}
std::size_t missing_effects_waiting() { return missing_effects().waiting; }
void mount_missing_effects(std::uint64_t load_generation)
{
    auto &m = missing_effects();
    const bool replaced = m.load_generation != load_generation;
    if (replaced)
    {
        m.load_generation = load_generation;
        m.tried.clear();
    }
    if (m.job.valid())
    {
        if (m.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        m.waiting = 0;
        try
        {
            if (auto paths = m.job.get(); !paths.empty())
                universal_add_map_providers(std::move(paths));
        }
        catch (const std::exception &e)
        {
            rsr::load_trace(std::string("editor: packages of the missing effects: ") + e.what());
        }
        return;
    }
    if (universal_map_packages_pending() || map_assets_progress().indexing)
        return;
    std::vector<std::string> wanted;
    for (const auto &name : map_assets_missing_particles())
        if (!m.tried.contains(rsr::lower(name)))
            wanted.push_back(name);
    if (wanted.empty())
        return;
    std::string why;
    const auto index = installed_asset_index(&why);
    if (!index && why.empty())
        return; // still being read
    for (const auto &name : wanted)
        m.tried.insert(rsr::lower(name));
    if (!index)
        return;
    m.waiting = wanted.size();
    m.job = std::async(std::launch::async, [index, wanted = std::move(wanted), loaded = map_assets_packages()] {
        // The names as the packages spell them.
        auto names = wanted;
        index->each_holder(wanted, [&](std::size_t n, const fs::path &, std::string_view asset, std::string_view type) {
            if (type == "efct")
                names[n] = asset;
        });
        std::set<fs::path> have;
        if (loaded)
            for (const auto &p : *loaded)
                have.insert(p.path);
        std::vector<std::string> paths;
        const auto complete = ::rsr::map::complete_effect_providers(names, loaded);
        for (const auto &p : *complete)
            if (have.insert(p.path).second)
                paths.push_back(path_text(p.path, false));
        return paths;
    });
}
bool ensure_game_catalog()
{
    const auto loading = [] {
        return universal_map_packages_pending() || map_assets_progress().indexing;
    };
    if (map_assets_have_packages())
        return loading();
    static bool requested = false;
    auto &b = browser();
    if (!b.started)
        b.start(environment_game_folder(), false);
    b.finish();
    if (b.job.valid())
        return true;
    if (!requested)
    {
        std::vector<std::string> paths;
        for (const auto &item : b.library.sources)
            if (item.shared)
                paths.push_back(path_text(item.path, false));
        if (paths.empty())
            return false;
        requested = true;
        universal_add_map_providers(std::move(paths));
        return true;
    }
    return loading();
}
// Shows which loading stage the game catalog is in. False when no game is available to load.
bool loading_status(const char *what)
{
    if (!ensure_game_catalog())
        return false;
    auto &b = browser();
    std::size_t done = 0, total = 0;
    if (b.job.valid())
    {
        const auto stage = std::string("Finding game ") + what;
        tool_kit::loading_banner(stage.c_str(), b.progress.done.load(), b.progress.total.load());
        return true;
    }
    universal_map_package_progress(done, total);
    const auto stage = std::string(total ? "Opening packages for game " : "Indexing game ") + what;
    tool_kit::loading_banner(stage.c_str(), done, total);
    return true;
}
// shown: the logical edge the image is drawn at (models render 1:1 at it).
ID3D11ShaderResourceView *row_preview(ID3D11Device *device, const AssetRef &row, float shown)
{
    return row.model ? tk::model_thumbnail(device, row.name, shown)
           : device  ? map_material_shelf_preview(device, row.name)
                     : nullptr;
}
void choose_folder(Browser &b)
{
    auto path = universal_pick_game_install();
    if (!path.empty())
        b.start(path_utf8(path), true);
}
void panel(State &s, ID3D11Device *device, bool can_edit, bool models_only /* = false */)
{
    namespace kit = rsr::ui;
    auto &b = browser();
    auto &lib = b.library;
    if (!b.started)
        b.start(environment_game_folder(), false);
    b.finish();
    if (b.job.valid())
    {
        tk::hint("Finding the game's assets.");
        const auto total = b.progress.total.load();
        kit::progress_bar(total ? float(b.progress.done.load()) / float(total) : 0.f);
        if (kit::secondary_button("Cancel", kit::Icon::Stop, {-FLT_MIN, 0}))
            b.progress.stop = true;
        return;
    }
    if (lib.rows.empty())
    {
        kit::status_dot(kit::Tone::Err);
        ImGui::SameLine();
        ImGui::TextUnformatted("Game files not found");
        if (!b.message.empty())
            tk::tip(b.message.c_str());
        if (kit::primary_button("Choose game folder", kit::Icon::Folder, {-FLT_MIN, ImGui::GetFrameHeight() * 1.6f}))
            choose_folder(b);
        if (kit::secondary_button("Detect again", kit::Icon::Refresh, {-FLT_MIN, 0}))
            b.start(environment_game_folder(), false);
        return;
    }
    if (!b.message.empty())
    {
        kit::status_dot(kit::Tone::Warn);
        ImGui::SameLine();
        ImGui::TextUnformatted("Game folder not changed");
        tk::tip(b.message.c_str());
    }
    else
        tk::hint("Search the game's assets, pick one, then place it.");
    if (!models_only)
    {
        const char *labels[] = {"Models", "Materials"};
        int kind = b.models ? 0 : 1;
        if (kit::segmented("kind", &kind, labels, 2) && b.models != (kind == 0))
        {
            b.models = kind == 0;
            b.dirty = true;
        }
    }
    else if (!b.models)
    {
        b.models = true;
        b.dirty = true;
    }
    const std::string all = "All maps";
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##map", b.source < 0 ? all.c_str() : lib.sources[std::size_t(b.source)].map.c_str(),
                          ImGuiComboFlags_HeightLargest))
    {
        if (ImGui::Selectable(all.c_str(), b.source < 0))
        {
            b.source = -1;
            b.dirty = true;
        }
        for (std::size_t i = 0; i < lib.sources.size(); ++i)
        {
            if (i == lib.maps)
                ImGui::SeparatorText("Shared");
            if (ImGui::Selectable(lib.sources[i].map.c_str(), b.source == int(i)))
            {
                b.source = int(i);
                b.dirty = true;
            }
        }
        ImGui::EndCombo();
    }
    tk::tip("Show the assets of 1 map");
    if (tk::search("##find", b.filter, b.models ? "Search models" : "Search materials"))
        b.dirty = true;
    const bool reset = b.dirty;
    b.refresh();
    const float edge = tk::tile_edge();
    const int columns = tk::tile_columns(edge);
    const float row_height = tk::tile_height(edge) + ImGui::GetStyle().ItemSpacing.y;
    // A picked model tile arms the placement hologram as soon as its model is ready; while that hologram is live,
    // changing copies, direction, spacing or class rebuilds it.
    static int pending_arm = -1;
    struct Armed
    {
        int row = -1, count = 0, axis = 0;
        float pitch = 0;
        std::string cls;
        std::vector<std::pair<std::string, std::string>> keys; // the Models pane settings
        bool operator==(const Armed &) const = default;
    };
    static Armed armed;
    // The pick whose packages were asked for, so 1 pick loads them once.
    static int loading = -1;
    if (!placing(s))
        armed.row = -1;
    const int rows = int((b.matches.size() + std::size_t(columns) - 1) / std::size_t(columns));
    // The tiles come last, in the pane's own window (no scrolling child): the pane keeps 1 scrollbar, the clipper
    // skips rows outside its visible rect, and the picked asset's actions above stay reachable without scrolling the
    // whole list. A new search brings the first tiles back into view.
    auto grid = [&] {
        tk::tile_size_control();
        if (reset && ImGui::GetCursorScreenPos().y < ImGui::GetWindowPos().y)
            ImGui::SetScrollHereY(0);
        ImGuiListClipper clip;
        clip.Begin(rows, row_height);
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
                for (int c = 0; c < columns; ++c)
                {
                    const std::size_t at = std::size_t(r) * std::size_t(columns) + std::size_t(c);
                    if (at >= b.matches.size())
                        break;
                    const int id = b.matches[at];
                    const auto &row = lib.rows[std::size_t(id)];
                    if (c)
                        ImGui::SameLine();
                    ImGui::PushID(id);
                    auto *image = row_preview(device, row, tk::tile_image_edge(edge));
                    if (tk::image_tile("a", ImTextureRef(reinterpret_cast<ImTextureID>(image)), image != nullptr,
                                       tk::leaf(row.name).c_str(), b.selected == id, edge,
                                       row.model ? kit::Icon::Cube : kit::Icon::Material, false,
                                       tk::tile_caption_lines, false, [&](float big) {
                                           return ImTextureRef(
                                               reinterpret_cast<ImTextureID>(row_preview(device, row, big)));
                                       }))
                    {
                        if (b.selected != id)
                            b.pitch = 0;
                        b.selected = id;
                        b.checked_revision = ~uint64_t{};
                        pending_arm = row.model ? id : -1;
                        loading = -1;
                    }
                    tk::tip((row.name + "\n" + lib.sources[row.source].map).c_str());
                    ImGui::PopID();
                }
    };
    if (b.matches.empty())
        tk::hint("Nothing matches.");
    auto &p = s.presets;
    p.game_frame = ImGui::GetFrameCount();
    if (b.selected >= 0)
    {
        auto &row = lib.rows[std::size_t(b.selected)];
        auto &src = lib.sources[row.source];
        kit::section_title(tk::leaf(row.name).c_str());
        if (universal_map_packages_pending() || map_assets_progress().indexing)
        {
            tk::hint("Loading game packages.");
            ImGui::ProgressBar(-float(ImGui::GetTime()), {-FLT_MIN, ImGui::GetTextLineHeight() * .4f}, "");
        }
        else
        {
            b.resolve();
            // Picking a model is placing it, so the pick loads the map's packages itself; the list below may have
            // scrolled the button out of view.
            const bool picked = pending_arm == b.selected;
            const bool load = picked && !b.found && loading != b.selected;
            auto refuse = [&](std::string why) {
                if (picked)
                {
                    s.status = tk::leaf(row.name) + " cannot be placed: " + why;
                    pending_arm = -1;
                }
            };
            if (!b.found)
            {
                if (picked && !load)
                    refuse("its package could not be loaded");
                if (load || kit::primary_button("Load from game", kit::Icon::Download,
                                        {-FLT_MIN, ImGui::GetFrameHeight() * 1.6f}))
                {
                    std::vector<std::string> paths;
                    for (auto &item : lib.sources)
                        if (item.shared || &item == &src)
                            paths.push_back(path_text(item.path, false));
                    universal_add_map_providers(std::move(paths));
                    b.checked_revision = ~uint64_t{};
                    if (load)
                    {
                        loading = b.selected;
                        s.status = "Loading the packages of " + src.map + " for " + tk::leaf(row.name);
                    }
                }
                tk::tip("Load this map's packages so the asset can be used");
            }
            else if (!b.blocker.empty() || !b.asset.guid)
            {
                kit::status_dot(kit::Tone::Err);
                ImGui::SameLine();
                ImGui::TextUnformatted("Cannot use this asset");
                tk::tip(b.blocker.c_str());
                refuse(b.blocker.empty() ? "it has no asset ID" : b.blocker);
            }
            else if (!b.models)
            {
                if (kit::primary_button("Use on brushes", kit::Icon::Material, {-FLT_MIN, 0}))
                {
                    s.material = b.asset.authoring_path;
                    brush_presets::open(s);
                }
                tk::tip("Make it the material for new brushes");
                if (kit::secondary_button("Use as facade", kit::Icon::Layers, {-FLT_MIN, 0}))
                {
                    if (p.options.kind == brush_presets::Building)
                        brush_presets::open(s);
                    else
                        brush_presets::open(s, brush_presets::Building);
                    p.options.building.facade = b.asset.authoring_path;
                    p.dirty = true;
                }
                tk::tip("Use it on the walls of a building preset");
            }
            else
            {
                if (!map_assets_status(row.name, MapAssetKind::Model).requested)
                    map_assets_request_model(row.name);
                auto model = map_assets_get_model(row.name);
                if (!model)
                {
                    const auto st = map_assets_status(row.name, MapAssetKind::Model);
                    if (st.blocker.empty())
                    {
                        tk::hint("Preparing the model.");
                    }
                    else
                    {
                        kit::status_dot(kit::Tone::Err);
                        ImGui::SameLine();
                        ImGui::TextUnformatted("Cannot load this model");
                        tk::tip(st.blocker.c_str());
                        refuse(st.blocker);
                    }
                }
                else if (model->source_guid && model->source_guid != row.guid)
                {
                    kit::status_dot(kit::Tone::Warn);
                    ImGui::SameLine();
                    ImGui::TextUnformatted("Another version is loaded");
                    refuse("another loaded package replaces this model with a different version");
                }
                else
                {
                    const auto lo = model->bounds_min, hi = model->bounds_max;
                    const Vec3 low{lo[0], lo[1], lo[2]}, high{hi[0], hi[1], hi[2]}, span = high - low;
                    char size_text[64];
                    std::snprintf(size_text, sizeof size_text, "%.0f x %.0f x %.0f", span.x, span.y, span.z);
                    kit::chip(size_text, kit::Tone::Neutral, false, "Width, depth and height");
                    model_picker::remember_place_class(s);
                    if (!models_only) // the Models pane shows the class with the other model settings
                        model_placement_control(s);
                    std::uint32_t copies = std::uint32_t(b.count);
                    if (tk::count("Copies", "##copies", copies, .1f, 1, std::numeric_limits<std::int32_t>::max(),
                                  "Place a row of copies"))
                        b.count = int(copies);
                    if (b.count > 1)
                    {
                        kit::prop_label("Direction");
                        const char *axes[] = {"X", "Y", "Up"};
                        kit::segmented("axis", &b.axis, axes, 3);
                        tk::tip("Which way the row of copies goes");
                        double pitch = b.pitch;
                        if (tk::value("Spacing", "##spacing", pitch, 1, 0, std::numeric_limits<float>::max(), "%.0f",
                                      "Distance between copies; 0 uses the model size"))
                            b.pitch = float(pitch);
                    }
                    const double step = b.pitch > 0 ? b.pitch : b.axis == 0 ? span.x : b.axis == 1 ? span.y : span.z;
                    const Vec3 increment = b.axis == 0   ? Vec3{step, 0, 0}
                                           : b.axis == 1 ? Vec3{0, step, 0}
                                                         : Vec3{0, 0, step};
                    b.boundFrame = ImGui::GetFrameCount();
                    b.span = span;
                    b.increment = increment;
                    const bool can_place = can_edit && !(b.count > 1 && step <= 0);
                    auto arm = [&] {
                        // The row is centred on the hologram; each model's origin sits so its bounds rest on the
                        // cursor.
                        std::vector<Entity> models;
                        const Vec3 base{(low.x + high.x) / 2, (low.y + high.y) / 2, low.z},
                            middle = increment * (b.count - 1) * .5;
                        for (int i = 0; i < b.count; ++i)
                            models.push_back(model_entity(s, row.name, increment * i - middle - base, false));
                        place_models(s, std::move(models));
                    };
                    const Armed now{b.selected, b.count, b.axis, b.pitch, model_place_class(s),
                                    s.place_settings.properties};
                    if (can_place && (pending_arm == b.selected ||
                                      (armed.row == b.selected && now != armed && !ImGui::IsAnyItemActive())))
                    {
                        pending_arm = -1;
                        arm();
                        armed = placing(s) ? now : Armed{};
                    }
                    // The chosen model; dragging it into the viewport also places it.
                    model_picker::preview(device, row.name, tk::leaf(row.name).c_str());
                    if (can_place)
                        place_drag_source(s, row.name.c_str(), arm);
                }
            }
        }
    }
    if (tk::advanced("game-folder"))
    {
        if (kit::secondary_button("Change game folder", kit::Icon::Folder, {-FLT_MIN, 0}))
            choose_folder(b);
        tk::tip(path_text(lib.root, false).c_str());
        std::string errors;
        for (const auto &e : lib.errors)
            errors += e + "\n";
        if (kit::secondary_button("Scan again", kit::Icon::Refresh, {-FLT_MIN, 0}))
            b.start(lib.root, false);
        if (!errors.empty())
            tk::tip(errors.c_str());
        if (lib.root != environment_game_folder() &&
            kit::secondary_button("Use as game folder", kit::Icon::Check, {-FLT_MIN, 0}))
            universal_save_game_install(path_text(lib.root, false));
    }
    grid();
}
}
