// Residency policy runs on a background coordinator. Only frame_tick publishes
// raw pointers. The coordinator releases the old references four ticks later.
#include "engine/texture_streaming.hpp"
#include "formats/file_stat_cache.hpp"
#include "formats/settings.hpp"
#include "engine/texture_streaming_internal.hpp"
#include "foundation/map_parallel.hpp"
#include <windows.h>
#include <dxgi1_4.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <list>
#include <mutex>
#include <queue>
#include <vector>
#include <thread>
#include <map>
#include <utility>

namespace rsr::tex_stream
{
using Microsoft::WRL::ComPtr;
using SRV = ID3D11ShaderResourceView;
using Bytes64 = std::uint64_t;
// Auto mode: full-res bytes admitted as auto_full; refunded on demotion / slot destruction.
std::atomic<std::uint64_t> g_auto_total{0};
namespace
{
double now()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
Bytes64 mib(const char *name, Bytes64 fallback = 0)
{
    const char *v = rsr::env_setting(name);
    const auto n = v ? std::atoll(v) : 0;
    return (n > 0 ? Bytes64(n) : fallback) << 20;
}
bool forced_mode()
{
    static const bool forced = [] {
        const char *e = rsr::env_setting("RSR_TEXTURE_STREAMING");
        return e && *e == '1';
    }();
    return forced;
}
std::atomic<bool> explicit_mode{false}, requested{false};
std::atomic<Bytes64> resident{}, potential{}, committed{}, upgrades{}, pressure_pending{};
std::atomic<unsigned> queued{}, running{}, waiting{}, demoted{}, below{}, slot_count{};
std::atomic<Bytes64> usage{}, budget{}, allowance{};
std::atomic<bool> restricted{}, unsettled{};
std::atomic<unsigned> dirty{};
// Largest mip dimension kept resident before full residency is granted (setting textureStreamingBaseMip).
unsigned base_cap()
{
    static const unsigned value = unsigned((std::max)(1.0, rsr::runtime_setting("textureStreamingBaseMip", 256)));
    return value;
}
// Failed residency uploads retried per texture before it stays at its base mip (setting textureResidencyRetries).
unsigned residency_retries()
{
    static const unsigned value = unsigned((std::max)(0.0, rsr::runtime_setting("textureResidencyRetries", 5)));
    return value;
}

// Removes a view's demand key before the view is released, so a reused SRV address never resolves to the old slot.
void drop_view_key(const void *view);
// committed includes reservations from enqueue through final release. resident
// includes only completed uploads. Aliases (base/current/full) share a charge.
struct Allocation
{
    ComPtr<SRV> view;
    Bytes64 bytes;
    bool upgrade;
    Allocation(Bytes64 n, bool up) : bytes(n), upgrade(up)
    {
        committed += n;
        if (upgrade)
            upgrades += n;
    }
    ~Allocation()
    {
        if (view)
        {
            drop_view_key(view.Get());
            view.Reset();
            resident -= bytes;
        }
        if (upgrade)
            upgrades -= bytes;
        committed -= bytes;
    }
    void finish(GpuTexture &t)
    {
        if (!t.view || t.bytes != bytes)
            throw Error("Streaming DDS payload changed");
        view = std::move(t.view);
        resident += bytes;
    }
};
using Image = std::shared_ptr<Allocation>;
struct Shape
{
    unsigned w, h, mips, format;
    unsigned skip(unsigned cap) const { return dds_cap_skip(w, h, mips, dds_format_is_block(format), cap); }
    unsigned dim(unsigned cap) const { return std::max(w, h) >> skip(cap); }
    Bytes64 bytes(unsigned cap) const { return mip_payload(format, w, h, mips, skip(cap)); }
};
struct Retry
{
    unsigned failures = 0;
    double after = 0;
    void fail() { after = now() + std::min(30., 0.5 * (1u << std::min(++failures, 6u))); }
};
}
struct Slot : std::enable_shared_from_this<Slot>
{
    ComPtr<ID3D11Device> device;
    std::function<std::vector<std::uint8_t>()> reread;
    Shape shape{};
    unsigned full_dim = 0, base_dim = 0;
    Bytes64 full_bytes = 0, auto_charge = 0;
    Bytes64 savings() const { return full_bytes - shape.bytes(base_cap()); }
    std::atomic<SRV *> raw{};
    std::atomic<unsigned> wanted{}, visible_dim{}, evaluated{};
    std::atomic<bool> automatic{}, active{};
    // Coordinator only
    double last = -1e9, peak = -1e9, above = -1e9;
    unsigned held = 0;
    // No uploads, final releases or file I/O under m.
    std::mutex m;
    std::mutex full_upload; // workers only, never held by frame_tick
    Image base, current, ready, full;
    std::weak_ptr<Allocation> pending_full; // share one reservation across pins and upgrades
    unsigned src_dim() const { return std::max(shape.w, shape.h); }
    Image reserve_full(bool upgrade)
    {
        if (auto image = pending_full.lock())
            return image;
        auto image = std::make_shared<Allocation>(shape.bytes(0), upgrade);
        pending_full = image;
        return image;
    }
    bool busy = false, pin_busy = false;
    Retry retry, pin_retry;
    ~Slot()
    {
        if (auto_charge)
            g_auto_total -= auto_charge;
        if (full_bytes)
        {
            potential -= full_bytes;
            --slot_count;
        }
    }
};
namespace
{
using Handle = std::shared_ptr<Slot>;
using Weak = std::weak_ptr<Slot>;
enum class Kind
{
    change,
    pressure,
    full
};
struct Job
{
    Handle slot;
    Image image;
    unsigned dim;
    Kind kind;
    unsigned priority;
    bool operator<(const Job &b) const { return priority < b.priority; }
};
struct Swap
{
    Handle slot;
    Image image;
    unsigned dim;
    Kind kind;
    Bytes64 release_at = 0;
};
rsr::map::PoolQueue::Job next_job();
struct State
{
    std::mutex m;
    std::map<const void *, Weak> keys;
    bool keys_closed = false; // set on shutdown; allocations outliving State skip key removal
    std::list<Weak> added, activated;
    std::mutex qm;
    std::condition_variable cv;
    std::priority_queue<Job, std::deque<Job>> jobs;
    std::thread coordinator;
    rsr::map::PoolQueue queue{next_job, true};
    bool stop = false, paused = false;
    ComPtr<IDXGIAdapter> adapter; // not the device: the streamer outlives the devices that use it
    Bytes64 limit = 0;
    Bytes64 publish_cap = 0;
    std::mutex pm;
    std::list<Swap> ready, retired;
    std::atomic<Bytes64> frame{};
    ~State()
    {
        {
            std::lock_guard lock(m);
            keys_closed = true;
        }
        {
            std::lock_guard lock(qm);
            stop = true;
        }
        cv.notify_all();
        queue.close();
        if (coordinator.joinable())
            coordinator.join();
    }
};
State &st()
{
    static State s;
    return s;
}
void add_key(const Handle &p, const void *key)
{
    auto &s = st();
    std::lock_guard lock(s.m);
    s.keys[key] = p;
}
// Never called with s.m held: only Weak handles are touched under s.m, so no Allocation dies inside it.
void drop_view_key(const void *view)
{
    static std::atomic<bool> closed{};
    if (closed.load(std::memory_order_acquire))
        return;
    auto &s = st();
    std::lock_guard lock(s.m);
    if (s.keys_closed)
    {
        closed.store(true, std::memory_order_release);
        return;
    }
    s.keys.erase(view);
}
Handle lookup(const void *key)
{
    auto &s = st();
    std::lock_guard lock(s.m);
    auto it = s.keys.find(key);
    return it == s.keys.end() ? Handle{} : it->second.lock();
}
void activate(Slot &p)
{
    if (p.active.exchange(true))
        return;
    auto &s = st();
    std::lock_guard lock(s.m);
    s.activated.push_back(p.weak_from_this());
}
void demand(Slot &p, unsigned dim)
{
    auto old = p.wanted.load(std::memory_order_relaxed);
    while (old < dim && !p.wanted.compare_exchange_weak(old, dim))
    {
    }
    if (dim <= p.base_dim || p.automatic.load())
        return;
    if (!p.active.load())
        activate(p);
    if (old < dim && dim > p.evaluated.load() && p.visible_dim.load() < std::min(dim, p.full_dim))
    {
        // Coalesce a burst of new visible mip requests into one coordinator wake.
        if (dirty.fetch_add(1) == 0)
            st().cv.notify_all();
    }
}

#include "foundation/texture_residency.inl"
}
bool enabled()
{
    static const bool on = [] {
        const char *e = rsr::env_setting("RSR_TEXTURE_STREAMING");
        return !(e && *e == '0');
    }();
    return on;
}
bool active()
{
    return slot_count.load() != 0;
}
void hibernate(bool suspend)
{
    auto &s = st();
    {
        std::lock_guard lock(s.qm);
        s.paused = suspend;
        s.queue.ready(suspend ? 0 : s.jobs.size());
    }
    s.cv.notify_all();
}
unsigned busy_workers()
{
    auto &s = st();
    std::lock_guard lock(s.qm);
    return s.paused ? 0u : unsigned(s.queue.running());
}
ID3D11ShaderResourceView *slot_srv(Slot *p)
{
    if (!explicit_mode.load(std::memory_order_relaxed))
        demand(*p, UINT_MAX);
    return p->raw.load(std::memory_order_acquire);
}
const void *key_of(const GpuTexture &t)
{
    return t.stream.get();
}
void request_slot(Slot *p, unsigned dim)
{
    if (!p)
        return;
    if (!requested.load(std::memory_order_relaxed))
        requested.store(true, std::memory_order_relaxed);
    if (!explicit_mode.load(std::memory_order_relaxed))
        explicit_mode.store(true, std::memory_order_relaxed);
    demand(*p, dim);
}
void request(const void *key, unsigned dim)
{
    if (key)
        request_slot(lookup(key).get(), dim);
}

GpuTexture make_streamed(ID3D11Device *device, std::span<const std::uint8_t> dds, unsigned cap,
                         std::function<std::vector<std::uint8_t>()> reread)
{
    View v{dds};
    v.require(0, 148);
    const Shape shape{v.u32(16), v.u32(12), std::max(1u, v.u32(28)), v.u32(128)};
    if (!enabled() || !device || v.u32(132) != 3 || v.u32(136) || v.u32(140) != 1 || shape.mips > D3D11_REQ_MIP_LEVELS ||
        shape.dim(cap) <= shape.dim(base_cap()))
        return upload_dds(device, dds, false, false, cap);
    ensure_workers(device);
    const auto bytes = shape.bytes(cap);
    // Reserve before testing so concurrent creators cannot spend the same headroom.
    auto image = std::make_shared<Allocation>(bytes, false);
    const bool af = !forced_mode() && admitted();
    if (!af)
        image = std::make_shared<Allocation>(shape.bytes(base_cap()), false);
    auto out = upload_dds(device, dds, false, false, af ? cap : base_cap());
    image->finish(out);
    auto p = std::make_shared<Slot>();
    p->device = device;
    p->reread = std::move(reread);
    p->shape = shape;
    p->full_dim = shape.dim(cap);
    p->base_dim = shape.dim(base_cap());
    p->current = image;
    p->raw = image->view.Get();
    p->visible_dim = shape.dim(af ? cap : base_cap());
    p->automatic = af;
    if (af)
    {
        p->last = now();
        p->auto_charge = bytes;
        g_auto_total += bytes;
    }
    else
    {
        p->base = image;
        out.view = image->view;
    }
    p->full_bytes = bytes;
    potential += bytes;
    ++slot_count;
    {
        auto &s = st();
        std::lock_guard lock(s.m);
        s.keys[p.get()] = p;
        s.keys[image->view.Get()] = p;
        if (af)
            s.added.push_back(p);
    }
    out.stream = p;
    const unsigned skip = shape.skip(cap);
    out.width = std::max(1u, shape.w >> skip);
    out.height = std::max(1u, shape.h >> skip);
    out.mips = shape.mips - skip;
    return out;
}

bool holds_every_mip(const GpuTexture &t)
{
    return t.stream && t.stream->automatic.load();
}

void frame_tick()
{
    if (!enabled())
        return;
    static double last = -1, last_request = -1e9;
    const double t = now();
    if (t - last < .004)
        return;
    last = t;
    if (requested.exchange(false))
        last_request = t;
    else if (t - last_request > 2.)
        explicit_mode = false;
    auto &s = st();
    const auto frame = ++s.frame;
    if (!waiting)
        return;
    Bytes64 published = 0;
    std::unique_lock lock(s.pm, std::try_to_lock);
    if (!lock)
        return;
    for (unsigned i = 0; i < 32 && !s.ready.empty() && now() - t < .0002; ++i)
    {
        auto &item = s.ready.front();
        auto &p = *item.slot;
        // As before, allow one oversized chain alone so it cannot starve.
        if (published && published + item.image->bytes > s.publish_cap)
            break;
        std::unique_lock slot_lock(p.m, std::try_to_lock);
        if (!slot_lock)
        {
            s.ready.splice(s.ready.end(), s.ready, s.ready.begin());
            continue;
        }
        const bool pressure = item.kind == Kind::pressure;
        const auto wanted = p.wanted.load();
        if (item.dim >= p.visible_dim || (wanted <= item.dim && !(pressure && p.full == p.current)))
        {
            published += item.image->bytes;
            p.current.swap(item.image);
            p.raw.store(p.current->view.Get(), std::memory_order_release);
            p.visible_dim = item.dim;
            if (pressure)
            {
                p.base = p.current;
                g_auto_total -= std::exchange(p.auto_charge, 0ull);
                ++demoted;
                p.automatic = false;
            }
        }
        if (p.ready)
            p.pending_full.reset();
        p.ready.reset(); // still owned by current or the deferred release list
        p.busy = false;
        p.retry = {};
        item.release_at = frame + 4;
        s.retired.splice(s.retired.end(), s.ready, s.ready.begin());
        --waiting;
    }
}

void request_full_view(const GpuTexture &t)
{
    if (!t.stream)
        return;
    auto &p = *t.stream;
    std::lock_guard lock(p.m);
    if (auto image = full_locked(p))
    {
        p.full = image;
        return;
    }
    if (p.pin_busy || p.pin_retry.after > now())
        return;
    enqueue({t.stream, p.reserve_full(false), p.src_dim(), Kind::full, UINT_MAX});
    p.pin_busy = true;
}
ComPtr<SRV> poll_full_view(const GpuTexture &t)
{
    if (!t.stream)
        return t.view;
    auto &p = *t.stream;
    std::unique_lock lock(p.m, std::try_to_lock);
    if (lock)
        if (auto image = full_locked(p))
            return image->view;
    return {};
}
ComPtr<ID3D11ShaderResourceView> pin_full_view(const GpuTexture &texture)
{
    if (!texture.stream)
        return texture.view;
    return pin(texture.stream)->view;
}
ComPtr<ID3D11ShaderResourceView> hold_texture(const GpuTexture &t)
{
    if (!t.stream)
        return t.view;
    std::lock_guard l(t.stream->m);
    return t.stream->current->view;
}
ComPtr<SRV> hold_view(SRV *v)
{
    if (!v)
        return {};
    if (auto p = lookup(v))
    {
        std::lock_guard lock(p->m);
        return p->current->view;
    }
    return ComPtr<SRV>(v);
}
bool settled()
{
    return !unsettled && !dirty && !queued && !running && !waiting;
}
Stats stats()
{
    return {resident.load(), potential.load(), queued.load() + waiting.load(),
            running.load(),  usage.load(),     budget.load(),
            demoted.load(),  below.load()};
}
}