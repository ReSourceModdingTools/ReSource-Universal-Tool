// Tests of plugins/npc_intellect/squad: nobody breaks without a cause, the odds do not depend on how often the game
// ticks, a squad outlives its leader, plans fit every size, 1 thing has 1 holder, covering fire leaves no gap, and
// engine squads are never filled past their size.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/squad/assign_core.hpp"
#include "../plugins/npc_intellect/squad/coordinator_core.hpp"
#include "../plugins/npc_intellect/squad/cover_fire_core.hpp"
#include "../plugins/npc_intellect/squad/deploy_core.hpp"
#include "../plugins/npc_intellect/squad/engine_squads_core.hpp"
#include "../plugins/npc_intellect/squad/group_core.hpp"
#include "../plugins/npc_intellect/squad/morale_core.hpp"
#include "../plugins/npc_intellect/squad/place_finder.hpp"
#include "../plugins/npc_intellect/squad/places_core.hpp"
#include "../plugins/npc_intellect/squad/plan_core.hpp"
#include "../plugins/npc_intellect/squad/squad_registry.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kEnemy = 1000;
constexpr int kTeam = 2;

std::string shipped_text()
{
    std::string text;
    read_file(npci_tests::profile_folder() / "npc-tactics.json", text);
    return text;
}

const SquadSettings& shipped()
{
    static const SquadSettings settings = [] {
        SquadSettings out;
        Problems problems;
        read_squad_settings(shipped_text(), out, problems);
        return out;
    }();
    return settings;
}

// A row of the shipped trait table without the spread between men, so a test can count on it.
TraitRow trait(std::string_view id)
{
    const TraitRow* const row = shipped().tactics.row(id);
    TraitRow out = row ? *row : TraitRow{};
    out.composure_spread = 0;
    return out;
}

bool is_near(double one, double other, double margin)
{
    return std::fabs(one - other) <= margin;
}

// A world that has a place for everybody.
struct OpenWorld final : SquadWorld
{
    bool place(const PlaceWish& wish, PlaceFound& out) override
    {
        out = PlaceFound{};
        out.position = wish.has_around ? wish.around : wish.from;
        out.resource = "spot:" + std::to_string(wish.who);
        out.travel = 1;
        out.exposed = 0.5;
        if (wish.place == "throw")
        {
            // It is what he aims at; his grenade needs a while until it goes off there.
            out.stays = out.has_watch = true;
            out.watch = wish.threat.position;
            out.travel = 3;
        }
        return true;
    }
    std::vector<Sector> sectors(SquadId) override
    {
        std::vector<Sector> out(2);
        out[0].point = {1000, 0, 0};
        out[0].belief = 0.7;
        out[1].point = {-1000, 0, 0};
        out[1].belief = 0.3;
        return out;
    }
    // 2 regions that see each other with the enemy in the far one, when a test wants the fight played on ground.
    bool ground(SquadId, PlayedGround& out) override
    {
        if (!has_ground)
            return false;
        out = PlayedGround{};
        out.regions.resize(2);
        out.regions[0].ways = {{1, 2}};
        out.regions[1].ways = {{0, 2}};
        out.regions[0].seen = {1, 1};
        out.regions[1].seen = {1, 1};
        out.regions[1].enemy = 1;
        out.own_rate.points = {{0, 0.2}, {3000, 0.2}};
        out.enemy_rate.points = {{0, 0.02}, {3000, 0.02}};
        return true;
    }
    bool has_ground = false;
};

// 1 squad: a captain and as many privates as asked for, with the shipped settings and a clock.
struct Scene
{
    Kernel kernel;
    Coordinator core{kernel};
    OpenWorld world;
    SquadPicture picture;
    std::vector<Event> events;
    SquadId squad = kNoSquad;
    double now = 0;

    explicit Scene(int men)
    {
        kernel.watch("");
        kernel.listen([this](const Event& event) { events.push_back(event); });
        kernel.begin_tick(now, -1, -1);
        core.configure(shipped());
        squad = core.create(kTeam, now);
        for (int i = 1; i <= men; ++i)
        {
            const Handle who = static_cast<Handle>(i);
            core.join(squad, who, trait(i == 1 ? "captain" : "private"), now);
            MemberPicture man;
            man.who = who;
            man.position = {static_cast<float>(i) * 80.0f, 0, 0};
            man.facing = {1, 0, 0};
            man.weapon.magazine = 30;
            man.weapon.shots_per_second = 10;
            man.weapon.burst_shots = 8;
            man.weapon.burst_rest = 1;
            man.weapon.reach = 3000;
            man.weapon.close_damage = 20;
            man.weapon.suppresses = 1;
            man.cover = 0.8;
            man.sees_enemy = true;
            picture.members.push_back(man);
        }
        picture.world = {{"cov", 0.8}, {"rts", 3.0}, {"ang", 0.8}};
        step(0.1);
    }

    void fight()
    {
        EnemyPicture enemy;
        enemy.threat.who = kEnemy;
        enemy.threat.position = {1500, 0, 0};
        enemy.threat.certainty = 1;
        enemy.visible = true;
        picture.enemies = {enemy};
        picture.state = "combat";
    }

    void step(double seconds)
    {
        now += seconds;
        kernel.begin_tick(now, -1, -1);
        for (EnemyPicture& enemy : picture.enemies)
            enemy.threat.perceived = now;
        core.look(squad, picture, world, now);
        kernel.deliver(now);
        kernel.work();
    }

    void run(double seconds, double tick = 0.1)
    {
        for (double end = now + seconds; now < end;)
            step(tick);
    }

    void kill(Handle who)
    {
        for (MemberPicture& man : picture.members)
            if (man.who == who)
            {
                man.alive = false;
                man.health = 0;
            }
        core.died(who, true, now);
    }

    std::size_t first(std::string_view kind) const
    {
        const auto at =
            std::find_if(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; });
        return static_cast<std::size_t>(at - events.begin());
    }
    bool seen(std::string_view kind) const
    {
        return first(kind) < events.size();
    }
    SquadView view() const
    {
        SquadView out;
        core.view(squad, now, out);
        return out;
    }
};

void settings_tests()
{
    SquadSettings settings;
    SquadGlueSettings glue;
    Problems problems;
    const std::string text = shipped_text();
    check(read_squad_settings(text, settings, problems) && problems.empty(), "npc-tactics.json loads");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    problems.clear();
    check(read_squad_glue(text, settings, glue, problems) && problems.empty(),
          "the places, verbs and stages of npc-tactics.json load");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    check(settings.tactics.row(settings.tactics.default_row) != nullptr, "the default trait row exists");
    const bool ordered = std::all_of(settings.ordered_plans.begin(), settings.ordered_plans.end(),
                                     [&](const auto& item) { return settings.planning.plan(item.second) != nullptr; });
    check(!settings.ordered_plans.empty() && ordered, "every ordered plan exists");

    SquadSettings broken;
    Problems found;
    check(!read_squad_settings("{", broken, found) && !found.empty(), "a broken file is refused with a reason");

    const TraitRow* const machine = resolve_traits(settings.tactics, "", {{"mechanical", 1.0}});
    const TraitRow* const plain = resolve_traits(settings.tactics, "", {});
    const TraitRow* const named = resolve_traits(settings.tactics, "senior", {});
    check(machine && machine->mechanical && !machine->has_morale, "a machine gets a row without morale");
    check(plain && plain->id == settings.tactics.default_row, "a man without marks gets the default row");
    check(named && named->id == "senior", "a named row is taken");
}

void morale_tests()
{
    const MoraleSettings& set = shipped().morale;
    const MoraleContext around;
    Random dice(7);

    MoraleMind calm;
    calm.begin(trait("private"), 0, 0);
    bool changed = false;
    for (int i = 1; i <= 100000; ++i)
        changed = calm.pass(set, i * 0.05, dice) != MoraleChange::none || changed;
    check(!changed && calm.break_chance(set, around, 5000) == 0, "without a cause the chance to break is exactly 0");
    check(calm.loss(set, around, 0, 5000, dice) == MoraleChange::none &&
              calm.hurt(set, around, 0, 5000, dice) == MoraleChange::none && !calm.is_broken(),
          "a hit or loss of 0 is no cause");

    int broke = 0;
    double chance = 1;
    for (int i = 0; i < 500; ++i)
    {
        MoraleMind mind;
        mind.begin(trait("private"), 0, 0);
        mind.set_damage(1, 1);
        if (mind.loss(set, around, 1, 1, dice) == MoraleChange::breaking)
            ++broke;
        chance = std::min(chance, mind.break_chance(set, around, 1));
    }
    check(chance == 1 && broke == 500, "enough damage and losses break everybody");

    MoraleMind machine;
    machine.begin(trait("machine"), 0, 0);
    machine.set_damage(5, 1);
    machine.loss(set, around, 5, 1, dice);
    check(!machine.is_broken() && machine.break_chance(set, around, 1) == 0, "a machine does not break");

    // The same losses at once or in parts, with or without passes in between.
    const auto share_broken = [&](int parts, int passes) {
        constexpr int kMen = 40000;
        int count = 0;
        for (int i = 0; i < kMen; ++i)
        {
            MoraleMind mind;
            mind.begin(trait("private"), 0, 0);
            bool gone = false;
            for (int part = 0; part < parts; ++part)
            {
                gone = mind.loss(set, around, 0.6 / parts, 1, dice) == MoraleChange::breaking || gone;
                for (int pass = 0; pass < passes; ++pass)
                    gone = mind.pass(set, 1, dice) == MoraleChange::breaking || gone;
            }
            count += gone ? 1 : 0;
        }
        return static_cast<double>(count) / kMen;
    };
    const double at_once = share_broken(1, 0);
    check(at_once > 0.05 && at_once < 0.95, "a middle load breaks some and not all");
    check(is_near(share_broken(6, 0), at_once, 0.02), "the odds do not depend on the number of events");
    check(is_near(share_broken(1, 20), at_once, 0.02) && is_near(share_broken(3, 20), at_once, 0.02),
          "the odds do not depend on the tick rate");

    MoraleMind forced;
    forced.begin(trait("private"), 0, 0);
    check(forced.force(MoraleState::broken, set, 2) == MoraleChange::breaking &&
              forced.state(2) == MoraleState::broken,
          "a state of mind can be set");
    check(forced.recover(set, 1, 2.5, dice) == MoraleChange::rallied && forced.state(2.5) == MoraleState::rallied,
          "a broken man can be rallied");
}

