// Native EFCT operators: family Update4. Owned by one implementation agent.
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived) plus the
// bodies named per operator. Legacy math ported where the old preview
// core implemented the operator (normal frame, scalar graph, fade-in, noise).
//
// Collection fields used throughout (results JSON naming):
//  coll+0x30/+0x50 current time -> ctx.now; coll+0x60 frame dt -> ctx.dt;
//  coll+0x68 inverse previous dt -> ctx.invPrevDt; coll+0x704 random seed -> ctx.random.seed.
//  coll+0x708 (per-operator random offset) -> Operator::randomOffset.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_native_noise.h>
#include <limits>
#include <xmmintrin.h>
namespace EfctNative::OpsUpdate4
{

// ---------------------------------------------------------------- helpers
inline bool ScalarField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && !IsVector(uint32_t(f));
}
inline bool VectorField(int32_t f)
{
    return f >= 0 && uint32_t(f) < AttrCount && IsVector(uint32_t(f));
}
inline float Rcp(float v)
{
    return _mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(v)));
} // native rcpps estimate
inline float Clamp01(float v)
{
    return std::clamp(v, 0.f, 1.f);
}
inline bool Finite(const Vec3 &v)
{
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}
// Exact scalar SSE arithmetic (no contraction), as the legacy native ports use.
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

// Control point 3x4 frame (native CP transform: forward, left, up columns + origin).
struct Frame
{
    Vec3 f{1, 0, 0}, l{0, 1, 0}, u{0, 0, 1}, p{};
    static Frame Of(const ControlPoint &cp) { return {cp.forward, Mul(cp.right, -1.f), cp.up, cp.position}; }
    Vec3 Rotate(const Vec3 &v) const
    {
        return {f[0] * v[0] + l[0] * v[1] + u[0] * v[2], f[1] * v[0] + l[1] * v[1] + u[1] * v[2],
                f[2] * v[0] + l[2] * v[1] + u[2] * v[2]};
    }
    Vec3 InverseRotate(const Vec3 &v) const
    {
        return {Dot(v, f), Dot(v, l), Dot(v, u)};
    } // orthonormal inverse (transpose)
    Vec3 Transform(const Vec3 &v) const { return Add(p, Rotate(v)); }
    Vec3 InverseTransform(const Vec3 &v) const { return InverseRotate(Sub(v, p)); }
    bool Near(const Frame &o, float eps) const
    {
        const Vec3 *a[4] = {&f, &l, &u, &p};
        const Vec3 *b[4] = {&o.f, &o.l, &o.u, &o.p};
        for (size_t k = 0; k < 4; ++k)
            for (size_t c = 0; c < 3; ++c)
                if (!(std::abs((*a[k])[c] - (*b[k])[c]) <= eps))
                    return false;
        return true;
    }
};

// preview world: ground plane only. Trace a->b against the environment ground height; returns hit fraction (1 = clear).
inline float TraceGroundPlane(const Vec3 &a, const Vec3 &b, float ground)
{
    const float za = a[2] - ground, zb = b[2] - ground;
    if ((za > 0 && zb < 0) || (za < 0 && zb > 0))
    {
        const float t = za / (za - zb);
        return std::isfinite(t) ? std::clamp(t, 0.f, 1.f) : 1.f;
    }
    if (za == 0 && zb != 0)
        return 0.f;
    return 1.f;
}

// Noise core (scalar port, legacy EfctCreationNoise::Noise): value noise in [-1,1].
inline float Noise3(const Vec3 &p)
{
    return EfctNative::Noise::ScalarNoiseOrZero(p);
}

// Normal frame codec (decode / encode; legacy EfctNormalCP).
// attr 21 = normal, attr 19 = roll of the tangent around the normal.
namespace NormalFrame
{
inline bool Normalize(Vec3 &v, bool yFirst = false)
{
    const float sq = yFirst ? SAdd(SAdd(SMul(v[1], v[1]), SMul(v[0], v[0])), SMul(v[2], v[2]))
                            : SAdd(SAdd(SMul(v[0], v[0]), SMul(v[1], v[1])), SMul(v[2], v[2]));
    const float len = SSqrt(sq);
    if (!(len > 0 && std::isfinite(len)))
        return false; // native: no zero guard (NaN); preview leaves the particle unchanged
    const float inv = SDiv(1, len);
    for (float &a : v)
        a = SMul(a, inv);
    return true;
}
inline bool Perpendicular(const Vec3 &n, Vec3 &out)
{
    const float x = SAdd(SMul(SSub(1, n[2]), SSub(SMul(n[1], n[1]), 0)), n[2]);
    Vec3 r{x, 0, -n[0]};
    if (!Normalize(r))
        return false;
    const float d = SAdd(SAdd(SMul(n[0], r[0]), SMul(r[1], n[1])), SMul(r[2], n[2]));
    for (size_t i = 0; i < 3; ++i)
        r[i] = SSub(r[i], SMul(n[i], d));
    if (!Normalize(r))
        return false;
    out = r;
    return true;
}
// Finite-input atan2 (table).
inline float Atan2(float y, float x)
{
    return EfctNative::Noise::Atan2Finite(y, x);
} // shared copy, efct_native_noise.h
// Native bounded sine (quadrant reduction + minimax); outside its bounded range std::sin is used.
inline float Sine(float angle)
{
    if (!std::isfinite(angle) || std::abs(angle) > 1000000)
        return std::isfinite(angle) ? std::sin(angle) : 0.f;
    const uint32_t q = uint32_t(_mm_cvtss_si32(_mm_set_ss(SMul(angle, .63661975f))));
    const float in = float(int32_t(q));
    const float res =
        SSub(SSub(SSub(angle, SMul(in, 1.5708008f)), SMul(in, -4.4535846e-06f)), SMul(in, -8.705515e-10f));
    const float sq = SMul(res, res);
    const float c = SAdd(
        SMul(SAdd(SMul(SAdd(SMul(SAdd(SMul(sq, 2.4685989e-05f), -.0013888816f), sq), .04166666f), sq), -.5f), sq), 1.f);
    const float s =
        SAdd(SMul(SMul(SAdd(SMul(SAdd(SMul(sq, -.00019586462f), .0083326865f), sq), -.16666663f), sq), res), res);
    const float v = (q & 1) ? c : s;
    return std::bit_cast<float>(std::bit_cast<uint32_t>(v) ^ ((q & 2) << 30));
}
inline Vec3 CrossS(const Vec3 &a, const Vec3 &b)
{
    return {SSub(SMul(a[1], b[2]), SMul(a[2], b[1])), SSub(SMul(a[2], b[0]), SMul(a[0], b[2])),
            SSub(SMul(a[0], b[1]), SMul(a[1], b[0]))};
}
inline bool Decode(const Vec3 &normal, float roll, Vec3 &n, Vec3 &right)
{
    n = normal;
    if (!Normalize(n, true))
        return false;
    Vec3 ref;
    if (!Perpendicular(n, ref))
        return false;
    const Vec3 cr = CrossS(n, ref);
    const float c = Sine(SAdd(roll, 1.5707964f)), s = Sine(SAdd(roll, 0.f));
    for (size_t a = 0; a < 3; ++a)
        right[a] = SSub(SMul(ref[a], c), SMul(cr[a], s));
    return true;
}
inline bool Encode(const Vec3 &forward, const Vec3 &right, Vec3 &n, float &roll)
{
    n = forward;
    if (!Normalize(n))
        return false;
    Vec3 r;
    if (!Perpendicular(n, r))
        return false;
    const Vec3 cr = CrossS(n, r);
    const float s = -SAdd(SAdd(SMul(cr[0], right[0]), SMul(cr[1], right[1])), SMul(cr[2], right[2]));
    const float c = SAdd(SAdd(SMul(right[1], r[1]), SMul(right[0], r[0])), SMul(right[2], r[2]));
    if (!std::isfinite(s) || !std::isfinite(c))
        return false;
    roll = Atan2(s, c);
    return true;
}
// Rotation-only delta D = Mcur * inverse(Mprev) (translation masked out).
inline Vec3 ApplyDelta(const Frame &cur, const Frame &prev, const Vec3 &v)
{
    return cur.Rotate(prev.InverseRotate(v));
}
}

