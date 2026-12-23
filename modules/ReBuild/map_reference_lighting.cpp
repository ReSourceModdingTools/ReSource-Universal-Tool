// Lighting and cubemap lessons of the reference map (see the header).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "map_reference_lighting.hpp"
#include "formats/color_lut.hpp"
#include "map_reference_world.hpp"

#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/map_data_profile.hpp"
#include "formats/map_worldlight_rows.hpp"
#include "formats/rb_triggers_profile.hpp"

#include <string_view>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace rsr::map
{
namespace
{
struct Block // a box in a bay, or a surface to look at when it has a "reflects"
{
    Vec3 at, size;
    std::string material; // name in "materials", or dull, half, shiny
    std::string reflects; // name of the bay whose cubemap has to be the nearest one
};
struct Point
{
    std::string classname;
    Vec3 at;
    std::vector<std::pair<std::string, std::string>> keys;
};
struct Volume // an entity made of 1 box
{
    Point entity; // at: low corner
    Vec3 size;
    std::string material; // name in "materials"; empty: the tool material of its class
};
struct Bay
{
    std::string name;
    double open{}; // share of its roof that is left out
    std::vector<Block> blocks;
    std::vector<Point> points;
    std::vector<Volume> volumes;
    std::optional<Vec3> prop;
};
struct Hall
{
    std::string name, section, note;
    std::vector<Bay> bays;
};
struct Profile
{
    double wall{}, lane{}, door_width{}, door_height{}, height{};
    Vec3 bay; // inside of 1 bay
    std::map<std::string, std::vector<std::string>> materials;
    std::vector<Hall> halls;
    std::string error;
    double front() const { return 2 * wall + 2 * lane; } // front wall, lane, screen, lane
    double depth() const { return front() + bay.y + wall; }
    double width(const Hall &h) const { return wall + double(h.bays.size()) * (bay.x + wall); }
    double left(std::size_t index) const { return wall + double(index) * (bay.x + wall); }
};
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(std::string(why));
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(std::string(why));
}
std::string text(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString()) : std::string{};
}
double number(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsNumber() ? o[key].GetDouble() : 0;
}
template <class Read> void rows(const rapidjson::Value &o, const char *key, Read &&read)
{
    if (o.IsObject() && o.HasMember(key) && o[key].IsArray())
        for (const auto &v : o[key].GetArray())
            read(v);
}
Vec3 vector(const rapidjson::Value &o, const char *key)
{
    double v[3]{};
    std::size_t n = 0;
    rows(o, key, [&](const rapidjson::Value &x) {
        need(n < 3 && x.IsNumber(), std::string("\"") + key + "\" needs 3 numbers");
        v[n++] = x.GetDouble();
    });
    need(n == 3, std::string("\"") + key + "\" needs 3 numbers");
    return {v[0], v[1], v[2]};
}
Bay read_bay(const rapidjson::Value &o)
{
    Bay b;
    b.name = text(o, "name");
    b.open = std::clamp(number(o, "open"), 0., 1.);
    rows(o, "blocks", [&](const rapidjson::Value &v) {
        b.blocks.push_back({vector(v, "at"), vector(v, "size"), text(v, "material"), text(v, "reflects")});
    });
    const auto read_point = [](const rapidjson::Value &v) {
        Point p{text(v, "class"), vector(v, "at"), {}};
        if (v.HasMember("keys") && v["keys"].IsObject())
            for (const auto &k : v["keys"].GetObject())
            {
                need(k.value.IsString(), "every key of a point needs a text value");
                p.keys.emplace_back(k.name.GetString(), k.value.GetString());
            }
        return p;
    };
    rows(o, "points", [&](const rapidjson::Value &v) { b.points.push_back(read_point(v)); });
    rows(o, "volumes", [&](const rapidjson::Value &v) {
        b.volumes.push_back({read_point(v), vector(v, "size"), text(v, "material")});
    });
    if (o.HasMember("prop"))
        b.prop = vector(o, "prop");
    return b;
}
const Profile &profile()
{
    static const Profile loaded = [] {
        Profile p;
        rapidjson::Document d;
        try
        {
            need(data_profile::load("rebuild/reference-lighting.json", "resource-reference-lighting-v1", d),
                 "missing or not readable");
            need(d.HasMember("hall") && d["hall"].IsObject(), "\"hall\" is missing");
            const auto &h = d["hall"];
            p.wall = number(h, "wall");
            p.lane = number(h, "lane");
            p.door_width = number(h, "door_width");
            p.door_height = number(h, "door_height");
            p.bay = vector(h, "bay");
            p.height = p.bay.z;
            need(p.wall > 0 && p.lane > 0 && p.door_width > 0 && p.door_height > 0 && p.door_height < p.height &&
                     p.bay.x > 0 && p.bay.y > 0,
                 "\"hall\" has a size that cannot be built");
            if (d.HasMember("materials") && d["materials"].IsObject())
                for (const auto &m : d["materials"].GetObject())
                    p.materials[m.name.GetString()] = data_profile::strings(d["materials"], m.name.GetString());
            rows(d, "exhibits", [&](const rapidjson::Value &v) {
                Hall hall{text(v, "name"), text(v, "section"), text(v, "note"), {}};
                rows(v, "bays", [&](const rapidjson::Value &b) { hall.bays.push_back(read_bay(b)); });
                need(!hall.name.empty() && !hall.section.empty() && !hall.bays.empty(),
                     "an exhibit needs a name, a section and bays");
                p.halls.push_back(std::move(hall));
            });
            need(!p.halls.empty(), "\"exhibits\" is empty");
        }
        catch (const std::exception &e)
        {
            p.error = std::string("foundation/profiles/rebuild/reference-lighting.json: ") + e.what();
        }
        return p;
    }();
    return loaded;
}

