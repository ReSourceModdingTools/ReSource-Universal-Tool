#include "squad_service.hpp"

#include <utility>

namespace npci
{
CoordinatorService::CoordinatorService(Coordinator& core) : core_(core)
{
}

void CoordinatorService::loss_carry(double share)
{
    loss_carry_ = clamp01(share);
}

void CoordinatorService::verbs(std::map<std::string, std::string, std::less<>> kinds)
{
    kinds_ = std::move(kinds);
}

SquadId CoordinatorService::squad_of(Handle soldier) const
{
    return core_.groups().of(soldier);
}

std::vector<SquadId> CoordinatorService::squads() const
{
    return core_.groups().ids();
}

std::vector<Handle> CoordinatorService::members(SquadId squad) const
{
    std::vector<Handle> out;
    if (const Group* const group = core_.groups().find(squad))
        for (const GroupMember& member : group->members)
            if (member.believed_alive)
                out.push_back(member.who);
    return out;
}

int CoordinatorService::team_of(SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return group ? group->team : 0;
}

Handle CoordinatorService::leader(SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return group ? group->leader : kNoHandle;
}

bool CoordinatorService::command_gap(SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return group && (group->command == CommandState::gap || group->command == CommandState::taking);
}

bool CoordinatorService::member(Handle soldier, MemberView& out) const
{
    return core_.view(soldier, core_.now(), out);
}

std::string CoordinatorService::plan_of(SquadId squad) const
{
    SquadView view;
    return core_.view(squad, core_.now(), view) ? view.plan : std::string();
}

std::string CoordinatorService::step_of(SquadId squad) const
{
    SquadView view;
    return core_.view(squad, core_.now(), view) ? view.step : std::string();
}

bool CoordinatorService::order_for(Handle soldier, Order& out) const
{
    if (!core_.order_for(soldier, core_.now(), out))
        return false;
    const auto translate = [this](std::string& verb) {
        if (const auto known = kinds_.find(verb); known != kinds_.end())
            verb = known->second;
    };
    translate(out.verb);
    translate(out.fallback);
    return true;
}

void CoordinatorService::order_done(Handle soldier, std::uint64_t order, bool success, std::string_view reason)
{
    core_.order_done(soldier, order, success, reason, core_.now());
}

std::uint64_t CoordinatorService::give_order(const Order& order)
{
    return core_.give_order(order, core_.now());
}

void CoordinatorService::end_orders(SquadId squad)
{
    core_.end_orders(squad);
}

bool CoordinatorService::reserve(const Reservation& wanted, Handle* holder)
{
    return core_.reserve(wanted, core_.now(), holder);
}

void CoordinatorService::release(Handle holder, std::string_view resource)
{
    core_.reservations().release(holder, resource);
}

void CoordinatorService::release_all(Handle holder)
{
    core_.reservations().release_all(holder);
}

Handle CoordinatorService::conflict(std::string_view resource, Handle soldier) const
{
    return core_.reservations().conflict(resource, soldier, core_.now());
}

bool CoordinatorService::take_token(Handle soldier, Token token, Handle at)
{
    return core_.take_token(soldier, token, core_.now(), at);
}

void CoordinatorService::drop_token(Handle soldier, Token token)
{
    core_.drop_token(soldier, token);
}

bool CoordinatorService::has_token(Handle soldier, Token token) const
{
    return core_.has_token(soldier, token);
}

FireSlot CoordinatorService::fire_slot(Handle soldier) const
{
    return core_.fire_slot(soldier, core_.now());
}

Handle CoordinatorService::target_of(Handle soldier) const
{
    return core_.target_of(soldier);
}

bool CoordinatorService::watch_of(Handle soldier, Vec3& out) const
{
    return core_.sector_of(soldier, out);
}

bool CoordinatorService::assignment_of(Handle soldier, std::string_view event, Assignment& out) const
{
    return core_.assignment_of(soldier, event, out);
}

double CoordinatorService::silence_bound(SquadId squad) const
{
    return core_.silence_bound(squad);
}

double CoordinatorService::aggression(SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return group ? group->aggression : core_.settings().tactics.aggression.start;
}

double CoordinatorService::difficulty(SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return group ? group->difficulty : core_.settings().tactics.difficulty.start;
}

void CoordinatorService::set_aggression(SquadId squad, double level)
{
    core_.level(squad, level, difficulty(squad));
}

void CoordinatorService::set_difficulty(SquadId squad, double level)
{
    core_.level(squad, aggression(squad), level);
}

double CoordinatorService::tuning(SquadId squad, std::string_view key, double fallback) const
{
    return core_.tuning(squad, key, fallback);
}

JoinAnswer CoordinatorService::merge(SquadId into, SquadId joining)
{
    const Group* const group = core_.groups().find(into);
    const Group* const other = core_.groups().find(joining);
    if (!group || !other)
        return JoinAnswer::unknown_squad;
    if (group == other)
        return JoinAnswer::same_squad;
    if (group->team != other->team)
        return JoinAnswer::not_same_side;
    return core_.merge(into, joining, loss_carry_, core_.now()) ? JoinAnswer::joined : JoinAnswer::unknown_squad;
}

SquadId CoordinatorService::split(SquadId squad, const std::vector<Handle>& leaving)
{
    return core_.split(squad, leaving, core_.now());
}

void CoordinatorService::turned(Handle soldier)
{
    core_.leave(soldier);
}

void CoordinatorService::machine_shock(SquadId squad, double gain, const Vec3& where, double radius)
{
    core_.machine_turned(squad, gain, where, radius, core_.now());
}

void CoordinatorService::backup_state(SquadId squad, int state, double)
{
    core_.backup(squad, state, core_.now());
}

void CoordinatorService::pressure(SquadId squad, double share)
{
    core_.pressure(squad, share);
}

bool CoordinatorService::condition(SquadId squad, Condition& out) const
{
    return core_.condition(squad, core_.now(), out);
}
} // namespace npci
