#include "place_finder.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string_view>

#include "../knowledge/script_entries.hpp"

namespace npci
{
namespace
{
constexpr std::string_view kPortal = "portal:";
constexpr std::string_view kSearch = "search:";

float single(double value)
{
    return static_cast<float>(value);
}

// The answer for this try: the best first, the next one each time the last did not work out.
std::size_t pick(std::size_t count, int variant)
{
    return std::min(static_cast<std::size_t>(std::max(0, variant)), count - 1);
}

std::size_t wanted(int variant)
{
    return static_cast<std::size_t>(std::max(0, variant)) + 1;
}

Vec3 level(Vec3 direction)
{
    direction.z = 0;
    return normalized(direction);
}

// The region a point is in, the nearest one when it is in none. regions.size() when there is no region.
std::size_t region_at(const WorldApi& world, const spatial::TerrainGraph& terrain, const Vec3& point)
{
    spatial::Place floor;
    if (world.ground(point, floor))
        if (const std::size_t in = terrain.region_of(floor.polygon); in < terrain.regions.size())
            return in;
    std::size_t out = terrain.regions.size();
    for (std::size_t i = 0; i < terrain.regions.size(); ++i)
        if (out == terrain.regions.size() ||
            distance(terrain.regions[i].centre, point) < distance(terrain.regions[out].centre, point))
            out = i;
    return out;
}
} // namespace

PlaceFinder::PlaceFinder(Coordinator& core) : core_(core)
{
}

void PlaceFinder::configure(SquadGlueSettings settings)
{
    set_ = std::move(settings);
    double most = 1;
    for (const PlanTemplate& plan : core_.settings().planning.plans)
        for (const FactTest& test : plan.needs)
            if (test.name == "rts" && test.at_least > most)
                most = test.at_least;
    routes_wanted_ = static_cast<std::size_t>(std::ceil(most));
}

const SquadGlueSettings& PlaceFinder::settings() const
{
    return set_;
}

void PlaceFinder::services(WorldApi* world, Knowledge* knowledge)
{
    world_ = world && world->ready() ? world : nullptr;
    knowledge_ = knowledge;
    for (auto at = memos_.begin(); at != memos_.end();)
        at = core_.groups().find(at->first) ? std::next(at) : memos_.erase(at);
}

std::vector<std::string> PlaceFinder::missing_clips() const
{
    std::vector<std::string> out;
    if (world_)
        for (const auto& [name, row] : set_.places)
            for (const auto& [kind, verb] : row.clips)
                if (!world_->clip_place_kind(kind))
                    out.push_back(kind);
    return out;
}

void PlaceFinder::questions(BodyQuestions body)
{
    body_ = std::move(body);
}

void PlaceFinder::clear()
{
    memos_.clear();
    posts_.clear();
    shields_.clear();
    roofs_.clear();
}

void PlaceFinder::gone(Handle who)
{
    posts_.erase(who);
    shields_.erase(who);
}

void PlaceFinder::post(Handle who, const Vec3& where, const Vec3& facing)
{
    posts_.insert_or_assign(who, Post{where, facing});
}

bool PlaceFinder::has_post(Handle who) const
{
    return posts_.find(who) != posts_.end();
}

void PlaceFinder::shield(Handle who, double amount)
{
    shields_[who] = amount;
}

PlaceFinder::Memo& PlaceFinder::memo(SquadId squad)
{
    return memos_[squad];
}

void PlaceFinder::patrol(SquadId squad, std::vector<Vec3> points)
{
    Memo& own = memo(squad);
    own.way = std::move(points);
    own.next = 0;
}

const std::vector<Vec3>& PlaceFinder::patrol_of(SquadId squad)
{
    return memo(squad).way;
}

void PlaceFinder::roam(SquadId squad)
{
    Memo& own = memo(squad);
    const PlaceRow* const row = row_that("patrol");
    const Group* const group = core_.groups().find(squad);
    if (!own.way.empty() || !row || !group || !world_)
        return;
    std::vector<Vec3> left;
    for (const spatial::Region& region : world_->terrain(group->centre(), single(row->radius)).regions)
        left.push_back(region.centre);
    // From each place to the nearest one not yet visited.
    Vec3 at = group->centre();
    while (!left.empty())
    {
        const auto nearest = std::min_element(left.begin(), left.end(), [&](const Vec3& a, const Vec3& b) {
            return distance(at, a) < distance(at, b);
        });
        at = *nearest;
        own.way.push_back(at);
        left.erase(nearest);
    }
    own.next = 0;
}

void PlaceFinder::walk_patrol(SquadId squad)
{
    Memo& own = memo(squad);
    const PlaceRow* const row = row_that("patrol");
    const Group* const group = core_.groups().find(squad);
    if (own.way.empty() || !row || !group)
        return;
    const double close = core_.settings().planning.arrive_radius + crowd(*row, squad);
    if (static_cast<double>(distance_2d(group->centre(), own.way[own.next % own.way.size()])) <= close)
        own.next = (own.next + 1) % own.way.size();
}

PlaceFinder::Memo& PlaceFinder::fresh(const PlaceWish& wish)
{
    Memo& own = memo(wish.squad);
    SquadView view;
    if (!core_.view(wish.squad, core_.now(), view))
        return own;
    if (own.run_since != view.plan_since || own.run_plan != view.plan)
    {
        own.run_since = view.plan_since;
        own.run_plan = view.plan;
        own.has_rally = own.has_choke = own.has_room = false;
        own.step_since = -1;
    }
    if (own.step_since != view.step_since || own.step_variant != wish.variant)
    {
        // A place that did not work out is looked for again.
        if (own.step_variant != wish.variant)
            own.has_rally = own.has_choke = own.has_room = false;
        own.step_since = view.step_since;
        own.step_variant = wish.variant;
        own.tasks.clear();
    }
    return own;
}

const PlaceRow* PlaceFinder::row_that(std::string_view find) const
{
    for (const auto& [name, row] : set_.places)
        if (row.find == find)
            return &row;
    return nullptr;
}

Walker PlaceFinder::walker(const PlaceWish& wish) const
{
    Walker out;
    out.who = wish.who;
    out.position = wish.from;
    return out;
}

std::vector<Vec3> PlaceFinder::taken(const PlaceWish& wish) const
{
    std::vector<Vec3> out;
    for (const std::string& resource : wish.taken)
    {
        unsigned long long id = 0;
        Vec3 point;
        spatial::CoverSpot spot;
        if (resource_point(resource, point))
            out.push_back(point);
        else if (resource_cover(resource, id) && world_->cover_spot(id, spot))
            out.push_back(spot.position);
    }
    return out;
}

std::vector<Threat> PlaceFinder::threats(SquadId squad) const
{
    return knowledge_ ? knowledge_->threats_of_squad(squad) : std::vector<Threat>();
}

bool PlaceFinder::trouble(const PlaceWish& wish, Vec3& out) const
{
    if (wish.has_threat)
    {
        out = wish.threat.position;
        return true;
    }
    if (!knowledge_)
        return false;
    const std::vector<Contact> known = knowledge_->contacts_of_squad(wish.squad);
    if (!known.empty())
    {
        out = known.front().position;
        return true;
    }
    const AlertState alert = knowledge_->alert_of_squad(wish.squad);
    out = alert.cause;
    return alert.has_cause;
}

double PlaceFinder::crowd(const PlaceRow& row, SquadId squad) const
{
    const Group* const group = core_.groups().find(squad);
    return row.spacing * (1.0 + (group ? static_cast<double>(group->living()) : 0.0));
}

// Whether he gets there, and what the way costs him.
bool PlaceFinder::reach(const PlaceWish& wish, const PlaceRow& row, const Vec3& to, PlaceFound& out)
{
    RouteWish ask;
    ask.threats = threats(wish.squad);
    ask.caution = single(row.caution);
    Walker man = walker(wish);
    man.rides = single(row.rides);
    const auto lines_of = [](const spatial::Route& way) {
        std::vector<std::string> lines;
        for (const spatial::Leg& leg : way.legs)
            if (leg.line != kNoHandle)
                lines.push_back("line:" + std::to_string(leg.line));
        return lines;
    };
    spatial::Route way = world_->route(man, to, ask);
    std::vector<std::string> lines = lines_of(way);
    // 1 man on a line at a time. The next one walks.
    if (std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
            return std::find(wish.taken.begin(), wish.taken.end(), line) != wish.taken.end();
        }))
    {
        man.rides = 0;
        way = world_->route(man, to, ask);
        lines = lines_of(way);
    }
    if (!way.found || (row.seconds > 0 && static_cast<double>(way.seconds) > row.seconds))
        return false;
    out.lines = std::move(lines);
    out.position = to;
    out.travel = static_cast<double>(way.seconds);
    out.exposed = static_cast<double>(way.exposed_seconds);
    out.safe = static_cast<double>(way.longest_exposed_seconds) <=
               core_.tuning(wish.squad, "exposure_budget_s", core_.settings().tactics.command.exposure_budget);
    return true;
}

