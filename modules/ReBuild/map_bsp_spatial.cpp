// Original bounded single-cell spatial encoder. See docs/map-bsp-spatial.md.
// This is an offline source-profile implementation, not engine-load validation.
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include "modules/ReBuild/map_water_partition.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void require(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
void u16(Bytes &bytes, std::uint16_t value)
{
    bytes.push_back(std::uint8_t(value));
    bytes.push_back(std::uint8_t(value >> 8));
}
void u32(Bytes &bytes, std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(std::uint8_t(value >> shift));
}
std::uint32_t get32(const Bytes &bytes, std::size_t offset)
{
    require(offset <= bytes.size() && bytes.size() - offset >= 4, "Truncated world-model field");
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= std::uint32_t(bytes[offset + i]) << (i * 8);
    return value;
}
void f32(Bytes &bytes, float value)
{
    require(std::isfinite(value), "Spatial bounds exceed finite BSP float range");
    u32(bytes, std::bit_cast<std::uint32_t>(value));
}
float outward(double value, bool lower)
{
    require(std::isfinite(value) && std::abs(value) < double(std::numeric_limits<float>::max()) / 2,
            "Spatial coordinate is nonfinite or exceeds BSP range");
    float result = float(value);
    if ((lower && double(result) > value) || (!lower && double(result) < value))
        result = std::nextafter(result, lower ? -std::numeric_limits<float>::infinity()
                                              : std::numeric_limits<float>::infinity());
    return result;
}
void point(Bytes &bytes, Vec3 p, bool lower)
{
    f32(bytes, outward(p.x, lower));
    f32(bytes, outward(p.y, lower));
    f32(bytes, outward(p.z, lower));
}
void bounds_valid(CompileBounds b)
{
    for (double n : {b.minimum.x, b.minimum.y, b.minimum.z, b.maximum.x, b.maximum.y, b.maximum.z})
        require(std::isfinite(n), "Nonfinite spatial bounds");
    require(b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z,
            "Inverted spatial bounds");
}
bool encloses(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
}
bool emit_single_cell_world(const GeometryInfo &geometry, Container &image, std::string &error)
{
    try
    {
        require(image.version == 47 && image.max_lump == 127,
                "Spatial profile supports Apex BSP47 with 128 lump slots only");
        const auto count = geometry.meshes.size();
        // Zero render meshes is valid (only editor-role faces): the engine mesh loader guards its per-mesh loops
        // on count > 0; static props are appended to this root by the prop visibility stage.
        // The on-disk leaf count is exactly 8 bits. Never reproduce the old compiler's
        // implicit truncation when it placed every object in one root node.
        if (count > 255)
            return emit_hierarchical_single_cell_world(geometry, {}, image, error);
        bounds_valid(geometry.world_bounds);
        for (const auto &mesh : geometry.meshes)
        {
            bounds_valid(mesh.bounds);
            require(encloses(geometry.world_bounds, mesh.bounds), "World bounds do not contain every render mesh");
            require(mesh.triangle_count > 0, "Visibility reference points to an empty mesh");
        }
        const auto &model = image.lumps[0x0e].bytes;
        require(model.size() == 64, "Single-cell profile requires exactly one64-byte world model");
        require(get32(model, 24) == 0 && get32(model, 28) == count,
                "World model render range differs from spatial geometry");
        require(image.lumps[0x50].bytes.size() == count * 28,
                "Render mesh records differ from spatial mesh references");
        for (std::size_t id = 0x6c; id <= 0x74; ++id)
            require(image.lumps[id].bytes.empty(), "Single-cell profile cannot retain existing portal graph data");
        constexpr std::array<std::size_t, 8> ids{0x25, 0x27, 0x6a, 0x6b, 0x77, 0x78, 0x79, 0x7b};
        std::array<Lump, 8> pending;
        auto &total = pending[0].bytes;
        auto &fades = pending[1].bytes;
        auto &cell_bsp = pending[2].bytes;
        auto &cells = pending[3].bytes;
        auto &nodes = pending[4].bytes;
        auto &references = pending[5].bytes;
        auto &reference_bounds = pending[6].bytes;
        auto &info = pending[7].bytes;
        // AABB node 32 bytes: minimum.xyz, child count8/index16/flags8,
        // maximum.xyz, object count8/offset16/flags8. No implementation bitfields.
        point(nodes, geometry.world_bounds.minimum, true);
        u32(nodes, 0x40000000u);
        point(nodes, geometry.world_bounds.maximum, false);
        u32(nodes, 0x40000000u | std::uint32_t(count));
        u32(total, std::uint32_t(count));
        // The engine allocates one fade per AABB node; consumers
        // index by node, not by mesh reference.
        u16(fades, 0xffff);
        for (std::size_t index = 0; index < count; ++index)
        {
            u32(references, std::uint32_t(index));
            point(reference_bounds, geometry.meshes[index].bounds.minimum, true);
            u32(reference_bounds, 0);
            point(reference_bounds, geometry.meshes[index].bounds.maximum, false);
            u32(reference_bounds, 0);
        }
        // Source-confirmed terminal encoding and cell row; the retained source writes
        // skyFlags1 even for zero portals. No independent engine-semantic claim follows.
        u32(cell_bsp, 0xffffffffu);
        u32(cell_bsp, 0);
        u16(cells, 0);
        u16(cells, 0);
        u16(cells, world_cell_flags);
        u16(cells, 0xffff);
        // Opaque world mesh boundaries,64-aligned prop-ID base, zero static props,
        // default downward sun vector and one nonempty world model. No other model,
        // mesh classification, static prop, sun entity or portal profile is admitted.
        for (unsigned i = 0; i < 3; ++i)
            u32(info, std::uint32_t(count));
        u32(info, (std::uint32_t(count) + 63u) & ~63u);
        u32(info, 0);
        f32(info, 0);
        f32(info, 0);
        f32(info, -1);
        u32(info, 1);
        // All validation/allocation precedes this no-throw move-only publication;
        // geometry, collision, models, entities and unrelated lump metadata survive.
        for (std::size_t i = 0; i < ids.size(); ++i)
            image.lumps[ids[i]] = std::move(pending[i]);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
