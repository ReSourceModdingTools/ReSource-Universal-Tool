// Original source-linked consumer regressions using the four-stream importer.
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
#include <stdexcept>
namespace rsr::map
{
void make_source_render_binding_test_fixture(Document &, std::shared_ptr<const BspImportRenderAttributes> &);
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
}
void test_map_bsp_source_render_bindings()
{
    Document document;
    std::shared_ptr<const BspImportRenderAttributes> attrs;
    make_source_render_binding_test_fixture(document, attrs);
    BspSourceRenderBindings bindings;
    std::string error;
    need(build_bsp_source_render_bindings(document, attrs, bindings, error), error);
    need(bindings.ready() && bindings.meshes_view().size() == 4 && bindings.triangles_view().size() == 4 &&
             bindings.source_attributes().get() == attrs.get() && bindings.lineage().size() == 64,
         "Render consumer lost immutable source ownership or triangle coverage");
    need(validate_bsp_source_render_bindings_document(document, bindings, error), error);
    for (std::size_t mesh = 0; mesh < document.terrains.size(); ++mesh)
    {
        const auto &source = document.terrains[mesh];
        BspBoundSourceRenderTriangle triangle;
        need(bound_bsp_source_render_triangle(bindings, source.id, 0, triangle, error), error);
        need(triangle.object == source.id && triangle.local_triangle == 0 && triangle.source_mesh == mesh &&
                 triangle.source_triangle == (mesh == 1 ? 1u : 0u) &&
                 triangle.raw_source_flags == (0x80010000u | (std::uint32_t(mesh) << 9)) &&
                 triangle.raw_mesh.size() == 28 && triangle.raw_sort.size() == 12 && triangle.raw_texture.size() == 36,
             "Render consumer lost exact mesh/native triangle/descriptor provenance");
        need(!triangle.lightmap.page_bytes_bound && triangle.lightmap.coordinates_present == (mesh < 2) &&
                 triangle.lightmap.header_index ==
                     (mesh < 2 ? std::optional<std::uint16_t>{std::uint16_t{7}} : std::nullopt) &&
                 triangle.raw_sort_cubemap == -1,
             "Render consumer invented lightmap page or cubemap readiness");
        for (unsigned j = 0; j < 3; ++j)
        {
            const auto local = source.triangles[0].indices[j];
            const auto &vertex = triangle.vertices[j];
            const auto &native = attrs->meshes[mesh];
            need(vertex.local_vertex == local && vertex.native_vertex == native.native_vertex_indices[local] &&
                     vertex.raw_record.data() ==
                         native.native_vertex_records.data() + std::size_t(local) * native.vertex_stride &&
                     vertex.raw_record.size() == native.vertex_stride,
                 "Batching association does not address the exact immutable source vertex record");
            need(vertex.attributes.albedo_uv[0] == source.vertices[local].uv[0] &&
                     vertex.attributes.color == source.vertices[local].color &&
                     bool(vertex.attributes.lightmap_uv) == (mesh < 2),
                 "Batching association changed UV/color or unlit lightmap absence");
        }
    }
    // Attribute order and project terrain order may differ after task batching.
    // Identity, not incidental vector position, determines every association.
    auto shuffled = std::make_shared<BspImportRenderAttributes>(*attrs);
    std::reverse(shuffled->meshes.begin(), shuffled->meshes.end());
    auto reordered = document;
    std::reverse(reordered.terrains.begin(), reordered.terrains.end());
    BspSourceRenderBindings stable;
    need(build_bsp_source_render_bindings(reordered, shuffled, stable, error) && stable.lineage() == bindings.lineage(),
         "Render consumer lineage depends on source/project container ordering");
    for (const auto &mesh : document.terrains)
    {
        BspBoundSourceRenderTriangle a, b;
        need(bound_bsp_source_render_triangle(bindings, mesh.id, 0, a, error) &&
                 bound_bsp_source_render_triangle(stable, mesh.id, 0, b, error) && a.source_mesh == b.source_mesh &&
                 a.source_triangle == b.source_triangle,
             error);
        for (unsigned j = 0; j < 3; ++j)
            need(a.vertices[j].native_vertex == b.vertices[j].native_vertex &&
                     std::equal(a.vertices[j].raw_record.begin(), a.vertices[j].raw_record.end(),
                                b.vertices[j].raw_record.begin()),
                 "Reordered consumer matched vertices by a batch index");
    }
    auto remapped = document;
    for (auto &mesh : remapped.terrains)
        mesh.materials[0] = "world/private/material";
    need(validate_bsp_source_render_bindings_document(remapped, bindings, error),
         "Material path remapping broke valid source vertex association");
    remapped.terrains[0].vertices[0].uv[0] += .125;
    need(!validate_bsp_source_render_bindings_document(remapped, bindings, error),
         "Stale source lightmap association survived an edited primary UV");
    const auto lineage = bindings.lineage();
    need(!build_bsp_source_render_bindings(remapped, attrs, bindings, error) && bindings.lineage() == lineage &&
             bindings.ready(),
         "Refused stale binding replaced last-good output");
    BspBoundSourceRenderTriangle sentinel;
    sentinel.object = 987;
    sentinel.source_triangle = 456;
    need(!bound_bsp_source_render_triangle(bindings, ~ObjectId{0}, 0, sentinel, error) && sentinel.object == 987 &&
             sentinel.source_triangle == 456,
         "Invalid object lookup partially replaced borrowed view");
    need(!bound_bsp_source_render_triangle(bindings, document.terrains[0].id, 999999, sentinel, error) &&
             sentinel.object == 987,
         "Invalid triangle lookup partially replaced borrowed view");
    auto corrupt = std::make_shared<BspImportRenderAttributes>(*attrs);
    corrupt->meshes[0].native_vertex_records.pop_back();
    need(!build_bsp_source_render_bindings(document, corrupt, bindings, error) && bindings.lineage() == lineage,
         "Corrupt source native record extent was admitted");
    BspSourceRenderBindingOptions options;
    options.work_budget = 1;
    need(!build_bsp_source_render_bindings(document, attrs, bindings, error, options) && bindings.lineage() == lineage,
         "Consumer work budget failure changed output");
    std::atomic_bool cancelled{true};
    options = {};
    options.cancel = &cancelled;
    need(!build_bsp_source_render_bindings(document, attrs, bindings, error, options) && bindings.lineage() == lineage,
         "Cancelled binding changed output");
    auto decal = document;
    decal.terrains[0].kind = TerrainMeshKind::Decal;
    need(!build_bsp_source_render_bindings(decal, attrs, bindings, error) && bindings.lineage() == lineage,
         "Source solid association was reused after changing mesh kind to decal");
    // The binding owns its provider even after the caller releases its handle.
    attrs.reset();
    BspBoundSourceRenderTriangle retained;
    need(bound_bsp_source_render_triangle(bindings, document.terrains[0].id, 0, retained, error) &&
             retained.vertices[0].raw_record.size() == 36,
         "Borrowed native records lost their immutable owner");
}
}
