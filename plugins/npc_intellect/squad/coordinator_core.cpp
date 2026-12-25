#include "coordinator_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "../data/settings_json.hpp"

namespace npci
{
namespace
{
constexpr const char* kPlanPurpose = "order";
constexpr const char* kErrandPurpose = "errand";
constexpr const char* kErrandStep = "errand";

FireMode mode_named(std::string_view name)
{
    if (name == "opening")
        return FireMode::opening;
    if (name == "sustain")
        return FireMode::sustain;
    if (name == "aimed")
        return FireMode::aimed;
    return FireMode::hold;
}

bool moves(const PlaceFound* place)
{
    return place != nullptr && !place->stays;
}

void start_or_stop(bool on, double now, double& since)
{
    if (!on)
        since = -1;
    else if (since < 0)
        since = now;
}

double lasted(double since, double now)
{
    return since < 0 ? 0.0 : now - since;
}
} // namespace

namespace
{
void read_assists(const Json& root, std::vector<AssistRow>& out, Problems& problems)
{
    using A = AssistRow;
    static constexpr NumberKey<A> kKeys[] = {
        {"range", &A::range, 0, kAnyNumber},
        {"seconds", &A::seconds, 0.001, kAnyNumber},
        {"again_s", &A::again, 0, kAnyNumber},
    };
    const Json* const list = array_of(root, "assist", "npc-tactics", problems);
    if (!list)
        return;
    for (const Json& entry : list->GetArray())
    {
        AssistRow row;
        if (!text(entry, "id", row.id) || row.id.empty())
        {
            problems.push_back("assist: a row has no id");
            continue;
        }
        const std::string where = "assist " + row.id;
        read_numbers(entry, row, kKeys, where, problems,
                     {"id", "when", "helper", "verb", "fire", "move_verb", "place"});
        if (const Json* const when = array_of(entry, "when", where, problems))
            read_tests(*when, row.when, where, problems);
        if (row.when.empty())
            problems.push_back(where + ": when names no test");
        if (member(entry, "helper"))
            if (const Json* const helper = array_of(entry, "helper", where, problems))
                read_tests(*helper, row.helper, where, problems);
        text(entry, "verb", row.verb);
        text(entry, "fire", row.fire);
        text(entry, "move_verb", row.move_verb);
        text(entry, "place", row.place);
        if (row.verb.empty() && row.move_verb.empty())
            problems.push_back(where + ": needs a verb or a move_verb");
        if (row.move_verb.empty() != row.place.empty())
            problems.push_back(where + ": move_verb and place go together");
        out.push_back(std::move(row));
    }
}

void read_witnesses(const Json& root, std::vector<WitnessRow>& out, Problems& problems)
{
    using W = WitnessRow;
    static constexpr NumberKey<W> kKeys[] = {
        {"radius", &W::radius, 0, kAnyNumber},
        {"loss", &W::loss, 0, 1},
        {"success", &W::success, 0, 1},
    };
    const Json* const list = array_of(root, "witness", "npc-tactics", problems);
    if (!list)
        return;
    for (const Json& entry : list->GetArray())
    {
        WitnessRow row;
        if (!text(entry, "event", row.event) || row.event.empty())
            problems.push_back("witness: a row names no event");
        read_numbers(entry, row, kKeys, "witness " + row.event, problems, {"event"});
        out.push_back(std::move(row));
    }
}

// He stays where he throws from, so only a place he goes to can be too close.
bool far_enough(const PlaceWish& wish, const PlaceFound& found)
{
    return found.stays || !wish.has_threat ||
           static_cast<double>(distance(found.position, wish.threat.position)) >= wish.least;
}

// Orders beside the plan, which he gave himself.
bool his_own(const Order& order)
{
    return order.issuer == order.addressee && order.step == kErrandStep;
}
} // namespace

const char* answer_name(Answer answer)
{
    switch (answer)
    {
    case Answer::on_the_way:
        return "on_the_way";
    case Answer::accepted:
        return "accepted";
    case Answer::delayed:
        return "delayed";
    case Answer::refused:
        return "refused";
    case Answer::done:
        return "done";
    case Answer::failed:
        return "failed";
    default:
        return "none";
    }
}

bool read_squad_settings(std::string_view text, SquadSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text, document, error) || !document.IsObject())
    {
        problems.push_back("npc-tactics: " + (error.empty() ? std::string("not an object") : error));
        return false;
    }
    const std::size_t before = problems.size();
    SquadSettings made;
    const Json& root = document;
    read_tactics_section(root, made.tactics, problems);
    if (const Json* const object = object_of(root, "morale", "npc-tactics", problems))
        read_morale_settings(*object, made.morale, problems);
    read_cover_fire_settings(root, made.fire, problems);
    read_plan_settings(root, made.planning, problems);
    read_lookahead_settings(root, made.lookahead, problems);
    read_target_settings(root, made.targets, problems);
    using F = FeatureSettings;
    static constexpr NumberKey<F> kKeys[] = {
        {"closing_speed", &F::closing_speed, 0.001, kAnyNumber},
        {"closing_half_life_s", &F::closing_half_life, 0.001, kAnyNumber},
        {"unseen_full_s", &F::unseen_full, 0.001, kAnyNumber},
        {"heavy_damage", &F::heavy_damage, 0, kAnyNumber},
        {"sector_turn", &F::sector_turn, 0, kAnyNumber},
        {"mates_radius", &F::mates_radius, 0, kAnyNumber},
        {"threat_weight", &F::threat_weight, 0, kAnyNumber},
        {"hurt_weight", &F::hurt_weight, 0, 1},
        {"blind_share", &F::blind_share, 0, 1},
        {"rally_edge", &F::rally_edge, 0, 1},
        {"kill_zone", &F::kill_zone, 0, 1},
        {"challenge_weight", &F::challenge_weight, 0, 1},
        {"reload_expected_below", &F::reload_expected_below, 0.001, 1},
        {"unseen_ability", &F::unseen_ability, 0, 1},
    };
    if (const Json* const object = object_of(root, "features", "npc-tactics", problems))
        read_numbers(*object, made.features, kKeys, "features", problems);
    read_ready_answers(root, made.ready, problems);
    read_assists(root, made.assist, problems);
    read_witnesses(root, made.witness, problems);
    if (const Json* const object = object_of(root, "ordered_plans", "npc-tactics", problems))
        for (const auto& item : json_members(*object))
        {
            const std::string what(item.name.GetString(), item.name.GetStringLength());
            if (!item.value.IsString() || !made.planning.plan(item.value.GetString()))
                problems.push_back("ordered_plans." + what + ": names no plan of the list");
            else
                made.ordered_plans[what] = item.value.GetString();
        }
    report_unknown_keys(root,
                        {"format", "traits", "rank_table", "default_row", "managed", "aggression", "difficulty",
                         "command", "morale", "fire", "planning", "plans", "lookahead", "targets", "features",
                         "ordered_plans", "ready", "assist", "witness", "seniority", "glue"},
                        "npc-tactics", problems);
    if (problems.size() != before)
        return false;
    out = std::move(made);
    return true;
}

Coordinator::Coordinator(Kernel& kernel) : kernel_(&kernel)
{
}

void Coordinator::configure(SquadSettings settings)
{
    set_ = std::move(settings);
    for (auto& [id, unit] : units_)
    {
        // The plans it was playing through are gone with the old settings.
        ++unit.serial;
        unit.playing = false;
        unit.lookahead.begin(set_.lookahead, {});
        unit.worth.clear();
        const PlanTemplate* const plan = set_.planning.plan(unit.run.plan);
        if (unit.run.active && (!plan || unit.run.step >= plan->steps.size()))
            if (Group* const group = groups_.find(id))
                stop_plan(*group, unit, "settings", now());
    }
    for (const SquadId id : groups_.ids())
        for (GroupMember& member : groups_.find(id)->members)
            if (const TraitRow* const row = set_.tactics.row(member.traits.id))
            {
                member.traits = *row;
                if (Man* const him = man_of(member.who))
                    him->mind.traits(*row);
            }
}

const SquadSettings& Coordinator::settings() const
{
    return set_;
}

void Coordinator::clear()
{
    groups_.clear();
    men_.clear();
    units_.clear();
    reserved_.clear();
}

double Coordinator::now() const
{
    return kernel_->now();
}

SquadGroups& Coordinator::groups()
{
    return groups_;
}

const SquadGroups& Coordinator::groups() const
{
    return groups_;
}

SquadId Coordinator::create(int team, double now)
{
    const SquadId id = groups_.create(team, now);
    Group& group = *groups_.find(id);
    group.aggression = set_.tactics.aggression.start;
    group.difficulty = set_.tactics.difficulty.start;
    units_.try_emplace(id);
    kernel_->publish(report("squad.created", group, kNoHandle, now));
    return id;
}

bool Coordinator::join(SquadId to, Handle who, const TraitRow& traits, double now)
{
    if (!groups_.find(to) || who == kNoHandle)
        return false;
    const SquadId old = groups_.of(who);
    if (old == to)
        return true;
    if (Man* const known = man_of(who))
        drop_work(who, *known);
    if (!groups_.join(to, who, traits, now))
        return false;
    if (old != kNoSquad && !groups_.find(old))
    {
        units_.erase(old);
        Event ended;
        ended.kind = "squad.ended";
        ended.time = now;
        ended.squad = old;
        kernel_->publish(std::move(ended));
    }
    const auto [at, made] = men_.try_emplace(who);
    Man& him = at->second;
    him.squad = to;
    if (made)
        him.mind.begin(traits, kernel_->stream("squad.spread", who).range(-1, 1), now);
    else
        him.mind.traits(traits);
    kernel_->publish(report("squad.joined", *groups_.find(to), who, now).set("from", static_cast<double>(old)));
    return true;
}

void Coordinator::leave(Handle who)
{
    Man* const him = man_of(who);
    if (!him)
        return;
    const SquadId id = him->squad;
    drop_work(who, *him);
    if (const Group* const group = groups_.find(id))
        kernel_->publish(report("squad.left", *group, who, now()));
    groups_.leave(who);
    men_.erase(who);
    if (!groups_.find(id))
    {
        units_.erase(id);
        Event ended;
        ended.kind = "squad.ended";
        ended.time = now();
        ended.squad = id;
        kernel_->publish(std::move(ended));
    }
}

bool Coordinator::merge(SquadId into, SquadId from, double loss_carry, double now)
{
    Group* const group = groups_.find(into);
    const Group* const other = groups_.find(from);
    if (!group || !other)
        return false;
    std::vector<Handle> moved;
    for (const GroupMember& member : other->members)
        moved.push_back(member.who);
    if (!groups_.merge(into, from, loss_carry))
        return false;
    for (const Handle who : moved)
        if (Man* const him = man_of(who))
        {
            drop_work(who, *him);
            him->squad = into;
        }
    units_.erase(from);
    Unit& unit = units_[into];
    // The new men need a place in what goes on; the plan itself goes on.
    unit.helper_lost = unit.run.active;
    unit.last_decision = -kAnyNumber;
    for (const GroupMember& member : group->members)
        if (Man* const him = man_of(member.who))
            mood_changed(*group, unit, member.who, *him,
                         him->mind.recover(set_.morale, set_.morale.recover_joined_squad, now,
                                           kernel_->stream("squad.morale", member.who)),
                         now);
    kernel_->publish(report("squad.merged", *group, group->leader, now)
                         .set("from", static_cast<double>(from))
                         .set("joined", static_cast<double>(moved.size())));
    return true;
}

SquadId Coordinator::split(SquadId from, const std::vector<Handle>& leaving, double now)
{
    const SquadId id = groups_.split(from, leaving, now);
    if (id == kNoSquad)
        return id;
    const auto old = units_.find(from);
    Unit made;
    if (old != units_.end())
    {
        made.memory = old->second.memory;
        made.state = old->second.state;
        made.combat_since = old->second.combat_since;
        made.backup = old->second.backup;
        made.pressure = old->second.pressure;
        old->second.helper_lost = old->second.run.active;
        old->second.last_decision = -kAnyNumber;
    }
    units_[id] = std::move(made);
    Group& group = *groups_.find(id);
    for (const GroupMember& member : group.members)
        if (Man* const him = man_of(member.who))
        {
            drop_work(member.who, *him);
            him->squad = id;
        }
    kernel_->publish(report("squad.split", group, kNoHandle, now)
                         .set("from", static_cast<double>(from))
                         .set("count", static_cast<double>(group.members.size())));
    return id;
}

void Coordinator::look(SquadId id, const SquadPicture& picture, SquadWorld& world, double now)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit || set_.planning.plans.empty())
        return;
    for (const MemberPicture& seen : picture.members)
    {
        Man* const him = man_of(seen.who);
        GroupMember* const member = group->find(seen.who);
        if (!him || !member)
            continue;
        him->seen = seen;
        him->seen.riding = seen.riding || him->rides;
        member->position = seen.position;
        member->health = seen.health;
    }
    reserved_.expire(now);
    unit->tokens.expire(now);

    learn_losses(*group, *unit, now);
    measure(*group, *unit, picture, now);
    for (const GroupMember& member : group->members)
        if (Man* const him = man_of(member.who); him && member.believed_alive)
            mood_changed(*group, *unit, member.who, *him,
                         him->mind.pass(set_.morale, now, kernel_->stream("squad.morale", member.who)), now);
    pass_command(*group, *unit, now);
    run_rally(*group, *unit, now);
    check_alone(*group, *unit, now);
    share_targets(*group, *unit);
    share_sectors(*group, *unit, world);
    end_errands(*group, now);
    run_plan(*group, *unit, world, now);
    keep_distances(*group, *unit, world, now);
    share_answers(*group, now);
    run_assists(*group, *unit, world, now);
    watch_reloads(*group, *unit, now);
    run_fire(*group, *unit, now);
    unit->last_look = now;
}

// ---- things that happen

void Coordinator::hurt(Handle who, double damage_share, Handle by, double now)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!group || !unit)
        return;
    unit->last_hurt = now;
    // Somebody nobody knew about: the plan was made for another enemy.
    if (by != kNoHandle && unit->run.active && unit->state == "combat" &&
        std::none_of(unit->enemies.begin(), unit->enemies.end(),
                     [&](const EnemyPicture& enemy) { return enemy.threat.who == by; }))
        unit->surprised = true;
    mood_changed(*group, *unit, who, *him,
                 him->mind.hurt(set_.morale, around(*group, *unit, *him, now), damage_share, now,
                                kernel_->stream("squad.morale", who)),
                 now);
}

void Coordinator::near_miss(Handle who, double distance, double damage, double now)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!group || !unit)
        return;
    unit->last_hurt = now;
    mood_changed(*group, *unit, who, *him,
                 him->mind.near_miss(set_.morale, around(*group, *unit, *him, now), distance,
                                     damage >= set_.features.heavy_damage, now,
                                     kernel_->stream("squad.morale", who)),
                 now);
}

void Coordinator::did_damage(Handle who, double share, bool shield_broken, bool down, double now)
{
    const Man* const shooter = man_of(who);
    Group* const group = shooter ? groups_.find(shooter->squad) : nullptr;
    Unit* const unit = shooter ? unit_of(shooter->squad) : nullptr;
    if (!group || !unit)
        return;
    const Vec3 from = shooter->seen.position;
    for (const GroupMember& member : group->members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive)
            continue;
        const MoraleMind::Source source =
            member.who == who ? MoraleMind::Source::own
            : static_cast<double>(distance(him->seen.position, from)) <= set_.morale.mates_near_radius
                ? MoraleMind::Source::seen
                : MoraleMind::Source::told;
        mood_changed(*group, *unit, member.who, *him,
                     him->mind.success(set_.morale, around(*group, *unit, *him, now), share, shield_broken, down,
                                       source, now, kernel_->stream("squad.morale", member.who)),
                     now);
    }
}

void Coordinator::died(Handle who, bool witnessed, double now)
{
    Man* const him = man_of(who);
    // Whoever gave himself up or lay on the ground was lost to the squad then.
    if (him)
        him->gave_up = false;
    if (!him || him->died_at >= 0)
        return;
    him->died_at = now;
    him->dead_known_at =
        now + (witnessed ? kernel_->stream("squad.morale", who)
                               .range(set_.morale.perceive_low, set_.morale.perceive_high)
                         : set_.tactics.command.leader_silence);
    drop_work(who, *him);
    // An order he had not finished saying reached nobody.
    for (auto& [mate, other] : men_)
        other.orders.erase(std::remove_if(other.orders.begin(), other.orders.end(),
                                          [&](const Heard& heard) {
                                              return heard.order.issuer == who &&
                                                     heard.order.issued + set_.tactics.command.speak_latency > now;
                                          }),
                           other.orders.end());
}

