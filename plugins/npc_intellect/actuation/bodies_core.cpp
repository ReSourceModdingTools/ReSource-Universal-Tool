// The part of ActuationCore about whole bodies: clips by name and in pairs, clips on top of others, wounds, and how a
// soldier dies.
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "actuation_core.hpp"

namespace npci
{
namespace
{
constexpr double kEndless = std::numeric_limits<double>::infinity();
constexpr double kDegrees = 57.29577951308232;
} // namespace

bool ActuationCore::present(Handle npc, const SoldierHands& row) const
{
    if (hands_.manages(npc))
        return true;
    BodyFacts facts;
    return (row.stood_down || row.downed || row.dies || row.weapon_down || hands_.bears_arms(npc)) &&
           hands_.body(npc, facts) && facts.alive;
}

// ---- what the models hold

const std::vector<ClipFacts>* ActuationCore::model_facts(Handle who) const
{
    const std::string model = hands_.model(who);
    if (model.empty())
        return nullptr;
    const auto known = facts_.find(model);
    if (known != facts_.end())
        return &known->second;
    std::vector<ClipFacts> read;
    if (!hands_.clip_facts(who, read))
        return nullptr;
    return &facts_.emplace(model, std::move(read)).first->second;
}

const ClipFacts* ActuationCore::known_clip(Handle who, std::string_view sequence) const
{
    const std::vector<ClipFacts>* const all = model_facts(who);
    if (!all)
        return nullptr;
    const std::string_view plain = plain_clip_name(sequence);
    const auto at = std::find_if(all->begin(), all->end(), [&](const ClipFacts& one) { return one.name == plain; });
    return at == all->end() || !at->readable ? nullptr : &*at;
}

std::string ActuationCore::model_of(Handle who) const
{
    return hands_.model(who);
}

std::string ActuationCore::model_of_type(const std::string& type) const
{
    return hands_.ai_settings_model(type);
}

bool ActuationCore::clip_facts(Handle who, std::vector<ClipFacts>& out) const
{
    const std::vector<ClipFacts>* const all = model_facts(who);
    if (!all)
        return refuse("the clips of his model cannot be read");
    out = *all;
    return true;
}

bool ActuationCore::clip_facts(Handle who, std::string_view sequence, ClipFacts& out) const
{
    const ClipFacts* const known = known_clip(who, sequence);
    if (!known)
        return refuse("his model has no such clip, or it cannot be read");
    out = *known;
    return true;
}

std::string ActuationCore::current_clip(Handle who) const
{
    return hands_.current_clip(who);
}

std::vector<std::string> ActuationCore::modifiers(Handle npc) const
{
    return hands_.modifiers(npc);
}

// ---- clips of the whole body

SoldierHands* ActuationCore::clip_row(Handle npc)
{
    if (SoldierHands* const row = find(npc))
        return row;
    const auto guest = guests_.find(npc);
    return guest == guests_.end() ? nullptr : &guest->second;
}

// The game itself goes on to its next clip where the present one begins to fade. Past its end nothing is left of it to
// fade from, and the next clip would jump in.
double ActuationCore::until_next(Handle who, std::string_view sequence, double seconds) const
{
    const double fades = hands_.clip_gives_way(who, sequence);
    return fades > 0 && fades < seconds ? seconds - fades : seconds;
}

bool ActuationCore::clip_end(Handle who, const ClipPart& part, ClipEnd& out, std::string& error) const
{
    const ClipFacts* const facts = known_clip(who, part.sequence);
    const double length = facts ? facts->seconds : hands_.clip_seconds(who, part.sequence);
    if (length <= 0)
    {
        error = "his model has no clip " + part.sequence;
        return false;
    }
    // The game never leaves a loop by itself, so only who says how long or that he ends it gets more than 1 pass.
    const bool loops = facts && facts->loop;
    const double own = loops && (part.holds || part.until_s > 0) ? kEndless : until_next(who, part.sequence, length);
    out.seconds = part.until_s > 0 ? std::min(part.until_s, own) : own;
    out.cut = out.seconds < own || (loops && std::isfinite(own));
    // Whoever is down lies in it to its very end when no other clip follows.
    const double reach = out.cut ? out.seconds : std::max(out.seconds, length);
    if (facts)
        for (const ClipEvent& event : facts->events)
            for (const std::string& deadly : settings_.deadly_events)
                if ((event.name == deadly || event.options == deadly) && event.at <= reach)
                {
                    out.deadly = std::min(out.deadly, event.at);
                    out.takes_body = out.takes_body || event.name == settings_.body_event;
                }
    return true;
}

// The events of the clip that would kill him pass. Where that cannot be had, the clip ends before the first.
bool ActuationCore::survive(Handle npc, ClipEnd& end, std::string& error)
{
    if (std::isinf(end.deadly))
        return true;
    end.kill_held = (!end.takes_body || hands_.keeps_bodies()) &&
                    hands_.script_job(settings_.jobs.hold_kill, npc, kNoHandle, nullptr, 1);
    if (end.kill_held)
        return true;
    end.seconds = std::min(end.seconds, end.deadly);
    end.cut = end.at_deadly = true;
    // The first tick that sees the clip is already too late for an event before it.
    if (end.seconds > tick_)
        return true;
    error = "the clip kills him as it starts";
    return false;
}

void ActuationCore::hold_clip(Handle npc, SoldierHands& row, std::string name, const ClipEnd& end, ClipRule rule,
                              std::string_view action)
{
    row.clip = std::move(name);
    row.clip_until = now_ + end.seconds;
    row.clip_repeats = 0;
    row.clip_rule = rule;
    row.clip_action = action;
    row.hurries_until = 0; // the haste was for the clip of a hit, this one fades as the game does it
    row.script_action.clear();
    row.turn = CornerTurn(); // that clip is gone
    row.clip_cut = end.cut;
    row.clip_deadly = end.at_deadly;
    if (row.kill_held && !end.kill_held)
        release_kill(npc, row);
    row.kill_held = end.kill_held;
}

bool ActuationCore::keeps_body(Handle npc) const
{
    const SoldierHands* row = find(npc);
    if (const auto guest = guests_.find(npc); !row && guest != guests_.end())
        row = &guest->second;
    return row && row->kill_held;
}

void ActuationCore::release_kill(Handle npc, SoldierHands& row)
{
    if (row.kill_held)
        hands_.script_job(settings_.jobs.hold_kill, npc, kNoHandle, nullptr, 0);
    row.kill_held = false;
}

// Every clip is kept in his row, so it can be ended and is ended by the first suspicion when he was relaxed. An NPC
// that is not managed gets a row for the time of the clip only.
bool ActuationCore::start_clip(const ClipPart& part, const Vec3* at, const double* yaw, bool hold_death,
                               std::string& error)
{
    const Handle npc = part.npc;
    SoldierHands* const row = find(npc);
    BodyFacts facts;
    if (!row && (hands_.is_body(npc) || !hands_.body(npc, facts) || !facts.alive))
    {
        error = "he is no living NPC";
        return false;
    }
    if (row && (row->riding || row->dies))
    {
        error = row->riding ? "he is on a line" : "he is dying";
        return false;
    }
    // Whoever went down does nothing else any more.
    if (row && !row->downed)
    {
        if (!hands_.body(npc, facts) || !facts.alive)
            error = "he is gone or dead";
        else
            error = taken_by(npc, *row, facts, part.action);
        if (!error.empty())
            return false;
    }
    else if (const SoldierHands* const before = clip_row(npc))
    {
        error = kept_from(npc, *before, part.action);
        if (!error.empty())
            return false;
    }
    ClipEnd end;
    if (!clip_end(npc, part, end, error) || (!at && !may_play(part, yaw, error)) ||
        (hold_death && !survive(npc, end, error)))
        return false;
    ModelClip clip;
    clip.name = part.sequence;
    clip.blend_s = part.blend_s;
    // Who lies there is in nobody's way, and an act with others or over an obstacle was looked at by who asks for it.
    clip.passes = part.leaves_ground || part.steady || (row && row->downed);
    const bool calm = row && !row->downed && !row->stood_down && hands_.relaxed(npc) && !hands_.threatened(npc);
    const auto fail = [&](const char* why) {
        const SoldierHands* const before = clip_row(npc);
        if (end.kill_held && !(before && before->kill_held))
            hands_.script_job(settings_.jobs.hold_kill, npc, kNoHandle, nullptr, 0);
        error = why;
        return false;
    };
    if (at && yaw ? !hands_.place_clip(npc, clip, *at, *yaw) : !hands_.play_clip(npc, clip, yaw))
        return fail("he cannot be interrupted now");
    if (part.begin_s > 0)
    {
        // Shown from its beginning it would be another clip.
        if (hands_.skip_ahead(npc, part.begin_s) < part.begin_s)
        {
            hands_.stop_clip(npc);
            return fail("the clip cannot begin so far in");
        }
        end.seconds -= part.begin_s;
    }
    SoldierHands& held = row ? *row : guests_[npc];
    hold_clip(npc, held, part.sequence, end, calm && !part.steady ? ClipRule::suspicion : ClipRule::time,
              part.action);
    held.lies = held.downed;
    held.clip_repeats = part.repeats_s > end.seconds ? now_ + part.repeats_s : 0;
    tell("actuation.clip", npc, part.sequence);
    return true;
}

bool ActuationCore::play_clip(const ClipPart& part, const double* yaw, bool hold_death, std::string& error)
{
    return start_clip(part, nullptr, yaw, hold_death, error);
}

bool ActuationCore::play_sequence(Handle npc, std::string_view sequence, const double* yaw, bool holds,
                                  std::string_view action)
{
    std::string error;
    ClipPart part{npc, std::string(sequence), 0, holds};
    part.action = action;
    return start_clip(part, nullptr, yaw, true, error) || refuse(std::move(error));
}

bool ActuationCore::play_scene(const std::vector<ClipPart>& parts, const Vec3& at, double yaw, std::string& error)
{
    return play_parts(parts, at, yaw, true, error);
}

bool ActuationCore::clip_begins(Handle npc, const std::string& sequence, Vec3& offset, double& turn) const
{
    return hands_.clip_begins(npc, sequence, offset, turn);
}

bool ActuationCore::clip_carries(Handle npc, const std::string& sequence, double seconds, Vec3& out) const
{
    return hands_.clip_carries(npc, sequence, seconds, out);
}

bool ActuationCore::may_play(const ClipPart& part, const double* yaw, std::string& error) const
{
    const SoldierHands* const row = find(part.npc);
    BodyFacts facts;
    if (part.leaves_ground || part.steady || (row && row->downed) || !hands_.body(part.npc, facts))
        return true;
    const std::vector<std::string>& upright = settings_.upright;
    double lowest = 1;
    if (facts.stance != Stance::crouched &&
        std::find(upright.begin(), upright.end(), part.action) != upright.end() &&
        hands_.clip_lowest(part.npc, part.sequence, settings_.height_point, settings_.way_step_s, lowest) &&
        lowest < settings_.upright_least)
    {
        error = part.sequence + " lays him down";
        return false;
    }
    const double whole = hands_.clip_seconds(part.npc, part.sequence);
    const double until = part.until_s > 0 ? std::min(part.until_s, whole) : whole;
    Vec3 before, all, offset;
    if (until <= part.begin_s || !hands_.clip_carries(part.npc, part.sequence, until, all) ||
        (part.begin_s > 0 && !hands_.clip_carries(part.npc, part.sequence, part.begin_s, before)))
        return true;
    ClipWay way{facts.origin, std::atan2(facts.aim.y, facts.aim.x) * kDegrees, until - part.begin_s, settings_.way_step_s,
                settings_.way_spare};
    // Played with a yaw he begins turned to it, whichever way the clip itself begins.
    if (yaw)
    {
        double turn = 0;
        hands_.clip_begins(part.npc, part.sequence, offset, turn);
        way.yaw = *yaw - turn;
    }
    if (clip_has_room(
            way,
            [&](double at, Vec3& out) {
                const bool known = hands_.clip_carries(part.npc, part.sequence, part.begin_s + at, out);
                out = out - before;
                return known;
            },
            [&](const Vec3& from, const Vec3& to) { return hands_.way_clear(from, to); }))
        return true;
    error = "something is in the way of " + part.sequence;
    return false;
}

// Without a gap: where a clip only ends and is asked for again, the game stands him up in between.
bool ActuationCore::repeat_clip(Handle npc, SoldierHands& row, double now)
{
    if (row.dies || now + tick_ >= row.clip_repeats)
        return false;
    BodyFacts facts;
    ClipEnd end;
    std::string error;
    ModelClip clip;
    clip.name = row.clip;
    clip.passes = row.downed;
    if (!hands_.body(npc, facts) || !facts.alive || !clip_end(npc, {npc, row.clip}, end, error))
        return false;
    const double yaw = std::atan2(facts.aim.y, facts.aim.x) * kDegrees;
    if (!hands_.play_clip(npc, clip, &yaw))
        return false;
    const double left = row.clip_repeats - now;
    row.clip_cut = row.clip_cut || left < end.seconds;
    row.clip_until = now + std::min(end.seconds, left);
    return true;
}

bool ActuationCore::play_parts(const std::vector<ClipPart>& parts, const Vec3& at, double yaw, bool hold_death,
                               std::string& error)
{
    if (parts.empty())
    {
        error = "the scene has no parts";
        return false;
    }
    // What can be known before is asked of everybody first, so that a scene seldom has to be taken back.
    for (const ClipPart& part : parts)
        if (ClipEnd end; !clip_end(part.npc, part, end, error))
            return false;
    std::vector<Handle> started;
    const auto take_back = [&] {
        for (const Handle npc : started)
            if (SoldierHands* const row = clip_row(npc))
                end_clip(npc, *row);
        return false;
    };
    // The bodies come last: a soldier may refuse, a body does not. Their own events never kill them.
    for (const ClipPart& part : parts)
        if (!hands_.is_body(part.npc))
        {
            if (!start_clip(part, &at, &yaw, hold_death, error))
                return take_back();
            started.push_back(part.npc);
        }
    for (const ClipPart& part : parts)
        if (hands_.is_body(part.npc) && !hands_.pose_body(part.npc, part.sequence, at, yaw, part.until_s))
        {
            error = "the body cannot play " + part.sequence;
            return take_back();
        }
    return true;
}

// ---- clips on top of it

int ActuationCore::free_layers(Handle npc) const
{
    // A face that only fades out gives its layer up.
    const SoldierHands* const row = find(npc);
    return row ? hands_.free_layers(npc) + (row->face.leaving >= 0 ? 1 : 0) : 0;
}

bool ActuationCore::play_layer(Handle npc, const std::string& sequence, double weight, double seconds, double fade)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    const ClipFacts* const facts = known_clip(npc, sequence);
    const double length = facts ? facts->seconds : hands_.clip_seconds(npc, sequence);
    if (length <= 0)
        return refuse("his model has no clip " + sequence);
    const double lasts = seconds > 0 ? seconds : facts && facts->loop ? kEndless : length;
    make_room(npc);
    const int layer = hands_.free_layers(npc) <= 0
                          ? -1
                          : hands_.play_layer(npc, sequence, std::clamp(weight, 0.0, 1.0), fade, lasts > length);
    if (layer < 0)
        return refuse("no layer of his body is free");
    row->layers.push_back({sequence, now_ + std::max(0.0, lasts - fade), fade, layer});
    return true;
}

