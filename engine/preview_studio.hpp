#pragma once
// The approved model preview look (material_preview's model mode): a dark radial studio backdrop, a floor that the
// model stands on (lit by the sun with the model's sun shadow, darkened by the model's sky occlusion and faded into
// the backdrop), the map viewport's editor default sun and sky, its bloom and its tonemap. One definition shared by
// every renderer that shows a model on that stage (material_preview.cpp, map_model_thumbnails.cpp).
#include "engine/map_native_shader.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace rsr::preview_studio
{
// Every image is rasterised at this multiple of its output edge and box-filtered after the tonemap.
inline constexpr unsigned supersample = 2;
// Sun shadow (MapViewportShadow) resolution and filter radius.
inline constexpr unsigned shadow_resolution = 2048, shadow_pcf_radius = 2;
// Map viewport bloom defaults (ViewEffects): on, strength .08, threshold 1.1, quarter resolution.
inline constexpr float bloom_strength = .08f, bloom_threshold = 1.1f;
inline constexpr unsigned bloom_divisor = 4;
inline constexpr float exposure = 1.f;
// Editor defaults when a map has no light entity (map viewport NativeFrame fallback): sun 3, sky .5.
inline constexpr float sun_color = map::kNativeDefaultSun, sky_color = map::kNativeDefaultSky;
inline constexpr std::array<float, 3> floor_albedo{.06f, .06f, .065f};
// The editor default sun direction is defined against the studio's reference camera yaw; model views turn it about
// the vertical axis with their own eye azimuth (thumbnail_view.hpp) so it keeps the same place relative to the camera.
inline constexpr double reference_yaw = 3.1966;
inline std::array<double, 3> to_sun(double eye_azimuth)
{
    const double l = std::sqrt(double(map::kNativeDefaultToSun[0]) * map::kNativeDefaultToSun[0] +
                               double(map::kNativeDefaultToSun[1]) * map::kNativeDefaultToSun[1] +
                               double(map::kNativeDefaultToSun[2]) * map::kNativeDefaultToSun[2]);
    const double x = map::kNativeDefaultToSun[0] / l, y = map::kNativeDefaultToSun[1] / l,
                 z = map::kNativeDefaultToSun[2] / l;
    const double turn = eye_azimuth - std::atan2(-std::cos(reference_yaw), -std::sin(reference_yaw)),
                 c = std::cos(turn), s = std::sin(turn);
    return {x * c - y * s, x * s + y * c, z};
}
// The stage of a model whose LOD 0 box spans `size` (x, y, z extents), placed with its footprint centred on the floor
// (z 0): radius = half the box diagonal (at least 1 unit), the sky occluder sphere above the floor, the shadow map's
// half extent (the shadow system accepts 64..16384 units).
struct Stage
{
    double radius = 1, height = 1, occluder_z = 0, occluder_r = 0, shadow_half_extent = 64;
};
inline Stage model_stage(double size_x, double size_y, double size_z)
{
    Stage s;
    s.radius = std::max(.5 * std::sqrt(size_x * size_x + size_y * size_y + size_z * size_z), 1.0);
    s.height = std::max(size_z, 1e-3);
    s.occluder_z = std::min(s.radius, s.height * .5);
    s.occluder_r = s.radius * .55;
    s.shadow_half_extent = std::clamp(s.radius * 2.2, 64.0, 16384.0);
    return s;
}

// HLSL shared by the stage's passes. Declares hdrSource t0, bloomSource t1 and linearClamp s0 for the post passes.
// studioFloor: the floor colour at a floor point (studio frame: floor z 0, +Z up), given the sun shadow there, the
// pixel's position on the raster (0-1) for the backdrop it fades into, the direction toward the sun, sun and sky
// colours, the occluder (xyz centre, w radius) and the floor albedo. studioFloorExtent: half size of the floor quad.
// studioComposite: tonemapped, display-encoded colour of output pixel `pixel`, averaging its s x s raster samples.
inline constexpr char hlsl[] = R"HLSL(
float3 studioBackdrop(float2 uv){float r=length((uv-float2(.5,.40))*float2(1,1.15));float k=saturate(r*1.25);
 k=k*k*(3-2*k);return lerp(float3(.060,.062,.068),float3(.016,.017,.020),k);}
float studioFloorExtent(float occluderRadius){return max(1200,occluderRadius*6);}
float3 studioFloor(float3 world,float shadow,float2 uv,float3 toSun,float3 sun,float3 sky,float4 occluder,
 float3 albedo){
 const float3 n=float3(0,0,1);const float ndl=saturate(dot(n,toSun));
 const float3 d=occluder.xyz-world;const float dist=max(length(d),1e-3);
 const float occ=saturate(occluder.w*occluder.w/(dist*dist)*saturate(dot(n,d/dist)));
 const float3 lit=albedo*(sun*ndl*shadow+sky*(1-occ));
 const float fade=smoothstep(occluder.w*1.4,occluder.w*5.0,length(world.xy-occluder.xy));
 return lerp(lit,studioBackdrop(uv),fade);}
Texture2D<float4> hdrSource:register(t0);Texture2D<float4> bloomSource:register(t1);
SamplerState linearClamp:register(s0);
float3 finite3(float3 s){uint3 u=asuint(s)&0x7fffffffu;return u>=0x7f800000u?0:s;}
float4 studioBright(float2 uv,float threshold){uint w,h;hdrSource.GetDimensions(w,h);float2 texel=1.0/float2(w,h);
 float3 c=0;
 [unroll]for(int y=-1;y<=1;y+=2)[unroll]for(int x=-1;x<=1;x+=2)
  c+=finite3(hdrSource.Sample(linearClamp,uv+float2(x,y)*texel).rgb)*.25;
 float luminance=dot(c,float3(.2126,.7152,.0722));
 return float4(c*max(luminance-threshold,0)/max(luminance,1e-5),1);}
float4 studioBlur(float2 uv,float2 d){float3 c=hdrSource.Sample(linearClamp,uv).rgb*.227027;
 c+=(hdrSource.Sample(linearClamp,uv+d*1.384615).rgb+hdrSource.Sample(linearClamp,uv-d*1.384615).rgb)*.316216;
 c+=(hdrSource.Sample(linearClamp,uv+d*3.230769).rgb+hdrSource.Sample(linearClamp,uv-d*3.230769).rgb)*.070270;
 return float4(c,1);}
float3 tonemap(float3 c){c=max(c,0);return saturate((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14));}
float3 studioComposite(int2 pixel,float2 uv,int s,float exposure,float bloomStrength){const int2 base=pixel*s;
 float3 t=0;const float3 bloom=finite3(bloomSource.Sample(linearClamp,uv).rgb)*bloomStrength;
 [loop]for(int y=0;y<s;++y)[loop]for(int x=0;x<s;++x)
  t+=tonemap(finite3(hdrSource.Load(int3(base+int2(x,y),0)).rgb)*exposure+bloom);
 return pow(t/float(s*s),1.0/2.2);}
)HLSL";
} // namespace rsr::preview_studio
