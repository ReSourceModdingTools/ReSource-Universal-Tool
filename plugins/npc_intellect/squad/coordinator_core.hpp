// The mind of a squad: it takes what the squad honestly knows, keeps the chain of command, the moods, the plan, the
// spots and the turns to shoot, and puts out orders and reports as events. Engine-free: the glue fills a SquadPicture
// and answers the questions of SquadWorld.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../kernel/kernel.hpp"
#include "assign_core.hpp"
#include "cover_fire_core.hpp"
#include "group_core.hpp"
#include "morale_core.hpp"
#include "plan_core.hpp"
#include "squad_api.hpp"
#include "tactics_core.hpp"

namespace npci
{
// How raw numbers of a fight become shares from 0 to 1.
struct FeatureSettings
{
    double closing_speed = 0;     // units a second at which the enemy counts as storming, or as running away
    double closing_half_life = 0; // seconds
    double unseen_full = 0;       // seconds without being hit until the squad counts as unnoticed
    double heavy_damage = 0;      // damage of 1 round above which it counts as heavy
    double sector_turn = 0;       // how much turning around costs when sectors are shared out
    double mates_radius = 0;      // farther from the middle than this is scattered
    double threat_weight = 0;     // soldiers that a full threat counts as on top of 1
    double hurt_weight = 0;       // share of his strength that an enemy hurt as badly as can be has lost
    double blind_share = 0;       // of his chance to hit, for a man who does not see the enemy himself
    double rally_edge = 0;        // how much of a rally call is left at the edge of its radius
    double kill_zone = 0;         // share of the mean reach within which an enemy has walked into an ambush
    double challenge_weight = 0;  // how much the wish to press harder or ease off moves the number of attackers
    double reload_expected_below = 0; // share of his magazine below which an enemy is expected to reload soon
    double unseen_ability = 0;    // how much an ability counts that nobody saw him use, against one that was seen
};

// All of npc-tactics.json.
struct SquadSettings
{
    TacticsSettings tactics;
    MoraleSettings morale;
    CoverFireSettings fire;
    PlanSettings planning;
    LookaheadSettings lookahead;
    TargetSettings targets;
    FeatureSettings features;
    std::vector<ReadyAnswer> ready;
    // What the squad can be told to do by one word, such as "search", to the plan that does it.
    std::map<std::string, std::string, std::less<>> ordered_plans;
};

bool read_squad_settings(std::string_view text, SquadSettings& out, Problems& problems);

// What a man's shots at 1 enemy are worth from where he is now.
struct ShotOdds
{
    Handle enemy = kNoHandle;
    double hit = 0;        // 0 to 1, a round of his at what he can see of the enemy
    double per_second = 0; // share of the enemy's full health
};

// 1 member as he is now. Mates see each other and talk, so this is honest.
struct MemberPicture
{
    Handle who = kNoHandle;
    bool alive = true;
    Vec3 position;
    Vec3 facing;
    double health = 1;       // of his full health
    double ammo = 1;         // of his magazine
    WeaponFigures weapon;
    double cover = -1;       // 0 to 1, -1 not known
    bool reloading = false;
    bool moving = false;
    bool sees_enemy = false;
    bool lane_blocked = false;
    bool can_act = true;     // no script or forced animation owns him
    double exposed = 0;      // seconds in the open so far
    double noticed = 0;      // 0 to 1, how much the enemy who knows most of him knows
    bool unnoticed = false;  // no enemy is aware of him
    std::vector<ShotOdds> odds; // empty while his weapon's figures are not known
};

// An opponent as the squad knows him.
struct EnemyPicture
{
    Threat threat;
    double danger = 1;     // 1 is about 1 soldier
    bool visible = false;
    double hurt = 0;       // 0 to 1, as seen
    double reloading = 0;  // 0 to 1, as heard or counted
    double seconds_unseen = 0;
    double healing = 0;       // 0 to 1
    double shield_broken = 0; // 1 fading to 0 after a break that was seen
    bool unaware = false;     // of every man of the squad
    Vec3 aim;                 // out of sight: where he most likely is or comes into view
    bool has_aim = false;
    Facts will;               // what he does next to how likely it is, as learned from him
    Facts habits;             // what he tends to do, 0 to 1, less when little of it was seen
    double magazine = 1;      // share left, as counted from the shots the squad saw and heard
    double ability_ready = 0; // 0 to 1
    bool ability_seen = false; // false: that he has one is only assumed
    double evidence = 0;      // 0 to 1, how much the magazine and the ability rest on
};

struct SquadPicture
{
    std::vector<MemberPicture> members;
    std::vector<EnemyPicture> enemies;
    std::string state = "relaxed"; // "relaxed", "suspicious", "search" or "combat"
    Facts world; // features only the world can tell: cov, rts, ang, chk, hgt, ehg, standing_high
    bool friend_present = false;
    double challenge = 0; // -1 ease off to 1 press harder
};

struct PlaceWish
{
    SquadId squad = kNoSquad;
    Handle who = kNoHandle;
    std::string place;
    std::string role;
    std::string verb;
    int element = 0;
    int seat = 0;    // his number inside the element
    int variant = 0; // grows when the last answer did not work out
    Vec3 from;
    Threat threat;
    bool has_threat = false;
    Vec3 around; // somebody named this point: a place near it is wanted
    bool has_around = false;
    std::vector<std::string> taken;
};

struct PlaceFound
{
    std::string resource;
    std::vector<std::string> blocks;
    Vec3 position;
    Vec3 watch;
    bool has_watch = false;
    double travel = 0;  // seconds
    double exposed = 0; // seconds of it in the open
    bool safe = true;   // the way there has cover for every dash
    bool stays = false; // the place is what he aims at, he does not go there. `travel` is then how long it takes
                        // from his act until it has its effect, such as a grenade's flight and fuse
};

class SquadWorld
{
  public:
    // False: there is no such place. The order then goes out without a position when it can do without.
    virtual bool place(const PlaceWish& wish, PlaceFound& out) = 0;
    // Directions somebody could come from, for all round watch. Empty when they are not known.
    virtual std::vector<Sector> sectors(SquadId squad) = 0;
    // What experience says about a plan against these enemies. 1 when it says nothing.
    virtual double learned(SquadId squad, std::string_view plan)
    {
        (void)squad;
        (void)plan;
        return 1;
    }
    // The ground a fight can be played out on. False when it is not known.
    virtual bool ground(SquadId squad, PlayedGround& out)
    {
        (void)squad;
        (void)out;
        return false;
    }

