// Native EFCT operators: family Render (renderers). Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
// Sprite/trail renderers feed material-bound LayerSpecs through Snapshot();
// rope/model/light/decal renderers append EfctNativeDraw items to rc.extra
// (drawn by modules/ReIgnite/efct_render_bridge.cpp and engine/scene_view.cpp). Rope and decal
// renderers also declare a material-bound carrier layer that receives no
// particles: the bridge draws their extra items with that layer's material.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_sprite_renderer.h>
#include <formats/core/render/preview/efct_sprite_common_view.h>
#include <foundation/core/render/preview/efct_sprite_static_outputs.h>
#include <formats/core/render/preview/efct_trail_renderer.h>
#include <bit>
#include <cctype>
#include <cstring>
#include <limits>
#include <numbers>
namespace EfctNative::OpsRender
{

// ------------------------------------------------------------------ helpers ---
inline float Finite(float v, float lo, float hi, float fallback)
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}
inline float Clamp01(float v)
{
    return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
}
// preview world: ground plane only (environment ground height, normal +Z). Ray from start along dir
// up to maxDistance; returns the hit point. Nothing else in the world collides.
inline bool TraceGround(const Vec3 &start, const Vec3 &dir, float maxDistance, Vec3 &hit, float ground)
{
    if (!(std::abs(dir[2]) > 1e-6f) || !std::isfinite(start[2]))
        return false;
    const float t = (ground - start[2]) / dir[2];
    if (!(t >= 0.f) || !(t <= maxDistance))
        return false;
    hit = Add(start, Mul(dir, t));
    hit[2] = ground;
    return true;
}
// Renderer cull struct {cp, depth}: only evaluated when
// depth != -1 and depth < 1; the system is skipped when the CP's up vector
// (CP entry +0x24, read here as ControlPoint::up) faces away from the eye:
// dot(normalize(eye - cp.position), cp.up) < -0.1.
inline bool CulledByControlPoint(const RenderContext &rc, int32_t cp, int32_t depth)
{
    if (cp == -1 || depth == -1 || !(depth < 1))
        return false;
    const auto &c = rc.cps[cp];
    const Vec3 toEye = Normalize(Sub(rc.env.player, c.position), {0, 0, 0});
    return Dot(toEye, c.up) < -0.1f;
}
// Render-common visibility block (renderer prefix +0x60..+0x9F): the same
// decoders the legacy compiler uses. Static outputs fold into per-particle
// opacity/size; otherwise a camera-dependent common view config is attached.
struct Common
{
    float opacity = 1, size = 1;
    std::optional<EfctSpriteCommonView::Config> view;
    bool represented = true;
};
inline Common DecodeCommon(const Prefix &prefix, const ElementInfo &el)
{
    Common c;
    try
    {
        if (const auto outputs = EfctSpriteStaticOutputs::Decode(prefix.bytes, el.header))
        {
            c.opacity = Clamp01(outputs->opacity);
            c.size = Finite(outputs->size, 0, 1000000, 1);
        }
        else if (auto view = EfctSpriteCommonView::Decode(prefix.bytes, el.header))
            c.view = view;
        else
            c.represented = false;
    }
    catch (const std::exception &)
    {
        c.represented = false;
    }
    return c;
}
inline void SharedLeaf(EfctPreviewLayer::Config &c, const ElementInfo &el, const Common &common)
{
    const auto &h = el.header;
    c.material = el.material;
    c.color = EfctPreviewLayer::DecodeAuthoredColor(h);
    c.radius = Read<float>(h, 0xa4, 1.f);
    c.lifetime = 1;
    c.drawStartThreshold = std::max(0.f, Read<float>(h, 0x120));
    const int32_t seq = Read<int32_t>(h, 0xc8);
    c.sequence = seq > 0 ? uint32_t(seq) : 0;
    c.commonView = common.view;
    c.generic.emplace();
    c.generic->sortParticles = h.size() > 0xfc && h[0xfc] != 0;
    c.generic->alternateView = false;
}
// Native erosion packing (render key): low byte of float(raw*255 + 2^23).
inline uint8_t ErosionByte(float raw)
{
    if (!std::isfinite(raw))
        return 0;
    const float scaled = raw * 255.f;
    if (scaled >= 0.f && scaled < 4194304.f)
        return uint8_t(std::bit_cast<uint32_t>(scaled + 8388608.f) & 255u);
    return uint8_t(int64_t(std::floor(double(scaled) + .5)) & 255); // unverified: out-of-range rounding wrap
}
// Linear tint * |attr23| (the preview sprite shader takes linear RGB; native
// applies its sRGB encode at vertex packing).
inline EfctNativeDraw::Color ParticleColor(const ParticleStore &s, uint32_t i, float alphaScale, bool alpha2)
{
    const auto &t = s.V(Tint, i);
    const float k = Finite(std::abs(s.F(ColorScale, i)), 0, 1000000, 1);
    float a = Clamp01(s.F(Alpha, i)) * alphaScale;
    if (alpha2)
        a *= Clamp01(s.F(Alpha2, i));
    return {Finite(t[0] * k, 0, 1000000, 0), Finite(t[1] * k, 0, 1000000, 0), Finite(t[2] * k, 0, 1000000, 0),
            Clamp01(a)};
}
inline std::string FixedString(std::span<const uint8_t> payload, size_t at, size_t size)
{
    std::string out;
    for (size_t i = at; i < at + size && i < payload.size() && payload[i]; ++i)
        out.push_back(char(payload[i]));
    return out;
}
// Source-convention rotation from Euler angles in radians (columns forward, left, up).
// unverified: Source SDK AngleMatrix convention, not checked against the native body.
using Basis3 = std::array<Vec3, 3>;
inline Basis3 AngleBasis(float pitch, float yaw, float roll)
{
    const float sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw), sr = std::sin(roll),
                cr = std::cos(roll);
    return {{{cp * cy, cp * sy, -sp},
             {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
             {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}}};
}
// a * b for column bases (result column j = a applied to b's column j).
inline Basis3 Compose(const Basis3 &a, const Basis3 &b)
{
    Basis3 r{};
    for (size_t j = 0; j < 3; ++j)
        for (size_t k = 0; k < 3; ++k)
            for (size_t row = 0; row < 3; ++row)
                r[j][row] += a[k][row] * b[j][k];
    return r;
}

