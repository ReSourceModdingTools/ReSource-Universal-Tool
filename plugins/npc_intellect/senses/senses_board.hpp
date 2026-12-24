// The state behind the senses service: who looks at whom and for how long, what was heard, what the engine wanted
// to share and which share gates stand open. Engine-free; the glue feeds it what the game's functions were called
// with. `written` and `look` can come from a sensing job of the engine, so everything is behind 1 lock and nothing
// here is published before `tick`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "perception_core.hpp"
#include "senses_api.hpp"

namespace npci
{
class SensesBoard
{
  public:
    void configure(const SensesSettings& settings);
    bool ready() const;
    SensesSettings settings() const;
    void clear();
    void forget(Handle who);
    // Whether somebody delivers by word what is held back. Without that nothing is held back.
    void set_delivery(bool works);
    // The way of a sound through the open. `from` is where it enters the last stretch to the ear.
    struct SoundWay
    {
        double length = 0;
        Vec3 from;
        bool direct = true;
    };
    // Only asked on the frame thread. False when nobody can say. Empty: the straight line counts.
    using SoundFn = std::function<bool(const Vec3& source, const Vec3& ear, SoundWay& out)>;
    void set_sound(SoundFn sound);
    // Whom somebody looks at now, and who of them is cloaked. A cloaked one is only noticed from close by.
    std::set<Handle> looked_for() const;
    void set_cloaked(std::set<Handle> who);

    struct Answer
    {
        WriteAnswer answer = WriteAnswer::pass;
        Vec3 place; // what the engine should write
    };
    // The engine is about to write into the memory of percept.observer. `write.talks` says whether it carries a
    // weapon; percept.position is the exact place and `listener` where the observer stands.
    Answer written(const WriteReasons& reasons, MemoryWrite write, Percept percept, const Vec3& listener);
    // 1 look with a free line from `from` to `to`. `engine`: the game's own delay is over. The caller fills in
    // angle and vigilance. True when the target is noticed.
    bool look(Handle observer, Handle target, Look conditions, const Vec3& from, const Vec3& to, bool engine,
              double now);
    // A noise reached the ear of `listener`. False when it is the same one again. `owner` may be nobody.
    // `range`: how far the engine lets this sound carry, 0 when it is not known.
    bool noise(Handle listener, const Vec3& here, Handle owner, const Vec3& source, const NoiseRow& row, double now,
               double range = 0);
    // Something that makes noise all the time: a ship that lands, a building site, a siren. It gives nobody away and
    // raises no suspicion, but quieter noises are lost in it. `on`: it moves with this entity.
    struct Emitter
    {
        Vec3 at;
        Handle on = kNoHandle;
        double range = 0;  // units it carries
        double until = -1; // game time, below 0: until it is taken away
    };
    void set_emitter(const std::string& id, const Emitter& emitter);
    bool remove_emitter(const std::string& id);
    std::map<std::string, Emitter> emitters() const;
    // `at` answers where an entity is, false: it is gone, and its noise with it.
    void move_emitters(const std::function<bool(Handle, Vec3&)>& at, double now);
    // The loudest emitter at a place, 0: none carries that far.
    // `away`: how far off one sounds, walls and all. Without it the straight line counts.
    using AwayFn = std::function<double(const Emitter&)>;
    double ambience(const Vec3& ear, double now, const AwayFn& away = {}) const;
    // Takes over what the jobs wrote down and publishes. A noise reaches the mind a moment later than the ear.
    void tick(Kernel& kernel, double now);

    std::vector<Handle> seen_now(Handle observer, double now) const;
    bool sees(Handle observer, Handle target, double now) const;
    double notice_progress(Handle observer, Handle target, double now) const;
    std::vector<std::pair<Handle, double>> notices(Handle observer, double now) const;
    // The share is below 1: a script brings a soldier to the edge of noticing, his eyes do the rest.
    void set_notice(Handle observer, Handle target, double share, double now);
    const std::vector<Percept>& percepts() const;
    std::vector<Handle> observers() const;

    void set_look(Handle observer, Handle target, const LookConditions& look);
    LookConditions look_of(Handle observer, Handle target) const;
    void set_pressure(Handle observer, double pressure);
    void set_disoriented(Handle observer, double strength); // 0 to 1
    // Holds against set_pressure until it is taken back with an empty value.
    void order_pressure(Handle observer, std::optional<double> pressure);
    double pressure(Handle observer) const;
    void set_person(Handle observer, double person);
    double person(Handle observer) const;
    void set_reaction(Handle observer, double reaction); // 1 is average, more is slower

    // A closed gate holds back what the engine shares. Empty: as senses.json says. kNoHandle: every soldier who
    // has no gate of his own.
    void set_gate(Handle soldier, std::optional<bool> shut);
    bool gate(Handle soldier) const;
    bool gated() const;
    std::uint64_t held() const;
    void set_held(std::uint64_t count);

  private:
    using Pair = std::pair<Handle, Handle>; // observer and target
    struct Watch
    {
        Notice notice;
        Vec3 from;
        Vec3 place;
        double at = -1;
        double speed = 100;
        bool engine = false; // the game's own delay is over
        bool glimpsed = false;
        bool told = false;   // that it was noticed was published
    };
    struct Said
    {
        LookConditions look;
        double used = -1; // game time somebody looked last, below 0 before the first tick
    };
    // What a job of the engine wrote down. The way of a sound is looked up on the frame thread.
    struct Written
    {
        Percept percept;
        Vec3 source;
        Vec3 listener;
        std::optional<SoundWay> way; // empty: nobody could say
    };
    struct Noise
    {
        double due = 0;
        Event event;
    };
    ShareSettings sharing_of(Handle soldier) const;
    bool closed(Handle soldier) const;
    double pressure_on(Handle observer) const;
    void trace(Written& heard) const;
    void collect(std::vector<Written>& written, double now);
    void draw_errors(Kernel& kernel);
    void watch_events(Kernel& kernel, double now, std::vector<Event>& events);
    void prune(double now);

    // Never held while a function from outside runs: what it asks may come back to this board.
    mutable std::mutex lock_;
    SensesSettings settings_;
    bool ready_ = false;
    bool delivery_ = false;
    SoundFn sound_;
    std::vector<Written> written_;
    std::vector<Percept> held_back_;
    std::vector<Percept> waiting_;
    std::vector<Percept> percepts_; // only touched on the frame thread
    std::map<Pair, Watch> watches_;
    std::map<Pair, double> seen_;
    std::map<Pair, Said> looks_;
    std::set<Handle> cloaked_;
    std::map<Handle, double> pressure_;
    std::map<Handle, double> disoriented_;
    std::map<Handle, double> ordered_pressure_;
    std::map<Handle, double> person_;
    std::map<Handle, double> reaction_;
    std::map<Handle, std::pair<double, double>> ear_; // the error of the next noise, drawn on the frame thread
    std::map<Handle, bool> gates_;
    std::optional<bool> gate_;
    std::vector<Noise> noises_;
    std::map<std::string, Emitter> emitters_;
    std::map<std::pair<Pair, std::string>, double> heard_;
    std::uint64_t held_ = 0;
};

// Everything of the module that script can read, set and call. `problems` gets what the registry refused.
void register_senses(Registry& registry, SensesBoard& board, Kernel& kernel, Problems* problems = nullptr);
} // namespace npci
