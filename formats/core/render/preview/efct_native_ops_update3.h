// Native EFCT operators: family Update3. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived); details
// cross-checked where noted.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <cfloat>
#include <cmath>
namespace EfctNative::OpsUpdate3
{

// ---------------------------------------------------------------- helpers
inline constexpr float Pi = 3.14159265358979323846f, TwoPi = 6.28318530717958647692f;
inline constexpr float Deg2Rad = 0.0174533f; // native constant (rate_rad = int*0.0174533)
inline bool ScalarField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && !IsVector(uint32_t(f));
}
inline bool VectorField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && IsVector(uint32_t(f));
}
inline bool AnyField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount;
}
inline bool InMask(int32_t f, uint32_t mask)
{
    return f >= 0 && f < 32 && ((mask >> uint32_t(f)) & 1u) != 0;
}
// Native postload per-field clamp bounds (Ramp Scalar Linear Simple / Spline Random):
// alpha/alpha2 (0x10080) -> [0,1]; radius/trail length/23/24 (0x1800408) -> [0,FLT_MAX]; else +-FLT_MAX.
inline void FieldClampRange(int32_t f, float &lo, float &hi)
{
    if (InMask(f, 0x10080u))
    {
        lo = 0.f;
        hi = 1.f;
    }
    else if (InMask(f, 0x1800408u))
    {
        lo = 0.f;
        hi = FLT_MAX;
    }
    else
    {
        lo = -FLT_MAX;
        hi = FLT_MAX;
    }
}
// unverified: runtime-initialized clamp bounds used by "scale current"
// are unknown; taken as +-FLT_MAX.
inline float ScaleCurrentClamp(float v)
{
    return std::clamp(v, -FLT_MAX, FLT_MAX);
}
// Native clamp form: (x<=0 -> 0), (1<=x -> 1); NaN passes through.
inline float Clamp01Native(float v)
{
    if (v <= 0.f)
        v = 0.f;
    if (1.f <= v)
        v = 1.f;
    return v;
}

// 3x3 row-major matrices (m[row][col]); columns are basis vectors (Source convention).
using Mat3 = std::array<std::array<float, 3>, 3>;
inline Vec3 MulMV(const Mat3 &m, const Vec3 &v)
{
    return {m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2], m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
            m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]};
}
inline Mat3 MulMM(const Mat3 &a, const Mat3 &b)
{
    Mat3 r{};
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j)
            r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
    return r;
}
// MatrixBuildRotationAboutAxis: unit axis, angle in degrees.
// unverified: body not re-derived; standard right-handed Rodrigues form assumed.
inline Mat3 RotationAboutAxis(const Vec3 &a, float degrees)
{
    const float rad = degrees * (Pi / 180.f), s = std::sin(rad), c = std::cos(rad), k = 1.f - c;
    Mat3 m{};
    m[0][0] = a[0] * a[0] * k + c;
    m[0][1] = a[0] * a[1] * k - a[2] * s;
    m[0][2] = a[0] * a[2] * k + a[1] * s;
    m[1][0] = a[1] * a[0] * k + a[2] * s;
    m[1][1] = a[1] * a[1] * k + c;
    m[1][2] = a[1] * a[2] * k - a[0] * s;
    m[2][0] = a[2] * a[0] * k - a[1] * s;
    m[2][1] = a[2] * a[1] * k + a[0] * s;
    m[2][2] = a[2] * a[2] * k + c;
    return m;
}
// unverified: Euler<->rotation conversion assumed to be Source AngleMatrix/MatrixAngles
// (pitch,yaw,roll); the native quaternion path was not re-derived here.
inline Mat3 AngleMatrix(float pitch, float yaw, float roll)
{
    const float sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw), sr = std::sin(roll),
                cr = std::cos(roll);
    Mat3 m{};
    m[0][0] = cp * cy;
    m[1][0] = cp * sy;
    m[2][0] = -sp;
    m[0][1] = sr * sp * cy - cr * sy;
    m[1][1] = sr * sp * sy + cr * cy;
    m[2][1] = sr * cp;
    m[0][2] = cr * sp * cy + sr * sy;
    m[1][2] = cr * sp * sy - sr * cy;
    m[2][2] = cr * cp;
    return m;
}
inline void MatrixAngles(const Mat3 &m, float &pitch, float &yaw, float &roll)
{
    const float f0 = m[0][0], f1 = m[1][0], f2 = m[2][0], l0 = m[0][1], l1 = m[1][1], l2 = m[2][1], u2 = m[2][2];
    const float xy = std::sqrt(f0 * f0 + f1 * f1);
    if (xy > 0.001f)
    {
        yaw = std::atan2(f1, f0);
        pitch = std::atan2(-f2, xy);
        roll = std::atan2(l2, u2);
    }
    else
    {
        yaw = std::atan2(-l0, l1);
        pitch = std::atan2(-f2, xy);
        roll = 0.f;
    }
}
// unverified: native skips this wrap while a collection-state condition holds
// (coll+0x50/+0x54/+0x58/+0x210/+0xad, meaning unresolved); the preview always wraps.
inline float WrapOnce(float a)
{
    if (a > TwoPi)
        a -= TwoPi;
    else if (a < -TwoPi)
        a += TwoPi;
    return a;
}

