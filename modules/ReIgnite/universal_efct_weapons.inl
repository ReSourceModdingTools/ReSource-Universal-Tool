// The panel that puts the effect on a weapon. Included by universal_efct_preview.inl.

// A settings file of ReArmory; an empty object and the reason when it cannot be read.
struct DataFile
{
    J data;
    std::string error;
    explicit DataFile(const char *path)
    {
        std::string text;
        if (!try_read(root() / path, text, &error) || !skit::parse_object(data, text))
        {
            data.SetObject();
            error = std::string(path) + " is missing or damaged. Install RUT again. " + error;
        }
    }
};
const DataFile &weapon_views()
{
    static const DataFile file("modules/ReArmory/rearmory_view.json");
    return file;
}
// The mod each package is in: the nearest folder above it with 1 of the files that mark a mod.
std::vector<std::string> package_mods(const PackageSet &set)
{
    static const DataFile format("modules/ReArmory/rearmory/weapon_format.json");
    std::vector<std::string> out;
    const V *discovery = skit::member(format.data, "discovery");
    const V *markers = discovery ? weapons::list(*discovery, "mod_markers") : nullptr;
    if (!set || !markers)
        return out;
    std::set<fs::path> seen;
    for (const auto &p : *set)
        for (auto at = p.path.parent_path(); at.has_relative_path() && seen.insert(at).second; at = at.parent_path())
            if (std::ranges::any_of(markers->GetArray(),
                                    [&](const V &m) { return weapons::path_exists(at / path_utf8(skit::text_of(&m))); }))
            {
                out.push_back(path_text(at, false));
                break;
            }
    std::ranges::sort(out);
    return out;
}

// ---- list ------------------------------------------------------------------------------------------------------------
void list_weapons(const J &found)
{
    auto &h = held();
    const V &config = weapon_views().data;
    h.weapons.clear();
    h.names.clear();
    const V *rows = weapons::list(found, "weapons"), *views = weapons::list(config, "views");
    h.rows = rows ? rows->Size() : 0;
    if (!rows || !views)
        return;
    std::set<std::string> seen;
    for (const auto &x : rows->GetArray())
    {
        Weapon w;
        for (const auto &v : views->GetArray())
            w.models.push_back(weapons::weapon_view_model(config, x, skit::text_of(skit::member(v, "key"))));
        // A file that sets no model for a view is the base of other weapons, or has nothing to hold.
        if (std::ranges::all_of(w.models, [](const auto &m) { return m.empty(); }))
            continue;
        w.file = skit::text_of(skit::member(x, "project"));
        w.name = weapons::weapon_title(x);
        w.id = skit::text_of(skit::member(x, "weapon"));
        w.from = skit::text_of(skit::member(x, "origin_name"));
        w.root = skit::text_of(skit::member(x, "root"));
        w.key = lower(w.name + "\n" + w.id);
        // The same weapon with the same models in several mods is 1 entry.
        auto same = w.key;
        for (const auto &m : w.models)
            same += "\n" + lower(m);
        if (!seen.insert(same).second)
            continue;
        w.pictures = weapons::weapon_model_refs(config, x);
        ++h.names[w.name];
        ++h.names[w.key];
        h.weapons.push_back(std::move(w));
    }
    std::ranges::sort(h.weapons, {}, [](const Weapon &w) { return std::tie(w.key, w.from, w.file); });
}
// Starts the scan when the panel opens or the game or the packages change, and takes what it has found so far.
void scan_weapons(const State &st)
{
    auto &h = held();
    if (h.scanning.valid() && h.scanning.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        const auto run = h.scanning.get();
        J answer;
        skit::parse_object(answer, run.out.substr(run.out.rfind("\n{") + 1));
        h.scanError = run.error;
        if (h.scanError.empty() && !answer.IsObject())
            h.scanError = "The search stopped without a result. Close this panel and open it again.";
        else if (h.scanError.empty() && skit::text_of(skit::member(answer, "status")) == "error")
            h.scanError = skit::text_of(skit::member(answer, "error"));
        if (h.scanError.empty())
            list_weapons(answer);
    }
    const int now = ImGui::GetFrameCount();
    const bool opened = now - h.frame > 1;
    h.frame = now;
    if (!h.scanning.valid() && (!h.game.empty() || !h.mods.empty()))
    {
        auto sources = h.mods;
        if (!h.game.empty())
            sources.insert(sources.begin(), h.game);
        auto args = weapons::scan_args(sources.front(), h.game, sources, {});
        args.push_back("--no-installed"); // only this game and these mods
        if (opened || args != h.args)
        {
            if (args != h.args)
            {
                h.weapons.clear();
                h.names.clear();
                h.rows = 0;
            }
            h.args = args;
            h.scanError.clear();
            weapons::begin_scan(h.scan, args);
            weapons::add_scan_files(h.scan, args);
            h.scanning = std::async(std::launch::async,
                                    [python = st.python, args = std::move(args)] { return skit::run(python, args); });
        }
    }
    if (h.scanning.valid())
    {
        weapons::read_progress(h.scan);
        if (J d; weapons::read_snapshot(h.scan, d, h.rows))
            list_weapons(d);
    }
}

