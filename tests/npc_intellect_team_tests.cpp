// Tests of plugins/npc_intellect/team: help is only promised when somebody really comes, weak squads join each other,
// a machine that turned is noticed by those who can know it, and the director gives players a rest.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/squad/coordinator_core.hpp"
#include "../plugins/npc_intellect/squad/squad_service.hpp"
#include "../plugins/npc_intellect/team/team_core.hpp"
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
constexpr int kTeam = 2, kFoes = 3;
constexpr Handle kPlayer = 500;

std::string shipped_text(const char* file)
{
    std::string text;
    read_file(npci_tests::profile_folder() / file, text);
    return text;
}

const TeamSettings& shipped()
{
    static const TeamSettings settings = [] {
        TeamSettings out;
        Problems problems;
        read_team_settings(shipped_text("team.json"), out, problems);
        return out;
    }();
    return settings;
}

// Calls that take no time and are always granted, for what comes after the call.
const TeamSettings& plain()
{
    static const TeamSettings settings = [] {
        TeamSettings out = shipped();
        out.backup.call.parts.clear();
        AuthorityRow row;
        row.id = "anybody";
        row.by_squads = row.by_command = true;
        row.odds = 1;
        out.backup.authority = {row};
        return out;
    }();
    return settings;
}

// The shipped call with its length and its cuts, always granted and always tried again.
TeamSettings sure()
{
    TeamSettings out = shipped();
    out.backup.authority = plain().backup.authority;
    out.backup.call.retry_chance = 1;
    return out;
}

const SquadSettings& tactics()
{
    static const SquadSettings settings = [] {
        SquadSettings out;
        Problems problems;
        read_squad_settings(shipped_text("npc-tactics.json"), out, problems);
        return out;
    }();
    return settings;
}

// No places: men go straight to where an order sends them.
struct BareWorld final : SquadWorld
{
    bool place(const PlaceWish&, PlaceFound&) override
    {
        return false;
    }
    std::vector<Sector> sectors(SquadId) override
    {
        return {};
    }
};

struct StubWorld final : TeamWorld
{
    Vec3 landing_at, called; // the way in, and where the script was asked to send somebody
    bool has_landing = false;
    bool nameless = false; // the script says when they come but not who
    std::map<Handle, Vec3> places;
    std::vector<Handle> players; // whom every squad fights
    bool roads = true;           // there is a way for a squad
    bool task = false;           // a script brings help
    bool eyes = false;
    double seconds = 5;
    std::map<Handle, std::string> classes;

    bool position(Handle who, Vec3& out) override
    {
        const auto at = places.find(who);
        if (at == places.end())
            return false;
        out = at->second;
        return true;
    }
    bool meeting_point(SquadId, SquadId, MeetingPoint& out) override
    {
        out.position = {500, 0, 0};
        out.resource = "node:1";
        out.seconds = seconds;
        return roads;
    }
    bool travel(SquadId, const Vec3&, double& out) override
    {
        out = seconds;
        return roads;
    }
    bool sees(Handle, Handle) override
    {
        return eyes;
    }
    std::string threat_class(Handle who) override
    {
        const auto known = classes.find(who);
        return known != classes.end() ? known->second : std::string();
    }
    std::vector<Handle> engaged(SquadId) override
    {
        return players;
    }
    Landing landing(SquadId, const Vec3&, const BackupEntry& way, Vec3& out) override
    {
        if (closed.count(way.id) != 0)
            return Landing::none;
        out = landing_at;
        return has_landing ? Landing::found : Landing::unknown;
    }
    bool call_task(std::string_view name, SquadId, Handle, const Vec3& where, const Facts& numbers, Handle& provider,
                   double& eta) override
    {
        called = where;
        asked.emplace_back(name);
        told = numbers;
        provider = nameless ? kNoHandle : 900;
        eta = seconds;
        return task && refuses.count(std::string(name)) == 0;
    }
    void caller_facts(Handle who, Facts& out) override
    {
        if (const auto known = states.find(who); known != states.end())
            for (const auto& [name, value] : known->second)
                out[name] = value;
    }
    bool radio_works(SquadId squad) override
    {
        return jammed.count(squad) == 0;
    }
    double ability(Handle who, std::string_view name, double fallback) override
    {
        const auto known = abilities.find(who);
        return known != abilities.end() ? fact(known->second, name, fallback) : fallback;
    }
    void hold_fire(Handle who, double until) override
    {
        held[who] = until;
    }

