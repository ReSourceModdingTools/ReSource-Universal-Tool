// Native EFCT operators: family Init3. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived); native
// bodies checked where noted. All operators are initializers.
// Control points: native "CP at creation time" lookups
// use ctx.cps.PositionAtTime / AtTime (the current orientation is kept).
// CP transform: 3x4 rows built from CP+0x18 forward, CP+0x30 right
// scaled by a side constant (taken as -1, i.e. left) and CP+0x24 up, plus the origin;
// ControlPoint::Direction is its 3x3 part, ControlPoint::Local the full transform.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_native_noise.h>
#include <limits>
#include <xmmintrin.h>
namespace EfctNative::OpsInit3
{

// ---- shared helpers ----
inline constexpr float DegToRad = 0.0174532925199432957f; // double deg->rad; unverified: exact constant
inline constexpr float FltEpsilon = 1.1920929e-7f;
// Native "seed added twice" random index: table[(counter + 2*seed + k) & 0xfff], counter += n afterwards.
inline float RandomTwiceSeeded(const RandomStream &r, uint32_t k)
{
    return RandomStream::At(r.counter + 2u * r.seed + k);
}
inline bool InCreationWindow(float creation, float start, float end)
{
    return (start <= creation && creation < end) || start == -1.f || end == -1.f;
}
// Scalar attribute access; vector attributes use their x lane (native SoA writes lane 0).
// Attributes 11 (particle id) and 14 (hitbox index) are stored as int bits (native mask 0x4800).
inline bool IsIntAttr(int32_t a)
{
    return a == int32_t(ParticleID) || a == int32_t(HitboxIndex);
}
inline float GetScalar(const ParticleStore &s, int32_t a, uint32_t i)
{
    if (a < 0 || a >= int32_t(AttrCount))
        return 0.f;
    if (IsVector(uint32_t(a)))
        return s.V(uint32_t(a), i)[0];
    if (IsIntAttr(a))
        return float(std::bit_cast<int32_t>(s.U(uint32_t(a), i)));
    return s.F(uint32_t(a), i);
}
inline void SetScalar(ParticleStore &s, int32_t a, uint32_t i, float v)
{
    if (a < 0 || a >= int32_t(AttrCount))
        return;
    if (IsVector(uint32_t(a)))
    {
        s.V(uint32_t(a), i)[0] = v;
        return;
    }
    if (IsIntAttr(a))
    {
        s.SetU(uint32_t(a), i, std::bit_cast<uint32_t>(int32_t(v)));
        return;
    }
    s.F(uint32_t(a), i) = v;
}
inline float ClampedRemap(float in, float inMin, float inMax, float outMin, float outMax)
{
    if (inMin == inMax)
        return in - inMax < 0.f ? outMin : outMax;
    const float t = std::clamp((in - inMin) / (inMax - inMin), 0.f, 1.f);
    return outMin + t * (outMax - outMin);
}

// ---- Color Lit Per Particle (48-byte payload) ----
struct ColorLitPayload
{
    Vec3 color1Linear{}, color2Linear{};
    uint8_t color1[4]{255, 255, 255, 255}, color2[4]{255, 255, 255, 255};
    float tintPerc = 0;
    int32_t blendMode = 0;
    float lightAmplification = 1, lightSkyScale = 1;
};
static_assert(sizeof(ColorLitPayload) == 48);
class ColorLitPerParticle final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Tint); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<ColorLitPayload>(payload, ColorLitPayload{});
        for (size_t k = 0; k < 3; ++k)
        {
            const float a = float(p.color1[k]) / 255.f, b = float(p.color2[k]) / 255.f;
            p.color1Linear[k] = a * a;
            p.color2Linear[k] = b * b;
        } // postload gamma 2.0
        // Native: light = ParticleQuery vfunc 0x48 (XYZ, lightSkyScale) per particle unless a convar disables it.
        // unverified: lightSkyScale not passed (the host lighting hook has no sky scale argument).
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Vec3 light = Mul(ctx.env.LightingAt(ctx.particles.V(XYZ, i)), p.lightAmplification);
            const float r = ctx.random.Next();
            Vec3 tint;
            for (size_t k = 0; k < 3; ++k)
            {
                const float c = p.color1Linear[k] + (p.color2Linear[k] - p.color1Linear[k]) * r, l = light[k];
                float blended;
                switch (p.blendMode)
                {
                case 1:
                    blended = l < 0.5f ? 2.f * c * l : 1.f - 2.f * (1.f - c) * (1.f - l);
                    break;
                case 2:
                    blended = std::min(c, l);
                    break;
                case 3:
                    blended = std::max(c, l);
                    break;
                case 4:
                    blended = c * l;
                    break;
                default:
                    blended = l;
                    break; // 0 replace; unverified: modes >4 read garbage natively, treated as replace
                }
                tint[k] = c + (blended - c) * p.tintPerc;
            }
            ctx.particles.V(Tint, i) = tint;
        }
    }
};

