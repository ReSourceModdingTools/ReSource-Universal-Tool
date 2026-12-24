#include "search_core.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace npci
{
void read_search_settings(const Json* object, SearchSettings& out, SettingsReport& report)
{
    SettingsSection section(object, "search", report);
    section.share("heading_weight", out.heading_weight);
    section.positive("seed_radius", out.seed_radius);
    section.share("core_share", out.core_share);
    section.positive("walk_speed", out.walk_speed);
    section.positive("sprint_speed", out.sprint_speed);
    section.positive("search_speed", out.search_speed);
    section.share("clear_chance", out.clear_chance);
    section.share("give_up_uncertainty", out.give_up_uncertainty);
    section.positive("give_up_after", out.give_up_after);
    section.number("least_duration", out.least_duration);
    section.positive("reach_time", out.reach_time);
    section.positive("look_interval", out.look_interval);
    section.positive("look_angle", out.look_angle);
    section.share("look_chance", out.look_chance);
    section.positive("reveal_step", out.reveal_step);
    if (out.sprint_speed < out.walk_speed)
        report.errors.push_back("search: sprint_speed is below walk_speed");
}

void BeliefModel::seed(const SearchSettings& settings, const Contact& last, const std::vector<SearchPlace>& places,
                       double now)
{
    who_ = last.who;
    updated_ = now;
    speed_ = std::clamp(static_cast<double>(length(last.velocity)), settings.walk_speed, settings.sprint_speed);
    link(places);

    const double spread_radius = std::max(static_cast<double>(last.error_radius), settings.seed_radius);
    const Vec3 heading = normalized(last.velocity);
    std::size_t nearest = 0;
    double total = 0;
    for (std::size_t i = 0; i < places_.size(); ++i)
    {
        Place& place = places_[i];
        const Vec3 offset = place.position - last.position;
        const double steps = static_cast<double>(length(offset)) / spread_radius;
        const double ahead = static_cast<double>(dot(normalized(offset), heading));
        place.weight = std::exp(-0.5 * steps * steps) * std::max(0.0, 1 + settings.heading_weight * ahead);
        total += place.weight;
        if (distance(place.position, last.position) < distance(places_[nearest].position, last.position))
            nearest = i;
    }
    // Every place is so far off that all weights vanished: then the nearest is the best guess there is.
    if (!places_.empty() && !(total > 0))
        places_[nearest].weight = 1;
    normalize();
}

void BeliefModel::link(const std::vector<SearchPlace>& places)
{
    places_.clear();
    std::map<std::uint32_t, std::size_t> index;
    for (const SearchPlace& place : places)
    {
        index[place.id] = places_.size();
        Place next;
        next.id = place.id;
        next.position = place.position;
        places_.push_back(next);
    }
    for (std::size_t i = 0; i < places.size(); ++i)
        for (const std::uint32_t neighbour : places[i].neighbours)
        {
            const auto found = index.find(neighbour);
            if (found != index.end() && found->second != i)
                places_[i].links.push_back(
                    {found->second, distance(places_[i].position, places_[found->second].position)});
        }
}

void BeliefModel::widen(const std::vector<SearchPlace>& places)
{
    if (places.empty())
        return;
    const std::vector<Place> before = std::move(places_);
    link(places);
    const auto nearest = [](const std::vector<Place>& all, const Vec3& to) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < all.size(); ++i)
            if (distance(all[i].position, to) < distance(all[best].position, to))
                best = i;
        return best;
    };
    for (const Place& old : before)
    {
        Place& now_there = places_[nearest(places_, old.position)];
        now_there.weight += old.weight;
        // Only where the 2 are each other's nearest is it the same ground.
        if (old.cleared && &before[nearest(before, now_there.position)] == &old)
            now_there.cleared = true;
    }
    normalize();
}

void BeliefModel::favour(const Vec3& centre, float radius, double factor)
{
    for (Place& place : places_)
        if (distance(place.position, centre) <= radius)
            place.weight *= factor;
    normalize();
}

bool BeliefModel::empty() const
{
    return places_.empty();
}

std::vector<BeliefModel::Way> BeliefModel::ways() const
{
    std::vector<Way> result;
    for (const Place& place : places_)
        for (const Link& next : place.links)
            result.push_back({place.position, places_[next.to].position,
                              place.weight / static_cast<double>(place.links.size())});
    return result;
}

void BeliefModel::normalize()
{
    double total = 0;
    for (const Place& place : places_)
        total += place.weight;
    if (total > 0)
        for (Place& place : places_)
            place.weight /= total;
}

