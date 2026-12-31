// The workshop: header, element rack, preview with its bench, operator lanes and the footer.
// Included inside EfctEditorWorkspace after the row edits.
using namespace art;

void curved_arrow(ImVec2 c, float r, bool left, ImU32 color)
{
    auto *d = dl();
    const float m = left ? 1.f : -1.f, w = std::max(1.5f, r * .22f);
    // Half circle open to the side the arrow points to.
    const ImVec2 mid{c.x + m * r * .1f, c.y + r * .15f};
    d->PathClear();
    for (int i = 0; i <= 14; ++i)
    {
        const float a = -IM_PI * .5f + IM_PI * float(i) / 14;
        d->PathLineTo({mid.x + m * std::cos(a) * r * .62f, mid.y + std::sin(a) * r * .55f});
    }
    d->PathLineTo({mid.x - m * r * .4f, mid.y + r * .55f});
    d->PathStroke(color, 0, w);
    d->PathClear();
    const ImVec2 tip{mid.x - m * r * .85f, mid.y - r * .55f};
    d->AddLine({mid.x, tip.y}, {tip.x + m * r * .2f, tip.y}, color, w);
    d->AddTriangleFilled(tip, {tip.x + m * r * .5f, tip.y - r * .42f}, {tip.x + m * r * .5f, tip.y + r * .42f}, color);
}
bool round_tool(const char *id, ImVec2 a, float size, const std::string &hint, bool enabled)
{
    const bool hit = area(id, a, {a.x + size, a.y + size}, enabled);
    RSR_TUT_TARGET_N("reignite.button.", id);
    if (enabled && hovered())
        fill(a, {a.x + size, a.y + size}, rgb(0xffffff, 26), 5 * sc());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", hint.c_str());
    return hit;
}
void help_menu()
{
    ImGui::TextDisabled("Shortcuts are editable in Settings > Keymap.");
    for (const char *id : {"app.command_palette", "efct.play_pause", "efct.toggle_outliner", "efct.toggle_properties",
                           "efct.toggle_stack", "efct.add_operator", "efct.maximize"})
    {
        const int i = rsr::keys::find(id);
        if (i < 0)
            continue;
        const std::string k = rsr::keys::labels(id);
        ImGui::MenuItem(rsr::keys::actions()[i].label.c_str(), k.c_str(), false, false);
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Hold the right mouse button in the preview to look, wheel to zoom.");
}
void header_bar(const State &st)
{
    auto &s = ui();
    const float u = sc();
    kit::MetricsScope compact;
    auto &m = compact.values();
    m.header_h = 48 * u;
    m.control_h = 32 * u;
    const ImVec2 bar = ImGui::GetCursorScreenPos();
    const float total = ImGui::GetContentRegionAvail().x, h = 48 * u;
    kit::Module next = kit::Module::ReIgnite;
    kit::area_header_begin("efct-menubar", kit::Module::ReIgnite, &next);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, rgb(0x24272d));
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(0x41454e));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, rgb(0xe0773c, 64));
    const auto menuType = body(19);
    ImGui::PushFont(menuType.font, menuType.size);
    for (const char *menu : {"File", "Edit", "Add", "View", "Scene", "Playback", "Help"})
        if (kit::header_menu_begin(menu))
        {
            if (!std::strcmp(menu, "Help"))
                help_menu();
            else
                command_menu(menu, st);
            kit::header_menu_end();
        }
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    float x = ImGui::GetCursorScreenPos().x + 6 * u;
    const float y = bar.y + 8 * u, box = 32 * u;
    auto line = [&](float at) { fill({at, bar.y + 12 * u}, {at + u, bar.y + 36 * u}, rgb(0x41454e)); };
    // Right side, from the edge inwards.
    ButtonLook json = kPlainButton, pak = kAccentButton;
    pak.icon = kit::Icon::Upload;
    float right = bar.x + total - 16 * u;
    const float pakW = push_width("Save into RPak", pak), jsonW = push_width("Save JSON", json);
    // Where the menus leave no room for a button, its command is in the File menu.
    if (right - pakW > x)
    {
        right -= pakW;
        if (push("save-rpak", "Save into RPak", {right, y}, {pakW, box}, pak, can_save_into()))
            save_into_rpak(st);
        tip("Replaces the same effects in a package you choose, or adds them.");
    }
    if (right - jsonW - 8 * u > x)
    {
        right -= jsonW + 8 * u;
        if (push("save-json", "Save JSON", {right, y}, {jsonW, box}, json, has_doc()))
            save_json(false);
    }
    right -= 12 * u;
    line(right);
    right -= 8 * u + box;
    if (round_tool("efct-search", {right, y}, box, rsr::keys::hint("Search commands and settings", "app.command_palette"),
                   true))
        kit::palette::open_docked();
    kit::draw_icon(dl(), kit::Icon::Search, {right + box * .5f, y + box * .5f}, 17 * u, kDim);
    const auto *d = current();
    if (d)
    {
        x += 4 * u;
        line(x);
        x += 9 * u;
        const auto undoTip = s.history.can_undo() ? rsr::keys::hint("Undo " + s.history.undo_label(), "efct.undo") : "Undo";
        const auto redoTip = s.history.can_redo() ? rsr::keys::hint("Redo " + s.history.redo_label(), "efct.redo") : "Redo";
        if (round_tool("undo", {x, y}, box, undoTip, can_undo()))
            undo();
        curved_arrow({x + box * .5f, y + box * .5f}, 10 * u, true, faded(kText, can_undo()));
        x += box + 4 * u;
        if (round_tool("redo", {x, y}, box, redoTip, can_redo()))
            redo();
        curved_arrow({x + box * .5f, y + box * .5f}, 10 * u, false, faded(kText, can_redo()));
        x += box + 12 * u;
        // Layout switch, centred in the window while there is room for it. View, Layout has the same choices.
        float widths[3], all = 4 * u;
        for (int i = 0; i < 3; ++i)
            all += widths[i] = width(body(), kPresetNames[i]) + 32 * u;
        const float last = right - 14 * u - all;
        float px = std::max(x, std::min(last, bar.x + (total - all) * .5f));
        if (last >= x)
        {
            fill({px, y - 2 * u}, {px + all, y + box + 2 * u}, rgb(0x17191d), 6 * u);
            RSR_TUT_TARGET_RECT("reignite.layouts", ImVec2(px, y - 2 * u), ImVec2(px + all, y + box + 2 * u));
            px += 2 * u;
            const int preset = current_preset();
            for (int i = 0; i < 3; ++i)
            {
                ButtonLook look = preset == i ? ButtonLook{kAccent, kHover, kOnAccent, Face::Semi} : kBareButton;
                if (push(kPresetNames[i], kPresetNames[i], {px, y}, {widths[i], box}, look))
                    set_preset(i);
                px += widths[i];
            }
            x = px + 16 * u;
        }
    }
    auto place = [&](const std::string &label, ImU32 color, Face face, float px, const std::string &hint, const char *id) {
        const auto t = type(face, px);
        const float room = right - 14 * u - x, w = std::min(width(t, label), room);
        if (w < 40 * u)
            return false;
        right -= w + 14 * u;
        const bool hit = area(id, {right, y}, {right + w, y + box});
        text_within(t, {right, y}, box, right + w + u, hovered() ? kText : color, label);
        if (hovered())
            ImGui::SetTooltip("%s", hint.c_str());
        return hit;
    };
    {
        const auto set = active_packages(st);
        const std::string label = s.loader.valid() ? "Loading packages"
                                  : d && !d->source.empty() && set->size() > 0
                                      ? path_text(d->source.filename())
                                      : counted(set->size(), "package", "packages");
        if (place(label, s.loader.valid() ? kHot : kDim, Face::Body, 16,
                  "See, add and clear the packages in use", "packages"))
            open_dock("Packages");
        RSR_TUT_TARGET("reignite.packages");
    }
    if (s.saver.valid())
        place(format("Writing RPak %.0f s", ImGui::GetTime() - s.saverStarted), kHot, Face::Body, 16, "Saving in the background",
              "writing");
    if (unsaved())
        place("Unsaved", kWarn, Face::Body, 16, "The document has unsaved changes", "unsaved");
    if (d)
    {
        const std::string name = (d->def.name.empty() ? "(unnamed)" : d->def.name) +
                                 (s.docs.size() > 1 ? " +" + std::to_string(s.docs.size() - 1) : "");
        if (place(name, kText, Face::Mono, 16, name + "\n" + s.documentName, "effect-name"))
        {
            s.dock.clear();
            s.maximized = false;
            s.showProperties = true;
            s.propTab = PropEffect;
        }
    }
    ImGui::SetCursorScreenPos({bar.x + total - u, bar.y});
    ImGui::Dummy({u, h - u});
    kit::area_header_end();
    if (next != kit::Module::ReIgnite)
        switch_module(const_cast<State &>(st), next);
}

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
bool icon_button(const char *id, kit::Icon icon, ImVec2 a, const char *hint, bool enabled = true, float side = 32)
{
    ButtonLook look = kBareButton;
    look.icon = icon;
    const bool hit = push(id, "", a, {side * sc(), side * sc()}, look, enabled);
    tip(hint);
    return hit;
}

