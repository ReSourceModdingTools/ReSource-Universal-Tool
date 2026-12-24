// What squads of 1 side do for each other: a weak squad links up with another one, men who lost touch become a
// squad of their own, a squad asks for help and only hears yes from somebody who really comes, and the pace of the
// fight follows how a player is doing. Engine-free: it works on the service "squad" and asks TeamWorld the rest.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "../squad/settings_reader.hpp"
#include "../squad/squad_api.hpp"
#include "team_api.hpp"

namespace npci
{
struct LinkUpSettings
{
    double radius = 0;         // how far away the other squad may be, 0: any distance
    double answer_low = 0, answer_high = 0; // seconds until the other squad answers
    double answer_window = 0;  // seconds a squad waits for an answer
    double call_interval = 0;  // seconds until it calls again
    double wait = 0;           // seconds the way to the meeting point may take
    double meet_radius = 0;    // this close to each other they have met
    double order_priority = 0; // above 0: the order to go there also holds in a fight
    double too_few = 0;        // this many men or fewer always look for others
    double broken_limit = 0;   // a squad with a larger broken share does not answer
    double touch_range = 0;    // farther than this from everybody else a man is out of touch, 0: never
    double out_of_touch = 0;   // seconds until he is on his own
    std::string verb;          // the order that brings a squad to the meeting point
};

struct BackupType
{
    std::string id;
    std::vector<std::string> asked_by; // values of backup_requests in the trait table that may ask for it
    std::vector<std::string> entries; // ways to come in, rows of `entries` in world.json; empty: right to the place
    std::string task;     // the row of script-bridge.json that brings it, may be empty
    bool squads = false;  // a free squad near by may come
    double cooldown = 0;  // seconds for the whole side
    double bias = 0;      // added to its weight in the choice between types
    std::map<std::string, double, std::less<>> weights; // see need_of
};

struct BackupSettings
{
    double first_low = 0, first_high = 0;   // seconds into a fight
    double repeat_low = 0, repeat_high = 0; // seconds between 2 calls
    double answer_window = 0;
    double arrive_warning = 0; // seconds before the arrival that it is announced
    double late = 0;           // seconds past the promised time after which the promise is broken
    double arrived_keep = 0;   // seconds until the squad may ask again after help came
    double too_near = 0;       // nobody calls with an enemy this close
    double pinned_full = 0;    // seconds pinned that count in full
    double outnumbered_full = 0; // this many enemies per man count in full
    double provider_radius = 0;  // how far away a squad may be that comes to help, 0: any distance
    double provider_strength = 0; // living share below which a squad stays where it is
    double provider_answer = 0;  // seconds until it says so
    double arrive_radius = 0;
    double order_priority = 0;
    std::string verb;
    std::vector<BackupType> types;

