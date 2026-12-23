// Original exact collision-only rectangular grid recognition and simplification.
#include "modules/ReBuild/map_flat_collision.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <set>
#include <span>
#include <stdexcept>

namespace rsr::map
{
namespace
{
// Planning scratch is admitted against the RAM available when the plan runs.
std::size_t scratch_budget()
{
    return map_memory_budget(0);
}
// Exact comparisons are intentional: recognition happens at the same float
// precision as emitted collision vertices. No near-planar surface is flattened.
bool rectangle(std::span<const CompileTriangle> source, std::span<const CompileMaterial> materials,
               std::array<CompileTriangle, 2> &result)
{
    if (source.size() < 4 || source.size() % 2)
        return false;
    const auto &first = source.front();
    if (!first.terrain || first.material >= materials.size())
        return false;
    const auto surface = triangle_surface_id(materials[first.material], first);
    const float height = float(first.vertices[0].position.z);
    if (!std::isfinite(height))
        return false;
    std::vector<float> xs, ys;
    xs.reserve(source.size() * 3);
    ys.reserve(source.size() * 3);
    int winding = 0;
    for (const auto &triangle : source)
    {
        if (!triangle.terrain || triangle.object != first.object || triangle.material != first.material ||
            triangle.gameplay_contents != first.gameplay_contents ||
            triangle_surface_id(materials[triangle.material], triangle) != surface ||
            triangle.has_surface_flags != first.has_surface_flags || triangle.surface_flags != first.surface_flags)
            return false;
        std::array<double, 3> x{}, y{};
        for (std::size_t j = 0; j < 3; ++j)
        {
            const auto &p = triangle.vertices[j].position;
            const float px = float(p.x), py = float(p.y), pz = float(p.z);
            if (!std::isfinite(px) || !std::isfinite(py) || pz != height)
                return false;
            xs.push_back(px);
            ys.push_back(py);
            x[j] = px;
            y[j] = py;
        }
        const double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        if (!std::isfinite(area) || area == 0)
            return false;
        const int sign = area > 0 ? 1 : -1;
        if (winding && winding != sign)
            return false;
        winding = sign;
    }
    auto unique = [](auto &values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    unique(xs);
    unique(ys);
    if (xs.size() < 2 || ys.size() < 2)
        return false;
    const auto columns = xs.size() - 1, rows = ys.size() - 1;
    if (columns > source.size() / 2 / rows || source.size() != columns * rows * 2)
        return false;
    const double dx = double(xs[1]) - xs[0], dy = double(ys[1]) - ys[0];
    if (dx <= 0 || dy <= 0)
        return false;
    for (std::size_t i = 2; i < xs.size(); ++i)
        if (double(xs[i]) - xs[i - 1] != dx)
            return false;
    for (std::size_t i = 2; i < ys.size(); ++i)
        if (double(ys[i]) - ys[i - 1] != dy)
            return false;
    // A cell is valid only when exactly two distinct complementary half-triangles
    // cover it. This rejects missing cells, duplicate halves and partial overlaps.
    std::vector<unsigned char> cells(columns * rows);
    std::array<CompileVertex, 4> corners{};
    unsigned corner_mask = 0;
    for (const auto &triangle : source)
    {
        std::array<std::size_t, 3> xi{}, yi{};
        for (std::size_t j = 0; j < 3; ++j)
        {
            const auto &vertex = triangle.vertices[j];
            const float x = float(vertex.position.x), y = float(vertex.position.y);
            xi[j] = std::size_t(std::lower_bound(xs.begin(), xs.end(), x) - xs.begin());
            yi[j] = std::size_t(std::lower_bound(ys.begin(), ys.end(), y) - ys.begin());
            if ((xi[j] == 0 || xi[j] == columns) && (yi[j] == 0 || yi[j] == rows))
            {
                const unsigned corner = (xi[j] == columns ? 1u : 0u) | (yi[j] == rows ? 2u : 0u);
                if (!(corner_mask & (1u << corner)))
                {
                    corners[corner] = vertex;
                    corners[corner].position = {double(x), double(y), double(height)};
                    corner_mask |= 1u << corner;
                }
            }
        }
        const auto [low_x, high_x] = std::minmax_element(xi.begin(), xi.end());
        const auto [low_y, high_y] = std::minmax_element(yi.begin(), yi.end());
        if (*high_x != *low_x + 1 || *high_y != *low_y + 1)
            return false;
        unsigned present = 0;
        for (std::size_t j = 0; j < 3; ++j)
        {
            const unsigned corner = (xi[j] == *high_x ? 1u : 0u) | (yi[j] == *high_y ? 2u : 0u);
            const unsigned bit = 1u << corner;
            if (present & bit)
                return false;
            present |= bit;
        }
        const unsigned missing = 15u ^ present;
        if (!missing || (missing & (missing - 1)))
            return false;
        auto &cell = cells[*low_y * columns + *low_x];
        if (cell & missing)
            return false;
        cell = static_cast<unsigned char>(cell | missing);
    }
    if (corner_mask != 15 || !std::all_of(cells.begin(), cells.end(), [](auto mask) { return mask == 6 || mask == 9; }))
        return false;
    result = {first, first};
    result[0].vertices = {corners[0], corners[1], corners[3]};
    result[1].vertices = {corners[0], corners[3], corners[2]};
    if (winding < 0)
        for (auto &triangle : result)
            std::swap(triangle.vertices[1], triangle.vertices[2]);
    // A blend picks its surface type from the corners' paint: the 2 large triangles must pick the same one.
    return std::all_of(result.begin(), result.end(), [&](const CompileTriangle &triangle) {
        return triangle_surface_id(materials[triangle.material], triangle) == surface;
    });
}
}
bool plan_flat_terrain_collision(const CompileResult &scene, FlatCollisionPlan &output, std::string &error)
{
    error.clear();
    try
    {
        const auto count = scene.world_triangles.size(), clips = scene.clip_triangles.size();
        if (!scene.success || !(count + clips))
            throw std::runtime_error("Flat collision planning requires a successful scene with triangles");
        // Source-pointer plan + sorted object-run IDs + per-triangle recognition
        // arrays + owned pairs stay within the available memory.
        constexpr auto per_triangle = sizeof(const CompileTriangle *) + sizeof(ObjectId) + 6 * sizeof(float) +
                                      sizeof(std::array<CompileTriangle, 2>);
        if (count + clips > scratch_budget() / per_triangle)
            throw std::runtime_error("Flat collision planning exceeds the available memory");
        FlatCollisionPlan staged;
        staged.source_triangles = count + clips;
        staged.triangles.reserve(count + clips);
        // The independent serialized validator proves one changed rectangle per
        // horizontal plane/material/orientation group. Additional objects in the
        // same group remain exactly as authored and cancel by exact triangle keys.
        std::set<std::array<std::uint32_t, 3>> merged_planes;
        const bool allow_simplification = scene.water_volumes.empty() && scene.decal_triangles.empty();
        std::vector<ObjectId> run_ids;
        if (allow_simplification)
            run_ids.reserve(count);
        ObjectId previous = 0;
        for (const auto &triangle : scene.world_triangles)
        {
            if (!triangle.object)
                throw std::runtime_error("Collision triangle has no object identity");
            if (allow_simplification && triangle.object != previous)
            {
                run_ids.push_back(triangle.object);
                previous = triangle.object;
            }
        }
        std::sort(run_ids.begin(), run_ids.end());
        for (std::size_t begin = 0; begin < count;)
        {
            std::size_t end = begin + 1;
            while (end < count && scene.world_triangles[end].object == scene.world_triangles[begin].object)
                ++end;
            const auto range = std::equal_range(run_ids.begin(), run_ids.end(), scene.world_triangles[begin].object);
            std::array<CompileTriangle, 2> pair;
            bool merged = false;
            if (allow_simplification && range.second - range.first == 1 &&
                rectangle(std::span<const CompileTriangle>(scene.world_triangles.data() + begin, end - begin),
                          scene.materials, pair))
            {
                const auto a = pair[0].vertices[0].position, b = pair[0].vertices[1].position,
                           c = pair[0].vertices[2].position;
                const float z = float(a.z);
                const std::array<std::uint32_t, 3> plane = {
                    z == 0 ? 0u : std::bit_cast<std::uint32_t>(z), pair[0].material,
                    ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) > 0 ? 1u : 0u};
                if (merged_planes.insert(plane).second)
                {
                    staged.merged.push_back(std::move(pair));
                    auto &owned = staged.merged.back();
                    staged.triangles.push_back(&owned[0]);
                    staged.triangles.push_back(&owned[1]);
                    ++staged.merged_regions;
                    merged = true;
                }
            }
            if (!merged)
                for (auto i = begin; i < end; ++i)
                    staged.triangles.push_back(&scene.world_triangles[i]);
            begin = end;
        }
        // Clips keep their own shape: their contents and edges belong to 1 brush.
        for (const auto &triangle : scene.clip_triangles)
            staged.triangles.push_back(&triangle);
        staged.collision_triangles = staged.triangles.size();
        output.triangles.swap(staged.triangles);
        output.merged.swap(staged.merged);
        output.merged_regions = staged.merged_regions;
        output.source_triangles = staged.source_triangles;
        output.collision_triangles = staged.collision_triangles;
        return true;
    }
    catch (const std::bad_alloc &)
    {
        error = "Insufficient memory for bounded flat terrain collision planning";
        return false;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
}
