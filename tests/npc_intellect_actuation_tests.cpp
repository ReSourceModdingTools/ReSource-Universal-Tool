// Tests of plugins/npc_intellect/actuation: bursts, holds and lanes of fire, the lowered weapon, the aim, the clip
// table, salutes, legs and everything script can reach. A fake game stands behind the module.
#include "../plugins/npc_intellect/actuation/actuation_core.hpp"
#include "../plugins/npc_intellect/actuation/clip_lookup.hpp"
#include "../plugins/npc_intellect/actuation/clip_reader.hpp"
#include "../plugins/npc_intellect/actuation/jolt_core.hpp"
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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
constexpr Handle kSoldier = 7;
constexpr Handle kMate = 8;
constexpr Handle kPlayer = 90;
constexpr Handle kOpponent = 100;
constexpr int kIdle = 1;
constexpr int kCombat = 3;
constexpr double kStep = 0.05;

std::string shipped_text(const char* file)
{
    std::string text_in;
    read_file(npci_tests::profile_folder() / file, text_in);
    return text_in;
}

// Every shipped file, read once for each test that needs it.
struct Shipped
{
    FireSettings fire;
    AimSettings aim;
    EnvelopeSettings envelope;
    ClipSettings clips;
    ActuationSettings settings;
    CaptainRecord captain;
    Problems problems;
    bool good = false;

    Shipped()
    {
        const std::string fire_text = shipped_text("fire.json");
        const bool fire_good = read_fire_settings(fire_text, fire, problems);
        const bool aim_good = read_aim_file(fire_text, aim, envelope, problems);
        const bool clips_good = read_clip_settings(shipped_text("patrol-animation.json"), clips, problems);
        const bool settings_good = read_actuation_settings(shipped_text("actuation.json"), settings, problems);
        const bool captain_good = read_captain_record(shipped_text("captain.json"), captain, problems);
        good = fire_good && aim_good && clips_good && settings_good && captain_good;
    }
};

// The game as far as the module sees it.
struct FakeHands final : EngineHands
{
    std::map<Handle, BodyFacts> bodies;
    std::map<Handle, WeaponFacts> weapons;
    std::vector<ModelSequence> model_sequences;
    std::vector<LaneBody> mates;
    std::vector<Handle> player_list;
    ShotState shot;
    CornerTurn::Input corner_input;
    bool on_route = false;
    bool bare = false; // nobody has a weapon
    bool calm = true;
    bool alarmed = false;
    bool hand_signals = true;
    bool interruptible = true;
    bool has_grenade = true;
    bool clip_plays = false;
    std::set<Handle> clip_players; // who plays 1, empty: a test said so for everybody
    bool may_shoot = true;
    bool arrived = false;
    int legs = 0;
    int legs_ended = 0;
    Vec3 goal;                // what the game keeps as the goal
    bool script_goal = false; // a script's AssaultPoint put it there
    int reselects = 0;
    int restored = 0;
    int throws = 0;
    float stamp = 0;
    Handle thrown_weapon = kNoHandle;
    bool last_urgent = false;
    double next_think = 0;
    std::string shown; // clip of the pose
    std::string played;
    std::vector<std::string> raised;
    int health_given = 0;
    int shield_given = 0;
    int weapons_given = 0;
    std::string weapon_given;
    std::string model_worn = "mdl/humans/test_soldier.rmdl";
    bool has_model = true;
    int models_given = 0;
    bool weapon_loaded = true;
    bool tells_types = false;
    std::string settings_given;
    Vec3 looks_at;
    int looks = 0;
    int turns = 0;
    bool part_open = false;
    Vec3 part; // from the feet of whoever is looked at
    double level_ahead = -1; // where the level stops a shot, below 0 nowhere
    bool arc_known = false;
    spatial::Throw arc;
    std::map<Handle, std::string> seen; // the weapon the squad saw
    std::map<std::string, WeaponFacts, std::less<>> known_weapons;

    bool manages(Handle npc) const override
    {
        return !bare && (npc == kSoldier || npc == kMate);
    }
    bool machine = false;
    bool mechanical(Handle npc) const override
    {
        return machine && npc == kSoldier;
    }
    std::map<std::string, bool> type_flags; // what the AI settings of his type say, nothing: cannot be read
    bool type_flag(Handle, const std::string& name, bool& out) const override
    {
        const auto found = type_flags.find(name);
        if (found == type_flags.end())
            return false;
        out = found->second;
        return true;
    }
    bool bears_arms(Handle npc) const override
    {
        return npc == kSoldier || npc == kMate;
    }
    bool body(Handle who, BodyFacts& out) const override
    {
        const auto at = bodies.find(who);
        if (at == bodies.end())
            return false;
        out = at->second;
        return true;
    }
    bool weapon(Handle npc, WeaponFacts& out) const override
    {
        const auto at = weapons.find(npc);
        if (at == weapons.end())
            return false;
        out = at->second;
        return true;
    }
    // Facing and firing on the move, and what the game's scripts do.
    bool backs_away = false;   // his model has the clip
    double enemy_far = 0;      // as the game keeps it for him
    int runs_kept = 0;
    std::vector<std::string> jobs_done;
    bool jobs_work = true;
    bool can_fight_moving(Handle) const override
    {
        return backs_away;
    }
    bool enemy_distance(Handle, double& out) const override
    {
        out = enemy_far;
        return true;
    }
    bool keep_running(Handle) override
    {
        ++runs_kept;
        return true;
    }
    bool bodies_kept = true;
    bool keeps_bodies() const override
    {
        return bodies_kept;
    }
    bool script_job(const std::string& job, Handle, Handle, const Vec3*, double on) override
    {
        if (job.empty() || !jobs_work)
            return false;
        jobs_done.push_back(job + (on != 0 ? " on" : " off"));
        return true;
    }

    // Whole bodies: clips by name, layers, and those who lie there.
    std::vector<ClipFacts> model_clips;
    std::string clip_now; // the game plays it
    std::string current_clip(Handle) const override
    {
        return clip_now;
    }
    std::set<Handle> lying;
    std::set<Handle> stubborn; // cannot be interrupted
    std::map<Handle, std::string> placed;
    std::map<Handle, int> stops;
    std::vector<std::string> on_top;
    double fades = 0; // of every clip that does not repeat
    double clip_gives_way(Handle, std::string_view name) const override
    {
        for (const ClipFacts& clip : model_clips)
            if (clip.name == name)
                return clip.loop ? 0 : fades;
        return 0;
    }
    double clip_seconds(Handle, std::string_view name) const override
    {
        for (const ClipFacts& clip : model_clips)
            if (clip.name == name)
                return clip.seconds;
        return 0;
    }
    bool clip_facts(Handle, std::vector<ClipFacts>& out) const override
    {
        out = model_clips;
        return true;
    }
    bool place_clip(Handle npc, const ModelClip& clip, const Vec3&, double) override
    {
        if (stubborn.count(npc))
            return false;
        placed[npc] = clip.name;
        clip_players.insert(npc);
        return clip_plays = true;
    }
    bool is_body(Handle who) const override
    {
        return lying.count(who) != 0;
    }
    bool pose_body(Handle body, const std::string& name, const Vec3&, double, double) override
    {
        placed[body] = name;
        return true;
    }
    bool set_present_health(Handle npc, int health) override
    {
        bodies[npc].health = health;
        return true;
    }
    int free_layers(Handle) const override
    {
        return 2 - static_cast<int>(on_top.size() + fading.size());
    }
    int play_layer(Handle, const std::string& name, double, double, bool holds) override
    {
        on_top.push_back(name);
        layer_holds = holds;
        return static_cast<int>(on_top.size()) - 1;
    }
    bool layer_holds = false;
    bool stop_layer(Handle, int, const std::string& name, double) override
    {
        on_top.erase(std::remove(on_top.begin(), on_top.end(), name), on_top.end());
        if (slow_fades)
            fading.push_back(name);
        return true;
    }
    bool slow_fades = false; // a stopped layer keeps its place until the test clears it
    std::vector<std::string> fading;
    bool layer_plays(Handle, int, const std::string& name) const override
    {
        return std::count(on_top.begin(), on_top.end(), name) + std::count(fading.begin(), fading.end(), name) > 0;
    }
    bool drop_layer(Handle, int, const std::string& name) override
    {
        on_top.erase(std::remove(on_top.begin(), on_top.end(), name), on_top.end());
        fading.erase(std::remove(fading.begin(), fading.end(), name), fading.end());
        return true;
    }

    bool start_leg(Handle, const LegRequest& leg) override
    {
        ++legs;
        last_urgent = leg.urgent;
        goal = leg.point;
        script_goal = false;
        return true;
    }
    bool end_leg(Handle) override
    {
        ++legs_ended;
        script_goal = false;
        return true;
    }
    bool leg_facts(Handle, LegFacts& out) const override
    {
        out.has_goal = script_goal || legs > legs_ended;
        out.arrived = arrived;
        out.point = goal;
        return true;
    }
    // What a script's AssaultPoint does: the game's 1 goal is this place now.
    void script_sends(const Vec3& to)
    {
        goal = to;
        script_goal = true;
        arrived = false;
    }
    bool reselect(Handle) override
    {
        reselects += interruptible ? 1 : 0;
        return interruptible;
    }
    bool knows_schedule(std::string_view name) const override
    {
        return name != "NO_SUCH_THING";
    }
    bool knows_condition(std::string_view name) const override
    {
        return name != "NO_SUCH_THING";
    }
    bool can_shoot = false;
    int swaps = 0;
    bool swap_condition(Handle, std::string_view from, std::string_view to) override
    {
        const bool swapped = can_shoot && from == "CAN_RANGE_ATTACK1" && to == "WEAPON_BLOCKED_BY_FRIEND";
        swaps += swapped ? 1 : 0;
        return swapped;
    }
    int legs_over = 0;
    void leg_over(Handle) override
    {
        ++legs_over;
    }
    bool raise(Handle, std::string_view condition) override
    {
        raised.emplace_back(condition);
        return true;
    }
    int kept = 0;
    void keep_clip(Handle) override
    {
        ++kept;
    }
    bool think_at(Handle, double time) override
    {
        next_think = time;
        return true;
    }
    bool allow_shoot(Handle, bool on) override
    {
        may_shoot = on;
        return true;
    }
    bool shots(Handle, ShotState& out) const override
    {
        out = shot;
        return true;
    }
    bool set_next_shot(Handle, double time) override
    {
        shot.next_shot = time;
        return true;
    }
    bool continue_burst(Handle, int shots_left) override
    {
        restored = shots_left;
        return true;
    }
    bool end_burst(Handle) override
    {
        shot.resting = true;
        return true;
    }
    std::string model(Handle) const override
    {
        return model_worn;
    }
    mutable std::vector<std::string> reports;
    void report(const std::string& line) const override
    {
        reports.push_back(line);
    }
    std::string unfit;
    bool fits(Handle, const std::string& name, std::string& error) const override
    {
        if (name != unfit)
            return true;
        error = name + " does not fit";
        return false;
    }
    bool set_model(Handle, const std::string& name, std::string& error) override
    {
        if (!has_model)
        {
            error = "not loaded";
            return false;
        }
        model_worn = name;
        ++models_given;
        return true;
    }
    bool each_sequence(Handle entity, const std::function<bool(int, const char*)>& take) const override
    {
        if (!bodies.count(entity))
            return false;
        for (const ModelSequence& one : model_sequences)
            if (take(one.index, one.name.c_str()))
                break;
        return true;
    }
    void sequences(Handle, const ClipSettings&, std::vector<ModelSequence>& out) const override
    {
        out = model_sequences;
    }
    bool pose(Handle, const ModelClip* clip, bool) override
    {
        shown = clip ? clip->clip->name : std::string();
        return true;
    }
    bool turned = false; // the last clip was given a yaw
    bool passes = false; // and nothing solid stops him in it
    std::map<std::string, double> lowest;           // share of the height a clip begins with
    std::map<std::string, std::vector<Vec3>> ways;  // evenly over the clip, straight in between
    std::function<bool(const Vec3&, const Vec3&)> walkable;
    bool clip_lowest(Handle, const std::string& name, const std::string& point, double, double& share) const override
    {
        const auto known = lowest.find(name);
        if (known == lowest.end() || point.empty())
            return false;
        share = known->second;
        return true;
    }
    bool clip_carries(Handle npc, const std::string& name, double seconds, Vec3& out) const override
    {
        const auto way = ways.find(name);
        if (way == ways.end())
            return false;
        const std::vector<Vec3>& points = way->second;
        const double at = std::clamp(seconds / clip_seconds(npc, name), 0.0, 1.0) * static_cast<double>(points.size() - 1);
        const std::size_t before = std::min(static_cast<std::size_t>(at), points.size() - 2);
        out = points[before] + (points[before + 1] - points[before]) * static_cast<float>(at - static_cast<double>(before));
        return true;
    }
    bool way_clear(const Vec3& from, const Vec3& to) const override
    {
        return !walkable || walkable(from, to);
    }
    bool play_clip(Handle npc, const ModelClip& clip, const double* yaw) override
    {
        turned = yaw != nullptr;
        passes = clip.passes;
        played = clip.clip ? clip.clip->name : clip.name;
        clip_players.insert(npc);
        clip_plays = true;
        return true;
    }
    double skipped = 0, faded = 0;
    bool skips = true;
    int fades_begun = 0;
    void begin_fade(Handle) override
    {
        ++fades_begun;
    }
    int followed = 0;
    bool follow_ended_clip(Handle) override
    {
        ++followed;
        return true;
    }
    double skip_ahead(Handle, double seconds) override
    {
        skipped = skips ? seconds : 0;
        return skipped;
    }
    void hurry_fades(Handle, double seconds) override
    {
        faded = seconds;
    }
    bool stop_clip(Handle npc) override
    {
        ++stops[npc];
        clip_players.erase(npc);
        clip_plays = !clip_players.empty();
        return true;
    }
    bool clip_runs(Handle npc) const override
    {
        return clip_plays && (clip_players.empty() || clip_players.count(npc) != 0);
    }
    void friends(Handle, std::vector<LaneBody>& out) const override
    {
        out = mates;
    }
    void players(std::vector<Handle>& out) const override
    {
        out = player_list;
    }
    bool relaxed(Handle) const override
    {
        return calm;
    }
    bool threatened(Handle) const override
    {
        return alarmed;
    }
    bool signals(Handle) const override
    {
        return hand_signals;
    }
    std::uint64_t squad(Handle) const override
    {
        return 5;
    }
    bool corner(Handle, CornerTurn::Input& out) const override
    {
        out = corner_input;
        return on_route;
    }
    Handle carrier(Handle weapon) const override
    {
        const auto held = carried.find(weapon);
        return held == carried.end() ? kNoHandle : held->second;
    }
    std::map<Handle, Handle> carried; // weapon, who has it
    bool aim_throw(Handle, const Vec3*, Handle weapon, std::string& error) override
    {
        thrown_weapon = weapon;
        if (!has_grenade)
        {
            error = "he has no grenade";
            return false;
        }
        ++throws;
        return true;
    }
    float throw_stamp(Handle) const override
    {
        return stamp;
    }
    bool set_enemy(Handle npc, Handle target, std::string& error) override
    {
        if (bodies.find(target) == bodies.end())
        {
            error = "no such person";
            return false;
        }
        bodies[npc].enemy = target;
        return true;
    }
    bool set_health(Handle, int most, std::string&) override
    {
        health_given = most;
        return true;
    }
    bool set_shield(Handle, int most, std::string&) override
    {
        shield_given = most;
        return true;
    }
    bool give_weapon(Handle, const std::string& name, std::string& error) override
    {
        if (!weapon_loaded)
        {
            error = "not loaded";
            return false;
        }
        weapon_given = name;
        ++weapons_given;
        return true;
    }
    bool set_ai_settings(Handle, const std::string& name, std::string&) override
    {
        settings_given = name;
        return health_given == 0; // the health of the record would undo the captain's
    }
    bool has_ai_settings(const std::string& name) const override
    {
        return name == "npc_known" || name == "npc_too";
    }
    std::string ai_settings_model(const std::string& name) const override
    {
        return has_ai_settings(name) ? name + ".rmdl" : std::string();
    }
    bool ai_types(std::vector<AiType>& out) const override
    {
        if (tells_types)
            out = {{"npc_too", "npc_drone", "", "too.rmdl", "", false, true, true},
                   {"npc_known", "npc_soldier", "Known", "known.rmdl", "gun", true, false, false}};
        return tells_types;
    }
    bool model_loaded(const std::string& model) const override
    {
        return tells_types && model == "known.rmdl";
    }
    bool look(Handle, const Vec3& at, double) override
    {
        looks_at = at;
        ++looks;
        return true;
    }
    bool turn_to(Handle, const Vec3&) override
    {
        ++turns;
        return true;
    }
    bool visible_part(const Vec3&, Handle target, Vec3& out, double& share) const override
    {
        const auto at = bodies.find(target);
        if (at == bodies.end())
            return false;
        out = at->second.origin + part; // a point of the world, as the game's side gives it
        share = part_open ? 0.25 : 0;
        return part_open;
    }
    bool free_length(const Vec3& from, const Vec3& to, double& out) const override
    {
        out = level_ahead < 0 ? distance(from, to) : level_ahead;
        return true;
    }
    bool throw_plan(Handle, const Vec3&, spatial::Throw& out) const override
    {
        out = arc;
        return arc_known;
    }
    std::set<Handle> followers;
    bool follows_player(Handle who) const override
    {
        return followers.count(who) != 0;
    }
    std::set<Handle> heavy;
    bool heavy_armor(Handle who) const override
    {
        return heavy.count(who) != 0;
    }
    bool seen_weapon(Handle, Handle enemy, std::string& name) const override
    {
        const auto at = seen.find(enemy);
        if (at == seen.end())
            return false;
        name = at->second;
        return true;
    }
    bool named_weapon(std::string_view name, WeaponFacts& out) const override
    {
        const auto at = known_weapons.find(name);
        if (at == known_weapons.end())
            return false;
        out = at->second;
        return true;
    }
};

BodyFacts standing_at(float x, float y, int team)
{
    BodyFacts out;
    out.origin = {x, y, 0};
    out.eye = {x, y, 60};
    out.aim = {1, 0, 0};
    out.team = team;
    out.health = out.max_health = 100;
    out.state = kIdle;
    out.alive = true;
    return out;
}