bool ActuationCore::stop_layer(Handle npc, const std::string& sequence, double fade)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    const auto at = std::find_if(row->layers.begin(), row->layers.end(),
                                 [&](const LayerHold& layer) { return layer.clip == sequence; });
    if (at == row->layers.end())
        return refuse("no layer of his plays " + sequence);
    const int layer = at->layer;
    row->layers.erase(at);
    return hands_.stop_layer(npc, layer, sequence, fade);
}

void ActuationCore::step_layers(Handle npc, SoldierHands& row, double now)
{
    for (auto at = row.layers.begin(); at != row.layers.end();)
        if (now >= at->until)
        {
            hands_.stop_layer(npc, at->layer, at->clip, at->fade);
            at = row.layers.erase(at);
        }
        else
            ++at;
}

// ---- wounds and death

bool ActuationCore::heal(Handle npc, double health)
{
    BodyFacts facts;
    if (!find(npc) || !hands_.body(npc, facts))
        return false;
    const int whole =
        std::min(facts.max_health, facts.health + static_cast<int>(std::lround(std::max(0.0, health))));
    if (whole <= facts.health)
        return refuse("he has all his health");
    if (!hands_.set_present_health(npc, whole))
        return refuse("this game build has no known way to set his health");
    tell("soldier.healed", npc, {});
    return true;
}

