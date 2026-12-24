// The part of the board that works out what an opponent is up to: where it is after it was lost, whom it knows of,
// what it carries, what it does next and which plans work against it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numbers>
#include <utility>

#include "../actuation/actuation_api.hpp"
#include "knowledge_board.hpp"

namespace npci
{
namespace
{
constexpr double kDegrees = 180.0 / std::numbers::pi;
} // namespace

// Where it may be.

void KnowledgeBoard::find_places(Lost& lost, const Contact& contact) const
{
    lost.centre = contact.position;
    lost.radius = contact.error_radius + static_cast<float>(settings_.memory.sprint_speed * lost.reach);
    if (world_.places)
        lost.places = world_.places(lost.centre, lost.radius);
}

void KnowledgeBoard::update_beliefs(SquadId id, Squad& group)
{
    std::erase_if(group.favours, [&](const auto& entry) { return entry.second.until <= now_; });
    const std::vector<Contact> known = contacts_of_squad(id);
    std::erase_if(group.lost, [&](const auto& entry) {
        return std::none_of(known.begin(), known.end(), [&](const Contact& contact) {
            return contact.who == entry.first && !contact.visible;
        });
    });
    const SearchSettings& search = settings_.search;
    for (const Contact& contact : known)
    {
        if (contact.visible)
            continue;
        const auto [entry, fresh] = group.lost.try_emplace(contact.who);
        Lost& lost = entry->second;
        if (fresh)
            lost.since = now_;
        if (fresh || contact.perceived > lost.perceived)
        {
            // Close to where it was before, the ground is the same.
            if (fresh || lost.places.empty() ||
                static_cast<double>(distance(lost.centre, contact.position)) > search.seed_radius)
            {
                lost.reach = search.reach_time;
                find_places(lost, contact);
            }
            lost.perceived = contact.perceived;
            lost.model.seed(search, contact, lost.places, now_);
            if (const auto near_zone = group.favours.find(contact.who); near_zone != group.favours.end())
                lost.model.favour(near_zone->second.centre, near_zone->second.radius, settings_.dangers.favour);
        }
        else if (now_ - lost.perceived > lost.reach)
        {
            // It had the time to get further than the places reach.
            lost.reach *= 2;
            begin_widening(id, contact.who, lost);
        }
        lost.model.spread(now_);
    }
    if (world_.sees && now_ - group.looked >= search.look_interval)
    {
        group.looked = now_;
        begin_looks(id, group);
    }
}

// Reading the ground of a wide circle takes long, so it waits for time. Once this reach is outrun as well, the next
// widening takes its place.
void KnowledgeBoard::begin_widening(SquadId id, Handle who, const Lost& lost)
{
    Item item;
    item.about = id;
    item.deadline = lost.perceived + lost.reach;
    kernel_->add_job(
        "knowledge", 0,
        [this, id, who, reach = lost.reach] {
            widen(id, who, reach);
            return true;
        },
        item);
}

void KnowledgeBoard::widen(SquadId id, Handle who, double reach)
{
    Squad* const group = squad(id);
    Contact contact;
    if (!group || !ready() || !contact_of_squad(id, who, contact) || contact.visible)
        return;
    const auto entry = group->lost.find(who);
    // Perceived elsewhere or outrun since: the places are new already, or another job makes them.
    if (entry == group->lost.end() || entry->second.reach != reach)
        return;
    Lost& lost = entry->second;
    find_places(lost, contact);
    if (lost.model.empty())
        lost.model.seed(settings_.search, contact, lost.places, now_);
    else
        lost.model.widen(lost.places);
}

// 1 lost opponent per step, the one nobody looked for the longest first. A squad has 1 such job at most: a round that
// begins while it still waits is the one it does, from where the soldiers stand then.
void KnowledgeBoard::begin_looks(SquadId id, Squad& group)
{
    if (group.lost.empty() || group.turn != 0)
        return;
    group.turn = ++rounds_;
    Item item;
    item.about = id;
    item.deadline = now_ + settings_.search.look_interval;
    kernel_->add_job("knowledge", 0, [this, id, turn = group.turn] { return look_step(id, turn); }, item);
}

bool KnowledgeBoard::look_step(SquadId id, std::uint64_t turn)
{
    Squad* const group = squad(id);
    if (!group || !ready() || group->turn != turn)
        return true;
    Lost* next = nullptr;
    std::size_t waiting = 0;
    for (auto& [who, lost] : group->lost)
        if (lost.looked < group->looked)
        {
            ++waiting;
            if (!next || lost.looked < next->looked)
                next = &lost;
        }
    if (next)
    {
        next->looked = now_;
        look_for(*group, *next);
    }
    if (waiting > 1)
        return false;
    group->turn = 0;
    return true;
}

// Where somebody looks and sees nobody, nobody is likely to be.
void KnowledgeBoard::look_for(const Squad& group, Lost& lost) const
{
    if (!world_.sees)
        return;
    const std::vector<BeliefPlace> places = lost.model.result(settings_.search).places;
    // A place that is less likely than the average is not worth the look.
    const double average = places.empty() ? 0.0 : 1.0 / static_cast<double>(places.size());
    for (const BeliefPlace& place : places)
        if (place.weight >= average &&
            std::any_of(group.members.begin(), group.members.end(),
                        [&](Handle member) { return world_.sees(member, place.position, true); }))
            lost.model.looked(place.id, settings_.search.look_chance, 1, true);
}

bool KnowledgeBoard::reveal_point(SquadId id, Handle who, Handle soldier, Vec3& out, double& share) const
{
    Belief held;
    const Squad* const group = squad(id);
    if (!group || !belief(id, who, held) || !world_.sees)
        return false;
    std::map<std::array<float, 3>, bool> looked;
    const auto open = [&](const Vec3& place) {
        const auto [entry, fresh] = looked.try_emplace({place.x, place.y, place.z}, false);
        if (fresh)
            entry->second = world_.sees(soldier, place, false);
        return entry->second;
    };
    share = 0;
    const auto lost = group->lost.find(who);
    if (held.lost && lost != group->lost.end())
    {
        BeliefModel::Way best;
        for (const BeliefModel::Way& way : lost->second.model.ways())
            if (way.weight > best.weight && !open(way.from) && open(way.to))
                best = way;
        if (best.weight > 0)
        {
            // The first point of the way that is in his view is the edge to aim at.
            Vec3 hidden = best.from, seen = best.to;
            while (static_cast<double>(distance(hidden, seen)) > settings_.search.reveal_step)
            {
                const Vec3 middle = lerp(hidden, seen, 0.5f);
                (world_.sees(soldier, middle, false) ? seen : hidden) = middle;
            }
            out = seen;
            share = best.weight;
            return true;
        }
    }
    // No way leads into his view, so the likeliest hidden place has to do.
    for (const BeliefPlace& place : held.places)
        if (place.weight > share && !open(place.position))
        {
            share = place.weight;
            out = place.position;
        }
    return share > 0;
}

bool KnowledgeBoard::best_area(SquadId id, Handle who, float radius, Vec3& centre, double& share) const
{
    Belief held;
    if (!belief(id, who, held))
        return false;
    share = 0;
    for (const BeliefPlace& middle : held.places)
    {
        double inside = 0;
        Vec3 sum;
        for (const BeliefPlace& place : held.places)
            if (distance(place.position, middle.position) <= radius)
            {
                inside += place.weight;
                sum = sum + place.position * static_cast<float>(place.weight);
            }
        if (inside > share)
        {
            share = inside;
            centre = sum * static_cast<float>(1 / inside);
        }
    }
    return share > 0;
}

void KnowledgeBoard::zone_seen(Handle soldier, Handle maker, const ZoneAnswer& answer, const Vec3& centre,
                               float radius, double ends)
{
    Mind* const own = mind(soldier);
    if (!own || !ready())
        return;
    if (!answer.watch.empty() && (answer.hold_sector || answer.watch_exit))
        own->ladder.look_at(answer.watch.front(), now_);
    Squad* const group = squad(own->squad);
    Contact known;
    if (!group || maker == kNoHandle || !contact_of_squad(own->squad, maker, known))
        return;
    Favour favour;
    favour.radius = radius;
    favour.until = ends > now_ ? ends : now_ + settings_.dangers.favour_for;
    if (answer.watch_exit && !answer.watch.empty())
        favour.centre = answer.watch.front();
    else if (answer.search_near)
        favour.centre = centre;
    else
        return;
    // The whole squad sees the same zone; it counts once.
    const auto held = group->favours.find(maker);
    if (held != group->favours.end() && distance(held->second.centre, favour.centre) <= radius)
        return;
    group->favours[maker] = favour;
    if (const auto lost = group->lost.find(maker); lost != group->lost.end())
        lost->second.model.favour(favour.centre, favour.radius, settings_.dangers.favour);
}

// Whom it knows of.

std::vector<WatchedSoldier> KnowledgeBoard::watched(Handle opponent, const std::vector<Handle>& soldiers) const
{
    std::vector<WatchedSoldier> result;
    for (const Handle soldier : soldiers)
        result.push_back({soldier, awareness(opponent, soldier)});
    std::stable_sort(result.begin(), result.end(), [](const WatchedSoldier& a, const WatchedSoldier& b) {
        return a.state.level < b.state.level;
    });
    return result;
}

bool KnowledgeBoard::newest_contact(const std::vector<Handle>& soldiers, Handle who, Contact& out) const
{
    bool found = false;
    for (const Handle soldier : soldiers)
    {
        Contact his;
        if (contact_of_member(soldier, who, his) && (!found || his.perceived > out.perceived))
        {
            out = his;
            found = true;
        }
    }
    return found;
}

bool KnowledgeBoard::blind_arc(Handle opponent, const std::vector<Handle>& soldiers, float& yaw, float& half) const
{
    Contact known;
    if (!world_.place || !newest_contact(soldiers, opponent, known))
        return false;
    std::vector<double> aware_of;
    for (const Handle soldier : soldiers)
    {
        Vec3 here;
        if (!awareness(opponent, soldier).unaware && world_.place(soldier, here))
            aware_of.push_back(std::atan2(static_cast<double>(here.y - known.position.y),
                                          static_cast<double>(here.x - known.position.x)) *
                               kDegrees);
    }
    if (aware_of.empty())
        return false;
    std::sort(aware_of.begin(), aware_of.end());
    double widest = 0, middle = 0;
    for (std::size_t i = 0; i < aware_of.size(); ++i)
    {
        const double next = i + 1 < aware_of.size() ? aware_of[i + 1] : aware_of.front() + 360;
        if (next - aware_of[i] > widest)
        {
            widest = next - aware_of[i];
            middle = aware_of[i] + widest / 2;
        }
    }
    yaw = static_cast<float>(std::remainder(middle, 360.0));
    half = static_cast<float>(widest / 2);
    return true;
}

// What it carries.

bool KnowledgeBoard::saw_weapon(Handle soldier, Handle player, const SeenWeapon& weapon, const Vec3& where,
                                bool in_sight, bool fired)
{
    const Mind* const own = mind(soldier);
    Squad* const group = own ? squad(own->squad) : nullptr;
    if (!group || !ready() || weapon.name.empty())
        return false;
    const ResourceSettings& settings = settings_.resources;
    Vec3 here = where;
    if (world_.place)
        world_.place(soldier, here);
    const bool seen = in_sight && static_cast<double>(distance(here, where)) <= settings.weapon_seen_within;
    if (!seen && !(fired && static_cast<double>(sound_gap(where, here)) <= settings.weapon_heard_within))
        return false;
    SeenWeapon told = weapon;
    told.seen_at = now_;
    told.confidence = seen ? 1 : settings.weapon_heard_confidence;
    group->resources[player].weapon(told);
    return true;
}

bool KnowledgeBoard::seen_weapon(SquadId id, Handle who, SeenWeapon& out) const
{
    const Squad* const group = squad(id);
    if (!group)
        return false;
    const auto found = group->resources.find(who);
    return found != group->resources.end() && found->second.weapon(settings_.resources, now_, out);
}

bool KnowledgeBoard::seen_curve(SquadId id, Handle who, WeaponFacts& out, double& confidence) const
{
    SeenWeapon held;
    if (!world_.curve || !seen_weapon(id, who, held) || held.name.empty() || !world_.curve(held.name, out))
        return false;
    confidence = held.confidence;
    return true;
}

bool KnowledgeBoard::weapon_curve(SquadId id, Handle who, std::vector<std::pair<double, double>>& out) const
{
    out.clear();
    const Squad* const group = squad(id);
    WeaponFacts facts;
    double confidence = 0;
    if (!group || !world_.harm || !seen_curve(id, who, facts, confidence))
        return false;
    // A weapon without a range of its own is followed to where its damage stops falling.
    const double end = facts.range > 0 ? facts.range : facts.far_distance;
    const double step = settings_.resources.curve_step;
    double rate = 0;
    const auto asked = std::find_if(group->members.begin(), group->members.end(),
                                    [&](Handle soldier) { return world_.harm(soldier, who, 0, rate); });
    if (end <= 0 || asked == group->members.end())
        return false;
    bool harms = false;
    for (double away = 0;; away = std::min(end, away + step))
    {
        if (!world_.harm(*asked, who, away, rate))
        {
            out.clear();
            return false;
        }
        harms = harms || rate > 0;
        out.emplace_back(away, rate);
        if (away >= end)
            break;
    }
    if (!harms)
        out.clear();
    return harms;
}

void KnowledgeBoard::assume_shield(SquadId id, Handle who, double share)
{
    if (Squad* const group = squad(id))
        group->resources[who].shield(share, now_);
}

void KnowledgeBoard::assume_weapon(SquadId id, Handle who, const SeenWeapon& weapon)
{
    Squad* const group = squad(id);
    if (!group)
        return;
    SeenWeapon told = weapon;
    told.seen_at = now_;
    group->resources[who].weapon(told);
}

void KnowledgeBoard::moment(std::string_view kind, const Observation& record, double seconds)
{
    Event told = event(kind, record.observer, record.player, record.squad);
    told.at(record.position);
    told.set("seconds", seconds);
    kernel_->publish(std::move(told));
}

// What it does next, and what works against it.

std::vector<Handle> KnowledgeBoard::people(SquadId id) const
{
    if (id == kNoSquad)
        return soldiers();
    const Squad* const group = squad(id);
    return group ? group->members : std::vector<Handle>();
}

std::vector<Handle> KnowledgeBoard::told_by(Handle soldier) const
{
    const Mind* const own = mind(soldier);
    if (!own)
        return {};
    std::vector<Handle> result{soldier};
    if (const Squad* const group = squad(own->squad))
        for (const Handle mate : group->members)
            if (mate != soldier && hears(mate, soldier))
                result.push_back(mate);
    return result;
}

template <class Evidence>
const KnowledgeBoard::Lessons* KnowledgeBoard::most_learned(const std::vector<Handle>& soldiers, Handle who,
                                                            Evidence evidence) const
{
    const Lessons* best = nullptr;
    double most = 0;
    for (const Handle soldier : soldiers)
        if (const Mind* const own = mind(soldier))
            if (const auto known = own->lessons.find(who); known != own->lessons.end())
                if (const double his = evidence(known->second); his > most)
                {
                    most = his;
                    best = &known->second;
                }
    return best;
}

// 1 soldier takes in 1 thing. What several of them see and tell each other counts once for him.
void KnowledgeBoard::learn(Lessons& lessons, const Observation& record, const ObservationRow& row) const
{
    // Everybody he hits or kills is another one; whatever else he does is the same thing whoever it was for.
    const bool each = row.effect == "dealt" || row.effect == "kill";
    const auto [entry, fresh] =
        lessons.counted.try_emplace({record.what, each ? record.victim : kNoHandle}, record.time);
    if (!fresh && record.time - entry->second < settings_.observations.interval)
        return;
    entry->second = record.time;
    if (!row.habit.empty())
        lessons.habits.add(settings_.habits, row.habit, record.what, record.time);
    if (!row.move.empty())
        lessons.player.moved(settings_.prediction, row.move, record.time);
    if (row.effect == "hit")
        lessons.player.took(settings_.challenge, 1, record.time);
    else if (row.effect == "dealt")
        lessons.player.dealt(settings_.challenge, 1, record.time);
    else if (row.effect == "kill")
        lessons.threat.killed();
    lessons.threat.trait(settings_.threat, row.trait);
}

void KnowledgeBoard::update_moves()
{
    struct Seen
    {
        Handle soldier;
        Handle who;
        std::string_view move;
    };
    std::vector<Seen> seen;
    const auto note = [&](Handle soldier, Handle who, std::string_view move) {
        Lessons& lessons = mind(soldier)->lessons[who];
        if (lessons.ever_moved && now_ - lessons.moved < settings_.prediction.interval)
            return false;
        lessons.ever_moved = true;
        lessons.moved = now_;
        lessons.player.moved(settings_.prediction, move, now_);
        return true;
    };
    // His own eyes first, then what the others say.
    for (const auto& [soldier, own] : minds_)
    {
        Vec3 here;
        if (!world_.place || !world_.place(soldier, here))
            continue;
        for (const Contact& contact : own.memory.contacts(settings_.memory, now_))
            if (contact.visible)
                if (const std::string_view move =
                        move_of(settings_.prediction, contact.velocity, here - contact.position);
                    note(soldier, contact.who, move))
                    seen.push_back({soldier, contact.who, move});
    }
    for (const Seen& one : seen)
        for (const Handle mate : told_by(one.soldier))
            note(mate, one.who, one.move);
}

std::vector<Habit> KnowledgeBoard::habits(SquadId id, Handle player) const
{
    const Lessons* const known = most_learned(
        people(id), player, [&](const Lessons& his) { return his.habits.evidence(settings_.habits, now_); });
    return known ? known->habits.habits(settings_.habits, now_) : std::vector<Habit>();
}

std::vector<Prediction> KnowledgeBoard::predictions(SquadId id, Handle player) const
{
    const Lessons* const known = most_learned(
        people(id), player, [&](const Lessons& his) { return his.player.moves_seen(settings_.prediction, now_); });
    return known ? known->player.predict(settings_.prediction, now_) : std::vector<Prediction>();
}

void KnowledgeBoard::feed_move(Handle player, std::string_view move, SquadId id)
{
    for (const Handle soldier : people(id))
        if (Mind* const own = mind(soldier))
            own->lessons[player].player.moved(settings_.prediction, move, now_);
}

Handle KnowledgeBoard::opponent_of(SquadId id) const
{
    const std::vector<Contact> known = contacts_of_squad(id);
    return known.empty() ? kNoHandle : known.front().who;
}

void KnowledgeBoard::plan_began(SquadId id, const std::string& plan)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return;
    // One that was dropped without an end says nothing about how good it was.
    group->plan = Plan{};
    group->plan.name = plan;
    group->plan.against = opponent_of(id);
}

