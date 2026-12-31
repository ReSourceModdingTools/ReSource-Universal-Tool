// Tests of plugins/npc_intellect/knowledge: nobody knows what was not perceived or told, knowledge fades and
// spreads by voice, alert does not flicker, and a search clears only what was seen.
#include "../plugins/npc_intellect/actuation/actuation_api.hpp"
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/knowledge/game_state.hpp"
#include "../plugins/npc_intellect/knowledge/knowledge_board.hpp"
#include "../plugins/npc_intellect/remains/remains_api.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kLeader = 1;
constexpr Handle kSecond = 2;
constexpr Handle kThird = 3;
constexpr Handle kOpponent = 100;
constexpr Handle kStranger = 200;
constexpr SquadId kSquad = 5;

std::string shipped_text(const char* file)
{
    std::string text;
    read_file(npci_tests::profile_folder() / file, text);
    return text;
}

// 3 soldiers close together, with the shipped settings and a clock.
struct Scene
{
    Kernel kernel;
    KnowledgeBoard board;
    KnowledgeSettings settings;
    AlertSettings alert;
    std::map<Handle, Vec3> places{{kLeader, {0, 0, 0}}, {kSecond, {100, 0, 0}}, {kThird, {200, 0, 0}}};
    std::vector<Event> events;
    std::vector<std::pair<Handle, Handle>> delivered; // receiver and opponent
    bool cheated = false; // the place of an opponent was asked for
    double now = 10;
    std::vector<SearchPlace> ground;           // what the world says there is around a point
    std::function<bool(const Vec3&)> in_view;  // whether every soldier sees that place
    int looks = 0;                             // how often somebody looked at a place
    bool working = true;                       // whether the jobs get their turn
    double way = -1;                           // of every sound, below 0: nobody can say
    std::vector<std::pair<Handle, Vec3>> hidden; // opponents a scan finds

    explicit Scene(bool grouped = true)
    {
        Problems problems;
        read_knowledge_settings(shipped_text("knowledge.json"), settings, problems);
        read_alert_settings(shipped_text("alert.json"), alert, problems);
        kernel.listen([this](const Event& event) { events.push_back(event); });
        KnowledgeWorld world;
        world.place = [this](Handle soldier, Vec3& out) {
            cheated = cheated || soldier == kOpponent || soldier == kStranger;
            const auto found = places.find(soldier);
            if (found == places.end())
                return false;
            out = found->second;
            return true;
        };
        world.deliver = [this](Handle receiver, Handle, Handle who, const Vec3&) {
            delivered.emplace_back(receiver, who);
        };
        world.places = [this](const Vec3&, float) { return ground; };
        world.sees = [this](Handle, const Vec3& place, bool) {
            ++looks;
            return in_view && in_view(place);
        };
        world.curve = [](const std::string& weapon, WeaponFacts& out) {
            if (weapon != "mp_weapon_test")
                return false;
            out.damage_near = 40;
            out.range = 900;
            return true;
        };
        world.inside = [this](const Vec3& centre, float radius, Handle) {
            std::vector<std::pair<Handle, Vec3>> found;
            for (const auto& [who, where] : hidden)
                if (distance(centre, where) <= radius)
                    found.emplace_back(who, where);
            return found;
        };
        world.team = [](Handle, int& out) {
            out = 2;
            return true;
        };
        world.sound = [this](const Vec3&, const Vec3&) { return way; };
        world.harm = [](Handle, Handle, double away, double& out) {
            out = away > 900 ? 0 : 100 - away / 10;
            return true;
        };
        board.attach(kernel, std::move(world));
        board.configure(settings);
        board.configure(alert);
        for (const Handle soldier : {kLeader, kSecond, kThird})
            board.meet(soldier);
        if (grouped)
            board.set_squad(kSquad, kLeader, {kLeader, kSecond, kThird});
        run(0.1);
    }

    void run(double seconds)
    {
        const double end = now + seconds;
        while (now < end - 0.001)
        {
            now = std::min(end, now + 0.1);
            kernel.begin_tick(now, -1, -1);
            board.tick(now);
            if (working)
                kernel.work();
            kernel.deliver(now);
        }
    }

    void perceive(Handle soldier, Sense sense, const Vec3& where, Handle who = kOpponent)
    {
        Percept percept;
        percept.observer = soldier;
        percept.target = who;
        percept.sense = sense;
        percept.position = where;
        percept.time = now;
        board.perceive(percept);
    }

    int count(std::string_view kind) const
    {
        return static_cast<int>(
            std::count_if(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; }));
    }
};

std::vector<SearchPlace> three_places()
{
    std::vector<SearchPlace> places(3);
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        places[i].id = i + 1;
        places[i].position = {static_cast<float>(i) * 200.0f, 0, 0};
        places[i].sector = i < 2 ? 1u : 2u;
    }
    places[0].spots = 2;
    places[0].neighbours = {2};
    places[1].neighbours = {1, 3};
    places[2].neighbours = {2};
    return places;
}

void settings_tests()
{
    KnowledgeSettings knowledge;
    AlertSettings alert;
    Problems problems;
    check(read_knowledge_settings(shipped_text("knowledge.json"), knowledge, problems) && problems.empty(),
          "knowledge: the shipped knowledge.json loads with 0 problems");
    problems.clear();
    check(read_alert_settings(shipped_text("alert.json"), alert, problems) && problems.empty(),
          "knowledge: the shipped alert.json loads with 0 problems");
    check(alert.relaxed_below < alert.suspicious_above, "knowledge: the alert boundaries lie apart");
    bool all_named = !alert.conditions.empty();
    for (const auto& [condition, stimulus] : alert.conditions)
        all_named = all_named && alert.stimuli.contains(stimulus);
    check(all_named, "knowledge: every condition stands for a stimulus");
    problems.clear();
    knowledge.memory.forget_after = 7;
    check(!read_knowledge_settings("[", knowledge, problems) && !problems.empty() &&
              knowledge.memory.forget_after == 7,
          "knowledge: a broken file is refused and changes nothing");
}

void nothing_known_tests()
{
    Scene scene;
    scene.run(5);
    Contact contact;
    Belief belief;
    check(scene.board.contacts_of_member(kLeader).empty() && scene.board.contacts_of_squad(kSquad).empty() &&
              scene.board.threats_of_member(kSecond).empty() && scene.board.threats_of_squad(kSquad).empty() &&
              !scene.board.contact_of_member(kLeader, kOpponent, contact) &&
              !scene.board.belief(kSquad, kOpponent, belief) &&
              scene.board.resources(kSquad, kOpponent).confidence == 0 &&
              scene.board.awareness(kOpponent, kLeader).level == 0,
          "knowledge: nothing is known without a perception");
    check(!scene.board.begin_search(kSquad, kOpponent, three_places()),
          "knowledge: nobody searches for somebody who was never perceived");
    scene.perceive(9, Sense::sight, {});
    check(!scene.board.knows_soldier(9), "knowledge: a stranger gets no mind by perceiving");
    KnowledgeBoard bare;
    bare.meet(kLeader);
    Percept percept;
    percept.observer = kLeader;
    percept.target = kOpponent;
    bare.perceive(percept);
    check(!bare.ready() && bare.contacts_of_member(kLeader).empty(),
          "knowledge: a board without settings takes nothing in");
}

void decay_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.perceive(kLeader, Sense::sight, where);
    Contact fresh, old;
    check(scene.board.contact_of_member(kLeader, kOpponent, fresh) && fresh.visible && fresh.by == KnownBy::seen,
          "knowledge: what is seen is known at once");
    scene.run(scene.settings.memory.position_half_life);
    check(scene.board.contact_of_member(kLeader, kOpponent, old) && !old.visible &&
              std::abs(old.confidence - fresh.confidence / 2) < 0.01,
          "knowledge: confidence halves in its half-life");
    check(static_cast<double>(old.error_radius - fresh.error_radius) >=
                  scene.settings.memory.walk_speed * scene.settings.memory.position_half_life - 1 &&
              distance(old.position, where) == 0,
          "knowledge: the error grows and the place stays where it was perceived");
    scene.run(scene.settings.memory.forget_after + 1);
    check(scene.board.contacts_of_member(kLeader).empty() && scene.board.contacts_of_squad(kSquad).empty(),
          "knowledge: what is too old is forgotten");
    check(scene.count("contact.new") == 1 && scene.count("contact.lost") == 1,
          "knowledge: a contact is announced once and lost once");

    Scene together;
    for (const Handle soldier : {kLeader, kSecond, kThird})
        together.perceive(soldier, Sense::sight, where);
    together.run(together.settings.memory.position_half_life);
    const auto lost = std::find_if(together.events.begin(), together.events.end(),
                                   [](const Event& event) { return event.kind == "contact.lost"; });
    check(lost != together.events.end() && lost->source == kThird,
          "knowledge: of several who saw him the nearest speaks of him, not the first of the squad");

    MemorySettings settings = scene.settings.memory;
    Memory memory;
    Perception first;
    first.who = kOpponent;
    first.by = KnownBy::told;
    first.confidence = 0.8;
    first.error_radius = 60;
    first.time = 1;
    memory.perceive(settings, first);
    Perception second = first;
    second.position = {5000, 0, 0};
    second.confidence = 0.5;
    second.error_radius = 100;
    memory.perceive(settings, second);
    const std::vector<Contact> both = memory.contacts(settings, 1);
    check(both.size() == 2 && both[0].disputed && both[1].disputed,
          "knowledge: 2 reports that cannot both be right stay 2 contacts");
}