// The scripts keep the deadly hit from him while he may be downed or has a clip to die with.
bool ActuationCore::hold_death(Handle npc, SoldierHands& row)
{
    const bool wanted = row.downable || !row.dying.empty();
    if (wanted == row.death_held)
        return true;
    if (!hands_.script_job(settings_.jobs.hold_death, npc, kNoHandle, nullptr, wanted ? 1 : 0))
        return refuse("the loaded scripts cannot keep a deadly hit from him");
    row.death_held = wanted;
    return true;
}

bool ActuationCore::set_downable(Handle npc, bool on)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (row->downed && !on)
    {
        if (!let_die(npc, *row, row->lies))
            return false;
        tell("soldier.bled_out", npc, {}, row->hit.attacker);
        return true;
    }
    if (on && lacks(npc).has(Mechanic::down))
        return refuse("a machine does not lie wounded");
    const bool before = row->downable;
    row->downable = on;
    if (hold_death(npc, *row))
        return true;
    row->downable = before;
    return false;
}

bool ActuationCore::drop_weapon(Handle npc, std::string& error)
{
    SoldierHands* const row = find(npc);
    const char* const why = !row                                 ? "he is not managed"
                            : row->weapon_down || row->stood_down ? "he holds none"
                            : row->dies                          ? "he is out of the fight"
                            : row->riding                        ? "he is on a line"
                            : lacks(npc).has(Mechanic::drop_weapon) ? "a machine does not let go of its weapon"
                                                                 : nullptr;
    if (why || settings_.jobs.drop_weapon.empty() ||
        !hands_.script_job(settings_.jobs.drop_weapon, npc, kNoHandle, nullptr, 1))
    {
        error = why ? why : "the loaded scripts cannot drop his weapon";
        return false;
    }
    // The script may have told already where it lies.
    row->weapon_down = true;
    hands_.allow_shoot(npc, false);
    tell("soldier.weapon_dropped", npc, {}, row->hit.attacker);
    return true;
}

