#pragma once
#include <string>
#include <vector>
namespace rsr::map
{
// Attach genuine source sample positions to a matching native map cube array.
int run_map_source_cubemap_runtime_cli(const std::vector<std::string> &);
}
