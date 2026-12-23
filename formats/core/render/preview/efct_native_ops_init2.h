// Native EFCT operators: family Init2. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_native_noise.h>
#include <xmmintrin.h>
namespace EfctNative::OpsInit2
{
namespace detail
{
// Single-precision SSE scalar ops (matches the legacy native-verified kernels bit for bit).
inline float SAdd(float a, float b)
{
    return _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SSub(float a, float b)
{
    return _mm_cvtss_f32(_mm_sub_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SMul(float a, float b)
{
    return _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SDiv(float a, float b)
{
    return _mm_cvtss_f32(_mm_div_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SSqrt(float a)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(a)));
}
inline float SLerp(float a, float b, float t)
{
    return SAdd(SMul(SSub(b, a), t), a);
}
inline float Clamp01(float v)
{
    return v < 0.f ? 0.f : (v > 1.f ? 1.f : v);
}
inline bool ValidScalar(int32_t a)
{
    return a >= 0 && uint32_t(a) < AttrCount && !IsVector(uint32_t(a));
}
inline bool ValidAttr(int32_t a)
{
    return a >= 0 && uint32_t(a) < AttrCount;
}
inline bool IsAlphaField(int32_t a)
{
    return a == int32_t(Alpha) || a == int32_t(Alpha2);
} // native mask 0x10080
inline bool IsIntField(int32_t a)
{
    return a == int32_t(ParticleID) || a == int32_t(HitboxIndex);
} // native mask 0x4800

// Scalar noise core / atan2: shared single copy in efct_native_noise.h.
inline float Noise(const Vec3 &p)
{
    return EfctNative::Noise::ScalarNoise(p);
}
inline float Atan2(float y, float x)
{
    return EfctNative::Noise::Atan2(y, x);
}
inline Vec3 NormalizeExact(Vec3 v)
{
    const float length = SSqrt(SAdd(SAdd(SMul(v[0], v[0]), SMul(v[1], v[1])), SMul(v[2], v[2])));
    if (!(length > 0) || !std::isfinite(length))
        return {1, 0, 0}; // unverified: native divides by max(|v|,eps); degenerate input -> +X
    const float inverse = SDiv(1, length);
    for (float &a : v)
        a = SMul(a, inverse);
    return v;
}
// Canonical perpendicular basis vector for unit n.
inline Vec3 Perpendicular(const Vec3 &n)
{
    const float x = SAdd(SMul(SSub(1, n[2]), SSub(SMul(n[1], n[1]), 0)), n[2]);
    auto r = NormalizeExact({x, 0, -n[0]});
    const float dot = SAdd(SAdd(SMul(n[0], r[0]), SMul(r[1], n[1])), SMul(r[2], n[2]));
    for (size_t i = 0; i < 3; ++i)
        r[i] = SSub(r[i], SMul(n[i], dot));
    return NormalizeExact(r);
}
// Normal (attr 21) + signed roll of `right` about it (attr 19).
inline std::pair<Vec3, float> EncodeNormal(const Vec3 &forward, const Vec3 &right)
{
    const auto n = NormalizeExact(forward);
    const auto r = Perpendicular(n);
    const float crossX = SSub(SMul(n[1], r[2]), SMul(n[2], r[1])), crossY = SSub(SMul(n[2], r[0]), SMul(n[0], r[2])),
                crossZ = SSub(SMul(n[0], r[1]), SMul(n[1], r[0]));
    const float sine = -SAdd(SAdd(SMul(crossX, right[0]), SMul(crossY, right[1])), SMul(crossZ, right[2]));
    const float cosine = SAdd(SAdd(SMul(right[1], r[1]), SMul(right[0], r[0])), SMul(right[2], r[2]));
    return {n, Atan2(sine, cosine)};
}

// CP-local coordinates (inverse of ControlPoint::Local for an orthonormal frame).
inline Vec3 ToLocal(const ControlPoint &c, const Vec3 &world)
{
    const Vec3 d = Sub(world, c.position);
    return {Dot(d, c.forward), -Dot(d, c.right), Dot(d, c.up)};
}
// Trace fraction from a to b.
// preview world: ground plane only (environment ground height); anything else is open space.
inline float TraceFraction(const Vec3 &a, const Vec3 &b, float ground)
{
    const float za = a[2] - ground, zb = b[2] - ground;
    if ((za > 0.f && zb < 0.f) || (za < 0.f && zb > 0.f))
        return za / (za - zb);
    return 1.f;
}
}

// ---- Clamp Vector (operators; corpus records live in initializer lists) ----
struct ClampVectorPayload
{
    int32_t field = 0;
    Vec3 minimum{0, 0, 0}, maximum{1, 1, 1};
};
static_assert(sizeof(ClampVectorPayload) == 28);
class ClampVector final : public Operator
{
    void Apply(SimContext &ctx, uint32_t first, uint32_t count, float strength) const
    {
        const auto p = ReadPayload<ClampVectorPayload>(payload, ClampVectorPayload{});
        if (!detail::ValidAttr(p.field))
            return;
        const uint32_t a = uint32_t(p.field);
        auto &s = ctx.particles;
        auto c = [&](float v, size_t k) {
            return v < p.minimum[k] ? p.minimum[k] : (v > p.maximum[k] ? p.maximum[k] : v);
        }; // min-first test (native)
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (IsVector(a))
            {
                auto &v = s.V(a, i);
                for (size_t k = 0; k < 3; ++k)
                    v[k] = v[k] + (c(v[k], k) - v[k]) * strength;
            }
            else
            {
                float &v = s.F(a, i);
                v = v + (c(v, 0) - v) * strength;
            } // unverified: native treats the field as 3-component SoA; scalar fields clamp with the x bounds
        }
    }

  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<ClampVectorPayload>(payload, ClampVectorPayload{});
        return detail::ValidAttr(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<ClampVectorPayload>(payload, ClampVectorPayload{});
        // Operator-only class: the engine drops initializer-list Clamp Vector records at load.
        if (detail::ValidAttr(p.field) && !IsVector(uint32_t(p.field)))
            d.notes.push_back("Clamp Vector: scalar field " + std::to_string(p.field) + " clamped with x bounds");
    }
    void Operate(SimContext &ctx, float strength) override { Apply(ctx, 0, ctx.particles.Count(), strength); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        Apply(ctx, first, count, strength);
    } // unverified (see Declare note)
};

// ---- Inherit Initial Value From Parent Particle (initializers, 16 bytes) ----
struct InheritFromParentPayload
{
    float scale = 1;
    int32_t field = 3, increment = 1;
    uint8_t random = 0, pad[3]{};
};
static_assert(sizeof(InheritFromParentPayload) == 16);
class InheritInitialValueFromParentParticle final : public Operator
{
    uint32_t state = 0; // persistent parent index (native per-instance context)
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<InheritFromParentPayload>(payload, InheritFromParentPayload{});
        return detail::ValidAttr(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<InheritFromParentPayload>(payload, InheritFromParentPayload{});
        const ParticleStore *parent = ctx.system.ParentParticles();
        if (!parent || parent->Count() == 0 || !detail::ValidAttr(p.field))
            return;
        const uint32_t a = uint32_t(p.field), last = parent->Count() - 1;
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            uint32_t idx = state;
            if (p.random)
                idx = uint32_t(float(last + 1) * ctx.random.Next());
            else if (idx > last)
                idx = 0;
            idx = std::min(idx, last);
            if (IsVector(a))
                s.V(a, i) = Mul(parent->V(a, idx), p.scale);
            else
            {
                float v = p.scale * parent->F(a, idx);
                if (detail::IsAlphaField(p.field))
                    v = detail::Clamp01(v);
                s.F(a, i) = v;
            }
            state = idx + uint32_t(p.increment);
        }
    }
};

// ---- Lifetime Pre Age Noise (initializers, 36 bytes) ----
struct LifetimePreAgeNoisePayload
{
    uint8_t absolute = 0, invert = 0, pad[2]{};
    float timeOffset = 0, ageMin = 0, ageMax = 1, timeScale = 1, positionScale = 1;
    Vec3 positionOffset{};
};
static_assert(sizeof(LifetimePreAgeNoisePayload) == 36);
class LifetimePreAgeNoise final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        using namespace detail;
        const auto p = ReadPayload<LifetimePreAgeNoisePayload>(payload, LifetimePreAgeNoisePayload{});
        const float factor = p.absolute ? 1.f : .5f, range = SSub(p.ageMax, p.ageMin);
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float t = SMul(SAdd(s.F(CreationTime, i), p.timeOffset), p.timeScale);
            const auto &pos = s.V(XYZ, i);
            Vec3 q;
            for (size_t k = 0; k < 3; ++k)
                q[k] = SAdd(SMul(SAdd(pos[k], p.positionOffset[k]), p.positionScale), t);
            float n = Noise(q);
            if (p.absolute)
                n = std::bit_cast<float>(std::bit_cast<uint32_t>(n) & 0x7fffffffu);
            if (p.invert)
                n = SSub(1.f, n);
            float v = SAdd(SAdd(SMul(SMul(range, factor), n), SMul(SSub(1.f, factor), range)), p.ageMin);
            v = Clamp01(v);
            s.F(CreationTime, i) = SSub(s.F(CreationTime, i), SMul(v, s.F(Lifetime, i)));
        }
    }
};

