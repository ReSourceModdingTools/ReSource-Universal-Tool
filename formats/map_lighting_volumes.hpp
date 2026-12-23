#pragma once
// Lighting helpers of a map that only the compiler reads: the brush volumes that choose a reflection cubemap
// (envmap_volume) and the texture streaming hint points (stream_hint_point). Neither class has a reader in the S3
// executable: stock maps carry the result in the cubemap rows of meshes, props and probes and in the .stbsp file.
#include "formats/map_bsp.hpp"
#include "formats/map_trigger_compile.hpp"
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
namespace rsr::map::bsp
{
using LightingVolumeProblems = std::vector<std::pair<ObjectId, std::string>>;
// Every usable envmap_volume with the lump 0x2A row of the env_cubemap its "target" names. A volume that cannot be
// used is reported and left out, so its place keeps the nearest cubemap.
std::vector<CubemapVolume> resolve_cubemap_volumes(const Document &, std::span<const std::uint8_t> sample_rows,
                                                   LightingVolumeProblems &);
// Row chosen by the volumes around a point: the highest "priority" wins, then the smaller volume, then map order.
// Empty when no volume holds the point. Rows at or past `rows` cannot be stored by the caller and are passed over.
std::optional<std::size_t> cubemap_volume_row(const Container &, Vec3 point, std::size_t rows);
// The point's volume if there is one, else the nearest cubemap (map_water_candidate_validate.hpp).
std::uint8_t mesh_cubemap_row(const Container &, const float (&center)[3]);

struct StreamHint
{
    ObjectId entity{};
    Vec3 origin;
    std::vector<std::pair<std::string, std::string>> keys; // as authored, without classname and origin
};
// Authored streaming hints in map order, for the .stbsp writer.
std::vector<StreamHint> collect_stream_hints(const Document &);

// True for a brush volume that only the compiler reads. Its shape is neither world geometry nor a game entity.
bool compile_only_volume(const Entity &);

struct BrushParent
{
    std::string name, classname; // targetname and class of a brush entity
    std::uint32_t row{};         // its lump 0x0E row
};
// Writes "parentBrushModel" for the client volumes that ride on a brush entity ("parentname"). One without a usable
// parent does nothing in the game and is reported.
void bind_brush_parents(TriggerCompileInput &, std::span<const BrushParent>, LightingVolumeProblems &);
// Lump 0x04 row for every brush model a light_probe_volume names as "parentBrushModel" ("*N"). The client looks a model
// up in the probes of that row, from the place the brush had when the map was built. The rows share the map's one
// probe tree. True and unchanged when the map has no such volume or no probes.
bool append_probe_parents(std::span<const TriggerVolume>, Container &, std::string &error);
// Lump 0x04 holds at most 1 row per brush model, the world first. A row names its own model and the map's probe tree,
// or -1 and zeros. True for a map without probes.
bool check_probe_parents(const Container &, std::string &error);
// Drops the lump 0x04 rows of brush models from `models` on, for a map that is cut down to its first models.
void keep_probe_parents(Container &, std::size_t models);
void test_map_lighting_volumes();
}