    std::set<std::string> closed, refuses; // ways in with no place, tasks that say no
    std::vector<std::string> asked;
    Facts told;
    std::map<Handle, Facts> states, abilities;
    std::set<SquadId> jammed;
    std::map<Handle, double> held;
};

struct Scene
{
    Kernel kernel;
    Coordinator squads{kernel};
    CoordinatorService service{squads};
    TeamCore team{kernel};
    BareWorld ground;
    StubWorld world;
    std::vector<Event> events;
    std::vector<PlayerPicture> players;
    std::map<Handle, Vec3> stands;
    double now = 0;
    Handle last = 0;

    Scene()
    {
        kernel.watch("");
        kernel.listen([this](const Event& event) {
            events.push_back(event);
            team.heard(event);
        });
        squads.configure(tactics());
        team.configure(plain());
        team.squads(&service);
        team.world(&world);
    }

    SquadId add(int side, int men, const Vec3& where)
    {
        const SquadId id = squads.create(side, now);
        for (int i = 0; i < men; ++i)
        {
            const Handle who = ++last;
            TraitRow row = *tactics().tactics.row("senior");
            row.composure_spread = 0;
            squads.join(id, who, row, now);
            stands[who] = where;
        }
        return id;
    }

    void place(SquadId id, const Vec3& where)
    {
        for (const Handle who : service.members(id))
            stands[who] = where;
    }

    void step(double seconds = 0.25)
    {
        now += seconds;
        kernel.begin_tick(now, -1, -1);
        for (const SquadId id : service.squads())
        {
            SquadPicture picture;
            for (const Handle who : service.members(id))
            {
                MemberPicture man;
                man.who = who;
                man.position = stands[who];
                picture.members.push_back(man);
                world.places[who] = stands[who];
            }
            if (!picture.members.empty())
                squads.look(id, picture, ground, now);
        }
        team.tick(players, now);
        kernel.deliver(now);
        kernel.work();
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end;)
            step();
    }

    std::size_t first(std::string_view kind) const
    {
        const auto at =
            std::find_if(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; });
        return static_cast<std::size_t>(at - events.begin());
    }
    std::size_t count(std::string_view kind) const
    {
        return static_cast<std::size_t>(
            std::count_if(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; }));
    }
    // Something happens to a man, told by whatever module knows it.
    void happens(std::string kind, Handle who)
    {
        Event event;
        event.kind = std::move(kind);
        event.time = now;
        event.source = who;
        kernel.publish(std::move(event));
    }
    bool seen(std::string_view kind) const
    {
        return first(kind) < events.size();
    }
    int backup_of(SquadId id) const
    {
        SquadView view;
        squads.view(id, now, view);
        return view.backup;
    }
};

const Vec3 kFar{4000, 0, 0};

void settings_tests()
{
    TeamSettings settings;
    Problems problems;
    check(read_team_settings(shipped_text("team.json"), settings, problems) && problems.empty(), "team.json loads");
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    check(settings.backup.type("reinforcements") && !settings.backup.type("nothing"), "backup types are known by name");
    TeamSettings broken;
    check(!read_team_settings("{", broken, problems) && !problems.empty(), "a broken file is refused with a reason");
}

