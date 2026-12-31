// The acts with the wounded and the dead: finds who needs one, casts the parts, and takes everybody through the
// stages. All rows come from medic.json. Engine-free: the game is behind MedicWorld.
#pragma once

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "../kernel/registry.hpp"
#include "medic_api.hpp"

namespace npci
{
enum class SubjectKind : std::uint8_t
{
    soldier, // on his feet
    downed,  // on the ground, alive
    captive, // gave himself up
    body     // dead, as the service "remains" keeps him
};

enum class CastFrom : std::uint8_t
{
    mate,   // same side as the subject
    foe,    // another side
    anybody // creatures and machines too, whichever side
};

// A named number of a person, a body or the act, and where it has to lie. A number nobody knows does not fit.
struct FactRange
{
    std::string fact;
    double low = 0;
    double high = std::numeric_limits<double>::infinity();
};

// Who does something in the act besides the subject.
struct PartRow
{
    std::string id;
    CastFrom from = CastFrom::mate;
    std::vector<std::string> classes; // AI classes of the game, empty: any
    std::string ability;              // of outfit.json, empty: anybody
    double within = 0;                // of the subject
    std::vector<FactRange> when;
};

struct ClipRow
{
    std::string part;
    std::vector<std::string> clips;    // 1 of them by chance, of those his model has
    std::vector<std::string> fallback; // when none of `clips` can be played
    std::vector<std::string> cut_before;
    bool hold_death = false; // the event that would kill him comes but does nothing
    bool dies = false;       // the end the clip has in store for him is meant
    bool room = false;       // only a clip that carries him into nothing until it ends
    double begin = 0;        // seconds into the clip. It is played where he is then, not around the place of the act
    double lets_go = -1;     // seconds into the clip where his weapon falls, unless the clip says it. Below 0: it does not
    double again = 0;        // where a drag that goes on begins it, `again_shift` from where he is. 0: as the first time
    Vec3 again_shift;
    double end = 0;          // seconds into the clip where the next stage takes over from it, 0: at its end
    // It lays him over the pose he is in: turned by `turn` degrees from how he faces, `shift` forward and left of where
    // he is. For a clip that carries nobody anywhere, so it may begin inside.
    bool joins = false;
    double turn = 0;
    Vec3 shift;
    bool stays = false; // the loop goes on when the act is over, until somebody plays something else with him
};

struct GoRow
{
    std::string part;
    bool to_place = false; // else to the subject
    double apart = 0;
};

enum class StageRoot : std::uint8_t
{
    act,     // where the act began
    subject, // where the subject is now
    lead,    // where the first part is now, looking at the subject
    place
};

enum class StageDrag : std::uint8_t
{
    none,
    once,  // turned so that the clip carries the subject to the place
    repeat // again until he is there
};

enum class EffectKind : std::uint8_t
{
    mark,        // the subject has the fact "mark.<what>" from now on
    publish,     // an event of the kind `what`
    found,       // the body counts as found by the first living part
    remove_body, // it is gone from the level
    let_die,     // the downed man is not kept alive any longer
    stabilise,   // his time does not run out any more
    heal,        // a standing man has at least the share `amount` of his health
    get_up,      // he is back in the fight, with at least the share `amount` of his health
    drop_weapon  // his weapon falls, when he still has it
};

struct MedicEffectRow
{
    EffectKind kind = EffectKind::mark;
    std::string what;
    double amount = 0;
};

struct MedicStageRow
{
    std::string id;
    std::vector<GoRow> go;
    double timeout = 0; // on top of the time the way takes
    std::vector<ClipRow> clips;
    double low = 0, high = 0; // seconds, both 0: until the clips are over
    StageRoot root = StageRoot::act;
    StageDrag drag = StageDrag::none;
    double blend = 0; // seconds everybody takes into his place in the clips, 0: as every clip
    std::vector<MedicEffectRow> effects; // when the stage is over
    bool last = false;              // the act ends here though rows follow
};

struct MedicActRow
{
    std::string id;
    SubjectKind of = SubjectKind::body;
    std::vector<FactRange> when;
    double rank = 0; // the highest that fits goes first, and takes over from a lower one that yields
    double weight = 1;
    double chance = 1;
    double again = 0; // seconds until the same subject can have this act again
    bool yields = false;
    std::vector<PartRow> parts;
    std::string place; // "cover", or a row of world.json "clip_places". Empty: right there
    double place_within = 0;
    std::vector<MedicStageRow> stages;
    std::vector<FactRange> stop; // any living part this fits breaks it off
    std::string on_stop;         // the stage that is played then
};

// Who falls and lies there instead of dying at once, and how long he has.
struct DownRow
{
    std::string id;
    std::vector<FactRange> when;
    double chance = 0;
    double low = 0, high = 0;
};

struct MedicSettings
{
    double look = 0;    // seconds between 2 looks for something to do
    double retry = 0;   // after an act that could not be cast or placed
    double arrived = 0; // units from where he was sent that count as there
    std::vector<std::string> deadly; // clip events that end a life
    std::vector<std::string> drops;  // clip events that take the weapon from whoever plays it
    double way_step = 0;             // the way of a clip is looked at this often
    double margin = 0;               // a clip is cut this long before such an event
    double least = 0;                // a clip that would be shorter than this after the cut is not played
    std::string walk;                // kind of the order that sends somebody to his part
    double walk_priority = 0;
    bool walk_at_risk = false;       // he goes although he can be shot at on the way
    std::vector<DownRow> downable;
    double disabled_low = 0, disabled_high = 0; // seconds a disabled man has, both 0: no end
    std::vector<MedicActRow> acts;
};

bool read_medic_settings(std::string_view text, MedicSettings& out, Problems& problems);

struct ClipMoment
{
    std::string name;    // the event of the engine
    std::string options; // what it says
    double at = 0;
};

struct ClipLook
{
    double seconds = 0;
    double gives_way = 0; // the next clip of a living man begins here, while this one fades. 0: at the end
    bool loops = false;
    bool events_known = false;
    std::vector<ClipMoment> events;
    Vec3 travel;
};

struct PersonLook
{
    Vec3 place;
    double yaw = 0;
    int team = 0;
    std::string kind; // AI class of the game
    bool alive = false;
    bool downed = false;
    bool disabled = false; // downed, but not by a deadly hit
    bool stood_down = false;
    bool lies = false; // downed, and on the ground already
    bool free = false; // nothing else owns his body
};

struct BodyLook
{
    std::uint64_t id = 0;
    Handle actor = kNoHandle; // the entity that plays the dead man's clips
    Vec3 place;
    double yaw = 0;
    int team = 0;
    double died = 0;
    bool found = false;
};

struct PlaceLook
{
    Vec3 position;
    double yaw = 0;
    bool has_yaw = false;
};

struct PartPlay
{
    Handle who = kNoHandle;
    std::string clip;
    double until = 0; // seconds after its start
    bool hold_death = false;
    double repeats = 0; // seconds in all, when the clip begins again until then
    double begin = 0;   // it starts so far into the clip, where he is
    bool placed = false; // it starts there around the place all the same
    bool stays = false;  // the loop has no end
    double blend = 0;    // seconds he takes into his place, 0: as every clip
};

class MedicWorld
{
  public:
    virtual std::vector<Handle> soldiers() = 0;
    // Every other NPC there is.
    virtual std::vector<Handle> others() = 0;
    virtual std::vector<BodyLook> bodies() = 0;
    virtual bool person(Handle who, PersonLook& out) = 0;
    virtual bool fact(Handle who, std::string_view name, double& out) = 0;
    virtual bool can(Handle who, std::string_view ability) = 0;
    // False when his model has no such clip.
    virtual bool clip(Handle who, const std::string& name, ClipLook& out) = 0;
    virtual bool place(const std::string& kind, Handle who, const Vec3& around, double within, PlaceLook& out) = 0;
    // The corners of the way on foot, both ends included. Empty when there is none.
    virtual std::vector<Vec3> way(Handle who, const Vec3& from, const Vec3& to) = 0;
    // What he needs to get there, below 0 when that is not known.
    virtual double travel_seconds(Handle who, const Vec3& to) = 0;
    // Nothing is in the way of a body that is carried from here to there.
    virtual bool clear(const Vec3& from, const Vec3& to) = 0;
    virtual bool walk(Handle who, const Vec3& to, double seconds) = 0;
    virtual void stop_walk(Handle who) = 0;
    // Everybody at once, from 1 origin.
    virtual bool play(const std::vector<PartPlay>& parts, const Vec3& at, double yaw, std::string& error) = 0;
    // Where he begins in the clip, seen from the place it is played around, and how far he is turned there.
    virtual bool begins(Handle who, const std::string& clip, Vec3& offset, double& turn) = 0;
    // How far it has carried him so many seconds after its start, seen from how he faces.
    virtual bool carries(Handle who, const std::string& clip, double seconds, Vec3& out) = 0;
    virtual void stop(Handle who) = 0;
    // The planner leaves him alone until then, 0 gives him back.
    virtual void own(Handle who, double until) = 0;
    // His weapon falls the way every other does that a soldier loses. False when he has none to lose.
    virtual bool drop_weapon(Handle who) = 0;
    virtual bool set_downable(Handle who, bool on) = 0;
    virtual bool heal(Handle who, double health) = 0;
    virtual bool get_up(Handle who, double health) = 0;
    virtual void found(std::uint64_t body, Handle by) = 0;
    virtual void remove_body(std::uint64_t body) = 0;

