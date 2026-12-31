// Reference map authoring. Layout, surface kinds, item classes/kinds and the sky map come from
// foundation/profiles/rebuild/reference-map.json; materials, models, effects, audio events, NPC settings and the sky preset are
// resolved from the installed game (loaded catalog first, then the shared installed asset index) by property or
// capability. Data that needs a catalog is resolved on a background worker; reference_map_poll applies it on the
// editing thread, so start_map never blocks the UI.
#include "engine/ui_thumbnails.hpp"
#include "foundation/job_log.hpp"
#include "formats/map_material_tiling.hpp"
#include "map_reference_world.hpp"
#include "map_reference_water.hpp"
#include "map_reference_map.hpp"
#include "map_reference_npc.hpp"
#include "map_reference_rui.hpp"
#include "map_reference_textures.hpp"
#include "map_sign_placement.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "foundation/load_trace.hpp"

#include "map_reference_exhibits.hpp"
#include "map_spawn_tower.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_audio_entities.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/map_authoring_tools.hpp"
#include "foundation/map_data_profile.hpp"
#include "formats/map_decal_tool.hpp"
#include "modules/ReBuild/map_brush_primitives.hpp"
#include "modules/ReBuild/map_face_surface.hpp"
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_sky_presets.hpp"
#include "formats/map_spawn_markers.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include "formats/map_terrain.hpp"
#include "formats/map_terrain_material_paint.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_trigger_placement.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReBuild/map_water_document.hpp"
#include "formats/map_world_rui.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "formats/map_zipline_gameplay.hpp"
#include "formats/material.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rb_triggers_script.hpp"
#include "formats/rpak.hpp"

#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <charconv>
#include <optional>
#include <execution>
#include <atomic>
#include <cstdio>
#include <cmath>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;
constexpr const char *profile_relative = "rebuild/reference-map.json";
constexpr const char *profile_schema = "resource-reference-map-v1";

// ---------------------------------------------------------------- profile
struct ItemSpec
{
    std::string name, make, cls, kind, surface, capability, preset, label, settings_key, model_key, role, sky_map, section, note, trigger;
    std::string event; // make "audio": the event this item plays, when the installed banks hold it and it is not silent
    std::vector<std::string> layers;
    double lift{}, width{}, depth{}, height{}; // height: how far up it reaches, when more than the volume height
    ZiplineDraft zipline; // make "zipline": everything but the end points
    double end_lift{};
    std::vector<std::pair<std::string, std::string>> keys; // entity keys on top of the class defaults
    // make "trigger": the share of the ground the trigger covers along X, and what it needs to do something.
    struct Partner
    {
        std::string cls, trigger; // a point entity class, or the template of a trigger over the same volume
        double x{}, y{}, lift{};  // point entity: x and y as shares of the ground
        std::vector<std::pair<std::string, std::string>> keys, outputs;
    };
    double share{1};
    std::vector<Partner> partners;
};
struct SurfaceSpec
{
    std::string name;
    std::vector<std::string> props; // MATL surfaceProp names, best first
    std::string map;                // optional: only materials of this installed map's own package qualify
    std::size_t own{};              // the first `own` props are the type itself; later ones are related types that
                                    // stand in when no opaque material carries it
};
// A room built around a whole section, sized from the section's ground and the highest thing in it.
struct EnclosureSpec
{
    struct Gap
    {
        double x0{}, x1{}, y0{}, y1{}; // shares of the section's ground, y from the entrance side
    };
    struct Light
    {
        double x{}, y{}, lift{}; // x and y as in Gap
        std::vector<std::pair<std::string, std::string>> keys;
    };
    std::string wall, floor, roof; // surface names
    double thickness{}, clearance{}, entrance_width{}, entrance_height{};
    std::vector<Gap> gaps;
    std::vector<Light> lights;
};
struct SectionSpec
{
    std::string id, title, note;
    std::optional<EnclosureSpec> enclosure;
    std::string floor; // material name part of the reference walls; empty takes the next one
};
// Low walls around the ground of every section, with openings to walk through.
struct DividerSpec
{
    std::string surface;
    double height{}, thickness{}, opening{}, spacing{}; // spacing: wall length per opening
};
struct SignSpec
{
    WorldRuiTemplate rui; // size and fixed arguments
    std::string title_arg, note_arg, origin_arg;
    double lift{};
    double reach{}; // labels: a player this close sees it
};
struct Profile
{
    // Derived in load_profile from the game's human hull and the labels: gap_x and gap_y between neighbours (labels
    // stand in gap_y), margin at the walls, walkway between sections, walk_in the side of ground to step on and read.
    double cell{}, walk_in{}, gap_x{}, gap_y{}, margin{}, floor_thickness{}, surface_thickness{}, fluid_depth{},
        label_lift{}, volume_height{}, terrain_spacing{}, sculpt_height{}, displacement_amplitude{}, paint_strength{},
        sky_camera_lift{}, sun_lift{}, walkway{}, sign_depth{}, decal_fill{};
    std::vector<SectionSpec> sections;
    std::string surface_section, surface_note, pad_surface;
    DividerSpec divider;
    SignSpec sign;  // the heading of a section
    SignSpec label; // the text at every item and at every part that has a note of its own
    bool show_volumes{}, log_triggers{};
    std::vector<ItemSpec> items;
    std::vector<SurfaceSpec> surfaces;
};
std::string text(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsString() ? std::string(o[key].GetString()) : std::string();
}
double number(const rapidjson::Value &o, const char *key, const char *where)
{
    if (!o.IsObject() || !o.HasMember(key) || !o[key].IsNumber())
        throw std::runtime_error(std::string(profile_relative) + ": " + where + " lacks number \"" + key + "\"");
    return o[key].GetDouble();
}
std::vector<std::pair<std::string, std::string>> text_pairs(const rapidjson::Value &o, const char *key)
{
    std::vector<std::pair<std::string, std::string>> out;
    if (o.IsObject() && o.HasMember(key) && o[key].IsObject())
        for (auto k = o[key].MemberBegin(); k != o[key].MemberEnd(); ++k)
            if (k->value.IsString())
                out.emplace_back(k->name.GetString(), k->value.GetString());
    return out;
}
double optional_number(const rapidjson::Value &o, const char *key)
{
    return o.IsObject() && o.HasMember(key) && o[key].IsNumber() ? o[key].GetDouble() : 0.0;
}
// Adds a surface for every game type the profile does not name, and gives every surface its related types: the base
// chain first, then the types with the same game material (same impact and footstep family).
void add_game_surfaces(std::vector<SurfaceSpec> &surfaces, const std::vector<SurfaceType> &types)
{
    std::map<std::string, const SurfaceType *> by_name;
    for (const auto &t : types)
        by_name.emplace(t.name, &t);
    std::set<std::string> named;
    for (const auto &s : surfaces)
        named.insert(s.props.begin(), s.props.end());
    for (const auto &t : types)
        if (named.insert(t.name).second)
            surfaces.push_back({t.name, {t.name}, {}, 1});
    for (auto &s : surfaces)
    {
        std::set<std::string> have(s.props.begin(), s.props.end());
        std::vector<std::string> chain;
        const auto relate = [&](const std::vector<std::string> &from) {
            std::set<std::string> letters;
            for (const auto &name : from)
            {
                auto t = by_name.find(name);
                for (std::set<std::string> walked; t != by_name.end() && walked.insert(t->first).second;
                     t = by_name.find(t->second->base))
                {
                    if (have.insert(t->first).second)
                        chain.push_back(t->first);
                    if (!t->second->game_material.empty())
                        letters.insert(t->second->game_material);
                }
            }
            for (const auto &t : types)
                if (letters.count(t.game_material) && have.insert(t.name).second)
                    chain.push_back(t.name);
        };
        relate({s.props.begin(), s.props.begin() + std::ptrdiff_t(s.own)});
        relate({"default"}); // the type the engine uses for anything it cannot name
        s.props.insert(s.props.end(), chain.begin(), chain.end());
    }
}
EnclosureSpec load_enclosure(const rapidjson::Value &v, const std::string &section)
{
    const auto where = "enclosure of section " + section;
    EnclosureSpec e;
    e.wall = text(v, "wall_surface"), e.floor = text(v, "floor_surface"), e.roof = text(v, "roof_surface");
    e.thickness = number(v, "thickness", where.c_str());
    e.clearance = number(v, "clearance", where.c_str());
    e.entrance_width = number(v, "entrance_width", where.c_str());
    e.entrance_height = number(v, "entrance_height", where.c_str());
    const auto fail = [&](const std::string &why) {
        throw std::runtime_error(std::string(profile_relative) + ": " + where + " " + why);
    };
    if (!(e.thickness > 0 && e.clearance >= 0 && e.entrance_width > 0 && e.entrance_height > 0))
        fail("needs positive sizes");
    if (v.HasMember("roof_gaps") && v["roof_gaps"].IsArray())
        for (const auto &g : v["roof_gaps"].GetArray())
        {
            EnclosureSpec::Gap gap{number(g, "x0", where.c_str()), number(g, "x1", where.c_str()),
                                   number(g, "y0", where.c_str()), number(g, "y1", where.c_str())};
            if (!(gap.x0 >= 0 && gap.x0 < gap.x1 && gap.x1 <= 1 && gap.y0 >= 0 && gap.y0 < gap.y1 && gap.y1 <= 1))
                fail("has a roof gap outside the roof");
            e.gaps.push_back(gap);
        }
    if (v.HasMember("lights") && v["lights"].IsArray())
        for (const auto &l : v["lights"].GetArray())
        {
            EnclosureSpec::Light light{number(l, "x", where.c_str()), number(l, "y", where.c_str()),
                                       number(l, "lift", where.c_str()), {}};
            if (!(light.x > 0 && light.x < 1 && light.y > 0 && light.y < 1))
                fail("has a light outside the room");
            // A light in an opening would hide how the sun spreads from it.
            for (const auto &g : e.gaps)
                if (light.x >= g.x0 && light.x <= g.x1 && light.y >= g.y0 && light.y <= g.y1)
                    fail("has a light under a roof gap");
            if (l.HasMember("keys") && l["keys"].IsObject())
                for (auto k = l["keys"].MemberBegin(); k != l["keys"].MemberEnd(); ++k)
                    if (k->value.IsString())
                        light.keys.emplace_back(k->name.GetString(), k->value.GetString());
            e.lights.push_back(std::move(light));
        }
    return e;
}
Profile load_profile()
{
    rapidjson::Document doc;
    if (!data_profile::load(profile_relative, profile_schema, doc))
        throw std::runtime_error(std::string("profiles/") + profile_relative + " is missing or its schema is not " +
                                 profile_schema);
    Profile p;
    const auto &l = doc["layout"];
    p.cell = number(l, "cell", "layout");
    p.floor_thickness = number(l, "floor_thickness", "layout");
    p.surface_thickness = number(l, "surface_thickness", "layout");
    p.fluid_depth = number(l, "fluid_depth", "layout");
    p.label_lift = number(l, "label_lift", "layout");
    p.volume_height = number(l, "volume_height", "layout");
    p.terrain_spacing = number(l, "terrain_spacing", "layout");
    p.sculpt_height = number(l, "sculpt_height", "layout");
    p.displacement_amplitude = number(l, "displacement_amplitude", "layout");
    p.paint_strength = number(l, "paint_strength", "layout");
    p.sky_camera_lift = number(l, "sky_camera_lift", "layout");
    p.sun_lift = number(l, "sun_lift", "layout");
    p.decal_fill = number(l, "decal_fill", "layout");
    p.pad_surface = text(l, "section_floor_surface");
    if (l.HasMember("divider") && l["divider"].IsObject())
    {
        const auto &v = l["divider"];
        p.divider = {text(v, "surface"), number(v, "height", "divider"), number(v, "thickness", "divider"),
                     number(v, "opening", "divider"), number(v, "spacing", "divider")};
        if (!(p.divider.height > 0 && p.divider.thickness > 0 && p.divider.opening > 0 && p.divider.spacing > 0))
            throw std::runtime_error(std::string(profile_relative) + ": divider sizes must be positive");
    }
    if (!doc.HasMember("sections") || !doc["sections"].IsArray())
        throw std::runtime_error(std::string(profile_relative) + " lacks the \"sections\" array");
    std::set<std::string> section_ids;
    double wall = p.divider.thickness;
    for (const auto &v : doc["sections"].GetArray())
    {
        SectionSpec spec{text(v, "id"), text(v, "title"), text(v, "note"), {}, text(v, "floor_material")};
        if (v.HasMember("enclosure") && v["enclosure"].IsObject())
            spec.enclosure = load_enclosure(v["enclosure"], spec.id);
        wall = std::max(wall, spec.enclosure ? spec.enclosure->thickness : 0.);
        if (spec.id.empty() || spec.title.empty() || !section_ids.insert(spec.id).second)
            throw std::runtime_error(std::string(profile_relative) + ": every section needs a unique id and a title");
        p.sections.push_back(std::move(spec));
    }
    const auto known_section = [&](const std::string &id, const std::string &who) {
        if (!section_ids.count(id))
            throw std::runtime_error(std::string(profile_relative) + ": " + who + " names no known section (\"" + id +
                                     "\")");
    };
    const auto read_sign = [&](const char *key, SignSpec &out) {
        if (!doc.HasMember(key))
            return;
        const auto &v = doc[key];
        out.rui.asset = text(v, "rui");
        out.rui.width = number(v, "width", key);
        out.rui.height = number(v, "height", key);
        out.title_arg = text(v, "title_arg");
        out.note_arg = text(v, "note_arg");
        out.origin_arg = text(v, "origin_arg");
        out.lift = number(v, "lift", key);
        if (v.HasMember("reach"))
            out.reach = number(v, "reach", key);
        if (v.HasMember("args") && v["args"].IsObject())
            for (auto a = v["args"].MemberBegin(); a != v["args"].MemberEnd(); ++a)
                if (a->value.IsString())
                    out.rui.args.push_back({a->name.GetString(), a->value.GetString()});
    };
    read_sign("sign", p.sign);
    read_sign("label", p.label);
    if (!p.label.rui.asset.empty() && !(p.label.rui.width > 0 && p.label.rui.height > 0 && p.label.reach > 0))
        throw std::runtime_error(std::string(profile_relative) + ": label needs a positive width, height and reach");
    // Labels turn to the reader, so each needs its width in both directions.
    const double passage = reference_passage();
    p.gap_x = p.margin = passage;
    p.gap_y = std::max(passage, p.label.rui.width);
    p.sign_depth = std::max(passage, p.sign.rui.width);
    p.walk_in = p.label.rui.width + passage;
    p.walkway = passage + 2 * wall; // the walls of both neighbours stand in it
    p.show_volumes = doc.HasMember("show_volumes") && doc["show_volumes"].IsBool() && doc["show_volumes"].GetBool();
    p.log_triggers = doc.HasMember("log_triggers") && doc["log_triggers"].IsBool() && doc["log_triggers"].GetBool();
    if (!(p.cell > 0 && passage > 0 && p.terrain_spacing > 0 && p.surface_thickness > 0 &&
          p.fluid_depth > 0 && p.volume_height > 0))
        throw std::runtime_error(std::string(profile_relative) + ": layout sizes must be positive");
    if (!doc.HasMember("surfaces") || !doc["surfaces"].IsArray() || !doc.HasMember("items") ||
        !doc["items"].IsArray())
        throw std::runtime_error(std::string(profile_relative) + " lacks \"surfaces\" or \"items\" arrays");
    for (const auto &s : doc["surfaces"].GetArray())
    {
        SurfaceSpec spec{text(s, "name"), data_profile::strings(s, "surface_props"), {}, 0};
        spec.own = spec.props.size();
        for (auto &prop : spec.props)
            prop = rsr::lower(prop);
        spec.map = rsr::lower(text(s, "map"));
        if (spec.name.empty() || spec.props.empty())
            throw std::runtime_error(std::string(profile_relative) + ": every surface needs name and surface_props");
        p.surfaces.push_back(std::move(spec));
    }
    if (doc.HasMember("surface_types"))
    {
        const auto &v = doc["surface_types"];
        p.surface_section = text(v, "section");
        p.surface_note = text(v, "note");
        add_game_surfaces(p.surfaces, game_surface_types(text(v, "game_types")));
    }
    known_section(p.surface_section, "surface_types");
    for (const auto &i : doc["items"].GetArray())
    {
        ItemSpec spec;
        spec.name = text(i, "name");
        spec.make = text(i, "make");
        spec.cls = text(i, "class");
        spec.kind = text(i, "class_kind");
        spec.surface = text(i, "surface");
        spec.capability = text(i, "capability");
        spec.preset = text(i, "preset");
        spec.event = text(i, "event");
        spec.label = text(i, "label");
        spec.settings_key = text(i, "settings_key");
        spec.model_key = text(i, "model_key");
        spec.role = text(i, "role");
        spec.section = text(i, "section");
        spec.note = text(i, "note");
        spec.sky_map = text(i, "map");
        spec.layers = data_profile::strings(i, "layers");
        spec.lift = optional_number(i, "lift");
        spec.keys = text_pairs(i, "keys");
        spec.width = optional_number(i, "width");
        spec.depth = optional_number(i, "depth");
        spec.height = optional_number(i, "height");
        if (spec.name.empty() || spec.make.empty())
            throw std::runtime_error(std::string(profile_relative) + ": every item needs name and make");
        if (spec.make != "floor" && spec.make != "annotations")
            known_section(spec.section, "item " + spec.name);
        spec.end_lift = i.HasMember("end_lift") ? optional_number(i, "end_lift") : spec.lift;
        if (i.HasMember("zipline") && i["zipline"].IsObject())
        {
            const auto &z = i["zipline"];
            const auto flag = [&](const char *key, bool fallback) {
                return z.HasMember(key) && z[key].IsBool() ? z[key].GetBool() : fallback;
            };
            auto &d = spec.zipline;
            d.vertical = flag("vertical", d.vertical);
            d.preserve_velocity = flag("preserve_velocity", d.preserve_velocity);
            d.drop_to_bottom = flag("drop_to_bottom", d.drop_to_bottom);
            d.push_off_direction_x = flag("push_off_direction_x", d.push_off_direction_x);
            if (z.HasMember("speed_scale"))
                d.speed_scale = optional_number(z, "speed_scale");
            if (z.HasMember("length_scale"))
                d.length_scale = optional_number(z, "length_scale");
            if (z.HasMember("width"))
                d.width = optional_number(z, "width");
            if (z.HasMember("detach_distance"))
                d.detach_distance = std::uint32_t(optional_number(z, "detach_distance"));
            d.material = text(z, "material");
            if (z.HasMember("bends") && z["bends"].IsArray())
                for (const auto &b : z["bends"].GetArray())
                    if (b.IsArray() && b.Size() == 3 && b[0].IsNumber() && b[1].IsNumber() && b[2].IsNumber())
                        d.bends.push_back({b[0].GetDouble(), b[1].GetDouble(), b[2].GetDouble()});
        }
        if (spec.make == "trigger") // 1 item per trigger template
        {
            for (const auto &t : trigger_templates())
            {
                auto one = spec;
                one.name += ": " + std::string(t.label);
                one.trigger = t.id;
                one.note = std::string(t.description);
                // "setups": what the profile adds for a template by its id.
                const std::string id(t.id);
                if (i.HasMember("setups") && i["setups"].IsObject() && i["setups"].HasMember(id.c_str()))
                {
                    const auto &setup = i["setups"][id.c_str()];
                    if (auto note = text(setup, "note"); !note.empty())
                        one.note = std::move(note);
                    for (auto &row : text_pairs(setup, "keys"))
                        one.keys.push_back(std::move(row));
                    one.width = optional_number(setup, "width");
                    one.depth = optional_number(setup, "depth");
                    one.height = optional_number(setup, "height");
                    if (setup.HasMember("share"))
                        one.share = number(setup, "share", id.c_str());
                    if (!(one.share > 0 && one.share <= 1))
                        throw std::runtime_error(std::string(profile_relative) + ": " + id + ": share must be above 0 and at most 1");
                    if (setup.HasMember("with") && setup["with"].IsArray())
                        for (const auto &w : setup["with"].GetArray())
                            one.partners.push_back({text(w, "class"), text(w, "trigger"), optional_number(w, "x"),
                                                    optional_number(w, "y"), optional_number(w, "lift"),
                                                    text_pairs(w, "keys"), text_pairs(w, "outputs")});
                }
                p.items.push_back(std::move(one));
            }
            continue;
        }
        p.items.push_back(std::move(spec));
    }
    return p;
}