bool ActuationCore::take_up_weapon(Handle npc, std::string& error)
{
    SoldierHands* const row = find(npc);
    if (!row || !row->weapon_down || row->weapon.gone)
    {
        error = "none of his lies there";
        return false;
    }
    if (!hands_.script_job(settings_.jobs.take_up_weapon, npc, kNoHandle, nullptr, 1))
    {
        error = "the loaded scripts cannot give it back to him";
        return false;
    }
    row->weapon_down = false;
    row->weapon = DroppedWeapon();
    hands_.allow_shoot(npc, !row->stood_down && !row->downed);
    tell("soldier.weapon_taken_up", npc, {});
    return true;
}

bool ActuationCore::weapon_dropped(Handle npc, DroppedWeapon& out) const
{
    const SoldierHands* const row = find(npc);
    if (!row || !row->weapon_down)
        return false;
    out = row->weapon;
    return true;
}

void ActuationCore::note_weapon(Handle npc, const DroppedWeapon& weapon)
{
    if (SoldierHands* const row = find(npc))
        row->weapon = weapon;
}

// The first of the list his model has. Empty when it has none.
std::string ActuationCore::lying_clip(Handle npc) const
{
    const auto lies = [&](const std::string& clip) { return hands_.clip_seconds(npc, clip) > 0; };
    const auto at = std::find_if(settings_.disabled_clips.begin(), settings_.disabled_clips.end(), lies);
    return at == settings_.disabled_clips.end() ? std::string() : *at;
}

