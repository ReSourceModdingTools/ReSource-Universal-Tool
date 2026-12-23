#include "modules/ReBuild/map_world_view.hpp"
#include "modules/ReBuild/map_face_smoothing.hpp"
#include "engine/map_asset_preview.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "formats/map_compile.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_vpk_source.hpp"
#include "engine/model_material.hpp"
#include "formats/model_preview.hpp"
#include "engine/scene_view.hpp"
#include "map_editor_quick_presets.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <set>

namespace rsr::map
{
namespace
{
void check_cancel(const std::atomic_bool *cancel)
{
    if (cancel && cancel->load())
        throw Error("Map loading was cancelled");
}
std::string plain_error(std::string_view what, const std::string &error)
{
    return error.empty() ? std::string(what) : std::string(what) + ": " + error;
}
}

LoadedMapDocument load_map_document(const fs::path &path)
{
    LoadedMapDocument out;
    std::string error;
    auto source = path;
    if (is_map_vpk_path(source))
    {
        RetailMapVpk vpk;
        if (!resolve_retail_map_vpk(source, vpk, error))
            throw Error(plain_error("Cannot open this map VPK", error));
        auto cached = retail_map_vpk_cached_bsp(vpk);
        std::error_code ec;
        if (!fs::is_regular_file(cached, ec) && !extract_retail_map_vpk(vpk, cached, error))
            throw Error(plain_error("Cannot unpack this map VPK", error));
        source = cached;
        out.level = vpk.map;
    }
    out.document_path = source;
    if (out.level.empty())
    {
        auto stem = source.filename();
        while (stem.has_extension())
            stem = stem.stem();
        out.level = path_text(stem);
    }
    if (has_rbsp_header(source))
    {
        BspImportReport imported;
        if (!load_titanfall2_bsp(source, out.document, imported, error))
            throw Error(plain_error("Cannot read this map", error));
        out.warnings = imported.warnings;
        if (rsr::map::bsp::engine_version_accepted(imported.version))
        {
            std::string sidecar;
            if (!ensure_apex_map_asset_sidecar(source, sidecar))
                out.warnings.push_back(plain_error("The map's game file list could not be written", sidecar));
        }
        return out;
    }
    std::error_code ec;
    auto bytes = fs::file_size(source, ec);
    if (ec || bytes > map_project_max_bytes || bytes > std::uintmax_t((std::numeric_limits<std::streamsize>::max)()))
        throw Error(ec ? "This map file is unavailable" : "This map file is larger than a project can be");
    std::ifstream f(source, std::ios::binary);
    std::string text(std::size_t(bytes), '\0');
    if (!f || !f.read(text.data(), std::streamsize(text.size())))
        throw Error("Cannot read this map file");
    const bool project = lower(path_text(source.extension())) == ".rmap";
    if (!(project ? parse_project(text, out.document, error) : parse(text, out.document, error)))
        throw Error(plain_error("Cannot read this map", error));
    return out;
}

MapWorldPick::MapWorldPick(std::vector<std::array<float, 9>> triangles) : tris(std::move(triangles))
{
    if (tris.empty())
        return;
    const std::size_t n = tris.size();
    std::vector<std::array<float, 3>> centre(n);
    std::vector<std::size_t> order(n);
    const double inf = std::numeric_limits<double>::infinity();
    low = {inf, inf, inf};
    high = {-inf, -inf, -inf};
    for (std::size_t i = 0; i < n; ++i)
    {
        order[i] = i;
        for (int a = 0; a < 3; ++a)
        {
            centre[i][a] = (tris[i][a] + tris[i][3 + a] + tris[i][6 + a]) / 3;
            for (int v = 0; v < 3; ++v)
            {
                low[a] = (std::min)(low[a], double(tris[i][v * 3 + a]));
                high[a] = (std::max)(high[a], double(tris[i][v * 3 + a]));
            }
        }
    }
    nodes.reserve(2 * n);
    nodes.push_back({});
    struct Task
    {
        std::size_t node, begin, end;
    };
    std::vector<Task> stack{{0, 0, n}};
    constexpr std::size_t leaf = 4; // triangles per leaf: BVH granularity only, every triangle is kept
    const float finf = std::numeric_limits<float>::infinity();
    while (!stack.empty())
    {
        const auto task = stack.back();
        stack.pop_back();
        float lo[3]{finf, finf, finf}, hi[3]{-finf, -finf, -finf}, clo[3]{finf, finf, finf},
            chi[3]{-finf, -finf, -finf};
        for (std::size_t i = task.begin; i < task.end; ++i)
        {
            const auto &t = tris[order[i]];
            for (int a = 0; a < 3; ++a)
            {
                for (int v = 0; v < 3; ++v)
                {
                    lo[a] = (std::min)(lo[a], t[v * 3 + a]);
                    hi[a] = (std::max)(hi[a], t[v * 3 + a]);
                }
                clo[a] = (std::min)(clo[a], centre[order[i]][a]);
                chi[a] = (std::max)(chi[a], centre[order[i]][a]);
            }
        }
        std::copy(lo, lo + 3, nodes[task.node].low);
        std::copy(hi, hi + 3, nodes[task.node].high);
        int axis = 0;
        for (int a = 1; a < 3; ++a)
            if (chi[a] - clo[a] > chi[axis] - clo[axis])
                axis = a;
        if (task.end - task.begin <= leaf || !(chi[axis] > clo[axis]))
        {
            nodes[task.node].first = task.begin;
            nodes[task.node].count = task.end - task.begin;
            continue;
        }
        const auto mid = task.begin + (task.end - task.begin) / 2;
        std::nth_element(order.begin() + std::ptrdiff_t(task.begin), order.begin() + std::ptrdiff_t(mid),
                         order.begin() + std::ptrdiff_t(task.end),
                         [&](std::size_t a, std::size_t b) { return centre[a][axis] < centre[b][axis]; });
        const auto children = nodes.size();
        nodes[task.node].first = children;
        nodes[task.node].count = 0;
        nodes.push_back({});
        nodes.push_back({});
        stack.push_back({children, task.begin, mid});
        stack.push_back({children + 1, mid, task.end});
    }
    std::vector<std::array<float, 9>> sorted(n);
    for (std::size_t i = 0; i < n; ++i)
        sorted[i] = tris[order[i]];
    tris = std::move(sorted);
}

std::optional<MapWorldPick::Hit> MapWorldPick::ray(std::array<double, 3> origin, std::array<double, 3> direction,
                                                   double max_distance) const
{
    if (nodes.empty())
        return std::nullopt;
    for (int a = 0; a < 3; ++a)
        if (!std::isfinite(origin[a]) || !std::isfinite(direction[a]))
            return std::nullopt;
    if (direction[0] == 0 && direction[1] == 0 && direction[2] == 0)
        return std::nullopt;
    double best = max_distance < 0 ? std::numeric_limits<double>::infinity() : max_distance;
    std::size_t hit = SIZE_MAX;
    const auto box = [&](const Node &node) {
        double nearest = 0, farthest = best;
        for (int a = 0; a < 3; ++a)
        {
            if (direction[a] == 0)
            {
                if (origin[a] < node.low[a] || origin[a] > node.high[a])
                    return false;
                continue;
            }
            double t0 = (node.low[a] - origin[a]) / direction[a], t1 = (node.high[a] - origin[a]) / direction[a];
            if (t0 > t1)
                std::swap(t0, t1);
            nearest = (std::max)(nearest, t0);
            farthest = (std::min)(farthest, t1);
            if (nearest > farthest)
                return false;
        }
        return true;
    };
    std::vector<std::size_t> stack{0};
    while (!stack.empty())
    {
        const auto node = nodes[stack.back()];
        stack.pop_back();
        if (!box(node))
            continue;
        if (!node.count)
        {
            stack.push_back(node.first);
            stack.push_back(node.first + 1);
            continue;
        }
        for (std::size_t i = node.first; i < node.first + node.count; ++i)
        {
            // Moller-Trumbore, both faces.
            const auto &t = tris[i];
            const double e1[3]{double(t[3]) - t[0], double(t[4]) - t[1], double(t[5]) - t[2]},
                e2[3]{double(t[6]) - t[0], double(t[7]) - t[1], double(t[8]) - t[2]};
            const double p[3]{direction[1] * e2[2] - direction[2] * e2[1], direction[2] * e2[0] - direction[0] * e2[2],
                              direction[0] * e2[1] - direction[1] * e2[0]};
            const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
            if (det == 0 || !std::isfinite(det))
                continue;
            const double f = 1 / det, s[3]{origin[0] - t[0], origin[1] - t[1], origin[2] - t[2]};
            const double u = f * (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]);
            if (u < 0 || u > 1)
                continue;
            const double q[3]{s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]};
            const double v = f * (direction[0] * q[0] + direction[1] * q[1] + direction[2] * q[2]);
            if (v < 0 || u + v > 1)
                continue;
            const double distance = f * (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]);
            if (distance >= 0 && distance <= best)
            {
                best = distance;
                hit = i;
            }
        }
    }
    if (hit == SIZE_MAX)
        return std::nullopt;
    const auto &t = tris[hit];
    const Vec3 a{t[0], t[1], t[2]}, b{t[3], t[4], t[5]}, c{t[6], t[7], t[8]};
    auto normal = normalized(cross(b - a, c - a));
    if (normal.x * direction[0] + normal.y * direction[1] + normal.z * direction[2] > 0)
        normal = normal * -1;
    Hit out;
    out.distance = best;
    out.point = {origin[0] + direction[0] * best, origin[1] + direction[1] * best, origin[2] + direction[2] * best};
    out.normal = {normal.x, normal.y, normal.z};
    return out;
}