// ---------------------------------------------------------------- Cull Random (16 bytes)
struct CullRandomPayload
{
    float start = 0, end = 1, exponent = 1, percentage = .5f;
};
static_assert(sizeof(CullRandomPayload) == 16);
class CullRandom final : public Operator
{
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<CullRandomPayload>(payload);
        auto &s = ctx.particles;
        const float e = std::abs(p.exponent);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float r0 = ctx.random.Next(), r1 = ctx.random.Next(); // counter += 2 always (native)
            if (!(r0 <= p.percentage * strength))
                continue;
            const float life = s.F(Lifetime, i), age = ctx.now - s.F(CreationTime, i);
            const float t =
                life > 0 ? Clamp01(age / life) : (age > 0 ? 1.f : 0.f); // native divides by lifetime unguarded
            if (p.start <= t && t <= p.end && t >= p.start + (p.end - p.start) * std::pow(r1, e))
                s.Kill(i); // assumed powf
        }
    }
};

// ---------------------------------------------------------------- Lifespan Minimum Velocity Decay (4 bytes)
struct MinVelocityPayload
{
    float minimumVelocity = 1;
};
static_assert(sizeof(MinVelocityPayload) == 4);
class LifespanMinimumVelocityDecay final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const float minV =
            std::max(ReadPayload<MinVelocityPayload>(payload).minimumVelocity, .001f); // postload
        const float inv = ctx.invPrevDt;
        auto &s = ctx.particles; // coll+0x68
        for (uint32_t i = 0; i < s.Count(); ++i)
            if (Length(Sub(s.V(XYZ, i), s.V(PrevXYZ, i))) * inv <= minV)
                s.Kill(i);
    }
};

// ---------------------------------------------------------------- Lifespan Minimum Radius Decay (4 bytes)
struct MinRadiusPayload
{
    float minimumRadius = 1;
};
static_assert(sizeof(MinRadiusPayload) == 4);
class LifespanMinimumRadiusDecay final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const float minR = ReadPayload<MinRadiusPayload>(payload).minimumRadius;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            if (s.F(Radius, i) <= minR)
                s.Kill(i);
    }
};

// ---------------------------------------------------------------- Normal Lock to Control Point (4 bytes)
struct NormalLockPayload
{
    int32_t controlPoint = 0;
};
static_assert(sizeof(NormalLockPayload) == 4);
class NormalLockToControlPoint final : public Operator
{
    Frame prev_;

  public:
    void Start(SimContext &ctx) override
    {
        prev_ = Frame::Of(ctx.cps[ReadPayload<NormalLockPayload>(payload).controlPoint]);
    } // InitializeContextData
    void Operate(SimContext &ctx, float) override
    { // strength ignored
        const Frame cur = Frame::Of(ctx.cps[ReadPayload<NormalLockPayload>(payload).controlPoint]);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            Vec3 n, t;
            if (!NormalFrame::Decode(s.V(Normal, i), s.F(NormalRoll, i), n, t))
                continue;
            Vec3 on;
            float roll;
            if (!NormalFrame::Encode(NormalFrame::ApplyDelta(cur, prev_, n), NormalFrame::ApplyDelta(cur, prev_, t), on,
                                     roll))
                continue;
            s.V(Normal, i) = on;
            s.F(NormalRoll, i) = roll;
        }
        prev_ = cur;
    }
};

