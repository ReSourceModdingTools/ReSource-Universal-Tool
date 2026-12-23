// Native EFCT operators: family Update2. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_native_noise.h>
#include <initializer_list>
#include <xmmintrin.h>
namespace EfctNative::OpsUpdate2
{
namespace detail
{
inline constexpr float kFltEpsilon = 1.1920929e-7f;
inline constexpr float kDeg2Rad = 0.0174533f;
inline constexpr float kPi = 3.14159265358979f;
inline bool ScalarAttr(int32_t a)
{
    return a >= 0 && uint32_t(a) < AttrCount && !IsVector(uint32_t(a));
}
inline bool VectorAttr(int32_t a)
{
    return a >= 0 && uint32_t(a) < AttrCount && IsVector(uint32_t(a));
}
inline bool AlphaAttr(int32_t a)
{
    return a == int32_t(Alpha) || a == int32_t(Alpha2);
} // mask 0x10080
inline float Smooth(float t)
{
    return (3.f - 2.f * t) * t * t;
}
inline float Reciprocal(float x)
{
    return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(x)));
}
inline float Nonzero(float x)
{
    return x == 0 ? std::bit_cast<float>(std::bit_cast<uint32_t>(x) | 0x34000000u) : x;
}
inline float Clamp25(float v)
{
    return std::clamp(v, -33554432.f, 33554432.f);
}
// VectorVectors. The thresholds are
// unverified: taken as 1e-6 and FLT_EPSILON.
inline void VectorVectors(const Vec3 &f, Vec3 &right, Vec3 &up)
{
    constexpr float thr = 1e-6f, eps = kFltEpsilon;
    if (std::abs(f[0]) >= thr || std::abs(f[1]) >= thr)
    {
        Vec3 r{f[1], -f[0], 0.f};
        float l = std::max(Length(r), eps);
        r = Mul(r, 1.f / l);
        right = r;
        Vec3 u{r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
        l = std::max(Length(u), eps);
        up = Mul(u, 1.f / l);
    }
    else
    {
        right = {0.f, -1.f, 0.f};
        up = {-f[2], 0.f, 0.f};
    }
}
inline Vec3 FlooredNormalize(const Vec3 &v)
{
    const float l = std::max(Length(v), kFltEpsilon);
    return Mul(v, 1.f / l);
} // unverified: epsilon value
// preview world: ground plane only. Returns the trace fraction of a->b against solid below the environment ground height.
inline float TraceFraction(const Vec3 &a, const Vec3 &b, float ground)
{
    const float za = a[2] - ground, zb = b[2] - ground;
    if (za < 0.f)
        return 0.f;
    if (zb < 0.f)
    {
        const float d = za - zb;
        return d > 0.f ? std::clamp(za / d, 0.f, 1.f) : 0.f;
    }
    return 1.f;
}
inline float RemapRange(float x, float inMin, float inMax, float outMin, float outMax)
{
    if (inMin == inMax)
        return (x - inMax >= 0.f) ? outMax : outMin;
    const float f = std::clamp((x - inMin) / (inMax - inMin), 0.f, 1.f);
    return outMin + (outMax - outMin) * f;
}
// Parabolic sin(pi*x) waveform (ported from legacy EfctOscillateSimple::Wave, native SSE order).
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
    const uint32_t sign = (std::bit_cast<uint32_t>(phase) ^ (second ? 0x80000000u : 0)) & 0x80000000u;
    return std::bit_cast<float>(std::bit_cast<uint32_t>(value) ^ sign);
}
// Quarter-step power (ported from legacy EfctAlphaFadeRandom::QuarterPower).
inline float QuarterPower(float uniform, float power)
{
    const int32_t q = std::isfinite(power) ? int32_t(std::clamp(power, -64.f, 64.f) * 4.f) : 4;
    const uint32_t magnitude = q < 0 ? uint32_t(-q) : uint32_t(q);
    float result = 1, base = uniform;
    if (magnitude & 3u)
    {
        const float sq = std::sqrt(uniform);
        if (magnitude & 1u)
            result = std::sqrt(sq);
        if (magnitude & 2u)
            result *= sq;
    }
    for (uint32_t whole = magnitude >> 2;;)
    {
        if (whole & 1u)
            result *= base;
        whole >>= 1;
        if (!whole)
            break;
        base *= base;
    }
    if (q < 0)
        result = Reciprocal(Nonzero(result));
    return result;
}
}
using namespace detail;

// ---- Alpha_Fade_Out_Simple (4 bytes) ----
struct AlphaFadeOutSimplePayload
{
    float fadeOutTime = .25f;
};
static_assert(sizeof(AlphaFadeOutSimplePayload) == 4);
class AlphaFadeOutSimple final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<AlphaFadeOutSimplePayload>(payload);
        const float inv = p.fadeOutTime != 0 ? 1.f / p.fadeOutTime : 8388608.f, start = 1.f - p.fadeOutTime;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float lt = s.F(Lifetime, i), life = lt == 0 ? kFltEpsilon : lt;
            const float t = (ctx.now - s.F(CreationTime, i)) / life;
            if (t > start)
            {
                const float f = std::clamp((t - start) * inv, 0.f, 1.f);
                s.F(Alpha, i) = std::min(s.F(Alpha, i), s.InitF(Alpha, i) * (1.f - Smooth(f)));
            }
        }
    }
};

