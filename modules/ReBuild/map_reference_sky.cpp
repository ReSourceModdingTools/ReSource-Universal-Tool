#include "map_reference_world.hpp"
#include "map_reference_sky.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/map_annotations.hpp"
#include "modules/ReBuild/map_import_lighting.hpp"
#include "formats/map_trigger_compile.hpp"
#include "foundation/rb_profile.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace rsr::map
{
namespace
{
constexpr const char *profile_name = "rebuild/reference-sky.json";
using Keys = std::vector<std::pair<std::string, std::string>>;
struct Volume
{
    double inset{};
    int priority{};
    bool toward_sun{};
    std::string volume_note, fog_note;
    Keys keys;
    std::vector<std::pair<std::string, double>> floor_keys;
};
struct Spec
{
    std::string name, note, slat_note;
    std::vector<Volume> volumes;
    int slats{};
};
struct Profile
{
    std::string section, volume_class, fog_class, sun_class, volume_material, pad_note, error;
    double pad{}, pad_height{}, volume_height{}, fog_lift{}, slat_width{}, slat_height{};
    Keys base;
    std::vector<Spec> specs;
};
Keys keys_of(const rapidjson::Value *v)
{
    Keys out;
    if (v && v->IsObject())
        for (auto i = v->MemberBegin(); i != v->MemberEnd(); ++i)
            out.emplace_back(i->name.GetString(), std::string(rb_profile::text(i->value)));
    return out;
}
const Profile &profile()
{
    static const Profile data = [] {
        Profile p;
        const auto *root = rb_profile_json(profile_name);
        if (!root || rb_profile::text(*root, "schema") != "resource-reference-sky-v1")
        {
            p.error = std::string("profiles/") + profile_name + " is missing or not readable";
            return p;
        }
        for (const auto &[key, to] : {std::pair{"section", &p.section}, {"volume_class", &p.volume_class},
                                      {"fog_class", &p.fog_class}, {"sun_class", &p.sun_class},
                                      {"volume_material", &p.volume_material}, {"pad_note", &p.pad_note}})
            if (*to = rb_profile::text(*root, key); to->empty())
                p.error = std::string("profiles/") + profile_name + " has no " + key;
        const auto *m = rb_profile::member(root, "measures");
        for (const auto &[key, to] :
             {std::pair{"pad", &p.pad}, {"pad_height", &p.pad_height},
              {"volume_height", &p.volume_height}, {"fog_lift", &p.fog_lift}, {"slat_width", &p.slat_width},
              {"slat_height", &p.slat_height}})
            if (*to = m ? rb_profile::real(*m, key, 0) : 0; !(*to > 0))
                p.error = std::string("profiles/") + profile_name + " needs a measure above 0: " + key;
        p.base = keys_of(rb_profile::member(root, "base_keys"));
        if (const auto *rows = rb_profile::member(root, "exhibits"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                Spec s;
                s.name = rb_profile::text(r, "name");
                s.note = rb_profile::text(r, "note");
                s.slat_note = rb_profile::text(r, "slat_note");
                s.slats = int(rb_profile::real(r, "slats", 0));
                if (const auto *list = rb_profile::member(&r, "volumes"); list && list->IsArray())
                    for (const auto &v : list->GetArray())
                    {
                        Volume o;
                        o.inset = rb_profile::real(v, "inset", 0);
                        o.priority = int(rb_profile::real(v, "priority", 0));
                        const auto *sun = rb_profile::member(&v, "toward_sun");
                        o.toward_sun = sun && sun->IsBool() && sun->GetBool();
                        if (const auto *n = rb_profile::member(&v, "notes"))
                        {
                            o.volume_note = rb_profile::text(*n, "volume");
                            o.fog_note = rb_profile::text(*n, "fog");
                        }
                        o.keys = keys_of(rb_profile::member(&v, "keys"));
                        if (const auto *f = rb_profile::member(&v, "floor_keys"); f && f->IsObject())
                            for (auto i = f->MemberBegin(); i != f->MemberEnd(); ++i)
                                if (i->value.IsNumber())
                                    o.floor_keys.emplace_back(i->name.GetString(), i->value.GetDouble());
                        s.volumes.push_back(std::move(o));
                    }
                p.specs.push_back(std::move(s));
            }
        if (p.specs.empty() && p.error.empty())
            p.error = std::string("profiles/") + profile_name + " lists no exhibits";
        return p;
    }();
    return data;
}
struct Made
{
    ObjectId id{};
    std::string note;
};
struct Zone
{
    ObjectId volume{}, fog{};
    Vec3 middle; // a view point that is in this volume and in no higher one
};
struct Result
{
    std::vector<Made> objects;
    std::vector<Zone> zones;
};
std::map<std::string, Result> &made()
{
    static std::map<std::string, Result> r;
    return r;
}
// A face without a game material compiles as nodraw.
bool game_material(const std::string &m) { return !m.empty() && m != Face{}.material; }
// Material of the top face the layout's floor has under a point.
std::string floor_material(const Document &d, Vec3 at)
{
    std::vector<FacePolygon> polys;
    std::string error;
    for (const auto &e : d.entities)
        if (e.property("classname") == "worldspawn")
            for (const auto &b : e.brushes)
            {
                if (!polygons(b, polys, error))
                    continue;
                for (const auto &p : polys)
                {
                    double lx = 1e300, ly = 1e300, hx = -1e300, hy = -1e300;
                    bool top = !p.vertices.empty();
                    for (const auto &v : p.vertices)
                    {
                        top &= std::abs(v.z - at.z) < 1;
                        lx = std::min(lx, v.x), ly = std::min(ly, v.y), hx = std::max(hx, v.x), hy = std::max(hy, v.y);
                    }
                    if (top && at.x >= lx && at.x <= hx && at.y >= ly && at.y <= hy &&
                        game_material(b.faces[p.face_index].material))
                        return b.faces[p.face_index].material;
                }
            }
    return {};
}
const Entity *entity_of(const Document &d, ObjectId id)
{
    const auto it = std::find_if(d.entities.begin(), d.entities.end(), [&](const Entity &e) { return e.id == id; });
    return it == d.entities.end() ? nullptr : &*it;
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
std::string number(double v)
{
    auto s = std::to_string(v);
    s.erase(s.find_last_not_of('0') + 1);
    if (s.ends_with('.'))
        s.pop_back();
    return s == "-0" ? "0" : s;
}
// Angles whose forward is the direction the sunlight travels; a fog controller colours the opposite one, the sun.
std::string sun_angles(const Document &d)
{
    const auto &sun_class = profile().sun_class;
    if (std::none_of(d.entities.begin(), d.entities.end(),
                     [&](const Entity &e) { return e.property("classname") == sun_class; }))
        return {};
    const auto light = derive_import_lighting(d);
    if (!light.valid)
        return {};
    const auto s = normalized(light.to_sun);
    const double degrees = 180 / std::acos(-1.0);
    return number(std::asin(std::clamp(s.z, -1., 1.)) * degrees) + " " + number(std::atan2(-s.y, -s.x) * degrees) + " 0";
}
bool author_parts(Editor &editor, const Spec &s, Vec3 origin, Result &out, std::string &error)
{
    const auto &p = profile();
    const auto box = [&](Vec3 lo, Vec3 hi, const std::string &material, const std::string &note) {
        const auto id = editor.add_box(origin + lo, origin + hi, material);
        if (!id)
            error = "the editor refused a brush";
        else
            out.objects.push_back({id, note});
        return id != 0;
    };
    if (s.volumes.empty())
        return true; // its label says it all
    auto material = reference_world_wall(0); // one that stands out from the floor
    if (material.empty())
        material = floor_material(editor.document(), origin);
    if (material.empty())
    {
        error = "no game material for the brushes: the floor under them has none";
        return false;
    }
    const double lo = 0, hi = p.pad;
    if (!box({lo, lo, 0}, {hi, hi, p.pad_height}, material, p.pad_note))
        return false;
    for (int i = 0; i < s.slats; ++i)
    {
        const double at = lo + p.pad * (i + 1) / (s.slats + 1) - p.slat_width / 2;
        if (!box({at, lo, p.slat_height}, {at + p.slat_width, hi, p.slat_height + p.slat_width}, material, s.slat_note))
            return false;
    }
    for (std::size_t n = 0; n < s.volumes.size(); ++n)
    {
        const auto &v = s.volumes[n];
        const double a = lo + v.inset, b = hi - v.inset;
        // The strip a volume leaves around the next inner one holds its controller and its test point.
        const double inner = n + 1 < s.volumes.size() ? s.volumes[n + 1].inset : p.pad / 2;
        const double strip = lo + (v.inset + inner) / 2;
        const Vec3 at = origin + (n + 1 < s.volumes.size() ? Vec3{strip, strip, p.fog_lift}
                                                          : Vec3{(a + b) / 2, (a + b) / 2, p.fog_lift});
        const auto fog = editor.add_point_entity(p.fog_class, at);
        if (!fog)
        {
            error = "the editor refused an " + p.fog_class;
            return false;
        }
        Keys keys;
        for (const auto &[k, value] : rb_class_placement_keys_s3(p.fog_class))
            keys.emplace_back(k, value);
        for (const auto *more : {&p.base, &v.keys})
            keys.insert(keys.end(), more->begin(), more->end());
        for (const auto &[k, height] : v.floor_keys)
            keys.emplace_back(k, number(origin.z + height));
        if (v.toward_sun)
            if (auto angles = sun_angles(editor.document()); !angles.empty())
                keys.emplace_back("fogangles", std::move(angles));
        const std::string target = "reference_fog_" + std::to_string(fog);
        keys.emplace_back("targetname", target);
        std::map<std::string, std::string> last;
        for (const auto &[k, value] : keys)
            last[k] = value; // the later one wins
        for (const auto &[k, value] : last)
            editor.set_entity_property(fog, k, value);
        out.objects.push_back({fog, v.fog_note});

        Document next = editor.document();
        Entity volume;
        volume.id = next.next_id++;
        volume.set_property("classname", p.volume_class);
        volume.set_property("target", target);
        volume.set_property("priority", std::to_string(v.priority));
        volume.brushes.push_back(make_box(next.next_id++, origin + Vec3{a, a, 0},
                                          origin + Vec3{b, b, p.volume_height}, p.volume_material));
        out.objects.push_back({volume.id, v.volume_note});
        out.zones.push_back({volume.id, fog, at});
        next.entities.push_back(std::move(volume));
        if (!bsp::validate_trigger_staging(next, error) || !editor.apply_document(std::move(next), error))
            return false;
    }
    return true;
}
bool author(Editor &editor, const Spec &s, Vec3 origin, std::string &error)
{
    error.clear();
    const Document before = editor.document();
    Result out;
    bool ok = author_parts(editor, s, origin, out, error);
    if (ok)
    {
        auto notes = editor.document().annotations;
        std::uint64_t id = next_annotation_id(notes);
        for (const auto &o : out.objects)
        {
            Annotation n;
            n.id = id++;
            n.target = o.id;
            n.text = o.note;
            if (n.text.empty() || !anchor_of(editor.document(), o.id, n.position))
            {
                error = std::string("profiles/") + profile_name + " has no note for a part of " + s.name;
                ok = false;
            }
            notes.push_back(std::move(n));
        }
        // Setting the notes the map already has is no change, and the editor reports that as false.
        ok = ok && (out.objects.empty() || editor.set_annotations(std::move(notes), error));
    }
    if (ok)
    {
        made()[s.name] = std::move(out);
        return true;
    }
    std::string ignored; // the first reason is the useful one
    editor.apply_document(before, ignored);
    return false;
}
} // namespace

std::vector<ReferenceExhibit> reference_sky_exhibits()
{
    made().clear();
    const auto &p = profile();
    std::vector<ReferenceExhibit> out;
    if (!p.error.empty())
        return out;
    for (const auto &s : p.specs)
    {
        ReferenceExhibit e;
        e.name = s.name;
        e.section = p.section;
        e.note = s.note;
        e.text_only = s.volumes.empty();
        e.width = e.depth = e.text_only ? reference_passage() : p.pad; // room to stand and read, or the pad
        e.author = [&s](Editor &editor, Vec3 origin, std::string &error) { return author(editor, s, origin, error); };
        out.push_back(std::move(e));
    }
    return out;
}
std::vector<std::string> reference_sky_check(const Document &d)
{
    const auto &p = profile();
    std::vector<std::string> out;
    if (!p.error.empty())
        return {p.error};
    std::set<ObjectId> noted;
    for (const auto &n : d.annotations)
        if (n.target && !n.text.empty())
            noted.insert(n.target);
    const auto light = derive_import_lighting(d);
    std::set<std::string> targets;
    for (const auto &e : d.entities)
        if (e.property("classname") == p.volume_class)
            targets.insert(e.property("target"));
    for (const auto &s : p.specs)
    {
        const auto bad = [&](const std::string &why) { out.push_back("sky exhibit " + s.name + ": " + why); };
        const auto it = made().find(s.name);
        if (it == made().end())
        {
            bad("was not made");
            continue;
        }
        for (const auto &o : it->second.objects)
            if (Vec3 at; !anchor_of(d, o.id, at))
                bad("object " + std::to_string(o.id) + " is not in the map");
            else if (!noted.count(o.id))
                bad("object " + std::to_string(o.id) + " has no note");
        for (const auto &z : it->second.zones)
        {
            const auto *volume = entity_of(d, z.volume), *fog = entity_of(d, z.fog);
            if (!volume || !fog || volume->property("target").empty() ||
                volume->property("target") != fog->property("targetname"))
            {
                bad("a fog volume does not name its fog controller");
                continue;
            }
            // The viewport must pick this controller's fog at a point only this volume decides.
            const auto want = native_fog_from_entity(*fog);
            const auto &got = fog_at(light, z.middle);
            if (want.valid != got.valid ||
                (want.valid && !std::equal(&want.k[0][0], &want.k[0][0] + 20, &got.k[0][0])))
                bad("a view inside the volume does not get the fog of its controller");
        }
    }
    // The client takes the first controller, or one with spawnflags 1, as the fog of the whole map.
    const Entity *first = nullptr, *flagged = nullptr;
    for (const auto &e : d.entities)
        if (e.property("classname") == p.fog_class)
        {
            const auto flags = e.property("spawnflags");
            if (!first)
                first = &e;
            if (!flags.empty() && (std::atoi(flags.c_str()) & 1))
                flagged = &e;
        }
    const auto *world = flagged ? flagged : first;
    if (world && targets.count(world->property("targetname")))
        out.push_back("sky: the game would use the fog of a fog volume for the whole map; give the map's own " +
                      p.fog_class + " spawnflags 1");
    return out;
}
} // namespace rsr::map
