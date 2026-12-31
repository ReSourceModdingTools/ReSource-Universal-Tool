// Guard duty tools of the NPCs page: place guard posts, draw patrol paths and say whom they are for. What lies in the
// document and every edit of it is formats/map_guard_duty.hpp; the class and key names are in guard-duty.json.
// Included by map_editor_right.inl after map_mover_editor.inl.
namespace guard_tools
{
namespace duty = rsr::map::duty;
namespace tk = tool_kit;
namespace gt = gameplay_tools;
namespace kit = rsr::ui;

enum class Mode
{
    None,
    Post,
    Path,
    Insert,
    Soldier
};
struct Tool
{
    int frame = -10;
    std::uint64_t revision = ~0ull;
    duty::Layout layout;
    std::vector<duty::Owner> owners;
    std::unordered_set<ObjectId> points;
    Mode mode{};
    ObjectId last{};  // point the next click continues from
    ObjectId whose{}; // post or point a soldier is picked for
    std::vector<path_tools::ListRow> rows; // posts and patrol paths of the map
    int tab{};       // part of the NPC pane that is open
    ObjectId seen{}; // selection the open part was chosen for
    std::optional<Vec3> pressed; // where the post being placed stands while the mouse turns it
};
Tool &tool()
{
    static Tool t;
    return t;
}
bool active() { return tool().frame >= ImGui::GetFrameCount() - 1; }
bool escape_busy() { return active() && tool().mode != Mode::None; }
bool draws(ObjectId from, ObjectId to) { return tool().points.contains(from) && tool().points.contains(to); }

void refresh(const State &s)
{
    auto &t = tool();
    if (t.revision == s.editor.revision())
        return;
    t.revision = s.editor.revision();
    t.layout = duty::read(s.editor.document());
    t.owners = duty::owners(s.editor.document());
    t.points.clear();
    for (const auto &p : t.layout.paths)
        t.points.insert(p.ids.begin(), p.ids.end());
    t.rows.clear();
    const auto add = [&](ObjectId id, const std::string &kind, const std::string &detail, const std::string &owner, int path) {
        const auto *e = gt::entity(s.editor.document(), id);
        const auto name = e ? e->property("targetname") : std::string();
        t.rows.push_back({id, name.empty() ? kind + " " + std::to_string(id) : name,
                          detail + (owner.empty() ? "for anyone" : "for " + owner), path});
    };
    for (const auto &p : t.layout.posts)
        add(p.id, "Guard post", "", p.owner, -1);
    for (std::size_t i = 0; i < t.layout.paths.size(); ++i)
        if (const auto &p = t.layout.paths[i]; !p.ids.empty())
            add(p.ids.front(), "Patrol path", std::to_string(p.ids.size()) + (p.ids.size() == 1 ? " point, " : " points, "),
                p.owner, int(i));
}
void stop(State &s)
{
    tool().mode = Mode::None;
    tool().pressed.reset();
    s.status.clear();
}
void begin(State &s, Mode mode, const char *status)
{
    auto &t = tool();
    t.mode = mode;
    t.last = 0;
    t.pressed.reset();
    gt::tools().npc_armed.clear();
    gt::tools().pick = gt::Pick::None;
    s.status = status;
}
void draw_path(State &s, ObjectId after)
{
    begin(s, Mode::Path, "Click to add points. Click the first point to close the path. Esc finishes.");
    tool().last = after;
}
void assign(State &s, ObjectId id, const std::string &owner)
{
    gt::edit(s, [&](Document &d) { return duty::set_owner(d, id, owner); });
}
void owner_row(State &s, ObjectId id, const std::string &owner)
{
    auto &t = tool();
    const auto known = std::find_if(t.owners.begin(), t.owners.end(),
                                    [&](const duty::Owner &o) { return rsr::lower(o.name) == rsr::lower(owner); });
    const auto shown = owner.empty()               ? std::string("Anyone")
                       : known == t.owners.end() ? owner + " (not on this map)"
                                                   : owner;
    std::optional<std::string> picked;
    kit::prop_label("For");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##duty-for", shown.c_str()))
    {
        if (ImGui::Selectable("Anyone", owner.empty()))
            picked = "";
        for (const bool squad : {false, true})
        {
            bool titled = false;
            for (const auto &o : t.owners)
            {
                if (o.squad != squad)
                    continue;
                if (!titled)
                    ImGui::SeparatorText(squad ? "Squads" : "Soldiers");
                titled = true;
                const auto label = squad ? o.name + " (" + std::to_string(o.men.size()) + ")" : o.name;
                if (ImGui::Selectable((label + (squad ? "##squad" : "##soldier")).c_str(), !owner.empty() && o.name == owner))
                    picked = o.name;
            }
        }
        ImGui::EndCombo();
    }
    if (picked && *picked != owner)
        assign(s, id, *picked);
    if (kit::secondary_button("Pick a soldier in the view", kit::Icon::Person, {-FLT_MIN, 0}))
    {
        begin(s, Mode::Soldier, "Click the soldier it is for. Esc cancels.");
        t.whose = id;
    }
}
// Every frame of the NPC pane, whichever part is open: posts and paths stay visible and clickable in the viewport.
void track(State &s)
{
    auto &t = tool();
    t.frame = ImGui::GetFrameCount();
    refresh(s);
    if (!gt::tools().npc_armed.empty() && t.mode != Mode::None)
        stop(s);
}
void panel(State &s, bool can_edit)
{
    auto &t = tool();
    if (t.mode != Mode::None)
    {
        kit::section_title(t.mode == Mode::Post      ? "Place guard posts"
                           : t.mode == Mode::Path    ? "Draw the patrol path"
                           : t.mode == Mode::Insert  ? "Insert a point"
                                                       : "Pick a soldier");
        kit::hint_box(t.mode == Mode::Post      ? "Click in the viewport where the soldier stands. Drag to turn him. Esc finishes."
                      : t.mode == Mode::Path    ? "Click in the viewport to add points. Click the first point to close the path. Esc finishes."
                      : t.mode == Mode::Insert  ? "Click on the path in the viewport where the new point goes. Esc cancels."
                                                  : "Click the soldier it is for in the viewport. Esc cancels.",
                      kit::Tone::Accent, kit::Icon::Target);
        const bool places = t.mode == Mode::Post || t.mode == Mode::Path;
        if (kit::primary_button(t.mode == Mode::Path ? "Finish path" : t.mode == Mode::Post ? "Done" : "Cancel",
                                places ? kit::Icon::Check : kit::Icon::Close, {-FLT_MIN, 0}))
            stop(s);
    }
    else
    {
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
        const auto id = gt::selected_entity(s);
        // Copies: an edit below replaces the document, and the next frame reads it again.
        const auto *post = id ? t.layout.post(id) : nullptr;
        const auto place = id ? t.layout.find(id) : std::nullopt;
        if (post)
        {
            kit::section_title("Guard post");
            tk::hint("1 soldier stands here and faces the arrow.");
            ImGui::BeginDisabled(!can_edit);
            owner_row(s, id, post->owner);
            ImGui::EndDisabled();
        }
        else if (place)
        {
            const auto path = t.layout.paths[place->path];
            kit::section_title("Patrol path");
            tk::hint(("Point " + std::to_string(place->index + 1) + " of " + std::to_string(path.ids.size()) +
                      (path.loop ? ". They walk round it." : ". They walk to the end and back."))
                         .c_str());
            ImGui::BeginDisabled(!can_edit);
            owner_row(s, id, path.owner);
            if (!path.loop && kit::secondary_button("Add points", kit::Icon::Plus, {half, 0}, can_edit))
                draw_path(s, path.ids.back());
            if (!path.loop)
                ImGui::SameLine();
            const bool several = can_edit && path.ids.size() >= 2;
            if (kit::secondary_button("Insert a point", kit::Icon::Target, {-FLT_MIN, 0}, several))
                begin(s, Mode::Insert, "Click on the path where the new point goes. Esc cancels.");
            if (kit::secondary_button(path.loop ? "Open" : "Close", kit::Icon::Link, {half, 0}, several))
                gt::edit(s, [&](Document &d) {
                    return duty::link(d, path.ids.back(), path.loop ? ObjectId{} : path.ids.front());
                });
            tk::tip(path.loop ? "They turn round at the last point" : "The last point leads back to the first");
            ImGui::SameLine();
            if (kit::secondary_button("Reverse", kit::Icon::Refresh, {-FLT_MIN, 0}, several && !(path.loop && *path.loop)))
                gt::edit(s, [&](Document &d) { return duty::reverse(d, path.ids.front()); });
            ImGui::EndDisabled();
        }
        kit::section_title(post || place ? "Add another" : "Give soldiers something to guard");
        tk::hint("A guard post is a place where 1 soldier stands. A patrol path is a route soldiers walk from point to point.");
        if (kit::secondary_button("Guard post", kit::Icon::Person, {half, 0}, can_edit))
            begin(s, Mode::Post, "Click where the soldier stands. Drag to turn him. Esc finishes.");
        tk::tip("1 soldier stands guard here and faces the way it points");
        ImGui::SameLine();
        if (kit::secondary_button("Patrol path", kit::Icon::Edit, {-FLT_MIN, 0}, can_edit))
            draw_path(s, 0);
        tk::tip("Soldiers walk from point to point");
    }
    if (t.revision != s.editor.revision())
        return; // an edit above; the next frame lists the new state
    const auto id = gt::selected_entity(s);
    const auto place = id ? t.layout.find(id) : std::nullopt;
    path_tools::list_rows(
        s, "Guard duty in this map", t.rows,
        [&](const path_tools::ListRow &row) { return row.id == id || (place && row.path == int(place->path)); }, "None yet.");
}
// The parts of the NPC pane: what is placed, what soldiers do there, and what counts for the whole map.
int pane_part(State &s)
{
    auto &t = tool();
    if (const auto id = gt::selected_entity(s); id != t.seen)
    {
        t.seen = id;
        if (id && (t.layout.post(id) || t.layout.find(id)))
            t.tab = 1;
        else if (id && gt::node(id))
            t.tab = 0;
    }
    if (t.mode != Mode::None)
        t.tab = 1;
    const char *const parts[] = {"Place", "Guard duty", "Whole map"};
    const char *const tips[] = {"NPCs and the points they use", "Guard posts and patrol paths",
                                "Cover for every wall, and the behavior files of the NPCs"};
    if (kit::segmented("##npc-part", &t.tab, parts, 3, nullptr, tips, ImGui::GetContentRegionAvail().x))
    {
        // Another part does not keep a tool armed that it does not show.
        if (t.mode != Mode::None)
            stop(s);
        gt::tools().npc_armed.clear();
        gt::tools().pick = gt::Pick::None;
    }
    return t.tab;
}
// A post: a ring with an arrow the way the soldier faces, on the ground whatever the camera does.
void draw_post(const State &s, Vec3 at, double yaw, ImU32 color, float width, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    const double reach = 24, r = yaw / 57.29577951308232;
    const Vec3 forward{std::cos(r), std::sin(r), 0}, side{-forward.y, forward.x, 0};
    const auto line = [&](Vec3 a, Vec3 b) {
        if (ImVec2 p, q; path_tools::screen_line(s, a, b, origin, size, p, q))
            draw->AddLine(p, q, color, width);
    };
    constexpr int parts = 24;
    for (int i = 0; i < parts; ++i)
    {
        const double a = 6.283185307179586 * i / parts, b = 6.283185307179586 * (i + 1) / parts;
        line(at + forward * (reach * std::cos(a)) + side * (reach * std::sin(a)),
             at + forward * (reach * std::cos(b)) + side * (reach * std::sin(b)));
    }
    const Vec3 tip = at + forward * (reach * 2.5);
    line(at, tip);
    line(tip, tip - forward * (reach * .5) + side * (reach * .4));
    line(tip, tip - forward * (reach * .5) - side * (reach * .4));
}
bool viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &t = tool();
    if (!active() || s.flying || s.authoring != AuthoringMode::None)
    {
        t.mode = Mode::None;
        t.pressed.reset();
        t.points.clear();
        t.revision = ~0ull;
        return false;
    }
    gt::refresh(s);
    refresh(s);
    auto &tools = gt::tools();
    const auto &layout = t.layout;
    const int frame = ImGui::GetFrameCount();
    const auto sel = gt::selected_entity(s);
    const ImU32 cold = IM_COL32(110, 200, 255, 190), hot = IM_COL32(200, 236, 255, 255);
    const auto mouse = ImGui::GetIO().MousePos;
    const float font = ImGui::GetFontSize();
    const auto name = [&](Vec3 at, const std::string &owner, ImU32 color) {
        if (ImVec2 p; !owner.empty() && project(s.camera, at, origin, size, p))
            draw->AddText({p.x + font * .7f, p.y + font * .3f}, color, owner.c_str());
    };

