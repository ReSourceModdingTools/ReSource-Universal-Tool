// Tests of plugins/npc_intellect/medic: who takes part in an act, that no clip kills somebody it should not, that
// everybody is given back, and that the shipped rows load.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/medic/medic_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
Vec3 turned(const Vec3& way, double yaw);

constexpr Handle kPatient = 1, kMedic = 2, kMate = 3, kFoe = 4, kBody = 50;

struct Man
{
    PersonLook look;
    std::map<std::string, double, std::less<>> facts{{"mechanical", 0}};
    std::set<std::string, std::less<>> abilities;
};

struct Played
{
    Handle who;
    std::string clip;
    double until;
    double yaw;
    bool hold_death;
    double repeats;
    Vec3 at;
    double begin;
    bool placed, stays;
    double blend;
};

struct FakeWorld final : MedicWorld
{
    std::map<Handle, Man> men;
    std::vector<BodyLook> dead;
    std::map<std::string, ClipLook> clips;
    std::map<std::string, std::pair<Vec3, double>> starts; // where the body begins in a clip, and its turn
    std::map<std::string, std::vector<std::pair<double, Vec3>>> curves; // where it has carried him by when
    PlaceLook spot;
    bool has_spot = false, way_clear = true;
    double carried_s = 0; // up to where somebody asked how far a clip carries
    std::set<Handle> given_up; // no longer in a squad
    std::vector<Played> played;
    std::map<Handle, Vec3> walks;
    std::vector<Vec3> corners; // of every way
    std::optional<Vec3> blocked; // no straight line leads there
    double travel_s = 0, walk_s = 0;
    std::map<Handle, double> owned;
    std::map<Handle, double> up, healed;
    std::map<Handle, bool> downable;
    std::vector<std::uint64_t> found_bodies, removed_bodies;
    std::vector<Handle> drops;

    std::vector<Handle> soldiers() override
    {
        std::vector<Handle> out;
        for (const auto& [who, man] : men)
            if (!given_up.count(who))
                out.push_back(who);
        return out;
    }
    std::vector<Handle> others() override
    {
        return {};
    }
    std::vector<BodyLook> bodies() override
    {
        return dead;
    }
    bool person(Handle who, PersonLook& out) override
    {
        const auto man = men.find(who);
        if (man == men.end())
            return false;
        out = man->second.look;
        return true;
    }
    bool fact(Handle who, std::string_view name, double& out) override
    {
        const auto man = men.find(who);
        if (man == men.end())
            return false;
        const auto known = man->second.facts.find(name);
        if (known == man->second.facts.end())
            return false;
        out = known->second;
        return true;
    }
    bool can(Handle who, std::string_view ability) override
    {
        return men[who].abilities.count(ability) != 0;
    }
    bool clip(Handle, const std::string& name, ClipLook& out) override
    {
        const auto known = clips.find(name);
        if (known == clips.end())
            return false;
        out = known->second;
        return true;
    }
    bool place(const std::string&, Handle, const Vec3&, double, PlaceLook& out) override
    {
        out = spot;
        return has_spot;
    }
    bool clear(const Vec3&, const Vec3& to) override
    {
        return way_clear && !(blocked && distance_2d(to, *blocked) < 1);
    }
    std::vector<Vec3> way(Handle, const Vec3& from, const Vec3& to) override
    {
        std::vector<Vec3> out{from};
        out.insert(out.end(), corners.begin(), corners.end());
        out.push_back(to);
        return out;
    }
    double travel_seconds(Handle, const Vec3&) override
    {
        return travel_s;
    }
    bool walk(Handle who, const Vec3& to, double seconds) override
    {
        walk_s = seconds;
        walks[who] = to;
        return true;
    }
    void stop_walk(Handle who) override
    {
        walks.erase(who);
    }
    bool play(const std::vector<PartPlay>& parts, const Vec3& at, double yaw, std::string&) override
    {
        for (const PartPlay& part : parts)
            played.push_back({part.who, part.clip, part.until, yaw, part.hold_death, part.repeats, at, part.begin,
                              part.placed, part.stays, part.blend});
        return true;
    }
    bool carries(Handle, const std::string& clip, double seconds, Vec3& out) override
    {
        carried_s = seconds;
        const auto known = clips.find(clip);
        if (known == clips.end())
            return false;
        out = known->second.travel * static_cast<float>(std::min(1.0, seconds / known->second.seconds));
        if (const auto curve = curves.find(clip); curve != curves.end())
        {
            const auto& points = curve->second;
            out = points.back().second;
            for (std::size_t i = 1; i < points.size(); ++i)
                if (seconds < points[i].first)
                {
                    const double share = (seconds - points[i - 1].first) / (points[i].first - points[i - 1].first);
                    out = points[i - 1].second +
                          (points[i].second - points[i - 1].second) * static_cast<float>(std::max(0.0, share));
                    break;
                }
        }
        return true;
    }
    bool begins(Handle, const std::string& clip, Vec3& offset, double& turn) override
    {
        const auto known = starts.find(clip);
        if (known == starts.end())
            return false;
        offset = known->second.first;
        turn = known->second.second;
        return true;
    }
    int stops = 0;
    void stop(Handle) override
    {
        ++stops;
    }
    void own(Handle who, double until) override
    {
        owned[who] = until;
    }
    bool drop_weapon(Handle who) override
    {
        drops.push_back(who);
        return true;
    }
    bool set_downable(Handle who, bool on) override
    {
        downable[who] = on;
        return true;
    }
    bool heal(Handle who, double health) override
    {
        healed[who] = health;
        return true;
    }
    bool get_up(Handle who, double health) override
    {
        up[who] = health;
        return true;
    }
    void found(std::uint64_t body, Handle) override
    {
        found_bodies.push_back(body);
    }
    void remove_body(std::uint64_t body) override
    {
        removed_bodies.push_back(body);
        dead.clear();
    }