// To be down is a state of his own. Between the clips others play with him he lies there, so that neither the game nor
// his planner gets his body back before somebody helped him up or he is dead. The plain Anim_Play of the game: where he
// is, and the clip fades in as its author set it.
void ActuationCore::lie(Handle npc)
{
    std::string error;
    ClipPart part{npc, lying_clip(npc), 0, true};
    part.action = kLieAction;
    if (!start_clip(part, nullptr, nullptr, true, error))
        return;
    // The clip was made for empty hands. Once he is helped up he takes it up again.
    if (const SoldierHands* const row = find(npc); row && !row->weapon_down)
        drop_weapon(npc, error);
}

// An act that begins with the hit, or what is done with him next, comes with its clip after this tick. The pose before holds
// until then, but the game does not get him back. Whom no clip took to the ground does not lie down out of a standing
// pose: he dies, the way the game shows it.
void ActuationCore::step_down(Handle npc, SoldierHands& row, double now)
{
    const bool runs = hands_.clip_runs(npc);
    if (runs && !row.clip.empty())
    {
        row.lies_at = 0;
        return;
    }
    // A clip that was ended because of what comes next in it cannot hold him any longer.
    const bool waits = (runs || !row.lies) && !row.clip_deadly;
    if (row.lies_at <= 0)
        row.lies_at = now + (waits ? settings_.lie_wait_s : 0);
    if (now >= row.lies_at && (row.lies || !let_die(npc, row, false)))
        lie(npc);
}

