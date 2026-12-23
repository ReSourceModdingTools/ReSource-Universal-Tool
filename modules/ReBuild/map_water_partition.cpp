// Original grid/BSP construction from the game's query contract.
#include "modules/ReBuild/map_water_partition.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <map>
#include <stdexcept>

namespace rsr::map
{
namespace
{
using Axes = std::array<double, 3>;
Axes low(CompileBounds b)
{
    return {b.minimum.x, b.minimum.y, b.minimum.z};
}
Axes high(CompileBounds b)
{
    return {b.maximum.x, b.maximum.y, b.maximum.z};
}
CompileBounds bounds(Axes a, Axes b)
{
    return {{a[0], a[1], a[2]}, {b[0], b[1], b[2]}};
}
void check(CompileBounds b)
{
    auto a = low(b), z = high(b);
    for (unsigned i = 0; i < 3; ++i)
        // Stored as float32: exact finite float32 is the format bound (no extra coordinate cap).
        if (!std::isfinite(a[i]) || !std::isfinite(z[i]) || !std::isfinite(float(a[i])) || !std::isfinite(float(z[i])) ||
            a[i] >= z[i] || double(float(a[i])) != a[i] || double(float(z[i])) != z[i])
            throw std::runtime_error("Water partition needs positive finite exact-float32 bounds");
}
void put(std::vector<std::uint8_t> &b, std::uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
}
bool partition_water_cells(CompileBounds world, std::span<const WaterPartitionVolume> volumes, WaterPartition &out,
                           std::string &error, std::size_t max_cells)
{
    error.clear();
    try
    {
        check(world);
        const auto wlow = low(world), whigh = high(world);
        for (std::size_t i = 0; i < volumes.size(); ++i)
        {
            auto &v = volumes[i];
            check(v.bounds);
            if (v.water_index < 0)
                throw std::runtime_error("Water partition index must be nonnegative signed16");
            auto a = low(v.bounds), z = high(v.bounds);
            for (unsigned k = 0; k < 3; ++k)
                if (a[k] < wlow[k] || z[k] > whigh[k])
                    throw std::runtime_error("Water partition volume is outside world bounds");
            for (std::size_t j = 0; j < i; ++j)
            {
                auto b = low(volumes[j].bounds), y = high(volumes[j].bounds);
                bool overlap = true;
                for (unsigned k = 0; k < 3; ++k)
                    overlap &= std::max(a[k], b[k]) < std::min(z[k], y[k]);
                if (overlap)
                    throw std::runtime_error("Water partition refuses overlapping fluid volumes");
            }
        }
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    // Water never bounds a visibility cell. Retail S3 maps with depth-blend water (canyonlands: water
    // meshes in LevelInfo range 2, empty lump 0x24, every cell row water index -1) keep their cells
    // independent of fluid. Cutting cells at fluid faces put portals coplanar with the water surface and
    // the floor under it and left everything above the fluid top outside every cell, so the engine drew
    // nothing there (void smearing, invisible water and sky).
    return partition_axis_cells(world, {}, out, error, max_cells);
}
bool partition_axis_cells(CompileBounds world, std::span<const CompileBounds> boundaries, WaterPartition &out,
                          std::string &error, std::size_t max_cells)
{
    error.clear();
    try
    {
        check(world);
        if (!max_cells || max_cells > visibility_format::u16_none)
            throw std::runtime_error("Partition cell limit is outside the u16 visibility cell range");
        const auto wlow = low(world), whigh = high(world);
        std::array<std::vector<double>, 3> cuts;
        for (unsigned a = 0; a < 3; ++a)
            cuts[a] = {wlow[a], whigh[a]};
        for (auto &box : boundaries)
        {
            check(box);
            auto a = low(box), z = high(box);
            for (unsigned k = 0; k < 3; ++k)
            {
                if (a[k] < wlow[k] || z[k] > whigh[k])
                    throw std::runtime_error("Partition boundary box is outside world bounds");
                cuts[k].push_back(a[k]);
                cuts[k].push_back(z[k]);
            }
        }
        std::size_t count = 1;
        std::array<std::size_t, 3> dimensions{};
        for (unsigned a = 0; a < 3; ++a)
        {
            auto &c = cuts[a];
            std::sort(c.begin(), c.end());
            c.erase(std::unique(c.begin(), c.end()), c.end());
            dimensions[a] = c.size() - 1;
            if (dimensions[a] > max_cells / count)
                throw std::runtime_error("Water partition grid exceeds cell budget; split the authoring region");
            count *= dimensions[a];
        }
        WaterPartition staged;
        staged.cells.reserve(count);
        auto cell_id = [&](std::array<std::size_t, 3> p) {
            return (p[0] * dimensions[1] + p[1]) * dimensions[2] + p[2];
        };
        for (std::size_t x = 0; x < dimensions[0]; ++x)
            for (std::size_t y = 0; y < dimensions[1]; ++y)
                for (std::size_t z = 0; z < dimensions[2]; ++z)
                {
                    std::array<std::size_t, 3> p{x, y, z};
                    Axes a{}, b{};
                    for (unsigned k = 0; k < 3; ++k)
                    {
                        a[k] = cuts[k][p[k]];
                        b[k] = cuts[k][p[k] + 1];
                    }
                    // Retail cell rows carry no leaf-water index (-1); fluid is drawn by its meshes.
                    staged.cells.push_back({bounds(a, b), -1, world_cell_flags});
                }
        // Pair adjacent grid faces once. This explicit plan preserves wet/dry
        // connections rather than making isolated portal-free water cells.
        for (std::size_t x = 0; x < dimensions[0]; ++x)
            for (std::size_t y = 0; y < dimensions[1]; ++y)
                for (std::size_t z = 0; z < dimensions[2]; ++z)
                {
                    std::array<std::size_t, 3> p{x, y, z};
                    auto id = cell_id(p);
                    for (unsigned a = 0; a < 3; ++a)
                        if (p[a] + 1 < dimensions[a])
                        {
                            auto q = p;
                            ++q[a];
                            auto face = staged.cells[id].bounds;
                            auto l = low(face), h = high(face);
                            l[a] = h[a];
                            staged.portals.push_back({static_cast<std::uint32_t>(id),
                                                      static_cast<std::uint32_t>(cell_id(q)), a, bounds(l, h)});
                        }
                }
        struct Node
        {
            std::uint32_t plane{0xffffffffu}, child{};
        };
        std::vector<Node> nodes(1);
        std::map<std::pair<unsigned, std::size_t>, std::uint32_t> plane_ids;
        std::function<void(std::size_t, std::array<std::size_t, 3>, std::array<std::size_t, 3>)> divide;
        divide = [&](std::size_t node, std::array<std::size_t, 3> a, std::array<std::size_t, 3> b) {
            unsigned axis = 0;
            for (unsigned k = 1; k < 3; ++k)
                if (b[k] - a[k] > b[axis] - a[axis])
                    axis = k;
            if (b[axis] - a[axis] == 1)
            {
                nodes[node].child = static_cast<std::uint32_t>(cell_id(a));
                return;
            }
            const auto middle = a[axis] + (b[axis] - a[axis]) / 2;
            auto key = std::pair{axis, middle};
            auto [found, inserted] = plane_ids.emplace(key, static_cast<std::uint32_t>(plane_ids.size()));
            if (inserted)
            {
                for (unsigned k = 0; k < 3; ++k)
                    put(staged.planes, std::bit_cast<std::uint32_t>(k == axis ? 1.f : 0.f));
                put(staged.planes, std::bit_cast<std::uint32_t>(static_cast<float>(cuts[axis][middle])));
            }
            const auto children = nodes.size();
            nodes.resize(children + 2);
            nodes[node] = {found->second, static_cast<std::uint32_t>(children)};
            auto positive = a;
            positive[axis] = middle;
            auto negative = b;
            negative[axis] = middle;
            divide(children, positive, b);
            divide(children + 1, a, negative);
        };
        divide(0, {0, 0, 0}, dimensions);
        staged.cell_bsp_nodes.reserve(nodes.size() * 8);
        for (auto n : nodes)
        {
            put(staged.cell_bsp_nodes, n.plane);
            put(staged.cell_bsp_nodes, n.child);
        }
        // Guard is deliberately independent of the recursive construction.
        if (nodes.size() != count * 2 - 1 || staged.planes.size() > count * 16)
            throw std::runtime_error("Water partition internal bound invariant failed");
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