void group_tests()
{
    SquadGroups groups;
    const SquadId id = groups.create(kTeam, 0);
    groups.join(id, 1, trait("captain"), 0);
    groups.join(id, 2, trait("private"), 0);
    groups.join(id, 3, trait("senior"), 0);
    Group& group = *groups.find(id);
    using Kind = SuccessionStep::Kind;
    constexpr double kDelay = 2.5;
    SuccessionStep step = groups.succession(group, 0, kDelay);
    check(step.kind == Kind::in_command && step.who == 1, "the highest rank leads a new squad at once");
    check(groups.succession(group, 1, kDelay).kind == Kind::none, "a led squad stays as it is");

    groups.believe_dead(1, 2);
    check(groups.find(id) != nullptr && group.living() == 2, "the squad outlives its leader");
    check(groups.succession(group, 2, kDelay).kind == Kind::gap && group.leader == kNoHandle,
          "without a leader there is a gap");
    step = groups.succession(group, 2.1, kDelay);
    check(step.kind == Kind::chosen && step.who == 3, "the next rank is chosen");
    check(groups.succession(group, 3, kDelay).kind == Kind::none, "taking over needs time");
    step = groups.succession(group, 5, kDelay);
    check(step.kind == Kind::in_command && step.who == 3 && group.leader == 3, "then he leads");
    groups.join(id, 4, trait("captain"), 6);
    step = groups.succession(group, 6, kDelay);
    check(step.kind == Kind::in_command && step.who == 4, "a higher rank who joins takes over");

    // The 1 who is taking over falls as well.
    groups.believe_dead(4, 7);
    groups.succession(group, 7, kDelay);
    groups.succession(group, 7.1, kDelay);
    groups.believe_dead(3, 7.5);
    check(groups.succession(group, 7.6, kDelay).kind == Kind::gap, "the gap starts again when the next 1 falls");
    groups.succession(group, 7.7, kDelay);
    step = groups.succession(group, 11, kDelay);
    check(step.kind == Kind::in_command && step.who == 2, "the last man leads himself");

    const SquadId other = groups.create(kTeam, 0), enemy = groups.create(kTeam + 1, 0);
    for (Handle who = 20; who < 26; ++who)
        groups.join(other, who, trait("private"), 0);
    groups.join(enemy, 30, trait("private"), 0);
    check(!groups.merge(id, enemy, 0) && !groups.merge(id, id, 0), "only 2 squads of 1 side merge");
    check(groups.merge(id, other, 0) && !groups.find(other) && groups.of(25) == id && group.living() == 7,
          "everybody of the joining squad moves over");
    check(is_near(group.full_strength, 7, 1e-9), "with no losses carried the new squad starts whole");
    check(groups.split(id, {2, 20, 21, 22, 23, 24, 25}, 12) == kNoSquad && groups.split(id, {}, 12) == kNoSquad,
          "a split leaves men on both sides");
    const SquadId part = groups.split(id, {20, 21}, 12);
    check(part != kNoSquad && groups.of(20) == part && groups.find(part)->living() == 2 &&
              groups.find(id)->living() == 5,
          "a split moves the men named");
}

void engine_squad_tests()
{
    constexpr std::size_t kCapacity = 16; // what bindings.json has for the known build
    check(join_fits(kCapacity - 1, kCapacity) && !join_fits(kCapacity, kCapacity),
          "a full engine squad takes nobody in");
    check(!join_fits(0, 0), "without a known size nobody is put into an engine squad");
    check(choose_span({kCapacity, 3}, kCapacity) == 1 && choose_span({kCapacity, kCapacity}, kCapacity) == kNewSpan,
          "the next free engine squad is taken, else a new one is opened");
    check(span_of(span_name("Alpha", 1), "alpha") == 1 && span_of("alpha", "Alpha") == 0 &&
              span_of("alphabet", "alpha") == kNewSpan,
          "engine squads of 1 squad are known by name");

    for (const std::size_t capacity : {std::size_t{1}, std::size_t{4}, kCapacity})
    {
        std::map<std::string, std::size_t> members;
        std::vector<EngineSeat> men;
        for (Handle who = 1; who <= 40; ++who)
            men.push_back({who, ""});
        const std::vector<EngineMove> moves = seat_group("alpha", men, members, capacity);
        std::size_t sum = 0;
        bool fits = true;
        for (const auto& [name, count] : members)
        {
            sum += count;
            fits = fits && count <= capacity;
        }
        check(moves.size() == 40 && sum == 40 && fits && members.size() == (40 + capacity - 1) / capacity,
              "40 men are spread over as few engine squads as they fit in");
        for (std::size_t i = 0; i < men.size() && i < moves.size(); ++i)
            men[i].squad = moves[i].to;
        check(seat_group("alpha", men, members, capacity).empty(), "who sits right is not moved again");
    }
    std::map<std::string, std::size_t> full{{folded("alpha"), kCapacity}};
    const std::vector<EngineMove> late = seat_group("alpha", {{50, ""}}, full, kCapacity);
    check(late.size() == 1 && late[0].to == span_name("alpha", 1), "man 17 goes to a second engine squad");
    check(open_squad("alpha", {}, 0).empty(), "without a known size no engine squad is opened");
}

void heavy_armor_tests()
{
    const PlanTemplate* const plan = shipped().planning.plan("run_into_buildings");
    check(plan && plan->withdraws, "there is a plan that brings men into buildings");
    if (!plan)
        return;
    const auto man = [](Handle who, Facts person) {
        Candidate out;
        out.who = who;
        out.person = std::move(person);
        return out;
    };
    const std::vector<Candidate> men{man(1, {{"will", 1}, {"seniority", 0.2}}),
                                     man(2, {{"will", 1}, {"purpose.anti_armor", 1}}),
                                     man(3, {{"will", 0.3}, {"purpose.anti_armor", 1}}),
                                     man(4, {{"will", 1}, {"seniority", 0.9}})};
    const std::vector<std::size_t> cast = cast_roles(*plan, men, 0);
    const auto role = [&](std::size_t i) { return cast[i] == kUnassigned ? "" : plan->roles[cast[i]].name; };
    check(role(0) == "runner" && role(1) == "stands" && role(2) == "runner" && role(3) == "stands",
          "who can hurt it and the veteran stand, the recruit and the shaken one run");
    const std::vector<std::size_t> brave = cast_roles(*plan, {men[1], men[3]}, 0);
    check(brave[0] == brave[1] && brave[0] != kUnassigned, "a squad of brave men runs nowhere");

    const auto run_from = [&](bool heavy, double armored, float away, bool rockets) {
        Scene scene(4);
        scene.fight();
        scene.picture.enemies[0].heavy = heavy;
        scene.picture.enemies[0].armored = armored;
        scene.picture.enemies[0].threat.position = {away, 0, 0};
        for (MemberPicture& member : scene.picture.members)
        {
            member.person["seniority"] = 0.2;
            if (rockets)
                member.person["purpose.anti_armor"] = 1;
        }
        scene.run(12);
        return std::any_of(scene.events.begin(), scene.events.end(), [](const Event& event) {
            return event.kind == "squad.plan" && event.text("plan") == "run_into_buildings";
        });
    };
    check(run_from(true, 1, 1200, false), "a squad that cannot hurt a Titan near runs into a building");
    check(!run_from(false, 1, 1200, false), "not from a man out of reach of its weapons");
    check(!run_from(true, 0.1, 1200, false), "not from armor its weapons break");
    check(!run_from(true, 1, 6000, false), "and not from a Titan far away");

    std::vector<std::size_t> asked;
    const auto roofed = [&](std::size_t i) {
        asked.push_back(i);
        return i == 2 || i == 5;
    };
    check(nth_that(8, 0, roofed) == 2 && asked.size() == 3, "the best spot under a roof, and no look at the others");
    check(nth_that(8, 1, roofed) == 5 && nth_that(8, 4, roofed) == 5, "the next one for the next try");
    check(nth_that(2, 1, roofed) == 1, "without a roof the best spot there is");
}

void plan_tests()
{
    const PlanSettings& set = shipped().planning;
    const PlanMemory fresh;
    bool sums = true, always = true;
    for (int men = 1; men <= 40; ++men)
    {
        for (const PlanTemplate& plan : set.plans)
        {
            const std::vector<int> sizes = size_roles(plan, men);
            int sum = 0;
            for (const int size : sizes)
                sum += size;
            sums = sums && (sizes.empty() || sum == men);
        }
        const Facts facts{{"inf", 0.9}, {"cov", 0.8}, {"ang", 0.8}, {"rts", 3}, {"win", 0.5}, {"str", 1},
                          {"mor", 1},   {"amo", 1},   {"sta", 1},   {"men", static_cast<double>(men)}};
        PlanQuestion ask;
        ask.facts = &facts;
        ask.state = "combat";
        ask.men = men;
        const std::vector<PlanScore> ranked = rank_plans(set, ask, fresh);
        always = always && !ranked.empty();
        for (const PlanScore& score : ranked)
            always = always && !size_roles(*score.plan, men).empty();
    }
    check(sums, "every man gets a role, for 1 to 40 men");
    check(always, "there is a plan for a fight for 1 to 40 men");
    check(!set.plans.empty() && size_roles(set.plans.front(), 0).empty(), "nobody runs no plan");

    const Facts facts{{"inf", 0.9}, {"cov", 0.8}, {"ang", 0.8}, {"rts", 3}, {"win", 0.7}, {"str", 1}, {"men", 5}};
    PlanQuestion ask;
    ask.facts = &facts;
    ask.state = "combat";
    ask.men = 5;
    ask.now = 10;
    const std::vector<PlanScore> before = rank_plans(set, ask, fresh);
    const auto better = [](const PlanScore& a, const PlanScore& b) { return a.utility > b.utility; };
    check(before.size() > 1 && std::is_sorted(before.begin(), before.end(), better),
          "plans are ranked by their worth");
    if (!before.empty())
    {
        const std::string best = before.front().plan->id;
        PlanMemory memory;
        memory.failed(best, 10);
        double worth = before.front().utility;
        const PlanTemplate& plan = *set.plan(best);
        check(score_plan(set, plan, ask, memory, worth) && worth < before.front().utility,
              "a plan that failed is worth less");
        ask.now = 100000;
        double later = 0;
        check(score_plan(set, plan, ask, memory, later) && later > worth, "and the failure is forgotten");
        ask.now = 10;
        const Facts push{{before.back().plan->id, 100.0}};
        ask.extra = &push;
        Random dice(3);
        check(choose_plan(set, ask, fresh, dice) == before.back().plan, "a bias decides the choice");
        ask.extra = nullptr;
    }
    const PlanTemplate* const hold = set.plan("hold_for_backup");
    double worth = 0;
    check(hold && !score_plan(set, *hold, ask, fresh, worth), "nobody waits for backup that nobody promised");

    StepWatch watch;
    watch.expected = 10;
    watch.elapsed = 1;
    check(find_failure(set, watch).empty(), "a step that runs well has no failure");
    std::vector<StepWatch> bad(14, watch);
    bad[0].leader_down = true;
    bad[1].morale_broke = true;
    bad[2].losses = 1;
    bad[3].surprised = 1;
    bad[4].base_silent = 1000;
    bad[5].pinned = 1000;
    bad[6].cover_spoiled = true;
    bad[7].route_blocked = true;
    bad[8].helper_lost = true;
    bad[9].ammo = 0;
    bad[10].displaced = 100000;
    bad[11].contact_lost = 1000;
    bad[12].quiet = 1000;
    bad[13].elapsed = 1000;
    bool repaired = true;
    for (const StepWatch& one : bad)
    {
        const std::string_view failure = find_failure(set, one);
        const auto known = set.repairs.find(failure);
        repaired = repaired && known != set.repairs.end() && !known->second.empty();
    }
    check(repaired, "every failure has a repair");
}

