#include "formats/map_places.hpp"
#include "formats/datatable.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_trigger_compile.hpp"
#include "formats/rb_triggers_profile.hpp"
#include "formats/rb_triggers_catalog.hpp"
#include "formats/rpak.hpp"
#include "foundation/guid.hpp"
#include <algorithm>
#include <format>
#include <map>
#include <set>
namespace rsr::map
{
namespace
{
std::string lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
// Text of a key without the spaces around it.
std::string typed(const Entity &e, std::string_view key)
{
    auto value = e.property(std::string(key));
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!value.empty() && blank(value.back()))
        value.pop_back();
    value.erase(value.begin(), std::find_if_not(value.begin(), value.end(), blank));
    return value;
}
bool zone_trigger(const Entity &e)
{
    const auto &data = rb_triggers::trigger_profile().places;
    return !data.classname.empty() && lower(e.property("classname")) == data.classname &&
           e.property("editorclass") == data.editorclass;
}
struct Volume
{
    ObjectId entity{};
    Vec3 minimum, maximum, inside;
};
bool touch(const Volume &a, const Volume &b)
{
    return a.minimum.x <= b.maximum.x && b.minimum.x <= a.maximum.x && a.minimum.y <= b.maximum.y &&
           b.minimum.y <= a.maximum.y && a.minimum.z <= b.maximum.z && b.minimum.z <= a.maximum.z;
}
// World bounds of the triggers and a point that is inside each, measured by the trigger compiler itself.
std::vector<Volume> measure(const Document &triggers)
{
    std::vector<Volume> out;
    bsp::TriggerCompileInput compiled;
    std::string error;
    PlaceWarnings reported; // the build reports the findings of the same call for the entity files
    if (!bsp::collect_trigger_volumes(triggers, compiled, error, &reported))
        throw Error("Map places: " + error);
    for (const auto &volume : compiled.volumes)
    {
        Volume v{volume.entity, volume.bounds.minimum, volume.bounds.maximum, {}};
        if (bsp::has_trigger_planes(volume.properties)) // bounds of a plane set are around the trigger's origin
            v.minimum = v.minimum + volume.origin, v.maximum = v.maximum + volume.origin;
        v.inside = (v.minimum + v.maximum) * .5;
        const auto source = std::find_if(triggers.entities.begin(), triggers.entities.end(),
                                         [&](const Entity &e) { return e.id == volume.entity; });
        std::vector<FacePolygon> faces;
        if (source != triggers.entities.end() && !source->brushes.empty() &&
            polygons(source->brushes.front(), faces, error))
        {
            // The mean of a convex brush's corners is always inside it; the middle of its bounds may not be.
            Vec3 sum;
            std::size_t count = 0;
            for (const auto &face : faces)
                for (const auto &corner : face.vertices)
                    sum = sum + corner, ++count;
            if (count)
                v.inside = sum * (1.0 / double(count));
        }
        out.push_back(v);
    }
    return out;
}
} // namespace

