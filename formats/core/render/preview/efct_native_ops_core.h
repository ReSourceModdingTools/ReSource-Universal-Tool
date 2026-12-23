// Native EFCT runtime reference operators (prove the API end to end).
// Layouts/semantics: scratchpad efct/results/<Name>.json (native-derived).
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
namespace EfctNative::OpsCore
{

// ---- emit_instantaneously (emitters, 48-byte payload) ----
struct EmitInstantaneouslyPayload
{
    float startTime = 0, startTimeMax = -1;
    int32_t numMin = -1, num = 100, maxPerFrame = -1, scaleCP = -1, scaleField = 0;
    uint8_t initWithCurrentTime = 0, pad[3]{};
    float distancePerParticle = 0;
    int32_t distanceMinCount = 0, distanceCPA = 0, distanceCPB = 0;
};
static_assert(sizeof(EmitInstantaneouslyPayload) == 48);
class EmitInstantaneously final : public Operator
{
    EmitInstantaneouslyPayload p{};
    int32_t remaining = 0, base = 0;
    bool resolved = false, active = false;
    float restartTime = 0, delay = 0;
    bool loaded = false;
    void Load(const SimContext &ctx)
    { // native postload
        if (loaded)
            return;
        loaded = true;
        p = ReadPayload<EmitInstantaneouslyPayload>(payload, EmitInstantaneouslyPayload{});
        if (p.numMin >= 0 && p.num < p.numMin)
            std::swap(p.numMin, p.num);
        if (p.maxPerFrame < 0)
            p.maxPerFrame = int32_t(std::min<uint32_t>(5000, ctx.particles.Capacity()));
        p.scaleField = std::clamp(p.scaleField, 0, 2);
        p.scaleCP = std::clamp(p.scaleCP, -1, int32_t(ControlPointCount) - 1);
    }
    void Recompute(SimContext &ctx)
    {
        base = p.numMin < 0 ? p.num : p.numMin + int32_t(float(p.num - p.numMin + 1) * ctx.random.Next());
        remaining = base;
        resolved = false;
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
        Recompute(ctx);
        restartTime = 0;
        NewDelay(ctx);
        active = true;
    }
    bool EmitterControl(SimContext &ctx, EmitterEvent e, bool) override
    {
        Load(ctx);
        if (e == EmitterEvent::Stop)
            active = false;
        else if (e == EmitterEvent::Start)
        {
            Recompute(ctx);
            active = true;
        }
        else
        {
            Recompute(ctx);
            restartTime = ctx.now;
            NewDelay(ctx);
            active = true;
        }
        return false;
    }
    bool MayCreateMoreParticles(const SimContext &) const override { return active && (!resolved || remaining > 0); }
    uint32_t Emit(SimContext &ctx, float) override
    {
        if (!active || restartTime + delay > ctx.now)
            return 0;
        if (!resolved)
        {
            int32_t count = base;
            if (p.scaleCP >= 0)
                count = int32_t(float(count) * ctx.cps[p.scaleCP].position[size_t(p.scaleField)]);
            remaining = std::max(count, 0);
            resolved = true;
        }
        const int32_t n = std::min(remaining, p.maxPerFrame);
        if (n <= 0)
            return 0;
        remaining -= n;
        uint32_t added = 0;
        ctx.Spawn(uint32_t(n), p.initWithCurrentTime ? ctx.now : restartTime + delay, &added);
        return added;
    }
};

// ---- Lifetime Random (initializers, 12-byte payload) ----
struct LifetimeRandomPayload
{
    float minimum = 0, maximum = 0, exponent = 1;
};
static_assert(sizeof(LifetimeRandomPayload) == 12);
class LifetimeRandom final : public Operator
{
  public:
    uint32_t WriteMask() const override { return AttrBit(Lifetime); }
    void InitNewParticles(SimContext &ctx, uint32_t first, uint32_t count, float strength) override
    {
        const auto p = ReadPayload<LifetimeRandomPayload>(payload, LifetimeRandomPayload{});
        const float lo = p.minimum * strength, hi = p.maximum * strength;
        for (uint32_t i = first; i < first + count; ++i)
        {
            float r = ctx.random.Next();
            if (p.exponent != 1.f)
                r = std::pow(r, p.exponent);
            ctx.particles.F(Lifetime, i) = lo + (hi - lo) * r;
        }
    }
};

// ---- Movement Basic (operators, 20-byte payload) ----
struct MovementBasicPayload
{
    Vec3 gravity{};
    float drag = 0;
    int32_t constraintPasses = 3;
};
static_assert(sizeof(MovementBasicPayload) == 20);
class MovementBasic final : public Operator
{
    std::vector<Vec3> accel;

  public:
    uint32_t WriteMask() const override { return AttrBit(XYZ) | AttrBit(PrevXYZ); }
    void Operate(SimContext &ctx, float) override
    {
        const auto p = ReadPayload<MovementBasicPayload>(payload, MovementBasicPayload{});
        auto &s = ctx.particles;
        const uint32_t n = s.Count();
        const float dt = ctx.dt;
        if (n == 0 || dt <= 0)
            return;
        // Decay helper arguments are unverified; pow(1-drag, dt*30)
        // is the results JSON's stated assumption. Base clamped at 0 to avoid NaN for drag>1.
        const float decay = std::pow(std::max(0.f, 1.f - std::max(0.f, p.drag)), dt * 30.f);
        const float adj = decay * dt * (ctx.prevDt > 0 ? 1.f / ctx.prevDt : 1.f / dt);
        accel.assign(n, p.gravity);
        ctx.system.ApplyForces(accel);
        auto clamp = [](float v) {
            return std::isfinite(v) ? std::clamp(v, -1e6f, 1e6f) : 0.f;
        };
        for (uint32_t i = 0; i < n; ++i)
        {
            auto &xyz = s.V(XYZ, i);
            auto &prev = s.V(PrevXYZ, i);
            Vec3 next;
            for (size_t a = 0; a < 3; ++a)
            {
                const float vel = clamp(xyz[a] - prev[a]);
                next[a] = xyz[a] + vel * adj + clamp(accel[i][a]) * dt * dt;
            }
            prev = xyz;
            xyz = next;
        }
        ctx.system.ApplyConstraints(uint32_t(std::max(0, p.constraintPasses)));
    }
};

inline void Register(Registry &r)
{
    r.Add<EmitInstantaneously>(Group::Emitter, "emit_instantaneously");
    r.Add<LifetimeRandom>(Group::Initializer, "Lifetime Random");
    r.Add<MovementBasic>(Group::Operator, "Movement Basic");
}
}
