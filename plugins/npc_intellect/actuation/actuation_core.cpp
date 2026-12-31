#include "actuation_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <sstream>
#include <utility>

namespace npci
{
namespace
{
constexpr double kDegrees = 57.29577951308232;

WeaponCurve curve_of(const WeaponFacts& weapon)
{
    WeaponCurve out;
    out.damage_near = weapon.damage_near;
    out.damage_far = weapon.damage_far;
    out.near_distance = weapon.near_distance;
    out.far_distance = weapon.far_distance;
    out.range = weapon.range;
    out.shots_per_second = weapon.shots_per_second;
    out.burst = std::max(1.0, (weapon.burst_min + weapon.burst_max) / 2.0);
    out.rest = std::max(0.0, (weapon.rest_min + weapon.rest_max) / 2.0);
    out.spread_degrees = weapon.spread_high;
    return out;
}
} // namespace

const char* captain_name(CaptainStep step)
{
    switch (step)
    {
    case CaptainStep::none:
        return "none";
    case CaptainStep::due:
        return "due";
    case CaptainStep::done:
        return "done";
    }
    return "";
}

Handle superseded_weapon(const std::vector<Handle>& slots, std::size_t heavy_slot, Handle held, Handle given,
                         bool heavy)
{
    Handle first = kNoHandle;
    for (std::size_t at = 0; at < slots.size(); ++at)
    {
        if (slots[at] == kNoHandle || (at == heavy_slot) != heavy)
            continue;
        if (slots[at] == held)
            return held == given ? kNoHandle : held;
        if (first == kNoHandle)
            first = slots[at];
    }
    // He holds one of the other kind or none. What he carries besides the new weapon was given to him on purpose.
    return given == kNoHandle ? first : kNoHandle;
}

const char* leg_name(LegState state)
{
    switch (state)
    {
    case LegState::waiting:
        return "waiting";
    case LegState::moving:
        return "moving";
    case LegState::arrived:
        return "arrived";
    case LegState::failed:
        return "failed";
    default:
        return "none";
    }
}

const char* clip_use_name(ClipUse use)
{
    switch (use)
    {
    case ClipUse::lowered:
        return "lowered";
    case ClipUse::salute:
        return "salute";
    case ClipUse::guard_post:
        return "guard_post";
    default:
        return "relaxed_walk";
    }
}

bool clip_use(std::string_view name, ClipUse& out)
{
    for (const ClipUse use : {ClipUse::lowered, ClipUse::salute, ClipUse::guard_post, ClipUse::relaxed_walk})
        if (name == clip_use_name(use))
        {
            out = use;
            return true;
        }
    return false;
}

const char* lowering_name(WeaponLowering::Phase phase)
{
    switch (phase)
    {
    case WeaponLowering::Phase::low:
        return "low";
    case WeaponLowering::Phase::raising:
        return "raising";
    default:
        return "up";
    }
}

const char* turn_name(CornerTurn::Phase phase)
{
    switch (phase)
    {
    case CornerTurn::Phase::stopping:
        return "stopping";
    case CornerTurn::Phase::starting:
        return "starting";
    default:
        return "walking";
    }
}

ActuationCore::ActuationCore(EngineHands& hands, Kernel& kernel) : hands_(hands), kernel_(kernel)
{
}

void ActuationCore::set_fire(const FireSettings& fire, const AimSettings& aim, const EnvelopeSettings& envelope)
{
    fire_ = fire;
    aim_ = aim;
    envelope_ = envelope;
}

void ActuationCore::set_clips(ClipSettings clips)
{
    // The tables point into the settings, so nothing may keep a clip of the old ones.
    for (auto& [npc, row] : soldiers_)
    {
        if (row.pose)
            hands_.pose(npc, nullptr, row.pose_moves);
        row.pose = nullptr;
        row.turn = CornerTurn();
    }
    models_.clear();
    clips_ = std::move(clips);
}

void ActuationCore::set_captain(CaptainRecord captain)
{
    captain_ = std::move(captain);
}

void ActuationCore::set_settings(const ActuationSettings& settings)
{
    settings_ = settings;
    // Which bones make a clip one of the body stands in them.
    facts_.clear();
}

bool ActuationCore::change(const std::string& file, std::string_view pointer, const Value& value,
                           std::string& error) const
{
    if (change_)
        return change_(file, pointer, value, error);
    error = "settings cannot be changed here";
    return false;
}

bool ActuationCore::refuse(std::string reason) const
{
    why_ = std::move(reason);
    if (kernel_.tracing())
    {
        Event row;
        row.kind = "trace.refused";
        row.source = asked_;
        kernel_.trace(row.set("topic", "order").set("reason", std::string_view(why_)));
    }
    return false;
}

void ActuationCore::tell(std::string_view kind, Handle npc, std::string_view reason, Handle subject,
                         const Vec3* where) const
{
    Event event;
    event.kind = std::string(kind);
    event.time = now_;
    event.source = npc;
    event.subject = subject;
    if (!reason.empty())
        event.set("reason", reason);
    if (where)
        event.at(*where);
    kernel_.publish(std::move(event));
}

SoldierHands* ActuationCore::find(Handle npc) const
{
    asked_ = npc;
    const auto at = soldiers_.find(npc);
    if (at != soldiers_.end() && present(npc, at->second))
        return const_cast<SoldierHands*>(&at->second);
    refuse("the NPC is gone, has not decided yet, or has no weapon and behavior that can be steered");
    return nullptr;
}

const SoldierHands* ActuationCore::soldier(Handle npc) const
{
    return find(npc);
}

SoldierHands* ActuationCore::soldier(Handle npc)
{
    return find(npc);
}

std::vector<Handle> ActuationCore::all() const
{
    std::vector<Handle> out;
    for (const auto& entry : soldiers_)
        out.push_back(entry.first);
    return out;
}

bool ActuationCore::see(Handle npc)
{
    if (soldiers_.find(npc) != soldiers_.end())
        return true;
    if ((!hands_.manages(npc) && !hands_.bears_arms(npc)) || own_behavior(npc))
        return false;
    soldiers_.emplace(npc, SoldierHands());
    tell("actuation.managed", npc, {});
    return true;
}

void ActuationCore::forget(Handle npc)
{
    if (SoldierHands* const row = find(npc))
        throw_fails(npc, *row, "he is gone");
    soldiers_.erase(npc);
    guests_.erase(npc);
    aimed_.erase(npc);
    salutes_.forget(npc);
}

void ActuationCore::clear()
{
    soldiers_.clear();
    aimed_.clear();
    models_.clear();
    facts_.clear();
    guests_.clear();
    withheld_.clear();
    ticked_ = -1;
    tick_ = 0;
    salutes_.clear();
    gestures_missed_ = 0;
}

const ModelClips* ActuationCore::table(Handle npc) const
{
    // The measured clips are the soldiers'. The model of a Spectre carries them as well.
    if (lacks(npc).has(Mechanic::chosen_clip))
        return nullptr;
    const std::string model = hands_.model(npc);
    if (model.empty())
        return nullptr;
    auto at = models_.find(model);
    if (at == models_.end())
    {
        std::vector<ModelSequence> sequences;
        hands_.sequences(npc, clips_, sequences);
        at = models_.emplace(model, ModelClips()).first;
        at->second.build(clips_, sequences);
        Event event;
        event.kind = "actuation.capabilities";
        event.time = now_;
        event.source = npc;
        event.set("model", model);
        event.set("clips", static_cast<double>(at->second.size()));
        event.set("refused", static_cast<double>(at->second.refused().size()));
        kernel_.publish(std::move(event));
    }
    return &at->second;
}

const ModelClips* ActuationCore::clips(Handle npc) const
{
    return find(npc) ? table(npc) : nullptr;
}

std::string ActuationCore::known_ai_settings(std::string_view names) const
{
    std::istringstream words{std::string(names)};
    std::string name, known;
    while (words >> name)
        if (hands_.has_ai_settings(name))
            known += (known.empty() ? "" : " ") + name;
    return known;
}

bool ActuationCore::ai_types(std::vector<AiType>& out) const
{
    out.clear();
    if (!hands_.ai_types(out))
        return refuse_with("this game build does not tell its AI settings");
    std::sort(out.begin(), out.end(), [](const AiType& a, const AiType& b) { return a.name < b.name; });
    return true;
}

bool ActuationCore::sequence_name(Handle entity, std::string_view wanted, std::string& out) const
{
    SequenceSearch search(wanted);
    if (!hands_.each_sequence(entity, [&](int, const char* name) { return search.offer(name); }))
        return refuse("there is no animated entity");
    out = search.found();
    return true;
}

const FireRate* ActuationCore::rate(const SoldierHands& row) const
{
    const auto at = fire_.rates.find(row.rate);
    return at == fire_.rates.end() ? nullptr : &at->second;
}

// ---- each tick

void ActuationCore::tick(double now)
{
    now_ = now;
    tick_ = ticked_ >= 0 ? std::max(0.0, now - ticked_) : 0;
    ticked_ = now;
    for (auto at = aimed_.begin(); at != aimed_.end();)
    {
        std::vector<AimedShot>& shots = at->second;
        shots.erase(std::remove_if(shots.begin(), shots.end(),
                                   [&](const AimedShot& shot) { return shot.until <= now || shot.at > now; }),
                    shots.end());
        at = shots.empty() ? aimed_.erase(at) : std::next(at);
    }
    for (auto& [npc, row] : soldiers_)
    {
        BodyFacts facts;
        if (!hands_.body(npc, facts))
        {
            throw_fails(npc, row, "he is gone");
            continue;
        }
        if (!facts.alive)
        {
            throw_fails(npc, row, "he is gone");
            tell_death(npc, row, facts);
            continue;
        }
        if (settings_.ended_clips_fade)
            hands_.follow_ended_clip(npc);
        if (now < row.hurries_until)
            hands_.hurry_fades(npc, settings_.reaction_blend_s);
        if (row.downed || row.dies || !hands_.manages(npc))
        {
            // Out of the fight. Without a weapon there is only his body to steer.
            throw_fails(npc, row, "he is out of the fight");
            if (present(npc, row))
            {
                if (!row.downed && !row.dies)
                {
                    step_leg(npc, row, facts, now);
                    step_look(npc, row, facts, now);
                }
                step_clip(npc, row, now);
                // Also when the game or a script ended it.
                if (row.downed)
                    step_down(npc, row, now);
                step_layers(npc, row, now);
                step_face(npc, row, now);
            }
            continue;
        }
        step_throw(npc, row, facts);
        step_captain(npc, row);
        step_leg(npc, row, facts, now);
        step_fight(npc, row, facts);
        step_part(row, facts, now);
        step_lane(npc, row, facts, now, false);
        step_fire(npc, row, facts, now);
        step_clip(npc, row, now);
        step_layers(npc, row, now);
        step_face(npc, row, now);
        step_gesture(npc, row, now);
        step_salute(npc, row, facts, now);
        step_turn(npc, row, now);
        step_look(npc, row, facts, now);
        step_pose(npc, row, facts);
    }
    for (auto at = guests_.begin(); at != guests_.end();)
    {
        BodyFacts facts;
        if (hands_.body(at->first, facts) && facts.alive)
            step_clip(at->first, at->second, now);
        else
            at->second.clip.clear();
        at = at->second.clip.empty() ? guests_.erase(at) : std::next(at);
    }
}

void ActuationCore::set_leg(Handle npc, SoldierHands& row, LegState state)
{
    if (row.leg_state == state)
        return;
    row.leg_state = state;
    if (state != LegState::waiting && state != LegState::moving)
        hands_.leg_over(npc);
    tell("actuation.leg", npc, leg_name(state), kNoHandle, &row.leg.point);
}

bool ActuationCore::at_leg_end(const LegRequest& leg, const BodyFacts& facts) const
{
    return leg.arrive_radius > 0 && distance_2d(facts.origin, leg.point) <= leg.arrive_radius &&
           std::abs(facts.origin.z - leg.point.z) <= settings_.arrive_height;
}

bool ActuationCore::goal_of_another(const SoldierHands& row, const LegFacts& game) const
{
    const bool same = row.goal_ours && game.point.x == row.goal.x && game.point.y == row.goal.y &&
                      game.point.z == row.goal.z;
    return game.has_goal && !same;
}

bool ActuationCore::start_own_leg(Handle npc, SoldierHands& row, const LegRequest& leg)
{
    if (!hands_.start_leg(npc, leg))
        return false;
    // The game moves a point onto its navigation mesh, so what it kept is read back.
    LegFacts game;
    row.goal_ours = hands_.leg_facts(npc, game) && game.has_goal;
    row.goal = game.point;
    return true;
}

bool ActuationCore::end_own_leg(Handle npc, SoldierHands& row)
{
    // The goal a script or the game put there since then is theirs and stays.
    LegFacts game;
    const bool theirs = hands_.leg_facts(npc, game) && goal_of_another(row, game);
    row.goal_ours = false;
    return theirs || hands_.end_leg(npc);
}

void ActuationCore::step_leg(Handle npc, SoldierHands& row, const BodyFacts& facts, double now)
{
    if (row.leg_state != LegState::waiting && row.leg_state != LegState::moving)
        return;
    LegFacts game;
    const bool told = hands_.leg_facts(npc, game);
    if (told && goal_of_another(row, game))
    {
        // A script or the game sent him somewhere else meanwhile. That order is carried out, the leg is over.
        row.goal_ours = false;
        set_leg(npc, row, LegState::none);
        tell("actuation.ordered", npc, "the game's goal is not the one of his leg any more", kNoHandle, &game.point);
        return;
    }
    if (at_leg_end(row.leg, facts) || (told && game.arrived))
    {
        set_leg(npc, row, LegState::arrived);
        return;
    }
    // A throw keeps him where he is and is not a leg that fails. A clip that stands still is no throw any more, so
    // the clock runs then and the leg gets him out of it.
    const bool throws = facts.throwing && facts.cycle != row.throw_cycle;
    row.throw_cycle = facts.cycle;
    if (facts.moving || facts.traversing || facts.scripted || throws)
    {
        row.leg_moved = now;
        if (facts.moving)
            set_leg(npc, row, LegState::moving);
        return;
    }
    const double still = now - row.leg_moved;
    if (still >= settings_.leg_give_up_s)
    {
        end_own_leg(npc, row);
        set_leg(npc, row, LegState::failed);
    }
    else if (still >= settings_.leg_retry_s && !row.leg_again && row.schedule.empty())
    {
        // The game's own choice went another way. The leg is set again and the schedule for it named outright.
        row.leg_again = true;
        const std::string& fallback =
            facts.state == combat_ ? settings_.leg_fallback_combat : settings_.leg_fallback;
        LegRequest again = row.leg;
        again.urgent = true;
        if (start_own_leg(npc, row, again) && hands_.knows_schedule(fallback))
        {
            row.schedule = fallback;
            hands_.reselect(npc);
        }
    }
}

// The game lets a soldier face his enemy and fire while he moves only within 1 distance for his kind of NPC, and
// never at a sprint. A leg away from the enemy is a sprint, so he turns his back. Here the leg is judged by the
// man's own weapon instead; the hands lift the game's rule for him while it holds.
void ActuationCore::step_fight(Handle npc, SoldierHands& row, const BodyFacts& facts)
{
    const FightingLegSettings& rule = settings_.fighting;
    const bool on_leg = row.leg_state == LegState::waiting || row.leg_state == LegState::moving;
    double within = 0;
    WeaponFacts held;
    if (on_leg && row.leg.face != LegFace::path && facts.enemy != kNoHandle && hands_.can_fight_moving(npc) &&
        hands_.weapon(npc, held))
    {
        const double reach = held.engage_max > 0 ? held.engage_max : held.range;
        within = reach * (row.leg.face == LegFace::enemy ? rule.asked_share : rule.range_share);
    }
    double distance = 0;
    const bool fights = within > 0 && hands_.enemy_distance(npc, distance) && distance <= within;
    row.leg_fight_within = fights ? within : 0;
    if (fights)
        hands_.keep_running(npc);
    if (fights == row.leg_fights)
        return;
    row.leg_fights = fights;
    tell("actuation.fighting_leg", npc, fights ? "on" : "off", facts.enemy, &row.leg.point);
}

bool ActuationCore::fighting_leg(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->leg_fights;
}

double ActuationCore::fight_within(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row ? row->leg_fight_within : 0;
}

bool ActuationCore::idles_alert(Handle npc, bool has_enemy) const
{
    return settings_.alert_idle && has_enemy && find(npc);
}

bool ActuationCore::starts_plain(Handle npc, const Vec3& from, double yaw, const Vec3& enemy, double cosine) const
{
    if (!settings_.fighting.turning_start || !fighting_leg(npc))
        return false;
    const double x = enemy.x - from.x, y = enemy.y - from.y, far = std::hypot(x, y);
    const double angle = yaw / kDegrees;
    return far > 0 && (x * std::cos(angle) + y * std::sin(angle)) / far < cosine;
}

bool ActuationCore::takes_way_clip(Handle npc, bool one_way, bool blends)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return true;
    const bool blend = settings_.way_clips.on && !row->way_clips_own && one_way && blends;
    if (blend != row->way_clip_blends)
    {
        row->way_clip_blends = blend;
        tell("actuation.way_clip", npc, blend ? "blend" : "game");
    }
    return !blend;
}