// ---------------------------------------------- render_animated_sprites (68) ---
struct SpritePayload
{
    float animationRate = .1f;
    uint8_t fitCycleToLifetime = 0, pad05[3]{};
    int32_t orientationType = 0;
    uint8_t gpuInstanced = 0, pad0d[3]{};
    float scalar10 = 1;
    uint8_t flagA = 0, flagB = 1, pad16[2]{};
    int32_t axisMode = 2;
    float scalar1c = 0, scalar20 = 25;
    int32_t orientationControlPoint = -1;
    float animationRate2 = 0;
    uint8_t animateInFps = 0, pad2d[3]{};
    int32_t cullControlPoint = -1, cullRecursionDepth = -1;
    float erosionHardness = 0;
    uint8_t alphaAlternate = 0, flagC = 1, pad3e[2]{};
    float scalar40 = 1;
};
static_assert(sizeof(SpritePayload) == 68);
// Respawn scalars +0x10/+0x1c/+0x20/+0x40 and flags +0x14/+0x15/+0x3d are copied
// into collection render state whose consumers were not traced; +0x0c selects
// the GPU/instanced path (one CPU-built path in the preview). None alter output here.
class RenderAnimatedSprites final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<SpritePayload>(payload);
        const auto common = DecodeCommon(prefix, d.element);
        LayerSpec layer;
        auto &c = layer.leaf;
        SharedLeaf(c, d.element, common);
        if (!common.represented)
            d.notes.push_back("render_animated_sprites: render-common visibility block not applied");
        float rate = p.animationRate;
        if (!std::isfinite(rate) || rate < 0 || rate > 1000000)
        {
            rate = 0;
            d.notes.push_back("render_animated_sprites: invalid animation rate treated as 0");
        }
        // Fit cycle to lifetime: frame = normalizedAge*frames. Render() rewrites each
        // particle's birth time so age == normalized age, with rate 1 (frame = rate*age*count).
        c.animation = p.fitCycleToLifetime ? EfctSheetTiming::Renderer{1.f, false}
                                           : EfctSheetTiming::Renderer{rate, p.animateInFps != 0};
        if (p.animationRate2 != 0)
            d.notes.push_back("render_animated_sprites: second sequence (animation rate 2) not blended");
        switch (p.orientationType)
        {
        case 0:
            break;
        case 2:
            c.orientation = EfctSpriteOrientation::Mode::SourceWorldXY;
            if (p.orientationControlPoint > 0)
                d.notes.push_back("render_animated_sprites: world-aligned orientation CP rotation not applied");
            break;
        default:
            d.notes.push_back("render_animated_sprites: orientation " + std::to_string(p.orientationType) +
                              " drawn screen-aligned");
        }
        EfctSpriteRenderer::Config r;
        r.orientation = uint32_t(std::clamp(p.orientationType, 0, 3));
        r.axisEnum = uint32_t(std::clamp(p.axisMode, 0, 3));
        r.fitToLifetime = p.fitCycleToLifetime != 0;
        r.animateInFps = p.animateInFps != 0;
        r.erosionByte = ErosionByte(p.erosionHardness);
        r.erosionEnabled = r.erosionByte != 0;
        r.erosionHardness = float(r.erosionByte) * .003921569f;
        c.spriteRenderer = r;
        // Same gate as the legacy screen-yaw admission: modern screen geometry is used
        // when the bound material has the S3 modern backend (the bridge drops it when
        // the material lacks complete contracts).
        c.nativeScreenYaw = p.orientationType == 0 && p.gpuInstanced == 0 && p.alphaAlternate == 0 && r.axisEnum <= 2;
        layer.name = d.element.name;
        d.layers.push_back(std::move(layer));
        d.drawKinds |= EfctNativeDraw::KindSprite;
    }
    void Render(RenderContext &rc, float strength) const override
    {
        if (rc.layers.empty() || !rc.layers[0])
            return;
        const auto p = ReadPayload<SpritePayload>(payload);
        if (CulledByControlPoint(rc, p.cullControlPoint, p.cullRecursionDepth))
            return;
        const auto common = DecodeCommon(prefix, rc.element);
        auto &out = rc.layers[0]->particles;
        const auto &s = rc.particles;
        const float a = std::clamp(strength, 0.f, 1.f);
        out.reserve(out.size() + s.Count());
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            auto q = Snapshot(s, i, rc.dt, a);
            q.renderOpacity = common.opacity;
            q.renderSize = common.size;
            if (!p.alphaAlternate)
                q.alpha2 = 1; // alpha2 multiply only with the post-multiply shader key flag (+0x3c)
            if (p.fitCycleToLifetime)
            {
                const float life = s.F(Lifetime, i), age = rc.now - s.F(CreationTime, i);
                // Native afec90 uses age/lifetime unclamped; the sequence loop/clamp flag then wraps or
                // holds the frame. Only a non-negative, preview-budget bound (4096 lifetimes) is kept.
                const float n =
                    std::isfinite(life) && life > 0 && std::isfinite(age) ? std::clamp(age / life, 0.f, 4096.f) : 0.f;
                q.birthTime = double(rc.now - n);
            }
            out.push_back(q);
        }
    }
};