// ---------------------------------------------------------------- layout
struct Cell
{
    std::string name;
    Vec3 minimum, maximum; // z: floor top (0) to the item's own height
    Vec3 center() const { return {(minimum.x + maximum.x) / 2, (minimum.y + maximum.y) / 2, minimum.z}; }
};
std::string surface_item(const std::string &kind) { return "surface: " + kind; }
struct TowerExtent
{
    double min_x{}, min_y{}, max_x{}, max_y{}, top{};
};
// Seed-local bounds of the jump tower assembly measured on vanilla maps (assemblies.json), at the cable length most
// towers use; all zero while the file is not generated.
TowerExtent tower_extent()
{
    TowerExtent e;
    if (const auto *a = spawn_presets::tower_assembly())
    {
        Vec3 lo, hi;
        assemblies::extent(*a, assemblies::pick_length(*a, 0), lo, hi);
        e = {lo.x, lo.y, hi.x, hi.y, hi.z};
    }
    return e;
}
// Footprint and height a gameplay preset takes when it is placed at a cell's center: its entities' origins and brushes,
// measured on a scratch placement.
Vec3 gameplay_extent(const std::string &label)
{
    Vec3 size{};
    for (const auto &p : zipline_gameplay_presets())
        if (label == p.label)
        {
            Editor scratch;
            ZiplineGameplayState st;
            st.kind = p.kind;
            std::string ignored;
            const auto first = scratch.document().next_id;
            if (!place_zipline_gameplay(scratch, st, ignored))
                break;
            const auto grow = [&](Vec3 v) {
                size = {std::max(size.x, 2 * std::abs(v.x)), std::max(size.y, 2 * std::abs(v.y)), std::max(size.z, v.z)};
            };
            for (const auto &e : scratch.document().entities)
            {
                if (e.id < first)
                    continue;
                if (e.brushes.empty())
                    grow(e.origin());
                for (const auto &b : e.brushes)
                    for (const auto &f : b.faces)
                        for (const auto &v : f.points)
                            grow(v);
            }
            break;
        }
    return size;
}
struct Want
{
    std::string name;
    double w, d, h;
};
std::vector<Cell> pack(const std::vector<Want> &want, double gap_x, double gap_y, double &width, double &depth)
{
    std::vector<PackedArea> areas;
    for (const auto &w : want)
        areas.push_back({w.w, w.d});
    pack_areas(areas, gap_x, gap_y, width, depth);
    std::vector<Cell> cells;
    for (std::size_t i = 0; i < want.size(); ++i)
    {
        const auto &a = areas[i];
        cells.push_back({want[i].name, {a.x, a.y, 0}, {a.x + a.width, a.y + a.depth, want[i].h}});
    }
    return cells;
}
struct Section
{
    const SectionSpec *spec{};
    Vec3 minimum, maximum; // its whole ground, sign strip and margin included
};
// Every section is packed from its own items, surfaces and exhibits, then the sections are packed with walkways
// between them. A strip of sign_depth along the near (low y) edge of each section holds its sign, and the labels of the
// first row stand behind it.
void lay_out(const Profile &p, const std::vector<ReferenceExhibit> &exhibits, std::vector<Cell> &cells,
             std::vector<Section> &sections, double &top)
{
    cells.clear(), sections.clear();
    top = p.volume_height;
    std::vector<std::vector<Cell>> inner;
    std::vector<Want> blocks;
    for (const auto &section : p.sections)
    {
        std::vector<Want> want;
        for (const auto &i : p.items)
        {
            if (i.section != section.id || i.make == "floor" || i.make == "annotations")
                continue;
            // An entity without a body, or a volume to walk into, needs only the ground to step on it and read.
            const bool open = i.make == "point" || i.make == "trigger" || i.make == "audio" || i.make == "rui";
            const double side = open ? p.walk_in : p.cell;
            double w = i.width > 0 ? i.width : side, d = i.depth > 0 ? i.depth : side, h = std::max(p.volume_height, i.height);
            if (i.make == "zipline")
                h = std::max({h, i.lift, i.end_lift});
            if (i.make == "tower")
            {
                const auto e = tower_extent();
                w = std::max(w, e.max_x - e.min_x), d = std::max(d, e.max_y - e.min_y);
                h = std::max(h, e.top);
            }
            else if (i.make == "gameplay")
            {
                const auto e = gameplay_extent(i.preset);
                w = std::max(w, e.x), d = std::max(d, e.y), h = std::max(h, e.z);
            }
            top = std::max(top, h);
            want.push_back({i.name, w, d, h});
        }
        if (section.id == p.surface_section)
            for (const auto &s : p.surfaces)
                want.push_back({surface_item(s.name), p.walk_in, p.walk_in, p.surface_thickness});
        for (const auto &x : exhibits)
            if (x.section == section.id)
                want.push_back({x.name, x.width, x.depth, p.volume_height});
        double w = 0, d = 0;
        inner.push_back(pack(want, p.gap_x, p.gap_y, w, d));
        w = std::max(w, p.sign.rui.width);
        blocks.push_back({section.id, w + 2 * p.margin, p.sign_depth + p.gap_y + d + p.margin, top});
    }
    double width = 0, depth = 0;
    const auto placed = pack(blocks, p.walkway, p.walkway, width, depth);
    for (std::size_t n = 0; n < placed.size(); ++n)
    {
        const Vec3 at = placed[n].minimum - Vec3{std::floor(width / 2), std::floor(depth / 2), 0};
        const Vec3 size = placed[n].maximum - placed[n].minimum;
        sections.push_back({&p.sections[n], at, {at.x + size.x, at.y + size.y, 0}});
        const Vec3 origin = at + Vec3{p.margin, p.sign_depth + p.gap_y, 0};
        for (auto &c : inner[n])
        {
            c.minimum = c.minimum + origin, c.maximum = c.maximum + origin;
            cells.push_back(c);
        }
    }
}

// ---------------------------------------------------------------- background scan
struct FoundMaterial
{
    std::string material, surface_prop;
    fs::path package;
    bool loaded{}, fluid{}, opaque{}, own{};
};
struct FoundAsset
{
    std::string name;
    fs::path package;
    bool loaded{};
};
struct ScanResult
{
    std::map<std::string, FoundMaterial> surfaces; // surface kind name
    std::map<std::string, FoundAsset> models;      // capability
    std::vector<FoundMaterial> decals; // world materials whose first render state is depth-biased and blended
    std::map<std::string, std::size_t> rejected; // surface kind: materials of its type that are not opaque
    std::string audio_event, audio_why, sky_why;
    std::map<std::string, std::string> audio_events; // audio entity class: the event the installed maps use on it
    std::set<std::string> audio_authored; // events the audio items name that the banks hold and that are not silent
    std::string soundscape, soundscape_why; // native soundscape name of the installed game's soundscape script
    bool sky_ok{};
    SkyPreset sky;
    std::size_t materials_seen{}, models_seen{};
    std::string catalog_note; // which catalogs were available
    std::map<fs::path, std::vector<std::string>> water_of; // water world materials per package (scan cache)
};
struct ScanInput
{
    std::vector<SurfaceSpec> surfaces;
    std::vector<std::string> capabilities;
    double fit_x{}, fit_y{};
    std::string sky_map;
    std::vector<std::string> audio_events; // events the audio items name
    bool want_decal{};
    std::set<std::string> want_fluid; // surface kinds a fluid item needs as a water-volume material
    std::shared_ptr<const std::vector<Package>> loaded;
    std::shared_ptr<const AssetLocator> index;
    std::string index_why;
};
// Position of `prop` in the wanted list; -1: not listed.
int prop_rank(const std::string &prop, const std::vector<std::string> &wanted)
{
    const auto at = std::find(wanted.begin(), wanted.end(), prop);
    return at == wanted.end() ? -1 : int(at - wanted.begin());
}
// The game's own packages only (<game>/paks/Win64): the shared index and the loaded set also hold mods, whose assets
// a map cannot count on and whose materials may be another build's private copies.
// Whether `material` of `package` is a water world material (MapMaterialRole::Water's test), cached per package.
bool water_material(ScanResult &r, const fs::path &package, const std::string &material,
                    std::span<const Package> shared)
{
    auto it = r.water_of.find(package);
    if (it == r.water_of.end())
    {
        std::vector<std::string> list;
        try
        {
            list = map_water_materials_in(package, shared);
        }
        catch (const std::exception &)
        {
        }
        it = r.water_of.emplace(package, std::move(list)).first;
    }
    return std::find(it->second.begin(), it->second.end(), material) != it->second.end();
}
// A map-bound surface takes only materials its map ships: <map>.rpak or a patch variant <map>(NN).rpak.
bool from_map(const SurfaceSpec &s, const fs::path &package)
{
    if (s.map.empty())
        return true;
    const auto stem = rsr::lower(path_text(package.stem()));
    return stem == s.map || (stem.starts_with(s.map) && stem[s.map.size()] == '(');
}
// Facts of one world material the scan can choose from, read from the MATL and its shaders.
struct MaterialRow
{
    std::string name, prop;
    fs::path package;
    bool loaded{}, decal{}, opaque{}, square{};
    unsigned area{}, width{}, height{};
    std::uint64_t color{}; // colour texture
};
// Whether a shader set's pixel shader discards. The set may ship in another package than the material: the shared
// index names it. Shared by the scan workers; every answer and every opened package is kept for the run.
class ShaderCuts
{
    std::mutex mutex_;
    std::shared_ptr<const AssetLocator> index_;
    std::unordered_map<std::uint64_t, int> known_; // 1 discards, 0 does not, 2 has no pixel stage, -1 unreadable
    std::unordered_map<std::uint64_t, bool> tiles_; // colour texture: plain and repeating
    std::shared_ptr<ReferencePackages> packages_ = ReferencePackages::shared();

    static int read(std::span<const Package> from, std::uint64_t set)
    {
        try
        {
            const auto code = native_pixel_shader_code(from, set);
            if (code.empty())
                return 2; // no pixel stage: writes depth for every covered pixel, and no colour
            Microsoft::WRL::ComPtr<ID3DBlob> text;
            if (FAILED(D3DDisassemble(code.data(), code.size(), 0, nullptr, &text)))
                return -1;
            return std::string_view(static_cast<const char *>(text->GetBufferPointer()), text->GetBufferSize())
                           .find("discard_") != std::string_view::npos
                       ? 1
                       : 0;
        }
        catch (const std::exception &)
        {
            return -1;
        }
    }

