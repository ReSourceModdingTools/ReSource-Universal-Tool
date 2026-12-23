#include "modules/ReBuild/map_water_format.hpp"
#include "modules/ReBuild/map_water_compiler.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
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
std::uint32_t word(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated water integration DWORD");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
void put(Bytes &b, std::size_t p, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(p + i) = std::uint8_t(value >> (i * 8));
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {std::bit_cast<float>(word(b, p)), std::bit_cast<float>(word(b, p + 4)),
            std::bit_cast<float>(word(b, p + 8))};
}
bool contains(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
std::string texture_name(const bsp::Container &image, std::size_t index)
{
    auto at = std::size_t(word(image.lumps[2].bytes, index * 16));
    auto &names = image.lumps[0xf].bytes;
    need(at < names.size(), "Missing water integration texture name");
    auto end = at;
    while (end < names.size() && names[end])
    {
        ++end;
    }
    need(end < names.size(), "Unterminated water integration texture name");
    return {names.begin() + static_cast<std::ptrdiff_t>(at), names.begin() + static_cast<std::ptrdiff_t>(end)};
}
std::string engine_name(std::string value)
{
    if (value.rfind("textures/", 0) == 0)
        value.erase(0, 9);
    std::replace(value.begin(), value.end(), '/', '\\');
    return value;
}
constexpr std::array<unsigned, 16> spatial_ids{0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                               0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
bool validate_spatial(const bsp::Container &image, const bsp::GeometryInfo &geometry, const WaterPartition &partition,
                      std::size_t plane_base, std::string &error)
{
    WaterPortalEncoding expected;
    if (!encode_water_spatial(partition, geometry, expected, error))
        return false;
    auto &nodes = expected.lumps[0x6a].bytes;
    for (std::size_t p = 0; p < nodes.size(); p += 8)
    {
        auto index = word(nodes, p);
        if (index != 0xffffffffu)
        {
            need(plane_base + index <= 0xffffffffu, "Water readback BSP plane relocation overflow");
            put(nodes, p, static_cast<std::uint32_t>(plane_base + index));
        }
    }
    auto &portals = expected.lumps[0x6c].bytes;
    for (std::size_t p = 0; p < portals.size(); p += 12)
    {
        auto index = word(portals, p + 8);
        need(plane_base + index <= 0xffffffffu, "Water readback portal plane relocation overflow");
        put(portals, p + 8, static_cast<std::uint32_t>(plane_base + index));
    }
    for (auto id : spatial_ids)
        need(image.lumps[id].bytes == expected.lumps[id].bytes && image.lumps[id].version == 0 &&
                 image.lumps[id].four_cc == 0,
             "Water spatial readback differs from validated partition components");
    auto &planes = image.lumps[1].bytes;
    need(plane_base <= planes.size() / 16 && planes.size() - plane_base * 16 == expected.lumps[1].bytes.size(),
         "Water appended plane count mismatch");
    need(std::equal(expected.lumps[1].bytes.begin(), expected.lumps[1].bytes.end(),
                    planes.begin() + static_cast<std::ptrdiff_t>(plane_base * 16)),
         "Water appended planes differ from partition plan");
    return true;
}
}
bool compile_water_components(const CompileResult &scene, const bsp::GeometryInfo &geometry, bsp::Container &image,
                              WaterCompilerInfo &info, std::string &error)
{
    error.clear();
    try
    {
        need(scene.success, "Water components require successful scene compilation");
        if (scene.water_volumes.empty())
        {
            info = {};
            return true;
        }
        need(!scene.world_triangles.empty(),
             "Water components require actual SOLID world geometry");
        // The collision append performs the complete SOLID-only profile check before
        // any mixed data is admitted. Check corresponding host material identities.
        need(image.lumps[2].bytes.size() == scene.materials.size() * 16, "Scene/base material tables differ");
        for (std::size_t i = 0; i < scene.materials.size(); ++i)
            need(texture_name(image, i) == engine_name(scene.materials[i].name),
                 "Scene/base material identity differs");
        need(image.lumps[0xe].bytes.size() == 64 && image.lumps[0x50].bytes.size() == geometry.meshes.size() * 28 &&
                 contains({point(image.lumps[0xe].bytes, 0), point(image.lumps[0xe].bytes, 12)}, geometry.world_bounds),
             "Geometry metadata differs from base world");
        need(image.lumps[0x51].bytes.size() == geometry.meshes.size() * 32,
             "Geometry mesh bounds table differs from base");
        for (std::size_t i = 0; i < geometry.meshes.size(); ++i)
        {
            auto &mesh = geometry.meshes[i];
            auto center = point(image.lumps[0x51].bytes, i * 32), extent = point(image.lumps[0x51].bytes, i * 32 + 16);
            need(contains({center - extent, center + extent}, mesh.bounds) &&
                     word(image.lumps[0x50].bytes, i * 28) / 3 == mesh.first_triangle &&
                     (word(image.lumps[0x50].bytes, i * 28 + 4) & 65535) == mesh.triangle_count,
                 "Geometry mesh bounds/triangle range differs from base");
            auto sort = word(image.lumps[0x50].bytes, i * 28 + 22) & 65535;
            need((word(image.lumps[0x52].bytes, std::size_t(sort) * 12) & 65535) == mesh.material,
                 "Geometry mesh material differs from base");
        }
        std::vector<bsp::WaterBspCollisionBox> collision;
        std::vector<WaterPartitionVolume> volumes;
        collision.reserve(scene.water_volumes.size());
        volumes.reserve(scene.water_volumes.size());
        for (std::size_t i = 0; i < scene.water_volumes.size(); ++i)
        {
            auto &water = scene.water_volumes[i];
            need(water.material < scene.materials.size() && water.material <= water_format::u16_index_max,
                 "Fluid material slot outside scene table");
            need(
                water.bounds.minimum.x > geometry.world_bounds.minimum.x &&
                    water.bounds.minimum.y > geometry.world_bounds.minimum.y &&
                    water.bounds.minimum.z > geometry.world_bounds.minimum.z &&
                    water.bounds.maximum.x < geometry.world_bounds.maximum.x &&
                    water.bounds.maximum.y < geometry.world_bounds.maximum.y &&
                    water.bounds.maximum.z < geometry.world_bounds.maximum.z,
                "Water requires an explicit dry world envelope on every side; pad geometry bounds before component "
                "compilation");
            collision.push_back({water.bounds, static_cast<std::uint16_t>(water.material), 0});
            volumes.push_back({water.bounds, static_cast<std::int16_t>(i)});
        }
        bsp::Container staged = image;
        WaterCompilerInfo result;
        result.plane_base = image.lumps[1].bytes.size() / 16;
        if (!bsp::append_water_bsp_collision(staged, collision, result.collision, error))
            return false;
        if (!partition_water_cells(geometry.world_bounds, volumes, result.partition, error))
            return false;
        if (!emit_water_spatial(result.partition, geometry, staged, error))
            return false;
        if (!bsp::validate_mixed_water_collision(staged, error) ||
            !validate_spatial(staged, geometry, result.partition, result.plane_base, error))
            return false;
        // Check real encoded container bytes. Parsing into a separate readback image
        // verifies all lump offsets/descriptors, then repeat collision/spatial checks.
        Bytes bytes;
        if (!bsp::encode_container(staged, bytes, error))
            return false;
        bsp::Container readback;
        if (!bsp::parse_container(bytes, readback, error))
            return false;
        if (!bsp::validate_mixed_water_collision(readback, error) ||
            !validate_spatial(readback, geometry, result.partition, result.plane_base, error))
            return false;
        for (std::size_t i = 0; i < 128; ++i)
            need(readback.lumps[i].bytes == staged.lumps[i].bytes &&
                     readback.lumps[i].version == staged.lumps[i].version &&
                     readback.lumps[i].four_cc == staged.lumps[i].four_cc,
                 "Water full-container readback changed lump data");
        result.collision_ready = result.spatial_ready = true;
        result.warnings = result.collision.warnings;
        result.warnings.push_back(
            "Water collision and cell partition components are structurally validated; native water rendering rows and "
            "material classification are missing");
        result.warnings.push_back(
            "No game-ready BSP publication is allowed until the complete water render route and in-engine behavior are "
            "verified");
        image = std::move(staged);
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