void Coordinator::machine_turned(SquadId id, double gain, const Vec3& where, double radius, double now)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit)
        return;
    unit->helper_lost = unit->run.active;
    for (const GroupMember& member : group->members)
        if (Man* const him = man_of(member.who);
            him && member.believed_alive && static_cast<double>(distance(him->seen.position, where)) <= radius)
            mood_changed(*group, *unit, member.who, *him,
                         him->mind.machine_shock(set_.morale, around(*group, *unit, *him, now), gain, now,
                                                 kernel_->stream("squad.morale", member.who)),
                         now);
}

void Coordinator::flanked(Handle who, double now)
{
    if (Man* const him = man_of(who))
        him->mind.flanked(now);
}

void Coordinator::trigger(SquadId id, std::string_view what)
{
    if (Unit* const unit = unit_of(id))
        unit->trigger = std::string(what);
}

void Coordinator::backup(SquadId id, int state, double now)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit || unit->backup == state)
        return;
    unit->backup = state;
    kernel_->publish(report("squad.backup", *group, group->leader, now).set("state", static_cast<double>(state)));
    for (const GroupMember& member : group->members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive)
            continue;
        if (state < 0)
            him->mind.backup_failed(now);
        if (state == 2)
        {
            him->mind.backup_arrived(now);
            mood_changed(*group, *unit, member.who, *him,
                         him->mind.recover(set_.morale, set_.morale.recover_backup, now,
                                           kernel_->stream("squad.morale", member.who)),
                         now);
        }
    }
}

void Coordinator::pressure(SquadId id, double share)
{
    if (Unit* const unit = unit_of(id))
        unit->pressure = clamp01(share);
}

void Coordinator::level(SquadId id, double aggression, double difficulty)
{
    Group* const group = groups_.find(id);
    if (!group)
        return;
    const double bold = std::clamp(aggression, -1.0, 1.0), hard = clamp01(difficulty);
    if (group->aggression == bold && group->difficulty == hard)
        return;
    group->aggression = bold;
    group->difficulty = hard;
    kernel_->publish(
        report("squad.level", *group, kNoHandle, now()).set("aggression", bold).set("difficulty", hard));
}

void Coordinator::order_done(Handle who, std::uint64_t order, bool success, std::string_view reason, double now)
{
    Man* const him = man_of(who);
    const Group* const group = him ? groups_.find(him->squad) : nullptr;
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!group || !unit)
        return;
    for (Heard& heard : him->orders)
    {
        if (heard.order.id != order || heard.answer == Answer::done || heard.answer == Answer::failed)
            continue;
        heard.answer = success ? Answer::done : Answer::failed;
        if (success && heard.arrived < 0)
            heard.arrived = now;
        if (!success)
        {
            const bool own = his_own(heard.order);
            reserved_.release_purpose(who, own ? kErrandPurpose : kPlanPurpose);
            const PlanTemplate* const plan =
                unit->run.active && heard.order.plan == unit->run.plan ? set_.planning.plan(unit->run.plan) : nullptr;
            if (own)
                him->errand.until = std::min(him->errand.until, now);
            else if (plan && plan->or_another && !unit->run.trigger.empty())
            {
                // This way out is none for him: the squad answers the same thing once more without it.
                unit->passed_over.insert(plan->id);
                unit->trigger = unit->run.trigger;
            }
            else
                // A man who cannot carry out his part breaks the step wherever the reason lies.
                (reason == "cover_spoiled" ? unit->cover_spoiled : unit->route_blocked) = true;
        }
        Event event = report("squad.order_done", *group, who, now);
        event.set("id", static_cast<double>(order)).set("success", success ? 1.0 : 0.0);
        event.set("verb", std::string_view(heard.order.verb)).set("reason", reason);
        kernel_->publish(std::move(event));
        return;
    }
}

void Coordinator::thrown(Handle who, double seconds, double now)
{
    const Man* const him = man_of(who);
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!unit)
        return;
    unit->last_throw = now;
    if (const Heard* const heard = current(*him); heard && unit->run.active && heard->order.plan == unit->run.plan)
        unit->run.burst_at = now + std::max(0.0, seconds);
}

// ---- small helpers

Coordinator::Man* Coordinator::man_of(Handle who)
{
    const auto at = men_.find(who);
    return at == men_.end() ? nullptr : &at->second;
}

const Coordinator::Man* Coordinator::man_of(Handle who) const
{
    const auto at = men_.find(who);
    return at == men_.end() ? nullptr : &at->second;
}

Coordinator::Unit* Coordinator::unit_of(SquadId id)
{
    const auto at = units_.find(id);
    return at == units_.end() ? nullptr : &at->second;
}

const Coordinator::Unit* Coordinator::unit_of(SquadId id) const
{
    const auto at = units_.find(id);
    return at == units_.end() ? nullptr : &at->second;
}

const Coordinator::Heard* Coordinator::current(const Man& him)
{
    for (auto at = him.orders.rbegin(); at != him.orders.rend(); ++at)
        if (at->answer != Answer::refused && at->answer != Answer::failed)
            return &*at;
    return nullptr;
}

Coordinator::Heard* Coordinator::current(Man& him)
{
    return const_cast<Heard*>(current(static_cast<const Man&>(him)));
}

Event Coordinator::report(std::string kind, const Group& group, Handle source, double now) const
{
    Event event;
    event.kind = std::move(kind);
    event.time = now;
    event.source = source;
    event.squad = group.id;
    if (const Man* const him = man_of(source))
        event.at(him->seen.position);
    return event;
}

Handle Coordinator::nearest_mate(const Group& group, const Vec3& to, Handle except) const
{
    Handle best = kNoHandle;
    float nearest = 0;
    for (const GroupMember& member : group.members)
    {
        const Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0 || member.who == except)
            continue;
        const float away = distance(him->seen.position, to);
        if (best == kNoHandle || away < nearest)
        {
            best = member.who;
            nearest = away;
        }
    }
    return best;
}

bool Coordinator::commanded(const Group& group, double now) const
{
    if (group.command != CommandState::led)
        return false;
    const Man* const leader = man_of(group.leader);
    return leader && leader->died_at < 0 &&
           (leader->mind.state(now) != MoraleState::broken || leader->mind.fights_back());
}

bool Coordinator::held_down(const Unit& unit, double now) const
{
    return now - unit.last_down <= set_.tactics.command.effective_fire_window;
}

int Coordinator::hands(const Group& group, bool withdraws, double now) const
{
    int out = 0;
    for (const GroupMember& member : group.members)
        if (const Man* const him = man_of(member.who); him && member.believed_alive && him->died_at < 0 &&
                                                       (withdraws || him->mind.state(now) != MoraleState::broken))
            ++out;
    return out;
}

double Coordinator::skill(const Group& group) const
{
    const GroupMember* const leader = group.find(group.leader);
    return (leader ? leader->traits.command_skill : 0.0) * tuning(group.id, "plan_complexity", 1);
}

double Coordinator::shooter_share(const Group& group, const Unit& unit) const
{
    return clamp01(set_.targets.shooters * tuning(group.id, "shooter_share", 1) *
                   tuning(group.id, "shooter_share_scale", 1) * unit.pressure *
                   (1 + set_.features.challenge_weight * unit.challenge));
}

double Coordinator::tuning(SquadId id, std::string_view key, double fallback) const
{
    const Group* const group = groups_.find(id);
    if (!group)
        return fallback;
    if (set_.tactics.aggression.has(key))
        return set_.tactics.aggression.at(group->aggression, key, fallback);
    return set_.tactics.difficulty.at(group->difficulty, key, fallback);
}

MoraleContext Coordinator::around(const Group& group, const Unit& unit, const Man& him, double now) const
{
    MoraleContext out;
    const double living = std::max(1.0, static_cast<double>(group.living()));
    out.outnumbered = unit.enemy_strength / living;
    // A share above one half: more true than not.
    out.high_ground_against = fact(unit.features, "ehg") > 0.5;
    out.high_ground_held = fact(unit.features, "standing_high") > 0.5;
    out.cover = him.seen.cover;
    out.backup_committed = unit.backup == 1;
    double near_by = 0, others = 0;
    for (const GroupMember& member : group.members)
    {
        const Man* const mate = man_of(member.who);
        if (!mate || mate == &him || !member.believed_alive)
            continue;
        const double away = static_cast<double>(distance(mate->seen.position, him.seen.position));
        others += 1;
        if (away <= set_.morale.mates_near_radius)
            near_by += 1;
        if (member.who == group.leader && away <= member.traits.rally_radius &&
            mate->mind.state(now) != MoraleState::broken)
            out.leader_near = true;
        if (member.traits.mechanical)
            out.machines_present = true;
    }
    out.mates_near = others > 0 ? near_by / others : 0.0;
    out.friend_present = fact(unit.features, "friend") > 0;
    out.break_scale = tuning(group.id, "break_scale", 1) * tuning(group.id, "break_scale_shift", 1);
    out.confidence_scale = tuning(group.id, "conf_gain_scale", 1);
    return out;
}

MoraleContext Coordinator::surroundings(Handle who, double now) const
{
    const Man* const him = man_of(who);
    const Group* const group = him ? groups_.find(him->squad) : nullptr;
    const Unit* const unit = him ? unit_of(him->squad) : nullptr;
    return group && unit ? around(*group, *unit, *him, now) : MoraleContext{};
}

void Coordinator::drop_work(Handle who, Man& him)
{
    him.role.clear();
    him.fire.clear();
    him.element = 0;
    him.seat = 0;
    him.orders.clear();
    him.errand = Errand{};
    him.duties.clear();
    reserved_.release_all(who);
    if (Unit* const unit = unit_of(him.squad))
        unit->tokens.drop_all(who);
}

// ---- the parts of a look

void Coordinator::mood_changed(Group& group, Unit& unit, Handle who, Man& him, MoraleChange change, double now)
{
    const char* kind = nullptr;
    switch (change)
    {
    case MoraleChange::none:
        return;
    case MoraleChange::shaken:
        kind = "morale.shaken";
        break;
    case MoraleChange::pinned:
        kind = "taking_fire.pinned";
        break;
    case MoraleChange::emboldened:
        kind = "morale.emboldened";
        break;
    case MoraleChange::calmed:
        kind = "morale.steady";
        break;
    case MoraleChange::rallied:
        kind = "morale.rallied";
        break;
    case MoraleChange::breaking:
        kind = "morale.breaking";
        break;
    }
    const auto told = [&](const char* what) {
        Event event = report(what, group, who, now);
        event.set("load", him.mind.load(set_.morale, now));
        event.set("confidence", him.mind.confidence(set_.morale, now));
        event.set("suppression", him.mind.suppression(set_.morale, now));
        return event;
    };
    if (change == MoraleChange::breaking)
    {
        // Men break 1 after another, each seeing the last go, and not all in the same moment.
        const double due = std::max(now, unit.next_break);
        unit.next_break = due + set_.morale.break_spacing;
        him.mind.break_at(due);
        if (!him.role.empty() || current(him))
            unit.morale_broke = unit.run.active;
        Event late = told(him.mind.fights_back() ? "morale.withdrawing" : "morale.panic");
        late.time = due;
        kernel_->publish_at(due, std::move(late));
        for (const GroupMember& member : group.members)
            if (Man* const mate = man_of(member.who); mate && mate != &him && member.believed_alive)
                mate->mind.mate_broke(set_.morale, now);
        drop_work(who, him);
    }
    kernel_->publish(told(kind));
}

void Coordinator::learn_losses(Group& group, Unit& unit, double now)
{
    for (GroupMember& lost : group.members)
    {
        Man* const dead = man_of(lost.who);
        if (!dead || !lost.believed_alive || dead->dead_known_at < 0 || dead->dead_known_at > now)
            continue;
        const bool leader = group.leader == lost.who;
        groups_.believe_dead(lost.who, now);
        if (leader)
            unit.leader_down = unit.run.active;
        Event event = report(dead->gave_up ? "casualty.out" : leader ? "casualty.leader_down" : "casualty.down", group,
                             nearest_mate(group, dead->seen.position, lost.who), now);
        event.subject = lost.who;
        event.at(dead->seen.position);
        event.set("living", static_cast<double>(group.living())).set("leader", leader ? 1.0 : 0.0);
        kernel_->publish(std::move(event));
        const double share = 1 / std::max(1.0, group.full_strength);
        for (const GroupMember& member : group.members)
        {
            Man* const him = man_of(member.who);
            if (!him || !member.believed_alive || him->died_at >= 0)
                continue;
            Random& dice = kernel_->stream("squad.morale", member.who);
            const MoraleContext now_around = around(group, unit, *him, now);
            mood_changed(group, unit, member.who, *him, him->mind.loss(set_.morale, now_around, share, now, dice),
                         now);
            if (leader)
                mood_changed(group, unit, member.who, *him,
                             him->mind.leader_lost(set_.morale, now_around, now, dice), now);
        }
    }
}

