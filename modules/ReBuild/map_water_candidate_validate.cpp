// Original cross-component validator for authored experimental S3 water BSPs.
#include "foundation/core.hpp"
#include "modules/ReBuild/map_water_candidate_validate.hpp"
#include "foundation/map_bsp_collision_read.hpp"
#include "rb_compile_lumps_s3.hpp"
#include "modules/ReBuild/map_decal_compile.hpp"
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_atlas.hpp"
#include "modules/ReBuild/map_water_records.hpp"
#include "modules/ReBuild/map_water_spatial.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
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
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint16_t u16(const Bytes &b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated water map file ushort");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t u32(const Bytes &b, std::size_t p)
{
    return u16(b, p) | (std::uint32_t(u16(b, p + 2)) << 16);
}
void put(Bytes &b, std::size_t p, std::uint32_t v)
{
    need(p <= b.size() && 4 <= b.size() - p, "Water projection patch out of bounds");
    for (unsigned j = 0; j < 4; ++j)
        b[p + j] = std::uint8_t(v >> (j * 8));
}
double f32(const Bytes &b, std::size_t p)
{
    float v = std::bit_cast<float>(u32(b, p));
    need(std::isfinite(v), "Invalid (not a number) water map file field");
    return v;
}
Vec3 point(const Bytes &b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
CompileBounds empty()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
bool same(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool encloses(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
std::array<unsigned, 4> types(const Bytes &b, std::size_t n)
{
    auto c = u32(b, n * 64 + 56), d = u32(b, n * 64 + 60);
    return {c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15};
}
std::size_t count(const Bytes &b, std::size_t stride, std::size_t maximum)
{
    need(b.size() % stride == 0 && b.size() / stride <= maximum, "Water map file record count/stride exceeds profile");
    return b.size() / stride;
}
float local_coordinate(std::int16_t q, float scale, float base)
{
    volatile float v = static_cast<float>(int(q) * 65536) * scale;
    return v + base;
}
constexpr std::array<unsigned, 16> spatial{0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                           0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
// The compile rule of this lump 0x6B flag is unknown: either value is valid.
constexpr unsigned open_cell_flag = 4;
Bytes without_open_flag(Bytes cells)
{
    for (std::size_t at = 4; at < cells.size(); at += 8)
        cells[at] = std::uint8_t(cells[at] & ~open_cell_flag);
    return cells;
}
}
bool recover_water_spatial_objects(const Container &image, std::size_t meshes, std::size_t prop_count,
                                   WaterPartition &partition, std::vector<WaterSpatialObject> &objects,
                                   std::vector<CompileBounds> &prop_bounds, std::string &error)
{
    error.clear();
    try
    {
        const auto &level = image.lumps[0x7b].bytes;
        need(level.size() == 36, "Water LevelInfo shape mismatch");
        // Static props are extra cell objects after the meshes; a projected sky is one more
        // detached cell (flagged as the sky cell) whose subtree holds the sky props.
        std::vector<WaterSpatialObject> found;
        std::vector<CompileBounds> bounds(prop_count);
        if (prop_count)
        {
            const auto &refs = image.lumps[0x78].bytes;
            const auto &ref_bounds = image.lumps[0x79].bytes;
            need(refs.size() % 4 == 0 && ref_bounds.size() == refs.size() * 8, "Cell object reference tables differ");
            const auto prop_base = std::size_t(u32(level, 12));
            std::vector<bool> seen(prop_count);
            for (std::size_t i = 0; i < refs.size() / 4; ++i)
            {
                const auto id = std::size_t(u32(refs, i * 4));
                if (id < meshes)
                    continue;
                need(id >= prop_base && id - prop_base < prop_count, "Static-prop object reference out of range");
                CompileBounds b{point(ref_bounds, i * 32), point(ref_bounds, i * 32 + 16)};
                // Every cell stores the part of the box inside it; together they are the object box.
                auto &slot = bounds[id - prop_base];
                if (seen[id - prop_base])
                {
                    extend(slot, b.minimum);
                    extend(slot, b.maximum);
                }
                else
                    slot = b;
                seen[id - prop_base] = true;
            }
            need(std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }),
                 "A placed static prop is not referenced by any cell");
            StaticPropDictionary rows;
            std::string why;
            if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, rows, why))
                throw std::runtime_error(why);
            need(rows.instances.size() == prop_count, "Static-prop row count differs from the cell objects");
            // The map does not hold the model distances: the least one the engine can give a row bounds lump 0x27.
            for (std::size_t n = 0; n < prop_count; ++n)
                found.push_back({std::uint32_t(prop_base + n), bounds[n], -1,
                                 tf2_visibility::prop_fade(rows.instances[n], tf2_visibility::prop_fade_floor())});
        }
        WaterPartition result = partition;
        const auto &cell_rows = image.lumps[0x6b].bytes;
        const ProjectedSkyCellProfile sky_profile;
        if (cell_rows.size() == (result.cells.size() + 1) * 8 &&
            (u16(cell_rows, result.cells.size() * 8 + 4) & ~open_cell_flag) == sky_profile.sky_flags)
        {
            const auto sky_cell = result.cells.size();
            const auto &nodes = image.lumps[0x77].bytes;
            const auto &refs = image.lumps[0x78].bytes;
            need(nodes.size() % 32 == 0 && nodes.size() / 32 > sky_cell, "Projected-sky cell root is absent");
            CompileBounds sky{point(nodes, sky_cell * 32), point(nodes, sky_cell * 32 + 16)};
            WaterPartition composed;
            if (!compose_projected_sky_partition(result, sky, composed, error))
                return false;
            std::vector<std::pair<std::size_t, unsigned>> pending{{sky_cell, 0}};
            while (!pending.empty())
            {
                auto [node, depth] = pending.back();
                pending.pop_back();
                need(node < nodes.size() / 32 && depth <= 64, "Projected-sky cell subtree is malformed");
                const auto child = u32(nodes, node * 32 + 12), object = u32(nodes, node * 32 + 28);
                if (child & 255)
                {
                    for (std::size_t c = 0; c < (child & 255); ++c)
                        pending.emplace_back(((child >> 8) & 0x3fffffu) + c, depth + 1);
                    continue;
                }
                const std::size_t begin = (object >> 8) & 0x3fffffu, count = object & 255;
                need(begin + count <= refs.size() / 4, "Projected-sky cell references are out of range");
                for (std::size_t i = begin; i < begin + count; ++i)
                {
                    const auto id = std::size_t(u32(refs, i * 4));
                    need(id >= u32(level, 12) && id - u32(level, 12) < prop_count,
                         "Only static props may be placed in the projected-sky cell");
                    found[id - u32(level, 12)].cell = std::int32_t(sky_cell);
                }
            }
            result = std::move(composed);
        }
        partition = std::move(result);
        objects = std::move(found);
        prop_bounds = std::move(bounds);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
std::uint8_t mesh_cubemap_row(const Bytes &cube_rows, const float (&center)[3])
{
    const auto rows = std::min(cube_rows.size() / s3_lumps::cube_row_bytes, mesh_cubemap_none);
    std::size_t selected = 0;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < rows; ++i)
    {
        double distance = 0;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const auto delta =
                double(std::bit_cast<std::int32_t>(u32(cube_rows, i * s3_lumps::cube_row_bytes + axis * 4))) -
                double(center[axis]);
            distance += delta * delta;
        }
        if (distance < best)
        {
            best = distance;
            selected = i;
        }
    }
    return std::uint8_t(selected);
}
bool mesh_bounds_cover(const Bytes &rows, std::size_t mesh, std::span<const Vec3> points)
{
    const auto at = mesh * sizeof(MeshBoundsRow);
    std::array<std::uint8_t, sizeof(MeshBoundsRow)> raw;
    need(at <= rows.size() && raw.size() <= rows.size() - at, "Mesh bounds row is outside its table");
    std::copy_n(rows.begin() + std::ptrdiff_t(at), raw.size(), raw.begin());
    const auto row = std::bit_cast<MeshBoundsRow>(raw);
    for (float v : {row.center[0], row.center[1], row.center[2], row.radius, row.extents[0], row.extents[1],
                    row.extents[2], row.tan_yaw})
        need(std::isfinite(v), "Mesh bounds row is not finite");
    if (row.extents[0] < 0 || row.extents[1] < 0 || row.extents[2] < 0 || row.radius < 0)
        return false;
    const Vec3 center{row.center[0], row.center[1], row.center[2]};
    return std::all_of(points.begin(), points.end(), [&](const Vec3 &p) {
        // Radius 0 is what maps built before the radius was measured carry. The engine loads it.
        return mesh_bounds_contains(row, std::array<double, 3>{p.x, p.y, p.z}) &&
               (row.radius == 0 || float(length(p - center)) <= row.radius);
    });
}
bool mesh_cubemap_valid(const Bytes &cube_rows, std::uint8_t row)
{
    const auto rows = std::max<std::size_t>(cube_rows.size() / s3_lumps::cube_row_bytes, 1);
    return row < rows || row >= mesh_cubemap_none;
}
const Container &canonical_render_tables(const Container &image, Container &storage)
{
    const auto &meshes = image.lumps[0x50].bytes;
    const auto &sorts = image.lumps[0x52].bytes;
    const auto &indices = image.lumps[0x4f].bytes;
    const auto &level = image.lumps[0x7b].bytes;
    need(meshes.size() % 28 == 0 && sorts.size() % 12 == 0 && indices.size() % 2 == 0,
         "Render mesh/sort/index table strides are invalid");
    const auto total = meshes.size() / 28, index_count = indices.size() / 2;
    const std::size_t opaque = u32(level, 0), decal_end = u32(level, 4), drawn_end = u32(level, 8);
    need(opaque <= decal_end && decal_end <= drawn_end && drawn_end <= total, "LevelInfo mesh intervals are invalid");
    // Emission order: opaque meshes, then water, then decals. The mesh table itself keeps decals before water.
    std::vector<std::size_t> order;
    order.reserve(total);
    for (std::size_t m = 0; m < opaque; ++m)
        order.push_back(m);
    for (std::size_t m = decal_end; m < drawn_end; ++m)
        order.push_back(m);
    for (std::size_t m = opaque; m < decal_end; ++m)
        order.push_back(m);
    for (std::size_t m = drawn_end; m < total; ++m)
        order.push_back(m);
    Bytes split_meshes = meshes, split_sorts, split_indices;
    split_sorts.reserve(total * 12);
    split_indices.reserve(indices.size());
    const auto put16 = [](Bytes &b, std::size_t p, std::size_t v) {
        b[p] = std::uint8_t(v);
        b[p + 1] = std::uint8_t(v >> 8);
    };
    const auto add16 = [](Bytes &b, std::size_t v) {
        b.push_back(std::uint8_t(v));
        b.push_back(std::uint8_t(v >> 8));
    };
    std::vector<std::uint32_t> users(sorts.size() / 12);
    for (std::size_t m = 0; m < total; ++m)
    {
        const std::size_t sort = u16(meshes, m * 28 + 22);
        need(sort < users.size(), "Mesh material sort is outside the sort table");
        ++users[sort];
    }
    std::size_t cursor = 0;
    for (std::size_t id = 0; id < total; ++id)
    {
        const auto at = order[id] * 28;
        const std::size_t first = u32(meshes, at), rows = std::size_t(u16(meshes, at + 4)) * 3;
        const std::size_t lowest = u16(meshes, at + 6), sort = u16(meshes, at + 22);
        need(id <= 0xffff, "Mesh count exceeds the 16-bit material-sort reference");
        need(first == cursor && rows && rows <= index_count - first, "Mesh index ranges do not follow each other");
        put(split_meshes, at, std::uint32_t(split_indices.size() / 2));
        put16(split_meshes, at + 6, 0);
        put16(split_meshes, at + 22, id);
        for (std::size_t k = first; k < first + rows; ++k)
        {
            const std::size_t index = u16(indices, k * 2);
            need(index >= lowest, "Mesh index is below its declared first vertex");
            add16(split_indices, index - lowest);
        }
        cursor = first + rows;
        const std::size_t last = u16(indices, (cursor - 1) * 2);
        const auto padding = mesh_index_rows(rows / 3) - rows;
        for (std::size_t k = 0; k < padding; ++k)
            add16(split_indices, last - lowest);
        // Older maps have no padding row after an odd mesh.
        const std::size_t next = id + 1 < total ? std::size_t(u32(meshes, order[id + 1] * 28)) : index_count;
        if (padding && next != cursor)
        {
            need(padding <= index_count - cursor, "Mesh index padding is truncated");
            for (std::size_t k = 0; k < padding; ++k)
                need(u16(indices, (cursor + k) * 2) == last, "Mesh index padding does not repeat the last index");
            cursor += padding;
        }
        const std::uint64_t base = std::uint64_t(u32(sorts, sort * 12 + 8)) + lowest;
        need(base <= (std::numeric_limits<std::uint32_t>::max)(), "Mesh vertex base exceeds uint32");
        split_sorts.insert(split_sorts.end(), sorts.begin() + std::ptrdiff_t(sort * 12),
                           sorts.begin() + std::ptrdiff_t(sort * 12 + 6));
        // The last-vertex word of a shared sort spans all its meshes. An unshared one is kept for the stage checks.
        add16(split_sorts, users[sort] == 1 ? u16(sorts, sort * 12 + 6) : u16(meshes, at + 8));
        for (unsigned n = 0; n < 4; ++n)
            split_sorts.push_back(std::uint8_t(base >> (8 * n)));
    }
    need(cursor == index_count, "Render index table has rows outside every mesh");
    need(std::all_of(users.begin(), users.end(), [](auto n) { return n != 0; }), "Material sort without a mesh");
    if (split_meshes == meshes && split_sorts == sorts && split_indices == indices)
        return image;
    storage = image;
    storage.lumps[0x50].bytes = std::move(split_meshes);
    storage.lumps[0x52].bytes = std::move(split_sorts);
    storage.lumps[0x4f].bytes = std::move(split_indices);
    return storage;
}
std::size_t dry_position_rows(const Container &image)
{
    const auto lump = [&](std::size_t id) -> collision::Bytes { return image.lumps[id].bytes; };
    const collision::Lumps lumps{lump(0x0e), lump(0x12), lump(0x13), lump(0x03), lump(0x14), lump(0x10), lump(0x11), lump(0x0f)};
    std::size_t rows = image.lumps[0x47].bytes.size() / 20;
    std::string error;
    collision::Scratch scratch;
    for (std::size_t m = 0; m < lumps.models.size() / collision::model_bytes; ++m)
    {
        const auto model = *collision::read_model(lumps.models, m);
        if (model.packed())
            continue;
        // The vertex base itself follows the render rows and their separator row.
        rows = std::max(rows, std::size_t(model.vertex));
        if (!model.has_collision())
            continue;
        collision::Tree tree;
        if (!collision::model_tree(lumps, m, tree, error))
            throw std::runtime_error(error);
        std::string fault;
        const auto visit = [&](const auto &item) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(item)>, collision::Leaf>)
                if (fault.empty() && collision::is_batch(item.kind) && !collision::is_packed(item.kind))
                    collision::read_primitives(
                        tree, item,
                        [&](const collision::Primitive &p) {
                            for (const auto v : p.vertices)
                                rows = std::max(rows, std::size_t(model.vertex) + v + 1);
                        },
                        fault);
        };
        if (!collision::walk(tree, visit, error, nullptr, &scratch))
            throw std::runtime_error(error);
        if (!fault.empty())
            throw std::runtime_error(fault);
    }
    return rows;
}
bool validate_complete_water_candidate(const Container &source, std::string &error)
{
    error.clear();
    try
    {
        Container canonical;
        const Container &image = canonical_render_tables(source, canonical);
        if (image.lumps[0x7b].bytes.size() == 36 && u32(image.lumps[0x7b].bytes, 4) > u32(image.lumps[0x7b].bytes, 0))
            return validate_complete_decal_candidate(image, error);
        need(image.version == 47 && image.max_lump == 127,
             "Unsupported complete-water container profile");
        std::array<bool, 128> admitted{};
        for (auto id : {0,    1,    2,    3,    0xe,  0xf,  0x10, 0x11, 0x12, 0x13, 0x18, 0x1e, 0x23,
                        0x24, 0x25, 0x27, 0x47, 0x49, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x62, 0x69, 0x6a, 0x6b,
                        0x6c, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79, 0x7b})
            admitted[static_cast<std::size_t>(id)] = true;
        s3_lumps::admit(admitted);
        std::size_t budget = 2064;
        for (std::size_t i = 0; i < 128; ++i)
        {
            const auto &l = image.lumps[i];
            need(l.version == 0 && !l.four_cc && (admitted[i] || l.bytes.empty()),
                 "Water map file contains an unsupported lump/descriptor");
            need(budget <= std::size_t(rsr::available_physical_memory()) &&
                     l.bytes.size() <= std::size_t(rsr::available_physical_memory()) - budget,
                 "Water map file byte budget exceeded");
            budget = (budget + l.bytes.size() + 3) & ~std::size_t(3);
        }
        need(budget <= std::size_t(rsr::available_physical_memory()), "Water map file aligned byte budget exceeded");
        std::string why;
        if (!validate_mixed_water_collision(image, why) || !validate_water_lightmap_atlas(image, why) ||
            !validate_water_leaf_records(image, why))
        {
            error = why;
            return false;
        }
        const auto &model = image.lumps[0xe].bytes;
        const auto &level = image.lumps[0x7b].bytes;
        need(model.size() == 64 && level.size() == 36, "Water world/LevelInfo shape mismatch");
        auto rows = count(image.lumps[0x24].bytes, 12, image.lumps[0x24].bytes.size() / 12);
        need(rows > 0, "Complete water map file requires at least one water row");
        auto opaque = std::size_t(u32(level, 0));
        need(opaque && u32(level, 4) == opaque,
             "Water map file requires initial opaque group followed by transparent water");
        auto total = opaque + rows;
        StaticPropDictionary static_props;
        if (!validate_static_prop_dictionary(image.lumps[0x23].bytes, static_props, why))
        {
            error = why;
            return false;
        }
        const auto prop_count = static_props.instances.size();
        need(u32(level, 8) == total && u32(level, 12) == ((total + 63) & ~std::size_t(63)) &&
                 u32(level, 16) == prop_count &&
                 u32(level, 32) == leading_model_rows(model),
             "Water LevelInfo transparent interval/count mismatch");
        // The spatial emitter writes the default downward sun; s3_lumps publishes the compiled sun
        // world light here (s3_lumps::check enforces the match). Any unit sun is valid LevelInfo.
        const auto sun = point(level, 20);
        need(std::abs(std::sqrt(sun.x * sun.x + sun.y * sun.y + sun.z * sun.z) - 1) <= 1e-4,
             "Water LevelInfo sun normal is not unit length");
        const auto &meshes = image.lumps[0x50].bytes;
        const auto &bounds = image.lumps[0x51].bytes;
        const auto &sorts = image.lumps[0x52].bytes;
        const auto &texture = image.lumps[2].bytes;
        need(count(meshes, 28, total) == total && count(bounds, 32, total) == total && count(sorts, 12, total) == total,
             "Water mesh/sort/bounds ownership count mismatch");
        need(u32(model, 24) == 0 && u32(model, 28) == total, "Water world mesh range mismatch");
        auto materials = count(texture, 16, 2048);
        auto property_count = count(image.lumps[0x11].bytes, 8, 4096);
        need(property_count >= materials + rows, "Water property count differs from volume rows");
        auto first_water_property = property_count - rows;
        // The stream counts are bounded by their exact ownership below, not by a separate cap.
        const auto records = [&](std::size_t lump, std::size_t stride) {
            const auto &bytes = image.lumps[lump].bytes;
            return count(bytes, stride, bytes.size() / stride);
        };
        auto nv = records(0x47, 20);
        need(nv && u32(model, 40) == nv + 1, "Water base collision/render vertex layout mismatch");
        auto base_positions = dry_position_rows(image);
        need(records(3, 12) == base_positions + rows * 4 &&
                 records(0x1e, 12) == nv + rows * 8 &&
                 count(image.lumps[0x49].bytes, 32, rows * 4) == rows * 4,
             "Water appended position/normal/vertex ownership mismatch");
        // Index rows of the opaque meshes, with the padding triangle after every odd one.
        std::size_t opaque_indices = 0;
        for (std::size_t m = 0; m < opaque; ++m)
            opaque_indices += mesh_index_rows(u16(meshes, m * 28 + 4));
        const auto &index_bytes = image.lumps[0x4f].bytes;
        need(count(index_bytes, 2, index_bytes.size() / 2) == opaque_indices + rows * 6,
             "Water index ownership differs from original deindexed base");
        const auto &nodes = image.lumps[0x12].bytes;
        const auto &leaves = image.lumps[0x13].bytes;
        auto water_root = u32(nodes, 52) >> 8;
        std::size_t first_water_leaf = leaves.size() / 4;
        std::vector<WaterPartitionVolume> volumes(rows);
        std::vector<bool> found(rows);
        for (std::size_t n = water_root; n < nodes.size() / 64; ++n)
        {
            auto t = types(nodes, n);
            for (unsigned slot = 0; slot < 4; ++slot)
                if (t[slot] == 8)
                {
                    auto address = std::size_t(u32(nodes, n * 64 + 48 + slot * 4) >> 8);
                    first_water_leaf = std::min(first_water_leaf, address);
                    auto at = address * 4;
                    auto property = u32(leaves, at + 88) & 4095;
                    need(property >= first_water_property && property < property_count,
                         "Water convex property has no leaf-record identity");
                    auto row = property - first_water_property;
                    need(!found[row], "Repeated water convex identity");
                    found[row] = true;
                    auto base = point(leaves, at + 4);
                    auto scale = float(f32(leaves, at + 16));
                    auto b = empty();
                    for (unsigned j = 0; j < 8; ++j)
                    {
                        Vec3 p{local_coordinate(static_cast<std::int16_t>(u16(leaves, at + 20 + j * 6)), scale,
                                                float(base.x)),
                               local_coordinate(static_cast<std::int16_t>(u16(leaves, at + 22 + j * 6)), scale,
                                                float(base.y)),
                               local_coordinate(static_cast<std::int16_t>(u16(leaves, at + 24 + j * 6)), scale,
                                                float(base.z))};
                        extend(b, p);
                    }
                    volumes[row] = {b, static_cast<std::int16_t>(row)};
                }
        }
        need(std::all_of(found.begin(), found.end(), [](bool v) { return v; }), "Unowned water volume row");
        GeometryInfo geometry;
        geometry.world_bounds = {point(model, 0), point(model, 12)};
        std::vector<bool> water_material(materials);
        const auto &positions = image.lumps[3].bytes;
        const auto &normals = image.lumps[0x1e].bytes;
        for (std::size_t m = 0; m < total; ++m)
        {
            auto at = m * 28;
            auto sort = u16(meshes, at + 22);
            need(sort == m, "Water map file requires one ordered material sort per mesh");
            auto material = u16(sorts, m * 12);
            need(material < materials, "Water map file mesh material index out of bounds");
            auto first = u32(meshes, at);
            auto triangles = u16(meshes, at + 4);
            need(first % 3 == 0, "Water mesh index offset is not triangular");
            CompileBounds actual = empty();
            std::vector<Vec3> mesh_points;
            if (m < opaque)
            {
                need(u32(meshes, at + 24) == 0x400, "Original opaque mesh flags changed");
                auto base = u32(sorts, m * 12 + 8);
                need(first <= opaque_indices && std::size_t(triangles) * 3 <= opaque_indices - first,
                     "Opaque triangle range extends into water tail");
                for (std::size_t j = 0; j < std::size_t(triangles) * 3; ++j)
                {
                    auto attr = std::size_t(base) + u16(image.lumps[0x4f].bytes, (std::size_t(first) + j) * 2);
                    need(attr < nv, "Opaque mesh references water vertex stream");
                    auto pi = u32(image.lumps[0x47].bytes, attr * 20);
                    need(pi < nv, "Opaque mesh references appended water positions");
                    mesh_points.push_back(point(positions, std::size_t(pi) * 12));
                    extend(actual, mesh_points.back());
                }
                need(u32(texture, std::size_t(material) * 16 + 12) == 0x400,
                     "Water material is also used by opaque geometry");
            }
            else
            {
                auto row = m - opaque;
                auto &volume = volumes[row];
                auto rowat = row * 12;
                need(f32(image.lumps[0x24].bytes, rowat) == volume.bounds.maximum.z &&
                         u32(image.lumps[0x24].bytes, rowat + 4) == 0 &&
                         u32(image.lumps[0x24].bytes, rowat + 8) == material,
                     "Water leaf height/opaque-zero/material does not match collision and render");
                need(u32(image.lumps[0x11].bytes, (first_water_property + row) * 8 + 4) ==
                         u32(image.lumps[0x11].bytes, std::size_t(material) * 8 + 4),
                     "Water collision material name differs from render material");
                water_material[material] = true;
                need(first == opaque_indices + row * 6 && triangles == 2 && u16(meshes, at + 6) == 0 && u16(meshes, at + 8) == 3 &&
                         u32(meshes, at + 24) == 0x103210,
                     "Invalid transparent water quad range/flags");
                need(meshes[at + 10] == 2 && mesh_cubemap_valid(image.lumps[0x2a].bytes, meshes[at + 11]) &&
                         std::all_of(meshes.begin() + static_cast<std::ptrdiff_t>(at + 12),
                                     meshes.begin() + static_cast<std::ptrdiff_t>(at + 22),
                                     [](auto v) { return v == 0; }),
                     "Unsupported experimental water mesh metadata");
                need(u16(sorts, m * 12 + 2) == 0 && u16(sorts, m * 12 + 4) == 0 && u16(sorts, m * 12 + 6) == 3 &&
                         u32(sorts, m * 12 + 8) == row * 4 && u32(texture, std::size_t(material) * 16 + 12) == 0x3210,
                     "Water sort/lightmap/span/texture route mismatch");
                auto a = volume.bounds.minimum, b = volume.bounds.maximum;
                std::array<Vec3, 4> corners{{{a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}}};
                // Both triangles must cover the quad and face their stored normal under the S3 clockwise
                // front-face convention (retail and solid-world meshes); otherwise the surface is back-face culled.
                unsigned covered = 0;
                for (unsigned t = 0; t < 6; t += 3)
                {
                    std::array<unsigned, 3> tri{};
                    for (unsigned j = 0; j < 3; ++j)
                    {
                        tri[j] = u16(image.lumps[0x4f].bytes, (std::size_t(first) + t + j) * 2);
                        need(tri[j] < 4, "Water quad index exceeds its four vertices");
                        covered |= 1u << tri[j];
                    }
                    auto stored = point(normals, std::size_t(u32(image.lumps[0x49].bytes, (row * 4 + tri[0]) * 32 + 4)) * 12);
                    need(dot(cross(corners[tri[1]] - corners[tri[0]], corners[tri[2]] - corners[tri[0]]), stored) < 0,
                         "Water quad triangle faces away from its stored normal under the native clockwise convention");
                }
                need(covered == 0xf, "Water quad triangles do not cover all four vertices");
                auto width = u32(texture, std::size_t(material) * 16 + 4),
                     height = u32(texture, std::size_t(material) * 16 + 8);
                need(width && height, "Water material dimensions invalid");
                for (std::size_t j = 0; j < 4; ++j)
                {
                    auto v = (row * 4 + j) * 32;
                    auto pi = u32(image.lumps[0x49].bytes, v), ni = u32(image.lumps[0x49].bytes, v + 4),
                         tangent = u32(image.lumps[0x49].bytes, v + 28);
                    need(pi == base_positions + row * 4 + j && ni == nv + row * 8 + j * 2 && tangent == ni + 1,
                         "Water vertex references differ from owned append tables");
                    need(same(point(positions, std::size_t(pi) * 12), corners[j]) &&
                             same(point(normals, std::size_t(ni) * 12), {0, 0, 1}) &&
                             same(point(normals, std::size_t(ni + 1) * 12), {1, 0, 0}),
                         "Water top face or normal/tangent basis differs from volume");
                    need(u32(image.lumps[0x49].bytes, v + 16) == 0xffffffff &&
                             f32(image.lumps[0x49].bytes, v + 20) == .125 &&
                             f32(image.lumps[0x49].bytes, v + 24) == .125,
                         "Water vertex color/secondary UV differs from fullbright profile");
                    need(f32(image.lumps[0x49].bytes, v + 8) == double(float(corners[j].x / width)) &&
                             f32(image.lumps[0x49].bytes, v + 12) == double(float(corners[j].y / height)),
                         "Water primary UV differs from texture dimensions");
                    mesh_points.push_back(corners[j]);
                    extend(actual, corners[j]);
                }
            }
            need(mesh_bounds_cover(bounds, m, mesh_points) && encloses(geometry.world_bounds, actual),
                 "Water map file bounds do not contain actual geometry");
            geometry.meshes.push_back({actual, std::size_t(first) / 3, triangles, material});
        }
        // Verify exact page shape/defaults separately from generic atlas bounds checks.
        const auto &atlas = image.lumps[0x53].bytes;
        need(atlas.size() == 8 && atlas[0] == 1 && atlas[1] == 0 && atlas[2] == 0 && atlas[3] == 0 &&
                 u16(atlas, 4) == 4 && u16(atlas, 6) == 4,
             "Unsupported experimental water atlas header");
        const auto pixels = std::size_t(u16(atlas, 4)) * u16(atlas, 6);
        need(pixels > 0, "Empty water atlas");
        const auto &sky = image.lumps[0x62].bytes;
        for (std::size_t i = 0; i < pixels; ++i)
        {
            need(u32(sky, i * 4) == 0x3fffffff && u32(sky, (pixels + i) * 4) == 0x007f7f7f,
                 "Water atlas differs from native fullbright/default directional pixels");
        }
        WaterPartition partition;
        if (!partition_water_cells(geometry.world_bounds, volumes, partition, why))
        {
            error = why;
            return false;
        }
        std::vector<WaterSpatialObject> objects;
        std::vector<CompileBounds> prop_bounds;
        if (!recover_water_spatial_objects(image, total, prop_count, partition, objects, prop_bounds, why))
        {
            error = why;
            return false;
        }
        WaterPortalEncoding expected;
        if (!encode_water_spatial(partition, geometry, objects, expected, why))
        {
            error = why;
            return false;
        }
        need(image.lumps[1].bytes == expected.lumps[1].bytes,
             "Water plane table differs from reconstructed collision volumes");
        if (!validate_visibility_fades(image.lumps, expected.lumps, why))
            throw std::runtime_error(why);
        for (auto id : spatial)
            if (id != 0x27 && image.lumps[id].bytes != expected.lumps[id].bytes &&
                (id != 0x6b ||
                 without_open_flag(image.lumps[id].bytes) != without_open_flag(expected.lumps[id].bytes)))
            {
                const auto &actual = image.lumps[id].bytes;
                const auto &wanted = expected.lumps[id].bytes;
                std::size_t offset = 0;
                while (offset < std::min(actual.size(), wanted.size()) && actual[offset] == wanted[offset])
                    ++offset;
                throw std::runtime_error(
                    "Water cell/portal/visibility graph differs from reconstructed volume geometry: lump " +
                    std::to_string(id) + ", offset " + std::to_string(offset) + ", encoded bytes " +
                    std::to_string(actual.size()) + ", expected bytes " + std::to_string(wanted.size()));
            }
        // Undo the precisely admitted append in a private projection, then reuse the
        // independent original SOLID geometry/winding/material parity validator.
        // Lumps replaced or cleared below are not copied, truncated lumps copy only their kept prefix; the
        // resize/clear statements that follow still define the exact projection.
        Container dry;
        dry.version = image.version;
        dry.map_revision = image.map_revision;
        dry.max_lump = image.max_lump;
        {
            constexpr auto whole = (std::numeric_limits<std::size_t>::max)();
            std::array<std::size_t, 128> keep;
            keep.fill(whole);
            for (auto id : {1, 0x12, 0x24, 0x49, 0x53, 0x62, 0x69})
                keep[static_cast<std::size_t>(id)] = 0;
            for (auto id : spatial)
                keep[id] = 0;
            keep[0x13] = first_water_leaf * 4;
            keep[3] = base_positions * 12;
            keep[0x1e] = nv * 12;
            keep[0x4f] = opaque_indices * 2;
            keep[0x50] = opaque * 28;
            keep[0x51] = opaque * 32;
            keep[0x52] = opaque * 12;
            for (std::size_t i = 0; i < 128; ++i)
            {
                const auto &lump = image.lumps[i];
                dry.lumps[i].version = lump.version;
                dry.lumps[i].four_cc = lump.four_cc;
                const auto n = std::min(keep[i], lump.bytes.size());
                dry.lumps[i].bytes.assign(lump.bytes.begin(), lump.bytes.begin() + static_cast<std::ptrdiff_t>(n));
            }
        }
        dry.lumps[0x12].bytes.assign(nodes.begin() + 64, nodes.begin() + static_cast<std::ptrdiff_t>(water_root * 64));
        for (std::size_t n = 0; n < dry.lumps[0x12].bytes.size() / 64; ++n)
        {
            auto t = types(dry.lumps[0x12].bytes, n);
            for (unsigned s = 0; s < 4; ++s)
                if (t[s] == 0)
                {
                    auto at = n * 64 + 48 + s * 4;
                    auto metadata = u32(dry.lumps[0x12].bytes, at);
                    need((metadata >> 8) > 0, "Invalid relocated dry node address");
                    put(dry.lumps[0x12].bytes, at, (((metadata >> 8) - 1) << 8) | (metadata & 255));
                }
        }
        dry.lumps[0x13].bytes.resize(first_water_leaf * 4);
        auto water_contents = image.lumps[0x11].bytes[first_water_property * 8 + 3];
        need(water_contents && std::size_t(water_contents) * 4 < image.lumps[0x10].bytes.size() &&
                 u32(image.lumps[0x10].bytes, std::size_t(water_contents) * 4) == 0x20,
             "Water contents suffix is invalid");
        dry.lumps[0x10].bytes.resize(std::size_t(water_contents) * 4);
        dry.lumps[0x11].bytes.resize(first_water_property * 8);
        dry.lumps[3].bytes.resize(base_positions * 12);
        dry.lumps[0x1e].bytes.resize(nv * 12);
        dry.lumps[0x4f].bytes.resize(opaque_indices * 2);
        dry.lumps[0x50].bytes.resize(opaque * 28);
        dry.lumps[0x51].bytes.resize(opaque * 32);
        dry.lumps[0x52].bytes.resize(opaque * 12);
        put(dry.lumps[0xe].bytes, 28, static_cast<std::uint32_t>(opaque));
        for (std::size_t m = 0; m < materials; ++m)
            if (water_material[m])
                put(dry.lumps[2].bytes, m * 16 + 12, 0x400);
        for (auto id : {1, 0x24, 0x49, 0x53, 0x62, 0x69})
            dry.lumps[static_cast<std::size_t>(id)].bytes.clear();
        for (auto id : spatial)
            dry.lumps[id].bytes.clear();
        geometry.meshes.resize(opaque);
        if (prop_count)
        {
            // Props re-enter the dry world through the same hierarchy the water-free prop path emits.
            const auto dry_base = std::uint32_t((opaque + 63) & ~std::size_t(63));
            std::vector<VisibilityObjectBounds> dry_props;
            for (std::size_t n = 0; n < prop_count; ++n)
                dry_props.push_back({dry_base + std::uint32_t(n), prop_bounds[n]});
            if (!emit_hierarchical_single_cell_world(geometry, dry_props, dry, why) ||
                (s3_lumps::carry_level_sun(image, dry), !validate_hierarchical_candidate(dry, why)))
            {
                error = "Water dry-projection validation: " + why;
                return false;
            }
            return true;
        }
        if (!emit_single_cell_world(geometry, dry, why) ||
            (s3_lumps::carry_level_sun(image, dry), !validate_candidate(dry, why)))
        {
            error = "Water dry-projection validation: " + why;
            return false;
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