bool ActuationCore::set_way_clips(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    row->way_clips_own = !on;
    return true;
}

void ActuationCore::start_tried(Handle npc, bool started, bool plain)
{
    const SoldierHands* const row = find(npc);
    if (row)
        tell("actuation.move_start", npc, !started ? "none" : plain ? "turning" : "clip", kNoHandle, &row->leg.point);
}

// ---- what the model and the game's scripts can do

bool ActuationCore::give_weapon(Handle npc, std::string_view weapon, std::string& error)
{
    if (find(npc))
        return hands_.give_weapon(npc, std::string(weapon), error);
    error = "he is not managed";
    return false;
}

bool ActuationCore::wear_model(Handle npc, std::string_view from, const std::string& to, std::string& error)
{
    SoldierHands* const row = find(npc);
    if (!row)
    {
        error = "he is not managed";
        return false;
    }
    const std::string has = hands_.model(npc);
    if (has == to)
        return true;
    if (has.find(from) == std::string::npos)
    {
        error = "his model is " + has;
        return false;
    }
    if (!hands_.fits(npc, to, error) || !hands_.set_model(npc, to, error))
        return false;
    drop_pose(*row, npc);
    return true;
}

// They are clips of the model he had. The next step chooses among those of the new one.
void ActuationCore::drop_pose(SoldierHands& row, Handle npc)
{
    if (row.pose)
        hands_.pose(npc, nullptr, row.pose_moves);
    row.pose = nullptr;
    row.turn = CornerTurn();
}

bool ActuationCore::give_model(Handle npc, const std::string& model, bool own)
{
    std::string error;
    if (!model.empty() && hands_.model(npc) == model)
        return true;
    if ((!own && !hands_.fits(npc, model, error)) || !hands_.set_model(npc, model, error))
        return refuse(std::move(error));
    // An NPC nobody steers, a drone for one, has no clips here that would have to go with its old model.
    if (SoldierHands* const row = find(npc))
        drop_pose(*row, npc);
    return true;
}

bool ActuationCore::fits(Handle npc, const std::string& model) const
{
    std::string error;
    return hands_.fits(npc, model, error) || refuse(std::move(error));
}

