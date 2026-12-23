#pragma once
// Original GPU-only local studio sunlight shadows; no compiler/engine changes.
#include "formats/map_document.hpp"
#include "engine/model_material.hpp"
#include "engine/map_native_shader.hpp"
#include <cmath>
#include <vector>
#include <memory>
#include <span>
namespace rsr
{
struct MapViewportShadowRange
{
    std::uint32_t first{}, count{};         // Page-local, in index units when the page is indexed.
    std::uint32_t page{};                   // Index into the caller's MapViewportShadowPage list.
    const ModelMaterialBinding *material{}; // Valid for this synchronous UI call.
    map::Vec3 minimum{}, maximum{};
    bool has_bounds{}; // Optional world AABB; missing bounds conservatively cast.
};
struct MapViewportShadowRequest
{
    map::Vec3 center{}, drag{};
    double half_extent{2048};
    map::Vec3 light{-.45, -.65, 1}; // Direction toward the sun (need not be normalized).
    std::uint64_t geometry_stamp{}, material_stamp{}, frame_serial{};
    unsigned resolution{1024}, update_hz{30}, pcf_radius{1};
    unsigned vertex_stride{48}; // First48B preserve position/selection/UV layout.
    // Camera-only updates may reuse the previous correctly projected map.
    // Geometry/material/selected-drag changes always update immediately.
    bool force_update{};
};
// One borrowed GPU page of the caller's world stream: vertices plus an optional R32_UINT index
// stream addressing them. count is the page's index count (indexed) or vertex count (not indexed).
struct MapViewportShadowPage
{
    ID3D11Buffer *vertices{};
    ID3D11Buffer *indices{};
    std::uint32_t count{};
};
struct MapViewportShadowStatus
{
    bool ready{}, cache_hit{}, deferred{};
    unsigned resolution{1024};
    std::size_t draw_calls{}, transparent_skipped{};
    std::size_t casters_culled{};
    std::uint64_t passes{};
};
class MapViewportShadow
{
  public:
    explicit MapViewportShadow(ID3D11Device *);
    ~MapViewportShadow();
    // Uses caller's immutable-for-this-call vertex buffer, request.vertex_stride (default48), position0,
    // selection scalar24 and UV40. Only the supplied solid triangle ranges cast.
    // Modifies the immediate-context pipeline: caller must restore its complete
    // render setup afterwards. No CPU triangle traversal or readback.
    bool update(std::span<const MapViewportShadowPage>, std::span<const MapViewportShadowRange>,
                const MapViewportShadowRequest &, std::string &error);
    // Single non-indexed vertex buffer: one page.
    bool update(ID3D11Buffer *vertices, std::uint32_t vertex_count, std::span<const MapViewportShadowRange> ranges,
                const MapViewportShadowRequest &request, std::string &error)
    {
        const MapViewportShadowPage page{vertices, nullptr, vertex_count};
        return update(std::span<const MapViewportShadowPage>(&page, 1), ranges, request, error);
    }
    // Bind b5/t5/s2 after update and before main surface rendering. Failure,
    // disabled or stale requests bind an enabled0 receiver (fully lit fallback).
    void bind_receiver(bool enabled = true);
    const MapViewportShadowStatus &status() const;
    ID3D11ShaderResourceView *texture() const;
    // Append to the main pixel program. Multiply ONLY the studio key term by
    // viewport_shadow(world, normal); ambient/fill/point/baked light stay separate.
    static std::string_view receiver_hlsl();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
void test_map_viewport_shadow(ID3D11Device *);

// Retail cascaded sun shadows for the game pixel shaders (CSMConstants_t / CSMDepthAtlasTexture, see
// map::NativeSunShadows). Three square cascades share one light basis and depth range; they live side
// by side in one persistent R32 depth atlas (3R x R). Cascades are centred on the eye (snapped to their
// texels), so turning the camera never redraws them; a cascade redraws only when the eye leaves the
// inner quarter of its extent or the caster stamp changes, and then only its own atlas rect is cleared
// and drawn (viewport-scissored). Render-thread only; the caller restores its pipeline afterwards.
struct SunCascadeRequest
{
    map::Vec3 eye{};
    map::Vec3 to_sun{0, 0, 1};    // direction towards the sun
    std::uint64_t caster_stamp{}; // changes whenever any caster's geometry, transform or material changes
    unsigned resolution{2048};    // per cascade
    double half_extent[3]{1536, 6144, 24576};
    map::Vec3 caster_center{}; // bounding sphere of every shadow caster: sets the shared depth range along the sun axis
    double caster_radius{};
    // Casters that changed shape since the last plan: a cascade they reach redraws once they moved by one of its texels.
    struct Mover
    {
        map::Vec3 center{};
        double radius{}, step{};
    };
    std::span<const Mover> movers;
};
struct SunCascade
{
    unsigned index{};
    map::Vec3 axis_x{}, axis_y{}, axis_z{};       // light basis (axis_z points away from the sun)
    double center_x{}, center_y{}, half_extent{}; // light-space square covered (dot(world,axis_x/y))
    float world_to_clip[3][4]{};                  // rows: clip x,y in [-1,1], depth in [0,1]
    // Conservative caster test for a world sphere / AABB centre+radius.
    bool overlaps(map::Vec3 center, double radius) const
    {
        const double x = map::dot(center, axis_x) - center_x, y = map::dot(center, axis_y) - center_y;
        return std::abs(x) <= half_extent + radius && std::abs(y) <= half_extent + radius;
    }
};
struct SunCascadeStats
{
    std::uint64_t renders[3]{};
    double last_render_ms{};
};
class MapSunCascades
{
  public:
    explicit MapSunCascades(ID3D11Device *);
    ~MapSunCascades();
    // Commits this frame's cascade placement and returns the cascades that must be (re)drawn now.
    // Fills `out` (atlas + CSMConstants_t for request.eye) once every cascade has been drawn.
    std::vector<SunCascade> plan(const SunCascadeRequest &request, map::NativeSunShadows &out);
    // Targets cascade c: atlas rect viewport, rect cleared to far depth, caster raster/depth state,
    // VS b5 = world_to_clip, null-material alpha state. Unbinds the atlas from PS t43 first.
    void begin(const SunCascade &c);
    // Solid world triangles (same vertex layout/ranges as MapViewportShadow::update).
    void draw_world(std::span<const MapViewportShadowPage> pages, unsigned stride,
                    std::span<const MapViewportShadowRange> ranges, const SunCascade &c);
    // Binds the instanced caster VS/layout: slot 0 = model vertices (POSITION at 0, TEXCOORD2 uv at
    // byte 40, `stride` bytes), slot 1 = instances (3 float4 object-to-world rows, 64-byte stride).
    // The caller binds buffers, the material (bind_map slot 4, or null for opaque) and draws.
    void bind_instanced(unsigned stride);
    // Instanced caster face culling: the material's mode, with the winding flipped for mirrored instances.
    void set_cull(D3D11_CULL_MODE mode, bool mirrored);
    // Material for alpha-tested casters (null = opaque).
    void bind_material(const ModelMaterialBinding *material);
    void end();
    // Forget every cascade (device/map change).
    void reset();
    const SunCascadeStats &stats() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
