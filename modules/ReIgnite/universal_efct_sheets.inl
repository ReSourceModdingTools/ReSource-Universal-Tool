// The right side of the workshop: bone data plates for operators, elements and effects, and the task panels.
// Included inside EfctEditorWorkspace after universal_efct_workshop.inl.
constexpr float kAsideWidth = 456;

// ---- settings --------------------------------------------------------------------------------------------------------
struct Cell
{
    std::string label;
    bool wide = false, changed = false; // wide: the value goes below its name
    float height = 40;
    std::function<void(ImVec2 at, float w)> draw; // the value, beside its name; the first line is 26 high
    std::function<void()> reset;                  // in the right click menu when set
    std::function<void()> tooltip;
    std::function<std::string()> copy;
    std::function<void(const std::string &)> paste;
};
constexpr float kLabelWidth = 154, kLabelWidthSmall = 136;
// The dark box behind a value that can be typed or dragged.
void value_box(ImVec2 at, float w)
{
    const float u = sc();
    fill({at.x - 8 * u, at.y - 4 * u}, {at.x + w, at.y + 29 * u}, rgb(0x17191d), 4 * u);
}
void cell_text(ImVec2 at, float w, const std::string &value, Face face = Face::Body, ImU32 color = kText)
{
    text_within(type(face, face == Face::Mono ? 16.f : 18.f), at, 25 * sc(), at.x + w, color, value);
}
// Text field in the box of a value.
template <class Input> bool cell_input(ImVec2 at, float w, Input &&input_, float px = 18, Face face = Face::Body)
{
    const auto t = type(face, px);
    const float u = sc();
    ImGui::PushFont(t.font, t.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8 * u, (33 * u - t.size) * .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4 * u);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, rgb(0x17191d));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, rgb(0x1b1d22));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, rgb(0x121417));
    ImGui::PushStyleColor(ImGuiCol_Text, kText);
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, rgb(0xe0773c, 130));
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor, kText);
    ImGui::SetCursorScreenPos({at.x - 8 * u, at.y - 4 * u});
    ImGui::SetNextItemWidth(w + 8 * u);
    const bool changed = input_();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(3);
    ImGui::PopFont();
    return changed;
}
// Name on the left, value on the right. A name that does not fit gets its own line. Right click resets, copies, pastes.
void plate_cells(Column &c, std::vector<Cell> &cells)
{
    const float u = sc(), label = (c.w < 380 * u ? kLabelWidthSmall : kLabelWidth) * u;
    for (std::size_t i = 0; i < cells.size(); ++i)
    {
        auto &cell = cells[i];
        const bool stacked = cell.wide || (!cell.label.empty() && width(body(18), cell.label) > label - 10 * u);
        const ImVec2 at = c.p, end{c.p.x + c.w, c.p.y + (cell.height + (stacked ? 28 : 0)) * u};
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy({std::max(1.f, stacked ? c.w : label - 8 * u), (stacked ? 28 : 40) * u});
        if (cell.tooltip)
            cell.tooltip();
        const auto name = body(18);
        text_within(name, {at.x, at.y}, (stacked ? 28 : 40) * u, stacked ? end.x : at.x + label - 6 * u, kText, cell.label);
        if (cell.changed) // gold: changed from the default
        {
            const float w = std::min(width(name, cell.label), (stacked ? c.w : label - 6 * u));
            const float y = at.y + (stacked ? 26 : 32) * u;
            fill({at.x, y}, {at.x + w, y + 2 * u}, kGold);
        }
        if (stacked)
            cell.draw({at.x + 8 * u, at.y + 32 * u}, c.w - 8 * u);
        else
            cell.draw({at.x + label + 8 * u, at.y + 7 * u}, c.w - label - 8 * u);
        if ((cell.reset || cell.copy) && ImGui::IsMouseHoveringRect(at, end) && ImGui::IsWindowHovered() &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ImGui::OpenPopup("value");
        if (ImGui::BeginPopup("value"))
        {
            if (ImGui::MenuItem("Reset to default", nullptr, false, bool(cell.reset)))
                cell.reset();
            if (cell.copy && ImGui::MenuItem("Copy value"))
                ImGui::SetClipboardText(cell.copy().c_str());
            const char *clip = cell.paste ? ImGui::GetClipboardText() : nullptr;
            if (cell.paste && ImGui::MenuItem("Paste value", nullptr, false, clip && *clip))
                cell.paste(clip);
            ImGui::EndPopup();
        }
        ImGui::PopID();
        c.p.y = end.y;
    }
}
// What the settings below belong to: a picture, its name and where it sits.
void plate_band(Column &c, const std::string &title, const std::string &sub, const std::function<void(ImVec2, ImVec2)> &picture)
{
    const float u = sc();
    const ImVec2 a = c.p, b{c.p.x + c.w, c.p.y + 56 * u};
    float x = a.x;
    if (picture)
    {
        picture(a, {a.x + 48 * u, a.y + 48 * u});
        x = a.x + 60 * u;
    }
    text_within(saira(21), {x, a.y}, 26 * u, b.x, kText, title);
    text_within(body(16), {x, a.y + 26 * u}, 22 * u, b.x, kDim, sub);
    c.p.y = b.y;
}
std::string number_text(double v)
{
    return format("%.6g", v);
}
std::string field_value_text(const ee::FieldSchema &f, const ee::Value &v)
{
    switch (f.kind)
    {
    case ee::FieldKind::Float:
        return format("%.5g", v.f[0]);
    case ee::FieldKind::Int:
    case ee::FieldKind::UInt:
        return format("%.0f", v.f[0]);
    case ee::FieldKind::Bool:
        return v.f[0] != 0 ? "On" : "Off";
    default:
        return {};
    }
}
// Colours whose picker is open, by the data they are in and their place in it.
std::set<std::pair<const void *, std::uint32_t>> &open_pickers()
{
    static std::set<std::pair<const void *, std::uint32_t>> ids;
    return ids;
}
// A value as text for the clipboard, and back. Numbers are split by spaces or commas.
std::string value_to_text(const ee::Value &v)
{
    if (v.kind == ee::FieldKind::String)
        return v.s;
    const int count = v.kind == ee::FieldKind::Vec3 ? 3 : v.kind == ee::FieldKind::Vec4 || v.kind == ee::FieldKind::Rgba8 ? 4 : 1;
    std::string out;
    for (int i = 0; i < count; ++i)
        out += (i ? " " : "") + format("%.9g", v.f[i]);
    return out;
}
bool value_from_text(const std::string &text, ee::Value &v)
{
    if (v.kind == ee::FieldKind::String)
    {
        v.s = text;
        return true;
    }
    const int count = v.kind == ee::FieldKind::Vec3 ? 3 : v.kind == ee::FieldKind::Vec4 || v.kind == ee::FieldKind::Rgba8 ? 4 : 1;
    const char *at = text.c_str();
    double next[4]{};
    for (int i = 0; i < count; ++i)
    {
        while (*at == ' ' || *at == ',' || *at == '\t')
            ++at;
        char *end = nullptr;
        next[i] = std::strtod(at, &end);
        if (end == at || !std::isfinite(next[i]))
            return false;
        at = end;
    }
    std::copy(next, next + count, v.f);
    if (v.kind == ee::FieldKind::Bool)
        v.f[0] = v.f[0] != 0;
    if (v.kind == ee::FieldKind::Rgba8)
        for (double &x : v.f)
            x = std::clamp(std::round(x), 0., 255.);
    return true;
}
using FieldWrite = std::function<void(const ee::Value &)>;
bool field_value(const ee::FieldSchema &f, const ee::Value &value, const FieldWrite &write, const std::string &prefix,
                 const Bytes *raw, const FieldDoc *doc, ImVec2 at, float w);
bool picker_open(const ee::FieldSchema &f, const void *data)
{
    return f.kind == ee::FieldKind::Rgba8 && open_pickers().contains({data, f.offset});
}
// One editable field with its name. Reader and writer abstract an operator payload from an element header.
Cell field_cell(const ee::FieldSchema &f, std::function<ee::Value()> read, FieldWrite write,
                std::optional<ee::Value> fallback, const Bytes *raw, std::string prefix, const FieldDoc *doc, float columnW)
{
    Cell cell;
    cell.label = plain_name(f.name);
    cell.tooltip = [&f, doc] { field_tooltip(f, doc); };
    ee::Value value;
    try
    {
        value = read();
    }
    catch (const std::exception &x)
    {
        cell.draw = [why = std::string(x.what())](ImVec2 at, float w) {
            cell_text(at, w, "Not readable", Face::Body, kErr);
            ImGui::SetCursorScreenPos(at);
            ImGui::Dummy({std::max(1.f, w), 25 * sc()});
            tip(why.c_str());
        };
        return cell;
    }
    // A colour and a text need more room than half of a narrow panel has.
    cell.wide = f.kind == ee::FieldKind::String && columnW < 300 * sc();
    cell.changed = fallback && !same_value(value, *fallback);
    if (cell.changed && f.editable)
        cell.reset = [&f, write, prefix, back = *fallback] {
            try
            {
                write(back);
                commit(prefix + "Reset " + f.name);
            }
            catch (const std::exception &x)
            {
                ui().error = x.what();
            }
        };
    if (picker_open(f, raw))
        cell.height += 250;
    cell.copy = [value] { return value_to_text(value); };
    if (f.editable)
        cell.paste = [&f, value, write, prefix](const std::string &text) {
            auto v = value;
            if (!value_from_text(text, v))
            {
                ui().error = "The copied text is not a value for " + plain_name(f.name) + ".";
                return;
            }
            try
            {
                write(v);
                commit(prefix + "Edit " + f.name);
            }
            catch (const std::exception &x)
            {
                ui().error = x.what();
            }
        };
    cell.draw = [&f, value, write, prefix, raw, doc](ImVec2 at, float w) {
        field_value(f, value, write, prefix, raw, doc, at, w);
    };
    return cell;
}
// The control for 1 value: drag or type a number, tick a switch, pick a colour. True while it changes.
bool field_value(const ee::FieldSchema &f, const ee::Value &value, const FieldWrite &write, const std::string &prefix,
                 const Bytes *raw, const FieldDoc *doc, ImVec2 at, float w)
{
    const float u = sc();
    bool changed = false, done = false;
    ee::Value v = value;
    const ImU32 ink = f.editable ? kText : kDim;
    const auto shown = field_value_text(f, value);
    const std::pair<const void *, std::uint32_t> pickerId{raw, f.offset};
    ImGui::PushID(int(f.offset));
    ImGui::BeginDisabled(!f.editable);
    const auto drag = [&](const char *id, const std::string &label, ImVec2 p, float dw, auto &&run) {
        value_box(p, dw);
        const bool hit = drag_text(id, label, p, dw - 6 * u, 25 * u, body(18), ink, run);
        done |= ImGui::IsItemDeactivatedAfterEdit();
        return hit;
    };
    switch (f.kind)
    {
    case ee::FieldKind::Float: {
        float x = float(v.f[0]);
        if (drag("##value", shown, at, w, [&](const char *id) {
                return ImGui::DragFloat(id, &x, std::max(.001f, std::fabs(x) * .01f), 0, 0, "%.5g");
            }))
        {
            v.f[0] = x;
            changed = true;
        }
        break;
    }
    case ee::FieldKind::Int: {
        int x = int(v.f[0]);
        if (drag("##value", shown, at, w, [&](const char *id) { return ImGui::DragInt(id, &x, .2f); }))
        {
            v.f[0] = x;
            changed = true;
        }
        break;
    }
    case ee::FieldKind::UInt: {
        std::uint32_t x = std::uint32_t(v.f[0]);
        if (drag("##value", shown, at, w,
                 [&](const char *id) { return ImGui::DragScalar(id, ImGuiDataType_U32, &x, .2f); }))
        {
            v.f[0] = x;
            changed = true;
        }
        break;
    }
    case ee::FieldKind::Bool:
        if (check("##value", shown.c_str(), {at.x - 12 * u, at.y - 6 * u}, v.f[0] != 0, f.editable, 36, ink, 18))
        {
            v.f[0] = v.f[0] != 0 ? 0 : 1;
            changed = done = true;
        }
        break;
    case ee::FieldKind::Vec3:
    case ee::FieldKind::Vec4: {
        const int count = f.kind == ee::FieldKind::Vec4 ? 4 : 3;
        const float part = (w - 14 * u * float(count - 1)) / float(count);
        for (int i = 0; i < count; ++i)
        {
            float x = float(v.f[i]);
            const char *ids[] = {"##x", "##y", "##z", "##w"};
            if (drag(ids[i], format("%.4g", x), {at.x + float(i) * (part + 14 * u), at.y}, part, [&](const char *id) {
                    return ImGui::DragFloat(id, &x, std::max(.01f, std::fabs(x) * .01f), 0, 0, "%.4g");
                }))
            {
                v.f[i] = x;
                changed = true;
            }
        }
        break;
    }
    case ee::FieldKind::Rgba8: {
        float c[4];
        for (int i = 0; i < 4; ++i)
            c[i] = float(v.f[i] / 255.);
        const ImVec2 swatch{at.x - 8 * u, at.y - 4 * u}, corner{swatch.x + 48 * u, swatch.y + 33 * u};
        if (area("##swatch", swatch, corner, f.editable))
        {
            if (!open_pickers().erase(pickerId))
                open_pickers().insert(pickerId);
        }
        fill(swatch, corner, IM_COL32(int(v.f[0]), int(v.f[1]), int(v.f[2]), 255), 4 * u);
        dl()->AddRect(swatch, corner, kLine, 4 * u);
        if (w > 160 * u)
            changed = cell_input({at.x + 54 * u, at.y}, w - 54 * u, [&] {
            return ImGui::ColorEdit4("##value", c,
                                     ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoPicker |
                                         ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_Uint8 |
                                         ImGuiColorEditFlags_NoOptions);
        });
        done = w > 160 * u && ImGui::IsItemDeactivatedAfterEdit();
        if (open_pickers().contains(pickerId))
        {
            ImGui::SetCursorScreenPos({at.x, at.y + 36 * u});
            ImGui::SetNextItemWidth(std::min(w, 256 * u));
            changed |= ImGui::ColorPicker4("##picker", c,
                                           ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoSidePreview |
                                               ImGuiColorEditFlags_NoInputs);
            done |= ImGui::IsItemDeactivatedAfterEdit();
        }
        if (changed)
            for (int i = 0; i < 4; ++i)
                v.f[i] = std::round(std::clamp(c[i], 0.f, 1.f) * 255.);
        break;
    }
    case ee::FieldKind::String:
        changed = cell_input(at, w, [&] { return ImGui::InputText("##value", &v.s); });
        done = ImGui::IsItemDeactivatedAfterEdit();
        break;
    default: {
        auto hex = raw ? hex_bytes(*raw, f.offset, std::min<std::uint32_t>(f.size, 32)) : std::string();
        cell_text(at, w, hex.empty() ? "Not readable" : hex, Face::Mono, kDim);
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy({std::max(1.f, w), 25 * u});
    }
    }
    field_tooltip(f, doc);
    RSR_TUT_TARGET_N("reignite.field.", f.name);
    ImGui::EndDisabled();
    ImGui::PopID();
    if (changed)
        try
        {
            write(v);
            live_change(prefix + "Edit " + f.name);
        }
        catch (const std::exception &x)
        {
            ui().error = x.what();
        }
    if (done)
        commit(prefix + "Edit " + f.name);
    return changed;
}
// A block of ordinary ImGui content inside the column.
template <class Body> void raw_block(Column &c, Body &&content)
{
    const float u = sc();
    ImGui::SetCursorScreenPos(c.p);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + c.w);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * u, 6 * u});
    content();
    ImGui::PopStyleVar();
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    c.p.y = ImGui::GetItemRectMax().y + 8 * u;
}
// True when part of the data has no field that shows it.
bool has_unknown_bytes(const Bytes &bytes, const std::vector<ee::FieldSchema> *fields)
{
    std::vector<bool> known(bytes.size(), false);
    if (fields)
        for (const auto &f : *fields)
            for (std::size_t i = f.offset; i < std::size_t(f.offset) + f.size && i < bytes.size(); ++i)
                known[i] = true;
    return std::find(known.begin(), known.end(), false) != known.end();
}
// Row that opens and closes the rows below it.
bool fold(Column &c, const char *id, const std::string &label, const std::string &right, bool open = false, ImU32 strip = kAccent)
{
    auto *storage = ImGui::GetStateStorage();
    const auto key = ImGui::GetID((std::string("fold ") + id).c_str());
    bool is = storage->GetBool(key, open);
    Row r{label, right, strip};
    r.chevron = is;
    if (c.line(id, r))
        storage->SetBool(key, is = !is);
    return is;
}
std::string group_singular(int g)
{
    std::string name = ee::kGroupNames[std::size_t(g)];
    if (name.ends_with('s'))
        name.pop_back();
    return name;
}

