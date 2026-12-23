#include "modules/ReBuild/map_prop_scatter.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <cctype>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
bool model_path(const std::string &p)
{
    return !p.empty() && p.find_first_of("\r\n\t\";") == std::string::npos && p.find('\0') == std::string::npos &&
           p.find("..") == std::string::npos && p.front() != '/' && p.front() != '\\' &&
           p.find(':') == std::string::npos && [&] {
               const auto dot = p.find_last_of("./\\");
               std::string e = dot != std::string::npos && p[dot] == '.' ? p.substr(dot) : std::string();
               for (auto &c : e)
                   c = char(std::tolower(static_cast<unsigned char>(c)));
               return e == ".rmdl" || e == ".mdl";
           }();
}
std::string scalar(double n)
{
    std::ostringstream s;
    s << std::setprecision(17) << n;
    return s.str();
}
std::string point(Vec3 p)
{
    return scalar(p.x) + " " + scalar(p.y) + " " + scalar(p.z);
}
struct Cell
{
    std::int64_t x, y, z;
    bool operator==(const Cell &) const = default;
};
struct Hash
{
    std::size_t operator()(const Cell &c) const
    {
        return std::hash<std::int64_t>{}(c.x) ^ (std::hash<std::int64_t>{}(c.y) * 0x9e3779b9u) ^
               (std::hash<std::int64_t>{}(c.z) * 0x85ebca6bu);
    }
};
struct Footprint
{
    Vec3 p;
    double radius;
};
}
bool generate_prop_scatter(const PropScatterOptions &o, const PropGroundSampler &ground,
                           const PropPlacementAllowed &allowed, PropScatterResult &output, std::string &error)
{
    error.clear();
    try
    {
        need(bool(ground) && finite(o.center) && o.count && o.palette.size(),
             "Scatter requires ground sampler, finite center, a count and palette models");
        auto bounded = [](double n, double lo, double hi) {
            return std::isfinite(n) && n >= lo && n <= hi;
        };
        need((o.shape == PropScatterShape::Rectangle || o.shape == PropScatterShape::Circle) &&
                 bounded(o.half_width, .01, HUGE_VAL) && bounded(o.half_depth, .01, HUGE_VAL) &&
                 bounded(o.radius, .01, HUGE_VAL) && bounded(o.min_spacing, .01, HUGE_VAL),
             "Invalid scatter area or spacing");
        // Lengths are bounded by the world extent; scale and density only need to be finite.
        const double extent = ai_navigation_profile().extent;
        need(bounded(o.density_per_10000_units2, 0, HUGE_VAL) && bounded(o.probe_height, 0, 2 * extent) &&
                 bounded(o.max_drop, .01, 2 * extent) && bounded(o.max_slope_degrees, 0, 90) &&
                 bounded(o.surface_offset, -extent, extent) && o.min_scale > 0 && bounded(o.min_scale, 0, HUGE_VAL) &&
                 bounded(o.max_scale, o.min_scale, HUGE_VAL) && bounded(o.min_yaw, -360, 360) &&
                 bounded(o.max_yaw, o.min_yaw, 360),
             "Invalid scatter placement parameters");
        double total = 0, max_radius = 0;
        std::vector<double> cumulative;
        for (const auto &item : o.palette)
        {
            need(model_path(item.path) && item.weight > 0 && bounded(item.weight, 0, HUGE_VAL) &&
                     bounded(item.radius, 0, extent),
                 "Choose relative model paths with positive weights and finite footprint radii");
            total += item.weight;
            cumulative.push_back(total);
            max_radius = std::max(max_radius, item.radius * o.max_scale);
        }
        const double pi = 3.14159265358979323846, area = o.shape == PropScatterShape::Circle
                                                             ? pi * o.radius * o.radius
                                                             : 4 * o.half_width * o.half_depth;
        PropScatterResult staged;
        staged.requested =
            o.density_per_10000_units2 > 0
                ? std::min<std::size_t>(
                      o.count,
                      std::size_t(std::ceil(std::min(double(o.count), area * o.density_per_10000_units2 / 10000.))))
                : o.count;
        staged.placements.reserve(staged.requested);
        const std::uint64_t attempts =
            o.max_attempts ? o.max_attempts : std::max<std::uint64_t>(512, std::uint64_t(o.count) * 64);
        std::uint64_t rng = o.seed;
        auto unit = [&]() {
            auto x = (rng += 0x9e3779b97f4a7c15ull);
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
            return double((x ^ (x >> 31)) >> 11) * (1. / 9007199254740992.);
        };
        // Cell size covers both minimum spacing and maximum possible overlap radius.
        const double cell_size = std::max(o.min_spacing, o.reject_overlap ? 2 * max_radius : 0.);
        auto cell = [&](Vec3 p) {
            return Cell{std::int64_t(std::floor(p.x / cell_size)), std::int64_t(std::floor(p.y / cell_size)),
                        std::int64_t(std::floor(p.z / cell_size))};
        };
        std::unordered_map<Cell, std::vector<Footprint>, Hash> grid;
        grid.reserve(staged.requested);
        const double slope = std::cos(o.max_slope_degrees * pi / 180);
        for (; staged.attempts < attempts && staged.placements.size() < staged.requested; ++staged.attempts)
        {
            if (o.cancel && o.cancel->load(std::memory_order_relaxed))
            {
                error = "Prop scatter cancelled";
                return false;
            }
            Vec3 probe = o.center;
            if (o.shape == PropScatterShape::Circle)
            {
                auto angle = unit() * 2 * pi, r = std::sqrt(unit()) * o.radius;
                probe.x += std::cos(angle) * r;
                probe.y += std::sin(angle) * r;
            }
            else
            {
                probe.x += (unit() * 2 - 1) * o.half_width;
                probe.y += (unit() * 2 - 1) * o.half_depth;
            }
            probe.z += o.probe_height;
            Vec3 p, n;
            if (!ground(probe, p, n) || !finite(p) || !finite(n) || p.z > probe.z + .001 || probe.z - p.z > o.max_drop)
            {
                ++staged.ground_misses;
                continue;
            }
            const auto size = length(n);
            if (size < 1e-10)
            {
                ++staged.ground_misses;
                continue;
            }
            n = n * (1 / size);
            if (n.z < slope)
            {
                ++staged.slope_rejected;
                continue;
            }
            auto selected = std::min<std::size_t>(
                o.palette.size() - 1,
                std::upper_bound(cumulative.begin(), cumulative.end(), unit() * total) - cumulative.begin());
            const auto &model = o.palette[selected];
            const double scale = o.min_scale + (o.max_scale - o.min_scale) * unit(), radius = model.radius * scale;
            p = p + n * o.surface_offset;
            const auto key = cell(p);
            bool too_close = false;
            for (int z = -1; z <= 1 && !too_close; ++z)
                for (int y = -1; y <= 1 && !too_close; ++y)
                    for (int x = -1; x <= 1 && !too_close; ++x)
                    {
                        auto found = grid.find({key.x + x, key.y + y, key.z + z});
                        if (found == grid.end())
                            continue;
                        for (const auto &other : found->second)
                        {
                            const auto spacing = std::max(o.min_spacing, o.reject_overlap ? radius + other.radius : 0.);
                            if (dot(p - other.p, p - other.p) < spacing * spacing)
                            {
                                too_close = true;
                                break;
                            }
                        }
                    }
            if (too_close)
            {
                ++staged.spacing_rejected;
                continue;
            }
            if (o.reject_overlap && allowed && !allowed(p, radius))
            {
                ++staged.overlap_rejected;
                continue;
            }
            const double yaw = o.min_yaw + (o.max_yaw - o.min_yaw) * unit();
            Vec3 angles{0, yaw, 0};
            if (model.footprint)
            {
                const PropGroundHeight height = [&](Vec3 from) {
                    Vec3 at, normal;
                    from.z = std::min(from.z, probe.z);
                    return ground(from, at, normal) && finite(at) ? std::optional<double>(at.z) : std::nullopt;
                };
                const auto lift = n * o.surface_offset;
                auto seat = p - lift;
                if (seat_prop(*model.footprint, height, scale, o.align_to_ground, o.max_slope_degrees, seat, angles) !=
                    PropSeat::Seated)
                {
                    ++staged.uneven_rejected;
                    continue;
                }
                p = seat + lift;
            }
            else if (o.align_to_ground)
                angles = prop_angles_on(n, yaw);
            staged.placements.push_back({model.path, p, angles, n, scale});
            grid[key].push_back({p, radius});
        }
        if (staged.placements.size() < staged.requested)
            staged.warning =
                "Placement limits reached; preview contains the placements that fit. Reduce density/spacing or enlarge "
                "the area.";
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool commit_prop_scatter(Editor &editor, const PropScatterResult &result, std::string &error)
{
    error.clear();
    try
    {
        need(result.source_state_id == editor.document_state_id(),
             "Scatter preview is stale; preview again after map changes");
        need(!result.placements.empty(), "Preview at least one valid prop before creating");
        auto next = editor.document();
        need(result.placements.size() <= max_next_id - next.next_id, "Scatter object ID range exhausted");
        const auto group = "scatter_" + std::to_string(next.next_id);
        std::vector<ObjectId> ids;
        ids.reserve(result.placements.size());
        next.entities.reserve(next.entities.size() + result.placements.size());
        for (const auto &p : result.placements)
        {
            need(model_path(p.model) && finite(p.position) && finite(p.angles) && std::isfinite(p.uniform_scale) &&
                     p.uniform_scale > 0,
                 "Invalid scatter preview placement");
            Entity entity;
            entity.id = next.next_id++;
            ids.push_back(entity.id);
            entity.set_property("classname", "prop_static");
            entity.set_property("model", p.model);
            entity.set_property("origin", point(p.position));
            entity.set_property("angles", point(p.angles));
            entity.set_property("modelscale", scalar(p.uniform_scale));
            entity.set_property("solid", "0");
            entity.set_property("_editor_scatter_group", group);
            next.entities.push_back(std::move(entity));
        }
        if (!editor.apply_document(std::move(next), error))
            return false;
        editor.select_many(ids, error);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