// ---------------------------------------------------------------- authored record, read back by the check
struct Outcome
{
    std::string why; // empty when it was made
    std::vector<ObjectId> lamps;
    std::map<std::string, ObjectId> cubemaps; // by bay
    struct Mirror
    {
        Vec3 center;
        std::string bay;
    };
    std::vector<Mirror> mirrors;
    std::vector<std::pair<ObjectId, std::string>> volumes; // and their class
};
std::map<std::string, Outcome> &outcomes()
{
    static std::map<std::string, Outcome> o;
    return o;
}

struct Build
{
    Editor &editor;
    const Profile &p;
    const Hall &hall;
    Vec3 origin;
    Outcome &out;
    std::map<std::string, std::string> resolved{};

    // The shades from dull to shiny are measured by the asset search; every other name is a list in the profile.
    const std::string &material(const std::string &name)
    {
        auto &slot = resolved[name];
        if (!slot.empty())
            return slot;
        static const std::string shades[] = {"dull", "half", "shiny"};
        if (const auto at = std::find(std::begin(shades), std::end(shades), name); at != std::end(shades))
        {
            const auto gloss = reference_world_gloss();
            const auto index = std::size_t(at - std::begin(shades));
            need(index < gloss.size(), "no world materials with different gloss were found in the game's map packages");
            return slot = gloss[index];
        }
        const auto listed = p.materials.find(name);
        need(listed != p.materials.end(), "the profile has no material \"" + name + "\"");
        for (const auto &candidate : listed->second)
            if (slot = reference_world_wall_named(candidate); !slot.empty())
                return slot;
        need(false, "none of the \"" + name + "\" materials is in the game's map packages");
        return slot;
    }
    void box(Vec3 low, Vec3 high, const std::string &name = "wall")
    {
        if (high.x - low.x <= 0 || high.y - low.y <= 0 || high.z - low.z <= 0)
            return;
        need(editor.add_box(origin + low, origin + high, material(name)) != 0, "the editor refused a wall");
    }
    ObjectId point(const Point &point, Vec3 at)
    {
        const auto id = editor.add_point_entity(point.classname, at);
        need(id != 0, "the editor refused a " + point.classname);
        for (const auto &[k, v] : rb_class_placement_keys_s3(point.classname))
            editor.set_entity_property(id, std::string(k), std::string(v));
        for (const auto &[k, v] : point.keys)
            need(editor.set_entity_property(id, k, v), "a " + point.classname + " refused its key " + k);
        return id;
    }
    ObjectId volume(const Volume &spec, Vec3 at)
    {
        const auto &cls = spec.entity.classname;
        const auto box = editor.add_box(at, at + spec.size,
                                        spec.material.empty()
                                            ? std::string(rb_triggers::trigger_profile().tool_material(cls))
                                            : material(spec.material));
        need(box != 0, "the editor refused the box of a " + cls);
        auto next = editor.document();
        Entity made;
        const auto id = made.id = next.next_id++;
        made.set_property("classname", cls);
        for (const auto &[k, v] : spec.entity.keys)
            made.set_property(k, v);
        for (auto &owner : next.entities)
        {
            const auto taken = [&](const Brush &b) { return b.id == box; };
            for (const auto &brush : owner.brushes)
                if (taken(brush))
                    made.brushes.push_back(brush);
            std::erase_if(owner.brushes, taken);
        }
        next.entities.push_back(std::move(made));
        std::string why;
        need(editor.apply_document(std::move(next), why), why);
        return id;
    }
    // Front wall with a doorway, and a screen behind it that keeps the daylight out of the bays.
    void shell()
    {
        const double w = p.width(hall), d = p.depth(), h = p.height, t = p.wall, middle = w / 2, half = p.door_width / 2;
        box({0, 0, 0}, {middle - half, t, h});
        box({middle + half, 0, 0}, {w, t, h});
        box({middle - half, 0, p.door_height}, {middle + half, t, h});
        const double screen = half + p.lane, reach = std::min(screen, middle - t - p.lane);
        box({middle - reach, t + p.lane, 0}, {middle + reach, 2 * t + p.lane, h});
        box({0, t, 0}, {t, d, h});
        box({w - t, t, 0}, {w, d, h});
        box({t, d - t, 0}, {w - t, d, h});
        box({0, 0, h}, {w, p.front(), h + t});
    }
    void bay(std::size_t index)
    {
        const auto &b = hall.bays[index];
        const Vec3 at{p.left(index), p.front(), 0};
        const double gap = p.bay.y * b.open, strip = (p.bay.y - gap) / 2, low = at.x - p.wall, high = at.x + p.bay.x,
                     h = p.height;
        // Its half of the roof borders; the last bay also covers the outer wall.
        const double last = index + 1 == hall.bays.size() ? p.wall : 0;
        box({low, at.y, h}, {high + last, at.y + strip, h + p.wall});
        box({low, at.y + strip + gap, h}, {high + last, p.depth(), h + p.wall});
        if (gap > 0)
        {
            box({low, at.y + strip, h}, {at.x, at.y + strip + gap, h + p.wall});
            if (last > 0)
                box({high, at.y + strip, h}, {high + last, at.y + strip + gap, h + p.wall});
        }
        if (index)
            box({low, at.y, 0}, {at.x, at.y + p.bay.y, h});
        for (const auto &block : b.blocks)
        {
            box(at + block.at, at + block.at + block.size, block.material);
            if (!block.reflects.empty())
                out.mirrors.push_back({origin + at + block.at + block.size * .5, block.reflects});
        }
        for (const auto &spec : b.volumes)
            out.volumes.emplace_back(volume(spec, origin + at + spec.entity.at), spec.entity.classname);
        for (const auto &spec : b.points)
        {
            const auto id = point(spec, origin + at + spec.at);
            if (worldlights::local_light(spec.classname))
                out.lamps.push_back(id);
            else if (spec.classname == "env_cubemap")
                out.cubemaps[b.name] = id;
        }
        if (b.prop)
        {
            const auto model = reference_world_prop(std::min(p.bay.x, p.bay.y) / 3, p.height / 2);
            need(!model.name.empty(), "no small prop was found in the game's map packages");
            point({std::string(rb_class_of_kind_s3("static_prop")), {}, {{"model", model.name}}},
                  origin + at + *b.prop - Vec3{0, 0, model.low.z});
        }
    }
};
bool author(Editor &editor, const Hall &hall, Vec3 origin, std::string &error)
{
    const auto before = editor.document();
    Outcome made;
    try
    {
        Build b{editor, profile(), hall, origin, made};
        b.shell();
        for (std::size_t n = 0; n < hall.bays.size(); ++n)
            b.bay(n);
        outcomes()[hall.name] = std::move(made);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    outcomes()[hall.name] = {error, {}, {}, {}, {}};
    std::string ignored;
    editor.apply_document(before, ignored);
    return false;
}
} // namespace