// ---- Normal Align to CP (initializers, 28 bytes) ----
struct NormalAlignToCPPayload
{
    int32_t controlPoint = 0;
    uint8_t unused[24]{};
};
static_assert(sizeof(NormalAlignToCPPayload) == 28);
class NormalAlignToCP final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Normal) | AttrBit(NormalRoll); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<NormalAlignToCPPayload>(payload, NormalAlignToCPPayload{});
        const auto &cp = ctx.cps[std::clamp(p.controlPoint, 0, 63)];
        const auto [n, roll] = detail::EncodeNormal(cp.forward, cp.right);
        for (uint32_t i = first; i < first + count; ++i)
        {
            ctx.particles.V(Normal, i) = n;
            ctx.particles.F(NormalRoll, i) = roll;
        }
    }
};

// ---- Position Along Path Random (initializers, 28 bytes) ----
struct PositionAlongPathRandomPayload
{
    float maxDistance = 0;
    int32_t startCP = 0, endCP = 0, bulgeControl = 0;
    float bulge = 0, midPoint = .5f;
    uint8_t randomCPs = 0, pad[3]{};
};
static_assert(sizeof(PositionAlongPathRandomPayload) == 28);
class PositionAlongPathRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<PositionAlongPathRandomPayload>(payload, PositionAlongPathRandomPayload{});
        p.startCP = std::clamp(p.startCP, 0, 63);
        p.endCP = std::clamp(p.endCP, 0, 63); // postload
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            int32_t a = p.startCP, b = p.endCP;
            if (p.randomCPs)
            {
                const int32_t k = int32_t(float(p.endCP - p.startCP) * ctx.random.Next()) + p.startCP + 1;
                a = k - 1;
                b = k;
            }
            // CalculatePathValues
            const float ct = s.F(CreationTime, i);
            const Vec3 S = ctx.cps.PositionAtTime(a, ct), E = ctx.cps.PositionAtTime(b, ct);
            const Vec3 d = Sub(E, S);
            Vec3 M = Add(S, Mul(d, p.midPoint));
            if (p.bulgeControl == 0)
            {
                for (size_t k = 0; k < 3; ++k)
                    M[k] += (p.bulge - (-p.bulge)) * RandomStream::At(ctx.random.seed + uint32_t(k)) + (-p.bulge);
            } // seed+k, counter not advanced (native)
            else if (p.bulgeControl == 1 || p.bulgeControl == 2)
            {
                const Vec3 &fwd = ctx.cps[p.bulgeControl == 1 ? a : b].forward;
                const float len = Length(d), fl = Length(fwd);
                const Vec3 dir = len > 0 ? Mul(d, 1.f / len) : Vec3{};
                if (fl > 0)
                    M = Add(M, Mul(fwd, (len * p.bulge * (1.f - std::abs(Dot(fwd, dir)))) / fl));
            }
            const float t = ctx.random.Next();
            Vec3 pos;
            for (size_t k = 0; k < 3; ++k)
            {
                const float l0 = S[k] + (M[k] - S[k]) * t, l1 = M[k] + (E[k] - M[k]) * t;
                pos[k] = l0 + (l1 - l0) * t;
            }
            for (size_t k = 0; k < 3; ++k)
                pos[k] += 2.f * p.maxDistance * ctx.random.Next() - p.maxDistance;
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = pos; // native writes prev only with init flag 4 (new-particle pass)
        }
    }
};