void assign_tests()
{
    check(assign({{4, 1}, {2, 3}}) == std::vector<std::size_t>({1, 0}), "the cheapest assignment is found");
    check(assign({{kForbidden}, {1}}) == std::vector<std::size_t>({kUnassigned, 0}), "a forbidden pair is never made");

    const std::vector<TargetView> targets{{100, 0.9}, {101, 0.2}};
    std::vector<ShooterView> men;
    for (Handle who = 1; who <= 4; ++who)
        men.push_back({who, {0.5, 0.5}, kNoHandle});
    const std::vector<std::size_t> shots = assign_targets(shipped().targets, targets, men);
    check(std::count(shots.begin(), shots.end(), std::size_t{0}) > 0 &&
              std::count(shots.begin(), shots.end(), std::size_t{1}) > 0,
          "no target is left alone while there are men");

    const std::vector<Sector> sectors{{{100, 0, 0}, 0.5, false}, {{-100, 0, 0}, 0.5, false}};
    const std::vector<Watcher> watchers{{1, {}, {1, 0, 0}, 0}, {2, {}, {-1, 0, 0}, 0}};
    check(cover_sectors(sectors, watchers, 1) == std::vector<std::size_t>({0, 1}), "everybody watches where he looks");

    const Schedule plan = time_arrival({{5, 0}, {2, 0}, {2, -1}}, 4);
    check(is_near(plan.meet, 5, 1e-9) && plan.start.size() == 3 && is_near(plan.start[0], 0, 1e-9) &&
              is_near(plan.start[1], 3, 1e-9) && is_near(plan.start[2], 2, 1e-9),
          "the slowest starts first and all arrive on time");

    Lookahead ahead;
    std::vector<PlayedPlan> played;
    for (const PlanTemplate& one : shipped().planning.plans)
        played.push_back({&one, 4, 3, 2, 0});
    const std::size_t count = played.size();
    ahead.begin(shipped().lookahead, std::move(played));
    Random dice(5);
    std::size_t steps = 0;
    while (!ahead.step(dice) && steps < 1000000)
        ++steps;
    const std::vector<PlayedPlan>& results = ahead.results();
    check(steps < 1000000 && results.size() == count &&
              std::all_of(results.begin(), results.end(),
                          [](const PlayedPlan& one) { return one.worth >= -1 && one.worth <= 1; }),
          "the look ahead ends and its worth stays between -1 and 1");
}

Reservation held(std::string_view resource, Handle who, double until, int priority = 0)
{
    Reservation out;
    out.resource = std::string(resource);
    out.holder = who;
    out.until = until;
    out.priority = priority;
    return out;
}

void reservation_tests()
{
    ReservationTable table;
    Handle holder = kNoHandle;
    std::vector<Reservation> lost;
    Reservation door = held("portal:1", 1, 10);
    door.blocks = {"node:5"};
    check(table.reserve(door, 0, &holder, &lost) && holder == 1, "a free doorway is given");
    check(!table.reserve(held("portal:1", 2, 10), 0, &holder, &lost) && holder == 1, "it has 1 holder");
    check(!table.reserve(held("node:5", 2, 10), 0, &holder, &lost), "what it blocks is not given either");
    check(table.conflict("node:5", 2, 1) == 1 && table.conflict("node:5", 1, 1) == kNoHandle,
          "the conflict names the holder and never the man himself");
    check(table.reserve(held("portal:1", 3, 10, 5), 0, &holder, &lost) && lost.size() == 1 && lost[0].holder == 1,
          "a higher priority takes it and says who lost it");
    check(table.hand_over("portal:1", 3, 4, 20) && table.of(4).size() == 1 && table.of(3).empty(),
          "it can be handed over");
    table.expire(20);
    check(table.size() == 0 && table.reserve(held("portal:1", 2, 30), 21, &holder, &lost), "it ends by itself");
    check(!table.reserve(held("portal:2", 2, 20), 21, &holder, &lost), "one that is over is not given");
}

void token_tests()
{
    const CoverFireSettings& set = shipped().fire;
    TokenPool pool;
    TokenFacts facts;
    facts.strength = 4;
    const std::size_t room = static_cast<std::size_t>(std::max(1.0, std::floor(4 * set.move_share)));
    std::size_t given = 0;
    for (Handle who = 1; who <= 4; ++who)
        given += pool.take(set, who, 1, Token::move, facts, 0) ? 1 : 0;
    check(given == room && pool.count(Token::move, 1) == room, "only a part of an element moves at once");
    check(pool.take(set, 9, 2, Token::move, facts, 0), "another element has its own turns");
    pool.drop(1, Token::move);
    check(pool.take(set, 4, 1, Token::move, facts, 0), "a turn given back goes to the next");
    pool.expire(set.token_life + 1);
    check(pool.count(Token::move, 1) == 0, "a turn ends by itself");

    TokenFacts open = facts;
    open.held_down = false;
    check(!pool.take(set, 1, 1, Token::move, open, 20), "nobody moves while the enemy is not held down");
    open.strength = 1;
    check(pool.take(set, 1, 1, Token::move, open, 20), "a man alone waits for nobody");
    facts.neighbour = 1;
    check(!pool.take(set, 2, 1, Token::move, facts, 20), "2 men side by side do not move together");
    facts.neighbour = kNoHandle;
    facts.share = 0;
    TokenPool narrow;
    check(narrow.take(set, 1, 1, Token::reload, facts, 0) && !narrow.take(set, 2, 1, Token::reload, facts, 0),
          "1 man always may, and then no other");
    facts.empty = true;
    check(narrow.take(set, 2, 1, Token::reload, facts, 0), "an empty magazine is reloaded at once");
}

void fire_tests()
{
    const CoverFireSettings& set = shipped().fire;
    const auto longest = [&](const std::vector<Shooter>& men, double tick, bool& keeps) {
        FireSchedule fire;
        Random dice(11);
        double worst = 0;
        fire.begin(FireMode::sustain, 0);
        keeps = true;
        for (double now = 0; now < 60; now += tick)
        {
            fire.update(set, men, now, dice);
            worst = std::max(worst, fire.silent(now));
            keeps = keeps && fire.keeps_bound();
        }
        return worst;
    };
    std::vector<Shooter> men(3);
    for (std::size_t i = 0; i < men.size(); ++i)
    {
        men[i].who = static_cast<Handle>(i + 1);
        men[i].burst = 1;
        men[i].rest = 2;
        men[i].can_fire = true;
    }
    bool keeps = false;
    check(longest(men, 0.05, keeps) <= set.sustain.silence && keeps, "3 men leave no long gap in the covering fire");
    check(longest(men, 0.5, keeps) <= set.sustain.silence && keeps, "the bound holds at a slow tick as well");
    std::vector<Shooter> one(1, men[0]);
    one[0].rest = 30;
    longest(one, 0.1, keeps);
    check(!keeps, "1 slow weapon says that it cannot keep the bound");
    one[0].can_fire = false;
    FireSchedule fire;
    Random dice(1);
    fire.begin(FireMode::sustain, 0);
    fire.update(set, one, 0, dice);
    check(!fire.keeps_bound(), "nobody who can shoot is no covering fire");

    // How early the second man of 2 begins, by the share of his burst that may overlap.
    std::vector<Shooter> two(men.begin(), men.begin() + 2);
    two[0].rest = two[1].rest = 0;
    const double burst = two[0].burst * set.sustain.burst_share;
    const auto early = [&](double share) {
        CoverFireSettings how = set;
        how.overlap = burst * 0.3;
        how.overlap_share = share;
        FireSchedule pair;
        Random luck(3);
        pair.begin(FireMode::sustain, 0);
        pair.update(how, two, 0, luck);
        FireSlot one_slot = pair.slot(two[0].who, 0), other = pair.slot(two[1].who, 0);
        if (other.begin < one_slot.begin)
            std::swap(one_slot, other);
        return one_slot.end - other.begin;
    };
    check(is_near(early(0), 0, 1e-6) && is_near(early(0.25), burst * 0.25, 1e-6),
          "bursts overlap by the share the settings allow");
}

void repeat_tests()
{
    // Men who hold and shoot get the same orders every few seconds.
    bool once = true, repeats = false;
    for (int men = 1; men <= 6; ++men)
    {
        Scene scene(men);
        scene.fight();
        scene.run(120);
        std::map<std::string, int> all, news;
        for (const Event& event : scene.events)
            if (kind_matches(event.kind, "order.") && event.number("insists", 0) <= 0)
            {
                ++all[event.kind];
                news[event.kind] += event.number("news", 1) > 0 ? 1 : 0;
            }
        for (const auto& [kind, count] : all)
        {
            repeats = repeats || count > 10;
            once = once && news[kind] <= (men == 1 ? 0 : 3);
        }
    }
    check(repeats && once, "an order that repeats what the men do already is marked as no news");

    // 1 man of a pair keeps dropping out, so the same gap opens again and again.
    Scene scene(2);
    scene.fight();
    for (EnemyPicture& enemy : scene.picture.enemies)
        enemy.visible = true;
    std::string error;
    scene.core.force_fire(scene.squad, "sustain", scene.now, error);
    for (int i = 0; i < 60; ++i)
    {
        for (MemberPicture& man : scene.picture.members)
            man.reloading = i % 2 == 1;
        scene.run(1);
    }
    int gaps = 0;
    for (const Event& event : scene.events)
        gaps += event.kind == "squad.fire_gap" ? 1 : 0;
    check(gaps == 1, "a gap that opens and closes is told once");
}

void places_tests()
{
    check(is_near(yaw_between({0, 0, 0}, {0, 10, 0}), 90, 1e-6), "a direction is measured in degrees");
    check(is_near(angle_share({0, 0, 0}, {10, 0, 0}, {0, 10, 0}), 1, 1e-6) &&
              is_near(angle_share({0, 0, 0}, {10, 0, 0}, {20, 0, 0}), 0, 1e-6),
          "fire from 2 sides counts by its angle");
    Vec3 point;
    check(resource_point(point_resource({1.4f, -2, 300}), point) && point.x == 1 && point.y == -2 && point.z == 300,
          "a point comes back from its name");
    check(!resource_point("point:1:2", point) && !resource_point("node:1", point), "a wrong name is no point");
    unsigned long long cover = 0;
    check(resource_cover("cover:42", cover) && cover == 42 && !resource_cover("node:42", cover),
          "a cover spot is known by its name");
    PlaceRow row;
    const Vec3 threat{1000, 0, 0};
    row.toward = 0.5;
    check(is_near(search_centre(row, {}, &threat).x, 500, 0.1), "half way to the threat");
    row.toward = -1;
    check(search_centre(row, {}, &threat).x < 0, "and away from it");
}