void Coordinator::measure(Group& group, Unit& unit, const SquadPicture& picture, double now)
{
    if (unit.state != picture.state)
    {
        const PlanTemplate* const plan = set_.planning.plan(unit.run.plan);
        const bool combat = picture.state == "combat";
        unit.combat_since = combat ? now : -1;
        // Contact breaks everything off; the drill comes first and the plan after it.
        if (combat && unit.trigger.empty())
            unit.trigger = "contact";
        unit.chase_since = -1;
        unit.passed_over.clear();
        unit.state = picture.state;
        Event event = report("squad.state", group, group.leader, now);
        event.set("state", std::string_view(unit.state));
        kernel_->publish(std::move(event));
        if (unit.run.active && !unit.run.forced && plan && !plan->in_state(unit.state) &&
            (plan->awaits.empty() || plan->awaits != unit.trigger))
            stop_plan(group, unit, "state", now);
    }
    unit.enemies = picture.enemies;
    unit.challenge = picture.challenge;

    double living = 0, health = 0, ammo = 0, will = 0, able = 0, cover = 0, covers = 0, machines = 0, grenades = 0;
    double reach = 0, standoff = 0, scattered = 0, noticed = 1;
    double gives_in = 0, throw_rate = 0, senior = 0, seniors = 0;
    Facts brought;
    const Vec3 middle = group.centre();
    for (const GroupMember& member : group.members)
    {
        const Man* const him = man_of(member.who);
        if (!him || !member.believed_alive)
            continue;
        const MoraleEffect effect = him->mind.effect(set_.morale, now);
        living += 1;
        health += him->seen.health;
        ammo += him->seen.ammo;
        will += clamp01(effect.will);
        noticed = std::min(noticed, him->seen.noticed);
        reach += him->seen.weapon.reach;
        standoff += him->seen.weapon.standoff;
        if (him->seen.cover >= 0)
        {
            cover += him->seen.cover;
            covers += 1;
        }
        if (effect.may_attack && him->seen.can_act && him->seen.ammo > set_.tactics.command.empty_below &&
            him->mind.state(now) != MoraleState::pinned)
            able += 1;
        if (member.traits.mechanical)
            machines += 1;
        gives_in += member.traits.surrender;
        for (auto at = him->seen.person.lower_bound(kPurposeFact);
             at != him->seen.person.end() && at->first.rfind(kPurposeFact, 0) == 0; ++at)
            brought[at->first] += at->second;
        if (const auto his = him->seen.person.find("seniority"); his != him->seen.person.end())
        {
            senior += his->second;
            seniors += 1;
        }
        if (him->seen.weapon.grenades > 0)
        {
            grenades = 1;
            throw_rate = std::max(throw_rate, fact(him->seen.person, "grenade_rate", 1));
        }
        if (static_cast<double>(distance(him->seen.position, middle)) > set_.features.mates_radius)
            scattered += 1;
    }
    const double men = std::max(1.0, living);

    double strength = 0, worst = 0, hurt_sum = 0, danger = 0, known = 0;
    double nearest = -1, opening = 0, unaware = 0, sprung = 0, ability = 0, ability_known = 0, armored = 0;
    Facts learned; // of the enemies: what they do next and what they tend to do
    for (const EnemyPicture& enemy : unit.enemies)
    {
        strength += enemy.danger * enemy.threat.certainty * (1 - enemy.hurt * set_.features.hurt_weight);
        danger += enemy.danger;
        double weak = 0;
        for (const Weakness& one : enemy.weak)
            if (one.until > now)
                weak += one.strength * one.confidence;
        if (!enemy.weak_known)
            weak = std::max({enemy.reloading, enemy.healing, enemy.shield_broken});
        weak = clamp01(weak);
        hurt_sum += enemy.danger * std::max(enemy.hurt, enemy.weak_known ? weak : enemy.reloading);
        armored = std::max(armored, enemy.armored);
        worst = std::max(worst, enemy.threat.certainty);
        known += 1;
        const double away = static_cast<double>(distance(enemy.threat.position, middle));
        if (enemy.threat.certainty > 0 && (nearest < 0 || away < nearest))
            nearest = away;
        // Whoever reloads, heals or has just lost his shield does not shoot back well now. Whoever has nearly emptied
        // his magazine will have to reload, and it takes a while to get to him.
        const double expected = enemy.evidence * clamp01(1 - enemy.magazine / set_.features.reload_expected_below);
        opening += enemy.danger * std::max(weak, expected);
        const double sure = enemy.evidence * (enemy.ability_seen ? 1.0 : set_.features.unseen_ability);
        ability += enemy.danger * enemy.ability_ready * sure;
        ability_known += enemy.danger * sure;
        unaware += enemy.unaware ? enemy.danger : 0.0;
        for (const auto& [what, chance] : enemy.will)
            learned["will_" + what] += enemy.danger * chance;
        for (const auto& [what, share] : enemy.habits)
            learned["habit_" + what] += enemy.danger * share;
        const bool inside = reach > 0 && away <= set_.features.kill_zone * reach / men;
        if (enemy.visible && (inside || !enemy.unaware))
            sprung = 1;
    }
    unit.enemy_strength = strength;
    const double passed = unit.last_look < 0 ? 0.0 : now - unit.last_look;
    if (nearest >= 0 && unit.nearest >= 0 && passed > 0)
    {
        const double keep = std::exp2(-passed / set_.features.closing_half_life);
        unit.closing = unit.closing * keep + (unit.nearest - nearest) / passed * (1 - keep);
    }
    else if (nearest < 0)
        unit.closing = 0;
    unit.nearest = nearest;
    // The hunt begins when he starts to run and ends when he turns round.
    if (unit.closing < 0 && unit.chase_since < 0)
    {
        unit.chase_since = now;
        unit.chase_from = middle;
    }
    else if (unit.closing > 0)
        unit.chase_since = -1;

    Facts out = picture.world;
    out.try_emplace("cov", covers > 0 ? cover / covers : 0.0);
    const double inside = standoff > 0 && nearest >= 0 ? clamp01(1 - nearest / (standoff / men)) : 0.0;
    out["psh"] = clamp01(std::max(0.0, unit.closing) / set_.features.closing_speed + inside);
    out["fle"] = clamp01(std::max(0.0, -unit.closing) / set_.features.closing_speed);
    out["hrt"] = danger > 0 ? clamp01(hurt_sum / danger) : 0.0;
    const double own = able * (living > 0 ? health / men : 0.0);
    out["win"] = own + strength > 0 ? own / (own + strength) : 0.0;
    out["str"] = clamp01(living / std::max(1.0, group.full_strength)) * (living > 0 ? health / men : 0.0);
    out["bod"] = living + known > 0 ? living / (living + known) : 0.0;
    out["sta"] = able / men;
    out["mor"] = will / men;
    out["amo"] = clamp01(ammo / men);
    // Throws a minute, and none in the first seconds of a fight.
    const double throws =
        tuning(group.id, "grenade_rate", 0) * tuning(group.id, "grenade_scale", 1) * throw_rate;
    const bool may_throw = throws > 0 && unit.combat_since >= 0 &&
                           now - unit.combat_since >= tuning(group.id, "first_grenade_delay_s", 0) &&
                           now - unit.last_throw >= 60 / throws;
    out["grn"] = may_throw ? grenades : 0.0;
    out["opn"] = danger > 0 ? clamp01(opening / danger) : 0.0;
    out["una"] = danger > 0 ? clamp01(unaware / danger) : 0.0;
    out["hid"] = known > 0 ? clamp01(1 - noticed) : 0.0;
    out["sprung"] = sprung;
    // Nothing seen of any ability speaks neither for a plan nor against it.
    if (danger > 0 && ability_known > 0)
        out["abl"] = clamp01(ability / danger);
    for (const auto& [what, sum] : learned)
        out[what] = danger > 0 ? clamp01(sum / danger) : 0.0;
    // How far the odds lie below those at which this squad gives up.
    const double gives_up = tuning(group.id, "retreat_threshold", 0);
    out["rtr"] = known > 0 && gives_up > 0 ? clamp01((gives_up - out["win"]) / gives_up) : 0.0;
    const bool may_chase =
        unit.chase_since < 0 || (now - unit.chase_since <= tuning(group.id, "pursuit_s", kAnyNumber) &&
                                 static_cast<double>(distance(middle, unit.chase_from)) <=
                                     tuning(group.id, "pursuit_distance", kAnyNumber));
    out["pur"] = may_chase ? 1.0 : 0.0;
    out["inf"] = worst;
    out["hlp"] = machines / men;
    out["und"] = unit.last_hurt < 0 ? 1.0 : clamp01((now - unit.last_hurt) / set_.features.unseen_full);
    out["sct"] = scattered / men;
    out["bkp"] = unit.backup == 1 ? 1.0 : 0.0;
    out["friend"] = picture.friend_present ? 1.0 : 0.0;
    out["men"] = living;
    out["enemies"] = known;
    out["health"] = living > 0 ? health / men : 0.0;
    out["surrender"] = gives_in / men;
    out["armored"] = armored;
    // Missing while no enemy has such armor.
    for (const EnemyPicture& enemy : unit.enemies)
        if (enemy.heavy)
        {
            const double away = static_cast<double>(distance(middle, enemy.threat.position));
            const auto [nearer, first] = out.try_emplace("heavy_away", away);
            if (!first)
                nearer->second = std::min(nearer->second, away);
        }
    // Which part of the men brings what for a purpose, such as a weapon against armor.
    for (const auto& [what, count] : brought)
        out[what] = count / men;
    if (seniors > 0)
        out["seniority"] = senior / seniors;
    if (nearest >= 0)
        out["distance"] = nearest;
    if (reach > 0 && nearest >= 0)
        out["in_reach"] = nearest <= reach / men ? 1.0 : 0.0;
    for (const auto& [name, value] : unit.forced_features)
        out[name] = value;
    unit.features = std::move(out);
    const auto routes = unit.features.find("rts");
    unit.safe_route = routes == unit.features.end() || routes->second > 0;

    // Who has reached his spot, and who was driven off it.
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        Heard* const heard = him ? current(*him) : nullptr;
        if (!heard || heard->arrived >= 0 || heard->order.act_at > now)
            continue;
        const bool there = !heard->order.has_position ||
                           at_goal(him->seen.position, heard->order.position, set_.planning.arrive_radius);
        // What he throws has arrived when it goes off, not when he stands where it lands.
        if (there && (!heard->stays || (unit.run.burst_at >= 0 && now >= unit.run.burst_at)))
        {
            heard->arrived = now;
            if (heard->order.intent == kStealthIntent && heard->order.has_position)
                count_flank(group, member.who, him->seen.unnoticed, now);
            unit.tokens.drop(member.who, Token::move);
        }
    }
}

void Coordinator::pass_command(Group& group, Unit& unit, double now)
{
    const Handle candidate = group.next != kNoHandle ? group.next : SquadGroups::best_leader(group);
    const GroupMember* const next = group.find(candidate);
    const Man* const him = man_of(candidate);
    double delay = set_.tactics.command.assume_command;
    if (next && him)
        delay *= next->traits.ack_speed * him->mind.effect(set_.morale, now).reaction_time;
    const bool gap = group.command == CommandState::taking || group.command == CommandState::gap;
    const SuccessionStep step = groups_.succession(group, now, delay);
    switch (step.kind)
    {
    case SuccessionStep::Kind::none:
        return;
    case SuccessionStep::Kind::gap:
        kernel_->publish(report("squad.command_gap", group, kNoHandle, now));
        return;
    case SuccessionStep::Kind::chosen:
        kernel_->publish(report("squad.next_leader", group, step.who, now).set("delay", delay));
        return;
    case SuccessionStep::Kind::in_command:
        break;
    }
    kernel_->publish(report("squad.leader", group, step.who, now));
    if (gap)
        kernel_->publish(report("succession.taking_command", group, step.who, now));
    // The plan is still in everybody's head: it is repaired, not started over.
    unit.leader_down = unit.run.active && gap;
    unit.last_decision = -kAnyNumber;
    for (const GroupMember& member : group.members)
        if (Man* const mate = man_of(member.who); mate && member.believed_alive)
            mate->mind.somebody_commands(now);
}

void Coordinator::run_rally(Group& group, Unit& unit, double now)
{
    if (unit.rally_until < 0)
    {
        for (const GroupMember& member : group.members)
        {
            const Man* const caller = man_of(member.who);
            if (!caller || !member.believed_alive || caller->died_at >= 0 || !member.traits.can_rally ||
                now < caller->rally_free_at || caller->mind.is_broken())
                continue;
            for (const GroupMember& other : group.members)
            {
                const Man* const him = man_of(other.who);
                if (him && other.believed_alive && him->mind.state(now) == MoraleState::broken &&
                    static_cast<double>(distance(him->seen.position, caller->seen.position)) <=
                        member.traits.rally_radius)
                {
                    std::string ignored;
                    rally(group.id, member.who, now, ignored);
                    return;
                }
            }
        }
        return;
    }
    const GroupMember* const by = group.find(unit.rally_by);
    const Man* const caller = man_of(unit.rally_by);
    if (!by || !caller || caller->died_at >= 0 || caller->mind.is_broken())
    {
        unit.rally_until = -1;
        return;
    }
    if (now < unit.rally_until)
        return;
    unit.rally_until = -1;
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->mind.state(now) != MoraleState::broken)
            continue;
        const double away = static_cast<double>(distance(him->seen.position, caller->seen.position));
        if (away > by->traits.rally_radius)
            continue;
        // Full strength close by, falling to what is left at the edge.
        const double near_by =
            std::min(1.0, 1 + set_.features.rally_edge - away / std::max(1.0, by->traits.rally_radius));
        mood_changed(group, unit, member.who, *him,
                     him->mind.recover(set_.morale, by->traits.rally_strength * near_by, now,
                                       kernel_->stream("squad.morale", member.who)),
                     now);
    }
}

void Coordinator::check_alone(Group& group, Unit& unit, double now)
{
    // Only somebody who had mates can be the last of them.
    const bool one = group.living() == 1 && group.full_strength > 1;
    if (!one)
    {
        if (unit.alone)
            for (const GroupMember& member : group.members)
                if (Man* const him = man_of(member.who))
                    him->mind.last_survivor(false, now);
        unit.alone = false;
        unit.status_call = -kAnyNumber;
        return;
    }
    Handle who = kNoHandle;
    for (const GroupMember& member : group.members)
        if (member.believed_alive)
            who = member.who;
    Man* const him = man_of(who);
    if (!him || him->died_at >= 0)
        return;
    if (unit.status_call < 0 || (unit.alone && now - unit.status_call >= set_.morale.last_call_interval))
    {
        unit.status_call = now;
        kernel_->publish(report("status.call", group, who, now));
        return;
    }
    // Nobody answered him: now he believes it.
    if (!unit.alone && now - unit.status_call >= set_.morale.status_call)
    {
        unit.alone = true;
        him->mind.last_survivor(true, now);
        if (unit.state == "combat")
            unit.trigger = "last_survivor";
        kernel_->publish(report("casualty.last_survivor", group, who, now));
    }
}

void Coordinator::share_targets(Group& group, Unit& unit)
{
    std::vector<TargetView> targets;
    for (const EnemyPicture& enemy : unit.enemies)
        if (enemy.threat.certainty > 0)
            targets.push_back({enemy.threat.who, clamp01(enemy.danger * enemy.threat.certainty)});
    std::vector<ShooterView> men;
    std::vector<Man*> those;
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0 || him->target_forced)
            continue;
        ShooterView view_of;
        view_of.who = member.who;
        view_of.current = him->shot_at;
        // The base of fire is there to shoot, so it comes first when not all may.
        view_of.first = !him->fire.empty() && mode_named(him->fire) != FireMode::hold;
        for (const EnemyPicture& enemy : unit.enemies)
        {
            if (enemy.threat.certainty <= 0)
                continue;
            const double away = static_cast<double>(distance(enemy.threat.position, him->seen.position));
            const double reach = him->seen.weapon.reach;
            // The weapon's own figures and what he sees of the enemy decide; without them the nearer is the better.
            const auto odds = std::find_if(him->seen.odds.begin(), him->seen.odds.end(), [&](const ShotOdds& one) {
                return one.enemy == enemy.threat.who;
            });
            const bool blind = !enemy.visible || !him->seen.sees_enemy;
            const double hit = odds != him->seen.odds.end() ? odds->hit
                               : reach > 0 ? clamp01(1 - away / reach) * (blind ? set_.features.blind_share : 1.0)
                                           : 0.0;
            view_of.chance.push_back(hit * enemy.threat.certainty);
        }
        men.push_back(std::move(view_of));
        those.push_back(him);
    }
    TargetSettings how = set_.targets;
    how.shooters = shooter_share(group, unit);
    const std::vector<std::size_t> found = assign_targets(how, targets, men);
    for (std::size_t i = 0; i < those.size(); ++i)
        those[i]->shot_at = found[i] == kUnassigned ? kNoHandle : targets[found[i]].who;
}

void Coordinator::share_sectors(Group& group, Unit& unit, SquadWorld& world)
{
    std::vector<Watcher> men;
    std::vector<Man*> those;
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0 || him->sector_forced)
            continue;
        Watcher watcher;
        watcher.who = member.who;
        watcher.position = him->seen.position;
        watcher.facing = him->seen.facing;
        watcher.busy = him->seen.moving || him->seen.reloading || !him->fire.empty() ? 1.0 : 0.0;
        men.push_back(watcher);
        those.push_back(him);
        him->has_sector = false;
    }
    if (men.empty())
        return;
    const std::vector<Sector> sectors = world.sectors(group.id);
    const std::vector<std::size_t> found = cover_sectors(sectors, men, set_.features.sector_turn);
    for (std::size_t i = 0; i < those.size(); ++i)
        if (found[i] != kUnassigned)
        {
            those[i]->sector = sectors[found[i]].point;
            those[i]->has_sector = true;
        }
    (void)unit;
}

void Coordinator::share_answers(Group& group, double now)
{
    for (const ReadyAnswer& row : set_.ready)
    {
        std::vector<Candidate> men;
        std::vector<Man*> those;
        for (const GroupMember& member : group.members)
        {
            Man* const him = man_of(member.who);
            if (!him || !member.believed_alive || him->died_at >= 0)
                continue;
            std::string before;
            if (const auto had = him->duties.find(row.event); had != him->duties.end())
                before = had->second;
            him->duties.erase(row.event);
            // Who runs is no help, and who comes unseen stays unseen.
            const Heard* const heard = current(*him);
            if (him->mind.state(now) == MoraleState::broken || (heard && heard->order.intent == kStealthIntent))
                continue;
            Candidate man = candidate(member, *him, now);
            man.role = std::move(before);
            men.push_back(std::move(man));
            those.push_back(him);
        }
        const std::vector<std::size_t> found =
            cast_roles(row.cast, men, set_.planning.role_switch_margin);
        for (std::size_t i = 0; i < those.size(); ++i)
            if (found[i] != kUnassigned)
                those[i]->duties[row.event] = row.cast.roles[found[i]].name;
    }
}

bool Coordinator::assignment_of(Handle who, std::string_view event, Assignment& out) const
{
    const Man* const him = man_of(who);
    const Group* const group = him ? groups_.find(him->squad) : nullptr;
    const auto row = std::find_if(set_.ready.begin(), set_.ready.end(),
                                  [&](const ReadyAnswer& one) { return one.event == event; });
    if (!group || row == set_.ready.end())
        return false;
    const auto answers = [&](const Man& man) {
        const auto role = man.duties.find(event);
        const auto duty = role != man.duties.end() ? row->duties.find(role->second) : row->duties.end();
        return duty != row->duties.end() && duty->second.answers;
    };
    // Telling him to leave it to the others is only right while there is another who does it.
    const bool shared = std::any_of(group->members.begin(), group->members.end(), [&](const GroupMember& member) {
        const Man* const man = man_of(member.who);
        return man && member.believed_alive && man->died_at < 0 && answers(*man);
    });
    if (!shared)
        return false;
    out = Assignment{};
    out.answers = answers(*him);
    return true;
}

