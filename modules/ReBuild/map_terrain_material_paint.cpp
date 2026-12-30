#include "formats/map_terrain_material_paint.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
namespace rsr::map
{
namespace
{
double coord(TerrainPoint p, unsigned a)
{
    return a == 0 ? p.x : a == 1 ? p.y : p.z;
}
double dot(TerrainPoint a, TerrainPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
TerrainPoint sub(TerrainPoint a, TerrainPoint b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
bool finite(TerrainPoint p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
// Makes the shares, 1 per layer, add up to 1. Without any share the base layer covers all.
void normalize(std::vector<float> &weights)
{
    double sum = 0;
    for (auto &v : weights)
        sum += v = std::max(0.f, v);
    if (sum <= 1e-20)
    {
        std::ranges::fill(weights, 0.f);
        weights.front() = 1;
        return;
    }
    for (auto &v : weights)
        v = float(v / sum);
}
double influence(double distance, const TerrainMaterialPaintOptions &o)
{
    double x = distance / o.radius;
    if (x >= 1)
        return 0;
    if (x <= o.hardness || o.falloff == TerrainFalloff::Constant)
        return 1;
    x = std::clamp((x - o.hardness) / (1 - o.hardness), 0., 1.);
    double v = 1 - x;
    switch (o.falloff)
    {
    case TerrainFalloff::Smooth:
        return v * v * (3 - 2 * v);
    case TerrainFalloff::Sharp:
        return v * v;
    case TerrainFalloff::Soft:
        return std::sqrt(v);
    default:
        return v;
    }
}
}
std::uint32_t TerrainMaterialPainter::build(const TerrainMesh &mesh, std::uint32_t first, std::uint32_t count)
{
    const auto index = std::uint32_t(nodes_.size());
    nodes_.push_back({});
    Node node;
    node.first = first;
    node.count = count;
    node.low = node.high = mesh.vertices[indices_[first]].position;
    for (std::uint32_t i = first; i < first + count; ++i)
    {
        auto p = mesh.vertices[indices_[i]].position;
        node.low = {std::min(node.low.x, p.x), std::min(node.low.y, p.y), std::min(node.low.z, p.z)};
        node.high = {std::max(node.high.x, p.x), std::max(node.high.y, p.y), std::max(node.high.z, p.z)};
    }
    if (count > 64)
    {
        auto extent = sub(node.high, node.low);
        unsigned axis = extent.y > extent.x ? 1 : 0;
        if (extent.z > coord(extent, axis))
            axis = 2;
        const auto middle = first + count / 2;
        std::nth_element(
            indices_.begin() + first, indices_.begin() + middle, indices_.begin() + first + count, [&](auto a, auto b) {
                const auto x = coord(mesh.vertices[a].position, axis), y = coord(mesh.vertices[b].position, axis);
                return x == y ? a < b : x < y;
            });
        node.left = build(mesh, first, count / 2);
        node.right = build(mesh, middle, count - count / 2);
        node.count = 0;
    }
    nodes_[index] = node;
    return index;
}
bool TerrainMaterialPainter::reset(const TerrainMesh &mesh, std::string &error)
{
    error.clear();
    try
    {
        if (!validate_terrain(mesh, error))
            return false;
        if (mesh.kind != TerrainMeshKind::Surface)
            throw std::runtime_error("Material painting requires terrain surface geometry");
        TerrainMaterialPainter next;
        next.id_ = mesh.id;
        next.vertex_count_ = mesh.vertices.size();
        next.triangle_count_ = mesh.triangles.size();
        next.indices_.resize(mesh.vertices.size());
        std::iota(next.indices_.begin(), next.indices_.end(), 0u);
        next.nodes_.reserve((mesh.vertices.size() / 32) + 2);
        next.build(mesh, 0, std::uint32_t(mesh.vertices.size()));
        next.offsets_.resize(mesh.vertices.size() + 1);
        for (const auto &t : mesh.triangles)
            for (auto i : t.indices)
                next.offsets_[i + 1] += 2;
        std::partial_sum(next.offsets_.begin(), next.offsets_.end(), next.offsets_.begin());
        next.neighbors_.resize(next.offsets_.back());
        auto cursors = next.offsets_;
        for (const auto &t : mesh.triangles)
            for (unsigned j = 0; j < 3; ++j)
            {
                auto a = t.indices[j];
                next.neighbors_[cursors[a]++] = t.indices[(j + 1) % 3];
                next.neighbors_[cursors[a]++] = t.indices[(j + 2) % 3];
            }
        *this = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool TerrainMaterialPainter::paint(const TerrainMesh &mesh, const TerrainMaterialPaintOptions &o,
                                   TerrainMaterialPaintEdit &output, std::string &error) const
{
    error.clear();
    try
    {
        if (mesh.id != id_ || mesh.vertices.size() != vertex_count_ || mesh.triangles.size() != triangle_count_ ||
            nodes_.empty())
            throw std::runtime_error("Material paint geometry cache is stale");
        const auto layers = unsigned(mesh.material_layers.size());
        if (!layers || o.layer >= layers)
            throw std::runtime_error("Choose a configured terrain material layer");
        if (o.mode != TerrainMaterialPaintMode::Paint && o.mode != TerrainMaterialPaintMode::Erase &&
            o.mode != TerrainMaterialPaintMode::Smooth)
            throw std::runtime_error("Unknown material paint operation");
        if (!finite(o.center) || !finite(o.direction) || !std::isfinite(o.radius) || o.radius <= 0 || o.radius > 1e7 ||
            !std::isfinite(o.strength) || o.strength < 0 || o.strength > 1e4 || !std::isfinite(o.seconds) ||
            o.seconds < 0 || o.seconds > 1 || !std::isfinite(o.hardness) || o.hardness < 0 || o.hardness >= 1)
            throw std::runtime_error("Invalid material brush parameters");
        if (o.falloff != TerrainFalloff::Smooth && o.falloff != TerrainFalloff::Linear &&
            o.falloff != TerrainFalloff::Sharp && o.falloff != TerrainFalloff::Soft &&
            o.falloff != TerrainFalloff::Constant)
            throw std::runtime_error("Unknown material brush falloff");
        if (!std::isfinite(o.opacity) || o.opacity < 0 || o.opacity > 1)
            throw std::runtime_error("Invalid material brush amount");
        std::vector<float> blend;
        if (o.blend)
        {
            float sum = 0;
            for (std::size_t c = 0; c < o.weights.size(); ++c)
            {
                if (!std::isfinite(o.weights[c]) || o.weights[c] < 0 || (c >= layers && o.weights[c] > 0))
                    throw std::runtime_error("The picked blend does not match this terrain's layers");
                sum += o.weights[c];
            }
            if (sum <= 0)
                throw std::runtime_error("The picked blend holds no layer");
            blend = o.weights;
            blend.resize(layers);
            normalize(blend);
        }
        const auto magnitude = std::sqrt(dot(o.direction, o.direction));
        if (!std::isfinite(magnitude) || magnitude < 1e-12)
            throw std::runtime_error("Material brush plane needs a finite nonzero direction");
        const TerrainPoint normal{o.direction.x / magnitude, o.direction.y / magnitude, o.direction.z / magnitude};
        if (o.shape != TerrainBrushShape::Circle && o.shape != TerrainBrushShape::Square)
            throw std::runtime_error("Unknown material brush shape");
        // Same footprint axes and metric as the sculpt brush (terrain_brush_axes/terrain_brush_reach).
        TerrainPoint tangent, bitangent;
        terrain_brush_axes(normal, tangent, bitangent);
        const double bound = terrain_brush_bound(o.shape);
        auto distance = [&](TerrainPoint p) {
            const auto d = sub(p, o.center);
            return terrain_brush_reach(dot(d, tangent), dot(d, bitangent), o.projected_plane ? 0. : dot(d, normal),
                                       o.shape);
        };
        // Node culling: Euclidean distance to the node centre (projected when the footprint is).
        auto centre_distance = [&](TerrainPoint p) {
            auto d = sub(p, o.center);
            if (o.projected_plane)
            {
                auto h = dot(d, normal);
                d = {d.x - normal.x * h, d.y - normal.y * h, d.z - normal.z * h};
            }
            return std::sqrt(std::max(0., dot(d, d)));
        };
        TerrainMaterialPaintEdit edit;
        std::vector<std::uint32_t> stack{0};
        std::vector<float> target(layers), weights(layers);
        while (!stack.empty())
        {
            if (o.cancel && o.cancel->load(std::memory_order_relaxed))
                throw std::runtime_error("Material paint canceled");
            const auto index = stack.back();
            stack.pop_back();
            const auto &node = nodes_[index];
            ++edit.visited_nodes;
            const TerrainPoint center{(node.low.x + node.high.x) * .5, (node.low.y + node.high.y) * .5,
                                      (node.low.z + node.high.z) * .5};
            const auto extent = sub(node.high, node.low);
            if (centre_distance(center) > o.radius * bound + std::sqrt(dot(extent, extent)) * .5)
                continue;
            if (!node.count)
            {
                stack.push_back(node.right);
                stack.push_back(node.left);
                continue;
            }
            for (auto cursor = node.first; cursor < node.first + node.count; ++cursor)
            {
                auto i = indices_[cursor];
                const auto &vertex = mesh.vertices[i];
                ++edit.tested_vertices;
                const auto falloff = influence(distance(vertex.position), o);
                if (!falloff || o.strength == 0 || o.seconds == 0)
                    continue;
                const auto alpha = 1 - std::exp(-o.strength * o.seconds * falloff);
                vertex.material_weights.spread(target);
                if (o.mode == TerrainMaterialPaintMode::Paint)
                {
                    if (o.blend)
                        target = blend;
                    else
                    {
                        const double held = target[o.layer], reach = std::max(o.opacity, held);
                        double rest = 0;
                        for (unsigned c = 0; c < layers; ++c)
                            if (c != o.layer)
                                rest += target[c];
                        if (rest > 1e-12)
                            for (unsigned c = 0; c < layers; ++c)
                                target[c] = float(target[c] * (1 - reach) / rest);
                        target[o.layer] = rest > 1e-12 ? float(reach) : 1.f;
                    }
                }
                else if (o.mode == TerrainMaterialPaintMode::Erase)
                {
                    target[o.layer] = 0;
                    double sum = 0;
                    for (auto v : target)
                        sum += v;
                    if (sum < 1e-12)
                    {
                        if (layers < 2)
                            continue;
                        target[o.layer == 0 ? 1 : 0] = 1;
                    }
                    normalize(target);
                }
                else
                {
                    const auto count = offsets_[i + 1] - offsets_[i];
                    if (!count)
                        continue;
                    std::ranges::fill(target, 0.f);
                    for (auto j = offsets_[i]; j < offsets_[i + 1]; ++j)
                        for (const auto &share : mesh.vertices[neighbors_[j]].material_weights.shares())
                            if (share.weight != 0)
                                target[share.layer] += share.weight / float(count);
                }
                vertex.material_weights.spread(weights);
                for (unsigned c = 0; c < layers; ++c)
                    weights[c] = float(weights[c] + (target[c] - weights[c]) * alpha);
                normalize(weights);
                if (const auto after = TerrainLayerWeights::of(weights); after != vertex.material_weights)
                    edit.vertices.push_back({i, vertex.material_weights, after});
            }
        }
        output = std::move(edit);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
double triangle_area(const TerrainMesh &mesh, const TerrainTriangle &t)
{
    const auto a = mesh.vertices[t.indices[0]].position;
    const auto u = sub(mesh.vertices[t.indices[1]].position, a), v = sub(mesh.vertices[t.indices[2]].position, a);
    const TerrainPoint n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    return std::sqrt(dot(n, n)) * .5;
}
using Corners = std::array<TerrainLayerWeights, 3>;
// How many layers show on a triangle.
std::size_t shown_layers(const Corners &corners)
{
    std::array<std::uint32_t, 3 * std::tuple_size_v<std::remove_cvref_t<decltype(corners[0].shares())>>> shown;
    std::size_t count = 0;
    for (const auto &w : corners)
        for (const auto &share : w.shares())
            if (share.weight > terrain_visible_weight &&
                std::find(shown.begin(), shown.begin() + count, share.layer) == shown.begin() + count)
                shown[count++] = share.layer;
    return count;
}
// Keeps the layers of the pair and normalizes; false when nothing would change or nothing would be left.
bool keep_layers(TerrainLayerWeights &weights, const TerrainTriangleLayers &pair, std::vector<float> &row)
{
    float kept = 0, dropped = 0;
    const auto stays = [&](std::size_t layer) { return layer == pair.base || layer == pair.top; };
    for (const auto &share : weights.shares())
        (stays(share.layer) ? kept : dropped) += share.weight;
    if (dropped <= 0 || kept <= terrain_visible_weight)
        return false;
    weights.spread(row);
    for (std::size_t c = 0; c < row.size(); ++c)
        row[c] = stays(c) ? row[c] / kept : 0;
    weights = TerrainLayerWeights::of(row);
    return true;
}
}
double terrain_material_influence(double distance, const TerrainMaterialPaintOptions &options)
{
    return influence(distance, options);
}
std::vector<double> terrain_material_coverage(const TerrainMesh &mesh)
{
    std::vector<double> share(std::max<std::size_t>(1, mesh.material_layers.size()));
    double total = 0;
    for (const auto &t : mesh.triangles)
    {
        const double area = triangle_area(mesh, t);
        total += area;
        for (auto i : t.indices)
            for (const auto &held : mesh.vertices[i].material_weights.shares())
                if (held.weight != 0 && held.layer < share.size())
                    share[held.layer] += area * held.weight / 3;
    }
    if (total > 0)
        for (auto &v : share)
            v /= total;
    return share;
}
std::size_t terrain_mixed_triangles(const TerrainMesh &mesh)
{
    std::size_t mixed = 0;
    for (const auto &t : mesh.triangles)
        mixed += shown_layers({mesh.vertices[t.indices[0]].material_weights,
                               mesh.vertices[t.indices[1]].material_weights,
                               mesh.vertices[t.indices[2]].material_weights}) > 2;
    return mixed;
}
std::vector<TerrainMaterialWeightChange> terrain_keep_top_two(const TerrainMesh &mesh)
{
    const auto layers = mesh.material_layers.size();
    std::vector<float> row(layers);
    std::vector<TerrainLayerWeights> weights(mesh.vertices.size());
    for (std::size_t i = 0; i < weights.size(); ++i)
    {
        weights[i] = mesh.vertices[i].material_weights;
        keep_layers(weights[i], terrain_triangle_layers({weights[i], weights[i], weights[i]}, layers), row);
    }
    // Every step takes at least 1 layer from a vertex and never adds one, so this ends.
    for (bool again = true; again;)
    {
        again = false;
        for (const auto &t : mesh.triangles)
        {
            const auto &i = t.indices;
            const Corners corners{weights[i[0]], weights[i[1]], weights[i[2]]};
            if (shown_layers(corners) <= 2)
                continue;
            const auto keep = terrain_triangle_layers(corners, layers);
            for (auto v : i)
                again |= keep_layers(weights[v], keep, row);
        }
    }
    std::vector<TerrainMaterialWeightChange> changes;
    for (std::size_t i = 0; i < weights.size(); ++i)
        if (weights[i] != mesh.vertices[i].material_weights)
            changes.push_back({std::uint32_t(i), mesh.vertices[i].material_weights, weights[i]});
    return changes;
}
bool terrain_material_weights_at(const TerrainMesh &mesh, std::size_t triangle, TerrainPoint point,
                                 std::vector<float> &weights)
{
    // Barycentric coordinates of the closest point inside the triangle; returns its squared distance.
    auto closest = [&](const TerrainTriangle &t, std::array<double, 3> &at) {
        const auto a = mesh.vertices[t.indices[0]].position, b = mesh.vertices[t.indices[1]].position,
                   c = mesh.vertices[t.indices[2]].position;
        auto away = [&](const std::array<double, 3> &w) {
            const auto d = sub({a.x * w[0] + b.x * w[1] + c.x * w[2], a.y * w[0] + b.y * w[1] + c.y * w[2],
                                a.z * w[0] + b.z * w[1] + c.z * w[2]},
                               point);
            return dot(d, d);
        };
        const auto u = sub(b, a), v = sub(c, a), p = sub(point, a);
        const double uu = dot(u, u), uv = dot(u, v), vv = dot(v, v), pu = dot(p, u), pv = dot(p, v),
                     det = uu * vv - uv * uv;
        if (det > 0)
        {
            const double y = (vv * pu - uv * pv) / det, z = (uu * pv - uv * pu) / det;
            if (y >= 0 && z >= 0 && y + z <= 1)
            {
                at = {1 - y - z, y, z};
                return away(at);
            }
        }
        double best = std::numeric_limits<double>::infinity();
        const TerrainPoint corners[] = {a, b, c};
        for (unsigned e = 0; e < 3; ++e)
        {
            const unsigned next = (e + 1) % 3;
            const auto edge = sub(corners[next], corners[e]);
            const double size = dot(edge, edge),
                         s = size > 0 ? std::clamp(dot(sub(point, corners[e]), edge) / size, 0., 1.) : 0.;
            std::array<double, 3> w{};
            w[e] = 1 - s;
            w[next] = s;
            if (const double d = away(w); d < best)
            {
                best = d;
                at = w;
            }
        }
        return best;
    };
    if (mesh.triangles.empty() || !finite(point))
        return false;
    std::size_t found = mesh.triangles.size();
    std::array<double, 3> at{}, trial{};
    double best = std::numeric_limits<double>::infinity();
    if (triangle < mesh.triangles.size())
    {
        best = closest(mesh.triangles[triangle], at);
        found = triangle;
    }
    // A picked point carries rounding error in proportion to its coordinates.
    const double reach = std::max({1., std::abs(point.x), std::abs(point.y), std::abs(point.z)}) * 1e-6;
    if (best > reach * reach)
        for (std::size_t i = 0; i < mesh.triangles.size(); ++i)
            if (const double d = closest(mesh.triangles[i], trial); d < best)
            {
                best = d;
                found = i;
                at = trial;
            }
    if (found == mesh.triangles.size())
        return false;
    weights.assign(std::max<std::size_t>(1, mesh.material_layers.size()), 0.f);
    for (unsigned c = 0; c < 3; ++c)
        for (const auto &share : mesh.vertices[mesh.triangles[found].indices[c]].material_weights.shares())
            if (share.weight != 0 && share.layer < weights.size())
                weights[share.layer] += float(share.weight * at[c]);
    normalize(weights);
    return true;
}
}
