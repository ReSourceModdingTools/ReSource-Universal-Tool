// Which man of a squad sends out a machine of his own, and when: a drone, a tick, whatever the part "deploys" of
// npc-tactics.json lists. How it is done in the game is up to the task of script-bridge.json each row names.
// Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "coordinator_core.hpp"

namespace npci
{
struct DeployRow
{
    std::string name;
    std::string task;         // of script-bridge.json
    std::string rate;         // the value of the profiles that says how many a squad sends out in a minute
    bool thrown = false;      // the task's answer is the weapon he throws, not the machine itself
    double live = 0;          // of 1 squad at the same time, 0: the game ends them by itself
    double closest = 0;       // to the enemy
    double farthest = 0;
    double again = 0;         // seconds before the same man is asked again
    std::string needs;        // the ability it takes, empty when every man can
    std::string action = "deploy"; // of "priorities" in actuation.json: what may take his body off it
    std::vector<std::string> places; // rows of places it goes to, tried in order. Empty: to the enemy
    std::vector<FactTest> when; // what it is for, on the squad's features: a lost enemy, a pinned one
};

struct DeployMan
{
    Handle who = kNoHandle;
    bool free = false;   // nothing he does now would be cut off
    bool seen = false;   // an enemy can shoot at him
    double cover = 0;    // 0 to 1
    double distance = 0; // to the enemy
    std::function<bool(std::string_view)> can; // whether he has an ability. Empty: he has none
};

class DeployCore
{
  public:
    // A value of the squad's profiles.
    using Tuning = std::function<double(std::string_view)>;

    void configure(std::vector<DeployRow> rows);
    void clear();
    // Null when the settings list no machine of that name.
    const DeployRow* row(std::string_view name) const;
    // A fight begins or is over. The first delay counts from there.
    void fight(SquadId squad, bool on, double now);
    // Null when nobody sends out anything now. `delay`: seconds of a fight before the first one.
    const DeployRow* next(SquadId squad, const std::vector<DeployMan>& men, const Tuning& tuning, double delay,
                          double scale, double now, Handle& who, const Facts* facts = nullptr) const;
    // He was told to and has not done it yet: until done() nobody else is asked for the same machine.
    void begin(SquadId squad, const DeployRow& row, Handle who, double now);
    // `made`: the machine, when the game told it.
    void done(SquadId squad, const DeployRow& row, Handle who, bool worked, Handle made, double now);
    // Forgets machines that are gone and squads that are.
    void settle(const std::function<bool(Handle)>& there, const std::function<bool(SquadId)>& exists);
    int live(SquadId squad, std::string_view row) const;

  private:
    struct Sent
    {
        double last = -1;
        std::vector<Handle> machines;
        Handle under_way = kNoHandle; // the man who does it now
    };
    struct Unit
    {
        double since = -1;
        std::map<std::string, Sent, std::less<>> sent;
        std::map<std::string, std::map<Handle, double>, std::less<>> asked; // by row, when each man was asked last
    };

    std::vector<DeployRow> rows_;
    std::map<SquadId, Unit> units_;
};
} // namespace npci