bool ActuationCore::lies(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->downed && row->lies;
}

bool ActuationCore::disable(Handle npc, std::string& error)
{
    SoldierHands* const row = find(npc);
    const char* const why = !row                            ? "he is not managed"
                            : row->downed || row->dies      ? "he is down already"
                            : row->stood_down               ? "he has surrendered"
                            : row->riding                   ? "he is on a line"
                            : lacks(npc).has(Mechanic::down) ? "a machine does not lie wounded"
                            : settings_.jobs.disable.empty() ? "the data names no script for it"
                                                            : nullptr;
    if (why)
    {
        error = why;
        return false;
    }
    if (lying_clip(npc).empty())
    {
        error = "his model has no clip to lie there with";
        return false;
    }
    const bool before = row->downable;
    row->downable = true;
    row->disabled = true;
    if (hold_death(npc, *row) && hands_.script_job(settings_.jobs.disable, npc, row->hit.attacker, nullptr, 1))
        return true; // the script tells that he is down
    row->disabled = false;
    row->downable = before;
    hold_death(npc, *row);
    error = "the loaded scripts cannot take him out of the fight";
    return false;
}

bool ActuationCore::disabled(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->downed && row->disabled;
}

bool ActuationCore::get_up(Handle npc, double share)
{
    SoldierHands* const row = find(npc);
    BodyFacts facts;
    if (!row || !row->downed || !hands_.body(npc, facts))
        return refuse("he is not down");
    if (!hands_.script_job(settings_.jobs.get_up, npc, kNoHandle, nullptr, 1))
        return refuse("the loaded scripts cannot bring him back into the fight");
    row->downed = row->disabled = row->downable = row->death_held = false;
    hold_death(npc, *row);
    end_clip(npc, *row);
    if (!row->stood_down && !row->weapon_down)
        hands_.allow_shoot(npc, true);
    if (const double wanted = share * facts.max_health; wanted > facts.health)
        heal(npc, wanted - facts.health);
    tell("soldier.recovered", npc, {});
    return true;
}

