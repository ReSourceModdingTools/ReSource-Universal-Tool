// What Properties shows: every property of an object exactly once, the common ones first, and nothing changed by
// being shown. Runs over every class of the entity schema.
#include "formats/map_scripts.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "modules/ReBuild/map_property_sheet.hpp"

#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>

namespace rsr::map
{
namespace
{
namespace sheet = property_sheet;

void check(bool ok, const std::string &reason)
{
    if (!ok)
        throw std::runtime_error("Properties selftest: " + reason);
}
// Every index once, offered keys only when the object has none of that name.
void every_property_once(const Entity &e, const std::vector<sheet::Row> &rows, const std::string &what)
{
    std::map<std::size_t, int> shown;
    for (const auto &row : rows)
        if (row.index == sheet::unset)
            check(e.property(row.key).empty(), what + ": " + row.key + " is offered although it is set");
        else
        {
            check(row.index < e.properties.size() && e.properties[row.index].first == row.key,
                  what + ": the row of " + row.key + " points at another property");
            ++shown[row.index];
        }
    for (std::size_t i = 0; i < e.properties.size(); ++i)
        check(shown[i] == 1, what + ": " + e.properties[i].first + " is shown " + std::to_string(shown[i]) + " times");
}
const sheet::Row *row_of(const std::vector<sheet::Row> &rows, std::string_view key)
{
    const auto at = std::find_if(rows.begin(), rows.end(), [&](const auto &r) { return r.key == key; });
    return at == rows.end() ? nullptr : &*at;
}
} // namespace

void test_map_property_sheet()
{
    for (const auto &problem : sheet::profile_problems())
        check(false, problem);

    std::size_t classes = 0, keys = 0;
    for (const auto &schema : rb_entity_schema_s3())
    {
        const std::string name(schema.classname);
        Entity e;
        e.properties = {{"classname", name}, {"targetname", "a"}, {"origin", "1 2 3"}, {"angles", "0 90 0"}};
        const auto takes = sheet::class_keys(name);
        for (std::size_t i = 0; i < takes.size(); ++i)
        {
            check(!takes[i]->label.empty(), name + " " + takes[i]->key + " has no label");
            if (e.property(takes[i]->key).empty())
                e.properties.emplace_back(takes[i]->key, "1");
        }
        // Repeated, unknown and RUT's own keys are shown like the rest.
        e.properties.emplace_back("origin", "4 5 6");
        e.properties.emplace_back("no such key", "x");
        e.properties.emplace_back("", "y");
        e.properties.emplace_back("_resource_something", "z");
        every_property_once(e, sheet::rows(e), name);
        every_property_once(Entity{0, {{"classname", name}}, {}}, sheet::rows(Entity{0, {{"classname", name}}, {}}), name);
        ++classes;
        keys += takes.size();
    }

    // A prop in the order a person looks for it, its script in the form that edits it.
    Entity prop;
    prop.properties = {{"fadedist", "-1"},        {"link_guid", "0123456789abcdef"},
                       {"solid", "6"},            {"model", "mdl/a.rmdl"},
                       {"custom", "7"},           {"classname", "prop_static"},
                       {"origin", "0 0 0"},       {"_resource_import_ordinal", "3"},
                       {std::string(map_scripts::script_key), "s"}};
    Document doc;
    const auto forms = sheet::form_keys(doc, prop);
    const auto rows = sheet::rows(prop, forms);
    every_property_once(prop, rows, "prop");
    for (const auto *key : {"classname", "origin", "model"})
        check(row_of(rows, key)->place == sheet::Place::Header, std::string(key) + " of a prop is not at the top");
    check(row_of(rows, map_scripts::script_key)->place == sheet::Place::Form, "the script of a prop is not in its form");
    check(row_of(rows, "_resource_import_ordinal")->place == sheet::Place::Data, "data of RUT is not under Map data");
    for (const auto *key : {"solid", "fadedist", "custom", "link_guid"})
        check(row_of(rows, key)->place == sheet::Place::List, std::string(key) + " of a prop is not in the list");
    check(row_of(rows, "solid") < row_of(rows, "custom") && row_of(rows, "custom") < row_of(rows, "link_guid"),
          "the common keys of a prop are not before the ones tools write");
    // A brush model is no studio model: its key stays editable in the list.
    Entity door = prop;
    door.set_property("model", "*4");
    check(row_of(sheet::rows(door), "model")->place == sheet::Place::List, "an inline model is shown as a studio model");

    const Entity *both[] = {&prop, &door};
    const auto shared = sheet::shared_keys(both);
    check(std::find(shared.begin(), shared.end(), "solid") != shared.end(), "2 props do not share solid");
    check(sheet::shared_value(both, "solid") == "6" && !sheet::shared_value(both, "model"),
          "different values of 2 objects are not told apart");

    // Display never costs precision.
    check(sheet::rounded(1.0 / 3) == "0.33" && sheet::rounded(-0.001) == "0" && sheet::rounded(1200) == "1200",
          "numbers are not rounded for display");
    for (const double v : {1.0 / 3, 0.1, -12345.678901234, 1e-7, 1e21, 0.})
        check(sheet::numbers(sheet::number_text(v)) == std::vector<double>{v}, "a number changed when it was written");
    check(sheet::numbers("1 2  3").size() == 3 && sheet::numbers("1 x").empty() && sheet::numbers("1 nan").empty(),
          "values are not read as numbers");
    check(sheet::words("_inner_cone") == "Inner cone" && sheet::words("triggerFilterPlayer") == "Trigger filter player" &&
              sheet::words("useHDRColor") == "Use HDR color" && sheet::words("_") == "_",
          "keys are not split into words: " + sheet::words("triggerFilterPlayer") + ", " + sheet::words("useHDRColor"));
    sheet::KeyInfo toggle;
    toggle.control = sheet::Control::Toggle;
    check(sheet::fits(toggle, "1") && !sheet::fits(toggle, "2"), "a tick box hides a value it cannot show");

    std::cout << "PASS Properties: " << classes << " classes, " << keys << " keys, each shown once\n";
}
} // namespace rsr::map
