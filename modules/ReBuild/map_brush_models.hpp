#pragma once
// Brush entities (func_brush and the other classes of kind "brush_model" in the entity schema data) as S3 brush
// models: every entity gets a row of lump 0x0E with its own render meshes, collision tree, surface types and lightmaps,
// stored relative to the entity, so script can spawn, move, parent, hide and show it.
#include "formats/map_bsp_job.hpp"
#include "formats/map_static_props.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
namespace rsr::map::bsp
{
// World placement of an entity in the engine's angle order (roll, pitch, yaw, then the origin).
struct BrushPlacement
{
    Vec3 origin{}, angles{}; // angles: pitch, yaw, roll
    Vec3 to_world_direction(Vec3) const;
    Vec3 to_local_direction(Vec3) const;
    Vec3 to_world(Vec3 p) const { return to_world_direction(p) + origin; }
    Vec3 to_local(Vec3 p) const { return to_local_direction(p - origin); }
};
struct BrushModel
{
    Entity entity; // with its brushes
    BrushPlacement placement;
    std::uint32_t row{};                  // lump 0x0E row, set by compile_brush_models
    std::vector<std::size_t> props;       // static prop rows that ride this entity
};
struct BrushModelInput
{
    Document world_document; // the source without the brush entities
    std::vector<BrushModel> models;
    // Scene of the world and the brush entities, for everything that asks what is solid at map start.
    CompileResult solids;
    // The same without the entities that ask the NavMesh to ignore them; empty when there are none.
    std::optional<CompileResult> navigation;
    std::unordered_map<ObjectId, std::size_t> owner; // entity and brush id -> models index
};
using BrushModelWarnings = std::vector<std::pair<ObjectId, std::string>>;
// True for an entity with brushes whose class the game draws and collides through a brush model of the map.
bool is_brush_model_entity(const Entity &);
// Takes the brush entities out of the document and pairs them with the static props that ride them: a prop names its
// brush entity by authoring id (the importer's key) or by "parentname". False when the document has none.
bool split_brush_models(const Document &, const StaticPropDictionary &, BrushModelInput &, BrushModelWarnings &);
// Compiles the scenes of the brush entities. `world` is the compiled world_document. An entity without any usable face
// is reported and left out. Rows are numbered from 1.
bool compile_brush_scenes(const CompileResult &world, CompileOptions, BrushModelInput &, BrushModelWarnings &,
                          std::string &error);
// Moves the prop collision leaves of riding props out of `world`; the result is parallel to input.models.
std::vector<std::vector<GeometryOptions::InstanceCollision>>
split_prop_collision(const BrushModelInput &, std::vector<GeometryOptions::InstanceCollision> &world);
struct BrushModelReport
{
    std::size_t models{}, meshes{}, triangles{}, collision_nodes{}, props{}, lightmap_pages{};
    std::vector<CompileDiagnostic> diagnostics;
    std::vector<std::string> warnings, alerts;
};
// Appends every brush model after the world's data. Run once the world's render, lighting and prop lumps are final and
// before the placeholder models and the entity text are written. `image` is unchanged on failure.
bool append_brush_models(const BrushModelInput &, const StaticPropDictionary &, std::span<const StaticPropModelBounds>,
                         const std::vector<std::vector<GeometryOptions::InstanceCollision>> &prop_collision,
                         const CandidateBakedLightingCallback &lighting, Container &image, BrushModelReport &,
                         std::string &error, const std::atomic_bool *cancel = nullptr);
// The entities as the map stores them: "model" "*N", the origin their model is relative to, no brushes.
void append_brush_entities(const BrushModelInput &, Document &);
// True when lump 0x0E holds models with data after the world.
bool has_brush_models(const Container &);
// The image as it was before append_brush_models, for validators of the world alone. Texture, name, surface and
// contents rows the brush models added stay. False when brush data does not follow the world's data.
bool world_without_brush_models(const Container &, Container &, std::string &error);
void test_map_brush_models();
}
