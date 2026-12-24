#include "kernel.hpp"
#include "trace.hpp"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace npci
{
namespace
{
std::uint64_t mix(std::uint64_t& state)
{
    // splitmix64
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

std::uint64_t hash_text(std::string_view text)
{
    // FNV-1a
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const char c : text)
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    return hash;
}

std::uint64_t rotl(std::uint64_t value, int by)
{
    return (value << by) | (value >> (64 - by));
}
} // namespace

Random::Random(std::uint64_t seed)
{
    for (std::uint64_t& word : state_)
        word = mix(seed);
}

std::uint64_t Random::next()
{
    // xoshiro256**
    const std::uint64_t result = rotl(state_[1] * 5, 7) * 9;
    const std::uint64_t t = state_[1] << 17;
    state_[2] ^= state_[0];
    state_[3] ^= state_[1];
    state_[1] ^= state_[2];
    state_[0] ^= state_[3];
    state_[2] ^= t;
    state_[3] = rotl(state_[3], 45);
    return result;
}

double Random::real()
{
    return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
}

double Random::range(double low, double high)
{
    return low + (high - low) * real();
}

std::size_t Random::index(std::size_t count)
{
    return count ? static_cast<std::size_t>(real() * static_cast<double>(count)) % count : 0;
}

bool Random::chance(double probability)
{
    if (probability <= 0)
        return false;
    if (probability >= 1)
        return true;
    return real() < probability;
}

bool read_kernel_settings(std::string_view text_in, KernelSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text_in, json, error))
    {
        problems.push_back(error);
        return false;
    }
    report_unknown_keys(json,
                        {"format", "seed", "headroom_share", "smoothing", "relevance_weight", "age_weight",
                         "worker_share"},
                        "kernel.json", problems);
    std::int64_t seed = 0;
    if (const Json* const found = member(json, "seed"); found && number_of(*found, seed))
        out.seed = static_cast<std::uint64_t>(seed);
    real(json, "headroom_share", out.headroom_share);
    real(json, "smoothing", out.smoothing);
    if (out.headroom_share < 0 || out.headroom_share > 1)
    {
        problems.push_back("kernel.json: headroom_share is a share, 0 to 1");
        out.headroom_share = std::clamp(out.headroom_share, 0.0, 1.0);
    }
    if (out.smoothing <= 0 || out.smoothing > 1)
    {
        problems.push_back("kernel.json: smoothing is above 0 and at most 1");
        out.smoothing = 1;
    }
    real(json, "relevance_weight", out.relevance_weight);
    real(json, "age_weight", out.age_weight);
    real(json, "worker_share", out.worker_share);
    if (out.relevance_weight < 0 || out.age_weight < 0)
    {
        problems.push_back("kernel.json: relevance_weight and age_weight are 0 or more");
        out.relevance_weight = std::max(0.0, out.relevance_weight);
        out.age_weight = std::max(0.0, out.age_weight);
    }
    if (out.worker_share < 0 || out.worker_share > 1)
    {
        problems.push_back("kernel.json: worker_share is a share, 0 to 1");
        out.worker_share = std::clamp(out.worker_share, 0.0, 1.0);
    }
    return true;
}