// ---- Position From Parent Particles (initializers, 12 bytes) ----
struct PositionFromParentParticlesPayload
{
    float velocityScale = 0;
    uint8_t random = 0, pad[3]{};
    int32_t increment = 1;
};
static_assert(sizeof(PositionFromParentParticlesPayload) == 12);
class PositionFromParentParticles final : public Operator
{
    uint32_t state = 0;

  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<PositionFromParentParticlesPayload>(payload, PositionFromParentParticlesPayload{});
        auto &s = ctx.particles;
        const ParticleStore *parent = ctx.system.ParentParticles();
        if (!parent)
        {
            for (uint32_t i = first; i < first + count; ++i)
            {
                s.V(XYZ, i) = {};
                s.V(PrevXYZ, i) = {};
            }
            return;
        } // unverified: BSS vector 0x167215060 taken as origin
        if (parent->Count() == 0)
        {
            for (uint32_t i = first; i < first + count; ++i)
                s.Kill(i);
            return;
        }
        const uint32_t last = parent->Count() - 1;
        const float now = ctx.now;
        const float prevTime = now - ctx.system.ParentPrevDt(); // parent+0x64 (parent last dt)
        for (uint32_t i = first; i < first + count; ++i)
        {
            uint32_t idx = state;
            if (p.random)
                idx = uint32_t(float(last + 1) * ctx.random.Next());
            else if (idx > last)
                idx = 0;
            idx = std::min(idx, last);
            const float ct = s.F(CreationTime, i);
            float f;
            if (prevTime == now)
                f = (ct - now < 0.f) ? 0.f : 1.f;
            else
                f = detail::Clamp01((ct - prevTime) / (now - prevTime));
            const Vec3 &pp = parent->V(PrevXYZ, idx);
            const Vec3 pos = Add(pp, Mul(Sub(parent->V(XYZ, idx), pp), f));
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = Add(pos, Mul(Sub(pp, pos), p.velocityScale));
            state = idx + uint32_t(p.increment);
        }
    }
};

