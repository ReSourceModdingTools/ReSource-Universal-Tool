#pragma once
#include "formats/model_preview.hpp"
#include <optional>
#include <span>
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
namespace rsr::map
{
struct ModelThumbnailResult
{
    ID3D11ShaderResourceView *image{}; // borrowed until next request/reset
    bool deferred{};
    std::string blocker;
    bool complete{};  // final image: every material resident (or none to load)
    std::string pose; // which pose was drawn, and why the reference pose was not used
    // Texture quality actually bound for the drawn image (LOD 0 geometry, each material texture's bound top-mip size
    // against its full resolution), or what is still being waited for. Never empty once an image is returned.
    std::string quality;
    // Model space (Source units, the drawn pose) to the image: clip = (x, y, z, 1) * camera (row vectors), image x and
    // y in -1..1 with +y up. Set with the image unless a palette skins it, so callers can draw the model's own bounds on it.
    std::optional<std::array<float, 16>> camera;
};
// reference: the bind (A) pose stood upright by the root from its own sequence data before framing
// (model_reference_pose); the stored bind pose when it has none.
// as_given: the caller's geometry as passed (e.g. a selected body). With a
// skinning palette (one 3x4 matrix per model bone, AnimationPose::skinning) the
// model's own vertex influences skin it on the GPU in the shared vertex shader;
// a new palette re-renders without re-preparing the geometry. Such thumbnails
// are never written to the disk cache. reference ignores skinning.
enum class ModelThumbnailPose
{
    reference,
    as_given
};
// UI-thread only, same hardware device. Geometry preparation (posing, framing,
// content hash, disk-cache lookup) runs on background workers; at most one GPU
// render or upload per UI frame. Default-body LOD0 is drawn with the model's
// own materials through the shared model-material shader (model_material.hpp),
// requested from the map asset worker like viewport props. Nothing is shown until every material is settled
// with every texture at its full-resolution top mip (no partial or lower-mip image is ever drawn or cached).
// Camera: the view that shows the most of the model's own box (thumbnail_view::showing), framed tightly on the
// projected geometry, in the light of the preview studio. The background is transparent (straight alpha): the caller
// draws the panel, card or tile behind it. Fully textured renders are cached on disk
// (<RUT root>/cache/thumbnails) by model path, content hash and renderer version.
// elevation_extent > 0 replaces that camera with a true-scale front elevation: orthographic, the model seen from its
// own forward (+X) with +Z up, the square raster covering elevation_extent model units each way, the drawn geometry's
// lowest point on the bottom edge and its bounds centre on the vertical centre line. Every caller passing the same
// extent draws to 1 common scale (raster pixels / extent per unit), so 2D outlines given in model units (a hull box
// standing on the same floor, centred) overlay it in the same projection. Kept apart from the default view of the
// same model.
// pixels: the edge, in device pixels, the image is shown at (the picker tile or hover preview edge times the display
// scale). The model is drawn at twice that edge with multisampling and box-filtered down to exactly it, so the UI
// draws the image 1:1 (the ImGui sampler reads only mip 0). 0: model_thumbnail_pixels. Each edge is its own image.
// No image is returned until it is final: LOD 0 with every material settled and every texture bound at its full
// resolution top mip (streamed mips are requested at full size and waited for); until then image is null and
// deferred is true (show a placeholder). quality records what was bound.
ModelThumbnailResult map_model_thumbnail(ID3D11Device *, const std::shared_ptr<const ModelPreview> &,
                                         std::uint64_t catalog_revision, std::uint64_t ui_frame,
                                         ModelThumbnailPose pose = ModelThumbnailPose::reference,
                                         std::shared_ptr<const std::vector<PreviewMatrix>> skinning = {},
                                         const std::string &identity = {}, double elevation_extent = 0,
                                         unsigned pixels = 0);
// Edge in device pixels of thumbnails whose caller passes no display size, and of scene thumbnails.
inline constexpr unsigned model_thumbnail_pixels = 256;
// The display (sRGB, 0-1) colour scene thumbnails are rendered on, for callers that frame a thumbnail or stand in for a
// missing one on the same ground.
inline constexpr std::array<float, 3> model_thumbnail_background{.055f, .071f, .086f};
// The finished render saved under a source identity (map_model_thumbnail's identity argument), available without
// decoding the model. An identity that names a file on disk is keyed on that file's size and last write too, so an
// edited file never shows its old render. Null when none is stored or while it is still being read.
ID3D11ShaderResourceView *map_model_thumbnail_stored(ID3D11Device *, const std::string &identity,
                                                     std::uint64_t ui_frame);
// A rig that no loaded sequence places lies in its bind frame (Y up), and an action can place it leaning.
// upright: stood up, for a picture of the model.
// as_stored: left so, for a model placed in a map: the game does not stand it up either.
enum class UnplacedRig
{
    upright,
    as_stored
};
// The model's reference pose: the bind (A) pose with the whole mesh carried rigidly by the root bone's frame-0
// transform from its single-frame or first absolute sequence (root pose world x root inverse bind), which stands
// bone-frame models upright; without such a sequence the box in the model's header tells how it stands. No limb is
// posed. Null with the reason in note when the stored bind pose stays.
// Shared by every model thumbnail renderer and placement preview.
std::shared_ptr<const ModelPreview> model_reference_pose(const std::vector<Package> &, const Package &owner,
                                                         const Asset &mdl, const ModelPreview &, std::string &note,
                                                         UnplacedRig unplaced = UnplacedRig::upright);
// The same reference pose for a studio model (MDL), from the sequences stored in the file itself. palette receives 1
// skinning matrix per bone (bone markers and attachments follow the drawn mesh with it).
std::shared_ptr<const ModelPreview> studio_reference_pose(std::span<const std::uint8_t> mdl, const ModelPreview &,
                                                          std::string &note,
                                                          std::vector<PreviewMatrix> *palette = nullptr);
// The same root transform as a skinning matrix (Source 3x4 row-major): a palette with it on every bone draws the
// reference pose on the GPU while the rig stays in bind space for sequences (scene_view's bind pose).
std::optional<PreviewMatrix> model_reference_root(std::span<const Package>, const Package &owner, const Asset &mdl,
                                                  const ModelPreview &, std::string &note);
// A composed scene seen from inside (a 3D sky from its sky_camera): every part drawn through the same shared
// model-material shader, materials and GPU budget as map_model_thumbnail, eye at the scene origin, level with the
// horizon. Source space (+Z up). A part's model-space vertex v lies at origin + scale * (axes[0]*v.x + axes[1]*v.y +
// axes[2]*v.z) (axes: images of the model's X, Y, Z).
struct ThumbnailScenePart
{
    std::shared_ptr<const ModelPreview> model;
    std::array<double, 3> origin{};
    std::array<std::array<double, 3>, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    double scale = 1;
    // The package the model was decoded from when it is outside the loaded catalog (map_assets_model_package):
    // its materials come from that package. Empty: the loaded catalog's materials.
    std::filesystem::path package;
};
struct ThumbnailSceneParts
{
    std::vector<ThumbnailScenePart> parts;
    bool waiting{};       // models still decoding: ask again next frame
    bool complete{true};  // every part resolved; an incomplete scene is drawn but never written to the disk cache
    std::string blocker;  // no part can be drawn
};
struct ThumbnailSceneView
{
    // Default look direction and the scene's up axis. The view turns about up toward the direction holding the
    // most non-enclosing content (parts whose bounds contain the eye, e.g. a sky dome, are seen everywhere);
    // forward is kept when nothing else is there.
    std::array<double, 3> forward{1, 0, 0}, up{0, 0, 1};
    // Optional key light: unit direction toward the light in scene space and linear colour hues (max channel 1).
    bool sun{}, ambient{};
    std::array<double, 3> to_sun{0, 0, 1};
    std::array<float, 3> sun_hue{1, 1, 1}, ambient_hue{1, 1, 1};
    // Game-shader light: linear radiance of the sun and the sky ambient as the map viewport feeds NativeFrame
    // (light_environment _light/_ambient); radiance false: the editor default light tinted by the hues above.
    bool radiance{};
    std::array<float, 3> sun_radiance{}, ambient_radiance{};
    // Exponential height fog in scene space (NativeFrame::fog k0..k4, map_import_lighting.hpp); fog false: none.
    bool fog{};
    std::array<std::array<float, 4>, 5> fog_params{};
    // Eye position in scene space (fog heights stay in scene space; the view is drawn from here).
    std::array<double, 3> eye{};
};
// Horizontal and vertical field of view of scene thumbnails and live views, degrees.
inline constexpr double scene_thumbnail_field_of_view = 90;
// Interactive look-around: yaw (left positive) and pitch (up positive) in degrees from the chosen view; pixels is the
// raster edge (0: the thumbnail size), bounded by the device's texture limit.
struct ThumbnailSceneLook
{
    double yaw{}, pitch{};
    unsigned pixels{};
};
// UI-thread only. identity names the scene content: its render is cached on disk under that identity
// (<RUT root>/cache/thumbnails/scene_*.png) and read back before resolve is ever called, so a cached scene decodes
// no model. resolve is called once per frame until it stops waiting; the geometry is composed on a background
// worker; at most one GPU render or upload per UI frame (shared with map_model_thumbnail).
// With look: a separate live entry that keeps its GPU geometry and re-renders when the look changes (never cached).
ModelThumbnailResult map_scene_thumbnail(ID3D11Device *, const std::string &identity,
                                         const std::function<ThumbnailSceneParts()> &resolve,
                                         const ThumbnailSceneView &, std::uint64_t catalog_revision,
                                         std::uint64_t ui_frame, const ThumbnailSceneLook *look = nullptr);
void clear_map_model_thumbnails();
void test_map_model_thumbnails(ID3D11Device *);
}