void backup_tests()
{
    std::string error;
    {
        Scene scene;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        check(id != 0 && scene.team.open_request(squad) == id, "a squad can ask");
        check(scene.team.ask(squad, kNoHandle, "reinforcements", {}, error) == 0 && !error.empty(),
              "it does not ask twice");
        scene.run(shipped().backup.answer_window + 1);
        check(scene.seen("backup.request") && scene.seen("backup.no_answer") && !scene.seen("backup.committed") &&
                  !scene.seen("backup.arrived"),
              "when nobody comes, nobody says that help is on its way");
        check(scene.backup_of(squad) == -1, "and the squad knows it");
        check(!scene.team.commit_backup(id, kNoHandle, 5), "a closed request takes no promise");
    }
    {
        Scene scene;
        const SquadId squad = scene.add(kTeam, 3, {}), help = scene.add(kTeam, 3, kFar);
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(shipped().backup.provider_answer + 0.5);
        const BackupRequest* const item = scene.team.request(id);
        check(item && item->state == BackupState::committed && item->provider_squad == help &&
                  scene.backup_of(squad) == 1,
              "a free squad promises to come");
        Order order;
        check(scene.squads.answer_of(scene.service.members(help).front(), scene.now, &order) != Answer::none &&
                  order.verb == shipped().backup.verb && order.has_position,
              "and it really has the order to go there");
        scene.place(help, {100, 0, 0});
        scene.run(1);
        check(scene.first("backup.committed") < scene.first("backup.arrived") && scene.seen("backup.arrived") &&
                  scene.backup_of(squad) == 2,
              "it has arrived when it is there");
    }
    {
        Scene scene;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.add(kTeam, 3, kFar);
        scene.step();
        scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(2 + scene.world.seconds + shipped().backup.late + 1);
        check(scene.seen("backup.committed") && scene.seen("backup.commitment_failed") &&
                  !scene.seen("backup.arrived") && scene.backup_of(squad) == -1,
              "help that never gets there is called off");
    }
    {
        Scene scene;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.add(kFoes, 3, kFar);
        scene.add(kTeam, 3, {shipped().backup.provider_radius > 0
                                 ? static_cast<float>(shipped().backup.provider_radius) + 100.0f
                                 : 1e6f,
                             0, 0});
        scene.step();
        scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(shipped().backup.answer_window + 1);
        check(!scene.seen("backup.committed"), "enemies and squads too far away promise nothing");
    }
    {
        Scene scene;
        scene.world.task = true;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.run(shipped().backup.provider_answer + 0.5);
        const BackupRequest* const item = scene.team.request(id);
        check(item && item->state == BackupState::committed && item->provider == 900,
              "a script that takes the task promises help");
        check(item && !item->has_entry, "without a known way in it is asked for the place itself");
    }
    {
        Scene scene;
        scene.world.task = scene.world.has_landing = scene.world.nameless = true;
        scene.world.landing_at = kFar;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.run(shipped().backup.provider_answer + 0.5);
        const BackupRequest* item = scene.team.request(id);
        check(item && item->state == BackupState::committed && item->has_entry && scene.world.called.x == kFar.x,
              "help from outside is asked to come in where the enemy does not reach it");
        const SquadId help = scene.add(kTeam, 3, kFar);
        scene.run(scene.world.seconds + 1);
        item = scene.team.request(id);
        check(item && item->provider_squad == help && item->state == BackupState::committed,
              "the squad that came in is the 1 that was promised, and it is not there yet");
        scene.place(help, {100, 0, 0});
        scene.run(1);
        check(scene.seen("backup.arrived") && !scene.seen("backup.commitment_failed"),
              "it arrives when it has walked over");
    }
}

double longest_call(const TeamSettings& settings)
{
    double sum = 0;
    for (const CallPart& part : settings.backup.call.parts)
        sum += part.high;
    return sum;
}