// ---- Position Modify Warp Random (initializers, 40 bytes) ----
struct PositionModifyWarpRandomPayload
{
    Vec3 warpMin{1, 1, 1}, warpMax{1, 1, 1};
    int32_t controlPoint = 0;
    float transitionTime = 0, transitionStart = 0;
    uint8_t reverse = 0, useCount = 0, pad[2]{};
};
static_assert(sizeof(PositionModifyWarpRandomPayload) == 40);
class PositionModifyWarpRandom final : public Operator
{
    float startTime = 0;
    uint32_t counter = 0;

  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void Start(SimContext &ctx) override
    {
        startTime = ctx.now;
        counter = 0;
    } // unverified: context start time = system start, count base = 0
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<PositionModifyWarpRandomPayload>(payload, PositionModifyWarpRandomPayload{});
        auto &s = ctx.particles;
        const auto &cp = ctx.cps[p.controlPoint];
        for (uint32_t i = first; i < first + count; ++i)
        {
            Vec3 scale;
            if (p.transitionTime == 0.f)
            {
                for (size_t k = 0; k < 3; ++k)
                    scale[k] = p.warpMin[k] + (p.warpMax[k] - p.warpMin[k]) *
                                                  RandomStream::At(ctx.random.counter++ + 2u * ctx.random.seed);
            } // native index quirk: counter + 2*seed
            else
            {
                const Vec3 &a = p.reverse ? p.warpMax : p.warpMin;
                const Vec3 &b = p.reverse ? p.warpMin : p.warpMax;
                float t;
                if (!p.useCount)
                {
                    const float t0 = startTime + p.transitionStart, t1 = t0 + p.transitionTime,
                                ct = s.F(CreationTime, i);
                    t = (t0 == t1) ? (ct < t1 ? 0.f : 1.f) : detail::Clamp01((ct - t0) / p.transitionTime);
                }
                else
                {
                    const float t0 = p.transitionStart;
                    t = detail::Clamp01((float(counter) - t0) / p.transitionTime);
                    ++counter;
                }
                for (size_t k = 0; k < 3; ++k)
                    scale[k] = a[k] + (b[k] - a[k]) * t;
            }
            for (uint32_t attr : {uint32_t(XYZ), uint32_t(PrevXYZ)})
            {
                Vec3 l = detail::ToLocal(cp, s.V(attr, i));
                for (size_t k = 0; k < 3; ++k)
                    l[k] *= scale[k];
                s.V(attr, i) = cp.Local(l);
            }
        }
    }
};

// ---- Position from Parent Cache (initializers, 28 bytes; C_INIT_CreateFromPlaneCache) ----
struct PositionFromParentCachePayload
{
    Vec3 offsetMin{}, offsetMax{};
    uint8_t useOffset = 0, setNormal = 0, pad[2]{};
};
static_assert(sizeof(PositionFromParentCachePayload) == 28);
class PositionFromParentCache final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<PositionFromParentCachePayload>(payload, PositionFromParentCachePayload{});
        return 7u | (p.setNormal ? AttrBit(Normal) : 0u);
    }
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back(
            "Position from Parent Cache: preview has no parent plane cache; native empty-cache path (XYZ = prevXYZ = "
            "origin)");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        // No parent, or parent plane cache count < 1 (always, in the preview): XYZ = prevXYZ = 0.
        for (uint32_t i = first; i < first + count; ++i)
        {
            ctx.particles.V(XYZ, i) = {};
            ctx.particles.V(PrevXYZ, i) = {};
        }
    }
};

// ---- Remap Control Point to Scalar (initializer variant, 40 bytes) ----
struct RemapCPToScalarPayload
{
    int32_t controlPoint = 0, outputField = 3, inputComponent = 0;
    float inputMin = 0, inputMax = 1, outputMin = 0, outputMax = 1, startTime = -1, endTime = -1;
    uint8_t scaleInitial = 0, pad[3]{};
};
static_assert(sizeof(RemapCPToScalarPayload) == 40);
class RemapControlPointToScalar final : public Operator
{
    RemapCPToScalarPayload Load() const
    {
        auto p = ReadPayload<RemapCPToScalarPayload>(payload, RemapCPToScalarPayload{});
        p.inputComponent = std::clamp(p.inputComponent, 0, 2);
        if (detail::IsAlphaField(p.outputField))
        {
            p.outputMin = detail::Clamp01(p.outputMin);
            p.outputMax = detail::Clamp01(p.outputMax);
        }
        return p;
    }

