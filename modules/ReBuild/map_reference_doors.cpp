#include "map_reference_exhibits.hpp"
#include "map_reference_doors.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/asset_locator.hpp"
#include "formats/map_annotations.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_zipline_gameplay.hpp"
#include "formats/model_metadata.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

namespace rsr::map
{
namespace
{
constexpr const char *profile_name = "rebuild/reference-doors.json";

struct Box
{
    Vec3 lo, hi;
    double x() const { return hi.x - lo.x; }
    double y() const { return hi.y - lo.y; }
    double z() const { return hi.z - lo.z; }
};
Box moved(Box b, Vec3 by) { return {b.lo + by, b.hi + by}; }
Box joined(const Box &a, const Box &b)
{
    return {{std::min(a.lo.x, b.lo.x), std::min(a.lo.y, b.lo.y), std::min(a.lo.z, b.lo.z)},
            {std::max(a.hi.x, b.hi.x), std::max(a.hi.y, b.hi.y), std::max(a.hi.z, b.hi.z)}};
}
Box turned(const Box &b, double yaw)
{
    const double r = yaw * std::acos(-1.0) / 180, c = std::cos(r), s = std::sin(r);
    std::optional<Box> out;
    for (const double x : {b.lo.x, b.hi.x})
        for (const double y : {b.lo.y, b.hi.y})
        {
            const Vec3 p{x * c - y * s, x * s + y * c, 0};
            const Box at{{p.x, p.y, b.lo.z}, {p.x, p.y, b.hi.z}};
            out = out ? joined(*out, at) : at;
        }
    return *out;
}
// Yaw that lays the model's wide side along x with its front (+x, or the thin side) facing the visitor at -y.
double facing_yaw(const Box &hull) { return hull.y() > hull.x() ? 270 : 0; }

struct Measures
{
    double wall_width{}, header_height{}, wall_cover{}, clearance{}, room_depth{}, room_wall{},
        pedestal_size{}, pedestal_height{}, panel_height{};
};
struct Spec
{
    std::string name, note, travel, model, room_item, key, wall_panel;
    const GameplayPreset *preset{};
    double panels{1};
    bool needs_model_name{};
    std::map<std::string, std::string> notes;
};
struct Profile
{
    std::string section, error;
    Measures m;
    std::map<std::string, Box> hulls; // recorded, for reserving space
    std::vector<Spec> specs;
    std::vector<std::pair<std::string, std::string>> unsupported;
};
const GameplayPreset *preset_named(std::string_view label)
{
    for (const auto &p : zipline_gameplay_presets())
        if (label == p.label)
            return &p;
    return nullptr;
}
const Profile &profile()
{
    static const Profile data = [] {
        Profile out;
        const auto *root = rb_profile_json(profile_name);
        if (!root || rb_profile::text(*root, "schema") != "resource-reference-doors-v1")
        {
            out.error = std::string("profiles/") + profile_name + " is missing or not readable";
            return out;
        }
        out.section = rb_profile::text(*root, "section");
        if (const auto *m = rb_profile::member(root, "measures"))
        {
            const auto get = [&](const char *key, double &to) { to = rb_profile::real(*m, key, 0); };
            get("wall_width", out.m.wall_width), get("header_height", out.m.header_height);
            get("wall_cover", out.m.wall_cover), get("clearance", out.m.clearance);
            get("room_depth", out.m.room_depth), get("room_wall", out.m.room_wall);
            get("pedestal_size", out.m.pedestal_size), get("pedestal_height", out.m.pedestal_height);
            get("panel_height", out.m.panel_height);
        }
        for (const double v : {out.m.wall_width, out.m.header_height, out.m.wall_cover, out.m.clearance,
                               out.m.room_depth, out.m.room_wall, out.m.pedestal_size, out.m.pedestal_height})
            if (!(v > 0))
                out.error = std::string("profiles/") + profile_name + " has a measure that is not above 0";
        if (const auto *hulls = rb_profile::member(root, "hulls"); hulls && hulls->IsObject())
            for (auto i = hulls->MemberBegin(); i != hulls->MemberEnd(); ++i)
            {
                double v[6]{};
                bool ok = i->value.IsArray() && i->value.Size() == 6;
                for (unsigned n = 0; ok && n < 6; ++n)
                    if ((ok = i->value[n].IsNumber()))
                        v[n] = i->value[n].GetDouble();
                if (ok)
                    out.hulls[i->name.GetString()] = {{v[0], v[1], v[2]}, {v[3], v[4], v[5]}};
            }
        if (const auto *rows = rb_profile::member(root, "exhibits"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                Spec s;
                s.name = rb_profile::text(r, "name");
                s.note = rb_profile::text(r, "note");
                s.travel = rb_profile::text(r, "travel");
                s.preset = preset_named(rb_profile::text(r, "preset"));
                s.model = rb_profile::text(r, "model");
                if (s.model.empty() && s.preset)
                    s.model = s.preset->model;
                s.room_item = rb_profile::text(r, "room_item");
                s.key = rb_profile::text(r, "key");
                s.wall_panel = rb_profile::text(r, "wall_panel");
                s.panels = std::max(1.0, rb_profile::real(r, "panels", 1));
                const auto *named = rb_profile::member(&r, "needs_model_name");
                s.needs_model_name = named && named->IsBool() && named->GetBool();
                if (const auto *n = rb_profile::member(&r, "notes"); n && n->IsObject())
                    for (auto i = n->MemberBegin(); i != n->MemberEnd(); ++i)
                        s.notes[i->name.GetString()] = std::string(rb_profile::text(i->value));
                out.specs.push_back(std::move(s));
            }
        if (const auto *rows = rb_profile::member(root, "unsupported"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                out.unsupported.emplace_back(rb_profile::text(r, "type"), rb_profile::text(r, "reason"));
        return out;
    }();
    return data;
}
bool paired(const GameplayPreset &p) { return p.kind == GameplayKind::DoubleDoor || p.kind == GameplayKind::VaultSet; }
// Models whose real bounds an exhibit needs.
std::vector<std::string> models_of(const Spec &s)
{
    std::vector<std::string> out{s.model};
    for (const auto &label : {s.room_item, s.wall_panel})
        if (const auto *p = label.empty() ? nullptr : preset_named(label))
            out.push_back(p->model);
    return out;
}

// ---- Layout -----------------------------------------------------------------------------------------------------
struct Layout
{
    double width{}, depth{}, yaw{};
    Vec3 pivot;               // where the preset is placed
    Box wall, opening, room;  // room: outer walls and roof behind the wall
};
// Closed doors around the preset's own origin, wall along x.
Box closed_doors(const GameplayPreset &p, const Box &hull, double &yaw)
{
    if (!paired(p))
    {
        yaw = facing_yaw(hull);
        return turned(hull, yaw);
    }
    yaw = 0;
    return joined(moved(turned(hull, p.yaw_offsets[0]), {-p.pivot_offset, 0, 0}),
                  moved(turned(hull, p.yaw_offsets[1]), {p.pivot_offset, 0, 0}));
}
Layout lay_out(const Spec &s, const Box &hull)
{
    const auto &m = profile().m;
    Layout l;
    const Box doors = closed_doors(*s.preset, hull, l.yaw);
    const double swing = s.travel == "swing" ? std::max(hull.x(), hull.y()) : 0;
    const double side = m.wall_width + (s.travel == "sides" ? doors.x() / s.panels : 0);
    const double front = swing;
    const double thick = doors.y() + 2 * m.wall_cover;
    const double open_width = doors.x() + 2 * m.clearance, open_height = doors.hi.z + m.clearance;
    const double wall_height = open_height + m.header_height + (s.travel == "up" ? doors.hi.z : 0);
    l.wall = {{0, front, 0}, {open_width + 2 * side, front + thick, wall_height}};
    l.opening = {{side, front, 0}, {side + open_width, front + thick, open_height}};
    l.pivot = {l.opening.lo.x + m.clearance - doors.lo.x, front + m.wall_cover - doors.lo.y, 0};
    l.width = l.wall.hi.x;
    l.depth = l.wall.hi.y + swing;
    if (!s.room_item.empty())
    {
        l.room = {{l.wall.lo.x, l.wall.hi.y, 0},
                  {l.wall.hi.x, l.wall.hi.y + swing + m.room_depth + m.room_wall, wall_height + m.room_wall}};
        l.depth = l.room.hi.y;
    }
    return l;
}

// ---- Model bounds -----------------------------------------------------------------------------------------------
struct Bounds
{
    std::atomic_bool done{};
    std::map<std::string, Box> hulls; // written before done
    std::string why;
};
void read_bounds(std::shared_ptr<Bounds> out, std::set<std::string> wanted,
                 std::shared_ptr<const std::vector<Package>> loaded, std::shared_ptr<const AssetLocator> index)
{
    try
    {
        const auto take = [&](const Package &pkg) {
            for (const auto &a : pkg.assets)
                if (a.type == "mdl_" && wanted.count(rsr::lower(a.name)))
                    try
                    {
                        const auto m = model_metadata(pkg, a);
                        const Box b{{m.hull_min[0], m.hull_min[1], m.hull_min[2]},
                                    {m.hull_max[0], m.hull_max[1], m.hull_max[2]}};
                        if (b.x() > 0 && b.y() > 0 && b.z() > 0)
                        {
                            out->hulls[rsr::lower(a.name)] = b;
                            wanted.erase(rsr::lower(a.name));
                        }
                    }
                    catch (const std::exception &)
                    {
                        // This copy is unreadable: another package may hold a readable one.
                    }
        };
        if (loaded)
            for (const auto &pkg : *loaded)
                take(pkg);
        if (index)
        {
            const auto shared = ReferencePackages::shared();
            std::set<std::filesystem::path> tried;
            for (const auto &name : std::set<std::string>(wanted))
                for (const auto &c : index->find_name(name).candidates)
                {
                    if (!wanted.count(name))
                        break;
                    if (c.type != "mdl_" || !tried.insert(c.source.package).second)
                        continue;
                    try
                    {
                        take(shared->open(c.source.package)->front());
                    }
                    catch (const std::exception &)
                    {
                    }
                }
        }
    }
    catch (const std::exception &e)
    {
        out->why = e.what();
    }
    out->done = true;
}

// ---- Run --------------------------------------------------------------------------------------------------------
struct Made
{
    std::string role;
    ObjectId id{};
    const GameplayPreset *preset{}; // null: brush or light
    std::string model;
};
struct Run
{
    ReferenceDoorOptions options;
    std::shared_ptr<Bounds> bounds;
    std::vector<const Spec *> specs;
    std::map<std::string, std::vector<Made>> made; // exhibit name
    std::vector<Annotation> notes;
};
Run &run()
{
    static Run r;
    return r;
}
bool bounds_ready()
{
    auto &r = run();
    if (!r.bounds)
    {
        std::string why;
        auto index = installed_asset_index(&why);
        if (!index && why.empty())
            return false; // loading
        std::set<std::string> wanted;
        for (const auto *s : r.specs)
            for (const auto &m : models_of(*s))
                wanted.insert(rsr::lower(m));
        r.bounds = std::make_shared<Bounds>();
        rsr::map::Worker(read_bounds, r.bounds, std::move(wanted), map_assets_packages(), std::move(index)).detach();
    }
    return r.bounds->done;
}
bool brush_box(const Brush &b, Box &out)
{
    std::vector<FacePolygon> polys;
    std::string error;
    if (!polygons(b, polys, error))
        return false;
    bool any = false;
    for (const auto &p : polys)
        for (const auto &v : p.vertices)
        {
            const Box at{v, v};
            out = any ? joined(out, at) : at;
            any = true;
        }
    return any;
}
bool inside(const Box &b, Vec3 p)
{
    return p.x >= b.lo.x && p.x <= b.hi.x && p.y >= b.lo.y && p.y <= b.hi.y && p.z >= b.lo.z && p.z <= b.hi.z;
}
// A face without a game material compiles as nodraw, so it cannot make a visible wall.
bool game_material(const std::string &m) { return !m.empty() && m != Face{}.material; }
std::string wall_material(const Editor &e, Vec3 on_floor)
{
    if (const auto &ask = run().options.wall_material)
        if (auto m = ask(); game_material(m))
            return m;
    for (const auto &ent : e.document().entities)
        if (ent.property("classname") == "worldspawn")
            for (const auto &b : ent.brushes)
            {
                Box box;
                if (!brush_box(b, box) || !inside({box.lo - Vec3{0, 0, 1}, box.hi + Vec3{0, 0, 1}}, on_floor) ||
                    std::abs(box.hi.z - on_floor.z) > 1)
                    continue;
                for (const auto &f : b.faces)
                    if (std::abs(f.points[0].z - box.hi.z) < .01 && std::abs(f.points[1].z - box.hi.z) < .01 &&
                        std::abs(f.points[2].z - box.hi.z) < .01 && game_material(f.material))
                        return f.material;
            }
    return {};
}
const Entity *entity_of(const Document &d, ObjectId id)
{
    for (const auto &e : d.entities)
        if (e.id == id)
            return &e;
    return nullptr;
}
bool anchor_of(const Document &d, ObjectId id, Vec3 &at)
{
    for (const auto &e : d.entities)
    {
        if (e.id == id)
            return object_anchor(e, at);
        for (const auto &b : e.brushes)
            if (b.id == id)
                return object_anchor(b, at);
    }
    return false;
}

bool author_parts(Editor &editor, const Spec &s, Vec3 origin, double width, double depth, std::vector<Made> &made,
                  std::string &error)
{
    const auto &m = profile().m;
    const auto hull_of = [&](const std::string &model) -> const Box * {
        const auto &h = run().bounds->hulls;
        const auto it = h.find(rsr::lower(model));
        if (it != h.end())
            return &it->second;
        error = "no installed package holds a readable " + model +
                (run().bounds->why.empty() ? "" : " (" + run().bounds->why + ")");
        return nullptr;
    };
    const Box *hull = hull_of(s.model);
    if (!hull)
        return false;
    const auto l = lay_out(s, *hull);
    if (l.width > width + .01 || l.depth > depth + .01)
    {
        error = "the installed " + s.model + " is larger than the hull recorded in profiles/" + profile_name;
        return false;
    }
    const auto material = wall_material(editor, origin + Vec3{width / 2, depth / 2, 0});
    if (material.empty())
    {
        error = "no game material for the wall: the floor under it has none";
        return false;
    }
    const auto place = [&](const GameplayPreset &p, const std::string &model, Vec3 at, double yaw,
                           std::initializer_list<const char *> roles) {
        ZiplineGameplayState st;
        st.kind = p.kind;
        st.origin = origin + at;
        st.angles = {0, yaw, 0};
        std::snprintf(st.model.data(), st.model.size(), "%s", model.c_str());
        if (!place_zipline_gameplay(editor, st, error))
            return false;
        std::set<ObjectId> ids(editor.selection().begin(), editor.selection().end());
        if (ids.size() != roles.size())
        {
            error = std::string(p.label) + " made an unexpected number of objects";
            return false;
        }
        auto id = ids.begin(); // creation order
        for (const char *role : roles)
        {
            const auto *e = entity_of(editor.document(), *id);
            made.push_back({role, *id++, e ? identify_zipline_gameplay(*e) : nullptr, e ? e->property("model") : ""});
        }
        return true;
    };
    const auto box = [&](Box b, const char *role) {
        const auto id = editor.add_box(origin + b.lo, origin + b.hi, material);
        if (!id)
            error = "the editor refused a wall brush";
        else if (role)
            made.push_back({role, id});
        return id != 0;
    };
    // Frame: 2 sides and a header. The header carries the frame's note.
    const auto &w = l.wall;
    const auto &o = l.opening;
    if (!box({w.lo, {o.lo.x, w.hi.y, w.hi.z}}, nullptr) || !box({{o.hi.x, w.lo.y, 0}, w.hi}, nullptr) ||
        !box({{o.lo.x, w.lo.y, o.hi.z}, {o.hi.x, w.hi.y, w.hi.z}}, "frame"))
        return false;
    const bool two = paired(*s.preset), vault = s.preset->kind == GameplayKind::VaultSet;
    if (vault ? !place(*s.preset, s.model, l.pivot, l.yaw, {"door", "door2", "panel"})
        : two ? !place(*s.preset, s.model, l.pivot, l.yaw, {"door", "door2"})
              : !place(*s.preset, s.model, l.pivot, l.yaw, {"door"}))
        return false;
    if (!s.wall_panel.empty())
    {
        const auto *p = preset_named(s.wall_panel);
        const Box *b = p ? hull_of(p->model) : nullptr;
        if (!b)
            return p ? false : (error = "gameplay-presets.json has no preset labelled " + s.wall_panel, false);
        // On the front of the wall beside the opening, its back against the wall.
        const Vec3 at{(o.hi.x + w.hi.x) / 2 - (b->lo.x + b->hi.x) / 2, w.lo.y - b->hi.y, m.panel_height};
        if (!place(*p, p->model, at, 0, {"panel"}))
            return false;
    }
    if (!s.room_item.empty())
    {
        const auto &r = l.room;
        const double t = m.room_wall, top = r.hi.z - t;
        if (!box({r.lo, {r.lo.x + t, r.hi.y, top}}, nullptr) || !box({{r.hi.x - t, r.lo.y, 0}, {r.hi.x, r.hi.y, top}}, nullptr) ||
            !box({{r.lo.x + t, r.hi.y - t, 0}, {r.hi.x - t, r.hi.y, top}}, nullptr) ||
            !box({{r.lo.x, r.lo.y, top}, r.hi}, "room"))
            return false;
        const auto *p = preset_named(s.room_item);
        const Box *b = p ? hull_of(p->model) : nullptr;
        if (!b)
            return p ? false : (error = "gameplay-presets.json has no preset labelled " + s.room_item, false);
        const double yaw = facing_yaw(*b), middle = (r.lo.x + r.hi.x) / 2;
        const Box item = turned(*b, yaw);
        if (item.x() > r.x() - 2 * t)
        {
            error = s.room_item + " is wider than the vault room";
            return false;
        }
        if (!place(*p, p->model, {middle - (item.lo.x + item.hi.x) / 2, r.hi.y - t - m.clearance - item.hi.y, 0}, yaw,
                   {"room_item"}))
            return false;
        const std::string cls = "light";
        const auto id = editor.add_point_entity(cls, origin + Vec3{middle, (r.lo.y + r.hi.y) / 2, top - m.header_height});
        if (!id)
        {
            error = "the editor refused the room light";
            return false;
        }
        for (const auto &[k, v] : rb_class_placement_keys_s3(cls))
            editor.set_entity_property(id, std::string(k), std::string(v));
        made.push_back({"light", id});
    }
    if (!s.key.empty())
    {
        const auto *p = preset_named(s.key);
        if (!p)
        {
            error = "gameplay-presets.json has no preset labelled " + s.key;
            return false;
        }
        // In front of the wall's left side, clear of the doors' swing.
        const double half = m.pedestal_size / 2;
        const Vec3 at{w.lo.x + half, w.lo.y / 2, m.pedestal_height};
        if (!box({{at.x - half, at.y - half, 0}, {at.x + half, at.y + half, at.z}}, "pedestal") ||
            !place(*p, p->model, at, 0, {"key"}))
            return false;
    }
    return true;
}
bool add_notes(Editor &editor, const Spec &s, const std::vector<Made> &made, std::string &error)
{
    auto all = editor.document().annotations;
    std::uint64_t next = 0;
    for (const auto &n : all)
        next = std::max(next, n.id);
    std::vector<Annotation> added;
    for (const auto &part : made)
    {
        const auto text = s.notes.find(part.role);
        Annotation n;
        if (text == s.notes.end() || text->second.empty() || !anchor_of(editor.document(), part.id, n.position))
        {
            error = std::string("profiles/") + profile_name + " has no note for " + s.name + ", " + part.role;
            return false;
        }
        n.id = ++next;
        n.target = part.id;
        n.text = text->second;
        added.push_back(n);
    }
    all.insert(all.end(), added.begin(), added.end());
    if (!editor.set_annotations(std::move(all), error))
    {
        if (error.empty())
            error = "the notes could not be added";
        return false;
    }
    run().notes.insert(run().notes.end(), added.begin(), added.end());
    return true;
}
bool author(Editor &editor, const Spec &s, double width, double depth, Vec3 origin, std::string &error)
{
    error.clear();
    if (!bounds_ready())
    {
        error = "the door models are still being read";
        return false;
    }
    const Document before = editor.document();
    std::vector<Made> made;
    if (author_parts(editor, s, origin, width, depth, made, error) && add_notes(editor, s, made, error))
    {
        run().made[s.name] = std::move(made);
        return true;
    }
    std::string ignored; // the first reason is the useful one
    editor.apply_document(before, ignored);
    return false;
}
} // namespace

std::vector<ReferenceExhibit> reference_door_exhibits(ReferenceDoorOptions options)
{
    const auto &p = profile();
    auto &r = run();
    r = {};
    r.options = std::move(options);
    std::vector<ReferenceExhibit> out;
    if (!p.error.empty())
        return out;
    for (const auto &s : p.specs)
    {
        if (s.needs_model_name && !r.options.shipped_model_names)
            continue; // listed by reference_door_unsupported
        r.specs.push_back(&s);
        ReferenceExhibit e;
        e.name = s.name;
        e.section = p.section;
        e.note = s.note;
        e.ready = bounds_ready;
        const auto hull = p.hulls.find(s.model);
        if (!s.preset || hull == p.hulls.end())
        {
            const std::string why = s.preset ? "no hull is recorded for " + s.model : "its gameplay preset is missing";
            e.author = [why](Editor &, Vec3, std::string &error) {
                error = why;
                return false;
            };
            out.push_back(std::move(e));
            continue;
        }
        const auto l = lay_out(s, hull->second);
        // Whole units: the recorded hulls are rounded, and floors stay on the grid.
        e.width = std::ceil(l.width) + 1;
        e.depth = std::ceil(l.depth) + 1;
        e.author = [&s, w = e.width, d = e.depth](Editor &editor, Vec3 origin, std::string &error) {
            return author(editor, s, w, d, origin, error);
        };
        out.push_back(std::move(e));
    }
    return out;
}
const std::vector<Annotation> &reference_door_notes() { return run().notes; }
std::vector<std::pair<std::string, std::string>> reference_door_unsupported()
{
    auto out = profile().unsupported;
    if (!run().options.shipped_model_names)
        for (const auto &s : profile().specs)
            if (s.needs_model_name)
                out.emplace_back(s.name, "its game script compares the model name, which the package build changes");
    return out;
}

bool check_reference_doors(const Document &document, std::vector<std::string> &failures)
{
    const auto before = failures.size();
    const auto &r = run();
    if (!profile().error.empty())
        failures.push_back(profile().error);
    if (r.specs.empty())
        failures.push_back("doors: no exhibit was offered");
    std::vector<Box> solids;
    std::map<ObjectId, std::string> notes;
    for (const auto &e : document.entities)
        if (e.property("classname") == "worldspawn")
            for (const auto &b : e.brushes)
                if (Box box; brush_box(b, box))
                    solids.push_back(box);
    for (const auto &n : document.annotations)
        if (n.target && !n.text.empty())
            notes[n.target] = n.text;
    const auto solid = [&](Vec3 p) {
        return std::any_of(solids.begin(), solids.end(), [&](const Box &b) { return inside(b, p); });
    };
    for (const auto *s : r.specs)
    {
        const auto bad = [&](const std::string &why) { failures.push_back("door exhibit " + s->name + ": " + why); };
        const auto it = r.made.find(s->name);
        if (it == r.made.end())
        {
            bad("was not made");
            continue;
        }
        std::vector<const Entity *> doors;
        const Entity *panel = nullptr, *key = nullptr;
        for (const auto &part : it->second)
        {
            Vec3 at;
            if (!anchor_of(document, part.id, at))
            {
                bad(part.role + " is not in the map");
                continue;
            }
            if (!notes.count(part.id))
                bad(part.role + " has no note");
            const auto *e = entity_of(document, part.id);
            if (!e)
                continue; // brush
            if (part.role != "light" && (!part.preset || identify_zipline_gameplay(*e) != part.preset ||
                                         e->property("model") != part.model))
                bad(part.role + " is not its preset's class, script and model");
            // The script name is what binds an object to its game script.
            const auto *expected = part.role == "door" && s->preset && !paired(*s->preset) ? s->preset
                                   : part.role == "panel" && !s->wall_panel.empty()        ? preset_named(s->wall_panel)
                                   : part.role == "key"                                    ? preset_named(s->key)
                                   : part.role == "room_item"                              ? preset_named(s->room_item)
                                                                                           : nullptr;
            const bool vault = s->preset && s->preset->kind == GameplayKind::VaultSet;
            for (const auto &p : zipline_gameplay_presets())
                if (vault && ((part.role == "door" && p.kind == GameplayKind::VaultDoor) ||
                              (part.role == "door2" && p.kind == GameplayKind::VaultRight) ||
                              (part.role == "panel" && p.kind == GameplayKind::VaultPanel)))
                    expected = &p;
            if (expected && e->property("script_name") != expected->script)
                bad(part.role + " is not bound to the game script " + expected->script);
            if (part.role == "door" || part.role == "door2")
                doors.push_back(e);
            else if (part.role == "panel")
                panel = e;
            else if (part.role == "key")
                key = e;
        }
        const bool two = s->preset && paired(*s->preset);
        const auto hull = r.bounds ? r.bounds->hulls.find(rsr::lower(s->model)) : std::map<std::string, Box>::iterator{};
        if (doors.size() != (two ? 2u : 1u) || !r.bounds || hull == r.bounds->hulls.end())
        {
            bad("has no complete door");
            continue;
        }
        std::optional<Box> closed;
        for (const auto *d : doors)
        {
            double pitch = 0, yaw = 0;
            std::istringstream(d->property("angles")) >> pitch >> yaw;
            const Box b = moved(turned(hull->second, yaw), d->origin());
            closed = closed ? joined(*closed, b) : b;
        }
        // Wall on both sides and above, nothing in the gap itself.
        const double reach = 2 * profile().m.clearance;
        const Vec3 mid = (closed->lo + closed->hi) * .5;
        if (!solid({closed->lo.x - reach, mid.y, mid.z}) || !solid({closed->hi.x + reach, mid.y, mid.z}) ||
            !solid({mid.x, mid.y, closed->hi.z + reach}))
            bad("has no wall around the door");
        if (solid(mid) || solid({closed->lo.x + reach, mid.y, mid.z}) || solid({closed->hi.x - reach, mid.y, mid.z}))
            bad("has a wall inside its opening");
        if (two && (doors[0]->property("link_guid").empty() ||
                    doors[0]->property("link_guid") != doors[1]->property("link_to_guid_0") ||
                    doors[1]->property("link_guid") != doors[0]->property("link_to_guid_0")))
            bad("its 2 doors are not linked to each other");
        if (!s->wall_panel.empty() && !panel)
            bad("has no panel");
        if (s->preset->kind == GameplayKind::VaultSet)
        {
            double radius = 0;
            for (const auto &p : zipline_gameplay_presets())
                if (p.kind == GameplayKind::VaultPanel)
                    radius = p.door_radius_sqr;
            for (const auto *d : doors)
            {
                unsigned near_panels = 0;
                bool own = false;
                for (const auto &e : document.entities)
                    if (const auto *p = identify_zipline_gameplay(e); p && p->kind == GameplayKind::VaultPanel)
                        if (const auto v = e.origin() - d->origin(); dot(v, v) <= radius)
                            ++near_panels, own |= &e == panel;
                if (!own || near_panels != 1)
                    bad("a vault door must be near its own panel and no other");
            }
        }
        if (!s->key.empty() && (!key || key->property("rut_key_item").empty()))
            bad("has no key");
    }
    return failures.size() == before;
}
} // namespace rsr::map