  public:
    explicit ShaderCuts(std::shared_ptr<const AssetLocator> index) : index_(std::move(index)) {}
    // Game packages that hold an asset GUID, opened once.
    std::vector<std::shared_ptr<const std::vector<Package>>> holders(std::uint64_t guid)
    {
        std::vector<std::shared_ptr<const std::vector<Package>>> out;
        if (!index_)
            return out;
        for (const auto &path : packages_->holders(*index_, guid))
            try
            {
                out.push_back(packages_->open(path));
            }
            catch (const std::exception &)
            {
            }
        return out;
    }
    // Whether a material's colour texture is a plain repeating one. It may ship in another package than the material.
    bool tiles(const fs::path &package, std::uint64_t texture)
    {
        if (const auto known = tiles_.find(texture); known != tiles_.end())
            return known->second;
        std::optional<bool> value;
        try
        {
            value = texture_tiles(*packages_->open(package), texture);
        }
        catch (const std::exception &)
        {
        }
        if (!value)
            for (const auto &p : holders(texture))
                if ((value = texture_tiles(*p, texture)))
                    break;
        return tiles_[texture] = value.value_or(false);
    }
    int discards(std::span<const Package> own, std::uint64_t set)
    {
        if (!set)
            return -1;
        {
            std::lock_guard lock(mutex_);
            if (auto k = known_.find(set); k != known_.end())
                return k->second;
        }
        int value = read(own, set);
        if (value < 0)
            for (const auto &p : holders(set))
                if ((value = read(*p, set)) >= 0)
                    break;
        std::lock_guard lock(mutex_);
        return known_[set] = value;
    }
};
// Every usable world material of `pkg`: named with the world suffix, not a pass of another material, with a
// surface type the scan wants (or a decal). A surface is opaque when its colour pass neither blends nor is depth
// biased, and neither its colour shader nor its prepass shader discards (the same data the viewport draws from).
std::vector<MaterialRow> gather_materials(std::span<const Package> context, const Package &pkg, bool loaded,
                                          const std::string &world, const std::set<std::string> &wanted,
                                          ShaderCuts &cuts, std::stop_token stop)
{
    std::vector<std::pair<const Asset *, MaterialPreviewInfo>> infos;
    std::unordered_map<std::uint64_t, std::size_t> by_guid;
    std::set<std::uint64_t> passes; // materials that are only a pass of another one
    // The materials are read side by side: 1 package holds most of them.
    std::vector<std::optional<MaterialPreviewInfo>> read(pkg.assets.size());
    std::for_each(std::execution::par, pkg.assets.begin(), pkg.assets.end(), [&](const Asset &a) {
        if (a.type == "matl" && !stop.stop_requested())
            try
            {
                read[std::size_t(&a - pkg.assets.data())] = material_preview_info(context, pkg, a);
            }
            catch (const std::exception &)
            {
            }
    });
    if (stop.stop_requested())
        return {};
    for (const auto &a : pkg.assets)
        if (auto &info = read[std::size_t(&a - pkg.assets.data())])
        {
            for (const auto pass : info->pass_materials)
                if (pass && pass != a.guid)
                    passes.insert(pass);
            by_guid.emplace(a.guid, infos.size());
            infos.emplace_back(&a, std::move(*info));
        }
    const auto prepass_set = [&](std::uint64_t guid) -> std::uint64_t {
        if (auto at = by_guid.find(guid); at != by_guid.end())
            return infos[at->second].second.shader_set;
        for (const auto &held : cuts.holders(guid))
            for (const auto &a : held->front().assets)
                if (a.guid == guid && a.type == "matl")
                    return material_preview_info(*held, held->front(), a).shader_set;
        return 0;
    };
    std::vector<MaterialRow> out;
    for (const auto &[asset, info] : infos)
    {
        if (stop.stop_requested())
            return {};
        const auto name = rsr::lower(asset->name);
        if (!name.ends_with(world) || name.find("mrvn/i_") != name.npos || passes.count(asset->guid) ||
            info.render_states.empty() || !material_draws_alone(info) ||
            world_material_editor_only(world_material_name(asset->name)))
            continue;
        const auto &state = info.render_states.front();
        const bool biased = (state.rasterizer_flags & kMaterialRasterizerDepthBias) != 0,
                   blended = ((state.blend_states[0] >> 1) & 1) != 0;
        MaterialRow row{asset->name, rsr::lower(info.surface_prop), pkg.path, loaded, biased && blended};
        row.square = info.width && info.width == info.height;
        row.area = info.width * info.height;
        row.width = info.width, row.height = info.height;
        if (!info.textures.empty())
            row.color = info.textures.front(); // Apex material slot 0 is the colour texture
        if (!row.decal && !wanted.count(row.prop))
            continue;
        if (!biased && !blended)
            try
            {
                const auto prepass = info.pass_materials[unsigned(MaterialPass::depth_prepass)];
                const auto whole = [](int cut) { return cut == 0 || cut == 2; };
                row.opaque = cuts.discards(context, info.shader_set) == 0 &&
                             (!prepass || prepass == asset->guid || whole(cuts.discards(context, prepass_set(prepass))));
            }
            catch (const std::exception &)
            {
            }
        out.push_back(std::move(row));
    }
    return out;
}
// Chooses the material of every surface and the decals. Order of preference: a water world material for a fluid
// surface, then the type itself before related types, a texture that repeats at least twice across the exhibit at the
// game's texel density, a square texture (made to repeat both ways) before a strip, more texture area, a loaded
// package, and last the name so that every run chooses the same. The first of them whose image is a plain repeating
// one is taken, so a trim sheet or an atlas shows only when the type has nothing else.
void choose_materials(const ScanInput &in, ScanResult &r, const std::vector<MaterialRow> &rows,
                      std::span<const Package> shared, ShaderCuts &cuts, std::stop_token stop)
{
    r.materials_seen = rows.size();
    for (const auto &s : in.surfaces)
    {
        const bool want_fluid = in.want_fluid.count(s.name) > 0;
        using Key = std::tuple<bool, int, bool, bool, std::int64_t, bool, std::string>;
        std::vector<std::pair<Key, const MaterialRow *>> choices;
        const auto repeats = [&](const MaterialRow &m) {
            constexpr double several = 2;
            return several * m.width * native_texture_scale <= in.fit_x &&
                   several * m.height * native_texture_scale <= in.fit_y;
        };
        for (const auto &m : rows)
        {
            const int rank = prop_rank(m.prop, s.props);
            if (m.decal || rank < 0 || !from_map(s, m.package))
                continue;
            const bool fluid = want_fluid && water_material(r, m.package, m.name, shared);
            if (!fluid && !m.opaque)
            {
                r.rejected[s.name] += std::size_t(rank) < s.own;
                continue;
            }
            choices.push_back({Key{want_fluid && !fluid, rank, !repeats(m), !m.square, -std::int64_t(m.area), !m.loaded,
                                   m.name},
                               &m});
        }
        if (choices.empty())
            continue;
        std::sort(choices.begin(), choices.end());
        const auto own = [&](const auto &c) { return std::size_t(std::get<1>(c.first)) < s.own; };
        const auto fluid = [](const auto &c) { return !std::get<0>(c.first); };
        const auto *pick = &choices.front();
        if (!(want_fluid && fluid(*pick))) // a water surface is made by its shader, not by a colour image
            for (const auto &c : choices)
            {
                if (stop.stop_requested())
                    return;
                if (own(c) != own(choices.front()))
                    break;
                if (cuts.tiles(c.second->package, c.second->color))
                {
                    pick = &c;
                    break;
                }
            }
        const auto &m = *pick->second;
        r.surfaces[s.name] = {m.name, m.prop, m.package, m.loaded, want_fluid && fluid(*pick), m.opaque, own(*pick)};
    }
    if (!in.want_decal)
        return;
    // One decal per surface type decals are made for.
    std::map<std::string, std::vector<const MaterialRow *>> decals;
    for (const auto &m : rows)
        if (m.decal)
            decals[m.prop].push_back(&m);
    for (auto &[prop, choices] : decals)
    {
        std::sort(choices.begin(), choices.end(), [](const auto *a, const auto *b) {
            return std::tuple(!a->square, !a->loaded, a->name) < std::tuple(!b->square, !b->loaded, b->name);
        });
        // Water draws by the depth of what lies under it, and a decal lies on its ground: another decal of the type
        // shows it better. A type with water only keeps it, and its note says so.
        const auto dry = std::find_if(choices.begin(), choices.end(), [&](const auto *m) {
            return !stop.stop_requested() && !water_material(r, m->package, m->name, shared);
        });
        if (stop.stop_requested())
            return;
        const auto *m = dry == choices.end() ? choices.front() : *dry;
        FoundMaterial found{m->name, prop, m->package, m->loaded};
        found.fluid = dry == choices.end();
        r.decals.push_back(std::move(found));
    }
}
bool model_has(const std::string &capability, const ModelMetadata &m)
{
    const bool solid = m.collision && !m.collision->triangles.empty();
    if (capability == "physics")
        return solid && !m.physics.empty() && m.mass > 0;
    if (capability == "animated")
        return m.bones.size() > 1;
    if (capability == "collision")
        return solid;
    return false;
}
// Most specific first so a physics model is not spent on a plain collision slot.
int capability_order(const std::string &c) { return c == "physics" ? 0 : c == "animated" ? 1 : 2; }
bool models_done(const ScanInput &in, const ScanResult &r)
{
    for (const auto &c : in.capabilities)
        if (!r.models.count(c))
            return false;
    return true;
}
// What the scan needs of 1 model: whether it fits its cell and which of the wanted capabilities it has.
struct ModelRow
{
    const Asset *asset{};
    bool read{}, fits{};
    std::set<std::string> can;
};
// Every model of `pkg` (named in `names` unless null), read side by side, in the package's own order.
std::vector<ModelRow> read_models(const ScanInput &in, const Package &pkg, const std::set<std::string> *names,
                                  std::stop_token stop)
{
    std::vector<ModelRow> rows;
    for (const auto &asset : pkg.assets)
        if (asset.type == "mdl_" && (!names || names->count(rsr::lower(asset.name))))
            rows.push_back({&asset});
    std::for_each(std::execution::par, rows.begin(), rows.end(), [&](ModelRow &row) {
        if (!stop.stop_requested())
            try
            {
                const auto m = model_metadata(pkg, *row.asset);
                row.read = true;
                const double sx = m.hull_max[0] - m.hull_min[0], sy = m.hull_max[1] - m.hull_min[1],
                             sz = m.hull_max[2] - m.hull_min[2];
                // must stand inside its own cell without overlapping a neighbour
                row.fits = sx > 0 && sy > 0 && sz > 0 && sx <= in.fit_x && sy <= in.fit_y;
                for (const auto &c : in.capabilities)
                    if (row.fits && model_has(c, m))
                        row.can.insert(c);
            }
            catch (const std::exception &)
            {
            }
    });
    return rows;
}
void consider_model(const ScanInput &in, ScanResult &r, const Package &pkg, const ModelRow &row, bool loaded)
{
    if (!row.read)
        return;
    ++r.models_seen;
    for (const auto &c : in.capabilities)
        if (!r.models.count(c) && row.can.count(c))
        {
            for (const auto &[_, used] : r.models)
                if (used.name == row.asset->name)
                    return;
            r.models[c] = {row.asset->name, pkg.path, loaded};
            return;
        }
}
// Installed packages (shared asset index) that hold names ending in `suffixes` of `type`, minus loaded ones.
std::map<fs::path, std::set<std::string>> installed_holders(const AssetLocator &index,
                                                            std::span<const std::string_view> suffixes,
                                                            std::string_view type, const std::set<fs::path> &skip,
                                                            std::stop_token stop)
{
    std::map<fs::path, std::set<std::string>> out;
    std::map<fs::path, bool> wanted;
    if (!stop.stop_requested())
        index.each_holder(index.names_ending(suffixes), [&](std::size_t, const fs::path &package, std::string_view name,
                                                            std::string_view of) {
            if (of != type)
                return;
            auto [at, first] = wanted.try_emplace(package);
            if (first)
                at->second = !skip.count(package) && reference_game_package(package);
            if (at->second)
                out[package].insert(rsr::lower(std::string(name)));
        });
    return out;
}
// An event the installed game's maps place on 1 audio entity class: as first written, the maps, the placements.
struct StockAudioUse
{
    std::string name;
    std::set<std::string> maps;
    std::size_t placed = 0;
};
// Per audio entity class (audio-entities.json), the events its event keys carry in the .ent files of every installed
// map VPK, keyed by lower-case event name. A VPK or file that cannot be read contributes nothing.
std::map<std::string, std::map<std::string, StockAudioUse>> stock_map_audio_events(std::stop_token stop)
{
    std::map<std::string, std::map<std::string, StockAudioUse>> out;
    std::string error;
    const auto maps = list_retail_apex_maps(error);
    std::vector<std::map<std::string, std::map<std::string, StockAudioUse>>> of_map(maps.size());
    map_parallel_for(maps.size(), {.memory_budget_bytes = map_memory_budget(0)}, [&](std::size_t job) {
        const auto &vpk = maps[job];
        auto &found = of_map[job];
        if (stop.stop_requested())
            return;
        try
        {
            const auto package = open_vpk(vpk.dir_vpk);
            for (const auto &asset : package.assets)
            {
                if (!rsr::lower(asset.name).ends_with(".ent"))
                    continue;
                const auto exported = export_vpk(package, asset, false);
                if (exported.files.empty())
                    continue;
                const auto file = bsp::read_entity_partition_file(exported.files.front().bytes);
                if (!file)
                    continue;
                // Entity text: blocks in braces of quoted key and value pairs.
                std::vector<std::pair<std::string_view, std::string_view>> pairs;
                std::string_view key;
                bool has_key = false;
                const auto text = file->body;
                for (std::size_t at = 0; at < text.size(); ++at)
                {
                    if (text[at] == '{')
                        pairs.clear(), has_key = false;
                    else if (text[at] == '"')
                    {
                        const auto end = text.find('"', at + 1);
                        if (end == text.npos)
                            break;
                        const auto token = text.substr(at + 1, end - at - 1);
                        if (has_key)
                            pairs.emplace_back(key, token);
                        else
                            key = token;
                        has_key = !has_key;
                        at = end;
                    }
                    else if (text[at] == '}')
                    {
                        const auto value = [&](std::string_view name) {
                            for (const auto &[k, v] : pairs)
                                if (k == name)
                                    return v;
                            return std::string_view{};
                        };
                        if (const auto *spec = find_audio_entity(value("classname")))
                            for (const auto event_key : spec->event_keys)
                                if (const auto event = value(event_key); !event.empty())
                                {
                                    auto &use = found[std::string(spec->classname)][rsr::lower(std::string(event))];
                                    if (use.name.empty())
                                        use.name = event;
                                    use.maps.insert(vpk.map);
                                    ++use.placed;
                                }
                        pairs.clear();
                    }
                }
            }
        }
        catch (const std::exception &)
        {
        }
    });
    for (const auto &found : of_map)
        for (const auto &[classname, events] : found)
            for (const auto &[key, use] : events)
            {
                auto &sum = out[classname][key];
                if (sum.name.empty())
                    sum.name = use.name;
                sum.maps.insert(use.maps.begin(), use.maps.end());
                sum.placed += use.placed;
            }
    return out;
}
void run_scan(std::stop_token stop, ScanInput in, std::shared_ptr<ScanResult> out, std::shared_ptr<std::mutex> m,
              std::shared_ptr<std::atomic_bool> done)
{
    ScanResult r;
    rsr::job_log::Job log("rebuild", "scan for the reference map", stop);
    struct Finish
    {
        std::atomic_bool &flag;
        ~Finish() { flag = true; }
    } finish{*done};
    // Audio and sky read other files than the package scan and fill their own fields, so the 3 run side by side.
    const auto packages = ReferencePackages::shared();
    std::set<fs::path> loaded_paths;
    std::jthread audio_worker, sky_worker, model_worker; // last: joined before what they use goes
    try
    {
        audio_worker = std::jthread([&, place = rsr::job_log::here] {
            const rsr::job_log::Bind bound(place);
            const rsr::job_log::Item task("task", "audio events", false, false);
            // Audio events of the installed game banks (blocking reader, so it runs here).
            try
            {
                const auto audio = index_game_audio_events();
                if (!audio.names.empty())
                {
                    // A bank also holds events of pure silence that the game plays to mute everything else, and events
                    // for menus, music and speech. So the event of each audio class is one the installed game's own maps
                    // place on that class, and it has to decode to sound. Of those, the one most maps use is the one a
                    // player has heard most; among equally used ones the loudest is taken. The decoder is the one beside
                    // the banks; without it no event can be judged, so none is placed.
                    for (const auto &bank : audio.index.banks)
                        if (auto_configure_audio_codec(fs::path(std::u8string(bank.begin(), bank.end()))))
                            break;
                    if (audio_codec_path().empty())
                        r.audio_why = "no audio decoder was found beside the installed audio banks, so no event can be "
                                      "checked for sound";
                    else
                    {
                        AudioEventProbe probe(audio);
                        std::string undecoded;
                        std::size_t offered = 0;
                        const auto choose = [&](const std::map<std::string, StockAudioUse> &events) {
                            std::vector<const std::pair<const std::string, StockAudioUse> *> order;
                            for (const auto &event : events)
                                order.push_back(&event);
                            offered += order.size();
                            std::ranges::stable_sort(
                                order, [](auto a, auto b) { return a->second.maps.size() > b->second.maps.size(); });
                            std::string best;
                            for (std::size_t first = 0; first < order.size() && best.empty();)
                            {
                                auto last = first;
                                double level = 0;
                                std::size_t placed = 0;
                                for (; last < order.size() &&
                                       order[last]->second.maps.size() == order[first]->second.maps.size();
                                     ++last)
                                {
                                    if (stop.stop_requested())
                                        return best;
                                    const auto &use = order[last]->second;
                                    std::string why;
                                    const auto sound = probe.sound(use.name, &why);
                                    if (sound == EventSound::Unknown && undecoded.empty())
                                        undecoded = use.name + ": " + why;
                                    if (sound != EventSound::Audible)
                                        continue;
                                    const auto heard = probe.level(use.name);
                                    if (heard > level || (heard == level && use.placed > placed))
                                        best = use.name, level = heard, placed = use.placed;
                                }
                                first = last;
                            }
                            return best;
                        };
                        const auto stock = stock_map_audio_events(stop);
                        std::map<std::string, StockAudioUse> all;
                        for (const auto &[classname, events] : stock)
                        {
                            if (auto event = choose(events); !event.empty())
                                r.audio_events.emplace(classname, std::move(event));
                            for (const auto &[key, use] : events)
                            {
                                auto &sum = all[key];
                                sum.name = use.name;
                                sum.maps.insert(use.maps.begin(), use.maps.end());
                                sum.placed += use.placed;
                            }
                        }
                        // A class no installed map places takes the event the maps use most on any audio class.
                        r.audio_event = choose(all);
                    // An event an item names itself is used when a bank holds it and it is not silence.
                    for (const auto &name : in.audio_events)
                        if (const auto sound = probe.sound(name);
                            sound == EventSound::Audible || sound == EventSound::Unknown)
                            r.audio_authored.insert(name);
                        if (r.audio_event.empty())
                            r.audio_why = (offered ? "no event the installed maps place on an audio entity decodes to sound"
                                                   : "no installed map VPK places an audio entity with an event") +
                                          (undecoded.empty() ? std::string() : " (" + undecoded + ")");
                    }
                }
                else
                    r.audio_why = audio.index.errors.empty() ? "the installed game has no audio/ship/*.mbnk event names"
                                                             : "audio bank index failed: " + audio.index.errors.front();
            }
            catch (const std::exception &e)
            {
                r.audio_why = std::string("audio bank index failed: ") + e.what();
            }
            // Native soundscape names: the installed game's platform/scripts/audio soundscape script.
            try
            {
                const auto root = environment_game_folder();
                const auto file = root / "platform" / "scripts" / "audio" / "audio_soundscapes.txt";
                std::error_code ec;
                if (root.empty() || !fs::is_regular_file(file, ec))
                    r.soundscape_why = "the installed game has no " + path_text(file);
                else
                {
                    const auto bytes = read_file(file);
                    std::vector<std::string> names;
                    for (const auto &d : audio_zones::parse_stock(
                             std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())))
                        if (!d.name.empty())
                            names.push_back(d.name);
                    std::sort(names.begin(), names.end());
                    if (names.empty())
                        r.soundscape_why = path_text(file) + " defines no soundscape";
                    else
                        r.soundscape = names.front();
                }
            }
            catch (const std::exception &e)
            {
                r.soundscape_why = std::string("soundscape script unreadable: ") + e.what();
            }
            rsr::load_trace("reference map: audio events chosen");
        });
        sky_worker = std::jthread([&, place = rsr::job_log::here] {
            const rsr::job_log::Bind bound(place);
            const rsr::job_log::Item task("task", "skies", false, false);
            try
            {
                // Sky preset of the profile's map, read from its installed map VPK.
                if (!in.sky_map.empty())
                    r.sky_ok = installed_map_sky(in.sky_map, r.sky, r.sky_why);
            }
            catch (const std::exception &e)
            {
                r.sky_why = std::string("sky preset unreadable: ") + e.what();
            }
            rsr::load_trace("reference map: sky read");
        });
        const auto &names = map_material_names();
        const std::string world = rsr::lower(names.world_suffix() + names.packed);
        std::span<const Package> loaded;
        if (in.loaded)
        {
            loaded = *in.loaded;
            for (const auto &p : loaded)
                loaded_paths.insert(p.path);
        }
        r.catalog_note = std::to_string(loaded.size()) + " loaded packages, installed asset index " +
                         (in.index ? "ready" : "unavailable (" + in.index_why + ")");
        // Models: the loaded packages, then every other package of the game the shared asset index knows. Packages are
        // read several at a time and judged in order, so the choice does not depend on which is read first.
        model_worker = std::jthread([&, loaded, place = rsr::job_log::here] {
            const rsr::job_log::Bind bound(place);
            const rsr::job_log::Item task("task", "models", false, false);
            try
            {
                for (const auto &pkg : loaded)
                {
                    if (stop.stop_requested() || models_done(in, r))
                        break;
                    if (reference_game_package(pkg.path))
                        for (const auto &row : read_models(in, pkg, nullptr, stop))
                            if (!models_done(in, r))
                                consider_model(in, r, pkg, row, true);
                }
                if (in.index && !models_done(in, r))
                {
                    const std::string_view suffix[] = {".rmdl"};
                    const auto held = installed_holders(*in.index, suffix, "mdl_", loaded_paths, stop);
                    std::vector<std::pair<const fs::path *, const std::set<std::string> *>> order;
                    for (const auto &[path, names] : held)
                        order.push_back({&path, &names});
                    const std::size_t together = std::max(1u, std::thread::hardware_concurrency());
                    for (std::size_t first = 0; first < order.size() && !stop.stop_requested() && !models_done(in, r);
                         first += together)
                    {
                        struct Read
                        {
                            std::shared_ptr<const std::vector<Package>> package;
                            std::vector<ModelRow> rows;
                        };
                        std::vector<Read> batch(std::min(together, order.size() - first));
                        std::for_each(std::execution::par, batch.begin(), batch.end(), [&](Read &x) {
                            try
                            {
                                const auto &[path, names] = order[first + std::size_t(&x - batch.data())];
                                x.package = packages->open(*path);
                                x.rows = read_models(in, x.package->front(), names, stop);
                            }
                            catch (const std::exception &)
                            {
                            }
                        });
                        for (const auto &x : batch)
                            for (const auto &row : x.rows)
                                if (!models_done(in, r))
                                    consider_model(in, r, x.package->front(), row, false);
                    }
                }
            }
            catch (const std::exception &e)
            {
                rsr::load_trace(std::string("reference map: model scan stopped: ") + e.what());
            }
            rsr::load_trace("reference map: models chosen, " + std::to_string(r.models_seen) + " read");
        });
        // Every world material of the game: the loaded packages (what the editor previews and the build isolates
        // from) and every other installed package that holds one. Packages are read side by side.
        {
            std::set<std::string> wanted;
            for (const auto &surface : in.surfaces)
                wanted.insert(surface.props.begin(), surface.props.end());
            struct Source
            {
                const Package *open{};
                fs::path path;
            };
            std::vector<Source> sources;
            for (const auto &p : loaded)
                if (reference_game_package(p.path))
                    sources.push_back({&p, p.path});
            if (in.index)
            {
                const std::string_view suffix[] = {world};
                for (const auto &[path, _] : installed_holders(*in.index, suffix, "matl", loaded_paths, stop))
                    sources.push_back({nullptr, path});
            }
            const ui::TextureDecodeSession decoder;
            ShaderCuts cuts(in.index);
            std::vector<std::vector<MaterialRow>> found(sources.size());
            std::atomic_size_t next{};
            {
                std::vector<std::jthread> readers;
                const auto count = std::min<std::size_t>(sources.size(), std::max(1u, std::thread::hardware_concurrency()));
                for (std::size_t n = 0; n < count; ++n)
                    readers.emplace_back([&, place = rsr::job_log::here] {
                        const rsr::job_log::Bind bound(place);
                        for (std::size_t at; !stop.stop_requested() && (at = next++) < sources.size();)
                            try
                            {
                                if (sources[at].open)
                                    found[at] = gather_materials(loaded, *sources[at].open, true, world, wanted, cuts, stop);
                                else
                                {
                                    const auto own = packages->open(sources[at].path);
                                    found[at] = gather_materials(*own, own->front(), false, world, wanted, cuts, stop);
                                }
                            }
                            catch (const std::exception &)
                            {
                            }
                    });
            }
            if (stop.stop_requested())
                return;
            std::vector<MaterialRow> rows;
            for (auto &f : found)
                rows.insert(rows.end(), std::make_move_iterator(f.begin()), std::make_move_iterator(f.end()));
            choose_materials(in, r, rows, loaded, cuts, stop);
            rsr::load_trace("reference map: materials chosen from " + std::to_string(sources.size()) + " packages");
        }
    }
    catch (const std::exception &e)
    {
        r.catalog_note += std::string("; scan stopped: ") + e.what();
        log.fail(e.what());
    }
    if (model_worker.joinable())
        model_worker.join();
    if (audio_worker.joinable())
        audio_worker.join();
    if (sky_worker.joinable())
        sky_worker.join();
    std::lock_guard lock(*m);
    *out = std::move(r);
}

