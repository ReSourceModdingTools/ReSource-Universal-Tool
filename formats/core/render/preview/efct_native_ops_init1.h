// Native EFCT operators: family Init1. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived). Native
// math ported from the legacy ring/noise/spawn headers lives in efct_native_util_init1.h.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <formats/core/render/preview/efct_native_util_init1.h>
#include <cfloat>
namespace EfctNative::OpsInit1
{

// ---- shared helpers ----
inline constexpr float kPi = 3.14159265358979f, kDegToRad = kPi / 180.f;
// pow(r,|e|) unless e is exactly 1 (with abs mask).
inline float Bias(float r, float exponent)
{
    return exponent == 1.f ? r : std::pow(r, std::abs(exponent));
}
inline bool ValidAttr(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount;
}
// Scalar attribute write. A vector field gets its first SoA row (x).
inline void WriteScalar(ParticleStore &s, int32_t field, uint32_t i, float v)
{
    if (!ValidAttr(field))
        return;
    if (IsVector(uint32_t(field)))
        s.V(uint32_t(field), i)[0] = v; // unverified: native writes the field's first row
    else
        s.F(uint32_t(field), i) = v;
}
inline float ReadScalar(const ParticleStore &s, int32_t field, uint32_t i)
{
    if (!ValidAttr(field))
        return 0.f;
    return IsVector(uint32_t(field)) ? s.V(uint32_t(field), i)[0] : s.F(uint32_t(field), i);
}
inline uint32_t FieldBit(int32_t f)
{
    return ValidAttr(f) ? AttrBit(uint32_t(f)) : 0u;
}
// Draws a unit-ball vector from the collection stream (3 randoms).
inline float RandomInUnitSphere(RandomStream &r, Vec3 &out)
{
    const float a = r.Next(), b = r.Next(), c = r.Next();
    return Math::UnitBall(a, b, c, out);
}

// ---- Alpha Random (20 bytes) ----
struct AlphaRandomPayload
{
    int32_t alphaMin = 255, alphaMax = 255;
    float runtimeMin = 0, runtimeMax = 0, exponent = 1;
};
static_assert(sizeof(AlphaRandomPayload) == 20);
class AlphaRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Alpha); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        const auto p = ReadPayload<AlphaRandomPayload>(payload);
        const float lo = float(p.alphaMin) / 255.f * strength,
                    hi = float(p.alphaMax) / 255.f * strength; // postload /255, then op strength
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = Bias(ctx.random.Next(), p.exponent);
            ctx.particles.F(Alpha, i) = (hi - lo) * r + lo;
        }
    }
};

// ---- Color Random (60 bytes) ----
struct ColorRandomPayload
{
    Vec3 runtimeLinear1{}, runtimeLinear2{};
    uint8_t color1[4]{255, 255, 255, 255}, color2[4]{255, 255, 255, 255};
    float tintPerc = 0, tintThreshold = 32;
    int32_t tintCP = 0, outputField = 6, blendMode = 0;
    float lightAmplification = 1, lightSkyScale = 1;
};
static_assert(sizeof(ColorRandomPayload) == 60);
class ColorRandom final : public Operator
{
    ColorRandomPayload p{};
    Vec3 lin1{}, lin2{};
    bool loaded = false;
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<ColorRandomPayload>(payload);
        for (size_t k = 0; k < 3; ++k)
        {
            const float a = float(p.color1[k]) / 255.f, b = float(p.color2[k]) / 255.f;
            lin1[k] = a * a;
            lin2[k] = b * b;
        }
    } // postload squares to linear
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<ColorRandomPayload>(payload).outputField); }
    void Declare(DeclareContext &d) override
    {
        const auto q = ReadPayload<ColorRandomPayload>(payload);
        if (!ValidAttr(q.outputField) || !IsVector(uint32_t(q.outputField)))
            d.notes.push_back("Color Random: non-vector output field ignored");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        Load();
        const bool vec = ValidAttr(p.outputField) && IsVector(uint32_t(p.outputField));
        Vec3 light{};
        if (p.tintPerc != 0)
        {
            // Engine lighting at CPpos(tintCP, curTime) (view vfunc 0x48) via the host lighting hook.
            // unverified: sky scale argument not passed (hook has none); parent/threshold light cache not modelled.
            const Vec3 L = ctx.env.LightingAt(ctx.cps.PositionAtTime(p.tintCP, ctx.now));
            for (size_t k = 0; k < 3; ++k)
                light[k] = L[k] * p.lightAmplification;
        }
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = ctx.random.Next();
            Vec3 c;
            for (size_t k = 0; k < 3; ++k)
                c[k] = lin1[k] + (lin2[k] - lin1[k]) * r;
            if (p.tintPerc != 0)
            {
                for (size_t k = 0; k < 3; ++k)
                {
                    const float L = light[k];
                    float t;
                    switch (p.blendMode)
                    {
                    case 0:
                        t = L;
                        break;
                    case 1:
                        t = L >= .5f ? 1.f - 2.f * (1.f - c[k]) * (1.f - L) : 2.f * c[k] * L;
                        break;
                    case 2:
                        t = std::min(c[k], L);
                        break;
                    case 3:
                        t = std::max(c[k], L);
                        break;
                    case 4:
                        t = c[k] * L;
                        break;
                    default:
                        t = std::bit_cast<float>(p.blendMode);
                        break; // native: raw enum bits as float
                    }
                    c[k] = c[k] + (t - c[k]) * p.tintPerc;
                }
            }
            if (vec)
                ctx.particles.V(uint32_t(p.outputField), i) = c;
        }
    }
};

