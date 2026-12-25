#include "assign_core.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace npci
{
std::vector<std::size_t> assign(const std::vector<std::vector<double>>& cost)
{
    const std::size_t rows = cost.size();
    std::vector<std::size_t> out(rows, kUnassigned);
    if (rows == 0 || cost.front().empty())
        return out;
    const std::size_t columns = cost.front().size();
    // Forbidden pairs become dearer than any allowed solution, and enough dummy columns let a row stay free.
    double largest = 1;
    for (const std::vector<double>& row : cost)
        for (const double value : row)
            if (std::isfinite(value))
                largest = std::max(largest, std::abs(value));
    const double dear = (largest + 1) * static_cast<double>(rows + 1) * 2;
    const std::size_t width = columns + rows;
    const auto at = [&](std::size_t row, std::size_t column) {
        if (column >= columns)
            return dear;
        const double value = cost[row][column];
        return std::isfinite(value) ? value : dear * 2;
    };
    const double infinite = std::numeric_limits<double>::infinity();
    std::vector<double> u(rows + 1, 0), v(width + 1, 0);
    std::vector<std::size_t> match(width + 1, 0), way(width + 1, 0);
    for (std::size_t row = 1; row <= rows; ++row)
    {
        match[0] = row;
        std::size_t column = 0;
        std::vector<double> least(width + 1, infinite);
        std::vector<bool> used(width + 1, false);
        do
        {
            used[column] = true;
            const std::size_t current = match[column];
            double delta = infinite;
            std::size_t next = 0;
            for (std::size_t j = 1; j <= width; ++j)
            {
                if (used[j])
                    continue;
                const double value = at(current - 1, j - 1) - u[current] - v[j];
                if (value < least[j])
                {
                    least[j] = value;
                    way[j] = column;
                }
                if (least[j] < delta)
                {
                    delta = least[j];
                    next = j;
                }
            }
            for (std::size_t j = 0; j <= width; ++j)
                if (used[j])
                {
                    u[match[j]] += delta;
                    v[j] -= delta;
                }
                else
                    least[j] -= delta;
            column = next;
        } while (match[column] != 0);
        do
        {
            const std::size_t before = way[column];
            match[column] = match[before];
            column = before;
        } while (column != 0);
    }
    for (std::size_t j = 1; j <= columns; ++j)
        if (match[j] != 0 && std::isfinite(cost[match[j] - 1][j - 1]))
            out[match[j] - 1] = j - 1;
    return out;
}

double WeaponFigures::burst_seconds() const
{
    return shots_per_second > 0 ? std::max(1.0, burst_shots) / shots_per_second : 0.0;
}

double Candidate::of_his_own(std::string_view name) const
{
    return fact(person, name, name == "engage_near" ? weapon.standoff : name == "engage_far" ? weapon.reach : 0.0);
}

std::vector<Facts> rank_abilities(const std::vector<Candidate>& men)
{
    std::vector<Facts> out(men.size());
    const auto rank = [&](const char* name, const std::function<double(const Candidate&)>& value) {
        double low = kAnyNumber, high = -kAnyNumber;
        for (const Candidate& man : men)
        {
            low = std::min(low, value(man));
            high = std::max(high, value(man));
        }
        for (std::size_t i = 0; i < men.size(); ++i)
            // Where all are alike the ability decides nothing.
            out[i][name] = high > low ? (value(men[i]) - low) / (high - low) : 0.0;
    };
    const auto volume = [](const Candidate& man) {
        const double cycle = man.weapon.burst_seconds() + man.weapon.burst_rest;
        return cycle > 0 ? std::max(1.0, man.weapon.burst_shots) / cycle : 0.0;
    };
    rank("volume", volume);
    rank("endurance", [&](const Candidate& man) {
        const double rate = volume(man);
        return rate > 0 ? man.weapon.magazine / rate : 0.0;
    });
    rank("reach", [](const Candidate& man) { return man.weapon.reach; });
    // What is known about the men themselves. A name nobody has a value for is no ability at all.
    std::set<std::string, std::less<>> names;
    for (const Candidate& man : men)
        for (const auto& [name, value] : man.person)
            names.insert(name);
    for (const std::string& name : names)
        rank(name.c_str(), [&](const Candidate& man) { return man.of_his_own(name); });
    // Without such knowledge the weapon in his hands says from where he fights.
    rank("engage_near", [](const Candidate& man) { return man.of_his_own("engage_near"); });
    rank("engage_far", [](const Candidate& man) { return man.of_his_own("engage_far"); });
    rank("standoff", [](const Candidate& man) { return man.weapon.standoff; });
    rank("close", [&](const Candidate& man) { return man.weapon.close_damage * volume(man); });
    rank("suppress", [](const Candidate& man) { return man.weapon.suppresses; });
    rank("grenade", [](const Candidate& man) { return man.weapon.grenades; });
    rank("machine", [](const Candidate& man) { return man.weapon.mechanical; });
    rank("health", [](const Candidate& man) { return man.health; });
    rank("command", [](const Candidate& man) { return man.rank; });
    rank("unnoticed", [](const Candidate& man) { return 1 - man.noticed; });
    rank("watched", [](const Candidate& man) { return man.noticed; });
    return out;
}

std::vector<std::size_t> assign_roles(const PlanTemplate& plan, const std::vector<int>& counts,
                                      const std::vector<Candidate>& men, double switch_margin)
{
    std::vector<std::size_t> out(men.size(), kUnassigned);
    if (counts.size() != plan.roles.size())
        return out;
    std::vector<std::size_t> seats;
    for (std::size_t role = 0; role < counts.size(); ++role)
        for (int i = 0; i < counts[role]; ++i)
            seats.push_back(role);
    if (seats.empty() || men.empty())
        return out;
    const std::vector<Facts> abilities = rank_abilities(men);
    std::vector<std::vector<double>> cost(men.size(), std::vector<double>(seats.size(), 0));
    for (std::size_t i = 0; i < men.size(); ++i)
        for (std::size_t seat = 0; seat < seats.size(); ++seat)
        {
            const PlanRole& role = plan.roles[seats[seat]];
            if ((role.attacks && !men[i].may_attack) || (role.advances && !men[i].may_advance))
            {
                cost[i][seat] = kForbidden;
                continue;
            }
            double sum = 0, weights = 0;
            for (const auto& [ability, weight] : role.suits)
            {
                if (abilities[i].find(ability) == abilities[i].end())
                    continue;
                sum += weight * fact(abilities[i], ability);
                weights += std::abs(weight);
            }
            const double fit = weights > 0 ? sum / weights : 0.0;
            cost[i][seat] = -fit - (men[i].role == role.name ? switch_margin : 0.0);
        }
    const std::vector<std::size_t> found = assign(cost);
    for (std::size_t i = 0; i < men.size(); ++i)
        if (found[i] != kUnassigned)
            out[i] = seats[found[i]];
    return out;
}

std::vector<std::size_t> cast_roles(const PlanTemplate& plan, const std::vector<Candidate>& men, double switch_margin)
{
    std::vector<std::size_t> out(men.size(), kUnassigned);
    std::vector<Candidate> rest;
    std::vector<std::size_t> places;
    for (std::size_t i = 0; i < men.size(); ++i)
    {
        for (std::size_t role = 0; role < plan.roles.size() && out[i] == kUnassigned; ++role)
        {
            const PlanRole& row = plan.roles[role];
            const bool able = (!row.attacks || men[i].may_attack) && (!row.advances || men[i].may_advance);
            if (able && std::any_of(row.asks.begin(), row.asks.end(), [&](const std::vector<FactTest>& group) {
                    return passes(group, men[i].person);
                }))
                out[i] = role;
        }
        if (out[i] == kUnassigned)
        {
            rest.push_back(men[i]);
            places.push_back(i);
        }
    }
    const std::vector<std::size_t> found =
        assign_roles(plan, size_roles(plan, static_cast<int>(rest.size())), rest, switch_margin);
    for (std::size_t i = 0; i < rest.size(); ++i)
        out[places[i]] = found[i];
    return out;
}

std::size_t shooters_allowed(double share, std::size_t men, double least)
{
    // The small part keeps 0.5 of 4 men at 2 although numbers are not exact.
    return static_cast<std::size_t>(std::max(least, std::ceil(static_cast<double>(men) * share - 1e-9)));
}

std::vector<std::size_t> assign_targets(const TargetSettings& set, const std::vector<TargetView>& targets,
                                        const std::vector<ShooterView>& men)
{
    std::vector<std::size_t> out(men.size(), kUnassigned);
    if (targets.empty() || men.empty())
        return out;
    const std::size_t room = shooters_allowed(set.shooters, men.size(), set.least_shooters);
    // The first seat of each target is worth more than everything else together, so that all targets are watched
    // before 1 gets a second man. With too few men the most dangerous come first.
    double most = 0;
    for (const TargetView& target : targets)
        most = std::max(most, set.any + target.threat + set.keep);
    const double first = 1 + 2 * most * static_cast<double>(men.size());
    std::vector<std::vector<double>> cost(men.size(), std::vector<double>(targets.size() * room, kForbidden));
    for (std::size_t i = 0; i < men.size(); ++i)
        for (std::size_t t = 0; t < targets.size(); ++t)
        {
            const double chance = t < men[i].chance.size() ? men[i].chance[t] : 0.0;
            double worth = chance * (set.any + targets[t].threat) + (men[i].first ? most : 0.0);
            if (men[i].current == targets[t].who)
                worth += set.keep;
            double share = 1;
            for (std::size_t seat = 0; seat < room; ++seat)
            {
                cost[i][t * room + seat] = -(worth * share) - (seat == 0 ? first + targets[t].threat : 0.0);
                share *= set.extra;
            }
        }
    const std::vector<std::size_t> found = assign(cost);
    for (std::size_t i = 0; i < men.size(); ++i)
        if (found[i] != kUnassigned)
            out[i] = found[i] / room;
    return out;
}

std::vector<std::size_t> cover_sectors(const std::vector<Sector>& sectors, const std::vector<Watcher>& men,
                                       double turn_weight)
{
    std::vector<std::size_t> out(men.size(), kUnassigned);
    if (sectors.empty() || men.empty())
        return out;
    const std::size_t room = (men.size() + sectors.size() - 1) / sectors.size();
    // A second man on a sector costs more than the longest turns of all men together.
    const double second = 1 + (turn_weight + 2) * static_cast<double>(men.size());
    std::vector<std::vector<double>> cost(men.size(), std::vector<double>(sectors.size() * room, 0));
    for (std::size_t i = 0; i < men.size(); ++i)
        for (std::size_t s = 0; s < sectors.size(); ++s)
        {
            const Vec3 to = normalized(sectors[s].point - men[i].position);
            // 0 when he already looks there, 1 when it is behind him.
            const double turn = (1 - static_cast<double>(dot(to, normalized(men[i].facing)))) / 2;
            const double effort = turn_weight * turn + (sectors[s].rear ? men[i].busy : 0.0);
            for (std::size_t seat = 0; seat < room; ++seat)
                cost[i][s * room + seat] =
                    effort - sectors[s].belief / static_cast<double>(seat + 1) + second * static_cast<double>(seat);
        }
    const std::vector<std::size_t> found = assign(cost);
    for (std::size_t i = 0; i < men.size(); ++i)
        if (found[i] != kUnassigned)
            out[i] = found[i] / room;
    return out;
}

TimeWindows solve_times(std::size_t points, const std::vector<TimeLink>& links)
{
    TimeWindows out;
    out.earliest.assign(points, 0);
    out.latest.assign(points, kForbidden);
    if (points == 0)
        return out;
    out.latest[0] = 0;
    // Each round carries every bound 1 link farther. A bound that still moves after as many rounds as there are
    // points runs in a circle: the links contradict each other.
    for (std::size_t round = 0; round <= points; ++round)
    {
        bool moved = false;
        const auto raise = [&](double& value, double to) {
            if (to > value + 1e-9)
            {
                value = to;
                moved = true;
            }
        };
        const auto lower = [&](double& value, double to) {
            if (to < value - 1e-9)
            {
                value = to;
                moved = true;
            }
        };
        for (const TimeLink& link : links)
        {
            if (link.from >= points || link.to >= points || link.least > link.most)
                return out;
            raise(out.earliest[link.to], out.earliest[link.from] + link.least);
            if (std::isfinite(link.most))
                raise(out.earliest[link.from], out.earliest[link.to] - link.most);
            if (std::isfinite(out.latest[link.from]) && std::isfinite(link.most))
                lower(out.latest[link.to], out.latest[link.from] + link.most);
            if (std::isfinite(out.latest[link.to]))
                lower(out.latest[link.from], out.latest[link.to] - link.least);
        }
        if (!moved)
        {
            out.holds = out.earliest[0] <= 0;
            for (std::size_t i = 0; i < points; ++i)
                out.holds = out.holds && out.earliest[i] <= out.latest[i] + 1e-9;
            return out;
        }
    }
    return out;
}

Schedule time_arrival(const std::vector<Mover>& movers, double window)
{
    Schedule out;
    const std::size_t meet = movers.size() + 1;
    std::vector<TimeLink> links;
    // Nobody can start before now, so the slowest sets the common moment and the others wait for him.
    for (std::size_t i = 0; i < movers.size(); ++i)
    {
        const double after = movers[i].travel - movers[i].lead;
        links.push_back({0, i + 1, 0, kForbidden});
        links.push_back({i + 1, meet, after - std::max(0.0, window), kForbidden});
        out.meet = std::max(out.meet, after);
    }
    links.push_back({0, meet, out.meet, out.meet});
    const TimeWindows times = solve_times(movers.size() + 2, links);
    for (std::size_t i = 0; i < movers.size(); ++i)
    {
        const double start = std::max(0.0, out.meet + movers[i].lead - movers[i].travel);
        out.start.push_back(start);
        out.slack.push_back(times.holds ? std::max(0.0, times.latest[i + 1] - start) : 0.0);
    }
    return out;
}

bool PlayedGround::known() const
{
    return start < regions.size() && !own_rate.points.empty() && !enemy_rate.points.empty();
}

std::vector<std::size_t> played_way(const PlayedGround& ground, bool hidden, bool away, double open_cost)
{
    const std::size_t count = ground.regions.size();
    if (ground.start >= count)
        return {};
    std::vector<double> watched(count, 0); // how well the enemy sees each region
    std::size_t goal = ground.start;
    for (std::size_t to = 0; to < count; ++to)
        for (const PlayedRegion& from : ground.regions)
            if (from.enemy > 0)
                watched[to] += from.enemy * from.seen[to];
    std::vector<double> cost(count, kForbidden);
    std::vector<std::size_t> before(count, count);
    std::vector<bool> done(count, false);
    cost[ground.start] = 0;
    for (;;)
    {
        std::size_t next = count;
        for (std::size_t i = 0; i < count; ++i)
            if (!done[i] && std::isfinite(cost[i]) && (next == count || cost[i] < cost[next]))
                next = i;
        if (next == count)
            break;
        done[next] = true;
        for (const PlayedWay& way : ground.regions[next].ways)
        {
            const double open = hidden || away ? watched[way.to] * open_cost : 0.0;
            const double to = cost[next] + way.seconds * (1 + open);
            if (to < cost[way.to])
            {
                cost[way.to] = to;
                before[way.to] = next;
            }
        }
    }
    // Forward: where he most likely is. Away: the nearest place he sees least of.
    for (std::size_t i = 0; i < count; ++i)
    {
        if (!done[i])
            continue;
        const bool better = away ? watched[i] < watched[goal] || (watched[i] == watched[goal] && cost[i] < cost[goal])
                                 : ground.regions[i].enemy > ground.regions[goal].enemy;
        if (better)
            goal = i;
    }
    std::vector<std::size_t> out{goal};
    while (out.back() != ground.start)
        out.push_back(before[out.back()]);
    std::reverse(out.begin(), out.end());
    return out;
}

void Lookahead::begin(const LookaheadSettings& set, std::vector<PlayedPlan> plans, PlayedGround ground)
{
    set_ = set;
    plans_ = std::move(plans);
    ground_ = std::move(ground);
    at_ = 0;
    run_ = 0;
    sum_ = 0;
}

double Lookahead::taken_at(std::size_t at) const
{
    if (!ground_.known())
        return set_.loss_rate;
    double sum = 0;
    for (const PlayedRegion& from : ground_.regions)
        if (from.enemy > 0)
            sum += from.enemy * from.seen[at] *
                   ground_.enemy_rate.at(static_cast<double>(distance(from.centre, ground_.regions[at].centre)));
    return sum;
}

double Lookahead::dealt_from(std::size_t at) const
{
    if (!ground_.known())
        return set_.loss_rate;
    double sum = 0;
    const PlayedRegion& own = ground_.regions[at];
    for (std::size_t to = 0; to < ground_.regions.size(); ++to)
        if (ground_.regions[to].enemy > 0)
            sum += ground_.regions[to].enemy * own.seen[to] *
                   ground_.own_rate.at(static_cast<double>(distance(own.centre, ground_.regions[to].centre)));
    return sum;
}

void Lookahead::look_at_plan()
{
    way_.clear();
    reached_.clear();
    if (at_ >= plans_.size() || !ground_.known())
        return;
    bool hidden = false, moves = false;
    const PlanTemplate& plan = *plans_[at_].plan;
    for (const PlanStep& step : plan.steps)
        for (const StepOrder& order : step.orders)
        {
            const PlanRole* const role = plan.role(order.role);
            moves = moves || (role && !order.place.empty() && (role->advances || role->attacks));
            hidden = hidden || order.intent == kStealthIntent;
        }
    if (moves || plan.withdraws)
        way_ = played_way(ground_, hidden, plan.withdraws, set_.cover_factor > 0 ? 1 / set_.cover_factor : 1);
    if (way_.empty())
        way_.push_back(ground_.start);
    double seconds = 0;
    for (std::size_t i = 0; i < way_.size(); ++i)
    {
        if (i > 0)
            for (const PlayedWay& way : ground_.regions[way_[i - 1]].ways)
                if (way.to == way_[i])
                {
                    seconds += way.seconds;
                    break;
                }
        reached_.push_back(seconds);
    }
}

bool Lookahead::step(Random& dice)
{
    if (at_ >= plans_.size() || set_.tick <= 0 || set_.runs <= 0)
        return true;
    if (run_ <= 0)
        look_at_plan();
    PlayedPlan& played = plans_[at_];
    double men = played.men, enemy = played.enemy;
    std::size_t stage = 0;
    double in_step = 0, moved = 0;
    for (double time = 0; time < set_.seconds && men > 0 && enemy > 0 && stage < played.plan->steps.size();
         time += set_.tick)
    {
        const PlanStep& now = played.plan->steps[stage];
        double shooting = 0, open = 0;
        for (const StepOrder& order : now.orders)
        {
            const PlanRole* const role = played.plan->role(order.role);
            if (!role)
                continue;
            if (role->fires || (!order.fire.empty() && order.fire != "hold"))
                shooting = std::max(shooting, played.fire_share);
            if (!order.place.empty() && (role->advances || role->attacks || played.plan->withdraws))
                open = std::max(open, 1 - played.fire_share);
        }
        // Where those who move are by now. Only the steps that move bring them on.
        std::size_t place = 0;
        while (place + 1 < reached_.size() && reached_[place + 1] <= moved)
            ++place;
        const std::size_t here = way_.empty() ? 0 : way_[place];
        const double down = shooting > 0 ? set_.down_factor : 1.0;
        const double share = 1 - played.fire_share; // of the men who are out there
        const double taken = taken_at(ground_.start) * (1 - share) * set_.cover_factor +
                             taken_at(here) * share * (open > 0 ? 1.0 : set_.cover_factor);
        men -= enemy * taken * down * dice.range(1 - set_.luck, 1 + set_.luck) * set_.tick;
        // The enemy sits in cover until somebody is beside him; then he is in the open too.
        const double part = reached_.size() > 1
                                ? static_cast<double>(place) / static_cast<double>(reached_.size() - 1)
                                : static_cast<double>(stage) / static_cast<double>(played.plan->steps.size());
        const double beside = played.plan->withdraws ? 0.0 : part;
        const double reach = set_.cover_factor + (1 - set_.cover_factor) * beside;
        const double dealt = dealt_from(ground_.start) * shooting + dealt_from(here) * share * beside;
        enemy -= men * dealt * reach * dice.range(1 - set_.luck, 1 + set_.luck) * set_.tick;
        in_step += set_.tick;
        if (open > 0)
            moved += set_.tick;
        // A step takes the time it is planned for, and moving takes as long as the ground makes it.
        const bool there = open <= 0 || reached_.empty() || moved >= reached_.back();
        if (in_step >= now.expected && (there || stage + 1 < played.plan->steps.size()))
        {
            in_step = 0;
            ++stage;
        }
    }
    const double kept = played.men > 0 ? std::max(0.0, men) / played.men : 0.0;
    const double left = played.enemy > 0 ? std::max(0.0, enemy) / played.enemy : 0.0;
    sum_ += kept - left;
    run_ += 1;
    if (run_ >= set_.runs)
    {
        played.worth = sum_ / run_;
        run_ = 0;
        sum_ = 0;
        ++at_;
    }
    return at_ >= plans_.size();
}

const std::vector<PlayedPlan>& Lookahead::results() const
{
    return plans_;
}

void read_lookahead_settings(const Json& root, LookaheadSettings& out, Problems& problems)
{
    using L = LookaheadSettings;
    static constexpr NumberKey<L> kKeys[] = {
        {"seconds", &L::seconds, 0, kAnyNumber},     {"tick_s", &L::tick, 0.001, kAnyNumber},
        {"runs", &L::runs, 1, kAnyNumber},           {"weight", &L::weight, 0, kAnyNumber},
        {"luck", &L::luck, 0, 1},
        {"loss_rate", &L::loss_rate, 0, kAnyNumber}, {"cover_factor", &L::cover_factor, 0, 1},
        {"down_factor", &L::down_factor, 0, 1},
    };
    if (const Json* const object = object_of(root, "lookahead", "npc-tactics", problems))
        read_numbers(*object, out, kKeys, "lookahead", problems);
}

void read_target_settings(const Json& root, TargetSettings& out, Problems& problems)
{
    using A = TargetSettings;
    static constexpr NumberKey<A> kKeys[] = {
        {"any", &A::any, 0, kAnyNumber},
        {"keep", &A::keep, 0, kAnyNumber},
        {"extra", &A::extra, 0, 1},
        {"shooters", &A::shooters, 0, 1},
        {"least_shooters", &A::least_shooters, 1, kAnyNumber},
    };
    if (const Json* const object = object_of(root, "targets", "npc-tactics", problems))
        read_numbers(*object, out, kKeys, "targets", problems);
}
} // namespace npci
