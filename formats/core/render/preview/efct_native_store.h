// Native EFCT runtime: particle store (SoA), control point table and the
// collection random stream. See efct_native_runtime.h for the operator API.
#pragma once
#include <foundation/core/render/preview/efct_native_support.h>
#include <foundation/core/render/preview/efct_native_common_random.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace EfctNative
{
using Vec3 = std::array<float, 3>;
inline void Need(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
// The 25 native attribute channels (VectorMask 0x228045 = 0,2,6,15,17,21 are vec3).
enum Attr : uint32_t
{
    XYZ = 0,
    Lifetime = 1,
    PrevXYZ = 2,
    Radius = 3,
    Roll = 4,
    RollSpeed = 5,
    Tint = 6,
    Alpha = 7,
    CreationTime = 8,
    Sequence = 9,
    TrailLength = 10,
    ParticleID = 11,
    Yaw = 12,
    Sequence1 = 13,
    HitboxIndex = 14,
    HitboxOffset = 15,
    Alpha2 = 16,
    ScratchVec = 17,
    ScratchFloat = 18,
    NormalRoll = 19,
    Pitch = 20,
    Normal = 21,
    DecalFlag = 22,
    ColorScale = 23,
    Attr24 = 24
};
inline constexpr uint32_t AttrCount = Channels::ChannelCount;
inline constexpr bool IsVector(uint32_t a)
{
    return a < AttrCount && ((Channels::VectorMask >> a) & 1u) != 0;
}
inline constexpr uint32_t AttrBit(uint32_t a)
{
    return 1u << a;
}
inline Vec3 Add(const Vec3 &a, const Vec3 &b)
{
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
inline Vec3 Sub(const Vec3 &a, const Vec3 &b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
inline Vec3 Mul(const Vec3 &a, float s)
{
    return {a[0] * s, a[1] * s, a[2] * s};
}
inline float Dot(const Vec3 &a, const Vec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Vec3 Cross(const Vec3 &a, const Vec3 &b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline float Length(const Vec3 &a)
{
    return std::sqrt(Dot(a, a));
}
inline Vec3 Normalize(const Vec3 &a, const Vec3 &fallback = {0, 0, 1})
{
    const float l = Length(a);
    return l > 1e-12f ? Mul(a, 1.f / l) : fallback;
}

// Collection random stream: a fixed table indexed (seed + counter++) & 0xfff.
struct RandomStream
{
    uint32_t seed = 0, counter = 0;
    float Next() { return NativeCommonRandom[(seed + counter++) & 4095u]; }
    float Range(float lo, float hi) { return lo + (hi - lo) * Next(); }
    static float At(uint32_t index) { return NativeCommonRandom[index & 4095u]; }
};

// SoA particle storage: current + initial planes for every channel, alive/kill
// flags and optional per-operator per-particle context bytes.
class ParticleStore
{
  public:
    void Reset(uint32_t capacity, const Channels::Defaults &defaults, uint32_t contextStride = 0)
    {
        Need(capacity >= 1 && capacity <= 5000, "Native particle capacity outside 1..5000");
        capacity_ = capacity;
        count_ = 0;
        stride_ = contextStride;
        defaults_ = defaults;
        for (uint32_t a = 0; a < AttrCount; ++a)
        {
            if (IsVector(a))
            {
                vec_[a].assign(capacity, {});
                ivec_[a].assign(capacity, {});
            }
            else
            {
                sca_[a].assign(capacity, 0.f);
                isca_[a].assign(capacity, 0.f);
            }
        }
        killed_.assign(capacity, 0);
        context_.assign(size_t(capacity) * stride_, 0);
        anyKilled_ = false;
    }
    uint32_t Count() const { return count_; }
    uint32_t Capacity() const { return capacity_; }
    uint32_t ContextStride() const { return stride_; }
    // Current plane.
    float &F(uint32_t a, uint32_t i) { return sca_[a][i]; }
    float F(uint32_t a, uint32_t i) const { return sca_[a][i]; }
    Vec3 &V(uint32_t a, uint32_t i) { return vec_[a][i]; }
    const Vec3 &V(uint32_t a, uint32_t i) const { return vec_[a][i]; }
    uint32_t U(uint32_t a, uint32_t i) const { return std::bit_cast<uint32_t>(sca_[a][i]); }
    void SetU(uint32_t a, uint32_t i, uint32_t v) { sca_[a][i] = std::bit_cast<float>(v); }
    std::span<float> Scalars(uint32_t a) { return {sca_[a].data(), count_}; }
    std::span<Vec3> Vectors(uint32_t a) { return {vec_[a].data(), count_}; }
    // Initial plane (values captured after initializers ran).
    float InitF(uint32_t a, uint32_t i) const { return isca_[a][i]; }
    const Vec3 &InitV(uint32_t a, uint32_t i) const { return ivec_[a][i]; }
    float &InitF(uint32_t a, uint32_t i) { return isca_[a][i]; }
    Vec3 &InitV(uint32_t a, uint32_t i) { return ivec_[a][i]; }
    // Default (header-derived) values.
    float DefaultF(uint32_t a) const { return std::bit_cast<float>(defaults_.words[a][0]); }
    Vec3 DefaultV(uint32_t a) const
    {
        return {std::bit_cast<float>(defaults_.words[a][0]), std::bit_cast<float>(defaults_.words[a][1]),
                std::bit_cast<float>(defaults_.words[a][2])};
    }
    uint8_t *Context(uint32_t offset, uint32_t i) { return context_.data() + size_t(i) * stride_ + offset; }
    const uint8_t *Context(uint32_t offset, uint32_t i) const { return context_.data() + size_t(i) * stride_ + offset; }
    // Appends up to n default-filled particles; returns the number added (capacity clamps; excess dropped).
    uint32_t Add(uint32_t n, float creationTime, uint32_t idBase, uint64_t &idCounter)
    {
        const uint32_t added = std::min(n, capacity_ - count_);
        for (uint32_t k = 0; k < added; ++k)
        {
            const uint32_t i = count_ + k;
            for (uint32_t a = 0; a < AttrCount; ++a)
            {
                if (IsVector(a))
                    vec_[a][i] = DefaultV(a);
                else
                    sca_[a][i] = DefaultF(a);
            }
            sca_[CreationTime][i] = creationTime;
            SetU(ParticleID, i, uint32_t(idBase + idCounter) & 4095u);
            ++idCounter;
            killed_[i] = 0;
            if (stride_)
                std::fill_n(context_.data() + size_t(i) * stride_, stride_, uint8_t(0));
        }
        count_ += added;
        return added;
    }
    void CaptureInitial(uint32_t first, uint32_t count)
    {
        for (uint32_t a = 0; a < AttrCount; ++a)
            for (uint32_t i = first; i < first + count; ++i)
            {
                if (IsVector(a))
                    ivec_[a][i] = vec_[a][i];
                else
                    isca_[a][i] = sca_[a][i];
            }
    }
    void Kill(uint32_t i)
    {
        if (i < count_ && !killed_[i])
        {
            killed_[i] = 1;
            anyKilled_ = true;
        }
    }
    bool Killed(uint32_t i) const { return killed_[i] != 0; }
    bool AnyKilled() const { return anyKilled_; }
    void KillAll()
    {
        for (uint32_t i = 0; i < count_; ++i)
            Kill(i);
    }
    // Copies particle i (both planes) into the end of another store (killed-parent capture).
    void AppendFrom(const ParticleStore &src, uint32_t i)
    {
        if (count_ >= capacity_)
            return;
        const uint32_t d = count_++;
        CopyRow(src, i, d);
        killed_[d] = 0;
    }
    void Clear()
    {
        count_ = 0;
        anyKilled_ = false;
    }
    // Removes killed particles: native swap-with-last, highest index first.
    template <class OnRemove> void RemoveKilled(OnRemove &&onRemove)
    {
        if (!anyKilled_)
            return;
        for (uint32_t i = count_; i-- > 0;)
            if (killed_[i])
            {
                onRemove(i);
                const uint32_t last = count_ - 1;
                if (i != last)
                {
                    CopyRow(*this, last, i);
                    killed_[i] = killed_[last];
                }
                killed_[last] = 0;
                --count_;
            }
        anyKilled_ = false;
    }
    void RemoveKilled()
    {
        RemoveKilled([](uint32_t) {});
    }

  private:
    void CopyRow(const ParticleStore &src, uint32_t s, uint32_t d)
    {
        for (uint32_t a = 0; a < AttrCount; ++a)
        {
            if (IsVector(a))
            {
                vec_[a][d] = src.vec_[a][s];
                ivec_[a][d] = src.ivec_[a][s];
            }
            else
            {
                sca_[a][d] = src.sca_[a][s];
                isca_[a][d] = src.isca_[a][s];
            }
        }
        if (stride_ && stride_ == src.stride_)
            std::memcpy(context_.data() + size_t(d) * stride_, src.context_.data() + size_t(s) * stride_, stride_);
    }
    uint32_t capacity_ = 0, count_ = 0, stride_ = 0;
    bool anyKilled_ = false;
    Channels::Defaults defaults_{};
    std::array<std::vector<float>, AttrCount> sca_, isca_;
    std::array<std::vector<Vec3>, AttrCount> vec_, ivec_;
    std::vector<uint8_t> killed_, context_;
};

// Control point: Source convention. Identity = forward +X, right -Y, up +Z, so
// Local(x,y,z) = position + forward*x - right*y + up*z (y is "left").
struct ControlPoint
{
    Vec3 position{}, forward{1, 0, 0}, right{0, -1, 0}, up{0, 0, 1}, velocity{};
    int32_t parent = -1;
    // Native CP struct (stride 0x70 at sys+0x150): +0x0 position, +0xC previous position.
    // prevPosition is saved at the end of every system step and is
    // the lerp start of GetControlPointAtTime. Children keep their own.
    Vec3 prevPosition{};
    Vec3 Local(const Vec3 &l) const
    {
        return {position[0] + forward[0] * l[0] - right[0] * l[1] + up[0] * l[2],
                position[1] + forward[1] * l[0] - right[1] * l[1] + up[1] * l[2],
                position[2] + forward[2] * l[0] - right[2] * l[1] + up[2] * l[2]};
    }
    Vec3 Direction(const Vec3 &l) const
    {
        return {forward[0] * l[0] - right[0] * l[1] + up[0] * l[2], forward[1] * l[0] - right[1] * l[1] + up[1] * l[2],
                forward[2] * l[0] - right[2] * l[1] + up[2] * l[2]};
    }
};
inline constexpr uint32_t ControlPointCount = 64;
class ControlPointTable
{
  public:
    static uint32_t Clamp(int32_t index)
    {
        return uint32_t(std::clamp<int32_t>(index, 0, int32_t(ControlPointCount) - 1));
    }
    const ControlPoint &operator[](int32_t index) const { return Read(index); }
    const ControlPoint &Get(int32_t index) const { return Read(index); }
    // dt>0 derives the CP velocity from the move (native "CP velocity" readers).
    void SetPosition(int32_t index, const Vec3 &p, float dt = 0)
    {
        auto &cp = cps_[Clamp(index)];
        Need(std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]), "Nonfinite control point position");
        cp.velocity = dt > 0 ? Mul(Sub(p, cp.position), 1.f / dt) : Vec3{};
        cp.position = p;
        Mark(index);
    }
    void SetOrientation(int32_t index, const Vec3 &forward, const Vec3 &right, const Vec3 &up)
    {
        auto &cp = cps_[Clamp(index)];
        cp.forward = forward;
        cp.right = right;
        cp.up = up;
        Mark(index);
    }
    void SetParent(int32_t index, int32_t parent)
    {
        cps_[Clamp(index)].parent = parent;
        Mark(index);
    }
    void Set(int32_t index, const ControlPoint &value)
    {
        cps_[Clamp(index)] = value;
        Mark(index);
    }
    uint64_t Assigned() const { return assigned_; }
    // Control points something read that no host, operator or parent has set (bit i = CP i). Every reader goes through
    // the accessors above, so this needs no declaration from the operators and does not affect the simulation.
    uint64_t Unsupplied() const { return read_ & ~assigned_; }
    uint64_t Dirty() const { return dirty_; }
    void ClearDirty() { dirty_ = 0; }
    // Child inheritance: copy every parent CP (all=true, at child start) or only those the parent changed.
    // The child keeps its own prevPosition (native SetControlPointPosition recursion writes +0x0 only).
    void InheritFrom(const ControlPointTable &parent, bool all)
    {
        const uint64_t mask = all ? ~uint64_t(0) : parent.dirty_;
        if (!mask)
            return;
        for (uint32_t i = 0; i < ControlPointCount; ++i)
            if (mask & (uint64_t(1) << i))
            {
                const Vec3 prev = cps_[i].prevPosition;
                cps_[i] = parent.cps_[i];
                cps_[i].prevPosition = all && !started_ ? parent.cps_[i].position : prev;
                assigned_ |= parent.assigned_ & (uint64_t(1) << i);
                dirty_ |= uint64_t(1) << i;
            }
    }
    // ---- CP history (native GetControlPointAtTime / GetControlPointTransformAtTime) ----
    // now = owning system time (col+0x50); frameDt = col+0x6C (dt of the frame being
    // simulated, 0 between frames). Maintained by the runtime; operators only read.
    float now = 0, frameDt = 0;
    // prev = current for every CP, frameDt = 0 (end of each step).
    void SavePrevious()
    {
        for (auto &cp : cps_)
            cp.prevPosition = cp.position;
        frameDt = 0;
        started_ = true;
    }
    // t >= now or frameDt == 0 -> current; t <= now-frameDt -> previous;
    // else lerp(previous, current, (t-(now-frameDt))/frameDt). Index clamped like operator[].
    Vec3 PositionAtTime(int32_t index, float t) const
    {
        const auto &cp = Read(index);
        if (!(t < now) || frameDt == 0.f)
            return cp.position;
        const float start = now - frameDt;
        if (!(start < t))
            return cp.prevPosition;
        const float f = (t - start) / frameDt;
        return {(cp.position[0] - cp.prevPosition[0]) * f + cp.prevPosition[0],
                (cp.position[1] - cp.prevPosition[1]) * f + cp.prevPosition[1],
                (cp.position[2] - cp.prevPosition[2]) * f + cp.prevPosition[2]};
    }
    // Position at time t with the CURRENT orientation.
    // unverified: the current basis vectors are used; no orientation lerp.
    ControlPoint AtTime(int32_t index, float t) const
    {
        ControlPoint c = Read(index);
        c.position = PositionAtTime(index, t);
        return c;
    }
    // Displacement over the current frame (position - prevPosition) and its direction.
    Vec3 FrameDelta(int32_t index) const
    {
        const auto &cp = Read(index);
        return Sub(cp.position, cp.prevPosition);
    }
    // Highest CP index assigned so far (bit 0 is always assigned).
    int32_t HighestAssigned() const { return 63 - int32_t(std::countl_zero(assigned_ | 1u)); }

  private:
    const ControlPoint &Read(int32_t index) const
    {
        const uint32_t i = Clamp(index);
        read_ |= uint64_t(1) << i;
        return cps_[i];
    }
    void Mark(int32_t index)
    {
        const uint64_t bit = uint64_t(1) << Clamp(index);
        assigned_ |= bit;
        dirty_ |= bit;
    }
    std::array<ControlPoint, ControlPointCount> cps_{};
    uint64_t assigned_ = 1, dirty_ = 0;
    mutable uint64_t read_ = 0;
    bool started_ = false;
};
}