// ---- Lifetime From Sequence (4 bytes) ----
struct LifetimeFromSequencePayload
{
    float fps = 30;
};
static_assert(sizeof(LifetimeFromSequencePayload) == 4);
class LifetimeFromSequence final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Lifetime); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<LifetimeFromSequencePayload>(payload);
        if (p.fps == 0)
            return;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float span = ctx.element.SequenceFrameSpan(
                int32_t(ctx.particles.F(Sequence, i))); // seq = (int)attr9; sheet seqInfo[seq]+4
            ctx.particles.F(Lifetime, i) = span != 0 ? span / p.fps : 1.f;
        }
    }
};

// ---- Move Particles Between 2 Control Points (28 bytes) ----
struct MoveBetweenPayload
{
    float minSpeed = 1, maxSpeed = 1, endSpread = 0, startOffset = 0, endOffset = 0;
    int32_t endCP = 1;
    uint8_t biasLifetimeByTrail = 0, pad[3]{};
};
static_assert(sizeof(MoveBetweenPayload) == 28);
class MoveBetweenControlPoints final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(Lifetime) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<MoveBetweenPayload>(payload);
        constexpr float eps = FLT_EPSILON;
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            Vec3 pos = s.V(XYZ, i);
            Vec3 target = ctx.cps.PositionAtTime(p.endCP, s.F(CreationTime, i)); // CPpos(endCP, creationTime)
            if (p.endSpread > 0)
            {
                Vec3 v;
                RandomInUnitSphere(ctx.random, v);
                target = Add(target, Mul(v, p.endSpread));
            }
            Vec3 d = Sub(target, pos);
            float len = Length(d);
            if (p.endOffset != 0)
            {
                target = Add(target, Mul(d, p.endOffset / (len + eps)));
                d = Sub(target, pos);
                len = Length(d);
            }
            if (p.startOffset != 0)
            {
                pos = Add(pos, Mul(d, p.startOffset / (len + eps)));
                d = Sub(target, pos);
                len = Length(d);
                s.V(XYZ, i) =
                    pos; // native stores this with AoS indexing into the SoA block (clobbers lanes); bug not replicated
            }
            const float speed = p.minSpeed + (p.maxSpeed - p.minSpeed) * ctx.random.Next();
            float life = len / (speed + eps);
            if (p.biasLifetimeByTrail)
                life += s.F(TrailLength, i);
            s.F(Lifetime, i) = life;
            s.V(PrevXYZ, i) = Sub(pos, Mul(d, speed / (len + eps) * ctx.prevDt));
        }
    }
};