WeaponFacts machine_gun()
{
    WeaponFacts out;
    out.clip = out.clip_size = 80;
    out.burst_min = 6;
    out.burst_max = 10;
    out.rest_min = 0.5;
    out.rest_max = 1;
    out.shots_per_second = 10;
    out.spread_low = 4;
    out.spread_high = 4;
    out.damage_near = 20;
    out.damage_far = 10;
    out.near_distance = 500;
    out.far_distance = 2000;
    out.range = 4000;
    out.engage_min = 100;
    out.engage_max = 2000;
    return out;
}

std::vector<ModelSequence> whole_model(const ClipSettings& clips)
{
    std::vector<ModelSequence> out;
    for (const Clip& clip : clips.clips)
        out.push_back({"animseq/humans/test_soldier/" + clip.name + ".rseq", static_cast<int>(out.size()),
                       clip.seconds});
    return out;
}

struct Scene
{
    Shipped data;
    Kernel kernel;
    FakeHands hands;
    ActuationCore core{hands, kernel};
    std::vector<Event> events;
    double now = 10;

    Scene()
    {
        kernel.configure(KernelSettings());
        kernel.listen([this](const Event& event) { events.push_back(event); });
        data.settings.salute.chance = 1; // whether he salutes is decided by the rules under test alone
        core.set_fire(data.fire, data.aim, data.envelope);
        core.set_clips(data.clips);
        core.set_captain(data.captain);
        core.set_settings(data.settings);
        core.set_combat_state(kCombat);
        core.set_bullets_watched(true);
        hands.model_sequences = whole_model(data.clips);
        hands.bodies[kSoldier] = standing_at(0, 0, 1);
        hands.bodies[kMate] = standing_at(500, 400, 1);
        hands.bodies[kOpponent] = standing_at(1000, 0, 2);
        hands.weapons[kSoldier] = machine_gun();
        core.decide(kSoldier, now);
        tick();
    }
    void tick()
    {
        now += kStep;
        kernel.begin_tick(now, -1, -1);
        kernel.deliver(now);
        core.tick(now);
        core.decide(kSoldier, now);
        kernel.deliver(now);
    }
    void run(double seconds)
    {
        for (const double end = now + seconds; now < end;)
            tick();
    }
    void fight()
    {
        hands.calm = false;
        hands.bodies[kSoldier].state = kCombat;
        hands.bodies[kSoldier].enemy = kOpponent;
    }
    std::size_t raised(std::string_view condition) const
    {
        return static_cast<std::size_t>(std::count(hands.raised.begin(), hands.raised.end(), condition));
    }
    bool heard(std::string_view kind, std::string_view reason = {}) const
    {
        return std::any_of(events.begin(), events.end(), [&](const Event& at) {
            return at.kind == kind && (reason.empty() || at.text("reason") == reason);
        });
    }
};

void settings_tests()
{
    const Shipped data;
    check(data.good && data.problems.empty(), "every shipped file of the module loads without a word");
    check(data.fire.rates.count("opening") == 1 && data.fire.rates.count("sustained") == 1 &&
              data.fire.rates.count("aimed") == 1 && data.fire.rates.count("hold") == 1,
          "the 4 rates of fire are there");
    const CaptainValue* const shield = data.captain.find("shield_health");
    check(shield && shield->value == 620 && !shield->file.empty() && !shield->key.empty(),
          "the captain's shield is known with the place it was read from");
    check(std::all_of(data.captain.values.begin(), data.captain.values.end(),
                      [](const auto& entry) { return !entry.second.file.empty() && !entry.second.key.empty(); }),
          "so is every other value of his");

    Problems problems;
    CaptainRecord captain;
    check(!read_captain_record("{\"format\": \"npc-intellect-captain-v1\", \"values\": {\"health\": {\"value\": 1}}}",
                               captain, problems) &&
              !problems.empty(),
          "a captain's value without a source is refused");
    std::string instant = shipped_text("fire.json");
    const std::string key = "\"reaction_min_s\": 0.2";
    const std::size_t at = instant.find(key);
    if (at != std::string::npos)
        instant.replace(at, key.size(), "\"reaction_min_s\": 0");
    AimSettings aim;
    EnvelopeSettings envelope;
    problems.clear();
    check(at != std::string::npos && !read_aim_file(instant, aim, envelope, problems) && !problems.empty(),
          "a reaction time of 0 is refused");
}

void burst_tests()
{
    BurstFields fields;
    fields.plain_min = 8;
    fields.plain_max = 12;
    BurstKeys keys;
    check(!repair_burst(keys, fields) && fields.low_max == 1, "a weapon that names no burst is left alone");
    keys.plain_min = keys.plain_max = keys.any_precision = true;
    check(!repair_burst(keys, fields) && fields.high_max == 1, "so is one that names bursts by precision");
    keys.any_precision = false;
    check(repair_burst(keys, fields) && fields.low_min == 8 && fields.high_min == 8 && fields.low_max == 12 &&
              fields.high_max == 12,
          "a plain burst counts at every precision");

    BurstFields base;
    base.plain_min = base.low_min = base.high_min = 2;
    base.plain_max = base.low_max = 4;
    base.high_max = 6;
    BurstFields modded = base;
    modded.plain_min = 8;
    modded.plain_max = 10;
    modded.high_max = 7;
    mirror_burst(base, modded);
    check(modded.low_min == 8 && modded.high_min == 8 && modded.low_max == 10 && modded.high_max == 7,
          "a mod changes the burst at every precision, except where it sets its own");

    const Shipped data;
    const FireRate& sustained = data.fire.rates.at("sustained");
    const FireRanges own{3, 6, 0.5, 1};
    const FireRanges longer = shape_fire(&sustained, own, 80, true);
    check(longer.burst_min == 12 && longer.burst_max == 24, "a burst is a share of the magazine");
    const FireRanges shorter = shape_fire(&sustained, own, 80, false);
    check(shorter.burst_min <= own.burst_min && shorter.burst_max <= own.burst_max,
          "never a longer one than the weapon's own when bullets cannot be stopped");
    check(shape_fire(&sustained, {1, 1, 0.5, 1}, 80, true).burst_max == 1, "a single shot weapon stays one");
    check(shape_fire(&sustained, {3, 6, -1, -1}, 80, true).rest_min == -1, "a rest the weapon does not have stays so");
    check(shape_fire(nullptr, own, 80, true).burst_max == own.burst_max &&
              shape_fire(&data.fire.rates.at("hold"), own, 80, true).burst_max == own.burst_max,
          "without a rate, or when he holds fire, nothing is shaped");
}

void hold_tests()
{
    FireHold hold;
    check(bullet_allowed(hold, 10) && paused_next_shot(hold, 10, 9, 0.5) == 9, "without a hold he fires");
    hold.pause_until = 12;
    check(bullet_allowed(hold, 10) && paused_next_shot(hold, 10, 9, 0.5) == 10.5,
          "a pause moves the next shot, never further than the game takes for a rest, and stops no bullet");
    check(paused_next_shot(hold, 11.75, 9, 0.5) == 12 && paused_next_shot(hold, 12, 9, 0.5) == 9,
          "and ends when it should");
    hold = FireHold();
    hold.bullets_until = 12;
    check(!bullet_allowed(hold, 11.9) && bullet_allowed(hold, 12), "a stop of bullets stops each until its time");
    hold.ceased = true;
    check(!bullet_allowed(hold, 100), "a cease fire has no end of its own");
}

void lane_tests()
{
    const Shipped data;
    const LaneSettings& settings = data.fire.lane;
    const Lane lane{{0, 0, 60}, {1000, 0, 60}, 4};
    const auto hit = [&](const Vec3& origin, const Vec3& velocity = {}) {
        return test_lane(lane, {LaneBody{kMate, origin, velocity, 0}}, kSoldier, settings);
    };
    check(hit({500, 0, 0}).blocked && hit({500, 0, 0}).who == kMate && hit({500, 0, 0}).in_seconds == 0,
          "a friend in the line of fire blocks it");
    check(!hit({500, 200, 0}).blocked, "one beside it does not");
    const LaneHit runner = hit({500, 200, 0}, {0, -450, 0});
    check(runner.blocked && runner.in_seconds > 0 && runner.in_seconds <= settings.look_ahead_s,
          "one who runs into it does, before he is there");
    check(!hit({500, 200, 0}, {0, 450, 0}).blocked, "one who runs away from it does not");
    check(!hit({500, 0, 200}).blocked && !hit({500, 0, -200}).blocked, "nor one far above or below");
    check(hit({1200, 0, 0}).blocked && !hit({1500, 0, 0}).blocked, "one shortly behind the target is in danger too");
    check(!hit({-200, 0, 0}).blocked, "one behind the shooter is not");
    check(!hit({60, 40, 0}).blocked && hit({950, 50, 0}).blocked, "the lane gets wider with the spread");
    check(!test_lane(lane, {LaneBody{kSoldier, {0, 0, 0}, {}, 0}}, kSoldier, settings).blocked,
          "nobody is in his own way");

    check(way_crosses_lane({500, -300, 0}, {500, 300, 0}, lane, settings), "a way through the lane crosses it");
    check(!way_crosses_lane({500, 100, 0}, {500, 300, 0}, lane, settings) &&
              !way_crosses_lane({500, -300, 400}, {500, 300, 400}, lane, settings),
          "a way beside it or on another floor does not");
}

void lowering_tests()
{
    const LoweringSettings settings{0.25, 0.35};
    WeaponLowering weapon;
    using Phase = WeaponLowering::Phase;
    check(!weapon.step({1.0, false, 5, false}, settings).stop_bullets && weapon.phase() == Phase::up,
          "with a clear lane the weapon stays up");
    WeaponLowering::Output out = weapon.step({1.1, true, 5, false}, settings);
    check(out.stop_bullets && out.lower && weapon.phase() == Phase::low, "a friend in the lane lowers it at once");
    out = weapon.step({1.2, false, 0, false}, settings);
    check(out.stop_bullets && !out.raise, "a lane that clears for a moment does not raise it");
    out = weapon.step({1.4, false, 0, false}, settings);
    check(out.raise && out.stop_bullets && weapon.phase() == Phase::raising, "no bullet leaves while it comes up");
    out = weapon.step({1.5, true, 0, false}, settings);
    check(out.lower && weapon.phase() == Phase::low, "it goes down again when somebody comes back");
    weapon.step({1.8, false, 0, false}, settings);
    out = weapon.step({2.2, false, 0, false}, settings);
    check(!out.stop_bullets && out.restore_shots == 5 && weapon.phase() == Phase::up,
          "once it is up, the burst that was cut goes on");
    WeaponLowering rests;
    rests.step({1.0, true, 5, true}, settings);
    rests.step({1.3, false, 0, true}, settings);
    check(rests.step({1.7, false, 0, true}, settings).restore_shots == 0, "between bursts there is none to go on with");
}

void aim_tests()
{
    const Shipped data;
    const Vec3 ahead{1, 0, 0};
    const Vec3 aside = turned(ahead, AimError{20, 0});
    const auto follow = [&](std::uint64_t seed, double seconds, double stress, AimModel& model) {
        Random random(seed);
        for (double at = 10; at <= 10 + seconds; at += kStep)
            model.step(at, kOpponent, ahead, aside, stress, random, data.aim);
    };

    bool never_instant = true;
    double least = 100, most = 0;
    for (std::uint64_t seed = 1; seed <= 200; ++seed)
    {
        AimModel model;
        follow(seed, 0, 0, model);
        const double wait = model.reacts_at() - 10;
        never_instant = never_instant && wait >= data.aim.reaction_min_s && wait > 0 && !model.reacted();
        least = std::min(least, wait);
        most = std::max(most, wait);
    }
    check(never_instant && most > least && most <= data.aim.reaction_max_s,
          "nobody reacts to a new target in no time, and not all alike");

    AimModel early, late, again, other, tense;
    follow(3, 0.1, 0, early);
    follow(3, 1.4, 0, late);
    follow(3, 1.4, 0, again);
    follow(4, 1.4, 0, other);
    follow(3, 0, 1, tense);
    check(early.error().size() > 15 && !early.reacted(), "before he reacts, the weapon stays where it was");
    check(late.reacted() && late.error().size() < 3 && late.error().size() > 0, "then it settles, but never fully");
    check(late.error().yaw == again.error().yaw && late.error().pitch == again.error().pitch &&
              late.error().yaw != other.error().yaw,
          "the same seed aims the same, another one does not");
    AimModel calm;
    follow(3, 0, 0, calm);
    check(tense.reacts_at() > calm.reacts_at(), "under fire he reacts later");
    Random random(3);
    late.step(11.45, kPlayer, ahead, aside, 0, random, data.aim);
    check(!late.reacted() && late.reacts_at() > 11.45, "a new target needs a new reaction");

    check(hit_chance(0, 4, 10, 16) == 1 && hit_chance(0, 4, 1000, 16) < hit_chance(0, 4, 500, 16) &&
              hit_chance(10, 4, 1000, 16) == 0,
          "the hit chance falls with distance and with the error of the aim");
    check(!shot_ready(1, 9.8, 9.9, data.aim) && !shot_ready(0.1, 10, 9.9, data.aim) &&
              shot_ready(0.5, 10, 9.9, data.aim) && shot_ready(0.1, 10.9, 9.9, data.aim),
          "an aimed shot waits for the hand to settle, but not for ever");
    bool inside = true;
    for (int i = 0; i < 200; ++i)
        inside = inside && dot(in_cone(ahead, 10, random), ahead) >= std::cos(5.01 / 57.2958);
    check(inside, "every bullet stays inside the spread");

    WeaponCurve short_range, precise;
    short_range.damage_near = 50;
    short_range.near_distance = 300;
    short_range.far_distance = 1000;
    short_range.range = 1500;
    short_range.shots_per_second = 1;
    short_range.spread_degrees = 8;
    precise.damage_near = precise.damage_far = 40;
    precise.range = 4000;
    precise.shots_per_second = 1;
    precise.spread_degrees = 0.5;
    Band own, against;
    check(best_band(short_range, nullptr, 100, 1500, 16, data.envelope, own) && own.low <= own.best &&
              own.best <= own.high && own.best <= 300,
          "a weapon for close combat wants to be close");
    check(best_band(precise, &short_range, 100, 1500, 16, data.envelope, against) && against.best > own.best,
          "against it, a precise one wants to be far");
    precise.damage_near = precise.damage_far = 0;
    check(!best_band(precise, nullptr, 100, 1500, 16, data.envelope, own), "a weapon without damage has no best range");
}

void clip_tests()
{
    const Shipped data;
    ModelClips clips;
    clips.build(data.clips, whole_model(data.clips));
    check(clips.size() == data.clips.clips.size() && clips.refused().empty() && clips.can("lowered") &&
              clips.can("salute") && clips.can("guard_post"),
          "a model with the measured clips can do all of it");
    const ModelClip* const low = clips.choose({"lowered", false, 0}, data.clips);
    const ModelClip* const crouched = clips.choose({"lowered", true, 0}, data.clips);
    const ModelClip* const moving = clips.choose({"lowered", false, 200}, data.clips);
    check(low && low->clip->muzzle_high <= data.clips.lowered_below && !low->clip->crouched &&
              low->clip->speed < data.clips.still_speed,
          "the lowered clip points down and stands like he does");
    check(crouched && crouched->clip->crouched, "crouched he stays crouched");
    check(moving && moving->clip->speed > 100, "running he goes on running");

    ModelClips stranger;
    stranger.build(data.clips, {{"cqb_idle_casual", 3, 5.0}, {"something_else", 4, 1.0}});
    check(stranger.empty() && stranger.refused().size() == 1 && !stranger.can("guard_post") &&
              !stranger.choose({"lowered", false, 0}, data.clips),
          "a clip of the same name with another length is refused");

    // Around a corner to the left: stop with the turn, then start straight on.
    CornerTurn turn;
    CornerTurn::Input input;
    input.now = 10;
    input.relaxed = true;
    input.at = {-20, 0, 0};
    input.next = {0, 500, 0};
    input.corner_id = 1;
    input.next_id = 2;
    CornerTurn::Output out = turn.step(input, clips, data.clips);
    check(out.play && out.play->clip->has_use("turn_stop") && std::abs(out.play->clip->turn - 90) < 1 &&
              turn.phase() == CornerTurn::Phase::stopping && turn.outgoing() == 2,
          "at a corner he stops with the clip that turns that way");
    input.playing = true;
    input.now = 11;
    check(!turn.step(input, clips, data.clips).play, "the clip runs to its end");
    input.playing = false;
    input.heading = 90;
    input.now = 12.1;
    out = turn.step(input, clips, data.clips);
    check(out.play && out.play->clip->has_use("turn_start") && turn.phase() == CornerTurn::Phase::starting,
          "then he starts to walk again");
    input.playing = true;
    input.relaxed = false;
    input.now = 12.2;
    check(turn.step(input, clips, data.clips).stop && turn.phase() == CornerTurn::Phase::walking,
          "the first suspicion ends it at once");
}

void salute_rule_tests()
{
    const Shipped data;
    SaluteFacts facts;
    facts.relaxed = facts.signals = facts.has_clip = facts.same_team = true;
    facts.distance = 100;
    const auto refused = [&](auto change) {
        SaluteFacts other = facts;
        change(other);
        return !may_salute(other, data.settings.salute);
    };
    check(may_salute(facts, data.settings.salute), "a calm soldier may salute a friendly player he sees");
    check(refused([](SaluteFacts& at) { at.relaxed = false; }) &&
              refused([](SaluteFacts& at) { at.threatened = true; }) &&
              refused([](SaluteFacts& at) { at.signals = false; }) &&
              refused([](SaluteFacts& at) { at.has_clip = false; }) &&
              refused([](SaluteFacts& at) { at.same_team = false; }) &&
              refused([](SaluteFacts& at) { at.distance = 10000; }) &&
              refused([](SaluteFacts& at) { at.off_facing = 170; }),
          "every single condition for it can forbid it");

    SaluteSettings settings = data.settings.salute;
    settings.chance = 1;
    SaluteMemory memory;
    Random random(5);
    int first = 0, second = 0;
    double when = -1;
    for (double at = 10; at < 15; at += kStep)
    {
        if (memory.step(at, kSoldier, 5, kPlayer, true, random, settings))
        {
            ++first;
            when = at;
        }
        second += memory.step(at, kMate, 5, kPlayer, true, random, settings) ? 1 : 0;
    }
    check(first + second == 1, "of a squad that meets a player 1 soldier salutes, once");
    check(first == 0 || when - 10 >= settings.notice_min_s - kStep, "not before he noticed him");
}