std::optional<double> MapWorldPick::ground(std::array<double, 3> point) const
{
    if (auto below = ray(point, {0, 0, -1}))
        return below->point[2];
    if (auto above = ray(point, {0, 0, 1}))
        return above->point[2];
    return std::nullopt;
}

namespace
{
struct WorldVertex
{
    float position[3], normal[3], uv[2], uv2[2];
    std::uint32_t color = 0xffffffff;
};
// Triangles of 1 material that fit 1 GPU chunk. texel: brush UVs in texels, divided by the material's texture size
// once it is resolved. decal: drawn after solid surfaces and not picked.
struct Piece
{
    std::uint32_t material = 0;
    bool texel = false, decal = false;
    std::vector<WorldVertex> vertices;
    std::vector<std::uint32_t> indices;
};
struct Geometry
{
    std::vector<std::string> materials;
    std::map<std::string, std::uint32_t> slots;
    std::vector<Piece> pieces;
    std::map<std::uint64_t, std::size_t> open;
    std::array<std::size_t, 2> limits = scene_world_chunk_limits();
    std::vector<std::array<float, 9>> pick;
    std::size_t skipped_brushes = 0, skipped_triangles = 0;
    std::uint32_t slot(const std::string &name)
    {
        auto [found, inserted] = slots.emplace(name, std::uint32_t(materials.size()));
        if (inserted)
            materials.push_back(name);
        return found->second;
    }
    // Piece with room for 1 more triangle of up to 3 new vertices.
    std::size_t piece(std::uint32_t material, bool texel, bool decal)
    {
        const auto key = (std::uint64_t(material) << 2) | (texel ? 2u : 0u) | (decal ? 1u : 0u);
        auto found = open.find(key);
        if (found != open.end())
        {
            const auto &p = pieces[found->second];
            if (p.vertices.size() + 3 <= limits[0] && p.indices.size() + 3 <= limits[1])
                return found->second;
        }
        Piece p;
        p.material = material;
        p.texel = texel;
        p.decal = decal;
        pieces.push_back(std::move(p));
        open[key] = pieces.size() - 1;
        return pieces.size() - 1;
    }
};
bool finite_point(const TerrainPoint &p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
void add_terrain(Geometry &g, const TerrainMesh &mesh)
{
    const bool decal = mesh.kind == TerrainMeshKind::Decal;
    std::vector<std::uint32_t> slots(mesh.materials.size());
    for (std::size_t i = 0; i < mesh.materials.size(); ++i)
        slots[i] = g.slot(mesh.materials[i]);
    // Layered meshes blend material_layers by vertex weight; the first layer stands for the surface here.
    const auto fallback = g.slot(mesh.material_layers.empty() ? std::string{} : mesh.material_layers.front());
    std::vector<std::size_t> stamp(mesh.vertices.size(), SIZE_MAX);
    std::vector<std::uint32_t> remap(mesh.vertices.size());
    for (const auto &tri : mesh.triangles)
    {
        bool valid = true;
        for (auto index : tri.indices)
            valid = valid && index < mesh.vertices.size() && finite_point(mesh.vertices[index].position) &&
                    std::isfinite(mesh.vertices[index].uv[0]) && std::isfinite(mesh.vertices[index].uv[1]);
        if (!valid)
        {
            ++g.skipped_triangles;
            continue;
        }
        const auto material = tri.material < slots.size() ? slots[tri.material] : fallback;
        const auto &projection = mesh.uv_projection;
        const auto index = g.piece(material, projection.has_value(), decal);
        const auto corner = [&](std::size_t i) {
            const auto &q = mesh.vertices[tri.indices[i]].position;
            return Vec3{q.x, q.y, q.z};
        };
        const auto facing = projection ? cross(corner(1) - corner(0), corner(2) - corner(0)) : Vec3{};
        auto &p = g.pieces[index];
        for (auto source : tri.indices)
        {
            // Projected corners take their UV from the triangle, so they are not shared.
            if (projection || stamp[source] != index)
            {
                const auto &v = mesh.vertices[source];
                WorldVertex w;
                w.position[0] = float(v.position.x);
                w.position[1] = float(v.position.y);
                w.position[2] = float(v.position.z);
                const bool normal = finite_point(v.normal);
                w.normal[0] = normal ? float(v.normal.x) : 0;
                w.normal[1] = normal ? float(v.normal.y) : 0;
                w.normal[2] = normal ? float(v.normal.z) : 1;
                const auto uv = projection ? brush_texel_uv({v.position.x, v.position.y, v.position.z}, facing, *projection)
                                           : v.uv;
                w.uv[0] = float(uv[0]);
                w.uv[1] = float(uv[1]);
                const bool lightmap = v.lightmap_uv[0] >= 0 && v.lightmap_uv[1] >= 0;
                w.uv2[0] = lightmap ? v.lightmap_uv[0] : 0;
                w.uv2[1] = lightmap ? v.lightmap_uv[1] : 0;
                w.color = std::uint32_t(v.color[0]) | std::uint32_t(v.color[1]) << 8 |
                          std::uint32_t(v.color[2]) << 16 | std::uint32_t(v.color[3]) << 24;
                stamp[source] = index;
                remap[source] = std::uint32_t(p.vertices.size());
                p.vertices.push_back(w);
            }
            p.indices.push_back(remap[source]);
        }
        if (!decal)
        {
            std::array<float, 9> t{};
            for (int j = 0; j < 3; ++j)
            {
                const auto &pos = mesh.vertices[tri.indices[j]].position;
                t[j * 3] = float(pos.x);
                t[j * 3 + 1] = float(pos.y);
                t[j * 3 + 2] = float(pos.z);
            }
            g.pick.push_back(t);
        }
    }
}
// corner_normals: 1 entry per polygon, empty where the face is flat.
void add_brush(Geometry &g, const Brush &brush, const std::vector<FacePolygon> &faces,
               std::span<const std::vector<Vec3>> corner_normals)
{
    for (const auto &polygon : faces)
    {
        const auto &smooth = corner_normals[std::size_t(&polygon - faces.data())];
        if (polygon.face_index >= brush.faces.size() || polygon.vertices.size() < 3)
            continue;
        const auto &face = brush.faces[polygon.face_index];
        const auto normal = normalized(cross(face.points[2] - face.points[0], face.points[1] - face.points[0]));
        if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
            continue;
        const auto &uv = face.uv;
        const bool projected = std::isfinite(uv.shift_u) && std::isfinite(uv.shift_v) && std::isfinite(uv.rotation) &&
                               std::isfinite(uv.scale_u) && std::isfinite(uv.scale_v) && uv.scale_u != 0 &&
                               uv.scale_v != 0;
        const auto material = g.slot(face.material);
        const auto vertex = [&](const Vec3 &point, const Vec3 &shading) {
            WorldVertex w{};
            w.position[0] = float(point.x);
            w.position[1] = float(point.y);
            w.position[2] = float(point.z);
            w.normal[0] = float(shading.x);
            w.normal[1] = float(shading.y);
            w.normal[2] = float(shading.z);
            if (projected)
            {
                const auto texel = brush_texel_uv(point, normal, uv);
                w.uv[0] = float(texel[0]);
                w.uv[1] = float(texel[1]);
            }
            w.color = 0xffffffff;
            return w;
        };
        for (std::size_t k = 1; k + 1 < polygon.vertices.size(); ++k)
        {
            const std::array<Vec3, 3> points{polygon.vertices[0], polygon.vertices[k], polygon.vertices[k + 1]};
            const std::array<std::size_t, 3> corners{0, k, k + 1};
            auto &p = g.pieces[g.piece(material, true, false)];
            std::array<float, 9> t{};
            for (int j = 0; j < 3; ++j)
            {
                p.indices.push_back(std::uint32_t(p.vertices.size()));
                p.vertices.push_back(vertex(points[j], smooth.empty() ? normal : smooth[corners[j]]));
                t[j * 3] = float(points[j].x);
                t[j * 3 + 1] = float(points[j].y);
                t[j * 3 + 2] = float(points[j].z);
            }
            g.pick.push_back(t);
        }
    }
}
void add_brushes(Geometry &g, const Entity &entity)
{
    std::vector<std::vector<FacePolygon>> polygons_of(entity.brushes.size());
    std::vector<SmoothingFace> faces;
    std::string error;
    for (std::size_t i = 0; i < entity.brushes.size(); ++i)
        if (map::polygons(entity.brushes[i], polygons_of[i], error))
            append_smoothing_faces(entity.brushes[i], polygons_of[i], faces);
        else
        {
            polygons_of[i].clear();
            ++g.skipped_brushes;
        }
    const auto normals = smooth_corner_normals(faces);
    std::size_t first = 0;
    for (std::size_t i = 0; i < entity.brushes.size(); ++i)
    {
        add_brush(g, entity.brushes[i], polygons_of[i], std::span(normals).subspan(first, polygons_of[i].size()));
        first += polygons_of[i].size();
    }
}
// Packs pieces into GPU chunks in draw order: solid surfaces first, decals after.
std::vector<ModelPreview> make_chunks(Geometry &g, const std::vector<ModelMaterialBinding> &bindings)
{
    std::vector<ModelPreview> chunks;
    std::vector<PreviewMaterial> materials(g.materials.size());
    for (std::size_t i = 0; i < g.materials.size(); ++i)
        materials[i].name = g.materials[i];
    for (bool decal : {false, true})
        for (auto &piece : g.pieces)
        {
            if (piece.decal != decal || piece.indices.empty())
                continue;
            if (chunks.empty() || chunks.back().vertices.size() + piece.vertices.size() > g.limits[0] ||
                chunks.back().indices.size() + piece.indices.size() > g.limits[1])
            {
                ModelPreview chunk;
                chunk.name = "map world";
                chunk.materials = materials;
                chunks.push_back(std::move(chunk));
            }
            auto &chunk = chunks.back();
            double width = 1, height = 1;
            if (piece.texel)
            {
                // Same sizes ReBuild and map compile use: the material's full texture size, else the compile default.
                width = CompileMaterial{}.width;
                height = CompileMaterial{}.height;
                if (piece.material < bindings.size() && bindings[piece.material])
                {
                    const auto d = bindings[piece.material].texture_dimensions();
                    if (d[0] && d[1])
                    {
                        width = d[0];
                        height = d[1];
                    }
                }
            }
            PreviewSubmesh mesh;
            mesh.first_vertex = std::uint32_t(chunk.vertices.size());
            mesh.vertex_count = std::uint32_t(piece.vertices.size());
            mesh.first_index = std::uint32_t(chunk.indices.size());
            mesh.index_count = std::uint32_t(piece.indices.size());
            mesh.material_slot = piece.material;
            chunk.vertices.reserve(chunk.vertices.size() + piece.vertices.size());
            for (const auto &w : piece.vertices)
            {
                PreviewVertex v;
                v.position = {w.position[0], w.position[1], w.position[2]};
                v.normal = {w.normal[0], w.normal[1], w.normal[2]};
                v.uv = {float(w.uv[0] / width), float(w.uv[1] / height)};
                v.uv2 = {w.uv2[0], w.uv2[1]};
                v.color = w.color;
                chunk.vertices.push_back(std::move(v));
            }
            chunk.indices.reserve(chunk.indices.size() + piece.indices.size());
            for (auto i : piece.indices)
                chunk.indices.push_back(mesh.first_vertex + i);
            chunk.submeshes.push_back(mesh);
            piece.vertices = {};
            piece.indices = {};
        }
    return chunks;
}
}

MapWorldView load_map_world_view(const fs::path &path, std::shared_ptr<const std::vector<Package>> loaded,
                                 ID3D11Device *device, const std::atomic_bool *cancel)
{
    MapWorldView out;
    out.source = path;
    auto opened = load_map_document(path);
    out.document_path = opened.document_path;
    out.level = opened.level;
    out.warnings = std::move(opened.warnings);
    check_cancel(cancel);

    Geometry g;
    for (const auto &entity : opened.document.entities)
        add_brushes(g, entity);
    for (const auto &terrain : opened.document.terrains)
        add_terrain(g, terrain);
    opened.document = {};
    if (g.skipped_brushes)
        out.warnings.push_back(std::to_string(g.skipped_brushes) + " brushes have no closed shape and are not shown");
    if (g.skipped_triangles)
        out.warnings.push_back(std::to_string(g.skipped_triangles) +
                               " surface triangles have broken points and are not shown");
    out.pick = std::make_shared<MapWorldPick>(std::move(g.pick));
    check_cancel(cancel);

    // Game files: the loaded set plus the packages the map's asset list names (as ReBuild mounts on open).
    auto sidecar = read_map_asset_sidecar(out.document_path);
    auto packages = loaded;
    if (!sidecar.providers.empty())
    {
        std::set<std::string> present;
        if (loaded)
            for (const auto &p : *loaded)
                present.insert(lower(path_text(p.path)));
        std::vector<fs::path> wanted;
        for (const auto &provider : sidecar.providers)
            if (!present.contains(lower(provider)))
                wanted.push_back(path_utf8(provider));
        if (!wanted.empty())
        {
            try
            {
                auto extra = load_map_asset_provider_packages(wanted);
                if (extra && !extra->empty())
                {
                    auto merged = std::make_shared<std::vector<Package>>();
                    if (loaded)
                        *merged = *loaded;
                    merged->insert(merged->end(), extra->begin(), extra->end());
                    packages = std::move(merged);
                }
            }
            catch (const std::exception &e)
            {
                out.warnings.push_back(std::string("The map's game files could not be opened: ") + e.what());
            }
        }
    }
    check_cancel(cancel);

    auto resolved = std::make_shared<MapMaterialSet>(resolve_map_materials(packages, device, g.materials,
                                                                           sidecar.aliases));
    out.materials = g.materials.size();
    for (const auto &binding : resolved->bindings)
        if (binding)
            ++out.textured;
        else if (out.first_material_blocker.empty())
            out.first_material_blocker = binding.blocker;
    check_cancel(cancel);

    auto chunks = make_chunks(g, resolved->bindings);
    out.world = prepare_scene_world(device, std::move(chunks), resolved->bindings, resolved);
    out.triangles = scene_world_triangles(*out.world);
    return out;
}
}