const std::string& Coordinator::fire_of(const Unit& unit, const Man& him) const
{
    if (!unit.forced_fire.empty())
        return unit.forced_fire;
    if (him.errand.until > now() && !him.errand.fire.empty())
        return him.errand.fire;
    for (const ReadyAnswer& row : set_.ready)
    {
        const auto role = him.duties.find(row.event);
        if (role == him.duties.end() || row.when.empty() || !passes(row.when, unit.features))
            continue;
        if (const auto duty = row.duties.find(role->second); duty != row.duties.end() && !duty->second.fire.empty())
            return duty->second.fire;
    }
    return him.fire;
}

void Coordinator::run_fire(Group& group, Unit& unit, double now)
{
    FireMode wanted = FireMode::hold;
    unit.shooters.clear();
    for (const GroupMember& member : group.members)
    {
        const Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0)
            continue;
        const FireMode mode = mode_named(fire_of(unit, *him));
        const Heard* const heard = current(*him);
        if (mode == FireMode::hold || (heard && heard->order.act_at > now))
            continue;
        // The heaviest fire anybody was told to give sets the pace.
        wanted = std::max(wanted, mode);
        Shooter shooter;
        shooter.who = member.who;
        shooter.burst = him->seen.weapon.burst_seconds();
        shooter.rest = him->seen.weapon.burst_rest;
        for (const EnemyPicture& enemy : unit.enemies)
            if (enemy.threat.who == him->shot_at && him->shot_at != kNoHandle)
            {
                shooter.target = enemy.threat.who;
                shooter.aim = !enemy.visible && enemy.has_aim ? enemy.aim : enemy.threat.position;
                shooter.has_aim = true;
            }
        // Enough others are on every enemy. He may still keep a place under fire where somebody is thought to be.
        if (!shooter.has_aim && mode != FireMode::aimed && him->seen.weapon.suppresses > 0)
            for (const EnemyPicture& enemy : unit.enemies)
                if (!enemy.visible && enemy.has_aim &&
                    (!shooter.has_aim || distance(enemy.aim, him->seen.position) <
                                             distance(shooter.aim, him->seen.position)))
                {
                    shooter.aim = enemy.aim;
                    shooter.has_aim = true;
                }
        const bool in_place = !heard || !heard->order.has_position || heard->arrived >= 0 || !him->seen.moving;
        shooter.can_fire = shooter.has_aim && in_place && him->seen.can_act && !him->seen.reloading &&
                           !him->seen.lane_blocked && him->seen.ammo > set_.tactics.command.empty_below &&
                           him->mind.effect(set_.morale, now).may_attack &&
                           (him->seen.sees_enemy || (mode != FireMode::aimed && him->seen.weapon.suppresses > 0));
        unit.shooters.push_back(shooter);
    }
    if (wanted == FireMode::hold)
    {
        unit.fire.stop();
        return;
    }
    unit.fire.begin(wanted, now);
    unit.fire.update(set_.fire, unit.shooters, now, kernel_->stream("squad.fire", group.id));
    if (unit.fire.mode() != FireMode::aimed && unit.fire.silent(now) <= 0)
        unit.last_down = now;
    if (unit.fire.keeps_bound())
        return;
    // Men who reload or lose sight for a moment open and close the same gap many times. It is told once.
    const bool told = now - unit.last_gap < set_.tactics.command.fire_gap_settle;
    unit.last_gap = now;
    if (!told)
        kernel_->publish(report("squad.fire_gap", group, group.leader, now)
                             .set("shooters", static_cast<double>(unit.shooters.size()))
                             .set("bound", unit.fire.bound()));
}

// ---- the plan

Facts Coordinator::extra_worth(const Unit& unit) const
{
    Facts out = unit.plan_bias;
    for (const auto& [plan, worth] : unit.worth)
        out[plan] += worth * set_.lookahead.weight;
    return out;
}

double Coordinator::progress(const Unit& unit, double now) const
{
    const PlanTemplate* const plan = set_.planning.plan(unit.run.plan);
    if (!unit.run.active || !plan || plan->steps.empty() || unit.run.step >= plan->steps.size())
        return 0;
    const double expected = std::max(0.001, plan->steps[unit.run.step].expected * span(unit, plan->steps[unit.run.step]));
    const double part = clamp01((now - unit.run.step_begun - unit.run.excused) / expected);
    return (static_cast<double>(unit.run.step) + part) / static_cast<double>(plan->steps.size());
}

PlanQuestion Coordinator::question(const Group& group, const Unit& unit, const Facts& extra, double now) const
{
    PlanQuestion ask;
    ask.facts = &unit.features;
    ask.extra = &extra;
    ask.state = unit.state;
    ask.men = hands(group, false, now);
    ask.aggression = group.aggression;
    ask.skill = skill(group);
    ask.running = unit.run.active ? std::string_view(unit.run.plan) : std::string_view();
    ask.progress = progress(unit, now);
    ask.now = now;
    ask.commitment = tuning(group.id, "commitment_scale", 1);
    const SquadId id = group.id;
    ask.tuning = [this, id](std::string_view key) { return tuning(id, key, 1); };
    const Facts* const learned = &unit.learned;
    ask.learned = [learned](std::string_view plan) {
        const auto found = learned->find(plan);
        return found != learned->end() ? found->second : 1.0;
    };
    return ask;
}

void Coordinator::run_plan(Group& group, Unit& unit, SquadWorld& world, double now)
{
    const double passed = unit.last_look < 0 ? 0.0 : now - unit.last_look;
    const bool led = commanded(group, now);
    double broken = 0;
    for (const GroupMember& member : group.members)
        if (const Man* const him = man_of(member.who);
            him && member.believed_alive && him->mind.state(now) == MoraleState::broken)
            broken += 1;
    const double share = broken / std::max(1.0, static_cast<double>(group.living()));
    const double bound = led ? set_.morale.collapse_share : set_.morale.collapse_share_leaderless;
    const bool collapse = broken > 0 && share >= bound;
    if (collapse && !unit.collapsed)
    {
        unit.collapsed = true;
        unit.standing_until = -1;
        kernel_->publish(report("squad.collapse", group, group.leader, now).set("broken_share", share));
        std::string ignored;
        break_contact(group.id, now, ignored);
    }
    else if (!collapse)
        unit.collapsed = false;

    if (unit.run.active && !led && !unit.collapsed)
        unit.run.excused += passed;
    if (!led && !unit.collapsed && !unit.run.forced)
        return;

    // Orders from above stand until they run out or contact makes them void.
    if (unit.standing_until > now)
    {
        if (unit.state != "combat" || unit.standing_priority > 0)
            return;
        unit.standing_until = -1;
    }

    // What a plan lies in wait for does not break it off.
    if (const PlanTemplate* const waiting = unit.run.active ? set_.planning.plan(unit.run.plan) : nullptr;
        waiting && !waiting->awaits.empty() && waiting->awaits == unit.trigger)
        unit.trigger.clear();

    if (!unit.trigger.empty())
    {
        // More than 1 way to answer it: how often each is taken is a matter of the squad's aggression.
        const PlanTemplate* plan = nullptr;
        double all = 0;
        Random& dice = kernel_->stream("squad.plan", group.id);
        const std::string trigger = std::exchange(unit.trigger, {});
        for (const PlanTemplate* way : set_.planning.triggered(trigger))
        {
            double weight = way->pick.empty() ? 1.0 : std::max(0.0, tuning(group.id, way->pick, 0));
            for (const auto& [name, curve] : way->pick_curves)
                if (const auto known = unit.features.find(name); known != unit.features.end())
                    weight *= std::max(0.0, curve.at(known->second));
            if (unit.passed_over.count(way->id) > 0)
                weight = 0;
            if (way && size_roles(*way, hands(group, way->withdraws, now)).empty())
                way = way->solo.empty() ? nullptr : set_.planning.plan(way->solo);
            if (!way || weight <= 0)
                continue;
            all += weight;
            if (!plan || dice.range(0, all) < weight)
                plan = way;
        }
        // The moment may have passed before anybody could give the word.
        if (plan && plan->in_state(unit.state) && !unit.run.forced &&
            !size_roles(*plan, hands(group, plan->withdraws, now)).empty())
        {
            start_plan(group, unit, *plan, false, now);
            unit.run.trigger = trigger;
        }
        else if (unit.run.active && unit.passed_over.count(unit.run.plan) > 0)
            stop_plan(group, unit, "failed", now);
    }

    const PlanTemplate* running = unit.run.active ? set_.planning.plan(unit.run.plan) : nullptr;
    // A squad without a plan thinks about it once per decision, not once per look.
    const bool may_ask = now - unit.last_decision >= set_.tactics.command.decision;
    if (running && unit.run.issued)
        keep_together(group, unit, now);
    if (running && !unit.run.forced && !passes(running->keeps, unit.features))
    {
        stop_plan(group, unit, "pointless", now);
        running = nullptr;
    }
    if (running && unit.run.issued)
    {
        if (now - unit.last_decision < set_.tactics.command.decision)
            return;
        unit.last_decision = now;
        if (step_done(group, unit, running->steps[unit.run.step], now))
            next_step(group, unit, *running, now);
        else
        {
            const std::string failure(find_failure(set_.planning, watch_step(group, unit, *running, now)));
            if (!failure.empty() && !repair_step(group, unit, *running, failure, now))
            {
                unit.memory.failed(unit.run.plan, now);
                stop_plan(group, unit, failure, now);
            }
        }
        running = unit.run.active ? set_.planning.plan(unit.run.plan) : nullptr;
    }

    // Is there something better? Not in the middle of a plan, unless the picture has changed a lot.
    bool ask = !running && may_ask;
    // A plan that has outlived the state it was made for sees its last steps through.
    if (running && unit.run.issued && !unit.run.forced && running->trigger.empty() && running->in_state(unit.state))
    {
        ask = progress(unit, now) >= set_.planning.commit_share;
        for (const PlanWeight& line : running->weights)
            if (std::abs(fact(unit.features, line.feature) - fact(unit.chosen_features, line.feature)) >=
                set_.planning.feature_jump)
                ask = true;
    }
    if (ask && led)
    {
        unit.last_decision = now;
        unit.learned.clear();
        for (const PlanTemplate& plan : set_.planning.plans)
            if (const double worth = world.learned(group.id, plan.id); worth != 1)
                unit.learned[plan.id] = worth;
        look_ahead(group, unit, world, now);
        const Facts extra = extra_worth(unit);
        const PlanTemplate* const best = choose_plan(set_.planning, question(group, unit, extra, now), unit.memory,
                                                     kernel_->stream("squad.plan", group.id));
        unit.chosen_features = unit.features;
        if (best && best != running)
        {
            start_plan(group, unit, *best, false, now);
            running = best;
        }
    }
    if (running && unit.run.active && !unit.run.issued)
    {
        // Until its moment comes everybody goes on with what he was doing: the base of fire keeps firing.
        const PlanStep& step = running->steps[unit.run.step];
        unit.run.waits = !step.go.empty() && now - unit.run.step_begun < step.patience &&
                         !passes(step.go, step_facts(group, unit, step, now));
        if (unit.run.waits)
            return;
        unit.run.step_begun = now;
        unit.run.excused = 0;
        issue_step(group, unit, *running, world, now);
    }
}

void Coordinator::keep_together(Group& group, Unit& unit, double now)
{
    if (unit.run.together.empty())
        return;
    double meet = 0;
    bool waiting = false;
    for (const Starting& one : unit.run.together)
    {
        const Man* const him = man_of(one.who);
        const Heard* const heard = him && him->died_at < 0 ? current(*him) : nullptr;
        if (!heard || heard->order.id != one.order || heard->answer == Answer::refused ||
            heard->answer == Answer::failed || (heard->arrived >= 0 && !one.stays))
            continue;
        double there = heard->order.act_at + one.travel;
        if (heard->order.act_at > now)
            waiting = true;
        else if (one.stays)
            there = unit.run.burst_at >= 0 ? unit.run.burst_at : now + one.travel;
        else if (one.away > 0)
            // As long as he has been on the way he shows how fast he really is by what is left of it.
            there = now + one.travel * std::min(1.0, static_cast<double>(distance(
                                                         him->seen.position, heard->order.position)) / one.away);
        meet = std::max(meet, there - one.lead);
    }
    if (unit.run.meet < 0)
        unit.run.meet = meet;
    if (!waiting || meet <= unit.run.meet + set_.planning.sync_window)
        return;
    const double late = meet - unit.run.meet;
    unit.run.meet = meet;
    unit.run.travel += late;
    for (const Starting& one : unit.run.together)
    {
        Man* const him = man_of(one.who);
        Heard* const heard = him ? current(*him) : nullptr;
        if (!heard || heard->order.id != one.order || heard->order.act_at <= now)
            continue;
        const double start = std::max(heard->order.act_at, meet + one.lead - one.travel);
        if (heard->order.expires > 0)
            heard->order.expires += start - heard->order.act_at;
        heard->order.act_at = start;
    }
    Event event = report("squad.waits", group, group.leader, now);
    event.set("seconds", late).set("plan", std::string_view(unit.run.plan));
    kernel_->publish(std::move(event));
}

void Coordinator::count_flank(const Group& group, Handle who, bool success, double now) const
{
    Event event = report("squad.flank", group, who, now);
    event.set("success", success ? 1.0 : 0.0);
    kernel_->publish(std::move(event));
}

void Coordinator::look_ahead(const Group& group, Unit& unit, SquadWorld& world, double now)
{
    if (unit.playing || unit.state != "combat" || now - unit.played_at < set_.lookahead.seconds)
        return;
    const Facts none;
    std::vector<PlayedPlan> plans;
    for (const PlanScore& score : rank_plans(set_.planning, question(group, unit, none, now), unit.memory))
    {
        PlayedPlan played;
        played.plan = score.plan;
        played.men = static_cast<double>(group.living());
        played.enemy = unit.enemy_strength;
        double fires = 0, all = 0;
        for (const PlanRole& role : score.plan->roles)
        {
            all += role.weight;
            if (role.fires)
                fires += role.weight;
        }
        played.fire_share = all > 0 ? fires / all : 0.0;
        plans.push_back(played);
    }
    if (plans.empty())
        return;
    unit.playing = true;
    unit.played_at = now;
    PlayedGround ground;
    if (!world.ground(group.id, ground))
        ground = {};
    unit.lookahead.begin(set_.lookahead, std::move(plans), std::move(ground));
    const std::uint32_t serial = ++unit.serial;
    const SquadId id = group.id;
    // By then the fight is a different one and is played again.
    const double deadline = now + set_.lookahead.seconds;
    Item item;
    item.about = id;
    item.deadline = deadline;
    const auto play = [this, id, serial, deadline] {
        Unit* const own = unit_of(id);
        if (!own || own->serial != serial)
            return true;
        // Too late: no answer is better than one about a fight that is over, and the next one may begin.
        if (kernel_->now() > deadline)
        {
            own->worth.clear();
            own->playing = false;
            return true;
        }
        if (!own->lookahead.step(kernel_->stream("squad.lookahead", id)))
            return false;
        own->worth.clear();
        for (const PlayedPlan& played : own->lookahead.results())
            own->worth[played.plan->id] = played.worth;
        own->playing = false;
        return true;
    };
    kernel_->add_job("squad", 0, play, item);
}

void Coordinator::start_plan(Group& group, Unit& unit, const PlanTemplate& plan, bool forced, double now)
{
    if (unit.run.active)
        stop_plan(group, unit, "replaced", now);
    unit.run = Run{};
    unit.run.plan = plan.id;
    unit.run.begun = now;
    unit.run.active = true;
    unit.run.forced = forced;
    unit.memory.used(plan.id);
    unit.chosen_features = unit.features;
    staff_plan(group, unit, plan, false);
    enter_step(group, unit, now);
    Event event = report("squad.plan", group, group.leader, now);
    event.set("plan", std::string_view(plan.id)).set("men", static_cast<double>(group.living()));
    event.set("forced", forced ? 1.0 : 0.0);
    kernel_->publish(std::move(event));
}

