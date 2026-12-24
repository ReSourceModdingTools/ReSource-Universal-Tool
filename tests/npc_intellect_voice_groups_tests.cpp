// Every group of recorded lines a grunt has must have something in a fight that makes him say it. Each situation below
// is an event as a module publishes it, with what the comms module knows of it, and goes through the shipped rows of
// comms.json with all recorded lines there. A group without a situation, or 1 that is never heard in its own, fails.
#include "../plugins/npc_intellect/comms/bus_core.hpp"
#include "../plugins/npc_intellect/comms/world_facts.hpp"
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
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
constexpr Handle kLeader = 1, kSpeaker = 2, kEnemy = 1000;
constexpr SquadId kSquad = 1;

struct Situation
{
    const char* group;
    const char* event;
    std::vector<std::pair<const char*, double>> numbers;
    std::vector<std::pair<const char*, const char*>> texts;
};

const std::vector<Situation>& situations()
{
    static const std::vector<Situation> rows = {
        {"allygruntdown", "casualty.down", {{"losses", 1}}, {}},
        {"allygruntdownNoTarget", "casualty.down", {{"losses", 1}}, {}},
        {"detectPlyrLowHealth", "player_action.hurt", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"detectPlyrReload", "player_action.reload", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"enemytitandown", "status.target_down", {}, {{"subject_class", "titan"}}},
        {"enemytitanspotcall", "contact.new", {{"visible", 1}}, {{"subject_class", "titan"}}},
        {"engageenemycloakedpilot", "player_action.cloak", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"engageenemygrunt", "contact.new", {{"militia", 1}, {"visible", 1}}, {{"subject_class", "human"}}},
        {"engagepilotenemy", "contact.reacquired", {{"subject_human", 1}, {"visible", 1}}, {{"subject_class", "pilot"}}},
        {"engagingProwler", "contact.new", {{"visible", 1}}, {{"subject_class", "prowler"}}},
        {"engagingSpectre", "contact.new", {{"visible", 1}}, {{"subject_class", "spectre"}}},
        {"engagingSpectreHacked", "scene.machine_turned", {}, {{"subject_class", "spectre"}}},
        {"engagingStalker", "status.suppressing", {{"visible", 1}}, {{"subject_class", "stalker"}}},
        {"fleePlayerTitan", "backup.request", {{"squad_alive", 4}}, {{"subject_class", "titan"}, {"callsign", "told"}}},
        {"fleePlayerTitanBuildingCall", "order.take_cover", {}, {{"place", "cover"}, {"surroundings", "building"}}},
        {"fleePlayerTitanBuildingResponse", "acknowledge.moving", {}, {{"surroundings", "building"}}},
        {"fleePlayerTitanCall", "contact.new", {}, {{"subject_class", "titan"}}},
        {"fleePlayerTitanGroupCall", "morale.withdrawing", {}, {}},
        {"fleePlayerTitanGroupResponse", "acknowledge.cover", {}, {}},
        {"fleePlayerTitanResponse", "acknowledge.moving", {{"chased", 1}}, {{"subject_class", "titan"}}},
        {"grenadeOutCall", "world.grenade_thrown", {}, {{"grenade_kind", "frag"}}},
        {"grenadecall", "warning.grenade", {}, {{"grenade_kind", "frag"}}},
        {"grenaderesponse", "warning.grenade_answer", {}, {}},
        {"gruntkillstitan", "status.target_down", {}, {{"subject_class", "titan"}}},
        {"killenemygrunt", "status.target_down", {{"militia", 1}}, {{"subject_class", "human"}}},
        {"killenemypilot", "status.target_down", {{"subject_human", 1}}, {{"subject_class", "pilot"}}},
        {"killenemyspectre", "status.target_down", {}, {{"subject_class", "spectre"}}},
        {"lostVisualOnPlyr", "contact.lost", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"lostVisualOnPlyrCall", "contact.lost", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"lostVisualOnPlyrRspnsNeg", "contact.negative", {}, {}},
        {"lostVisualOnPlyrSuppressStart", "order.suppress", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"plyrDist20", "contact.new", {{"distance_m", 20}, {"visible", 1}}, {{"subject_class", "player"}}},
        {"plyrDist25", "contact.new", {{"distance_m", 25}, {"visible", 1}}, {{"subject_class", "player"}}},
        {"plyrDist30", "contact.new", {{"distance_m", 30}, {"visible", 1}}, {{"subject_class", "player"}, {"bearing", "ahead"}}},
        {"plyrDist35", "contact.new", {{"distance_m", 35}, {"visible", 1}}, {{"subject_class", "player"}}},
        {"plyrFastMovingTarget", "player_action.fast_movement", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"plyrUsedTimeShift2", "contact.lost", {{"subject_human", 1}}, {}},
        {"plyrUsedTimeShiftCall", "player_action.phase", {{"subject_human", 1}}, {}},
        {"plyrUsedTimeShiftRspns", "contact.reacquired", {{"visible", 1}}, {}},
        {"reactDroneSpawnFriendly", "scene.friend_appears", {}, {{"subject_class", "flyingdrone"}}},
        {"reactGrenadeArc", "status.blinded", {}, {{"grenade_kind", "arc"}}},
        {"reactGrenadeElecSmoke", "warning.ability area", {}, {{"grenade_kind", "electric_smoke"}}},
        {"reactGrenadeGravity", "warning.grenade", {}, {{"grenade_kind", "gravity"}}},
        {"reactGrenadeThermite", "warning.grenade", {}, {{"grenade_kind", "thermite"}}},
        {"reactHolopilot", "world.opponent_uncovered", {{"subject_human", 1}}, {{"subject_class", "player"}}},
        {"reactHolopilotDecoy", "scene.decoy", {}, {}},
        {"reactPlyrCombatWallrun", "contact.moved", {{"target_fast", 1}, {"target_moving", 1}, {"subject_human", 1}}, {}},
        {"reactPlyrMultiKill", "player_action.kill", {{"losses", 2}, {"subject_human", 1}}, {{"subject_class", "player"}}},
        {"reactReaperFriendlyArrives", "scene.friend_appears", {}, {{"subject_class", "super_spectre"}}},
        {"reactSpectreEnemyMid", "contact.new", {}, {{"subject_class", "spectre"}}},
        {"reactSpectreProxFriendly", "scene.friend_near", {}, {{"subject_class", "spectre"}}},
        {"reactTickSpawnFriendly", "scene.friend_appears", {}, {{"subject_class", "frag_drone"}}},
        {"reactTicksNearby", "contact.new", {}, {{"subject_class", "frag_drone"}}},
        {"reactTitanCloseEnemy", "contact.new", {}, {{"subject_class", "titan"}}},
        {"reactTitanfallFriendlyArrives", "scene.friend_near", {}, {{"subject_class", "titan"}}},
        {"reactTitanfallFriendlyInbound", "scene.friend_appears", {}, {{"subject_class", "titan"}}},
        {"reactTurretActivationFriendly", "scene.friend_appears", {}, {{"subject_class", "turret"}}},
        {"reaquirePlyrDistClose", "contact.reacquired", {{"subject_human", 1}, {"distance_m", 10}, {"visible", 1}}, {}},
        {"reaquirePlyrDistMid", "contact.reacquired", {{"subject_human", 1}, {"distance_m", 30}, {"visible", 1}}, {}},
        {"reaquirePlyrVectAbove", "contact.reacquired", {}, {{"subject_class", "player"}, {"bearing_height", "above"}}},
        {"reaquirePlyrVectBehind", "contact.reacquired", {}, {{"subject_class", "player"}, {"bearing", "behind"}}},
        {"reaquirePlyrVectBelow", "contact.reacquired", {{"subject_human", 1}}, {{"bearing_height", "below"}}},
        {"reaquirePlyrVectFlanking", "contact.moved", {{"target_moving", 1}}, {{"subject_class", "player"}, {"bearing", "side"}}},
        {"shieldTakingDmg", "status.shield", {}, {}},
        {"spotclosetitancall", "contact.new", {}, {{"subject_class", "titan"}}},
        {"spotenemygrunt", "contact.new", {{"militia", 1}}, {{"subject_class", "human"}}},
        {"spotenemypilot", "contact.new", {{"visible", 1}}, {{"subject_class", "pilot"}}},
        {"spotenemyspectre", "contact.new", {{"distance_m", 10}}, {{"subject_class", "spectre"}}},
        {"squaddeplete", "casualty.last_survivor", {{"squad_alive", 1}}, {}},
        {"targetPlyrDistClose", "contact.new", {{"visible", 1}, {"subject_human", 1}}, {{"subject_class", "player"}}},
        {"targetPlyrMovingMid", "contact.moved", {{"target_moving", 1}, {"distance_m", 30}}, {{"subject_class", "player"}}},
        {"titancheer", "scene.friend_appears", {}, {{"subject_class", "titan"}}},
        {"transAlertToCombatInit", "alert.combat", {{"squad_alive", 4}}, {{"subject_class", "player"}}},
        {"transCombatToAlert", "alert.still_near", {{"squad_alive", 4}, {"subject_human", 1}}, {}},
        {"transCombatToAlertInit", "contact.lost", {{"squad_alive", 4}}, {}},
        {"transIdleToAlertInit", "alert.heard_shots", {{"squad_alive", 4}}, {}},
        {"transIdleToCombatInit", "alert.combat", {}, {{"bearing", "ahead"}, {"subject_class", "player"}}},
        {"usingGrenadeElecSmoke", "world.grenade_thrown", {}, {{"grenade_kind", "electric_smoke"}}},
        {"usingGrenadeThermite", "world.grenade_thrown", {}, {{"grenade_kind", "thermite"}}},
    };
    return rows;
}

