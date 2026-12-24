// Tests of plugins/npc_intellect/ordnance: only what the level has is used, a question is answered from work done
// before, friends are kept clear, pauses hold, and a thing that was thrown is followed until it goes off.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/ordnance/ordnance_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kMan = 10, kMate = 11, kFoe = 90, kGiven = 700;
constexpr SquadId kSquad = 4;
const Vec3 kThere{1000, 0, 0};

OrdnanceSettings shipped()
{
    std::string text;
    read_file(npci_tests::profile_folder() / "ordnance.json", text);
    OrdnanceSettings out;
    Problems problems;
    const bool good = read_ordnance_settings(text, out, problems);
    check(good && problems.empty(), "ordnance: the shipped settings are read without a word");
    return out;
}

struct Range
{
    Kernel kernel;
    std::set<std::string> missing;              // weapons and tasks this level lacks
    bool ported = false;                        // it has the Titanfall 2 grenades too
    std::set<std::string> blocked;              // projectiles that find no way
    std::vector<std::string> likes;
    std::map<Handle, Vec3> places{{kMan, {}}, {kMate, {-300, 0, 0}}};
    bool able = true, lets_him = true;
    double rate = 1;
    int solved = 0;
    double load = 1; // of his supply
    spatial::Banking bank = spatial::Banking::blocked;
    std::vector<std::string> given;
    std::vector<std::string> left; // kinds that had something to do once out of the hand
    std::vector<Vec3> aims;
    std::vector<spatial::Zone> zones;
    std::vector<Event> events;
    double now = 100;
    OrdnanceCore core{kernel, ports()};

    Range()
    {
        kernel.listen([this](const Event& event) { events.push_back(event); });
        kernel.begin_tick(now, -1, -1);
        static const OrdnanceSettings settings = shipped();
        core.configure(settings);
    }
    OrdnancePorts ports()
    {
        OrdnancePorts out;
        out.loaded = out.can_run = [this](const std::string& name) {
            static const std::set<std::string> ports{
                "mp_weapon_resource_tf2_frag_grenade", "mp_weapon_resource_tf2_satchel",
                "mp_weapon_resource_tf2_thermite_grenade", "mp_weapon_resource_tf2_grenade_gravity",
                "mp_weapon_resource_tf2_grenade_emp"};
            return missing.count(name) == 0 && (ported || ports.count(name) == 0);
        };
        out.left = [this](Handle, const OrdnanceKind& kind, const Vec3&) { left.push_back(kind.id); };
        out.projectile = [](const std::string&) { return true; };
        out.able = [this](Handle, const std::string&) { return able; };
        out.preferred = [this](Handle) { return likes; };
        out.rate = [this](Handle) { return rate; };
        out.load = [this](Handle) { return load; };
        out.squad_of = [](Handle) { return kSquad; };
        out.place = [this](Handle npc, Vec3& feet, Vec3& hand) {
            const auto at = places.find(npc);
            if (at == places.end())
                return false;
            feet = at->second;
            hand = feet + Vec3{0, 0, 60};
            return true;
        };
        out.friends = [this](Handle, float) {
            std::vector<spatial::Friend> all;
            for (const auto& [who, at] : places)
                all.push_back({who, at});
            return all;
        };
        out.solve = [this](const ThrowWish& wish) {
            ++solved;
            bank = wish.bank;
            spatial::Throw made;
            made.found = blocked.count(wish.projectile) == 0;
            made.reason = made.found ? "" : "blocked";
            made.burst = made.landing = wish.target;
            made.aim = wish.target + Vec3{0, 0, 5};
            made.burst_seconds = 2;
            return made;
        };
        out.give = [this](Handle, const std::string& weapon) {
            given.push_back(weapon);
            return kGiven;
        };
        out.toss = [this](Handle, const Vec3& aim, Handle weapon, std::string& error) {
            if (weapon == kGiven)
                aims.push_back(aim);
            if (!lets_him)
                error = "a cease fire is ordered";
            return lets_him;
        };
        out.trigger = [this](Handle, const OrdnanceKind&, const Vec3&) { return lets_him; };
        out.zone = [this](const spatial::Zone& zone) { zones.push_back(zone); };
        return out;
    }
    void pass(double seconds)
    {
        for (const double end = now + seconds; now < end - 1e-6;)
        {
            now += 0.125;
            kernel.begin_tick(now, -1, -1);
            core.tick(now);
            kernel.work();
            kernel.deliver(now);
        }
    }
    std::string asked(const char* purpose, const Vec3& at = kThere)
    {
        std::string kind;
        const OrdnanceUse use{kMan, purpose, at, kFoe};
        if (core.can(use, kind))
            return kind;
        pass(1.5);
        return core.can(use, kind) ? kind : std::string();
    }
    int count(std::string_view kind) const
    {
        return static_cast<int>(
            std::count_if(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; }));
    }
    const Event* last(std::string_view kind) const
    {
        const auto at =
            std::find_if(events.rbegin(), events.rend(), [&](const Event& event) { return event.kind == kind; });
        return at == events.rend() ? nullptr : &*at;
    }
};

