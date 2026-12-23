// Original source-to-editor triangle association. Preserves opaque source data.
#include "modules/ReBuild/map_bsp_source_render_bindings.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include "foundation/map_import_budget.hpp"
#include <algorithm>
#include <bit>
#include <fstream>
#include <iostream>
#include <unordered_map>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void cancel(const BspSourceRenderBindingOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Source render binding cancelled");
}
std::int16_t signed_short(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated source render sort field");
    return std::bit_cast<std::int16_t>(std::uint16_t(std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8));
}
void integer(std::vector<std::uint8_t> &b, std::uint64_t value, unsigned width = 4)
{
    for (unsigned n = 0; n < width; ++n)
        b.push_back(std::uint8_t(value >> (n * 8)));
}
void text(std::vector<std::uint8_t> &b, std::string_view value)
{
    integer(b, value.size());
    b.insert(b.end(), value.begin(), value.end());
}
}
bool build_bsp_source_render_bindings(const Document &document, std::shared_ptr<const BspImportRenderAttributes> source,
                                      BspSourceRenderBindings &output, std::string &error,
                                      BspSourceRenderBindingOptions o)
{
    error.clear();
    try
    {
        need(o.memory_budget >= mib, "Invalid source render binding resource budget");
        cancel(o);
        need(bool(source), "Source render binding requires parsed immutable .rattrs ownership");
        need(!source->meshes.empty() && source->meshes.size() <= MapImportBudgets{}.meshes,
             "Source render binding mesh count outside profile");
        std::size_t vertices = 0, triangles = 0, material_bytes = 0, max_digest = 0;
        for (const auto &m : source->meshes)
        {
            need(m.native_vertex_indices.size() <= MapImportBudgets{}.vertices - vertices &&
                     m.source_triangle_ordinals.size() <= MapImportBudgets{}.triangles - triangles,
                 "Source render binding geometry/material admission exceeded");
            vertices += m.native_vertex_indices.size();
            triangles += m.source_triangle_ordinals.size();
            material_bytes += m.source_material.size();
            max_digest = 1024 * 1024 + 68;
        }
        if (o.work_budget)
            need(vertices <= o.work_budget && triangles <= o.work_budget / 3, "Excessive source render work");
        const auto work = vertices + triangles * 3 + source->meshes.size();
        if (o.work_budget)
            need(work <= o.work_budget, "Source render binding work budget exceeded");
        const auto retained = source->meshes.size() * sizeof(BspSourceRenderMeshBinding) +
                              triangles * sizeof(BspSourceRenderTriangleBinding) + 4096;
        const auto receipt = vertices * 4 + triangles * 4 + source->meshes.size() * 384 + material_bytes + 4096;
        need(retained <= o.memory_budget && receipt <= o.memory_budget - retained &&
                 max_digest <= ((o.memory_budget - retained - receipt) / 2),
             "Source render binding staging/digest memory admission exceeded");
        if (!validate_bsp_import_render_document(document, *source, error))
            return false;
        cancel(o);
        std::unordered_map<ObjectId, const TerrainMesh *> meshes;
        meshes.reserve(document.terrains.size());
        for (const auto &m : document.terrains)
            need(meshes.emplace(m.id, &m).second, "Duplicate source-render project object identity");
        std::vector<std::uint32_t> order;
        order.reserve(source->meshes.size());
        for (std::size_t i = 0; i < source->meshes.size(); ++i)
            order.push_back(std::uint32_t(i));
        std::sort(order.begin(), order.end(),
                  [&](auto a, auto b) { return source->meshes[a].object < source->meshes[b].object; });
        BspSourceRenderBindings out;
        out.attributes = source;
        out.meshes.reserve(order.size());
        out.triangles.reserve(triangles);
        out.retained_bytes = retained;
        out.work_units = work;
        std::vector<std::uint8_t> lineage;
        lineage.reserve(receipt);
        text(lineage, source->source_sha256);
        integer(lineage, source->source_version);
        integer(lineage, source->source_revision);
        integer(lineage, source->source_bytes, 8);
        for (auto index : order)
        {
            cancel(o);
            const auto &m = source->meshes[index];
            const auto *mesh = meshes.at(m.object);
            BspSourceRenderMeshBinding binding;
            binding.object = m.object;
            binding.attribute_mesh = index;
            binding.first_triangle = out.triangles.size();
            binding.triangle_count = mesh->triangles.size();
            binding.lightmap.coordinates_present = m.vertex_lump == 72 || m.vertex_lump == 73;
            binding.lightmap.raw_header_index = signed_short(m.sort_record, 2);
            if (binding.lightmap.raw_header_index >= 0)
                binding.lightmap.header_index = std::uint16_t(binding.lightmap.raw_header_index);
            binding.raw_sort_cubemap = signed_short(m.sort_record, 4);
            const auto binding_index = std::uint32_t(out.meshes.size());
            out.meshes.push_back(binding);
            integer(lineage, m.object, 8);
            for (auto value : {m.source_mesh, m.source_sort, m.source_texture, m.vertex_lump, m.vertex_version,
                               m.vertex_stride, m.mesh_flags, m.vertex_base})
                integer(lineage, value);
            text(lineage, m.source_material);
            text(lineage, m.geometry_sha256);
            lineage.insert(lineage.end(), m.mesh_record.begin(), m.mesh_record.end());
            lineage.insert(lineage.end(), m.sort_record.begin(), m.sort_record.end());
            lineage.insert(lineage.end(), m.texture_record.begin(), m.texture_record.end());
            text(lineage, sha256_hex(m.native_vertex_records));
            integer(lineage, m.native_vertex_indices.size());
            for (auto native : m.native_vertex_indices)
                integer(lineage, native);
            integer(lineage, m.source_triangle_ordinals.size());
            for (auto native : m.source_triangle_ordinals)
                integer(lineage, native);
            for (std::size_t t = 0; t < mesh->triangles.size(); ++t)
            {
                if ((t & 1023) == 0)
                    cancel(o);
                const auto &triangle = mesh->triangles[t];
                for (auto vertex : triangle.indices)
                    need(vertex < m.native_vertex_indices.size(),
                         "Source render triangle local vertex outside preserved stream");
                out.triangles.push_back(
                    {binding_index, std::uint32_t(t), m.source_triangle_ordinals[t], triangle.indices});
            }
        }
        need(lineage.size() <= receipt, "Source render lineage staging exceeded admitted extent");
        out.lineage_sha256 = sha256_hex(lineage);
        cancel(o);
        out.structural_ready = true;
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_bsp_source_render_bindings_document(const Document &document, const BspSourceRenderBindings &bindings,
                                                  std::string &error)
{
    error.clear();
    try
    {
        need(bindings.structural_ready && bool(bindings.attributes), "No validated source-render binding is available");
        return validate_bsp_import_render_document(document, *bindings.attributes, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool bound_bsp_source_render_triangle(const BspSourceRenderBindings &binding, ObjectId object,
                                      std::size_t local_triangle, BspBoundSourceRenderTriangle &output,
                                      std::string &error)
{
    error.clear();
    try
    {
        need(binding.structural_ready && bool(binding.attributes),
             "Source-render triangle lookup requires a validated immutable binding");
        const auto found = std::lower_bound(binding.meshes.begin(), binding.meshes.end(), object,
                                            [](const auto &mesh, ObjectId id) { return mesh.object < id; });
        need(found != binding.meshes.end() && found->object == object && local_triangle < found->triangle_count,
             "Source-render object/local-triangle lookup outside binding");
        need(found->first_triangle <= binding.triangles.size() &&
                 local_triangle < binding.triangles.size() - found->first_triangle &&
                 found->attribute_mesh < binding.attributes->meshes.size(),
             "Source-render binding span is corrupt");
        const auto &t = binding.triangles[found->first_triangle + local_triangle];
        need(t.mesh_binding == std::size_t(found - binding.meshes.begin()) && t.local_triangle == local_triangle,
             "Source-render triangle association is corrupt");
        const auto &mesh = binding.attributes->meshes[found->attribute_mesh];
        need(mesh.object == object && local_triangle < mesh.source_triangle_ordinals.size() &&
                 t.source_triangle == mesh.source_triangle_ordinals[local_triangle],
             "Source-render attribute owner/triangle differs from binding object");
        BspBoundSourceRenderTriangle out;
        out.object = object;
        out.local_triangle = std::uint32_t(local_triangle);
        out.source_mesh = mesh.source_mesh;
        out.source_triangle = t.source_triangle;
        out.raw_source_flags = mesh.mesh_flags;
        out.lightmap = found->lightmap;
        out.raw_sort_cubemap = found->raw_sort_cubemap;
        out.raw_mesh = mesh.mesh_record;
        out.raw_sort = mesh.sort_record;
        out.raw_texture = mesh.texture_record;
        for (unsigned j = 0; j < 3; ++j)
        {
            const auto local = t.local_vertices[j];
            need(local < mesh.native_vertex_indices.size(), "Source-render vertex association outside immutable owner");
            auto &v = out.vertices[j];
            v.local_vertex = local;
            v.native_vertex = mesh.native_vertex_indices[local];
            if (!decode_import_render_vertex(mesh, local, v.attributes, error))
                return false;
            v.raw_record = std::span<const std::uint8_t>(mesh.native_vertex_records)
                               .subspan(std::size_t(local) * mesh.vertex_stride, mesh.vertex_stride);
        }
        output = out;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_bsp_source_render_bindings_cli(const std::vector<std::string> &args)
{
    need(args.size() == 3 && args[0] == "map-bsp-render-bindings",
         "Usage: map-bsp-render-bindings INPUT.rmap INPUT.rattrs");
    const auto project_storage = file_view(path_utf8(args[1]));
    const auto project_bytes = project_storage->span();
    const auto sidecar_storage = file_view(path_utf8(args[2]));
    const auto sidecar_bytes = sidecar_storage->span();
    Document document;
    std::string error;
    need(!project_bytes.empty(), "Source-render project is empty");
    if (!parse_project(std::string_view(reinterpret_cast<const char *>(project_bytes.data()), project_bytes.size()),
                       document, error))
        throw Error(error);
    auto attributes = std::make_shared<BspImportRenderAttributes>();
    if (!parse_bsp_import_render_attributes(sidecar_bytes, *attributes, error))
        throw Error(error);
    BspSourceRenderBindings bindings;
    if (!build_bsp_source_render_bindings(document, attributes, bindings, error))
        throw Error(error);
    std::size_t with_coordinates = 0, with_header = 0, unlit = 0;
    for (const auto &mesh : bindings.meshes)
    {
        if (mesh.lightmap.coordinates_present)
            with_coordinates += mesh.triangle_count;
        else
            unlit += mesh.triangle_count;
        if (mesh.lightmap.header_index)
            with_header += mesh.triangle_count;
    }
    std::cout << "{\"schema\":\"resource-source-render-bindings-v1\",\"source_sha256\":"
              << json_string(attributes->source_sha256)
              << ",\"project_sha256\":" << json_string(sha256_hex(project_bytes))
              << ",\"sidecar_sha256\":" << json_string(sha256_hex(sidecar_bytes))
              << ",\"lineage_sha256\":" << json_string(bindings.lineage_sha256)
              << ",\"meshes\":" << bindings.meshes.size() << ",\"triangles\":" << bindings.triangles.size()
              << ",\"triangles_with_lightmap_coordinates\":" << with_coordinates
              << ",\"triangles_with_recorded_page_header\":" << with_header << ",\"unlit_triangles\":" << unlit
              << ",\"source_page_bytes_bound\":false,\"target_ready\":false,\"engine_ready\":false}\n";
    return 0;
}
}