void call_tests()
{
    std::string error;
    check(longest_call(shipped()) > 0 && !shipped().backup.call.cut_by.empty() && !shipped().backup.authority.empty(),
          "a shipped call takes time, can be cut and needs somebody who may make it");
    {
        Scene scene;
        scene.team.configure(sure());
        scene.world.task = scene.world.has_landing = true;
        scene.world.landing_at = kFar;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.step();
        const Handle caller = scene.team.request(id)->caller;
        check(scene.seen("backup.call_started") && !scene.seen("backup.request") && scene.world.asked.empty(),
              "while he is on the radio nobody is sent");
        check(scene.world.held[caller] > scene.now &&
                  scene.events[scene.first("backup.call_started")].number("fires", 1) == 0,
              "he does not fire meanwhile and everybody is told so");
        scene.run(longest_call(shipped()) + 0.5);
        check(scene.seen("backup.granted") && scene.seen("backup.committed") && !scene.seen("backup.call_cut"),
              "a call that runs its time brings help");
        if (scene.seen("backup.granted"))
        {
            const Event& granted = scene.events[scene.first("backup.granted")];
            const BackupEntry& way = shipped().backup.type("mechanized")->entries.front();
            check(granted.position.x == kFar.x && granted.text("entry") == way.id &&
                      granted.number("count") == way.count && granted.number("seconds") == scene.world.seconds,
                  "who listens in learns where, when, how many and how");
            check(fact(scene.world.told, "count") == way.count, "the numbers of the row go to the task");
        }
        check(scene.team.cooldown_until(kTeam, "mechanized") > scene.now, "help that comes starts the pause");
    }
    // Each reason to cut a call ends it with nothing.
    const auto cut_with = [&](const TeamSettings& settings, const char* why, auto&& what, const char* name) {
        Scene scene;
        scene.team.configure(settings);
        scene.world.task = true;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.step();
        const Handle caller = scene.team.request(id)->caller;
        what(scene, squad, caller);
        scene.step();
        scene.step();
        const std::size_t at = scene.first("backup.call_cut");
        check(at < scene.events.size() && scene.events[at].text("why") == why && scene.events[at].source == caller &&
                  scene.world.asked.empty() && !scene.seen("backup.granted") &&
                  scene.team.cooldown_until(kTeam, "mechanized") < scene.now,
              name);
    };
    cut_with(sure(), "no_signal", [](Scene& scene, SquadId squad, Handle) { scene.world.jammed.insert(squad); },
             "a jammed radio cuts the call and does not use up the pause of the side");
    cut_with(sure(), "downed", [](Scene& scene, SquadId, Handle who) { scene.happens("soldier.downed", who); },
             "a caller who goes down cuts it");
    cut_with(sure(), "disoriented",
             [](Scene& scene, SquadId, Handle who) { scene.world.states[who]["disoriented"] = 1; },
             "so does a caller who does not know where he is");
    cut_with(sure(), "dead", [](Scene& scene, SquadId, Handle who) { scene.world.states[who]["alive"] = 0; },
             "and a dead one");
    TeamSettings made_up = sure();
    CallCut hiccups;
    hiccups.why = "hiccups";
    hiccups.when.resize(1);
    hiccups.when[0].name = "event.made.up";
    hiccups.when[0].at_least = 1;
    made_up.backup.call.cut_by.push_back(hiccups);
    cut_with(made_up, "hiccups", [](Scene& scene, SquadId, Handle who) { scene.happens("made.up", who); },
             "a new row of cut_by needs no code");
    cut_with(sure(), "denied",
             [](Scene& scene, SquadId squad, Handle) {
                 Event event;
                 event.kind = "comms.call_denied";
                 event.time = scene.now;
                 event.source = kPlayer;
                 event.set("id", static_cast<double>(scene.team.open_request(squad)));
                 scene.kernel.publish(std::move(event));
             },
             "an opponent who listens in can deny it");
    {
        Scene scene;
        const TeamSettings settings = sure();
        scene.team.configure(settings);
        scene.world.task = true;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.step();
        const Handle caller = scene.team.request(id)->caller;
        scene.world.jammed.insert(squad);
        scene.run(settings.backup.call.retry_high + 2);
        check(scene.count("backup.call_started") == 1 && scene.team.open_request(squad) == 0,
              "a jammed squad cannot try again");
        check(scene.team.ask(squad, kNoHandle, "mechanized", {}, error) == 0 && !error.empty(),
              "nor begin a new call");
        scene.world.jammed.clear();
        scene.step();
        scene.step();
        const BackupRequest* const next = scene.team.request(scene.team.open_request(squad));
        check(next && next->caller != caller, "with the net back another man takes it up");
        scene.run(longest_call(settings) + 0.5);
        check(scene.count("backup.call_cut") == 1 && scene.count("backup.granted") == 1, "and gets through");
    }
    {
        Scene scene;
        TeamSettings never = sure();
        never.backup.authority.front().odds = 0;
        never.backup.authority.front().pause_low = never.backup.authority.front().pause_high = 60;
        scene.team.configure(never);
        scene.world.task = true;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        scene.team.ask(squad, kNoHandle, "mechanized", {}, error);
        scene.run(longest_call(never) + 0.5);
        check(scene.seen("backup.refused") && !scene.seen("backup.granted") && scene.world.asked.empty(),
              "a call can be refused, then nobody comes");
        check(scene.team.next_call(squad) > scene.now, "and the squad waits before it calls again");
    }
    {
        Scene scene;
        scene.team.configure(shipped());
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        SquadView view;
        scene.squads.view(squad, scene.now, view);
        const std::uint32_t id = scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        check(id != 0 && scene.team.request(id)->caller == view.leader, "the leader makes the call");
        TeamSettings nobody = shipped();
        nobody.backup.authority.resize(1);
        nobody.backup.authority.front().caller = hiccups.when;
        Scene other;
        other.team.configure(nobody);
        const SquadId mute = other.add(kTeam, 3, {});
        other.step();
        check(other.team.ask(mute, kNoHandle, "reinforcements", {}, error) == 0, "without the right nobody does");
    }
    {
        // The first way in that fits is used.
        const std::vector<BackupEntry>& ways = shipped().backup.type("reinforcements")->entries;
        const auto way_in = [&](std::set<std::string> closed, std::set<std::string> refuses) {
            Scene scene;
            scene.world.task = scene.world.has_landing = true;
            scene.world.closed = std::move(closed);
            scene.world.refuses = std::move(refuses);
            const SquadId squad = scene.add(kTeam, 3, {});
            scene.step();
            const std::uint32_t id = scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
            scene.run(shipped().backup.provider_answer + 0.5);
            const BackupRequest* const item = scene.team.request(id);
            return item ? item->entry_by : std::string();
        };
        check(ways.size() >= 2 && way_in({}, {}) == ways[0].id, "the preferred way in is used where it fits");
        check(way_in({ways[0].id}, {}) == ways[1].id, "the next one where there is no place for it");
        check(way_in({}, {ways[0].task}) == ways[1].id, "and where its task says no");
    }
    for (const bool found : {true, false})
    {
        // Without a place the task looks for one itself, as far from the caller as the way in asks.
        Scene scene;
        scene.team.configure(sure());
        scene.world.task = true;
        scene.world.has_landing = found;
        const BackupEntry& way = shipped().backup.type("reinforcements")->entries.front();
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(longest_call(sure()) + 0.5);
        check(way.nearest > 0 && !scene.world.asked.empty() &&
                  fact(scene.world.told, "nearest") == (found ? fact(way.numbers, "nearest") : way.nearest) &&
                  fact(scene.world.told, "farthest") == (found ? fact(way.numbers, "farthest") : way.farthest),
              "help from the sky never comes down on the caller when no place was found for it");
    }
    {
        // A specialist near the caller makes the call count for more and the help come sooner.
        Scene scene;
        TeamSettings even = sure();
        BackupType& type = even.backup.types.front();
        even.backup.authority.front().odds = 0.5;
        type.entries.front().seconds = 10;
        scene.team.configure(even);
        scene.world.task = true;
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        const std::vector<Handle> men = scene.service.members(squad);
        scene.world.abilities[men.back()] = {{even.backup.call.boost, 2}, {even.backup.call.haste, 0.5}};
        scene.team.ask(squad, men.front(), type.id, {}, error);
        scene.run(longest_call(even) + 0.5);
        check(scene.seen("backup.granted") && fact(scene.world.told, "seconds") == 5,
              "a specialist near the caller helps");
    }
    {
        Scene scene;
        const TeamSettings settings = sure();
        scene.team.configure(settings);
        scene.world.task = true;
        const std::vector<BackupEntry>& ways = settings.backup.type("reinforcements")->entries;
        check(ways.size() > 1, "help has more than 1 way to come");
        scene.world.refuses.insert(ways.front().task);
        const SquadId squad = scene.add(kTeam, 3, {});
        scene.step();
        scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(longest_call(settings) + 0.5);
        const std::size_t at = scene.first("backup.entry_refused");
        check(at < scene.events.size() && scene.events[at].text("entry") == ways.front().id &&
                  scene.events[at].text("why") == "not_possible" && scene.count("backup.entry_refused") == 1 &&
                  scene.seen("backup.granted") &&
                  scene.events[scene.first("backup.granted")].text("entry") == ways[1].id,
              "a way that cannot be taken is told with its reason, and the next one brings help");
    }
    for (const bool joins : {false, true})
    {
        Scene scene;
        TeamSettings settings = plain();
        for (BackupType& type : settings.backup.types)
            type.join_below = joins ? 2 : 0; // above every share, or never
        scene.team.configure(settings);
        const SquadId squad = scene.add(kTeam, 3, {}), help = scene.add(kTeam, 3, kFar);
        scene.step();
        scene.team.ask(squad, kNoHandle, "reinforcements", {}, error);
        scene.run(shipped().backup.provider_answer + 0.5);
        scene.place(help, {100, 0, 0});
        scene.run(1);
        check(scene.seen("backup.arrived") && scene.service.members(squad).size() == (joins ? 6u : 3u),
              joins ? "those who came join a squad that is down to a few" : "else they stay a squad of their own");
    }
}