  protected:
    ~SquadWorld() = default;
};

// A squad as a whole, for the debug view and for script.
struct SquadView
{
    SquadId squad = kNoSquad;
    int team = 0;
    std::string plan;
    std::string step;
    double plan_since = 0;
    double step_since = 0;
    double progress = 0; // 0 to 1
    bool forced = false; // the plan came from outside
    std::string state;
    CommandState command = CommandState::none;
    double command_since = 0;
    Handle leader = kNoHandle;
    Handle next = kNoHandle;
    int backup = 0;
    double pressure = 1;
    double threat = 0;
    double enemy_strength = 0;
    double enemy_distance = -1;
    double full_strength = 0;
    FireMode fire = FireMode::hold;
    double silent = 0;
    double silence_bound = 0;
    double opening = 0; // 0 to 1, how little the enemy can shoot back right now
    double ability = 0; // 0 to 1, how ready the enemies' abilities are
    double challenge = 0;
    double shooters = 0; // share of the men that may be on 1 enemy
    bool waits = false;  // for the right moment of its step
    bool keeps_bound = true;
    bool held_down = false;
    std::string last_failure;
    std::string last_repair;
};

enum class Answer : std::uint8_t
{
    none,      // no order
    on_the_way, // said, not yet heard
    accepted,
    delayed,
    refused,
    done,
    failed
};
const char* answer_name(Answer answer);

class Coordinator
{
  public:
    explicit Coordinator(Kernel& kernel);

    void configure(SquadSettings settings);
    const SquadSettings& settings() const;
    void clear();
    double now() const;

