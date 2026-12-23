#pragma once
#include "foundation/core.hpp"
#include "formats/model_preview.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <functional>
#include <vector>
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Buffer;
// Animated model entities in the ReBuild viewport: the looping sequence an entity names (the entity schema's
// default_animation role) and the jigglebones stored in the model. The model is decoded, posed and measured once on a
// worker and shared by every entity that plays the same thing; entities spawned with the map start their sequence
// together, so they also share one skinned vertex buffer. Only variants on screen are evaluated (on a worker) and
// skinned (on the GPU); the others sleep, and resume at the time the sequence would have reached.
namespace rsr::map::animated
{
// decode_model: the model `guid` draws can be decoded again from packages[package].assets[asset]. The packages are not
// kept alive. Packages that close while the map still draws the model name their `owner`: while it lives, `reopen`
// (called on a worker) returns the same packages again.
void register_source(std::uint64_t guid, const std::shared_ptr<const std::vector<Package>> &packages,
                     std::size_t package, std::size_t asset, const std::shared_ptr<const void> &owner = {},
                     std::function<std::shared_ptr<const std::vector<Package>>()> reopen = {});
struct Request
{
    std::string sequence;                      // empty: the pose the model stands in, jigglebones only
    float cycle{};                             // start cycle, 0..1
    std::array<float, 3> down{0, 0, -1};       // gravity direction in the entity's space, divided by its scale
};
// What can move in the model `guid` draws: nothing known, a sequence only, or jigglebones as well.
enum class Motion : unsigned char
{
    None,
    Sequence,
    Jiggle
};
Motion motion_of(std::uint64_t guid);
// Variant key suffix of `request` on this model; empty when nothing in it moves (drawn as a static model).
std::string variant_key(std::uint64_t guid, const Request &);
struct Variant
{
    std::shared_ptr<const ModelPreview> model; // posed at the start cycle; bounds cover the whole motion
    bool pending{};
    std::string blocker; // why the model stays static
};
// `drawn` is the static model (with its bodygroup choice) the variant replaces; `key` its complete slot key.
// Pending while a worker prepares a sequence for the first time; another start cycle, scale or tilt of a prepared one
// is answered at once.
Variant variant(const std::string &key, const Request &, const std::shared_ptr<const ModelPreview> &drawn);
// Grows whenever a variant finished: added to the asset geometry revision so waiting entities are appended.
std::uint64_t revision();
std::size_t pending(); // variants still being prepared, queued ones included

class Rig;
// The rig behind a variant's model, null for every static model.
std::shared_ptr<Rig> rig_of(const ModelPreview *);
// Creates the shared GPU streams of a rig (thread-safe devices: any thread).
bool prepare_gpu(Rig &, ID3D11Device *);
// Per canvas, render thread only.
class Player
{
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    Player();
    ~Player();
    Player(Player &&) noexcept;
    Player &operator=(Player &&) noexcept;
    // One call per variant on screen, then finish() before anything is drawn. The buffers are the model's own vertex
    // and tangent streams (raw UAV); every draw path reads them unchanged.
    void show(const std::shared_ptr<Rig> &, ID3D11Buffer *vertices, ID3D11Buffer *tangents);
    void finish(ID3D11Device *, ID3D11DeviceContext *);
    // Farthest a point of the model moved in the last finish(), in model units: what a cached shadow map is off by.
    bool moved() const;
    float step(const Rig *) const;
};

// ---- Data rules shared with the reference map ----
struct SequenceMotion
{
    std::string name;
    double duration{};
    double travel{};        // farthest a point of the mesh moves from the first frame
    double jiggle_travel{}; // farthest the jigglebones move the mesh away from the plain sequence
    std::array<float, 3> low{}, high{}; // bounds of the whole motion
};
// Whether two bounds describe the same model standing the same way up at the same size (nearest axis order and nearest
// power of two), so a sequence that lays a rig down or shrinks it is told apart from one that only moves it.
bool stands_like(const std::array<float, 3> &low, const std::array<float, 3> &high,
                 const std::array<float, 3> &reference_low, const std::array<float, 3> &reference_high);
// Vertices a jigglebone (or a bone below one) carries.
std::size_t jiggled_vertices(const Package &, const Asset &);
// Looping, non-additive sequences of the model that move the mesh and keep it standing like its reference pose, in the
// model's own order. `accept` returns false to stop. `measure`, when set, first gets each standing sequence with its
// first frame's bounds and no travel; false skips playing the sequence through, which is the slow part.
void looping_sequences(const std::vector<Package> &, std::size_t package, std::size_t asset,
                       const std::function<bool(const SequenceMotion &)> &accept,
                       const std::function<bool(const SequenceMotion &)> &measure = {});
void test_animated_props();
} // namespace rsr::map::animated
namespace rsr
{
// Bind-space decode of a model with the vertex order the editor draws (map_asset_preview.cpp).
namespace map
{
ModelPreview map_model_bind_space(const Package &, const Asset &);
}
}
