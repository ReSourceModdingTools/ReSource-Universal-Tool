#pragma once
// Viewport-only sun/ambient preview derived from an imported Apex map's
// light_environment / env_exposure entities. Never edits the document.
#include "formats/map_document.hpp"
#include <array>
#include <string>
#include <vector>
namespace rsr::map
{
// Game exponential height fog as the S3 PS consume it (CBufCommonPerCamera c_fogParams, FogUnion
// k0..k4; asm6/486764948595626125:1078-1120). Per pixel, with ray length d=|P-eye|+k1.w and the
// ray's height span split at k4.x (bottom) / k4.y (top):
//   opticalDepth = k0.x*len_below + k0.y*len_above + len_band*avg(k0.x + k0.z*sat((z-k4.x)*k4.z))
//   opacity = (1-exp2(-opticalDepth))*k0.w
//   colour  = k1.rgb + k2.rgb*sat((dot(k3.xyz,ray)-k2.w)*k3.w)^2
// Key mapping (env_fog_controller / sky_camera): k0=(1/foghalfdistbottom, 1/foghalfdisttop,
// k0.y-k0.x, fogdensity), k1=(linear fogcolor*strength, -fogdistoffset), k2=(linear fogdircolor*
// strength, cos fogdirhalfangle), k3=(view fog direction, guarded 1/(1-cos)),
// k4=(fogzbottom, fogztop, 1/(top-bottom), 0). All zero = no fog.
struct NativeFogParams
{
    bool valid{};
    float k[5][4]{};
};
// Reads the fog keys of an env_fog_controller or sky_camera entity; invalid when fogenable is 0.
NativeFogParams native_fog_from_entity(const Entity &, double z = 0, double scale = 1);
NativeFogParams environment_sky_fog(const Entity &camera, const Entity &world, double scale);
// Linear radiance of a light key ("_light", "_ambient": "R G B brightness", the HDR variant first when not -1,
// brightness 200 when absent): sRGB to linear times brightness/255. False when the key is missing.
bool light_radiance(const Entity &e, const char *key, std::array<float, 3> &out, double &brightness);
// A fog_volume: inside its brushes the view takes the fog of the env_fog_controller it targets.
struct FogVolume
{
    std::vector<std::vector<std::array<double, 4>>> pieces; // convex, world space: outward normal, distance
    double priority{}, fade{};                              // seconds, the controller's minfadetime
    NativeFogParams fog;                                    // invalid: the controller turns fog off in here
};
struct ImportLighting
{
    bool valid{};
    Vec3 to_sun{-.45, -.65, 1};                                  // Normalized direction toward the sun.
    std::array<float, 3> sun{}, ambient_sky{}, ambient_ground{}; // Linear HDR.
    float exposure{1};
    Entity world_fog;
    NativeFogParams fog; // world fog (first enabled env_fog_controller); valid even without a sun
    double fog_fade{};                   // minfadetime of the world fog
    std::vector<FogVolume> fog_volumes; // highest priority first
    std::string summary;
};
// Fog at a view point: that of the first volume holding the eye, else the world fog.
const NativeFogParams &fog_at(const ImportLighting &, Vec3 eye);
// Fog of one moving view. Entering or leaving a volume blends over the longer of the 2 fade times, as the client does.
struct FogView
{
    bool started{};
    std::size_t in{}; // volume index + 1, 0 = world
    double since{}, fade{}, last_fade{};
    NativeFogParams from, now;
};
const NativeFogParams &view_fog(const ImportLighting &, Vec3 eye, double seconds, FogView &);
// Authored and imported light_environment entities share the same preview.
ImportLighting derive_import_lighting(const Document &);
}
