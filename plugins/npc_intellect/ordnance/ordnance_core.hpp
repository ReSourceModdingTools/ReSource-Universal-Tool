// Picks the kind for a purpose, keeps throws worked out ahead of the question, and follows what was thrown until it
// goes off. Engine-free: the module gives it the game through OrdnancePorts.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "../world/world_api.hpp"
#include "ordnance_api.hpp"

namespace npci
{
struct OrdnanceKind
{
    std::string id;
    std::string weapon;            // thrown. Empty: set off by `task`
    std::string projectile;        // its row in world.json
    std::string task;              // of script-bridge.json
    std::string ability;           // of the service "outfit", empty: free for everybody
    std::vector<std::string> does; // the effects
    double safe_distance = 0;      // friends keep this far from the burst, 0: it does them no harm
    double radius = 0, seconds = 0; // of the effect
    std::string event;             // told when the effect begins, empty: only ordnance.burst
    double cone = 0;               // degrees of the effect toward the place, 0: all around
    std::string out_task;          // of script-bridge.json, once it left the hand, empty: none
    std::string zone;              // kind of the danger zone that hides what is behind it, empty: none
};

struct OrdnancePurpose
{
    std::string id;
    std::vector<std::string> effects; // the best first
    double pause = 0;                 // of a squad, for a grenade rate of 1
    spatial::Banking bank = spatial::Banking::blocked;
    int most = 0;                     // times a squad does it in a level, 0: no limit but the supply
};

// What a soldier carries, and what keeps grenades rare whatever they are for. Things set off by a task are free.
struct OrdnanceSupply
{
    int least = -1, most = -1;    // grenades of 1 man, below 0: no end to them
    double pause_man = 0;         // seconds between 2 throws of the same man, and of his squad. No rate shortens them
    double pause_squad = 0;
};

struct OrdnanceSettings
{
    std::vector<OrdnanceKind> kinds;
    std::vector<OrdnancePurpose> purposes;
    OrdnanceSupply supply;
    double hand_seconds = 0;           // from the order until it leaves the hand
    double answer_seconds = 0;         // how long a worked out throw counts
    double answer_moved = 0;           // and how far thrower and place may have moved since
    double forget_seconds = 0;         // a throw nobody asks for any more is no longer kept fresh
    double look_seconds = 0;           // between 2 looks at who could throw at whom
    std::vector<std::string> prepared; // purposes worked out for every known threat before anybody asks
};

bool read_ordnance_settings(const std::string& text, OrdnanceSettings& out, Problems& problems);

struct OrdnancePorts
{
    std::function<bool(const std::string& weapon)> loaded;
    std::function<bool(const std::string& task)> can_run;
    std::function<bool(const std::string& projectile)> projectile;
    std::function<bool(Handle npc, const std::string& ability)> able;
    std::function<std::vector<std::string>(Handle npc)> preferred; // weapon names, the best first
    std::function<double(Handle npc)> rate;                        // 1: as the pauses say, 0: never
    std::function<double(Handle npc)> load;                        // times the supply, 1: as the file says
    std::function<SquadId(Handle npc)> squad_of;
    std::function<bool(Handle npc, Vec3& feet, Vec3& hand)> place; // false: he is dead or gone
    // Everybody on his side with him, where each will be in that many seconds.
    std::function<std::vector<spatial::Friend>(Handle npc, float seconds)> friends;
    std::function<spatial::Throw(const ThrowWish& wish)> solve;
    std::function<Handle(Handle npc, const std::string& weapon)> give;
    // false: `error` says why he may not throw
    std::function<bool(Handle npc, const Vec3& aim, Handle weapon, std::string& error)> toss;
    std::function<bool(Handle npc, const OrdnanceKind& kind, const Vec3& at)> trigger;
    std::function<void(Handle npc, const OrdnanceKind& kind, const Vec3& lands)> left; // it left his hand
    std::function<void(const spatial::Zone& zone)> zone;
};

class OrdnanceCore final : public Ordnance
{
  public:
    OrdnanceCore(Kernel& kernel, OrdnancePorts ports);
    ~OrdnanceCore();
    OrdnanceCore(const OrdnanceCore&) = delete;
    OrdnanceCore& operator=(const OrdnanceCore&) = delete;