void Coordinator::stop_plan(Group& group, Unit& unit, std::string_view why, double now)
{
    if (!unit.run.active)
        return;
    Event event = report("squad.plan_end", group, group.leader, now);
    event.set("plan", std::string_view(unit.run.plan)).set("reason", why);
    kernel_->publish(std::move(event));
    // Whoever was still on his way to come unseen did not make it.
    if (why != "done")
        for (const GroupMember& member : group.members)
            if (const Man* const him = man_of(member.who))
                if (const Heard* const heard = current(*him);
                    heard && heard->arrived < 0 && heard->order.plan == unit.run.plan && heard->order.has_position &&
                    heard->order.intent == kStealthIntent && heard->answer != Answer::refused)
                    count_flank(group, member.who, false, now);
    unit.run = Run{};
    // What they were told stays theirs until somebody says something else.
    for (const GroupMember& member : group.members)
        if (Man* const him = man_of(member.who))
        {
            him->role.clear();
            him->fire.clear();
            him->element = 0;
        }
}

void Coordinator::enter_step(Group& group, Unit& unit, double now)
{
    unit.run.step_begun = now;
    unit.run.excused = 0;
    unit.run.strength = static_cast<double>(group.living());
    unit.run.variant = 0;
    unit.run.tries = 0;
    unit.run.stretch = 0;
    unit.run.travel = 0;
    unit.run.issued = false;
    unit.run.waits = false;
    unit.run.together.clear();
    unit.run.meet = -1;
    unit.base_lost_since = unit.pinned_since = unit.contact_lost_since = unit.quiet_since = -1;
    unit.morale_broke = unit.leader_down = unit.helper_lost = unit.surprised = false;
    unit.route_blocked = unit.cover_spoiled = false;
}

void Coordinator::next_step(Group& group, Unit& unit, const PlanTemplate& plan, double now)
{
    ++unit.run.step;
    if (unit.run.step >= plan.steps.size())
    {
        if (!plan.repeats)
        {
            stop_plan(group, unit, "done", now);
            return;
        }
        unit.run.step = 0;
    }
    enter_step(group, unit, now);
    if (kernel_->wanted("squad.step"))
    {
        Event event = report("squad.step", group, group.leader, now);
        event.set("plan", std::string_view(plan.id)).set("step", std::string_view(plan.steps[unit.run.step].id));
        kernel_->publish(std::move(event));
    }
}

Candidate Coordinator::candidate(const GroupMember& member, const Man& him, double now) const
{
    const MoraleEffect effect = him.mind.effect(set_.morale, now);
    Candidate man;
    man.who = member.who;
    man.weapon = him.seen.weapon;
    man.weapon.mechanical = member.traits.mechanical ? 1.0 : 0.0;
    man.health = him.seen.health;
    man.rank = member.traits.rank;
    man.noticed = him.seen.noticed;
    man.person = him.seen.person;
    man.person["will"] = effect.will;
    man.may_attack = effect.may_attack;
    man.may_advance = effect.may_advance && him.seen.health >= set_.tactics.command.wounded_below;
    return man;
}

void Coordinator::staff_plan(Group& group, Unit& unit, const PlanTemplate& plan, bool swap)
{
    std::vector<Candidate> men;
    std::vector<Man*> those;
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0)
            continue;
        him->seat = 0;
        // Somebody who runs does not take part; what gets everybody out is for him too.
        if (!plan.withdraws && him->mind.state(now()) == MoraleState::broken)
        {
            him->role.clear();
            him->fire.clear();
            him->element = 0;
            continue;
        }
        Candidate man = candidate(member, *him, now());
        // For a swap the men keep out of the part they had.
        man.role = him->role;
        men.push_back(std::move(man));
        those.push_back(him);
    }
    const double margin = swap ? -set_.planning.swap_margin : set_.planning.role_switch_margin;
    const std::vector<std::size_t> found = cast_roles(plan, men, margin);
    std::vector<int> seats(plan.roles.size(), 0);
    for (std::size_t i = 0; i < those.size(); ++i)
    {
        const bool has = found[i] != kUnassigned;
        those[i]->role = has ? plan.roles[found[i]].name : std::string();
        those[i]->element = has ? static_cast<int>(found[i]) + 1 : 0;
        those[i]->seat = has ? seats[found[i]]++ : 0;
        those[i]->fire.clear();
    }
    (void)unit;
}

void Coordinator::issue_step(Group& group, Unit& unit, const PlanTemplate& plan, SquadWorld& world, double now)
{
    struct Going
    {
        Handle who = kNoHandle;
        Man* him = nullptr;
        PlaceFound found;
        bool has = false;
        double wait = 0;
    };
    const PlanStep& step = plan.steps[unit.run.step];
    unit.run.issued = true;
    unit.last_decision = now;
    const EnemyPicture* worst = nullptr;
    for (const EnemyPicture& enemy : unit.enemies)
        if (!worst || enemy.danger * enemy.threat.certainty > worst->danger * worst->threat.certainty)
            worst = &enemy;

    const auto filled = [&](std::string_view role) {
        for (const GroupMember& member : group.members)
            if (const Man* const him = man_of(member.who); him && member.believed_alive && him->role == role)
                return true;
        return false;
    };
    const auto ordered = [&](std::string_view role) {
        return std::any_of(step.orders.begin(), step.orders.end(),
                           [&](const StepOrder& order) { return order.role == role; });
    };
    std::vector<std::vector<Going>> parts;
    for (const StepOrder& order : step.orders)
    {
        // Work of a role nobody fills goes to the one it merges into, when that has nothing to do itself.
        std::string role = order.role;
        if (const PlanRole* const own = plan.role(role);
            own && !filled(role) && !own->merges_into.empty() && !ordered(own->merges_into))
            role = own->merges_into;
        std::vector<Going> part;
        for (const GroupMember& member : group.members)
        {
            Man* const him = man_of(member.who);
            if (!him || !member.believed_alive || him->died_at >= 0 || him->role != role)
                continue;
            Going going;
            going.who = member.who;
            going.him = him;
            going.wait = order.lead;
            if (!order.place.empty())
            {
                reserved_.release_purpose(member.who, kPlanPurpose);
                PlaceWish wish;
                wish.squad = group.id;
                wish.who = member.who;
                wish.place = order.place;
                wish.role = order.role;
                wish.verb = order.verb;
                wish.element = him->element;
                wish.seat = him->seat;
                wish.variant = unit.run.variant;
                wish.from = him->seen.position;
                if (worst)
                {
                    wish.threat = worst->threat;
                    wish.has_threat = true;
                }
                if (const PlanRole* const own = plan.role(order.role); own && own->keeps_distance)
                    wish.least = own_distance(*him);
                wish.taken = reserved_.taken(member.who, now);
                going.has = world.place(wish, going.found) && far_enough(wish, going.found) &&
                            reserve_way(member.who, going.found, kPlanPurpose, static_cast<int>(member.traits.rank),
                                        now, now + going.found.travel + step.expected * span(unit, step) +
                                                 set_.tactics.command.order_life);
                if (going.has)
                    unit.run.travel = std::max(unit.run.travel, going.found.travel);
            }
            part.push_back(std::move(going));
        }
        parts.push_back(std::move(part));
    }

    // Everybody who has to arrive together starts so that he does.
    std::vector<Mover> movers;
    for (std::size_t i = 0; i < parts.size(); ++i)
        if (step.orders[i].together)
            for (const Going& going : parts[i])
                movers.push_back({going.has ? going.found.travel : 0.0, step.orders[i].lead});
    const Schedule schedule = time_arrival(movers, set_.planning.sync_window);
    std::size_t at = 0;
    for (std::size_t i = 0; i < parts.size(); ++i)
        if (step.orders[i].together)
            for (Going& going : parts[i])
                going.wait = schedule.start[at++];

    std::size_t asked = 0, placed = 0;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        const StepOrder& line = step.orders[i];
        if (parts[i].empty())
            continue;
        std::uint64_t first = 0;
        std::size_t news = 0;
        for (Going& going : parts[i])
        {
            Order order;
            order.issuer = group.leader;
            order.verb = going.has && !going.found.verb.empty() ? going.found.verb : line.verb;
            order.plan = plan.id;
            order.step = step.id;
            order.role = going.him->role;
            order.fallback = line.fallback;
            order.place = line.place;
            order.intent = line.intent;
            order.purpose = line.purpose;
            order.wait_for_token = line.token || (step.needs_cover_fire && !line.place.empty() && line.fire.empty());
            order.target = going.him->shot_at;
            if (!line.place.empty())
                ++asked;
            if (going.has)
                ++placed;
            if (going.has && !going.found.stays)
            {
                order.position = going.found.position;
                order.has_position = true;
            }
            if (going.has && going.found.has_watch)
            {
                order.watch = going.found.watch;
                order.has_watch = true;
                order.at_watch = going.found.stays;
            }
            else if (going.him->has_sector)
            {
                order.watch = going.him->sector;
                order.has_watch = true;
            }
            else if (worst)
            {
                order.watch = worst->threat.position;
                order.has_watch = true;
            }
            order.expires = now + going.found.travel +
                            step.expected * span(unit, step) * (1 + unit.run.stretch) + set_.tactics.command.order_life;
            going.him->fire = line.fire;
            const std::uint64_t id = hand_order(group, unit, going.who, *going.him, std::move(order),
                                                going.has ? &going.found : nullptr, plan.withdraws, going.wait, now);
            if (first == 0)
                first = id;
            news += id != 0 && going.him->orders.back().news ? 1 : 0;
            const Heard* const heard = current(*going.him);
            if (!heard || heard->answer == Answer::refused)
                continue;
            if (going.has && going.found.stays)
                unit.run.burst_at = heard->order.act_at + going.found.travel;
            if (line.together)
                unit.run.together.push_back(
                    {going.who, id, going.has ? going.found.travel : 0.0, line.lead,
                     going.has ? static_cast<double>(distance(going.found.position, going.him->seen.position)) : 0.0,
                     going.has && going.found.stays});
        }
        const Going& lead = parts[i].front();
        if (!line.scene.empty())
        {
            // The leading man first.
            std::string men;
            for (const Going& going : parts[i])
                men += (men.empty() ? "" : " ") + std::to_string(going.who);
            Event scene = report("squad.scene", group, group.leader, now);
            scene.subject = worst ? worst->threat.who : kNoHandle;
            if (lead.has)
                scene.at(lead.found.position);
            scene.set("use", std::string_view(line.scene)).set("men", std::string_view(men));
            scene.set("placed", lead.has ? 1.0 : 0.0).set("plan", std::string_view(plan.id));
            kernel_->publish(std::move(scene));
        }
        Event event = report("order." + line.verb, group, group.leader, now);
        event.subject = lead.who;
        if (lead.has)
            event.at(lead.found.position);
        event.set("id", static_cast<double>(first)).set("count", static_cast<double>(parts[i].size()));
        event.set("news", static_cast<double>(news)).set("target", static_cast<double>(lead.him->shot_at));
        event.set("role", std::string_view(line.role)).set("place", std::string_view(line.place));
        event.set("intent", std::string_view(line.intent));
        event.set("plan", std::string_view(plan.id)).set("step", std::string_view(step.id));
        kernel_->publish(std::move(event));
    }
    if (asked > 0 && placed == 0)
        unit.route_blocked = true;
    // Smoke, a scan and the like come from whoever has it; the parts of the plan stay as they are.
    for (const StepUse& use : step.uses)
    {
        if (!passes(use.when, unit.features) || (!worst && use.at != "squad"))
            continue;
        const Vec3 middle = group.centre();
        const Vec3 threat = !worst ? middle : worst->has_aim ? worst->aim : worst->threat.position;
        Event event = report("squad.ordnance", group, group.leader, now);
        event.subject = worst ? worst->threat.who : kNoHandle;
        event.at(use.at == "squad" ? middle : use.at == "between" ? lerp(middle, threat, 0.5f) : threat);
        event.set("purpose", std::string_view(use.purpose)).set("plan", std::string_view(plan.id));
        kernel_->publish(std::move(event));
    }
}

bool Coordinator::goes_on(const Heard& last, const Order& next, double now) const
{
    const Order& old = last.order;
    if (last.answer == Answer::refused || last.answer == Answer::failed || (old.expires > 0 && old.expires <= now))
        return false;
    return old.verb == next.verb && old.place == next.place && old.intent == next.intent &&
           old.has_position == next.has_position &&
           (!old.has_position ||
            at_goal(old.position, next.position, set_.planning.arrive_radius));
}

bool Coordinator::reserve_way(Handle who, const PlaceFound& found, std::string_view purpose, int priority, double now,
                              double until)
{
    Reservation wanted;
    wanted.holder = who;
    wanted.purpose = std::string(purpose);
    wanted.from = now;
    wanted.until = until;
    wanted.priority = priority;
    if (!found.resource.empty())
    {
        wanted.resource = found.resource;
        wanted.blocks = found.blocks;
        if (!reserve(wanted, now, nullptr))
            return false;
    }
    // Nobody else takes the same line until he is off it.
    wanted.blocks.clear();
    wanted.until = now + found.travel;
    for (const std::string& line : found.lines)
    {
        wanted.resource = line;
        if (!reserve(wanted, now, nullptr))
        {
            reserved_.release_purpose(who, purpose);
            return false;
        }
    }
    return true;
}

std::uint64_t Coordinator::hand_order(Group& group, Unit& unit, Handle who, Man& him, Order order,
                                      const PlaceFound* place, bool must, double wait, double now)
{
    const CommandSettings& how = set_.tactics.command;
    const GroupMember* const member = group.find(who);
    if (!member)
        return 0;
    const TraitRow& traits = member->traits;
    const MoraleEffect effect = him.mind.effect(set_.morale, now);
    const MoraleState state = him.mind.state(now);
    Random& dice = kernel_->stream("squad.order", who);
    const auto reaction = [&] {
        return dice.range(how.reaction_low, how.reaction_high) * traits.ack_speed *
               tuning(group.id, "order_time_scale", 1) * effect.reaction_time;
    };
    order.id = ++last_order_;
    order.squad = group.id;
    order.addressee = who;
    order.issued = now;
    // He decided it himself, so nobody has to tell him.
    order.act_at = now + std::max(0.0, wait) + how.speak_latency + (order.issuer == who ? 0.0 : reaction());
    // What he was ready for needs no word, only his own readiness.
    if (order.prepared)
        order.act_at = now + dice.range(how.prepared_low, how.prepared_high) * traits.ack_speed *
                                 tuning(group.id, "order_time_scale", 1) * effect.reaction_time;
    const bool own = his_own(order);
    order.exposure_budget = tuning(group.id, "exposure_budget_s", how.exposure_budget) * effect.exposure;

    Heard heard;
    heard.answer = Answer::accepted;
    heard.stays = place && place->stays;
    // A plan that goes on hands out the same orders again. He has to hold a fresh one, but nobody needs to say it.
    heard.news = order.issuer != who && (him.orders.empty() || !goes_on(him.orders.back(), order, now));
    std::string reason;
    if (!must && traits.has_morale)
    {
        if (state == MoraleState::broken && !him.mind.fights_back())
            reason = "broken";
        else if (moves(place) && state == MoraleState::pinned)
            reason = "pinned";
        else if (moves(place) && unit.state == "combat")
        {
            const double risk = place->exposed / std::max(0.001, order.exposure_budget) *
                                (1 + how.comply_risk_suppression * him.mind.suppression(set_.morale, now));
            const GroupMember* const issuer = group.find(order.issuer);
            // The word of a man who can rally others weighs more.
            const double word = issuer ? how.comply_issuer_acting +
                                             issuer->traits.rally_strength * how.comply_confidence_gain
                                       : how.comply_issuer_none;
            const double will = traits.compliance * effect.will *
                                (how.comply_health_floor + (1 - how.comply_health_floor) * him.seen.health) *
                                (1 + how.comply_confidence_gain * him.mind.confidence(set_.morale, now)) * word;
            const double follows = clamp01(will * how.comply_curve.at(risk));
            if (risk > how.comply_free_risk && !dice.chance(follows))
            {
                if (dice.chance(how.delay_share))
                {
                    heard.answer = Answer::delayed;
                    order.act_at += dice.range(how.delay_low, how.delay_high);
                }
                else if (issuer && order.issuer != who && dice.chance(clamp01(follows * how.insist_gain)))
                {
                    // The leader says it again, and this time he goes.
                    heard.answer = Answer::delayed;
                    Event again = report("order." + order.verb, group, order.issuer, order.act_at);
                    again.subject = who;
                    again.set("id", static_cast<double>(order.id)).set("insists", 1.0);
                    again.set("target", static_cast<double>(order.target));
                    kernel_->publish_at(order.act_at, std::move(again));
                    order.act_at += how.speak_latency + reaction();
                }
                else
                    reason = place->safe ? "too_dangerous" : "no_safe_route";
            }
        }
    }
    const bool refused = !reason.empty();
    if (refused)
    {
        heard.answer = Answer::refused;
        reserved_.release_purpose(who, own ? kErrandPurpose : kPlanPurpose);
        if (!own)
            him.fire.clear();
        if (unit.run.active && !own)
            (reason == "no_safe_route" ? unit.route_blocked : unit.morale_broke) = true;
    }
    if (order.expires > 0)
        order.expires = std::max(order.expires, order.act_at + how.order_life);

    const std::uint64_t id = order.id;
    const double act_at = order.act_at;
    Event answer = report(refused ? "cannot_comply." + reason
                          : moves(place) ? std::string("acknowledge.moving")
                                         : std::string("acknowledge.plain"),
                          group, who, act_at);
    answer.subject = order.issuer;
    answer.set("id", static_cast<double>(id)).set("verb", std::string_view(order.verb));
    answer.set("target", static_cast<double>(order.target));
    if (order.has_position)
        answer.at(order.position);
    answer.set("delayed", heard.answer == Answer::delayed ? 1.0 : 0.0).set("news", heard.news ? 1.0 : 0.0);
    if (order.issuer != who)
        kernel_->publish_at(act_at, std::move(answer));
    if (!refused)
    {
        Event active = report("squad.order_active", group, who, act_at);
        active.subject = order.target;
        active.set("id", static_cast<double>(id)).set("verb", std::string_view(order.verb));
        active.set("role", std::string_view(order.role)).set("intent", std::string_view(order.intent));
        kernel_->publish_at(act_at, std::move(active));
    }

    // Until he has heard the new one he goes on with the last he follows; anything between is void. An errand comes on
    // top of what he was told, also of what he has not heard yet.
    std::vector<Heard> kept;
    if (own)
        std::copy_if(him.orders.begin(), him.orders.end(), std::back_inserter(kept), [](const Heard& old) {
            return !his_own(old.order) && old.answer != Answer::refused && old.answer != Answer::failed;
        });
    else if (!refused)
        him.errand = Errand{};
    for (auto old = him.orders.rbegin(); !own && old != him.orders.rend(); ++old)
        if (old->order.act_at <= now && old->answer != Answer::refused && old->answer != Answer::failed)
        {
            kept.push_back(*old);
            break;
        }
    heard.order = std::move(order);
    kept.push_back(std::move(heard));
    him.orders = std::move(kept);
    return id;
}