  public:
    uint32_t WriteMask() const override
    {
        const auto p = Load();
        return detail::ValidScalar(p.outputField) ? AttrBit(uint32_t(p.outputField)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = Load();
        if (count == 0 || !detail::ValidScalar(p.outputField))
            return;
        auto &s = ctx.particles;
        const uint32_t out = uint32_t(p.outputField);
        const float x = ctx.cps.PositionAtTime(
            p.controlPoint, s.F(CreationTime, first))[size_t(p.inputComponent)]; // sampled once per call
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float ct = s.F(CreationTime, i);
            if (!((p.startTime <= ct && ct < p.endTime) || p.startTime == -1.f || p.endTime == -1.f))
                continue;
            float v = p.inputMin == p.inputMax
                          ? ((x - p.inputMax < 0.f) ? p.outputMin : p.outputMax)
                          : p.outputMin + (p.outputMax - p.outputMin) *
                                              detail::Clamp01((x - p.inputMin) / (p.inputMax - p.inputMin));
            if (p.scaleInitial)
                v *= s.F(out, i);
            s.F(out, i) = detail::IsIntField(p.outputField) ? float(int32_t(v)) : v;
        }
    }
};

// ---- Remap Initial Distance to Control Point to Scalar (initializers, 172 bytes) ----
#pragma pack(push, 1)
struct RemapInitialDistancePayload
{
    int32_t outputField = 3;
    float inputMin = 0, inputMax = 128, outputMin = 0, outputMax = 1;
    int32_t controlPoint = 0;
    uint8_t lineOfSight = 0;
    char collisionGroup[128]{'N', 'O', 'N', 'E'};
    uint8_t pad0[3]{};
    int32_t collisionGroupNumber = 0;
    float maxTraceLength = -1, losScale = 0;
    uint8_t scaleInitial = 0, activeRange = 0, pad1[2]{};
};
#pragma pack(pop)
static_assert(sizeof(RemapInitialDistancePayload) == 172);
class RemapInitialDistanceToControlPointToScalar final : public Operator
{
    RemapInitialDistancePayload Load() const
    {
        auto p = ReadPayload<RemapInitialDistancePayload>(payload, RemapInitialDistancePayload{});
        p.controlPoint = std::clamp(p.controlPoint, 0, 63);
        if (detail::IsAlphaField(p.outputField))
        {
            p.outputMin = detail::Clamp01(p.outputMin);
            p.outputMax = detail::Clamp01(p.outputMax);
        }
        return p;
    }

  public:
    uint32_t WriteMask() const override
    {
        const auto p = Load();
        return detail::ValidScalar(p.outputField) ? AttrBit(uint32_t(p.outputField)) : 0u;
    }
    void Declare(DeclareContext &d) override
    {
        if (Load().lineOfSight)
            d.notes.push_back(
                "Remap Initial Distance to CP: line-of-sight traces against the preview ground plane only");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = Load();
        if (!detail::ValidScalar(p.outputField))
            return;
        auto &s = ctx.particles;
        const uint32_t out = uint32_t(p.outputField);
        const Vec3 C = ctx.cps[p.controlPoint].position;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Vec3 &pos = s.V(XYZ, i);
            float d = Length(Sub(C, pos));
            if (p.activeRange && !(p.inputMin <= d && d <= p.inputMax))
                continue;
            if (p.lineOfSight)
            {
                Vec3 end = pos;
                if (p.maxTraceLength != -1.f && p.maxTraceLength < d)
                    end = Add(Mul(Normalize(pos, {0, 0, 0}), p.maxTraceLength),
                              C); // normalizes the absolute position (native/Source bug preserved)
                const float fraction = detail::TraceFraction(C, end, ctx.env.groundHeight);
                if (fraction != 1.f)
                    d *= fraction * p.losScale;
            }
            float v;
            if (p.inputMin == p.inputMax)
                v = (d - p.inputMax < 0.f) ? p.outputMin : p.outputMax;
            else
            {
                const float t = detail::Clamp01((d - p.inputMin) / (p.inputMax - p.inputMin));
                v = p.outputMin + t * (p.outputMax - p.outputMin);
            }
            if (p.scaleInitial)
                v *= s.F(out, i);
            s.F(out, i) = v;
        }
    }
};

