// Original importer. Format facts cross-checked against the retained bsp_tool
// Titanfall2/Respawn schema (snake-biscuits and contributors); no code copied.
#include "modules/ReBuild/map_bsp_import.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_entity_io_descriptor.hpp"
#include "foundation/map_import_budget.hpp"
#include "modules/ReBuild/map_bsp_header_format.hpp"
#include "formats/map_project_io.hpp"
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <charconv>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <unordered_map>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
namespace rsr::map
{
namespace
{
using Data = std::span<const std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated BSP integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated BSP short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
double f32(Data b, std::size_t p)
{
    auto n = std::bit_cast<float>(u32(b, p));
    need(std::isfinite(n), "Nonfinite BSP attribute");
    return n;
}
Vec3 point(Data b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
std::size_t records(Data b, std::size_t stride, std::size_t cap)
{
    need(b.size() % stride == 0 && b.size() / stride <= cap, "BSP record stride/count exceeds import profile");
    return b.size() / stride;
}
std::string name_at(Data b, std::size_t p)
{
    need(p < b.size(), "Material string offset outside table");
    auto e = std::find(b.begin() + p, b.end(), 0);
    need(e != b.end() && std::size_t(e - (b.begin() + p)) <= 4096, "Material string is unterminated or excessive");
    std::string s(b.begin() + p, e);
    for (auto &c : s)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    need(!s.empty() && s.find_first_of(" \t\r\n\"{}()[]") == s.npos, "Unsafe imported material name");
    return s;
}
}
bool import_titanfall2_bsp(Data source, Document &output, BspImportReport &report, std::string &error,
                           BspImportRenderAttributes *render_attributes)
{
    error.clear();
    try
    {
        const MapImportBudgets limits;
        need(source.size() >= bsp37_header_bytes() && source.size() <= 0x7fffffffu && source.size() <= limits.bytes,
             "BSP input exceeds configured byte budget");
        need(u32(source, 0) == 0x50534272 && u32(source, 4) == 37 && u32(source, 12) == 127,
             "Import requires Titanfall2 internal rBSP37 with 128 descriptors");
        std::array<Data, 128> lumps;
        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        for (unsigned i = 0; i < 128; ++i)
        {
            auto p = 16 + i * 16;
            std::size_t start = u32(source, p), bytes = u32(source, p + 4);
            need(!u32(source, p + 12), "Compressed/external BSP lumps are not admitted by this import profile");
            need(start <= source.size() && bytes <= source.size() - start, "BSP lump exceeds internal input");
            if (bytes)
            {
                need(start >= bsp37_header_bytes(), "BSP lump overlaps header");
                ranges.emplace_back(start, start + bytes);
            }
            lumps[i] = source.subspan(start, bytes);
        }
        std::sort(ranges.begin(), ranges.end());
        for (std::size_t i = 1; i < ranges.size(); ++i)
            need(ranges[i - 1].second <= ranges[i].first, "Overlapping BSP lumps");
        // Only versions whose selected record layouts are understood are admitted.
        for (unsigned i : {0u, 3u, 14u, 30u, 43u, 44u, 71u, 74u, 79u, 80u, 82u})
            need(u32(source, 16 + i * 16 + 8) == 0, "Unsupported BSP import record version");
        need(u32(source, 16 + 2 * 16 + 8) == 1 && u32(source, 16 + 73 * 16 + 8) == 1,
             "Unsupported texture or lit-bump record version");
        const auto positions = records(lumps[3], 12, limits.vertices),
                   normals = records(lumps[30], 12, limits.vertices), meshes = records(lumps[80], 28, limits.meshes),
                   sorts = records(lumps[82], 12, 65536), textures = records(lumps[2], 36, 65536),
                   strings = records(lumps[44], 4, 65536),
                   indices = records(lumps[79], 2, limits.triangles <= SIZE_MAX / 3 ? limits.triangles * 3 : SIZE_MAX);
        records(lumps[14], 32, lumps[14].size() / 32);
        need(!lumps[14].empty(), "Missing BSP world model");
        auto first = u32(lumps[14], 24), count = u32(lumps[14], 28);
        need(first <= meshes && count <= meshes - first && count && count <= limits.meshes,
             "World mesh interval exceeds editor import profile");
        for (unsigned lump = 0; lump < lumps.size(); ++lump)
            if (const auto stride = bsp37_vertex_stride(lump))
                records(lumps[lump], stride, limits.vertices);
        Document next;
        auto entities = lumps[0];
        if (!entities.empty() && entities.back() == 0)
            entities = entities.first(entities.size() - 1);
        std::string text;
        text.reserve(entities.size() * 2);
        for (auto c : entities)
        {
            need(c != 0, "Embedded NUL in BSP entity text");
            if (c == '\\')
                text += '\\';
            text += char(c);
        }
        if (!parse(text, next, error))
            return false;
        BspImportReport result;
        result.version = 37;
        result.revision = u32(source, 8);
        result.source_bytes = source.size();
        result.source_sha256 = sha256_hex(source);
        result.omitted_submodel_meshes = meshes - count;
        result.entities = next.entities.size();
        BspImportRenderAttributes attributes;
        if (render_attributes)
        {
            attributes.source_version = result.version;
            attributes.source_revision = result.revision;
            attributes.source_bytes = result.source_bytes;
            attributes.source_sha256 = result.source_sha256;
            attributes.meshes.reserve(count);
        }
        std::size_t admitted_vertices = 0, admitted_triangles = 0;
        // Reserve source-derived upper bounds before any per-mesh output allocation.
        for (std::size_t m = first; m < std::size_t(first) + count; ++m)
        {
            auto p = m * 28, sp = std::size_t(u16(lumps[80], p + 22)) * 12;
            need(sp / 12 < sorts, "Mesh sort index outside table");
            auto start = u32(lumps[80], p);
            std::size_t n = u16(lumps[80], p + 4);
            need(start <= indices && n * 3 <= indices - start, "Mesh index interval outside table");
            need(n <= limits.triangles - admitted_triangles, "Imported triangles exceed configured budget");
            admitted_triangles += n;
        }
        next.terrains.reserve(count);
        for (std::size_t m = first; m < std::size_t(first) + count; ++m)
        {
            auto p = m * 28;
            const auto nt = u16(lumps[80], p + 4);
            if (!nt)
                continue;
            const auto flags = u32(lumps[80], p + 24),
                       type = (flags & bsp37_vertex_lumps().type_mask) >> bsp37_vertex_lumps().type_shift;
            const auto *vertex_lump = bsp37_vertex_lumps().for_type(type);
            need(vertex_lump != nullptr, "BSP mesh uses an unknown vertex type");
            const auto stream = lumps[vertex_lump->id];
            const auto stride = vertex_lump->stride, sp = std::size_t(u16(lumps[80], p + 22)) * 12;
            const auto base = u32(lumps[82], sp + 8);
            const auto texture = u16(lumps[82], sp);
            need(texture < textures, "Mesh texture index outside table");
            auto string = u32(lumps[2], std::size_t(texture) * 36 + 12);
            need(string < strings, "Texture string index outside table");
            TerrainMesh mesh;
            mesh.id = next.next_id++;
            mesh.materials.push_back(name_at(lumps[43], u32(lumps[44], std::size_t(string) * 4)));
            std::unordered_map<std::uint32_t, std::uint32_t> remap;
            remap.reserve(std::min<std::size_t>(std::size_t(nt) * 3, 65536));
            mesh.triangles.reserve(nt);
            BspImportMeshRenderAttributes preserved;
            if (render_attributes)
            {
                preserved.object = mesh.id;
                preserved.source_mesh = std::uint32_t(m);
                preserved.source_sort = std::uint32_t(sp / 12);
                preserved.source_texture = texture;
                preserved.vertex_lump = vertex_lump->id;
                preserved.vertex_version = u32(source, 16 + vertex_lump->id * 16 + 8);
                preserved.vertex_stride = std::uint32_t(stride);
                preserved.mesh_flags = flags;
                preserved.vertex_base = base;
                preserved.source_material = mesh.materials[0];
                std::copy_n(lumps[80].begin() + p, 28, preserved.mesh_record.begin());
                std::copy_n(lumps[82].begin() + sp, 12, preserved.sort_record.begin());
                std::copy_n(lumps[2].begin() + std::size_t(texture) * 36, 36, preserved.texture_record.begin());
                preserved.source_triangle_ordinals.reserve(nt);
            }
            auto vertex = [&](std::uint32_t relative) {
                need(relative <= UINT32_MAX - base, "Native vertex index overflow");
                auto index = relative + base;
                auto found = remap.find(index);
                if (found != remap.end())
                    return found->second;
                need(index < stream.size() / stride, "Native mesh vertex index outside stream");
                need(admitted_vertices < limits.vertices, "Imported vertices exceed configured budget");
                auto at = std::size_t(index) * stride;
                auto pi = u32(stream, at), ni = u32(stream, at + 4);
                need(pi < positions && ni < normals, "Native position or normal index outside table");
                auto pos = point(lumps[3], std::size_t(pi) * 12), normal = point(lumps[30], std::size_t(ni) * 12);
                need(length(normal) > 1e-10, "Imported native vertex has zero normal");
                TerrainVertex v;
                v.position = {pos.x, pos.y, pos.z};
                v.normal = {normal.x, normal.y, normal.z};
                v.uv = {f32(stream, at + 8), f32(stream, at + 12)};
                std::copy_n(stream.begin() + at + 16, 4, v.color.begin());
                auto local = std::uint32_t(mesh.vertices.size());
                mesh.vertices.push_back(v);
                remap.emplace(index, local);
                if (render_attributes)
                {
                    preserved.native_vertex_indices.push_back(index);
                    preserved.native_vertex_records.insert(preserved.native_vertex_records.end(), stream.begin() + at,
                                                           stream.begin() + at + stride);
                }
                ++admitted_vertices;
                return local;
            };
            const auto start = u32(lumps[80], p);
            for (std::size_t t = 0; t < nt; ++t)
            {
                TerrainTriangle tri;
                for (unsigned k = 0; k < 3; ++k)
                    tri.indices[k] = vertex(u16(lumps[79], (std::size_t(start) + t * 3 + k) * 2));
                auto get = [&](unsigned k) {
                    auto v = mesh.vertices[tri.indices[k]].position;
                    return Vec3{v.x, v.y, v.z};
                };
                if (length(cross(get(1) - get(0), get(2) - get(0))) <= 1e-10)
                {
                    ++result.degenerate_triangles;
                    continue;
                }
                // Respawn mesh indices are clockwise; native editable surfaces are CCW.
                std::swap(tri.indices[1], tri.indices[2]);
                mesh.triangles.push_back(tri);
                if (render_attributes)
                    preserved.source_triangle_ordinals.push_back(std::uint32_t(t));
            }
            if (mesh.triangles.empty())
                continue;
            if (!validate_terrain(mesh, error))
                return false;
            result.vertices += mesh.vertices.size();
            result.triangles += mesh.triangles.size();
            if (render_attributes)
            {
                preserved.geometry_sha256 = imported_mesh_geometry_sha256(mesh);
                attributes.meshes.push_back(std::move(preserved));
            }
            next.terrains.push_back(std::move(mesh));
        }
        need(!next.terrains.empty(), "BSP has no recoverable world render triangles");
        result.meshes = next.terrains.size();
        next.entities.front().set_property("_resource_import_profile", "titanfall2-render-recovery");
        next.entities.front().set_property("_resource_import_recovered_render", "1");
        if (std::any_of(next.terrains.begin(), next.terrains.end(), [](const auto &mesh) {
                return std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                                   [](const auto &v) { return v.color != TerrainVertex{}.color; });
            }))
            next.entities.front().set_property("_resource_import_vertex_tint", "1");
        next.entities.front().set_property("_resource_import_sha256", result.source_sha256);
        result.warnings = {
            "Recovered compiled world surfaces as editable indexed meshes; original brush construction and source "
            "topology are not reconstructed.",
            "Static props, brush submodel geometry, entity sidecars, native collision, lightmaps, portals, sky "
            "projection and game scripts are not recovered by this first profile.",
            "Original material paths and UVs are retained; missing providers remain unresolved. This is not a playable "
            "Apex conversion."};
        Editor validator;
        if (!validator.load_document(next, error))
            return false;
        if (render_attributes && !validate_bsp_import_render_document(next, attributes, error))
            return false;
        output = std::move(next);
        report = std::move(result);
        if (render_attributes)
            *render_attributes = std::move(attributes);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_titanfall2_bsp(const std::filesystem::path &path, Document &output, BspImportReport &report,
                         std::string &error, BspImportRenderAttributes *render_attributes)
{
    if (!render_attributes && is_apex_s3_bsp(path))
        return load_apex_s3_bsp(path, output, report, error);
    try
    {
        auto bytes = std::filesystem::file_size(path);
        need(bytes >= bsp37_header_bytes() && bytes <= 0x7fffffffu && bytes <= MapImportBudgets{}.bytes,
             "BSP file exceeds configured input byte budget");
        auto storage = file_view(path);
        need(storage->size() == bytes, "BSP input changed while reading");
        return import_titanfall2_bsp(storage->span(), output, report, error, render_attributes);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_bsp_import_cli(const std::vector<std::string> &args)
{
    if (args.size() == 2 && args[0] == "map-bsp-inventory")
    {
        Document document;
        BspImportReport report;
        std::string error;
        auto input = path_utf8(args[1]);
        if (!load_titanfall2_bsp(input, document, report, error))
            throw Error(error);
        auto storage = file_view(input);
        auto raw = storage->span();
        need(raw.size() <= MapImportBudgets{}.bytes && sha256_hex(raw) == report.source_sha256,
             "Source BSP changed during inventory");
        std::vector<std::string> partitions, models;
        if (bsp::engine_version_accepted(report.version))
        {
            if (!document.entities.empty())
            {
                auto order = document.entities.front().property(entity_io::order_key);
                if (!order.empty())
                    for (const auto &part : entity_io::descriptor_names(order, true))
                        partitions.push_back(map_layout_path("entityPartition", path_text(input.stem()), part));
            }
        }
        else if (!discover_titanfall2_entity_partitions(raw, path_text(input.stem()), partitions, error) ||
                 !inspect_titanfall2_static_prop_models(raw, models, error))
            throw Error(error);
        std::set<std::string> materials;
        for (const auto &mesh : document.terrains)
            materials.insert(mesh.materials.begin(), mesh.materials.end());
        for (const auto &entity : document.entities)
        {
            auto model = entity.property("model");
            if (!model.empty() && !model.starts_with("*"))
                models.push_back(model);
        }
        std::sort(models.begin(), models.end());
        models.erase(std::unique(models.begin(), models.end()), models.end());
        auto strings = [](const auto &values) {
            std::cout << '[';
            bool comma = false;
            for (const auto &s : values)
            {
                if (comma)
                    std::cout << ',';
                comma = true;
                std::cout << json_string(s);
            }
            std::cout << ']';
        };
        std::cout << "{\"schema\":\"resource-map-source-inventory-v1\",\"source_profile\":"
                  << json_string(bsp::engine_version_accepted(report.version) ? "respawn-apex-bsp47"
                                                                             : "respawn-tf2-bsp37")
                  << ",\"source_version\":" << report.version << ",\"source_revision\":" << report.revision
                  << ",\"source_sha256\":" << json_string(report.source_sha256)
                  << ",\"source_bytes\":" << report.source_bytes << ",\"meshes\":" << report.meshes
                  << ",\"vertices\":" << report.vertices << ",\"triangles\":" << report.triangles
                  << ",\"entities\":" << report.entities << ",\"materials\":";
        strings(materials);
        std::cout << ",\"models\":";
        strings(models);
        std::cout << ",\"entity_partitions\":";
        strings(partitions);
        std::cout << ",\"engine_ready\":false}\n";
        return 0;
    }
    need(args.size() == 3, "Usage: map-import-bsp INPUT.bsp NEW_OUTPUT.rmap");
    auto input = path_utf8(args[1]), out = path_utf8(args[2]);
    need(!std::filesystem::exists(out), "Import output already exists; choose a fresh .rmap path");
    Document document;
    BspImportReport report;
    std::string error;
    if (!load_titanfall2_bsp(input, document, report, error))
        throw Error(error);
    std::string project;
    if (!serialize_project(document, project, error))
        throw Error(error);
    // CREATE_NEW closes the exists/open race without replacing a caller's file.
    auto handle = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(handle != INVALID_HANDLE_VALUE, "Cannot exclusively create fresh imported project");
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{handle};
    for (std::size_t p = 0; p < project.size();)
    {
        auto count = DWORD(std::min<std::size_t>(1024 * 1024, project.size() - p));
        DWORD written{};
        need(WriteFile(handle, project.data() + p, count, &written, nullptr) && written == count,
             "Import write failed; incomplete new project retained");
        p += written;
    }
    need(FlushFileBuffers(handle), "Cannot flush imported project");
    std::cout << "{\"imported\":true,\"source_version\":" << report.version
              << ",\"source_sha256\":" << json_string(report.source_sha256) << ",\"meshes\":" << report.meshes
              << ",\"vertices\":" << report.vertices << ",\"triangles\":" << report.triangles
              << ",\"degenerate_triangles\":" << report.degenerate_triangles << ",\"entities\":" << report.entities
              << ",\"output\":" << json_string(path_text(out)) << ",\"warnings\":[";
    bool comma = false;
    for (const auto &warning : report.warnings)
    {
        if (comma)
            std::cout << ',';
        comma = true;
        std::cout << json_string(warning);
    }
    std::cout << "],\"engine_ready\":false}\n";
    return 0;
}
}
