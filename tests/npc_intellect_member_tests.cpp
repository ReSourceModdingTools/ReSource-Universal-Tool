// Tests of the planner in plugins/npc_intellect/member: a soldier moves or is in cover, no order breaks a rule,
// a leg that fails is repaired, small gains do not move him, nobody reacts in no time, and script reaches it all.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/member/planner_book.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kSoldier = 7;
constexpr Handle kMate = 8;
constexpr Handle kOpponent = 100;
constexpr double kStep = 0.1;
constexpr double kStart = 10; // the first step
constexpr float kSpeed = 200;

std::string shipped_text()
{
    std::string text_in;
    read_file(npci_tests::profile_folder() / "member.json", text_in);
    return text_in;
}

PlannerSettings shipped()
{
    PlannerSettings out;
    Problems problems;
    read_planner_settings(shipped_text(), out, problems);
    return out;
}

SpotChoice cover_at(std::uint64_t id, float x, double protection = 0.9)
{
    SpotChoice out;
    out.id = id;
    out.position = {x, 0, 0};
    out.protection = protection;
    return out;
}

// Spots with the way to them worked out from where the soldier stands.
struct FakeWorld final : PlannerWorld
{
    std::vector<SpotChoice> places;
    bool open_field = false; // nothing hides him, but he can run to both sides
    bool can_escape = false;
    int repairs = 0; // ways that can still be repaired
    int delay = 0;   // so many times the answer is that the ways are still searched
    Vec3 at;

    bool look(Handle, const Vec3&) override
    {
        return delay <= 0 || --delay < 0;
    }
    bool look_way(Handle, const SpotChoice& spot) override
    {
        return look(kSoldier, spot.position);
    }

    void spots(Handle, const Vec3&, std::vector<SpotChoice>& out) override
    {
        out = places;
        if (open_field)
            for (const float side : {-240.0f, 240.0f})
            {
                SpotChoice dash = cover_at(1000 + static_cast<std::uint64_t>(std::lround(at.x + side + 100000)),
                                           at.x + side, 0);
                dash.open = true;
                out.push_back(dash);
            }
        for (SpotChoice& spot : out)
            if (spot.travel_s <= 0)
                spot.travel_s = distance(spot.position, at) / kSpeed;
    }
    bool escape(Handle, const DangerFact& danger, SpotChoice& out) override
    {
        if (!can_escape)
            return false;
        out = cover_at(500, danger.position.x - 600);
        out.travel_s = 3;
        out.open = true;
        return true;
    }
    bool check(Handle, SpotChoice& spot) override
    {
        for (const SpotChoice& place : places)
            if (place.id == spot.id)
            {
                spot = place;
                spot.travel_s = distance(place.position, at) / kSpeed;
                return true;
            }
        return false;
    }
    Mend repair(Handle, SpotChoice& spot) override
    {
        if (repairs <= 0)
            return Mend::none;
        if (!look(kSoldier, spot.position))
            return Mend::waiting;
        --repairs;
        spot.steps = {spot.position};
        spot.travel_s = distance(spot.position, at) / kSpeed;
        return Mend::done;
    }
};

// A soldier who does what the planner says and pulls the trigger whenever nothing holds his fire.
struct Scene
{
    PlannerSettings settings = shipped();
    FakeWorld world;
    MemberPlanner planner{kSoldier, 42};
    MemberFacts facts;
    MemberAction last;
    double now = kStart;
    bool walking = false;
    bool stuck = false; // the game does not move him
    Vec3 target;
    int legs = 0;
    std::vector<MemberNews> news;

    const MemberAction& step()
    {
        world.at = facts.position;
        facts.now = now;
        facts.moving = walking && !stuck;
        facts.in_cover = std::any_of(world.places.begin(), world.places.end(), [&](const SpotChoice& spot) {
            return !spot.open && spot.protection >= settings.least_protection &&
                   distance(spot.position, facts.position) <= settings.arrive_radius;
        });
        facts.shots = last.hold_fire ? 0 : 1;
        last = planner.step(facts, world, settings);
        for (std::size_t i = 0; last.prepare && !planner.prepare(i, facts, world, settings);)
        {
        }
        facts.bursts = 0;
        news.insert(news.end(), last.news.begin(), last.news.end());
        facts.hits = facts.near_misses = 0;
        facts.leg_arrived = facts.leg_failed = false;
        if (last.stop)
            walking = false;
        if (last.go)
        {
            walking = true;
            target = last.point;
            ++legs;
        }
        if (walking && !stuck)
        {
            const float reach = kSpeed * static_cast<float>(kStep);
            const float away = distance(target, facts.position);
            facts.position = away <= reach ? target : facts.position + normalized(target - facts.position) * reach;
            if (away <= reach)
            {
                walking = false;
                facts.leg_arrived = true;
            }
        }
        now += kStep;
        return last;
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end;)
            step();
    }
    // Seconds until he starts a leg, below 0 when he does not within `seconds`.
    double until_leg(double seconds)
    {
        const double from = now;
        const int before = legs;
        while (now - from < seconds)
        {
            const double at = now;
            step();
            if (legs != before)
                return at - from;
        }
        return -1;
    }
    // Seconds until the order ends, below 0 when it does not within `seconds`. `last` then tells how.
    double until_done(double seconds)
    {
        for (const double from = now; now - from < seconds;)
        {
            const double at = now;
            if (step().order_done)
                return at - from;
        }
        return -1;
    }
    bool clean() const
    {
        const MemberFaults& held = planner.faults();
        return held.open_dwell == 0 && held.open_fire == 0 && held.lane_fire == 0 && held.reserved_use == 0;
    }
    bool heard(std::string_view kind) const
    {
        return std::any_of(news.begin(), news.end(), [&](const MemberNews& at) { return at.kind == kind; });
    }
};

MemberOrder advance_to(float x, double now, int priority = 0)
{
    MemberOrder out;
    out.kind = "advance";
    out.goal = {x, 0, 0};
    out.has_goal = true;
    out.priority = priority;
    out.issued = now;
    return out;
}

