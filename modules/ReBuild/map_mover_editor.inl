// Paths tool: draw a path by clicking, give it something that follows it, set what the nodes do and play it back in
// the viewport. Movers, floating movers, trains, rotators and seesaws share it; which keys show up and what a new
// follower writes comes from path-followers.json, the curves and times from formats/map_path_eval.hpp.
// Included by map_editor_right.inl after map_editor_gameplay_tools.inl.
namespace path_tools
{
namespace path = rsr::map::path;
namespace tk = tool_kit;
namespace gt = gameplay_tools;
namespace kit = rsr::ui;

enum class Mode
{
    None,
    Draw,
    Insert
};
// 1 row of a list of what the map holds.
struct ListRow
{
    ObjectId id{};
    std::string name, detail;
    int path{-1};
};
struct Tool
{
    int frame = -10;
    std::uint64_t revision = ~0ull;
    path::PathGraph graph;
    std::unordered_map<ObjectId, path::PathPlan> plans;
    std::unordered_map<std::string, double> numbers;    // values while they are dragged
    std::unordered_map<std::string, std::string> texts; // and while they are typed
    path::Choices choices;
    Mode mode{};
    ObjectId last{};     // node the next click continues from
    ObjectId follower{}; // follower that gets the first node
    std::string kind;    // follower type picked for new paths
    bool keep_height{};
    bool playing{};
    double time{};
    ObjectId played{};
    std::vector<ListRow> rows;  // the paths of the map and what follows them
    std::vector<int> component; // which path a node belongs to, by node
};
Tool &tool()
{
    static Tool t;
    return t;
}
bool active() { return tool().frame >= ImGui::GetFrameCount() - 1; }
bool escape_busy() { return active() && (tool().mode != Mode::None || gt::tools().pick != gt::Pick::None); }

void list_paths();
void refresh_graph(const State &s)
{
    auto &t = tool();
    if (t.revision == s.editor.revision())
        return;
    t.revision = s.editor.revision();
    t.graph = path::build_path_graph(s.editor.document());
    t.plans.clear();
    t.numbers.clear();
    t.texts.clear();
    list_paths();
}
const path::PathPlan &plan_of(ObjectId id)
{
    auto &t = tool();
    auto [it, fresh] = t.plans.try_emplace(id);
    if (fresh)
        it->second = path::plan_path(t.graph, t.graph.follower(id), t.choices);
    return it->second;
}
const path::FollowerType &type_of(const path::Follower &f) { return path::catalog().followers[std::size_t(f.type)]; }
// The train a car belongs to, or the follower itself.
int leader(const path::PathGraph &g, int follower)
{
    while (follower >= 0 && g.followers[std::size_t(follower)].lead >= 0)
        follower = g.followers[std::size_t(follower)].lead;
    return follower;
}
// Nodes connected to this one, in either direction.
std::vector<int> connected(const path::PathGraph &g, int node)
{
    std::vector<int> found{node};
    std::set<int> seen{node};
    for (std::size_t i = 0; i < found.size(); ++i)
        for (const auto *list : {&g.nodes[std::size_t(found[i])].next, &g.nodes[std::size_t(found[i])].previous})
            for (const int n : *list)
                if (seen.insert(n).second)
                    found.push_back(n);
    return found;
}
int follower_on(const path::PathGraph &g, int node)
{
    const auto nodes = connected(g, node);
    for (std::size_t i = 0; i < g.followers.size(); ++i)
        for (const int first : g.followers[i].first)
            if (std::find(nodes.begin(), nodes.end(), first) != nodes.end())
                return int(i);
    return -1;
}
std::string node_caption(const path::Node &n)
{
    const auto name = path::value(n.properties, "targetname");
    return name.empty() ? path::catalog().nodes[std::size_t(n.type)].label + " " + std::to_string(n.id) : name;
}
// Every path of the map with what follows it, then everything that has no path.
void list_paths()
{
    auto &t = tool();
    const auto &g = t.graph;
    t.rows.clear();
    t.component.assign(g.nodes.size(), -1);
    std::vector<int> first, count;
    for (std::size_t i = 0; i < g.nodes.size(); ++i)
    {
        if (t.component[i] >= 0)
            continue;
        const auto nodes = connected(g, int(i));
        int start = int(i);
        for (const int n : nodes)
        {
            t.component[std::size_t(n)] = int(first.size());
            if (g.nodes[std::size_t(n)].previous.empty())
                start = n;
        }
        first.push_back(start);
        count.push_back(int(nodes.size()));
    }
    const auto nodes_text = [&](int path) {
        const int n = count[std::size_t(path)];
        return std::to_string(n) + (n == 1 ? " node" : " nodes");
    };
    std::vector<bool> followed(first.size());
    std::vector<ListRow> alone;
    for (const auto &f : g.followers)
    {
        if (f.lead >= 0)
            continue; // a car is part of its train
        const auto &type = type_of(f);
        const auto name = path::value(f.properties, "targetname");
        const int path = f.first.empty() ? -1 : t.component[std::size_t(f.first.front())];
        ListRow row{f.id, name.empty() ? type.label + " " + std::to_string(f.id) : name,
                    name.empty() ? std::string() : type.label, path};
        if (path >= 0)
            followed[std::size_t(path)] = true;
        const auto more = path >= 0 ? nodes_text(path) : type.node >= 0 ? std::string("no path") : std::string();
        if (!more.empty())
            row.detail += (row.detail.empty() ? "" : ", ") + more;
        (path >= 0 ? t.rows : alone).push_back(std::move(row));
    }
    for (std::size_t i = 0; i < first.size(); ++i)
        if (!followed[i])
        {
            const auto &n = g.nodes[std::size_t(first[i])];
            t.rows.push_back({n.id, node_caption(n), nodes_text(int(i)) + ", nothing follows it", int(i)});
        }
    t.rows.insert(t.rows.end(), std::make_move_iterator(alone.begin()), std::make_move_iterator(alone.end()));
}

// ------------------------------------------------------------------ document changes
void erase_key(Entity &e, std::string_view key)
{
    std::erase_if(e.properties, [&](const auto &p) { return p.first == key; });
}
void write_key(Entity &e, const std::string &key, const std::string &value)
{
    // The stock script turns a present key into a number, so an empty one has to go.
    if (value.empty())
        erase_key(e, key);
    else
        e.set_property(key, value);
}
std::string vector_text(Vec3 v)
{
    return gt::number_text(v.x) + " " + gt::number_text(v.y) + " " + gt::number_text(v.z);
}
Vec3 angles_of(const Entity &e)
{
    Vec3 v{};
    placement::read3(e.property("angles"), v);
    return v;
}
void add_guid_link(Document &d, ObjectId from, ObjectId to)
{
    const auto guid = gt::ensure_guid(d, to);
    auto *a = gt::entity(d, from);
    if (!a || guid.empty())
        return;
    for (const auto &[k, v] : a->properties)
        if (k.starts_with("link_to_guid_") && v == guid)
            return;
    int n = 0;
    while (!a->property("link_to_guid_" + std::to_string(n)).empty())
        ++n;
    a->set_property("link_to_guid_" + std::to_string(n), guid);
}
// Removes the links from an entity to any of these.
void drop_links(Document &d, ObjectId from, const std::vector<ObjectId> &to)
{
    std::set<std::string> guids, names;
    for (const auto id : to)
        if (const auto *e = gt::entity(d, id))
        {
            guids.insert(e->property("link_guid"));
            if (path::node_type_of(*e) >= 0)
                names.insert(e->property("targetname"));
        }
    if (auto *a = gt::entity(d, from))
    {
        const int type = path::node_type_of(*a);
        const bool by_target = type >= 0 && path::catalog().nodes[std::size_t(type)].by_target;
        std::erase_if(a->properties, [&](const auto &p) {
            return !p.second.empty() && ((p.first.starts_with("link_to_guid_") && guids.contains(p.second)) ||
                                         (by_target && p.first == "target" && names.contains(p.second)));
        });
    }
}
// Links a node to the next one the way its class does it.
void link_nodes(Document &d, ObjectId from, ObjectId to)
{
    const auto *a = gt::entity(d, from);
    const int type = a ? path::node_type_of(*a) : -1;
    if (type < 0)
        return;
    const auto &info = path::catalog().nodes[std::size_t(type)];
    if (info.first_link_only)
    {
        // Only 1 link counts, so a new one replaces it.
        std::vector<ObjectId> others;
        for (const auto &e : d.entities)
            if (path::node_type_of(e) == type)
                others.push_back(e.id);
        drop_links(d, from, others);
    }
    if (info.by_target)
    {
        const auto name = gt::ensure_name(d, to);
        if (auto *e = gt::entity(d, from))
            e->set_property("target", name);
    }
    else
        add_guid_link(d, from, to);
}
// The map script finds what it moves by name.
void name_followers(Document &d)
{
    const auto g = path::build_path_graph(d);
    for (const auto &f : g.followers)
    {
        if (type_of(f).runtime != "generated")
            continue;
        gt::ensure_name(d, f.id);
        if (f.first.empty())
            continue;
        std::set<int> seen;
        int at = f.first.front(), last = at;
        while (at >= 0 && seen.insert(at).second)
        {
            last = at;
            const auto &next = g.nodes[std::size_t(at)].next;
            at = next.empty() ? -1 : next.front();
        }
        gt::ensure_name(d, g.nodes[std::size_t(f.first.front())].id);
        gt::ensure_name(d, g.nodes[std::size_t(last)].id);
    }
}
template <class F> bool change(State &s, F &&f)
{
    return gt::edit(s, [&](Document &d) {
        if (!f(d))
            return false;
        name_followers(d);
        return true;
    });
}
ObjectId add_entity(Document &d, const std::string &classname, Vec3 at, Vec3 angles)
{
    if (d.next_id > max_object_id)
        return 0;
    Entity e;
    e.id = d.next_id++;
    e.set_property("classname", classname);
    e.set_property("origin", vector_text(at));
    e.set_property("angles", vector_text(angles));
    d.entities.push_back(std::move(e));
    return d.entities.back().id;
}
ObjectId add_node(Document &d, int type, Vec3 at, Vec3 angles)
{
    const auto &info = path::catalog().nodes[std::size_t(type)];
    const auto id = add_entity(d, info.classname, at, angles);
    if (auto *e = id ? gt::entity(d, id) : nullptr)
    {
        if (!info.editorclass.empty())
            e->set_property("editorclass", info.editorclass);
        for (const auto &[k, v] : info.write)
            e->set_property(k, v);
    }
    return id;
}
// The panel has a row for this key.
bool shows(const path::FollowerType &type, std::string_view key)
{
    return std::any_of(type.keys.begin(), type.keys.end(), [&](const auto &id) {
        const auto *info = path::catalog().key(id);
        return info && info->key == key;
    });
}
// Turns an entity into this kind of follower. Settings the user can see keep the value they have.
void become(Entity &e, const path::FollowerType &type)
{
    if (std::find(type.classes.begin(), type.classes.end(), e.property("classname")) == type.classes.end())
        e.set_property("classname", type.classes.front());
    write_key(e, "editorclass", type.editorclass);
    for (const auto *list : {&type.when, &type.write})
        for (const auto &[k, v] : *list)
        {
            if (!shows(type, k) || e.property(k).empty())
                e.set_property(k, v);
        }
}
void attach(Document &d, ObjectId follower, ObjectId object, const path::FollowerType &type)
{
    if (type.children == "parents")
        add_guid_link(d, object, follower);
    else
    {
        add_guid_link(d, follower, object);
        if (auto *e = gt::entity(d, follower); e && !type.children_key.empty())
            e->set_property(type.children_key, "1");
    }
}
// Selected entities, brushes counted as the entity they belong to.
std::vector<ObjectId> selected_entities(const State &s, bool &fixed)
{
    std::vector<ObjectId> out;
    fixed = false;
    const auto &selection = s.editor.selection();
    const std::unordered_set<ObjectId> wanted(selection.begin(), selection.end());
    if (wanted.empty())
        return out;
    for (const auto &e : s.editor.document().entities)
    {
        const bool hit = wanted.contains(e.id) || std::any_of(e.brushes.begin(), e.brushes.end(), [&](const Brush &b) {
            return wanted.contains(b.id);
        });
        if (!hit || path::node_type_of(e) >= 0)
            continue;
        const auto classname = e.property("classname");
        if (rb_is_world_class_s3(classname) || rb_class_is_s3("static_prop", classname))
            fixed = true;
        else
            out.push_back(e.id);
    }
    return out;
}
bool carries(const path::FollowerType &type) { return type.children == "links" || type.children == "parents"; }

void begin_draw(State &s, ObjectId last, ObjectId follower);
// Makes the selected objects move: 1 of the right class becomes the follower itself, anything else is carried by a
// new one. Kinds that carry nothing need the object itself, so it changes class and keeps its model. A camera only
// takes the place of what is selected.
void make_follower(State &s, const path::FollowerType &type, ObjectId first_node)
{
    bool fixed = false;
    const auto chosen = selected_entities(s, fixed);
    if (fixed)
    {
        s.status = "Static props and world brushes are built into the map. Change them to a moving type first.";
        return;
    }
    ObjectId made{};
    if (change(s, [&](Document &d) {
            const auto *only = chosen.size() == 1 ? gt::entity(d, chosen.front()) : nullptr;
            const bool same = only && std::find(type.classes.begin(), type.classes.end(), only->property("classname")) !=
                                          type.classes.end();
            if (only && (same || (!carries(type) && !type.bodiless && only->brushes.empty() && !only->property("model").empty())))
            {
                made = only->id;
                become(*gt::entity(d, made), type);
            }
            else if (!chosen.empty() && !carries(type) && !type.bodiless)
            {
                s.status = type.label + " needs 1 object with a model";
                return false;
            }
            else if (!chosen.empty() && !type.child_classes.empty() &&
                     std::any_of(chosen.begin(), chosen.end(), [&](ObjectId id) {
                         const auto *e = gt::entity(std::as_const(d), id);
                         return !e || std::find(type.child_classes.begin(), type.child_classes.end(),
                                                e->property("classname")) == type.child_classes.end();
                     }))
            {
                s.status = type.label + " only carries " + type.child_classes.front();
                return false;
            }
            else
            {
                Vec3 at = s.camera.eye + s.camera.forward() * 256, angles{};
                const auto *from = gt::entity(std::as_const(d), chosen.empty() ? first_node : chosen.front());
                if (from)
                {
                    at = from->origin();
                    angles = angles_of(*from);
                    if (const auto *n = gt::node(from->id); n && from->property("origin").empty())
                        at = n->center;
                }
                if (type.motion == path::Motion::Seesaw)
                {
                    std::vector<const Entity *> planks;
                    for (const auto id : chosen)
                        if (const auto *e = gt::entity(std::as_const(d), id))
                            planks.push_back(e);
                    at.z = path::hinge_height(planks).value_or(at.z);
                }
                made = add_entity(d, type.classes.front(), at, angles);
                if (!made)
                    return false;
                auto &e = *gt::entity(d, made);
                // A mover that only carries is invisible, as the game's own script makes them.
                if (!type.needs_model && !type.bodiless)
                    for (const auto &[k, v] : path::catalog().carrier)
                        e.set_property(k, v);
                become(e, type);
                if (!type.bodiless)
                    for (const auto id : chosen)
                        attach(d, made, id, type);
            }
            if (first_node)
                add_guid_link(d, made, first_node);
            return true;
        }))
    {
        tool().kind = type.id;
        gt::select(s, made);
        // It is nothing without a path, so that comes next.
        if (type.node >= 0 && !first_node)
            begin_draw(s, 0, made);
    }
}
// A car behind the last one: same model, 1 length further back.
void add_car(State &s, ObjectId train)
{
    const auto &g = tool().graph;
    int at = g.follower(train);
    while (at >= 0 && !g.followers[std::size_t(at)].children.empty())
        at = g.follower(g.followers[std::size_t(at)].children.front());
    if (at < 0)
        return;
    const auto front = g.followers[std::size_t(at)];
    const auto &type = type_of(front);
    ObjectId made{};
    if (change(s, [&](Document &d) {
            const auto *model = gt::entity(std::as_const(d), front.id);
            if (!model || type.car_classes.empty())
                return false;
            double size = path::number(front.properties, "rb_path_spacing").value_or(0);
            if (const auto preview = placement::entity_model(*model); size <= 0 && preview)
                size = preview->bounds_max[0] - preview->bounds_min[0];
            Vec3 forward, right, up;
            path::angle_vectors(front.angles, forward, right, up);
            const auto name = model->property("model");
            const auto solid = model->property("solid");
            made = add_entity(d, type.car_classes.front(), front.origin - forward * size, front.angles);
            auto *e = made ? gt::entity(d, made) : nullptr;
            if (!e)
                return false;
            write_key(*e, "model", name);
            write_key(*e, "solid", solid);
            for (const auto *list : {&type.when, &type.write})
                for (const auto &[k, v] : *list)
                    if (!shows(type, k)) // speed and such belong to the train
                        e->set_property(k, v);
            add_guid_link(d, made, front.id);
            gt::ensure_name(d, made);
            return true;
        }))
        gt::select(s, made);
}
Vec3 between_angles(Vec3 a, Vec3 b, double f)
{
    const auto mix = [&](double x, double y) { return x + std::remainder(y - x, 360.0) * f; };
    return {mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z)};
}
// A new node on the way from a to b. Nothing changes for the follower until the node is moved.
void insert_node(State &s, int a, int b, Vec3 at, double fraction)
{
    const auto from = tool().graph.nodes[std::size_t(a)], to = tool().graph.nodes[std::size_t(b)];
    ObjectId made{};
    if (change(s, [&](Document &d) {
            made = add_node(d, from.type, at, between_angles(from.angles, to.angles, fraction));
            if (!made)
                return false;
            const auto guid = gt::ensure_guid(d, made);
            const bool by_target = path::catalog().nodes[std::size_t(from.type)].by_target;
            auto *x = gt::entity(d, from.id);
            auto *n = gt::entity(d, made);
            // The new node takes the place of b, so a branch keeps its order.
            if (by_target)
                x->set_property("target", gt::ensure_name(d, made));
            else
            {
                const auto old = path::value(to.properties, "link_guid");
                for (auto &[k, v] : x->properties)
                    if (k.starts_with("link_to_guid_") && v == old)
                        v = guid;
            }
            for (const auto *key : {"perfect_circular_rotation", "num_smooth_points"})
                if (const auto v = path::value(from.properties, key); !v.empty())
                    n->set_property(key, v);
            link_nodes(d, made, to.id);
            return true;
        }))
        gt::select(s, made);
}
void reverse_path(State &s, int node)
{
    const auto &g = tool().graph;
    const auto nodes = connected(g, node);
    change(s, [&](Document &d) {
        std::vector<ObjectId> ids;
        for (const int n : nodes)
            ids.push_back(g.nodes[std::size_t(n)].id);
        for (const auto id : ids)
            drop_links(d, id, ids);
        for (const int n : nodes)
        {
            const auto &from = g.nodes[std::size_t(n)];
            auto *e = gt::entity(d, from.id);
            if (!e)
                return false;
            // What belonged to leaving a node now belongs to arriving, and the other way round.
            const auto in = path::value(from.properties, "ease_to_node"), out = path::value(from.properties, "ease_from_node");
            write_key(*e, "ease_to_node", out);
            write_key(*e, "ease_from_node", in);
            if (const auto kind = path::value(from.properties, "tangent_type"); kind == "1" || kind == "2")
                e->set_property("tangent_type", kind == "1" ? "2" : "1");
            for (const auto *key : {"perfect_circular_rotation", "circular_rotation_time", "num_smooth_points"})
                write_key(*e, key, from.previous.empty() ? std::string()
                                                         : path::value(g.nodes[std::size_t(from.previous.front())].properties, key));
        }
        for (const int n : nodes)
            for (const int next : g.nodes[std::size_t(n)].next)
                link_nodes(d, g.nodes[std::size_t(next)].id, g.nodes[std::size_t(n)].id);
        // A follower of an open path starts at its other end now.
        int end = -1;
        for (const int n : nodes)
            if (g.nodes[std::size_t(n)].next.empty())
                end = n;
        if (end >= 0)
            for (const auto &f : g.followers)
                if (!f.first.empty() && g.nodes[std::size_t(f.first.front())].previous.empty() &&
                    std::find(nodes.begin(), nodes.end(), f.first.front()) != nodes.end())
                {
                    drop_links(d, f.id, ids);
                    add_guid_link(d, f.id, g.nodes[std::size_t(end)].id);
                }
        return true;
    });
}