void leg_here_tests()
{
    Scene scene;
    scene.tick();
    BodyFacts& body = scene.hands.bodies[kSoldier];
    LegRequest leg;
    leg.arrive_radius = 48;
    leg.point = body.origin + Vec3{20, 0, 0};
    const int sent = scene.hands.legs;
    check(scene.core.move_to(kSoldier, leg) && scene.core.leg(kSoldier) == LegState::arrived &&
              scene.hands.legs == sent,
          "a leg to where he stands is over and ends nothing he does");
    leg.point = body.origin + Vec3{400, 0, 0};
    check(scene.core.move_to(kSoldier, leg) && scene.core.leg(kSoldier) == LegState::waiting &&
              scene.hands.legs == sent + 1,
          "a leg to another place is one");
}

void soldier_tests()
{
    {
        Scene scene;
        scene.fight();
        scene.hands.shot.shots_left = 5;
        scene.tick();
        check(scene.core.bullet(kSoldier, scene.now), "with a clear lane the bullet leaves");
        scene.hands.mates = {LaneBody{kMate, {500, 0, 0}, {}, 0}};
        check(!scene.core.bullet(kSoldier, scene.now),
              "the bullet that would hit a friend is stopped, in the same frame");
        scene.tick();
        check(scene.core.lane(kSoldier).blocked && scene.core.lane(kSoldier).lowered &&
                  scene.core.lane(kSoldier).friend_in_lane == kMate && scene.hands.shown.empty(),
              "he holds his fire while the friend is there, his clip stays the game's choice");
        scene.hands.shot.shots_left = 0;
        scene.hands.mates.clear();
        scene.tick();
        check(!scene.core.bullet(kSoldier, scene.now), "no bullet leaves a weapon that is still low");
        scene.run(1);
        check(!scene.core.lane(kSoldier).lowered && scene.hands.shown.empty() && scene.hands.restored == 5 &&
                  scene.core.bullet(kSoldier, scene.now),
              "then it comes up and the burst goes on");
        check(scene.heard("actuation.lane", "blocked") && scene.heard("actuation.lane", "clear") &&
                  scene.heard("actuation.lowered", "low"),
              "all of it is told");

        scene.hands.can_shoot = true;
        scene.core.decide(kSoldier, scene.now);
        check(scene.hands.swaps == 0, "with a clear lane the game hears of no friend");
        scene.core.set_finds_lane(kSoldier, true);
        scene.hands.mates = {LaneBody{kMate, {500, 0, 0}, {}, 0}};
        scene.run(1);
        check(scene.core.lane(kSoldier).stays && scene.core.friend_in_lane(kSoldier, {0, 0, 0}) &&
                  !scene.core.friend_in_lane(kSoldier, {0, 600, 0}),
              "from another place the same friend is not in the way");
        const int before = scene.hands.swaps;
        scene.core.set_finds_lane(kSoldier, false);
        scene.tick();
        check(before == 0 && scene.hands.swaps == 1 && scene.heard("actuation.leaves_lane", ""),
              "a friend in the way has the game move him, unless his planner does");
        scene.hands.mates.clear();
        scene.run(1);

        Handle shooter = kNoHandle;
        check(scene.core.crosses_fire(kMate, {500, -300, 0}, {500, 300, 0}, &shooter) && shooter == kSoldier &&
                  !scene.core.crosses_fire(kMate, {500, 200, 0}, {500, 400, 0}, nullptr),
              "a friend can ask whether his way crosses the line of fire");
    }
    {
        Scene scene;
        ActuationSettings settings = scene.data.settings;
        settings.aim_model = false;
        scene.core.set_settings(settings);
        scene.fight();
        scene.core.hold_fire_until(kSoldier, scene.now + 2);
        scene.tick();
        check(std::abs(scene.hands.shot.next_shot - (scene.now + scene.data.fire.pause_ahead_s)) < 1e-9 &&
                  scene.core.bullet(kSoldier, scene.now),
              "a pause delays the next shot and stops no bullet that is on its way");
        check(scene.hands.shot.resting, "he rests while his fire is held, so the game does not have him attack");
        scene.run(2.5);
        scene.hands.shot.resting = false;
        scene.tick();
        check(!scene.hands.shot.resting && scene.hands.shot.next_shot <= scene.now,
              "after the pause nothing holds him back");
        check(scene.core.cease_fire(kSoldier, true) && !scene.hands.may_shoot &&
                  !scene.core.bullet(kSoldier, scene.now) &&
                  scene.core.cease_fire(kSoldier, false) && scene.hands.may_shoot &&
                  scene.core.bullet(kSoldier, scene.now),
              "a cease fire stops every bullet until it is lifted");
        check(scene.core.set_rate_of_fire(kSoldier, "hold") && !scene.core.bullet(kSoldier, scene.now) &&
                  !scene.core.set_rate_of_fire(kSoldier, "tea") && scene.core.rate_of_fire(kSoldier) == "hold",
              "the rate hold fires nothing, an unknown rate changes nothing");
        scene.core.set_rate_of_fire(kSoldier, "opening");
        const FireRanges own{6, 10, 0.5, 1};
        check(scene.core.shape(kSoldier, own, 80).burst_max == 40, "a rate shapes the burst");
        scene.core.set_bullets_watched(false);
        check(scene.core.shape(kSoldier, own, 80).burst_max <= own.burst_max,
              "no long burst while single bullets cannot be stopped");
    }
    {
        Scene scene;
        scene.fight();
        scene.core.set_rate_of_fire(kSoldier, "aimed");
        scene.hands.shot.resting = true;
        scene.tick();
        check(scene.hands.shot.next_shot > scene.now, "the first aimed shot waits for his reaction");
        scene.hands.shot.resting = false;
        scene.tick();
        check(!scene.hands.shot.resting, "taking aim is no rest");
        scene.run(2);
        check(scene.hands.shot.next_shot <= scene.now && scene.heard("actuation.reacted"), "then it comes");
        Vec3 out;
        check(scene.core.aim(kSoldier, kOpponent, {}, {1, 0, 0}, {1, 0, 0}, 4, out) && dot(out, {1, 0, 0}) > 0.95f &&
                  !scene.core.aim(kSoldier, kPlayer, {}, {1, 0, 0}, {1, 0, 0}, 4, out),
              "a bullet goes where the hand points, and only at the target he aims at");
    }
    {
        Scene scene;
        scene.hands.bodies[kPlayer] = standing_at(200, 0, 1);
        scene.hands.player_list = {kPlayer};
        scene.run(15);
        check(scene.raised(scene.data.settings.salute_condition) == 1 && scene.heard("actuation.salute"),
              "a calm soldier salutes a player who comes by, once");
        Scene alarmed;
        alarmed.hands.bodies[kPlayer] = standing_at(200, 0, 1);
        alarmed.hands.player_list = {kPlayer};
        alarmed.hands.alarmed = true;
        alarmed.run(15);
        check(alarmed.raised(alarmed.data.settings.salute_condition) == 0, "one who suspects something does not");
    }
    {
        Scene scene;
        check(scene.core.guard_post(kSoldier, true), "he takes a guard post");
        scene.tick();
        check(scene.hands.shown == "CQB_Idle_Casual", "and stands like a guard");
        scene.hands.alarmed = true;
        scene.tick();
        check(scene.hands.shown.empty() && !scene.core.soldier(kSoldier)->guard &&
                  !scene.core.guard_post(kSoldier, true),
              "the first suspicion ends it, and he takes none while it lasts");
    }
    {
        Scene scene;
        scene.hands.model_sequences = {{"CQB_Idle_Casual", 0, 5.0}};
        scene.core.set_clips(scene.data.clips); // the model is looked up anew
        check(!scene.core.has_clip(kSoldier, ClipUse::lowered) && !scene.core.play(kSoldier, ClipUse::lowered, 0) &&
                  !scene.core.why().empty() && !scene.core.salute(kSoldier, kPlayer) &&
                  !scene.core.guard_post(kSoldier, true) && scene.hands.played.empty(),
              "a model without the measured clips is asked for none of them");
    }
    {
        Scene scene;
        scene.hands.on_route = true;
        scene.hands.corner_input.at = {-20, 0, 0};
        scene.hands.corner_input.next = {0, 500, 0};
        scene.hands.corner_input.corner_id = 1;
        scene.hands.corner_input.next_id = 2;
        scene.tick();
        check(scene.hands.played == "walk_2_stand_90L" && scene.core.outgoing(kSoldier) == 2 &&
                  scene.heard("actuation.turn", "stopping"),
              "on patrol he turns at the corner");
    }
}

void leg_tests()
{
    LegRequest leg;
    leg.point = {600, 0, 0};
    leg.arrive_radius = 40;
    {
        Scene scene;
        check(scene.core.move_to(kSoldier, leg) && scene.core.leg(kSoldier) == LegState::waiting, "a leg is ordered");
        scene.tick();
        check(scene.hands.legs == 1 && scene.hands.raised.empty(),
              "the game interrupts him for a new point by itself, nothing here does it again");
        scene.hands.bodies[kSoldier].moving = true;
        scene.tick();
        check(scene.core.leg(kSoldier) == LegState::moving, "he moves");
        scene.hands.bodies[kSoldier].origin = {590, 0, 0};
        scene.tick();
        check(scene.core.leg(kSoldier) == LegState::arrived && scene.hands.legs == 1, "he arrives");
    }
    {
        Scene scene;
        scene.core.move_to(kSoldier, leg);
        scene.run(scene.data.settings.leg_retry_s + 2 * kStep);
        check(scene.hands.legs == 2 && scene.hands.last_urgent && scene.hands.reselects == 1 &&
                  scene.core.take_schedule(kSoldier) == scene.data.settings.leg_fallback &&
                  scene.core.take_schedule(kSoldier).empty(),
              "when he does not start, the schedule for it is named once");
        scene.run(scene.data.settings.leg_give_up_s);
        check(scene.core.leg(kSoldier) == LegState::failed && scene.hands.legs == 2 && scene.hands.legs_ended == 1,
              "after that the leg has failed and is ended");
    }
    {
        // The game has 1 goal per NPC. A script's AssaultPoint and a leg from here both write it.
        Scene scene;
        scene.hands.script_sends({-900, 300, 0});
        check(scene.core.ordered(kSoldier) && scene.core.led(kSoldier), "an order of a script is seen as one");
        check(!scene.core.move_to(kSoldier, leg) && scene.hands.legs == 0 && scene.hands.script_goal,
              "no leg takes the place of an order of a script that is under way");
        check(scene.core.stop_leg(kSoldier) && scene.hands.legs_ended == 0 && scene.hands.script_goal,
              "and ending his leg does not end that order");
        scene.hands.arrived = true;
        check(!scene.core.ordered(kSoldier) && !scene.core.led(kSoldier) && scene.core.move_to(kSoldier, leg) &&
                  scene.hands.legs == 1 && !scene.core.ordered(kSoldier),
              "once he is there he takes legs again, and his own leg is no order of a script");
    }
    {
        Scene scene;
        scene.core.move_to(kSoldier, leg);
        scene.hands.bodies[kSoldier].moving = true;
        scene.tick();
        scene.hands.script_sends({-900, 300, 0});
        scene.tick();
        check(scene.core.leg(kSoldier) == LegState::none && scene.heard("actuation.ordered") &&
                  scene.hands.legs_ended == 0 && scene.hands.script_goal && scene.core.ordered(kSoldier),
              "a script that sends him elsewhere on a leg is obeyed, and the leg is over without ending its order");
        scene.run(2 * scene.data.settings.leg_give_up_s);
        check(scene.hands.legs == 1 && scene.hands.legs_ended == 0 && scene.hands.script_goal,
              "nothing sets the leg again or gives up on the script's way");
    }
    {
        Scene scene;
        scene.fight();
        scene.core.move_to(kSoldier, leg);
        scene.run(scene.data.settings.leg_retry_s + 2 * kStep);
        check(scene.core.take_schedule(kSoldier) == scene.data.settings.leg_fallback_combat,
              "in combat another schedule is named");
        check(scene.core.stop_leg(kSoldier) && scene.core.leg(kSoldier) == LegState::none, "a leg can be ended");
        check(!scene.core.move_to(kOpponent, leg) && !scene.core.why().empty(), "a stranger is not sent anywhere");
    }
    {
        Scene scene;
        leg.urgent = true;
        BodyFacts& body = scene.hands.bodies[kSoldier];
        body.throwing = true;
        check(scene.core.move_to(kSoldier, leg) && scene.hands.legs == 1 && !scene.hands.last_urgent,
              "an urgent leg does not cut a throw");
        for (double t = 0; t < 2 * scene.data.settings.leg_give_up_s; t += kStep)
        {
            body.cycle += 0.001f;
            scene.tick();
        }
        check(scene.core.leg(kSoldier) == LegState::waiting && scene.hands.reselects == 0 &&
                  scene.core.take_schedule(kSoldier).empty(),
              "the leg waits for as long as the throw goes on");
        scene.run(scene.data.settings.leg_retry_s + 2 * kStep);
        check(scene.hands.reselects == 1 && scene.core.take_schedule(kSoldier) == scene.data.settings.leg_fallback,
              "a throw whose clip stands still does not hold him");
        leg.urgent = false;
    }
}

// Script on top of a scene.
struct Desk : Scene
{
    Registry registry;
    Problems problems;
    std::string error;

    Desk()
    {
        register_actuation(registry, core, problems);
        core.set_change([this](const std::string&, std::string_view pointer, const Value& in, std::string&) {
            ActuationSettings settings = core.settings();
            if (pointer == "/long_bursts")
                settings.long_bursts = in.boolean;
            else if (pointer == "/aim_model")
                settings.aim_model = in.boolean;
            else if (pointer == "/patrol_turns")
                settings.patrol_turns = in.boolean;
            core.set_settings(settings);
            return true;
        });
    }
    Value get(const char* name, Handle who = kSoldier)
    {
        Value out;
        error.clear();
        return registry.get(name, who, out, error) ? out : Value();
    }
    bool set(const char* name, const Value& in, Handle who = kSoldier)
    {
        error.clear();
        return registry.set(name, who, in, error);
    }
    // Refused, and with a reason.
    bool refuses(const char* name, const Value& in, Handle who = kSoldier)
    {
        return !set(name, in, who) && !error.empty();
    }
    bool ask(const char* name, const Value& args, Value& out)
    {
        error.clear();
        return registry.call(name, args, out, error);
    }
    bool command(const char* name, Value args = Value::object())
    {
        Value out;
        args.set("npc", Value::ent(kSoldier));
        return ask(name, args, out) && out.boolean;
    }
    bool command_refused(const char* name, Value args = Value::object())
    {
        return !command(name, std::move(args)) && !error.empty();
    }
};

Value with(const char* name, Value value)
{
    Value out = Value::object();
    out.set(name, std::move(value));
    return out;
}

// A soldier who moves away from his enemy keeps his weapon on him, by his own weapon's reach.
void fighting_leg_tests()
{
    LegRequest leg;
    leg.point = {-600, 0, 0};
    leg.arrive_radius = 40;
    const auto reach = [](const Scene& scene) {
        const WeaponFacts& held = scene.hands.weapons.at(kSoldier);
        return held.engage_max > 0 ? held.engage_max : held.range;
    };
    {
        Scene scene;
        scene.fight();
        scene.hands.backs_away = true;
        scene.hands.weapons[kSoldier].engage_max = 1500;
        const FightingLegSettings& rule = scene.data.settings.fighting;
        check(rule.range_share > 0 && rule.asked_share >= rule.range_share && !rule.backward.empty() &&
                  !rule.run.empty() && !rule.sprints.empty(),
              "the shipped settings say when a leg is a fighting leg");
        scene.hands.enemy_far = reach(scene) * rule.range_share * 0.9;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        check(scene.core.fighting_leg(kSoldier) && scene.heard("actuation.fighting_leg", "on") &&
                  scene.hands.runs_kept > 0,
              "with his enemy within reach he faces him on the way and does not sprint");
        check(scene.core.fight_within(kSoldier) >= scene.hands.enemy_far,
              "the game's rule of distance is lifted as far as his weapon reaches");
        const Vec3 here{}, enemy{500, 0, 0};
        const double narrow = 0.7; // the cosine of the game's angle
        check(!scene.core.starts_plain(kSoldier, here, 10, enemy, narrow),
              "facing his enemy he sets off with the game's clip for a fighter");
        check(scene.core.starts_plain(kSoldier, here, 100, enemy, narrow) &&
                  scene.core.starts_plain(kSoldier, here, 180, enemy, narrow),
              "with his side or back to him he starts into the way like a runner");
        check(!scene.core.starts_plain(kSoldier, enemy, 100, enemy, narrow), "an enemy in the same place has no side");
        scene.core.start_tried(kSoldier, true, true);
        scene.tick();
        check(scene.heard("actuation.move_start", "turning"), "the debugger hears how he set off");
        scene.core.start_tried(kSoldier, false, false);
        scene.tick();
        check(scene.heard("actuation.move_start", "none"), "and that he had no clip for it");
        scene.hands.enemy_far = reach(scene) * rule.asked_share * 1.1;
        scene.tick();
        check(!scene.core.fighting_leg(kSoldier) && scene.core.fight_within(kSoldier) == 0 &&
                  scene.heard("actuation.fighting_leg", "off"),
              "beyond it he runs");
        check(!scene.core.starts_plain(kSoldier, here, 180, enemy, narrow), "there the game chooses alone");
    }
    {
        // The clip he moves with has to show the way he moves.
        Scene scene;
        scene.fight();
        const WayClipSettings& rule = scene.data.settings.way_clips;
        bool named = !rule.groups.empty();
        for (const WayClipSettings::Group& group : rule.groups)
            named = named && !group.blend.empty() && !group.clips.empty();
        check(rule.on && named, "the shipped settings name the clips of 1 way and the blend of each kind");
        scene.tick();
        bool blends = !scene.core.takes_way_clip(kSoldier, true, true);
        scene.tick();
        check(blends && scene.heard("actuation.way_clip", "blend"),
              "where the game asks for a clip of 1 way he moves with his model's blend over the way");
        scene.events.clear();
        blends = !scene.core.takes_way_clip(kSoldier, true, true);
        scene.tick();
        check(blends && !scene.heard("actuation.way_clip"), "and the debugger hears it once");
        blends = !scene.core.takes_way_clip(kSoldier, true, false);
        scene.tick();
        check(!blends && scene.heard("actuation.way_clip", "game"), "a model without the blend keeps the game's clip");
        check(scene.core.takes_way_clip(kSoldier, false, true), "and so does a clip that follows the way itself");
        check(scene.core.takes_way_clip(kOpponent, true, true), "somebody the plugin does not steer is left alone");
        check(scene.core.set_way_clips(kSoldier, false) && scene.core.takes_way_clip(kSoldier, true, true) &&
                  scene.core.set_way_clips(kSoldier, true) && !scene.core.takes_way_clip(kSoldier, true, true),
              "a script can give 1 soldier the game's own clips and take that back");
        ActuationSettings off = scene.data.settings;
        off.way_clips.on = false;
        scene.core.set_settings(off);
        check(scene.core.takes_way_clip(kSoldier, true, true), "switched off the game's clips stay");
    }
    {
        Scene scene;
        scene.fight();
        scene.hands.backs_away = true;
        scene.hands.weapons[kSoldier].engage_max = 1500;
        const FightingLegSettings& rule = scene.data.settings.fighting;
        // Between the two shares only a leg that asks for it is a fighting leg.
        scene.hands.enemy_far = reach(scene) * (rule.range_share + rule.asked_share) / 2;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        const bool plain = scene.core.fighting_leg(kSoldier);
        leg.face = LegFace::enemy;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        check((plain == (rule.asked_share == rule.range_share)) && scene.core.fighting_leg(kSoldier),
              "a withdrawal that asks for it faces the enemy from further off");
        leg.face = LegFace::path;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        check(!scene.core.fighting_leg(kSoldier), "a leg that asks for the path is a plain run");
        leg.face = LegFace::enemy;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        scene.core.stop_leg(kSoldier);
        scene.tick();
        check(!scene.core.fighting_leg(kSoldier), "it ends with the leg");
    }
    {
        Scene scene;
        scene.fight();
        scene.hands.weapons[kSoldier].engage_max = 1500;
        scene.hands.enemy_far = 1;
        leg.face = LegFace::enemy;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        check(!scene.core.fighting_leg(kSoldier) && scene.hands.runs_kept == 0,
              "a model without the clip for backing away is left to the game");
    }
    {
        Scene scene;
        scene.hands.backs_away = true;
        scene.hands.weapons[kSoldier].engage_max = 1500;
        scene.hands.enemy_far = 1;
        scene.core.move_to(kSoldier, leg);
        scene.tick();
        check(!scene.core.fighting_leg(kSoldier), "without an enemy there is nobody to face");
    }
}

