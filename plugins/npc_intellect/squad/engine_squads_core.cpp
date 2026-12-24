#include "engine_squads_core.hpp"

#include <charconv>

namespace npci
{
std::size_t span_of(std::string_view name, std::string_view base)
{
    const std::string given = folded(name), wanted = folded(base);
    if (given == wanted)
        return 0;
    if (given.size() < wanted.size() + 2 || given.compare(0, wanted.size(), wanted) != 0)
        return kNewSpan;
    std::size_t number = 0;
    const char* const end = given.data() + given.size();
    const std::from_chars_result read_to = std::from_chars(given.data() + wanted.size() + 1, end, number);
    // Made again and compared, so only a name span_name would give is taken.
    return read_to.ec == std::errc() && read_to.ptr == end && number > 1 &&
                   folded(span_name(base, number - 1)) == given
               ? number - 1
               : kNewSpan;
}

SquadId squad_named(const SquadBases& bases, std::string_view name, int team)
{
    for (const auto& [squad, base] : bases)
        if (base.first == team && span_of(name, base.second) != kNewSpan)
            return squad;
    return kNoSquad;
}

std::string squad_base(const SquadBases& bases, SquadId squad)
{
    const auto found = bases.find(squad);
    return found != bases.end() ? found->second.second : std::string();
}

std::string open_squad(std::string_view base, const std::map<std::string, std::size_t>& members,
                       std::size_t capacity)
{
    if (capacity == 0)
        return {};
    for (std::size_t span = 0;; ++span)
    {
        std::string name = span_name(base, span);
        const auto known = members.find(folded(name));
        if (known == members.end() || join_fits(known->second, capacity))
            return name;
    }
}

std::vector<EngineMove> seat_group(std::string_view base, const std::vector<EngineSeat>& men,
                                   std::map<std::string, std::size_t>& members, std::size_t capacity)
{
    std::vector<EngineMove> out;
    for (const EngineSeat& man : men)
    {
        if (!man.squad.empty() && span_of(man.squad, base) != kNewSpan)
            continue;
        std::string to = open_squad(base, members, capacity);
        if (to.empty())
            return out;
        if (!man.squad.empty())
            if (const auto old = members.find(folded(man.squad)); old != members.end() && old->second > 0)
                --old->second;
        ++members[folded(to)];
        out.push_back({man.who, std::move(to)});
    }
    return out;
}
} // namespace npci