void settings_tests()
{
    PlannerSettings settings;
    PlannerGame game;
    Problems problems;
    check(read_planner_settings(shipped_text(), settings, problems) && problems.empty(), "member.json loads");
    check(read_planner_game(shipped_text(), game, problems) && problems.empty(), "the game part of member.json loads");
    check(settings.reaction_min_s > 0 && settings.order_min_s > 0 && settings.ready_share > 0,
          "the shipped reaction times are above 0");

    std::string instant = shipped_text();
    const std::string key = "\"reaction_min_s\": 0.22";
    const std::size_t at = instant.find(key);
    if (at != std::string::npos)
        instant.replace(at, key.size(), "\"reaction_min_s\": 0");
    PlannerSettings refused;
    check(at != std::string::npos && !read_planner_settings(instant, refused, problems) && !problems.empty(),
          "a reaction time of 0 is refused");

    std::string unnamed = shipped_text();
    const std::string row = "{\"event\": \"mate down\", ";
    const std::size_t where = unnamed.find(row);
    if (where != std::string::npos)
        unnamed.replace(where, row.size(), "{");
    problems.clear();
    check(where != std::string::npos && !read_planner_settings(unnamed, refused, problems) && !problems.empty(),
          "a prepared answer without a name is refused");
}

const ReadyClass* answer_to(const PlannerSettings& settings, std::string_view event)
{
    for (const ReadyClass& of : settings.ready)
        if (std::find(of.on.begin(), of.on.end(), event) != of.on.end())
            return &of;
    return nullptr;
}

void fire_tests()
{
    FireFacts facts;
    facts.now = kStart;
    facts.in_squad = facts.target = facts.visible = true;
    facts.area = 96;
    check(plan_fire(facts).want_token, "at somebody he sees he shoots with leave of his squad");
    facts.has_token = facts.burst_over = true;
    check(plan_fire(facts).drop_token && !plan_fire(facts).want_token, "after a burst the next man may shoot");
    facts.has_token = facts.burst_over = false;
    facts.close = true;
    check(!plan_fire(facts).want_token, "in arm's reach he asks nobody");

    facts.close = facts.visible = false;
    facts.suppressing = facts.believed = true;
    facts.centre = {500, 40, 0};
    facts.suppress_until = kStart + 2;
    FirePlan plan = plan_fire(facts);
    check(plan.at_place && plan.place.x == 500 && plan.radius == 96 && plan.until == kStart + 2,
          "suppressive fire goes over the region the squad believes in");
    facts.has_aim = true;
    facts.aim = {700, 0, 0};
    check(plan_fire(facts).place.x == 700, "the place his squad names goes before it");
    facts.visible = true;
    check(!plan_fire(facts).at_place, "somebody he sees he shoots at");
}

void ready_tests()
{
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600), cover_at(3, -300)};
        scene.facts.has_threat = true;
        scene.facts.threat_at = {1200, 0, 0};
        scene.run(scene.settings.ready_every_s * 3);
        const ReadyClass* const retreats = answer_to(scene.settings, "contact.lost");
        check(retreats && scene.planner.has_ready_plan(scene.now, scene.settings, retreats->event) &&
                  scene.planner.has_ready_plan(scene.now, scene.settings),
              "in quiet time he works out an answer for more than 1 event");
        if (!retreats)
            return;
        ReadyClass always = *retreats;
        always.chance = 1;
        const int before = scene.legs;
        check(scene.planner.call_ready(always, scene.now, scene.settings) && !scene.step().go,
              "the event calls the answer up, but nobody acts in no time");
        check(scene.until_leg(3) >= 0 && scene.legs == before + 1 && scene.clean(), "then he does what he had ready");
        ReadyClass never = *retreats;
        never.chance = 0;
        check(!scene.planner.call_ready(never, scene.now, scene.settings), "not everybody answers");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 300)};
        scene.run(1);
        scene.facts.relocate_after = 2;
        for (int i = 0; i < 4 && scene.legs == 0; ++i)
        {
            scene.facts.bursts = 1;
            scene.run(1);
        }
        check(scene.until_leg(3) >= 0 || scene.legs > 0, "after enough bursts from 1 spot he moves to the next");
        Scene stays;
        stays.world.places = {cover_at(1, 0), cover_at(2, 300)};
        for (int i = 0; i < 6; ++i)
        {
            stays.facts.bursts = 1;
            stays.run(1);
        }
        check(stays.legs == 0, "a difficulty that sets no number leaves him where he is");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 300), cover_at(2, -500)};
        scene.until_leg(3);
        scene.world.repairs = 1;
        scene.facts.leg_failed = true;
        scene.step();
        check(scene.last.go && scene.planner.spot().id == 1 && scene.world.repairs == 0,
              "a way that broke is repaired before he gives his place up");
    }
    {
        PlannerSettings settings = shipped();
        check(!settings.danger_says["grenade"].empty() && settings.danger_says["grenade"] != settings.danger_says[""],
              "a grenade has its own warning");
        Scene scene;
        scene.world.places = {cover_at(1, 0)};
        scene.world.can_escape = true;
        scene.run(1);
        DangerFact fire;
        fire.id = 78;
        fire.kind = "fire";
        fire.position = scene.facts.position;
        fire.radius = 300;
        fire.seconds_left = 3;
        scene.facts.dangers = {fire};
        scene.until_leg(2);
        check(scene.heard(settings.danger_says[""]) && !scene.heard("warning.grenade"),
              "for any other danger he does not call grenade");
    }
}

void rule_tests()
{
    {
        Scene scene;
        scene.world.places = {cover_at(1, 300)};
        const double wait = scene.until_leg(3);
        check(wait > 0 && wait <= scene.settings.open_dwell_s, "in the open he runs for cover, but not in no time");
        check(scene.planner.intention().by == Precedence::invariant, "the rule and nothing else sends him there");
        scene.run(5);
        check(scene.planner.state() == MemberState::in_cover && scene.legs == 1, "he gets there and stays");
        check(scene.clean(), "no rule was broken on the way to cover");
    }
    {
        Scene scene;
        scene.world.open_field = true;
        scene.run(12);
        check(scene.legs >= 3 && scene.clean(), "where nothing hides him he keeps moving and holds fire when he stops");
    }
    {
        Scene scene;
        scene.world.open_field = true;
        scene.world.places = {cover_at(1, 700)};
        scene.until_leg(3);
        check(scene.planner.spot().id == 1, "real cover goes before an open dash, however near that is");
    }
    {
        Scene scene; // no place at all
        scene.run(scene.settings.open_dwell_s * 3);
        check(scene.planner.faults().open_dwell > 0, "standing in the open is counted");
        check(scene.last.hold_fire && scene.planner.faults().open_fire == 0, "he does not fire from there");
        scene.facts.shots = 1;
        scene.facts.now = scene.now;
        scene.planner.step(scene.facts, scene.world, scene.settings);
        check(scene.planner.faults().open_fire == 1, "a shot from the open is counted");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0)};
        scene.run(1);
        scene.facts.lane_blocked = true;
        scene.last.hold_fire = true; // the shot of this step was stopped by the lane test
        check(scene.step().hold_fire && scene.clean(), "with a friend in the lane he holds fire");
        scene.last.hold_fire = false;
        scene.step();
        check(scene.planner.faults().lane_fire == 1, "a shot through a friend is counted");
    }
}