// Percentage of a particle between two CPs (Remap Percentage Between Two Control Points).
inline float PercentageBetween(const Vec3 &a, const Vec3 &b, const Vec3 &p, bool radial)
{
    const Vec3 ab = Sub(b, a);
    const float l = Length(ab);
    if (radial)
        return Length(Sub(a, p)) * (1.f / (l + FLT_EPSILON));
    if (l == 0.f)
        return 0.f;
    return Dot(Sub(p, a), ab) / Dot(ab, ab);
}

// VectorVectors: right = normalize(fwd x Z), up = right x fwd;
// vertical forward -> right (0,-1,0), up (-fwd.z,0,0).
inline void VectorVectors(const Vec3 &f, Vec3 &right, Vec3 &up)
{
    if (std::abs(f[0]) >= FLT_EPSILON || std::abs(f[1]) >= FLT_EPSILON)
    { // unverified: threshold taken as FLT_EPSILON
        right = Normalize(Vec3{f[1], -f[0], 0.f}, Vec3{0, -1, 0});
        up = Normalize(Cross(right, f));
    }
    else
    {
        right = {0, -1, 0};
        up = {-f[2], 0, 0};
    }
}

// ---- Clamp Scalar (operators, 12 bytes) ----
struct ClampScalarPayload
{
    int32_t field = 3;
    float minimum = 0, maximum = 1;
};
static_assert(sizeof(ClampScalarPayload) == 12);
class ClampScalar final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<ClampScalarPayload>(payload);
        if (!ScalarField(p.field))
            return; // native does not range-check; preview guards
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float &v = s.F(uint32_t(p.field), i);
            const float c = (v >= p.minimum && v <= p.maximum) ? v : (v < p.minimum ? p.minimum : p.maximum);
            v = v + (c - v) * strength;
        }
    }
};

// ---- Lifespan Decay (operators, 1 byte, never read) ----
class LifespanDecay final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (life <= ctx.now - s.F(CreationTime, i) || life <= 0.f)
                s.Kill(i);
        }
    }
};

// ---- Movement Rotate Particle Around Axis (operators, 24 bytes) ----
#pragma pack(push, 1)
struct RotateAroundAxisPayload
{
    Vec3 axis{0, 0, 1};
    float rate = 180.f;
    int32_t cp = 0;
    uint8_t local = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(RotateAroundAxisPayload) == 24);
class MovementRotateParticleAroundAxis final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RotateAroundAxisPayload>(payload);
        const Vec3 axis0 = Normalize(p.axis); // postload renormalizes
        const ControlPoint &cp = ctx.cps[p.cp];
        const Vec3 axis = p.local ? cp.Direction(axis0) : axis0;
        const Mat3 r = RotationAboutAxis(axis, p.rate * ctx.dt);
        const Vec3 c = cp.position;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            for (uint32_t a : {uint32_t(XYZ), uint32_t(PrevXYZ)})
            {
                Vec3 &v = s.V(a, i);
                const Vec3 rotated = Add(c, MulMV(r, Sub(v, c)));
                v = Add(v, Mul(Sub(rotated, v), strength));
            }
    }
};

// ---- Ramp Scalar Spline Random (operators, 36 bytes) ----
struct RampSplineRandomPayload
{
    int32_t field = 3;
    float rateMin = 0, rateMax = 0, startMin = 0, startMax = 0, endMin = 1, endMax = 1;
    uint8_t proportional = 1, easeOut = 0, pad[2]{};
    float bias = 0.5f;
};
static_assert(sizeof(RampSplineRandomPayload) == 36);
class RampScalarSplineRandom final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RampSplineRandomPayload>(payload);
        if (!ScalarField(p.field))
            return;
        float lo, hi;
        FieldClampRange(p.field, lo, hi);
        const float k = strength * ctx.dt;
        const float b = std::clamp(p.bias, 0.01f, 0.99f);
        // Native seed = col+0x704 + col+0x708 (randomOffset: reset to 0 per operator pass and
        // +0x11 after every operator that actually ran).
        const uint32_t seed = ctx.random.seed + randomOffset;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0.f))
                continue;
            const uint32_t pid = s.U(ParticleID, i);
            const float start = p.startMin + (p.startMax - p.startMin) * RandomStream::At(seed + pid + 11u);
            const float end = p.endMin + (p.endMax - p.endMin) * RandomStream::At(seed + pid + 12u);
            const float age = ctx.now - s.F(CreationTime, i);
            const float time = p.proportional ? age / life : age;
            if (!(start <= time && time < end))
                continue;
            float t = std::clamp((time - start) / (end - start), 0.f, 1.f);
            if (p.easeOut)
                t = 2.f * (t > 0.5f ? 1.f - t : t);
            t = t / ((1.f / b - 2.f) * (1.f - t) + 1.f);
            const float rate = p.rateMin + (p.rateMax - p.rateMin) * RandomStream::At(seed + pid);
            float &v = s.F(uint32_t(p.field), i);
            v = std::clamp(v + t * k * rate, lo, hi);
        }
    }
};

