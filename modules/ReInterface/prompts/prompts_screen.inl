/* The Prompts tab of ReInterface, from the approved mockup (reinterface.html, prompts and flow): the prompts on the left,
   the live picture in the middle and the settings on the right. Stage shows every key press of a prompt with its actions,
   Flow shows them as lanes and the settings of 1 step. Both edit the same document. Scripts and the event log open below
   the picture on request. The document, worker jobs and preview are in prompts_ui.inl. */
namespace interact
{
namespace look = rui_look;
using look::Face;

// ---------------------------------------------------------------- problems
struct Issue
{
    bool error;
    int item;
    std::string field, message;
};
/* The checks of the last worker run, errors first. */
std::vector<Issue> issues(Ui &u)
{
    std::vector<Issue> out;
    if (!u.hasGen)
        return out;
    for (const bool error : {true, false})
        if (auto *list = member(u.gen, error ? "errors" : "warnings"); list && list->IsArray())
            for (auto &x : list->GetArray())
                out.push_back({error, int(num(member(x, "item"), -1)), text_of(member(x, "field")),
                               text_of(member(x, "message"))});
    return out;
}
ImU32 issue_color(const Issue &issue)
{
    return issue.error ? look::kRed : look::kGold;
}
/* The first problem of the chosen prompt whose field is `field` or lies inside it. */
const Issue *issue_at(const Ui &u, const std::vector<Issue> &all, const std::string &field)
{
    for (auto &x : all)
        if (x.item == u.cur && x.field.starts_with(field) &&
            (x.field.size() == field.size() || x.field[field.size()] == '.' || x.field[field.size()] == '['))
            return &x;
    return nullptr;
}
void issue_line(const Issue *issue)
{
    if (!issue)
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, issue_color(*issue));
    ImGui::TextWrapped("%s", issue->message.c_str());
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------- parts
/* A key cap with its left edge at x and centred on y. Returns its width. */
float cap_width(const char *key, float px)
{
    return std::max((px + 12) * sc(), look::width(look::type(Face::Semi, px), key) + 14 * sc());
}
float cap(float x, float y, const char *key, float px, float alpha = 1)
{
    const float w = cap_width(key, px), h = (px + 10) * sc();
    const auto t = look::type(Face::Semi, px);
    look::fill({x, y - h * .5f}, {x + w, y + h * .5f}, look::rgb(0xf1f1ee, int(255 * alpha)), 4 * sc());
    look::text(t, {x + (w - look::width(t, key)) * .5f, y - h * .5f}, h, ui::with_alpha(look::kInk, alpha), key);
    return w;
}
/* Plain controls that lie on a bone sheet. */
class Ink
{
  public:
    explicit Ink(Face face, float px)
    {
        const auto t = look::type(face, px);
        ImGui::PushFont(t.font, t.size);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * sc(), 2 * sc()});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        const std::pair<ImGuiCol, ImU32> colors[] = {{ImGuiCol_Text, look::kInk},
                                                     {ImGuiCol_TextDisabled, look::kInkDim},
                                                     {ImGuiCol_FrameBg, 0},
                                                     {ImGuiCol_FrameBgHovered, look::rgb(0x58c4dc, 60)},
                                                     {ImGuiCol_FrameBgActive, look::rgb(0x58c4dc, 90)},
                                                     {ImGuiCol_InputTextCursor, look::kInk},
                                                     {ImGuiCol_TextSelectedBg, look::rgb(0x58c4dc, 150)}};
        for (const auto &[slot, color] : colors)
            ImGui::PushStyleColor(slot, color);
        count = int(std::size(colors));
    }
    ~Ink()
    {
        ImGui::PopStyleColor(count);
        ImGui::PopStyleVar(2);
        ImGui::PopFont();
    }
    Ink(const Ink &) = delete;
    Ink &operator=(const Ink &) = delete;

  private:
    int count = 0;
};
/* A row that opens or closes a group of settings. */
bool disclosure(const char *label, bool *open)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x), h = 32 * sc();
    if (ImGui::InvisibleButton(label, {w, h}))
        *open = !*open;
    const ImU32 ink = ImGui::IsItemHovered() ? look::kWhite : look::kSideText;
    ui::draw_icon(look::dl(), *open ? ui::Icon::ChevronDown : ui::Icon::ChevronRight, {p.x + 8 * sc(), p.y + h * .5f},
                  16 * sc(), ink);
    look::text(look::type(Face::Semi, 19), {p.x + 22 * sc(), p.y}, h, ink, label);
    return *open;
}
bool painted_check(Ui &u, V &o, const char *k, const char *label)
{
    bool v = gb(o, k);
    const bool hit = look::check(label, &v, ImGui::GetCursorScreenPos());
    if (hit)
        pb(u, o, k, v);
    return hit;
}
float label_width()
{
    return 122 * sc();
}
/* Label, slider and number box. The slider covers `reachable` at least and the value when it is higher; the box takes
   any number. The item left behind is the box. */