  protected:
    ~MedicWorld() = default;
};

class MedicCore final : public Medic
{
  public:
    MedicCore(Kernel& kernel, MedicWorld& world);

    void configure(MedicSettings settings);
    const MedicSettings& settings() const
    {
        return settings_;
    }
    // A new level: nobody is known.
    void clear();
    // Breaks everything off and gives everybody back.
    void release_all();
    void gone(Handle who);
    void tick(double now);
    // Somebody went down: the next tick does not wait for its turn to look.
    void look_now()
    {
        next_look_ = 0;
    }

    bool busy(Handle who) const override;
    std::string_view act_of(Handle who) const override;
    std::vector<ClipReport> coverage() override;

  private:
    struct Subject
    {
        SubjectKind kind = SubjectKind::soldier;
        std::uint64_t key = 0; // his handle, or the number of the body
        Handle actor = kNoHandle;
        Vec3 place;
        double yaw = 0;
        int team = 0;
        double died = 0;
        bool found = false;
    };
    using SubjectId = std::pair<bool, std::uint64_t>; // whether it is a body, and its key
    struct Memory
    {
        SubjectKind kind = SubjectKind::soldier;
        double since = 0;
        double until = 0;         // a downed man's end
        double low = 0, high = 0; // seconds he has once he is down, 0: nobody said
        std::map<std::string, double> next; // act: not before then
        std::set<std::string> marks;
        std::map<std::string, std::string> pose; // part: his clip of an act that yields, so he keeps lying the same way
        std::map<std::string, std::set<std::string>> shown; // act, stage and part: clips he had, until he had all
        bool fallen = false;     // an act brought him to the ground since he went down
        std::string kept;        // why no act began with him, told once
        std::optional<double> luck; // whether he is one of those who can be downed, drawn once
        bool downable = false;
    };
    struct Playing
    {
        const ClipRow* row = nullptr;
        std::string clip;
        ClipLook look;
        double begin = 0; // seconds into the whole clip, all below count from there
        double own = 0;   // seconds into the clip where it is over by itself
        double until = 0; // the same where it is ended
        double hands_over = std::numeric_limits<double>::infinity(); // the same where the next stage takes over
        double again = 0; // game time the clip of a body has to be started again, 0: never
        double drops = std::numeric_limits<double>::infinity(); // game time his weapon falls
    };
    struct Running
    {
        const MedicActRow* act = nullptr;
        SubjectId subject;
        SubjectKind kind = SubjectKind::soldier;
        std::map<std::string, Handle> cast; // "subject" too
        std::size_t stage = 0;
        Vec3 root;
        double yaw = 0;
        double begun = 0;    // how far the clip turned him where it began, from that yaw
        bool rooted = false; // a clip was played around it
        PlaceLook place;
        bool has_place = false;
        std::map<std::string, Playing> playing;
        double ends = 0;
        bool pulled = false;   // this stage dragged him before
        double left_to_go = 0; // of the way to the place when the drag was started
        double pulls = 0;      // how far the clip that runs now brings him
        bool stopping = false;
        bool body_gone = false; // the act itself took it away
    };

