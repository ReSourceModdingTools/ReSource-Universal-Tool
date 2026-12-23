// Native-offset traversal reference, analytic coverage and adjacency validation.
#include "modules/ReBuild/map_water_partition.hpp"
#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
std::uint32_t word(const std::vector<std::uint8_t> &b, std::size_t at)
{
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= std::uint32_t(b.at(at + i)) << (8 * i);
    return v;
}
double plane(const std::vector<std::uint8_t> &b, std::size_t at)
{
    return std::bit_cast<float>(word(b, at));
}
std::uint32_t cell(const WaterPartition &p, Vec3 v)
{
    std::size_t n = 0;
    for (std::size_t depth = 0; depth <= 32; ++depth)
    {
        auto index = word(p.cell_bsp_nodes, n * 8), child = word(p.cell_bsp_nodes, n * 8 + 4);
        if (index == 0xffffffffu)
        {
            need(child < p.cells.size(), "Terminal cell outside table");
            return child;
        }
        auto at = std::size_t(index) * 16;
        double signed_distance = v.x * plane(p.planes, at) + v.y * plane(p.planes, at + 4) +
                                 v.z * plane(p.planes, at + 8) - plane(p.planes, at + 12);
        n = child + (signed_distance < 0 ? 1 : 0);
        need(n * 8 < p.cell_bsp_nodes.size(), "Split child outside node table");
    }
    throw std::runtime_error("Cell BSP traversal exceeded bounded depth");
}
}
void test_map_water_partition()
{
    WaterPartition p;
    std::string error;
    CompileBounds world{{-100, -100, -100}, {100, 100, 100}};
    std::array<WaterPartitionVolume, 1> water{{{{{-20, -30, -40}, {40, 50, 60}}, 7}}};
    need(partition_water_cells(world, water, p, error), error);
    // Retail S3 depth-blend water never bounds a cell: one box leaves the dry single-cell world unchanged.
    WaterPartition dry;
    need(partition_water_cells(world, {}, dry, error), error);
    need(p.cells.size() == 1 && p.portals.empty() && p.planes.empty() && p.cell_bsp_nodes == dry.cell_bsp_nodes &&
             word(p.cell_bsp_nodes, 0) == 0xffffffffu,
         "Water must not split visibility cells");
    for (Vec3 probe : {Vec3{0, 0, 0}, Vec3{-21, 0, 0}, Vec3{0, 51, 0}, Vec3{0, 0, 61}, Vec3{0, 0, 99}})
        need(p.cells[cell(p, probe)].water_index == -1, "Cell rows must carry no leaf-water index");
    // General axis grid: one interior box partitions 27 connected cells with a native median BSP.
    WaterPartition grid;
    std::array<CompileBounds, 1> box{water[0].bounds};
    need(partition_axis_cells(world, box, grid, error), error);
    need(grid.cells.size() == 27 && grid.cell_bsp_nodes.size() == 53 * 8 && grid.portals.size() == 54,
         "One box must partition 27 connected grid cells");
    double volume = 0;
    std::set<std::uint32_t> terminals;
    for (std::size_t i = 0; i < grid.cells.size(); ++i)
    {
        auto b = grid.cells[i].bounds;
        Vec3 center = (b.minimum + b.maximum) * .5;
        need(cell(grid, center) == i, "Native BSP disagrees with cell bounds");
        terminals.insert(cell(grid, center));
        volume += (b.maximum.x - b.minimum.x) * (b.maximum.y - b.minimum.y) * (b.maximum.z - b.minimum.z);
    }
    need(terminals.size() == 27 && volume == 8000000, "Partition loses volume or duplicates cells");
    std::set<std::uint32_t> reachable{0};
    for (unsigned iteration = 0; iteration < 27; ++iteration)
        for (auto portal : grid.portals)
        {
            need(portal.first_cell < 27 && portal.second_cell < 27 && portal.axis < 3, "Portal outside cell bounds");
            if (reachable.contains(portal.first_cell))
                reachable.insert(portal.second_cell);
            if (reachable.contains(portal.second_cell))
                reachable.insert(portal.first_cell);
        }
    need(reachable.size() == 27, "Grid partition has disconnected or missing adjacency");
    const auto gridnodes = grid.cell_bsp_nodes;
    need(!partition_axis_cells(world, box, grid, error, 26) && grid.cell_bsp_nodes == gridnodes &&
             grid.cells.size() == 27,
         "Budget failure modified partition");
    const auto oldnodes = p.cell_bsp_nodes, oldplanes = p.planes;
    auto overlap = std::array<WaterPartitionVolume, 2>{water[0], water[0]};
    need(!partition_water_cells(world, overlap, p, error) && p.cell_bsp_nodes == oldnodes,
         "Overlapping water boxes accepted");
    auto outside = water;
    outside[0].bounds.maximum.x = 101;
    need(!partition_water_cells(world, outside, p, error) && p.cell_bsp_nodes == oldnodes,
         "Outside water box accepted");
    auto fractional = water;
    fractional[0].bounds.minimum.x = .1;
    need(!partition_water_cells(world, fractional, p, error) && p.cell_bsp_nodes == oldnodes,
         "Non-float32 cut accepted");
    auto touching = std::array<WaterPartitionVolume, 2>{water[0], {{{40, -30, -40}, {80, 50, 60}}, 8}};
    need(partition_water_cells(world, touching, p, error), error);
    need(p.cells.size() == 1 && p.cells[cell(p, {60, 0, 0})].water_index == -1,
         "Touching fluid volumes must not split cells");
    need(partition_water_cells(world, {}, p, error), error);
    need(p.cells.size() == 1 && p.planes.empty() && word(p.cell_bsp_nodes, 0) == 0xffffffffu &&
             p.cells[0].water_index == -1,
         "Dry world terminal incorrect");
}
}