// ---- Init From Killed Parent Particle (132-byte payload) ----
struct KilledParentPayload
{
    int32_t attribute = -1;
    uint8_t reserved[128]{};
};
static_assert(sizeof(KilledParentPayload) == 132);
class InitFromKilledParentParticle final : public Operator
{
    int32_t Attribute() const { return ReadPayload<KilledParentPayload>(payload, KilledParentPayload{}).attribute; }

  public:
    uint32_t WriteMask() const override
    {
        const int32_t a = Attribute();
        return a >= 0 && a < int32_t(AttrCount) ? AttrBit(uint32_t(a)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const int32_t a = Attribute();
        if (a < 0 || a >= int32_t(AttrCount))
            return;
        const ParticleStore *killed = ctx.system.ParentKilled();
        if (!killed || killed->Count() == 0)
            return;
        const int64_t killedCount = killed->Count(), total = ctx.particles.Count();
        for (uint32_t i = first; i < first + count; ++i)
        {
            const int64_t k =
                int64_t(i) + (killedCount - total); // native killedList[i + (killedCount - particles+0x5c)]
            if (k < 0 || k >= killedCount)
                continue;
            if (IsVector(uint32_t(a)))
                ctx.particles.V(uint32_t(a), i) = killed->V(uint32_t(a), uint32_t(k));
            else
                ctx.particles.F(uint32_t(a), i) = killed->F(uint32_t(a), uint32_t(k));
        }
    }
};

// ---- Lifetime from Time to Impact (172-byte payload) ----
struct TimeToImpactPayload
{
    Vec3 componentScale{1, 1, 1};
    float traceOffset = 0, maxTraceLength = 1024, recycleTolerance = 64;
    int32_t collisionGroupNumber = 0, maxPointsToCache = 16, allowedCacheIndexMax = 0;
    char collisionGroup[128]{'N', 'O', 'N', 'E'};
    uint32_t contentsMask = 0;
    uint8_t collideWithWater = 1, pad[3]{};
};
static_assert(sizeof(TimeToImpactPayload) == 172);
// preview world: ground plane only. Trace a->b against the environment ground height (solid below).
// Returns the Source-style trace fraction; startSolid when a lies below the plane.
inline float TraceGroundPlane(const Vec3 &a, const Vec3 &b, bool &startSolid, float ground)
{
    const float za = a[2] - ground, zb = b[2] - ground;
    startSolid = za < 0.f;
    if (startSolid)
        return 0.f;
    if (!(zb < 0.f))
        return 1.f;
    return za / (za - zb);
}
class LifetimeFromTimeToImpact final : public Operator
{
    static constexpr int32_t CacheSize = 41;
    struct TraceCache
    {
        std::array<Vec3, CacheSize> starts{}, ends{}, hits{};
        std::array<bool, CacheSize> valid{};
        int32_t writeIndex = 0;
    };