    void add(Handle who, float x, int team, bool downed = false)
    {
        Man man;
        man.look.place = {x, 0, 0};
        man.look.team = team;
        man.look.alive = true;
        man.look.free = true;
        man.look.downed = downed;
        men[who] = man;
    }
    void add_clip(const char* name, double seconds, bool loops = false, double kill = -1, Vec3 travel = {})
    {
        ClipLook look;
        look.seconds = seconds;
        look.loops = loops;
        look.events_known = true;
        look.travel = travel;
        if (kill >= 0)
            look.events.push_back({"AE_SV_VSCRIPT_CALLBACK", "kill", kill});
        clips[name] = look;
    }
    const Played* last(Handle who) const
    {
        for (auto it = played.rbegin(); it != played.rend(); ++it)
            if (it->who == who)
                return &*it;
        return nullptr;
    }
};

const std::string kHead = R"({"format": "npc-intellect-medic-v1",
 "glue": {"look_s": 0.1, "retry_s": 1, "arrived": 10, "walk_order": "advance", "walk_priority": 5},
 "safety": {"deadly_events": ["kill"], "drop_events": ["AE_WPN_DROP"], "margin_s": 0.2, "way_step_s": 0.1, "least_s": 0.5}, )";

struct Stage
{
    Kernel kernel;
    FakeWorld world;
    MedicCore core{kernel, world};
    double now = 1;

    explicit Stage(const std::string& rows)
    {
        MedicSettings settings;
        Problems problems;
        const bool good = read_medic_settings(kHead + rows + "}", settings, problems);
        check(good && problems.empty(), "the rows of the test load");
        core.configure(std::move(settings));
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end; now += 0.05)
        {
            kernel.begin_tick(now, -1, 0);
            core.tick(now);
        }
    }
};

const std::string kTend = R"("acts": [
 {"id": "tend", "of": "downed", "when": {"mark.tended": [0, 0]}, "rank": 10, "again_s": 6,
  "parts": [{"id": "medic", "from": "mate", "ability": "treat", "within": 500}],
  "stages": [
   {"id": "come", "timeout_s": 5, "go": [{"part": "medic", "to": "subject", "apart": 40}],
    "clips": [{"part": "subject", "clips": ["lie"]}]},
   {"id": "work", "seconds": [2, 2], "clips": [
     {"part": "subject", "clips": ["lie"]}, {"part": "medic", "clips": ["kneel"]}],
    "effects": [{"do": "mark", "what": "tended"}]}]},
 {"id": "pose", "of": "downed", "when": {}, "rank": 1, "again_s": 0, "yields": true,
  "stages": [{"id": "lie", "seconds": [100, 100], "clips": [{"part": "subject", "clips": ["lie"]}]}]}])";

