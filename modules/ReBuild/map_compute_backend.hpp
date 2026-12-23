#pragma once
#include "formats/map_compile.hpp"
namespace rsr
{
bool run_map_lighting_preview(map::CompileResult &scene, const std::atomic_bool *cancel, std::string &backend,
                              std::string &error);
void configure_map_compute_backend();
}
