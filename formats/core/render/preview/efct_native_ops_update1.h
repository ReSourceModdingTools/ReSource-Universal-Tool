// Native EFCT operators: family Update1. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
// Ported legacy math: Oscillate wave (efct_oscillate_simple.h), quarter power
// (efct_alpha_fade_random.h), Spin Roll (efct_rotation_operators.h), Fade and
// Decay postload (efct_lifetime_appearance.h).
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <limits>
#include <xmmintrin.h>
namespace EfctNative::OpsUpdate1
{

// ------------------------------------------------------------------ helpers ---
inline constexpr float FltEps = 1.1920929e-7f, FltMax = std::numeric_limits<float>::max();
inline constexpr float Pi = 3.1415927f, TwoPi = 6.2831855f, DegToRad = .017453292f;
// x86 reciprocal estimate (native rcpps), as the legacy core used.
inline float Rcp(float x)
{
    return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(x)));
}
inline float SmoothStep01(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return (3.f - 2.f * t) * t * t;
}
inline bool ScalarField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && !IsVector(uint32_t(f));
}
inline bool VectorField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && IsVector(uint32_t(f));
}
// Native postload clamp ranges by attribute (alpha fields 7/16 -> [0,1]; 3,10,23,24 -> [0,FLT_MAX]).
struct Bounds
{
    float lo, hi;
};
inline Bounds FieldBounds(int32_t field)
{
    if (field < 0 || field >= 32)
        return {-FltMax, FltMax};
    const uint32_t bit = 1u << uint32_t(field);
    if (bit & 0x10080u)
        return {0.f, 1.f};
    return {(bit & 0x1800408u) ? 0.f : -FltMax, FltMax};
}
// Per-particle stable random: randTable[(id + col+0x704 + col+0x708 + o) & 0xfff].
// col+0x708 = Operator::randomOffset.
inline float ParticleRandom(const SimContext &ctx, const Operator &op, uint32_t i, uint32_t o)
{
    return RandomStream::At(ctx.particles.U(ParticleID, i) + ctx.random.seed + op.randomOffset + o);
}
// Legacy EfctOscillateSimple::Wave: parabolic sin(pi*x) estimate, period 2.
inline float Wave(float phase)
{
    if (!std::isfinite(phase))
        return 0.f;
    const float magnitude = std::abs(phase);
    float integral = std::bit_cast<float>(std::bit_cast<uint32_t>(magnitude + 8388608.f) & 0xfffffffeu) - 8388608.f;
    if (magnitude < integral)
        integral -= 2.f;
    float remainder = magnitude - integral;
    const bool second = remainder >= 1.f;
    if (second)
        remainder -= 1.f;
    const float value = (4.f - remainder * 4.f) * remainder;
    const uint32_t sign = (std::bit_cast<uint32_t>(phase) ^ (second ? 0x80000000u : 0u)) & 0x80000000u;
    return std::bit_cast<float>(std::bit_cast<uint32_t>(value) ^ sign);
}
// Legacy EfctAlphaFadeRandom::QuarterPower: r^(int(exp*4)/4), negative -> reciprocal.
inline float QuarterPower(float uniform, float power)
{
    if (!std::isfinite(power))
        return uniform;
    const int32_t signedQuarter = static_cast<int32_t>(std::clamp(power, -64.f, 64.f) * 4.f);
    const uint32_t magnitude = signedQuarter < 0 ? uint32_t(-signedQuarter) : uint32_t(signedQuarter);
    float result = 1, base = uniform;
    if (magnitude & 3u)
    {
        const float squareRoot = std::sqrt(uniform);
        if (magnitude & 1u)
            result = std::sqrt(squareRoot);
        if (magnitude & 2u)
            result *= squareRoot;
    }
    for (uint32_t whole = magnitude >> 2; whole; whole >>= 1)
    {
        if (whole & 1u)
            result *= base;
        base *= base;
    }
    if (signedQuarter < 0)
        result = Rcp(result == 0 ? std::bit_cast<float>(0x34000000u) : result);
    return result;
}
// Source MatrixBuildRotationAboutAxis (degrees), applied to a vector.
struct Mat3
{
    std::array<Vec3, 3> r{};
    Vec3 Apply(const Vec3 &v) const { return {Dot(r[0], v), Dot(r[1], v), Dot(r[2], v)}; }
};
inline Mat3 RotationAboutAxis(const Vec3 &a, float degrees)
{
    const float rad = degrees * DegToRad, s = std::sin(rad), c = std::cos(rad), t = 1.f - c;
    Mat3 m;
    m.r[0] = {a[0] * a[0] * t + c, a[0] * a[1] * t - a[2] * s, a[0] * a[2] * t + a[1] * s};
    m.r[1] = {a[1] * a[0] * t + a[2] * s, a[1] * a[1] * t + c, a[1] * a[2] * t - a[0] * s};
    m.r[2] = {a[2] * a[0] * t - a[1] * s, a[2] * a[1] * t + a[0] * s, a[2] * a[2] * t + c};
    return m;
}
// unverified: basis builder taken as Source VectorVectors.
inline void VectorVectors(const Vec3 &f, Vec3 &right, Vec3 &up)
{
    if (std::abs(f[0]) < 1e-6f && std::abs(f[1]) < 1e-6f)
    {
        right = {0, -1, 0};
        up = {-f[2], 0, 0};
        return;
    }
    right = Normalize(Cross(f, Vec3{0, 0, 1}), Vec3{0, -1, 0});
    up = Normalize(Cross(right, f));
}
// Normalize with an epsilon floor (native rsqrt(|v|^2 + eps)).
inline Vec3 NormalizeEps(const Vec3 &v)
{
    return Mul(v, 1.f / std::sqrt(Dot(v, v) + FltEps));
}
// preview world: ground plane only. Trace start->end against the environment ground height; returns hit fraction and normal.
struct Trace
{
    float fraction = 1;
    Vec3 end{}, normal{0, 0, 1};
};
inline Trace TraceWorld(const Vec3 &start, const Vec3 &end, float ground)
{
    Trace tr;
    tr.end = end;
    const bool a = start[2] >= ground, b = end[2] >= ground;
    if (a == b || start[2] == end[2])
        return tr;
    tr.fraction = std::clamp((start[2] - ground) / (start[2] - end[2]), 0.f, 1.f);
    tr.end = Add(start, Mul(Sub(end, start), tr.fraction));
    tr.end[2] = ground;
    tr.normal = {0, 0, a ? 1.f : -1.f};
    return tr;
}
inline void Note(DeclareContext &d, const std::string &s)
{
    d.notes.push_back(s);
}

