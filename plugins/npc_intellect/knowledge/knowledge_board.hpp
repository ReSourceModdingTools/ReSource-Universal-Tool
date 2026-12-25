// The minds of all soldiers and the shared picture of every squad, behind the knowledge service. A soldier learns
// by perceiving or by being told; a squad knows what was said aloud, or what its leader perceived himself.
// Engine-free: the glue brings perceptions in and carries reports to the game's own memory. Frame thread only.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "../senses/senses_api.hpp"
#include "alert_core.hpp"
#include "knowledge_api.hpp"
#include "knowledge_core.hpp"

namespace npci
{
class Remains; // remains/remains_api.hpp

const char* known_by_name(KnownBy by);
const char* alert_name(AlertLevel level);
bool alert_from(std::string_view name, AlertLevel& out);
const char* search_name(SearchPhase phase);

// What the board needs from outside. Every entry may be empty.
struct KnowledgeWorld
{
    // Where a soldier of ours stands. Never asked for an opponent.
    std::function<bool(Handle soldier, Vec3& out)> place;
    // Carries a report that was heard into the game's own memory of the receiver.
    std::function<void(Handle receiver, Handle speaker, Handle who, const Vec3& position)> deliver;
    // Takes something out of the game's own memory of a soldier.
    std::function<void(Handle soldier, Handle who)> erase;
    // How far a sound goes through the open from 1 place to another, below 0 when nobody can say.
    std::function<double(const Vec3& from, const Vec3& to)> sound;
    // The ground around a point, cut into the places somebody can be in.
    std::function<std::vector<SearchPlace>(const Vec3& centre, float radius)> places;
    // Whether the soldier would see somebody who stands there. `ahead`: only when he looks that way.
    std::function<bool(Handle soldier, const Vec3& place, bool ahead)> sees;
    // The data of a weapon by the name the game gives it.
    std::function<bool(const std::string& weapon, WeaponFacts& out)> curve;
    // Expected damage per second the weapon of `who`, as the soldier's squad saw it, does to him at a distance.
    std::function<bool(Handle soldier, Handle who, double away, double& out)> harm;
    // The share of somebody at `place` that the soldiers can hit from where they stand. False when nobody can say.
    std::function<bool(const Vec3& place, const std::vector<Handle>& soldiers, double& out)> open;
    // The living who are no friends of the scanner within the radius, walls or not. Only asked for a scan.
    std::function<std::vector<std::pair<Handle, Vec3>>(const Vec3& centre, float radius, Handle scanner)> inside;
    // The side of a soldier of ours.
    std::function<bool(Handle soldier, int& out)> team;
};

class KnowledgeBoard final : public Knowledge
{
  public:
    KnowledgeBoard() = default;
    KnowledgeBoard(const KnowledgeBoard&) = delete;
    KnowledgeBoard& operator=(const KnowledgeBoard&) = delete;

    void attach(Kernel& kernel, KnowledgeWorld world);
    void configure(const KnowledgeSettings& settings);
    void configure(const AlertSettings& settings);
    bool ready() const;
    void clear();

    // A soldier with a mind. Nobody else gets one.
    void meet(Handle soldier);
    bool knows_soldier(Handle soldier) const;
    void removed(Handle who);