// ---- Remap Percentage Between Two Control Points to Vector (operators, 48 bytes) ----
struct PercentToVectorPayload
{
    float inMin = 0, inMax = 1;
    int32_t field = 6;
    Vec3 outMin{0, 0, 0}, outMax{1, 1, 1};
    int32_t startCP = 0, endCP = 1;
    uint8_t scaleInitial = 0, scaleCurrent = 0, activeRange = 0, radial = 0;
};
static_assert(sizeof(PercentToVectorPayload) == 48);
class RemapPercentageBetweenTwoCPsToVector final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    { // strength unused (native)
        const auto p = ReadPayload<PercentToVectorPayload>(payload);
        if (!VectorField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const Vec3 a = ctx.cps[std::clamp(p.startCP, 0, 63)].position, b = ctx.cps[std::clamp(p.endCP, 0, 63)].position;
        const float div = p.inMax == p.inMin ? 1.f : p.inMax - p.inMin;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float pct = PercentageBetween(a, b, s.V(XYZ, i), p.radial != 0);
            if (p.activeRange && !(p.inMin <= pct && pct <= p.inMax))
                continue;
            const float t = std::clamp((pct - p.inMin) / div, 0.f, 1.f);
            Vec3 v;
            for (size_t c = 0; c < 3; ++c)
                v[c] = p.outMin[c] + (p.outMax[c] - p.outMin[c]) * t;
            if (p.scaleInitial)
            {
                const Vec3 &init = s.InitV(f, i);
                for (size_t c = 0; c < 3; ++c)
                    v[c] *= init[c];
            }
            if (p.scaleCurrent)
            {
                const Vec3 &cur = s.V(f, i);
                for (size_t c = 0; c < 3; ++c)
                    v[c] = ScaleCurrentClamp(v[c] * cur[c]);
            }
            s.V(f, i) = v;
        }
    }
};

// ---- Rotation about 3D Axis (operators, 28 bytes) ----
#pragma pack(push, 1)
struct Rotation3DAxisPayload
{
    uint8_t modulateRollSpeed = 0, decay = 0, pad[2]{};
    float startRate = 360.f, decayTime = 1.f, decayedRate = 0.f;
    Vec3 axis{0, 0, 1};
};
#pragma pack(pop)
static_assert(sizeof(Rotation3DAxisPayload) == 28);
class RotationAbout3DAxis final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<Rotation3DAxisPayload>(payload);
        const float m = std::max({std::abs(p.axis[0]), std::abs(p.axis[1]), std::abs(p.axis[2])});
        const Vec3 axis = m <= 0.01f ? Vec3{0, 0, 1} : Normalize(p.axis); // postload
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float rate = p.startRate;
            if (p.decay && p.decayTime != 0.f)
            { // decay always spans one lifetime (decayTime only gates)
                const float age = ctx.now - s.F(CreationTime, i), life = s.F(Lifetime, i);
                rate = life != 0.f ? p.startRate + (p.decayedRate - p.startRate) * age / life
                                   : (age >= 0.f ? p.decayedRate : p.startRate);
            }
            if (p.modulateRollSpeed)
                rate *= s.F(RollSpeed, i);
            const Mat3 r = RotationAboutAxis(axis, rate * ctx.dt);
            float pitch, yaw, roll;
            MatrixAngles(MulMM(r, AngleMatrix(s.F(Pitch, i), s.F(Yaw, i), s.F(Roll, i))), pitch, yaw, roll);
            s.F(Pitch, i) = WrapOnce(pitch);
            s.F(Yaw, i) = WrapOnce(yaw);
            s.F(Roll, i) = WrapOnce(roll);
        }
    }
};

// ---- Stop Effect after Duration (operators, 16 bytes) ----
struct StopAfterDurationPayload
{
    float duration = 1.f;
    int32_t cp = -1, field = 0;
    uint8_t destroyAll = 0, playEndCap = 1, pad[2]{};
};
static_assert(sizeof(StopAfterDurationPayload) == 16);
class StopEffectAfterDuration final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        if (ctx.system.EmissionStopped())
            return; // native sys+0xaa (assumed "already stopped")
        const auto p = ReadPayload<StopAfterDurationPayload>(payload);
        const int32_t cp = std::clamp(p.cp, -1, 64), field = std::clamp(p.field, 0, 2);
        float d = p.duration;
        if (cp >= 0)
            d *= ctx.cps[cp].position[size_t(field)];
        if (d < ctx.now)
            ctx.system.StopEmission(p.destroyAll != 0, p.playEndCap != 0, false);
    }
};