// ------------------------------------------------------ Alpha Fade In Random ---
#pragma pack(push, 1)
struct AlphaFadeInRandomPayload
{
    float minimum = .25f, maximum = .25f, exponent = 1;
    uint8_t proportional = 1, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(AlphaFadeInRandomPayload) == 16);
class AlphaFadeInRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Alpha); }
    void Operate(SimContext &ctx, float) override
    { // strength unused (native)
        const auto p = ReadPayload<AlphaFadeInRandomPayload>(payload);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float age = ctx.now - s.F(CreationTime, i);
            if (p.proportional)
            {
                const float life = s.F(Lifetime, i);
                age = std::clamp(age * Rcp(life == 0 ? FltEps : life), 0.f, 1.f);
            }
            float fade = p.minimum;
            if (p.minimum != p.maximum)
                fade = p.minimum + (p.maximum - p.minimum) * QuarterPower(ParticleRandom(ctx, *this, i, 0), p.exponent);
            if (age < fade)
            {
                const float t = std::clamp(age / (fade == 0 ? FltEps : fade), 0.f, 1.f);
                s.F(Alpha, i) = s.InitF(Alpha, i) * t * t * (3.f - 2.f * t);
            }
        }
    }
};

// ------------------------------------------------------ Alpha Fade and Decay ---
struct AlphaFadeAndDecayPayload
{
    float startAlpha = 1, endAlpha = 0, inStart = 0, inEnd = .5f, outStart = .5f, outEnd = 1;
};
static_assert(sizeof(AlphaFadeAndDecayPayload) == 24);
class AlphaFadeAndDecay final : public Operator
{
    AlphaFadeAndDecayPayload p{};
    float invIn = 0, invOut = 0;
    bool loaded = false;
    void Load()
    { // native postload (same order as legacy EfctLifetimeAppearance::Normalize)
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<AlphaFadeAndDecayPayload>(payload);
        p.inEnd = std::max(p.inEnd, p.inStart);
        p.outEnd = std::max(p.outEnd, p.outStart);
        if (p.outStart < p.inStart)
            std::swap(p.outStart, p.inStart);
        if (p.outEnd < p.inEnd)
            std::swap(p.outEnd, p.inEnd);
        const float wi = p.inEnd - p.inStart, wo = p.outEnd - p.outStart;
        invIn = wi == 0 ? 8388608.f : 1.f / wi;
        invOut = wo == 0 ? 8388608.f : 1.f / wo;
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(Alpha); }
    void Operate(SimContext &ctx, float) override
    { // strength ignored (native)
        Load();
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i), age = ctx.now - s.F(CreationTime, i);
            if (life <= age)
            {
                s.Kill(i);
                continue;
            }
            const float t = age * Rcp(life == 0 ? FltEps : life), a = s.InitF(Alpha, i);
            if (p.inStart <= t && t < p.inEnd)
            {
                const float a0 = a * p.startAlpha;
                s.F(Alpha, i) = a0 + (a - a0) * SmoothStep01((t - p.inStart) * invIn);
            }
            if (p.outStart <= t && t < p.outEnd)
                s.F(Alpha, i) = a + (a * p.endAlpha - a) * SmoothStep01((t - p.outStart) * invOut);
        }
    }
};

// ------------------------------------------------------- Lerp EndCap Scalar ---
struct LerpEndCapScalarPayload
{
    float time = 1;
    int32_t field = 3;
    float value = 1;
};
static_assert(sizeof(LerpEndCapScalarPayload) == 12);
class LerpEndCapScalar final : public Operator
{
    float start = -FltMax;