// "diag_imc_grunt3_bc_grenadecall_02b_L2" is a line of group "grenadecall". Empty: not a grunt's line.
std::string group_of(std::string_view event, std::string& voice)
{
    constexpr std::string_view kBegin = "diag_imc_grunt", kMiddle = "_bc_";
    if (event.substr(0, kBegin.size()) != kBegin)
        return {};
    const std::size_t middle = event.find(kMiddle, kBegin.size());
    if (middle == std::string_view::npos)
        return {};
    voice = std::string(event.substr(kBegin.size(), middle - kBegin.size()));
    std::string_view rest = event.substr(middle + kMiddle.size());
    // The group ends where the number of the line begins.
    for (std::size_t at = rest.find('_'); at != std::string_view::npos; at = rest.find('_', at + 1))
        if (at + 1 < rest.size() && rest[at + 1] >= '0' && rest[at + 1] <= '9')
            return std::string(rest.substr(0, at));
    return {};
}

// The recorded lines of the grunts with what they can say, by the shipped list. group by event name.
bool grunt_lines(Catalog& out, std::map<std::string, std::string>& groups)
{
    std::string text_in, error;
    read_file(npci_tests::profile_folder() / "voice-lines.json", text_in);
    rapidjson::Document document;
    if (!parse_json(text_in, document, error))
        return false;
    const Json* const claims = member(document, "claims");
    const Json* const events = member(document, "events");
    if (!claims || !claims->IsArray() || !events || !events->IsObject())
        return false;
    std::vector<LineClaim> known;
    Problems problems;
    for (const Json& row : claims->GetArray())
    {
        LineClaim claim;
        read_claim(row, claim, "claims", problems);
        known.push_back(claim);
    }
    std::map<std::string, int> voices;
    for (const auto& row : events->GetObject())
    {
        Take take;
        take.event = row.name.GetString();
        std::string voice;
        const std::string group = group_of(take.event, voice);
        if (group.empty())
            continue;
        const auto [at, added] = voices.emplace(voice, static_cast<int>(out.voices.size()));
        if (added)
            out.voices.push_back(voice);
        take.voice = at->second;
        take.line = take.event.substr(take.event.find("_bc_"));
        take.duration = 1.5;
        for (const Json& kind : row.value[0].GetArray())
            take.kinds.emplace_back(kind.GetString());
        for (const Json& index : row.value[1].GetArray())
            take.claims.push_back(known.at(index.GetUint()));
        groups[take.event] = group;
        out.takes.push_back(std::move(take));
    }
    return problems.empty() && !out.takes.empty();
}