// ---------------------------------------------------------------- Remap Control Point to Scalar (operators, 40 bytes)
struct RemapCPToScalarPayload
{
    float startTime = -1, endTime = -1;
    int32_t controlPoint = 0;
    float inMin = 0, inMax = 1;
    int32_t component = 0, field = 3;
    float outMin = 0, outMax = 1;
    uint8_t scaleInitial = 0, scaleCurrent = 0, pad[2]{};
};
static_assert(sizeof(RemapCPToScalarPayload) == 40);
class RemapControlPointToScalar final : public Operator
{ // C_OP_RemapCPtoScalar
  public:
    void Operate(SimContext &ctx, float) override
    {
        auto p = ReadPayload<RemapCPToScalarPayload>(payload);
        p.component = std::clamp(p.component, 0, 2);
        if (!ScalarField(p.field))
            return;
        float oMin = p.outMin, oMax = p.outMax;
        if (p.field == int32_t(Alpha) || p.field == int32_t(Alpha2))
        {
            oMin = Clamp01(oMin);
            oMax = Clamp01(oMax);
        }
        const float P = ctx.cps[p.controlPoint].position[size_t(p.component)];
        const float v0 = p.inMin == p.inMax ? (P - p.inMax >= 0 ? oMax : oMin)
                                            : oMin + (oMax - oMin) * Clamp01((P - p.inMin) / (p.inMax - p.inMin));
        const bool window = p.startTime != -1 && p.endTime != -1;
        auto &s = ctx.particles;
        const uint32_t f = uint32_t(p.field);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float ct = s.F(CreationTime, i);
            if (window && !(ct >= p.startTime && ct < p.endTime))
                continue;
            float v = v0;
            if (p.scaleInitial)
                v *= s.InitF(f, i);
            if (p.scaleCurrent)
                v = std::clamp(v * s.F(f, i), -33554432.f, 33554432.f);
            if (f == ParticleID || f == HitboxIndex)
                v = float(int32_t(v));
            s.F(f, i) = v;
        }
    }
};

// ---------------------------------------------------------------- Remap Velocity to Vector (12 bytes)
struct RemapVelocityToVectorPayload
{
    int32_t field = 0;
    uint8_t normalize = 0, pad[3]{};
    float scale = 1;
};
static_assert(sizeof(RemapVelocityToVectorPayload) == 12);
class RemapVelocityToVector final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapVelocityToVectorPayload>(payload);
        if (!VectorField(p.field))
            return;
        const float inv = ctx.invPrevDt;
        auto &s = ctx.particles; // coll+0x68
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 d = Sub(s.V(XYZ, i), s.V(PrevXYZ, i));
            Vec3 out;
            if (p.normalize)
            {
                const float sq = Dot(d, d);
                out = sq > 0 ? Mul(d, p.scale / std::sqrt(sq)) : Vec3{};
            } // native rsqrt has no zero guard (NaN); preview writes 0
            else
                out = Mul(d, inv * p.scale);
            s.V(uint32_t(p.field), i) = out;
        }
    }
};

// ---------------------------------------------------------------- Set Control Point Rotation (24 bytes)
struct SetCPRotationPayload
{
    Vec3 axis{0, 0, 1};
    float rate = 180;
    int32_t controlPoint = 1, localControlPoint = -1;
};
static_assert(sizeof(SetCPRotationPayload) == 24);
inline Vec3 RotateAboutAxis(const Vec3 &v, const Vec3 &k, float radians)
{ // Rodrigues (MatrixBuildRotationAboutAxis)
    const float c = std::cos(radians), s = std::sin(radians);
    return Add(Add(Mul(v, c), Mul(Cross(k, v), s)), Mul(k, Dot(k, v) * (1.f - c)));
}
class SetControlPointRotation final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    {
        auto p = ReadPayload<SetCPRotationPayload>(payload);
        const float len = std::max(Length(p.axis), 1e-6f);
        p.axis = Mul(p.axis, 1.f / len);
        p.controlPoint = std::max(p.controlPoint, 0); // postload; unverified: epsilon floor value
        Vec3 axis = p.axis;
        if (p.localControlPoint >= 0)
            axis = ctx.cps[p.localControlPoint].Direction(axis);
        const float angle = ctx.dt * p.rate * .0174533f;
        const auto &cp = ctx.cps[p.controlPoint];
        const Vec3 fwd = Normalize(RotateAboutAxis(cp.forward, axis, angle), {1, 0, 0});
        const Vec3 left = Normalize(RotateAboutAxis(Mul(cp.right, -1.f), axis, angle), {0, 1, 0});
        const Vec3 up = Normalize(Cross(fwd, left),
                                  {0, 0, 1}); // unverified: exact fwd/right/up reconstruction order (results JSON)
        if (Finite(fwd) && Finite(left) && Finite(up))
            ctx.cps.SetOrientation(p.controlPoint, fwd, Mul(left, -1.f), up);
    }
};

// ---------------------------------------------------------------- Alpha Fade In Simple (4 bytes)
struct AlphaFadeInSimplePayload
{
    float fadeTime = .25f;
};
static_assert(sizeof(AlphaFadeInSimplePayload) == 4);
class AlphaFadeInSimple final : public Operator
{
  public:
    void Operate(SimContext &ctx, float) override
    { // legacy EfctLifetimeAppearance::Evaluate(FadeInSimple)
        const float fade = ReadPayload<AlphaFadeInSimplePayload>(payload).fadeTime;
        const float inv = fade == 0 ? 8388608.f : 1.f / fade;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float life = s.F(Lifetime, i);
            if (life == 0)
                life = std::numeric_limits<float>::epsilon();
            const float t = Clamp01((ctx.now - s.F(CreationTime, i)) /
                                    life); // native uses rcpps; exact division as in the legacy port
            if (t < fade)
            {
                const float f = Clamp01(t * inv);
                s.F(Alpha, i) = (3.f - 2.f * f) * f * f * s.InitF(Alpha, i);
            }
        }
    }
};