// ---- Cull when crossing plane (operators, 20 bytes) ----
struct CullPlanePayload
{
    int32_t cp = 0;
    float offset = 0;
    Vec3 normal{0, 0, 1};
};
static_assert(sizeof(CullPlanePayload) == 20);
class CullWhenCrossingPlane final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<CullPlanePayload>(payload);
        const Vec3 n = Normalize(p.normal);
        const Vec3 origin = Sub(ctx.cps[p.cp].position, Mul(n, p.offset));
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            if (std::signbit(Dot(Sub(s.V(XYZ, i), origin), n)))
                s.Kill(i);
    }
};

// ---- Movement Dampen Relative to Control Point (operators, 12 bytes) ----
struct DampenRelativePayload
{
    int32_t cp = 0;
    float range = 100.f, scale = 1.f;
};
static_assert(sizeof(DampenRelativePayload) == 12);
class MovementDampenRelativeToCP final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<DampenRelativePayload>(payload);
        if (!(p.range > 0.f))
            return;
        const Vec3 c = ctx.cps[p.cp].position;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            Vec3 &x = s.V(XYZ, i);
            const Vec3 &q = s.V(PrevXYZ, i);
            const float d = Length(Sub(x, c));
            if (!(d <= p.range))
                continue;
            const float f = std::pow(d / p.range, p.scale);
            const Vec3 target = Add(q, Mul(Sub(x, q), f));
            x = Add(x, Mul(Sub(target, x), strength));
        }
    }
};

// ---- Orient Toward Player (operators, 8 bytes) ----
struct OrientTowardPlayerPayload
{
    int32_t cp = 0;
    uint8_t flatten = 0, pad[3]{};
};
static_assert(sizeof(OrientTowardPlayerPayload) == 8);
class OrientTowardPlayer final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<OrientTowardPlayerPayload>(payload);
        const Vec3 pos = ctx.cps[p.cp].position;
        Vec3 d = Sub(ctx.env.player, pos); // native: local player / view origin
        if (p.flatten)
            d[2] = 0.f;
        if (std::max({std::abs(d[0]), std::abs(d[1]), std::abs(d[2])}) <= 0.01f)
            d = {1, 0, 0};
        const Vec3 fwd = Mul(d, 1.f / std::max(Length(d), FLT_EPSILON));
        Vec3 right, up;
        VectorVectors(fwd, right, up);
        if (p.cp < 0 || p.cp >= int32_t(ControlPointCount))
            return; // setter bounds-checks the unclamped index
        ctx.cps.SetOrientation(p.cp, fwd, right, up);
    }
};

// ---- Remap Control Point to Vector (operators, 72 bytes) ----
// Operate follows the game's behaviour.
struct RemapCPToVectorPayload
{
    float opStart = -1, opEnd = -1;
    int32_t inputCP = 0;
    Vec3 inMin{}, inMax{};
    int32_t field = 0;
    Vec3 outMin{}, outMax{};
    uint8_t scaleInitial = 0, scaleCurrent = 0, offset = 0, accelerate = 0;
    int32_t localCP = -1;
};
static_assert(sizeof(RemapCPToVectorPayload) == 72);
class RemapControlPointToVector final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapCPToVectorPayload>(payload);
        if (!AnyField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const bool vec = IsVector(f);
        const Vec3 P = ctx.cps[p.inputCP].position; // native samples the CP at the current time
        Vec3 oMin = p.outMin, oMax = p.outMax;
        if (p.localCP != -1)
        {
            const auto &cp = ctx.cps[p.localCP];
            oMin = cp.Direction(oMin);
            oMax = cp.Direction(oMax);
        }
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float ct = s.F(CreationTime, i);
            if (!((p.opStart <= ct && ct < p.opEnd) || p.opStart == -1.f || p.opEnd == -1.f))
                continue;
            Vec3 v;
            for (size_t c = 0; c < 3; ++c)
            {
                if (p.inMin[c] == p.inMax[c])
                    v[c] = 0.f <= P[c] - p.inMax[c] ? oMax[c] : oMin[c];
                else
                    v[c] =
                        (oMax[c] - oMin[c]) * Clamp01Native((P[c] - p.inMin[c]) / (p.inMax[c] - p.inMin[c])) + oMin[c];
            }
            // Scalar output fields: only the x lane is used (native writes SoA lanes of the field).
            auto get = [&](uint32_t a) -> Vec3 {
                return IsVector(a) ? s.V(a, i) : Vec3{s.F(a, i), 0, 0};
            };
            auto set = [&](uint32_t a, const Vec3 &w) {
                if (IsVector(a))
                    s.V(a, i) = w;
                else
                    s.F(a, i) = w[0];
            };
            if (p.scaleInitial)
            {
                const Vec3 init = vec ? s.InitV(f, i) : Vec3{s.InitF(f, i), 0, 0};
                for (size_t c = 0; c < 3; ++c)
                    v[c] *= init[c];
            }
            if (p.scaleCurrent)
            {
                const float x = get(f)[0];
                for (size_t c = 0; c < 3; ++c)
                    v[c] = ScaleCurrentClamp(v[c] * x);
            }
            if (InMask(p.field, 0x100C0u))
            {
                set(f, {v[0] * v[0], v[1] * v[1], v[2] * v[2]});
                continue;
            }
            const Vec3 cur = get(f);
            Vec3 &prev = s.V(PrevXYZ, i);
            // Native writes PrevXYZ for every non tint/alpha field (not only XYZ).
            if (!p.accelerate)
            {
                if (p.offset)
                {
                    const Vec3 w = Add(v, cur);
                    set(f, w);
                    prev = Add(w, prev);
                }
                else
                {
                    set(f, v);
                    prev = v;
                }
            }
            else if (!p.offset)
                set(f, Mul(v, ctx.dt));
            else
            {
                const Vec3 w = Add(v, cur);
                set(f, Add(Mul(w, ctx.dt), w));
                prev = Add(w, prev);
            }
        }
    }
};

