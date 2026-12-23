#pragma once
#include "formats/map_document.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace rsr::map::worldlights
{
// Defined in map_worldlight_rows.hpp, which needs parse() below and is included at the end of this file.
inline double half_bright_linear(double fraction);
}
namespace rsr::map::environment_lights
{
using Row = std::array<float, 4>;
// Copies of worldlights::half_fraction_default and worldlights::inverse_square_color_scale for the code that comes
// before map_worldlight_rows.hpp. map_environment_guides.inl asserts that they are equal.
inline constexpr double default_half_fraction = .5;
#define RSR_ENV_INVERSE_SQUARE_SCALE 100000.0
#define RSR_ENV_TEXT_VALUE(x) #x
#define RSR_ENV_TEXT(x) RSR_ENV_TEXT_VALUE(x)

// Falloff of a light without a range, 1 / (constant + quadratic * distance^2). Same profile record as the bake.
struct UnrangedCurve
{
    double constant{}, quadratic{};
};
inline const UnrangedCurve &unranged_curve()
{
    static const UnrangedCurve curve = [] {
        const auto *light = rb_profile::member(rb_profile_json("rebuild/bsp47-world-companions.json"), "point_light");
        UnrangedCurve c;
        if (light)
            c = {rb_profile::real(*light, "constant", 0), rb_profile::real(*light, "quadratic", 0)};
        if (!(c.constant > 0) || !(c.quadratic > 0))
            throw std::runtime_error("BSP lump profile lacks a usable point_light falloff");
        return c;
    }();
    return curve;
}
inline Row unranged_shape()
{
    const auto &curve = unranged_curve();
    return {0, 0, 0, float(curve.quadratic / curve.constant)};
}
struct Light
{
    Vec3 position;
    std::array<float, 3> color{1, 1, 1};
    float intensity{300};
    bool selected{};
    ObjectId id{};
    Row axis_outer{}; // Forward, cosine of outer half angle
    // Cone scale (0 for point), exponent blend, signed range (negative for PBR, 0 for none), quadratic coefficient:
    // of distance / range with a range, of distance without one.
    Row shape = unranged_shape();
    double half_fraction{default_half_fraction}; // Half-bright distance / range
};

inline bool parse(std::string_view text, std::initializer_list<double *> values)
{
    auto skip = [&] {
        text.remove_prefix((std::min)(text.size(), text.find_first_not_of(" \t\r\n")));
    };
    for (auto *value : values)
    {
        skip();
        if (text.empty())
            return false;
        if (text.front() == '+')
        {
            text.remove_prefix(1);
            if (text.empty() || text.front() == '-')
                return false;
        }
        const auto result = std::from_chars(text.data(), text.data() + text.size(), *value);
        if (result.ec != std::errc{} || !std::isfinite(*value))
            return false;
        text.remove_prefix(std::size_t(result.ptr - text.data()));
        if (!text.empty() && text.find_first_of(" \t\r\n") != 0)
            return false;
    }
    skip();
    return text.empty();
}

// Cone of a light_spot: the direction the light travels and the cosines of its half angles, as the WORLD_LIGHTS row
// stores them.
struct Cone
{
    Vec3 forward;
    double inner{}, outer{}, exponent{1};
};
// The 1 reading of the cone keys, for the viewport, the bake and the row writer. False when they are not usable.
inline bool read_cone(const Entity &e, Cone &out)
{
    auto scalar = [&](const char *key, double &v) {
        const auto text = e.property(key);
        return text.empty() || parse(text, {&v});
    };
    double pitch = 0, yaw = 0, roll = 0, outer = 0, inner = 0, exponent = 1;
    const auto angles = e.property("angles");
    if (angles.empty())
    {
        if (!scalar("pitch", pitch))
            return false;
        pitch = -pitch;
    }
    else if (!parse(angles, {&pitch, &yaw, &roll}))
        return false;
    if (!scalar("_cone", outer) || outer <= 0 || outer > 90 || !scalar("_inner_cone", inner) || inner < 0 ||
        inner > outer || !scalar("_exponent", exponent))
        return false;
    constexpr double rad = std::numbers::pi / 180.;
    pitch *= rad;
    yaw *= rad;
    // map_apex_worldlights.hpp convert(): an exponent of 0 means 1.
    out = {{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)},
           std::cos(inner * rad),
           std::cos(outer * rad),
           exponent == 0 ? 1 : exponent};
    return true;
}
// map_apex_worldlights.hpp convert(), including its hard edge case: x = cone scale, y = exponent blend.
inline std::array<double, 2> cone_shape(const Cone &cone)
{
    const double gap = cone.inner - cone.outer;
    return {cone.exponent <= .5 || gap < 1e-10 ? 100000. : 1 / gap, std::clamp(cone.exponent - 1., 0., 1.)};
}