    const BackupType* type(std::string_view id) const;
};

struct TurnedSettings
{
    double notice_radius = 0; // farther away nobody notices without seeing it
    double shock_radius = 0;
    double shock_gain = 0;
    double remember = 0; // seconds after which nobody is shocked by it any more
};

// S21. Stress goes up with what happens to a player and down when nothing does. A peak is followed by a lull.
struct DirectorSettings
{
    double on = 0;
    double damage_gain = 0;     // per share of health and shield lost
    double shield_down_gain = 0;
    double low_health_gain = 0; // per second at no health
    double fight_gain = 0;      // per second in a fight
    double down_gain = 0;       // when he goes down
    double calm_half_life = 0;  // seconds, out of the fight
    double fight_half_life = 0; // seconds, in the fight
    double peak_at = 0;         // stress that starts a peak
    double peak = 0;            // seconds it is kept up before the lull
    double lull = 0;            // seconds at least
    double lull_below = 0;      // stress at which the lull may end
    double lull_share = 0;      // pressure during the lull
    double help_from = 0;       // below this pressure no free squad joins the fight
    Curve pressure;             // stress to the share of attackers and pace
};

// How the game is watched for this module.
struct TeamGlueSettings
{
    double fighting = 0; // seconds after a player was hit in which he counts as in a fight
    double look = 0;     // seconds between 2 looks
};

struct TeamSettings
{
    TeamGlueSettings glue;
    LinkUpSettings link;
    BackupSettings backup;
    TurnedSettings turned;
    DirectorSettings director;
};

bool read_team_settings(std::string_view text, TeamSettings& out, Problems& problems);

struct PlayerPicture
{
    Handle who = kNoHandle;
    int team = 0;
    bool alive = true;
    double health = 1;  // share
    double shield = 0;  // share
    bool fighting = false; // a squad fights him or he was hit lately
};

struct MeetingPoint
{
    Vec3 position;
    std::string resource; // reserved while they go there, may be empty
    double seconds = 0;   // for the slower squad
};

class TeamWorld
{
  public:
    virtual bool position(Handle who, Vec3& out) = 0;
    // False when nobody can say or when there is no way.
    virtual bool meeting_point(SquadId a, SquadId b, MeetingPoint& out) = 0;
    virtual bool travel(SquadId squad, const Vec3& to, double& seconds) = 0;
    virtual bool sees(Handle observer, Handle target) = 0;
    // The class the game's own AI settings give an NPC, such as "spectre". Empty when nobody can say.
    virtual std::string threat_class(Handle who) = 0;
    // Players the squad fights as far as it knows.
    virtual std::vector<Handle> engaged(SquadId squad) = 0;
    // The best place for help to come in by 1 of these ways, out of the enemy's reach. False when nobody can say.
    virtual bool entry(SquadId squad, const Vec3& where, const std::vector<std::string>& ways, Vec3& out)
    {
        (void)squad, (void)where, (void)ways, (void)out;
        return false;
    }
    // Somebody outside the squads, such as a script that sends a dropship. True when it really is on its way.
    virtual bool call_task(std::string_view task, SquadId squad, Handle caller, const Vec3& where, Handle& provider,
                           double& eta) = 0;

  protected:
    ~TeamWorld() = default;
};

enum class BackupState : std::uint8_t
{
    asked,
    committed,
    arrived,
    no_answer,
    failed
};
const char* backup_state_name(BackupState state);

struct BackupRequest
{
    std::uint32_t id = 0;
    SquadId squad = kNoSquad;
    int team = 0;
    Handle caller = kNoHandle;
    std::string type;
    Vec3 where;
    Vec3 entry; // where help from outside comes in
    bool has_entry = false;
    BackupState state = BackupState::asked;
    double asked = 0;
    Handle provider = kNoHandle;
    SquadId provider_squad = kNoSquad;
    std::vector<SquadId> before; // squads there were when somebody without a name promised to come
    double due = 0; // when it was promised
    double closed = 0;
    bool announced = false;
    bool tried = false; // a script task was asked
};

enum class LinkState : std::uint8_t
{
    called,
    going
};
struct LinkUp
{
    SquadId squad = kNoSquad; // who called
    SquadId with = kNoSquad;
    LinkState state = LinkState::called;
    double called = 0;
    double answer_at = 0;
    double until = 0;
    MeetingPoint point;
    Handle holder = kNoHandle; // of the reservation
};

enum class Phase : std::uint8_t
{
    build_up,
    peak,
    lull
};
const char* phase_name(Phase phase);

struct PlayerPace
{
    Handle who = kNoHandle;
    double stress = 0;
    double at = -1; // when stress was worked out
    Phase phase = Phase::build_up;
    double phase_since = 0;
    double health = 1;
    double shield = 0;
    bool alive = true;
    double forced = -1; // pressure ordered from outside, below 0: none
};

class TeamCore final : public TeamService
{
  public:
    explicit TeamCore(Kernel& kernel);