    std::vector<Subject> look_for_subjects(double now);
    void keep_downable(double now);
    void let_die(Handle who, Memory& memory);
    void seek(const Subject& subject, double now);
    bool fits(const std::vector<FactRange>& when, const Subject& subject, double now);
    bool subject_fact(const Subject& subject, std::string_view name, double now, double& out);
    bool person_fits(const std::vector<FactRange>& when, Handle who, const Vec3& subject);
    bool cast(const MedicActRow& act, const Subject& subject, std::map<std::string, Handle>& out);
    bool can_play(const MedicActRow& act, const std::string& part, Handle who);
    bool can_show(const ClipRow& row, Handle who);
    bool room_for(Handle who, const std::string& clip, double seconds);
    bool draw_clip(const ClipRow& row, Handle who, const std::string& before,
                   std::set<std::string>* shown, bool again, Playing& out);
    bool usable(const ClipRow& row, Handle who, const std::string& clip, bool again, Playing& out);
    bool begin(const MedicActRow& act, const Subject& subject, std::map<std::string, Handle> cast, double now);
    bool enter(Running& run, std::size_t stage, double now);
    bool play(Running& run, const MedicStageRow& stage, double now);
    Vec3 moved(Handle who, const Playing& playing, double seconds);
    bool lay_drag(Running& run, const MedicStageRow& stage, const Vec3& from);
    void stand_on(Running& run, const std::string& part, bool turns);
    void replay(Running& run, double now);
    void let_fall(Running& run, double now);
    void tell_kept(const Subject& subject, Memory& memory, const std::string& act);
    bool step(Running& run, double now); // false: it is over
    bool arrived(const Running& run, const MedicStageRow& stage);
    double near_enough(const GoRow& go) const
    {
        return std::max(go.apart, settings_.arrived);
    }
    void finish_stage(Running& run, const MedicStageRow& stage);
    void release(Running& run);
    bool present(const Running& run);
    bool stopped(const MedicActRow& act, SubjectKind kind, const std::map<std::string, Handle>& cast,
                 const Vec3& root);
    bool where(const Running& run, const std::string& part, Vec3& out, double& yaw);
    Handle lead(const Running& run) const;
    void tell(const Running& run, std::string_view kind, std::string_view phase);
    const Running* running(Handle who) const;

    Kernel& kernel_;
    MedicWorld& world_;
    MedicSettings settings_;
    std::map<SubjectId, Memory> memory_;
    std::vector<BodyLook> bodies_;
    std::vector<Running> running_;
    std::map<std::string, int> shown_;          // act, stage, part and clip
    std::map<std::string, std::string> failed_; // act: why it could not be done the last time
    double next_look_ = 0;
};

// The names of the module for script. Called by the glue and the tests.
void register_medic(Registry& registry, MedicCore& core, Problems* problems);
} // namespace npci