// A place on open ground.
bool PlaceFinder::stand(const PlaceWish& wish, const PlaceRow& row, const Vec3& where, PlaceFound& out)
{
    spatial::Place floor;
    if (!world_->ground(where, floor))
        return false;
    for (const Vec3& other : taken(wish))
        if (static_cast<double>(distance(other, floor.position)) < row.spacing)
            return false;
    out.resource = point_resource(floor.position);
    return reach(wish, row, floor.position, out);
}

std::size_t PlaceFinder::choice_of(const std::vector<spatial::CoverChoice>& spots, const PlaceRow& row, int variant)
{
    const std::size_t any = pick(spots.size(), variant);
    if (row.roof <= 0)
        return any;
    return nth_that(spots.size(), any, [&](std::size_t i) {
        const auto [known, fresh] = roofs_.try_emplace({static_cast<std::uint64_t>(spots[i].spot.id), row.roof}, false);
        if (fresh)
        {
            // From just above the floor up to where the ceiling of a room is.
            const Vec3& floor = spots[i].spot.position;
            known->second = !world_->sees(floor + Vec3{0, 0, world_->body().step}, floor + Vec3{0, 0, single(row.roof)});
        }
        return known->second;
    });
}

bool PlaceFinder::cover(const PlaceWish& wish, const PlaceRow& row, const Vec3& centre, double radius,
                        const Vec3* goal, PlaceFound& out)
{
    spatial::CoverQuery ask;
    ask.who = wish.who;
    ask.from = wish.from;
    ask.centre = centre;
    ask.radius = single(radius);
    ask.max_seconds = single(row.seconds);
    ask.threats = threats(wish.squad);
    ask.has_goal = goal != nullptr;
    if (goal)
        ask.goal = *goal;
    ask.taken = taken(wish);
    ask.spacing = single(row.spacing);
    ask.distance_low = single(row.closest);
    ask.distance_high = single(row.farthest > 0 || row.closest <= 0 ? row.farthest : kAnyNumber);
    ask.must_fire = row.must_fire && !ask.threats.empty();
    if (const Group* const group = core_.groups().find(wish.squad))
        ask.aggression = clamp01((group->aggression + 1) / 2);
    const spatial::CoverAnswer answer = world_->cover(walker(wish), ask, row.roof > 0 ? 0 : wanted(wish.variant));
    if (answer.best.empty())
        return false;
    const spatial::CoverChoice& choice = answer.best[choice_of(answer.best, row, wish.variant)];
    out.resource = "cover:" + std::to_string(choice.spot.id);
    return reach(wish, row, choice.spot.position, out);
}

// Whatever kind of place was meant, somebody named the spot: as good as possible there, else the spot itself.
bool PlaceFinder::near_point(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    return cover(wish, row, wish.around, std::max(row.radius, crowd(row, wish.squad)), &wish.around, out) ||
           stand(wish, row, wish.around, out) || reach(wish, row, wish.around, out);
}

