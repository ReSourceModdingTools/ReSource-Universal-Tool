// Original WLDC ABI correction, for the S3 converter and atlas.
#include "modules/ReBuild/map_bsp_source_world_native32.hpp"
#include "formats/map_compile.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_bsp_mesh_flags.hpp"
#include "modules/ReBuild/map_bsp_source_mesh.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "modules/ReBuild/map_water_vertex.hpp"
#include "modules/ReBuild/map_bsp_source_sky_transfer.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <regex>
#include <unordered_map>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void cancel(const SourceWorldNative32Options &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "Source native32 upgrade cancelled");
}
void options(const SourceWorldNative32Options &o)
{
    need(o.memory_budget > 0 && o.wldc_native32_verified,
         "Native32 upgrade requires explicit verified WLDC/native32 material ABI and a memory budget");
    cancel(o);
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated native32 analysis integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated native32 analysis short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
float f32(std::span<const std::uint8_t> b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
void put(Bytes &b, std::size_t p, std::uint32_t n, unsigned width = 4)
{
    need(p <= b.size() && width <= b.size() - p, "Native32 patch exceeds admitted byte span");
    for (unsigned j = 0; j < width; ++j)
        b[p + j] = std::uint8_t(n >> (j * 8));
}
void append_point(Bytes &b, Vec3 p)
{
    for (double value : {p.x, p.y, p.z})
    {
        const auto n = std::bit_cast<std::uint32_t>(float(value));
        for (unsigned j = 0; j < 4; ++j)
            b.push_back(std::uint8_t(n >> (j * 8)));
    }
}
Vec3 point(std::span<const std::uint8_t> b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
std::size_t source_bytes(const bsp::Container &b)
{
    std::size_t total = 2064;
    for (const auto &l : b.lumps)
    {
        need(l.bytes.size() <= 0x7fffffffu - total, "Source native32 input exceeds signed BSP extent");
        total += l.bytes.size();
        total = (total + 3) & ~std::size_t(3);
        need(total <= 0x7fffffffu, "Source native32 input exceeds signed BSP extent");
    }
    return total;
}
std::unordered_map<ObjectId, const TerrainMesh *> objects(const Document &d)
{
    std::unordered_map<ObjectId, const TerrainMesh *> out;
    for (const auto &m : d.terrains)
        need(out.emplace(m.id, &m).second, "Duplicate native32 source object");
    return out;
}
const TerrainTriangle &triangle(const BspSourceRenderBindings &bindings, std::size_t i,
                                const std::unordered_map<ObjectId, const TerrainMesh *> &by_id,
                                const TerrainMesh *&mesh)
{
    const auto &association = bindings.triangles_view()[i];
    need(association.mesh_binding < bindings.meshes_view().size(), "Invalid native32 source triangle owner");
    const auto id = bindings.meshes_view()[association.mesh_binding].object;
    mesh = by_id.at(id);
    need(association.local_triangle < mesh->triangles.size(), "Invalid native32 source local triangle");
    return mesh->triangles[association.local_triangle];
}
std::pair<Vec3, Vec3> uv_basis(const TerrainMesh &mesh, const TerrainTriangle &t)
{
    const auto &a = mesh.vertices[t.indices[0]];
    const auto &b = mesh.vertices[t.indices[1]];
    const auto &c = mesh.vertices[t.indices[2]];
    const Vec3 e1{b.position.x - a.position.x, b.position.y - a.position.y, b.position.z - a.position.z},
        e2{c.position.x - a.position.x, c.position.y - a.position.y, c.position.z - a.position.z};
    const double du1 = b.uv[0] - a.uv[0], dv1 = b.uv[1] - a.uv[1], du2 = c.uv[0] - a.uv[0], dv2 = c.uv[1] - a.uv[1],
                 det = du1 * dv2 - du2 * dv1,
                 scale = std::max({std::abs(du1), std::abs(dv1), std::abs(du2), std::abs(dv2)});
    need(std::isfinite(det) && scale > 0 && std::abs(det) > 1e-12 * scale * scale,
         "Source triangle has singular primary UVs; no neutral tangent fallback is fabricated");
    return {(e1 * dv2 - e2 * dv1) * (1 / det), (e2 * du1 - e1 * du2) * (1 / det)};
}
// Tangent and binormal sign of the 3 corners, shared by the writer and its check: the tangent the source vertex
// carries, else the primary UV basis taken across the vertex normal. Singular UVs refuse only when a corner needs them.
struct CornerTangents
{
    std::array<Vec3, 3> direction;
    std::array<bool, 3> negative{};
};
CornerTangents corner_tangents(const TerrainMesh &mesh, const TerrainTriangle &t)
{
    std::array<std::optional<CarriedTangent>, 3> carried;
    std::array<Vec3, 3> normals;
    for (unsigned j = 0; j < 3; ++j)
    {
        const auto &v = mesh.vertices[t.indices[j]];
        normals[j] = {v.normal.x, v.normal.y, v.normal.z};
        carried[j] = carried_tangent(v.tangent, normals[j]);
    }
    std::pair<Vec3, Vec3> raw;
    if (!(carried[0] && carried[1] && carried[2]))
        raw = uv_basis(mesh, t);
    CornerTangents out;
    for (unsigned j = 0; j < 3; ++j)
    {
        const auto unit = normalized(normals[j]);
        out.direction[j] = carried[j] ? carried[j]->direction : normalized(raw.first - unit * dot(raw.first, unit));
        need(length(out.direction[j]) > .99, "Native32 reconstructed tangent is ambiguous");
        out.negative[j] =
            carried[j] ? carried[j]->negative : dot(cross(normals[j], out.direction[j]), raw.second) < 0;
    }
    return out;
}
struct Layout
{
    std::vector<bool> sky;
    std::vector<std::uint32_t> flags, texture_flags;
    std::size_t ordinary_vertices{};
};
Layout layout(const BspSourceRenderBindings &bindings, const bsp::Container &input, const SourceWorldNative32Options &o)
{
    bsp::GeometryInfo geometry;
    std::size_t cursor = 0;
    for (std::size_t p = 0; p < input.lumps[80].bytes.size(); p += 28)
    {
        bsp::MeshInfo m;
        m.first_triangle = cursor;
        m.triangle_count = u16(input.lumps[80].bytes, p + 4);
        cursor += m.triangle_count;
        geometry.meshes.push_back(m);
    }
    Layout out;
    out.sky.assign(geometry.meshes.size(), false);
    out.flags.assign(geometry.meshes.size(), 0x100200u);
    out.texture_flags.assign(geometry.meshes.size(), 0x200u);
    out.ordinary_vertices = cursor * 3;
    SourceWorldRenderCategories mapped;
    std::string error;
    if (o.categories && !map_source_world_render_categories(bindings, geometry, *o.categories, mapped, error))
        throw Error(error);
    out.ordinary_vertices = 0;
    for (std::size_t m = 0; m < geometry.meshes.size(); ++m)
    {
        const auto owner = bindings.triangles_view()[geometry.meshes[m].first_triangle].mesh_binding;
        const auto &source = bindings.source_attributes()->meshes[bindings.meshes_view()[owner].attribute_mesh];
        const auto &shader = bsp_mesh_flags();
        const bool native20 = o.categories && mapped.target_categories[m] == 3 && shader.is_sky(source.mesh_flags);
        out.sky[m] = native20;
        out.texture_flags[m] = (source.mesh_flags & ~shader.shader_mask) | (native20 ? shader.sky : shader.ordinary);
        out.flags[m] =
            native20 ? source.mesh_flags : ((source.mesh_flags & ~shader.shader_mask) | 0x100000u | shader.ordinary);
        if (!native20)
            out.ordinary_vertices += geometry.meshes[m].triangle_count * 3;
    }
    return out;
}
bsp::Container unlit_projection(const bsp::Container &input, std::size_t vertices, bool native32)
{
    need(vertices && input.lumps[3].bytes.size() >= vertices * 12 &&
             input.lumps[30].bytes.size() >= vertices * 12,
         "Source native render prefix exceeds position/normal pools");
    bsp::Container out;
    out.version = input.version;
    out.map_revision = input.map_revision;
    out.max_lump = input.max_lump;
    for (unsigned i : {2u, 14u, 15u, 79u, 80u, 82u, 123u})
        out.lumps[i] = input.lumps[i];
    out.lumps[3].bytes.assign(input.lumps[3].bytes.begin(), input.lumps[3].bytes.begin() + vertices * 12);
    out.lumps[30].bytes.assign(input.lumps[30].bytes.begin(), input.lumps[30].bytes.begin() + vertices * 12);
    if (!native32)
    {
        need(input.lumps[71].bytes.size() == vertices * 20 && input.lumps[73].bytes.empty(),
             "Native32 upgrade input must use exact unlit20 source prefix");
        out.lumps[71] = input.lumps[71];
    }
    else
    {
        need(input.lumps[73].bytes.size() % 32 == 0 && input.lumps[71].bytes.size() % 20 == 0,
             "Mixed native32/native20 stream has invalid stride");
        const auto ordinary = input.lumps[73].bytes.size() / 32;
        need(ordinary <= vertices && input.lumps[71].bytes.size() == (vertices - ordinary) * 20,
             "Mixed native stream ownership does not cover source vertices");
        out.lumps[71].bytes.reserve(vertices * 20);
        for (std::size_t i = 0; i < ordinary; ++i)
            out.lumps[71].bytes.insert(out.lumps[71].bytes.end(), input.lumps[73].bytes.begin() + i * 32,
                                       input.lumps[73].bytes.begin() + i * 32 + 20);
        out.lumps[71].bytes.insert(out.lumps[71].bytes.end(), input.lumps[71].bytes.begin(),
                                   input.lumps[71].bytes.end());
        // Shared material sorts are expanded back to one canonical sort per mesh (zero first vertex, mesh-local
        // indices, odd-triangle padding included) so the source comparison sees the same draw data.
        std::size_t cursor = 0, ordinal = 0;
        Bytes expanded;
        auto &mesh_rows = out.lumps[80].bytes;
        auto &index_rows = out.lumps[79].bytes;
        const auto &shared = input.lumps[82].bytes;
        expanded.reserve(mesh_rows.size() / 28 * 12);
        for (std::size_t p = 0; p < mesh_rows.size(); p += 28, ++ordinal)
        {
            put(mesh_rows, p + 24, 0x400);
            mesh_rows[p + 10] = 0;
            const auto sort = std::size_t(u16(mesh_rows, p + 22)) * 12;
            const std::size_t first = u32(mesh_rows, p), total = std::size_t(u16(mesh_rows, p + 4)) * 3;
            const auto shift = u16(mesh_rows, p + 6);
            need(sort <= shared.size() && 12 <= shared.size() - sort && first <= index_rows.size() / 2 &&
                     total <= index_rows.size() / 2 - first && ordinal < 65536,
                 "Mixed native stream mesh references are outside sort/index tables");
            const std::size_t next =
                p + 28 < mesh_rows.size() ? std::size_t(u32(mesh_rows, p + 28)) : index_rows.size() / 2;
            need(bsp::mesh_owns_index_rows(index_rows, first, total / 3, next),
                 "Mixed native stream index rows after a mesh are neither the next mesh nor its odd-triangle padding");
            if (shift)
            {
                for (std::size_t k = first; k < next; ++k)
                {
                    const auto value = u16(index_rows, k * 2);
                    need(value >= shift, "Shared-sort index precedes its mesh vertex base");
                    put(index_rows, k * 2, std::uint32_t(value - shift), 2);
                }
                put(mesh_rows, p + 6, 0, 2);
            }
            expanded.insert(expanded.end(), shared.begin() + std::ptrdiff_t(sort),
                            shared.begin() + std::ptrdiff_t(sort + 12));
            put(expanded, ordinal * 12 + 8, std::uint32_t(cursor));
            put(mesh_rows, p + 22, std::uint32_t(ordinal), 2);
            cursor += total;
        }
        out.lumps[82].bytes = std::move(expanded);
        for (std::size_t p = 0; p < out.lumps[82].bytes.size(); p += 12)
            put(out.lumps[82].bytes, p + 2, 0xffff, 2);
        for (std::size_t p = 0; p < out.lumps[2].bytes.size(); p += 16)
            put(out.lumps[2].bytes, p + 12, 0x400);
    }
    return out;
}
void atlas(const bsp::Container &image)
{
    for (unsigned i : {83u, 98u, 105u})
        need(image.lumps[i].version == 0 && !image.lumps[i].four_cc, "Native atlas descriptor is compressed/versioned");
    const auto &headers = image.lumps[83].bytes;
    need(!headers.empty() && headers.size() % 8 == 0, "Invalid native atlas header stride");
    std::uint64_t sky_bytes = 0;
    for (std::size_t p = 0; p < headers.size(); p += 8)
    {
        const auto w = u16(headers, p + 4), h = u16(headers, p + 6);
        need(w && h, "Empty native atlas page");
        if (realtime_lightmap_page(u32(headers, p)))
            sky_bytes += std::uint64_t(w) * h * 8;
    }
    // Lump 0x62 is stored inside this file, so lump 0x69 holds all 3 planes of each page. The engine also loads it empty.
    need(image.lumps[98].bytes.size() == sky_bytes &&
             (image.lumps[105].bytes.empty() ||
              image.lumps[105].bytes.size() == realtime_lightmap_bytes(headers).full),
         "Native atlas dimensions disagree with component extents");
    // Realtime texel IDs: four 6-bit local slots (63 = no light) plus a light-table index in
    // the high byte. Any referenced slot must resolve through lump 122 to a non-ambient
    // lump 54 worldlight, exactly as the S3 realtime pass consumes them.
    const auto &rtl = image.lumps[105].bytes;
    const auto &tables = image.lumps[122].bytes;
    const auto &lights = image.lumps[54].bytes;
    need(tables.size() % 126 == 0, "Invalid realtime light-table stride");
    std::size_t handles = 0;
    bool lights_checked = false;
    const auto texel = [&](std::size_t at) {
        const auto ids = u32(rtl, at), table = ids >> 24;
        for (unsigned slot = 0; slot < 4; ++slot)
        {
            const auto local = (ids >> (slot * 6)) & 63u;
            if (local == 63)
                continue;
            need(table < tables.size() / 126, "Realtime texel references an absent light table");
            if (!lights_checked)
            {
                need(worldlights::valid(lights), "Invalid worldlight ambient prefix");
                std::size_t ambient = 0;
                const auto count = lights.size() / sizeof(worldlights::Record);
                while (ambient < count && worldlights::read(lights, ambient).type == 5)
                    ++ambient;
                handles = count - ambient;
                lights_checked = true;
            }
            need(u16(tables, std::size_t(table) * 126 + local * 2) < handles,
                 "Realtime texel references an absent worldlight");
        }
    };
    // Each page stores its ID plane first, followed by its own visibility planes.
    std::size_t page = 0;
    for (std::size_t p = 0; p < headers.size() && !rtl.empty(); p += 8)
    {
        if (!realtime_lightmap_page(u32(headers, p)))
            continue;
        const std::size_t w = u16(headers, p + 4), h = u16(headers, p + 6);
        for (std::size_t t = 0; t < w * h; ++t)
            texel(page + t * 4);
        page += realtime_lightmap_companion_bytes(w, h);
    }
}
bool same(const bsp::Lump &a, const bsp::Lump &b)
{
    return a.version == b.version && a.four_cc == b.four_cc && a.bytes == b.bytes;
}
Bytes read_bounded(const std::filesystem::path &path, std::size_t cap)
{
    need(std::filesystem::file_size(path) <= cap, "Native32 analysis input exceeds bounded byte limit");
    return read_file(path);
}
std::vector<std::string> verify_unused_lightmap_materials(const std::filesystem::path &receipt)
{
    const auto bytes = read_bounded(receipt, map_memory_budget(0));
    rapidjson::Document bindings;
    bindings.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(bytes.data()), bytes.size());
    need(!bindings.HasParseError() && bindings.IsObject() && bindings.HasMember("materials") &&
             bindings["materials"].IsArray(),
         "Missing material binding array for unused-lightmap proof");
    std::vector<std::string> result;
    auto field = [](const rapidjson::Value &row, const char *key) -> std::string {
        need(row.IsObject() && row.HasMember(key) && row[key].IsString(),
             "Unused-lightmap ABI proof is missing a required string");
        return row[key].GetString();
    };
    const std::regex atlas_register(R"(\bt(?:41|42|65|66|67)(?:\.|\s|,))");
    for (const auto &row : bindings["materials"].GetArray())
    {
        need(row.IsObject(), "Unused-lightmap material row must be an object");
        if (!row.HasMember("lightmap_usage"))
            continue;
        need(field(row, "lightmap_usage") == "unused", "Unknown explicit material lightmap-usage policy");
        const auto source_material = field(row, "source_material"), shader = lower(field(row, "lightmap_shader_set"));
        const auto msw_path = path_utf8(field(row, "lightmap_shader_msw")),
                   report_path = path_utf8(field(row, "lightmap_shader_disassembly"));
        const auto msw_storage = file_view(msw_path);
        const auto msw = msw_storage->span();
        const auto report = read_bounded(report_path, map_memory_budget(0)),
                   recipe = read_bounded(path_utf8(field(row, "material_json")), map_memory_budget(0));
        const auto msw_sha = sha256_hex(msw);
        need(msw_sha == field(row, "lightmap_shader_msw_sha256") &&
                 sha256_hex(report) == field(row, "lightmap_shader_disassembly_sha256") &&
                 lower(path_text(msw_path.stem())) == shader,
             "Unused-lightmap MSW/report hash or shader identity mismatch");
        rapidjson::Document material, disassembly;
        material.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
            reinterpret_cast<const char *>(recipe.data()), recipe.size());
        disassembly.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
            reinterpret_cast<const char *>(report.data()), report.size());
        need(!material.HasParseError() && material.IsObject() && lower(field(material, "shaderSet")) == shader &&
                 !disassembly.HasParseError() && disassembly.IsObject() &&
                 field(disassembly, "schema") == "resource-shader-disassembly-v1" &&
                 field(disassembly, "source_sha256") == msw_sha && disassembly.HasMember("stages") &&
                 disassembly["stages"].IsArray(),
             "Unused-lightmap proof is not linked to the actual bound material shader");
        unsigned pixel_variants = 0;
        for (const auto &stage : disassembly["stages"].GetArray())
        {
            if (field(stage, "stage") != "pixel")
                continue;
            need(stage.HasMember("variants") && stage["variants"].IsArray(),
                 "Unused-lightmap pixel variant list missing");
            for (const auto &variant : stage["variants"].GetArray())
            {
                const auto kind = field(variant, "kind");
                if (kind == "null")
                    continue;
                const auto code = field(variant, "assembly");
                need(!code.empty() && code.size() <= 0x7fffffffu && !std::regex_search(code, atlas_register),
                     "Declared source-unlit target shader references atlas resources");
                ++pixel_variants;
            }
        }
        need(pixel_variants, "Unused-lightmap proof has no bounded actual pixel variants");
        result.push_back(source_material);
    }
    return result;
}
struct WorldShaderAbi
{
    bool atlas = false;
};
WorldShaderAbi reflect_world_shader(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    need(v.u32(0) == 0x0357534d && v.u8(4) == 1, "Expected converted MSW v3 shader set");
    WorldShaderAbi abi;
    for (unsigned stage = 0; stage < 2; ++stage)
    {
        const std::size_t header = v.u32(29 + 4 * stage);
        need(header >= 37, "Missing world shader stage");
        const unsigned count = v.u8(header + 7);
        v.require(header, 16 + 24 * count);
        std::vector<bool> valid(count);
        for (unsigned i = 0; i < count; ++i)
        {
            const auto at = header + 16 + i * 24;
            const auto size = v.u32(at), offset = v.u32(at + 4);
            if (size == UINT32_MAX && offset == UINT32_MAX)
                continue;
            if (!offset)
            {
                need(size < i && valid[size], "Invalid world shader permutation reference");
                valid[i] = true;
                continue;
            }
            need(at + offset >= header + 16 + 24 * count && size >= 32 && v.u32(at + offset + 24) == size,
                 "Invalid world shader descriptor");
            const auto code = v.slice(at + offset, size).bytes;
            Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
            D3D11_SHADER_DESC desc{};
            need(SUCCEEDED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&reflection))) &&
                     SUCCEEDED(reflection->GetDesc(&desc)) && (desc.Version >> 16) == stage,
                 "World shader stage reflection failed");
            valid[i] = true;
            if (!stage)
            {
                for (unsigned j = 0; j < desc.BoundResources; ++j)
                {
                    D3D11_SHADER_INPUT_BIND_DESC resource{};
                    need(SUCCEEDED(reflection->GetResourceBindingDesc(j, &resource)),
                         "Missing world pixel resource binding");
                    if (resource.Type == D3D_SIT_CBUFFER || resource.Type == D3D_SIT_SAMPLER)
                        continue;
                    need(resource.BindCount > 0, "Unbounded world pixel resource");
                    for (unsigned slot : {41u, 42u, 65u, 66u, 67u})
                        if (slot >= resource.BindPoint && slot - resource.BindPoint < resource.BindCount)
                            abi.atlas = true;
                }
            }
            else
            {
                bool position = false;
                for (unsigned j = 0; j < desc.InputParameters; ++j)
                {
                    D3D11_SIGNATURE_PARAMETER_DESC input{};
                    need(SUCCEEDED(reflection->GetInputParameterDesc(j, &input)) && input.SemanticName,
                         "Missing world vertex input");
                    if (input.SystemValueType == D3D_NAME_VERTEX_ID || input.SystemValueType == D3D_NAME_INSTANCE_ID)
                        continue;
                    const auto name = lower(input.SemanticName);
                    const bool integer = input.ComponentType == D3D_REGISTER_COMPONENT_UINT32;
                    const bool real = input.ComponentType == D3D_REGISTER_COMPONENT_FLOAT32;
                    if (name == "position" && !input.SemanticIndex && real && input.Mask && !(input.Mask & ~7u))
                        position = true;
                    else
                        need((name == "normal" && !input.SemanticIndex && integer && input.Mask &&
                              !(input.Mask & ~1u)) ||
                                 (name == "color" && !input.SemanticIndex && real && input.Mask &&
                                  !(input.Mask & ~15u)) ||
                                 (name == "texcoord" && input.SemanticIndex <= 1 && integer && input.Mask &&
                                  !(input.Mask & ~3u)),
                             "Converted vertex input is incompatible with the world stream");
                }
                (void)position;
            }
        }
        need(std::any_of(valid.begin(), valid.end(), [](bool value) { return value; }),
             "No executable world shader variant");
    }
    return abi;
}