void propagation_tests()
{
    {
        Scene scene;
        scene.perceive(kSecond, Sense::sight, {500, 0, 0});
        Contact contact;
        check(scene.board.contact_of_member(kSecond, kOpponent, contact) &&
                  !scene.board.contact_of_member(kLeader, kOpponent, contact) &&
                  !scene.board.contact_of_squad(kSquad, kOpponent, contact),
              "knowledge: what 1 soldier sees the others do not know yet");
        scene.run(scene.settings.propagation.speak_min - 0.1);
        check(!scene.board.contact_of_member(kLeader, kOpponent, contact), "knowledge: saying it takes time");
        scene.run(scene.settings.propagation.speak_max - scene.settings.propagation.speak_min + 0.3);
        check(scene.board.contact_of_member(kLeader, kOpponent, contact) && contact.by == KnownBy::told &&
                  contact.told_by == kSecond && contact.hops == 1 && contact.confidence < 1 &&
                  static_cast<double>(contact.error_radius) >= scene.settings.propagation.told_error &&
                  scene.board.contact_of_squad(kSquad, kOpponent, contact),
              "knowledge: a report arrives by word, less sure and less exact");
        check(scene.delivered.size() == 2, "knowledge: the game's memory of every listener gets the report");
    }
    {
        Scene scene;
        scene.places[kSecond] = {static_cast<float>(scene.settings.propagation.voice_distance) * 3, 0, 0};
        scene.board.set_comms(kSecond, false);
        scene.perceive(kSecond, Sense::sight, {500, 0, 0});
        // Until the first call is over and he may repeat himself: speak_max for saying it, then repeat_after.
        scene.run(scene.settings.propagation.speak_max + scene.settings.propagation.repeat_after + 0.1);
        Contact contact;
        check(!scene.board.contact_of_member(kLeader, kOpponent, contact) &&
                  !scene.board.contact_of_squad(kSquad, kOpponent, contact),
              "knowledge: without a radio and out of earshot nobody hears it");
        scene.places[kSecond] = {100, 0, 0};
        scene.perceive(kSecond, Sense::sight, {500, 0, 0});
        scene.run(2);
        check(scene.board.contact_of_member(kLeader, kOpponent, contact), "knowledge: a voice reaches those close by");
    }
    {
        Scene scene;
        scene.perceive(kSecond, Sense::sight, {500, 0, 0});
        scene.run(0.2);
        scene.board.removed(kSecond);
        scene.run(3);
        check(scene.board.contacts_of_member(kLeader).empty() && scene.board.contacts_of_squad(kSquad).empty(),
              "knowledge: what the dead did not get to say is lost");
    }
    {
        Scene scene(false);
        scene.perceive(kSecond, Sense::sight, {500, 0, 0});
        scene.run(3);
        check(scene.board.contacts_of_member(kLeader).empty(), "knowledge: soldiers without a squad share nothing");
        scene.board.set_squad(kSquad, kLeader, {kLeader, kSecond});
        check(scene.board.contacts_of_squad(kSquad).empty(), "knowledge: joining a squad tells it nothing at once");
        scene.run(3);
        check(!scene.board.contacts_of_squad(kSquad).empty(), "knowledge: whoever joins tells what he knows");
        scene.board.set_squad(kSquad, kNoHandle, {});
        check(!scene.board.has_squad(kSquad) && scene.board.squad_of(kLeader) == kNoSquad,
              "knowledge: an empty list ends the squad");
    }
}

// What he makes of something that happens again near a place that disturbed him before.
void memory_tests()
{
    const Vec3 first{300, 0, 0}, next_to_it{700, 0, 0}, elsewhere{9000, 0, 0};
    const auto after = [&](const Vec3& second, double pause) {
        Scene scene(false);
        scene.board.noise(kLeader, "strange_noise", first, 100);
        scene.run(0.2);
        scene.run(pause);
        const AlertState calm = scene.board.alert_of_member(kLeader);
        scene.board.noise(kLeader, "strange_noise", second, 100);
        scene.run(0.2);
        return std::pair(calm, scene.board.alert_of_member(kLeader));
    };
    Scene fresh(false);
    fresh.board.noise(kLeader, "strange_noise", first, 100);
    fresh.run(0.2);
    const AlertState once = fresh.board.alert_of_member(kLeader);
    check(once.level == AlertLevel::suspicious && once.search == 1 && once.disturbances == 1,
          "memory: the first disturbance is nothing special");
    check(fresh.board.alert_of_member(kSecond).suspicion == 0, "memory: every soldier has a suspicion of his own");

    const auto [calm, again] = after(next_to_it, 120);
    check(calm.level == AlertLevel::relaxed && calm.suspicion > 0, "memory: he relaxes and stays a little wary");
    check(again.suspicion > once.suspicion && again.search > 1 && again.disturbances == 2,
          "memory: the next one near there worries him more, for a longer search");
    check(again.suspicion < 1, "memory: signs alone never make him certain");
    const auto [quiet, far_off] = after(elsewhere, 120);
    check(far_off.search == 1 && far_off.suspicion < again.suspicion, "memory: somewhere else it is a first one");
    const auto [forgot, new_one] = after(next_to_it, fresh.alert.memory.seconds + 1);
    check(forgot.suspicion < 0.01 && new_one.search == 1 && std::abs(new_one.suspicion - once.suspicion) < 0.01,
          "memory: after long enough he has forgotten");
    const auto [ongoing, same] = after(next_to_it, fresh.alert.memory.apart * 0.5);
    check(ongoing.disturbances == 1 && same.disturbances == 1 && same.search == 1,
          "memory: what goes on without a pause is 1 disturbance");

    Scene squad;
    squad.board.noise(kLeader, "strange_noise", first, 100);
    squad.run(120);
    squad.board.noise(kLeader, "strange_noise", next_to_it, 100);
    squad.run(5);
    check(squad.board.alert_of_squad(kSquad).search > 1, "memory: the squad searches as long as the one who remembers");

    squad.perceive(kLeader, Sense::sight, {500, 0, 0});
    squad.run(0.5);
    check(squad.board.alert_of_member(kLeader).suspicion == 1, "memory: a seen enemy is all of the suspicion");
    squad.board.set_suspicion(kLeader, 0);
    check(squad.board.alert_of_member(kLeader).disturbances == 0, "memory: a script can make him forget");

    // Areas.
    const auto in_area = [&](double suspicion, double search, bool box) {
        Scene scene(false);
        MarkedArea area;
        area.centre = {300, 0, 0};
        if (box)
        {
            area.half = {50, 200, 100};
            area.yaw = 90;
        }
        else
            area.radius = 200;
        area.weight = {suspicion, search};
        scene.board.mark_area("vault", area);
        scene.board.noise(kLeader, "movement", {450, 0, 0}, 300);
        scene.run(0.1);
        return scene.board.alert_of_member(kLeader);
    };
    const double usual = in_area(1, 1, false).suspicion;
    check(in_area(2, 1, false).suspicion > usual * 1.9 && in_area(0.5, 1, false).suspicion < usual * 0.6,
          "areas: noise from a sensitive place counts more, from an unimportant one less");
    check(in_area(2, 3, true).search == 3 && in_area(2, 3, true).suspicion > usual * 1.9,
          "areas: a turned box works, and the search takes longer");
    Scene nested(false);
    MarkedArea base, vault;
    base.centre = vault.centre = {300, 0, 0};
    base.radius = 2000;
    base.weight.suspicion = 1.5;
    vault.radius = 100;
    vault.weight.suspicion = 3;
    nested.board.mark_area("base", base);
    nested.board.mark_area("vault", vault);
    check(nested.board.area_at({300, 0, 0}).suspicion == 3 && nested.board.area_at({900, 0, 0}).suspicion == 1.5,
          "areas: the smaller one counts");
    check(nested.board.unmark_area("vault") && nested.board.area_at({300, 0, 0}).suspicion == 1.5,
          "areas: one can be taken away");
}

