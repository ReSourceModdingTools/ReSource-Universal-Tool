// Control points and the weapon of the preview. Neither is part of the effect.

// ---- weapon ----------------------------------------------------------------------------------------------------------
struct Held
{
    struct Model
    {
        const Package *package = nullptr;
        const Asset *asset = nullptr;
        std::string name, key; // shown, and lower case for the search
    };
    PackageSet set; // what the list was made from
    std::vector<Model> models;
    std::string filter;
    PackageSet from; // keeps the packages of the shown model
    std::uint64_t guid = 0;
    std::future<std::shared_ptr<const ModelPreview>> job;
    std::shared_ptr<const ModelPreview> model;
    std::string at, error;
};
Held &held()
{
    static Held h;
    return h;
}
bool weapon_place(PreviewMatrix &world)
{
    const auto &h = held();
    return h.model && ui().scene && scene_actor_attachment(ui().scene, 0, h.at, world);
}
// Gives the preview the points that were moved; point 0 goes with the weapon.
void apply_points()
{
    auto &s = ui();
    if (!s.scene)
        return;
    std::vector<EfctControlPoint> points;
    for (const auto &[index, at] : s.points)
    {
        EfctControlPoint p;
        p.index = index;
        p.position = at;
        points.push_back(p);
    }
    if (PreviewMatrix m; weapon_place(m))
    {
        std::erase_if(points, [](const auto &p) { return p.index == 0; });
        EfctControlPoint p;
        for (std::size_t i = 0; i < 3; ++i)
        {
            p.forward[i] = m[i * 4];
            p.right[i] = -m[i * 4 + 1];
            p.up[i] = m[i * 4 + 2];
            p.position[i] = m[i * 4 + 3];
        }
        points.push_back(p);
    }
    auto now = scene_effect_options(s.scene);
    if (now.control_points == points)
        return;
    now.control_points = std::move(points);
    set_scene_effect_options(s.scene, now);
}
// Puts the weapon into the scene; again after every change of the effect, which empties the scene.
void place_weapon()
{
    auto &s = ui();
    auto &h = held();
    if (!s.scene || !s.sceneReady || !s.sceneOwner || !s.compiledPackages)
        return;
    try
    {
        if (h.model)
        {
            const std::shared_ptr<const ModelPreview> models[]{h.model};
            set_scene_actors(s.scene, models, s.sceneOwner, *s.compiledPackages);
            set_scene_actor_pose(s.scene, 0, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {}, true);
        }
        else
            set_scene_actors(s.scene, {}, s.sceneOwner, *s.compiledPackages);
    }
    catch (const std::exception &e)
    {
        h.model.reset();
        h.error = e.what();
    }
    apply_points();
}
void take_weapon()
{
    auto &h = held();
    h.guid = 0;
    h.model.reset();
    h.from.reset();
    h.error.clear();
    place_weapon();
}
void hold_weapon(const Held::Model &m)
{
    auto &h = held();
    h.guid = m.asset->guid;
    h.from = h.set;
    h.error.clear();
    h.job = std::async(std::launch::async, [set = h.set, package = m.package, asset = m.asset] {
        return std::shared_ptr<const ModelPreview>(std::make_shared<ModelPreview>(preview_model(*package, *asset)));
    });
}
void poll_weapon()
{
    auto &h = held();
    if (!h.job.valid() || h.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try
    {
        h.model = h.job.get();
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
    catch (const std::exception &e)
    {
        h.guid = 0;
        h.error = e.what();
    }
}
void weapon_tiles(Column &c)
{
    auto &h = held();
    const float u = sc(), gap = 8 * u;
    const auto q = lower(h.filter);
    std::vector<const Held::Model *> shown;
    for (const auto &m : h.models)
        if (q.empty() || m.key.find(q) != std::string::npos)
            shown.push_back(&m);
    if (h.models.empty())
        c.lines("The loaded packages have no models. Open one with weapons in File, Packages.");
    else if (shown.empty())
        c.lines("No model has this name.");
    const int columns = std::max(1, int((c.w + gap) / (150 * u)));
    const float w = (c.w - gap * float(columns - 1)) / float(columns), picture = w * .62f, tall = picture + 30 * u;
    const int rows = (int(shown.size()) + columns - 1) / columns;
    ImGui::SetCursorScreenPos(c.p);
    ImGui::BeginChild("models", {c.w + 12 * u, std::min(float(rows), 3.4f) * (tall + gap)}, 0, ImGuiWindowFlags_NoBackground);
    ImGuiListClipper clip;
    clip.Begin(rows, tall + gap);
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
        {
            const ImVec2 line = ImGui::GetCursorScreenPos();
            for (int k = 0; k < columns && row * columns + k < int(shown.size()); ++k)
            {
                const auto &m = *shown[std::size_t(row * columns + k)];
                const ImVec2 a{line.x + float(k) * (w + gap), line.y}, b{a.x + w, a.y + tall};
                ImGui::PushID(m.asset);
                if (area(m.name.c_str(), a, b))
                    hold_weapon(m);
                const bool on = h.guid == m.asset->guid, over = hovered();
                fill(a, b, on ? kSelected : over ? kRowHover : kField, 5 * u);
                MaterialPreviewRequest request;
                request.package_set = h.set;
                request.model_package = m.package;
                request.model_asset = m.asset;
                request.transparent = true;
                const auto thumb = material_preview_thumb(request, unsigned(std::ceil(w)));
                if (thumb.ready)
                {
                    const float cut = (1 - picture / w) * .5f;
                    dl()->AddImage(thumb.texture, a, {b.x, a.y + picture}, {0, cut}, {1, 1 - cut});
                }
                if (on)
                    dl()->AddRect(a, b, kAccent, 5 * u, 0, 2 * u);
                text_within(body(16), {a.x + 8 * u, a.y + picture}, 28 * u, b.x - 8 * u, kText, m.name);
                tip(m.asset->name.c_str());
                ImGui::PopID();
            }
            ImGui::SetCursorScreenPos({line.x, line.y + tall + gap});
            ImGui::Dummy({});
        }
    clip.End();
    ImGui::EndChild();
    c.p.y += std::min(float(rows), 3.4f) * (tall + gap) + 8 * u;
}
void weapon_sheet(const State &st)
{
    auto &s = ui();
    auto &h = held();
    if (const auto set = active_packages(st); h.set != set)
    {
        h.set = set;
        h.models.clear();
        for (const auto &p : *set)
            for (const auto &a : p.assets)
                if (a.type == "mdl_")
                    h.models.push_back({&p, &a, path_text(path_utf8(a.name).stem()), lower(a.name)});
        std::ranges::sort(h.models, {}, &Held::Model::name);
    }
    {
        Sheet c;
        if (!s.scene)
            c->lines("The preview is not running.");
        else
        {
            input("##weapons", "Search weapons and other models", &h.filter, c->p, c->w, false, true);
            c->space(46);
            weapon_tiles(*c);
            if (h.job.valid())
                c->lines("Loading the model");
            if (!h.error.empty())
                c->note("The model could not be shown", h.error, kErr);
            if (h.model)
            {
                std::vector<Cell> cells(1);
                cells[0].label = "Plays at";
                cells[0].tooltip = [] { tip("The place on the model that carries control point 0"); };
                cells[0].draw = [&](ImVec2 at, float w) {
                    value_list("##place", h.at.empty() ? "The model has no places" : h.at, at, w, [&] {
                        for (const auto &a : h.model->attachments)
                            if (ImGui::Selectable(a.name.c_str(), a.name == h.at))
                            {
                                h.at = a.name;
                                apply_points();
                            }
                    });
                };
                plate_cells(*c, cells);
            }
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

// ---- control points --------------------------------------------------------------------------------------------------
// The points an operator reads, by the settings that hold a point's number.
void each_point(const EfctOperator &op, const std::function<void(int)> &use)
{
    const auto it = plain_help().points.find(op.name);
    if (it == plain_help().points.end())
        return;
    for (const auto at : it->second.numbers)
        if (std::size_t(at) + 4 <= op.payload.size())
            if (const int n = payload_at<std::int32_t>(op, int(at)); n >= 0)
                use(n);
}
// Where a point is now.
std::array<float, 3> point_place(int index)
{
    if (PreviewMatrix m; index == 0 && weapon_place(m))
        return {m[3], m[7], m[11]};
    const auto it = ui().points.find(index);
    return it == ui().points.end() ? std::array<float, 3>{} : it->second;
}
void move_point(int index, const std::array<float, 3> &to)
{
    auto &s = ui();
    if (!std::ranges::all_of(to, [](float v) { return std::isfinite(v); }))
        return;
    s.points[index] = to;
    apply_points();
}
constexpr ImU32 kAxisColors[3] = {IM_COL32(226, 80, 63, 255), IM_COL32(156, 204, 60, 255), IM_COL32(77, 141, 255, 255)};
constexpr const char *kAxisNames[3] = {"X", "Y", "Z"};
// The point over the preview: the ball moves it level with the ground, an axis moves it along itself.
void point_overlay(const ImRect &canvas)
{
    auto &s = ui();
    if (s.dock != "Control points" || !s.scene || !s.sceneReady)
        return;
    const float u = sc();
    const auto at = point_place(s.point);
    const std::array<float, 2> corner{canvas.Min.x, canvas.Min.y};
    std::array<float, 2> p{}, q{};
    if (!project_scene_point(s.scene, corner, at, p))
        return;
    const bool fixed = held().model && s.point == 0; // the weapon carries it
    std::array<ImVec2, 3> per{}; // pixels for 1 unit along each axis
    float longest = 0;
    for (std::size_t i = 0; i < 3; ++i)
    {
        auto to = at;
        to[i] += 1;
        if (project_scene_point(s.scene, corner, to, q))
            per[i] = {q[0] - p[0], q[1] - p[1]};
        longest = std::max(longest, std::hypot(per[i].x, per[i].y));
    }
    if (longest <= 0)
        return;
    ImGui::PushClipRect(canvas.Min, canvas.Max, true);
    const float units = 96 * u / longest;
    const ImVec2 mouse = ImGui::GetIO().MouseDelta;
    for (std::size_t i = 0; i < 3; ++i)
    {
        const ImVec2 tip_{p[0] + per[i].x * units, p[1] + per[i].y * units};
        const float square = per[i].x * per[i].x + per[i].y * per[i].y;
        bool hot = false;
        if (!fixed && square > 0)
        {
            area(kAxisNames[i], {tip_.x - 14 * u, tip_.y - 14 * u}, {tip_.x + 14 * u, tip_.y + 14 * u});
            hot = hovered() || ImGui::IsItemActive();
            if (ImGui::IsItemActive() && (mouse.x || mouse.y))
            {
                auto to = at;
                to[i] += (mouse.x * per[i].x + mouse.y * per[i].y) / square;
                move_point(s.point, to);
            }
        }
        dl()->AddLine({p[0], p[1]}, tip_, kAxisColors[i], (hot ? 5 : 3.5f) * u);
        const auto t = semi(18);
        const float w = width(t, kAxisNames[i]);
        for (const float o : {1.5f, 0.f})
            text(t, {tip_.x - w * .5f + o * u, tip_.y - 24 * u + o * u}, 24 * u, o ? kStage : kWhite, kAxisNames[i]);
    }
    bool hot = false;
    if (!fixed)
    {
        area("ball", {p[0] - 14 * u, p[1] - 14 * u}, {p[0] + 14 * u, p[1] + 14 * u});
        RSR_TUT_TARGET("reignite.point");
        hot = hovered() || ImGui::IsItemActive();
        if (ImGui::IsItemActive() && (mouse.x || mouse.y))
            if (std::array<float, 3> to{}; unproject_scene_point(s.scene, corner, {p[0] + mouse.x, p[1] + mouse.y}, at[2], to))
                move_point(s.point, to);
    }
    dl()->AddCircleFilled({p[0], p[1]}, (hot ? 12 : 10.5f) * u, kStage);
    dl()->AddCircleFilled({p[0], p[1]}, (hot ? 9 : 7.5f) * u, kWhite);
    text(semi(18), {p[0] + 14 * u, p[1] + 4 * u}, 24 * u, kWhite, std::to_string(s.point));
    ImGui::PopClipRect();
}
void points_sheet(const State &st)
{
    auto &s = ui();
    auto *d = current();
    {
        Sheet c;
        const float u = sc();
        std::map<int, std::size_t> readers{{0, 0}};
        for (const auto &[index, at] : s.points)
            readers[index];
        if (d)
            for (const auto &el : d->def.elements)
                for (const auto &group : el.groups)
                    for (const auto &op : group)
                    {
                        std::set<int> seen;
                        each_point(op, [&](int n) { seen.insert(n); });
                        for (const int n : seen)
                            ++readers[n];
                    }
        if (!readers.contains(s.point))
            s.point = 0;
        const auto name = [](int n) { return "Point " + std::to_string(n) + (n ? "" : ", where the effect is"); };
        std::vector<Cell> cells(1);
        cells[0].label = "Control point";
        cells[0].draw = [&](ImVec2 at, float w) {
            value_list("##point", "Point " + std::to_string(s.point), at, w, [&] {
                for (const auto &[n, count] : readers)
                    if (ImGui::Selectable((name(n) + (count ? ", " + counted(count, "operator", "operators") : "")).c_str(),
                                          n == s.point))
                        s.point = n;
            });
        };
        plate_cells(*c, cells);
        const bool fixed = held().model && s.point == 0;
        auto at = point_place(s.point);
        const float gap = 8 * u, w = (c->w - 2 * gap) / 3;
        ImGui::BeginDisabled(fixed);
        for (std::size_t i = 0; i < 3; ++i)
        {
            const ImVec2 a{c->p.x + float(i) * (w + gap), c->p.y + 6 * u};
            fill(a, {a.x + w, a.y + 36 * u}, kField, 4 * u);
            text(semi(18), {a.x + 10 * u, a.y}, 36 * u, kAxisColors[i], kAxisNames[i]);
            if (drag_text(kAxisNames[i], format("%.2f", at[i]), {a.x + 30 * u, a.y}, w - 38 * u, 36 * u, body(18), kText,
                          [&](const char *id) { return ImGui::DragFloat(id, &at[i], .25f, 0, 0, "%.2f"); }))
                move_point(s.point, at);
        }
        ImGui::EndDisabled();
        c->space(50);
        c->lines(fixed ? "The weapon carries this point. Choose the place in Weapon."
                       : "Drag the point in the preview or type its place.",
                 kDim, 16);
        c->heading("Read by", "");
        std::size_t total = 0;
        const auto set = active_packages(st);
        const auto &looks = element_looks();
        for (int e = 0; d && e < int(d->def.elements.size()); ++e)
        {
            auto &el = d->def.elements[std::size_t(e)];
            struct Reader
            {
                int g, o;
            };
            std::vector<Reader> list;
            for (int g : displayGroups)
                for (int o = 0; o < int(el.groups[std::size_t(g)].size()); ++o)
                {
                    const auto &op = el.groups[std::size_t(g)][std::size_t(o)];
                    const auto use = plain_help().points.find(op.name);
                    if (use == plain_help().points.end())
                        continue;
                    // An operator without a number of its own names its points in words; it stands with point 0.
                    bool any = false, here = false;
                    each_point(op, [&](int n) {
                        any = true;
                        here |= n == s.point;
                    });
                    if (here || (!any && s.point == 0))
                        list.push_back({g, o});
                }
            if (list.empty())
                continue;
            total += list.size();
            ImGui::PushID(e);
            element_picture(set, el, std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : kText, c->p,
                            {c->p.x + 32 * u, c->p.y + 32 * u});
            const float left = c->p.x, wide = c->w;
            c->p.x += 40 * u;
            c->w -= 40 * u;
            const bool open = fold(*c, "readers", el.name, counted(list.size(), "operator", "operators"));
            c->p.x = left;
            c->w = wide;
            for (const auto &[g, o] : list)
            {
                if (!open)
                    break;
                auto &op = el.groups[std::size_t(g)][std::size_t(o)];
                const auto &use = plain_help().points.at(op.name);
                ImGui::PushID(g);
                ImGui::PushID(o);
                if (c->line("op", {op.name, "", kGroupColors[g]}))
                {
                    s.sel = {s.sel.doc, e, g, o, -1};
                    s.propTab = PropOperator;
                    s.dock.clear();
                    s.showProperties = true;
                    s.maximized = false;
                }
                if (const auto *help = op_help(op.name))
                    c->lines(*help, kDim, 16);
                if (!use.use.empty())
                    c->lines(use.use, kDim, 16);
                std::vector<Cell> values;
                if (const auto *os = op_schema(op, g))
                    for (const auto &f : os->fields)
                        if (std::ranges::count(use.settings, f.offset) && std::size_t(f.offset) + f.size <= op.payload.size())
                            values.push_back(field_cell(
                                f, [&f, &op] { return ee::read_field(f, op); },
                                [&f, &op](const ee::Value &v) { ee::write_field(f, op, v); }, std::nullopt, &op.payload,
                                op.name + ": ", nullptr, c->w));
                plate_cells(*c, values);
                c->space(10);
                ImGui::PopID();
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        if (!total)
            c->lines("No operator of this effect reads this point.");
    }
    if (action_bar({{"Reset point", s.points.contains(s.point), false}}) == 0)
    {
        s.points.erase(s.point);
        apply_points();
    }
}
