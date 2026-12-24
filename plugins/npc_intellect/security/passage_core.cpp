#include "passage_core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../comms/facts.hpp"
#include "../data/settings_json.hpp"

namespace npci
{
namespace
{
double level_dot(const Vec3& a, const Vec3& b)
{
    return static_cast<double>(a.x * b.x + a.y * b.y);
}
} // namespace

bool read_passage_settings(std::string_view text_in, PassageSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error) || !document.IsObject())
    {
        problems.push_back(error.empty() ? "not an object" : error);
        return false;
    }
    const Json* const row = member(document, "passing");
    if (!row || !row->IsObject())
        return true;
    const std::string where = "passing";
    report_unknown_keys(*row, {"enabled", "calm", "alert", "look", "ahead", "begin", "past", "aside", "speed", "dwell",
                               "height", "rear", "back", "again"},
                        where, problems);
    out.enabled = true;
    flag(*row, "enabled", out.enabled);
    read_number(*row, "calm", 0, false, out.calm, where, problems);
    read_number(*row, "alert", 0, false, out.alert, where, problems);
    read_number(*row, "look", 0, true, out.look, where, problems);
    read_number(*row, "ahead", 0, true, out.ahead, where, problems);
    read_number(*row, "begin", 0, false, out.begin, where, problems);
    read_number(*row, "past", 0, true, out.past, where, problems);
    read_number(*row, "aside", 0, false, out.aside, where, problems);
    read_number(*row, "speed", 0, false, out.speed, where, problems);
    read_between(*row, "dwell", out.dwell, where, problems);
    read_number(*row, "height", 0, false, out.height, where, problems);
    read_number(*row, "rear", 0, false, out.rear, where, problems);
    read_number(*row, "back", 0, false, out.back, where, problems);
    read_number(*row, "again", 0, false, out.again, where, problems);
    return true;
}

void PassageCore::configure(PassageSettings settings)
{
    settings_ = std::move(settings);
}

void PassageCore::clear()
{
    ways_.clear();
    walkers_.clear();
}

PassageCore::Way* PassageCore::find(SquadId squad, std::uint64_t id)
{
    const auto way =
        std::find_if(ways_.begin(), ways_.end(), [&](const Way& one) { return one.squad == squad && one.id == id; });
    return way == ways_.end() ? nullptr : &*way;
}

void PassageCore::approach(PassageWorld& world, const SecuritySquad& squad, const SecurityMan& man, Walker& walker,
                           double now)
{
    const double speed = std::hypot(static_cast<double>(man.velocity.x), static_cast<double>(man.velocity.y));
    if (now < walker.next || speed <= settings_.speed)
        return;
    walker.next = now + settings_.look;
    const Vec3 goes = Vec3{man.velocity.x, man.velocity.y, 0} * static_cast<float>(1 / speed);
    const spatial::Threshold* best = nullptr;
    double best_away = settings_.ahead;
    const std::vector<spatial::Threshold> all = world.passages(man.at, settings_.ahead);
    for (const spatial::Threshold& one : all)
    {
        const Vec3 way = one.centre - man.at;
        const double away = level_dot(way, goes);
        const double aside = std::abs(static_cast<double>(way.x * goes.y - way.y * goes.x));
        if (away <= 0 || away > best_away || aside > settings_.aside + static_cast<double>(one.width) / 2)
            continue;
        best = &one;
        best_away = away;
    }
    if (!best)
        return;
    Way* way = find(squad.id, best->id);
    if (!way)
    {
        const spatial::ClearingPlan plan = world.plan(man.at, best->centre, squad.men.size());
        if (!plan.found || plan.open)
            return; // looked at again, it takes some ticks
        Way next;
        next.squad = squad.id;
        next.id = best->id;
        next.at = best->centre;
        next.inward = plan.inward;
        for (const spatial::HiddenCorner& corner : plan.corners)
            next.corners.push_back(corner.position);
        // 1 left, 1 right: the first 2 men turn away from each other.
        const Vec3 left{-next.inward.y, next.inward.x, 0};
        const auto middle = std::stable_partition(next.corners.begin(), next.corners.end(), [&](const Vec3& corner) {
            return level_dot(corner - next.at, left) > 0;
        });
        std::vector<Vec3> turns;
        auto a = next.corners.begin(), b = middle;
        while (a != middle || b != next.corners.end())
        {
            if (a != middle)
                turns.push_back(*a++);
            if (b != next.corners.end())
                turns.push_back(*b++);
        }
        next.corners = std::move(turns);
        next.taken.assign(next.corners.size(), kNoHandle);
        ways_.push_back(std::move(next));
        way = &ways_.back();
    }
    else if (level_dot(way->inward, goes) <= 0)
        return; // back out again: that side they have seen
    way->until = now + settings_.again;
    if (std::find(way->through.begin(), way->through.end(), man.who) != way->through.end())
        return;
    way->through.push_back(man.who);
    walker.way = way->id;
    walker.look_until = 0;
    walker.checks = kernel_.stream("passage").chance(squad.level < AlertLevel::suspicious ? settings_.calm
                                                                                         : settings_.alert);
    const auto fit = std::count_if(squad.men.begin(), squad.men.end(), [&](const SecurityMan& one) {
        return one.fit && static_cast<double>(distance_2d(one.at, way->at)) <= settings_.ahead;
    });
    walker.rear = settings_.rear > 0 && static_cast<double>(way->through.size()) >= settings_.rear &&
                  way->through.size() >= static_cast<std::size_t>(fit);
}