// What the game's spawn script leaves behind: always alert, with a schedule of searching.
void game_state_tests()
{
    using Kind = GameState::Kind;
    constexpr int kScan = 6;
    const auto look = [](GameStateKeeper& who, GameState& now, bool relaxed) {
        const GameStateKeeper::Change change = who.look(now, relaxed);
        if (change.drop_always_alert)
            now.always_alert = false;
        if (change.give_always_alert)
            now.always_alert = true;
        if (change.set_schedule)
            now.schedule = change.schedule;
        if (change.to_idle)
            now.kind = now.always_alert ? Kind::alert : Kind::idle;
        if (change.to_alert)
            now.kind = Kind::alert;
    };
    GameState body{Kind::alert, true, kScan, false};
    GameStateKeeper keeper;
    look(keeper, body, true);
    check(body.kind == Kind::idle && !body.always_alert && body.schedule == 0,
          "knowledge: a soldier the game spawned as always alert is at ease when he suspects nothing");
    look(keeper, body, false);
    check(body.kind == Kind::alert && body.schedule == kScan, "knowledge: he searches once he suspects something");
    body.kind = Kind::other;
    body.enemy = true;
    look(keeper, body, true);
    check(body.kind == Kind::other, "knowledge: the state of a fighting soldier is left to the game");
    body.kind = Kind::alert;
    body.enemy = false;
    look(keeper, body, true);
    check(body.kind == Kind::idle && body.schedule == 0, "knowledge: after the fight he is at ease again");
    body.always_alert = true;
    body.kind = Kind::alert;
    look(keeper, body, true);
    check(body.always_alert && body.kind == Kind::alert, "knowledge: a script that wants him alert later is obeyed");

    GameState fights{Kind::other, true, kScan, true};
    GameStateKeeper second;
    look(second, fights, false);
    check(!fights.always_alert && fights.schedule == kScan && fights.kind == Kind::other,
          "knowledge: who spawns into a fight keeps his schedule");
    GameState own{Kind::alert, false, 9, false};
    GameStateKeeper third;
    look(third, own, true);
    check(own.schedule == 9 && own.kind == Kind::alert, "knowledge: a schedule without the mark is left alone");

    // The game walks an idle NPC to the place of a script's order and runs every other one there.
    GameState sent{Kind::alert, true, kScan, false};
    GameStateKeeper fourth;
    look(fourth, sent, true);
    check(sent.kind == Kind::idle && !sent.always_alert, "knowledge: the marked soldier is at ease before the order");
    sent.ordered = true;
    look(fourth, sent, true);
    check(sent.kind == Kind::alert && sent.always_alert,
          "knowledge: an order of a script finds the soldier as its spawn script made him, so he runs there");
    look(fourth, sent, true);
    check(sent.kind == Kind::alert && sent.always_alert, "knowledge: he stays so on the whole way");
    sent.ordered = false;
    look(fourth, sent, true);
    check(sent.kind == Kind::idle && !sent.always_alert && sent.schedule == 0,
          "knowledge: he is at ease again once he is there");
    GameState at_ease{Kind::idle, false, 0, false};
    GameStateKeeper fifth;
    look(fifth, at_ease, true);
    at_ease.ordered = true;
    look(fifth, at_ease, true);
    check(at_ease.kind == Kind::idle && !at_ease.always_alert,
          "knowledge: a soldier the script spawned at ease walks to the place of its order, as the game has it");
    GameState both{Kind::alert, true, kScan, false, true};
    GameStateKeeper sixth;
    look(sixth, both, true);
    check(both.kind == Kind::alert && both.always_alert, "knowledge: who spawns with an order keeps the mark for it");
    both.ordered = false;
    look(sixth, both, true);
    check(both.kind == Kind::idle && !both.always_alert, "knowledge: and is at ease after it");
}

void alert_tests()
{
    {
        Scene steps(false);
        steps.board.noise(kLeader, "movement", {200, 0, 0}, 200, nullptr, 100);
        const double beyond = steps.board.alert_of_member(kLeader).suspicion;
        steps.board.noise(kLeader, "movement", {200, 0, 0}, 200, nullptr, 300);
        check(beyond == 0 && steps.board.alert_of_member(kLeader).suspicion > 0,
              "knowledge: a sound counts as far as it says it carries");
    }
    Scene scene(false);
    scene.board.noise(kLeader, "glimpse", {100, 0, 0}, 0);
    scene.run(0.1);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::relaxed,
          "knowledge: 1 small sign does not make a soldier suspicious");
    scene.board.noise(kLeader, "glimpse", {100, 0, 0}, 0);
    scene.run(0.1);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::suspicious &&
              scene.board.alert_of_member(kSecond).level == AlertLevel::relaxed,
          "knowledge: small signs add up, for the one who noticed them");
    while (scene.board.alert_of_member(kLeader).suspicion >= scene.alert.suspicious_above - 0.05)
        scene.run(0.5);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::suspicious,
          "knowledge: below the boundary up he stays suspicious");
    scene.run(scene.alert.half_life * 3);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::relaxed && scene.count("alert.changed") == 2,
          "knowledge: suspicion fades, with 1 change up and 1 down");

    scene.perceive(kLeader, Sense::sight, {500, 0, 0});
    scene.run(scene.alert.combat_hold * 0.5);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::combat, "knowledge: a sighting means combat");
    scene.run(scene.alert.combat_hold);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::suspicious,
          "knowledge: after combat a soldier stays wary");
    scene.run(scene.alert.after_combat * 0.5);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::suspicious, "knowledge: and for a good while");
    scene.run(scene.alert.after_combat + scene.alert.half_life * 4);
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::relaxed, "knowledge: then he calms down");

    Scene squad;
    squad.perceive(kLeader, Sense::pain, {500, 0, 0});
    squad.run(0.1);
    check(squad.board.alert_of_squad(kSquad).level == AlertLevel::combat && squad.count("alert.combat") == 1,
          "knowledge: the squad goes into combat with its leader");
}

void search_tests()
{
    {
        Scene scene;
        scene.perceive(kLeader, Sense::sight, {0, 0, 0});
        scene.run(2);
        check(!scene.board.begin_search(kSquad, kStranger, three_places()) &&
                  !scene.board.begin_search(kSquad, kOpponent, {}) &&
                  scene.board.begin_search(kSquad, kOpponent, three_places()),
              "knowledge: a search needs a perceived target and places");
        Belief belief;
        scene.board.belief(kSquad, kOpponent, belief);
        double total = 0;
        bool nearest_first = belief.places.size() == 3;
        for (const BeliefPlace& place : belief.places)
        {
            total += place.weight;
            nearest_first = nearest_first && place.weight <= belief.places[0].weight;
        }
        check(nearest_first && std::abs(total - 1) < 0.001,
              "knowledge: the belief starts where the target was perceived last");
        const std::vector<SearchTask> tasks = scene.board.search_tasks(kSquad, {kLeader, kSecond, kThird});
        check(tasks.size() == 2 && tasks[0].place != tasks[1].place && tasks[0].cover == kSecond &&
                  tasks[1].check == kThird && tasks[1].cover == kNoHandle,
              "knowledge: soldiers search in pairs and no place twice");

        scene.board.spot_seen(kSquad, 1, 0, kLeader, 1);
        scene.board.spot_seen(kSquad, 1, 1, kLeader, 1);
        scene.board.spot_seen(kSquad, 2, 0, kLeader, scene.settings.search.clear_chance * 0.5);
        check(!scene.board.search(kSquad).sectors[0].clear && !scene.board.report_sector(kSquad, 1),
              "knowledge: a sector is not clear while a spot was not seen well");
        scene.board.spot_seen(kSquad, 2, 0, kLeader, 1);
        scene.run(0.1);
        const SearchState half = scene.board.search(kSquad);
        check(half.phase == SearchPhase::running && half.sectors[0].clear && half.sectors[0].reported >= 0 &&
                  !half.sectors[1].clear && scene.count("status.sector_clear") == 1,
              "knowledge: a sector is clear and called out when every spot was seen");
        scene.board.spot_seen(kSquad, 3, 0, kThird, 1);
        scene.run(0.1);
        check(scene.board.search(kSquad).phase == SearchPhase::cleared && scene.count("search.cleared") == 1 &&
                  scene.board.alert_of_squad(kSquad).level == AlertLevel::suspicious,
              "knowledge: a search ends when all was seen, and the squad stays wary");
        check(!scene.cheated, "knowledge: a search never asks where the target really is");
    }
    {
        Scene scene;
        scene.perceive(kLeader, Sense::sight, {0, 0, 0});
        scene.run(2);
        scene.board.begin_search(kSquad, kOpponent, three_places());
        scene.run(1);
        scene.perceive(kLeader, Sense::sight, {400, 0, 0});
        scene.run(0.1);
        check(scene.board.search(kSquad).phase == SearchPhase::found && scene.count("search.found") == 1,
              "knowledge: seeing the target ends the search");
    }
    {
        Scene scene;
        scene.perceive(kLeader, Sense::sight, {0, 0, 0});
        scene.run(2);
        scene.board.begin_search(kSquad, kOpponent, three_places());
        scene.run(scene.settings.search.give_up_after + 1);
        check(scene.board.search(kSquad).phase == SearchPhase::given_up && scene.count("alert.still_near") == 1,
              "knowledge: a search without a sign is given up");
    }
}

