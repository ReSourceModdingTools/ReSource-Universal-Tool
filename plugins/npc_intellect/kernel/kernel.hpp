// The kernel (S10): the 1 clock, the event bus, the work queue with its time budget, the workers for game-free work
// and the seeded random streams every module uses. Engine-free. The core feeds it the game time and the engine's own
// think budget each tick. Nothing here limits how many events, jobs, squads or NPCs there are; only time is budgeted.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "types.hpp"

namespace npci
{
// A reproducible stream of random numbers.
class Random
{
  public:
    explicit Random(std::uint64_t seed = 0);
    std::uint64_t next();
    // 0 up to, not including, 1.
    double real();
    double range(double low, double high);
    // 0 when count is 0.
    std::size_t index(std::size_t count);
    // Never true at 0 or below, always true at 1 or above.
    bool chance(double probability);

  private:
    std::uint64_t state_[4];
};

// kernel.json. Every value is a share or a rate, none is a count.
struct KernelSettings
{
    std::uint64_t seed = 0;
    // The part of the engine's unused think time the plugin may spend outside NPC thinks.
    double headroom_share = 1.0;
    // How fast the measured think time follows a new reading, 0 never to 1 at once.
    double smoothing = 0.25;
    // How many steps of job priority the full relevance of a soldier (1) is worth when jobs are ordered.
    double relevance_weight = 1.0;
    // Steps of job priority a job gains for each second since its last step, so that nothing starves.
    double age_weight = 1.0;
    // The part of the machine's hardware threads the plugin's own workers take for game-free work.
    // 0 runs that work on the game's thread, inside the allowance.
    double worker_share = 0.25;
};

bool read_kernel_settings(std::string_view text, KernelSettings& out, Problems& problems);

// True while the process itself is closing: every other thread is already gone and must not be waited for.
bool process_is_ending();

// What a job serves. All of it is optional.
struct Item
{
    // The soldier or squad the work is for. Its relevance (near or seen by a player, in combat) raises the job.
    std::uint32_t about = 0;
    // Game time by which a result is needed, 0 for none. A job that cannot wait another tick goes first.
    double deadline = 0;
    // Runs only in time nothing else asks for, and has no step of its own per tick (prepared responses, S14).
    bool idle = false;
};

class Kernel
{
  public:
    using Listener = std::function<void(const Event&)>;
    // 1 step of work. True when the job is finished, false to be called again when there is time.
    using Job = std::function<bool()>;
    // Seconds of real time, for measuring cost only. Game logic uses now().
    using Clock = std::function<double()>;
    // What background work hands back. It runs on the game's thread; empty when there is nothing to hand back.
    using Result = std::function<void()>;
    using Background = std::function<Result()>;
    using Relevance = std::function<double(std::uint32_t about)>;

    Kernel();
    ~Kernel();
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;

    void configure(const KernelSettings& settings);
    const KernelSettings& settings() const;

    // The same seed, name and key always give the same numbers, whatever other streams were used meanwhile.
    Random& stream(std::string_view name, std::uint64_t key = 0);
    // Drops the streams of a key, for an NPC or squad that is gone.
    void forget(std::uint64_t key);

    // Every event, in the order of publication.
    void listen(Listener listener);
    // With a priority above 0 it is handed out at once, or right after the event that is being handed out. What it
    // answers must not be told with a priority again by whoever hears the answer, or the tick never ends.
    void publish(Event event);
    // Handed out at the first tick at or after `due`. This is how a human delay is added.
    void publish_at(double due, Event event);
    // Hands out what is due and what waited. An event published while this runs waits for the next call,
    // so 2 modules answering each other cannot hold a tick.
    void deliver(double now);
    std::size_t waiting() const;
    // Events that happen very often (1 per decision of an NPC, 1 per tick) are only worth building when somebody
    // listens. A listener of such kinds says so with watch; the publisher asks wanted first.
    // A pattern is a kind, or a prefix ending in '.'. An empty pattern takes every kind.
    void watch(std::string_view pattern);
    void unwatch(std::string_view pattern);
    bool wanted(std::string_view kind) const;

