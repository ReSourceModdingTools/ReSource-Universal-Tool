// Ropes down from edges and ziplines to far places: free of the engine, with the shipped ropes.json.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/ropes/ropes_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr double kStep = 0.25;
constexpr float kRoof = 600;

RopeSettings shipped()
{
    std::string text;
    check(read_file(npci_tests::profile_folder() / "ropes.json", text), "ropes: the shipped file is there");
    RopeSettings settings;
    Problems problems;
    check(read_rope_settings(text, settings, problems) && problems.empty(), "ropes: the shipped file is good");
    return settings;
}

// A roof for x below 0, the street beyond it. There is a stair or there is none.
struct Town final : RopeWorld
{
    double stairs = -1; // seconds between roof and street
    bool walled = false, scripted = true, line_there = true;
    int busy_searches = 0; // so many searches for a way have no time to end
    bool open = false;
    std::map<Handle, std::string> clips; // a clip takes his whole body until it is cleared, as in the game
    double ride_seconds = 1;
    RopeKind ridden = RopeKind::zipline;
    double now = 0;
    std::map<Handle, Vec3>* bodies = nullptr;
    std::map<Handle, Vec3> goals;
    std::map<Handle, double> owned;
    std::map<Handle, std::pair<double, Vec3>> rides;
    std::vector<RopeOrder> made;
    int gone = 0;

    float high = kRoof;
    float floor_at(float x) const
    {
        return x < 0 ? high : 0;
    }
    bool ground(const Vec3& at, Vec3& out) override
    {
        out = {at.x, at.y, floor_at(at.x)};
        return true;
    }
    bool free(const Vec3& from, const Vec3& to, Vec3* stop) override
    {
        constexpr int kParts = 2000;
        Vec3 last = from;
        for (int i = 0; i <= kParts; ++i)
        {
            const Vec3 at = from + (to - from) * (static_cast<float>(i) / kParts);
            if (at.z < floor_at(at.x) || (walled && std::abs(at.x) < 8 && at.z < high + 400))
            {
                if (stop)
                    *stop = {last.x, last.y, at.z < floor_at(last.x) ? floor_at(last.x) : last.z};
                return false;
            }
            last = at;
        }
        return true;
    }
    double walk(Handle, const Vec3& from, const Vec3& to) override
    {
        open = busy_searches > 0;
        if (open)
        {
            --busy_searches;
            return -1;
        }
        const bool same = floor_at(from.x) == floor_at(to.x);
        if (!same && stairs < 0)
            return -1;
        return static_cast<double>(distance(from, to)) / run_speed() + (same ? 0 : stairs);
    }
    bool walk_open() const override
    {
        return open;
    }
    double run_speed() const override
    {
        return 200;
    }
    bool go(Handle who, const Vec3& at, double) override
    {
        goals[who] = at;
        return true;
    }
    void stop_going(Handle who) override
    {
        goals.erase(who);
    }
    void own(Handle who, double until) override
    {
        owned[who] = until;
    }
    double clip_seconds(Handle, const std::string&) const override
    {
        return 1;
    }
    bool play(Handle who, const std::string& clip, const Vec3&) override
    {
        clips[who] = clip;
        return true;
    }
    void clear_clip(Handle who) override
    {
        clips.erase(who);
    }
    bool can_make() override
    {
        return scripted;
    }
    Handle make(const RopeOrder& rope, const RopeWay&) override
    {
        made.push_back(rope);
        return 500 + static_cast<Handle>(made.size());
    }
    void unmake(Handle) override
    {
        ++gone;
    }
    bool there(Handle) const override
    {
        return line_there;
    }
    bool ride(Handle who, Handle, RopeKind kind, const Vec3&, const Vec3& off) override
    {
        ridden = kind;
        rides[who] = {now + ride_seconds, off};
        return true;
    }
    bool riding(Handle who) const override
    {
        return rides.contains(who);
    }
};

struct Scene
{
    Kernel kernel;
    RopesCore core{kernel};
    Town town;
    RopeSquad squad;
    std::vector<std::string> events;
    double now = 10;