// What the game's scripts do for a soldier: surrender, the two-man melee, a ride, and the hits they report.
void script_job_tests()
{
    {
        Scene scene;
        scene.hands.bare = true;
        LegRequest way;
        way.point = {600, 0, 0};
        way.arrive_radius = 32;
        check(scene.core.unarmed(kSoldier) && scene.core.move_to(kSoldier, way), "a man without a weapon can walk");
        scene.hands.bodies[kSoldier].moving = true;
        scene.tick();
        scene.hands.bodies[kSoldier].origin = {590, 0, 0};
        scene.tick();
        check(scene.core.leg(kSoldier) == LegState::arrived, "and he arrives");
        scene.hands.bare = false;
        check(!scene.core.unarmed(kSoldier), "with a weapon he is one of the others");
    }
    {
        Scene scene;
        LegRequest leg;
        leg.point = {600, 0, 0};
        check(!scene.data.settings.jobs.lead_event.empty() && !scene.core.led(kSoldier), "nobody leads him at first");
        scene.core.move_to(kSoldier, leg);
        check(scene.core.set_led(kSoldier, true) && scene.core.led(kSoldier) &&
                  scene.core.leg(kSoldier) == LegState::none,
              "the way of his squad ends when a player leads him");
        check(!scene.core.move_to(kSoldier, leg), "his squad sends him nowhere then");
        check(scene.core.set_led(kSoldier, false) && !scene.core.led(kSoldier) && scene.core.move_to(kSoldier, leg),
              "dismissed he takes orders again");
        scene.hands.followers.insert(kSoldier);
        check(scene.core.led(kSoldier) && !scene.core.move_to(kSoldier, leg),
              "the game's own following of a player counts the same");
    }
    {
        Scene scene;
        std::string error;
        const ScriptJobs& jobs = scene.data.settings.jobs;
        check(!jobs.stand_down.empty() && !jobs.synced_melee.empty() && !jobs.ride.empty() &&
                  !jobs.watch_hits.empty() && !jobs.hit_event.empty() && !jobs.ride_event.empty(),
              "the shipped settings name the script jobs");
        LegRequest leg;
        leg.point = {600, 0, 0};
        scene.core.move_to(kSoldier, leg);
        const bool laid_down = scene.core.stand_down(kSoldier, true, error);
        scene.tick();
        check(laid_down && scene.core.stood_down(kSoldier) && scene.heard("soldier.surrendered") &&
                  scene.core.leg(kSoldier) == LegState::none,
              "a soldier who surrenders stops where he is");
        check(scene.core.stand_down(kSoldier, true, error) && scene.hands.jobs_done.size() == 1,
              "asked twice it is done once");
        RideRequest line;
        line.off = {900, 0, 0};
        check(!scene.core.ride(kSoldier, line, error) && !error.empty(), "a surrendered soldier takes no line");
        const bool taken_back = scene.core.stand_down(kSoldier, false, error);
        scene.tick();
        check(taken_back && !scene.core.stood_down(kSoldier) && scene.heard("soldier.rearmed"),
              "he can be taken back");
        check(scene.core.ride(kSoldier, line, error) && scene.core.riding(kSoldier) &&
                  !scene.core.ride(kSoldier, line, error),
              "he rides 1 line at a time");
        const int legs_ended = scene.hands.legs_ended;
        scene.core.ride_ended(kSoldier, "arrived");
        scene.tick();
        check(!scene.core.riding(kSoldier) && scene.heard("soldier.ride_ended", "arrived"),
              "the script tells the end of the ride");
        check(scene.hands.legs_ended == legs_ended + 1, "off the line he does not run back to where he got on");
        line.rope = true;
        check(scene.core.ride(kSoldier, line, error) && scene.hands.jobs_done.back() == jobs.rappel + " off",
              "a rope from an edge has a job of its own");
        scene.core.note_death_held(kSoldier, kOpponent);
        check(!scene.core.downed(kSoldier) && scene.hands.jobs_done.back() == jobs.let_die + " off",
              "whoever is shot on a line falls dead and does not lie down on it");
        scene.core.ride_ended(kSoldier, "fell");
        check(scene.core.allow_synced_melee(kSoldier, true) && scene.core.allow_synced_melee(kSoldier, true) &&
                  std::count(scene.hands.jobs_done.begin(), scene.hands.jobs_done.end(),
                             jobs.synced_melee + " on") == 1,
              "the two-man melee is switched once");
        HitFacts hit;
        check(!scene.core.last_hit(kSoldier, hit), "nobody was hit yet");
        hit.group = 6;
        hit.damage = 30;
        hit.attacker = kOpponent;
        scene.core.note_hit(kSoldier, hit);
        HitFacts read;
        check(scene.core.last_hit(kSoldier, read) && read.group == 6 && read.attacker == kOpponent,
              "the last hit is kept as the script told it");
        scene.core.note_hit(kSoldier, hit);
        check(std::count_if(scene.events.begin(), scene.events.end(),
                            [](const Event& event) { return event.kind == "actuation.hit"; }) == 2,
              "every hit is told, 2 in 1 tick as well");
    }
    {
        Scene scene;
        const std::string flinch = "act";
        ClipFacts known;
        known.name = flinch;
        known.seconds = 2;
        scene.hands.model_clips = {known};
        check(scene.core.may_react(kSoldier) && scene.core.react(kSoldier, 1) < 0,
              "a reaction needs a clip");
        check(scene.core.play_sequence(kSoldier, flinch, nullptr, false, "flinch"), "a clip begins");
        const double left = scene.core.react(kSoldier, 1);
        check(scene.hands.skipped > 0 && scene.hands.skipped <= 0.5, "it begins past its slow start");
        check(left > 0 && left == 1 - scene.hands.skipped, "and is over so much sooner");
        check(scene.hands.fades_begun == 1 && scene.hands.faded > 0,
              "what he did before begins to go in the tick of the hit");
        check(!scene.core.free_body(kSoldier) && !scene.core.play_sequence(kSoldier, flinch, nullptr) &&
                  !scene.core.clear_clip(kSoldier) && scene.hands.clip_runs(kSoldier) &&
                  scene.core.why().find("flinch") != std::string::npos,
              "nothing else takes it off him");
        check(scene.core.may_react(kSoldier) &&
                  scene.core.play_sequence(kSoldier, flinch, nullptr, false, "flinch"),
              "but the next hit");
        scene.hands.faded = 0;
        scene.tick();
        check(scene.hands.faded == 0, "only the clip of a hit hurries what fades, the one after it keeps the game's fade");
    }
    {
        Scene scene;
        scene.hands.jobs_work = false;
        std::string error;
        check(!scene.core.stand_down(kSoldier, true, error) && !error.empty() && !scene.core.stood_down(kSoldier) &&
                  !scene.core.allow_synced_melee(kSoldier, true),
              "without the scripts nothing is claimed");
    }
}

void property_tests()
{
    Desk desk;
    check(desk.problems.empty(), "every entry of the module is registered");

    check(desk.set("actuation.leg", with("point", Value::vec({600, 0, 0}))) &&
              desk.get("actuation.leg").text_or("state", "") == "waiting" &&
              desk.get("actuation.leg").vector_or("point", {}).x == 600 &&
              desk.refuses("actuation.leg", Value::object()) && desk.set("actuation.leg", Value()) &&
              desk.get("actuation.leg").text_or("state", "") == "none",
          "a leg is set, read back, refused without a point and ended");
    check(desk.set("actuation.rate", Value::str("sustained")) && desk.get("actuation.rate").text == "sustained" &&
              desk.refuses("actuation.rate", Value::str("tea")),
          "so is the rate of fire");
    Value burst = with("burst_min", Value::num(2));
    burst.set("burst_max", Value::num(4));
    check(desk.set("actuation.burst", burst) && desk.get("actuation.burst").number_or("burst_max", 0) == 4 &&
              desk.get("actuation.burst").flag_or("forced", false) &&
              desk.refuses("actuation.burst", with("burst_min", Value::num(0))) &&
              desk.core.shape(kSoldier, {6, 10, 0.5, 1}, 80).burst_max == 4 && desk.set("actuation.burst", Value()) &&
              !desk.get("actuation.burst").flag_or("forced", true),
          "and the burst, which is then in force");
    check(desk.set("actuation.pause_until", Value::num(50)) && desk.get("actuation.pause_until").number == 50 &&
              desk.set("actuation.bullets_until", Value::num(60)) && desk.get("actuation.bullets_until").number == 60 &&
              desk.refuses("actuation.pause_until", Value::str("soon")),
          "both holds are times");
    check(desk.set("actuation.ceased", Value::flag(true)) && desk.get("actuation.ceased").boolean &&
              desk.set("actuation.ceased", Value::flag(false)) && !desk.get("actuation.ceased").boolean,
          "a cease fire is set and lifted");
    check(desk.set("actuation.lowered", Value::flag(true)) && desk.get("actuation.lowered").boolean,
          "his weapon is told to go down");
    desk.tick();
    check(desk.get("actuation.lowering").text == "low" && desk.get("actuation.pose").text.size() > 0 &&
              desk.refuses("actuation.lowering", Value::str("raising")) &&
              desk.set("actuation.lowering", Value::str("up")) && !desk.get("actuation.lowered").boolean,
          "it does, shows it, and is told to come up");
    check(desk.set("actuation.stress", Value::num(0.5)) && desk.get("actuation.stress").number == 0.5 &&
              desk.refuses("actuation.stress", Value::num(2)),
          "stress is between 0 and 1");
    check(desk.refuses("actuation.aim", with("yaw", Value::num(5))), "without a target there is no aim to push");
    check(desk.set("actuation.clip", Value::str("lowered")) && desk.get("actuation.clip").text == "lowered" &&
              desk.refuses("actuation.clip", Value::str("dance")) &&
              desk.set("actuation.clip_until", Value::num(99)) && desk.get("actuation.clip_until").number == 99 &&
              desk.set("actuation.clip", Value::str("")) && desk.get("actuation.clip").text.empty() &&
              desk.refuses("actuation.clip_until", Value::num(99)),
          "a clip is started, lengthened and ended");
    check(desk.set("actuation.guard", Value::flag(true)) && desk.get("actuation.guard").boolean &&
              desk.set("actuation.guard", Value::flag(false)),
          "a guard post is taken and left");
    check(desk.set("actuation.salute_next", Value::num(70)) && desk.get("actuation.salute_next").number == 70,
          "the next salute is a time");
    check(desk.set("actuation.greeting", Value::ent(kPlayer)) && desk.get("actuation.greeting").entity == kPlayer,
          "he is told whom to salute");
    check(desk.set("actuation.next_schedule", Value::str("FORCED_GO")) &&
              desk.get("actuation.next_schedule").text == "FORCED_GO" &&
              desk.refuses("actuation.next_schedule", Value::str("NO_SUCH_THING")),
          "his next schedule is named");
    check(desk.get("actuation.capability").flag_or("salute", false) &&
              desk.get("actuation.turn").text == "walking" && desk.get("actuation.shots").get("fired") &&
              desk.get("actuation.lane").get("blocked"),
          "what is measured can be read");
    check(desk.refuses("actuation.capability", Value::object()) &&
              desk.refuses("actuation.turn", Value::str("walking")) &&
              desk.refuses("actuation.shots", Value::object()) && desk.refuses("actuation.lane", Value::object()) &&
              desk.refuses("actuation.pose", Value::str("CQB_Idle")),
          "and setting it is refused with the reason");
    for (const char* const name : {"actuation.long_bursts", "actuation.aim_model", "actuation.patrol_turns"})
        check(desk.set(name, Value::flag(false)) && !desk.get(name).boolean && desk.set(name, Value::flag(true)) &&
                  desk.get(name).boolean && desk.refuses(name, Value::num(1)),
              name);
    check(desk.refuses("actuation.stress", Value::num(0), kOpponent) &&
              desk.get("actuation.stress", kOpponent).kind == Value::Kind::none && !desk.error.empty(),
          "a stranger is refused");

    desk.fight();
    desk.run(1.5);
    check(desk.set("actuation.aim", with("yaw", Value::num(30))) &&
              desk.get("actuation.aim").number_or("yaw", 0) > 25 &&
              desk.get("actuation.aim").flag_or("reacted", false),
          "with a target his aim is pushed off it");
    Value band = with("low", Value::num(200));
    band.set("high", Value::num(400)).set("best", Value::num(300));
    Value wrong = with("low", Value::num(400));
    wrong.set("high", Value::num(200));
    check(desk.get("actuation.envelope").get("best") && desk.set("actuation.envelope", band) &&
              desk.get("actuation.envelope").number_or("best", 0) == 300 && desk.refuses("actuation.envelope", wrong) &&
              desk.set("actuation.envelope", Value()) && !desk.get("actuation.envelope").flag_or("forced", true),
          "his best distances are read, set and worked out again");

    Desk fixed;
    fixed.core.set_change(nullptr);
    check(fixed.refuses("actuation.aim_model", Value::flag(false)), "a setting nobody can save is refused");
}

