// Original bounded indexed-terrain refinement. No external subdivision code used.
#include "formats/map_terrain.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace rsr::map
{
namespace
{
// Terrain triangles index vertices and materials with u32; working memory is the map memory budget.
constexpr std::size_t vertex_limit = std::size_t((std::numeric_limits<std::uint32_t>::max)()) + 1,
                      triangle_limit = vertex_limit;
TerrainPoint subtract(TerrainPoint a, TerrainPoint b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
TerrainPoint cross(TerrainPoint a, TerrainPoint b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(TerrainPoint a, TerrainPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
TerrainPoint face_area(TerrainPoint a, TerrainPoint b, TerrainPoint c)
{
    return cross(subtract(b, a), subtract(c, a));
}
bool finite(TerrainPoint a)
{
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}
TerrainPoint normal(TerrainPoint a)
{
    const double scale = std::max({std::abs(a.x), std::abs(a.y), std::abs(a.z)});
    if (!finite(a) || scale == 0)
        throw std::runtime_error("Terrain refinement produced an ambiguous or zero vertex normal");
    a = {a.x / scale, a.y / scale, a.z / scale};
    const double n = std::sqrt(dot(a, a));
    return {a.x / n, a.y / n, a.z / n};
}
TerrainPoint float_position(TerrainPoint a)
{
    return {double(float(a.x)), double(float(a.y)), double(float(a.z))};
}
std::uint64_t edge_key(std::uint32_t a, std::uint32_t b)
{
    if (a > b)
        std::swap(a, b);
    return (std::uint64_t(a) << 32) | b;
}
void charge(std::size_t &bytes, std::size_t refine_budget, std::size_t count, std::size_t stride)
{
    if (count > refine_budget / stride || bytes > refine_budget - count * stride)
        throw std::runtime_error(
            "Terrain refinement exceeds the map memory budget; refine a smaller terrain layer");
    bytes += count * stride;
}
}
bool refine_terrain(const TerrainMesh &input, TerrainMesh &output, std::string &error)
{
    error.clear();
    try
    {
        if (input.kind != TerrainMeshKind::Surface)
            throw std::runtime_error("Only terrain surfaces can be refined; decal geometry is unchanged");
        if (input.vertices.empty() || input.triangles.empty() || input.materials.empty())
            throw std::runtime_error("Terrain refinement requires vertices, triangles and materials");
        if (input.vertices.size() > vertex_limit || input.triangles.size() > triangle_limit / 4 ||
            input.materials.size() > vertex_limit)
            throw std::runtime_error("Terrain refinement exceeds the u32 vertex, triangle or material index");
        // Every triangle contributes at most three distinct edges. Account for that
        // worst case before allocating even the edge list; actual sharing is counted
        // after sorting. The input stays live until the atomic final publication.
        const auto edge_upper = input.triangles.size() * 3, triangle_count = input.triangles.size() * 4;
        if (edge_upper > vertex_limit - input.vertices.size())
            throw std::runtime_error(
                "Terrain refinement would exceed the u32 vertex index; split the terrain first");
        std::size_t bytes = 4096; // Container/allocation bookkeeping reserve.
        const auto budget = map_memory_budget(0);
        charge(bytes, budget, input.vertices.capacity(), sizeof(TerrainVertex));
        charge(bytes, budget, input.triangles.capacity(), sizeof(TerrainTriangle));
        charge(bytes, budget, input.vertices.size() + edge_upper, sizeof(TerrainVertex));
        charge(bytes, budget, triangle_count, sizeof(TerrainTriangle));
        charge(bytes, budget, edge_upper, sizeof(std::uint64_t));
        charge(bytes, budget, input.materials.capacity(), sizeof(std::string));
        charge(bytes, budget, input.materials.size(), sizeof(std::string) + 32);
        for (const auto &material : input.materials)
        {
            charge(bytes, budget, material.capacity() + 1, 1);
            charge(bytes, budget, material.size() + 1, 1);
        }
        if (!validate_terrain(input, error))
            return false;
        for (const auto &vertex : input.vertices)
            if (!std::isfinite(float(vertex.uv[0])) || !std::isfinite(float(vertex.uv[1])))
                throw std::runtime_error("Terrain refinement UVs exceed engine float precision");
        std::vector<std::uint64_t> edges;
        edges.reserve(edge_upper);
        for (const auto &triangle : input.triangles)
            for (unsigned j = 0; j < 3; ++j)
                edges.push_back(edge_key(triangle.indices[j], triangle.indices[(j + 1) % 3]));
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        TerrainMesh staged;
        staged.id = input.id;
        staged.kind = input.kind;
        staged.materials = input.materials;
        staged.material_layers = input.material_layers;
        staged.uv_projection = input.uv_projection;
        staged.vertices.reserve(input.vertices.size() + edges.size());
        staged.vertices.insert(staged.vertices.end(), input.vertices.begin(), input.vertices.end());
        staged.triangles.reserve(triangle_count);
        for (auto key : edges)
        {
            const auto &a = input.vertices[std::uint32_t(key >> 32)];
            const auto &b = input.vertices[std::uint32_t(key)];
            TerrainVertex vertex;
            vertex.position = {std::midpoint(a.position.x, b.position.x), std::midpoint(a.position.y, b.position.y),
                               std::midpoint(a.position.z, b.position.z)};
            vertex.uv = {std::midpoint(a.uv[0], b.uv[0]), std::midpoint(a.uv[1], b.uv[1])};
            vertex.tangent = blended_tangent(a.tangent, b.tangent, .5);
            for (unsigned c = 0; c < 4; ++c)
            {
                vertex.color[c] = std::uint8_t((unsigned(a.color[c]) + unsigned(b.color[c]) + 1) / 2);
                vertex.material_weights[c] = std::midpoint(a.material_weights[c], b.material_weights[c]);
            }
            staged.vertices.push_back(vertex);
        }
        auto midpoint_index = [&](std::uint32_t a, std::uint32_t b) {
            return static_cast<std::uint32_t>(
                input.vertices.size() +
                std::size_t(std::lower_bound(edges.begin(), edges.end(), edge_key(a, b)) - edges.begin()));
        };
        for (const auto &triangle : input.triangles)
        {
            const auto a = triangle.indices[0], b = triangle.indices[1], c = triangle.indices[2];
            const auto ab = midpoint_index(a, b), bc = midpoint_index(b, c), ca = midpoint_index(c, a);
            const auto parent =
                face_area(input.vertices[a].position, input.vertices[b].position, input.vertices[c].position);
            const std::array<std::array<std::uint32_t, 3>, 4> children = {
                {{a, ab, ca}, {ab, b, bc}, {ca, bc, c}, {ab, bc, ca}}};
            for (const auto &child : children)
            {
                const auto p = staged.vertices[child[0]].position, q = staged.vertices[child[1]].position,
                           r = staged.vertices[child[2]].position;
                const auto area = face_area(p, q, r),
                           exported = face_area(float_position(p), float_position(q), float_position(r));
                if (!finite(area) || dot(area, area) <= 1e-20 || dot(area, parent) <= 0 || !finite(exported) ||
                    dot(exported, exported) <= 1e-20 || dot(exported, parent) <= 0)
                    throw std::runtime_error(
                        "Terrain refinement would collapse or invert a triangle at engine float precision; use less "
                        "detail or move terrain closer to the origin");
                staged.triangles.push_back({child, triangle.material, triangle.gameplay_contents});
            }
        }
        // Accumulate by vertex index only. UV seams and disconnected coincident
        // surfaces use different indices and therefore retain independent shading.
        for (auto &vertex : staged.vertices)
            vertex.normal = {};
        for (const auto &triangle : staged.triangles)
        {
            const auto area =
                face_area(staged.vertices[triangle.indices[0]].position, staged.vertices[triangle.indices[1]].position,
                          staged.vertices[triangle.indices[2]].position);
            for (auto index : triangle.indices)
            {
                auto &n = staged.vertices[index].normal;
                n = {n.x + area.x, n.y + area.y, n.z + area.z};
            }
        }
        for (std::size_t i = 0; i < staged.vertices.size(); ++i)
        {
            auto n = staged.vertices[i].normal;
            if (dot(n, n) <= 1e-20)
            {
                if (i < input.vertices.size())
                    n = input.vertices[i].normal;
                else
                {
                    const auto key = edges[i - input.vertices.size()];
                    const auto a = normal(input.vertices[std::uint32_t(key >> 32)].normal),
                               b = normal(input.vertices[std::uint32_t(key)].normal);
                    n = {a.x + b.x, a.y + b.y, a.z + b.z};
                }
            }
            staged.vertices[i].normal = normal(n);
        }
        if (!validate_terrain(staged, error))
            return false;
        output = std::move(staged);
        return true;
    }
    catch (const std::bad_alloc &)
    {
        error = "Insufficient memory for bounded terrain refinement";
        return false;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
}
