// Breaching doors as a team, and corner checks in passages: free of the engine, with the shipped breach.json.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/security/breach_core.hpp"
#include "../plugins/npc_intellect/security/passage_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kDoor = 90;
constexpr Handle kEnemy = 80;
constexpr double kStep = 0.1;

std::string shipped()
{
    std::string text;
    check(read_file(npci_tests::profile_folder() / "breach.json", text), "breach: the shipped file is there");
    return text;
}

// A door at the origin, the room behind it towards +x.
struct Door final : BreachWorld
{
    bool is_shut = true, is_locked = true, jams = false, sees = true, walks = true;
    int grenades = 0;
    std::set<Handle> breachers;
    std::map<Handle, Vec3> goals;
    std::vector<std::string> said, opened, clips;
    std::vector<Vec3> thrown_at;
    std::set<Handle> staying;
    int tried = 0, prepared = 0;
    std::size_t corners = 1;

    bool shut(Handle, const Vec3&, const Vec3&) override
    {
        return is_shut;
    }
    bool locked(Handle) override
    {
        return is_locked;
    }
    spatial::ClearingPlan plan(const Vec3&, const Vec3&, std::size_t people) override
    {
        spatial::ClearingPlan out;
        out.found = true;
        out.threshold.id = 7;
        out.threshold.door = kDoor;
        out.threshold.width = 60;
        out.inward = {1, 0, 0};
        out.room.area = 100000;
        out.room.centre = {300, 0, 0};
        for (std::size_t i = 0; i < people; ++i)
        {
            spatial::StackPoint stack;
            stack.position = {-30, (i % 2 ? -1.0f : 1.0f) * (60 + 40 * static_cast<float>(i / 2)), 0};
            out.stack.push_back(stack);
            spatial::InteriorPoint point;
            point.position = {100, (i % 2 ? -1.0f : 1.0f) * (80 + 60 * static_cast<float>(i / 2)), 0};
            point.sector_from = -45;
            point.sector_to = 45;
            out.interior.push_back(point);
        }
        for (std::size_t i = 0; i < corners; ++i)
        {
            spatial::HiddenCorner corner;
            corner.position = {20, 300 + 50 * static_cast<float>(i), 0};
            corner.after_pie = true;
            out.corners.push_back(corner);
        }
        return out;
    }
    bool can(Handle who, const std::string& ability) const override
    {
        return ability == "breach" && breachers.contains(who);
    }
    bool in_view(Handle, const Vec3&, double) override
    {
        return sees;
    }
    bool send(Handle who, const std::string&, const Vec3& at, double, double) override
    {
        staying.erase(who);
        if (walks)
            goals[who] = at;
        return true;
    }
    bool stay(Handle who, const std::string&, double, double) override
    {
        staying.insert(who);
        goals.erase(who);
        return true;
    }
    void stop_going(Handle who) override
    {
        goals.erase(who);
    }
    void own(Handle, double) override
    {
    }
    void look(Handle, const Vec3&, double, bool) override
    {
    }
    double clip_seconds(Handle, const std::string& clip) const override
    {
        return clip.empty() ? 0 : 1;
    }
    bool play(Handle, const std::string& clip, const Vec3&) override
    {
        clips.push_back(clip);
        return true;
    }
    void clear_clip(Handle) override
    {
    }
    void try_door(Handle, Handle, const std::string&) override
    {
        ++tried;
    }
    void prepare(Handle, Handle, const std::string&, double, const Vec3&) override
    {
        ++prepared;
    }
    void open(Handle, Handle, const std::string& row, const Vec3&, const Vec3&) override
    {
        opened.push_back(row);
        if (!jams)
            is_shut = is_locked = false;
    }
    bool can_throw(Handle, const std::string&, const Vec3&) override
    {
        return grenades > 0;
    }
    bool may_throw(Handle, const std::string&) override
    {
        return grenades > 0;
    }
    bool throwing(Handle) override
    {
        return false;
    }
    bool throw_in(Handle, const std::string&, const Vec3& at) override
    {
        --grenades;
        thrown_at.push_back(at);
        return true;
    }
    void say(Handle, const std::string& occasion, const Vec3&) override
    {
        said.push_back(occasion);
    }
    bool heard(const std::string& occasion) const
    {
        return std::find(said.begin(), said.end(), occasion) != said.end();
    }
};

struct Scene
{
    Kernel kernel;
    BreachCore core{kernel};
    Door door;
    std::vector<SecuritySquad> squads;
    std::vector<std::string> events;
    double now = 10;

