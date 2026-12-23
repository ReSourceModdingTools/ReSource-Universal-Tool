#pragma once
// Particle exhibits of the reference map: 1 effect of each kind, found by what the installed game's effects do when
// simulated. Data: foundation/profiles/rebuild/reference-particles.json. UI thread only.
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include "formats/asset_locator.hpp"
#include <set>
#include <span>
#include <string>
#include <vector>
namespace rsr::map
{
// Effects the map no longer shows ("withdrawn" of the profile). Every area that picks an effect by itself skips what this
// covers: the listed effects, and any other effect that draws with a material of theirs or with a listed material.
struct WithdrawnEffects
{
    std::set<std::string> names, materials; // lower case
    std::vector<std::string> folders;       // starts of material names, lower case
    bool covers(const std::string &effect, const std::vector<std::vector<std::string>> &effect_materials) const;
};
// Reads the materials of the listed effects from the loaded and the installed game packages. Any thread; throws when the
// profile cannot be read.
WithdrawnEffects withdrawn_effects(std::span<const Package> loaded, const AssetLocator *index);
std::vector<ReferenceExhibit> reference_particle_exhibits();
// 1 line per placed effect the viewport cannot draw, and per placed effect the profile withdrew. What the loaded packages lack is read from the installed game,
// as in a build.
std::vector<std::string> reference_particle_check(const Document &document);
} // namespace rsr::map
