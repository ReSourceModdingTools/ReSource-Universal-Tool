#include "squad_sync.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <vector>

#include "../plugin.hpp"

namespace npci
{
namespace
{
using AddFn = void(__fastcall*)(void* squad, void* npc);
using FindCreateFn = void*(__fastcall*)(void* unused, void* npc, const char* name);

struct Layout
{
    std::uint32_t squad = 0, handle = 0;              // of an NPC
    std::uint32_t name = 0, members = 0, count = 0;   // of a squad
    std::size_t capacity = 0;
};

Layout g_layout;
AddFn g_add = nullptr;
FindCreateFn g_find_create = nullptr;
bool g_refusal_told = false;

// The engine keeps the pointer to a squad's name, so a name lives as long as the plugin.
const char* lasting(const std::string& name)
{
    static std::set<std::string> names;
    return names.insert(name).first->c_str();
}

std::string name_at(const void* squad)
{
    const char* const name = squad ? read<const char*>(squad, g_layout.name) : nullptr;
    return name ? std::string(name) : std::string();
}

std::size_t count_of(const void* squad)
{
    const std::int32_t held = read<std::int32_t>(squad, g_layout.count);
    return held > 0 ? static_cast<std::size_t>(held) : 0;
}

bool listed(const void* squad, Handle who)
{
    const std::size_t count = std::min(count_of(squad), g_layout.capacity);
    for (std::size_t i = 0; i < count; ++i)
        if (read<Handle>(squad, g_layout.members + i * sizeof(Handle)) == who)
            return true;
    return false;
}

bool full_for(const void* squad, const void* npc)
{
    return !join_fits(count_of(squad), g_layout.capacity) && !listed(squad, read<Handle>(npc, g_layout.handle));
}

// The last line of defense: here the engine would throw out another member.
void __fastcall hook_add(void* squad, void* npc)
{
    if (squad && npc && full_for(squad, npc))
    {
        if (!g_refusal_told)
            plugin::warn("squad: %s is full, the soldier goes to the next squad of the group", name_at(squad).c_str());
        g_refusal_told = true;
        return;
    }
    g_add(squad, npc);
}

void* __fastcall hook_find_create(void* unused, void* npc, const char* name)
{
    void* squad = g_find_create(unused, npc, name);
    if (!npc || !name || !squad || listed(squad, read<Handle>(npc, g_layout.handle)))
        return squad;
    // It was full and refused him: the next squad of the same name with a number takes him.
    for (std::size_t span = 1; squad && full_for(squad, npc); ++span)
        squad = g_find_create(unused, npc, lasting(span_name(name, span)));
    return squad;
}
} // namespace

bool SquadSync::load(Host& host)
{
    const Build& build = host.build();
    bool good = true;
    const auto needed = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
        const Field* const known = build.field(name);
        if (known && known->size == size)
        {
            out = known->at;
            return;
        }
        plugin::warn("squad: bindings lack the field %s", name);
        good = false;
    };
    Layout& l = g_layout;
    needed("npc.squad", 8, l.squad);
    needed("entity.handle", 4, l.handle);
    needed("squad.name", 8, l.name);
    needed("squad.members", 0, l.members);
    needed("squad.member_count", 4, l.count);
    std::int64_t capacity = 0;
    if (!build.value("squad.member_capacity", capacity) || capacity <= 0)
    {
        plugin::warn("squad: bindings lack the value squad.member_capacity");
        good = false;
    }
    if (!good)
        return false;
    l.capacity = static_cast<std::size_t>(capacity);
    if (!host.subscribe("add_to_squad", reinterpret_cast<void*>(&hook_add), reinterpret_cast<void**>(&g_add)) ||
        !host.subscribe("find_create_squad", reinterpret_cast<void*>(&hook_find_create),
                        reinterpret_cast<void**>(&g_find_create)))
        return false;
    return true;
}

void SquadSync::clear()
{
    last_.clear();
    bases_.clear();
    g_refusal_told = false;
}

void SquadSync::forget(Handle who)
{
    last_.erase(who);
}

SquadId SquadSync::named(std::string_view name, int team) const
{
    return squad_named(bases_, name, team);
}

std::string SquadSync::name_of(SquadId squad) const
{
    return squad_base(bases_, squad);
}

SquadId SquadSync::wanted(Coordinator& core, void* npc, Handle who, int team, bool known, double now)
{
    for (auto at = bases_.begin(); at != bases_.end();)
        at = core.groups().find(at->first) ? std::next(at) : bases_.erase(at);
    const std::string name = name_at(read<const void*>(npc, g_layout.squad));
    const auto [last, fresh] = last_.try_emplace(who, name);
    const bool changed = !fresh && last->second != name;
    last->second = name;
    if (known && !changed)
        return kNoSquad;
    // He left his group without the engine knowing it: his old squad is no longer his.
    if (name.empty() || (!known && !fresh && !changed))
        return core.create(team, now);
    if (const SquadId squad = named(name, team); squad != kNoSquad)
        return squad;
    const SquadId made = core.create(team, now);
    bases_[made] = {team, name};
    return made;
}

void SquadSync::settle(Host& host, Coordinator& core)
{
    if (!g_find_create)
        return;
    struct Man
    {
        void* npc = nullptr;
        SquadId group = kNoSquad;
        EngineSeat seat;
    };
    std::map<SquadId, std::vector<Man>> groups;
    std::map<std::string, std::size_t> counts;
    std::set<const void*> counted;
    for (const auto& [who, last] : last_)
    {
        void* const npc = host.npc(who);
        const SquadId group = npc ? core.groups().of(who) : kNoSquad;
        const Group* const held = core.groups().find(group);
        const GroupMember* const member = held ? held->find(who) : nullptr;
        if (!member || !member->believed_alive)
            continue;
        const void* const squad = read<const void*>(npc, g_layout.squad);
        Man man;
        man.npc = npc;
        man.group = group;
        man.seat.who = who;
        man.seat.squad = name_at(squad);
        if (squad && counted.insert(squad).second)
            counts[folded(man.seat.squad)] = count_of(squad);
        // The engine was told he is in a squad that did not take him.
        if (squad && !listed(squad, who))
            man.seat.squad.clear();
        groups[group].push_back(std::move(man));
    }
    for (auto& [group, men] : groups)
    {
        auto base = bases_.find(group);
        if (base == bases_.end())
        {
            // Alone and in no squad: the engine needs none either.
            if (men.size() < 2 && men.front().seat.squad.empty())
                continue;
            base = bases_.emplace(group, std::make_pair(core.groups().find(group)->team,
                                                        "npci_squad_" + std::to_string(group)))
                       .first;
        }
        // So the squads fill up in the same order every time.
        std::sort(men.begin(), men.end(), [](const Man& a, const Man& b) { return a.seat.who < b.seat.who; });
        std::vector<EngineSeat> seats;
        for (const Man& man : men)
            seats.push_back(man.seat);
        for (const EngineMove& move : seat_group(base->second.second, seats, counts, g_layout.capacity))
        {
            const auto man =
                std::find_if(men.begin(), men.end(), [&](const Man& one) { return one.seat.who == move.who; });
            g_find_create(nullptr, man->npc, lasting(move.to));
            last_[move.who] = name_at(read<const void*>(man->npc, g_layout.squad));
        }
    }
}
} // namespace npci