// ---- Remap World CP to Screen CP (operators, 12 bytes) ----
struct WorldCPToScreenPayload
{
    int32_t inputCP = 0, outputCP = -1;
    float maxCoord = 1000.f;
};
static_assert(sizeof(WorldCPToScreenPayload) == 12);
class RemapWorldCPToScreenCP final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        auto p = ReadPayload<WorldCPToScreenPayload>(payload);
        if (p.outputCP == p.inputCP)
            p.outputCP = -1; // postload
        if (p.outputCP < 0 || p.outputCP >= int32_t(ControlPointCount))
            return;
        const Vec3 pos = ctx.cps[std::clamp(p.inputCP, 0, 63)].position;
        // Engine view-projection via ScreenTransform (no divide
        // when behind) and viewport size (vfunc 0xE0), from the host's Environment view.
        Vec3 sc{};
        bool behind;
        float w = ctx.env.screenWidth, h = ctx.env.screenHeight;
        if (ctx.env.hasView)
            behind = ctx.env.ProjectToScreen(pos, sc);
        else
        { // host supplied no view: camera at env.player along env.playerForward, 90 deg FOV, 1920x1080
            const Vec3 fwd = Normalize(ctx.env.playerForward, Vec3{1, 0, 0});
            Vec3 right, up;
            VectorVectors(fwd, right, up);
            w = 1920.f;
            h = 1080.f;
            const float tanX = 1.f, tanY = tanX * h / w;
            const Vec3 rel = Sub(pos, ctx.env.player);
            const float cx = Dot(rel, right) / tanX, cy = Dot(rel, up) / tanY, cw = Dot(rel, fwd);
            sc = {cx, cy, 0.f};
            behind = cw < 0.001f;
            if (!behind)
            {
                sc[0] = cx / cw;
                sc[1] = cy / cw;
            }
        }
        const float k = 100.f / std::max({w, h, 1.f});
        sc[0] *= w * k;
        sc[1] *= h * k;
        sc[2] = behind ? -p.maxCoord : 0.f;
        if (p.maxCoord > 0.f)
        {
            sc[0] = std::clamp(sc[0], -p.maxCoord, p.maxCoord);
            sc[1] = std::clamp(sc[1], -p.maxCoord, p.maxCoord);
        }
        ctx.cps.SetPosition(p.outputCP, sc);
    }
};

// ---- Set Control Point To Particles' Center (operators, 16 bytes) ----
struct SetCPToCenterPayload
{
    int32_t cp = 1;
    Vec3 offset{0, 0, 0};
};
static_assert(sizeof(SetCPToCenterPayload) == 16);
class SetControlPointToParticlesCenter final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPToCenterPayload>(payload);
        if (p.cp >= int32_t(ControlPointCount))
            return;
        // Collection bounding box (sys+0x1d0/+0x1dc); native does not test the valid flag.
        Vec3 lo, hi;
        ctx.system.CollectionBounds(lo, hi);
        ctx.cps.SetPosition(std::max(p.cp, 0), Add(Mul(Add(lo, hi), 0.5f), p.offset));
    }
};

// Alpha Fade and Decay smoothstep and zero-width inverse (ported from efct_lifetime_appearance.h).
inline float FadeInverseWidth(float width)
{
    return width == 0.f ? 8388608.f : 1.f / width;
}
inline float FadeSmoothStep(float value)
{
    const float t = std::clamp(value, 0.f, 1.f);
    return (3.f - 2.f * t) * t * t;
}