struct Street final : BusWorld
{
    const std::map<std::string, std::string>& groups;
    std::set<std::string> heard;

    explicit Street(const std::map<std::string, std::string>& groups_in) : groups(groups_in)
    {
    }
    bool alive(Handle) const override
    {
        return true;
    }
    std::vector<Handle> members(SquadId) const override
    {
        return {kLeader, kSpeaker, 3, 4};
    }
    SquadId squad_of(Handle who) const override
    {
        return who == kEnemy ? kNoSquad : kSquad;
    }
    Handle speaker(SpeakerRule rule, const Event& event) const override
    {
        return rule == SpeakerRule::leader ? kLeader : event.source;
    }
    Audience audience(Handle) const override
    {
        Audience out;
        out.heard = out.seen = true;
        return out;
    }
    bool mute(Handle) const override
    {
        return false;
    }
    double delay_scale(Handle) const override
    {
        return 1;
    }
    void add_facts(Event& what) const override
    {
        what.set("calm", 0.0);
    }
    bool has_sound(const Take&) const override
    {
        return true;
    }
    bool play(Handle, const Take& take, bool, const std::vector<Taps::Receiver>&) override
    {
        heard.insert(groups.at(take.event));
        return true;
    }
    void stop(Handle) override
    {
    }
    bool in_voice_reach(Handle, Handle) const override
    {
        return true;
    }
    bool believed_place(const Event&, Vec3&) const override
    {
        return false;
    }
};