void link_tests()
{
    std::string error;
    Scene scene;
    const SquadId weak = scene.add(kTeam, 2, {}), strong = scene.add(kTeam, 4, {1200, 0, 0});
    const SquadId foe = scene.add(kFoes, 4, {100, 0, 0});
    scene.step();
    check(!scene.team.link_up(weak, foe, error) && !error.empty(), "nobody links up with the enemy");
    check(scene.team.link_up(weak, kNoSquad, error) && scene.team.link_of(weak) &&
              scene.team.link_of(weak)->with == strong,
          "the nearest squad of the side is called");
    check(!scene.team.link_up(weak, strong, error), "not twice");
    scene.run(3);
    check(scene.seen("regroup.link_up_answer") && scene.service.squads().size() == 3,
          "they agree on a point and are still 2 squads on the way");
    scene.place(weak, {500, 0, 0});
    scene.place(strong, {550, 0, 0});
    scene.run(1);
    check(scene.seen("regroup.merged") && scene.service.members(strong).size() == 6 &&
              scene.service.members(weak).empty() && !scene.team.link_of(strong),
          "where they meet they become 1 squad");

    Scene lost;
    lost.world.roads = false;
    const SquadId one = lost.add(kTeam, 2, {}), two = lost.add(kTeam, 4, {1200, 0, 0});
    lost.step();
    check(lost.team.link_up(one, two, error), "a squad calls another");
    lost.run(shipped().link.answer_window + 1);
    check(lost.seen("regroup.failed") && !lost.seen("regroup.merged") && !lost.team.link_of(one),
          "without a way to each other nothing comes of it");

    Scene deaf;
    const float voice = static_cast<float>(shipped().link.voice_range);
    const SquadId mute = deaf.add(kTeam, 2, {});
    deaf.add(kTeam, 4, {voice * 1.5f, 0, 0});
    const SquadId hearing = deaf.add(kFoes, 2, {});
    deaf.add(kFoes, 4, {voice * 0.5f, 0, 0});
    deaf.world.jammed = {mute, hearing};
    deaf.step();
    check(!deaf.team.link_up(mute, kNoSquad, error), "without a radio nobody links up over a distance");
    check(deaf.team.link_up(hearing, kNoSquad, error), "in earshot they need none");

    // The new squad may be larger than 1 engine squad holds: the group itself has no such limit.
    Scene big;
    const SquadId left = big.add(kTeam, 12, {}), right = big.add(kTeam, 12, {200, 0, 0});
    big.step();
    check(big.team.link_up(left, right, error), "2 large squads link up");
    big.run(4);
    check(big.service.members(right).size() + big.service.members(left).size() == 24 &&
              big.seen("regroup.merged"),
          "2 large squads become 1 and nobody is lost");
}