void KnowledgeBoard::plan_ended(SquadId id, bool reached)
{
    Squad* const group = squad(id);
    if (!group || !ready() || group->plan.name.empty())
        return;
    const Plan done = std::exchange(group->plan, Plan{});
    if (done.against == kNoHandle)
        return;
    const TacticSettings& settings = settings_.tactics;
    const double reward = std::clamp(settings.start_reward + (reached ? settings.done_reward : 0.0) +
                                         done.hits * settings.hit_reward - done.losses * settings.loss_cost,
                                     0.0, 1.0);
    teach_tactic(done.against, done.name, reward, id);
}

void KnowledgeBoard::teach_tactic(Handle player, const std::string& plan, double reward, SquadId id)
{
    if (!ready() || player == kNoHandle)
        return;
    for (const Handle soldier : people(id))
        if (Mind* const own = mind(soldier))
            own->lessons[player].player.tried(settings_.tactics, plan, reward, now_);
    Event learned = event("knowledge.plan_learned", kNoHandle, player, id);
    learned.set("reward", reward);
    learned.set("plan", std::string_view(plan));
    kernel_->publish(std::move(learned));
}

void KnowledgeBoard::soldier_lost(SquadId id)
{
    Squad* const group = squad(id);
    if (!group || !ready())
        return;
    group->plan.losses += 1;
    if (const Handle opponent = opponent_of(id); opponent != kNoHandle)
        for (const Handle member : group->members)
            if (Mind* const own = mind(member))
                own->lessons[opponent].player.dealt(settings_.challenge, settings_.challenge.loss_weight, now_);
}