// --------------------------------------------------- render_sprite_trail (56) ---
struct TrailPayload
{
    float animationRate = .1f, lengthFadeInTime = 0, maxLength = 2000, minLength = 0;
    uint8_t constrainRadiusToLength = 1, ignoreDeltaTime = 0, pad12[2]{};
    float tailColorScale[4]{1, 1, 1, 1};
    uint8_t flipU = 0, flipV = 0, pad26[2]{};
    int32_t cullControlPoint = -1, cullRecursionDepth = -1;
    float erosionHardness = 0;
    uint8_t alphaAlternate = 0, lengthFromTrailLengthOnly = 0, reverseDirection = 0, pad37 = 0;
};
static_assert(sizeof(TrailPayload) == 56);
class RenderSpriteTrail final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<TrailPayload>(payload);
        const auto common = DecodeCommon(prefix, d.element);
        LayerSpec layer;
        auto &c = layer.leaf;
        SharedLeaf(c, d.element, common);
        layer.trail = true;
        if (!common.represented)
            d.notes.push_back("render_sprite_trail: render-common visibility block not applied");
        EfctTrailRenderer::Config t;
        float rate = p.animationRate;
        if (!std::isfinite(rate) || rate < 0 || rate > 1000000)
        {
            rate = 0;
            d.notes.push_back("render_sprite_trail: invalid animation rate treated as 0");
        }
        t.animation = {rate, false};
        auto &g = t.geometry;
        g.rampSeconds = Finite(p.lengthFadeInTime, 0, 1000000, 0);
        g.maximumLength = Finite(p.maxLength, 0, 1000000, 2000);
        g.minimumLength = Finite(p.minLength, 0, 1000000, 0);
        // Native: L = max(min(L,max),min). With min > max that is always min; keep
        // the geometry's min <= max invariant with the identical result.
        if (g.minimumLength > g.maximumLength)
            g.maximumLength = g.minimumLength;
        g.constrainWidth = p.constrainRadiusToLength != 0;
        g.inverseDtDisabled = p.ignoreDeltaTime != 0;
        g.flipU = p.flipU != 0;
        g.flipV = p.flipV != 0;
        g.unitLength = p.lengthFromTrailLengthOnly != 0;
        g.reverseDirection = p.reverseDirection != 0;
        if (EfctTrailGeometry::ModernParameters(g))
            g.backend = EfctTrailGeometry::Backend::NativeModernParameterReference;
        t.dormantScalar32 =
            std::isfinite(p.tailColorScale[3]) ? p.tailColorScale[3] : 1.f; // +0x20 (tail alpha) not seen read natively
        const uint8_t q = ErosionByte(p.erosionHardness);
        t.erosionEnabled = q != 0;
        t.erosionHardness = float(q) * .003921569f;
        for (size_t a = 0; a < 3; ++a)
            g.tailColorScale[a] =
                std::isfinite(p.tailColorScale[a]) ? p.tailColorScale[a] : 1.f; // used on the modern packer route only
        c.trailRenderer = t;
        c.animation = t.animation;
        layer.name = d.element.name;
        d.layers.push_back(std::move(layer));
        d.drawKinds |= EfctNativeDraw::KindTrail;
    }
    void Render(RenderContext &rc, float strength) const override
    {
        if (rc.layers.empty() || !rc.layers[0])
            return;
        const auto p = ReadPayload<TrailPayload>(payload);
        if (CulledByControlPoint(rc, p.cullControlPoint, p.cullRecursionDepth))
            return;
        const auto common = DecodeCommon(prefix, rc.element);
        auto &out = rc.layers[0]->particles;
        const auto &s = rc.particles;
        const float a = std::clamp(strength, 0.f, 1.f);
        out.reserve(out.size() + s.Count());
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            auto q = Snapshot(s, i, rc.dt, a);
            q.renderOpacity = common.opacity;
            q.renderSize = common.size;
            if (!p.alphaAlternate)
                q.alpha2 = 1;
            out.push_back(q);
        }
    }
};