void model_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.board.aimed_at(kOpponent, kLeader, true);
    Awareness aware = scene.board.awareness(kOpponent, kLeader);
    check(aware.aimed_at && aware.pre_aimed, "knowledge: an aim before anybody was in sight is remembered as that");
    scene.board.aimed_at(kOpponent, kLeader, false);
    scene.perceive(kLeader, Sense::sight, where);
    scene.board.looked_at(kOpponent, kLeader);
    const double once = scene.board.awareness(kOpponent, kLeader).level;
    scene.board.looked_at(kOpponent, kLeader);
    check(once > 0 && scene.board.awareness(kOpponent, kLeader).level == once,
          "knowledge: 1 look of the opponent counts once");
    scene.board.gave_away(kOpponent, kLeader);
    check(scene.board.awareness(kOpponent, kLeader).level > once, "knowledge: a noise makes the opponent more aware");
    scene.board.aimed_at(kOpponent, kLeader, true);
    aware = scene.board.awareness(kOpponent, kLeader);
    check(aware.level == 1 && !aware.pre_aimed, "knowledge: an opponent in sight who aims at him knows of him");

    const int shots = static_cast<int>(scene.settings.resources.magazine_shots / 2);
    for (int i = 0; i < shots; ++i)
        scene.board.witness(kLeader, kOpponent, "shot", where, true, 1, kNoHandle);
    const double left = scene.board.resources(kSquad, kOpponent).magazine;
    check(left > 0.4 && left < 0.6, "knowledge: every counted shot leaves the magazine");
    check(scene.board.observations(kSquad, 0).size() == 1, "knowledge: a burst is 1 record");
    check(scene.board.witness(kLeader, kOpponent, "reload", where, true, 1, kNoHandle) &&
              scene.board.resources(kSquad, kOpponent).reloading > 0.9,
          "knowledge: a reload that was seen is an opening");
    scene.run(scene.settings.resources.reload_time + 0.2);
    check(scene.board.resources(kSquad, kOpponent).reloading == 0, "knowledge: an opening closes");
    check(!scene.board.witness(kLeader, kOpponent, "reload", {90000, 0, 0}, false, 1, kNoHandle),
          "knowledge: what nobody could perceive is not recorded");
    const std::vector<Observation> records = scene.board.observations(kSquad, 0);
    check(records.size() == 2 && records[0].what == "shot" && records[1].what == "reload" &&
              records[1].observer == kLeader && records[1].player == kOpponent && records[1].by == KnownBy::seen &&
              scene.board.observations(kSquad, scene.now).empty(),
          "knowledge: records say who noticed what, oldest first");

    scene.board.witness(kLeader, kOpponent, "slide", where, true, 1, kNoHandle);
    check(scene.board.habits(kSquad, kOpponent).empty(), "knowledge: once is no habit");
    for (int i = 0; i < 6; ++i)
    {
        scene.run(scene.settings.observations.interval + 0.2);
        scene.board.witness(kLeader, kOpponent, "slide", where, true, 1, kNoHandle);
    }
    const std::vector<Habit> habits = scene.board.habits(kSquad, kOpponent);
    check(habits.size() == 1 && habits[0].what == "slide" && habits[0].share > 0.5 && habits[0].confidence > 0,
          "knowledge: a player who does it often has a habit");
    check(!scene.cheated, "knowledge: no model asks where the opponent really is");
}

double weight_of(const Belief& belief, std::uint32_t id)
{
    for (const BeliefPlace& place : belief.places)
        if (place.id == id)
            return place.weight;
    return 0;
}

void lost_tests()
{
    Scene scene;
    scene.ground = three_places();
    scene.perceive(kLeader, Sense::sight, {0, 0, 0});
    scene.run(3);
    Belief before, after;
    check(scene.board.belief(kSquad, kOpponent, before) && before.lost && before.places.size() == 3 &&
              scene.board.search(kSquad).phase == SearchPhase::none,
          "knowledge: a lost opponent is believed somewhere without a search");
    scene.in_view = [](const Vec3& place) { return place.x < 100; };
    scene.run(2);
    scene.board.belief(kSquad, kOpponent, after);
    check(weight_of(after, 1) < weight_of(before, 1),
          "knowledge: where somebody looks and sees nobody, nobody is likely to be");
    scene.in_view = [](const Vec3& place) { return place.x >= 300; };
    Vec3 edge;
    double part = 0;
    check(scene.board.reveal_point(kSquad, kOpponent, kLeader, edge, part) && part > 0 && edge.x >= 300 &&
              static_cast<double>(edge.x) <= 300 + scene.settings.search.reveal_step,
          "knowledge: the point of a way that comes into view is where to aim");
    Vec3 centre;
    check(scene.board.best_area(kSquad, kOpponent, 10000, centre, part) && std::abs(part - 1) < 0.001,
          "knowledge: a circle around everything holds the whole belief");
    scene.perceive(kLeader, Sense::sight, {400, 0, 0});
    scene.run(0.1);
    check(scene.board.belief(kSquad, kOpponent, after) && !after.lost, "knowledge: who is seen again is not lost");
    check(!scene.cheated, "knowledge: a belief never asks where the opponent really is");
}

void job_tests()
{
    Scene scene;
    scene.ground = three_places();
    scene.in_view = [](const Vec3& place) { return place.x < 100; };
    scene.working = false;
    scene.perceive(kLeader, Sense::sight, {0, 0, 0});
    scene.run(3);
    Belief before, after;
    scene.board.belief(kSquad, kOpponent, before);
    check(scene.looks == 0 && before.places.size() == 3, "knowledge: looking for the lost waits for a job");
    // Without a clock 1 job gets its turn per call.
    const auto work_off = [&scene] {
        for (int i = 0; i < 20; ++i)
            scene.kernel.work();
    };
    work_off();
    scene.board.belief(kSquad, kOpponent, after);
    check(scene.looks > 0 && weight_of(after, 1) < weight_of(before, 1), "knowledge: the job looks for the lost");
    check(scene.looks <= 9, "knowledge: rounds that waited are 1 look of 3 soldiers at 3 places, not many");

    scene.in_view = nullptr;
    scene.ground.resize(1);
    scene.run(scene.settings.search.reach_time);
    scene.board.belief(kSquad, kOpponent, before);
    work_off();
    scene.board.belief(kSquad, kOpponent, after);
    check(before.places.size() == 3 && after.lost && after.places.size() != 3,
          "knowledge: the ground of a wider circle is read by a job");
    scene.run(scene.settings.search.look_interval + 0.2);
    scene.board.clear();
    const int last = scene.looks;
    work_off();
    check(scene.looks == last, "knowledge: a job of a squad that is gone does nothing");
}

void zone_tests()
{
    Scene scene;
    scene.ground = three_places();
    scene.perceive(kLeader, Sense::sight, {0, 0, 0});
    scene.run(3);
    Belief before, after;
    scene.board.belief(kSquad, kOpponent, before);
    ZoneAnswer answer;
    answer.hold_sector = true;
    answer.search_near = true;
    answer.watch.push_back({400, 0, 0});
    scene.board.zone_seen(kLeader, kOpponent, answer, {400, 0, 0}, 50, 0);
    scene.board.belief(kSquad, kOpponent, after);
    check(weight_of(after, 3) > weight_of(before, 3), "knowledge: whoever hides in smoke is likelier to be near it");
    const AlertState state = scene.board.alert_of_member(kLeader);
    check(state.has_cause && state.cause.x == 400, "knowledge: a soldier watches the place the smoke covers");
}

void watched_tests()
{
    Scene scene;
    scene.perceive(kLeader, Sense::sight, {500, 0, 0});
    scene.board.aimed_at(kOpponent, kLeader, true);
    const std::vector<Handle> all{kLeader, kSecond, kThird};
    const std::vector<WatchedSoldier> watched = scene.board.watched(kOpponent, all);
    check(watched.size() == 3 && watched[2].soldier == kLeader && watched[0].state.unaware &&
              !watched[2].state.unaware,
          "knowledge: the one an opponent knows least of comes first");
    float yaw = 90, half = 0;
    check(scene.board.blind_arc(kOpponent, all, yaw, half) && std::abs(yaw) < 1 && std::abs(half - 180) < 1,
          "knowledge: the blind arc lies away from the only soldier it knows of");
    check(!scene.board.blind_arc(kOpponent, {kSecond}, yaw, half),
          "knowledge: without a soldier it knows of there is no blind arc");
}

