#pragma once
#include "formats/map_compile.hpp"
#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

namespace rsr::map
{
// Same Source angles, HDR precedence and sRGB transfer as map_import_lighting.cpp.
// Only explicit lighting contributes. No preview defaults or exposure in the bake.
inline CompileResult::Sun compile_sun(const Entity &env)
{
    auto values = [&](const char *key, double *dst, int n) {
        std::istringstream input(env.property(key));
        input.imbue(std::locale::classic());
        for (int i = 0; i < n; ++i)
            if (!(input >> dst[i]) || !std::isfinite(dst[i]))
                return false;
        return true;
    };
    double angles[3]{}, color[4]{};
    if (!values("angles", angles, 3))
    {
        if (!values("pitch", angles, 1))
            return {};
        angles[0] = -angles[0];
        angles[1] = 0;
    }
    if (!values("_lightHDR", color, 4) || color[0] < 0)
    {
        if (!values("_light", color, 4))
        {
            if (!values("_light", color, 3))
                return {};
            color[3] = 200;
        }
    }
    if (color[3] <= 0 || color[3] > 1e9)
        return {};
    constexpr double rad = 3.14159265358979323846 / 180;
    const double pitch = angles[0] * rad, yaw = angles[1] * rad;
    CompileResult::Sun sun;
    sun.direction = {-std::cos(pitch) * std::cos(yaw), -std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
    auto linear = [](const double *value, unsigned c) {
        const double s = std::clamp(value[c] / 255., 0., 1.);
        return (s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4)) * value[3] / 255.;
    };
    for (unsigned c = 0; c < 3; ++c)
    {
        sun.rgb[c] = linear(color, c);
        sun.enabled |= sun.rgb[c] > 0;
    }
    sun.origin = env.origin();
    // Sky ambient: same HDR precedence and transfer as the sun (retail lump 0x36 type-5 rows match
    // sRGB-to-linear(_ambient) * _ambient.w / 255). Absent or invalid ambient stays zero.
    double ambient[4]{};
    bool has_ambient = values("_ambientHDR", ambient, 4) && ambient[0] >= 0;
    if (!has_ambient)
        has_ambient = values("_ambient", ambient, 4);
    if (has_ambient && ambient[3] > 0 && ambient[3] <= 1e9)
        for (unsigned c = 0; c < 3; ++c)
            sun.ambient[c] = linear(ambient, c);
    return sun;
}
}
