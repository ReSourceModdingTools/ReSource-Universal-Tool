/* ReDirect: the Add picker for characters, weapons and props.
   Everything listed comes from `sequence inspect` -> actor_catalog (universal_redirect_catalog.py): readable names,
   groups and the default/advanced split are derived there from the game's settings files, localisation, native
   inheritance and script spawn evidence. Internal names (classnames, settings names, paths) are never drawn; they
   only feed search. Include after set_text() in universal_redirect_ui.inl (needs add_actor, rows, set_text,
   touched, member, text_of, is_array); it is included inside namespace skit, so it opens no namespace. */
struct CatalogEntry
{
    std::string label, detail, group, classname, aisettings, model, reason, hay;
    bool advanced = false;
};
struct CatalogGroup
{
    std::string name;
    bool advanced = false;
    int count = 0;
};
struct Catalog
{
    std::vector<CatalogEntry> entries;
    std::vector<CatalogGroup> groups;
    std::string modelClass;
    bool needsGame = false, loaded = false;
    /* view state */
    char query[128]{};
    int group = -1; /* -1: everything */
    bool advanced = false;
    int cursor = 0;
};
inline Catalog &catalog()
{
    static Catalog c;
    return c;
}
inline std::string lower_text(std::string s)
{
    for (auto &ch : s)
        ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
/* Reads actor_catalog from the inspect result; call whenever u.inspect is replaced (load_registry). */
void catalog_load(Ui &u)
{
    auto &c = catalog();
    c.entries.clear();
    c.groups.clear();
    c.modelClass.clear();
    c.needsGame = false;
    c.loaded = true;
    c.group = -1;
    c.cursor = 0;
    const V *root = member(u.inspect, "actor_catalog");
    if (!root || !root->IsObject())
        return;
    c.modelClass = text_of(member(*root, "model_class"));
    if (auto *n = member(*root, "needs_game"); n && n->IsBool())
        c.needsGame = n->GetBool();
    if (auto *g = member(*root, "groups"); is_array(g))
        for (auto &x : g->GetArray())
        {
            CatalogGroup k{text_of(member(x, "name"))};
            if (auto *a = member(x, "advanced"); a && a->IsBool())
                k.advanced = a->GetBool();
            if (auto *n = member(x, "count"); n && n->IsInt())
                k.count = n->GetInt();
            c.groups.push_back(std::move(k));
        }
    if (auto *e = member(*root, "entries"); is_array(e))
        for (auto &x : e->GetArray())
        {
            CatalogEntry k{text_of(member(x, "label")),      text_of(member(x, "detail")),
                           text_of(member(x, "group")),      text_of(member(x, "classname")),
                           text_of(member(x, "aisettings")), text_of(member(x, "model")),
                           text_of(member(x, "reason"))};
            if (auto *a = member(x, "advanced"); a && a->IsBool())
                k.advanced = a->GetBool();
            k.hay = lower_text(k.label + ' ' + k.detail + ' ' + k.group + ' ' + text_of(member(x, "search")));
            c.entries.push_back(std::move(k));
        }
}
/* The class the catalog places for a bare model (weapons and props): the model-showing class game scripts create
   most. Replaces the hard-coded prop_class() choice. */
std::string catalog_model_class(Ui &u)
{
    if (!catalog().loaded)
        catalog_load(u);
    return catalog().modelClass;
}
/* "Soldier", then "Soldier 2", "Soldier 3" ... among the actors already in the sequence. */
std::string catalog_unique_label(Ui &u, const std::string &base)
{
    auto *a = rows(u, "actors");
    auto used = [&](const std::string &name) {
        if (a)
            for (auto &r : a->GetArray())
                if (text_of(member(r, "label")) == name)
                    return true;
        return false;
    };
    if (!used(base))
        return base;
    for (int n = 2;; ++n)
        if (auto name = base + ' ' + std::to_string(n); !used(name))
            return name;
}
/* Adds the picked entry as 1 undo step: the actor, its character settings, its model and its readable name. */
void add_catalog_actor(Ui &u, const CatalogEntry &e)
{
    const auto label = catalog_unique_label(u, e.label);
    add_actor(u, e.classname);
    auto *a = rows(u, "actors");
    if (!a || u.sel.kind != Kind::Actor || u.sel.a < 0 || unsigned(u.sel.a) >= a->Size())
        return;
    auto &row = (*a)[unsigned(u.sel.a)];
    if (!e.aisettings.empty())
        set_text(u, row, "aisettings", e.aisettings);
    if (!e.model.empty())
        set_text(u, row, "model", e.model);
    set_text(u, row, "label", label);
    touched(u);
}
namespace catalog_detail
{
bool matches(const CatalogEntry &e, const std::string &q)
{
    size_t at = 0;
    while (at < q.size())
    {
        while (at < q.size() && q[at] == ' ')
            ++at;
        const size_t end = std::min(q.find(' ', at), q.size());
        if (end > at && e.hay.find(q.substr(at, end - at)) == std::string::npos)
            return false;
        at = end;
    }
    return true;
}
/* 1 row: the readable name, the kind or type in dim small text on the right. */
bool row(const CatalogEntry &e, bool cursor)
{
    const float w = ImGui::GetContentRegionAvail().x;
    const bool picked = ImGui::Selectable(e.label.c_str(), cursor, ImGuiSelectableFlags_None, {w, 0});
    if (cursor && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        ImGui::SetScrollHereY(.5f);
    if (!e.detail.empty())
    {
        ui::push_font_small();
        const ImVec2 sz = ImGui::CalcTextSize(e.detail.c_str());
        const ImVec2 mx = ImGui::GetItemRectMax(), mn = ImGui::GetItemRectMin();
        const float x = mx.x - sz.x - ui::met().space_s;
        const float label_end = mn.x + ImGui::CalcTextSize(e.label.c_str()).x + ui::met().space_m;
        if (x > label_end)
            ImGui::GetWindowDrawList()->AddText({x, mn.y + (mx.y - mn.y - sz.y) * .5f}, ui::tone_color(Tone::Dim),
                                                e.detail.c_str());
        ui::pop_font();
    }
    tips::show(tips::catalog_text(e.detail, e.reason, e.model.empty() && e.aisettings.empty()));
    return picked;
}
} // namespace catalog_detail
/* The picker body: search, groups on the left, entries on the right. Draw inside a popup or a menu; returns the
   picked entry (nullptr while browsing). The caller closes its popup when an entry comes back. */
const CatalogEntry *actor_picker(Ui &u)
{
    using namespace catalog_detail;
    auto &c = catalog();
    if (!c.loaded)
        catalog_load(u);
    const auto &m = ui::met();
    const float em = ImGui::GetFontSize();
    const float width = em * 34, height = em * 22;

    if (c.needsGame)
        ui::hint_box("Set the game folder in Settings to list characters and weapons.", Tone::Warn, ui::Icon::Warning);
    if (ImGui::IsWindowAppearing())
    {
        c.query[0] = 0;
        c.cursor = 0;
        ImGui::SetKeyboardFocusHere();
    }
    if (ui::search_field("##actor-find", c.query, int(sizeof(c.query)), "Search people, creatures, weapons, props",
                         nullptr, width))
        c.cursor = 0;
    tips::show(tips::Id::CatalogSearch);
    const std::string q = lower_text(c.query);
    const bool searching = q.find_first_not_of(' ') != std::string::npos;

    /* The visible list in display order, so arrows and Enter act on what is drawn. */
    std::vector<const CatalogEntry *> list;
    int hiddenMatches = 0;
    for (const auto &e : c.entries)
    {
        if (searching)
        {
            if (!matches(e, q))
                continue;
            if (e.advanced && !c.advanced)
            {
                ++hiddenMatches;
                continue;
            }
        }
        else if (c.group >= 0)
        {
            const auto &g = c.groups[unsigned(c.group)];
            if (e.group != g.name || e.advanced != g.advanced)
                continue;
        }
        else if (e.advanced && !c.advanced)
            continue;
        list.push_back(&e);
    }
    /* Keep groups in the catalog's order (characters, weapons, props, then advanced). */
    auto rank = [&](const CatalogEntry *e) {
        for (size_t i = 0; i < c.groups.size(); ++i)
            if (c.groups[i].name == e->group && c.groups[i].advanced == e->advanced)
                return int(i);
        return int(c.groups.size());
    };
    std::stable_sort(list.begin(), list.end(), [&](auto *a, auto *b) { return rank(a) < rank(b); });

    const int n = int(list.size());
    if (n)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
            c.cursor = std::min(c.cursor + 1, n - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
            c.cursor = std::max(c.cursor - 1, 0);
        c.cursor = std::clamp(c.cursor, 0, n - 1);
    }
    const CatalogEntry *picked = nullptr;
    if (n && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
        picked = list[unsigned(c.cursor)];

    /* Group rail. */
    const auto columns = ui::pane_sides(ImGui::GetCursorScreenPos(), {width, height},
                                        {"redirect.catalog.groups", em * 10, m.label_w}, {}, ui::pane_list_least(),
                                        m.space_s);
    const float rail = columns.first;
    ImGui::BeginChild("##groups", {rail, height}, ImGuiChildFlags_None);
    auto rail_item = [&](const char *name, int count, int index) {
        ImGui::PushID(index);
        const bool on = !searching && c.group == index;
        if (ImGui::Selectable(name, on, ImGuiSelectableFlags_None, {0, 0}))
        {
            c.group = index;
            c.query[0] = 0;
            c.cursor = 0;
        }
        tips::show(tips::Id::CatalogGroup);
        if (count >= 0)
        {
            ui::push_font_small();
            const auto t = std::to_string(count);
            const ImVec2 sz = ImGui::CalcTextSize(t.c_str());
            const ImVec2 mx = ImGui::GetItemRectMax(), mn = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddText({mx.x - sz.x - m.space_xs, mn.y + (mx.y - mn.y - sz.y) * .5f},
                                                ui::tone_color(Tone::Dim), t.c_str());
            ui::pop_font();
        }
        ImGui::PopID();
    };
    rail_item("Everything", -1, -1);
    bool advHeader = false;
    for (size_t i = 0; i < c.groups.size(); ++i)
    {
        const auto &g = c.groups[i];
        if (g.advanced && !c.advanced)
            continue;
        if (g.advanced && !advHeader)
        {
            ImGui::SeparatorText("Advanced");
            advHeader = true;
        }
        rail_item(g.name.c_str(), g.count, int(i));
    }
    ImGui::EndChild();

    ImGui::SameLine(0, m.space_s);
    ImGui::BeginChild("##entries", {columns.rest, height}, ImGuiChildFlags_None);
    if (c.entries.empty())
        ImGui::TextDisabled("Nothing to add yet. The list loads with the game data.");
    else if (!n)
        ImGui::TextDisabled(searching ? "Nothing matches." : "Nothing in this group.");
    std::string header;
    for (int i = 0; i < n; ++i)
    {
        const auto &e = *list[unsigned(i)];
        if ((searching || c.group < 0) && e.group != header)
        {
            header = e.group;
            ImGui::SeparatorText(header.c_str());
        }
        ImGui::PushID(i);
        if (row(e, i == c.cursor))
            picked = &e;
        if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.x + ImGui::GetIO().MouseDelta.y != 0)
            c.cursor = i;
        ImGui::PopID();
    }
    if (searching && hiddenMatches)
    {
        const auto more = std::to_string(hiddenMatches) + " more in advanced types";
        if (ImGui::Selectable(more.c_str()))
            c.advanced = true;
        tips::show(tips::Id::CatalogMore);
    }
    ImGui::EndChild();

    if (ImGui::Checkbox("Show advanced types", &c.advanced) && !c.advanced && c.group >= 0 &&
        c.groups[unsigned(c.group)].advanced)
        c.group = -1;
    tips::show(tips::Id::CatalogAdvanced);
    return picked;
}
