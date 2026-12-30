#pragma once
#include "formats/map_document.hpp"
namespace rsr::map
{
struct FaceSurfaceOptions
{
    unsigned columns = 16, rows = 16;
    double cell_size = 0; // above 0: columns and rows come from the size of the face
    double normal_offset = 4, noise_amplitude = 0, noise_scale = 128;
    std::uint64_t noise_seed = 1;
    bool preserve_boundary = false, keep_original_brush = true;
    // Same material dimensions used by brush UV compilation, in pixels.
    unsigned material_width = 256, material_height = 256;
};
struct FaceSurfaceGeometry
{
    TerrainMesh mesh;
    FaceRef source{};
    UVProjection source_uv{};
    std::array<Vec3, 4> corners{}; // a face without 4 corners: the rectangle around it, in the plane of the face
    Vec3 normal{};
};
bool make_face_surface(const Document &, FaceRef, const FaceSurfaceOptions &, FaceSurfaceGeometry &,
                       std::string &error);
// One apply_document undo edit; selects the new surface.
bool apply_face_surface(Editor &, FaceRef, const FaceSurfaceOptions &, ObjectId &created, std::string &error);
}