void means_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.perceive(kLeader, Sense::sight, where);
    SeenWeapon gun;
    gun.name = "mp_weapon_test";
    gun.weapon_class = "shotgun";
    gun.magazine = 10;
    gun.reload_time = 6;
    SeenWeapon held;
    check(!scene.board.saw_weapon(kLeader, kOpponent, gun, {90000, 0, 0}, true, true) &&
              !scene.board.seen_weapon(kSquad, kOpponent, held),
          "knowledge: a weapon too far off is not told");
    check(scene.board.saw_weapon(kLeader, kOpponent, gun, where, true, false) &&
              scene.board.seen_weapon(kSquad, kOpponent, held) && held.weapon_class == "shotgun",
          "knowledge: a weapon in sight is known");
    WeaponFacts curve;
    double sure = 0;
    check(scene.board.seen_curve(kSquad, kOpponent, curve, sure) && curve.range == 900 && sure > 0.9,
          "knowledge: the curve of a weapon in sight is known");
    std::vector<std::pair<double, double>> points;
    check(scene.board.weapon_curve(kSquad, kOpponent, points) && points.size() > 2 && points.front().first == 0 &&
              points.back().first == 900 && points.front().second > points.back().second,
          "knowledge: the curve goes from close by to the end of the range");
    check(!scene.board.weapon_curve(kSquad, kStranger, points) && points.empty(),
          "knowledge: without a weapon there are no points");
    check(!scene.board.seen_curve(kSquad, kStranger, curve, sure),
          "knowledge: a weapon nobody saw has no curve");
    check(!scene.board.resources(kSquad, kOpponent).ability_seen,
          "knowledge: an ability nobody saw used is only assumed");
    ResourceEstimate told = scene.board.resources(kSquad, kOpponent);
    told.ability_ready = 0.5;
    scene.board.assume_resources(kSquad, kOpponent, told);
    const ResourceEstimate waits = scene.board.resources(kSquad, kOpponent);
    check(waits.ability_seen && std::abs(waits.ability_ready - 0.5) < 0.01,
          "knowledge: an ability that was used comes back");
    for (int i = 0; i < 5; ++i)
        scene.board.witness(kLeader, kOpponent, "shot", where, true, 1, kNoHandle);
    const double left = scene.board.resources(kSquad, kOpponent).magazine;
    check(left > 0.35 && left < 0.65, "knowledge: shots leave the magazine of the weapon that was seen");
    scene.board.witness(kLeader, kOpponent, "reload", where, true, 1, kNoHandle);
    scene.run(0.1);
    check(scene.board.resources(kSquad, kOpponent).reload_left > 5 && scene.count("knowledge.reloading") == 1,
          "knowledge: a reload takes as long as the weapon needs");
    scene.board.witness(kLeader, kOpponent, "heal", where, true, 8, kNoHandle);
    scene.run(0.1);
    const ResourceEstimate healing = scene.board.resources(kSquad, kOpponent);
    check(healing.healing > 0 && healing.heal_left > 7 && scene.count("knowledge.healing") == 1,
          "knowledge: healing takes as long as the item needs");
    scene.board.witness(kLeader, kOpponent, "heal_stop", where, true, 1, kNoHandle);
    check(scene.board.resources(kSquad, kOpponent).healing == 0, "knowledge: healing that was broken off is over");
    check(!scene.board.resources(kSquad, kOpponent).shield_known, "knowledge: a shield nobody saw is not known");
    scene.board.witness(kLeader, kOpponent, "shield", where, true, 0, kNoHandle);
    scene.run(0.1);
    const ResourceEstimate bare = scene.board.resources(kSquad, kOpponent);
    check(bare.shield_known && bare.shield == 0 && bare.shield_broken > 0.9 &&
              scene.count("knowledge.shield_broken") == 1,
          "knowledge: a shield that was seen to break is an opening");

    const Vec3 close{200, 0, 0};
    scene.run(scene.settings.observations.interval + 0.2);
    scene.way = 5000;
    check(!scene.board.witness(kLeader, kOpponent, "reload", close, false, 1, kNoHandle),
          "knowledge: a sound that has a long way round is not heard");
    scene.way = -1;
    check(scene.board.witness(kLeader, kOpponent, "reload", close, false, 1, kNoHandle),
          "knowledge: without a way the straight line counts");
}

void player_tests()
{
    Scene scene;
    for (int i = 0; i < 8; ++i)
    {
        scene.board.feed_move(kOpponent, "push");
        scene.board.feed_move(kOpponent, "reload");
    }
    scene.board.feed_move(kOpponent, "push");
    const std::vector<Prediction> next = scene.board.predictions(kSquad, kOpponent);
    double total = 0;
    for (const Prediction& one : next)
        total += one.chance;
    check(!next.empty() && next[0].what == "reload" && std::abs(total - 1) < 0.001,
          "knowledge: what a player does after a move is learned");

    scene.perceive(kLeader, Sense::sight, {500, 0, 0});
    scene.run(3);
    for (int i = 0; i < 8; ++i)
    {
        scene.board.plan_began(kSquad, "works");
        scene.board.plan_ended(kSquad, true);
        scene.board.plan_began(kSquad, "fails");
        scene.board.soldier_lost(kSquad);
        scene.board.soldier_lost(kSquad);
        scene.board.plan_ended(kSquad, false);
    }
    double good = 0, bad = 0;
    for (int i = 0; i < 100; ++i)
    {
        good += scene.board.tactic_weight(kSquad, "works");
        bad += scene.board.tactic_weight(kSquad, "fails");
    }
    check(good > bad && bad >= 100 * scene.settings.tactics.weight_min - 0.001 &&
              good <= 100 * scene.settings.tactics.weight_max + 0.001,
          "knowledge: a plan that works against a player is chosen more often");
    const auto idle_weight = [](double start) {
        Scene quiet;
        quiet.settings.tactics.start_reward = start;
        quiet.board.configure(quiet.settings);
        quiet.perceive(kLeader, Sense::sight, {500, 0, 0});
        quiet.run(1);
        for (int i = 0; i < 20; ++i)
        {
            quiet.board.plan_began(kSquad, "idle");
            quiet.board.plan_ended(kSquad, false);
        }
        double sum = 0;
        for (int i = 0; i < 100; ++i)
            sum += quiet.board.tactic_weight(kSquad, "idle");
        return sum;
    };
    check(idle_weight(0.2) < idle_weight(0.5), "knowledge: what a plan that got nowhere is worth is a setting");
    check(scene.board.tactic_weight(kSquad, "never tried") > 0, "knowledge: a new plan gets its chance");
    check(scene.board.balance(kOpponent) > scene.settings.challenge.high && scene.board.challenge(kSquad) == 0,
          "knowledge: the challenge band does nothing while it is off");
    KnowledgeSettings with_band = scene.settings;
    with_band.challenge.enabled = true;
    scene.board.configure(with_band);
    check(scene.board.challenge(kSquad) > 0, "knowledge: a player with the upper hand is pressed harder");

}

// What was learned of an opponent belongs to whoever learned it.
void mortal_memory_tests()
{
    constexpr SquadId kOther = kSquad + 1;
    const Vec3 where{500, 0, 0};
    const auto show = [&](Scene& scene, Handle soldier) {
        for (int i = 0; i < 8; ++i)
        {
            scene.board.witness(soldier, kOpponent, "slide", where, true, 1, kNoHandle);
            scene.run(scene.settings.observations.interval + 0.2);
        }
    };
    const auto habit_of = [](Scene& scene, SquadId id) { return !scene.board.habits(id, kOpponent).empty(); };
    const auto moves_of = [](Scene& scene, SquadId id) { return !scene.board.predictions(id, kOpponent).empty(); };

    Scene apart;
    apart.board.set_squad(kSquad, kLeader, {kLeader, kSecond});
    apart.board.set_squad(kOther, kThird, {kThird});
    show(apart, kLeader);
    check(habit_of(apart, kSquad) && !habit_of(apart, kOther), "knowledge: another squad does not learn it by itself");
    apart.board.removed(kLeader);
    check(habit_of(apart, kSquad), "knowledge: a squad mate who was told still knows it");
    apart.board.set_squad(kSquad, kNoHandle, {});
    apart.board.set_squad(kOther, kThird, {kThird, kSecond});
    check(habit_of(apart, kOther), "knowledge: he takes it along to another squad");
    apart.board.removed(kSecond);
    check(!habit_of(apart, kOther) && apart.board.players().empty(),
          "knowledge: with the last who learned it, it is gone");

    Scene mute;
    mute.settings.propagation.voice_distance = 0;
    mute.board.configure(mute.settings);
    mute.board.set_comms(kSecond, false);
    show(mute, kSecond);
    check(habit_of(mute, kSquad), "knowledge: a squad acts on what 1 of its living knows");
    mute.board.removed(kSecond);
    check(!habit_of(mute, kSquad), "knowledge: what nobody was told dies with him");

    Scene plans;
    plans.perceive(kLeader, Sense::sight, where);
    plans.run(3);
    plans.board.teach_tactic(kOpponent, "flank", 0, kSquad);
    plans.board.feed_move(kOpponent, "push", kSquad);
    for (const Handle soldier : {kLeader, kSecond, kThird})
    {
        check(moves_of(plans, kSquad), "knowledge: while 1 is alive the squad knows his moves");
        plans.board.removed(soldier);
    }
    plans.board.set_squad(kSquad, kNoHandle, {});
    plans.board.meet(kLeader);
    plans.board.set_squad(kSquad, kLeader, {kLeader});
    plans.perceive(kLeader, Sense::sight, where);
    plans.run(1);
    check(!habit_of(plans, kSquad) && plans.board.tactic_weight(kSquad, "flank") == 1,
          "knowledge: new soldiers start with nothing");

    // He killed 1 of them; only who saw it takes him for more dangerous.
    Scene feared;
    feared.board.set_squad(kSquad, kLeader, {kLeader, kThird});
    feared.perceive(kLeader, Sense::sight, where);
    feared.run(3);
    const auto danger = [&] {
        Contact known;
        return feared.board.contact_of_squad(kSquad, kOpponent, known) ? known.threat : -1.0;
    };
    const double calm = danger();
    feared.board.set_comms(kLeader, false);
    feared.settings.propagation.voice_distance = 0;
    feared.board.configure(feared.settings);
    feared.board.witness(kLeader, kOpponent, "kill", where, true, 1, kSecond);
    check(calm >= 0 && danger() > calm, "knowledge: a squad fears who killed 1 of its own");
    feared.board.removed(kLeader);
    check(danger() == calm, "knowledge: how dangerous he is known to be goes with the only witness");
}