void amount_row(Ui &u, V &o, const char *k, const char *label, float reachable, const char *format)
{
    const auto step = [&](double v) {
        const double unit = reachable >= 50 ? 1 : .1;
        return std::round(v / unit) * unit;
    };
    ImGui::PushID(k);
    row_label(label, label_width());
    const float box = 76 * sc(), gap = 8 * sc(), room = ImGui::GetContentRegionAvail().x - box - gap;
    double v = gn(o, k);
    if (room > 48 * sc())
    {
        auto *kept = ImGui::GetStateStorage();
        const auto id = ImGui::GetID("##slider");
        float top = std::max(reachable, float(v)), at = float(v);
        if (ImGui::GetActiveID() == id)
            top = kept->GetFloat(id, top); // the end of the scale stays put during a drag
        else
            kept->SetFloat(id, top);
        ImGui::SetNextItemWidth(room);
        if (ImGui::SliderFloat("##slider", &at, 0, top, "", ImGuiSliderFlags_NoInput))
            pn(u, o, k, v = step(at));
        ImGui::SameLine(0, gap);
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputDouble("##box", &v, 0, 0, format))
        pn(u, o, k, v);
    ImGui::PopID();
}
/* Buttons of the same line, as wide as the room together. Returns the one that was clicked, or -1. */
int halves(const char *left, const char *right, bool leftOn = true, bool rightOn = true)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float gap = 8 * sc(), w = (ImGui::GetContentRegionAvail().x - gap) * .5f;
    int hit = -1;
    ImGui::BeginDisabled(!leftOn);
    if (look::tool(left, ui::Icon::None, left, p, look::kDark, w))
        hit = 0;
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!rightOn);
    if (look::tool(right, ui::Icon::None, right, {p.x + w + gap, p.y}, look::kDark, w))
        hit = 1;
    ImGui::EndDisabled();
    return hit;
}
void open_dialog(Ui &u);
/* Shows the settings that a problem is about. */
void show_issue(Ui &u, const Issue &issue)
{
    if (!item(u, issue.item))
        return;
    select_item(u, issue.item);
    for (int i = 0; i < int(std::size(kSlots)); ++i)
        if (issue.field.starts_with(kSlots[i].key))
        {
            u.stepSlot = i;
            u.pane = 0;
            return;
        }
    const auto one_of = [&](std::initializer_list<std::string_view> fields) {
        return std::ranges::find(fields, std::string_view(issue.field)) != fields.end();
    };
    if (one_of({"group", "dist", "fov", "prio", "cooldown", "single"}))
        u.pane = 1;
    else if (one_of({"name", "id", "place", "classname", "target", "model", "pos", "ang"}))
    {
        u.pane = 2;
        u.view = 0; // Flow has no Placement
    }
}
/* Unsaved work is never dropped without an answer. */
void guarded(Ui &u, std::function<void()> next)
{
    if (u.open && u.dirty && !u.practice)
        u.pending = std::move(next);
    else
        next();
}
void open_dialog(Ui &u)
{
    guarded(u, [&u] {
        if (auto p = file_dialog(false, kDocFilter, nullptr); !p.empty())
            open_file(u, p);
    });
}
void unsaved_dialog(Ui &u)
{
    constexpr const char *title = "Unsaved changes";
    if (!u.pending)
        return;
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::TextUnformatted("The prompts have unsaved changes. Save them first?");
    const auto answer = [&](bool go) {
        auto next = std::exchange(u.pending, nullptr);
        ImGui::CloseCurrentPopup();
        if (go)
            next();
    };
    if (ui::primary_button("Save") && save(u, false))
        answer(true);
    ImGui::SameLine();
    if (ImGui::Button("Discard"))
        answer(true);
    ImGui::SameLine();
    if (ImGui::Button("Keep editing") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        answer(false);
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- top bar
void file_menu(Ui &u, State &s, bool idle)
{
    if (!ImGui::BeginPopup("prompts-file-menu"))
        return;
    if (ImGui::MenuItem("New prompts", nullptr, false, idle))
        guarded(u, [&u, &s] { new_doc(u, s); });
    RSR_TUT_TARGET("reconnect.new");
    if (ImGui::MenuItem("Open...", nullptr, false, idle))
        open_dialog(u);
    if (ImGui::MenuItem("From a map...", nullptr, false, idle && u.open))
        do_import(u, s);
    ImGui::Separator();
    if (ImGui::MenuItem("Save", rsr::keys::label("prompts.save").c_str(), false, u.open))
        save(u, false);
    RSR_TUT_TARGET("reconnect.save");
    if (ImGui::MenuItem("Save as...", nullptr, false, u.open))
        save(u, true);
    ImGui::Separator();
    if (ImGui::MenuItem("Validate", nullptr, false, idle && u.open))
        do_validate(u, s);
    RSR_TUT_TARGET("reconnect.validate");
    if (u.open)
    {
        ImGui::Separator();
        row_label("Mod name", 100 * sc());
        text_field(u, u.doc, "mod", "##mod", 260 * sc());
        RC_TUT_TEXT("reconnect.mod_name", u, u.doc, "mod");
    }
    ImGui::EndPopup();
}
void module_bar(Ui &u, State &s)
{
    const float h = 48 * sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 bar = ImGui::GetCursorScreenPos();
    look::fill(bar, {bar.x + w, bar.y + h}, look::rgb(0x26292f));
    const auto in_bar = [&](float x, float height) { return ImVec2{x, bar.y + (h - height) * .5f}; };
    const auto after = [&](float gap) { return ImGui::GetItemRectMax().x + gap * sc(); };
    ImGui::SetCursorScreenPos(in_bar(bar.x + 12 * sc(), ui::met().control_h));
    auto next = ui::Module::ReInterface;
    ui::compact_module_dropdown(ui::Module::ReInterface, &next);
    if (next != ui::Module::ReInterface)
        switch_module(s, next);
    const bool idle = !busy(u);
    if (look::tool("File", ui::Icon::None, "File", in_bar(after(8), 36 * sc()), look::kFlat) ||
        RSR_TUT_DO("reconnect.open_file_menu"))
        ImGui::OpenPopup("prompts-file-menu");
    RSR_TUT_CONTROL("reconnect.file");
    float left = after(12);
    file_menu(u, s, idle);
    if (u.open)
    {
        look::fill({left, bar.y + 10 * sc()}, {left + sc(), bar.y + h - 10 * sc()}, look::kFieldLine);
        const auto mono = look::type(Face::Mono, 17), fine = look::type(Face::Body, 16);
        const std::string title = u.path.empty() ? gs(u.doc, "mod") : path_text(path_utf8(u.path).filename());
        left += 13 * sc();
        look::text(mono, {left, bar.y}, h, look::kSideText, title);
        left += look::width(mono, title);
        if (u.dirty)
        {
            look::text(fine, {left + 10 * sc(), bar.y}, h, look::kGold, "unsaved");
            left += 10 * sc() + look::width(fine, "unsaved");
        }
    }
    float right = 0;
    const int tab = rui_tabs(in_bar(std::max(left + 12 * sc(), bar.x + (w - rui_tabs_width()) * .5f), 36 * sc()),
                             kRuiPrompts, right);
    if (tab >= 0)
    {
        ruiTabRequest = tab;
        switch_module(s, ui::Module::ReInterface);
    }
    const float installW = look::icon_text_width(ui::Icon::None, "Install to game", false),
                saveW = look::icon_text_width(ui::Icon::Upload, "Save as mod", true);
    const float x = std::max(right + 12 * sc(), bar.x + w - 20 * sc() - installW - saveW);
    ImGui::BeginDisabled(!u.open || !idle);
    if (look::tool("Install to game", ui::Icon::None, "Install to game", in_bar(x, 36 * sc()), look::kDark, installW))
        do_install(u, s);
    ui::item_tooltip(!u.open   ? "Open or make prompts first."
                     : !idle   ? "Wait until the running job ends."
                     : skit::game_root(s).empty()
                         ? "Writes the mod into the game. No game folder is set in Settings, so this asks for it."
                         : "Writes the mod into the mods folder of the game set in Settings.");
    RSR_TUT_TARGET("reconnect.install");
    if (look::tool("Save as mod", ui::Icon::Upload, "Save as mod", in_bar(x + installW + 8 * sc(), 36 * sc()), look::kOn,
                   saveW))
        do_export(u, s);
    ui::item_tooltip(!u.open ? "Open or make prompts first."
                     : !idle ? "Wait until the running job ends."
                             : "Writes the finished mod into a folder you choose.");
    RSR_TUT_TARGET("reconnect.export");
    ImGui::EndDisabled();
    RSR_TUT_TARGET_RECT("reconnect.bar", bar, ImVec2(bar.x + w, bar.y + h));
    look::advance(bar, {w, h});
}

// ---------------------------------------------------------------- the list on the left
void new_menu(Ui &u)
{
    if (!ImGui::BeginPopup("prompts-new-menu"))
        return;
    if (ImGui::MenuItem("Blank prompt"))
        add_item(u);
    if (u.practice)
        RSR_TUT_CONTROL("reconnect.new_item");
    if (auto *it = item(u); it && ImGui::MenuItem(("Copy of " + gs(*it, "name")).c_str()))
        add_item(u, it);
    if (u.deletedAt >= 0 && ImGui::MenuItem(("Bring back " + gs(u.deleted, "name")).c_str()))
        restore_item(u);
    ImGui::Separator();
    ImGui::TextDisabled("Samples");
    if (auto *list = member(samples(), "items"); list && list->IsArray())
        for (auto &x : list->GetArray())
            if (ImGui::MenuItem(gs(x, "name").c_str()))
                add_item(u, &x, true);
    ImGui::EndPopup();
}
void item_rows(Ui &u, const std::vector<Issue> &all)
{
    constexpr float kRowHeight = 46;
    std::vector<std::string> ids;
    for (int i = 0; i < count(u); ++i)
        ids.push_back(gs(*item(u, i), "id"));
    u.list.show(u.path);
    u.list.anchor(std::move(ids), kRowHeight * sc() + ImGui::GetStyle().ItemSpacing.y, ImGui::GetCursorPosY(), false);
    for (int i = 0; i < count(u); ++i)
    {
        ImGui::PushID(i);
        const bool on = i == u.cur;
        const auto r = look::row("##prompt", kRowHeight, 12, on);
        if (r.pressed && !on)
            select_item(u, i);
        RSR_TUT_CONTROL_N("reconnect.item.", gs(*item(u, i), "id"));
        if (ImGui::BeginPopupContextItem("##item-menu"))
        {
            if (ImGui::MenuItem("Duplicate"))
                add_item(u, item(u, i));
            if (ImGui::MenuItem("Delete"))
            {
                u.cur = i;
                delete_item(u);
            }
            ImGui::EndPopup();
        }
        /* Looked up after the menu: Duplicate and Delete reallocate or shift the item array. */
        if (auto *it = item(u, i))
        {
            const auto fine = look::type(Face::Body, 16);
            const auto keys = keys_summary(*it, u.pad);
            const float line = r.b.y - r.a.y;
            float right = r.b.x - 14 * sc() - look::width(fine, keys);
            look::text(fine, {right, r.a.y}, line, on ? look::kCyanInk : look::kInkDim, keys);
            if (std::ranges::any_of(all, [&](const Issue &x) { return x.error && x.item == i; }))
            {
                right -= 24 * sc();
                ui::draw_icon(look::dl(), ui::Icon::Error, {right + 8 * sc(), r.a.y + line * .5f}, 18 * sc(),
                              look::rgb(0xa32d20));
            }
            look::text_within(look::type(Face::Semi, 18), {r.a.x + 14 * sc(), r.a.y}, line, right - 8 * sc(),
                              on ? look::kCyanInk : look::kInk, gs(*it, "name"));
        }
        ImGui::PopID();
    }
    if (!count(u))
        ImGui::TextWrapped("No prompts yet. Choose New, or take them from a map.");
}
void rail(Ui &u, State &s, ImVec2 size, const std::vector<Issue> &all)
{
    look::ground(size, true);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14 * sc(), 10 * sc()});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
    ImGui::BeginChild("##prompt-rail", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    {
        const look::Panel colors(true);
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const ImVec2 button = look::heading("Prompts");
        const float newW = look::icon_text_width(ui::Icon::Plus, "New", false);
        if (look::tool("new-prompt", ui::Icon::Plus, "New", {top.x + w - newW, button.y - 2 * sc()}, look::kDark, newW) ||
            RSR_TUT_DO("reconnect.open_new_menu"))
            ImGui::OpenPopup("prompts-new-menu");
        new_menu(u);
        look::advance(top, {w, 44 * sc()});
        const float gap = ImGui::GetStyle().ItemSpacing.y, below = (44 + 46 + 36) * sc() + 4 * gap,
                    rows = count(u) ? float(count(u)) * (46 * sc() + gap) : 60 * sc();
        ImGui::BeginChild("##prompt-rows", {0, std::max(46 * sc(), std::min(rows, ImGui::GetContentRegionAvail().y - below))});
        item_rows(u, all);
        ImGui::EndChild();
        RSR_TUT_TARGET_RECT("reconnect.list", top, ImGui::GetItemRectMax());
        look::heading("Attach to");
        const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + 46 * sc()};
        look::bone(look::plate_shape(a, b, 12 * sc()), a, b);
        {
            const Ink ink(Face::Semi, 18);
            ImGui::PushStyleColor(ImGuiCol_TextDisabled, look::kInk);
            std::string map = gs(u.doc, "map");
            ImGui::SetCursorScreenPos({a.x + 10 * sc(), a.y + (46 * sc() - ImGui::GetFrameHeight()) * .5f});
            ImGui::SetNextItemWidth(w - 24 * sc());
            if (ImGui::InputTextWithHint("##map", "Every map", &map))
                ps(u, u.doc, "map", map);
            ImGui::PopStyleColor();
        }
        tip("The mod works on every map. Type a map name to use it on that map only.");
        RSR_TUT_TARGET("reconnect.map_name");
        look::advance(a, {w, 46 * sc()});
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const int hit = halves("Open", "From a map", !busy(u), !busy(u));
        const float half = (w - 8 * sc()) * .5f, buttonH = 36 * sc();
        RSR_TUT_TARGET_RECT("reconnect.open", row, ImVec2(row.x + half, row.y + buttonH));
        RSR_TUT_TARGET_RECT("reconnect.import", ImVec2(row.x + w - half, row.y), ImVec2(row.x + w, row.y + buttonH));
        if (hit == 0)
            open_dialog(u);
        else if (hit == 1)
            do_import(u, s);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

// ---------------------------------------------------------------- the picture and what is below it
void picture(Ui &u, ImVec2 size)
{
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + size.x, a.y + size.y};
    ImGui::SetNextItemAllowOverlap();
    stage(u, size);
    if (look::ToolPlate views("##views", a, b); views)
    {
        if (views.button("Stage", ui::Icon::None, "Stage", u.view == 0))
            u.view = 0;
        if (views.button("Flow", ui::Icon::None, "Flow", u.view == 1))
            u.view = 1;
        RSR_TUT_TARGET_WINDOW("reconnect.views");
    }
    if (look::ToolPlate inputs("##inputs", a, b, look::ToolPlate::plate_width({"Keyboard", "Controller"})); inputs)
    {
        if (inputs.button("Keyboard", ui::Icon::None, "Keyboard", !u.pad))
            u.pad = false;
        RSR_TUT_CONTROL("reconnect.preview.keyboard");
        if (inputs.button("Controller", ui::Icon::None, "Controller", u.pad))
            u.pad = true;
        RSR_TUT_CONTROL("reconnect.preview.gamepad");
    }
}
/* Acts like a use key for as long as the mouse holds it. */
float key_button_width(const char *key, const char *label)
{
    return 32 * sc() + cap_width(key, 16) + look::width(look::type(Face::Body, 19), label);
}
void key_button(Ui &u, ImVec2 p, const char *key, const char *label, int which)
{
    const float w = key_button_width(key, label), h = 36 * sc();
    look::area(label, p, {p.x + w, p.y + h});
    if (ImGui::IsItemActivated())
        key_down(u, which);
    if (ImGui::IsItemDeactivated() && u.key == which)
        key_up(u);
    const bool held = ImGui::IsItemActive();
    look::fill(p, {p.x + w, p.y + h}, held ? look::kCyan : ImGui::IsItemHovered() ? look::kToolHover : look::kTool, 5 * sc());
    const float capW = cap(p.x + 10 * sc(), p.y + h * .5f, key, 16);
    look::text(look::type(Face::Body, 19), {p.x + 18 * sc() + capW, p.y}, h, held ? look::kCyanInk : look::kWhite, label);
}
void toggle_lower(Ui &u, int what)
{
    u.lower = u.lower == what ? kLowerNone : what;
}
void bench(Ui &u, ImVec2 size)
{
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + size.x, a.y + size.y};
    look::steel(a, b);
    look::fill(a, {b.x, a.y + 2 * sc()}, look::kFrame);
    ImGui::BeginChild("##bench", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const look::Panel colors(true);
        const auto body = look::type(Face::Body, 19);
        const char *use = binding_key("use", u.pad), *alternate = binding_key("use_alt", u.pad);
        const char *scripts = u.lower == kLowerScripts ? "Hide scripts" : "Show scripts";
        const float y = a.y + (size.y - 36 * sc()) * .5f, gap = 10 * sc(), box = 70 * sc(),
                    useW = key_button_width(use, "Use"), altW = key_button_width(alternate, "Alternate"),
                    labelW = look::width(body, "Distance"),
                    resetW = look::icon_text_width(ui::Icon::None, "Start over", false);
        float scriptsW = look::icon_text_width(ui::Icon::Code, "Hide scripts", false);
        const float fixed = 32 * sc() + useW + altW + labelW + box + resetW + 7 * gap;
        const bool narrow = size.x < fixed + scriptsW + 80 * sc();
        if (narrow)
            scriptsW = 36 * sc();
        const float slider = std::clamp(size.x - fixed - scriptsW, 40 * sc(), 200 * sc());
        float x = a.x + 16 * sc();
        key_button(u, {x, y}, use, "Use", 1);
        RSR_TUT_TARGET("reconnect.preview.use");
        x += useW + gap;
        key_button(u, {x, y}, alternate, "Alternate", 2);
        x += altW + 2 * gap;
        look::text(body, {x, y}, 36 * sc(), look::kWhite, "Distance");
        x += labelW + gap;
        const float frameY = y + (36 * sc() - ImGui::GetFrameHeight()) * .5f;
        ImGui::SetCursorScreenPos({x, frameY});
        ImGui::SetNextItemWidth(slider);
        if (ImGui::SliderFloat("##dist", &u.dist, 0, float(u.rules.maxDistance), "", ImGuiSliderFlags_NoInput))
            u.dist = std::round(u.dist);
        tip("How far the player stands from the object.");
        RSR_TUT_FLOAT("reconnect.preview.distance", &u.dist);
        x += slider + gap;
        ImGui::SetCursorScreenPos({x, frameY});
        ImGui::SetNextItemWidth(box);
        ImGui::InputFloat("##dist-box", &u.dist, 0, 0, "%.0f");
        x = std::max(x + box + gap, b.x - 16 * sc() - scriptsW - gap - resetW);
        if (look::tool("Start over", ui::Icon::None, "Start over", {x, y}, look::kDark, resetW))
        {
            reset_preview(u);
            u.log.clear();
        }
        RSR_TUT_CONTROL("reconnect.preview.reset");
        x += resetW + gap;
        if (look::tool("scripts", ui::Icon::Code, narrow ? "" : scripts, {x, y}, look::kDark, scriptsW))
            toggle_lower(u, kLowerScripts);
        tip(scripts);
        RSR_TUT_CONTROL("reconnect.show_scripts");
    }
    RSR_TUT_TARGET_WINDOW("reconnect.preview.controls");
    ImGui::EndChild();
}
/* Script names with Copy at the right, on as many rows as they need. */
void scripts_panel(Ui &u)
{
    const auto *files = gen_files(u);
    const int n = files ? int(files->Size()) : 0;
    u.file = std::clamp(u.file, 0, std::max(0, n - 1));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 36 * sc(), gap = 6 * sc(),
                copyW = look::icon_text_width(ui::Icon::Copy, "Copy", false), closeW = 36 * sc(),
                room = std::max(1.f, w - copyW - closeW - 3 * gap);
    float x = 0, y = 0;
    for (int i = 0; i < n; ++i)
    {
        const auto &f = (*files)[unsigned(i)];
        const auto label = text_of(member(f, "label"));
        const float width = look::icon_text_width(ui::Icon::None, label, true);
        if (x > 0 && x + width > room)
        {
            x = 0;
            y += h + gap;
        }
        ImGui::PushID(i);
        if (look::tool("file", ui::Icon::None, label, {o.x + x, o.y + y}, i == u.file ? look::kOn : look::kFlat, width))
            u.file = i;
        tip(text_of(member(f, "path")).c_str());
        RSR_TUT_CONTROL_N("reconnect.script.", label);
        ImGui::PopID();
        x += width + gap;
    }
    if (!n)
        look::text(look::type(Face::Body, 19), o, h, look::kSideDim,
                   u.genJob.valid() ? "Writing the scripts"
                                    : "No scripts yet. They appear when the red problems are fixed.");
    ImGui::BeginDisabled(!n);
    if (look::tool("copy", ui::Icon::Copy, "Copy", {o.x + w - closeW - gap - copyW, o.y}, look::kDark, copyW))
        ImGui::SetClipboardText(text_of(member((*files)[unsigned(u.file)], "text")).c_str());
    ImGui::EndDisabled();
    RSR_TUT_TARGET("reconnect.copy_script");
    if (look::tool("close", ui::Icon::Close, "", {o.x + w - closeW, o.y}, look::kFlat))
        u.lower = kLowerNone;
    look::advance(o, {w, y + h});
    ImGui::BeginChild("##code", {0, 0});
    if (n)
        code_view(text_of(member((*files)[unsigned(u.file)], "text")));
    ImGui::EndChild();
}
std::string issue_text(Ui &u, const Issue &issue)
{
    auto *it = item(u, issue.item);
    return (it ? gs(*it, "name") + ": " : std::string()) + issue.message;
}
/* Every problem, then what happened, newest first. */
void log_panel(Ui &u, const std::vector<Issue> &all)
{
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    look::text(look::type(Face::Saira, 20), o, 36 * sc(), look::kWhite, "Event log");
    if (look::tool("close", ui::Icon::Close, "", {o.x + w - 36 * sc(), o.y}, look::kFlat))
        u.lower = kLowerNone;
    look::advance(o, {w, 36 * sc()});
    ImGui::BeginChild("##log", {0, 0});
    for (int i = 0; i < int(all.size()); ++i)
    {
        ImGui::PushID(i);
        ImGui::PushStyleColor(ImGuiCol_Text, issue_color(all[i]));
        ImGui::TextWrapped("%s", issue_text(u, all[i]).c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked())
            show_issue(u, all[i]);
        ImGui::PopID();
    }
    if (!all.empty())
        ImGui::Separator();
    ui::push_font_mono();
    ImGui::PushStyleColor(ImGuiCol_Text, look::kSideDim);
    for (auto &l : u.log)
    {
        ui::log_entry_separator(&l == &u.log.front());
        ImGui::TextWrapped("%s", l.c_str());
    }
    ImGui::PopStyleColor();
    ui::pop_font();
    ImGui::EndChild();
}
void lower_panel(Ui &u, ImVec2 size, const std::vector<Issue> &all)
{
    const ImVec2 a = ImGui::GetCursorScreenPos();
    look::fill(a, {a.x + size.x, a.y + size.y}, look::kTrack);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14 * sc(), 8 * sc()});
    ImGui::BeginChild("##lower", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    {
        const look::Panel colors(false);
        if (u.lower == kLowerScripts)
        {
            scripts_panel(u);
            RSR_TUT_TARGET_WINDOW("reconnect.scripts");
        }
        else
        {
            log_panel(u, all);
            RSR_TUT_TARGET_WINDOW("reconnect.log");
        }
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- settings
/* Kind of an action: the item left behind is `area`. */
void action_types(Ui &u, V &a, const char *popup)
{
    if (!ImGui::BeginPopup(popup))
        return;
    const auto type = gs(a, "type");
    for (auto &x : kActions)
        if (ImGui::MenuItem(x.label, nullptr, type == x.type))
            ps(u, a, "type", x.type);
    ImGui::EndPopup();
}
std::string action_name(const V &a)
{
    const auto type = gs(a, "type");
    const char *label = action_label(type);
    return label ? label : type;
}
/* An action on a bone sheet. False when it was removed. */
bool action_card(Ui &u, V &list, unsigned n, const char *key, const Issue *issue)
{
    V &a = list[n];
    const bool newest = n + 1 == list.Size();
    const float w = ImGui::GetContentRegionAvail().x, h = 60 * sc();
    const ImVec2 p = ImGui::GetCursorScreenPos(), end{p.x + w, p.y + h};
    bool keep = true;
    ImGui::PushID(int(n));
    look::bone(look::plate_shape(p, end, 12 * sc()), p, end);
    if (issue)
        look::fill(p, {p.x + 5 * sc(), end.y}, issue_color(*issue));
    look::text(look::type(Face::Stencil, 24), {p.x + 15 * sc(), p.y}, h, look::kInk, std::to_string(n + 1));
    const float left = p.x + 42 * sc(), cross = end.x - 38 * sc();
    const auto semi = look::type(Face::Semi, 18);
    const auto name = action_name(a);
    if (look::area("kind", {left, p.y + 4 * sc()}, {cross - 4 * sc(), p.y + 29 * sc()}))
        ImGui::OpenPopup("##kinds");
    if (newest)
        tut_action_type(u, a, key);
    if (ImGui::IsItemHovered())
        look::fill(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), look::rgb(0x58c4dc, 60), 3 * sc());
    look::text_within(semi, {left + 4 * sc(), p.y + 4 * sc()}, 25 * sc(), cross - 26 * sc(), look::kInk, name);
    ui::draw_icon(look::dl(), ui::Icon::ChevronDown,
                  {std::min(left + 16 * sc() + look::width(semi, name), cross - 14 * sc()), p.y + 17 * sc()}, 14 * sc(),
                  look::kInkDim);
    action_types(u, a, "##kinds");
    {
        const Ink ink(Face::Body, 16);
        ImGui::SetCursorScreenPos({left, p.y + 30 * sc()});
        text_field(u, a, "value", "##value", cross - 4 * sc() - left, action_hint(gs(a, "type")));
        ui::item_tooltip(action_hint(gs(a, "type")));
        if (newest)
            tut_action_value(u, a, key);
    }
    if (look::area("remove", {cross, p.y + 14 * sc()}, {cross + 32 * sc(), p.y + 46 * sc()}))
        keep = false;
    if (ImGui::IsItemHovered())
        look::fill({cross, p.y + 14 * sc()}, {cross + 32 * sc(), p.y + 46 * sc()}, look::rgb(0x1d1e20, 40), 4 * sc());
    tip("Remove this action");
    ui::draw_icon(look::dl(), ui::Icon::Close, {cross + 16 * sc(), p.y + 30 * sc()}, 18 * sc(), look::kInk);
    look::advance(p, {w, h});
    if (keep)
        issue_line(issue);
    ImGui::PopID();
    return keep;
}
void hold_seconds_row(Ui &u, V &hold, const std::vector<Issue> &all)
{
    amount_row(u, hold, "duration", "Hold for", 5, "%g s");
    RC_TUT_NUM("reconnect.hold.seconds", u, hold, "duration");
    issue_line(issue_at(u, all, "hold.duration"));
}
void holding_rows(Ui &u, V &hold, const std::vector<Issue> &all)
{
    row_label("Text", label_width());
    text_field(u, hold, "busy", "##busy", -FLT_MIN, kSampleText);
    RC_TUT_TEXT("reconnect.hold.busy", u, hold, "busy");
    issue_line(issue_at(u, all, "hold.busy"));
    painted_check(u, hold, "lockMovement", "Lock movement");
    RC_TUT_CHECK("reconnect.hold.lock_movement", u, hold, "lockMovement");
    painted_check(u, hold, "holster", "Holster weapon");
    RSR_TUT_TARGET("reconnect.hold.holster");
    painted_check(u, hold, "exclusive", "1 player only");
    RSR_TUT_TARGET("reconnect.hold.exclusive");
    if (!disclosure("More", &u.more[kMoreHold]))
        return;
    row_label("Tap window", label_width());
    tap_window_field(u, hold, "##tapwindow");
    issue_line(issue_at(u, all, "hold.tapWindow"));
    row_label("Loop sound", label_width());
    text_field(u, hold, "loopSound", "##loop", -FLT_MIN, action_hint("sound"));
    RSR_TUT_TARGET("reconnect.hold.loop_sound");
    issue_line(issue_at(u, all, "hold.loopSound"));
    row_label("Finish sound", label_width());
    text_field(u, hold, "doneSound", "##done", -FLT_MIN, action_hint("sound"));
    RSR_TUT_TARGET("reconnect.hold.finish_sound");
    issue_line(issue_at(u, all, "hold.doneSound"));
}
void prompt_text(Ui &u, V &slot, const Slot &s, const std::vector<Issue> &all)
{
    text_field(u, slot, "text", "##text", -FLT_MIN, kSampleText);
    tut_slot_prompt(u, slot, s.key);
    issue_line(issue_at(u, all, std::string(s.key) + ".text"));
}
void slot_editor(Ui &u, V &it, const Slot &s, const std::vector<Issue> &all)
{
    V &slot = obj(u, it, s.key);
    const std::string_view key = s.key;
    ImGui::PushID(s.key);
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 44 * sc();
    const auto saira = look::type(Face::Saira, 20);
    look::text(saira, top, h, look::kWhite, s.label);
    float x = top.x + look::width(saira, s.label) + 10 * sc();
    x += cap(x, top.y + h * .5f, binding_key(s.binding, u.pad), 18) + 12 * sc();
    ImGui::SetCursorScreenPos({x, top.y + (h - ImGui::GetFrameHeight()) * .5f});
    check_field(u, slot, "on", "##on");
    tut_slot_on(u, slot, s.key);
    look::advance(top, {w, h});
    if (gb(slot, "on"))
    {
        /* A problem inside a closed group opens it. */
        if (key == "hold")
        {
            const auto wrong = [&](const char *field) {
                return issue_at(u, all, std::string("hold.") + field) != nullptr;
            };
            const bool deep = wrong("tapWindow") || wrong("loopSound") || wrong("doneSound");
            u.more[kMoreHold] |= deep;
            u.more[kMoreHolding] |= deep || wrong("busy");
        }
        prompt_text(u, slot, s, all);
        if (key == "hold")
            hold_seconds_row(u, slot, all);
        auto &list = arr(u, slot, "actions");
        for (unsigned n = 0; n < list.Size(); ++n)
            if (list[n].IsObject() &&
                !action_card(u, list, n, s.key, issue_at(u, all, std::string(s.key) + ".actions[" + std::to_string(n) + "]")))
            {
                list.Erase(list.Begin() + n);
                touched(u);
                break;
            }
        if (look::tool("add", ui::Icon::Plus, "Add action", ImGui::GetCursorScreenPos(), look::kDark, w))
            new_action(u, list);
        tut_add_action(u, s.key);
        if (key == "hold" && disclosure("While holding", &u.more[kMoreHolding]))
            holding_rows(u, slot, all);
    }
    const ImVec2 end{top.x + w, ImGui::GetCursorScreenPos().y};
    if (key == "tap")
        RSR_TUT_TARGET_RECT("reconnect.press.card", top, end);
    else if (key == "hold")
        RSR_TUT_TARGET_RECT("reconnect.hold.card", top, end);
    else
        RSR_TUT_TARGET_RECT("reconnect.alt.card", top, end);
    ImGui::PopID();
}
void who_rows(Ui &u, V &it, const std::vector<Issue> &all, bool every)
{
    row_label("Who", label_width());
    ImGui::SetNextItemWidth(-FLT_MIN);
    const auto group = gs(it, "group");
    const char *label = group_label(group.empty() ? kGroups[0] : group.c_str());
    if (ImGui::BeginCombo("##group", label ? label : group.c_str()))
    {
        for (auto *x : kGroups)
            if (ImGui::Selectable(group_label(x), group == x))
                ps(u, it, "group", x);
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("reconnect.who");
    issue_line(issue_at(u, all, "group"));
    amount_row(u, it, "dist", "Use range", float(u.rules.maxDistance), "%g");
    RC_TUT_NUM("reconnect.distance", u, it, "dist");
    if (gn(it, "dist") <= 0)
        ImGui::TextDisabled("0 keeps the game's own range, %g units", u.rules.defaultReach);
    issue_line(issue_at(u, all, "dist"));
    if (every)
    {
        row_label("View angle", label_width());
        num_field(u, it, "fov", "##fov");
        RC_TUT_NUM("reconnect.view_angle", u, it, "fov");
        issue_line(issue_at(u, all, "fov"));
        row_label("Priority", label_width());
        const int p = std::clamp(int(gn(it, "prio")), 0, int(std::size(kPriorities)) - 1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##prio", kPriorities[p]))
        {
            for (int i = 0; i < int(std::size(kPriorities)); ++i)
                if (ImGui::Selectable(kPriorities[i], i == p))
                    pn(u, it, "prio", i);
            ImGui::EndCombo();
        }
        RSR_TUT_TARGET("reconnect.priority");
    }
    amount_row(u, it, "cooldown", "Cooldown", 10, "%g s");
    RC_TUT_NUM("reconnect.cooldown", u, it, "cooldown");
    issue_line(issue_at(u, all, "cooldown"));
    if (every)
    {
        painted_check(u, it, "single", "Single use");
        RC_TUT_CHECK("reconnect.single_use", u, it, "single");
    }
}
void place_rows(Ui &u, State &s, V &it, const std::vector<Issue> &all)
{
    const float lw = label_width();
    row_label("Name", lw);
    text_field(u, it, "name", "##name");
    RC_TUT_TEXT("reconnect.name", u, it, "name");
    issue_line(issue_at(u, all, "name"));
    const bool spawn = gs(it, "place") == "spawn";
    row_label("Source", lw);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##place", spawn ? "Spawn model" : "Map entity"))
    {
        if (ImGui::Selectable("Spawn model", spawn))
            ps(u, it, "place", "spawn");
        if (ImGui::Selectable("Map entity", !spawn))
            ps(u, it, "place", "map");
        ImGui::EndCombo();
    }
    if (int source = spawn ? 0 : 1; RSR_TUT_INT("reconnect.source", &source) && u.practice)
        ps(u, it, "place", source ? "map" : "spawn");
    if (spawn)
    {
        row_label("Model", lw);
        text_field(u, it, "model", "##model");
        RC_TUT_TEXT("reconnect.model", u, it, "model");
        issue_line(issue_at(u, all, "model"));
        row_label("Position", lw);
        vec_field(u, it, "pos", "##pos");
        RSR_TUT_TARGET("reconnect.position");
        issue_line(issue_at(u, all, "pos"));
        row_label("Rotation", lw);
        vec_field(u, it, "ang", "##ang");
        RSR_TUT_TARGET("reconnect.angles");
        issue_line(issue_at(u, all, "ang"));
    }
    else
    {
        row_label("Script name", lw);
        text_field(u, it, "target", "##target");
        RC_TUT_TEXT("reconnect.script_name", u, it, "target");
        issue_line(issue_at(u, all, "target"));
    }
    if (look::tool("pick", ui::Icon::None, "Pick in ReBuild", ImGui::GetCursorScreenPos(), look::kDark,
                   ImGui::GetContentRegionAvail().x))
        pick_in_rebuild(u, s);
    RSR_TUT_TARGET("reconnect.pick_in_rebuild");
    /* A problem inside a closed group opens it. */
    const Issue *id = issue_at(u, all, "id"), *classname = issue_at(u, all, "classname");
    u.more[kMorePlacement] |= id || classname;
    if (disclosure("More", &u.more[kMorePlacement]))
    {
        row_label("Script id", lw);
        text_field(u, it, "id", "##id");
        RSR_TUT_TARGET("reconnect.script_id");
        issue_line(id);
        if (!spawn || classname)
        {
            row_label("Class", lw);
            text_field(u, it, "classname", "##classname", -FLT_MIN, kDefaultClass);
            RSR_TUT_TARGET("reconnect.class");
            issue_line(classname);
        }
    }
    if (look::tool("delete", ui::Icon::Trash, "Delete prompt", ImGui::GetCursorScreenPos(), look::kFlat))
        delete_item(u);
    RSR_TUT_TARGET("reconnect.delete_item");
}
constexpr const char *kPanes[] = {"Action", "Who can use it", "Placement"};
float panes_width()
{
    float w = 4 * sc();
    for (auto *label : kPanes)
        w += look::icon_text_width(ui::Icon::None, label, true);
    return w;
}
void stage_panel(Ui &u, State &s, const std::vector<Issue> &all)
{
    auto *it = item(u);
    look::heading(gs(*it, "name"), 36);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, spare = std::max(0.f, w - panes_width()) / float(std::size(kPanes));
    look::fill(p, {p.x + w, p.y + 36 * sc()}, look::kTrack, 6 * sc());
    float x = p.x + 2 * sc();
    for (int i = 0; i < int(std::size(kPanes)); ++i)
    {
        const float tabW = look::icon_text_width(ui::Icon::None, kPanes[i], true) + spare;
        if (look::tool(kPanes[i], ui::Icon::None, kPanes[i], {x, p.y + 2 * sc()}, u.pane == i ? look::kOn : look::kFlat, tabW,
                       32))
            u.pane = i;
        if (i == 0)
            RSR_TUT_CONTROL("reconnect.tab.prompts");
        else if (i == 1)
            RSR_TUT_CONTROL("reconnect.tab.who");
        else
            RSR_TUT_CONTROL("reconnect.tab.placement");
        x += tabW;
    }
    look::advance(p, {w, 40 * sc()});
    ImGui::BeginChild("##pane");
    if (u.pane == 0)
        for (auto &slot : kSlots)
            slot_editor(u, *it, slot, all);
    else if (u.pane == 1)
        who_rows(u, *it, all, true);
    else
        place_rows(u, s, *it, all);
    ImGui::EndChild();
}

/* Deploy zipline takes "start; end; seconds": each part has a field of its own in Flow. */
std::vector<std::string> value_parts(const std::string &value)
{
    std::vector<std::string> out(1);
    for (const char c : value)
        if (c == ';')
            out.emplace_back();
        else if (c != ' ' || !out.back().empty())
            out.back() += c;
    return out;
}
void set_value_part(Ui &u, V &a, size_t part, const std::string &text)
{
    auto parts = value_parts(gs(a, "value"));
    parts.resize(std::max(parts.size(), part + 1));
    parts[part] = text;
    while (parts.size() > 1 && parts.back().empty())
        parts.pop_back();
    std::string value;
    for (size_t i = 0; i < parts.size(); ++i)
        value += (i ? "; " : "") + parts[i];
    ps(u, a, "value", value);
}
void zipline_rows(Ui &u, State &s, V &a)
{
    constexpr const char *labels[] = {"From", "To"};
    const auto parts = value_parts(gs(a, "value"));
    const auto part = [&](size_t i) { return i < parts.size() ? parts[i] : std::string(); };
    for (size_t i = 0; i < std::size(labels); ++i)
    {
        ImGui::PushID(labels[i]);
        look::heading(labels[i], 36);
        std::string text = part(i);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##point", "x, y, z", &text))
            set_value_part(u, a, i, text);
        if (look::tool("pick", ui::Icon::None, "Pick in ReBuild", ImGui::GetCursorScreenPos(), look::kDark,
                       ImGui::GetContentRegionAvail().x))
        {
            if (const auto *e = rebuild_selection())
            {
                const auto o = e->origin();
                char b[128];
                std::snprintf(b, sizeof b, "%g, %g, %g", double(o.x), double(o.y), double(o.z));
                set_value_part(u, a, i, b);
            }
            else
            {
                switch_module(s, ui::Module::ReBuild);
                u.notice = "Select an entity in ReBuild, then use Pick in ReBuild again";
            }
        }
        ImGui::PopID();
    }
    row_label("Build time", label_width());
    std::string seconds = part(2);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##seconds", "seconds, empty for at once", &seconds))
        set_value_part(u, a, 2, seconds);
}
/* The step chosen in Flow, clamped to what the prompt still has. */
V *chosen_action(Ui &u, V &it)
{
    u.stepSlot = std::clamp(u.stepSlot, 0, int(std::size(kSlots)) - 1);
    auto &list = arr(u, obj(u, it, kSlots[u.stepSlot].key), "actions");
    u.stepAction = std::clamp(u.stepAction, -1, int(list.Size()) - 1);
    return u.stepAction >= 0 && list[unsigned(u.stepAction)].IsObject() ? &list[unsigned(u.stepAction)] : nullptr;
}
void step_panel(Ui &u, State &s, const std::vector<Issue> &all)
{
    auto *it = item(u);
    V *action = chosen_action(u, *it);
    const Slot &slotInfo = kSlots[u.stepSlot];
    V &slot = obj(u, *it, slotInfo.key);
    const bool hold = std::string_view(slotInfo.key) == "hold";
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 bandEnd{p.x + w, p.y + 36 * sc()}, end{p.x + w, p.y + 90 * sc()};
    look::bone(look::plate_shape(p, bandEnd, 14 * sc()), p, bandEnd);
    look::fill({p.x, bandEnd.y}, end, look::kCyan);
    const auto semi = look::type(Face::Semi, 16);
    const auto keys = std::string(slotInfo.label) + " " + binding_key(slotInfo.binding, u.pad);
    look::text(semi, {p.x + 14 * sc(), p.y}, 36 * sc(), look::kInk, "Selected step");
    look::text(semi, {end.x - 20 * sc() - look::width(semi, keys), p.y}, 36 * sc(), look::kInk, keys);
    look::text_within(look::type(Face::Saira, 22), {p.x + 14 * sc(), bandEnd.y}, 54 * sc(), end.x - 14 * sc(),
                      look::kCyanInk, action ? action_name(*action) : std::string(slotInfo.label));
    look::advance(p, {w, 96 * sc()});
    ImGui::PushID(slotInfo.key);
    ImGui::BeginChild("##step", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - 44 * sc())});
    if (action)
    {
        row_label("Action", label_width());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##kind", action_name(*action).c_str()))
        {
            const auto type = gs(*action, "type");
            for (auto &x : kActions)
                if (ImGui::Selectable(x.label, type == x.type))
                    ps(u, *action, "type", x.type);
            ImGui::EndCombo();
        }
        const bool newest = u.stepAction + 1 == int(slot["actions"].Size());
        if (newest)
            tut_action_type(u, *action, slotInfo.key);
        if (gs(*action, "type") == "zip")
            zipline_rows(u, s, *action);
        else
        {
            row_label("Value", label_width());
            text_field(u, *action, "value", "##value", -FLT_MIN, action_hint(gs(*action, "type")));
            ui::item_tooltip(action_hint(gs(*action, "type")));
            if (newest)
                tut_action_value(u, *action, slotInfo.key);
        }
        issue_line(issue_at(u, all, std::string(slotInfo.key) + ".actions[" + std::to_string(u.stepAction) + "]"));
    }
    else
    {
        row_label("Prompt", label_width());
        prompt_text(u, slot, slotInfo, all);
        if (hold)
            hold_seconds_row(u, slot, all);
    }
    if (hold)
    {
        look::heading("While holding", 36);
        holding_rows(u, slot, all);
    }
    look::heading("Who can use it", 36);
    who_rows(u, *it, all, false);
    ImGui::EndChild();
    ImGui::PopID();
    const ImVec2 foot = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!action);
    if (look::tool("Remove step", ui::Icon::None, "Remove step", foot, look::kDark))
    {
        auto &list = slot["actions"];
        list.Erase(list.Begin() + u.stepAction);
        --u.stepAction;
        touched(u);
    }
    if (!action)
        ui::item_tooltip("Choose an action in the lanes first.");
    ImGui::EndDisabled();
    const float scriptsW = look::icon_text_width(ui::Icon::Code, "Show scripts", false);
    if (look::tool("Show scripts", ui::Icon::Code, u.lower == kLowerScripts ? "Hide scripts" : "Show scripts",
                   {foot.x + w - scriptsW, foot.y}, look::kDark, scriptsW))
        toggle_lower(u, kLowerScripts);
}
void settings_panel(Ui &u, State &s, ImVec2 size, const std::vector<Issue> &all)
{
    look::ground(size, false);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * sc(), 12 * sc()});
    ImGui::BeginChild("##settings", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    {
        const look::Panel colors(false);
        if (!item(u))
            ImGui::TextWrapped("Choose New on the left to add a prompt.");
        else if (u.view == 0)
            stage_panel(u, s, all);
        else
            step_panel(u, s, all);
    }
    RSR_TUT_TARGET_WINDOW("reconnect.settings");
    ImGui::EndChild();
}