// ----------------------------------------------------------- render_rope (56) ---
struct RopePayload
{
    int32_t subdivisionCount = 3, orientation = -1;
    float texelSize = 4, textureScrollRate = 0, textureOffset = 0;
    int32_t scaleCPStart = -1, scaleCPEnd = -1;
    uint8_t scaleTextureByCPDistance = 0, scaleScrollByCPDistance = 0, scaleOffsetByCPDistance = 0,
            scaleTextureByParticleDistance = 0;
    uint8_t twistOverlapWorkaround = 1, twistSquish = 0, pad22[2]{};
    int32_t cullControlPoint = -1, cullRecursionDepth = -1;
    float erosionHardness = 0;
    uint8_t alphaAlternate = 0, randomTextureOffset = 0, pad32[2]{};
    float randomTextureOffsetRange = 1000;
};
static_assert(sizeof(RopePayload) == 56);
// orientation (+0x4), twist flags (+0x20/+0x21) and erosion (+0x2c) are not read by
// any inspected native render path. The bridge converts rc.extra.ropes of the same
// (instance, renderer) into camera-facing strip quads with the carrier layer's material.
class RenderRope final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<RopePayload>(payload);
        LayerSpec layer;
        auto &c = layer.leaf;
        SharedLeaf(c, d.element, Common{});
        c.animation = {0, false};
        layer.name = d.element.name + " (rope)";
        d.layers.push_back(std::move(layer));
        d.drawKinds |= EfctNativeDraw::KindRope;
        if (p.scaleTextureByParticleDistance)
            d.notes.push_back("render_rope: texture tracking of first-particle travel not applied");
        if (p.randomTextureOffset)
            d.notes.push_back("render_rope: random texture offset uses a fixed per-instance value");
        d.notes.push_back("render_rope: spline subdivision drawn as Catmull-Rom (native t-table unverified)");
    }
    void Render(RenderContext &rc, float strength) const override
    {
        const auto p = ReadPayload<RopePayload>(payload);
        const auto &s = rc.particles;
        if (s.Count() < 2 || CulledByControlPoint(rc, p.cullControlPoint, p.cullRecursionDepth))
            return;
        EfctNativeDraw::Rope rope;
        rope.source = rc.Source();
        rope.material = rc.element.material;
        rope.subdivisions = std::max(1, p.subdivisionCount); // postload forces >= 1
        rope.orientation = uint32_t(p.orientation);
        rope.texelSize = std::isfinite(p.texelSize) && p.texelSize > 0 ? p.texelSize : 1.f; // postload: <= 0 -> 1
        rope.scrollRate = Finite(p.textureScrollRate, -1000000, 1000000, 0);
        // unverified: native uses ctx.randomOffset = rand01*range drawn at context init;
        // the preview takes a fixed per-instance table value.
        rope.textureOffset = p.randomTextureOffset ? RandomStream::At(rc.instance * 2654435761u + rc.renderer) *
                                                         Finite(p.randomTextureOffsetRange, -1000000, 1000000, 0)
                                                   : Finite(p.textureOffset, -1000000, 1000000, 0);
        rope.time = rc.now;
        if (p.scaleCPStart >= 0 && p.scaleCPEnd >= 0 &&
            (p.scaleTextureByCPDistance || p.scaleScrollByCPDistance || p.scaleOffsetByCPDistance))
        {
            const float dist = Length(Sub(rc.cps[p.scaleCPEnd].position, rc.cps[p.scaleCPStart].position));
            const float factor = p.scaleTextureByCPDistance
                                     ? 1.f / (rope.texelSize * dist + std::numeric_limits<float>::epsilon())
                                     : 1.f / rope.texelSize;
            if (p.scaleTextureByCPDistance)
                rope.vPerUnit = factor; // texture spans the CP distance once
            // unverified: GPU path scroll *= dist/materialWidth*texelFactor and offset +=
            // offset*dist/materialWidth; the drawer divides by material width afterwards.
            if (p.scaleScrollByCPDistance)
                rope.scrollRate *= dist * factor;
            if (p.scaleOffsetByCPDistance)
                rope.textureOffset += rope.textureOffset * dist;
        }
        rope.payload.assign(payload.begin(), payload.end());
        const float a = std::clamp(strength, 0.f, 1.f);
        rope.points.reserve(s.Count());
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            EfctNativeDraw::RopePoint pt;
            pt.position = s.V(XYZ, i);
            pt.radius = Finite(s.F(Radius, i), 0, 1000000, 0);
            pt.rgba = ParticleColor(s, i, a, p.alphaAlternate != 0);
            pt.roll = Finite(s.F(Roll, i), -1e6f, 1e6f, 0);
            pt.creationTime = s.F(CreationTime, i);
            if (std::isfinite(pt.position[0]) && std::isfinite(pt.position[1]) && std::isfinite(pt.position[2]))
                rope.points.push_back(pt);
        }
        if (rope.points.size() >= 2)
            rc.extra.ropes.push_back(std::move(rope));
    }
};

