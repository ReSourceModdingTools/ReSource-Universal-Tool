// Native EFCT operators: family EmitForce (emitters, forces, constraints).
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
// emit_instantaneously lives in efct_native_ops_core.h.
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <foundation/core/render/preview/efct_native_noise.h>
#include <bit>
#include <cfloat>
#include <climits>
namespace EfctNative::OpsEmitForce
{

// ------------------------------------------------------------------ helpers ---
inline constexpr float kEps = FLT_EPSILON; // 1.19e-7
inline int32_t ClampCP(int32_t cp)
{
    return std::clamp<int32_t>(cp, -1, int32_t(ControlPointCount) - 1);
}
inline size_t ClampField(int32_t f)
{
    return size_t(std::clamp<int32_t>(f, 0, 2));
}
// Native sys+0x1E8 "highest used CP" (max over operators' CP masks and assigned CPs).
inline float HighestUsedCP(const SimContext &ctx)
{
    return float(ctx.highestControlPoint);
}
// Twist/constraint offsets: x*right(+0x30) + y*forward(+0x18) + z*up(+0x24).
inline Vec3 TransformAxisAA8BC0(const ControlPoint &cp, const Vec3 &v)
{
    return Add(Add(Mul(cp.right, v[0]), Mul(cp.forward, v[1])), Mul(cp.up, v[2]));
}
// Native fixed-point power: exponent quantized to quarter steps int(e*4)/4 (negative -> reciprocal).
inline float PowQuarter(float base, int32_t quarters)
{
    return std::pow(base, float(quarters) * .25f);
}
// Spaces creation times of n new particles evenly over (from,to]: from+step*(k+1), clamped to 'to'.
inline void SpaceCreationTimes(SimContext &ctx, uint32_t first, uint32_t n, float from, float to)
{
    if (n == 0)
        return;
    const float step = (to - from) / float(n);
    for (uint32_t k = 0; k < n; ++k)
        ctx.particles.F(CreationTime, first + k) = std::min(from + step * float(k + 1), to);
}

// ============================================================== emitters ===

// ---- emit_continuously (32-byte payload) ----
struct EmitContinuouslyPayload
{
    float startTime = 0, rate = 100, duration = 0, cpScale = 0;
    uint8_t useParent = 0, pad0[3]{};
    int32_t scaleCP = -1, scaleField = 0;
    uint8_t killedParent = 0, pad1[3]{};
};
static_assert(sizeof(EmitContinuouslyPayload) == 32);
class EmitContinuously final : public Operator
{
    EmitContinuouslyPayload p{};
    bool loaded = false;
    float accum = 0, emitted = 0, baseTime = 0;
    bool active = true;
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitContinuouslyPayload>(payload);
        p.rate = std::max(p.rate, 0.f);
        p.duration = std::max(p.duration, 0.f);
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    uint64_t ControlPointMask() const override
    {
        const auto q = ReadPayload<EmitContinuouslyPayload>(payload);
        return q.scaleCP >= 0 ? uint64_t(1) << ClampCP(q.scaleCP) : 0u;
    }
    void Declare(DeclareContext &d) override
    {
        Load();
        if (p.killedParent)
            d.notes.push_back(
                "emit_continuously: killed-parent emission runs in the normal pass (no killed-parent pass)");
    }
    void Start(SimContext &) override
    {
        Load();
        accum = 0;
        emitted = 0;
        baseTime = 0;
        active = true;
    }
    // Stop and Start act when
    // !infiniteOnly || duration==0; Start then tail-calls slot 0x140 at the system time.
    // Restart (finite only) rebases without re-activating.
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool infiniteOnly) override
    {
        Load();
        const bool applies = !infiniteOnly || p.duration == 0;
        if (e == EmitterEvent::Stop)
        {
            if (applies)
                active = false;
        }
        else if (e == EmitterEvent::Start)
        {
            if (applies)
            {
                active = true;
                return true;
            }
        }
        else if (p.duration != 0)
        {
            accum = 0;
            emitted = 0;
            baseTime = ctx.now;
        }
        return false;
    }
    // Native slot 0x140: owed emission for the time skipped since `time`, capped
    // at 4 s, then the system is resimulated over that window.
    std::optional<float> SkipToTime(SimContext &ctx, float time, float strength) override
    {
        Load();
        const float t0 = p.startTime + baseTime;
        if (!(t0 < time) || p.killedParent)
            return std::nullopt;
        float rate = p.rate * strength;
        if (p.scaleCP >= 0)
            rate *= std::max(0.f, ctx.cps[ClampCP(p.scaleCP)].position[ClampField(p.scaleField)]);
        const float s = HighestUsedCP(ctx) * p.cpScale;
        if (s != 0)
            rate *= s; // no use-parent term in this slot
        const float now = ctx.now, skipped = now - time;
        const float from = p.duration != 0 ? (t0 <= skipped ? skipped : t0) : skipped;
        const float window = std::min(now - from, 4.f);
        accum = window * rate;
        emitted = 0;
        return now - window;
    }
    bool MayCreateMoreParticles(const SimContext &ctx) const override
    {
        return active && !p.killedParent && p.rate > 0 &&
               (p.duration == 0 || ctx.now <= p.startTime + baseTime + p.duration);
    }
    uint32_t Emit(SimContext &ctx, float strength) override
    {
        Load();
        const float now = ctx.now, t0 = p.startTime + baseTime;
        if (now < t0 || !active)
            return 0;
        float from = now - ctx.dt, to = now, nf = 0;
        if (p.duration != 0 && t0 + p.duration < from)
            return 0;
        if (!p.killedParent)
        {
            float rate = p.rate * strength;
            if (p.scaleCP >= 0)
                rate *= std::max(0.f, ctx.cps[ClampCP(p.scaleCP)].position[ClampField(p.scaleField)]);
            float s = HighestUsedCP(ctx) * p.cpScale;
            if (p.useParent)
            {
                const ParticleStore *parent = ctx.system.ParentParticles();
                s = parent ? float(parent->Count()) * p.cpScale : p.cpScale;
            }
            if (s != 0 || p.useParent)
                rate *= s;
            if (rate == 0 || p.rate <= 0)
                return 0;
            if (p.duration != 0)
            {
                from = std::max(from, t0);
                to = std::min(now, t0 + p.duration);
            }
            nf = rate * (to - from);
        }
        else
        {
            // Killed-parent mode: emits the parent's killed count. The preview has no separate
            // killed-parent pass, so this runs in the normal emit pass.
            const ParticleStore *killed = ctx.system.ParentKilled();
            nf = killed ? float(killed->Count()) : 0.f;
            from = to = p.duration != 0 ? std::min(now, t0 + p.duration) : now;
        }
        accum += nf;
        const float nfloor = std::floor(accum) - emitted;
        if (!(nfloor >= 1.f))
            return 0;
        const uint32_t n = uint32_t(std::min(nfloor, float(INT_MAX)));
        emitted += float(n);
        uint32_t added = 0;
        const uint32_t first = ctx.Spawn(n, to, &added);
        SpaceCreationTimes(ctx, first, added, from, to);
        return added;
    }
};