  public:
    uint32_t ParticleContextBytes() const override { return 4; }
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<LerpEndCapScalarPayload>(payload);
        return ScalarField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Start(SimContext &) override { start = -FltMax; }
    void Operate(SimContext &ctx, float strength) override
    {
        if (!ctx.system.InEndCap())
            return;
        const auto p = ReadPayload<LerpEndCapScalarPayload>(payload);
        if (!ScalarField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        if (start < 0)
        {
            start = ctx.now;
            for (uint32_t i = 0; i < s.Count(); ++i)
                std::memcpy(s.Context(contextOffset, i), &s.F(f, i), 4);
        }
        // unverified: particles spawned during end cap keep a zero snapshot (context zero-filled on spawn).
        float t = (ctx.now - start) / (p.time + FltEps);
        if (t > 1.f)
            return;
        t = std::clamp(t, 0.f, 1.f);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float snap;
            std::memcpy(&snap, s.Context(contextOffset, i), 4);
            const float v = snap + (p.value - snap) * t;
            s.F(f, i) += (v - s.F(f, i)) * strength;
        }
    }
};

// ---------------------------------------------------- Movement Max Velocity ---
struct MovementMaxVelocityPayload
{
    float maxVelocity = 0;
    int32_t cp = -1, field = 0;
};
static_assert(sizeof(MovementMaxVelocityPayload) == 12);
class MovementMaxVelocity final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ); }
    void Operate(SimContext &ctx, float) override
    { // not strength scaled (native)
        const auto p = ReadPayload<MovementMaxVelocityPayload>(payload);
        const int32_t field = std::clamp(p.field, 0, 2);
        const float maxV = p.cp >= 0 ? ctx.cps[p.cp].position[size_t(field)] : p.maxVelocity;
        const float lim = maxV * ctx.prevDt;
        auto &s = ctx.particles; // particles+0x64 = previous dt
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 d = Sub(s.V(XYZ, i), s.V(PrevXYZ, i));
            const float len = std::min(Length(d), lim);
            s.V(XYZ, i) = Add(s.V(PrevXYZ, i), Mul(NormalizeEps(d), len));
        }
    }
};

// ------------------------------------------------ Ramp Scalar Linear Random ---
#pragma pack(push, 1)
struct RampScalarLinearRandomPayload
{
    int32_t field = 3;
    float rateMin = 0, rateMax = 0, startMin = 0, startMax = 0, endMin = 1, endMax = 1;
    uint8_t proportional = 1, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(RampScalarLinearRandomPayload) == 32);
class RampScalarLinearRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RampScalarLinearRandomPayload>(payload);
        return ScalarField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RampScalarLinearRandomPayload>(payload);
        if (!ScalarField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const auto b = FieldBounds(p.field);
        const bool windowed = !(p.startMin == 0 && p.startMax == 0 && p.endMin == 1 && p.endMax == 1 && p.proportional);
        const float k = strength * ctx.dt;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0))
                continue;
            if (windowed)
            {
                float age = ctx.now - s.F(CreationTime, i);
                if (p.proportional)
                    age *= Rcp(life);
                const float st = p.startMin + (p.startMax - p.startMin) * ParticleRandom(ctx, *this, i, 11),
                            en = p.endMin + (p.endMax - p.endMin) * ParticleRandom(ctx, *this, i, 12);
                if (!(st <= age && age < en))
                    continue;
            }
            const float rate = p.rateMin + (p.rateMax - p.rateMin) * ParticleRandom(ctx, *this, i, 0);
            s.F(f, i) = std::clamp(s.F(f, i) + rate * k, b.lo, b.hi);
        }
    }
};

// ---------------------------------------------------- Oscillate Scalar Simple ---
struct OscillateScalarSimplePayload
{
    int32_t field = 7;
    float rate = 0, frequency = 1, multiplier = 2, phase = .5f;
};
static_assert(sizeof(OscillateScalarSimplePayload) == 20);
class OscillateScalarSimple final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<OscillateScalarSimplePayload>(payload);
        return ScalarField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<OscillateScalarSimplePayload>(payload);
        if (!ScalarField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const auto b = FieldBounds(p.field);
        const float inc = Wave((p.multiplier * ctx.now + p.phase) * p.frequency) * ((strength * ctx.dt) * p.rate);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            s.F(f, i) = std::clamp(s.F(f, i) + inc, b.lo, b.hi);
    }
};

