// What a squad tells the others over the radio, and the alarm. A squad that sees an enemy passes on roughly where he
// is, and may call for the alarm. The alarm brings everybody it reaches there until it runs out or somebody stops it.
// Engine-free; security_module.cpp reads the game, and the scripts make the noise and do the hacking.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/types.hpp"
#include "../knowledge/knowledge_api.hpp"

namespace npci
{
struct Between
{
    double low = 0, high = 0;
};

void read_between(const Json& from, const char* name, Between& out, const std::string& where, Problems& problems);
// Each row of a table, or the 1 object it is, for the scripts: "name value value ..." per line, the table first.
void read_rules(const Json& document, const char* table, const std::vector<std::string_view>& known,
                std::vector<std::string>& out, Problems& problems);

// What a squad gets to hear: a row of alert.json for each man, and how strongly it counts.
struct SecurityNews
{
    std::string stimulus;
    double strength = 1;
};

struct ReportSettings
{
    bool enabled = false;
    Between after;     // seconds from the fight's begin to the first report
    Between every;     // and between 2 of them
    Between error;     // units the place is off by
    double radius = 0; // units it carries
    int squads = 0;    // the nearest so many go and look, 0: all of them
    double fresh = 0;  // seconds an enemy may be out of sight and still be reported
    SecurityNews news;
};

struct AlarmSettings
{
    bool enabled = false;
    double chance = 0; // drawn each time a call is due
    Between after;     // seconds from the fight's begin to the call
    Between call;      // seconds the call takes. Whoever stops him in time stops the alarm
    Between retry;     // seconds until the next try
    double radius = 0;
    double seconds = 0; // how long it blares
    double again = 0;   // seconds without a new one where one was
    double every = 0;   // seconds between 2 times it is heard
    double blocked = 0; // seconds without an alarm where somebody hacked it
    double reach = 0;   // units from a hacked console to the alarms it stops, 0: every alarm that is heard there
    Between error;
    SecurityNews news;
};

struct RepairClips
{
    std::string begin, loop, end;
};

// What soldiers do about things the enemy hacked.
struct RepairSettings
{
    bool enabled = false;
    double notice = 0;    // units he comes across it within
    bool sight = true;    // and he has to see it
    std::string prefers;  // ability of outfit.json, whoever has it goes first
    bool only_prefers = false;
    double chance = 0;    // that a squad sends somebody, drawn every `retry` seconds
    double retry = 0;
    double walk = 0;      // seconds he may take to get there
    double priority = 0;  // of the order
    double reach = 0;     // units he works from, and up or down
    double reach_up = 0;
    double seconds = 0;   // the work takes
    SecurityNews news;
    std::vector<RepairClips> clips;
};

struct SecuritySettings
{
    bool enabled = true;
    double look = 0.25;
    std::string prefers; // ability of outfit.json, whoever has it speaks for his squad
    ReportSettings report;
    AlarmSettings alarm;
    RepairSettings repair;
    std::vector<std::string> script_rules; // for the scripts, a row of "devices", "noises" or "throwables" each
};

// False: the file is unusable, the reasons are in `problems`.
bool read_security_settings(std::string_view text, SecuritySettings& out, Problems& problems);

struct SecurityMan
{
    Handle who = kNoHandle;
    Vec3 at;
    bool fit = false;   // alive, on his feet and in his right mind
    bool prefers = false;
    Vec3 velocity;
    bool mends = false; // has the ability of RepairSettings::prefers
};

struct SecuritySquad
{
    SquadId id = kNoSquad;
    int team = 0;
    AlertLevel level = AlertLevel::relaxed;
    bool radio = false;
    Handle enemy = kNoHandle; // the one they know best
    Vec3 enemy_at;
    double enemy_age = 0; // seconds since somebody of them perceived him
    Vec3 cause;           // what alerted them came from there
    bool has_cause = false;
    std::vector<SecurityMan> men;
};

// What a sensor, a script or a soldier sets off.
struct AlarmCall
{
    int team = 0;    // whose soldiers come. 0: everybody who is not of the team `against`
    int against = 0;
    Vec3 at;         // it is heard round here
    Vec3 cause;      // and tells everybody to go there
    double radius = 0;
    double seconds = 0; // 0: as long as the settings say
    Between error;      // units the cause is told wrong by
    bool silent = false; // the soldiers are told once, nothing blares
    Handle by = kNoHandle;
};

struct Alarm
{
    std::uint64_t id = 0;
    AlarmCall call;
    double until = 0;
    double next = 0;
};

class SecurityWorld
{
  public:
    virtual ~SecurityWorld() = default;
    // A place on the ground near this one, or the same one.
    virtual Vec3 settle(const Vec3& place) = 0;
    virtual void tell(Handle who, const SecurityNews& news, const Vec3& where) = 0;
};

class SecurityCore
{
  public:
    explicit SecurityCore(Kernel& kernel) : kernel_(kernel)
    {
    }
    void configure(SecuritySettings settings);
    const SecuritySettings& settings() const
    {
        return settings_;
    }
    void clear();
    // The hacked console there works again: alarms can be raised once more.
    void restored(const Vec3& at);
    void tick(SecurityWorld& world, const std::vector<SecuritySquad>& squads, double now);
    // 0 when alarms there were hacked a while ago. The same sensor again keeps its alarm going.
    std::uint64_t raise(const AlarmCall& call, double now);
    // Ends the alarms within `reach`, and keeps new ones away for `blocked` seconds. Below 0: as the settings say.
    // How many it ended.
    int hacked(const Vec3& at, double reach, double blocked, Handle by, double now);
    const std::vector<Alarm>& alarms() const
    {
        return alarms_;
    }
    // Who calls for the alarm now, kNoHandle: nobody of them.
    Handle caller(SquadId squad) const;

  private:
    struct Net
    {
        double fight_since = -1;
        double report_at = 0, call_at = 0;
        Handle caller = kNoHandle;
        double call_ends = 0;
        Vec3 where;
    };
    struct Quiet
    {
        Vec3 at;
        double radius = 0;
        double until = 0;
        bool calls_only = false; // sensors still work
    };
    double draw(const Between& span);
    Vec3 roughly(SecurityWorld& world, const Vec3& place, const Between& error);
    const SecurityMan* speaker(const SecuritySquad& squad) const;
    bool quiet(const Vec3& at, bool call) const;
    void step_report(SecurityWorld& world, const std::vector<SecuritySquad>& squads, const SecuritySquad& squad,
                     Net& net, double now);
    void step_call(SecurityWorld& world, const SecuritySquad& squad, Net& net, double now);
    void step_alarms(SecurityWorld& world, const std::vector<SecuritySquad>& squads, double now);
    void say(const char* kind, Handle who, SquadId squad, const Vec3& at, double now, const char* why = nullptr);
    void over(const Alarm& alarm, const char* why, Handle by, double now);

    Kernel& kernel_;
    SecuritySettings settings_;
    std::map<SquadId, Net> nets_;
    std::vector<Alarm> alarms_;
    std::vector<Quiet> quiet_;
    std::uint64_t next_ = 1;
};
} // namespace npci