bool ActuationCore::has_activity(Handle npc, std::string_view activity) const
{
    ModelSequence found;
    return hands_.signal_clip(npc, activity, found) && soldiers_clips(npc, activity);
}

double ActuationCore::sequence_seconds(Handle npc, std::string_view sequence) const
{
    return until_next(npc, sequence, hands_.clip_seconds(npc, sequence));
}

bool ActuationCore::has_sequence(Handle npc, std::string_view sequence) const
{
    return hands_.clip_seconds(npc, sequence) > 0;
}

int ActuationCore::clip_number(Handle npc, std::string_view sequence) const
{
    return hands_.clip_number(npc, sequence);
}

bool ActuationCore::play_activity(Handle npc, std::string_view activity, double& seconds, std::string_view action)
{
    if (!find(npc))
        return refuse("he is not managed");
    if (!soldiers_clips(npc, activity))
        return refuse("a machine gets no clip of the soldiers");
    ModelSequence found;
    if (!hands_.signal_clip(npc, activity, found))
        return refuse("his model has no clip for the activity");
    std::string error;
    ClipPart part{npc, found.name};
    part.action = action;
    if (!start_clip(part, nullptr, nullptr, true, error))
        return refuse(std::move(error));
    seconds = found.seconds;
    return true;
}

bool ActuationCore::allow_synced_melee(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->melee_pairs == on)
        return true;
    if (!hands_.script_job(settings_.jobs.synced_melee, npc, kNoHandle, nullptr, on ? 1 : 0))
        return refuse("the loaded scripts cannot switch the two-man melee");
    row->melee_pairs = on;
    return true;
}

void ActuationCore::note_hit(Handle npc, const HitFacts& hit)
{
    if (SoldierHands* const row = find(npc))
    {
        row->hit = hit;
        row->was_hit = true;
        Event event;
        event.kind = "actuation.hit";
        event.time = hit.at;
        event.source = npc;
        event.subject = hit.attacker;
        event.priority = 1;
        event.set("group", static_cast<double>(hit.group));
        event.set("kind", static_cast<double>(hit.kind));
        event.set("damage", hit.damage);
        kernel_.publish(std::move(event));
    }
}

bool ActuationCore::last_hit(Handle npc, HitFacts& out) const
{
    const SoldierHands* const row = find(npc);
    if (!row || !row->was_hit)
        return false;
    out = row->hit;
    return true;
}

bool ActuationCore::stand_down(Handle npc, bool on, std::string& error)
{
    SoldierHands* const row = find(npc);
    if (!row)
    {
        error = "he is not managed";
        return false;
    }
    if (row->stood_down == on)
        return true;
    if (on && lacks(npc).has(Mechanic::surrender))
    {
        error = "a machine does not give itself up";
        return false;
    }
    if (!hands_.script_job(settings_.jobs.stand_down, npc, kNoHandle, nullptr, on ? 1 : 0))
    {
        error = "the loaded scripts cannot take or give back his weapon";
        return false;
    }
    row->stood_down = on;
    row->weapon_down = false;
    if (on && row->leg_state != LegState::none && hands_.end_leg(npc))
        set_leg(npc, *row, LegState::none);
    hands_.allow_shoot(npc, !on && !row->downed);
    tell(on ? "soldier.surrendered" : "soldier.rearmed", npc, {}, kNoHandle, nullptr);
    return true;
}

bool ActuationCore::stood_down(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->stood_down;
}

bool ActuationCore::led(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && (row->led || hands_.follows_player(npc) || ordered(npc));
}

bool ActuationCore::ordered(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    LegFacts game;
    return row && hands_.leg_facts(npc, game) && !game.arrived && goal_of_another(*row, game);
}

bool ActuationCore::set_led(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (on && !row->led && row->leg_state != LegState::none)
        stop_leg(npc); // the way his squad sent him
    row->led = on;
    return true;
}

bool ActuationCore::ride(Handle npc, const RideRequest& ride, std::string& error)
{
    SoldierHands* const row = find(npc);
    const char* const why = !row              ? "he is not managed"
                            : row->riding     ? "he is on a line already"
                            : row->stood_down ? "he has surrendered"
                                              : nullptr;
    if (why)
    {
        error = why;
        return false;
    }
    if (!hands_.script_job(ride.rope ? settings_.jobs.rappel : settings_.jobs.ride, npc, ride.line, &ride.off, ride.fire ? 1 : 0))
    {
        error = "the loaded scripts or his model cannot ride this line";
        return false;
    }
    row->riding = true;
    row->ride_line = ride.line;
    tell("soldier.ride_started", npc, {}, ride.line, &ride.off);
    return true;
}

bool ActuationCore::riding(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->riding;
}

void ActuationCore::ride_ended(Handle npc, std::string_view how)
{
    SoldierHands* const row = find(npc);
    if (!row || !row->riding)
        return;
    row->riding = false;
    // The game ran him to the line as it runs him along a leg. Else he would go back there.
    hands_.end_leg(npc);
    tell("soldier.ride_ended", npc, how, row->ride_line, nullptr);
    row->ride_line = kNoHandle;
}

void ActuationCore::step_lane(Handle npc, SoldierHands& row, const BodyFacts& facts, double now, bool always)
{
    if (!always && now < row.lane_next)
        return;
    row.lane_next = now + settings_.lane_step_s;
    BodyFacts enemy;
    const bool fires = row.last_shot >= 0 && now - row.last_shot <= settings_.lane_active_s;
    const bool target = facts.enemy != kNoHandle && hands_.body(facts.enemy, enemy);
    row.line_active = target && (always || fires || facts.state == combat_);
    LaneHit hit;
    if (row.line_active)
    {
        WeaponFacts weapon_facts;
        hands_.weapon(npc, weapon_facts);
        row.line.from = facts.eye;
        aim_point(row, facts.enemy, enemy, row.line.to);
        row.line.spread_degrees = std::max(weapon_facts.spread_low, weapon_facts.spread_high);
        std::vector<LaneBody> friends;
        hands_.friends(npc, friends);
        hit = test_lane(row.line, friends, npc, fire_.lane);
    }
    if (hit.blocked != row.lane.blocked || hit.who != row.lane.who)
    {
        row.lane_since = now;
        tell("actuation.lane", npc, hit.blocked ? "blocked" : "clear", hit.who);
    }
    row.lane = hit;
    double clear = 0;
    if (row.line_active && !always && kernel_.wanted("aim.ray") &&
        hands_.free_length(row.line.from, row.line.to, clear))
    {
        Event event;
        event.kind = "aim.ray";
        event.time = now;
        event.source = npc;
        event.subject = facts.enemy;
        event.at(row.line.from);
        event.set("npc", static_cast<double>(npc));
        event.set("free_length", clear);
        event.set("target_distance", distance(row.line.from, row.line.to));
        kernel_.publish(std::move(event));
    }
}

bool ActuationCore::aim_point(const SoldierHands& row, Handle target, const BodyFacts& enemy, Vec3& out) const
{
    if (row.has_place && now_ < row.place.until)
    {
        out = row.place.point;
        return true;
    }
    const bool known = target != kNoHandle && row.part_of == target;
    out = known ? enemy.origin + row.part : enemy.eye;
    return known;
}

// What the game does for a soldier whose line of fire a squadmate stands in: he cannot attack, he is told why, and
// goes to a place he can shoot from. The game itself tests that only for some kinds of NPC and for the squad alone.
void ActuationCore::leave_lane(Handle npc, SoldierHands& row)
{
    if (!row.line_active || !row.lane.blocked || row.lane.in_seconds > 0 || row.finds_lane || row.led || row.riding ||
        row.leg_state == LegState::waiting || row.leg_state == LegState::moving ||
        !hands_.swap_condition(npc, settings_.can_shoot_condition, settings_.friend_in_way_condition) ||
        row.lane_left == row.lane_since)
        return;
    row.lane_left = row.lane_since;
    // The place his last leg led to would call him back.
    if (row.leg_state == LegState::arrived && end_own_leg(npc, row))
        set_leg(npc, row, LegState::none);
    tell("actuation.leaves_lane", npc, {}, row.lane.who);
}

void ActuationCore::step_part(SoldierHands& row, const BodyFacts& facts, double now)
{
    if (facts.enemy == kNoHandle)
    {
        row.part_of = kNoHandle;
        row.part_next = now;
        return;
    }
    if (now < row.part_next && (row.part_of == kNoHandle || row.part_of == facts.enemy))
        return;
    row.part_next = now + settings_.part_every_s;
    BodyFacts enemy;
    Vec3 point;
    double share = 0;
    const bool hittable =
        hands_.body(facts.enemy, enemy) && hands_.visible_part(facts.eye, facts.enemy, point, share);
    row.part_of = hittable ? facts.enemy : kNoHandle;
    row.part_share = hittable ? share : 0;
    if (hittable)
        row.part = point - enemy.origin;
}

void ActuationCore::step_look(Handle npc, SoldierHands& row, const BodyFacts& facts, double now)
{
    if (now >= row.look_until)
        return;
    if (!row.look_told)
    {
        row.look_told = true;
        hands_.look(npc, row.look, row.look_until - now);
    }
    if (!row.look_turns || facts.enemy != kNoHandle || facts.moving || facts.traversing || facts.scripted ||
        facts.throwing || !row.clip.empty() || !row.schedule.empty())
        return;
    if (row.turned_at >= 0 && now - row.turned_at < settings_.turn_retry_s)
        return;
    const AimError off = error_between(row.look - facts.eye, facts.aim);
    if (std::abs(off.yaw) <= settings_.turn_degrees || !hands_.knows_schedule(settings_.turn_schedule))
        return;
    row.turned_at = now;
    if (!hands_.turn_to(npc, row.look))
        return;
    row.schedule = settings_.turn_schedule;
    if (hands_.reselect(npc))
        tell("actuation.turned", npc, {}, kNoHandle, &row.look);
    else
        row.schedule.clear();
}