    for (const auto &post : layout.posts)
    {
        const bool chosen = post.id == sel;
        draw_post(s, post.at, post.yaw, chosen ? hot : cold, chosen ? 2.5f : 1.5f, draw, origin, size);
        name(post.at, post.owner, chosen ? hot : cold);
    }
    struct Hit
    {
        ObjectId after{};
        Vec3 at{};
        float distance{};
    } nearest{0, {}, font * 1.2f};
    const auto chosen_place = sel ? layout.find(sel) : std::nullopt;
    for (std::size_t p = 0; p < layout.paths.size(); ++p)
    {
        const auto &path = layout.paths[p];
        const bool chosen = chosen_place && chosen_place->path == p;
        const auto color = chosen ? hot : cold;
        const auto leg = [&](std::size_t a, std::size_t b) {
            const Vec3 from = path.points[a], to = path.points[b];
            path_tools::draw_track(s, {from, to}, color, chosen ? 2.5f : 1.5f, draw, origin, size);
            ImVec2 u, v;
            if (t.mode != Mode::Insert || !path_tools::screen_line(s, from, to, origin, size, u, v))
                return;
            const float dx = v.x - u.x, dy = v.y - u.y, l = dx * dx + dy * dy;
            const float f = l > 0 ? std::clamp(((mouse.x - u.x) * dx + (mouse.y - u.y) * dy) / l, 0.f, 1.f) : 0.f;
            if (const float d = std::hypot(mouse.x - u.x - dx * f, mouse.y - u.y - dy * f); d < nearest.distance)
                nearest = {path.ids[a], from + (to - from) * f, d};
        };
        for (std::size_t i = 1; i < path.points.size(); ++i)
            leg(i - 1, i);
        if (path.loop)
            leg(path.points.size() - 1, *path.loop);
        for (std::size_t i = 0; i < path.points.size(); ++i)
            if (ImVec2 at; project(s.camera, path.points[i], origin, size, at))
                draw->AddCircleFilled(at, font * (path.ids[i] == sel ? .4f : .28f), color);
        name(path.points.front(), path.owner, color);
    }