// ---- Remap Particle Count to Scalar (initializers, 28 bytes) ----
struct RemapParticleCountPayload
{
    int32_t reserved = 0, outputField = 3, inputMin = 0, inputMax = 10;
    float outputMin = 0, outputMax = 1;
    uint8_t scaleInitial = 0, activeRange = 0, fromEnd = 0, pad = 0;
};
static_assert(sizeof(RemapParticleCountPayload) == 28);
class RemapParticleCountToScalar final : public Operator
{
    int32_t counter = 0; // particles emitted so far (native per-instance context)
    RemapParticleCountPayload Load() const
    {
        auto p = ReadPayload<RemapParticleCountPayload>(payload, RemapParticleCountPayload{});
        if (detail::IsAlphaField(p.outputField))
        {
            p.outputMin = detail::Clamp01(p.outputMin);
            p.outputMax = detail::Clamp01(p.outputMax);
        }
        return p;
    }

  public:
    uint32_t WriteMask() const override
    {
        const auto p = Load();
        return detail::ValidScalar(p.outputField) ? AttrBit(uint32_t(p.outputField)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = Load();
        if (!detail::ValidScalar(p.outputField))
            return;
        auto &s = ctx.particles;
        const uint32_t out = uint32_t(p.outputField);
        int32_t lo, hi;
        if (p.fromEnd)
        {
            const int32_t active = int32_t(s.Count());
            lo = active - p.inputMin - 1;
            hi = active - p.inputMax - 1;
            if (p.activeRange && lo < counter)
                return;
        }
        else
        {
            lo = p.inputMin;
            hi = p.inputMax;
            if (p.activeRange && p.inputMax < counter)
                return;
        }
        float range = float(hi) - float(lo);
        if (range == 0.f)
            range = .1f;
        for (uint32_t i = first; i < first + count; ++i)
        {
            float t = (float(counter) - float(lo)) / range;
            if (!p.activeRange || (0.f <= t && t <= 1.f))
            {
                t = detail::Clamp01(t);
                float v = p.outputMin + t * (p.outputMax - p.outputMin);
                if (p.scaleInitial)
                    v *= s.F(out, i);
                s.F(out, i) = detail::IsIntField(p.outputField) ? float(int32_t(v)) : v;
            }
            ++counter;
        }
    }
};

// ---- Remap World CP to Screen CP (initializer class; corpus also lists it as an operator) ----
struct RemapWorldCPToScreenCPPayload
{
    int32_t inputCP = 0, outputCP = -1;
    float maxScreen = 1000;
};
static_assert(sizeof(RemapWorldCPToScreenCPPayload) == 12);
class RemapWorldCPToScreenCP final : public Operator
{
    void Compute(SimContext &ctx) const
    {
        auto p = ReadPayload<RemapWorldCPToScreenCPPayload>(payload, RemapWorldCPToScreenCPPayload{});
        if (p.inputCP == p.outputCP)
            p.outputCP = -1; // postload
        if (p.outputCP < 0)
            return;
        const Vec3 w = ctx.cps[p.inputCP].position;
        // View vfunc 0xE8 (world->clip) projected by, viewport size view vfunc 0xE0 (host Environment
        // view).
        float screenW = ctx.env.screenWidth, screenH = ctx.env.screenHeight;
        bool behind;
        float sx = 0, sy = 0;
        if (ctx.env.hasView)
        {
            Vec3 sc;
            behind = ctx.env.ProjectToScreen(w, sc);
            sx = sc[0];
            sy = sc[1];
        }
        else
        { // host supplied no view: player camera (env.player/playerForward), 90-degree horizontal FOV, 1920x1080
            screenW = 1920.f;
            screenH = 1080.f;
            const float tanHalfH = 1.f, tanHalfV = tanHalfH * screenH / screenW;
            const Vec3 f = Normalize(ctx.env.playerForward, {1, 0, 0});
            Vec3 r = Cross(f, {0, 0, 1});
            r = Normalize(r, {0, -1, 0});
            const Vec3 u = Cross(r, f);
            const Vec3 d = Sub(w, ctx.env.player);
            const float cw = Dot(d, f);
            behind = cw < 1e-6f;
            if (!behind)
            {
                sx = Dot(d, r) / (cw * tanHalfH);
                sy = Dot(d, u) / (cw * tanHalfV);
            }
        }
        const float k = 100.f / std::max({screenW, screenH, 1.f});
        sx *= screenW * k;
        sy *= screenH * k;
        const float sz = behind ? -p.maxScreen : 0.f;
        if (p.maxScreen > 0)
        {
            sx = std::clamp(sx, -p.maxScreen, p.maxScreen);
            sy = std::clamp(sy, -p.maxScreen, p.maxScreen);
        }
        ctx.cps.SetPosition(p.outputCP, {sx, sy, sz});
    }

