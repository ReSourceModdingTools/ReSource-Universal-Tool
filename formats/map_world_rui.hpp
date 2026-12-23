#pragma once
// World-topology (3D) RUI, placed in ReBuild and compiled into the map's client script.
// Shipped S3 pattern: RuiTopology_CreatePlane(org, right, down, true) then RuiCreate(asset, topo, RUI_DRAW_WORLD, 0).
// The entity carries map_scripts::world_rui_key / world_rui_size_key / world_rui_arg_prefix keys; map_scripts::compile
// turns them into client code. The RUI, its size and its arguments are read from the shipped scripts' own world RUI
// call sites (no fixed list).
#include "formats/map_document.hpp"
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace rsr::map
{
struct WorldRuiTemplate
{
    std::string asset;                                       // e.g. ui/<name>.rpak
    double width{}, height{};                                // world units, from the shipped call site
    std::vector<std::pair<std::string, std::string>> args;   // name -> "<type>:<value>"
    std::size_t call_sites{};
    std::string source;                                      // shipped file of the chosen call site
};
// Every world RUI the shipped scripts create with a size resolvable from the call site, best first
// (most string arguments, then most call sites, then name).
std::vector<WorldRuiTemplate> shipped_world_ruis(const std::filesystem::path &game);
// Where an entity's world RUI, or else its VGUI screen, is drawn when the map starts: closed outline (curved edges in steps) and its middle.
// False when the entity has neither or its keys do not describe a surface.
struct WorldRuiShape
{
    std::string asset;
    std::vector<Vec3> outline;
    Vec3 center, move; // move: how far the panel travels, 0 when it stays
};
bool world_rui_shape(const Entity &entity, WorldRuiShape &out);
// Places an info_target at origin carrying the best shipped world RUI. One undo step.
bool place_world_rui(Editor &editor, Vec3 origin, std::string &error);
// Same, with an explicit template (UI picker).
bool place_world_rui(Editor &editor, Vec3 origin, const WorldRuiTemplate &rui, std::string &error);
}
