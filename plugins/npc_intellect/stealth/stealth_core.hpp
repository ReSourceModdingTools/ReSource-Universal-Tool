// Who may be executed from behind: which player stands behind which soldier who does not know of him. It only decides
// and keeps the offers; stealth_module.cpp reads the game and the script plays the clips. Engine-free.
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"
#include "../knowledge/knowledge_api.hpp"

namespace npci
{
// 2 clips that belong together, the first for the one who does it.
struct ExecutionPair
{
    std::string attacker, victim;
};

struct StealthSettings
{
    bool enabled = true;
    double look = 0.1;     // seconds between 2 looks at everybody
    double within = 0;      // units from him within which it is offered. The game's own reach decides when it is taken
    double behind = 0;     // degrees off straight behind him, to each side
    double near_slack = 0; // an offer that stands is kept this much farther out
    double behind_slack = 0;
    double noticed = 0; // from this notice progress on, 0 to 1, he is no longer taken by surprise
    double retry = 5;   // seconds until a refused offer is tried again
    std::set<AlertLevel> unaware;
    std::string prompt;
    std::string broken; // row of alert.json for somebody who got away
    std::vector<ExecutionPair> pairs;
};

// False: the file is unusable, the reasons are in `problems`.
bool read_stealth_settings(std::string_view text, StealthSettings& out, Problems& problems);

struct StealthMan
{
    Handle who = kNoHandle;
    Vec3 at;
    double yaw = 0; // degrees
    int team = 0;
    AlertLevel level = AlertLevel::combat;
    bool free = false; // no enemy, and nothing else has his body
};

struct StealthPlayer
{
    Handle who = kNoHandle;
    Vec3 at;
    int team = 0;
};

class StealthWorld
{
  public:
    // 0 to 1, how far the soldier is with noticing the player. 1: he sees him.
    virtual double noticed(Handle soldier, Handle player) const = 0;
    // False: it cannot be done with these 2.
    virtual bool offer(Handle soldier, Handle player) = 0;
    virtual void withdraw(Handle soldier, Handle player) = 0;

  protected:
    ~StealthWorld() = default;
};

// Degrees between straight behind the soldier and the player, 0 to 180. 180 when both stand on 1 spot.
double off_behind(const Vec3& soldier, double yaw, const Vec3& player);

class StealthCore
{
  public:
    void configure(StealthSettings next);
    const StealthSettings& settings() const
    {
        return settings_;
    }
    void tick(StealthWorld& world, const std::vector<StealthMan>& men, const std::vector<StealthPlayer>& players,
              double now);
    // The execution of this soldier runs: the script dropped every offer for him.
    void began(Handle soldier);
    void over(Handle soldier);
    void gone(Handle who);
    void clear();
    bool offered(Handle soldier, Handle player) const;
    bool running(Handle soldier) const;

  private:
    using Pair = std::pair<Handle, Handle>; // soldier, player

    bool fits(const StealthWorld& world, const StealthMan& man, const StealthPlayer& player, bool stands) const;

    StealthSettings settings_;
    std::set<Pair> offers_;
    std::map<Pair, double> refused_; // until when
    std::set<Handle> running_;
};
} // namespace npci
