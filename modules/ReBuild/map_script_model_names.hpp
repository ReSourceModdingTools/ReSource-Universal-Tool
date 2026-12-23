#pragma once
// Model names the game's scripts compare. A script that asks "is this entity model X" stops matching once a build
// renames the model, so such a model keeps its shipped name (MapAssetIsolationOptions::kept_models).
// Read from the scripts themselves; nothing is listed by hand.
#include "formats/map_document.hpp"
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{
struct ScriptModelNames
{
    std::set<std::string> names; // whole names: ==, !=, switch case, in, array contains/find
    std::set<std::string> parts; // text searched for inside a model name: name.find( "part" )
    // The part of the above read from StaticPropRui.modelName. A static prop is no script entity, so GetModelName()
    // never sees one: only these comparisons concern a model placed as a static prop.
    std::set<std::string> static_names, static_parts;
    bool compares(std::string_view model) const;
    bool compares_static_prop(std::string_view model) const;
};
// Follows GetModelName() and StaticPropRui.modelName through local variables and function parameters, and resolves
// the constants, arrays and tables they are compared with, over every script given.
ScriptModelNames scan_script_model_names(const std::vector<std::string> &scripts);
// The installed game's scripts (cached per folder) plus the project's own.
std::shared_ptr<const ScriptModelNames> compared_model_names(const Document &, const std::filesystem::path &game);
std::shared_ptr<const ScriptModelNames> compared_model_names(const Document &);
void test_script_model_names();
} // namespace rsr::map