void ActuationCore::step_fire(Handle npc, SoldierHands& row, const BodyFacts& facts, double now)
{
    ShotState shot;
    if (!hands_.shots(npc, shot))
        return;

    WeaponLowering::Input input;
    input.now = now;
    input.blocked = row.lane.blocked || row.told_low;
    input.shots_left = shot.shots_left;
    input.resting = shot.resting;
    const WeaponLowering::Phase before = row.lowering.phase();
    const WeaponLowering::Output lowering = row.lowering.step(input, fire_.lowering);
    if (row.lowering.phase() != before)
        tell("actuation.lowered", npc, lowering_name(row.lowering.phase()), row.lane.who);
    if (lowering.restore_shots > 0)
        hands_.continue_burst(npc, lowering.restore_shots);

    BodyFacts enemy;
    Vec3 goal;
    const bool target = facts.enemy != kNoHandle && hands_.body(facts.enemy, enemy);
    if (target)
    {
        const bool reacted = row.aim.reacted();
        aim_point(row, facts.enemy, enemy, goal);
        row.aim.step(now, facts.enemy, normalized(goal - facts.eye), facts.aim, row.stress,
                     kernel_.stream("actuation.aim", npc), aim_,
                     AimSkill{row.skill.reaction_scale, row.skill.reaction_floor_s});
        if (row.aim.reacted() && !reacted)
        {
            Event event;
            event.kind = "actuation.reacted";
            event.time = now;
            event.source = npc;
            event.subject = facts.enemy;
            event.set("seconds", now - row.aim.started());
            kernel_.publish(std::move(event));
        }
    }

    FireHold hold = row.hold;
    const FireRate* const how = rate(row);
    if (row.hold.ceased || (how && how->holds))
        hold.pause_until = std::max(hold.pause_until, now + fire_.pause_ahead_s);
    const bool held = std::max(hold.pause_until, hold.bullets_until) > now;
    std::string_view gate = row.hold.ceased         ? "cease fire"
                            : how && how->holds     ? "no turn in the squad's fire"
                            : row.lane.blocked      ? "friend"
                            : input.blocked         ? "lowered"
                            : held                  ? "held"
                            : shot.resting          ? "rest between bursts"
                                                    : "";
    // Only the first shot of a burst waits. A burst that runs is not cut for a better aim.
    if (settings_.aim_model && target && how && how->precision_bias > 0 &&
        (shot.resting || shot.shots_left <= 0 || shot.next_shot > now))
    {
        WeaponFacts weapon_facts;
        const bool known = hands_.weapon(npc, weapon_facts);
        const double chance = known ? hit_chance(row.aim.error().size(), weapon_facts.spread_high,
                                                 distance(facts.eye, goal), aim_.target_radius)
                                    : 1;
        if (!row.aim.reacted() || !shot_ready(chance, now, row.aim.reacts_at(), aim_))
        {
            hold.pause_until = std::max(hold.pause_until, now + settings_.lane_step_s);
            if (gate.empty())
                gate = row.aim.reacted() ? "takes aim" : "has not reacted";
        }
    }
    if (gate != row.gate && kernel_.wanted("actuation.gate"))
    {
        row.gate = gate;
        Event event;
        event.kind = "actuation.gate";
        event.time = now;
        event.source = npc;
        event.set("reason", gate);
        kernel_.publish(std::move(event));
    }
    const double next = paused_next_shot(hold, now, shot.next_shot, fire_.pause_ahead_s);
    if (next > shot.next_shot)
        hands_.set_next_shot(npc, next);
    // The game waits between 2 bursts and faces the enemy then. A shot that is only late means to it that he can
    // attack: the attack ends at once and is chosen again, as often as the game lets him choose in 1 decision.
    if (held && !shot.resting && next > now)
        hands_.end_burst(npc);
}

void ActuationCore::step_pose(Handle npc, SoldierHands& row, const BodyFacts& facts)
{
    if (row.guard && (!hands_.relaxed(npc) || hands_.threatened(npc)))
    {
        // The first suspicion ends it.
        row.guard = false;
        tell("actuation.guard_post", npc, "ended");
    }
    ClipWish wish;
    // Only an order shows the weapon low. For a friend in the line of fire he holds his fire and the game goes on
    // choosing his clips: that lasts a moment, and 2 more changes of pose in it are what looks sudden.
    if (row.told_low && row.lowering.phase() == WeaponLowering::Phase::low)
        wish.use = "lowered";
    else if (row.guard && !facts.moving)
        wish.use = "guard_post";
    wish.crouched = facts.stance == Stance::crouched;
    wish.speed = facts.moving ? length(facts.velocity) : 0;
    const ModelClip* clip = nullptr;
    if (!wish.use.empty() && !facts.traversing && !facts.scripted)
        if (const ModelClips* const known = table(npc))
            clip = known->choose(wish, clips_);
    if (clip == row.pose && (!clip || facts.moving == row.pose_moves))
        return;
    if (row.pose && facts.moving != row.pose_moves)
        hands_.pose(npc, nullptr, row.pose_moves);
    if (hands_.pose(npc, clip, clip ? facts.moving : row.pose_moves))
    {
        row.pose = clip;
        row.pose_moves = facts.moving;
        Event event;
        event.kind = "actuation.pose";
        event.time = now_;
        event.source = npc;
        event.set("clip", clip ? std::string_view(clip->name) : std::string_view());
        kernel_.publish(std::move(event));
    }
}

void ActuationCore::step_clip(Handle npc, SoldierHands& row, double now)
{
    if (row.clip.empty())
        return;
    // A downed man goes from clip to clip, and whoever plays them comes with the next one at the very end. Only what
    // would kill him is ended a tick before.
    const bool early = row.downed ? row.clip_deadly : row.clip_cut;
    const bool ends = (early ? now + tick_ : now) >= row.clip_until;
    bool startled = false;
    if (row.clip_rule == ClipRule::danger)
        startled = hands_.endangered(npc);
    else if (row.clip_rule == ClipRule::suspicion)
        startled = !hands_.relaxed(npc) || hands_.threatened(npc);
    if ((!ends && !startled) || (!startled && repeat_clip(npc, row, now)))
        return;
    if (row.dies)
    {
        // The clip runs on until he is dead, so that he does not get up in between.
        row.clip.clear();
        let_die(npc, row, true);
        return;
    }
    if (row.downed)
    {
        // The clip stays until the next one takes its place, else the game would have him stand up in between.
        row.clip.clear();
        return;
    }
    hands_.stop_clip(npc);
    row.clip.clear();
    release_kill(npc, row);
    tell("actuation.clip", npc, startled ? "startled" : "ended");
}

void ActuationCore::step_salute(Handle npc, SoldierHands& row, const BodyFacts& facts, double now)
{
    if (!hands_.relaxed(npc) || !hands_.signals(npc))
    {
        row.salute_to = kNoHandle;
        return;
    }
    std::vector<Handle> players;
    hands_.players(players);
    Handle nearest = kNoHandle;
    SaluteFacts seen;
    seen.distance = settings_.salute.distance;
    const double facing = std::atan2(facts.aim.y, facts.aim.x) * kDegrees;
    for (const Handle player : players)
    {
        BodyFacts at;
        if (!hands_.body(player, at) || !at.alive || at.team != facts.team)
            continue;
        const double away = distance(at.origin, facts.origin);
        if (away > seen.distance)
            continue;
        nearest = player;
        seen.distance = away;
        seen.same_team = true;
        const double to = std::atan2(at.origin.y - facts.origin.y, at.origin.x - facts.origin.x) * kDegrees;
        seen.off_facing = std::remainder(to - facing, 360.0);
    }
    if (nearest != kNoHandle)
    {
        seen.relaxed = true;
        seen.signals = true;
        seen.threatened = hands_.threatened(npc);
        const ModelClips* const known = table(npc);
        seen.has_clip = known && known->can("salute");
    }
    if (salutes_.step(now, npc, hands_.squad(npc), nearest, may_salute(seen, settings_.salute),
                      kernel_.stream("actuation.salute", npc), settings_.salute))
    {
        row.salute_to = nearest;
        hands_.think_at(npc, now);
    }
}

void ActuationCore::step_turn(Handle npc, SoldierHands& row, double now)
{
    if (!settings_.patrol_turns ||
        (row.turn.phase() == CornerTurn::Phase::walking &&
         !outranked(settings_.priorities, action_of(npc, row), kTurnAction).empty()))
        return;
    const bool relaxed = hands_.relaxed(npc) && !hands_.threatened(npc);
    if (!relaxed && row.turn.phase() == CornerTurn::Phase::walking)
        return;
    CornerTurn::Input input;
    const bool on_route = hands_.corner(npc, input);
    if (!on_route && row.turn.phase() == CornerTurn::Phase::walking)
        return;
    const ModelClips* const known = table(npc);
    if (!known)
        return;
    input.now = now;
    input.relaxed = relaxed;
    input.playing = hands_.clip_runs(npc);
    const CornerTurn::Phase before = row.turn.phase();
    const CornerTurn::Output out = row.turn.step(input, *known, clips_);
    if (out.play && !hands_.play_clip(npc, *out.play, &out.yaw))
        row.turn = CornerTurn();
    if (out.stop)
        hands_.stop_clip(npc);
    if (row.turn.phase() != before)
        tell("actuation.turn", npc, turn_name(row.turn.phase()), input.corner_id, &input.corner);
}