// --------------------------------------------------- Render light source (24) ---
struct LightPayload
{
    float colorScale = 1;
    uint8_t colorScaleByAlpha = 0, pad05[3]{};
    float radiusScale = 1;
    uint8_t isCockpitLight = 0, pad0d[3]{};
    float priorityMultiplier = 1, falloffHalfwayFraction = .3f;
};
static_assert(sizeof(LightPayload) == 24);
// The preview has no deferred/dynamic lighting: lights are drawn as additive glow
// billboards (modules/ReIgnite/efct_render_bridge.cpp); scene geometry is not lit by them.
class RenderLightSource final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        d.drawKinds |= EfctNativeDraw::KindLight;
        d.notes.push_back("Render light source: drawn as glow billboards (no dynamic lighting in preview)");
    }
    void Render(RenderContext &rc, float strength) const override
    {
        const auto p = ReadPayload<LightPayload>(payload);
        const auto &s = rc.particles;
        // Native: record capacity is shared by all systems (batch counter < 0x200); preview cap per renderer.
        const uint32_t n = std::min<uint32_t>(s.Count(), 512);
        for (uint32_t i = 0; i < n; ++i)
        {
            EfctNativeDraw::Light l;
            l.source = rc.Source();
            l.position = s.V(XYZ, i);
            float k = std::abs(p.colorScale);
            if (p.colorScaleByAlpha)
                k *= s.F(Alpha, i);
            k *= std::clamp(strength, 0.f, 1.f); // unverified: renderer strength applied to intensity
            const auto &t = s.V(Tint, i);
            for (size_t c = 0; c < 3; ++c)
            {
                const float v = t[c] * k;
                l.color[c] = std::isfinite(v) && v > 0 ? std::sqrt(v) : 0.f;
            }
            l.radius = Finite(s.F(Radius, i) * p.radiusScale, 0, 1000000, 0);
            l.falloff = p.falloffHalfwayFraction;
            l.priority = p.priorityMultiplier;
            l.cockpit = p.isCockpitLight != 0;
            if (std::isfinite(l.position[0]) && std::isfinite(l.position[1]) && std::isfinite(l.position[2]) &&
                l.radius > 0)
                rc.extra.lights.push_back(l);
        }
    }
};

