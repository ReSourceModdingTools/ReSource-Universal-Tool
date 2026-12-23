#pragma once
#include "map_assemblies.hpp"
#include "map_spawn_presets.hpp"
#include "formats/map_spawn_markers.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "formats/map_trigger_compile.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "formats/rb_triggers_profile.hpp"
#include <algorithm>
#include <charconv>
#include <iomanip>
#include <iterator>
#include <locale>
#include <sstream>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <stdexcept>
#include <unordered_set>

namespace rsr::map::spawn_presets
{
// Cable endpoints owned by a multi-part assembly: zipline parts of foundation/profiles/rebuild/assemblies.json (classname and
// script_name measured on vanilla maps), plus the spawn-marker profile's cable while that file is not generated.
inline bool tower_cable(const Entity &e)
{
    const auto cls = e.property("classname"), script = e.property("script_name");
    if (!script.empty() && assemblies::cable_ids().contains(cls + '\x1f' + script))
        return true;
    const auto &t = tower();
    return !t.cable_class.empty() && cls == t.cable_class && script == t.cable_script;
}

inline std::string rest_key(std::size_t i)
{
    return tower().rest_key + std::to_string(i);
}

namespace detail
{
// The tool material of a trigger class's brushes, as brush faces name it.
inline std::string trigger_brush_material(const std::string &classname)
{
    std::string material(rb_triggers::trigger_profile().tool_material(classname));
    for (auto &ch : material)
        ch = ch == '\\' ? '/' : (ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch);
    if (material.empty())
        throw std::runtime_error("The trigger profile has no tool material for " + classname + ".");
    return material;
}
inline bool guid_value(std::string_view text, std::uint64_t &n)
{
    if (text.starts_with("0x") || text.starts_with("0X"))
        text.remove_prefix(2);
    const auto r = std::from_chars(text.data(), text.data() + text.size(), n, 16);
    return !text.empty() && r.ec == std::errc{} && r.ptr == text.data() + text.size() && n != 0;
}
// Rest point keys the assemblies give cable parts.
inline const std::set<std::string, std::less<>> &cable_point_keys()
{
    static const auto keys = [] {
        std::set<std::string, std::less<>> out;
        for (const auto &a : assemblies::all())
            for (const auto &p : a.parts)
                if (p.cable)
                    for (const auto &t : p.rest)
                        for (const auto &pt : t.points)
                            out.insert(pt.first);
        return out;
    }();
    return keys;
}
} // namespace detail

// Assembly cables: every start (a cable with link_to_guid_0) resolves to exactly one cable end, no end is orphaned,
// and origins and rest points are coordinates. Returns the start count. The caller also checks numeric uniqueness
// across all document link GUIDs.
inline std::size_t check_cables(const Document &doc)
{
    std::map<std::uint64_t, const Entity *> ends;
    std::vector<const Entity *> starts;
    for (const auto &e : doc.entities)
    {
        if (!tower_cable(e))
            continue;
        std::uint64_t guid{};
        if (!detail::guid_value(e.property("link_guid"), guid) || !e.brushes.empty() ||
            !spawn_markers::vector_ok(e.property("origin"), true) ||
            (!e.property("angles").empty() && !spawn_markers::vector_ok(e.property("angles"), false)))
            throw std::runtime_error("Incomplete tower cable");
        if (!e.property("link_to_guid_0").empty())
        {
            for (const auto &[key, value] : e.properties)
                if (detail::cable_point_keys().contains(key) && !spawn_markers::vector_ok(value, true))
                    throw std::runtime_error("Tower cable rest point " + key + " is not a position");
            starts.push_back(&e);
        }
        else if (!ends.emplace(guid, &e).second)
            throw std::runtime_error("Duplicate tower endpoint");
    }
    for (auto e : starts)
    {
        std::uint64_t to{};
        auto found = detail::guid_value(e->property("link_to_guid_0"), to) ? ends.find(to) : ends.end();
        if (found == ends.end())
            throw std::runtime_error("Missing tower cable endpoint");
        ends.erase(found);
    }
    if (!ends.empty())
        throw std::runtime_error("Orphan tower endpoint");
    return starts.size();
}

// Places every part of an assembly measured on vanilla maps around a seed at `anchor`, turned by `yaw` degrees, for
// the measured cable length nearest `cable_length` (<= 0: the length most seeds use). Offsets turn with the yaw,
// every part gets a fresh GUID when it carried one (or is a link target), links inside the assembly point at the new
// GUIDs, trigger parts get brushes of their measured convex hulls (a box of the measured half size when the source
// had brush model bounds only), and static props stay prop_static entities.
inline bool place_assembly(Editor &editor, const assemblies::Assembly &rows, Vec3 anchor, double yaw,
                           double cable_length, std::string &message, ObjectId *seed_out = nullptr)
{
    try
    {
        if (rows.parts.empty())
            throw std::runtime_error("The assembly has no parts.");
        // Snap the seed so the trigger compiler can represent box centres exactly.
        anchor = {std::round(anchor.x), std::round(anchor.y), std::round(anchor.z)};
        const double length = assemblies::pick_length(rows, cable_length);
        Document next = editor.document();
        std::size_t ids = rows.parts.size();
        for (const auto &p : rows.parts)
            ids += p.hulls.empty() ? (p.box ? 1 : 0) : p.hulls.size();
        if (!next.next_id || next.next_id > max_object_id - ids)
            throw std::runtime_error("The assembly needs " + std::to_string(ids) + " object IDs.");
        std::unordered_set<std::uint64_t> used;
        for (const auto &e : next.entities)
            for (const auto &[raw, value] : e.properties)
            {
                auto key = raw;
                for (auto &c : key)
                    if (c >= 'A' && c <= 'Z')
                        c = char(c + 32);
                if (key != "link_guid" && !key.starts_with("link_to_guid_"))
                    continue;
                std::uint64_t n{};
                if (!detail::guid_value(value, n))
                    throw std::runtime_error("Resolve invalid map GUIDs before adding an assembly.");
                used.insert(n);
            }
        auto guid = [&] {
            auto n = next.next_id;
            while (!n || !used.insert(n).second)
                ++n;
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << std::hex << std::setfill('0') << std::setw(16) << n;
            return out.str();
        };
        std::vector<bool> target(rows.parts.size());
        for (const auto &p : rows.parts)
            for (const auto &l : p.links)
                target[l.second] = true;
        // A part with a shape is built by the trigger compiler. A shaped part of a class outside the trigger catalog
        // is a brush entity: it is placed with the collision measured on its vanilla brush model, or left out
        // together with the links that point at it when that model could not be carried.
        std::vector<bool> omitted(rows.parts.size());
        std::map<std::string, std::size_t> reasons;
        for (std::size_t i = 0; i < rows.parts.size(); ++i)
        {
            const auto &p = rows.parts[i];
            omitted[i] = (p.box || !p.hulls.empty()) && p.collision.empty() && !find_trigger_class(p.classname);
            if (omitted[i])
                ++reasons[p.left_out.empty() ? "Its brush model collision is not in assemblies.json" : p.left_out];
        }
        const auto left_out = std::size_t(std::count(omitted.begin(), omitted.end(), true));
        std::vector<std::string> guids(rows.parts.size());
        for (std::size_t i = 0; i < rows.parts.size(); ++i)
            if (rows.parts[i].guid || target[i])
                guids[i] = guid();
        const auto number = [](double v) {
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << std::setprecision(9) << (std::abs(v) < 1e-9 ? 0.0 : v);
            return out.str();
        };
        next.entities.reserve(next.entities.size() + rows.parts.size());
        ObjectId seed_id{};
        std::vector<ObjectId> volumes; // placed parts that own trigger brushes
        for (std::size_t i = 0; i < rows.parts.size(); ++i)
        {
            const auto &p = rows.parts[i];
            if (omitted[i])
                continue;
            auto &e = next.entities.emplace_back();
            e.id = next.next_id++;
            if (i == 0)
                seed_id = e.id;
            e.properties = p.keyvalues;
            // "*N" names a brush model of the map the assembly was measured on; here it would be an unrelated one.
            std::erase_if(e.properties, [](const auto &kv) {
                return kv.second.size() > 1 && kv.second.front() == '*' &&
                       kv.second.find_first_not_of("0123456789", 1) == std::string::npos;
            });
            const auto at = anchor + assemblies::turn(assemblies::part_local(rows, i, length), yaw);
            if (!p.collision.empty())
            {
                // The model turns with the entity: origin and angles place it, the collision stays as measured.
                volumes.push_back(e.id);
                e.set_property("origin",
                               spawn_markers::coordinates(at + assemblies::turn(p.brush_origin, yaw)));
                e.set_property("angles",
                               number(p.angles.x) + " " + number(std::remainder(p.angles.y + yaw, 360.0)) + " " +
                                   number(p.angles.z));
                for (std::size_t from = 0, chunk = 0; from < p.collision.size(); from += 160, ++chunk)
                    e.set_property("*coll" + std::to_string(chunk), p.collision.substr(from, 160));
            }
            else if (p.box || !p.hulls.empty())
            {
                const auto material = detail::trigger_brush_material(p.classname);
                volumes.push_back(e.id);
                // Hulls keep their measured shape: every vertex turns with the yaw (unless the shape was measured
                // in world axes), at the precision the profile stores. A hull that is an axis-aligned box after the
                // turn becomes a box brush, any other hull a convex brush of its face planes.
                for (const auto &hull : p.hulls)
                {
                    std::vector<Vec3> v;
                    Vec3 lo{}, hi{};
                    for (const auto local : hull.vertices)
                    {
                        const auto w = at + (p.hull_world ? local : assemblies::turn(local, yaw));
                        v.push_back({std::round(w.x * 1000) / 1000, std::round(w.y * 1000) / 1000,
                                     std::round(w.z * 1000) / 1000});
                        const auto &n = v.back();
                        lo = v.size() == 1 ? n : Vec3{std::min(lo.x, n.x), std::min(lo.y, n.y), std::min(lo.z, n.z)};
                        hi = v.size() == 1 ? n : Vec3{std::max(hi.x, n.x), std::max(hi.y, n.y), std::max(hi.z, n.z)};
                    }
                    std::set<std::array<bool, 3>> corners;
                    bool axial = v.size() == 8 && hull.faces.size() == 6;
                    for (const auto &n : v)
                    {
                        axial = axial && (n.x == lo.x || n.x == hi.x) && (n.y == lo.y || n.y == hi.y) &&
                                (n.z == lo.z || n.z == hi.z);
                        corners.insert({n.x == hi.x, n.y == hi.y, n.z == hi.z});
                    }
                    if (axial && corners.size() == 8)
                    {
                        e.brushes.push_back(make_box(next.next_id++, lo, hi, material));
                        continue;
                    }
                    auto &brush = e.brushes.emplace_back();
                    brush.id = next.next_id++;
                    for (const auto &f : hull.faces)
                    {
                        // Brush planes face out along cross(p2 - p0, p1 - p0); hull faces along cross(b - a, c - a).
                        Face face;
                        face.points = {v[f[0]], v[f[2]], v[f[1]]};
                        face.material = material;
                        brush.faces.push_back(std::move(face));
                    }
                }
                if (p.hulls.empty())
                {
                    // Brush model bounds only: the turned box's bounds, centred on the snapped centre.
                    const double r = yaw * 3.14159265358979323846 / 180, c = std::abs(std::cos(r)),
                                 s = std::abs(std::sin(r));
                    const Vec3 half{c * p.box_half.x + s * p.box_half.y, s * p.box_half.x + c * p.box_half.y,
                                    p.box_half.z};
                    const Vec3 centre{std::round(at.x), std::round(at.y), std::round(at.z)};
                    e.brushes.push_back(make_box(next.next_id++, centre - half, centre + half, material));
                }
            }
            else
            {
                e.set_property("origin", spawn_markers::coordinates(at));
                if (p.turned)
                    e.set_property("angles",
                                   number(p.angles.x) + " " + number(std::remainder(p.angles.y + yaw, 360.0)) + " " +
                                       number(p.angles.z));
            }
            if (!guids[i].empty())
                e.set_property("link_guid", guids[i]);
            for (const auto &[key, part] : p.links)
                if (!omitted[part])
                    e.set_property(key, guids[part]);
            if (const auto *t = assemblies::at_length(p.rest, length))
                for (const auto &[key, local] : t->points)
                    e.set_property(key, spawn_markers::coordinates(anchor + assemblies::turn(local, yaw)));
        }
        std::vector<ZiplinePair> pairs;
        if (!inspect_zipline_pairs(next, pairs, message))
            return false;
        // Every placed trigger must come out of the trigger compiler as a volume (the build path: convex brushes
        // compile from their planes, and a trigger whose collision cannot be encoded is left out and reported).
        bsp::TriggerCompileInput triggers;
        std::vector<std::pair<ObjectId, std::string>> findings;
        if (!bsp::collect_trigger_volumes(next, triggers, message, &findings))
            return false;
        for (const auto id : volumes)
            if (std::none_of(triggers.volumes.begin(), triggers.volumes.end(),
                             [&](const auto &volume) { return volume.entity == id; }))
            {
                const auto why = std::find_if(findings.rbegin(), findings.rend(),
                                              [&](const auto &finding) { return finding.first == id; });
                message = why != findings.rend() ? why->second
                                                 : "trigger entity " + std::to_string(id) + " did not compile.";
                return false;
            }
        if (!editor.apply_document(std::move(next), message))
            return false;
        editor.select(seed_id);
        if (seed_out)
            *seed_out = seed_id;
        message = "Placed " + std::to_string(rows.parts.size() - left_out) + " " + rows.script_name +
                  " parts. Keep them together.";
        for (const auto &[why, count] : reasons)
            message += " Left out " + std::to_string(count) + (count == 1 ? " brush entity. " : " brush entities. ") +
                       why + ".";
        return true;
    }
    catch (const std::exception &ex)
    {
        message = ex.what();
        return false;
    }
}

// The assembly whose seed is the spawn-marker profile's jump tower base (its classname and script_name rows).
inline const assemblies::Assembly *tower_assembly()
{
    std::string cls, script;
    for (const auto &[k, v] : tower().base)
        if (k == "classname")
            cls = v;
        else if (k == "script_name")
            script = v;
    return assemblies::find(cls, script);
}
// Position keys a placed tower carries (they follow a staged placement like origins do).
inline std::vector<std::string> tower_point_keys()
{
    const auto *a = tower_assembly();
    return a ? assemblies::point_keys(*a) : std::vector<std::string>{};
}

// Height of the tower assembly above its base at the cable length most towers use; 0 without assemblies.json.
inline double tower_height()
{
    const auto *a = tower_assembly();
    if (!a)
        return 0;
    Vec3 lo, hi;
    assemblies::extent(*a, assemblies::pick_length(*a, 0), lo, hi);
    return hi.z;
}

inline bool place_tower(Editor &editor, Vec3 anchor, std::string &message, double yaw = 0, double cable_length = 0)
{
    const auto *a = tower_assembly();
    if (!a)
    {
        message = "foundation/profiles/rebuild/assemblies.json has no jump tower assembly; run map-harvest-presets --assemblies "
                  "on the vanilla maps.";
        return false;
    }
    return place_assembly(editor, *a, anchor, yaw, cable_length, message);
}
// Places a scripted marker of spawn-markers.json with everything that belongs to it.
inline bool place_scripted(Editor &editor, const std::string &label, Vec3 at, std::string &message)
{
    const auto &p = spawn_markers::profile();
    for (const auto &[name, rows] : p.scripted)
        if (name == label)
        {
            std::vector<Entity> entities(1);
            entities.front().properties = rows;
            entities.front().set_property("origin", spawn_markers::coordinates(at));
            if (const auto own = p.companions.find(label); own != p.companions.end())
                for (const auto &c : own->second)
                {
                    Entity e{};
                    e.properties = c.rows;
                    const auto origin = at + c.offset;
                    if (c.box)
                    {
                        try
                        {
                            // A volume is its brush; insert_entities numbers it.
                            e.brushes.push_back(make_box(0, origin + c.low, origin + c.high,
                                                         detail::trigger_brush_material(e.property("classname"))));
                        }
                        catch (const std::exception &ex)
                        {
                            message = label + ": " + ex.what();
                            return false;
                        }
                    }
                    else
                        e.set_property("origin", spawn_markers::coordinates(origin));
                    entities.push_back(std::move(e));
                }
            std::vector<ObjectId> ids;
            return editor.insert_entities({}, std::move(entities), ids, message);
        }
    message = "spawn-markers.json has no scripted marker labelled " + label;
    return false;
}
} // namespace rsr::map::spawn_presets
