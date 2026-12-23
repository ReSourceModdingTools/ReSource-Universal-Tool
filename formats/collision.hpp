#pragma once
#include "model_preview.hpp"
namespace rsr
{
struct CollisionTriangle
{
    PreviewVec3 a{}, b{}, c{};
    std::uint32_t contents = 0, solid = 0;
};
struct CollisionMesh
{
    std::string profile;
    std::vector<CollisionTriangle> triangles;
    std::vector<std::string> warnings;
};
CollisionMesh decode_phy(std::span<const std::uint8_t> bytes);
// Explicit native collision-header profile; 8 is the S3 32-byte hull header.
CollisionMesh decode_bvh4(std::span<const std::uint8_t> bytes, unsigned header_version = 8);
// The collision block traces against a placed model use, as map_bsp_collision_read.hpp reads it; empty when the model has
// none. Points into the package.
std::span<const std::uint8_t> model_collision_block(const Package &, const Asset &);
CollisionMesh model_collision(const Package &, const Asset &);
ModelPreview collision_preview(const CollisionMesh &, std::string_view name = "Collision");
ExportResult export_collision(const CollisionMesh &, std::string_view name, std::string_view format); // obj or stl
}
