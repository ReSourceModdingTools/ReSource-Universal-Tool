// Paths section of the reference map (see the header). What is shown comes from reference-paths.json.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_paths.hpp"
#include "map_reference_world.hpp"

#include "formats/asset_locator.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_path_eval.hpp"
#include "formats/map_trigger_designer.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rpak.hpp"
#include "foundation/core.hpp"
#include "foundation/rb_profile.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace rsr::map
{
namespace
{
struct BoxSpec
{
    Vec3 low{}, high{};
    std::size_t wall{};
};
struct ObjectSpec
{
    std::string name, classname, note;
    Vec3 at{};
    std::vector<std::string> links;
    std::vector<std::pair<std::string, std::string>> fields;
    std::vector<BoxSpec> boxes; // makes it a brush entity; relative to `at`
    bool carrier{};             // invisible mover: takes the carrier keys of path-followers.json
    bool settings{};            // an NPC: takes AI settings of its class whose model the game loads
};
struct ExhibitSpec
{
    std::string name, note;
    double width{}, depth{};
    std::vector<BoxSpec> boxes; // fixed world brushes, relative to the centre
    std::vector<ObjectSpec> objects;
};
struct Profile
{
    std::string error, section;
    std::vector<double> prop_radii; // in order of preference
    double prop_height{};
    std::vector<ExhibitSpec> exhibits;
};
Vec3 read_point(const rapidjson::Value &v, const char *key)
{
    const auto *a = rb_profile::member(&v, key);
    if (!a || !a->IsArray() || a->Size() != 3 || !(*a)[0].IsNumber() || !(*a)[1].IsNumber() || !(*a)[2].IsNumber())
        throw std::runtime_error(std::string("reference-paths.json: ") + key + " needs 3 numbers");
    return {(*a)[0].GetDouble(), (*a)[1].GetDouble(), (*a)[2].GetDouble()};
}
bool read_flag(const rapidjson::Value &v, const char *key)
{
    const auto *m = rb_profile::member(&v, key);
    return m && m->IsBool() && m->GetBool();
}
std::vector<BoxSpec> read_boxes(const rapidjson::Value &v)
{
    std::vector<BoxSpec> out;
    if (const auto *boxes = rb_profile::member(&v, "boxes"); boxes && boxes->IsArray())
        for (const auto &b : boxes->GetArray())
            out.push_back({read_point(b, "low"), read_point(b, "high"), std::size_t(rb_profile::real(b, "wall", 0))});
    return out;
}
// Tightens the route of a mover until its stops are 1 moving body and room to walk past apart, and sizes the exhibit
// from everything that stands in it or sweeps through it.
void lay_out(ExhibitSpec &spec, double prop_radius)
{
    struct Body
    {
        Vec3 low, high;
        void add(Vec3 a, Vec3 b)
        {
            low = {std::min(low.x, a.x), std::min(low.y, a.y), 0}, high = {std::max(high.x, b.x), std::max(high.y, b.y), 0};
        }
    };
    const auto field = [](const ObjectSpec &o, std::string_view key) {
        for (const auto &[name, value] : o.fields)
            if (name == key)
                return value;
        return std::string();
    };
    const auto find = [&](const std::string &name) -> ObjectSpec * {
        for (auto &o : spec.objects)
            if (o.name == name)
                return &o;
        return nullptr;
    };
    // A stop is what the path catalog knows as a node class.
    const auto is_stop = [&](const ObjectSpec &o) {
        Entity e;
        e.properties = {{"classname", o.classname}};
        for (const auto &f : o.fields)
            e.properties.push_back(f);
        return path::node_type_of(e) >= 0;
    };
    const auto own = [&](const ObjectSpec &o) {
        Body body;
        if (!field(o, "model").empty())
            body.add({-prop_radius, -prop_radius, 0}, {prop_radius, prop_radius, 0});
        for (const auto &b : o.boxes)
            body.add(b.low, b.high);
        return body;
    };
    struct Mover
    {
        ObjectSpec *object;
        Body body;
        std::vector<ObjectSpec *> stops;
    };
    std::vector<Mover> movers;
    std::set<const ObjectSpec *> carried;
    for (auto &o : spec.objects)
    {
        if (!o.classname.starts_with("script_mover") || is_stop(o))
            continue;
        // One that links to another mover is a car behind it, part of what the first one carries.
        if (std::any_of(o.links.begin(), o.links.end(), [&](const auto &link) {
                const auto *to = find(link);
                return to && to->classname.starts_with("script_mover") && !is_stop(*to);
            }))
            continue;
        Mover m{&o, own(o), {}};
        // Everything that moves with it: what it links to, and the cars that link to it.
        std::vector<ObjectSpec *> open;
        std::set<const ObjectSpec *> seen{&o};
        const auto visit = [&](ObjectSpec *to) {
            if (to && seen.insert(to).second)
                open.push_back(to);
        };
        for (const auto &to : o.links)
            visit(find(to));
        for (std::size_t n = 0; n < spec.objects.size(); ++n)
            for (auto &other : spec.objects)
                if (!is_stop(other) && other.classname != "trigger" &&
                    std::any_of(other.links.begin(), other.links.end(), [&](const auto &l) {
                        const auto *to = find(l);
                        return to && !is_stop(*to) && seen.contains(to);
                    }) && seen.insert(&other).second)
                {
                    const auto part = own(other);
                    const auto offset = other.at - o.at;
                    m.body.add(offset + part.low, offset + part.high);
                    carried.insert(&other);
                }
        while (!open.empty())
        {
            auto *at = open.back();
            open.pop_back();
            if (is_stop(*at))
            {
                m.stops.push_back(at);
                for (const auto &to : at->links)
                    visit(find(to));
            }
            else if (at->classname != "trigger")
            {
                const auto part = own(*at);
                const auto offset = at->at - o.at;
                m.body.add(offset + part.low, offset + part.high);
                carried.insert(at);
            }
        }
        if (!field(o, "rotate_forever_speed").empty()) // what turns sweeps a circle
        {
            const auto &b = m.body;
            const double reach = std::hypot(std::max(-b.low.x, b.high.x), std::max(-b.low.y, b.high.y));
            m.body.add({-reach, -reach, 0}, {reach, reach, 0});
        }
        movers.push_back(std::move(m));
    }
    for (auto &m : movers)
    {
        if (carried.contains(m.object))
            continue;
        const double body = std::max(m.body.high.x - m.body.low.x, m.body.high.y - m.body.low.y);
        double scale = 0;
        for (std::size_t a = 0; a < m.stops.size(); ++a)
            for (std::size_t b = 0; b < a; ++b)
                if (const auto run = m.stops[a]->at - m.stops[b]->at; run.x != 0 || run.y != 0)
                    scale = std::max(scale, (body + reference_passage()) / std::hypot(run.x, run.y));
        if (!(scale > 0))
            continue; // it goes up and down, or turns in place
        const auto start = m.object->at;
        const auto tight = [&](Vec3 v) { return Vec3{std::round(v.x * scale), std::round(v.y * scale), v.z}; };
        const auto moved = tight(start) - start;
        for (auto *stop : m.stops)
            stop->at = tight(stop->at);
        m.object->at = m.object->at + moved;
        for (auto &o : spec.objects)
            if (carried.contains(&o))
                o.at = o.at + moved;
    }
    Body all;
    for (const auto &b : spec.boxes)
        all.add(b.low, b.high);
    for (const auto &o : spec.objects)
    {
        const auto body = own(o);
        all.add(o.at + body.low, o.at + body.high);
    }
    for (const auto &m : movers)
    {
        // A train bends along its track, so each stop is passed by 1 vehicle at a time.
        const auto body = m.stops.size() > 2 ? own(*m.object) : m.body;
        all.add(m.object->at + m.body.low, m.object->at + m.body.high);
        for (const auto *stop : m.stops)
            all.add(stop->at + body.low, stop->at + body.high);
        if (m.stops.size() > 2)
            for (const auto &to : m.object->links)
                if (const auto *part = find(to); part && !is_stop(*part) && part->classname != "trigger")
                    for (const auto *stop : m.stops)
                        all.add(stop->at + own(*part).low, stop->at + own(*part).high);
    }
    spec.width = 2 * std::max(-all.low.x, all.high.x);
    spec.depth = 2 * std::max(-all.low.y, all.high.y);
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        try
        {
            using rb_profile::member;
            using rb_profile::text;
            const auto *root = rb_profile_json("rebuild/reference-paths.json");
            if (!root || text(*root, "schema") != "resource-reference-paths-v1")
                throw std::runtime_error("foundation/profiles/rebuild/reference-paths.json is missing or has another schema");
            p.section = text(*root, "section");
            p.prop_height = rb_profile::real(*root, "prop_height", 0);
            if (const auto *radii = member(root, "prop_radii"); radii && radii->IsArray())
                for (const auto &r : radii->GetArray())
                    if (r.IsNumber())
                        p.prop_radii.push_back(r.GetDouble());
            const auto *exhibits = member(root, "exhibits");
            if (!exhibits || !exhibits->IsArray())
                throw std::runtime_error("reference-paths.json has no exhibits");
            for (const auto &x : exhibits->GetArray())
            {
                ExhibitSpec e;
                e.name = text(x, "name");
                e.note = text(x, "note");
                e.boxes = read_boxes(x);
                if (const auto *objects = member(&x, "objects"); objects && objects->IsArray())
                    for (const auto &o : objects->GetArray())
                    {
                        ObjectSpec s;
                        s.name = text(o, "name");
                        s.classname = text(o, "class");
                        s.note = text(o, "note");
                        s.at = read_point(o, "at");
                        s.links = rb_profile::strings(member(&o, "links"));
                        s.boxes = read_boxes(o);
                        s.carrier = read_flag(o, "carrier");
                        s.settings = read_flag(o, "settings");
                        if (const auto *f = member(&o, "fields"); f && f->IsObject())
                            for (const auto &m : f->GetObject())
                                s.fields.emplace_back(m.name.GetString(), std::string(text(m.value)));
                        e.objects.push_back(std::move(s));
                    }
                double prop_radius = 0;
                for (const auto radius : p.prop_radii)
                    prop_radius = std::max(prop_radius, radius);
                lay_out(e, prop_radius);
                p.exhibits.push_back(std::move(e));
            }
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return loaded;
}
std::string point_text(Vec3 v)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << v.x << ' ' << v.y << ' ' << v.z;
    return out.str();
}
bool ready()
{
    std::string why;
    const auto index = installed_asset_index(&why);
    return npc_game_data() && (index || !why.empty()) && reference_world_materials_ready();
}
bool has_collision(const std::string &model)
{
    const auto package = npc_asset_package(model);
    if (package.empty())
        return false;
    try
    {
        const auto pkg = open_rpak_metadata(package);
        for (const auto &asset : pkg.assets)
            if (asset.type == "mdl_" && rsr::lower(asset.name) == rsr::lower(model))
            {
                const auto data = model_metadata(pkg, asset);
                return data.collision && !data.collision->triangles.empty();
            }
    }
    catch (const std::exception &)
    {
    }
    return false;
}
// A prop of the installed game that things can stand on or push.
const std::string &solid_prop()
{
    static std::string found;
    if (found.empty())
        for (const double radius : profile().prop_radii)
            if (const auto prop = reference_world_prop(radius, profile().prop_height);
                !prop.name.empty() && has_collision(prop.name))
            {
                found = prop.name;
                break;
            }
    return found;
}
const NpcSettingsInfo *settings_of(const NpcGameData &data, const std::string &classname)
{
    const NpcSettingsInfo *best = nullptr;
    for (const auto &s : data.settings)
        if (s.classname == classname && !s.model.empty() && npc_asset_loaded(s.model) && (!best || s.name == classname))
            best = &s;
    return best;
}
// Objects this installation cannot show, because the game loads no model for their class.
bool left_out(const ObjectSpec &o)
{
    if (!o.settings)
        return false;
    const auto data = npc_game_data();
    return !data || !settings_of(*data, o.classname);
}
void make(Editor &editor, const ExhibitSpec &spec, Vec3 origin)
{
    std::string error;
    const Vec3 centre = origin + Vec3{spec.width / 2, spec.depth / 2, 0};
    std::map<std::string, ObjectId> ids;
    std::vector<std::pair<ObjectId, std::string>> notes;
    const auto fail = [&](const std::string &why) { throw std::runtime_error(why.empty() ? "the editor refused it" : why); };
    const auto brush = [&](Document &d, const BoxSpec &b, Vec3 at) {
        const auto material = reference_world_wall(b.wall);
        if (material.empty())
            fail("no game material for the brushes");
        return make_box(d.next_id++, at + b.low, at + b.high, material);
    };
    // Triggers first: their tool writes its own document.
    for (const auto &o : spec.objects)
        if (o.classname == "trigger")
        {
            TriggerDraft draft;
            if (o.boxes.size() != 1 || !make_trigger_template("touch-reusable", draft, error))
                fail(o.name + ": " + (error.empty() ? "a trigger needs 1 box" : error));
            draft.label = o.name;
            draft.minimum = centre + o.at + o.boxes.front().low;
            draft.maximum = centre + o.at + o.boxes.front().high;
            ObjectId id{};
            if (!place_trigger_draft(editor, draft, id, error))
                fail(o.name + ": " + error);
            ids[o.name] = id;
            notes.emplace_back(id, o.note);
        }
    Document next = editor.document();
    const auto entity = [&](ObjectId id) -> Entity & {
        const auto it = std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == id; });
        if (it == next.entities.end())
            fail("an object of the exhibit is gone");
        return *it;
    };
    if (!spec.boxes.empty())
    {
        const auto world = std::find_if(next.entities.begin(), next.entities.end(),
                                        [](const Entity &e) { return e.property("classname") == "worldspawn"; });
        if (world == next.entities.end())
            fail("the map has no worldspawn");
        for (const auto &b : spec.boxes)
            world->brushes.push_back(brush(next, b, centre));
    }
    for (const auto &o : spec.objects)
    {
        if (ids.contains(o.name) || left_out(o))
            continue;
        Entity e;
        e.id = next.next_id++;
        e.properties = {{"classname", o.classname}, {"origin", point_text(centre + o.at)}, {"angles", "0 0 0"}};
        if (o.carrier)
            for (const auto &[key, value] : path::catalog().carrier)
                e.set_property(key, value);
        for (const auto &[key, value] : o.fields)
        {
            e.set_property(key, value == "@prop" ? solid_prop() : value);
            if (e.property(key).empty())
                fail(o.name + ": no installed small prop with collision was found");
        }
        if (o.settings)
        {
            const auto data = npc_game_data();
            const auto &s = *settings_of(*data, o.classname);
            e.set_property("leveled_aisettings", s.name); // read by the game when the NPC spawns
            e.set_property("aisettings", s.name);         // read by the ReBuild preview
        }
        for (const auto &b : o.boxes)
            e.brushes.push_back(brush(next, b, centre + o.at));
        ids[o.name] = e.id;
        notes.emplace_back(e.id, o.note);
        next.entities.push_back(std::move(e));
    }
    std::set<std::string> guids;
    for (const auto &e : next.entities)
        if (auto guid = e.property("link_guid"); !guid.empty())
            guids.insert(rsr::lower(guid));
    for (const auto &[name, id] : ids)
    {
        auto &e = entity(id);
        e.set_property("targetname", name);
        for (std::uint64_t n = id; e.property("link_guid").empty(); ++n)
        {
            char text[17];
            const std::string guid(text, std::to_chars(text, text + sizeof text, n, 16).ptr);
            if (guids.insert(guid).second)
                e.set_property("link_guid", guid);
        }
    }
    for (const auto &o : spec.objects)
    {
        const auto own = ids.find(o.name);
        if (own == ids.end())
            continue;
        int slot = 0;
        for (const auto &to : o.links)
        {
            const auto target = ids.find(to);
            if (target == ids.end())
                fail(o.name + " links to " + to + ", which is not in the exhibit");
            const int type = path::node_type_of(entity(own->second));
            if (type >= 0 && path::catalog().nodes[std::size_t(type)].by_target)
                entity(own->second).set_property("target", to);
            else
                entity(own->second).set_property("link_to_guid_" + std::to_string(slot++),
                                                 entity(target->second).property("link_guid"));
        }
    }
    // The Paths tool writes these when it makes a mover; the exhibit only names what it changes.
    for (const auto &follower : path::build_path_graph(next).followers)
        if (follower.lead < 0 && std::any_of(ids.begin(), ids.end(), [&](const auto &i) { return i.second == follower.id; }))
            for (const auto &[key, value] : path::catalog().followers[std::size_t(follower.type)].write)
                if (auto &e = entity(follower.id); e.property(key).empty())
                    e.set_property(key, value);
    for (const auto &[id, text] : notes)
    {
        Annotation a;
        a.id = next_annotation_id(next.annotations);
        a.target = id;
        a.text = text;
        object_anchor(entity(id), a.position);
        next.annotations.push_back(std::move(a));
    }
    if (!editor.apply_document(std::move(next), error))
        fail(error);
}
bool author(Editor &editor, const ExhibitSpec &spec, Vec3 origin, std::string &error)
{
    const Document before = editor.document();
    try
    {
        make(editor, spec, origin);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        // Nothing half made stays in the map.
        std::string ignored;
        auto restored = before;
        restored.next_id = editor.document().next_id;
        editor.apply_document(std::move(restored), ignored);
        return false;
    }
}
} // namespace