// ---- Position Along Epitrochoid (36 bytes) ----
struct EpitrochoidPayload
{
    int32_t component1 = 0, component2 = 1, controlPoint = 0, scaleCP = -1;
    float density = 1, pointOffset = 0, radius1 = 0, radius2 = 0;
    uint8_t useCount = 0, localSpace = 0, offsetExisting = 0, pad = 0;
};
static_assert(sizeof(EpitrochoidPayload) == 36);
class PositionAlongEpitrochoid final : public Operator
{
    uint32_t counter = 0; // native emission counter argument (param_6); kept per operator here
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<EpitrochoidPayload>(payload);
        auto &s = ctx.particles;
        // postload clamps
        p.component1 = std::clamp(p.component1, -1, 2);
        p.component2 = std::clamp(p.component2, -1, 2);
        p.controlPoint = std::clamp(p.controlPoint, 0, 63);
        p.scaleCP = std::clamp(p.scaleCP, -1, 63);
        p.density = (p.density >= FLT_EPSILON) ? std::min(p.density, FLT_MAX) : FLT_EPSILON;
        const ControlPoint &cp = ctx.cps[p.controlPoint];
        float A, B, d;
        if (p.scaleCP < 0)
        {
            A = p.radius1 + p.radius2;
            B = p.radius2 + FLT_EPSILON;
            d = p.pointOffset;
        }
        else
        {
            const Vec3 &S = ctx.cps[p.scaleCP].position;
            B = S[1] * p.radius2 + FLT_EPSILON;
            A = S[0] * p.radius1 + B;
            d = S[2] * p.pointOffset;
        }
        if (A == 0 || B == 0)
            return;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float t = (p.useCount ? float(counter) : s.F(CreationTime, i)) * p.density;
            ++counter;
            const float k = (t / B) * A;
            Vec3 v{};
            // unverified: CRT calls assumed cos for component 1, sin for component 2
            if (p.component1 != -1)
                v[size_t(p.component1)] = std::cos(k) * d + std::cos(t) * A;
            if (p.component2 != -1)
                v[size_t(p.component2)] = std::sin(k) * d + std::sin(t) * A;
            if (p.localSpace)
                v = cp.Direction(v);
            const Vec3 base = p.offsetExisting ? s.V(XYZ, i) : cp.position,
                       basePrev = p.offsetExisting ? s.V(PrevXYZ, i) : cp.position;
            s.V(XYZ, i) = Add(base, v);
            s.V(PrevXYZ, i) = Add(basePrev, v);
        }
    }
};

// ---- Position Along Ring (60 bytes; callback, legacy efct_ring_initializer.h math) ----
struct RingPayload
{
    int32_t controlPoint = 0;
    float radius = 0, thickness = 0, minSpeed = 0, maxSpeed = 0, yaw = 0, roll = 0, pitch = 0;
    uint8_t even = 0, pad0[3]{};
    float evenCount = -1;
    uint8_t xyVelocityOnly = 1, pad1[3]{};
    int32_t scaleCP = -1, angleScaleCP = -1;
    float startDegrees = -1, endDegrees = -1;
};
static_assert(sizeof(RingPayload) == 60);
class PositionAlongRing final : public Operator
{
    uint32_t counter = 0; // native counter argument (param_6); kept per operator here
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<RingPayload>(payload);
        auto &s = ctx.particles;
        if (count == 0)
            return;
        // postload
        p.controlPoint = std::clamp(p.controlPoint, 0, 63);
        p.radius = std::max(0.f, p.radius);
        p.maxSpeed = std::max(p.minSpeed, p.maxSpeed);
        p.scaleCP = std::clamp(p.scaleCP, -1, 63);
        p.angleScaleCP = std::clamp(p.angleScaleCP, -1, 63);
        float radius = p.radius, thickness = p.thickness, minSpeed = p.minSpeed, maxSpeed = p.maxSpeed, pitch = p.pitch,
              yaw = p.yaw, roll = p.roll;
        if (p.scaleCP != -1)
        {
            const Vec3 &S = ctx.cps[p.scaleCP].position;
            radius *= S[0];
            thickness *= S[1];
            minSpeed *= S[2];
            maxSpeed *= S[2];
        }
        if (p.angleScaleCP != -1)
        {
            const Vec3 &S = ctx.cps[p.angleScaleCP].position;
            pitch *= S[0];
            yaw *= S[1];
            roll *= S[2];
        } // unverified order
        const float a0 = p.startDegrees == -1 ? 0.f : p.startDegrees * .017453292f,
                    a1 = p.endDegrees == -1 ? 6.2831855f : p.endDegrees * .017453292f;
        float step;
        if (!p.even || p.evenCount == 0 || p.evenCount == -1)
            step = (a1 - a0) / float(count);
        else
        {
            const float div = std::max(std::abs(p.evenCount) - float(p.startDegrees != -1 || p.endDegrees != -1), 1.f);
            step = (a1 - a0) / div;
            if (p.evenCount < 0)
                step = -step;
        }
        float n = p.evenCount;
        if (std::abs(n) <= FLT_EPSILON)
            n = 1;
        uint32_t divisor = std::isfinite(n) && std::abs(n) < 2147483520.f ? uint32_t(int32_t(n)) : 1u;
        if (divisor == 0)
            divisor = 1;
        if (~count <= counter)
            counter = 0;
        const auto m = Math::AngleMatrix(pitch, yaw, roll);
        for (uint32_t i = first; i < first + count; ++i)
        {
            ++counter;
            const ControlPoint cp =
                ctx.cps.AtTime(p.controlPoint, s.F(CreationTime, i)); // CPTransform(cp, creationTime)
            Vec3 ball;
            RandomInUnitSphere(ctx.random, ball);
            const float phase =
                (p.even ? float(uint64_t(counter) % uint64_t(divisor)) * step : (a1 - a0) * ctx.random.Next()) + a0;
            const float x = Math::NativeSin(phase + 1.5707964f) * radius, y = Math::NativeSin(phase) * radius,
                        z = radius * 0.f;
            Vec3 local;
            for (size_t a = 0; a < 3; ++a)
                local[a] = m[a * 3 + 1] * y + m[a * 3] * x + m[a * 3 + 2] * z + ball[a] * thickness;
            const Vec3 P = cp.Local(local);
            s.V(XYZ, i) = P;
            const float r = ctx.random.Next(); // the speed random is drawn for every particle
            const Vec3 rel = Sub(P, cp.position);
            const float inv = 1.f / std::max(Length(rel), std::sqrt(FLT_MIN));
            const float sp = ((maxSpeed - minSpeed) * r + minSpeed) * ctx.prevDt;
            Vec3 prev;
            for (size_t a = 0; a < 3; ++a)
                prev[a] = P[a] - (inv * rel[a]) * sp;
            if (p.xyVelocityOnly)
                prev[2] = P[2];
            s.V(PrevXYZ, i) = prev;
        }
    }
};

