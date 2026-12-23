#pragma once
// Original source render association for target batching; no target flags set.
#include "modules/ReBuild/map_bsp_import_render.hpp"
#include <atomic>
#include <memory>
namespace rsr::map
{
struct BspSourceLightmapAssociation
{
    std::int16_t raw_header_index{-1};
    std::optional<std::uint16_t> header_index;
    bool coordinates_present{}, page_bytes_bound{};
};
struct BspSourceRenderMeshBinding
{
    ObjectId object{};
    std::uint32_t attribute_mesh{};
    std::size_t first_triangle{}, triangle_count{};
    BspSourceLightmapAssociation lightmap;
    std::int16_t raw_sort_cubemap{-1};
};
struct BspSourceRenderTriangleBinding
{
    std::uint32_t mesh_binding{}, local_triangle{}, source_triangle{};
    std::array<std::uint32_t, 3> local_vertices{}; // Editable CCW order, not source CW.
};
struct BspSourceRenderBindingOptions;
struct BspBoundSourceRenderTriangle;
class BspSourceRenderBindings
{
    friend bool build_bsp_source_render_bindings(const Document &, std::shared_ptr<const BspImportRenderAttributes>,
                                                 BspSourceRenderBindings &, std::string &,
                                                 BspSourceRenderBindingOptions);
    friend bool validate_bsp_source_render_bindings_document(const Document &, const BspSourceRenderBindings &,
                                                             std::string &);
    friend bool bound_bsp_source_render_triangle(const BspSourceRenderBindings &, ObjectId, std::size_t,
                                                 BspBoundSourceRenderTriangle &, std::string &);
    friend int run_map_bsp_source_render_bindings_cli(const std::vector<std::string> &);

  public:
    BspSourceRenderBindings() = default;
    std::span<const BspSourceRenderMeshBinding> meshes_view() const { return meshes; }
    std::span<const BspSourceRenderTriangleBinding> triangles_view() const { return triangles; }
    std::shared_ptr<const BspImportRenderAttributes> source_attributes() const { return attributes; }
    const std::string &lineage() const { return lineage_sha256; }
    bool ready() const { return structural_ready; }
    std::size_t retained_storage() const { return retained_bytes; }

  private:
    std::shared_ptr<const BspImportRenderAttributes> attributes;
    std::vector<BspSourceRenderMeshBinding> meshes; // sorted by object identity
    std::vector<BspSourceRenderTriangleBinding> triangles;
    std::string lineage_sha256;
    std::size_t retained_bytes{}, work_units{};
    bool structural_ready{}, target_ready{};
};
struct BspSourceRenderBindingOptions
{
    std::size_t memory_budget{SIZE_MAX}, work_budget{}; // work 0: no cap
    const std::atomic_bool *cancel{};
};
struct BspBoundSourceRenderVertex
{
    std::uint32_t local_vertex{}, native_vertex{};
    BspImportRenderVertex attributes;
    std::span<const std::uint8_t> raw_record;
};
struct BspBoundSourceRenderTriangle
{
    ObjectId object{};
    std::uint32_t local_triangle{}, source_mesh{}, source_triangle{}, raw_source_flags{};
    BspSourceLightmapAssociation lightmap;
    std::int16_t raw_sort_cubemap{-1};
    std::array<BspBoundSourceRenderVertex, 3> vertices;
    std::span<const std::uint8_t> raw_mesh, raw_sort, raw_texture;
};
// Binding is atomic and only admitted after .rattrs source/geometry validation.
// Existing source attributes are shared immutably, not copied per triangle.
bool build_bsp_source_render_bindings(const Document &, std::shared_ptr<const BspImportRenderAttributes>,
                                      BspSourceRenderBindings &, std::string &,
                                      BspSourceRenderBindingOptions options = {});
// Recheck immediately before a batch from a potentially edited document.
bool validate_bsp_source_render_bindings_document(const Document &, const BspSourceRenderBindings &, std::string &);
// All output spans are borrowed from binding.attributes. Keep the immutable
// binding/owner alive through consumption. No file read or validation per frame.
bool bound_bsp_source_render_triangle(const BspSourceRenderBindings &, ObjectId, std::size_t local_triangle,
                                      BspBoundSourceRenderTriangle &, std::string &);
int run_map_bsp_source_render_bindings_cli(const std::vector<std::string> &);
void test_map_bsp_source_render_bindings();
}
