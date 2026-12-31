// The right side of the workshop: bone data plates for operators, elements and effects, and the task panels.
// Included inside EfctEditorWorkspace after universal_efct_workshop.inl.
constexpr float kAsideWidth = 440;

// ---- settings --------------------------------------------------------------------------------------------------------
struct Cell
{
    std::string label;
    bool wide = false, changed = false; // wide: the value goes below its name
    float height = 40;
    std::function<void(ImVec2 at, float w)> draw; // the value, beside its name; the first line is 26 high
    std::function<void()> reset;                  // in the right click menu when set
    std::function<void()> tooltip;
    std::function<void()> menu; // more entries for the right click menu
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
// What the search looks for; the part of a name that matches is drawn in the accent.
std::string &highlighted()
{
    static std::string words;
    return words;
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
        // Far outside the view only the room is kept, except for the value being changed.
        if (!ImGui::IsRectVisible(at, end) && !ImGui::IsAnyItemActive())
        {
            c.p.y = end.y;
            continue;
        }
        ImGui::PushID(int(i));
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy({std::max(1.f, stacked ? c.w : label - 8 * u), (stacked ? 28 : 40) * u});
        if (cell.tooltip)
            cell.tooltip();
        const auto name = body(18);
        text_within(name, {at.x, at.y}, (stacked ? 28 : 40) * u, stacked ? end.x : at.x + label - 6 * u, kText, cell.label);
        if (const auto found = highlighted().empty() ? std::string::npos : lower(cell.label).find(lower(highlighted()));
            found != std::string::npos)
        {
            const float x = at.x + width(name, cell.label.substr(0, found));
            text_within(name, {x, at.y}, (stacked ? 28 : 40) * u, stacked ? end.x : at.x + label - 6 * u, kAccent,
                        cell.label.substr(found, highlighted().size()));
        }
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
            if (cell.menu)
                cell.menu();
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
                 const Bytes *raw, const FieldDoc *doc, ImVec2 at, float w, bool compact = false);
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
                 const Bytes *raw, const FieldDoc *doc, ImVec2 at, float w, bool compact)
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
        if (!compact)
            changed = cell_input({at.x + 54 * u, at.y}, w - 54 * u, [&] {
            return ImGui::ColorEdit4("##value", c,
                                     ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoPicker |
                                         ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_Uint8 |
                                         ImGuiColorEditFlags_NoOptions);
        });
        done = !compact && ImGui::IsItemDeactivatedAfterEdit();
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