void coordinator_tests()
{
    bool planned = true;
    for (int men = 1; men <= 20; ++men)
    {
        Scene scene(men);
        scene.fight();
        scene.run(10);
        planned = planned && scene.seen("squad.plan");
    }
    check(planned, "squads of 1 to 20 men find a plan in a fight");

    Scene quiet(6);
    quiet.fight();
    quiet.run(60);
    check(!quiet.seen("morale.breaking") && !quiet.seen("morale.panic") && !quiet.seen("squad.collapse"),
          "nobody breaks in a fight in which nothing happens to them");

    Scene scene(5);
    check(scene.view().leader == 1 && scene.view().command == CommandState::led, "the captain leads");
    scene.fight();
    scene.run(5);
    scene.kill(1);
    scene.run(20);
    const std::size_t gap = scene.first("squad.command_gap");
    const std::size_t down = scene.first("casualty.leader_down");
    const std::size_t taking = scene.first("succession.taking_command");
    check(down < gap && gap < taking && taking < scene.events.size(),
          "the leader falls, the squad notices, is without orders, and the next 1 speaks up");
    check(scene.view().command == CommandState::led && scene.view().leader != 1 && scene.view().leader != kNoHandle,
          "the squad goes on under him");

    Scene pair(2);
    pair.fight();
    pair.run(3);
    pair.kill(2);
    pair.run(40);
    const std::size_t call = pair.first("status.call"), alone = pair.first("casualty.last_survivor");
    check(call < alone && alone < pair.events.size(), "the last man asks before he believes that he is alone");

    Scene told(3);
    Order order;
    order.squad = told.squad;
    order.verb = "hold";
    order.position = {200, 200, 0};
    order.has_position = true;
    const std::uint64_t id = told.core.give_order(order, told.now);
    Order heard;
    check(id != 0 && !told.core.order_for(2, told.now, heard), "an order is not followed before it was heard");
    told.run(4);
    bool all = true;
    for (Handle who = 1; who <= 3; ++who)
        all = all && told.core.order_for(who, told.now, heard) && heard.verb == "hold";
    check(all && told.view().plan.empty(), "an order from outside reaches everybody and holds");
    check(told.core.give_order(Order{}, told.now) == 0, "an order for nobody is not given");
}

constexpr double kFuse = 3; // seconds from the throw to the burst in OpenWorld

void share_tests()
{
    // Who may shoot.
    const std::vector<TargetView> one{{kEnemy, 1}};
    std::vector<ShooterView> men;
    for (Handle who = 1; who <= 4; ++who)
        men.push_back({who, {0.5}, kNoHandle});
    TargetSettings how = shipped().targets;
    how.shooters = 0.5;
    how.least_shooters = 1;
    std::vector<std::size_t> shots = assign_targets(how, one, men);
    check(std::count(shots.begin(), shots.end(), std::size_t{0}) == 2, "against 1 enemy only the allowed share shoots");
    how.shooters = 0;
    men[3].first = true;
    shots = assign_targets(how, one, men);
    check(shooters_allowed(0, 4, 1) == 1 && shooters_allowed(0, 4, 3) == 3 && std::count(shots.begin(), shots.end(), std::size_t{0}) == 1 && shots[3] == 0,
          "1 man always may, and he is the one who was told to");

    const CoverFireSettings& fire = shipped().fire;
    TokenFacts facts;
    facts.strength = 4;
    facts.share = 0.5;
    TokenPool pool;
    check(!pool.take(fire, 1, 1, Token::shoot, facts, 0), "without a target there is no turn to shoot");
    facts.target = kEnemy;
    check(pool.take(fire, 1, 1, Token::shoot, facts, 0) && pool.take(fire, 2, 2, Token::shoot, facts, 0) &&
              !pool.take(fire, 3, 1, Token::shoot, facts, 0),
          "the turns to shoot at 1 enemy are counted over the whole squad");
    TokenPool slow;
    facts.rate = 0.3;
    facts.most_rate = 0.5;
    check(slow.take(fire, 1, 1, Token::shoot, facts, 0) && !slow.take(fire, 2, 1, Token::shoot, facts, 0),
          "nobody goes down faster than the difficulty allows");
    TokenPool native;
    facts.least = 3;
    check(native.take(fire, 1, 1, Token::shoot, facts, 0) && native.take(fire, 2, 1, Token::shoot, facts, 0) &&
              native.take(fire, 3, 1, Token::shoot, facts, 0) && !native.take(fire, 4, 1, Token::shoot, facts, 0),
          "but as many as the game itself lets attack always have their turn");

    // Points in time.
    check(!solve_times(2, {{0, 1, 5, kForbidden}, {0, 1, 0, 3}}).holds, "times that contradict each other are noticed");
    const Schedule plan = time_arrival({{5, 0}, {2, 0}}, 4);
    check(plan.slack.size() == 2 && is_near(plan.slack[0], 4, 1e-6) && is_near(plan.slack[1], 4, 1e-6),
          "each element knows how late it may start");

    // The ground a plan is played on: 0 to 3 straight through the open by 1, or unseen around by 2.
    PlayedGround ground;
    ground.regions.resize(4);
    ground.regions[0].ways = {{1, 1}, {2, 2}};
    ground.regions[1].ways = {{3, 1}};
    ground.regions[2].ways = {{3, 2}};
    ground.regions[3].enemy = 1;
    ground.regions[3].seen = {0, 1, 0, 0};
    check(played_way(ground, false, false, 10) == std::vector<std::size_t>({0, 1, 3}), "a push takes the short way");
    check(played_way(ground, true, false, 10) == std::vector<std::size_t>({0, 2, 3}), "a flank takes the unseen way");

    double yaw = 0, half = 45;
    check(narrow_flank(yaw, half, 40, 20) && is_near(yaw, 32.5, 1e-6) && is_near(half, 12.5, 1e-6),
          "a flank goes where the enemy is not looking");
    yaw = 0;
    half = 45;
    check(!narrow_flank(yaw, half, 180, 20), "and is left as it was when he looks everywhere on that side");
}

void choice_tests()
{
    const PlanSettings& set = shipped().planning;
    const PlanMemory fresh;
    Facts facts{{"inf", 0.9}, {"cov", 0.8}, {"ang", 0.8}, {"rts", 3}, {"win", 0.7}, {"str", 1}, {"men", 5}, {"sta", 1}};
    PlanQuestion ask;
    ask.facts = &facts;
    ask.state = "combat";
    ask.men = 5;
    const PlanTemplate& flank = *set.plan("base_of_fire_and_flank");
    double plain = 0, liked = 0;
    ask.tuning = [](std::string_view) { return 1.0; };
    const bool first = score_plan(set, flank, ask, fresh, plain);
    ask.tuning = [](std::string_view key) { return key == "flank_weight" ? 2.0 : 1.0; };
    check(first && score_plan(set, flank, ask, fresh, liked) && liked > plain,
          "a squad that likes to flank does so more");
    ask.tuning = {};
    ask.learned = [](std::string_view) { return 0.5; };
    check(score_plan(set, flank, ask, fresh, liked) && liked < plain, "what failed against these players counts less");
    ask.learned = {};
    double holds = 0, moves = 0;
    facts["will_hold"] = 1;
    score_plan(set, flank, ask, fresh, holds);
    facts["will_hold"] = 0;
    score_plan(set, flank, ask, fresh, moves);
    check(holds > plain && plain > moves, "what is not known of a player speaks neither for a plan nor against it");
    facts["fle"] = 1;
    facts["pur"] = 0;
    double worth = 0;
    const PlanTemplate& chase = *set.plan("pursue");
    check(!score_plan(set, chase, ask, fresh, worth), "a pursuit that went on for too long is not begun");
    facts["pur"] = 1;
    check(score_plan(set, chase, ask, fresh, worth) && !chase.keeps.empty(), "else it is, and it has an end");
    const std::vector<const PlanTemplate*> alone = set.triggered("last_survivor");
    check(alone.size() == 4 && std::all_of(alone.begin(), alone.end(),
                                           [](const PlanTemplate* way) { return !way->pick.empty(); }),
          "the last man falls back, hides, fights or gives up");

    std::vector<Candidate> men(4);
    for (std::size_t i = 0; i < men.size(); ++i)
    {
        men[i].who = static_cast<Handle>(i + 1);
        men[i].noticed = i == 2 ? 0.0 : 1.0;
    }
    const std::vector<std::size_t> roles = assign_roles(flank, size_roles(flank, 4), men, 0);
    check(roles.size() == 4 && roles[2] != kUnassigned && flank.roles[roles[2]].name == "flanker",
          "the man the enemy does not know of is the flanker");
}

// The first event of that kind with that value of a text, null when there is none.
const Event* event_with(const Scene& scene, std::string_view kind, std::string_view name, std::string_view value)
{
    const auto at = std::find_if(scene.events.begin(), scene.events.end(), [&](const Event& event) {
        return kind_matches(event.kind, kind) && event.text(name) == value;
    });
    return at != scene.events.end() ? &*at : nullptr;
}

// Lets a squad of 6 run a plan from its first step to its last.
void play(Scene& scene, std::string_view plan)
{
    std::string error;
    scene.fight();
    scene.step(0.1);
    if (!scene.core.force_plan(scene.squad, plan, scene.now, error))
        std::printf("  %s\n", error.c_str());
    for (double end = scene.now + 90; scene.now < end && !event_with(scene, "squad.plan_end", "plan", plan);)
        scene.step(0.1);
}