    if (t.mode == Mode::None)
        return false;
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        stop(s);
        tools.owned_frame = frame;
        return true;
    }
    const auto ground = [&](std::optional<double> level, Vec3 &at) {
        const auto surface = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        at = surface.position;
        return surface.id || work_plane_point(s, ray, level.value_or(0), at);
    };
    const auto place = [&](auto &&add) {
        ObjectId made{};
        std::string error;
        if (gt::edit(s, [&](Document &d) { return (made = add(d, error)) != 0; }))
            gt::select(s, made);
        else if (!error.empty())
            s.status = error;
        return made;
    };
    if (t.mode == Mode::Post && t.pressed)
    {
        // Turning: the post looks at the spot under the mouse, or the way the camera does until the mouse has moved.
        const auto look = s.camera.forward();
        double yaw = std::atan2(look.y, look.x) * 57.29577951308232;
        Vec3 to{};
        ImVec2 from;
        if (project(s.camera, *t.pressed, origin, size, from) && std::hypot(mouse.x - from.x, mouse.y - from.y) > font &&
            work_plane_point(s, ray, t.pressed->z, to))
            yaw = std::atan2(to.y - t.pressed->y, to.x - t.pressed->x) * 57.29577951308232;
        yaw = std::round(yaw);
        draw_post(s, *t.pressed, yaw, hot, 2.5f, draw, origin, size);
        tools.owned_frame = frame;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const auto at = *t.pressed;
            t.pressed.reset();
            place([&](Document &d, std::string &error) { return duty::add_post(d, at, yaw, error); });
        }
        return true;
    }
    if (!hovered)
        return true;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (click)
        tools.owned_frame = frame;
    if (t.mode == Mode::Soldier)
    {
        const int hit = gt::pick_node(s, ray, origin, size);
        const auto target = hit >= 0 ? tools.nodes[std::size_t(hit)].id : ObjectId{};
        const auto *e = target ? gt::entity(s.editor.document(), target) : nullptr;
        const bool soldier = e && duty::is_soldier(*e);
        if (soldier)
            gt::mark(s, tools.nodes[std::size_t(hit)], draw, origin, size, hot);
        if (click && soldier)
        {
            const auto whose = t.whose;
            stop(s);
            gt::edit(s, [&](Document &d) { return duty::set_owner(d, whose, duty::soldier_name(d, target)); });
        }
        return true;
    }
    if (t.mode == Mode::Insert)
    {
        if (nearest.after)
            if (ImVec2 p; project(s.camera, nearest.at, origin, size, p))
                draw->AddCircle(p, font * .5f, hot, 0, 2.5f);
        if (click && nearest.after)
        {
            stop(s);
            place([&](Document &d, std::string &error) { return duty::add_point(d, nearest.at, nearest.after, error); });
        }
        return true;
    }
    Vec3 at{};
    if (t.mode == Mode::Post)
    {
        if (!ground({}, at))
            return true;
        const auto look = s.camera.forward();
        draw_post(s, at, std::atan2(look.y, look.x) * 57.29577951308232, hot, 2.f, draw, origin, size);
        if (click)
            t.pressed = at;
        return true;
    }
    const auto from = t.last ? layout.find(t.last) : std::nullopt;
    if (t.last && !from) // undone or deleted meanwhile
    {
        stop(s);
        return true;
    }
    const auto *path = from ? &layout.paths[from->path] : nullptr;
    // Any earlier point of the path closes it there; the first one makes the usual ring.
    std::optional<std::size_t> join;
    float reach = font * .8f;
    if (path)
        for (std::size_t i = 0; i + 1 < path->ids.size(); ++i)
            if (ImVec2 p; project(s.camera, path->points[i], origin, size, p))
                if (const float d = std::hypot(p.x - mouse.x, p.y - mouse.y); d < reach)
                    reach = d, join = i;
    if (join)
        at = path->points[*join];
    else if (!ground(path ? std::optional(path->points[from->index].z) : std::nullopt, at))
        return true;
    if (path)
        path_tools::draw_track(s, {path->points[from->index], at}, hot, 2.f, draw, origin, size);
    if (ImVec2 p; project(s.camera, at, origin, size, p))
        draw->AddCircle(p, font * (join ? .8f : .4f), hot, 0, 2.5f);
    if (!click)
        return true;
    const auto last = t.last;
    if (join)
    {
        const auto to = path->ids[*join];
        stop(s);
        gt::edit(s, [&](Document &d) { return duty::link(d, last, to); });
    }
    else if (const auto made = place([&](Document &d, std::string &error) { return duty::add_point(d, at, last, error); }))
        t.last = made;
    return true;
}
} // namespace guard_tools