bool PlaceFinder::flank(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    if (!wish.has_threat || !group)
        return false;
    RouteWish ask;
    ask.threats = threats(wish.squad);
    ask.caution = single(row.caution);
    // Round the side on which he is not used to show himself.
    double lean = 0;
    if (knowledge_ && !row.habit_side.empty())
    {
        Facts habits;
        for (const Habit& habit : knowledge_->habits(wish.squad, wish.threat.who))
            habits[habit.what] = habit.share * habit.confidence;
        lean = flank_lean(row, habits);
    }
    const double yaw =
        flank_yaw(row, group->centre(), wish.threat.position, flank_turn(lean, wish.element, wish.variant));
    const bool by_front = row.front == "gap";
    // To choose by where a way crosses the front there have to be some to choose from.
    const std::size_t asked = wanted(wish.variant) + (by_front ? routes_wanted_ - 1 : 0);
    const auto ways_in = [&](double middle, double half) {
        return world_->flank(walker(wish), wish.threat.position, single(middle), single(half), single(row.closest),
                             single(row.farthest), ask, asked);
    };
    std::vector<spatial::Route> ways;
    // Best from where he watches nobody. A side that was asked for stays the side.
    std::vector<Handle> men;
    for (const GroupMember& member : group->members)
        if (member.believed_alive)
            men.push_back(member.who);
    float blind_yaw = 0, blind_half = 0;
    if (knowledge_ && knowledge_->blind_arc(wish.threat.who, men, blind_yaw, blind_half))
    {
        double middle = yaw, half = row.angle;
        const bool sided = row.side != 0 || lean != 0;
        bool shared =
            sided && narrow_flank(middle, half, static_cast<double>(blind_yaw), static_cast<double>(blind_half));
        if (!shared && row.side == 0)
        {
            middle = static_cast<double>(blind_yaw);
            half = std::min(row.angle, static_cast<double>(blind_half));
            shared = true;
        }
        if (shared)
            ways = ways_in(middle, half);
    }
    if (ways.empty())
        ways = ways_in(yaw, row.angle);
    if (ways.empty())
        return false;
    std::vector<double> cost;
    for (const spatial::Route& one : ways)
    {
        FrontPlace crossing;
        const bool crosses = by_front && world_->front_crossing(wish.who, one, crossing);
        cost.push_back(crosses ? static_cast<double>(crossing.enemy_beyond) : 0.0);
    }
    const spatial::Route& way = ways[cheapest_first(cost)[pick(ways.size(), wish.variant)]];
    if (!way.found || way.legs.empty())
        return false;
    const Vec3 end = way.legs.back().goal;
    return cover(wish, row, end, row.radius, &end, out) || stand(wish, row, end, out);
}

bool PlaceFinder::front(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    const std::vector<FrontSpot>& spots = memo(wish.squad).front;
    const double reach_in = row.seconds * static_cast<double>(world_->run_speed());
    const bool across = row.front == "gap";
    std::vector<const FrontSpot*> near_enough;
    for (const std::size_t at : rank_front(spots, row.front))
        if (static_cast<double>(distance(wish.from, spots[at].ours)) <= reach_in)
            near_enough.push_back(&spots[at]);
    if (near_enough.empty())
        return false;
    const FrontSpot& spot = *near_enough[pick(near_enough.size(), wish.variant)];
    const Vec3 at = across ? spot.theirs : spot.ours;
    if (!cover(wish, row, at, std::max(row.radius, crowd(row, wish.squad)), &at, out))
        return false;
    // Who holds the front watches what is beyond it. Who crosses it keeps his eyes on the enemy.
    if (!across)
    {
        out.watch = spot.theirs;
        out.has_watch = true;
    }
    return true;
}

bool PlaceFinder::cut_off(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    if (!wish.has_threat || !group)
        return false;
    const Vec3 enemy = wish.threat.position;
    Contact known;
    const bool moves = knowledge_ && knowledge_->contact_of_squad(wish.squad, wish.threat.who, known) &&
                       length(known.velocity) > 0;
    // Where he runs to, else where he would run to: away from the squad.
    const Vec3 heading = level(moves ? known.velocity : enemy - group->centre());
    Walker him;
    him.who = wish.threat.who;
    him.position = enemy;
    const spatial::Route way =
        world_->route(him, enemy + heading * single(row.radius), RouteWish{});
    if (way.found)
    {
        std::vector<Vec3> line;
        for (const spatial::Leg& leg : way.legs)
            line.insert(line.end(), leg.points.begin(), leg.points.end());
        const float speed = moves ? length(known.velocity) : world_->run_speed();
        const spatial::Interception meet = world_->intercept(walker(wish), line, speed, 0);
        // Closer to the meeting place than the enemy is now, or it cuts off nothing.
        if (meet.found && cover(wish, row, meet.where, static_cast<double>(distance(meet.where, enemy)), &meet.where,
                                out))
        {
            out.watch = enemy;
            out.has_watch = true;
            return true;
        }
    }
    if (seal(wish, row, heading, out))
        return true;
    const Vec3 behind = search_centre(row, wish.from, &enemy);
    return cover(wish, row, behind, row.radius, &behind, out);
}

bool PlaceFinder::seal(const PlaceWish& wish, const PlaceRow& row, const Vec3& heading, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    const Vec3 enemy = wish.threat.position;
    const spatial::TerrainGraph& terrain = world_->terrain(enemy, single(std::max(row.radius, set_.ground_radius)));
    const std::size_t from = region_at(*world_, terrain, enemy);
    if (!group || from >= terrain.regions.size())
        return false;
    // Where he gets away to: the ground farthest along his way.
    std::size_t to = from;
    float farthest = 0;
    for (std::size_t i = 0; i < terrain.regions.size(); ++i)
        if (const float along = dot(terrain.regions[i].centre - enemy, heading); i != from && along > farthest)
        {
            farthest = along;
            to = i;
        }
    const std::vector<std::size_t> ways = spatial::blocking_set(terrain, from, to);
    // Somebody has to drive him there, and a gap makes the others useless.
    if (ways.empty() || ways.size() >= group->living())
        return false;
    const std::size_t turn = static_cast<std::size_t>(std::max(0, wish.seat + wish.variant));
    const spatial::Threshold gate = terrain.thresholds[terrain.passages[ways[turn % ways.size()]].threshold];
    if (!cover(wish, row, gate.centre, crowd(row, wish.squad), &gate.centre, out))
        return false;
    // Too late when he is there before.
    if (out.travel * static_cast<double>(world_->run_speed()) >
        static_cast<double>(distance(gate.centre, enemy)) + row.radius)
        return false;
    out.watch = gate.centre;
    out.has_watch = true;
    return true;
}