// ---- Position Modify Place On Ground (148 bytes) ----
struct PlaceOnGroundPayload
{
    float offset = 0, maxTraceLength = 128;
    char collisionGroup[128]{'N', 'O', 'N', 'E'};
    int32_t runtimeGroupId = 0;
    uint32_t runtimeMask = 0;
    uint8_t killOnNoCollision = 0, includeWater = 0, setNormal = 0, pad = 0;
};
static_assert(sizeof(PlaceOnGroundPayload) == 148);
struct TraceResult
{
    float fraction = 1;
    Vec3 normal{};
};
// preview world: ground plane only (environment ground height, normal +Z); no collision groups, contents masks or water.
inline TraceResult TraceDown(const Vec3 &start, float length, float ground)
{
    TraceResult tr;
    if (!(length > 0))
        return tr;
    const float above = start[2] - ground;
    if (above >= 0.f && above - length <= 0.f)
    {
        tr.fraction = above / length;
        tr.normal = {0, 0, 1};
    }
    return tr; // unverified: normal on a miss taken as zero
}
class PositionPlaceOnGround final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<PlaceOnGroundPayload>(payload);
        return AttrBit(XYZ) | AttrBit(PrevXYZ) | AttrBit(Lifetime) | (p.setNormal ? AttrBit(Normal) : 0u);
    }
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back("Position Modify Place On Ground: traces against a flat ground plane only");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<PlaceOnGroundPayload>(payload);
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const TraceResult tr = TraceDown(s.V(XYZ, i), p.maxTraceLength, ctx.env.groundHeight);
            if (tr.fraction == 1.f && p.killOnNoCollision)
            {
                s.F(Lifetime, i) = -1.f;
            }
            else
            {
                const float d = tr.fraction * p.maxTraceLength - p.offset;
                s.V(XYZ, i)[2] -= d;
                s.V(PrevXYZ, i)[2] -= d;
            }
            if (p.setNormal)
                s.V(Normal, i) = tr.normal;
        }
    }
};