// ---- Alpha_Fade_Out_Random (20 bytes) ----
struct AlphaFadeOutRandomPayload
{
    float minimum = .25f, maximum = .25f, exponent = 1;
    uint8_t proportional = 1, ease = 1, pad[2]{};
    float bias = .5f;
};
static_assert(sizeof(AlphaFadeOutRandomPayload) == 20);
class AlphaFadeOutRandom final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto c = ReadPayload<AlphaFadeOutRandomPayload>(payload);
        const bool varying = c.minimum != c.maximum;
        float minimum = c.minimum, maximum = c.maximum;
        if (varying && minimum == 0)
            minimum = maximum = kFltEpsilon; // native postload quirk
        // Random index (pid + seed(+0x704) + opOffset(+0x708 = randomOffset)).
        const uint32_t base = ctx.random.seed + randomOffset;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float duration = minimum;
            if (varying)
                duration = QuarterPower(RandomStream::At(s.U(ParticleID, i) + base), c.exponent) * (maximum - minimum) +
                           minimum;
            const float age = ctx.now - s.F(CreationTime, i), lifetime = s.F(Lifetime, i);
            const float time = c.proportional ? Reciprocal(Nonzero(lifetime)) * age : age;
            const float endpoint = c.proportional ? 1.f : lifetime, start = endpoint - duration;
            if (!(start < time))
                continue;
            const float progress = std::clamp(Reciprocal(Nonzero(endpoint - start)) * (time - start), 0.f, 1.f);
            const float a0 = s.InitF(Alpha, i);
            float alpha;
            if (c.ease)
                alpha = std::max(0.f, (3.f - progress * 2.f) * progress * progress * (0.f - a0) + a0);
            else
            {
                float w = progress;
                // Shipped dispatch: raw bias==.5 picks the rational (Bias) branch, any other value linear.
                if (c.bias == .5f)
                {
                    const float b = std::clamp(c.bias, .01f, .99f);
                    const float inv = Reciprocal(b);
                    const float k = ((inv + inv) - inv * inv * b) - 2.f;
                    w = progress / ((1.f - progress) * k + 1.f);
                }
                alpha = (1.f - w) * a0;
            }
            s.F(Alpha, i) = alpha;
        }
    }
};

// ---- Lifespan_Minimum_Alpha_Decay (4 bytes) ----
struct AlphaDecayPayload
{
    float minimumAlpha = 0;
};
static_assert(sizeof(AlphaDecayPayload) == 4);
class LifespanMinimumAlphaDecay final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<AlphaDecayPayload>(payload);
        const float thr = std::max(0.f, p.minimumAlpha) + kFltEpsilon;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            if (s.F(Alpha, i) * s.F(Alpha2, i) <= thr)
                s.Kill(i);
    }
};

// ---- Color_Fade (20 bytes) ----
struct ColorFadePayload
{
    uint8_t rgba[4]{255, 255, 255, 255};
    float start = 0, end = 1;
    uint8_t ease = 1, pad[3]{};
    int32_t field = 6;
};
static_assert(sizeof(ColorFadePayload) == 20);
class ColorFade final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<ColorFadePayload>(payload);
        if (p.end == p.start || !VectorAttr(p.field))
            return;
        const float inv = 1.f / (p.end - p.start);
        const Vec3 target{p.rgba[0] / 255.f, p.rgba[1] / 255.f, p.rgba[2] / 255.f};
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0))
                continue;
            float t = std::clamp(((ctx.now - s.F(CreationTime, i)) / life - p.start) * inv, 0.f, 1.f);
            if (p.ease)
                t = Smooth(t);
            const Vec3 &a = s.InitV(uint32_t(p.field), i);
            Vec3 &o = s.V(uint32_t(p.field), i);
            for (size_t k = 0; k < 3; ++k)
                o[k] = a[k] + (target[k] - a[k]) * t;
        }
    }
};

// ---- Radius_Scale (24 bytes) ----
struct RadiusScalePayload
{
    float start = 0, end = 1, startScale = 1, endScale = 1;
    uint8_t ease = 0, pad[3]{};
    float bias = .5f;
};
static_assert(sizeof(RadiusScalePayload) == 24);
class RadiusScale final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RadiusScalePayload>(payload);
        if (!(p.start < p.end))
            return;
        const float bias = p.bias == 0 ? .5f : p.bias, invRange = 1.f / (p.end - p.start);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float life = s.F(Lifetime, i);
            if (!(life > 0))
                continue;
            const float f = (ctx.now - s.F(CreationTime, i)) / life;
            if (!(f >= p.start && f < p.end))
                continue;
            float t = (f - p.start) * invRange;
            if (p.ease)
                t = t * t * (3.f - 2.f * t);
            else if (bias != .5f)
            {
                t = std::clamp(t, 0.f, 1.f);
                const float k = 1.f / std::clamp(bias, .01f, .99f) - 2.f;
                t = t / (k * (1.f - t) + 1.f);
            }
            s.F(Radius, i) = s.InitF(Radius, i) * (p.startScale + (p.endScale - p.startScale) * t);
        }
    }
};

