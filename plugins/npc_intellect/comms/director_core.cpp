#include "director_core.hpp"

#include <algorithm>
#include <iterator>

namespace npci
{
bool read_catalog(std::string_view text_in, Catalog& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back(error);
        return false;
    }
    std::string format;
    if (!text(document, "format", format) || format != "npc-intellect-voice-catalog-v1")
    {
        problems.push_back("format is not npc-intellect-voice-catalog-v1");
        return false;
    }
    Catalog catalog;
    catalog.voices = texts(document, "voices");
    std::vector<LineClaim> claims;
    std::vector<bool> usable;
    if (const Json* const list = member(document, "claims"); list && list->IsArray())
        for (const Json& row : list->GetArray())
        {
            LineClaim claim;
            usable.push_back(read_claim(row, claim, "claim " + std::to_string(claims.size()), problems));
            claims.push_back(std::move(claim));
        }
    if (const Json* const list = member(document, "steps"); list && list->IsArray())
        for (const Json& row : list->GetArray())
        {
            StepSounds steps;
            text(row, "type", steps.type);
            text(row, "name", steps.name);
            text(row, "event", steps.event);
            if (steps.type.empty() || steps.name.empty() || steps.event.empty())
                problems.push_back("steps of \"" + steps.type + "\" are not complete and are left out");
            else
                catalog.steps.push_back(std::move(steps));
        }
    const Json* const takes = member(document, "takes");
    if (!takes || !takes->IsArray())
    {
        problems.push_back("takes is missing or not a list");
        return false;
    }
    for (const Json& row : takes->GetArray())
    {
        Take take;
        std::int64_t voice = -1;
        text(row, "event", take.event);
        text(row, "line", take.line);
        take.kinds = texts(row, "kinds");
        const bool known = integer(row, "voice", voice) && voice >= 0 &&
                           static_cast<std::uint64_t>(voice) < catalog.voices.size();
        bool good = known && real(row, "duration", take.duration) && take.duration > 0 && !take.event.empty() &&
                    !take.line.empty() && !take.kinds.empty();
        take.voice = static_cast<int>(voice);
        if (const Json* const list = member(row, "claims"); list && list->IsArray())
            for (const Json& at : list->GetArray())
            {
                std::int64_t index = -1;
                // A claim that cannot be read cannot be checked, so the take is not used.
                if (!number_of(at, index) || index < 0 || static_cast<std::uint64_t>(index) >= claims.size() ||
                    !usable[static_cast<std::size_t>(index)])
                    good = false;
                else
                    take.claims.push_back(claims[static_cast<std::size_t>(index)]);
            }
        if (good)
            catalog.takes.push_back(std::move(take));
        else
            problems.push_back("take \"" + take.event + "\" is not complete and is left out");
    }
    out = std::move(catalog);
    return true;
}

void Director::configure(Catalog catalog, const Luck& luck)
{
    const bool other_voices = catalog.voices != catalog_.voices;
    catalog_ = std::move(catalog);
    index_.clear();
    bags_.clear();
    for (std::size_t i = 0; i < catalog_.takes.size(); ++i)
        for (const std::string& kind : catalog_.takes[i].kinds)
            index_[{catalog_.takes[i].voice, kind}].push_back(i);
    if (!other_voices)
        return;
    // A number of the old list means somebody else in the new one. The soldiers stay known, so nobody has to be
    // introduced again. The order is fixed, so a replay gives the same voices.
    std::vector<std::pair<bool, Handle>> order;
    for (auto& [who, held] : cast_)
    {
        held.voice = -1;
        order.emplace_back(!held.leader, who);
    }
    if (!luck)
        return;
    std::sort(order.begin(), order.end());
    for (const auto& row : order)
        draw(cast_[row.second], luck(row.second));
}

bool Director::has_lines() const
{
    return !catalog_.takes.empty();
}

const Catalog& Director::catalog() const
{
    return catalog_;
}

int Director::cast(Handle soldier, SquadId squad, bool leader, Random& random, std::string own)
{
    Cast& his = cast_[soldier];
    his.squad = squad;
    his.leader = leader;
    his.own = std::move(own);
    return his.voice >= 0 ? his.voice : draw(his, random);
}

int Director::draw(Cast& soldier, Random& random) const
{
    if (catalog_.voices.empty())
        return -1;
    std::vector<std::size_t> uses(catalog_.voices.size(), 0);
    std::vector<bool> kept(catalog_.voices.size(), false);
    if (soldier.squad != kNoSquad)
        for (const auto& [who, held] : cast_)
            if (held.squad == soldier.squad && held.voice >= 0)
            {
                ++uses[static_cast<std::size_t>(held.voice)];
                kept[static_cast<std::size_t>(held.voice)] = kept[static_cast<std::size_t>(held.voice)] || held.leader;
            }
    const auto may_have = [&](std::size_t voice) {
        const std::string& name = catalog_.voices[voice];
        return soldier.own.empty() || name == soldier.own || name.starts_with(soldier.own + "_");
    };
    bool all_kept = true;
    for (std::size_t voice = 0; voice < kept.size(); ++voice)
        all_kept = all_kept && (kept[voice] || !may_have(voice));
    std::vector<std::size_t> best;
    for (std::size_t voice = 0; voice < uses.size(); ++voice)
    {
        if (!may_have(voice) || (kept[voice] && !all_kept))
            continue;
        if (!best.empty() && uses[voice] > uses[best.front()])
            continue;
        if (!best.empty() && uses[voice] < uses[best.front()])
            best.clear();
        best.push_back(voice);
    }
    if (best.empty())
        return -1;
    soldier.voice = static_cast<int>(best[random.index(best.size())]);
    return soldier.voice;
}