// What the workers and the game's thread share. The workers keep it alive, so a kernel can go while 1 still ends.
struct Kernel::Pool
{
    struct Waiting
    {
        std::string layer;
        Background work;
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable idle;
    std::deque<Waiting> waiting;
    std::deque<Result> ready;
    std::vector<std::thread> threads;
    std::size_t running = 0;
    bool stop = false;
    std::string fault;
};

Kernel::Kernel() : pool_(std::make_shared<Pool>())
{
}

Kernel::~Kernel()
{
    if (!process_is_ending())
    {
        stop();
        return;
    }
    // The process is closing: the workers no longer exist, and 1 may have held the lock. Nothing is waited for.
    for (std::thread& thread : pool_->threads)
        if (thread.joinable())
            thread.detach();
}

void Kernel::configure(const KernelSettings& settings)
{
    if (settings.seed != settings_.seed)
        streams_.clear();
    const bool workers_change = settings.worker_share != settings_.worker_share;
    settings_ = settings;
    // The waiting work stays; the next add_background or work() starts the new number of workers.
    if (workers_change && !pool_->threads.empty())
        end_workers();
}

const KernelSettings& Kernel::settings() const
{
    return settings_;
}

Random& Kernel::stream(std::string_view name, std::uint64_t key)
{
    const auto found = streams_.find(std::pair<std::uint64_t, std::string>(key, std::string(name)));
    if (found != streams_.end())
        return found->second;
    std::uint64_t state = settings_.seed;
    std::uint64_t seed = mix(state) ^ hash_text(name);
    seed = mix(seed) ^ key;
    return streams_.emplace(std::pair<std::uint64_t, std::string>(key, std::string(name)), Random(mix(seed)))
        .first->second;
}

void Kernel::forget(std::uint64_t key)
{
    for (auto stream = streams_.begin(); stream != streams_.end();)
        stream = stream->first.first == key ? streams_.erase(stream) : std::next(stream);
}

void Kernel::listen(Listener listener)
{
    listeners_.push_back(std::move(listener));
}

void Kernel::hand_out(const Event& event)
{
    // By index: a listener may add a listener.
    for (std::size_t i = 0; i < listeners_.size(); ++i)
        listeners_[i](event);
}

// The event and then, before anything else that waits, what its listeners said that cannot wait.
void Kernel::hand_out_now(const Event& event)
{
    hand_out(event);
    while (!urgent_.empty())
    {
        const Event next = std::move(urgent_.front());
        urgent_.pop_front();
        hand_out(next);
    }
}

void Kernel::tracer(Listener tracer)
{
    tracer_ = std::move(tracer);
}

bool Kernel::tracing() const
{
    return static_cast<bool>(tracer_);
}

void Kernel::trace(const Event& row) const
{
    if (!tracer_)
        return;
    if (row.time != 0)
        return tracer_(row);
    Event now = row;
    now.time = now_;
    tracer_(now);
}

void Kernel::publish(Event event)
{
    if (event.time == 0)
        event.time = now_;
    trace(event);
    if (event.priority > 0)
    {
        if (delivering_)
        {
            urgent_.push_back(std::move(event));
            return;
        }
        delivering_ = true;
        hand_out_now(event);
        delivering_ = false;
        return;
    }
    queue_.push_back(std::move(event));
}

void Kernel::publish_at(double due, Event event)
{
    if (tracer_)
    {
        Event planned = event;
        planned.time = now_;
        tracer_(planned.set("due", due));
    }
    if (event.time == 0)
        event.time = due;
    timed_.push_back(Timed{due, order_++, std::move(event)});
}

void Kernel::deliver(double now)
{
    now_ = now;
    if (delivering_)
        return;
    delivering_ = true;
    std::vector<Timed> due;
    for (auto timed = timed_.begin(); timed != timed_.end();)
    {
        if (timed->due <= now)
        {
            due.push_back(std::move(*timed));
            timed = timed_.erase(timed);
        }
        else
            ++timed;
    }
    std::sort(due.begin(), due.end(), [](const Timed& a, const Timed& b) {
        return a.due != b.due ? a.due < b.due : a.order < b.order;
    });
    // Only what waited when the call began; the rest is for the next tick.
    std::size_t count = queue_.size();
    for (const Timed& timed : due)
        hand_out_now(timed.event);
    for (; count > 0 && !queue_.empty(); --count)
    {
        const Event event = std::move(queue_.front());
        queue_.pop_front();
        hand_out_now(event);
    }
    delivering_ = false;
}

std::size_t Kernel::waiting() const
{
    return queue_.size() + timed_.size();
}

void Kernel::watch(std::string_view pattern)
{
    const auto found = watched_.find(pattern);
    if (found == watched_.end())
        watched_.emplace(std::string(pattern), 1);
    else
        ++found->second;
}

void Kernel::unwatch(std::string_view pattern)
{
    const auto found = watched_.find(pattern);
    if (found != watched_.end() && --found->second == 0)
        watched_.erase(found);
}

bool Kernel::wanted(std::string_view kind) const
{
    if (tracer_)
        return true;
    for (const auto& [pattern, count] : watched_)
        if (pattern.empty() || kind_matches(kind, pattern))
            return true;
    return false;
}

void Kernel::clock(Clock clock)
{
    clock_ = std::move(clock);
}

void Kernel::begin_tick(double now, double limit, double used)
{
    tick_ = now > now_ ? now - now_ : 0;
    now_ = now;
    limit_ = limit;
    started_ = clock_ ? clock_() : 0;
    if (limit < 0 || used < 0)
    {
        used_ = -1;
        allowance_ = 0;
        return;
    }
    used_ = used_ < 0 ? used : used_ + (used - used_) * settings_.smoothing;
    allowance_ = std::max(0.0, limit - used_) * settings_.headroom_share;
}

double Kernel::now() const
{
    return now_;
}

double Kernel::limit() const
{
    return limit_;
}

double Kernel::allowance() const
{
    return allowance_;
}

bool Kernel::has_time() const
{
    return clock_ && clock_() - started_ < allowance_;
}

void Kernel::add_job(std::string_view layer, int priority, Job job)
{
    add_job(layer, priority, std::move(job), Item{});
}

void Kernel::add_job(std::string_view layer, int priority, Job job, Item item)
{
    jobs_.push_back(Waiting{std::string(layer), std::string(acting()), priority, order_++, std::move(job), item, now_});
}

void Kernel::relevance(Relevance source)
{
    relevance_ = std::move(source);
}

double Kernel::cost(std::string_view layer) const
{
    const auto found = cost_.find(layer);
    return found == cost_.end() ? 0 : found->second;
}

double Kernel::tick() const
{
    return tick_;
}

double Kernel::spent() const
{
    return spent_;
}

// The job to run next among those not yet stepped in this call: of 1 layer, or of all when `layer` is null.
// `left` below 0 means the step is taken whatever it costs.
std::size_t Kernel::best(const std::string* layer, const std::vector<bool>& done, const std::vector<Rank>& ranks,
                         bool idle, double left) const
{
    std::size_t chosen = jobs_.size();
    for (std::size_t i = 0; i < jobs_.size() && i < done.size(); ++i)
    {
        const Waiting& job = jobs_[i];
        if (done[i] || job.item.idle != idle || (layer && job.layer != *layer))
            continue;
        if (left >= 0 && !ranks[i].urgent && cost(job.layer) > left)
            continue;
        if (chosen == jobs_.size())
        {
            chosen = i;
            continue;
        }
        const Waiting& held = jobs_[chosen];
        if (ranks[i].urgent != ranks[chosen].urgent)
        {
            if (ranks[i].urgent)
                chosen = i;
            continue;
        }
        if (ranks[i].urgent && job.item.deadline != held.item.deadline)
        {
            if (job.item.deadline < held.item.deadline)
                chosen = i;
            continue;
        }
        if (ranks[i].worth > ranks[chosen].worth || (ranks[i].worth == ranks[chosen].worth && job.order < held.order))
            chosen = i;
    }
    return chosen;
}

std::size_t Kernel::work()
{
    hand_back();
    // A job may add jobs. Those wait for the next tick: `done` covers only what was here at the start.
    std::vector<bool> done(jobs_.size(), false);
    std::vector<bool> finished(jobs_.size(), false);
    // Worth and urgency are settled once, so the relevance source is asked once per job and tick.
    std::vector<Rank> ranks(jobs_.size());
    for (std::size_t i = 0; i < ranks.size(); ++i)
    {
        const Waiting& job = jobs_[i];
        const double relevance =
            relevance_ && job.item.about ? std::clamp(relevance_(job.item.about), 0.0, 1.0) : 0.0;
        ranks[i].worth = job.priority + relevance * settings_.relevance_weight +
                         std::max(0.0, now_ - job.served) * settings_.age_weight;
        // It cannot wait another tick when the next tick plus 1 step of its own would pass the deadline.
        ranks[i].urgent = job.item.deadline > 0 && job.item.deadline - now_ <= tick_ + cost(job.layer);
    }
    std::size_t steps = 0;
    const auto step = [&](std::size_t at) {
        done[at] = true;
        // Taken out while it runs: a job that adds a job may move the list. Put back with its own state.
        Job job = std::move(jobs_[at].job);
        const double before = clock_ ? clock_() : 0;
        {
            const std::string who = jobs_[at].who; // the list may move while it runs
            const Acting at_work(who);
            finished[at] = job();
        }
        jobs_[at].job = std::move(job);
        jobs_[at].served = now_;
        if (clock_)
        {
            const double spent = std::max(0.0, clock_() - before);
            const auto found = cost_.find(jobs_[at].layer);
            if (found == cost_.end())
                cost_.emplace(jobs_[at].layer, spent);
            else
                found->second += (spent - found->second) * settings_.smoothing;
        }
        ++steps;
    };
    const auto left = [&] { return clock_ ? allowance_ - (clock_() - started_) : 0.0; };
    // 1 step for every layer first, whatever the allowance. Idle jobs have no such step.
    std::vector<std::string> layers;
    for (std::size_t i = 0; i < done.size(); ++i)
        if (!jobs_[i].item.idle && std::find(layers.begin(), layers.end(), jobs_[i].layer) == layers.end())
            layers.push_back(jobs_[i].layer);
    for (const std::string& layer : layers)
        if (const std::size_t at = best(&layer, done, ranks, false, -1); at < jobs_.size())
            step(at);
    for (const bool idle : {false, true})
        while (has_time())
        {
            const std::size_t at = best(nullptr, done, ranks, idle, std::max(0.0, left()));
            if (at >= jobs_.size())
                break;
            step(at);
        }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < jobs_.size(); ++i)
        if (i >= finished.size() || !finished[i])
        {
            if (kept != i)
                jobs_[kept] = std::move(jobs_[i]);
            ++kept;
        }
    jobs_.resize(kept);
    spent_ = clock_ ? std::max(0.0, clock_() - started_) : 0;
    return steps;
}