// ---- Position Within Sphere Random (84 bytes; callback) ----
struct SpherePayload
{
    float distanceMin = 0, distanceMax = 0;
    Vec3 bias{1, 1, 1}, biasAbsolute{0, 0, 0};
    int32_t controlPoint = 0, scaleCP = -1;
    float speedMin = 0, speedMax = 0, speedExponent = 1;
    uint8_t biasLocal = 0, runtimeHasAbs = 0, distribute = 0, runtimeBiasActive = 0;
    float growthTime = 0;
    Vec3 localMin{}, localMax{};
};
static_assert(sizeof(SpherePayload) == 84);
class PositionWithinSphereRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    uint64_t ControlPointMask() const override
    {
        const auto p = ReadPayload<SpherePayload>(payload);
        uint64_t m = uint64_t(1) << std::clamp(p.controlPoint, 0, 63);
        if (p.scaleCP >= 0)
            m |= uint64_t(1) << std::min(p.scaleCP, 63);
        return m;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<SpherePayload>(payload);
        auto &s = ctx.particles;
        // postload
        p.controlPoint = std::clamp(p.controlPoint, 0, 63);
        p.scaleCP = std::clamp(p.scaleCP, -1, 63);
        if (std::max({std::abs(p.bias[0]), std::abs(p.bias[1]), std::abs(p.bias[2])}) <= .01f)
            p.bias = {.01f, .01f, .01f};
        const bool hasAbs = p.biasAbsolute[0] != 0 || p.biasAbsolute[1] != 0 || p.biasAbsolute[2] != 0;
        const bool biasActive = !(p.bias[0] == 1 && p.bias[1] == 1 && p.bias[2] == 1);
        Vec3 scale{1, 1, 1};
        if (p.scaleCP >= 0)
            scale = ctx.cps[p.scaleCP].position;
        const float normFloor = 0x1p-63f;    // sqrt(FLT_MIN)
        constexpr float kLocalCap = 10000.f;
        for (uint32_t i = first; i < first + count; ++i)
        {
            int32_t cpIndex = p.controlPoint;
            if (p.distribute)
            {
                float frac = 1.f;
                if (p.growthTime != 0)
                    frac = std::min(ctx.now, p.growthTime) / p.growthTime;
                const float hi = std::floor(float(ctx.highestControlPoint) * frac); // sys+0x1e8 high-water CP index
                cpIndex = int32_t(float((int32_t(hi) - cpIndex) + 1) * ctx.random.Next()) + cpIndex;
            }
            Vec3 r;
            const float len = RandomInUnitSphere(ctx.random, r);
            if (hasAbs)
                for (size_t k = 0; k < 3; ++k)
                    if (p.biasAbsolute[k] != 0)
                        r[k] = std::abs(r[k]);
            for (size_t k = 0; k < 3; ++k)
                r[k] *= p.bias[k];
            const float inv = 1.f / std::max(Length(r), normFloor);
            const float dist = (p.distanceMax - p.distanceMin) * len + p.distanceMin;
            Vec3 off;
            for (size_t k = 0; k < 3; ++k)
                off[k] = dist * inv * r[k] * scale[0];
            const float ct = std::max(s.F(CreationTime, i), ctx.now - ctx.cps.frameDt); // max(attr8, curTime - dtHist)
            const ControlPoint cp = ctx.cps.AtTime(cpIndex, ct);
            const Vec3 pos = (biasActive && p.biasLocal) ? cp.Local(off) : Add(cp.position, off);
            s.V(XYZ, i) = pos;
            Vec3 vel{};
            if (p.speedMax > 0)
            {
                const float sp =
                    (Bias(ctx.random.Next(), p.speedExponent) * (p.speedMax - p.speedMin) + p.speedMin) * scale[1];
                for (size_t k = 0; k < 3; ++k)
                    vel[k] = inv * r[k] * sp;
            }
            const float lx = std::min((p.localMax[0] - p.localMin[0]) * ctx.random.Next() + p.localMin[0], kLocalCap);
            const float ly = std::min((p.localMax[1] - p.localMin[1]) * ctx.random.Next() + p.localMin[1], kLocalCap);
            const float lz = std::min((p.localMax[2] - p.localMin[2]) * ctx.random.Next() + p.localMin[2], kLocalCap);
            // CP +0x18 forward, +0x30 right, +0x24 up (body)
            for (size_t k = 0; k < 3; ++k)
                vel[k] += (cp.forward[k] * lx + cp.right[k] * ly + cp.up[k] * lz) * scale[2];
            s.V(PrevXYZ, i) = Sub(pos, Mul(vel, ctx.prevDt));
        }
    }
};

// ---- Radius Random (24 bytes) ----
struct RadiusRandomPayload
{
    float radiusMin = 1, radiusMax = 1, exponent = 1, globalScaleResponse = 0, globalScaleClampMin = 0,
          globalScaleClampMax = 1;
};
static_assert(sizeof(RadiusRandomPayload) == 24);
class RadiusRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Radius); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        const auto p = ReadPayload<RadiusRandomPayload>(payload);
        // unverified: the engine global G is taken as 1.0 in the preview.
        const float G = 1.f;
        float sc = G == 1.f ? 1.f : G * p.globalScaleResponse;
        sc = std::min(std::max(sc, p.globalScaleClampMin), p.globalScaleClampMax);
        if (sc == 0)
            sc = 1.f;
        const float lo = p.radiusMin * strength, hi = p.radiusMax * strength;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = Bias(ctx.random.Next(), p.exponent);
            ctx.particles.F(Radius, i) = (lo + (hi - lo) * r) * sc;
        }
    }
};