    // For the debugger: sees every event the moment it is published, before anybody hears it, and the rows modules
    // trace. Nobody else asks for it. Build a row only when tracing() says that somebody reads it.
    void tracer(Listener tracer);
    bool tracing() const;
    void trace(const Event& row) const;

    void clock(Clock clock);
    // `limit` is the think time the engine allows per tick and `used` what its NPCs took in the last tick,
    // both in seconds. Below 0 means the game build does not tell; then every layer still gets 1 step per tick.
    void begin_tick(double now, double limit, double used);
    double now() const;
    // The think time the engine allows per tick as given to begin_tick, below 0 when the game does not tell.
    double limit() const;
    // Seconds the plugin may spend on jobs in this tick.
    double allowance() const;
    bool has_time() const;
    // A layer is a name such as "squad" or "world". Each layer with work gets at least 1 step per tick, which is
    // the floor that keeps thinking alive. After that: jobs that cannot wait for their deadline, the earliest
    // first; then by worth, which is the priority plus the relevance of `about` plus the time waited, each
    // weighted by kernel.json; equal ones in the order they came. A step that by its layer's measured cost does not
    // fit in what is left of the allowance waits, unless its deadline is due. Idle jobs come last.
    void add_job(std::string_view layer, int priority, Job job);
    void add_job(std::string_view layer, int priority, Job job, Item item);
    // Runs jobs until the allowance is spent. Returns the number of steps taken.
    std::size_t work();
    std::size_t jobs() const;
    // 0 to 1 for a soldier or squad handle. Without a source every job has relevance 0.
    void relevance(Relevance source);
    // Smoothed real seconds 1 step of this layer takes. 0 until the layer ran once or without a clock.
    double cost(std::string_view layer) const;
    // Seconds of game time between the last 2 ticks.
    double tick() const;
    // Real seconds the plugin took in the last tick, from begin_tick to the end of work(). 0 without a clock.
    double spent() const;

    // Game-free work for a worker thread. `work` must not touch the game, the host or any state another thread
    // uses; give it copies. What it returns runs on the game's thread at the start of the next work(). Entity
    // traces and script calls are never background work. With worker_share 0 it runs as a job of `layer`.
    void add_background(std::string_view layer, Background work);
    // Background work waiting, running or done and not yet handed back.
    std::size_t background() const;
    // Waits until all background work is done and hands the results back. For level ends and tests.
    void settle();
    // Ends the workers and drops background work and results not yet handed back. Not from DllMain.
    void stop();
    // Text of the last background work that threw, empty when none did since the last call.
    std::string take_fault();

  private:
    struct Waiting
    {
        std::string layer;
        std::string who; // of the plugin put it in the queue, see kernel/trace.hpp
        int priority = 0;
        std::uint64_t order = 0;
        Job job;
        Item item;
        double served = 0;
    };
    struct Rank
    {
        bool urgent = false;
        double worth = 0;
    };
    struct Pool;
    struct Timed
    {
        double due = 0;
        std::uint64_t order = 0;
        Event event;
    };
    void hand_out(const Event& event);
    void hand_out_now(const Event& event);
    std::size_t best(const std::string* layer, const std::vector<bool>& done, const std::vector<Rank>& ranks,
                     bool idle, double left) const;
    std::size_t wanted_workers() const;
    void start_workers();
    void end_workers();
    void hand_back();
    static void run_worker(std::shared_ptr<Pool> pool);

    KernelSettings settings_;
    std::map<std::pair<std::uint64_t, std::string>, Random, std::less<>> streams_;
    std::vector<Listener> listeners_;
    Listener tracer_;
    std::map<std::string, std::size_t, std::less<>> watched_; // pattern to number of watchers
    std::deque<Event> queue_;
    std::deque<Event> urgent_; // published with priority while another event was handed out
    std::vector<Timed> timed_;
    std::vector<Waiting> jobs_;
    Clock clock_;
    std::uint64_t order_ = 0;
    double now_ = 0;
    double used_ = -1;
    double allowance_ = 0;
    double started_ = 0;
    double tick_ = 0;
    double spent_ = 0;
    double limit_ = -1;
    std::map<std::string, double, std::less<>> cost_;
    Relevance relevance_;
    std::shared_ptr<Pool> pool_;
    bool delivering_ = false;
};
} // namespace npci