// ---- emit_instantaneously_by_distance (48-byte payload) ----
struct EmitByDistancePayload
{
    float startTime = 0, startTimeMax = -1;
    int32_t numMin = 0, num = 0, maxPerFrame = -1, scaleCP = -1, scaleField = 0;
    uint8_t useCurrentTime = 0, pad[3]{};
    float spacing = 100;
    int32_t minCount = 2, cpA = 0, cpB = 1;
};
static_assert(sizeof(EmitByDistancePayload) == 48);
class EmitInstantaneouslyByDistance final : public Operator
{
    EmitByDistancePayload p{};
    bool loaded = false;
    int32_t remaining = 2;
    bool computed = false, active = true;
    float startTime = 0, delay = 0;
    void Load(const SimContext &ctx)
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitByDistancePayload>(payload);
        if (p.num < p.numMin)
            std::swap(p.numMin, p.num);
        if (p.maxPerFrame < 0)
            p.maxPerFrame = int32_t(std::min<uint32_t>(5000, ctx.particles.Capacity()));
        p.scaleField = int32_t(ClampField(p.scaleField));
        p.scaleCP = ClampCP(p.scaleCP);
        p.cpA = int32_t(ControlPointTable::Clamp(p.cpA));
        p.cpB = int32_t(ControlPointTable::Clamp(p.cpB));
    }
    void NewDelay(SimContext &ctx)
    {
        delay = p.startTimeMax > 0 ? p.startTime + (p.startTimeMax - p.startTime) * ctx.random.Next() : p.startTime;
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    void Start(SimContext &ctx) override
    {
        Load(ctx);
        remaining = 2;
        computed = false;
        startTime = 0;
        active = true;
        NewDelay(ctx);
    }
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool) override
    {
        Load(ctx);
        // unverified: the infiniteOnly argument of slots 0xC8/0xD0 is taken as false.
        if (e == EmitterEvent::Stop)
            active = false;
        else if (e == EmitterEvent::Start)
        {
            computed = false;
            active = true;
        }
        else
        {
            computed = false;
            startTime = ctx.now;
            active = true;
            NewDelay(ctx);
        }
        return false;
    }
    bool MayCreateMoreParticles(const SimContext &) const override { return active && remaining > 0; }
    uint32_t Emit(SimContext &ctx, float) override
    {
        Load(ctx);
        if (!active || startTime + delay > ctx.now)
            return 0;
        if (!computed)
        {
            const float d = Length(Sub(ctx.cps[p.cpB].position, ctx.cps[p.cpA].position));
            const float q = d / p.spacing; // native: no zero guard; saturate instead of UB
            const int32_t byDistance = std::isfinite(q) && q < float(INT_MAX - 2) ? int32_t(q) + 2 : INT_MAX;
            remaining = std::max(0, std::max(p.minCount, byDistance));
            computed = true;
        }
        const int32_t n = std::min(remaining, p.maxPerFrame);
        if (n <= 0)
            return 0;
        remaining -= n;
        uint32_t added = 0;
        ctx.Spawn(uint32_t(n), p.useCurrentTime ? ctx.now : startTime + delay, &added);
        return added;
    }
};

