// Original regression checks for conforming, bounded terrain subdivision.
#include "formats/map_terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void require(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void require(bool passed, const std::string &text)
{
    if (!passed)
        require(false, text.c_str());
}
bool same_point(TerrainPoint a, TerrainPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same_mesh(const TerrainMesh &a, const TerrainMesh &b)
{
    if (a.id != b.id || a.kind != b.kind || a.materials != b.materials || a.vertices.size() != b.vertices.size() ||
        a.triangles.size() != b.triangles.size())
        return false;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        if (!same_point(a.vertices[i].position, b.vertices[i].position) || a.vertices[i].uv != b.vertices[i].uv ||
            !same_point(a.vertices[i].normal, b.vertices[i].normal) || a.vertices[i].color != b.vertices[i].color)
            return false;
    for (std::size_t i = 0; i < a.triangles.size(); ++i)
        if (a.triangles[i].indices != b.triangles[i].indices || a.triangles[i].material != b.triangles[i].material)
            return false;
    return true;
}
TerrainPoint sub(TerrainPoint a, TerrainPoint b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
TerrainPoint area(const TerrainMesh &mesh, const TerrainTriangle &triangle)
{
    const auto a = mesh.vertices[triangle.indices[0]].position, b = mesh.vertices[triangle.indices[1]].position,
               c = mesh.vertices[triangle.indices[2]].position;
    const auto u = sub(b, a), v = sub(c, a);
    return {u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
}
double dot(TerrainPoint a, TerrainPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
std::map<std::uint64_t, unsigned> edge_counts(const TerrainMesh &mesh)
{
    std::map<std::uint64_t, unsigned> counts;
    for (const auto &triangle : mesh.triangles)
        for (unsigned j = 0; j < 3; ++j)
        {
            auto a = triangle.indices[j], b = triangle.indices[(j + 1) % 3];
            if (a > b)
                std::swap(a, b);
            ++counts[(std::uint64_t(a) << 32) | b];
        }
    return counts;
}
void check_children(const TerrainMesh &input, const TerrainMesh &output)
{
    require(output.triangles.size() == 4 * input.triangles.size(),
            "Refinement did not produce four children per triangle");
    for (std::size_t i = 0; i < input.triangles.size(); ++i)
    {
        const auto parent = area(input, input.triangles[i]);
        TerrainPoint total{};
        for (std::size_t j = 0; j < 4; ++j)
        {
            const auto &child = output.triangles[i * 4 + j];
            const auto child_area = area(output, child);
            require(child.material == input.triangles[i].material && dot(child_area, parent) > 0,
                    "Refinement changed material assignment or winding");
            total = {total.x + child_area.x, total.y + child_area.y, total.z + child_area.z};
            const auto anchor = input.vertices[input.triangles[i].indices[0]].position;
            for (auto index : child.indices)
                require(std::abs(dot(parent, sub(output.vertices[index].position, anchor))) < 1e-8,
                        "Refinement moved geometry off its original surface");
        }
        require(std::abs(total.x - parent.x) < 1e-8 && std::abs(total.y - parent.y) < 1e-8 &&
                    std::abs(total.z - parent.z) < 1e-8,
                "Refinement lost or duplicated surface area");
    }
    for (const auto &vertex : output.vertices)
        require(std::abs(dot(vertex.normal, vertex.normal) - 1) < 1e-12, "Refinement did not normalize vertex normals");
}
}
void test_map_terrain_refine()
{
    std::string error;
    auto input = make_flat_terrain_grid(1, 1, 16, "terrain/authored");
    input.id = 73;
    input.materials.push_back("terrain/second");
    input.triangles[1].material = 1;
    for (auto &vertex : input.vertices)
    {
        vertex.position.z = vertex.position.x * 2 + vertex.position.y * 3;
        vertex.uv = {vertex.position.x / 8, vertex.position.y / 4};
    }
    TerrainMesh output;
    require(refine_terrain(input, output, error), error);
    require(output.id == 73 && output.kind == TerrainMeshKind::Surface && output.materials == input.materials,
            "Refinement changed terrain identity or material slots");
    require(output.vertices.size() == 9 && output.triangles.size() == 8,
            "Adjacent triangles did not share their edge midpoint");
    for (std::size_t i = 0; i < input.vertices.size(); ++i)
        require(same_point(output.vertices[i].position, input.vertices[i].position) &&
                    output.vertices[i].uv == input.vertices[i].uv,
                "Refinement changed original positions or UVs");
    for (const auto &vertex : output.vertices)
        require(vertex.uv[0] == vertex.position.x / 8 && vertex.uv[1] == vertex.position.y / 4,
                "Refinement failed to interpolate UVs");
    // Nonwhite RGB and alpha have independent exact byte interpolation. Verify
    // every original sample and every shared edge midpoint, including odd sums.
    auto colored = input;
    colored.vertices[0].color = {0, 1, 254, 0};
    colored.vertices[1].color = {1, 254, 1, 1};
    colored.vertices[2].color = {255, 64, 127, 254};
    colored.vertices[3].color = {20, 99, 66, 255};
    TerrainMesh colored_output;
    require(refine_terrain(colored, colored_output, error), error);
    for (std::size_t i = 0; i < colored.vertices.size(); ++i)
        require(colored_output.vertices[i].color == colored.vertices[i].color,
                "Refinement rewrote an original RGBA sample");
    for (std::size_t i = colored.vertices.size(); i < colored_output.vertices.size(); ++i)
    {
        bool matched = false;
        for (const auto &[key, count] : edge_counts(colored))
        {
            (void)count;
            const auto &a = colored.vertices[std::uint32_t(key >> 32)];
            const auto &b = colored.vertices[std::uint32_t(key)];
            const TerrainPoint midpoint{(a.position.x + b.position.x) / 2, (a.position.y + b.position.y) / 2,
                                        (a.position.z + b.position.z) / 2};
            if (same_point(midpoint, colored_output.vertices[i].position))
            {
                std::array<std::uint8_t, 4> expected{};
                for (unsigned channel = 0; channel < 4; ++channel)
                    expected[channel] = std::uint8_t((unsigned(a.color[channel]) + unsigned(b.color[channel]) + 1) / 2);
                require(colored_output.vertices[i].color == expected,
                        "Refinement midpoint lost or incorrectly rounded RGBA");
                matched = true;
                break;
            }
        }
        require(matched, "Refinement created a colored sample outside an original edge midpoint");
    }
    check_children(input, output);
    TerrainMesh repeated;
    require(refine_terrain(input, repeated, error) && same_mesh(output, repeated), "Refinement is not deterministic");
    auto alias = input;
    require(refine_terrain(alias, alias, error) && same_mesh(alias, output),
            "Refinement did not support atomic input/output aliasing");

    // An irregular annular grid must retain its hole and double each boundary
    // edge, with no cracks along the shared edges of neighboring triangles.
    auto hole = make_flat_terrain_grid(3, 3, 16, "terrain/hole");
    hole.triangles.erase(hole.triangles.begin() + 8, hole.triangles.begin() + 10);
    for (std::size_t i = 0; i < hole.vertices.size(); ++i)
    {
        auto &p = hole.vertices[i].position;
        p.x += (i % 3) * .125;
        p.y += (i % 2) * .25;
        p.z = 2 * p.x - p.y;
    }
    auto original_edges = edge_counts(hole);
    require(refine_terrain(hole, output, error), error);
    auto refined_edges = edge_counts(output);
    const auto old_boundary =
        std::count_if(original_edges.begin(), original_edges.end(), [](auto pair) { return pair.second == 1; });
    const auto new_boundary =
        std::count_if(refined_edges.begin(), refined_edges.end(), [](auto pair) { return pair.second == 1; });
    require(old_boundary == 16 && new_boundary == 2 * old_boundary,
            "Refinement filled a hole or introduced a boundary crack");
    require(std::all_of(refined_edges.begin(), refined_edges.end(),
                        [](auto pair) { return pair.second == 1 || pair.second == 2; }),
            "Refinement introduced a nonmanifold edge");
    require(std::int64_t(hole.vertices.size()) - std::int64_t(original_edges.size()) +
                    std::int64_t(hole.triangles.size()) ==
                std::int64_t(output.vertices.size()) - std::int64_t(refined_edges.size()) +
                    std::int64_t(output.triangles.size()),
            "Refinement changed the surface topology");
    check_children(hole, output);

    // Duplicate positions with different indices retain separate UV/shading
    // islands, including disconnected surfaces lying directly on each other.
    auto seams = make_flat_terrain_grid(1, 1, 16, "terrain/seam");
    const auto island = seams.vertices;
    seams.vertices.insert(seams.vertices.end(), island.begin(), island.end());
    for (std::size_t i = 4; i < 8; ++i)
        seams.vertices[i].uv[0] += 10;
    seams.triangles = {{{0, 1, 3}, 0}, {{4, 5, 7}, 0}};
    require(refine_terrain(seams, output, error), error);
    require(output.vertices.size() == 14, "Refinement welded disconnected coincident surfaces");
    for (const auto &triangle : output.triangles)
    {
        const auto u = output.vertices[triangle.indices[0]].uv[0];
        for (auto index : triangle.indices)
            require((output.vertices[index].uv[0] >= 10) == (u >= 10), "Refinement crossed a UV seam");
    }
    check_children(seams, output);

    const auto sentinel = make_flat_terrain_grid(1, 1, 7, "terrain/unchanged");
    output = sentinel;
    auto refusal = [&](const TerrainMesh &bad) {
        require(!refine_terrain(bad, output, error) && !error.empty() && same_mesh(output, sentinel),
                "Refinement guard changed output or omitted its error");
    };
    auto bad = input;
    bad.kind = TerrainMeshKind::Decal;
    refusal(bad);
    bad = input;
    bad.vertices[0].uv[0] = std::numeric_limits<double>::infinity();
    refusal(bad);
    bad = input;
    bad.vertices[0].uv[0] = std::numeric_limits<double>::max();
    refusal(bad);
    bad = input;
    bad.triangles[0].indices[0] = 9999;
    refusal(bad);
    bad = make_flat_terrain_grid(1, 1, 2, "terrain/precision");
    for (auto &vertex : bad.vertices)
    {
        vertex.position.x += 16777216;
        vertex.position.y += 16777216;
    }
    refusal(bad);
    require(error.find("float precision") != std::string::npos, "Refinement accepted engine-float collapsed triangles");
    const auto before = bad;
    require(!refine_terrain(bad, bad, error) && same_mesh(bad, before),
            "Failed aliased refinement changed the original terrain");
}
}