// -------------------------------------------------------- Render models (808) ---
struct ModelPayload
{
    char model[256]{};
    uint8_t animated = 0, pad101[3]{};
    float animationRate = 30;
    uint8_t scaleRateByField = 0, pad109[3]{};
    int32_t rateScaleField = 10;
    uint8_t orientZToNormal = 0, pad111[3]{};
    float modelYaw = 0, modelPitch = 0, modelRoll = 0;
    int32_t skin = 0;
    char activity[256]{};
    char sequenceName[256]{};
    uint8_t useControlPoint0 = 0, drawAtControlPoint0 = 0, useControlPoint0Copy = 0, updateLightingWhileMoving = 1;
};
static_assert(sizeof(ModelPayload) == 808);
// Drawn through the ReSearch model viewer path (scene_view), which resolves the
// sequence (activity > sequence name > per-particle attr13 index) and evaluates the
// native cycle from time/rate (see EfctNativeDraw::Model).
class RenderModels final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<ModelPayload>(payload);
        d.drawKinds |= EfctNativeDraw::KindModel;
        if (FixedString(payload, 0, 256).empty())
            d.notes.push_back("Render models: empty model path");
        // The game only animates through the per-record path when modelinfo
        // reports a material property (model_t+0x114 & 8)
        // holds; otherwise the batched static path ignores sequence/rate. The preview cannot test it.
        if (p.animated)
            d.notes.push_back(
                "Render models: animated whenever rate>0 (engine material-flag gate for the animated draw path not "
                "modelled)");
        if (!FixedString(payload, 0x124, 256).empty())
            d.notes.push_back(
                "Render models: activity picks the first matching sequence (engine weighted random choice not "
                "modelled)");
    }
    void Render(RenderContext &rc, float strength) const override
    {
        const auto p = ReadPayload<ModelPayload>(payload);
        const auto &s = rc.particles;
        const std::string model = FixedString(payload, 0, 256);
        if (model.empty())
            return;
        const std::string activity = FixedString(payload, 0x124, 256),
                          sequenceName = activity.empty() ? FixedString(payload, 0x224, 256) : std::string();
        constexpr float deg = std::numbers::pi_v<float> / 180.f;
        const Basis3 modelSpace = AngleBasis(p.modelPitch * deg, p.modelYaw * deg,
                                             p.modelRoll * deg); // PostLoad AngleMatrix(+0x118,+0x114,+0x11c)
        const bool fromCP0 =
            p.useControlPoint0 != 0; // PostLoad copies +0x324 to +0x326 (skips per-particle orientation)
        const float a = std::clamp(strength, 0.f, 1.f);
        const uint32_t field = uint32_t(std::clamp(p.rateScaleField, 0, int32_t(AttrCount) - 1));
        const auto &cp0 = rc.cps[0];
        const uint32_t n = std::min<uint32_t>(s.Count(), 1024); // preview cap; native batches 128 per call
        for (uint32_t i = 0; i < n; ++i)
        {
            EfctNativeDraw::Model m;
            m.source = rc.Source();
            m.model = model;
            m.activity = activity;
            m.sequenceName = sequenceName;
            m.skin = int32_t(uint16_t(p.skin));
            m.origin = (fromCP0 || p.drawAtControlPoint0)
                           ? cp0.position
                           : s.V(XYZ, i); // unverified: +0x325 is also gated by particles+0x6e0 bit0
            Basis3 orient;
            if (fromCP0)
                orient = {cp0.forward, Mul(cp0.right, -1.f), cp0.up};
            else
            {
                orient = AngleBasis(s.F(Pitch, i), s.F(Yaw, i), s.F(Roll, i)); // Euler(pitch 20, yaw 12, roll 4)
                if (p.orientZToNormal)
                {
                    // unverified: basis with up = normal (attr 21), rolled by attr 19.
                    const Vec3 up = Normalize(s.V(Normal, i));
                    const Vec3 ref = std::abs(up[2]) < .999f ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                    const Vec3 fwd = Normalize(Cross(Cross(up, ref), up), {1, 0, 0});
                    const Vec3 left = Cross(up, fwd);
                    const float r = s.F(NormalRoll, i), c = std::cos(r), sn = std::sin(r);
                    const Basis3 normal{{Add(Mul(fwd, c), Mul(left, sn)), Add(Mul(left, c), Mul(fwd, -sn)), up}};
                    orient = Compose(normal, orient);
                }
            }
            m.basis = Compose(orient, modelSpace);
            m.scale = Finite(s.F(Radius, i), 0, 1000000, 0);
            // rate = +0x100 ? +0x104 : 0, times attr[+0x10c] (x lane) when +0x108.
            float rate = p.animated ? p.animationRate : 0.f;
            if (p.scaleRateByField)
                rate *= IsVector(field) ? s.V(field, i)[0] : s.F(field, i);
            m.rate = Finite(rate, -1e6f, 1e6f, 0);
            m.time = rc.now; // collection clock col+0x50, not the particle age
            // No resolved name -> (int)attr13 (record +0x3e); out-of-range indices clamp to 0 in the drawer.
            const float seq1 = s.F(Sequence1, i);
            m.sequence = sequenceName.empty() && activity.empty()
                             ? (std::isfinite(seq1) && std::abs(seq1) < 2e9f ? int32_t(seq1) : 0)
                             : -1;
            const float body = s.F(Sequence, i);
            m.body =
                std::isfinite(body) && body >= 0 && body < 32768.f ? int32_t(body) : -1; // (short)attr9 -> bodypart
            m.tint = ParticleColor(s, i, a, true); // alpha = alpha*alpha2 (parent-system fade not modelled)
            bool ok = m.scale > 0;
            for (float v : m.origin)
                ok = ok && std::isfinite(v);
            if (ok)
                rc.extra.models.push_back(std::move(m));
        }
    }
};