bool PlaceFinder::throw_at(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    if (!wish.has_threat || !body_.plan_throw)
        return false;
    Vec3 at = wish.threat.position;
    Contact known;
    Vec3 centre;
    double share = 0;
    // Nobody sees him: where he most likely is, not where he was.
    if (knowledge_ && !(knowledge_->contact_of_squad(wish.squad, wish.threat.who, known) && known.visible) &&
        knowledge_->best_area(wish.squad, wish.threat.who, single(row.radius), centre, share) && share > 0)
        at = centre;
    spatial::Throw arc;
    if (!body_.plan_throw(wish.who, at, arc) || !arc.found)
        return false;
    out.position = at;
    out.watch = at;
    out.has_watch = true;
    out.stays = true;
    out.travel = static_cast<double>(arc.burst_seconds);
    return true;
}

bool PlaceFinder::rally(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    Memo& own = fresh(wish);
    const Group* const group = core_.groups().find(wish.squad);
    if (!group)
        return false;
    if (!own.has_rally)
    {
        // A place both ends of the squad reach soon.
        Walker other;
        float farthest = -1;
        for (const GroupMember& member : group->members)
            if (member.believed_alive && member.who != wish.who && distance(member.position, wish.from) > farthest)
            {
                farthest = distance(member.position, wish.from);
                other.who = member.who;
                other.position = member.position;
            }
        spatial::RallyPoint point;
        if (farthest >= 0)
            point = world_->rally(walker(wish), other, threats(wish.squad));
        PlaceFound away;
        if (point.found)
            own.rally = point.position;
        else
        {
            const Vec3 centre = search_centre(row, wish.from, wish.has_threat ? &wish.threat.position : nullptr);
            if (!cover(wish, row, centre, row.radius, &centre, away))
                return false;
            own.rally = away.position;
        }
        own.has_rally = true;
    }
    return cover(wish, row, own.rally, crowd(row, wish.squad), &own.rally, out) || stand(wish, row, own.rally, out);
}

bool PlaceFinder::height(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    spatial::VantageQuery ask;
    ask.threats = threats(wish.squad);
    if (ask.threats.empty())
        return false;
    // Whoever fights from far off does not come nearer for a better view.
    const bool far_off = row.find == "vantage";
    ask.distance_low = single(far_off ? std::max(row.closest, wish.least) : row.closest);
    ask.distance_high = single(row.farthest);
    if (row.farthest > 0 && ask.distance_low > ask.distance_high)
        return false;
    ask.taken = taken(wish);
    ask.spacing = single(row.spacing);
    std::vector<spatial::Vantage> found =
        world_->vantage(walker(wish), ask, single(row.seconds), wanted(wish.variant));
    found.erase(std::remove_if(found.begin(), found.end(),
                               [&](const spatial::Vantage& spot) {
                                   return (!far_off && spot.gain <= 0) || (row.must_fire && spot.line <= 0);
                               }),
                found.end());
    return !found.empty() && stand(wish, row, found[pick(found.size(), wish.variant)].position, out);
}

bool PlaceFinder::clip_place(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    Vec3 where;
    const bool known = !wish.has_around && trouble(wish, where);
    const Vec3 centre = wish.has_around ? wish.around : search_centre(row, wish.from, known ? &where : nullptr);
    struct Spot
    {
        spatial::ClipPlace at;
        const std::string* verb;
    };
    std::vector<Spot> spots;
    for (const auto& [kind, verb] : row.clips)
        for (const spatial::ClipPlace& at :
             world_->clip_places(walker(wish), kind, centre, single(row.radius), taken(wish), wanted(wish.variant)))
            spots.push_back({at, &verb});
    std::stable_sort(spots.begin(), spots.end(),
                     [](const Spot& left, const Spot& right) { return left.at.seconds < right.at.seconds; });
    const std::size_t first = spots.empty() ? 0 : pick(spots.size(), wish.variant);
    for (std::size_t i = 0; i < spots.size(); ++i)
    {
        const Spot& spot = spots[(first + i) % spots.size()];
        if (!stand(wish, row, spot.at.position, out))
            continue;
        out.verb = *spot.verb;
        // He faces what the clip is about.
        out.watch = out.position + spatial::from_yaw(spot.at.yaw) * single(row.radius);
        out.has_watch = true;
        return true;
    }
    return false;
}

bool PlaceFinder::chokepoint(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    Memo& own = fresh(wish);
    if (!own.has_choke)
    {
        Vec3 where;
        const bool known = trouble(wish, where);
        const Vec3 centre = search_centre(row, wish.from, known ? &where : nullptr);
        const spatial::TerrainGraph& terrain = world_->terrain(centre, single(row.radius));
        double best = 0;
        for (const spatial::Passage& passage : terrain.passages)
        {
            const Vec3 at = terrain.thresholds[passage.threshold].centre;
            const double worth = static_cast<double>(passage.share) /
                                 (1 + static_cast<double>(distance(at, centre)) / std::max(1.0, row.radius));
            if (worth > best)
            {
                best = worth;
                own.choke = at;
                own.has_choke = true;
            }
        }
        if (!own.has_choke)
            return false;
    }
    if (!cover(wish, row, own.choke, crowd(row, wish.squad), &own.choke, out))
        return false;
    out.watch = own.choke;
    out.has_watch = true;
    return true;
}

bool PlaceFinder::behind_shield(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    if (!group || !wish.has_threat)
        return false;
    const GroupMember* front = nullptr;
    double most = 0;
    for (const GroupMember& member : group->members)
    {
        if (!member.believed_alive || member.who == wish.who)
            continue;
        const auto held = shields_.find(member.who);
        const double plate = member.traits.mechanical ? 1.0 : 0.0;
        const double amount = std::max(held != shields_.end() ? held->second : 0.0, plate);
        if (amount > most)
        {
            most = amount;
            front = &member;
        }
    }
    if (!front)
        return false;
    const Vec3 away = level(front->position - wish.threat.position);
    return stand(wish, row, front->position + away * single(row.spacing * (wish.seat + 1)), out);
}

