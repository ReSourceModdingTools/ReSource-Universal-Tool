/* ReDirect: the Add panel. Cards for what a scene is made of: the 4 kinds of placed things, the clip groups the registry
   gives a card, and all other clips. Under them the choices of the chosen card: pictures of the game's models, or rows
   of clip types. Clicking a picture arms it; the view then shows where it lands under the mouse and a click places it
   there (Shift keeps placing, Esc or the picture again stops), and the button at the bottom places it in the middle of
   the view. What is listed comes from the game data: the catalog (actors, weapons and their models), the game's model
   list, the registry's node class and its trigger classes. Included inside namespace skit after
   universal_redirect_markers.inl; needs the catalog, model_list/model_thumb, add_placed, add_catalog_actor and
   prop_class. */
constexpr int PaneAdd = 3; /* after the Pane values in universal_redirect.hpp */
struct AddPick
{
    enum class Source
    {
        None,
        Catalog,
        Model,
        Position,
        Zone
    } source = Source::None;
    std::string key, label; /* catalog index, model name or class */
};
struct AddState
{
    int category = 0; /* 0 to 3: actors, props, nodes, trigger volumes; 4: all clips; then the registry's groups */
    char query[128]{};
    AddPick armed;
    bool over = false; /* the mouse is over a place in the view */
    bool capture = false, waiting = false; /* a capture of the tab waits for the shown tiles' thumbnails */
    double at[3]{};
};
inline AddState &add_state()
{
    static AddState a;
    return a;
}
bool add_capture_waiting()
{
    const auto &a = add_state();
    return a.capture && a.waiting;
}
inline bool add_matches(const std::string &hay, const std::string &query)
{
    const std::string h = lower(hay);
    std::istringstream in(lower(query));
    for (std::string w; in >> w;)
        if (h.find(w) == std::string::npos)
            return false;
    return true;
}
/* The class the armed pick places (its marker is the placement preview). */
inline std::string add_pick_class(Ui &u, const AddPick &p)
{
    switch (p.source)
    {
    case AddPick::Source::Catalog: {
        const auto &c = catalog();
        const auto i = std::size_t(std::stoul(p.key));
        return i < c.entries.size() ? c.entries[i].classname : std::string();
    }
    case AddPick::Source::Model:
        return prop_class(u);
    default:
        return p.key;
    }
}
/* Places the armed pick at `at` (1 undo step, selected afterwards). */
inline void add_place(Ui &u, const AddPick &p, const double at[3])
{
    u.target[0] = at[0];
    u.target[1] = at[1];
    u.target[2] = at[2];
    u.spacing = 0; /* exactly where it was clicked */
    switch (p.source)
    {
    case AddPick::Source::Catalog: {
        const auto &c = catalog();
        if (const auto i = std::size_t(std::stoul(p.key)); i < c.entries.size())
            add_catalog_actor(u, c.entries[i]);
        break;
    }
    case AddPick::Source::Model:
        add_actor(u, prop_class(u));
        if (u.sel.kind == Kind::Actor && u.sel.a >= 0)
        {
            set_text(u, (*rows(u, "actors"))[unsigned(u.sel.a)], "model", p.key);
            touched(u);
        }
        break;
    case AddPick::Source::Position:
        add_placed(u, Kind::Node, p.key);
        break;
    case AddPick::Source::Zone:
        add_placed(u, Kind::Trigger, p.key);
        break;
    default:
        break;
    }
}
namespace add_detail
{
/* Tiles in rows of the shared column count; only the rows on screen are drawn (the model list is large). */
template <class Tile> void grid(int count, float edge, Tile &&tile)
{
    const int columns = std::max(1, ::rsr::map::map_picker_tile_columns(edge));
    const float rowH = ::rsr::map::map_picker_tile_height(edge) + ImGui::GetStyle().ItemSpacing.y;
    ImGuiListClipper clip;
    clip.Begin((count + columns - 1) / columns, rowH);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
            for (int c = 0; c < columns && r * columns + c < count; ++c)
            {
                if (c)
                    ImGui::SameLine();
                tile(r * columns + c);
            }
}
inline unsigned image_px(float edge)
{
    return unsigned(std::max(1l, std::lround(double(std::max(1.f, edge - 2 * ui::met().space_s)) *
                                             ImGui::GetIO().DisplayFramebufferScale.x)));
}
/* A flat dark tile: the picture, or an icon until there is one, and the name under it. */
inline bool dark_tile(const char *id, ImTextureRef texture, bool has, const char *caption, bool on, float edge, ui::Icon icon)
{
    ui::ThumbCard card;
    card.texture = texture;
    card.has_texture = has;
    card.icon = icon;
    card.caption = caption;
    card.selected = on;
    card.caption_lines = ::rsr::map::map_picker_caption_lines;
    return ui::thumb_card(id, card, {edge, ::rsr::map::map_picker_tile_height(edge)});
}
inline bool arm(AddState &a, AddPick::Source source, std::string key, std::string label, bool on)
{
    a.armed = on ? AddPick{} : AddPick{source, std::move(key), std::move(label)};
    return true;
}
} // namespace add_detail
/* The track a clip type goes on: the selected one or another of its actor, else one of the scene. -1: a new track of
   `actor`. False when it fits neither. */