double KnowledgeBoard::tactic_weight(SquadId id, std::string_view plan)
{
    if (!ready())
        return 1;
    const Lessons* const known = most_learned(people(id), opponent_of(id), [&](const Lessons& his) {
        return his.player.tries_seen(settings_.tactics, plan, now_);
    });
    if (!known)
        return 1;
    Random& random = kernel_->stream("knowledge.tactics", id);
    // Box and Muller: 2 even draws make 1 of the normal distribution. 1 - real() is never 0.
    const double even = 1 - random.real();
    const double turn = 2 * std::numbers::pi * random.real();
    return known->player.weight(settings_.tactics, plan, std::sqrt(-2 * std::log(even)) * std::cos(turn), now_);
}

double KnowledgeBoard::challenge(SquadId id) const
{
    const Lessons* const known = most_learned(people(id), opponent_of(id), [&](const Lessons& his) {
        return his.player.hits_seen(settings_.challenge, now_);
    });
    return known ? known->player.challenge(settings_.challenge, now_) : 0.0;
}

double KnowledgeBoard::balance(Handle player, SquadId id) const
{
    const Lessons* const known = most_learned(
        people(id), player, [&](const Lessons& his) { return his.player.hits_seen(settings_.challenge, now_); });
    return known ? known->player.balance(settings_.challenge, now_) : 0.0;
}