void command_tests()
{
    Desk desk;
    Value out;
    check(desk.ask("actuation.body", with("who", Value::ent(kSoldier)), out) && out.number_or("health", 0) == 100 &&
              !desk.ask("actuation.body", with("who", Value::ent(4000)), out) && !desk.error.empty(),
          "a body is looked at");
    check(desk.ask("actuation.weapon", with("npc", Value::ent(kSoldier)), out) &&
              out.number_or("clip_size", 0) == 80 &&
              !desk.ask("actuation.weapon", with("npc", Value::ent(kOpponent)), out),
          "so is a weapon");
    check(desk.ask("actuation.best_range", with("npc", Value::ent(kSoldier)), out) && out.number_or("best", 0) >= 100,
          "his best range is worked out");
    Value way = with("mover", Value::ent(kMate));
    way.set("from", Value::vec({500, -300, 0})).set("to", Value::vec({500, 300, 0}));
    check(desk.ask("actuation.crosses_fire", way, out) && out.kind == Value::Kind::none,
          "nobody fires, no way is barred");
    check(desk.ask("actuation.rates", Value(), out) && out.list.size() == desk.data.fire.rates.size() &&
              desk.ask("actuation.soldiers", Value(), out) && out.list.size() == 1 &&
              desk.ask("actuation.captain", Value(), out) && out.get("shield_health") &&
              out.get("shield_health")->number_or("value", 0) == 620,
          "the lists answer");

    check(desk.command("actuation.move_to", with("point", Value::vec({600, 0, 0}))) &&
              desk.command_refused("actuation.move_to") && desk.command("actuation.stop_leg"),
          "move_to and stop_leg");
    check(desk.command("actuation.reselect") && desk.hands.reselects == 1, "reselect");
    Value schedule = with("schedule", Value::str("FORCED_GO"));
    schedule.set("now", Value::flag(true));
    check(desk.command("actuation.choose_schedule", schedule) && desk.hands.reselects == 2 &&
              desk.core.take_schedule(kSoldier) == "FORCED_GO" &&
              desk.command_refused("actuation.choose_schedule", with("schedule", Value::str("NO_SUCH_THING"))),
          "choose_schedule");
    check(desk.command("actuation.raise_condition", with("condition", Value::str("HEAR_DANGER"))) &&
              desk.command_refused("actuation.raise_condition", with("condition", Value::str("NO_SUCH_THING"))),
          "raise_condition");
    desk.tick();
    check(desk.raised("HEAR_DANGER") == 1, "he has the condition at his next decision, once");
    check(desk.command("actuation.think_at", with("time", Value::num(33))) && desk.hands.next_think == 33, "think_at");
    check(desk.command("actuation.hold_fire", with("until", Value::num(50))) &&
              desk.get("actuation.pause_until").number == 50 &&
              desk.command("actuation.stop_bullets", with("until", Value::num(51))) &&
              desk.get("actuation.bullets_until").number == 51 && !desk.core.bullet(kSoldier, desk.now),
          "hold_fire and stop_bullets");
    check(desk.command("actuation.cease_fire", with("on", Value::flag(true))) && desk.get("actuation.ceased").boolean,
          "cease_fire");
    check(desk.command("actuation.lower_weapon", with("on", Value::flag(true))) &&
              desk.get("actuation.lowered").boolean,
          "lower_weapon");
    Value play = with("use", Value::str("salute"));
    play.set("seconds", Value::num(1));
    check(desk.command("actuation.play", play) && desk.hands.clip_plays &&
              desk.command_refused("actuation.play", with("use", Value::str("dance"))) &&
              desk.command("actuation.clear_clip") && !desk.hands.clip_plays,
          "play and clear_clip");
    check(desk.command("actuation.salute", with("player", Value::ent(kPlayer))), "salute");
    check(desk.command("actuation.guard_post", with("on", Value::flag(true))) && desk.get("actuation.guard").boolean,
          "guard_post");
    check(desk.command_refused("actuation.throw_grenade", with("at", Value::vec({500, 0, 0}))) &&
              desk.error == "a cease fire is ordered" && desk.hands.throws == 0 &&
              desk.command("actuation.cease_fire", with("on", Value::flag(false))),
          "a cease fire forbids throws as well, and says so");
    check(desk.command("actuation.throw_grenade", with("at", Value::vec({500, 0, 0}))) && desk.hands.throws == 1 &&
              desk.core.take_schedule(kSoldier) == desk.data.settings.grenade_schedule,
          "throw_grenade");
    check(desk.command_refused("actuation.melee"), "no melee while he throws");
    desk.hands.stamp = 1;
    desk.tick();
    check(desk.command("actuation.melee", with("target", Value::ent(kOpponent))) &&
              desk.core.take_schedule(kSoldier) == desk.data.settings.melee_schedule &&
              desk.hands.bodies[kSoldier].enemy == kOpponent &&
              desk.command_refused("actuation.melee", with("target", Value::ent(4000))),
          "melee");

    const auto sequence = [&](Handle who, const char* name) {
        Value args = Value::object();
        args.set("who", Value::ent(who)).set("name", Value::str(name));
        Value out;
        return desk.registry.call("actuation.sequence", args, out, desk.error) ? out.text : std::string("refused");
    };
    const std::vector<ModelSequence> before = desk.hands.model_sequences;
    desk.hands.model_sequences = {{"rigs\\first\\Wave_Hand.rseq", 0, 1},
                                  {"rigs/second/wave_hand.rseq", 1, 1},
                                  {"rigs/second/bow.rseq", 2, 1},
                                  {"bow", 3, 1},
                                  {"rigs/second/wave_hand_low.rseq", 4, 1}};
    check(sequence(kSoldier, "wave_hand") == "rigs\\first\\Wave_Hand.rseq",
          "sequence: a short name finds the file, first rig first");
    check(sequence(kSoldier, "wave_hand.rseq") == "rigs\\first\\Wave_Hand.rseq",
          "sequence: the ending changes nothing");
    check(sequence(kSoldier, "BOW") == "bow", "sequence: the name itself comes before a file of that name");
    check(sequence(kSoldier, "rigs\\second\\wave_hand.rseq") == "rigs/second/wave_hand.rseq",
          "sequence: a whole path means that file, with either slash");
    check(sequence(kSoldier, "rigs/third/wave_hand.rseq").empty() && sequence(kSoldier, "wave").empty() &&
              sequence(kSoldier, "").empty(),
          "sequence: another folder, a part of a name or none finds nothing");
    check(sequence(4000, "bow") == "refused", "sequence: nothing animated is refused");
    desk.hands.model_sequences = before;

    const auto known = [&](const char* names) {
        Value args = Value::object();
        args.set("names", Value::str(names));
        Value out;
        return desk.registry.call("actuation.known_ai_settings", args, out, desk.error) ? out.text : "refused";
    };
    check(known("npc_other  npc_known npc_too") == "npc_known npc_too" && known("npc_other").empty() && known("").empty(),
          "AI settings the game has not are left out");
    {
        Value told;
        check(!desk.registry.call("actuation.ai_types", Value::object(), told, desk.error) && !desk.error.empty(),
              "a build that does not tell its kinds of NPC says so");
        desk.hands.tells_types = true;
        check(desk.registry.call("actuation.ai_types", Value::object(), told, desk.error) && told.list.size() == 2 &&
                  told.list[0].text_or("name", "") == "npc_known" && told.list[0].text_or("base", "") == "npc_soldier" &&
                  told.list[0].text_or("weapon", "") == "gun" && told.list[0].flag_or("loaded", false) &&
                  told.list[1].flag_or("mechanical", false) && !told.list[1].flag_or("loaded", true),
              "the kinds of NPC come sorted by name with what the menu shows of them");
        Value there;
        check(desk.registry.call("actuation.model_loaded", Value::object().set("model", Value::str("known.rmdl")), there,
                                 desk.error) &&
                  there.boolean &&
                  desk.registry.call("actuation.model_loaded", Value::object().set("model", Value::str("too.rmdl")),
                                     there, desk.error) &&
                  !there.boolean,
              "scripts can ask whether the level has a model");
        desk.hands.tells_types = false;
    }

    desk.hands.has_grenade = false;
    check(desk.command_refused("actuation.throw_grenade") && desk.error == "he has no grenade",
          "the game's reason reaches the script");
    desk.hands.interruptible = false;
    check(desk.command_refused("actuation.reselect") && desk.command_refused("actuation.melee") &&
              desk.core.take_schedule(kSoldier).empty(),
          "what cannot start now leaves nothing behind");
    desk.hands.hand_signals = false;
    check(desk.command_refused("actuation.salute"), "no salute from somebody the game gives no hand signals");
    desk.hands.calm = false;
    check(desk.command_refused("actuation.guard_post", with("on", Value::flag(true))), "no guard post in combat");
}

void gesture_tests()
{
    Desk desk;
    desk.fight();
    check(desk.core.gesture(kSoldier, "ACT_SIGNAL_HALT") && desk.hands.played == "React_CQB_salute_raisefist" &&
              desk.core.gestures_missed() == 0,
          "a soldier in combat raises his fist");
    desk.tick();
    check(desk.hands.clip_plays && desk.heard("actuation.gesture", "ACT_SIGNAL_HALT"),
          "the enemy does not cut the signal short, and it is told");
    desk.run(3);
    check(!desk.hands.clip_plays && desk.get("actuation.clip").text.empty(), "it ends with its clip");
    desk.hands.bodies[kSoldier].stance = Stance::crouched;
    check(desk.command("actuation.gesture", with("activity", Value::str("ACT_SIGNAL_HALT"))) &&
              desk.hands.played == "React_crouch_salute_fist",
          "crouched he uses the crouched clip");
    desk.hands.played.clear();
    check(desk.command_refused("actuation.gesture", with("activity", Value::str("ACT_SIGNAL_NOTHING"))) &&
              !desk.core.gesture(kSoldier, "") && !desk.core.gesture(kOpponent, "ACT_SIGNAL_HALT") &&
              desk.get("actuation.gestures_missed").number == 3,
          "a signal without a measured clip is counted");
    desk.hands.bodies[kSoldier].moving = true;
    check(!desk.core.gesture(kSoldier, "ACT_SIGNAL_HALT"), "he does not stop on his way for it");
    desk.hands.bodies[kSoldier].moving = false;
    desk.hands.hand_signals = false;
    check(!desk.core.gesture(kSoldier, "ACT_SIGNAL_HALT") && desk.hands.played.empty() &&
              desk.get("actuation.gestures_missed").number == 5,
          "nor does somebody the game gives no hand signals");
    check(desk.set("actuation.gestures_missed", Value::num(0)) && desk.core.gestures_missed() == 0 &&
              desk.refuses("actuation.gestures_missed", Value::num(-1)),
          "the counter can be set back");
}

ClipFacts clip_of(const char* name, double seconds, double kills_at = -1)
{
    ClipFacts out;
    out.name = name;
    out.seconds = seconds;
    if (kills_at >= 0)
        out.events.push_back({"AE_SCRIPT", "kill", kills_at});
    return out;
}

// A soldier whose model holds an act, one that would kill him, a loop and a death.
struct BodyScene : Scene
{
    std::string error;
    std::string hold = data.settings.jobs.hold_kill;
    std::string held_death = data.settings.jobs.hold_death;

    BodyScene()
    {
        hands.model_clips = {clip_of("act", 1), clip_of("deadly_act", 2, 1.5), clip_of("loop", 1),
                             clip_of("dies", 1, 0.9), clip_of("dies_at_once", 1, 0)};
        hands.model_clips[2].loop = true;
        data.settings.disabled_clips = {"lost_clip", "loop"};
        hands.weapons[kMate] = machine_gun();
        hands.bodies[kMate] = hands.bodies[kSoldier];
        core.set_settings(data.settings); // reads the models again
        core.decide(kMate, now);
        tick();
        events.clear();
    }
    bool did(const std::string& job, bool on) const
    {
        return std::count(hands.jobs_done.begin(), hands.jobs_done.end(), job + (on ? " on" : " off")) != 0;
    }
};

void captain_tests()
{
    Desk desk;
    const CaptainRule& rule = desk.data.settings.captain;
    const CaptainValue* const health = desk.data.captain.find(rule.health);
    const CaptainValue* const shield = desk.data.captain.find(rule.shield);
    const CaptainValue* const lmg = desk.data.captain.find(rule.weapon);
    check(health && shield && lmg && !lmg->words.empty(), "the values the settings name are in the captain's record");
    if (!health || !shield || !lmg)
        return;
    desk.core.trait_row(kSoldier, "rifleman");
    desk.tick();
    check(desk.hands.health_given == 0 && desk.get("actuation.captain_state").text_or("status", "") == "none",
          "another row of traits changes nothing");
    desk.core.trait_row(kSoldier, rule.row);
    check(desk.hands.health_given == 0, "the captain gets his values at the next tick, not inside a decision");
    desk.tick();
    check(desk.hands.health_given == static_cast<int>(health->value) &&
              desk.hands.shield_given == static_cast<int>(shield->value) && desk.hands.weapon_given == lmg->words &&
              desk.heard("actuation.captain", "complete"),
          "health, shield and weapon come from his record");
    desk.hands.health_given = 0;
    desk.core.trait_row(kSoldier, rule.row);
    desk.tick();
    check(desk.hands.health_given == 0, "once in his life");
    check(desk.command("actuation.make_captain"), "script gives them again");
    desk.tick();
    check(desk.hands.health_given == static_cast<int>(health->value) && desk.hands.weapons_given == 1,
          "but not a second weapon");

    Desk bare;
    bare.hands.weapon_loaded = false;
    check(bare.set("actuation.captain_state", Value::flag(true)) &&
              bare.refuses("actuation.captain_state", Value::flag(false)),
          "the property does the same");
    bare.tick();
    const Value state = bare.get("actuation.captain_state");
    check(state.flag_or("health", false) && state.flag_or("shield", false) && !state.flag_or("weapon", true) &&
              state.text_or("left_out", "") == "weapon: not loaded",
          "a part that cannot be given is left out and named");
    bare.core.set_captain(CaptainRecord());
    check(bare.command_refused("actuation.make_captain"), "without a record nobody becomes a captain");
    check(bare.hands.settings_given == "npc_soldier_shield_captain", "he got the game's record of a captain");

    std::string error;
    Desk dressed;
    dressed.tick();
    // 0: his type may shoot from cover, 1: this build cannot read it, 2: his type may not, as a Titan or a Reaper.
    for (int kind = 0; kind < 3; ++kind)
    {
        Desk fresh;
        ActuationSettings shipped;
        Problems wrong;
        check(read_actuation_settings(shipped_text("actuation.json"), shipped, wrong) && wrong.empty(),
              "actuation.json loads");
        fresh.core.set_settings(shipped);
        fresh.core.forget(kSoldier);
        if (kind != 1)
            fresh.hands.type_flags["allow_use_cover"] = kind == 0;
        const bool alone = kind == 2;
        check(fresh.core.see(kSoldier) != alone && fresh.core.manages(kSoldier) != alone &&
                  fresh.core.own_behavior(kSoldier) == alone,
              alone ? "a type the game's data give no cover to is left to its behavior file" : "a soldier is taken over");
    }
    for (const bool machine : {false, true})
    {
        BodyScene scene;
        ActuationSettings shipped;
        Problems wrong;
        check(read_actuation_settings(shipped_text("actuation.json"), shipped, wrong), "actuation.json loads");
        scene.data.settings.mechanical_lacks = shipped.mechanical_lacks;
        scene.core.set_settings(scene.data.settings);
        scene.hands.machine = machine;
        for (std::size_t i = 0; i < std::size(kMechanicNames); ++i)
            check(scene.core.lacks(kSoldier).has(static_cast<Mechanic>(i)) == machine &&
                      !scene.core.lacks(kMate).has(static_cast<Mechanic>(i)),
                  (std::string(machine ? "a machine lacks " : "a man has ") + std::string(kMechanicNames[i])).c_str());
        check(scene.core.set_downable(kSoldier, true) != machine, "only a man can lie wounded");
        check(scene.core.drop_weapon(kSoldier, scene.error) != machine, "only a man lets go of his weapon");
        check(scene.core.soldiers_clips(kSoldier, "turn") != machine && scene.core.soldiers_clips(kMate, "turn") &&
                  (scene.core.clips(kSoldier) == nullptr) == machine && scene.core.clips(kMate),
              machine ? "a machine gets no clip measured for soldiers" : "a soldier has his measured clips");
        check(scene.core.soldiers_clips(kSoldier, "turn") != machine && scene.core.soldiers_clips(kSoldier, "roll") != machine &&
                  scene.hands.reports.size() == (machine ? 2u : 0u),
              "each clip a machine does without is told once");
        if (machine)
            check(!scene.core.stand_down(kSoldier, true, scene.error) && !scene.core.stood_down(kSoldier) && !scene.error.empty(),
                  "a machine does not give itself up");
    }
    {
        ActuationSettings read;
        Problems wrong;
        std::string text = shipped_text("actuation.json");
        text.replace(text.find("\"pastime\""), 9, "\"nonsense\"");
        read_actuation_settings(text, read, wrong);
        check(!wrong.empty() && !read.mechanical_lacks.has(Mechanic::pastime), "an unknown mechanic is named");
    }
    const std::string other = "mdl/humans/other_soldier.rmdl";
    dressed.hands.has_model = false;
    check(!dressed.core.wear_model(kSoldier, "test_", other, error) && error == "not loaded",
          "a model the level has not loaded is refused and named");
    dressed.hands.has_model = true;
    check(!dressed.core.wear_model(kSoldier, "elsewhere_", other, error) && dressed.hands.models_given == 0,
          "a model is only for whoever has the one it replaces");
    check(!dressed.core.wear_model(Handle(987654), "test_", other, error) && dressed.hands.models_given == 0,
          "nobody gets a model who is not managed");
    check(dressed.core.wear_model(kSoldier, "test_", other, error) && dressed.hands.model_worn == other,
          "he gets the other model");
    check(dressed.core.wear_model(kSoldier, "test_", other, error) && dressed.hands.models_given == 1,
          "and not a second time");

    dressed.hands.unfit = "mdl/props/loose_helmet.rmdl";
    check(!dressed.core.wear_model(kSoldier, "", dressed.hands.unfit, error) &&
              error == dressed.hands.unfit + " does not fit" && !dressed.core.give_model(kSoldier, dressed.hands.unfit) &&
              dressed.core.why() == error && !dressed.core.fits(kSoldier, dressed.hands.unfit) &&
              dressed.hands.model_worn == other && dressed.hands.models_given == 1,
          "a model that does not fit him is refused, with the reason");
    check(dressed.core.give_model(kSoldier, dressed.hands.unfit, true) && dressed.core.give_model(kSoldier, other, true),
          "the one he came with is not checked");
    dressed.hands.models_given = 1;

    // A drone is nobody this module steers, and still gets a model.
    const Handle drone = 987654;
    const auto dress = [&](const char* model) {
        Value args = with("model", Value::str(model)), out;
        args.set("npc", Value::ent(drone));
        return dressed.ask("actuation.give_model", args, out) && out.boolean;
    };
    check(dress("mdl/robots/drone.rmdl") && dressed.hands.model_worn == "mdl/robots/drone.rmdl",
          "an NPC that is not steered gets the model too");
    dressed.hands.has_model = false;
    check(!dress("mdl/robots/other.rmdl") && dressed.error.find("not loaded") != std::string::npos,
          "and is refused one the level has not loaded, with the reason");
}