// ---- Noise_Scalar (32 bytes) ----
struct NoiseScalarPayload
{
    float scale[4]{.1f, .1f, .1f, .1f};
    int32_t field = 3;
    float outMin = 0, outMax = 1;
    uint8_t additive = 0, pad[3]{};
};
static_assert(sizeof(NoiseScalarPayload) == 32);
class NoiseScalar final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<NoiseScalarPayload>(payload);
        if (!ScalarAttr(p.field))
            return;
        float lo = p.outMin, hi = p.outMax;
        if (p.field == 4 || p.field == 12 || p.field == 20)
        {
            lo *= kDeg2Rad;
            hi *= kDeg2Rad;
        }
        const float half = (hi - lo) * .5f, mid = lo + half;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float k = p.scale[i & 3u];
            const Vec3 &x = s.V(XYZ, i); // lane-wise scale of the 4-particle SIMD block
            const float v = EfctNative::Noise::ScalarNoiseOrZero({x[0] * k, x[1] * k, x[2] * k}) * half + mid;
            float &o = s.F(uint32_t(p.field), i);
            o = p.additive ? o + v * ctx.dt : v;
        }
    }
};

// ---- Remap_Scalar (28 bytes) ----
struct RemapScalarPayload
{
    int32_t inField = 7;
    float inMin = 0, inMax = 1;
    int32_t outField = 3;
    float outMin = 0, outMax = 1;
    uint8_t absolute = 0, scaleInitial = 0, pad[2]{};
};
static_assert(sizeof(RemapScalarPayload) == 28);
class RemapScalar final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RemapScalarPayload>(payload);
        if (!ScalarAttr(p.inField) || !ScalarAttr(p.outField))
            return;
        float lo = p.outMin, hi = p.outMax;
        if (AlphaAttr(p.outField))
        {
            lo = std::clamp(lo, 0.f, 1.f);
            hi = std::clamp(hi, 0.f, 1.f);
        }
        const uint32_t in = uint32_t(p.inField), out = uint32_t(p.outField);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float x = s.F(in, i);
            if (p.absolute)
                x = std::abs(x);
            float v = RemapRange(x, p.inMin, p.inMax, lo, hi);
            if (p.scaleInitial)
                v *= s.InitF(out, i);
            float &o = s.F(out, i);
            o += (v - o) * strength;
        }
    }
};

// ---- Oscillate_Vector_Simple (36 bytes) ----
struct OscillateVectorSimplePayload
{
    int32_t field = 0;
    Vec3 rate{0, 0, 0}, frequency{1, 1, 1};
    float multiplier = 2, startPhase = .5f;
};
static_assert(sizeof(OscillateVectorSimplePayload) == 36);
class OscillateVectorSimple final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<OscillateVectorSimplePayload>(payload);
        if (!VectorAttr(p.field))
            return;
        const float k = strength * ctx.dt, ph = ctx.now * p.multiplier + p.startPhase;
        Vec3 delta;
        for (size_t a = 0; a < 3; ++a)
            delta[a] = Wave(p.frequency[a] * ph) * p.rate[a] * k;
        const bool clamp01 = p.field == int32_t(Tint); // mask 0x100c0: of those only tint (6) is a vector field
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            Vec3 &v = s.V(uint32_t(p.field), i);
            for (size_t a = 0; a < 3; ++a)
            {
                v[a] += delta[a];
                if (clamp01)
                    v[a] = std::clamp(v[a], 0.f, 1.f);
            }
        }
    }
};