std::size_t Kernel::jobs() const
{
    return jobs_.size();
}

// `pool` is the thread's own reference: the pool outlives the kernel while this thread still ends.
void Kernel::run_worker(std::shared_ptr<Pool> pool)
{
    std::unique_lock lock(pool->mutex);
    for (;;)
    {
        pool->wake.wait(lock, [&] { return pool->stop || !pool->waiting.empty(); });
        if (pool->stop)
            return;
        Background work = std::move(pool->waiting.front().work);
        pool->waiting.pop_front();
        ++pool->running;
        lock.unlock();
        Result result;
        std::string fault;
        try
        {
            result = work();
        }
        catch (const std::exception& error)
        {
            fault = error.what();
        }
        catch (...)
        {
            fault = "background work threw something that is not an exception";
        }
        // What the work held is let go on this thread, outside the lock.
        work = nullptr;
        lock.lock();
        --pool->running;
        if (!fault.empty())
            pool->fault = std::move(fault);
        else if (result)
            pool->ready.push_back(std::move(result));
        pool->idle.notify_all();
    }
}

// From the hardware at run time. At least 1 when the share is above 0, also when the machine does not tell.
std::size_t Kernel::wanted_workers() const
{
    if (settings_.worker_share <= 0)
        return 0;
    const double threads = static_cast<double>(std::thread::hardware_concurrency()) * settings_.worker_share;
    return std::max<std::size_t>(1, static_cast<std::size_t>(threads));
}