  public:
    void Declare(DeclareContext &d) override
    {
        if (group != Group::Initializer)
            d.notes.push_back("Remap World CP to Screen CP: operator-list dispatch unverified; evaluated every tick");
    }
    void InitNewParticles(SimContext &ctx, uint32_t, uint32_t, float) override
    {
        Compute(ctx);
    } // ignores the particle range (native)
    void Operate(SimContext &ctx, float) override { Compute(ctx); } // unverified (operator-list records)
};

// ---- Rotation Yaw Flip Random (initializers, 4 bytes) ----
struct RotationYawFlipRandomPayload
{
    float flipPercentage = .5f;
};
static_assert(sizeof(RotationYawFlipRandomPayload) == 4);
class RotationYawFlipRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Yaw); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RotationYawFlipRandomPayload>(payload, RotationYawFlipRandomPayload{});
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = ctx.random.Next();
            float &yaw = ctx.particles.F(Yaw, i);
            if (r < p.flipPercentage)
                yaw = std::fmod(float(double(yaw) + 3.141592653589793), 6.2831855f);
        }
    }
};

// ---- Sequence Random (initializers, 12 bytes) ----
struct SequenceRandomPayload
{
    int32_t sequenceMin = 0, sequenceMax = 0;
    uint8_t shuffle = 0, linear = 0, pad[2]{};
};
static_assert(sizeof(SequenceRandomPayload) == 12);
class SequenceRandom final : public Operator
{
    std::array<int32_t, 64> deck{};
    int32_t cursor = 0;
    bool deckReady = false;
    static void Bounds(const SequenceRandomPayload &p, int32_t &lo, int32_t &hi)
    {
        lo = std::clamp(p.sequenceMin, 0, 63);
        hi = std::clamp(p.sequenceMax, 0, 63);
    } // native: unchecked absolute index into a 64-entry deck
    void Shuffle(SimContext &ctx, int32_t lo, int32_t hi)
    {
        for (int32_t j = hi; j > lo; --j)
        {
            const int32_t k = std::clamp(int32_t(float(j - lo + 1) * ctx.random.Next()) + lo, lo, j);
            std::swap(deck[size_t(j)], deck[size_t(k)]);
        }
    }
    void InitDeck(SimContext &ctx, const SequenceRandomPayload &p)
    { // native context init (slot 0x28)
        deckReady = true;
        int32_t lo, hi;
        Bounds(p, lo, hi);
        cursor = lo;
        for (int32_t v = lo; v <= hi; ++v)
            deck[size_t(v)] = v;
        if (p.shuffle)
            Shuffle(ctx, lo, hi);
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(Sequence); }
    void Declare(DeclareContext &d) override
    {
        const auto p = ReadPayload<SequenceRandomPayload>(payload, SequenceRandomPayload{});
        if ((p.shuffle || p.linear) && (p.sequenceMin < 0 || p.sequenceMax > 63))
            d.notes.push_back("Sequence Random: deck bounds clamped to 0..63");
    }
    void Start(SimContext &ctx) override
    {
        const auto p = ReadPayload<SequenceRandomPayload>(payload, SequenceRandomPayload{});
        if (p.shuffle || p.linear)
            InitDeck(ctx, p);
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<SequenceRandomPayload>(payload, SequenceRandomPayload{});
        auto &s = ctx.particles;
        if (!p.shuffle && !p.linear)
        {
            for (uint32_t i = first; i < first + count; ++i)
                s.F(Sequence, i) =
                    float(int32_t(float(p.sequenceMax - p.sequenceMin + 1) * ctx.random.Next()) + p.sequenceMin);
            return;
        }
        if (!deckReady)
            InitDeck(ctx, p);
        int32_t lo, hi;
        Bounds(p, lo, hi);
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (cursor > hi)
            {
                if (p.shuffle)
                    Shuffle(ctx, lo, hi);
                cursor = lo;
            }
            s.F(Sequence, i) = float(deck[size_t(std::clamp(cursor, 0, 63))]);
            ++cursor;
        }
    }
};

// ---- Set Hitbox to Closest Hitbox (initializers, 148 bytes) ----
struct SetHitboxToClosestHitboxPayload
{
    int32_t controlPoint = 0, unknown = 0, desiredHitbox = -1;
    uint8_t useControlPoint = 0, pad[3]{};
    float hitboxScale = 1;
    char hitboxSet[128]{'e', 'f', 'f', 'e', 'c', 't', 's'};
};
static_assert(sizeof(SetHitboxToClosestHitboxPayload) == 148);
class SetHitboxToClosestHitbox final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<SetHitboxToClosestHitboxPayload>(payload, SetHitboxToClosestHitboxPayload{});
        return AttrBit(HitboxIndex) | AttrBit(HitboxOffset) | (p.useControlPoint ? AttrBit(XYZ) : 0u);
    }
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back(
            "Set Hitbox to Closest Hitbox: no model hitboxes in the preview; the CP frame stands in for the hitbox");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<SetHitboxToClosestHitboxPayload>(payload, SetHitboxToClosestHitboxPayload{});
        const auto &cp = ctx.cps[p.controlPoint];
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (p.useControlPoint)
                s.V(XYZ, i) = cp.position;
            // unverified: engine hitbox query (vfunc +0xb0) replaced by hitbox index max(desired,0) and the
            // offset local to the CP frame, so a bone/hitbox follower reproduces the position from the CP.
            s.F(HitboxIndex, i) = float(std::max(p.desiredHitbox, 0));
            s.V(HitboxOffset, i) = detail::ToLocal(cp, s.V(XYZ, i));
        }
    }
};

