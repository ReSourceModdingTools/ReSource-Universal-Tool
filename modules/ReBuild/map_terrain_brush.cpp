// Original bounded terrain brushes. No external terrain implementation copied.
#include "formats/map_terrain.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <stdexcept>
namespace rsr::map
{
namespace
{
double terrain_noise_hash(std::int64_t x, std::int64_t y, std::uint64_t seed)
{
    auto mix = [](std::uint64_t n) {
        n ^= n >> 30;
        n *= 0xbf58476d1ce4e5b9ull;
        n ^= n >> 27;
        n *= 0x94d049bb133111ebull;
        return n ^ (n >> 31);
    };
    const auto bits = mix(mix(std::uint64_t(x) ^ seed) ^ mix(std::uint64_t(y) + 0x9e3779b97f4a7c15ull));
    return double(bits >> 11) * (1. / 9007199254740991.) * 2 - 1;
}
double terrain_noise(double x, double y, const TerrainBrushOptions &o)
{
    double total = 0, amplitude = 1, weight = 0;
    double scale = o.noise_scale;
    for (unsigned octave = 0; octave < o.noise_octaves; ++octave)
    {
        const double u = x / scale, v = y / scale;
        const auto ix = static_cast<std::int64_t>(std::floor(u)), iy = static_cast<std::int64_t>(std::floor(v));
        const double tx = u - double(ix), ty = v - double(iy), sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
        const auto seed = o.noise_seed + octave * 0x9e3779b97f4a7c15ull;
        const double a = terrain_noise_hash(ix, iy, seed), b = terrain_noise_hash(ix + 1, iy, seed),
                     c = terrain_noise_hash(ix, iy + 1, seed), d = terrain_noise_hash(ix + 1, iy + 1, seed);
        total += ((a + (b - a) * sx) * (1 - sy) + (c + (d - c) * sx) * sy) * amplitude;
        weight += amplitude;
        amplitude *= .5;
        scale *= .5;
    }
    return total / weight;
}
double terrain_falloff(double t, TerrainFalloff falloff)
{
    switch (falloff)
    {
    case TerrainFalloff::Linear:
        return t;
    case TerrainFalloff::Sharp:
        return t * t;
    case TerrainFalloff::Soft:
        return std::sqrt(t);
    case TerrainFalloff::Constant:
        return 1;
    default:
        return t * t * (3 - 2 * t);
    }
}
}
void terrain_brush_axes(TerrainPoint direction, TerrainPoint &tangent, TerrainPoint &bitangent)
{
    // Stable tangent coordinates retain the exact historical XY noise at +worldZ.
    const auto tangent_size = std::hypot(direction.x, direction.z);
    tangent = tangent_size > 1e-10 ? TerrainPoint{direction.z / tangent_size, 0, -direction.x / tangent_size}
                                   : TerrainPoint{1, 0, 0};
    bitangent = {direction.y * tangent.z - direction.z * tangent.y, direction.z * tangent.x - direction.x * tangent.z,
                 direction.x * tangent.y - direction.y * tangent.x};
}
double terrain_brush_reach(double a, double b, double c, TerrainBrushShape shape)
{
    return shape == TerrainBrushShape::Square ? std::max({std::abs(a), std::abs(b), std::abs(c)})
                                              : std::sqrt(a * a + b * b + c * c);
}
double terrain_brush_bound(TerrainBrushShape shape)
{
    return shape == TerrainBrushShape::Square ? std::sqrt(3.) : 1.;
}
double terrain_brush_extent()
{
    return ai_navigation_profile().extent;
}
unsigned terrain_noise_max_octaves(double noise_scale)
{
    // Octave n samples at noise_scale / 2^(n-1); keep extent / that scale below 2^62 so the
    // floor() lattice coordinate (and its +1 neighbour) fits int64.
    const double extent = terrain_brush_extent();
    if (!(noise_scale > 0) || !(extent > 0) || !std::isfinite(noise_scale))
        return 1;
    const double headroom = std::floor(std::log2(noise_scale / extent) + 62);
    return headroom < 0 ? 1u : unsigned(std::min(headroom, 1022.)) + 1u;
}
bool TerrainSurface::brush(const TerrainBrushOptions &o, TerrainEdit &edit, std::string &error)
{
    edit = {};
    error.clear();
    auto finite = [](double n) {
        return std::isfinite(n);
    };
    if (mesh_.kind != TerrainMeshKind::Surface || !finite(o.center.x) || !finite(o.center.y) || !finite(o.center.z) ||
        !finite(o.radius) || o.radius < .001 || o.radius > terrain_brush_extent() || !finite(o.strength) ||
        o.strength < 0 || o.strength > terrain_brush_extent() || !finite(o.seconds) || o.seconds <= 0 || o.seconds > .1 || !finite(o.hardness) ||
        o.hardness < 0 || o.hardness > .95 || !finite(o.target_height) || std::abs(o.target_height) > terrain_brush_extent() ||
        !finite(o.talus_degrees) || o.talus_degrees < 0 || o.talus_degrees > 89 ||
        o.mode < TerrainBrushMode::RaiseLower || o.mode > TerrainBrushMode::Build ||
        o.falloff < TerrainFalloff::Smooth || o.falloff > TerrainFalloff::Constant || !finite(o.noise_scale) ||
        o.noise_scale < .001 || o.noise_scale > terrain_brush_extent() || !o.noise_octaves ||
        o.noise_octaves > terrain_noise_max_octaves(o.noise_scale) || !finite(o.terrace_step) || o.terrace_step < .001 ||
        o.terrace_step > terrain_brush_extent() || !finite(o.terrace_offset) ||
        std::abs(o.terrace_offset) > terrain_brush_extent())
    {
        error = "Invalid terrain brush settings or nonterrain target";
        return false;
    }
    auto cancelled = [&]() {
        return o.cancel && o.cancel->load(std::memory_order_relaxed);
    };
    const auto input = o.displacement_direction;
    const auto norm = std::hypot(input.x, input.y, input.z);
    if (!finite(norm) || norm < 1e-12)
    {
        error = "Terrain displacement direction must be finite and nonzero";
        return false;
    }
    const TerrainPoint direction{input.x / norm, input.y / norm, input.z / norm};
    auto dot = [](TerrainPoint a, TerrainPoint b) {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    };
    auto height = [&](TerrainPoint p) {
        return dot(p, direction);
    };
    TerrainPoint tangent, bitangent;
    terrain_brush_axes(direction, tangent, bitangent);
    if (o.shape != TerrainBrushShape::Circle && o.shape != TerrainBrushShape::Square)
    {
        error = "Unknown terrain brush shape";
        return false;
    }
    // Spatial queries are conservative: the footprint's bounding sphere/circle.
    const double reach = o.radius * terrain_brush_bound(o.shape);
    if (cancelled())
    {
        error = "Terrain brush cancelled";
        return false;
    }
    if (o.strength == 0)
        return true;
    // Build works in 3D along each point's own normal: a projected footprint would catch both faces of an
    // overhang or a thickened slab, so it always measures the true distance.
    const bool build = o.mode == TerrainBrushMode::Build;
    const bool plane_footprint = o.projected_direction_plane && !build, xy_footprint = o.projected_xy && !build;
    std::vector<std::uint32_t> candidates;
    if (plane_footprint)
    {
        std::vector<std::uint32_t> pending;
        if (!nodes_.empty())
            pending.push_back(0);
        while (!pending.empty())
        {
            const auto index = pending.back();
            pending.pop_back();
            ++edit.work.visited_nodes;
            if ((edit.work.visited_nodes & 255) == 0 && cancelled())
            {
                error = "Terrain brush cancelled";
                return false;
            }
            const auto &node = nodes_[index];
            const auto &lo = node.bounds.minimum;
            const auto &hi = node.bounds.maximum;
            const TerrainPoint center{(lo.x + hi.x) * .5 - o.center.x, (lo.y + hi.y) * .5 - o.center.y,
                                      (lo.z + hi.z) * .5 - o.center.z},
                half{(hi.x - lo.x) * .5, (hi.y - lo.y) * .5, (hi.z - lo.z) * .5};
            double distance = 0;
            for (auto axis : {tangent, bitangent})
            {
                const auto radius = std::abs(axis.x) * half.x + std::abs(axis.y) * half.y + std::abs(axis.z) * half.z;
                const auto near = std::max(0., std::abs(dot(center, axis)) - radius);
                distance += near * near;
            }
            if (distance > reach * reach)
                continue;
            if (node.leaf)
            {
                candidates.push_back(node.chunk);
                ++edit.work.candidate_chunks;
            }
            else
            {
                pending.push_back(node.right);
                pending.push_back(node.left);
            }
        }
    }
    else
        candidates = xy_footprint ? query_circle_xy(o.center, reach, edit.work)
                                  : query_sphere(o.center, reach, edit.work);
    if (++stamp_ == 0)
    {
        std::fill(marks_.begin(), marks_.end(), 0);
        stamp_ = 1;
    }
    std::vector<std::uint32_t> indices;
    std::vector<double> weights, heights;
    for (auto chunk : candidates)
        for (auto triangle : chunks_[chunk].triangles)
            for (auto index : mesh_.triangles[triangle].indices)
            {
                if (marks_[index] == stamp_)
                    continue;
                marks_[index] = stamp_;
                ++edit.work.tested_vertices;
                if ((edit.work.tested_vertices & 255) == 0 && cancelled())
                {
                    error = "Terrain brush cancelled";
                    return false;
                }
                // Coincident points (one weld ring) are admitted or rejected together.
                bool pinned = false;
                for (auto member = weld_next_[index]; member != index; member = weld_next_[member])
                    marks_[member] = stamp_;
                if (o.preserve_boundary)
                {
                    auto member = index;
                    do
                        pinned = pinned || boundary_vertices_[member];
                    while ((member = weld_next_[member]) != index);
                }
                if (pinned)
                    continue;
                auto p = mesh_.vertices[index].position;
                double dx = p.x - o.center.x, dy = p.y - o.center.y, dz = p.z - o.center.z;
                const TerrainPoint delta{dx, dy, dz};
                const auto plane_x = dot(delta, tangent), plane_y = dot(delta, bitangent);
                // Footprint in brush axes: plane/XY projections drop the height component.
                double d = (plane_footprint ? terrain_brush_reach(plane_x, plane_y, 0, o.shape)
                            : xy_footprint  ? terrain_brush_reach(dx, dy, 0, o.shape)
                                            : terrain_brush_reach(plane_x, plane_y, dot(delta, direction), o.shape)) /
                           o.radius;
                if (d >= 1)
                    continue;
                double t = std::clamp((1 - d) / (1 - o.hardness), 0., 1.);
                const auto weight = terrain_falloff(t, o.falloff);
                auto member = index;
                do
                {
                    indices.push_back(member);
                    weights.push_back(weight);
                    heights.push_back(height(p));
                } while ((member = weld_next_[member]) != index);
            }
    if (indices.empty())
        return true;
    if (build)
    {
        // One outward normal per weld ring: area-weighted over every triangle touching the point.
        std::vector<TerrainVertexChange> changes;
        changes.reserve(indices.size());
        const double sign = o.inverse ? -1 : 1;
        for (std::size_t n = 0; n < indices.size();)
        {
            if ((n & 255) == 0 && cancelled())
            {
                error = "Terrain brush cancelled";
                return false;
            }
            const auto first = indices[n];
            TerrainPoint sum{};
            auto member = first;
            do
                for (auto triangle : adjacency_[member])
                {
                    const auto &tri = mesh_.triangles[triangle];
                    const auto a = mesh_.vertices[tri.indices[0]].position, b = mesh_.vertices[tri.indices[1]].position,
                               c = mesh_.vertices[tri.indices[2]].position;
                    const TerrainPoint u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
                    sum.x += u.y * v.z - u.z * v.y;
                    sum.y += u.z * v.x - u.x * v.z;
                    sum.z += u.x * v.y - u.y * v.x;
                }
            while ((member = weld_next_[member]) != first);
            auto size = std::sqrt(dot(sum, sum));
            if (!(size > 1e-10) || !finite(size))
            {
                sum = mesh_.vertices[first].normal;
                size = std::sqrt(dot(sum, sum));
            }
            const auto distance = o.strength * o.seconds * weights[n] * sign / size;
            // The ring was pushed contiguously during the gather.
            do
            {
                const auto before = mesh_.vertices[indices[n]].position;
                changes.push_back({indices[n],
                                   before,
                                   {before.x + sum.x * distance, before.y + sum.y * distance,
                                    before.z + sum.z * distance}});
                ++n;
            } while (n < indices.size() && weld_next_[indices[n - 1]] != first);
        }
        if (cancelled())
        {
            error = "Terrain brush cancelled";
            return false;
        }
        return commit(changes, edit, error);
    }
    if (o.mode == TerrainBrushMode::RaiseLower)
    {
        for (std::size_t n = 0; n < indices.size(); ++n)
            heights[n] += o.strength * o.seconds * weights[n] * (o.inverse ? -1 : 1);
    }
    else if (o.mode == TerrainBrushMode::Noise)
    {
        for (std::size_t n = 0; n < indices.size(); ++n)
        {
            if ((n & 255) == 0 && cancelled())
            {
                error = "Terrain brush cancelled";
                return false;
            }
            const auto p = mesh_.vertices[indices[n]].position;
            heights[n] += terrain_noise(dot(p, tangent), dot(p, bitangent), o) * o.strength * o.seconds * weights[n] *
                          (o.inverse ? -1 : 1);
        }
    }
    else if (o.mode == TerrainBrushMode::Terrace)
    {
        const double alpha = 1 - std::exp(-o.strength * o.seconds / 32.);
        for (std::size_t n = 0; n < heights.size(); ++n)
        {
            const double target =
                o.terrace_offset + std::round((heights[n] - o.terrace_offset) / o.terrace_step) * o.terrace_step;
            heights[n] += (target - heights[n]) * alpha * weights[n];
        }
    }
    else if (o.mode == TerrainBrushMode::Flatten)
    {
        const double alpha = 1 - std::exp(-o.strength * o.seconds / 32.);
        for (std::size_t n = 0; n < heights.size(); ++n)
            heights[n] += (o.target_height - heights[n]) * alpha * weights[n];
    }
    else
    {
        std::unordered_map<std::uint32_t, std::size_t> local;
        local.reserve(indices.size());
        for (std::size_t n = 0; n < indices.size(); ++n)
            local.emplace(indices[n], n);
        std::vector<std::vector<std::uint32_t>> neighbours(indices.size());
        std::size_t references = 0;
        for (std::size_t n = 0; n < indices.size(); ++n)
        {
            auto index = indices[n];
            auto &row = neighbours[n];
            for (auto triangle : adjacency_[index])
                for (auto other : mesh_.triangles[triangle].indices)
                    if (other != index)
                    {
                        if ((references & 4095) == 0 && cancelled())
                        {
                            error = "Terrain brush cancelled";
                            return false;
                        }
                        if (++references > 8000000)
                        {
                            error = "Terrain brush adjacency budget exceeded";
                            return false;
                        }
                        ++edit.work.adjacency_references;
                        row.push_back(other);
                    }
            std::sort(row.begin(), row.end());
            row.erase(std::unique(row.begin(), row.end()), row.end());
        }
        const double alpha = 1 - std::exp(-o.strength * o.seconds / 32.);
        if (o.mode == TerrainBrushMode::Smooth)
        {
            auto next = heights;
            for (std::size_t n = 0; n < indices.size(); ++n)
            {
                if (neighbours[n].empty())
                    continue;
                double total = 0;
                for (auto other : neighbours[n])
                {
                    auto found = local.find(other);
                    total += found == local.end() ? height(mesh_.vertices[other].position) : heights[found->second];
                }
                next[n] += (total / neighbours[n].size() - heights[n]) * alpha * weights[n];
            }
            heights = std::move(next);
        }
        else
        {
            // Stable symmetric thermal transport. Each undirected edge is visited once;
            // pairwise equal/opposite transfers retain material inside the footprint.
            const double slope = std::tan(o.talus_degrees * 3.14159265358979323846 / 180.);
            std::vector<double> delta(heights.size());
            for (unsigned iteration = 0; iteration < 4; ++iteration)
            {
                if (cancelled())
                {
                    error = "Terrain brush cancelled";
                    return false;
                }
                std::fill(delta.begin(), delta.end(), 0.);
                for (std::size_t n = 0; n < indices.size(); ++n)
                    for (auto other : neighbours[n])
                    {
                        auto found = local.find(other);
                        if (found == local.end() || found->second <= n)
                            continue;
                        auto m = found->second;
                        auto a = mesh_.vertices[indices[n]].position, b = mesh_.vertices[other].position;
                        const TerrainPoint edge{a.x - b.x, a.y - b.y, a.z - b.z};
                        const auto ex = dot(edge, tangent), ey = dot(edge, bitangent);
                        double limit = slope * std::sqrt(ex * ex + ey * ey), difference = heights[n] - heights[m];
                        double excess = std::abs(difference) - limit;
                        if (excess <= 0)
                            continue;
                        double denominator = 2. * std::max(neighbours[n].size(), neighbours[m].size());
                        double transfer = std::copysign(
                            excess * alpha * .25 * std::min(weights[n], weights[m]) / denominator, difference);
                        delta[n] -= transfer;
                        delta[m] += transfer;
                    }
                for (std::size_t n = 0; n < heights.size(); ++n)
                    heights[n] += delta[n];
            }
        }
    }
    // Neighbour-based modes (smooth, erode) see different neighbours per ring member: give the whole ring the
    // mean change so coincident points stay together. Summed change is unchanged (erosion still conserves).
    for (std::size_t n = 0; n < indices.size();)
    {
        const auto first = indices[n];
        std::size_t end = n + 1;
        while (end < indices.size() && weld_next_[indices[end - 1]] != first)
            ++end;
        if (end - n > 1)
        {
            double total = 0;
            for (auto m = n; m < end; ++m)
                total += heights[m] - height(mesh_.vertices[indices[m]].position);
            const auto mean = total / double(end - n);
            for (auto m = n; m < end; ++m)
                heights[m] = height(mesh_.vertices[indices[m]].position) + mean;
        }
        n = end;
    }
    std::vector<TerrainVertexChange> changes;
    changes.reserve(indices.size());
    for (std::size_t n = 0; n < indices.size(); ++n)
    {
        auto before = mesh_.vertices[indices[n]].position;
        const auto delta = heights[n] - height(before);
        if (delta != 0)
            changes.push_back(
                {indices[n],
                 before,
                 {before.x + direction.x * delta, before.y + direction.y * delta, before.z + direction.z * delta}});
    }
    if (cancelled())
    {
        error = "Terrain brush cancelled";
        return false;
    }
    return commit(changes, edit, error);
}
}