    void perceive(const Percept& percept);
    // `heard_from`: the opening the sound came in by, when it did not come straight. He looks there.
    // `range` above 0: how far this sound carries, in place of the range in alert.json.
    void noise(Handle soldier, std::string_view stimulus, const Vec3& where, double gap,
               const Vec3* heard_from = nullptr, double range = 0);
    // Signs from inside a marked area count as much more or less as it says.
    void mark_area(const std::string& id, const MarkedArea& area);
    bool unmark_area(const std::string& id);
    AreaWeight area_at(const Vec3& where) const;
    // Units at which something somebody does can be heard, 0: not at all.
    double heard_within(std::string_view what) const;
    // `what` happened at `where`, in the sight of the soldier or not. Recorded only when he could perceive it.
    bool witness(Handle soldier, Handle player, std::string_view what, const Vec3& where, bool in_sight,
                 double amount, Handle victim);
    void aimed_at(Handle opponent, Handle soldier, bool on_him);
    // The opponent looks towards the soldier. `strength` as look_strength gives it.
    void looked_at(Handle opponent, Handle soldier, double strength = 1);
    // Whether the soldier can tell what weapon it is, by sight or by its shot, and remembers it.
    bool saw_weapon(Handle soldier, Handle player, const SeenWeapon& weapon, const Vec3& where, bool in_sight,
                    bool fired);
    // A zone somebody made, and what the soldier makes of it. `ends` is game time, 0 when nobody knows.
    void zone_seen(Handle soldier, Handle maker, const ZoneAnswer& answer, const Vec3& centre, float radius,
                   double ends);
    // What the squad tries, so it can be learned what works. `reached`: it got to its goal.
    void plan_began(SquadId squad, const std::string& plan);
    void plan_ended(SquadId squad, bool reached);
    void soldier_lost(SquadId squad);
    // 0 to 1 for a soldier or a squad: how much its thinking matters now.
    double relevance(std::uint32_t about) const;
    void assume_shield(SquadId squad, Handle who, double share);
    void assume_weapon(SquadId squad, Handle who, const SeenWeapon& weapon);
    // A result a script reports for a plan against a player, 0 to 1.
    // Without a squad every soldier who is alive learns it, and the 1 who knows most is asked.
    void teach_tactic(Handle player, const std::string& plan, double reward, SquadId squad = kNoSquad);
    void feed_move(Handle player, std::string_view move, SquadId squad = kNoSquad);
    double balance(Handle player, SquadId squad = kNoSquad) const;
    // The soldier made a noise the opponent could hear.
    void gave_away(Handle opponent, Handle soldier);
    void tick(double now);

    // Something that can disorient went off, or will after so many seconds. `radius` is that of the danger.
    void shaken(ShakeCause from, std::string_view kind, const Vec3& where, float radius, double after);
    // Disorients 1 soldier. A stronger one that still lasts stays.
    void disorient(Handle soldier, double seconds, double strength, std::string_view cause);
    // The soldier was hit. `share` is the damage against his full health.
    void hurt_by(Handle soldier, Handle attacker, const DamageKindRow* kind, std::string_view part, double share,
                 const Vec3& where);
    // Whoever is there at this moment is known to the squad: 1 look, nobody is followed. `cone`: degrees around `toward`
    // from the centre, 0 for all around.
    void scan(SquadId squad, Handle scanner, const Vec3& centre, float radius, const Vec3& toward = {},
              double cone = 0);
    // Soldiers who are not fighting look for the dead of their side.
    void discover(Remains& remains);
    // He laid down his weapon, or took it up again. While he has none he tells nobody anything and nobody counts him.
    void surrendered(Handle who, bool on);
    bool has_surrendered(Handle who) const;
    // Out of the fight on the ground, or back in it. He still notices what goes on, but he tells nobody.
    void downed(Handle who, bool on);

    // What a script or an order says. It is marked as told by script and goes through the same doors as a report.
    bool tell_member(Handle soldier, Handle who, const Vec3& position, float error_radius, double confidence);
    bool tell_squad(SquadId squad, Handle who, const Vec3& position, float error_radius, double confidence);
    void forget_member(Handle soldier, Handle who);
    void forget_squad(SquadId squad, Handle who);
    bool forget_fact(SquadId squad, std::string_view kind, std::uint64_t subject);
    void order_alert(Handle soldier, AlertLevel level, const Vec3* where);
    void order_squad_alert(SquadId squad, AlertLevel level, const Vec3* where);
    void set_suspicion(Handle soldier, double suspicion);
    void set_squad_suspicion(SquadId squad, double suspicion);
    void look_at(Handle soldier, const Vec3& where);
    void assume_resources(SquadId squad, Handle who, const ResourceEstimate& estimate);
    void assume_awareness(Handle opponent, Handle soldier, double level);
    // False when the settings do not call it a habit.
    bool feed_habit(Handle player, const std::string& what, SquadId squad = kNoSquad);
    bool observable(std::string_view what) const;
    bool is_stimulus(std::string_view name) const;
    bool is_fact(std::string_view kind) const;
    bool give_up_search(SquadId squad);
    bool report_sector(SquadId squad, std::uint32_t sector);
    bool say(Handle speaker, Handle who);