void shape_tests()
{
    for (const char* const id : {"base_of_fire_and_flank", "pincer", "pin_and_converge", "suppress_and_flush",
                                 "take_and_hold_high_ground", "attack_enemy_on_high_ground"})
    {
        Scene scene(6);
        play(scene, id);
        const PlanTemplate& plan = *shipped().planning.plan(id);
        const Event* const end = event_with(scene, "squad.plan_end", "plan", id);
        check(end && end->text("reason") == "done", (std::string(id) + " runs to its end").c_str());
        bool ordered = true;
        const Event* before = nullptr;
        for (const PlanStep& step : plan.steps)
        {
            const auto at = std::find_if(scene.events.begin(), scene.events.end(), [&](const Event& event) {
                return kind_matches(event.kind, "order.") && event.text("plan") == id && event.text("step") == step.id;
            });
            const Event* const now = at != scene.events.end() ? &*at : nullptr;
            ordered = ordered && now && (!before || before < now);
            before = now;
        }
        check(ordered, (std::string(id) + " gives the orders of every step in turn").c_str());
    }

    Scene pincer(6);
    play(pincer, "pincer");
    const Event* const left = event_with(pincer, "order.flank", "role", "left");
    const Event* const right = event_with(pincer, "order.flank", "role", "right");
    check(left && right && left->text("place") != right->text("place") && left->text("intent") == kStealthIntent,
          "a pincer goes around both sides, and quietly");
    check(event_with(pincer, "order.suppress", "role", "fix") && pincer.seen("squad.flank"),
          "while others hold the enemy down, and whether it worked is told");

    // The grenade goes off before anybody is there.
    Scene flush(6);
    play(flush, "suppress_and_flush");
    const auto sets_off = [&](std::string_view role, std::string_view verb) {
        const auto at = std::find_if(flush.events.begin(), flush.events.end(), [&](const Event& event) {
            return event.kind == "squad.order_active" && event.text("role") == role && event.text("verb") == verb;
        });
        return at != flush.events.end() ? &*at : nullptr;
    };
    const Event* const thrown = sets_off("thrower", "grenade");
    const Event* const rush = sets_off("rush", "advance");
    check(thrown && rush && rush->time - thrown->time > kFuse / 2, "who goes in starts so that the burst comes first");

    // A push waits for its moment, but not for ever.
    const auto waited = [](double reloading) {
        Scene scene(6);
        scene.fight();
        scene.picture.enemies[0].reloading = reloading;
        std::string error;
        scene.step(0.1);
        scene.core.force_plan(scene.squad, "pincer", scene.now, error);
        scene.run(60);
        const Event* const step = event_with(scene, "squad.step", "step", "close_in");
        const Event* const go = event_with(scene, "order.advance", "step", "close_in");
        return step && go ? go->time - step->time : -1.0;
    };
    const double calm = waited(0), opening = waited(1);
    check(opening >= 0 && opening < 0.5 && calm > 1, "the last push begins at once when the enemy reloads");

    // Nobody has to wait for a role that nobody fills.
    Scene single(1);
    play(single, "regroup");
    const Event* const end = event_with(single, "squad.plan_end", "plan", "regroup");
    check(end && end->text("reason") == "done" && !single.seen("squad.repair"), "an empty role is not waited for");

    Scene ambush(4);
    ambush.fight();
    ambush.picture.enemies[0].visible = false;
    ambush.picture.enemies[0].threat.certainty = 0.6;
    ambush.picture.state = "search";
    ambush.core.bias(ambush.squad, {{"ambush", 100.0}});
    ambush.run(8);
    check(ambush.view().plan == "ambush" && ambush.view().step == "wait", "an ambush lies in wait");
    ambush.picture.enemies[0].visible = true;
    ambush.picture.enemies[0].threat.position = {300, 0, 0};
    ambush.picture.state = "combat";
    ambush.run(2);
    const Event* const sprung = event_with(ambush, "order.", "step", "spring");
    check(sprung && sprung->text("plan") == "ambush", "and contact springs it instead of breaking it off");
}

void feature_tests()
{
    Scene scene(5);
    scene.picture.members[0].weapon.grenades = 1;
    scene.fight();
    scene.run(3);
    const SquadView view = scene.view();
    std::size_t on_him = 0;
    bool turns = true, known = true;
    for (Handle who = 1; who <= 5; ++who)
    {
        const bool his = scene.core.target_of(who) == kEnemy;
        on_him += his ? 1 : 0;
        turns = turns && scene.core.take_token(who, Token::shoot, scene.now) == his;
        known = known && (!his || scene.core.fire_slot(who, scene.now).target == kEnemy);
    }
    check(on_him == shooters_allowed(view.shooters, 5, shipped().targets.least_shooters) && on_him < 5,
          "the attacker limit holds against a single player");
    check(turns, "who has a target gets a turn to shoot, and nobody without one");
    check(known, "and he knows his target also when it is not his burst");

    {
        // Recorded in a fight of 4 Spectres against 1 player: 3 had him as a target, and the 4th waited 3 s and
        // longer for a turn although one of the 3 had given his back.
        Scene four(4);
        four.fight();
        four.run(3);
        Handle left = kNoHandle;
        for (Handle who = 1; who <= 4; ++who)
            if (four.core.target_of(who) == kNoHandle)
                left = who;
            else
                four.core.take_token(who, Token::shoot, four.now);
        const Handle other = left == 1 ? 2 : 1;
        check(left != kNoHandle && !four.core.take_token(left, Token::shoot, four.now, kEnemy),
              "with every turn taken the man left over waits");
        four.core.drop_token(other, Token::shoot);
        check(!four.core.take_token(left, Token::shoot, four.now), "who shoots at nobody needs no turn");
        check(four.core.take_token(left, Token::shoot, four.now, kEnemy), "he takes the turn another gives back");
        check(!four.core.take_token(other, Token::shoot, four.now), "and no more than before shoot at once");
        four.core.drop_token(left, Token::shoot);
        check(four.core.take_token(other, Token::shoot, four.now), "then it is the other's again");
    }

    const auto fact_of = [&](const Scene& from, std::string_view name) {
        const Facts* const facts = from.core.features(from.squad);
        return facts ? fact(*facts, name) : -1.0;
    };
    check(fact_of(scene, "grn") == 0, "no grenade in the first seconds of a fight");
    scene.run(scene.core.tuning(scene.squad, "first_grenade_delay_s", 0));
    check(fact_of(scene, "grn") == 1, "then 1 may be thrown");
    scene.core.thrown(1, kFuse, scene.now);
    scene.step(0.1);
    check(fact_of(scene, "grn") == 0, "and the next has to wait");

    Scene hunt(4);
    hunt.fight();
    const auto flee = [&](double seconds) {
        for (double end = hunt.now + seconds; hunt.now < end;)
        {
            hunt.picture.enemies[0].threat.position.x += 30;
            hunt.step(0.1);
        }
    };
    flee(3);
    check(fact_of(hunt, "pur") == 1, "an enemy who runs is followed");
    flee(hunt.core.tuning(hunt.squad, "pursuit_s", 0) + 1);
    check(fact_of(hunt, "pur") == 0, "but not without end");
}

// The enemy's magazine, abilities and habits, and the front, as the squad's choices see them.
void picture_tests()
{
    const auto fact_of = [](const Scene& from, std::string_view name) {
        const Facts* const facts = from.core.features(from.squad);
        const auto found = facts->find(name);
        return found != facts->end() ? found->second : -1.0;
    };
    const auto seen_as = [&](double magazine, double evidence, std::string_view name) {
        Scene scene(4);
        scene.fight();
        scene.picture.enemies[0].magazine = magazine;
        scene.picture.enemies[0].evidence = evidence;
        scene.step(0.1);
        return fact_of(scene, name);
    };
    check(seen_as(0, 1, "opn") == 1 && seen_as(1, 1, "opn") == 0, "an empty magazine is an opening, a full one is not");
    check(seen_as(0, 0, "opn") == 0, "without evidence no reload is expected");
    check(is_near(seen_as(0, 0.5, "opn"), 0.5, 1e-9), "and with little of it only a little");

    // The last push does not wait for the reload itself.
    const auto waited = [](double magazine) {
        Scene scene(6);
        scene.fight();
        scene.picture.enemies[0].magazine = magazine;
        scene.picture.enemies[0].evidence = 1;
        std::string error;
        scene.step(0.1);
        scene.core.force_plan(scene.squad, "pincer", scene.now, error);
        scene.run(60);
        const Event* const step = event_with(scene, "squad.step", "step", "close_in");
        const Event* const go = event_with(scene, "order.advance", "step", "close_in");
        return step && go ? go->time - step->time : -1.0;
    };
    const double full = waited(1), empty = waited(0);
    check(empty >= 0 && empty < 0.5 && full > 1, "the last push begins when a reload is expected");

    const auto ability = [&](bool seen) {
        Scene scene(4);
        scene.fight();
        scene.picture.enemies[0].ability_ready = 1;
        scene.picture.enemies[0].ability_seen = seen;
        scene.picture.enemies[0].evidence = 1;
        scene.step(0.1);
        return fact_of(scene, "abl");
    };
    check(ability(true) == 1 && ability(false) == -1, "only an ability that was seen counts");

    Scene habits(4);
    habits.fight();
    habits.picture.enemies[0].habits = {{"cover_low", 0.75}};
    habits.step(0.1);
    check(is_near(fact_of(habits, "habit_cover_low"), 0.75, 1e-9), "a habit is a fact for the choice of a plan");

    // What each fact does to a plan.
    const PlanSettings& set = shipped().planning;
    const auto worth = [&](std::string_view plan, std::string_view name, double value) {
        const PlanMemory fresh;
        Facts facts{{"inf", 0.9}, {"cov", 0.8}, {"ang", 0.8}, {"rts", 3}, {"win", 0.7}, {"str", 0.6},
                    {"men", 6},   {"sta", 1},   {"bkp", 1},   {"psh", 0.2}, {"opn", 0.4}};
        facts[std::string(name)] = value;
        PlanQuestion ask;
        ask.facts = &facts;
        ask.state = "combat";
        ask.men = 6;
        double out = 0;
        check(score_plan(set, *set.plan(plan), ask, fresh, out), (std::string(plan) + " can be chosen").c_str());
        return out;
    };
    check(worth("base_of_fire_and_flank", "abl", 1) < worth("base_of_fire_and_flank", "abl", 0) &&
              worth("pincer", "abl", 1) < worth("pincer", "abl", 0),
          "nobody likes to walk into an ability that is ready");
    check(worth("pincer", "habit_ability_area", 1) < worth("pincer", "habit_ability_area", 0) &&
              worth("base_of_fire_and_flank", "habit_cover_low", 1) >
                  worth("base_of_fire_and_flank", "habit_cover_low", 0),
          "habits speak for one plan and against another");
    check(worth("base_of_fire_and_flank", "gap", 1) > worth("base_of_fire_and_flank", "gap", 0) &&
              worth("hold_for_backup", "lin", 1) > worth("hold_for_backup", "lin", 0) &&
              worth("fight_on", "lin", 1) < worth("fight_on", "lin", 0),
          "a gap invites, a strong front is held and a thin one is reinforced");

    // The places.
    SquadGlueSettings glue;
    Problems problems;
    read_squad_glue(shipped_text(), shipped(), glue, problems);
    const PlaceRow& flank = glue.places.at("flank");
    const Vec3 squad{0, 0, 0}, threat{1000, 0, 0};
    const auto side = [&](const Facts& known, int element, int variant) {
        return flank_yaw(flank, squad, threat, flank_turn(flank_lean(flank, known), element, variant));
    };
    const Facts left{{"peek_left", 0.6}}, right{{"peek_right", 0.6}};
    PlaceRow sided = flank;
    sided.side = 1;
    const double left_yaw = flank_yaw(sided, squad, threat, 0);
    sided.side = -1;
    const double right_yaw = flank_yaw(sided, squad, threat, 0);
    check(is_near(side(left, 1, 0), left_yaw, 1e-6) && is_near(side(left, 2, 0), left_yaw, 1e-6) &&
              is_near(side(right, 1, 0), right_yaw, 1e-6) && is_near(side(right, 2, 0), right_yaw, 1e-6),
          "the flank goes round the side the enemy does not look round");
    check(is_near(side(left, 1, 1), right_yaw, 1e-6), "and the other side when that did not work");
    check(!is_near(side({}, 1, 0), side({}, 2, 0), 1), "without a habit every element takes a side of its own");

    std::vector<FrontSpot> front(3);
    front[0].own = 2, front[0].enemy = 1, front[0].enemy_beyond = 6;
    front[1].own = 9, front[1].enemy = 1, front[1].enemy_beyond = 9;
    front[2].own = 3, front[2].enemy = 1, front[2].enemy_beyond = 1;
    check(rank_front(front, "strong").front() == 1 && rank_front(front, "thin").front() == 0 &&
              rank_front(front, "gap").front() == 2,
          "the front is held where it is strong, reinforced where it is thin and crossed where the enemy is weak");
    Facts facts;
    front_facts({}, facts);
    check(facts.empty(), "without a front nothing is said about it");
    front_facts(front, facts);
    check(is_near(fact(facts, "gap"), 0.75, 1e-9) && is_near(fact(facts, "lin"), 2.0 / 3, 1e-9),
          "the front tells its gap and its weakest stretch");
    check(cheapest_first({2, 0, 1, 0}) == std::vector<std::size_t>({1, 3, 2, 0}),
          "ways that cost the same stay in their order");
}