// ----------------------------------------------------------- Oscillate Scalar ---
#pragma pack(push, 1)
struct OscillateScalarPayload
{
    int32_t field = 7;
    float rateMin = 0, rateMax = 0, freqMin = 1, freqMax = 1;
    uint8_t proportional = 1, pad0[3]{};
    float startMin = 0, startMax = 0, endMin = 1, endMax = 1;
    uint8_t startEndProportional = 1, pad1[3]{};
    float multiplier = 2, phase = .5f;
};
#pragma pack(pop)
static_assert(sizeof(OscillateScalarPayload) == 52);
class OscillateScalar final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<OscillateScalarPayload>(payload);
        return ScalarField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<OscillateScalarPayload>(payload);
        if (!ScalarField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const bool alpha = p.field == 7 || p.field == 16;
        const float k = strength * ctx.dt;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0))
                continue;
            const float rawAge = ctx.now - s.F(CreationTime, i), norm = rawAge * Rcp(life);
            const float gate = p.startEndProportional ? norm : rawAge;
            const float st = p.startMin + ParticleRandom(ctx, *this, i, 11) * (p.startMax - p.startMin),
                        en = p.endMin + ParticleRandom(ctx, *this, i, 12) * (p.endMax - p.endMin);
            if (!(st <= gate && gate < en))
                continue;
            const float freq = p.freqMin + ParticleRandom(ctx, *this, i, 0) * (p.freqMax - p.freqMin),
                        rate = p.rateMin + ParticleRandom(ctx, *this, i, 1) * (p.rateMax - p.rateMin);
            const float arg =
                p.proportional ? (norm * freq) * p.multiplier + p.phase : freq * (p.multiplier * ctx.now + p.phase);
            float v = s.F(f, i) + Wave(arg) * rate * k;
            if (alpha)
                v = std::clamp(v, 0.f, 1.f);
            s.F(f, i) = v;
        }
    }
};

// --------------------------------------------------------- Rotation Spin Roll ---
#pragma pack(push, 1)
struct RotationSpinRollPayload
{
    int32_t rateDegrees = 0;
    float stopTime = 0;
    int32_t minDegrees = 0;
    uint8_t reverse = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(RotationSpinRollPayload) == 16);
class RotationSpinRoll final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        return ReadPayload<RotationSpinRollPayload>(payload).rateDegrees != 0 ? AttrBit(Roll) : 0u;
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RotationSpinRollPayload>(payload);
        const float rate = (float(p.rateDegrees) * DegToRad) * strength;
        if (rate == 0)
            return;
        const float dt = ctx.dt;
        float drot = std::abs((rate + rate) * Pi) * dt; // Source-inherited extra 2*pi factor (native)
        if (p.stopTime == 0)
            drot = std::fmod(drot, TwoPi);
        if (rate < 0)
            drot = -drot;
        const float minimum = float(p.minDegrees) * DegToRad;
        const float minStep = float(std::abs(double(float(minimum + minimum)) * 3.14159265358979323846) * double(dt));
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0))
                continue;
            // unverified: no-stop-time decay factor taken as 1 (as legacy/Source use).
            float k = 1;
            if (p.stopTime != 0)
                k = std::max(0.f, 1.f - (ctx.now - s.F(CreationTime, i)) / (life * p.stopTime));
            float d = std::max(drot * k, minStep);
            if (p.reverse)
                d = -d;
            float r = s.F(Roll, i) + d;
            if (r >= TwoPi)
                r -= TwoPi;
            else if (r <= -TwoPi)
                r += TwoPi; // preview never interpolates history
            s.F(Roll, i) = r;
        }
    }
};

// ------------------------------------------------------- Rotate Vector Random ---
#pragma pack(push, 1)
struct RotateVectorRandomPayload
{
    int32_t field = 21;
    Vec3 axisMin{0, 0, 1}, axisMax{0, 0, 1};
    float rateMin = 180, rateMax = 180;
    uint8_t normalize = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(RotateVectorRandomPayload) == 40);
class RotateVectorRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RotateVectorRandomPayload>(payload);
        return VectorField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Operate(SimContext &ctx, float strength) override
    {
        auto p = ReadPayload<RotateVectorRandomPayload>(payload);
        if (!VectorField(p.field))
            return;
        p.axisMin = NormalizeEps(p.axisMin);
        p.axisMax = NormalizeEps(p.axisMax); // postload; unverified: epsilon value (.bss)
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float r = RandomStream::At(s.U(ParticleID, i) + ctx.random.seed); // native: no operator offset
            const Vec3 axis = NormalizeEps(Add(p.axisMin, Mul(Sub(p.axisMax, p.axisMin), r)));
            const float deg = (p.rateMin + (p.rateMax - p.rateMin) * r) * ctx.dt;
            Vec3 v = RotationAboutAxis(axis, deg).Apply(s.V(f, i));
            if (p.normalize)
                v = NormalizeEps(v);
            s.V(f, i) = Add(s.V(f, i), Mul(Sub(v, s.V(f, i)), strength));
        }
    }
};

// -------------------------------------------------- Movement Lag Compensation ---
struct MovementLagCompensationPayload
{
    int32_t velocityCP = -1, velocityField = -1, latencyCP = -1, latencyField = 0;
};
static_assert(sizeof(MovementLagCompensationPayload) == 16);
class MovementLagCompensation final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ); }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<MovementLagCompensationPayload>(payload);
        if (p.velocityCP < 0 || p.latencyCP < 0)
            return;
        const int32_t vf = std::clamp(p.velocityField, -1, 2), lf = std::clamp(p.latencyField, 0, 2);
        const auto &cv = ctx.cps[p.velocityCP].position;
        const float speed = vf < 0 ? Length(cv) : cv[size_t(vf)];
        const float latency = (ctx.cps[p.latencyCP].position[size_t(lf)] + FltEps) / 1000.f, fast = 3.f * speed;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float age = ctx.now - s.F(CreationTime, i);
            float v =
                latency == 0 ? (age >= 0 ? speed : fast) : fast + (speed - fast) * std::clamp(age / latency, 0.f, 1.f);
            v *= ctx.prevDt; // sys+0x64
            s.V(XYZ, i) = Add(s.V(PrevXYZ, i), Mul(NormalizeEps(Sub(s.V(XYZ, i), s.V(PrevXYZ, i))), v));
        }
    }
};

