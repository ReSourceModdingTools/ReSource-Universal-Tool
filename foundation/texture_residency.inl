// Private scheduling and upload implementation for texture_streaming.cpp.
// DXGI already includes completed allocations. Subtract the tracked portion
// once, then charge the entire outstanding ledger, including post-sample work.
void sample(State &s)
{
    ComPtr<IDXGIAdapter3> a3;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    const auto tracked = resident.load();
    if (!s.adapter)
        return;
    if (FAILED(s.adapter.As(&a3)) || FAILED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) ||
        !info.Budget)
    {
        DXGI_ADAPTER_DESC desc{};
        if (FAILED(s.adapter->GetDesc(&desc)))
            return;
        info.Budget = desc.DedicatedVideoMemory;
    }
    usage = info.CurrentUsage;
    budget = info.Budget;
    const auto reserve = std::max<Bytes64>(512ull << 20, info.Budget / 10);
    const auto external = info.CurrentUsage - std::min(tracked, info.CurrentUsage);
    const auto available = info.Budget - std::min(info.Budget, reserve);
    const auto limit = available - std::min(available, external);
    allowance = limit;
    const auto margin = std::min<Bytes64>(128ull << 20, available / 20);
    const auto used = committed.load();
    if (used > limit)
        restricted = true;
    else if (used + margin <= limit)
        restricted = false;
}
// Called with the candidate allocation already reserved.
bool admitted()
{
    if (restricted.load())
        return false;
    const auto limit = allowance.load();
    if (committed.load() <= limit)
        return true;
    if (limit)
        restricted = true;
    return false;
}
void enqueue(Job job)
{
    auto &s = st();
    {
        std::lock_guard lock(s.qm);
        s.jobs.push(std::move(job));
        ++queued;
    }
    s.cv.notify_all();
}
void publish_later(const Handle &p, Image image, unsigned dim, Kind kind)
{
    auto &s = st();
    std::lock_guard lock(s.pm);
    s.ready.push_back({p, std::move(image), dim, kind});
    ++waiting;
}
Image full_locked(Slot &p)
{
    if (p.full)
        return p.full;
    if (p.visible_dim == p.src_dim())
        return p.current;
    if (p.ready)
        return p.ready;
    return {};
}
void read_image(Slot &p, Allocation &image, unsigned dim)
{
    const CompanionReadScope companion_reads; // one open per STARPAK while streaming reads overlap
    auto data = p.reread();
    const View v{data};
    if (v.u32(132) != 3 || v.u32(136) || v.u32(140) != 1 || v.u32(16) != p.shape.w || v.u32(12) != p.shape.h ||
        std::max(1u, v.u32(28)) != p.shape.mips || v.u32(128) != p.shape.format)
        throw Error("Streaming DDS layout changed");
    auto up = upload_dds(p.device.Get(), data, false, false, dim == p.src_dim() ? 0 : dim);
    image.finish(up);
}
// Both callers hold full_upload until the result is visible under m.
// The UI only moves ready to current. It never waits on the upload gate.
Image pin(const Handle &slot)
{
    auto &p = *slot;
    std::lock_guard gate(p.full_upload);
    Image image;
    {
        std::lock_guard lock(p.m);
        if (auto existing = full_locked(p))
            return p.full = existing;
        image = p.reserve_full(false);
    }
    if (!image->view)
        read_image(p, *image, p.src_dim());
    add_key(slot, image->view.Get());
    std::lock_guard lock(p.m);
    return p.full = image;
}
void execute(const Job &j)
{
    auto &p = *j.slot;
    const bool pin_job = j.kind == Kind::full;
    try
    {
        if (pin_job)
        {
            pin(j.slot);
            std::lock_guard lock(p.m);
            p.pin_busy = false;
            p.pin_retry = {};
            return;
        }
        if (j.kind == Kind::pressure && p.wanted.load() > p.base_dim)
        {
            std::lock_guard lock(p.m);
            pressure_pending -= p.savings();
            p.busy = false;
            return;
        }
        Image image = j.image;
        const bool full = j.dim == p.src_dim();
        std::unique_lock gate(p.full_upload, std::defer_lock);
        if (full)
        {
            gate.lock();
            std::lock_guard lock(p.m);
            if (p.full)
                image = p.full;
        }
        if (!image->view)
        {
            read_image(p, *image, j.dim);
            add_key(j.slot, image->view.Get());
        }
        if (full)
        {
            std::lock_guard lock(p.m);
            p.ready = image;
        }
        publish_later(j.slot, image, j.dim, j.kind);
    }
    catch (...)
    {
        std::lock_guard lock(p.m);
        if (j.kind == Kind::pressure)
            pressure_pending -= p.savings();
        if (!pin_job)
            p.ready.reset();
        (pin_job ? p.pin_busy : p.busy) = false;
        (pin_job ? p.pin_retry : p.retry).fail();
    }
}
void worker()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    auto &s = st();
    for (;;)
    {
        Job j;
        {
            std::unique_lock lock(s.qm);
            s.cv.wait(lock, [&] { return s.stop || (!s.paused && !s.jobs.empty()); });
            if (s.stop)
                return;
            j = s.jobs.top();
            s.jobs.pop();
            ++running;
            --queued;
        }
        execute(j);
        --running;
    }
}
// Coordinator only. Scheduling an eviction never changes the visible image.
void retire(const Handle &p)
{
    if (p->automatic)
    {
        pressure_pending += p->savings();
        enqueue({p, std::make_shared<Allocation>(p->shape.bytes(base_cap()), false), p->base_dim, Kind::pressure,
                 UINT_MAX - 1});
    }
    else
        publish_later(p, p->base, p->base_dim, Kind::change);
    p->busy = true;
}
void reclaim(State &s)
{
    std::list<Swap> done;
    {
        std::lock_guard lock(s.pm);
        const auto frame = s.frame.load();
        while (!s.retired.empty() && s.retired.front().release_at <= frame && done.size() < 64)
            done.splice(done.end(), s.retired, s.retired.begin());
    }
    // Last releases (including cancelled uploads) run outside every lock. The final Allocation release drops its
    // view key (drop_view_key), whichever owner releases it last.
    for (auto &item : done)
        if (item.kind == Kind::pressure)
            pressure_pending -= item.slot->savings();
}
void pressure(std::vector<Weak> &autos, double t)
{
    static const auto fake = mib("RSR_TEXTURE_PRESSURE_BUDGET_MB");
    const auto b = fake ? std::min(fake, budget.load()) : budget.load();
    // Preserve the independent 85% idle eviction policy. Admission never evicts.
    const auto limit = b / 20 * 17;
    const auto use = fake ? std::max(usage.load(), resident.load()) : usage.load();
    const auto excess = b && use > limit ? use - limit : 0;
    std::vector<Handle> idle;
    std::erase_if(autos, [&](auto &weak) {
        auto p = weak.lock();
        if (!p || !p->automatic)
            return true;
        std::lock_guard lock(p->m);
        if (p->busy || p->full == p->current)
            return false;
        if (p->wanted.exchange(0) > p->base_dim)
            p->last = t;
        if (excess && t - p->last >= 2.)
            idle.push_back(std::move(p));
        return false;
    });
    std::sort(idle.begin(), idle.end(), [](auto &a, auto &b) { return a->last < b->last; });
    unsigned count = 0;
    for (auto &p : idle)
    {
        if (pressure_pending >= excess || count >= 16)
            break;
        std::lock_guard lock(p->m);
        if (!p->automatic || p->full == p->current || p->busy || p->wanted > p->base_dim || p->retry.after > t)
            continue;
        retire(p);
        ++count;
    }
}
struct Demand
{
    Handle p;
    unsigned wanted;
};
void schedule(State &s, std::vector<Weak> &active, double t)
{
    std::vector<Demand> order;
    bool busy = false;
    std::erase_if(active, [&](auto &weak) {
        auto p = weak.lock();
        if (!p)
            return true;
        // Preserve renewed demand until a pending downgrade has been published
        // or cancelled. A repeated budget-limited request can still settle.
        std::lock_guard lock(p->m);
        auto w = p->busy ? p->wanted.load() : p->wanted.exchange(0);
        p->evaluated = w;
        if (w > p->base_dim)
        {
            if (w >= p->held || t - p->peak >= .5)
            {
                p->held = w;
                p->peak = t;
            }
            p->last = t;
        }
        if (t - p->last >= 5. && p->visible_dim == p->base_dim)
        {
            if (!p->busy)
            {
                p->active = false;
                if (p->wanted > p->base_dim)
                    activate(*p);
                return true;
            }
        }
        order.push_back({std::move(p), w});
        return false;
    });
    std::sort(order.begin(), order.end(), [](auto &a, auto &b) {
        if (bool(a.wanted) != bool(b.wanted))
            return bool(a.wanted);
        const auto x = std::min(a.wanted, a.p->full_dim), y = std::min(b.wanted, b.p->full_dim);
        return x != y ? x > y : a.p->last > b.p->last;
    });
    unsigned shortfall = 0;
    for (auto &[p, w] : order)
    {
        const unsigned current = p->visible_dim;
        const auto want = t - p->last < 5. ? p->held : 0u;
        unsigned target = p->base_dim;
        if (want > target)
        {
            target = p->full_dim;
            while (target / 2 >= want && target / 2 > p->base_dim)
                target /= 2;
            target = p->shape.dim(target);
        }
        if (w > p->base_dim && current < target)
            ++shortfall;
        if (target >= current)
            p->above = t;
        std::lock_guard lock(p->m);
        if (p->busy || current != p->visible_dim)
            continue;
        if (target == current)
            continue;
        if (target < current && want && t - p->above <= 2.)
            continue;
        if (target == p->base_dim)
        {
            retire(p);
            continue;
        }
        if (p->retry.after > t)
        {
            busy |= target > current && p->retry.failures < residency_retries();
            continue;
        }
        if (target == p->src_dim() && p->full)
        {
            publish_later(p, p->full, target, Kind::change);
        }
        else
        {
            if (target == p->src_dim() && p->pin_busy)
                continue;
            const bool upgrade = target > current;
            if (upgrade)
            {
                if (restricted.load())
                    continue;
                // Respect explicit caps and fit the new allocation alongside its
                // current chain until the UI has published and retired the old view.
                const auto available = allowance.load();
                const auto used = committed.load();
                auto room = available - std::min(available, used);
                if (s.limit)
                    room = std::min(room, s.limit - std::min(s.limit, upgrades.load()));
                while (target > current && p->shape.bytes(target) > room)
                    target /= 2;
                if (target <= current)
                    continue; // admission cannot cause a downgrade
                target = p->shape.dim(target);
            }
            auto image = target == p->src_dim() ? p->reserve_full(true)
                                                : std::make_shared<Allocation>(p->shape.bytes(target), true);
            if (upgrade && !admitted())
                continue;
            enqueue({p, image, target, Kind::change, (w ? 1u << 24 : 0u) + std::min(w, p->full_dim)});
        }
        p->busy = true;
    }
    below = shortfall;
    unsettled = busy;
}
void coordinator()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    auto &s = st();
    double next = now() + 1.;
    std::vector<Weak> autos, active;
    const void *cursor = nullptr;
    for (;;)
    {
        {
            std::unique_lock lock(s.qm);
            if (s.stop)
                return;
            if (s.paused)
                s.cv.wait(lock, [&] { return s.stop || !s.paused; });
            if (s.stop)
                return;
        }
        reclaim(s);
        const auto t = now();
        std::list<Weak> added, woken;
        {
            std::lock_guard lock(s.m);
            added.swap(s.added);
        }
        autos.insert(autos.end(), added.begin(), added.end());
        if (t >= next)
        {
            sample(s);
            next = now() + 1.;
            pressure(autos, t);
        }
        // Resume by key so concurrent registration never invalidates the cursor.
        {
            std::lock_guard lock(s.m);
            auto it = cursor ? s.keys.upper_bound(cursor) : s.keys.begin();
            for (unsigned n = 0; n < 32 && it != s.keys.end(); ++n)
            {
                cursor = it->first;
                if (it->second.expired())
                    it = s.keys.erase(it);
                else
                    ++it;
            }
            if (it == s.keys.end())
                cursor = nullptr;
        }
        unsettled = true;
        dirty.exchange(0);
        {
            std::lock_guard lock(s.m);
            woken.swap(s.activated);
        }
        active.insert(active.end(), woken.begin(), woken.end());
        schedule(s, active, t);
        std::unique_lock lock(s.qm);
        s.cv.wait_for(lock, std::chrono::milliseconds(20), [&] { return s.stop || s.paused || dirty.load() != 0; });
    }
}
void ensure_workers(ID3D11Device *device)
{
    auto &s = st();
    std::lock_guard lock(s.qm);
    if (!s.threads.empty())
        return;
    ComPtr<IDXGIDevice> dx;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dx))))
        (void)dx->GetAdapter(&s.adapter);
    s.publish_cap = mib("RSR_TEX_PUBLISH_MB", 64);
    s.limit = mib("RSR_TEXTURE_BUDGET_MB");
    // Sample before the first admission. Otherwise a cold load starts with
    // zero allowance and unnecessarily reads the first textures twice.
    sample(s);
    D3D11_FEATURE_DATA_THREADING threading{};
    const bool concurrent =
        SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof threading)) &&
        threading.DriverConcurrentCreates;
    // Keep headroom for decode and rendering. Scale concurrent resource
    // creation only on drivers that can perform it in parallel.
    const unsigned ceiling = concurrent && budget.load() >= (8ull << 30) ? 6u : 3u;
    const auto count = std::clamp(
        unsigned(double(std::thread::hardware_concurrency()) * rsr::runtime_setting("textureDecodeCpuShare", 0.25)), 1u,
        ceiling);
    s.threads.emplace_back(coordinator);
    for (unsigned i = 0; i < count; ++i)
        s.threads.emplace_back(worker);
}