void order_tests()
{
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
        scene.run(1);
        check(scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings), "an order is taken");
        const double wait = scene.until_leg(3);
        check(wait >= scene.settings.order_min_s - kStep && wait > 0, "he acts on it after a human delay");
        check(scene.planner.intention().by == Precedence::order && scene.planner.intention().goal_kind == "advance" &&
                  scene.planner.spot().id == 2,
              "he goes where the order wants him");

        // A grenade goes before any order.
        scene.world.can_escape = true;
        DangerFact grenade;
        grenade.id = 77;
        grenade.kind = "grenade";
        grenade.position = scene.facts.position;
        grenade.radius = 300;
        grenade.seconds_left = 3;
        scene.facts.dangers = {grenade};
        const double evades = scene.until_leg(2);
        check(evades > 0 && scene.planner.intention().by == Precedence::reflex &&
                  scene.planner.intention().status == "evading",
              "a danger goes before the order, after a reaction time");
        check(scene.planner.has_order() && scene.heard("warning.grenade"), "he warns the others and keeps the order");
    }
    {
        Scene scene;
        check(scene.planner.give(advance_to(600, scene.now, 5), scene.now, scene.settings) &&
                  !scene.planner.give(advance_to(900, scene.now, 1), scene.now, scene.settings) &&
                  scene.planner.order().goal.x == 600,
              "a less important order does not replace a more important one");
        check(scene.planner.give(advance_to(900, scene.now, 6), scene.now, scene.settings) &&
                  scene.planner.order().goal.x == 900,
              "a more important one does");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
        scene.facts.can_go = false;
        scene.run(1);
        scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings);
        bool asked = false;
        for (int i = 0; i < 20; ++i)
            asked = scene.step().want_token || asked;
        check(asked && scene.legs == 0 && scene.clean(), "without the token he asks for it and stays in cover");
        scene.facts.can_go = true;
        check(scene.until_leg(2) >= 0 && scene.clean(), "with it he goes");
    }
    {
        Scene scene;
        SpotChoice watched = cover_at(2, 600);
        watched.exposed_s = 1;
        scene.world.places = {cover_at(1, 0), watched};
        scene.run(1);
        scene.facts.threat_watching = true;
        MemberOrder order = advance_to(600, scene.now);
        scene.planner.give(order, scene.now, scene.settings);
        scene.run(2);
        check(scene.planner.spot().id != 2, "he does not cross open ground while somebody is watching it");
    }
    const auto limited = [](float limit) {
        SpotChoice out = cover_at(2, 900);
        out.exposed_s = 0.1;
        out.has_limit = true;
        out.limit = {limit, 0, 0};
        out.limit_distance = limit;
        return out;
    };
    const auto waits = [](const Scene& scene) {
        return std::abs(scene.facts.position.x - 300) <= scene.settings.arrive_radius &&
               scene.planner.intention().status == "waiting for cover fire" && !scene.walking;
    };
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), limited(300)};
        scene.run(1);
        scene.facts.cover_fire = false;
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.run(4);
        check(waits(scene) && scene.clean(), "he stops at the limit of advance until cover fire is up");
        scene.facts.cover_fire = true;
        scene.facts.can_go = false;
        check(scene.step().want_token && waits(scene), "there he asks for his turn when he has lost it");
        scene.facts.can_go = true;
        scene.run(5);
        check(scene.facts.in_cover && std::abs(scene.facts.position.x - 900) <= scene.settings.arrive_radius &&
                  scene.clean(),
              "then he goes the rest of the way");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), limited(300)};
        scene.run(1);
        scene.facts.cover_fire = false;
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.run(4);
        const bool waited = waits(scene);
        scene.run(8);
        check(waited && !scene.planner.has_order() && scene.facts.in_cover &&
                  std::abs(scene.facts.position.x) <= scene.settings.arrive_radius && scene.clean(),
              "without cover fire he gives the order back and returns to cover");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), limited(300)};
        scene.run(1);
        scene.facts.cover_fire = false;
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.run(4);
        const bool waited = waits(scene);
        scene.facts.threat_watching = true;
        scene.run(3);
        check(waited && std::abs(scene.facts.position.x) <= scene.settings.arrive_radius && scene.clean(),
              "seen at the limit he does not stay there");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), limited(0)};
        scene.run(1);
        scene.facts.cover_fire = false;
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.run(3);
        check(scene.legs == 0 && scene.facts.in_cover, "a way that is in view at once he does not start alone");
        check(scene.planner.has_order() && scene.planner.order_from(), "nor does he call the order done");
        const double ended = scene.until_done(scene.settings.no_route_wait_s);
        check(ended >= 0 && 3 + ended >= scene.settings.no_route_wait_s && !scene.last.order_success &&
                  scene.last.order_reason == "no_cover_fire" && scene.legs == 0 && scene.clean(),
              "without cover fire until the end of his wait it is not carried out");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), limited(0)};
        scene.run(1);
        scene.facts.cover_fire = false;
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.run(3);
        scene.facts.cover_fire = true;
        check(scene.until_leg(2) >= 0 && scene.planner.spot().id == 2 && scene.until_done(8) >= 0 &&
                  scene.last.order_success && scene.clean(),
              "with cover fire during the wait he goes and carries it out");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0)};
        scene.run(1);
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        check(scene.until_done(2) >= 0 && scene.last.order_success && scene.legs == 0,
              "where nothing better exists his own place is the best he can do");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 900)};
        scene.run(1);
        scene.planner.give(advance_to(900, scene.now), scene.now, scene.settings);
        scene.until_leg(3);
        scene.run(1);
        scene.facts.leg_failed = true;
        scene.step();
        check(scene.planner.spot().id == 1 && scene.planner.has_order(),
              "a failed way can end in the cover behind him");
        check(scene.until_done(scene.settings.no_route_wait_s + 4) >= 0 && !scene.last.order_success &&
                  scene.last.order_reason == "no_route",
              "which is no advance");
    }
    for (const bool fails : {false, true})
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 400)};
        scene.run(1);
        MemberOrder order;
        order.kind = "relocate";
        scene.planner.give(order, scene.now, scene.settings);
        const bool left = scene.until_leg(3) >= 0 && scene.planner.has_order();
        scene.run(1);
        if (fails)
        {
            scene.world.places.clear();
            scene.facts.leg_failed = true;
        }
        check(left && scene.until_done(4) >= 0 && scene.last.order_success != fails &&
                  scene.last.order_reason == (fails ? "no_route" : ""),
              "an order without a goal ends when he is there or the way fails, not when he leaves");
    }
    {
        Scene scene;
        SpotChoice lane = cover_at(2, 600);
        lane.crosses_lane = true;
        lane.lane_of = kMate;
        SpotChoice held = cover_at(3, 620);
        held.taken = true;
        scene.world.places = {cover_at(1, 0), lane, held};
        scene.run(1);
        scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings);
        scene.run(4);
        check(scene.planner.spot().id != 2 && scene.planner.spot().id != 3 && scene.clean(),
              "no order sends him through a friend's fire or to a spot of somebody else");
        check(scene.until_done(scene.settings.no_route_wait_s) >= 0 && !scene.last.order_success &&
                  scene.last.order_reason == "no_route",
              "and when that does not change it is not carried out");
    }
}

