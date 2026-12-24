#include "deploy_core.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace npci
{
void DeployCore::configure(std::vector<DeployRow> rows)
{
    rows_ = std::move(rows);
}

void DeployCore::clear()
{
    units_.clear();
}

const DeployRow* DeployCore::row(std::string_view name) const
{
    const auto found =
        std::find_if(rows_.begin(), rows_.end(), [&](const DeployRow& one) { return one.name == name; });
    return found == rows_.end() ? nullptr : &*found;
}

void DeployCore::fight(SquadId squad, bool on, double now)
{
    Unit& unit = units_[squad];
    if (!on)
        unit.since = -1;
    else if (unit.since < 0)
        unit.since = now;
}

const DeployRow* DeployCore::next(SquadId squad, const std::vector<DeployMan>& men, const Tuning& tuning, double delay,
                                  double scale, double now, Handle& who, const Facts* facts) const
{
    const auto found = units_.find(squad);
    if (found == units_.end() || found->second.since < 0 || now - found->second.since < delay)
        return nullptr;
    const Unit& unit = found->second;

    // What was not sent out for the longest time comes first, so 1 kind does not crowd out the others.
    std::vector<std::pair<double, const DeployRow*>> order;
    for (const DeployRow& row : rows_)
    {
        const double rate = tuning(row.rate) * scale;
        const auto sent = unit.sent.find(row.name);
        const double last = sent == unit.sent.end() ? -1 : sent->second.last;
        if (rate <= 0 || (last >= 0 && now - last < 60 / rate))
            continue;
        if (sent != unit.sent.end() && sent->second.under_way != kNoHandle)
            continue;
        if (row.live > 0 && live(squad, row.name) >= row.live)
            continue;
        order.emplace_back(last, &row);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    for (const auto& [last, row] : order)
    {
        if (!row->when.empty() && (!facts || !passes(row->when, *facts)))
            continue;
        const auto asked = unit.asked.find(row->name);
        const DeployMan* best = nullptr;
        std::tuple<bool, double, double> best_cost;
        for (const DeployMan& man : men)
        {
            if (!man.free || man.distance < row->closest || (row->farthest > 0 && man.distance > row->farthest))
                continue;
            if (!row->needs.empty() && (!man.can || !man.can(row->needs)))
                continue;
            double before = -1;
            if (asked != unit.asked.end())
                if (const auto at = asked->second.find(man.who); at != asked->second.end())
                    before = at->second;
            if (before >= 0 && now - before < row->again)
                continue;
            // Both hands are busy meanwhile: the man nobody shoots at, then the best covered, then the 1 whose turn it
            // is.
            const std::tuple<bool, double, double> cost{man.seen, -man.cover, before};
            if (!best || cost < best_cost)
            {
                best = &man;
                best_cost = cost;
            }
        }
        if (best)
        {
            who = best->who;
            return row;
        }
    }
    return nullptr;
}

void DeployCore::begin(SquadId squad, const DeployRow& row, Handle who, double now)
{
    Unit& unit = units_[squad];
    unit.asked[row.name][who] = now;
    unit.sent[row.name].under_way = who;
}

void DeployCore::done(SquadId squad, const DeployRow& row, Handle who, bool worked, Handle made, double now)
{
    Unit& unit = units_[squad];
    unit.asked[row.name][who] = now;
    Sent& sent = unit.sent[row.name];
    if (sent.under_way == who)
        sent.under_way = kNoHandle;
    if (!worked)
        return;
    sent.last = now;
    if (made != kNoHandle)
        sent.machines.push_back(made);
}

void DeployCore::settle(const std::function<bool(Handle)>& there, const std::function<bool(SquadId)>& exists)
{
    for (auto at = units_.begin(); at != units_.end();)
    {
        if (!exists(at->first))
        {
            at = units_.erase(at);
            continue;
        }
        for (auto& [name, sent] : at->second.sent)
            sent.machines.erase(std::remove_if(sent.machines.begin(), sent.machines.end(),
                                               [&](Handle one) { return !there(one); }),
                                sent.machines.end());
        ++at;
    }
}

int DeployCore::live(SquadId squad, std::string_view row) const
{
    const auto unit = units_.find(squad);
    if (unit == units_.end())
        return 0;
    const auto sent = unit->second.sent.find(row);
    return sent == unit->second.sent.end() ? 0 : static_cast<int>(sent->second.machines.size());
}
} // namespace npci