bool Director::assign(Handle soldier, int voice)
{
    if (voice < 0 || static_cast<std::size_t>(voice) >= catalog_.voices.size())
        return false;
    cast_[soldier].voice = voice;
    return true;
}

int Director::voice_of(Handle soldier) const
{
    const auto known = cast_.find(soldier);
    return known == cast_.end() ? -1 : known->second.voice;
}

void Director::moved(Handle soldier, SquadId squad, bool leader)
{
    if (const auto known = cast_.find(soldier); known != cast_.end())
    {
        known->second.squad = squad;
        known->second.leader = leader;
    }
}

void Director::forget(Handle soldier)
{
    cast_.erase(soldier);
}

void Director::clear()
{
    cast_.clear();
    bags_.clear();
}

void Director::squad_ended(SquadId squad)
{
    for (auto at = bags_.begin(); at != bags_.end();)
        at = at->first.first == squad ? bags_.erase(at) : std::next(at);
}

std::map<std::string, Director::Bag> Director::used(SquadId squad) const
{
    std::map<std::string, Bag> out;
    for (const auto& [key, bag] : bags_)
        if (key.first == squad && !bag.empty())
            out.emplace(key.second, bag);
    return out;
}

void Director::set_used(SquadId squad, const std::map<std::string, Bag>& lines)
{
    squad_ended(squad);
    for (const auto& [kind, bag] : lines)
        if (!bag.empty())
            bags_[{squad, kind}] = bag;
}

std::vector<const Take*> Director::fitting(int voice, const std::string& kind, const Event& facts,
                                           const std::function<bool(const Take&)>& playable) const
{
    std::vector<const Take*> out;
    const auto known = index_.find({voice, kind});
    if (known == index_.end())
        return out;
    for (const std::size_t at : known->second)
        if (const Take& take = catalog_.takes[at]; holds(take.claims, facts) && (!playable || playable(take)))
            out.push_back(&take);
    return out;
}

Choice Director::find(Handle speaker, const std::vector<std::string>& kinds, const Event& facts,
                      const std::function<bool(const Take&)>& playable) const
{
    Choice choice;
    const int voice = voice_of(speaker);
    choice.reason = voice < 0 ? "the speaker has no voice" : "no line";
    for (std::size_t i = 0; voice >= 0 && i < kinds.size(); ++i)
    {
        if (const std::vector<const Take*> fit = fitting(voice, kinds[i], facts, playable); !fit.empty())
            return {i == 0 ? CommResult::played : CommResult::generic, fit.front(), kinds[i], ""};
        if (index_.count({voice, kinds[i]}) > 0)
            choice.reason = "no line whose claims are true, or the game does not have it";
    }
    return choice;
}

Choice Director::pick(Handle speaker, SquadId squad, const std::vector<std::string>& kinds, const Event& facts,
                      const std::function<bool(const Take&)>& playable, Random& random,
                      const std::function<bool(const Take&)>& stale)
{
    Choice choice = find(speaker, kinds, facts, playable);
    if (!choice.take)
        return choice;
    struct Fit
    {
        const Take* take = nullptr;
        std::size_t kind = 0; // the closest it is for
    };
    // Every kind that says it truthfully adds its lines, so a kind with few of its own does not repeat them.
    std::vector<Fit> fit;
    for (std::size_t i = 0; i < kinds.size(); ++i)
        for (const Take* const take : fitting(voice_of(speaker), kinds[i], facts, playable))
            if (std::none_of(fit.begin(), fit.end(), [&](const Fit& row) { return row.take == take; }))
                fit.push_back({take, i});
    const auto bag_of = [&](const Fit& row) -> Bag& { return bags_[{squad, kinds[row.kind]}]; };
    const auto used = [&](const Fit& row) {
        const Bag& bag = bag_of(row);
        return std::find(bag.begin(), bag.end(), row.take->line) != bag.end();
    };
    std::vector<Fit> fresh;
    std::copy_if(fit.begin(), fit.end(), std::back_inserter(fresh), [&](const Fit& row) { return !used(row); });
    if (fresh.empty())
    {
        // The bag is empty for these takes: they all go back in, only those heard last wait 1 more turn.
        std::copy_if(fit.begin(), fit.end(), std::back_inserter(fresh),
                     [&](const Fit& row) { return bag_of(row).back() != row.take->line; });
        for (const Fit& row : fit)
        {
            Bag& bag = bag_of(row);
            bag.erase(std::remove(bag.begin(), bag.end(), row.take->line), bag.end());
        }
        if (fresh.empty())
            fresh = fit;
    }
    if (stale && !std::all_of(fresh.begin(), fresh.end(), [&](const Fit& row) { return stale(*row.take); }))
        fresh.erase(std::remove_if(fresh.begin(), fresh.end(), [&](const Fit& row) { return stale(*row.take); }),
                    fresh.end());
    const Fit& row = fresh[random.index(fresh.size())];
    choice.take = row.take;
    choice.kind = kinds[row.kind];
    choice.result = row.kind == 0 ? CommResult::played : CommResult::generic;
    bag_of(row).push_back(row.take->line);
    return choice;
}
} // namespace npci
