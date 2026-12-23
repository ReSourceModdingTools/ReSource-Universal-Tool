#include "modules/ReBuild/map_cell_box_classifier.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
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
void put(std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
}
void test_map_cell_box_classifier()
{
    std::vector<std::uint8_t> prefix(32);
    put(prefix, 0, std::bit_cast<std::uint32_t>(1.f));
    put(prefix, 12, std::bit_cast<std::uint32_t>(27.f));
    put(prefix, 20, std::bit_cast<std::uint32_t>(-1.f));
    put(prefix, 28, std::bit_cast<std::uint32_t>(100.f));
    CellBoxClassifierOptions o;
    o.world_bounds = {{-128, -128, -16}, {128, 128, 128}};
    o.box_bounds = {{-24000, 128, -28000}, {-20000, 2000, -25000}};
    o.box_camera = {-22200, 712, -26962};
    o.outside_cell = 0;
    o.inside_cell = 264;
    CellBoxClassifier plan;
    std::string error;
    if (!make_cell_box_classifier(prefix, o, plan, error))
        throw std::runtime_error(error);
    need(plan.first_appended_plane == 2 && plan.nodes.size() == 104 && plan.planes.size() == 128 &&
             std::equal(prefix.begin(), prefix.end(), plan.planes.begin()),
         "Cell-box append changed prior planes or record sizes");
    auto query = [&](Vec3 p, std::uint32_t expected) {
        std::uint32_t value = 987;
        if (!query_cell_box_classifier(plan.planes, plan.nodes, p, value, error))
            throw std::runtime_error(error);
        need(value == expected, "Cell-box native paired-child classification differs from the explicit AABB");
    };
    query(o.box_camera, 264);
    query({0, 0, 0}, 0);
    query({-22000, 1000, -26000}, 264);
    const auto lo = o.box_bounds.minimum, hi = o.box_bounds.maximum;
    query(lo, 264);
    query(hi, 264);
    query({lo.x, 1000, -26000}, 264);
    query({hi.x, 1000, -26000}, 264);
    query({-22000, lo.y, -26000}, 264);
    query({-22000, hi.y, -26000}, 264);
    query({-22000, 1000, lo.z}, 264);
    query({-22000, 1000, hi.z}, 264);
    query({std::nextafter(float(lo.x), -INFINITY), 1000, -26000}, 0);
    query({std::nextafter(float(hi.x), INFINITY), 1000, -26000}, 0);
    query({-22000, std::nextafter(float(lo.y), -INFINITY), -26000}, 0);
    query({-22000, std::nextafter(float(hi.y), INFINITY), -26000}, 0);
    query({-22000, 1000, std::nextafter(float(lo.z), -INFINITY)}, 0);
    query({-22000, 1000, std::nextafter(float(hi.z), INFINITY)}, 0);
    for (int x = -25000; x <= -19000; x += 1000)
        for (int y = -1000; y <= 3000; y += 1000)
            for (int z = -29000; z <= -24000; z += 1000)
                query({double(x), double(y), double(z)},
                      x >= lo.x && x <= hi.x && y >= lo.y && y <= hi.y && z >= lo.z && z <= hi.z ? 264 : 0);
    auto bad = plan;
    put(bad.nodes, 0, 0);
    need(!validate_cell_box_classifier(prefix, bad, error),
         "Cell-box accepted a preexisting plane as one of its AABB boundaries");
    bad = plan;
    put(bad.nodes, 4, 0);
    need(!validate_cell_box_classifier(prefix, bad, error), "Cell-box accepted a cycle");
    bad = plan;
    put(bad.nodes, 12 * 8 + 4, 264);
    need(!validate_cell_box_classifier(prefix, bad, error),
         "Cell-box allowed a negative halfspace to enter the inside cell");
    bad = plan;
    bad.planes[0] ^= 1;
    need(!validate_cell_box_classifier(prefix, bad, error), "Cell-box validator ignored changed plane prefix");
    bad = plan;
    put(bad.planes, prefix.size() + 12, std::bit_cast<std::uint32_t>(-float(lo.x)));
    need(!validate_cell_box_classifier(prefix, bad, error), "Cell-box validator accepted an inverted distance sign");
    auto reject = [&](CellBoxClassifierOptions invalid) {
        CellBoxClassifier out;
        out.first_appended_plane = 987;
        need(!make_cell_box_classifier(prefix, invalid, out, error) && !error.empty() &&
                 out.first_appended_plane == 987,
             "Invalid cell-box creation partly replaced output");
    };
    auto invalid = o;
    invalid.box_camera = lo;
    reject(invalid);
    invalid = o;
    invalid.box_camera.x = NAN;
    reject(invalid);
    invalid = o;
    invalid.box_bounds.minimum.x += .1;
    reject(invalid);
    invalid = o;
    invalid.world_bounds = invalid.box_bounds;
    reject(invalid);
    invalid = o;
    invalid.world_bounds.minimum.x = hi.x;
    invalid.world_bounds.maximum.x = hi.x + 128;
    invalid.world_bounds.minimum.y = 0;
    invalid.world_bounds.maximum.y = 1000;
    invalid.world_bounds.minimum.z = -28000;
    invalid.world_bounds.maximum.z = -25000;
    {
        // Touching and enclosing world roots are legal: only points inside the box leave the outside cell.
        CellBoxClassifier adjacent, nested;
        need(make_cell_box_classifier(prefix, invalid, adjacent, error), error.c_str());
        invalid.world_bounds = {{-30000, -30000, -30000}, {30000, 30000, 30000}};
        need(make_cell_box_classifier(prefix, invalid, nested, error), error.c_str());
        std::uint32_t cell = 99;
        need(query_cell_box_classifier(nested.planes, nested.nodes, o.box_camera, cell, error) &&
                 cell == o.inside_cell &&
                 query_cell_box_classifier(nested.planes, nested.nodes, {0, 0, 0}, cell, error) &&
                 cell == o.outside_cell,
             "Nested cell-box classifier misroutes inside/outside points");
    }
    invalid = o;
    invalid.inside_cell = invalid.outside_cell;
    reject(invalid);
    invalid = o;
    invalid.byte_budget = 64;
    reject(invalid);
    std::uint32_t preserved = 777;
    auto corrupt = plan.nodes;
    put(corrupt, 4, 0);
    need(!query_cell_box_classifier(plan.planes, corrupt, o.box_camera, preserved, error) && preserved == 777,
         "Invalid cell-box query modified caller output");
}
}