// ---------------------------------------------------------------- Graph Scalar (160 bytes)
struct GraphScalarPayload
{
    float points[32]{};
    uint8_t loop = 0, pad0[3]{};
    float graphTime = 1;
    uint8_t lifespans = 1, pad1[3]{};
    int32_t field = 3, op = 0, inputControlPoint = -1;
    float outMin = 0, outMax = 1;
};
static_assert(sizeof(GraphScalarPayload) == 160);
class GraphScalar final : public Operator
{
    struct Segment
    {
        float start = 0, initial = 0, slope = 0;
    };
    GraphScalarPayload p_{};
    std::array<Segment, 18> seg_{};
    size_t count_ = 0;
    std::array<uint8_t, 32> bins_{};
    float invScale_ = 1;
    bool loaded_ = false;
    // PostLoad + segment compile (legacy EfctScalarGraph::Compile, extended family).
    void Load()
    {
        if (loaded_)
            return;
        loaded_ = true;
        p_ = ReadPayload<GraphScalarPayload>(payload);
        size_t n = 16;
        while (n > 1 && p_.points[(n - 1) * 2] == 0)
            --n;
        struct Pt
        {
            float x, y;
        };
        std::array<Pt, 16> pt{};
        float maxX = 0;
        for (size_t i = 0; i < n; ++i)
        {
            pt[i] = {p_.points[i * 2], p_.points[i * 2 + 1]};
            maxX = std::max(maxX, pt[i].x);
        }
        const float graphTime = p_.graphTime > 0 ? p_.graphTime : 1.f;
        // Non-loop: invScale = 1/(graphTime*maxNodeX), maxNodeX >= 1. Node x is normalized by maxNodeX when > 1.
        // unverified: x normalization for maxNodeX > 1 (corpus nodes are all within 0..1).
        const float xs = (!p_.loop && maxX > 1) ? maxX : 1.f;
        invScale_ = 1.f / (graphTime * xs);
        if (xs != 1)
            for (size_t i = 0; i < n; ++i)
                pt[i].x /= xs;
        const float range = p_.outMax - p_.outMin;
        const auto emit = [&](float a, float b, float y0, float y1) {
            if (a < b && count_ < seg_.size())
            {
                const float i0 = y0 * range + p_.outMin, i1 = y1 * range + p_.outMin;
                seg_[count_++] = {a, i0, (i1 - i0) / (b - a)};
            }
        };
        const auto &first = pt[0];
        const auto &last = pt[n - 1];
        float bridge = first.y;
        if (p_.loop)
        {
            const float px = last.x - 1.f;
            float mix;
            if (px == first.x)
                mix = (0.f - first.x < 0.f) ? 0.f : 1.f;
            else
                mix = (0.f - px) / (first.x - px) + 0.f;
            bridge = (1.f - mix) * last.y + first.y * mix;
        }
        emit(0, first.x, p_.loop ? bridge : first.y, first.y);
        for (size_t i = 0; i + 1 < n; ++i)
            emit(pt[i].x, pt[i + 1].x, pt[i].y, pt[i + 1].y);
        emit(last.x, 1, last.y, p_.loop ? bridge : last.y);
        if (count_ == 0)
            seg_[count_++] = {0, first.y * range + p_.outMin, 0}; // native: fatal error with no nodes
        for (uint32_t b = 0; b < 32; ++b)
        {
            const float begin = float(b) * std::bit_cast<float>(uint32_t{0x3d0020c5});
            size_t sel = 0;
            while (sel + 1 < count_ && begin >= seg_[sel + 1].start)
                ++sel;
            bins_[b] = uint8_t(sel);
        }
    }

  public:
    void Operate(SimContext &ctx, float) override
    { // variants (strength unused)
        Load();
        if (!ScalarField(p_.field) || p_.op < 0 || p_.op > 4)
            return;
        const uint32_t f = uint32_t(p_.field);
        auto &s = ctx.particles;
        const bool fromCP = p_.inputControlPoint >= 0;
        const float cpIn = fromCP ? ctx.cps[p_.inputControlPoint].position[0] : 0.f;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            float in = fromCP ? cpIn : ctx.now - s.F(CreationTime, i);
            if (p_.lifespans)
                in = in / (s.F(Lifetime, i) +
                           std::numeric_limits<float>::epsilon()); // unverified: epsilon constant (legacy FLT_EPSILON)
            float t = in * invScale_;
            if (!std::isfinite(t))
                continue;
            t = std::max(t, 0.f);
            float x;
            if (p_.loop)
            {
                const float b = std::min(t, 16777216.f);
                x = b - float(int32_t(b));
            }
            else
                x = std::min(t, 1.f);
            const uint32_t bin = uint32_t(x * std::bit_cast<float>(uint32_t{0x41ffbe87})) & 31u;
            size_t sel = bins_[bin];
            while (sel + 1 < count_ && x - seg_[sel + 1].start >= 0)
                ++sel;
            const float curve = (x - seg_[sel].start) * seg_[sel].slope + seg_[sel].initial;
            float v = curve;
            switch (p_.op)
            {
            case 1:
                v = s.InitF(f, i) * curve;
                break;
            case 2:
                v = s.InitF(f, i) + curve;
                break;
            case 3:
                v = curve * s.F(f, i);
                break;
            case 4:
                v = curve + s.F(f, i);
                break;
            default:
                break;
            }
            v = std::clamp(v, -33554432.f, 33554432.f);
            if (f == Alpha)
                v = Clamp01(v);
            s.F(f, i) = v;
        }
    }
};

// ---------------------------------------------------------------- Movement Lock to Control Point (36 bytes)
struct MovementLockPayload
{
    int32_t controlPoint = 0;
    float startMin = 1, startMax = 1, startExponent = 1, endMin = 1, endMax = 1, endExponent = 1, distanceRange = 0;
    uint8_t lockRotation = 0, pad[3]{};
};
static_assert(sizeof(MovementLockPayload) == 36);
class MovementLockToControlPoint final : public Operator
{ // C_OP_PositionLock
    Vec3 prevPos_{};
    Frame prevM_;
    RandomStream rng_;
    static float BiasedRandom(float r, float exponent)
    { // pow by quarter-step fixed point (exp*4), negative -> reciprocal
        const float q = std::floor(std::abs(exponent) * 4.f) / 4.f;
        const float v = std::pow(r, q);
        return exponent < 0 ? (v > 0 ? 1.f / v : 0.f) : v; // unverified: rounding of exp*4
    }

