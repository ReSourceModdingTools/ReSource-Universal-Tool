#pragma once
// Original bounded native S3 convex trigger compilation.
#include "formats/map_bsp.hpp"
#include <array>
#include <span>
#include <string_view>
#include <vector>
namespace rsr::map::bsp
{
inline bool has_trigger_planes(const Entity &entity)
{
    for (const auto &kv : entity.properties)
        if (kv.first.starts_with("*trigger_brush_"))
            return true;
    return false;
}
// A brush entity that carries its own collision ("*coll0".."*collN", rsr/map_brush_collision.hpp) and is no trigger or
// client volume: the build gives it a model row and passes the collision through unchanged.
bool carries_brush_collision(const Entity &);
bool encode_trigger_halfspaces(const Entity &, std::vector<std::uint8_t> &, CompileBounds &, std::string &);
struct TriggerVolume
{
    ObjectId entity{};
    Entity properties;
    CompileBounds bounds;
    Vec3 origin;
    std::uint32_t model{};
    std::vector<std::uint8_t> collision;
    std::string script;     // server code that creates it; only in TriggerCompileInput::script_volumes
    bool brush_collision{}; // carries_brush_collision: `bounds` are local and the entity keeps its angles
};
struct TriggerCompileInput
{
    Document world_document;
    std::vector<TriggerVolume> volumes;
    // Cylinders and gravity spheres: no entity file can hold their shape, so the map's server script creates them.
    std::vector<TriggerVolume> script_volumes;
};
bool validate_trigger_staging(const Document &, std::string &);
// With a warnings sink (build path) a trigger whose geometry is not an exact box compiles from its convex brush
// planes, unsupported/duplicate/generated keys are reported and passed through or regenerated, and a trigger whose
// collision cannot be encoded at all is reported and left out. A trigger whose filter lets nothing in gets the default
// filter of its class, and a missing key the class needs is reported. Without a sink the first finding fails (editor proofs).
bool collect_trigger_volumes(const Document &, TriggerCompileInput &, std::string &,
                             std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
bool encode_trigger_collision_box(CompileBounds local, std::string_view classname, std::vector<std::uint8_t> &,
                                  std::string &);
bool append_trigger_models(const TriggerCompileInput &, Container &, std::string &);
bool append_trigger_entities(const TriggerCompileInput &, const Document &, Document &, std::string &);
// Writes the world's entities plus every volume, and gives a model row only to the volumes the entity writer kept.
// Volumes it left out (each one named in warnings) are removed from the input, and the rest are renumbered.
bool bind_trigger_volumes(TriggerCompileInput &, const Document &world, Container &, std::vector<EntitySidecar> &,
                          bool allow_ai_graph_nodes, std::string &,
                          std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// Independent byte/context validators. Never substitutes SOLID world geometry.
bool validate_trigger_collision_box(std::span<const std::uint8_t>, std::string_view classname, CompileBounds &,
                                    std::string &);
bool validate_trigger_entity(const Entity &, std::size_t allocated_models, std::uint32_t &model, std::string &,
                             CompileBounds *local = nullptr);
// One convex of an inline trigger collision blob, in the entity's local space. Each face names 3 of its vertices,
// wound so cross(b - a, c - a) points out of the convex.
struct TriggerHull
{
    std::vector<Vec3> vertices;
    std::vector<std::array<std::uint32_t, 3>> faces;
};
// Bytes of the joined "*coll0".."*collN" base64 text.
bool decode_trigger_collision_text(std::string_view base64, std::vector<std::uint8_t> &, std::string &);
// Every convex leaf the blob's BVH reaches (the layout encode_trigger_halfspaces writes and stock S3 maps carry).
bool decode_trigger_collision(std::span<const std::uint8_t>, std::vector<TriggerHull> &, std::string &);
bool normalize_trigger_models(const Container &, Container &, std::string &);
bool validate_trigger_sidecars(const Container &, std::span<const EntitySidecar>, std::string &);
void test_map_trigger_compile();
}