// ---- Graph_Vector (308 bytes) ----
struct GraphVectorPayload
{
    struct Node
    {
        float x = 0;
        Vec3 v{};
    } nodes[16]{};
    uint8_t loop = 0, pad0[3]{};
    float time = 1;
    uint8_t inLifespans = 1, transform = 0, pad1[2]{};
    int32_t field = 6, op = 0, transformCP = 0, inputCP = -1;
    Vec3 outMin{0, 0, 0}, outMax{1, 1, 1};
};
static_assert(sizeof(GraphVectorPayload) == 308);
class GraphVector final : public Operator
{
    struct Segment
    {
        float start = 0;
        Vec3 initial{}, slope{};
    };
    GraphVectorPayload p{};
    std::array<Segment, 18> seg{};
    size_t count = 0;
    std::array<uint8_t, 32> bins{};
    float invScale = 1;
    bool loaded = false;
    // Native generic curve precompute (ported from legacy EfctScalarGraph extended family, per component):
    // positive-width intervals only, constant tails or a loop bridge, 32-bucket accelerator.
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<GraphVectorPayload>(payload);
        size_t n = 16;
        while (n > 1 && p.nodes[n - 1].x == 0)
            --n;
        invScale = 1.f / (p.time > 0 ? p.time : 1.f);
        auto remap = [&](const Vec3 &y) {
            Vec3 r;
            for (size_t a = 0; a < 3; ++a)
                r[a] = y[a] * (p.outMax[a] - p.outMin[a]) + p.outMin[a];
            return r;
        };
        auto emit = [&](float s0, float s1, const Vec3 &y0, const Vec3 &y1) {
            if (s0 < s1 && count < seg.size())
            {
                Segment g;
                g.start = s0;
                g.initial = remap(y0);
                const Vec3 last = remap(y1);
                for (size_t a = 0; a < 3; ++a)
                    g.slope[a] = (last[a] - g.initial[a]) / (s1 - s0);
                seg[count++] = g;
            }
        };
        const auto &first = p.nodes[0];
        const auto &last = p.nodes[n - 1];
        Vec3 bridge = first.v;
        if (p.loop)
        {
            const float prevX = last.x - 1.f;
            float mix;
            if (prevX == first.x)
                mix = (0.f - first.x < 0.f) ? 0.f : 1.f;
            else
                mix = (0.f - prevX) / (first.x - prevX) + 0.f;
            for (size_t a = 0; a < 3; ++a)
                bridge[a] = (1.f - mix) * last.v[a] + first.v[a] * mix;
        }
        emit(0, first.x, p.loop ? bridge : first.v, first.v);
        for (size_t i = 0; i + 1 < n; ++i)
            emit(p.nodes[i].x, p.nodes[i + 1].x, p.nodes[i].v, p.nodes[i + 1].v);
        emit(last.x, 1, last.v, p.loop ? bridge : last.v);
        if (count == 0)
        {
            Segment g;
            g.initial = remap(first.v);
            seg[0] = g;
            count = 1;
        } // degenerate graph: constant
        for (uint32_t b = 0; b < 32; ++b)
        {
            const float begin = float(b) * std::bit_cast<float>(uint32_t{0x3d0020c5});
            size_t sel = 0;
            while (sel + 1 < count && begin >= seg[sel + 1].start)
                ++sel;
            bins[b] = uint8_t(sel);
        }
    }
    Vec3 Sample(float x) const
    {
        const uint32_t b = uint32_t(x * std::bit_cast<float>(uint32_t{0x41ffbe87})) & 31u;
        size_t sel = bins[b];
        while (sel + 1 < count && x - seg[sel + 1].start >= 0)
            ++sel;
        const auto &g = seg[sel];
        Vec3 r;
        for (size_t a = 0; a < 3; ++a)
            r[a] = (x - g.start) * g.slope[a] + g.initial[a];
        return r;
    }

  public:
    void Operate(SimContext &ctx, float) override
    {
        Load();
        if (!VectorAttr(p.field))
            return;
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float in = p.inputCP >= 0 ? ctx.cps[p.inputCP].position[0] : ctx.now - s.F(CreationTime, i);
            if (p.inLifespans)
                in = in / (s.F(Lifetime, i) + kFltEpsilon); // legacy-verified normalized-time denominator
            float t = std::max(in * invScale, 0.f);
            if (!std::isfinite(t))
                t = 0.f;
            if (p.loop)
            {
                t = std::min(t, 16777216.f);
                t = t - float(int32_t(t));
            }
            else
                t = std::min(t, 1.f);
            Vec3 v = Sample(t);
            const Vec3 &init = s.InitV(f, i);
            Vec3 &cur = s.V(f, i);
            for (size_t a = 0; a < 3; ++a)
            {
                switch (p.op)
                {
                case 1:
                    v[a] *= init[a];
                    break;
                case 2:
                    v[a] += init[a];
                    break;
                case 3:
                    v[a] *= cur[a];
                    break;
                case 4:
                    v[a] += cur[a];
                    break;
                default:
                    break;
                }
                v[a] = Clamp25(v[a]);
            }
            if (p.transform)
                v = ctx.cps[p.transformCP].Local(v); // unverified: transform applied after combine for ops 1-4
            cur = v;
        }
    }
};