double Coordinator::span(const Unit& unit, const PlanStep& step)
{
    const auto wary = step.lingers ? unit.features.find("wary") : unit.features.end();
    return wary != unit.features.end() ? std::max(0.001, wary->second) : 1.0;
}

bool Coordinator::step_done(const Group& group, const Unit& unit, const PlanStep& step, double now) const
{
    if (step.until.empty())
        return now - unit.run.step_begun - unit.run.excused >= step.expected * span(unit, step) + unit.run.travel;
    return passes(step.until, step_facts(group, unit, step, now));
}

Facts Coordinator::step_facts(const Group& group, const Unit& unit, const PlanStep& step, double now) const
{
    const double elapsed = now - unit.run.step_begun - unit.run.excused;
    Facts facts = unit.features;
    std::map<std::string, std::pair<double, double>> roles; // arrived, all
    double arrived = 0, all = 0;
    for (const GroupMember& member : group.members)
    {
        const Man* const him = man_of(member.who);
        const Heard* const heard = him && member.believed_alive ? current(*him) : nullptr;
        if (!heard || heard->order.plan != unit.run.plan || heard->order.step != step.id)
            continue;
        const double here = heard->arrived >= 0 ? 1.0 : 0.0;
        arrived += here;
        all += 1;
        roles[him->role].first += here;
        roles[him->role].second += 1;
    }
    facts["arrived"] = all > 0 ? arrived / all : 0.0;
    for (const auto& [role, count] : roles)
        facts["arrived." + role] = count.first / count.second;
    // How much the enemy looks at the man of a role he knows most of.
    std::map<std::string, double> looked_at;
    for (const GroupMember& member : group.members)
        if (const Man* const him = man_of(member.who); him && member.believed_alive && !him->role.empty())
        {
            double& most = looked_at[him->role];
            most = std::max(most, him->seen.noticed);
        }
    for (const auto& [role, most] : looked_at)
        facts["watched." + role] = most;
    // Nobody fills it: its work went to the role it merges into, and nobody else has to arrive.
    if (const PlanTemplate* const plan = set_.planning.plan(unit.run.plan))
        for (const StepOrder& order : step.orders)
        {
            const bool filled = std::any_of(group.members.begin(), group.members.end(), [&](const GroupMember& member) {
                const Man* const him = man_of(member.who);
                return him && member.believed_alive && him->role == order.role;
            });
            const PlanRole* const own = plan->role(order.role);
            if (filled || !own)
                continue;
            const auto instead = facts.find("arrived." + own->merges_into);
            facts["arrived." + order.role] = instead != facts.end() ? instead->second : 1.0;
            const auto seen = facts.find("watched." + own->merges_into);
            facts["watched." + order.role] = seen != facts.end() ? seen->second : 1.0;
        }
    facts["elapsed"] = elapsed / span(unit, step);
    facts["held_down"] = held_down(unit, now) ? 1.0 : 0.0;
    double visible = 0;
    for (const EnemyPicture& enemy : unit.enemies)
        if (enemy.visible)
            visible = 1;
    facts["visible"] = visible;
    facts["quiet"] = unit.last_hurt < 0 ? elapsed : std::min(elapsed, now - unit.last_hurt);
    // When nothing could be thrown, the step's own time is all there is to wait for.
    facts["burst"] = (unit.run.burst_at < 0 ? elapsed >= step.expected : now >= unit.run.burst_at) ? 1.0 : 0.0;
    // Being shot at gives a man who lies in wait away as well.
    if (unit.last_hurt >= unit.run.step_begun)
        facts["sprung"] = 1;
    return facts;
}

StepWatch Coordinator::watch_step(const Group& group, Unit& unit, const PlanTemplate& plan, double now)
{
    const PlanStep& step = plan.steps[unit.run.step];
    StepWatch out;
    out.elapsed = now - unit.run.step_begun - unit.run.excused;
    out.expected = step.expected * span(unit, step) * (1 + unit.run.stretch) + unit.run.travel;
    out.losses = unit.run.strength > 0
                     ? clamp01(1 - static_cast<double>(group.living()) / unit.run.strength)
                     : 0.0;
    bool pinned = false, exposed = false, attacks = false, visible = false;
    double ammo = 0, shooters = 0;
    for (const GroupMember& member : group.members)
    {
        const Man* const him = man_of(member.who);
        if (!him || !member.believed_alive)
            continue;
        const PlanRole* const role = plan.role(him->role);
        const Heard* const heard = current(*him);
        if (role && role->advances && him->mind.state(now) == MoraleState::pinned)
            pinned = true;
        if (role && role->attacks)
            attacks = true;
        if (unit.tokens.has(member.who, Token::move) || him->seen.exposed > 0)
            exposed = true;
        if (!him->fire.empty())
        {
            ammo += him->seen.ammo;
            shooters += 1;
        }
        if (heard && heard->arrived >= 0 && heard->order.has_position && heard->order.step == step.id)
            out.displaced = std::max(out.displaced, static_cast<double>(distance(heard->order.position,
                                                                                  him->seen.position)));
    }
    for (const EnemyPicture& enemy : unit.enemies)
        visible = visible || enemy.visible;
    const bool combat = unit.state == "combat";
    start_or_stop(combat && step.needs_cover_fire && exposed && !held_down(unit, now), now, unit.base_lost_since);
    start_or_stop(pinned, now, unit.pinned_since);
    start_or_stop(combat && attacks && !plan.withdraws && unit.enemies.empty(), now, unit.contact_lost_since);
    if (unit.quiet_since >= 0 && unit.last_hurt > unit.quiet_since)
        unit.quiet_since = -1;
    start_or_stop(combat && attacks && !plan.withdraws && !visible, now, unit.quiet_since);
    out.base_silent = lasted(unit.base_lost_since, now);
    out.pinned = lasted(unit.pinned_since, now);
    out.contact_lost = lasted(unit.contact_lost_since, now);
    out.quiet = lasted(unit.quiet_since, now);
    // An empty magazine only hurts the plan when the others cannot shoot over it.
    out.ammo = shooters > 0 && unit.fire.running() && !unit.fire.keeps_bound() ? ammo / shooters : 1.0;
    out.surprised = unit.surprised ? 1.0 : 0.0;
    out.cover_spoiled = unit.cover_spoiled;
    out.route_blocked = unit.route_blocked;
    out.helper_lost = unit.helper_lost;
    out.morale_broke = unit.morale_broke;
    out.leader_down = unit.leader_down;
    return out;
}

bool Coordinator::repair_step(Group& group, Unit& unit, const PlanTemplate& plan, std::string_view failure, double now)
{
    const auto known = set_.planning.repairs.find(failure);
    const std::size_t at = static_cast<std::size_t>(unit.run.tries);
    unit.last_failure = std::string(failure);
    if (known == set_.planning.repairs.end() || at >= known->second.size() ||
        unit.run.tries >= set_.planning.tries)
    {
        unit.last_repair = "none";
        return false;
    }
    const std::string action = known->second[at];
    unit.last_repair = action;
    Event event = report("squad.repair", group, group.leader, now);
    event.set("plan", std::string_view(plan.id)).set("step", std::string_view(plan.steps[unit.run.step].id));
    event.set("failure", failure).set("repair", std::string_view(action));
    kernel_->publish(std::move(event));
    if (action == "replan")
        return false;
    if (action == "skip")
    {
        next_step(group, unit, plan, now);
        return true;
    }

    unit.run.tries += 1;
    unit.run.strength = static_cast<double>(group.living());
    unit.base_lost_since = unit.pinned_since = unit.contact_lost_since = unit.quiet_since = -1;
    unit.morale_broke = unit.leader_down = unit.helper_lost = unit.surprised = false;
    unit.route_blocked = unit.cover_spoiled = false;
    unit.run.stretch += set_.planning.repair_stretch;
    if (action == "ignore" || action == "hold")
    {
        // They stay where they are now and that is their place.
        for (const GroupMember& member : group.members)
            if (Man* const him = man_of(member.who))
                if (Heard* const heard = current(*him);
                    heard && heard->arrived >= 0 && heard->order.has_position)
                    heard->order.position = him->seen.position;
        return true;
    }
    if (size_roles(plan, hands(group, plan.withdraws, now)).empty())
        return false;
    if (action == "swap_cover" || action == "reroute" || action == "probe")
        ++unit.run.variant;
    else if (action != "repeat")
        // replace, merge, reserve: the sizes are worked out again for the men who are left, so an element that
        // lost too many is filled from the reserve or falls together with another. swap_roles changes the parts.
        staff_plan(group, unit, plan, action == "swap_roles");
    unit.run.issued = false;
    return true;
}

// ---- ordered from outside

bool Coordinator::end_orders(SquadId id)
{
    Unit* const unit = unit_of(id);
    if (unit)
        unit->standing_until = -1;
    return unit != nullptr;
}

std::uint64_t Coordinator::give_order(const Order& order, double now, SquadWorld* world)
{
    SquadId id = order.squad;
    if (id == kNoSquad && order.addressee != kNoHandle)
        id = groups_.of(order.addressee);
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit || order.verb.empty() ||
        (order.addressee != kNoHandle && (!group->find(order.addressee) || !man_of(order.addressee))))
        return 0;
    if (order.addressee == kNoHandle)
    {
        stop_plan(*group, *unit, "ordered", now);
        unit->standing_until = order.expires > now ? order.expires : kAnyNumber;
        unit->standing_priority = order.priority;
    }
    PlaceFound there;
    there.position = order.position;
    std::uint64_t first = 0;
    std::size_t count = 0, news = 0;
    int seat = 0;
    for (const GroupMember& member : group->members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || (order.addressee != kNoHandle && order.addressee != member.who))
            continue;
        Order own = order;
        PlaceFound found = there;
        if (world && !order.place.empty())
        {
            reserved_.release_purpose(member.who, kPlanPurpose);
            PlaceWish wish;
            wish.squad = group->id;
            wish.who = member.who;
            wish.place = order.place;
            wish.verb = order.verb;
            wish.seat = seat++;
            wish.from = him->seen.position;
            wish.around = order.position;
            wish.has_around = order.has_position;
            if (!unit->enemies.empty())
            {
                wish.threat = unit->enemies.front().threat;
                wish.has_threat = true;
            }
            wish.taken = reserved_.taken(member.who, now);
            PlaceFound answer;
            if (world->place(wish, answer))
            {
                Reservation wanted;
                wanted.resource = answer.resource;
                wanted.blocks = answer.blocks;
                wanted.holder = member.who;
                wanted.purpose = kPlanPurpose;
                wanted.from = now;
                wanted.until = order.expires > now ? order.expires : kAnyNumber;
                wanted.priority = order.priority;
                if (wanted.resource.empty() || reserve(wanted, now, nullptr))
                {
                    own.position = answer.position;
                    own.has_position = true;
                    if (!own.has_watch && answer.has_watch)
                    {
                        own.watch = answer.watch;
                        own.has_watch = true;
                    }
                    found = std::move(answer);
                }
            }
        }
        const std::uint64_t given = hand_order(*group, *unit, member.who, *him, own,
                                               own.has_position ? &found : nullptr, order.priority > 0, 0, now);
        if (first == 0)
            first = given;
        count += given != 0 ? 1 : 0;
        news += given != 0 && him->orders.back().news ? 1 : 0;
    }
    if (first == 0)
        return 0;
    Event event = report("order." + order.verb, *group, order.issuer != kNoHandle ? order.issuer : group->leader, now);
    event.subject = order.addressee;
    if (order.has_position)
        event.at(order.position);
    event.set("id", static_cast<double>(first)).set("count", static_cast<double>(count));
    event.set("standing", 1.0).set("news", static_cast<double>(news));
    event.set("target", static_cast<double>(order.target));
    event.set("plan", std::string_view(order.plan)).set("step", std::string_view(order.step));
    kernel_->publish(std::move(event));
    return first;
}

bool Coordinator::set_leader(SquadId id, Handle who, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    const GroupMember* const member = group ? group->find(who) : nullptr;
    if (!group || !unit || !member || !member->believed_alive)
    {
        error = "no living member of that squad";
        return false;
    }
    if (!member->traits.can_lead)
    {
        error = "his trait row cannot lead";
        return false;
    }
    if (group->leader == who && group->command == CommandState::led)
        return true;
    // The same way as after a loss, only that the man is known.
    group->leader = kNoHandle;
    group->appointed = true;
    group->next = who;
    group->command = CommandState::taking;
    group->command_since = now;
    kernel_->publish(report("squad.next_leader", *group, who, now));
    return true;
}

bool Coordinator::force_plan(SquadId id, std::string_view plan, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit)
    {
        error = "unknown squad";
        return false;
    }
    if (plan.empty())
        return abort_plan(id, now, error);
    const PlanTemplate* const found = set_.planning.plan(plan);
    if (!found)
    {
        error = "npc-tactics.json has no plan " + std::string(plan);
        return false;
    }
    if (size_roles(*found, hands(*group, found->withdraws, now)).empty())
    {
        error = "too few men for the plan";
        return false;
    }
    unit->standing_until = -1;
    unit->trigger.clear();
    start_plan(*group, *unit, *found, true, now);
    return true;
}

bool Coordinator::order_plan(SquadId id, std::string_view what, double now, std::string& error)
{
    const auto found = set_.ordered_plans.find(what);
    if (found == set_.ordered_plans.end())
    {
        error = "npc-tactics.json names no plan for " + std::string(what);
        return false;
    }
    return force_plan(id, found->second, now, error);
}

bool Coordinator::abort_plan(SquadId id, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit)
    {
        error = "unknown squad";
        return false;
    }
    stop_plan(*group, *unit, "aborted", now);
    return true;
}

