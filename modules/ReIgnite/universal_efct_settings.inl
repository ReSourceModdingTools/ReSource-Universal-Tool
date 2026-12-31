// The settings of what is selected: the main ones of an element in Amount, Look and Motion, its operators, 1 operator
// with its curve, the search, and the pages behind them. Included by universal_efct_sheets.inl.

// ---- building blocks -------------------------------------------------------------------------------------------------
void show_page(int page)
{
    auto &s = ui();
    s.showProperties = true;
    s.dock.clear();
    if (page == PropOperator && s.propTab != PropOperator)
        s.propBack = s.propTab;
    s.propTab = page;
    s.curvePoint = -1;
}
// Row that leads to another page.
bool go_row(Column &c, const char *id, const std::string &label, const std::string &right, const char *hint = nullptr)
{
    const float u = sc();
    const ImVec2 a = c.p, b{a.x + c.w, a.y + 44 * u};
    const bool hit = area(id, a, b);
    RSR_TUT_TARGET_N("reignite.go.", id);
    if (hovered())
        fill(a, b, kRow, 4 * u);
    tip(hint);
    fill({a.x, b.y - u}, b, kLine);
    const auto side = body(16);
    const float rw = right.empty() ? 0 : std::min(width(side, right) + u, c.w * .62f), end = b.x - 26 * u;
    text_within(body(18), {a.x + 4 * u, a.y}, 44 * u, end - rw - 8 * u, kText, label);
    if (rw > 0)
        text_within(side, {end - rw, a.y}, 44 * u, end, kDim, right);
    kit::draw_icon(dl(), kit::Icon::ChevronRight, {b.x - 12 * u, a.y + 22 * u}, 12 * u, kDim);
    c.p.y = b.y;
    return hit;
}
bool icon_button(const char *id, kit::Icon icon, ImVec2 a, const char *hint, bool enabled = true, float side = 32)
{
    ButtonLook look = kBareButton;
    look.icon = icon;
    const bool hit = push(id, "", a, {side * sc(), side * sc()}, look, enabled);
    tip(hint);
    return hit;
}
// Dropdown in the box of a value.
template <class List> void value_list(const char *id, const std::string &shown, ImVec2 at, float w, List &&list)
{
    const float u = sc();
    FieldStyle style(33, 18);
    ImGui::SetCursorScreenPos({at.x - 8 * u, at.y - 4 * u});
    ImGui::SetNextItemWidth(w + 8 * u);
    if (ImGui::BeginCombo(id, shown.c_str(), ImGuiComboFlags_HeightLarge))
    {
        list();
        ImGui::EndCombo();
    }
}
// Values that show both ends although they are equal, by the data they are in and their place in it.
std::set<std::pair<const void *, std::uint32_t>> &open_ranges()
{
    static std::set<std::pair<const void *, std::uint32_t>> ids;
    return ids;
}
std::optional<ee::Value> field_or_none(const ee::FieldSchema &f, const EfctOperator *op)
{
    if (op)
        try
        {
            return ee::read_field(f, *op);
        }
        catch (const std::exception &)
        {
            return std::nullopt; // no default to compare with
        }
    return std::nullopt;
}
void help_tip(const EfctOperator &op)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) || !ImGui::BeginTooltip())
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
    ImGui::TextUnformatted(op.name.c_str());
    if (const auto *help = op_help(op.name))
        ImGui::TextUnformatted(help->c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
// 1 or 2 values of an operator as "a to b unit". Nothing when the operator does not hold them.
std::optional<Cell> values_cell(EfctOperator &op, const ee::OperatorSchema &os, const std::string &label,
                                const std::vector<std::uint32_t> &places, const std::string &unit,
                                std::optional<double> unused, bool both)
{
    std::vector<const ee::FieldSchema *> fields;
    for (const auto at : places)
    {
        const auto *f = field_at(os, at);
        if (!f || std::size_t(f->offset) + f->size > op.payload.size())
            return std::nullopt;
        fields.push_back(f);
    }
    if (fields.empty())
        return std::nullopt;
    const EfctOperator *fallback = default_operator(os);
    const std::string prefix = op.name + ": ";
    std::vector<ee::Value> values;
    bool changed = false;
    for (const auto *f : fields)
    {
        const auto v = field_or_none(*f, &op), was = field_or_none(*f, fallback);
        if (!v)
            return std::nullopt;
        changed = changed || (was && !same_value(*v, *was));
        values.push_back(*v);
    }
    const auto writer = [&op](const ee::FieldSchema &f) -> FieldWrite {
        return [&f, &op](const ee::Value &v) { ee::write_field(f, op, v); };
    };
    const auto kind = fields[0]->kind;
    const bool vectors = kind == ee::FieldKind::Vec3 || kind == ee::FieldKind::Vec4;
    const bool colours = kind == ee::FieldKind::Rgba8;
    const std::pair<const void *, std::uint32_t> range{&op.payload, fields[0]->offset};
    const bool off = unused && fields.size() > 1 && values[0].f[0] == *unused;
    // Equal ends are 1 value; changing it changes both.
    const bool single = fields.size() == 1 ||
                        (!both && !vectors && !colours && !open_ranges().contains(range) && (off || same_value(values[0], values[1])));
    Cell cell;
    cell.label = label;
    cell.tooltip = [&op] { help_tip(op); };
    cell.changed = changed;
    if (changed && fallback)
        cell.reset = [fields, &op, fallback, prefix] {
            try
            {
                for (const auto *f : fields)
                    ee::write_field(*f, op, ee::read_field(*f, *fallback));
                commit(prefix + "Reset " + fields[0]->name);
            }
            catch (const std::exception &x)
            {
                ui().error = x.what();
            }
        };
    if (fields.size() > 1 && !vectors && !colours && !both)
        cell.menu = [range, single] {
            if (single && ImGui::MenuItem("Make it a range"))
                open_ranges().insert(range);
        };
    cell.copy = [values] {
        std::string out;
        for (const auto &v : values)
            out += (out.empty() ? "" : " ") + value_to_text(v);
        return out;
    };
    const auto fill_all = [fields, values, &op, single, off, prefix](const ee::Value &v) {
        for (std::size_t i = off ? 1 : 0; i < fields.size(); ++i)
            if (single || i == 0)
            {
                auto next = v;
                next.kind = values[i].kind;
                ee::write_field(*fields[i], op, next);
            }
    };
    cell.paste = [fields, values, &op, fill_all, single, prefix, label](const std::string &words) {
        try
        {
            auto v = values[0];
            if (value_from_text(words, v) && single)
                fill_all(v);
            else
            {
                std::istringstream in(words);
                std::vector<std::string> parts{std::istream_iterator<std::string>(in), {}};
                if (parts.empty() || parts.size() % fields.size())
                    throw Error("The copied text is not a value for " + label + ".");
                const auto each = parts.size() / fields.size();
                std::vector<ee::Value> next = values;
                for (std::size_t i = 0; i < fields.size(); ++i)
                {
                    std::string piece;
                    for (std::size_t k = 0; k < each; ++k)
                        piece += parts[i * each + k] + " ";
                    if (!value_from_text(piece, next[i]))
                        throw Error("The copied text is not a value for " + label + ".");
                }
                for (std::size_t i = 0; i < fields.size(); ++i)
                    ee::write_field(*fields[i], op, next[i]);
            }
            commit(prefix + "Edit " + fields[0]->name);
        }
        catch (const std::exception &x)
        {
            ui().error = x.what();
        }
    };
    if (vectors)
        cell.height = 40.f * float(fields.size());
    for (const auto *f : fields)
        if (picker_open(*f, &op.payload))
            cell.height = 40 + 250;
    cell.draw = [=, &op](ImVec2 at, float w) {
        const float u = sc();
        const auto one = [&](std::size_t i, ImVec2 p, float room, const FieldWrite &write) {
            field_value(*fields[i], values[i], write, prefix, &op.payload, nullptr, p, room, colours && fields.size() > 1);
        };
        if (vectors)
        {
            for (std::size_t i = 0; i < fields.size(); ++i)
                one(i, {at.x, at.y + 40 * u * float(i)}, w, writer(*fields[i]));
            return;
        }
        if (colours)
        {
            for (std::size_t i = 0; i < fields.size(); ++i)
                one(i, {at.x + 58 * u * float(i), at.y}, w - 58 * u * float(i), writer(*fields[i]));
            return;
        }
        const auto dim = body(16);
        const float unitW = unit.empty() || kind == ee::FieldKind::Bool ? 0 : width(dim, unit) + 10 * u;
        if (single)
        {
            const std::size_t i = off ? 1 : 0;
            const float room = kind == ee::FieldKind::Bool ? w : std::min(w - unitW, 120 * u);
            one(i, at, room, fields.size() == 1 ? writer(*fields[0]) : FieldWrite(fill_all));
            if (unitW > 0)
                text(dim, {at.x + room + 8 * u, at.y}, 25 * u, kDim, unit);
            return;
        }
        const float to = 38 * u, room = std::max(30 * u, std::min((w - unitW - to) * .5f, 96 * u));
        one(0, at, room, writer(*fields[0]));
        text(dim, {at.x + room + (to - 8 * u - width(dim, "to")) * .5f, at.y}, 25 * u, kDim, "to");
        one(1, {at.x + room + to, at.y}, room, writer(*fields[1]));
        if (unitW > 0)
            text(dim, {at.x + room * 2 + to + 8 * u, at.y}, 25 * u, kDim, unit);
    };
    return cell;
}
// A number that stands for a named choice: which attribute it drives, or how.
Cell choice_cell(EfctOperator &op, int g, const ee::FieldSchema &f, const OperatorLayout &l, const std::string &label)
{
    std::vector<std::pair<int, std::string>> all;
    if (const auto it = l.choices.find(f.offset); it != l.choices.end())
        for (std::size_t i = 0; i < it->second.size(); ++i)
            all.emplace_back(int(i), it->second[i]);
    else if (const auto kind = l.values.find(f.offset); kind != l.values.end())
        for (const auto &a : settings_layout().attributes)
            if (kind->second == "any" || (kind->second == "vector") == a.vector)
                all.emplace_back(a.id, a.name);
    Cell cell;
    cell.label = label;
    cell.tooltip = [&op] { help_tip(op); };
    const int now = payload_at<std::int32_t>(op, int(f.offset));
    const auto set = [&op, &f](int v, const char *what) {
        payload_set<std::int32_t>(op, int(f.offset), v);
        commit(op.name + ": " + what + f.name);
    };
    const auto *os = op_schema(op, g);
    if (const auto was = field_or_none(f, os ? default_operator(*os) : nullptr); was && int(was->f[0]) != now)
    {
        cell.changed = true;
        cell.reset = [set, back = int(was->f[0])] { set(back, "Reset "); };
    }
    cell.draw = [=, &op, &f](ImVec2 at, float w) {
        std::string shown = format("%d", now);
        for (const auto &[v, name] : all)
            if (v == now)
                shown = name;
        value_list("##choice", shown, at, w, [&] {
            for (const auto &[v, name] : all)
                if (ImGui::Selectable(name.c_str(), v == now) && v != now)
                    set(v, "Edit ");
        });
        RSR_TUT_TARGET_N("reignite.field.", f.name);
    };
    return cell;
}

// ---- curves ----------------------------------------------------------------------------------------------------------
ImU32 curve_colour(std::uint32_t part, std::uint32_t parts)
{
    static const ImU32 colours[] = {rgb(0xee6a5d), rgb(0x4fc383), rgb(0x5aa0e8)};
    return parts == 1 ? kAccent : colours[part % std::size(colours)];
}
ImVec2 curve_place(ImVec2 a, ImVec2 b, float life, float value)
{
    return {a.x + (b.x - a.x) * std::clamp(life, 0.f, 1.f), b.y - (b.y - a.y) * std::clamp(value, 0.f, 1.f)};
}
void draw_curve(const std::vector<CurvePoint> &points, std::uint32_t parts, ImVec2 a, ImVec2 b, float thick)
{
    if (points.empty())
        return;
    for (std::uint32_t k = 0; k < parts; ++k)
    {
        std::vector<ImVec2> line{curve_place(a, b, 0, points.front().value[k])};
        for (const auto &p : points)
            line.push_back(curve_place(a, b, p.life, p.value[k]));
        line.push_back(curve_place(a, b, 1, points.back().value[k]));
        if (parts == 1)
            for (std::size_t i = 1; i < line.size(); ++i)
                dl()->AddQuadFilled(line[i - 1], line[i], {line[i].x, b.y}, {line[i - 1].x, b.y}, kit::with_alpha(kAccent, .16f));
        dl()->AddPolyline(line.data(), int(line.size()), curve_colour(k, parts), 0, thick);
    }
}
// How long a particle of the element lives, halfway between its least and most. 0 when no operator says it.
double element_lifetime(const EfctElement &el)
{
    for (int g = 0; g < kGroups; ++g)
        for (const auto &op : el.groups[std::size_t(g)])
            if (const auto *l = layout_of(op, g))
                for (const auto &r : l->rows)
                {
                    const auto *driven = attribute_at(op, l->by);
                    if ((r.drives >= 0 ? r.drives : driven ? driven->id : -1) != 1 || r.at.empty())
                        continue;
                    double sum = 0;
                    for (const auto at : r.at)
                        sum += payload_at<float>(op, int(at));
                    return sum / double(r.at.size());
                }
    return 0;
}
void curve_editor(Column &c, EfctOperator &op, const CurvePlace &place, double age)
{
    auto &s = ui();
    const float u = sc();
    auto points = curve_points(op, place);
    if (points.empty())
        return;
    if (s.curvePoint >= int(points.size()))
        s.curvePoint = -1;
    const std::string edit = op.name + ": Edit curve";
    const auto *driven = attribute_at(op, place.by);
    const ImVec2 box = c.p, end{c.p.x + c.w, c.p.y + 214 * u}, a{box.x + 26 * u, box.y + 14 * u}, b{end.x - 14 * u, end.y - 14 * u};
    fill(box, end, rgb(0x17191d), 5 * u);
    for (int i = 0; i <= 4; ++i)
    {
        const float x = a.x + (b.x - a.x) * float(i) / 4, y = a.y + (b.y - a.y) * float(i) / 4;
        dl()->AddLine({x, a.y}, {x, b.y}, kRow);
        dl()->AddLine({a.x, y}, {b.x, y}, kRow);
    }
    text(body(16), {box.x + 9 * u, a.y - 10 * u}, 20 * u, kDim, "1");
    text(body(16), {box.x + 9 * u, b.y - 10 * u}, 20 * u, kDim, "0");
    area("curve", box, end);
    RSR_TUT_TARGET("reignite.curve");
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto away = [&](ImVec2 p) { return std::hypot(p.x - mouse.x, p.y - mouse.y); };
    static bool moved = false;
    bool changed = false;
    if (ImGui::IsItemActivated())
    {
        moved = false;
        s.curvePoint = -1;
        float best = 14 * u;
        for (int i = 0; i < int(points.size()); ++i)
            for (std::uint32_t k = 0; k < place.parts; ++k)
                if (const float d = away(curve_place(a, b, points[std::size_t(i)].life, points[std::size_t(i)].value[k])); d < best)
                {
                    best = d;
                    s.curvePoint = i;
                    s.curvePart = int(k);
                }
        const float life = std::clamp((mouse.x - a.x) / std::max(1.f, b.x - a.x), 0.f, 1.f);
        if (s.curvePoint < 0 && points.size() < place.points && life > 0)
        {
            int part = -1;
            for (std::uint32_t k = 0; k < place.parts; ++k)
                if (const float d = std::fabs(curve_place(a, b, life, curve_value(points, life, k)).y - mouse.y); d < best)
                {
                    best = d;
                    part = int(k);
                }
            if (part >= 0)
            {
                CurvePoint next;
                next.life = life;
                for (std::uint32_t k = 0; k < place.parts; ++k)
                    next.value[k] = curve_value(points, life, k);
                const auto at = std::find_if(points.begin(), points.end(), [&](const CurvePoint &p) { return p.life > life; });
                s.curvePoint = int(at - points.begin());
                s.curvePart = part;
                points.insert(at, next);
                changed = moved = true;
            }
        }
    }
    // The first point may stand at 0; every later one keeps its place between its neighbours.
    const auto least = [&](int i) { return i > 0 ? std::max(points[std::size_t(i) - 1].life, .001f) : 0.f; };
    const auto most = [&](int i) { return i + 1 < int(points.size()) ? points[std::size_t(i) + 1].life : 1.f; };
    if (ImGui::IsItemActive() && s.curvePoint >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2 * u))
    {
        auto &p = points[std::size_t(s.curvePoint)];
        p.life = std::clamp((mouse.x - a.x) / std::max(1.f, b.x - a.x), least(s.curvePoint), most(s.curvePoint));
        p.value[s.curvePart] = std::clamp((b.y - mouse.y) / std::max(1.f, b.y - a.y), 0.f, 1.f);
        changed = moved = true;
    }
    const bool dropped = ImGui::IsItemDeactivated() && moved;
    draw_curve(points, place.parts, a, b, 2 * u);
    if (age >= 0 && age <= 1)
        for (float y = a.y; y < b.y; y += 8 * u)
            dl()->AddLine({a.x + (b.x - a.x) * float(age), y}, {a.x + (b.x - a.x) * float(age), std::min(b.y, y + 4 * u)}, rgb(0xffc46a),
                          1.5f * u);
    for (int i = 0; i < int(points.size()); ++i)
        for (std::uint32_t k = 0; k < place.parts; ++k)
        {
            const auto p = curve_place(a, b, points[std::size_t(i)].life, points[std::size_t(i)].value[k]);
            const bool on = i == s.curvePoint && int(k) == s.curvePart;
            dl()->AddCircleFilled(p, (on ? 7 : 5) * u, on ? kAccent : curve_colour(k, place.parts));
            if (on)
                dl()->AddCircle(p, 8 * u, kWhite, 0, 2 * u);
        }
    c.p.y = end.y + 4 * u;
    text(body(16), {a.x, c.p.y}, 22 * u, kDim, "start of life");
    text_right(body(16), b.x, c.p.y, 22 * u, kDim, "end");
    c.p.y += 28 * u;
    if (s.curvePoint >= 0)
    {
        auto &p = points[std::size_t(s.curvePoint)];
        float x = c.p.x;
        const auto number = [&](const char *id, const char *name, float *v, float low, float high) {
            text(body(18), {x, c.p.y}, 36 * u, kText, name);
            x += width(body(18), name) + 16 * u;
            const float w = 62 * u;
            value_box({x, c.p.y + 6 * u}, w);
            changed |= drag_text(id, format("%.3g", *v), {x, c.p.y + 6 * u}, w - 6 * u, 25 * u, body(18), kText, [&](const char *drag) {
                return ImGui::DragFloat(drag, v, .005f, low, high, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            });
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                set_curve_points(op, place, points);
                commit(edit);
            }
            x += w + 14 * u;
        };
        number("##life", "Life", &p.life, least(s.curvePoint), most(s.curvePoint));
        const bool colour = driven && driven->id == 6;
        const char *names[] = {colour ? "R" : "X", colour ? "G" : "Y", colour ? "B" : "Z"};
        const char *ids[] = {"##v0", "##v1", "##v2"};
        for (std::uint32_t k = 0; k < place.parts; ++k)
        {
            if (place.parts > 1 && k == 0)
            {
                x = c.p.x;
                c.p.y += 38 * u;
            }
            number(ids[k], place.parts == 1 ? "Value" : names[k], &p.value[k], 0, 1);
        }
        if (icon_button("delete-point", kit::Icon::Trash, {c.p.x + c.w - 34 * u, c.p.y + 2 * u},
                        points.size() > 1 ? "Delete this point" : "A curve needs at least 1 point", points.size() > 1))
        {
            points.erase(points.begin() + s.curvePoint);
            s.curvePoint = -1;
            set_curve_points(op, place, points);
            commit(edit);
            changed = false;
        }
        c.p.y += 42 * u;
    }
    else
        c.lines(points.size() < place.points ? "Click the line to add a point."
                                             : format("The game reads at most %u points, and all are used.", place.points),
                kDim, 16);
    if (changed)
    {
        set_curve_points(op, place, points);
        live_change(edit);
    }
    if (dropped)
        commit(edit);
}