    std::vector<Handle> soldiers() const;
    std::vector<SquadId> squads() const;
    bool has_squad(SquadId squad) const;
    SquadId squad_of(Handle soldier) const;
    bool comms(Handle soldier) const;
    std::vector<Fact> facts(SquadId squad) const;
    std::vector<Handle> players() const;
    std::vector<std::pair<Handle, ResourceEstimate>> all_resources(SquadId squad) const;
    std::vector<std::pair<Handle, Awareness>> all_awareness(Handle soldier) const;
    std::vector<Observation> all_observations(double since) const;
    double now() const;

    std::vector<Threat> threats_of_member(Handle member) const override;
    std::vector<Threat> threats_of_squad(SquadId squad) const override;
    std::vector<Contact> contacts_of_member(Handle member) const override;
    std::vector<Contact> contacts_of_squad(SquadId squad) const override;
    bool contact_of_member(Handle member, Handle who, Contact& out) const override;
    bool contact_of_squad(SquadId squad, Handle who, Contact& out) const override;
    std::vector<Fact> facts_of_squad(SquadId squad, std::string_view kind) const override;
    AlertState alert_of_member(Handle member) const override;
    AlertState alert_of_squad(SquadId squad) const override;
    bool belief(SquadId squad, Handle who, Belief& out) const override;
    ResourceEstimate resources(SquadId squad, Handle who) const override;
    Awareness awareness(Handle opponent, Handle soldier) const override;
    std::vector<Habit> habits(SquadId squad, Handle player) const override;
    std::vector<WatchedSoldier> watched(Handle opponent, const std::vector<Handle>& soldiers) const override;
    bool blind_arc(Handle opponent, const std::vector<Handle>& soldiers, float& yaw, float& half) const override;
    bool reveal_point(SquadId squad, Handle who, Handle soldier, Vec3& out, double& share) const override;
    bool best_area(SquadId squad, Handle who, float radius, Vec3& centre, double& share) const override;
    bool seen_weapon(SquadId squad, Handle who, SeenWeapon& out) const override;
    bool seen_curve(SquadId squad, Handle who, WeaponFacts& out, double& confidence) const override;
    bool weapon_curve(SquadId squad, Handle who, std::vector<std::pair<double, double>>& out) const override;
    std::vector<Prediction> predictions(SquadId squad, Handle player) const override;
    double tactic_weight(SquadId squad, std::string_view plan) override;
    double challenge(SquadId squad) const override;
    std::vector<Observation> observations(SquadId squad, double since) const override;
    bool disoriented(Handle npc, double& until, double& strength) const override;
    std::vector<Vulnerability> vulnerabilities(Handle opponent, SquadId squad) const override;
    double vulnerable(Handle opponent, SquadId squad) const override;
    void set_squad(SquadId squad, Handle leader, const std::vector<Handle>& members) override;
    void set_comms(Handle member, bool works) override;
    void note_fact(SquadId squad, const Fact& fact) override;
    void note_observation(const Observation& observation) override;
    void note_stimulus(Handle member, std::string_view stimulus, const Vec3& where, double strength) override;
    bool begin_search(SquadId squad, Handle target, const std::vector<SearchPlace>& places) override;
    SearchState search(SquadId squad) const override;
    std::vector<SearchTask> search_tasks(SquadId squad, const std::vector<Handle>& members) override;
    void spot_seen(SquadId squad, std::uint32_t place, std::uint32_t spot, Handle by, double see_chance) override;
    void release_search(SquadId squad, Handle member) override;
    void end_search(SquadId squad) override;

