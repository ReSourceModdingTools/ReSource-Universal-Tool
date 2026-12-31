// Native EFCT runtime: operator interface, common prefix, contexts and registry.
// See the API block at the top of efct_native_runtime.h.
#pragma once
#include <formats/core/render/preview/efct_native_store.h>
#include <foundation/core/render/preview/efct_native_draw.h>
#include <formats/core/render/preview/efct_preview_layer.h>
#include <cctype>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
namespace EfctNative
{
inline constexpr double Step = 1. / 120.;
// A shorter rest of a step is rounding of the clock, not time: velocities and trails divide by the step.
inline constexpr double LeastStep = 1e-5;
// Authored group order in EFCT2 element records (element+0x140 + g*16).
enum class Group : uint8_t
{
    Initializer = 0,
    Operator = 1,
    Renderer = 2,
    Emitter = 3,
    Force = 4,
    Constraint = 5
};
inline constexpr std::array<const char *, 6> GroupNames = {"initializer", "operator", "renderer",
                                                           "emitter",     "force",    "constraint"};
inline const char *GroupName(Group g)
{
    return GroupNames[size_t(g)];
}

template <class T> inline T Read(std::span<const uint8_t> bytes, size_t at, T fallback = T{})
{
    if (at > bytes.size() || sizeof(T) > bytes.size() - at)
        return fallback;
    T v;
    std::memcpy(&v, bytes.data() + at, sizeof(T));
    return v;
}
// Copies a payload into a trivially-copyable struct laid out from results/<Name>.json.
// Shorter payloads keep the struct's defaults for the missing tail.
template <class T> inline T ReadPayload(std::span<const uint8_t> payload, T defaults = T{})
{
    static_assert(std::is_trivially_copyable_v<T>);
    std::memcpy(&defaults, payload.data(), std::min(sizeof(T), payload.size()));
    return defaults;
}

// Common operator prefix (record bytes before the payload).
struct Prefix
{
    float fadeInStart = 0, fadeInEnd = 0, fadeOutStart = 0, fadeOutEnd = 0, fadeOscillate = 0;
    uint32_t timeOffsetSeed = 0;
    float timeOffsetMin = 0, timeOffsetMax = 0;
    uint32_t timeScaleSeed = 0;
    float timeScaleMin = 1, timeScaleMax = 1;
    uint32_t strengthSeed = 0;
    float strengthMin = 1, strengthMax = 1;
    int32_t endCapState = -1;        // -1 always, 0 only outside end cap, 1 only inside end cap
    bool runForKilledParent = false; // initializers: prefix+0x60
    std::vector<uint8_t> bytes;      // full prefix (renderers carry render-common fields at +0x60..+0x9F)
    // Layout: results/_container.json recordPrefixFields (record 0x20..0x5F ->
    // instance 0x08..0x47). Payload offset: 0x60 ops/emitters/forces/constraints,
    // 0x70 initializers, 0xA0 renderers (render-common visibility block at 0x60).
    static Prefix Parse(std::span<const uint8_t> b, Group g)
    {
        Prefix p;
        p.bytes.assign(b.begin(), b.end());
        p.fadeInStart = Read<float>(b, 0x20);
        p.fadeInEnd = Read<float>(b, 0x24);
        p.fadeOutStart = Read<float>(b, 0x28);
        p.fadeOutEnd = Read<float>(b, 0x2c);
        p.fadeOscillate = Read<float>(b, 0x30);
        p.timeOffsetSeed = Read<uint32_t>(b, 0x34);
        p.timeOffsetMin = Read<float>(b, 0x38);
        p.timeOffsetMax = Read<float>(b, 0x3c);
        p.timeScaleSeed = Read<uint32_t>(b, 0x40);
        p.timeScaleMin = Read<float>(b, 0x44, 1.f);
        p.timeScaleMax = Read<float>(b, 0x48, 1.f);
        p.strengthSeed = Read<uint32_t>(b, 0x4c);
        p.strengthMin = Read<float>(b, 0x50, 1.f);
        p.strengthMax = Read<float>(b, 0x54, 1.f);
        p.endCapState = Read<int32_t>(b, 0x58, -1);
        p.runForKilledParent = g == Group::Initializer && Read<uint8_t>(b, 0x60) != 0;
        for (float v : {p.fadeInStart, p.fadeInEnd, p.fadeOutStart, p.fadeOutEnd, p.fadeOscillate, p.timeOffsetMin,
                        p.timeOffsetMax, p.timeScaleMin, p.timeScaleMax, p.strengthMin, p.strengthMax})
            Need(std::isfinite(v), "Nonfinite operator prefix field");
        return p;
    }
    // Native inst+0x48 "all default" flag: no fade window, oscillation, seeded
    // time offset/scale/strength or end-cap restriction -> strength 1 without gating.
    // Record payload offset (record header u16 +8). The container parser (modules/ReIgnite/efct.cpp)
    // already slices prefix = record[0, payloadOffset) and payload = record[payloadOffset,
    // payloadOffset+payloadBytes) from that header field, never from the group, so an
    // initializer-list record with an operator class (0x60 prefix) is sliced correctly.
    uint32_t PayloadOffset() const { return uint32_t(bytes.size()); }
    bool FastPath() const
    {
        return fadeInStart == 0 && fadeInEnd == 0 && fadeOutStart == 0 && fadeOutEnd == 0 && fadeOscillate == 0 &&
               timeOffsetSeed == 0 && timeScaleSeed == 0 && strengthSeed == 0 && endCapState == -1;
    }
};
// FadeInOut: window clamped monotonic; 0 before fade-in
// start and after a positive fade-out end; linear ramps in between, capped at 1.
inline float NativeFadeInOut(float inStart, float inEnd, float outStart, float outEnd, float t)
{
    if (t < inStart)
        return 0.f;
    if (0.f < outEnd && outEnd < t)
        return 0.f;
    if (inEnd <= inStart)
        inEnd = inStart;
    if (outStart <= inEnd)
        outStart = inEnd;
    if (outEnd <= outStart)
        outEnd = outStart;
    float s = 1.f;
    if (t < inEnd && inStart < inEnd)
    {
        const float f = (t - inStart) / (inEnd - inStart) + 0.f;
        if (f <= 1.f)
            s = f;
    }
    if (outStart < t && outStart < outEnd)
    {
        const float f = (t - outEnd) / (outStart - outEnd) + 0.f;
        if (f <= s)
            s = f;
    }
    return s;
}
// Shared operator gate.
// Returns whether the operator runs and its strength.
//  collectionTime = col+0x50; randomBase = col+0x704 (the collection random seed;
//  identity of +0x704 with RandomStream::seed is assumed); inEndCap = col+0xAE.
// Not modelled: the context-flag argument (vtbl+0xA8; the runtime always uses
// context 0, i.e. the normal pass). Constants: one scale factor is taken as 1.0;
// time-scale floor value unverified, taken as 1e-6.
inline bool OperatorGate(const Prefix &p, bool ignoresStrength, float collectionTime, uint32_t randomBase,
                         bool inEndCap, float &strength)
{
    strength = 0.f;
    if (p.FastPath() || ignoresStrength)
    {
        strength = 1.f;
        return true;
    } // inst+0x48 / defVtbl+0x30
    if (!(p.endCapState == -1 || inEndCap == (p.endCapState == 1)))
        return false;
    auto rnd = [&](uint32_t seed) {
        return RandomStream::At(randomBase + seed);
    };
    float t = collectionTime;
    if (p.timeOffsetSeed != 0)
    {
        const float v = (p.timeOffsetMax - p.timeOffsetMin) * rnd(p.timeOffsetSeed) + p.timeOffsetMin + collectionTime;
        t = 0.f <= v ? v : 0.f;
    }
    if (p.timeScaleSeed != 0 && p.fadeInStart < t)
    {
        float scale = (p.timeScaleMax - p.timeScaleMin) * rnd(p.timeScaleSeed) + p.timeScaleMin;
        if (!(1e-6f <= scale))
            scale = 1e-6f;
        t = (t - p.fadeInStart) * (1.f / scale) + p.fadeInStart;
    }
    if (0.f < p.fadeOscillate)
        t = std::fmod((1.f / p.fadeOscillate) * collectionTime, 1.f); // uses raw collection time
    float s = NativeFadeInOut(p.fadeInStart, p.fadeInEnd, p.fadeOutStart, p.fadeOutEnd, t);
    if (p.strengthSeed != 0)
    {
        const float k = ((p.strengthMax - p.strengthMin) * rnd(p.strengthSeed) + p.strengthMin) * s;
        s = s * (0.f <= k ? k : 0.f);
    } // s*max(0,lerp*s) form; unverified
    if (!(s > 0.f))
        return false;
    strength = s;
    return true;
}

// Preview "player": the viewer camera when the host supplies one, else a fixed offset.
struct Environment
{
    Vec3 player{-200, 0, 64}, playerForward{1, 0, 0};
    bool playerFromViewer = false;
    std::array<float, 3> lighting{1, 1, 1};
    // World height of the ground plane every trace operator collides with (a very low value = no ground).
    float groundHeight = 0;
    // ---- view (Remap World CP to Screen CP etc.); filled by the host from the scene view ----
    // worldToClip: native view vfunc+0xE8 world->clip matrix, row-major, clip = M * (p,1).
    // screenWidth/Height: native view vfunc+0xE0. hasView=false -> fields are defaults.
    bool hasView = false;
    std::array<float, 16> worldToView{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::array<float, 16> worldToClip{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float screenWidth = 1920, screenHeight = 1080, fovDegrees = 90; // unverified: preview defaults, not native values
    // Clip-space projection: s.xy = clip.xy/clip.w, s.z = 0;
    // returns true when the point is behind the viewer (clip.w < eps).
    // unverified: eps taken as 1e-6; behaviour of xy when behind kept as clip.xy.
    bool ProjectToScreen(const Vec3 &p, Vec3 &s) const
    {
        const auto &m = worldToClip;
        const float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3],
                    y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7],
                    w = m[12] * p[0] + m[13] * p[1] + m[14] * p[2] + m[15];
        const bool behind = w < 1e-6f;
        s = {behind ? x : x / w, behind ? y : y / w, 0.f};
        return behind;
    }
    // ---- lighting hook (Color Random / Color Lit Per Particle); optional ----
    // Returns the engine lighting at a world position; falls back to the constant `lighting`.
    std::function<Vec3(const Vec3 &)> lightAt;
    Vec3 LightingAt(const Vec3 &p) const { return lightAt ? lightAt(p) : Vec3{lighting[0], lighting[1], lighting[2]}; }
};

// Services the runtime offers to operators (implemented by the system runtime).
class SystemApi
{
  public:
    virtual ~SystemApi() = default;
    // Movement Basic drives forces and constraints (native: forces/constraints are
    // only invoked from the movement operator, not by the scheduler).
    virtual void ApplyForces(std::span<Vec3> accel) = 0;
    virtual void ApplyConstraints(uint32_t passes) = 0;
    // Emission control (Stop/Restart_Effect_after_Duration etc.). infiniteOnly is the native
    // bInfiniteOnly argument of system StopEmission/StartEmission,
    // forwarded to every emitter's slot 0xC8/0xD0.
    virtual void StopEmission(bool removeAll, bool playEndCap, bool infiniteOnly = false) = 0;
    virtual void StartEmission(bool infiniteOnly = false) = 0;
    virtual void Restart() = 0;
    virtual bool EmissionStopped() const = 0;
    virtual bool InEndCap() const = 0;
    // Hierarchy. Parent stores are null for the root system.
    virtual const ParticleStore *ParentParticles() const = 0;
    virtual const ParticleStore *ParentKilled() const = 0; // particles the parent killed this tick
    virtual const ControlPointTable *ParentControlPoints() const = 0;
    virtual size_t ChildCount() const = 0;
    virtual ControlPointTable &ChildControlPoints(size_t child) = 0;
    virtual uint32_t InstanceIndex() const = 0;
    virtual uint32_t Depth() const = 0;
    // ---- additions (non-pure; System overrides) ----
    // StopEmission with kill: optionally drop all particles (no kill capture),
    // restart emitters, recurse into every descendant. Restart() above stays non-recursive.
    virtual void Restart(bool /*killParticles*/) { Restart(); }
    // Child definition group id (childDef+0x178 = element header 0xD0); -1 if out of range.
    virtual int32_t ChildGroupId(size_t /*child*/) const { return -1; }
    // Restart_Effect_after_Duration "only children": Restart(child,0,kill) on one child subtree.
    virtual void RestartChild(size_t /*child*/, bool /*killParticles*/) {}
    // Parent's last dt (parent+0x64). Children tick after the parent's operators, when the
    // parent has already copied its current step dt to +0x64. Root: own prevDt.
    virtual float ParentPrevDt() const { return float(1. / 120.); }
    // Collection bounding box (sys+0x1D0 min, sys+0x1DC max, valid flag sys+0x1CC) as of
    // the end of the previous step (saved after the step and children).
    virtual bool CollectionBounds(Vec3 &mn, Vec3 &mx) const
    {
        mn = {};
        mx = {};
        return false;
    }
    // Per-system scratch slots keyed by an operator-chosen id (e.g. native sys+0x188 trace
    // cache). SharedScratch resolves to the parent's slot when there is a parent
    // ("(parent ? parent : sys)+0x188"). Slots persist for the runner's lifetime.
    virtual std::shared_ptr<void> &Scratch(uint32_t key) { return scratch_[key]; }
    virtual std::shared_ptr<void> &SharedScratch(uint32_t key) { return Scratch(key); }
    virtual void RegisterScratchCopy(uint32_t key, bool shared, std::shared_ptr<void> (*copy)(const void *))
    {
        (void)shared;
        scratchCopy_[key] = copy;
    }
    template <class T> T &ScratchAs(uint32_t key, bool shared = false)
    {
        auto &s = shared ? SharedScratch(key) : Scratch(key);
        if (!s)
        {
            s = std::make_shared<T>();
            RegisterScratchCopy(key, shared, [](const void *v) -> std::shared_ptr<void> {
                return std::make_shared<T>(*static_cast<const T *>(v));
            });
        }
        return *static_cast<T *>(s.get());
    }
    // Highest CP index used by this system (native sys+0x1E8): max over operators'
    // ControlPointMask() and every CP assigned so far.
    virtual int32_t HighestControlPoint() const { return 0; }