  public:
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back(
            "Movement Lock to Control Point: fade randoms from a private stream (native per-thread SIMD RNG)");
    }
    void Start(SimContext &ctx) override
    {
        const auto p = ReadPayload<MovementLockPayload>(payload);
        prevPos_ = {};
        prevM_ = Frame::Of(ctx.cps[p.controlPoint]); // InitializeContextData: prev pos = zero vector
        rng_.seed = ctx.random.seed + 0x5bd1u * (ordinal + 1u);
        rng_.counter = 0; // unverified: native draws from a per-thread SIMD RNG, not the collection table
    }
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<MovementLockPayload>(payload);
        const auto &cp = ctx.cps[p.controlPoint];
        const Vec3 P = cp.position;
        const Frame M = Frame::Of(cp);
        if (prevPos_ == Vec3{})
        {
            prevPos_ = P;
            prevM_ = M;
            return;
        }
        if (p.lockRotation ? M.Near(prevM_, 1e-5f) : P == prevPos_)
            return;
        const Vec3 delta = Mul(Sub(P, prevPos_), strength);
        const float dt = ctx.dt;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float age = ctx.now - s.F(CreationTime, i);
            const float frameFrac = dt > 0 ? std::min(age, dt) / dt : 1.f;
            float w = 1;
            if (p.startMin < 1)
            {
                const float life = s.F(Lifetime, i);
                const float lf = Clamp01(life > 0 ? age * (1.f / life) : 1.f);
                const float r1 = rng_.Next(), r2 = rng_.Next();
                const float st = p.startMin + BiasedRandom(r1, p.startExponent) * (p.startMax - p.startMin);
                const float en = p.endMin + BiasedRandom(r2, p.endExponent) * (p.endMax - p.endMin);
                w = 1.f - Clamp01((lf - st) / std::max(en - st, 1e-6f)); // unverified: epsilon value
            }
            auto &xyz = s.V(XYZ, i);
            auto &prev = s.V(PrevXYZ, i);
            if (p.distanceRange != 0)
            {
                float dd = std::min(Length(Sub(Add(xyz, Mul(delta, w * frameFrac)), P)) / p.distanceRange, 1.f);
                dd = dd / ((1.f - dd) * 3.f +
                           1.f); // Bias(dd,0.2): k = 1/0.2 - 2; unverified: constant derived from rcp(0.2)
                w *= 1.f - dd;
            }
            if (!p.lockRotation)
            {
                const Vec3 off = Mul(delta, frameFrac * w);
                xyz = Add(xyz, off);
                prev = Add(prev, off);
            }
            else
            { // unverified: SIMD blend of M_now*inverse(M_prev) by the lock weight
                const float k = frameFrac * w * strength;
                const auto move = [&](Vec3 &v) {
                    const Vec3 t = M.Transform(prevM_.InverseTransform(v));
                    v = Add(v, Mul(Sub(t, v), k));
                };
                move(xyz);
                move(prev);
            }
        }
        prevPos_ = P;
        prevM_ = M;
    }
};

// ---------------------------------------------------------------- Oscillate Vector (84 bytes)
struct OscillateVectorPayload
{
    int32_t field = 0;
    Vec3 rateMin{}, rateMax{}, frequencyMin{1, 1, 1}, frequencyMax{1, 1, 1};
    uint8_t proportional = 1, pad0[3]{};
    float startMin = 0, startMax = 0, endMin = 1, endMax = 1;
    uint8_t startEndProportional = 1, pad1[3]{};
    float multiplier = 2, phaseAdd = .5f;
};
static_assert(sizeof(OscillateVectorPayload) == 84);
// Native parabolic sine of period 2 (~sin(pi*x)): frac via floor-to-even, sign flip on the odd half.
inline float ParabolicSine(float x)
{
    const float a = std::abs(x);
    float f = a - 2.f * std::floor(a * .5f);
    bool flip = false;
    if (f >= 1.f)
    {
        f -= 1.f;
        flip = true;
    }
    const float v = (4.f - 4.f * f) * f;
    return (std::signbit(x) != flip) ? -v : v;
}
class OscillateVector final : public Operator
{ // Operate
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        const auto p = ReadPayload<OscillateVectorPayload>(payload);
        if (!VectorField(p.field))
            return;
        const float k = strength * ctx.dt;
        const uint32_t base = ctx.random.seed + randomOffset;
        const float timePhase = p.multiplier * ctx.now + p.phaseAdd;
        auto &s = ctx.particles;
        const uint32_t f = uint32_t(p.field);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const uint32_t id = s.U(ParticleID, i);
            const auto R = [&](uint32_t o) {
                return RandomStream::At(base + o + id);
            };
            const float life = s.F(Lifetime, i);
            const float lifeM = life > 0 ? life : 1.f;
            const float age = ctx.now - s.F(CreationTime, i);
            const float wAge = p.startEndProportional ? Rcp(lifeM) * age : age;
            const float end = R(12) * (p.endMax - p.endMin) + p.endMin;
            const float start = R(11) * (p.startMax - p.startMin) + p.startMin;
            if (!(wAge < end && start <= wAge && life > 0))
                continue;
            // Random offsets per component from the body: freq x/y/z +8/+12/+15, rate x/y/z +3/+7/+9.
            const Vec3 freq{R(8) * (p.frequencyMax[0] - p.frequencyMin[0]) + p.frequencyMin[0],
                            R(12) * (p.frequencyMax[1] - p.frequencyMin[1]) + p.frequencyMin[1],
                            R(15) * (p.frequencyMax[2] - p.frequencyMin[2]) + p.frequencyMin[2]};
            const Vec3 rate{R(3) * (p.rateMax[0] - p.rateMin[0]) + p.rateMin[0],
                            R(7) * (p.rateMax[1] - p.rateMin[1]) + p.rateMin[1],
                            R(9) * (p.rateMax[2] - p.rateMin[2]) + p.rateMin[2]};
            const float ageN = Rcp(lifeM) * age;
            auto &v = s.V(f, i);
            for (size_t a = 0; a < 3; ++a)
            {
                const float phase =
                    p.proportional
                        ? freq[a] * ageN * p.multiplier + p.phaseAdd
                        : freq[a] * timePhase; // body: proportional adds the phase after the frequency product
                float out = ParabolicSine(phase) * rate[a] * k + v[a];
                if (f == Tint)
                    out = Clamp01(out);
                v[a] = out;
            }
        }
    }
};

