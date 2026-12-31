// ============================================================================
// Native EFCT runtime (data-driven): the single EFCT preview core. The retired legacy
// guarded compiler is archived under archive/legacy-efct-preview-20261212.
//
// HOW TO ADD AN OPERATOR
//  1. Pick/create a family file include/core/render/preview/efct_native_ops_<family>.h
//     with namespace EfctNative::Ops<Family> and `inline void Register(Registry& r)`.
//     Add its #include and Register call to efct_native_ops_all.h (one line each).
//  2. Payload: declare a trivially-copyable struct mirroring results/<Name>.json
//     "fields" (offsets from payload start, native defaults as member initializers,
//     static_assert(sizeof==payloadBytes)) and read it with ReadPayload<T>(payload).
//     Prefix fields (fade window, time offset/scale, strength, end cap) are already
//     parsed into Operator::prefix; never re-read them.
//  3. Derive from EfctNative::Operator and override only the hooks of your group:
//       emitters:     Start, EmitterControl, Emit(ctx,strength)->created count
//                     (create with ctx.Spawn(n,creationTime,&added)), MayCreateMoreParticles
//       initializers: InitNewParticles(ctx,first,count,strength), WriteMask()
//       operators:    Operate(ctx,strength); kill with ctx.particles.Kill(i)
//                     (removal = native swap-with-last after EACH operator)
//       forces:       ApplyForce(ctx,accel,strength) (only invoked via Movement Basic,
//                     which calls ctx.system.ApplyForces / ApplyConstraints)
//       constraints:  SetupConstraint, ApplyConstraint(ctx,strength)->changed, FinalConstraint
//       renderers:    Declare(DeclareContext&) at compile time (push LayerSpec for a
//                     sprite/trail layer that binds a material, set drawKinds), then
//                     Render(RenderContext&,strength): sprite/trail -> rc.layers[k]->particles
//                     (use Snapshot()), other kinds -> rc.extra.{ropes,models,lights,decals}.
//       any group:    EndCap(ctx), ParticleContextBytes() (per-particle bytes at
//                     ctx.particles.Context(contextOffset,i)), IgnoresStrength().
//     Register: r.Add<MyOp>(Group::Operator,"Exact Dictionary Name") — the name is
//     matched case-insensitively with '_' == ' '.
//  4. The core already applies the native shared gate (end-cap state,
//     time offset/scale, oscillation, fade window, seeded strength) once per hook call;
//     a hook only runs when strength > 0 and receives that strength.
//  Randomness: ctx.random.Next() is the collection stream (a fixed table,
//  index (seed+counter++)&0xfff). Control points: ctx.cps (64, Source orientation),
//  children inherit CPs the parent changed. Player/camera: ctx.env.player.
//  CP history: ctx.cps.PositionAtTime(cp,t) / AtTime(cp,t) (native GetControlPointAtTime).
//  Per-operator random offset: Operator::randomOffset (native col+0x708). dt: ctx.dt/prevDt/
//  invPrevDt = col+0x60/+0x64/+0x68. Children tick after their parent each step.
//  Unknown operators: kUnknownOperatorPolicy (default SimulatePartial) -> simulate,
//  report "partial" with the list; unknown renderers are never drawn.
// ============================================================================
#pragma once
#include <formats/core/render/preview/efct_native_operator.h>
#include <formats/core/render/preview/efct_native_ops_all.h>
#include <foundation/core/render/preview/efct_native_class_registry.h>
#include <foundation/core/render/preview/efct_native_support.h>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <set>
namespace EfctNative
{
enum class UnknownPolicy
{
    SimulatePartial,
    Block
};
// Single policy switch for operators without a registered implementation.
inline constexpr UnknownPolicy kUnknownOperatorPolicy = UnknownPolicy::SimulatePartial;
inline constexpr size_t NoParent = std::numeric_limits<size_t>::max();
// unverified: preview-only guards (no native equivalent): longest warm-up fast-forward, and the
// instance tree size. The engine instantiates one collection per child link with no
// count limit; the preview bounds total instances by the inspector's link budget and total
// particle storage (sum of per-element capacity clamp [1,5000]) by memory.
inline constexpr float kMaxPreviewWarmup = 3600.f;
inline constexpr size_t kMaxPreviewInstances = 65536;
inline constexpr uint64_t kMaxPreviewParticleStorage = 4000000;

struct OpDef
{
    Group group = Group::Operator;
    std::string name;
    std::vector<uint8_t> payload;
    std::vector<std::pair<uint32_t, std::string>> strings;
    Prefix prefix;
    const Factory *factory = nullptr;
    Cloner cloner = nullptr;
    uint32_t ordinal = 0;
};
struct ElementDef
{
    ElementInfo info;
    std::array<std::vector<OpDef>, 6> groups;
    Channels::Defaults defaults{};
    float warmup = 0, minStep = 0;
    bool freezeAfterWarmup = false;
    uint32_t authoredSeed = 0;
};
struct InstanceDef
{
    size_t element = 0, parent = NoParent;
    float delay = 0;
    bool endCapChild = false;
    uint32_t depth = 0;
    std::vector<size_t> children;
    std::vector<std::vector<size_t>> rendererLayers;
};
struct LayerDef
{
    size_t instance = 0;
    uint32_t renderer = 0;
    LayerSpec spec;
};
struct EvalCache;
struct Program
{
    std::string name;
    std::vector<ElementDef> elements;
    std::vector<InstanceDef> instances;
    std::vector<LayerDef> layers;
    std::vector<std::string> unsupported, undrawn, notes, info;
    uint32_t drawKinds = 0;
    // Per-evaluation work guards sized from native caps (Compile): window+warm-up steps x
    // instances (ticks) and x summed particle capacity (pool). Never reached in-window.
    uint64_t workTicks = 120000, workPool = 2000000;
    // Incremental evaluation state (live runner + checkpoints) keyed by seed/environment.
    std::shared_ptr<EvalCache> cache;
    // Records with no native class in their group (engine loader skips them silently): info only.
    size_t droppedAtLoad = 0;
    std::vector<std::string> droppedLabels;
    double duration = 10;
    bool indefinite = false;
    float windowLimit = 120, fitDistance = 64;
    bool hasPlane = false;
    std::string Status() const
    {
        std::string s;
        auto list = [&](const char *label, const std::vector<std::string> &v) {
            if (v.empty())
                return;
            std::map<std::string, size_t> n;
            for (const auto &x : v)
                ++n[x];
            if (!s.empty())
                s += "; ";
            s += label;
            bool first = true;
            for (const auto &[k, c] : n)
            {
                s += first ? " " : ", ";
                first = false;
                s += k;
                if (c > 1)
                    s += " x" + std::to_string(c);
            }
        };
        list("unsupported:", unsupported);
        list("not drawn:", undrawn);
        list("approximated:", notes);
        list("info:", info);
        return s;
    }
};
struct Admission
{
    std::shared_ptr<const Program> program;
    std::string blocker;
};

struct Frame
{
    double effectTime = 0;
    std::vector<EfctPreviewLayer::State> layers;
    EfctNativeDraw::List extra;
    size_t liveParticles = 0;
    std::vector<double> systemTimes;
};
struct EvaluateOptions
{
    Environment env;
    std::optional<double> endCapTime;
    WorkLedger *ledger = nullptr;
    // Root control points set by the host before the first step (index, value); empty = all at the origin.
    std::vector<std::pair<int32_t, ControlPoint>> controlPoints;
    // The root's first control point travels this far per second, for effects that put out particles by motion.
    Vec3 velocity{};
};

// ---------------------------------------------------------------- runtime ---
class Runner;
class System final : public SystemApi
{
  public:
    System(Runner &runner, const Program &program, size_t instance, uint32_t seed, System *parent);
    // Exact state copy bound to another runner (checkpoint/clone). Requires Copyable().
    System(Runner &runner, const System &other, System *parent);
    bool Copyable() const;
    size_t Bytes() const
    {
        return size_t(el_.info.capacity) * (size_t(AttrCount) * 2 * sizeof(Vec3) + particles_.ContextStride() + 1) * 2;
    }
    // SystemApi
    void ApplyForces(std::span<Vec3> accel) override
    {
        auto &ctx = *current_;
        for (auto &op : ops_[size_t(Group::Force)])
        {
            float s;
            if (op && Gate(*op, s))
                op->ApplyForce(ctx, accel, s);
        }
    }
    void ApplyConstraints(uint32_t passes) override
    {
        auto &list = ops_[size_t(Group::Constraint)];
        if (list.empty())
            return;
        auto &ctx = *current_;
        for (auto &op : list)
            if (op)
                op->SetupConstraint(ctx);
        std::vector<uint8_t> satisfied(list.size(), 0);
        for (uint32_t pass = 0; pass < passes; ++pass)
            for (size_t i = 0; i < list.size(); ++i)
            {
                auto &op = list[i];
                float s;
                if (!op || op->FinalConstraint() || satisfied[i] || !Gate(*op, s))
                    continue;
                satisfied[i] = 1;
                if (op->ApplyConstraint(ctx, s))
                    for (size_t j = 0; j < list.size(); ++j)
                        if (j != i)
                            satisfied[j] = 0;
            }
        for (auto &op : list)
        {
            float s;
            if (op && op->FinalConstraint() && Gate(*op, s))
                op->ApplyConstraint(ctx, s);
        }
    }
    void StopEmission(bool removeAll, bool playEndCap, bool infiniteOnly = false) override;
    void StartEmission(bool infiniteOnly = false) override;
    void Restart() override
    {
        emissionStopped_ = false;
        WithContext([&](SimContext &c) {
            for (auto &op : ops_[size_t(Group::Emitter)])
                if (op)
                    op->EmitterControl(c, EmitterEvent::Restart, false);
        });
    }
    bool EmissionStopped() const override { return emissionStopped_; }
    bool InEndCap() const override { return endCap_; }
    const ParticleStore *ParentParticles() const override { return parent_ ? &parent_->particles_ : nullptr; }
    const ParticleStore *ParentKilled() const override { return parent_ ? &parent_->killed_ : nullptr; }
    const ControlPointTable *ParentControlPoints() const override { return parent_ ? &parent_->cps_ : nullptr; }
    size_t ChildCount() const override { return children_.size(); }
    ControlPointTable &ChildControlPoints(size_t c) override
    {
        Need(c < children_.size(), "Child control point index out of range");
        return children_[c]->cps_;
    }
    uint32_t InstanceIndex() const override { return uint32_t(instance_); }
    uint32_t Depth() const override { return def_.depth; }
    // kill -> particle count 0 (no killed-parent capture),
    // restart emitters, recurse into all children. Safe inside a hook: this system reuses the
    // running context; children are never mid-tick while an ancestor's hooks run.
    // unverified: the +0xAB stop-state bookkeeping is not modelled.
    void Restart(bool killParticles) override
    {
        if (killParticles)
            particles_.Clear();
        Restart();
        for (auto *c : children_)
            c->Restart(killParticles);
    }
    int32_t ChildGroupId(size_t c) const override
    {
        return c < children_.size() ? children_[c]->el_.info.GroupId() : -1;
    }
    void RestartChild(size_t c, bool killParticles) override
    {
        Need(c < children_.size(), "Child restart index out of range");
        children_[c]->Restart(killParticles);
    }
    float ParentPrevDt() const override { return parent_ ? parent_->prevDt_ : prevDt_; }
    bool CollectionBounds(Vec3 &mn, Vec3 &mx) const override
    {
        mn = boundsMin_;
        mx = boundsMax_;
        return hasBounds_;
    }
    std::shared_ptr<void> &SharedScratch(uint32_t key) override
    {
        return parent_ ? parent_->Scratch(key) : Scratch(key);
    }
    void RegisterScratchCopy(uint32_t key, bool shared, std::shared_ptr<void> (*copy)(const void *)) override
    {
        if (shared && parent_)
            parent_->RegisterScratchCopy(key, false, copy);
        else
            scratchCopy_[key] = copy;
    }
    int32_t HighestControlPoint() const override { return std::max(highestOpCp_, cps_.HighestAssigned()); }
    // Runner interface
    void Begin(float time); // (re)start at the given local time
    void Tick(float dt);
    void Render(Frame &frame);
    bool Active() const { return active_; }
    bool Finished() const;
    float Time() const { return time_; }
    uint32_t Count() const { return particles_.Count(); }
    const ParticleStore &Particles() const { return particles_; }
    const ControlPointTable &ControlPoints() const { return cps_; }
    ControlPointTable &ControlPoints() { return cps_; }
    void AddChild(System *c) { children_.push_back(c); }
    bool Frozen() const { return frozen_; }
    // End of a runner step (after the children ran).
    void EndStep();
    // Systems that did not tick this step expose no killed-parent particles.
    void ClearKilled() { killed_.Clear(); }

