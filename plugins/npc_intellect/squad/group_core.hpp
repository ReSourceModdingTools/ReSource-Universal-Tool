// Squad groups: who belongs together, who leads, and how a group sits on the engine's squads. A group is keyed by
// the plugin's own id, so it lives on when its leader dies and when it needs more than 1 engine squad.
// Engine-free.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "squad_api.hpp"
#include "tactics_core.hpp"

namespace npci
{
struct GroupMember
{
    Handle who = kNoHandle;
    TraitRow traits;
    double joined = 0;
    // What the squad believes. A dead man counts as living until somebody noticed.
    bool believed_alive = true;
    double lost_at = 0;
    // Refreshed each look by the owner of the group.
    Vec3 position;
    double health = 1;
};

enum class CommandState
{
    led,
    gap,    // the leader is gone and nobody speaks for the squad
    taking, // the next 1 is getting ready to speak
    none    // nobody in the squad can lead
};

struct Group
{
    SquadId id = kNoSquad;
    int team = 0;
    double born = 0;
    std::vector<GroupMember> members; // in the order they joined
    Handle leader = kNoHandle;
    Handle next = kNoHandle; // who is taking over
    CommandState command = CommandState::none;
    double command_since = 0;
    bool appointed = false; // named from outside: a higher rank does not take over from him
    double full_strength = 0; // the strength losses are measured against
    double aggression = 0;
    double difficulty = 0;

    GroupMember* find(Handle who);
    const GroupMember* find(Handle who) const;
    std::size_t living() const;
    Vec3 centre() const;
};

struct SuccessionStep
{
    enum class Kind
    {
        none,
        gap,       // no orders from now on
        chosen,    // `who` is about to take over
        in_command // `who` says so and leads; the running plan has to be repaired, not restarted
    };
    Kind kind = Kind::none;
    Handle who = kNoHandle;
};

class SquadGroups
{
  public:
    SquadId create(int team, double now);
    // Leaves the old group first. False when the group does not exist.
    bool join(SquadId id, Handle who, const TraitRow& traits, double now);
    // Gone for good, or never his squad any more. An empty group ends.
    void leave(Handle who);
    // The squad noticed that he is dead. He keeps his place in the count of losses.
    bool believe_dead(Handle who, double now);
    bool merge(SquadId into, SquadId from, double loss_carry);
    SquadId split(SquadId from, const std::vector<Handle>& leaving, double now);
    void end(SquadId id);
    void clear();

    Group* find(SquadId id);
    const Group* find(SquadId id) const;
    SquadId of(Handle who) const;
    std::vector<SquadId> ids() const;

    // Who leads by rank, then health, time in the squad, closeness to the middle and handle. kNoHandle when
    // nobody alive can lead.
    static Handle best_leader(const Group& group, Handle except = kNoHandle);
    // Moves the chain of command on. `delay` is how long the next man needs. Call it at each look.
    SuccessionStep succession(Group& group, double now, double delay);

  private:
    std::map<SquadId, Group> groups_;
    std::unordered_map<Handle, SquadId> of_;
    SquadId last_ = kNoSquad;
};

// How a group sits on engine squads. The engine squad forgets a member when 1 more than it can hold joins, so a
// join past its capacity has to go to the next engine squad of the same group before it happens.
constexpr std::size_t kNewSpan = static_cast<std::size_t>(-1);

// Whether 1 more fits. A capacity of 0 means it is not known, then nothing may be assumed to fit.
bool join_fits(std::size_t members, std::size_t capacity);
// The first engine squad with room, or kNewSpan.
std::size_t choose_span(const std::vector<std::size_t>& members, std::size_t capacity);
// The name of the n-th engine squad of a group, 0 is the name itself.
std::string span_name(std::string_view base, std::size_t span);

// Which group an engine squad name stands for, without regard to case as the engine compares names.
std::string folded(std::string_view name);
} // namespace npci