// ---------------------------------------------------------------- session
struct Session
{
    Editor *editor{};
    std::uint64_t generation{}, written_revision{};
    bool active{};
    Profile profile;
    std::vector<Cell> cells;
    std::vector<Section> sections;
    std::vector<ReferenceExhibit> exhibits;
    std::string pad_material;        // what the section floors carry once resolved
    std::map<std::string, std::string> floors; // and what each of them got, by section id
    std::set<ObjectId> known;        // objects that already belong to an item
    std::uint64_t last_note{};       // highest note id of the document the run has read or written
    double top{};
    ReferenceMapReport report;
    std::vector<Annotation> labels;
    struct Panel // an in-game label waiting for the whole map, so it can be stood clear of all of it
    {
        std::string section, title, note;
        ObjectId about{}; // the object it tells about; 0: the whole item
        std::string item{}; // set on the label of an item with ground of its own
    };
    std::vector<Panel> panels;
    std::jthread measuring;          // reads the models of the finished map
    std::shared_ptr<std::map<std::string, ReferenceMapReport::ModelSize>> sizes; // its result
    std::shared_ptr<std::atomic_bool> measured;
    std::set<std::string> labelled;  // items that have theirs
    std::set<std::string> pending;
    bool scan_started{}, scan_applied{};
    std::shared_ptr<ScanResult> result = std::make_shared<ScanResult>();
    std::shared_ptr<std::mutex> mutex = std::make_shared<std::mutex>();
    std::shared_ptr<std::atomic_bool> done = std::make_shared<std::atomic_bool>(false);
    std::jthread worker;
};
Session &session()
{
    static Session s;
    return s;
}
const ReferenceMapItem *item_of(const Session &s, std::string_view name) { return s.report.find(name); }
void set_item(Session &s, const std::string &name, bool ok, std::string reason)
{
    for (auto &i : s.report.items)
        if (i.name == name)
        {
            i.ok = ok, i.reason = std::move(reason);
            if (ok || !i.reason.starts_with("pending"))
                s.pending.erase(name);
            return;
        }
    s.report.items.push_back({name, ok, reason});
    if (!ok && s.report.items.back().reason.starts_with("pending"))
        s.pending.insert(name);
}
// An exhibit whose content is not installed: nothing of it is placed or reported.
void leave_out(Session &s, const std::string &name)
{
    std::erase_if(s.report.items, [&](const ReferenceMapItem &i) { return i.name == name; });
    s.pending.erase(name);
    rsr::load_trace("reference map: left out " + name + ", its content is not installed");
}
void set_pending(Session &s, const std::string &name, const std::string &what)
{
    set_item(s, name, false, "pending: " + what);
}
const Cell *cell_of(const Session &s, std::string_view name)
{
    for (const auto &c : s.cells)
        if (c.name == name)
            return &c;
    return nullptr;
}
std::string class_for(const ItemSpec &i)
{
    return !i.cls.empty() ? i.cls : std::string(rb_class_of_kind_s3(i.kind));
}
void place_keys(Editor &e, ObjectId id, const std::string &cls, const ItemSpec *item = nullptr)
{
    for (const auto &[k, v] : rb_class_placement_keys_s3(cls))
        e.set_entity_property(id, std::string(k), std::string(v));
    if (item)
        for (const auto &[k, v] : item->keys)
            e.set_entity_property(id, k, v);
}
void label(Session &s, const std::string &text, Vec3 at, Vec3 extent, ObjectId target = 0)
{
    Annotation a;
    a.id = s.labels.size() + 1;
    a.target = target;
    a.position = at;
    if (target)
        a.offset = {0, 0, s.profile.label_lift};
    a.extent = extent;
    a.text = text;
    s.labels.push_back(std::move(a));
}
// An in-game label. Its text is the same note the editor shows, so whatever is placed and described has one.
void panel(Session &s, const std::string &section, const std::string &title, const std::string &note, ObjectId about)
{
    if (!s.profile.label.rui.asset.empty() && !title.empty())
        s.panels.push_back({section, title, note, about});
}
// ---------------------------------------------------------------- where labels stand
SignPanel panel_of(double lift, double height, double width, double reach)
{
    const double bottom = lift - height / 2; // a part below the ground is not seen
    return {width, std::max(0., bottom), lift + height / 2, reach, std::max(0., -bottom)};
}
struct Extent
{
    SignBox box{{HUGE_VAL, HUGE_VAL, HUGE_VAL}, {-HUGE_VAL, -HUGE_VAL, -HUGE_VAL}};
    bool any{};
    void add(const Vec3 &p)
    {
        auto &[low, high] = box;
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        any = true;
    }
    void add(const Extent &o)
    {
        if (o.any)
            add(o.box.low), add(o.box.high);
    }
    void widen(double by)
    {
        box.low = box.low - Vec3{by, by, by}, box.high = box.high + Vec3{by, by, by};
    }
};
bool three(const Entity &e, std::string_view key, Vec3 &v)
{
    std::istringstream in(e.property(std::string(key)));
    in.imbue(std::locale::classic());
    return bool(in >> v.x >> v.y >> v.z);
}
bool is_label(const Entity &e) { return !e.property(std::string(map_scripts::world_rui_face_key)).empty(); }
// How much room an object takes as the game shows it. `drawn`: false when players do not see it (a trigger volume).
Extent extent_of(const Brush &b, bool &drawn)
{
    Extent out;
    std::vector<FacePolygon> faces;
    std::string error;
    if (!polygons(b, faces, error))
        return out;
    double bulge = 0;
    drawn = false;
    for (const auto &f : b.faces)
        if (!isolation_tool_surface(f.material))
            drawn = true, bulge = std::max(bulge, reference_material_bulge(f.material));
    for (const auto &f : faces)
        for (const auto &p : f.vertices)
            out.add(p);
    if (out.any)
        out.widen(bulge);
    return out;
}
Extent extent_of(const Entity &e, const std::map<std::string, ReferenceMapReport::ModelSize> &models)
{
    Extent out;
    const auto at = e.origin();
    Vec3 low, high;
    if (const auto size = models.find(rsr::lower(e.property("model"))); size != models.end())
    {
        Vec3 angles;
        three(e, "angles", angles);
        double scale = 1;
        if (std::istringstream in(e.property("modelscale")); !(in >> scale) || !(scale > 0))
            scale = 1;
        const auto &m = size->second;
        for (const double x : {m.low.x, m.high.x})
            for (const double y : {m.low.y, m.high.y})
                for (const double z : {m.low.z, m.high.z})
                    out.add(at + rotate_prop({x, y, z}, angles) * scale);
    }
    else if (WorldRuiShape shape; world_rui_shape(e, shape) && !shape.outline.empty())
        for (const auto &p : shape.outline)
            out.add(p), out.add(p + shape.move);
    else if (three(e, "mins", low) && three(e, "maxs", high)) // a volume without brushes
        out.add(at + low), out.add(at + high);
    else // a character, a light, an effect: as much as a person
    {
        const double half = reference_passage() / 4;
        out.add(at - Vec3{half, half, 0}), out.add(at + Vec3{half, half, 4 * half});
    }
    return out;
}
void add_land(SignScene &scene, const TerrainMesh &t)
{
    for (const auto &x : t.triangles)
    {
        const auto at = [&](int i) {
            const auto &p = t.vertices[x.indices[i]].position;
            return Vec3{p.x, p.y, p.z};
        };
        scene.land.push_back({at(0), at(1), at(2)});
    }
}
// Everything a label must stay out of, and the room each object takes by its id.
SignScene sign_scene(const Document &d, const std::map<std::string, ReferenceMapReport::ModelSize> &models,
                     std::map<ObjectId, Extent> &room)
{
    SignScene scene;
    for (const auto &e : d.entities)
    {
        Extent whole;
        for (const auto &b : e.brushes)
        {
            bool drawn = false;
            const auto x = extent_of(b, drawn);
            whole.add(x);
            room[b.id] = x;
            if (x.any && drawn)
                scene.solid.push_back(x.box);
        }
        if (rb_is_world_class_s3(e.property("classname")) || is_label(e))
            continue;
        if (e.brushes.empty())
        {
            whole = extent_of(e, models);
            if (!npc_point_invisible(e))
                scene.solid.push_back(whole.box);
        }
        room[e.id] = whole;
    }
    for (const auto &t : d.terrains)
    {
        add_land(scene, t);
        double bulge = 0;
        for (const auto &m : t.materials)
            bulge = std::max(bulge, reference_material_bulge(m));
        auto &x = room[t.id];
        for (const auto &v : t.vertices)
            x.add(Vec3{v.position.x, v.position.y, v.position.z});
        if (x.any)
            x.widen(bulge);
        if (bulge > 0) // it moves in the game, so all it can reach is taken
            scene.solid.push_back(x.box);
    }
    return scene;
}
// A label stands clear of the finished map and of the labels before it, by the object or item it tells about.
std::vector<Vec3> panel_spots(const Session &s, const Document &d, const std::vector<Session::Panel> &panels)
{
    const auto &spec = s.profile.label;
    const auto shape = panel_of(spec.lift, spec.rui.height, spec.rui.width, spec.reach);
    std::map<ObjectId, Extent> room;
    auto scene = sign_scene(d, s.report.models, room);
    std::map<std::string, Extent> items; // what each item shows
    for (const auto &o : s.report.objects)
        if (const auto it = room.find(o.id); it != room.end())
            items[o.item].add(it->second);
    for (const auto &x : s.report.shown)
        items[x.item] = {}, items[x.item].add(x.low), items[x.item].add(x.high);
    const auto take = [&](const Vec3 &ground, const SignPanel &p) {
        const Vec3 half{p.width / 2, p.width / 2, 0};
        scene.solid.push_back({ground - half + Vec3{0, 0, p.bottom}, ground + half + Vec3{0, 0, p.top}});
    };
    std::vector<Vec3> out;
    for (const auto &p : panels)
    {
        Extent content;
        if (p.about)
        {
            if (const auto it = room.find(p.about); it != room.end())
                content = it->second;
        }
        else if (const auto it = items.find(p.item); it != items.end())
            content = it->second;
        if (const auto *c = cell_of(s, p.item))
        {
            // An item can reach past its own ground (a sky, a sound); its label stays at the part that is on it.
            auto &[low, high] = content.box;
            const Vec3 a{std::max(low.x, c->minimum.x), std::max(low.y, c->minimum.y), low.z},
                b{std::min(high.x, c->maximum.x), std::min(high.y, c->maximum.y), high.z};
            if (content.any && a.x <= b.x && a.y <= b.y)
                low = a, high = b;
            else
                content.box = {{c->minimum.x, c->minimum.y, 0}, {c->maximum.x, c->maximum.y, 0}};
        }
        const auto ground = place_sign_at(scene, shape, content.box);
        take(ground, shape);
        out.push_back(ground + Vec3{0, 0, spec.lift});
    }
    return out;
}
// Reads the size of every model of the finished map in the background. True once they are in the report.
bool models_measured(Session &s, const Document &d)
{
    if (!s.measured)
    {
        std::set<std::string> names;
        for (const auto &e : d.entities)
            if (const auto model = rsr::lower(e.property("model")); !model.empty() && model.front() != '*')
                names.insert(model);
        std::string why;
        auto index = installed_asset_index(&why);
        if (!index && why.empty())
            return false; // loading
        s.sizes = std::make_shared<std::map<std::string, ReferenceMapReport::ModelSize>>();
        s.measured = std::make_shared<std::atomic_bool>(false);
        s.measuring = std::jthread([names = std::vector<std::string>(names.begin(), names.end()), index,
                                    loaded = map_assets_packages(), out = s.sizes,
                                    done = s.measured](std::stop_token stop) {
            std::map<std::filesystem::path, std::set<std::string>> wanted; // 1 package is opened once
            const auto read = [&](const Package &package, const std::set<std::string> *only) {
                for (const auto &a : package.assets)
                {
                    const auto name = a.type == "mdl_" ? rsr::lower(a.name) : std::string{};
                    if (stop.stop_requested() || name.empty() || out->contains(name) ||
                        !(only ? only->contains(name) : std::binary_search(names.begin(), names.end(), name)))
                        continue;
                    try
                    {
                        const auto m = model_metadata(package, a);
                        (*out)[name] = {{m.hull_min[0], m.hull_min[1], m.hull_min[2]},
                                        {m.hull_max[0], m.hull_max[1], m.hull_max[2]}};
                    }
                    catch (const std::exception &e)
                    {
                        rsr::load_trace("reference map: size of " + name + ": " + e.what());
                    }
                }
            };
            try
            {
                if (loaded)
                    for (const auto &p : *loaded)
                        read(p, nullptr);
                std::set<std::size_t> placed;
                if (index)
                    index->each_holder(names, [&](std::size_t i, const std::filesystem::path &package, std::string_view,
                                                  std::string_view type) {
                        if (type == "mdl_" && !out->contains(names[i]) && reference_game_package(package) &&
                            placed.insert(i).second)
                            wanted[package].insert(names[i]);
                    });
                const auto packages = ReferencePackages::shared();
                for (const auto &[path, models] : wanted)
                    try
                    {
                        if (!stop.stop_requested())
                            read(packages->open(path)->front(), &models);
                    }
                    catch (const std::exception &e)
                    {
                        rsr::load_trace("reference map: sizes of the models in " + path_text(path.filename()) + ": " +
                                        e.what());
                    }
            }
            catch (const std::exception &e)
            {
                rsr::load_trace(std::string("reference map: model sizes: ") + e.what());
            }
            *done = true;
        });
    }
    if (!*s.measured)
        return false;
    if (s.measuring.joinable())
    {
        s.measuring.join();
        s.report.models = *s.sizes;
    }
    return true;
}
// The profile gives the place of a RUI model on the ground; its height follows from the measured size of the model.
bool stand_rui_models(const Session &s, Editor &e, std::string &error)
{
    Document doc = e.document();
    bool moved = false;
    for (const auto &[id, floor] : reference_rui_models())
        for (auto &x : doc.entities)
            if (x.id == id && s.report.models.contains(rsr::lower(x.property("model"))))
            {
                auto at = x.origin();
                const double gap = extent_of(x, s.report.models).box.low.z - floor;
                if (gap <= 1. / 32) // a BSP coordinate step
                    continue;
                at.z -= gap;
                char text[96];
                std::snprintf(text, sizeof text, "%.9g %.9g %.9g", at.x, at.y, at.z);
                x.set_property("origin", text);
                moved = true;
            }
    return !moved || e.apply_document(std::move(doc), error);
}
void write_panels(Session &s, Editor &e)
{
    if (s.panels.empty())
        return set_item(s, "in-game labels", true, "nothing to label");
    const auto &spec = s.profile.label;
    const auto panels = std::exchange(s.panels, {});
    const auto spots = panel_spots(s, e.document(), panels);
    const auto coordinates = [](std::initializer_list<double> values) {
        std::string out;
        for (const double v : values)
        {
            // The shortest text that reads back as the same number, so a label still touches its object.
            char b[64];
            const auto end = std::to_chars(b, b + sizeof b, v).ptr;
            out += (out.empty() ? "" : " ") + std::string(b, end);
        }
        return out;
    };
    Document doc = e.document();
    std::vector<ObjectId> ids;
    for (std::size_t i = 0; i < panels.size() && doc.next_id < max_next_id; ++i)
    {
        const auto &p = panels[i];
        const auto &at = spots[i];
        Entity x;
        x.id = doc.next_id++;
        x.set_property("classname", "info_target");
        x.set_property("origin", coordinates({at.x, at.y, at.z}));
        x.set_property("angles", "0 90 0");
        x.set_property(std::string(map_scripts::world_rui_key), spec.rui.asset);
        x.set_property(std::string(map_scripts::world_rui_size_key), coordinates({spec.rui.width, spec.rui.height}));
        x.set_property(std::string(map_scripts::world_rui_face_key), "1");
        x.set_property(std::string(map_scripts::world_rui_on_radius_key), coordinates({spec.reach}));
        const auto arg = [&](const std::string &key, const std::string &value) {
            if (!key.empty())
                x.set_property(std::string(map_scripts::world_rui_arg_prefix) + key, value);
        };
        // Property text is 1 line without quotes; the panel wraps by itself.
        const auto line = [](std::string t) {
            for (std::size_t at = 0; (at = t.find('\n', at)) != std::string::npos;)
                t.replace(at, 1, " ");
            std::replace(t.begin(), t.end(), '"', '\'');
            return t;
        };
        for (const auto &[key, value] : spec.rui.args)
            arg(key, value);
        arg(spec.title_arg, "string:" + line(p.title));
        arg(spec.note_arg, "string:" + line(p.note));
        arg(spec.origin_arg, "float3:" + coordinates({at.x, at.y, at.z}));
        ids.push_back(x.id);
        doc.entities.push_back(std::move(x));
    }
    if (std::string error; !e.apply_document(std::move(doc), error))
        return set_item(s, "in-game labels", false, error);
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        s.known.insert(ids[i]);
        s.report.objects.push_back({ids[i], panels[i].section, "sign: " + panels[i].title});
        if (const auto *c = cell_of(s, panels[i].item))
            s.report.signs.push_back({ids[i], panels[i].item, c->minimum, c->maximum, spec.rui.width, spec.reach,
                                      std::any_of(s.exhibits.begin(), s.exhibits.end(), [&](const ReferenceExhibit &x) {
                                          return x.name == panels[i].item && x.text_only;
                                      })});
        label(s, "Label of \"" + panels[i].title + "\"\nShown in game to a player who stands near it.", spots[i], {},
              ids[i]);
    }
    set_item(s, "in-game labels", true, std::to_string(ids.size()) + " labels, " + spec.rui.asset);
}
bool write_labels(Session &s, Editor &e)
{
    std::string error;
    const auto spec = std::find_if(s.profile.items.begin(), s.profile.items.end(),
                                   [](const ItemSpec &i) { return i.make == "annotations"; });
    // set_annotations returns false with no error when the labels are already the document's: not a failure.
    const bool ok = e.set_annotations(s.labels, error) || error.empty();
    s.last_note = next_annotation_id(e.document().annotations) - 1;
    if (spec != s.profile.items.end())
        set_item(s, spec->name, ok,
                 ok ? std::to_string(s.labels.size()) + " editor labels (editor-only, never compiled)" : error);
    return ok;
}
// The one path every placed thing goes through: each object the document gained since the last call belongs to `item`
// of `section` and carries a developer note; repeated static props share the 1 of their item. Notes the placement wrote itself are kept as they are.
void adopt(Session &s, Editor &e, const std::string &section, const std::string &item, const std::string &note)
{
    const Document &d = e.document();
    // A row of its own (a decal, a sign) has no cell to label. Signs, floors and walls speak for their section already.
    const bool own_label = !cell_of(s, item) && !item.starts_with("sign: ") && !item.starts_with("floor: ") &&
                           !item.starts_with("divider: ") && !item.starts_with("enclosure: ");
    std::map<ObjectId, std::string> noted;
    for (const auto &a : d.annotations)
        if (a.id > s.last_note)
        {
            noted.emplace(a.target, a.text);
            s.labels.push_back(a);
            s.labels.back().id = s.labels.size();
        }
    s.last_note = std::max(s.last_note, next_annotation_id(d.annotations) - 1);
    bool first = true;
    const auto take = [&](ObjectId id, const std::string &what, const auto &object) {
        if (!id || !s.known.insert(id).second)
            return;
        s.report.objects.push_back({id, section, item});
        if (own_label && first)
            panel(s, section, item, note, id);
        if (const auto own = noted.find(id); own != noted.end())
        {
            const auto end = own->second.find('\n');
            if (const auto title = own->second.substr(0, end); title != item && end != std::string::npos &&
                                                               !std::string_view(own->second).substr(end + 1).starts_with("Part of "))
                panel(s, section, title, own->second.substr(end + 1), id);
            first = false;
            return;
        }
        // Scenery repeats 1 thing many times (scattered props, plants): the first copy speaks for the rest.
        if (!first && what == "prop_static")
            return;
        Vec3 at{};
        object_anchor(object, at);
        label(s, first ? item + "\n" + note : what + "\nPart of \"" + item + "\"", at + Vec3{0, 0, s.profile.label_lift},
              {}, id);
        first = false;
    };
    for (const auto &entity : d.entities)
    {
        const auto cls = entity.property("classname");
        if (cls != "worldspawn")
            take(entity.id, cls, entity);
        for (const auto &b : entity.brushes)
            take(b.id, "Brush", b);
    }
    for (const auto &t : d.terrains)
        take(t.id, "Terrain mesh", t);
}
// Books what placing `name` created, with the note its spec gives and what the run used. An item that could not be
// placed says why at its place. Items still pending are left for a later pass.
void settle(Session &s, Editor &e, const std::string &name)
{
    const auto *item = item_of(s, name);
    if (!item || s.pending.count(name))
        return;
    std::string section, note;
    for (const auto &i : s.profile.items)
        if (i.name == name)
            section = i.section, note = i.note;
    for (const auto &x : s.exhibits)
        if (x.name == name)
            section = x.section, note = x.note;
    for (const auto &f : s.profile.surfaces)
        if (surface_item(f.name) == name)
            section = s.profile.surface_section, note = s.profile.surface_note;
    // What the run picked is for the author only.
    const auto told = item->ok ? note : note + (note.empty() ? "" : "\n") + "Not placed: " + item->reason;
    if (!item->reason.empty())
        note += (note.empty() ? "" : "\n") + ((item->ok ? "Used here: " : "Not placed: ") + item->reason);
    if (const auto *c = cell_of(s, name); c && !item->ok)
        label(s, name + "\n" + note, c->center() + Vec3{0, 0, s.profile.label_lift}, {});
    adopt(s, e, section, name, note);
    if (const auto *c = cell_of(s, name); c && s.labelled.insert(name).second)
    {
        const auto waiting = s.panels.size();
        panel(s, section, name, told, 0);
        if (s.panels.size() > waiting)
            s.panels.back().item = name;
    }
}
// The sign of a section: a world text panel players read in game, facing the walkway on its near (low y) side.
void place_sign(Session &s, Editor &e, const Section &section)
{
    const auto &sign = s.profile.sign;
    const std::string name = "sign: " + section.spec->title;
    const Vec3 at{(section.minimum.x + section.maximum.x) / 2,
                  section.minimum.y + s.profile.sign_depth / 2, sign.lift};
    auto rui = sign.rui;
    const auto arg = [&](const std::string &key, std::string value) {
        if (!key.empty())
            rui.args.push_back({key, std::move(value)});
    };
    arg(sign.title_arg, "string:" + section.spec->title);
    arg(sign.note_arg, "string:" + section.spec->note);
    arg(sign.origin_arg, "float3:" + std::to_string(at.x) + " " + std::to_string(at.y) + " " + std::to_string(at.z));
    const auto id = e.document().next_id;
    std::string error;
    bool ok = place_world_rui(e, at, rui, error);
    if (ok) // a panel's right is the right of someone looking along its yaw
        ok = e.set_entity_property(id, "angles", "0 90 0");
    set_item(s, name, ok, ok ? rui.asset : error);
    adopt(s, e, section.spec->id, name, section.spec->note);
}
ObjectId find_brush_face_up(const Editor &e, ObjectId brush, std::size_t &face)
{
    for (const auto &ent : e.document().entities)
        for (const auto &b : ent.brushes)
            if (b.id == brush)
            {
                std::vector<FacePolygon> polys;
                std::string error;
                if (!polygons(b, polys, error))
                    return 0;
                double best = -1e300;
                for (const auto &p : polys)
                {
                    if (p.vertices.empty())
                        continue;
                    double z = 1e300;
                    for (auto v : p.vertices)
                        z = std::min(z, v.z);
                    if (z > best)
                        best = z, face = p.face_index;
                }
                return best > -1e300 ? brush : 0;
            }
    return 0;
}
TerrainMesh terrain_in(const Session &s, const Cell &c, std::string material)
{
    const auto cols = std::uint32_t(std::max(1.0, std::floor((c.maximum.x - c.minimum.x) / s.profile.terrain_spacing)));
    const auto rows = std::uint32_t(std::max(1.0, std::floor((c.maximum.y - c.minimum.y) / s.profile.terrain_spacing)));
    auto mesh = make_flat_terrain_grid(cols, rows, s.profile.terrain_spacing, std::move(material));
    mesh.uv_projection.emplace();
    double mx = 1e300, my = 1e300;
    for (const auto &v : mesh.vertices)
        mx = std::min(mx, v.position.x), my = std::min(my, v.position.y);
    for (auto &v : mesh.vertices)
    {
        v.position.x += c.minimum.x - mx;
        v.position.y += c.minimum.y - my;
        v.position.z = s.profile.surface_thickness; // above the floor, never coplanar with it
    }
    return mesh;
}