// ---- emit_noise (36-byte payload) ----
struct EmitNoisePayload
{
    float startTime = 0, duration = 0, cpScale = 0, timeScale = .1f, timeOffset = 0;
    uint8_t absolute = 0, invert = 0, pad[2]{};
    float minimum = 0, maximum = 100, worldTimeScale = 0;
};
static_assert(sizeof(EmitNoisePayload) == 36);
class EmitNoise final : public Operator
{
    EmitNoisePayload p{};
    bool loaded = false;
    float accum = 1, emitted = 0, baseTime = 0;
    bool active = true;
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitNoisePayload>(payload);
        p.duration = std::max(p.duration, 0.f);
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    void Start(SimContext &) override
    {
        Load();
        accum = 1;
        emitted = 0;
        baseTime = 0;
        active = true;
    }
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool) override
    {
        Load();
        if (e == EmitterEvent::Stop)
        {
            if (p.duration == 0)
                active = false;
        }
        else if (e == EmitterEvent::Start)
            active = true; // slot 0x140 re-run omitted
        // unverified: the emitted counter is reset with accum (JSON lists only accum/base) to avoid a stall.
        else if (p.duration != 0)
        {
            accum = 1;
            emitted = 0;
            baseTime = ctx.now;
        }
        return false;
    }
    bool MayCreateMoreParticles(const SimContext &ctx) const override
    {
        return active && (p.duration == 0 || ctx.now - ctx.dt <= p.startTime + baseTime + p.duration);
    }
    uint32_t Emit(SimContext &ctx, float strength) override
    {
        Load();
        const float now = ctx.now, t0 = p.startTime + baseTime;
        const float k = p.absolute ? 1.f : .5f;
        const float coord = float(ctx.worldTime) * p.worldTimeScale +
                            (p.timeOffset + now) * p.timeScale; // world time: engine clock
        float n = EfctNative::Noise::ScalarNoise({coord, coord, coord});
        if (p.absolute)
            n = std::abs(n);
        if (p.invert)
            n = 1.f - n;
        const float range = p.maximum - p.minimum;
        float rate = std::clamp(range * k * n + ((1.f - k) * range + p.minimum), 0.f, 2147483648.f) * strength;
        const float cpk = HighestUsedCP(ctx) * p.cpScale;
        if (cpk != 0)
            rate *= cpk;
        if (rate == 0 || !active || t0 > now)
            return 0;
        if (p.duration != 0 && !(now - ctx.dt <= t0 + p.duration))
            return 0;
        const float from = std::max(t0, now - ctx.dt), to = p.duration != 0 ? std::min(t0 + p.duration, now) : now;
        accum += (to - from) * rate;
        const float nfloor = std::floor(accum) - emitted;
        if (!(nfloor >= 1.f))
            return 0;
        const uint32_t cnt = uint32_t(std::min(nfloor, float(INT_MAX)));
        emitted += float(cnt);
        uint32_t added = 0;
        const uint32_t first = ctx.Spawn(cnt, to, &added);
        SpaceCreationTimes(ctx, first, added, from, to);
        return added;
    }
};