void perception_tests()
{
    {
        Scene scene;
        const RangeBand alone = [&] {
            RangeBand band;
            scene.core.best_range(kSoldier, kOpponent, band);
            return band;
        }();
        WeaponFacts shotgun = machine_gun();
        shotgun.damage_near = 200;
        shotgun.damage_far = 5;
        shotgun.near_distance = 200;
        shotgun.far_distance = 600;
        scene.hands.weapons[kOpponent] = shotgun;
        RangeBand band;
        scene.core.best_range(kSoldier, kOpponent, band);
        check(band.best == alone.best && band.low == alone.low, "a weapon nobody saw changes nothing");
        WeaponEffect effect;
        check(!scene.core.enemy_effect(kSoldier, kOpponent, 200, effect), "and has no known effect");
        scene.hands.seen[kOpponent] = "shotgun";
        scene.hands.known_weapons["shotgun"] = shotgun;
        scene.core.best_range(kSoldier, kOpponent, band);
        check(band.low > alone.low, "against a shotgun that was seen he keeps away");
        WeaponEffect distant;
        check(scene.core.enemy_effect(kSoldier, kOpponent, 200, effect) &&
                  scene.core.enemy_effect(kSoldier, kOpponent, 1500, distant) &&
                  effect.damage_per_second > distant.damage_per_second,
              "its effect falls with the distance");
        check(scene.core.weapon_effect(kSoldier, 500, effect) && effect.hit > 0 && effect.damage_per_second > 0 &&
                  scene.core.weapon_effect(kSoldier, 9000, distant) && distant.hit == 0,
              "so does his own");
        WeaponFacts rifle = machine_gun();
        rifle.heavy_near = rifle.heavy_far = 0;
        scene.hands.weapons[kSoldier] = rifle;
        scene.hands.heavy.insert(kOpponent);
        check(scene.core.weapon_effect(kSoldier, 500, effect, kOpponent) && effect.hit > 0 &&
                  effect.damage_per_second == 0 && scene.core.weapon_effect(kSoldier, 500, effect) &&
                  effect.damage_per_second > 0,
              "a rifle without damage for heavy armor does nothing to a Titan");
    }
    {
        Scene scene;
        scene.fight();
        scene.hands.part_open = true;
        scene.hands.part = {0, 60, 40};
        scene.run(2);
        Vec3 out;
        const Vec3 from = scene.hands.bodies[kSoldier].eye;
        scene.core.aim(kSoldier, kOpponent, from, {1, 0, 0}, {1, 0, 0}, 0, out);
        const Vec3 wanted = normalized(scene.hands.bodies[kOpponent].origin + scene.hands.part - from);
        check(dot(out, wanted) > dot(wanted, {1, 0, 0}), "he aims at the part of him that is in view");
        FireSkill skill;
        skill.unaware = true;
        skill.unseen_grace_s = 1000;
        scene.core.set_skill(kSoldier, skill);
        bool wide = true;
        for (int i = 0; i < 50; ++i)
        {
            scene.core.aim(kSoldier, kOpponent, from, {1, 0, 0}, {1, 0, 0}, 0, out);
            const double off = std::acos(std::min(1.0, static_cast<double>(dot(normalized(out), wanted))));
            wide = wide && std::tan(off) * 1000 > scene.data.aim.target_radius;
        }
        check(wide && scene.core.soldier(kSoldier)->near_misses == 50,
              "the first shots at somebody unaware are near misses");
        scene.core.set_skill(kSoldier, FireSkill());
        AimPlace region;
        region.point = {1000, 300, 0};
        region.radius = 100;
        region.until = scene.now + 1000;
        scene.core.aim_at(kSoldier, &region);
        scene.run(2);
        double least = 1000, most = 0;
        for (int i = 0; i < 200; ++i)
        {
            scene.core.aim(kSoldier, kOpponent, from, {1, 0, 0}, {1, 0, 0}, 0, out);
            const double across = static_cast<double>(out.y / out.x) * 1000;
            least = std::min(least, across);
            most = std::max(most, across);
        }
        check(least < 270 && most > 330 && least > 100 && most < 500, "fire at a region covers the region");
    }
    {
        Scene scene;
        scene.fight();
        scene.hands.part_open = true;
        scene.hands.part = {0, 0, 40};
        scene.hands.bodies[kMate].state = kCombat;
        scene.hands.bodies[kMate].enemy = kOpponent;
        scene.hands.weapons[kMate] = machine_gun();
        scene.core.decide(kMate, scene.now);
        scene.run(2);
        FireSkill skill;
        skill.accuracy_scale = 1000; // every shot is on him
        const auto shoot = [&](Handle who, int times) {
            const std::uint64_t before = scene.core.soldier(who)->near_misses;
            Vec3 out;
            for (int i = 0; i < times; ++i)
                scene.core.aim(who, kOpponent, scene.hands.bodies[who].eye, {1, 0, 0}, {1, 0, 0}, 0, out);
            return static_cast<int>(scene.core.soldier(who)->near_misses - before);
        };
        scene.core.set_skill(kSoldier, skill);
        check(shoot(kSoldier, 10) == 0 && scene.core.aimed_damage(kOpponent, 100) == 0, "without a limit all may hit");
        skill.damage_share = 0.4; // of 100, a shot takes between 16 and 20 here
        skill.damage_window_s = 3;
        scene.core.set_skill(kSoldier, skill);
        scene.core.set_skill(kMate, skill);
        check(shoot(kSoldier, 10) == 8, "what is above the damage budget of a target becomes near misses");
        check(shoot(kMate, 1) == 1, "all who shoot at him share the budget");
        const double spent = scene.core.aimed_damage(kOpponent, 3);
        check(spent > 0 && spent <= 40, "the budget is not exceeded");
        scene.run(3.5);
        check(scene.core.aimed_damage(kOpponent, 3) == 0 && shoot(kMate, 1) == 0,
              "after the window he can be hit again");
        scene.run(3.5);
        skill.damage_share = 0.01;
        scene.core.set_skill(kSoldier, skill);
        check(shoot(kSoldier, 3) == 2, "a weapon that takes more than the budget hits once");
    }
    {
        Scene scene;
        scene.fight();
        scene.run(1);
        check(!scene.heard("aim.ray"), "the ray is not measured while nobody listens");
        scene.kernel.watch("aim.ray");
        scene.hands.level_ahead = 20;
        scene.run(0.5);
        const auto ray = std::find_if(scene.events.begin(), scene.events.end(),
                                      [](const Event& at) { return at.kind == "aim.ray"; });
        check(ray != scene.events.end() && ray->number("free_length") == 20 && ray->number("target_distance") > 900,
              "a wall in front of the muzzle is told");
    }
    {
        Scene scene;
        const Vec3 behind{-1000, 0, 0};
        scene.core.look_at(kSoldier, &behind, 2, true);
        scene.tick();
        check(scene.hands.looks == 1 && scene.hands.turns == 1 && scene.heard("actuation.turned"),
              "he turns to the place he watches");
        const Vec3 ahead{1000, 10, 0};
        scene.core.take_schedule(kSoldier);
        scene.core.look_at(kSoldier, &ahead, 2, true);
        scene.run(1);
        check(scene.hands.looks == 2 && scene.hands.turns == 1, "what lies ahead takes only the eyes");
    }
    {
        Scene scene;
        const Vec3 at{600, 0, 0};
        scene.hands.arc_known = true;
        scene.hands.arc.reason = "friend_burst";
        check(!scene.core.throw_grenade(kSoldier, &at) && scene.hands.throws == 0 &&
                  scene.core.why().find("friend_burst") != std::string::npos,
              "no grenade beside a friend");
        scene.hands.arc.found = true;
        check(scene.core.throw_grenade(kSoldier, &at) && scene.hands.throws == 1, "a safe throw is made");
        scene.core.take_schedule(kSoldier);
        scene.hands.stamp = 1;
        scene.tick();
        check(scene.heard("actuation.thrown"), "it is told when the grenade leaves his hand");
        scene.hands.arc.found = false;
        check(scene.hands.thrown_weapon == kNoHandle && scene.core.throw_grenade(kSoldier, &at, 77) &&
                  scene.hands.throws == 2 && scene.hands.thrown_weapon == 77,
              "a throw with another weapon does not ask about the flight of his own grenade");
    }
    {
        // A hand signal gives way to an order, and what is ordered in the scripted state waits for the end of it.
        Scene scene;
        const Vec3 at{600, 0, 0};
        const std::string& throws = scene.data.settings.grenade_schedule;
        BodyFacts& body = scene.hands.bodies[kSoldier];
        check(scene.core.gesture(kSoldier, "ACT_SIGNAL_HALT") && scene.hands.clip_plays,
              "he gives a hand signal");
        body.scripted = true;
        check(scene.core.throw_grenade(kSoldier, &at, 77) && !scene.hands.clip_plays &&
                  scene.core.soldier(kSoldier)->clip.empty(),
              "a throw ends his own signal");
        check(scene.core.take_schedule(kSoldier).empty(), "no order is spent on a choice in the scripted state");
        scene.run(1);
        check(!scene.heard("actuation.throw_failed") && !scene.heard("actuation.thrown"), "the throw waits");
        check(!scene.core.gesture(kSoldier, "ACT_SIGNAL_HALT") && !scene.hands.clip_plays && !scene.core.free_body(kSoldier),
              "nothing else begins meanwhile");
        body.scripted = false;
        check(scene.core.take_schedule(kSoldier) == throws, "the first choice after it is the throw");
        body.throwing = true;
        scene.tick();
        check(!scene.core.throw_grenade(kSoldier, &at, 77), "1 throw at a time");
        body.throwing = false;
        scene.tick();
        check(scene.heard("actuation.throw_failed") && !scene.heard("actuation.thrown"),
              "a throw that ends without a release has failed");
        check(scene.core.throw_grenade(kSoldier, &at, 77), "he can be told again");
        scene.events.clear();
        body.alive = false;
        scene.tick();
        check(scene.heard("actuation.throw_failed"), "a dead man throws nothing");
    }
    {
        // The game takes the owner off a thrown weapon, so a carried one is never lent, whoever carries it.
        Scene scene;
        const Vec3 at{600, 0, 0};
        for (const Handle who : {Handle(kSoldier), Handle(kSoldier + 1)})
        {
            scene.hands.carried[77] = who;
            check(!scene.core.throw_grenade(kSoldier, &at, 77) && scene.hands.throws == 0 &&
                      scene.core.why().find("carries") != std::string::npos &&
                      scene.core.soldier(kSoldier)->schedule.empty(),
                  "a carried weapon is not thrown");
        }
        scene.hands.carried.clear();
        check(scene.core.throw_grenade(kSoldier, &at, 77) && scene.hands.thrown_weapon == 77, "a loose one is");
    }
    {
        Scene scene;
        const Vec3 at{600, 0, 0};
        scene.hands.clip_plays = true;
        check(!scene.core.throw_grenade(kSoldier, &at, 77) && scene.hands.throws == 0 && scene.hands.clip_plays &&
                  !scene.core.free_body(kSoldier) && !scene.core.gesture(kSoldier, "ACT_SIGNAL_HALT"),
              "the clip of somebody else is not cut");
    }
    {
        Scene slow, quick;
        for (Scene* const scene : {&slow, &quick})
        {
            FireSkill skill;
            skill.reaction_scale = scene == &slow ? 3 : 0.5;
            skill.reaction_floor_s = 0.25;
            scene->core.set_skill(kSoldier, skill);
            scene->fight();
            scene->run(3);
        }
        const auto latency = [](const Scene& scene) {
            const auto at = std::find_if(scene.events.begin(), scene.events.end(),
                                         [](const Event& event) { return event.kind == "actuation.reacted"; });
            return at == scene.events.end() ? -1 : at->number("seconds");
        };
        check(latency(quick) >= 0.25 && latency(slow) > latency(quick), "difficulty reaches his reaction time");
    }
    {
        Scene scene;
        scene.hands.bodies[kPlayer] = standing_at(300, 0, 2);
        scene.fight();
        check(scene.core.choose_enemy(kSoldier, kPlayer) && scene.hands.bodies[kSoldier].enemy == kPlayer &&
                  !scene.core.choose_enemy(kSoldier, 4000),
              "he takes the enemy he is given");
    }
}

// What the game makes of a place that is named for a clip.
Placement begun(const Placement& begins, const Vec3& at, const Vec3& angles)
{
    const double r = 57.29577951308232;
    const double cp = std::cos(angles.x / r), sp = std::sin(angles.x / r), cy = std::cos(angles.y / r),
                 sy = std::sin(angles.y / r), cr = std::cos(angles.z / r), sr = std::sin(angles.z / r);
    const double turn[3][4] = {{cp * cy, sp * sr * cy - cr * sy, sp * cr * cy + sr * sy, at.x},
                               {cp * sy, sp * sr * sy + cr * cy, sp * cr * sy - sr * cy, at.y},
                               {-sp, sr * cp, cr * cp, at.z}};
    Placement out;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
        {
            double sum = j == 3 ? turn[i][3] : 0;
            for (int k = 0; k < 3; ++k)
                sum += turn[i][k] * begins.row[k][j];
            out.row[i][j] = static_cast<float>(sum);
        }
    return out;
}

void clip_start_tests()
{
    // The body begins 29 units ahead and 59 to the right of the reference, tilted and turned against it.
    const Placement tilted = begun({}, {29.17f, -58.7f, 3}, {12, 35, -8});
    for (const Placement& begins : {Placement{}, begun({}, {29.17f, -58.7f, 0}, {0, 0, 0}), tilted})
        for (const double yaw : {0.0, -65.07, 94.8, 180.0})
        {
            const Vec3 body{-9753.9f, -1593, 53200};
            Vec3 at, angles;
            reference_for(begins, body, yaw, at, angles);
            const Placement got = begun(begins, at, angles);
            const double c = std::cos(yaw / 57.29577951308232), s = std::sin(yaw / 57.29577951308232);
            check(std::abs(got.row[0][3] - body.x) < 0.05 && std::abs(got.row[1][3] - body.y) < 0.05 &&
                      std::abs(got.row[2][3] - body.z) < 0.05,
                  "a clip begins where he stands, wherever its reference is");
            check(std::abs(got.row[0][0] - c) < 0.001 && std::abs(got.row[1][0] - s) < 0.001 &&
                      std::abs(got.row[2][2] - 1) < 0.001,
                  "upright and turned as asked");
        }
}

// What a clip does to a living man: whether it lays him down, and what is in its way.
void clip_way_tests()
{
    Scene scene;
    // Measured in Titanfall 2's models: the clip a man hit in the leg fell flat with and stood up from again, a
    // stumble, a step aside, and one that bends around a corner.
    const auto add = [&](const char* name, double lowest, std::vector<Vec3> way) {
        ClipFacts clip;
        clip.name = name;
        clip.seconds = 3;
        scene.hands.model_clips.push_back(clip);
        scene.hands.lowest[name] = lowest;
        scene.hands.ways[name] = std::move(way);
    };
    scene.hands.model_clips.clear();
    add("falls flat", 0.27, {{}, {}});
    add("stumble", 0.73, {{}, {68, 0, 0}});
    add("aside", 0.65, {{}, {0, -56, 0}});
    add("around", 0.9, {{}, {60, 0, 0}, {60, 60, 0}, {0, 60, 0}});
    add("on the spot", 0.99, {{}, {5, 2, 0}, {}});
    BodyFacts& man = scene.hands.bodies[kSoldier];
    man.origin = {0, 0, 0};
    man.aim = {1, 0, 0};
    man.stance = Stance::standing;
    std::string running; // what the last clip was for: only that ends it
    const auto plays = [&](const std::string& name, const std::string& action, const double* yaw = nullptr) {
        scene.core.clear_clip(kSoldier, running);
        scene.hands.played.clear();
        running = action;
        const bool good = scene.core.play_sequence(kSoldier, name, yaw, false, action);
        check(good == (scene.hands.played == name), "a refused clip never begins");
        return good;
    };
    check(!plays("falls flat", "flinch"), "no hit lays a man down who lives on");
    check(plays("stumble", "flinch") && !scene.hands.passes, "a stumble shows it, and walls stop him");
    check(plays("falls flat", "medic"), "an act may lay him down");
    man.stance = Stance::crouched;
    check(plays("falls flat", "flinch"), "a crouched man bends that low in his own clips");
    man.stance = Stance::standing;

    // Everything that carries him, whatever for.
    for (const std::string action : {"flinch", "move", "melee", "script", "medic"})
    {
        // A wall 30 units ahead of him, or the edge of a drop: the ground he can walk on ends there.
        scene.hands.walkable = [](const Vec3& from, const Vec3& to) { return std::max(from.x, to.x) < 30; };
        check(!plays("stumble", action), (std::string("nothing carries him into a wall or over an edge: ") + action).c_str());
        check(plays("aside", action), (std::string("past it he goes: ") + action).c_str());
        check(plays("on the spot", action), (std::string("what keeps him in place plays anywhere: ") + action).c_str());
        const double back = 180;
        check(plays("stumble", action, &back), (std::string("turned away from it he goes: ") + action).c_str());
        scene.hands.walkable = [](const Vec3& from, const Vec3& to) { return std::max(from.x, to.x) < 65; };
        check(plays("stumble", action), (std::string("3 units less than it wants are no wall: ") + action).c_str());
        // On the bend, off the straight line to where he ends.
        scene.hands.walkable = [](const Vec3& from, const Vec3& to) { return std::max(from.x, to.x) < 50; };
        check(!plays("around", action), (std::string("the way counts, not where it ends: ") + action).c_str());
        scene.hands.walkable = nullptr;
        check(plays("around", action), (std::string("with nothing there it plays: ") + action).c_str());
    }
    // Over an obstacle, or in an act with others, who asks for it has looked.
    scene.hands.walkable = [](const Vec3&, const Vec3&) { return false; };
    std::string error;
    ClipPart part{kSoldier, "stumble"};
    check(!scene.core.may_play(part, nullptr, error) && !error.empty(), "asked before, the answer is the same");
    scene.core.clear_clip(kSoldier, running);
    part.leaves_ground = true;
    check(scene.core.play_clip(part, nullptr, true, error) && scene.hands.passes, "a vault goes over it");
    scene.core.clear_clip(kSoldier, part.action);
    part.leaves_ground = false;
    part.steady = true;
    check(scene.core.play_clip(part, nullptr, true, error) && scene.hands.passes, "2 in an act do not push each other");
}

void clip_fade_tests()
{
    BodyScene scene;
    scene.hands.fades = 0.2;
    check(std::abs(scene.core.sequence_seconds(kSoldier, "act") - 0.8) < 0.001,
          "a clip lasts until it gives way to the next");
    check(scene.core.play_sequence(kSoldier, "act", nullptr), "the clip starts");
    scene.run(0.6);
    check(scene.hands.clip_plays, "it plays");
    scene.run(0.3);
    check(!scene.hands.clip_plays, "it ends while the next one can still fade in from it");
    scene.hands.followed = 0;
    scene.tick();
    check(scene.hands.followed == 2, "for both soldiers the game goes on following the clip after its end, so the next one can fade in");
    scene.hands.fades = 5;
    check(std::abs(scene.core.sequence_seconds(kSoldier, "act") - 1) < 0.001,
          "a clip shorter than its fade plays to its end");
}