  public:
    uint32_t WriteMask() const override { return AttrBit(Lifetime); }
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back("Lifetime from Time to Impact: traces hit a ground plane at z=0 only");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<TimeToImpactPayload>(payload, TimeToImpactPayload{});
        p.allowedCacheIndexMax = std::min(p.maxPointsToCache, CacheSize) - 1; // postload
        // Trace cache at (parent ? parent : sys)+0x188, allocated on demand and shared.
        auto &tc = ctx.system.ScratchAs<TraceCache>(0x188u, true);
        auto &starts = tc.starts;
        auto &ends = tc.ends;
        auto &hits = tc.hits;
        auto &valid = tc.valid;
        auto &writeIndex = tc.writeIndex;
        const float invDt = ctx.invPrevDt; // sys+0x68
        const float tol2 = p.recycleTolerance * p.recycleTolerance;
        auto &s = ctx.particles;
        constexpr float Invalid = std::numeric_limits<float>::max();
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (!(s.F(Lifetime, i) >= 0.f))
                continue;
            const Vec3 v = Mul(Sub(s.V(XYZ, i), s.V(PrevXYZ, i)), invDt);
            const float speed = Length(v);
            const Vec3 dir = Mul(v, 1.f / std::max(speed, FltEpsilon)); // unverified: eps value
            const Vec3 start = Add(s.V(XYZ, i), Mul(dir, p.traceOffset)),
                       end = Add(start, Mul(dir, p.maxTraceLength - p.traceOffset));
            int32_t best = -1;
            float bestD = 0;
            for (int32_t c = 0; c < CacheSize; ++c)
            {
                if (!valid[size_t(c)])
                    continue;
                const Vec3 ds = Sub(start, starts[size_t(c)]), de = Sub(end, ends[size_t(c)]);
                const float d = std::max(Dot(ds, ds), Dot(de, de));
                if (best < 0 || d < bestD)
                {
                    best = c;
                    bestD = d;
                }
            }
            Vec3 hit;
            if (best >= 0 && bestD <= tol2)
                hit = hits[size_t(best)];
            else
            {
                bool startSolid = false;
                const float fraction = TraceGroundPlane(start, end, startSolid, ctx.env.groundHeight);
                const float minFraction =
                    1.f - p.maxTraceLength / (p.maxTraceLength - p.traceOffset + FltEpsilon); // unverified: eps value
                if (fraction == 1.f || fraction <= minFraction || startSolid || p.maxTraceLength == p.traceOffset)
                    hit = {Invalid, Invalid, Invalid};
                else
                    hit = Add(start, Mul(Sub(end, start), fraction));
                if (p.allowedCacheIndexMax >= 0)
                {
                    const size_t w = size_t(std::clamp(writeIndex, 0, p.allowedCacheIndexMax));
                    starts[w] = start;
                    ends[w] = end;
                    hits[w] = hit;
                    valid[w] = true;
                    writeIndex = int32_t(w) + 1;
                    if (writeIndex > p.allowedCacheIndexMax)
                        writeIndex = 0;
                }
            }
            if (hit[0] == Invalid)
            {
                s.F(Lifetime, i) = -1.f;
                continue;
            }
            const Vec3 d = Sub(start, hit);
            const Vec3 scaled{d[0] * p.componentScale[0], d[1] * p.componentScale[1], d[2] * p.componentScale[2]};
            s.F(Lifetime, i) = (Length(scaled) + p.traceOffset) / (speed + FltEpsilon);
        }
    }
};

// ---- Normal Modify Offset Random (32-byte payload) ----
struct NormalOffsetPayload
{
    Vec3 offsetMin{}, offsetMax{};
    int32_t controlPoint = 0;
    uint8_t localSpace = 0, unknown = 0, normalize = 0, pad = 0;
};
static_assert(sizeof(NormalOffsetPayload) == 32);
class NormalModifyOffsetRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Normal); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<NormalOffsetPayload>(payload, NormalOffsetPayload{});
        const auto &cp = ctx.cps.Get(p.controlPoint);
        for (uint32_t i = first; i < first + count; ++i)
        {
            Vec3 o;
            for (uint32_t k = 0; k < 3; ++k)
                o[k] = p.offsetMin[k] + RandomTwiceSeeded(ctx.random, k) * (p.offsetMax[k] - p.offsetMin[k]);
            ctx.random.counter += 3;
            if (p.localSpace)
                o = cp.Direction(o);
            Vec3 n = Add(ctx.particles.V(Normal, i), o);
            if (p.normalize)
                n = Mul(n, 1.f / std::max(Length(n), FltEpsilon)); // unverified: eps value
            ctx.particles.V(Normal, i) = n;
        }
    }
};