void shipped_tests()
{
    std::string text;
    read_file(npci_tests::profile_folder() / "medic.json", text);
    MedicSettings settings;
    Problems problems;
    check(read_medic_settings(text, settings, problems) && problems.empty(), "medic.json loads without a remark");
    check(!settings.acts.empty() && !settings.downable.empty() && !settings.deadly.empty(), "medic.json has its rows");

    // As in Titanfall 2 nobody lives on after a clip of a death, and only who was helped gets up.
    int stands = 0, falls = 0;
    for (const MedicActRow& act : settings.acts)
    {
        bool helped = std::any_of(act.when.begin(), act.when.end(), [](const auto& fact) {
            return fact.fact == "mark.tended" && fact.low >= 1;
        });
        for (const MedicStageRow& stage : act.stages)
        {
            const auto does = [&](EffectKind kind) {
                return std::any_of(stage.effects.begin(), stage.effects.end(),
                                   [&](const MedicEffectRow& effect) { return effect.kind == kind; });
            };
            const std::size_t next = static_cast<std::size_t>(&stage - act.stages.data()) + 1;
            const auto goes_on = [&](const ClipRow& row) {
                return row.end > 0 && next < act.stages.size() && act.stages[next].clips.size() == 1 &&
                       act.stages[next].clips.front().joins && act.stages[next].clips.front().stays;
            };
            for (const ClipRow& row : stage.clips)
                check(stage.drag != StageDrag::repeat || (row.end > 0 && row.again > 0 && row.again < row.end),
                      "medic.json: only the pulling of a drag is repeated");
            if (act.of == SubjectKind::downed)
                for (const ClipRow& row : stage.clips)
                {
                    check(row.part != "subject" || !row.hold_death || does(EffectKind::let_die) || goes_on(row),
                          "medic.json: who is shown dying dies, or is left before he lies there dead");
                    // The falls end early for the pose he lies there with, a drag before he is let go.
                    if (row.end > 0 && stage.drag == StageDrag::none)
                    {
                        ++falls;
                        check(goes_on(row) && row.room && does(EffectKind::drop_weapon),
                              "medic.json: a fall goes over into lying there, with empty hands");
                        check(row.lets_go >= 0 || row.hold_death,
                              "medic.json: his weapon falls as he is hit, or where the clip of a death says it");
                    }
                }
            if (does(EffectKind::get_up))
            {
                ++stands;
                check(helped, "medic.json: nobody gets up unhealed");
            }
            helped = helped || std::any_of(stage.effects.begin(), stage.effects.end(), [](const auto& effect) {
                         return effect.kind == EffectKind::mark && effect.what == "tended";
                     });
        }
    }
    check(stands >= 1, "medic.json: who was helped gets up");
    check(falls >= 2, "medic.json: there is more than 1 way to go down");
    check(!settings.drops.empty(), "medic.json names the event his weapon falls with");

    problems.clear();
    check(!read_medic_settings(R"({"format": "npc-intellect-medic-v0"})", settings, problems) && !problems.empty() &&
              !settings.acts.empty(),
          "a file of another format is refused and changes nothing");
    problems.clear();
    const std::string wrong = kHead + R"("acts": [{"id": "a", "of": "body", "rank": 1, "again_s": 0,
        "stages": [{"id": "s", "clips": [{"part": "nobody", "clips": ["x"]}]}]}]})";
    check(!read_medic_settings(wrong, settings, problems), "a clip for a part nobody has is refused");
}

void tend_tests()
{
    Stage stage(kTend);
    stage.world.add_clip("lie", 2, true);
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2, true);
    stage.run(0.3);
    check(stage.core.act_of(kPatient) == "pose", "a downed man alone lies in his pose");

    stage.world.add(kMate, 100, 2);
    stage.world.add(kMedic, 300, 2);
    stage.world.men[kMedic].abilities.insert("treat");
    stage.run(2);
    check(stage.core.act_of(kMedic) == "tend" && !stage.core.busy(kMate),
          "only who can treat comes, though he is farther");
    check(stage.core.act_of(kPatient) == "tend", "the act takes over from the pose");
    const auto walk = stage.world.walks.find(kMedic);
    check(walk != stage.world.walks.end() && std::fabs(walk->second.x - 30) < 1, "he goes to the near side of him");
    check(stage.world.owned[kMedic] == 0, "his planner still has him while he walks");

    stage.world.men[kMedic].look.place = {38, 0, 0};
    stage.run(0.5);
    check(stage.world.owned[kMedic] > stage.now && stage.world.last(kMedic)->clip == "kneel", "then he kneels");
    const auto kneels = [&] {
        return std::count_if(stage.world.played.begin(), stage.world.played.end(),
                             [](const Played& one) { return one.clip == "kneel"; });
    };
    stage.run(2.5);
    check(kneels() == 1 && stage.world.last(kMedic)->repeats > 1, "a short clip repeats for as long as the stage lasts");
    check(!stage.core.busy(kMedic) && stage.world.owned[kMedic] == 0, "he is given back");
    stage.run(8);
    check(kneels() == 1 && stage.core.act_of(kPatient) == "pose", "a man who was tended is not tended again");
}

// An act that begins with the hit comes once, with another clip each time, and what it lets die dies with its last clip.
void fall_tests()
{
    Stage stage(R"("acts": [
 {"id": "wall", "of": "downed", "when": {"fallen": [0, 0], "since_s": [0, 1]}, "rank": 9, "again_s": 0,
  "stages": [{"id": "slide", "clips": [
    {"part": "subject", "hold_death": true, "clips": ["slide_a", "slide_b"]}], "effects": [{"do": "let_die"}]}]}])");
    FakeWorld& world = stage.world;
    for (const char* const name : {"slide_a", "slide_b"})
    {
        world.add_clip(name, 3);
        world.clips[name].events = {{"AE_WPN_DROP", "", 0.5}, {"kill", "", 1.2}};
        world.clips[name].gives_way = 2.8;
    }
    world.add(kPatient, 0, 2);
    std::set<std::string> seen;
    for (int i = 0; i < 2; ++i)
    {
        stage.run(0.3);
        world.played.clear();
        world.drops.clear();
        world.downable.clear();
        world.men[kPatient].look.downed = true;
        stage.run(0.2);
        check(world.played.size() == 1 && world.played.front().until == 2.8 && world.played.front().hold_death &&
                  world.drops.empty(),
              "fall: it is shown to where it fades into the next");
        seen.insert(world.played.empty() ? std::string() : world.played.front().clip);
        stage.run(0.4);
        check(world.drops.size() == 1, "fall: his weapon falls with it, once");
        stage.run(2);
        check(world.downable.empty(), "fall: he lives until it is over");
        stage.run(0.4);
        check(world.downable.count(kPatient) && !world.downable[kPatient] && world.played.size() == 1,
              "fall: then he dies and nothing else is shown");
        world.men[kPatient].look.downed = false;
    }
    check(seen.size() == 2, "fall: every way before one comes again");
    stage.run(0.3);
    world.played.clear();
    world.men[kPatient].look.lies = world.men[kPatient].look.downed = true;
    stage.run(0.3);
    check(world.played.empty(), "fall: who is on the ground already does not fall");
}