    SquadGroups& groups();
    const SquadGroups& groups() const;
    SquadId create(int team, double now);
    // Fails when the group is unknown.
    bool join(SquadId to, Handle who, const TraitRow& traits, double now);
    void leave(Handle who);
    bool merge(SquadId into, SquadId from, double loss_carry, double now);
    SquadId split(SquadId from, const std::vector<Handle>& leaving, double now);

    // 1 look at a squad. Call it as often as there is time; nothing in it depends on how often.
    void look(SquadId id, const SquadPicture& picture, SquadWorld& world, double now);

    // Things that happen between looks.
    void hurt(Handle who, double damage_share, Handle by, double now);
    void near_miss(Handle who, double distance, double damage, double now);
    void did_damage(Handle who, double share, bool shield_broken, bool down, double now);
    // The squad learns it after a human delay when a mate saw it, else when he stays silent for too long.
    void died(Handle who, bool witnessed, double now);
    void machine_turned(SquadId id, double gain, const Vec3& where, double radius, double now);
    void flanked(Handle who, double now);
    // Starts the drill of that name at the next look.
    void trigger(SquadId id, std::string_view what);
    void backup(SquadId id, int state, double now);
    void pressure(SquadId id, double share);
    void level(SquadId id, double aggression, double difficulty);

    // He let go of something that has its effect `seconds` from now, such as a grenade.
    void thrown(Handle who, double seconds, double now);
    void order_done(Handle who, std::uint64_t order, bool success, std::string_view reason, double now);
    // With `world` everybody gets a place of his own for `place`, near `position` when there is 1.
    std::uint64_t give_order(const Order& order, double now, SquadWorld* world = nullptr);
    // Orders given to a whole squad from outside stop holding it. False when the squad is unknown.
    bool end_orders(SquadId id);
    bool order_for(Handle who, double now, Order& out) const;
    // The newest order, also when he has not heard it yet, and what became of it.
    Answer answer_of(Handle who, double now, Order* out) const;

    // Ordered from outside the squad. Each goes the way the squad itself would go. False with the reason.
    bool set_leader(SquadId id, Handle who, double now, std::string& error);
    bool force_plan(SquadId id, std::string_view plan, double now, std::string& error);
    // `what` is a key of "ordered_plans".
    bool order_plan(SquadId id, std::string_view what, double now, std::string& error);
    bool abort_plan(SquadId id, double now, std::string& error);
    bool set_step(SquadId id, std::string_view step, double now, std::string& error);
    bool set_role(Handle who, std::string_view role, double now, std::string& error);
    bool set_element(Handle who, int element, std::string& error);
    bool set_traits(Handle who, const TraitRow& traits, std::string& error);
    bool set_morale(Handle who, MoraleState state, double now, std::string& error);
    bool set_sector(Handle who, const Vec3* watch, std::string& error); // null: back to the squad's own choice
    bool set_target(Handle who, Handle target, std::string& error);     // kNoHandle: back to the squad's own choice
    bool rally(SquadId id, Handle by, double now, std::string& error);
    bool break_contact(SquadId id, double now, std::string& error);
    // "" gives the choice back to the plan.
    bool force_fire(SquadId id, std::string_view mode, double now, std::string& error);
    // Added to what the squad works out for itself.
    void bias(SquadId id, Facts plans);
    void override_features(SquadId id, Facts features);

    ReservationTable& reservations();
    const ReservationTable& reservations() const;
    bool reserve(const Reservation& wanted, double now, Handle* holder);
    bool take_token(Handle who, Token token, double now);
    void drop_token(Handle who, Token token);
    bool has_token(Handle who, Token token) const;
    FireSlot fire_slot(Handle who, double now) const;
    double silence_bound(SquadId id) const;