// ---- Position Along Path Sequential (36-byte payload) ----
struct PathSequentialPayload
{
    int32_t startCP = 0, endCP = 0, bulgeControl = 0;
    float bulge = 0, midPoint = 0.5f, maxDistance = 0, particlesToMap = 100;
    uint8_t useExistingCount = 0, loop = 1, sequentialPairs = 0, saveOffset = 0, reversed = 0, pad[3]{};
};
static_assert(sizeof(PathSequentialPayload) == 36);
// CalculatePathValues.
inline void CalculatePathValues(const SimContext &ctx, int32_t startCP, int32_t endCP, float time, int32_t bulgeControl,
                                float bulge, float mid, Vec3 &a, Vec3 &m, Vec3 &b)
{
    a = ctx.cps.PositionAtTime(startCP, time);
    b = ctx.cps.PositionAtTime(endCP, time);
    const Vec3 delta = Sub(b, a);
    m = Add(Mul(delta, mid), a);
    if (bulgeControl == 0)
    {
        if (bulge != 0.f)
        {
            const uint32_t seed = ctx.random.seed;
            for (uint32_t k = 0; k < 3; ++k)
                m[k] = (bulge - (-bulge)) * RandomStream::At(seed + k) + (-bulge) + m[k];
        }
        return;
    }
    const Vec3 fwd = ctx.cps.Get(bulgeControl == 2 ? endCP : startCP).forward;
    constexpr float Eps = 1e-6f; // unverified: value
    const float dist = Length(delta);
    float factor = 0.f;
    if (dist > Eps)
    {
        const float inv = 1.f / dist;
        factor = 1.f - std::abs(inv * Dot(delta, fwd));
    }
    const float fl = Length(fwd);
    if (fl > Eps)
        m = Add(m, Mul(fwd, dist * bulge * factor / fl));
}
class PositionAlongPathSequential final : public Operator
{
    struct Config
    {
        int32_t first = 0, last = 0;
        bool reverse = false;
    };
    struct State
    {
        float phase = 0, step = 0, span = 1;
    };
    State st{};
    bool initialized = false;
    static Config Resolve(const PathSequentialPayload &p)
    { // native postload
        Config c{std::clamp(p.startCP, 0, 63), std::clamp(p.endCP, 0, 63), false};
        if (p.sequentialPairs && c.last < c.first)
        {
            std::swap(c.first, c.last);
            c.reverse = true;
        }
        return c;
    }
    // Context init.
    void Initialize(const PathSequentialPayload &p, const Config &c, uint32_t liveCount)
    {
        const float n = p.useExistingCount ? float(liveCount) : p.particlesToMap;
        st = {};
        st.step = n <= 1.f ? 0.f : 0.99999988f / (n - 1.f);
        st.span = 1.f;
        if (p.sequentialPairs)
        {
            const int32_t span = c.last - c.first;
            if (span < 1 || n <= 1.f)
                st.step = 0.f;
            else
            {
                st.span = float(span);
                st.step *= st.span;
            }
        }
        if (c.reverse && st.step > 0.f)
        {
            st.phase = st.span;
            st.step = -st.step;
            st.span = -st.span;
        }
        initialized = true;
    }

  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<PathSequentialPayload>(payload, PathSequentialPayload{});
        return AttrBit(XYZ) | AttrBit(PrevXYZ) | (p.saveOffset ? AttrBit(HitboxOffset) : 0u);
    }
    void Start(SimContext &ctx) override
    {
        const auto p = ReadPayload<PathSequentialPayload>(payload, PathSequentialPayload{});
        Initialize(p, Resolve(p), ctx.particles.Count());
    }
    // Spawn callback.
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<PathSequentialPayload>(payload, PathSequentialPayload{});
        const Config c = Resolve(p);
        if (!initialized || (p.useExistingCount && first == 0))
            Initialize(p, c, ctx.particles.Count()); // native particles+0x5c
        const int32_t spanInt = p.sequentialPairs ? c.last - c.first : 1;
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            float t = st.phase;
            if (float(spanInt) + FltEpsilon < t || t < 0.f)
            { // threshold taken as FLT_EPSILON (unverified)
                if (p.loop)
                    t -= st.span;
                else
                {
                    st.step = -st.step;
                    st.span = -st.span;
                    t = st.step + st.step + t;
                }
                st.phase = t;
            }
            int32_t a = c.first, b = c.last;
            if (st.span > 1.f)
            {
                const int32_t ti = int32_t(t);
                const int32_t seg = ti - int32_t(ti == spanInt);
                a = c.first + seg;
                b = a + 1;
                t -= float(seg);
            }
            Vec3 A, M, B;
            CalculatePathValues(ctx, a, b, s.F(CreationTime, i), p.bulgeControl, p.bulge, p.midPoint, A, M, B);
            const float low = -p.maxDistance, width = p.maxDistance - low;
            Vec3 pos;
            for (size_t k = 0; k < 3; ++k)
            {
                const float r = ctx.random.Next();
                const float a0 = A[k] + (M[k] - A[k]) * t, b0 = M[k] + (B[k] - M[k]) * t;
                pos[k] = width * r + low + ((b0 - a0) * t + a0);
            }
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = pos;
            if (p.saveOffset)
                s.V(HitboxOffset, i) = {t, float(a), float(b)};
            st.phase = st.step + st.phase;
        }
    }
};

// ---- Position Modify Offset Random (32-byte payload) ----
struct PositionOffsetPayload
{
    Vec3 offsetMin{}, offsetMax{};
    int32_t controlPoint = 0;
    uint8_t localSpace = 0, proportionalToRadius = 0, pad[2]{};
};
static_assert(sizeof(PositionOffsetPayload) == 32);
class PositionModifyOffsetRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<PositionOffsetPayload>(payload, PositionOffsetPayload{});
        const auto &cp = ctx.cps.Get(p.controlPoint);
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float scale = p.proportionalToRadius ? s.F(Radius, i) : 1.f;
            Vec3 o;
            for (uint32_t k = 0; k < 3; ++k)
            {
                const float lo = scale * p.offsetMin[k], hi = scale * p.offsetMax[k];
                o[k] = lo + (hi - lo) * RandomTwiceSeeded(ctx.random, k);
            }
            ctx.random.counter += 3;
            if (p.localSpace)
                o = cp.Direction(o);
            s.V(XYZ, i) = Add(s.V(XYZ, i), o);
            s.V(PrevXYZ, i) = Add(s.V(PrevXYZ, i), o);
        }
    }
};

