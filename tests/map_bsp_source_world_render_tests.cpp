// Original analysis-only source world fixture; no engine or converter launch.
#include "modules/ReBuild/map_bsp_source_mesh.hpp"
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "modules/ReBuild/map_source_scene_assembly.hpp"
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
void test_map_source_world_render_analysis()
{
    Document document;
    std::shared_ptr<const BspImportRenderAttributes> attrs;
    make_source_render_binding_test_fixture(document, attrs);
    BspSourceRenderBindings bindings;
    std::string error;
    need(build_bsp_source_render_bindings(document, attrs, bindings, error), error);
    SourceWorldRenderAdmission admission;
    admission.source_sha256 = attrs->source_sha256;
    admission.material_receipt_sha256 = std::string(64, 'a');
    admission.private_receipt_sha256 = std::string(64, 'b');
    admission.providers_verified = true;
    for (const auto &mesh : attrs->meshes)
        admission.materials.push_back(
            {mesh.source_material, "test/private/material_" + std::to_string(mesh.source_mesh) + "_wldc"});
    need(!compile_scene(document).success, "Analysis assembly removed the ordinary imported-source compile guard");
    bsp::Container target;
    bsp::GeometryInfo geometry;
    SourceWorldRenderInfo info;
    need(assemble_source_world_render_analysis(document, bindings, admission, target, geometry, info, error), error);
    need(info.structural_ready && !info.engine_ready && !info.collision_emitted && !info.lighting_preserved &&
             info.triangles == 4 && info.compared_vertices == 12 && info.materials == 4 &&
             geometry.profile == "s3-source-linked-unlit20-analysis-only",
         "Source target assembly omitted geometry/material coverage or overclaimed readiness");
    need(target.lumps[0x47].bytes.size() == 12 * 20 && target.lumps[3].bytes.size() == 12 * 12 &&
             target.lumps[30].bytes.size() == 12 * 12 && target.lumps[18].bytes.empty() &&
             target.lumps[19].bytes.empty() && target.lumps[0x53].bytes.empty(),
         "Source target assembly changed its explicit geometry-only native20 profile");
    std::vector<std::uint8_t> bytes;
    need(bsp::encode_container(target, bytes, error), error);
    bsp::Container decoded;
    need(bsp::parse_container(bytes, decoded, error), error);
    SourceWorldRenderInfo checked;
    need(validate_source_world_render_analysis(document, bindings, admission, decoded, checked, error) &&
             checked.compared_vertices == 12,
         error);
    auto u16 = [](const auto &data, std::size_t offset) {
        return std::uint16_t(data[offset]) | std::uint16_t(data[offset + 1]) << 8;
    };
    auto u32 = [&](const auto &data, std::size_t offset) {
        return std::uint32_t(u16(data, offset)) | std::uint32_t(u16(data, offset + 2)) << 16;
    };
    // Same-material objects on opposite sides of a map must remain separately
    // cullable when requested. Default authored batching remains unchanged.
    CompileResult separated;
    separated.success = true;
    separated.materials.push_back({"test/shared", 64, 64});
    for (unsigned object = 0; object < 2; ++object)
        for (unsigned t = 0; t < 2; ++t)
        {
            CompileTriangle triangle;
            triangle.object = ObjectId(object + 10);
            triangle.material = 0;
            const double x = object * 20000.0, y = t * 4.0;
            triangle.vertices = {CompileVertex{{x, y, 0}, {0, 0, 1}, {0, 0}, {10, 20, 30, 40}},
                                 CompileVertex{{x + 2, y, 0}, {0, 0, 1}, {1, 0}, {50, 60, 70, 80}},
                                 CompileVertex{{x, y + 2, 0}, {0, 0, 1}, {0, 1}, {90, 100, 110, 120}}};
            separated.world_triangles.push_back(triangle);
        }
    bsp::GeometryOptions separate_options;
    separate_options.emit_collision = false;
    bsp::Container merged, separate;
    bsp::GeometryInfo merged_info, separate_info;
    need(bsp::emit_geometry(separated, merged, merged_info, error, separate_options), error);
    separate_options.preserve_object_boundaries = true;
    need(bsp::emit_geometry(separated, separate, separate_info, error, separate_options), error);
    need(merged_info.meshes.size() == 1 && separate_info.meshes.size() == 2 &&
             separate_info.meshes[0].triangle_count == 2 && separate_info.meshes[1].first_triangle == 2 &&
             separate_info.meshes[1].triangle_count == 2,
         "Opt-in stable object runs did not retain independent culling spans");
    need(separate_info.meshes[0].bounds.maximum.x == 2 && separate_info.meshes[1].bounds.minimum.x == 20000,
         "Object boundary preservation retained oversized merged mesh bounds");
    for (unsigned lump : {3u, 30u, 71u})
        need(merged.lumps[lump].bytes == separate.lumps[lump].bytes,
             "Object boundary splitting reordered positions/normals/UVs/RGBA or vertex ownership");
    need(u16(separate.lumps[79].bytes, 12) == 0 && u32(separate.lumps[82].bytes, 20) == 6,
         "Object split failed to reset local draw indices or preserve global material-sort vertex base");
    separate_options.max_render_triangles_per_mesh = 1;
    need(bsp::emit_geometry(separated, separate, separate_info, error, separate_options) &&
             separate_info.meshes.size() == 4,
         "Object preservation bypassed the independent native per-mesh triangle cap");
    auto shared_material = admission;
    for (auto &row : shared_material.materials)
        row.runtime_material = "test/private/shared_wldc";
    bsp::Container shared_target;
    bsp::GeometryInfo shared_geometry;
    SourceWorldRenderInfo shared_info;
    need(assemble_source_world_render_analysis(document, bindings, shared_material, shared_target, shared_geometry,
                                               shared_info, error),
         error);
    need(shared_info.materials == 1 && shared_geometry.meshes.size() == 4 && shared_info.compared_vertices == 12,
         "Source analysis merged independent source objects after material aliasing");
    // The batch merge folds the 4 one-triangle meshes into 1 sort whose +6 is their vertex count minus 1, and
    // follows every odd mesh with 3 repeats of its last index.
    need(bsp::source_mesh_cubemap(62) == 62 && bsp::source_mesh_cubemap(63) == 255 &&
             bsp::source_mesh_cubemap(255) == 255,
         "Source mesh cubemap byte is not limited to the rows S3 can address");
    auto batched = shared_target;
    const auto batches = merge_render_batches(batched);
    const auto &batched_meshes = batched.lumps[80].bytes;
    const auto &batched_indices = batched.lumps[79].bytes;
    need(batches.sorts_before == 4 && batches.sorts_after == 1 && batched.lumps[82].bytes.size() == 12 &&
             u16(batched.lumps[82].bytes, 6) == 11 && u32(batched.lumps[82].bytes, 8) == 0 &&
             batched_indices.size() == 4 * 6 * 2,
         "Meshes of one material did not share a sort with padded indices");
    for (std::size_t m = 0; m < 4; ++m)
    {
        need(u32(batched_meshes, m * 28) == m * 6 && u16(batched_meshes, m * 28 + 6) == m * 3,
             "Batched mesh lost its index start or first vertex");
        for (std::size_t k = 3; k < 6; ++k)
            need(u16(batched_indices, (m * 6 + k) * 2) == u16(batched_indices, (m * 6 + 2) * 2),
                 "Odd mesh padding does not repeat its last index");
    }
    bsp::GeometryInfo batched_info;
    need(inspect_source_scene_render_geometry(batched, batched_info, error) && batched_info.meshes.size() == 4, error);
    auto repeated = batched;
    merge_render_batches(repeated);
    need(repeated.lumps[79].bytes == batched_indices && repeated.lumps[80].bytes == batched_meshes &&
             repeated.lumps[82].bytes == batched.lumps[82].bytes,
         "Merging merged batches again changed them");
    // A state that comes back after another one gets a new sort row, so sort ids never fall along the mesh rows.
    auto returning = shared_target;
    returning.lumps[82].bytes[u16(returning.lumps[80].bytes, 28 + 22) * 12 + 2] ^= 1;
    need(merge_render_batches(returning).sorts_after == 3, "A returning state did not get its own sort row");
    const auto &returning_meshes = returning.lumps[80].bytes;
    const auto &returning_sorts = returning.lumps[82].bytes;
    need(u16(returning_meshes, 22) == 0 && u16(returning_meshes, 28 + 22) == 1 &&
             u16(returning_meshes, 2 * 28 + 22) == 2 && u16(returning_meshes, 3 * 28 + 22) == 2 &&
             u16(returning_sorts, 2) == u16(returning_sorts, 2 * 12 + 2) &&
             u16(returning_sorts, 2) != u16(returning_sorts, 12 + 2) && u16(returning_sorts, 6) == 2 &&
             u16(returning_sorts, 12 + 6) == 2 && u16(returning_sorts, 2 * 12 + 6) == 5,
         "Material sorts do not follow the mesh rows");
    auto bad_padding = batched;
    bad_padding.lumps[79].bytes[3 * 2] ^= 1;
    need(!inspect_source_scene_render_geometry(bad_padding, batched_info, error),
         "Scene check admitted padding that is not a repeat of the last index");
    auto corrupt = decoded;
    corrupt.lumps[0x47].bytes[8] ^= 1;
    checked.compared_vertices = 999;
    need(!validate_source_world_render_analysis(document, bindings, admission, corrupt, checked, error) &&
             checked.compared_vertices == 999,
         "Independent source comparison admitted a changed primary UV or replaced previous receipt");
    corrupt = decoded;
    corrupt.lumps[3].bytes[0] ^= 1;
    need(!validate_source_world_render_analysis(document, bindings, admission, corrupt, checked, error),
         "Independent source comparison admitted changed positions");
    corrupt = decoded;
    corrupt.lumps[0x47].bytes[16] ^= 1;
    need(!validate_source_world_render_analysis(document, bindings, admission, corrupt, checked, error),
         "Independent source comparison admitted changed RGBA");
    corrupt = decoded;
    corrupt.lumps[79].bytes[2] ^= 1;
    need(!validate_source_world_render_analysis(document, bindings, admission, corrupt, checked, error),
         "Independent source comparison admitted changed draw winding");
    const auto original_bytes = bytes;
    auto refused = admission;
    refused.providers_verified = false;
    info.triangles = 777;
    need(!assemble_source_world_render_analysis(document, bindings, refused, target, geometry, info, error) &&
             info.triangles == 777,
         "Unverified material providers were admitted or replaced last-good receipt");
    need(bsp::encode_container(target, bytes, error) && bytes == original_bytes,
         "Refused target assembly replaced last-good native container");
    refused = admission;
    refused.materials.pop_back();
    need(!assemble_source_world_render_analysis(document, bindings, refused, target, geometry, info, error),
         "Source target assembly substituted a fallback material for a missing binding");
    auto stale = document;
    stale.terrains[0].vertices[0].position.x += 1;
    need(!assemble_source_world_render_analysis(stale, bindings, admission, target, geometry, info, error),
         "Source target assembly admitted stale geometry");
    std::atomic_bool cancelled{true};
    SourceWorldRenderOptions options;
    options.cancel = &cancelled;
    need(!assemble_source_world_render_analysis(document, bindings, admission, target, geometry, info, error, options),
         "Cancelled target assembly published geometry");
}
}