void ActuationCore::decide(Handle npc, double now)
{
    now_ = now;
    // The game looks right after this whether his schedule still stands.
    if (SoldierHands* const row = find(npc))
    {
        if (!hands_.clip_runs(npc))
            row->script_action.clear();
        const std::string_view action = action_of(npc, *row);
        if (kept(settings_.priorities, action.empty() ? std::string_view(row->script_action) : action))
            hands_.keep_clip(npc);
    }
    if (!see(npc))
        return;
    SoldierHands* const row = find(npc);
    if (!row)
        return;
    if (row->salute_to != kNoHandle)
    {
        const Handle player = std::exchange(row->salute_to, kNoHandle);
        if (hands_.relaxed(npc) && !hands_.threatened(npc) && hands_.raise(npc, settings_.salute_condition))
            tell("actuation.salute", npc, {}, player);
    }
    leave_lane(npc, *row);
    for (const std::string& condition : std::exchange(row->conditions, {}))
        if (hands_.raise(npc, condition))
            tell("actuation.condition", npc, condition);
}

std::string ActuationCore::take_schedule(Handle npc)
{
    const auto at = soldiers_.find(npc);
    if (at == soldiers_.end())
        return {};
    // The game throws away what it chose in the scripted state as soon as the clip ends, so the order stays for the
    // first choice after it.
    if (BodyFacts facts; !at->second.schedule.empty() && hands_.body(npc, facts) && facts.scripted)
        return {};
    return std::exchange(at->second.schedule, std::string());
}

FireRanges ActuationCore::shape(Handle npc, const FireRanges& own, int clip_size)
{
    const auto at = soldiers_.find(npc);
    if (at == soldiers_.end())
        return own;
    SoldierHands& row = at->second;
    row.own = own;
    row.shaped = row.has_forced ? row.forced : shape_fire(rate(row), own, clip_size, settings_.long_bursts && watched_);
    if (row.has_forced && !watched_)
        // The rule that no order breaks: no long burst that a friend could not stop.
        row.shaped.burst_max = std::min(row.shaped.burst_max, own.burst_max);
    row.shaped.burst_min = std::min(row.shaped.burst_min, row.shaped.burst_max);
    return row.shaped;
}

double ActuationCore::precision_bias(Handle npc) const
{
    const auto at = soldiers_.find(npc);
    const FireRate* const how = at == soldiers_.end() ? nullptr : rate(at->second);
    return how ? how->precision_bias : 0;
}

bool ActuationCore::bullet(Handle npc, double now)
{
    now_ = now;
    const auto at = soldiers_.find(npc);
    if (at == soldiers_.end())
        return true;
    SoldierHands& row = at->second;
    BodyFacts facts;
    if (hands_.body(npc, facts))
        step_lane(npc, row, facts, now, true);
    const FireRate* const how = rate(row);
    const char* reason = nullptr;
    if (row.lane.blocked)
        reason = "friend";
    else if (row.lowering.phase() != WeaponLowering::Phase::up || row.told_low)
        reason = "lowered";
    else if (row.hold.ceased)
        reason = "cease fire";
    else if (how && how->holds)
        reason = "rate";
    else if (!bullet_allowed(row.hold, now))
        reason = "stopped";
    if (reason)
    {
        ++row.stopped;
        if (kernel_.wanted("actuation.bullet_stopped"))
            tell("actuation.bullet_stopped", npc, reason, row.lane.who);
        return false;
    }
    ++row.bullets;
    if (row.fired_at != facts.enemy || now - row.last_shot > aim_.forget_s)
    {
        row.fired_at = facts.enemy;
        row.fired_since = now;
    }
    row.last_shot = now;
    if (kernel_.wanted("actuation.shot"))
        tell("actuation.shot", npc, {}, facts.enemy);
    return true;
}

double ActuationCore::aimed_damage(Handle target, double window_s) const
{
    double out = 0;
    if (const auto at = aimed_.find(target); at != aimed_.end())
        for (const AimedShot& shot : at->second)
            if (now_ - shot.at < window_s)
                out += shot.damage;
    return out;
}

bool ActuationCore::spend(Handle npc, const FireSkill& skill, Handle target, double full_health, double away)
{
    WeaponFacts weapon_facts;
    if (!hands_.weapon(npc, weapon_facts))
        return true;
    const double damage = damage_at(curve_of(weapon_facts), away);
    const double before = aimed_damage(target, skill.damage_window_s);
    // The first shot always may, else a weapon that takes more at once could never hit.
    if (before > 0 && before + damage > skill.damage_share * full_health)
        return false;
    aimed_[target].push_back({now_, now_ + skill.damage_window_s, damage});
    return true;
}

bool ActuationCore::aim(Handle npc, Handle target, const Vec3& from, const Vec3& perfect, const Vec3& level,
                        double spread_degrees, Vec3& out)
{
    const auto at = soldiers_.find(npc);
    if (!settings_.aim_model || at == soldiers_.end() || target == kNoHandle || at->second.aim.target() != target)
        return false;
    SoldierHands& row = at->second;
    BodyFacts enemy;
    Vec3 goal;
    Vec3 straight = perfect;
    double away = 0;
    double reach = 0; // to the part of him that can be hit, 0: none can
    Vec3 at_him;
    const bool region = row.has_place && now_ < row.place.until && row.place.radius > 0;
    if (hands_.body(target, enemy))
    {
        const bool chosen = aim_point(row, target, enemy, goal);
        if (region)
        {
            // Evenly over the circle, so the whole region is under fire.
            Random& random = kernel_.stream("actuation.region", npc);
            const double turn = random.range(0, 360) / kDegrees;
            const double out_to = row.place.radius * std::sqrt(random.range(0, 1));
            goal.x += static_cast<float>(std::cos(turn) * out_to);
            goal.y += static_cast<float>(std::sin(turn) * out_to);
        }
        away = distance(from, goal);
        if (chosen && away > 0)
            straight = turned(normalized(goal - from), error_between(level, perfect));
        if (row.part_of == target)
        {
            const Vec3 part = enemy.origin + row.part;
            reach = distance(from, part);
            if (reach > 0)
                at_him = turned(normalized(part - from), error_between(level, perfect));
        }
    }
    AimError off = row.aim.error();
    off.yaw /= row.skill.accuracy_scale;
    off.pitch /= row.skill.accuracy_scale;
    const bool opening = row.aim.reacted() && now_ - row.aim.reacts_at() < row.skill.first_shots_s;
    const bool grace = row.skill.unaware && now_ - row.fired_since < row.skill.unseen_grace_s;
    const double kept = (1 - row.skill.miss_add) * (opening ? 1 - aim_.opening_miss : 1) *
                        (grace ? 1 - aim_.unaware_miss : 1);
    Random& chance = kernel_.stream("actuation.miss", npc);
    const auto pass_by = [&](const Vec3& direction, double range) {
        // Beside or over him, never into the ground in front of him.
        const double side = chance.range(0, 180) / kDegrees;
        const double angle =
            std::atan(aim_.target_radius * chance.range(aim_.miss_near, aim_.miss_far) / range) * kDegrees;
        out = turned(direction, {std::cos(side) * angle, std::sin(side) * angle});
        ++row.near_misses;
    };
    if (!region && away > 0 && kept < 1 && !chance.chance(kept))
    {
        pass_by(straight, away);
        return true;
    }
    out = in_cone(turned(straight, off), spread_degrees, kernel_.stream("actuation.cone", npc));
    if (reach > 0 && row.skill.damage_share > 0 && row.skill.damage_window_s > 0)
    {
        const double close = std::cos(std::atan(aim_.target_radius / reach));
        const bool hits = static_cast<double>(dot(normalized(out), normalized(at_him))) >= close;
        if (hits && !spend(npc, row.skill, target, enemy.max_health, reach))
            pass_by(at_him, reach);
    }
    return true;
}

Handle ActuationCore::outgoing(Handle npc) const
{
    const auto at = soldiers_.find(npc);
    return at == soldiers_.end() ? kNoHandle : at->second.turn.outgoing();
}

// ---- the service

bool ActuationCore::manages(Handle npc) const
{
    return find(npc) != nullptr;
}

bool ActuationCore::own_behavior(Handle npc) const
{
    // What the game's own data say of his type, not who he is: a type whose settings cannot be read is taken over.
    for (const std::string& name : settings_.own_behavior_without)
        if (bool on = false; hands_.type_flag(npc, name, on) && !on)
            return true;
    return false;
}

bool ActuationCore::mechanical(Handle npc) const
{
    return hands_.mechanical(npc);
}

Mechanics ActuationCore::lacks(Handle npc) const
{
    return hands_.mechanical(npc) ? settings_.mechanical_lacks : Mechanics();
}

bool ActuationCore::soldiers_clips(Handle npc, std::string_view what) const
{
    if (!lacks(npc).has(Mechanic::chosen_clip))
        return true;
    const std::string model = hands_.model(npc);
    if (withheld_.insert(model + "\n" + std::string(what)).second)
    {
        hands_.report("a machine has no clip of its own for " + std::string(what) +
                      ", the soldiers' clip is not played: " + model);
        Event event;
        event.kind = "actuation.clip_withheld";
        event.time = now_;
        event.source = npc;
        event.set("model", model);
        event.set("clip", std::string(what));
        kernel_.publish(std::move(event));
    }
    return false;
}

bool ActuationCore::unarmed(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && !row->stood_down && !row->weapon_down && !hands_.manages(npc);
}

bool ActuationCore::move_to(Handle npc, const LegRequest& leg)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->downed || row->dies)
        return refuse("he lies on the ground");
    if (ordered(npc))
        return refuse("a script or the game sent him somewhere, he goes there first");
    if (led(npc))
        return refuse("he follows a player");
    BodyFacts facts;
    const bool known = hands_.body(npc, facts);
    if (known && !facts.moving && at_leg_end(leg, facts))
    {
        // He stands there. A leg would only end what he does and the clip of it.
        if (row->leg_state == LegState::waiting || row->leg_state == LegState::moving)
            end_own_leg(npc, *row);
        row->leg = leg;
        row->leg_state = LegState::none;
        set_leg(npc, *row, LegState::arrived);
        return true;
    }
    // The game lets only a heavy hit end a throw. An urgent leg waits for the end of it as well.
    LegRequest sent = leg;
    if (known && facts.throwing)
        sent.urgent = false;
    if (!start_own_leg(npc, *row, sent))
        return refuse("the game did not take the point");
    row->leg = leg;
    row->leg_state = LegState::none;
    row->leg_ordered = row->leg_moved = now_;
    row->leg_again = false;
    // The game interrupts what he does by itself when the point is a new one. A 2nd interrupt from here came a decision
    // later and cut the clip he had just begun.
    set_leg(npc, *row, LegState::waiting);
    return true;
}