// ---------------------------------------------------------------- Remap Distance Between Two Control Points to CP (172
// bytes)
struct RemapDistanceCPsToCPPayload
{
    float inMin = 0, inMax = 128;
    int32_t outControlPoint = 2, outField = 0;
    float outMin = 0, outMax = 1;
    int32_t startControlPoint = 0, endControlPoint = 1;
    uint8_t lineOfSight = 0;
    char collisionGroup[128]{'N', 'O', 'N', 'E'};
    uint8_t pad[3]{};
    float maxTraceLength = -1, losFailureScale = 0;
};
static_assert(sizeof(RemapDistanceCPsToCPPayload) == 172);
class RemapDistanceBetweenTwoControlPointsToCP final : public Operator
{ // C_OP_DistanceBetweenCPsToCP
  public:
    void Declare(DeclareContext &d) override
    {
        if (Read<uint8_t>(payload, 0x20))
            d.notes.push_back(
                "Remap Distance Between Two Control Points to CP: line of sight traced against ground plane only");
    }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapDistanceCPsToCPPayload>(payload);
        const Vec3 A = ctx.cps[p.startControlPoint].position;
        Vec3 B = ctx.cps[p.endControlPoint].position;
        float d = Length(Sub(A, B));
        if (p.lineOfSight)
        {
            if (p.maxTraceLength != -1 && p.maxTraceLength < d)
                B = Add(A, Mul(Normalize(B, {0, 0, 0}), p.maxTraceLength)); // native bug kept: normalizes B, not B-A
            const float frac = TraceGroundPlane(A, B, ctx.env.groundHeight);
            if (frac != 1)
                d *= frac * p.losFailureScale; // collision group / mask not modelled
        }
        const float out = p.inMin == p.inMax
                              ? (d - p.inMax < 0 ? p.outMin : p.outMax)
                              : p.outMin + (p.outMax - p.outMin) * Clamp01((d - p.inMin) / (p.inMax - p.inMin));
        const int32_t cp = std::clamp(p.outControlPoint, 0, 63);
        Vec3 P = ctx.cps[cp].position;
        P[size_t(std::clamp(p.outField, 0, 2))] = out;
        if (Finite(P))
            ctx.cps.SetPosition(cp, P, ctx.dt);
    }
};

// ---------------------------------------------------------------- Rotation Basic (1-byte empty payload)
struct RotationBasicPayload
{
    uint8_t pad = 0;
};
static_assert(sizeof(RotationBasicPayload) == 1);
class RotationBasic final : public Operator
{ // C_OP_SpinUpdate
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        auto &s = ctx.particles; // particles+0x60 taken as the frame dt (same field as the other +0x60 readers)
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float elapsed = std::min(ctx.dt, ctx.now - s.F(CreationTime, i));
            s.F(Roll, i) += elapsed * strength * s.F(RollSpeed, i);
        }
    }
};

// ---------------------------------------------------------------- Set Position Between Two Control Points (40 bytes)
struct SetPositionBetweenPayload
{
    float inMin = 0, inMax = 1, outMin = 0, outMax = 1;
    int32_t inputField = 3, startControlPoint = 0, endControlPoint = 1;
    Vec3 deltaScale{1, 1, 1};
};
static_assert(sizeof(SetPositionBetweenPayload) == 40);
class SetPositionBetweenTwoControlPoints final : public Operator
{ // C_OP_PositionBetweenCPs
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetPositionBetweenPayload>(payload);
        if (!ScalarField(p.inputField))
            return;
        const Vec3 S = ctx.cps[p.startControlPoint].position, E = ctx.cps[p.endControlPoint].position;
        const Vec3 D = Sub(E, S);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float v = s.F(uint32_t(p.inputField), i);
            const float f = p.inMin == p.inMax
                                ? (v - p.inMax < 0 ? p.outMin : p.outMax)
                                : p.outMin + Clamp01((v - p.inMin) / (p.inMax - p.inMin)) * (p.outMax - p.outMin);
            auto &x = s.V(XYZ, i);
            for (size_t a = 0; a < 3; ++a)
                x[a] = S[a] + D[a] * f * p.deltaScale[a]; // prev XYZ untouched
        }
    }
};

// ---------------------------------------------------------------- Color Light from Control Point (216 bytes)
#pragma pack(push, 1)
struct ColorLightEntry
{
    int32_t controlPoint = 0;
    Vec3 offset{};
    uint8_t spot = 0;
    uint8_t color[4]{255, 255, 255, 255};
    uint8_t dynamic = 0, pad[2]{};
    Vec3 spotDirection{};
    float fiftyDistance = 100, zeroDistance = 200, spotInner = 30, spotOuter = 45;
};
struct ColorLightPayload
{
    ColorLightEntry lights[4]{};
    float colorBias = 0;
    uint8_t clampLower = 0, clampUpper = 0, useNormal = 0, halfLambert = 0;
};
#pragma pack(pop)
static_assert(sizeof(ColorLightEntry) == 0x34);
static_assert(sizeof(ColorLightPayload) == 216);
// Inverse-quadratic monotonic fit: a*x^2+b*x+c through 3 points sorted by x;
// the mid value is displaced toward the chord until the fit is monotonic.
inline bool SolveInverseQuadraticMonotonic(float x1, float y1, float x2, float y2, float x3, float y3, float &a,
                                           float &b, float &c)
{
    if (x2 < x1)
    {
        std::swap(x1, x2);
        std::swap(y1, y2);
    }
    if (x3 < x2)
    {
        std::swap(x2, x3);
        std::swap(y2, y3);
    }
    if (x2 < x1)
    {
        std::swap(x1, x2);
        std::swap(y1, y2);
    }
    const float det = (x1 - x2) * (x1 - x3) * (x2 - x3);
    if (det == 0)
        return false;
    for (float blend = 0;;)
    {
        const float m = (((x2 - x1) * (y3 - y1)) / (x3 - x1) + y1) * blend + (1.f - blend) * y2;
        a = ((m - y1) * x3 + (y1 - y3) * x2 + (y3 - m) * x1) / det;
        b = ((y1 - m) * x3 * x3 + (m - y3) * x1 * x1 + x2 * x2 * (y3 - y1)) / det;
        c = ((y1 * x3 - x1 * y3) * x2 * x2 + x1 * x3 * (x3 - x1) * m + (x1 * x1 * y3 - x3 * x3 * y1) * x2) / det;
        if (y2 <= y1 || y3 <= y2)
        {
            if (y1 <= y2 || y2 <= y3)
                return true;
            if (a <= 0 && !(0 < b))
                return true;
        }
        else if (0 <= a && !(b < 0))
            return true;
        blend += .05f;
        if (blend > 1.f)
            return true; // unverified: step value
    }
}
class ColorLightFromControlPoint final : public Operator
{
    struct Desc
    {
        Vec3 color{}, offset{};
        float a0 = 0, a1 = 0, a2 = 0;
        int32_t cp = 0;
    };
    std::array<Desc, 4> d_{};
    ColorLightPayload p_{};
    bool loaded_ = false;
    void Load()
    { // postload: LightDesc per light
        if (loaded_)
            return;
        loaded_ = true;
        p_ = ReadPayload<ColorLightPayload>(payload);
        for (size_t k = 0; k < 4; ++k)
        {
            const auto &L = p_.lights[k];
            auto &d = d_[k];
            d.cp = L.controlPoint;
            d.offset = L.offset;
            for (size_t c = 0; c < 3; ++c)
                d.color[c] = std::sqrt(float(L.color[c]) / 255.f);
            // SetupNewStyleAttenuation: fit through (0,1),(fifty,y2),(zero,y3), scaled to kFifty at fifty.
            // unverified: y2 (assumed 1), y3 and kFifty assumed; values 2, 100,
            // 2 used.
            const float fifty = L.fiftyDistance;
            float zero = L.zeroDistance;
            if (zero < fifty)
                zero = fifty + fifty;
            float a = 0, b = 1, c = 0;
            SolveInverseQuadraticMonotonic(0, 1.f, fifty, 2.f, zero, 100.f, a, b, c);
            const float den = (a * fifty + b) * fifty + c;
            const float sc = den != 0 ? 2.f / den : 0.f;
            d.a2 = a * sc;
            d.a1 = b * sc;
            d.a0 = c * sc;
        }
    }