// A fall is left inside for the pose he lies there with, which is laid over him and has no end.
void join_tests()
{
    const std::string rows = R"("acts": [{"id": "falls", "of": "downed", "when": {"fallen": [0, 0]}, "rank": 9, "again_s": 0,
 "stages": [
  {"id": "fall", "clips": [{"part": "subject", "room": true, "clips": ["fall"], "end_s": 2, "lets_go_s": 0}],
   "effects": [{"do": "drop_weapon"}]},
  {"id": "lie", "seconds": [0.2, 0.2], "clips": [{"part": "subject", "clips": ["loop"], "begin_s": 4,
   "joins": {"turn": 30, "ahead": 10, "left": 5}, "stays": true}]}]}])";
    const auto scene = [&](double kill, double yaw) {
        auto stage = std::make_unique<Stage>(rows);
        stage->world.add_clip("fall", 5, false, kill, {-60, 0, 0});
        stage->world.add_clip("loop", 12, true);
        stage->world.add(kPatient, 0, 2, true);
        stage->world.men[kPatient].look.yaw = yaw;
        return stage;
    };
    {
        const auto stage = scene(3, 90);
        FakeWorld& world = stage->world;
        stage->run(1.9);
        check(world.played.size() == 1 && world.played.front().until > 2.2 && world.carried_s == 2,
              "join: the fall runs on under the next clip, and only its way up to there needs room");
        check(world.drops.size() == 1, "join: his weapon falls as he is hit, not when he lies there");
        // He was carried back, and looks somewhere else by now.
        world.men[kPatient].look.place = {0, -60, 0};
        world.men[kPatient].look.yaw = 10;
        stage->run(0.2);
        const Played* const lies = world.last(kPatient);
        check(world.played.size() == 2 && lies->clip == "loop" && lies->begin == 4 && lies->placed && lies->stays,
              "join: then he lies there, from inside the loop");
        check(std::fabs(lies->yaw - 120) < 0.01 && std::fabs(lies->at.x + 5) < 0.01 && std::fabs(lies->at.y + 50) < 0.01,
              "join: laid over him, from how the fall left him");
        stage->run(1);
        check(!stage->core.busy(kPatient) && world.stops == 0 && world.played.size() == 2,
              "join: the loop goes on when the act is over");
    }
    {
        const auto stage = scene(1.5, 0);
        stage->run(0.5);
        check(stage->world.played.empty(), "join: a fall that would kill him before that is not shown");
    }
    {
        const auto stage = scene(-1, 0);
        stage->world.way_clear = false;
        stage->run(0.5);
        check(stage->world.played.empty(), "join: nor one there is no room for");
    }
    {
        const auto stage = scene(-1, 0);
        // Half way of the fall, 1 second of 2: something stands there, though where he ends is free.
        Vec3 half;
        stage->world.carries(kPatient, "fall", 1, half);
        const PersonLook& he = stage->world.men[kPatient].look;
        stage->world.blocked = he.place + turned(half, he.yaw);
        stage->run(0.5);
        check(stage->world.played.empty(), "join: nor one with something in the middle of its way");
    }
    {
        const auto stage = scene(-1, 0);
        stage->world.clips["fall"].seconds = 1.5;
        stage->run(0.5);
        check(stage->world.played.empty(), "join: nor one that is over before");
    }
    MedicSettings settings;
    Problems problems;
    check(!read_medic_settings(kHead + R"("acts": [{"id": "a", "of": "downed", "rank": 1, "again_s": 0, "stages": [
        {"id": "s", "clips": [{"part": "subject", "clips": ["fall"], "end_s": 2}]}]}]})", settings, problems),
          "join: a fall that is left for nothing is refused");
}