// 1 squad shares its work: a decoy for the flank, and an answer to what may happen.
void share_out_tests()
{
    const auto flank = [](double noticed, Handle& decoy, bool& draws) {
        Scene scene(6);
        scene.picture.members[3].noticed = noticed;
        scene.fight();
        std::string error;
        scene.step(0.1);
        scene.core.force_plan(scene.squad, "base_of_fire_and_flank", scene.now, error);
        decoy = kNoHandle;
        draws = false;
        for (double end = scene.now + 40; scene.now < end;)
        {
            scene.step(0.1);
            for (Handle who = 1; who <= 6; ++who)
            {
                MemberView view;
                if (!scene.core.view(who, scene.now, view) || !view.draws_attention)
                    continue;
                decoy = decoy == kNoHandle ? who : decoy;
                draws = draws || view.role == "decoy";
            }
        }
        const Event* const step = event_with(scene, "squad.step", "step", "flank");
        const Event* const go = event_with(scene, "order.flank", "step", "flank");
        return step && go ? go->time - step->time : -1.0;
    };
    Handle decoy = kNoHandle, other = kNoHandle;
    bool draws = false, still = false;
    const double watched = flank(0.9, decoy, draws), missed = flank(0.2, other, still);
    check(decoy == 4 && other == 4 && draws && still, "the man the enemy looks at most is the decoy");
    check(watched >= 0 && watched < 0.5 && missed > 1, "the flank begins when the enemy looks at the decoy");

    Scene scene(4);
    scene.fight();
    scene.picture.state = "relaxed";
    scene.run(3);
    for (const ReadyAnswer& row : shipped().ready)
    {
        int told = 0, answer = 0;
        for (Handle who = 1; who <= 4; ++who)
        {
            Assignment found;
            told += scene.core.assignment_of(who, row.event, found) ? 1 : 0;
            answer += found.answers ? 1 : 0;
        }
        check(told == 4 && answer > 0 && answer < 4, (row.event + " is answered by some and not by all").c_str());
    }
    Assignment found;
    check(!scene.core.assignment_of(1, "rain", found) && !scene.core.assignment_of(99, "enemy pushes", found),
          "what nobody prepared for is left to each soldier");
    check(scene.view().fire == FireMode::hold, "a prepared answer waits");
    scene.core.override_features(scene.squad, {{"psh", 1.0}});
    scene.step(0.1);
    check(scene.view().fire != FireMode::hold, "and those who answer a push open fire at once");
    scene.core.override_features(scene.squad, {{"psh", 0.0}});
    scene.step(0.1);
    check(scene.view().fire == FireMode::hold, "until it is over");

    // An answer of the look ahead that comes too late counts for nothing.
    // -1: the squad never began to look ahead, 0: the plans are worth what they were, 1: their worth changed.
    const auto moved = [](double late) {
        Scene fight(4);
        fight.world.has_ground = true;
        fight.fight();
        // He looks, decision after decision, until the squad begins to play the fight through. No work in between,
        // so the answer is still out when the worth is read the first time.
        for (int i = 0; i < 1000 && fight.kernel.jobs() == 0; ++i)
        {
            fight.now += shipped().tactics.command.decision;
            fight.kernel.begin_tick(fight.now, -1, -1);
            for (EnemyPicture& enemy : fight.picture.enemies)
                enemy.threat.perceived = fight.now;
            fight.core.look(fight.squad, fight.picture, fight.world, fight.now);
        }
        if (fight.kernel.jobs() == 0)
            return -1;
        const std::vector<PlanScore> before = fight.core.scores(fight.squad, fight.now);
        // Long enough for all of it, and not looked at again.
        for (int i = 0; i < 2000 && fight.kernel.jobs() > 0; ++i)
        {
            fight.kernel.begin_tick(fight.now + late, -1, -1);
            fight.kernel.work();
        }
        if (fight.kernel.jobs() > 0)
            return -1;
        const std::vector<PlanScore> after = fight.core.scores(fight.squad, fight.now);
        bool same = before.size() == after.size();
        for (std::size_t i = 0; same && i < before.size(); ++i)
            same = before[i].plan == after[i].plan && is_near(before[i].utility, after[i].utility, 1e-12);
        return same ? 0 : 1;
    };
    check(moved(0) == 1, "a look ahead that is in on time changes what the plans are worth");
    check(moved(shipped().lookahead.seconds + 1) == 0, "a late look ahead is thrown away");
}

