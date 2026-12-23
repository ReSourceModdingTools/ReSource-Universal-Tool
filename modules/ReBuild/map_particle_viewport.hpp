#pragma once
#include "formats/map_document.hpp"
#include "engine/map_native_shader.hpp"
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>
namespace rsr
{
struct Package;
}
namespace rsr::map
{
// The effect entities of a map as the viewport draws them. Which classes they are comes from the entity schema:
// the particle_effect role, sprites (engine sprite keys) and beams between 2 named entities.
struct PlacedEffect
{
    enum class Kind
    {
        particle,
        sprite,
        beam
    };
    struct Point // control point 0 is the entity, the others are the entities its cpointN keys name
    {
        int index{};
        ObjectId id{};
        Vec3 origin{}, angles{};
        bool operator==(const Point &) const = default;
    };
    Kind kind{};
    ObjectId id{};
    std::string classname, asset; // EFCT or material name
    std::vector<Point> points;
    // Sprites and beams
    double size = 1; // sprite scale, beam width
    std::array<float, 4> color{1, 1, 1, 1};
    bool additive{}, oriented{};
    bool operator==(const PlacedEffect &) const = default;
};
struct PlacedEffects
{
    std::vector<PlacedEffect> items;
    std::unordered_set<ObjectId> ids;       // effect entities and the entities their control points name
    std::unordered_set<std::string> targets; // lower case targetnames the effects refer to
    std::uint64_t serial{};                 // changes with every collection
    // Whether an edit of this entity (null when it was removed) changes the collection.
    bool reached_by(ObjectId id, const Entity *now) const;
};
bool placed_effect_class(std::string_view classname);
// hidden: entities the viewport leaves out; null keeps all.
PlacedEffects collect_placed_effects(const Document &document,
                                     const std::function<bool(const Entity &)> &hidden = nullptr);

struct ParticleViewFrame
{
    ID3D11Device *device{};
    ID3D11DeviceContext *context{};
    ID3D11RenderTargetView *color{}; // linear HDR, single sample
    ID3D11DepthStencilView *depth_write{}, *depth_read{};
    ID3D11ShaderResourceView *depth{}; // R32_FLOAT of the same depth
    unsigned width{}, height{};
    Vec3 eye{}, right{}, up{}, forward{};
    float projection_x{}, projection_y{}, projection33{}, projection43{}, near_plane{}, far_plane{};
    NativeFrame native; // light of the map for render models
};
// Draws the placed effects with ReIgnite's particle runtime and renderer. The effect programs and materials are the
// shared, once-built records of the asset service; each entity only owns its simulation. Simulation and batch
// building run on the worker pool, one step ahead of the frame that shows them, so the UI thread never waits.
class MapParticleViewport
{
  public:
    MapParticleViewport();
    ~MapParticleViewport();
    // Asks for the effects of the map (load and compile happen on the asset worker).
    void update(const PlacedEffects &effects, ID3D11Device *device);
    // Interactive transform preview of the selected objects; null ends it.
    using Transform = std::function<void(Vec3 &position, std::array<Vec3, 3> &basis)>;
    void set_preview(std::span<const ObjectId> moving, const Transform &transform);
    // Takes over the finished step and starts the next one. ground: height of the surface under a point.
    void step(const ParticleViewFrame &view, const std::function<std::optional<double>(Vec3)> &ground,
              std::uint64_t ground_revision);
    bool draws() const; // draw() has something to draw this frame
    void draw(const ParticleViewFrame &view);
    // Entities whose effect cannot be shown, with the reason.
    const std::vector<std::string> &problems() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// Every placed particle system that would draw nothing, with the reason: no effect named, no or ambiguous provider in
// the packages, operators the runtime cannot run, or no live particle over the whole effect. Empty = all draw.
// CPU only; for map-reference-self-test.
std::vector<std::string> map_particle_drawable_problems(const Document &document, std::span<const Package> packages);
}
