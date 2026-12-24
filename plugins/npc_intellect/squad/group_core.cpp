#include "group_core.hpp"

#include <algorithm>
#include <cctype>

namespace npci
{
GroupMember* Group::find(Handle who)
{
    for (GroupMember& member : members)
        if (member.who == who)
            return &member;
    return nullptr;
}

const GroupMember* Group::find(Handle who) const
{
    for (const GroupMember& member : members)
        if (member.who == who)
            return &member;
    return nullptr;
}

std::size_t Group::living() const
{
    return static_cast<std::size_t>(
        std::count_if(members.begin(), members.end(), [](const GroupMember& m) { return m.believed_alive; }));
}

Vec3 Group::centre() const
{
    Vec3 sum;
    float count = 0;
    for (const GroupMember& member : members)
        if (member.believed_alive)
        {
            sum = sum + member.position;
            count += 1;
        }
    return count > 0 ? sum * (1.0f / count) : sum;
}

SquadId SquadGroups::create(int team, double now)
{
    do
        ++last_;
    while (last_ == kNoSquad || groups_.count(last_) > 0);
    Group group;
    group.id = last_;
    group.team = team;
    group.born = now;
    group.command_since = now;
    groups_.emplace(last_, std::move(group));
    return last_;
}

bool SquadGroups::join(SquadId id, Handle who, const TraitRow& traits, double now)
{
    Group* const group = find(id);
    if (!group || who == kNoHandle)
        return false;
    if (of(who) == id)
        return true;
    leave(who);
    GroupMember member;
    member.who = who;
    member.traits = traits;
    member.joined = now;
    group->members.push_back(std::move(member));
    group->full_strength += 1;
    of_[who] = id;
    return true;
}

void SquadGroups::leave(Handle who)
{
    const auto at = of_.find(who);
    if (at == of_.end())
        return;
    const SquadId id = at->second;
    of_.erase(at);
    Group* const group = find(id);
    if (!group)
        return;
    const auto member = std::find_if(group->members.begin(), group->members.end(),
                                     [&](const GroupMember& m) { return m.who == who; });
    if (member != group->members.end())
    {
        // A man who walked away alive is not a loss, a dead man stays 1 in the strength it began with.
        if (member->believed_alive)
            group->full_strength = std::max(0.0, group->full_strength - 1);
        group->members.erase(member);
    }
    if (group->next == who)
        group->next = kNoHandle;
    if (group->members.empty())
        groups_.erase(id);
}

bool SquadGroups::believe_dead(Handle who, double now)
{
    Group* const group = find(of(who));
    GroupMember* const member = group ? group->find(who) : nullptr;
    if (!member || !member->believed_alive)
        return false;
    member->believed_alive = false;
    member->lost_at = now;
    return true;
}

bool SquadGroups::merge(SquadId into, SquadId from, double loss_carry)
{
    Group* const target = find(into);
    Group* const source = find(from);
    if (!target || !source || into == from || target->team != source->team)
        return false;
    const auto lost_of = [](const Group& group) {
        return std::max(0.0, group.full_strength - static_cast<double>(group.living()));
    };
    // The new unit starts whole again apart from the part of the losses both still feel.
    const double lost = (lost_of(*target) + lost_of(*source)) * loss_carry;
    std::vector<GroupMember> moved = std::move(source->members);
    source->members.clear();
    groups_.erase(from);
    for (GroupMember& member : moved)
    {
        of_[member.who] = into;
        target->members.push_back(std::move(member));
    }
    target->full_strength = static_cast<double>(target->living()) + lost;
    return true;
}

SquadId SquadGroups::split(SquadId from, const std::vector<Handle>& leaving, double now)
{
    Group* const source = find(from);
    if (!source)
        return kNoSquad;
    std::vector<GroupMember> moved;
    for (const Handle who : leaving)
        if (const GroupMember* const member = source->find(who); member && member->believed_alive)
            moved.push_back(*member);
    if (moved.empty() || moved.size() == source->living())
        return kNoSquad;
    const double share = source->full_strength / std::max(1.0, static_cast<double>(source->living()));
    const SquadId id = create(source->team, now);
    // create() may not move other groups of a map, but the lookup keeps this independent of the container.
    Group* const old = find(from);
    Group* const made = find(id);
    made->aggression = old->aggression;
    made->difficulty = old->difficulty;
    for (GroupMember& member : moved)
    {
        old->members.erase(std::find_if(old->members.begin(), old->members.end(),
                                        [&](const GroupMember& m) { return m.who == member.who; }));
        of_[member.who] = id;
        made->members.push_back(std::move(member));
    }
    // Both halves keep feeling the losses in proportion.
    made->full_strength = share * static_cast<double>(made->members.size());
    old->full_strength = std::max(static_cast<double>(old->living()), old->full_strength - made->full_strength);
    return id;
}

void SquadGroups::end(SquadId id)
{
    const Group* const group = find(id);
    if (!group)
        return;
    for (const GroupMember& member : group->members)
        of_.erase(member.who);
    groups_.erase(id);
}

void SquadGroups::clear()
{
    groups_.clear();
    of_.clear();
}

Group* SquadGroups::find(SquadId id)
{
    const auto at = groups_.find(id);
    return at == groups_.end() ? nullptr : &at->second;
}

const Group* SquadGroups::find(SquadId id) const
{
    const auto at = groups_.find(id);
    return at == groups_.end() ? nullptr : &at->second;
}

SquadId SquadGroups::of(Handle who) const
{
    const auto at = of_.find(who);
    return at == of_.end() ? kNoSquad : at->second;
}

std::vector<SquadId> SquadGroups::ids() const
{
    std::vector<SquadId> out;
    out.reserve(groups_.size());
    for (const auto& [id, group] : groups_)
        out.push_back(id);
    return out;
}

Handle SquadGroups::best_leader(const Group& group, Handle except)
{
    const GroupMember* best = nullptr;
    const Vec3 middle = group.centre();
    const auto better = [&](const GroupMember& a, const GroupMember& b) {
        if (a.traits.rank != b.traits.rank)
            return a.traits.rank > b.traits.rank;
        if (a.health != b.health)
            return a.health > b.health;
        if (a.joined != b.joined)
            return a.joined < b.joined;
        const float near_a = distance(a.position, middle), near_b = distance(b.position, middle);
        if (near_a != near_b)
            return near_a < near_b;
        return a.who < b.who;
    };
    for (const GroupMember& member : group.members)
        if (member.believed_alive && member.traits.can_lead && member.who != except &&
            (!best || better(member, *best)))
            best = &member;
    return best ? best->who : kNoHandle;
}

SuccessionStep SquadGroups::succession(Group& group, double now, double delay)
{
    const GroupMember* const leader = group.find(group.leader);
    const bool led = leader && leader->believed_alive;
    if (group.command == CommandState::led)
    {
        if (led)
        {
            // A higher rank that joined takes over at once: both stand there and know it.
            const Handle best = best_leader(group);
            const GroupMember* const other = group.find(best);
            if (group.appointed || !other || other->traits.rank <= leader->traits.rank)
                return {};
            group.leader = best;
            group.command_since = now;
            return {SuccessionStep::Kind::in_command, best};
        }
        group.leader = kNoHandle;
        group.appointed = false;
        group.command = CommandState::gap;
        group.command_since = now;
        return {SuccessionStep::Kind::gap, kNoHandle};
    }
    const Handle best = best_leader(group);
    if (best == kNoHandle)
    {
        group.leader = kNoHandle;
        group.next = kNoHandle;
        group.command = CommandState::none;
        return {};
    }
    if (group.command == CommandState::none)
    {
        // A new squad, or 1 that got its first man who can lead: nobody has to be replaced.
        group.leader = best;
        group.command = CommandState::led;
        group.command_since = now;
        return {SuccessionStep::Kind::in_command, best};
    }
    if (group.command == CommandState::gap)
    {
        group.next = best;
        group.command = CommandState::taking;
        return {SuccessionStep::Kind::chosen, best};
    }
    // The man who was taking over fell as well: the gap starts again for the next.
    const GroupMember* const next = group.find(group.next);
    if (!next || !next->believed_alive)
    {
        group.next = kNoHandle;
        group.appointed = false;
        group.command = CommandState::gap;
        group.command_since = now;
        return {SuccessionStep::Kind::gap, kNoHandle};
    }
    if (now - group.command_since < delay)
        return {};
    group.leader = group.next;
    group.next = kNoHandle;
    group.command = CommandState::led;
    group.command_since = now;
    return {SuccessionStep::Kind::in_command, group.leader};
}

bool join_fits(std::size_t members, std::size_t capacity)
{
    return members < capacity;
}

std::size_t choose_span(const std::vector<std::size_t>& members, std::size_t capacity)
{
    for (std::size_t i = 0; i < members.size(); ++i)
        if (join_fits(members[i], capacity))
            return i;
    return kNewSpan;
}

std::string span_name(std::string_view base, std::size_t span)
{
    std::string name(base);
    if (span > 0)
        name += "#" + std::to_string(span + 1);
    return name;
}

std::string folded(std::string_view name)
{
    std::string out(name);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}
} // namespace npci