bool ActuationCore::stop_leg(Handle npc)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    // Where he goes now is an order of whoever leads him.
    if (!row->led && !end_own_leg(npc, *row))
        return refuse("the game did not end the leg");
    set_leg(npc, *row, LegState::none);
    return true;
}

LegState ActuationCore::leg(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row ? row->leg_state : LegState::none;
}

bool ActuationCore::reselect(Handle npc)
{
    if (!find(npc))
        return false;
    if (!hands_.reselect(npc))
        return refuse("the game does not interrupt him now");
    tell("actuation.reselect", npc, {});
    return true;
}

bool ActuationCore::choose_schedule(Handle npc, std::string_view schedule)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!schedule.empty() && !hands_.knows_schedule(schedule))
        return refuse("the game has no schedule " + std::string(schedule));
    row->schedule = std::string(schedule);
    tell("actuation.schedule", npc, schedule);
    return true;
}

bool ActuationCore::raise_condition(Handle npc, std::string_view condition)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!hands_.knows_condition(condition))
        return refuse("the game has no condition " + std::string(condition));
    row->conditions.emplace_back(condition);
    hands_.think_at(npc, now_);
    return true;
}

bool ActuationCore::think_at(Handle npc, double time)
{
    if (!find(npc))
        return false;
    return hands_.think_at(npc, time) || refuse("this game build has no known way to set the next think");
}

bool ActuationCore::hold_fire_until(Handle npc, double time)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->hold.pause_until <= now_ && time > now_)
        tell("actuation.hold", npc, "pause");
    row->hold.pause_until = time;
    return true;
}

bool ActuationCore::stop_bullets_until(Handle npc, double time)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->hold.bullets_until <= now_ && time > now_)
        tell("actuation.hold", npc, "bullets");
    row->hold.bullets_until = time;
    return true;
}

bool ActuationCore::cease_fire(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->hold.ceased == on)
        return true;
    // His planner may let go of the trigger after he went down.
    if (!hands_.allow_shoot(npc, !on && !row->downed))
        return refuse("this game build has no known way to forbid firing");
    row->hold.ceased = on;
    tell("actuation.hold", npc, on ? "cease fire" : "weapons free");
    return true;
}

bool ActuationCore::set_rate_of_fire(Handle npc, std::string_view name)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!name.empty() && fire_.rates.find(name) == fire_.rates.end())
        return refuse("fire.json has no rate " + std::string(name));
    if (row->rate == name)
        return true;
    row->rate = std::string(name);
    tell("actuation.rate", npc, name);
    return true;
}

std::string_view ActuationCore::rate_of_fire(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row ? std::string_view(row->rate) : std::string_view();
}

LaneState ActuationCore::lane(Handle npc) const
{
    LaneState out;
    if (const SoldierHands* const row = find(npc))
    {
        out.blocked = row->lane.blocked;
        out.friend_in_lane = row->lane.who;
        out.since = row->lane_since;
        out.stays = row->lane.blocked && now_ - row->lane_since >= fire_.lane.look_ahead_s;
        out.lowered = row->lowering.phase() == WeaponLowering::Phase::low;
    }
    return out;
}

bool ActuationCore::friend_in_lane(Handle npc, const Vec3& feet) const
{
    const SoldierHands* const row = find(npc);
    BodyFacts facts;
    if (!row || !row->line_active || !hands_.body(npc, facts))
        return false;
    Lane from_there = row->line;
    from_there.from = feet + (facts.eye - facts.origin);
    std::vector<LaneBody> friends;
    hands_.friends(npc, friends);
    return test_lane(from_there, friends, npc, fire_.lane).blocked;
}

void ActuationCore::set_finds_lane(Handle npc, bool on)
{
    if (SoldierHands* const row = find(npc))
        row->finds_lane = on;
}

void ActuationCore::set_stress(Handle npc, double stress)
{
    if (SoldierHands* const row = find(npc))
        row->stress = lacks(npc).has(Mechanic::stress) ? 0 : std::clamp(stress, 0.0, 1.0);
}

bool ActuationCore::crosses_fire(Handle mover, const Vec3& from, const Vec3& to, Handle* shooter) const
{
    BodyFacts self;
    if (!hands_.body(mover, self))
        return false;
    for (const auto& [npc, row] : soldiers_)
    {
        if (npc == mover || !row.line_active || !way_crosses_lane(from, to, row.line, fire_.lane))
            continue;
        BodyFacts other;
        if (!hands_.body(npc, other) || !other.alive || other.team != self.team)
            continue;
        if (shooter)
            *shooter = npc;
        return true;
    }
    return false;
}

bool ActuationCore::has_clip(Handle npc, ClipUse use) const
{
    const ModelClips* const known = clips(npc);
    return known && known->can(clip_use_name(use));
}

bool ActuationCore::play(Handle npc, ClipUse use, double seconds)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->downed || row->dies)
        return refuse("he lies on the ground");
    if (use != ClipUse::lowered && (!hands_.relaxed(npc) || hands_.threatened(npc)))
        return refuse("only a relaxed soldier plays this clip");
    if (use == ClipUse::salute && !hands_.signals(npc))
        return refuse("the game's data gives this kind of NPC no hand signals");
    BodyFacts facts;
    hands_.body(npc, facts);
    ClipWish wish;
    wish.use = clip_use_name(use);
    wish.crouched = facts.stance == Stance::crouched;
    wish.speed = facts.moving ? length(facts.velocity) : 0;
    if (!soldiers_clips(npc, wish.use))
        return refuse("a machine gets no clip of the soldiers");
    const ModelClips* const known = table(npc);
    const ModelClip* const clip = known ? known->choose(wish, clips_) : nullptr;
    if (!clip)
        return refuse("his model has no clip measured for " + std::string(wish.use));
    if (std::string reason = taken_by(npc, *row, facts, clip_use_name(use)); !reason.empty())
        return refuse(std::move(reason));
    if (!hands_.play_clip(npc, *clip, nullptr))
        return refuse("the game does not let him play a clip now");
    ClipEnd end;
    end.seconds = seconds > 0 ? seconds : until_next(npc, clip->name, clip->clip->seconds);
    // Relaxed clips end with the first suspicion, a lowered weapon does not.
    hold_clip(npc, *row, clip_use_name(use), end, use == ClipUse::lowered ? ClipRule::time : ClipRule::suspicion,
              clip_use_name(use));
    tell("actuation.clip", npc, row->clip);
    return true;
}

// For a man on his way, `speed` above 0, only a clip that goes on with him counts: ahead, at about his speed.
bool ActuationCore::find_signal(Handle npc, std::string_view activity, bool crouched, double speed, ModelClip& out,
                                double& seconds) const
{
    if (!soldiers_clips(npc, activity))
        return false;
    const std::string_view wanted = activity;
    const bool moves = speed > 0;
    const auto keeps_up = [&](double forward, double left, double lasts) {
        const double own = lasts > 0 ? std::hypot(forward, left) / lasts : 0;
        return forward > std::abs(left) && std::abs(own - speed) <= clips_.signal_speed_share * speed;
    };
    const ModelClips* const known = table(npc);
    std::set<std::string_view> tried;
    while (!activity.empty() && tried.insert(activity).second)
    {
        // The model itself says which clips are this signal. The measured ones are for signals it has no clip bound to.
        ModelSequence own;
        bool bound = hands_.signal_clip(npc, activity, own);
        if (bound && moves)
        {
            const ClipFacts* const facts = known_clip(npc, own.name);
            bound = facts && facts->has_movement && keeps_up(facts->movement.x, facts->movement.y, facts->seconds);
        }
        if (bound)
        {
            out.clip = nullptr;
            out.name = own.name;
            out.sequence = own.index;
            seconds = own.seconds;
            return true;
        }
        ClipWish wish;
        wish.use = activity;
        wish.crouched = crouched;
        wish.speed = speed;
        const ModelClip* const clip = known ? known->choose(wish, clips_) : nullptr;
        if (clip && (!moves || keeps_up(clip->clip->forward, clip->clip->left, clip->clip->seconds)))
        {
            out = *clip;
            seconds = clip->clip->seconds;
            return true;
        }
        const auto other = clips_.signals.find(activity);
        activity = other == clips_.signals.end() ? std::string_view() : std::string_view(other->second);
    }
    // Last the repertoire, whose clips stand where they begin.
    if (ModelSequence listed; !moves && hands_.listed_signal(npc, wanted, listed))
    {
        out.clip = nullptr;
        out.name = listed.name;
        out.sequence = listed.index;
        seconds = listed.seconds;
        return true;
    }
    return false;
}

bool ActuationCore::carried(Handle npc, const BodyFacts& facts) const
{
    const std::string now = hands_.current_clip(npc);
    const ClipFacts* const clip = now.empty() || facts.cycle >= 1 ? nullptr : known_clip(npc, now);
    return clip && !clip->loop && clip->has_movement && clip->seconds > 0 &&
           std::hypot(clip->movement.x, clip->movement.y) / clip->seconds > settings_.moving_speed;
}

