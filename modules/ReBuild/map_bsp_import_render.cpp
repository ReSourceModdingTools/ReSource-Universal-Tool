// Original source render-attribute sidecar; no third-party implementation used.
#include "modules/ReBuild/map_bsp_import_render.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "foundation/map_import_budget.hpp"
#include "modules/ReBuild/map_bsp_header_format.hpp"
#include <limits>
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <set>
#include <unordered_map>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
using Data = std::span<const std::uint8_t>;
const std::size_t maximum = MapImportBudgets{}.bytes;
// Sidecar provenance IDs are stored as u16 words.
constexpr std::size_t word_max = (std::numeric_limits<std::uint16_t>::max)();
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated source-render integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated source-render short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
float f32(Data b, std::size_t p)
{
    const auto f = std::bit_cast<float>(u32(b, p));
    need(std::isfinite(f), "Nonfinite source-render UV attribute");
    return f;
}
void append(Bytes &out, Data b)
{
    need(b.size() <= maximum - out.size(), "Source-render sidecar exceeds byte budget");
    out.insert(out.end(), b.begin(), b.end());
}
void integer(Bytes &b, std::uint64_t n, unsigned width = 4)
{
    need(width <= maximum - b.size(), "Source-render output limit exceeded");
    for (unsigned i = 0; i < width; ++i)
        b.push_back(std::uint8_t(n >> (i * 8)));
}
Bytes unhex(std::string_view s)
{
    need(s.size() == 64, "Source-render SHA-256 must have 64 lowercase hex characters");
    Bytes b;
    b.reserve(32);
    auto digit = [](char c) {
        if (c >= '0' && c <= '9')
            return unsigned(c - '0');
        if (c >= 'a' && c <= 'f')
            return unsigned(c - 'a' + 10);
        throw std::runtime_error("Invalid source-render SHA-256 spelling");
    };
    for (std::size_t i = 0; i < 64; i += 2)
        b.push_back(std::uint8_t(digit(s[i]) * 16 + digit(s[i + 1])));
    return b;
}
std::string hex(Data b)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(b.size() * 2);
    for (auto n : b)
    {
        s += digits[n >> 4];
        s += digits[n & 15];
    }
    return s;
}
void profile(const BspImportMeshRenderAttributes &m)
{
    unsigned expected_lump{}, expected_stride{}, expected_version{};
    switch ((m.mesh_flags & 0x600) >> 9)
    {
    case 0:
        expected_lump = 72;
        expected_stride = 36;
        expected_version = 1;
        break;
    case 1:
        expected_lump = 73;
        expected_stride = 44;
        expected_version = 1;
        break;
    case 2:
        expected_lump = 71;
        expected_stride = 20;
        break;
    case 3:
        expected_lump = 74;
        expected_stride = 28;
        break;
    }
    need(m.vertex_lump == expected_lump && m.vertex_stride == expected_stride && m.vertex_version == expected_version,
         "Source-render vertex stream/stride/version differs from measured profile");
    need(m.object && m.object <= max_object_id && m.source_mesh <= word_max && m.source_sort <= word_max &&
             m.source_texture <= word_max,
         "Source-render mesh provenance exceeds admitted IDs");
    need(u32(m.mesh_record, 24) == m.mesh_flags && u16(m.mesh_record, 22) == m.source_sort &&
             u16(m.sort_record, 0) == m.source_texture && u32(m.sort_record, 8) == m.vertex_base,
         "Source-render raw mesh/sort descriptors disagree with typed provenance");
    need(!m.source_material.empty() && m.source_material.size() <= 4096 &&
             m.source_material.find_first_of("\0\r\n", 0, 3) == std::string::npos,
         "Invalid source-render material name");
    (void)unhex(m.geometry_sha256);
    const auto nv = m.native_vertex_indices.size(), nt = m.source_triangle_ordinals.size();
    need(nv && nv <= UINT32_MAX && nt && nt <= UINT32_MAX && m.native_vertex_records.size() == nv * m.vertex_stride,
         "Source-render local vertex/triangle record extents disagree");
    auto ordered = m.native_vertex_indices;
    for (auto index : ordered)
        need(index >= m.vertex_base && index - m.vertex_base <= UINT16_MAX,
             "Source-render native vertex index outside admitted source range");
    std::sort(ordered.begin(), ordered.end());
    need(std::adjacent_find(ordered.begin(), ordered.end()) == ordered.end(),
         "Source-render local mapping repeats a native vertex index");
    const auto source_triangles = u16(m.mesh_record, 4);
    std::uint32_t previous{};
    bool first = true;
    for (auto ordinal : m.source_triangle_ordinals)
    {
        need(ordinal < source_triangles && (first || ordinal > previous),
             "Source-render triangle ordinal is duplicated/unordered or exceeds source mesh");
        first = false;
        previous = ordinal;
    }
}
void validate(const BspImportRenderAttributes &attrs)
{
    need(attrs.source_version == 37 && attrs.source_revision <= 0x7fffffffu && attrs.source_bytes >= 2064 &&
             attrs.source_bytes <= 0x7fffffffu && attrs.source_bytes <= maximum && attrs.meshes.size() &&
             attrs.meshes.size() <= MapImportBudgets{}.meshes,
         "Unsupported/excessive source-render sidecar header");
    (void)unhex(attrs.source_sha256);
    std::set<ObjectId> objects;
    std::set<std::uint32_t> source_meshes;
    std::size_t vertices = 0, triangles = 0;
    for (const auto &m : attrs.meshes)
    {
        profile(m);
        need(objects.insert(m.object).second && source_meshes.insert(m.source_mesh).second,
             "Duplicate source-render object or source mesh mapping");
        need(m.native_vertex_indices.size() <= MapImportBudgets{}.vertices - vertices &&
                 m.source_triangle_ordinals.size() <= MapImportBudgets{}.triangles - triangles,
             "Source-render aggregate geometry limit exceeded");
        vertices += m.native_vertex_indices.size();
        triangles += m.source_triangle_ordinals.size();
        for (std::size_t i = 0; i < m.native_vertex_indices.size(); ++i)
        {
            BspImportRenderVertex decoded;
            std::string error;
            if (!decode_import_render_vertex(m, i, decoded, error))
                throw std::runtime_error(error);
        }
    }
}
struct Reader
{
    Data bytes;
    std::size_t at{};
    Data take(std::size_t n)
    {
        need(at <= bytes.size() && n <= bytes.size() - at, "Truncated source-render sidecar record");
        auto out = bytes.subspan(at, n);
        at += n;
        return out;
    }
    std::uint32_t word() { return u32(take(4), 0); }
    std::uint64_t wide()
    {
        auto b = take(8);
        return std::uint64_t(u32(b, 0)) | std::uint64_t(u32(b, 4)) << 32;
    }
};
}
bool decode_import_render_vertex(const BspImportMeshRenderAttributes &mesh, std::size_t index,
                                 BspImportRenderVertex &output, std::string &error)
{
    error.clear();
    try
    {
        need(index < mesh.native_vertex_indices.size() && mesh.vertex_stride == bsp37_vertex_stride(mesh.vertex_lump) &&
                 mesh.vertex_stride &&
                 mesh.native_vertex_records.size() == mesh.native_vertex_indices.size() * mesh.vertex_stride,
             "Source-render vertex index/extent invalid");
        const auto at = index * mesh.vertex_stride;
        const Data source = mesh.native_vertex_records;
        BspImportRenderVertex v;
        v.source_position = u32(source, at);
        v.source_normal = u32(source, at + 4);
        need(v.source_position < UINT32_MAX && v.source_normal < UINT32_MAX,
             "Source-render position/normal reference exceeds importer profile");
        v.albedo_uv = {f32(source, at + 8), f32(source, at + 12)};
        std::copy_n(source.begin() + at + 16, 4, v.color.begin());
        if (mesh.vertex_lump == 72 || mesh.vertex_lump == 73)
        {
            need(mesh.vertex_version == 1 && mesh.vertex_stride == (mesh.vertex_lump == 72 ? 36u : 44u),
                 "Unknown lit source-render attribute layout");
            v.lightmap_uv = std::array<float, 2>{f32(source, at + 20), f32(source, at + 24)};
            v.lightmap_step = std::array<float, 2>{f32(source, at + 28), f32(source, at + 32)};
        }
        else
            need((mesh.vertex_lump == 71 && mesh.vertex_version == 0 && mesh.vertex_stride == 20) ||
                     (mesh.vertex_lump == 74 && mesh.vertex_version == 0 && mesh.vertex_stride == 28),
                 "Unknown unlit source-render attribute layout");
        if (mesh.vertex_lump == 73 || mesh.vertex_lump == 74)
        {
            const auto offset = mesh.vertex_lump == 73 ? 36u : 20u;
            v.raw_tangent_refs = std::array<std::int32_t, 2>{std::bit_cast<std::int32_t>(u32(source, at + offset)),
                                                             std::bit_cast<std::int32_t>(u32(source, at + offset + 4))};
        }
        output = v;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
std::string imported_mesh_geometry_sha256(const TerrainMesh &mesh)
{
    need(mesh.vertices.size() <= MapImportBudgets{}.vertices && mesh.triangles.size() <= MapImportBudgets{}.triangles,
         "Imported geometry digest exceeds admitted limits");
    return sha256_stream([&](const Sha256Sink &sink) {
        Bytes bytes;
        const auto bound = mesh.vertices.size() * 68 + mesh.triangles.size() * 20 + 16;
        need(bound <= maximum, "Imported geometry digest staging exceeds byte budget");
        bytes.reserve(std::min<std::size_t>(bound, 1024 * 1024 + 68));
        auto flush = [&] {
            if (bytes.size() >= 1024 * 1024)
            {
                sink(bytes);
                bytes.clear();
            }
        };
        integer(bytes, mesh.vertices.size());
        integer(bytes, mesh.triangles.size());
        for (const auto &v : mesh.vertices)
        {
            for (double n :
                 {v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y, v.normal.z, v.uv[0], v.uv[1]})
            {
                need(std::isfinite(n), "Nonfinite imported geometry digest attribute");
                integer(bytes, std::bit_cast<std::uint64_t>(n), 8);
            }
            append(bytes, v.color);
            flush();
        }
        for (const auto &t : mesh.triangles)
        {
            for (auto i : t.indices)
                integer(bytes, i);
            integer(bytes, t.material);
            integer(bytes, gameplay_contents_bits(t.gameplay_contents));
            flush();
        }
        sink(bytes);
    });
}
bool encode_bsp_import_render_attributes(const BspImportRenderAttributes &attrs, Bytes &output, std::string &error)
{
    error.clear();
    try
    {
        validate(attrs);
        Bytes bytes;
        const std::array<std::uint8_t, 8> magic = {'R', 'S', 'E', 'R', 'A', 'T', 'T', 'R'};
        append(bytes, magic);
        integer(bytes, 1);
        integer(bytes, attrs.source_version);
        integer(bytes, attrs.source_revision);
        integer(bytes, attrs.source_bytes, 8);
        append(bytes, unhex(attrs.source_sha256));
        integer(bytes, attrs.meshes.size());
        for (const auto &m : attrs.meshes)
        {
            integer(bytes, m.object, 8);
            for (auto n : {m.source_mesh, m.source_sort, m.source_texture, m.vertex_lump, m.vertex_version,
                           m.vertex_stride, m.mesh_flags, m.vertex_base})
                integer(bytes, n);
            integer(bytes, m.native_vertex_indices.size());
            integer(bytes, m.source_triangle_ordinals.size());
            integer(bytes, m.source_material.size());
            append(bytes, unhex(m.geometry_sha256));
            append(bytes, m.mesh_record);
            append(bytes, m.sort_record);
            append(bytes, m.texture_record);
            append(bytes,
                   Data(reinterpret_cast<const std::uint8_t *>(m.source_material.data()), m.source_material.size()));
            for (auto n : m.native_vertex_indices)
                integer(bytes, n);
            for (auto n : m.source_triangle_ordinals)
                integer(bytes, n);
            append(bytes, m.native_vertex_records);
        }
        append(bytes, unhex(sha256_hex(bytes)));
        output = std::move(bytes);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool parse_bsp_import_render_attributes(Data bytes, BspImportRenderAttributes &output, std::string &error)
{
    error.clear();
    try
    {
        need(bytes.size() >= 96 && bytes.size() <= maximum, "Source-render sidecar extent exceeds admitted range");
        need(std::equal(bytes.begin(), bytes.begin() + 8,
                        std::array<std::uint8_t, 8>{'R', 'S', 'E', 'R', 'A', 'T', 'T', 'R'}.begin()),
             "Invalid source-render sidecar magic");
        need(sha256_hex(bytes.first(bytes.size() - 32)) == hex(bytes.last(32)),
             "Source-render sidecar content SHA-256 mismatch");
        Reader reader{bytes.first(bytes.size() - 32), 8};
        need(reader.word() == 1, "Unsupported source-render sidecar version");
        BspImportRenderAttributes attrs;
        attrs.source_version = reader.word();
        attrs.source_revision = reader.word();
        attrs.source_bytes = reader.wide();
        attrs.source_sha256 = hex(reader.take(32));
        const auto meshes = reader.word();
        need(meshes && meshes <= MapImportBudgets{}.meshes, "Source-render mesh count exceeds bounded profile");
        std::size_t total_vertices = 0, total_triangles = 0;
        for (std::size_t i = 0; i < meshes; ++i)
        {
            BspImportMeshRenderAttributes m;
            m.object = reader.wide();
            m.source_mesh = reader.word();
            m.source_sort = reader.word();
            m.source_texture = reader.word();
            m.vertex_lump = reader.word();
            m.vertex_version = reader.word();
            m.vertex_stride = reader.word();
            m.mesh_flags = reader.word();
            m.vertex_base = reader.word();
            const auto vertices = reader.word(), triangles = reader.word(), name_bytes = reader.word();
            need(vertices && vertices <= MapImportBudgets{}.vertices - total_vertices && triangles &&
                     triangles <= MapImportBudgets{}.triangles - total_triangles && name_bytes && name_bytes <= 4096 &&
                     m.vertex_stride >= 20 && m.vertex_stride <= 44,
                 "Source-render per-mesh or aggregate extent exceeds bounded profile");
            total_vertices += vertices;
            total_triangles += triangles;
            m.geometry_sha256 = hex(reader.take(32));
            auto copy = [&](auto &target) {
                const auto data = reader.take(target.size());
                std::copy(data.begin(), data.end(), target.begin());
            };
            copy(m.mesh_record);
            copy(m.sort_record);
            copy(m.texture_record);
            const auto name = reader.take(name_bytes);
            m.source_material.assign(name.begin(), name.end());
            need(vertices <= ((reader.bytes.size() - reader.at) / 4), "Truncated source-render vertex mapping");
            m.native_vertex_indices.reserve(vertices);
            for (std::size_t j = 0; j < vertices; ++j)
                m.native_vertex_indices.push_back(reader.word());
            need(triangles <= ((reader.bytes.size() - reader.at) / 4), "Truncated source-render triangle mapping");
            m.source_triangle_ordinals.reserve(triangles);
            for (std::size_t j = 0; j < triangles; ++j)
                m.source_triangle_ordinals.push_back(reader.word());
            const auto records = reader.take(std::size_t(vertices) * m.vertex_stride);
            m.native_vertex_records.assign(records.begin(), records.end());
            attrs.meshes.push_back(std::move(m));
        }
        need(reader.at == reader.bytes.size(), "Unknown trailing source-render sidecar bytes");
        validate(attrs);
        output = std::move(attrs);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_bsp_import_render_document(const Document &document, const BspImportRenderAttributes &attrs,
                                         std::string &error)
{
    error.clear();
    try
    {
        validate(attrs);
        need(!document.entities.empty() &&
                 document.entities.front().property("_resource_import_sha256") == attrs.source_sha256,
             "Source-render sidecar source SHA differs from imported project");
        need(document.terrains.size() == attrs.meshes.size(),
             "Source-render sidecar mesh coverage differs from imported project");
        std::unordered_map<ObjectId, const TerrainMesh *> meshes;
        for (const auto &m : document.terrains)
            need(meshes.emplace(m.id, &m).second, "Duplicate project mesh identity");
        for (const auto &m : attrs.meshes)
        {
            auto found = meshes.find(m.object);
            if (found == meshes.end() || found->second->kind != TerrainMeshKind::Surface ||
                found->second->vertices.size() != m.native_vertex_indices.size() ||
                found->second->triangles.size() != m.source_triangle_ordinals.size())
                throw std::runtime_error("Source-render sidecar object " + std::to_string(m.object) + " (source mesh " +
                                         std::to_string(m.source_mesh) +
                                         ") is missing or has changed kind/vertex/triangle coverage");
            const auto actual = imported_mesh_geometry_sha256(*found->second);
            if (actual != m.geometry_sha256)
                throw std::runtime_error(
                    "Source-render sidecar geometry is stale or mismatched at object " + std::to_string(m.object) +
                    " (source mesh " + std::to_string(m.source_mesh) + "): expected " + m.geometry_sha256 +
                    ", parsed project " + actual +
                    "; source attributes cannot be applied after geometry edits or lossy project parsing");
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_bsp_render_attributes_cli(const std::vector<std::string> &args)
{
    need(args.size() == 3 && args[0] == "map-bsp-render-attributes",
         "Usage: map-bsp-render-attributes INPUT.bsp NEW_OUTPUT.rattrs");
    Document document;
    BspImportReport report;
    BspImportRenderAttributes attrs;
    std::string error;
    if (!load_titanfall2_bsp(path_utf8(args[1]), document, report, error, &attrs))
        throw Error(error);
    if (!validate_bsp_import_render_document(document, attrs, error))
        throw Error(error);
    Bytes bytes;
    if (!encode_bsp_import_render_attributes(attrs, bytes, error))
        throw Error(error);
    BspImportRenderAttributes readback;
    if (!parse_bsp_import_render_attributes(bytes, readback, error) ||
        !validate_bsp_import_render_document(document, readback, error))
        throw Error(error);
    const auto path = path_utf8(args[2]);
    const auto handle =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(handle != INVALID_HANDLE_VALUE, "Cannot exclusively create fresh source-render sidecar");
    struct Close
    {
        HANDLE handle;
        ~Close() { CloseHandle(handle); }
    } close{handle};
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto count = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at));
        DWORD written{};
        need(WriteFile(handle, bytes.data() + at, count, &written, nullptr) && written == count,
             "Source-render sidecar write failed; incomplete fresh file retained");
        at += count;
    }
    need(FlushFileBuffers(handle), "Cannot flush source-render sidecar");
    std::size_t vertices = 0, triangles = 0, lit = 0;
    for (const auto &m : attrs.meshes)
    {
        vertices += m.native_vertex_indices.size();
        triangles += m.source_triangle_ordinals.size();
        if (m.vertex_lump == 72 || m.vertex_lump == 73)
            lit += m.native_vertex_indices.size();
    }
    std::cout << "{\"schema\":\"resource-source-render-attributes-v1\",\"source_sha256\":"
              << json_string(attrs.source_sha256) << ",\"sidecar_sha256\":" << json_string(sha256_hex(bytes))
              << ",\"output\":" << json_string(path_text(path)) << ",\"bytes\":" << bytes.size()
              << ",\"meshes\":" << attrs.meshes.size() << ",\"vertices\":" << vertices << ",\"triangles\":" << triangles
              << ",\"vertices_with_lightmap_uv\":" << lit
              << ",\"source_flags_preserved\":true,\"target_flags_translated\":false,\"engine_ready\":false}\n";
    return 0;
}
}