// ---- emit_over_distance (24-byte payload) ----
struct EmitOverDistancePayload
{
    float distance = 100, startTime = 0;
    int32_t cp = 0, scaleCP = -1, scaleField = 0;
    float baseSpeed = 0;
};
static_assert(sizeof(EmitOverDistancePayload) == 24);
class EmitOverDistance final : public Operator
{
    EmitOverDistancePayload p{};
    bool loaded = false;
    Vec3 lastPos{};
    float step = 100, remainder = 0, startTime = 0;
    bool active = true, hasLast = false;
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitOverDistancePayload>(payload);
        p.distance = std::clamp(std::isfinite(p.distance) ? p.distance : FLT_MAX, .01f, FLT_MAX);
        p.cp = ClampCP(p.cp);
        p.scaleCP = ClampCP(p.scaleCP);
        p.scaleField = int32_t(ClampField(p.scaleField));
        p.baseSpeed = std::clamp(p.baseSpeed, 0.f, FLT_MAX);
    }
    void Resume(SimContext &ctx)
    {
        active = true;
        remainder = 0;
        if (p.cp >= 0)
        {
            lastPos = ctx.cps[p.cp].position;
            hasLast = true;
        }
        else
            hasLast = false;
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    void Start(SimContext &) override
    {
        Load();
        step = p.distance;
        remainder = 0;
        startTime = 0;
        active = true;
        hasLast = false;
    }
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool) override
    {
        Load();
        if (e == EmitterEvent::Stop)
        {
            active = false;
            remainder = 0;
        }
        else if (e == EmitterEvent::Start)
            Resume(ctx);
        else
        {
            startTime = ctx.now;
            Resume(ctx);
        }
        return false;
    }
    bool MayCreateMoreParticles(const SimContext &) const override { return active; }
    uint32_t Emit(SimContext &ctx, float) override
    {
        Load();
        const float now = ctx.now, prev = now - ctx.dt;
        if (!active || now < startTime + p.startTime)
            return 0;
        float s = p.distance;
        if (p.scaleCP >= 0)
            s = ctx.cps[p.scaleCP].position[size_t(p.scaleField)] * p.distance;
        s = std::max(s, 1.f);
        step = s;
        float moved = 0;
        if (p.cp >= 0)
        {
            const Vec3 pos = ctx.cps[p.cp].position;
            if (hasLast)
                moved = Length(Sub(pos, lastPos));
            hasLast = true;
            lastPos = pos;
        }
        else
            hasLast = false;
        const float total = ctx.dt * p.baseSpeed + moved + remainder;
        const float q = total / s;
        const int32_t n = q < float(INT_MAX) ? int32_t(q) : INT_MAX;
        const int32_t room = int32_t(ctx.particles.Capacity()) - int32_t(ctx.particles.Count());
        const int32_t skip = std::max(n - room, 0), emit = n - skip;
        uint32_t added = 0;
        if (emit > 0)
        {
            const uint32_t first = ctx.Spawn(uint32_t(emit), now, &added);
            for (uint32_t k = 0; k < added; ++k)
            {
                const float d = float(int32_t(k) + 1 + skip) * s;
                float ct;
                if (total == remainder)
                    ct = d - total >= 0 ? now : prev;
                else
                    ct = prev + (d - remainder) * ctx.dt / (total - remainder);
                ctx.particles.F(CreationTime, first + k) = ct;
            }
        }
        remainder = n == 0 ? total : (room <= 0 ? s : std::fmod(total, s));
        return added;
    }
};

// ---- emit_to_maintain_count (16-byte payload) ----
struct EmitMaintainPayload
{
    float startTime = 0;
    int32_t count = 100, cp = -1, field = 0;
};
static_assert(sizeof(EmitMaintainPayload) == 16);
class EmitToMaintainCount final : public Operator
{
    EmitMaintainPayload p{};
    bool loaded = false;
    int32_t count = 100;
    float startTime = 0;
    bool active = true;
    void Load()
    {
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitMaintainPayload>(payload);
        p.field = int32_t(ClampField(p.field));
        p.cp = ClampCP(p.cp);
    }

  public:
    uint32_t WriteMask() const override { return AttrBit(CreationTime); }
    void Start(SimContext &) override
    {
        Load();
        count = p.count;
        startTime = 0;
        active = true;
    }
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool) override
    {
        Load();
        if (e == EmitterEvent::Stop)
            active = false;
        else if (e == EmitterEvent::Start)
            active = true;
        else
        {
            startTime = ctx.now;
            active = true;
        }
        return false;
    }
    bool MayCreateMoreParticles(const SimContext &) const override { return active; }
    uint32_t Emit(SimContext &ctx, float) override
    {
        Load();
        const float now = ctx.now, ts = startTime + p.startTime;
        if (!active || ts > now)
            return 0;
        int32_t n = p.count;
        if (p.cp >= 0)
        {
            const float v = float(p.count) * ctx.cps[p.cp].position[size_t(p.field)];
            n = std::isfinite(v) && std::abs(v) < float(INT_MAX) ? int32_t(v) : (v > 0 ? INT_MAX : 0);
        }
        n = std::max(n, 0);
        count = n;
        const int32_t alive = int32_t(ctx.particles.Count());
        if (alive >= n)
            return 0;
        const int32_t add = std::min(n - alive, int32_t(ctx.particles.Capacity()) - alive);
        if (add <= 0)
            return 0;
        const float t0 = std::max(now - ctx.dt, ts), step = (now - t0) / float(add);
        uint32_t added = 0;
        const uint32_t first = ctx.Spawn(uint32_t(add), now, &added);
        // unverified: k is taken 0-based as written in the results semantics (min(t0+k*dt, now)).
        for (uint32_t k = 0; k < added; ++k)
            ctx.particles.F(CreationTime, first + k) = std::min(t0 + float(k) * step, now);
        return added;
    }
};

// ================================================================= forces ===