// ------------------------------------------ Remap Direction to CP to Vector ---
#pragma pack(push, 1)
struct RemapDirectionToCPPayload
{
    int32_t cp = 0, field = 21;
    uint8_t normalize = 0, pad[3]{};
    Vec3 axis{};
    float rotation = 0, scale = 1;
};
#pragma pack(pop)
static_assert(sizeof(RemapDirectionToCPPayload) == 32);
class RemapDirectionToCPToVector final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RemapDirectionToCPPayload>(payload);
        return VectorField(p.field) ? AttrBit(uint32_t(p.field)) : 0u;
    }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapDirectionToCPPayload>(payload);
        if (!VectorField(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        const Mat3 m = RotationAboutAxis(p.axis, p.rotation);
        const Vec3 c = ctx.cps[p.cp].position;
        const float invDt = ctx.invPrevDt;
        auto &s = ctx.particles; // collection+0x68 (non-normalized multiplier)
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 r = m.Apply(Sub(s.V(XYZ, i), c));
            if (p.normalize)
            {
                float l2 = Dot(r, r);
                if (l2 == 0)
                    l2 = 1;
                s.V(f, i) = Mul(r, p.scale / std::sqrt(l2));
            }
            else
                s.V(f, i) = Mul(r, p.scale * invDt);
        }
    }
};

// ------------------ Remap Difference of Sequential Particle Vector to Scalar ---
#pragma pack(push, 1)
struct RemapSequentialDiffPayload
{
    float inMin = 0, inMax = 128;
    int32_t inField = 0, outField = 3;
    float outMin = 0, outMax = 1;
    uint8_t scaleCurrent = 0, activeRange = 0, setPrevious = 0, pad = 0;
};
#pragma pack(pop)
static_assert(sizeof(RemapSequentialDiffPayload) == 28);
class RemapSequentialDiff final : public Operator
{
  public:
    uint32_t WriteMask() const override
    {
        const auto p = ReadPayload<RemapSequentialDiffPayload>(payload);
        return ScalarField(p.outField) ? AttrBit(uint32_t(p.outField)) : 0u;
    }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapSequentialDiffPayload>(payload);
        if (!VectorField(p.inField) || !ScalarField(p.outField))
            return;
        const uint32_t in = uint32_t(p.inField), out = uint32_t(p.outField);
        float lo = p.outMin, hi = p.outMax;
        if (p.outField == 7 || p.outField == 16)
        {
            lo = std::clamp(lo, 0.f, 1.f);
            hi = std::clamp(hi, 0.f, 1.f);
        }
        auto &s = ctx.particles;
        Vec3 prev{FltMax, FltMax, FltMax};
        uint32_t prevIdx = 0;
        bool have = false;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 cur = s.V(in, i);
            if (!have)
            {
                prev = cur;
                prevIdx = i;
                have = true;
                continue;
            }
            const float d = Length(Sub(prev, cur));
            if (p.activeRange && !(p.inMin <= d && d <= p.inMax))
                continue;
            const float v = p.inMin == p.inMax
                                ? (d - p.inMax >= 0 ? hi : lo)
                                : lo + (hi - lo) * std::clamp((d - p.inMin) / (p.inMax - p.inMin), 0.f, 1.f);
            s.F(out, i) = p.scaleCurrent ? v * s.F(out, i) : v;
            if (p.setPrevious)
                s.F(out, prevIdx) *= v;
            prev = cur;
            prevIdx = i;
        }
    }
};

// ------------------------------------------------- Cull when crossing sphere ---
#pragma pack(push, 1)
struct CullSpherePayload
{
    int32_t cp = 0;
    float distance = 0;
    Vec3 offset{};
    uint8_t inside = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(CullSpherePayload) == 24);
class CullWhenCrossingSphere final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    { // hard cull, strength ignored
        const auto p = ReadPayload<CullSpherePayload>(payload);
        const Vec3 c = Add(ctx.cps[p.cp].position, p.offset);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float d = Length(Sub(s.V(XYZ, i), c));
            if (p.inside ? d < p.distance : d > p.distance)
                s.Kill(i);
        }
    }
};

// --------------------------------------------- Restart Effect after Duration ---
#pragma pack(push, 1)
struct RestartAfterDurationPayload
{
    float minimum = 0, maximum = 1;
    int32_t cp = -1, field = 0;
    uint8_t onlyChildren = 0, killParticles = 0, pad[2]{};
    int32_t childGroup = 0;
};
#pragma pack(pop)
static_assert(sizeof(RestartAfterDurationPayload) == 24);
class RestartEffectAfterDuration final : public Operator
{
    float last = 0, duration = 0;

