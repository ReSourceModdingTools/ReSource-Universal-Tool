#include "modules/ReBuild/map_water_format.hpp"
#include "modules/ReBuild/map_water_pipeline.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated water pipeline uint16");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
void put(Bytes &b, std::size_t p, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        b.at(p + n) = std::uint8_t(value >> (n * 8));
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(u32(b, p)), std::bit_cast<float>(u32(b, p + 4)), std::bit_cast<float>(u32(b, p + 8))};
}
bool equal(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool contains(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
void prefix(const Bytes &before, const Bytes &after)
{
    need(after.size() >= before.size() && std::equal(before.begin(), before.end(), after.begin()),
         "Water pipeline changed an existing geometry stream prefix");
}
std::string texture_name(const bsp::Container &image, std::size_t material)
{
    auto at = std::size_t(u32(image.lumps[2].bytes, material * 16));
    auto &names = image.lumps[0xf].bytes;
    need(at < names.size(), "Missing base material name");
    auto end = at;
    while (end < names.size() && names[end])
    {
        ++end;
    }
    need(end < names.size(), "Unterminated base material name");
    return {names.begin() + static_cast<std::ptrdiff_t>(at), names.begin() + static_cast<std::ptrdiff_t>(end)};
}
void verify_base(const CompileResult &scene, const bsp::GeometryInfo &geometry, const bsp::Container &image)
{
    need(scene.materials.size() == image.lumps[2].bytes.size() / 16, "Scene/base material counts differ");
    for (std::size_t i = 0; i < scene.materials.size(); ++i)
    {
        auto name = scene.materials[i].name;
        if (name.rfind("textures/", 0) == 0)
            name.erase(0, 9);
        std::replace(name.begin(), name.end(), '/', '\\');
        need(texture_name(image, i) == name && u32(image.lumps[2].bytes, i * 16 + 4) == scene.materials[i].width &&
                 u32(image.lumps[2].bytes, i * 16 + 8) == scene.materials[i].height,
             "Scene/base material identity or dimensions differ");
    }
    need(geometry.meshes.size() == image.lumps[0x50].bytes.size() / 28 &&
             image.lumps[0x51].bytes.size() == geometry.meshes.size() * 32 &&
             contains({point(image.lumps[0xe].bytes, 0), point(image.lumps[0xe].bytes, 12)}, geometry.world_bounds),
         "Base host geometry metadata differs from world model");
    for (std::size_t i = 0; i < geometry.meshes.size(); ++i)
    {
        auto &mesh = geometry.meshes[i];
        auto center = point(image.lumps[0x51].bytes, i * 32), extent = point(image.lumps[0x51].bytes, i * 32 + 16);
        auto sort = u16(image.lumps[0x50].bytes, i * 28 + 22);
        need(contains({center - extent, center + extent}, mesh.bounds) &&
                 u32(image.lumps[0x50].bytes, i * 28) / 3 == mesh.first_triangle &&
                 u16(image.lumps[0x50].bytes, i * 28 + 4) == mesh.triangle_count &&
                 u16(image.lumps[0x52].bytes, std::size_t(sort) * 12) == mesh.material,
             "Base mesh bounds/range/material metadata differs");
    }
}
constexpr std::array<unsigned, 16> spatial_ids{0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                               0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
void verify_spatial(const bsp::Container &image, const bsp::GeometryInfo &geometry, const WaterPipelineInfo &info)
{
    WaterPortalEncoding expected;
    std::string error;
    need(encode_water_spatial(info.partition, geometry, expected, error),
         "Water pipeline partition fails spatial validation");
    auto &nodes = expected.lumps[0x6a].bytes;
    for (std::size_t p = 0; p < nodes.size(); p += 8)
    {
        auto index = u32(nodes, p);
        if (index != 0xffffffffu)
            put(nodes, p, static_cast<std::uint32_t>(info.plane_base + index));
    }
    auto &portals = expected.lumps[0x6c].bytes;
    for (std::size_t p = 0; p < portals.size(); p += 12)
        put(portals, p + 8, static_cast<std::uint32_t>(info.plane_base + u32(portals, p + 8)));
    for (auto id : spatial_ids)
        need(image.lumps[id].bytes == expected.lumps[id].bytes && image.lumps[id].version == 0 &&
                 !image.lumps[id].four_cc,
             "Water pipeline spatial data differs from validated final-mesh partition");
    auto &planes = image.lumps[1].bytes;
    need(info.plane_base <= planes.size() / 16 &&
             planes.size() - info.plane_base * 16 == expected.lumps[1].bytes.size(),
         "Water pipeline plane count mismatch");
    need(std::equal(expected.lumps[1].bytes.begin(), expected.lumps[1].bytes.end(),
                    planes.begin() + static_cast<std::ptrdiff_t>(info.plane_base * 16)),
         "Water pipeline relocated plane data differs");
}
void verify(const CompileResult &scene, const bsp::Container &base, const bsp::Container &image,
            const bsp::GeometryInfo &geometry, const WaterRenderPlan &plan,
            std::span<const bsp::WaterRenderMeshBinding> bindings, std::span<const std::uint32_t> opaque,
            const WaterPipelineInfo &info)
{
    std::string error;
    need(bsp::validate_mixed_water_collision(image, error), "Water pipeline mixed collision validation failed");
    need(validate_water_lightmap_atlas(image, error), "Water pipeline lightmap validation failed");
    need(validate_water_leaf_records(image, error), "Water pipeline leaf-water validation failed");
    verify_spatial(image, geometry, info);
    auto count = scene.water_volumes.size(), oldmeshes = base.lumps[0x50].bytes.size() / 28;
    need(image.lumps[0x50].bytes.size() == (oldmeshes + count) * 28 && geometry.meshes.size() == oldmeshes + count &&
             image.lumps[0x24].bytes.size() == count * 12,
         "Water pipeline cross-component counts differ");
    need(info.render.surface_mesh_indices.size() == count, "Water surface-to-mesh mapping is incomplete");
    for (auto id : {3, 0x1e, 0x49, 0x4f, 0x50, 0x51, 0x52, 0x13})
        prefix(base.lumps[id].bytes, image.lumps[id].bytes);
    prefix(base.lumps[1].bytes, image.lumps[1].bytes);
    need(image.lumps[3].bytes.size() == base.lumps[3].bytes.size() + count * 48 &&
             image.lumps[0x1e].bytes.size() == base.lumps[0x1e].bytes.size() + count * 96 &&
             image.lumps[0x49].bytes.size() == base.lumps[0x49].bytes.size() + count * 128,
         "Water pipeline appended vertex/normal counts differ");
    std::array<std::size_t, 3> ranges{};
    std::vector<bool> seen(count);
    for (std::size_t s = 0; s < count; ++s)
    {
        auto &surface = plan.surfaces[s];
        auto &binding = bindings[s];
        auto mesh = info.render.surface_mesh_indices[s];
        need(mesh >= oldmeshes && mesh < oldmeshes + count && !seen[mesh - oldmeshes],
             "Water mesh mapping repeats or crosses base meshes");
        seen[mesh - oldmeshes] = true;
        auto order = mesh - oldmeshes, at = std::size_t(mesh) * 28;
        need(binding.vertices && binding.mesh_bytes10_21 && binding.sort_words4_6 && binding.range_ordinal < 3,
             "Missing water verification bindings");
        ++ranges[binding.range_ordinal];
        auto &meshes = image.lumps[0x50].bytes;
        need(u32(meshes, at) == base.lumps[0x4f].bytes.size() / 2 + order * 6 && u16(meshes, at + 4) == 2 &&
                 u16(meshes, at + 6) == 0 && u16(meshes, at + 8) == 3 && u32(meshes, at + 24) == 0x103210,
             "Native32 water mesh fields differ from admitted quad profile");
        need(std::equal(binding.mesh_bytes10_21->begin(), binding.mesh_bytes10_21->end(),
                        meshes.begin() + static_cast<std::ptrdiff_t>(at + 10)),
             "Water mesh opaque metadata changed");
        auto sort = u16(meshes, at + 22);
        auto &sorts = image.lumps[0x52].bytes;
        need(u16(sorts, std::size_t(sort) * 12) == surface.texture_data_index &&
                 u16(sorts, std::size_t(sort) * 12 + 2) == info.atlas.page_index &&
                 u16(sorts, std::size_t(sort) * 12 + 4) == (*binding.sort_words4_6)[0] &&
                 u16(sorts, std::size_t(sort) * 12 + 6) == (*binding.sort_words4_6)[1],
             "Water material/lightmap sort routing differs");
        auto first = u32(sorts, std::size_t(sort) * 12 + 8);
        need(first == base.lumps[0x49].bytes.size() / 32 + order * 4,
             "Water vertex base differs from 32-byte stream ordinal");
        need(u32(image.lumps[2].bytes, std::size_t(surface.texture_data_index) * 16 + 12) == 0x3210,
             "Water texture flags differ");
        std::array<std::uint16_t, 6> native_indices{};
        std::string winding_error;
        need(water_native_draw_indices(surface, native_indices, winding_error), winding_error.c_str());
        for (std::size_t i = 0; i < 6; ++i)
            need(u16(image.lumps[0x4f].bytes, (base.lumps[0x4f].bytes.size() / 2 + order * 6 + i) * 2) ==
                     native_indices[i],
                 "Water top-face native draw index differs");
        for (std::size_t v = 0; v < 4; ++v)
        {
            auto vertex = (std::size_t(first) + v) * 32;
            auto position = u32(image.lumps[0x49].bytes, vertex), normal = u32(image.lumps[0x49].bytes, vertex + 4);
            auto expectedposition = base.lumps[3].bytes.size() / 12 + order * 4 + v,
                 expectednormal = base.lumps[0x1e].bytes.size() / 12 + order * 8 + v * 2;
            need(position == expectedposition && normal == expectednormal,
                 "Water vertex references incorrect position/normal tables");
            need(equal(point(image.lumps[3].bytes, std::size_t(position) * 12), surface.vertices[v].position) &&
                     equal(point(image.lumps[0x1e].bytes, std::size_t(normal) * 12), surface.vertices[v].normal),
                 "Water top-face position/normal data changed");
            auto &given = (*binding.vertices)[v];
            Vec3 tangent{float(given.tangent.x), float(given.tangent.y), float(given.tangent.z)};
            need(equal(point(image.lumps[0x1e].bytes, (std::size_t(normal) + 1) * 12), tangent),
                 "Water tangent normal-table entry differs");
            auto second = u32(image.lumps[0x49].bytes, vertex + 28);
            need(second == (std::uint32_t(normal + 1) | (given.tangent_sign ? 0x80000000u : 0)),
                 "Water tangent sign/index differs");
            for (std::size_t lane = 0; lane < 2; ++lane)
            {
                need(u32(image.lumps[0x49].bytes, vertex + 8 + lane * 4) ==
                             std::bit_cast<std::uint32_t>(float(surface.vertices[v].uv[lane])) &&
                         u32(image.lumps[0x49].bytes, vertex + 20 + lane * 4) ==
                             std::bit_cast<std::uint32_t>(float(given.uv_at20[lane])),
                     "Water UV8/UV20 roles changed");
            }
            for (std::size_t lane = 0; lane < 4; ++lane)
                need(image.lumps[0x49].bytes[vertex + 16 + lane] == given.color[lane], "Water color channel changed");
        }
        need(u32(image.lumps[0x24].bytes, s * 12) ==
                     std::bit_cast<std::uint32_t>(float(scene.water_volumes[s].bounds.maximum.z)) &&
                 u32(image.lumps[0x24].bytes, s * 12 + 4) == opaque[s] &&
                 u32(image.lumps[0x24].bytes, s * 12 + 8) == scene.water_volumes[s].material,
             "Water leaf height/opaque/material route differs");
    }
    std::size_t cumulative = oldmeshes;
    for (std::size_t i = 0; i < 3; ++i)
    {
        cumulative += ranges[i];
        need(u32(image.lumps[0x7b].bytes, i * 4) == cumulative, "Water LevelInfo cumulative range differs");
    }
    need(u32(image.lumps[0xe].bytes, 28) == oldmeshes + count, "Water world mesh count differs");
    std::array<bool, 128> owned{};
    for (auto id : {1, 2, 3, 0xe, 0x10, 0x11, 0x12, 0x13, 0x1e, 0x24, 0x49, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x62, 0x69, 0x7b})
        owned[static_cast<std::size_t>(id)] = true;
    for (auto id : spatial_ids)
        owned[id] = true;
    for (std::size_t i = 0; i < 128; ++i)
        if (!owned[i])
            need(image.lumps[i].bytes == base.lumps[i].bytes && image.lumps[i].version == base.lumps[i].version &&
                     image.lumps[i].four_cc == base.lumps[i].four_cc,
                 "Water pipeline changed an unowned stream");
}
}
bool compile_water_pipeline(const CompileResult &scene, bsp::GeometryInfo &geometry, bsp::Container &image,
                            std::span<const bsp::WaterRenderMeshBinding> supplied,
                            std::span<const std::uint32_t> opaque, WaterPipelineInfo &info, std::string &error)
{
    error.clear();
    // Every stage failure names its stage, so a build never reports an empty water error.
    auto stage_failed = [&](const char *stage) {
        error = std::string("Water ") + stage + (error.empty() ? " stage failed without a reason" : ": " + error);
        return false;
    };
    try
    {
        need(scene.success, "Water pipeline requires successful scene compilation");
        if (!bsp::validate_candidate(image, error))
            return stage_failed("base candidate");
        auto count = scene.water_volumes.size();
        need(supplied.size() == count && opaque.size() == count,
             "Water pipeline requires one explicit binding and opaque word per volume");
        if (!count)
        {
            info = {};
            return true;
        }
        need(!scene.world_triangles.empty(), "Water pipeline requires actual SOLID base geometry");
        verify_base(scene, geometry, image);
        std::vector<bsp::WaterBspCollisionBox> collision;
        std::vector<WaterPartitionVolume> volumes;
        std::vector<WaterLeafRecord> rows;
        for (std::size_t i = 0; i < count; ++i)
        {
            auto &water = scene.water_volumes[i];
            need(water.material < scene.materials.size() && water.material <= water_format::u16_index_max,
                 "Fluid material slot is invalid");
            need(water.bounds.minimum.x > geometry.world_bounds.minimum.x &&
                     water.bounds.minimum.y > geometry.world_bounds.minimum.y &&
                     water.bounds.minimum.z > geometry.world_bounds.minimum.z &&
                     water.bounds.maximum.x < geometry.world_bounds.maximum.x &&
                     water.bounds.maximum.y < geometry.world_bounds.maximum.y &&
                     water.bounds.maximum.z < geometry.world_bounds.maximum.z,
                 "Water requires a dry envelope on every side of the final world");
            collision.push_back({water.bounds, static_cast<std::uint16_t>(water.material), 0});
            volumes.push_back({water.bounds, static_cast<std::int16_t>(i)});
            rows.push_back({water.bounds.maximum.z, water.material, opaque[i]});
        }
        bsp::Container staged = image;
        auto nextgeometry = geometry;
        WaterPipelineInfo result;
        result.plane_base = image.lumps[1].bytes.size() / 16;
        if (!bsp::append_water_bsp_collision(staged, collision, result.collision, error))
            return stage_failed("collision");
        if (!append_water_lightmap_atlas(staged, native_fullbright_water_atlas(), result.atlas, error))
            return stage_failed("lightmap atlas");
        need(result.atlas.page_index <= std::size_t(water_format::s16_max),
             "Water atlas page exceeds signed16 sort field");
        std::vector<bsp::WaterRenderMeshBinding> bindings(supplied.begin(), supplied.end());
        for (auto &b : bindings)
            b.lightmap_index = static_cast<std::int16_t>(result.atlas.page_index);
        WaterRenderPlan plan;
        if (!plan_water_render_surfaces(scene, plan, error))
            return stage_failed("render plan");
        if (!bsp::append_water_bsp_render(plan, bindings, staged, nextgeometry, result.render, error))
            return stage_failed("render");
        if (!partition_water_cells(nextgeometry.world_bounds, volumes, result.partition, error))
            return stage_failed("cell partition");
        if (!emit_water_spatial(result.partition, nextgeometry, staged, error))
            return stage_failed("spatial");
        if (!emit_water_leaf_records(rows, staged, error))
            return stage_failed("leaf records");
        verify(scene, image, staged, nextgeometry, plan, bindings, opaque, result);
        Bytes bytes;
        if (!bsp::encode_container(staged, bytes, error))
            return stage_failed("encode");
        bsp::Container readback;
        if (!bsp::parse_container(bytes, readback, error))
            return stage_failed("readback");
        verify(scene, image, readback, nextgeometry, plan, bindings, opaque, result);
        for (std::size_t i = 0; i < 128; ++i)
            need(readback.lumps[i].bytes == staged.lumps[i].bytes &&
                     readback.lumps[i].version == staged.lumps[i].version &&
                     readback.lumps[i].four_cc == staged.lumps[i].four_cc,
                 "Water pipeline full-container readback changed data");
        result.collision_ready = result.spatial_ready = result.leaf_records_ready = result.surface_ready =
            result.structural_ready = true;
        result.warnings = {
            "Water surface/collision/atlas/cell/leaf components passed structural cross-lump and encoded readback "
            "checks",
            "Caller supplied explicit mesh range/opaque metadata; provider residency and above/below-water rendering "
            "still require engine validation",
            "Native fullbright atlas is fallback-quality lighting, not a scene light bake; no game-ready publication "
            "is claimed"};
        nextgeometry.collision_nodes = staged.lumps[0x12].bytes.size() / 64;
        nextgeometry.collision_leaf_dwords = staged.lumps[0x13].bytes.size() / 4;
        nextgeometry.profile = "s3-unlit-and-depth-blend-water-experimental";
        nextgeometry.full_physics_parity = false;
        nextgeometry.engine_ready = false;
        image = std::move(staged);
        geometry = std::move(nextgeometry);
        info = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
}