void Kernel::start_workers()
{
    const std::size_t wanted = wanted_workers();
    if (pool_->threads.size() >= wanted)
        return;
    {
        const std::lock_guard lock(pool_->mutex);
        pool_->stop = false;
    }
    while (pool_->threads.size() < wanted)
        pool_->threads.emplace_back([pool = pool_] { run_worker(pool); });
}

// Each worker finishes the work it has. What still waits stays in the pool.
void Kernel::end_workers()
{
    {
        const std::lock_guard lock(pool_->mutex);
        pool_->stop = true;
    }
    pool_->wake.notify_all();
    for (std::thread& thread : pool_->threads)
        if (thread.joinable())
            thread.join();
    pool_->threads.clear();
}

void Kernel::add_background(std::string_view layer, Background work)
{
    if (!work)
        return;
    if (wanted_workers() == 0)
    {
        add_job(layer, 0, [work = std::move(work)] {
            if (const Result result = work())
                result();
            return true;
        });
        return;
    }
    {
        const std::lock_guard lock(pool_->mutex);
        pool_->waiting.push_back(Pool::Waiting{std::string(layer), std::move(work)});
    }
    start_workers();
    pool_->wake.notify_one();
}

std::size_t Kernel::background() const
{
    const std::lock_guard lock(pool_->mutex);
    return pool_->waiting.size() + pool_->running + pool_->ready.size();
}

void Kernel::hand_back()
{
    std::deque<Result> ready;
    bool waiting = false;
    {
        const std::lock_guard lock(pool_->mutex);
        ready.swap(pool_->ready);
        waiting = !pool_->waiting.empty();
    }
    // Work left over from a change of worker_share.
    if (waiting && pool_->threads.empty())
    {
        if (wanted_workers() > 0)
        {
            start_workers();
            pool_->wake.notify_all();
        }
        else
        {
            std::deque<Pool::Waiting> moved;
            {
                const std::lock_guard lock(pool_->mutex);
                moved.swap(pool_->waiting);
            }
            for (Pool::Waiting& entry : moved)
                add_background(entry.layer, std::move(entry.work));
        }
    }
    for (const Result& result : ready)
        result();
}

void Kernel::settle()
{
    if (!pool_->threads.empty())
    {
        std::unique_lock lock(pool_->mutex);
        pool_->idle.wait(lock, [&] { return pool_->waiting.empty() && pool_->running == 0; });
    }
    hand_back();
}

void Kernel::stop()
{
    end_workers();
    const std::lock_guard lock(pool_->mutex);
    pool_->waiting.clear();
    pool_->ready.clear();
}

std::string Kernel::take_fault()
{
    const std::lock_guard lock(pool_->mutex);
    std::string fault;
    fault.swap(pool_->fault);
    return fault;
}
} // namespace npci