// ---- Position Within Box Random (32-byte payload) ----
struct BoxPayload
{
    Vec3 minimum{}, maximum{};
    int32_t controlPoint = 0;
    uint8_t localSpace = 0, pad[3]{};
};
static_assert(sizeof(BoxPayload) == 32);
class PositionWithinBoxRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<BoxPayload>(payload, BoxPayload{});
        const int32_t cpIndex = std::clamp(p.controlPoint, 0, 63);
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const ControlPoint cp = ctx.cps.AtTime(cpIndex, s.F(CreationTime, i)); // GetCPAtTime(cp, creationTime)
            Vec3 o;
            for (uint32_t k = 0; k < 3; ++k)
                o[k] = p.minimum[k] + (p.maximum[k] - p.minimum[k]) * RandomTwiceSeeded(ctx.random, k);
            ctx.random.counter += 3;
            // Local space: only the CP 3x3 rotation is applied (no origin).
            // unverified: results JSON flags the missing translation as unresolved.
            const Vec3 pos = p.localSpace ? cp.Direction(o) : Add(cp.position, o);
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = pos;
        }
    }
};

// ---- Position on Model Random (160-byte payload) ----
struct OnModelPayload
{
    int32_t controlPoint = 0, tries = 0, desiredHitbox = -1;
    uint8_t useCurrentHitbox = 0, pad[3]{};
    float hitboxScale = 1;
    Vec3 directionBias{};
    char hitboxSet[128]{'e', 'f', 'f', 'e', 'c', 't', 's'};
};
static_assert(sizeof(OnModelPayload) == 160);
class PositionOnModelRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        return AttrBit(XYZ) | AttrBit(PrevXYZ) | AttrBit(HitboxOffset) | AttrBit(HitboxIndex);
    }
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back(
            "Position on Model Random: no model/hitboxes in preview, particles placed at the control point");
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<OnModelPayload>(payload, OnModelPayload{});
        const int32_t cpIndex = std::clamp(p.controlPoint, 0, int32_t(ControlPointCount) - 1);
        const auto &cp = ctx.cps.Get(cpIndex);
        auto &s = ctx.particles;
        // Native samples hitboxes via mgr vfunc 0xa8 then adds (CP now - CP at creation).
        // unverified: hitbox fallback (CP origin, zero offset, desired index).
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Vec3 pos = Add(cp.position, Sub(cp.position, ctx.cps.PositionAtTime(cpIndex, s.F(CreationTime, i))));
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = pos;
            s.V(HitboxOffset, i) = {};
            if (!p.useCurrentHitbox)
                s.SetU(HitboxIndex, i, std::bit_cast<uint32_t>(std::max(p.desiredHitbox, 0)));
        }
    }
};

