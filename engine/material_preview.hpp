#pragma once
// Shared GPU material preview (ReDesign, ReShader, RePort, ReSearch, thumbnails).
// Renders a real game material through ReBuild's native game-shader path: the material's own pixel
// shader (ModelMaterialBinding::bind_native), map::NativeVertexStages built from the map viewport shader
// source, map::NativeEngineState with the editor's default sun and sky, the map viewport sun shadow
// (MapViewportShadow) on the floor, HDR with 4x MSAA plus 2x supersampling and the editor's tonemap.
//
// Hibernation: nothing is created until a consumer calls material_preview_tick(). While no consumer is
// visible (ReBuild active immediately, any other module after an idle period) the service releases every
// GPU object, material library and package it owns, cancels its queued jobs, removes its per-frame hook and
// refuses new work until a consumer ticks again. Finished images stay in a small CPU cache.
#include "engine/model_material.hpp"
#include "engine/studio_render.hpp"
#include "engine/ui_thumbnails.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
struct ID3D11Device;
struct ID3D11DeviceContext;
namespace rsr
{
struct Package;
struct Asset;
struct ModelPreview;
enum class MaterialPreviewShape : std::uint8_t
{
    Sphere = 0,
    Cube = 1
};
// Authored material (ReDesign, ReShader): loose texture files drawn with the studio PBR surface shader on the same
// meshes, sun, sky, shadow, HDR, bloom and tonemap as game materials. Every stored mip is loaded (full resolution).
// In-memory images (edited slots) are preferred over the path of the same slot. They are immutable
// once handed over; a new image (new shared_ptr) is a new texture. Uploaded at full resolution with every mip.
struct MaterialPreviewSurface
{
    std::filesystem::path albedo, normal, gloss, specular, ao; // empty = slot not set
    std::shared_ptr<const ui::RgbaImage> albedo_image, normal_image, gloss_image, specular_image, ao_image,
        emissive_image; // albedo and emissive are colour (sRGB encoded); the rest are data
    float tint[3] = {1, 1, 1};
    float gloss_scale = 1.f;
    bool flat = false; // unlit: shows the albedo colour as authored
};
// Live view camera (radians). Zoom 1 frames the mesh's bounding sphere in the shorter side of the view.
struct MaterialPreviewOrbit
{
    float yaw = 0, pitch = .25f, zoom = 1, light = 0;
};
// Authored surface code (ReShader designer): Composed::preview_hlsl from rsr/shader_composer.hpp, drawn by
// engine/res/designer/rut_preview_surface.hlsl (studio meshes, sun, shadow, HDR, bloom, tonemap, model mode).
// The code declares resources only through RUT_TEXTURE2D(name, index), RUT_SAMPLER(name, index) and
// RUT_PARAM(type, name); their registers come from reflection, so indices never collide with the studio.
// constants: bytes of the RUT_PARAM block in declaration order with HLSL constant buffer packing (copied in
// place on every draw, zero padded). textures: index (RUT_TEXTURE2D index) -> in-memory image (sampled as
// stored) or file (DDS/VTF/PNG..., sRGB formats sampled through an sRGB view); images win over files.
// Compiled on the render thread through the shader compile cache; recompiled only when topology_hash or the
// code changes. value_hash identifies constant values (part of the preview key, no recompile).
struct MaterialPreviewProgram
{
    std::string hlsl;
    std::uint64_t topology_hash = 0, value_hash = 0;
    std::vector<std::uint8_t> constants;
    std::vector<std::pair<int, std::shared_ptr<const ui::RgbaImage>>> textures;
    std::vector<std::pair<int, std::filesystem::path>> texture_files;
};
// Another look for 1 material of what a request draws, as it would be once it is packed that way: every submesh with
// that material shows it, through the material's own shader. Slots and names that the shader doesn't read change nothing.
struct MaterialPreviewOverride
{
    struct Texture
    {
        unsigned slot = 0;                         // texture slot of the material
        std::filesystem::path file;                // its sRGB formats are sampled as sRGB, as the game does
        std::shared_ptr<const ui::RgbaImage> image; // wins over the file
        bool srgb = false;                         // the image is sRGB encoded
    };
    std::uint64_t material = 0;
    std::vector<Texture> textures;
    std::vector<MaterialParameterValue> parameters;
    unsigned cull = 0; // material_rasterizer_cull(); 0 keeps the material's own
};
struct MaterialPreviewRequest
{
    std::vector<std::filesystem::path> packages; // first package holds the material; the rest supply shared textures
    // Already open packages (ReSearch set); used instead of paths.
    std::shared_ptr<const std::vector<Package>> package_set;
    std::uint64_t guid = 0; // material asset GUID (sphere or cube)
    // Without a GUID: a VMT material of a VPK in the package set, by its exact asset name (TF|2 sources).
    std::string material_name;
    // Model instead of sphere/cube: LOD 0 drawn with each submesh's own material through the same native path.
    // Either an RMDL asset inside package_set (parsed on a worker) or an already parsed model.
    const Package *model_package = nullptr;
    const Asset *model_asset = nullptr;
    std::shared_ptr<const ModelPreview> model;
    // The skin (row of the model's skin table) its materials come from; a row the model doesn't have shows skin 0.
    unsigned skin = 0;
    // A camo pattern as SetCamo puts it on: every material that takes a camo shows it in the game's camo slot.
    // The image wins over the file; without either such a material keeps its own texture.
    std::shared_ptr<const ui::RgbaImage> camo;
    std::filesystem::path camo_file;
    // The pattern's texture has an sRGB format. The game's shader blends the stored values, so most patterns have none.
    bool camo_srgb = false;
    // The materials that show the pattern, by GUID, in place of the ones that take a camo: a camo mask that is still
    // being chosen. They show it where their shader reads its detail texture.
    std::vector<std::uint64_t> camo_materials;
    std::vector<MaterialPreviewOverride> overrides; // none: every material as the game has it
    MaterialPreviewShape shape = MaterialPreviewShape::Sphere;
    std::shared_ptr<const ui::RgbaImage> layer;
    std::shared_ptr<const MaterialPreviewSurface> surface; // authored textures instead of guid/layer
    std::shared_ptr<const MaterialPreviewProgram> program; // authored surface code; wins over surface/guid/layer
    bool full_mips = false;                                // load every mip regardless of side (live views always do)
    bool flat = false;                                     // unlit view of authored surface code (program)
    std::uint64_t layer_key = 0;
    int orbit = 0, lighting = 0;
    float aspect = 1.f;  // centre crop of the square render for wide studio views
    unsigned side = 256; // output size in pixels (square)
    bool transparent = false; // no floor or backdrop; alpha is the model's coverage
    // A studio_render::Style: the image comes from the studio renderer (product shot, transparent cutout with a drop
    // shadow) instead of the game-shader scene. 0 keeps the game-shader scene.
    unsigned studio = 0;
};
struct MaterialPreviewImage
{
    ui::RgbaImage image;      // RGBA8, display encoded
    std::string name, family; // material name and shader family
    std::string error;        // empty on success
    bool cancelled = false;   // hibernated or superseded; ask again later
};
// Real-time orbit viewport (render thread, inside an ImGui window). Draws the request at the cursor into a
// persistent HDR MSAA target sized to the item's device pixels and re-renders whenever the request, camera or
// size changes. Mouse: left-drag orbits, right-drag turns the sun, wheel zooms, double-click resets. Keys stay
// with the caller. transparent: no backdrop or floor (alpha from coverage) for pages that draw their own stage.
struct MaterialPreviewViewOptions
{
    bool transparent = false;
};
struct MaterialPreviewViewResult
{
    bool hovered = false, active = false, pending = false, ready = false;
    std::string error, name, family;
};
MaterialPreviewViewResult material_preview_view(const char *id, const MaterialPreviewRequest &, MaterialPreviewOrbit &,
                                                float width, float height,
                                                const MaterialPreviewViewOptions &options = {});
// Studio view of a model (or sphere and cube): straight-alpha images of 1 camera, 1 per style, for a page that
// composes them itself (cutouts, split views, wireframe overlays). Drawn again only when the request, camera, size
// or light rig changes; released with the other live views when it is no longer asked for. Wire and clay need no
// materials, so they are ready before the textured image.
struct MaterialPreviewStudio
{
    std::array<ImTextureRef, 3> images{}; // textured, wire, clay
    unsigned ready = 0;                   // studio_render::Style bits with an image
    bool pending = false;
    std::string error, name;
    unsigned untextured = 0;              // submeshes whose material was not found: drawn as clay
    std::string untextured_reason;
    studio_render::Projection projection; // model space to image pixels (attachments, bones)
    ImTextureRef image(studio_render::Style style) const
    {
        return images[style == studio_render::Textured ? 0 : style == studio_render::Wire ? 1 : 2];
    }
};
MaterialPreviewStudio material_preview_studio(const char *id, const MaterialPreviewRequest &,
                                              const studio_render::View &, unsigned width, unsigned height,
                                              unsigned styles);
// Render-thread consumers call this every frame they show previews. It wakes the service (lazily
// recreating resources) and keeps it awake. Without ticks the service hibernates.
void material_preview_tick();
// Nonblocking full-size result. Poll on the render thread while visible.
std::shared_ptr<const MaterialPreviewImage> material_preview_poll(const MaterialPreviewRequest &);
// Optional: true while a module that needs every resource is active (ReBuild); hibernates at once.
void material_preview_set_hibernate_predicate(bool (*predicate)());
// Releases everything now (GPU objects, libraries, packages, queued work) and removes the frame hook.
void material_preview_hibernate();
// Thumbnail for a request through U-THUMB (rendered on the render thread, uploaded as RGBA).
ui::ThumbResult material_preview_thumb(const MaterialPreviewRequest &, ui::ThumbSize size = ui::ThumbSize::Large);
// Thumbnail rendered for a displayed size in device pixels (rows, picker tiles, hover previews), so it is drawn 1:1:
// exactly that size up to the largest U-THUMB side, 64 px steps above it, in a texture kept while drawn. While another
// size renders, the last picture stands in (ready and pending both set). Render thread only.
ui::ThumbResult material_preview_thumb(const MaterialPreviewRequest &, unsigned pixels);
unsigned material_preview_thumb_side(unsigned pixels);
// Reason a material_preview_thumb of this request and size failed (empty while pending, ready or unknown).
std::string material_preview_failure(const MaterialPreviewRequest &, ui::ThumbSize size = ui::ThumbSize::Large);
std::string material_preview_failure(const MaterialPreviewRequest &, unsigned pixels);
ui::ThumbKey material_preview_key(const MaterialPreviewRequest &);
// Compile, include or texture error of request.program (render-thread state; empty while pending, after
// success, without a program, or while hibernated).
std::string material_preview_program_error(const MaterialPreviewRequest &);
// U-THUMB / texture inspector source: render(max_side) runs on a worker, waits for the render thread and
// returns an empty image when the service hibernates. Bumps material_preview_epoch() on cancellation.
ui::ThumbSource material_preview_source(const MaterialPreviewRequest &);
std::uint64_t material_preview_epoch();
// Synchronous render for tools and tests (render thread; pumps until done). Uses the given device and
// immediate context, or the thumbnail device when null.
MaterialPreviewImage material_preview_render_now(const MaterialPreviewRequest &, ID3D11Device *device = nullptr,
                                                 ID3D11DeviceContext *context = nullptr);
// Material assets of a package: {guid,name} pairs (for galleries and pickers).
std::vector<std::pair<std::uint64_t, std::string>> material_preview_list(const std::filesystem::path &package);
struct MaterialPreviewStats
{
    bool awake = false, hook_installed = false;
    std::uint64_t owned_vram = 0; // bytes of render targets, buffers and resolved material textures held
    unsigned packages = 0, bindings = 0, queued = 0, inflight = 0, cached_images = 0;
    std::uint64_t renders = 0, resolves = 0, pumps = 0, cancelled = 0, hibernations = 0;
    // Hook calls, pumps, renders, resolves or uploads while hibernated (must stay 0).
    std::uint64_t work_while_hibernated = 0;
};
MaterialPreviewStats material_preview_stats();
// Headless proof: renders, simulates ReBuild activation over frames and reports owned VRAM, process
// VRAM, worker activity and hook state. Returns the log text; throws on a violated rule.
// Benchmark over count real materials of packages[0]: latency, frame-budgeted throughput, peak VRAM.
std::string material_preview_benchmark(ID3D11Device *, ID3D11DeviceContext *,
                                       const std::vector<std::filesystem::path> &packages, unsigned count);
std::string material_preview_hibernation_proof(ID3D11Device *device, ID3D11DeviceContext *context,
                                               const MaterialPreviewRequest &sample);
}
