// The part of the board about conditions: what makes an opponent easy to hurt, what disorients or hurts a soldier,
// what a scan shows, the dead somebody comes across and those who gave up.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <utility>

#include "../remains/remains_api.hpp"
#include "knowledge_board.hpp"

namespace npci
{
namespace
{
constexpr std::string_view kSurrendered = "surrendered";
constexpr std::string_view kBody = "body";

std::string joined(const std::vector<std::string>& words)
{
    std::string all;
    for (const std::string& word : words)
        all += (all.empty() ? "" : " ") + word;
    return all;
}
} // namespace

// Vulnerabilities

OpponentView KnowledgeBoard::view_of(SquadId id, const Squad& group, Handle who,
                                     const std::vector<Contact>& others) const
{
    OpponentView view;
    view.now = now_;
    view.ability_time = settings_.resources.ability_time;
    view.shield_recovery = settings_.resources.shield_recovery;
    Contact his;
    view.known = contact_of_squad(id, who, view.contact);
    if (newest_contact(group.members, who, his) && (!view.known || his.perceived > view.contact.perceived))
    {
        his.visible = his.visible || (view.known && view.contact.visible);
        view.contact = his;
        view.known = true;
    }
    if (const auto means = group.resources.find(who); means != group.resources.end())
    {
        view.has_means = true;
        view.means = means->second.estimate(settings_.resources, now_);
    }
    if (const auto noted = group.noted.find(who); noted != group.noted.end())
        view.noted = &noted->second;
    if (!view.known)
        return view;
    view.watched = view.contact.visible;
    if (view.watched && !group.members.empty())
    {
        int overlooked = 0;
        for (const Handle member : group.members)
        {
            const Awareness state = awareness(who, member);
            view.aware = std::max(view.aware, state.level);
            view.aims = view.aims || state.aimed_at;
            overlooked += state.unaware && !state.aimed_at;
        }
        view.not_aware_of = static_cast<double>(overlooked) / static_cast<double>(group.members.size());
    }
    for (const Contact& other : others)
        if (other.who != who)
        {
            const double away = static_cast<double>(distance(other.position, view.contact.position));
            view.nearest_other = view.nearest_other < 0 ? away : std::min(view.nearest_other, away);
        }
    if (const auto open = group.open.find(who); open != group.open.end())
        view.open = open->second;
    return view;
}

void KnowledgeBoard::judge(SquadId id, Squad& group, Handle who, const std::vector<Contact>& others,
                           std::vector<Event>& said)
{
    if (settings_.vulnerabilities.rows.empty() || yielded_.contains(who))
        return;
    const OpponentView view = view_of(id, group, who, others);
    const auto seer = group.in_sight.find(who);
    const Handle source = seer != group.in_sight.end() ? seer->second : group.leader;
    std::map<std::string, Weak>& rows = group.weak[who];
    for (const VulnerabilityRow& row : settings_.vulnerabilities.rows)
    {
        Vulnerability next;
        if (!vulnerable_by(row, view, next))
        {
            const auto was = rows.find(row.id);
            if (was == rows.end() || !was->second.on)
                continue;
            was->second.on = false;
            if (!was->second.told)
                continue;
            Event over = event("opponent.recovered", source, who, id);
            over.set("kind", std::string_view(row.id));
            said.push_back(std::move(over));
            continue;
        }
        Weak& weak = rows[row.id];
        next.since = weak.on ? weak.state.since : now_;
        weak.told = weak.on && weak.told;
        weak.on = true;
        weak.state = next;
        if (weak.told || (weak.ever_told && now_ - weak.told_at < row.again_after))
            continue;
        weak.told = weak.ever_told = true;
        weak.told_at = now_;
        Event told = event("opponent.vulnerable", source, who, id);
        told.priority = 1;
        if (view.known)
            told.at(view.contact.position);
        told.set("kind", std::string_view(row.id));
        told.set("strength", next.strength);
        told.set("seconds", next.until - now_);
        told.set("confidence", next.confidence);
        told.set("answers", std::string_view(joined(row.answers)));
        if (!row.says.empty())
            told.set("says", std::string_view(row.says));
        said.push_back(std::move(told));
    }
}

void KnowledgeBoard::look_how_open(SquadId id, Squad& group)
{
    if (!world_.open || now_ - group.open_looked < settings_.vulnerabilities.look_interval)
        return;
    group.open_looked = now_;
    group.open.clear();
    for (const Contact& contact : contacts_of_squad(id))
        if (double share = 0; contact.visible && world_.open(contact.position, group.members, share))
            group.open[contact.who] = share;
}

void KnowledgeBoard::update_weak()
{
    std::vector<Event> said;
    for (auto& [id, group] : squads_)
    {
        look_how_open(id, group);
        const std::vector<Contact> others = contacts_of_squad(id);
        for (const Handle who : judged(id, group))
            judge(id, group, who, others, said);
    }
    for (Event& one : said)
        kernel_->publish(std::move(one));
}

std::set<Handle> KnowledgeBoard::judged(SquadId id, const Squad& group) const
{
    std::set<Handle> all = group.called;
    for (const Contact& contact : contacts_of_squad(id))
        all.insert(contact.who);
    for (const auto& [who, rows] : group.weak)
        all.insert(who);
    return all;
}

void KnowledgeBoard::forget_means(SquadId id, Squad& group, Handle who)
{
    if (const auto weak = group.weak.find(who); weak != group.weak.end())
    {
        for (const auto& [row, state] : weak->second)
            if (state.on && state.told)
            {
                Event over = event("opponent.recovered", group.leader, who, id);
                over.set("kind", std::string_view(row));
                kernel_->publish(std::move(over));
            }
        group.weak.erase(weak);
    }
    group.noted.erase(who);
    group.open.erase(who);
}

void KnowledgeBoard::drop_contact(SquadId id, Squad& group, Handle who)
{
    forget_means(id, group, who);
    group.board.forget(who);
    group.called.erase(who);
    group.sighted.erase(who);
    group.in_sight.erase(who);
    group.lost.erase(who);
    group.favours.erase(who);
    group.resources.erase(who);
    if (group.search.state(settings_.search).target == who)
        end_search(id);
}

std::vector<Vulnerability> KnowledgeBoard::vulnerabilities(Handle opponent, SquadId id) const
{
    std::vector<Vulnerability> result;
    const Squad* const group = squad(id);
    if (!group)
        return result;
    if (const auto weak = group->weak.find(opponent); weak != group->weak.end())
        for (const auto& [row, state] : weak->second)
            if (state.on && state.state.until > now_)
                result.push_back(state.state);
    std::sort(result.begin(), result.end(), [](const Vulnerability& a, const Vulnerability& b) {
        return a.strength * a.confidence > b.strength * b.confidence;
    });
    return result;
}

double KnowledgeBoard::vulnerable(Handle opponent, SquadId id) const
{
    const std::vector<Vulnerability> all = vulnerabilities(opponent, id);
    return all.empty() ? 0.0 : all.front().strength * all.front().confidence;
}

// Disorientation

double KnowledgeBoard::daze_left(const Daze& daze, double now)
{
    return daze.seconds > 0 ? daze.strength * std::clamp((daze.until - now) / daze.seconds, 0.0, 1.0) : 0.0;
}

bool KnowledgeBoard::disoriented(Handle npc, double& until, double& strength) const
{
    const Mind* const own = mind(npc);
    const double left = own ? daze_left(own->daze, now_) : 0.0;
    if (left <= 0)
        return false;
    until = own->daze.until;
    strength = left;
    return true;
}

void KnowledgeBoard::disorient(Handle soldier, double seconds, double strength, std::string_view cause)
{
    Mind* const own = mind(soldier);
    strength = std::min(strength, 1.0);
    if (!own || !ready() || !(seconds > 0) || !(strength > 0) || daze_left(own->daze, now_) >= strength)
        return;
    // Drawn once, so what he sees is off by the same way until he recovers and does not jump about.
    auto& luck = kernel_->stream("knowledge.daze", soldier);
    constexpr double turn = 6.283185307179586;
    const double angle = luck.real() * turn;
    const double off = luck.real();
    own->daze.until = now_ + seconds;
    own->daze.seconds = seconds;
    own->daze.strength = strength;
    own->daze.cause = std::string(cause);
    own->daze.blur = {static_cast<float>(std::cos(angle) * off), static_cast<float>(std::sin(angle) * off), 0};
    Event told = event("soldier.disoriented", soldier, kNoHandle, own->squad);
    told.set("seconds", seconds);
    told.set("strength", strength);
    told.set("cause", cause);
    kernel_->publish(std::move(told));
}

void KnowledgeBoard::shaken(ShakeCause from, std::string_view kind, const Vec3& where, float radius, double after)
{
    if (!ready())
        return;
    for (const ShakeRow& row : settings_.disorientation.rows)
        if (row.from == from && row.kind == kind)
            shakes_.push_back({row, where, row.radius > 0 ? static_cast<float>(row.radius) : radius,
                               now_ + std::max(after, 0.0) + row.after});
}

void KnowledgeBoard::shake(const Shake& what)
{
    const auto reached = [&](Handle soldier) {
        return what.row.reach == ShakeReach::all ||
               (world_.sees && world_.sees(soldier, what.where, what.row.reach == ShakeReach::eyes));
    };
    for (const Handle soldier : soldiers())
    {
        Vec3 here;
        if (!world_.place || !world_.place(soldier, here))
            continue;
        const float away = distance(here, what.where);
        if (away < what.radius && reached(soldier))
            disorient(soldier, what.row.seconds,
                      what.row.strength * (1 - static_cast<double>(away) / static_cast<double>(what.radius)),
                      what.row.id);
    }
    if (what.row.observed.empty())
        return;
    // An opponent is only judged by whoever sees him in there.
    for (const SquadId id : squads())
        for (const Contact& contact : contacts_of_squad(id))
        {
            const Squad* const group = squad(id);
            if (!group || !contact.visible)
                continue;
            for (const Handle member : std::vector<Handle>(group->members))
                if (Contact seen; contact_of_member(member, contact.who, seen) && seen.visible &&
                                  distance(seen.position, what.where) < what.radius &&
                                  witness(member, contact.who, what.row.observed, seen.position, true, 1, kNoHandle))
                    break;
        }
}

void KnowledgeBoard::run_shakes()
{
    std::vector<Shake> due;
    std::erase_if(shakes_, [&](const Shake& one) {
        if (one.due > now_)
            return false;
        due.push_back(one);
        return true;
    });
    for (const Shake& one : due)
        shake(one);
    for (auto& [soldier, own] : minds_)
        if (own.daze.seconds > 0 && own.daze.until <= now_)
        {
            Event over = event("soldier.recovered", soldier, kNoHandle, own.squad);
            over.set("cause", std::string_view(own.daze.cause));
            own.daze = Daze{};
            kernel_->publish(std::move(over));
        }
}

void KnowledgeBoard::hurt_by(Handle soldier, Handle attacker, const DamageKindRow* kind, std::string_view part,
                             double share, const Vec3& where)
{
    const Mind* const own = mind(soldier);
    if (!own || !ready())
        return;
    Event told = event("soldier.hurt_by", soldier, attacker, own->squad);
    told.at(where);
    told.priority = 1; // his body answers to it in this tick
    told.set("share", share);
    if (kind)
        told.set("kind", std::string_view(kind->id));
    if (!part.empty())
        told.set("part", part);
    kernel_->publish(std::move(told));
    if (!kind)
        return;
    if (!kind->stimulus.empty())
        note_stimulus(soldier, kind->stimulus, where, kind->strength);
    for (const ShakeRow& row : settings_.disorientation.rows)
        if (row.from == ShakeCause::hurt && row.kind == kind->id)
            disorient(soldier, row.seconds, row.strength, row.id);
}

// Scans

void KnowledgeBoard::scan(SquadId id, Handle scanner, const Vec3& centre, float radius, const Vec3& toward,
                          double cone)
{
    if (!ready() || !squad(id) || radius <= 0 || !world_.inside)
        return;
    Squad& group = *squad(id);
    const double ahead = static_cast<double>(length(toward));
    // The cosine of half the cone.
    const double edge = std::cos(std::min(cone, 360.0) * 3.14159265358979323846 / 360);
    for (const auto& [who, where] : world_.inside(centre, radius, scanner))
    {
        if (yielded_.contains(who))
            continue;
        const Vec3 to = where - centre;
        const double away = static_cast<double>(length(to));
        if (cone > 0 && ahead > 0 && away > 0 && static_cast<double>(dot(to, toward)) < edge * away * ahead)
            continue;
        Perception shown;
        shown.who = who;
        shown.position = where;
        shown.time = now_;
        shown.confidence = settings_.memory.seen_confidence;
        shown.by = KnownBy::inferred;
        // Everybody of the squad sees the marker, so nobody has to say it.
        for (const Handle member : group.members)
        {
            Mind* const own = mind(member);
            Contact his;
            if (!own || (own->memory.contact(settings_.memory, who, now_, his) && his.visible))
                continue;
            take(member, *own, shown, false);
            if (world_.deliver)
                world_.deliver(member, scanner, who, where);
        }
        onto_board(id, group, shown, scanner);
        if (Contact held; contact_of_squad(id, who, held))
            announce(scanner, id, group, held);
    }
}

// The dead

void KnowledgeBoard::discover(Remains& remains)
{
    if (!ready() || !world_.place || !world_.team || !world_.sees)
        return;
    for (const Handle soldier : soldiers())
    {
        Vec3 here;
        int side = 0;
        if (yielded_.contains(soldier) || alert_of_member(soldier).level == AlertLevel::combat ||
            !world_.place(soldier, here) || !world_.team(soldier, side))
            continue;
        for (const Remain& one : remains.near(here, static_cast<float>(settings_.discovery.range)))
            if (!one.found && one.team == side && one.was != soldier && world_.sees(soldier, one.place, true) &&
                remains.mark_found(one.id, soldier))
                note_stimulus(soldier, kBody, one.place, 1);
    }
}

// Those who gave up

bool KnowledgeBoard::has_surrendered(Handle who) const
{
    return yielded_.contains(who);
}

void KnowledgeBoard::downed(Handle who, bool on)
{
    if (who == kNoHandle || !ready())
        return;
    if (!on)
    {
        downed_.erase(who);
        return;
    }
    downed_.insert(who);
    reports_.lost(who);
    std::erase_if(worries_, [&](const Worry& worry) { return worry.speaker == who; });
}

void KnowledgeBoard::surrendered(Handle who, bool on)
{
    if (who == kNoHandle || !ready())
        return;
    if (!on)
    {
        if (yielded_.erase(who) != 0)
            for (auto& [id, group] : squads_)
                group.board.forget_fact(kSurrendered, who);
        return;
    }
    if (yielded_.contains(who))
        return;
    reports_.lost(who);
    std::erase_if(worries_, [&](const Worry& worry) { return worry.speaker == who; });
    const auto drop = [&](Handle soldier, Mind& own) {
        own.memory.forget(who);
        if (world_.erase)
            world_.erase(soldier, who);
    };
    for (auto& [id, group] : squads_)
    {
        Contact last;
        if (!contact_of_squad(id, who, last) && !newest_contact(group.members, who, last))
            continue;
        for (const Handle member : group.members)
            if (Mind* const own = mind(member))
                drop(member, *own);
        drop_contact(id, group, who);
        Fact fact;
        fact.kind = std::string(kSurrendered);
        fact.subject = who;
        fact.position = last.position;
        fact.value = 1;
        fact.confidence = 1;
        fact.time = now_;
        fact.by = KnownBy::inferred;
        note_fact(id, fact);
    }
    for (auto& [soldier, own] : minds_)
        if (Contact known; own.memory.contact(settings_.memory, who, now_, known))
            drop(soldier, own);
    yielded_.insert(who);
}
} // namespace npci