void group_tests()
{
    std::string text_in, error;
    read_file(npci_tests::profile_folder() / "comms.json", text_in);
    rapidjson::Document document;
    BusSettings rows;
    Problems problems;
    check(parse_json(text_in, document, error) && read_bus(document, rows, problems),
          "voice groups: the shipped rows can be read");
    Catalog lines;
    std::map<std::string, std::string> groups;
    check(grunt_lines(lines, groups), "voice groups: the shipped list of lines can be read");
    std::set<std::string> all;
    for (const auto& [event, group] : groups)
        all.insert(group);

    for (const std::string& group : all)
        check(std::any_of(situations().begin(), situations().end(),
                          [&](const Situation& row) { return group == row.group; }),
              ("voice groups: " + group + " has a situation").c_str());

    // Only words the game side gives a direction.
    std::set<std::string> sides;
    for (int degrees = 0; degrees < 360; degrees += 15)
        sides.insert(bearing({1, 0, 0},
                             {std::cos(static_cast<float>(degrees) * 0.0174533f),
                              std::sin(static_cast<float>(degrees) * 0.0174533f), 0},
                             0.7));
    const auto known_sides = [&](const std::vector<LineClaim>& claims) {
        return std::all_of(claims.begin(), claims.end(), [&](const LineClaim& claim) {
            return claim.fact != "bearing" || std::all_of(claim.is.begin(), claim.is.end(), [&](const std::string& side) {
                       return sides.count(side) != 0;
                   });
        });
    };
    check(std::all_of(rows.listens.begin(), rows.listens.end(),
                      [&](const ListenRow& row) { return known_sides(row.when); }) &&
              std::all_of(lines.takes.begin(), lines.takes.end(),
                          [&](const Take& take) { return known_sides(take.claims); }),
          "voice groups: every direction asked for is 1 the game side gives");

    for (const Situation& row : situations())
    {
        Kernel kernel;
        KernelSettings how;
        how.seed = 1;
        kernel.configure(how);
        Bus bus{kernel};
        bus.configure(rows);
        bus.set_catalog(lines);
        Street street(groups);
        double now = 1;
        // Often enough that every line of every voice had its turn, with the pauses between 2 of the same kind over.
        for (int round = 0; round < 400 && !street.heard.count(row.group); ++round, now += 100)
        {
            kernel.begin_tick(now, -1, -1);
            const Handle who = 1 + round % 4;
            for (Handle man = 1; man <= 4; ++man)
                bus.enlist(street, man, kSquad, man == kLeader);
            Event event{row.event};
            event.source = who;
            event.subject = kEnemy;
            event.squad = kSquad;
            for (const auto& [name, value] : row.numbers)
                event.set(name, value);
            for (const auto& [name, value] : row.texts)
                event.set(name, std::string_view(value));
            bus.hear(street, event, now);
            for (int step = 0; step < 60; ++step)
                bus.update(street, now + step * 0.1);
            kernel.deliver(now + 6);
        }
        check(street.heard.count(row.group) != 0, ("voice groups: " + std::string(row.group) + " is heard").c_str());
    }
}

const npci_tests::Suite suite("voice groups", group_tests);
} // namespace