  private:
    bool Gate(const Operator &op, float &strength) const
    {
        return OperatorGate(op.prefix, op.IgnoresStrength(), time_, random_.seed, endCap_, strength);
    }
    template <class F> void WithContext(F &&f)
    {
        if (current_)
        {
            f(*current_);
            return;
        }
        SimContext c = MakeContext(prevDt_);
        current_ = &c;
        f(c);
        current_ = nullptr;
    }
    SimContext MakeContext(float dt)
    {
        SimContext c{particles_, cps_, random_, *this, env_, el_.info};
        c.now = time_;
        c.dt = dt;
        c.prevDt = prevDt_;
        c.tick = tick_;
        c.idBase = seed_;
        c.idCounter = &idCounter_;
        c.invPrevDt = prevDt_ > 0 ? 1.f / prevDt_ : float(1. / Step);
        c.highestControlPoint = HighestControlPoint();
        c.worldTime = worldClock_ ? *worldClock_ : double(time_);
        c.decals = decalLog_;
        return c;
    }
    void InitRange(SimContext &ctx, uint32_t first, uint32_t count);
    void RemoveKilled()
    {
        particles_.RemoveKilled([&](uint32_t i) { killed_.AppendFrom(particles_, i); });
    }
    void EnterEndCap(bool infiniteOnly);
    // Resimulation: rewind the system clock and run the step (which
    // recurses into the children) in 0.1 s steps up to the current time.
    void Resimulate(float start);
    void SimulateTree(float dt);
    Runner &runner_;
    const Program &program_;
    size_t instance_;
    const InstanceDef &def_;
    const ElementDef &el_;
    const Environment &env_;
    System *parent_;
    std::vector<System *> children_;
    std::array<std::vector<std::unique_ptr<Operator>>, 6> ops_;
    ParticleStore particles_, killed_;
    ControlPointTable cps_;
    RandomStream random_;
    uint32_t seed_ = 0;
    uint64_t idCounter_ = 0, tick_ = 0;
    float time_ = 0, prevDt_ = float(Step);
    bool active_ = false, emissionStopped_ = false, endCap_ = false, frozen_ = false, inheritAll_ = true;
    SimContext *current_ = nullptr;
    EfctNativeDraw::DecalLog *decalLog_ = nullptr;
    const double *worldClock_ = nullptr;
    int32_t highestOpCp_ = 0;
    bool hasBounds_ = false;
    Vec3 boundsMin_{3.4028235e38f, 3.4028235e38f, 3.4028235e38f},
        boundsMax_{-3.4028235e38f, -3.4028235e38f, -3.4028235e38f};
};

class Runner
{
  public:
    Runner(const Program &program, uint32_t viewerSeed, const EvaluateOptions &options)
        : program_(program), options_(options)
    {
        if (!options.ledger)
            options_.ledger = &localLedger_;
        const auto n = program.instances.size();
        systems_.reserve(n);
        std::vector<uint32_t> seeds(n, 0), configured(n, 0);
        std::vector<uint8_t> anchored(n, 0);
        // chain[p]: the parent's sibling-iterator value (NextChildInput applied once per link,
        // in link order). Children appear in DFS index order = link order, so one running value
        // per parent gives each child its incoming seed in O(1) (large instance trees).
        std::vector<uint32_t> chain(n, 0);
        for (size_t i = 0; i < n; ++i)
        {
            const auto &inst = program.instances[i];
            const auto authored = program.elements[inst.element].authoredSeed;
            const uint32_t fallback = viewerSeed + uint32_t(i) * 0x81u;
            if (inst.parent == NoParent)
            {
                const auto b = Seed::Root(authored, viewerSeed);
                seeds[i] = b.runtime;
                configured[i] = b.configured;
                anchored[i] = b.anchored;
            }
            else
            {
                Need(inst.parent < i, "Native runtime: child instance precedes its parent");
                const uint32_t incoming = Seed::NextChildInput(chain[inst.parent]);
                chain[inst.parent] = incoming;
                const auto b = Seed::Child(authored, incoming, anchored[inst.parent] != 0, fallback);
                seeds[i] = b.runtime;
                configured[i] = b.configured;
                anchored[i] = b.anchored;
            }
            chain[i] = configured[i];
            systems_.push_back(std::make_unique<System>(
                *this, program, i, seeds[i], inst.parent == NoParent ? nullptr : systems_[inst.parent].get()));
            if (inst.parent != NoParent)
                systems_[inst.parent]->AddChild(systems_.back().get());
        }
        for (auto [index, cp] : options_.controlPoints)
        {
            cp.prevPosition = cp.position; // a new system has no motion on its first step
            systems_.front()->ControlPoints().Set(index, cp);
        }
        ticked_.assign(n, 0);
        // Native init: every non-end-cap child starts with the parent at parentTime - delay;
        // end-cap children stay parked until the parent stops with end cap.
        for (size_t i = 0; i < n; ++i)
        {
            const auto &inst = program.instances[i];
            if (inst.parent == NoParent)
                systems_[i]->Begin(0.f);
            else if (!inst.endCapChild)
                systems_[i]->Begin(-inst.delay);
        }
    }
    // Exact copy of the whole evaluation state (systems, operators, CPs and their history,
    // random streams, randomOffset, decal log, root clock, end-cap latch). Requires Copyable().
    Runner(const Runner &o)
        : program_(o.program_), options_(o.options_), localLedger_(o.localLedger_), rootTime_(o.rootTime_),
          endCapSent_(o.endCapSent_), decals_(o.decals_)
    {
        if (o.options_.ledger == &o.localLedger_)
            options_.ledger = &localLedger_;
        const auto n = o.systems_.size();
        systems_.reserve(n);
        for (size_t i = 0; i < n; ++i)
        {
            const size_t parent = program_.instances[i].parent;
            systems_.push_back(
                std::make_unique<System>(*this, *o.systems_[i], parent == NoParent ? nullptr : systems_[parent].get()));
            if (parent != NoParent)
                systems_[parent]->AddChild(systems_.back().get());
        }
        ticked_.assign(n, 0);
    }
    Runner &operator=(const Runner &) = delete;
    bool Copyable() const
    {
        for (const auto &s : systems_)
            if (!s->Copyable())
                return false;
        return true;
    }
    size_t Bytes() const
    {
        size_t b = sizeof(Runner);
        for (const auto &s : systems_)
            b += s->Bytes() + sizeof(System);
        return b;
    }
    void SetLedger(WorkLedger *ledger) { options_.ledger = ledger ? ledger : &localLedger_; }
    const Environment &Env() const { return options_.env; }
    // Live hosts (a runner stepped with wall time) move the viewer and the root control points between steps.
    void SetEnvironment(const Environment &env) { options_.env = env; }
    void SetControlPoint(int32_t index, const ControlPoint &value, float dt)
    {
        auto &cps = systems_.front()->ControlPoints();
        cps.SetPosition(index, value.position, dt);
        cps.SetOrientation(index, value.forward, value.right, value.up);
    }
    void Step(float dt)
    {
        if (options_.velocity != Vec3{})
        {
            auto &cps = systems_.front()->ControlPoints();
            auto to = cps[0].position;
            for (size_t i = 0; i < 3; ++i)
                to[i] += options_.velocity[i] * dt;
            cps.SetPosition(0, to, dt);
        }
        // Instances are in DFS order (parent index < child index), so every parent ticks before
        // its children within a step, as the engine recurses into children after the
        // parent's operators: ParentKilled() holds the particles the parent killed this step.
        auto &ticked = ticked_;
        std::fill(ticked.begin(), ticked.end(), uint8_t(0));
        for (size_t i = 0; i < systems_.size(); ++i)
        {
            auto &s = systems_[i];
            if (s->Active() && !s->Frozen())
            {
                options_.ledger->ChargeTicks(1);
                s->Tick(dt);
                options_.ledger->ChargePool(s->Count());
                ticked[i] = 1;
            }
            else
                s->ClearKilled();
        }
        for (size_t i = systems_.size(); i-- > 0;)
            if (ticked[i])
                systems_[i]->EndStep(); // children first (bounds union)
        rootTime_ += double(dt);
        if (options_.endCapTime && !endCapSent_ && rootTime_ >= *options_.endCapTime)
        {
            endCapSent_ = true;
            systems_.front()->StopEmission(false, true);
        }
    }
    bool Finished() const
    {
        for (const auto &s : systems_)
            if (s->Active() && !s->Finished())
                return false;
        return true;
    }
    void ChargeTick(uint32_t pool)
    {
        options_.ledger->ChargeTicks(1);
        options_.ledger->ChargePool(pool);
    }
    double RootTime() const { return rootTime_; }
    Frame Render()
    {
        Frame f;
        f.layers.resize(program_.layers.size());
        for (auto &s : systems_)
        {
            f.systemTimes.push_back(s->Time());
            if (s->Active())
            {
                f.liveParticles += s->Count();
                s->Render(f);
            }
        }
        f.effectTime = systems_.front()->Time();
        // World decals outlive their particles and systems (engine decal pool), oldest first.
        decals_.ForEach([&](const EfctNativeDraw::Decal &d) { f.extra.decals.push_back(d); });
        return f;
    }
    std::vector<std::unique_ptr<System>> &Systems() { return systems_; }