bool add_target(Ui &u, const ClipType &type, int &track, std::string &actor, std::string &why)
{
    const bool onTrack = u.sel.kind == Kind::Track || u.sel.kind == Kind::Clip;
    actor = actor_of_selection(u);
    if (!accepts(u, type, actor, &why))
    {
        if (actor.empty() || !accepts(u, type, "", nullptr))
        {
            if (actor.empty())
                why = "Select an actor or its track first";
            return false;
        }
        actor.clear();
    }
    track = onTrack && track_actor(u, u.sel.a) == actor ? u.sel.a : -1;
    double lo, hi;
    if (track >= 0)
        return true;
    auto *all = rows(u, "tracks");
    for (unsigned i = 0; all && i < all->Size() && track < 0; ++i)
        if (track_actor(u, int(i)) == actor && clips(u, int(i)) && gap_at(u, int(i), u.time, lo, hi))
            track = int(i);
    return true;
}
/* Clip types as rows, of 1 group or (empty) of all: a click adds one at the playhead. */
void add_clips(Ui &u, const std::string &query, const std::string &only)
{
    const float s = bench::sc();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ui::met().space_s, (bench::kRowPitch - bench::kRowH) * s});
    const ClipType *add = nullptr;
    int target = -1;
    std::string owner;
    bool any = false;
    for (auto &group : u.groups)
    {
        if (!only.empty() && group != only)
            continue;
        const auto name = registry_label(u, "groups", group);
        bool titled = !only.empty();
        for (auto &type : u.types)
        {
            if (type.group != group || !add_matches(type.label + ' ' + name + ' ' + type.type, query))
                continue;
            any = true;
            if (!titled)
                bench::heading(name);
            titled = true;
            int track = -1;
            std::string actor, why;
            const bool fits = add_target(u, type, track, actor, why);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::PushID(type.type.c_str());
            ImGui::BeginDisabled(!fits);
            if (ImGui::InvisibleButton("##clip-type", {w, bench::kRowH * s}))
            {
                add = &type;
                target = track;
                owner = actor;
            }
            ImGui::EndDisabled();
            tips::clip(type, why);
            const bool over = fits && ImGui::IsItemHovered();
            bench::row_paint(p, w, type.label, over ? "Add at " + seconds(u.time) : std::string(), false, over, !fits,
                             bench::group_icon(u, group));
            ImGui::PopID();
        }
    }
    ImGui::PopStyleVar();
    if (!any)
        ImGui::TextDisabled("Nothing matches.");
    if (!add)
        return;
    if (target < 0)
        target = add_track(u, owner);
    add_clip(u, target, *add, u.time);
}
struct AddCard
{
    int category = 0;
    double order = 0;
    ui::Icon icon = ui::Icon::None;
    std::string id, label, note, tip;
};
std::vector<AddCard> add_cards(Ui &u)
{
    std::vector<AddCard> out{
        {0, 0, ui::Icon::Person, "actor", kind_label(u, Kind::Actor), "Pilot, NPC, robot", tips::entry(tips::Id::AddActor).text},
        {1, 1, ui::Icon::Cube, "prop", "Prop", "Any model", tips::entry(tips::Id::AddProp).text},
        {2, 5, ui::Icon::Target, "node", kind_label(u, Kind::Node), "Move target", tips::entry(tips::Id::AddPoint).text},
        {3, 6, kind_icon(Kind::Trigger), "trigger", kind_label(u, Kind::Trigger), "Starts the scene",
         tips::entry(tips::Id::AddTrigger).text}};
    for (std::size_t i = 0; i < u.groups.size(); ++i)
        if (const V *g = registry_entry(u, "groups", u.groups[i]))
            if (const V *c = member(*g, "card"))
                out.push_back({5 + int(i), num(member(*c, "order")), bench::group_icon(u, u.groups[i]), u.groups[i],
                               text_of(member(*c, "label")), text_of(member(*c, "note")), text_of(member(*g, "help"))});
    std::stable_sort(out.begin(), out.end(), [](const AddCard &a, const AddCard &b) { return a.order < b.order; });
    return out;
}
/* The cards, 2 in a row, and a row for every clip. */
void add_card_grid(AddState &a, const std::vector<AddCard> &cards)
{
    const auto &t = ui::tok();
    const float s = bench::sc(), gap = 8 * s, h = 64 * s, full = ImGui::GetContentRegionAvail().x, w = (full - gap) * .5f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    auto choose = [&](int category) {
        if (a.category != category)
        {
            a.query[0] = 0;
            a.armed = {};
        }
        a.category = category;
    };
    for (std::size_t i = 0; i < cards.size(); ++i)
    {
        const auto &c = cards[i];
        const ImVec2 p{o.x + float(i % 2) * (w + gap), o.y + float(i / 2) * (h + gap)}, e{p.x + w, p.y + h};
        const bool on = a.category == c.category;
        ImGui::PushID(c.category);
        if (bench::hit("##kind", p, e))
            choose(c.category);
        ImGui::PopID();
        RSR_TUT_CONTROL_N("redirect.add.kind.", c.id.c_str());
        tips::show(c.tip);
        bench::fill(p, e, on ? t.accent_soft : ImGui::IsItemHovered() ? t.raised : t.panel, 4 * s);
        if (on)
            ImGui::GetWindowDrawList()->AddRect(p, e, t.accent, 4 * s, 0, 2 * s);
        ui::draw_icon(ImGui::GetWindowDrawList(), c.icon, {p.x + 26 * s, p.y + h * .5f}, 24 * s, on ? bench::strong() : t.dim);
        bench::text_within(bench::type(bench::Face::Semi, 18), {p.x + 50 * s, p.y + 9 * s}, 24 * s, e.x - 6 * s,
                           bench::strong(), c.label);
        bench::text_within(bench::type(bench::Face::Body, 15), {p.x + 50 * s, p.y + 33 * s}, 20 * s, e.x - 6 * s, t.dim,
                           c.note);
    }
    const ImVec2 p{o.x, o.y + float((cards.size() + 1) / 2) * (h + gap)}, e{p.x + full, p.y + bench::kRowH * s};
    if (bench::hit("##all-clips", p, e))
        choose(4);
    RSR_TUT_CONTROL_N("redirect.add.kind.", "clips");
    tips::show(tips::Id::AddClip);
    bench::row_paint(p, full, "All clips", {}, a.category == 4, ImGui::IsItemHovered(), false, ui::Icon::List);
    ImGui::SetCursorScreenPos({o.x, e.y + 8 * s});
    ImGui::Dummy({0, 0});
    RSR_TUT_TARGET_RECT("redirect.add.kinds", o, e);
}
void add_pane(Ui &u)
{
    using namespace add_detail;
    auto &a = add_state();
    pane_head(u, "Add", ui::Icon::Plus, "Pick what to add to the scene");
    if (!(u.open && u.registry))
    {
        ImGui::TextDisabled("Open or start a scene to add to it.");
        return;
    }
    const float s = bench::sc();
    const auto cards = add_cards(u);
    add_card_grid(a, cards);
    std::string name = "All clips", find = "clips", group;
    for (auto &c : cards)
        if (c.category == a.category)
            name = c.label;
    if (a.category > 4 && std::size_t(a.category - 5) < u.groups.size())
        group = u.groups[std::size_t(a.category - 5)];
    if (a.category < 4)
        find = a.category == 0 ? "actors" : a.category == 1 ? "props" : a.category == 2 ? "nodes" : "trigger volumes";
    bench::heading(name);
    ui::search_field("##add-find", a.query, int(sizeof(a.query)), ("Search " + find).c_str(), nullptr,
                     ImGui::GetContentRegionAvail().x);
    if (a.category >= 4)
    {
        ImGui::BeginChild("##add-clips", {0, 0});
        RSR_TUT_TARGET_WINDOW("redirect.add.clips");
        add_clips(u, a.query, group);
        ImGui::EndChild();
        return;
    }
    const float foot = bench::kButtonH * s + ui::met().space_m;
    ImGui::BeginChild("##add-tiles", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - foot)});
    RSR_TUT_TARGET_WINDOW("redirect.add.tiles");
    if (ImGui::BeginPopupContextWindow("##tile-size", ImGuiPopupFlags_MouseButtonRight))
    {
        ImGui::Dummy({260 * s, 0});
        ::rsr::map::map_picker_tile_size_control();
        ImGui::EndPopup();
    }
    const float edge = ::rsr::map::map_picker_tiles(ImGui::GetContentRegionAvail().x).edge;
    const std::string query = a.query;
    auto *device = studio_device();
    std::vector<std::string> visible, unresolved;
    a.waiting = false;
    auto model_tile = [&](const std::string &model, const char *id, const char *caption, bool on, ui::Icon icon) {
        ImTextureRef texture{};
        const bool has = !model.empty() && device && model_thumb(u, model, image_px(edge), texture, visible, unresolved);
        a.waiting = a.waiting || (!model.empty() && device && !has);
        const bool clicked = dark_tile(id, texture, has, caption, on, edge, icon);
        /* a larger picture; the tile's tip follows it in the same tooltip */
        if (has && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
        {
            const float big = ::rsr::map::map_picker_hover_edge(edge);
            ImTextureRef large{};
            ImGui::BeginTooltip();
            ImGui::Image(model_thumb(u, model, unsigned(big), large, visible, unresolved) ? large : texture, {big, big});
            ImGui::EndTooltip();
        }
        return clicked;
    };
    if (a.category == 0)
    {
        auto &c = catalog();
        if (!c.loaded)
            catalog_load(u);
        if (c.needsGame)
            ui::hint_box("Set the game folder in Settings to list actors and weapons.", Tone::Warn,
                         ui::Icon::Warning);
        std::vector<std::size_t> list;
        const bool searching = query.find_first_not_of(' ') != std::string::npos;
        for (std::size_t i = 0; i < c.entries.size(); ++i)
            if ((searching || !c.entries[i].advanced) && add_matches(c.entries[i].hay, query))
                list.push_back(i);
        grid(int(list.size()), edge, [&](int n) {
            const auto i = list[std::size_t(n)];
            const auto &e = c.entries[i];
            const auto key = std::to_string(i);
            const bool on = a.armed.source == AddPick::Source::Catalog && a.armed.key == key;
            ImGui::PushID(int(i));
            if (model_tile(e.model, "tile", e.label.c_str(), on, ui::Icon::Person))
                arm(a, AddPick::Source::Catalog, key, e.label, on);
            tips::show(tips::catalog_text(e.detail, e.reason, e.model.empty() && e.aisettings.empty()));
            ImGui::PopID();
        });
        if (list.empty())
            ImGui::TextDisabled("Nothing matches.");
    }
    else if (a.category == 1)
    {
        if (prop_class(u).empty())
            ImGui::TextDisabled("The game data names no class that shows a model.");
        else if (u.modelFilter != query)
            u.modelFilter = query;
        const auto *names = prop_class(u).empty() ? nullptr : model_list(u);
        if (!names && !prop_class(u).empty())
        {
            ImGui::TextDisabled("Loading models");
            a.waiting = true;
        }
        else if (names)
        {
            if (names->empty())
                ImGui::TextDisabled("No models found yet. Set the game folder in Settings.");
            grid(int(u.modelMatches.size()), edge, [&](int n) {
                const auto index = u.modelMatches[std::size_t(n)];
                const auto &name = (*names)[index];
                const bool on = a.armed.source == AddPick::Source::Model && a.armed.key == name;
                ImGui::PushID(name.c_str());
                if (model_tile(name, "tile", u.modelLabels[index].c_str(), on, ui::Icon::Cube))
                    arm(a, AddPick::Source::Model, name, u.modelLabels[index], on);
                tips::show(tips::named(tips::Id::Model, name));
                ImGui::PopID();
            });
        }
    }
    else
    {
        /* Trigger volumes: the classes of the registry's zones menu. Nodes: the registry's node kind, which has no class
           of its own (a node is a named point the scene moves to). */
        const bool zones = a.category == 3;
        struct Item
        {
            std::string key, label, tip;
        };
        std::vector<Item> items;
        if (zones)
        {
            for (auto &c : u.classes)
                if (category_menu(u, c.category) == "zones")
                    items.push_back({c.classname, class_label(u, c.classname), "Name in map files: " + c.classname});
        }
        else if (const V *e = registry_entry(u, "entity_kinds", entity_kind_key(Kind::Node)))
            items.push_back({"", kind_label(u, Kind::Node), text_of(member(*e, "help"))});
        std::vector<const Item *> list;
        for (auto &it : items)
            if (add_matches(it.label + ' ' + it.key, query))
                list.push_back(&it);
        const auto source = zones ? AddPick::Source::Zone : AddPick::Source::Position;
        grid(int(list.size()), edge, [&](int n) {
            const auto &it = *list[std::size_t(n)];
            const bool on = a.armed.source == source && a.armed.key == it.key;
            ImGui::PushID(n);
            if (dark_tile("tile", ImTextureRef{}, false, it.label.c_str(), on, edge,
                          kind_icon(zones ? Kind::Trigger : Kind::Node)))
                arm(a, source, it.key, it.label, on);
            if (!it.tip.empty())
                tips::show(it.tip.c_str());
            ImGui::PopID();
        });
        if (list.empty())
            ImGui::TextDisabled(items.empty() ? "Nothing of this kind in the game data" : "Nothing matches.");
    }
    want_game_assets(visible);
    model_sources_request(u, std::move(unresolved));
    ImGui::EndChild();
    const bool armed = !a.armed.label.empty();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (bench::primary("##place", ui::Icon::None, armed ? "Place " + a.armed.label + " in viewport" : "Place in viewport",
                       {at.x, at.y + foot - ImGui::GetStyle().ItemSpacing.y - bench::kButtonH * s},
                       {ImGui::GetContentRegionAvail().x, bench::kButtonH * s}, armed))
    {
        const double middle[3]{u.target[0], u.target[1], u.target[2]};
        add_place(u, std::exchange(a.armed, {}), middle);
    }
    RSR_TUT_TARGET("redirect.add.place");
    tips::show(tips::Id::PanelPlace);
}
