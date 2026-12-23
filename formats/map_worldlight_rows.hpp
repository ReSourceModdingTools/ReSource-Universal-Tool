#pragma once
// Writer rules for S3 WORLD_LIGHTS (0x36), WORLD_LIGHT_PARENT_INFOS (0x37), TWEAK_LIGHTS (0x55) and the
// real time light pages (0x7A).
// Layouts are those of r5apex Season 3.
#include "foundation/map_apex_worldlights.hpp"
#include "formats/map_environment_lights.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <locale>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace rsr::map::worldlights
{
// Lump of the script-tweakable light list.
inline constexpr unsigned tweak_lump = 0x55;
// 24C760: more rows than this is fatal at map load.
inline constexpr std::size_t row_limit = capacity - reserved;
// Record::flags. 6DC1E0 sets exactly one of the 2 falloff flags.
inline constexpr std::uint32_t flag_half_bright = 0x04, flag_inverse_square = 0x20, flag_tweakable = 0x80;
// 6DC1E0 multiplies the color of an inverse-square light by this value.
inline constexpr double inverse_square_color_scale = 100000;
// 6DC1E0 clamps halfBrightDistance / radius to this range and uses the middle when none is authored.
inline constexpr double half_fraction_min = 0.3, half_fraction_max = 0.7, half_fraction_default = 0.5;

// Falloff keys of a light entity. radius 0 means the entity names no usable range; inverse_square is set only
// together with a range.
struct AuthoredLight
{
    double radius{}, half_fraction{half_fraction_default};
    bool inverse_square{}, script_tweakable{};
    std::optional<environment_lights::Cone> cone; // light_spot only
};
// Record::type of a local light with and without a cone.
inline constexpr std::uint32_t type_point = 1, type_spot = 2;
inline bool local_light(std::string_view classname) { return classname == "light" || classname == "light_spot"; }

// 6DBF00 reads the key with atoi.
inline bool script_tweakable(const Entity &entity)
{
    double value = 0;
    return environment_lights::parse(entity.property("script_tweakable"), {&value}) && std::trunc(value) != 0;
}

// Position of an entity the compile turns into a world light, else nothing. The bound is the one
// map_compile.cpp applies to every authored point.
inline std::optional<Vec3> placed_light(const Entity &entity)
{
    constexpr double limit = 1e7;
    if (!local_light(entity.property("classname")))
        return std::nullopt;
    Vec3 p = entity.origin();
    if (const auto text = entity.property("origin"); !text.empty())
    {
        std::istringstream stream(text);
        stream.imbue(std::locale::classic());
        std::string extra;
        if (!(stream >> p.x >> p.y >> p.z) || (stream >> extra))
            return std::nullopt;
    }
    for (double v : {p.x, p.y, p.z})
        if (!std::isfinite(v) || std::abs(v) > limit)
            return std::nullopt;
    return p;
}

// Row order of the local lights: script-tweakable lights first, as in retail maps. Lump 0x55 and
// tweak_light_index both follow it.
template <class Tweakable> std::vector<std::size_t> light_order(std::size_t count, Tweakable tweakable)
{
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), std::size_t{});
    std::stable_partition(order.begin(), order.end(), tweakable);
    return order;
}

// tweak_light_index of every entity, nothing for an entity without a script-tweakable world light.
inline std::vector<std::optional<std::size_t>> tweak_indices(const Document &document)
{
    std::vector<std::size_t> lights;
    for (std::size_t i = 0; i < document.entities.size(); ++i)
        if (placed_light(document.entities[i]))
            lights.push_back(i);
    auto tweakable = [&](std::size_t light) { return script_tweakable(document.entities[lights[light]]); };
    std::vector<std::optional<std::size_t>> out(document.entities.size());
    std::size_t next = 0;
    for (const auto light : light_order(lights.size(), tweakable))
        if (tweakable(light))
            out[lights[light]] = next++;
    return out;
}

// Keys read by 6DB370 and 6DBF00, plus the 2 editor distance keys environment_lights::read accepts.
inline AuthoredLight authored_light(const Entity &entity)
{
    auto number = [&](const char *key) {
        double value = 0;
        return environment_lights::parse(entity.property(key), {&value}) ? value : 0.;
    };
    AuthoredLight out;
    out.radius = number("_zero_percent_distance");
    if (!(out.radius > 0))
        out.radius = (std::max)(0., number("_distance"));
    double fraction = number("_half_bright_fraction");
    if (const double half = number("_fifty_percent_distance"); half > 0 && out.radius > 0)
        fraction = half / out.radius;
    if (fraction > 0)
        out.half_fraction = fraction;
    // The disk row stores 1 / radius^2 as float32.
    if (!std::isnormal(float(1 / (out.radius * out.radius))))
        out.radius = 0;
    out.inverse_square = out.radius > 0 && number("_pbr_falloff") != 0;
    out.script_tweakable = script_tweakable(entity);
    if (environment_lights::Cone cone;
        entity.property("classname") == "light_spot" && environment_lights::read_cone(entity, cone))
        out.cone = cone;
    return out;
}