bool PlaceFinder::open_search(const PlaceWish& wish)
{
    if (knowledge_->search(wish.squad).phase == SearchPhase::running)
        return true;
    Handle target = wish.has_threat ? wish.threat.who : kNoHandle;
    Vec3 centre = wish.threat.position;
    if (target == kNoHandle)
    {
        const std::vector<Contact> known = knowledge_->contacts_of_squad(wish.squad);
        if (known.empty())
            return false;
        target = known.front().who;
        centre = known.front().position;
    }
    const spatial::TerrainGraph& terrain = world_->terrain(centre, single(set_.ground_radius));
    std::vector<SearchPlace> places;
    for (std::size_t i = 0; i < terrain.regions.size(); ++i)
    {
        SearchPlace place;
        place.id = static_cast<std::uint32_t>(i + 1);
        place.sector = place.id;
        place.position = terrain.regions[i].centre;
        // Few ways in: somebody who hides there is found late.
        place.hiding =
            1.0 / static_cast<double>(std::max<std::size_t>(1, i < terrain.facts.size() ? terrain.facts[i].exits : 1));
        for (const spatial::Passage& passage : terrain.passages)
            if (passage.a == i || passage.b == i)
                place.neighbours.push_back(static_cast<std::uint32_t>((passage.a == i ? passage.b : passage.a) + 1));
        places.push_back(std::move(place));
    }
    return knowledge_->begin_search(wish.squad, target, places);
}

bool PlaceFinder::search(const PlaceWish& wish, const PlaceRow& row, bool from_cover, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    if (!knowledge_ || !group || !open_search(wish))
        return false;
    Memo& own = fresh(wish);
    if (own.tasks.empty())
    {
        std::vector<Handle> men;
        for (const GroupMember& member : group->members)
        {
            knowledge_->release_search(wish.squad, member.who);
            if (member.believed_alive)
                men.push_back(member.who);
        }
        own.tasks = knowledge_->search_tasks(wish.squad, men);
    }
    if (own.tasks.empty())
        return false;
    const std::size_t seat = static_cast<std::size_t>(std::max(0, wish.seat));
    const SearchTask& task = own.tasks[seat % own.tasks.size()];
    if (from_cover)
    {
        if (!cover(wish, row, task.position, row.radius, nullptr, out))
            return false;
        out.watch = task.position;
        out.has_watch = true;
        return true;
    }
    // 1 man looks at a place, the others stay with their partners.
    if (seat >= own.tasks.size() || !stand(wish, row, task.position, out))
        return false;
    out.resource = std::string(kSearch) + std::to_string(wish.squad) + ":" + std::to_string(task.place);
    return true;
}

bool PlaceFinder::room(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    Memo& own = fresh(wish);
    const Group* const group = core_.groups().find(wish.squad);
    if (!group)
        return false;
    if (!own.has_room)
    {
        Vec3 where;
        if (!trouble(wish, where))
            where = group->centre();
        Belief belief;
        if (wish.has_threat && knowledge_ && knowledge_->belief(wish.squad, wish.threat.who, belief))
            where = belief.centre;
        own.room = world_->clearing(group->centre(), where, group->living());
        own.has_room = own.room.found;
    }
    const spatial::ClearingPlan& plan = own.room;
    if (!own.has_room || static_cast<double>(distance(plan.threshold.centre, group->centre())) > row.radius)
        return false;
    const std::string portal = std::string(kPortal) + std::to_string(world_->claim_threshold(plan.threshold).key);
    const auto free = [&](const Vec3& point) {
        const std::string resource = point_resource(point);
        return std::find(wish.taken.begin(), wish.taken.end(), resource) == wish.taken.end();
    };
    const auto go = [&](const Vec3& point, const Vec3* watch) {
        if (!free(point) || !reach(wish, row, point, out))
            return false;
        out.resource = point_resource(point);
        out.has_watch = watch != nullptr;
        if (watch)
            out.watch = *watch;
        return true;
    };
    if (row.find == "entry")
    {
        if (!go(plan.threshold.centre, nullptr))
            return false;
        out.resource = portal;
        return true;
    }
    if (row.find == "stack")
    {
        for (const spatial::StackPoint& point : plan.stack)
            if (go(point.position, &plan.threshold.centre))
                return true;
        return false;
    }
    if (row.find == "pie")
    {
        // The last point has seen the most.
        for (auto point = plan.pie.rbegin(); point != plan.pie.rend(); ++point)
        {
            const Vec3* watch = &plan.threshold.centre;
            if (!point->reveals.empty() && point->reveals.front() < plan.corners.size())
                watch = &plan.corners[point->reveals.front()].position;
            if (go(point->position, watch))
                return true;
        }
        return false;
    }
    for (const spatial::InteriorPoint& point : plan.interior)
    {
        const Vec3* const watch = !point.corners.empty() && point.corners.front() < plan.corners.size()
                                      ? &plan.corners[point.corners.front()].position
                                      : nullptr;
        if (go(point.position, watch))
            return true;
    }
    return false;
}

bool PlaceFinder::patrol_place(const PlaceWish& wish, const PlaceRow& row, PlaceFound& out)
{
    const Group* const group = core_.groups().find(wish.squad);
    // Somebody ordered a patrol and named no way.
    roam(wish.squad);
    const Memo& own = memo(wish.squad);
    if (!group || own.way.empty())
        return false;
    const Vec3 next = own.way[own.next % own.way.size()];
    std::size_t place_in_file = 0;
    for (const GroupMember& member : group->members)
    {
        if (member.who == wish.who)
            break;
        place_in_file += member.believed_alive ? 1 : 0;
    }
    // 1 behind the other, as they came.
    const Vec3 back = level(group->centre() - next);
    return stand(wish, row, next + back * single(row.spacing * static_cast<double>(place_in_file)), out) ||
           reach(wish, row, next, out);
}

