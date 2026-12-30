#include "formats/map_animated_props.hpp"
#include "formats/animation_preview.hpp"
#include "foundation/load_trace.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "engine/map_native_shader.hpp"
#include "formats/model_metadata.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <deque>
#include <execution>
#include <map>
#include <mutex>
#include <numeric>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <wrl/client.h>
namespace rsr::map::animated
{
using Microsoft::WRL::ComPtr;
using V3 = std::array<float, 3>;
namespace
{
// C_BaseAnimating re-initialises a jigglebone that was not updated for this long.
constexpr double kJiggleGap = .5;
constexpr double kJiggleMaxStep = .1;
constexpr double kPrepareStep = 1. / 60; // measuring only; the viewport uses its real frame times
// A quarter of the texel of the finest sun cascade is far above this: motion below it is not visible.
constexpr float kStill = 1.f / 1024;

V3 add(V3 a, V3 b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V3 sub(V3 a, V3 b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 mul(V3 a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
float dot(V3 a, V3 b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 cross(V3 a, V3 b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float length(V3 a) { return std::sqrt(dot(a, a)); }
V3 normal_or(V3 a, V3 fallback)
{
    const float n = length(a);
    return n > 1e-6f && std::isfinite(n) ? mul(a, 1 / n) : fallback;
}
V3 column(const PreviewMatrix &m, unsigned c) { return {m[c], m[4 + c], m[8 + c]}; }
void set_column(PreviewMatrix &m, unsigned c, V3 v)
{
    m[c] = v[0], m[4 + c] = v[1], m[8 + c] = v[2];
}
PreviewMatrix multiply(const PreviewMatrix &a, const PreviewMatrix &b)
{
    PreviewMatrix o{};
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 4; ++c)
        {
            float v = c == 3 ? a[r * 4 + 3] : 0;
            for (unsigned k = 0; k < 3; ++k)
                v += a[r * 4 + k] * b[k * 4 + c];
            o[r * 4 + c] = v;
        }
    return o;
}
std::optional<PreviewMatrix> inverse(const PreviewMatrix &m)
{
    const V3 a = column(m, 0), b = column(m, 1), c = column(m, 2), t = column(m, 3);
    const V3 x = cross(b, c), y = cross(c, a), z = cross(a, b);
    const float det = dot(a, x);
    if (!std::isfinite(det) || std::abs(det) < 1e-20f)
        return std::nullopt;
    PreviewMatrix o{};
    const V3 rows[3] = {mul(x, 1 / det), mul(y, 1 / det), mul(z, 1 / det)};
    for (unsigned r = 0; r < 3; ++r)
    {
        for (unsigned k = 0; k < 3; ++k)
            o[r * 4 + k] = rows[r][k];
        o[r * 4 + 3] = -dot(rows[r], t);
    }
    return o;
}
V3 transform(const PreviewMatrix &m, V3 p)
{
    return {m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3], m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7],
            m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11]};
}
struct Bounds
{
    V3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    bool any() const { return low[0] <= high[0]; }
    void take(V3 p)
    {
        for (unsigned k = 0; k < 3; ++k)
            low[k] = std::min(low[k], p[k]), high[k] = std::max(high[k], p[k]);
    }
    V3 corner(unsigned i) const
    {
        return {i & 1 ? high[0] : low[0], i & 2 ? high[1] : low[1], i & 4 ? high[2] : low[2]};
    }
};

// Jigglebone dynamics of the client (CJiggleBones::BuildJiggleTransformations): the studio record's
// flags and 30 parameters, in entity space. The bone's columns are left, up, forward (tip direction), position.
enum JiggleFlags : unsigned
{
    jiggle_spring = 1,
    jiggle_tip = 2,
    jiggle_yaw = 4,
    jiggle_pitch = 8,
    jiggle_angle = 16,
    jiggle_fixed_length = 32,
    jiggle_base = 64
};
struct JiggleState
{
    bool started{};
    V3 base{}, base_last{}, base_velocity{}, base_acceleration{}, tip{}, tip_velocity{}, tip_acceleration{};
};
struct Jiggle
{
    unsigned bone{}, flags{};
    std::array<float, 31> w{}; // w[n]: record word n (word 0 is the flags)
};
// Keeps the tip inside [low, high] radians around one axis of the goal: `side` is the direction the angle opens to,
// `keep` the axis it turns about.
void limit_plane(const Jiggle &j, JiggleState &s, V3 side, V3 keep, V3 forward, unsigned low)
{
    const V3 along = sub(s.tip, s.base);
    const float angle = std::atan2(dot(along, side), dot(along, forward));
    const float limit = std::clamp(angle, std::min(j.w[low], j.w[low + 1]), std::max(j.w[low], j.w[low + 1]));
    if (limit == angle)
        return;
    const float c = std::cos(limit), n = std::sin(limit);
    const V3 ahead = add(mul(forward, c), mul(side, n)), out = sub(mul(side, c), mul(forward, n));
    s.tip = add(s.base, add(mul(keep, dot(along, keep)), mul(ahead, dot(along, ahead))));
    const V3 planar = add(mul(keep, dot(s.tip_velocity, keep)), mul(ahead, dot(s.tip_velocity, ahead)));
    s.tip_acceleration = sub(s.tip_acceleration, mul(planar, j.w[low + 2]));
    s.tip_velocity = sub(planar, mul(out, dot(s.tip_velocity, out) * j.w[low + 3]));
}
PreviewMatrix jiggle(const Jiggle &j, JiggleState &s, const PreviewMatrix &goal, V3 down, float dt, bool restart)
{
    const V3 left = normal_or(column(goal, 0), {1, 0, 0}), up = normal_or(column(goal, 1), {0, 1, 0}),
             forward = normal_or(column(goal, 2), {0, 0, 1}), origin = column(goal, 3);
    const float reach = j.w[1];
    const V3 tip_goal = add(origin, mul(forward, reach));
    if (restart || !s.started)
    {
        s = {};
        s.started = true;
        s.base = s.base_last = origin;
        s.tip = tip_goal;
    }
    PreviewMatrix out = goal;
    if (dt > 0 && j.flags & jiggle_tip)
    {
        s.tip_acceleration = add(s.tip_acceleration, mul(down, j.w[2]));
        if (j.flags & jiggle_spring)
        {
            const V3 ahead = add(s.tip, mul(s.tip_velocity, dt));
            const V3 along = normal_or(sub(ahead, s.base), normal_or(sub(s.tip, s.base), forward));
            const V3 side = normal_or(cross(up, along), left), top = cross(along, side);
            const V3 error = sub(tip_goal, ahead), velocity = sub(s.tip_velocity, s.base_velocity);
            const auto spring = [&](V3 axis, unsigned k) {
                s.tip_acceleration =
                    add(s.tip_acceleration, mul(axis, j.w[k] * dot(error, axis) - j.w[k + 1] * dot(velocity, axis)));
            };
            spring(side, 4);
            spring(top, 6);
            if (!(j.flags & jiggle_fixed_length))
                spring(along, 8);
        }
        const V3 before = s.tip_velocity;
        s.tip_velocity = mul(add(s.tip_velocity, mul(s.tip_acceleration, dt)),
                             std::pow(std::clamp(1 - j.w[3], 0.f, 1.f), dt * 10));
        s.tip = add(s.tip, mul(add(before, s.tip_velocity), .5f * dt));
        s.tip_acceleration = {};
        s.tip_velocity = sub(s.tip_velocity, s.base_velocity);
        if (j.flags & jiggle_yaw)
            limit_plane(j, s, left, up, forward, 11);
        if (j.flags & jiggle_pitch)
            limit_plane(j, s, up, left, forward, 15);
        if (j.flags & jiggle_angle)
        {
            const V3 along = normal_or(sub(s.tip, s.base), forward);
            if (std::acos(std::clamp(dot(along, forward), -1.f, 1.f)) > j.w[10])
            {
                const V3 outward = normal_or(sub(s.tip, tip_goal), left);
                s.tip = add(tip_goal, mul(outward, 2 * reach * std::sin(j.w[10] * .5f)));
                if (const float speed = dot(s.tip_velocity, outward); speed > 0)
                    s.tip_velocity = sub(s.tip_velocity, mul(outward, speed));
            }
        }
        if (j.flags & jiggle_fixed_length)
        {
            const V3 along = normal_or(sub(s.tip, s.base), forward);
            s.tip = add(s.base, mul(along, reach));
            s.tip_velocity = sub(s.tip_velocity, mul(along, dot(s.tip_velocity, along)));
        }
        s.tip_velocity = add(s.tip_velocity, s.base_velocity);
    }
    if (dt > 0)
    {
        if (j.flags & jiggle_base)
        {
            s.base_acceleration = add(s.base_acceleration, mul(down, j.w[19]));
            s.base_acceleration = add(s.base_acceleration, sub(mul(sub(origin, s.base), j.w[20]),
                                                               mul(s.base_velocity, j.w[21])));
            s.base_velocity = add(s.base_velocity, mul(s.base_acceleration, dt));
            s.base = add(s.base, mul(s.base_velocity, dt));
            s.base_acceleration = {};
            const V3 axes[3] = {left, up, forward};
            V3 error = sub(s.base, origin), local{};
            for (unsigned k = 0; k < 3; ++k)
            {
                const unsigned at = 22 + k * 3;
                const float e = dot(error, axes[k]);
                local[k] = std::clamp(e, std::min(j.w[at], j.w[at + 1]), std::max(j.w[at], j.w[at + 1]));
                if (local[k] != e)
                {
                    const V3 a = axes[(k + 1) % 3], b = axes[(k + 2) % 3];
                    s.base_acceleration =
                        sub(s.base_acceleration, mul(add(mul(a, dot(s.base_velocity, a)), mul(b, dot(s.base_velocity, b))),
                                                     j.w[at + 2]));
                }
            }
            s.base = add(origin, add(mul(left, local[0]), add(mul(up, local[1]), mul(forward, local[2]))));
        }
        else
            s.base = origin;
        s.base_velocity = mul(sub(s.base, s.base_last), 1 / dt);
        s.base_last = s.base;
    }
    if (j.flags & jiggle_base)
        set_column(out, 3, s.base);
    if (j.flags & jiggle_tip)
    {
        const V3 along = normal_or(sub(s.tip, s.base), forward), side = normal_or(cross(up, along), left);
        // The sequence's own bone scale stays on the simulated axes.
        set_column(out, 0, mul(side, length(column(goal, 0))));
        set_column(out, 1, mul(cross(along, side), length(column(goal, 1))));
        set_column(out, 2, mul(along, length(column(goal, 2))));
    }
    return out;
}

struct SkinVertex // read by the compute shader
{
    V3 position{};
    std::uint32_t first{};
    V3 normal{};
    std::uint32_t count{};
    NativeTangent tangent{};
};
static_assert(sizeof(SkinVertex) == 40);

// Everything about one model playing one sequence that does not depend on the entity.
struct Core
{
    ModelPreview bind; // bones only once the streams below exist
    std::shared_ptr<const AnimationClip> clip;
    std::shared_ptr<const AnimationSimulation> layers;
    std::vector<Jiggle> jiggles;
    std::vector<std::uint8_t> driven; // per bone: 1 a jigglebone, 2 below one
    std::vector<SkinVertex> vertices;
    std::vector<PreviewInfluence> influences;
    std::vector<Bounds> boxes; // per bone: bind-space box of the vertices it carries
    Bounds reach;              // everything the first variant reached
    bool loops{};
    double duration{};
};
std::string lowered(std::string_view s)
{
    std::string o(s);
    for (auto &c : o)
        c = c >= 'A' && c <= 'Z' ? char(c + 32) : c == '\\' ? '/' : c;
    return o;
}
struct Playback
{
    std::vector<JiggleState> states;
    double last = -INFINITY;
};
// Palette of the rig at `seconds` after the map's entities spawned.
std::vector<PreviewMatrix> evaluate(const Core &core, double seconds, double start_cycle, V3 down, Playback &play)
{
    const auto count = core.bind.bones.size();
    std::vector<PreviewMatrix> world(count);
    if (core.clip)
    {
        const double t = start_cycle * core.duration + (core.loops ? seconds : std::min(seconds, core.duration));
        auto pose = sample_animation(*core.clip, t, core.loops);
        if (core.layers)
        {
            AnimationSimulationResult result;
            AnimationSimulationFrame frame;
            frame.seconds = t;
            frame.cycle = core.duration > 0 ? (core.loops ? std::fmod(t, core.duration) : std::min(t, core.duration)) /
                                                  core.duration
                                            : 0;
            apply_animation_autolayers(*core.layers, 0, *core.clip, &pose, frame, result);
            pose = animation_compose_pose(*core.clip, std::move(pose));
        }
        if (pose.world.size() != count)
            throw Error("sequence rig differs from the model");
        world = std::move(pose.world);
    }
    else
        for (std::size_t b = 0; b < count; ++b)
            world[b] = core.bind.bones[b].world;
    if (!core.jiggles.empty())
    {
        const double gap = seconds - play.last;
        const bool restart = !(gap >= 0 && gap <= kJiggleGap) || play.states.size() != core.jiggles.size();
        play.states.resize(core.jiggles.size());
        const float dt = restart ? 0.f : float(std::min(gap, kJiggleMaxStep));
        play.last = seconds;
        const auto sequence = world;
        std::size_t next = 0;
        for (std::size_t b = 0; b < count; ++b)
        {
            if (!core.driven[b])
                continue;
            if (const auto parent = core.bind.bones[b].parent; parent >= 0 && core.driven[std::size_t(parent)])
                if (const auto back = inverse(sequence[std::size_t(parent)]))
                    world[b] = multiply(world[std::size_t(parent)], multiply(*back, sequence[b]));
            if (core.driven[b] == 1)
            {
                world[b] = jiggle(core.jiggles[next], play.states[next], world[b], down, dt, restart);
                ++next;
            }
        }
    }
    for (std::size_t b = 0; b < count; ++b)
    {
        world[b] = multiply(world[b], core.bind.bones[b].inverse_bind);
        for (const float v : world[b])
            if (!std::isfinite(v))
                throw Error("sequence produces a non-finite bone");
    }
    return world;
}
Bounds posed_bounds(const Core &core, const std::vector<PreviewMatrix> &palette)
{
    Bounds out;
    for (std::size_t b = 0; b < palette.size(); ++b)
        if (core.boxes[b].any())
            for (unsigned i = 0; i < 8; ++i)
                out.take(transform(palette[b], core.boxes[b].corner(i)));
    return out;
}
// Farthest any vertex can have moved between two palettes (a blend of bones moves no farther than its bones).
float farthest_move(const Core &core, const std::vector<PreviewMatrix> &a, const std::vector<PreviewMatrix> &b)
{
    float most = 0;
    if (a.size() != b.size())
        return INFINITY;
    for (std::size_t k = 0; k < a.size(); ++k)
        if (core.boxes[k].any() && std::memcmp(&a[k], &b[k], sizeof(a[k])))
            for (unsigned i = 0; i < 8; ++i)
            {
                const V3 p = core.boxes[k].corner(i);
                most = std::max(most, length(sub(transform(a[k], p), transform(b[k], p))));
            }
    return most;
}
std::pair<V3, V3> skin(const Core &core, const SkinVertex &v, const std::vector<PreviewMatrix> &palette)
{
    if (!v.count)
        return {v.position, v.normal};
    V3 p{}, n{};
    float sum = 0;
    for (std::uint32_t i = 0; i < v.count; ++i)
    {
        const auto &f = core.influences[v.first + i];
        const auto &m = palette[f.bone];
        p = add(p, mul(transform(m, v.position), f.weight));
        n = add(n, mul(sub(transform(m, v.normal), column(m, 3)), f.weight));
        sum += f.weight;
    }
    return {mul(p, 1 / sum), normal_or(n, v.normal)};
}
Bounds vertex_bounds(const Core &core, const std::vector<PreviewMatrix> &palette)
{
    Bounds out;
    for (const auto &v : core.vertices)
        out.take(skin(core, v, palette).first);
    return out;
}
// Skinning streams, bone boxes and jigglebones of a bind-space decode; the vertices then leave `bind`.
void build_streams(Core &core, const ModelMetadata &metadata, bool tangents)
{
    auto &bind = core.bind;
    const auto bones = bind.bones.size();
    if (metadata.bones.size() != bones)
        throw Error("model metadata and skeleton differ");
    core.driven.assign(bones, 0);
    for (std::size_t b = 0; b < bones; ++b)
    {
        const auto parent = bind.bones[b].parent;
        if (parent >= 0 && std::size_t(parent) >= b)
            throw Error("skeleton does not store parents before their children");
        if (const auto &j = metadata.bones[b].jiggle)
        {
            Jiggle out;
            out.bone = unsigned(b);
            out.flags = j->flags;
            for (std::size_t k = 0; k < j->values.size(); ++k)
            {
                if (!std::isfinite(j->values[k]))
                    throw Error("jigglebone parameters are not finite");
                out.w[k + 1] = j->values[k];
            }
            core.jiggles.push_back(out);
            core.driven[b] = 1;
        }
        else if (parent >= 0 && core.driven[std::size_t(parent)])
            core.driven[b] = 2;
    }
    core.boxes.assign(bones, {});
    core.vertices.resize(bind.vertices.size());
    for (std::size_t v = 0; v < bind.vertices.size(); ++v)
    {
        const auto &in = bind.vertices[v];
        auto &out = core.vertices[v];
        out.position = in.position;
        out.normal = in.normal;
        out.first = std::uint32_t(core.influences.size());
        for (const auto &f : in.influences)
            if (f.weight > 0 && std::isfinite(f.weight))
            {
                if (f.bone >= bones)
                    throw Error("vertex names a bone the skeleton does not have");
                core.influences.push_back(f);
                core.boxes[f.bone].take(in.position);
            }
        out.count = std::uint32_t(core.influences.size() - out.first);
    }
    if (tangents)
    {
        std::vector<float> stream(bind.vertices.size() * 12);
        for (std::size_t v = 0; v < bind.vertices.size(); ++v)
        {
            std::copy_n(bind.vertices[v].position.data(), 3, &stream[v * 12]);
            std::copy_n(bind.vertices[v].normal.data(), 3, &stream[v * 12 + 7]);
            std::copy_n(bind.vertices[v].uv.data(), 2, &stream[v * 12 + 10]);
        }
        auto indices = bind.indices;
        for (auto &i : indices)
            if (i >= bind.vertices.size())
                i = 0;
        const auto frames =
            native_vertex_tangents(stream.data(), 12, bind.vertices.size(), indices.data(), indices.size());
        for (std::size_t v = 0; v < core.vertices.size() && v < frames.size(); ++v)
            core.vertices[v].tangent = frames[v];
    }
    std::vector<PreviewVertex>().swap(bind.vertices);
    std::vector<std::uint32_t>().swap(bind.indices);
}
struct SequenceRef
{
    const Package *package{};
    const Asset *asset{};
};
std::vector<SequenceRef> sequences_of(const std::vector<Package> &packages, const Package &owner, const Asset &model)
{
    const auto guids = model_animation_guids(packages, owner, model);
    std::unordered_map<std::uint64_t, SequenceRef> found;
    for (const auto g : guids)
        found.try_emplace(g);
    const auto collect = [&](const Package &p) {
        for (const auto &a : p.assets)
            if (a.type == "aseq")
                if (const auto it = found.find(a.guid); it != found.end() && !it->second.asset)
                    it->second = {&p, &a};
    };
    collect(owner);
    for (const auto &p : packages)
        if (&p != &owner)
            collect(p);
    std::vector<SequenceRef> out;
    for (const auto g : guids)
        if (const auto &f = found[g]; f.asset)
            out.push_back(f);
    return out;
}
void use_clip(Core &core, const std::vector<Package> &packages, const SequenceRef &ref)
{
    core.clip = load_animation(packages, *ref.package, *ref.asset, core.bind);
    if (!core.clip)
        throw Error("sequence could not be loaded");
    const auto &info = animation_info(*core.clip);
    core.loops = info.looping;
    core.duration = info.duration;
    core.layers.reset();
    if (!animation_autolayers(*core.clip).empty())
        core.layers = load_animation_simulation(packages, *core.clip, core.bind);
}

// The packages something was made from, without keeping them open. Owned ones can close and open again.
struct Origin
{
    std::weak_ptr<const std::vector<Package>> packages;
    std::weak_ptr<const void> owner;
    bool owned{};
    bool closed() const { return owned ? owner.expired() : packages.expired(); }
};
struct Source
{
    Origin origin;
    std::function<std::shared_ptr<const std::vector<Package>>()> reopen;
    std::size_t package{}, asset{};
    Motion motion{};
};
} // namespace

class Rig
{
  public:
    std::shared_ptr<const Core> core;
    float cycle{};
    V3 down{0, 0, -1};
    struct Gpu
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11ShaderResourceView> vertices, influences;
        ComPtr<ID3D11ComputeShader> shader;
    };
    std::mutex mutex;
    std::vector<std::shared_ptr<const Gpu>> gpu; // one per device
    std::shared_ptr<const Gpu> on(ID3D11Device *device)
    {
        std::lock_guard lock(mutex);
        for (const auto &g : gpu)
            if (g->device.Get() == device)
                return g;
        return {};
    }
};

namespace
{
struct Holder
{
    ModelPreview model;
    std::shared_ptr<Rig> rig;
};
struct Entry
{
    Origin origin;
    std::shared_ptr<const ModelPreview> model;
    bool pending{}, fetched{};
    std::string blocker, core;
};
struct Job
{
    std::string key;
    Request request;
    std::shared_ptr<const ModelPreview> drawn;
    std::shared_ptr<const std::vector<Package>> packages; // null: closed, `reopen` opens them
    std::size_t package{}, asset{};
    Origin origin;
    std::function<std::shared_ptr<const std::vector<Package>>()> reopen;
};
// Process lifetime: workers may still run while the process ends.
struct Registry
{
    std::mutex mutex;
    std::condition_variable changed;
    std::unordered_map<std::uint64_t, Source> sources;
    std::unordered_map<std::string, Entry> entries;
    std::unordered_map<const ModelPreview *, std::weak_ptr<Holder>> holders;
    std::map<std::string, std::weak_ptr<const Core>> cores;
    std::deque<Job> jobs;
    unsigned workers{}, idle{};
    std::atomic_uint64_t revision{};
    std::atomic_size_t unfinished{}; // variant jobs queued or running
};
Registry &registry()
{
    static auto *r = new Registry;
    return *r;
}
bool same_origin(const Origin &a, const Origin &b)
{
    const auto same = [](const auto &x, const auto &y) { return !x.owner_before(y) && !y.owner_before(x); };
    return a.owned == b.owned && (a.owned ? same(a.owner, b.owner) : same(a.packages, b.packages));
}

constexpr char kSkinShader[] = R"(
struct Vertex { float3 position; uint first; float3 normal; uint count; uint2 tangent; };
struct Influence { uint bone; float weight; };
struct Bone { float4 row[3]; };
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<Influence> influences : register(t1);
StructuredBuffer<Bone> palette : register(t2);
RWByteAddressBuffer outVertices : register(u0);
RWByteAddressBuffer outTangents : register(u1);
cbuffer Range : register(b0) { uint base; uint total; uint vertexStride; uint tangentStride; };
float unpack16(uint v) { return max(float(int(v << 16) >> 16) / 32767.0, -1.0); }
uint pack16(float a, float b)
{
    int2 v = int2(round(clamp(float2(a, b), -1.0, 1.0) * 32767.0));
    return (uint(v.x) & 0xffffu) | (uint(v.y) << 16);
}
float3 direction(float3 v, float3 fallback)
{
    float n = dot(v, v);
    return n > 1e-12 ? v / sqrt(n) : fallback;
}
[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    uint i = base + id.x;
    if (i >= total)
        return;
    Vertex v = vertices[i];
    if (!v.count)
        return;
    float3 t = float3(unpack16(v.tangent.x), unpack16(v.tangent.x >> 16), unpack16(v.tangent.y));
    float3 p = 0, n = 0, d = 0;
    float sum = 0;
    for (uint k = 0; k < v.count; ++k)
    {
        Influence f = influences[v.first + k];
        Bone b = palette[f.bone];
        float3x3 m = float3x3(b.row[0].xyz, b.row[1].xyz, b.row[2].xyz);
        p += f.weight * (mul(m, v.position) + float3(b.row[0].w, b.row[1].w, b.row[2].w));
        n += f.weight * mul(m, v.normal);
        d += f.weight * mul(m, t);
        sum += f.weight;
    }
    outVertices.Store3(i * vertexStride, asuint(p / sum));
    outVertices.Store3(i * vertexStride + 28, asuint(direction(n, v.normal)));
    if (tangentStride)
    {
        d = direction(d, t);
        outTangents.Store2(i * tangentStride, uint2(pack16(d.x, d.y), (pack16(d.z, 0) & 0xffffu) | (v.tangent.y & 0xffff0000u)));
    }
}
)";
constexpr UINT kSkinGroup = 64, kVertexStride = 64;
ID3DBlob *skin_bytecode()
{
    static ID3DBlob *const code = [] {
        ID3DBlob *out = nullptr;
        ComPtr<ID3DBlob> error;
        if (FAILED(D3DCompile(kSkinShader, sizeof(kSkinShader) - 1, "animated_prop_skin", nullptr, nullptr, "main",
                              "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &error)))
        {
            load_trace(std::string("animated props: skinning shader: ") +
                       (error ? static_cast<const char *>(error->GetBufferPointer()) : "compile failed"));
            return static_cast<ID3DBlob *>(nullptr);
        }
        return out;
    }();
    return code;
}

std::shared_ptr<Core> make_core(const Job &job)
{
    const auto &packages = *job.packages;
    const auto &package = packages.at(job.package);
    const auto &asset = package.assets.at(job.asset);
    auto core = std::make_shared<Core>();
    core->bind = map_model_bind_space(package, asset);
    if (core->bind.vertices.size() != job.drawn->vertices.size())
        throw Error("model decode differs from the drawn model");
    build_streams(*core, model_metadata(package, asset), true);
    const auto refs = sequences_of(packages, package, asset);
    if (!job.request.sequence.empty())
    {
        const auto wanted = lowered(job.request.sequence);
        for (const auto &ref : refs)
            if (lowered(ref.asset->name) == wanted ||
                lowered(inspect_sequence_header(*ref.package, *ref.asset, unsigned(core->bind.bones.size())).name) ==
                    wanted)
            {
                use_clip(*core, packages, ref);
                return core;
            }
        throw Error("the model has no loaded sequence named " + job.request.sequence);
    }
    // No sequence named: hold the first one that stands like the pose the editor draws the model in.
    for (const auto &ref : refs)
    {
        try
        {
            use_clip(*core, packages, ref);
            core->loops = false;
            core->duration = 0;
            Playback play;
            const auto b = vertex_bounds(*core, evaluate(*core, 0, 0, {}, play));
            if (stands_like(b.low, b.high, job.drawn->bounds_min, job.drawn->bounds_max))
                return core;
        }
        catch (const std::exception &)
        {
        }
        core->clip.reset();
        core->layers.reset();
    }
    return core;
}
// Union of everything the rig reaches: simulated until a whole pass adds nothing visible.
Bounds motion_bounds(const Core &core, float cycle, V3 down, Bounds all, double pass)
{
    Playback play;
    const auto start = posed_bounds(core, evaluate(core, 0, cycle, down, play));
    all.take(start.low);
    all.take(start.high);
    double t = 0;
    for (bool grew = true; grew;)
    {
        const auto before = all;
        for (const double end = t + pass; t < end;)
        {
            t += kPrepareStep;
            const auto b = posed_bounds(core, evaluate(core, t, cycle, down, play));
            all.take(b.low);
            all.take(b.high);
        }
        grew = false;
        for (unsigned k = 0; k < 3; ++k)
            grew |= before.low[k] - all.low[k] > kStill || all.high[k] - before.high[k] > kStill;
        if (core.jiggles.empty())
            break; // one pass is the whole sequence
        // A spring that keeps gaining energy never settles; the engine would tear the mesh as well.
        for (unsigned k = 0; k < 3; ++k)
            if (all.high[k] - all.low[k] > 1e6f)
                throw Error("jigglebones do not settle");
    }
    return all;
}
std::string core_key(std::uint64_t guid, const Request &request)
{
    return std::to_string(guid) + '\n' + lowered(request.sequence);
}
std::shared_ptr<const Core> prepared_core(const Job &job)
{
    auto core = make_core(job);
    if (!core->clip && core->jiggles.empty())
        throw Error("nothing in the model moves");
    if (!skin_bytecode())
        throw Error("the skinning shader is unavailable");
    core->reach = motion_bounds(*core, job.request.cycle, job.request.down, {}, std::max(core->duration, kJiggleGap));
    return core;
}
std::shared_ptr<Holder> make_variant(const Job &job, const std::shared_ptr<const Core> &core)
{
    auto out = std::make_shared<Holder>();
    out->rig = std::make_shared<Rig>();
    out->rig->core = core;
    out->rig->cycle = job.request.cycle;
    out->rig->down = job.request.down;
    // Another tilt only adds how far gravity sags the jigglebones that way.
    const auto bounds = core->jiggles.empty()
                            ? core->reach
                            : motion_bounds(*core, job.request.cycle, job.request.down, core->reach, kJiggleGap);
    Playback play;
    const auto first = evaluate(*core, 0, job.request.cycle, job.request.down, play);
    out->model = *job.drawn;
    for (std::size_t v = 0; v < core->vertices.size(); ++v)
        std::tie(out->model.vertices[v].position, out->model.vertices[v].normal) = skin(*core, core->vertices[v], first);
    if (bounds.any())
        out->model.bounds_min = bounds.low, out->model.bounds_max = bounds.high;
    return out;
}
// Registry lock held: the finished entry of a key.
void store(Registry &r, Entry &entry, std::shared_ptr<Holder> made, std::string why)
{
    entry.pending = false;
    entry.blocker = std::move(why);
    if (!made)
        return;
    entry.model = std::shared_ptr<const ModelPreview>(made, &made->model);
    std::erase_if(r.holders, [](const auto &h) { return h.second.expired(); });
    r.holders[&made->model] = made;
    r.cores[entry.core] = made->rig->core;
}
void work()
{
    auto &r = registry();
    std::unique_lock lock(r.mutex);
    for (;;)
    {
        ++r.idle;
        r.changed.wait(lock, [&] { return !r.jobs.empty(); });
        --r.idle;
        auto job = std::move(r.jobs.front());
        r.jobs.pop_front();
        lock.unlock();
        std::shared_ptr<Holder> made;
        std::string why;
        const auto begin = std::chrono::steady_clock::now();
        try
        {
            if (!job.packages)
                job.packages = job.reopen();
            if (!job.packages || job.packages->at(job.package).assets.at(job.asset).guid != job.drawn->source_guid)
                throw Error("its package changed or is closed");
            made = make_variant(job, prepared_core(job));
        }
        catch (const std::exception &e)
        {
            why = e.what();
        }
        load_trace("animated props: " + job.drawn->name + " \"" + job.request.sequence + "\" " +
                   (made ? "ready in " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                            std::chrono::steady_clock::now() - begin)
                                                            .count()) + " ms"
                         : "stays static: " + why));
        lock.lock();
        // A newer catalog may have replaced the entry; its own job answers it.
        if (const auto it = r.entries.find(job.key);
            it != r.entries.end() && same_origin(it->second.origin, job.origin))
            store(r, it->second, std::move(made), std::move(why));
        job = {};
        ++r.revision;
        --r.unfinished;
    }
}
} // namespace

void register_source(std::uint64_t guid, const std::shared_ptr<const std::vector<Package>> &packages,
                     std::size_t package, std::size_t asset, const std::shared_ptr<const void> &owner,
                     std::function<std::shared_ptr<const std::vector<Package>>()> reopen)
{
    if (!guid || !packages)
        return;
    Source s{{packages, owner, bool(owner)}, std::move(reopen), package, asset, Motion::Sequence};
    try
    {
        const auto m = model_metadata(packages->at(package), packages->at(package).assets.at(asset));
        if (std::any_of(m.bones.begin(), m.bones.end(), [](const auto &b) { return b.jiggle.has_value(); }))
            s.motion = Motion::Jiggle;
    }
    catch (const std::exception &)
    {
    }
    auto &r = registry();
    std::lock_guard lock(r.mutex);
    r.sources[guid] = std::move(s);
}
Motion motion_of(std::uint64_t guid)
{
    auto &r = registry();
    std::lock_guard lock(r.mutex);
    const auto it = r.sources.find(guid);
    return it == r.sources.end() ? Motion::None : it->second.motion;
}
std::string variant_key(std::uint64_t guid, const Request &request)
{
    const auto motion = motion_of(guid);
    const bool jiggles = motion == Motion::Jiggle;
    if (motion == Motion::None || (request.sequence.empty() && !jiggles))
        return {};
    char number[96];
    std::string out = "anim=" + lowered(request.sequence);
    std::snprintf(number, sizeof(number), ",%.4g", request.sequence.empty() ? 0. : double(request.cycle));
    out += number;
    if (jiggles) // gravity turns with the entity; its yaw does not change it
    {
        std::snprintf(number, sizeof(number), ",%.3f %.3f %.3f", request.down[0] + 0., request.down[1] + 0.,
                      request.down[2] + 0.);
        out += number;
    }
    return out;
}
Variant variant(const std::string &slot, const Request &request, const std::shared_ptr<const ModelPreview> &drawn)
{
    auto &r = registry();
    const auto key = std::to_string(drawn->source_guid) + '\n' + slot, core_name = core_key(drawn->source_guid, request);
    std::unique_lock lock(r.mutex);
    const auto source = r.sources.find(drawn->source_guid);
    if (source == r.sources.end())
        return {{}, false, "its package is closed"};
    if (const auto it = r.entries.find(key);
        it != r.entries.end() && same_origin(it->second.origin, source->second.origin))
    {
        it->second.fetched |= !it->second.pending;
        return {it->second.model, it->second.pending, it->second.blocker};
    }
    const auto origin = source->second.origin;
    if (origin.closed())
        return {{}, false, "its package is closed"};
    const auto known = r.cores.find(core_name);
    auto core = known == r.cores.end() ? nullptr : known->second.lock();
    // Drop closed catalogs, and the start cycles and tilts of this sequence that no map draws any more.
    std::erase_if(r.entries, [&](const auto &e) {
        return !e.second.pending &&
               (e.second.origin.closed() ||
                (e.second.fetched && e.second.core == core_name && e.second.model.use_count() == 1));
    });
    std::erase_if(r.cores, [](const auto &c) { return c.second.expired(); });
    Job job{key,    request,
            drawn,  origin.packages.lock(),
            source->second.package, source->second.asset,
            origin, source->second.reopen};
    if (core && core->vertices.size() == drawn->vertices.size())
    {
        lock.unlock();
        std::shared_ptr<Holder> made;
        std::string why;
        try
        {
            made = make_variant(job, core);
        }
        catch (const std::exception &e)
        {
            why = e.what();
        }
        lock.lock();
        auto &entry = r.entries[key];
        if (!entry.model || !same_origin(entry.origin, origin))
        {
            entry = {origin, {}, false, false, {}, core_name};
            store(r, entry, std::move(made), std::move(why));
        }
        entry.fetched = true;
        return {entry.model, false, entry.blocker};
    }
    r.entries[key] = {origin, {}, true, false, {}, core_name};
    r.jobs.push_back(std::move(job));
    ++r.unfinished;
    if (!r.idle && r.workers < std::max(1u, std::thread::hardware_concurrency() / 2))
    {
        ++r.workers;
        std::thread(work).detach();
    }
    r.changed.notify_one();
    return {{}, true, {}};
}
std::uint64_t revision() { return registry().revision; }
std::size_t pending() { return registry().unfinished; }
std::shared_ptr<Rig> rig_of(const ModelPreview *model)
{
    auto &r = registry();
    std::lock_guard lock(r.mutex);
    const auto it = r.holders.find(model);
    if (it == r.holders.end())
        return {};
    const auto holder = it->second.lock();
    return holder ? holder->rig : nullptr;
}
namespace
{
template <class T>
ComPtr<ID3D11ShaderResourceView> stream(ID3D11Device *device, const std::vector<T> &data)
{
    D3D11_BUFFER_DESC d{};
    const T none{};
    d.ByteWidth = UINT(std::max<std::size_t>(1, data.size()) * sizeof(T));
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    d.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA init{data.empty() ? &none : data.data(), 0, 0};
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    if (SUCCEEDED(device->CreateBuffer(&d, &init, &buffer)))
        device->CreateShaderResourceView(buffer.Get(), nullptr, &view);
    return view;
}
} // namespace
bool prepare_gpu(Rig &rig, ID3D11Device *device)
{
    if (rig.on(device))
        return true;
    auto *code = skin_bytecode();
    if (!code)
        return false;
    auto g = std::make_shared<Rig::Gpu>();
    g->device = device;
    g->vertices = stream(device, rig.core->vertices);
    g->influences = stream(device, rig.core->influences);
    if (!g->vertices || !g->influences ||
        FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g->shader)))
        return false;
    std::lock_guard lock(rig.mutex);
    rig.gpu.push_back(std::move(g));
    return true;
}