  private:
    struct Daze
    {
        double until = 0;
        double seconds = 0;
        double strength = 0;
        std::string cause;
        Vec3 blur; // where the places he perceives slip to, at most 1 long
    };
    struct Weak
    {
        Vulnerability state;
        bool on = false;
        bool told = false; // while on: it was announced
        double told_at = 0;
        bool ever_told = false;
    };
    // What a soldier learned of 1 opponent, by noticing it himself or from a squad mate who called it out. It is his:
    // it goes with him to another squad and is gone when he dies.
    struct Lessons
    {
        HabitModel habits;
        PlayerModel player;
        ThreatModel threat;
        double moved = 0; // when he noted the movement last
        bool ever_moved = false;
        std::map<std::pair<std::string, Handle>, double> counted; // what and to whom, when he noted it last
    };
    struct Mind
    {
        Memory memory;
        std::map<Handle, Lessons> lessons; // by opponent
        AlertLadder ladder;
        SquadId squad = kNoSquad;
        bool comms = true;
        double voiced = 0; // when it last voiced a suspicion
        bool ever_voiced = false;
        Daze daze;
    };
    // Where somebody nobody perceives may be.
    struct Lost
    {
        BeliefModel model;
        double since = 0;
        double perceived = -1; // of the contact the belief started from
        double reach = 0;      // seconds of running `places` cover, or will once the job that widens them ran
        double looked = 0;     // when somebody looked at the places last
        std::vector<SearchPlace> places;
        Vec3 centre;
        float radius = 0;
    };
    struct Favour
    {
        Vec3 centre;
        float radius = 0;
        double until = 0;
    };
    struct Plan
    {
        std::string name; // empty while none runs
        Handle against = kNoHandle;
        double hits = 0;
        double losses = 0;
    };
    struct Squad
    {
        Handle leader = kNoHandle;
        std::vector<Handle> members;
        Memory board;
        AlertLadder ladder;
        Search search;
        std::map<Handle, ResourceModel> resources;
        std::map<Handle, ThreatCall> warned; // when it called out how dangerous each is
        std::set<Handle> called;           // opponents that were called out
        std::set<Handle> sighted;          // and those that were seen since
        std::map<Handle, Handle> in_sight; // opponent to who sees it
        std::map<Handle, Lost> lost;
        std::map<Handle, Favour> favours;
        double looked = 0;      // when the running round of looks at the places of the lost ones began
        std::uint64_t turn = 0; // of the job that does the looking, 0 while none waits
        Plan plan;
        std::map<Handle, NotedRows> noted;
        std::map<Handle, std::map<std::string, Weak>> weak; // opponent and row
        std::map<Handle, double> open;                      // see KnowledgeWorld::open
        double open_looked = 0;
    };
    // A blast on its way.
    struct Shake
    {
        ShakeRow row;
        Vec3 where;
        float radius = 0;
        double due = 0;
    };
    // A worry on its way to the others.
    struct Worry
    {
        Handle speaker = kNoHandle;
        SquadId squad = kNoSquad;
        double suspicion = 0;
        double search = 1;
        Vec3 where;
        double due = 0;
    };

