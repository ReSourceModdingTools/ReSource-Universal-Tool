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
#include <limits>
#include <map>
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
    std::map<std::string, double> has; // clips and activities of his model, and their seconds
    std::vector<std::string> played;
    int ended = 0;
    std::vector<std::string> held;
    double reacts = 0;
    std::vector<std::string> purposes; // what he carries serves these
    double ridden = std::numeric_limits<double>::infinity();
    bool reaches = true; // a way to any place
    double way_exposed = 0; // seconds of that way in view of somebody

    bool has_activity(Handle, std::string_view activity) const override
    {
        return has.count(std::string(activity)) != 0;
    }
    bool can_use(Handle, std::string_view purpose, const Vec3&, Handle) const override
    {
        return std::find(purposes.begin(), purposes.end(), purpose) != purposes.end();
    }
    double react(Handle, double seconds) override
    {
        reacts = seconds;
        return seconds;
    }
    double play(Handle, const MoveClip& clip, const double*, double) override
    {
        const auto known = has.find(clip.name);
        if (known == has.end())
            return 0;
        played.push_back(clip.name);
        if (clip.holds)
            held.push_back(clip.name);
        return clip.until_s > 0 ? std::min(clip.until_s, known->second) : known->second;
    }
    void end_clip(Handle) override
    {
        ++ended;
    }
    Mend way_to(Handle, const Vec3& place, SpotChoice& out) override
    {
        if (!reaches)
            return Mend::none;
        out = SpotChoice();
        out.id = 900;
        out.position = place;
        out.travel_s = distance(place, at) / kSpeed;
        out.exposed_s = way_exposed;
        return Mend::done;
    }
    double ridden_ago(Handle, Handle) const override
    {
        return ridden;
    }
    bool did(std::string_view clip) const
    {
        return std::find(played.begin(), played.end(), clip) != played.end();
    }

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
    float pace = kSpeed; // how fast it does
    std::uint64_t seen_through = 0; // this place was weighed as cover and is none
    bool all_seen_through = false;  // no place is
    Vec3 target;
    int legs = 0;
    std::vector<MemberNews> news;

    const MemberAction& step()
    {
        world.at = facts.position;
        facts.now = now;
        facts.moving = walking && !stuck;
        facts.in_cover = std::any_of(world.places.begin(), world.places.end(), [&](const SpotChoice& spot) {
            return !spot.open && !all_seen_through && spot.id != seen_through && spot.protection >= settings.least_protection &&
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
            const float reach = pace * static_cast<float>(kStep);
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
        return held.open_dwell == 0 && held.lane_fire == 0 && held.reserved_use == 0;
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
    for (const ActRow& act : settings.moves.acts)
        for (const MoveClip& clip : act.loop)
            check(clip.holds, "the loop of an act holds him");
    for (const FlinchRow& row : settings.moves.flinches)
        for (const MoveClip& clip : row.clips)
            check(!clip.holds, "no reaction to a hit holds him");
    for (const MoveClip& clip : settings.moves.surrender.pose)
        check(clip.holds, "the pose of a prisoner holds him");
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
    facts.close = false;
    facts.has_token = facts.lane_blocked = true;
    check(plan_fire(facts).drop_token && !plan_fire(facts).want_token,
          "with a friend in his line of fire he gives his turn to somebody who can shoot");
    facts.has_token = facts.lane_blocked = false;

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

    facts.has_trap = true;
    facts.trap = {300, 10, 0};
    facts.trap_until = kStart + 1;
    plan = plan_fire(facts);
    check(plan.at_place && plan.place.x == 300 && plan.radius == 0 && plan.until == kStart + 1,
          "a trap of his next to an enemy is shot first");
    facts.close = true;
    check(!plan_fire(facts).at_place, "up close he defends himself instead");
    facts.close = false;
    facts.now = facts.trap_until;
    check(!plan_fire(facts).at_place, "an old word about a trap counts no more");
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

// Where Spectre 297 stood in the recording of a fight, and the places he was sent to one after the other. None of
// them hid him: the player saw him at each.
void stands_ground_tests()
{
    const auto legs_of = [](bool can_flee, bool sees, bool broken = false) {
        Scene scene;
        const Vec3 places[] = {{-9885.7f, -313.9f, 0}, {-9717.7f, -384.9f, 0}, {-9717.7f, -444.5f, 0},
                               {-9717.7f, -414.7f, 0}, {-9717.7f, -474.3f, 0}};
        std::uint64_t id = 0;
        for (const Vec3& at : places)
        {
            SpotChoice spot = cover_at(++id, 0);
            spot.position = at;
            scene.world.places.push_back(spot);
        }
        scene.facts.position = {-9934.3f, -284.9f, 0};
        scene.facts.has_threat = true;
        scene.facts.target = kOpponent;
        scene.facts.threat_at = {-9000, -300, 0};
        scene.facts.can_flee = can_flee;
        scene.facts.sees_target = sees;
        scene.facts.flees = broken;
        scene.all_seen_through = true;
        int held = 0;
        for (const double end = scene.now + 20; scene.now < end;)
            held += scene.step().hold_fire ? 1 : 0;
        if (!can_flee && sees && !broken)
            check(held == 0 && scene.clean(), "he shoots all the while and breaks no rule");
        return scene.legs;
    };
    check(legs_of(true, true) >= 3, "before: from one nearest cover to the next, as in the recording");
    check(legs_of(false, true) == 0, "after: who never flees in the game's data attacks from where he stands");
    check(legs_of(false, false) >= 1, "without an enemy in view he still looks for cover");
    check(legs_of(false, true, true) >= 1, "and so he does when his morale is broken");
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
        check(!scene.last.hold_fire, "and he shoots back from there");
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
        scene.planner.cancel_order("medic");
        check(scene.planner.has_order(), "nobody takes back what somebody else ordered");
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
        scene.world.places = {cover_at(1, 0), cover_at(2, 200), cover_at(3, 300)};
        scene.world.places[0].friend_in_lane = scene.world.places[1].friend_in_lane = true;
        scene.run(1);
        scene.facts.target = kOpponent;
        scene.facts.sees_target = scene.facts.lane_blocked = true;
        check(scene.step().finds_lane && scene.legs == 0, "for a friend who runs past he does not leave his cover");
        scene.facts.lane_stays = true;
        scene.step();
        check(scene.legs == 1 && scene.planner.spot().id == 3 &&
                  scene.planner.intention().goal_kind == "free line of fire",
              "a friend who stays there sends him to cover he can shoot from");
        Scene stuck;
        stuck.world.places = {cover_at(1, 0)};
        stuck.run(1);
        stuck.facts.target = kOpponent;
        stuck.facts.sees_target = stuck.facts.lane_blocked = stuck.facts.lane_stays = true;
        check(!stuck.step().finds_lane && stuck.legs == 0, "without such cover the game moves him");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 0), cover_at(2, 200)};
        scene.seen_through = 1;
        scene.run(10);
        check(scene.legs == 1 && scene.planner.spot().id == 2,
              "a place that does not hide him sends him to another one, and he does not come back to it");
        Scene alone;
        alone.world.places = {cover_at(1, 0)};
        alone.seen_through = 1;
        alone.run(10);
        check(alone.legs == 0, "without another place he is not sent to where he stands, again and again");
    }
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

// Whoever moved his body gives it back and sends him in the same tick, as an act of the medic does.
void given_back_tests()
{
    for (const bool down : {false, true})
    {
        Desk desk;
        MemberFacts facts;
        facts.now = desk.now;
        facts.held = true;
        facts.down = down;
        desk.book.take_body(kSoldier, desk.now + 100);
        desk.kernel.begin_tick(desk.now, -1, -1);
        desk.book.step(kSoldier, facts, desk.world);
        MemberOrder order;
        order.kind = "go_to";
        order.goal = {600, 0, 0};
        order.has_goal = true;
        order.priority = 70;
        order.expires = desk.now + 10;
        check(!desk.book.order(kSoldier, order), "whose body is taken gets no order");
        desk.book.take_body(kSoldier, 0);
        check(desk.book.order(kSoldier, order) == !down, "given back he takes one at once, unless he is down");
    }
}

void book_tests()
{
    given_back_tests();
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
        const SearchLimits answered{0, 1, 48};
        FakeSearch world;
        SpotSearches searches;
        searches.look(around, 0, from, 10, answered, world.ports);
        check(!searches.look(around, 0, from, 14, answered, world.ports) && world.dropped.empty() &&
                  world.asked.size() == 2,
              "for a way he needs he waits: not found yet is not the same as no way");
        world.answer(1);
        world.answer(2);
        const SpotSearch* const done = searches.look(around, 0, from, 15, answered, world.ports);
        check(done && done->routes.size() == 2, "an answer that took long counts");
        searches.sweep(15, 15.5, answered, world.ports.drop);
        check(searches.look(around, 0, from, 15.5, answered, world.ports) && world.asked.size() == 2,
              "and is good from when he saw it");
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
    counts.set("lane_fire", Value::num(3));
    Value below = Value::object();
    below.set("lane_fire", Value::num(-3));
    check(desk.set("member.faults", counts) && desk.get("member.fault_total").number_or("lane_fire", 0) == 3 &&
              desk.refuses("member.faults", below) && desk.set("member.fault_total", Value()) &&
              desk.get("member.faults").number_or("lane_fire", 1) == 0,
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

// Rows of the test's own, so the numbers of member.json can be tuned. Every chance is 1.
MoveClip clip_named(const char* name)
{
    MoveClip out;
    out.name = name;
    return out;
}

DodgeLimits dodges_allowed()
{
    DodgeLimits out;
    out.known = true;
    out.most = 2;
    out.period = 10;
    out.gap = 1;
    out.began = out.last = -100;
    return out;
}

DangerFact grenade_at(float x)
{
    DangerFact out;
    out.id = 5;
    out.kind = "grenade";
    out.grenade = "frag";
    out.position = {x, 0, 0};
    out.radius = 300;
    out.seconds_left = 0.9;
    return out;
}

void dodge_tests()
{
    DodgeRow row;
    row.schedule = "DODGE_BACKWARD";
    row.activity = "ACT_DODGE_BACKWARD";
    row.moves = {180};
    row.against = {"grenade"};
    row.angle_low = 120;
    row.angle_high = 180;
    row.chance = 1;
    const auto dodges = [&](bool has, DodgeLimits limits, float danger) {
        Scene scene;
        scene.settings.moves.dodges = {row};
        scene.world.places = {cover_at(1, 0)};
        if (has)
            scene.world.has[row.activity] = 1;
        scene.facts.dodge = limits;
        scene.run(1);
        scene.facts.dangers = {grenade_at(danger)};
        int count = 0;
        for (int i = 0; i < 20; ++i)
            count += scene.step().schedule == row.schedule;
        return count;
    };
    check(dodges(true, dodges_allowed(), 100) == 1, "he dodges a grenade once");
    check(dodges(false, dodges_allowed(), 100) == 0, "without the activity in his model the row is skipped");
    check(dodges(true, dodges_allowed(), -100) == 0, "he does not dodge into it");
    check(dodges(true, DodgeLimits(), 100) == 0, "a type the game tells nothing about does not dodge");
    DodgeLimits spent = dodges_allowed();
    spent.count = 2;
    spent.began = kStart;
    check(dodges(true, spent, 100) == 0, "the game's own count of his dodges is kept");
}

void stride_tests()
{
    StrideRow row;
    row.clips = {clip_named("lacks"), clip_named("roll")};
    row.least = 100;
    row.turn = 45;
    row.first = Wanted::yes;
    row.chance = 1;
    Scene scene;
    scene.settings.moves.strides = {row};
    scene.world.places = {cover_at(1, 700)};
    scene.world.has["roll"] = 2;
    scene.run(3);
    check(scene.world.played.size() == 1 && scene.world.did("roll") && scene.heard("member.rolled"),
          "the first clip his model has carries him, once for the leg");
    scene.run(6);
    check(scene.planner.state() == MemberState::in_cover, "afterwards he goes on to where he was going");

    Scene plain;
    plain.settings.moves.strides = {row};
    plain.world.places = {cover_at(1, 700)};
    plain.run(6);
    check(plain.world.played.empty() && plain.planner.state() == MemberState::in_cover,
          "without any of the clips he runs");
    Scene turned;
    turned.settings.moves.strides = {row};
    turned.world.places = {cover_at(1, 700)};
    turned.world.has["roll"] = 2;
    turned.facts.facing = 180;
    turned.run(3);
    check(turned.world.played.empty(), "he does not spin round for it");
}

void trip_tests()
{
    WoundRow row;
    row.parts = {"leg"};
    row.share = 0.1;
    row.chance = {{0, 1}, {1, 0}};
    row.clips = {clip_named("knee")};
    row.down = true;
    const auto trips = [&](double footing, const char* part, bool has) {
        Scene scene;
        scene.settings.moves.wounds = {row};
        scene.world.places = {cover_at(1, 900)};
        if (has)
            scene.world.has["knee"] = 2;
        scene.until_leg(3);
        scene.facts.footing = footing;
        scene.facts.wounds = {{part, 0.3}};
        scene.step();
        scene.facts.wounds.clear();
        const bool down = scene.heard("soldier.tripped") && scene.last.stop && scene.last.hold_fire;
        const int before = scene.legs;
        scene.run(1);
        const bool stays = scene.legs == before;
        scene.run(4);
        return down && stays && scene.legs > before;
    };
    check(trips(0, "leg", true), "hit in the leg he goes down, gets up and goes on");
    check(!trips(1, "leg", true), "a man with a sure footing does not");
    check(!trips(0, "arm", true), "nor does a hit in the arm do it");
    check(!trips(0, "leg", false), "nor without the clip");

    row.disables = {{0, 1}, {1, 0}};
    const auto disables = [&](double footing) {
        Scene scene;
        scene.settings.moves.wounds = {row};
        scene.facts.footing = footing;
        scene.facts.wounds = {{"leg", 0.3}};
        return scene.step().disable;
    };
    check(disables(0) && !disables(1), "his legs may not carry him any more");
}

void wince_tests()
{
    FlinchRow hit;
    hit.cause = FlinchCause::hit;
    hit.parts = {"arm"};
    hit.share = 0.1;
    hit.clips = {clip_named("holds arm")};
    hit.chance = {{0, 1}};
    hit.again_s = 3;
    FlinchRow near = hit;
    near.cause = FlinchCause::near_miss;
    near.parts.clear();
    near.clips = {clip_named("ducks")};
    near.layer = true;
    FlinchRow burns = near;
    burns.cause = FlinchCause::burning;
    burns.clips = {clip_named("screams")};
    burns.layer = false;
    burns.again_s = 0;

    Scene scene;
    scene.settings.moves.flinches = {burns, hit, near};
    for (const char* const clip : {"holds arm", "ducks", "screams"})
        scene.world.has[clip] = 1;
    scene.run(1);
    check(scene.world.played.empty(), "nothing happens to him, he does not flinch");
    scene.facts.wounds = {{"leg", 0.3}};
    scene.step();
    check(scene.world.played.empty(), "a hit no row knows does nothing");
    scene.facts.wounds = {{"arm", 0.3}};
    scene.step();
    check(scene.world.did("holds arm"), "a hit in the arm shows");
    scene.facts.wounds.clear();
    scene.facts.near_misses = 1;
    scene.step();
    check(!scene.world.did("ducks"), "1 flinch at a time");
    scene.facts.near_misses = 0;
    scene.run(1.5);
    scene.facts.near_misses = 1;
    scene.step();
    check(scene.world.did("ducks"), "a near miss makes him duck");
    scene.facts.near_misses = 0;
    scene.run(1.5);
    scene.facts.burning = true;
    scene.run(3);
    check(std::count_if(scene.world.played.begin(), scene.world.played.end(),
                        [](const auto& one) { return one == "screams"; }) >= 2,
          "he screams as long as he burns");
    scene.facts.burning = false;
    scene.run(1.5);
    const std::size_t before = scene.world.played.size();
    scene.run(3);
    check(scene.world.played.size() == before, "and no longer");
}

void hit_reaction_tests()
{
    FlinchRow body;
    body.cause = FlinchCause::hit;
    body.clips = {clip_named("flinches")};
    body.chance = {{0, 1}};
    FlinchRow top = body;
    top.clips = {clip_named("jerks")};
    top.layer = true;
    FlinchRow near = top;
    near.cause = FlinchCause::near_miss;
    near.clips = {clip_named("ducks")};
    const auto shot = [&](Scene& scene) {
        scene.settings.moves.flinches = {body, top, near};
        scene.world.has = {{"flinches", 1}, {"jerks", 1}, {"ducks", 1}};
        scene.facts.wounds = {{"arm", 0.1}};
        scene.step();
        scene.facts.wounds.clear();
    };
    const auto times = [](const Scene& scene, std::string_view clip) {
        return std::count(scene.world.played.begin(), scene.world.played.end(), clip);
    };
    {
        Scene scene;
        shot(scene);
        check(times(scene, "flinches") == 1 && scene.world.reacts == 1, "he reacts in the step he is hit in");
        check(times(scene, "jerks") == 1, "at once on top as well, while his body swings out");
        shot(scene);
        check(times(scene, "flinches") == 1 && times(scene, "jerks") == 2, "the next hit shows on top of it");
        scene.run(1.5);
        shot(scene);
        check(times(scene, "flinches") == 2, "and with his whole body when that is over");
    }
    {
        Scene scene;
        scene.facts.busy = true;
        shot(scene);
        check(times(scene, "flinches") == 1, "a signal or other clip of the plugin gives way to it");
    }
    {
        Scene scene;
        scene.facts.busy = scene.facts.taken = true;
        shot(scene);
        check(times(scene, "flinches") == 0 && times(scene, "jerks") == 1, "a climb does not, there it shows on top");
    }
    {
        Scene scene;
        scene.settings.moves.flinches = {body, top, near};
        scene.world.has = {{"flinches", 1}, {"jerks", 1}, {"ducks", 1}};
        scene.facts.near_misses = 1;
        scene.step();
        scene.facts.near_misses = 0;
        shot(scene);
        check(times(scene, "ducks") == 1 && times(scene, "flinches") == 1, "a near miss before it does not hide it");
    }
    {
        Scene scene;
        scene.world.places = {cover_at(1, 900)};
        scene.until_leg(3);
        const int before = scene.legs;
        shot(scene);
        scene.run(0.5);
        const bool waits = scene.legs == before;
        scene.run(2);
        check(times(scene, "flinches") == 1 && waits && scene.legs > before, "hit on his way he reacts, then goes on");
    }
    {
        Scene scene;
        FlinchRow many = body;
        many.clips = {clip_named("a"), clip_named("b"), clip_named("c"), clip_named("none")};
        scene.settings.moves.flinches = {many};
        scene.world.has = {{"a", 1}, {"b", 1}, {"c", 1}};
        for (int i = 0; i < 12; ++i)
        {
            scene.facts.wounds = {{"arm", 0.1}};
            scene.step();
            scene.facts.wounds.clear();
            scene.run(1.5);
        }
        std::vector<std::string> shown;
        for (const auto& clip : scene.world.played)
            if (clip != "none")
                shown.push_back(clip);
        bool whole = shown.size() == 12;
        for (std::size_t i = 0; whole && i < 12; i += 3)
            whole = std::set<std::string>(shown.begin() + static_cast<std::ptrdiff_t>(i),
                                          shown.begin() + static_cast<std::ptrdiff_t>(i + 3)).size() == 3 &&
                    (i == 0 || shown[i] != shown[i - 1]);
        check(whole, "he shows every clip once before any comes again, and none twice in a row");
    }
}

void disarm_tests()
{
    const auto shot = [](Scene& scene) {
        DropRow row;
        row.parts = {"arm"};
        row.share = 0.1;
        row.chance = {{0, 1}};
        scene.settings.moves.disarms.hits = {row};
        scene.settings.moves.disarms.reach = 60;
        scene.settings.moves.disarms.retry_s = 1;
        scene.settings.moves.disarms.gives_up_s = 5;
        scene.settings.moves.disarms.clips = {clip_named("bends")};
        scene.world.has["bends"] = 1;
        scene.facts.wounds = {{"arm", 0.3}};
        const bool drops = scene.step().drop_weapon;
        scene.facts.wounds.clear();
        scene.facts.weapon_down = scene.facts.weapon_known = true;
        scene.facts.weapon_at = scene.facts.position;
        return drops;
    };
    {
        Scene scene;
        Scene robot;
        robot.facts.lacks.add(Mechanic::drop_weapon);
        check(!shot(robot), "a machine keeps its weapon after a hit in the arm");
        check(shot(scene), "a hit in the arm makes him drop his weapon");
        bool taken = false;
        for (int i = 0; i < 40 && !taken; ++i)
        {
            const MemberAction& action = scene.step();
            check(action.hold_fire && !action.stand_down, "without it he does not fire");
            taken = action.take_up_weapon;
        }
        check(taken && scene.world.did("bends"), "he bends down and has it again");
    }
    {
        Scene scene;
        shot(scene);
        scene.facts.weapon_gone = true;
        bool gives_up = false;
        for (int i = 0; i < 10; ++i)
            gives_up = scene.step().stand_down || gives_up;
        check(gives_up, "somebody took it: he is a man without a weapon");
    }
}

void daze_tests()
{
    DazeRow row;
    row.from = 0.5;
    row.stress = 0.8;
    row.hold_fire = row.stops = true;
    row.clips = {clip_named("stunned")};
    Scene scene;
    scene.settings.moves.dazed = {row};
    scene.world.places = {cover_at(1, 900)};
    scene.world.has["stunned"] = 1;
    scene.until_leg(3);
    scene.facts.daze = 1;
    scene.facts.daze_until = scene.now + 2;
    check(scene.step().stop && scene.last.hold_fire && scene.last.stress == 0.8 && scene.world.did("stunned"),
          "a stunned soldier stops, holds fire and staggers");
    const int before = scene.legs;
    scene.run(1.5);
    check(scene.legs == before && scene.world.played.size() == 1, "he goes nowhere while it lasts");
    check(scene.until_leg(3) > 0, "then he looks for cover again");
}

void cower_tests()
{
    const auto cowers = [](bool type_may) {
        Scene scene;
        scene.settings.moves.cower.chance = {{0, 1}};
        scene.settings.break_away_chance = 1;
        scene.world.has[scene.settings.moves.cower.activity] = 1;
        scene.world.places = {cover_at(1, 0)};
        scene.run(1);
        scene.facts.can_cower = type_may;
        scene.facts.flees = scene.facts.has_threat = true;
        scene.facts.threat_at = {60, 0, 0};
        scene.facts.melee_threat = scene.facts.target = kOpponent;
        scene.facts.melee_distance = 60;
        scene.run(3);
        return scene.heard("member.cowers");
    };
    check(cowers(true), "broken and trapped he cowers");
    check(!cowers(false), "a type the game does not let cower never does");
}

MemberOrder order_of(const char* kind, double now)
{
    MemberOrder out;
    out.kind = kind;
    out.issued = now;
    return out;
}

void corner_tests()
{
    Scene scene;
    scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
    scene.facts.has_threat = true;
    scene.facts.target = kOpponent;
    scene.run(4);
    check(!scene.walking, "corner: he is in his cover");
    scene.facts.steps_out = true;
    MemberAction action;
    const int before = scene.legs;
    check(scene.planner.ask(PlanAsk::change_position, scene.facts, scene.world, scene.settings, action) && !action.go,
          "corner: a new position waits while he is out");
    for (int i = 0; i < 20; ++i)
    {
        scene.facts.near_misses = 1;
        scene.step();
    }
    check(scene.legs == before, "corner: near misses do not cut his step out short");
    scene.facts.steps_out = false;
    scene.run(3);
    check(scene.legs > before, "corner: behind it again he goes to the new position");
}

void at_risk_tests()
{
    const auto goes = [](bool at_risk) {
        Scene scene;
        scene.world.places = {cover_at(1, 400)};
        scene.facts.has_threat = scene.facts.seen = true;
        scene.until_leg(3); // to the cover
        MemberOrder order = order_of("go_to", scene.now);
        order.goal = {-900, 0, 0};
        order.has_goal = order.at_risk = true;
        order.at_risk = at_risk;
        scene.planner.give(order, scene.now, scene.settings);
        scene.run(1.5);
        return scene.planner.intention().by == Precedence::order;
    };
    check(goes(true), "an order at risk takes him off the way to cover");
    check(!goes(false), "any other waits until he is there");
}

void surrender_tests()
{
    const auto prepare = [](Scene& scene, const char* clip) {
        SurrenderRule& rule = scene.settings.moves.surrender;
        rule.clips = {clip_named("drop")};
        rule.clips.front().at_s = 1;
        rule.pose.clear();
        EndRow end;
        end.when = Ending::friends;
        end.after_s = 1;
        end.chance = {{0, 1}};
        end.rearms = true;
        rule.ends = {end};
        scene.world.places = {cover_at(1, 0)};
        scene.world.has[clip] = 3;
        scene.facts.seen = true;
        scene.run(1);
        scene.planner.give(order_of(rule.order.c_str(), scene.now), scene.now, scene.settings);
    };
    Scene robot;
    robot.facts.lacks.add(Mechanic::surrender);
    prepare(robot, "drop");
    bool gave_up = false;
    for (int i = 0; i < 40; ++i)
        gave_up = robot.step().stand_down || gave_up;
    check(!gave_up && !robot.world.did("drop"), "a machine told to surrender does not");
    Scene scene;
    prepare(scene, "drop");
    double played = -1, dropped = -1;
    for (int i = 0; i < 40 && dropped < 0; ++i)
    {
        const double at = scene.now;
        scene.step();
        if (played < 0 && scene.world.did("drop"))
            played = at;
        if (scene.last.stand_down)
            dropped = at;
    }
    check(played > 0 && dropped - played > 0.9 && scene.last.hold_fire, "his weapon leaves his hands within the clip");
    scene.facts.stood_down = true;
    check(!scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings), "a prisoner takes no orders");
    scene.run(3);
    check(scene.legs == 0, "he stays where he is");
    scene.facts.friend_near = true;
    bool rearmed = false;
    for (int i = 0; i < 30; ++i)
        rearmed = scene.step().rearm || rearmed;
    check(rearmed, "with friends near he takes up arms again");

    Scene lacks;
    prepare(lacks, "another");
    bool told = false;
    bool gave_up = false;
    for (int i = 0; i < 30; ++i)
    {
        told = lacks.step().no_clip || told;
        gave_up = lacks.last.stand_down || gave_up;
    }
    check(told && !gave_up, "a model without the clips does not give up, and it is told");
}

SpotChoice across_line(Handle line, float x)
{
    SpotChoice out = cover_at(1, x);
    out.steps = {{300, 0, 0}, {900, 0, 0}, {x, 0, 0}};
    RideStep ride;
    ride.step = 1;
    ride.line = line;
    ride.on = {300, 0, 0};
    ride.off = {900, 0, 0};
    out.rides = {ride};
    return out;
}

void ride_tests()
{
    constexpr Handle kLine = 60;
    RiderRow anybody;
    anybody.exposed = Wanted::no;
    const auto until_ride = [](Scene& scene) {
        for (int i = 0; i < 60; ++i)
            if (scene.step().ride)
                return true;
        return false;
    };
    Scene scene;
    scene.settings.moves.rides.who = {anybody};
    scene.settings.moves.strides.clear();
    scene.world.places = {across_line(kLine, 1200)};
    check(until_ride(scene) && scene.last.ride_step.line == kLine && !scene.last.go,
          "at the line of his way he takes it");
    scene.facts.riding = true;
    scene.run(1);
    scene.facts.riding = false;
    scene.facts.position = {900, 0, 0};
    scene.run(4);
    check(distance(scene.facts.position, {1200, 0, 0}) < 60, "and goes on from its end");

    Scene refused;
    refused.settings.moves.rides.who = {anybody};
    refused.settings.moves.strides.clear();
    refused.world.places = {across_line(kLine, 1200)};
    until_ride(refused);
    refused.facts.ride_failed = true;
    refused.step();
    check(refused.planner.walks_only(refused.now), "after a ride that failed he goes on foot for a time");

    Scene seen;
    seen.settings.moves.rides.who = {anybody};
    seen.settings.moves.strides.clear();
    seen.world.places = {across_line(kLine, 1200)};
    seen.world.places.front().rides.front().exposed = true;
    check(!until_ride(seen), "a line in view of a threat is not taken where no row allows it");

    Scene behind;
    behind.settings.moves.rides.who = {anybody};
    behind.settings.moves.rides.gap_s = 3;
    behind.settings.moves.strides.clear();
    behind.world.places = {across_line(kLine, 1200)};
    behind.world.ridden = 1;
    behind.run(2.5);
    const bool waited = !behind.last.ride && behind.facts.position.x < 320;
    behind.world.ridden = 4;
    check(waited && until_ride(behind), "he leaves a gap to the man before him");
}

void call_tests()
{
    Scene scene;
    scene.world.places = {cover_at(1, 0), cover_at(2, 600)};
    scene.run(1);
    scene.facts.calls_until = scene.now + 4;
    scene.planner.give(advance_to(600, scene.now), scene.now, scene.settings);
    scene.run(3.5);
    check(scene.legs == 0 && scene.last.hold_fire, "while he calls for help he stays in cover and holds fire");
    check(scene.until_leg(6) >= 0, "then he carries out his order");
    Scene held;
    held.world.places = {cover_at(1, 700)};
    held.until_leg(3);
    held.facts.held = true;
    check(held.step().stop, "a man whose body is taken stops");
    const int before = held.legs;
    held.run(3);
    check(held.legs == before && held.last.hold_fire, "and plans nothing");
    held.facts.held = false;
    check(held.until_leg(3) >= 0, "until it is his again");
}

void act_tests()
{
    ActRow row;
    row.order = "check the box";
    row.within = 60;
    row.seconds = 2;
    row.begin = {clip_named("begin")};
    row.loop = {clip_named("loop")};
    row.loop.front().holds = true;
    row.end = {clip_named("end")};
    row.cut = {clip_named("cut")};
    const auto prepare = [&](Scene& scene) {
        scene.settings.moves.acts = {row};
        scene.settings.moves.strides.clear();
        scene.world.places = {cover_at(1, 0)};
        for (const char* name : {"begin", "loop", "end", "cut"})
            scene.world.has[name] = 1;
        scene.run(1);
        MemberOrder order = advance_to(400, scene.now);
        order.kind = row.order;
        scene.planner.give(order, scene.now, scene.settings);
    };
    Scene scene;
    prepare(scene);
    check(scene.until_done(15) > 0 && scene.last.order_success, "an order of a row is carried out at its place");
    check(scene.world.played == std::vector<std::string>({"begin", "loop", "loop", "end"}),
          "its clips follow one another");
    check(scene.world.held.size() == 2 && scene.world.ended == 0, "the clip after a loop ends it");
    Scene bare;
    row.end.clear();
    prepare(bare);
    check(bare.until_done(15) > 0 && bare.world.ended == 1, "without one the planner ends the loop");
    row.end = {clip_named("end")};
    Scene cut;
    prepare(cut);
    for (int i = 0; i < 100 && !cut.world.did("loop"); ++i)
        cut.step();
    cut.facts.melee_threat = kOpponent;
    cut.facts.melee_distance = 40;
    cut.step();
    check(cut.world.did("cut") && cut.last.order_done && !cut.last.order_success, "somebody close interrupts him");
    Scene far_off;
    far_off.world.reaches = false;
    prepare(far_off);
    check(far_off.until_done(10) > 0 && !far_off.last.order_success && far_off.world.played.empty(),
          "a place without a way is refused");
}

void flinch_tests()
{
    const auto flinches = [](float corner) {
        Scene scene;
        CoverFlinchRow row;
        row.side = Side::left;
        row.clips = {clip_named("duck")};
        row.chance = 1;
        row.again_s = 5;
        scene.settings.moves.cover_flinches = {row};
        SpotChoice cover = cover_at(1, 300);
        cover.has_fire_from = true;
        cover.fire_from = {300, corner, 0};
        scene.world.places = {cover};
        scene.world.has["duck"] = 1;
        scene.run(5);
        scene.facts.has_threat = true;
        scene.facts.threat_at = {1200, 0, 0};
        scene.facts.near_misses = 1;
        scene.step();
        return scene.world.did("duck");
    };
    check(flinches(40), "a near miss at the corner makes him duck back");
    check(!flinches(-40), "the clip of the left corner is not played at the right one");
}

void exploit_tests()
{
    const auto scene_with = [](Deed deed) {
        Scene scene;
        ExploitRow row;
        row.answers = {"rush him"};
        row.deed = deed;
        row.purpose = "flush";
        row.rate = "opening";
        row.chance = 1;
        scene.settings.moves.exploits = {row};
        scene.settings.moves.strides.clear();
        scene.world.places = {cover_at(1, 0), cover_at(2, 500)};
        scene.run(1);
        scene.facts.has_threat = true;
        scene.facts.threat_at = {1000, 0, 0};
        scene.facts.target = kOpponent;
        Opening opening;
        opening.who = kOpponent;
        opening.kind = "untied shoelaces"; // no code knows it
        opening.answers = {"rush him"};
        opening.worth = 0.9;
        opening.until = scene.now + 6;
        opening.at = scene.facts.threat_at;
        scene.facts.openings = {opening};
        return scene;
    };
    Scene closes = scene_with(Deed::close);
    check(!closes.step().go, "nobody sees a chance in no time");
    check(closes.until_leg(3) >= 0 && closes.target.x > 0 && closes.heard("member.exploits"),
          "a kind of weakness that only the data knows brings him nearer");
    Scene fires = scene_with(Deed::fire);
    fires.world.places = {cover_at(1, 0)};
    fires.run(1.5);
    check(fires.last.rate == "opening" && fires.legs == 0, "or makes him fire at the rate of the row");
    fires.facts.openings.clear();
    check(fires.step().rate.empty(), "until the chance is gone");
    Scene throws = scene_with(Deed::ordnance);
    throws.world.places = {cover_at(1, 0)};
    throws.run(1);
    check(!throws.heard("member.exploits"), "what he does not carry he does not use");
    throws.world.purposes = {"flush"};
    int used = 0;
    for (int i = 0; i < 20; ++i)
        used += throws.step().purpose == "flush";
    check(used == 1, "he asks again until the throw is worked out, and throws once");
    Scene ordered = scene_with(Deed::close);
    ordered.planner.give(order_of("hold", ordered.now), ordered.now, ordered.settings);
    ordered.run(3);
    check(ordered.legs == 0, "against an order he does not leave");
    Scene broken = scene_with(Deed::close);
    broken.facts.flees = true;
    broken.run(3);
    check(!broken.heard("member.exploits"), "a broken man uses no chance");
}

// Orders to another floor, with the places of 2 that went wrong in the game.
void floor_tests()
{
    const auto spot_at = [](std::uint64_t id, const Vec3& at) {
        SpotChoice out = cover_at(id, 0);
        out.position = at;
        return out;
    };
    const auto told = [](Scene& scene, const Vec3& from, const Vec3& to) {
        scene.facts.position = from;
        scene.facts.body_height = 72;
        MemberOrder order = advance_to(0, scene.now);
        order.goal = to;
        scene.planner.give(order, scene.now, scene.settings);
    };
    const Vec3 street{-9279.66f, -23.382f, 53200.031f}, roof{-9125.709f, 38.044f, 53472.031f};
    const Vec3 under{-9157.7f, -2, 53204};
    const auto on = [](const Scene& scene, const Vec3& goal) {
        return at_goal(scene.facts.position, goal, scene.settings.goal_radius, 72);
    };
    Scene up;
    told(up, street, roof);
    up.world.places = {spot_at(1, street), spot_at(2, under)};
    check(up.until_done(30) > 0 && up.last.order_success && on(up, roof),
          "a soldier told to go to a roof is done on the roof, not below it");

    const Vec3 crest{-8869.7f, -98, 53472}, ground{-8855.5f, -262, 53200};
    Scene down;
    told(down, crest, ground);
    down.world.places = {spot_at(1, {-8873.7f, -98, 53476})};
    check(down.until_done(30) > 0 && down.last.order_success && on(down, ground),
          "nor is he done on the roof when he is told to go down");

    Scene covered_up;
    told(covered_up, street, roof);
    const Vec3 parapet = roof + Vec3{120, 0, 0};
    covered_up.world.places = {spot_at(1, street), spot_at(2, under), spot_at(3, parapet)};
    covered_up.until_leg(5);
    check(covered_up.target.z == parapet.z && covered_up.target.x == parapet.x, "cover on that floor goes first");

    Scene no_way;
    told(no_way, street, roof);
    no_way.world.places = {spot_at(1, street), spot_at(2, under)};
    no_way.world.reaches = false;
    check(no_way.until_done(30) > 0 && !no_way.last.order_success && no_way.legs == 0,
          "without a way to that floor he says so and stays");

    Scene watched;
    const Vec3 off = street + Vec3{-200, 0, 0};
    told(watched, off, roof);
    watched.world.places = {spot_at(1, off), spot_at(2, under)};
    watched.world.way_exposed = 2;
    watched.facts.has_threat = watched.facts.threat_watching = true;
    watched.facts.threat_at = street + Vec3{-3000, 0, 0};
    watched.until_leg(5);
    check(watched.target.z == under.z, "under fire he takes the cover on the way there");
    check(watched.until_done(30) > 0 && !watched.last.order_success, "which is not the end of his order");

    Scene strolls;
    strolls.pace = 32;
    strolls.world.places = {cover_at(1, 0), cover_at(2, 400)};
    strolls.planner.give(advance_to(400, strolls.now), strolls.now, strolls.settings);
    check(strolls.until_done(30) > 0 && strolls.last.order_success && strolls.legs == 1,
          "a leg he walks in peace is not given up because a run is faster");
}

void face_tests()
{
    Scene scene;
    scene.settings.moves.leg_face = {{"nearest cover", "enemy"}, {"in panic", "path"}, {"", "automatic"}};
    scene.world.places = {cover_at(1, 700)};
    scene.until_leg(3);
    check(scene.last.face == "enemy", "why he goes decides where he looks");
    Scene flees;
    flees.settings.moves.leg_face = scene.settings.moves.leg_face;
    flees.world.places = {cover_at(1, 700)};
    flees.facts.flees = true;
    flees.until_leg(3);
    check(flees.last.face == "path", "in panic he only runs");
}

void body_book_tests()
{
    Desk desk;
    Value out;
    Value args = Value::object();
    args.set("npc", Value::ent(kSoldier)).set("until", Value::num(desk.now + 1));
    check(desk.call("member.take_body", args, out) && desk.book.body_taken(kSoldier) &&
              !desk.book.body_taken(kMate),
          "another module can take his body for a time");
    for (int i = 0; i < 15; ++i)
        desk.step(kSoldier);
    check(!desk.book.body_taken(kSoldier), "and it ends by itself");
}

const npci_tests::Suite suite("member", [] {
    settings_tests();
    rule_tests();
    stands_ground_tests();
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
    dodge_tests();
    stride_tests();
    trip_tests();
    wince_tests();
    hit_reaction_tests();
    disarm_tests();
    daze_tests();
    cower_tests();
    corner_tests();
    at_risk_tests();
    surrender_tests();
    ride_tests();
    call_tests();
    act_tests();
    flinch_tests();
    exploit_tests();
    floor_tests();
    face_tests();
    body_book_tests();
});
} // namespace