ActuationCore::Shown ActuationCore::show_gesture(Handle npc, std::string_view activity)
{
    const auto no = [this](Shown how, std::string reason) {
        refuse(std::move(reason));
        return how;
    };
    SoldierHands* const row = find(npc);
    if (!row)
        return Shown::never;
    if (!hands_.signals(npc))
        return no(Shown::never, "the game's data gives this kind of NPC no hand signals");
    BodyFacts facts;
    if (!hands_.body(npc, facts) || !facts.alive)
        return no(Shown::never, "he is gone or dead");
    if (row->downed || row->dies)
        return no(Shown::never, "he lies on the ground");
    ModelClip clip;
    ClipEnd end;
    const bool crouched = facts.stance == Stance::crouched;
    // The clips move the whole body. One that stands would stop him on his way, so it waits until he stands.
    // Without a speed yet he is setting off, and only a clip that stands would fit.
    const double speed = length(facts.velocity);
    const bool on_the_way = facts.moving && !facts.traversing && speed > 0 &&
                            find_signal(npc, activity, crouched, speed, clip, end.seconds);
    if (!on_the_way && !find_signal(npc, activity, crouched, 0, clip, end.seconds))
        return no(Shown::never, "his model has no clip for " + std::string(activity));
    // The clips move the whole body, so they would stop him on his way.
    if (!on_the_way && facts.moving)
        return no(Shown::not_now, "he is moving");
    // A start, a dodge or a step aside carries him with a clip while the game's own movement rests.
    if (!on_the_way && carried(npc, facts))
        return no(Shown::not_now, "a clip carries him to another place");
    if (std::string reason = taken_by(npc, *row, facts, kSignalAction); !reason.empty())
        return no(Shown::not_now, std::move(reason));
    if (hands_.endangered(npc))
        return no(Shown::not_now, "he is in danger");
    if (!hands_.play_clip(npc, clip, nullptr))
        return no(Shown::not_now, "the game does not let him play a clip now");
    end.seconds = until_next(npc, clip.name, end.seconds);
    hold_clip(npc, *row, std::string(activity), end, ClipRule::danger, kSignalAction);
    tell("actuation.gesture", npc, activity);
    return Shown::yes;
}

bool ActuationCore::gesture(Handle npc, std::string_view activity, double until)
{
    const Shown shown = show_gesture(npc, activity);
    SoldierHands* const row = shown == Shown::never ? nullptr : find(npc);
    const bool waits = row && shown == Shown::not_now && until > now_;
    // What he says now takes the place of what he still wanted to show.
    if (row && !row->wish.empty())
    {
        ++gestures_missed_;
        row->wish.clear();
    }
    if (waits)
    {
        row->wish = std::string(activity);
        row->wish_until = until;
        return true;
    }
    if (shown == Shown::yes)
        return true;
    ++gestures_missed_;
    return false;
}

void ActuationCore::step_gesture(Handle npc, SoldierHands& row, double now)
{
    if (row.wish.empty())
        return;
    const std::string wish = row.wish;
    const Shown shown = now > row.wish_until ? Shown::never : show_gesture(npc, wish);
    if (shown == Shown::not_now)
        return;
    row.wish.clear();
    if (shown == Shown::never)
        ++gestures_missed_;
}

void ActuationCore::trait_row(Handle npc, std::string_view row)
{
    SoldierHands* const held = find(npc);
    if (held && held->captain == CaptainStep::none && !captain_.values.empty() && row == settings_.captain.row)
        held->captain = CaptainStep::due;
}

bool ActuationCore::make_captain(Handle npc)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (captain_.values.empty())
        return refuse("captain.json holds no values");
    row->captain = CaptainStep::due;
    return true;
}

void ActuationCore::step_captain(Handle npc, SoldierHands& row)
{
    if (row.captain != CaptainStep::due)
        return;
    row.captain = CaptainStep::done;
    row.captain_left_out.clear();
    const auto part = [&](const char* name, const std::string& value_name, bool is_text, const auto& give) {
        const CaptainValue* const value = captain_.find(value_name);
        std::string error;
        if (!value || (is_text ? value->words.empty() : !(value->value >= 1)))
            error = "captain.json has no usable " + value_name;
        else if (give(*value, error))
            return true;
        row.captain_left_out += (row.captain_left_out.empty() ? "" : "; ") + std::string(name) + ": " + error;
        return false;
    };
    // First: the record brings a health of its own.
    row.captain_settings =
        part("ai settings", settings_.captain.ai_settings, true, [&](const CaptainValue& value, auto& error) {
            return hands_.set_ai_settings(npc, value.words, error);
        });
    row.captain_health = part("health", settings_.captain.health, false, [&](const CaptainValue& value, auto& error) {
        return hands_.set_health(npc, static_cast<int>(value.value), error);
    });
    row.captain_shield = part("shield", settings_.captain.shield, false, [&](const CaptainValue& value, auto& error) {
        return hands_.set_shield(npc, static_cast<int>(value.value), error);
    });
    // A second one of the same weapon would only be carried along.
    if (!row.captain_weapon)
        row.captain_weapon = part("weapon", settings_.captain.weapon, true,
                                  [&](const CaptainValue& value, auto& error) {
                                      return hands_.give_weapon(npc, value.words, error);
                                  });
    tell("actuation.captain", npc, row.captain_left_out.empty() ? "complete" : row.captain_left_out);
}

bool ActuationCore::clear_clip(Handle npc, std::string_view action)
{
    SoldierHands* const row = clip_row(npc);
    if (!row)
        return false;
    if (row->clip.empty())
        return true;
    if (std::string reason = kept_from(npc, *row, action); !reason.empty())
        return refuse(std::move(reason));
    return end_clip(npc, *row);
}

bool ActuationCore::end_clip(Handle npc, SoldierHands& row)
{
    // The turn at a corner is no clip of his row.
    const bool turns = action_of(npc, row) == kTurnAction;
    if (row.clip.empty() && !turns)
        return true;
    row.turn = CornerTurn();
    row.clip.clear();
    if (row.dies)
        return let_die(npc, row, true);
    if (row.downed)
        return true; // he goes over into lying there with his next tick
    hands_.stop_clip(npc);
    release_kill(npc, row);
    tell("actuation.clip", npc, "ended");
    return true;
}

bool ActuationCore::lower_weapon(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    row->told_low = on;
    return true;
}

bool ActuationCore::salute(Handle npc, Handle player)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!hands_.relaxed(npc) || hands_.threatened(npc))
        return refuse("only a relaxed soldier salutes");
    if (!hands_.signals(npc))
        return refuse("the game's data gives this kind of NPC no hand signals");
    if (!has_clip(npc, ClipUse::salute))
        return refuse("his model has no clip measured for salute");
    row->salute_to = player == kNoHandle ? npc : player;
    hands_.think_at(npc, now_);
    return true;
}

bool ActuationCore::guard_post(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (on && (!hands_.relaxed(npc) || hands_.threatened(npc)))
        return refuse("only a relaxed soldier stands guard");
    if (on && !has_clip(npc, ClipUse::guard_post))
        return refuse("his model has no clip measured for guard_post");
    if (row->guard != on)
        tell("actuation.guard_post", npc, on ? "taken" : "ended");
    row->guard = on;
    return true;
}

std::string_view ActuationCore::action_of(Handle npc, const SoldierHands& row) const
{
    if (!hands_.clip_runs(npc))
        return hands_.at_corner_step(npc) ? std::string_view(kCornerAction) : std::string_view();
    if (!row.clip.empty())
        return row.clip_action;
    return row.turn.phase() != CornerTurn::Phase::walking ? std::string_view(kTurnAction) : std::string_view();
}

std::string ActuationCore::busy_with(Handle npc, const SoldierHands& row, const BodyFacts& facts) const
{
    if (row.throwing != ThrowStep::none || facts.throwing)
        return "he throws a grenade";
    if (facts.traversing)
        return "he climbs or jumps";
    if (row.clip.empty() && action_of(npc, row).empty() && hands_.clip_runs(npc))
        return "a script animation owns his body";
    return {};
}

std::string ActuationCore::kept_from(Handle npc, const SoldierHands& row, std::string_view action) const
{
    std::string reason = outranked(settings_.priorities, action_of(npc, row), action);
    if (reason.empty())
        return reason;
    if (!row.clip.empty())
        reason += ", he plays " + row.clip;
    if (kernel_.tracing())
    {
        Event told;
        told.kind = "trace.kept";
        told.source = npc;
        kernel_.trace(told.set("topic", action).set("reason", std::string_view(reason)));
    }
    return reason;
}

std::string ActuationCore::taken_by(Handle npc, const SoldierHands& row, const BodyFacts& facts,
                                    std::string_view action) const
{
    std::string reason = busy_with(npc, row, facts);
    return reason.empty() ? kept_from(npc, row, action) : reason;
}

// Asked all the time, so it is not told to who traces.
bool ActuationCore::may_react(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    BodyFacts facts;
    return row && !row->riding && !row->downed && !row->dies && hands_.body(npc, facts) && facts.alive &&
           busy_with(npc, *row, facts).empty() &&
           outranked(settings_.priorities, action_of(npc, *row), kFlinchAction).empty();
}

double ActuationCore::react(Handle npc, double seconds)
{
    SoldierHands* const row = find(npc);
    if (!row)
    {
        refuse("the plugin does not steer him");
        return -1;
    }
    if (row->clip.empty() || seconds <= 0)
    {
        refuse("he plays no clip");
        return -1;
    }
    row->clip_rule = ClipRule::time;
    // It is over so much sooner as well, else the game ends it by itself before he lets go of it.
    const double skipped = hands_.skip_ahead(npc, std::min(settings_.reaction_skip_s, seconds / 2));
    seconds -= skipped;
    row->clip_until = std::min(row->clip_until - skipped, now_ + seconds);
    // In this tick, so that the first picture a player gets already has the clip well over what was before.
    hands_.begin_fade(npc);
    hands_.hurry_fades(npc, settings_.reaction_blend_s);
    row->hurries_until = now_ + settings_.clip_blend_s;
    Event event;
    event.kind = "actuation.reaction";
    event.time = now_;
    event.source = npc;
    event.set("clip", row->clip);
    event.set("seconds", seconds);
    if (row->was_hit)
        event.set("after", now_ - row->hit.at);
    kernel_.publish(std::move(event));
    return seconds;
}

