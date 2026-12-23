#pragma once
// Original source-linked render preservation. Never a source-to-S3 flag mapper.
#include "formats/map_document.hpp"
#include <optional>
namespace rsr::map
{
struct BspImportMeshRenderAttributes
{
    ObjectId object{};
    std::uint32_t source_mesh{}, source_sort{}, source_texture{}, vertex_lump{}, vertex_version{}, vertex_stride{},
        mesh_flags{}, vertex_base{};
    std::array<std::uint8_t, 28> mesh_record{};
    std::array<std::uint8_t, 12> sort_record{};
    std::array<std::uint8_t, 36> texture_record{};
    std::string source_material, geometry_sha256;
    // Arrays use the imported mesh's local order. Raw records preserve every
    // source byte, including unidentified fields and signed tangent references.
    std::vector<std::uint32_t> native_vertex_indices, source_triangle_ordinals;
    std::vector<std::uint8_t> native_vertex_records;
};
struct BspImportRenderAttributes
{
    std::uint32_t source_version{37}, source_revision{};
    std::uint64_t source_bytes{};
    std::string source_sha256;
    std::vector<BspImportMeshRenderAttributes> meshes;
};
struct BspImportRenderVertex
{
    std::uint32_t source_position{}, source_normal{};
    std::array<float, 2> albedo_uv{};
    std::array<std::uint8_t, 4> color{};
    // Absent for unlit records, never replaced with an invented (0,0).
    std::optional<std::array<float, 2>> lightmap_uv, lightmap_step;
    std::optional<std::array<std::int32_t, 2>> raw_tangent_refs;
};
bool decode_import_render_vertex(const BspImportMeshRenderAttributes &, std::size_t, BspImportRenderVertex &,
                                 std::string &);
std::string imported_mesh_geometry_sha256(const TerrainMesh &);
// Original compact RATTR v1: <=256MiB, <=4096 meshes, <=1M vertices/2M tris.
// Independent byte readback validates offsets/counts/raw descriptor agreement
// and the trailing SHA-256. These receipts preserve source data, not S3 parity.
bool encode_bsp_import_render_attributes(const BspImportRenderAttributes &, std::vector<std::uint8_t> &, std::string &);
bool parse_bsp_import_render_attributes(std::span<const std::uint8_t>, BspImportRenderAttributes &, std::string &);
bool validate_bsp_import_render_document(const Document &, const BspImportRenderAttributes &,
                                         std::string &); // Material path remapping allowed; geometry edits invalidate.
int run_map_bsp_render_attributes_cli(const std::vector<std::string> &);
void test_map_bsp_import_render_attributes();
}