void relevance_tests()
{
    Scene scene;
    const double calm = scene.board.relevance(kSecond);
    scene.perceive(kLeader, Sense::sight, {500, 0, 0});
    scene.run(0.1);
    check(scene.board.relevance(kLeader) > calm && calm > 0 && scene.board.relevance(kStranger) == 0,
          "knowledge: a soldier with an opponent in sight thinks first");
}

void queued_report_tests()
{
    PropagationSettings settings = Scene().settings.propagation;
    Reports reports;
    Report first;
    first.speaker = kSecond;
    first.squad = kSquad;
    first.contact.who = kOpponent;
    first.due = 1;
    reports.say(settings, first);
    check(reports.take_due(1).size() == 1, "knowledge: a report is said when it is due");
    Report second = first;
    second.due = 1.5;
    check(reports.say(settings, second) && reports.take_due(1.5).empty() &&
              reports.take_due(1.01 + settings.repeat_after).size() == 1,
          "knowledge: a second sighting waits for its turn and is not lost");
    Report third = first;
    third.contact.who = kStranger;
    third.due = 20;
    reports.say(settings, third);
    reports.interrupted(settings, kSecond, 20, 1);
    check(reports.take_due(20).empty() && !reports.take_due(21 + settings.speak_max).empty(),
          "knowledge: who is hit begins his report again");
}

Value place_rows()
{
    Value rows = Value::array();
    for (const SearchPlace& place : three_places())
        rows.add(Value::object()
                     .set("id", Value::num(place.id))
                     .set("position", Value::vec(place.position))
                     .set("sector", Value::num(place.sector))
                     .set("spots", Value::num(1)));
    return rows;
}