void repair_tests()
{
    Scene scene;
    scene.world.places = {cover_at(1, 300), cover_at(2, -500)};
    scene.until_leg(3);
    check(scene.planner.spot().id == 1, "he takes the nearest cover first");
    scene.facts.leg_failed = true;
    scene.step();
    check(scene.last.go && scene.last.urgent && scene.planner.spot().id == 2,
          "a leg that fails is replaced by another in the same step");
    check(scene.planner.failed().count(1) == 1, "the place he could not reach is left alone for a while");
    scene.run(6);
    check(scene.planner.state() == MemberState::in_cover && scene.clean(), "the repair brings him into cover");

    Scene still;
    still.world.places = {cover_at(1, 300), cover_at(2, -500)};
    still.until_leg(3);
    still.stuck = true;
    still.run(6);
    check(still.planner.failed().count(1) == 1 && still.legs >= 2, "a leg that takes far too long counts as failed");

    Scene lost;
    lost.world.places = {cover_at(1, 0), cover_at(2, 600)};
    lost.run(1);
    lost.planner.give(advance_to(600, lost.now), lost.now, lost.settings);
    lost.until_leg(3);
    lost.run(1);
    lost.world.places.clear();
    lost.facts.leg_failed = true;
    lost.step();
    check(lost.last.order_done && !lost.last.order_success && lost.last.order_reason == "no_route",
          "when no way is left the squad is told so");
}

void choice_tests()
{
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0, 0.8), cover_at(2, 200, 0.9)};
        scene.run(20);
        check(scene.legs == 0, "a slightly better spot does not move him");
        SpotChoice good = cover_at(3, 200, 1);
        good.range_fit = 1;
        scene.world.places.push_back(good);
        scene.run(6);
        check(scene.legs == 1 && scene.planner.spot().id == 3 &&
                  scene.planner.intention().by == Precedence::initiative,
              "a clearly better one does, once");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 200)};
        scene.run(3);
        check(scene.planner.has_ready_plan(scene.now, scene.settings) && scene.planner.ready().id == 2,
              "in cover he keeps a plan ready, and not for the spot he is at");
        scene.facts.hits = 3;
        const double wait = scene.until_leg(3);
        check(wait > 0 && scene.planner.spot().id == 2 && scene.planner.intention().goal_kind == "relocate",
              "cover that is shot to pieces is left, after a reaction time");
        check(scene.heard("taking_fire") && scene.clean(), "he says so and breaks no rule");
        check(scene.heard("status.taking_cover") && !scene.heard("status.moving"),
              "he calls out why he goes, not only that he does");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0)};
        scene.run(1);
        scene.facts.target = kOpponent;
        scene.facts.bursts = 1;
        scene.step();
        const bool one = scene.heard("status.engaging") || scene.heard("status.suppressing");
        const auto told = std::find_if(scene.news.begin(), scene.news.end(), [](const MemberNews& at) {
            return at.kind == "status.engaging" || at.kind == "status.suppressing";
        });
        check(one && told->subject == kOpponent, "he calls out whom he shoots at");
        scene.facts.began = {"status.reloading"};
        scene.step();
        scene.facts.began.clear();
        check(scene.heard("status.reloading"), "he calls out what the game's part of him begins");
        scene.facts.lane_blocked = true;
        scene.step();
        check(scene.heard("status.no_shot"), "he calls out that a friend is in his line of fire");
    }
    for (const char* const grenade : {"arc", "frag"})
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0)};
        scene.run(1);
        DangerFact danger;
        danger.id = 9;
        danger.kind = "grenade";
        danger.grenade = grenade;
        danger.position = scene.facts.position;
        danger.radius = 300;
        danger.seconds_left = kStep;
        scene.facts.dangers = {danger};
        scene.step();
        const auto told = std::find_if(scene.news.begin(), scene.news.end(),
                                       [&](const MemberNews& at) { return at.grenade == grenade; });
        check(told != scene.news.end() && told->kind.starts_with("warning."), "he warns of the grenade by its kind");
        scene.facts.dangers.clear();
        scene.step();
        check(scene.heard("status.blinded") == (std::string_view(grenade) == "arc"),
              "only the arc grenade that went off beside him blinds him");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 200)};
        scene.run(1);
        scene.planner.set_ready(cover_at(1, 0), scene.now);
        scene.facts.hits = 3;
        check(scene.until_leg(3) > 0 && scene.planner.spot().id == 2,
              "an answer that leads to where he stands is no answer");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 200)};
        scene.run(1);
        scene.facts.melee_threat = kOpponent;
        scene.facts.melee_distance = 50;
        const double wait = scene.until_leg(6);
        check(wait > 0 && scene.planner.intention().goal_kind == "break away" && scene.heard("warning.melee"),
              "from an opponent in arm's reach he breaks away, at once or after a short fight");
    }
    {
        Scene scene;
        scene.facts.relaxed = true;
        scene.run(5);
        check(scene.legs == 0 && scene.planner.state() == MemberState::at_post && !scene.last.hold_fire &&
                  scene.clean(),
              "a calm soldier in the open is left to his patrol");
        scene.facts.lane_blocked = true;
        scene.last.hold_fire = true;
        check(scene.step().hold_fire, "calm or not, he does not fire through a friend");
    }
    {
        // 200 soldiers, each with his own numbers: none reacts in the step in which it happens.
        bool never_instant = true;
        std::vector<double> waits;
        for (std::uint64_t seed = 1; seed <= 200; ++seed)
        {
            Scene scene;
            scene.planner = MemberPlanner(kSoldier, seed);
            scene.world.places = {cover_at(1, 300)};
            scene.step();
            never_instant = never_instant && scene.legs == 0 && scene.planner.timers().reaction > kStart;
            waits.push_back(scene.planner.timers().reaction);
        }
        const auto [least, most] = std::minmax_element(waits.begin(), waits.end());
        check(never_instant && *most > *least, "reaction times are never 0 and differ between soldiers");
    }
}