// ---- cells of an element ---------------------------------------------------------------------------------------------
void element_edited(int d, int e, const char *label)
{
    try
    {
        ee::sync_header(ui().docs[std::size_t(d)].def.elements[std::size_t(e)]);
    }
    catch (const std::exception &x)
    {
        ui().error = x.what();
    }
    commit(d, std::string("Edit element ") + label);
}
// Particle materials of the loaded packages, read in the background once per set.
const std::vector<std::string> *material_names(const PackageSet &set)
{
    static const void *of = nullptr;
    static std::future<std::vector<std::string>> reading;
    static std::vector<std::string> names;
    if (reading.valid())
    {
        if (reading.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        try
        {
            names = reading.get();
        }
        catch (const std::exception &x)
        {
            names.clear();
            ui().error = std::string("The materials of the packages could not be listed. ") + x.what();
        }
    }
    if (of != set.get())
    {
        of = set.get();
        names.clear();
        if (set)
        {
            reading = std::async(std::launch::async, [set] { return efct_material_names(*set); });
            return nullptr;
        }
    }
    return &names;
}
Cell name_cell(int d, int e)
{
    Cell cell;
    cell.label = "Name";
    cell.draw = [d, e](ImVec2 at, float w) {
        auto &el = ui().docs[std::size_t(d)].def.elements[std::size_t(e)];
        if (cell_input(at, w, [&] { return ImGui::InputText("##name", &el.name); }))
            live_change("Edit Name");
        RSR_TUT_TARGET_N("reignite.element.", "Name");
        if (ImGui::IsItemDeactivatedAfterEdit())
            element_edited(d, e, "Name");
    };
    return cell;
}
Cell material_cell(const PackageSet &set, int d, int e)
{
    Cell cell;
    cell.label = "Material";
    cell.wide = true;
    cell.draw = [set, d, e](ImVec2 at, float w) {
        const float u = sc();
        auto &el = ui().docs[std::size_t(d)].def.elements[std::size_t(e)];
        if (cell_input(at, w - 38 * u, [&] { return ImGui::InputText("##material", &el.material); }))
            live_change("Edit Material");
        RSR_TUT_TARGET_N("reignite.element.", "Material");
        if (ImGui::IsItemDeactivatedAfterEdit())
            element_edited(d, e, "Material");
        if (icon_button("materials", kit::Icon::ChevronDown, {at.x + w - 34 * u, at.y - 4 * u}, "Materials of the loaded packages"))
            ImGui::OpenPopup("material-list");
        ImGui::SetNextWindowSize({460 * u, 420 * u});
        if (!ImGui::BeginPopup("material-list"))
            return;
        static std::string filter;
        if (ImGui::IsWindowAppearing())
        {
            filter.clear();
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##find", "Search materials", &filter);
        const auto *names = material_names(set);
        if (!names)
            ImGui::TextDisabled("Reading the packages");
        else if (names->empty())
            ImGui::TextDisabled("No loaded package has a particle material. Load one in File, Packages.");
        else
        {
            std::vector<const std::string *> shown;
            for (const auto &n : *names)
                if (filter.empty() || matches(n, filter))
                    shown.push_back(&n);
            ImGui::BeginChild("names");
            ImGuiListClipper clip;
            clip.Begin(int(shown.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                    if (ImGui::Selectable(shown[std::size_t(i)]->c_str(), *shown[std::size_t(i)] == el.material))
                    {
                        el.material = *shown[std::size_t(i)];
                        element_edited(d, e, "Material");
                        ImGui::ClosePopupsOverWindow(ImGui::GetCurrentWindow()->ParentWindow, false);
                    }
            ImGui::EndChild();
        }
        ImGui::EndPopup();
    };
    return cell;
}
Cell max_particles_cell(int d, int e)
{
    Cell cell;
    cell.label = "Max particles";
    cell.draw = [d, e](ImVec2 at, float w) {
        auto &el = ui().docs[std::size_t(d)].def.elements[std::size_t(e)];
        const float room = std::min(w, 120 * sc());
        value_box(at, room);
        if (drag_text("##max", grouped(std::size_t(el.maximum_particles)), at, room - 6 * sc(), 25 * sc(), body(18), kText,
                      [&](const char *id) {
                          // A signed 32-bit number in the file, so -1 is refused and not a count of 4 billion.
                          const std::int32_t least = 0, most = std::numeric_limits<std::int32_t>::max();
                          return ImGui::DragScalar(id, ImGuiDataType_S32, &el.maximum_particles, 1.f, &least, &most, nullptr,
                                                   ImGuiSliderFlags_AlwaysClamp);
                      }))
            live_change("Edit Max particles");
        RSR_TUT_TARGET_N("reignite.element.", "Max particles");
        if (ImGui::IsItemDeactivatedAfterEdit())
            element_edited(d, e, "Max particles");
    };
    return cell;
}
// The time after which a parent sets this element off, one row for each link to it.
void start_cells(int d, int e, std::vector<Cell> &out)
{
    auto &def = ui().docs[std::size_t(d)].def;
    for (auto &parent : def.elements)
        for (auto &child : parent.children)
            if (int(child.index) == e)
            {
                Cell cell;
                cell.label = "Starts after";
                cell.changed = child.time != 0;
                cell.reset = [&child, d] {
                    child.time = 0;
                    commit(d, "Edit child time");
                };
                cell.tooltip = [&parent] { tip(("The time after " + parent.name + " starts").c_str()); };
                cell.draw = [&child, d](ImVec2 at, float w) {
                    const float u = sc(), room = std::min(w - 24 * u, 120 * u);
                    value_box(at, room);
                    if (drag_text("##start", seconds(child.time), at, room - 6 * u, 25 * u, body(18), kText,
                                  [&](const char *id) { return ImGui::DragFloat(id, &child.time, .01f, 0, 0, "%.3f"); }))
                        live_change("Edit child time");
                    RSR_TUT_TARGET_N("reignite.element.", "Starts after");
                    if (ImGui::IsItemDeactivatedAfterEdit())
                        commit(d, "Edit child time");
                    text(body(16), {at.x + room + 8 * u, at.y}, 25 * u, kDim, "s");
                };
                out.push_back(std::move(cell));
            }
}
struct ElementRows
{
    std::vector<Cell> group[std::size(kSettingGroups)];
};
// The main settings of an element. With words, only those whose name has them.
ElementRows element_rows(const PackageSet &set, int d, int e, const std::string &words = {})
{
    auto &el = ui().docs[std::size_t(d)].def.elements[std::size_t(e)];
    ElementRows out;
    const auto wanted = [&](const std::string &name) { return words.empty() || matches(name, words); };
    if (wanted("Max particles"))
        out.group[0].push_back(max_particles_cell(d, e));
    if (wanted("Material") || wanted(el.material))
        out.group[1].push_back(material_cell(set, d, e));
    std::vector<Cell> curves[std::size(kSettingGroups)];
    for (int g : displayGroups)
        for (int o = 0; o < int(el.groups[std::size_t(g)].size()); ++o)
        {
            auto &op = el.groups[std::size_t(g)][std::size_t(o)];
            const auto *l = layout_of(op, g);
            const auto *os = op_schema(op, g);
            const int to = l && os ? setting_group(op, *l) : -1;
            if (to < 0)
                continue;
            for (const auto &r : l->rows)
            {
                const auto name = row_name(r, op);
                if (!wanted(name))
                    continue;
                if (!r.curve)
                {
                    if (auto cell = values_cell(op, *os, name, r.at, row_unit(r, op), r.unused, false))
                        out.group[to].push_back(std::move(*cell));
                    continue;
                }
                if (!l->curve || !curve_fits(op, *l->curve))
                    continue;
                Cell cell;
                cell.label = name;
                cell.height = 74;
                cell.tooltip = [&op] { help_tip(op); };
                cell.draw = [&op, place = &*l->curve, d, e, g, o](ImVec2 at, float w) {
                    const float u = sc();
                    const ImVec2 a{at.x - 8 * u, at.y - 4 * u}, b{at.x + w, at.y + 58 * u};
                    if (area("curve", a, b))
                    {
                        ui().sel = {d, e, g, o, -1};
                        show_page(PropOperator);
                    }
                    fill(a, b, hovered() ? rgb(0x1d2024) : rgb(0x17191d), 4 * u);
                    tip("Open the curve");
                    RSR_TUT_TARGET_N("reignite.curve.", op.name.c_str());
                    draw_curve(curve_points(op, *place), place->parts, {a.x + 8 * u, a.y + 8 * u}, {b.x - 8 * u, b.y - 8 * u}, 2 * u);
                };
                curves[to].push_back(std::move(cell));
            }
        }
    if (wanted("Starts after"))
        start_cells(d, e, out.group[0]);
    for (std::size_t i = 0; i < std::size(kSettingGroups); ++i)
    {
        auto &rows = out.group[i];
        std::move(curves[i].begin(), curves[i].end(), std::back_inserter(rows));
        // 2 settings of the same name get a number.
        std::map<std::string, int> seen;
        for (auto &cell : rows)
            if (const int n = ++seen[cell.label]; n > 1)
                cell.label += " " + std::to_string(n);
    }
    return out;
}
// Every setting of an operator that has its own field. editable false: what RUT fills in itself.
std::vector<Cell> operator_cells(EfctOperator &op, int g, std::span<const ee::FieldSchema> fields, const Bytes *raw, bool editable,
                                 const std::set<std::uint32_t> &skip, float columnW, const std::string &words = {})
{
    std::vector<Cell> cells;
    const auto *os = op_schema(op, g);
    const auto *l = layout_of(op, g);
    const EfctOperator *fallback = os ? default_operator(*os) : nullptr;
    for (const auto &f : fields)
    {
        if (f.editable != editable || (f.group >= 0 && f.group != g) || f.kind == ee::FieldKind::Pad ||
            std::size_t(f.offset) + f.size > raw->size() || (!f.in_prefix && skip.contains(f.offset)) ||
            (!words.empty() && !matches(plain_name(f.name), words)))
            continue;
        if (l && !f.in_prefix && editable && (l->choices.contains(f.offset) || l->values.contains(f.offset)))
            cells.push_back(choice_cell(op, g, f, *l, plain_name(f.name)));
        else
            cells.push_back(field_cell(
                f, [&f, &op] { return ee::read_field(f, op); }, [&f, &op](const ee::Value &v) { ee::write_field(f, op, v); },
                field_or_none(f, fallback), raw, op.name + ": ", nullptr, columnW));
    }
    return cells;
}

// ---- pages -----------------------------------------------------------------------------------------------------------
std::vector<int> parents_of(const EfctDefinition &def, int e)
{
    std::vector<int> out;
    for (int i = 0; i < int(def.elements.size()); ++i)
        for (const auto &child : def.elements[std::size_t(i)].children)
            if (int(child.index) == e && (out.empty() || out.back() != i))
                out.push_back(i);
    return out;
}
std::string element_place(const EfctDefinition &def, int e)
{
    const auto &el = def.elements[std::size_t(e)];
    const auto parents = parents_of(def, e);
    std::string out;
    if (!el.children.empty())
        out = "Parent of " + counted(el.children.size(), "element", "elements");
    if (!parents.empty())
        out += (out.empty() ? "Child of " : ", child of ") +
               (parents.size() == 1 ? def.elements[std::size_t(parents[0])].name : counted(parents.size(), "element", "elements"));
    const auto &looks = element_looks();
    if (out.empty())
        out = std::size_t(e) < looks.size() && looks[std::size_t(e)].light < 0 ? "No element sets it off" : "Starts with the effect";
    return out;
}
// Title of a page behind the main one. True when the arrow is pressed.
bool page_head(Column &c, const std::string &title, const std::string &sub, float toolsW = 0)
{
    const float u = sc();
    const bool back = icon_button("back", kit::Icon::ChevronLeft, {c.p.x - 6 * u, c.p.y + 6 * u}, "Back", true, 36);
    const float x = c.p.x + 38 * u, right = c.p.x + c.w - toolsW;
    if (sub.empty())
        text_within(saira(21), {x, c.p.y}, 48 * u, right, kText, title);
    else
    {
        text_within(saira(21), {x, c.p.y}, 26 * u, right, kText, title);
        text_within(body(16), {x, c.p.y + 26 * u}, 22 * u, right, kDim, sub);
    }
    c.p.y += 56 * u;
    return back;
}
// Children of an element, each with the time after which it starts.
void child_links(Column &c, int d, int e)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    auto &children = def.elements[std::size_t(e)].children;
    const float u = sc();
    const ImVec2 start = c.p;
    c.heading("Children", children.empty() ? "" : "start after", true);
    int moveA = -1, moveB = -1, erase = -1;
    for (int i = 0; i < int(children.size()); ++i)
    {
        auto &child = children[std::size_t(i)];
        ImGui::PushID(i);
        const bool known = child.index < def.elements.size(), self = int(child.index) == e;
        const ImVec2 a = c.p, b{a.x + c.w, a.y + 40 * u};
        const float more = b.x - 32 * u, time = more - 96 * u;
        if (area("link", a, {time - 12 * u, b.y}) && known)
        {
            s.sel = {d, int(child.index), -1, -1, -1};
            show_page(PropElement);
        }
        const bool over = hovered(), selected = s.sel.child == i;
        const std::string name = known ? def.elements[child.index].name : "(missing element)";
        tip((self ? "This link points at its own element" : known ? "Open " + name : "The element it points at is gone").c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            ImGui::OpenPopup("link-menu");
        if (over || selected)
            fill(a, {time - 12 * u, b.y}, selected ? kSelected : kRow, 4 * u);
        text_within(body(18), {a.x + 4 * u, a.y}, 40 * u, time - 14 * u, known && !self ? kText : kErr, name);
        value_box({time, a.y + 7 * u}, 72 * u);
        if (drag_text("##time", seconds(child.time), {time, a.y + 7 * u}, 66 * u, 25 * u, body(18), kText,
                      [&](const char *id) { return ImGui::DragFloat(id, &child.time, .01f, 0, 0, "%.3f"); }))
            live_change("Edit child time");
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(d, "Edit child time");
        text(body(16), {time + 78 * u, a.y}, 40 * u, kDim, "s");
        if (icon_button("link-more", kit::Icon::More, {more, a.y + 4 * u}, "Point at another element, move or delete"))
            ImGui::OpenPopup("link-menu");
        if (ImGui::BeginPopup("link-menu"))
        {
            if (ImGui::BeginMenu("Points at"))
            {
                for (std::uint32_t t = 0; t < def.elements.size(); ++t)
                {
                    ImGui::PushID(int(t));
                    if (ImGui::MenuItem(def.elements[t].name.c_str(), nullptr, t == child.index))
                    {
                        child.index = t;
                        s.sel.child = i;
                        commit(d, "Set child target");
                    }
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Move up", nullptr, false, i > 0))
                moveA = i, moveB = i - 1;
            if (ImGui::MenuItem("Move down", nullptr, false, i + 1 < int(children.size())))
                moveA = i, moveB = i + 1;
            if (ImGui::MenuItem("Delete link"))
                erase = i;
            ImGui::EndPopup();
        }
        c.p.y = b.y;
        ImGui::PopID();
    }
    ButtonLook plus = kPlainButton;
    plus.icon = kit::Icon::Plus;
    c.space(4);
    if (push("child-add", "Add child link", c.p, {push_width("Add child link", plus), 36 * u}, plus))
        add_child_link(d, e);
    RSR_TUT_TARGET("reignite.child_add");
    c.p.y += 44 * u;
    RSR_TUT_TARGET_RECT("reignite.child_links", start, ImVec2(start.x + c.w, c.p.y));
    if (moveA >= 0)
    {
        move_in(children, moveA, moveB);
        s.sel.child = moveB;
        commit(d, "Reorder child links");
    }
    if (erase >= 0)
    {
        children.erase(children.begin() + erase);
        s.sel.child = -1;
        commit(d, "Delete child link");
    }
}
void element_page(Column &c, const PackageSet &set, int d, int e)
{
    auto &s = ui();
    auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    const bool parent = !el.children.empty();
    if (parent)
        child_links(c, d, e);
    if (!parent || operator_count(el))
    {
        auto rows = element_rows(set, d, e);
        for (std::size_t i = 0; i < std::size(kSettingGroups); ++i)
        {
            if (rows.group[i].empty())
                continue;
            c.heading(kSettingGroups[i], {}, i == 0 && !parent);
            ImGui::PushID(int(i));
            plate_cells(c, rows.group[i]);
            ImGui::PopID();
        }
        if (!operator_count(el))
            c.lines("This element has no operators yet, so it draws nothing. Open All operators to add the first.");
    }
    c.space(12);
    if (go_row(c, "settings", "Element settings", "Bounds, culling, switches"))
        show_page(PropSettings);
    if (parent && go_row(c, "effect", "Whole effect", "Name, control points"))
    {
        s.sel = {d, -1, -1, -1, -1};
        show_page(PropEffect);
    }
}
void element_settings_page(Column &c, int d, int e)
{
    auto &s = ui();
    auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    const float u = sc();
    std::vector<Cell> name{name_cell(d, e)};
    ImGui::PushID("name");
    plate_cells(c, name);
    ImGui::PopID();
    c.space(8);
    const auto *sc_ = schema();
    if (sc_)
    {
        const auto *fallback = default_element();
        static const char *order[] = {"Identity", "Particles", "Bounds & culling", "Rendering", "Simulation", "Flags", "Other"};
        for (const char *section : order)
        {
            std::vector<const ee::FieldSchema *> fields;
            for (const auto &f : sc_->header_fields())
                if (f.editable && f.kind != ee::FieldKind::Pointer && f.kind != ee::FieldKind::Pad &&
                    std::size_t(f.offset) + f.size <= el.header.size() && !std::strcmp(header_section(f), section))
                    fields.push_back(&f);
            if (fields.empty())
                continue;
            const bool switches = !std::strcmp(section, "Flags");
            if (s.expandFlags && switches)
            {
                ImGui::GetStateStorage()->SetBool(ImGui::GetID((std::string("fold ") + section).c_str()), true);
                ImGui::SetCursorScreenPos(c.p);
                ImGui::SetScrollHereY(.1f);
                s.expandFlags = false;
            }
            const std::string title = switches ? "Switches" : !std::strcmp(section, "Bounds & culling") ? "Bounds and culling" : section;
            if (!fold(c, section, title, grouped(fields.size()), !std::strcmp(section, "Bounds & culling")))
                continue;
            ImGui::PushID(section);
            std::vector<Cell> cells;
            for (const auto *f : fields)
            {
                std::optional<ee::Value> def;
                if (fallback)
                    try
                    {
                        def = ee::read_header(*f, *fallback);
                    }
                    catch (const std::exception &)
                    {
                        def.reset(); // no default to compare with
                    }
                cells.push_back(field_cell(
                    *f, [f, &el] { return ee::read_header(*f, el); },
                    [f, &el](const ee::Value &v) { ee::write_header(*f, el, v); }, def, &el.header, "Element: ",
                    find_field_doc(plain_help().settings, f->offset), c.w));
            }
            plate_cells(c, cells);
            c.space(8);
            ImGui::PopID();
        }
    }
    s.expandFlags = false;
    const bool unknown = has_unknown_bytes(el.header, sc_ ? &sc_->header_fields() : nullptr);
    if ((unknown || !el.children.empty()) && fold(c, "raw", "Advanced", "", false, kDim))
    {
        if (!el.children.empty())
        {
            c.heading("Child link options");
            c.lines("Leave these as they are unless you know what they do.");
            for (std::size_t i = 0; i < el.children.size(); ++i)
            {
                auto &child = el.children[i];
                const auto &elements = s.docs[std::size_t(d)].def.elements;
                ImGui::PushID(int(i));
                text_within(body(16), c.p, 32 * u, c.p.x + c.w - 124 * u, kText,
                            child.index < elements.size() ? elements[child.index].name : "(missing element)");
                FieldStyle style(32, 16);
                ImGui::SetCursorScreenPos({c.p.x + c.w - 120 * u, c.p.y});
                ImGui::SetNextItemWidth(120 * u);
                if (ImGui::InputScalar("##flags", ImGuiDataType_U32, &child.flags, nullptr, nullptr, "%08X",
                                       ImGuiInputTextFlags_CharsHexadecimal))
                    live_change("Edit child options");
                if (ImGui::IsItemDeactivatedAfterEdit())
                    commit(d, "Edit child options");
                c.p.y += 36 * u;
                ImGui::PopID();
            }
        }
        if (unknown)
        {
            c.heading("Unknown data", "Read only");
            raw_block(c, [&] { hex_view("header-hex", el.header, sc_ ? &sc_->header_fields() : nullptr); });
        }
    }
}
// What an operator does in this element, short: the setting it drives or its first values, and its colours.
void operator_summary(const EfctOperator &op, int g, std::string &words, std::vector<ImU32> &colours)
{
    const auto *l = layout_of(op, g);
    const auto *os = op_schema(op, g);
    if (l && os)
        for (const auto &r : l->rows)
        {
            if (r.curve)
            {
                words = row_name(r, op);
                return;
            }
            std::vector<ee::Value> values;
            for (const auto at : r.at)
                if (const auto *f = field_at(*os, at))
                    if (const auto v = field_or_none(*f, &op))
                        values.push_back(*v);
            if (values.empty())
                continue;
            if (values[0].kind == ee::FieldKind::Rgba8)
            {
                for (const auto &v : values)
                    colours.push_back(IM_COL32(int(v.f[0]), int(v.f[1]), int(v.f[2]), 255));
                return;
            }
            if (values[0].kind == ee::FieldKind::Vec3 || values[0].kind == ee::FieldKind::Vec4)
                break;
            if (values[0].kind == ee::FieldKind::Bool)
            {
                words = values[0].f[0] != 0 ? "On" : "Off";
                return;
            }
            const bool off = r.unused && values.size() > 1 && values[0].f[0] == *r.unused;
            words = format("%.4g", values[off ? 1 : 0].f[0]);
            if (values.size() > 1 && !off && !same_value(values[0], values[1]))
                words += " to " + format("%.4g", values[1].f[0]);
            if (const auto unit = row_unit(r, op); !unit.empty())
                words += " " + unit;
            break;
        }
    if (const auto name = driven_name(op, g); !name.empty())
        words = words.empty() ? name : name + ", " + words;
}
void list_page(Column &c, int d, int e, RowEdit &edit)
{
    auto &el = ui().docs[std::size_t(d)].def.elements[std::size_t(e)];
    const float u = sc();
    bool first = true;
    for (int g : displayGroups)
    {
        const auto &ops = el.groups[std::size_t(g)];
        ImGui::PushID(g);
        c.heading(ee::kGroupNames[g], {}, first);
        first = false;
        const float top = c.p.y - 36 * u;
        if (ops.empty())
            text_right(body(16), c.p.x + c.w - 42 * u, top, 32 * u, kDim, "none");
        if (icon_button("add", kit::Icon::Plus, {c.p.x + c.w - 32 * u, top}, format("Add to %s", ee::kGroupNames[g]).c_str()))
            open_add_operator(d, e, g);
        RSR_TUT_TARGET_N("reignite.list.add.", ee::kGroupNames[g]);
        for (int o = 0; o < int(ops.size()); ++o)
        {
            op_row(d, e, g, o, c.p, c.w, 40 * u, OpLook::List, edit);
            c.p.y += 42 * u;
        }
        ImGui::PopID();
    }
}
void operator_page(Column &c, int d, int e, int g, int o)
{
    auto &s = ui();
    auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    auto &op = el.groups[std::size_t(g)][std::size_t(o)];
    const auto *os = op_schema(op, g);
    const auto *sc_ = schema();
    const auto *l = layout_of(op, g);
    if (const auto *help = op_help(op.name))
    {
        c.lines(*help, kDim, 17);
        c.space(4);
    }
    if (!engine_loads(op.name, g))
        c.note("Not in the game", "The game does not have this operator and skips it.", kErr);
    if (!os)
        c.note("Unknown operator", "RUT does not know its settings. It is kept as it is when you save.");
    std::vector<Cell> cells;
    std::set<std::uint32_t> used;
    ImGui::PushID("payload");
    if (os && l)
    {
        const CurvePlace *curve = l->curve && curve_fits(op, *l->curve) ? &*l->curve : nullptr;
        if (curve)
        {
            const auto &looks = element_looks();
            const double life = element_lifetime(el), light = std::size_t(e) < looks.size() ? looks[std::size_t(e)].light : -1;
            const double time = s.scene && preview_runs() ? scene_view_status(s.scene).time : -1;
            curve_editor(c, op, *curve, life > 0 && light >= 0 && time >= light ? (time - light) / life : -1);
            c.space(4);
            const auto choice = [&](int at, const char *label) {
                if (const auto *f = at >= 0 ? field_at(*os, std::uint32_t(at)) : nullptr)
                {
                    cells.push_back(choice_cell(op, g, *f, *l, label));
                    used.insert(f->offset);
                }
            };
            const auto values = [&](const std::vector<std::uint32_t> &at, const char *label, const std::string &unit) {
                if (auto cell = values_cell(op, *os, label, at, unit, {}, true))
                {
                    cells.push_back(std::move(*cell));
                    used.insert(at.begin(), at.end());
                }
            };
            choice(curve->by, "Drives");
            choice(curve->how, "How");
            values(curve->range, "Output range", {});
            if (curve->length >= 0)
                values({std::uint32_t(curve->length)}, "Length",
                       curve->inLives >= 0 && payload_at<std::uint8_t>(op, curve->inLives) ? "of the life" : "s");
        }
        for (const auto &r : l->rows)
            if (!r.curve)
                if (auto cell = values_cell(op, *os, row_name(r, op), r.at, row_unit(r, op), r.unused, true))
                {
                    cells.push_back(std::move(*cell));
                    used.insert(r.at.begin(), r.at.end());
                }
    }
    const std::size_t main = cells.size();
    if (os)
    {
        auto rest = operator_cells(op, g, os->fields, &op.payload, true, used, c.w);
        std::move(rest.begin(), rest.end(), std::back_inserter(cells));
    }
    // The first settings are open, the others 1 click away; a curve keeps only its own above the fold.
    constexpr std::size_t kOpen = 9;
    const std::size_t shown = l && l->curve ? main : std::max(main, kOpen);
    std::vector<Cell> more;
    if (cells.size() > shown)
    {
        more.assign(std::make_move_iterator(cells.begin() + std::ptrdiff_t(shown)), std::make_move_iterator(cells.end()));
        cells.resize(shown);
    }
    if (cells.empty() && more.empty() && os)
        c.lines("This operator has no settings.");
    plate_cells(c, cells);
    ImGui::PopID();
    c.space(8);
    if (!more.empty() && fold(c, "more", "More settings", grouped(more.size())))
    {
        ImGui::PushID("more-cells");
        plate_cells(c, more);
        ImGui::PopID();
        c.space(8);
    }
    for (const auto &[offset, value] : op.payload_strings)
        if (!os || std::none_of(os->fields.begin(), os->fields.end(), [&](const ee::FieldSchema &f) { return f.offset == offset; }))
        {
            c.space(4);
            c.lines(value, kText, 16);
        }
    if (sc_)
    {
        ImGui::PushID("timing");
        auto timing = operator_cells(op, g, sc_->prefix_fields(), &op.prefix, true, {}, c.w);
        if (!timing.empty() && fold(c, "timing", "Timing and strength", grouped(timing.size())))
        {
            plate_cells(c, timing);
            c.space(8);
        }
        ImGui::PopID();
    }
    std::vector<Cell> fixed;
    if (os)
        fixed = operator_cells(op, g, os->fields, &op.payload, false, {}, c.w);
    const bool unknown = has_unknown_bytes(op.payload, os ? &os->fields : nullptr);
    if ((!fixed.empty() || unknown) && fold(c, "raw", "Unknown data", fixed.empty() ? "" : grouped(fixed.size()), false, kDim))
    {
        if (!fixed.empty())
        {
            c.lines("Filled in by RUT when it saves.");
            ImGui::PushID("fixed");
            plate_cells(c, fixed);
            ImGui::PopID();
        }
        if (unknown)
            raw_block(c, [&] { hex_view("payload-hex", op.payload, os ? &os->fields : nullptr); });
    }
}
// Settings of every element whose name, or whose operator, has the words. They can be changed here.
void search_page(Column &c, const PackageSet &set, int d)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    const std::string words = s.settingsFilter;
    if (words.empty())
    {
        c.lines("Type part of a setting, an operator, a material or an element.");
        return;
    }
    const auto *sc_ = schema();
    std::vector<int> order;
    if (s.sel.element >= 0)
        order.push_back(s.sel.element);
    for (int e = 0; e < int(def.elements.size()); ++e)
        if (e != s.sel.element)
            order.push_back(e);
    struct Found
    {
        int element;
        std::vector<Cell> cells;
        std::vector<std::pair<int, int>> operators;
        bool name;
    };
    std::vector<Found> all;
    std::size_t settings = 0;
    for (const int e : order)
    {
        auto &el = def.elements[std::size_t(e)];
        Found found{e, {}, {}, matches(el.name, words)};
        auto rows = element_rows(set, d, e, words);
        for (auto &group : rows.group)
            std::move(group.begin(), group.end(), std::back_inserter(found.cells));
        for (int g : displayGroups)
            for (int o = 0; o < int(el.groups[std::size_t(g)].size()); ++o)
            {
                auto &op = el.groups[std::size_t(g)][std::size_t(o)];
                if (matches(op.name, words))
                    found.operators.emplace_back(g, o);
                const auto *os = op_schema(op, g);
                if (!os)
                    continue;
                std::set<std::uint32_t> used; // already shown under its plain name
                if (const auto *l = layout_of(op, g))
                    for (const auto &r : l->rows)
                        if (matches(row_name(r, op), words))
                            used.insert(r.at.begin(), r.at.end());
                auto more = operator_cells(op, g, os->fields, &op.payload, true, used, c.w, words);
                std::move(more.begin(), more.end(), std::back_inserter(found.cells));
                if (sc_)
                {
                    auto timing = operator_cells(op, g, sc_->prefix_fields(), &op.prefix, true, {}, c.w, words);
                    std::move(timing.begin(), timing.end(), std::back_inserter(found.cells));
                }
            }
        if (sc_)
            for (const auto &f : sc_->header_fields())
                if (f.editable && f.kind != ee::FieldKind::Pointer && f.kind != ee::FieldKind::Pad &&
                    std::size_t(f.offset) + f.size <= el.header.size() && matches(plain_name(f.name), words))
                    found.cells.push_back(field_cell(
                        f, [&f, &el] { return ee::read_header(f, el); },
                        [&f, &el](const ee::Value &v) { ee::write_header(f, el, v); }, std::nullopt, &el.header, "Element: ",
                        find_field_doc(plain_help().settings, f.offset), c.w));
        settings += found.cells.size();
        if (!found.cells.empty() || !found.operators.empty() || found.name)
            all.push_back(std::move(found));
    }
    if (all.empty())
    {
        c.lines("Nothing in this effect has \"" + words + "\". Try a shorter word.");
        return;
    }
    c.lines(counted(settings, "setting", "settings") + " in " + counted(all.size(), "element", "elements"), kDim, 16);
    highlighted() = words;
    for (auto &found : all)
    {
        ImGui::PushID(found.element);
        const auto &el = def.elements[std::size_t(found.element)];
        c.space(4);
        if (go_row(c, "element", el.name, found.element == s.sel.element ? "selected" : ""))
        {
            s.sel = {d, found.element, -1, -1, -1};
            show_page(PropElement);
        }
        for (const auto &[g, o] : found.operators)
        {
            ImGui::PushID(g * 65536 + o);
            const auto &op = el.groups[std::size_t(g)][std::size_t(o)];
            const auto driven = driven_name(op, g);
            if (go_row(c, "operator", op.name, driven.empty() ? group_singular(g) : driven))
            {
                s.sel = {d, found.element, g, o, -1};
                show_page(PropOperator);
            }
            ImGui::PopID();
        }
        plate_cells(c, found.cells);
        ImGui::PopID();
    }
    highlighted().clear();
}
void effect_page(Column &c, int d)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    std::size_t ops = 0, dropped = 0;
    for (const auto &el : def.elements)
        for (int g = 0; g < kGroups; ++g)
            for (const auto &op : el.groups[std::size_t(g)])
            {
                ++ops;
                dropped += !engine_loads(op.name, g);
            }
    std::vector<Cell> cells(4);
    cells[0].label = "Name";
    cells[0].draw = [&def, d](ImVec2 at, float w) {
        if (cell_input(at, w, [&] { return ImGui::InputText("##name", &def.name); }))
            live_change("Rename effect");
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(d, "Rename effect");
    };
    cells[1].label = "Asset ID";
    cells[1].tooltip = [] { tip("The game finds the effect by this number. Keep it to replace a game effect."); };
    cells[1].draw = [&def, d](ImVec2 at, float w) {
        if (cell_input(
                at, w,
                [&] {
                    return ImGui::InputScalar("##guid", ImGuiDataType_U64, &def.guid, nullptr, nullptr, "%016llX",
                                              ImGuiInputTextFlags_CharsHexadecimal);
                },
                16, Face::Mono))
            live_change("Edit asset ID");
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(d, "Edit asset ID");
    };
    cells[2].label = "Elements";
    cells[2].draw = [n = def.elements.size()](ImVec2 at, float w) { cell_text(at, w, grouped(n)); };
    cells[3].label = "Operators";
    cells[3].draw = [ops](ImVec2 at, float w) { cell_text(at, w, grouped(ops)); };
    ImGui::PushID("effect-cells");
    plate_cells(c, cells);
    ImGui::PopID();
    if (dropped)
        c.note("", counted(dropped, "operator is", "operators are") + " not in the game and will be skipped.", kErr);
    c.space(8);
    if (go_row(c, "points", "Control points", "Move them in the preview"))
        open_dock("Control points");
    c.space(12);
    ButtonLook plus = kPlainButton;
    plus.icon = kit::Icon::Plus;
    if (push("add-element", "Add element", c.p, {push_width("Add element", plus), 36 * sc()}, plus))
    {
        def.elements.push_back(ee::new_element(def, all_definitions()));
        s.sel = {d, int(def.elements.size()) - 1, -1, -1, -1};
        commit(d, "Add element");
        return;
    }
    c.space(40);
}
void issues_sheet(Column &c)
{
    auto &s = ui();
    c.heading("Preview notes", s.program ? "The saved effect keeps these" : "", true);
    if (s.blocker.empty())
        c.lines(s.compiled ? "The preview shows everything." : "Nothing to report yet.");
    else
        c.note(s.partial ? "Partial preview" : s.program ? "Preview note" : "Preview blocked", s.blocker, s.sceneReady ? kGold : kErr);
    if (!s.schemaError.empty())
        c.note("Operator settings are missing", "Install RUT again. " + s.schemaError, kErr);
    std::size_t dropped = 0;
    if (const auto *d = current())
        for (const auto &el : d->def.elements)
            for (int g = 0; g < kGroups; ++g)
                for (const auto &op : el.groups[std::size_t(g)])
                    dropped += !engine_loads(op.name, g);
    c.heading("Checks");
    auto count = [&](const char *label, std::size_t n, ImU32 bad) {
        Row r{label, n ? grouped(n) : "None", n ? bad : kOk};
        r.rightColor = n ? kText : kDim;
        c.line(label, r);
    };
    count("Errors", s.issueCounts[2], kErr);
    count("Warnings", s.issueCounts[1], kWarn);
    count("Operators not in the game", dropped, kErr);
    if (!s.issues.empty())
    {
        c.heading("Found", grouped(s.issues.size()));
        issue_rows(c);
    }
}
void notes_page(Column &c)
{
    auto &s = ui();
    issues_sheet(c);
    c.heading("Log", s.log.empty() ? "" : counted(s.log.size(), "entry", "entries"));
    if (s.log.empty())
        c.lines("Nothing logged yet.");
    else
    {
        const float u = sc();
        if (push("clear-log", "Clear log", c.p, {push_width("Clear log", kPlainButton), 36 * u}, kPlainButton))
        {
            s.log.clear();
            s.logErrors = 0;
            return;
        }
        c.p.y += 44 * u;
        for (auto it = s.log.rbegin(); it != s.log.rend(); ++it)
            c.lines(*it, kText, 16);
    }
}
void inspector(const State &st)
{
    auto &s = ui();
    const float u = sc();
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    const auto q = s.sel;
    const auto &l = s.lastSel;
    if (q.doc != l.doc || q.element != l.element || q.group != l.group || q.op != l.op || q.child != l.child)
    {
        if (q.doc >= 0 && (l.doc != -2 || q.op >= 0))
        {
            const int page = q.op >= 0 ? PropOperator : q.element >= 0 ? PropElement : PropEffect;
            // An operator that is gone leads back to where it was opened.
            if (page == PropElement && s.propTab == PropOperator && s.propBack == PropList && q.element == l.element)
                s.propTab = PropList;
            else if (page == PropOperator && s.propTab != PropOperator)
            {
                s.propBack = s.propTab;
                s.propTab = page;
            }
            else
                s.propTab = page;
            s.curvePoint = -1;
        }
        s.lastSel = q;
    }
    const auto set = active_packages(st);
    const bool element = q.doc >= 0 && q.element >= 0, op = element && q.group >= 0 && q.op >= 0;
    if (s.propTab == PropOperator && !op)
        s.propTab = PropElement;
    if (!element && s.propTab != PropIssues && s.propTab != PropSearch)
        s.propTab = PropEffect;
    const int page = s.propTab;
    RowEdit edit;
    ImGui::SetCursorScreenPos({origin.x + 20 * u, origin.y + 14 * u});
    Column head;
    head.w = size.x - 40 * u;
    const auto back_to = [&](int to) {
        if (to == PropOperator || to == page)
            to = PropElement;
        if (to != PropOperator && s.sel.op >= 0)
        {
            s.sel.group = s.sel.op = -1;
            s.lastSel = s.sel;
        }
        s.propTab = to;
        s.curvePoint = -1;
    };
    // The search field of the element page and of the search itself is the same one, so typing goes on.
    const auto search = [&] {
        const std::string before = s.settingsFilter;
        const bool clear = !s.settingsFilter.empty();
        ImGui::PushID("search");
        input("##settings-search", "Search all settings", &s.settingsFilter, head.p, head.w - (clear ? 40 * u : 0), s.settingsFocus, true);
        s.settingsFocus = false;
        RSR_TUT_TARGET("reignite.search");
        const bool entered = ImGui::IsItemActivated();
        if (clear && icon_button("clear", kit::Icon::Close, {head.p.x + head.w - 34 * u, head.p.y + 2 * u}, "Clear the search"))
            s.settingsFilter.clear();
        ImGui::PopID();
        head.p.y += 46 * u;
        if (s.propTab == PropElement && (entered || before != s.settingsFilter))
            s.propTab = PropSearch;
    };
    const EfctDefinition *def = q.doc >= 0 ? &s.docs[std::size_t(q.doc)].def : nullptr;
    const EfctElement *el = element ? &def->elements[std::size_t(q.element)] : nullptr;
    const auto name = [&] { return el->name.empty() ? std::string("(unnamed)") : el->name; };
    if (page == PropElement && element)
    {
        const auto &looks = element_looks();
        const ImU32 tint = std::size_t(q.element) < looks.size() ? looks[std::size_t(q.element)].tint : kDim;
        const ImVec2 at = head.p;
        const float full = head.w;
        head.w -= 40 * u;
        plate_band(head, name(), element_place(*def, q.element), [&](ImVec2 a, ImVec2 b) { element_picture(set, *el, tint, a, b); });
        head.w = full;
        const bool more = icon_button("more", kit::Icon::More, {at.x + full - 34 * u, at.y + 7 * u}, "Add, duplicate, move or delete");
        element_menu(q.doc, q.element, edit);
        if (more)
            ImGui::OpenPopup("ctx");
        head.space(4);
        search();
    }
    else if (page == PropSearch)
    {
        if (page_head(head, "Search", def ? def->name : ""))
            back_to(PropElement);
        search();
    }
    else if (page == PropList && element)
    {
        if (page_head(head, "All operators", name()))
            back_to(PropElement);
    }
    else if (page == PropSettings && element)
    {
        if (page_head(head, "Element settings", name()))
            back_to(PropElement);
    }
    else if (page == PropOperator)
    {
        const ImVec2 at = head.p;
        const auto &o = el->groups[std::size_t(q.group)][std::size_t(q.op)];
        if (page_head(head, o.name, group_singular(q.group) + " of " + name(), 40 * u))
            back_to(s.propBack);
        if (icon_button("op-more", kit::Icon::More, {at.x + head.w - 34 * u, at.y + 7 * u}, "Duplicate, move or delete"))
            ImGui::OpenPopup("ctx");
        operator_menu(q.doc, q.element, q.group, q.op, edit);
    }
    else if (page == PropIssues)
    {
        if (page_head(head, "Notes", ""))
            back_to(element ? PropElement : PropEffect);
    }
    else if (def)
    {
        if (page_head(head, "Whole effect", s.documentName.empty() ? "Not saved yet" : s.documentName))
        {
            if (!def->elements.empty())
                s.sel = {q.doc, 0, -1, -1, -1};
            s.lastSel = s.sel;
            s.propTab = PropElement;
        }
    }
    const float foot = page == PropElement && element ? 56 * u : 8 * u;
    ImGui::SetCursorScreenPos({head.p.x, head.p.y + 4 * u});
    ImGui::PushID(page);
    if (op)
        ImGui::PushID(q.group * 65536 + q.op);
    ImGui::PushID(q.element);
    ImGui::BeginChild("sheet", {size.x - 24 * u, std::max(1.f, origin.y + size.y - foot - head.p.y - 4 * u)}, 0,
                      ImGuiWindowFlags_NoBackground);
    Column c(ImGui::GetScrollMaxY() > 0 ? 6 * u : 16 * u);
    if (page == PropIssues)
        notes_page(c);
    else if (q.doc < 0)
        c.lines("No effect open.");
    else if (page == PropOperator && op)
        operator_page(c, q.doc, q.element, q.group, q.op);
    else if (page == PropList && element)
        list_page(c, q.doc, q.element, edit);
    else if (page == PropSettings && element)
        element_settings_page(c, q.doc, q.element);
    else if (page == PropSearch)
        search_page(c, set, q.doc);
    else if (page == PropElement && element)
        element_page(c, set, q.doc, q.element);
    else
        effect_page(c, q.doc);
    c.end(8);
    ImGui::EndChild();
    ImGui::PopID();
    if (op)
        ImGui::PopID();
    ImGui::PopID();
    if (page == PropElement && element)
    {
        Column pinned;
        pinned.p = {origin.x + 20 * u, origin.y + size.y - 50 * u};
        pinned.w = size.x - 40 * u;
        fill({origin.x, pinned.p.y - 6 * u}, {origin.x + size.x, pinned.p.y - 5 * u}, kLine);
        const auto n = operator_count(*el);
        if (go_row(pinned, "operators", "All operators", n ? grouped(n) : "None", "Every operator of this element, to add, order and edit"))
            show_page(PropList);
    }
    RSR_TUT_TARGET_WINDOW("reignite.properties");
    apply_row_edit(edit);
}