// ---------------------------------------------------------------- data-free items (start_map pass)
void place_sync(Session &s, Editor &e, const ItemSpec &i)
{
    std::string error;
    const Cell *c = cell_of(s, i.name);
    if (!c)
        return set_item(s, i.name, false, "item has no ground in the layout");
    if (i.make == "point")
    {
        const auto cls = class_for(i);
        if (cls.empty())
            return set_item(s, i.name, false, "entity schema profile names no class for kind " + i.kind);
        const auto at = c->center() + Vec3{0, 0, i.lift};
        const auto id = e.add_point_entity(cls, at);
        if (!id)
            return set_item(s, i.name, false, "editor rejected " + cls);
        place_keys(e, id, cls, &i);
        return set_item(s, i.name, true, cls);
    }
    if (i.make == "trigger")
    {
        const auto size = c->maximum - c->minimum;
        const auto place = [&](const std::string &id, const auto &keys, const auto &outputs) {
            TriggerDraft d;
            ObjectId placed{};
            if (!make_trigger_template(id, d, error))
                return false;
            for (const auto &[key, value] : keys)
                d.properties[key] = value;
            d.outputs.assign(outputs.begin(), outputs.end());
            d.minimum = c->minimum;
            d.maximum = {c->minimum.x + size.x * i.share, c->maximum.y, std::max(s.profile.volume_height, i.height)};
            rb_triggers::fit_shape(d.classname, d.minimum, d.maximum);
            return place_trigger_draft(e, d, placed, error);
        };
        if (!place(i.trigger, i.keys, std::vector<std::pair<std::string, std::string>>{}))
            return set_item(s, i.name, false, error);
        for (const auto &w : i.partners)
        {
            if (!w.trigger.empty())
            {
                if (!place(w.trigger, w.keys, w.outputs))
                    return set_item(s, i.name, false, error);
                continue;
            }
            const auto id = e.add_point_entity(w.cls, c->minimum + Vec3{size.x * w.x, size.y * w.y, w.lift});
            if (!id)
                return set_item(s, i.name, false, "editor rejected " + w.cls);
            place_keys(e, id, w.cls);
            for (const auto &[key, value] : w.keys)
                e.set_entity_property(id, key, value);
        }
        return set_item(s, i.name, true, i.trigger);
    }
    if (i.make == "zipline")
    {
        ZiplineDraft d = i.zipline;
        const auto mid = c->center();
        d.start = {d.vertical ? mid.x : c->minimum.x, mid.y, i.lift};
        d.end = {d.vertical ? mid.x : c->maximum.x, mid.y, i.end_lift};
        ObjectId a{}, b{};
        return place_zipline(e, d, a, b, error) ? set_item(s, i.name, true, "zipline pair")
                                                : set_item(s, i.name, false, error);
    }
    if (i.make == "gameplay")
    {
        for (const auto &p : zipline_gameplay_presets())
            if (i.preset == p.label)
            {
                ZiplineGameplayState st;
                st.kind = p.kind;
                st.origin = c->center();
                st.end = c->center() + Vec3{(c->maximum.x - c->minimum.x) / 2, 0, 0};
                if (p.model)
                    std::snprintf(st.model.data(), st.model.size(), "%s", p.model);
                return place_zipline_gameplay(e, st, error) ? set_item(s, i.name, true, p.classname ? p.classname : p.label)
                                                            : set_item(s, i.name, false, error);
            }
        return set_item(s, i.name, false, "gameplay-presets.json has no preset labelled " + i.preset);
    }
    if (i.make == "tower")
    {
        const auto t = tower_extent();
        const Vec3 anchor{c->minimum.x - t.min_x, c->minimum.y - t.min_y, 0};
        std::string message;
        return spawn_presets::place_tower(e, anchor, message) ? set_item(s, i.name, true, "jump tower")
                                                              : set_item(s, i.name, false, message);
    }
    if (i.make == "marker")
    {
        std::string why;
        const bool made = spawn_presets::place_scripted(e, i.label, c->center(), why);
        return set_item(s, i.name, made, made ? i.label : why);
    }
}