// ---- Force_based_on_distance_from_plane (52-byte payload) ----
struct ForcePlanePayload
{
    float minDist = 0;
    Vec3 forceMin{};
    float maxDist = 1;
    Vec3 forceMax{};
    Vec3 normal{0, 0, 1};
    int32_t cp = 0;
    float exponent = 1;
};
static_assert(sizeof(ForcePlanePayload) == 52);
class ForceBasedOnDistanceFromPlane final : public Operator
{
  public:
    // Native slot 0xE8 does not use the strength argument (results JSON).
    void ApplyForce(SimContext &ctx, std::span<Vec3> accel, float) override
    {
        const auto p = ReadPayload<ForcePlanePayload>(payload);
        const Vec3 origin = ctx.cps[p.cp].position;
        const float range = p.maxDist - p.minDist, inv = range != 0 ? 1.f / range : 0.f;
        const int32_t q = std::isfinite(p.exponent) ? int32_t(std::clamp(p.exponent * 4.f, -1e6f, 1e6f)) : 4;
        const Vec3 delta = Sub(p.forceMax, p.forceMin);
        for (size_t i = 0; i < accel.size(); ++i)
        {
            const float d = Dot(Sub(ctx.particles.V(XYZ, uint32_t(i)), origin), p.normal);
            const float t = PowQuarter(std::clamp((d - p.minDist) * inv, 0.f, 1.f), q);
            accel[i] = Add(accel[i], Add(p.forceMin, Mul(delta, t)));
        }
    }
};

// ---- Pull_towards_control_point (12-byte payload) ----
struct PullPayload
{
    float amount = 100, falloff = 2;
    int32_t cp = 0;
};
static_assert(sizeof(PullPayload) == 12);
class PullTowardsControlPoint final : public Operator
{
  public:
    void ApplyForce(SimContext &ctx, std::span<Vec3> accel, float strength) override
    {
        auto p = ReadPayload<PullPayload>(payload);
        p.falloff = std::clamp(std::isfinite(p.falloff) ? p.falloff : 0.f, 0.f, 4.f);
        const float F = -(p.amount * strength);
        const int32_t q = int32_t(p.falloff * -4.f);
        const Vec3 c = ctx.cps[p.cp].position;
        for (size_t i = 0; i < accel.size(); ++i)
        {
            const Vec3 ofs = Sub(ctx.particles.V(XYZ, uint32_t(i)), c);
            const float len = std::min(Length(ofs), 100000.f);
            if (!(len > kEps))
                continue;
            const float s = (F / len) * PowQuarter(len, q);
            accel[i] = Add(accel[i], Mul(ofs, s));
        }
    }
};

// ---- random_force (24-byte payload) ----
struct RandomForcePayload
{
    Vec3 minForce{}, maxForce{};
};
static_assert(sizeof(RandomForcePayload) == 24);
class RandomForce final : public Operator
{
    uint32_t state = 1;
    // Native uses a per-thread lagged-Fibonacci generator (not the collection stream);
    // the preview uses a private xorshift so the collection stream stays untouched.
    float Next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return float(state >> 8) * (1.f / 16777216.f);
    }

  public:
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back("random_force: private generator replaces native per-thread RNG");
    }
    void Start(SimContext &ctx) override
    {
        state = 0x9E3779B9u ^ (ctx.element.index * 0x85EBCA6Bu) ^ (ordinal * 0xC2B2AE35u) ^ ctx.system.InstanceIndex();
        if (!state)
            state = 1;
    }
    void ApplyForce(SimContext &, std::span<Vec3> accel, float strength) override
    {
        const auto p = ReadPayload<RandomForcePayload>(payload);
        const Vec3 lo = Mul(p.minForce, strength), span = Sub(Mul(p.maxForce, strength), lo);
        for (auto &a : accel)
            for (size_t axis = 0; axis < 3; ++axis)
                a[axis] += lo[axis] + span[axis] * Next();
    }
};

// ---- time_varying_force (40-byte payload) ----
struct TimeVaryingPayload
{
    float startTime = 0;
    Vec3 startForce{};
    float endTime = 1;
    Vec3 endForce{};
    uint8_t localSpace = 0, pad[3]{};
    int32_t localCP = 0;
};
static_assert(sizeof(TimeVaryingPayload) == 40);
class TimeVaryingForce final : public Operator
{
  public:
    void ApplyForce(SimContext &ctx, std::span<Vec3> accel, float strength) override
    {
        const auto p = ReadPayload<TimeVaryingPayload>(payload);
        Vec3 f0 = p.startForce, f1 = p.endForce;
        // unverified: rotation taken as the CP basis in the runtime's Source convention.
        if (p.localSpace)
        {
            const auto &cp = ctx.cps[p.localCP];
            f0 = cp.Direction(f0);
            f1 = cp.Direction(f1);
        }
        f0 = Mul(f0, strength);
        f1 = Mul(f1, strength);
        const Vec3 df = Sub(f1, f0);
        const float inv = 1.f / std::max(p.endTime - p.startTime, .01f);
        for (size_t i = 0; i < accel.size(); ++i)
        {
            const float age = ctx.now - ctx.particles.F(CreationTime, uint32_t(i));
            const float t = std::clamp((age - p.startTime) * inv, 0.f, 1.f);
            accel[i] = Add(accel[i], Add(f0, Mul(df, t)));
        }
    }
};