void BeliefModel::spread(double now)
{
    const double seconds = now - updated_;
    if (seconds <= 0)
        return;
    updated_ = now;
    std::vector<double> next(places_.size(), 0.0);
    for (std::size_t i = 0; i < places_.size(); ++i)
    {
        const Place& place = places_[i];
        double leaves = 0;
        for (const Link& link : place.links)
        {
            const double reach = link.length > 0 ? std::min(1.0, speed_ * seconds / static_cast<double>(link.length))
                                                 : 1.0;
            const double part = place.weight * reach / static_cast<double>(place.links.size() + 1);
            next[link.to] += part;
            leaves += part;
        }
        next[i] += place.weight - leaves;
    }
    // A place is open again when it could be where the opponent slipped to: likelier than an average place.
    const double average = places_.empty() ? 0 : 1.0 / static_cast<double>(places_.size());
    for (std::size_t i = 0; i < places_.size(); ++i)
    {
        places_[i].weight = next[i];
        if (places_[i].cleared && next[i] > average)
            places_[i].cleared = false;
    }
}

void BeliefModel::looked(std::uint32_t place, double see_chance, double share_seen, bool done)
{
    for (Place& known : places_)
        if (known.id == place)
        {
            const double missed = 1 - std::clamp(see_chance, 0.0, 1.0) * std::clamp(share_seen, 0.0, 1.0);
            known.weight *= missed;
            known.cleared = known.cleared || done;
        }
    normalize();
}

double BeliefModel::weight(std::uint32_t place) const
{
    for (const Place& known : places_)
        if (known.id == place)
            return known.weight;
    return 0;
}

std::vector<std::size_t> BeliefModel::core(const SearchSettings& settings) const
{
    std::vector<std::size_t> order(places_.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return places_[a].weight > places_[b].weight; });
    double held = 0;
    std::size_t count = 0;
    while (count < order.size() && held < settings.core_share)
        held += places_[order[count++]].weight;
    order.resize(count);
    return order;
}

double BeliefModel::uncertainty(const SearchSettings& settings) const
{
    // 1 place left is certainty, even when it is the only one there ever was.
    if (places_.size() < 2)
        return places_.empty() ? 1 : 0;
    const std::size_t needed = core(settings).size();
    return needed == 0 ? 1 : static_cast<double>(needed - 1) / static_cast<double>(places_.size() - 1);
}

Belief BeliefModel::result(const SearchSettings& settings) const
{
    Belief belief;
    belief.who = who_;
    for (const Place& place : places_)
        belief.places.push_back({place.id, place.position, place.weight, place.cleared});
    const std::vector<std::size_t> inside = core(settings);
    double total = 0;
    for (const std::size_t i : inside)
    {
        belief.centre = belief.centre + places_[i].position * static_cast<float>(places_[i].weight);
        total += places_[i].weight;
    }
    if (total > 0)
        belief.centre = belief.centre * static_cast<float>(1 / total);
    for (const std::size_t i : inside)
        belief.radius = std::max(belief.radius, distance(belief.centre, places_[i].position));
    belief.uncertainty = uncertainty(settings);
    return belief;
}

bool Search::Place::all_seen() const
{
    return std::all_of(seen.begin(), seen.end(), [](bool one) { return one; });
}

bool Search::begin(const SearchSettings& settings, const Contact& last, const std::vector<SearchPlace>& places,
                   double now)
{
    if (last.who == kNoHandle || last.confidence <= 0 || places.empty())
        return false;
    end();
    for (const SearchPlace& place : places)
    {
        Place next;
        next.place = place;
        next.seen.assign(std::max<std::uint32_t>(1, place.spots), false);
        places_[place.id] = next;
    }
    target_ = last.who;
    started_ = now;
    evidence_ = now;
    belief_.seed(settings, last, places, now);
    phase_ = SearchPhase::running;
    told_ = phase_;
    return true;
}

std::vector<SearchTask> Search::tasks(const SearchSettings& settings, const std::vector<Searcher>& searchers)
{
    std::vector<SearchTask> result;
    if (phase_ != SearchPhase::running)
        return result;
    for (std::size_t i = 0; i < searchers.size(); i += 2)
    {
        const Searcher& check = searchers[i];
        const Handle cover = i + 1 < searchers.size() ? searchers[i + 1].who : kNoHandle;
        Place* chosen = nullptr;
        for (auto& [id, place] : places_)
            if (!place.all_seen() && place.check == check.who)
                chosen = &place;
        if (!chosen)
        {
            double best = -1;
            for (auto& [id, place] : places_)
            {
                if (place.all_seen() || place.check != kNoHandle)
                    continue;
                const double travel =
                    1 + static_cast<double>(distance(check.position, place.place.position)) / settings.search_speed;
                const double worth = belief_.weight(id) * place.place.hiding / travel;
                if (worth > best)
                {
                    best = worth;
                    chosen = &place;
                }
            }
        }
        if (!chosen)
            continue;
        chosen->check = check.who;
        chosen->cover = cover;
        SearchTask task;
        task.place = chosen->place.id;
        task.position = chosen->place.position;
        task.check = check.who;
        task.cover = cover;
        result.push_back(task);
    }
    return result;
}