    Scene(const RopeSettings& settings, int men, const Vec3& at, const Vec3& goal)
    {
        core.configure(settings);
        kernel.listen([this](const Event& event) {
            const std::string_view why = event.text("why");
            events.push_back(event.kind + (why.empty() ? "" : "." + std::string(why)));
        });
        squad.id = 1;
        squad.level = AlertLevel::suspicious;
        for (int i = 0; i < men; ++i)
        {
            RopeMan man;
            man.who = 10 + static_cast<Handle>(i);
            man.at = at + Vec3{0, 40 * static_cast<float>(i), 0};
            man.fit = man.has_goal = true;
            man.goal = goal;
            squad.men.push_back(man);
        }
    }
    void pass(double seconds)
    {
        for (const double end = now + seconds; now < end; now += kStep)
        {
            town.now = now;
            for (RopeMan& man : squad.men)
            {
                if (const auto ride = town.rides.find(man.who); ride != town.rides.end())
                {
                    if (now >= ride->second.first)
                    {
                        man.at = ride->second.second;
                        town.rides.erase(ride);
                    }
                }
                else if (const auto goal = town.goals.find(man.who); goal != town.goals.end())
                {
                    const Vec3 way = goal->second - man.at;
                    const float far = length(way), step = static_cast<float>(200 * kStep);
                    man.at = far <= step ? goal->second : man.at + way * (step / far);
                }
                man.fit = man.unable.empty() && !town.rides.contains(man.who) && !town.clips.contains(man.who);
            }
            kernel.begin_tick(now, -1, -1);
            core.tick(town, {squad}, now);
            kernel.deliver(now);
        }
    }
    int count(const std::string& name) const
    {
        return static_cast<int>(std::count(events.begin(), events.end(), name));
    }
};

const Vec3 kOnRoof{-300, 0, kRoof};
const Vec3 kInStreet{800, 0, 0};

void rappel_tests()
{
    const RopeSettings plain = shipped();
    Scene nobody(plain, 2, kOnRoof, kInStreet);
    nobody.pass(60);
    check(nobody.events.empty(), "ropes: as shipped nobody uses them");

    RopeSettings settings = plain;
    settings.rappel.everyone = true;
    Scene one(settings, 1, kOnRoof, kInStreet);
    one.pass(20);
    check(one.count("ropes.rappel") == 1 && one.count("ropes.landed.arrived") == 1, "ropes: he comes down from a roof");
    check(!one.town.made.empty() && one.town.made[0].on.x < 0 && one.town.made[0].top.x > 0 &&
              one.town.made[0].off.z == 0,
          "ropes: he stands on the roof, the rope hangs beyond the edge and ends in the street");
    check(one.squad.men[0].at.z == 0, "ropes: he is down");
    check(one.town.owned[10] == 0 && one.town.clips.empty(), "ropes: his body is his own again");
    check(one.count("ropes.dropped.downed") == 0, "ropes: his own clip does not take him off the rope");
    one.pass(settings.lasts + 5);
    check(one.town.gone == 1 && one.count("ropes.gone.over") == 1 && one.core.count() == 0,
          "ropes: the rope is taken away later");

    Scene team(settings, 4, kOnRoof, kInStreet);
    team.pass(40);
    check(team.count("ropes.rappel") == 1 && team.count("ropes.landed.arrived") == 4, "ropes: his mates follow on it");

    Scene stairs(settings, 1, kOnRoof, kInStreet);
    stairs.town.stairs = 3;
    stairs.pass(40);
    check(stairs.town.made.empty(), "ropes: with stairs near by he walks");
    Scene far_stairs(settings, 1, kOnRoof, kInStreet);
    far_stairs.town.stairs = 60;
    far_stairs.pass(20);
    check(far_stairs.town.made.size() == 1, "ropes: a long way round is worth a rope");

    RopeSettings low = settings;
    low.rappel.size = {100, 400};
    Scene deep(low, 1, kOnRoof, kInStreet);
    deep.pass(40);
    check(deep.town.made.empty(), "ropes: not deeper than the settings say");
    low.rappel.size = {700, 3000};
    Scene shallow(low, 1, kOnRoof, kInStreet);
    shallow.pass(40);
    check(shallow.town.made.empty(), "ropes: nor for less than they say");

    Scene walled(settings, 1, kOnRoof, kInStreet);
    walled.town.walled = true;
    walled.pass(40);
    check(walled.town.made.empty(), "ropes: not through a wall");
    Scene no_script(settings, 1, kOnRoof, kInStreet);
    no_script.town.scripted = false;
    no_script.pass(40);
    check(no_script.events.empty(), "ropes: nothing without the scripts");

    Scene fight(settings, 1, kOnRoof, kInStreet);
    fight.squad.level = AlertLevel::combat;
    RopeSettings calm = settings;
    calm.in_combat = false;
    fight.core.configure(calm);
    fight.pass(40);
    check(fight.town.made.empty(), "ropes: not in a fight when the settings say so");

    Scene cut(settings, 1, kOnRoof, kInStreet);
    cut.town.ride_seconds = 5;
    while (cut.town.rides.empty() && cut.now < 60)
        cut.pass(kStep);
    check(cut.town.ridden == RopeKind::rappel, "ropes: a rope from an edge is not ridden as a zipline");
    cut.town.line_there = false;
    cut.pass(10);
    check(cut.count("ropes.gone.cut") == 1 && cut.core.count() == 0 && cut.town.owned[10] == 0,
          "ropes: a rope that was cut is over");
}