// ---- Alpha Fade and Decay for Tracers (operators, 24 bytes) ----
struct FadeDecayTracersPayload
{
    float startAlpha = 1, endAlpha = 0, inStart = 0, inEnd = 0.5f, outStart = 0.5f, outEnd = 1;
};
static_assert(sizeof(FadeDecayTracersPayload) == 24);
class AlphaFadeAndDecayForTracers final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    { // strength ignored (native)
        const auto p = ReadPayload<FadeDecayTracersPayload>(payload);
        const float invIn = FadeInverseWidth(p.inEnd - p.inStart), invOut = FadeInverseWidth(p.outEnd - p.outStart);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i), ct = s.F(CreationTime, i), age = ctx.now - ct;
            if (life <= age)
            {
                const float prevAge = (ctx.now - ctx.dt) - ct;
                if (life <= prevAge)
                {
                    s.Kill(i);
                    continue;
                }
                const float frac = (life - prevAge) / ctx.dt; // expired this frame: clip the tracer at end of life
                Vec3 &x = s.V(XYZ, i);
                const Vec3 &q = s.V(PrevXYZ, i);
                x = Add(q, Mul(Sub(x, q), frac));
                s.F(TrailLength, i) *= frac;
                continue;
            }
            const float t = age / (life == 0.f ? FLT_EPSILON : life);
            const float init = s.InitF(Alpha, i);
            if (p.inStart <= t && t < p.inEnd)
            {
                const float a0 = init * p.startAlpha;
                s.F(Alpha, i) = a0 + (init - a0) * FadeSmoothStep((t - p.inStart) * invIn);
            }
            if (p.outStart <= t && t < p.outEnd)
                s.F(Alpha, i) = init + (init * p.endAlpha - init) * FadeSmoothStep((t - p.outStart) * invOut);
        }
    }
};

// ---- Lerp Initial Scalar (operators, 16 bytes) ----
struct LerpInitialScalarPayload
{
    float start = 0, end = 1;
    int32_t field = 3;
    float value = 1;
};
static_assert(sizeof(LerpInitialScalarPayload) == 16);
class LerpInitialScalar final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<LerpInitialScalarPayload>(payload);
        if (!ScalarField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float t = (ctx.now - s.F(CreationTime, i)) / (s.F(Lifetime, i) + 1.1920929e-7f);
            if (!(p.start <= t && t <= p.end))
                continue;
            const float init = s.InitF(f, i);
            float v;
            if (p.start == p.end)
                v = t < p.end ? init : p.value;
            else
                v = init + (p.value - init) * std::clamp((t - p.start) / (p.end - p.start), 0.f, 1.f);
            float &cur = s.F(f, i);
            cur += (v - cur) * strength;
        }
    }
};

// ---- Movement Place On Ground (operators, 164 bytes) ----
// Operate and postload follow the game's behaviour.
struct PlaceOnGroundPayload
{
    float offset = 0;
    uint8_t killNoCollision = 0, includeWater = 0, pad[2]{};
    float maxTrace = 128.f, traceOffset = 64.f;
    char collisionGroup[128]{'N', 'O', 'N', 'E'};
    int32_t refCP1 = -1, refCP2 = -1;
    float tolerance = 32.f, lerpRate = 0.f;
    int32_t lerpCP = -1;
};
static_assert(sizeof(PlaceOnGroundPayload) == 164);
// preview world: ground plane only. Straight-down trace against the environment ground height. A start below the
// plane is treated as start-solid (hit at the start point; unverified). Returns hit.
inline bool TraceDownGround(float startZ, float endZ, float &hitZ, float ground)
{
    if (startZ < ground)
    {
        hitZ = startZ;
        return true;
    }
    if (endZ <= ground)
    {
        hitZ = ground;
        return true;
    }
    hitZ = endZ;
    return false;
}
class MovementPlaceOnGround final : public Operator
{
    // Native operator context (0x28 bytes): last CP1/CP2/lerp-CP positions, last retrace time.
    Vec3 last1{}, last2{}, lastLerp{};
    float lastTime = 0;
    bool started = false;
    void Init(const SimContext &ctx)
    {
        const Vec3 big{FLT_MAX, FLT_MAX, FLT_MAX};
        last1 = big;
        last2 = big;
        lastLerp = big;
        lastTime = ctx.now;
        started = true;
    }