// The book with 2 soldiers and a registry on top.
struct Desk
{
    Kernel kernel;
    Registry registry;
    MemberBook book{kernel};
    FakeWorld world;
    Problems problems;
    std::vector<Event> events;
    double now = kStart;

    Desk()
    {
        kernel.configure(KernelSettings());
        kernel.listen([this](const Event& event) { events.push_back(event); });
        PlannerGame game;
        read_planner_game(shipped_text(), game, problems);
        book.set_settings(shipped(), game);
        register_member(registry, book, problems);
        world.places = {cover_at(1, 0), cover_at(2, 600)};
        step(kSoldier);
        step(kMate);
    }
    MemberAction step(Handle who, bool blocked = false)
    {
        MemberFacts facts;
        facts.now = now;
        facts.in_cover = true;
        facts.lane_blocked = blocked;
        facts.shots = blocked ? 1 : 0;
        kernel.begin_tick(now, -1, -1);
        kernel.deliver(now);
        MemberAction out = book.step(who, facts, world);
        kernel.deliver(now);
        now += kStep;
        return out;
    }
    Value get(const char* name, Handle who = kSoldier)
    {
        Value out;
        std::string error;
        return registry.get(name, who, out, error) ? out : Value();
    }
    bool set(const char* name, const Value& in)
    {
        std::string error;
        return registry.set(name, kSoldier, in, error);
    }
    // Refused, and with a reason.
    bool refuses(const char* name, const Value& in, Handle who = kSoldier)
    {
        std::string error;
        return !registry.set(name, who, in, error) && !error.empty();
    }
    bool call(const char* name, Value args, Value& out)
    {
        std::string error;
        return registry.call(name, args, out, error);
    }
    bool command(const char* name)
    {
        Value out;
        return call(name, Value::object().set("npc", Value::ent(kSoldier)), out) && out.boolean;
    }
    bool heard(std::string_view kind) const
    {
        return std::any_of(events.begin(), events.end(), [&](const Event& at) { return at.kind == kind; });
    }
};

Value order_table(const char* kind, float x)
{
    Value out = Value::object();
    out.set("kind", Value::str(kind)).set("goal", Value::vec({x, 0, 0})).set("priority", Value::num(2));
    return out;
}

void book_tests()
{
    Desk desk;
    check(desk.problems.empty(), "every entry of the planner is registered");
    check(desk.book.all().size() == 2 && desk.book.known(kSoldier) && !desk.book.known(kOpponent),
          "the book knows who has a planner");
    desk.step(kSoldier, true);
    check(desk.book.faults().lane_fire == 1 && desk.heard("member.fault"), "a broken rule is counted and told");
    desk.book.forget(kSoldier);
    check(desk.book.faults().lane_fire == 1 && !desk.book.known(kSoldier), "it stays counted when he is gone");

    Desk taken;
    MemberAction out;
    check(taken.book.ask(kSoldier, PlanAsk::change_position, taken.world, out) && out.go && !out.hold_fire,
          "the watchdog's request for another place is answered at once");
    check(taken.book.holder(2, kMate) == kSoldier && taken.book.holder(2, kSoldier) == kNoHandle,
          "the spot he goes to is his");
    check(!taken.book.ask(kOpponent, PlanAsk::replan, taken.world, out), "nobody asks for a stranger");

    Desk quiet;
    std::size_t index = 0;
    while (!quiet.book.prepare(kSoldier, index, quiet.world))
    {
    }
    check(index == quiet.book.settings().ready.size() &&
              quiet.get("member.ready_plans").kind == Value::Kind::table,
          "his answers are worked out 1 at a time and can be read");
    check(quiet.book.prepare(kOpponent, index, quiet.world), "for a stranger there is nothing to work out");
}

// The ways are searched beside the game. Until they are known he goes on with what he does.
void waiting_tests()
{
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
        scene.run(1);
        const int before = scene.legs;
        scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings);
        scene.world.delay = 30;
        while (scene.world.delay > 0 && scene.now < kStart + 60)
            scene.step();
        check(scene.legs == before && scene.planner.has_order() && scene.planner.spot().id != 2 &&
                  !scene.heard("cannot_comply.no safe route"),
              "while the way is searched he keeps his place and his order, and refuses nothing");
        check(scene.until_leg(3) >= 0 && scene.planner.spot().id == 2, "when it is known he goes");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
        scene.world.repairs = 1;
        scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings);
        check(scene.until_leg(8) >= 0, "he sets out");
        scene.step();
        scene.facts.leg_failed = true;
        scene.world.delay = 2;
        const int before = scene.legs;
        scene.step();
        check(scene.legs == before && scene.planner.has_order() && scene.planner.under_way(),
              "a lost way is no failure while another is searched");
        scene.run(0.5);
        check(scene.legs == before + 1 && scene.planner.spot().id == 2 && scene.planner.has_order(),
              "with the new way he goes on to the same spot");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
        scene.run(1);
        std::size_t index = 0;
        scene.world.delay = 1;
        check(!scene.planner.prepare(index, scene.facts, scene.world, scene.settings) && index == 0 &&
                  !scene.planner.prepare(index, scene.facts, scene.world, scene.settings) && index == 1,
              "a prepared answer waits for its way as well");
    }
}

