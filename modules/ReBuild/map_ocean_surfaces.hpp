#pragma once
// Ocean surfaces of later-season Apex maps (water_body entities). Their compiled quads sit in lumps 0x2C (one 80-byte
// row per body), 0x2E (24-byte vertices) and 0x2F (u16 indices), which no loader of the S3 engine requests, and their
// OceanWater materials exist only in an unlit model family with their own wave inputs. S3 draws water as ordinary
// world surfaces, so each body becomes one, made of the same quads and a water sheet material the map already draws.
#include "formats/map_project_io.hpp"
#include "formats/map_terrain.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>
namespace rsr::map
{
struct OceanLumps
{
    std::span<const std::uint8_t> bodies, vertices, indices; // 0x2C, 0x2E, 0x2F
};
struct OceanSurfaceResult
{
    std::size_t meshes{}, vertices{}, triangles{};
    std::vector<std::string> notes;
};
namespace ocean_detail
{
inline constexpr std::size_t body_stride = 80, vertex_stride = 24, index_stride = 2;
struct Body
{
    float z{};
    std::array<float, 3> low{}, high{};
    std::uint32_t first_vertex{}, first_index{}, vertex_count{}, index_count{};
};
// Older maps use the same lump ids for other data, so the rows count as ocean only when their ranges cover the vertex
// and index lumps exactly and every vertex lies in the box of its row.
inline bool read_bodies(const OceanLumps &lumps, std::vector<Body> &out)
{
    out.clear();
    if (lumps.bodies.empty() || lumps.vertices.empty() || lumps.indices.empty() ||
        lumps.bodies.size() % body_stride || lumps.vertices.size() % vertex_stride ||
        lumps.indices.size() % index_stride)
        return false;
    const View rows{lumps.bodies}, vertices{lumps.vertices}, indices{lumps.indices};
    const auto real = [](const View &v, std::size_t at) { return std::bit_cast<float>(v.u32(at)); };
    std::size_t next_vertex = 0, next_index = 0;
    for (std::size_t at = 0; at < lumps.bodies.size(); at += body_stride)
    {
        Body b;
        b.z = real(rows, at + 12);
        for (unsigned k = 0; k < 3; ++k)
        {
            b.low[k] = real(rows, at + 16 + k * 4);
            b.high[k] = real(rows, at + 28 + k * 4);
            if (!std::isfinite(b.low[k]) || !std::isfinite(b.high[k]) || b.low[k] > b.high[k])
                return false;
        }
        b.first_vertex = rows.u32(at + 48);
        b.first_index = rows.u32(at + 52);
        b.vertex_count = rows.u32(at + 56);
        b.index_count = rows.u32(at + 60);
        if (!std::isfinite(b.z) || b.first_vertex != next_vertex || b.first_index != next_index || b.index_count % 3 ||
            b.vertex_count > lumps.vertices.size() / vertex_stride - next_vertex ||
            b.index_count > lumps.indices.size() / index_stride - next_index)
            return false;
        for (std::size_t v = next_vertex; v < next_vertex + b.vertex_count; ++v)
            for (unsigned k = 0; k < 3; ++k)
                if (const float p = real(vertices, v * vertex_stride + k * 4); !(p >= b.low[k] && p <= b.high[k]))
                    return false;
        for (std::size_t i = next_index; i < next_index + b.index_count; ++i)
            if (indices.u16(i * index_stride) >= b.vertex_count)
                return false;
        next_vertex += b.vertex_count;
        next_index += b.index_count;
        out.push_back(b);
    }
    return next_vertex == lumps.vertices.size() / vertex_stride && next_index == lumps.indices.size() / index_stride;
}
// How the map itself draws one water sheet material, measured over all its triangles.
struct Sheet
{
    std::string material;
    double area{}, uv_area{}, winding{};
    std::vector<std::array<double, 2>> heights; // lowest and highest z of each triangle
    std::map<std::array<std::uint8_t, 4>, double> colors;
    double distance(double z) const
    {
        double best = std::numeric_limits<double>::infinity();
        for (const auto &h : heights)
            best = std::min(best, std::max({h[0] - z, z - h[1], 0.}));
        return best;
    }
};
}
// Appends 1 surface mesh per ocean body. `sheets` holds the lower-case names of the map's water sheet materials.
inline OceanSurfaceResult append_ocean_surfaces(Document &document, const OceanLumps &lumps,
                                                const std::set<std::string> &sheets)
{
    using namespace ocean_detail;
    OceanSurfaceResult result;
    std::vector<Body> bodies;
    if (!read_bodies(lumps, bodies))
    {
        if (std::any_of(document.entities.begin(), document.entities.end(),
                        [](const auto &e) { return e.property("classname") == "water_body"; }))
            result.notes.push_back("The map has water_body entities but no ocean surface data that can be read, so "
                                   "that water is missing.");
        return result;
    }
    std::map<std::string, Sheet> found;
    for (const auto &t : document.terrains)
    {
        if (t.kind != TerrainMeshKind::Surface || t.materials.empty())
            continue;
        std::string key = t.materials.front();
        for (auto &c : key)
            c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
        if (!sheets.contains(key))
            continue;
        auto &sheet = found[key];
        sheet.material = t.materials.front();
        for (const auto &tri : t.triangles)
        {
            const auto &a = t.vertices[tri.indices[0]], &b = t.vertices[tri.indices[1]], &c = t.vertices[tri.indices[2]];
            const double ux = b.position.x - a.position.x, uy = b.position.y - a.position.y,
                         uz = b.position.z - a.position.z, wx = c.position.x - a.position.x,
                         wy = c.position.y - a.position.y, wz = c.position.z - a.position.z;
            const double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
            const double area = std::sqrt(nx * nx + ny * ny + nz * nz) / 2;
            sheet.area += area;
            sheet.uv_area += std::abs((b.uv[0] - a.uv[0]) * (c.uv[1] - a.uv[1]) -
                                      (c.uv[0] - a.uv[0]) * (b.uv[1] - a.uv[1])) / 2;
            sheet.winding += nx * a.normal.x + ny * a.normal.y + nz * a.normal.z;
            sheet.heights.push_back({std::min({a.position.z, b.position.z, c.position.z}),
                                     std::max({a.position.z, b.position.z, c.position.z})});
            for (const auto *v : {&a, &b, &c})
                sheet.colors[v->color] += area;
        }
    }
    std::erase_if(found, [](const auto &s) { return !(s.second.area > 0 && s.second.uv_area > 0); });
    if (found.empty())
    {
        result.notes.push_back("The map has " + std::to_string(bodies.size()) +
                               " ocean surfaces Season 3 cannot draw, and no other water surface whose material could "
                               "replace theirs, so that water is missing.");
        return result;
    }
    const View vertices{lumps.vertices}, indices{lumps.indices};
    std::set<std::string> used;
    for (const auto &body : bodies)
    {
        if (!body.index_count)
            continue;
        // The sheet the map draws nearest to this sea level; of equals, the one that covers more.
        const Sheet *sheet = nullptr;
        double nearest = 0;
        for (const auto &[key, s] : found)
            if (const double d = s.distance(body.z);
                !sheet || d < nearest || (d == nearest && s.area > sheet->area))
            {
                sheet = &s;
                nearest = d;
            }
        const double density = std::sqrt(sheet->uv_area / sheet->area);
        const auto color = std::max_element(sheet->colors.begin(), sheet->colors.end(), [](const auto &a, const auto &b) {
                               return a.second < b.second;
                           })->first;
        TerrainMesh mesh;
        mesh.materials.push_back(sheet->material);
        for (std::size_t v = body.first_vertex; v < std::size_t(body.first_vertex) + body.vertex_count; ++v)
        {
            TerrainVertex out;
            const auto at = v * vertex_stride;
            out.position = {std::bit_cast<float>(vertices.u32(at)), std::bit_cast<float>(vertices.u32(at + 4)),
                            std::bit_cast<float>(vertices.u32(at + 8))};
            out.uv = {out.position.x * density, out.position.y * density};
            out.color = color;
            mesh.vertices.push_back(out);
        }
        for (std::size_t i = body.first_index; i < std::size_t(body.first_index) + body.index_count; i += 3)
        {
            TerrainTriangle tri;
            for (unsigned k = 0; k < 3; ++k)
                tri.indices[k] = indices.u16((i + k) * index_stride);
            const auto &a = mesh.vertices[tri.indices[0]].position, &b = mesh.vertices[tri.indices[1]].position,
                       &c = mesh.vertices[tri.indices[2]].position;
            const double up = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (up == 0)
                continue;
            // Same facing as the map's own sheet: its winding against its normals, applied to a face that looks up.
            if ((up > 0) != (sheet->winding >= 0))
                std::swap(tri.indices[1], tri.indices[2]);
            mesh.triangles.push_back(tri);
        }
        std::string error;
        if (!validate_terrain(mesh, error))
        {
            result.notes.push_back("An ocean surface at height " + std::to_string(body.z) + " was left out: " + error);
            continue;
        }
        mesh.id = document.next_id++;
        ++result.meshes;
        result.vertices += mesh.vertices.size();
        result.triangles += mesh.triangles.size();
        used.insert(sheet->material);
        document.terrains.push_back(std::move(mesh));
    }
    if (result.meshes)
    {
        std::string names;
        for (const auto &name : used)
            names += (names.empty() ? "" : ", ") + name;
        result.notes.push_back(std::to_string(result.meshes) +
                               " ocean surfaces rebuilt as ordinary water, because Season 3 does not load the map's "
                               "ocean data. Material: " + names + ".");
    }
    return result;
}
}
