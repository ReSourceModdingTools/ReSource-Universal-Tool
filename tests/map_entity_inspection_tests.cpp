#include "modules/ReBuild/map_entity_inspection_cli.hpp"
#include "foundation/core.hpp"
namespace rsr::map
{
void test_map_entity_inspection()
{
    Document doc;
    Entity world;
    world.id = 1;
    world.set_property("classname", "worldspawn");
    doc.entities.push_back(world);
    Entity prop;
    prop.id = 2;
    prop.set_property("classname", "prop_static");
    prop.set_property("_resource_import_partition", "sprp13");
    doc.entities.push_back(prop);
    Entity point;
    point.id = 3;
    point.properties = {{"classname", "info_target"},
                        {"custom", "first"},
                        {"custom", "second"},
                        {"_resource_import_partition", "script"}};
    doc.entities.push_back(point);
    std::string out, error;
    if (!inspect_map_source_entities(doc, out, error))
        throw Error(error);
    if (out.find("\"entity_count\":2") == out.npos || out.find("\"excluded_sprp_entities\":1") == out.npos ||
        out.find("first") == out.npos || out.find("second") == out.npos)
        throw Error("Source entity inventory lost semantic data");
    const auto before = out;
    doc.entities.push_back(point);
    if (inspect_map_source_entities(doc, out, error) || out != before)
        throw Error("Entity inventory accepted duplicate IDs or changed output on refusal");
}
}