std::vector<ReferenceExhibit> reference_lighting_exhibits()
{
    const auto &p = profile();
    if (!p.error.empty())
        throw std::runtime_error(p.error);
    outcomes().clear();
    std::vector<ReferenceExhibit> out;
    for (const auto &hall : p.halls)
        out.push_back({hall.name, hall.section, hall.note, p.width(hall), p.depth(),
                       reference_world_surfaces_ready, [&hall](Editor &editor, Vec3 origin, std::string &error) {
                           return author(editor, hall, origin, error);
                       }});
    return out;
}
std::vector<std::string> reference_lighting_check(const Document &document)
{
    const auto &p = profile();
    if (!p.error.empty())
        return {p.error};
    std::map<ObjectId, const Entity *> entities;
    std::vector<const Entity *> cubemaps;
    for (const auto &e : document.entities)
    {
        entities[e.id] = &e;
        if (e.property("classname") == "env_cubemap")
            cubemaps.push_back(&e);
    }
    std::vector<std::string> faults;
    try
    {
        color_lut::self_test();
        bool colored = false;
        for (const auto &e : document.entities)
            if (e.property("classname") == "color_correction" && color_lut::graded(e))
            {
                const auto made = color_lut::entity_file(e, [](const std::string &) { return Bytes{}; });
                colored |= color_lut::inspect(made).largest_change > 0;
            }
        if (!colored)
            faults.push_back("no color_correction with edited colors is on the map");
    }
    catch (const std::exception &e)
    {
        faults.push_back(e.what());
    }
    for (const auto &hall : p.halls)
    {
        const auto it = outcomes().find(hall.name);
        if (it == outcomes().end() || !it->second.why.empty())
        {
            faults.push_back(hall.name + ": " + (it == outcomes().end() ? "never authored" : it->second.why));
            continue;
        }
        for (const auto id : it->second.lamps)
        {
            const auto e = entities.find(id);
            if (e == entities.end())
                faults.push_back(hall.name + ": a lamp is gone");
            else if (!worldlights::placed_light(*e->second) ||
                     (e->second->property("classname") == "light_spot" && !worldlights::authored_light(*e->second).cone))
                faults.push_back(hall.name + ": light " + std::to_string(id) + " would not be baked");
        }
        for (const auto &[id, cls] : it->second.volumes)
            if (const auto e = entities.find(id); e == entities.end() || e->second->brushes.empty() ||
                                                  e->second->property("classname") != cls)
                faults.push_back(hall.name + ": a " + cls + " is gone or lost its shape");
        for (const auto &mirror : it->second.mirrors)
        {
            const auto away = [&](const Entity *e) {
                const auto d = e->origin() - mirror.center;
                return dot(d, d);
            };
            const auto nearest = std::min_element(cubemaps.begin(), cubemaps.end(), [&](const Entity *a, const Entity *b) {
                return away(a) < away(b);
            });
            const auto wanted = it->second.cubemaps.find(mirror.bay);
            if (nearest == cubemaps.end() || wanted == it->second.cubemaps.end() || (*nearest)->id != wanted->second)
                faults.push_back(hall.name + ": a surface is not nearest to the cubemap of bay \"" + mirror.bay + "\"");
        }
    }
    return faults;
}
} // namespace rsr::map