// ---- Remap Initial Direction to CP to Vector (32 bytes) ----
struct RemapDirectionPayload
{
    int32_t controlPoint = 0, outputField = 21;
    float scale = 1, offsetRotation = 0;
    Vec3 offsetAxis{};
    uint8_t normalize = 0, pad[3]{};
};
static_assert(sizeof(RemapDirectionPayload) == 32);
class RemapInitialDirectionToCPToVector final : public Operator
{
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<RemapDirectionPayload>(payload).outputField); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RemapDirectionPayload>(payload);
        if (!ValidAttr(p.outputField) || !IsVector(uint32_t(p.outputField)))
            return;
        // MatrixBuildRotationAboutAxis (axis not normalized); rows applied to d.
        const float ang = p.offsetRotation * kDegToRad, c = std::cos(ang), sn = std::sin(ang), ic = 1.f - c;
        const Vec3 &a = p.offsetAxis;
        const std::array<Vec3, 3> m{
            {{(1.f - a[0] * a[0]) * c + a[0] * a[0], a[0] * a[1] * ic - sn * a[2], a[0] * a[2] * ic + sn * a[1]},
             {a[0] * a[1] * ic + sn * a[2], (1.f - a[1] * a[1]) * c + a[1] * a[1], a[1] * a[2] * ic - sn * a[0]},
             {a[0] * a[2] * ic - sn * a[1], a[1] * a[2] * ic + sn * a[0], (1.f - a[2] * a[2]) * c + a[2] * a[2]}}};
        const Vec3 cpPos = ctx.cps[p.controlPoint].position;
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Vec3 d = Sub(s.V(XYZ, i), cpPos);
            Vec3 v{Dot(m[0], d), Dot(m[1], d), Dot(m[2], d)};
            if (p.normalize)
                v = Mul(v, 1.f / std::max(Length(v), FLT_EPSILON));
            s.V(uint32_t(p.outputField), i) = Mul(v, p.scale);
        }
    }
};

// ---- Remap Noise to Scalar (44 bytes; scalar callback, noise core) ----
struct RemapNoisePayload
{
    int32_t outputField = 3;
    uint8_t absolute = 0, invert = 0, pad[2]{};
    float timeOffset = 0, outputMin = 0, outputMax = 1, timeScale = .1f, spatialScale = .001f;
    Vec3 spatialOffset{};
    float worldTimeScale = 0;
};
static_assert(sizeof(RemapNoisePayload) == 44);
class RemapNoiseToScalar final : public Operator
{
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<RemapNoisePayload>(payload).outputField); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RemapNoisePayload>(payload);
        if (count == 0 || !ValidAttr(p.outputField))
            return;
        auto &s = ctx.particles;
        float lo = p.outputMin, hi = p.outputMax;
        if (p.outputField == 4 || p.outputField == 12 || p.outputField == 20)
        {
            lo *= kDegToRad;
            hi *= kDegToRad;
        }
        const bool clamp01 = p.outputField == 7 || p.outputField == 16;
        const float factor = p.absolute ? 1.f : .5f;
        const float scale = Math::SseMul(Math::SseSub(hi, lo), factor),
                    offset = Math::SseAdd(Math::SseMul(Math::SseSub(1.f, factor), Math::SseSub(hi, lo)), lo);
        // Native quirk: the time coordinate uses the first new particle's creation time for the whole batch.
        const float tc = Math::SseMul(Math::SseAdd(s.F(CreationTime, first), p.timeOffset), p.timeScale);
        const float wt = float(ctx.worldTime) * p.worldTimeScale; // Plat_FloatTime() engine clock
        for (uint32_t i = first; i < first + count; ++i)
        {
            Vec3 c;
            for (size_t k = 0; k < 3; ++k)
                c[k] = Math::SseAdd(
                    Math::SseAdd(Math::SseMul(Math::SseAdd(s.V(XYZ, i)[k], p.spatialOffset[k]), p.spatialScale), tc),
                    wt);
            float n = Math::Noise(c);
            if (p.absolute)
                n = std::bit_cast<float>(std::bit_cast<uint32_t>(n) & 0x7fffffffu);
            if (p.invert)
                n = Math::SseSub(1.f, n);
            float v = Math::SseAdd(Math::SseMul(n, scale), offset);
            if (clamp01)
                v = std::fmax(0.f, std::fmin(1.f, v));
            WriteScalar(s, p.outputField, i, v);
        }
    }
};