void script_tests()
{
    Scene scene(5);
    Coordinator& core = scene.core;
    const SquadId other = core.create(kTeam, scene.now), foreign = core.create(kTeam + 1, scene.now);
    core.join(other, 20, trait("private"), scene.now);
    core.join(other, 21, trait("private"), scene.now);
    core.join(foreign, 30, trait("private"), scene.now);
    scene.fight();
    scene.step(0.1);
    scene.picture.state = "relaxed";
    scene.step(0.1);

    SquadGlueSettings glue;
    Problems problems;
    read_squad_glue(shipped_text(), shipped(), glue, problems);
    PlaceFinder places(core);
    places.configure(glue);
    Registry registry;
    register_squad(registry, core, &problems);
    // As the glue keeps them: `other` has no name in the engine.
    const SquadBases names{{scene.squad, {kTeam, "alpha"}}, {foreign, {kTeam + 1, "bravo"}}};
    register_squad_names(
        registry, core, [&](std::string_view name, int team) { return squad_named(names, name, team); },
        [&](SquadId squad) { return squad_base(names, squad); }, &problems);
    register_places(registry, core, places, &problems);
    check(problems.empty() && registry.size() > 0, "everything of the squad module registers");

    std::string error;
    const auto say = [&](std::string_view name) {
        return "squad." + std::string(name);
    };
    const auto get = [&](std::string_view name, std::uint64_t who) {
        Value out;
        error.clear();
        if (!registry.get(say(name), who, out, error))
            check(false, (say(name) + " can be read: " + error).c_str());
        return out;
    };
    const auto set = [&](std::string_view name, std::uint64_t who, const Value& in) {
        error.clear();
        const bool good = registry.set(say(name), who, in, error);
        check(good, (say(name) + " can be set " + error).c_str());
    };
    const auto trip = [&](std::string_view name, std::uint64_t who, const Value& in) {
        set(name, who, in);
        check(get(name, who) == in, (say(name) + " reads back").c_str());
    };
    const auto refused = [&](std::string_view name, std::uint64_t who, const Value& in) {
        error.clear();
        check(!registry.set(say(name), who, in, error) && !error.empty(),
              (say(name) + " refuses a wrong value with a reason").c_str());
    };

    // Per soldier.
    for (const char* const name : {"rank", "command_skill", "span_of_control", "team_size", "ack_speed", "composure",
                                   "composure_spread", "panic_resistance", "rally_strength", "rally_radius",
                                   "compliance", "damage_load", "loss_load", "leader_load", "confidence",
                                   "suppression"})
    {
        trip(name, 5, Value::num(0.5));
        refused(name, 5, Value::str("much"));
        refused(name, 999, Value::num(0.5));
    }
    for (const char* const load : {"damage_load", "loss_load", "leader_load", "suppression"})
        trip(load, 5, Value::num(0));
    trip("traits_row", 4, Value::str("senior"));
    refused("traits_row", 4, Value::str("nobody"));
    set("traits", 4, Value::object().set("rank", Value::num(2)));
    check(get("rank", 4) == Value::num(2), "a table changes the traits it names");
    refused("traits", 4, Value::object().set("height", Value::num(2)));
    trip("squad", 5, Value::num(other));
    trip("squad", 5, Value::num(scene.squad));
    refused("squad", 5, Value::num(foreign));
    refused("squad", 5, Value::num(12345));
    trip("element", 2, Value::num(7));
    refused("element", 999, Value::num(7));
    set("is_leader", 2, Value::flag(true));
    scene.run(8);
    check(get("is_leader", 2) == Value::flag(true) && get("leader", scene.squad) == Value::ent(2),
          "who is told to lead leads after a while");
    refused("is_leader", 999, Value::flag(true));
    trip("target", 2, Value::ent(kEnemy));
    trip("target", 2, Value::ent(kNoHandle));
    refused("target", 2, Value::ent(4321));
    trip("sector", 2, Value::vec({5, 6, 7}));
    set("sector", 2, Value());
    refused("sector", 2, Value::num(1));
    set("order", 2, Value::object().set("verb", Value::str("hold")));
    check(get("order", 2).text_or("verb", "") == "hold", "an order can be read back");
    refused("order", 2, Value::object());
    scene.run(3);
    trip("order_state", 2, Value::str("done"));
    refused("order_state", 2, Value::str("accepted"));
    set("tokens", 2, Value::object().set("move", Value::flag(true)));
    check(get("tokens", 2).flag_or("move", false), "a turn can be given");
    set("tokens", 2, Value::object().set("move", Value::flag(false)));
    refused("tokens", 2, Value::object().set("jump", Value::flag(true)));
    const Value spots = Value::array().add(
        Value::object().set("resource", Value::str("node:77")).set("seconds", Value::num(30)));
    set("reservations", 2, spots);
    check(get("reservations", 2).list.size() == 1, "a reservation can be read back");
    refused("reservations", 3, spots);
    set("reservations", 2, Value::array());
    check(get("reservations", 2).list.empty(), "and given back");
    for (const char* const mood : {"broken", "rallied", "pinned", "shaken", "emboldened", "steady"})
        trip("morale", 5, Value::str(mood));
    refused("morale", 5, Value::str("last_survivor"));
    refused("morale", 5, Value::str("happy"));

    // Per squad.
    trip("plan", scene.squad, Value::str("patrol"));
    refused("plan", scene.squad, Value::str("dance"));
    const PlanTemplate& patrol = *shipped().planning.plan("patrol");
    trip("step", scene.squad, Value::str(patrol.steps.back().id));
    refused("step", scene.squad, Value::str("dance"));
    trip("role", 3, Value::str(patrol.roles.front().name));
    refused("role", 3, Value::str("dancer"));
    set("roles", scene.squad,
        Value::array().add(Value::object().set("soldier", Value::ent(3)).set("element", Value::num(4))));
    check(get("element", 3) == Value::num(4) && get("roles", scene.squad).list.size() == 5, "roles are given by list");
    refused("roles", scene.squad, Value::array().add(Value::object().set("soldier", Value::ent(30))));
    trip("aggression", scene.squad, Value::num(0.5));
    refused("aggression", scene.squad, Value::num(5));
    trip("difficulty", scene.squad, Value::num(0.7));
    refused("difficulty", scene.squad, Value::num(-1));
    trip("pressure", scene.squad, Value::num(0.5));
    refused("pressure", scene.squad, Value::num(2));
    trip("backup", scene.squad, Value::num(1));
    refused("backup", scene.squad, Value::num(9));
    set("fire_mode", scene.squad, Value::str("sustain"));
    trip("fire_mode", scene.squad, Value::str("hold"));
    set("fire_mode", scene.squad, Value::str(""));
    refused("fire_mode", scene.squad, Value::str("wild"));
    trip("plan_bias", scene.squad, Value::object().set("patrol", Value::num(0.5)));
    refused("plan_bias", scene.squad, Value::object().set("dance", Value::num(0.5)));
    set("features", scene.squad, Value::object().set("cov", Value::num(0.3)));
    check(is_near(get("features", scene.squad).number_or("cov", 0), 0.3, 1e-9) &&
              get("fixed_features", scene.squad) == Value::object().set("cov", Value::num(0.3)),
          "a feature can be fixed");
    refused("features", scene.squad, Value::object().set("cov", Value::str("much")));
    set("features", scene.squad, Value::object());
    set("leader", scene.squad, Value::ent(1));
    refused("leader", scene.squad, Value::ent(30));
    scene.run(8);
    check(get("leader", scene.squad) == Value::ent(1), "the leader can be named");
    Value crew = Value::array();
    for (Handle who = 1; who <= 4; ++who)
        crew.add(Value::ent(who));
    trip("members", scene.squad, crew);
    check(get("squad", 5).number != scene.squad, "who is left out forms a squad of his own");
    crew.add(Value::ent(5));
    trip("members", scene.squad, crew);
    refused("members", scene.squad, Value::array());
    refused("members", scene.squad, Value::array().add(Value::ent(30)));

    // What can only be read says why.
    for (const char* const name : {"load", "break_chance", "morale_since", "effect", "fire_slot"})
    {
        get(name, 2);
        refused(name, 2, Value::num(1));
    }
    for (const char* const name : {"fixed_features", "scores", "state", "team", "command", "plan_progress",
                                   "last_repair", "fire", "condition", "moment", "challenge"})
    {
        get(name, scene.squad);
        refused(name, scene.squad, Value::num(1));
    }
    for (const char* const name : {"count", "reservation_count"})
    {
        get(name, 0);
        refused(name, 0, Value::num(1));
    }

    // Queries and commands.
    Value out;
    const auto works = [&](std::string_view name, const Value& args) {
        error.clear();
        const bool good = registry.call(say(name), args, out, error);
        check(good, (say(name) + " works " + error).c_str());
    };
    const auto fails = [&](std::string_view name, const Value& args) {
        error.clear();
        check(!registry.call(say(name), args, out, error) && !error.empty(),
              (say(name) + " refuses with a reason").c_str());
    };
    const auto own = [&] { return Value::object().set("squad", Value::num(scene.squad)); };
    const auto unknown = [&] { return Value::object().set("squad", Value::num(12345)); };
    works("squads", Value::object());
    check(out.list.size() == 3, "all squads are listed");
    const auto called = [&](const std::string& name, int team) {
        return Value::object().set("name", Value::str(name)).set("team", Value::num(team));
    };
    works("by_name", called("alpha", kTeam));
    check(out == Value::num(scene.squad), "a squad is found by its name on the map");
    works("by_name", called(span_name("Alpha", 1), kTeam));
    check(out == Value::num(scene.squad), "a further engine squad of a group leads to the same squad");
    works("by_name", called("bravo", kTeam));
    check(out == Value::num(0), "the name of a squad of the other side finds nothing");
    works("by_name", called("nobody", kTeam));
    check(out == Value::num(0), "a name no squad has finds nothing");
    fails("by_name", Value::object().set("name", Value::str("alpha")));
    works("name_of", own());
    check(out == Value::str("alpha"), "a squad tells its name on the map");
    works("name_of", Value::object().set("squad", Value::num(other)));
    check(out == Value::str(""), "a squad without a name tells an empty one");
    fails("name_of", unknown());
    works("plans", Value::object());
    check(out.list.size() == shipped().planning.plans.size(), "all plans are listed");
    works("tuning", own().set("key", Value::str("backup_threshold")));
    fails("tuning", own().set("key", Value::str("nothing")));
    const auto spot = [&](Handle who) {
        return Value::object().set("soldier", Value::ent(who)).set("resource", Value::str("node:9"));
    };
    const auto prepared = [&](Handle who, const char* event) {
        return Value::object().set("soldier", Value::ent(who)).set("event", Value::str(event));
    };
    works("assignment", prepared(2, "enemy pushes"));
    check(out.get("answers") && out.get("shared") && out.get("spot"), "a script reads who answers what");
    fails("assignment", prepared(2, "rain"));
    fails("assignment", prepared(99, "enemy pushes"));
    works("reserve", spot(2).set("seconds", Value::num(20)));
    fails("reserve", spot(3).set("seconds", Value::num(20)));
    works("conflict", spot(3));
    check(out == Value::ent(2), "the conflict names the holder");
    works("release", spot(2));
    works("conflict", spot(3));
    check(out == Value::ent(kNoHandle), "a released spot is free");
    const auto turn = [&](const char* token) {
        return Value::object().set("soldier", Value::ent(2)).set("token", Value::str(token));
    };
    works("grant_token", turn("move"));
    works("release_token", turn("move"));
    fails("grant_token", turn("jump"));
    works("set_patrol", own().set("points", Value::array().add(Value::vec({1, 2, 3}))));
    fails("set_patrol", own().set("points", Value::array().add(Value::num(1))));
    works("patrol_way", own());
    check(out.list.size() == 1 && out.list[0] == Value::vec({1, 2, 3}), "the way of a patrol reads back");
    works("give_order", own().set("verb", Value::str("hold")).set("seconds", Value::num(5)));
    fails("give_order", unknown().set("verb", Value::str("hold")));
    works("end_orders", own());
    fails("end_orders", unknown());
    works("force_plan", own().set("plan", Value::str("patrol")));
    fails("force_plan", own().set("plan", Value::str("dance")));
    works("abort_plan", own());
    check(get("plan", scene.squad) == Value::str(""), "an ended plan is gone");
    works("do", own().set("what", Value::str("guard")));
    fails("do", own().set("what", Value::str("dance")));
    works("start_search", own());
    works("start_clearing", own());
    works("break_contact", own());
    fails("break_contact", unknown());
    works("trigger", own().set("what", Value::str("contact")));
    fails("trigger", own().set("what", Value::str("dance")));
    works("rally", own());
    fails("rally", own().set("by", Value::ent(3)));
    works("stage", own().set("stage", Value::str("attack")).set("position", Value::vec({500, 0, 0})));
    works("stage", own().set("stage", Value::str("patrol")));
    fails("stage", own().set("stage", Value::str("dance")));
    works("create", Value::object().set("team", Value::num(kTeam)));
    const double made = out.number;
    set("squad", 21, Value::num(made));
    works("merge", Value::object().set("into", Value::num(scene.squad)).set("joining", Value::num(made)));
    fails("merge", Value::object().set("into", Value::num(scene.squad)).set("joining", Value::num(foreign)));
    works("split", own().set("soldiers", Value::array().add(Value::ent(21))));
    check(get("squad", 21) == out, "the split squad has the man");
    fails("split", own().set("soldiers", Value::array()));

    const std::string doc = registry.markdown();
    bool described = true;
    for (const char* const kind : {"squad.plan", "squad.flank", "squad.waits", "squad.command_gap", "squad.fire_gap",
                                   "succession.taking_command", "casualty.last_survivor", "morale.",
                                   "cannot_comply."})
        described = described && doc.find(kind) != std::string::npos;
    check(described, "the events are described");
}

// Who sends out a drone or a tick, and when, with the shipped rows.
// The numbers of 1 man, and how his seniority moves them.
void seniority_tests()
{
    const TacticsSettings& set = shipped().tactics;
    const TraitRow row = trait("private");
    check(same_numbers(personal_traits(set, row, nullptr, {}), row), "nobody knows his seniority: his row counts");
    const double green = 0, veteran = 1;
    check(personal_traits(set, row, &green, {}).command_skill < personal_traits(set, row, &veteran, {}).command_skill,
          "seniority shifts the numbers of the row");

    const auto with = [&](double composure, double surrender) {
        return personal_traits(set, row, nullptr, [=](std::string_view name, double fallback) {
            return name == "composure" ? composure : name == "surrender" ? surrender : fallback;
        });
    };
    const TraitRow junior = with(0, 0.5), senior = with(0.7, 0);
    check(junior.composure == 0 && senior.composure == 0.7, "a number of his own counts instead of the row's");
    // The same load, once for a man who just came and once for one who has seen it all.
    const MoraleContext around;
    const auto broken = [&](const TraitRow& one) {
        Random dice(11);
        int count = 0;
        for (int i = 0; i < 4000; ++i)
        {
            MoraleMind mind;
            mind.begin(one, 0, 0);
            count += mind.loss(shipped().morale, around, 0.4, 1, dice) == MoraleChange::breaking ? 1 : 0;
        }
        return count;
    };
    check(broken(junior) > broken(senior), "under the same load the junior breaks sooner");

    const PlanTemplate* const gives_up = shipped().planning.plan("last_survivor_surrender");
    check(gives_up && gives_up->pick_curves.count("surrender") != 0 &&
              gives_up->pick_curves.at("surrender").at(senior.surrender) == 0 &&
              gives_up->pick_curves.at("surrender").at(junior.surrender) > 0,
          "the junior may give up where the senior never does");
}