// A clip shown from inside: what came before in it neither counts nor happens.
void begin_tests()
{
    const auto shows = [](double begin, double kill) {
        Stage stage(R"("acts": [{"id": "up", "of": "downed", "when": {}, "rank": 1, "again_s": 60,
 "stages": [{"id": "up", "clips": [{"part": "subject", "clips": ["react"], "begin_s": )" +
                    std::to_string(begin) + R"(}], "effects": [{"do": "get_up", "health": 0.6}]}]}])");
        stage.world.add_clip("react", 4.5, false, kill);
        stage.world.clips["react"].events.push_back({"AE_WPN_DROP", "", 0.3});
        stage.world.add(kPatient, 0, 2, true);
        stage.run(2.2);
        const bool early = !stage.world.up.empty();
        stage.run(0.6);
        const Played* const last = stage.world.last(kPatient);
        return last && last->begin == begin && std::fabs(last->until - 2.5) < 0.001 && !early &&
               stage.world.up.count(kPatient) && stage.world.drops.empty();
    };
    check(shows(2, 0.6), "begin: he is up when what is left of it is over");
    check(!shows(2, 2.1), "begin: a deadly event after it still counts");
    check(!shows(5, -1), "begin: past its end there is nothing to show");
}

// Nothing fits a man who is down: that is told, once.
void kept_tests()
{
    Stage stage(kTend);
    int told = 0;
    stage.kernel.listen([&](const Event& event) {
        told += event.kind == "medic.act" && event.text("phase") == "failed";
    });
    stage.world.add(kPatient, 0, 2, true);
    stage.run(4);
    stage.kernel.deliver(stage.now);
    check(told == 1 && !stage.core.busy(kPatient), "a downed man without any clip is told of once");
}

void given_up_tests()
{
    Stage stage(kTend);
    stage.world.add_clip("lie", 2, true);
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2);
    stage.world.add(kMedic, 300, 2);
    stage.world.men[kMedic].abilities.insert("treat");
    stage.run(0.3);
    stage.world.men[kPatient].look.downed = true;
    stage.world.given_up.insert(kPatient);
    stage.run(0.3);
    check(stage.core.act_of(kPatient) == "tend", "whom his squad gave up is still tended");
    stage.run(5.2);
    check(!stage.core.busy(kMedic) && stage.core.act_of(kPatient) == "pose",
          "and still lies in his pose when the medic did not reach him");
    stage.world.men[kPatient].look.downed = false;
    stage.run(0.3);
    check(!stage.core.busy(kPatient), "until he is on his feet");
}

void broken_tests()
{
    Stage stage(kTend);
    stage.world.add_clip("lie", 2, true);
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2, true);
    stage.world.add(kMedic, 45, 2);
    stage.world.men[kMedic].abilities.insert("treat");
    stage.run(0.5);
    check(stage.core.busy(kMedic), "the act runs");
    stage.world.men.erase(kPatient);
    stage.core.gone(kPatient);
    check(!stage.core.busy(kMedic) && stage.world.owned[kMedic] == 0, "the medic is free when the man is gone");

    Stage far(kTend);
    far.world.add_clip("lie", 2, true);
    far.world.add_clip("kneel", 1);
    far.world.add(kPatient, 0, 2, true);
    far.world.add(kMedic, 300, 2);
    far.world.men[kMedic].abilities.insert("treat");
    far.run(5.6);
    check(!far.core.busy(kMedic) && !far.world.walks.count(kMedic), "who does not get there in time is sent no more");
}

// Begun while it has to stop, it would be over in the next step and used up for a long time.
void waits_tests()
{
    Stage stage(R"("acts": [
 {"id": "treat", "of": "soldier", "when": {"health": [0, 0.5]}, "rank": 5, "again_s": 60,
  "parts": [{"id": "medic", "from": "mate", "ability": "treat", "within": 800}],
  "stages": [{"id": "work", "root": "subject", "seconds": [1, 1], "clips": [{"part": "medic", "clips": ["kneel"]}],
    "effects": [{"do": "heal", "health": 1}]}],
  "stop_when": {"enemy": [1]}}])");
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2);
    stage.world.add(kMedic, 45, 2);
    stage.world.men[kMedic].abilities.insert("treat");
    stage.world.men[kPatient].facts["health"] = 0.3;
    stage.world.men[kMedic].facts["health"] = 1;
    stage.world.men[kMedic].facts["enemy"] = 1;
    stage.run(6);
    check(!stage.core.busy(kMedic) && stage.world.played.empty(), "an act does not begin while its stop_when holds");
    stage.world.men[kMedic].facts["enemy"] = 0;
    stage.run(8);
    check(stage.world.healed.count(kPatient) == 1 && stage.world.healed[kPatient] == 1,
          "it begins soon after that and gives the man his health back");
}

// The start of a clip may lie far from the place it is played around.
void stands_tests()
{
    Stage stage(R"("acts": [
 {"id": "treat", "of": "soldier", "when": {"health": [0, 0.5]}, "rank": 5, "again_s": 60, "parts": [],
  "stages": [{"id": "work", "root": "subject", "seconds": [3, 3],
    "clips": [{"part": "subject", "clips": ["pain"]}]}]}])");
    stage.world.add_clip("pain", 1);
    stage.world.starts["pain"] = {{0, 100, 40}, 90};
    stage.world.add(kPatient, 200, 2);
    stage.world.men[kPatient].facts["health"] = 0.3;
    stage.run(0.3);
    const Played* const one = stage.world.last(kPatient);
    check(one != nullptr, "the clip plays");
    if (!one)
        return;
    const double angle = one->yaw / 57.295779513;
    check(std::fabs(one->at.x - 100 * std::sin(angle) - 200) < 0.1 &&
              std::fabs(one->at.y + 100 * std::cos(angle)) < 0.1 && std::fabs(one->yaw + 90) < 0.1,
          "it begins where he stands and the way he faces");
    check(std::fabs(one->at.z + 40) < 0.1, "and at the height he is at");
}

