// Radio reports, the alarm and who stops it, and the rows for the scripts.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/security/repair_core.hpp"
#include "../plugins/npc_intellect/security/security_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kCaller = 1, kOther = 2, kFar = 3, kGuard = 4, kEnemy = 9;

struct Told
{
    Handle who;
    std::string stimulus;
    Vec3 where;
};

struct Stage final : SecurityWorld
{
    std::vector<Told> told;
    Vec3 settle(const Vec3& place) override
    {
        return place;
    }
    void tell(Handle who, const SecurityNews& news, const Vec3& where) override
    {
        told.push_back({who, news.stimulus, where});
    }
    std::size_t count(Handle who, std::string_view stimulus) const
    {
        return static_cast<std::size_t>(std::count_if(told.begin(), told.end(), [&](const Told& one) {
            return one.who == who && one.stimulus == stimulus;
        }));
    }
};

SecuritySettings shipped()
{
    std::string text;
    SecuritySettings out;
    Problems problems;
    const bool good = read_file(npci_tests::profile_folder() / "security.json", text) &&
                      read_security_settings(text, out, problems) && problems.empty();
    check(good, "security: the shipped file is read without a problem");
    return out;
}

SecuritySquad squad(SquadId id, Handle who, const Vec3& at, AlertLevel level)
{
    SecuritySquad out;
    out.id = id;
    out.team = 3;
    out.level = level;
    out.radio = true;
    SecurityMan man;
    man.who = who;
    man.at = at;
    man.fit = true;
    out.men.push_back(man);
    return out;
}

struct Scene
{
    Kernel kernel;
    SecurityCore core{kernel};
    Stage stage;
    std::vector<std::string> events;
    std::vector<SecuritySquad> squads;
    double now = 10;

    explicit Scene(const SecuritySettings& settings)
    {
        core.configure(settings);
        kernel.listen([this](const Event& event) { events.push_back(event.kind); });
        SecuritySquad fights = squad(1, kCaller, {0, 0, 0}, AlertLevel::combat);
        fights.enemy = kEnemy;
        fights.enemy_at = {1000, 0, 0};
        SecurityMan second = fights.men.front();
        second.who = kOther;
        second.prefers = true;
        fights.men.push_back(second);
        squads = {fights, squad(2, kGuard, {2000, 0, 0}, AlertLevel::relaxed),
                  squad(3, kFar, {90000, 0, 0}, AlertLevel::relaxed)};
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end;)
        {
            now += 0.25;
            kernel.begin_tick(now, -1, -1);
            core.tick(stage, squads, now);
            kernel.deliver(now);
        }
    }
    bool said(std::string_view kind) const
    {
        return std::find(events.begin(), events.end(), kind) != events.end();
    }
};

void report_tests(SecuritySettings settings)
{
    settings.alarm.enabled = false;
    Scene scene(settings);
    scene.run(settings.report.after.high + 1);
    check(scene.said("alarm.report") && scene.stage.count(kGuard, settings.report.news.stimulus) == 1,
          "security: a squad in a fight tells the next one where the enemy is");
    check(scene.stage.count(kFar, settings.report.news.stimulus) == 0, "security: nobody beyond the radio hears it");
    const double off = scene.stage.told.empty() ? 0 : static_cast<double>(distance(scene.stage.told.front().where, {1000, 0, 0}));
    check(off >= settings.report.error.low - 1 && off <= settings.report.error.high + 1,
          "security: the place is wrong by as much as the file says");

    Scene jammed(settings);
    jammed.squads[0].radio = false;
    jammed.run(settings.report.after.high + 5);
    check(jammed.stage.told.empty(), "security: a jammed radio reports nothing");
}

void alarm_tests(SecuritySettings settings)
{
    settings.report.enabled = false;
    settings.alarm.chance = 1;
    const double begins = settings.alarm.after.high + 0.5;
    {
        Scene scene(settings);
        while (scene.core.caller(1) == kNoHandle && scene.now < 10 + begins)
            scene.run(0.25);
        check(scene.core.caller(1) == kOther, "security: the comms specialist calls");
        scene.run(settings.alarm.call.high + 0.5);
        check(scene.said("alarm.raised") && scene.core.alarms().size() == 1 &&
                  scene.stage.count(kGuard, settings.alarm.news.stimulus) > 0 &&
                  scene.stage.count(kFar, settings.alarm.news.stimulus) == 0,
              "security: the alarm calls those within its radius");
        check(scene.core.hacked({500, 0, 0}, -1, -1, kEnemy, scene.now) == 1 && scene.core.alarms().empty(),
              "security: a hacked console ends it");
        AlarmCall call;
        call.team = 3;
        call.radius = settings.alarm.radius;
        check(scene.core.raise(call, scene.now) == 0, "security: and keeps the next one away");
        scene.run(settings.alarm.blocked + 1);
        scene.core.hacked({0, 0, 0}, -1, 0, kEnemy, scene.now);
        check(scene.core.raise(call, scene.now) != 0, "security: for as long as the file says");
    }
    {
        Scene scene(settings);
        while (scene.core.caller(1) == kNoHandle && scene.now < 10 + begins)
            scene.run(0.25);
        for (SecurityMan& man : scene.squads[0].men)
            man.fit = man.who != scene.core.caller(1);
        scene.run(0.5);
        check(scene.said("alarm.call_cut") && scene.core.alarms().empty(), "security: whoever stops him stops the alarm");
    }
    {
        Scene scene(settings);
        scene.squads.erase(scene.squads.begin());
        AlarmCall call;
        call.against = 2;
        call.radius = settings.alarm.radius;
        call.seconds = 5;
        scene.core.raise(call, scene.now);
        scene.run(6);
        check(scene.said("alarm.over") && scene.core.alarms().empty(), "security: an alarm runs out");
        const std::size_t before = scene.stage.told.size();
        call.silent = true;
        scene.core.raise(call, scene.now);
        scene.run(settings.alarm.every * 3);
        check(scene.stage.told.size() == before + 1, "security: a silent one tells them once");
    }
}