    Mind* mind(Handle soldier);
    const Mind* mind(Handle soldier) const;
    Squad* squad(SquadId id);
    const Squad* squad(SquadId id) const;
    float gap(Handle a, Handle b) const;
    float sound_gap(const Vec3& from, const Vec3& to) const;
    void update_beliefs(SquadId id, Squad& group);
    void find_places(Lost& lost, const Contact& contact) const;
    void begin_looks(SquadId id, Squad& group);
    bool look_step(SquadId id, std::uint64_t turn);
    void look_for(const Squad& group, Lost& lost) const;
    void begin_widening(SquadId id, Handle who, const Lost& lost);
    void widen(SquadId id, Handle who, double reach);
    void update_moves();
    Handle opponent_of(SquadId id) const;
    bool newest_contact(const std::vector<Handle>& soldiers, Handle who, Contact& out) const;
    // The soldiers of a squad, or every soldier without one.
    std::vector<Handle> people(SquadId id) const;
    // The soldier himself and the squad mates he can tell at once.
    std::vector<Handle> told_by(Handle soldier) const;
    // What the soldier who has most of this kind of evidence learned of him. Null when nobody has any.
    template <class Evidence>
    const Lessons* most_learned(const std::vector<Handle>& soldiers, Handle who, Evidence evidence) const;
    void learn(Lessons& lessons, const Observation& record, const ObservationRow& row) const;
    double threat_of(const Squad& group, Handle who, std::string& threat_class) const;
    void appraise(Squad& group, Handle who, double value, const std::string& threat_class);
    void moment(std::string_view kind, const Observation& record, double seconds);
    bool hears(Handle listener, Handle speaker) const;
    double luck(Handle speaker);
    void take(Handle soldier, Mind& own, const Perception& perception, bool own_perception);
    void onto_board(SquadId id, Squad& group, const Perception& perception, Handle source);
    void rate(SquadId id, Squad& group, Handle who, const Contact& contact, Handle source);
    void announce(Handle soldier, SquadId id, Squad& group, const Contact& contact);
    void begin_report(Handle soldier, SquadId id, const Contact& contact);
    void deliver(const Report& report);
    void deliver(const Worry& worry);
    void voice(Handle soldier, Mind& own, std::string_view stimulus, const Vec3& where);
    void update_sight(SquadId id, Squad& group);
    void update_alert(Handle soldier, Mind& own);
    void update_search(SquadId id, Squad& group);
    void squad_alert_changed(SquadId id, const Squad& group, AlertLevel before);
    void stand_down(Squad& group);
    void searching(Squad& group, bool on);
    void sector_said(SquadId id, Squad& group, std::uint32_t sector, Handle by);
    static double daze_left(const Daze& daze, double now);
    void shake(const Shake& what);
    void run_shakes();
    OpponentView view_of(SquadId id, const Squad& group, Handle who, const std::vector<Contact>& others) const;
    // Adds what has to be announced to `said`.
    void judge(SquadId id, Squad& group, Handle who, const std::vector<Contact>& others, std::vector<Event>& said);
    void look_how_open(SquadId id, Squad& group);
    std::set<Handle> judged(SquadId id, const Squad& group) const;
    void update_weak();
    void forget_means(SquadId id, Squad& group, Handle who);
    void drop_contact(SquadId id, Squad& group, Handle who);
    Event event(std::string_view kind, Handle source, Handle subject, SquadId id) const;
    void publish_contact(std::string_view kind, Handle source, SquadId id, const Contact& contact);
    void alert_event(std::string_view kind, Handle source, SquadId id, AlertLevel before, const AlertState& after);

    Kernel* kernel_ = nullptr;
    std::uint64_t rounds_ = 0; // never set back, a job of the level before must not fit a new squad
    KnowledgeWorld world_;
    KnowledgeSettings settings_;
    AlertSettings alert_;
    bool have_settings_ = false;
    bool have_alert_ = false;
    double now_ = 0;
    std::map<Handle, Mind> minds_;
    std::map<SquadId, Squad> squads_;
    std::map<std::pair<Handle, Handle>, AwarenessModel> awareness_; // opponent and soldier
    std::map<Handle, double> shot_;  // when each was perceived to shoot last
    ObservationLog log_;
    Reports reports_;
    std::vector<Worry> worries_;
    std::map<std::string, MarkedArea> areas_;
    std::vector<Shake> shakes_;
    std::set<Handle> yielded_;
    std::set<Handle> downed_;
};

// Everything of the module that script can read, set and call. `problems` gets what the registry refused.
void register_knowledge(Registry& registry, KnowledgeBoard& board, Problems* problems = nullptr);
} // namespace npci
