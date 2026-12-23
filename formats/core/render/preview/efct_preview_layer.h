// Shared EFCT preview layer types: compile input, per-layer render configuration,
// simulated particle snapshots and the CPU sprite/trail packet builders.
// Used by the native runtime (efct_native_*.h), the render bridge and the probes.
// These are the small pieces kept from the retired legacy compile/simulate core
// (archive/legacy-efct-preview-20261212, efct_basic_sim.h); math is unchanged.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <foundation/core/render/preview/particle_billboard.h>
#include <formats/core/render/preview/efct_sorted_alpha.h>
#include <formats/core/render/preview/trail_geometry.h>
#include <foundation/core/render/preview/efct_particle_age.h>
#include <formats/core/render/preview/efct_sprite_orientation.h>
#include <foundation/core/render/preview/efct_sheet_timing.h>
#include <formats/core/render/preview/efct_trail_renderer.h>
#include <foundation/core/render/preview/efct_sprite_renderer.h>
#include <formats/core/render/preview/efct_sprite_common_view.h>
namespace EfctPreviewLayer
{
inline void Need(bool ok, const char *reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}
// ---- Compile input (one EFCT2 definition) ----
struct Link
{
    float time = 0;
    uint32_t flags = 0;
    size_t index = 0;
};
struct OperatorInput
{
    std::string name;
    std::vector<uint8_t> prefix, payload;
    std::vector<std::pair<uint32_t, std::string>> strings;
};
struct ElementInput
{
    uint64_t maxParticles = 0;
    size_t childCount = 0;
    std::string material;
    std::array<std::vector<OperatorInput>, 6> groups;
    std::vector<uint8_t> elementHeader;
    std::string name;
    std::vector<Link> children;
    bool hasCollectionParent = false;
    // Element material sheet: per-sequence frame span (TXAN descriptor float +4), resolved by the host
    // from its package set at compile time (rsr::efct_material_sequence_spans); empty = unknown.
    std::vector<float> sequenceFrameSpans;
};
struct EffectInput
{
    std::vector<ElementInput> elements;
    std::string name;
};
// ---- Per-layer render configuration (filled by renderer operators) ----
struct Generic
{
    bool sortParticles = false, alternateView = false;
};
struct Config
{
    float radius = 0, lifetime = 0;
    std::string material;
    float drawStartThreshold = 0;
    std::optional<EfctSpriteCommonView::Config> commonView;
    std::optional<EfctTrailRenderer::Config> trailRenderer;
    bool requiresModernSprite = false;
    std::optional<EfctSpriteRenderer::Config> spriteRenderer;
    bool nativeSortedAlpha2 = false;
    std::array<float, 3> boundsMin{}, boundsMax{};
    std::array<float, 4> color{1, 1, 1, 1}; // decoded native default linear RGBA
    EfctSheetTiming::Renderer animation;
    uint32_t sequence = 0;
    std::optional<Generic> generic;
    EfctSpriteOrientation::Mode orientation = EfctSpriteOrientation::Mode::ScreenAligned;
    bool nativeScreenYaw = false, nativeSynthetic2D = false;
};
// ---- Simulated output ----
inline constexpr float FixedStep = float(1. / 120.);
struct ParticleSnapshot
{
    std::array<float, 3> center;
    float authoredRadius;
    double birthTime;
    float lifetime;
    std::array<float, 4> color{1, 1, 1, 1};
    float rotationRadians = 0;
    uint32_t sequence = 0;
    float alpha2 = 1;
    size_t layer = 0;
    std::optional<EfctSpriteOrientation::Mode> layerOrientation;
    float renderOpacity = 1, renderSize = 1;
    std::array<float, 3> previousCenterSource{};
    float trailLength = .1f, currentDt = FixedStep, colorScale23 = 1;
    bool nativeFloatAge = false;
    std::array<float, 3> normal21{0, 0, 1};
    float normalRoll19 = 0;
    float yawRadians12 = 0;
};
struct State
{
    std::vector<ParticleSnapshot> particles;
    double effectTime;
    bool nativeSortedAlpha2 = false;
    EfctSortedAlpha::Bounds collectionBounds;
    std::vector<EfctSortedAlpha::Bounds> layerBounds;
    std::vector<double> layerTimes;
};
// Size and UV conversion remain explicit local preview choices; Style applies the viewer's tint/scale.
struct Style
{
    float halfExtentPerRadius;
    std::array<float, 4> rgba, uv;
    float angleRadians;
};
inline std::array<float, 4> DecodeAuthoredColor(const std::vector<uint8_t> &header)
{
    // Verified S3 v2 element -> runtime definition copy: A8 RGBA bytes, AC RGB scale.
    // Native collection initialization squares scaled RGB; alpha is independent.
    Need(header.size() >= 0xb0, "Missing or truncated EFCT color defaults");
    float scale;
    std::memcpy(&scale, header.data() + 0xac, sizeof(scale));
    Need(std::isfinite(scale), "Nonfinite authored particle RGB scale");
    std::array<float, 4> color{};
    for (size_t channel = 0; channel < 3; ++channel)
    {
        const float scaled = (float(header[0xa8 + channel]) / 255.f) * scale;
        color[channel] = scaled * scaled;
        Need(std::isfinite(scaled) && std::isfinite(color[channel]),
             "Authored particle RGB overflows preview color storage");
    }
    color[3] = float(header[0xab]) / 255.f;
    return color;
}
template <class LayerConfig>
inline EfctSortedAlpha::Bounds CollectionBoundsFor(const State &state, const LayerConfig &cfg)
{
    if (!cfg.trailRenderer)
        return EfctSortedAlpha::CollectionBounds(state.particles, cfg.boundsMin, cfg.boundsMax);
    struct Point
    {
        std::array<float, 3> center;
    };
    std::vector<Point> points;
    points.reserve(state.particles.size() * 2);
    for (const auto &p : state.particles)
    {
        Need(std::isfinite(p.currentDt) && p.currentDt > 0 && std::isfinite(p.trailLength) && p.trailLength >= 0,
             "Invalid native trail bounds channels");
        std::array<float, 3> d{}, tail{};
        for (size_t axis = 0; axis < 3; ++axis)
        {
            Need(std::isfinite(p.center[axis]) && std::isfinite(p.previousCenterSource[axis]),
                 "Invalid native trail bounds position");
            d[axis] = p.previousCenterSource[axis] - p.center[axis];
        }
        // The engine uses max(length,.001), including tiny/zero deltas. Its bounds
        // extension has no creation-age ramp or minimum-length/width constraint.
        const float distance = std::max(std::sqrt(d[1] * d[1] + d[0] * d[0] + d[2] * d[2]), .001f);
        const float length =
            std::min((p.trailLength * distance) * (1.f / p.currentDt), cfg.trailRenderer->geometry.maximumLength);
        const float reciprocal = 1.f / distance;
        for (size_t axis = 0; axis < 3; ++axis)
            tail[axis] = ((reciprocal * d[axis]) * length) + p.center[axis];
        points.push_back({p.center});
        points.push_back({tail});
    }
    return EfctSortedAlpha::CollectionBounds(points, cfg.boundsMin, cfg.boundsMax);
}
inline std::vector<EfctTrailGeometry::Particle> MakeTrails(const State &state, const Style &style)
{
    Need(std::isfinite(style.halfExtentPerRadius) && style.halfExtentPerRadius > 0,
         "Invalid explicit trail width conversion");
    for (size_t i = 0; i < 4; ++i)
        Need(std::isfinite(style.rgba[i]) && style.rgba[i] >= 0 && (i < 3 || style.rgba[i] <= 1),
             "Invalid trail visualization tint");
    std::vector<EfctTrailGeometry::Particle> out;
    out.reserve(state.particles.size());
    for (const auto &p : state.particles)
    {
        Need(std::isfinite(p.alpha2) && p.alpha2 >= 0 && p.alpha2 <= 1, "Invalid trail alpha2");
        Need(std::isfinite(p.renderOpacity) && p.renderOpacity >= 0 && p.renderOpacity <= 1 &&
                 std::isfinite(p.renderSize) && p.renderSize >= 0 && p.renderSize <= 1000000,
             "Invalid trail renderer outputs");
        Need(std::isfinite(p.currentDt) && p.currentDt > 0 && std::isfinite(p.trailLength) && p.trailLength >= 0 &&
                 std::isfinite(p.colorScale23),
             "Invalid shared trail channels");
        EfctTrailGeometry::Particle trail;
        trail.centerSource = p.center;
        trail.previousSource = p.previousCenterSource;
        trail.fullWidth = (p.authoredRadius * p.renderSize) * style.halfExtentPerRadius;
        trail.trailLength = p.trailLength;
        trail.creationAge = float(EfctParticleAge::At(state.effectTime, p));
        trail.inverseDt = 1.f / p.currentDt;
        trail.colorScale23 = p.colorScale23;
        trail.rgba = p.color;
        trail.rgba[3] *= p.alpha2;
        if (p.renderOpacity != 1)
            trail.rgba[3] *= p.renderOpacity;
        for (size_t i = 0; i < 4; ++i)
        {
            Need(std::isfinite(trail.rgba[i]) && trail.rgba[i] >= 0 && (i < 3 || trail.rgba[i] <= 1),
                 "Invalid shared trail appearance");
            trail.rgba[i] *= style.rgba[i];
            Need(std::isfinite(trail.rgba[i]), "Trail visualization tint overflow");
        }
        trail.insideBoundsAlpha = (p.color[3] * p.renderOpacity) * style.rgba[3];
        trail.uv = style.uv;
        Need(std::isfinite(trail.fullWidth) && trail.fullWidth >= 0 && std::isfinite(trail.creationAge) &&
                 trail.creationAge >= 0,
             "Invalid trail extent/age");
        out.push_back(std::move(trail));
    }
    return out;
}
inline std::vector<EfctPreviewGeometry::Sprite> MakeSprites(
    const State &state, const Style &style,
    EfctSpriteOrientation::Mode orientation = EfctSpriteOrientation::Mode::ScreenAligned)
{
    Need(orientation == EfctSpriteOrientation::Mode::ScreenAligned ||
             orientation == EfctSpriteOrientation::Mode::SourceWorldXY,
         "Unsupported local sprite geometry mode");
    Need(std::isfinite(style.halfExtentPerRadius) && style.halfExtentPerRadius > 0,
         "Invalid explicit radius conversion");
    for (size_t i = 0; i < 4; ++i)
        Need(std::isfinite(style.rgba[i]) && style.rgba[i] >= 0 && (i < 3 || style.rgba[i] <= 1),
             "Invalid visualization tint");
    std::vector<EfctPreviewGeometry::Sprite> sprites;
    sprites.reserve(state.particles.size());
    for (const auto &p : state.particles)
    {
        Need(std::isfinite(p.alpha2) && p.alpha2 >= 0 && p.alpha2 <= 1, "Invalid particle alpha2");
        Need(std::isfinite(p.renderOpacity) && p.renderOpacity >= 0 && p.renderOpacity <= 1 &&
                 std::isfinite(p.renderSize) && p.renderSize >= 0 && p.renderSize <= 1000000,
             "Invalid particle renderer output metadata");
        Need(std::isfinite(p.colorScale23) && p.colorScale23 >= 0 && p.colorScale23 <= 1000000,
             "Invalid sprite color scale23");
        auto rgba = p.color;
        for (size_t i = 0; i < 3; ++i)
            rgba[i] *= p.colorScale23;
        rgba[3] *= p.alpha2;
        if (p.renderOpacity != 1)
            rgba[3] *= p.renderOpacity;
        for (size_t i = 0; i < 4; ++i)
        {
            Need(std::isfinite(rgba[i]) && rgba[i] >= 0 && (i < 3 || rgba[i] <= 1), "Invalid particle appearance");
            rgba[i] *= style.rgba[i];
            Need(std::isfinite(rgba[i]), "Particle tint overflow");
            if (i < 3)
                rgba[i] = std::min(rgba[i], 4.f);
        }
        const float preparedRadius = p.renderSize != 1 ? p.authoredRadius * p.renderSize : p.authoredRadius;
        const float extent = preparedRadius * style.halfExtentPerRadius;
        Need(std::isfinite(extent), "Sprite extent overflow");
        const EfctPreviewGeometry::Vec3 center{p.center[0], p.center[2], p.center[1]};
        sprites.push_back({center, extent, extent, style.angleRadians + p.rotationRadians, rgba, style.uv});
        sprites.back().yawRadians = p.yawRadians12;
        if (state.nativeSortedAlpha2)
            sprites.back().insideBoundsAlpha = (p.color[3] * p.renderOpacity) * style.rgba[3];
        if (p.layerOrientation.value_or(orientation) == EfctSpriteOrientation::Mode::SourceWorldXY)
        {
            sprites.back().orientedBasis = EfctSpriteOrientation::SourceWorldXY();
            sprites.back().minimumCameraDistance = extent * .5f;
        }
    }
    return sprites;
}
}