  private:
    const Program &program_;
    EvaluateOptions options_;
    WorkLedger localLedger_;
    std::vector<std::unique_ptr<System>> systems_;
    double rootTime_ = 0;
    bool endCapSent_ = false;
    EfctNativeDraw::DecalLog decals_;
    std::vector<uint8_t> ticked_;

  public:
    const double *RootClock() const { return &rootTime_; }
    EfctNativeDraw::DecalLog *Decals() { return &decals_; }
};

inline System::System(Runner &runner, const Program &program, size_t instance, uint32_t seed, System *parent)
    : runner_(runner), program_(program), instance_(instance), def_(program.instances[instance]),
      el_(program.elements[def_.element]), env_(runner.Env()), parent_(parent), seed_(seed)
{
    random_.seed = seed;
    worldClock_ = runner.RootClock();
    decalLog_ = runner.Decals();
    uint32_t stride = 0;
    for (size_t g = 0; g < 6; ++g)
        for (const auto &d : el_.groups[g])
        {
            std::unique_ptr<Operator> op;
            if (d.factory)
            {
                op = (*d.factory)();
                Need(bool(op), "Native operator factory returned null");
                op->group = d.group;
                op->name = d.name;
                op->payload = d.payload;
                op->strings = d.strings;
                op->prefix = d.prefix;
                op->ordinal = d.ordinal;
                op->randomOffset = 0x11u * d.ordinal;
                op->contextOffset = stride;
                stride += (op->ParticleContextBytes() + 15u) & ~15u;
                if (const uint64_t m = op->ControlPointMask())
                    highestOpCp_ = std::max(highestOpCp_, 63 - int32_t(std::countl_zero(m)));
            }
            ops_[g].push_back(std::move(op));
        }
    particles_.Reset(el_.info.capacity, el_.defaults, stride);
    killed_.Reset(el_.info.capacity, el_.defaults, stride);
}
inline System::System(Runner &runner, const System &o, System *parent)
    : runner_(runner), program_(o.program_), instance_(o.instance_), def_(o.def_), el_(o.el_), env_(runner.Env()),
      parent_(parent), particles_(o.particles_), killed_(o.killed_), cps_(o.cps_), random_(o.random_), seed_(o.seed_),
      idCounter_(o.idCounter_), tick_(o.tick_), time_(o.time_), prevDt_(o.prevDt_), active_(o.active_),
      emissionStopped_(o.emissionStopped_), endCap_(o.endCap_), frozen_(o.frozen_), inheritAll_(o.inheritAll_),
      highestOpCp_(o.highestOpCp_), hasBounds_(o.hasBounds_), boundsMin_(o.boundsMin_), boundsMax_(o.boundsMax_)
{
    worldClock_ = runner.RootClock();
    decalLog_ = runner.Decals();
    for (size_t g = 0; g < 6; ++g)
    {
        const auto &defs = el_.groups[g];
        ops_[g].reserve(o.ops_[g].size());
        for (size_t k = 0; k < o.ops_[g].size(); ++k)
        {
            const auto &src = o.ops_[g][k];
            if (!src)
            {
                ops_[g].push_back(nullptr);
                continue;
            }
            Need(k < defs.size() && defs[k].cloner, "Native runtime: operator state is not copyable");
            ops_[g].push_back(defs[k].cloner(*src));
        }
    }
    scratchCopy_ = o.scratchCopy_;
    for (const auto &[key, slot] : o.scratch_)
    {
        if (!slot)
        {
            scratch_[key];
            continue;
        }
        const auto it = o.scratchCopy_.find(key);
        Need(it != o.scratchCopy_.end() && it->second, "Native runtime: system scratch is not copyable");
        scratch_[key] = it->second(slot.get());
    }
}
inline bool System::Copyable() const
{
    for (size_t g = 0; g < 6; ++g)
        for (size_t k = 0; k < ops_[g].size(); ++k)
            if (ops_[g][k] && (k >= el_.groups[g].size() || !el_.groups[g][k].cloner))
                return false;
    for (const auto &[key, slot] : scratch_)
        if (slot)
        {
            const auto it = scratchCopy_.find(key);
            if (it == scratchCopy_.end() || !it->second)
                return false;
        }
    return true;
}
inline void System::Begin(float time)
{
    active_ = true;
    time_ = time;
    prevDt_ = float(Step);
    emissionStopped_ = false;
    inheritAll_ = true;
    if (parent_)
        cps_.InheritFrom(parent_->cps_, true);
    cps_.now = time_;
    cps_.frameDt = 0;
    SimContext c = MakeContext(prevDt_);
    current_ = &c;
    for (auto &group : ops_)
        for (auto &op : group)
            if (op)
                op->Start(c);
    current_ = nullptr;
}
inline bool System::Finished() const
{
    if (!active_)
        return true;
    if (particles_.Count())
        return false;
    if (!emissionStopped_)
    {
        SimContext c = const_cast<System *>(this)->MakeContext(prevDt_);
        for (const auto &op : ops_[size_t(Group::Emitter)])
            if (op && op->MayCreateMoreParticles(c))
                return false;
    }
    return true;
}
inline void System::InitRange(SimContext &ctx, uint32_t first, uint32_t count)
{
    uint32_t written = 0;
    for (auto &op : ops_[size_t(Group::Initializer)])
    {
        float s;
        if (!op || !Gate(*op, s))
            continue;
        op->InitNewParticles(ctx, first, count, s);
        const uint32_t m = op->WriteMask();
        written |= m;
        // PrevXYZ follows every initializer that moves XYZ without setting PrevXYZ itself.
        // unverified: no native default-copy routine isolated; requested by the init3 family.
        if ((m & AttrBit(XYZ)) && !(m & AttrBit(PrevXYZ)))
            for (uint32_t i = first; i < first + count; ++i)
                particles_.V(PrevXYZ, i) = particles_.V(XYZ, i);
    }
    if (!(written & AttrBit(PrevXYZ)))
        for (uint32_t i = first; i < first + count; ++i)
            particles_.V(PrevXYZ, i) = particles_.V(XYZ, i);
    particles_.CaptureInitial(first, count);
}
inline void System::Tick(float dt)
{
    if (parent_)
    {
        cps_.InheritFrom(parent_->cps_, inheritAll_);
        inheritAll_ = false;
    }
    killed_.Clear();
    time_ += dt;
    cps_.now = time_;
    cps_.frameDt = dt; // native col+0x6C = frame dt (CP lerp window)
    SimContext ctx = MakeContext(dt);
    current_ = &ctx;
    // col+0x708: reset per pass, +0x11 after each operator that ran.
    // unverified: def+0x208 entries flagged +0x49 (first pass) are taken to be the emitters.
    uint32_t runOffset = 0;
    if (!emissionStopped_)
        for (auto &op : ops_[size_t(Group::Emitter)])
        {
            float s;
            if (!op || !Gate(*op, s))
                continue;
            op->randomOffset = runOffset;
            const uint32_t before = particles_.Count();
            op->Emit(ctx, s);
            const uint32_t after = particles_.Count();
            if (after > before)
                InitRange(ctx, before, after - before);
            runOffset += 0x11u;
        }
    runOffset = 0;
    for (auto &op : ops_[size_t(Group::Operator)])
    {
        float s;
        if (!op || !Gate(*op, s))
            continue;
        op->randomOffset = runOffset;
        op->Operate(ctx, s);
        RemoveKilled();
        runOffset += 0x11u;
    }
    RemoveKilled();
    // Renderer per-step pass: every renderer, ungated, after the operators.
    {
        auto &renderers = ops_[size_t(Group::Renderer)];
        for (size_t r = 0; r < renderers.size(); ++r)
            if (renderers[r])
                renderers[r]->PostSimulate(ctx, {uint32_t(instance_), uint32_t(r)});
    }
    current_ = nullptr;
    prevDt_ = dt;
    ++tick_;
    // Freeze after warm-up (header 0x124): stop simulating once time >= warm-up.
    if (el_.freezeAfterWarmup && el_.warmup > 0 && time_ >= el_.warmup)
        frozen_ = true;
}
inline void System::EndStep()
{
    // Own XYZ extents (empty -> +-FLT_MAX), unioned with every child
    // that has particles; fixed-bounds elements (header 0x131) use cull CP (0x7C) + header bbox.
    // unverified: the def+0x88 velocity-extrapolated extents and the def+0x1A7 "no bounds"
    // flag are not modelled; the fixed-bounds branch ignores the script-handle (+0x1B0) test.
    const auto &h = el_.info.header;
    constexpr float Big = 3.4028235e38f;
    if (h.size() > 0x131 && h[0x131] != 0)
    {
        const int32_t cp = Read<int32_t>(h, 0x7C, 0);
        hasBounds_ = (cps_.Assigned() >> ControlPointTable::Clamp(cp)) & 1u;
        if (hasBounds_)
        {
            const Vec3 p = cps_[cp].position;
            boundsMin_ = Add(p, {Read<float>(h, 0x60), Read<float>(h, 0x64), Read<float>(h, 0x68)});
            boundsMax_ = Add(p, {Read<float>(h, 0x6C), Read<float>(h, 0x70), Read<float>(h, 0x74)});
        }
    }
    else
    {
        boundsMin_ = {Big, Big, Big};
        boundsMax_ = {-Big, -Big, -Big};
        bool any = false;
        for (uint32_t i = 0; i < particles_.Count(); ++i)
        {
            const auto &x = particles_.V(XYZ, i);
            for (size_t a = 0; a < 3; ++a)
            {
                boundsMin_[a] = std::min(boundsMin_[a], x[a]);
                boundsMax_[a] = std::max(boundsMax_[a], x[a]);
            }
            any = true;
        }
        for (auto *c : children_)
            if (c->Count() > 0)
            {
                for (size_t a = 0; a < 3; ++a)
                {
                    boundsMin_[a] = std::min(boundsMin_[a], c->boundsMin_[a]);
                    boundsMax_[a] = std::max(boundsMax_[a], c->boundsMax_[a]);
                }
                any |= c->hasBounds_;
            }
        hasBounds_ = any;
    }
    cps_.SavePrevious(); // end of the step: prev = current, frame dt = 0
}
inline void System::EnterEndCap(bool infiniteOnly)
{
    if (endCap_)
        return;
    endCap_ = true;
    WithContext([&](SimContext &c) {
        for (auto &group : ops_)
            for (auto &op : group)
                if (op)
                    op->EndCap(c);
    });
    for (size_t k = 0; k < children_.size(); ++k)
    {
        auto *child = children_[k];
        const auto &cd = program_.instances[child->instance_];
        if (cd.endCapChild)
        {
            child->Begin(time_ - cd.delay);
            child->Restart();
        }
        else
            child->StopEmission(false, true, infiniteOnly);
    }
}
inline void System::StopEmission(bool removeAll, bool playEndCap, bool infiniteOnly)
{
    emissionStopped_ = true;
    WithContext([&](SimContext &c) {
        for (auto &op : ops_[size_t(Group::Emitter)])
            if (op)
                op->EmitterControl(c, EmitterEvent::Stop, infiniteOnly);
    });
    if (removeAll)
    {
        particles_.KillAll();
        particles_.RemoveKilled();
    }
    if (playEndCap)
        EnterEndCap(infiniteOnly);
}
// Clear the stopped flag, StartEmission(infiniteOnly) on each emitter
// (which runs its slot 0x140 skip at the system time when it re-activates), then recurse
// into the non-end-cap children. The wake deadline (+0x70) has no preview counterpart.
inline void System::StartEmission(bool infiniteOnly)
{
    emissionStopped_ = false;
    for (auto &op : ops_[size_t(Group::Emitter)])
    {
        if (!op)
            continue;
        bool skip = false;
        WithContext([&](SimContext &c) { skip = op->EmitterControl(c, EmitterEvent::Start, infiniteOnly); });
        if (!skip)
            continue;
        float s = 1;
        const float strength = Gate(*op, s) ? s : 1.f;
        std::optional<float> rewind;
        WithContext([&](SimContext &c) { rewind = op->SkipToTime(c, time_, strength); });
        if (rewind)
            Resimulate(*rewind);
    }
    for (auto *child : children_)
        if (!program_.instances[child->instance_].endCapChild)
            child->StartEmission(infiniteOnly);
}
inline void System::Resimulate(float start)
{
    // start = max(time - window, time - sleep): def+0x1A0 = element header 0xF8.
    const float now = time_;
    start = std::max(start, now - Read<float>(el_.info.header, 0xF8, 0.f));
    SimContext *const outer = current_;
    current_ = nullptr;
    time_ = start;
    cps_.now = time_;
    for (float t = start; t < now; t += 0.1f)
        SimulateTree(0.1f);
    current_ = outer;
    if (outer)
    {
        outer->now = time_;
        outer->highestControlPoint = HighestControlPoint();
    }
}
inline void System::SimulateTree(float dt)
{
    if (!active_ || frozen_)
        return;
    runner_.ChargeTick(particles_.Count());
    Tick(dt);
    for (auto *c : children_)
        c->SimulateTree(dt);
    EndStep();
}
inline void System::Render(Frame &frame)
{
    auto &renderers = ops_[size_t(Group::Renderer)];
    for (size_t r = 0; r < renderers.size(); ++r)
    {
        const auto &op = renderers[r];
        float s;
        if (!op || !Gate(*op, s))
            continue;
        std::vector<EfctPreviewLayer::State *> layers;
        for (size_t g : def_.rendererLayers[r])
        {
            auto &st = frame.layers[g];
            st.effectTime = time_;
            layers.push_back(&st);
        }
        RenderContext rc{particles_,
                         cps_,
                         env_,
                         el_.info,
                         time_,
                         prevDt_,
                         uint32_t(instance_),
                         uint32_t(r),
                         std::span<EfctPreviewLayer::State *const>(layers.data(), layers.size()),
                         frame.extra};
        op->Render(rc, s);
    }
}

// ------------------------------------------------------- incremental state ---
// Evaluation is deterministic replay at fixed 1/120 s ticks from t=0. Instead of replaying
// for every call, each (program, seed, environment, end-cap time) keeps the live runner at
// its last full tick and, after a backward seek, checkpoints (exact copies of the whole
// runner: particles, CP tables + history, random streams, operator state incl. randomOffset,
// scratch, children, decal log, root clock). A call resumes from the latest state at or
// before its tick, so a forward schedule/playback costs O(total time) and any seek is
// bit-identical to replay from 0. The remainder tick runs on a throwaway copy.
struct EvalCache
{
    struct Entry
    {
        uint32_t seed = 0;
        std::vector<uint8_t> key;
        std::unique_ptr<Runner> live;
        uint64_t liveTicks = 0;
        std::map<uint64_t, std::unique_ptr<Runner>> checkpoints;
        bool checkpointing = false;
        uint64_t interval = 120, lastUse = 0;
    };
    std::mutex mutex;
    std::list<Entry> entries;
    uint64_t clock = 0;
    // unverified: preview memory policy (not native): entries per program, checkpoints per entry.
    static constexpr size_t MaxEntries = 4, MaxCheckpoints = 32, MaxBytes = size_t(256) << 20;
};
inline std::vector<uint8_t> EvalKey(const EvaluateOptions &o)
{
    std::vector<uint8_t> k;
    auto put = [&](const auto &v) {
        const auto *b = reinterpret_cast<const uint8_t *>(&v);
        k.insert(k.end(), b, b + sizeof(v));
    };
    const auto &e = o.env;
    put(e.player);
    put(e.playerForward);
    put(uint8_t(e.playerFromViewer));
    put(e.lighting);
    put(uint8_t(e.hasView));
    put(e.worldToView);
    put(e.worldToClip);
    put(e.screenWidth);
    put(e.screenHeight);
    put(e.fovDegrees);
    put(e.groundHeight);
    put(uint8_t(o.endCapTime.has_value()));
    put(o.endCapTime.value_or(0.0));
    put(o.velocity);
    for (const auto &[index, cp] : o.controlPoints)
    {
        put(index);
        put(cp.position);
        put(cp.forward);
        put(cp.right);
        put(cp.up);
        put(cp.velocity);
    }
    return k;
}
inline EvalCache::Entry &CacheEntry(EvalCache &cache, uint32_t seed, std::vector<uint8_t> key)
{
    for (auto &e : cache.entries)
        if (e.seed == seed && e.key == key)
        {
            e.lastUse = ++cache.clock;
            return e;
        }
    if (cache.entries.size() >= EvalCache::MaxEntries)
    {
        auto oldest = cache.entries.begin();
        for (auto it = cache.entries.begin(); it != cache.entries.end(); ++it)
            if (it->lastUse < oldest->lastUse)
                oldest = it;
        cache.entries.erase(oldest);
    }
    auto &e = cache.entries.emplace_back();
    e.seed = seed;
    e.key = std::move(key);
    e.lastUse = ++cache.clock;
    return e;
}
inline size_t CheckpointBytes(const EvalCache::Entry &e)
{
    size_t b = 0;
    for (const auto &[t, r] : e.checkpoints)
        b += r->Bytes();
    return b;
}
inline void AddCheckpoint(EvalCache::Entry &e, uint64_t ticks, std::unique_ptr<Runner> r)
{
    r->SetLedger(nullptr);
    e.checkpoints[ticks] = std::move(r);
    // Thin to every other interval while over the count/memory policy.
    while (!e.checkpoints.empty() &&
           (e.checkpoints.size() > EvalCache::MaxCheckpoints || CheckpointBytes(e) > EvalCache::MaxBytes))
    {
        const size_t before = e.checkpoints.size();
        e.interval *= 2;
        for (auto it = e.checkpoints.begin(); it != e.checkpoints.end();)
            if (it->first % e.interval)
                it = e.checkpoints.erase(it);
            else
                ++it;
        if (e.checkpoints.size() == before || e.interval > (uint64_t(1) << 40))
        {
            e.checkpoints.clear();
            e.checkpointing = false;
        }
    }
}
inline void SeedCache(const Program &program, std::unique_ptr<Runner> warmed, uint64_t warmTicks,
                      std::unique_ptr<Runner> last, uint64_t lastTicks)
{
    if (!program.cache)
        return;
    auto &cache = *program.cache;
    std::lock_guard lock(cache.mutex);
    auto &e = CacheEntry(cache, 0, EvalKey(EvaluateOptions{}));
    if (warmed && warmed->Bytes() <= EvalCache::MaxBytes)
    {
        warmed->SetLedger(nullptr);
        e.checkpoints[warmTicks] = std::move(warmed);
    }
    if (last && lastTicks != warmTicks && CheckpointBytes(e) + last->Bytes() <= EvalCache::MaxBytes)
    {
        last->SetLedger(nullptr);
        e.checkpoints[lastTicks] = std::move(last);
    }
}

// ----------------------------------------------------------------- compile ---
inline Admission Compile(const EfctPreviewLayer::EffectInput &input, const Registry &registry = DefaultRegistry())
{
    try
    {
        Need(!input.elements.empty() && input.elements.size() <= 1024, "Native runtime: element count outside 1..1024");
        auto program = std::make_shared<Program>();
        program->name = input.name;
        for (size_t e = 0; e < input.elements.size(); ++e)
        {
            const auto &in = input.elements[e];
            Need(in.elementHeader.size() == 0x140, "Native runtime: element header is not 0x140 bytes");
            ElementDef el;
            el.info.name = in.name;
            el.info.material = in.material;
            el.info.header = in.elementHeader;
            el.info.index = uint32_t(e);
            el.info.sequenceFrameSpans = in.sequenceFrameSpans;
            el.info.capacity = uint32_t(
                std::clamp<int64_t>(int64_t(Read<int32_t>(in.elementHeader, 0x38)), 1, 5000)); // native clamp [1,5000]
            el.defaults = Channels::NativeDefaults(in.elementHeader);
            el.warmup = Read<float>(in.elementHeader, 0x120);
            el.freezeAfterWarmup = in.elementHeader[0x124] != 0;
            el.minStep = Read<float>(in.elementHeader, 0x110);
            el.authoredSeed = Seed::Authored(in.elementHeader);
            // Warm-up (def+0x1C8 -> col+0x7C). First-step dt = max(dt, clamp(warm-time,0,warm)):
            // a negative or NaN warm-up therefore adds nothing; any positive value is simulated (spread over
            // frames at the per-frame substep cap). The preview fast-forwards it once per program+seed and
            // shares the warmed state through checkpoints (incremental evaluation).
            if (!(el.warmup > 0))
                el.warmup = 0;
            // unverified: native spreads a warm-up longer than (max substeps x step) across several frames,
            // so the first frames show a partially warmed system; the preview presents the fully warmed state.
            // unverified: preview-only guard against unbounded fast-forward cost (no native ceiling).
            if (el.warmup > kMaxPreviewWarmup)
            {
                program->notes.push_back("warm-up " + std::to_string(int64_t(el.warmup)) + " s clamped to " +
                                         std::to_string(int64_t(kMaxPreviewWarmup)) + " s");
                el.warmup = kMaxPreviewWarmup;
            }
            if (!std::isfinite(el.minStep) || el.minStep < 0 || el.minStep > .25f)
                el.minStep = 0;
            for (size_t g = 0; g < 6; ++g)
            {
                uint32_t ordinal = 0;
                for (const auto &op : in.groups[g])
                {
                    // Native drop-at-load: no class of this name in this group's list -> no instance.
                    if (!EfctNativeClassRegistry::Registered(uint8_t(g), op.name))
                    {
                        ++program->droppedAtLoad;
                        program->droppedLabels.push_back(std::string(GroupName(Group(g))) + " '" + op.name + "'");
                        continue;
                    }
                    OpDef d;
                    d.group = Group(g);
                    d.name = op.name;
                    d.payload = op.payload;
                    d.strings = op.strings;
                    d.prefix = Prefix::Parse(op.prefix, d.group);
                    d.factory = registry.Find(d.group, op.name);
                    d.cloner = registry.FindCloner(d.group, op.name);
                    d.ordinal = ordinal++;
                    if (!d.factory)
                    {
                        const std::string label = std::string(GroupName(d.group)) + " '" + op.name + "'";
                        if (d.group == Group::Renderer)
                            program->undrawn.push_back(label);
                        else
                            program->unsupported.push_back(label);
                    }
                    el.groups[g].push_back(std::move(d));
                }
            }
            program->elements.push_back(std::move(el));
        }
        // Root: the element named like the effect, else element 0.
        size_t root = 0;
        for (size_t e = 0; e < input.elements.size(); ++e)
            if (input.elements[e].name == input.name)
            {
                root = e;
                break;
            }
        std::vector<uint8_t> onPath(input.elements.size(), 0);
        uint64_t storage = 0;
        std::function<void(size_t, size_t, float, bool, uint32_t)> expand =
            [&](size_t element, size_t parent, float delay, bool endCap, uint32_t depth) {
                Need(depth <= 32, "Native runtime: child hierarchy deeper than 32");
                Need(!onPath[element], "Native runtime: child hierarchy contains a cycle");
                Need(program->instances.size() < kMaxPreviewInstances,
                     "Native runtime: instance tree exceeds the preview instance guard");
                storage += program->elements[element].info.capacity;
                Need(storage <= kMaxPreviewParticleStorage,
                     "Native runtime: instance tree exceeds the preview particle storage guard");
                const size_t index = program->instances.size();
                InstanceDef inst;
                inst.element = element;
                inst.parent = parent;
                inst.delay = delay;
                inst.endCapChild = endCap;
                inst.depth = depth;
                program->instances.push_back(std::move(inst));
                if (parent != NoParent)
                    program->instances[parent].children.push_back(index);
                onPath[element] = 1;
                for (const auto &link : input.elements[element].children)
                {
                    Need(link.index < input.elements.size() && std::isfinite(link.time) && link.time >= 0 &&
                             link.time <= 3600,
                         "Native runtime: invalid child link");
                    expand(link.index, index, link.time, (link.flags & 0xffu) != 0, depth + 1);
                } // low byte = end-cap child
                onPath[element] = 0;
            };
        expand(root, NoParent, 0.f, false, 0);
        // Renderer declarations -> material-bound layers (DFS instance order, authored renderer order).
        for (size_t i = 0; i < program->instances.size(); ++i)
        {
            auto &inst = program->instances[i];
            const auto &el = program->elements[inst.element];
            const auto &renderers = el.groups[size_t(Group::Renderer)];
            inst.rendererLayers.resize(renderers.size());
            for (size_t r = 0; r < renderers.size(); ++r)
            {
                const auto &d = renderers[r];
                if (!d.factory)
                    continue;
                auto op = (*d.factory)();
                op->group = d.group;
                op->name = d.name;
                op->payload = d.payload;
                op->strings = d.strings;
                op->prefix = d.prefix;
                op->ordinal = d.ordinal;
                DeclareContext dc{el.info};
                op->Declare(dc);
                program->drawKinds |= dc.drawKinds;
                for (auto &n : dc.notes)
                    program->notes.push_back(std::move(n));
                for (auto &spec : dc.layers)
                {
                    if (spec.name.empty())
                        spec.name = el.info.name;
                    program->hasPlane |= spec.leaf.orientation == EfctSpriteOrientation::Mode::SourceWorldXY;
                    inst.rendererLayers[r].push_back(program->layers.size());
                    program->layers.push_back({i, uint32_t(r), std::move(spec)});
                }
            }
            // Every other group: Declare collects approximation notes only (layers/draw kinds ignored).
            for (size_t g = 0; g < 6; ++g)
            {
                if (g == size_t(Group::Renderer))
                    continue;
                for (const auto &d : el.groups[g])
                {
                    if (!d.factory)
                        continue;
                    auto op = (*d.factory)();
                    Need(bool(op), "Native operator factory returned null");
                    op->group = d.group;
                    op->name = d.name;
                    op->payload = d.payload;
                    op->strings = d.strings;
                    op->prefix = d.prefix;
                    op->ordinal = d.ordinal;
                    op->randomOffset = 0x11u * d.ordinal;
                    DeclareContext dc{el.info};
                    op->Declare(dc);
                    for (auto &n : dc.notes)
                        program->notes.push_back(std::move(n));
                }
            }
        }
        if (kUnknownOperatorPolicy == UnknownPolicy::Block &&
            (!program->unsupported.empty() || !program->undrawn.empty()))
            return {{}, "Native runtime: " + program->Status()};
        // No drawable renderer: native still simulates these systems (renderers that are preview
        // no-ops, render scripts, or children/CPs drive the visible result). Simulate, report info.
        if (program->layers.empty() &&
            !(program->drawKinds & ~uint32_t(EfctNativeDraw::KindSprite | EfctNativeDraw::KindTrail)))
            program->info.push_back("nothing visible to draw");
        // Work guards from native caps: every in-window evaluation fits (particles <= capacity per
        // system per step, steps <= (window + warm-up) at 120 Hz + remainder); see WorkLedger.
        {
            uint64_t capacity = 0;
            for (const auto &inst : program->instances)
                capacity += program->elements[inst.element].info.capacity;
            const uint64_t steps =
                uint64_t(
                    std::ceil((double(program->windowLimit) + double(program->elements[root].warmup) + 30.) / Step)) +
                4;
            program->workTicks = steps * uint64_t(program->instances.size());
            program->workPool = steps * capacity;
        }
        program->cache = std::make_shared<EvalCache>();
        // Dry run (seed 0) for duration, completion and camera fit (bounds from the first 5 s). Budget exhaustion =
        // indefinite.
        {
            const float warm = program->elements[root].warmup;
            WorkLedger dryLedger;
            dryLedger.maxTicks = program->workTicks;
            dryLedger.maxPool = program->workPool;
            EvaluateOptions dryOptions;
            dryOptions.ledger = &dryLedger;
            auto dry = std::make_unique<Runner>(*program, 0, dryOptions);
            auto &runner = *dry;
            std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float maxRadius = 0;
            bool finished = false;
            double end = 0;
            const uint64_t warmTicks = uint64_t(std::floor(double(warm) / Step + 1e-9));
            const bool copyable = runner.Copyable();
            std::unique_ptr<Runner> warmed;
            uint64_t steps = 0;
            bool clean = false;
            if (copyable && warmTicks == 0)
                warmed = std::make_unique<Runner>(runner);
            try
            {
                for (uint32_t t = 1; t <= uint32_t((30. + warm) * 120.); ++t)
                {
                    runner.Step(float(Step));
                    steps = t;
                    if (copyable && t == warmTicks)
                        warmed = std::make_unique<Runner>(runner);
                    if (t % 6 == 0 && runner.RootTime() <= double(warm) + 5.)
                        for (auto &s : runner.Systems())
                        {
                            const auto &p = s->Particles();
                            for (uint32_t i = 0; i < p.Count(); ++i)
                            {
                                const auto &x = p.V(XYZ, i);
                                for (size_t a = 0; a < 3; ++a)
                                    if (std::isfinite(x[a]))
                                    {
                                        lo[a] = std::min(lo[a], x[a]);
                                        hi[a] = std::max(hi[a], x[a]);
                                    }
                                const float r = p.F(Radius, i);
                                if (std::isfinite(r))
                                    maxRadius = std::max(maxRadius, std::min(r, 1e5f));
                            }
                        }
                    if (t > 1 && runner.RootTime() > warm && runner.Finished())
                    {
                        finished = true;
                        end = runner.RootTime() - warm;
                        break;
                    }
                }
                clean = true;
            }
            catch (const std::runtime_error &e)
            {
                const std::string what = e.what();
                if (what.find("budget") == std::string::npos)
                    throw std::runtime_error("Native runtime dry run failed: " + what);
            }
            program->indefinite = !finished;
            program->duration = finished ? std::max(.1, end) : 10.;
            program->windowLimit = 120;
            float extent = 0;
            if (lo[0] <= hi[0])
                for (size_t a = 0; a < 3; ++a)
                    extent = std::max({extent, std::abs(lo[a]), std::abs(hi[a])});
            program->fitDistance = std::clamp(std::max(64.f, extent * 1.5f + maxRadius * 3.f), 64.f, 1000000.f);
            // The dry run is exactly an evaluation with seed 0 and the default environment: keep its
            // warmed state and its final state as checkpoints for that key (no second warm-up/replay).
            if (clean && copyable)
            {
                dry->SetLedger(nullptr);
                SeedCache(*program, std::move(warmed), warmTicks, std::move(dry), steps);
            }
        }
        return {program, {}};
    }
    catch (const std::exception &e)
    {
        return {{}, e.what()};
    }
}

// ---------------------------------------------------------------- evaluate ---
// Rendered state with the per-layer collection bounds the renderer contract needs.
inline Frame FinishFrame(const Program &program, Frame frame)
{
    for (size_t i = 0; i < frame.layers.size(); ++i)
        frame.layers[i].collectionBounds =
            EfctPreviewLayer::CollectionBoundsFor(frame.layers[i], program.layers[i].spec.leaf);
    return frame;
}
// Seek semantics: identical to replay from 0 at fixed 1/120 s ticks (plus one remainder
// tick); resumes from the incremental state above. Root warm-up (header 0x120)
// fast-forwards the start; the frame clock is system time. Work guards are per call.
inline Frame Evaluate(const Program &program, double time, uint32_t seed, const EvaluateOptions &options = {})
{
    Need(std::isfinite(time) && time >= 0, "Invalid native preview time");
    Need(time <= double(program.windowLimit) + 1e-6, "Native preview time exceeds the preview window");
    const auto &rootEl = program.elements[program.instances.front().element];
    const double target = time + double(rootEl.warmup);
    const uint64_t ticks = uint64_t(std::floor(target / Step + 1e-9));
    double rem = target - double(ticks) * Step;
    const bool tail = rem >= LeastStep;
    if (tail && rootEl.minStep > 0 && rem < rootEl.minStep)
        rem = rootEl.minStep; // header 0x110 minimum step
    WorkLedger ledger;
    ledger.maxTicks = program.workTicks;
    ledger.maxPool = program.workPool;
    auto finish = [&](Frame frame) {
        return FinishFrame(program, std::move(frame));
    };
    auto replay = [&] {
        WorkLedger own;
        own.maxTicks = program.workTicks;
        own.maxPool = program.workPool;
        EvaluateOptions o = options;
        if (!o.ledger)
            o.ledger = &own;
        Runner runner(program, seed, o);
        for (uint64_t t = 0; t < ticks; ++t)
            runner.Step(float(Step));
        if (tail)
            runner.Step(float(rem));
        return finish(runner.Render());
    };
    // A caller ledger (shared accounting) or a lighting callback cannot be keyed: plain replay.
    if (!program.cache || options.ledger || options.env.lightAt)
        return replay();
    auto &cache = *program.cache;
    std::lock_guard lock(cache.mutex);
    auto &e = CacheEntry(cache, seed, EvalKey(options));
    if (e.live && e.liveTicks > ticks)
    {
        e.checkpointing = true;
        e.live.reset();
        e.liveTicks = 0;
    } // backward seek: start keeping checkpoints
    {
        auto it = e.checkpoints.upper_bound(ticks);
        if (it != e.checkpoints.begin())
        {
            --it;
            if (!e.live || it->first > e.liveTicks)
            {
                e.live = std::make_unique<Runner>(*it->second);
                e.liveTicks = it->first;
            }
        }
    }
    if (!e.live)
    {
        EvaluateOptions o = options;
        o.ledger = nullptr;
        e.live = std::make_unique<Runner>(program, seed, o);
        e.liveTicks = 0;
    }
    try
    {
        auto &live = *e.live;
        const bool copyable = live.Copyable();
        live.SetLedger(&ledger);
        while (e.liveTicks < ticks)
        {
            live.Step(float(Step));
            ++e.liveTicks;
            if (e.checkpointing && copyable && e.liveTicks % e.interval == 0)
                AddCheckpoint(e, e.liveTicks, std::make_unique<Runner>(live));
        }
        live.SetLedger(nullptr);
        if (!tail)
            return finish(live.Render());
        if (!copyable)
        {
            e.live.reset();
            e.liveTicks = 0;
            return replay();
        }
        Runner last(live);
        last.SetLedger(&ledger);
        last.Step(float(rem));
        return finish(last.Render());
    }
    catch (...)
    {
        e.live.reset();
        e.liveTicks = 0;
        throw;
    }
}
inline bool LayerIsTrail(const Program &p, size_t layer)
{
    return p.layers.at(layer).spec.trail;
}
}