PlacePlan plan_places(const Document &document, const std::vector<MapScript> &scripts, PlaceWarnings *warnings)
{
    const auto &data = rb_triggers::trigger_profile().places;
    PlacePlan plan;
    if (data.classname.empty() || data.register_function.empty())
        return plan;
    plan.own_table = std::any_of(scripts.begin(), scripts.end(), [&](const MapScript &script) {
        return script.text.find(data.register_function) != std::string::npos;
    });
    const auto warn = [&](ObjectId entity, std::string text) {
        if (warnings)
            warnings->emplace_back(entity, std::move(text));
    };
    std::set<std::string> zones;
    ObjectId unnamed = 0;
    std::size_t unnamed_count = 0, left_out = 0;
    ObjectId first_left_out = 0;
    for (const auto &e : document.entities)
    {
        const bool authored = data.authored(lower(e.property("classname")));
        if (!authored && (plan.own_table || !zone_trigger(e))) // the map's own zones and table stay as they are
            continue;
        Place place;
        place.entity = e.id;
        place.name = typed(e, data.name_key);
        if (place.name.empty())
        {
            if (authored)
                warn(e.id, "This Location trigger has no name, so nothing shows when players walk in. Type the name of "
                           "the place in " + std::string(data.name_key) + ".");
            else if (!unnamed_count++)
                unnamed = e.id;
            continue;
        }
        const auto choice = typed(e, data.tier_key);
        for (const auto &tier : data.tiers)
            if (choice == tier.choice)
                place.tier = tier.tier;
        if (plan.own_table)
        {
            place.zone = place.name;
            warn(e.id, "This map has its own list of places. \"" + place.name +
                           "\" shows only if that list has a row with this trigger name.");
        }
        else
        {
            if (data.networked && plan.places.size() == data.networked)
            {
                if (!left_out++)
                    first_left_out = e.id;
                continue;
            }
            place.zone = authored ? std::string() : typed(e, data.zone_key);
            if (place.zone.empty() || !zones.insert(place.zone).second)
            {
                const auto base = "place_" + std::to_string(e.id);
                place.zone = base;
                for (unsigned n = 2; !zones.insert(place.zone).second; ++n)
                    place.zone = base + "_" + std::to_string(n);
            }
        }
        plan.places.push_back(std::move(place));
    }
    if (unnamed_count)
        warn(unnamed, std::to_string(unnamed_count) + " zone trigger" + (unnamed_count == 1 ? " has" : "s have") +
                          " no name for players and the map has no list of places, so they show nothing. Type a name in " +
                          std::string(data.name_key) + ".");
    if (left_out)
        warn(first_left_out, "The game can tell players about " + std::to_string(data.networked) + " places. " +
                                 std::to_string(left_out) + " more on this map show nothing, starting with this one.");
    return plan;
}

bool apply_places(const Document &document, const PlacePlan &plan, Document &output)
{
    const auto &data = rb_triggers::trigger_profile().places;
    std::map<ObjectId, const Place *> planned;
    for (const auto &place : plan.places)
        planned.emplace(place.entity, &place);
    if (planned.empty())
        return false;
    Document next = document, triggers;
    triggers.next_id = document.next_id;
    std::set<std::string> guids;
    for (const auto &e : document.entities)
        guids.insert(e.property("link_guid"));
    for (auto &e : next.entities)
    {
        const auto found = planned.find(e.id);
        if (found == planned.end())
            continue;
        const auto &place = *found->second;
        std::erase_if(e.properties, [&](const auto &row) {
            return row.first == data.name_key || row.first == data.tier_key ||
                   std::find(data.unused_keys.begin(), data.unused_keys.end(), row.first) != data.unused_keys.end();
        });
        e.set_property("classname", std::string(data.classname));
        e.set_property("editorclass", std::string(data.editorclass));
        e.set_property(std::string(data.zone_key), place.zone);
        if (e.property("link_guid").empty())
        {
            // 16 hexadecimal digits, as the game's own maps have them.
            auto number = string_to_guid(place.zone);
            auto guid = std::format("{:016x}", number);
            while (!guids.insert(guid).second)
                guid = std::format("{:016x}", ++number);
            e.set_property("link_guid", guid);
        }
        triggers.entities.push_back(e);
    }
    if (triggers.entities.empty())
        return false;
    const auto volumes = measure(triggers);
    std::map<ObjectId, Entity *> by_id;
    for (auto &e : next.entities)
        by_id.emplace(e.id, &e);
    // Neighbors: the zones that touch a zone. Only zones that are really built can be named, since the game looks up
    // each neighbor without a check.
    if (!plan.own_table)
        for (const auto &volume : volumes)
        {
            auto &e = *by_id.at(volume.entity);
            std::set<std::string> linked;
            for (const auto &[key, value] : e.properties)
                if (key.starts_with("link_to_guid_"))
                    linked.insert(value);
            unsigned slot = 0;
            for (const auto &other : volumes)
            {
                if (other.entity == volume.entity || !touch(volume, other))
                    continue;
                const auto guid = by_id.at(other.entity)->property("link_guid");
                if (!linked.insert(guid).second)
                    continue;
                while (!e.property("link_to_guid_" + std::to_string(slot)).empty())
                    ++slot;
                e.set_property("link_to_guid_" + std::to_string(slot), guid);
            }
        }
    std::vector<Entity> points;
    for (const auto &volume : volumes)
    {
        const auto tier = std::find_if(data.tiers.begin(), data.tiers.end(), [&](const auto &row) {
            return row.tier == planned.at(volume.entity)->tier && !row.zone_class.empty();
        });
        if (tier == data.tiers.end())
            continue;
        Entity point;
        point.id = next.next_id++;
        for (const auto &[key, value] : data.tier_zone)
            point.set_property(std::string(key), std::string(value));
        point.set_property("zone_class", std::string(tier->zone_class));
        point.set_property("origin", std::format("{:.3f} {:.3f} {:.3f}", volume.inside.x, volume.inside.y, volume.inside.z));
        points.push_back(std::move(point));
    }
    for (auto &point : points)
        next.entities.push_back(std::move(point));
    output = std::move(next);
    return true;
}