// ---- inspector -------------------------------------------------------------------------------------------------------
// Cells for the element values every element has.
std::vector<Cell> element_cells(int d, int e, bool name)
{
    auto &s = ui();
    auto done = [d, e](const char *label) {
        RSR_TUT_TARGET_N("reignite.element.", label);
        if (!ImGui::IsItemDeactivatedAfterEdit())
            return;
        try
        {
            ee::sync_header(ui().docs[std::size_t(d)].def.elements[std::size_t(e)]);
        }
        catch (const std::exception &x)
        {
            ui().error = x.what();
        }
        commit(d, std::string("Edit element ") + label);
    };
    auto field = [&s, d, e]() -> EfctElement & { return s.docs[std::size_t(d)].def.elements[std::size_t(e)]; };
    std::vector<Cell> cells;
    if (name)
        cells.push_back({"Name", false, false, 40, [=](ImVec2 at, float w) {
                             if (cell_input(at, w, [&] { return ImGui::InputText("##name", &field().name); }))
                                 live_change("Edit Name");
                             done("Name");
                         }});
    cells.push_back({"Material", false, false, 40, [=](ImVec2 at, float w) {
                         if (cell_input(at, w, [&] { return ImGui::InputText("##material", &field().material); }))
                             live_change("Edit Material");
                         done("Material");
                     }});
    cells.push_back({"Max particles", false, false, 40, [=](ImVec2 at, float w) {
                         auto &el = field();
                         if (drag_text("##max", grouped(std::size_t(el.maximum_particles)), at, w, 25 * sc(), body(18), kText,
                                       [&](const char *id) {
                                           // A signed 32-bit number in the file, so -1 is refused and not a count of 4 billion.
                                           const std::int32_t least = 0, most = std::numeric_limits<std::int32_t>::max();
                                           return ImGui::DragScalar(id, ImGuiDataType_S32, &el.maximum_particles, 1.f, &least,
                                                                    &most, nullptr, ImGuiSliderFlags_AlwaysClamp);
                                       }))
                             live_change("Edit Max particles");
                         done("Max particles");
                     }});
    std::size_t flags = 0, on = 0;
    if (const auto *sc = schema())
        for (const auto &f : sc->header_fields())
            if (f.kind == ee::FieldKind::Bool && std::size_t(f.offset) + f.size <= field().header.size())
            {
                ++flags;
                on += ee::read_header(f, field()).f[0] != 0;
            }
    cells.push_back({"Switches", false, false, 40, [flags, on](ImVec2 at, float w) {
                         if (area("flags", at, {at.x + w, at.y + 25 * sc()}))
                         {
                             ui().propTab = PropElement;
                             ui().expandFlags = true;
                         }
                         if (hovered())
                             fill({at.x - 4 * sc(), at.y}, {at.x + w, at.y + 25 * sc()}, rgb(0x1d1e20, 26), 3 * sc());
                         cell_text(at, w, on ? grouped(on) + " of " + grouped(flags) + " on" : "None on");
                     }});
    return cells;
}
void element_plate(Column &c, const PackageSet &set, int d, int e, bool full)
{
    auto &s = ui();
    const auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    const auto &looks = element_looks();
    const ElementLook look = std::size_t(e) < looks.size() ? looks[std::size_t(e)] : ElementLook{kBone, 0};
    const std::string sub = look.light < 0 ? "No child link lights it, " + counted(operator_count(el), "operator", "operators")
                                           : "Lights at " + seconds(look.light) + " s, " +
                                                 counted(operator_count(el), "operator", "operators");
    plate_band(c, el.name.empty() ? "(unnamed)" : el.name, sub,
               [&](ImVec2 a, ImVec2 b) { element_picture(set, el, look.tint, a, b); });
    ImGui::PushID("element-cells");
    auto cells = element_cells(d, e, full);
    plate_cells(c, cells);
    ImGui::PopID();
}
void child_links(Column &c, int d, int e)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    auto &children = def.elements[std::size_t(e)].children;
    const float u = sc();
    const ImVec2 start = c.p;
    c.heading("Child links", children.empty() ? "None" : grouped(children.size()));
    auto name = [&](std::uint32_t i) {
        return "[" + std::to_string(i) + "] " + (i < def.elements.size() ? def.elements[i].name : std::string("(missing)"));
    };
    int moveA = -1, moveB = -1, erase = -1;
    for (int i = 0; i < int(children.size()); ++i)
    {
        auto &child = children[std::size_t(i)];
        ImGui::PushID(i);
        const ImVec2 a = c.p, b{a.x + c.w, a.y + 80 * u};
        fill(a, b, s.sel.child == i ? rgb(0x3d424b) : kField);
        fill(a, {a.x + 6 * u, b.y}, int(child.index) == e || child.index >= def.elements.size() ? kErr : kAccent);
        FieldStyle style(32, 16);
        const float x = a.x + 14 * u, w = c.w - 22 * u;
        ImGui::SetCursorScreenPos({x, a.y + 6 * u});
        ImGui::SetNextItemWidth(w - 108 * u);
        if (ImGui::BeginCombo("##target", name(child.index).c_str()))
        {
            for (std::uint32_t t = 0; t < def.elements.size(); ++t)
                if (ImGui::Selectable((name(t) + "##" + std::to_string(t)).c_str(), t == child.index))
                {
                    child.index = t;
                    s.sel.child = i;
                    commit(d, "Set child target");
                }
            ImGui::EndCombo();
        }
        if (int(child.index) == e)
            tip("This link points at its own element");
        const kit::Icon icons[] = {kit::Icon::ChevronUp, kit::Icon::ChevronDown, kit::Icon::Trash};
        const char *hints[] = {"Move up", "Move down", "Delete"};
        for (int k = 0; k < 3; ++k)
        {
            ButtonLook look = kBareButton;
            look.icon = icons[k];
            const bool can = k == 0 ? i > 0 : k == 1 ? i + 1 < int(children.size()) : true;
            if (push(hints[k], "", {x + w - float(3 - k) * 34 * u, a.y + 6 * u}, {32 * u, 32 * u}, look, can))
            {
                if (k == 2)
                    erase = i;
                else
                {
                    moveA = i;
                    moveB = k ? i + 1 : i - 1;
                }
            }
            tip(hints[k]);
        }
        text(body(15), {x, a.y + 42 * u}, 32 * u, kDim, "Lights after");
        ImGui::SetCursorScreenPos({x + 84 * u, a.y + 42 * u});
        ImGui::SetNextItemWidth(100 * u);
        if (ImGui::DragFloat("##time", &child.time, .01f, 0, 0, "%.3f s"))
        {
            s.sel.child = i;
            live_change("Edit child time");
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(d, "Edit child time");
        c.p.y = b.y + 4 * u;
        ImGui::PopID();
    }
    if (push("child-add", "Add child link", c.p, {c.w, 36 * u}, [] { auto l = kPlainButton; l.icon = kit::Icon::Plus; return l; }()))
        add_child_link(d, e);
    RSR_TUT_TARGET("reignite.child_add");
    c.p.y += 40 * u;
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
void element_sheet(Column &c, const PackageSet &set, int d, int e)
{
    auto &s = ui();
    auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    const float u = sc();
    element_plate(c, set, d, e, true);
    c.heading("Operators", grouped(operator_count(el)));
    for (int g : displayGroups)
    {
        ImGui::PushID(g);
        const auto n = el.groups[std::size_t(g)].size();
        const ImVec2 at = c.p;
        ButtonLook plus = kPlainButton;
        plus.icon = kit::Icon::Plus;
        Column part = c;
        part.w = c.w - 40 * u;
        if (part.line("group", {ee::kGroupNames[g], n ? grouped(n) : "None", kGroupColors[g]}) && n)
        {
            s.sel = {d, e, g, 0, -1};
            s.propTab = PropOperator;
        }
        if (push("add", "", {at.x + c.w - 36 * u, at.y}, {36 * u, 36 * u}, plus))
            open_add_operator(d, e, g);
        tip(format("Add %s operator", ee::kGroupNames[g]).c_str());
        c.p.y = part.p.y;
        ImGui::PopID();
    }
    child_links(c, d, e);
    const auto *sc_ = schema();
    if (sc_)
    {
        const auto *fallback = default_element();
        static const char *order[] = {"Identity", "Particles", "Bounds & culling", "Rendering", "Simulation", "Flags", "Other"};
        c.heading("Settings");
        for (const char *section : order)
        {
            std::vector<const ee::FieldSchema *> fields;
            for (const auto &f : sc_->header_fields())
                if (f.editable && f.kind != ee::FieldKind::Pointer && f.kind != ee::FieldKind::Pad &&
                    std::size_t(f.offset) + f.size <= el.header.size() && !std::strcmp(header_section(f), section))
                    fields.push_back(&f);
            if (fields.empty())
                continue;
            const bool wanted = s.expandFlags && !std::strcmp(section, "Flags");
            if (wanted)
            {
                ImGui::GetStateStorage()->SetBool(ImGui::GetID((std::string("fold ") + section).c_str()), true);
                ImGui::SetCursorScreenPos(c.p);
                ImGui::SetScrollHereY(.1f);
                s.expandFlags = false;
            }
            if (!fold(c, section, std::strcmp(section, "Flags") ? section : "Switches", grouped(fields.size())))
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
    if (fold(c, "raw", "Advanced", "", false, kDim))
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
        if (has_unknown_bytes(el.header, sc_ ? &sc_->header_fields() : nullptr))
        {
            c.heading("Unknown data", "Read only");
            raw_block(c, [&] { hex_view("header-hex", el.header, sc_ ? &sc_->header_fields() : nullptr); });
        }
    }
}
void operator_sheet(Column &c, const PackageSet &set, int d, int e, int g, int o)
{
    auto &s = ui();
    auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    auto &op = el.groups[std::size_t(g)][std::size_t(o)];
    const auto *os = op_schema(op, g);
    const auto *sc_ = schema();
    const EfctOperator *fallback = os ? default_operator(*os) : nullptr;
    const std::string *help = op_help(op.name);
    const auto &looks = element_looks();
    const ImU32 tint = std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : kBone;
    if (!engine_loads(op.name, g))
        c.note("Not in the game", "The game does not have this operator and skips it.", kErr);
    if (!os)
        c.note("Unknown operator", "RUT does not know its settings. It is kept as it is when you save.");
    plate_band(c, op.name, group_singular(g) + " on " + el.name,
               [&](ImVec2 a, ImVec2 b) { element_picture(set, el, tint, a, b); });
    // editable: the settings a person can change; the rest is filled in by RUT and listed under Advanced.
    auto cells_of = [&](std::span<const ee::FieldSchema> fields, const Bytes *raw, bool editable) {
        std::vector<Cell> cells;
        for (const auto &f : fields)
        {
            if (f.editable != editable || (f.group >= 0 && f.group != g) || f.kind == ee::FieldKind::Pad ||
                std::size_t(f.offset) + f.size > raw->size())
                continue;
            std::optional<ee::Value> def;
            if (fallback)
                try
                {
                    def = ee::read_field(f, *fallback);
                }
                catch (const std::exception &)
                {
                    def.reset(); // no default to compare with
                }
            cells.push_back(field_cell(
                f, [&f, &op] { return ee::read_field(f, op); }, [&f, &op](const ee::Value &v) { ee::write_field(f, op, v); },
                def, raw, op.name + ": ", nullptr, c.w));
        }
        return cells;
    };
    ImGui::PushID("payload");
    std::vector<Cell> cells;
    if (os)
        cells = cells_of(os->fields, &op.payload, true);
    if (cells.empty() && os)
        cells.push_back({"Settings", false, false, 40, [](ImVec2 at, float w) { cell_text(at, w, "This operator has none"); }});
    plate_cells(c, cells);
    ImGui::PopID();
    for (const auto &[offset, value] : op.payload_strings)
        if (!os || std::none_of(os->fields.begin(), os->fields.end(), [&](const ee::FieldSchema &f) { return f.offset == offset; }))
        {
            c.space(4);
            c.lines(value, kText, 16);
        }
    if (sc_)
    {
        ImGui::PushID("timing");
        auto timing = cells_of(sc_->prefix_fields(), &op.prefix, true);
        if (!timing.empty() && fold(c, "timing", "Timing and strength", grouped(timing.size())))
            plate_cells(c, timing);
        ImGui::PopID();
    }
    c.heading("Element");
    element_plate(c, set, d, e, false);
    c.space(10);
    if (fold(c, "about", "About this operator", ""))
        c.lines(help ? *help : std::string("No help is written for this operator."), kText);
    if (fold(c, "raw", "Advanced", "", false, kDim))
    {
        std::vector<Cell> fixed;
        if (os)
            fixed = cells_of(os->fields, &op.payload, false);
        if (!fixed.empty())
        {
            c.heading("Filled in by RUT");
            ImGui::PushID("fixed");
            plate_cells(c, fixed);
            ImGui::PopID();
        }
        if (has_unknown_bytes(op.payload, os ? &os->fields : nullptr))
        {
            c.heading("Unknown data", "Read only");
            raw_block(c, [&] { hex_view("payload-hex", op.payload, os ? &os->fields : nullptr); });
        }
    }
}
// The same links as 1 line each: the Effect tab shows every parent of the effect this way.
void child_rows(Column &c, int d, int e, bool named)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    auto &el = def.elements[std::size_t(e)];
    auto &children = el.children;
    const float u = sc();
    c.heading("Child links", named ? "of " + el.name : "Start time");
    int moveA = -1, moveB = -1, erase = -1;
    for (int i = 0; i < int(children.size()); ++i)
    {
        auto &child = children[std::size_t(i)];
        ImGui::PushID(i);
        const ImVec2 a = c.p, b{a.x + c.w, a.y + 36 * u};
        const bool known = child.index < def.elements.size(), self = int(child.index) == e;
        const bool selected = s.sel.doc == d && s.sel.element == e && s.sel.child == i;
        const float tools = b.x - 82 * u, time = tools - 66 * u;
        const bool hit = area("link", a, {time - 4 * u, b.y});
        fill(a, b, selected ? rgb(0x3d424b) : hovered() ? rgb(0x383c44) : kField);
        fill(a, {a.x + 6 * u, b.y}, known && !self ? kAccent : kErr);
        const std::string name = known ? def.elements[child.index].name : "(missing element)";
        text_within(body(17), {a.x + 14 * u, a.y}, 36 * u, time - 4 * u, known ? kText : kErr, name);
        tip((self ? "This link points at its own element" : name + "\nClick to choose another target").c_str());
        if (hit)
        {
            s.sel = {d, e, -1, -1, i};
            s.propTab = PropElement;
        }
        FieldStyle style(28, 15);
        ImGui::SetCursorScreenPos({time, a.y + 4 * u});
        ImGui::SetNextItemWidth(tools - time - 4 * u);
        if (ImGui::DragFloat("##time", &child.time, .01f, 0, 0, "%.3f s"))
            live_change("Edit child time");
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(d, "Edit child time");
        const kit::Icon icons[] = {kit::Icon::ChevronUp, kit::Icon::ChevronDown, kit::Icon::Close};
        const char *hints[] = {"Move up", "Move down", "Delete"};
        for (int k = 0; k < 3; ++k)
        {
            ButtonLook look = kBareButton;
            look.icon = icons[k];
            const bool can = k == 0 ? i > 0 : k == 1 ? i + 1 < int(children.size()) : true;
            if (push(hints[k], "", {tools + float(k) * 27 * u, a.y + 5 * u}, {26 * u, 26 * u}, look, can))
            {
                if (k == 2)
                    erase = i;
                else
                {
                    moveA = i;
                    moveB = k ? i + 1 : i - 1;
                }
            }
            tip(hints[k]);
        }
        c.p.y = b.y + 4 * u;
        ImGui::PopID();
    }
    ButtonLook plus = kPlainButton;
    plus.icon = kit::Icon::Plus;
    if (push("child-add", "Add child link", c.p, {c.w, 36 * u}, plus))
        add_child_link(d, e);
    c.p.y += 44 * u;
    if (moveA >= 0)
    {
        move_in(children, moveA, moveB);
        commit(d, "Reorder child links");
    }
    if (erase >= 0)
    {
        children.erase(children.begin() + erase);
        s.sel.child = -1;
        commit(d, "Delete child link");
    }
}
void effect_sheet(Column &c, int d)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(d)].def;
    std::size_t ops = 0, dropped = 0;
    for (const auto &el : def.elements)
    {
        for (int g = 0; g < kGroups; ++g)
            for (const auto &op : el.groups[std::size_t(g)])
            {
                ++ops;
                dropped += !engine_loads(op.name, g);
            }
    }
    plate_band(c, def.name.empty() ? "(unnamed)" : def.name, s.documentName.empty() ? "Not saved yet" : s.documentName,
               [&](ImVec2 a, ImVec2 b) {
                   fill(a, b, kStage);
                   if (!draw_picture(document_picture(), a, b))
                       kit::draw_icon(dl(), kit::Icon::Bolt, centre(a, b), 36 * sc(), kDim);
               });
    std::vector<Cell> cells;
    cells.push_back({"Name", false, false, 40, [&def, d](ImVec2 at, float w) {
                         if (cell_input(at, w, [&] { return ImGui::InputText("##name", &def.name); }))
                             live_change("Rename effect");
                         if (ImGui::IsItemDeactivatedAfterEdit())
                             commit(d, "Rename effect");
                     }});
    cells.push_back({"Elements", false, false, 40, [n = def.elements.size()](ImVec2 at, float w) { cell_text(at, w, grouped(n)); }});
    cells.push_back({"Operators", false, false, 40, [ops](ImVec2 at, float w) { cell_text(at, w, grouped(ops)); }});
    ImGui::PushID("effect-cells");
    plate_cells(c, cells);
    ImGui::PopID();
    if (dropped)
    {
        c.space(10);
        c.note("", counted(dropped, "operator is", "operators are") + " not in the game and will be skipped.", kErr);
    }
    c.space(8);
    ButtonLook plus = kPlainButton;
    plus.icon = kit::Icon::Plus;
    if (push("add-element", "Add element", c.p, {c.w, 36 * sc()}, plus))
    {
        def.elements.push_back(ee::new_element(def, all_definitions()));
        s.sel = {d, int(def.elements.size()) - 1, -1, -1, -1};
        commit(d, "Add element");
        return;
    }
    c.space(36);
    std::vector<int> parents;
    for (int e = 0; e < int(def.elements.size()); ++e)
        if (!def.elements[std::size_t(e)].children.empty())
            parents.push_back(e);
    if (parents.empty() && !def.elements.empty())
        parents.push_back(0); // the first element starts the effect
    for (const int e : parents)
    {
        ImGui::PushID(e);
        child_rows(c, d, e, parents.size() > 1);
        ImGui::PopID();
    }
    if (fold(c, "effect-advanced", "Advanced", "", false, kDim))
    {
        std::vector<Cell> id;
        id.push_back({"Asset ID", false, false, 40, [&def, d](ImVec2 at, float w) {
                             if (cell_input(at, w, [&] {
                                     return ImGui::InputScalar("##guid", ImGuiDataType_U64, &def.guid, nullptr, nullptr, "%016llX",
                                                               ImGuiInputTextFlags_CharsHexadecimal);
                                 }))
                                 live_change("Edit asset ID");
                             if (ImGui::IsItemDeactivatedAfterEdit())
                                 commit(d, "Edit asset ID");
                             tip("The game finds the effect by this number. Keep it to replace a game effect.");
                         }});
        ImGui::PushID("effect-id");
        plate_cells(c, id);
        ImGui::PopID();
    }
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
            s.propTab = q.op >= 0 ? PropOperator : q.element >= 0 ? PropElement : PropEffect;
        s.lastSel = q;
    }
    const float left = origin.x + 20 * u, w = size.x - 40 * u - 32 * u;
    const int badge = int(s.issueCounts[1] + s.issueCounts[2]) + (s.blocker.empty() ? 0 : 1);
    const char *names[] = {"Operator", "Element", "Effect", "Issues"};
    float extra = badge ? 22 * u : 0, x = left;
    for (int i = 0; i < 4; ++i)
    {
        const float tw = (w - extra) / 4 + (i == PropIssues ? extra : 0);
        if (tab(names[i], {x, origin.y + 12 * u}, {tw, 46 * u}, s.propTab == i, i == PropIssues ? badge : 0,
                s.issueCounts[2] || (!s.blocker.empty() && !s.program) ? kErr : kWarn))
            s.propTab = i;
        x += tw;
    }
    ButtonLook hide = kBareButton;
    hide.icon = kit::Icon::ChevronRight;
    if (push("hide", "", {x + 4 * u, origin.y + 19 * u}, {32 * u, 32 * u}, hide))
        s.showProperties = false;
    tip(rsr::keys::hint("Hide properties", "efct.toggle_properties").c_str());
    ImGui::SetCursorScreenPos({left, origin.y + 66 * u});
    ImGui::PushID(s.propTab);
    ImGui::BeginChild("sheet", {size.x - 26 * u, size.y - 74 * u}, 0, ImGuiWindowFlags_NoBackground);
    Column c(ImGui::GetScrollMaxY() > 0 ? 6 * u : 14 * u);
    const auto set = active_packages(st);
    const bool op = q.doc >= 0 && q.element >= 0 && q.group >= 0 && q.op >= 0;
    if (s.propTab == PropIssues)
        issues_sheet(c);
    else if (q.doc < 0)
        c.lines("No effect open.");
    else if (s.propTab == PropOperator && op)
        operator_sheet(c, set, q.doc, q.element, q.group, q.op);
    else if (s.propTab == PropOperator)
    {
        c.lines("Select an operator in the Stack to edit its values.");
        if (q.element >= 0)
            element_plate(c, set, q.doc, q.element, false);
    }
    else if (s.propTab == PropElement && q.element >= 0)
        element_sheet(c, set, q.doc, q.element);
    else if (s.propTab == PropElement)
        c.lines("Select an element in the rack.");
    else
        effect_sheet(c, q.doc);
    c.end(8);
    ImGui::EndChild();
    ImGui::PopID();
    RSR_TUT_TARGET("reignite.properties");
}