// ---- Remap_Distance_to_Control_Point_to_Scalar (168 bytes) ----
struct RemapDistanceToCPPayload
{
    float distMin = 0, distMax = 128;
    int32_t field = 3;
    float outMin = 0, outMax = 1;
    int32_t cp = 0;
    uint8_t los = 0;
    char group[128]{'N', 'O', 'N', 'E'};
    uint8_t pad0[3]{};
    float maxTrace = -1, losFailure = 0;
    uint8_t scaleInitial = 0, scaleCurrent = 0, onlyActiveWithin = 0, pad1 = 0;
};
static_assert(sizeof(RemapDistanceToCPPayload) == 168);
class RemapDistanceToCP final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        if (Read<uint8_t>(payload, 0x18))
            d.notes.push_back(
                "Remap Distance to Control Point to Scalar: line of sight traced against ground plane z=0 only");
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RemapDistanceToCPPayload>(payload);
        if (!ScalarAttr(p.field))
            return;
        float lo = p.outMin, hi = p.outMax;
        if (AlphaAttr(p.field))
        {
            lo = std::clamp(lo, 0.f, 1.f);
            hi = std::clamp(hi, 0.f, 1.f);
        }
        const uint32_t f = uint32_t(p.field);
        const Vec3 c = ctx.cps[std::clamp(p.cp, 0, 63)].position;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 &x = s.V(XYZ, i);
            float d = Length(Sub(x, c));
            if (p.onlyActiveWithin && !(p.distMin <= d && d <= p.distMax))
                continue;
            if (p.los)
            {
                Vec3 end = x;
                if (p.maxTrace != -1.f && d > p.maxTrace)
                    end = Add(Mul(Normalize(x, {0, 0, 0}), p.maxTrace), c); // native normalizes the absolute position
                const float fr = TraceFraction(c, end, ctx.env.groundHeight);
                if (fr != 1.f)
                    d *= fr * p.losFailure;
            }
            float v = RemapRange(d, p.distMin, p.distMax, lo, hi);
            float &o = s.F(f, i);
            if (p.scaleInitial)
                v *= s.InitF(f, i);
            if (p.scaleCurrent)
                v = Clamp25(v * o);
            o += (v - o) * strength;
        }
    }
};

// ---- Remap_Distance_Between_Two_Control_Points_to_Scalar (172 bytes) ----
struct RemapDistanceBetweenCPsPayload
{
    float distMin = 0, distMax = 128;
    int32_t field = 3;
    float outMin = 0, outMax = 1;
    int32_t startCP = 0, endCP = 1;
    uint8_t los = 0;
    char group[128]{'N', 'O', 'N', 'E'};
    uint8_t pad0[3]{};
    float maxTrace = -1, losFailure = 0;
    uint8_t scaleInitial = 0, scaleCurrent = 0, pad1[2]{};
};
static_assert(sizeof(RemapDistanceBetweenCPsPayload) == 172);
class RemapDistanceBetweenCPs final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        if (Read<uint8_t>(payload, 0x1c))
            d.notes.push_back(
                "Remap Distance Between Two Control Points to Scalar: line of sight traced against ground plane z=0 "
                "only");
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<RemapDistanceBetweenCPsPayload>(payload);
        if (!ScalarAttr(p.field))
            return;
        float lo = p.outMin, hi = p.outMax;
        if (AlphaAttr(p.field))
        {
            lo = std::clamp(lo, 0.f, 1.f);
            hi = std::clamp(hi, 0.f, 1.f);
        }
        const Vec3 a = ctx.cps[std::clamp(p.startCP, 0, 63)].position, b = ctx.cps[std::clamp(p.endCP, 0, 63)].position;
        float d = Length(Sub(a, b));
        if (p.los)
        {
            Vec3 end = b;
            if (p.maxTrace != -1.f && p.maxTrace < d)
                end = Add(a, Mul(Normalize(b, {0, 0, 0}), p.maxTrace)); // native quirk: normalizes P(end) as a position
            const float fr = TraceFraction(a, end, ctx.env.groundHeight);
            if (fr != 1.f)
                d *= fr * p.losFailure;
        }
        const float v0 = RemapRange(d, p.distMin, p.distMax, lo, hi);
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float v = v0;
            float &o = s.F(f, i);
            if (p.scaleInitial)
                v *= s.InitF(f, i);
            if (p.scaleCurrent)
                v = Clamp25(v * o);
            o += (v - o) * strength;
        }
    }
};

// ---- Remap_CP_Speed_to_CP (28 bytes) ----
struct RemapCPSpeedToCPPayload
{
    int32_t inCP = 0;
    float inMin = 0, inMax = 1;
    int32_t outCP = 1, component = 0;
    float outMin = 0, outMax = 1;
};
static_assert(sizeof(RemapCPSpeedToCPPayload) == 28);
class RemapCPSpeedToCP final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapCPSpeedToCPPayload>(payload);
        const int32_t out = p.outCP == p.inCP ? -1 : p.outCP;
        if (out < 0 || p.component < 0 || p.component > 2)
            return;                           // component unclamped natively; out-of-range ignored here
        const float dtHist = ctx.cps.frameDt; // coll+0x6c
        const float speed = dtHist == 0 ? 0.f : Length(ctx.cps.FrameDelta(std::clamp(p.inCP, 0, 63))) / dtHist;
        const float v = RemapRange(speed, p.inMin, p.inMax, p.outMin, p.outMax);
        Vec3 pos = ctx.cps[out].position;
        pos[size_t(p.component)] = v;
        ctx.cps.SetPosition(out, pos, ctx.dt);
    }
};

// ---- Set_CP_Orientation_to_CP_Direction (8 bytes) ----
struct SetCPOrientationToCPDirectionPayload
{
    int32_t inCP = 0, outCP = 0;
};
static_assert(sizeof(SetCPOrientationToCPDirectionPayload) == 8);
class SetCPOrientationToCPDirection final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPOrientationToCPDirectionPayload>(payload);
        if (p.outCP < 0 || p.outCP >= int32_t(ControlPointCount))
            return;
        // Direction = normalize(pos - prevPos); zero when the history dt (+0x6c) is 0.
        const Vec3 d = ctx.cps.frameDt == 0 ? Vec3{} : FlooredNormalize(ctx.cps.FrameDelta(std::clamp(p.inCP, 0, 63)));
        Vec3 right, up;
        VectorVectors(d, right, up);
        ctx.cps.SetOrientation(p.outCP, d, right, up);
    }
};

