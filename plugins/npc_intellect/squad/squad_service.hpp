// The service "squad" on top of the coordinator. Engine-free, so the team module and the tests use the same one the
// game does.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "coordinator_core.hpp"

namespace npci
{
class CoordinatorService final : public SquadService
{
  public:
    explicit CoordinatorService(Coordinator& core);

    // How much of the losses of a joining squad the other one takes over, 0 to 1.
    void loss_carry(double share);
    // Verb of the plan library to the kind of plan the member planner knows. A verb that is not in it stays.
    void verbs(std::map<std::string, std::string, std::less<>> kinds);

    SquadId squad_of(Handle soldier) const override;
    std::vector<SquadId> squads() const override;
    std::vector<Handle> members(SquadId squad) const override;
    int team_of(SquadId squad) const override;
    Handle leader(SquadId squad) const override;
    bool command_gap(SquadId squad) const override;
    bool member(Handle soldier, MemberView& out) const override;
    std::string plan_of(SquadId squad) const override;
    std::string step_of(SquadId squad) const override;
    bool order_for(Handle soldier, Order& out) const override;
    void order_done(Handle soldier, std::uint64_t order, bool success, std::string_view reason) override;
    std::uint64_t give_order(const Order& order) override;
    void end_orders(SquadId squad) override;
    bool reserve(const Reservation& wanted, Handle* holder) override;
    void release(Handle holder, std::string_view resource) override;
    void release_all(Handle holder) override;
    Handle conflict(std::string_view resource, Handle soldier) const override;
    bool take_token(Handle soldier, Token token, Handle at) override;
    void drop_token(Handle soldier, Token token) override;
    bool has_token(Handle soldier, Token token) const override;
    FireSlot fire_slot(Handle soldier) const override;
    Handle target_of(Handle soldier) const override;
    bool watch_of(Handle soldier, Vec3& out) const override;
    bool assignment_of(Handle soldier, std::string_view event, Assignment& out) const override;
    double silence_bound(SquadId squad) const override;
    double aggression(SquadId squad) const override;
    double difficulty(SquadId squad) const override;
    void set_aggression(SquadId squad, double level) override;
    void set_difficulty(SquadId squad, double level) override;
    double tuning(SquadId squad, std::string_view key, double fallback) const override;
    JoinAnswer merge(SquadId into, SquadId joining) override;
    SquadId split(SquadId squad, const std::vector<Handle>& leaving) override;
    void turned(Handle soldier) override;
    void machine_shock(SquadId squad, double gain, const Vec3& where, double radius) override;
    void backup_state(SquadId squad, int state, double eta) override;
    void pressure(SquadId squad, double share) override;
    bool condition(SquadId squad, Condition& out) const override;

  private:
    Coordinator& core_;
    double loss_carry_ = 0;
    std::map<std::string, std::string, std::less<>> kinds_;
};
} // namespace npci