std::string place_table_name(const std::string &map)
{
    return std::string(rb_triggers::trigger_profile().places.table) + map + ".rpak";
}

std::vector<std::uint8_t> write_place_table_pak(const std::string &map, const PlacePlan &plan, std::uint64_t created)
{
    if (plan.own_table || plan.places.empty())
        return {};
    const auto &data = rb_triggers::trigger_profile().places;
    std::vector<std::string> columns{std::string(data.trigger_column), std::string(data.name_column)};
    for (const auto &column : data.other_columns)
        columns.emplace_back(column);
    std::vector<std::vector<std::string>> rows;
    for (const auto &place : plan.places)
    {
        rows.push_back({place.zone, place.name});
        rows.back().resize(columns.size());
    }
    return write_text_datatable_pak(place_table_name(map), columns, rows, created);
}

void test_map_places()
{
    const auto need = [](bool ok, const std::string &why) {
        if (!ok)
            throw Error("Map places test: " + why);
    };
    Document document;
    Entity world;
    world.id = document.next_id++;
    world.set_property("classname", "worldspawn");
    document.entities.push_back(world);
    const auto add = [&](const char *name, double x, const char *tier) -> Entity & {
        Entity e;
        e.id = document.next_id++;
        e.set_property("classname", "trigger_location");
        e.set_property("location", name);
        e.set_property("place_tier", tier);
        for (const auto &[key, value] : rb_triggers::trigger_profile().defaults("trigger_location"))
            if (key != "place_tier")
                e.set_property(key, value);
        e.brushes.push_back(make_box(document.next_id++, {x, 0, 0}, {x + 256, 256, 128}));
        document.entities.push_back(e);
        return document.entities.back();
    };
    const auto first = add("The Pit", 0, "epic").id;
    const auto second = add(" Old Mill ", 256, "loot").id;
    const auto far_away = add("The Pit", 4096, "rare").id;
    const auto nameless = add("", 8192, "rare").id;
    PlaceWarnings warnings;
    const auto plan = plan_places(document, document.scripts, &warnings);
    need(plan.places.size() == 3 && !plan.own_table && warnings.size() == 1 && warnings[0].first == nameless,
         "named triggers are places, and only the one without a name is reported");
    need(plan.places[0].tier == 3 && plan.places[1].tier == 0 && plan.places[2].tier == 2 &&
             plan.places[1].name == "Old Mill" && plan.places[0].zone != plan.places[2].zone,
         "name, tier and a zone name of its own");
    Document built;
    need(apply_places(document, plan, built), "the document has places");
    const auto find = [&](ObjectId id) -> const Entity & {
        return *std::find_if(built.entities.begin(), built.entities.end(), [&](const Entity &e) { return e.id == id; });
    };
    need(find(first).property("classname") == "trigger_multiple" &&
             find(first).property("editorclass") == "trigger_pve_zone" &&
             find(first).property("zone_name") == plan.places[0].zone && find(first).property("location").empty() &&
             find(first).property("place_tier").empty(),
         "a Location trigger becomes a zone trigger");
    need(find(first).property("link_to_guid_0") == find(second).property("link_guid") &&
             find(second).property("link_to_guid_0") == find(first).property("link_guid") &&
             find(far_away).property("link_to_guid_0").empty() && find(first).property("link_to_guid_1").empty(),
         "only zones that touch are neighbors");
    need(rb_triggers::guid_value(find(first).property("link_guid")), "the link id has the form the game's maps use");
    need(find(nameless).property("classname") == "trigger_location", "a trigger without a name is left alone");
    std::vector<const Entity *> points;
    for (const auto &e : built.entities)
        if (e.property("editorclass") == "info_survival_loot_zone")
            points.push_back(&e);
    need(points.size() == 2 && points[0]->property("zone_class") == "zone_high" &&
             points[1]->property("zone_class") == "zone_medium" && points[0]->origin().x == 128 &&
             points[0]->origin().y == 128 && points[0]->origin().z == 64,
         "a tier is a loot zone point inside the trigger");
    // Read the table back.
    const auto pak = parse_normalized_rpak("places.rpak", write_place_table_pak("mp_test", plan, 1));
    need(pak.assets.size() == 1 && pak.assets[0].guid == string_to_guid("datatable/map_zones/zones_mp_test.rpak"),
         "table name");
    const auto table = read_datatable(pak, pak.assets[0]);
    need(table.row_count == 3 && table.columns.size() == 3 && table.columns[0].name == "triggerName" &&
             table.columns[1].name == "zoneName" && table.columns[2].name == "miniMapName",
         "table columns");
    for (std::uint32_t row = 0; row < table.row_count; ++row)
        need(std::get<std::string>(table.at(row, 0).value) == plan.places[row].zone &&
                 std::get<std::string>(table.at(row, 1).value) == plan.places[row].name &&
                 std::get<std::string>(table.at(row, 2).value).empty(),
             "table row");
    // A zone trigger set by hand gets a row too, under the name its author gave it.
    auto by_hand = document;
    by_hand.entities[1].set_property("classname", "trigger_multiple");
    by_hand.entities[1].set_property("editorclass", "trigger_pve_zone");
    by_hand.entities[1].set_property("zone_name", "my_zone");
    need(plan_places(by_hand, by_hand.scripts).places.at(0).zone == "my_zone", "a zone set by hand keeps its name");
    // The map's own table wins.
    auto own = by_hand;
    own.scripts.push_back({"own.nut", "SERVER", "void function A()\n{\n    MapZones_RegisterDataTable( $\"a\" )\n}\n", true});
    warnings.clear();
    const auto kept = plan_places(own, own.scripts, &warnings);
    need(kept.own_table && kept.places.size() == 2 && kept.places[0].zone == "Old Mill" &&
             write_place_table_pak("mp_test", kept, 1).empty(),
         "a map with its own table keeps it");
    // More places than the game can name.
    auto many = document;
    const auto limit = rb_triggers::trigger_profile().places.networked;
    need(limit > 0, "the profile holds the networked range");
    for (std::size_t i = 0; i < limit; ++i)
    {
        many.entities.push_back(document.entities[1]);
        many.entities.back().id = many.next_id++;
    }
    warnings.clear();
    need(plan_places(many, many.scripts, &warnings).places.size() == limit && warnings.size() == 2,
         "places above the networked range are reported");
}
}