// ---- Inherit_Attribute_From_Parent_Particle (16 bytes) ----
struct InheritAttributePayload
{
    int32_t field = 3;
    float scale = 1;
    uint8_t random = 0, pad[3]{};
    int32_t increment = 1;
};
static_assert(sizeof(InheritAttributePayload) == 16);
class InheritAttributeFromParent final : public Operator
{
    int32_t cursor = 0;

  public:
    void Start(SimContext &) override { cursor = 0; }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<InheritAttributePayload>(payload);
        const ParticleStore *parent = ctx.system.ParentParticles();
        if (!parent || parent->Count() == 0 || p.field < 0 || uint32_t(p.field) >= AttrCount)
            return;
        const int32_t last = std::max(int32_t(parent->Count()) - 1, 0);
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            if (!p.random)
            {
                if (cursor > last || cursor < 0)
                    cursor = 0;
            }
            else
                cursor = int32_t(float(last + 1) * ctx.random.Next());
            const uint32_t src = uint32_t(std::clamp(cursor, 0, last));
            if (IsVector(f))
                s.V(f, i) = Mul(parent->V(f, src), p.scale);
            else
            {
                float v = p.scale * parent->F(f, src);
                if (AlphaAttr(p.field))
                    v = std::clamp(v, 0.f, 1.f);
                s.F(f, i) = v;
            }
            cursor += p.increment;
        }
    }
};

// ---- Movement_Match_Particle_Velocities (12 bytes) ----
struct MatchVelocitiesPayload
{
    float dirScale = .25f, spdScale = .25f;
    int32_t broadcastCP = -1;
};
static_assert(sizeof(MatchVelocitiesPayload) == 12);
class MovementMatchParticleVelocities final : public Operator
{
    Vec3 avgDir{};
    float avgSpeed = 0;

  public:
    void Start(SimContext &) override
    {
        avgDir = {};
        avgSpeed = 0;
    }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<MatchVelocitiesPayload>(payload);
        auto &s = ctx.particles;
        const uint32_t n = s.Count();
        const float invPrevDt = ctx.prevDt > 0 ? 1.f / ctx.prevDt : 0.f;
        Vec3 sumV{};
        float sumS = 0;
        const bool haveAvg = avgDir[0] != 0 || avgDir[1] != 0 || avgDir[2] != 0;
        for (uint32_t i = 0; i < n; ++i)
        {
            Vec3 &xyz = s.V(XYZ, i);
            const Vec3 &prev = s.V(PrevXYZ, i);
            const Vec3 v = Mul(Sub(xyz, prev), invPrevDt);
            sumV = Add(sumV, v);
            float sp = Length(v);
            sumS += sp;
            if (haveAvg)
            {
                Vec3 d = Mul(v, 1.f / std::sqrt(Dot(v, v) + kFltEpsilon));
                for (size_t a = 0; a < 3; ++a)
                    d[a] += (avgDir[a] - d[a]) * p.dirScale;
                d = Mul(d, 1.f / std::sqrt(Dot(d, d) + kFltEpsilon));
                sp += (avgSpeed - sp) * p.spdScale;
                xyz = Add(prev, Mul(d, sp * ctx.dt)); // particles+0x60 = ctx.dt (current step)
            }
        }
        avgDir = Mul(sumV, 1.f / std::sqrt(Dot(sumV, sumV) + kFltEpsilon));
        avgSpeed = n ? sumS / float(n) : 0.f; // native divides without a zero guard
        if (p.broadcastCP != -1)
        {
            const int32_t cp = std::clamp(p.broadcastCP, 0, 63);
            ctx.cps.SetPosition(cp, {avgSpeed, avgSpeed, avgSpeed}, ctx.dt);
            const auto &c = ctx.cps[cp];
            ctx.cps.SetOrientation(cp, avgDir, c.right, c.up);
        } // unverified: assumed to set forward only
    }
};

// ---- Rotation_Orient_to_2D_Direction (12 bytes) ----
struct OrientTo2DPayload
{
    float offsetDeg = 0, spin = 1;
    int32_t field = 4;
};
static_assert(sizeof(OrientTo2DPayload) == 12);
class RotationOrientTo2DDirection final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<OrientTo2DPayload>(payload);
        if (!ScalarAttr(p.field))
            return;
        const float off = p.offsetDeg * kDeg2Rad, k = std::clamp(p.spin, 0.f, 1.f);
        const uint32_t f = uint32_t(p.field);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 &x = s.V(XYZ, i);
            const Vec3 &pv = s.V(PrevXYZ, i);
            const float dx = x[0] - pv[0], dy = x[1] - pv[1];
            const float inv = 1.f / std::sqrt(dx * dx + dy * dy + kFltEpsilon);
            const float target = std::atan2(dy * inv, dx * inv) + kPi + off; // assumed atan2f
            float &o = s.F(f, i);
            o += (target - o) * k;
        }
    }
};

