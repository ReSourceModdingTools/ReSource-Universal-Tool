/* ReDirect: the Add tab, ReBuild's picker presentation for what a sequence places.
   Category tabs (the last lists clip types), a search field, ReBuild's tile size control and its image tiles (rsr::map::map_picker_image_tile,
   the code ReBuild's own pickers draw with) showing the game's model thumbnails. Clicking a tile arms it; the view
   then shows where it lands under the mouse and a click places it there (Shift keeps placing, Esc or the tile again
   stops), like ReBuild's placement. What is listed comes from the game data: the catalog (characters, weapons and
   their models), the game's model list, the registry's position class and its zone classes. Included inside
   namespace skit after universal_redirect_markers.inl; needs the catalog, model_list/model_thumb, add_placed,
   add_catalog_actor and prop_class. */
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
    int category = 0;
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
inline bool arm(AddState &a, AddPick::Source source, std::string key, std::string label, bool on)
{
    a.armed = on ? AddPick{} : AddPick{source, std::move(key), std::move(label)};
    return true;
}
} // namespace add_detail
/* The clip types, by group: 1 click puts one on the selected track (the selected character's own track) at the
   playhead. */
void add_clips(Ui &u, const std::string &query)
{
    const float s = bench::sc();
    int track = u.sel.kind == Kind::Track || u.sel.kind == Kind::Clip ? u.sel.a : -1;
    if (u.sel.kind == Kind::Actor)
        if (auto *ac = rows(u, "actors"), *tr = rows(u, "tracks"); ac && tr && unsigned(u.sel.a) < ac->Size())
        {
            const auto id = text_of(member((*ac)[unsigned(u.sel.a)], "id"));
            for (unsigned i = 0; i < tr->Size() && track < 0; ++i)
                if (text_of(member((*tr)[i], "actor")) == id)
                    track = int(i);
        }
    if (track >= 0)
    {
        char at[32];
        std::snprintf(at, sizeof at, "%.2f", u.time);
        ImGui::TextWrapped("Adds at %s s on %s.", at, track_title(u, track).c_str());
    }
    else
        ImGui::TextWrapped("Click a track in the timeline first. Clips go on it at the playhead.");
    bool any = false;
    for (auto &group : u.groups)
    {
        const auto heading = registry_label(u, "groups", group);
        bool titled = false;
        for (auto &type : u.types)
        {
            if (type.group != group || !add_matches(type.label + ' ' + heading + ' ' + type.type, query))
                continue;
            if (!titled)
            {
                ImGui::Spacing();
                bench::section(heading.c_str());
                titled = any = true;
            }
            std::string why;
            const bool fits = track >= 0 && compatible(u, type, track, &why);
            if (track < 0)
                why = "Click a track in the timeline first";
            const float h = 44 * s;
            const ImVec2 p = ImGui::GetCursorScreenPos(), e{p.x + ImGui::GetContentRegionAvail().x, p.y + h};
            ImGui::PushID(type.type.c_str());
            ImGui::BeginDisabled(!fits);
            const bool pressed = bench::hit("##clip-type", p, e);
            ImGui::EndDisabled();
            tips::clip(type, why);
            ImGui::PopID();
            const float shown = fits ? 1.f : .45f;
            const ImU32 paint = bench::group_color(u, group);
            bench::fill(p, e, bench::rgb(fits && ImGui::IsItemHovered() ? 0x3f444d : 0x33373e));
            bench::fill(p, {p.x + 8 * s, e.y}, ui::with_alpha(paint, shown));
            float x = p.x + 20 * s;
            if (const auto icon = bench::group_icon(u, group); icon != ui::Icon::None)
            {
                ui::draw_icon(ImGui::GetWindowDrawList(), icon, {x + 10 * s, p.y + h * .5f}, 20 * s,
                              ui::with_alpha(bench::kWhite, shown));
                x += 32 * s;
            }
            bench::text_within(bench::type(bench::Face::Semi, 17), {x, p.y}, h, e.x - 10 * s,
                               ui::with_alpha(bench::kWhite, shown), type.label);
            ImGui::SetCursorScreenPos({p.x, e.y + 6 * s});
            ImGui::Dummy({0, 0});
            if (pressed)
            {
                add_clip(u, track, type, u.time);
                return;
            }
        }
    }
    if (!any)
        ImGui::TextDisabled("Nothing matches.");
}
void add_pane(Ui &u)
{
    using namespace add_detail;
    auto &a = add_state();
    const char *labels[] = {"Characters", "Props", "Positions", "Zones", "Clips"};
    const char *const hints[] = {tips::entry(tips::Id::AddActor).text, tips::entry(tips::Id::AddProp).text,
                                 tips::entry(tips::Id::AddPoint).text, tips::entry(tips::Id::AddTrigger).text,
                                 tips::entry(tips::Id::AddClip).text};
    if (bench::tabs("add-categories", &a.category, labels, int(std::size(labels)), hints, nullptr, 16))
        a.query[0] = 0;
    ImGui::Spacing();
    ui::search_field("##add-find", a.query, int(sizeof(a.query)), "Search", nullptr, ImGui::GetContentRegionAvail().x);
    if (a.category != 4)
        ::rsr::map::map_picker_tile_size_control();
    ImGui::Spacing();
    if (!(u.open && u.registry))
    {
        ImGui::TextDisabled("Open or start a sequence to add to it.");
        return;
    }
    if (a.category == 4)
    {
        ImGui::BeginChild("##add-clips", {0, 0});
        add_clips(u, a.query);
        ImGui::EndChild();
        return;
    }
    ImGui::BeginChild("##add-tiles", {0, 0});
    RSR_TUT_TARGET_WINDOW("redirect.add.tiles");
    const float edge = ::rsr::map::map_picker_tiles(ImGui::GetContentRegionAvail().x).edge;
    const std::string query = a.query;
    auto *device = studio_device();
    std::vector<std::string> visible, unresolved;
    a.waiting = false;
    auto model_tile = [&](const std::string &model, const char *id, const char *caption, bool on, ui::Icon icon) {
        ImTextureRef texture{};
        const bool has = !model.empty() && device && model_thumb(u, model, image_px(edge), texture, visible, unresolved);
        a.waiting = a.waiting || (!model.empty() && device && !has);
        return ::rsr::map::map_picker_image_tile(id, texture, has, caption, on, edge, icon, false,
                                                 ::rsr::map::map_picker_caption_lines, false,
                                                 has ? std::function<ImTextureRef(float)>([&, model](float big) {
                                                     ImTextureRef large{};
                                                     model_thumb(u, model, unsigned(big), large, visible, unresolved);
                                                     return large;
                                                 })
                                                     : std::function<ImTextureRef(float)>{});
    };
    if (a.category == 0)
    {
        auto &c = catalog();
        if (!c.loaded)
            catalog_load(u);
        if (c.needsGame)
            ui::hint_box("Set the game folder in Settings to list characters and weapons.", Tone::Warn,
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
            ImGui::TextDisabled("Loading models...");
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
        /* Zones: the classes of the registry's Zones menu. Positions: the registry's position kind, which has no
           class of its own (a position is a named point the sequence moves to). */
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
            if (::rsr::map::map_picker_image_tile("tile", ImTextureRef{}, false, it.label.c_str(), on, edge,
                                                  zones ? ui::Icon::Cube : ui::Icon::Target))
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
}