// ---- models ----------------------------------------------------------------------------------------------------------
Held::Load &weapon_load(const Weapon &w, const std::string &ref)
{
    auto &h = held();
    auto &load = h.loads[w.root + "\n" + ref];
    if (!load.job.valid())
        load.job = std::async(std::launch::async, [ref, file = weapons::model_file(ref, {w.root, h.game}), set = h.set] {
                       return weapons::load_model("reignite", ref, file, set);
                   }).share();
    return load;
}
// The picture of the first of its models that has something to draw; null while it loads or when none has.
const MaterialPreviewRequest *weapon_picture(const Weapon &w)
{
    auto &h = held();
    for (const auto &ref : w.pictures)
    {
        const auto it = h.loads.find(w.root + "\n" + ref);
        if (it == h.loads.end())
        {
            // 1 more per frame, and no more at once than the processor runs threads; the chosen one goes first.
            const auto busy = std::ranges::count_if(h.loads, [](const auto &l) { return !skit::ready(l.second.job); });
            if (!h.job.valid() && h.started != ImGui::GetFrameCount() &&
                std::size_t(busy) < std::max(1u, std::thread::hardware_concurrency()))
            {
                h.started = ImGui::GetFrameCount();
                weapon_load(w, ref);
            }
            return nullptr;
        }
        auto &load = it->second;
        if (!skit::ready(load.job))
            return nullptr;
        const auto &m = load.job.get();
        if (!m.model || m.model->vertices.empty())
            continue;
        if (!load.picture)
        {
            load.picture = weapons::thumb_request(m);
            load.picture->transparent = true;
        }
        return &*load.picture;
    }
    return nullptr;
}
void take_weapon()
{
    auto &h = held();
    h.weapon.reset();
    h.job = {};
    h.guid = 0;
    h.model.reset();
    h.error.clear();
    place_weapon();
    h.from.reset();
}
void hold_weapon(const Weapon &w)
{
    auto &h = held();
    h.guid = 0;
    h.error.clear();
    h.weapon = w;
    // The view that was chosen last, or the first one this weapon has.
    if (std::size_t(h.view) >= w.models.size() || w.models[std::size_t(h.view)].empty())
        h.view = int(std::ranges::find_if(w.models, [](const auto &m) { return !m.empty(); }) - w.models.begin());
    h.job = weapon_load(w, w.models[std::size_t(h.view)]).job;
}
void hold_model(const Held::Model &m)
{
    auto &h = held();
    h.weapon.reset();
    h.guid = m.asset->guid;
    h.error.clear();
    h.job = std::async(std::launch::async, [set = h.listed, package = m.package, asset = m.asset] {
                weapons::ModelLoad out;
                out.packs = set;
                out.guid = asset->guid;
                try
                {
                    out.model = std::make_shared<ModelPreview>(preview_model(*package, *asset));
                }
                catch (const std::exception &e)
                {
                    out.error = e.what();
                }
                return out;
            }).share();
}
void poll_weapon()
{
    auto &h = held();
    if (!skit::ready(h.job))
        return;
    const auto load = h.job.get();
    h.job = {};
    h.error = load.error;
    if (!load.model)
    {
        h.weapon.reset();
        h.guid = 0;
        h.model.reset();
        place_weapon();
        h.from.reset();
        return;
    }
    h.model = load.model;
    h.from = load.packs ? load.packs : h.set;
    // The place the game's weapons play their fire effects at, when the model has it.
    const auto &places = h.model->attachments;
    const auto &usual = settings_layout().weaponPlace;
    const bool kept = std::ranges::any_of(places, [&](const auto &a) { return a.name == h.at; });
    if (!kept)
        h.at = std::ranges::any_of(places, [&](const auto &a) { return a.name == usual; }) ? usual
               : places.empty()                                                            ? std::string()
                                                                                           : places.front().name;
    place_weapon();
}