std::string fall(const std::string& extra)
{
    return R"("acts": [{"id": "fall", "of": "downed", "when": {}, "rank": 1, "again_s": 100,
     "stages": [{"id": "fall", "clips": [{"part": "subject", "clips": ["fall"], "else": ["lie"])" +
           extra + "}]}]}]";
}

void deadly_tests()
{
    const auto shown = [](Stage& stage, double kill) {
        stage.world.add_clip("fall", 4, false, kill);
        stage.world.add_clip("lie", 1);
        stage.world.add(kPatient, 0, 2, true);
        stage.run(0.2);
        const Played* const one = stage.world.last(kPatient);
        return one ? *one : Played{};
    };
    {
        Stage stage(fall(""));
        const Played one = shown(stage, 2);
        check(one.clip == "fall" && std::fabs(one.until - 1.8) < 0.001 && !one.hold_death,
              "a clip that kills is cut before that");
    }
    {
        Stage stage(fall(R"(, "hold_death": true)"));
        const Played one = shown(stage, 2);
        check(one.clip == "fall" && std::fabs(one.until - 4) < 0.001 && one.hold_death,
              "with the death held off it is shown to its end");
    }
    {
        Stage stage(fall(R"(, "dies": true)"));
        const Played one = shown(stage, 2);
        check(one.clip == "fall" && std::fabs(one.until - 4) < 0.001 && !one.hold_death,
              "a death that is meant comes");
    }
    {
        Stage stage(fall(""));
        check(shown(stage, 0.1).clip == "lie", "a clip that kills at once gives way to the other one");
    }
    {
        Stage stage(fall(""));
        stage.world.add_clip("fall", 4);
        stage.world.clips["fall"].events_known = false;
        stage.world.add(kPatient, 0, 2, true);
        stage.run(1);
        check(stage.world.played.empty(), "a clip nobody knows the events of is not played");
        bool told = false;
        for (const ClipReport& item : stage.core.coverage())
            told = told || (item.clip == "fall" && item.shown == 0 && !item.reason.empty());
        check(told, "and the coverage says why");
    }
}

void drag_tests()
{
    Stage stage(R"("acts": [
     {"id": "drag", "of": "downed", "when": {}, "rank": 1, "again_s": 100, "place": {"kind": "cover", "within": 900},
      "stages": [{"id": "drag", "root": "subject", "drag": "repeat", "clips": [
       {"part": "subject", "clips": ["drag"]}]}]}])");
    stage.world.add_clip("drag", 1, false, -1, {-100, 0, 0});
    stage.world.add(kPatient, 0, 2, true);
    stage.world.has_spot = true;
    stage.world.spot.position = {0, 250, 0};
    stage.world.way_clear = false;
    stage.run(0.5);
    check(stage.world.played.empty(), "nobody is dragged through something");
    stage.world.way_clear = true;
    stage.run(1.2);
    check(stage.world.played.size() == 1 && std::fabs(std::remainder(stage.world.played[0].yaw - 270, 360.0)) < 0.01,
          "a clip that goes backwards is turned so that it goes to the place");
    stage.world.men[kPatient].look.place = {0, 100, 0};
    stage.run(1);
    check(stage.world.played.size() == 2, "it goes on while he is not there");
    stage.world.men[kPatient].look.place = {0, 230, 0};
    stage.run(1.2);
    check(stage.world.played.size() == 2 && !stage.core.busy(kPatient), "and ends before it would go past the place");
}

void drag_corner_tests()
{
    Stage stage(R"("acts": [
     {"id": "drag", "of": "downed", "when": {}, "rank": 1, "again_s": 100, "place": {"kind": "cover", "within": 900},
      "stages": [{"id": "drag", "root": "subject", "drag": "repeat", "clips": [
       {"part": "subject", "clips": ["drag"]}]}]}])");
    stage.world.add_clip("drag", 2, false, -1, {-100, 0, 0});
    stage.world.add(kPatient, 0, 2, true);
    stage.world.has_spot = true;
    stage.world.spot.position = {50, 200, 0};
    stage.world.corners = {{50, 0, 0}};
    stage.world.blocked = stage.world.spot.position;
    stage.run(0.4);
    const Played* const one = stage.world.last(kPatient);
    check(one && std::fabs(std::remainder(one->yaw - 180, 360.0)) < 0.01, "around a corner he is pulled to it first");
    stage.world.men[kPatient].look.place = {50, 0, 0};
    stage.world.corners.clear();
    stage.world.blocked.reset();
    stage.run(0.8);
    check(stage.world.played.size() == 2 &&
              std::fabs(std::remainder(stage.world.played.back().yaw - 270, 360.0)) < 0.01,
          "not past it, but on from there");
}

Vec3 turned(const Vec3& way, double yaw)
{
    const float c = static_cast<float>(std::cos(yaw / 57.29577951308232)), s = static_cast<float>(std::sin(yaw / 57.29577951308232));
    return {way.x * c - way.y * s, way.x * s + way.y * c, way.z};
}

// The real clips of the pair, measured on their roots, and the way of a recording: 195 units, he lies turned away.
void drag_whole_tests()
{
    std::string text;
    read_file(npci_tests::profile_folder() / "medic.json", text);
    const auto scene = [&](Vec3 cover) {
        auto stage = std::make_unique<Stage>(kTend);
        MedicSettings settings;
        Problems problems;
        read_medic_settings(text, settings, problems);
        std::erase_if(settings.acts, [](const MedicActRow& act) { return act.id != "dragged_to_cover"; });
        stage->core.configure(std::move(settings));
        FakeWorld& world = stage->world;
        world.add_clip("pt_wounded_drag_zinger_A", 10.167, false, 9.67, {-47.9f, 96.8f, 0});
        world.add_clip("pt_wounded_drag_zinger_B", 10.167);
        world.add_clip("pt_wounded_drag_zinger_A_idle", 12.667, true);
        world.add_clip("pt_wounded_drag_zinger_B_idle", 12.667, true);
        world.add_clip("CQB_knockback_pain_react", 4.3);
        for (const char* const name : {"pt_wounded_drag_zinger_A", "pt_wounded_drag_zinger_B", "pt_wounded_drag_zinger_A_idle"})
            world.starts[name] = {};
        world.curves["pt_wounded_drag_zinger_A"] = {{0, {}},           {0.667, {}},         {1, {-9, 5, 0}},
                                                    {1.433, {-30, 17, 0}}, {1.667, {-35, 24, 0}}, {2, {-36, 36, 0}},
                                                    {2.333, {-35, 45, 0}}, {2.533, {-35, 47, 0}}, {4, {-35, 47, 0}},
                                                    {9.5, {-47.9f, 96.8f, 0}}};
        world.add(kPatient, 0, 2, true);
        world.men[kPatient].look.place = {-9837, -715, 0};
        world.men[kPatient].look.yaw = -151;
        world.men[kPatient].look.lies = true;
        world.men[kPatient].facts["exposed"] = 1;
        world.add(kMedic, -9800, 2);
        world.men[kMedic].look.place = {-9800, -715, 0};
        world.men[kMedic].abilities.insert("treat");
        world.has_spot = true;
        world.spot.position = cover;
        return stage;
    };
    // Lets the game carry him: around the place the clip was played, by all it has moved him by then.
    const auto carry = [](Stage& stage, double& started, std::size_t& seen, double& farthest) {
        FakeWorld& world = stage.world;
        const Played* const now = world.last(kPatient);
        if (!now)
            return;
        if (world.played.size() != seen)
        {
            seen = world.played.size();
            started = stage.now;
        }
        if (now->clip != "pt_wounded_drag_zinger_A")
            return;
        Vec3 way;
        world.carries(kPatient, now->clip, now->begin + stage.now - started, way);
        world.men[kPatient].look.place = now->at + turned(way, now->yaw);
        world.men[kPatient].look.yaw = now->yaw;
        farthest = std::max(farthest, static_cast<double>(distance_2d(world.men[kPatient].look.place, world.spot.position)));
    };
    {
        const Vec3 cover{-9999, -608, 0};
        const auto stage = scene(cover);
        FakeWorld& world = stage->world;
        double started = 0, begun = 0, farthest = 0, before = 1e9, worst = -1e9;
        std::size_t seen = 0;
        while (stage->now < 30 && !(world.last(kMedic) && world.last(kMedic)->clip == "pt_wounded_drag_zinger_B_idle"))
        {
            stage->run(0.04);
            carry(*stage, started, seen, farthest);
            if (begun <= 0 && seen)
                begun = stage->now;
            const double left = static_cast<double>(distance_2d(world.men[kPatient].look.place, cover));
            // The join lays him back by the few units his body lies nearer there.
            worst = std::max(worst, left - before);
            before = left;
        }
        int openings = 0, runs = 0;
        double first = 0;
        for (const Played& one : world.played)
            if (one.clip == "pt_wounded_drag_zinger_A")
            {
                openings += one.begin <= 0;
                first = runs++ ? first : one.yaw;
                check(std::fabs(std::remainder(one.yaw - first, 360.0)) < 5, "drag: no pull after the first turns him");
                check(one.placed && (one.begin <= 0) == (one.blend > 0.5), "drag: only the first takes its time into place");
            }
        check(openings == 1 && runs == 5, "drag: he takes hold once, then only pulls");
        check(stage->now - begun < 8.5, "drag: 195 units are 1 action of some seconds");
        check(before <= 48 && farthest < 196 && worst < 3, "drag: he gets to the cover and never away from it");
        const Played *const lies = world.last(kPatient), *const works = world.last(kMedic);
        check(lies->clip == "pt_wounded_drag_zinger_A_idle" && lies->placed && works->placed && lies->begin == works->begin &&
                  lies->begin > 0 && distance_2d(lies->at, works->at) < 0.01f,
              "drag: both go over into the treatment at the same moment of it, around the same place");
    }
    {
        // Behind something after the first pull: he is treated there.
        const auto stage = scene({-9999, -608, 0});
        FakeWorld& world = stage->world;
        double started = 0, farthest = 0;
        std::size_t seen = 0;
        for (int i = 0; i < 100 && world.stops == 0; ++i)
        {
            stage->run(0.04);
            carry(*stage, started, seen, farthest);
            world.way_clear = world.played.empty();
        }
        const auto pulls = std::count_if(world.played.begin(), world.played.end(),
                                         [](const Played& one) { return one.clip == "pt_wounded_drag_zinger_A"; });
        check(pulls == 1 && world.last(kMedic) && world.last(kMedic)->clip == "pt_wounded_drag_zinger_B_idle",
              "drag: where it does not go on he is treated where he lies");
    }
}

void long_way_tests()
{
    Stage stage(kTend);
    stage.world.add_clip("lie", 2, true);
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2, true);
    stage.world.add(kMedic, 400, 2);
    stage.world.men[kMedic].abilities.insert("treat");
    stage.world.travel_s = 30;
    stage.run(2);
    check(stage.world.walks.count(kMedic) && stage.world.walk_s > 30, "a long way gets the time it takes");
}