// Counts what is asked of the world and answers when the test says so.
struct FakeSearch
{
    std::map<std::uint64_t, SearchPorts::Answer> asked;
    std::vector<std::uint64_t> dropped;
    std::uint64_t last = 0;
    SearchPorts ports;

    FakeSearch()
    {
        ports.find = [](SpotSearch& search, std::vector<std::uint64_t>& ways) {
            search.spots = {cover_at(1, 100), cover_at(2, 200)};
            ways = {1, 2};
        };
        ports.ask = [this](const Vec3&, double, SearchPorts::Answer answer) {
            asked[++last] = std::move(answer);
            return last;
        };
        ports.drop = [this](std::uint64_t ticket) { dropped.push_back(ticket); };
    }
    void answer(std::uint64_t ticket)
    {
        spatial::Route route;
        route.found = true;
        route.seconds = 1;
        asked.at(ticket)(ticket, route);
    }
};

void search_tests()
{
    const SearchLimits limits{1, 1, 48};
    const Vec3 around{500, 0, 0};
    const Vec3 from{0, 0, 0};
    {
        FakeSearch world;
        SpotSearches searches;
        check(!searches.look(around, 0, from, 10, limits, world.ports) && world.asked.size() == 2,
              "the first look begins 1 search for each spot");
        world.answer(1);
        check(!searches.look(around, 0, {30, 0, 0}, 10.1, limits, world.ports) && world.asked.size() == 2,
              "the next one waits for the same searches");
        world.answer(2);
        const SpotSearch* const done = searches.look(around, 0, {60, 0, 0}, 10.2, limits, world.ports);
        check(done && done->routes.size() == 2 && world.asked.size() == 2,
              "somebody on the move gets the answer he began to wait for");
        check(!searches.look(around, 0, {60, 0, 0}, 13, limits, world.ports) && world.asked.size() == 4,
              "a result gets old, then it is searched anew");
    }
    {
        FakeSearch world;
        SpotSearches searches;
        searches.look(around, 0, from, 10, limits, world.ports);
        world.answer(1);
        const SpotSearch* const done = searches.look(around, 0, from, 11, limits, world.ports);
        check(done && done->routes.size() == 1 && world.dropped == std::vector<std::uint64_t>{2},
              "he does not wait for ever: the way without an answer is not known");
        world.answer(2);
        check(done && done->routes.size() == 1, "an answer that comes too late changes nothing");
    }
    {
        FakeSearch world;
        SpotSearches searches;
        searches.look(around, 0, from, 10, limits, world.ports);
        searches.sweep(10, 10.1, limits, world.ports.drop);
        check(world.dropped.empty() && searches.all().size() == 1, "what he asked for in the last step goes on");
        searches.sweep(10.1, 10.2, limits, world.ports.drop);
        check(world.dropped.size() == 2 && searches.all().empty(), "what he does not ask for any more is dropped");
        world.answer(1);
        check(searches.all().empty(), "its answer finds nobody");
    }
}

// An opponent far down the x axis who aims at the place he shoots from.
PreAim aim_at(const Vec3& place)
{
    return PreAim{kOpponent, {0, 2000, 0}, place};
}

void aim_tests()
{
    const auto stand = [](Scene& scene) {
        scene.world.places = {cover_at(1, 0), cover_at(2, 100)};
        scene.world.places[0].has_fire_from = scene.world.places[1].has_fire_from = true;
        scene.world.places[0].fire_from = {-40, 0, 0};
        // The other edge: some steps to go, but seen from there at another angle.
        scene.world.places[1].fire_from = {400, 0, 0};
        scene.facts.has_threat = true;
        scene.facts.threat_at = {0, 2000, 0};
        scene.run(1);
    };
    {
        Scene calm;
        stand(calm);
        calm.run(10);
        check(calm.legs == 0 && !calm.last.hold_fire, "nobody aims at him, so he stays and shoots");
    }
    {
        Scene scene;
        stand(scene);
        scene.facts.pre_aims = {aim_at({-40, 0, 0})};
        check(scene.step().hold_fire && scene.planner.timers().quiet > scene.now,
              "aimed at before he shows himself he does not come out now");
        const double after = scene.until_leg(scene.settings.rescore_s * 2);
        check(after >= 0 && scene.planner.spot().id == 2, "and he goes to the side they do not aim at");
    }
    {
        Scene scene;
        stand(scene);
        scene.world.places.pop_back();
        scene.facts.pre_aims = {aim_at({-40, 0, 0})};
        scene.step();
        scene.run(scene.settings.pre_aim_wait_max_s + kStep);
        check(!scene.last.hold_fire, "without another side he comes out after a while");
        scene.facts.bursts = 1;
        check(scene.step().hold_fire, "after a burst he waits anew");
        scene.facts.pre_aims.clear();
        check(!scene.step().hold_fire, "when they look away it is the moment to come out");
    }
    {
        Scene scene;
        stand(scene);
        scene.facts.pre_aims = {aim_at({-40, 0, 0})};
        scene.facts.shows_himself = true;
        scene.run(10);
        check(scene.legs == 0 && !scene.last.hold_fire, "the 1 who draws their attention goes on showing himself");
    }
}