// ---- turbulent_force (64-byte payload) ----
struct TurbulentPayload
{
    float scale[4]{1, 0, 0, 0};
    Vec3 amount[4]{{1, 1, 1}, {.5f, .5f, .5f}, {.25f, .25f, .25f}, {.125f, .125f, .125f}};
};
static_assert(sizeof(TurbulentPayload) == 64);
class TurbulentForce final : public Operator
{
  public:
    // unverified: whether the caller scales by operator strength; native slot 0xE8 does not (results JSON).
    void ApplyForce(SimContext &ctx, std::span<Vec3> accel, float) override
    {
        const auto p = ReadPayload<TurbulentPayload>(payload);
        for (size_t i = 0; i < accel.size(); ++i)
        {
            const Vec3 &pos = ctx.particles.V(XYZ, uint32_t(i));
            for (size_t o = 0; o < 4; ++o)
            {
                const Vec3 n = EfctNative::Noise::VectorNoise(Mul(pos, p.scale[o]));
                for (size_t a = 0; a < 3; ++a)
                    accel[i][a] += n[a] * p.amount[o][a];
            }
        }
    }
};

// ---- twist_around_axis (20-byte payload) ----
struct TwistPayload
{
    float amount = 0;
    Vec3 axis{0, 0, 1};
    uint8_t localSpace = 0, pad[3]{};
};
static_assert(sizeof(TwistPayload) == 20);
class TwistAroundAxis final : public Operator
{
  public:
    void ApplyForce(SimContext &ctx, std::span<Vec3> accel, float strength) override
    {
        const auto p = ReadPayload<TwistPayload>(payload);
        const auto &cp0 = ctx.cps[0];
        const Vec3 a = Normalize(p.localSpace ? TransformAxisAA8BC0(cp0, p.axis) : p.axis, {0, 0, 0});
        const float k = p.amount * strength;
        for (size_t i = 0; i < accel.size(); ++i)
        {
            const Vec3 o = Sub(ctx.particles.V(XYZ, uint32_t(i)), cp0.position);
            if (Dot(o, o) <= kEps)
                continue;
            const Vec3 n = Normalize(o);
            const Vec3 n1 = Sub(n, Mul(n, Dot(a, n))); // scales n, not the axis, as the game does
            if (Dot(n1, n1) <= kEps)
                continue;
            accel[i] = Add(accel[i], Mul(Cross(Normalize(n1), a), k));
        }
    }
};

// ============================================================ constraints ===

// ---- Constrain_distance_to_control_point (28-byte payload) ----
struct ConstrainDistancePayload
{
    float minDist = 0, maxDist = 100;
    int32_t cp = 0;
    Vec3 offset{};
    uint8_t globalCenter = 0, pad[3]{};
};
static_assert(sizeof(ConstrainDistancePayload) == 28);
class ConstrainDistanceToControlPoint final : public Operator
{
  public:
    bool ApplyConstraint(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<ConstrainDistancePayload>(payload);
        const auto &cp = ctx.cps[p.cp];
        const Vec3 center = p.globalCenter ? p.offset : Add(cp.position, TransformAxisAA8BC0(cp, p.offset));
        const float mn2 = p.minDist * p.minDist, mx2 = p.maxDist * p.maxDist;
        bool changed = false;
        auto &s = ctx.particles;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 d = Sub(s.V(XYZ, i), center);
            const float d2 = Dot(d, d);
            if (!(d2 > 0))
                continue;
            float r;
            if (d2 < mn2)
                r = p.minDist;
            else if (d2 > mx2)
                r = p.maxDist;
            else
                continue;
            s.V(XYZ, i) = Add(center, Mul(d, r / std::sqrt(d2)));
            changed = true;
        }
        return changed;
    }
};

// ---- Constrain_distance_to_path_between_two_control_points (40-byte payload) ----
struct ConstrainPathPayload
{
    float minDist = 0, max0 = 100, maxMid = -1, max1 = -1, travelTime = 1;
    int32_t startCP = 0, endCP = 1, bulgeControl = 0;
    float bulge = 0, midPoint = .5f;
};
static_assert(sizeof(ConstrainPathPayload) == 40);
class ConstrainDistanceToPath final : public Operator
{
    static Vec3 Bezier(const Vec3 &a, const Vec3 &b, const Vec3 &c, float t)
    {
        const Vec3 ab = Add(a, Mul(Sub(b, a), t)), bc = Add(b, Mul(Sub(c, b), t));
        return Add(ab, Mul(Sub(bc, ab), t));
    }
    static float Bezier(float a, float b, float c, float t)
    {
        const float ab = a + (b - a) * t, bc = b + (c - b) * t;
        return ab + (bc - ab) * t;
    }