// ---- Remap Speed to Scalar, initializer variant (36 bytes) ----
struct RemapSpeedPayload
{
    int32_t outputField = 3, controlPoint = 0;
    float startTime = -1, endTime = -1, inputMin = 0, inputMax = 1, outputMin = 0, outputMax = 1;
    uint8_t scaleInitial = 0, perParticle = 0, pad[2]{};
};
static_assert(sizeof(RemapSpeedPayload) == 36);
class RemapSpeedToScalarInit final : public Operator
{
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<RemapSpeedPayload>(payload).outputField); }
    void Declare(DeclareContext &d) override
    {
        if (payload.size() < sizeof(RemapSpeedPayload))
            d.notes.push_back(
                "Remap Speed to Scalar (initializer): short payload; native over-reads past the record, preview uses "
                "defaults for the tail");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<RemapSpeedPayload>(payload);
        if (!ValidAttr(p.outputField))
            return;
        auto &s = ctx.particles;
        // postload
        p.inputMin = std::max(p.inputMin, .001f);
        p.inputMax = std::max(p.inputMax, .001f);
        if (p.outputField == 7 || p.outputField == 16)
        {
            p.outputMin = std::clamp(p.outputMin, 0.f, 1.f);
            p.outputMax = std::clamp(p.outputMax, 0.f, 1.f);
        }
        if (!(p.startTime == -1 || p.endTime == -1 || (ctx.now >= p.startTime && ctx.now < p.endTime)))
            return;
        auto remap = [&](float sp) {
            if (p.inputMin == p.inputMax)
                return sp - p.inputMax < 0 ? p.outputMin : p.outputMax;
            const float t = std::clamp((sp - p.inputMin) / (p.inputMax - p.inputMin), 0.f, 1.f);
            return p.outputMin + (p.outputMax - p.outputMin) * t;
        };
        if (!p.perParticle)
        {
            float v = remap(Length(ctx.cps[p.controlPoint].velocity)); // unverified: taken as CP speed
            for (uint32_t i = first; i < first + count; ++i)
            {
                if (p.scaleInitial)
                    v *= ReadScalar(s, p.outputField, i); // native scalar path carries v (compounds across particles)
                WriteScalar(s, p.outputField, i, v);
            }
        }
        else
        {
            const float invDt = ctx.prevDt > 0 ? 1.f / ctx.prevDt : 0.f; // sys+0x68
            for (uint32_t i = first; i < first + count; ++i)
            {
                float v = remap(Length(Sub(s.V(XYZ, i), s.V(PrevXYZ, i))) * invDt);
                if (p.scaleInitial)
                    v *= ReadScalar(s, p.outputField, i);
                WriteScalar(s, p.outputField, i, v);
            }
        }
    }
};

// ---- Rotation Speed Random (32 bytes) ----
struct RotationSpeedRandomPayload
{
    float minDegrees = 0, maxDegrees = 360, constantDegrees = 0, runtimeMin = 0, runtimeMax = 0, runtimeConstant = 0,
          exponent = 1;
    uint8_t randomlyFlip = 1, pad[3]{};
};
static_assert(sizeof(RotationSpeedRandomPayload) == 32);
class RotationSpeedRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(RollSpeed); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RotationSpeedRandomPayload>(payload);
        const float lo = p.minDegrees * (kPi / 180.f), hi = p.maxDegrees * (kPi / 180.f),
                    k = p.constantDegrees * (kPi / 180.f); // postload radian caches
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = ctx.random.Next();
            float v = std::pow(r, std::abs(p.exponent)) * (hi - lo) + lo + k;
            if (p.randomlyFlip)
            {
                const float r2 = ctx.random.Next();
                if (r2 + r2 - 1.f < 0.f)
                    v = -v;
            }
            ctx.particles.F(RollSpeed, i) = v;
        }
    }
};

// ---- Scalar Random (16 bytes) ----
struct ScalarRandomPayload
{
    float minimum = 0, maximum = 0, exponent = 1;
    int32_t outputField = 3;
};
static_assert(sizeof(ScalarRandomPayload) == 16);
class ScalarRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<ScalarRandomPayload>(payload).outputField); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        const auto p = ReadPayload<ScalarRandomPayload>(payload);
        const float lo = p.minimum * strength, hi = p.maximum * strength;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = Bias(ctx.random.Next(), p.exponent);
            WriteScalar(ctx.particles, p.outputField, i, (r * (hi - lo) + lo) * 1.f);
        }
    }
};

// ---- Set CP Position (16 bytes) ----
struct SetCPPositionPayload
{
    int32_t outputCP = -1;
    Vec3 position{};
};
static_assert(sizeof(SetCPPositionPayload) == 16);
class SetCPPosition final : public Operator
{
  public:
    void InitNewParticles(SimContext &ctx, uint32_t, uint32_t, float) override
    {
        const auto p = ReadPayload<SetCPPositionPayload>(payload);
        if (p.outputCP < 0 || p.outputCP >= int32_t(ControlPointCount))
            return;
        if (!(std::isfinite(p.position[0]) && std::isfinite(p.position[1]) && std::isfinite(p.position[2])))
            return;
        ctx.cps.SetPosition(p.outputCP, p.position); // pos = prevPos = position (velocity 0)
        // Native recurses into every descendant; direct children are set here and deeper
        // descendants receive it through dirty-CP inheritance.
        for (size_t c = 0; c < ctx.system.ChildCount(); ++c)
            ctx.system.ChildControlPoints(c).SetPosition(p.outputCP, p.position);
    }
};

