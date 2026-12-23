// Original ReSource bounded surface scatter. Does not load or emit model data.
#include "formats/map_vegetation_scatter.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>
#include <unordered_map>

namespace rsr::map
{
namespace
{
constexpr double pi = 3.14159265358979323846;
bool finite(double v)
{
    return std::isfinite(v);
}
bool bounded(Vec3 p)
{
    return finite(p.x) && finite(p.y) && finite(p.z);
}
double coordinate(Vec3 p, int axis)
{
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
std::string model_path(std::string path)
{
    if (path.empty() || path.size() > 1023)
        throw std::runtime_error("Choose 1..1023-byte relative RMDL asset names");
    for (char &c : path)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
        if (static_cast<unsigned char>(c) < 32 || c == '"' || c == ':' || c == '|' || c == '<' || c == '>')
            throw std::runtime_error("Invalid character in vegetation model asset name");
    }
    if (path.front() == '/' || path.front() == ' ' || path.back() == ' ' || !path.ends_with(".rmdl") ||
        path.find("//") != path.npos)
        throw std::runtime_error("Vegetation models need clean relative .rmdl asset paths");
    std::size_t first = 0;
    while (first < path.size())
    {
        auto end = path.find('/', first);
        if (end == path.npos)
            end = path.size();
        auto part = path.substr(first, end - first);
        if (part == "." || part == "..")
            throw std::runtime_error("Vegetation asset paths cannot contain traversal components");
        first = end + 1;
    }
    return path;
}
struct SampleTriangle
{
    Vec3 a, b, c, normal;
    double cumulative{};
};
// Clipping to the brush's enclosing cube avoids near-zero acceptance rates
// when a small brush lies on one very large source triangle. Sphere rejection
// after area-weighted sampling preserves uniform density on the curved boundary.
std::size_t clip(const ScatterSurfaceTriangle &triangle, Vec3 center, double radius, std::array<Vec3, 16> &polygon)
{
    polygon[0] = triangle.a;
    polygon[1] = triangle.b;
    polygon[2] = triangle.c;
    std::size_t count = 3;
    for (int axis = 0; axis < 3 && count; ++axis)
        for (int plane = 0; plane < 2 && count; ++plane)
        {
            std::array<Vec3, 16> next;
            std::size_t size = 0;
            double boundary = coordinate(center, axis) + (plane ? radius : -radius);
            auto side = [&](Vec3 p) {
                return plane ? boundary - coordinate(p, axis) : coordinate(p, axis) - boundary;
            };
            auto append = [&](Vec3 p) {
                if (size == next.size())
                    throw std::runtime_error("Scatter surface clipping exceeded its bounded polygon profile");
                next[size++] = p;
            };
            auto previous = polygon[count - 1];
            double before = side(previous);
            for (std::size_t i = 0; i < count; ++i)
            {
                auto current = polygon[i];
                double after = side(current);
                bool old_inside = before >= 0, new_inside = after >= 0;
                if (old_inside != new_inside)
                    append(previous + (current - previous) * (before / (before - after)));
                if (new_inside)
                    append(current);
                previous = current;
                before = after;
            }
            polygon = next;
            count = size;
        }
    return count;
}
struct Cell
{
    std::int64_t x{}, y{}, z{};
    bool operator==(const Cell &) const = default;
};
struct CellHash
{
    std::size_t operator()(const Cell &key) const
    {
        auto x = std::uint64_t(key.x), y = std::uint64_t(key.y), z = std::uint64_t(key.z);
        auto mix = [](std::uint64_t v) {
            v ^= v >> 29;
            v *= 0x9e3779b185ebca87ULL;
            v ^= v >> 32;
            return v;
        };
        return std::size_t(mix(x) ^ (mix(y) + 0x85ebca77c2b2ae63ULL) ^ (mix(z) * 0x165667b19e3779f9ULL));
    }
};
Cell cell(Vec3 p, double spacing)
{
    return {std::int64_t(std::floor(p.x / spacing)), std::int64_t(std::floor(p.y / spacing)),
            std::int64_t(std::floor(p.z / spacing))};
}
}
bool generate_vegetation_scatter(std::span<const ScatterSurfaceTriangle> surfaces,
                                 const VegetationScatterOptions &options, std::span<const Vec3> existing,
                                 VegetationScatterResult &output, std::string &error)
{
    error.clear();
    try
    {
        if (surfaces.empty())
            throw std::runtime_error("Scatter needs surface triangles");
        const double extent = ai_navigation_profile().extent;
        if (!bounded(options.center) || !finite(options.radius) || options.radius < .001 || options.radius > extent ||
            !finite(options.min_spacing) || options.min_spacing < .001 || options.min_spacing > 2 * extent)
            throw std::runtime_error("Invalid scatter center, radius or spacing (must lie within the world extent)");
        if (!options.count || !finite(options.density_per_10000_units2) || options.density_per_10000_units2 < 0)
            throw std::runtime_error(
                "Scatter needs a nonzero count and a finite, nonnegative density");
        if (!finite(options.max_slope_degrees) || options.max_slope_degrees < 0 || options.max_slope_degrees > 90 ||
            !finite(options.min_scale) || !finite(options.max_scale) || options.min_scale <= 0 ||
            options.min_scale > options.max_scale)
            throw std::runtime_error(
                "Scatter slope must be 0..90 degrees and scale must be positive and finite with minimum<=maximum");
        if (!finite(options.min_yaw_degrees) || !finite(options.max_yaw_degrees) || options.min_yaw_degrees < -360 ||
            options.max_yaw_degrees > 360 || options.min_yaw_degrees > options.max_yaw_degrees ||
            options.max_yaw_degrees - options.min_yaw_degrees > 360 || !finite(options.max_tilt_degrees) ||
            options.max_tilt_degrees < 0 || options.max_tilt_degrees > 90)
            throw std::runtime_error(
                "Scatter yaw needs an ordered interval spanning at most 360 degrees; tilt must be 0..90 degrees");
        // Static prop instances index the sprp model dictionary with u16.
        constexpr std::size_t model_index_limit = std::size_t((std::numeric_limits<std::uint16_t>::max)()) + 1;
        if (options.model_paths.empty() || options.model_paths.size() > model_index_limit)
            throw std::runtime_error("Choose 1..65536 RMDL model assets for scatter (u16 static prop model index)");
        if (!finite(options.surface_offset) || std::abs(options.surface_offset) > extent)
            throw std::runtime_error("Vegetation surface offset must lie within the world extent");
        std::vector<std::string> models;
        std::vector<double> weights;
        for (std::size_t index = 0; index < options.model_paths.size(); ++index)
        {
            auto normalized = model_path(options.model_paths[index]);
            const double weight = index < options.model_weights.size() && std::isfinite(options.model_weights[index]) &&
                                          options.model_weights[index] > 0
                                      ? options.model_weights[index]
                                      : 1.;
            auto found_model = std::find(models.begin(), models.end(), normalized);
            if (found_model == models.end())
            {
                models.push_back(std::move(normalized));
                weights.push_back(weight);
            }
            else
                weights[std::size_t(found_model - models.begin())] += weight;
        }
        double weight_total = 0;
        for (auto &weight : weights)
        {
            weight_total += weight;
            weight = weight_total;
        }
        auto pick_model = [&](double u) -> const std::string & {
            auto it = std::upper_bound(weights.begin(), weights.end(), u * weight_total);
            return models[std::min<std::size_t>(models.size() - 1, std::size_t(it - weights.begin()))];
        };
        for (auto p : existing)
            if (!bounded(p))
                throw std::runtime_error("Scatter existing placement position is invalid or unbounded");
        VegetationScatterResult staged;
        staged.requested = options.count;
        if (options.density_per_10000_units2 > 0)
        {
            auto target = std::ceil(pi * options.radius * options.radius * options.density_per_10000_units2 / 10000.);
            staged.requested = std::size_t(std::min(double(options.count), target));
        }
        const auto capacity = staged.requested;
        std::vector<SampleTriangle> pieces;
        pieces.reserve(std::min<std::size_t>(surfaces.size(), 4096));
        double total_area = 0;
        const double slope = std::cos(options.max_slope_degrees * pi / 180);
        for (const auto &triangle : surfaces)
        {
            if (!bounded(triangle.a) || !bounded(triangle.b) || !bounded(triangle.c))
                throw std::runtime_error("Scatter source surface contains invalid or unbounded vertices");
            auto area_normal = cross(triangle.b - triangle.a, triangle.c - triangle.a);
            double area_size = length(area_normal);
            if (area_size < 1e-12)
                throw std::runtime_error("Scatter source surface contains a degenerate triangle");
            auto normal = area_normal * (1 / area_size);
            if (normal.z + 1e-12 < slope)
                continue;
            std::array<Vec3, 16> polygon;
            auto count = clip(triangle, options.center, options.radius, polygon);
            bool eligible = false;
            for (std::size_t i = 1; i + 1 < count; ++i)
            {
                double area = length(cross(polygon[i] - polygon[0], polygon[i + 1] - polygon[0])) * .5;
                if (area < 1e-12)
                    continue;
                total_area += area;
                pieces.push_back({polygon[0], polygon[i], polygon[i + 1], normal, total_area});
                eligible = true;
            }
            staged.eligible_triangles += eligible;
        }
        if (!capacity)
            staged.warnings.push_back("Scatter requested no placements.");
        else if (pieces.empty())
            staged.warnings.push_back("No surface meets the brush bounds and slope limit.");
        else
        {
            std::unordered_map<Cell, std::vector<Vec3>, CellHash> grid;
            grid.reserve(std::min<std::size_t>(existing.size() + capacity, 65536));
            const auto spacing_squared = options.min_spacing * options.min_spacing;
            const auto nearby = options.radius + options.min_spacing + std::abs(options.surface_offset);
            for (auto p : existing)
                if (dot(p - options.center, p - options.center) <= nearby * nearby)
                    grid[cell(p, options.min_spacing)].push_back(p);
            auto clear = [&](Vec3 p) {
                auto key = cell(p, options.min_spacing);
                for (int z = -1; z <= 1; ++z)
                    for (int y = -1; y <= 1; ++y)
                        for (int x = -1; x <= 1; ++x)
                        {
                            auto found = grid.find({key.x + x, key.y + y, key.z + z});
                            if (found == grid.end())
                                continue;
                            for (auto old : found->second)
                            {
                                ++staged.proximity_checks;
                                if (dot(old - p, old - p) < spacing_squared)
                                    return 0;
                            }
                        }
                return 1;
            };
            std::mt19937_64 random(options.seed);
            auto unit = [&]() {
                return double(random() >> 11) * 0x1.0p-53;
            };
            const auto attempts = options.max_attempts ? std::size_t(options.max_attempts)
                                                       : std::max<std::size_t>(512, staged.requested * 64);
            staged.placements.reserve(capacity);
            bool proximity_exhausted = false;
            while (staged.placements.size() < capacity && staged.attempts < attempts)
            {
                ++staged.attempts;
                double choice = unit() * total_area;
                auto found = std::upper_bound(
                    pieces.begin(), pieces.end(), choice,
                    [](double value, const SampleTriangle &triangle) { return value < triangle.cumulative; });
                if (found == pieces.end())
                    found = pieces.end() - 1;
                double root = std::sqrt(unit()), split = unit();
                auto position =
                    found->a + (found->b - found->a) * (root * (1 - split)) + (found->c - found->a) * (root * split);
                if (dot(position - options.center, position - options.center) > options.radius * options.radius)
                    continue;
                position = position + found->normal * options.surface_offset;
                if (!bounded(position))
                    throw std::runtime_error("Vegetation surface offset exceeds supported map coordinates");
                int allowed = clear(position);
                if (allowed < 0)
                {
                    proximity_exhausted = true;
                    break;
                }
                if (!allowed)
                    continue;
                VegetationPlacement placement;
                placement.position = position;
                placement.normal = found->normal;
                placement.model = pick_model(unit());
                placement.uniform_scale = options.min_scale + (options.max_scale - options.min_scale) * unit();
                placement.angles = {options.max_tilt_degrees * (unit() * 2 - 1),
                                    options.min_yaw_degrees +
                                        (options.max_yaw_degrees - options.min_yaw_degrees) * unit(),
                                    options.max_tilt_degrees * (unit() * 2 - 1)};
                if (options.seating && options.seating->ground)
                    if (const auto f = options.seating->footprints.find(placement.model);
                        f != options.seating->footprints.end())
                    {
                        const auto lift = found->normal * options.surface_offset;
                        auto seat = position - lift;
                        if (seat_prop(f->second, options.seating->ground, placement.uniform_scale, false,
                                      options.max_slope_degrees, seat, placement.angles) != PropSeat::Seated)
                        {
                            ++staged.uneven_rejected;
                            continue;
                        }
                        placement.position = seat + lift;
                    }
                grid[cell(position, options.min_spacing)].push_back(position);
                staged.placements.push_back(std::move(placement));
            }
            if (proximity_exhausted)
                staged.warnings.push_back(
                    "Scatter proximity-work limit reached; reduce local density or spacing and try another stroke.");
            if (staged.placements.size() < capacity)
                staged.warnings.push_back(
                    "Scatter stopped before filling the requested count because of brush coverage, spacing or the "
                    "bounded attempt limit.");
        }
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