  public:
    bool ApplyConstraint(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<ConstrainPathPayload>(payload);
        // CalculatePathValues
        const Vec3 start = ctx.cps[p.startCP].position, end = ctx.cps[p.endCP].position;
        Vec3 mid = Add(start, Mul(Sub(end, start), p.midPoint));
        if (p.bulge != 0)
        {
            if (p.bulgeControl == 0)
            {
                // unverified: random table indices (collection seed + axis) for the per-axis bulge.
                for (size_t a = 0; a < 3; ++a)
                    mid[a] += (RandomStream::At(ctx.random.seed + uint32_t(a)) * 2.f - 1.f) * p.bulge;
            }
            else
            {
                const Vec3 fwd = ctx.cps[p.bulgeControl == 1 ? p.startCP : p.endCP].forward;
                const Vec3 path = Sub(end, start);
                const float len = Length(path);
                const Vec3 dir = Normalize(path, {0, 0, 0});
                mid = Add(mid, Mul(fwd, len * p.bulge * (1.f - std::abs(Dot(dir, fwd)))));
            }
        }
        const float r0 = p.max0, rm = p.maxMid < 0 ? r0 : p.maxMid, r1 = p.max1 < 0 ? rm : p.max1;
        const bool constant = (p.maxMid < 0 || p.maxMid == r0) && (p.max1 < 0 || p.max1 == r0);
        const float rAll = std::max({r0, rm, r1}), rAll2 = rAll * rAll, mn2 = p.minDist * p.minDist,
                    invTravel = 1.f / std::max(p.travelTime, .001f);
        auto &s = ctx.particles;
        const uint32_t n = s.Count();
        bool changed = false;
        for (uint32_t b = 0; b < n; b += 4)
        { // native 4-lane blocks: one outlier forces rAll for the whole block
            const uint32_t e = std::min(n, b + 4);
            float t[4]{}, d2[4]{};
            Vec3 P[4]{}, d[4]{};
            bool any = false;
            for (uint32_t i = b; i < e; ++i)
            {
                const uint32_t l = i - b;
                t[l] = std::min(1.f, (ctx.now - s.F(CreationTime, i)) * invTravel);
                P[l] = Bezier(start, mid, end, t[l]);
                d[l] = Sub(s.V(XYZ, i), P[l]);
                d2[l] = Dot(d[l], d[l]);
                any |= d2[l] > rAll2;
            }
            for (uint32_t i = b; i < e; ++i)
            {
                const uint32_t l = i - b;
                float r = rAll;
                if (!constant && !any)
                    r = Bezier(r0, rm, r1, t[l]);
                const bool outer = d2[l] > r * r, inner = d2[l] < mn2;
                if (!(outer || inner) || !(d2[l] > kEps))
                    continue;
                s.V(XYZ, i) = Add(P[l], Mul(d[l], (inner ? p.minDist : r) / std::sqrt(d2[l])));
                changed = true;
            }
        }
        return changed;
    }
};

// ---- Constrain_particles_to_a_box (24-byte payload) ----
struct ConstrainBoxPayload
{
    Vec3 minCoords{}, maxCoords{};
};
static_assert(sizeof(ConstrainBoxPayload) == 24);
class ConstrainParticlesToABox final : public Operator
{
  public:
    bool ApplyConstraint(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<ConstrainBoxPayload>(payload);
        auto &s = ctx.particles;
        bool changed = false;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            auto &x = s.V(XYZ, i);
            for (size_t a = 0; a < 3; ++a)
            {
                const float v = std::min(std::max(x[a], p.minCoords[a]), p.maxCoords[a]);
                if (v != x[a])
                {
                    x[a] = v;
                    changed = true;
                }
            }
        }
        return changed;
    }
};

// ---- Prevent_passing_through_a_plane (32-byte payload) ----
struct PlanarPayload
{
    int32_t cp = 0;
    Vec3 point{};
    Vec3 normal{0, 0, 1};
    uint8_t globalOrigin = 0, globalNormal = 0, pad[2]{};
};
static_assert(sizeof(PlanarPayload) == 32);
class PreventPassingThroughAPlane final : public Operator
{
  public:
    bool ApplyConstraint(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<PlanarPayload>(payload);
        const auto &cp = ctx.cps[p.cp];
        Vec3 n = p.globalNormal ? p.normal : TransformAxisAA8BC0(cp, p.normal);
        const Vec3 origin = p.globalOrigin ? p.point : Add(cp.position, TransformAxisAA8BC0(cp, p.point));
        const float l2 = Dot(n, n);
        if (!(l2 > 0))
            return false;
        n = Mul(n, 1.f / std::sqrt(l2));
        auto &s = ctx.particles;
        bool changed = false;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const float d = Dot(Sub(s.V(XYZ, i), origin), n) - s.F(Radius, i);
            if (d < 0)
            {
                s.V(XYZ, i) = Sub(s.V(XYZ, i), Mul(n, d));
                changed = true;
            }
        }
        return changed;
    }
};