// ---------------------------------------------------------------- catalog items (applied by reference_map_poll)
bool place_water(Session &s, Editor &e, const Cell &c, const std::string &material, std::string &error)
{
    return reference_water_basin(e, {c.minimum, c.maximum}, s.profile.fluid_depth, material, s.pad_material, error);
}
std::string found_at(const FoundMaterial &m)
{
    return m.material + " (surfaceProp " + m.surface_prop + ", " +
           (m.loaded ? "loaded" : "installed, not loaded: " + path_text(m.package.filename())) + ")";
}
void place_surface(Session &s, Editor &e, const SurfaceSpec &spec, const ScanResult &r)
{
    const auto name = surface_item(spec.name);
    const Cell *c = cell_of(s, name);
    auto f = r.surfaces.find(spec.name);
    if (f == r.surfaces.end())
    {
        const auto no = r.rejected.find(spec.name);
        return set_item(s, name, false,
                        "no opaque world material of the game has this surface type or a related one" +
                            (no == r.rejected.end() || !no->second
                                 ? std::string{}
                                 : " (" + std::to_string(no->second) + " with this type are cut out or blended)") +
                            "; " + r.catalog_note);
    }
    const auto &m = f->second;
    s.report.surfaces.push_back({spec.name, m.material, m.surface_prop, m.package, m.opaque, m.fluid, m.own, spec.map});
    std::string error;
    if (m.fluid)
    {
        const bool ok = place_water(s, e, *c, m.material, error);
        return set_item(s, name, ok, ok ? "fluid volume " + found_at(m) : error);
    }
    const auto id = e.add_box(c->minimum, {c->maximum.x, c->maximum.y, s.profile.surface_thickness}, m.material);
    set_item(s, name, id != 0,
             !id     ? "editor rejected the surface brush"
             : m.own ? "flat surface " + found_at(m)
                     : "no opaque world material carries this type, so the closest related type stands in: " + found_at(m));
}
const FoundMaterial *surface_material(const ScanResult &r, const std::string &kind)
{
    auto f = r.surfaces.find(kind);
    return f == r.surfaces.end() ? nullptr : &f->second;
}
// ---------------------------------------------------------------- walls between and around sections
struct Opening
{
    double from, to, top; // along the wall; top: z the opening reaches
};
// One straight wall as boxes, left open at `openings` (in order along the wall) with a lintel above the lower ones.
bool add_wall(Editor &e, Vec3 lo, Vec3 hi, bool along_x, const std::vector<Opening> &openings,
              const std::string &material)
{
    bool ok = true;
    const auto piece = [&](double from, double to, double bottom) {
        if (!(from < to && bottom < hi.z))
            return;
        Vec3 a = lo, b = hi;
        (along_x ? a.x : a.y) = from, (along_x ? b.x : b.y) = to, a.z = bottom;
        ok &= e.add_box(a, b, material) != 0;
    };
    double at = along_x ? lo.x : lo.y;
    for (const auto &o : openings)
    {
        piece(at, o.from, lo.z);
        piece(o.from, o.to, o.top);
        at = o.to;
    }
    piece(at, along_x ? hi.x : hi.y, lo.z);
    return ok;
}
// The 4 walls right outside the ground of a section, from the ground between the sections up to `top`.
// `openings(side, from, to)`: side 0 is the near (low y, sign) side, then far, low x, high x.
template <class F>
bool surround(Editor &e, const Profile &p, const Section &section, double thickness, double top,
              const std::string &material, const F &openings)
{
    const Vec3 a = section.minimum, b = section.maximum;
    const double w = thickness, z = -p.floor_thickness;
    bool ok = add_wall(e, {a.x - w, a.y - w, z}, {b.x + w, a.y, top}, true, openings(0, a.x, b.x), material);
    ok &= add_wall(e, {a.x - w, b.y, z}, {b.x + w, b.y + w, top}, true, openings(1, a.x, b.x), material);
    ok &= add_wall(e, {a.x - w, a.y, z}, {a.x, b.y, top}, false, openings(2, a.y, b.y), material);
    ok &= add_wall(e, {b.x, a.y, z}, {b.x + w, b.y, top}, false, openings(3, a.y, b.y), material);
    return ok;
}
bool place_divider(Editor &e, const Profile &p, const Section &section, const std::string &material)
{
    const auto &d = p.divider;
    return surround(e, p, section, d.thickness, d.height, material, [&](int, double from, double to) {
        std::vector<Opening> out;
        const double run = to - from;
        const auto count = std::max(1., std::floor(run / std::max(d.spacing, d.opening)));
        for (double n = 0; n < count; ++n)
        {
            const double middle = from + run * (n + .5) / count, half = std::min(d.opening, run) / 2;
            out.push_back({middle - half, middle + half, d.height});
        }
        return out;
    });
}
bool place_enclosure(Editor &e, const Profile &p, const Section &section, const std::vector<Cell> &cells,
                     const std::string &wall, const std::string &roof)
{
    const auto &spec = *section.spec->enclosure;
    const Vec3 lo = section.minimum, hi = section.maximum, size = hi - lo;
    double top = p.sign.lift + p.sign.rui.height / 2;
    for (const auto &c : cells)
        if (c.minimum.x >= lo.x && c.maximum.x <= hi.x && c.minimum.y >= lo.y && c.maximum.y <= hi.y)
            top = std::max(top, c.maximum.z);
    top += spec.clearance;
    bool ok = surround(e, p, section, spec.thickness, top, wall, [&](int side, double from, double to) {
        std::vector<Opening> out;
        const double middle = (from + to) / 2, half = std::min(spec.entrance_width, to - from) / 2;
        if (side == 0)
            out.push_back({middle - half, middle + half, std::min(spec.entrance_height, top)});
        return out;
    });
    // Roof: strips between the y edges of the gaps, each left open where a gap crosses it.
    std::set<double> edges{0, 1};
    for (const auto &g : spec.gaps)
        edges.insert(g.y0), edges.insert(g.y1);
    for (auto y = edges.begin(); std::next(y) != edges.end(); ++y)
    {
        const double y0 = *y, y1 = *std::next(y);
        std::vector<std::pair<double, double>> open;
        for (const auto &g : spec.gaps)
            if (g.y0 < y1 && g.y1 > y0)
                open.push_back({g.x0, g.x1});
        std::sort(open.begin(), open.end());
        // The roof lies on the walls too, so its outer strips reach over them.
        const Vec3 a{lo.x - spec.thickness, y0 > 0 ? lo.y + size.y * y0 : lo.y - spec.thickness, top};
        const Vec3 b{hi.x + spec.thickness, y1 < 1 ? lo.y + size.y * y1 : hi.y + spec.thickness, top + spec.thickness};
        std::vector<Opening> openings;
        for (const auto &[from, to] : open)
        {
            const double x0 = lo.x + size.x * from, x1 = lo.x + size.x * to;
            if (!openings.empty() && x0 <= openings.back().to)
                openings.back().to = std::max(openings.back().to, x1);
            else
                openings.push_back({x0, x1, b.z});
        }
        ok &= add_wall(e, a, b, true, openings, roof);
    }
    for (const auto &l : spec.lights)
    {
        const std::string cls(rb_class_of_kind_s3("point_light"));
        const auto id = cls.empty() ? ObjectId{} : e.add_point_entity(cls, lo + Vec3{size.x * l.x, size.y * l.y, l.lift});
        ok &= id != 0;
        if (!id)
            continue;
        place_keys(e, id, cls);
        for (const auto &[k, v] : l.keys)
            e.set_entity_property(id, k, v);
    }
    return ok;
}
// The decal showcase: one decal of every surface type the game makes decals for, in a grid on its own ground (decals
// project onto terrain). Each decal is booked by itself, so each has its own note.
void place_decals(Session &s, Editor &e, const ItemSpec &i, const ScanResult &r)
{
    const Cell *c = cell_of(s, i.name);
    const auto *ground = surface_material(r, i.surface);
    if (r.decals.empty())
        return set_item(s, i.name, false,
                        "no world material of the game has a depth-biased blended render state (decal); " + r.catalog_note);
    if (!ground || ground->fluid)
        return set_item(s, i.name, false, "surface " + i.surface + " did not resolve to a solid material");
    std::string error;
    if (!e.add_terrain(terrain_in(s, *c, ground->material), error))
        return set_item(s, i.name, false, error);
    set_item(s, i.name, true, "ground of " + std::to_string(r.decals.size()) + " decals, " + ground->material);
    settle(s, e, i.name);
    const auto columns = std::size_t(std::ceil(std::sqrt(double(r.decals.size()))));
    const auto rows = (r.decals.size() + columns - 1) / columns;
    const double w = (c->maximum.x - c->minimum.x) / double(columns), d = (c->maximum.y - c->minimum.y) / double(rows);
    std::size_t placed = 0;
    std::string why;
    for (std::size_t n = 0; n < r.decals.size(); ++n)
    {
        const auto &m = r.decals[n];
        DecalOptions o;
        o.material = m.material;
        o.width = o.height = std::min(w, d) * s.profile.decal_fill;
        const Vec3 hit{c->minimum.x + w * (double(n % columns) + .5), c->minimum.y + d * (double(n / columns) + .5),
                       s.profile.surface_thickness};
        ObjectId id{};
        const std::string kind = m.surface_prop.empty() ? "no surface type" : m.surface_prop;
        if (commit_decal(e, hit, {0, 0, 1}, o, id, error))
            ++placed;
        else
            why += "; " + m.material + ": " + error;
        adopt(s, e, i.section, "decal: " + kind, i.note + "\nUsed here: " + found_at(m) +
                  (m.fluid ? "\nThis is a water material: it shows only where there is depth under it, so it stays "
                             "invisible flat on this ground."
                           : ""));
    }
    if (placed != r.decals.size())
        set_item(s, i.name, false,
                 std::to_string(placed) + " of " + std::to_string(r.decals.size()) + " decals placed" + why);
}
void place_scanned(Session &s, Editor &e, const ItemSpec &i, const ScanResult &r)
{
    std::string error;
    const Cell *c = cell_of(s, i.name);
    if (i.make == "fluid")
    {
        const auto *m = surface_material(r, i.surface);
        if (!m || !m->fluid)
            return set_item(s, i.name, false,
                            "no water world material resolved for surface " + i.surface + "; " + r.catalog_note);
        const bool ok = place_water(s, e, *c, m->material, error);
        return set_item(s, i.name, ok, ok ? "water volume " + found_at(*m) : error);
    }
    if (i.make == "decals")
        return place_decals(s, e, i, r);
    if (i.make == "prop")
    {
        const auto cls = class_for(i);
        // Known when the entity schema lists it or the class-kind profile names it for the item's kind (static
        // props are compiled into the static prop lump, not the entity schema).
        if (cls.empty() || (!rb_find_entity_s3(cls) && !(!i.kind.empty() && rb_class_is_s3(i.kind, cls))))
            return set_item(s, i.name, false,
                            "neither the entity schema nor the class kinds know class " + (cls.empty() ? i.kind : cls));
        auto m = r.models.find(i.capability);
        if (m == r.models.end())
            return set_item(s, i.name, false,
                            "no installed model with capability " + i.capability + " fits a " +
                                std::to_string(int(s.profile.cell)) + " unit cell; " + r.catalog_note);
        const auto id = e.add_point_entity(cls, c->center());
        if (!id)
            return set_item(s, i.name, false, "editor rejected " + cls);
        place_keys(e, id, cls, &i);
        e.set_entity_property(id, i.model_key, m->second.name);
        return set_item(s, i.name, true,
                        cls + " " + m->second.name + (m->second.loaded ? "" : " (installed, not loaded)"));
    }
    if (i.make == "audio")
    {
        const AudioRole role = i.role == "volume"       ? AudioRole::Volume
                               : i.role == "soundscape" ? AudioRole::Soundscape
                               : i.role == "emitter"    ? AudioRole::Emitter
                                                        : AudioRole::None;
        const auto *spec = audio_role_class(role);
        if (!spec)
            return set_item(s, i.name, false, "audio-entities.json has no class for role " + i.role);
        const auto class_event = r.audio_events.find(std::string(spec->classname));
        const auto &found_event = class_event == r.audio_events.end() ? r.audio_event : class_event->second;
        const auto &audio_event = r.audio_authored.contains(i.event) ? i.event : found_event;
        if (audio_event.empty() && !spec->event_keys.empty())
            return set_item(s, i.name, false, r.audio_why);
        // Soundscape classes name a native soundscape in their required text keys (a Target key names an entity).
        std::vector<std::string_view> soundscape_keys;
        if (role == AudioRole::Soundscape)
            for (auto key : spec->require_any)
                for (const auto &f : spec->fields)
                    if (f.key == key && f.kind == AudioFieldKind::Text)
                        soundscape_keys.push_back(key);
        if (!soundscape_keys.empty() && r.soundscape.empty())
            return set_item(s, i.name, false, r.soundscape_why);
        auto d = default_audio_entity(spec->classname, c->center());
        auto put = [&](std::string_view key, const std::string &value) {
            auto it = std::find_if(d.properties.begin(), d.properties.end(),
                                   [&](const auto &kv) { return kv.first == key; });
            if (it != d.properties.end())
                it->second = value;
            else
                d.properties.emplace_back(std::string(key), value);
        };
        for (auto key : soundscape_keys)
            put(key, r.soundscape);
        if (spec->volume)
            d.minimum = c->minimum, d.maximum = {c->maximum.x, c->maximum.y, s.profile.volume_height};
        for (auto key : spec->event_keys)
            put(key, audio_event);
        ObjectId id{};
        return place_audio_entity(e, d, id, error)
                   ? set_item(s, i.name, true,
                              std::string(spec->classname) + " " +
                                  (soundscape_keys.empty() ? audio_event : r.soundscape))
                   : set_item(s, i.name, false, error);
    }
    if (i.make == "terrain_sculpt" || i.make == "terrain_blend")
    {
        const bool blend = i.make == "terrain_blend";
        std::vector<std::string> mats;
        for (const auto &kind : blend ? i.layers : std::vector<std::string>{i.surface})
            if (const auto *m = surface_material(r, kind); m && !m->fluid &&
                                                         std::find(mats.begin(), mats.end(), m->material) == mats.end())
                mats.push_back(m->material);
        if (mats.empty() || (blend && mats.size() < 2))
            return set_item(s, i.name, false, "needs resolved distinct surface materials for: " +
                                                  (blend ? std::to_string(i.layers.size()) + " listed layers"
                                                         : i.surface));
        const auto id = e.add_terrain(terrain_in(s, *c, mats.front()), error);
        if (!id)
            return set_item(s, i.name, false, error);
        const Vec3 mid = c->center();
        const double z = s.profile.surface_thickness, quarter = (c->maximum.x - c->minimum.x) / 4;
        if (!blend)
        {
            // One second of brushing as the editor applies it: successive dabs of the brush's own dab time.
            TerrainBrushOptions o;
            o.center = {mid.x, mid.y, z};
            o.radius = quarter;
            o.strength = s.profile.sculpt_height;
            const double dab = o.seconds;
            for (double left = 1; left > 0; left -= dab)
            {
                o.seconds = std::min(dab, left);
                if (!e.terrain_brush(id, o, error))
                    return set_item(s, i.name, false, error);
            }
            return set_item(s, i.name, true, "raised mound on " + mats.front());
        }
        // Layer 0 is the terrain's base material; layers 1.. are painted over it.
        if (!e.set_terrain_material_layers(id, mats, error) && !error.empty())
            return set_item(s, i.name, false, error);
        const double angle_step = 6.283185307179586 / double(mats.size() - 1);
        // The blend shader draws 2 layers per triangle, so neighbouring strokes must not reach the same triangle.
        const double reach = mats.size() > 2 ? quarter * std::sin(angle_step / 2) - s.profile.terrain_spacing : quarter;
        for (unsigned layer = 1; layer < mats.size(); ++layer)
        {
            TerrainMaterialPaintOptions o;
            o.layer = layer;
            o.center = {mid.x + quarter * std::cos(angle_step * layer), mid.y + quarter * std::sin(angle_step * layer), z};
            o.radius = reach;
            o.strength = s.profile.paint_strength;
            o.seconds = 1;
            if (!e.terrain_material_brush(id, o, error))
                return set_item(s, i.name, false, error);
        }
        return set_item(s, i.name, true, std::to_string(mats.size()) + " materials blended");
    }
    if (i.make == "displacement")
    {
        const auto *m = surface_material(r, i.surface);
        if (!m || m->fluid)
            return set_item(s, i.name, false, "surface " + i.surface + " did not resolve to a solid material");
        const auto brush = e.add_box(c->minimum, {c->maximum.x, c->maximum.y, s.profile.surface_thickness}, m->material);
        std::size_t face{};
        if (!brush || !find_brush_face_up(e, brush, face))
            return set_item(s, i.name, false, "displacement base brush could not be placed");
        FaceSurfaceOptions o;
        o.noise_amplitude = s.profile.displacement_amplitude;
        ObjectId created{};
        return apply_face_surface(e, {brush, face}, o, created, error)
                   ? set_item(s, i.name, true, "displaced top face, " + m->material)
                   : set_item(s, i.name, false, error);
    }
    if (i.make == "sky")
    {
        if (!r.sky_ok)
            return set_item(s, i.name, false, "sky of " + i.sky_map + ": " + r.sky_why);
        const auto mid = c->center();
        std::string note;
        const bool ok = apply_map_sky(e, r.sky, error, {mid.x, mid.y, s.top + s.profile.sky_camera_lift},
                                      {mid.x, mid.y, s.top + s.profile.sun_lift}, note);
        return set_item(s, i.name, ok, ok ? i.sky_map + (note.empty() ? "" : " (" + note + ")") : error);
    }
}
bool place_npc(Session &s, Editor &e, const ItemSpec &i)
{
    const auto data = npc_game_data();
    if (!data || !installed_asset_index())
        return false; // loading
    std::string why = data->error.empty() ? "no AI settings of the installed game name a registered " + i.kind +
                                                " class whose model the game loads on every map"
                                          : data->error;
    for (const auto &st : data->settings)
    {
        if (!rb_class_is_s3(i.kind, st.classname) || !rb_find_entity_s3(st.classname) || st.model.empty() ||
            !npc_asset_loaded(st.model))
            continue;
        const auto id = e.add_point_entity(st.classname, cell_of(s, i.name)->center());
        if (!id)
            continue;
        place_keys(e, id, st.classname);
        e.set_entity_property(id, i.settings_key, st.name);
        set_item(s, i.name, true, st.classname + " " + st.name + " (" + st.model + ")");
        return true;
    }
    set_item(s, i.name, false, why);
    return false;
}
void finish_write(Session &s, Editor &e, bool was_clean, bool was_ours)
{
    write_labels(s, e);
    if (was_clean && was_ours)
        e.settle_authored_baseline(); // nothing of the user's to undo or save yet
    s.written_revision = e.revision();
}
} // namespace