  public:
    void Declare(DeclareContext &dc) override
    {
        const auto p = ReadPayload<ColorLightPayload>(payload);
        bool spot = false;
        for (const auto &L : p.lights)
            spot |= L.spot != 0;
        if (spot)
            dc.notes.push_back("Color Light from Control Point: spot lights lit as point lights");
        if (p.useNormal)
            dc.notes.push_back("Color Light from Control Point: normal-based lambert term approximated");
    }
    void Operate(SimContext &ctx, float) override
    {
        Load();
        std::array<Vec3, 4> lp;
        for (size_t k = 0; k < 4; ++k)
            lp[k] = Add(ctx.cps[d_[k].cp].position, d_[k].offset);
        // dynamic: desc.color = mgr->GetDynamicLightColor(pos) per frame (host lighting hook); attenuation unchanged.
        for (size_t k = 0; k < 4; ++k)
            if (p_.lights[k].dynamic)
                d_[k].color = ctx.env.LightingAt(lp[k]);
        const Vec3 normalOrigin = ctx.cps[d_[0].cp].position;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 pos = s.V(XYZ, i);
            auto &tint = s.V(Tint, i);
            Vec3 acc = Mul(tint, p_.colorBias);
            const Vec3 n = p_.useNormal ? Normalize(Sub(pos, normalOrigin), {0, 0, 0}) : Vec3{};
            for (size_t k = 0; k < 4; ++k)
            { // AddLight: rcp(a0 + a1*d + a2*d^2), d^2 floored at 1; range cut off (range unset)
                // unverified: spot cone (type 3) not applied; spot lights evaluated as point lights.
                const Vec3 to = Sub(lp[k], pos);
                const float d2 = std::max(1.f, Dot(to, to));
                float inten = Rcp(d_[k].a0 + d_[k].a1 * std::sqrt(d2) + d_[k].a2 * d2);
                if (p_.useNormal)
                {
                    const float dot = Dot(n, Mul(to, 1.f / std::sqrt(d2)));
                    inten *= p_.halfLambert ? (dot * .5f + .5f) * (dot * .5f + .5f) : std::max(dot, 0.f);
                } // unverified: AddLightWithNormal
                if (std::isfinite(inten))
                    acc = Add(acc, Mul(d_[k].color, inten));
            }
            for (size_t c = 0; c < 3; ++c)
            {
                float v = std::max(acc[c], p_.clampLower ? tint[c] : 0.f);
                v = std::min(v, p_.clampUpper ? tint[c] : 1.f);
                acc[c] = v;
            }
            tint = acc;
        }
    }
};

// ---------------------------------------------------------------- Noise Vector (48 bytes)
struct NoiseVectorPayload
{
    float scale[4]{.1f, .1f, .1f, .1f};
    int32_t field = 6;
    Vec3 outMin{0, 0, 0}, outMax{1, 1, 1};
    uint8_t additive = 0, pad[3]{};
};
static_assert(sizeof(NoiseVectorPayload) == 48);
class NoiseVector final : public Operator
{ // Operate; shared noise core
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<NoiseVectorPayload>(payload);
        if (!VectorField(p.field))
            return;
        Vec3 half, mid;
        for (size_t a = 0; a < 3; ++a)
        {
            half[a] = (p.outMax[a] - p.outMin[a]) * .5f;
            mid[a] = p.outMin[a] + half[a];
        } // factor taken as 0.5
        // Sample offsets, applied cumulatively: the same constants
        // Initial Velocity Noise uses (legacy EfctVelocityNoise offsets).
        constexpr Vec3 o1{100000.5f, 300000.25f, 9000001.f}, o2{110000.25f, 310000.75f, 9100000.f};
        auto &s = ctx.particles;
        const uint32_t f = uint32_t(p.field);
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float sc = p.scale[i & 3u];
            const Vec3 &x = s.V(XYZ, i); // fltx4 scale: lane i of each 4-block
            const Vec3 q0{x[0] * sc, x[1] * sc, x[2] * sc};
            const Vec3 q1{q0[0] + o1[0], q0[1] + o1[1], q0[2] + o1[2]};
            const Vec3 q2{q1[0] + o2[0], q1[1] + o2[1], q1[2] + o2[2]};
            const Vec3 v{Noise3(q0) * half[0] + mid[0], Noise3(q1) * half[1] + mid[1], Noise3(q2) * half[2] + mid[2]};
            auto &out = s.V(f, i);
            if (p.additive)
                out = Add(out, Mul(v, ctx.dt));
            else
                out = v;
        }
    }
};

