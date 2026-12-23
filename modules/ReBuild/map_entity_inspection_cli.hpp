#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
// Compact semantic source inventory; no entity/KV conversion or engine claims.
bool inspect_map_source_entities(const Document &, std::string &report, std::string &error);
int run_map_entity_inspection_cli(const std::vector<std::string> &);
void test_map_entity_inspection();
}