void zipline_tests()
{
    RopeSettings settings = shipped();
    settings.zipline.everyone = true;
    const Vec3 street{900, 0, 0}, roof{-500, 0, kRoof};
    Scene up(settings, 2, street, roof);
    up.pass(40);
    check(up.count("ropes.zipline") == 1 && up.count("ropes.landed.arrived") == 2 && up.squad.men[0].at.z == kRoof,
          "ropes: he shoots a line up to a roof, and they ride it");
    check(up.town.ridden == RopeKind::zipline, "ropes: a line that was shot is ridden as a zipline");
    const double length = up.town.made.empty() ? 0 : static_cast<double>(distance(up.town.made[0].top, up.town.made[0].foot));
    check(length >= settings.zipline.size.low && length <= settings.zipline.size.high,
          "ropes: the line is as long as the settings allow");
    const RopeOrder line = up.town.made.empty() ? RopeOrder{} : up.town.made[0];
    const double lift = static_cast<double>(line.top.z - line.on.z) - settings.zipline.height;
    const Vec3 higher{0, 0, static_cast<float>(lift) + 1};
    check(!up.town.made.empty() && lift >= 0 && lift <= settings.reach_up &&
              up.town.free(line.on + higher, line.off + higher, nullptr),
          "ropes: his legs clear the edge of the roof on the way up");

    settings.zipline.size = {100, 300};
    Scene far(settings, 1, street, roof);
    far.pass(40);
    check(far.town.made.empty(), "ropes: no line to what is too far");
}

void order_tests()
{
    const RopeSettings settings = shipped();
    Scene scene(settings, 2, kOnRoof, kInStreet);
    scene.core.allow(11, RopeKind::rappel, true);
    check(scene.core.allowed(scene.squad.men[1], RopeKind::rappel) &&
              !scene.core.allowed(scene.squad.men[0], RopeKind::rappel) &&
              !scene.core.allowed(scene.squad.men[1], RopeKind::zipline),
          "ropes: a script allows it for 1 soldier and 1 kind");
    scene.pass(20);
    check(!scene.town.made.empty() && scene.town.made[0].who == 11, "ropes: he then does it");

    Scene told(settings, 1, kOnRoof, kInStreet);
    told.squad.men[0].has_goal = false;
    told.town.stairs = 1;
    told.core.order(10, kInStreet);
    told.pass(20);
    check(told.town.made.size() == 1 && told.count("ropes.landed.arrived") == 1,
          "ropes: a script sends him down a rope, also with stairs");

    Scene none(settings, 1, kOnRoof, kInStreet);
    none.squad.men[0].has_goal = false;
    none.town.walled = true;
    none.core.order(10, kInStreet);
    none.pass(20);
    check(none.count("ropes.none.no_room") == 1 && none.town.made.empty(), "ropes: he tells when there is no way");

    Scene close(settings, 1, kOnRoof, kInStreet);
    close.core.order(10, kOnRoof + Vec3{50, 0, 0});
    close.pass(5);
    check(close.count("ropes.none.near_by") == 1, "ropes: and why: he is there already");

    Scene slow(settings, 1, kOnRoof, kInStreet);
    slow.squad.men[0].has_goal = false;
    slow.town.busy_searches = 5;
    slow.core.order(10, kInStreet);
    slow.pass(20);
    check(slow.count("ropes.landed.arrived") == 1, "ropes: a search without time to end is asked again");
    Scene never(settings, 1, kOnRoof, kInStreet);
    never.squad.men[0].has_goal = false;
    never.town.busy_searches = 1 << 30;
    never.core.order(10, kInStreet);
    never.pass(120);
    check(never.count("ropes.none.unfinished") == 1, "ropes: but not for ever");

    Scene hurt(settings, 1, kOnRoof, kInStreet);
    hurt.core.order(10, kInStreet);
    while (hurt.town.clips.empty() && hurt.now < 60)
        hurt.pass(kStep);
    hurt.squad.men[0].unable = "downed";
    hurt.pass(5);
    check(hurt.count("ropes.dropped.downed") == 1 && hurt.town.clips.empty() && hurt.town.owned[10] == 0 &&
              hurt.core.count() == 0,
          "ropes: who goes down while he fixes it lets go of it");

    Scene both(settings, 1, kOnRoof, kInStreet);
    both.core.allow(10, RopeKind::rappel, false);
    both.core.order(10, kInStreet);
    both.pass(20);
    check(both.town.ridden == RopeKind::zipline, "ropes: an order leaves alone what a script forbade him");
}