// ---- Velocity Inherit from Control Point (initializers, 8 bytes) ----
struct VelocityInheritFromCPPayload
{
    int32_t controlPoint = 0;
    float velocityScale = 1;
};
static_assert(sizeof(VelocityInheritFromCPPayload) == 8);
class VelocityInheritFromControlPoint final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<VelocityInheritFromCPPayload>(payload, VelocityInheritFromCPPayload{});
        // v = (pos - prevPos) * (1/prevDt, +0x68); zero when the CP sampling interval (+0x6c) is 0.
        const Vec3 v =
            ctx.cps.frameDt == 0 ? Vec3{} : Mul(ctx.cps.FrameDelta(std::clamp(p.controlPoint, 0, 63)), ctx.invPrevDt);
        const float k = ctx.prevDt * p.velocityScale;
        for (uint32_t i = first; i < first + count; ++i)
            ctx.particles.V(PrevXYZ, i) = Sub(ctx.particles.V(PrevXYZ, i), Mul(v, k));
    }
};

// ---- Velocity Set from Control Point (initializers, 20 bytes) ----
struct VelocitySetFromCPPayload
{
    int32_t controlPoint = 0, comparisonCP = -1, localSpaceCP = -1;
    float velocityScale = 1;
    uint8_t directionOnly = 0, pad[3]{};
};
static_assert(sizeof(VelocitySetFromCPPayload) == 20);
class VelocitySetFromControlPoint final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<VelocitySetFromCPPayload>(payload, VelocitySetFromCPPayload{});
        Vec3 v = ctx.cps[p.controlPoint].position;
        if (p.comparisonCP >= 0)
            v = Sub(v, ctx.cps[p.comparisonCP].position);
        if (p.localSpaceCP >= 0)
            v = ctx.cps[p.localSpaceCP].Direction(v);
        if (p.directionOnly)
        {
            constexpr float eps = 1.1920929e-7f; /* unverified: DAT_163fea524 not read */
            v = Mul(v, 1.f / std::max(Length(v), eps));
        }
        const float k = ctx.prevDt * p.velocityScale;
        for (uint32_t i = first; i < first + count; ++i)
            ctx.particles.V(PrevXYZ, i) = Sub(ctx.particles.V(PrevXYZ, i), Mul(v, k));
    }
};

inline void Register(Registry &r)
{
    r.Add<ClampVector>(Group::Operator, "Clamp Vector");
    r.Add<InheritInitialValueFromParentParticle>(Group::Initializer, "Inherit Initial Value From Parent Particle");
    r.Add<LifetimePreAgeNoise>(Group::Initializer, "Lifetime Pre Age Noise");
    r.Add<NormalAlignToCP>(Group::Initializer, "Normal Align to CP");
    r.Add<PositionAlongPathRandom>(Group::Initializer, "Position Along Path Random");
    r.Add<PositionFromParentParticles>(Group::Initializer, "Position From Parent Particles");
    r.Add<PositionModifyWarpRandom>(Group::Initializer, "Position Modify Warp Random");
    r.Add<PositionFromParentCache>(Group::Initializer, "Position from Parent Cache");
    r.Add<RemapControlPointToScalar>(Group::Initializer, "Remap Control Point to Scalar");
    r.Add<RemapInitialDistanceToControlPointToScalar>(Group::Initializer,
                                                      "Remap Initial Distance to Control Point to Scalar");
    r.Add<RemapParticleCountToScalar>(Group::Initializer, "Remap Particle Count to Scalar");
    r.Add<RemapWorldCPToScreenCP>(Group::Initializer, "Remap World CP to Screen CP");
    r.Add<RotationYawFlipRandom>(Group::Initializer, "Rotation Yaw Flip Random");
    r.Add<SequenceRandom>(Group::Initializer, "Sequence Random");
    r.Add<SetHitboxToClosestHitbox>(Group::Initializer, "Set Hitbox to Closest Hitbox");
    r.Add<VelocityInheritFromControlPoint>(Group::Initializer, "Velocity Inherit from Control Point");
    r.Add<VelocitySetFromControlPoint>(Group::Initializer, "Velocity Set from Control Point");
}
}