  public:
    void Start(SimContext &ctx) override
    {
        const auto p = ReadPayload<RestartAfterDurationPayload>(payload);
        last = 0;
        duration = ctx.random.Range(p.minimum, p.maximum);
    }
    void Operate(SimContext &ctx, float) override
    {
        if (ctx.system.EmissionStopped())
            return;
        const auto p = ReadPayload<RestartAfterDurationPayload>(payload);
        float dur = duration;
        if (p.cp >= 0)
            dur *= ctx.cps[std::min(p.cp, int32_t(ControlPointCount) - 1)].position[size_t(std::clamp(p.field, 0, 2))];
        if (!(last + dur < ctx.now))
            return;
        // Restart(sys,0,kill); only children: Restart(child,0,kill) for children with def group id (childDef+0x178) ==
        // childGroup.
        if (!p.onlyChildren)
            ctx.system.Restart(p.killParticles != 0);
        else
            for (size_t c = 0; c < ctx.system.ChildCount(); ++c)
                if (ctx.system.ChildGroupId(c) == p.childGroup)
                    ctx.system.RestartChild(c, p.killParticles != 0);
        last = ctx.now;
        duration = ctx.random.Range(p.minimum, p.maximum);
    }
};

// ----------------------------------------------- Set Control Point To Player ---
#pragma pack(push, 1)
struct SetCPToPlayerPayload
{
    int32_t cp = 1;
    Vec3 offset{};
    uint8_t eyeOrientation = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(SetCPToPlayerPayload) == 20);
class SetControlPointToPlayer final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPToPlayerPayload>(payload);
        const int32_t cp = std::clamp(p.cp, 0, int32_t(ControlPointCount) - 1);
        ctx.cps.SetPosition(cp, Add(ctx.env.player, p.offset), ctx.dt);
        Vec3 fwd = Normalize(ctx.env.playerForward, Vec3{1, 0, 0}), right, up;
        if (!p.eyeOrientation && std::abs(fwd[2] - 1.f) > .001f)
        {
            fwd[2] = 0;
            fwd = Normalize(fwd, Vec3{1, 0, 0});
            up = {0, 0, 1};
            right = {fwd[1], -fwd[0], 0};
        }
        else
            VectorVectors(fwd, right, up); // unverified: preview player has no roll; eye basis derived from forward
        ctx.cps.SetOrientation(cp, fwd, right, up);
    }
};

// ------------------- Set per child control point from particle positions ---
#pragma pack(push, 1)
struct SetPerChildCPPayload
{
    int32_t group = 0, cp = 0, count = 1, first = 0;
    uint8_t setOrientation = 0, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(SetPerChildCPPayload) == 20);
class SetPerChildCPFromParticles final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetPerChildCPPayload>(payload);
        auto &s = ctx.particles;
        const int64_t avail = int64_t(s.Count()) - int64_t(p.first);
        int64_t n = std::min<int64_t>({int64_t(p.count), int64_t(ctx.system.ChildCount()), avail});
        if (n <= 0 || p.first < 0)
            return; // native negative-n edge case not reproduced
        uint32_t idx = uint32_t(p.first);
        for (size_t c = 0; c < ctx.system.ChildCount() && n > 0; ++c)
        {
            if (ctx.system.ChildGroupId(c) != p.group)
                continue; // child def group id (childDef+0x178); only matches consume n
            auto &cps = ctx.system.ChildControlPoints(c);
            cps.SetPosition(p.cp, s.V(XYZ, idx), ctx.dt);
            if (p.setOrientation)
            {
                const Vec3 f = NormalizeEps(Sub(s.V(XYZ, idx), s.V(PrevXYZ, idx)));
                Vec3 r, u;
                VectorVectors(f, r, u);
                cps.SetOrientation(p.cp, f, r, u);
            }
            --n;
            ++idx;
        }
    }
};

// ----------------------------------------- Set Control Point to Impact Point ---
#pragma pack(push, 1)
struct SetCPToImpactPayload
{
    int32_t cpOut = 1, cpIn = 1;
    Vec3 dir{};
    float rate = .5f, length = 1024, offset = 0;
    char group[128]{'N', 'O', 'N', 'E'};
};
#pragma pack(pop)
static_assert(sizeof(SetCPToImpactPayload) == 160);
class SetControlPointToImpactPoint final : public Operator
{
    float next = 0;

  public:
    void Declare(DeclareContext &d) override
    {
        Note(d, "Set Control Point to Impact Point: traces against the ground plane only");
    }
    void Start(SimContext &) override { next = 0.f - ReadPayload<SetCPToImpactPayload>(payload).rate; }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPToImpactPayload>(payload);
        if (!(next <= ctx.now))
            return;
        const int32_t in = std::clamp(p.cpIn, 0, 63), out = std::clamp(p.cpOut, 0, 63);
        const Vec3 dir = (p.dir[0] == 0 && p.dir[1] == 0 && p.dir[2] == 0) ? ctx.cps[in].forward : p.dir;
        const Vec3 start = ctx.cps[in].position, end = Add(start, Mul(dir, p.length));
        const Trace tr = TraceWorld(start, end, ctx.env.groundHeight); // collision group name ignored (preview world)
        if (tr.fraction == 1.f)
            ctx.cps.SetPosition(out, tr.end);
        else
        {
            Vec3 r, u;
            VectorVectors(tr.normal, r, u);
            ctx.cps.SetPosition(out, Sub(tr.end, Mul(dir, p.offset)));
            ctx.cps.SetOrientation(out, tr.normal, r, u);
        }
        next = p.rate + ctx.now;
    }
};

