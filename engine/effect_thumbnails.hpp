#pragma once
// Pictures of particle effects for every list that shows them. A picture is drawn once per version of the effect with
// the preview renderer, at a moment and from a distance measured on what the effect really shows, and kept on disk.
#include "engine/scene_view.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/efct.hpp"
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
struct ID3D11Texture2D;
namespace rsr
{
// ---- Measuring an effect ----
// When an effect is at its fullest, sampled with the preview's own simulation.
struct EffectPeak
{
    double time = 0, first = 0, last = 0;
    double dark = 0; // the last moment with a tenth of its brightest light, not before `last`
    std::size_t particles = 0;
};
EffectPeak effect_peak(const EfctProgram &program);
// Where a camera looks at an effect: around a point, from a distance, down by an angle.
struct EffectShot
{
    std::array<double, 3> middle{};
    double distance = 0, radius = 0; // the radius fills the picture from that distance
    float pitch = 0, yaw = 35;
    float lens = 1; // so many times further away with as much narrower a view: the same picture from afar
};
// The middle of the effect's light at a time, as wide as most of it reaches. The scene's own fit covers the furthest
// particle of the whole effect, which leaves the burst small. Empty when nothing is lit at that time.
std::optional<EffectShot> effect_shot(const EfctProgram &program, double time, float pitch);
void aim_scene(HWND view, const EffectShot &shot);
// effect_shot and aim_scene; the scene keeps its own fit when nothing is lit at that time.
void frame_effect(HWND view, const EfctProgram &program, double time, float pitch);
// How well a picture shows its effect: the part of it that is lit, the average colour there, and how much the
// brightness changes from pixel to pixel.
struct EffectImpression
{
    double lit = 0, detail = 0;
    std::array<double, 3> color{};
    // Best when about a third is lit; better with colour than in grey, and with sharp detail than as a glow.
    double appeal() const;
};
EffectImpression effect_impression(const SceneReadback &image);
// The pixels of a drawn RGBA8 picture; empty for another format or when the graphics card gives nothing back.
std::optional<SceneReadback> read_picture(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture);

// ---- Drawing one ----
enum class EffectPictureKind
{
    Drawn,
    Nothing, // the effect works but shows nothing: reason says why
    Failed   // it cannot be drawn: reason says why
};
struct EffectStill
{
    EffectPictureKind kind = EffectPictureKind::Failed;
    SceneReadback image; // set when drawn; square
    std::string reason;  // plain words
    std::string detail;  // what the renderer reported, for logs and tests
    double time = 0;     // the moment shown
    std::vector<fs::path> packages; // the ones that hold the effect and its materials
};
// The effect at its best moment, large in the picture, on the previews' dark backdrop. Belongs to the thread that made
// it. Packages: what the effect draws from (complete_effect_providers), kept open while the next effects use the same.
class EffectStillRenderer
{
    struct State;
    std::unique_ptr<State> state;

  public:
    EffectStillRenderer(); // throws rsr::Error when there is no graphics device
    ~EffectStillRenderer();
    EffectStillRenderer(const EffectStillRenderer &) = delete;
    EffectStillRenderer &operator=(const EffectStillRenderer &) = delete;
    EffectStill draw(const std::string &effect, std::shared_ptr<const std::vector<Package>> packages);
    void release_materials(); // gives back textures and packages, keeps the device
};
}
namespace rsr::ui
{
// ---- The shared source of effect pictures for lists (UI thread) ----
struct EffectPicture
{
    ThumbResult thumb;    // ready: the picture
    bool pending = false; // being read or drawn
    std::string reason;   // why there is no picture; empty while pending or ready
};
// Asked for every frame a list shows the effect: what is on screen is drawn first. package: the file the effect is taken
// from; empty means the copy the game plays.
EffectPicture effect_picture(const std::string &effect, float side, const std::filesystem::path &package = {});
// The other effects of a list, drawn one at a time while nothing on screen waits. Called while the list is open.
void effect_pictures_ahead(std::span<const std::string> effects);
// Pictures that belong together, such as those of a start page, in the same cache as the pictures of single effects:
// valid while the packages they were made from are unchanged, and made again after the cleanup took one. Any thread.
struct KeptPictures
{
    std::string about; // 1 line of the caller's own
    std::vector<std::filesystem::path> packages;
    std::vector<std::filesystem::path> files; // in the order they were kept
};
void keep_effect_pictures(const std::string &name, const std::string &about,
                          const std::vector<std::filesystem::path> &packages, std::span<const SceneReadback> pictures);
std::optional<KeptPictures> kept_effect_pictures(const std::string &name);
// Every effect of the installed game, as its packages spell it, sorted. Empty while the asset index is being read; the
// span stays valid until the next call, and its address changes with its contents.
std::span<const std::string> installed_effects();
bool effect_installed(std::string_view effect); // spelled in any case
// Fills a card: its picture, or in words why there is none.
void apply_effect_picture(ThumbCard &card, const EffectPicture &picture);
void effect_pictures_hibernate(bool suspend); // stops drawing and gives back its device, packages and textures
void effect_pictures_shutdown();              // before the process ends; waits for the picture being drawn
}