// An opponent who cannot fight as he could. The kind is made up: nothing in the squad knows the names.
void vulnerable_tests()
{
    const auto answered = [](std::vector<std::string> answers, bool known_enemy) {
        Scene scene(6);
        scene.fight();
        scene.run(3);
        Weakness weak;
        weak.opponent = known_enemy ? kEnemy : kEnemy + 1;
        weak.kind = "hiccups";
        weak.strength = 1;
        weak.until = scene.now + 6;
        weak.answers = std::move(answers);
        scene.core.vulnerable(scene.squad, weak, scene.world, scene.now);
        scene.step(0.1);
        std::set<std::string> out;
        for (const Event& event : scene.events)
            if (event.kind == "squad.exploits" && event.text("kind") == "hiccups")
                out.insert(std::string(event.text("answer")));
        return out;
    };
    check(answered({}, true).count("press") != 0, "a weakness of a kind nobody wrote down is used at once");
    check(answered({"press"}, true) == std::set<std::string>{"press"}, "only the answers its row allows are given");
    check(answered({"nothing we do"}, true).empty() && answered({}, false).empty(),
          "without a fitting answer or a known opponent nothing is done");

    Scene scene(4);
    scene.fight();
    scene.step(0.1);
    const double before = fact(*scene.core.features(scene.squad), "opn");
    Weakness weak;
    weak.opponent = kEnemy;
    weak.kind = "hiccups";
    weak.strength = 1;
    weak.until = scene.now + 6;
    scene.picture.enemies[0].weak = {weak};
    scene.picture.enemies[0].weak_known = true;
    scene.step(0.1);
    check(fact(*scene.core.features(scene.squad), "opn") > before, "it is an opening for the plans too");
}

// What there is to do can be a matter of the place.
void act_tests()
{
    struct Hiding final : SquadWorld
    {
        bool place(const PlaceWish& wish, PlaceFound& out) override
        {
            out = PlaceFound{};
            out.position = wish.from;
            out.resource = "spot:" + std::to_string(wish.who);
            out.travel = 1;
            if (wish.place == "hiding_place")
                out.verb = "search_gap";
            return true;
        }
        std::vector<Sector> sectors(SquadId) override
        {
            return {};
        }
    };
    Scene scene(4);
    Hiding hiding;
    scene.fight();
    scene.picture.state = "search";
    scene.step(0.1);
    std::string error;
    check(scene.core.force_plan(scene.squad, "clear_area", scene.now, error), "a squad can be told to clear an area");
    bool acts = false;
    for (int i = 0; i < 200 && !acts; ++i)
    {
        scene.now += 0.1;
        scene.kernel.begin_tick(scene.now, -1, -1);
        scene.core.look(scene.squad, scene.picture, hiding, scene.now);
        scene.kernel.deliver(scene.now);
        for (Handle who = 1; who <= 4; ++who)
        {
            Order order;
            acts = acts || (scene.core.answer_of(who, scene.now, &order) != Answer::none &&
                            order.verb == "search_gap" && order.has_position);
        }
    }
    check(acts, "the order says what the place is for");

    SquadGlueSettings glue;
    Problems problems;
    read_squad_glue(shipped_text(), shipped(), glue, problems);
    check(glue.verbs["surrender"].kind == "surrender" && glue.verbs["surrender"].does.empty(),
          "whoever carries out the order to surrender plays it, the squad does not disarm him first");
}

void deploy_tests()
{
    SquadSettings settings;
    SquadGlueSettings glue;
    Problems problems;
    const std::string text = shipped_text();
    read_squad_settings(text, settings, problems);
    read_squad_glue(text, settings, glue, problems);
    std::set<std::string> rows;
    for (const DeployRow& row : glue.deploys)
    {
        rows.insert(row.name);
        check(row.action == (row.name == "heal_drone" ? "medic" : "deploy"),
              "deploy: the healing drone is work of the medic, the rest is not");
    }
    check(rows.count("drone_recon") && rows.count("drone_attack") && rows.count("shield_drone") && rows.count("tick"),
          "deploy: the shipped data lists drones and ticks");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());

    constexpr SquadId squad = 5;
    const DeployCore::Tuning tuning = [&](std::string_view key) { return settings.tactics.aggression.at(0, key, 0); };
    const double delay = settings.tactics.aggression.at(0, "first_deploy_delay_s", 0);
    std::vector<DeployMan> men;
    for (Handle who = 1; who <= 3; ++who)
    {
        DeployMan man;
        man.who = who;
        man.free = who != 1;
        man.seen = who == 2;
        man.cover = who == 2 ? 1 : 0.5;
        man.distance = 900;
        man.can = [](std::string_view) { return true; };
        men.push_back(man);
    }
    Handle who = kNoHandle;
    // The enemy is lost out of sight and most of the squad can fight, so every row has its reason.
    const Facts facts{{"inf", 0.0}, {"sta", 1.0}};
    DeployCore core;
    core.configure(glue.deploys);
    check(core.row("tick") && core.row("tick")->thrown && core.row("drone_recon") && !core.row("nothing"),
          "deploy: a machine is found by its name");
    Registry registry;
    problems.clear();
    Handle asked = kNoHandle;
    bool aimed = false;
    register_deploys(
        registry,
        [&](Handle npc, std::string_view what, const Vec3* at, std::string& error) {
            asked = npc;
            aimed = at != nullptr;
            error = core.row(what) ? "" : "no such machine";
            return error.empty();
        },
        &problems);
    Value args = Value::object();
    args.set("npc", Value::ent(3)).set("what", Value::str("tick"));
    Value answer;
    std::string error;
    check(problems.empty() && registry.call("squad.deploy", args, answer, error) && asked == 3 && !aimed,
          "deploy: a script can ask 1 man for it");
    args.set("what", Value::str("nothing")).set("at", Value::vec({1, 2, 3}));
    check(!registry.call("squad.deploy", args, answer, error) && aimed && error.find("no such machine") != error.npos,
          "deploy: and hears why it did not work");
    check(!core.next(squad, men, tuning, 0, 1, 10, who, &facts), "deploy: nobody does it without a fight");
    core.fight(squad, true, 10);
    check(delay > 0 && !core.next(squad, men, tuning, delay, 1, 10 + delay / 2, who, &facts),
          "deploy: nor in its first seconds");
    double now = 10 + delay;
    const DeployRow* row = core.next(squad, men, tuning, delay, 1, now, who, &facts);
    check(row && who == 3, "deploy: the man nobody shoots at does it, never 1 whose hands are busy");
    check(!core.next(squad, men, tuning, delay, 0, now, who, &facts), "deploy: a difficulty can turn it off");

    // Not before the throw is over 1 way or the other is anybody else asked for the same machine.
    {
        DeployCore waiting = core;
        Handle other = kNoHandle;
        const DeployRow first = *row;
        waiting.begin(squad, first, who, now);
        const DeployRow* const next = waiting.next(squad, men, tuning, delay, 1, now, other, &facts);
        check(!next || next->name != first.name, "deploy: 1 machine of a kind is under way at a time");
        waiting.done(squad, first, who, false, kNoHandle, now);
        const DeployRow* const again = waiting.next(squad, men, tuning, delay, 1, now, other, &facts);
        check(again && again->name == first.name && other != who, "deploy: a throw that failed is no deployment");
    }

    // A refusal is no deployment: another man tries at once, the same man later.
    core.done(squad, *row, who, false, kNoHandle, now);
    row = core.next(squad, men, tuning, delay, 1, now, who, &facts);
    check(row && who != kNoHandle && (row->name != glue.deploys.front().name || who == 2),
          "deploy: after a refusal it is not the same man again");

    // Over a long fight both kinds come, and never more drones at once than the row allows.
    DeployCore longer;
    longer.configure(glue.deploys);
    longer.fight(squad, true, 0);
    std::map<std::string, int> sent;
    std::set<Handle> flying;
    Handle next_machine = 100;
    bool within = true;
    for (now = 0; now < 600; now += 0.25)
    {
        if (static_cast<int>(now * 4) % 480 == 479)
            flying.clear();
        longer.settle([&](Handle one) { return flying.count(one) != 0; }, [](SquadId) { return true; });
        row = longer.next(squad, men, tuning, delay, 1, now, who, &facts);
        if (!row)
            continue;
        ++sent[row->name];
        const Handle made = row->thrown ? kNoHandle : next_machine++;
        if (made != kNoHandle)
            flying.insert(made);
        longer.done(squad, *row, who, true, made, now);
        within = within && (row->live <= 0 || longer.live(squad, row->name) <= row->live);
    }
    check(sent["drone_recon"] >= 3 && sent["drone_attack"] >= 3 && sent["tick"] >= 3 && within,
          "deploy: all kinds are sent out, within their limits");
    check(sent["tick"] <= 1 + 600 * tuning("tick_rate") / 60, "deploy: no more often than the profile says");

    // Without a word on what he is trained for he is no specialist.
    {
        std::vector<DeployMan> plain = men;
        for (DeployMan& man : plain)
            man.can = nullptr;
        DeployCore none;
        none.configure(glue.deploys);
        none.fight(squad, true, 0);
        check(!none.next(squad, plain, tuning, delay, 1, delay + 60, who, &facts),
              "deploy: nobody but the specialists sends machines out");
    }

    // Only who has the ability sends it out, and only for what it is for.
    const auto sent_by = [&](const Facts& now_known, std::string_view ability) {
        std::set<std::string> kinds;
        std::vector<DeployMan> able = men;
        for (DeployMan& man : able)
            man.can = [&, own = man.who](std::string_view one) { return own == 3 && one == ability; };
        DeployCore some;
        some.configure(glue.deploys);
        some.fight(squad, true, 0);
        for (double at = delay; at < delay + 300; at += 0.25)
            if (const DeployRow* const next = some.next(squad, able, tuning, delay, 1, at, who, &now_known))
            {
                kinds.insert(who == 3 ? next->name : "somebody else");
                some.done(squad, *next, who, true, kNoHandle, at);
            }
        return kinds;
    };
    const DeployRow& recon = *std::find_if(glue.deploys.begin(), glue.deploys.end(),
                                           [](const DeployRow& one) { return one.name == "drone_recon"; });
    check(sent_by(facts, recon.needs) == std::set<std::string>{recon.name},
          "deploy: a man sends out what he has the ability for and nobody else does");
    check(sent_by({{"inf", 1.0}, {"sta", 1.0}}, recon.needs).empty(),
          "deploy: nobody looks for an enemy everybody knows");
    check(sent_by(facts, "nothing").empty(), "deploy: without the ability nothing is sent out");

    for (DeployMan& man : men)
    {
        man.distance = 10;
        man.can = [&](std::string_view one) { return one == recon.needs; };
    }
    core.fight(squad, false, now);
    core.fight(squad, true, now);
    check(!core.next(squad, men, tuning, 0, 1, now + 100, who, &facts), "deploy: not with the enemy in arm's reach");
}

const npci_tests::Suite suite("squad", [] {
    deploy_tests();
    seniority_tests();
    vulnerable_tests();
    act_tests();
    settings_tests();
    morale_tests();
    group_tests();
    engine_squad_tests();
    plan_tests();
    heavy_armor_tests();
    assign_tests();
    reservation_tests();
    token_tests();
    fire_tests();
    repeat_tests();
    places_tests();
    coordinator_tests();
    share_tests();
    choice_tests();
    shape_tests();
    feature_tests();
    picture_tests();
    share_out_tests();
    script_tests();
});
} // namespace