void choice_tests()
{
    {
        Range range;
        check(range.asked("flush") == "thermite", "ordnance: fire drives somebody out of his place first");
        range.missing = {"mp_weapon_thermite_grenade"};
        range.core.clear();
        check(range.asked("flush") == "frag", "ordnance: a kind this level has not loaded is skipped");
        const std::vector<std::string> kinds = range.core.kinds(kMan);
        check(!kinds.empty() && std::find(kinds.begin(), kinds.end(), "thermite") == kinds.end(),
              "ordnance: nor does he carry it");
        range.blocked = {"frag", "sticky"};
        range.core.clear();
        check(range.asked("flush") == "gas", "ordnance: a kind that finds no way gives way to the next");
        range.missing.insert({"mp_weapon_grenade_gas"});
        range.core.clear();
        check(range.asked("flush").empty(), "ordnance: with nothing left the answer is no");
    }
    {
        Range range;
        range.likes = {"mp_weapon_frag_grenade"};
        check(range.asked("flush") == "frag", "ordnance: what his role prefers goes before the order of effects");
        check(range.asked("no such purpose").empty(), "ordnance: an unknown purpose is refused");
    }
    {
        Range range;
        range.able = false;
        check(range.asked("scan", {400, 0, 0}).empty(), "ordnance: who has not the ability does not scan");
        range.able = true;
        range.core.clear();
        check(range.asked("scan", {400, 0, 0}) == "scan" && range.asked("scan", {9000, 0, 0}).empty(),
              "ordnance: a scan is for places it reaches");
    }
}

void ported_tests()
{
    Range range;
    range.ported = true;
    check(range.asked("kill") == "frag_tf2", "ordnance: a ported grenade goes before the one of this game");
    range.missing = {"ordnance.satchel"};
    range.core.clear();
    const std::vector<std::string> without = range.core.kinds(kMan);
    check(std::find(without.begin(), without.end(), "satchel") == without.end(),
          "ordnance: a satchel nobody can set off is not carried");
    range.missing.clear();
    range.core.clear();
    range.likes = {"mp_weapon_resource_tf2_satchel"};
    std::string error;
    check(range.asked("kill") == "satchel" && range.core.use({kMan, "kill", kThere, kFoe}, error) && range.left.empty(),
          "ordnance: a satchel in the hand is left alone");
    range.core.left_hand(kMan, nullptr);
    range.pass(0.25);
    check(range.left == std::vector<std::string>{"satchel"}, "ordnance: its task runs once it is out of the hand");
    range.able = false;
    range.core.clear();
    const std::vector<std::string> plain = range.core.kinds(kMan);
    check(std::find(plain.begin(), plain.end(), "satchel") == plain.end() &&
              std::find(plain.begin(), plain.end(), "gas") == plain.end(),
          "ordnance: charges and gas are for those trained for them");
}

void ahead_tests()
{
    Range range;
    range.core.prepare({kMan, "kill", kThere, kFoe});
    range.solved = 0;
    std::string kind;
    check(!range.core.can({kMan, "kill", kThere, kFoe}, kind) && range.solved == 0,
          "ordnance: a question never works anything out itself");
    range.pass(1);
    range.solved = 0;
    check(range.core.can({kMan, "kill", kThere, kFoe}, kind) && kind == "frag" && range.solved == 0,
          "ordnance: it is answered from what was worked out before");
    check(!range.core.can({kMan, "kill", {1000, 600, 0}, kFoe}, kind),
          "ordnance: an answer does not count for another place");
    range.pass(1);
    check(range.core.can({kMan, "kill", {1000, 600, 0}, kFoe}, kind), "ordnance: until that is worked out too");
}

