#pragma once
#include "map_reference_map.hpp"
#include "modules/ReBuild/map_reference_exhibit.hpp"
#include <vector>
namespace rsr::map
{
// World building exhibits of the reference map: brush templates, vegetation, trees, prop scatter, terrain sculpting,
// displacements, blend painting and reflections. Every one runs the editor's own tool; assets are picked by the rules
// in foundation/profiles/rebuild/reference-world.json from the game's own map packages.
std::vector<ReferenceExhibit> reference_world_exhibits();
// The profile's named wall materials that the game holds, for any exhibit or floor: `index` runs around the list. Empty
// until reference_world_materials_ready, or when none of them exists.
bool reference_world_materials_ready();
// While a ReferenceFloor is alive, a wall that would blend into that floor is passed over for the next one that stands
// out from it (materials.contrast of the profile), so whatever an exhibit builds can be told from the ground.
std::string reference_world_wall(std::size_t index);
struct ReferenceFloor
{
    explicit ReferenceFloor(std::string material);
    ~ReferenceFloor();
    ReferenceFloor(const ReferenceFloor &) = delete;
    ReferenceFloor &operator=(const ReferenceFloor &) = delete;
};
// The first of them whose name holds `part`, or empty.
std::string reference_world_wall_named(const std::string &part);
// World materials ordered from dull to shiny by the mean of their gloss texture, 3 or none. Empty until
// reference_world_surfaces_ready.
bool reference_world_surfaces_ready();
std::vector<std::string> reference_world_gloss();
// The tallest small prop of the search that fits in a circle of `radius` at any yaw and under `height`. No name when
// there is none.
struct ReferenceWorldProp
{
    std::string name;
    Vec3 low{}, high{};
};
ReferenceWorldProp reference_world_prop(double radius, double height);
// One row per exhibit, against the document they were authored into. Not ok when the exhibit is missing or empty, uses
// an asset the search did not resolve, or (sculpting) its terrain is the same as before the tool ran.
std::vector<ReferenceMapItem> check_reference_world(const Document &document);
} // namespace rsr::map