// ---- Rotation_Orient_Relative_to_CP (16 bytes) ----
struct OrientRelativeToCPPayload
{
    float offsetDeg = 0, spin = 1;
    int32_t cp = 0, field = 4;
};
static_assert(sizeof(OrientRelativeToCPPayload) == 16);
class RotationOrientRelativeToCP final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<OrientRelativeToCPPayload>(payload);
        if (!ScalarAttr(p.field))
            return;
        const float off = p.offsetDeg * kDeg2Rad, k = std::clamp(p.spin, 0.f, 1.f);
        const uint32_t f = uint32_t(p.field);
        const Vec3 c = ctx.cps[std::clamp(p.cp, 0, 63)].position;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 &x = s.V(XYZ, i);
            const float dx = x[0] - c[0], dy = x[1] - c[1];
            const float inv = 1.f / std::sqrt(dx * dx + dy * dy + kFltEpsilon);
            const float target = std::atan2(dy * inv, dx * inv) + kPi + off;
            float &o = s.F(f, i);
            o += (target - o) * k;
        }
    }
};

// ---- Set_control_points_from_particle_positions (16 bytes) ----
struct SetCPsFromParticlesPayload
{
    int32_t firstCP = 0, numCPs = 1, firstParticle = 0;
    uint8_t setOrientation = 0, pad[3]{};
};
static_assert(sizeof(SetCPsFromParticlesPayload) == 16);
inline void WriteCPsFromParticles(ControlPointTable &cps, const ParticleStore &s, int32_t firstCP, int32_t num,
                                  int32_t firstParticle, bool orient, float dt)
{
    const int32_t cp = std::clamp(firstCP, 0, 63);
    const int32_t n = std::min({64 - cp, num, int32_t(s.Count()) - firstParticle});
    if (n <= 0 || firstParticle < 0)
        return;
    for (int32_t k = 0; k < n; ++k)
    {
        const uint32_t i = uint32_t(firstParticle + k);
        cps.SetPosition(cp + k, s.V(XYZ, i), dt);
        if (orient)
        {
            const Vec3 f = FlooredNormalize(Sub(s.V(XYZ, i), s.V(PrevXYZ, i)));
            Vec3 r, u;
            VectorVectors(f, r, u);
            cps.SetOrientation(cp + k, f, r, u);
        }
    }
}
class SetCPsFromParticlePositions final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPsFromParticlesPayload>(payload);
        WriteCPsFromParticles(ctx.cps, ctx.particles, p.firstCP, p.numCPs, p.firstParticle, p.setOrientation != 0,
                              ctx.dt); // children inherit dirty CPs via the runtime
    }
};

// ---- Set_child_control_points_from_particle_positions (20 bytes) ----
struct SetChildCPsFromParticlesPayload
{
    int32_t groupID = 0, firstCP = 0, numCPs = 1, firstParticle = 0;
    uint8_t setOrientation = 0, pad[3]{};
};
static_assert(sizeof(SetChildCPsFromParticlesPayload) == 20);
class SetChildCPsFromParticlePositions final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetChildCPsFromParticlesPayload>(payload);
        // Native writes only children whose definition group id (childDef+0x178) == groupID.
        for (size_t c = 0; c < ctx.system.ChildCount(); ++c)
            if (ctx.system.ChildGroupId(c) == p.groupID)
                WriteCPsFromParticles(ctx.system.ChildControlPoints(c), ctx.particles, p.firstCP, p.numCPs,
                                      p.firstParticle, p.setOrientation != 0, ctx.dt);
    }
};

// ---- Movement_Maintain_Position_Along_Path (44 bytes) ----
struct MaintainPathPayload
{
    float maxDistance = 0, bulge = 0;
    int32_t startCP = 0, endCP = 0, bulgeControl = 0;
    float midPoint = .5f, particlesToMap = 100;
    uint8_t loop = 1, pad0[3]{};
    float cohesion = 1;
    uint8_t useExisting = 0, pad1[3]{};
    float tolerance = 0;
};
static_assert(sizeof(MaintainPathPayload) == 44);
class MovementMaintainPositionAlongPath final : public Operator
{
    int32_t index = 0, dir = 1;
    bool lastValid = false;
    Vec3 lastS{}, lastE{};
    // CalculatePathValues (CP history sampling replaced by current positions).
    static void PathValues(const SimContext &ctx, const MaintainPathPayload &p, Vec3 &S, Vec3 &M, Vec3 &E)
    {
        const int32_t sc = std::clamp(p.startCP, 0, 63), ec = std::clamp(p.endCP, 0, 63);
        S = ctx.cps[sc].position;
        E = ctx.cps[ec].position;
        const Vec3 delta = Sub(E, S);
        M = Add(Mul(delta, p.midPoint), S);
        if (p.bulgeControl == 0)
        {
            if (p.bulge != 0)
            {
                const float lo = -p.bulge, w = p.bulge - lo;
                for (uint32_t a = 0; a < 3; ++a)
                    M[a] = w * RandomStream::At(ctx.random.seed + a) + lo + M[a];
            }
        }
        else
        {
            const auto &cp = ctx.cps[p.bulgeControl == 2 ? ec : sc];
            const float dist = Length(delta);
            const Vec3 &fw = cp.forward;
            float f = 0;
            if (dist > 1e-6f)
                f = 1.f - std::abs(Dot(fw, Mul(delta, 1.f / dist))); // unverified: the threshold 1e-6 and the constant 1
            const float fl = Length(fw);
            if (fl > 1e-6f)
                M = Add(M, Mul(fw, dist * p.bulge * f / fl));
        }
    }

