#include "formats/map_guard_duty.hpp"
#include "formats/map_npc_authoring.hpp"
#include "foundation/core.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
namespace rsr::map::duty
{
namespace
{
struct Words
{
    std::string post, point, name, next, owner;
    std::vector<std::string> soldier_names, soldier_squads;
};
const Words &words()
{
    static const Words value = [] {
        Words w;
        const auto *root = rb_profile_json("rebuild/guard-duty.json");
        if (!root || rb_profile::text(*root, "schema") != "resource-guard-duty-v1")
            return w;
        for (const auto &[key, out] : {std::pair{"post", &w.post}, {"point", &w.point}, {"name", &w.name},
                                       {"next", &w.next}, {"owner", &w.owner}})
            *out = std::string(rb_profile::text(*root, key));
        for (const auto &[key, out] : {std::pair{"soldier_names", &w.soldier_names}, {"soldier_squads", &w.soldier_squads}})
            for (const auto &name : rb_profile::strings(rb_profile::member(root, key)))
                out->emplace_back(name);
        return w;
    }();
    return value;
}
bool placed_as(const Entity &e, const std::string &cls)
{
    if (cls.empty())
        return false;
    const auto editor_class = e.property("editorclass");
    return (editor_class.empty() ? e.property("classname") : editor_class) == cls;
}
Entity *entity(Document &d, ObjectId id)
{
    const auto at = std::find_if(d.entities.begin(), d.entities.end(), [&](const Entity &e) { return e.id == id; });
    return at == d.entities.end() ? nullptr : &*at;
}
void put(Entity &e, const std::string &key, const std::string &value)
{
    if (value.empty())
        std::erase_if(e.properties, [&](const auto &p) { return p.first == key; });
    else
        e.set_property(key, value);
}
std::string name_of(Document &d, ObjectId id)
{
    auto *e = entity(d, id);
    if (!e)
        return {};
    if (auto own = e->property(words().name); !own.empty())
        return own;
    std::set<std::string> used;
    for (const auto &x : d.entities)
        used.insert(rsr::lower(x.property(words().name)));
    const auto editor_class = e->property("editorclass");
    const auto base = (editor_class.empty() ? e->property("classname") : editor_class) + "_" + std::to_string(id);
    auto name = base;
    for (int n = 2; used.contains(name); ++n)
        name = base + "_" + std::to_string(n);
    e->set_property(words().name, name);
    return name;
}
ObjectId add(Document &d, const std::string &cls, Vec3 at, double yaw, std::string &error)
{
    if (cls.empty() || d.next_id > max_object_id)
    {
        error = cls.empty() ? "guard-duty.json is missing next to the program" : "The map has no room for another object";
        return 0;
    }
    NpcPointDraft draft;
    draft.classname = cls;
    draft.targetname.clear();
    draft.origin = at;
    draft.angles = {0, yaw, 0};
    draft.fields = npc_point_defaults(cls, at);
    Entity e;
    if (!encode_npc_point(draft, d.next_id, e, error))
        return 0;
    d.entities.push_back(std::move(e));
    return d.next_id++;
}
// The points in document order and which one each names. The first point of a name counts, as in the plugin.
struct Links
{
    std::vector<const Entity *> points;
    std::vector<std::optional<std::size_t>> next;
};
Links links_of(const Document &d)
{
    Links out;
    std::unordered_map<std::string, std::size_t> named;
    for (const auto &e : d.entities)
        if (placed_as(e, words().point))
        {
            if (auto name = rsr::lower(e.property(words().name)); !name.empty())
                named.emplace(std::move(name), out.points.size());
            out.points.push_back(&e);
        }
    out.next.resize(out.points.size());
    for (std::size_t i = 0; i < out.points.size(); ++i)
        if (const auto to = named.find(rsr::lower(out.points[i]->property(words().next))); to != named.end())
            out.next[i] = to->second;
    return out;
}
}
std::optional<Layout::Place> Layout::find(ObjectId point) const
{
    for (std::size_t p = 0; p < paths.size(); ++p)
        for (std::size_t i = 0; i < paths[p].ids.size(); ++i)
            if (paths[p].ids[i] == point)
                return Place{p, i};
    return std::nullopt;
}
const Post *Layout::post(ObjectId id) const
{
    const auto at = std::find_if(posts.begin(), posts.end(), [&](const Post &p) { return p.id == id; });
    return at == posts.end() ? nullptr : &*at;
}
Layout read(const Document &document)
{
    Layout out;
    for (const auto &e : document.entities)
        if (placed_as(e, words().post))
        {
            std::istringstream angles(e.property("angles"));
            angles.imbue(std::locale::classic());
            double pitch = 0, yaw = 0;
            angles >> pitch >> yaw;
            out.posts.push_back({e.id, e.origin(), yaw, e.property(words().owner)});
        }
    const auto links = links_of(document);
    std::vector<char> linked(links.points.size()), used(links.points.size());
    for (std::size_t i = 0; i < links.next.size(); ++i)
        if (links.next[i] && *links.next[i] != i)
            linked[*links.next[i]] = 1;
    const auto follow = [&](std::size_t first) {
        Path path;
        std::map<std::size_t, std::size_t> place;
        for (std::optional<std::size_t> at = first; at; at = links.next[*at])
        {
            if (const auto seen = place.find(*at); seen != place.end())
            {
                if (seen->second + 1 != path.ids.size())
                    path.loop = seen->second;
                break;
            }
            place.emplace(*at, path.ids.size());
            used[*at] = 1;
            const auto &e = *links.points[*at];
            path.ids.push_back(e.id);
            path.points.push_back(e.origin());
            if (path.owner.empty())
                path.owner = e.property(words().owner);
        }
        out.paths.push_back(std::move(path));
    };
    for (std::size_t i = 0; i < links.points.size(); ++i)
        if (!linked[i])
            follow(i);
    for (std::size_t i = 0; i < links.points.size(); ++i)
        if (!used[i])
            follow(i);
    return out;
}
bool is_soldier(const Entity &e)
{
    return npc_actor_class(e.property("classname")) || npc_actor_class(e.property("spawnclass"));
}
std::vector<Owner> owners(const Document &document)
{
    std::vector<Owner> out;
    for (const bool squad : {false, true})
        for (const auto &e : document.entities)
        {
            if (!is_soldier(e))
                continue;
            for (const auto &key : squad ? words().soldier_squads : words().soldier_names)
            {
                const auto name = e.property(key);
                if (name.empty())
                    continue;
                const auto known = std::find_if(out.begin(), out.end(), [&](const Owner &o) {
                    return o.squad == squad && rsr::lower(o.name) == rsr::lower(name);
                });
                if (known == out.end())
                    out.push_back({name, squad, {e.id}});
                else if (known->men.back() != e.id)
                    known->men.push_back(e.id);
                if (!squad)
                    break; // 1 row for a soldier with 2 names
            }
        }
    return out;
}
std::vector<ObjectId> needs_plugin(const Document &document)
{
    std::set<std::string> walked;
    for (const auto &e : document.entities)
        if (is_soldier(e))
            walked.insert(rsr::lower(e.property(words().next)));
    walked.erase("");
    const auto layout = read(document);
    std::vector<ObjectId> out;
    for (const auto &post : layout.posts)
        out.push_back(post.id);
    std::unordered_map<ObjectId, std::string> names;
    for (const auto &e : document.entities)
        names[e.id] = rsr::lower(e.property(words().name));
    for (const auto &path : layout.paths)
        if (std::none_of(path.ids.begin(), path.ids.end(), [&](ObjectId id) { return walked.contains(names[id]); }))
            out.push_back(path.ids.front());
    return out;
}
ObjectId add_post(Document &document, Vec3 at, double yaw, std::string &error)
{
    return add(document, words().post, at, yaw, error);
}
ObjectId add_point(Document &document, Vec3 at, ObjectId after, std::string &error)
{
    const auto *from = after ? entity(document, after) : nullptr;
    if (after && (!from || !placed_as(*from, words().point)))
    {
        error = "The patrol point is gone";
        return 0;
    }
    const auto next = from ? from->property(words().next) : std::string();
    const auto made = add(document, words().point, at, 0, error);
    if (!made)
        return 0;
    const auto name = name_of(document, made);
    put(*entity(document, made), words().next, next);
    if (after)
        put(*entity(document, after), words().next, name);
    return made;
}
bool link(Document &document, ObjectId from, ObjectId to)
{
    const auto *source = entity(document, from), *target = to ? entity(document, to) : nullptr;
    if (!source || !placed_as(*source, words().point) || (to && (!target || !placed_as(*target, words().point) || to == from)))
        return false;
    const auto name = to ? name_of(document, to) : std::string();
    put(*entity(document, from), words().next, name);
    return true;
}
bool reverse(Document &document, ObjectId point)
{
    const auto layout = read(document);
    const auto place = layout.find(point);
    if (!place)
        return false;
    const auto &path = layout.paths[place->path];
    // The way into a ring cannot be walked the other way round.
    if (path.ids.size() < 2 || (path.loop && *path.loop))
        return false;
    for (std::size_t i = path.ids.size(); i-- > 0;)
        link(document, path.ids[i], i ? path.ids[i - 1] : path.loop ? path.ids.back() : ObjectId{});
    return true;
}
std::vector<Entity> relinked(const Document &document, const std::function<bool(ObjectId)> &gone)
{
    const auto links = links_of(document);
    if (std::none_of(links.points.begin(), links.points.end(), [&](const Entity *e) { return gone(e->id); }))
        return {};
    std::map<ObjectId, Entity> changed;
    const auto of = [&](const Entity &e) -> Entity & { return changed.try_emplace(e.id, e).first->second; };
    for (std::size_t i = 0; i < links.points.size(); ++i)
    {
        const auto &from = *links.points[i];
        if (gone(from.id) || !links.next[i] || !gone(links.points[*links.next[i]]->id))
            continue;
        auto at = links.next[i];
        std::set<std::size_t> seen;
        while (at && gone(links.points[*at]->id) && seen.insert(*at).second)
            at = links.next[*at];
        const bool leads = at && *at != i && !gone(links.points[*at]->id);
        put(of(from), words().next, leads ? links.points[*at]->property(words().name) : std::string());
    }
    std::unordered_map<ObjectId, const Entity *> by_id;
    for (const auto *e : links.points)
        by_id[e->id] = e;
    for (const auto &path : read(document).paths)
        if (!path.owner.empty() && std::any_of(path.ids.begin(), path.ids.end(), gone))
            if (const auto stays = std::find_if_not(path.ids.begin(), path.ids.end(), gone); stays != path.ids.end())
                put(of(*by_id.at(*stays)), words().owner, path.owner);
    std::vector<Entity> out;
    for (auto &[id, e] : changed)
        out.push_back(std::move(e));
    return out;
}
bool set_owner(Document &document, ObjectId id, const std::string &owner)
{
    const auto layout = read(document);
    if (layout.post(id))
    {
        put(*entity(document, id), words().owner, owner);
        return true;
    }
    const auto place = layout.find(id);
    if (!place)
        return false;
    // Only the first point keeps it, so 2 points of 1 path never name different ones.
    const auto &path = layout.paths[place->path];
    for (const auto point : path.ids)
        put(*entity(document, point), words().owner, point == path.ids.front() ? owner : std::string());
    return true;
}
std::string soldier_name(Document &document, ObjectId soldier)
{
    const auto *e = entity(document, soldier);
    return e && is_soldier(*e) ? name_of(document, soldier) : std::string();
}
}