bool Search::sector_clear(std::uint32_t sector) const
{
    for (const auto& [id, place] : places_)
        if (place.place.sector == sector && !place.all_seen())
            return false;
    return true;
}

bool Search::spot_seen(const SearchSettings& settings, std::uint32_t place, std::uint32_t spot, double see_chance,
                       std::uint32_t& sector)
{
    const auto found = places_.find(place);
    if (phase_ != SearchPhase::running || found == places_.end() || spot >= found->second.seen.size())
        return false;
    Place& held = found->second;
    belief_.looked(place, see_chance, 1.0 / static_cast<double>(held.seen.size()), false);
    if (see_chance < settings.clear_chance || held.seen[spot])
        return false;
    held.seen[spot] = true;
    if (!held.all_seen())
        return false;
    // The parts were seen 1 after the other; together they are a full look at the place.
    belief_.looked(place, see_chance, 1, true);
    held.check = kNoHandle;
    held.cover = kNoHandle;
    sector = held.place.sector;
    return sector_clear(sector);
}

void Search::reported(std::uint32_t sector, double now)
{
    if (sector_clear(sector))
        reported_[sector] = now;
}

void Search::release(Handle searcher)
{
    for (auto& [id, place] : places_)
    {
        if (place.check == searcher)
        {
            place.check = kNoHandle;
            place.cover = kNoHandle;
        }
        if (place.cover == searcher)
            place.cover = kNoHandle;
    }
}

void Search::evidence(const SearchSettings& settings, const Contact& last, bool in_sight, double now)
{
    if (phase_ != SearchPhase::running || last.who != target_)
        return;
    evidence_ = now;
    if (in_sight)
    {
        phase_ = SearchPhase::found;
        return;
    }
    // A new sign moves the belief. What was seen before says little about where the target is now.
    std::vector<SearchPlace> places;
    for (auto& [id, place] : places_)
    {
        places.push_back(place.place);
        place.seen.assign(place.seen.size(), false);
        place.check = kNoHandle;
        place.cover = kNoHandle;
    }
    reported_.clear();
    belief_.seed(settings, last, places, now);
}

bool Search::update(const SearchSettings& settings, double now)
{
    if (phase_ == SearchPhase::running)
    {
        belief_.spread(now);
        const bool all_seen =
            std::all_of(places_.begin(), places_.end(), [](const auto& entry) { return entry.second.all_seen(); });
        const bool no_sign = now - evidence_ > settings.give_up_after;
        const bool could_be_anywhere = now - started_ >= settings.least_duration &&
                                       belief_.uncertainty(settings) > settings.give_up_uncertainty;
        if (all_seen)
            phase_ = SearchPhase::cleared;
        else if (no_sign || could_be_anywhere)
            phase_ = SearchPhase::given_up;
    }
    return std::exchange(told_, phase_) != phase_;
}

bool Search::give_up()
{
    if (phase_ != SearchPhase::running)
        return false;
    phase_ = SearchPhase::given_up;
    return true;
}

void Search::end()
{
    phase_ = SearchPhase::none;
    told_ = phase_;
    target_ = kNoHandle;
    places_.clear();
    reported_.clear();
    belief_ = BeliefModel();
}

SearchState Search::state(const SearchSettings& settings) const
{
    SearchState result;
    result.phase = phase_;
    result.target = target_;
    result.started = started_;
    result.last_evidence = evidence_;
    result.uncertainty = belief_.uncertainty(settings);
    std::map<std::uint32_t, SearchSector> sectors;
    for (const auto& [id, place] : places_)
    {
        SearchSector& sector = sectors[place.place.sector];
        sector.id = place.place.sector;
        sector.spots += static_cast<std::uint32_t>(place.seen.size());
        sector.seen += static_cast<std::uint32_t>(std::count(place.seen.begin(), place.seen.end(), true));
    }
    for (auto& [id, sector] : sectors)
    {
        sector.clear = sector.seen == sector.spots;
        const auto said = reported_.find(id);
        if (said != reported_.end())
            sector.reported = said->second;
        result.sectors.push_back(sector);
    }
    return result;
}

const BeliefModel& Search::belief() const
{
    return belief_;
}
} // namespace npci