// ------------------------------------------------------------------ panel
// 1 setting of a follower or node. Empty values show what the game does without them.
void key_row(State &s, ObjectId id, const path::Properties &properties, const path::KeyInfo &k)
{
    auto &t = tool();
    const auto current = path::value(properties, k.key);
    const auto slot = std::to_string(id) + "/" + k.id;
    const auto commit = [&](const std::string &v) {
        if (v == current)
            return;
        change(s, [&](Document &d) {
            auto *e = gt::entity(d, id);
            if (!e)
                return false;
            write_key(*e, k.key, v);
            return true;
        });
    };
    ImGui::PushID(slot.c_str());
    if (k.type == "toggle")
    {
        bool on = k.on.starts_with('-') ? path::number(properties, k.key).value_or(0) < 0 : current == k.on;
        if (tk::toggle(k.label.c_str(), on, k.tip.c_str()))
            commit(on ? k.on : std::string());
    }
    else if (k.type == "number")
    {
        auto &v = t.numbers.try_emplace(slot, path::setting(properties, k.id)).first->second;
        const bool unset = current.empty() && k.fallback.empty();
        const auto format = unset && v == path::setting(properties, k.id) ? std::string("Not set") : k.unit.empty() ? std::string("%g") : "%g " + k.unit;
        const double low = k.from ? *k.from : k.above ? *k.above : -std::numeric_limits<float>::max();
        tk::value(k.label.c_str(), "##v", v, std::max(std::abs(v) * .01, .05), low, std::numeric_limits<float>::max(),
                  format.c_str(), k.tip.c_str());
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(k.above && v <= *k.above ? std::string() : gt::number_text(v));
    }
    else if (k.type == "choice")
    {
        const auto shown = current.empty() ? k.fallback : current;
        const auto it = std::find_if(k.choices.begin(), k.choices.end(), [&](const auto &c) { return c.first == shown; });
        kit::prop_label(k.label.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##v", it == k.choices.end() ? shown.c_str() : it->second.c_str()))
        {
            for (const auto &[v, label] : k.choices)
                if (ImGui::Selectable(label.c_str(), v == shown) && v != shown)
                    commit(v);
            ImGui::EndCombo();
        }
        tk::tip(k.tip.c_str());
    }
    else
    {
        auto &text = t.texts.try_emplace(slot, current).first->second;
        kit::prop_label(k.label.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##v", &text);
        tk::tip(k.tip.c_str());
        if (ImGui::IsItemDeactivatedAfterEdit())
            commit(std::string(text));
    }
    ImGui::PopID();
}
bool any_key(const std::vector<std::string> &keys, bool more)
{
    return std::any_of(keys.begin(), keys.end(), [&](const auto &key) {
        const auto *info = path::catalog().key(key);
        return info && info->more == more;
    });
}
// The settings most paths need, or the rare ones.
void key_rows(State &s, ObjectId id, const path::Properties &properties, const std::vector<std::string> &keys, bool more)
{
    const auto revision = s.editor.revision();
    for (const auto &key : keys)
        if (const auto *info = path::catalog().key(key); info && info->more == more)
        {
            key_row(s, id, properties, *info);
            // properties belong to the graph of the old revision; the next frame has the new one.
            if (s.editor.revision() != revision)
                return;
        }
}
std::string seconds(double v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.1f s", v);
    return text;
}
void begin_draw(State &s, ObjectId last, ObjectId follower)
{
    auto &t = tool();
    t.mode = Mode::Draw;
    t.last = last;
    t.follower = follower;
    gt::tools().pick = gt::Pick::None;
    s.status = "Click to add nodes, click an existing node to join it. Esc finishes.";
}
const path::FollowerType *picked_kind()
{
    auto &t = tool();
    if (const auto *f = path::catalog().follower(t.kind))
        return f;
    for (const auto &f : path::catalog().followers)
        if (f.node >= 0 && f.untested.empty() && f.runtime == "stock")
        {
            t.kind = f.id;
            return &f;
        }
    return nullptr;
}
// The picture of a kind, drawn from its data: the path in the accent colour, what moves in the text colour.
void kind_picture(const path::FollowerType &kind, ImVec2 lo, ImVec2 hi)
{
    const auto &c = kit::tok();
    auto *d = ImGui::GetWindowDrawList();
    const float scale = std::max(0.f, std::min((hi.x - lo.x) / 100, (hi.y - lo.y) / 60)), wide = std::max(1.f, scale * 2.5f);
    const ImVec2 at{(lo.x + hi.x - 100 * scale) * .5f, (lo.y + hi.y - 60 * scale) * .5f};
    std::vector<ImVec2> points;
    for (const auto &stroke : kind.picture)
    {
        points.clear();
        for (std::size_t i = 0; i + 1 < stroke.points.size(); i += 2)
            points.push_back({at.x + stroke.points[i] * scale, at.y + stroke.points[i + 1] * scale});
        if (stroke.role == "node")
        {
            for (const auto p : points)
                d->AddCircleFilled(p, scale * 3.5f, c.accent);
            continue;
        }
        if (points.size() < 2)
            continue;
        if (stroke.role == "body")
        {
            d->AddConcavePolyFilled(points.data(), int(points.size()), c.text);
            continue;
        }
        const bool detail = stroke.role == "detail";
        d->AddPolyline(points.data(), int(points.size()), detail ? c.dim : c.accent, 0, detail ? wide * .7f : wide);
        if (stroke.role != "arrow")
            continue;
        const auto a = points[points.size() - 2], b = points.back();
        const float l = std::hypot(b.x - a.x, b.y - a.y), head = scale * 5;
        if (l <= 0)
            continue;
        const float x = (b.x - a.x) / l * head, y = (b.y - a.y) / l * head;
        d->AddTriangleFilled({b.x + x, b.y + y}, {b.x - y, b.y + x}, {b.x + y, b.y - x}, c.accent);
    }
}
// The kinds as picture blocks. A click picks the kind for the next step. node: only kinds that follow this type.
void kind_blocks(const char *id, const path::FollowerType *now, bool on_path, int node = -1)
{
    std::vector<const path::FollowerType *> kinds;
    for (const auto &f : path::catalog().followers)
        if (f.untested.empty() && (f.node >= 0) == on_path && (node < 0 || f.node == node))
            kinds.push_back(&f);
    // The game's own movers first.
    std::stable_partition(kinds.begin(), kinds.end(), [](const auto *f) { return f->runtime == "stock"; });
    place_ui::grid(
        id, 3, kinds.size(),
        [&](std::size_t i) { return place_ui::GridCell{kinds[i]->label.c_str(), kinds[i]->about.c_str()}; },
        [&](std::size_t i) { return now == kinds[i]; },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) { kind_picture(*kinds[i], lo, hi); },
        [&](std::size_t i, bool clicked) {
            if (clicked)
                tool().kind = kinds[i]->id;
        });
}
// What the map already holds. A click selects it and moves the camera to it.
void list_rows(State &s, const char *title, const std::vector<ListRow> &rows, const std::function<bool(const ListRow &)> &current,
               const char *none)
{
    if (!kit::section_header(title, int(rows.size()), true))
        return;
    if (rows.empty())
        tk::hint(none);
    const float height = ImGui::GetFrameHeight() + studio_px(4), gap = studio_px(6);
    ObjectId chosen{};
    ImGui::PushID(title);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, gap});
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()), height + gap);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &row = rows[std::size_t(i)];
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("row", {std::max(1.f, ImGui::GetContentRegionAvail().x), height}))
                chosen = row.id;
            const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            place_ui::row_text(lo, hi, ImGui::IsItemHovered(), row.name, row.detail, nullptr);
            if (current(row))
                ImGui::GetWindowDrawList()->AddRect(lo, hi, kit::tok().accent, studio_px(5), 0, studio_px(2));
            tk::tip("Select it and move the camera to it");
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
    ImGui::PopID();
    if (!chosen)
        return;
    gt::select(s, chosen);
    rebuild_and_focus(s, true, chosen);
}
void kind_combo(const path::FollowerType *now, const std::function<void(const path::FollowerType &)> &pick, int node)
{
    kit::prop_label("Moves as");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##kind", now ? now->label.c_str() : "Choose"))
    {
        for (const auto &f : path::catalog().followers)
            if (f.untested.empty() && (node < 0 || f.node == node) &&
                ImGui::Selectable(f.label.c_str(), now && f.id == now->id) && (!now || f.id != now->id))
                pick(f);
        ImGui::EndCombo();
    }
}
void issue_rows(State &s, const path::PathPlan &plan)
{
    if (plan.issues.empty())
        return;
    kit::section_title("Check", int(plan.issues.size()));
    ObjectId go{};
    for (std::size_t i = 0; i < plan.issues.size(); ++i)
    {
        const auto &issue = plan.issues[i];
        ImGui::PushID(int(i));
        ImGui::PushStyleColor(ImGuiCol_Text, kit::tone_color(issue.error ? kit::Tone::Err : kit::Tone::Warn));
        ImGui::TextWrapped("%s", issue.text.c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked())
            go = issue.entity;
        tk::tip("Click to select it");
        ImGui::PopID();
    }
    if (go)
        gt::select(s, go);
}
void playback(ObjectId id, const path::PathPlan &plan)
{
    auto &t = tool();
    if (!plan.playable || plan.duration <= 0)
        return;
    if (t.played != id)
    {
        t.played = id;
        t.time = 0;
        t.playing = false;
    }
    kit::section_title("Playback");
    if (kit::icon_button("##play", t.playing ? kit::Icon::Pause : kit::Icon::Play, t.playing ? "Pause" : "Play", t.playing))
    {
        if (!t.playing && !plan.loop_start && t.time >= plan.duration)
            t.time = 0;
        t.playing = !t.playing;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    float shown = float(t.time);
    const auto format = "%.1f s of " + seconds(plan.duration);
    if (ImGui::SliderFloat("##time", &shown, 0, float(plan.duration), format.c_str(), ImGuiSliderFlags_AlwaysClamp))
    {
        t.time = shown;
        t.playing = false;
    }
    tk::tip(plan.loop_start ? "Drag through the movement. It repeats without end." : "Drag through the movement");
    if (plan.estimate)
        tk::hint("Estimate. The game simulates this one, so times differ a little.");
}
void rare_rows(State &s, ObjectId id, const path::Properties &properties, const std::vector<std::string> &keys, bool can_edit)
{
    if (!any_key(keys, true) || !kit::section_header("More settings", -1, false))
        return;
    ImGui::BeginDisabled(!can_edit);
    key_rows(s, id, properties, keys, true);
    ImGui::EndDisabled();
}
void follower_panel(State &s, const path::Follower &f, bool can_edit)
{
    auto &t = tool();
    const auto &type = type_of(f);
    const auto revision = s.editor.revision();
    const bool car = f.lead >= 0;
    const auto name = path::value(f.properties, "targetname");
    kit::section_title(!name.empty() ? name.c_str() : car ? "Train car" : type.label.c_str());
    ImGui::BeginDisabled(!can_edit);
    if (!car && !type.untested.empty())
        tk::hint(type.untested.c_str());
    else if (!car)
    {
        // Without its path it stands still, so that comes first.
        if (type.node >= 0 && f.first.empty() && t.mode == Mode::None)
        {
            tk::hint(type.path_optional ? "It has no path, so it stays where it is." : "It has no path yet, so it does not move.");
            if (kit::primary_button("Draw path", kit::Icon::Edit, {-FLT_MIN, 0}, can_edit))
                begin_draw(s, 0, f.id);
        }
        kind_combo(&type, [&](const path::FollowerType &to) {
            change(s, [&](Document &d) {
                auto *e = gt::entity(d, f.id);
                if (e)
                    become(*e, to);
                return e != nullptr;
            });
        }, type.node);
    }
    const auto &keys = car ? type.car_keys : type.keys;
    const bool settings = car || type.untested.empty();
    if (settings && s.editor.revision() == revision)
        key_rows(s, f.id, f.properties, keys, false);
    if (s.editor.revision() == revision && !car && type.untested.empty() && type.children == "cars")
    {
        if (kit::secondary_button("Add car", kit::Icon::Plus, {-FLT_MIN, 0}, can_edit))
            add_car(s, f.id);
        tk::tip("Adds a car behind the last one with the same model");
    }
    ImGui::EndDisabled();
    // Any change above replaces the graph f lives in on the next frame.
    if (s.editor.revision() != revision)
        return;
    const auto lead = t.graph.followers[std::size_t(leader(t.graph, t.graph.follower(f.id)))].id;
    const auto &plan = plan_of(lead);
    playback(lead, plan);
    issue_rows(s, plan);
    gt::links_list(s, f.id, can_edit);
    if (settings && s.editor.revision() == revision)
        rare_rows(s, f.id, f.properties, keys, can_edit);
}
// The first node of the path this one is on.
int path_start(const path::PathGraph &g, int node)
{
    std::set<int> seen{node};
    while (!g.nodes[std::size_t(node)].previous.empty() && seen.insert(g.nodes[std::size_t(node)].previous.front()).second)
        node = g.nodes[std::size_t(node)].previous.front();
    return node;
}
void node_panel(State &s, int index, bool can_edit)
{
    auto &t = tool();
    const auto &g = t.graph;
    const auto &n = g.nodes[std::size_t(index)];
    const auto &info = path::catalog().nodes[std::size_t(n.type)];
    const auto revision = s.editor.revision();
    const auto stale = [&] { return s.editor.revision() != revision; };
    int on = follower_on(g, index);
    const path::FollowerType *type = on >= 0 ? &type_of(g.followers[std::size_t(on)]) : nullptr;
    if (!type)
        for (const auto &f : path::catalog().followers)
            if (f.node == n.type && (!type || f.runtime == "stock"))
                type = &f;
    const bool idle = t.mode == Mode::None && type && type->untested.empty();
    if (idle && on < 0)
    {
        kit::section_title("3. Put it on the path");
        tk::hint("Nothing follows this path yet.");
        const auto *kind = picked_kind();
        if (!kind || kind->node != n.type)
            kind = type;
        ImGui::BeginDisabled(!can_edit);
        kind_blocks("follow", kind, true, n.type);
        if (const auto *now = path::catalog().follower(t.kind); now && now->node == n.type)
            kind = now;
        // The node is selected; the new follower must not try to carry it.
        if (kit::primary_button(("Add " + kind->label).c_str(), kit::Icon::Plus, {-FLT_MIN, 0}, can_edit))
            make_follower(s, *kind, g.nodes[std::size_t(path_start(g, index))].id);
        ImGui::EndDisabled();
        if (stale())
            return;
    }
    kit::section_title(node_caption(n).c_str());
    ImGui::BeginDisabled(!can_edit);
    if (type)
        key_rows(s, n.id, n.properties, type->node_keys, false);
    ImGui::EndDisabled();
    if (stale())
        return;
    if (n.next.size() > 1 && !info.first_link_only)
    {
        kit::prop_label("Preview takes");
        ImGui::SetNextItemWidth(-FLT_MIN);
        const auto chosen = t.choices.contains(n.id) ? g.node(t.choices[n.id]) : -1;
        if (ImGui::BeginCombo("##branch", chosen < 0 ? "As the game would" : node_caption(g.nodes[std::size_t(chosen)]).c_str()))
        {
            for (const int next : n.next)
                if (ImGui::Selectable(node_caption(g.nodes[std::size_t(next)]).c_str(), next == chosen))
                {
                    t.choices[n.id] = g.nodes[std::size_t(next)].id;
                    t.plans.clear();
                }
            ImGui::EndCombo();
        }
        tk::tip("Only for the playback. The game picks a branch at random unless a node names the mover.");
    }
    if (idle)
    {
        kit::section_title("Change the path");
        const bool replaces = info.first_link_only && !n.next.empty();
        if (!replaces && kit::secondary_button(n.next.empty() ? "Continue from here" : "Add a branch", kit::Icon::Plus,
                                               {-FLT_MIN, 0}, can_edit))
            begin_draw(s, n.id, 0);
        if (kit::secondary_button("Insert a node", kit::Icon::Target, {-FLT_MIN, 0}, can_edit))
        {
            t.mode = Mode::Insert;
            s.status = "Click a path where the new node goes. Esc cancels.";
        }
        if (const int first = path_start(g, index); n.next.empty() && first != index)
        {
            if (kit::secondary_button("Close the loop", kit::Icon::Link, {-FLT_MIN, 0}, can_edit))
            {
                const auto a = n.id, b = g.nodes[std::size_t(first)].id;
                change(s, [&](Document &d) {
                    link_nodes(d, a, b);
                    return true;
                });
            }
            tk::tip("Links this node to the first one");
        }
        if (!stale() && (!n.next.empty() || !n.previous.empty()) &&
            kit::secondary_button("Reverse path", kit::Icon::Refresh, {-FLT_MIN, 0}, can_edit))
            reverse_path(s, index);
        if (stale())
            return;
    }
    if (on >= 0)
    {
        const auto id = g.followers[std::size_t(leader(g, on))].id;
        const auto &plan = plan_of(id);
        playback(id, plan);
        for (const auto &a : plan.arrivals)
            if (a.node == index && plan.playable)
                tk::hint(("Reached after " + seconds(a.time)).c_str());
        issue_rows(s, plan);
    }
    gt::links_list(s, n.id, can_edit);
    if (type && !stale())
        rare_rows(s, n.id, n.properties, type->node_keys, can_edit);
}
// Drawing: what the mouse does in the viewport, and how to end it.
void drawing_step(State &s)
{
    auto &t = tool();
    const bool draw = t.mode == Mode::Draw;
    kit::section_title(draw ? "2. Draw the path" : "Insert a node");
    kit::hint_box(draw ? "Click in the viewport to add a node. Click a node that is already there to join it. Esc finishes."
                       : "Click a path in the viewport where the new node goes. Esc cancels.",
                  kit::Tone::Accent, kit::Icon::Target);
    if (kit::primary_button(draw ? "Finish path" : "Cancel", draw ? kit::Icon::Check : kit::Icon::Close, {-FLT_MIN, 0}))
    {
        t.mode = Mode::None;
        s.status.clear();
    }
    if (draw)
        tk::toggle("Keep the height of the last node", t.keep_height, "New nodes stay level instead of landing on the ground");
}
// Nothing of a path is selected: pick a kind, then draw or place it.
void start_steps(State &s, bool can_edit)
{
    auto &t = tool();
    ImGui::BeginDisabled(!can_edit);
    const auto *kind = picked_kind();
    kit::section_title("1. What follows the path");
    kind_blocks("moving", kind, true);
    kit::section_title("Or what moves without a path");
    kind_blocks("standing", kind, false);
    kind = picked_kind(); // a click above changed it
    if (kind)
    {
        bool fixed = false;
        const bool chosen = (!selected_entities(s, fixed).empty() || fixed) && !kind->bodiless;
        const bool draws = kind->node >= 0;
        kit::section_title(draws ? "2. Draw the path" : "2. Put it in the map");
        if (chosen)
            tk::hint(("The selected objects become the " + rsr::lower(kind->label) + " or are carried by it.").c_str());
        else if (draws)
            tk::hint("Click Draw path, then click in the viewport for each node. Esc finishes.");
        const auto place = [&](bool main) {
            const auto label = chosen ? std::string("Make the selection move") : "Add " + kind->label;
            if (main ? kit::primary_button(label.c_str(), kit::Icon::Plus, {-FLT_MIN, 0}, can_edit)
                     : kit::secondary_button(label.c_str(), kit::Icon::Plus, {-FLT_MIN, 0}, can_edit))
                make_follower(s, *kind, 0);
            tk::tip(chosen ? "The selected objects become the mover or are carried by it" : "Placed in front of the camera");
        };
        if (!draws || chosen)
            place(true);
        if (draws)
        {
            if (chosen ? kit::secondary_button("Draw path", kit::Icon::Edit, {-FLT_MIN, 0}, can_edit)
                       : kit::primary_button("Draw path", kit::Icon::Edit, {-FLT_MIN, 0}, can_edit))
                begin_draw(s, 0, 0);
            tk::toggle("Keep the height of the last node", t.keep_height,
                       "New nodes stay level instead of landing on the ground");
            if (!chosen && kind->path_optional)
                place(false);
        }
    }
    ImGui::EndDisabled();
}
void panel(State &s, bool can_edit)
{
    auto &t = tool();
    t.frame = ImGui::GetFrameCount();
    gt::refresh(s);
    refresh_graph(s);
    if (!path::catalog().ready())
    {
        tk::hint("path-followers.json is missing next to the program, so paths cannot be edited");
        return;
    }
    const auto id = gt::selected_entity(s);
    const int follower = id ? t.graph.follower(id) : -1, node = id ? t.graph.node(id) : -1;
    if (t.mode != Mode::None)
        drawing_step(s);
    else if (follower < 0 && node < 0)
        start_steps(s, can_edit);
    else
    {
        if (kit::secondary_button("New path", kit::Icon::Plus, {-FLT_MIN, 0}, can_edit))
        {
            s.editor.clear_selection();
            selection_changed(s);
            return;
        }
        tk::tip("Start another path. What is selected stays as it is.");
    }
    // An edit above leaves the graph 1 revision behind; the next frame shows the new state.
    if (t.revision != s.editor.revision())
        return;
    if (follower >= 0)
        follower_panel(s, t.graph.followers[std::size_t(follower)], can_edit);
    else if (node >= 0)
        node_panel(s, node, can_edit);
    if (t.revision != s.editor.revision())
        return;
    const int on = follower >= 0 ? leader(t.graph, follower) : -1;
    const auto shown = on >= 0 ? t.graph.followers[std::size_t(on)].id : ObjectId{};
    const int path = node >= 0 ? t.component[std::size_t(node)] : -1;
    list_rows(s, "Paths in this map", t.rows,
              [&](const ListRow &row) { return shown ? row.id == shown : path >= 0 && row.path == path; },
              "None yet. Follow the steps above to make the first one.");
}

// ------------------------------------------------------------------ viewport
bool screen_line(const State &s, Vec3 a, Vec3 b, ImVec2 origin, ImVec2 size, ImVec2 &p, ImVec2 &q)
{
    const auto f = s.camera.forward();
    return clip_to_near(a, b, dot(a - s.camera.eye, f), dot(b - s.camera.eye, f), s.camera.near_plane) &&
           project(s.camera, a, origin, size, p) && project(s.camera, b, origin, size, q);
}
void draw_track(const State &s, const std::vector<Vec3> &points, ImU32 color, float width, ImDrawList *draw,
                ImVec2 origin, ImVec2 size)
{
    double total = 0, done = 0;
    for (std::size_t i = 1; i < points.size(); ++i)
        total += length(points[i] - points[i - 1]);
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        const double step = length(points[i] - points[i - 1]);
        ImVec2 p, q;
        const bool seen = screen_line(s, points[i - 1], points[i], origin, size, p, q);
        if (seen)
            draw->AddLine(p, q, color, width);
        // 1 arrow, in the middle of the way.
        if (seen && done <= total * .5 && done + step > total * .5)
        {
            const float dx = q.x - p.x, dy = q.y - p.y, l = std::sqrt(dx * dx + dy * dy), head = ImGui::GetFontSize() * .45f;
            if (l > 1)
            {
                const float f = float((total * .5 - done) / step), ux = dx / l, uy = dy / l;
                const ImVec2 m{p.x + dx * f, p.y + dy * f};
                draw->AddTriangleFilled({m.x + ux * head, m.y + uy * head},
                                        {m.x - ux * head - uy * head * .6f, m.y - uy * head + ux * head * .6f},
                                        {m.x - ux * head + uy * head * .6f, m.y - uy * head - ux * head * .6f}, color);
            }
        }
        done += step;
    }
}
// An entity where the playback has it: its model, else its box.
void draw_moved(const State &s, const Entity &e, const path::Pose &pose, ImU32 color, ImDrawList *draw, ImVec2 origin,
                ImVec2 size)
{
    auto moved = e;
    moved.brushes.clear();
    moved.set_property("origin", vector_text(pose.position));
    moved.set_property("angles", vector_text(pose.angles));
    if (e.brushes.empty())
        if (const auto model = placement::entity_model(moved);
            model && model_hologram(s, model, placement::model_frame(moved), color, draw, origin, size))
            return;
    const auto *n = gt::node(e.id);
    ImVec2 p;
    if (!n || !n->volume)
    {
        if (project(s.camera, pose.position, origin, size, p))
            draw->AddCircleFilled(p, ImGui::GetFontSize() * .4f, color);
        return;
    }
    std::array<Vec3, 8> corner;
    path::Pose rest;
    rest.position = pose.position;
    rest.angles = pose.angles;
    for (int i = 0; i < 8; ++i)
        corner[std::size_t(i)] =
            path::carried(rest, e.property("origin").empty() ? n->center : e.origin(), angles_of(e),
                          {i & 1 ? n->maximum.x : n->minimum.x, i & 2 ? n->maximum.y : n->minimum.y,
                           i & 4 ? n->maximum.z : n->minimum.z},
                          {})
                .position;
    for (int i = 0; i < 8; ++i)
        for (const int bit : {1, 2, 4})
            if (ImVec2 q; !(i & bit) && screen_line(s, corner[std::size_t(i)], corner[std::size_t(i | bit)], origin, size, p, q))
                draw->AddLine(p, q, color, 2.f);
}
void draw_playback(const State &s, ImU32 color, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    const auto &t = tool();
    const int at = t.graph.follower(t.played);
    if (at < 0 || (!t.playing && t.time <= 0))
        return;
    const auto &plan = plan_of(t.played);
    if (!plan.playable)
        return;
    const auto &f = t.graph.followers[std::size_t(at)];
    const auto pose = path::pose_at_time(plan, t.time);
    const auto &document = s.editor.document();
    const auto *own = gt::entity(document, f.id);
    if (!own)
        return;
    draw_moved(s, *own, pose, color, draw, origin, size);
    if (type_of(f).children != "cars")
    {
        for (const auto id : f.children)
            if (const auto *e = gt::entity(document, id))
            {
                const auto *n = gt::node(id);
                const Vec3 rest = e->property("origin").empty() && n ? n->center : e->origin();
                draw_moved(s, *e, path::carried(pose, plan.rest, plan.rest_angles, rest, angles_of(*e)), color, draw, origin, size);
            }
        return;
    }
    double behind = 0;
    auto front = placement::entity_model(*own);
    for (int car = at; !t.graph.followers[std::size_t(car)].children.empty();)
    {
        car = t.graph.follower(t.graph.followers[std::size_t(car)].children.front());
        const auto &c = t.graph.followers[std::size_t(car)];
        const auto *e = gt::entity(document, c.id);
        if (!e)
            return;
        // Same rule as the map script: from the back of the car in front to the front of this one.
        const auto model = placement::entity_model(*e);
        const double set = path::number(c.properties, "rb_path_spacing").value_or(0);
        behind += set > 0 ? set : (model ? model->bounds_max[0] : 0.0) - (front ? front->bounds_min[0] : 0.0);
        if (pose.distance > behind)
            draw_moved(s, *e, path::pose_at_distance(plan, pose.distance - behind), color, draw, origin, size);
        front = model;
    }
}
bool viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &t = tool();
    if (!active() || s.flying || s.authoring != AuthoringMode::None)
    {
        t.mode = Mode::None;
        t.playing = false;
        return false;
    }
    gt::refresh(s);
    refresh_graph(s);
    const auto &g = t.graph;
    auto &tools = gt::tools();
    const int frame = ImGui::GetFrameCount();
    const auto sel = gt::selected_entity(s);
    const ImU32 line = IM_COL32(255, 196, 80, 170), hot = IM_COL32(255, 232, 150, 255), accent = IM_COL32(130, 230, 150, 255);

    // Tracks. The nearest one under the mouse is where Insert puts its node.
    struct Hit
    {
        int a{-1}, b{-1};
        Vec3 at{};
        double fraction{};
        float distance = ImGui::GetFontSize() * 1.2f;
    } nearest;
    const auto mouse = ImGui::GetIO().MousePos;
    for (std::size_t i = 0; i < g.nodes.size(); ++i)
        for (const int next : g.nodes[i].next)
        {
            const auto points = path::link_points(g, int(i), next);
            const bool chosen = g.nodes[i].id == sel || g.nodes[std::size_t(next)].id == sel;
            draw_track(s, points, chosen ? hot : line, chosen ? 2.5f : 1.5f, draw, origin, size);
            if (t.mode != Mode::Insert)
                continue;
            double total = 0, done = 0;
            for (std::size_t p = 1; p < points.size(); ++p)
                total += length(points[p] - points[p - 1]);
            for (std::size_t p = 1; p < points.size(); ++p)
            {
                const double step = length(points[p] - points[p - 1]);
                ImVec2 u, v;
                if (screen_line(s, points[p - 1], points[p], origin, size, u, v))
                {
                    const float dx = v.x - u.x, dy = v.y - u.y, l = dx * dx + dy * dy;
                    const float f = l > 0 ? std::clamp(((mouse.x - u.x) * dx + (mouse.y - u.y) * dy) / l, 0.f, 1.f) : 0.f;
                    const float d = std::hypot(mouse.x - u.x - dx * f, mouse.y - u.y - dy * f);
                    if (d < nearest.distance && total > 0)
                        nearest = {int(i), next, points[p - 1] + (points[p] - points[p - 1]) * f, (done + step * f) / total, d};
                }
                done += step;
            }
        }
    for (const auto &f : g.followers)
        for (const int first : f.first)
            draw_track(s, {f.origin, g.nodes[std::size_t(first)].origin}, f.id == sel ? hot : kit::with_alpha(line, .4f), 1.5f, draw,
                       origin, size);
    for (const auto &n : g.nodes)
        if (ImVec2 p; project(s.camera, n.origin, origin, size, p))
            draw->AddCircleFilled(p, ImGui::GetFontSize() * (n.id == sel ? .4f : .28f), n.id == sel ? hot : line);
    if (t.playing)
    {
        t.time += ImGui::GetIO().DeltaTime;
        const auto &plan = plan_of(t.played); // an entity that is gone has an empty plan
        if (!plan.playable)
            t.playing = false;
        else if (t.time > plan.duration)
        {
            if (plan.loop_start && plan.duration > *plan.loop_start)
                t.time = *plan.loop_start + std::fmod(t.time - *plan.loop_start, plan.duration - *plan.loop_start);
            else
            {
                t.time = plan.duration;
                t.playing = false;
            }
        }
    }
    draw_playback(s, accent, draw, origin, size);

    const bool escape = !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (escape && (t.mode != Mode::None || tools.pick != gt::Pick::None))
    {
        t.mode = Mode::None;
        tools.pick = gt::Pick::None;
        s.status.clear();
        tools.owned_frame = frame;
        return true;
    }
    const bool click = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (tools.pick == gt::Pick::Link)
    {
        // A link picked from the Links list: to a node it extends the path, to an object it carries it.
        if (!hovered)
            return true;
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const int hit = gt::pick_node(s, ray, origin, size);
        const auto target = hit >= 0 ? tools.nodes[std::size_t(hit)].id : ObjectId{};
        if (target && target != tools.pick_source)
            gt::mark(s, tools.nodes[std::size_t(hit)], draw, origin, size, hot);
        if (!click)
            return true;
        const auto source = tools.pick_source;
        tools.pick = gt::Pick::None;
        tools.owned_frame = frame;
        s.status.clear();
        if (!target || target == source)
            return true;
        const int from = g.node(source), to = g.node(target), mover = g.follower(source);
        const auto type = mover >= 0 ? &type_of(g.followers[std::size_t(mover)]) : nullptr;
        change(s, [&](Document &d) {
            const auto *e = gt::entity(std::as_const(d), target);
            if (from >= 0 && to >= 0 && g.nodes[std::size_t(from)].type == g.nodes[std::size_t(to)].type)
                link_nodes(d, source, target);
            else if (type && to < 0 && e &&
                     (type->children == "links" ||
                      (type->children == "parents" && std::find(type->child_classes.begin(), type->child_classes.end(),
                                                                e->property("classname")) != type->child_classes.end())))
                attach(d, source, target, *type);
            else
                add_guid_link(d, source, target);
            return true;
        });
        return true;
    }
    if (t.mode == Mode::None || !hovered)
        return false;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (t.mode == Mode::Insert)
    {
        if (nearest.a >= 0)
            if (ImVec2 p; project(s.camera, nearest.at, origin, size, p))
                draw->AddCircle(p, ImGui::GetFontSize() * .5f, hot, 0, 2.5f);
        if (click)
        {
            tools.owned_frame = frame;
            if (nearest.a >= 0)
            {
                t.mode = Mode::None;
                s.status.clear();
                insert_node(s, nearest.a, nearest.b, nearest.at, nearest.fraction);
            }
        }
        return true;
    }

    // Draw. The node type is the one of the path being continued, of the follower, or of the picked kind.
    const int last = t.last ? g.node(t.last) : -1, mover = t.follower ? g.follower(t.follower) : -1;
    const auto *starting = t.follower ? gt::entity(s.editor.document(), t.follower) : nullptr;
    const auto *kind = picked_kind();
    const int type = last >= 0 ? g.nodes[std::size_t(last)].type
                     : mover >= 0 ? type_of(g.followers[std::size_t(mover)]).node
                     : kind ? kind->node
                            : -1;
    if (type < 0 || (t.last && last < 0) || (t.follower && !starting))
    {
        t.mode = Mode::None;
        return false;
    }
    const std::optional<Vec3> before = last >= 0    ? std::optional(g.nodes[std::size_t(last)].origin)
                                       : starting   ? std::optional(starting->origin())
                                                    : std::nullopt;
    int join = -1;
    float reach = ImGui::GetFontSize() * .8f;
    for (std::size_t i = 0; i < g.nodes.size(); ++i)
        if (ImVec2 p; g.nodes[i].type == type && int(i) != last && project(s.camera, g.nodes[i].origin, origin, size, p))
            if (const float d = std::hypot(p.x - mouse.x, p.y - mouse.y); d < reach)
                reach = d, join = int(i);
    Vec3 at{};
    if (join >= 0)
        at = g.nodes[std::size_t(join)].origin;
    else if (t.keep_height && before)
    {
        if (!work_plane_point(s, ray, before->z, at))
            return true;
    }
    else
    {
        const auto surface = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        at = surface.position;
        if (!surface.id && !work_plane_point(s, ray, before ? before->z : 0, at))
            return true;
    }
    if (before)
        draw_track(s, {*before, at}, hot, 2.f, draw, origin, size);
    if (ImVec2 p; project(s.camera, at, origin, size, p))
        draw->AddCircle(p, ImGui::GetFontSize() * (join >= 0 ? .8f : .4f), hot, 0, 2.5f);
    if (!click)
        return true;
    tools.owned_frame = frame;
    ObjectId placed = join >= 0 ? g.nodes[std::size_t(join)].id : ObjectId{};
    // Nodes carry the angles the mover has there, so a new path does not turn it.
    const Vec3 angles = last >= 0    ? g.nodes[std::size_t(last)].angles
                        : starting ? angles_of(*starting)
                                     : Vec3{};
    const auto from = t.last, starts = t.follower;
    const bool ok = change(s, [&](Document &d) {
        if (!placed)
            placed = add_node(d, type, at, angles);
        if (!placed)
            return false;
        if (from)
            link_nodes(d, from, placed);
        else if (starts)
            add_guid_link(d, starts, placed);
        return from || starts || join < 0;
    });
    if (join >= 0 && (from || starts))
    {
        t.mode = Mode::None;
        s.status.clear();
    }
    else if (ok || join >= 0)
    {
        t.last = placed;
        t.follower = 0;
    }
    if (placed && (ok || join >= 0))
        gt::select(s, placed);
    return true;
}
} // namespace path_tools