  protected:
    std::map<uint32_t, std::shared_ptr<void>> scratch_;
    // Typed deep copy per slot (filled by ScratchAs) so a system checkpoint never shares
    // mutable scratch with the system it was copied from. A slot without one makes the
    // system non-copyable (evaluation then falls back to replay from 0).
    std::map<uint32_t, std::shared_ptr<void> (*)(const void *)> scratchCopy_;
};
struct ElementInfo
{
    std::string name, material;
    std::vector<uint8_t> header;
    uint32_t capacity = 1;
    uint32_t index = 0;
    // Sheet per-sequence frame span (native sheet->seqInfo[seq] float at +4, stride 0xC;
    // material fallback +0xC stride 0x10). Empty = no sheet known (filled by the host).
    std::vector<float> sequenceFrameSpans;
    // Lifetime From Sequence: span of sequence seq, 0 when unknown (native: lifetime = span ? span/fps : 1).
    // unverified: native does not clamp seq; out-of-range indices return 0 here.
    // Sequence index clamped to count-1 like the native samplers (negative ints wrap to large
    // unsigned and clamp to the last sequence); empty = no sheet (Lifetime From Sequence -> 1.0).
    float SequenceFrameSpan(int32_t seq) const
    {
        if (sequenceFrameSpans.empty())
            return 0.f;
        return sequenceFrameSpans[std::min<size_t>(size_t(uint32_t(seq)), sequenceFrameSpans.size() - 1)];
    }
    // Definition group id (element header 0xD0 -> def+0x178).
    int32_t GroupId() const { return Read<int32_t>(header, 0xD0, 0); }
};
// Per-tick context handed to every simulation hook.
struct SimContext
{
    ParticleStore &particles;
    ControlPointTable &cps;
    RandomStream &random;
    SystemApi &system;
    const Environment &env;
    const ElementInfo &element;
    float now = 0, dt = float(Step), prevDt = float(Step);
    uint64_t tick = 0;
    uint32_t idBase = 0;
    uint64_t *idCounter = nullptr;
    // dt mapping (native scheduler): dt = col+0x60 (this step), prevDt = col+0x64
    // (previous step; +0x64 is copied from +0x60 after the operators run), invPrevDt = col+0x68
    // (written as 1/+0x60 after the operators, so during hooks it is 1/prevDt).
    float invPrevDt = float(1. / Step);
    // Highest CP used by the system (native sys+0x1E8); see SystemApi::HighestControlPoint.
    int32_t highestControlPoint = 0;
    // Engine world time. unverified: the preview has no engine clock; this is the root effect time.
    double worldTime = 0;
    // Persistent world-decal log of the evaluation (Runner-owned); renderers append in PostSimulate.
    EfctNativeDraw::DecalLog *decals = nullptr;
    // Emitters: append up to n particles (capacity clamps; excess dropped, native).
    // Returns the first new index; *added receives the count actually created.
    uint32_t Spawn(uint32_t n, float creationTime, uint32_t *added = nullptr)
    {
        const uint32_t first = particles.Count();
        const uint32_t got = particles.Add(n, creationTime, idBase, *idCounter);
        if (added)
            *added = got;
        return first;
    }
};
// Compile-time declaration context: renderers declare material-bound layers and draw kinds.
struct LayerSpec
{
    EfctPreviewLayer::Config leaf;
    std::string name;
    bool trail = false;
};
struct DeclareContext
{
    const ElementInfo &element;
    std::vector<LayerSpec> layers;  // appended by the operator; local index = position
    uint32_t drawKinds = 0;         // EfctNativeDraw::Kind bits
    std::vector<std::string> notes; // approximations/unsupported sub-features (shown as partial)
};
// Render context: one per renderer operator per frame.
struct RenderContext
{
    const ParticleStore &particles;
    const ControlPointTable &cps;
    const Environment &env;
    const ElementInfo &element;
    float now = 0, dt = float(Step);
    uint32_t instance = 0, renderer = 0;
    std::span<EfctPreviewLayer::State *const> layers; // this operator's declared layers, local order
    EfctNativeDraw::List &extra;
    EfctNativeDraw::Source Source() const { return {instance, renderer}; }
};
enum class EmitterEvent
{
    Stop,
    Start,
    Restart
};

class Operator
{
  public:
    virtual ~Operator() = default;
    // Set by the runtime before any hook.
    Group group = Group::Operator;
    std::string name;
    std::span<const uint8_t> payload;
    Prefix prefix;
    uint32_t contextOffset = 0;
    uint32_t ordinal = 0;
    // Payload strings resolved by the loader ({payload offset, text}); their pointer bytes are zeroed.
    std::vector<std::pair<uint32_t, std::string>> strings;
    // Per-operator random offset (native col+0x708). The scheduler resets it to 0 before the
    // emitter pass and before the operator pass and adds 0x11 after each operator whose gate
    // passed and that ran, so it counts RUN operators, not authored ones.
    // Set by the runtime before Emit/Operate; other groups keep 0x11*ordinal.
    // unverified: for initializers/forces/constraints/renderers (no native counter isolated).
    uint32_t randomOffset = 0;
    // Control points this operator reads/writes (bit i = CP i); feeds HighestControlPoint.
    virtual uint64_t ControlPointMask() const { return 0; }
    // ---- declaration ----
    virtual bool IgnoresStrength() const { return false; } // native defVtbl+0x30: gate always yields strength 1
    virtual uint32_t ParticleContextBytes() const
    {
        return 0;
    } // per-particle bytes at ctx.particles.Context(contextOffset,i)
    virtual uint32_t WriteMask() const { return 0; } // initializers: AttrBit()s written (PrevXYZ default-copy uses it)
    virtual void Declare(DeclareContext &) {}        // renderers: layers/draw kinds; any group: notes
    // ---- lifecycle ----
    virtual void Start(SimContext &) {} // system start (native InitializeContext)
    // Emitters. Returns true when the native handler tail-calls slot 0x140 (SkipToTime) at the
    // system time (StartEmission does so when it re-activates the emitter).
    virtual bool EmitterControl(SimContext &, EmitterEvent, bool /*infiniteOnly*/) { return false; }
    // Emitters, native slot 0x140 (SkipToTime(flTime)). strength = gate strength (1 when the gate
    // fails, as native). Returns the time the system must rewind to and resimulate from in 0.1 s
    // steps (the system bounds it by the element's time-to-sleep-when-not-drawn), if any.
    virtual std::optional<float> SkipToTime(SimContext &, float /*time*/, float /*strength*/) { return std::nullopt; }
    virtual void EndCap(SimContext &) {} // once, when the system enters end cap
    // ---- simulation ----
    virtual uint32_t Emit(SimContext &, float /*strength*/) { return 0; }           // emitters; return created count
    virtual bool MayCreateMoreParticles(const SimContext &) const { return false; } // emitters
    virtual void InitNewParticles(SimContext &, uint32_t /*first*/, uint32_t /*count*/, float /*strength*/) {}
    virtual void Operate(SimContext &, float /*strength*/) {}
    virtual void ApplyForce(SimContext &, std::span<Vec3> /*accel*/, float /*strength*/) {}
    virtual void SetupConstraint(SimContext &) {}
    virtual bool ApplyConstraint(SimContext &, float /*strength*/) { return false; }
    virtual bool FinalConstraint() const { return false; }
    // ---- render ----
    // Renderers only: per-step renderer hook, called by the step for every
    // renderer after the operator loop (ungated: no strength, no fade window), before children tick.
    virtual void PostSimulate(SimContext &, EfctNativeDraw::Source) {}
    virtual void Render(RenderContext &, float /*strength*/) const {}
};

// Registry: (group, normalized name) -> factory. Names are matched case-insensitively
// with '_' == ' ' so "Movement Basic" and "Movement_Basic" are the same key.
using Factory = std::function<std::unique_ptr<Operator>()>;
// Exact copy of a live operator (all simulation state); registered alongside the factory.
using Cloner = std::unique_ptr<Operator> (*)(const Operator &);
inline std::string NormalizeName(std::string_view n)
{
    std::string s;
    s.reserve(n.size());
    for (char c : n)
        s.push_back(c == '_' ? ' ' : char(std::tolower(static_cast<unsigned char>(c))));
    return s;
}
class Registry
{
  public:
    void Add(Group g, std::string_view name, Factory f, Cloner c = nullptr)
    {
        const auto key = std::make_pair(uint8_t(g), NormalizeName(name));
        entries_[key] = std::move(f);
        cloners_[key] = c;
    }
    template <class T> void Add(Group g, std::string_view name)
    {
        Add(
            g, name, [] { return std::unique_ptr<Operator>(new T()); },
            [](const Operator &o) { return std::unique_ptr<Operator>(new T(static_cast<const T &>(o))); });
    }
    const Factory *Find(Group g, std::string_view name) const
    {
        auto it = entries_.find({uint8_t(g), NormalizeName(name)});
        return it == entries_.end() ? nullptr : &it->second;
    }
    Cloner FindCloner(Group g, std::string_view name) const
    {
        auto it = cloners_.find({uint8_t(g), NormalizeName(name)});
        return it == cloners_.end() ? nullptr : it->second;
    }
    size_t Size() const { return entries_.size(); }