#include "universal_efct_settings.inl"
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
// Length, speed and randomness of the preview; in the speed popup and in Look.
void playback_options(Column &c)
{
    auto &s = ui();
    c.slider("Speed", &s.speed, .05f, 4, "%.2fx");
    if (!s.scene)
        return;
    auto now = scene_effect_options(s.scene);
    bool changed = false;
    if (now.looping && now.window_limit > now.window_least)
        changed |= c.slider("Length", &now.window, now.window_least, now.window_limit, "%.2f s");
    else
        c.line("length", {"Length", seconds(now.window) + " s"});
    std::vector<Cell> cells(1);
    cells[0].label = "Random seed";
    cells[0].tooltip = [] { tip("The same number gives the same particles. The game picks its own."); };
    cells[0].draw = [&](ImVec2 at, float w) {
        value_box(at, w);
        changed |= drag_text("##seed", std::to_string(now.seed), at, w - 6 * sc(), 25 * sc(), body(18), kText, [&](const char *id) {
            const std::uint32_t low = 0, high = INT_MAX;
            return ImGui::DragScalar(id, ImGuiDataType_U32, &now.seed, .2f, &low, &high, "%u", ImGuiSliderFlags_AlwaysClamp);
        });
    };
    plate_cells(c, cells);
    if (changed)
        set_scene_effect_options(s.scene, now);
}
// Light, camera and playback of the preview. None of it is in the effect.
void look_sheet()
{
    auto &s = ui();
    bool reset = false;
    {
        Sheet c;
        if (!s.scene)
            c->lines("The preview is not running.");
        else
        {
            auto light = scene_lighting_settings(s.scene);
            const auto before = light;
            auto effect = scene_effect_options(s.scene);
            bool lit = false, changed = false;
            const auto env = scene_environments(s.scene);
            c->heading("Light", "", true);
            lit |= c->slider("Ambient light", &light.ambient, 0, 2, "%.2f");
            lit |= c->slider("Key light", &light.key_intensity, 0, 4, "%.2f");
            lit |= c->slider("Fill light", &light.fill_intensity, 0, 2, "%.2f");
            std::vector<Cell> cells(1);
            cells[0].label = "Environment";
            cells[0].tooltip = [] { tip("What the particles reflect. The choices come from the loaded packages."); };
            cells[0].draw = [&](ImVec2 at, float w) {
                const auto name = [&](std::uint64_t guid) {
                    std::map<std::string, std::size_t> seen;
                    for (const auto &item : env.cubemaps)
                        if (const auto n = ++seen[item.package]; item.guid == guid)
                            return item.package + ", " + std::to_string(n);
                    return std::string("Automatic");
                };
                const char *none = "None", *studio = "Studio";
                value_list("##environment", !light.reflections ? none : !light.use_game_environment ? studio : name(light.environment_guid),
                           at, w, [&] {
                               const auto pick = [&](const std::string &label, bool on, bool reflections, bool game, std::uint64_t guid) {
                                   if (!ImGui::Selectable(label.c_str(), on))
                                       return;
                                   light.reflections = reflections;
                                   light.use_game_environment = game;
                                   light.environment_guid = guid;
                                   lit = true;
                               };
                               const bool game = light.reflections && light.use_game_environment;
                               pick("Automatic", game && !light.environment_guid, true, true, 0);
                               pick(studio, light.reflections && !light.use_game_environment, true, false, light.environment_guid);
                               pick(none, !light.reflections, false, light.use_game_environment, light.environment_guid);
                               for (const auto &item : env.cubemaps)
                                   pick(name(item.guid), game && item.guid == light.environment_guid, true, true, item.guid);
                           });
            };
            plate_cells(*c, cells);
            if (!env.error.empty())
            {
                c->note("The reflections could not be loaded", env.error, kErr);
                if (push("retry", "Try again", c->p, {push_width("Try again", kPlainButton), 36 * sc()}, kPlainButton))
                    scene_environments(s.scene, true);
                c->space(40);
            }
            c->heading("Camera");
            lit |= c->slider("Exposure", &light.exposure, .25f, 3, "%.2f");
            float bloom = light.bloom ? light.bloom_strength : 0;
            if (c->slider("Bloom", &bloom, 0, 1.5f, "%.2f"))
            {
                light.bloom = bloom > 0;
                light.bloom_strength = bloom;
                lit = true;
            }
            changed |= c->slider("Fly speed", &effect.camera_speed, effect.camera_speed_least, effect.camera_speed_limit, "%.4g");
            c->heading("Show");
            bool grid = false, axes = false, first = false, frame = false, game = false;
            scene_orientation_helpers(s.scene, grid, axes);
            scene_projection_flags(s.scene, first, frame, game);
            if (c->check("Grid", &grid) | c->check("Axes", &axes))
                set_scene_orientation_helpers(s.scene, grid, axes);
            if (c->check("16:9 frame", &frame, first))
                scene_projection_flags(s.scene, first, frame, game, true);
            if (!first)
                tip("Turn on First-person view in Weapon first.");
            c->space(12);
            if (fold(*c, "particles", "Particles", "Size, brightness, tint"))
            {
                changed |= c->slider("Size", &effect.size, .05f, 2, "%.2fx");
                changed |= c->slider("Brightness", &effect.brightness, .05f, 10, "%.2fx");
                changed |= c->color("Tint", effect.tint.data(), 4);
                changed |= c->color("Particle light", effect.particle_lighting.data(), 3);
                tip("The light at the place of the effect. The game reads it from the map.");
                c->space(8);
            }
            if (changed)
                set_scene_effect_options(s.scene, effect);
            if (fold(*c, "playback", "Playback", "Length, speed, seed"))
            {
                playback_options(*c);
                c->space(8);
            }
            if (fold(*c, "light", "More light settings", "Color, direction, reflections"))
            {
                lit |= c->color("Ambient color", light.ambient_color.data(), 3);
                lit |= c->color("Key color", light.key_color.data(), 3);
                const char *axis[] = {"Key direction X", "Key direction Y", "Key direction Z"};
                for (int i = 0; i < 3; ++i)
                    lit |= c->slider(axis[i], &light.key_direction[std::size_t(i)], -1, 1, "%.2f");
                lit |= c->slider("Reflections", &light.reflection_strength, 0, 2, "%.2f", light.reflections);
                lit |= c->slider("Bloom threshold", &light.bloom_threshold, .1f, 4, "%.2f", light.bloom);
                lit |= c->slider("Bloom radius", &light.bloom_radius, .5f, 3, "%.2f", light.bloom);
            }
            if (lit)
                try
                {
                    set_scene_lighting(s.scene, light);
                }
                catch (const std::exception &x)
                {
                    s.error = x.what();
                    set_scene_lighting(s.scene, before);
                }
        }
    }
    reset = action_bar({{"Reset to default", s.scene != nullptr, false}}) == 0;
    if (reset && s.scene)
    {
        set_scene_lighting(s.scene, SceneLighting{});
        set_scene_effect_options(s.scene, SceneEffectOptions{.seed = 0,
                                                             .window = scene_effect_options(s.scene).window,
                                                             .camera_speed = scene_effect_options(s.scene).camera_speed});
        set_scene_orientation_helpers(s.scene, false, false);
        s.speed = 1;
    }
}
// A weapon to see the effect on.
void weapon_sheet()
{
    auto &s = ui();
    Sheet c(false);
    if (!s.scene)
    {
        c->lines("The preview is not running.");
        return;
    }
    FieldStyle style(32, 17);
    raw_block(*c, [&] {
        ImGui::PushItemWidth(c->w * .55f);
        scene_viewmodel_tool_options(s.scene);
        ImGui::PopItemWidth();
    });
}
void aside_background()
{
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    fill(origin, {origin.x + size.x, origin.y + size.y}, kPanel);
    fill(origin, {origin.x + sc(), origin.y + size.y}, kLine);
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
    else if (dock == "Weapon view")
        title = "Weapon";
    const bool preview = dock == "Look" || dock == "Control points" || dock == "Weapon view";
    ButtonLook back = kBareButton;
    back.icon = kit::Icon::ChevronLeft;
    const bool closed = push("close", "", {origin.x + 12 * u, origin.y + 14 * u}, {36 * u, 36 * u}, back);
    tip("Back (Esc)");
    if (closed)
    {
        close_dock();
        return;
    }
    const float left = origin.x + 56 * u, edge = origin.x + size.x - 16 * u;
    text_within(saira(24), {left, origin.y + 12 * u}, 40 * u, edge, kWhite, title);
    const std::string sub = preview ? "Preview only, never saved" : right;
    if (!sub.empty())
        text_within(body(16), {left, origin.y + 46 * u}, 22 * u, edge, kDim, sub);
    ImGui::SetCursorScreenPos({origin.x + 20 * u, origin.y + (sub.empty() ? 62 : 80) * u});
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
    else if (dock == "Look")
        look_sheet();
    else if (dock == "Weapon view")
        weapon_sheet();
    else
    {
        ImGui::Dummy({});
        s.dock.clear();
    }
    ImGui::PopID();
}