void body_tests()
{
    Stage stage(R"("acts": [
     {"id": "search", "of": "body", "when": {"mark.searched": [0, 0]}, "rank": 5, "again_s": 1,
      "parts": [{"id": "searcher", "from": "foe", "within": 100, "when": {"alert": [0, 0]}}],
      "stages": [
       {"id": "search", "seconds": [3, 3], "clips": [{"part": "searcher", "clips": ["kneel"]}],
        "effects": [{"do": "found"}, {"do": "mark", "what": "searched"}, {"do": "remove_body"}], "last": true},
       {"id": "startled", "clips": [{"part": "searcher", "clips": ["jump"]}], "last": true}],
      "stop_when": {"alert": [1]}, "on_stop": "startled"}])");
    stage.world.add_clip("kneel", 1);
    stage.world.add_clip("jump", 1);
    BodyLook body;
    body.id = 7;
    body.actor = kBody;
    body.team = 2;
    stage.world.dead.push_back(body);
    stage.world.add(kMate, 20, 2);
    stage.world.men[kMate].facts["alert"] = 0;
    stage.run(0.5);
    check(!stage.core.busy(kMate), "his own side does not search him");
    stage.world.add(kFoe, 30, 3);
    stage.world.men[kFoe].facts["alert"] = 0;
    stage.run(1.5);
    check(stage.core.busy(kFoe), "the other side does");
    stage.world.men[kFoe].facts["alert"] = 1;
    stage.run(0.2);
    check(stage.world.last(kFoe)->clip == "jump", "a noise startles him");
    stage.run(1.2);
    check(!stage.core.busy(kFoe) && stage.world.found_bodies.empty(), "what he did not finish has no effect");
    stage.world.men[kFoe].facts["alert"] = 0;
    stage.run(5);
    check(stage.world.found_bodies.size() == 1 && stage.world.removed_bodies.size() == 1,
          "undisturbed he does his work");
}