bool Coordinator::set_step(SquadId id, std::string_view step, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    const PlanTemplate* const plan = unit && unit->run.active ? set_.planning.plan(unit->run.plan) : nullptr;
    if (!group || !plan)
    {
        error = "the squad runs no plan";
        return false;
    }
    for (std::size_t i = 0; i < plan->steps.size(); ++i)
        if (plan->steps[i].id == step)
        {
            unit->run.step = i;
            enter_step(*group, *unit, now);
            return true;
        }
    error = "the running plan has no step " + std::string(step);
    return false;
}

bool Coordinator::set_role(Handle who, std::string_view role, double now, std::string& error)
{
    Man* const him = man_of(who);
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    const PlanTemplate* const plan = unit && unit->run.active ? set_.planning.plan(unit->run.plan) : nullptr;
    if (!plan)
    {
        error = "his squad runs no plan";
        return false;
    }
    for (std::size_t i = 0; i < plan->roles.size(); ++i)
    {
        if (plan->roles[i].name != role)
            continue;
        const MoraleEffect effect = him->mind.effect(set_.morale, now);
        if ((plan->roles[i].attacks && !effect.may_attack) || (plan->roles[i].advances && !effect.may_advance))
        {
            error = "his state of mind does not allow that role";
            return false;
        }
        him->role = std::string(role);
        him->element = static_cast<int>(i) + 1;
        him->seat = 0;
        for (const auto& [other, mate] : men_)
            if (other != who && mate.squad == him->squad && mate.role == role)
                him->seat = std::max(him->seat, mate.seat + 1);
        // The step is given out again, now with him in his new part.
        unit->run.issued = false;
        return true;
    }
    error = "the running plan has no role " + std::string(role);
    return false;
}

bool Coordinator::set_element(Handle who, int element, std::string& error)
{
    Man* const him = man_of(who);
    if (!him)
    {
        error = "not a member of a squad";
        return false;
    }
    him->element = element;
    return true;
}

bool Coordinator::set_traits(Handle who, const TraitRow& traits, std::string& error)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    GroupMember* const member = group ? group->find(who) : nullptr;
    if (!member)
    {
        error = "not a member of a squad";
        return false;
    }
    member->traits = traits;
    him->mind.traits(traits);
    kernel_->publish(report("squad.traits", *group, who, now()).set("row", std::string_view(traits.id)));
    return true;
}

bool Coordinator::set_morale(Handle who, MoraleState state, double now, std::string& error)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!group || !unit)
    {
        error = "not a member of a squad";
        return false;
    }
    if (state == MoraleState::last_survivor)
    {
        error = "last_survivor is what he believes when nobody answers, it cannot be ordered";
        return false;
    }
    const MoraleChange change = him->mind.force(state, set_.morale, now);
    if (change == MoraleChange::none)
    {
        error = "his trait row has no morale";
        return false;
    }
    mood_changed(*group, *unit, who, *him, change, now);
    return true;
}

bool Coordinator::set_sector(Handle who, const Vec3* watch, std::string& error)
{
    Man* const him = man_of(who);
    if (!him)
    {
        error = "not a member of a squad";
        return false;
    }
    him->sector_forced = watch != nullptr;
    him->has_sector = watch != nullptr;
    if (watch)
        him->sector = *watch;
    return true;
}

bool Coordinator::set_target(Handle who, Handle target, std::string& error)
{
    Man* const him = man_of(who);
    const Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!unit)
    {
        error = "not a member of a squad";
        return false;
    }
    if (target != kNoHandle && std::none_of(unit->enemies.begin(), unit->enemies.end(), [&](const EnemyPicture& enemy) {
            return enemy.threat.who == target;
        }))
    {
        error = "his squad does not know that enemy";
        return false;
    }
    him->shot_at = target;
    him->target_forced = target != kNoHandle;
    return true;
}

bool Coordinator::rally(SquadId id, Handle by, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit)
    {
        error = "unknown squad";
        return false;
    }
    if (by == kNoHandle)
        by = group->leader;
    const GroupMember* const member = group->find(by);
    Man* const caller = man_of(by);
    if (!member || !caller || !member->believed_alive || !member->traits.can_rally || caller->mind.is_broken())
    {
        error = "nobody there who can rally the others now";
        return false;
    }
    unit->rally_by = by;
    unit->rally_until = now + set_.morale.rally_seconds;
    caller->rally_free_at = now + set_.morale.rally_cooldown;
    kernel_->publish(report("morale.rally_call", *group, by, now));
    return true;
}

bool Coordinator::break_contact(SquadId id, double now, std::string& error)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit)
    {
        error = "unknown squad";
        return false;
    }
    for (const PlanTemplate& plan : set_.planning.plans)
        if (plan.withdraws && plan.in_state("combat") && !size_roles(plan, hands(*group, true, now)).empty())
        {
            unit->standing_until = -1;
            unit->trigger.clear();
            start_plan(*group, *unit, plan, true, now);
            return true;
        }
    error = "no plan to withdraw fits the squad";
    return false;
}

bool Coordinator::force_fire(SquadId id, std::string_view mode, double now, std::string& error)
{
    Unit* const unit = unit_of(id);
    if (!unit)
    {
        error = "unknown squad";
        return false;
    }
    if (!mode.empty() && mode != "hold" && mode_named(mode) == FireMode::hold)
    {
        error = "a fire mode is opening, sustain, aimed or hold";
        return false;
    }
    unit->forced_fire = std::string(mode);
    if (mode == "hold")
        unit->fire.stop();
    else if (!mode.empty() && !unit->shooters.empty())
        unit->fire.begin(mode_named(mode), now);
    return true;
}

void Coordinator::bias(SquadId id, Facts plans)
{
    if (Unit* const unit = unit_of(id))
        unit->plan_bias = std::move(plans);
}

void Coordinator::override_features(SquadId id, Facts features)
{
    Unit* const unit = unit_of(id);
    if (!unit)
        return;
    unit->forced_features = std::move(features);
    for (const auto& [name, value] : unit->forced_features)
        unit->features[name] = value;
}

// ---- asked from outside

bool Coordinator::order_for(Handle who, double now, Order& out) const
{
    const Man* const him = man_of(who);
    if (!him)
        return false;
    for (auto at = him->orders.rbegin(); at != him->orders.rend(); ++at)
    {
        if (at->answer == Answer::refused || at->answer == Answer::failed || at->order.act_at > now)
            continue;
        if (at->order.expires > 0 && at->order.expires <= now)
            return false;
        out = at->order;
        if (!out.has_watch && him->has_sector)
        {
            out.watch = him->sector;
            out.has_watch = true;
        }
        // The squad's own orders follow its targets as they change; a target from outside stands.
        if (him->shot_at != kNoHandle || set_.planning.plan(out.plan))
            out.target = him->shot_at;
        return true;
    }
    return false;
}

Answer Coordinator::answer_of(Handle who, double now, Order* out) const
{
    const Man* const him = man_of(who);
    if (!him || him->orders.empty())
        return Answer::none;
    const Heard& newest = him->orders.back();
    if (out)
        *out = newest.order;
    return newest.order.act_at > now ? Answer::on_the_way : newest.answer;
}

ReservationTable& Coordinator::reservations()
{
    return reserved_;
}

const ReservationTable& Coordinator::reservations() const
{
    return reserved_;
}

bool Coordinator::reserve(const Reservation& wanted, double now, Handle* holder)
{
    std::vector<Reservation> displaced;
    if (!reserved_.reserve(wanted, now, holder, &displaced))
        return false;
    for (const Reservation& lost : displaced)
    {
        Event event;
        event.kind = "squad.reservation_lost";
        event.time = now;
        event.source = lost.holder;
        event.subject = wanted.holder;
        event.squad = groups_.of(lost.holder);
        event.set("resource", std::string_view(lost.resource)).set("purpose", std::string_view(lost.purpose));
        kernel_->publish(std::move(event));
    }
    return true;
}

bool Coordinator::take_token(Handle who, Token token, double now, Handle at)
{
    const Man* const him = man_of(who);
    const Group* const group = him ? groups_.find(him->squad) : nullptr;
    Unit* const unit = him ? unit_of(him->squad) : nullptr;
    if (!group || !unit || him->died_at >= 0)
        return false;
    TokenFacts facts;
    float nearest = 0;
    bool base = false;
    for (const GroupMember& member : group->members)
    {
        const Man* const mate = man_of(member.who);
        if (!mate || !member.believed_alive)
            continue;
        base = base || !mate->fire.empty();
        if (token == Token::shoot || mate->element == him->element)
            ++facts.strength;
        const float away = distance(mate->seen.position, him->seen.position);
        if (mate != him && mate->element == him->element && (facts.neighbour == kNoHandle || away < nearest))
        {
            facts.neighbour = member.who;
            nearest = away;
        }
    }
    // Where nobody was told to cover there is nobody to wait for.
    facts.held_down = unit->state != "combat" || !base || held_down(*unit, now);
    facts.empty = him->seen.ammo <= set_.tactics.command.empty_below;
    // The squad hands out as many targets as may shoot at once. Whoever is left over takes a turn one of them gives
    // back, else he would be silent for as long as the others live: the pool counts how many shoot at that enemy.
    facts.target = him->shot_at != kNoHandle ? him->shot_at : at;
    if (token == Token::shoot)
    {
        facts.share = shooter_share(*group, *unit);
        facts.least = set_.targets.least_shooters;
        // Beyond the attack slots of the game nobody goes down faster than the difficulty allows.
        const double least = tuning(him->squad, "min_time_to_down_s", 0);
        facts.most_rate = least > 0 ? 1 / least : kAnyNumber;
        for (const ShotOdds& odds : him->seen.odds)
            if (odds.enemy == facts.target)
                facts.rate = odds.per_second;
    }
    if (token == Token::reload && !facts.empty && him->seen.ammo > set_.fire.early_reload)
        return false;
    return unit->tokens.take(set_.fire, who, him->element, token, facts, now);
}

void Coordinator::drop_token(Handle who, Token token)
{
    if (const Man* const him = man_of(who))
        if (Unit* const unit = unit_of(him->squad))
            unit->tokens.drop(who, token);
}

bool Coordinator::has_token(Handle who, Token token) const
{
    const Man* const him = man_of(who);
    const Unit* const unit = him ? unit_of(him->squad) : nullptr;
    return unit && unit->tokens.has(who, token);
}

FireSlot Coordinator::fire_slot(Handle who, double now) const
{
    const Man* const him = man_of(who);
    const Unit* const unit = him ? unit_of(him->squad) : nullptr;
    FireSlot out = unit ? unit->fire.slot(who, now) : FireSlot{};
    // Whoever has no turn still knows whom he is there for.
    if (him && out.target == kNoHandle && !out.has_aim)
        out.target = him->shot_at;
    return out;
}

double Coordinator::silence_bound(SquadId id) const
{
    const Unit* const unit = unit_of(id);
    return unit && unit->fire.running() ? unit->fire.bound() : 0.0;
}

bool Coordinator::view(Handle who, double now, MemberView& out) const
{
    const Man* const him = man_of(who);
    const Group* const group = him ? groups_.find(him->squad) : nullptr;
    const GroupMember* const member = group ? group->find(who) : nullptr;
    if (!member)
        return false;
    out.who = who;
    out.squad = him->squad;
    out.traits = member->traits;
    out.role = him->role;
    out.element = him->element;
    out.leader = group->leader == who;
    out.morale = him->mind.state(now);
    out.morale_since = him->mind.since();
    out.confidence = him->mind.confidence(set_.morale, now);
    out.suppression = him->mind.suppression(set_.morale, now);
    out.effect = him->mind.effect(set_.morale, now);
    const Heard* const heard = current(*him);
    out.draws_attention = heard && heard->order.act_at <= now && heard->order.intent == kDecoyIntent;
    return true;
}

bool Coordinator::view(SquadId id, double now, SquadView& out) const
{
    const Group* const group = groups_.find(id);
    const Unit* const unit = unit_of(id);
    if (!group || !unit)
        return false;
    const PlanTemplate* const plan = unit->run.active ? set_.planning.plan(unit->run.plan) : nullptr;
    out = SquadView{};
    out.squad = id;
    out.team = group->team;
    if (plan)
    {
        out.plan = plan->id;
        out.step = plan->steps[unit->run.step].id;
        out.plan_since = unit->run.begun;
        out.step_since = unit->run.step_begun;
        out.progress = progress(*unit, now);
        out.forced = unit->run.forced;
    }
    out.state = unit->state;
    out.command = group->command;
    out.command_since = group->command_since;
    out.leader = group->leader;
    out.next = group->next;
    out.backup = unit->backup;
    out.pressure = unit->pressure;
    out.threat = unit->enemy_strength / std::max(1.0, static_cast<double>(group->living()));
    out.enemy_strength = unit->enemy_strength;
    out.enemy_distance = unit->nearest;
    out.full_strength = group->full_strength;
    out.fire = unit->fire.mode();
    out.silent = unit->fire.silent(now);
    out.silence_bound = silence_bound(id);
    out.keeps_bound = unit->fire.keeps_bound();
    out.held_down = held_down(*unit, now);
    out.opening = fact(unit->features, "opn");
    out.ability = fact(unit->features, "abl");
    out.challenge = unit->challenge;
    out.shooters = shooter_share(*group, *unit);
    out.waits = unit->run.waits;
    out.last_failure = unit->last_failure;
    out.last_repair = unit->last_repair;
    return true;
}

bool Coordinator::condition(SquadId id, double now, SquadService::Condition& out) const
{
    const Group* const group = groups_.find(id);
    const Unit* const unit = unit_of(id);
    if (!group || !unit)
        return false;
    double broken = 0;
    for (const GroupMember& member : group->members)
        if (const Man* const him = man_of(member.who);
            him && member.believed_alive && him->mind.state(now) == MoraleState::broken)
            broken += 1;
    out.strength = static_cast<double>(group->living());
    out.living_share = clamp01(out.strength / std::max(1.0, group->full_strength));
    out.broken_share = broken / std::max(1.0, out.strength);
    out.pinned_seconds = lasted(unit->pinned_since, now);
    out.threat = unit->enemy_strength / std::max(1.0, out.strength);
    out.enemy_distance = unit->nearest;
    out.safe_route = unit->safe_route;
    out.can_be_led = SquadGroups::best_leader(*group) != kNoHandle;
    out.in_combat = unit->state == "combat";
    out.combat_since = std::max(0.0, unit->combat_since);
    out.centre = group->centre();
    return true;
}

MoraleMind* Coordinator::morale_of(Handle who)
{
    Man* const him = man_of(who);
    return him ? &him->mind : nullptr;
}

const MoraleMind* Coordinator::morale_of(Handle who) const
{
    const Man* const him = man_of(who);
    return him ? &him->mind : nullptr;
}

const Facts* Coordinator::features(SquadId id) const
{
    const Unit* const unit = unit_of(id);
    return unit ? &unit->features : nullptr;
}

const Facts* Coordinator::biases(SquadId id) const
{
    const Unit* const unit = unit_of(id);
    return unit ? &unit->plan_bias : nullptr;
}

const Facts* Coordinator::overrides(SquadId id) const
{
    const Unit* const unit = unit_of(id);
    return unit ? &unit->forced_features : nullptr;
}

std::vector<PlanScore> Coordinator::scores(SquadId id, double now) const
{
    const Group* const group = groups_.find(id);
    const Unit* const unit = unit_of(id);
    if (!group || !unit)
        return {};
    const Facts extra = extra_worth(*unit);
    return rank_plans(set_.planning, question(*group, *unit, extra, now), unit->memory);
}

bool Coordinator::sector_of(Handle who, Vec3& out) const
{
    const Man* const him = man_of(who);
    if (!him || !him->has_sector)
        return false;
    out = him->sector;
    return true;
}

Handle Coordinator::target_of(Handle who) const
{
    const Man* const him = man_of(who);
    return him ? him->shot_at : kNoHandle;
}
// ---- what men do beside the plan

double Coordinator::own_distance(const Man& him)
{
    return fact(him.seen.person, "engage_near", him.seen.weapon.standoff);
}

void Coordinator::end_errand(Handle who, Man& him)
{
    him.errand = Errand{};
    him.orders.erase(std::remove_if(him.orders.begin(), him.orders.end(),
                                    [](const Heard& heard) { return his_own(heard.order); }),
                     him.orders.end());
    reserved_.release_purpose(who, kErrandPurpose);
}