void PassageCore::pass(PassageWorld& world, const SecuritySquad& squad, const SecurityMan& man, Walker& walker,
                       double now)
{
    Way* const way = find(squad.id, walker.way);
    const double deep = way ? level_dot(man.at - way->at, way->inward) : 0;
    if (!way || deep > settings_.past || static_cast<double>(distance_2d(man.at, way->at)) >
                                             std::max(settings_.ahead, settings_.past))
    {
        // What he did not get to is somebody else's.
        if (way)
            std::replace(way->taken.begin(), way->taken.end(), man.who, kNoHandle);
        walker.way = 0;
        return;
    }
    if (!walker.checks || deep < -settings_.begin || now < walker.look_until)
        return;
    if (walker.look_until > 0 && !walker.rear)
        for (std::size_t i = 0; i < way->corners.size(); ++i)
            if (way->taken[i] == man.who)
            {
                way->corners.erase(way->corners.begin() + static_cast<std::ptrdiff_t>(i));
                way->taken.erase(way->taken.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
    const double dwell = kernel_.stream("passage").range(settings_.dwell.low, settings_.dwell.high);
    const Vec3 up{0, 0, static_cast<float>(settings_.height)};
    if (walker.rear)
    {
        walker.look_until = now + dwell;
        world.look(man.who, man.at - way->inward * static_cast<float>(settings_.back) + up, dwell, false);
        return;
    }
    const auto free = std::find(way->taken.begin(), way->taken.end(), kNoHandle);
    if (free == way->taken.end())
    {
        walker.look_until = 0;
        return;
    }
    *free = man.who;
    walker.look_until = now + dwell;
    world.look(man.who, way->corners[static_cast<std::size_t>(free - way->taken.begin())] + up, dwell, false);
}

void PassageCore::tick(PassageWorld& world, const std::vector<SecuritySquad>& squads, const std::vector<SquadId>& busy,
                       double now)
{
    if (!settings_.enabled)
        return;
    std::erase_if(ways_, [&](const Way& way) { return now >= way.until; });
    std::map<Handle, Walker> kept;
    for (const SecuritySquad& squad : squads)
    {
        // Whoever sees an enemy looks at him.
        if ((squad.enemy != kNoHandle && squad.enemy_age <= 0) ||
            std::find(busy.begin(), busy.end(), squad.id) != busy.end())
            continue;
        for (const SecurityMan& man : squad.men)
        {
            if (!man.fit)
                continue;
            const auto known = walkers_.find(man.who);
            Walker& walker = kept[man.who] = known == walkers_.end() ? Walker{} : known->second;
            if (walker.way == 0)
                approach(world, squad, man, walker, now);
            if (walker.way != 0)
                pass(world, squad, man, walker, now);
        }
    }
    // A man who fell leaves his corners to the others.
    for (Way& way : ways_)
        for (Handle& who : way.taken)
            if (who != kNoHandle && !kept.contains(who))
                who = kNoHandle;
    walkers_ = std::move(kept);
}
} // namespace npci