    Scene(const BreachSettings& settings, int men)
    {
        core.configure(settings);
        kernel.listen([this](const Event& event) {
            const std::string_view why = event.text("why");
            events.push_back(event.kind + (why.empty() ? "" : "." + std::string(why)));
        });
        SecuritySquad squad;
        squad.id = 1;
        squad.team = 3;
        squad.level = AlertLevel::suspicious;
        squad.radio = true;
        squad.cause = {300, 0, 0};
        squad.has_cause = true;
        for (int i = 0; i < men; ++i)
        {
            SecurityMan man;
            man.who = 10 + static_cast<Handle>(i);
            man.at = {-300, 40 * static_cast<float>(i), 0};
            man.fit = true;
            squad.men.push_back(man);
        }
        squads.push_back(squad);
    }
    void pass(double seconds)
    {
        for (double end = now + seconds; now < end; now += kStep)
        {
            for (SecurityMan& man : squads[0].men)
                if (const auto goal = door.goals.find(man.who); goal != door.goals.end())
                {
                    const Vec3 way = goal->second - man.at;
                    const float left = length(way), step = 20;
                    man.at = left <= step ? goal->second : man.at + normalized(way) * step;
                }
            kernel.begin_tick(now, -1, -1);
            core.tick(door, squads, now);
            kernel.deliver(now);
        }
    }
    bool until(const std::string& event, double seconds)
    {
        for (double spent = 0; spent < seconds && !had(event); spent += kStep)
            pass(kStep);
        return had(event);
    }
    long long times(const std::string& event) const
    {
        return std::count(events.begin(), events.end(), event);
    }
    bool had(const std::string& event) const
    {
        return times(event) > 0;
    }
};

BreachSettings only(BreachSettings settings, const char* method)
{
    std::erase_if(settings.methods, [&](const BreachMethod& one) { return one.id != method; });
    return settings;
}

void breach_tests()
{
    BreachSettings settings;
    Problems problems;
    check(read_breach_settings(shipped(), settings, problems) && problems.empty(),
          ("breach: the shipped file is read without a problem " + (problems.empty() ? "" : problems.front())).c_str());
    check(settings.methods.size() == 2 && settings.least == 1 && settings.most == 0, "breach: both ways and any squad");
    check(settings.grenades.most == 1, "breach: 1 grenade for a door");
    settings.locked = settings.closed = settings.open = 1;
    BreachSettings quiet = settings;
    quiet.grenades.enabled = false;

    {
        Scene scene(only(quiet, "kick"), 3);
        check(scene.until("breach.locked", 30), "breach: 1 of them finds the door locked");
        check(scene.door.tried == 1 && scene.door.heard("locked"), "breach: he rattled at it and says so");
        check(!scene.had("breach.started"), "breach: only then they plan");
        check(scene.until("breach.ready", 30), "breach: all line up");
        check(scene.until("breach.opened.kick", 30), "breach: they kick it in");
        check(scene.times("breach.count") == settings.count && scene.door.heard("count_1"),
              "breach: after the countdown");
        check(scene.until("breach.done.clear", 60), "breach: and clear the room");
        check(scene.times("breach.entered") == 3 && scene.door.heard("clear"), "breach: all went in");
        check(scene.core.count() == 0, "breach: then it is over");
        const auto opened = scene.door.opened.size();
        scene.door.is_shut = scene.door.is_locked = true;
        scene.pass(settings.again / 2);
        check(scene.door.opened.size() == opened, "breach: the same door is left alone for a while");
    }
    {
        Scene scene(only(quiet, "charge"), 3);
        check(scene.until("breach.stopped.method", 60), "breach: nobody can put a charge on it");
        Scene able(only(quiet, "charge"), 3);
        able.door.breachers.insert(12);
        check(able.until("breach.opened.charge", 60), "breach: a demolitionist can");
        check(able.door.prepared == 1, "breach: he put it on the door first");
        check(std::find(able.door.clips.begin(), able.door.clips.end(), "pt_satchel_charge_start") !=
                  able.door.clips.end(),
              "breach: with the clips of a satchel");
    }
    {
        Scene scene(only(quiet, "kick"), 2);
        scene.door.jams = true;
        check(scene.until("breach.stopped.jammed", 60), "breach: a door that stays shut ends it");
        check(scene.door.heard("jammed"), "breach: and they say so");
    }
    {
        Scene scene(only(quiet, "kick"), 1);
        check(scene.until("breach.role.point", 60) && !scene.had("breach.role.rear"), "breach: 1 man does it all");
        Scene six(only(quiet, "kick"), 6);
        check(six.until("breach.done.clear", 90), "breach: 6 men do it too");
        check(six.times("breach.role.rear") == 1 && six.times("breach.role.clear") == 4 &&
                  six.times("breach.role.point") == 1,
              "breach: 1 of 6 watches the way they came");
    }
    {
        Scene scene(only(quiet, "kick"), 3);
        scene.door.sees = false;
        check(scene.until("breach.done.clear", 90), "breach: hidden corners are looked into 1 by 1");
        Scene fight(only(quiet, "kick"), 3);
        fight.until("breach.ready", 40);
        fight.squads[0].enemy = kEnemy;
        fight.squads[0].enemy_age = 0;
        fight.pass(kStep * 2);
        check(fight.had("breach.stopped.contact"), "breach: an enemy at the door ends it");
        Scene helped(only(quiet, "kick"), 3);
        helped.until("breach.ready", 40);
        helped.door.is_shut = false;
        check(helped.until("breach.done.clear", 60) && helped.door.opened.empty(),
              "breach: nobody kicks a door somebody opened");
    }
    {
        Scene scene(only(settings, "kick"), 3);
        scene.door.grenades = 3;
        check(scene.until("breach.grenade.thrown", 60), "breach: a grenade goes in first");
        check(!scene.had("breach.entered"), "breach: before anybody else");
        scene.pass(4);
        check(!scene.had("breach.entered"), "breach: they wait for it");
        scene.core.burst(10, 1, scene.now);
        scene.core.burst(11, 1, scene.now);
        scene.core.burst(12, 1, scene.now);
        scene.pass(0.8);
        check(!scene.had("breach.entered"), "breach: and until its effect is over");
        check(scene.until("breach.done.clear", 60), "breach: then they go in");
        check(scene.door.thrown_at.size() == 1, "breach: 1 is enough");
        Scene empty(only(settings, "kick"), 3);
        check(empty.until("breach.done.clear", 90) && empty.door.thrown_at.empty(),
              "breach: without grenades nobody waits for one");
    }
    {
        BreachSettings never = quiet;
        never.locked = never.open = never.closed = 0;
        Scene scene(only(never, "kick"), 3);
        scene.pass(20);
        check(scene.events.empty(), "breach: the chances decide");
        scene.core.order(10, kDoor, {40, 0, 0});
        check(scene.until("breach.done.clear", 90), "breach: an order does not ask them");
        Scene relaxed(only(quiet, "kick"), 3);
        relaxed.squads[0].level = AlertLevel::relaxed;
        relaxed.pass(20);
        check(relaxed.events.empty(), "breach: calm soldiers leave doors alone");
    }
}

