// ReBuild NPCs, scripted encounters and graph sources.
#include "foundation/map_pak_lists.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/map_entity_output.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <deque>
#include <map>
#include "formats/map_npc_authoring.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include "formats/asset_locator.hpp"
#include "formats/map_compile_panel.hpp"
#include "foundation/game_session.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace rsr::map
{
namespace
{
// foundation/profiles/rebuild/npc-points.json (resource-npc-points-v1). Actor classes
// come from the entity schema: factories whose datamap chain includes actor_base.
struct FieldRule
{
    std::vector<std::string> classes, prefixes, except;
    bool actors{}, negate{}, exclusive{};
    std::vector<std::pair<std::string, std::string>> fields;
};
struct NpcData
{
    std::deque<std::string> text;
    std::vector<NpcPointProfile> catalog;
    std::set<std::string, std::less<>> actors;
    std::map<std::string, std::string, std::less<>> native_points, native_prefixes;
    std::map<std::string, std::vector<std::string_view>, std::less<>> ai_settings;
    std::vector<std::string> reserved_keys;
    std::map<std::string, std::vector<std::string>, std::less<>> reserved_by_class;
    std::vector<FieldRule> rules;
    std::string_view keep(std::string_view s) { return text.emplace_back(s); }
};
NpcPointReadiness readiness_of(std::string_view s)
{
    if (s == "ManualCoverData")
        return NpcPointReadiness::ManualCoverData;
    if (s == "RequiresAiGraph")
        return NpcPointReadiness::RequiresAiGraph;
    return NpcPointReadiness::PointDataExperimental;
}
std::string humanize(std::string_view name)
{
    std::string out;
    bool start = true;
    for (char c : name.starts_with("npc_") ? name.substr(4) : name)
    {
        if (c == '_')
        {
            out += ' ';
            start = true;
            continue;
        }
        out += start && c >= 'a' && c <= 'z' ? char(c - 32) : c;
        start = false;
    }
    return out;
}
const NpcData &npc_data()
{
    static const NpcData data = [] {
        NpcData d;
        const auto *root = rb_profile_json("rebuild/npc-points.json");
        if (!root || rb_profile::text(*root, "schema") != "resource-npc-points-v1")
            return d;
        using rb_profile::member;
        auto row = [&](const rapidjson::Value &r) {
            return NpcPointProfile{d.keep(rb_profile::text(r, "classname")), d.keep(rb_profile::text(r, "label")),
                                   d.keep(rb_profile::text(r, "description")),
                                   d.keep(rb_profile::text(r, "requirements")),
                                   readiness_of(rb_profile::text(r, "readiness"))};
        };
        std::vector<NpcPointProfile> points, actors;
        if (const auto *rows = member(root, "points"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                points.push_back(row(r));
        const auto base = rb_profile::text(*root, "actor_base");
        const auto exclude = rb_profile::strings(member(root, "actor_exclude"));
        const auto *actor = member(root, "actor");
        const auto *labels = member(root, "actor_labels");
        if (actor && !base.empty())
            for (const auto &cls : rb_entity_schema_s3())
            {
                if (std::find(exclude.begin(), exclude.end(), cls.classname) != exclude.end())
                    continue;
                if (std::none_of(cls.fields.begin(), cls.fields.end(),
                                 [&](const auto &f) { return f.declared_by == base; }))
                    continue;
                const auto name = d.keep(cls.classname);
                auto label = labels ? rb_profile::text(*labels, std::string(name).c_str()) : std::string_view{};
                actors.push_back({name, label.empty() ? d.keep(humanize(name)) : d.keep(label),
                                  d.keep(rb_profile::text(*actor, "description")),
                                  d.keep(rb_profile::text(*actor, "requirements")),
                                  readiness_of(rb_profile::text(*actor, "readiness"))});
                d.actors.emplace(name);
            }
        const auto at =
            std::min<std::size_t>(points.size(), std::size_t(rb_profile::real(*root, "actor_insert_at", 0)));
        d.catalog.assign(points.begin(), points.begin() + std::ptrdiff_t(at));
        d.catalog.insert(d.catalog.end(), actors.begin(), actors.end());
        d.catalog.insert(d.catalog.end(), points.begin() + std::ptrdiff_t(at), points.end());
        auto pairs = [&](const char *key, auto &out) {
            if (const auto *m = member(root, key); m && m->IsObject())
                for (auto i = m->MemberBegin(); i != m->MemberEnd(); ++i)
                    out[i->name.GetString()] = std::string(rb_profile::text(i->value));
        };
        pairs("native_points", d.native_points);
        pairs("native_prefixes", d.native_prefixes);
        if (const auto *m = member(root, "ai_settings"); m && m->IsObject())
            for (auto i = m->MemberBegin(); i != m->MemberEnd(); ++i)
            {
                auto &out = d.ai_settings[i->name.GetString()];
                for (const auto &n : rb_profile::strings(&i->value))
                    out.push_back(d.keep(n));
            }
        d.reserved_keys = rb_profile::strings(member(root, "reserved_keys"));
        if (const auto *m = member(root, "reserved_keys_by_class"); m && m->IsObject())
            for (auto i = m->MemberBegin(); i != m->MemberEnd(); ++i)
                d.reserved_by_class[i->name.GetString()] = rb_profile::strings(&i->value);
        if (const auto *rules = member(root, "field_rules"); rules && rules->IsArray())
            for (const auto &r : rules->GetArray())
            {
                FieldRule rule{rb_profile::strings(member(&r, "classes")), rb_profile::strings(member(&r, "prefixes")),
                               rb_profile::strings(member(&r, "except"))};
                auto flag = [&](const char *k) {
                    const auto *v = member(&r, k);
                    return v && v->IsBool() && v->GetBool();
                };
                rule.actors = flag("actors");
                rule.negate = flag("not");
                rule.exclusive = flag("exclusive");
                if (const auto *f = member(&r, "fields"); f && f->IsArray())
                    for (const auto &x : f->GetArray())
                        if (x.IsArray() && x.Size() == 2 && x[0].IsString() && x[1].IsString())
                            rule.fields.emplace_back(x[0].GetString(), x[1].GetString());
                d.rules.push_back(std::move(rule));
            }
        return d;
    }();
    return data;
}
std::string_view native_point(std::string_view name)
{
    const auto &d = npc_data();
    if (auto it = d.native_points.find(name); it != d.native_points.end())
        return it->second;
    for (const auto &[prefix, native] : d.native_prefixes)
        if (name.starts_with(prefix))
            return native;
    return name;
}
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
std::string lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
bool identifier(const std::string &s)
{
    if (s.empty())
        return false;
    for (unsigned char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}
void bounded(double n, double a, double b)
{
    need(std::isfinite(n) && n >= a && n <= b, "NPC point value exceeds admitted finite range");
}
std::string number(double n)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << n;
    return s.str();
}
std::string vector_text(Vec3 p)
{
    return number(p.x) + " " + number(p.y) + " " + number(p.z);
}
double real(std::string_view s)
{
    need(!s.empty(), "Invalid NPC point number");
    double n{};
    auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    need(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(n), "Invalid finite NPC point number");
    return n;
}
Vec3 point(const std::string &s)
{
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    Vec3 p;
    std::string extra;
    need(bool(in >> p.x >> p.y >> p.z) && !(in >> extra), "NPC point vector needs exactly three components");
    return p;
}
bool flag(const std::string &s)
{
    need(s == "0" || s == "1", "NPC point boolean must be 0 or 1");
    return s == "1";
}
void staging(const Document &d)
{
    const std::size_t limit = Editor::history_budget;
    std::size_t used = sizeof(Document);
    auto add = [&](std::size_t n) {
        need(n <= limit - used, "NPC point update exceeds the editor history budget");
        used += n;
    };
    add(d.entities.size() * sizeof(Entity));
    add(d.terrains.size() * sizeof(TerrainMesh));
    for (const auto &e : d.entities)
    {
        add(e.properties.size() * sizeof(std::pair<std::string, std::string>));
        add(e.brushes.size() * sizeof(Brush));
        for (const auto &[k, v] : e.properties)
        {
            add(k.size());
            add(v.size());
            add(64);
        }
        for (const auto &b : e.brushes)
        {
            add(b.faces.size() * sizeof(Face));
            for (const auto &f : b.faces)
            {
                add(f.material.size());
                add(32);
            }
        }
    }
    for (const auto &t : d.terrains)
    {
        add(t.vertices.size() * sizeof(TerrainVertex));
        add(t.triangles.size() * sizeof(TerrainTriangle));
        add(t.materials.size() * sizeof(std::string));
        for (const auto &m : t.materials)
        {
            add(m.size());
            add(32);
        }
    }
}
void unique_name(const Document &d, std::string_view name, ObjectId except)
{
    if (name.empty())
        return;
    const auto canonical = lower(std::string(name));
    for (const auto &e : d.entities)
        if (e.id != except)
            need(lower(e.property("targetname")) != canonical,
                 "NPC goal name already exists; choose a unique targetname");
}
}
std::span<const NpcPointProfile> npc_point_catalog()
{
    return npc_data().catalog;
}
std::span<const std::string_view> npc_ai_settings(std::string_view classname)
{
    const auto &d = npc_data();
    if (auto it = d.ai_settings.find(classname); it != d.ai_settings.end())
        return it->second;
    return {};
}
const rapidjson::Value *npc_draft_defaults()
{
    return rb_profile::member(rb_profile_json("rebuild/npc-points.json"), "draft_defaults");
}
std::vector<std::pair<std::string, std::string>> npc_point_defaults(std::string_view classname, const Vec3 &origin)
{
    std::vector<std::pair<std::string, std::string>> out;
    const auto *d = npc_draft_defaults();
    if (!d)
        return out;
    const std::string cls(classname);
    if (const auto *row = rb_profile::member(rb_profile::member(d, "class"), cls.c_str()); row && row->IsObject())
        for (auto i = row->MemberBegin(); i != row->MemberEnd(); ++i)
            out.emplace_back(i->name.GetString(), std::string(rb_profile::text(i->value)));
    if (const auto *fields = rb_profile::member(d, "field"); fields && fields->IsObject())
        for (const auto &field : npc_point_fields(classname))
        {
            const std::string key(field.first);
            if (const auto *v = rb_profile::member(fields, key.c_str());
                v && v->IsString() &&
                std::none_of(out.begin(), out.end(), [&](const auto &f) { return f.first == key; }))
                out.emplace_back(key, v->GetString());
        }
    if (const auto *off = rb_profile::member(rb_profile::member(d, "end_offset"), cls.c_str());
        off && off->IsArray() && off->Size() == 3)
    {
        std::ostringstream end;
        end.imbue(std::locale::classic());
        end << origin.x + (*off)[0].GetDouble() << ' ' << origin.y + (*off)[1].GetDouble() << ' '
            << origin.z + (*off)[2].GetDouble();
        out.emplace_back("end", end.str());
    }
    return out;
}
bool npc_point_named(std::string_view classname)
{
    const auto names = rb_profile::strings(rb_profile::member(npc_draft_defaults(), "named_classes"));
    return std::find(names.begin(), names.end(), classname) != names.end();
}
const std::vector<std::string> &npc_squad_stages()
{
    static const std::vector<std::string> stages{"patrol", "cover",  "spread", "regroup",
                                                 "attack", "defend", "alert",  "relax"};
    return stages;
}
bool npc_actor_class(std::string_view classname)
{
    return npc_data().actors.contains(classname);
}
const NpcPointProfile *find_npc_point_profile(std::string_view classname)
{
    for (const auto &p : npc_data().catalog)
        if (p.classname == classname)
            return &p;
    return nullptr;
}
namespace
{
using Field = std::pair<std::string_view, std::string_view>;
bool reserved(std::string_view cls, const std::string &k)
{
    const auto &d = npc_data();
    if (k == "editorclass" && native_point(cls) != cls)
        return true;
    if (std::find(d.reserved_keys.begin(), d.reserved_keys.end(), k) != d.reserved_keys.end())
        return true;
    const auto it = d.reserved_by_class.find(cls);
    return it != d.reserved_by_class.end() && std::find(it->second.begin(), it->second.end(), k) != it->second.end();
}
bool applies(const FieldRule &rule, std::string_view cls)
{
    if (std::find(rule.except.begin(), rule.except.end(), cls) != rule.except.end())
        return false;
    const bool hit =
        std::find(rule.classes.begin(), rule.classes.end(), cls) != rule.classes.end() ||
        std::any_of(rule.prefixes.begin(), rule.prefixes.end(), [&](const auto &p) { return cls.starts_with(p); }) ||
        (rule.actors && npc_data().actors.contains(cls));
    return hit != rule.negate;
}
std::vector<Field> field_list(std::string_view cls)
{
    std::vector<Field> result;
    std::set<std::string> seen;
    auto add = [&](std::string_view key, std::string_view label) {
        auto k = lower(std::string(key));
        if (!reserved(cls, k) && seen.insert(k).second)
            result.emplace_back(key, label);
    };
    for (const auto &rule : npc_data().rules)
    {
        if (!applies(rule, cls))
            continue;
        if (rule.exclusive)
        {
            for (const auto &[key, label] : rule.fields)
                result.emplace_back(key, label);
            return result;
        }
        for (const auto &[key, label] : rule.fields)
            add(key, label);
    }
    // Preserve the registered spelling, including inherited and embedded keys.
    if (const auto *schema = rb_find_entity_s3(native_point(cls)))
        for (const auto &field : schema->fields)
            if (field.is_key() && !field.is_output() && field.declared_by != "CBaseEntity")
                add(field.name, field.name);
    return result;
}
int unsigned_field(const std::string &s, int limit, const char *why)
{
    int n{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
    need(r.ec == std::errc{} && r.ptr == s.data() + s.size() && n >= 0 && n <= limit, why);
    return n;
}
void check_fields(const NpcPointDraft &d)
{
    std::set<std::string> seen;
    for (const auto &[key, v] : d.fields)
    {
        const auto k = lower(key);
        need(identifier(key) && !reserved(d.classname, k), "Invalid or reserved NPC key");
        need(entity_output::token(v), "Invalid NPC field value");
        need(seen.insert(k).second || entity_output::event_key(key, d.classname) || rb_is_output_s3(d.classname, key),
             "Duplicate NPC field");
    }
    auto value = [&](std::string_view name) -> std::string {
        for (const auto &[key, v] : d.fields)
            if (lower(key) == name)
                return v;
        return {};
    };
    if (d.classname == "rb_ain_script")
    {
        auto numeric = [&](const char *key, auto &out) {
            auto raw = value(key);
            if (raw.empty())
                return;
            auto end = raw.data() + raw.size();
            auto r = std::from_chars(raw.data(), end, out);
            need(r.ec == std::errc{} && r.ptr == end, "Invalid script node version or bit field");
        };
        std::int32_t version{};
        std::uint64_t bits{};
        numeric("script_version", version);
        numeric("script_bits", bits);
    }
    const auto &nav = ai_navigation_profile();
    const auto hull_text = "Hull mask must be 1-" + std::to_string(nav.all_hulls);
    auto hull_mask = [&] {
        const auto mask = unsigned_field(value("hull_mask"), int(std::min<std::uint32_t>(nav.all_hulls, 0x7fffffffu)),
                                         hull_text.c_str());
        need(mask > 0, hull_text.c_str());
    };
    constexpr int traverse_max = int(nav_traverse_types) - 1;
    if (d.classname == nav.jump_class)
    {
        const auto end = point(value("end"));
        for (auto n : {end.x, end.y, end.z})
            bounded(n, -nav.extent, nav.extent);
        need(end.x != d.origin.x || end.y != d.origin.y || end.z != d.origin.z,
             "Jump needs distinct start and end positions");
        if (seen.contains("radius"))
            bounded(real(value("radius")), nav.radius_min, nav.radius_max);
        if (seen.contains("hull_mask"))
            hull_mask();
        if (seen.contains("bidirectional"))
            flag(value("bidirectional"));
        if (seen.contains("traverse_type"))
            need(unsigned_field(value("traverse_type"), traverse_max, "Invalid jump traversal type") !=
                     int(nav_reserved_traverse),
                 "This traversal type is reserved");
    }
    if (d.classname == nav.exclusion_class || d.classname == nav.area_class)
    {
        const auto a = point(value("mins")), b = point(value("maxs"));
        for (auto n : {a.x, a.y, a.z, b.x, b.y, b.z})
            bounded(n, -nav.extent, nav.extent);
        need(a.x < b.x && a.y < b.y && a.z < b.z, "Each box minimum must be below its maximum");
        if (seen.contains("hull_mask"))
            hull_mask();
    }
    for (const char *key : {"rb_npc_ai_off", "rb_npc_friendly", "rb_npc_jobs", "rb_npc_wander", "rb_spawn_now"})
        if (seen.contains(key))
            flag(value(key));
    if (d.classname == "rb_npc_squad_cycle")
    {
        need(!value("squadname").empty(), "Enter the squad name");
        const auto &known = npc_squad_stages();
        std::istringstream stages(value("stages"));
        std::string stage;
        std::size_t count = 0;
        for (; stages >> stage; ++count)
            need(std::find(known.begin(), known.end(), stage) != known.end(),
                 "Stages are patrol, cover, spread, regroup, attack, defend, alert and relax");
        need(count > 0, "Enter at least 1 stage");
        need(real(value("stage_time")) > 0, "Seconds per stage must be above 0");
        if (seen.contains("show_stage"))
            flag(value("show_stage"));
    }
    if (d.classname == "spawner")
        need(identifier(value("spawnclass")), "Enter the class to spawn");
    if (d.classname == "traverse")
        unsigned_field(value("traversetype"), traverse_max, "Set a valid traversal type");
    if (d.classname == "info_node_link")
    {
        const auto a = unsigned_field(value("startnode"), 2147483647, "Set a nonnegative start node ID");
        const auto b = unsigned_field(value("endnode"), 2147483647, "Set a nonnegative end node ID");
        need(a != b, "Link endpoints must be different");
    }
}
}
std::span<const Field> npc_point_fields(std::string_view classname)
{
    static const auto lists = [] {
        std::map<std::string_view, std::vector<Field>> all;
        for (const auto &p : npc_data().catalog)
            all.emplace(p.classname, field_list(p.classname));
        return all;
    }();
    if (auto it = lists.find(classname); it != lists.end())
        return it->second;
    return {};
}
bool validate_npc_point_draft(const NpcPointDraft &d, std::string &error)
{
    try
    {
        error.clear();
        need(find_npc_point_profile(d.classname), "Unsupported NPC point class");
        check_fields(d);
        need((d.classname != "assault_assaultpoint" && d.targetname.empty()) || identifier(d.targetname),
             "NPC point targetname must be a bounded identifier");
        need(d.script_name.empty() || identifier(d.script_name), "Invalid NPC point script name");
        const double extent = ai_navigation_profile().extent;
        for (double n : {d.origin.x, d.origin.y, d.origin.z})
            bounded(n, -extent, extent);
        for (double n : {d.angles.x, d.angles.y, d.angles.z})
            bounded(n, -360, 360);
        bounded(d.diversion_radius, 0, 2 * extent);
        bounded(d.arrival_tolerance, 0, 2 * extent);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool npc_point_placement_readiness(const NpcPointDraft &d, std::string &error)
{
    return validate_npc_point_draft(d, error);
}
bool encode_npc_point(const NpcPointDraft &d, ObjectId id, Entity &output, std::string &error)
{
    try
    {
        if (!npc_point_placement_readiness(d, error))
            return false;
        need(id > 0 && id <= max_object_id, "Invalid NPC point identity");
        Entity next;
        next.id = id;
        const auto native = native_point(d.classname);
        next.properties = {
            {"classname", std::string(native)}, {"origin", vector_text(d.origin)}, {"angles", vector_text(d.angles)}};
        if (native != d.classname)
            next.properties.emplace_back("editorclass", d.classname);
        if (!d.targetname.empty())
            next.properties.emplace_back("targetname", d.targetname);
        if (d.classname == "assault_assaultpoint")
        {
            next.properties.emplace_back("allowdiversionradius", number(d.diversion_radius));
            next.properties.emplace_back("arrivaltolerance", number(d.arrival_tolerance));
            next.properties.emplace_back("faceAssaultPointAngles", d.face_angles ? "1" : "0");
            next.properties.emplace_back("finalDestination", d.final_destination ? "1" : "0");
        }
        if (!d.script_name.empty())
            next.properties.emplace_back("script_name", d.script_name);
        next.properties.insert(next.properties.end(), d.fields.begin(), d.fields.end());
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool inspect_npc_point(const Document &doc, ObjectId id, NpcPointDraft &output, std::string &error)
{
    try
    {
        error.clear();
        need(id > 0 && id <= max_object_id, "Invalid NPC point inspection identity");
        staging(doc);
        const Entity *entity = nullptr;
        for (const auto &e : doc.entities)
            if (e.id == id)
            {
                need(!entity, "Ambiguous NPC point identity");
                entity = &e;
            }
        need(entity, "NPC point does not exist in this document");
        need(entity->brushes.empty() && entity->properties.size() <= 4105, "Expected a bounded NPC point entity");
        NpcPointDraft next;
        next.targetname.clear();
        next.classname = entity->property("classname");
        const auto variant = entity->property("editorclass");
        if (variant != next.classname && native_point(variant) == next.classname && find_npc_point_profile(variant))
            next.classname = variant;
        std::set<std::string> seen;
        for (const auto &[key, value] : entity->properties)
        {
            const auto k = lower(key);
            if (!reserved(next.classname, k))
            {
                next.fields.emplace_back(key, value);
                continue;
            }
            need(seen.insert(k).second, "Duplicate NPC point field");
            if (k == "origin")
                next.origin = point(value);
            else if (k == "angles")
                next.angles = point(value);
            else if (k == "targetname")
                next.targetname = value;
            else if (k == "script_name")
                next.script_name = value;
            else if (k == "allowdiversionradius")
                next.diversion_radius = real(value);
            else if (k == "arrivaltolerance")
                next.arrival_tolerance = real(value);
            else if (k == "faceassaultpointangles")
                next.face_angles = flag(value);
            else if (k == "finaldestination")
                next.final_destination = flag(value);
        }
        need(seen.contains("classname") && seen.contains("origin"), "NPC point needs explicit classname and origin");
        if (!npc_point_placement_readiness(next, error))
            return false;
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool place_npc_point(Editor &editor, const NpcPointDraft &draft, std::uint64_t revision, ObjectId &created,
                     std::string &error)
{
    try
    {
        error.clear();
        need(editor.revision() == revision, "NPC point placement is stale; inspect the document again");
        if (!npc_point_placement_readiness(draft, error))
            return false;
        const auto &source = editor.document();
        staging(source);
        unique_name(source, draft.targetname, 0);
        const auto id = source.next_id;
        Entity entity;
        if (!encode_npc_point(draft, id, entity, error))
            return false;
        Document next = source;
        next.entities.push_back(std::move(entity));
        next.next_id = id + 1;
        if (!editor.apply_document(std::move(next), error))
            return false;
        created = id;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool edit_npc_point(Editor &editor, ObjectId id, const NpcPointDraft &draft, std::uint64_t revision, std::string &error)
{
    try
    {
        error.clear();
        need(editor.revision() == revision, "NPC point edit is stale; inspect it again");
        if (!npc_point_placement_readiness(draft, error))
            return false;
        const auto &source = editor.document();
        NpcPointDraft old;
        if (!inspect_npc_point(source, id, old, error))
            return false;
        need(old.classname == draft.classname, "NPC point update cannot change the native class");
        if (old.targetname != draft.targetname)
            unique_name(source, draft.targetname, id);
        Entity entity;
        if (!encode_npc_point(draft, id, entity, error))
            return false;
        auto at =
            std::find_if(source.entities.begin(), source.entities.end(), [&](const auto &e) { return e.id == id; });
        if (at->properties == entity.properties)
            return false;
        Document next = source;
        next.entities[std::size_t(at - source.entities.begin())] = std::move(entity);
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

// ---- NPC game data ------------------------------------------------------------------------------------------------
// Everything below is read from the installed game; foundation/profiles/rebuild/npc-game-data.json only says where it lives and
// which keys carry it.
namespace rsr::map
{
namespace npc_game
{
namespace fs = std::filesystem;
struct Rule
{
    std::vector<std::string> search, mod_search;
    std::string folder, index, import_key, class_key, model_key, hull_key, base_key, constants, prefix;
    std::size_t stride{}, name_at{}, mins_at{}, maxs_at{}, nav_at{};
    bool ok{};
};
const Rule &rule()
{
    static const Rule r = [] {
        Rule out;
        using rb_profile::member;
        const auto *root = rb_profile_json("rebuild/npc-game-data.json");
        const auto *ai = member(root, "aisettings");
        const auto *hulls = member(root, "hulls");
        const auto *record = member(hulls, "record");
        if (!ai || !hulls || !record)
            return out;
        auto text = [](const rapidjson::Value *v, const char *k) { return std::string(rb_profile::text(*v, k)); };
        auto at = [&](const char *k) { return std::size_t(rb_profile::real(*record, k, 0)); };
        out.search = rb_profile::strings(member(ai, "search"));
        out.mod_search = rb_profile::strings(member(ai, "mod_search"));
        out.folder = text(ai, "folder");
        out.index = text(ai, "index");
        out.import_key = text(ai, "import_key");
        out.class_key = text(ai, "class_key");
        out.model_key = text(ai, "model_key");
        out.hull_key = text(ai, "hull_key");
        out.base_key = text(ai, "base_key");
        out.constants = text(hulls, "constants");
        out.prefix = text(hulls, "prefix");
        out.stride = at("stride");
        out.name_at = at("name");
        out.mins_at = at("mins");
        out.maxs_at = at("maxs");
        out.nav_at = at("navmesh");
        out.ok = !out.index.empty() && !out.class_key.empty() && out.stride;
        return out;
    }();
    return r;
}
bool read_file(const fs::path &path, std::string &out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
bool same(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}
// Source KeyValues: quoted or bare tokens, // comments, nested blocks, [$condition] tags (conditional keys skipped).
struct Kv
{
    std::string key, value;
    bool block{}, conditional{};
    std::vector<Kv> children;
};
struct KvReader
{
    std::string_view s;
    std::size_t i = 0;
    enum Tok
    {
        End,
        Text,
        Open,
        Close,
        Condition
    };
    void space(bool lines = true)
    {
        while (i < s.size())
        {
            const char c = s[i];
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '/')
                while (i < s.size() && s[i] != '\n')
                    ++i;
            else if (c == ' ' || c == '\t' || c == '\r' || (lines && c == '\n'))
                ++i;
            else
                break;
        }
    }
    Tok next(std::string &out, bool lines = true)
    {
        space(lines);
        out.clear();
        if (i >= s.size() || (!lines && s[i] == '\n'))
            return End;
        const char c = s[i];
        if (c == '{' || c == '}')
            return ++i, c == '{' ? Open : Close;
        if (c == '[')
        {
            const auto e = s.find(']', i);
            out = s.substr(i, e == std::string_view::npos ? std::string_view::npos : e - i + 1);
            i = e == std::string_view::npos ? s.size() : e + 1;
            return Condition;
        }
        if (c == '"')
        {
            for (++i; i < s.size() && s[i] != '"'; ++i)
                out += s[i] == '\\' && i + 1 < s.size() ? s[++i] : s[i];
            ++i;
            return Text;
        }
        while (i < s.size() && !std::strchr(" \t\r\n{}\"[", s[i]))
            out += s[i++];
        return Text;
    }
    void block(std::vector<Kv> &out, int depth)
    {
        std::string key, value;
        for (;;)
        {
            const auto t = next(key);
            if (t == End || t == Close)
                return;
            if (t != Text)
            {
                if (t == Open && depth < 64)
                {
                    std::vector<Kv> skipped;
                    block(skipped, depth + 1);
                }
                continue;
            }
            Kv kv{key};
            auto v = next(value);
            if (v == Condition)
                kv.conditional = true, v = next(value);
            if (v == Open)
            {
                kv.block = true;
                if (depth < 64)
                    block(kv.children, depth + 1);
            }
            else if (v == Text)
            {
                kv.value = value;
                std::string tag;
                const auto at = i;
                if (next(tag, false) == Condition)
                    kv.conditional = true;
                else
                    i = at;
            }
            else
                return;
            out.push_back(std::move(kv));
        }
    }
};
std::vector<Kv> parse_kv(std::string_view text)
{
    KvReader r{text};
    std::vector<Kv> out;
    r.block(out, 0);
    return out;
}
// Settings name -> unconditional scalar keys, in index order; bases: the files each settings file includes through
// the KeyValues base directive (Rule::base_key), by stem, read from the same folder whether or not the index imports
// them.
struct Raw
{
    std::vector<std::string> order;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> keys;
    std::unordered_map<std::string, std::vector<std::string>> bases;
};
// Reads one settings file (and, through the base directive, every file it includes) into raw under its stem.
// Returns false when it has no settings block. Included files are stored but not added to the index order.
bool read_settings_file(const fs::path &folder, const fs::path &file, const Rule &r, Raw &out, bool indexed,
                        std::size_t depth = 0)
{
    const auto name = file.stem().string();
    if (out.keys.contains(name))
    {
        if (indexed && std::find(out.order.begin(), out.order.end(), name) == out.order.end())
            out.order.push_back(name);
        return true;
    }
    std::string body;
    if (!read_file(file, body))
        return false;
    std::vector<std::string> bases;
    const std::unordered_map<std::string, std::string> *block = nullptr;
    auto &keys = out.keys[name];
    for (const auto &node : parse_kv(body))
    {
        if (!node.block)
        {
            // Included files live beside the including one (KeyValues #base is relative to it); depth bounds a cycle.
            if (!r.base_key.empty() && same(node.key, r.base_key) && !node.value.empty() &&
                depth <= out.keys.size() &&
                read_settings_file(folder, folder / fs::path(node.value), r, out, false, depth + 1))
                bases.push_back(fs::path(node.value).stem().string());
            continue;
        }
        if (block || node.children.empty())
            continue;
        for (const auto &c : node.children)
            if (!c.block && !c.conditional)
                keys[c.key] = c.value;
        block = &keys;
    }
    if (!block && bases.empty())
    {
        out.keys.erase(name);
        return false;
    }
    if (!bases.empty())
        out.bases[name] = std::move(bases);
    if (indexed)
        out.order.push_back(name);
    return true;
}
Raw read_settings(const fs::path &game, const Rule &r, std::string &error)
{
    Raw out;
    std::error_code ec;
    for (const auto &sub : r.search)
    {
        const auto folder = (sub.empty() ? game : game / fs::path(sub)) / fs::path(r.folder);
        std::string text;
        if (!fs::is_regular_file(folder / r.index, ec) || !read_file(folder / r.index, text))
            continue;
        for (const auto &top : parse_kv(text))
            for (const auto &entry : top.children)
            {
                if (entry.block || !same(entry.key, r.import_key) || entry.value.empty())
                    continue;
                read_settings_file(folder, folder / fs::path(entry.value), r, out, true);
            }
    }
    if (out.order.empty())
        error = "The game folder has no NPC settings (" + r.folder + "/" + r.index + ").";
    return out;
}
// Key of a settings file as the engine merges it: its own keys, then those of the files it includes through the base
// directive (each merged the same way, first include first), cycle-safe. Empty when none has it.
const std::string *merged_key(const Raw &raw, const std::string &name, const std::string &key, std::size_t depth = 0)
{
    const auto s = raw.keys.find(name);
    if (s == raw.keys.end() || depth > raw.keys.size())
        return nullptr;
    for (const auto &[k, v] : s->second)
        if (same(k, key))
            return &v;
    if (const auto b = raw.bases.find(name); b != raw.bases.end())
        for (const auto &base : b->second)
            if (const auto *v = merged_key(raw, base, key, depth + 1))
                return v;
    return nullptr;
}
// Key of a settings file (merged with its includes), else of the settings its BaseClass names (the engine's
// inheritance), cycle-safe.
std::string inherited(const Raw &raw, const Rule &r, std::string name, const std::string &key)
{
    for (std::size_t hops = 0; hops <= raw.keys.size(); ++hops)
    {
        if (const auto *v = merged_key(raw, name, key))
            return *v;
        const auto *base = merged_key(raw, name, r.class_key);
        if (!base || base->empty() || same(*base, name))
            return {};
        name = *base;
    }
    return {};
}
// HULL_* constants (name, value) the game's code constants declare.
std::vector<std::pair<std::string, int>> hull_constants(const fs::path &game, const Rule &r)
{
    std::vector<std::pair<std::string, int>> out;
    for (const auto &sub : r.search)
    {
        std::string text;
        if (!read_file((sub.empty() ? game : game / fs::path(sub)) / r.constants, text))
            continue;
        for (std::size_t at = text.find(r.prefix); at != std::string::npos; at = text.find(r.prefix, at + 1))
        {
            if (at && (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_'))
                continue;
            auto end = at;
            while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_'))
                ++end;
            auto eq = text.find_first_not_of(" \t", end);
            if (eq == std::string::npos || text[eq] != '=')
                continue;
            const auto digits = text.find_first_not_of(" \t", eq + 1);
            int value = 0;
            if (digits == std::string::npos ||
                std::from_chars(text.data() + digits, text.data() + text.size(), value).ec != std::errc{})
                continue;
            out.emplace_back(text.substr(at, end - at), value);
        }
        if (!out.empty())
            break;
    }
    return out;
}
// Engine hull records, found through the pointer to each constant's name string in the game executable.
std::vector<NpcHullInfo> read_hulls(const fs::path &exe, const std::vector<std::pair<std::string, int>> &names,
                                    const Rule &r, std::string &error)
{
    std::vector<NpcHullInfo> out;
    std::string d;
    if (names.empty() || !read_file(exe, d) || d.size() < 0x400)
    {
        error = "The game's hull table could not be read.";
        return out;
    }
    auto u16 = [&](std::size_t o) { return o + 2 <= d.size() ? std::uint16_t(std::uint8_t(d[o]) | std::uint8_t(d[o + 1]) << 8) : std::uint16_t(0); };
    auto u32 = [&](std::size_t o) {
        std::uint32_t v = 0;
        if (o + 4 <= d.size())
            std::memcpy(&v, d.data() + o, 4);
        return v;
    };
    const std::size_t pe = u32(0x3c);
    if (pe + 24 > d.size() || u32(pe) != 0x4550 || u16(pe + 24) != 0x20b)
    {
        error = "The game executable is not a 64-bit Windows image.";
        return out;
    }
    std::uint64_t base = 0;
    std::memcpy(&base, d.data() + pe + 24 + 24, 8);
    struct Section
    {
        std::uint32_t va, raw_size, raw;
    };
    std::vector<Section> sections;
    const std::size_t table = pe + 24 + u16(pe + 20);
    for (unsigned i = 0; i < u16(pe + 6); ++i)
        sections.push_back({u32(table + 40 * i + 12), u32(table + 40 * i + 16), u32(table + 40 * i + 20)});
    auto to_va = [&](std::size_t o) -> std::uint64_t {
        for (const auto &s : sections)
            if (o >= s.raw && o < std::size_t(s.raw) + s.raw_size)
                return base + s.va + (o - s.raw);
        return 0;
    };
    const auto navs = map_navmesh_hull_specs().size();
    for (const auto &[name, id] : names)
    {
        const std::string needle = '\0' + name + '\0';
        const auto str = d.find(needle);
        const auto va = str == std::string::npos ? 0 : to_va(str + 1);
        if (!va)
            continue;
        char pointer[8];
        std::memcpy(pointer, &va, 8);
        const std::string_view p(pointer, 8);
        for (auto hit = d.find(p); hit != std::string::npos; hit = d.find(p, hit + 1))
        {
            const auto rec = hit - r.name_at;
            if (hit < r.name_at || rec + r.stride > d.size())
                continue;
            float mins[3], maxs[3];
            std::int32_t nav = -1;
            std::memcpy(mins, d.data() + rec + r.mins_at, 12);
            std::memcpy(maxs, d.data() + rec + r.maxs_at, 12);
            std::memcpy(&nav, d.data() + rec + r.nav_at, 4);
            // A record is a centred box standing on its origin; anything else is another use of the string.
            if (!(maxs[0] > 0 && mins[0] == -maxs[0] && maxs[1] == -mins[1] && maxs[2] > mins[2] && mins[2] == 0))
                continue;
            out.push_back({name, id, maxs[0], maxs[2] - mins[2], nav >= 0 && std::size_t(nav) < navs ? int(nav) : -1});
            break;
        }
    }
    if (out.empty())
        error = "The game's hull table was not found in " + exe.filename().string() + ".";
    return out;
}
// Changes when a mod is installed, removed, turned on or turned off.
std::string mods_state(const fs::path &game)
{
    std::string out;
    for (const auto &path : {game / "mods", game / "mods" / "mods.vdf"})
    {
        std::error_code ec;
        const auto time = fs::last_write_time(path, ec);
        out += (ec ? std::string("-") : std::to_string(time.time_since_epoch().count())) + " ";
    }
    return out;
}
std::shared_ptr<const NpcGameData> load(const fs::path &game)
{
    auto data = std::make_shared<NpcGameData>();
    data->game = game;
    data->mods = mods_state(game);
    const auto &r = rule();
    if (game.empty() || !r.ok)
    {
        data->error = game.empty() ? "Set the game folder in Settings." : "foundation/profiles/rebuild/npc-game-data.json is missing.";
        return data;
    }
    std::string hull_error, settings_error;
    data->hulls = read_hulls(game / MapLiveTestSettings{}.executable, hull_constants(game, r), r, hull_error);
    const auto settings = std::make_shared<const Raw>(read_settings(game, r, settings_error));
    const auto &raw = *settings;
    for (const auto &name : raw.order)
    {
        NpcSettingsInfo s{name, inherited(raw, r, name, r.class_key), inherited(raw, r, name, r.model_key),
                          inherited(raw, r, name, r.hull_key)};
        for (const auto &h : data->hulls)
            if (same(h.name, s.hull))
                s.nav_hull = h.nav_hull;
        data->settings.push_back(std::move(s));
    }
    data->value = [settings, &r](std::string_view profile, std::string_view key) {
        for (const auto &name : settings->order)
            if (same(name, std::string(profile)))
                return inherited(*settings, r, name, std::string(key));
        return std::string{};
    };
    data->available = npc_settings_with_mods(game);
    data->error = !settings_error.empty() ? settings_error : hull_error;
    return data;
}
struct Cache
{
    std::mutex m;
    std::shared_ptr<const NpcGameData> data;
    fs::path loading;
    bool busy{};
    std::chrono::steady_clock::time_point checked{};
};
Cache &cache()
{
    // Never destroyed: the detached game-data reader may still be running when static destruction runs at exit.
    static Cache &c = *new Cache;
    return c;
}
} // namespace npc_game

std::vector<NpcSettingsInfo> npc_settings_with_mods(const std::filesystem::path &game)
{
    using namespace npc_game;
    std::vector<NpcSettingsInfo> out;
    const auto &r = rule();
    if (game.empty() || !r.ok)
        return out;
    std::string error;
    const auto stock = read_settings(game, r, error);
    const auto add = [&](const Raw &raw, const std::string &name) {
        out.push_back({name, inherited(raw, r, name, r.class_key), inherited(raw, r, name, r.model_key), {}});
    };
    for (const auto &name : stock.order)
        add(stock, name);
    std::error_code ec;
    std::vector<fs::path> mods;
    for (fs::directory_iterator at(game / "mods", fs::directory_options::skip_permission_denied, ec), end; !ec && at != end;
         at.increment(ec))
        mods.push_back(at->path());
    std::sort(mods.begin(), mods.end());
    for (const auto &mod : mods)
        for (const auto &sub : r.mod_search)
        {
            const auto folder = mod / fs::path(sub) / fs::path(r.folder);
            std::error_code skip;
            if (!fs::is_directory(folder, skip))
                continue;
            const auto id = rsr::game::vdf_value(mod / "mod.vdf", "id");
            if (id.empty() || rsr::game::vdf_value(game / "mods" / "mods.vdf", id) == "0")
                continue;
            // The mod's files replace the game's of the same name; the ones they build on may be the game's.
            auto raw = stock;
            std::vector<fs::path> files;
            for (fs::directory_iterator at(folder, skip), end; !skip && at != end; at.increment(skip))
                if (same(at->path().extension().string(), fs::path(r.index).extension().string()) &&
                    !same(at->path().filename().string(), r.index))
                    files.push_back(at->path());
            std::sort(files.begin(), files.end());
            for (const auto &file : files)
            {
                raw.keys.erase(file.stem().string());
                raw.bases.erase(file.stem().string());
            }
            for (const auto &file : files)
                if (read_settings_file(folder, file, r, raw, false))
                    add(raw, file.stem().string());
        }
    return out;
}
std::vector<std::vector<std::string>> npc_role_models(const std::vector<NpcSettingsInfo> &settings, std::string_view classname,
                                                      std::string_view aisettings)
{
    std::vector<std::vector<std::string>> out;
    std::set<std::string> seen;
    const auto group = [&](auto &&belongs) {
        std::vector<std::string> models;
        for (const auto &s : settings)
            if (belongs(s) && !s.model.empty() && seen.insert(rsr::lower(s.model)).second)
                models.push_back(s.model);
        if (!models.empty())
            out.push_back(std::move(models));
    };
    if (!aisettings.empty())
        group([&](const NpcSettingsInfo &s) { return npc_game::same(s.name, aisettings); });
    group([&](const NpcSettingsInfo &s) { return npc_game::same(s.name, classname); });
    group([&](const NpcSettingsInfo &s) { return npc_game::same(s.classname, classname); });
    return out;
}
std::shared_ptr<const NpcGameData> npc_game_data()
{
    using namespace npc_game;
    auto &c = cache();
    std::lock_guard lock(c.m);
    const auto now = std::chrono::steady_clock::now();
    // The saved game folder is re-read at most once a second; a changed folder reloads in the background.
    if (!c.busy && (c.checked == std::chrono::steady_clock::time_point{} || now - c.checked >= std::chrono::seconds(1)))
    {
        c.checked = now;
        auto game = map_live_game_folder(MapLiveTestSettings{});
        if (!c.data || c.data->game != game || (!game.empty() && c.data->mods != npc_game::mods_state(game)))
        {
            c.busy = true;
            c.loading = game;
            rsr::map::Worker([game] {
                auto data = load(game);
                auto &k = cache();
                std::lock_guard done(k.m);
                k.data = std::move(data);
                k.busy = false;
            }).detach();
        }
    }
    return c.data;
}
bool npc_in_game(std::string_view classname, std::string_view aisettings)
{
    if (!npc_actor_class(classname))
        return true;
    const auto data = npc_game_data();
    if (!data || data->available.empty())
        return true;
    return std::any_of(data->available.begin(), data->available.end(), [&](const NpcSettingsInfo &s) {
        return aisettings.empty() ? npc_game::same(s.name, classname) || npc_game::same(s.classname, classname)
                                  : npc_game::same(s.name, aisettings);
    });
}
std::vector<std::string> npc_models(std::string_view classname, std::string_view aisettings)
{
    std::vector<std::string> out;
    const auto data = npc_game_data();
    if (!data)
        return out;
    auto add = [&](const std::string &m) {
        if (!m.empty() && std::find(out.begin(), out.end(), m) == out.end())
            out.push_back(m);
    };
    if (!aisettings.empty())
        for (const auto &s : data->settings)
            if (npc_game::same(s.name, aisettings))
                add(s.model);
    for (const auto &s : data->settings)
        if (npc_game::same(s.name, classname))
            add(s.model);
    for (const auto &s : data->settings)
        if (npc_game::same(s.classname, classname))
            add(s.model);
    return out;
}
std::string npc_model(std::string_view classname, std::string_view aisettings)
{
    auto models = npc_models(classname, aisettings);
    return models.empty() ? std::string{} : std::move(models.front());
}
std::filesystem::path npc_asset_package(std::string_view asset_name)
{
    const auto l = installed_asset_index();
    if (!l || asset_name.empty())
        return {};
    const auto found = l->find_name(asset_name);
    return found.candidates.empty() ? std::filesystem::path{} : found.candidates.front().source.package;
}
bool npc_asset_loaded(std::string_view asset_name)
{
    return npc_asset_source(asset_name).loaded;
}
NpcAssetSource npc_asset_source(std::string_view asset_name, std::string_view map)
{
    NpcAssetSource out;
    namespace fs = std::filesystem;
    const auto index = installed_asset_index();
    if (!index || asset_name.empty())
        return out;
    const auto game = map_live_game_folder(MapLiveTestSettings{});
    for (const auto &found : index->find_name(asset_name).candidates)
    {
        out.installed = true;
        const auto &package = found.source.package;
        const auto folder = package.parent_path(); // <game or mod>/paks/<platform>
        std::error_code ec;
        if (fs::equivalent(folder.parent_path().parent_path(), game, ec))
        {
            // The engine opens startup, common_early, ui and effects by these names while it starts (and stops without
            // them), and common and common_<mode> before every level; every other package of the game belongs to a
            // level or is opened on demand. "<name>(01)" and so on are patches of a package.
            auto stem = rsr::lower(rsr::path_text(package.stem()));
            stem.resize(std::min(stem.size(), stem.find('(')));
            if (stem == "common" || stem.starts_with("common_") || stem == "startup" || stem == "ui" ||
                stem == "effects")
                return {true, true, {}};
            if (const auto paks = game_module_paks(game); std::ranges::find(paks, stem) != paks.end())
                return {true, true, {}};
            continue;
        }
        // A mod that is on names what it loads: on every map, and on 1 map.
        const auto mod = folder.parent_path().parent_path();
        const auto id = rsr::game::vdf_value(mod / "mod.vdf", "id");
        if (id.empty() || rsr::game::vdf_value(mod.parent_path() / "mods.vdf", id) == "0")
            continue;
        if (mod_loads_pak(mod, package, map) && std::find(out.mods.begin(), out.mods.end(), mod) == out.mods.end())
            out.mods.push_back(mod);
    }
    out.loaded = !out.mods.empty();
    return out;
}
} // namespace rsr::map