void script_tests()
{
    Scene scene;
    Registry registry;
    Problems problems;
    register_knowledge(registry, scene.board, &problems);
    check(problems.empty(), "knowledge: the registry takes every entry");

    std::string error;
    Value out;
    const auto takes = [&](const std::string& name, std::uint64_t who, const Value& value) {
        error.clear();
        const bool good = registry.set("knowledge." + name, who, value, error) &&
                          registry.get("knowledge." + name, who, out, error);
        check(good, ("knowledge: script sets and reads " + name).c_str());
    };
    const auto same = [&](const std::string& name, std::uint64_t who, const Value& value) {
        takes(name, who, value);
        check(out == value, ("knowledge: script reads back the same " + name).c_str());
    };
    const auto refused = [&](const std::string& name, std::uint64_t who, const Value& value) {
        error.clear();
        check(!registry.set("knowledge." + name, who, value, error) && !error.empty(),
              ("knowledge: script gets a reason for a refused " + name).c_str());
    };
    const auto works = [&](const std::string& name, const Value& args) {
        error.clear();
        out = Value();
        check(registry.call("knowledge." + name, args, out, error), ("knowledge: script calls " + name).c_str());
    };
    const auto fails = [&](const std::string& name, const Value& args) {
        error.clear();
        check(!registry.call("knowledge." + name, args, out, error) && !error.empty(),
              ("knowledge: script gets a reason when it cannot call " + name).c_str());
    };
    const auto list = [](Value row) { return Value::array().add(std::move(row)); };
    const auto told = [] {
        return Value::object().set("who", Value::ent(kOpponent)).set("position", Value::vec({300, 0, 0}));
    };
    const auto squad = [] { return Value::object().set("squad", Value::num(kSquad)); };
    const auto soldier = [] { return Value::object().set("soldier", Value::ent(kLeader)); };

    // Properties of a soldier.
    same("alert", kLeader, Value::str("combat"));
    refused("alert", kLeader, Value::str("angry"));
    refused("alert", kOpponent, Value::str("combat"));
    same("alert", kLeader, Value::str("relaxed"));
    same("suspicion", kLeader, Value::num(25));
    refused("suspicion", kLeader, Value::num(101));
    same("alert_cause", kLeader, Value::vec({1, 2, 3}));
    refused("alert_cause", kLeader, Value::num(1));
    for (const char* const name : {"contacts", "threats"})
    {
        takes(name, kLeader, list(told()));
        check(out.list.size() == 1 && out.list[0].entity_or("who", kNoHandle) == kOpponent,
              "knowledge: a soldier knows what script told him");
        refused(name, kLeader, list(Value::object().set("who", Value::ent(kOpponent))));
    }
    Contact contact;
    check(scene.board.contact_of_member(kLeader, kOpponent, contact) && contact.by == KnownBy::script &&
              !contact.visible,
          "knowledge: what script told is marked as told by script");
    takes("contacts", kLeader, Value::array());
    check(out.list.empty(), "knowledge: an empty list makes him forget");
    takes("awareness", kLeader, list(Value::object().set("who", Value::ent(kOpponent)).set("level", Value::num(0.5))));
    check(out.list.size() == 1 && out.list[0].number_or("level", 0) == 0.5, "knowledge: script reads the awareness");
    refused("awareness", kLeader, list(Value::object().set("level", Value::num(0.5))));
    same("comms", kLeader, Value::flag(false));
    same("comms", kLeader, Value::flag(true));
    refused("squad", kLeader, Value::num(1));
    check(registry.get("knowledge.squad", kLeader, out, error) && out == Value::num(kSquad),
          "knowledge: script reads the squad");

    // Properties of a squad.
    same("squad_alert", kSquad, Value::str("suspicious"));
    refused("squad_alert", kSquad, Value::str("angry"));
    refused("squad_alert", kSquad + 1, Value::str("combat"));
    same("squad_suspicion", kSquad, Value::num(0.5));
    refused("squad_suspicion", kSquad, Value::num(-1));
    for (const char* const name : {"squad_contacts", "squad_threats", "belief"})
    {
        takes(name, kSquad, list(told()));
        check(out.list.size() == 1 && out.list[0].entity_or("who", kNoHandle) == kOpponent,
              "knowledge: a squad knows what script told it");
        refused(name, kSquad, list(Value::object()));
    }
    const auto fact = [] {
        return Value::object().set("kind", Value::str("route_dangerous")).set("subject", Value::num(7));
    };
    takes("squad_facts", kSquad, list(fact()));
    check(out.list.size() == 1 && out.list[0].number_or("subject", 0) == 7, "knowledge: script reads a fact it taught");
    refused("squad_facts", kSquad, list(Value::object().set("kind", Value::str("no_such_fact"))));
    takes("search", kSquad,
          Value::object()
              .set("phase", Value::str("running"))
              .set("target", Value::ent(kOpponent))
              .set("places", place_rows()));
    check(out.text_or("phase", "") == "running", "knowledge: script starts a search");
    refused("search", kSquad, Value::object().set("phase", Value::str("found")));
    refused("sectors", kSquad, list(Value::object().set("id", Value::num(2))));
    works("spot_seen", squad().set("place", Value::num(3)));
    takes("sectors", kSquad, list(Value::object().set("id", Value::num(2))));
    takes("search", kSquad, Value::object().set("phase", Value::str("none")));
    check(out.text_or("phase", "") == "none", "knowledge: script ends a search");
    takes("resources", kSquad,
          list(Value::object().set("who", Value::ent(kOpponent)).set("magazine", Value::num(0.5))));
    check(out.list.size() == 1 && std::abs(out.list[0].number_or("magazine", 0) - 0.5) < 0.001,
          "knowledge: script reads the means it assumed");
    refused("resources", kSquad, list(Value::object().set("who", Value::ent(kOpponent)).set("hurt", Value::num(3))));

    // Properties of everybody.
    takes("habits", 0, list(Value::object().set("player", Value::ent(kOpponent)).set("what", Value::str("slide"))));
    refused("habits", 0, list(Value::object().set("player", Value::ent(kOpponent)).set("what", Value::str("shot"))));
    const auto seen = [] {
        return Value::object()
            .set("observer", Value::ent(kLeader))
            .set("player", Value::ent(kOpponent))
            .set("what", Value::str("reload"))
            .set("position", Value::vec({300, 0, 0}));
    };
    takes("observations", 0, list(seen()));
    check(out.list.size() == 1 && out.list[0].text_or("what", "") == "reload",
          "knowledge: script reads the record it made");
    refused("observations", 0, list(seen().set("what", Value::str("no_such_thing"))));

    // Queries.
    const auto about = [](Value args) { return args.set("who", Value::ent(kOpponent)); };
    works("soldiers", {});
    check(out.list.size() == 3, "knowledge: script lists the soldiers");
    works("squads", {});
    check(out.list.size() == 1, "knowledge: script lists the squads");
    works("contact", about(squad()));
    fails("contact", about(Value::object()));
    works("alert_state", soldier());
    works("facts", squad().set("kind", Value::str("route_dangerous")));
    works("belief_of", about(squad()));
    works("resources_of", about(squad()));
    works("awareness_of", about(soldier()));
    works("habits_of", Value::object().set("player", Value::ent(kOpponent)));
    works("observations_of", squad());
    const auto player = [] { return Value::object().set("player", Value::ent(kOpponent)); };
    const auto soldiers = [&] { return about(Value::object()).set("soldiers", list(Value::ent(kLeader))); };
    works("watched", soldiers());
    check(out.list.size() == 1, "knowledge: script reads who is watched");
    works("blind_arc", soldiers());
    works("reveal_point", about(squad()).set("soldier", Value::ent(kLeader)));
    works("best_area", about(squad()).set("radius", Value::num(500)));
    works("set_weapon", about(squad()).set("name", Value::str("mp_weapon_test")).set("magazine", Value::num(8)));
    fails("set_weapon", about(squad()).set("name", Value::str("")));
    works("weapon_of", about(squad()));
    check(out.number_or("magazine", 0) == 8, "knowledge: script reads the weapon it set");
    works("weapon_curve_of", about(squad()));
    works("set_shield", about(squad()).set("share", Value::num(0.5)));
    fails("set_shield", about(squad()).set("share", Value::num(2)));
    works("resources_of", about(squad()));
    check(out.number_or("shield", 0) == 0.5, "knowledge: script reads the shield it set");
    works("teach_move", player().set("move", Value::str("push")));
    fails("teach_move", player().set("move", Value::str("no_such_move")));
    works("predictions_of", player());
    check(!out.list.empty(), "knowledge: script reads the predictions");
    works("teach_tactic", player().set("plan", Value::str("flank")).set("reward", Value::num(1)));
    fails("teach_tactic", player().set("plan", Value::str("flank")).set("reward", Value::num(2)));
    works("tactic_weight", squad().set("plan", Value::str("flank")));
    works("challenge_of", squad());
    works("balance_of", player());
    works("relevance_of", Value::object().set("about", Value::num(kLeader)));

    // Commands.
    works("forget", about(squad()));
    check(scene.board.contacts_of_squad(kSquad).empty() && scene.board.contacts_of_member(kSecond).empty(),
          "knowledge: a squad forgets on command");
    fails("begin_search", squad().set("target", Value::ent(kOpponent)).set("places", place_rows()));
    works("tell", about(squad()).set("position", Value::vec({300, 0, 0})));
    works("say", about(soldier()));
    fails("say", soldier().set("who", Value::ent(kStranger)));
    works("tell_fact", squad().set("kind", Value::str("high_ground")).set("subject", Value::num(1)));
    works("forget_fact", squad().set("kind", Value::str("high_ground")).set("subject", Value::num(1)));
    check(out == Value::flag(true), "knowledge: a fact is forgotten on command");
    registry.set("knowledge.alert", kLeader, Value::str("relaxed"), error);
    works("raise_alert", soldier());
    check(out == Value::str("suspicious"), "knowledge: 1 step up");
    works("lower_alert", soldier());
    check(out == Value::str("relaxed"), "knowledge: 1 step down");
    works("stimulus", soldier().set("stimulus", Value::str("near_miss")).set("position", Value::vec({})));
    check(scene.board.alert_of_member(kLeader).level == AlertLevel::combat,
          "knowledge: a stimulus by script works like any other");
    fails("stimulus", soldier().set("stimulus", Value::str("no_such_sign")).set("position", Value::vec({})));
    works("begin_search", squad().set("target", Value::ent(kOpponent)).set("places", place_rows()));
    works("search_tasks", squad().set("soldiers", list(Value::ent(kLeader))));
    check(out.list.size() == 1, "knowledge: script hands out search tasks");
    works("release_search", squad().set("soldier", Value::ent(kLeader)));
    fails("report_sector", squad().set("sector", Value::num(2)));
    works("spot_seen", squad().set("place", Value::num(3)));
    works("report_sector", squad().set("sector", Value::num(2)));
    works("give_up_search", squad());
    fails("give_up_search", squad());
    works("end_search", squad());
    works("observe", seen().set("what", Value::str("slide")));

    works("vulnerabilities", about(squad()));
    fails("vulnerabilities", about(Value::object()));
    works("vulnerable", about(squad()));
    check(out.kind == Value::Kind::number, "knowledge: script reads how vulnerable somebody is");
    const auto daze = [&](double seconds, double strength) {
        return soldier().set("seconds", Value::num(seconds)).set("strength", Value::num(strength));
    };
    works("disorient", daze(3, 0.5));
    fails("disorient", daze(3, 2));
    works("disoriented", soldier());
    check(out.kind == Value::Kind::number && out.number > 0, "knowledge: script reads how disoriented he is");

    // What a soldier sees himself no script talks him out of.
    scene.perceive(kLeader, Sense::sight, {500, 0, 0});
    refused("contacts", kLeader, list(told()));
    fails("tell", about(soldier()).set("position", Value::vec({300, 0, 0})));
}

const Event* last(const Scene& scene, std::string_view kind)
{
    const auto found = std::find_if(scene.events.rbegin(), scene.events.rend(),
                                    [&](const Event& event) { return event.kind == kind; });
    return found != scene.events.rend() ? &*found : nullptr;
}

int count_weak(const Scene& scene, std::string_view row, std::string_view kind = "opponent.vulnerable")
{
    return static_cast<int>(std::count_if(scene.events.begin(), scene.events.end(), [&](const Event& event) {
        return event.kind == kind && event.text("kind") == row;
    }));
}

void vulnerability_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(0.1);
    check(count_weak(scene, "reloading") == 0, "knowledge: a reload nobody saw makes nobody vulnerable");
    scene.perceive(kLeader, Sense::sight, where);
    scene.board.witness(kLeader, kOpponent, "reload", where, true, 1, kNoHandle);
    scene.run(0.1);
    const Event* const told = last(scene, "opponent.vulnerable");
    check(count_weak(scene, "reloading") == 1 && told && told->subject == kOpponent && told->squad == kSquad,
          "knowledge: a reload somebody saw is a chance in the same tick");
    check(scene.board.vulnerable(kOpponent, kSquad) > 0 && scene.board.vulnerable(kStranger, kSquad) == 0 &&
              scene.board.vulnerable(kOpponent, kSquad + 1) == 0,
          "knowledge: only the squad that saw it knows of the chance");
    scene.run(8);
    check(count_weak(scene, "reloading", "opponent.recovered") == 1, "knowledge: the chance ends with the reload");

    // A row nobody wrote code for.
    Scene made;
    VulnerabilityRow row;
    row.id = "just_slid";
    row.from.fact = "since.slide";
    row.from.at_most = 3;
    row.base = 0.6;
    row.lasts_seconds = 3;
    row.again_after = 1;
    row.answers = {"press"};
    made.settings.vulnerabilities.rows = {row};
    made.board.configure(made.settings);
    made.perceive(kLeader, Sense::sight, where);
    made.board.witness(kLeader, kOpponent, "slide", where, true, 1, kNoHandle);
    made.run(0.1);
    const std::vector<Vulnerability> all = made.board.vulnerabilities(kOpponent, kSquad);
    check(all.size() == 1 && all[0].kind == "just_slid" && std::abs(all[0].strength - 0.6) < 0.001 &&
              all[0].confidence > 0 && all[0].until > made.now && all[0].until <= made.now + 3,
          "knowledge: a new row gives strength, confidence and an end");
    made.run(4);
    check(made.board.vulnerabilities(kOpponent, kSquad).empty(), "knowledge: and ends when its row says so");
    check(!scene.cheated && !made.cheated, "knowledge: a chance never comes from where an opponent really is");
}