struct Hall final : PassageWorld
{
    std::vector<std::pair<Handle, Vec3>> looks;
    std::vector<spatial::Threshold> passages(const Vec3&, double) override
    {
        spatial::Threshold one;
        one.id = 7;
        one.width = 60;
        one.a = {0, -30, 0};
        one.b = {0, 30, 0};
        one.through = {1, 0, 0};
        return {one};
    }
    spatial::ClearingPlan plan(const Vec3&, const Vec3&, std::size_t) override
    {
        spatial::ClearingPlan out;
        out.found = true;
        out.threshold = passages({}, 0).front();
        out.inward = {1, 0, 0};
        for (const float side : {-1.0f, 1.0f})
        {
            spatial::HiddenCorner corner;
            corner.position = {20, side * 200, 0};
            out.corners.push_back(corner);
        }
        return out;
    }
    void look(Handle who, const Vec3& at, double, bool) override
    {
        looks.emplace_back(who, at);
    }
};

void passage_tests()
{
    PassageSettings settings;
    Problems problems;
    check(read_passage_settings(shipped(), settings, problems) && problems.empty(),
          "passage: the shipped file is read without a problem");
    const auto walk = [&](int men, const std::vector<SquadId>& busy) {
        Kernel kernel;
        PassageCore core(kernel);
        core.configure(settings);
        Hall hall;
        SecuritySquad squad;
        squad.id = 1;
        squad.level = AlertLevel::suspicious;
        for (int i = 0; i < men; ++i)
        {
            SecurityMan man;
            man.who = 10 + static_cast<Handle>(i);
            man.at = {-240 - 60 * static_cast<float>(i), 0, 0};
            man.velocity = {150, 0, 0};
            man.fit = true;
            squad.men.push_back(man);
        }
        for (double now = 1; now < 6; now += kStep)
        {
            for (SecurityMan& man : squad.men)
                man.at = man.at + man.velocity * static_cast<float>(kStep);
            core.tick(hall, {squad}, busy, now);
        }
        return hall.looks;
    };
    const auto alone = walk(1, {});
    const auto to = [](const std::vector<std::pair<Handle, Vec3>>& looks, auto&& test) {
        return std::any_of(looks.begin(), looks.end(), test);
    };
    check(to(alone, [](const auto& one) { return one.second.y < -100; }) &&
              to(alone, [](const auto& one) { return one.second.y > 100; }),
          "passage: 1 man looks into both corners");
    const auto pair = walk(2, {});
    check(to(pair, [](const auto& one) { return one.first == 10; }) &&
              to(pair, [](const auto& one) { return one.first == 11; }),
          "passage: 2 share them");
    const auto three = walk(3, {});
    check(to(three, [](const auto& one) { return one.first == 12 && one.second.x < 0; }),
          "passage: the last of 3 looks behind them");
    check(walk(3, {1}).empty(), "passage: a squad at a door is left alone");
}

void run()
{
    breach_tests();
    passage_tests();
}

const npci_tests::Suite suite("breach", run);
} // namespace