struct WorldMaterials
{
    std::set<std::string> sky;
    std::vector<std::string> unused;
};
WorldMaterials verify_material_abi(const std::filesystem::path &receipt)
{
    WorldMaterials result;
    const auto bytes = read_bounded(receipt, map_memory_budget(0));
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
        reinterpret_cast<const char *>(bytes.data()), bytes.size());
    need(!d.HasParseError() && d.IsObject() && d.HasMember("materials") && d["materials"].IsArray(),
         "Cannot inspect hash-bound material ABI declarations");
    auto field = [](const rapidjson::Value &row, const char *key) -> std::string {
        need(row.IsObject() && row.HasMember(key) && row[key].IsString() && row[key].GetStringLength(),
             "Missing world material ABI field");
        return row[key].GetString();
    };
    std::map<std::filesystem::path, std::pair<std::string, WorldShaderAbi>> shaders;
    for (const auto &row : d["materials"].GetArray())
    {
        const auto data = read_bounded(path_utf8(field(row, "material_json")), map_memory_budget(0));
        need(sha256_hex(data) == field(row, "material_sha256"), "World material changed during admission");
        rapidjson::Document material;
        material.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
            reinterpret_cast<const char *>(data.data()), data.size());
        need(!material.HasParseError() && material.IsObject(), "Invalid converted world material");
        const auto name = field(row, "source_material"), shader = lower(field(material, "shaderSet"));
        const auto kind = lower(field(material, "shaderType"));
        need(!kind.empty(), "Converted material has no shader type");
        const auto path = path_utf8(field(row, "world_shader_msw"));
        need(lower(path_text(path.stem())) == shader, "World shader identity mismatch");
        auto [it, inserted] = shaders.try_emplace(path);
        if (inserted)
        {
            const auto msw = read_bounded(path, map_memory_budget(0));
            it->second.first = sha256_hex(msw);
            need(it->second.first == field(row, "world_shader_sha256"), "Converted world MSW changed");
            it->second.second = reflect_world_shader(msw);
        }
        need(it->second.first == field(row, "world_shader_sha256"), "Inconsistent world shader hash");
        if (row.HasMember("lightmap_usage"))
        {
            need(!it->second.second.atlas && field(row, "lightmap_shader_msw_sha256") == it->second.first,
                 "Explicit unused-lightmap proof conflicts with converted shader");
        }
        if (!it->second.second.atlas)
            result.unused.push_back(name);
        if (row.HasMember("geometry_profile"))
        {
            need(shader == lower(field(row, "native_material_shader_set")),
                 "Special sky material must explicitly match its admitted native20 shader set");
            result.sky.insert(lower(name));
        }
    }
    verify_unused_lightmap_materials(receipt);
    return result;
}

}
bool load_source_sky_transfer_admission(const std::filesystem::path &receipt, std::string_view source_sha,
                                        SourceWorldRenderAdmission &admission, SourceSkyTransferOptions &options,
                                        std::string &error)
{
    error.clear();
    SourceWorldRenderAdmission verified;
    if (!load_source_world_render_admission(receipt, source_sha, verified, error))
        return false;
    return complete_source_sky_transfer_admission(receipt, source_sha, verified, admission, options, error);
}
bool complete_source_sky_transfer_admission(const std::filesystem::path &receipt, std::string_view source_sha,
                                            const SourceWorldRenderAdmission &verified,
                                            SourceWorldRenderAdmission &admission, SourceSkyTransferOptions &options,
                                            std::string &error)
{
    error.clear();
    try
    {
        need(verified.providers_verified && verified.source_sha256 == source_sha &&
                 sha256_hex(read_bounded(receipt, map_memory_budget(0))) == verified.material_receipt_sha256,
             "Sky transfer admission differs from the verified material binding receipt");
        const auto materials = verify_material_abi(receipt);
        auto next = options;
        next.wldc_native32_verified = true;
        next.special_sky_native20_verified = !materials.sky.empty();
        next.allow_sky_only_analysis = true;
        next.unlit_no_atlas_materials = materials.unused;
        admission = verified;
        options = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool upgrade_source_world_native32_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                            const SourceWorldRenderAdmission &admission, const bsp::Container &base,
                                            bsp::Container &output, SourceWorldNative32Info &info, std::string &error,
                                            SourceWorldNative32Options o)
{
    error.clear();
    try
    {
        options(o);
        const auto vertices = bindings.triangles_view().size() * 3;
        need(vertices, "Native32 source has no vertices");
        const auto size = source_bytes(base);
        need(size * 2 + vertices * 76 + 32 * mib <= o.memory_budget,
             "Native32 source/output/projection staging exceeds selected memory budget");
        {
            auto projection = unlit_projection(base, vertices, false);
            SourceWorldRenderInfo proof;
            if (!validate_source_world_render_analysis(document, bindings, admission, projection, proof, error, o))
                return false;
        }
        need(base.lumps[72].bytes.empty() && base.lumps[74].bytes.empty() && base.lumps[83].bytes.empty() &&
                 base.lumps[98].bytes.empty() && base.lumps[105].bytes.empty() && base.lumps[90].bytes.empty() &&
                 base.lumps[30].bytes.size() == vertices * 12,
             "Native32 source upgrade refuses mixed/previous lightmap or tangent streams");
        const auto plan = layout(bindings, base, o);
        Bytes sky_stream;
        std::set<unsigned> sky_materials, ordinary_materials;
        std::map<unsigned, std::uint32_t> texture_flags;
        bsp::Container next = base;
        next.lumps[73].bytes.clear();
        next.lumps[73].bytes.reserve(vertices * 32);
        next.lumps[30].bytes.reserve(vertices * 24);
        const auto by_id = objects(document);
        std::vector<WaterVertex32> records;
        records.reserve(65535);
        std::size_t cursor = 0;
        for (std::size_t mp = 0; mp < base.lumps[80].bytes.size(); mp += 28)
        {
            cancel(o);
            const auto count = u16(base.lumps[80].bytes, mp + 4);
            const auto sort = std::size_t(u16(base.lumps[80].bytes, mp + 22)) * 12;
            const auto material = u16(base.lumps[82].bytes, sort);
            texture_flags[material] |= plan.texture_flags[mp / 28];
            if (plan.sky[mp / 28])
            {
                sky_materials.insert(material);
                const auto sky_base = sky_stream.size() / 20;
                sky_stream.insert(sky_stream.end(), base.lumps[71].bytes.begin() + cursor * 3 * 20,
                                  base.lumps[71].bytes.begin() + (cursor + count) * 3 * 20);
                put(next.lumps[80].bytes, mp + 24, plan.flags[mp / 28]);
                next.lumps[80].bytes[mp + 10] = 0;
                put(next.lumps[82].bytes, sort + 8, std::uint32_t(sky_base));
                cursor += count;
                continue;
            }
            ordinary_materials.insert(material);
            records.clear();
            for (std::size_t t = 0; t < count; ++t, ++cursor)
            {
                if ((cursor & 1023) == 0)
                    cancel(o);
                const TerrainMesh *mesh{};
                const auto &source = triangle(bindings, cursor, by_id, mesh);
                const auto corners = corner_tangents(*mesh, source);
                for (unsigned j = 0; j < 3; ++j)
                {
                    const auto index = cursor * 3 + j;
                    const auto &v = mesh->vertices[source.indices[j]];
                    append_point(next.lumps[30].bytes, corners.direction[j]);
                    WaterVertex32 record;
                    record.position_index = u32(base.lumps[71].bytes, index * 20);
                    record.normal_index = u32(base.lumps[71].bytes, index * 20 + 4);
                    record.uv_at8 = v.uv;
                    record.color = v.color;
                    record.uv_at20 = std::array<double, 2>{.5, .5};
                    record.second_normal_with_sign =
                        std::uint32_t(vertices + index) | (corners.negative[j] ? 0x80000000u : 0);
                    records.push_back(record);
                }
            }
            Bytes encoded;
            if (!encode_water_vertices32(records, base.lumps[3].bytes.size() / 12, next.lumps[30].bytes.size() / 12,
                                         encoded, error, 65535))
                return false;
            next.lumps[73].bytes.insert(next.lumps[73].bytes.end(), encoded.begin(), encoded.end());
            put(next.lumps[80].bytes, mp + 24, plan.flags[mp / 28]);
            next.lumps[80].bytes[mp + 10] = 2;
        }
        need(cursor == bindings.triangles_view().size(), "Native32 upgrade lost source triangles");
        next.lumps[71].bytes = std::move(sky_stream);
        for (const auto material : sky_materials)
            need(!ordinary_materials.contains(material),
                 "Special sky and ordinary geometry cannot share one target texture descriptor");
        for (std::size_t p = 0; p < next.lumps[82].bytes.size(); p += 12)
            put(next.lumps[82].bytes, p + 2, sky_materials.contains(u16(next.lumps[82].bytes, p)) ? 0xffff : 0, 2);
        for (std::size_t p = 0; p < next.lumps[2].bytes.size(); p += 16)
            put(next.lumps[2].bytes, p + 12,
                texture_flags.contains(unsigned(p / 16)) ? texture_flags.at(unsigned(p / 16)) : 0x200u);
        WaterAtlasInfo atlas_info;
        if (!append_water_lightmap_atlas(next, native_fullbright_water_atlas(), atlas_info, error))
            return false;
        next.lumps[105].bytes = empty_realtime_lightmap_companions(next.lumps[83].bytes);
        for (unsigned i = 0; i < 128; ++i)
        {
            const bool owned =
                i == 2 || i == 30 || i == 71 || i == 73 || i == 80 || i == 82 || i == 83 || i == 98 || i == 105;
            if (!owned)
                need(same(base.lumps[i], next.lumps[i]),
                     "Native32 ABI correction modified unrelated collision/entity/prop/spatial data");
        }
        need(std::equal(base.lumps[30].bytes.begin(), base.lumps[30].bytes.end(), next.lumps[30].bytes.begin()),
             "Native32 ABI correction replaced source normal prefix");
        SourceWorldNative32Info verified;
        if (!validate_source_world_native32_analysis(document, bindings, admission, next, verified, error, o))
            return false;
        verified.output_bytes = source_bytes(next);
        need(verified.output_bytes <= 0x7fffffffu,
             "Native32 upgraded BSP exceeds signed BSP extent container admission");
        output = std::move(next);
        info = std::move(verified);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_source_world_native32_analysis(const Document &document, const BspSourceRenderBindings &bindings,
                                             const SourceWorldRenderAdmission &admission, const bsp::Container &image,
                                             SourceWorldNative32Info &output, std::string &error,
                                             SourceWorldNative32Options o)
{
    error.clear();
    try
    {
        options(o);
        const auto vertices = bindings.triangles_view().size() * 3;
        const auto plan = layout(bindings, image, o);
        need(vertices && image.lumps[73].version == 0 && !image.lumps[73].four_cc &&
                 image.lumps[73].bytes.size() == plan.ordinary_vertices * 32 &&
                 image.lumps[71].bytes.size() == (vertices - plan.ordinary_vertices) * 20 &&
                 image.lumps[30].bytes.size() == vertices * 12 + plan.ordinary_vertices * 12 &&
                 image.lumps[72].bytes.empty() && image.lumps[74].bytes.empty(),
             "Native32 target normal/tangent ownership or stream descriptor invalid");
        atlas(image);
        std::set<unsigned> sky_materials, ordinary_materials;
        std::map<unsigned, std::uint32_t> texture_flags;
        std::size_t sky_vertices = 0;
        for (std::size_t p = 0; p < image.lumps[80].bytes.size(); p += 28)
        {
            const bool sky = plan.sky[p / 28];
            const auto sort = std::size_t(u16(image.lumps[80].bytes, p + 22)) * 12;
            const auto material = u16(image.lumps[82].bytes, sort);
            (sky ? sky_materials : ordinary_materials).insert(material);
            texture_flags[material] |= plan.texture_flags[p / 28];
            need(u32(image.lumps[80].bytes, p + 24) == plan.flags[p / 28] &&
                     image.lumps[80].bytes[p + 10] == (sky ? 0 : 2),
                 "Target mesh does not select its measured ordinary32/specialsky20 ABI");
            need(u16(image.lumps[82].bytes, sort + 2) == (sky ? 0xffff : 0),
                 "Target material-sort atlas page disagrees with native vertex ABI");
            if (sky)
            {
                need(u32(image.lumps[82].bytes, sort + 8) == sky_vertices,
                     "Special sky stream vertex base is not independently owned");
                sky_vertices += u16(image.lumps[80].bytes, p + 4) * 3;
            }
        }
        for (auto material : sky_materials)
            need(!ordinary_materials.contains(material), "Special sky shares an ordinary texture descriptor");
        for (std::size_t p = 0; p < image.lumps[2].bytes.size(); p += 16)
            need(u32(image.lumps[2].bytes, p + 12) ==
                     (texture_flags.contains(unsigned(p / 16)) ? texture_flags.at(unsigned(p / 16)) : 0x200u),
                 "Target texture vertex selector disagrees with ordinary/specialsky ABI");
        SourceWorldNative32Info info;
        {
            auto projection = unlit_projection(image, vertices, true);
            if (!validate_source_world_render_analysis(document, bindings, admission, projection, info.render, error,
                                                       o))
                return false;
        }
        const auto by_id = objects(document);
        const auto &stream = image.lumps[73].bytes;
        for (std::size_t t = 0; t < plan.ordinary_vertices / 3; ++t)
        {
            if ((t & 1023) == 0)
                cancel(o);
            const TerrainMesh *mesh{};
            const auto &source = triangle(bindings, t, by_id, mesh);
            const auto corners = corner_tangents(*mesh, source);
            for (unsigned j = 0; j < 3; ++j)
            {
                const auto index = t * 3 + j, at = index * 32;
                need(u32(stream, at + 20) == 0x3f000000 && u32(stream, at + 24) == 0x3f000000,
                     "Native32 fullbright secondary UV must be explicit page center");
                const auto packed = u32(stream, at + 28);
                need((packed & 0x7fffffffu) == vertices + index,
                     "Native32 tangent index escaped its owned normal tail");
                const auto tangent = point(image.lumps[30].bytes, (vertices + index) * 12);
                const auto &v = mesh->vertices[source.indices[j]];
                const Vec3 normal{v.normal.x, v.normal.y, v.normal.z};
                need(std::isfinite(length(tangent)) && std::abs(length(tangent) - 1) < 1e-4 &&
                         std::abs(dot(normal, tangent)) < 1e-4 && dot(corners.direction[j], tangent) > .99999 &&
                         bool(packed & 0x80000000u) == corners.negative[j],
                     "Native32 tangent direction/orthogonality/handedness differs from the source tangent or "
                     "primary UV basis");
            }
        }
        info.original_normals = vertices;
        info.tangent_vertices = plan.ordinary_vertices;
        info.collision_preserved = !image.lumps[18].bytes.empty() || !image.lumps[19].bytes.empty();
        info.output_bytes = source_bytes(image);
        output = std::move(info);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_map_source_world_native32_analysis_cli(const std::vector<std::string> &args)
{
    const bool source_rtl = args.size() == 8 && args.back() == "--source-rtl-analysis";
    const bool source_sky = source_rtl || (args.size() == 8 && args.back() == "--source-sky-only-analysis");
    need(
        (args.size() == 6 || args.size() == 7 || source_sky) && args[0] == "map-source-world-render-native32-analysis",
        "Usage: map-source-world-render-native32-analysis INPUT.rmap INPUT.rattrs MATERIAL_BINDINGS.json "
        "INPUT_UNLIT.bsp NEW_OUTPUT.bsp [PINNED_SOURCE.bsp [--source-sky-only-analysis|--source-rtl-analysis]]");
    const auto project_storage = file_view(path_utf8(args[1]));
    const auto project = project_storage->span();
    const auto sidecar_storage = file_view(path_utf8(args[2]));
    const auto sidecar = sidecar_storage->span();
    Document document;
    std::string error;
    need(!project.empty(), "Native32 source project is empty");
    if (!parse_project(std::string_view(reinterpret_cast<const char *>(project.data()), project.size()), document,
                       error))
        throw Error(error);
    auto attrs = std::make_shared<BspImportRenderAttributes>();
    if (!parse_bsp_import_render_attributes(sidecar, *attrs, error))
        throw Error(error);
    BspSourceRenderBindings bindings;
    if (!build_bsp_source_render_bindings(document, attrs, bindings, error))
        throw Error(error);
    SourceWorldRenderAdmission admission;
    if (!load_source_world_render_admission(path_utf8(args[3]), attrs->source_sha256, admission, error))
        throw Error(error);
    const auto materials = verify_material_abi(path_utf8(args[3]));
    SourceWorldNative32Options o;
    o.wldc_native32_verified = true;
    StoragePtr pinned_storage;
    std::span<const std::uint8_t> pinned_source;
    if (args.size() >= 7)
    {
        auto categories = std::make_shared<SourceWorldRenderCategories>();
        pinned_storage = file_view(path_utf8(args[6]));
        pinned_source = pinned_storage->span();
        if (!read_source_world_render_categories(pinned_source, bindings, *categories, error))
            throw Error(error);
        for (const auto &mesh : attrs->meshes)
            if (mesh.source_mesh >= categories->source_boundaries[2])
                need(materials.sky.contains(lower(mesh.source_material)),
                     "Special source tail lacks an explicit verified native20 sky material binding");
        o.categories = std::move(categories);
        o.special_sky_native20_verified = true;
    }
    bsp::Container base;
    if (!bsp::parse_container(file_view(path_utf8(args[4]))->span(), base, error))
        throw Error(error);
    bsp::Container output;
    SourceWorldNative32Info info;
    if (!upgrade_source_world_native32_analysis(document, bindings, admission, base, output, info, error, o))
        throw Error(error);
    SourceSkyTransferOptions sky_options;
    static_cast<SourceWorldNative32Options &>(sky_options) = o;
    sky_options.allow_sky_only_analysis = source_sky;
    sky_options.transfer_source_realtime_lights = source_rtl;
    if (source_sky)
        sky_options.unlit_no_atlas_materials = materials.unused;
    SourceSkyTransferInfo sky_info;
    if (source_sky)
    {
        bsp::Container lit;
        if (!transfer_source_sky_lightmaps_analysis(document, bindings, admission, pinned_source, output, lit, sky_info,
                                                    error, sky_options))
            throw Error(error);
        output = std::move(lit);
        info.profile = sky_info.profile;
    }
    Bytes bytes;
    if (!bsp::encode_container(output, bytes, error))
        throw Error(error);
    {
        bsp::Container readback;
        SourceWorldNative32Info proof;
        if (!bsp::parse_container(bytes, readback, error))
            throw Error(error);
        if (source_sky)
        {
            SourceSkyTransferInfo sky_proof;
            if (!validate_source_sky_lightmaps_analysis(document, bindings, admission, pinned_source, readback,
                                                        sky_proof, error, sky_options))
                throw Error(error);
        }
        else if (!validate_source_world_native32_analysis(document, bindings, admission, readback, proof, error, o))
            throw Error(error);
    }
    const auto path = path_utf8(args[5]);
    const auto h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(h != INVALID_HANDLE_VALUE, "Cannot exclusively create fresh native32 analysis BSP");
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{h};
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto count = DWORD(std::min<std::size_t>(1024 * 1024, bytes.size() - at));
        DWORD written{};
        need(WriteFile(h, bytes.data() + at, count, &written, nullptr) && written == count,
             "Native32 analysis write failed; incomplete fresh file retained");
        at += count;
    }
    need(FlushFileBuffers(h), "Cannot flush native32 analysis BSP");
    std::cout << "{\"schema\":\"resource-source-world-native32-analysis-v1\",\"profile\":" << json_string(info.profile)
              << ",\"analysis_only\":true,\"source_sha256\":" << json_string(attrs->source_sha256)
              << ",\"binding_lineage\":" << json_string(bindings.lineage())
              << ",\"material_receipt_sha256\":" << json_string(admission.material_receipt_sha256)
              << ",\"sha256\":" << json_string(sha256_hex(bytes)) << ",\"output\":" << json_string(path_text(path))
              << ",\"bytes\":" << bytes.size() << ",\"triangles\":" << info.render.triangles
              << ",\"compared_vertices\":" << info.render.compared_vertices
              << ",\"tangent_vertices\":" << info.tangent_vertices
              << ",\"collision_preserved\":" << (info.collision_preserved ? "true" : "false")
              << ",\"source_sky_preserved\":" << (source_sky ? "true" : "false")
              << ",\"source_uvs_preserved\":" << (source_sky ? "true" : "false")
              << ",\"source_realtime_preserved\":" << (source_rtl ? "true" : "false")
              << ",\"source_realtime_bytes_unconverted\":" << sky_info.source_realtime_bytes_unconverted
              << ",\"source_world_lights\":" << sky_info.world_lights
              << ",\"source_active_light_references\":" << sky_info.active_light_references
              << ",\"source_placeholder_light_references\":" << sky_info.placeholder_light_references
              << ",\"maximum_visibility_compression_error\":" << sky_info.maximum_visibility_error
              << ",\"source_lighting_preserved\":false,\"engine_ready\":false,\"source_mesh_render_metadata\":[";
    bool comma = false;
    std::map<std::pair<std::string, std::uint32_t>, std::pair<std::size_t, std::size_t>> histogram;
    for (const auto &mesh : attrs->meshes)
    {
        if (comma)
            std::cout << ',';
        comma = true;
        std::cout << "{\"source_mesh\":" << mesh.source_mesh << ",\"material\":" << json_string(mesh.source_material)
                  << ",\"flags\":" << mesh.mesh_flags << ",\"triangles\":" << mesh.source_triangle_ordinals.size()
                  << '}';
        auto &count = histogram[{mesh.source_material, mesh.mesh_flags}];
        ++count.first;
        count.second += mesh.source_triangle_ordinals.size();
    }
    std::cout << "],\"source_material_render_histogram\":[";
    comma = false;
    for (const auto &[key, count] : histogram)
    {
        if (comma)
            std::cout << ',';
        comma = true;
        std::cout << "{\"material\":" << json_string(key.first) << ",\"flags\":" << key.second
                  << ",\"meshes\":" << count.first << ",\"triangles\":" << count.second << '}';
    }
    std::cout << "]}\n";
    return 0;
}
}