// ---- Vector Random (28 bytes) ----
struct VectorRandomPayload
{
    Vec3 minimum{}, maximum{};
    int32_t outputField = 0;
};
static_assert(sizeof(VectorRandomPayload) == 28);
class VectorRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return FieldBit(ReadPayload<VectorRandomPayload>(payload).outputField); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<VectorRandomPayload>(payload);
        if (!ValidAttr(p.outputField) || !IsVector(uint32_t(p.outputField)))
            return;
        for (uint32_t i = first; i < first + count; ++i)
        {
            // Native stream position here is counter + 2*seed (results/Vector_Random.json), not seed + counter.
            const uint32_t base = ctx.random.counter + 2u * ctx.random.seed;
            ctx.random.counter += 3;
            Vec3 v;
            for (size_t k = 0; k < 3; ++k)
                v[k] = p.minimum[k] + (p.maximum[k] - p.minimum[k]) * RandomStream::At(base + uint32_t(k));
            ctx.particles.V(uint32_t(p.outputField), i) = v;
        }
    }
};

// ---- Velocity Random (40 bytes) ----
struct VelocityRandomPayload
{
    int32_t controlPoint = 0;
    float speedMin = 0, speedMax = 0;
    Vec3 localMin{}, localMax{};
    uint8_t runtimeHasLocal = 0, pad[3]{};
};
static_assert(sizeof(VelocityRandomPayload) == 40);
class VelocityRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<VelocityRandomPayload>(payload);
        // postload
        p.controlPoint = std::clamp(p.controlPoint, 0, 63);
        if (p.speedMin > p.speedMax)
            std::swap(p.speedMin, p.speedMax);
        bool hasLocal = false;
        for (size_t k = 0; k < 3; ++k)
            hasLocal = hasLocal || p.localMin[k] != 0 || p.localMax[k] != 0;
        const ControlPoint &cp = ctx.cps[p.controlPoint];
        for (uint32_t i = first; i < first + count; ++i)
        {
            Vec3 v{};
            if (hasLocal)
            {
                const float rx = p.localMin[0] + (p.localMax[0] - p.localMin[0]) * ctx.random.Next();
                const float ry = p.localMin[1] + (p.localMax[1] - p.localMin[1]) * ctx.random.Next();
                const float rz = p.localMin[2] + (p.localMax[2] - p.localMin[2]) * ctx.random.Next();
                for (size_t k = 0; k < 3; ++k)
                    v[k] = cp.forward[k] * rx + cp.right[k] * (-ry) + cp.up[k] * rz;
            }
            if (p.speedMax > 0)
                for (size_t k = 0; k < 3; ++k)
                    v[k] += ctx.random.Next() * (p.speedMax - p.speedMin) + p.speedMin;
            auto &prev = ctx.particles.V(PrevXYZ, i);
            prev = Sub(prev, Mul(v, ctx.prevDt));
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<AlphaRandom>(Group::Initializer, "Alpha Random");
    r.Add<ColorRandom>(Group::Initializer, "Color Random");
    r.Add<LifetimeFromSequence>(Group::Initializer, "Lifetime From Sequence");
    r.Add<MoveBetweenControlPoints>(Group::Initializer, "Move Particles Between 2 Control Points");
    r.Add<PositionAlongEpitrochoid>(Group::Initializer, "Position Along Epitrochoid");
    r.Add<PositionAlongRing>(Group::Initializer, "Position Along Ring");
    r.Add<PositionPlaceOnGround>(Group::Initializer, "Position Modify Place On Ground");
    r.Add<PositionWithinSphereRandom>(Group::Initializer, "Position Within Sphere Random");
    r.Add<RadiusRandom>(Group::Initializer, "Radius Random");
    r.Add<RemapInitialDirectionToCPToVector>(Group::Initializer, "Remap Initial Direction to CP to Vector");
    r.Add<RemapNoiseToScalar>(Group::Initializer, "Remap Noise to Scalar");
    r.Add<RemapSpeedToScalarInit>(Group::Initializer, "Remap Speed to Scalar");
    r.Add<RotationSpeedRandom>(Group::Initializer, "Rotation Speed Random");
    r.Add<ScalarRandom>(Group::Initializer, "Scalar Random");
    r.Add<SetCPPosition>(Group::Initializer, "Set CP Position");
    r.Add<VectorRandom>(Group::Initializer, "Vector Random");
    r.Add<VelocityRandom>(Group::Initializer, "Velocity Random");
}
}
