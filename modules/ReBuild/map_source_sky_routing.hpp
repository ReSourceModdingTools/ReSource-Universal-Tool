#pragma once
#include "formats/map_bsp.hpp"
namespace rsr::map
{
// Original source-cell/portal restoration and source-camera entity assembly.
// No geometry, model dictionary, lighting or collision data is regenerated.
int run_map_source_sky_routing_cli(const std::vector<std::string> &);
}
