#pragma once
#include "formats/map_terrain_paint.hpp"
#include "formats/map_terrain_material_paint.hpp"
#include "formats/map_decal_tool.hpp"
#include "formats/map_vegetation_scatter.hpp"

namespace rsr
{
struct MapAuthoringCatalog
{
    std::vector<std::string> model_paths, effect_names;
    std::uint64_t revision{};
    std::size_t omitted{};
};
// UI-thread handoff from the existing immutable asset-browser snapshot. These
// are names only; the editor does not read/copy packages or invent presets.
void set_map_authoring_assets(std::vector<std::string> model_paths, std::vector<std::string> effect_names);
const MapAuthoringCatalog &map_authoring_catalog();
}
namespace rsr::map
{
struct ParticlePlacementOptions
{
    std::string effect_name;
    double scale{1};
    bool start_active{true};
};
std::vector<std::string> authoring_effect_names(const Document &document);
std::vector<std::string> authoring_model_names(const Document &document);
// Paints options.material: new ground only where no surface already lies in the brush;
// existing surfaces the brush reaches get the material as a blend layer, painted with
// surface_brush (falloff/hardness/strength; its mode, layer, centre and radius are set here).
// Surfaces that cannot take another layer are listed in *notice, never altered.
// True when geometry or weights changed; false with an empty error when nothing changed.
bool commit_terrain_paint(Editor &editor, std::span<const TerrainPoint> stroke, const TerrainPaintOptions &options,
                          ObjectId merge_layer, ObjectId &result_layer, TerrainPaintStats &stats, std::string &error,
                          const TerrainMaterialPaintOptions *surface_brush = nullptr, std::string *notice = nullptr);
bool commit_decal(Editor &editor, Vec3 hit, Vec3 normal, const DecalOptions &options, ObjectId &result_id,
                  std::string &error, const DecalQuery &query = {});
bool commit_vegetation(Editor &editor, std::span<const ScatterSurfaceTriangle> surfaces,
                       const VegetationScatterOptions &options, VegetationScatterResult &result, std::string &error);
bool commit_vegetation_stroke(Editor &editor, std::span<const ScatterSurfaceTriangle> surfaces,
                              std::span<const Vec3> centers, const VegetationScatterOptions &options,
                              VegetationScatterResult &result, std::string &error);
bool place_particle(Editor &editor, Vec3 position, const ParticlePlacementOptions &options, ObjectId &result_id,
                    std::string &error);
void test_map_authoring_tools();
}