bool ActuationCore::downed(Handle npc) const
{
    const SoldierHands* const row = find(npc);
    return row && row->downed;
}

bool ActuationCore::set_dying(Handle npc, std::string_view sequence)
{
    SoldierHands* const row = find(npc);
    if (!row)
        return false;
    if (!sequence.empty() && hands_.clip_seconds(npc, sequence) <= 0)
        return refuse("his model has no clip " + std::string(sequence));
    if (!sequence.empty() && lacks(npc).has(Mechanic::dying_clip))
        return refuse("a machine does not die in a clip");
    std::string before = std::exchange(row->dying, std::string(sequence));
    if (hold_death(npc, *row))
        return true;
    row->dying = std::move(before);
    return false;
}

void ActuationCore::note_death_held(Handle npc, Handle attacker)
{
    SoldierHands* const row = find(npc);
    if (!row || row->downed || row->dies)
        return;
    if (row->leg_state != LegState::none && hands_.end_leg(npc))
        set_leg(npc, *row, LegState::none);
    row->hit.attacker = attacker;
    // Nobody lies down on a line: he lets go of it and falls dead.
    if (row->riding)
    {
        let_die(npc, *row, false);
        return;
    }
    hands_.allow_shoot(npc, false);
    // Whose model has no clip to lie there with would stand and fight on.
    if (row->downable && !lying_clip(npc).empty())
    {
        // What he played goes on until this tick gives him the next clip.
        row->clip.clear();
        row->downed = true;
        row->lies = false;
        row->lies_at = 0;
        Event event;
        event.kind = "soldier.downed";
        event.time = now_;
        event.source = npc;
        event.subject = attacker;
        event.priority = 1; // how he falls is shown at once
        kernel_.publish(std::move(event));
        return;
    }
    end_clip(npc, *row);
    std::string error;
    ClipEnd end;
    ModelClip clip;
    clip.name = row->dying;
    // A loop would never let him die, 1 round of it does.
    const ClipPart part{npc, row->dying, hands_.clip_seconds(npc, row->dying)};
    if (!clip_end(npc, part, end, error) || !survive(npc, end, error) || !hands_.play_clip(npc, clip, nullptr))
    {
        let_die(npc, *row, false);
        return;
    }
    row->dies = true;
    // Ended before its last picture, else he would stand up again to die.
    end.cut = true;
    hold_clip(npc, *row, row->dying, end, ClipRule::time, kDyingAction);
}

// `lies`: he is on the ground already, so the game must not play how a standing man dies.
bool ActuationCore::let_die(Handle npc, SoldierHands& row, bool lies)
{
    row.dies = false;
    return hands_.script_job(settings_.jobs.let_die, npc, kNoHandle, nullptr, lies ? 1 : 0) ||
           refuse("the loaded scripts cannot let him die");
}

// Once, by the first tick that finds him dead. The game keeps the entity for a moment after that.
void ActuationCore::tell_death(Handle npc, SoldierHands& row, const BodyFacts& facts)
{
    if (row.death_told)
        return;
    row.death_told = true;
    if (row.stood_down)
        tell("soldier.killed_unarmed", npc, {}, row.hit.attacker, &facts.origin);
    Event event;
    event.kind = "soldier.died";
    event.time = now_;
    event.source = npc;
    event.subject = row.hit.attacker;
    event.at(facts.origin);
    event.set("team", static_cast<double>(facts.team));
    event.set("yaw", std::atan2(facts.aim.y, facts.aim.x) * kDegrees);
    kernel_.publish(std::move(event));
}

bool ActuationCore::set_hackable(Handle npc, bool on)
{
    return hands_.script_job(settings_.jobs.hackable, npc, kNoHandle, nullptr, on ? 1 : 0) ||
           refuse("the loaded scripts have no hack for this kind of NPC");
}
} // namespace npci