bool PlaceFinder::place(const PlaceWish& wish, PlaceFound& out)
{
    const auto known = set_.places.find(wish.place);
    if (!world_ || known == set_.places.end())
        return false;
    const PlaceRow& row = known->second;
    out = PlaceFound();
    if (wish.has_threat)
    {
        out.watch = wish.threat.position;
        out.has_watch = true;
        // Out of sight: where he will most likely come into view, so the weapon is there before he is.
        Contact seen;
        Vec3 corner;
        double share = 0;
        if (knowledge_ && !(knowledge_->contact_of_squad(wish.squad, wish.threat.who, seen) && seen.visible) &&
            knowledge_->reveal_point(wish.squad, wish.threat.who, wish.who, corner, share) && share > 0)
            out.watch = corner;
    }
    if (row.find == "clip")
        return clip_place(wish, row, out);
    if (wish.has_around)
        return near_point(wish, row, out);
    const std::string& find = row.find;
    if (find == "flank")
        return flank(wish, row, out);
    // Without a front it is a place like any other, by the rest of its row.
    if (find == "front" && front(wish, row, out))
        return true;
    if (find == "cut_off")
        return cut_off(wish, row, out);
    if (find == "throw")
        return throw_at(wish, row, out);
    if (find == "rally")
        return rally(wish, row, out);
    if (find == "height" || find == "vantage")
        return height(wish, row, out);
    if (find == "chokepoint")
        return chokepoint(wish, row, out);
    if (find == "shield")
        return behind_shield(wish, row, out);
    if (find == "search" || find == "search_cover")
        return search(wish, row, find == "search_cover", out);
    if (find == "stack" || find == "pie" || find == "interior" || find == "entry")
        return room(wish, row, out);
    if (find == "patrol")
        return patrol_place(wish, row, out);
    if (find == "contact" || find == "cause")
    {
        Vec3 where;
        if (find == "cause" && knowledge_)
        {
            const AlertState alert = knowledge_->alert_of_squad(wish.squad);
            where = alert.cause;
            if (!alert.has_cause && !trouble(wish, where))
                return false;
        }
        else if (!trouble(wish, where))
            return false;
        // Here the share is measured from the thing itself: below 0 stays short of it.
        const Vec3 centre = lerp(where, wish.from, single(clamp01(-row.toward)));
        out.watch = where;
        out.has_watch = true;
        // Who goes to see for himself goes to the place, everybody else to where he can see it from.
        if (find == "cause" && row.toward == 0 && stand(wish, row, centre, out))
            return true;
        return cover(wish, row, centre, row.radius, &centre, out) || stand(wish, row, centre, out);
    }
    if (find == "leader")
    {
        const Group* const group = core_.groups().find(wish.squad);
        const GroupMember* const leader = group ? group->find(group->leader) : nullptr;
        if (!leader)
            return false;
        return cover(wish, row, leader->position, row.radius, nullptr, out) ||
               (wish.who != leader->who && stand(wish, row, leader->position, out));
    }
    if (find == "post")
    {
        const auto own_post = posts_.find(wish.who);
        if (own_post == posts_.end())
            return false;
        PlaceRow alone = row;
        alone.spacing = 0; // it is his own
        if (!stand(wish, alone, own_post->second.where, out))
            return false;
        out.watch = own_post->second.where + own_post->second.facing * single(std::max(1.0, row.radius));
        out.has_watch = true;
        return true;
    }
    const Vec3 centre = search_centre(row, wish.from, wish.has_threat ? &wish.threat.position : nullptr);
    return cover(wish, row, centre, row.radius, row.toward != 0 ? &centre : nullptr, out);
}

bool PlaceFinder::stage(SquadId squad, std::string_view name, const Vec3* where, double now, std::string& error)
{
    const auto found = set_.stages.find(name);
    if (found == set_.stages.end() || !core_.groups().find(squad))
    {
        error = found == set_.stages.end() ? "npc-tactics.json has no stage " + std::string(name) : "unknown squad";
        return false;
    }
    const StageRow& row = found->second;
    core_.end_orders(squad);
    SquadView view;
    if (core_.view(squad, now, view) && view.forced && !core_.abort_plan(squad, now, error))
        return false;
    if (!row.plan.empty())
    {
        const auto ordered = core_.settings().ordered_plans.find(row.plan);
        const std::string& plan = ordered != core_.settings().ordered_plans.end() ? ordered->second : row.plan;
        // A patrol that is sent to a place goes there, everything else looks for its places itself.
        const PlanTemplate* const known = core_.settings().planning.plan(plan);
        if (where && known)
            for (const PlanStep& step : known->steps)
                for (const StepOrder& order : step.orders)
                    if (const auto kind = set_.places.find(order.place);
                        kind != set_.places.end() && kind->second.find == "patrol")
                        patrol(squad, {*where});
        return core_.force_plan(squad, plan, now, error);
    }
    if (row.verb.empty())
        return true;
    Order order;
    order.squad = squad;
    order.verb = row.verb;
    order.place = row.place;
    if (where)
    {
        order.position = *where;
        order.has_position = true;
    }
    if (core_.give_order(order, now, this) != 0)
        return true;
    error = "nobody of that squad can take an order";
    return false;
}