    bool view(Handle who, double now, MemberView& out) const;
    bool view(SquadId id, double now, SquadView& out) const;
    double tuning(SquadId id, std::string_view key, double fallback) const;
    bool condition(SquadId id, double now, SquadService::Condition& out) const;
    // Null when the man is unknown.
    MoraleMind* morale_of(Handle who);
    const MoraleMind* morale_of(Handle who) const;
    MoraleContext surroundings(Handle who, double now) const;
    // What the last choice of a plan was made with, null when the squad is unknown.
    const Facts* features(SquadId id) const;
    const Facts* biases(SquadId id) const;
    const Facts* overrides(SquadId id) const;
    std::vector<PlanScore> scores(SquadId id, double now) const;
    bool sector_of(Handle who, Vec3& out) const;
    Handle target_of(Handle who) const;
    // False when the squad has not shared out who answers `event`.
    bool assignment_of(Handle who, std::string_view event, Assignment& out) const;

  private:
    struct Heard // an order on its way to a man or already his
    {
        Order order;
        Answer answer = Answer::on_the_way;
        double arrived = -1; // when he was at the spot
        bool stays = false;  // he acts from where he is
        bool news = true;    // somebody else tells him, and it is not what he does already
    };
    struct Man
    {
        MoraleMind mind;
        SquadId squad = kNoSquad;
        std::string role;
        int element = 0;
        int seat = 0;
        std::string fire; // how the running step wants him to shoot, empty: his own choice
        std::map<std::string, std::string, std::less<>> duties; // his role in each prepared answer, by event
        std::vector<Heard> orders; // the last is the newest
        MemberPicture seen;
        double died_at = -1;
        double dead_known_at = -1; // when the squad will have understood it
        double rally_free_at = -kAnyNumber;
        Handle shot_at = kNoHandle;
        bool target_forced = false;
        Vec3 sector;
        bool has_sector = false;
        bool sector_forced = false;
    };
    struct Starting // 1 of those who have to arrive together
    {
        Handle who = kNoHandle;
        std::uint64_t order = 0;
        double travel = 0;
        double lead = 0;
        double away = 0; // from his spot when he was told
        bool stays = false;
    };
    struct Run // the running plan
    {
        std::string plan;
        std::size_t step = 0;
        double begun = 0;
        double step_begun = 0;
        double excused = 0;  // seconds the squad could not act through no fault of the plan
        double strength = 0; // living men when the step began
        int variant = 0;
        double tries = 0;
        double stretch = 0;
        double travel = 0; // seconds the longest way of this step takes
        std::vector<Starting> together;
        double meet = -1;     // when they are to be there
        double burst_at = -1; // when what was thrown goes off
        bool active = false;
        bool waits = false;
        bool issued = false;
        bool forced = false;
    };
    struct Unit // what the squad has in mind
    {
        Run run;
        PlanMemory memory;
        FireSchedule fire;
        TokenPool tokens;
        Facts features, chosen_features, plan_bias, forced_features;
        std::string trigger;
        std::string state;
        std::string forced_fire;
        std::string last_failure, last_repair;
        std::vector<EnemyPicture> enemies;
        std::vector<Shooter> shooters;
        double standing_until = -1; // orders from outside hold until then
        int standing_priority = 0;
        double combat_since = -1;
        double last_decision = -kAnyNumber;
        double last_look = -1;
        double next_break = 0;
        double pressure = 1;
        int backup = 0;
        double base_lost_since = -1, pinned_since = -1, contact_lost_since = -1, quiet_since = -1;
        double last_hurt = -kAnyNumber;
        double last_gap = -kAnyNumber;  // last moment the squad could not keep its fire up
        double last_down = -kAnyNumber; // last moment of fire that keeps heads down
        double closing = 0;             // units a second, above 0 the enemy comes nearer
        double nearest = -1;
        double enemy_strength = 0;
        double last_throw = -kAnyNumber;
        double chase_since = -1; // the enemy is running from the squad
        Vec3 chase_from;
        double challenge = 0;
        Facts learned;
        bool safe_route = true;
        bool morale_broke = false, leader_down = false, helper_lost = false, surprised = false;
        bool route_blocked = false, cover_spoiled = false, collapsed = false;
        double status_call = -kAnyNumber;
        bool alone = false;
        double rally_until = -1;
        Handle rally_by = kNoHandle;
        Lookahead lookahead;
        double played_at = -kAnyNumber;
        bool playing = false;
        std::uint32_t serial = 0; // tells an old lookahead job from the current one
        Facts worth;              // plan to what the lookahead gave it
    };