bool ActuationCore::free_body(Handle npc, std::string_view action)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return refuse("the plugin does not steer him");
    BodyFacts facts;
    if (!hands_.body(npc, facts) || !facts.alive)
        return refuse("he is gone or dead");
    if (std::string reason = taken_by(npc, *row, facts, action); !reason.empty())
        return refuse(std::move(reason));
    if (!end_clip(npc, *row))
        return false;
    row->script_action = action;
    return true;
}

void ActuationCore::step_throw(Handle npc, SoldierHands& row, const BodyFacts& facts)
{
    if (row.throwing == ThrowStep::none)
        return;
    if (hands_.throw_stamp(npc) != row.throw_stamp)
    {
        row.throwing = ThrowStep::none;
        tell("actuation.thrown", npc, {});
    }
    else if (facts.throwing)
        row.throwing = ThrowStep::running;
    else if (row.throwing == ThrowStep::running)
        throw_fails(npc, row, "the throw ended before the grenade left his hand");
    else if (row.schedule != settings_.grenade_schedule)
        throw_fails(npc, row, "the game did not begin the throw");
}

void ActuationCore::throw_fails(Handle npc, SoldierHands& row, std::string_view reason)
{
    if (row.throwing == ThrowStep::none)
        return;
    row.throwing = ThrowStep::none;
    if (row.schedule == settings_.grenade_schedule)
        row.schedule.clear();
    tell("actuation.throw_failed", npc, reason);
}

bool ActuationCore::throw_grenade(Handle npc, const Vec3* at, Handle weapon)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!hands_.knows_schedule(settings_.grenade_schedule))
        return refuse("the game has no schedule " + settings_.grenade_schedule);
    BodyFacts facts;
    if (!hands_.body(npc, facts) || !facts.alive)
        return refuse("he is gone or dead");
    if (std::string reason = taken_by(npc, *row, facts, kThrowAction); !reason.empty())
        return refuse(std::move(reason));
    // The game asks the same bit before a throw as before a shot.
    if (row->hold.ceased)
        return refuse("a cease fire is ordered");
    // The game takes the owner off a grenade weapon after the throw, and crashes on a carried weapon without one.
    if (weapon != kNoHandle && hands_.carrier(weapon) != kNoHandle)
        return refuse("somebody carries that weapon, a throw needs a loose one");
    spatial::Throw arc;
    // The plan knows the flight of his own grenade only. For another weapon the game itself looks for the arc.
    const bool planned = at && weapon == kNoHandle && hands_.throw_plan(npc, *at, arc);
    if (planned && !arc.found)
        return refuse("no safe arc for the throw: " + arc.reason);
    std::string error;
    // Off a wall he throws at the wall.
    if (!hands_.aim_throw(npc, planned ? &arc.aim : at, weapon, error))
        return refuse(std::move(error));
    end_clip(npc, *row);
    row->throw_stamp = hands_.throw_stamp(npc);
    row->schedule = settings_.grenade_schedule;
    if (!hands_.reselect(npc))
    {
        row->schedule.clear();
        return refuse("the game does not interrupt him now");
    }
    row->throwing = ThrowStep::ordered;
    tell("actuation.grenade", npc, {}, kNoHandle, at);
    return true;
}

bool ActuationCore::melee(Handle npc, Handle target)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!hands_.knows_schedule(settings_.melee_schedule))
        return refuse("the game has no schedule " + settings_.melee_schedule);
    std::string error;
    if (target != kNoHandle && !hands_.set_enemy(npc, target, error))
        return refuse(std::move(error));
    BodyFacts facts;
    if (!hands_.body(npc, facts) || facts.enemy == kNoHandle)
        return refuse("he has no enemy");
    if (!free_body(npc, kMeleeAction))
        return false;
    row->schedule = settings_.melee_schedule;
    if (!hands_.reselect(npc))
    {
        row->schedule.clear();
        return refuse("the game does not interrupt him now");
    }
    tell("actuation.melee", npc, {}, facts.enemy);
    return true;
}

bool ActuationCore::set_ranges(Handle npc, const FireRanges* ranges)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (ranges && (ranges->burst_min < 1 || ranges->burst_max < ranges->burst_min || ranges->rest_min < 0 ||
                   ranges->rest_max < ranges->rest_min))
        return refuse("a burst has at least 1 shot and every maximum is at or above its minimum");
    row->has_forced = ranges != nullptr;
    if (ranges)
        row->forced = *ranges;
    return true;
}

bool ActuationCore::set_band(Handle npc, const Band* band)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (band && (band->low < 0 || band->best < band->low || band->high < band->best))
        return refuse("the distances have to be in the order low, best, high");
    row->has_band = band != nullptr;
    if (band)
        row->band = *band;
    return true;
}

bool ActuationCore::look_at(Handle npc, const Vec3* at, double seconds, bool turn)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!at || !(seconds > 0))
    {
        row->look_until = -1;
        return true;
    }
    // The same place again only lasts longer, unless the time the game was told runs out.
    const bool same = row->look_told && now_ < row->look_until && distance(row->look, *at) <= settings_.ray_step;
    row->look_turns = turn;
    if (same)
        return true;
    row->look = *at;
    row->look_until = now_ + seconds;
    row->look_told = false;
    return true;
}

bool ActuationCore::choose_enemy(Handle npc, Handle target)
{
    if (!find(npc))
        return false;
    BodyFacts facts, other;
    if (!hands_.body(npc, facts) || !hands_.body(target, other) || !other.alive)
        return refuse("the target is gone");
    if (facts.enemy == target)
        return true;
    std::string error;
    if (!hands_.set_enemy(npc, target, error))
        return refuse(std::move(error));
    tell("actuation.target", npc, {}, target);
    return true;
}

bool ActuationCore::aim_at(Handle npc, const AimPlace* place)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (place && place->radius < 0)
        return refuse("the radius is below 0");
    row->has_place = place != nullptr;
    if (place)
        row->place = *place;
    return true;
}

void ActuationCore::set_skill(Handle npc, const FireSkill& skill)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return;
    row->skill = skill;
    row->skill.miss_add = std::clamp(skill.miss_add, 0.0, 1.0);
    row->skill.damage_share = std::max(0.0, skill.damage_share);
    row->skill.damage_window_s = std::max(0.0, skill.damage_window_s);
    if (!(skill.accuracy_scale > 0))
        row->skill.accuracy_scale = 1;
}

bool ActuationCore::weapon_named(std::string_view name, WeaponFacts& out) const
{
    return hands_.named_weapon(name, out) || refuse("no data of the weapon " + std::string(name) + " is loaded");
}

double ActuationCore::damage_rate(const WeaponFacts& weapon_facts, double away, double error_degrees) const
{
    return npci::damage_rate(curve_of(weapon_facts), away, aim_.target_radius, error_degrees);
}

bool ActuationCore::weapon_effect(Handle npc, double away, WeaponEffect& out, Handle victim) const
{
    const SoldierHands* const row = find(npc);
    WeaponFacts own;
    if (!row || !weapon(npc, own))
        return false;
    if (victim != kNoHandle && hands_.heavy_armor(victim))
    {
        own.damage_near = own.heavy_near;
        own.damage_far = own.heavy_far;
    }
    // Without a target his aim is what it settles to.
    const double off = row->aim.target() == kNoHandle ? envelope_.settled_error
                                                      : row->aim.error().size() / row->skill.accuracy_scale;
    const double kept = 1 - row->skill.miss_add;
    out.hit = away > own.range ? 0 : hit_chance(off, own.spread_high, away, aim_.target_radius) * kept;
    out.damage_per_second = damage_rate(own, away, off) * kept;
    return true;
}

bool ActuationCore::enemy_effect(Handle npc, Handle enemy, double away, WeaponEffect& out) const
{
    std::string name;
    WeaponFacts theirs;
    if (!hands_.seen_weapon(npc, enemy, name))
        return refuse("nobody of his squad saw the enemy's weapon");
    if (!weapon_named(name, theirs))
        return false;
    const double off = envelope_.settled_error;
    out.hit = away > theirs.range ? 0 : hit_chance(off, theirs.spread_high, away, aim_.target_radius);
    out.damage_per_second = damage_rate(theirs, away, off);
    return true;
}

bool ActuationCore::plan_throw(Handle npc, const Vec3& at, spatial::Throw& out) const
{
    return find(npc) && (hands_.throw_plan(npc, at, out) || refuse("the arc of his grenade is not known"));
}

bool ActuationCore::body(Handle who, BodyFacts& out) const
{
    return hands_.body(who, out) || refuse("no such person");
}

bool ActuationCore::weapon(Handle npc, WeaponFacts& out) const
{
    return hands_.weapon(npc, out) || refuse("he has no weapon with NPC fire data");
}

bool ActuationCore::best_range(Handle npc, Handle enemy, RangeBand& out) const
{
    const SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->has_band)
    {
        out = {row->band.low, row->band.high, row->band.best};
        return true;
    }
    WeaponFacts own, other;
    if (!weapon(npc, own))
        return false;
    const WeaponCurve mine = curve_of(own);
    std::string name;
    const bool armed = enemy != kNoHandle && hands_.seen_weapon(npc, enemy, name) && hands_.named_weapon(name, other);
    const WeaponCurve theirs = armed ? curve_of(other) : WeaponCurve();
    Band band;
    if (!best_band(mine, armed ? &theirs : nullptr, own.engage_min, own.engage_max, aim_.target_radius, envelope_,
                   band))
        return refuse("his weapon does no damage at any distance");
    out = {band.low, band.high, band.best};
    return true;
}
} // namespace npci
