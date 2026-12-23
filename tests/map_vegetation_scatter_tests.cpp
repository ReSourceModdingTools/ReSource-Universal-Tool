#include "modules/ReBuild/map_sign_placement.hpp"
#include "formats/map_vegetation_scatter.hpp"
#include <cmath>
#include <iostream>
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
bool same(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same(const VegetationPlacement &a, const VegetationPlacement &b)
{
    return a.model == b.model && same(a.position, b.position) && same(a.angles, b.angles) && same(a.normal, b.normal) &&
           a.uniform_scale == b.uniform_scale;
}
}
namespace
{
void expect(bool ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(what);
}
void test_prop_seating()
{
    // A slope of 1 in 4 along x, 2000 wide.
    const std::vector<ScatterSurfaceTriangle> slope = {{{-1000, -1000, -250}, {1000, -1000, 250}, {1000, 1000, 250}},
                                                       {{-1000, -1000, -250}, {1000, 1000, 250}, {-1000, 1000, -250}}};
    const auto ground = prop_ground_of(slope);
    const auto block = [](double half, double low, double high) {
        std::vector<Vec3> out;
        for (const double x : {-half, half})
            for (const double y : {-half, half})
                for (const double z : {low, high})
                    out.push_back({x, y, z});
        return prop_footprint(out);
    };
    const auto seated = [&](const PropFootprint &foot, Vec3 &at, Vec3 &angles) {
        expect(seat_prop(foot, ground, 1, false, 90, at, angles) == PropSeat::Seated, "a prop on a slope found no seat");
        const auto gap = prop_gap(foot, ground, 1, at, angles, 90);
        expect(gap && *gap < 1e-6, "a seated prop floats");
    };
    Vec3 at{0, 0, 0}, angles{0, 30, 0};
    seated(block(100, 0, 20), at, angles); // wide and low: lies on the slope
    expect(std::abs(angles.x) > 1 || std::abs(angles.z) > 1, "a flat prop did not follow the slope");
    at = {}, angles = {0, 30, 0};
    seated(block(20, 0, 200), at, angles); // tall: stays upright and sinks in
    expect(angles.x == 0 && angles.z == 0 && at.z < 0, "a tall prop did not stay upright");
    at = {}, angles = {};
    seated(block(20, 50, 250), at, angles); // drawn above its origin
    expect(at.z < -50, "a prop drawn above its origin was left in the air");
    at = {990, 0, 247.5}, angles = {};
    expect(seat_prop(block(100, 0, 20), ground, 1, false, 90, at, angles) == PropSeat::NoGround,
           "a prop over the edge of the ground was accepted");
}
void test_sign_placement()
{
    const SignPanel panel{120, 0, 180, 512};
    SignScene scene;
    const SignBox wall{{0, 0, 0}, {256, 16, 192}};
    scene.solid = {wall};
    const auto clear = [&](Vec3 at, const char *what) {
        expect(sign_overlaps(scene, panel, at).empty() && !sign_buried(scene, panel, at), what);
    };
    auto at = place_sign_at(scene, panel, wall);
    clear(at, "a sign cuts into its own wall");
    expect(at.x == 128 && at.y == -60, "a free front was not used");
    scene.solid.push_back({{-512, -200, 0}, {768, -8, 192}}); // a neighbour in front
    clear(place_sign_at(scene, panel, wall), "a sign cuts into a neighbour");
    scene.solid.push_back({{-5000, -5000, 0}, {5000, 5000, 300}}); // no free ground at all
    at = place_sign_at(scene, panel, wall);
    clear(at, "a sign without free ground cuts into something");
    expect(at.z >= 300, "a sign without free ground does not stand on top");
    scene.solid = {wall};
    scene.land = {{{-1000, -1000, 40}, {1000, -1000, 40}, {1000, 1000, 40}}, {{-1000, -1000, 40}, {1000, 1000, 40}, {-1000, 1000, 40}}};
    at = place_sign_at(scene, panel, wall);
    clear(at, "a sign is buried");
    expect(at.z == 40, "a sign does not stand on the ground");
}
} // namespace
void test_map_vegetation_scatter()
{
    test_prop_seating();
    test_sign_placement();
    std::vector<ScatterSurfaceTriangle> floor = {{{-10000, -10000, 0}, {10000, -10000, 0}, {10000, 10000, 0}},
                                                 {{-10000, -10000, 0}, {10000, 10000, 0}, {-10000, 10000, 0}}};
    VegetationScatterOptions options;
    options.radius = 64;
    options.count = 128;
    options.min_spacing = 4;
    options.seed = 12345;
    options.model_paths = {"MDL\\props\\tree_a.RMDL", "mdl/props/tree_b.rmdl"};
    std::vector<Vec3> existing = {{0, 0, 0}};
    VegetationScatterResult first, second;
    std::string error;
    need(generate_vegetation_scatter(floor, options, existing, first, error),
         "Vegetation generation failed on a large floor");
    need(first.placements.size() == 128 && first.eligible_triangles == 2 && first.attempts < options.count * 64,
         "Brush clipping failed to populate a small radius on a large triangle");
    bool model_a = false, model_b = false;
    for (std::size_t i = 0; i < first.placements.size(); ++i)
    {
        const auto &p = first.placements[i];
        need(dot(p.position - options.center, p.position - options.center) <= options.radius * options.radius + 1e-8,
             "Vegetation escaped its spherical brush");
        need(p.normal.z == 1 && p.normal.x == 0 && p.normal.y == 0 && p.position.z == 0,
             "Vegetation left its surface or changed its normal");
        need(p.uniform_scale >= .9 && p.uniform_scale <= 1.1 && p.angles.y >= 0 && p.angles.y < 360 &&
                 p.angles.x == 0 && p.angles.z == 0,
             "Vegetation random scale/yaw/tilt limits failed");
        model_a |= p.model == "mdl/props/tree_a.rmdl";
        model_b |= p.model == "mdl/props/tree_b.rmdl";
        for (auto old : existing)
            need(length(p.position - old) >= options.min_spacing - 1e-8, "Vegetation overlapped an existing instance");
        for (std::size_t j = 0; j < i; ++j)
            need(length(p.position - first.placements[j].position) >= options.min_spacing - 1e-8,
                 "Vegetation minimum spacing failed");
    }
    need(model_a && model_b, "Vegetation model variation failed");
    auto raised = options;
    raised.surface_offset = .25;
    need(generate_vegetation_scatter(floor, raised, {}, second, error) && second.placements.size() == 128,
         "Vegetation surface offset prevented valid placement");
    for (const auto &p : second.placements)
        need(p.position.z == .25, "Vegetation surface offset did not follow the surface normal");
    std::vector<Vec3> raised_existing;
    for (const auto &p : second.placements)
        raised_existing.push_back(p.position);
    need(generate_vegetation_scatter(floor, raised, raised_existing, second, error),
         "Repeated raised vegetation stroke failed");
    for (const auto &p : second.placements)
        for (auto old : raised_existing)
            need(length(p.position - old) >= raised.min_spacing - 1e-8,
                 "Surface adjustment bypassed previous-stroke spacing");
    raised.surface_offset = -2;
    need(generate_vegetation_scatter(floor, raised, {}, second, error) && !second.placements.empty() &&
             second.placements[0].position.z == -2,
         "Vegetation root burial failed");
    need(generate_vegetation_scatter(floor, options, existing, second, error) &&
             second.placements.size() == first.placements.size() && second.attempts == first.attempts,
         "Repeated deterministic scatter changed its count or attempts");
    for (std::size_t i = 0; i < first.placements.size(); ++i)
        need(same(first.placements[i], second.placements[i]), "Repeated deterministic scatter changed a placement");
    ++options.seed;
    need(generate_vegetation_scatter(floor, options, existing, second, error) &&
             !same(first.placements[0], second.placements[0]),
         "Different vegetation seed did not change the distribution");
    options.seed = 12345;
    for (const auto &p : first.placements)
        existing.push_back(p.position);
    need(generate_vegetation_scatter(floor, options, existing, second, error) && !second.placements.empty(),
         "Repeated brush stroke produced no vegetation");
    for (const auto &p : second.placements)
        for (auto old : existing)
            need(length(p.position - old) >= options.min_spacing - 1e-8,
                 "Repeated vegetation strokes violated spacing");
    auto density = options;
    density.radius = 10;
    density.count = 100;
    density.density_per_10000_units2 = 1;
    need(generate_vegetation_scatter(floor, density, {}, second, error) && second.requested == 1 &&
             second.placements.size() == 1,
         "Vegetation density did not derive its capped brush target");
    std::vector<ScatterSurfaceTriangle> wall = {{{0, -10, 0}, {0, 10, 0}, {0, 0, 20}}};
    need(generate_vegetation_scatter(wall, options, {}, second, error) && second.placements.empty() &&
             !second.warnings.empty(),
         "Vegetation slope guard accepted a vertical wall");
    std::vector<ScatterSurfaceTriangle> ramp = {{{-10, -10, -10}, {10, -10, 10}, {-10, 10, -10}}};
    auto slope = options;
    slope.max_slope_degrees = 30;
    need(generate_vegetation_scatter(ramp, slope, {}, second, error) && second.placements.empty(),
         "Vegetation slope threshold admitted a steep ramp");
    slope.max_slope_degrees = 60;
    slope.count = 1;
    slope.min_spacing = .01;
    need(generate_vegetation_scatter(ramp, slope, {}, second, error) && second.placements.size() == 1 &&
             second.placements[0].normal.z > .70 && second.placements[0].normal.z < .71,
         "Vegetation valid ramp normal failed");
    std::vector<ScatterSurfaceTriangle> unequal = {{{-20, -2, 0}, {-18, -2, 0}, {-20, 0, 0}},
                                                   {{20, -4, 0}, {24, -4, 0}, {20, 0, 0}}};
    auto weighted = options;
    weighted.radius = 100;
    weighted.count = 2000;
    weighted.min_spacing = .001;
    need(generate_vegetation_scatter(unequal, weighted, {}, second, error) && second.placements.size() == 2000,
         "Vegetation area-weighted test failed to fill");
    std::size_t small = 0;
    for (const auto &p : second.placements)
        small += p.position.x < 0;
    need(small > 300 && small < 500, "Vegetation sampling ignored triangle surface area");
    auto bounded = options;
    bounded.count = 100;
    bounded.min_spacing = 1000;
    bounded.max_attempts = 8;
    need(generate_vegetation_scatter(floor, bounded, {}, second, error) && second.attempts == 8 &&
             second.placements.size() < 100 && !second.warnings.empty(),
         "Vegetation attempt limit failed");
    std::vector<Vec3> full(256000, Vec3{999999, 0, 0});
    full.push_back({0, 0, 0});
    need(generate_vegetation_scatter(floor, options, full, second, error) && second.placements.size() == options.count,
         "Vegetation imposed a global instance cap on a large existing set");
    for (const auto &p : second.placements)
        need(length(p.position) >= options.min_spacing - 1e-8, "Large existing set bypassed vegetation spacing");
    std::vector<Vec3> dense(100000, Vec3{0, 0, 0});
    auto local = options;
    local.center = {1.2, 0, 0};
    local.radius = .3;
    local.min_spacing = 1;
    local.count = 32;
    need(generate_vegetation_scatter(floor, local, dense, second, error) && second.placements.size() == 1 &&
             !second.warnings.empty(),
         "Vegetation concentrated existing input failed");
    for (const auto &p : second.placements)
        need(length(p.position) >= local.min_spacing - 1e-8, "Concentrated existing input bypassed vegetation spacing");
    auto kept = first;
    auto reject = [&](std::span<const ScatterSurfaceTriangle> input, VegetationScatterOptions bad,
                      std::span<const Vec3> old) {
        need(!generate_vegetation_scatter(input, bad, old, first, error) && !error.empty(),
             "Invalid vegetation input was admitted");
        need(first.placements.size() == kept.placements.size() && first.requested == kept.requested &&
                 same(first.placements[0], kept.placements[0]),
             "Rejected vegetation input changed prior results");
    };
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto bad = options;
    bad.count = 0;
    reject(floor, bad, {});
    bad = options;
    bad.radius = -1;
    reject(floor, bad, {});
    bad = options;
    bad.center.x = nan;
    reject(floor, bad, {});
    bad = options;
    bad.min_spacing = 0;
    reject(floor, bad, {});
    bad = options;
    bad.max_slope_degrees = 90.01;
    reject(floor, bad, {});
    bad = options;
    bad.min_scale = 2;
    bad.max_scale = 1;
    reject(floor, bad, {});
    bad = options;
    bad.model_paths.clear();
    reject(floor, bad, {});
    bad = options;
    bad.surface_offset = nan;
    reject(floor, bad, {});
    bad.surface_offset = std::numeric_limits<double>::max();
    reject(floor, bad, {});
    for (auto path : {"mdl/tree.mdl", "C:/tree.rmdl", "../tree.rmdl", "/tree.rmdl", "mdl//tree.rmdl"})
    {
        bad = options;
        bad.model_paths = {path};
        reject(floor, bad, {});
    }
    reject({}, options, {});
    std::vector<ScatterSurfaceTriangle> invalid = {{{0, 0, 0}, {nan, 0, 0}, {0, 1, 0}}};
    reject(invalid, options, {});
    invalid = {{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}};
    reject(invalid, options, {});
    std::vector<Vec3> invalid_old = {{nan, 0, 0}};
    reject(floor, options, invalid_old);
}
}
#ifdef RSR_MAP_VEGETATION_TEST_MAIN
int main()
{
    try
    {
        rsr::map::test_map_vegetation_scatter();
        std::cout << "map_vegetation_scatter_tests: passed\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