    void configure(TeamSettings settings);
    const TeamSettings& settings() const;
    void clear();
    // Null: the squad module is off, then there is nothing to do.
    void squads(SquadService* service);
    void world(TeamWorld* world);
    // 1 step. Nothing in it depends on how often it is called.
    void tick(const std::vector<PlayerPicture>& players, double now);
    // An NPC or a player is gone for good.
    void gone(Handle who);

    std::uint32_t request_backup(SquadId squad, Handle caller, std::string_view type, const Vec3& where) override;
    bool commit_backup(std::uint32_t request, Handle provider, double eta) override;
    void backup_arrived(std::uint32_t request) override;
    void backup_failed(std::uint32_t request, std::string_view reason) override;
    std::uint32_t open_request(SquadId squad) const override;
    void changed_side(Handle soldier, int old_team, int new_team) override;
    double pressure_on(Handle player) const override;

    // Tells why a request was not sent.
    std::uint32_t ask(SquadId squad, Handle caller, std::string_view type, const Vec3& where, std::string& error);
    // The middle of a squad. False with the reason when the squad is unknown.
    bool where_is(SquadId squad, Vec3& out, std::string& error) const;
    const BackupRequest* request(std::uint32_t id) const;
    std::vector<BackupRequest> requests() const;
    // 0 to about 1, how much the squad needs that type of help.
    double need_of(SquadId squad, std::string_view type) const;
    double next_call(SquadId squad) const;
    void set_next_call(SquadId squad, double when);
    double cooldown_until(int team, std::string_view type) const;
    void set_cooldown(int team, std::string_view type, double until);

    // `with` kNoSquad: the nearest that is fit for it.
    bool link_up(SquadId squad, SquadId with, std::string& error);
    void cancel_link(SquadId squad, std::string_view reason);
    const LinkUp* link_of(SquadId squad) const;

    const PlayerPace* pace_of(Handle player) const;
    bool set_stress(Handle player, double stress, std::string& error);
    bool set_phase(Handle player, std::string_view phase, std::string& error);
    // Below 0 gives it back to the director.
    bool set_pressure(Handle player, double share, std::string& error);

  private:
    struct SquadMemo
    {
        double combat_since = -1;
        double next_call = -1;
        double next_link = -kAnyNumber;
        double arrived = -1;
        std::map<Handle, double> apart; // since when a man is out of touch
    };
    struct Turned
    {
        Handle who = kNoHandle;
        SquadId squad = kNoSquad;
        double at = 0;
        std::string threat_class;
    };

    BackupRequest* find(std::uint32_t id);
    void send(std::string kind, const BackupRequest& request, Handle source, std::string_view reason = {});
    void run_backup();
    void call_for_help(SquadId squad, SquadMemo& memo, const SquadService::Condition& facts);
    void find_provider(BackupRequest& request);
    bool send_squad(BackupRequest& request, SquadId squad, double seconds);
    void meet_newcomers(BackupRequest& request, const std::vector<SquadId>& squads);
    void run_links();
    void look_for_link(SquadId squad, SquadMemo& memo, const SquadService::Condition& facts);
    bool fits(SquadId squad, SquadId with) const;
    Handle speaker(SquadId squad) const;
    void meet(LinkUp& link);
    void part(SquadId squad, SquadMemo& memo);
    void notice_turned();
    void run_director(const std::vector<PlayerPicture>& players);
    void enter(PlayerPace& pace, Phase phase);

    Kernel* kernel_;
    TeamSettings set_;
    SquadService* squads_ = nullptr;
    TeamWorld* world_ = nullptr;
    double now_ = 0;
    std::map<SquadId, SquadMemo> memos_;
    std::vector<BackupRequest> requests_;
    std::vector<LinkUp> links_;
    std::vector<Turned> turned_;
    std::map<std::pair<int, std::string>, double> cooldowns_;
    std::map<Handle, PlayerPace> pace_;
    std::uint32_t last_request_ = 0;
};

void register_team(Registry& registry, TeamCore& core, Problems* problems = nullptr);
} // namespace npci