    Man* man_of(Handle who);
    const Man* man_of(Handle who) const;
    Unit* unit_of(SquadId id);
    const Unit* unit_of(SquadId id) const;
    MoraleContext around(const Group& group, const Unit& unit, const Man& him, double now) const;
    Event report(std::string kind, const Group& group, Handle source, double now) const;
    Handle nearest_mate(const Group& group, const Vec3& to, Handle except) const;
    bool commanded(const Group& group, double now) const;
    // Men a plan can count on. A man who runs is only good for a plan that gets everybody out.
    int hands(const Group& group, bool withdraws, double now) const;
    bool held_down(const Unit& unit, double now) const;
    double skill(const Group& group) const;
    double shooter_share(const Group& group, const Unit& unit) const;
    PlanQuestion question(const Group& group, const Unit& unit, const Facts& extra, double now) const;
    Facts extra_worth(const Unit& unit) const;
    double progress(const Unit& unit, double now) const;

    void mood_changed(Group& group, Unit& unit, Handle who, Man& him, MoraleChange change, double now);
    void learn_losses(Group& group, Unit& unit, double now);
    void pass_command(Group& group, Unit& unit, double now);
    void run_rally(Group& group, Unit& unit, double now);
    void check_alone(Group& group, Unit& unit, double now);
    void measure(Group& group, Unit& unit, const SquadPicture& picture, double now);
    void share_targets(Group& group, Unit& unit);
    void share_sectors(Group& group, Unit& unit, SquadWorld& world);
    void run_fire(Group& group, Unit& unit, double now);
    Candidate candidate(const GroupMember& member, const Man& him, double now) const;
    // Shares out who answers what may happen next.
    void share_answers(Group& group, double now);
    // How he shoots now: as told from outside, else as his part in what is happening, else as the step says.
    const std::string& fire_of(const Unit& unit, const Man& him) const;
    void run_plan(Group& group, Unit& unit, SquadWorld& world, double now);
    void start_plan(Group& group, Unit& unit, const PlanTemplate& plan, bool forced, double now);
    void stop_plan(Group& group, Unit& unit, std::string_view why, double now);
    void enter_step(Group& group, Unit& unit, double now);
    void next_step(Group& group, Unit& unit, const PlanTemplate& plan, double now);
    void staff_plan(Group& group, Unit& unit, const PlanTemplate& plan, bool swap);
    void issue_step(Group& group, Unit& unit, const PlanTemplate& plan, SquadWorld& world, double now);
    // The features and what became of the orders of this step.
    Facts step_facts(const Group& group, const Unit& unit, const PlanStep& step, double now) const;
    // Holds back those who have not started yet when 1 of the others takes longer than the window allows.
    void keep_together(Group& group, Unit& unit, double now);
    // Whether a man who was to come unseen did.
    void count_flank(const Group& group, Handle who, bool success, double now) const;
    bool step_done(const Group& group, const Unit& unit, const PlanStep& step, double now) const;
    StepWatch watch_step(const Group& group, Unit& unit, const PlanTemplate& plan, double now);
    // False when no repair of the failure is left.
    bool repair_step(Group& group, Unit& unit, const PlanTemplate& plan, std::string_view failure, double now);
    // `wait` is how much later than the others he starts. Returns the id of the order.
    std::uint64_t hand_order(Group& group, Unit& unit, Handle who, Man& him, Order order, const PlaceFound* place,
                             bool must, double wait, double now);
    // Whether an order asks for what the last one already does.
    bool goes_on(const Heard& last, const Order& next, double now) const;
    static const Heard* current(const Man& him);
    static Heard* current(Man& him);
    void look_ahead(const Group& group, Unit& unit, SquadWorld& world, double now);
    void drop_work(Handle who, Man& him);

    Kernel* kernel_;
    SquadSettings set_;
    SquadGroups groups_;
    std::unordered_map<Handle, Man> men_;
    std::map<SquadId, Unit> units_;
    ReservationTable reserved_;
    std::uint64_t last_order_ = 0;
};
} // namespace npci