// ---- Remap Control Point to Vector, initializer layout (72-byte payload) ----
struct RemapCPToVectorPayload
{
    int32_t inputCP = 0, outputField = 6;
    Vec3 inputMin{}, inputMax{}, outputMin{}, outputMax{};
    float startTime = -1, endTime = -1;
    uint8_t scaleInitial = 0, offsetPosition = 0, acceleratePosition = 0, pad = 0;
    int32_t localSpaceCP = -1;
};
static_assert(sizeof(RemapCPToVectorPayload) == 72);
class RemapControlPointToVectorInit final : public Operator
{
  public:
    // Native write mask is (1<<field)|4; PrevXYZ is only reported when it is actually written
    // so the runtime's default PrevXYZ=XYZ copy still runs otherwise.
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RemapCPToVectorPayload>(payload, RemapCPToVectorPayload{});
        uint32_t m = p.outputField >= 0 && p.outputField < int32_t(AttrCount) ? AttrBit(uint32_t(p.outputField)) : 0u;
        if (p.offsetPosition)
            m |= AttrBit(PrevXYZ);
        return m;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RemapCPToVectorPayload>(payload, RemapCPToVectorPayload{});
        if (p.outputField < 0 || p.outputField >= int32_t(AttrCount) || !IsVector(uint32_t(p.outputField)))
            return; // unverified: native writes 3 SoA lanes regardless
        const uint32_t field = uint32_t(p.outputField);
        const Vec3 P = ctx.cps.Get(p.inputCP).position;
        Vec3 oMin = p.outputMin, oMax = p.outputMax;
        if (p.localSpaceCP != -1)
        {
            const auto &cp = ctx.cps.Get(p.localSpaceCP);
            oMin = cp.Direction(oMin);
            oMax = cp.Direction(oMax);
        }
        const float k = ctx.prevDt; // sys+0x64; unverified: identity
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (!InCreationWindow(s.F(CreationTime, i), p.startTime, p.endTime))
                continue;
            Vec3 v;
            for (size_t a = 0; a < 3; ++a)
                v[a] = ClampedRemap(P[a], p.inputMin[a], p.inputMax[a], oMin[a], oMax[a]);
            Vec3 &cur = s.V(field, i);
            if (p.scaleInitial)
                for (size_t a = 0; a < 3; ++a)
                    v[a] *= cur[a];
            // Native field==0x100C0 squaring compare never matches (results JSON), so no squaring.
            if (!p.acceleratePosition)
            {
                if (p.offsetPosition)
                {
                    v = Add(v, cur);
                    s.V(PrevXYZ, i) = Add(s.V(PrevXYZ, i), v);
                }
                cur = v;
            }
            else if (!p.offsetPosition)
                cur = Mul(v, k);
            else
            {
                v = Add(v, cur);
                cur = Add(Mul(v, k), v);
                s.V(PrevXYZ, i) = Add(s.V(PrevXYZ, i), v);
            }
        }
    }
};

// ---- Remap Initial Scalar (36-byte payload) ----
struct RemapInitialScalarPayload
{
    int32_t inputField = 8, outputField = 3;
    float inputMin = 0, inputMax = 1, outputMin = 0, outputMax = 1, startTime = -1, endTime = -1;
    uint8_t scaleInitialRange = 0, activeRange = 0, pad[2]{};
};
static_assert(sizeof(RemapInitialScalarPayload) == 36);
class RemapInitialScalar final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RemapInitialScalarPayload>(payload, RemapInitialScalarPayload{});
        return p.outputField >= 0 && p.outputField < int32_t(AttrCount) ? AttrBit(uint32_t(p.outputField)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        auto p = ReadPayload<RemapInitialScalarPayload>(payload, RemapInitialScalarPayload{});
        if (p.outputField == int32_t(Alpha) || p.outputField == int32_t(Alpha2))
        {
            p.outputMin = std::clamp(p.outputMin, 0.f, 1.f);
            p.outputMax = std::clamp(p.outputMax, 0.f, 1.f);
        } // postload, mask 0x10080
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (!InCreationWindow(s.F(CreationTime, i), p.startTime, p.endTime))
                continue;
            const float in = GetScalar(s, p.inputField, i);
            if (p.activeRange && !(p.inputMin <= in && in <= p.inputMax))
                continue;
            float v = ClampedRemap(in, p.inputMin, p.inputMax, p.outputMin, p.outputMax);
            if (p.scaleInitialRange)
                v *= GetScalar(s, p.outputField, i);
            SetScalar(s, p.outputField, i, v);
        }
    }
};

// ---- Remap Scalar to Vector (60-byte payload) ----
struct RemapScalarToVectorPayload
{
    int32_t inputField = 8, outputField = 0;
    float inputMin = 0, inputMax = 1;
    Vec3 outputMin{}, outputMax{1, 1, 1};
    float startTime = -1, endTime = -1;
    uint8_t scaleInitialRange = 0, pad0[3]{};
    int32_t controlPoint = 0;
    uint8_t localSystem = 1, pad1[3]{};
};
static_assert(sizeof(RemapScalarToVectorPayload) == 60);
class RemapScalarToVector final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RemapScalarToVectorPayload>(payload, RemapScalarToVectorPayload{});
        if (p.outputField == 0)
            return AttrBit(XYZ) | AttrBit(PrevXYZ);
        return p.outputField > 0 && p.outputField < int32_t(AttrCount) ? AttrBit(uint32_t(p.outputField)) : 0u;
    }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<RemapScalarToVectorPayload>(payload, RemapScalarToVectorPayload{});
        if (p.outputField < 0 || p.outputField >= int32_t(AttrCount) || !IsVector(uint32_t(p.outputField)))
            return; // unverified: native writes 3 SoA lanes regardless
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            if (!InCreationWindow(s.F(CreationTime, i), p.startTime, p.endTime))
                continue;
            const ControlPoint cp = ctx.cps.AtTime(p.controlPoint, s.F(CreationTime, i)); // CPMatrix/CPPos(ct)
            const float in = GetScalar(s, p.inputField, i);
            Vec3 v;
            for (size_t k = 0; k < 3; ++k)
                v[k] = ClampedRemap(in, p.inputMin, p.inputMax, p.outputMin[k], p.outputMax[k]);
            if (p.outputField == 0)
            {
                v = p.localSystem ? cp.Local(v)
                                  : Add(v, cp.position); // unverified: local branch taken as the full CP transform
                Vec3 &xyz = s.V(XYZ, i);
                Vec3 &prev = s.V(PrevXYZ, i);
                if (p.scaleInitialRange)
                {
                    for (size_t k = 0; k < 3; ++k)
                        xyz[k] *= v[k];
                }
                else
                    xyz = v;
                if (p.scaleInitialRange && !p.localSystem)
                {
                    for (size_t k = 0; k < 3; ++k)
                        prev[k] *= v[k];
                }
                else
                    prev = v; // as the game does
            }
            else
            {
                Vec3 &out = s.V(uint32_t(p.outputField), i);
                if (p.scaleInitialRange)
                {
                    for (size_t k = 0; k < 3; ++k)
                        out[k] *= v[k];
                }
                else
                    out = v;
            }
        }
    }
};