void register_places(Registry& registry, Coordinator& core, PlaceFinder& places, Problems* problems)
{
    using S = ScriptEntries;
    using Kind = Value::Kind;
    ScriptEntries entries(registry, "squad", problems);
    const auto known = [&core](const Value& args, SquadId& out, std::string& error) {
        const double given = args.number_or("squad", 0);
        out = given >= 1 && given <= static_cast<double>(std::numeric_limits<SquadId>::max())
                  ? static_cast<SquadId>(given)
                  : kNoSquad;
        if (core.groups().find(out))
            return true;
        error = "unknown squad";
        return false;
    };
    entries.query("patrol_way", "The points a squad patrols, in order.", {S::needs("squad", Kind::number)},
                  Kind::list, [&places, known](const Value& args, Value& out, std::string& error) {
                      SquadId squad = kNoSquad;
                      if (!known(args, squad, error))
                          return false;
                      out = Value::array();
                      for (const Vec3& point : places.patrol_of(squad))
                          out.list.push_back(Value::vec(point));
                      return true;
                  });
    entries.command("set_patrol", "Gives a squad the points it patrols while it is relaxed. No points: no patrol.",
                    {S::needs("squad", Kind::number), S::needs("points", Kind::list, "a list of vectors")},
                    Kind::none, [&places, known](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!known(args, squad, error))
                            return false;
                        const Value* const given = args.get("points");
                        std::vector<Vec3> points;
                        if (given)
                            for (const Value& point : given->list)
                            {
                                if (point.kind != Kind::vector)
                                {
                                    error = "every point has to be a vector";
                                    return false;
                                }
                                points.push_back(point.vector);
                            }
                        places.patrol(squad, std::move(points));
                        return true;
                    });
    entries.command("stage",
                    "Puts a squad into a stage of a map, such as patrol, attack or defend. The stages are rows of "
                    "npc-tactics.json.",
                    {S::needs("squad", Kind::number), S::needs("stage", Kind::text),
                     S::takes("position", Kind::vector, "where")},
                    Kind::none, [&core, &places, known](const Value& args, Value&, std::string& error) {
                        SquadId squad = kNoSquad;
                        if (!known(args, squad, error))
                            return false;
                        Vec3 where;
                        const bool placed = vector_of(args, "position", where);
                        return places.stage(squad, args.text_or("stage", ""), placed ? &where : nullptr, core.now(),
                                            error);
                    });
}

std::vector<Sector> PlaceFinder::sectors(SquadId squad)
{
    const Group* const group = core_.groups().find(squad);
    if (!group)
        return {};
    Memo& own = memo(squad);
    const double now = core_.now();
    if (own.sectors_at >= 0 && now - own.sectors_at < set_.world)
        return own.sectors;
    own.sectors_at = now;
    own.sectors.clear();
    const Vec3 centre = group->centre();
    double known = 0;
    Vec3 front;
    if (knowledge_)
        for (const Contact& contact : knowledge_->contacts_of_squad(squad))
        {
            Belief belief;
            Sector sector;
            sector.point = knowledge_->belief(squad, contact.who, belief) ? belief.centre : contact.position;
            sector.belief = clamp01(contact.confidence);
            known += sector.belief;
            front = front + level(sector.point - centre) * single(sector.belief);
            own.sectors.push_back(sector);
        }
    if (known > 1)
        for (Sector& sector : own.sectors)
            sector.belief /= known;
    if (world_)
    {
        // What is left of the certainty goes to the ways in, the busiest first.
        const spatial::TerrainGraph& terrain = world_->terrain(centre, single(set_.ground_radius));
        double shares = 0;
        for (const spatial::Passage& passage : terrain.passages)
            shares += static_cast<double>(passage.share);
        const double rest = std::max(0.0, 1 - known);
        for (const spatial::Passage& passage : terrain.passages)
        {
            Sector sector;
            sector.point = terrain.thresholds[passage.threshold].centre;
            sector.belief = shares > 0 ? rest * static_cast<double>(passage.share) / shares : 0.0;
            sector.rear = known > 0 && dot(front, level(sector.point - centre)) < 0;
            own.sectors.push_back(sector);
        }
    }
    return own.sectors;
}

Facts PlaceFinder::ground(SquadId squad, double now)
{
    Memo& own = memo(squad);
    if (own.ground_at >= 0 && now - own.ground_at < set_.world)
        return own.ground;
    own.ground_at = now;
    own.ground.clear();
    own.front.clear();
    const Group* const group = core_.groups().find(squad);
    if (!group || !world_ || !knowledge_)
        return own.ground;
    const std::vector<Threat> known = threats(squad);
    if (known.empty())
        return own.ground;
    const Vec3 enemy = known.front().position;
    const Vec3 centre = group->centre();
    Walker man;
    float nearest = std::numeric_limits<float>::max();
    for (const GroupMember& member : group->members)
        if (member.believed_alive && distance(member.position, centre) < nearest)
        {
            nearest = distance(member.position, centre);
            man.who = member.who;
            man.position = member.position;
        }
    if (man.who == kNoHandle)
        return own.ground;

    for (const FrontPlace& one : world_->front(man.who))
    {
        FrontSpot spot;
        spot.ours = one.position;
        spot.theirs = one.toward;
        spot.own = static_cast<double>(one.own);
        spot.enemy = static_cast<double>(one.enemy);
        spot.enemy_beyond = static_cast<double>(one.enemy_beyond);
        own.front.push_back(spot);
    }
    front_facts(own.front, own.ground);
    // Whether the man in the middle, or the last one, still has a way out nobody watches.
    const spatial::WayOut out_of_here = world_->way_out(man, group->team, known);
    own.ground["cornered"] = !out_of_here.found && !out_of_here.open ? 1.0 : 0.0;

    const double above = static_cast<double>(enemy.z - centre.z) / set_.high_ground;
    own.ground["ehg"] = clamp01(above);
    own.ground["standing_high"] = clamp01(-above);

    RouteWish ask;
    ask.threats = known;
    std::size_t count = 0;
    double angle = 0;
    for (const spatial::Route& way : world_->routes(man, enemy, ask, routes_wanted_))
    {
        if (!way.found || way.legs.empty())
            continue;
        ++count;
        // Where it comes in from: the last bend before the enemy.
        const std::vector<Vec3>& points = way.legs.back().points;
        if (points.size() >= 2)
            angle = std::max(angle, angle_share(enemy, centre, points[points.size() - 2]));
    }
    // An arc around the enemy also counts when the straight ways all come from the front.
    if (const PlaceRow* const row = row_that("flank"))
        for (const int turn : {0, 1})
        {
            const double yaw = flank_yaw(*row, centre, enemy, turn);
            for (const spatial::Route& way :
                 world_->flank(man, enemy, single(yaw), single(set_.flank_angle), single(row->closest),
                               single(row->farthest), ask, 1))
                if (way.found && !way.legs.empty())
                    angle = std::max(angle, angle_share(enemy, centre, way.legs.back().goal));
        }
    own.ground["rts"] = static_cast<double>(count);
    own.ground["ang"] = angle;

    double between = 0;
    const float apart = distance(centre, enemy);
    const spatial::TerrainGraph& terrain = world_->terrain(lerp(centre, enemy, 0.5f), single(set_.ground_radius));
    for (const spatial::Passage& passage : terrain.passages)
    {
        const Vec3 at = terrain.thresholds[passage.threshold].centre;
        if (distance(at, centre) < apart && distance(at, enemy) < apart)
            between = std::max(between, static_cast<double>(passage.share));
    }
    own.ground["chk"] = between;

    double gain = 0;
    if (const PlaceRow* const row = row_that("height"))
    {
        spatial::VantageQuery high;
        high.threats = known;
        for (const spatial::Vantage& spot : world_->vantage(man, high, single(row->seconds), 1))
            gain = std::max(gain, static_cast<double>(spot.gain) / set_.high_ground);
    }
    own.ground["hgt"] = clamp01(gain);
    return own.ground;
}