  private:
    std::map<std::pair<uint8_t, std::string>, Factory> entries_;
    std::map<std::pair<uint8_t, std::string>, Cloner> cloners_;
};

// Sprite/trail snapshot of one particle for the shared EfctPreviewLayer draw path.
// Values are clamped to the ranges MakeSprites/MakeTrails require.
inline EfctPreviewLayer::ParticleSnapshot Snapshot(const ParticleStore &s, uint32_t i, float dt, float alphaScale = 1)
{
    auto clamp01 = [](float v) {
        return std::isfinite(v) ? std::clamp(v, 0.f, 1.f) : 0.f;
    };
    auto finite = [](float v, float lo, float hi, float fb) {
        return std::isfinite(v) ? std::clamp(v, lo, hi) : fb;
    };
    EfctPreviewLayer::ParticleSnapshot p{s.V(XYZ, i), finite(s.F(Radius, i), 0, 1000000, 0),
                                         double(s.F(CreationTime, i)), finite(s.F(Lifetime, i), 0, 3600, 0)};
    const auto &tint = s.V(Tint, i);
    p.color = {finite(tint[0], 0, 1000000, 0), finite(tint[1], 0, 1000000, 0), finite(tint[2], 0, 1000000, 0),
               clamp01(s.F(Alpha, i) * alphaScale)};
    p.rotationRadians = finite(s.F(Roll, i), -1e6f, 1e6f, 0);
    const float seq = s.F(Sequence, i);
    p.sequence = std::isfinite(seq) && seq > 0 ? uint32_t(seq) : 0;
    p.alpha2 = clamp01(s.F(Alpha2, i));
    p.previousCenterSource = s.V(PrevXYZ, i);
    p.trailLength = finite(s.F(TrailLength, i), 0, 1000000, 0);
    p.currentDt = dt > 0 ? dt : float(Step);
    p.colorScale23 = finite(std::abs(s.F(ColorScale, i)), 0, 1000000, 1);
    p.nativeFloatAge = true;
    p.normal21 = s.V(Normal, i);
    p.normalRoll19 = finite(s.F(NormalRoll, i), -1e6f, 1e6f, 0);
    p.yawRadians12 = finite(s.F(Yaw, i), -1e6f, 1e6f, 0);
    return p;
}
}
