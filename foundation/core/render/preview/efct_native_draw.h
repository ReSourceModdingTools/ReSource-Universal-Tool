// Native EFCT runtime: draw items that are NOT sprite/trail batches.
// Sprite and trail renderers feed the existing EfctPreviewDraw (particle_draw.h)
// path through material-bound layers. The kinds below are collected per frame
// by renderer operators and exposed through rsr::EfctRenderFrame::extra for a
// renderer that draws them. All positions/normals are native Source XYZ (Z-up).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace EfctNativeDraw
{
using Vec3 = std::array<float, 3>;
using Color = std::array<float, 4>;
// Identity of the producing system instance/renderer, for stable sorting and
// per-renderer resource caches (instance = DFS system ordinal, renderer =
// authored index in the element's renderer group).
struct Source
{
    uint32_t instance = 0, renderer = 0;
};
// Ordered particle strip (render_rope). points are in particle index order.
struct RopePoint
{
    Vec3 position{};
    float radius = 0;
    Color rgba{1, 1, 1, 1};
    float roll = 0;
    float creationTime = 0;
};
struct Rope
{
    Source source;
    std::string material;
    std::vector<RopePoint> points;
    int32_t subdivisions = 0;
    uint32_t orientation = 0;
    float texelSize = 1, scrollRate = 0, textureOffset = 0;
    // V mapping for a drawer (render_rope payload semantics, see efct_native_ops_render.h):
    // vPerUnit>0: V advance per world unit given directly (CP-distance scaling);
    // otherwise V per unit = 1/(texelSize*materialWidth). Base V =
    // frac(scrollRate*time + textureOffset/materialWidth), time = system time.
    float vPerUnit = 0, time = 0;
    std::vector<uint8_t> payload; // full renderer payload, for fields a renderer needs beyond the above
};
// Model instance (Render models). basis = forward, left, up columns (Source).
struct Model
{
    Source source;
    std::string model, activity, sequenceName;
    int32_t skin = 0;
    int32_t sequence = -1;
    Vec3 origin{};
    std::array<Vec3, 3> basis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    float scale = 1;
    // Playback: rate in frames/s (0 = reference pose),
    // time = system clock (col+0x50, shared by all particles). cycle = frac(time*rate/maxFrame),
    // maxFrame = int(numframes-1+0.01) (numframes>1) else max(1,numframes).
    float time = 0, rate = 0;
    // Bodypart index (short)attr9 gets submodel 1 when it has >1 models; -1 none.
    int32_t body = -1;
    Color tint{1, 1, 1, 1};
};
// Dynamic light (Render light source).
struct Light
{
    Source source;
    Vec3 position{};
    Vec3 color{1, 1, 1};
    float radius = 0, falloff = .5f, priority = 1;
    bool cockpit = false;
};
// World decal shot by Emit Decal (C_OP_RenderDecal per-step hook ->
// R_DecalShoot). radius is the native size SCALE: world width/height =
// material mapping width/height * $decalScale * radius (radius<=0 -> 1). layer = local
// carrier layer (= material slot). saxis: random-orientation S axis (absent: engine basis).
struct Decal
{
    Source source;
    Vec3 position{}, normal{0, 0, 1}, saxis{1, 0, 0};
    bool hasSAxis = false;
    std::string material;
    float radius = 1;
    uint32_t layer = 0;
    double created = 0;
    Color rgba{1, 1, 1, 1};
};
// Persistent world-decal log (per evaluation). Native world decal pool = clamp(r_decals,64,256)
// entries (r_decals default 256); oldest dropped first (Source R_DecalAlloc
// recycling, unverified in this build). Rebuilt identically by the stateless replay.
struct DecalLog
{
    static constexpr size_t Cap = 256;
    std::vector<Decal> items;
    size_t head = 0; // ring once full
    void Add(Decal d)
    {
        if (items.size() < Cap)
        {
            items.push_back(std::move(d));
            return;
        }
        items[head] = std::move(d);
        head = (head + 1) % Cap;
    }
    template <class F> void ForEach(F &&f) const
    {
        for (size_t k = 0; k < items.size(); ++k)
            f(items[(head + k) % items.size()]);
    }
};
struct List
{
    std::vector<Rope> ropes;
    std::vector<Model> models;
    std::vector<Light> lights;
    std::vector<Decal> decals;
    bool Empty() const { return ropes.empty() && models.empty() && lights.empty() && decals.empty(); }
};
// Draw kinds a renderer operator declares at compile time (DeclareContext::drawKinds).
enum Kind : uint32_t
{
    KindSprite = 1,
    KindTrail = 2,
    KindRope = 4,
    KindModel = 8,
    KindLight = 16,
    KindDecal = 32
};
}