void turned_tests()
{
    Scene scene;
    const SquadId squad = scene.add(kTeam, 3, {});
    scene.step();
    const Handle machine = scene.service.members(squad).back();
    const float out_of_sight = static_cast<float>(shipped().turned.notice_radius) + 500.0f;
    scene.stands[machine] = {out_of_sight, 0, 0};
    scene.world.classes[machine] = "spectre";
    scene.step();
    scene.team.changed_side(machine, kTeam, kFoes);
    scene.step();
    check(scene.service.squad_of(machine) != squad, "who changed sides is out of the squad");
    scene.step();
    check(!scene.seen("warning.machine_turned"), "nobody knows it who could not notice it");
    scene.world.eyes = true;
    scene.step();
    check(scene.seen("warning.machine_turned"), "it is called out when somebody sees it");
    check(scene.seen("warning.machine_turned") &&
              scene.events[scene.first("warning.machine_turned")].text("threat_class") == "spectre",
          "the warning says what kind of machine it is");

    Scene unknown;
    const SquadId other = unknown.add(kTeam, 3, {});
    unknown.world.eyes = true;
    unknown.step();
    unknown.team.changed_side(unknown.service.members(other).back(), kTeam, kFoes);
    unknown.step();
    unknown.step();
    check(unknown.seen("warning.machine_turned") &&
              unknown.events[unknown.first("warning.machine_turned")].text("threat_class").empty(),
          "a kind nobody knows is left out of the warning");
}