// ---- task panels -----------------------------------------------------------------------------------------------------
struct Action
{
    const char *label;
    bool enabled = true, primary = false;
};
// Buttons along the bottom of a panel. Returns the one pressed, or -1.
int action_bar(std::initializer_list<Action> actions)
{
    const float u = sc(), gap = 8 * u, h = 44 * u;
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    float x = origin.x + 20 * u, fixed = 0;
    const float w = size.x - 40 * u, y = origin.y + size.y - h - 12 * u;
    int primaries = 0, out = -1, i = 0;
    for (const auto &a : actions)
        a.primary ? void(++primaries) : void(fixed += width(body(), a.label) + 32 * u);
    const float wide = (w - fixed - gap * float(actions.size() - 1)) / float(std::max(1, primaries));
    for (const auto &a : actions)
    {
        const float bw = a.primary ? wide : width(body(), a.label) + 32 * u;
        const ButtonLook look = a.primary ? ButtonLook{kAccent, kHover, kOnAccent, Face::Saira, 20} : kPlainButton;
        if (push(a.label, a.label, {x, y}, {bw, h}, look, a.enabled, a.primary ? 12.f : 0.f))
            out = i;
        x += bw + gap;
        ++i;
    }
    return out;
}
// Scrolling part of a panel, above its buttons.
struct Sheet
{
    std::optional<Column> column;
    explicit Sheet(bool actions = true)
    {
        const float u = sc();
        const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), at = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({origin.x + 20 * u, at.y});
        ImGui::BeginChild("sheet", {size.x - 26 * u, std::max(1.f, origin.y + size.y - at.y - (actions ? 64 : 8) * u)}, 0,
                          ImGuiWindowFlags_NoBackground);
        column.emplace(ImGui::GetScrollMaxY() > 0 ? 6 * u : 14 * u);
    }
    ~Sheet()
    {
        column->end(8);
        ImGui::EndChild();
    }
    Column *operator->() { return &*column; }
    Column &operator*() { return *column; }
};
void close_dock()
{
    ui().dock.clear();
    ui().pendingDiscard = nullptr;
}
bool link_text(const char *id, const std::string &label, ImVec2 p, float h)
{
    const auto t = body(17);
    const bool hit = area(id, p, {p.x + width(t, label), p.y + h});
    text(t, p, h, hovered() ? kWhite : kHot, label);
    return hit;
}
void new_sheet()
{
    auto &s = ui();
    const bool first = s.docs.empty();
    bool make = false;
    {
        Sheet c;
        const float u = sc();
        text(body(16), c->p, 22 * u, kDim, "Name");
        c->space(24);
        input("##name", "Name of the effect", &s.newName, c->p, c->w, false, false, Face::Mono);
        RSR_TUT_STRING("reignite.new_name", &s.newName);
        c->space(44);
        c->heading("Start from", counted(1 + std::size_t(std::count_if(s.templates.begin(), s.templates.end(), [](const auto &t) { return !t.empty; })), "template", "templates"), true);
        auto choice = [&](int index, const std::string &title, const std::string &detail, const std::string &about) {
            ImGui::PushID(index);
            const bool on = s.newTemplate == index;
            const auto t = on ? semi(18) : body(18);
            const ImVec2 a = c->p, b{a.x + c->w, a.y + 42 * u};
            const bool hit = area("choice", a, b);
            const bool twice = hovered() && ImGui::IsMouseDoubleClicked(0);
            if (on)
                bone(plate_shape(a, b, 0), a, b);
            else
                fill(a, b, hovered() ? rgb(0x383c44) : kField);
            fill(a, {a.x + 6 * u, b.y}, kAccent);
            text_within(t, {a.x + 16 * u, a.y}, 42 * u, b.x - 10 * u, on ? kInk : kText, title);
            const float used = width(t, title), w = width(body(16), detail);
            text_within(body(16), {std::max(b.x - 10 * u - w, a.x + 30 * u + used), a.y}, 42 * u, b.x - 9 * u, on ? kInkDim : kDim, detail);
            if (!about.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
            {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
                ImGui::TextUnformatted(about.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
            c->p.y = b.y + 4 * u;
            if (index < 0)
                RSR_TUT_TARGET_RECT("reignite.new_blank", a, b);
            ImGui::PopID();
            if (hit)
            {
                s.newTemplate = index;
                make |= first; // nothing to lose or to add to: 1 click starts
            }
            make |= twice;
        };
        choice(-1, "Blank", "1 empty element", "");
        for (int i = 0; i < int(s.templates.size()); ++i)
        {
            const auto &t = s.templates[std::size_t(i)];
            if (!t.empty) // the first row already starts with nothing
                choice(i, t.title.empty() ? t.id : t.title, t.summary, t.description);
        }
        if (!s.templateError.empty())
            c->note("Templates unavailable", s.templateError, kErr);
    }
    const bool named = !s.newName.empty();
    const int hit = first ? action_bar({{"Create", named, true}}) : action_bar({{"Create", named, true}, {"Add to current document", named}});
    const bool append = hit == 1;
    if ((hit >= 0 || make) && !s.newName.empty())
    {
        auto run = [name = s.newName, index = s.newTemplate, append] {
            auto &s = ui();
            try
            {
                std::vector<EfctDefinition> defs;
                defs.push_back(index >= 0 && index < int(s.templates.size())
                                   ? ee::instantiate(s.templates[std::size_t(index)], name)
                                   : ee::make_definition(name));
                adopt_document(std::move(defs), append, {}, 0, false);
                s.status = "Created " + name;
            }
            catch (const std::exception &x)
            {
                s.error = x.what();
            }
        };
        append ? run() : guard_discard(run);
        if (s.dock == "New EFCT")
            s.dock.clear();
    }
}
// What the open list shows for an effect: read once, when its card is first drawn.
struct AssetGlance
{
    std::string material;
    ImU32 tint = kBone;
    std::size_t elements = 0;
};
const AssetGlance &asset_glance(const PackageSet &set, const AssetRef &ref)
{
    static std::map<std::pair<std::size_t, std::size_t>, AssetGlance> seen;
    static std::weak_ptr<const std::vector<Package>> of;
    if (of.lock() != set)
    {
        seen.clear();
        of = set;
    }
    auto [it, fresh] = seen.try_emplace({ref.package, ref.asset});
    if (fresh)
        try
        {
            const auto def = inspect_efct((*set)[ref.package], (*set)[ref.package].assets[ref.asset]);
            it->second.elements = def.elements.size();
            for (const auto &el : def.elements)
                if (!el.material.empty())
                {
                    it->second.material = el.material;
                    it->second.tint = element_tint(el);
                    break;
                }
        }
        catch (const std::exception &)
        {
            it->second = {}; // opening it reports why it cannot be read
        }
    return it->second;
}
void open_sheet(const State &st)
{
    auto &s = ui();
    const float u = sc();
    const auto set = active_packages(st);
    rebuild_assets(set);
    if (s.assetsShownFor != s.assetFilter)
    {
        s.assetsShown.clear();
        for (int i = 0; i < int(s.efctAssets.size()); ++i)
            if (s.assetFilter.empty() || matches(s.efctAssets[std::size_t(i)].label, s.assetFilter))
                s.assetsShown.push_back(i);
        s.assetsShownFor = s.assetFilter;
    }
    const auto &shown = s.assetsShown;
    bool open = false;
    {
        const ImVec2 origin = ImGui::GetWindowPos(), at = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetWindowSize().x - 40 * u;
        input("##filter", "Filter by name", &s.assetFilter, {origin.x + 20 * u, at.y}, w, ImGui::IsWindowAppearing(), true);
        std::string count = counted(shown.size(), "effect", "effects");
        if (shown.size() != s.efctAssets.size())
            count += " of " + grouped(s.efctAssets.size());
        text(body(16), {origin.x + 20 * u, at.y + 40 * u}, 24 * u, kDim, count);
        if (s.docs.size())
        {
            const char *label = "Add to current document";
            if (check("append", label, {origin.x + 20 * u + w - width(body(16), label) - 40 * u, at.y + 40 * u}, s.assetAppend, true,
                      24, kText, 16))
                s.assetAppend = !s.assetAppend;
        }
        ImGui::SetCursorScreenPos({at.x, at.y + 72 * u});
        Sheet c;
        if (s.efctAssets.empty())
            c->lines(s.loader.valid() ? "Loading packages." : "No effects in the loaded packages. Use File, Open RPak to load one.");
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()), 78 * u);
        const float top = c->p.y;
        while (clip.Step())
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
            {
                const int i = shown[std::size_t(row)];
                const auto &ref = s.efctAssets[std::size_t(i)];
                const auto &package = (*set)[ref.package];
                const auto &asset = package.assets[ref.asset];
                const auto &glance = asset_glance(set, ref);
                const ImVec2 a{c->p.x, top + float(row) * 78 * u}, b{a.x + c->w, a.y + 72 * u};
                ImGui::PushID(i);
                if (area("asset", a, b))
                    s.assetPick = i;
                if (hovered() && ImGui::IsMouseDoubleClicked(0))
                    open = true;
                const bool on = s.assetPick == i;
                if (on)
                    fill(plate_shape(a, b, 12 * u), kAccent);
                else
                    bone(plate_shape(a, b, 12 * u), a, b);
                if (!on && hovered())
                    fill(plate_shape(a, b, 12 * u), rgb(0xffffff, 90));
                fill(a, {a.x + 104 * u, b.y}, kStage);
                if (!draw_picture(material_picture(set, glance.material), a, {a.x + 104 * u, b.y}, glance.tint))
                    kit::draw_icon(dl(), kit::Icon::Bolt, {a.x + 52 * u, a.y + 36 * u}, 26 * u, kDim);
                text_within(semi(18), {a.x + 116 * u, a.y + 12 * u}, 24 * u, b.x - 14 * u, on ? kOnAccent : kInk,
                            asset.name.empty() ? hex64(asset.guid) : asset.name);
                text_within(body(16), {a.x + 116 * u, a.y + 37 * u}, 20 * u, b.x - 8 * u, on ? kOnAccentDim : kInkDim,
                            counted(glance.elements, "element", "elements") + ", " + path_text(package.path.filename()));
                if (hovered())
                    ImGui::SetTooltip("%s", asset.name.c_str());
                ImGui::PopID();
            }
        clip.End();
        c->p.y = std::max(c->p.y, top + float(shown.size()) * 78 * u);
    }
    // Open acts on a row of the list as it is now, never on one the filter hides.
    const bool picked = std::ranges::binary_search(shown, s.assetPick);
    const int hit = action_bar({{"Open", picked, true}, {"Close"}});
    if (hit == 1)
        close_dock();
    if ((open || hit == 0) && picked)
    {
        const auto ref = s.efctAssets[std::size_t(s.assetPick)];
        s.dock.clear();
        forget_error();
        if (s.assetAppend && !s.docs.empty())
            open_asset(set, ref.package, ref.asset, true);
        else
            guard_discard([set, ref] { open_asset(set, ref.package, ref.asset, false); });
    }
}
void discard_sheet()
{
    auto &s = ui();
    {
        Sheet c;
        c->note("Unsaved changes", (current() ? current()->def.name : std::string("The document")) +
                                       " has changes that are not saved. Discarding them cannot be undone.");
    }
    const int hit = action_bar({{"Discard", true, true}, {"Cancel"}});
    if (hit == 0)
    {
        auto run = std::move(s.pendingDiscard);
        s.pendingDiscard = nullptr;
        s.dock.clear(); // what opens next replaces the document; if it cannot be opened, the changes are still here
        if (run)
            run();
    }
    else if (hit == 1)
        close_dock();
}
void result_rows(Column &c, const State &st)
{
    auto &s = ui();
    if (!s.patchError.empty())
    {
        c.heading("Last save");
        c.note("Save failed", s.patchError, kErr);
        return;
    }
    if (!s.patchResult)
        return;
    const auto r = *s.patchResult;
    c.heading("Last save");
    auto line = [&](const char *label, const std::string &value, ImU32 strip, const std::string &hint) {
        c.line(label, {label, value, strip});
        if (!hint.empty())
            tip(hint.c_str());
    };
    auto names = [](const auto &list) {
        std::string out;
        for (const auto &item : list)
            out += (out.empty() ? "" : "\n") + std::string(item);
        return out;
    };
    line("Written", path_text(r.written.filename()), kOk, path_text(r.written));
    line("Backup", r.backup.empty() ? "None" : path_text(r.backup.filename()), kOk, r.backup.empty() ? "" : path_text(r.backup));
    line("Replaced", grouped(r.replaced.size()), kOk, names(r.replaced));
    line("Added", grouped(r.added.size()), kOk, names(r.added));
    line("Warnings", r.warnings.empty() ? "None" : grouped(r.warnings.size()), r.warnings.empty() ? kOk : kWarn, names(r.warnings));
    for (const auto &w : r.warnings)
        c.lines(w, kWarn, 16);
    const float u = sc(), half = (c.w - 8 * u) * .5f;
    c.space(4);
    if (push("research", "Load in ReSearch", c.p, {half, 36 * u}, kPlainButton))
        rsr::universal_queue_map_providers({path_text(r.written, false)});
    RSR_TUT_TARGET("reignite.result.research");
    tip("Load the saved package into ReSearch (keeps this page open).");
    if (push("reload", "Reload result here", {c.p.x + half + 8 * u, c.p.y}, {half, 36 * u}, kPlainButton, !s.loader.valid()))
    {
        std::vector<Package> keep;
        std::error_code ec;
        for (const auto &p : *active_packages(st))
            if (!fs::equivalent(p.path, r.written, ec))
                keep.push_back(p);
        const bool common = std::exchange(s.loadCommon, false);
        start_load({r.written}, std::make_shared<const std::vector<Package>>(std::move(keep)));
        s.loadCommon = common;
        s.dock.clear();
    }
    c.space(44);
    if (push("folder", "Show in folder", c.p, {half, 36 * u}, kPlainButton))
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + r.written.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    if (push("copy", "Copy path", {c.p.x + half + 8 * u, c.p.y}, {half, 36 * u}, kPlainButton))
        ImGui::SetClipboardText(path_text(r.written, false).c_str());
    c.space(44);
}
// Save, its overwrite question and its result are 1 panel; the dock name says which step is asked for.
void save_sheet(const State &st)
{
    auto &s = ui();
    const float u = sc();
    const auto source = path_utf8(s.patchSource);
    std::error_code ec;
    const bool valid = !s.patchSource.empty() && fs::is_regular_file(source, ec);
    const bool asking = s.dock == "Overwrite RPak?", overwrite = s.patchMode == 1;
    auto backup = source;
    backup += L".rut-backup";
    const auto writes = patch_effects(source);
    {
        Sheet c;
        // The shown effect, if it is one of those that are written.
        const Doc *d = writes.empty() ? nullptr : &s.docs[writes[0]];
        for (const auto i : writes)
            if (int(i) == s.sel.doc)
                d = &s.docs[i];
        if (d)
        {
            plate_band(*c, d->def.name.empty() ? "(unnamed)" : d->def.name,
                       writes.size() > 1 ? "and " + counted(writes.size() - 1, "more effect", "more effects") : "Replaces matching assets only",
                       [&](ImVec2 a, ImVec2 b) {
                           fill(a, b, kStage);
                           if (d != current() || !draw_picture(document_picture(), a, b)) // the picture is of the shown effect
                               kit::draw_icon(dl(), kit::Icon::Bolt, centre(a, b), 36 * u, kDim);
                       });
            std::vector<Cell> cells;
            cells.push_back({"Source package", false, false, 40, [&](ImVec2 at, float w) {
                                 ImGui::BeginDisabled(asking);
                                 cell_input(at, w - 92 * u, [&] { return ImGui::InputText("##source", &s.patchSource); });
                                 RSR_TUT_TARGET("reignite.patch.source");
                                 if (push("browse", "Browse", {at.x + w - 82 * u, at.y - 12 * u}, {82 * u, 32 * u},
                                          {kInk, rgb(0x34363a), kText, Face::Body, 16}, !asking))
                                 {
                                     const auto picked = file_dialog(false, L"Source RPak", L"RPak (*.rpak)\0*.rpak\0All files\0*.*\0\0", L"rpak");
                                     if (!picked.empty())
                                         s.patchSource = path_text(picked[0], false), s.patchEvery = false;
                                 }
                                 ImGui::EndDisabled();
                             }});
            ImGui::PushID("save-cells");
            plate_cells(*c, cells);
            ImGui::PopID();
        }
        c->space(10);
        if (!valid)
            c->note("", s.patchSource.empty() ? "Choose the package to save into." : "Source package not found.", kErr);
        if (const auto rest = s.docs.size() - writes.size())
            c->note(counted(rest, "effect is", "effects are") + " not written here",
                    "From another package. Save into that package next.");
        if (asking)
        {
            const bool kept = fs::exists(backup, ec);
            c->note("Overwrite " + path_text(source.filename()) + "?",
                    s.patchBackup ? "Backup: " + path_text(backup) + (kept ? " (already exists; kept as is)" : "")
                                  : std::string("No backup will be made."),
                    s.patchBackup ? kGold : kErr);
            c->note("Only the effects are replaced", "Everything else in the package stays.");
            c->note("Close the game first", "The game keeps its packages open while it runs.");
        }
        else
        {
            c->heading("Write to", "", true);
            const float half = (c->w - 4 * u) * .5f;
            const char *modes[] = {"Save as a copy", "Overwrite the original"};
            fill(c->p, {c->p.x + c->w, c->p.y + 40 * u}, rgb(0x17191d), 6 * u);
            for (int i = 0; i < 2; ++i)
            {
                if (push(modes[i], modes[i], {c->p.x + 2 * u + float(i) * half, c->p.y + 2 * u}, {half, 36 * u},
                         s.patchMode == i ? ButtonLook{kAccent, kHover, kOnAccent, Face::Semi} : kBareButton))
                    s.patchMode = i;
                if (i)
                    RSR_TUT_TARGET("reignite.patch.overwrite");
                else
                    RSR_TUT_TARGET("reignite.patch.copy");
            }
            c->space(50);
            c->check("Keep a backup", &s.patchBackup, overwrite);
            RSR_TUT_TARGET("reignite.patch.backup");
            tip("Keeps the original package beside the new one. Made only the first time.");
            c->check("Also add effects the package does not have", &s.patchAddMissing);
            RSR_TUT_TARGET("reignite.patch.add_missing");
        }
        result_rows(*c, st);
    }
    if (asking)
    {
        const int hit = action_bar({{"Overwrite", valid && !s.saver.valid(), true}, {"Cancel"}});
        if (hit == 0)
        {
            start_patch(source, source, true);
            s.dock.clear();
        }
        else if (hit == 1)
            s.dock = "Save into RPak";
        return;
    }
    const char *label = s.saver.valid() ? "Writing" : overwrite ? "Overwrite..." : "Save copy...";
    const int hit = action_bar({{label, valid && !s.saver.valid() && has_doc(), true}, {"Close"}});
    {
        const float h = 44 * u;
        const ImVec2 o = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
        RSR_TUT_TARGET_RECT("reignite.patch.save", ImVec2(o.x + 20 * u, o.y + z.y - h - 12 * u), ImVec2(o.x + z.x - 110 * u, o.y + z.y - 12 * u));
    }
    if (hit == 1)
        close_dock();
    else if (hit == 0 && overwrite)
        s.openPatchConfirm = true;
    else if (hit == 0)
    {
        const auto picked = file_dialog(true, L"Save patched RPak as", L"RPak (*.rpak)\0*.rpak\0All files\0*.*\0\0", L"rpak");
        if (!picked.empty())
        {
            if (fs::equivalent(source, picked[0], ec))
                s.error = "Choose 'Overwrite the original' to write over the source.";
            else
            {
                start_patch(source, picked[0], false);
                s.dock.clear();
            }
        }
    }
}
void add_operator_sheet()
{
    auto &s = ui();
    const float u = sc();
    if (s.paletteRevision != s.revision || s.paletteDoc < 0 || s.paletteDoc >= int(s.docs.size()))
    {
        s.dock.clear();
        return;
    }
    auto &el = s.docs[std::size_t(s.paletteDoc)].def.elements[std::size_t(s.paletteElement)];
    const auto *sc_ = schema();
    const ImVec2 origin = ImGui::GetWindowPos(), at = ImGui::GetCursorScreenPos();
    const float left = origin.x + 20 * u, w = ImGui::GetWindowSize().x - 40 * u;
    input("##filter", "Search operators", &s.paletteFilter, {left, at.y}, w, ImGui::IsWindowAppearing(), true);
    RSR_TUT_TARGET("reignite.palette_filter");
    float y = at.y + 44 * u;
    const auto found = [&s](const ee::OperatorSchema &o) { return s.paletteFilter.empty() || matches(o.name, s.paletteFilter); };
    if (sc_)
    {
        const float tw = (w - 12 * u) / 3;
        for (int i = 0; i < int(std::size(displayGroups)); ++i)
        {
            const int g = displayGroups[i];
            const ImVec2 a{left + float(i % 3) * (tw + 6 * u), y + float(i / 3) * 58 * u}, b{a.x + tw, a.y + 52 * u};
            ImGui::PushID(g);
            const bool on = s.paletteGroup == g;
            if (area("group", a, b))
                s.paletteGroup = on ? -1 : g; // again: every group
            ImGui::PopID();
            fill(a, b, on ? kGroupColors[g] : hovered() ? rgb(0x383c44) : kField);
            fill(a, {b.x, a.y + 6 * u}, kGroupColors[g]);
            const auto of_group = sc_->in_group(g);
            const auto count = grouped(std::size_t(std::ranges::count_if(of_group, [&](const auto *o) { return found(*o); })));
            text_within(on ? semi(17) : body(17), {a.x + 10 * u, a.y + 6 * u}, 46 * u, b.x - 14 * u - width(saira(17), count),
                        on ? kInk : kText, ee::kGroupNames[g]);
            text_right(saira(17), b.x - 10 * u, a.y + 6 * u, 46 * u, on ? kInk : kText, count);
        }
        y += 122 * u;
    }
    ImGui::SetCursorScreenPos({at.x, y});
    const ee::OperatorSchema *picked = nullptr, *chosen = nullptr; // chosen: selected and visible in the list
    {
        Sheet c;
        RSR_TUT_TARGET_WINDOW("reignite.palette_list");
        if (!sc_)
            c->note("Operator settings are missing", "Install RUT again. " + s.schemaError, kErr);
        std::size_t listed = 0;
        for (int g : displayGroups)
        {
            if (!sc_ || (s.paletteGroup >= 0 && s.paletteGroup != g))
                continue;
            for (const auto *o : sc_->in_group(g))
            {
                if (!found(*o))
                    continue;
                ++listed;
                const ImVec2 a = c->p, b{a.x + c->w, a.y + 36 * u};
                if (!ImGui::IsRectVisible(a, b))
                {
                    c->p.y = b.y + 4 * u;
                    continue;
                }
                ImGui::PushID(g);
                const bool loads = engine_loads(o->name, g);
                Row r{o->name, loads ? std::string() : "not in game",
                      kGroupColors[g]};
                r.rightColor = loads ? kDim : kErr;
                r.selected = s.palettePickGroup == g && s.palettePick == o->name;
                if (c->line(o->name.c_str(), r))
                {
                    s.palettePick = o->name;
                    s.palettePickGroup = g;
                }
                if (r.selected)
                {
                    chosen = o;
                    if (hovered() && ImGui::IsMouseDoubleClicked(0))
                        picked = o;
                }
                if (loads)
                    RSR_TUT_TARGET_N("reignite.palette.", o->name);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
                {
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
                    ImGui::TextUnformatted(o->name.c_str());
                    if (!loads)
                        ImGui::TextUnformatted("The game does not have this operator and skips it.");
                    if (const auto *help = op_help(o->name))
                        ImGui::TextUnformatted(help->c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
        }
        if (sc_ && !listed)
            c->lines("No operator found.");
    }
    const std::string add = "Add to " + el.name;
    const int hit = action_bar({{add.c_str(), chosen != nullptr, true}, {"Close"}});
    if (hit == 0)
        picked = chosen;
    else if (hit == 1)
        close_dock();
    if (picked)
    {
        const int into = s.palettePickGroup;
        auto &list = el.groups[std::size_t(into)];
        list.push_back(ee::make_operator(*picked));
        s.sel = {s.paletteDoc, s.paletteElement, into, int(list.size()) - 1, -1};
        commit(s.paletteDoc, "Add " + picked->name);
        s.dock.clear();
    }
}
void packages_sheet(const State &st)
{
    auto &s = ui();
    const auto set = active_packages(st);
    {
        Sheet c;
        const bool research = (!s.packages || s.packages->empty()) && st.ruiPackages && !st.ruiPackages->empty();
        if (research)
            c->lines("Using ReSearch's loaded packages.");
        if (set->empty())
            c->lines("No packages loaded.");
        for (std::size_t i = 0; i < set->size(); ++i)
        {
            const auto &p = (*set)[i];
            ImGui::PushID(int(i));
            c->line("package", {path_text(p.path.filename()), counted(p.assets.size(), "asset", "assets")});
            tip(path_text(p.path).c_str());
            ImGui::PopID();
        }
        c->space(8);
        c->check("Load the game's shared materials", &s.loadCommon);
        RSR_TUT_TARGET("reignite.packages.common");
        tip("Many effects use materials from this game package. RUT finds it by itself.");
    }
    const int hit = action_bar({{"Add RPak", !s.loader.valid(), true}, {"Clear", has_own_packages()}, {"Close"}});
    if (hit == 0)
    {
        s.dock.clear();
        open_rpak_dialog();
    }
    else if (hit == 1)
    {
        s.packages.reset();
        schedule_compile();
    }
    else if (hit == 2)
        close_dock();
}
void points_sheet(const State &st)
{
    auto &s = ui();
    {
        Sheet c;
        auto *d = current();
        std::size_t total = 0;
        const auto set = active_packages(st);
        const auto &looks = element_looks();
        for (int e = 0; d && e < int(d->def.elements.size()); ++e)
        {
            auto &el = d->def.elements[std::size_t(e)];
            bool headed = false;
            for (int g : displayGroups)
                for (int o = 0; o < int(el.groups[std::size_t(g)].size()); ++o)
                {
                    auto &op = el.groups[std::size_t(g)][std::size_t(o)];
                    const auto points = plain_help().points.find(op.name);
                    if (points == plain_help().points.end())
                        continue;
                    ++total;
                    const float u = sc();
                    if (!headed)
                    {
                        headed = true;
                        c->space(e ? 10.f : 0.f);
                        element_picture(set, el, std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : kBone, c->p,
                                        {c->p.x + 36 * u, c->p.y + 36 * u});
                        text_within(saira(18), {c->p.x + 46 * u, c->p.y}, 36 * u, c->p.x + c->w, kWhite, el.name);
                        c->space(42);
                    }
                    ImGui::PushID(e);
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
                    if (!points->second.use.empty())
                        c->lines(points->second.use, kDim, 16);
                    std::vector<Cell> cells;
                    if (const auto *os = op_schema(op, g))
                        for (const auto &f : os->fields)
                            if (std::ranges::count(points->second.settings, f.offset) &&
                                std::size_t(f.offset) + f.size <= op.payload.size())
                                cells.push_back(field_cell(
                                    f, [&f, &op] { return ee::read_field(f, op); },
                                    [&f, &op](const ee::Value &v) { ee::write_field(f, op, v); }, std::nullopt,
                                    &op.payload, op.name + ": ", nullptr, c->w));
                    plate_cells(*c, cells);
                    c->space(10);
                    ImGui::PopID();
                    ImGui::PopID();
                    ImGui::PopID();
                }
        }
        if (!total)
            c->lines("No operator of this effect uses a control point.");
    }
    if (action_bar({{"Done", true, true}}) == 0)
        close_dock();
}
// Scrolls to the section the panel was opened for.
void jump_to(Column &c, const char *section)
{
    static std::string seen;
    static int frame = 0;
    auto &s = ui();
    if (s.dock != section)
        return;
    if (seen != s.dock || ImGui::GetFrameCount() > frame + 1)
    {
        ImGui::SetCursorScreenPos(c.p);
        ImGui::SetScrollHereY(0);
        seen = s.dock;
    }
    frame = ImGui::GetFrameCount();
}
void scene_sheet()
{
    auto &s = ui();
    {
        Sheet c;
        if (!s.scene)
            c->lines("The preview is not running.");
        else
        {
            auto now = scene_lighting_settings(s.scene);
            const auto before = now;
            bool changed = false;
            jump_to(*c, "Lighting");
            c->heading("Lighting", "", true);
            changed |= c->slider("Ambient light", &now.ambient, 0, 2, "%.2f");
            changed |= c->color("Ambient color", now.ambient_color.data(), 3);
            changed |= c->slider("Key light", &now.key_intensity, 0, 4, "%.2f");
            changed |= c->color("Key color", now.key_color.data(), 3);
            const char *axes[] = {"Key direction X", "Key direction Y", "Key direction Z"};
            for (int i = 0; i < 3; ++i)
                changed |= c->slider(axes[i], &now.key_direction[std::size_t(i)], -1, 1, "%.2f");
            changed |= c->slider("Fill light", &now.fill_intensity, 0, 2, "%.2f");
            jump_to(*c, "Environment");
            const auto env = scene_environments(s.scene);
            c->heading("Environment", env.from_game ? "From the game" : "Studio");
            changed |= c->check("Reflections", &now.reflections);
            changed |= c->check("Use reflections from the loaded packages", &now.use_game_environment, now.reflections);
            {
                const float u = sc();
                auto name = [&](std::uint64_t guid) {
                    std::map<std::string, std::size_t> seen;
                    for (const auto &item : env.cubemaps)
                        if (const auto n = ++seen[item.package]; item.guid == guid)
                            return item.package + ", " + std::to_string(n);
                    return std::string("Automatic");
                };
                ImGui::BeginDisabled(!now.reflections || !now.use_game_environment);
                FieldStyle style(36, 17);
                ImGui::SetCursorScreenPos(c->p);
                ImGui::SetNextItemWidth(c->w);
                if (ImGui::BeginCombo("##environment", name(now.environment_guid).c_str()))
                {
                    if (ImGui::Selectable("Automatic", !now.environment_guid))
                    {
                        now.environment_guid = 0;
                        changed = true;
                    }
                    for (const auto &item : env.cubemaps)
                        if (ImGui::Selectable(name(item.guid).c_str(), item.guid == now.environment_guid))
                        {
                            now.environment_guid = item.guid;
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                c->p.y += 40 * u;
            }
            if (!env.error.empty())
            {
                c->note("The reflections could not be loaded", env.error, kErr);
                if (push("retry", "Try again", c->p, {c->w, 36 * sc()}, kPlainButton))
                    scene_environments(s.scene, true);
                c->space(40);
            }
            changed |= c->slider("Strength", &now.reflection_strength, 0, 2, "%.2f", now.reflections);
            jump_to(*c, "Bloom and exposure");
            c->heading("Bloom and exposure");
            changed |= c->check("Bloom", &now.bloom);
            ImGui::PushID("bloom");
            changed |= c->slider("Strength", &now.bloom_strength, 0, 1.5f, "%.2f", now.bloom);
            changed |= c->slider("Threshold", &now.bloom_threshold, .1f, 4, "%.2f", now.bloom);
            changed |= c->slider("Radius", &now.bloom_radius, .5f, 3, "%.2f", now.bloom);
            ImGui::PopID();
            changed |= c->slider("Exposure", &now.exposure, .25f, 3, "%.2f");
            c->space(8);
            if (push("reset", "Reset to the preview's own light", c->p, {c->w, 36 * sc()}, kPlainButton))
            {
                now = SceneLighting{};
                changed = true;
            }
            c->space(40);
            if (changed)
                try
                {
                    set_scene_lighting(s.scene, now);
                }
                catch (const std::exception &x)
                {
                    s.error = x.what();
                    set_scene_lighting(s.scene, before);
                }
        }
    }
    if (action_bar({{"Done", true, true}}) == 0)
        close_dock();
}
void look_sheet()
{
    auto &s = ui();
    {
        Sheet c;
        if (!s.scene)
            c->lines("The preview is not running.");
        else
        {
            auto now = scene_effect_options(s.scene);
            bool changed = false;
            jump_to(*c, "Visualization");
            c->heading("Visualization", "Preview only, never saved", true);
            changed |= c->color("Particle lighting", now.particle_lighting.data(), 3);
            tip("Local lighting sample for the authored Color Random blend. The game uses a world-light query.");
            changed |= c->slider("Size", &now.size, .05f, 2, "%.2fx");
            changed |= c->slider("Brightness", &now.brightness, .05f, 10, "%.2fx");
            changed |= c->color("Tint", now.tint.data(), 4);
            tip("Tint multiplies the authored color.");
            c->heading("Preview window");
            if (now.looping)
                changed |= c->slider("Length", &now.window, now.window_least, now.window_limit, "%.2f s");
            else
                c->line("length", {"Length", seconds(now.window) + " s"});
            c->line("looping", {"Looping emitter", now.looping ? "Yes" : "No"});
            if (changed)
                set_scene_effect_options(s.scene, now);
            jump_to(*c, "Weapon view");
            c->heading("Weapon view", "From the weapon config");
            FieldStyle style(32, 17);
            raw_block(*c, [&] {
                ImGui::PushItemWidth(c->w * .55f);
                scene_viewmodel_tool_options(s.scene);
                ImGui::PopItemWidth();
            });
        }
    }
    if (action_bar({{"Done", true, true}}) == 0)
        close_dock();
}
void aside_background()
{
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    fill(origin, {origin.x + size.x, origin.y + size.y}, kAside);
    fill(origin, {origin.x + 3 * sc(), origin.y + size.y}, kBorder);
}
void dock_panel(const State &st)
{
    auto &s = ui();
    const float u = sc();
    RSR_TUT_TARGET_WINDOW("reignite.task");
    const std::string dock = s.dock;
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    const auto *sc_ = schema();
    std::string title = dock, right;
    if (dock == "New EFCT")
        title = "New effect";
    else if (dock == "Open EFCT asset")
        title = "Open an effect";
    else if (dock == "Save into RPak" || dock == "Overwrite RPak?" || dock == "RPak save result")
        title = "Save into RPak";
    else if (dock == "Add operator" && sc_)
    {
        std::size_t n = 0;
        for (int g = 0; g < kGroups; ++g)
            n += sc_->in_group(g).size();
        right = grouped(n) + " in Season 3";
    }
    else if (dock == "Lighting" || dock == "Environment" || dock == "Bloom and exposure")
        title = "Scene";
    else if (dock == "Visualization" || dock == "Weapon view")
        title = "Preview look";
    text(saira(24), {origin.x + 20 * u, origin.y + 12 * u}, 40 * u, kWhite, title);
    if (!right.empty())
        text(body(16), {origin.x + 32 * u + width(saira(24), title), origin.y + 14 * u}, 40 * u, kDim, right);
    ButtonLook close = kBareButton;
    close.icon = kit::Icon::Close;
    if (push("close", "", {origin.x + size.x - 52 * u, origin.y + 16 * u}, {32 * u, 32 * u}, close))
    {
        close_dock();
        return;
    }
    ImGui::SetCursorScreenPos({origin.x + 20 * u, origin.y + 62 * u});
    ImGui::PushID(title.c_str());
    if (dock == "New EFCT")
        new_sheet();
    else if (dock == "Open EFCT asset")
        open_sheet(st);
    else if (dock == "Discard changes?")
        discard_sheet();
    else if (title == "Save into RPak")
        save_sheet(st);
    else if (dock == "Add operator")
        add_operator_sheet();
    else if (dock == "Packages")
        packages_sheet(st);
    else if (dock == "Control points")
        points_sheet(st);
    else if (title == "Scene")
        scene_sheet();
    else if (title == "Preview look")
        look_sheet();
    else
    {
        ImGui::Dummy({});
        s.dock.clear();
    }
    ImGui::PopID();
}
