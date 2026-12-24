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

int Director::cast(Handle soldier, SquadId squad, bool leader, Random& random)
{
    Cast& his = cast_[soldier];
    his.squad = squad;
    his.leader = leader;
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
    const bool all_kept = std::all_of(kept.begin(), kept.end(), [](bool is) { return is; });
    std::vector<std::size_t> best;
    for (std::size_t voice = 0; voice < uses.size(); ++voice)
    {
        if (kept[voice] && !all_kept)
            continue;
        if (!best.empty() && uses[voice] > uses[best.front()])
            continue;
        if (!best.empty() && uses[voice] < uses[best.front()])
            best.clear();
        best.push_back(voice);
    }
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
        if (key.first == squad)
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
                      const std::function<bool(const Take&)>& playable, Random& random)
{
    Choice choice = find(speaker, kinds, facts, playable);
    if (!choice.take)
        return choice;
    const std::vector<const Take*> fit = fitting(voice_of(speaker), choice.kind, facts, playable);
    Bag& bag = bags_[{squad, choice.kind}];
    const auto used = [&](const Take* take) { return std::find(bag.begin(), bag.end(), take->line) != bag.end(); };
    std::vector<const Take*> fresh;
    for (const Take* const take : fit)
        if (!used(take))
            fresh.push_back(take);
    if (fresh.empty())
    {
        // The bag is empty for these takes: they all go back in, only the one heard last waits 1 more turn.
        const std::string last = bag.back();
        for (const Take* const take : fit)
            bag.erase(std::remove(bag.begin(), bag.end(), take->line), bag.end());
        for (const Take* const take : fit)
            if (take->line != last)
                fresh.push_back(take);
        if (fresh.empty())
            fresh = fit;
    }
    choice.take = fresh[random.index(fresh.size())];
    bag.push_back(choice.take->line);
    return choice;
}
} // namespace npci