void daze_tests()
{
    Scene scene;
    double until = 0, strength = 0;
    check(!scene.board.disoriented(kLeader, until, strength), "knowledge: nobody starts disoriented");
    scene.board.disorient(kLeader, 4, 0.8, "test");
    scene.run(0.1);
    check(scene.board.disoriented(kLeader, until, strength) && strength > 0.7 && strength <= 0.8 &&
              scene.count("soldier.disoriented") == 1,
          "knowledge: a blast disorients a soldier");
    const double first = strength;
    scene.board.disorient(kLeader, 1, 0.1, "test");
    scene.run(1);
    check(scene.board.disoriented(kLeader, until, strength) && strength < first &&
              scene.count("soldier.disoriented") == 1,
          "knowledge: it wears off, and a weaker one does not cut it short");
    const Vec3 where{500, 0, 0};
    scene.perceive(kLeader, Sense::sight, where);
    Contact seen;
    check(scene.board.contact_of_member(kLeader, kOpponent, seen) && seen.error_radius > 0 &&
              distance(seen.position, where) <= static_cast<float>(scene.settings.disorientation.memory_blur),
          "knowledge: a disoriented soldier is less sure where he saw somebody");
    scene.run(4);
    check(!scene.board.disoriented(kLeader, until, strength) && scene.count("soldier.recovered") == 1,
          "knowledge: he recovers once");
}

void hurt_by_tests()
{
    Scene scene;
    const std::vector<DamageKindRow>& kinds = scene.settings.damage_kinds.rows;
    const auto kind = [&](std::string_view id) {
        const auto found = std::find_if(kinds.begin(), kinds.end(), [&](const auto& row) { return row.id == id; });
        return found != kinds.end() ? &*found : nullptr;
    };
    const std::string_view head = body_part(scene.settings.body_parts, 1);
    check(head == "head" && body_part(scene.settings.body_parts, 6) == "leg" &&
              body_part(scene.settings.body_parts, 99).empty(),
          "knowledge: a hit group has the part of its row");
    scene.board.hurt_by(kLeader, kOpponent, kind("electric"), head, 0.25, {});
    scene.run(0.1);
    const Event* const told = last(scene, "soldier.hurt_by");
    check(told && told->source == kLeader && told->subject == kOpponent && told->text("part") == "head" &&
              told->text("kind") == "electric" && told->number("share", 0) == 0.25,
          "knowledge: a hit tells its kind, the part and the share of health");
    double until = 0, strength = 0;
    check(scene.board.disoriented(kLeader, until, strength), "knowledge: a shock disorients as its row says");
    scene.board.hurt_by(kSecond, kOpponent, kind("bullet"), "leg", 0.1, {});
    check(!scene.board.disoriented(kSecond, until, strength), "knowledge: a bullet does not");

    DamageKindSettings bits;
    DamageKindRow one;
    one.id = "both";
    one.types = {"A"};
    one.flags = {"B", "none"};
    bits.rows = {one, DamageKindRow{}};
    bits.rows[1].id = "rest";
    const std::vector<std::string> missing =
        bind_damage_kinds(bits, [](const std::string&, const std::string& name, std::int64_t& out) {
            out = name == "A" ? 4 : 8;
            return name != "none";
        });
    const auto id = [&](std::int64_t type, std::int64_t flags) {
        const DamageKindRow* const row = damage_kind(bits, type, flags);
        return row ? row->id : std::string();
    };
    check(missing.size() == 1 && id(4, 0) == "both" && id(0, 8) == "both" && id(1, 1) == "rest",
          "knowledge: a damage kind goes by the bits its names stand for");
}

void surrender_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(1);
    scene.board.surrendered(kOpponent, true);
    const auto known = [&] {
        for (const Fact& fact : scene.board.facts(kSquad))
            if (fact.kind == "surrendered" && fact.subject == kOpponent)
                return true;
        return false;
    };
    check(scene.board.contacts_of_squad(kSquad).empty() && scene.board.threats_of_member(kLeader).empty() && known(),
          "knowledge: whoever gave up is no contact any more, and the squad knows why");
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(1);
    check(scene.board.contacts_of_squad(kSquad).empty() && scene.board.vulnerabilities(kOpponent, kSquad).empty(),
          "knowledge: seeing him again makes him no threat");
    scene.board.surrendered(kOpponent, false);
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(1);
    check(!known() && scene.board.contacts_of_squad(kSquad).size() == 1, "knowledge: who fights again counts again");

    Scene ours;
    ours.board.surrendered(kLeader, true);
    ours.perceive(kLeader, Sense::sight, where);
    ours.run(3);
    check(ours.board.contacts_of_member(kLeader).empty() && ours.board.contacts_of_squad(kSquad).empty() &&
              !ours.board.witness(kLeader, kOpponent, "reload", where, true, 1, kNoHandle),
          "knowledge: a soldier who gave up tells his squad nothing");
}

// A man on the ground still sees, but nobody hears of it from him.
void downed_tests()
{
    Scene scene;
    const Vec3 where{500, 0, 0};
    scene.board.downed(kLeader, true);
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(3);
    check(!scene.board.contacts_of_member(kLeader).empty() && scene.board.contacts_of_squad(kSquad).empty(),
          "knowledge: a downed man reports no contact");
    scene.board.downed(kLeader, false);
    scene.perceive(kLeader, Sense::sight, where);
    scene.run(3);
    check(scene.board.contacts_of_squad(kSquad).size() == 1, "knowledge: helped up he does again");
}

void scan_tests()
{
    Scene scene;
    const Vec3 behind{600, 0, 0};
    scene.hidden = {{kOpponent, behind}};
    scene.board.scan(kSquad, kSecond, {500, 0, 0}, 300);
    scene.run(0.2);
    Contact contact;
    bool all = true;
    for (const Handle soldier : {kLeader, kSecond, kThird})
        all = all && scene.board.contact_of_member(soldier, kOpponent, contact) && !contact.visible &&
              distance(contact.position, behind) == 0;
    check(all && !scene.cheated, "knowledge: a scan shows the whole squad who is behind the wall, as not seen");
    const Vec3 later{700, 0, 0};
    scene.hidden = {{kOpponent, later}};
    scene.run(1);
    check(scene.board.contact_of_member(kLeader, kOpponent, contact) && distance(contact.position, behind) == 0,
          "knowledge: a scan is 1 look, nobody follows him afterwards");

    for (const bool ahead : {true, false})
    {
        Scene cone;
        cone.hidden = {{kOpponent, behind}};
        cone.board.scan(kSquad, kSecond, {0, 0, 0}, 3000, ahead ? Vec3{1, 0, 0} : Vec3{-1, 0, 0}, 125);
        cone.run(0.2);
        check(cone.board.contact_of_member(kLeader, kOpponent, contact) == ahead,
              ahead ? "knowledge: a scan finds who is in its cone" : "knowledge: a scan finds nobody behind its cone");
    }
}

class FakeRemains final : public Remains
{
  public:
    std::vector<Remain> all;

    std::vector<Remain> near(const Vec3& place, float range) const override
    {
        std::vector<Remain> out;
        for (const Remain& one : all)
            if (distance(one.place, place) <= range)
                out.push_back(one);
        return out;
    }
    bool mark_found(std::uint64_t id, Handle) override
    {
        for (Remain& one : all)
            if (one.id == id && !one.found)
                return one.found = true;
        return false;
    }
};

void discovery_tests()
{
    Scene scene;
    FakeRemains remains;
    Remain body;
    body.id = 1;
    body.was = 50;
    body.team = 2;
    body.place = {300, 0, 0};
    remains.all = {body};
    scene.board.discover(remains);
    check(!remains.all[0].found && scene.board.alert_of_member(kLeader).level == AlertLevel::relaxed,
          "knowledge: a body nobody sees is not found");
    scene.in_view = [](const Vec3&) { return true; };
    scene.board.discover(remains);
    scene.run(0.1);
    check(remains.all[0].found, "knowledge: a body in sight is found");
    int alarmed = 0;
    for (const Handle soldier : {kLeader, kSecond, kThird})
        alarmed += scene.board.alert_of_member(soldier).suspicion > 0;
    check(alarmed > 0, "knowledge: finding a body worries");
    remains.all = {body};
    remains.all[0].team = 3;
    scene.board.discover(remains);
    check(!remains.all[0].found, "knowledge: a dead opponent is nothing to find");
}

const npci_tests::Suite suite("knowledge", [] {
    vulnerability_tests();
    daze_tests();
    hurt_by_tests();
    surrender_tests();
    downed_tests();
    scan_tests();
    discovery_tests();
    settings_tests();
    nothing_known_tests();
    decay_tests();
    propagation_tests();
    memory_tests();
    game_state_tests();
    alert_tests();
    search_tests();
    model_tests();
    lost_tests();
    job_tests();
    zone_tests();
    watched_tests();
    means_tests();
    player_tests();
    mortal_memory_tests();
    relevance_tests();
    queued_report_tests();
    script_tests();
});
} // namespace