// ------------------------------------------------- Remap Model Volume to CP ---
struct RemapModelVolumePayload
{
    int32_t inCP = 0;
    float inMin = 0, inMax = 128;
    int32_t outCP = -1;
    float outMin = 0, outMax = 1;
};
static_assert(sizeof(RemapModelVolumePayload) == 24);
class RemapModelVolumeToCP final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        Note(d, "Remap Model Volume to CP: no model attached, bounds volume taken as 0");
    }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapModelVolumePayload>(payload);
        if (p.outCP < 0 || p.outCP == p.inCP)
            return;
        // Preview exposes no CP-attached model: bounds are empty, so cbrt(volume)=0.
        const float sz = 0.f;
        const float v = p.inMin == p.inMax ? (sz - p.inMax < 0 ? p.outMin : p.outMax)
                                           : p.outMin + std::clamp((sz - p.inMin) / (p.inMax - p.inMin), 0.f, 1.f) *
                                                            (p.outMax - p.outMin);
        ctx.cps.SetPosition(p.outCP, Vec3{v, 0, 0});
    }
};

// ----------------------------------------------------- Movement Lock to Bone ---
#pragma pack(push, 1)
struct MovementLockToBonePayload
{
    int32_t cp = 0;
    float fadeStart = 0, fadeEnd = 0;
    char hitboxSet[128]{'e', 'f', 'f', 'e', 'c', 't', 's'};
};
#pragma pack(pop)
static_assert(sizeof(MovementLockToBonePayload) == 140);
class MovementLockToBone final : public Operator
{
    ControlPoint prev{};
    bool havePrev = false;
    static Vec3 ToLocal(const ControlPoint &c, const Vec3 &w)
    {
        const Vec3 d = Sub(w, c.position);
        return {Dot(d, c.forward), -Dot(d, c.right), Dot(d, c.up)};
    }

  public:
    void Declare(DeclareContext &d) override
    {
        Note(d, "Movement Lock to Bone: no model hitboxes, particles follow the control point frame");
    }
    void Start(SimContext &) override { havePrev = false; }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<MovementLockToBonePayload>(payload);
        const ControlPoint cur = ctx.cps[p.cp];
        if (!havePrev)
        {
            prev = cur;
            havePrev = true;
            return;
        }
        // Approximation: hitbox frames replaced by the CP frame (prev tick -> this tick); hitbox index/offset ignored.
        const float end = p.fadeEnd > 0 ? p.fadeEnd : 1e20f,
                    inv = p.fadeStart < p.fadeEnd ? 1.f / (p.fadeEnd - p.fadeStart) : 0.f;
        const float dt = ctx.dt > 0 ? ctx.dt : float(Step);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float age = ctx.now - s.F(CreationTime, i);
            if (!(age < end))
                continue;
            const float frac = std::min(age, dt) / dt;
            Vec3 d = Mul(Sub(cur.Local(ToLocal(prev, s.V(XYZ, i))), s.V(XYZ, i)), frac);
            if (age > p.fadeStart)
                d = Mul(d,
                        (1.f - (age - p.fadeStart) * inv) * strength); // native: strength only inside the fade window
            s.V(XYZ, i) = Add(s.V(XYZ, i), d);
            s.V(PrevXYZ, i) = Add(s.V(PrevXYZ, i), d);
        }
        prev = cur;
    }
};