// ----------------------------------------------------------- Emit Decal (136) ---
struct DecalPayload
{
    float emissionDistance = 100;
    uint8_t randomizeOrientation = 1, useCollisionNormal = 1, pad06[2]{};
    uint8_t materialBlock[4][32]{};
};
static_assert(sizeof(DecalPayload) == 136);
// Decal material names are relocated page pointers inside the payload. When the
// loader attaches them as Operator::strings (vector of {payload offset, text},
// the pairs efct_interchange_json emits as payloadStrings) they are used; until
// then the element material is the fallback.
template <class Op> inline std::vector<std::string> DecalMaterials(const Op &op)
{
    std::vector<std::string> out;
    if constexpr (requires { op.strings; })
    {
        for (const auto &entry : op.strings)
        {
            const auto offset = size_t(entry.first);
            if (offset >= 8 && offset <= 0x68 && (offset - 8) % 32 == 0)
            {
                std::string lower;
                for (char ch : entry.second)
                    lower.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
                if (lower.find("decals") != std::string::npos)
                    out.push_back(entry.second);
            }
        }
    }
    else
        (void)op;
    return out;
}
template <class Op> inline bool HasPayloadStrings(const Op &op)
{
    if constexpr (requires { op.strings; })
        return true;
    else
    {
        (void)op;
        return false;
    }
}
// cl_decal_alwayswhite registered default "1": it forces FX decal
// RGB to white, keeping the particle alpha. Set false to preview the particle tint instead.
inline constexpr bool kDecalAlwaysWhite = true;
inline constexpr float kDecalBackoff = 4.f; // cl_decal_backoff default "4"
class EmitDecal final : public Operator
{
  public:
    // One carrier layer per resolved "decals" material (local layer index = native material slot).
    void Declare(DeclareContext &d) override
    {
        const auto materials = DecalMaterials(*this);
        auto add = [&](const std::string &material, size_t k) {
            LayerSpec layer;
            auto &c = layer.leaf;
            SharedLeaf(c, d.element, Common{});
            c.animation = {0, false};
            if (!material.empty())
                c.material = material;
            layer.name =
                d.element.name + " (decal" + (materials.size() > 1 ? " " + std::to_string(k + 1) : std::string()) + ")";
            d.layers.push_back(std::move(layer));
        };
        if (!materials.empty())
            for (size_t k = 0; k < materials.size() && k < 4; ++k)
                add(materials[k], k);
        else
        {
            add({}, 0);
            if (!HasPayloadStrings(*this) || strings.empty())
                d.notes.push_back("Emit Decal: decal material strings unresolved, element material used");
        }
        d.drawKinds |= EfctNativeDraw::KindDecal;
        d.notes.push_back(
            "Emit Decal: persistent world decals (cap 256) on the preview ground plane; random orientation angle is "
            "preview-deterministic");
    }
    // Renderer per-simulation-step hook, ungated.
    void PostSimulate(SimContext &ctx, EfctNativeDraw::Source source) override
    {
        if (!ctx.decals)
            return;
        const auto p = ReadPayload<DecalPayload>(payload);
        auto &s = ctx.particles;
        const auto materials = DecalMaterials(*this);
        const size_t count = std::min<size_t>(materials.size(), 4);
        uint32_t slot = 0;
        std::string material;
        if (count)
        {
            slot = std::min<uint32_t>(uint32_t(float(count) * ctx.random.Next()), uint32_t(count - 1));
            material = materials[slot];
        } // col+0x700 stream, once per call
        else if (!strings.empty())
            return; // strings present but none is a "decals" material: native count 0 -> nothing
        else
            material = ctx.element.material; // fallback while strings are unresolved (no random consumed)
        const float distance = Finite(p.emissionDistance, 0, 1000000, 100);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            if (s.U(DecalFlag, i) != 0)
                continue;
            s.SetU(DecalFlag, i, 1); // set before the decal call: a failed trace is not retried
            const Vec3 xyz = s.V(XYZ, i);
            const Vec3 dir = Normalize(Sub(xyz, s.V(PrevXYZ, i)), {0, 0, -1});
            // trace xyz - dir*cl_decal_backoff -> xyz + dir*emissionDistance.
            Vec3 hit;
            if (!TraceGround(Sub(xyz, Mul(dir, kDecalBackoff)), dir, distance + kDecalBackoff, hit,
                             ctx.env.groundHeight))
                continue;
            EfctNativeDraw::Decal dc;
            dc.source = source;
            dc.layer = slot;
            dc.material = material;
            dc.position = hit;
            dc.created = ctx.worldTime;
            dc.normal = p.useCollisionNormal ? Vec3{0, 0, 1} : Mul(dir, -1.f);
            const float r = s.F(Radius, i);
            dc.radius = std::isfinite(r) && r > 0 ? std::min(r, 1000000.f) : 1.f; // R_DecalShoot: scale<=0 -> 1
            if (p.randomizeOrientation)
            {
                // Engine RNG (not the particle stream) picks theta in [-pi,pi]; preview derives it from id+tick.
                const float theta = (RandomStream::At(s.U(ParticleID, i) + uint32_t(ctx.tick) * 0x11u) * 2.f - 1.f) *
                                    std::numbers::pi_v<float>;
                Vec3 n = dc.normal;
                n = Normalize(n, {0, 0, 1});
                const Vec3 t = Normalize(Cross(std::abs(n[2]) < .999f ? Vec3{0, 0, 1} : Vec3{1, 0, 0}, n), {1, 0, 0});
                const Vec3 b = Cross(n, t);
                dc.saxis = Add(Mul(t, std::cos(theta)), Mul(b, std::sin(theta)));
                dc.hasSAxis = true;
            }
            const auto &t = s.V(Tint, i);
            const float k = Finite(std::abs(s.F(ColorScale, i)), 0, 1000000, 1);
            dc.rgba = {kDecalAlwaysWhite ? 1.f : Clamp01(t[0] * k), kDecalAlwaysWhite ? 1.f : Clamp01(t[1] * k),
                       kDecalAlwaysWhite ? 1.f : Clamp01(t[2] * k), Clamp01(s.F(Alpha, i))};
            ctx.decals->Add(std::move(dc));
        }
    }
};