// ---- Rotation Random / Rotation Yaw Random (32-byte payloads) ----
struct RotationRandomPayload
{
    float offsetMin = 0, offsetMax = 360, initial = 0, radMin = 0, radMax = 0, radInitial = 0, exponent = 1;
    uint8_t randomlyFlip = 1, pad[3]{};
};
static_assert(sizeof(RotationRandomPayload) == 32);
template <uint32_t TargetAttr, bool DefaultFlip> class RotationRandomT final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(TargetAttr); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        RotationRandomPayload d{};
        d.randomlyFlip = DefaultFlip ? 1 : 0;
        auto p = ReadPayload<RotationRandomPayload>(payload, d);
        p.radMin = p.offsetMin * DegToRad;
        p.radMax = p.offsetMax * DegToRad;
        p.radInitial = p.initial * DegToRad; // postload
        // Scalar init path (slot 0x188). unverified: the block path pre-scales by strength and drops
        // the initial offset; which path the scheduler selects was not inspected.
        const float e = std::abs(p.exponent);
        for (uint32_t i = first; i < first + count; ++i)
        {
            const float r = std::pow(ctx.random.Next(), e);
            float v = r * (p.radMax - p.radMin) + p.radMin + p.radInitial;
            if (p.randomlyFlip && ctx.random.Next() < 0.5f)
                v = -v;
            ctx.particles.F(TargetAttr, i) = v;
        }
    }
};
using RotationRandom = RotationRandomT<Roll, true>;
using RotationYawRandom = RotationRandomT<Yaw, false>;

// ---- Sequence Two Random (8-byte payload) ----
struct SequenceTwoRandomPayload
{
    int32_t sequenceMin = 0, sequenceMax = 0;
};
static_assert(sizeof(SequenceTwoRandomPayload) == 8);
class SequenceTwoRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Sequence1); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        const auto p = ReadPayload<SequenceTwoRandomPayload>(payload, SequenceTwoRandomPayload{});
        for (uint32_t i = first; i < first + count; ++i)
            ctx.particles.F(Sequence1, i) =
                float(int32_t(float(p.sequenceMax - p.sequenceMin + 1) * ctx.random.Next()) + p.sequenceMin);
    }
};

// ---- Trail Length Random (12-byte payload) ----
struct TrailLengthRandomPayload
{
    float minimum = 0.1f, maximum = 0.1f, exponent = 1;
};
static_assert(sizeof(TrailLengthRandomPayload) == 12);
class TrailLengthRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(TrailLength); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        const auto p = ReadPayload<TrailLengthRandomPayload>(payload, TrailLengthRandomPayload{});
        const float lo = p.minimum * strength,
                    hi = p.maximum * strength; // shared helper scales min/max by the gate strength
        for (uint32_t i = first; i < first + count; ++i)
        {
            float r = ctx.random.Next();
            if (p.exponent != 1.f)
                r = std::pow(r, p.exponent);
            ctx.particles.F(TrailLength, i) = (lo + (hi - lo) * r) * 1.f;
        }
    }
};