struct Workshop final : RepairWorld
{
    Vec3 walker{};
    bool seen = true;
    std::vector<std::string> clips;
    Handle sent = kNoHandle, mended_by = kNoHandle, held = kNoHandle;
    bool sees(Handle, const Vec3&) override
    {
        return seen;
    }
    void tell(Handle, const SecurityNews&, const Vec3&) override
    {
    }
    bool go(Handle who, const Vec3&, double) override
    {
        sent = who;
        return true;
    }
    void stop_going(Handle) override
    {
        sent = kNoHandle;
    }
    void own(Handle who, double until) override
    {
        held = until > 0 ? who : kNoHandle;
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
    void mended(Handle, Handle by) override
    {
        mended_by = by;
    }
};

void repair_tests(SecuritySettings settings)
{
    constexpr Handle kConsole = 50;
    settings.repair.chance = 1;
    const auto stage = [&](auto&& change) {
        Kernel kernel;
        RepairCore core(kernel);
        core.configure(settings.repair);
        Workshop shop;
        SecuritySquad calm = squad(1, kGuard, {100, 0, 0}, AlertLevel::relaxed);
        SecurityMan handy = calm.men.front();
        handy.who = kOther;
        handy.at = {300, 0, 0};
        handy.mends = true;
        calm.men.push_back(handy);
        std::vector<SecuritySquad> squads{calm};
        core.broken({kConsole, {0, 0, 40}, 2, 0});
        for (double now = 10; now < 40; now += 0.25)
        {
            change(core, shop, squads, now);
            for (SecurityMan& man : squads[0].men)
                if (man.who == shop.sent)
                    man.at = {20, 0, 0};
            core.tick(shop, squads, now);
        }
        return std::pair(shop, core.count());
    };
    const auto [done, left] = stage([](auto&, auto&, auto&, double) {});
    check(done.mended_by == kOther && left == 0 && done.held == kNoHandle,
          "repair: whoever is good at it mends the console and is free again");
    check(done.clips.size() > 3, "repair: with the clips of the file");
    const auto [fights, open] = stage([](auto&, auto&, auto& squads, double) { squads[0].level = AlertLevel::combat; });
    check(fights.sent == kNoHandle && open == 1, "repair: nobody does it in a fight");
    const auto [enemies, theirs] = stage([](auto&, auto&, auto& squads, double) { squads[0].team = 2; });
    check(enemies.mended_by == kNoHandle && theirs == 1, "repair: not those who broke it");
    const auto [blind, unseen] = stage([](auto&, auto& shop, auto&, double) { shop.seen = false; });
    check(blind.mended_by == kNoHandle && unseen == 1, "repair: nobody mends what he has not seen");
    const auto [cut, again] = stage([](auto& core, auto& shop, auto& squads, double now) {
        if (core.worker(kConsole) != kNoHandle && shop.held != kNoHandle && now < 39)
            squads[0].men[1].fit = squads[0].men[0].fit = false;
    });
    check(cut.mended_by == kNoHandle && again == 1 && cut.held == kNoHandle, "repair: whoever stops him stops it");
    const auto [healed, none] = stage([](auto& core, auto& shop, auto&, double) { core.forget(shop, kConsole); });
    check(healed.sent == kNoHandle && none == 0, "repair: what works again needs nobody");
}

void rule_tests(const SecuritySettings& settings)
{
    const auto has = [&](std::string_view part) {
        return std::any_of(settings.script_rules.begin(), settings.script_rules.end(),
                           [&](const std::string& rule) { return rule.find(part) != std::string::npos; });
    };
    for (const char* const table : {"table scripts", "table sensors", "table devices", "table speakers", "table intercom",
                                    "table noises", "table areas", "table throwables", "table gas_barrel"})
        check(has(table), "security: every table reaches the scripts");
    check(has("follows 1"), "security: true arrives as 1");
    SecuritySettings out;
    Problems problems;
    read_security_settings(R"({"sensors": [{"id": "x", "colour": 1}]})", out, problems);
    check(!problems.empty(), "security: an unknown key is reported");
}

void run()
{
    const SecuritySettings settings = shipped();
    report_tests(settings);
    alarm_tests(settings);
    repair_tests(settings);
    rule_tests(settings);
}

const npci_tests::Suite suite("security", run);
} // namespace