std::vector<ReferenceExhibit> reference_path_exhibits()
{
    std::vector<ReferenceExhibit> out;
    const auto &p = profile();
    for (const auto &spec : p.exhibits)
        out.push_back({spec.name, p.section, spec.note, spec.width, spec.depth, ready,
                       [&spec](Editor &editor, Vec3 origin, std::string &error) { return author(editor, spec, origin, error); }});
    return out;
}
std::vector<std::string> reference_path_check(const Document &document)
{
    const auto &p = profile();
    if (!p.error.empty())
        return {p.error};
    if (!path::catalog().ready())
        return {"foundation/profiles/rebuild/path-followers.json is missing or damaged"};
    std::vector<std::string> out;
    std::map<std::string, const Entity *> named;
    std::set<ObjectId> noted;
    for (const auto &e : document.entities)
        if (auto name = e.property("targetname"); !name.empty())
            named[std::move(name)] = &e;
    for (const auto &a : document.annotations)
        if (a.target && !a.text.empty())
            noted.insert(a.target);
    const auto graph = path::build_path_graph(document);
    std::set<std::size_t> shown;
    for (const auto &spec : p.exhibits)
        for (const auto &o : spec.objects)
        {
            const auto label = spec.name + ", " + o.name + ": ";
            const auto it = named.find(o.name);
            if (it == named.end())
            {
                if (!left_out(o))
                    out.push_back(label + "missing from the map");
                continue;
            }
            const auto &e = *it->second;
            if (!noted.contains(e.id))
                out.push_back(label + "has no developer note");
            if (o.classname != "trigger" && !o.boxes.empty() && e.brushes.size() != o.boxes.size())
                out.push_back(label + "lost its brushes");
            for (const auto &to : o.links)
            {
                const auto target = named.find(to);
                const auto guid = target == named.end() ? std::string() : target->second->property("link_guid");
                if (e.property("target") != to &&
                    (guid.empty() || std::none_of(e.properties.begin(), e.properties.end(), [&](const auto &f) {
                         return f.first.starts_with("link_to_guid_") && f.second == guid;
                     })))
                    out.push_back(label + "is not linked to " + to);
            }
            const int follower = graph.follower(e.id);
            if (follower < 0)
            {
                if (o.carrier)
                    out.push_back(label + "moves nothing");
                continue;
            }
            shown.insert(std::size_t(graph.followers[std::size_t(follower)].type));
            if (const auto &me = graph.followers[std::size_t(follower)]; me.lead < 0)
                for (const auto &[key, value] : path::catalog().followers[std::size_t(me.type)].write)
                    if (e.property(key).empty())
                        out.push_back(label + "misses " + key + ", which the Paths tool writes");
            for (const auto &issue : path::plan_path(graph, follower).issues)
                if (issue.error)
                    out.push_back(label + issue.text);
        }
    const auto &types = path::catalog().followers;
    for (std::size_t i = 0; i < types.size(); ++i)
        if (!shown.contains(i) && types[i].untested.empty())
            out.push_back("Paths: no exhibit shows a " + types[i].label);
    return out;
}
} // namespace rsr::map