void director_tests()
{
    const DirectorSettings& set = shipped().director;
    Scene scene;
    PlayerPicture player;
    player.who = kPlayer;
    player.team = kFoes;
    player.shield = 1;
    scene.players = {player};
    scene.step();
    check(scene.team.pressure_on(kPlayer) == 1, "a fresh player gets the full fight");
    scene.players[0].shield = 0;
    scene.players[0].health = 0.1;
    scene.players[0].fighting = true;
    scene.step();
    scene.step();
    const PlayerPace* pace = scene.team.pace_of(kPlayer);
    check(pace && pace->phase == Phase::peak && pace->stress >= set.peak_at, "a hard moment is a peak");
    scene.players[0].fighting = false;
    scene.run(set.peak + 1);
    pace = scene.team.pace_of(kPlayer);
    check(pace && pace->phase == Phase::lull && scene.team.pressure_on(kPlayer) <= set.lull_share,
          "a rest follows the peak");
    scene.run(set.lull + 60);
    pace = scene.team.pace_of(kPlayer);
    check(pace && pace->phase == Phase::build_up && scene.team.pressure_on(kPlayer) == 1, "then the fight goes on");
    check(scene.seen("team.phase"), "the change is told");

    // The same rest in 1 step or in many.
    const auto stress_after = [&](double tick) {
        Scene other;
        std::string error;
        other.players = {player};
        other.step();
        other.team.set_stress(kPlayer, 0.5, error);
        const double end = other.now + 8;
        while (other.now < end - 1e-9)
            other.step(tick);
        const PlayerPace* const known = other.team.pace_of(kPlayer);
        return known ? known->stress : -1.0;
    };
    check(std::fabs(stress_after(8) - stress_after(0.125)) < 1e-6, "stress does not depend on the tick rate");
}