// Share of a light that leaves it toward a point; to_light is the unit direction from the point to the light. The
// game shader and environment_lights::shader evaluate the same expression.
inline double cone_weight(const AuthoredLight &light, Vec3 to_light)
{
    if (!light.cone)
        return 1;
    const auto shape = environment_lights::cone_shape(*light.cone);
    const double c = std::clamp((-dot(light.cone->forward, to_light) - light.cone->outer) * shape[0], 0., 1.);
    return c + (c * c - c) * shape[1];
}

// Direction and cone fields of a row, 24C760.
inline void set_cone(Record &row, const environment_lights::Cone &cone)
{
    row.type = type_spot;
    row.direction[0] = float(cone.forward.x);
    row.direction[1] = float(cone.forward.y);
    row.direction[2] = float(cone.forward.z);
    row.inner = float(cone.inner);
    row.outer = float(cone.outer);
    row.exponent = float(cone.exponent);
}

// True when a row of a local light holds what set_cone writes, or is a point light.
inline bool valid_cone(const Record &row)
{
    if (row.type != type_spot)
        return row.type == type_point;
    constexpr double rounding = 16. * std::numeric_limits<float>::epsilon();
    double squared = 0;
    for (float d : row.direction)
        squared += double(d) * d;
    return std::abs(squared - 1) <= rounding && row.inner <= 1 && row.inner >= row.outer && row.outer >= -rounding &&
           std::isfinite(row.exponent) && row.exponent != 0;
}

inline double half_bright_linear(double fraction)
{
    const double f = std::clamp(fraction, half_fraction_min, half_fraction_max);
    return (0.5 - f * f) / (f - f * f);
}

// Disk attenuation, 6DC1E0: 1 at the light, half at fraction * radius, 0 at the radius.
inline void set_falloff(Record &row, double radius, double fraction, bool inverse_square)
{
    const double k = half_bright_linear(fraction);
    row.radius = float(radius);
    row.constant = 1;
    row.linear = float(-k / radius);
    row.quadratic = float(-(1 - k) / (radius * radius));
    row.flags &= ~(flag_half_bright | flag_inverse_square);
    row.flags |= inverse_square ? flag_inverse_square : flag_half_bright;
}

// Factor between authored intensity and the row color.
inline double color_scale(const AuthoredLight &light)
{
    return light.inverse_square ? inverse_square_color_scale : 1.;
}

// Light at a distance as the game shader computes it from a set_falloff row, for a light with a range.
inline double falloff(const AuthoredLight &light, double distance)
{
    const double range = light.radius * light.radius, d2 = distance * distance;
    if (light.inverse_square)
    {
        const double t = d2 / range, window = (std::max)(0., 1 - t * t);
        return window * window / (d2 + 1);
    }
    const double k = half_bright_linear(light.half_fraction), t2 = (std::min)(1., (std::max)(d2, 1.) / range);
    return (std::max)(0., 1 - k * std::sqrt(t2) - (1 - k) * t2);
}

// Light per unit of authored intensity, for the bake and the CPU preview. The GPU preview shader evaluates the same
// expressions. A light without a range follows 1 / (constant + quadratic * distance^2).
inline double attenuation(const AuthoredLight &light, double distance, double constant, double quadratic)
{
    if (light.radius > 0)
        return color_scale(light) * falloff(light, distance);
    return 1 / (constant + distance * distance * quadratic);
}

// True when a row holds what set_falloff writes, within float32 rounding.
inline bool valid_falloff(const Record &row)
{
    constexpr double rounding = 16. * std::numeric_limits<float>::epsilon();
    const double radius = row.radius, k = -double(row.linear) * radius;
    return std::isfinite(row.radius) && row.radius > 0 && row.constant == 1 &&
           bool(row.flags & flag_half_bright) != bool(row.flags & flag_inverse_square) &&
           k >= half_bright_linear(half_fraction_max) - rounding &&
           k <= half_bright_linear(half_fraction_min) + rounding &&
           std::abs(k - double(row.quadratic) * radius * radius - 1) <= rounding;
}

inline std::size_t ambient_rows(Bytes lights)
{
    std::size_t count = 0;
    while (count < lights.size() / sizeof(Record) && read(lights, count).type == 5)
        ++count;
    return count;
}