// DEVSDKBUILD mods/ResourceTF2MenuLighting/maps/mp_rr_desertlands_64k_x_64k
// _env.ent and .bsp.0036.bsp_lump, layout in map_apex_worldlights.hpp.
// Spot at -32387.7 -7204.92 -28638.7 has 15/20 degree cones, cosines
// .9659258/.9396926 and forward (-.9951708,-.09668303,.01695613).
// Point at -29279 -2812 -28812 has half/zero 90/300 and coefficients
// 1,-.006507936,.00001058201. Fit those anchors in normalized distance.
// With _pbr_falloff 1, e.g. 252 232 188 5 at range 100, lump RGB
// has a 100000 multiplier and flag 0x20, which selects the inverse-square
// falloff of localLightWeight below instead of the polynomial.
inline bool read(const Entity &e, bool spot, Light &out)
{
    out = {};
    out.id = e.id;
    auto &p = out.position;
    const auto origin = e.property("origin");
    if (!origin.empty() && !parse(origin, {&p.x, &p.y, &p.z}))
        return false;
    if ((std::max)({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) > 1e30)
        return false;
    double r{}, g{}, b{}, power{};
    const bool source = e.property("spawnclass") == "reLight";
    // Same rule as the writer (map_compile.cpp): finite (parse) and non-negative. HDR colors above 255 are valid; the
    // only upper bound is the float32 the values are stored in, checked below.
    auto valid_rgb = [&] { return r >= 0 && g >= 0 && b >= 0 && power >= 0; };
    // Same HDR sentinel as map_import_lighting.cpp. Keep editor defaults for bare lights.
    bool colored = parse(e.property("_lightHDR"), {&r, &g, &b, &power}) && valid_rgb();
    if (!colored)
    {
        const auto raw = e.property("_light");
        if (!raw.empty())
        {
            if (!parse(raw, {&r, &g, &b, &power}) || !valid_rgb())
                return false;
            colored = true;
        }
    }
    auto scalar = [&](const char *key, double &v) {
        const auto text = e.property(key);
        return text.empty() || parse(text, {&v});
    };
    double range = 0, half = 0, pbr = 0;
    if (!scalar("_zero_percent_distance", range) || !scalar("_fifty_percent_distance", half) ||
        !scalar("_pbr_falloff", pbr))
        return false;
    if (range <= 0 && !scalar("_distance", range))
        return false;
    // Same range and fraction rules as worldlights::authored_light: a range whose 1 / range^2 is no normal float32
    // (the disk row field) is no range.
    const bool ranged = range > 0 && std::isnormal(float(1 / (range * range)));
    if (ranged)
    {
        out.shape[2] = float(pbr ? -range : range);
        // The paired reLight sidecars express the same anchor as a fraction.
        double t = half / range;
        if (!(half > 0) && !scalar("_half_bright_fraction", t))
            return false;
        if (t > 0)
            out.half_fraction = t;
        // Radius-scaled linear and quadratic terms sum to -1. Store the quadratic one.
        out.shape[3] = float(worldlights::half_bright_linear(out.half_fraction) - 1);
    }
    if (colored)
    {
        // S3 record RGB = linear_sRGB(channel/255) * brightness/255.
        // Preserve the established RUT scale for plain editor points.
        // Overbright 306 306 255 229 maps to 1.36218 1.36218 .89804.
        auto channel = [&](double c) {
            c /= 255.;
            return float(!source ? c : (c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4)));
        };
        out.color = {channel(r), channel(g), channel(b)};
        out.intensity = float(source ? power * 300. / 255. : power);
    }
    // shape holds the unranged curve divided by its constant term.
    if (!ranged)
        out.intensity = float(out.intensity / unranged_curve().constant);
    // Color and intensity are float32 here as in the WORLD_LIGHTS row: a value that does not fit is not drawable.
    if (!std::isfinite(out.intensity) ||
        !std::all_of(out.color.begin(), out.color.end(), [](float c) { return std::isfinite(c); }))
        return false;
    if (!spot)
        return true;
    Cone cone;
    if (!read_cone(e, cone))
        return false;
    out.axis_outer = {float(cone.forward.x), float(cone.forward.y), float(cone.forward.z), float(cone.outer)};
    const auto shape = cone_shape(cone);
    out.shape[0] = float(shape[0]);
    out.shape[1] = float(shape[1]);
    return true;
}

inline auto priority(const Light &light, Vec3 eye)
{
    const auto offset = light.position - eye;
    const double squared = dot(offset, offset);
    const double range = std::abs(light.shape[2]);
    const int tier = light.selected ? 0 : (range > 0 && squared > range * range ? 2 : 1);
    return std::pair<int, double>{tier, squared / (std::max)(1., double(light.intensity))};
}

// Size of the viewport shader's per-frame local light arrays (cbuffer Lighting below).
inline constexpr std::size_t shader_light_capacity = 32;
#define RSR_ENV_LIGHT_CAPACITY_TEXT "32"
static_assert(shader_light_capacity == 32, "keep RSR_ENV_LIGHT_CAPACITY_TEXT in step");
inline constexpr char shader[] =
    R"(
cbuffer Lighting:register(b1){
 float4 lightPositions[)" RSR_ENV_LIGHT_CAPACITY_TEXT R"(],lightColors[)" RSR_ENV_LIGHT_CAPACITY_TEXT
    R"(],lightAxes[)" RSR_ENV_LIGHT_CAPACITY_TEXT R"(],lightShapes[)" RSR_ENV_LIGHT_CAPACITY_TEXT R"(];
 uint4 lightCount;
};
// Distance part: worldlights::attenuation.
float localLightWeight(uint i,float3 delta,float squared){
 float4 shape=lightShapes[i];
 float attenuation;
 if(shape.z==0)attenuation=rcp(1+squared*shape.w);
 else if(shape.z<0){
  float t=squared/(shape.z*shape.z),window=max(0,1-t*t);
  attenuation=)" RSR_ENV_TEXT(RSR_ENV_INVERSE_SQUARE_SCALE) R"(*window*window/(squared+1);
 }else{
  float t2=min(1,max(squared,1)/(shape.z*shape.z));
  attenuation=max(0,1-(1+shape.w)*sqrt(t2)+shape.w*t2);
 }
 if(shape.x>0){
  float cone=saturate((dot(lightAxes[i].xyz,-delta*rsqrt(squared))-lightAxes[i].w)*shape.x);
  attenuation*=lerp(cone,cone*cone,shape.y);
 }
 return attenuation;
}
)";
}
#include "formats/map_worldlight_rows.hpp"