  public:
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back(
            "Movement Maintain Position Along Path: path uses current CP positions (no CP history interpolation)");
    }
    void Start(SimContext &) override
    {
        index = 0;
        dir = 1;
        lastValid = false;
    } // unverified: initial slot 0, direction +1
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<MaintainPathPayload>(payload);
        auto &s = ctx.particles;
        const float tol2 = p.tolerance * p.tolerance;
        if (tol2 > 0)
        {
            const Vec3 S = ctx.cps[std::clamp(p.startCP, 0, 63)].position,
                       E = ctx.cps[std::clamp(p.endCP, 0, 63)].position;
            if (lastValid && Dot(Sub(S, lastS), Sub(S, lastS)) < tol2 && Dot(Sub(E, lastE), Sub(E, lastE)) < tol2)
                return;
            lastS = S;
            lastE = E;
            lastValid = true;
        }
        const float N = p.useExisting ? float(s.Count()) : p.particlesToMap;
        const float step = N > 1 ? 1.f / (N - 1.f) : 0.f;
        const float keep = 1.f - p.cohesion;
        // unverified: native re-evaluates the path per particle when bulgeControl==0 && bulge!=0, but its random
        // indices (seed+0..2) are fixed, so one evaluation per update gives the same midpoint.
        Vec3 S, M, E;
        PathValues(ctx, p, S, M, E);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            if (float(index) >= N || index < 0)
            {
                if (p.loop)
                    index = 0;
                else
                {
                    dir = -dir;
                    index = std::max(1, int32_t(std::min(float(index), N - 1.f)));
                }
            }
            const float t = float(index) * step;
            Vec3 P;
            for (size_t a = 0; a < 3; ++a)
            {
                const float p0 = S[a] + (M[a] - S[a]) * t, p1 = M[a] + (E[a] - M[a]) * t;
                P[a] = p0 + (p1 - p0) * t;
            }
            for (uint32_t attr : {uint32_t(XYZ), uint32_t(PrevXYZ)})
            {
                Vec3 &q = s.V(attr, i);
                const Vec3 off = Sub(q, P);
                const float l = Length(off);
                if (l > 0)
                {
                    const float len = std::min(l, p.maxDistance) * keep;
                    q = Add(P, Mul(off, len / l));
                }
                else
                    q = P;
            }
            index += dir;
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<AlphaFadeOutSimple>(Group::Operator, "Alpha Fade Out Simple");
    r.Add<AlphaFadeOutRandom>(Group::Operator, "Alpha Fade Out Random");
    r.Add<LifespanMinimumAlphaDecay>(Group::Operator, "Lifespan Minimum Alpha Decay");
    r.Add<ColorFade>(Group::Operator, "Color Fade");
    r.Add<RadiusScale>(Group::Operator, "Radius Scale");
    r.Add<NoiseScalar>(Group::Operator, "Noise Scalar");
    r.Add<RemapScalar>(Group::Operator, "Remap Scalar");
    r.Add<OscillateVectorSimple>(Group::Operator, "Oscillate Vector Simple");
    r.Add<GraphVector>(Group::Operator, "Graph Vector");
    r.Add<RemapDistanceToCP>(Group::Operator, "Remap Distance to Control Point to Scalar");
    r.Add<RemapDistanceBetweenCPs>(Group::Operator, "Remap Distance Between Two Control Points to Scalar");
    r.Add<RemapCPSpeedToCP>(Group::Operator, "Remap CP Speed to CP");
    r.Add<SetCPOrientationToCPDirection>(Group::Operator, "Set CP Orientation to CP Direction");
    r.Add<InheritAttributeFromParent>(Group::Operator, "Inherit Attribute From Parent Particle");
    r.Add<MovementMatchParticleVelocities>(Group::Operator, "Movement Match Particle Velocities");
    r.Add<RotationOrientTo2DDirection>(Group::Operator, "Rotation Orient to 2D Direction");
    r.Add<RotationOrientRelativeToCP>(Group::Operator, "Rotation Orient Relative to CP");
    r.Add<SetCPsFromParticlePositions>(Group::Operator, "Set control points from particle positions");
    r.Add<SetChildCPsFromParticlePositions>(Group::Operator, "Set child control points from particle positions");
    r.Add<MovementMaintainPositionAlongPath>(Group::Operator, "Movement Maintain Position Along Path");
}
}