void script_tests()
{
    Scene scene;
    const SquadId squad = scene.add(kTeam, 3, {}), other = scene.add(kTeam, 3, {1000, 0, 0});
    PlayerPicture player;
    player.who = kPlayer;
    player.team = kFoes;
    scene.players = {player};
    scene.step();

    Registry registry;
    Problems problems;
    register_team(registry, scene.team, &problems);
    check(problems.empty() && registry.size() > 0, "everything of the team module registers");

    std::string error;
    Value out;
    const auto trip = [&](std::string_view name, std::uint64_t who, const Value& in) {
        const std::string full = "team." + std::string(name);
        error.clear();
        const bool good = registry.set(full, who, in, error) && registry.get(full, who, out, error) && out == in;
        check(good, (full + " can be set and reads back " + error).c_str());
    };
    const auto refused = [&](std::string_view name, std::uint64_t who, const Value& in) {
        const std::string full = "team." + std::string(name);
        error.clear();
        check(!registry.set(full, who, in, error) && !error.empty(),
              (full + " refuses a wrong value with a reason").c_str());
    };
    const auto works = [&](std::string_view name, const Value& args) {
        const std::string full = "team." + std::string(name);
        error.clear();
        const bool good = registry.call(full, args, out, error);
        check(good, (full + " works " + error).c_str());
    };
    const auto fails = [&](std::string_view name, const Value& args) {
        const std::string full = "team." + std::string(name);
        error.clear();
        check(!registry.call(full, args, out, error) && !error.empty(), (full + " refuses with a reason").c_str());
    };

    trip("next_call", squad, Value::num(1000));
    refused("next_call", squad, Value::str("soon"));
    trip("stress", kPlayer, Value::num(0.4));
    refused("stress", kPlayer, Value::num(-1));
    refused("stress", 501, Value::num(0.4));
    for (const char* const phase : {"peak", "lull", "build_up"})
        trip("phase", kPlayer, Value::str(phase));
    refused("phase", kPlayer, Value::str("party"));
    trip("pressure", kPlayer, Value::num(0.25));
    refused("pressure", kPlayer, Value::num(2));
    error.clear();
    check(registry.set("team.pressure", kPlayer, Value::num(-1), error) && scene.team.pressure_on(kPlayer) == 1,
          "the director takes over again");
    trip("director_on", 0, Value::flag(false));
    trip("director_on", 0, Value::flag(true));
    refused("director_on", 0, Value::num(1));

    check(registry.set("team.backup", squad, Value::str("reinforcements"), error) &&
              registry.get("team.backup", squad, out, error) && out.text_or("type", "") == "reinforcements",
          "a request can be set and read");
    trip("backup", squad, Value());
    refused("backup", squad, Value::str("nothing"));
    refused("backup", 12345, Value::str("reinforcements"));
    check(registry.set("team.link_up", squad, Value::num(other), error) &&
              registry.get("team.link_up", squad, out, error) && out.number_or("with", 0) == other,
          "a link-up can be set and read");
    trip("link_up", squad, Value());
    refused("link_up", squad, Value::num(12345));

    const auto kind = [&](const char* type) {
        return Value::object().set("team", Value::num(kTeam)).set("type", Value::str(type));
    };
    works("set_cooldown", kind("reinforcements").set("until", Value::num(77)));
    works("cooldown", kind("reinforcements"));
    check(out == Value::num(77), "the wait reads back");
    fails("set_cooldown", kind("nothing").set("until", Value::num(77)));
    works("set_cooldown", kind("reinforcements").set("until", Value::num(-1)));

    const auto wish = [&](SquadId who, const char* type) {
        return Value::object().set("squad", Value::num(who)).set("type", Value::str(type));
    };
    works("need", wish(squad, "reinforcements"));
    check(out.number >= 0 && out.number <= 1, "the need is a share");
    fails("need", wish(squad, "nothing"));
    works("request_backup", wish(squad, "reinforcements"));
    const auto number = [](double id) { return Value::object().set("request", Value::num(id)); };
    const double id = out.number;
    fails("request_backup", wish(12345, "reinforcements"));
    works("requests", Value());
    check(!out.list.empty(), "requests are listed");
    fails("backup_arrived", number(id));
    fails("commit_backup", number(id).set("eta", Value::num(-5)));
    works("commit_backup", number(id).set("eta", Value::num(5)));
    fails("commit_backup", number(id).set("eta", Value::num(5)));
    works("backup_arrived", number(id));
    works("request_backup", wish(squad, "mechanized"));
    const double second = out.number;
    works("backup_failed", number(second));
    fails("backup_failed", number(second));
    works("changed_side", Value::object()
                              .set("soldier", Value::ent(scene.service.members(other).back()))
                              .set("old_team", Value::num(kTeam))
                              .set("new_team", Value::num(kFoes)));
    check(scene.service.members(other).size() == 2, "who changed sides is gone from his squad");

    const std::string doc = registry.markdown();
    bool described = true;
    for (const char* const event : {"backup.call_started", "backup.call_cut", "backup.granted", "backup.refused",
                                    "backup.entry_refused", "backup.request", "backup.committed", "backup.arriving", "backup.arrived",
                                    "backup.no_answer", "backup.commitment_failed", "regroup.merged",
                                    "warning.machine_turned", "team.phase"})
        described = described && doc.find(event) != std::string::npos;
    check(described, "the events are described");
}

const npci_tests::Suite suite("team", [] {
    settings_tests();
    backup_tests();
    call_tests();
    link_tests();
    turned_tests();
    director_tests();
    script_tests();
});
} // namespace