// ------------------------------- Follow Projectile Arc (for use with weapons) ---
#pragma pack(push, 1)
struct ProjectileArcPayload
{
    float maxDuration = 2, scrollSpeed = 0, fadeInDist = 0, fadeOutDist = 0;
    uint8_t matchEndpoints = 1, pad[3]{};
};
#pragma pack(pop)
static_assert(sizeof(ProjectileArcPayload) == 20);
class FollowProjectileArc final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(Alpha); }
    void Operate(SimContext &ctx, float) override
    { // ignores age/lifetime
        const auto p = ReadPayload<ProjectileArcPayload>(payload);
        auto &s = ctx.particles;
        const uint32_t count = s.Count();
        if (count == 0)
            return;
        const int32_t N = int32_t((count + 3) / 4 * 4); // padded particle count (blocks*4)
        if (N <= 2)
            return; // unverified: native divides by N-2 unguarded
        const Vec3 P0 = ctx.cps[0].position, V = ctx.cps[1].position, O = ctx.cps[2].position, C3 = ctx.cps[3].position;
        constexpr float kFloor = 1e-4f,
                        kMin = 1e-4f; // unverified: kMin value; the time-scale floor is taken as 1e-4
        const float g = C3[1] * .5f;  // unverified: factor taken as 0.5
        const float T = std::min(p.maxDuration, C3[0] <= 0 ? 0.f : C3[0]);
        const float step = p.maxDuration / float(N - 2);
        float off = 0;
        if (p.scrollSpeed != 0)
        {
            off = std::fmod(p.scrollSpeed * ctx.now, step); // unverified: wrap helper second argument
            if (!p.matchEndpoints)
            {
                if (T <= off)
                    off = T;
            }
            else
                off -= step;
        }
        const int32_t arcCount = int32_t(std::ceil((T - off) / step));
        const float vxy2 = V[0] * V[0] + V[1] * V[1];
        float fadeInT = p.fadeInDist / std::max(std::sqrt(V[2] * V[2] + vxy2), kFloor);
        fadeInT = std::max(fadeInT, kMin);
        const float vzT = C3[1] * T + V[2];
        float fadeOutT = p.fadeOutDist / std::max(std::sqrt(vzT * vzT + vxy2), kFloor);
        fadeOutT = std::max(fadeOutT, kMin);
        const float a = std::min(0.f, fadeInT - kMin), b = std::max(0.f, kMin - fadeInT) + T,
                    Tdiv = std::max(T, kFloor);
        auto alphaAt = [&](float t) {
            return std::clamp(std::min((t - a) / fadeInT, (b - t) / fadeOutT), 0.f, 1.f);
        };
        auto posAt = [&](float t, bool withOffset) {
            const float w = withOffset ? 1.f - std::max(0.f, t / Tdiv) : 0.f;
            return Vec3{V[0] * t + P0[0] + O[0] * w, V[1] * t + P0[1] + O[1] * w,
                        t * g * t + V[2] * t + P0[2] + O[2] * w};
        };
        const int32_t laid = std::min(arcCount + 5, N), laidEnd = (laid + 3) / 4 * 4;
        for (int32_t i = 0; i < laidEnd && uint32_t(i) < count; ++i)
        {
            const float t = off + float(i) * step;
            s.V(XYZ, uint32_t(i)) = posAt(t, true);
            s.F(Alpha, uint32_t(i)) = alphaAt(t);
        }
        if (p.matchEndpoints)
        {
            s.V(XYZ, 0)[0] = O[0] + P0[0]; // native pins only component x of particle 0 here (others already laid)
            s.F(Alpha, 0) = std::clamp(std::min(-a / fadeInT, b / fadeOutT), 0.f, 1.f);
            if (arcCount >= 0 && uint32_t(arcCount) < count)
            {
                s.V(XYZ, uint32_t(arcCount)) = posAt(T, false);
                s.F(Alpha, uint32_t(arcCount)) = std::clamp(std::min((T - a) / fadeInT, (b - T) / fadeOutT), 0.f, 1.f);
            }
        }
        // Hide the tail: alpha 0 after the arc end, unlaid slots parked at P0.
        for (int32_t i = std::max(arcCount + 1, 0); i < N && uint32_t(i) < count; ++i)
        {
            s.F(Alpha, uint32_t(i)) = 0.f;
            if (i >= laidEnd)
                s.V(XYZ, uint32_t(i)) = P0;
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<AlphaFadeInRandom>(Group::Operator, "Alpha Fade In Random");
    r.Add<FollowProjectileArc>(Group::Operator, "Follow Projectile Arc (for use with weapons)");
    r.Add<MovementLockToBone>(Group::Operator, "Movement Lock to Bone");
    r.Add<OscillateScalarSimple>(Group::Operator, "Oscillate Scalar Simple");
    r.Add<RemapDirectionToCPToVector>(Group::Operator, "Remap Direction to CP to Vector");
    r.Add<RotateVectorRandom>(Group::Operator, "Rotate Vector Random");
    r.Add<SetControlPointToImpactPoint>(Group::Operator, "Set Control Point to Impact Point");
    r.Add<AlphaFadeAndDecay>(Group::Operator, "Alpha Fade and Decay");
    r.Add<LerpEndCapScalar>(Group::Operator, "Lerp EndCap Scalar");
    r.Add<MovementMaxVelocity>(Group::Operator, "Movement Max Velocity");
    r.Add<RampScalarLinearRandom>(Group::Operator, "Ramp Scalar Linear Random");
    r.Add<RemapModelVolumeToCP>(Group::Operator, "Remap Model Volume to CP");
    r.Add<RotationSpinRoll>(Group::Operator, "Rotation Spin Roll");
    r.Add<SetPerChildCPFromParticles>(Group::Operator, "Set per child control point from particle positions");
    r.Add<CullWhenCrossingSphere>(Group::Operator, "Cull when crossing sphere");
    r.Add<MovementLagCompensation>(Group::Operator, "Movement Lag Compensation");
    r.Add<OscillateScalar>(Group::Operator, "Oscillate Scalar");
    r.Add<RemapSequentialDiff>(Group::Operator, "Remap Difference of Sequential Particle Vector to Scalar");
    r.Add<RestartEffectAfterDuration>(Group::Operator, "Restart Effect after Duration");
    r.Add<SetControlPointToPlayer>(Group::Operator, "Set Control Point To Player");
}
}