void Coordinator::end_errands(Group& group, double now)
{
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || him->errand.until < 0 || him->errand.until > now)
            continue;
        const auto heard = std::find_if(him->orders.begin(), him->orders.end(), [&](const Heard& one) {
            return one.order.id == him->errand.order && his_own(one.order);
        });
        const bool went = heard != him->orders.end() && heard->order.has_position && !heard->order.at_watch &&
                          heard->answer != Answer::refused && heard->answer != Answer::failed &&
                          heard->order.expires > now;
        if (went && heard->arrived < 0 && heard->answer != Answer::done)
        {
            // Nobody turns back halfway, in the open.
            him->errand.fire.clear();
            continue;
        }
        if (went)
        {
            // He is there now. Going back to where he was before would only cost him.
            Heard last = std::move(*heard);
            him->orders.clear();
            him->orders.push_back(std::move(last));
            him->errand = Errand{};
            continue;
        }
        end_errand(member.who, *him);
    }
}

bool Coordinator::send(Group& group, Unit& unit, Handle who, Man& him, Sending what, SquadWorld& world, double now)
{
    const GroupMember* const member = group.find(who);
    if (!member)
        return false;
    PlaceFound found;
    const bool goes = !what.place.empty();
    if (goes)
    {
        PlaceWish wish;
        wish.squad = group.id;
        wish.who = who;
        wish.place = what.place;
        wish.role = him.role;
        wish.verb = what.verb;
        wish.element = him.element;
        wish.seat = him.seat;
        wish.variant = what.variant;
        wish.from = him.seen.position;
        wish.least = what.least;
        if (what.threat)
        {
            wish.threat = what.threat->threat;
            wish.has_threat = true;
        }
        if (what.around)
        {
            wish.around = *what.around;
            wish.has_around = true;
        }
        wish.taken = reserved_.taken(who, now);
        if (!world.place(wish, found) || !far_enough(wish, found) ||
            found.travel * what.arrives > what.errand.until - now)
            return false;
    }
    if (what.seconds > 0)
        what.errand.until = now + found.travel + what.seconds;
    const double expires =
        std::max(what.errand.until, now + found.travel + set_.tactics.command.order_life);
    end_errand(who, him);
    if (goes && !reserve_way(who, found, kErrandPurpose, static_cast<int>(member->traits.rank), now, expires))
        return false;
    if (!what.verb.empty())
    {
        Order order;
        order.issuer = who;
        order.step = kErrandStep;
        order.verb = goes && !found.verb.empty() ? found.verb : what.verb;
        order.role = him.role;
        order.place = what.place;
        order.fallback = what.fallback;
        order.purpose = what.purpose;
        order.prepared = what.prepared;
        order.target = what.about_target ? what.errand.about : what.threat ? what.threat->threat.who : kNoHandle;
        if (goes && !found.stays)
        {
            order.position = found.position;
            order.has_position = true;
        }
        if (goes && found.has_watch)
        {
            order.watch = found.watch;
            order.has_watch = true;
            order.at_watch = found.stays;
        }
        else if (what.threat)
        {
            order.watch = what.threat->has_aim ? what.threat->aim : what.threat->threat.position;
            order.has_watch = true;
        }
        order.expires = expires;
        const std::uint64_t id =
            hand_order(group, unit, who, him, std::move(order), goes ? &found : nullptr, false, 0, now);
        const auto heard = std::find_if(him.orders.begin(), him.orders.end(),
                                        [&](const Heard& one) { return one.order.id == id; });
        if (heard == him.orders.end() || heard->answer == Answer::refused)
        {
            end_errand(who, him);
            return false;
        }
        what.errand.order = id;
    }
    him.errand = std::move(what.errand);
    return true;
}

void Coordinator::vulnerable(SquadId id, const Weakness& weak, SquadWorld& world, double now)
{
    Group* const group = groups_.find(id);
    Unit* const unit = unit_of(id);
    if (!group || !unit || weak.until <= now)
        return;
    const auto enemy = std::find_if(unit->enemies.begin(), unit->enemies.end(), [&](const EnemyPicture& one) {
        return one.threat.who == weak.opponent;
    });
    if (enemy == unit->enemies.end())
        return;
    bool known = false;
    for (const GroupMember& member : group->members)
        if (Man* const him = man_of(member.who);
            him && him->errand.until > now && him->errand.about == weak.opponent && him->errand.why == weak.kind)
        {
            known = true;
            him->errand.until = std::max(him->errand.until, weak.until);
            for (Heard& heard : him->orders)
                if (heard.order.id == him->errand.order)
                    heard.order.expires = std::max(heard.order.expires, weak.until);
        }
    if (known)
        return;

    Facts facts = unit->features;
    facts["aggression"] = group->aggression;
    facts["strength"] = weak.strength;
    facts["confidence"] = weak.confidence;
    facts["seconds"] = weak.until - now;
    std::map<std::string, std::vector<Handle>> gave;
    for (const ReadyAnswer& row : set_.ready)
        for (const GroupMember& member : group->members)
        {
            Man* const him = man_of(member.who);
            if (!him || !member.believed_alive || him->died_at >= 0 || him->errand.until > now ||
                him->mind.state(now) == MoraleState::broken || him->seen.riding)
                continue;
            const Heard* const heard = current(*him);
            if (heard && heard->order.intent == kStealthIntent)
                continue;
            const auto role = him->duties.find(row.event);
            std::string next = role != him->duties.end() ? role->second : std::string();
            // Every duty is tried once at most, so rows that name each other end too.
            std::set<std::string> tried;
            while (!next.empty() && tried.insert(next).second)
            {
                const auto found = row.duties.find(next);
                if (found == row.duties.end())
                    break;
                const ReadyDuty& duty = found->second;
                next = duty.otherwise;
                const bool open =
                    !duty.answer.empty() && passes(duty.needs, facts) &&
                    (weak.answers.empty() ||
                     std::find(weak.answers.begin(), weak.answers.end(), duty.answer) != weak.answers.end());
                if (!open)
                    continue;
                Sending what;
                if (!duty.purposes.empty())
                {
                    const auto use = std::find_if(duty.purposes.begin(), duty.purposes.end(), [&](const auto& one) {
                        return world.can_use(member.who, one, enemy->threat.position, weak.opponent);
                    });
                    if (use == duty.purposes.end())
                        continue;
                    what.purpose = *use;
                }
                what.errand.why = weak.kind;
                what.errand.answer = duty.answer;
                what.errand.fire = duty.fire;
                what.errand.about = weak.opponent;
                what.errand.until = weak.until;
                what.verb = duty.verb;
                what.place = duty.place;
                what.fallback = duty.fallback;
                what.threat = &*enemy;
                what.prepared = true;
                what.arrives = duty.arrives;
                what.variant = unit->run.variant;
                if (send(*group, *unit, member.who, *him, std::move(what), world, now))
                {
                    gave[duty.answer].push_back(member.who);
                    break;
                }
            }
        }
    for (const auto& [answer, men] : gave)
    {
        Event event = report("squad.exploits", *group, men.front(), now);
        event.subject = weak.opponent;
        event.at(enemy->threat.position);
        event.set("kind", std::string_view(weak.kind)).set("answer", std::string_view(answer));
        event.set("count", static_cast<double>(men.size())).set("strength", weak.strength);
        event.set("seconds", weak.until - now);
        kernel_->publish(std::move(event));
    }
}

void Coordinator::recovered(SquadId id, Handle opponent, std::string_view kind, double now)
{
    Group* const group = groups_.find(id);
    if (!group)
        return;
    for (const GroupMember& member : group->members)
        if (Man* const him = man_of(member.who);
            him && !him->errand.answer.empty() && him->errand.about == opponent &&
            (kind.empty() || him->errand.why == kind))
            him->errand.until = std::min(him->errand.until, now);
    end_errands(*group, now);
}

void Coordinator::stood_down(Handle who, double now)
{
    Man* const him = man_of(who);
    if (!him || him->died_at >= 0)
        return;
    died(who, true, now);
    him->gave_up = true;
}

void Coordinator::bystander(Handle who, double now)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    if (!group || him->died_at >= 0)
        return;
    died(who, true, now);
    him->dead_known_at = -1; // nobody mourns him
    him->gave_up = him->bystander = true;
    groups_.believe_dead(who, now);
    group->full_strength = std::max(0.0, group->full_strength - 1);
}

void Coordinator::rearmed(Handle who, double now)
{
    Man* const him = man_of(who);
    Group* const group = him ? groups_.find(him->squad) : nullptr;
    GroupMember* const member = group ? group->find(who) : nullptr;
    if (!member || !him->gave_up)
        return;
    if (him->bystander)
        group->full_strength += 1;
    him->bystander = false;
    him->gave_up = false;
    him->died_at = -1;
    him->dead_known_at = -1;
    member->believed_alive = true;
    kernel_->publish(report("squad.returned", *group, who, now).set("living", static_cast<double>(group->living())));
}

void Coordinator::witnessed(std::string_view event, int team, const Vec3& where, Handle except, double now)
{
    for (const WitnessRow& row : set_.witness)
    {
        if (row.event != event)
            continue;
        for (auto& [id, unit] : units_)
        {
            Group* const group = groups_.find(id);
            if (!group || group->team != team)
                continue;
            for (const GroupMember& member : group->members)
            {
                Man* const him = man_of(member.who);
                if (!him || member.who == except || !member.believed_alive || him->died_at >= 0 ||
                    static_cast<double>(distance(him->seen.position, where)) > row.radius)
                    continue;
                Random& dice = kernel_->stream("squad.morale", member.who);
                const MoraleContext here = around(*group, unit, *him, now);
                const double share = 1 / std::max(1.0, group->full_strength);
                if (row.loss > 0)
                    mood_changed(*group, unit, member.who, *him,
                                 him->mind.loss(set_.morale, here, row.loss * share, now, dice), now);
                if (row.success > 0)
                    mood_changed(*group, unit, member.who, *him,
                                 him->mind.success(set_.morale, here, row.success, false, false,
                                                   MoraleMind::Source::seen, now, dice),
                                 now);
            }
        }
    }
}

void Coordinator::riding(Handle who, bool on)
{
    if (Man* const him = man_of(who))
        him->rides = him->seen.riding = on;
}

void Coordinator::keep_distances(Group& group, Unit& unit, SquadWorld& world, double now)
{
    const PlanTemplate* const plan = unit.run.active ? set_.planning.plan(unit.run.plan) : nullptr;
    if (!plan || unit.state != "combat")
        return;
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0 || him->errand.until > now || him->seen.moving ||
            now - him->moved_off < set_.tactics.command.order_life)
            continue;
        const PlanRole* const role = plan->role(him->role);
        const Heard* const heard = current(*him);
        if (!role || !role->keeps_distance || !heard || heard->order.place.empty() || heard->order.act_at > now)
            continue;
        const double wanted = own_distance(*him);
        const EnemyPicture* close = nullptr;
        double nearest = wanted;
        for (const EnemyPicture& enemy : unit.enemies)
            if (const double far = static_cast<double>(distance(enemy.threat.position, him->seen.position));
                far < nearest)
            {
                nearest = far;
                close = &enemy;
            }
        if (!close)
            continue;
        him->moved_off = now;
        Sending what;
        what.errand.why = "distance";
        what.errand.fire = him->fire;
        what.errand.about = close->threat.who;
        what.errand.until = now + set_.tactics.command.order_life;
        what.verb = heard->order.verb;
        what.place = heard->order.place;
        what.fallback = heard->order.fallback;
        what.threat = close;
        what.least = wanted;
        what.variant = ++him->moves_off;
        send(group, unit, member.who, *him, std::move(what), world, now);
    }
}

void Coordinator::run_assists(Group& group, Unit& unit, SquadWorld& world, double now)
{
    const auto person = [&](const Man& him) {
        Facts facts = him.seen.person;
        const MoraleState state = him.mind.state(now);
        facts["health"] = him.seen.health;
        facts["ammo"] = him.seen.ammo;
        facts["pinned"] = state == MoraleState::pinned ? 1 : 0;
        facts["broken"] = state == MoraleState::broken ? 1 : 0;
        facts["out_of_ammo"] = him.seen.out_of_ammo ? 1 : 0;
        facts["reloading"] = him.seen.reloading ? 1 : 0;
        facts["riding"] = him.seen.riding ? 1 : 0;
        facts["sees"] = him.seen.sees_enemy ? 1 : 0;
        facts["combat"] = unit.state == "combat" ? 1 : 0;
        return facts;
    };
    for (const AssistRow& row : set_.assist)
        for (const GroupMember& needy : group.members)
        {
            const Man* const mate = man_of(needy.who);
            if (!mate || mate->died_at >= 0 || !needy.believed_alive || !passes(row.when, person(*mate)))
                continue;
            const auto key = std::make_pair(needy.who, row.id);
            if (const auto had = unit.helped.find(key); had != unit.helped.end() && had->second > now)
                continue;
            const EnemyPicture* threat = nullptr;
            for (const EnemyPicture& enemy : unit.enemies)
                if (!threat || distance(enemy.threat.position, mate->seen.position) <
                                   distance(threat->threat.position, mate->seen.position))
                    threat = &enemy;
            // Nearest first; whoever cannot get there leaves it to the next.
            std::vector<std::pair<double, Handle>> helpers;
            for (const GroupMember& member : group.members)
            {
                const Man* const him = man_of(member.who);
                if (!him || member.who == needy.who || !member.believed_alive || him->died_at >= 0 ||
                    him->errand.until > now || him->seen.out_of_ammo || him->seen.riding || !him->seen.can_act ||
                    him->seen.moving)
                    continue;
                const MoraleState state = him->mind.state(now);
                const Heard* const heard = current(*him);
                const double far = static_cast<double>(distance(him->seen.position, mate->seen.position));
                if (state == MoraleState::broken || state == MoraleState::pinned ||
                    (heard && heard->order.intent == kStealthIntent) || (row.range > 0 && far > row.range) ||
                    !passes(row.helper, person(*him)))
                    continue;
                helpers.emplace_back(far, member.who);
            }
            std::sort(helpers.begin(), helpers.end());
            for (const auto& [far, who] : helpers)
            {
                Man& him = *man_of(who);
                const bool shoots = !row.verb.empty() && threat && him.seen.sees_enemy;
                if (!shoots && row.move_verb.empty())
                    continue;
                Sending what;
                what.errand.why = row.id;
                what.errand.fire = row.fire;
                what.errand.about = needy.who;
                what.errand.until = now + row.seconds;
                what.seconds = row.seconds;
                what.threat = threat;
                what.verb = shoots ? row.verb : row.move_verb;
                if (!shoots)
                {
                    what.place = row.place;
                    what.around = &mate->seen.position;
                    what.about_target = true;
                    what.variant = unit.run.variant;
                }
                if (!send(group, unit, who, him, std::move(what), world, now))
                    continue;
                unit.helped[key] = him.errand.until + row.again;
                Event event = report("squad.assist", group, who, now);
                event.subject = needy.who;
                event.set("help", std::string_view(row.id)).set("moves", shoots ? 0.0 : 1.0);
                event.set("seconds", him.errand.until - now);
                kernel_->publish(std::move(event));
                break;
            }
        }
}

void Coordinator::watch_reloads(const Group& group, const Unit& unit, double now)
{
    for (const GroupMember& member : group.members)
    {
        Man* const him = man_of(member.who);
        if (!him || !member.believed_alive || him->died_at >= 0)
            continue;
        const bool began = him->seen.reloading && !him->was_reloading;
        him->was_reloading = him->seen.reloading;
        if (!began || unit.state != "combat")
            continue;
        const Man* cover = nullptr;
        Handle who = kNoHandle;
        for (const GroupMember& mate : group.members)
        {
            const Man* const man = man_of(mate.who);
            if (!man || mate.who == member.who || !mate.believed_alive || man->died_at >= 0 ||
                !man->seen.sees_enemy || man->seen.reloading || man->seen.out_of_ammo || !man->seen.can_act)
                continue;
            if (!cover || distance(man->seen.position, him->seen.position) <
                              distance(cover->seen.position, him->seen.position))
            {
                cover = man;
                who = mate.who;
            }
        }
        if (!cover)
            continue;
        Event event = report("squad.gap_covered", group, who, now);
        event.subject = member.who;
        kernel_->publish(std::move(event));
    }
}
} // namespace npci