// ---- Velocity Noise (84-byte payload) ----
// Math ported from the legacy efct_velocity_noise.h / efct_creation_noise.h (native noise core
// SSE scalar ops keep float results identical.
namespace VelocityNoiseMath
{
inline float AddS(float a, float b)
{
    return _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float SubS(float a, float b)
{
    return _mm_cvtss_f32(_mm_sub_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float MulS(float a, float b)
{
    return _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(a), _mm_set_ss(b)));
}
inline float LerpS(float a, float b, float t)
{
    return AddS(MulS(SubS(b, a), t), a);
}
// Shared core (efct_native_noise.h); any non-finite component yields 0.
inline float Noise(const Vec3 &p)
{
    return EfctNative::Noise::ScalarNoiseOrZero(p);
}
}
struct VelocityNoisePayload
{
    Vec3 absoluteValue{}, invertAbsValue{}, spatialOffset{};
    float timeOffset = 0;
    Vec3 outputMin{}, outputMax{1, 1, 1};
    float timeScale = 1, spatialScale = 0.01f;
    uint32_t unused = 0;
    int32_t controlPoint = 0;
    uint8_t localSpace = 0, pad[3]{};
};
static_assert(sizeof(VelocityNoisePayload) == 84);
class VelocityNoise final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(PrevXYZ); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float) override
    {
        using namespace VelocityNoiseMath;
        auto p = ReadPayload<VelocityNoisePayload>(payload, VelocityNoisePayload{});
        p.controlPoint = std::clamp(p.controlPoint, 0, 63); // postload
        const auto &cp = ctx.cps.Get(p.controlPoint);
        const float dt = ctx.prevDt; // collection+0x64
        constexpr Vec3 offsets[3] = {Vec3{0, 0, 0}, Vec3{100000.5f, 300000.25f, 9000001.f},
                                     Vec3{110000.25f, 310000.75f, 9100000.f}};
        auto &s = ctx.particles;
        for (uint32_t i = first; i < first + count; ++i)
        {
            const Vec3 &xyz = s.V(XYZ, i);
            const float time = MulS(AddS(s.F(CreationTime, i), p.timeOffset), p.timeScale);
            Vec3 c;
            for (size_t k = 0; k < 3; ++k)
                c[k] = AddS(MulS(AddS(xyz[k], p.spatialOffset[k]), p.spatialScale), time);
            Vec3 v;
            for (size_t a = 0; a < 3; ++a)
            {
                Vec3 sample;
                for (size_t k = 0; k < 3; ++k)
                    sample[k] = AddS(c[k], offsets[a][k]);
                float n = Noise(sample);
                if (p.absoluteValue[a] != 0)
                    n = std::bit_cast<float>(std::bit_cast<uint32_t>(n) & 0x7fffffffu);
                if (p.invertAbsValue[a] != 0)
                    n = SubS(1.f, n);
                const float factor = p.absoluteValue[a] != 0 ? 1.f : .5f, diff = SubS(p.outputMax[a], p.outputMin[a]);
                v[a] = MulS(AddS(MulS(n, MulS(diff, factor)), AddS(MulS(SubS(1.f, factor), diff), p.outputMin[a])), dt);
            }
            if (p.localSpace)
                v = cp.Direction(v);
            Vec3 &prev = s.V(PrevXYZ, i);
            for (size_t k = 0; k < 3; ++k)
                prev[k] = SubS(prev[k], v[k]);
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<ColorLitPerParticle>(Group::Initializer, "Color Lit Per Particle");
    r.Add<InitFromKilledParentParticle>(Group::Initializer, "Init From Killed Parent Particle");
    r.Add<LifetimeFromTimeToImpact>(Group::Initializer, "Lifetime from Time to Impact");
    r.Add<NormalModifyOffsetRandom>(Group::Initializer, "Normal Modify Offset Random");
    r.Add<PositionAlongPathSequential>(Group::Initializer, "Position Along Path Sequential");
    r.Add<PositionModifyOffsetRandom>(Group::Initializer, "Position Modify Offset Random");
    r.Add<PositionWithinBoxRandom>(Group::Initializer, "Position Within Box Random");
    r.Add<PositionOnModelRandom>(Group::Initializer, "Position on Model Random");
    r.Add<RemapControlPointToVectorInit>(Group::Initializer, "Remap Control Point to Vector");
    r.Add<RemapInitialScalar>(Group::Initializer, "Remap Initial Scalar");
    r.Add<RemapScalarToVector>(Group::Initializer, "Remap Scalar to Vector");
    r.Add<RotationRandom>(Group::Initializer, "Rotation Random");
    r.Add<RotationYawRandom>(Group::Initializer, "Rotation Yaw Random");
    r.Add<SequenceTwoRandom>(Group::Initializer, "Sequence Two Random");
    r.Add<TrailLengthRandom>(Group::Initializer, "Trail Length Random");
    r.Add<VelocityNoise>(Group::Initializer, "Velocity Noise");
}
}
