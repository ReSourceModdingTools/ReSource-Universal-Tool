#pragma once
#include <string>
#include <vector>
namespace rsr
{
// Metadata only: no shader bytecode, material headers, Uber buffers or textures
// are written. Uses the Universal Tool's bounded package/material/shader APIs.
int run_water_material_report(const std::vector<std::string> &args);
}