// ---------------------------------------------------------------- Remap CP Velocity to Vector (16 bytes)
struct RemapCPVelocityToVectorPayload
{
    int32_t field = 21, controlPoint = 0;
    uint8_t normalize = 0, pad[3]{};
    float scale = 1;
};
static_assert(sizeof(RemapCPVelocityToVectorPayload) == 16);
class RemapCPVelocityToVector final : public Operator
{ // C_OP_RemapCPVelocityToVector
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<RemapCPVelocityToVectorPayload>(payload);
        if (!VectorField(p.field))
            return;
        // Native: (pos - prevPos) / (normalize ? max(|pos-prevPos|,eps) : dt_hist), zero when dt_hist (coll+0x6c) == 0.
        Vec3 v{};
        const float dtHist = ctx.cps.frameDt;
        if (dtHist != 0)
        {
            const Vec3 d = ctx.cps.FrameDelta(p.controlPoint);
            v = Mul(d, 1.f / (p.normalize ? std::max(Length(d), 1e-6f) : dtHist));
        } // unverified: eps value
        v = Mul(v, p.scale);
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
            s.V(uint32_t(p.field), i) = v;
    }
};

// ---------------------------------------------------------------- Remap Speed to Scalar (operators, 24 bytes)
struct RemapSpeedToScalarPayload
{
    float inMin = 0, inMax = 1;
    int32_t field = 3;
    float outMin = 0, outMax = 1;
    uint8_t scaleInitial = 0, scaleCurrent = 0, pad[2]{};
};
static_assert(sizeof(RemapSpeedToScalarPayload) == 24);
class RemapSpeedToScalar final : public Operator
{ // C_OP_RemapSpeed (factory)
  public:
    void Operate(SimContext &ctx, float strength) override
    {
        auto p = ReadPayload<RemapSpeedToScalarPayload>(payload);
        p.inMin = std::max(p.inMin, .001f);
        p.inMax = std::max(p.inMax, .001f);
        if (!ScalarField(p.field))
            return;
        float oMin = p.outMin, oMax = p.outMax;
        if (p.field == int32_t(Alpha) || p.field == int32_t(Alpha2))
        {
            oMin = Clamp01(oMin);
            oMax = Clamp01(oMax);
        }
        const float inv = ctx.invPrevDt;
        auto &s = ctx.particles;
        const uint32_t f = uint32_t(p.field); // coll+0x68
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float speed = Length(Sub(s.V(XYZ, i), s.V(PrevXYZ, i))) * inv;
            const float t =
                p.inMax == p.inMin
                    ? (speed > p.inMin ? 1.f : 0.f)
                    : Clamp01((speed - p.inMin) / (p.inMax - p.inMin)); // unverified: FLT_MAX-denominator step edge
            float v = oMin + t * (oMax - oMin);
            if (p.scaleInitial)
                v *= s.InitF(f, i);
            if (p.scaleCurrent)
                v = std::clamp(v * s.F(f, i), -33554432.f,
                               33554432.f); // unverified: global clamp vectors 0x165788BE0/BF0
            const float cur = s.F(f, i);
            s.F(f, i) = cur + (v - cur) * strength;
        }
    }
};

// ---------------------------------------------------------------- Set Control Point Positions (88 bytes)
struct SetCPPositionsPayload
{
    struct Slot
    {
        int32_t controlPoint, parent;
        Vec3 location;
    };
    Slot slots[4]{{1, 0, {128, 0, 0}}, {2, 0, {0, 128, 0}}, {3, 0, {-128, 0, 0}}, {4, 0, {0, -128, 0}}};
    uint8_t worldSpace = 0, pad[3]{};
    int32_t offsetControlPoint = 0;
};
static_assert(sizeof(SetCPPositionsPayload) == 88);
class SetControlPointPositions final : public Operator
{ // C_OP_SetControlPointPositions
  public:
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<SetCPPositionsPayload>(payload);
        const Frame M = p.worldSpace ? Frame{} : Frame::Of(ctx.cps[std::clamp(p.offsetControlPoint, 0, 63)]);
        for (const auto &slot : p.slots)
        {
            const int32_t cp = std::clamp(slot.controlPoint, -1, 63);
            if (cp < 0)
                continue;
            const Vec3 pos = M.Transform(slot.location);
            if (!Finite(pos))
                continue;
            ctx.cps.SetPosition(cp, pos, ctx.dt);
            ctx.cps.SetParent(cp, std::clamp(slot.parent, 0, 63));
        }
    }
};

inline void Register(Registry &r)
{
    r.Add<CullRandom>(Group::Operator, "Cull Random");
    r.Add<LifespanMinimumVelocityDecay>(Group::Operator, "Lifespan Minimum Velocity Decay");
    r.Add<NormalLockToControlPoint>(Group::Operator, "Normal Lock to Control Point");
    r.Add<RemapControlPointToScalar>(Group::Operator, "Remap Control Point to Scalar");
    r.Add<RemapVelocityToVector>(Group::Operator, "Remap Velocity to Vector");
    r.Add<SetControlPointRotation>(Group::Operator, "Set Control Point Rotation");
    r.Add<AlphaFadeInSimple>(Group::Operator, "Alpha Fade In Simple");
    r.Add<GraphScalar>(Group::Operator, "Graph Scalar");
    r.Add<MovementLockToControlPoint>(Group::Operator, "Movement Lock to Control Point");
    r.Add<OscillateVector>(Group::Operator, "Oscillate Vector");
    r.Add<RemapDistanceBetweenTwoControlPointsToCP>(Group::Operator, "Remap Distance Between Two Control Points to CP");
    r.Add<RotationBasic>(Group::Operator, "Rotation Basic");
    r.Add<SetPositionBetweenTwoControlPoints>(Group::Operator, "Set Position Between Two Control Points");
    r.Add<ColorLightFromControlPoint>(Group::Operator, "Color Light from Control Point");
    r.Add<LifespanMinimumRadiusDecay>(Group::Operator, "Lifespan Minimum Radius Decay");
    r.Add<NoiseVector>(Group::Operator, "Noise Vector");
    r.Add<RemapCPVelocityToVector>(Group::Operator, "Remap CP Velocity to Vector");
    r.Add<RemapSpeedToScalar>(Group::Operator, "Remap Speed to Scalar");
    r.Add<SetControlPointPositions>(Group::Operator, "Set Control Point Positions");
}
}
