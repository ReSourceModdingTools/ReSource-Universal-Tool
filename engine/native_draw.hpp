#pragma once
// Shared game-shader drawing for editor images (thumbnails, scene and sky views, previews): every material range with
// an original Apex pixel shader (ModelMaterialBinding::native) is drawn with that PS, the generated game vertex stages
// (map::NativeVertexStages, VS-only tangent variant) and the engine bindings (map::NativeEngineState), in the map
// viewport's order: opaque ranges, the caller's opaque extras, the opaque scene depth copy for depthBuffer readers,
// then translucent ranges back to front. Reverse-Z depth (clear 0, GREATER_EQUAL). Ranges without a drawable game PS
// go to the caller's fallback at their place in that order.
#include "engine/map_native_shader.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rsr::native_draw
{
// Editor vertex record (map_viewport_source.hpp layout, 16 floats): position, colour (2 + gamma-encoded RGB when the
// source has vertex colour: the game VS COLOR input; 0 = white), selected (0), normal, uv, weights (x = colour alpha).
struct Vertex
{
    float position[3]{}, color[3]{}, selected = 0, normal[3]{}, uv[2]{}, weights[4]{1, 0, 0, 0};
};
static_assert(sizeof(Vertex) == 64);
// rgba8: source COLOR0 (R in the low byte), as ModelPreview stores it.
Vertex vertex(const float position[3], const float normal[3], const float uv[2], std::uint32_t rgba8);

// Camera of one draw, world space (Z up, Source units). view_projection is row-vector (clip = (world, 1) * M) with
// reverse-Z depth (near 1, far 0); perspective or orthographic. z_near/z_far: the perspective planes the depth was made
// from (NativeFrame::z_near/z_far); z_far <= z_near for orthographic.
struct Camera
{
    std::array<float, 16> view_projection{};
    std::array<float, 3> eye{};
    float z_near = 0, z_far = 0;
};
// Reverse-Z copy of a standard-depth (near 0, far 1) row-vector projection: depth' = w - depth.
std::array<float, 16> reverse_depth(const std::array<float, 16> &standard);
// Whether triangles that face the viewer in the game's convention (RMDL/BSP: clockwise under the editor camera) appear
// counter-clockwise on screen through this projection (its handedness, perspective or orthographic).
bool front_counter_clockwise(const std::array<float, 16> &view_projection);

struct Mesh
{
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertices, tangents, indices;
    std::uint32_t vertex_count = 0, index_count = 0; // indices null: a non-indexed triangle list (Range = vertices)
    std::size_t bytes = 0;
};
struct Range
{
    std::uint32_t first = 0, count = 0; // index range (triangle list)
    const ModelMaterialBinding *material = nullptr;
    bool mirrored = false; // the range's object transform mirrors (negative determinant): its winding is reversed
    double distance = 0;   // eye distance of the range (back-to-front translucent order)
    bool convex = false;   // closed convex surface: blended, it draws its far faces then its near faces
};
// The pass the draw renders into: colour and depth (reverse-Z, already cleared by the caller) and the depth texture's
// view (any sample count; null: depthBuffer readers get the engine's far placeholder).
struct Pass
{
    ID3D11RenderTargetView *color = nullptr;
    ID3D11DepthStencilView *depth = nullptr;
    ID3D11ShaderResourceView *depth_view = nullptr;
    unsigned width = 0, height = 0;
};
struct Hooks
{
    std::function<void()> after_opaque;                      // e.g. the floor; called between the opaque and
                                                             // translucent ranges (the pass is rebound afterwards)
    std::function<void(const Range &, bool translucent)> fallback; // a range without a drawable game PS
    bool draw_non_color = false; // depth-only / shadow-only ranges go to fallback instead of being skipped
};
struct Stats
{
    unsigned native = 0, fallback = 0, skipped = 0; // skipped: depth-only / shadow-only (never in a camera view)
    std::vector<std::string> fallback_materials;    // names (or "untextured") of ranges that went to fallback
};
// A material is drawn by its game PS.
bool drawable(const ModelMaterialBinding *material);
// A material belongs to the translucent pass (blended, additive, decal, or its PS reads the opaque scene depth).
bool translucent(const ModelMaterialBinding *material);

class Renderer
{
  public:
    explicit Renderer(ID3D11Device *device);
    ~Renderer();
    // Mesh from editor vertex records and a triangle list; tangents from the indexed geometry (native_vertex_tangents).
    // dynamic: vertices and tangents can be rewritten with update (posed meshes).
    Mesh make_mesh(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices, bool dynamic = false) const;
    void update(ID3D11DeviceContext *context, Mesh &mesh, std::span<const Vertex> vertices,
                std::span<const std::uint32_t> indices) const;
    // Starts compiling the game stages of every drawable range; true when all are ready to draw.
    bool ready(std::span<const Range> ranges);
    // Draws every range (see the file comment). Leaves the pass bound; the caller restores its own pipeline state.
    Stats draw(ID3D11DeviceContext *context, const map::NativeFrame &frame, const Camera &camera, const Mesh &mesh,
               std::span<const Range> ranges, const Pass &pass, const Hooks &hooks = {});
    map::NativeEngineState &engine();
    map::NativeVertexStages &stages();
    const std::string &last_error() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