void priority_tests()
{
    {
        Problems problems;
        ActuationSettings shipped, read;
        check(read_actuation_settings(shipped_text("actuation.json"), shipped, problems) && problems.empty(),
              "the shipped order reads without a problem");
        const auto& rows = shipped.priorities;
        const auto yields = [&rows](const char* running, const char* action) {
            return outranked(rows, running, action).empty();
        };
        for (const char* const top : {"flinch", "medic"})
        {
            for (const char* const other : {"signal", "salute", "script", "move", "scene", "deploy", "unheard_of"})
                check(!yields(top, other) && yields(other, top), "hits and the medic come before everything");
            check(yields(top, top), "the next one of the same goes on from it");
        }
        check(!yields("flinch", "medic") && !yields("medic", "flinch"), "neither takes the other's place");
        check(!yields("move", "signal") && yields("signal", "move") && yields("scene", "signal") &&
                  !yields("signal", "turn"),
              "then what he does, his signals, and what he does for fun");
        check(!yields("corner", "signal") && !yields("corner", "salute") && !yields("corner", "turn") &&
                  yields("corner", "flinch") && yields("corner", "medic") && yields("corner", "throw") &&
                  yields("corner", "move"),
              "only what matters more cuts a step out from a corner short");
        check(shipped.corner.size() == std::size(kCornerSteps) &&
                  std::none_of(shipped.corner.begin(), shipped.corner.end(),
                               [](const auto& step) { return step.second.empty(); }),
              "every step of a corner has a schedule");
        check(yields("move", "script") && yields("unheard_of", "script") && !yields("unheard_of", "signal"),
              "an unknown action counts as a script's");
        check(outranked({}, "flinch", "signal").empty(), "without an order everything makes way");
        std::string twice = shipped_text("actuation.json");
        twice.replace(twice.find("\"salute\"]"), 9, "\"medic\"]");
        check(!read_actuation_settings(twice, read, problems) && !problems.empty(), "1 action in 2 rows is refused");
    }
    {
        BodyScene scene;
        std::string error;
        ClipPart part{kSoldier, "act"};
        part.action = "medic";
        check(scene.core.play_parts({part}, {}, 0, false, error) && !scene.core.may_react(kSoldier),
              "a medic at work shows a hit only on top of it");
        check(!scene.core.gesture(kSoldier, "ACT_SIGNAL_HALT") && !scene.core.free_body(kSoldier) &&
                  !scene.core.clear_clip(kSoldier, "move") && scene.core.soldier(kSoldier)->clip == "act",
              "nothing less important takes his body");
        check(scene.core.gesture(kSoldier, "ACT_SIGNAL_HALT", scene.now + 5), "a signal waits for its turn");
        scene.run(0.5);
        check(scene.core.soldier(kSoldier)->clip == "act", "for as long as he works");
        scene.run(1);
        check(scene.core.soldier(kSoldier)->clip == "ACT_SIGNAL_HALT", "and is shown then");
        check(scene.core.may_react(kSoldier) && scene.core.play_parts({part}, {}, 0, false, error),
              "work takes its place at once");
        check(scene.core.clear_clip(kSoldier, "medic") && !scene.hands.clip_plays, "who began it can end it");
        check(scene.core.play_parts({part}, {}, 0, false, error), "he works again");
        scene.hands.stop_clip(kSoldier);
        check(scene.core.may_react(kSoldier) && scene.core.play_sequence(kSoldier, "loop", nullptr),
              "a clip the game has ended holds nothing");
        check(scene.core.play_parts({part}, {}, 0, false, error), "and once more");
        scene.core.note_death_held(kSoldier, kOpponent);
        check(scene.core.soldier(kSoldier)->clip != "act" || scene.core.soldier(kSoldier)->dies,
              "going down ends everything");
    }
    {
        // A script may let a heavy hit end the clip of an NPC. The game looks right after each decision.
        BodyScene scene;
        const auto decides = [&scene] {
            const int before = scene.hands.kept;
            scene.core.decide(kSoldier, scene.now);
            return scene.hands.kept > before;
        };
        std::string error;
        ClipPart part{kSoldier, "act"};
        check(!decides(), "without a clip the game decides alone");
        for (const char* const action : {"flinch", "medic", "move", "deploy", "signal"})
        {
            part.action = action;
            const bool holds = part.action == "flinch" || part.action == "medic";
            check(scene.core.play_parts({part}, {}, 0, false, error) && decides() == holds,
                  "a heavy hit ends no flinch and no work of a medic, but the rest");
            check(scene.core.clear_clip(kSoldier, action) && !decides(), "and is as it was once the clip is over");
        }
        for (const char* const action : {"medic", "deploy"})
        {
            check(scene.core.free_body(kSoldier, action), "his body is free for a script");
            scene.hands.clip_plays = true;
            check(decides() == (std::string_view(action) == "medic"), "the clip a script plays for it counts as that");
            scene.hands.clip_plays = false;
            check(!decides(), "until it ends");
            scene.hands.clip_plays = true;
            check(!decides(), "the next one of a script is its own");
            scene.hands.clip_plays = false;
        }
    }
}

void repeat_clip_tests()
{
    BodyScene scene;
    ClipPart part{kSoldier, "act"};
    part.repeats_s = 3.5;
    part.steady = true;
    std::string error;
    check(scene.core.play_parts({part}, {}, 0, false, error), "a part that repeats starts");
    bool gap = false;
    for (int i = 0; i < 6; ++i)
    {
        scene.run(0.5);
        gap = gap || !scene.hands.clip_plays;
    }
    check(!gap && !scene.heard("actuation.clip", "ended"), "it begins again without a gap");
    scene.run(1);
    check(!scene.hands.clip_plays, "it ends when its time is over");
}

// The clip of a fall hands his body to the physics long before he has landed.
void whole_fall_tests()
{
    for (const bool kept : {true, false})
    {
        BodyScene scene;
        check(!scene.data.settings.body_event.empty(), "the shipped settings name the event that takes a body");
        ClipFacts fall = clip_of("fall", 3);
        fall.events.push_back({scene.data.settings.body_event, "", 1.2});
        scene.hands.model_clips.push_back(fall);
        scene.hands.fades = 0.2;
        scene.hands.bodies_kept = kept;
        scene.core.set_settings(scene.data.settings);
        std::string error;
        const Vec3 at;
        const std::vector<ClipPart> parts{{kSoldier, "fall", 2.8}};
        check(!scene.core.keeps_body(kSoldier) && scene.core.play_parts(parts, at, 0, false, error) &&
                  !scene.core.keeps_body(kSoldier),
              "the game takes the body of who is meant to die in the clip");
        check(scene.core.play_parts(parts, at, 0, true, error) && scene.core.keeps_body(kSoldier) == kept,
              "it leaves him his body when he is meant to live");
        scene.run(1);
        check(scene.hands.clip_plays, "he falls");
        scene.run(0.3);
        check(scene.hands.clip_plays == kept, "past that event only when the game can be kept from it");
        scene.run(1.3);
        check(scene.hands.clip_plays == kept, "then up to where the clip fades");
        scene.run(0.4);
        check(!scene.hands.clip_plays && !scene.core.keeps_body(kSoldier), "after it the game has his body again");
    }
    // The same with a man who is down, and nobody comes with a clip after it.
    for (const bool kept : {true, false})
    {
        BodyScene scene;
        ClipFacts fall = clip_of("fall", 3);
        fall.events.push_back({scene.data.settings.body_event, "", 1.2});
        scene.hands.model_clips.push_back(fall);
        scene.hands.fades = 0.2;
        scene.hands.bodies_kept = kept;
        scene.core.set_settings(scene.data.settings);
        scene.core.set_downable(kSoldier, true);
        scene.core.note_death_held(kSoldier, kOpponent);
        scene.tick();
        std::string error;
        check(scene.core.play_clip({kSoldier, "fall", 2.8}, nullptr, true, error), "who goes down shows a fall");
        const double began = scene.now;
        while (scene.hands.played == "fall" && scene.now < began + 5)
            scene.tick();
        const double lay = scene.now - began;
        check(kept ? lay > 2.8 && lay < 3 : lay <= 1.2,
              "he lies there while the fall fades, or before the game would take his body");
    }
}

void whole_clip_tests()
{
    {
        BodyScene scene;
        check(!scene.hold.empty() && !scene.data.settings.deadly_events.empty() &&
                  !scene.data.settings.body_bones.empty(),
              "the shipped settings name the events that kill and the bones of the body");
        check(scene.core.play_sequence(kSoldier, "act", nullptr) && scene.hands.played == "act",
              "a clip is played by its name");
        scene.run(1.2);
        check(!scene.hands.clip_plays && scene.heard("actuation.clip", "ended"), "it ends with its length");
        check(!scene.core.play_sequence(kSoldier, "no_such_clip", nullptr), "a clip his model lacks is refused");
        check(scene.core.play_sequence(kSoldier, "loop", nullptr), "a loop starts");
        scene.run(5);
        check(!scene.hands.clip_plays, "it ends after 1 pass when nobody said that it holds");
        check(scene.core.play_sequence(kSoldier, "loop", nullptr, true), "a loop that holds starts");
        scene.run(5);
        check(scene.hands.clip_plays, "it goes on until it is ended");
        scene.hands.calm = false;
        scene.hands.alarmed = true;
        scene.tick();
        check(!scene.hands.clip_plays, "the first suspicion ends a clip of a relaxed man");
    }
    {
        BodyScene scene;
        check(scene.core.play_sequence(kSoldier, "deadly_act", nullptr) && scene.did(scene.hold, true),
              "the scripts let the event that would kill him pass");
        scene.run(1.7);
        check(scene.hands.clip_plays && !scene.did(scene.hold, false), "then he plays past it");
        scene.run(0.6);
        check(scene.did(scene.hold, false), "with the clip that ends too");
    }
    {
        BodyScene scene;
        std::string error;
        const ScriptJobs& jobs = scene.data.settings.jobs;
        check(scene.core.drop_weapon(kSoldier, error) && scene.did(jobs.drop_weapon, true), "his weapon falls");
        DroppedWeapon lies;
        lies.known = true;
        lies.at = {50, 0, 0};
        scene.core.note_weapon(kSoldier, lies);
        DroppedWeapon found;
        check(scene.core.weapon_dropped(kSoldier, found) && found.known && found.at.x == 50, "the scripts say where");
        check(scene.core.take_up_weapon(kSoldier, error) && !scene.core.weapon_dropped(kSoldier, found),
              "and he has it again");
        scene.tick();
        check(scene.heard("soldier.weapon_dropped") && scene.heard("soldier.weapon_taken_up"), "both are told");
    }
    {
        // The slots of the game: 0 to 3 for guns, 4 against heavy armor.
        constexpr Handle none = kNoHandle, lstar = 11, rifle = 12, launcher = 13, spare = 14;
        const auto old = [](const std::vector<Handle>& slots, Handle held, Handle given, bool heavy) {
            return superseded_weapon(slots, 4, held, given, heavy);
        };
        check(old({lstar, none, none, none, none}, lstar, none, false) == lstar,
              "a new gun replaces the one he fires with, with room for both too");
        check(old({lstar, none, none, none, launcher}, lstar, none, false) == lstar, "and not the second weapon");
        check(old({lstar, none, none, none, launcher}, launcher, none, false) == lstar,
              "also while he has the second weapon in his hands");
        check(old({lstar, rifle, none, none, launcher}, lstar, rifle, false) == lstar,
              "also when he carried the new one already");
        check(old({rifle, spare, none, none, launcher}, rifle, rifle, false) == none, "his own gun replaces nothing");
        check(old({rifle, spare, none, none, launcher}, launcher, rifle, false) == none,
              "a gun he only takes to hand again replaces nothing");
        check(old({none, none, none, none, launcher}, none, none, false) == none, "with empty hands nothing goes");
        check(old({rifle, none, none, none, none}, rifle, none, true) == none, "a second weapon takes no gun away");
        check(old({rifle, none, none, none, launcher}, rifle, none, true) == launcher, "but the other second weapon");
    }
    {
        BodyScene scene;
        const ActuationSettings& settings = scene.data.settings;
        check(!settings.hit_rules.empty(), "the shipped hit rules are read");
        for (const std::string& rule : settings.hit_rules)
            check(rule.starts_with("does ") && rule.back() == '\n', "each is a list of lines");
        const auto death = std::ranges::find_if(settings.hit_rules,
                                                [](const std::string& rule) { return rule.starts_with("does death\n"); });
        check(death != settings.hit_rules.end() && death->find("classes rifle\n") != std::string::npos &&
                  death->find("removes DF_KNOCK_BACK\n") != std::string::npos,
              "a rifle does not throw the man it kills");
        check(std::ranges::none_of(settings.hit_rules,
                                   [](const std::string& rule) { return rule.find("DF_RAGDOLL") != std::string::npos; }),
              "and no hit skips the death clip, the body falls from it");
    }
    {
        BodyScene scene;
        scene.hands.jobs_work = false;
        check(scene.core.play_sequence(kSoldier, "deadly_act", nullptr), "without the scripts he plays it as well");
        scene.run(1.48);
        check(!scene.hands.clip_plays, "but it ends before the event");
        check(!scene.core.play_sequence(kSoldier, "dies_at_once", nullptr), "one that kills as it starts is refused");
    }
}

void act_tests()
{
    const Vec3 place{50, 0, 0};
    {
        BodyScene scene;
        constexpr Handle kBody = 300;
        scene.hands.lying.insert(kBody);
        check(scene.core.play_scene({{kSoldier, "act", 0}, {kMate, "loop", 0.5}, {kBody, "act", 0}}, place, 90,
                                    scene.error) &&
                  scene.hands.placed.size() == 3,
              "2 soldiers and a body play 1 act");
        scene.hands.placed.clear();
        scene.hands.stubborn.insert(kMate);
        const int before = scene.hands.stops[kSoldier];
        check(!scene.core.play_scene({{kSoldier, "act", 0}, {kMate, "act", 0}, {kBody, "act", 0}}, place, 90,
                                     scene.error) &&
                  !scene.error.empty() && scene.hands.stops[kSoldier] > before && !scene.hands.placed.count(kBody),
              "when 1 cannot, nobody does");
        scene.hands.placed.clear();
        check(!scene.core.play_scene({{kSoldier, "act", 0}, {kMate, "no_such_clip", 0}}, place, 0, scene.error) &&
                  scene.hands.placed.empty(),
              "a missing clip is seen before anybody starts");
        check(!scene.core.play_scene({}, place, 0, scene.error), "an act needs parts");
    }
    {
        BodyScene scene;
        scene.hands.weapons.erase(kOpponent);
        ClipHands& clips = scene.core;
        check(clips.play_clip({kOpponent, "act", 0}, nullptr, true, scene.error) && scene.hands.clip_plays,
              "an NPC that is not managed can play a clip");
        scene.run(1.2);
        check(!scene.hands.clip_plays && scene.hands.stops[kOpponent] == 1, "and it is ended for him too");
        check(!clips.play_clip({4000, "act", 0}, nullptr, true, scene.error), "nobody plays nothing");
    }
    {
        BodyScene scene;
        check(scene.core.play_layer(kSoldier, "act", 1, 0, 0.1) && scene.hands.on_top.size() == 1,
              "a clip is played on top");
        check(!scene.hands.layer_holds, "played to its end it goes by itself");
        scene.run(1.2);
        check(scene.hands.on_top.empty(), "it goes with its end");
        check(scene.core.play_layer(kSoldier, "act", 1, 3, 0.1) && scene.hands.layer_holds,
              "asked for longer than it is, it stays on its last frame");
        scene.run(1.5);
        const bool stays = scene.hands.on_top.size() == 1;
        scene.run(2);
        check(stays && scene.hands.on_top.empty(), "until the time asked for is over");
        check(scene.core.play_layer(kSoldier, "loop", 1, 0, 0) && scene.core.play_layer(kSoldier, "act", 1, 0, 0) &&
                  !scene.core.play_layer(kSoldier, "deadly_act", 1, 0, 0),
              "no more than his body has room for");
        check(scene.core.stop_layer(kSoldier, "loop", 0) && !scene.core.stop_layer(kSoldier, "loop", 0),
              "it is stopped once");
    }
    {
        using Names = std::vector<std::string>;
        BodyScene scene;
        scene.hands.slow_fades = true;
        check(!scene.core.wear_face(kSoldier, "no_such_clip", 1, 0.2, 0.5) &&
                  scene.core.wear_face(kSoldier, "act", 1, 0.2, 0.5) && scene.core.worn_face(kSoldier) == "act" &&
                  scene.hands.layer_holds,
              "a face his model has is put on");
        scene.run(3);
        check(scene.hands.on_top == Names{"act"}, "and stays, however long its clip is");
        check(scene.core.wear_face(kSoldier, "loop", 1, 0.2, 0.5) && scene.hands.on_top == Names{"loop"} &&
                  scene.hands.fading == Names{"act"},
              "the next one fades in over it");
        check(scene.core.free_layers(kSoldier) == 1 && scene.core.play_layer(kSoldier, "deadly_act", 1, 0, 0) &&
                  scene.hands.fading.empty() && scene.core.worn_face(kSoldier) == "loop",
              "a gesture or a hit does not wait for the old face to be gone");
        check(!scene.core.play_layer(kSoldier, "act", 1, 0, 0), "and nothing takes the layer of the face");
        check(scene.core.wear_face(kSoldier, "act", 1, 0.2, 0) && scene.core.worn_face(kSoldier) == "act" &&
                  scene.hands.on_top == Names{"deadly_act", "act"},
              "without room to fade the new face takes the place of the old one at once");
        scene.hands.on_top.clear();
        scene.run(0.1);
        check(scene.core.worn_face(kSoldier) == "act", "a face something took away is put back");
    }
    {
        BodyScene scene;
        scene.core.wear_face(kSoldier, "act", 1, 0.2, 0.5);
        scene.hands.on_top.push_back("held");
        scene.core.wear_face(kSoldier, "loop", 1, 0.2, 0.5);
        scene.run(0.2);
        const bool waits = scene.core.worn_face(kSoldier) == "act";
        scene.run(0.6);
        check(waits && scene.core.worn_face(kSoldier) == "loop", "a new face waits for room only as long as it may");
    }
}