void push_tests()
{
    check(comes_at({1000, 0, 0}, {-200, 0, 0}, {0, 0, 0}, 120, 35) &&
              !comes_at({1000, 0, 0}, {-50, 0, 0}, {0, 0, 0}, 120, 35) &&
              !comes_at({1000, 0, 0}, {0, 200, 0}, {0, 0, 0}, 120, 35),
          "somebody pushes who comes at him, and fast");
    {
        Desk desk;
        const auto told = [&] {
            return std::count_if(desk.events.begin(), desk.events.end(),
                                 [](const Event& at) { return at.kind == "member.enemy_pushes"; });
        };
        desk.book.sees_push(kSoldier, 3, kOpponent, {900, 0, 0});
        desk.book.sees_push(kMate, 3, kOpponent, {880, 0, 0});
        desk.step(kSoldier);
        check(told() == 1, "a push is told to the squad once");
        desk.now += desk.book.game().push_again_s + 1;
        desk.step(kSoldier);
        desk.book.sees_push(kSoldier, 3, kOpponent, {900, 0, 0});
        desk.step(kSoldier);
        check(told() == 2, "the next one is news again");
    }
    for (const char* const event : {"member.enemy_pushes", "contact.new"})
    {
        const auto called = [&](Answerer by, double chance) {
            Scene scene;
            scene.world.places = {cover_at(1, 0), cover_at(2, 400)};
            scene.run(1);
            const ReadyClass* const row = answer_to(scene.settings, event);
            if (!row)
                return -1;
            check(row->face > 0 && row->chance > 0, "he turns to it, and some go to the spot they prepared");
            ReadyClass of = *row;
            of.chance = chance;
            scene.planner.set_ready(cover_at(2, 400), scene.now, of.event);
            // An older order that keeps him where he is.
            MemberOrder hold;
            hold.kind = "hold";
            if (by == Answerer::named)
                scene.planner.give(hold, scene.now, scene.settings);
            const int before = scene.legs;
            scene.planner.call_ready(of, scene.now, scene.settings, by);
            scene.run(1);
            return scene.legs - before;
        };
        check(called(Answerer::himself, 1) == 1, "he answers by himself when nobody decided");
        check(called(Answerer::himself, 0) == 0, "or lets others do it");
        check(called(Answerer::named, 0) == 1, "whom his squad chose goes, whatever he would have done");
        check(called(Answerer::others, 1) == 0, "when it chose somebody else he stays");
    }
}

void script_tests()
{
    Desk desk;
    check(desk.get("member.state").kind == Value::Kind::text && desk.refuses("member.state", Value::str("moving")),
          "the state is read, and setting it is refused with the reason");
    check(desk.get("member.facts").get("in_cover") && desk.refuses("member.facts", Value::object()),
          "so are the facts");

    check(desk.set("member.order", order_table("advance", 600)) &&
              desk.get("member.order").text_or("kind", "") == "advance" &&
              desk.get("member.order").number_or("priority", 0) == 2,
          "an order set by script is read back");
    check(desk.refuses("member.order", Value::object()), "an order without a kind is refused");
    Value low = order_table("hold", 0);
    low.set("priority", Value::num(1));
    check(desk.refuses("member.order", low), "script cannot overrule a more important order by accident");
    check(desk.set("member.order", Value()) && desk.get("member.order").kind == Value::Kind::none,
          "null takes the order back");

    check(desk.set("member.intention", order_table("flank", 600)) &&
              desk.get("member.order").text_or("kind", "") == "flank" && desk.set("member.intention", Value()) &&
              !desk.get("member.intention").flag_or("under_way", true),
          "an intention is given and dropped");
    check(desk.set("member.order", Value()), "the order behind it too");
    check(desk.refuses("member.leg", Value::num(9)), "a leg the plan does not have is refused");
    Value place = Value::object();
    place.set("position", Value::vec({600, 0, 0}));
    check(desk.set("member.spot", place) && desk.get("member.order").text_or("kind", "") == "relocate" &&
              desk.refuses("member.spot", Value()),
          "a spot is given as an order to go there");
    desk.set("member.order", Value());

    check(desk.set("member.reflex", Value::str("fire")) && desk.refuses("member.reflex", Value::str("danger")),
          "a reflex is started, but not one that needs a real danger");
    desk.step(kSoldier);
    check(desk.get("member.reflex").text == "fire", "it is in force in the next step");
    desk.set("member.reflex", Value::str("none"));
    check(desk.set("member.pressure", Value::num(0.25)) && std::abs(desk.get("member.pressure").number - 0.25) < 1e-9 &&
              desk.refuses("member.pressure", Value::num(-1)),
          "pressure is set, read back and refused below 0");
    Value timers = Value::object();
    timers.set("rescore", Value::num(99));
    Value wrong = Value::object();
    wrong.set("tea", Value::num(1));
    check(desk.set("member.timers", timers) && desk.get("member.timers").number_or("rescore", 0) == 99 &&
              desk.refuses("member.timers", wrong),
          "timers are set by name, an unknown one is refused");
    Value ready = Value::object();
    ready.set("id", Value::str("2")).set("position", Value::vec({600, 0, 0}));
    check(desk.set("member.ready", ready) && desk.get("member.ready").text_or("id", "") == "2" &&
              desk.refuses("member.ready", Value::object()) && desk.set("member.ready", Value()) &&
              !desk.get("member.ready").flag_or("counts", false),
          "the ready plan is set, read back and dropped");
    ready.set("event", Value::str("mate down"));
    check(desk.set("member.ready", ready) && desk.get("member.ready_plans").get("mate down") != nullptr &&
              desk.set("member.ready", Value()),
          "every prepared answer can be set by its event");
    check(desk.set("member.bursts", Value::num(3)) && desk.get("member.bursts").number == 3 &&
              desk.refuses("member.bursts", Value::num(-1)),
          "the bursts he fired from his spot can be set");
    Value failed = Value::array(), item = Value::object();
    item.set("id", Value::str("2")).set("until", Value::num(50));
    failed.add(item);
    Value broken = Value::array();
    broken.add(Value::flag(true));
    check(desk.set("member.failed", failed) && desk.get("member.failed").list.size() == 1 &&
              desk.refuses("member.failed", broken) && desk.set("member.failed", Value::array()) &&
              desk.get("member.failed").list.empty(),
          "the list of spots to leave alone is his to change");
    Value counts = Value::object();
    counts.set("open_fire", Value::num(3));
    Value below = Value::object();
    below.set("open_fire", Value::num(-3));
    check(desk.set("member.faults", counts) && desk.get("member.fault_total").number_or("open_fire", 0) == 3 &&
              desk.refuses("member.faults", below) && desk.set("member.fault_total", Value()) &&
              desk.get("member.faults").number_or("open_fire", 1) == 0,
          "the counters are read, set and set back");
    check(desk.refuses("member.pressure", Value::num(0), kOpponent) &&
              desk.get("member.pressure", kOpponent).kind == Value::Kind::none,
          "somebody without a planner is refused");

    Value out;
    check(desk.call("member.all", Value(), out) && out.list.size() == 2, "the query for all soldiers answers");
    Value args = order_table("advance", 600);
    args.set("npc", Value::ent(kSoldier));
    check(desk.call("member.give_order", args, out) && desk.get("member.order").kind == Value::Kind::table &&
              desk.command("member.cancel_order") && desk.get("member.order").kind == Value::Kind::none,
          "orders are given and taken back by command");
    check(desk.command("member.change_position"), "he is told to change his position");
    check(desk.step(kSoldier).go, "he does in his next step");
    Value spot = Value::object();
    spot.set("spot", Value::str("2"));
    check(desk.call("member.spot_holder", spot, out) && out.entity == kSoldier &&
              desk.call("member.spot_holder", Value::object().set("spot", Value::str("9")), out) &&
              out.kind == Value::Kind::none &&
              !desk.call("member.spot_holder", Value::object().set("spot", Value::str("x")), out),
          "who holds a spot can be asked");
    check(desk.set("member.leg", Value::num(0)) && desk.get("member.leg").number == 0, "a leg he has can be set");
    check(desk.command("member.drop_plan") && desk.get("member.spot").kind == Value::Kind::none &&
              desk.command("member.replan") && desk.command("member.safe_plan"),
          "the other commands work");
    desk.step(kSoldier);
    check(desk.heard("member.order") && desk.heard("member.intention") && desk.heard("member.reflex") &&
              desk.heard("member.state"),
          "decisions reach the event bus");
}