void safety_tests()
{
    Range range;
    range.places[kMate] = {900, 0, 0};
    check(range.asked("kill") != "frag" && range.asked("screen") == "smoke",
          "ordnance: no blast on a friend, but smoke does him no harm");
    range.places[kMate] = {-300, 0, 0};
    range.core.clear();
    check(range.asked("kill") == "frag", "ordnance: with him gone the blast is allowed");
    check(range.asked("screen") == "electric_smoke_tf2", "ordnance: and the screen is electric smoke");
    range.missing.insert("mp_weapon_resource_tf2_grenade_electric_smoke");
    range.core.clear();
    check(range.asked("screen") == "electric_smoke", "ordnance: without the port it is the game's own");
    range.missing.insert("mp_weapon_grenade_electric_smoke");
    range.core.clear();
    check(range.asked("screen") == "smoke", "ordnance: with neither it is plain smoke");
    range.missing.clear();
    range.core.clear();
    range.places[kMate] = {900, 0, 0};
    std::string error;
    check(range.core.use({kMan, "kill", kThere, kFoe}, error) ? range.given.back() != "mp_weapon_frag_grenade"
                                                             : !error.empty(),
          "ordnance: the throw itself is judged by where people are now");
}

void throw_tests()
{
    Range range;
    std::string error, kind;
    check(range.core.use({kMan, "kill", kThere, kFoe}, error) && range.given.size() == 1 &&
              distance(range.aims.at(0), {1000, 0, 5}) < 1,
          "ordnance: he gets the weapon and throws at the point the arc needs");
    range.pass(0.25);
    const Event* const thrown = range.last("ordnance.thrown");
    check(thrown && thrown->source == kMan && thrown->subject == kFoe && thrown->squad == kSquad &&
              thrown->text("kind") == "frag" && thrown->text("purpose") == "kill" &&
              distance(thrown->position, kThere) < 1,
          "ordnance: the others hear what was thrown and where it goes off");
    check(!range.core.can({kMan, "flush", kThere, kFoe}, kind) && range.count("ordnance.burst") == 0,
          "ordnance: 1 at a time, and nothing went off yet");
    range.core.left_hand(kMan, nullptr);
    range.pass(3.25);
    check(range.count("ordnance.burst") == 1, "ordnance: it goes off once");
    check(range.asked("kill").empty(), "ordnance: the pause of the squad holds");
    range.pass(40);
    check(range.asked("kill") == "frag", "ordnance: and ends");
    range.rate = 0;
    check(range.asked("kill").empty(), "ordnance: a rate of 0 is never");
    range.rate = 1;
    range.lets_him = false;
    check(!range.core.use({kMan, "kill", kThere, kFoe}, error) && error == "a cease fire is ordered" &&
              range.count("ordnance.thrown") == 1,
          "ordnance: a throw that is refused says why and is no event");
}

