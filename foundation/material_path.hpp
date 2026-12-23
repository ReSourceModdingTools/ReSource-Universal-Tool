#pragma once
#include <string>

namespace rsr
{
// Normalised Source material path: forward slashes, lower case, leading "materials/",
// the given extension; throws on paths leaving the material root. Every caller that
// builds a material path uses this one rule (model_material.cpp).
std::string material_path(std::string raw, const char *extension);
}