  public:
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back("Movement Place On Ground: traces against a ground plane at z=0 only");
    }
    void Start(SimContext &ctx) override { Init(ctx); }
    void Operate(SimContext &ctx, float) override
    { // strength ignored (native)
        if (!started)
            Init(ctx);
        const auto p = ReadPayload<PlaceOnGroundPayload>(payload);
        const bool cpTracking = !(p.refCP1 < 0 && p.refCP2 < 0 && p.lerpCP < 0) && p.tolerance > 0.f;
        const bool interpolate = !(p.lerpCP < 0 && p.lerpRate <= 0.f);
        bool retrace = false, retraceAll = false;
        float t = 0.f;
        auto track = [&](int32_t cp, Vec3 &last, bool flag) {
            if (cp < 0)
                return;
            const Vec3 pos = ctx.cps[cp].position;
            const float d = Length(Sub(pos, last));
            if (p.tolerance <= d && d != p.tolerance)
            {
                last = pos;
                if (flag)
                {
                    retrace = retraceAll = true;
                    lastTime = ctx.now;
                }
            }
        };
        if (!cpTracking)
        {
            if (!interpolate)
                retrace = retraceAll = true;
        }
        else
        {
            track(p.refCP1, last1, true);
            track(p.refCP2, last2, true);
            track(p.lerpCP, lastLerp, false);
        }
        if (interpolate)
        {
            if (p.lerpRate <= 0.f)
            {
                if (p.lerpCP >= 0)
                {
                    const float x = Length(Sub(ctx.cps[p.lerpCP].position, lastLerp)) / p.tolerance;
                    t = (0.f <= x && x <= 1.f) ? x : 1.f;
                }
            }
            else
            {
                const float t0 = lastTime, t1 = p.lerpRate + t0;
                bool full = false;
                if (t0 == t1)
                {
                    if (0.f <= ctx.now - t1)
                    {
                        t = 1.f;
                        full = true;
                    }
                }
                else
                {
                    t = Clamp01Native((ctx.now - t0) / (t1 - t0));
                    full = t == 1.f;
                }
                if (full && !cpTracking)
                {
                    retrace = retraceAll = true;
                    lastTime = ctx.now;
                }
            }
        }
        if (!retrace && !interpolate)
            return;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            Vec3 &x = s.V(XYZ, i);
            Vec3 &q = s.V(PrevXYZ, i);
            Vec3 &st = s.V(HitboxOffset, i); // attr 15 = (fromZ, valid 1.0, toZ)
            float from = st[0], valid = st[1], to = st[2];
            float z = x[2], prevZ = q[2];
            if (interpolate && valid != 1.f)
            {
                retrace = retraceAll = true;
                to = x[2];
                from = x[2];
                valid = 1.f;
            }
            if (retrace)
            {
                const float startZ = x[2] + p.traceOffset, endZ = startZ - p.maxTrace;
                float hitZ;
                const bool hit = TraceDownGround(startZ, endZ, hitZ, ctx.env.groundHeight);
                retrace = retraceAll;
                if (!hit && p.killNoCollision)
                    s.F(Lifetime, i) = -1.f;
                else
                {
                    const float g = hitZ + p.offset; // no hit: native uses the trace end point
                    if (interpolate)
                    {
                        st = {to, valid, g};
                        from = to;
                        to = g;
                    }
                    else
                    {
                        z = g;
                        prevZ = g;
                    }
                }
            }
            if (interpolate)
            {
                z = (to - from) * t + from;
                prevZ = z;
            }
            x[2] = z;
            q[2] = prevZ;
        }
    }
};

// ---- Ramp Scalar Linear Simple (operators, 16 bytes) ----
struct RampLinearSimplePayload
{
    int32_t field = 3;
    float rate = 0, start = 0, end = 1;
};
static_assert(sizeof(RampLinearSimplePayload) == 16);
class RampScalarLinearSimple final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RampLinearSimplePayload>(payload);
        if (!ScalarField(p.field))
            return;
        float lo, hi;
        FieldClampRange(p.field, lo, hi);
        const float step = p.rate * ctx.dt * strength;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0.f))
                continue;
            const float age = (ctx.now - s.F(CreationTime, i)) * (1.f / life); // native rcpps (approximate reciprocal)
            if (!(p.start <= age && age < p.end))
                continue;
            float &v = s.F(uint32_t(p.field), i);
            v = std::clamp(v + step, lo, hi);
        }
    }
};

// ---- Remap Percentage Between Two Control Points to Scalar (operators, 32 bytes) ----
struct PercentToScalarPayload
{
    float inMin = 0, inMax = 1;
    int32_t field = 3;
    float outMin = 0, outMax = 1;
    int32_t startCP = 0, endCP = 1;
    uint8_t scaleInitial = 0, scaleCurrent = 0, activeRange = 0, radial = 1;
};
static_assert(sizeof(PercentToScalarPayload) == 32);
class RemapPercentageBetweenTwoCPsToScalar final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    { // strength unused (native)
        auto p = ReadPayload<PercentToScalarPayload>(payload);
        if (!ScalarField(p.field))
            return;
        if (InMask(p.field, 0x10080u))
        {
            p.outMin = std::clamp(p.outMin, 0.f, 1.f);
            p.outMax = std::clamp(p.outMax, 0.f, 1.f);
        } // postload
        const uint32_t f = uint32_t(p.field);
        const Vec3 a = ctx.cps[std::clamp(p.startCP, 0, 63)].position, b = ctx.cps[std::clamp(p.endCP, 0, 63)].position;
        const float div = p.inMax == p.inMin ? 1.f : p.inMax - p.inMin;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float pct = PercentageBetween(a, b, s.V(XYZ, i), p.radial != 0);
            if (p.activeRange && !(p.inMin <= pct && pct <= p.inMax))
                continue;
            float v = p.outMin + std::clamp((pct - p.inMin) / div, 0.f, 1.f) * (p.outMax - p.outMin);
            if (p.scaleInitial)
                v *= s.InitF(f, i);
            if (p.scaleCurrent)
                v = ScaleCurrentClamp(s.F(f, i) * v);
            s.F(f, i) = v;
        }
    }
};

