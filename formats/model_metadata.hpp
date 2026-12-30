#pragma once
#include "formats/model_preview.hpp"
#include "formats/collision.hpp"
#include <array>
#include <optional>
namespace rsr
{
struct NativeHitbox
{
    std::string name, hitdata_group;
    unsigned bone = 0;
    int group = 0;
    PreviewVec3 minimum{}, maximum{};
    bool force_crit = false;
};
struct NativeHitboxSet
{
    std::string name;
    std::vector<NativeHitbox> boxes;
};
struct NativeIkLink
{
    unsigned bone = 0;
    PreviewVec3 knee{};
};
struct NativeIkChain
{
    std::string name;
    int type = 0;
    float angle_cosine = 0;
    std::vector<NativeIkLink> links;
};
struct NativeIkLock
{
    unsigned chain = 0;
    float position = 0, rotation = 0;
    int flags = 0;
};
struct NativePoseParameter
{
    std::string name;
    int flags = 0;
    float start = 0, end = 0, loop = 0;
};
struct NativeJiggle
{
    bool apex = false;
    unsigned flags = 0;
    std::array<float, 30> values{};
};
struct NativeBoneMetadata
{
    std::string name, surface;
    unsigned flags = 0, contents = 0;
    int physics_bone = -1, procedure = 0;
    std::optional<NativeJiggle> jiggle;
};
struct ModelMetadata
{
    unsigned studio_version = 0, flags = 0, contents = 0;
    std::string name, surface, keyvalues;
    float mass = 0;
    PreviewVec3 eye{}, illumination{}, hull_min{}, hull_max{}, view_min{}, view_max{};
    int illumination_attachment = 0;
    std::vector<NativeBoneMetadata> bones;
    std::vector<NativeHitboxSet> hitbox_sets;
    std::vector<NativeIkChain> ik_chains;
    std::vector<NativeIkLock> ik_locks;
    std::vector<NativePoseParameter> pose_parameters;
    std::vector<std::string> includes, warnings;
    Bytes physics;
    std::optional<CollisionMesh> collision;
};
// Static scene readers need only the classic Studio header, never rig metadata.
struct StaticModelBounds
{
    PreviewVec3 hull_min{}, hull_max{}, view_min{}, view_max{};
    unsigned flags = 0;
    unsigned contents = 0; // Studio header contents mask: the model's own declared collision contents.
    float fade_distance = 0; // Studio header fadeDistance (+0x16C); 0 or less means the model sets none.
};
StaticModelBounds static_model_bounds(std::span<const std::uint8_t> studio);
// What a model draws with, per skin: the material GUIDs of that skin, and whether it has RUI meshes, which draw in the
// translucent pass without a material of their own.
struct StaticModelMaterials
{
    std::vector<std::vector<std::uint64_t>> skins;
    bool rui_meshes = false;
};
StaticModelMaterials static_model_materials(std::span<const std::uint8_t> studio);
// The skin columns that a mesh of the model draws with, in order. A skin can hold more columns than that.
std::vector<unsigned> static_model_drawn_columns(std::span<const std::uint8_t> studio);
// Model space point the game reads a model's light at: the illumination attachment in the bind
// pose when the model names one, else illumposition.
PreviewVec3 model_lighting_origin(std::span<const std::uint8_t> studio);
struct NativeModelProfile;
ModelMetadata inspect_model_metadata(std::span<const std::uint8_t> studio);
ModelMetadata inspect_model_metadata(std::span<const std::uint8_t> studio, const NativeModelProfile &);
void test_intermediate_model_metadata();
ModelMetadata inspect_compact_model_metadata(std::span<const std::uint8_t> studio, unsigned native_profile);
ModelMetadata model_metadata(const Package &, const Asset &);
std::string model_metadata_json(const ModelMetadata &);
}