std::filesystem::path reference_map_profile_path() { return data_profile::find(profile_relative); }
bool reference_content(const Document &document, const ReferenceMapReport &report, std::string_view item,
                       ReferenceContent &content)
{
    for (const auto &shown : report.shown)
        if (shown.item == item)
        {
            content = {shown.low, shown.high};
            return true;
        }
    std::vector<ObjectId> ids;
    for (const auto &o : report.objects)
        if (o.item == item)
            ids.push_back(o.id);
    content = {};
    if (ids.empty() || !selection_extent(document, ids, content.low, content.high))
        return false;
    const std::set<ObjectId> own(ids.begin(), ids.end());
    const auto read = [](const Entity &e, const char *key, Vec3 &v) {
        std::istringstream in(e.property(key));
        in.imbue(std::locale::classic());
        return bool(in >> v.x >> v.y >> v.z);
    };
    for (const auto &e : document.entities)
        if (own.contains(e.id) && e.brushes.empty())
        {
            if (Vec3 low, high; read(e, "mins", low) && read(e, "maxs", high)) // a volume without brushes
            {
                const auto at = e.origin();
                low = at + low, high = at + high;
                content.low = {std::min(content.low.x, low.x), std::min(content.low.y, low.y),
                               std::min(content.low.z, low.z)};
                content.high = {std::max(content.high.x, high.x), std::max(content.high.y, high.y),
                                std::max(content.high.z, high.z)};
            }
            else if (const auto model = rsr::lower(e.property("model")); !model.empty())
            {
                content.measured &= report.models.contains(model);
                const auto size = extent_of(e, report.models).box;
                content.low = {std::min(content.low.x, size.low.x), std::min(content.low.y, size.low.y),
                               std::min(content.low.z, size.low.z)};
                content.high = {std::max(content.high.x, size.high.x), std::max(content.high.y, size.high.y),
                                std::max(content.high.z, size.high.z)};
            }
        }
    return true;
}
std::vector<std::string> reference_floating_models(const Document &document, const ReferenceMapReport &report)
{
    std::vector<std::string> out;
    for (const auto &[id, floor] : reference_rui_models())
        for (const auto &e : document.entities)
            if (e.id == id && report.models.contains(rsr::lower(e.property("model"))))
                if (const double gap = extent_of(e, report.models).box.low.z - floor; gap > 1. / 32) // a BSP coordinate step
                    out.push_back(e.property("model") + " floats " + std::to_string(gap) + " units above its floor");
    return out;
}
std::vector<std::string> reference_sign_faults(const Document &document, const ReferenceMapReport &report)
{
    std::map<ObjectId, Extent> room;
    const auto scene = sign_scene(document, report.models, room);
    std::map<ObjectId, const ReferenceMapReport::Object *> names;
    for (const auto &o : report.objects)
        names[o.id] = &o;
    std::vector<std::string> out;
    std::vector<std::pair<std::string, SignBox>> before;
    for (const auto &e : document.entities)
    {
        if (!is_label(e))
            continue;
        double width = 0, height = 0;
        std::istringstream in(e.property(std::string(map_scripts::world_rui_size_key)));
        in.imbue(std::locale::classic());
        const auto booked = names.find(e.id);
        const auto name = booked == names.end() ? std::to_string(e.id) : booked->second->item;
        if (!(in >> width >> height))
        {
            out.push_back(name + " has no size");
            continue;
        }
        const auto at = e.origin();
        // What is below the ground is not seen, so the visible part starts at the ground it stands on.
        const double ground = sign_ground(scene, {width}, at.x, at.y);
        const SignPanel panel{width, std::max(ground - at.z, -height / 2), height / 2};
        const auto where = " at " + std::to_string(int(at.x)) + " " + std::to_string(int(at.y));
        if (sign_buried(scene, {width}, at))
            out.push_back(name + where + " is under the ground");
        if (const auto hits = sign_overlaps(scene, panel, at); !hits.empty())
        {
            const auto &[low, high] = scene.solid[hits.front()];
            char text[160];
            std::snprintf(text, sizeof text, ", the first from %.6g %.6g %.6g to %.6g %.6g %.6g (label %.6g wide, %.6g to %.6g)",
                          low.x, low.y, low.z, high.x, high.y, high.z, width, at.z + panel.bottom, at.z + panel.top);
            out.push_back(name + where + " cuts into " + std::to_string(hits.size()) + " things" + text);
        }
        SignScene others;
        for (const auto &[_, box] : before)
            others.solid.push_back(box);
        if (const auto hits = sign_overlaps(others, panel, at); !hits.empty())
            out.push_back(name + where + " covers " + before[hits.front()].first);
        const Vec3 half{width / 2, width / 2, 0};
        before.push_back({name, {at - half + Vec3{0, 0, panel.bottom}, at + half + Vec3{0, 0, panel.top}}});
    }
    return out;
}
const ReferenceMapReport &last_reference_map_report() { return session().report; }
bool reference_map_pending() { return session().active && !session().pending.empty(); }

