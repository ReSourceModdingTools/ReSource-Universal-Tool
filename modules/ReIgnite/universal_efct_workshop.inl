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
// 2 arrows that chase each other: play again and again.
void repeat_mark(ImVec2 c, float r, ImU32 color)
{
    auto *draw = dl();
    const float t = std::max(1.f, r * .19f), bend = r * .4f;
    for (const float d : {1.f, -1.f})
    {
        const auto at = [&](float x, float y) { return ImVec2(c.x + x * r * d, c.y + y * r * d); };
        draw->PathLineTo(at(-1, -.1f));
        draw->PathLineTo(at(-1, -.55f + bend / r));
        draw->PathBezierQuadraticCurveTo(at(-1, -.55f), at(-1 + bend / r, -.55f));
        draw->PathLineTo(at(.95f, -.55f));
        draw->PathStroke(color, 0, t);
        draw->PathLineTo(at(.55f, -1));
        draw->PathLineTo(at(1, -.55f));
        draw->PathLineTo(at(.55f, -.1f));
        draw->PathStroke(color, 0, t);
    }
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
void show_page(int page);
void header_bar(const State &st)
{
    auto &s = ui();
    const float u = sc();
    kit::MetricsScope compact;
    auto &m = compact.values();
    m.header_h = 52 * u;
    m.control_h = 32 * u;
    const ImVec2 bar = ImGui::GetCursorScreenPos();
    const float total = ImGui::GetContentRegionAvail().x, h = 52 * u;
    const bool narrow = s.tight;
    kit::Module next = kit::Module::ReIgnite;
    kit::area_header_begin("efct-menubar", kit::Module::ReIgnite, &next);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, kPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, kSelected);
    const auto menuType = body(19);
    ImGui::PushFont(menuType.font, menuType.size);
    static constexpr const char *menus[] = {"File", "Edit", "Add", "View"};
    const auto show = [&](const char *menu) {
        command_menu(menu, st);
        if (std::strcmp(menu, "View"))
            return;
        for (const char *group : {"Scene", "Playback"})
        {
            ImGui::SeparatorText(group);
            command_menu(group, st);
        }
        ImGui::Separator();
        if (ImGui::BeginMenu("Shortcuts"))
        {
            help_menu();
            ImGui::EndMenu();
        }
    };
    if (narrow)
    {
        if (kit::header_menu_begin("Menu"))
        {
            for (const char *menu : menus)
                if (ImGui::BeginMenu(menu))
                {
                    show(menu);
                    ImGui::EndMenu();
                }
            kit::header_menu_end();
        }
    }
    else
        for (const char *menu : menus)
            if (kit::header_menu_begin(menu))
            {
                show(menu);
                kit::header_menu_end();
            }
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    float x = ImGui::GetCursorScreenPos().x + 6 * u;
    const float box = 32 * u, y = bar.y + (h - box) * .5f;
    float right = bar.x + total - 12 * u;
    {
        ButtonLook pak = kAccentButton;
        pak.icon = kit::Icon::Upload;
        const char *label = narrow ? "Save" : "Save into RPak";
        const float w = push_width(label, pak);
        right -= w;
        if (push("save-rpak", label, {right, y - 2 * u}, {w, 36 * u}, pak, can_save_into()))
            save_into_rpak(st);
        tip(!has_doc()          ? "Open or make an effect first."
            : can_save_into()   ? "Replaces the same effects in a package you choose, or adds them."
                                : "A package is being read or written. Wait until that is done.");
        right -= 12 * u;
    }
    if (const auto *d = current())
    {
        const auto undoTip = s.history.can_undo() ? rsr::keys::hint("Undo " + s.history.undo_label(), "efct.undo") : "Nothing to undo";
        const auto redoTip = s.history.can_redo() ? rsr::keys::hint("Redo " + s.history.redo_label(), "efct.redo") : "Nothing to redo";
        if (round_tool("undo", {x, y}, box, undoTip, can_undo()))
            undo();
        curved_arrow({x + box * .5f, y + box * .5f}, 10 * u, true, faded(kText, can_undo()));
        x += box + 4 * u;
        if (round_tool("redo", {x, y}, box, redoTip, can_redo()))
            redo();
        curved_arrow({x + box * .5f, y + box * .5f}, 10 * u, false, faded(kText, can_redo()));
        x += box + 12 * u;
        // The effect in the middle of the window, or of the room the menus leave.
        const std::string name = (d->def.name.empty() ? "(unnamed)" : d->def.name) +
                                 (s.docs.size() > 1 ? " and " + std::to_string(s.docs.size() - 1) + " more" : "");
        const auto &from = s.documentPath.empty() ? d->source : s.documentPath;
        std::string file = from.empty() ? "new" : path_text(from.filename());
        if (s.loader.valid())
            file = "loading packages";
        else if (s.saver.valid())
            file = format("writing RPak, %.0f s", ImGui::GetTime() - s.saverStarted);
        else if (unsaved())
            file += ", unsaved";
        const auto big = semi(19), small_ = body(16);
        const float room = right - x, nameW = width(big, name), fileW = width(small_, file) + 12 * u;
        const bool both = nameW + fileW <= room;
        const float w = std::min(room, nameW + (both ? fileW : 0));
        if (w > 40 * u)
        {
            const float px = std::clamp(bar.x + (total - w) * .5f, x, right - w);
            const bool hit = area("effect-name", {px, y}, {px + w, y + box});
            RSR_TUT_TARGET("reignite.effect_name");
            text_within(big, {px, y}, box, px + std::min(w, nameW + u), hovered() ? kHot : kText, name);
            if (both)
                text(small_, {px + nameW + 12 * u, y + u}, box, unsaved() ? kGold : kDim, file);
            tip((name + "\n" + file + "\nOpen the settings of the whole effect").c_str());
            if (hit)
            {
                s.maximized = false;
                s.sel = {s.sel.doc, -1, -1, -1, -1};
                show_page(PropEffect);
            }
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
// What stands over the preview: how it looks, its control points and a weapon to hold it against. The one that is open
// goes back when it is pressed again.
void stage_overlays(const ImRect &canvas, const SceneStatus &)
{
    auto &s = ui();
    const float u = sc(), in = 12 * u, h = 36 * u, right = canvas.Max.x - in;
    const bool narrow = canvas.GetWidth() < 520 * u;
    struct Panel
    {
        const char *dock, *label, *brief, *hint, *key;
    };
    static constexpr Panel panels[] = {
        {"Look", "Look", "Look", "Light, camera and playback of the preview", nullptr},
        {"Control points", "Control points", "Points", "Move the points the effect follows", "efct.control_points"},
        {"Weapon view", "Weapon", "Weapon", "See the effect on a weapon", "efct.weapon_view"}};
    const auto t = body(18);
    float all = 8 * u + h;
    for (const auto &p : panels)
        all += width(t, narrow ? p.brief : p.label) + 28 * u;
    float x = std::max(canvas.Min.x + in, right - all);
    const float y = canvas.Min.y + in;
    RSR_TUT_TARGET_RECT("reignite.tools", ImVec2(x, y), ImVec2(right, y + h + 8 * u));
    fill({x, y}, {right, y + h + 8 * u}, kGlass, 6 * u);
    x += 4 * u;
    for (const auto &p : panels)
    {
        const char *label = narrow ? p.brief : p.label;
        const float w = width(t, label) + 28 * u;
        const bool on = s.dock == p.dock && !s.maximized;
        ButtonLook look = on ? ButtonLook{kSelected, kSelected, kText, Face::Body, 18} : kBareButton;
        look.px = 18;
        if (push(p.dock, label, {x, y + 4 * u}, {w, h}, look))
            toggle_dock(p.dock);
        tip((p.key ? rsr::keys::hint(p.hint, p.key) : std::string(p.hint)).c_str());
        x += w;
    }
    ButtonLook big = s.maximized ? ButtonLook{kSelected, kSelected, kText} : kBareButton;
    big.icon = kit::Icon::Maximize;
    if (push("maximize", "", {x, y + 4 * u}, {h, h}, big))
        s.maximized = !s.maximized;
    tip(rsr::keys::hint(s.maximized ? "Show the panels again" : "Only the preview", "efct.maximize").c_str());
}

// ---- time row: play, the burning fuse and the speed ------------------------------------------------------------------
float bench_height(float)
{
    return 60 * sc();
}
// Least height of the preview with its time row and the buttons above it.
float viewport_least(float width)
{
    return bench_height(width) + 120 * sc();
}
void playback_options(Column &c);
void bench(const SceneStatus &status, float height)
{
    auto &s = ui();
    const float u = sc();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 end{o.x + w, o.y + height};
    RSR_TUT_TARGET_RECT("reignite.timeline", o, end);
    fill(o, end, kPanel);
    fill(o, {end.x, o.y + u}, kLine);
    const bool ready = s.scene && s.sceneReady;
    const float side = 36 * u, y = o.y + (height - side) * .5f;
    float x = o.x + 14 * u;
    ButtonLook button = kBareButton;
    button.icon = s.playing ? kit::Icon::Pause : kit::Icon::Play;
    if (push("play", "", {x, y}, {side, side}, button, ready))
        toggle_play();
    tip(rsr::keys::hint(s.playing ? "Pause" : "Play", "efct.play_pause").c_str());
    x += side + 4 * u;
    button.icon = kit::Icon::Refresh;
    if (push("restart", "", {x, y}, {side, side}, button, ready))
        restart_effect();
    tip(rsr::keys::hint("Restart", "efct.restart").c_str());
    x += side + 14 * u;
    const double window = std::max(1e-3, ready ? status.window : 1.), time = ready ? status.time : 0;
    const auto clock = format("%.2f s", time);
    text(body(19), {x, y}, side, kText, clock);
    x += std::max(width(body(19), "00.00 s"), width(body(19), clock)) + 12 * u;
    // From the right edge: speed, loop, length.
    const auto speed = format("%.3gx", s.speed);
    const float speedW = std::max(44 * u, width(body(18), speed) + 18 * u);
    float right = end.x - 12 * u - speedW;
    ButtonLook plain = kBareButton;
    plain.px = 18;
    if (push("speed", speed, {right, y}, {speedW, side}, plain))
        ImGui::OpenPopup("speeds");
    RSR_TUT_FLOAT("reignite.speed", &s.speed);
    tip("Speed, length and randomness of the preview");
    ImGui::SetNextWindowPos({end.x - 8 * u, y - 6 * u}, ImGuiCond_Appearing, {1, 1});
    ImGui::SetNextWindowSize({340 * u, 0});
    if (ImGui::BeginPopup("speeds"))
    {
        for (const float v : {.25f, .5f, 1.f})
            if (ImGui::MenuItem(format("%.3gx", v).c_str(), nullptr, s.speed == v))
                s.speed = v;
        ImGui::Separator();
        Column c;
        c.w = 340 * u - 2 * ImGui::GetStyle().WindowPadding.x;
        playback_options(c);
        c.end(0);
        RSR_TUT_TARGET_WINDOW("reignite.view_options");
        ImGui::EndPopup();
    }
    right -= side + 2 * u;
    if (round_tool("loop", {right, y}, side,
                   s.loop ? "Plays again when it ends. Press to stop at the end." : "Stops at the end. Press to play again and again.", true))
        toggle_loop();
    repeat_mark({right + side * .5f, y + side * .5f}, 9 * u, s.loop ? kHot : kText);
    if (s.loop)
        fill({right + 8 * u, y + side - 3 * u}, {right + side - 8 * u, y + side - u}, kAccent);
    right -= 10 * u;
    const auto length = format("%.2f s", ready ? status.window : 0.);
    right -= width(body(16), length);
    text(body(16), {right, y}, side, kDim, length);
    right -= 14 * u;
    if (right - x < 40 * u)
        return;
    // The fuse: burnt up to now, a mark where each element starts, the spark at the playhead.
    const float left = x + 6 * u, mid = o.y + height * .5f;
    const auto place = [&](double t) { return left + float(t / window) * (right - left); };
    const float head = std::clamp(place(time), left, right);
    cord({head, mid - 5 * u}, {right, mid + 5 * u});
    if (head > left)
        cord({left, mid - 4 * u}, {head, mid + 4 * u}, true);
    std::map<double, std::string> pins;
    const auto &looks = element_looks();
    if (const auto *d = current())
        for (std::size_t i = 0; i < looks.size() && i < d->def.elements.size(); ++i)
            if (looks[i].light >= 0 && looks[i].light <= window)
                pins[looks[i].light] += "\n" + d->def.elements[i].name;
    for (const auto &[t, names] : pins)
        fill({place(t) - u, mid - 13 * u}, {place(t) + u, mid + 13 * u}, kText);
    if (ready)
        spark({head, mid}, .7f);
    ImGui::BeginDisabled(!ready);
    area("scrub", {left - 6 * u, o.y + 6 * u}, {right + 6 * u, end.y - 6 * u});
    RSR_TUT_TARGET("reignite.scrubber");
    const double under = window * std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.f, 1.f);
    if (ImGui::IsItemActive())
    {
        s.manualTime = under;
        seek_scene_view(s.scene, s.manualTime);
    }
    if (hovered())
    {
        std::string lit;
        for (const auto &[t, names] : pins)
            if (std::fabs(place(t) - ImGui::GetIO().MousePos.x) < 5 * u)
                lit += "\nStarts at " + format("%.2f s", t) + names;
        ImGui::SetTooltip("%.3f s%s", under, lit.c_str());
    }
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
        const ImU32 tint = std::size_t(e) < looks.size() ? looks[std::size_t(e)].tint : kText;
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
        fill(shape, kRaised);
        fill(plate_shape(a, {b.x, a.y + 10 * u}, 10 * u), selected ? kAccent : tint);
        element_picture(set, el, tint, {a.x + 6 * u, a.y + 16 * u}, {b.x - 6 * u, a.y + 78 * u});
        if (selected || over)
            dl()->AddRect({a.x + 6 * u, a.y + 16 * u}, {b.x - 6 * u, a.y + 78 * u}, selected ? kAccent : rgb(0xf08d55, 150), 0, 0,
                          3 * u);
        text_within(semi(16), {a.x + 10 * u, a.y + 82 * u}, 21 * u, b.x - 8 * u, kText, el.name.empty() ? "(unnamed)" : el.name);
        text_within(body(15), {a.x + 10 * u, a.y + 102 * u}, 19 * u, b.x - 6 * u, kDim,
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
    const int tab = s.stackTab;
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
// What the preview cannot show; the footer and the notes page count the same things.
std::size_t note_count()
{
    const auto &s = ui();
    return s.issueCounts[1] + s.issueCounts[2] + !plain_help().error.empty() + !s.schemaError.empty() +
           !settings_layout().error.empty() + (s.compiled && !s.blocker.empty() && !(s.issueCounts[1] + s.issueCounts[2]));
}
void footer(const State &)
{
    auto &s = ui();
    const float u = sc(), h = kFooter * u, w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    RSR_TUT_TARGET_RECT("reignite.status", p, ImVec2(p.x + w, p.y + h));
    fill(p, {p.x + w, p.y + h}, kPanel);
    fill(p, {p.x + w, p.y + u}, kLine);
    const auto t = body(16);
    float x = p.x + 16 * u;
    const float end = p.x + w - 16 * u;
    auto item = [&](const char *id, const std::string &label, ImU32 dot, const std::string &hint) {
        const float iw = std::min(width(t, label) + 19 * u, end - x);
        if (iw < 60 * u)
            return false;
        const bool hit = area(id, {x, p.y}, {x + iw, p.y + h});
        const bool over = hovered();
        dl()->AddCircleFilled({x + 5 * u, p.y + h * .5f}, 4.5f * u, dot);
        text_within(t, {x + 18 * u, p.y}, h, x + iw + u, over ? kWhite : kText, label);
        tip(hint.empty() ? nullptr : hint.c_str());
        x += iw + 20 * u;
        return hit;
    };
    if (s.compiler.valid() || s.compilePending)
        item("state", "Preparing preview", kAccent, "");
    else if (s.compiled && (!s.program || (s.scene && !s.sceneReady && !s.blocker.empty())))
        if (item("state", "The preview stopped", kErr, s.blocker + "\nClick for the notes"))
            focus_issues();
    if (!s.error.empty() && item("error", s.error.substr(0, s.error.find('\n')), kErr, s.error + "\nClick to clear"))
        s.error.clear();
    if (const auto notes = has_doc() ? note_count() : 0)
        if (item("notes", counted(notes, "preview note", "preview notes"), s.issueCounts[2] ? kErr : kGold,
                 "What the preview cannot show, and the log"))
            focus_issues();
    if (s.program && s.scene && s.sceneReady)
    {
        // 4 times a second: a number that changes every frame cannot be read.
        if (!s.hudParticles[0] || ImGui::GetTime() - s.hudAt > .25)
        {
            s.hudAt = ImGui::GetTime();
            std::snprintf(s.hudParticles, sizeof(s.hudParticles), "%s",
                          counted(scene_view_status(s.scene).live_particles, "particle", "particles").c_str());
        }
        std::string hint = "Alive in the preview now";
        if (s.compileMs > 0)
            hint += format("\nThe preview was compiled in %.1f ms", s.compileMs);
        if (item("particles", s.hudParticles, kOk, hint))
            focus_issues();
    }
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
        float hx = end + 16 * u - need;
        if (hx > x)
            for (const auto &[key, verb] : hints)
            {
                text(semi(16), {hx, p.y}, h, kText, key);
                hx += width(semi(16), key) + 6 * u;
                text(t, {hx, p.y}, h, kDim, verb);
                hx += width(t, verb) + 16 * u;
            }
    }
    else if (!s.status.empty() && end - x > 60 * u)
        text_within(t, {std::max(x, end - width(t, s.status) - u), p.y}, h, end, kDim, s.status);
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({w, 0});
}