struct Player::Impl
{
    struct Live
    {
        std::shared_ptr<Rig> rig;
        // Written by the evaluation while `busy`, read by the render thread otherwise.
        Playback play;
        std::vector<PreviewMatrix> palette;
        double still_since = INFINITY, evaluated = -INFINITY;
        float step{};
        bool fresh{}, failed{};
        // Render thread.
        bool shown{};
        ID3D11Buffer *vertices{}, *tangents{};
        ComPtr<ID3D11UnorderedAccessView> vertex_view, tangent_view;
        ComPtr<ID3D11Buffer> bones, range;
        ComPtr<ID3D11ShaderResourceView> bones_view;
        UINT tangent_stride{};
        void evaluate_at(double now)
        {
            fresh = false;
            step = 0;
            if (failed)
                return;
            const auto &core = *rig->core;
            // A held pose whose jigglebones came to rest stays as it is until it is hidden and shown again.
            const bool held = !core.clip || (!core.loops && now >= core.duration) || !(core.duration > 0);
            if (held && now - evaluated <= kJiggleGap && now - still_since > kJiggleGap)
            {
                evaluated = now;
                return;
            }
            try
            {
                auto next = evaluate(core, now, rig->cycle, rig->down, play);
                const float distance = palette.empty() ? 0.f : farthest_move(core, palette, next);
                if (distance > kStill || !held)
                    still_since = INFINITY;
                else if (still_since == INFINITY)
                    still_since = now;
                fresh = palette.empty() || distance > 0;
                step = distance;
                palette = std::move(next);
                evaluated = now;
            }
            catch (const std::exception &)
            {
                failed = true;
            }
        }
    };
    std::unordered_map<const Rig *, std::unique_ptr<Live>> live;
    std::vector<Live *> shown, working;
    std::vector<std::pair<const Rig *, float>> steps;
    std::mutex mutex;
    std::condition_variable changed;
    bool busy{}, stop{};
    double when{};
    std::thread worker;
    ~Impl()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        changed.notify_all();
        if (worker.joinable())
            worker.join();
    }
    void run()
    {
        std::unique_lock lock(mutex);
        for (;;)
        {
            changed.wait(lock, [&] { return stop || busy; });
            if (stop)
                return;
            lock.unlock();
            std::for_each(std::execution::par, working.begin(), working.end(),
                          [&](Live *l) { l->evaluate_at(when); });
            lock.lock();
            busy = false;
        }
    }
    static ComPtr<ID3D11UnorderedAccessView> raw_view(ID3D11Device *device, ID3D11Buffer *buffer)
    {
        D3D11_BUFFER_DESC d{};
        buffer->GetDesc(&d);
        ComPtr<ID3D11UnorderedAccessView> out;
        if (!(d.BindFlags & D3D11_BIND_UNORDERED_ACCESS))
            return out;
        D3D11_UNORDERED_ACCESS_VIEW_DESC v{};
        v.Format = DXGI_FORMAT_R32_TYPELESS;
        v.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        v.Buffer.NumElements = d.ByteWidth / 4;
        v.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        device->CreateUnorderedAccessView(buffer, &v, &out);
        return out;
    }
    bool dispatch(Live &l, ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const auto gpu = l.rig->on(device);
        if (!gpu || l.palette.empty() || !l.vertex_view)
            return false;
        if (!l.bones)
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = UINT(l.palette.size() * sizeof(PreviewMatrix));
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(PreviewMatrix);
            D3D11_BUFFER_DESC c{};
            c.ByteWidth = 16;
            c.Usage = D3D11_USAGE_DYNAMIC;
            c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            c.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device->CreateBuffer(&d, nullptr, &l.bones)) ||
                FAILED(device->CreateShaderResourceView(l.bones.Get(), nullptr, &l.bones_view)) ||
                FAILED(device->CreateBuffer(&c, nullptr, &l.range)))
            {
                l.bones.Reset();
                return false;
            }
        }
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(l.bones.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
            return false;
        std::memcpy(m.pData, l.palette.data(), l.palette.size() * sizeof(PreviewMatrix));
        context->Unmap(l.bones.Get(), 0);
        ID3D11ShaderResourceView *views[] = {gpu->vertices.Get(), gpu->influences.Get(), l.bones_view.Get()};
        ID3D11UnorderedAccessView *targets[] = {l.vertex_view.Get(), l.tangent_view.Get()};
        context->CSSetShader(gpu->shader.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 3, views);
        context->CSSetUnorderedAccessViews(0, 2, targets, nullptr);
        const auto total = UINT(l.rig->core->vertices.size());
        const UINT batch = D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION * kSkinGroup;
        for (UINT first = 0; first < total; first += batch)
        {
            if (FAILED(context->Map(l.range.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
                break;
            const UINT values[4] = {first, total, kVertexStride, l.tangent_view ? l.tangent_stride : 0};
            std::memcpy(m.pData, values, sizeof(values));
            context->Unmap(l.range.Get(), 0);
            context->CSSetConstantBuffers(0, 1, l.range.GetAddressOf());
            context->Dispatch((std::min(batch, total - first) + kSkinGroup - 1) / kSkinGroup, 1, 1);
        }
        return true;
    }
};
Player::Player() = default;
Player::~Player() = default;
Player::Player(Player &&) noexcept = default;
Player &Player::operator=(Player &&) noexcept = default;
float Player::step(const Rig *rig) const
{
    if (impl)
        for (const auto &[r, step] : impl->steps)
            if (r == rig)
                return step;
    return 0;
}
bool Player::moved() const { return impl && !impl->steps.empty(); }
void Player::show(const std::shared_ptr<Rig> &rig, ID3D11Buffer *vertices, ID3D11Buffer *tangents)
{
    if (!rig || !vertices)
        return;
    if (!impl)
        impl = std::make_unique<Impl>();
    auto &slot = impl->live[rig.get()];
    if (!slot)
    {
        slot = std::make_unique<Impl::Live>();
        slot->rig = rig;
    }
    if (slot->shown)
        return;
    slot->shown = true;
    if (slot->vertices != vertices || slot->tangents != tangents)
    {
        slot->vertices = vertices;
        slot->tangents = tangents;
        slot->vertex_view.Reset();
        slot->tangent_view.Reset();
    }
    impl->shown.push_back(slot.get());
}
void Player::finish(ID3D11Device *device, ID3D11DeviceContext *context)
{
    if (!impl || (impl->shown.empty() && impl->live.empty()))
        return;
    auto &i = *impl;
    i.steps.clear();
    std::unique_lock lock(i.mutex);
    // While an evaluation runs the last finished pose stays on screen; the frame never waits for it.
    if (!i.busy)
    {
        bool bound = false;
        for (auto *l : i.shown)
        {
            const bool rebound = !l->vertex_view;
            if (rebound)
            {
                l->vertex_view = Impl::raw_view(device, l->vertices);
                if (l->tangents)
                    l->tangent_view = Impl::raw_view(device, l->tangents);
                l->tangent_stride = sizeof(NativePropTangent);
            }
            if (l->fresh || (rebound && !l->palette.empty()))
            {
                bound |= i.dispatch(*l, device, context);
                if (l->step > 0)
                    i.steps.push_back({l->rig.get(), l->step});
            }
            l->fresh = false;
        }
        if (bound)
        {
            ID3D11ShaderResourceView *none[3]{};
            ID3D11UnorderedAccessView *targets[2]{};
            ID3D11Buffer *range = nullptr;
            context->CSSetUnorderedAccessViews(0, 2, targets, nullptr);
            context->CSSetShaderResources(0, 3, none);
            context->CSSetConstantBuffers(0, 1, &range);
            context->CSSetShader(nullptr, nullptr, 0);
        }
        // Variants no map uses any more: only this player still holds the rig.
        std::erase_if(i.live, [](const auto &l) { return !l.second->shown && l.second->rig.use_count() == 1; });
        if (!i.shown.empty())
        {
            static const auto spawn = std::chrono::steady_clock::now();
            i.when = std::chrono::duration<double>(std::chrono::steady_clock::now() - spawn).count();
            i.working = i.shown;
            i.busy = true;
            if (!i.worker.joinable())
                i.worker = std::thread([&i] { i.run(); });
            i.changed.notify_one();
        }
    }
    lock.unlock();
    for (auto *l : i.shown)
        l->shown = false;
    i.shown.clear();
}

bool stands_like(const V3 &low, const V3 &high, const V3 &reference_low, const V3 &reference_high)
{
    const V3 a = sub(high, low), b = sub(reference_high, reference_low);
    double size = 0;
    for (unsigned k = 0; k < 3; ++k)
    {
        if (!(a[k] > 0 && b[k] > 0) || !std::isfinite(a[k]) || !std::isfinite(b[k]))
            return false;
        size += std::log2(double(a[k]) / b[k]) / 3;
    }
    if (std::lround(size) != 0)
        return false;
    static constexpr unsigned orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    double best = INFINITY, upright = INFINITY;
    for (const auto &o : orders)
    {
        double off = 0;
        for (unsigned k = 0; k < 3; ++k)
            off += std::abs(std::log2(double(a[o[k]]) / b[k]) - size);
        best = std::min(best, off);
        if (o[2] == 2) // turning about the vertical axis keeps the model standing
            upright = std::min(upright, off);
    }
    // Also not upside down or sunk: the middles are on the same side of the origin plane the reference rests on.
    const double middle = (low[2] + high[2]) * .5, reference = (reference_low[2] + reference_high[2]) * .5;
    return upright <= best + 1e-6 && std::abs(middle - reference) <= b[2] * .5;
}
std::size_t jiggled_vertices(const Package &package, const Asset &asset)
{
    const auto metadata = model_metadata(package, asset);
    if (std::none_of(metadata.bones.begin(), metadata.bones.end(), [](const auto &b) {
            return b.jiggle && b.jiggle->flags & (jiggle_tip | jiggle_base);
        }))
        return 0;
    Core core;
    core.bind = map_model_bind_space(package, asset);
    build_streams(core, metadata, false);
    std::size_t out = 0;
    for (const auto &v : core.vertices)
        for (std::uint32_t k = 0; k < v.count; ++k)
            if (core.driven[core.influences[v.first + k].bone])
            {
                ++out;
                break;
            }
    return out;
}
void looping_sequences(const std::vector<Package> &packages, std::size_t package, std::size_t asset,
                       const std::function<bool(const SequenceMotion &)> &accept,
                       const std::function<bool(const SequenceMotion &)> &measure)
{
    const auto &p = packages.at(package);
    const auto &a = p.assets.at(asset);
    const auto refs = sequences_of(packages, p, a);
    std::vector<SequenceRef> loops;
    Core core;
    for (const auto &ref : refs)
    {
        try
        {
            if (core.bind.bones.empty())
            {
                core.bind = map_model_bind_space(p, a);
                if (core.bind.bones.empty())
                    return;
            }
            const auto info = inspect_sequence_header(*ref.package, *ref.asset, unsigned(core.bind.bones.size()));
            if (info.looping && !animation_additive(info) && info.frames > 1 && !info.name.empty())
                loops.push_back(ref);
        }
        catch (const std::exception &)
        {
        }
    }
    if (loops.empty())
        return;
    std::string note;
    const auto reference = model_reference_pose(packages, p, a, core.bind, note,
                                                UnplacedRig::as_stored); // null: the bind pose stands
    Bounds stands;
    for (const auto &v : (reference ? *reference : core.bind).vertices)
        stands.take(v.position);
    build_streams(core, model_metadata(p, a), false);
    const auto jiggles = core.jiggles;
    for (const auto &ref : loops)
    {
        SequenceMotion out;
        try
        {
            use_clip(core, packages, ref);
            core.jiggles.clear();
            Playback still, play;
            const auto first = evaluate(core, 0, 0, {}, still);
            const auto standing = vertex_bounds(core, first);
            if (!stands_like(standing.low, standing.high, stands.low, stands.high))
                continue;
            out.name = animation_info(*core.clip).name;
            out.duration = core.duration;
            out.low = standing.low, out.high = standing.high;
            if (measure && !measure(out))
            {
                core.jiggles = jiggles;
                continue;
            }
            Bounds all;
            const unsigned passes = jiggles.empty() ? 1 : 2; // the second pass is past the springs' start
            for (double t = 0; t < core.duration * passes; t += kPrepareStep)
            {
                core.jiggles.clear();
                const auto plain = evaluate(core, t, 0, {}, still);
                out.travel = std::max(out.travel, double(farthest_move(core, first, plain)));
                core.jiggles = jiggles;
                const auto full = jiggles.empty() ? plain : evaluate(core, t, 0, {0, 0, -1}, play);
                out.jiggle_travel = std::max(out.jiggle_travel, double(farthest_move(core, plain, full)));
                const auto b = posed_bounds(core, full);
                all.take(b.low);
                all.take(b.high);
            }
            out.low = all.low, out.high = all.high;
        }
        catch (const std::exception &)
        {
            core.jiggles = jiggles;
            continue;
        }
        core.jiggles = jiggles;
        if (out.travel > kStill && !accept(out))
            return;
    }
}
void test_animated_props()
{
    const auto need = [](bool ok, const char *what) {
        if (!ok)
            throw Error(std::string("animated props: ") + what);
    };
    // Same box turned about z stands; laid down, shrunk or sunk does not.
    need(stands_like({-10, -20, 0}, {10, 20, 100}, {-10, -20, 0}, {10, 20, 100}), "identical bounds must match");
    need(stands_like({-20, -10, 0}, {20, 10, 100}, {-10, -20, 0}, {10, 20, 100}), "a yawed model still stands");
    need(!stands_like({-10, -50, -20}, {10, 50, 20}, {-10, -20, 0}, {10, 20, 100}), "a lying model must not match");
    need(!stands_like({-.1f, -.2f, 0}, {.1f, .2f, 1}, {-10, -20, 0}, {10, 20, 100}), "a shrunk model must not match");
    // A spring released from its goal by gravity settles below it, inside its angle limit and at full length.
    Jiggle j;
    j.flags = jiggle_spring | jiggle_tip | jiggle_angle | jiggle_fixed_length;
    j.w[1] = 10, j.w[2] = 200, j.w[3] = 0;
    j.w[4] = j.w[6] = 100, j.w[5] = j.w[7] = 10, j.w[10] = .5f;
    const PreviewMatrix goal{0, 0, 1, 5, 1, 0, 0, 0, 0, 1, 0, 0}; // tip along +x
    JiggleState s;
    auto m = jiggle(j, s, goal, {0, 0, -1}, 0, true);
    need(m == goal, "a restarted jigglebone starts on its goal");
    float last = 0, most = 0;
    for (int k = 0; k < 1200; ++k)
    {
        last = m[10];
        m = jiggle(j, s, goal, {0, 0, -1}, 1.f / 60, false);
        most = std::max(most, std::acos(std::clamp(m[2], -1.f, 1.f)));
        need(std::abs(length(sub(s.tip, s.base)) - 10) < 1e-3f, "a fixed length must hold");
    }
    need(m[10] < -.01f && std::abs(m[10] - last) < 1e-4f, "gravity must sag the tip and the spring must settle");
    need(most <= .5f + 1e-2f, "the angle limit must hold");
    // Motion of the parent swings the tip behind it.
    auto pushed = goal;
    pushed[7] += 20;
    m = jiggle(j, s, pushed, {0, 0, -1}, 1.f / 60, false);
    need(m[6] < -.05f, "a moved bone must leave its tip behind");
}
} // namespace rsr::map::animated
