#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Studio renderer: a product-shot look for any model, shared by every module. An orthographic camera fitted to the
// model's own points, softbox reflections widened by roughness, cool ambient, a warm rim, emissive, normal, gloss,
// specular and occlusion maps, the ACES curve, and a transparent cutout with a soft drop shadow. Textured, wireframe
// and clay images come from 1 camera, so they line up pixel for pixel. Game materials are read through
// ModelMaterialBinding at full resolution. Every light, colour and size is data: engine/res/studio_rig.json (read
// again when it changes). Render thread only; nothing runs unless draw() is called.
#include <array>
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <wrl/client.h>

namespace rsr
{
struct ModelMaterialBinding;
}
namespace rsr::studio_render
{
enum Style : unsigned
{
    Textured = 1,
    Wire = 2, // white lines, alpha is the line coverage: tint it when it is drawn
    Clay = 4
};
struct Light
{
    std::array<float, 3> direction{}; // view space: x right, y up, z toward the viewer
    float from = 0, to = 1;           // smoothstep edges on dot(reflection, direction)
    std::array<float, 3> radiance{};  // colour times intensity
};
struct Rig
{
    double yaw = 0, pitch = 0, fill = 1;
    unsigned supersample = 1, samples = 1;
    std::vector<Light> lights;
    std::array<float, 3> ambient{};
    float ambient_base = 0, ambient_vertical = 0;
    float edge_sharp = 0, edge_rough = 0, gloss_to_roughness = 1, diffuse_environment = 1, diffuse_base = 0, gain = 1,
          emissive = 1, default_gloss = 0, default_specular = 0;
    std::vector<std::string> occlusion_textures; // game shader texture names that hold ambient occlusion
    float wire_width = 1;
    std::array<float, 3> clay_color{}, clay_line_color{}, clay_key_direction{};
    float clay_line_mix = 0, clay_line_width = 1, clay_ambient = 0, clay_key = 0, clay_gamma = 1;
    std::array<float, 2> shadow_offset{}; // fractions of the image height, +y down
    float shadow_blur = 0, shadow_opacity = 0;
    std::array<float, 3> shadow_color{};
    std::array<float, 3> bone_color{}, joint_color{};
    float bone_width = 1, joint_radius = 1;
    std::uint64_t revision = 0; // changes with the file
};
// The current rig. Throws when the file is missing or wrong, naming the member.
std::shared_ptr<const Rig> rig();

struct View
{
    double yaw = 0, pitch = 0, zoom = 1; // offsets from the rig's view; zoom 1 fits the model
    double light = 0;                    // turns the rig's lights about the vertical of the view
};
// Orthographic projection of model space onto an image.
struct Projection
{
    std::array<double, 3> centre{}, right{1, 0, 0}, up{0, 0, 1}, toward{0, -1, 0};
    double scale = 1, middle_x = 0, middle_y = 0; // pixels per unit; view-space point drawn at the image anchor
    double anchor_x = 0, anchor_y = 0, radius = 1;
    double light = 0; // View::light
    unsigned width = 0, height = 0;
    std::array<float, 2> pixel(const std::array<float, 3> &point) const;
};
// Fits every point (x,y,z triples) into the image, leaving room for the drop shadow. The side view follows the long
// side of the model's own footprint.
Projection fit(std::span<const float> points, const Rig &, const View &, unsigned width, unsigned height);

// Loose textures of a material that has no game material yet: null maps are not set.
struct Surface
{
    ID3D11ShaderResourceView *albedo = nullptr, *normal = nullptr, *gloss = nullptr, *specular = nullptr,
                             *occlusion = nullptr, *emissive = nullptr;
    std::array<float, 3> tint{1, 1, 1};
    float gloss_scale = 1;
    bool flat = false; // unlit: the albedo colour as authored
};
struct Range
{
    unsigned first = 0, count = 0;
    const ModelMaterialBinding *material = nullptr; // null with no surface: drawn as clay without lines
    const Surface *surface = nullptr;
};
// Triangle list without an index buffer: float3 position, float3 normal and float2 uv at the given byte offsets.
struct Geometry
{
    ID3D11Buffer *vertices = nullptr;
    unsigned stride = 0, position = 0, normal = 0, uv = 0;
};
// Display-encoded RGBA8 with straight alpha (what ImGui blends).
struct Image
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    unsigned width = 0, height = 0;
    std::uint64_t bytes() const { return std::uint64_t(width) * height * 4; }
};
class Renderer
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    explicit Renderer(ID3D11Device *);
    ~Renderer();
    // Draws 1 style into the image (created or resized to the projection's size). The caller restores its own
    // render targets, viewport and shaders.
    void draw(ID3D11DeviceContext *, const Rig &, const Projection &, const Geometry &, std::span<const Range>, Style,
              Image &);
    std::uint64_t bytes() const; // shared raster targets
};
}