double PlaceFinder::learned(SquadId squad, std::string_view plan)
{
    return knowledge_ ? knowledge_->tactic_weight(squad, plan) : 1.0;
}

double PlaceFinder::sight(const Vec3& from, const Vec3& to) const
{
    if (!world_)
        return 1;
    switch (world_->visibility(from, to))
    {
    case spatial::Sight::none:
        return 0;
    case spatial::Sight::some:
        return set_.partial_sight;
    case spatial::Sight::full:
    case spatial::Sight::unknown:
        break;
    }
    return 1;
}

bool PlaceFinder::can_use(Handle who, std::string_view purpose, const Vec3& at, Handle target)
{
    return body_.can_use && body_.can_use(who, purpose, at, target);
}

bool PlaceFinder::ground(SquadId squad, PlayedGround& out)
{
    const Group* const group = core_.groups().find(squad);
    if (!group || !world_ || !knowledge_ || !body_.dealt || !body_.taken)
        return false;
    const std::vector<Contact> enemies = knowledge_->contacts_of_squad(squad);
    // A copy: what follows asks the world more questions.
    const spatial::TerrainGraph terrain = world_->terrain(group->centre(), single(set_.ground_radius));
    const std::size_t count = terrain.regions.size();
    if (enemies.empty() || count == 0)
        return false;
    out = PlayedGround();
    out.start = region_at(*world_, terrain, group->centre());
    out.regions.resize(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        out.regions[i].centre = terrain.regions[i].centre;
        out.regions[i].seen.assign(count, 0.0);
    }
    const double speed = std::max(1.0, static_cast<double>(world_->run_speed()));
    for (const spatial::Passage& passage : terrain.passages)
    {
        const Vec3& gate = terrain.thresholds[passage.threshold].centre;
        const double seconds = static_cast<double>(distance(terrain.regions[passage.a].centre, gate) +
                                                   distance(gate, terrain.regions[passage.b].centre)) /
                               speed;
        out.regions[passage.a].ways.push_back({passage.b, seconds});
        out.regions[passage.b].ways.push_back({passage.a, seconds});
    }
    double all = 0;
    const auto may_be = [&](const Vec3& where, double weight) {
        out.regions[region_at(*world_, terrain, where)].enemy += weight;
        all += weight;
    };
    for (const Contact& enemy : enemies)
    {
        Belief belief;
        if (!knowledge_->belief(squad, enemy.who, belief) || belief.places.empty())
            may_be(enemy.position, enemy.confidence);
        else
            for (const BeliefPlace& place : belief.places)
                may_be(place.position, enemy.confidence * place.weight);
    }
    if (all <= 0)
        return false;
    for (PlayedRegion& region : out.regions)
        region.enemy /= all;
    for (std::size_t from = 0; from < count; ++from)
        if (out.regions[from].enemy > 0)
            for (std::size_t to = 0; to < count; ++to)
            {
                const double share = from == to ? 1.0 : sight(out.regions[from].centre, out.regions[to].centre);
                out.regions[from].seen[to] = share;
                out.regions[to].seen[from] = share;
            }

    const std::size_t samples = static_cast<std::size_t>(set_.rate_samples);
    for (std::size_t i = 0; i < samples; ++i)
    {
        const double away = 2 * set_.ground_radius * static_cast<double>(i) / static_cast<double>(samples - 1);
        double dealt = 0, taken = 0, one = 0;
        std::size_t gave = 0, got = 0;
        for (const GroupMember& member : group->members)
            for (const Contact& enemy : enemies)
            {
                if (!member.believed_alive)
                    continue;
                if (body_.dealt(member.who, enemy.who, away, one))
                {
                    dealt += one;
                    ++gave;
                }
                if (body_.taken(member.who, enemy.who, away, one))
                {
                    taken += one;
                    ++got;
                }
            }
        // Without the figures of both sides the comparison would be a guess.
        if (gave == 0 || got == 0)
            return false;
        out.own_rate.points.emplace_back(away, dealt / static_cast<double>(gave));
        out.enemy_rate.points.emplace_back(away, taken / static_cast<double>(got));
    }
    return out.known();
}

double PlaceFinder::cover_of(SquadId squad, const Vec3& feet, bool crouched)
{
    const std::vector<Threat> known = threats(squad);
    if (!world_ || known.empty())
        return -1;
    return 1 - clamp01(static_cast<double>(
                   world_->exposure(feet, crouched ? spatial::Stance::crouched : spatial::Stance::standing, known)
                       .hittable));
}

void PlaceFinder::watch_search(SquadId squad, const std::vector<std::pair<Handle, Vec3>>& eyes)
{
    const PlaceRow* const row = row_that("search");
    if (!world_ || !knowledge_ || !row || row->radius <= 0)
        return;
    const SearchState state = knowledge_->search(squad);
    Belief belief;
    if (state.phase != SearchPhase::running || !knowledge_->belief(squad, state.target, belief))
        return;
    const float eye = world_->body().standing_eye;
    for (const BeliefPlace& place : belief.places)
    {
        if (place.cleared)
            continue;
        const Vec3 head = place.position + Vec3{0, 0, eye};
        for (const auto& [who, from] : eyes)
        {
            const double share = 1 - static_cast<double>(distance(from, head)) / row->radius;
            if (share > 0 && world_->sees(from, head))
                knowledge_->spot_seen(squad, place.id, 0, who, share);
        }
    }
}
} // namespace npci