// ---- Collision_via_traces (188-byte payload) ----
struct CollisionPayload
{
    int32_t mode = 0;
    uint8_t forceImmediate = 0, pad0[3]{};
    float bounce = 0, slide = 0;
    uint8_t proportional = 0, pad1[3]{};
    float radiusScale = 1;
    uint8_t brushOnly = 0;
    char collisionGroup[131]{'N', 'O', 'N', 'E'};
    Vec3 cpOffset{};
    float cpTolerance = 5;
    uint8_t killOnContact = 0, pad2[3]{};
    float minSpeed = -1;
    uint8_t confirm = 0, pad3[3]{};
    float traceTolerance = 24;
};
static_assert(sizeof(CollisionPayload) == 188);
// preview world: ground plane only. Swept-sphere trace start->end against the environment ground height (normal +Z).
// Returns the hit fraction in [0,1) or a negative value for no hit. Traces that start
// inside the ground (sphere below it) are treated as no hit.
struct GroundHit
{
    float fraction = -1;
    Vec3 normal{0, 0, 1};
};
inline GroundHit TraceGround(const Vec3 &start, const Vec3 &end, float radius, float ground)
{
    GroundHit h;
    const float h0 = start[2] - ground - radius, h1 = end[2] - ground - radius;
    if (h0 >= 0 && h1 < 0)
        h.fraction = h0 / (h0 - h1);
    return h;
}
class CollisionViaTraces final : public Operator
{
  public:
    void Declare(DeclareContext &d) override
    {
        d.notes.push_back("Collision_via_traces: ground plane only, immediate traces");
    }
    bool ApplyConstraint(SimContext &ctx, float) override
    {
        auto p = ReadPayload<CollisionPayload>(payload);
        if (p.proportional)
            p.bounce = std::clamp(p.bounce, 0.f, 1.f);
        const bool bounceOrSlide = p.bounce != 0 || p.slide != 0;
        if (p.mode != 0 && !bounceOrSlide)
            return false; // slot 0x100: constraint inactive
        // Native mode 0 reads last frame's deferred trace; modes 1..3 use a CP-refreshed
        // collision cache. The preview traces prev->current immediately for every mode.
        auto &s = ctx.particles;
        const float dt = ctx.dt > 0 ? ctx.dt : float(Step);
        bool changed = false;
        for (uint32_t i = 0; i < s.Count(); ++i)
        {
            const Vec3 start = s.V(PrevXYZ, i), delta = Sub(s.V(XYZ, i), start);
            const float moved2 = Dot(delta, delta);
            const GroundHit hit = TraceGround(start, s.V(XYZ, i), s.F(Radius, i) * p.radiusScale, ctx.env.groundHeight);
            if (!(hit.fraction >= 0 && hit.fraction < 1) || moved2 == 0)
                continue;
            changed = true;
            const Vec3 &n = hit.normal;
            if (p.minSpeed > 0 && moved2 < p.minSpeed * p.minSpeed)
                s.F(Lifetime, i) = 0;
            Vec3 pos = Add(start, Mul(delta, hit.fraction)), prev = start;
            if (p.killOnContact)
                s.F(Lifetime, i) = 0;
            else if (bounceOrSlide)
            {
                const Vec3 v = Mul(delta, 1.f / dt);
                Vec3 u = v;
                if (!p.proportional)
                    u = Mul(v, 1.f / std::max(Length(v), 1e-12f));
                const Vec3 refl = Sub(u, Mul(n, 2.f * Dot(n, u))), tang = Sub(v, Mul(n, Dot(n, v)));
                // unverified: the sqrtf factor argument is unknown; taken as 1.
                const Vec3 vn = Add(Mul(refl, p.bounce), Mul(tang, p.slide));
                pos = Add(pos, Mul(vn, (1.f - hit.fraction) * dt));
                prev = Sub(pos, Mul(vn, dt));
            }
            s.V(XYZ, i) = pos;
            s.V(PrevXYZ, i) = prev;
        }
        return changed;
    }
};

inline void Register(Registry &r)
{
    r.Add<EmitContinuously>(Group::Emitter, "emit_continuously");
    r.Add<EmitInstantaneouslyByDistance>(Group::Emitter, "emit_instantaneously_by_distance");
    r.Add<EmitNoise>(Group::Emitter, "emit_noise");
    r.Add<EmitOverDistance>(Group::Emitter, "emit_over_distance");
    r.Add<EmitToMaintainCount>(Group::Emitter, "emit_to_maintain_count");
    r.Add<ForceBasedOnDistanceFromPlane>(Group::Force, "Force_based_on_distance_from_plane");
    r.Add<PullTowardsControlPoint>(Group::Force, "Pull_towards_control_point");
    r.Add<RandomForce>(Group::Force, "random_force");
    r.Add<TimeVaryingForce>(Group::Force, "time_varying_force");
    r.Add<TurbulentForce>(Group::Force, "turbulent_force");
    r.Add<TwistAroundAxis>(Group::Force, "twist_around_axis");
    r.Add<CollisionViaTraces>(Group::Constraint, "Collision_via_traces");
    r.Add<ConstrainDistanceToControlPoint>(Group::Constraint, "Constrain_distance_to_control_point");
    r.Add<ConstrainDistanceToPath>(Group::Constraint, "Constrain_distance_to_path_between_two_control_points");
    r.Add<ConstrainParticlesToABox>(Group::Constraint, "Constrain_particles_to_a_box");
    r.Add<PreventPassingThroughAPlane>(Group::Constraint, "Prevent_passing_through_a_plane");
}
}