// ---- panel -----------------------------------------------------------------------------------------------------------
struct Tile
{
    std::string id, name, detail, tip; // detail: a 2nd line
    bool on = false;
    const MaterialPreviewRequest *picture = nullptr;
};
// Tiles with a picture and a name; `tile` gives the ones that are in view. Returns the one pressed, or -1.
template <class TileOf> int tiles(Column &c, const char *id, int count, bool details, TileOf &&tile)
{
    const float u = sc(), gap = 8 * u;
    const int columns = std::max(1, int((c.w + gap) / (150 * u)));
    const float w = (c.w - gap * float(columns - 1)) / float(columns), picture = w * .62f,
                tall = picture + (details ? 50 : 30) * u;
    const int rows = (count + columns - 1) / columns;
    const float high = std::min(float(rows), 3.4f) * (tall + gap);
    int hit = -1;
    ImGui::SetCursorScreenPos(c.p);
    ImGui::BeginChild(id, {c.w + 12 * u, high}, 0, ImGuiWindowFlags_NoBackground);
    ImGuiListClipper clip;
    clip.Begin(rows, tall + gap);
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
        {
            const ImVec2 line = ImGui::GetCursorScreenPos();
            for (int k = 0; k < columns && row * columns + k < count; ++k)
            {
                const int i = row * columns + k;
                const Tile t = tile(i);
                const ImVec2 a{line.x + float(k) * (w + gap), line.y}, b{a.x + w, a.y + tall};
                if (area(t.id.c_str(), a, b))
                    hit = i;
                const bool over = hovered();
                tip(t.tip.c_str());
                fill(a, b, t.on ? kSelected : over ? kRowHover : kField, 5 * u);
                if (t.picture)
                    if (const auto thumb = material_preview_thumb(*t.picture, unsigned(std::ceil(w))); thumb.ready)
                    {
                        const float cut = (1 - picture / w) * .5f;
                        dl()->AddImage(thumb.texture, a, {b.x, a.y + picture}, {0, cut}, {1, 1 - cut});
                    }
                if (t.on)
                    dl()->AddRect(a, b, kAccent, 5 * u, 0, 2 * u);
                text_within(body(16), {a.x + 8 * u, a.y + picture}, 28 * u, b.x - 8 * u, kText, t.name);
                if (!t.detail.empty())
                    text_within(body(15), {a.x + 8 * u, a.y + picture + 24 * u}, 22 * u, b.x - 8 * u, kDim, t.detail);
            }
            ImGui::SetCursorScreenPos({line.x, line.y + tall + gap});
            ImGui::Dummy({});
        }
    clip.End();
    ImGui::EndChild();
    c.p.y += high + 8 * u;
    return hit;
}
void weapon_tiles(Column &c)
{
    auto &h = held();
    const auto q = lower(h.filter);
    std::vector<const Weapon *> shown;
    bool details = false;
    for (const auto &w : h.weapons)
        if (q.empty() || w.key.find(q) != std::string::npos)
        {
            shown.push_back(&w);
            details = details || h.names[w.name] > 1;
        }
    // The way to every other model stands first, where a long list does not hide it.
    const int hit = tiles(c, "weapons", int(shown.size()) + 1, details, [&](int i) {
        if (!i)
            return Tile{"another", "Another model...", {}, "Choose from all models of the loaded packages"};
        const auto &w = *shown[std::size_t(i - 1)];
        // Weapons of 1 name are told apart by their file name, and those of 1 file name by the mod they are in.
        return Tile{w.file, w.name, h.names[w.key] > 1 ? w.from : h.names[w.name] > 1 ? w.id : std::string(),
                    w.id + (w.from.empty() ? "" : "\nFrom " + w.from), h.weapon && h.weapon->file == w.file,
                    weapon_picture(w)};
    });
    if (hit == 0)
    {
        h.others = true;
        h.filter.clear();
    }
    else if (hit > 0)
        hold_weapon(*shown[std::size_t(hit - 1)]);
    if (!weapon_views().error.empty())
        c.note("The weapons cannot be listed", weapon_views().error, kErr);
    else if (h.scanning.valid())
    {
        const auto at = weapons::scan_text(h.scan);
        c.lines(at.empty() ? "Looking for weapons" : "Looking for weapons. " + at);
    }
    else if (!h.scanError.empty())
        c.note("The weapons could not be listed", h.scanError, kErr);
    else if (h.game.empty() && h.mods.empty())
        c.lines("Set the game folder in Settings to see its weapons, or open a package of a mod in File, Packages.");
    else if (h.weapons.empty())
        c.lines("The game folder and the mods of the open packages have no weapons with a model. Check the game folder in "
                "Settings.");
    else if (shown.empty())
        c.lines("No weapon has this name.");
}
void model_tiles(Column &c)
{
    auto &h = held();
    if (h.listed != h.set)
    {
        h.listed = h.set;
        h.models.clear();
        for (const auto &p : *h.set)
            for (const auto &a : p.assets)
                if (a.type == "mdl_")
                    h.models.push_back({&p, &a, path_text(path_utf8(a.name).stem()), lower(a.name)});
        std::ranges::sort(h.models, {}, &Held::Model::name);
    }
    const auto q = lower(h.filter);
    std::vector<const Held::Model *> shown;
    for (const auto &m : h.models)
        if (q.empty() || m.key.find(q) != std::string::npos)
            shown.push_back(&m);
    MaterialPreviewRequest request;
    const int hit = tiles(c, "models", int(shown.size()) + 1, false, [&](int i) {
        if (!i)
            return Tile{"weapons", "Back to weapons", {}, "Choose from the weapons again"};
        const auto &m = *shown[std::size_t(i - 1)];
        request = {};
        request.package_set = h.listed;
        request.model_package = m.package;
        request.model_asset = m.asset;
        request.transparent = true;
        return Tile{std::to_string(std::uintptr_t(m.asset)), m.name, {}, m.asset->name, h.guid == m.asset->guid, &request};
    });
    if (hit == 0)
    {
        h.others = false;
        h.filter.clear();
    }
    else if (hit > 0)
        hold_model(*shown[std::size_t(hit - 1)]);
    if (h.models.empty())
        c.lines("The loaded packages have no models. Open one that has them in File, Packages.");
    else if (shown.empty())
        c.lines("No model has this name.");
}
void weapon_sheet(const State &st)
{
    auto &s = ui();
    auto &h = held();
    static const PackageSet none = std::make_shared<const std::vector<Package>>();
    const auto active = active_packages(st);
    const auto &set = active ? active : none;
    const auto game = skit::game_root(st);
    if (h.set != set || h.game != game)
    {
        if (h.set != set)
            h.mods = package_mods(set);
        h.set = set;
        h.game = game;
        h.loads.clear();
    }
    scan_weapons(st);
    {
        Sheet c;
        if (!s.scene)
            c->lines("The preview is not running.");
        else
        {
            input("##weapons", h.others ? "Search models" : "Search weapons", &h.filter, c->p, c->w, false, true);
            c->space(46);
            if (h.others)
                model_tiles(*c);
            else
                weapon_tiles(*c);
            if (h.job.valid())
                c->lines("Loading the model");
            if (!h.error.empty())
                c->note("The model could not be shown", h.error, kErr);
            std::vector<Cell> cells;
            const V *views = weapons::list(weapon_views().data, "views");
            const auto view_name = [&](int i) {
                return views && i < int(views->Size()) ? skit::text_of(skit::member((*views)[unsigned(i)], "label"))
                                                       : std::string();
            };
            if (h.weapon)
            {
                auto &cell = cells.emplace_back();
                cell.label = "Model";
                cell.tooltip = [] { tip("The world model is what others see, the view model is what the player holds"); };
                cell.draw = [&](ImVec2 at, float w) {
                    value_list("##view", view_name(h.view), at, w, [&] {
                        for (int i = 0; i < int(h.weapon->models.size()); ++i)
                        {
                            const bool has = !h.weapon->models[std::size_t(i)].empty();
                            const auto name = view_name(i) + (has ? "" : " (this weapon has none)");
                            if (ImGui::Selectable(name.c_str(), i == h.view, has ? 0 : ImGuiSelectableFlags_Disabled))
                            {
                                h.view = i;
                                hold_weapon(Weapon(*h.weapon));
                            }
                        }
                    });
                };
            }
            if (h.model)
            {
                auto &cell = cells.emplace_back();
                cell.label = "Plays at";
                cell.tooltip = [] { tip("The place on the model that carries control point 0"); };
                cell.draw = [&](ImVec2 at, float w) {
                    value_list("##place", h.at.empty() ? "The model has no places" : h.at, at, w, [&] {
                        for (const auto &a : h.model->attachments)
                            if (ImGui::Selectable(a.name.c_str(), a.name == h.at))
                            {
                                h.at = a.name;
                                apply_points();
                            }
                    });
                };
            }
            if (!cells.empty())
                plate_cells(*c, cells);
            FieldStyle style(32, 17);
            raw_block(*c, [&] {
                ImGui::PushItemWidth(c->w * .55f);
                scene_viewmodel_tool_options(s.scene);
                ImGui::PopItemWidth();
            });
        }
    }
    if (action_bar({{"Take the weapon away", h.model != nullptr, false}}) == 0)
        take_weapon();
}