// ------------------------------------------------ render_screen_velocity_rotate ---
struct ScreenVelocityRotatePayload
{
    float rotateRateDegrees = 0, forwardDegrees = -90;
}; // +0x0 dead at runtime
static_assert(sizeof(ScreenVelocityRotatePayload) == 8);
// Render-time roll writer: roll = atan2(dy, dx) + forward, from the view-space
// x/y (view rows X/Y with translation, no perspective divide) of XYZ and prevXYZ.
// It draws nothing. The preview view is the viewer camera (env.player/playerForward);
// unverified: Source view axes taken as right = forward x Z-up, up = right x forward.
class RenderScreenVelocityRotate final : public Operator
{
  public:
    void Render(RenderContext &rc, float) const override
    {
        const auto p = ReadPayload<ScreenVelocityRotatePayload>(payload);
        // The renderer writes particle attr 4 natively; the store is the system's own
        // (non-const) object and later renderers in authored order see the new roll.
        auto &s = const_cast<ParticleStore &>(rc.particles);
        const Vec3 fwd = Normalize(rc.env.playerForward, {1, 0, 0});
        const Vec3 right = Normalize(Cross(fwd, {0, 0, 1}), {0, -1, 0});
        const Vec3 up = Cross(right, fwd);
        const float forward = p.forwardDegrees * (std::numbers::pi_v<float> / 180.f);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 c = Sub(s.V(XYZ, i), rc.env.player), q = Sub(s.V(PrevXYZ, i), rc.env.player);
            const float x = Dot(c, right);
            if (!std::isfinite(x))
                continue;
            s.F(Roll, i) = std::atan2(Dot(c, up) - Dot(q, up), x - Dot(q, right)) + forward;
        }
    }
};

// --------------------------------------------------------------- render_scripts ---
// Emits a render command for a script render handle set from script; the preview
// has no script handles, so nothing is drawn (matches native with no handle).
class RenderScripts final : public Operator
{
};

inline void Register(Registry &r)
{
    r.Add<RenderAnimatedSprites>(Group::Renderer, "render_animated_sprites"); // replaces OpsCore's partial version
    r.Add<RenderSpriteTrail>(Group::Renderer, "render_sprite_trail");
    r.Add<RenderRope>(Group::Renderer, "render_rope");
    r.Add<RenderLightSource>(Group::Renderer, "Render_light_source");
    r.Add<RenderModels>(Group::Renderer, "Render_models");
    r.Add<EmitDecal>(Group::Renderer, "Emit_Decal");
    r.Add<RenderScreenVelocityRotate>(Group::Renderer, "render_screen_velocity_rotate");
    r.Add<RenderScripts>(Group::Renderer, "render_scripts");
}
}
