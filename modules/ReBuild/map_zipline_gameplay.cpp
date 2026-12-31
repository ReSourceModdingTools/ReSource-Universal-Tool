// Placement profiles from DEVSDKBUILD/platform. These are authoring templates,
// not a claim that every script is enabled in every Season 3 playlist.
#include "formats/map_zipline_gameplay.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "formats/map_trigger_compile.hpp"
#include "foundation/rb_profile.hpp"
#include "map_spawn_tower.hpp"
#include <algorithm>
#include <deque>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map
{
namespace
{
using Kind = GameplayKind;
// Presets from foundation/profiles/rebuild/gameplay-presets.json (resource-gameplay-presets-v1).
struct Loaded
{
    std::deque<std::string> text;
    std::vector<GameplayPreset> presets;
    const char *keep(std::string_view s) { return text.emplace_back(s).c_str(); }
};
const Loaded &loaded()
{
    static const Loaded data = [] {
        Loaded out;
        const auto *root = rb_profile_json("rebuild/gameplay-presets.json");
        if (!root || rb_profile::text(*root, "schema") != "resource-gameplay-presets-v1")
            return out;
        constexpr std::pair<std::string_view, Kind> kinds[] = {{"JumpPad", Kind::JumpPad},
                                                               {"Rope", Kind::Rope},
                                                               {"Bin", Kind::Bin},
                                                               {"PlainDoor", Kind::PlainDoor},
                                                               {"Door", Kind::Door},
                                                               {"DoubleDoor", Kind::DoubleDoor},
                                                               {"VaultPanel", Kind::VaultPanel},
                                                               {"VaultDoor", Kind::VaultDoor},
                                                               {"VaultRight", Kind::VaultRight},
                                                               {"Lift", Kind::Lift},
                                                               {"VaultSet", Kind::VaultSet},
                                                               {"ModelDoor", Kind::ModelDoor},
                                                               {"SlidingDoor", Kind::SlidingDoor},
                                                               {"VerticalDoor", Kind::VerticalDoor},
                                                               {"LabDoor", Kind::LabDoor},
                                                               {"LabPanel", Kind::LabPanel},
                                                               {"VaultKey", Kind::VaultKey},
                                                               {"SupportBin", Kind::SupportBin},
                                                               {"Music", Kind::Music},
                                                               {"HoverTank", Kind::HoverTank}};
        const auto *rows = rb_profile::member(root, "presets");
        if (!rows || !rows->IsArray())
            return out;
        for (const auto &r : rows->GetArray())
        {
            const auto kind = std::find_if(std::begin(kinds), std::end(kinds),
                                           [&](const auto &k) { return k.first == rb_profile::text(r, "kind"); });
            if (kind == std::end(kinds))
                continue;
            GameplayPreset p{kind->second,
                             out.keep(rb_profile::text(r, "label")),
                             out.keep(rb_profile::text(r, "classname")),
                             out.keep(rb_profile::text(r, "script_name")),
                             out.keep(rb_profile::text(r, "model")),
                             out.keep(rb_profile::text(r, "note"))};
            p.editorclass = out.keep(rb_profile::text(r, "editorclass"));
            p.name_prefix = out.keep(rb_profile::text(r, "name_prefix"));
            p.alt_classnames = rb_profile::strings(rb_profile::member(&r, "alt_classnames"));
            if (const auto *props = rb_profile::member(&r, "properties"); props && props->IsObject())
                for (auto i = props->MemberBegin(); i != props->MemberEnd(); ++i)
                    p.properties.emplace_back(i->name.GetString(), std::string(rb_profile::text(i->value)));
            p.pivot_offset = rb_profile::real(r, "pivot_offset", 0);
            if (const auto *y = rb_profile::member(&r, "yaw_offsets");
                y && y->IsArray() && y->Size() == 2 && (*y)[0].IsNumber() && (*y)[1].IsNumber())
                p.yaw_offsets[0] = (*y)[0].GetDouble(), p.yaw_offsets[1] = (*y)[1].GetDouble();
            if (const auto *o = rb_profile::member(&r, "panel_offset");
                o && o->IsArray() && o->Size() == 3 && (*o)[0].IsNumber() && (*o)[1].IsNumber() && (*o)[2].IsNumber())
                p.panel_offset = {(*o)[0].GetDouble(), (*o)[1].GetDouble(), (*o)[2].GetDouble()};
            p.door_radius_sqr = rb_profile::real(r, "door_radius_sqr", 0);
            const auto *f = rb_profile::member(&r, "fallback");
            p.fallback = f && f->IsBool() && f->GetBool();
            p.lift = rb_profile::real(r, "lift", 0);
            p.script_file = out.keep(rb_profile::text(r, "script_file"));
            p.script_function = out.keep(rb_profile::text(r, "script_function"));
            if (const auto *parts = rb_profile::member(&r, "parts"); parts && parts->IsArray())
                for (const auto &row : parts->GetArray())
                {
                    GameplayPart part;
                    if (const auto *props = rb_profile::member(&row, "properties"); props && props->IsObject())
                        for (auto i = props->MemberBegin(); i != props->MemberEnd(); ++i)
                            part.properties.emplace_back(i->name.GetString(), std::string(rb_profile::text(i->value)));
                    if (const auto *o = rb_profile::member(&row, "offset");
                        o && o->IsArray() && o->Size() == 3 && (*o)[0].IsNumber() && (*o)[1].IsNumber() &&
                        (*o)[2].IsNumber())
                        part.offset = {(*o)[0].GetDouble(), (*o)[1].GetDouble(), (*o)[2].GetDouble()};
                    const auto *g = rb_profile::member(&row, "ground"), *l = rb_profile::member(&row, "linked");
                    part.ground = g && g->IsBool() && g->GetBool();
                    part.linked = l && l->IsBool() && l->GetBool();
                    p.parts.push_back(std::move(part));
                }
            out.presets.push_back(std::move(p));
        }
        return out;
    }();
    return data;
}
const GameplayPreset *preset_of(Kind kind)
{
    for (const auto &p : loaded().presets)
        if (p.kind == kind)
            return &p;
    return nullptr;
}
bool class_of(const GameplayPreset &p, std::string_view cls)
{
    return cls == p.classname ||
           std::find(p.alt_classnames.begin(), p.alt_classnames.end(), cls) != p.alt_classnames.end();
}

std::string point(Vec3 p)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << p.x << ' ' << p.y << ' ' << p.z;
    return s.str();
}
bool bounded(Vec3 p)
{
    for (double n : {p.x, p.y, p.z})
        if (!std::isfinite(n))
            return false;
    return true;
}
std::string folded(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
void rope(Entity &e, const std::string &name, const GameplayPreset &p)
{
    e.set_property("targetname", name);
    for (const auto &[key, value] : p.properties)
        e.set_property(key, value);
}
// Places the preset's harvested assembly raised by its lift, with the parts the preset adds. The instance_name the
// assembly's parts share becomes one the map does not use, because scripts look parts up by it.
bool place_assembled(Editor &editor, const GameplayPreset &p, Vec3 at, double yaw, std::string &error)
{
    const auto *rows = assemblies::find(p.classname, p.script);
    if (!rows)
    {
        error = std::string("assemblies.json has no ") + p.script + " assembly.";
        return false;
    }
    Editor scratch;
    if (!scratch.apply_document(editor.document(), error))
        return false;
    const auto first = editor.document().next_id;
    ObjectId seed_id{};
    if (!spawn_presets::place_assembly(scratch, *rows, at + Vec3{0, 0, p.lift}, yaw, 0, error, &seed_id))
        return false;
    Document next = scratch.document();
    std::unordered_set<std::string> instances;
    std::unordered_set<std::uint64_t> guids;
    for (const auto &e : next.entities)
        for (const auto &[key, value] : e.properties)
        {
            const auto k = folded(key);
            if (k == "instance_name" && e.id < first)
                instances.insert(folded(value));
            else if (std::uint64_t n{}; (k == "link_guid" || k.starts_with("link_to_guid_")) &&
                                        spawn_presets::detail::guid_value(value, n))
                guids.insert(n);
        }
    std::unordered_map<std::string, std::string> renamed;
    Entity *seed = nullptr;
    for (auto &e : next.entities)
    {
        if (e.id < first)
            continue;
        if (e.id == seed_id)
            seed = &e;
        const auto old = e.property("instance_name");
        if (old.empty())
            continue;
        auto [it, fresh] = renamed.emplace(old, old);
        for (std::size_t i = 1; fresh && instances.contains(folded(it->second)); ++i)
            it->second = old + "_" + std::to_string(i);
        if (fresh)
            instances.insert(folded(it->second));
        e.set_property("instance_name", it->second);
    }
    if (!seed)
    {
        error = "This preset is empty.";
        return false;
    }
    if (next.next_id > max_object_id - p.parts.size())
    {
        error = "The map has no free object numbers left.";
        return false;
    }
    for (const auto &[key, value] : p.properties)
        seed->set_property(key, value);
    const auto instance = seed->property("instance_name"), angles = seed->property("angles");
    const Vec3 origin = seed->origin();
    std::vector<Entity> added;
    std::size_t link = 1;
    for (const auto &part : p.parts)
    {
        auto &e = added.emplace_back();
        e.id = next.next_id++;
        for (const auto &[key, value] : part.properties)
            e.set_property(key, value);
        const auto turned = assemblies::turn(part.offset, yaw);
        e.set_property("origin", point({origin.x + turned.x, origin.y + turned.y,
                                        (part.ground ? at.z : origin.z) + turned.z}));
        e.set_property("angles", angles.empty() ? point({0, yaw, 0}) : angles);
        if (!instance.empty())
            e.set_property("instance_name", instance);
        if (!part.linked)
            continue;
        std::uint64_t n = e.id;
        while (!guids.insert(n).second)
            ++n;
        std::ostringstream guid;
        guid.imbue(std::locale::classic());
        guid << std::hex << std::setfill('0') << std::setw(16) << n;
        while (!seed->property("link_to_guid_" + std::to_string(link)).empty())
            ++link;
        e.set_property("link_guid", guid.str());
        seed->set_property("link_to_guid_" + std::to_string(link), guid.str());
    }
    for (auto &e : added)
        next.entities.push_back(std::move(e));
    std::vector<ObjectId> ids;
    for (const auto &e : next.entities)
        if (e.id >= first)
            ids.push_back(e.id);
    if (!bsp::validate_trigger_staging(next, error) || !editor.apply_document(std::move(next), error))
        return false;
    return editor.select_many(ids, error);
}
}

std::span<const GameplayPreset> zipline_gameplay_presets()
{
    return loaded().presets;
}
const GameplayPreset *identify_zipline_gameplay(const Entity &e)
{
    const auto cls = e.property("classname");
    const auto script = e.property("script_name");
    const auto editorclass = e.property("editorclass");
    const auto &presets = loaded().presets;
    // Presets can share one script and differ by model (sideways and vertical plain doors): the entity's own model
    // picks among them, then the most properties in common, else the first one names the script.
    const GameplayPreset *scripted = nullptr, *modelled = nullptr;
    std::ptrdiff_t common = -1;
    for (const auto &p : presets)
        if (class_of(p, cls) && ((*p.editorclass && editorclass == p.editorclass) || (*p.script && script == p.script)))
        {
            if (e.property("model") == p.model)
            {
                const auto same = std::count_if(p.properties.begin(), p.properties.end(),
                                                [&](const auto &kv) { return e.property(kv.first) == kv.second; });
                if (same > common)
                    common = same, modelled = &p;
            }
            if (!scripted)
                scripted = &p;
        }
    if (modelled)
        return modelled;
    if (scripted)
        return scripted;
    for (const auto &p : presets)
        if (p.fallback && class_of(p, cls))
            return &p;
    return nullptr;
}

bool zipline_rope_entity(const Entity &e)
{
    const auto *rope = preset_of(Kind::Rope);
    return rope && class_of(*rope, e.property("classname"));
}
std::vector<RopeLine> zipline_rope_lines(const Document &doc)
{
    std::unordered_map<std::string, const Entity *> targets;
    std::vector<RopeLine> result;
    const auto *ropePreset = preset_of(Kind::Rope);
    auto isRope = [&](const Entity &e) {
        return ropePreset && class_of(*ropePreset, e.property("classname"));
    };
    if (std::none_of(doc.entities.begin(), doc.entities.end(), isRope))
        return result;
    for (const auto &e : doc.entities)
    {
        auto name = folded(e.property("targetname"));
        if (!name.empty() && !targets.emplace(name, &e).second)
            targets[name] = nullptr;
    }
    for (const auto &e : doc.entities)
        if (isRope(e))
        {
            auto it = targets.find(folded(e.property("NextKey")));
            if (it != targets.end() && it->second && isRope(*it->second))
                result.push_back({e.id, it->second->id, entity_previews::rope_path(e, it->second->origin())});
        }
    return result;
}

bool place_zipline_gameplay(Editor &editor, const ZiplineGameplayState &d, std::string &error)
{
    auto fail = [&](const char *reason) {
        error = reason;
        return false;
    };
    const auto profiles = zipline_gameplay_presets();
    auto it = std::find_if(profiles.begin(), profiles.end(), [&](const auto &p) { return p.kind == d.kind; });
    if (it == profiles.end())
        return fail("This preset cannot be placed.");
    const auto &p = *it;
    const bool vault = d.kind == Kind::VaultSet;
    const bool doubleDoor = d.kind == Kind::DoubleDoor || vault;
    const bool leaf = d.kind == Kind::VaultDoor || d.kind == Kind::VaultRight;
    const unsigned count = vault ? 3u : (doubleDoor || d.kind == Kind::Rope ? 2u : 1u);
    const auto &doc = editor.document();
    if (!bsp::validate_trigger_staging(doc, error))
        return false;
    if (!doc.next_id || doc.next_id > max_object_id - (count - 1))
        return fail("The map has no free object numbers left.");
    if (!bounded(d.origin) || !bounded(d.angles))
        return fail("This place is outside the map.");
    if (d.kind == Kind::HoverTank)
    {
        if (d.angles.x != 0 || d.angles.z != 0)
            return fail("A hover tank can only be turned left and right.");
        return place_assembled(editor, p, d.origin, d.angles.y, error);
    }
    Entity a, b, panel;
    a.id = doc.next_id;
    a.set_property("classname", leaf && d.dynamic_vault && !p.alt_classnames.empty() ? p.alt_classnames.front().c_str()
                                                                                     : p.classname);
    a.set_property("origin", point(d.origin));
    if (d.kind == Kind::Rope)
    {
        // The points are on the ground; the rope hangs between points raised by the preset, above its own sag.
        const Vec3 raise{0, 0, p.lift};
        if (!bounded(d.end) || !bounded(d.origin + raise) || !bounded(d.end + raise))
            return fail("This place is outside the map.");
        if (length(d.end - d.origin) < 1)
            return fail("Separate the rope points by at least 1 unit.");
        std::unordered_set<std::string> names;
        for (const auto &e : doc.entities)
            for (const auto &[key, value] : e.properties)
            {
                auto k = folded(key);
                if (k == "targetname" || k == "nextkey" || k == "target")
                    names.insert(folded(value));
            }
        auto unique = [&](ObjectId id) {
            auto name = std::string(p.name_prefix) + std::to_string(id);
            for (unsigned i = 1; names.contains(name); ++i)
                name = std::string(p.name_prefix) + std::to_string(id) + "_" + std::to_string(i);
            names.insert(name);
            return name;
        };
        b = a;
        b.id = a.id + 1;
        a.set_property("origin", point(d.origin + raise));
        b.set_property("origin", point(d.end + raise));
        rope(a, unique(a.id), p);
        rope(b, unique(b.id), p);
        a.set_property("NextKey", b.property("targetname"));
    }
    else if (d.kind == Kind::Lift || d.kind == Kind::VaultKey || d.kind == Kind::Music)
    {
        // Markers a script reads: no model of their own.
        a.set_property("angles", point(d.angles));
        a.set_property("script_name", p.script);
        for (const auto &[key, value] : p.properties)
            a.set_property(key, value);
    }
    else
    {
        std::string model(d.model.begin(), std::find(d.model.begin(), d.model.end(), '\0'));
        if (model.empty() || vault)
            model = p.model;
        std::replace(model.begin(), model.end(), '\\', '/');
        if ((leaf || d.kind == Kind::VaultPanel) && model != p.model && !d.custom_vault_model)
            return fail("This model is not a tested vault model. Use the type's own model or turn on Allow any model.");
        if (!model.starts_with("mdl/") || !model.ends_with(".rmdl") || model.find("..") != model.npos ||
            model.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./- ") !=
                model.npos)
            return fail("The model must start with mdl/ and end in .rmdl.");
        a.set_property("model", model);
        a.set_property("angles", point(d.angles));
        if (*p.script)
            a.set_property("script_name", p.script);
        if (*p.editorclass)
            a.set_property("editorclass", p.editorclass);
        for (const auto &[key, value] : p.properties)
            a.set_property(key, value);
        if (doubleDoor)
        {
            if (d.angles.x != 0 || d.angles.z != 0)
                return fail("Linked doors can only be turned left and right.");
            const double yaw = d.angles.y * std::acos(-1.0) / 180.0;
            const Vec3 offset{p.pivot_offset * std::cos(yaw), p.pivot_offset * std::sin(yaw), 0};
            if (!bounded(d.origin - offset) || !bounded(d.origin + offset))
                return fail("Door pivots are not finite.");
            // Reserve definitions and references, including unresolved ones.
            // map_zipline.cpp all_links reads GUID values as hexadecimal.
            std::unordered_set<std::string> used;
            for (const auto &e : doc.entities)
                for (const auto &[key, value] : e.properties)
                {
                    auto k = folded(key);
                    if (k == "link_guid" || k.starts_with("link_to_guid_"))
                    {
                        auto first =
                            value.find_first_not_of('0', value.starts_with("0x") || value.starts_with("0X") ? 2 : 0);
                        if (first != value.npos)
                            used.insert(value.substr(first));
                    }
                }
            unsigned candidate = 1;
            auto next = [&]() {
                while (used.contains(std::to_string(candidate)))
                    ++candidate;
                return std::to_string(candidate++);
            };
            const auto left = next(), right = next();
            b = a;
            b.id = a.id + 1;
            a.set_property("origin", point(d.origin - offset));
            b.set_property("origin", point(d.origin + offset));
            a.set_property("angles", point({0, d.angles.y + p.yaw_offsets[0], 0}));
            b.set_property("angles", point({0, d.angles.y + p.yaw_offsets[1], 0}));
            a.set_property("link_guid", left);
            b.set_property("link_guid", right);
            a.set_property("link_to_guid_0", right);
            b.set_property("link_to_guid_0", left);
            if (vault)
            {
                // Panel offset in door yaw space, relative to the midpoint of the two hinges.
                const auto *right_door = preset_of(Kind::VaultRight);
                const auto *vault_panel = preset_of(Kind::VaultPanel);
                if (!right_door || !vault_panel)
                    return fail("The vault door or panel preset is missing. Repair the RUT installation.");
                const auto &o = p.panel_offset;
                const Vec3 at = d.origin + Vec3{o.x * std::cos(yaw) - o.y * std::sin(yaw),
                                                o.x * std::sin(yaw) + o.y * std::cos(yaw), o.z};
                if (!bounded(at))
                    return fail("Vault panel position is not finite.");
                b.set_property("script_name", right_door->script);
                panel.id = a.id + 2;
                panel.set_property("classname", vault_panel->classname);
                panel.set_property("script_name", vault_panel->script);
                panel.set_property("model", vault_panel->model);
                panel.set_property("origin", point(at));
                panel.set_property("angles", point(d.angles));
            }
        }
    }
    const ObjectId ids[] = {a.id, b.id, panel.id};
    Document next = doc;
    next.entities.push_back(std::move(a));
    if (count >= 2)
        next.entities.push_back(std::move(b));
    if (vault)
        next.entities.push_back(std::move(panel));
    next.next_id += count;
    if (!bsp::validate_trigger_staging(next, error))
        return false;
    if (doubleDoor)
    {
        std::vector<ZiplinePair> pairs;
        if (!inspect_zipline_pairs(next, pairs, error))
            return false;
    }
    if (!editor.apply_document(std::move(next), error))
        return false;
    return editor.select_many(std::span<const ObjectId>(ids, count), error);
}
}
