// Original BSP append from measured native S3 water mesh and vertex contracts.
#include "modules/ReBuild/map_water_format.hpp"
#include "foundation/core.hpp"
#include "formats/map_lighting_volumes.hpp"
#include "modules/ReBuild/map_water_bsp_render.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "modules/ReBuild/map_water_vertex.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <set>
namespace rsr::map::bsp
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw Error(why);
}
std::uint16_t get16(const Bytes &b, std::size_t at)
{
    need(at <= b.size() && 2 <= b.size() - at, "Water render uint16 is out of bounds");
    return std::uint16_t(b[at]) | (std::uint16_t(b[at + 1]) << 8);
}
std::uint32_t get32(const Bytes &b, std::size_t at)
{
    return get16(b, at) | (std::uint32_t(get16(b, at + 2)) << 16);
}
void put32(Bytes &b, std::size_t at, std::uint32_t value)
{
    need(at <= b.size() && 4 <= b.size() - at, "Water render patch is out of bounds");
    for (unsigned n = 0; n < 4; ++n)
        b[at + n] = std::uint8_t(value >> (n * 8));
}
void u16(Bytes &b, std::uint16_t value)
{
    b.push_back(std::uint8_t(value));
    b.push_back(std::uint8_t(value >> 8));
}
void u32(Bytes &b, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        b.push_back(std::uint8_t(value >> (n * 8)));
}
void f32(Bytes &b, double value)
{
    float encoded = float(value);
    need(std::isfinite(value) && std::isfinite(encoded), "Water render float32 value is invalid");
    u32(b, std::bit_cast<std::uint32_t>(encoded));
}
void point(Bytes &b, Vec3 p)
{
    f32(b, p.x);
    f32(b, p.y);
    f32(b, p.z);
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
}
bool append_water_bsp_render(const WaterRenderPlan &plan, std::span<const WaterRenderMeshBinding> bindings,
                             Container &image, GeometryInfo &geometry, WaterBspRenderInfo &out, std::string &error,
                             std::size_t budget)
{
    error.clear();
    try
    {
        constexpr std::uint32_t mesh_flags = 0x00103210, texture_flags = 0x00003210;
        constexpr auto profile = vertex_profile47(mesh_flags);
        static_assert(profile.lump == 0x49 && profile.stride == 32 && profile.index == 2);
        need(image.version == 47 && image.max_lump == 127,
             "Water render requires BSP47 with 128 lumps"); /* budget is the caller's output-byte cap (default: free
      memory sampled at the call). Re-sampling free memory here made the default spuriously fail whenever free memory
      dropped between the two reads; every size check below is overflow-safe against budget, and real allocation failure
      still throws. */
        need(budget != 0, "Water render output budget is invalid");
        need(!plan.surfaces.empty() && bindings.size() == plan.surfaces.size(),
             "Water render requires at least one surface, each with an explicit binding");
        constexpr std::array<unsigned, 10> owned{2, 3, 0x1e, 0x49, 0x4f, 0x50, 0x51, 0x52, 0x0e, 0x7b};
        std::array<Lump, 10> staged;
        std::size_t total = 0;
        for (std::size_t n = 0; n < owned.size(); ++n)
        {
            const auto &source = image.lumps[owned[n]];
            need(source.four_cc == 0, "Water append cannot modify compressed owned lumps");
            need(source.bytes.size() <= budget - total, "Water render base exceeds byte budget");
            total += source.bytes.size();
            staged[n] = source;
        }
        auto &textures = staged[0].bytes;
        auto &positions = staged[1].bytes;
        auto &normals = staged[2].bytes;
        auto &vertices = staged[3].bytes;
        auto &indices = staged[4].bytes;
        auto &meshes = staged[5].bytes;
        auto &bounds = staged[6].bytes;
        auto &sorts = staged[7].bytes;
        auto &model = staged[8].bytes;
        auto &level = staged[9].bytes;
        need(textures.size() % 16 == 0 && positions.size() % 12 == 0 && normals.size() % 12 == 0 &&
                 vertices.size() % 32 == 0 && indices.size() % 2 == 0 && meshes.size() % 28 == 0 &&
                 bounds.size() % 32 == 0 && sorts.size() % 12 == 0,
             "Water render base record alignment is invalid");
        auto old_meshes = meshes.size() / 28;
        need(old_meshes == geometry.meshes.size() && bounds.size() / 32 == old_meshes &&
                 model.size() == 64 && level.size() == 36,
             "Water render world model/mesh metadata is inconsistent");
        need(get32(model, 24) == 0 && get32(model, 28) == old_meshes,
             "Water render requires one canonical world mesh range");
        for (unsigned n = 0; n < 3; ++n)
            need(get32(level, n * 4) == old_meshes, "Water append requires an initial single opaque LevelInfo group");
        need(get32(level, 16) == 0 && get32(level, 32) == leading_model_rows(model),
             "Water append cannot relocate existing static props or submodels");
        need(old_meshes + plan.surfaces.size() <= water_format::u16_index_max &&
                 sorts.size() / 12 + plan.surfaces.size() <= water_format::u16_index_max,
             "Water mesh/sort index limit exceeded");
        std::string atlas_error;
        if (!validate_water_lightmap_atlas(image, atlas_error))
            throw Error(atlas_error);
        need(!image.lumps[0x53].bytes.empty(), "Water vertex conversion requires an existing validated lightmap atlas");
        need(textures.size() / 16 <= 2048, "Water texture-data catalog exceeds the engine limit of 2048 records");
        auto pages = image.lumps[0x53].bytes.size() / 8;
        need(pages <= 32768, "Water lightmap page count exceeds signed16");
        std::set<std::uint32_t> solid_materials;
        for (std::size_t i = 0; i < old_meshes; ++i)
        {
            auto sort = get16(meshes, i * 28 + 22);
            need(sort < sorts.size() / 12, "Base mesh material sort is invalid");
            solid_materials.insert(get16(sorts, sort * 12));
        }
        std::vector<std::size_t> order(plan.surfaces.size());
        std::iota(order.begin(), order.end(), 0);
        for (std::size_t i = 0; i < order.size(); ++i)
        {
            const auto &binding = bindings[i];
            need(binding.range_ordinal < 3 && binding.lightmap_index >= 0 &&
                     std::size_t(binding.lightmap_index) < pages && binding.vertices.has_value() &&
                     binding.mesh_bytes10_21.has_value() && binding.sort_words4_6.has_value(),
                 "Water mesh requires explicit range,lightmap,vertex and preserved metadata bindings");
            need((*binding.sort_words4_6)[1] == 3, "Water quad material-sort inclusive last-vertex span must be3");
            need((*binding.mesh_bytes10_21)[0] == 2, "Water mesh metadata selector is not the measured32B profile");
            need(plan.surfaces[i].texture_data_index < textures.size() / 16 &&
                     !solid_materials.contains(plan.surfaces[i].texture_data_index),
                 "Water texture-data row is missing or also used by a solid mesh");
        }
        std::stable_sort(order.begin(), order.end(),
                         [&](auto a, auto b) { return bindings[a].range_ordinal < bindings[b].range_ordinal; });
        GeometryInfo next = geometry;
        WaterBspRenderInfo result;
        result.first_mesh = old_meshes;
        result.surface_mesh_indices.resize(order.size());
        std::array<std::size_t, 3> counts{};
        for (auto source_index : order)
        {
            const auto &surface = plan.surfaces[source_index];
            const auto &binding = bindings[source_index];
            need(surface.object != 0 && surface.indices == std::array<std::uint16_t, 6>{0, 1, 2, 0, 2, 3},
                 "Water surface identity or canonical top-face triangles are invalid");
            auto first_position = positions.size() / 12, first_normal = normals.size() / 12,
                 first_vertex = vertices.size() / 32;
            need(first_position + 4 <= INT32_MAX && first_normal + 8 <= INT32_MAX && first_vertex <= UINT32_MAX,
                 "Water vertex table indices exceed native limits");
            const auto bounds_row = mesh_bounds_row(surface.vertices, [](const auto &vertex) {
                return std::array<double, 3>{vertex.position.x, vertex.position.y, vertex.position.z};
            });
            std::array<WaterVertex32, 4> encoded;
            CompileBounds mesh_bounds{surface.vertices[0].position, surface.vertices[0].position};
            for (std::size_t i = 0; i < 4; ++i)
            {
                const auto &vertex = surface.vertices[i];
                const auto &given = (*binding.vertices)[i];
                need(std::isfinite(length(vertex.normal)) && std::abs(length(vertex.normal) - 1) < 1e-5 &&
                         std::isfinite(length(given.tangent)) && std::abs(length(given.tangent) - 1) < 1e-5 &&
                         std::abs(dot(vertex.normal, given.tangent)) < 1e-5,
                     "Water normal/tangent basis is invalid");
                for (double coordinate : {vertex.position.x, vertex.position.y, vertex.position.z})
                    // Stored as float32: exact finite float32 is the format bound (no extra coordinate cap).
                    need(std::isfinite(coordinate) && std::isfinite(float(coordinate)) &&
                             double(float(coordinate)) == coordinate,
                         "Water surface positions must be exact bounded float32");
                point(positions, vertex.position);
                point(normals, vertex.normal);
                point(normals, given.tangent);
                auto &record = encoded[i];
                record.position_index = static_cast<std::uint32_t>(first_position + i);
                record.normal_index = static_cast<std::uint32_t>(first_normal + i * 2);
                record.uv_at8 = vertex.uv;
                record.uv_at20 = given.uv_at20;
                record.color = given.color;
                record.second_normal_with_sign =
                    static_cast<std::uint32_t>(first_normal + i * 2 + 1) | (given.tangent_sign ? 0x80000000u : 0);
                extend(mesh_bounds, vertex.position);
                extend(next.world_bounds, vertex.position);
            }
            Bytes vertex_bytes;
            std::string detail;
            need(encode_water_vertices32(encoded, positions.size() / 12, normals.size() / 12, vertex_bytes, detail, 4),
                 detail.c_str());
            vertices.insert(vertices.end(), vertex_bytes.begin(), vertex_bytes.end());
            auto first_index = indices.size() / 2;
            need(first_index <= UINT32_MAX, "Water mesh triangle offset exceeds uint32");
            // Authored plan order faces the stored normal counterclockwise; emit the S3 clockwise front-face order
            // (same convention as the solid-world emitter) or the surface is back-face culled from its visible side.
            std::array<std::uint16_t, 6> native_indices{};
            std::string winding_error;
            need(water_native_draw_indices(surface, native_indices, winding_error), winding_error.c_str());
            for (auto index : native_indices)
            {
                need(index < 4, "Water top-face index is invalid");
                u16(indices, index);
            }
            auto sort_index = sorts.size() / 12;
            u16(sorts, static_cast<std::uint16_t>(surface.texture_data_index));
            u16(sorts, static_cast<std::uint16_t>(binding.lightmap_index));
            u16(sorts, (*binding.sort_words4_6)[0]);
            u16(sorts, (*binding.sort_words4_6)[1]);
            u32(sorts, static_cast<std::uint32_t>(first_vertex));
            u32(meshes, static_cast<std::uint32_t>(first_index));
            u16(meshes, 2);
            u16(meshes, 0);
            u16(meshes, 3);
            auto mesh_bytes = *binding.mesh_bytes10_21;
            mesh_bytes[1] = mesh_cubemap_row(image, bounds_row.center);
            meshes.insert(meshes.end(), mesh_bytes.begin(), mesh_bytes.end());
            u16(meshes, static_cast<std::uint16_t>(sort_index));
            u32(meshes, mesh_flags);
            append_mesh_bounds(bounds, bounds_row);
            put32(textures, std::size_t(surface.texture_data_index) * 16 + 12, texture_flags);
            result.surface_mesh_indices[source_index] = static_cast<std::uint32_t>(next.meshes.size());
            next.meshes.push_back({mesh_bounds, first_index / 3, 2, surface.texture_data_index});
            next.render_vertices += 4;
            ++counts[binding.range_ordinal];
        }
        auto mesh_count = next.meshes.size();
        put32(model, 28, static_cast<std::uint32_t>(mesh_count));
        Bytes world_bounds;
        point(world_bounds, next.world_bounds.minimum);
        point(world_bounds, next.world_bounds.maximum);
        std::copy(world_bounds.begin(), world_bounds.end(), model.begin());
        std::size_t cumulative = old_meshes;
        for (unsigned i = 0; i < 3; ++i)
        {
            cumulative += counts[i];
            put32(level, i * 4, static_cast<std::uint32_t>(cumulative));
        }
        put32(level, 12, (static_cast<std::uint32_t>(mesh_count) + 63) & ~63u);
        total = 0;
        for (const auto &lump : staged)
        {
            need(lump.bytes.size() <= budget - total, "Water render append exceeds byte budget");
            total += lump.bytes.size();
        }
        std::size_t aggregate = 2064;
        for (unsigned id = 0; id < 128; ++id)
        {
            auto found = std::find(owned.begin(), owned.end(), id);
            const auto &bytes =
                found == owned.end() ? image.lumps[id].bytes : staged[std::size_t(found - owned.begin())].bytes;
            need(aggregate <= budget && bytes.size() <= budget - aggregate, "Complete water BSP exceeds byte budget");
            aggregate = (aggregate + bytes.size() + 3) & ~std::size_t(3);
            need(aggregate <= budget, "Water BSP alignment exceeds byte budget");
        }
        result.added_meshes = order.size();
        result.added_vertices = order.size() * 4;
        result.warnings = {
            "Measured S3 depth-blend water profile emitted; shader/atlas binding and native loading remain unvalidated",
            "Explicit LevelInfo range ordinals supplied by caller; semantic range names are not inferred",
            "Collision,portal/cell and leaf-water data are unchanged; combine only through a validated water pipeline"};
        for (auto &warning : result.warnings)
            next.warnings.push_back(warning);
        next.engine_ready = false;
        next.profile = "s3-stock-depth-blend-water-render-experimental";
        for (std::size_t i = 0; i < owned.size(); ++i)
            image.lumps[owned[i]] = std::move(staged[i]);
        geometry = std::move(next);
        out = std::move(result);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
}