double KnowledgeBoard::relevance(std::uint32_t about) const
{
    if (!ready())
        return 0;
    const RelevanceSettings& settings = settings_.relevance;
    const auto worth = [&](AlertLevel level, const std::vector<Contact>& contacts, const std::vector<Handle>& people) {
        const double base = level == AlertLevel::combat       ? settings.combat
                            : level == AlertLevel::suspicious ? settings.suspicious
                                                              : settings.relaxed;
        double nearness = 0;
        for (const Contact& contact : contacts)
        {
            if (contact.visible)
                return settings.combat;
            for (const Handle soldier : people)
            {
                Vec3 here;
                if (!world_.place || !world_.place(soldier, here))
                    continue;
                const double gap_to = static_cast<double>(distance(here, contact.position));
                nearness =
                    std::max(nearness, gap_to > settings.close_distance ? settings.close_distance / gap_to : 1.0);
            }
        }
        return base * (settings.far_share + (1 - settings.far_share) * nearness);
    };
    // Handles and squad numbers can be equal; then the more urgent one counts.
    double result = 0;
    if (mind(about))
        result = worth(alert_of_member(about).level, contacts_of_member(about), {about});
    if (const Squad* const group = squad(about))
        result = std::max(result, worth(alert_of_squad(about).level, contacts_of_squad(about), group->members));
    return result;
}
} // namespace npci
