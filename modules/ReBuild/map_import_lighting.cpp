#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "modules/ReBuild/map_import_lighting.hpp"
#include "formats/settings.hpp"
#include "modules/ReBuild/map_water_preview.hpp"
#include <map>
#include <set>
#include <string_view>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <locale>
namespace rsr::map
{
namespace
{
bool numbers(const std::string &text, double *out, int count)
{
    if (text.empty())
        return false;
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    for (int i = 0; i < count; ++i)
        if (!(in >> out[i]) || !std::isfinite(out[i]))
            return false;
    return true;
}
float to_linear(double c)
{
    c = std::clamp(c / 255., 0., 1.);
    return float(c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4));
}
// "_light"/"_ambient": "R G B brightness"; HDR variants override when not -1.
bool light_value(const Entity &e, const char *key, std::array<float, 3> &out, double &brightness)
{
    double v[4]{};
    std::string hdr = e.property(std::string(key) + "HDR");
    if (!(numbers(hdr, v, 4) && v[0] >= 0) && !numbers(e.property(key), v, 4))
    {
        if (!numbers(e.property(key), v, 3))
            return false;
        v[3] = 200;
    }
    brightness = std::max(0., v[3]);
    const float scale = float(brightness / 255.);
    out = {to_linear(v[0]) * scale, to_linear(v[1]) * scale, to_linear(v[2]) * scale};
    return true;
}
}
bool light_radiance(const Entity &e, const char *key, std::array<float, 3> &out, double &brightness)
{
    return light_value(e, key, out, brightness);
}
#include "map_environment_fog.inl"
// Classname without the copy Entity::property makes (whole-document scans run on every viewport build).
static const std::string &classname_of(const Entity &e)
{
    static const std::string none;
    for (const auto &p : e.properties)
        if (p.first == "classname")
            return p.second;
    return none;
}
// World planes of a fog_volume: its editable brushes, or the local planes an imported or compiled one carries.
static std::vector<std::vector<std::array<double, 4>>> fog_volume_pieces(const Entity &e)
{
    std::vector<std::vector<std::array<double, 4>>> out;
    for (const auto &b : e.brushes)
    {
        auto &piece = out.emplace_back();
        for (const auto &f : b.faces)
        {
            const auto n = normalized(cross(f.points[2] - f.points[0], f.points[1] - f.points[0]));
            piece.push_back({n.x, n.y, n.z, dot(n, f.points[0])});
        }
    }
    if (!out.empty())
        return out;
    constexpr std::string_view prefix = "*trigger_brush_";
    std::map<std::string, std::vector<std::array<double, 4>>> groups;
    const auto at = e.origin();
    for (const auto &[key, value] : e.properties)
    {
        const auto plane = key.find("_plane_");
        double v[4]{};
        if (key.starts_with(prefix) && plane != key.npos && numbers(value, v, 4))
            groups[key.substr(prefix.size(), plane - prefix.size())].push_back(
                {v[0], v[1], v[2], v[3] + v[0] * at.x + v[1] * at.y + v[2] * at.z});
    }
    for (auto &[_, piece] : groups)
        out.push_back(std::move(piece));
    return out;
}
static std::size_t fog_volume_at(const ImportLighting &light, Vec3 eye)
{
    for (std::size_t i = 0; i < light.fog_volumes.size(); ++i)
        for (const auto &piece : light.fog_volumes[i].pieces)
            if (!piece.empty() && std::all_of(piece.begin(), piece.end(), [&](const auto &p) {
                    return p[0] * eye.x + p[1] * eye.y + p[2] * eye.z <= p[3];
                }))
                return i + 1;
    return 0;
}
const NativeFogParams &fog_at(const ImportLighting &light, Vec3 eye)
{
    const auto in = fog_volume_at(light, eye);
    return in ? light.fog_volumes[in - 1].fog : light.fog;
}
const NativeFogParams &view_fog(const ImportLighting &light, Vec3 eye, double seconds, FogView &view)
{
    const auto in = fog_volume_at(light, eye);
    const auto &to = in ? light.fog_volumes[in - 1].fog : light.fog;
    const double fade = in ? light.fog_volumes[in - 1].fade : light.fog_fade;
    if (!view.started)
    {
        view = {};
        view.started = true;
        view.in = in;
    }
    else if (in != view.in)
    {
        view.from = view.now;
        view.in = in;
        view.since = seconds;
        view.fade = std::max(view.last_fade, fade);
    }
    view.last_fade = fade;
    const double t = view.fade > 0 ? std::clamp((seconds - view.since) / view.fade, 0., 1.) : 1.;
    if (t >= 1 || (!view.from.valid && !to.valid))
    {
        view.fade = 0;
        return view.now = to;
    }
    // Fog that is off has no colour or height of its own: only the density of the other one moves.
    auto a = view.from.valid ? view.from : to, b = to.valid ? to : view.from;
    if (!view.from.valid)
        a.k[0][3] = 0;
    if (!to.valid)
        b.k[0][3] = 0;
    view.now.valid = true;
    for (int r = 0; r < 5; ++r)
        for (int c = 0; c < 4; ++c)
            view.now.k[r][c] = float(a.k[r][c] + (b.k[r][c] - a.k[r][c]) * t);
    // Derived terms follow the blended values (see NativeFogParams).
    auto &k = view.now.k;
    k[0][2] = k[0][1] - k[0][0];
    k[3][3] = k[2][3] < .9999f ? 1.f / (1.f - k[2][3]) : 0.f;
    k[4][2] = k[4][1] > k[4][0] ? 1.f / (k[4][1] - k[4][0]) : 0.f;
    return view.now;
}
ImportLighting derive_import_lighting(const Document &d)
{
    ImportLighting r;
    { // Map-data water detection for the viewport water preview (worldspawn sets from the importer, water_body oceans).
        // Unmarked projects can still contain editable preview grids.
        const bool bsp_only =
            !d.entities.empty() && d.entities.front().property("_resource_import_water_source") == "bsp";
        std::string oceans;
        if (!bsp_only)
            for (const auto &e : d.entities)
                if (classname_of(e) == "water_body")
                {
                    const auto m = e.property("material");
                    if (!m.empty())
                        oceans += (oceans.empty() ? "" : ";") + m;
                }
        const auto world =
            d.entities.empty() ? std::string() : d.entities.front().property("_resource_import_water_materials");
        const auto sheets =
            d.entities.empty() ? std::string() : d.entities.front().property("_resource_import_water_sheets");
        map_water_set_detected(world, sheets, oceans, bsp_only);
    }
    if (d.entities.empty())
        return r;
    const auto profile = d.entities.front().property("_resource_import_profile");
    if (!profile.empty() && profile != "apex-s3-render-recovery")
        return r;
    const Entity *env = nullptr;
    const Entity *exposure = nullptr;
    for (const auto &e : d.entities)
    {
        const auto &c = classname_of(e);
        if (c == "light_environment" && !env)
            env = &e;
        else if (c == "env_exposure" && !exposure)
            exposure = &e;
    }
    // World fog: the first enabled env_fog_controller that no fog_volume targets (volume fogs apply only inside
    // their brush); any enabled controller when every one is a volume target.
    {
        std::set<std::string> volume_fogs;
        for (const auto &e : d.entities)
            if (classname_of(e) == "fog_volume")
                for (const char *key : {"target", "fogname", "FogName"})
                {
                    const auto t = e.property(key);
                    if (!t.empty())
                        volume_fogs.insert(t);
                }
        // A disabled world controller means no world fog: volume controllers never stand in for it.
        const auto targeted = [&](const Entity &e) { return volume_fogs.count(e.property("targetname")) != 0; };
        const bool has_world = std::any_of(d.entities.begin(), d.entities.end(), [&](const Entity &e) {
            return classname_of(e) == "env_fog_controller" && !targeted(e);
        });
        for (const auto &e : d.entities)
            if (classname_of(e) == "env_fog_controller" && (!has_world || !targeted(e)))
            {
                r.fog = native_fog_from_entity(e);
                if (r.fog.valid || r.world_fog.properties.empty())
                    r.world_fog = e;
                if (r.fog.valid)
                    break;
            }
        const auto fade = [](const Entity &e) {
            double v{};
            return numbers(e.property("minfadetime"), &v, 1) ? std::max(0., v) : 0.;
        };
        r.fog_fade = fade(r.world_fog);
        for (const auto &e : d.entities)
        {
            if (classname_of(e) != "fog_volume")
                continue;
            std::string target;
            for (const char *key : {"target", "fogname", "FogName"})
                if (target.empty())
                    target = e.property(key);
            const auto controller = std::find_if(d.entities.begin(), d.entities.end(), [&](const Entity &c) {
                return !target.empty() && classname_of(c) == "env_fog_controller" && c.property("targetname") == target;
            });
            if (controller == d.entities.end())
                continue;
            FogVolume v;
            v.pieces = fog_volume_pieces(e);
            if (v.pieces.empty())
                continue;
            numbers(e.property("priority"), &v.priority, 1);
            v.fade = fade(*controller);
            v.fog = native_fog_from_entity(*controller);
            r.fog_volumes.push_back(std::move(v));
        }
        std::stable_sort(r.fog_volumes.begin(), r.fog_volumes.end(),
                         [](const FogVolume &a, const FogVolume &b) { return a.priority > b.priority; });
    }
    if (rsr::env_setting("RSR_LIGHT_DEBUG"))
        std::fprintf(stderr, "[maplight] entities=%zu env=%d fog=%d\n", d.entities.size(), env ? 1 : 0,
                     r.fog.valid ? 1 : 0);
    if (!env)
        return r;
    // Respawn/Source angles: forward=(cp*cy,cp*sy,-sp) is the light travel
    // direction (Habitat matches LevelInfo 0x7B sun vector). A lone "pitch"
    // key uses Hammer's sign (negative = downward).
    double a[3]{};
    double pitch{}, yaw{};
    if (numbers(env->property("angles"), a, 3))
    {
        pitch = a[0];
        yaw = a[1];
    }
    else if (numbers(env->property("pitch"), a, 1))
    {
        pitch = -a[0];
    }
    else
        return r;
    constexpr double rad = 3.14159265358979323846 / 180.;
    const double cp = std::cos(pitch * rad), sp = std::sin(pitch * rad), cy = std::cos(yaw * rad),
                 sy = std::sin(yaw * rad);
    Vec3 to_sun{-cp * cy, -cp * sy, sp};
    const double len = std::sqrt(to_sun.x * to_sun.x + to_sun.y * to_sun.y + to_sun.z * to_sun.z);
    if (!(len > 1e-6))
        return r;
    to_sun = to_sun * (1 / len);
    double sun_brightness = 0, ambient_brightness = 0;
    if (!light_value(*env, "_light", r.sun, sun_brightness))
    {
        r.sun = {1.2f, 1.15f, 1.05f};
        sun_brightness = 300;
    }
    if (!light_value(*env, "_ambient", r.ambient_sky, ambient_brightness))
    {
        r.ambient_sky = {.25f, .3f, .38f};
        ambient_brightness = 100;
    }
    // Hemisphere ambient: sky colour above, darker ground term plus a small
    // sun bounce so downward faces are not pitch black.
    for (int i = 0; i < 3; ++i)
    {
        r.ambient_sky[i] *= .8f;
        r.ambient_ground[i] = r.ambient_sky[i] * .35f + r.sun[i] * .06f;
    }
    if (exposure)
    {
        double s[1]{};
        if (numbers(exposure->property("scale"), s, 1) && s[0] > 0)
            r.exposure = float(std::clamp(s[0], .05, 16.));
    }
    // Respawn auto-exposure (env_exposure auto_min/max) lands bright white sand
    // near mid-grey; the viewport has no adaptation, so apply a fixed key.
    r.exposure *= .6f;
    r.to_sun = to_sun;
    r.valid = true;
    char text[256];
    std::snprintf(text, sizeof text, "light_environment: sun dir %.3f %.3f %.3f, brightness %.0f, ambient %.0f",
                  to_sun.x, to_sun.y, to_sun.z, sun_brightness, ambient_brightness);
    r.summary = text;
    if (rsr::env_setting("RSR_LIGHT_DEBUG"))
        std::fprintf(stderr, "[maplight] %s\n", text);
    return r;
}
}