// Lump 0x55: absolute rows of the script-tweakable lights, in row order. The entity key
// tweak_light_index is the position in this list.
inline std::vector<std::uint8_t> tweak_table(Bytes lights)
{
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < lights.size() / sizeof(Record); ++i)
        if (read(lights, i).flags & flag_tweakable)
            for (unsigned shift = 0; shift < 32; shift += 8)
                out.push_back(std::uint8_t(i >> shift));
    return out;
}

// Lump 0x7A: rows of 63 u16 light handles (0x36 row - ambient rows). The lightmap pages come first, then every
// light they do not list, ascending, with zero padding. Rows that lightmap texels select keep their index.
inline void complete_light_pages(std::vector<std::uint8_t> &tables, std::size_t handles)
{
    constexpr std::size_t row_bytes = 126;
    std::vector<bool> listed(handles);
    for (std::size_t at = 0; at + 1 < tables.size(); at += 2)
        if (const std::size_t handle = tables[at] | std::size_t(tables[at + 1]) << 8; handle < handles)
            listed[handle] = true;
    for (std::size_t handle = 0; handle < handles; ++handle)
        if (!listed[handle])
        {
            tables.push_back(std::uint8_t(handle));
            tables.push_back(std::uint8_t(handle >> 8));
        }
    tables.resize((tables.size() + row_bytes - 1) / row_bytes * row_bytes, 0);
}

// Lump 0x37 row, the same 76 bytes in TF|2 v37 and S3 v47.
struct ParentRecord
{
    float model_to_light[3][4], origin[3], direction[3];
    std::uint16_t brush_model, light; // light is an absolute row of 0x36
};
static_assert(sizeof(ParentRecord) == 76 && offsetof(ParentRecord, light) == 74);

// Removes the rows that name a brush model the output does not have and returns their number. 203E10 matches
// entities by model number, so a light without a row stays at its world position.
inline std::size_t drop_missing_parents(std::vector<std::uint8_t> &parents, std::size_t models)
{
    std::vector<std::uint8_t> kept;
    for (std::size_t at = 0; at + sizeof(ParentRecord) <= parents.size(); at += sizeof(ParentRecord))
    {
        ParentRecord p;
        std::memcpy(&p, parents.data() + at, sizeof p);
        if (p.brush_model < models)
            kept.insert(kept.end(), parents.begin() + std::ptrdiff_t(at),
                        parents.begin() + std::ptrdiff_t(at + sizeof p));
    }
    const auto dropped = (parents.size() - kept.size()) / sizeof(ParentRecord);
    parents = std::move(kept);
    return dropped;
}

inline std::string dropped_parents_text(std::size_t count)
{
    return std::to_string(count) + " parented lights name a brush model this map does not have, so they stay at "
                                   "their world position and do not follow a moving object.";
}

// Null when every row is usable, else the reason. models is the row count of the brush model lump.
inline const char *parent_error(Bytes parents, Bytes lights, std::size_t models)
{
    if (parents.size() % sizeof(ParentRecord))
        return "Incomplete parented world light row";
    constexpr double epsilon = std::numeric_limits<float>::epsilon();
    const auto rows = lights.size() / sizeof(Record), ambient = ambient_rows(lights);
    for (std::size_t at = 0; at < parents.size(); at += sizeof(ParentRecord))
    {
        ParentRecord p;
        std::memcpy(&p, parents.data() + at, sizeof p);
        if (p.light >= rows || p.light < ambient)
            return "Parented world light references a missing or ambient light row";
        const auto light = read(lights, p.light);
        if (light.type != 1 && light.type != 2)
            return "Parented world light is not a point or spot light";
        if (p.brush_model >= models)
            return "Parented world light references a missing brush model";
        for (unsigned a = 0; a < 3; ++a)
        {
            // The matrix is built from world coordinates, so its rounding follows their size.
            double mapped = p.model_to_light[a][3], size = 1;
            for (unsigned k = 0; k < 3; ++k)
            {
                mapped += double(p.model_to_light[a][k]) * p.origin[k];
                size += std::abs(double(p.origin[k])) + std::abs(double(light.position[k]));
            }
            if (!(std::abs(mapped) <= 8 * epsilon * size))
                return "Parented world light matrix does not map its local origin to 0";
            if (!(std::abs(double(p.model_to_light[2][a]) + p.direction[a]) <= 16 * epsilon))
                return "Parented world light matrix disagrees with its local direction";
            for (unsigned b = a; b < 3; ++b)
            {
                double product = 0;
                for (unsigned k = 0; k < 3; ++k)
                    product += double(p.model_to_light[a][k]) * p.model_to_light[b][k];
                if (!(std::abs(product - (a == b ? 1. : 0.)) <= 16 * epsilon))
                    return "Parented world light matrix is not a rotation";
            }
        }
    }
    return nullptr;
}
}