    void configure(OrdnanceSettings settings);
    const OrdnanceSettings& settings() const
    {
        return settings_;
    }
    void clear();

    bool can(const OrdnanceUse& use, std::string& kind) const override;
    bool use(const OrdnanceUse& use, std::string& error) override;
    bool throwing(Handle npc, double& burst_seconds) const override;
    std::vector<std::string> kinds(Handle npc) const override;
    bool ready(Handle npc, const std::string& purpose, std::string& why) const override;
    int supply(Handle npc) const override;
    void set_supply(Handle npc, int grenades);

    // Works a throw out before anybody asks for it, in time nothing else needs.
    void prepare(const OrdnanceUse& use) const;
    // It left his hand. `lands`: where the game says it will, null when it only says that he threw it.
    void left_hand(Handle npc, const Vec3* lands);
    // It never will.
    void held_back(Handle npc);
    void gone(Handle npc);
    void tick(double now);

  private:
    using Key = std::tuple<Handle, std::string, Handle>;
    struct Answer
    {
        OrdnanceUse use;
        Vec3 from, at;       // where he and the place were
        double asked = 0;    // by can()
        double foreseen = 0; // by prepare()
        double made = 0;
        bool known = false;
        std::string kind;    // empty: nothing fits
        // The round of work that is under way.
        bool working = false;
        std::vector<std::string> left;
        Vec3 work_from, work_at;
    };
    struct Flying
    {
        Handle npc = kNoHandle;
        std::string kind, purpose;
        Vec3 lands;
        Vec3 toward; // where a cone opens to
        double bursts = 0, flight = 0;
        bool out = false;    // it left his hand
        bool placed = false; // the game told where it lands
    };

    const OrdnanceKind* kind_of(std::string_view id) const;
    const OrdnancePurpose* purpose_of(std::string_view id) const;
    bool usable(Handle npc, const OrdnanceKind& kind) const;
    std::vector<std::string> fitting(Handle npc, const OrdnancePurpose& purpose) const;
    bool fits(const OrdnanceUse& use, const OrdnanceKind& kind, const Vec3& feet, const Vec3& hand,
              spatial::Throw& out) const;
    // Why he may not now. Empty: he may.
    std::string refusal(Handle npc, const std::string& purpose) const;
    // The same for any grenade, whatever it is for.
    std::string withheld(Handle npc) const;
    void spend(Handle npc);
    std::pair<bool, std::uint64_t> who_waits(Handle npc) const;
    bool fresh(const Answer& answer, const Vec3& feet, const Vec3& at, double age) const;
    Answer& note(const OrdnanceUse& use) const;
    // Ahead: also what nobody asked for yet, in idle time only.
    void start_work(bool ahead) const;
    bool work_step(bool ahead) const;
    void begins(const Flying& flying);
    Event told(std::string_view kind, Handle npc, const Vec3& at) const;

    Kernel* kernel_;
    OrdnancePorts ports_;
    OrdnanceSettings settings_;
    // Asking keeps answers fresh, so a question changes them.
    mutable std::map<Key, Answer> answers_;
    mutable bool asked_job_ = false, ahead_job_ = false;
    std::shared_ptr<int> alive_; // a job that outlives this does nothing
    std::map<std::pair<std::pair<bool, std::uint64_t>, std::string>, double> used_;
    std::map<std::pair<std::pair<bool, std::uint64_t>, std::string>, int> times_;
    std::map<std::pair<bool, std::uint64_t>, double> last_; // throw of a squad, or of a man: (false, him)
    mutable std::map<Handle, int> supply_;                  // drawn when it is first asked for
    std::vector<Flying> flying_;
};

void register_ordnance(Registry& registry, OrdnanceCore& core, Problems* problems);
} // namespace npci