bool reference_map_progress(const Editor &editor, std::size_t &done, std::size_t &total)
{
    const auto &s = session();
    if (!s.active || s.editor != &editor || s.pending.empty() || editor.load_generation() != s.generation)
        return false;
    total = s.report.items.size();
    done = total - std::min(total, s.pending.size());
    return true;
}
std::vector<std::string> reference_map_problems(const Editor &editor)
{
    std::vector<std::string> out;
    const auto &s = session();
    if (s.active && s.editor == &editor && editor.load_generation() == s.generation)
        for (const auto &i : s.report.items)
            if (!i.ok && !s.pending.count(i.name))
                out.push_back(i.name + ": " + i.reason);
    return out;
}

bool author_reference_map(Editor &editor, ReferenceMapReport &report, std::string &error)
{
    auto &s = session();
    error.clear();
    if (s.worker.joinable())
    {
        s.worker.request_stop();
        s.worker.detach(); // its shared state outlives it; results of a superseded run are dropped
    }
    s.editor = &editor;
    s.active = false;
    s.report = {};
    s.labels.clear();
    s.pending.clear();
    s.scan_started = s.scan_applied = false;
    s.result = std::make_shared<ScanResult>();
    s.mutex = std::make_shared<std::mutex>();
    s.done = std::make_shared<std::atomic_bool>(false);
    s.known.clear();
    s.panels.clear();
    s.measuring = {};
    s.sizes.reset();
    s.measured.reset();
    s.labelled.clear();
    s.pad_material.clear();
    s.floors.clear();
    s.last_note = 0;
    try
    {
        s.profile = load_profile();
        s.exhibits = reference_exhibits([] { return session().pad_material; });
        for (const auto &x : s.exhibits)
            if (std::none_of(s.profile.sections.begin(), s.profile.sections.end(),
                             [&](const SectionSpec &v) { return v.id == x.section; }))
                throw std::runtime_error("exhibit " + x.name + " names no known section (\"" + x.section + "\")");
        lay_out(s.profile, s.exhibits, s.cells, s.sections, s.top);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        s.report.items.push_back({"reference map profile", false, error});
        report = s.report;
        return false;
    }
    s.report.profile = reference_map_profile_path();
    if (s.profile.show_volumes)
        editor.set_entity_property(editor.document().entities.front().id, std::string(map_scripts::show_volumes_key), "1");
    if (s.profile.log_triggers)
        editor.set_entity_property(editor.document().entities.front().id, std::string(map_scripts::log_triggers_key), "1");
    for (const auto &section : s.sections)
    {
        s.report.sections.push_back({section.spec->id, section.spec->title, section.minimum, section.maximum});
        const Vec3 half = (section.maximum - section.minimum) * .5;
        label(s, section.spec->title + "\n" + section.spec->note,
              section.minimum + half + Vec3{0, 0, s.profile.label_lift}, {half.x, half.y, 0});
        place_sign(s, editor, section);
    }
    for (const auto &i : s.profile.items)
        if (i.make == "floor") // an unassigned placeholder face has no game material and compiles as nodraw
            set_pending(s, i.name, "floor material " + i.surface + " is being resolved");
    static const std::set<std::string, std::less<>> data_free = {"point", "trigger", "zipline", "gameplay",
                                                                 "tower", "marker"};
    for (const auto &i : s.profile.items)
    {
        if (data_free.count(i.make))
        {
            place_sync(s, editor, i);
            settle(s, editor, i.name);
        }
        else if (i.make == "npc")
            set_pending(s, i.name, "AI settings of the installed game are loading");
        else if (i.make == "fluid")
            set_pending(s, i.name, "surface " + i.surface + " material is being resolved");
        else if (i.make != "floor" && i.make != "annotations")
            set_pending(s, i.name, "installed game data is being scanned");
    }
    for (const auto &spec : s.profile.surfaces)
        set_pending(s, surface_item(spec.name), "installed materials are being scanned for surfaceProp");
    for (const auto &x : s.exhibits)
        set_pending(s, x.name, "its assets are being looked up");
    set_pending(s, "in-game labels", "the rest of the map comes first");
    write_labels(s, editor);
    for (const auto &i : s.profile.items)
        if (!item_of(s, i.name))
            set_item(s, i.name, false, "profile make \"" + i.make + "\" is not a known authoring step");
    s.generation = editor.load_generation();
    s.written_revision = editor.revision();
    s.active = true;
    reference_map_poll(editor); // starts the scan when its catalogs are already up
    report = s.report;
    return true;
}

bool reference_map_poll(Editor &editor)
{
    auto &s = session();
    if (!s.active || s.editor != &editor || s.pending.empty())
        return false;
    if (editor.load_generation() != s.generation)
    {
        for (const auto name : std::vector<std::string>(s.pending.begin(), s.pending.end()))
            set_item(s, name, false, "another map was opened before this item resolved");
        s.active = false;
        return false;
    }
    const bool was_clean = !editor.dirty(), was_ours = editor.revision() == s.written_revision;
    bool changed = false;
    if (!s.scan_started)
    {
        std::string why;
        auto index = installed_asset_index(&why);
        if (index || !why.empty())
        {
            ScanInput in;
            in.surfaces = s.profile.surfaces;
            in.fit_x = in.fit_y = s.profile.cell;
            in.loaded = map_assets_packages();
            in.index = std::move(index);
            in.index_why = why;
            for (const auto &i : s.profile.items)
            {
                if (i.make == "prop" && std::find(in.capabilities.begin(), in.capabilities.end(), i.capability) ==
                                            in.capabilities.end())
                    in.capabilities.push_back(i.capability);
                if (i.make == "sky")
                    in.sky_map = i.sky_map;
                in.want_decal |= i.make == "decals";
                if (i.make == "audio" && !i.event.empty())
                    in.audio_events.push_back(i.event);
                if (i.make == "fluid")
                    in.want_fluid.insert(i.surface);
            }
            std::sort(in.capabilities.begin(), in.capabilities.end(),
                      [](const auto &a, const auto &b) { return capability_order(a) < capability_order(b); });
            s.worker = std::jthread(run_scan, std::move(in), s.result, s.mutex, s.done);
            s.scan_started = true;
        }
    }
    // The floors take the world exhibits' materials, so those have to be looked up too.
    if (s.scan_started && !s.scan_applied && *s.done && reference_world_materials_ready())
    {
        ScanResult r;
        {
            std::lock_guard lock(*s.mutex);
            r = *s.result;
        }
        if (s.worker.joinable())
            s.worker.join();
        // Floors: a raised floor per section, and the ground between them one floor thickness lower.
        const auto solid = [&](const std::string &surface) {
            const auto *f = surface_material(r, surface);
            return f && !f->fluid ? f->material : std::string{};
        };
        s.pad_material = solid(s.profile.pad_surface);
        for (std::size_t n = 0; const auto &section : s.sections)
        {
            const auto name = "floor: " + section.spec->title;
            const auto &room = section.spec->enclosure;
            const auto surface = room && !room->floor.empty() ? room->floor : s.profile.pad_surface;
            auto own = reference_world_wall(n++); // every section has another floor, unless it or its room names one
            if (const auto named = section.spec->floor.empty() ? std::string{}
                                                               : reference_world_wall_named(section.spec->floor);
                !named.empty())
                own = named;
            const auto material = own.empty() || (room && !room->floor.empty()) ? solid(surface) : own;
            s.floors[section.spec->id] = material;
            const auto or_blank = [](const std::string &m) { return m.empty() ? Face{}.material : m; };
            const bool made = editor.add_box(section.minimum - Vec3{0, 0, s.profile.floor_thickness}, section.maximum,
                                             or_blank(material)) != 0;
            set_item(s, name, made && !material.empty(),
                     !made                    ? "editor rejected the floor brush"
                     : material.empty()       ? "surface " + surface + " resolved no solid material"
                                              : material);
            adopt(s, editor, section.spec->id, name, "Floor of this section");
            if (room)
            {
                const auto item = "enclosure: " + section.spec->title;
                const auto wall = solid(room->wall), roof = solid(room->roof);
                const bool built = place_enclosure(editor, s.profile, section, s.cells, or_blank(wall), or_blank(roof));
                set_item(s, item, built && !wall.empty() && !roof.empty(),
                         !built         ? "editor rejected a brush or light of the enclosure"
                         : wall.empty() ? "surface " + room->wall + " resolved no solid material"
                         : roof.empty() ? "surface " + room->roof + " resolved no solid material"
                                        : wall);
                adopt(s, editor, section.spec->id, item, "Room around this section. Sun comes in through the roof gaps");
            }
            else if (!s.profile.divider.surface.empty())
            {
                const auto item = "divider: " + section.spec->title;
                const auto edge = solid(s.profile.divider.surface);
                const bool built = place_divider(editor, s.profile, section, or_blank(edge));
                set_item(s, item, built && !edge.empty(),
                         !built         ? "editor rejected a divider brush"
                         : edge.empty() ? "surface " + s.profile.divider.surface + " resolved no solid material"
                                        : edge);
                adopt(s, editor, section.spec->id, item, "Low wall around this section");
            }
        }
        for (const auto &i : s.profile.items)
            if (i.make == "floor" && s.pending.count(i.name) && !s.sections.empty())
            {
                Vec3 lo = s.sections.front().minimum, hi = s.sections.front().maximum;
                for (const auto &section : s.sections)
                {
                    lo.x = std::min(lo.x, section.minimum.x), lo.y = std::min(lo.y, section.minimum.y);
                    hi.x = std::max(hi.x, section.maximum.x), hi.y = std::max(hi.y, section.maximum.y);
                }
                const double t = s.profile.floor_thickness, w = s.profile.walkway;
                const auto material = solid(i.surface);
                const auto id = editor.add_box({lo.x - w, lo.y - w, -2 * t}, {hi.x + w, hi.y + w, -t},
                                               material.empty() ? Face{}.material : material);
                set_item(s, i.name, id && !material.empty(),
                         !id                ? "editor rejected the floor brush"
                         : material.empty() ? "floor placed without a game material (surface " + i.surface +
                                                  " resolved no solid world material), so it compiles as nodraw"
                                            : "ground between the sections, " + material);
                settle(s, editor, i.name);
            }
        for (const auto &spec : s.profile.surfaces)
        {
            place_surface(s, editor, spec, r);
            settle(s, editor, surface_item(spec.name));
        }
        for (const auto &i : s.profile.items)
            if (s.pending.count(i.name) && i.make != "npc")
            {
                place_scanned(s, editor, i, r);
                if (s.pending.count(i.name))
                    set_item(s, i.name, false, "the scan resolved nothing for this item");
                settle(s, editor, i.name);
            }
        // Installed (not loaded) materials the map now uses: queue their preview decode from their own package.
        for (const auto &[_, m] : r.surfaces)
            if (!m.loaded)
                map_assets_request_material_from(m.package, m.material);
        for (const auto &m : r.decals)
            if (!m.loaded)
                map_assets_request_material_from(m.package, m.material);
        s.scan_applied = true;
        changed = true;
    }
    for (const auto &i : s.profile.items)
    {
        if (!s.pending.count(i.name))
            continue;
        if (i.make == "npc" && place_npc(s, editor, i))
        {
            settle(s, editor, i.name);
            changed = true;
        }
    }
    // Exhibits stand on the section floors, so they are placed after the scan; asking ready() starts their own lookups,
    // which run next to it. They are placed in their own order, whichever lookup ends first, so the same game gives the
    // same map with the same numbers.
    bool waiting = !s.scan_applied;
    for (std::size_t n = 0; s.scan_started && n < s.exhibits.size(); ++n)
    {
        const auto &x = s.exhibits[n];
        if (!s.pending.count(x.name))
            continue;
        if (x.ready && !x.ready())
            waiting = true;
        if (waiting)
            continue;
        if (x.missing && x.missing())
        {
            leave_out(s, x.name);
            changed = true;
            continue;
        }
        std::string error;
        bool ok = false;
        try
        {
            const ReferenceFloor floor(s.floors[x.section]);
            ok = x.author(editor, cell_of(s, x.name)->minimum, error);
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
        set_item(s, x.name, ok, ok ? "" : error.empty() ? "its author gave no reason" : error);
        if (ok && !x.stands.empty())
        {
            const auto origin = cell_of(s, x.name)->minimum;
            ReferenceMapReport::Shown shown{x.name, origin + x.stands.front(), origin + x.stands.front()};
            for (const auto &stand : x.stands)
            {
                const auto p = origin + stand;
                shown.low = {std::min(shown.low.x, p.x), std::min(shown.low.y, p.y), std::min(shown.low.z, p.z)};
                shown.high = {std::max(shown.high.x, p.x), std::max(shown.high.y, p.y), std::max(shown.high.z, p.z)};
            }
            s.report.shown.push_back(std::move(shown));
        }
        settle(s, editor, x.name);
        changed = true;
    }
    // Labels come last: only then is all they have to stand clear of in the map.
    if (s.pending.size() == 1 && s.pending.contains("in-game labels") && models_measured(s, editor.document()))
    {
        if (std::string error; !stand_rui_models(s, editor, error))
            rsr::load_trace("reference map: the RUI models could not be stood on the floor: " + error);
        write_panels(s, editor);
        s.pending.erase("in-game labels");
        changed = true;
    }
    if (changed)
    {
        finish_write(s, editor, was_clean, was_ours);
        std::string left;
        for (const auto &name : s.pending)
            left += (left.empty() ? "" : ", ") + name;
        rsr::load_trace("reference map: " + std::to_string(s.pending.size()) + " items pending: " + left);
    }
    return changed;
}
} // namespace rsr::map