// ---- rows shared by the rack, the lanes and the board ----------------------------------------------------------------
enum class OpLook
{
    Lane,
    Board,
    List // with what it does at the right
};
void operator_summary(const EfctOperator &op, int g, std::string &words, std::vector<ImU32> &colours);
void operator_menu(int d, int e, int g, int o, RowEdit &edit)
{
    if (!ImGui::BeginPopupContextItem("ctx"))
        return;
    const int count = int(ui().docs[std::size_t(d)].def.elements[std::size_t(e)].groups[std::size_t(g)].size());
    if (ImGui::MenuItem("Move up", nullptr, false, o > 0))
        edit = {4, d, e, g, o, o - 1};
    if (ImGui::MenuItem("Move down", nullptr, false, o + 1 < count))
        edit = {4, d, e, g, o, o + 1};
    if (ImGui::MenuItem("Duplicate"))
        edit = {5, d, e, g, o};
    if (ImGui::MenuItem("Delete"))
        edit = {6, d, e, g, o};
    ImGui::EndPopup();
}
void op_row(int d, int e, int g, int o, ImVec2 a, float w, float h, OpLook look, RowEdit &edit)
{
    auto &s = ui();
    const float u = sc();
    const auto &op = s.docs[std::size_t(d)].def.elements[std::size_t(e)].groups[std::size_t(g)][std::size_t(o)];
    const ImVec2 b{a.x + w, a.y + h};
    ImGui::PushID(e);
    ImGui::PushID(g);
    ImGui::PushID(o);
    const bool hit = area("op", a, b);
    const bool selected = s.sel.doc == d && s.sel.element == e && s.sel.group == g && s.sel.op == o;
    if (hit)
    {
        s.sel = {d, e, g, o, -1};
        s.showProperties = true;
        if (s.propTab != PropOperator)
            s.propBack = s.propTab;
        s.propTab = PropOperator;
        s.dock.clear();
    }
    if (selected)
    {
        RSR_TUT_TARGET_N("reignite.stack.operator.", op.name.c_str());
    }
    if (s.sel.doc == d && s.sel.element == e)
    {
        RSR_TUT_TARGET_N("reignite.outliner.operator.", op.name.c_str());
        if (!selected)
            RSR_TUT_TARGET_N("reignite.stack.operator.", op.name.c_str());
    }
    const bool known = op_schema(op, g) != nullptr, loads = engine_loads(op.name, g);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
        ImGui::TextUnformatted(op.name.c_str());
        if (!loads)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kErr), "The game does not have this operator and skips it.");
        if (const auto *help = op_help(op.name))
            ImGui::TextUnformatted(help->c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    const bool over = hovered();
    operator_menu(d, e, g, o, edit);
    if (ImGui::BeginDragDropSource())
    {
        const int v[4]{d, e, g, o};
        ImGui::SetDragDropPayload("EFCT_OPERATOR", v, sizeof(v));
        ImGui::Text("Move %s", op.name.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const auto *p = ImGui::AcceptDragDropPayload("EFCT_OPERATOR"))
        {
            const int *v = static_cast<const int *>(p->Data);
            if (v[0] == d && v[2] == g)
                edit = v[1] == e ? RowEdit{4, d, e, g, v[3], o} : RowEdit{7, d, -1, g, v[1], v[3], e, o};
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopID();
    const bool list = look == OpLook::List;
    fill(a, b, selected ? kSelected : over ? kRowHover : list ? kPanel : kRow, 4 * u);
    const auto t = body(list ? 18 : look == OpLook::Board ? 15 : 16);
    float right = b.x - 6 * u;
    if (!loads || !known)
    {
        const char *mark = !loads ? "not in game" : "unknown";
        const auto note = body(14);
        right -= width(note, mark);
        text(note, {right, a.y}, h, !loads ? kErr : kWarn, mark);
        right -= 6 * u;
    }
    else if (list)
    {
        std::string words;
        std::vector<ImU32> colours;
        operator_summary(op, g, words, colours);
        for (std::size_t i = colours.size(); i-- > 0;)
        {
            right -= 24 * u;
            fill({right, a.y + (h - 20 * u) * .5f}, {right + 20 * u, a.y + (h + 20 * u) * .5f}, colours[i], 3 * u);
        }
        if (!words.empty())
        {
            const auto side = body(16);
            const float room = std::min(width(side, words) + u, std::max(w * .4f, w - 30 * u - width(t, op.name)));
            right -= room;
            text_within(side, {right, a.y}, h, right + room, kDim, words);
        }
        right -= 8 * u;
    }
    text_within(t, {a.x + 10 * u, a.y}, h, right, kText, op.name);
}
void element_menu(int d, int e, RowEdit &edit)
{
    auto &s = ui();
    if (!ImGui::BeginPopupContextItem("ctx"))
        return;
    const int count = int(s.docs[std::size_t(d)].def.elements.size());
    for (int g : displayGroups)
        if (ImGui::MenuItem(format("Add %s operator", ee::kGroupNames[g]).c_str()))
            open_add_operator(d, e, g);
    ImGui::Separator();
    if (ImGui::MenuItem("Add child link"))
        edit = {11, d, e};
    if (ImGui::MenuItem("Move up", nullptr, false, e > 0))
        edit = {1, d, e, -1, e, e - 1};
    if (ImGui::MenuItem("Move down", nullptr, false, e + 1 < count))
        edit = {1, d, e, -1, e, e + 1};
    if (ImGui::MenuItem("Duplicate element"))
        edit = {2, d, e};
    if (ImGui::MenuItem("Delete element"))
        edit = {3, d, e};
    ImGui::EndPopup();
}
void document_menu(int d, RowEdit &edit)
{
    if (!ImGui::BeginPopupContextItem("doc-ctx"))
        return;
    if (ImGui::MenuItem("Add element"))
        edit = {8, d};
    if (ImGui::MenuItem("Duplicate effect"))
        edit = {9, d};
    if (ImGui::MenuItem("Remove effect", nullptr, false, ui().docs.size() > 1))
        edit = {10, d};
    ImGui::EndPopup();
}
void element_drag(int d, int e, const std::string &name, RowEdit &edit)
{
    if (ImGui::BeginDragDropSource())
    {
        const int v[2]{d, e};
        ImGui::SetDragDropPayload("EFCT_ELEMENT", v, sizeof(v));
        ImGui::Text("Move %s", name.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const auto *p = ImGui::AcceptDragDropPayload("EFCT_ELEMENT"))
        {
            const int *v = static_cast<const int *>(p->Data);
            if (v[0] == d)
                edit = {1, d, e, -1, v[1], e};
        }
        // An operator dropped on a card goes to the end of its group in that element.
        if (const auto *p = ImGui::AcceptDragDropPayload("EFCT_OPERATOR"))
        {
            const int *v = static_cast<const int *>(p->Data);
            if (v[0] == d && v[1] != e)
                edit = {7, d, -1, v[2], v[1], v[3], e, INT_MAX};
        }
        ImGui::EndDragDropTarget();
    }
}
std::string seconds(double t)
{
    auto out = format("%.3f", t);
    while (out.back() == '0')
        out.pop_back();
    if (out.back() == '.')
        out.pop_back();
    return out;
}
std::string element_summary(const EfctElement &el, double light, bool ops)
{
    if (!el.children.empty())
        return "Parent, " + counted(el.children.size(), "child", "children");
    std::string out = ops ? counted(operator_count(el), "op", "ops") + ", " : "";
    out += grouped(std::size_t(el.maximum_particles)) + " max";
    out += light < 0 ? ", never lit" : ", lights at " + seconds(light) + " s";
    return out;
}
// A long name keeps its end, where the names of 1 effect differ.
std::string name_within(const Type &t, const std::string &name, float room)
{
    constexpr std::size_t kTail = 11, kLong = 16;
    if (width(t, name) <= room || name.size() <= kLong)
        return name;
    auto back = name.size() - kTail;
    while (back < name.size() && (static_cast<unsigned char>(name[back]) & 0xc0) == 0x80)
        ++back;
    const std::string tail = "..." + name.substr(back);
    std::string head = name.substr(0, back);
    while (!head.empty() && width(t, head + tail) > room)
    {
        while (!head.empty() && (static_cast<unsigned char>(head.back()) & 0xc0) == 0x80)
            head.pop_back();
        if (!head.empty())
            head.pop_back();
    }
    return head + tail;
}
// Elements in the order they are set off: every parent, then what it starts, 1 step further in.
std::vector<std::pair<int, int>> element_tree(const EfctDefinition &def)
{
    const int count = int(def.elements.size());
    std::vector<bool> child(def.elements.size(), false), done(def.elements.size(), false);
    for (int e = 0; e < count; ++e)
        for (const auto &c : def.elements[std::size_t(e)].children)
            if (c.index < def.elements.size() && int(c.index) != e)
                child[c.index] = true;
    std::vector<std::pair<int, int>> out;
    const std::function<void(int, int)> place = [&](int e, int depth) {
        if (done[std::size_t(e)])
            return;
        done[std::size_t(e)] = true;
        out.emplace_back(e, depth);
        for (const auto &c : def.elements[std::size_t(e)].children)
            if (c.index < def.elements.size())
                place(int(c.index), depth + 1);
    };
    for (int e = 0; e < count; ++e)
        if (!child[std::size_t(e)])
            place(e, 0);
    for (int e = 0; e < count; ++e) // elements that only start each other
        place(e, 0);
    return out;
}

// ---- element list ----------------------------------------------------------------------------------------------------
void rack(const State &st)
{
    auto &s = ui();
    const float u = sc();
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    fill(origin, {origin.x + size.x, origin.y + size.y}, kPanel);
    fill({origin.x + size.x - u, origin.y}, {origin.x + size.x, origin.y + size.y}, kLine);
    RSR_TUT_TARGET_WINDOW("reignite.outliner");
    const float left = origin.x + 12 * u, w = size.x - 24 * u;
    RowEdit edit;
    const auto set = active_packages(st);
    float y = origin.y + 8 * u;
    const bool several = s.docs.size() > 1, narrow = size.x < 330 * u;
    const auto *shown = current();
    text(saira(21), {left + 8 * u, y}, 40 * u, kText, "Elements");
    if (shown)
        text(body(16), {left + width(saira(21), "Elements") + 18 * u, y}, 41 * u, kDim, grouped(shown->def.elements.size()));
    if (icon_button("add", kit::Icon::Plus, {left + w - 36 * u, y + 2 * u}, "Add element", has_doc(), 36))
        add_element();
    RSR_TUT_TARGET("reignite.outliner.add");
    y += 46 * u;
    ImGui::SetCursorScreenPos({left, y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::BeginChild("carts", {w + 10 * u, origin.y + size.y - y - 8 * u}, 0, ImGuiWindowFlags_NoBackground);
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float room = w - (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize - 8 * u : 0);
    const float high = (narrow ? 44 : 52) * u, tile = (narrow ? 34 : 40) * u;
    float cy = top.y;
    for (int d = 0; d < int(s.docs.size()); ++d)
    {
        auto &def = s.docs[std::size_t(d)].def;
        ImGui::PushID(d);
        const bool active = s.sel.doc == d;
        if (several)
        {
            const ImVec2 a{top.x, cy}, b{top.x + room, cy + 36 * u};
            if (area("doc", a, b))
                s.sel = {d, -1, -1, -1, -1};
            const bool over = hovered();
            document_menu(d, edit);
            fill(a, b, active && s.sel.element < 0 ? kSelected : over ? kRowHover : kRow, 4 * u);
            const auto count = grouped(def.elements.size());
            text_within(semi(16), {a.x + 10 * u, a.y}, 36 * u, b.x - 50 * u, active ? kText : kDim,
                        def.name.empty() ? "(unnamed)" : def.name);
            text_right(body(16), b.x - 10 * u, a.y, 36 * u, kDim, count);
            cy += 40 * u;
        }
        const auto times = active ? std::vector<double>{} : light_times(def);
        const auto &looks = element_looks();
        for (const auto &[e, depth] : element_tree(def))
        {
            const auto &el = def.elements[std::size_t(e)];
            ImGui::PushID(e);
            const bool selected = active && s.sel.element == e;
            const ImVec2 a{top.x, cy}, b{top.x + room, cy + high};
            if (ImGui::IsRectVisible(a, b))
            {
                const ImU32 tint = active && std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : element_tint(el);
                const double light = active && std::size_t(e) < looks.size() ? looks[std::size_t(e)].light
                                     : std::size_t(e) < times.size()       ? times[std::size_t(e)]
                                                                           : 0;
                const bool hit = area("cart", a, b);
                const bool over = ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered();
                RSR_TUT_TARGET_N("reignite.outliner.element.", el.name.c_str());
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s, %s, %s particles at most%s\n%s", el.name.c_str(),
                                      counted(operator_count(el), "operator", "operators").c_str(),
                                      grouped(std::size_t(el.maximum_particles)).c_str(), light < 0 ? ", no element sets it off" : "",
                                      el.material.empty() ? "No material" : el.material.c_str());
                element_menu(d, e, edit);
                element_drag(d, e, el.name, edit);
                if (hit)
                {
                    s.sel = {d, e, -1, -1, -1};
                    show_page(PropElement);
                }
                fill(a, b, selected ? kSelected : over ? kRow : rgb(0, 0), 5 * u);
                // Far in, the steps get smaller so that the name keeps its room.
                const float in = std::min(float(depth) * 26 * u, room * .3f), px = a.x + 8 * u + in, py = a.y + (high - tile) * .5f;
                element_picture(set, el, tint, {px, py}, {px + tile, py + tile});
                float right = b.x - 10 * u;
                if (over)
                {
                    right -= 30 * u;
                    ImGui::SetNextItemAllowOverlap();
                    if (icon_button("more", kit::Icon::More, {right, a.y + (high - 30 * u) * .5f}, "Add, duplicate, move or delete", true, 30))
                        ImGui::OpenPopup("ctx");
                    right -= 4 * u;
                }
                else if (light != 0)
                {
                    const auto time = light < 0 ? std::string("never") : format("%.2f s", light);
                    right -= width(body(16), time);
                    text(body(16), {right, a.y}, high, light < 0 ? kWarn : kDim, time);
                    right -= 10 * u;
                }
                const float x = px + tile + 12 * u;
                const auto t = body(18);
                text_within(t, {x, a.y}, high, right, kText, name_within(t, el.name.empty() ? "(unnamed)" : el.name, right - x));
            }
            cy += high + 2 * u;
            ImGui::PopID();
        }
        ImGui::PopID();
        cy += 8 * u;
    }
    if (s.docs.empty())
        text(body(17), {top.x + 8 * u, cy}, 24 * u, kDim, "No effect open");
    ImGui::SetCursorScreenPos({top.x, cy});
    ImGui::Dummy({1, 1});
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    apply_row_edit(edit);
}

// ---- preview overlays ------------------------------------------------------------------------------------------------
struct Tool
{
    const char *id, *label;
    std::string hint;
    int kind = 0; // 0 choice, 1 check, 2 separator
    bool on = false, enabled = true;
    std::function<void()> run;
};
float tool_width(const Tool &t)
{
    return t.kind == 2 ? 9 * sc() : t.kind == 1 ? check_width(t.label) + 4 * sc() : width(body(), t.label) + 24 * sc();
}
constexpr float kStripRow = 48;
// Glass strips of tools; a strip that is too wide continues on the next line, as far as there are lines. What does not
// fit stays in the menus. Returns the area it used.
ImRect tool_strip(const std::vector<Tool> &tools, ImVec2 corner, float maxW, int lines, bool bottom)
{
    const float u = sc(), h = 36 * u;
    if (lines < 1)
        return {corner, corner};
    std::vector<std::pair<std::size_t, float>> rows; // end, width
    float w = 8 * u;
    for (std::size_t i = 0; i < tools.size(); ++i)
    {
        const float next = tool_width(tools[i]);
        if (w + next > maxW && w > 8 * u)
        {
            rows.push_back({i, w});
            w = 8 * u;
        }
        w += next;
    }
    rows.push_back({tools.size(), w});
    if (rows.size() > std::size_t(lines))
        rows.resize(std::size_t(lines));
    float y = bottom ? corner.y - float(rows.size()) * kStripRow * u + 4 * u : corner.y;
    ImRect used(corner.x, y, corner.x, y);
    std::size_t i = 0;
    for (const auto &[end, rowW] : rows)
    {
        fill({corner.x, y}, {corner.x + rowW, y + h + 8 * u}, kGlass, 6 * u);
        used.Add(ImVec2{corner.x + rowW, y + h + 8 * u});
        float x = corner.x + 4 * u;
        for (; i < end; ++i)
        {
            const auto &t = tools[i];
            const float tw = tool_width(t);
            if (t.kind == 2)
                fill({x + 4 * u, y + 10 * u}, {x + 5 * u, y + h - 2 * u}, rgb(0x41454e));
            else
            {
                const bool hit = t.kind == 1 ? check(t.id, t.label, {x, y + 4 * u}, t.on, t.enabled)
                                             : push(t.id, t.label, {x, y + 4 * u}, {tw, h},
                                                    t.on ? ButtonLook{kAccent, kHover, kOnAccent, Face::Semi} : kBareButton,
                                                    t.enabled);
                if (!t.hint.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s", t.hint.c_str());
                if (hit && t.run)
                    t.run();
            }
            x += tw;
        }
        y += kStripRow * u;
    }
    return used;
}
void toggle_dock(const char *id)
{
    auto &s = ui();
    if (s.dock == id)
        s.dock.clear();
    else
    {
        s.maximized = false;
        open_dock(id);
    }
}
void stage_overlays(const ImRect &canvas, const SceneStatus &status)
{
    auto &s = ui();
    const float u = sc(), in = 12 * u;
    const bool orbit = status.camera == SceneCameraMode::orbit;
    bool grid = false, axes = false, first = false, frame = false, game = false;
    if (s.scene)
    {
        scene_orientation_helpers(s.scene, grid, axes);
        scene_projection_flags(s.scene, first, frame, game);
    }
    // Tags first: the tools use the width they leave.
    float tagLeft = canvas.Max.x - in, tagY = canvas.Min.y + in;
    auto tag = [&](const char *id, const std::string &label, ImU32 color, ImU32 dot, const std::string &hint) {
        const float w = width(body(16), label) + (dot ? 36 : 20) * u;
        const ImVec2 a{canvas.Max.x - in - w, tagY}, b{canvas.Max.x - in, tagY + 30 * u};
        const bool hit = area(id, a, b);
        fill(a, b, kGlass, 5 * u);
        if (dot)
            dl()->AddCircleFilled({a.x + 15 * u, a.y + 15 * u}, 4.5f * u, dot);
        text(body(16), {a.x + (dot ? 26 : 10) * u, a.y}, 30 * u, color, label);
        if (hovered() && !hint.empty())
            ImGui::SetTooltip("%s", hint.c_str());
        tagLeft = std::min(tagLeft, a.x);
        tagY += 36 * u;
        return hit;
    };
    if (s.sceneReady && (!s.hudParticles[0] || ImGui::GetTime() - s.hudAt > .25))
    {
        s.hudAt = ImGui::GetTime();
        std::snprintf(s.hudParticles, sizeof(s.hudParticles), "%s", counted(status.live_particles, "particle", "particles").c_str());
    }
    if (s.program && s.sceneReady)
        tag("particles", s.hudParticles, kText, kOk, "Particles alive now");
    const char *state = s.compiler.valid() || s.compilePending ? "Preparing preview"
                        : !s.program                           ? "Preview blocked"
                        : s.blocker.empty()                    ? nullptr
                        : s.partial                            ? "Partial preview"
                                                               : "Preview note";
    if (state && tag("state", state, !s.program && s.compiled ? kErr : kHot, 0,
                     s.blocker.empty() ? "" : "Open the full note in Issues"))
        focus_issues();
    std::vector<Tool> top{
        {"orbit", "Orbit", rsr::keys::hint("Orbit", "efct.camera_orbit"), 0, s.scene && orbit, s.scene != nullptr,
         [] { camera_mode(SceneCameraMode::orbit); }},
        {"fly", "Fly", rsr::keys::hint("Fly", "efct.camera_fly"), 0, s.scene && !orbit, s.scene != nullptr,
         [] { camera_mode(SceneCameraMode::free_roam); }},
        {"fit", "Fit", rsr::keys::hint("Fit", "efct.fit"), 0, false, s.scene != nullptr, [] { fit_camera(); }},
        {"sep", "", "", 2},
        {"grid", "Grid", "", 1, grid, s.scene != nullptr, [&] { set_scene_orientation_helpers(s.scene, !grid, axes); }},
        {"axes", "Axes", "", 1, axes, s.scene != nullptr, [&] { set_scene_orientation_helpers(s.scene, grid, !axes); }},
        {"frame", "16:9 frame", first ? "" : "Shows with a weapon held in first person", 1, first && frame, first,
         [&] {
             frame = !frame;
             scene_projection_flags(s.scene, first, frame, game, true);
         }},
        {"game", "Game projection", first ? "" : "Shows with a weapon held in first person", 1, first && game, first, [&] {
             game = !game;
             scene_projection_flags(s.scene, first, frame, game, true);
         }}};
    const float full = canvas.GetWidth() - 2 * in - 44 * u;
    // Both strips share the height; the lower one always keeps a line.
    const int lines = int((canvas.GetHeight() - in) / (kStripRow * u));
    const auto topUsed = tool_strip(top, {canvas.Min.x + in, canvas.Min.y + in}, std::max(150 * u, std::min(full, tagLeft - canvas.Min.x - 2 * in)), lines - 1, false);
    const int topLines = int(std::ceil(topUsed.GetHeight() / (kStripRow * u)));
    RSR_TUT_TARGET_RECT("reignite.camera", topUsed.Min, topUsed.Max);
    std::vector<Tool> scene;
    for (const auto &[id, label, key] : std::initializer_list<std::tuple<const char *, const char *, const char *>>{
             {"Control points", "Control points", "efct.control_points"},
             {"Lighting", "Lighting", nullptr},
             {"Environment", "Environment", nullptr},
             {"Bloom and exposure", "Bloom", nullptr},
             {"Visualization", "Visualization", nullptr},
             {"Weapon view", "Weapon view", "efct.weapon_view"}})
        scene.push_back({id, label, key ? rsr::keys::hint(id, key) : std::string(id), 0, s.dock == id && !s.maximized, true,
                         [id] { toggle_dock(id); }});
    const auto sceneUsed = tool_strip(scene, {canvas.Min.x + in, canvas.Max.y - in}, full, lines - topLines, true);
    RSR_TUT_TARGET_RECT("reignite.tools", sceneUsed.Min, sceneUsed.Max);
    // Maximize, in the free corner.
    const ImVec2 a{canvas.Max.x - in - 36 * u, canvas.Max.y - in - 36 * u};
    ButtonLook big{kGlass, rgb(0x3a3f45), kText};
    big.icon = kit::Icon::Maximize;
    if (s.maximized)
        big = {kAccent, kHover, kOnAccent, Face::Body, 19, kit::Icon::Maximize};
    if (push("maximize", "", a, {36 * u, 36 * u}, big))
        s.maximized = !s.maximized;
    tip(rsr::keys::hint("Maximize viewport", "efct.maximize").c_str());
}

// ---- bench: transport, ruler and the burning fuse --------------------------------------------------------------------
struct BenchBox
{
    const char *id, *label;
    float w;
    const char *value; // a usual long value, always shown whole
};
constexpr BenchBox kBenchBoxes[] = {
    {"speed", "Speed", 122, "0.00x"}, {"seed", "Seed", 118, "0000"}, {"camera", "Camera", 126, "0000"}, {"window", "Window", 138, "000.000 s"}};
float bench_box_least(const BenchBox &b)
{
    return width(body(15), b.label) + 30 * sc() + width(body(18), b.value);
}
float bench_box_width(const BenchBox &b)
{
    return std::max(b.w * sc(), bench_box_least(b));
}
struct BenchPlan
{
    bool own = false;          // the preview options have their own line
    int perLine = 4;           // options on 1 line
    float scale = 1, wide = 0; // share of their usual width, or the width they all have on 2 lines
    float height = 0;
};
BenchPlan bench_plan(float w)
{
    const float u = sc(), room = w - 48 * u, gaps = 24 * u;
    BenchPlan plan;
    float need = 0, usual = 0;
    for (const auto &b : kBenchBoxes)
    {
        need += bench_box_width(b);
        usual += b.w * u;
    }
    plan.own = w < 980 * u + need - usual;
    if (plan.own && need + gaps > room)
    {
        plan.scale = (room - gaps) / need;
        for (const auto &b : kBenchBoxes)
            if (bench_box_width(b) * plan.scale < bench_box_least(b))
                plan.perLine = 2;
        if (plan.perLine == 2)
            plan.wide = std::max(1.f, (room - 8 * u) * .5f);
    }
    plan.height = (plan.own ? 191 : 145) * u + (plan.perLine == 2 ? 44 * u : 0);
    return plan;
}
float bench_height(float width)
{
    return bench_plan(width).height;
}
// Least height of the preview with its bench: a line of tools above and below, and nothing of the bench cut off.
float viewport_least(float width)
{
    return bench_height(width) + (12 + 2 * kStripRow) * sc();
}
void bench(const SceneStatus &status, float height)
{
    auto &s = ui();
    const float u = sc();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 end{o.x + w, o.y + height};
    RSR_TUT_TARGET_RECT("reignite.timeline", o, end);
    steel(o, end);
    fill(o, {end.x, o.y + 3 * u}, kBorder);
    const float left = o.x + 24 * u, right = end.x - 24 * u;
    float y = o.y + 10 * u;
    const bool ready = s.scene && s.sceneReady;
    // Transport.
    ButtonLook play{kAccent, kHover, kOnAccent};
    play.icon = s.playing ? kit::Icon::Pause : kit::Icon::Play;
    if (push("play", "", {left, y}, {72 * u, 44 * u}, play, ready, 12))
        toggle_play();
    tip(rsr::keys::hint(s.playing ? "Pause" : "Play", "efct.play_pause").c_str());
    float x = left + 80 * u;
    ButtonLook again = kDarkButton;
    again.icon = kit::Icon::Refresh;
    if (push("restart", "", {x, y}, {44 * u, 44 * u}, again, ready))
        restart_effect();
    tip(rsr::keys::hint("Restart", "efct.restart").c_str());
    x += 52 * u;
    if (check("loop", "Loop", {x, y}, s.loop, true, 44, kWhite))
        toggle_loop();
    x += check_width("Loop") + 14 * u;
    const double time = status.time;
    const auto clock = format("%.3f", ready ? time : 0.);
    const auto big = type(Face::Stencil, 38);
    const float clockW = width(big, "0.000");
    text(big, {x, y}, 44 * u, kWhite, clock);
    const auto length = "s of " + format("%.3f", ready ? status.window : 0.) + " s";
    x += std::max(clockW, width(big, clock)) + 10 * u;
    text_within(body(17), {x, y + 6 * u}, 34 * u, right, kBone, length);
    x += width(body(17), length) + 20 * u;
    // Preview options at the right, on their own line when the bench is narrow.
    const auto plan = bench_plan(w);
    const auto &boxes = kBenchBoxes;
    float need = 0;
    for (const auto &b : boxes)
        need += bench_box_width(b) + 8 * u;
    float by = y + 4 * u;
    if (plan.own)
        by += 46 * u;
    float bx = plan.own ? left : std::max(x, right - need + 8 * u);
    const float optionsTop = by;
    ImRect optionsUsed(right, by, left, by + 36 * u); // all but the speed
    auto options = s.scene ? scene_effect_options(s.scene) : SceneEffectOptions{};
    bool changed = false;
    for (const auto &b : boxes)
    {
        if (&b == boxes + plan.perLine)
        {
            bx = left;
            by += 44 * u;
        }
        const ImVec2 a{bx, by}, e{bx + (plan.wide > 0 ? plan.wide : bench_box_width(b) * plan.scale), by + 36 * u};
        if (&b != boxes)
            optionsUsed.Add(ImRect(a, e));
        fill(a, e, kInk, 5 * u);
        const float lw = width(body(15), b.label);
        text(body(15), {a.x + 10 * u, a.y}, 36 * u, kDim, b.label);
        const ImVec2 at{a.x + 18 * u + lw, a.y + 2 * u};
        const float room = e.x - 6 * u - at.x;
        const auto t = body(18);
        ImGui::PushID(b.id);
        ImGui::BeginDisabled(b.id != boxes[0].id && !s.scene);
        if (b.id == boxes[0].id)
        {
            drag_text("##v", format("%.2fx", s.speed), at, room, 32 * u, t, kWhite, [&](const char *id) {
                return ImGui::DragFloat(id, &s.speed, .01f, .05f, 4, "%.2fx",
                                        ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            });
            RSR_TUT_FLOAT("reignite.speed", &s.speed);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                s.speed = 1;
            tip("Playback speed. Drag, double-click to type, right-click resets to 1x");
        }
        else if (b.id == boxes[1].id)
        {
            changed |= drag_text("##v", std::to_string(options.seed), at, room, 32 * u, t, kWhite, [&](const char *id) {
                const std::uint32_t low = 0, high = INT_MAX;
                return ImGui::DragScalar(id, ImGuiDataType_U32, &options.seed, .2f, &low, &high, "%u", ImGuiSliderFlags_AlwaysClamp);
            });
            tip("Repeatable preview randomness. The game uses a different random stream.");
        }
        else if (b.id == boxes[2].id)
        {
            changed |= drag_text("##v", format("%.4g", options.camera_speed), at, room, 32 * u, t, kWhite, [&](const char *id) {
                return ImGui::DragFloat(id, &options.camera_speed, .05f, options.camera_speed_least, options.camera_speed_limit,
                                        "%.4g", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            });
            tip("Fly camera speed. Drag, or double-click to type.");
        }
        else
        {
            const bool open = options.looping && options.window_limit > options.window_least;
            ImGui::BeginDisabled(!open);
            changed |= drag_text("##v", format("%.3f s", options.window), at, room, 32 * u, t, open ? kWhite : kDim,
                                 [&](const char *id) {
                                     return ImGui::DragFloat(id, &options.window, .05f, options.window_least,
                                                             options.window_limit, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
                                 });
            ImGui::EndDisabled();
            tip(open ? format("Looping emitter. Local replay limit: %.2f s", options.window_limit).c_str()
                     : "Length of the effect. A looping emitter can be previewed longer.");
        }
        ImGui::EndDisabled();
        ImGui::PopID();
        bx = e.x + 8 * u;
    }
    if (changed && s.scene)
        set_scene_effect_options(s.scene, options);
    RSR_TUT_TARGET_RECT("reignite.view_options", ImVec2(optionsUsed.Min.x, optionsTop), optionsUsed.Max);

    // Ruler.
    const float ry = by + 44 * u + (plan.own ? 0 : 4 * u), rh = 32 * u;
    const double window = std::max(1e-3, ready ? status.window : 1.);
    const auto at = [&](double t) { return left + float(t / window) * (right - left); };
    gradient(plate_shape({left, ry}, {right, ry + rh}, 0), {left, ry}, {right, ry + rh}, 180, {{0, 0xdfe2e2}, {1, 0xa9afb2}});
    // Marks every 1, 2 or 5 units, as close as their labels allow.
    double step = std::pow(10., std::floor(std::log10(window * 110 * u / std::max(1.f, right - left))));
    for (const double k : {1., 2., 5., 10.})
        if (float(step * k / window) * (right - left) >= 110 * u)
        {
            step *= k;
            break;
        }
    for (int i = 0; double(i) * step / 5 <= window + 1e-9; ++i)
    {
        const float tx = at(double(i) * step / 5);
        const bool major = i % 5 == 0;
        fill({tx, ry + rh - (major ? 18 : 7) * u}, {std::min(right, tx + (major ? 2 : 1) * u), ry + rh}, kInk);
        if (major && tx + 40 * u < right)
            text(saira(16), {tx + 7 * u, ry}, 22 * u, kInk, seconds(double(i / 5) * step));
    }
    // Fuse: burnt up to the playhead.
    const float fy = ry + rh, fh = 36 * u;
    fill({left, fy}, {right, fy + fh}, rgb(0x262a2e));
    const float head = std::clamp(at(ready ? time : 0), left, right);
    cord({head, fy + 12 * u}, {right, fy + 24 * u});
    if (head > left)
        cord({left, fy + 13 * u}, {head, fy + 23 * u}, true);
    std::vector<double> pins;
    std::size_t children = 0;
    for (const auto &look : element_looks())
        if (&look != &element_looks().front() && look.light >= 0 && look.light <= window)
        {
            ++children;
            if (std::find(pins.begin(), pins.end(), look.light) == pins.end())
                pins.push_back(look.light);
        }
    std::sort(pins.begin(), pins.end());
    for (const double t : pins)
    {
        const float px = std::max(at(t), left + 5 * u);
        fill({px - 5 * u, fy + 3 * u}, {px + 5 * u, fy + fh - 3 * u}, kInk);
        fill({px - 3 * u, fy + 5 * u}, {px + 3 * u, fy + fh - 5 * u}, kBone);
    }
    if (!pins.empty())
    {
        std::string label = counted(children, "child lights at ", "children light at ");
        for (std::size_t i = 0; i < pins.size() && pins.size() <= 4; ++i)
            label += (i ? i + 1 == pins.size() ? " and " : ", " : "") + seconds(pins[i]);
        if (pins.size() > 4)
            label = counted(children, "child lights", "children light") + " from " + seconds(pins.front()) + " to " + seconds(pins.back());
        label += " s";
        const float lw = width(body(16), label) + 20 * u;
        // Clear of the marks and of the burning end: right of it, or left of it near the end.
        const float first = at(pins.back()) + 12 * u;
        float lx = std::max(first, head + 40 * u);
        if (lx + lw >= right)
            lx = head - 40 * u - lw;
        if (lx >= first)
        {
            fill({lx, fy + 5 * u}, {lx + lw, fy + 31 * u}, kInk, 3 * u);
            text(body(16), {lx + 10 * u, fy + 5 * u}, 26 * u, kText, label);
        }
    }
    if (ready)
    {
        fill({head - 2 * u, ry}, {head + 2 * u, fy + fh}, kWhite);
        spark({head, fy + 18 * u}, .8f);
    }
    ImGui::BeginDisabled(!ready);
    area("scrub", {left, ry}, {right, fy + fh});
    RSR_TUT_TARGET("reignite.scrubber");
    if (ImGui::IsItemActive() && right > left)
    {
        s.manualTime = window * std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.f, 1.f);
        seek_scene_view(s.scene, s.manualTime);
    }
    if (hovered())
        ImGui::SetTooltip("%.3f s", window * std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.f, 1.f));
    ImGui::EndDisabled();
}

// ---- operator lanes, element board, issues and log -------------------------------------------------------------------
void issue_rows(Column &c)
{
    auto &s = ui();
    for (std::size_t i = 0; i < s.issues.size(); ++i)
    {
        const auto &issue = s.issues[i];
        const int level = int(issue.severity);
        const ImU32 strip = level >= 2 ? kErr : level == 1 ? kWarn : kDim;
        ImGui::PushID(int(i));
        const float u = sc();
        const auto lines = wrap(body(17), issue.text, c.w - 32 * u, true);
        const ImVec2 b{c.p.x + c.w, c.p.y + (34 + 22 * float(lines.size())) * u};
        if (area("issue", c.p, b))
        {
            s.sel.element = issue.element;
            s.sel.group = s.sel.op = s.sel.child = -1;
            if (issue.group >= 0 && issue.op >= 0)
            {
                s.sel.group = issue.group;
                s.sel.op = issue.op;
            }
            clamp_selection();
        }
        ImGui::PopID();
        fill(c.p, b, hovered() ? rgb(0x383c44) : kField);
        fill(c.p, {c.p.x + 6 * u, b.y}, strip);
        text_within(semi(16), {c.p.x + 16 * u, c.p.y + 6 * u}, 20 * u, b.x - 8 * u, kText,
                    i < s.issueWhere.size() ? s.issueWhere[i] : std::string());
        float y = c.p.y + 27 * u;
        for (const auto &l : lines)
        {
            text(body(17), {c.p.x + 16 * u, y}, 22 * u, rgb(0xc9ccd2), l);
            y += 22 * u;
        }
        c.p.y = b.y + 4 * u;
    }
}
void add_head(int d, int e, int g, ImVec2 a, float w)
{
    const float u = sc();
    const ImVec2 b{a.x + w, a.y + 30 * u};
    const auto &group = ui().docs[std::size_t(d)].def.elements[std::size_t(e)].groups[std::size_t(g)];
    fill(a, b, kGroupColors[g]);
    ImGui::PushID(g);
    if (area("add", {b.x - 30 * u, a.y}, b))
        open_add_operator(d, e, g);
    ImGui::PopID();
    if (hovered())
    {
        fill({b.x - 30 * u, a.y}, b, rgb(0xffffff, 60));
        ImGui::SetTooltip("Add %s operator", ee::kGroupNames[g]);
    }
    kit::draw_icon(dl(), kit::Icon::Plus, {b.x - 15 * u, a.y + 15 * u}, 14 * u, kInk);
    const auto n = std::to_string(group.size());
    const float nw = width(saira(17), n);
    text(saira(17), {b.x - 36 * u - nw, a.y}, 30 * u, kInk, n);
    text_within(saira(17), {a.x + 10 * u, a.y}, 30 * u, b.x - 42 * u - nw, kInk, ee::kGroupNames[g]);
}
struct Lane
{
    std::vector<int> groups;
    float share;
};
// The groups in the order particles go through them; the last lane carries the short lists.
std::vector<Lane> lane_plan(float w)
{
    std::vector<Lane> lanes{{{displayGroups[0]}, 184}, {{displayGroups[1]}, 406}, {{displayGroups[2]}, 192}, {{}, 240}};
    for (std::size_t i = 3; i < std::size(displayGroups); ++i)
        lanes[3].groups.push_back(displayGroups[i]);
    if (w < 720 * sc())
        return {{{displayGroups[0], displayGroups[2]}, 1}, {{displayGroups[1]}, 1}, {lanes[3].groups, 1}};
    return lanes;
}
int lane_columns(float w)
{
    return std::max(1, int(w / (180 * sc())));
}
float lane_height(const EfctElement &el, const std::vector<Lane> &plan, float w)
{
    float total = 0, most = 0;
    for (const auto &l : plan)
        total += l.share;
    const float u = sc(), room = w - 8 * u * float(plan.size() - 1);
    for (const auto &l : plan)
    {
        float h = 0;
        const int columns = lane_columns(room * l.share / total);
        for (int g : l.groups)
            h += 34 * u + std::ceil(float(el.groups[std::size_t(g)].size()) / float(columns)) * 32 * u + 6 * u;
        most = std::max(most, h);
    }
    return most;
}
void lanes(RowEdit &edit)
{
    auto &s = ui();
    const float u = sc();
    const int d = s.sel.doc, e = std::max(0, s.sel.element);
    const auto &el = s.docs[std::size_t(d)].def.elements[std::size_t(e)];
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const auto plan = lane_plan(w);
    float total = 0, x = o.x;
    for (const auto &l : plan)
        total += l.share;
    const float room = w - 8 * u * float(plan.size() - 1);
    ImGui::PushID(e);
    for (const auto &l : plan)
    {
        const float lw = room * l.share / total;
        const int columns = lane_columns(lw);
        const float cw = (lw - 4 * u * float(columns - 1)) / float(columns);
        float y = o.y;
        for (int g : l.groups)
        {
            add_head(d, e, g, {x, y}, lw);
            y += 34 * u;
            const int n = int(el.groups[std::size_t(g)].size());
            for (int i = 0; i < n; ++i)
                op_row(d, e, g, i, {x + float(i % columns) * (cw + 4 * u), y + float(i / columns) * 32 * u}, cw, 29 * u,
                       OpLook::Lane, edit);
            y += std::ceil(float(n) / float(columns)) * 32 * u + 6 * u;
        }
        x += lw + 8 * u;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos({o.x, o.y + lane_height(el, plan, w)});
    ImGui::Dummy({1, 1});
}
float board_height(const EfctElement &el)
{
    return (10 + 6 + 62 + 6 + 44 + 8 + 22 * float(operator_count(el)) + 6) * sc();
}
void board(const State &st, RowEdit &edit)
{
    auto &s = ui();
    const float u = sc(), cw = 250 * u;
    const int d = s.sel.doc;
    const auto &def = s.docs[std::size_t(d)].def;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const auto set = active_packages(st);
    const auto &looks = element_looks();
    float x = o.x, most = 0;
    for (int e = 0; e < int(def.elements.size()); ++e)
    {
        const auto &el = def.elements[std::size_t(e)];
        const float h = board_height(el);
        const ImVec2 a{x, o.y}, b{x + cw, o.y + h};
        most = std::max(most, h);
        x += cw + 10 * u;
        if (!ImGui::IsRectVisible(a, b))
            continue;
        ImGui::PushID(e);
        const bool selected = s.sel.element == e;
        const ImU32 tint = std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : kBone;
        const bool hit = area("element", a, {b.x, a.y + 128 * u});
        RSR_TUT_TARGET_N("reignite.outliner.element.", el.name.c_str());
        const bool over = hovered();
        element_menu(d, e, edit);
        element_drag(d, e, el.name, edit);
        if (hit)
        {
            s.sel = {d, e, -1, -1, -1};
            s.propTab = PropElement;
        }
        const auto shape = plate_shape(a, b, 12 * u);
        bone(shape, a, b);
        fill(plate_shape(a, {b.x, a.y + 10 * u}, 10 * u), selected ? kAccent : tint);
        element_picture(set, el, tint, {a.x + 6 * u, a.y + 16 * u}, {b.x - 6 * u, a.y + 78 * u});
        if (selected || over)
            dl()->AddRect({a.x + 6 * u, a.y + 16 * u}, {b.x - 6 * u, a.y + 78 * u}, selected ? kAccent : rgb(0xf08d55, 150), 0, 0,
                          3 * u);
        text_within(semi(16), {a.x + 10 * u, a.y + 82 * u}, 21 * u, b.x - 8 * u, kInk, el.name.empty() ? "(unnamed)" : el.name);
        text_within(body(15), {a.x + 10 * u, a.y + 102 * u}, 19 * u, b.x - 6 * u, kInkDim,
                    element_summary(el, std::size_t(e) < looks.size() ? looks[std::size_t(e)].light : 0, false));
        float y = a.y + 130 * u;
        for (int g : displayGroups)
            for (int i = 0; i < int(el.groups[std::size_t(g)].size()); ++i)
            {
                op_row(d, e, g, i, {a.x + 6 * u, y}, cw - 12 * u, 20 * u, OpLook::Board, edit);
                y += 22 * u;
            }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos({x - 10 * u, o.y + most});
    ImGui::Dummy({1, 1});
}
// Height the stack needs for its content, before the divider is dragged.
constexpr float kStackTabs = 3 + 46; // its border and its row of tabs
float stack_content_height(float w)
{
    auto &s = ui();
    const float u = sc(), chrome = (kStackTabs + 6 + 14) * u;
    const int tab = s.stackTabRequest >= 0 ? s.stackTabRequest : s.stackTab;
    const auto *d = current();
    if (tab != StackCards)
        return chrome + (tab == StackLog ? s.log.empty() : s.issues.empty() ? 40.f : 200.f) * u;
    if (!d || d->def.elements.empty())
        return chrome + 40 * u;
    if (!s.showOutliner)
    {
        float most = 0;
        for (const auto &el : d->def.elements)
            most = std::max(most, board_height(el));
        return chrome + most + 6 * u;
    }
    const auto &el = d->def.elements[std::size_t(std::max(0, s.sel.element))];
    return chrome + lane_height(el, lane_plan(w - 48 * u), w - 48 * u);
}
void stack_area(const State &st)
{
    auto &s = ui();
    const float u = sc();
    const ImVec2 origin = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    fill(origin, {origin.x + size.x, origin.y + size.y}, kWork);
    fill(origin, {origin.x + size.x, origin.y + 3 * u}, kBorder);
    RSR_TUT_TARGET_WINDOW("reignite.stack");
    if (s.stackTabRequest >= 0)
    {
        s.stackTab = s.stackTabRequest;
        s.stackTabRequest = -1;
    }
    const float left = origin.x + 24 * u, right = origin.x + size.x - 24 * u, y = origin.y + 3 * u, h = 46 * u;
    const auto *d = current();
    const bool whole = !s.showOutliner;
    float x = left;
    int badge = int(s.issueCounts[1] + s.issueCounts[2]);
    const std::pair<const char *, int> tabs[] = {{"Stack", StackCards}, {"Issues", StackIssues}, {"Log", StackLog}};
    for (const auto &[name, id] : tabs)
    {
        const int n = id == StackIssues ? badge : 0;
        const float w = width(body(), name) + (n ? 58 : 32) * u;
        if (tab(name, {x, y + 4 * u}, {w, h - 8 * u}, s.stackTab == id, n, s.issueCounts[2] ? kErr : kWarn))
            s.stackTab = id;
        x += w + 4 * u;
    }
    float r = right;
    {
        ButtonLook hide = kBareButton;
        hide.icon = kit::Icon::ChevronDown;
        r -= 32 * u;
        if (push("hide", "", {r, y + 7 * u}, {32 * u, 32 * u}, hide))
            s.showStack = false;
        tip(rsr::keys::hint("Hide panel", "efct.toggle_stack").c_str());
        r -= 8 * u;
    }
    if (s.stackTab == StackLog)
    {
        const float w = push_width("Clear log", kPlainButton);
        r -= w;
        if (push("clear", "Clear log", {r, y + 6 * u}, {w, 34 * u}, kPlainButton, !s.log.empty()))
        {
            s.log.clear();
            s.logErrors = 0;
        }
    }
    else if (s.stackTab == StackCards && d)
    {
        ButtonLook plus = kPlainButton;
        plus.icon = kit::Icon::Plus;
        const float elementW = push_width("Add element", plus), operatorW = push_width("Add operator", plus);
        // Beside the tabs the words give way before the buttons cover them; the plus keeps its tooltip.
        const bool words = r - operatorW - (whole ? elementW + 8 * u : 0) >= x;
        if (whole)
        {
            const float w = words ? elementW : 34 * u;
            r -= w;
            if (push("add-element", words ? "Add element" : "", {r, y + 6 * u}, {w, 34 * u}, plus))
                add_element();
            if (!words)
                tip("Add element");
            r -= 8 * u;
        }
        const float w = words ? operatorW : 34 * u;
        r -= w;
        if (push("add-operator", words ? "Add operator" : "", {r, y + 6 * u}, {w, 34 * u}, plus, !d->def.elements.empty()))
            open_add_operator(s.sel.doc, std::max(0, s.sel.element), s.sel.group);
        if (!words)
            tip("Add operator");
        RSR_TUT_TARGET("reignite.stack.add_operator");
    }
    if (d && s.stackTab != StackLog)
    {
        const auto &els = d->def.elements;
        const std::string name = whole || els.empty() ? counted(els.size(), "element", "elements")
                                                      : els[std::size_t(std::max(0, s.sel.element))].name;
        if (r - x > 60 * u)
            text_within(body(16), {x + 12 * u, y}, h, r - 12 * u, kDim, name);
    }
    ImGui::SetCursorScreenPos({left, y + h + 6 * u});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::BeginChild("stack-body", {right - left + 12 * u, std::max(1.f, origin.y + size.y - y - h - 10 * u)}, 0,
                      whole && s.stackTab == StackCards ? ImGuiWindowFlags_HorizontalScrollbar : 0);
    RowEdit edit;
    if (s.stackTab == StackLog)
    {
        if (s.log.empty())
            text(body(17), ImGui::GetCursorScreenPos(), 26 * u, kDim, "Nothing logged yet.");
        const auto t = body(17);
        ImGui::PushFont(t.font, t.size);
        ImGuiListClipper clip;
        clip.Begin(int(s.log.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                rsr::ui::log_entry_separator(i == 0);
                ImGui::TextUnformatted(s.log[std::size_t(i)].c_str());
            }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
            ImGui::SetScrollHereY(1);
        ImGui::PopFont();
    }
    else if (s.stackTab == StackIssues)
    {
        Column c(12 * u);
        if (s.issues.empty())
            c.lines(d ? "No issues." : "No effect open.");
        issue_rows(c);
        c.end();
    }
    else if (!d || d->def.elements.empty())
        text(body(17), ImGui::GetCursorScreenPos(), 26 * u, kDim, d ? "This effect has no elements yet. Add one to start." : "No effect open.");
    else if (whole)
        board(st, edit);
    else
        lanes(edit);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    apply_row_edit(edit);
}

// ---- footer ----------------------------------------------------------------------------------------------------------
constexpr float kFooter = 32;
void footer(const State &st)
{
    auto &s = ui();
    const float u = sc(), h = kFooter * u, w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    RSR_TUT_TARGET_RECT("reignite.status", p, ImVec2(p.x + w, p.y + h));
    fill(p, {p.x + w, p.y + h}, kPanel);
    fill(p, {p.x + w, p.y + u}, kLine);
    const auto t = body(16);
    float x = p.x + 16 * u;
    const auto set = active_packages(st);
    std::string packages;
    {
        const bool research = (!s.packages || s.packages->empty()) && st.ruiPackages && !st.ruiPackages->empty();
        const bool withCommon =
            s.commonLoaded && !has_own_packages() && s.loadCommon && (set == s.autoCommon || set == s.merged);
        const std::size_t own = set->size() - (withCommon ? s.autoCommon->size() : 0);
        if (own)
            packages = counted(own, "package", "packages") + (research ? " from ReSearch" : "");
        if (withCommon)
            packages += (own ? ", " : "") + std::string("shared materials loaded");
        if (packages.empty())
            packages = "No packages loaded";
    }
    const float packagesLeft = p.x + w - 16 * u - width(t, packages);
    auto item = [&](const char *id, const std::string &label, ImU32 color, ImU32 dot, const std::string &hint, bool link = false) {
        const float iw = width(t, label) + (dot ? 18 * u : 0);
        if (x + iw > packagesLeft - 16 * u)
            return false;
        const bool hit = area(id, {x, p.y}, {x + iw, p.y + h});
        const bool over = hovered();
        if (dot)
            dl()->AddCircleFilled({x + 5 * u, p.y + h * .5f}, 4.5f * u, dot);
        text(t, {x + (dot ? 18 * u : 0), p.y}, h, over && link ? kWhite : color, label);
        if (over && !hint.empty())
            ImGui::SetTooltip("%s", hint.c_str());
        x += iw + 20 * u;
        return hit;
    };
    if (s.compiler.valid() || s.compilePending)
        item("state", "Preparing preview", kHot, kHot, "");
    else if (!s.compiled)
        item("state", "Ready", kDim, kDim, "");
    else if (s.program && s.scene && !s.sceneReady && !s.blocker.empty())
        item("state", "Preview stopped", kErr, kErr, s.blocker);
    else if (s.program)
        item("state", "Preview ready", kOk, kOk, "");
    else
        item("state", "Preview failed", kErr, kErr, s.blocker);
    if (!s.error.empty())
    {
        // The reason itself, cut to the room there is; the counts after it give way.
        const auto reason = "Error: " + s.error.substr(0, s.error.find('\n'));
        const float iw = std::min(width(t, reason) + 18 * u, packagesLeft - 16 * u - x);
        if (iw > 60 * u)
        {
            const bool hit = area("error", {x, p.y}, {x + iw, p.y + h});
            dl()->AddCircleFilled({x + 5 * u, p.y + h * .5f}, 4.5f * u, kErr);
            text_within(t, {x + 18 * u, p.y}, h, x + iw + u, hovered() ? kWhite : kErr, reason);
            tip((s.error + "\nClick to clear").c_str());
            x += iw + 20 * u;
            if (hit)
                s.error.clear();
        }
    }
    if (has_doc())
    {
        if (item("errors", counted(s.issueCounts[2], "error", "errors"), s.issueCounts[2] ? kErr : kDim, 0, "Open Issues", true))
            focus_issues();
        if (item("warnings", counted(s.issueCounts[1], "warning", "warnings"), s.issueCounts[1] ? kWarn : kDim, 0, "Open Issues",
                 true))
            focus_issues();
        if (item("issues", "Issues", kHot, 0, "Open Issues", true))
            focus_issues();
    }
    if (!plain_help().error.empty())
        item("help", "Help is missing", kErr, 0, "Install RUT again. " + plain_help().error);
    if (!s.schemaError.empty())
        item("schema", "Operator settings are missing", kErr, 0, "Install RUT again. " + s.schemaError);
    if (!s.log.empty() && item("log", s.logLabel, s.logTone == kit::Tone::Err ? kErr : kDim, 0, "Open the log", true))
    {
        s.showStack = true;
        s.maximized = false;
        s.stackTabRequest = StackLog;
    }
    text(t, {packagesLeft, p.y}, h, kDim, packages);
    if (s.canvasHovered && s.scene)
    {
        const bool orbit = scene_view_status(s.scene).camera == SceneCameraMode::orbit;
        std::vector<std::pair<std::string, const char *>> hints{
            {orbit || ::rsr::free_roam_look_button() ? "Right mouse" : "Left mouse", orbit ? "Orbit" : "Look"},
            {"Wheel", orbit ? "Zoom" : "Fly speed"}};
        if (!orbit)
            hints.push_back({"W A S D Q E", "Move"});
        hints.push_back({rsr::keys::label("efct.play_pause"), "Play"});
        float need = 0;
        for (const auto &[key, verb] : hints)
            need += width(semi(16), key) + width(t, verb) + 22 * u;
        float hx = packagesLeft - 12 * u - need;
        if (hx > x)
            for (const auto &[key, verb] : hints)
            {
                text(semi(16), {hx, p.y}, h, kText, key);
                hx += width(semi(16), key) + 6 * u;
                text(t, {hx, p.y}, h, kDim, verb);
                hx += width(t, verb) + 16 * u;
            }
    }
    else if (!s.status.empty() && packagesLeft - x > 60 * u)
        text_within(t, {x, p.y}, h, packagesLeft - 20 * u, kDim, s.status);
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({w, 0});
}