// Orders as they were given in the game, from a man at the foot of a building and from one on its roof.
void told_tests()
{
    const RopeSettings settings = shipped();
    constexpr float kFloor = 272;
    const Vec3 roof{-60, 0, kFloor}, below{141, 0, 0};
    const auto scene = [&](const Vec3& from, const Vec3& to, RopeKind forbidden) {
        auto out = std::make_unique<Scene>(settings, 1, from, to);
        out->town.high = kFloor;
        out->squad.men[0].has_goal = false;
        out->core.allow(10, forbidden, false);
        out->core.order(10, to);
        return out;
    };
    const auto down = scene(roof, below, RopeKind::zipline);
    down->pass(20);
    check(down->count("ropes.landed.arrived") == 1 && down->town.ridden == RopeKind::rappel &&
              down->squad.men[0].at.z == 0,
          "ropes: told to, he comes down 1 floor of a building");
    const auto up = scene({232, 0, 0}, {-40, 0, kFloor}, RopeKind::rappel);
    up->pass(20);
    check(up->count("ropes.landed.arrived") == 1 && up->squad.men[0].at.z == kFloor,
          "ropes: told to, he shoots a line up 1 floor and rides it");
    const auto near = scene({100, 0, 0}, {-52, 0, kFloor}, RopeKind::rappel);
    near->pass(20);
    check(near->count("ropes.landed.arrived") == 1 && !near->town.made.empty() &&
              distance(near->town.made[0].on, near->town.made[0].off) >= settings.zipline.size.low,
          "ropes: from right below he shoots it to a place on the roof that is far enough for a line");

    const auto flinches = scene(roof, below, RopeKind::zipline);
    flinches->pass(kStep);
    check(flinches->core.pressed(), "ropes: an order is searched at once");
    flinches->town.clips[10] = "flinch";
    flinches->pass(1);
    flinches->town.clips.clear();
    flinches->pass(20);
    check(flinches->count("ropes.landed.arrived") == 1 && !flinches->core.pressed(),
          "ropes: a flinch does not take the order away");
    const auto pushed = scene(roof, below, RopeKind::zipline);
    pushed->pass(kStep);
    pushed->squad.men[0].at = {-400, 0, kFloor};
    pushed->pass(20);
    check(pushed->count("ropes.landed.arrived") == 1, "ropes: nor does a way he was driven off");
    const auto shot = scene(roof, below, RopeKind::zipline);
    shot->pass(kStep);
    shot->squad.men[0].unable = "downed";
    shot->pass(1);
    check(shot->count("ropes.none.downed") == 1 && !shot->core.pressed(), "ropes: shot down he says so");
    const auto dead = scene(roof, below, RopeKind::zipline);
    dead->squad.men.clear();
    dead->pass(1);
    check(dead->count("ropes.none.dead") == 1, "ropes: the order of a dead man ends with a word");
}

void run()
{
    rappel_tests();
    zipline_tests();
    order_tests();
    told_tests();
}

const npci_tests::Suite suite("ropes", run);
} // namespace