void effect_tests()
{
    {
        Range range;
        std::string error;
        check(range.core.use({kMan, "screen", kThere, kNoHandle}, error) && range.zones.empty(),
              "ordnance: no smoke before it lands");
        range.pass(1);
        range.core.left_hand(kMan, nullptr);
        range.pass(3.25);
        const Event* const smoke = range.last("ordnance.smoke");
        check(range.zones.size() == 1 && range.zones[0].blocks_sight && range.zones[0].ends > range.zones[0].starts &&
                  distance(range.zones[0].centre, kThere) < 1 && smoke && smoke->number("seconds", 0) > 0,
              "ordnance: smoke hides what is behind it and ends");
    }
    {
        Range range;
        std::string error;
        check(range.core.use({kMan, "scan", {400, 0, 0}, kNoHandle}, error) && range.given.empty(),
              "ordnance: a scan is set off, not thrown");
        range.pass(0.25);
        const Event* const scan = range.last("ordnance.scan");
        check(scan && scan->squad == kSquad && scan->number("radius", 0) > 0 && range.count("ordnance.thrown") == 0,
              "ordnance: the squad hears of the scan");
        check(scan && scan->number("cone", 0) > 0 && scan->number("dir_x", 0) > 0.9,
              "ordnance: the scan has a direction and a width");
    }
    {
        Range range;
        std::string error;
        double burst = 0;
        range.core.use({kMan, "kill", kThere, kFoe}, error);
        check(range.core.throwing(kMan, burst) && burst > 0 && !range.core.throwing(kMate, burst),
              "ordnance: he throws until it has left his hand");
        range.core.held_back(kMan);
        range.pass(6);
        check(range.count("ordnance.burst") == 0 && range.count("ordnance.held_back") == 1 &&
                  !range.core.throwing(kMan, burst),
              "ordnance: a throw that never left his hand does not go off");
    }
    {
        Range range;
        std::string error;
        const Vec3 lands{1040, 0, 0};
        range.core.use({kMan, "kill", kThere, kFoe}, error);
        range.pass(1.5);
        range.core.left_hand(kMan, nullptr);
        range.core.left_hand(kMan, &lands);
        range.places.erase(kMan);
        range.core.gone(kMan);
        range.pass(2.5);
        const Event* const burst = range.last("ordnance.burst");
        check(burst && burst->position.x == 1040, "ordnance: what left the hand goes off though the thrower is dead");
    }
    {
        Range range;
        std::string error;
        range.core.use({kMan, "kill", kThere, kFoe}, error);
        range.core.gone(kMan);
        range.pass(5);
        check(range.count("ordnance.burst") == 0, "ordnance: who dies with it in his hand throws nothing");
    }
}

void settings_tests()
{
    OrdnanceSettings out = shipped();
    const std::size_t kinds = out.kinds.size();
    Problems problems;
    check(!read_ordnance_settings(R"({"format": "npc-intellect-ordnance-v1", "kinds": [], "purposes": []})", out,
                                  problems) &&
              !problems.empty() && out.kinds.size() == kinds,
          "ordnance: bad settings are refused with a reason and the old ones stay");
}

// How many he has, and how long everybody waits.
void supply_tests()
{
    const OrdnanceSettings settings = shipped();
    std::string error, why;
    {
        Range range;
        range.load = 0;
        check(!range.core.ready(kMan, "clear", why) && !why.empty() && range.core.supply(kMan) == 0,
              "ordnance: who was given none throws none");
        range.core.set_supply(kMan, 2);
        check(range.core.ready(kMan, "clear", why), "ordnance: a script hands him some");
        check(!range.asked("clear").empty() && range.bank == spatial::Banking::first,
              "ordnance: into a room it goes off a wall if there is a way");
        check(range.core.use({kMan, "clear", kThere, kFoe}, error) && range.core.supply(kMan) == 1,
              "ordnance: a throw costs him 1");
        range.core.left_hand(kMan, nullptr);
        range.pass(5);
        check(!range.core.ready(kMan, "kill", why) && !range.core.ready(kMate, "clear", why),
              "ordnance: then the whole squad waits");
        range.pass(120);
        check(range.core.ready(kMan, "clear", why) && !range.asked("clear").empty() &&
                  range.core.use({kMan, "clear", kThere, kFoe}, error),
              "ordnance: and can again after the pause");
        range.core.left_hand(kMan, nullptr);
        range.pass(300);
        check(range.core.supply(kMan) == 0 && !range.core.ready(kMan, "clear", why) && range.asked("kill").empty(),
              "ordnance: no pause brings back what is used up");
    }
    {
        Range range;
        const int had = (range.core.set_supply(kMan, 2), range.core.supply(kMan));
        range.asked("clear");
        check(range.core.use({kMan, "clear", kThere, kFoe}, error), "ordnance: thrown");
        range.core.held_back(kMan);
        range.pass(0.25);
        check(range.count("ordnance.held_back") == 1 && range.core.supply(kMan) == had,
              "ordnance: one that never left his hand he still has");
    }
}

const npci_tests::Suite suite("ordnance", [] {
    supply_tests();
    settings_tests();
    choice_tests();
    ported_tests();
    ahead_tests();
    safety_tests();
    throw_tests();
    effect_tests();
});
} // namespace