// ---------------------------------------------------------------- Flow lanes
constexpr float kLaneHeight = 96, kLaneGap = 16, kNodeWidth = 222, kWire = 26, kLaneHead = 186;
/* A step on a lane: bone, with a white outline when it is chosen. Everything drawn from `first` on fades with `alpha`. */
bool node(const char *id, ImVec2 p, const std::string &title, const std::string &value, bool chosen, const Issue *issue)
{
    const ImVec2 end = look::at(p, kNodeWidth, kLaneHeight);
    const bool hit = look::area(id, p, end);
    const auto shape = look::plate_shape(p, end, 14 * sc());
    look::bone(shape, p, end);
    if (ImGui::IsItemHovered())
        look::fill(shape, look::rgb(0x58c4dc, 50));
    if (issue)
        look::fill(p, {p.x + 5 * sc(), end.y}, issue_color(*issue));
    if (chosen)
        look::dl()->AddPolyline(shape.data(), int(shape.size()), look::kWhite, ImDrawFlags_Closed, 3 * sc());
    const float left = p.x + 14 * sc(), right = end.x - 12 * sc();
    look::text_within(look::type(Face::Semi, 18), {left, p.y + 10 * sc()}, 26 * sc(), right, look::kInk, title);
    const auto body = look::type(Face::Body, 17);
    look::name_lines(look::wrap(body, value, right - left), body, {left, p.y + 38 * sc()}, right, 2, look::kInkDim);
    return hit;
}
void dashed(ImVec2 a, ImVec2 b, ImU32 c)
{
    const float dash = 7 * sc(), step = 12 * sc(), t = 2 * sc();
    for (float x = a.x; x < b.x; x += step)
        for (const float y : {a.y, b.y - t})
            look::fill({x, y}, {std::min(x + dash, b.x), y + t}, c);
    for (float y = a.y; y < b.y; y += step)
        for (const float x : {a.x, b.x - t})
            look::fill({x, y}, {x + t, std::min(y + dash, b.y)}, c);
}
/* Draws 1 lane at the cursor and returns its width. */
float lane(Ui &u, V &it, int index, const std::vector<Issue> &all)
{
    const Slot &s = kSlots[index];
    V &slot = obj(u, it, s.key);
    auto &list = arr(u, slot, "actions");
    const bool on = gb(slot, "on"), here = u.stepSlot == index, hold = std::string_view(s.key) == "hold";
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float mid = o.y + kLaneHeight * .5f * sc();
    const auto choose = [&](int action) {
        u.stepSlot = index;
        u.stepAction = action;
    };
    ImGui::PushID(s.key);
    ImGui::SetCursorScreenPos({o.x, mid - ImGui::GetFrameHeight() * .5f});
    check_field(u, slot, "on", "##on");
    tut_slot_on(u, slot, s.key);
    const int first = look::dl()->VtxBuffer.Size;
    const float headX = ImGui::GetItemRectMax().x + 8 * sc();
    const ImVec2 headA{headX, mid - 24 * sc()}, headB{o.x + (kLaneHead - 6) * sc(), mid + 24 * sc()};
    if (look::area("head", headA, headB))
        choose(-1);
    tip("The prompt text and its settings");
    if (ImGui::IsItemHovered())
        look::fill(headA, headB, look::rgb(0xffffff, 28), 5 * sc());
    if (here && u.stepAction < 0)
        look::dl()->AddRect(headA, headB, look::kWhite, 5 * sc(), 0, 3 * sc());
    const float capW = cap(headX + 8 * sc(), mid, binding_key(s.binding, u.pad), 20);
    look::text(look::type(Face::Saira, 20), {headX + 16 * sc() + capW, mid - 20 * sc()}, 40 * sc(), look::kWhite, s.label);
    float x = o.x + kLaneHead * sc();
    const auto wire = [&] {
        look::fill({x, mid - 1.5f * sc()}, {x + kWire * sc(), mid + 1.5f * sc()}, look::kCyan);
        x += kWire * sc();
    };
    if (hold)
    {
        wire();
        char title[64];
        std::snprintf(title, sizeof title, "Hold for %g s", gn(slot, "duration"));
        const auto text = gs(slot, "busy");
        if (node("hold", {x, o.y}, title, text.empty() ? text : "\"" + text + "\"", here && u.stepAction < 0,
                 issue_at(u, all, "hold.duration")))
            choose(-1);
        x += kNodeWidth * sc();
    }
    for (int n = 0; n < int(list.Size()); ++n)
    {
        const V &a = list[unsigned(n)];
        if (!a.IsObject())
            continue;
        wire();
        ImGui::PushID(n);
        const auto value = gs(a, "value");
        if (node("step", {x, o.y}, action_name(a), value.empty() ? action_hint(gs(a, "type")) : value,
                 here && u.stepAction == n,
                 issue_at(u, all, std::string(s.key) + ".actions[" + std::to_string(n) + "]")))
            choose(n);
        ImGui::PopID();
        x += kNodeWidth * sc();
    }
    wire();
    const ImVec2 addA{x, o.y}, addB = look::at(addA, 128, kLaneHeight);
    if (look::area("add", addA, addB))
    {
        new_action(u, list);
        choose(int(list.Size()) - 1);
    }
    tut_add_action(u, s.key);
    if (ImGui::IsItemHovered())
        look::fill(addA, addB, look::rgb(0xffffff, 28));
    dashed(addA, addB, look::rgb(0xe6e1d3));
    const auto body = look::type(Face::Semi, 18);
    look::text(body, {addA.x + (128 * sc() - look::width(body, "Add")) * .5f, addA.y}, kLaneHeight * sc(), look::kWhite, "Add");
    if (!on)
        for (int v = first; v < look::dl()->VtxBuffer.Size; ++v)
            look::dl()->VtxBuffer[v].col = ui::with_alpha(look::dl()->VtxBuffer[v].col, .45f);
    ImGui::PopID();
    look::advance(o, {addB.x - o.x, kLaneHeight * sc()});
    return addB.x - o.x;
}
float lanes_height()
{
    return (float(std::size(kSlots)) * (kLaneHeight + kLaneGap) + 2 * kLaneGap) * sc();
}
void lanes(Ui &u, ImVec2 size, const std::vector<Issue> &all)
{
    const ImVec2 a = ImGui::GetCursorScreenPos();
    look::steel(a, {a.x + size.x, a.y + size.y});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20 * sc(), kLaneGap * sc()});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), kLaneGap * sc()});
    ImGui::BeginChild("##lanes", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    {
        const look::Panel colors(true);
        if (auto *it = item(u))
        {
            chosen_action(u, *it);
            for (int i = 0; i < int(std::size(kSlots)); ++i)
                lane(u, *it, i, all);
        }
    }
    RSR_TUT_TARGET_WINDOW("reconnect.lanes");
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

// ---------------------------------------------------------------- status line
/* What matters most right now, in 1 line. Clicking a problem goes to its prompt. */
void status_line(Ui &u, float height, const std::vector<Issue> &all)
{
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, right = a.x + w - 12 * sc();
    look::fill(a, {a.x + w, a.y + height}, look::kTrack);
    const auto fine = look::type(Face::Body, 16);
    ImU32 dot = look::kGreen;
    std::string text;
    const Issue *issue = nullptr;
    const auto errors = std::ranges::count_if(all, &Issue::error);
    if (!u.notice.empty())
    {
        dot = look::kGold;
        text = u.notice;
    }
    else if (!u.cmdName.empty() || u.newJob.valid())
    {
        dot = look::kCyan;
        text = u.cmdName.empty() ? "Making new prompts" : u.cmdName + ": working on it";
    }
    else if (!u.open)
        text = "Ready";
    else if (!u.genError.empty())
    {
        dot = look::kRed;
        text = u.genError;
    }
    else if (!all.empty())
    {
        issue = &all.front();
        dot = issue_color(*issue);
        const auto more = errors ? errors : std::ssize(all);
        text = issue_text(u, *issue);
        if (more > 1)
            text = std::to_string(more) + (errors ? " problems. " : " warnings. ") + text;
    }
    else if (!u.hasGen || u.genRev != u.rev)
    {
        dot = look::kCyan;
        text = "Checking";
    }
    else if (!u.done.empty() && u.doneRev == u.rev)
        text = u.done;
    else if (!count(u))
        text = "Ready. Choose New to add a prompt.";
    else if (u.pad)
        text = "Ready. Each player's controller settings decide between press and hold.";
    else
        text = std::string("Ready. Try it: press or hold ") + binding_key("use", false) + " in the picture";
    const char *more = u.lower == kLowerLog ? "Hide log" : "More";
    const float moreW = look::width(fine, more) + 20 * sc(), dismissW = u.notice.empty() ? 0.f : 28 * sc(),
                textRight = right - (u.open ? moreW : 0.f) - dismissW - 8 * sc();
    look::dl()->AddCircleFilled({a.x + 18 * sc(), a.y + height * .5f}, 5 * sc(), dot);
    if (look::area("status", {a.x + 30 * sc(), a.y}, {textRight, a.y + height}) && issue)
        show_issue(u, *issue);
    tip(text.c_str());
    look::text_within(fine, {a.x + 32 * sc(), a.y}, height, textRight, look::kSideText, text);
    RSR_TUT_TARGET_RECT("reconnect.checks", a, ImVec2(textRight, a.y + height));
    if (dismissW > 0)
    {
        if (look::area("dismiss", {textRight + 4 * sc(), a.y}, {textRight + dismissW, a.y + height}))
            u.notice.clear();
        ui::draw_icon(look::dl(), ui::Icon::Close, {textRight + 16 * sc(), a.y + height * .5f}, 16 * sc(),
                      ImGui::IsItemHovered() ? look::kWhite : look::kSideDim);
    }
    if (u.open)
    {
        const ImVec2 p{right - moreW, a.y};
        if (look::area("more", p, {right, a.y + height}))
            toggle_lower(u, kLowerLog);
        RSR_TUT_CONTROL("reconnect.show_log");
        look::text(fine, {p.x + 10 * sc(), p.y}, height, ImGui::IsItemHovered() ? look::kWhite : look::kCyan, more);
    }
    look::advance(a, {w, height});
}

// ---------------------------------------------------------------- page
/* The use keys and the use buttons of a controller drive the preview while this page has focus and no text field is
   active. Releases always count, so a key let go after focus moved does not stay held. */
void keys(Ui &u)
{
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused && u.open && rsr::keys::pressed("prompts.save"))
        save(u, false);
    struct Use
    {
        const char *id;
        ImGuiKey pad;
        bool held = false;
    };
    static Use uses[] = {{"prompts.use", ImGuiKey_GamepadFaceLeft}, {"prompts.use_alt", ImGuiKey_GamepadFaceUp}};
    for (int i = 0; i < int(std::size(uses)); ++i)
    {
        auto &use = uses[i];
        if (focused && rsr::keys::pressed(use.id))
        {
            use.held = true;
            key_down(u, i + 1);
        }
        else if (use.held && !rsr::keys::held(use.id))
        {
            use.held = false;
            if (u.key == i + 1)
                key_up(u);
        }
        if (focused && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(use.pad, false))
            key_down(u, i + 1);
        if (ImGui::IsKeyReleased(use.pad) && u.key == i + 1)
            key_up(u);
    }
}
void workspace(Ui &u, State &s, ImVec2 avail, const std::vector<Issue> &all)
{
    const ImVec2 o = ImGui::GetCursorPos();
    const float railLeast = std::max(ui::pane_list_least(),
                                     2 * look::icon_text_width(ui::Icon::None, "From a map", false) + 36 * sc()),
                sideLeast = std::max(ui::pane_form_least(), panes_width() + 32 * sc());
    const auto columns = ui::pane_sides(ImGui::GetCursorScreenPos(), avail,
                                        {"prompts.list", std::max(railLeast, avail.x * 328 / 1920), railLeast},
                                        {"prompts.settings", std::max(sideLeast, avail.x * 456 / 1920), sideLeast},
                                        480 * sc());
    const bool flow = u.view == 1;
    rail(u, s, {columns.first, avail.y}, all);
    ImGui::SetCursorPos({o.x + columns.first, o.y});
    ImGui::BeginChild("##middle", {columns.rest, avail.y}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    const float w = columns.rest, rows = 3 * ui::met().row_h, bar = ui::met().space_xs, benchH = 84 * sc(),
                pictureLeast = 160 * sc();
    float room = avail.y - pictureLeast, lowerH = 0, below = benchH;
    if (!flow)
        room -= benchH;
    if (u.lower)
    {
        const float most = std::max(rows, room - bar - (flow ? rows + bar : 0.f));
        lowerH = ui::pane_extent("prompts.lower", avail.y * .38f, rows, most);
        room -= lowerH + bar;
    }
    if (flow)
        below = ui::pane_extent("prompts.lanes", lanes_height(), rows, std::max(rows, room - bar));
    picture(u, {w, std::max(1.f, avail.y - below - (flow ? bar : 0.f) - (u.lower ? lowerH + bar : 0.f))});
    if (flow)
    {
        ui::pane_bar("prompts.lanes", ui::PaneSide::Bottom, w, bar);
        lanes(u, {w, below}, all);
    }
    else
        bench(u, {w, below});
    if (lowerH > 0)
    {
        ui::pane_bar("prompts.lower", ui::PaneSide::Bottom, w, bar);
        lower_panel(u, {w, lowerH}, all);
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::SetCursorPos({o.x + columns.first + columns.rest, o.y});
    settings_panel(u, s, {std::max(1.f, avail.x - columns.first - columns.rest), avail.y}, all);
}
void draw(State &s)
{
    auto &u = view();
    poll(u, s);
    tick(u);
    tutorial_frame(u);
    const auto &setting = s.values["rui/text-scale"];
    const float textScale = setting.empty() ? 1.18f : std::clamp(float(std::atof(setting.c_str())), .8f, 2.f);
    ImGui::PushFont(nullptr, ui::met().type_body * textScale);
    {
        const look::TextScale paintedScale(textScale / 1.18f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::BeginChild("prompts-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        keys(u);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        module_bar(u, s);
        const float statusH = 30 * sc();
        ImGui::BeginChild("##prompts-body", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - statusH)}, 0,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        const auto all = issues(u);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
        if (u.open)
            workspace(u, s, ImGui::GetContentRegionAvail(), all);
        else
        {
            static const char *const buttons[] = {"New prompts", "Open"};
            const int b = ui::empty_state("prompts-empty", ui::Icon::ReConnect, "Prompts",
                                          "Make objects that players can use: press, hold or a second key, on spawned "
                                          "models or map entities. Try them live, then save them as a mod.",
                                          buttons, 2);
            if (b == 0)
                new_doc(u, s);
            else if (b == 1)
                open_dialog(u);
        }
        ImGui::PopStyleVar();
        ImGui::EndChild();
        status_line(u, statusH, all);
        unsaved_dialog(u);
        ImGui::EndChild();
    }
    ImGui::PopFont();
}

// ---------------------------------------------------------------- opened from elsewhere
bool is_document(const J &doc)
{
    return doc.IsObject() && gs(doc, "format") == "rutinteract";
}
void open_document(State &s, fs::path file)
{
    auto &u = view();
    guarded(u, [&u, path = path_text(file, false)] { open_file(u, path); });
    switch_module(s, ui::Module::ReConnect);
}
} // namespace interact