void wound_tests()
{
    {
        BodyScene scene;
        scene.hands.bodies[kSoldier].health = 40;
        check(scene.core.heal(kSoldier, 30) && scene.hands.bodies[kSoldier].health == 70, "he is healed");
        check(scene.core.heal(kSoldier, 500) && scene.hands.bodies[kSoldier].health == 100 &&
                  !scene.core.heal(kSoldier, 1),
              "never above his top health");
        scene.tick();
        check(scene.heard("soldier.healed"), "it is told");
    }
    {
        BodyScene scene;
        check(scene.core.set_downable(kSoldier, true) && scene.did(scene.held_death, true) &&
                  !scene.core.downed(kSoldier),
              "the scripts keep the deadly hit from him");
        scene.core.note_death_held(kSoldier, kOpponent);
        scene.tick();
        std::string error;
        check(scene.core.drop_weapon(kSoldier, error), "his weapon can fall while he goes down");
        check(scene.core.downed(kSoldier) && !scene.hands.may_shoot && scene.heard("soldier.downed"),
              "it leaves him lying and out of the fight");
        check(scene.core.play_sequence(kSoldier, "loop", nullptr), "a downed man can play a clip");
        check(scene.core.set_downable(kSoldier, false) && scene.did(scene.data.settings.jobs.let_die, true),
              "then he is let die");
        scene.hands.bodies[kSoldier].alive = false;
        scene.run(0.3);
        const auto deaths = std::count_if(scene.events.begin(), scene.events.end(),
                                          [](const Event& at) { return at.kind == "soldier.died"; });
        check(scene.heard("soldier.bled_out") && deaths == 1, "his death is told once");
    }
    {
        BodyScene scene;
        const auto stops = [&] { return scene.hands.stops[kSoldier]; };
        std::string error;
        scene.core.set_downable(kSoldier, true);
        scene.core.play_sequence(kSoldier, "act", nullptr);
        const int before = stops();
        scene.core.note_death_held(kSoldier, kOpponent);
        scene.tick();
        check(scene.hands.played == "act" && scene.hands.clip_runs(kSoldier) && stops() == before &&
                  !scene.core.lies(kSoldier),
              "an act that begins with the hit has a moment to come first");
        ClipPart fall{kSoldier, "act", 0};
        check(scene.core.play_clip(fall, nullptr, true, error) && scene.core.lies(kSoldier), "a clip takes him down");
        scene.run(1.2);
        check(scene.hands.played == "loop" && scene.hands.clip_runs(kSoldier) && stops() == before,
              "after it he lies there by himself, with no gap");
        check(!scene.hands.turned, "played where he is, the plain way of the game");
        const auto dropped = [&] {
            return std::count(scene.hands.jobs_done.begin(), scene.hands.jobs_done.end(),
                              scene.data.settings.jobs.drop_weapon + " on");
        };
        check(dropped() == 1, "his weapon lies beside him");
        check(scene.core.play_clip({kSoldier, "act", 0.5}, nullptr, false, error), "others may play a clip with him");
        scene.run(0.4);
        check(scene.hands.played == "act", "it is shown to its end");
        scene.run(0.3);
        check(scene.hands.played == "loop" && stops() == before, "then he lies there again");
        ClipPart inside{kSoldier, "act", 0};
        inside.begin_s = 0.6;
        check(scene.core.play_clip(inside, nullptr, true, error) && scene.hands.skipped == 0.6,
              "a clip can begin inside");
        scene.run(0.3);
        const bool shown = scene.hands.played == "act";
        scene.run(0.3);
        check(shown && scene.hands.played == "loop", "it is over so much sooner");
        scene.hands.skips = false;
        check(!scene.core.play_clip(inside, nullptr, true, error) && !error.empty(),
              "it is not shown from its beginning instead");
        scene.hands.skips = true;
        scene.hands.stops[kSoldier] = before; // that one was stopped
        scene.run(0.3);
        check(scene.hands.played == "loop" && scene.hands.clip_runs(kSoldier) && dropped() == 1,
              "he lies there after that too, and drops it only once");
        check(scene.core.play_sequence(kSoldier, "act", nullptr) && scene.core.clear_clip(kSoldier) &&
                  scene.hands.clip_runs(kSoldier),
              "a clip taken from him does not set him free");
        scene.run(1.2);
        check(scene.hands.played == "loop" && stops() == before, "he goes over into lying there");
        scene.hands.stop_clip(kSoldier);
        scene.tick();
        check(scene.hands.clip_runs(kSoldier), "nor does the game when it ends his clip");
        scene.core.cease_fire(kSoldier, true);
        scene.core.cease_fire(kSoldier, false);
        check(!scene.hands.may_shoot, "nobody lets him shoot");
        check(scene.core.get_up(kSoldier, 0.5) && !scene.hands.clip_runs(kSoldier) && !scene.hands.may_shoot,
              "helped up he has his body back");
        check(scene.core.take_up_weapon(kSoldier, error) && scene.hands.may_shoot, "and shoots with his weapon again");
    }
    {
        BodyScene scene;
        std::string error;
        scene.core.set_downable(kSoldier, true);
        scene.core.note_death_held(kSoldier, kOpponent);
        scene.run(scene.data.settings.lie_wait_s + 0.1);
        check(scene.hands.played != "loop" && scene.did(scene.data.settings.jobs.let_die, false),
              "whom no clip takes to the ground dies on his feet");
    }
    {
        BodyScene scene;
        std::string error;
        scene.core.set_downable(kSoldier, true);
        scene.core.note_death_held(kSoldier, kOpponent);
        scene.tick();
        check(scene.core.play_clip({kSoldier, "loop", 0, true}, nullptr, true, error), "he lies there with a loop");
        const int before = scene.hands.stops[kSoldier];
        scene.run(5);
        check(scene.hands.played == "loop" && scene.hands.stops[kSoldier] == before && scene.hands.clip_runs(kSoldier) &&
                  !scene.did(scene.data.settings.jobs.let_die, true),
              "it goes on until somebody plays something else with him");
    }
    {
        BodyScene scene;
        scene.data.settings.disabled_clips = {"lost_clip"};
        scene.core.set_settings(scene.data.settings);
        scene.core.set_downable(kSoldier, true);
        scene.core.note_death_held(kSoldier, kOpponent);
        check(!scene.core.downed(kSoldier) && scene.did(scene.data.settings.jobs.let_die, false),
              "who has no clip to lie there with dies on his feet");
    }
    {
        BodyScene scene;
        check(!scene.core.set_dying(kSoldier, "no_such_clip") && scene.core.set_dying(kSoldier, "dies"),
              "he can only die with a clip of his model");
        scene.core.note_death_held(kSoldier, kOpponent);
        check(scene.hands.played == "dies" && !scene.did(scene.data.settings.jobs.let_die, true),
              "the hit starts the clip");
        check(!scene.core.play_sequence(kSoldier, "act", nullptr), "nothing else is played then");
        scene.run(1.2);
        check(scene.did(scene.data.settings.jobs.let_die, true), "and he dies at its end");
    }
    {
        BodyScene scene;
        scene.hands.jobs_work = false;
        check(!scene.core.set_downable(kSoldier, true) && !scene.core.set_dying(kSoldier, "dies") &&
                  !scene.core.set_hackable(kSoldier, true),
              "without the scripts he dies as the game has it");
    }
}

void moving_signal_tests()
{
    Scene scene;
    scene.fight();
    BodyFacts& body = scene.hands.bodies[kSoldier];
    body.moving = true;
    check(!scene.core.gesture(kSoldier, "wave_on"), "setting off he is not stopped by a clip that stands");
    body.velocity = {107, 0, 0};
    check(scene.core.gesture(kSoldier, "wave_on") && scene.hands.played == "pt_generic_run_N_wave",
          "on his way he waves with the clip that moves like he does");
    scene.run(2);
    body.velocity = {260, 0, 0};
    check(!scene.core.gesture(kSoldier, "wave_on"), "not when he is much faster than it");
    body.moving = false;
    body.velocity = {};
    check(scene.core.gesture(kSoldier, "wave_on") && scene.hands.played != "pt_generic_run_N_wave",
          "standing he stays where he is");
    {
        // The game's own velocity rests while a dodge carries him.
        Scene dodging;
        dodging.fight();
        ClipFacts dodge, sway;
        dodge.name = "dodge";
        dodge.seconds = sway.seconds = 1.2;
        dodge.has_movement = sway.has_movement = true;
        dodge.movement = {5, -90, 0};
        sway.name = "sway";
        sway.movement = {5, 2, 0};
        dodging.hands.model_clips = {dodge, sway};
        dodging.hands.clip_now = "dodge";
        dodging.hands.bodies[kSoldier].cycle = 0.1f;
        check(dodging.core.gesture(kSoldier, "ACT_SIGNAL_HALT", dodging.now + 5) && !dodging.hands.clip_plays,
              "a signal waits while a clip carries him");
        dodging.hands.clip_now = "sway";
        dodging.run(0.3);
        check(dodging.hands.clip_plays, "and shows when he stands");
    }
    {
        Scene idle;
        idle.fight();
        check(idle.core.idles_alert(kSoldier, true) && !idle.core.idles_alert(kSoldier, false) &&
                  !idle.core.idles_alert(kOpponent, true),
              "with an enemy he does not stand at ease");
        idle.data.settings.alert_idle = false;
        idle.core.set_settings(idle.data.settings);
        check(!idle.core.idles_alert(kSoldier, true), "a setting turns it off");
    }
    {
        // A leg on which he runs is no leg on which he stands: nothing sets it again.
        Scene walk;
        walk.fight();
        LegRequest leg;
        leg.point = {900, 0, 0};
        leg.arrive_radius = 40;
        walk.core.move_to(kSoldier, leg);
        walk.hands.bodies[kSoldier].moving = true;
        walk.run(walk.data.settings.leg_give_up_s * 2);
        check(walk.core.leg(kSoldier) == LegState::moving, "a leg goes on for as long as he moves");
    }
}

template <class T> void put(std::vector<unsigned char>& memory, std::size_t at, const T& value)
{
    std::memcpy(memory.data() + at, &value, sizeof(value));
}

// A record built by hand: the layout is the shipped one in kind, not in numbers.
void clip_lookup_tests()
{
    // Out of order, as many models have it.
    const char* const names[] = {"rig/zebra", "rig/aim_Satchel", "rig/aim_cover"};
    struct Record
    {
        const void* other;
        const char* name;
    };
    const Record own[] = {{nullptr, "rig/walk"}, {nullptr, "rig/Idle"}};
    const void* const records[] = {&own[0], &own[1]};
    const ClipList list{3, 2, records, names};
    check(find_clip_number(list, "rig/zebra") == 2 && find_clip_number(list, "rig/aim_cover") == 4,
          "a named clip is found out of order, numbered after the model's own");
    check(find_clip_number(list, "RIG/AIM_SATCHEL") == 3 && find_clip_number(list, "rig/idle") == 1,
          "the case of the letters does not matter");
    check(find_clip_number(list, "rig/aim") == -1 && find_clip_number(list, "rig/walking") == -1 &&
              find_clip_number({}, "rig/walk") == -1,
          "part of a name is not the clip, and an empty list has none");
}

void clip_reader_tests()
{
    ClipLayout layout;
    layout.name = 0;
    layout.activity = 4;
    layout.flags = 8;
    layout.activity_weight = 12;
    layout.event_count = 16;
    layout.events = 20;
    layout.blends = 24;
    layout.parameters = 32;
    layout.layer_count = 40;
    layout.bone_weights = 44;
    layout.modifiers = 48;
    layout.modifier_count = 52;
    layout.event_at = 0;
    layout.event_options = 4;
    layout.event_name = 12;
    layout.event_size = 16;
    layout.modifier_negated = 4;
    layout.modifier_size = 8;
    layout.bone_count = 0;
    layout.bones = 4;
    layout.bone_name = 0;
    layout.bone_size = 8;
    layout.loops = 1;
    layout.additive = 4;

    std::vector<unsigned char> record(256);
    const auto text = [&](std::size_t at, const char* words) {
        std::memcpy(record.data() + at, words, std::strlen(words) + 1);
    };
    text(160, "wave");
    text(170, "ACT_TEST");
    text(180, "crouch");
    text(190, "AE_KILL");
    put(record, layout.name, 160);
    put(record, layout.activity, 170);
    put(record, layout.flags, 1u);
    put(record, layout.activity_weight, 3);
    put(record, layout.event_count, 1);
    put(record, layout.events, 64);
    put(record, layout.blends, 1);
    put(record, layout.blends + 4, 1);
    put(record, layout.parameters, -1);
    put(record, layout.parameters + 4, -1);
    put(record, 64 + layout.event_at, 0.25f);
    text(64 + layout.event_options, "gib");
    put(record, 64 + layout.event_name, 190 - 64);
    // 2 bones, then the modifiers.
    put(record, layout.bone_weights, 100);
    put(record, 100, 0.0f);
    put(record, 104, 1.0f);
    put(record, layout.modifiers, 108);
    put(record, layout.modifier_count, 1);
    put(record, 108, 180 - 108);
    put(record, 108 + layout.modifier_negated, static_cast<unsigned char>(1));

    ClipFacts facts;
    facts.seconds = 2;
    read_clip_record(layout, record.data(), {0}, 2, facts);
    check(clip_record_name(layout, record.data()) == "wave" && facts.activity == "ACT_TEST" &&
              facts.activity_weight == 3 && facts.loop && !facts.additive,
          "a record tells its name, activity and kind");
    check(facts.events.size() == 1 && facts.events[0].name == "AE_KILL" && facts.events[0].options == "gib" &&
              std::abs(facts.events[0].at - 0.5) < 0.001,
          "an event is placed by the length of the clip");
    check(facts.modifiers == std::vector<std::string>{"!crouch"}, "a modifier that must not be there is marked");
    check(!facts.moves_body, "a clip without weight on the body leaves it alone");
    ClipFacts whole;
    read_clip_record(layout, record.data(), {1}, 2, whole);
    ClipFacts unsure;
    read_clip_record(layout, record.data(), {0}, 3, unsure);
    check(whole.moves_body && unsure.moves_body, "one with weight, or with weights for other bones, does not");
    check(clip_record_is_plain(layout, record.data()), "1 pose without parameters is plain");
    put(record, layout.parameters, 0);
    check(!clip_record_is_plain(layout, record.data()), "one that follows a parameter is not");

    std::vector<unsigned char> model(64);
    put(model, layout.bone_count, 2);
    put(model, layout.bones, 8);
    put(model, 8, 24);
    put(model, 16, 24);
    std::memcpy(model.data() + 32, "Def_HipB", 9);
    std::memcpy(model.data() + 40, "head", 5);
    check(bone_count(layout, model.data()) == 2 &&
              bones_named(layout, model.data(), {"hip"}) == std::vector<int>{0},
          "a bone is found by a part of its name");
}

void body_entry_tests()
{
    Desk desk;
    desk.hands.model_clips = {clip_of("act", 1), clip_of("dies", 1)};
    desk.core.set_settings(desk.data.settings);
    check(desk.command("actuation.play_sequence", with("clip", Value::str("act"))) &&
              desk.command_refused("actuation.play_sequence", with("clip", Value::str("no_such_clip"))),
          "script plays a clip by its name");
    desk.hands.bodies[kSoldier].health = 10;
    check(desk.command("actuation.heal", with("health", Value::num(20))) &&
              desk.hands.bodies[kSoldier].health == 30,
          "script heals him");
    check(desk.set("actuation.downable", Value::flag(true)) && desk.get("actuation.downable").boolean &&
              !desk.get("actuation.downed").boolean && desk.refuses("actuation.downed", Value::flag(true)),
          "script lets him be downed, a hit does it");
    check(desk.set("actuation.dying", Value::str("dies")) && desk.get("actuation.dying").text == "dies" &&
              desk.refuses("actuation.dying", Value::str("no_such_clip")),
          "script names the clip he dies with");
    Value ask = with("npc", Value::ent(kSoldier));
    ask.set("clip", Value::str("act"));
    Value facts;
    check(desk.ask("actuation.clip_facts", ask, facts) && facts.number_or("seconds", 0) == 1,
          "script reads what a clip is");
}

// The clip on the player's own screen that shows a hit with the next picture.
void jolt_tests()
{
    std::string text_in;
    JoltSettings settings;
    Problems problems;
    check(read_file(npci_tests::profile_folder() / "jolt.json", text_in) &&
              read_jolt_settings(text_in, settings, problems) && problems.empty() && settings.enabled,
          "jolt: the shipped file is good");
    settings.fade_in_s = 0.03;
    settings.again_share = 0.5;
    JoltTable table;
    table.set(settings);
    bool there = true;
    const auto still = [&](Handle, int) { return there; };
    const JoltClip first{4, "flinch_1", 0.6}, second{5, "flinch_2", 0.6};

    table.landed(kSoldier, 0);
    check(table.show(kSoldier, 0) == 0 && table.picture(0, still).empty(), "jolt: nothing shows without a clip at hand");
    table.offer(kSoldier, first, false);
    table.landed(kSoldier, 1);
    check(table.picture(1, still).empty(), "jolt: a shot at the own side starts nothing");
    table.open(kSoldier, true);
    table.landed(kSoldier, 1);
    table.landed(kSoldier, 1.001);
    std::vector<JoltStart> starts = table.picture(1.005, still);
    check(starts.size() == 1 && starts[0].npc == kSoldier && starts[0].clip.number == 4,
          "jolt: it starts with the next picture after the shot lands");
    check(!table.waits(kSoldier), "jolt: the clip is used up");
    table.offer(kSoldier, second, true);
    check(table.show(kSoldier, 1.05) == 0.6 && table.picture(1.012, still).empty(),
          "jolt: the server's answer to the same hit is no second jolt");
    table.picture(1.04, still);
    std::vector<JoltSeen> seen = table.take_seen();
    check(seen.size() == 1 && seen[0].by_shot && std::abs(seen[0].moves_after - 0.012) < 1e-9 &&
              std::abs(seen[0].full_after - 0.04) < 1e-9,
          "jolt: the wait is measured from the shot");
    table.landed(kSoldier, 1.2);
    check(table.picture(1.21, still).empty(), "jolt: a burst does not cut a clip off at its height");
    check(table.show(kSoldier, 1.4) == 0.6, "jolt: a hit only the server knows of shows too");
    starts = table.picture(1.41, still);
    check(starts.size() == 1 && starts[0].clip.number == 5, "jolt: with the next clip");
    there = false;
    table.picture(1.42, still);
    seen = table.take_seen();
    check(seen.size() == 1 && !seen[0].by_shot && seen[0].moves_after < 0, "jolt: one that is gone counts as unseen");
    table.offer(kSoldier, first, true);
    table.show(kSoldier, 3);
    table.picture(3, still);
    table.failed(kSoldier);
    table.offer(kSoldier, first, true);
    check(table.show(kSoldier, 3.01) > 0 && table.picture(3.02, still).size() == 1,
          "jolt: one that could not start does not block the next");
    table.offer(kSoldier, second, true);
    table.landed(kSoldier, 5);
    table.withdraw(kSoldier);
    check(table.picture(5.01, still).empty(), "jolt: none for who may not show it now");
    table.offer(kSoldier, second, true);
    settings.enabled = false;
    table.set(settings);
    table.landed(kSoldier, 6);
    check(table.show(kSoldier, 6) == 0 && table.picture(6, still).empty(), "jolt: off means off");
}

const npci_tests::Suite suite("actuation", [] {
    perception_tests();
    settings_tests();
    burst_tests();
    hold_tests();
    lane_tests();
    lowering_tests();
    aim_tests();
    clip_tests();
    salute_rule_tests();
    leg_here_tests();
    soldier_tests();
    leg_tests();
    fighting_leg_tests();
    script_job_tests();
    property_tests();
    command_tests();
    gesture_tests();
    captain_tests();
    clip_start_tests();
    clip_way_tests();
    clip_fade_tests();
    priority_tests();
    repeat_clip_tests();
    whole_clip_tests();
    whole_fall_tests();
    act_tests();
    wound_tests();
    moving_signal_tests();
    clip_lookup_tests();
    clip_reader_tests();
    body_entry_tests();
    jolt_tests();
});
} // namespace