void downable_tests()
{
    Stage stage(R"("downable": [{"id": "all", "when": {"mates": [1]}, "chance": 1, "lasts_s": [2, 2]}],)" + kTend);
    stage.world.add_clip("lie", 2, true);
    stage.world.add_clip("kneel", 1);
    stage.world.add(kPatient, 0, 2);
    stage.world.men[kPatient].facts["mates"] = 1;
    stage.run(0.3);
    check(stage.world.downable[kPatient], "who has a mate can go down");
    stage.world.men[kPatient].facts["mates"] = 0;
    stage.run(0.3);
    check(!stage.world.downable[kPatient], "who has none any more cannot");
    stage.world.men[kPatient].facts["mates"] = 1;
    stage.run(0.3);
    stage.world.men[kPatient].look.downed = true;
    stage.run(1.5);
    check(stage.world.downable[kPatient], "he lies there for his time");
    stage.run(1);
    check(!stage.world.downable[kPatient], "then nothing keeps him alive");
}

void script_tests()
{
    Stage stage(kTend);
    Registry registry;
    Problems problems;
    register_medic(registry, stage.core, &problems);
    check(problems.empty(), "every entry is taken");
    Value out;
    std::string error;
    check(registry.call("medic.coverage", Value::object(), out, error) && out.list.size() == 4,
          "script gets a line for every clip of every row");
    check(registry.markdown().find("medic.act") != std::string::npos, "the event is described");
}

const npci_tests::Suite suite("medic", [] {
    shipped_tests();
    tend_tests();
    fall_tests();
    begin_tests();
    join_tests();
    kept_tests();
    given_up_tests();
    broken_tests();
    waits_tests();
    stands_tests();
    deadly_tests();
    drag_tests();
    drag_corner_tests();
    drag_whole_tests();
    long_way_tests();
    body_tests();
    downable_tests();
    script_tests();
});
} // namespace