// ---- Rotation Spin Yaw (operators, 16 bytes) ----
struct SpinYawPayload
{
    int32_t rateDegrees = 0;
    float stopTime = 0;
    int32_t minRateDegrees = 0;
    uint8_t reverse = 0, pad[3]{};
};
static_assert(sizeof(SpinYawPayload) == 16);
class RotationSpinYaw final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<SpinYawPayload>(payload);
        const float rateRad = float(p.rateDegrees) * Deg2Rad, minRad = float(p.minRateDegrees) * Deg2Rad;
        const float rate = rateRad * strength;
        if (rate == 0.f)
            return;
        float drot = std::abs(rate * TwoPi) * ctx.dt; // native quirk: radians then *2pi
        if (p.stopTime == 0.f)
            drot = std::fmod(drot, TwoPi);
        if (rate < 0.f)
            drot = -drot;
        const float minD = std::abs(minRad * TwoPi) * ctx.dt;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float lifespan = s.F(Lifetime, i);
            if (!(lifespan > 0.f))
                continue; // stored only for lifespan > 0
            const float oo = p.stopTime != 0.f ? 1.f / (lifespan * p.stopTime) : 0.f;
            const float scale = std::max(0.f, 1.f - (ctx.now - s.F(CreationTime, i)) * oo);
            float d = drot * scale;
            if (d <= minD)
                d = minD;
            if (p.reverse)
                d = -d;
            s.F(Yaw, i) = WrapOnce(s.F(Yaw, i) + d);
        }
    }
};

// ---- Sound Meter Scalar (operators, 32 bytes) ----
struct SoundMeterPayload
{
    uint8_t synthetic = 0, pad0[3]{};
    int32_t meter = 0;
    float inMin = 0, inMax = 1;
    int32_t field = 7;
    float outMin = 0, outMax = 1;
    uint8_t scaleInitial = 0, pad1[3]{};
};
static_assert(sizeof(SoundMeterPayload) == 32);
class SoundMeterScalar final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        if (!ReadPayload<SoundMeterPayload>(payload).synthetic)
            d.notes.push_back("Sound Meter Scalar: no sound system in preview, meter level 0");
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<SoundMeterPayload>(payload);
        if (!ScalarField(p.field))
            return;
        float lo = p.outMin, hi = p.outMax;
        if (InMask(p.field, 0x10080u))
        {
            lo = std::clamp(lo, 0.f, 1.f);
            hi = std::clamp(hi, 0.f, 1.f);
        }
        float m = 0.f; // preview: sound meter level 0
        if (p.synthetic)
        {
            const float t = std::fmod(ctx.now, 10.f);
            m = ((std::sin(23.f * t) + std::sin(5.f * t) + std::sin(13.f * t)) + 2.f) * 0.25f;
        }
        const float v = p.inMin == p.inMax ? (m - p.inMax < 0.f ? lo : hi)
                                           : lo + (hi - lo) * std::clamp((m - p.inMin) / (p.inMax - p.inMin), 0.f, 1.f);
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float target = p.scaleInitial ? v * s.InitF(f, i) : v;
            float &cur = s.F(f, i);
            cur += (target - cur) * strength;
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<ClampScalar>(Group::Operator, "Clamp Scalar");
    r.Add<LifespanDecay>(Group::Operator, "Lifespan Decay");
    r.Add<MovementRotateParticleAroundAxis>(Group::Operator, "Movement Rotate Particle Around Axis");
    r.Add<RampScalarSplineRandom>(Group::Operator, "Ramp Scalar Spline Random");
    r.Add<RemapPercentageBetweenTwoCPsToVector>(Group::Operator,
                                                "Remap Percentage Between Two Control Points to Vector");
    r.Add<RotationAbout3DAxis>(Group::Operator, "Rotation about 3D Axis");
    r.Add<StopEffectAfterDuration>(Group::Operator, "Stop Effect after Duration");
    r.Add<CullWhenCrossingPlane>(Group::Operator, "Cull when crossing plane");
    r.Add<MovementDampenRelativeToCP>(Group::Operator, "Movement Dampen Relative to Control Point");
    r.Add<OrientTowardPlayer>(Group::Operator, "Orient Toward Player");
    r.Add<RemapControlPointToVector>(Group::Operator, "Remap Control Point to Vector");
    r.Add<RemapWorldCPToScreenCP>(Group::Operator, "Remap World CP to Screen CP");
    r.Add<SetControlPointToParticlesCenter>(Group::Operator, "Set Control Point To Particles' Center");
    r.Add<AlphaFadeAndDecayForTracers>(Group::Operator, "Alpha Fade and Decay for Tracers");
    r.Add<LerpInitialScalar>(Group::Operator, "Lerp Initial Scalar");
    r.Add<MovementPlaceOnGround>(Group::Operator, "Movement Place On Ground");
    r.Add<RampScalarLinearSimple>(Group::Operator, "Ramp Scalar Linear Simple");
    r.Add<RemapPercentageBetweenTwoCPsToScalar>(Group::Operator,
                                                "Remap Percentage Between Two Control Points to Scalar");
    r.Add<RotationSpinYaw>(Group::Operator, "Rotation Spin Yaw");
    r.Add<SoundMeterScalar>(Group::Operator, "Sound Meter Scalar");
}
}