Event spoken(const char* kind, double time, Handle subject)
{
    Event out;
    out.kind = kind;
    out.time = time;
    out.source = kMate;
    out.subject = subject;
    out.squad = 5;
    return out;
}

Event carried(const char* kind, double time, const char* of, const char* role = "")
{
    Event out = spoken(kind, time, kSoldier);
    out.set("of", std::string_view(of)).set("plan", std::string_view("bound")).set("role", std::string_view(role));
    return out;
}

CalledOrder squad_order(std::uint64_t id, double issued)
{
    CalledOrder out;
    out.who = kSoldier;
    out.id = id;
    out.squad = 5;
    out.issuer = kMate;
    out.issued = issued;
    out.kind = "advance";
    out.plan = "bound";
    out.role = "point";
    return out;
}

Event active_order(std::uint64_t id, double time, const char* verb)
{
    Event out = spoken("squad.order_active", time, kNoHandle);
    out.source = kSoldier;
    out.set("id", static_cast<double>(id)).set("verb", std::string_view(verb));
    return out;
}

void hearing_tests()
{
    bool changed = false;
    const CalledOrder order = squad_order(3, 20);
    {
        OrderEars ears;
        check(ears.carrier(order).empty() && ears.judge(order, false, changed) == OrderVerdict::take &&
                  !ears.waiting(kSoldier),
              "without comms an order is taken up as it comes");
    }
    {
        OrderEars ears;
        ears.hear(spoken("order.flank", 20, kSoldier));
        ears.hear(active_order(3, 21, "flank"));
        check(ears.carrier(order) == "order.flank", "the message that carries an order is known by the squad's verb");
        check(ears.judge(order, true, changed) == OrderVerdict::waits && changed && ears.waiting(kSoldier),
              "an order that is still being said waits");
        check(ears.judge(order, true, changed) == OrderVerdict::waits && !changed, "which is told once");
        ears.hear(carried("comm.obey", 19, "order.flank"));
        ears.hear(carried("comm.obey", 22, "order.hold"));
        ears.hear(carried("comm.obey", 22, "order.flank", "support"));
        check(ears.judge(order, true, changed) == OrderVerdict::waits,
              "an older message, another order and another role do not count");
        ears.hear(carried("comm.lost", 22, "order.flank", "point"));
        check(ears.judge(order, true, changed) == OrderVerdict::lost && changed, "a lost order is not taken up");
        ears.hear(carried("comm.obey", 23, "order.flank", "point"));
        check(ears.judge(order, true, changed) == OrderVerdict::take && !ears.waiting(kSoldier),
              "said again and understood, it is");
        ears.forget(kSoldier);
        check(ears.judge(order, true, changed) == OrderVerdict::lost, "what he heard goes with him");
        ears.clear();
        check(ears.carrier(order).empty() && !ears.waiting(kSoldier), "a new level begins without a word");
    }
    {
        OrderEars ears;
        CalledOrder own = order;
        own.issuer = kSoldier;
        Event said = spoken("order.advance", 20, kMate);
        said.source = kSoldier;
        ears.hear(said);
        check(ears.carrier(own).empty() && ears.judge(own, true, changed) == OrderVerdict::take,
              "a leader does not wait for his own voice");
    }
    Desk desk;
    check(desk.refuses("member.waiting_order", Value::flag(true)) && !desk.command("member.hear_order"),
          "nobody hears an order that was not given");
    check(!desk.book.may_take(order, true) && desk.get("member.waiting_order").text_or("status", "") == "waits" &&
              desk.get("member.waiting_order").text_or("id", "") == "3" &&
              desk.refuses("member.waiting_order", Value::flag(false)),
          "script sees what he waits for");
    desk.step(kSoldier);
    check(desk.heard("member.order_waits"), "and is told");
    desk.book.ears().hear(carried("comm.lost", 21, "order.advance"));
    check(!desk.book.may_take(order, true) && desk.get("member.waiting_order").text_or("status", "") == "lost",
          "it sees that the order was lost");
    desk.step(kSoldier);
    check(desk.heard("member.order_lost"), "which is told too");
    check(desk.set("member.waiting_order", Value::flag(true)) && desk.book.may_take(order, true) &&
              desk.get("member.waiting_order").kind == Value::Kind::none,
          "script can let him take it up");
    check(!desk.book.may_take(squad_order(4, 30), true) && desk.command("member.hear_order") &&
              desk.book.may_take(squad_order(4, 30), true),
          "by command as well, for this order alone");
}

const npci_tests::Suite suite("member", [] {
    settings_tests();
    rule_tests();
    order_tests();
    repair_tests();
    choice_tests();
    fire_tests();
    ready_tests();
    book_tests();
    waiting_tests();
    search_tests();
    aim_tests();
    push_tests();
    script_tests();
    hearing_tests();
});
} // namespace
