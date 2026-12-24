// What the world service does by itself while soldiers think: it lays what is known on the ground, plans around what
// teammates hold, keeps handed out corridors usable, notices doors and shields, and works the map out in spare time.
// Everything here starts from think(), an event or the mesh, never from a script.
#include "world_service.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "../../../foundation/ai_spatial/nav_copy.hpp"

namespace npci
{
using namespace spatial;

namespace
{
constexpr double kEver = std::numeric_limits<double>::max();

bool due(double last, double now, float seconds)
{
    return last < 0 || now < last || now - last >= seconds;
}

// Turned around z.
Vec3 turned(const Vec3& v, float yaw)
{
    const Vec3 ahead = from_yaw(yaw);
    return {v.x * ahead.x - v.y * ahead.y, v.x * ahead.y + v.y * ahead.x, v.z};
}

bool crosses(const Vec3& from, const Vec3& to, const Threshold& threshold, float height)
{
    float at = 0;
    return segments_cross(from, to, threshold.a, threshold.b, at) &&
           std::abs(lerp(from, to, at).z - threshold.centre.z) <= height;
}

bool holds(const TimeCost& cost, double seconds)
{
    return (cost.from == 0 && cost.until == 0) || (seconds >= cost.from && seconds <= cost.until);
}
} // namespace

// Who thinks.

WorldService::Circle WorldService::circle_of(Handle soldier, SquadId squad)
{
    return squad != kNoSquad ? Circle{squad, kNoHandle} : Circle{kNoSquad, soldier};
}

int WorldService::team_of(Handle who) const
{
    return ports_.team_of && who != kNoHandle ? ports_.team_of(who) : 0;
}

bool WorldService::same_team(Handle a, Handle b) const
{
    const int team = team_of(a);
    return team != 0 && team == team_of(b);
}

bool WorldService::think(Handle soldier, SquadId squad, float yaw)
{
    Vec3 at;
    if (stopped_ || soldier == kNoHandle || !ready() || !ports_.add_job || !ports_.position_of ||
        !ports_.position_of(soldier, at))
        return false;
    Thinker& thinker = thinkers_[soldier];
    thinker.squad = squad;
    thinker.thought = now_;
    thinker.position = at;
    thinker.yaw = yaw;
    if (due(thinker.shield_looked, now_, settings_.shields.seconds))
    {
        thinker.shield_looked = now_;
        look_for_shield(soldier, thinker);
    }
    look_at_doorways(circle_of(soldier, squad));
    look_after_survey();
    const auto circle = circles_.find(circle_of(soldier, squad));
    return circle == circles_.end() || (!circle->second.busy && due(circle->second.fed, now_, settings_.feeds.seconds));
}

void WorldService::feed_opponents(Handle soldier, SquadId squad, const std::vector<Believed>& opponents)
{
    if (stopped_ || !ports_.add_job || !ready())
        return;
    const Circle circle = circle_of(soldier, squad);
    CircleFeed& feed = circles_[circle];
    if (feed.busy)
        return;
    if (feed.side == 0)
        feed.side = next_side_--;
    auto feeding = std::make_shared<Feeding>();
    feeding->run = run_;
    feeding->circle = circle;
    feeding->team = team_of(soldier);
    // Whoever has not decided anything since the last round is dead or gone.
    for (const auto& [who, thinker] : thinkers_)
        if (thinker.thought >= feed.fed && same_team(who, soldier))
            feeding->members.push_back(thinker.position);
    for (const Believed& opponent : opponents)
    {
        const std::shared_ptr<const Range> range = range_of(opponent);
        for (const Believed::Place& place : opponent.places)
            if (place.weight > 0)
                feeding->sources.push_back({place, range});
        if (opponent.seen && !opponent.places.empty())
            add_influence("traffic", feeding->team, opponent.places.front().position, 0,
                          settings_.feeds.traffic_amount);
    }
    feed.busy = true;
    feed.fed = now_;
    // When the next round is due these places are old: the picture has to be laid out by then.
    ports_.add_job(
        settings_.job_priority, [this, feeding] { return feeding->run != run_ || feed_step(*feeding); },
        Item{about(circle), now_ + settings_.feeds.seconds});
}

std::uint32_t WorldService::about(const Circle& circle)
{
    return circle.first != kNoSquad ? circle.first : circle.second;
}

More WorldService::for_a_while() const
{
    if (settings_.query_seconds <= 0)
        return {};
    return [this, end = clock() + settings_.query_seconds] { return clock() < end; };
}

float WorldService::Range::share(float away) const
{
    if (curve.empty())
        return reach > 0 ? std::max(1 - away / reach, 0.0f) : 0.0f;
    if (away > curve.back().first)
        return 0;
    const auto next = std::lower_bound(curve.begin(), curve.end(), static_cast<double>(away),
                                       [](const auto& point, double at) { return point.first < at; });
    double rate = next->second;
    if (next != curve.begin())
    {
        const auto before = std::prev(next);
        const double part = (away - before->first) / (next->first - before->first);
        rate = before->second + (next->second - before->second) * part;
    }
    return static_cast<float>(std::clamp(rate / peak, 0.0, 1.0));
}

// How far the weapon he was seen with reaches, from the same curve the squad judges its odds by. feeds.threat_reach is
// only for whoever's weapon nobody knows.
std::shared_ptr<const WorldService::Range> WorldService::range_of(const Believed& opponent) const
{
    auto range = std::make_shared<Range>();
    for (const auto& [away, rate] : opponent.curve)
        range->peak = std::max(range->peak, rate);
    if (range->peak <= 0 || opponent.curve.back().first <= 0)
    {
        range->reach = settings_.feeds.threat_reach;
        return range;
    }
    range->curve = opponent.curve;
    // Less than what the layer keeps would be gone at its next step, so the ground is not looked at that far out.
    const auto layer = settings_.layers.find("threat");
    const double least = layer != settings_.layers.end() ? layer->second.forget : 0.0;
    for (std::size_t i = 0; i < range->curve.size(); ++i)
        if (range->curve[i].second / range->peak > least)
            range->reach = static_cast<float>(range->curve[std::min(i + 1, range->curve.size() - 1)].first);
    return range;
}

// 1 place an opponent may be at after the other, as much of the ground around it as 1 step has time for, then what
// the group itself is worth.
bool WorldService::feed_step(Feeding& feeding)
{
    if (!feeding.sources.empty())
    {
        const Feeding::Source& source = feeding.sources.back();
        if (!feeding.started)
        {
            if (!ground(source.place.position, feeding.from))
            {
                feeding.sources.pop_back();
                return false;
            }
            feeding.started = true;
            feeding.guessed = false;
            feeding.keys.clear();
            nav_.around(feeding.from.position, source.range->reach, feeding.keys);
        }
        const PolyKey from = feeding.from.polygon;
        const More more = for_a_while();
        while (!feeding.keys.empty())
        {
            const PolyKey key = feeding.keys.back();
            feeding.keys.pop_back();
            const NavPolygon* const polygon = nav_.polygon(key);
            const float away = polygon ? distance(polygon->centre, feeding.from.position) : source.range->reach;
            const float share = away < source.range->reach ? source.range->share(away) : 0.0f;
            if (share > 0)
            {
                float seen = 1;
                if (key != from)
                    switch (visibility_.known(from, key))
                    {
                    case Sight::unknown:
                        seen = settings_.feeds.sight_unknown;
                        feeding.guessed = true;
                        break;
                    case Sight::none:
                        seen = 0;
                        break;
                    case Sight::some:
                        seen = settings_.feeds.sight_some;
                        break;
                    case Sight::full:
                        break;
                    }
                const float amount = static_cast<float>(source.place.weight) * seen * share;
                if (amount > 0)
                    feeding.threat[key] += amount;
            }
            if (!go_on(more))
                return false;
        }
        if (feeding.guessed)
            want_sights(feeding.circle, from, source.range->reach);
        feeding.sources.pop_back();
        feeding.started = false;
        return false;
    }
    const auto feed = circles_.find(feeding.circle);
    if (feed == circles_.end())
        return true;
    for (const auto& [key, amount] : feeding.threat)
        influence_.raise("threat", feed->second.side, key, amount);
    std::map<PolyKey, float> strength;
    for (const Vec3& member : feeding.members)
    {
        std::vector<PolyKey> keys;
        nav_.around(member, settings_.feeds.strength_reach, keys);
        for (const PolyKey key : keys)
            if (const NavPolygon* const polygon = nav_.polygon(key))
                strength[key] +=
                    std::max(1 - distance(polygon->centre, member) / settings_.feeds.strength_reach, 0.0f);
    }
    raise_around("strength", feeding.team, strength);
    feed->second.busy = false;
    return true;
}

void WorldService::raise_around(const char* layer, int side, const std::map<PolyKey, float>& amounts)
{
    for (const auto& [key, amount] : amounts)
        if (amount > 0)
            influence_.raise(layer, side, key, amount);
}

void WorldService::note_loss(const Vec3& where, int team)
{
    add_influence("losses", team, where, settings_.feeds.loss_reach, settings_.feeds.loss_amount);
}

void WorldService::note_hit(Handle soldier)
{
    Vec3 at;
    if (ports_.position_of && ports_.position_of(soldier, at))
        add_influence("fire", team_of(soldier), at, settings_.feeds.fire_reach, settings_.feeds.fire_amount);
}

// Lines of sight nobody asked for yet, 1 pair per step.

void WorldService::want_sights(const Circle& circle, PolyKey from, float reach)
{
    if (!ports_.add_idle_job)
        return;
    const auto [round, fresh] = sights_.try_emplace(circle);
    auto& wanted_from = round->second.wanted;
    const auto held =
        std::find_if(wanted_from.begin(), wanted_from.end(), [&](const auto& one) { return one.first == from; });
    if (held == wanted_from.end())
        wanted_from.emplace_back(from, reach);
    else if (held->second < reach)
    {
        // A weapon that reaches farther: look again, what is known by now costs nothing.
        held->second = reach;
        if (held == wanted_from.begin())
            round->second.started = false;
    }
    // Better known a second later than not at all, so there is no time by which it has to be done.
    if (fresh)
        ports_.add_idle_job([this, circle, run = run_] { return run != run_ || sight_step(circle); },
                            Item{about(circle)});
}

bool WorldService::sight_step(const Circle& circle)
{
    const auto held = sights_.find(circle);
    if (held == sights_.end())
        return true;
    SightRound& round = held->second;
    if (round.wanted.empty())
    {
        sights_.erase(held);
        return true;
    }
    const auto [from, reach] = round.wanted.front();
    const NavPolygon* const source = nav_.polygon(from);
    if (!round.started)
    {
        round.started = true;
        round.left.clear();
        if (source)
            nav_.around(source->centre, reach, round.left);
    }
    while (source && !round.left.empty())
    {
        const PolyKey to = round.left.back();
        round.left.pop_back();
        if (to == from || visibility_.known(from, to) != Sight::unknown)
            continue;
        visibility_.look(nav_, traces_, body_, from, to);
        return false;
    }
    round.wanted.pop_front();
    round.started = false;
    return false;
}

// Where the sides meet.

WorldService::Sides WorldService::sides_of(Handle member) const
{
    Sides sides;
    sides.team = team_of(member);
    const auto thinker = thinkers_.find(member);
    const auto circle =
        circles_.find(circle_of(member, thinker != thinkers_.end() ? thinker->second.squad : SquadId{kNoSquad}));
    if (circle != circles_.end())
        sides.circle = circle->second.side;
    return sides;
}

// The plain amounts: 1 soldier close by is worth as much as 1 opponent who can hit this ground from close by.
WorldService::Balance WorldService::balance(const Sides& sides, PolyKey polygon) const
{
    Balance result;
    result.own = influence_.value("strength", sides.team, polygon);
    // What a script or a commander told the whole team counts too.
    result.enemy = influence_.value("threat", sides.team, polygon);
    if (sides.circle != 0)
        result.enemy += influence_.value("threat", sides.circle, polygon);
    return result;
}

std::vector<FrontPlace> WorldService::front(Handle member) const
{
    std::vector<FrontPlace> result;
    const Sides sides = sides_of(member);
    const auto* const held = influence_.amounts("strength", sides.team);
    if (!held)
        return result;
    for (const auto& [key, strength] : *held)
    {
        const NavPolygon* const polygon = nav_.polygon(key);
        const Balance here = balance(sides, key);
        if (!polygon || here.own <= 0 || here.own <= here.enemy)
            continue;
        FrontPlace place;
        for (const NavEdge& edge : polygon->edges)
        {
            const NavPolygon* const next = edge.to != kNoPolygon ? nav_.polygon(edge.to) : nullptr;
            if (!next)
                continue;
            const Balance there = balance(sides, edge.to);
            if (there.enemy <= 0 || there.own > there.enemy ||
                (place.beyond != kNoPolygon && there.enemy - there.own <= place.enemy_beyond - place.own_beyond))
                continue;
            place.beyond = edge.to;
            place.toward = next->centre;
            place.own_beyond = there.own;
            place.enemy_beyond = there.enemy;
        }
        if (place.beyond == kNoPolygon)
            continue;
        place.polygon = key;
        place.position = polygon->centre;
        place.own = here.own;
        place.enemy = here.enemy;
        result.push_back(place);
    }
    std::sort(result.begin(), result.end(), [](const FrontPlace& a, const FrontPlace& b) {
        return a.margin() != b.margin() ? a.margin() < b.margin() : a.polygon < b.polygon;
    });
    return result;
}

bool WorldService::front_crossing(Handle member, const Route& route, FrontPlace& out) const
{
    const Sides sides = sides_of(member);
    FrontPlace last;
    for (const PathStep& step_on : route.corridor)
    {
        const NavPolygon* const polygon = nav_.polygon(step_on.polygon);
        if (!polygon)
            continue;
        const Balance here = balance(sides, step_on.polygon);
        if (here.own > here.enemy)
        {
            last.polygon = step_on.polygon;
            last.position = polygon->centre;
            last.own = here.own;
            last.enemy = here.enemy;
        }
        else if (here.enemy > 0 && last.polygon != kNoPolygon)
        {
            last.beyond = step_on.polygon;
            last.toward = polygon->centre;
            last.own_beyond = here.own;
            last.enemy_beyond = here.enemy;
            out = last;
            return true;
        }
    }
    return false;
}

// What lies on the ground, for 1 person.

WorldService::Ground WorldService::ground_for(Handle who) const
{
    Ground result;
    const Sides sides = sides_of(who);
    const int team = sides.team;
    for (const auto& [name, use] : settings_.layer_uses)
    {
        Laid laid;
        laid.use = &use;
        const auto take = [&](int side) {
            const auto* const amounts = influence_.amounts(name, side);
            if (amounts && !amounts->empty())
                laid.amounts.push_back(amounts);
        };
        switch (use.whose)
        {
        case LayerSide::group:
            if (sides.circle != 0)
                take(sides.circle);
            // What was told to the whole team, by a script or a commander.
            take(team);
            break;
        case LayerSide::team:
            take(team);
            break;
        case LayerSide::others:
            for (const int side : influence_.sides(name))
                if (side == 0 || side != team)
                    take(side);
            break;
        }
        if (!laid.amounts.empty())
            result.push_back(std::move(laid));
    }
    return result;
}

float WorldService::sum_of(const Ground& laid_out, PolyKey polygon, float LayerUse::*weight)
{
    float sum = 0;
    for (const Laid& laid : laid_out)
    {
        if (laid.use->*weight <= 0)
            continue;
        float amount = 0;
        for (const auto* const amounts : laid.amounts)
            if (const auto found = amounts->find(polygon); found != amounts->end())
                amount += found->second;
        const float share = std::clamp(amount / laid.use->full, 0.0f, 1.0f);
        sum += laid.use->*weight * (laid.use->wanted ? 1 - share : share);
    }
    return sum;
}

void WorldService::lay_on(CoverQuery& query) const
{
    for (const auto& [holder, list] : noted_claims_)
        if (holder != query.who && same_team(holder, query.who))
            for (const NotedClaim& noted : list)
                if (noted.claim.kind == ClaimKind::spot)
                {
                    query.taken.push_back(noted.claim.centre);
                    if (query.spacing <= 0)
                        query.spacing = noted.claim.radius;
                }
    if (query.prior)
        return;
    const Ground laid_out = ground_for(query.who);
    const float open = visibility_.size() > 0 ? settings_.openness_weight : 0.0f;
    float whole = open;
    for (const Laid& laid : laid_out)
        whole += laid.use->spot;
    if (whole <= 0)
        return;
    query.prior = [this, laid_out, open, whole](const CoverSpot& spot) {
        const float bad =
            sum_of(laid_out, spot.polygon, &LayerUse::spot) + open * visibility_.openness(spot.polygon);
        return std::clamp(1 - bad / whole, 0.0f, 1.0f);
    };
    query.prior_weight = settings_.ground_weight;
}

void WorldService::lay_on(RouteQuery& query, Handle who) const
{
    const Ground laid_out = ground_for(who);
    if (query.mover.speed <= 0 || std::none_of(laid_out.begin(), laid_out.end(), [](const Laid& laid) {
            return laid.use->route > 0;
        }))
        return;
    query.ground = [laid_out, speed = query.mover.speed](const NavPolygon& polygon) {
        return sum_of(laid_out, polygon.key, &LayerUse::route) * polygon.radius * 2 / speed;
    };
}

void WorldService::lay_on(EscapeQuery& query) const
{
    const Ground laid_out = ground_for(query.who);
    if (!laid_out.empty())
        query.ground = [laid_out](PolyKey polygon) { return sum_of(laid_out, polygon, &LayerUse::retreat); };
}

// Dangers.

std::vector<std::pair<PolyKey, float>> WorldService::zone_ground(const Zone& zone, double at) const
{
    std::vector<std::pair<PolyKey, float>> result;
    const bool line = zone.shape == ZoneShape::capsule || zone.shape == ZoneShape::cone;
    const Vec3 middle = line ? lerp(zone.centre, zone.end, 0.5f) : zone.centre;
    const float reach = (line ? distance(zone.centre, zone.end) * 0.5f : 0.0f) + zone.outer_radius + zone.error;
    std::vector<PolyKey> keys;
    nav_.around(middle, zone.shape == ZoneShape::cone ? reach * 2 : reach, keys);
    for (const PolyKey key : keys)
        if (const NavPolygon* const polygon = nav_.polygon(key))
        {
            const Vec3 close = line ? closest_on_segment(polygon->centre, zone.centre, zone.end) : zone.centre;
            const float share = zone_share(zone, closest_on_polygon(close, *polygon), body_, at);
            if (share > 0)
                result.emplace_back(key, share);
        }
    return result;
}

std::vector<TimeCost> WorldService::danger_costs(Handle who) const
{
    std::vector<TimeCost> costs;
    const int team = team_of(who);
    for (const Zone& zone : danger_.zones())
    {
        if (zone.damage <= 0 || (zone.team != 0 && zone.team == team))
            continue;
        TimeCost cost;
        cost.kind = zone.kind;
        cost.centre = zone.centre;
        cost.seconds = zone.damage * settings_.danger_detour;
        cost.from = std::max(zone.starts - now_, 0.0);
        cost.until = zone.ends > 0 ? std::max(zone.ends - now_, 0.0) : kEver;
        for (const auto& [key, share] : zone_ground(zone, std::max(zone.starts, now_)))
            cost.polygons.push_back(key);
        if (!cost.polygons.empty())
            costs.push_back(std::move(cost));
    }
    return costs;
}

void WorldService::feed_dangers()
{
    for (const Zone& zone : danger_.zones())
        if (zone.damage > 0)
            for (const auto& [key, share] : zone_ground(zone, std::max(zone.starts, now_)))
                influence_.raise("danger", zone.team, key, share * zone.damage);
}

const DangerRow& WorldService::danger_row(const std::string& weapon) const
{
    static const DangerRow none;
    const DangerRow* rest = nullptr;
    for (const DangerRow& row : settings_.dangers)
    {
        if (!weapon.empty() && std::find(row.weapons.begin(), row.weapons.end(), weapon) != row.weapons.end())
            return row;
        if (row.weapons.empty() && !rest)
            rest = &row;
    }
    return rest ? *rest : none;
}

std::string WorldService::thrown_by(Handle npc) const
{
    const std::string weapon = ports_.thrown_weapon ? ports_.thrown_weapon(npc) : std::string{};
    return weapon.empty() ? std::string{} : danger_row(weapon).projectile;
}

std::string WorldService::grenade_of(Handle npc) const
{
    const std::string weapon = ports_.thrown_weapon ? ports_.thrown_weapon(npc) : std::string{};
    return weapon.empty() ? std::string{} : danger_row(weapon).grenade;
}

std::string WorldService::grenade_at(const std::string& danger) const
{
    const auto known = mirrored_.find(danger);
    return known == mirrored_.end() ? std::string{} : known->second.grenade;
}

void WorldService::mirror_dangers(const std::vector<GameDanger>& list)
{
    std::set<std::string> there;
    for (const GameDanger& danger : list)
    {
        there.insert(danger.id);
        const DangerRow& row = danger_row(danger.weapon);
        const Projectile* const kind = row.projectile.empty() ? nullptr : projectile(row.projectile);
        const bool flies = kind && length(danger.velocity) > settings_.throwing.rest_speed;
        const auto before = mirrored_.find(danger.id);
        const bool fresh = before == mirrored_.end();
        if (!fresh)
        {
            const Mirrored& told = before->second;
            const float since = static_cast<float>(now_ - told.time);
            Vec3 expected = told.from;
            if (told.flies && kind)
                expected = raised(told.from + told.velocity * since, -0.5f * kind->gravity * since * since);
            // It flies as foretold, or lies where it lay. The zone's error covers small moves, so everybody's plans
            // stay valid through them.
            if (told.flies == flies && distance(expected, danger.position) <= settings_.mirrored_error)
                continue;
        }
        Zone zone;
        zone.id = danger.id;
        zone.kind = row.kind;
        zone.source = danger.source;
        zone.team = danger.team;
        zone.centre = danger.position;
        zone.outer_radius = danger.radius;
        zone.error = settings_.mirrored_error;
        zone.damage = row.damage;
        zone.lasting = row.lasting;
        zone.blocks_sight = row.blocks_sight;
        zone.starts = danger.created;
        if (flies)
        {
            const float left =
                kind->fuse > 0 ? std::max(static_cast<float>(danger.created + kind->fuse - now_), 0.0f) : 0.0f;
            const spatial::Prediction landing =
                spatial::predict(traces_, danger.position, danger.velocity, *kind, left, settings_.throwing,
                                 danger.source);
            zone.centre = landing.burst;
            zone.error += landing.error_radius;
            zone.starts = now_ + landing.seconds;
        }
        set_danger(zone);
        mirrored_[danger.id] = {danger.position, danger.velocity, now_, flies, row.grenade};
        // The hand of an NPC threw it: who carries such a weapon is one.
        if (fresh && !row.grenade.empty() && ports_.thrown_weapon &&
            !ports_.thrown_weapon(danger.source).empty())
        {
            Event thrown;
            thrown.kind = "world.grenade_thrown";
            thrown.source = danger.source;
            thrown.at(zone.centre).set("grenade_kind", std::string_view(row.grenade));
            publish(std::move(thrown));
        }
    }
    for (auto it = mirrored_.begin(); it != mirrored_.end();)
    {
        if (there.count(it->first) != 0)
        {
            ++it;
            continue;
        }
        remove_danger(it->first);
        it = mirrored_.erase(it);
    }
}

// What teammates hold.

void WorldService::note_claim(Handle holder, const Claim& claim, double until)
{
    std::vector<NotedClaim>& list = noted_claims_[holder];
    const auto before = std::find_if(list.begin(), list.end(),
                                     [&](const NotedClaim& one) { return one.claim.id == claim.id; });
    if (before != list.end())
        *before = {claim, until};
    else
        list.push_back({claim, until});
}

void WorldService::drop_claims(Handle holder)
{
    noted_claims_.erase(holder);
    corridor_claims_.erase(holder);
    cover_claims_.erase(holder);
    aim_claims_.erase(holder);
}

std::vector<NotedClaim> WorldService::noted_claims(Handle holder) const
{
    const auto found = noted_claims_.find(holder);
    return found == noted_claims_.end() ? std::vector<NotedClaim>{} : found->second;
}

void WorldService::drop_own_claims(std::map<Handle, std::vector<std::uint64_t>>& own, Handle holder)
{
    const auto ids = own.find(holder);
    if (ids == own.end())
        return;
    const auto list = noted_claims_.find(holder);
    if (list != noted_claims_.end())
    {
        std::erase_if(list->second, [&](const NotedClaim& one) {
            return std::find(ids->second.begin(), ids->second.end(), one.claim.id) != ids->second.end();
        });
        if (list->second.empty())
            noted_claims_.erase(list);
    }
    own.erase(ids);
}

void WorldService::expire_claims()
{
    for (auto it = noted_claims_.begin(); it != noted_claims_.end();)
    {
        std::erase_if(it->second, [&](const NotedClaim& one) { return one.until > 0 && one.until < now_; });
        it = it->second.empty() ? noted_claims_.erase(it) : std::next(it);
    }
}

void WorldService::note_aim(Handle soldier, const Vec3& target)
{
    Vec3 at;
    if (stopped_ || !ports_.position_of || !ports_.position_of(soldier, at))
        return;
    drop_own_claims(aim_claims_, soldier);
    const Claim lane = claim_lane(raised(at, body_.muzzle), target, settings_.claims.lane_half_width);
    // 0 would hold it for good.
    if (settings_.claims.lane_hold <= 0)
        return;
    note_claim(soldier, lane, now_ + settings_.claims.lane_hold);
    aim_claims_[soldier].push_back(lane.id);
}

void WorldService::note_corridor(Handle npc, const Leg& leg)
{
    drop_own_claims(corridor_claims_, npc);
    if (leg.corridor.empty())
        return;
    const double until = now_ + leg.seconds + settings_.claims.hold;
    Route part;
    part.legs.push_back(leg);
    part.corridor = leg.corridor;
    // The arrivals of a leg count from the start of its route.
    const float first = leg.corridor.front().arrival;
    for (PathStep& step_on : part.corridor)
        step_on.arrival -= first;
    const Claim way = claim_way(part, now_, settings_.claims.hold);
    note_claim(npc, way, until);
    corridor_claims_[npc].push_back(way.id);
    std::vector<Threshold> crossed;
    for (const PathStep& step_on : leg.corridor)
    {
        const auto entry = known_.find(step_on.polygon);
        if (entry == known_.end())
            continue;
        for (const Threshold& threshold : entry->second.thresholds)
            for (std::size_t i = 1; i < leg.points.size(); ++i)
                if (threshold.bodies < 2 && crosses(leg.points[i - 1], leg.points[i], threshold, body_.height))
                {
                    merge_threshold(crossed, threshold, body_);
                    break;
                }
    }
    for (const Threshold& threshold : crossed)
    {
        const Claim door = claim_threshold(threshold);
        note_claim(npc, door, until);
        corridor_claims_[npc].push_back(door.id);
    }
}

std::vector<TimeCost> WorldService::claim_costs(Handle who) const
{
    std::vector<TimeCost> costs;
    for (const auto& [holder, list] : noted_claims_)
    {
        if (holder == who || !same_team(holder, who))
            continue;
        for (const NotedClaim& noted : list)
        {
            const Claim& claim = noted.claim;
            TimeCost cost;
            cost.kind = "claim";
            cost.until = noted.until > 0 ? std::max(noted.until - now_, 0.0) : kEver;
            switch (claim.kind)
            {
            case ClaimKind::way:
                cost.seconds = settings_.claims.way_seconds;
                for (const PathStep& step_on : claim.way)
                {
                    const double arrival = step_on.arrival - now_;
                    if (arrival + claim.hold <= 0)
                        continue;
                    cost.from = std::max(arrival, 0.0);
                    cost.until = arrival + claim.hold;
                    cost.polygons = {step_on.polygon};
                    costs.push_back(cost);
                }
                break;
            case ClaimKind::lane:
            {
                cost.seconds = settings_.claims.lane_seconds;
                const float room = claim.radius + body_.radius;
                std::vector<PolyKey> keys;
                nav_.around(lerp(claim.centre, claim.end, 0.5f), distance(claim.centre, claim.end) * 0.5f + room, keys);
                for (const PolyKey key : keys)
                    if (const NavPolygon* const polygon = nav_.polygon(key))
                    {
                        const Vec3 line = closest_on_segment(polygon->centre, claim.centre, claim.end);
                        const Vec3 close = closest_on_polygon(line, *polygon);
                        // A line of fire passes above whoever stands more than a body lower.
                        if (distance_2d(close, line) < room && std::abs(line.z - close.z) <= body_.height)
                            cost.polygons.push_back(key);
                    }
                if (!cost.polygons.empty())
                    costs.push_back(std::move(cost));
                break;
            }
            case ClaimKind::threshold:
                cost.seconds = settings_.claims.threshold_seconds;
                cost.across = true;
                cost.a = claim.centre;
                cost.b = claim.end;
                cost.radius = body_.height;
                costs.push_back(std::move(cost));
                break;
            case ClaimKind::spot:
            case ClaimKind::target:
                break; // nobody's way
            }
        }
    }
    return costs;
}

// Ways.

RouteQuery WorldService::route_query(const Walker& walker, const RouteWish& wish) const
{
    RouteQuery query;
    query.mover = mover_of(walker);
    if (!wish.ride)
        query.mover.rides = 0;
    query.threats = wish.threats;
    query.costs = danger_costs(walker.who);
    for (const std::vector<TimeCost>& more : {claim_costs(walker.who), door_costs(), wish.costs})
        query.costs.insert(query.costs.end(), more.begin(), more.end());
    query.caution = wish.caution;
    query.cover_stops = wish.cover_stops;
    lay_on(query, walker.who);
    return query;
}

void WorldService::finish(Route& route, const Walker& walker, const RouteWish& wish, const More& more)
{
    look_ahead(route, tracer_, wish.threats, body_, mover_of(walker).speed, settings_.routes, more);
    route = tell(std::move(route), walker);
}

void WorldService::look_ahead(Route& route, ExposureTracer& tracer, const std::vector<Threat>& threats,
                              const Body& body, float speed, const RouteSettings& settings, const More& more)
{
    if (!route.found || threats.empty())
        return;
    route.has_limit = spatial::limit_of_advance(route, tracer, threats, body, speed, settings, route.limit,
                                                route.limit_distance);
    std::vector<Vec3> eyes;
    for (const Threat& threat : threats)
        eyes.push_back(raised(threat.position, body.standing_eye));
    for (Leg& leg : route.legs)
    {
        if (leg.has_facing)
            continue;
        // The first of them that comes into view on this leg, or the nearest when none does.
        Vec3 toward = *std::min_element(eyes.begin(), eyes.end(), [&](const Vec3& a, const Vec3& b) {
            return distance(a, leg.goal) < distance(b, leg.goal);
        });
        if (const std::vector<Reveal> seen = spatial::reveals(tracer, leg.points, eyes, body, more); !seen.empty())
            toward = seen.front().what;
        if (distance_2d(toward, leg.goal) <= 0)
            continue;
        leg.has_facing = true;
        leg.facing = yaw_of(toward - leg.goal);
    }
}

PathQuery WorldService::corridor_query(Handle npc, const Place& from, const PathGoal& goal) const
{
    PathQuery query;
    query.from = from;
    query.goals.push_back(goal);
    Walker walker;
    walker.who = npc;
    query.mover = mover_of(walker);
    std::unordered_map<PolyKey, std::vector<TimeCost>> on;
    std::vector<TimeCost> lines;
    for (const std::vector<TimeCost>& list : {danger_costs(npc), claim_costs(npc), door_costs()})
        for (const TimeCost& cost : list)
            if (cost.across)
                lines.push_back(cost);
            else
                for (const PolyKey key : cost.polygons)
                {
                    TimeCost own = cost;
                    own.polygons.clear();
                    on[key].push_back(std::move(own));
                }
    // Both hold copies: they run on another thread.
    query.extra = [on](const NavPolygon& polygon, float seconds) {
        float sum = 0;
        if (const auto found = on.find(polygon.key); found != on.end())
            for (const TimeCost& cost : found->second)
                if (holds(cost, seconds))
                    sum += cost.seconds;
        return sum;
    };
    query.barrier = [lines](const Vec3& a, const Vec3& b) {
        float sum = 0, at = 0;
        for (const TimeCost& cost : lines)
            if (segments_cross(a, b, cost.a, cost.b, at) &&
                std::abs(lerp(a, b, at).z - lerp(cost.a, cost.b, 0.5f).z) <= cost.radius)
                sum += cost.seconds;
        return sum;
    };
    return query;
}

void WorldService::check_corridors()
{
    std::vector<Handle> broken;
    for (const auto& [npc, leg] : followed_)
    {
        Route part;
        part.corridor = leg.corridor;
        if (!leg.corridor.empty() && !route_intact(part))
            broken.push_back(npc);
    }
    for (const Handle npc : broken)
    {
        const Leg& leg = followed_.at(npc);
        Vec3 at;
        Place from;
        PathGoal goal;
        if (!ready() || !ports_.position_of || !ports_.position_of(npc, at) || !ground(at, from) ||
            !ground(leg.goal, goal.place))
        {
            lose_corridor(npc);
            continue;
        }
        const std::uint64_t ticket = next_ticket_++;
        repairs_[npc] = ticket;
        const PathQuery query = corridor_query(npc, from, goal);
        if (!ports_.background)
        {
            corridor_answer(npc, ticket, run_, find_path(nav_, query));
            continue;
        }
        const auto copy = std::make_shared<const NavCopy>(
            nav_, lerp(from.position, goal.place.position, 0.5f),
            distance(from.position, goal.place.position) * 0.5f + settings_.prepare_radius);
        ports_.background([this, npc, ticket, run = run_, query, copy]() -> std::function<void()> {
            const Path path = find_path(*copy, query);
            return [this, npc, ticket, run, path] { corridor_answer(npc, ticket, run, path); };
        });
    }
}

void WorldService::corridor_answer(Handle npc, std::uint64_t ticket, std::uint64_t run, const Path& path)
{
    const auto asked = repairs_.find(npc);
    const auto followed = followed_.find(npc);
    // The soldier got another way in the meantime, or the level is gone.
    if (stopped_ || run != run_ || asked == repairs_.end() || asked->second != ticket || followed == followed_.end())
        return;
    repairs_.erase(asked);
    Leg leg = followed->second;
    leg.corridor = path.corridor;
    leg.points = path.points;
    leg.seconds = path.seconds;
    Route part;
    part.corridor = path.corridor;
    std::string reason;
    if (!path.found || !route_intact(part) || !ports_.follow || !ports_.follow(npc, leg, reason))
    {
        lose_corridor(npc);
        return;
    }
    followed->second = leg;
    note_corridor(npc, leg);
    Event event;
    event.kind = "world.corridor_repaired";
    event.source = npc;
    event.at(leg.goal).set("polygons", static_cast<double>(leg.corridor.size())).set("seconds", leg.seconds);
    publish(std::move(event));
}

void WorldService::lose_corridor(Handle npc)
{
    const auto followed = followed_.find(npc);
    if (followed == followed_.end())
        return;
    const Vec3 goal = followed->second.goal;
    unfollow(npc);
    Event event;
    event.kind = "world.corridor_lost";
    event.source = npc;
    event.at(goal);
    publish(std::move(event));
}

// Doors, and other things that stand in an opening or that cover leans on.

std::vector<TimeCost> WorldService::door_costs() const
{
    std::vector<TimeCost> costs;
    for (const auto& [id, passage] : closed_)
    {
        TimeCost cost;
        cost.kind = "door";
        cost.across = true;
        cost.a = passage.threshold.a;
        cost.b = passage.threshold.b;
        cost.radius = body_.height;
        cost.seconds = settings_.doors.open_seconds;
        costs.push_back(std::move(cost));
    }
    return costs;
}

const std::map<std::uint64_t, ClosedPassage>& WorldService::closed_passages() const
{
    return closed_;
}

void WorldService::look_at_doorways(const Circle& circle)
{
    DoorLook& look = door_looks_[circle];
    if (look.probing || !due(look.looked, now_, settings_.doors.seconds))
        return;
    look.probing = true;
    auto round = std::make_shared<DoorRound>();
    round->run = run_;
    round->circle = circle;
    for (const auto& [who, thinker] : thinkers_)
        if (thinker.thought >= look.looked && circle_of(who, thinker.squad) == circle)
            round->around.push_back(thinker.position);
    look.looked = now_;
    // A door found shut a second later is still shut, so there is no time by which it has to be done.
    ports_.add_job(
        settings_.job_priority, [this, round] { return round->run != run_ || door_step(*round); },
        Item{about(circle)});
}

// 1 doorway per step.
bool WorldService::door_step(DoorRound& round)
{
    if (!round.gathered)
    {
        round.gathered = true;
        look_at_leaning();
        // Those known to be closed first: they keep their number.
        for (const auto& [id, passage] : closed_)
            round.doorways.push_back(passage.threshold);
        std::set<PolyKey> keys;
        for (const Vec3& centre : round.around)
        {
            std::vector<PolyKey> some;
            nav_.around(centre, settings_.prepare_radius, some);
            keys.insert(some.begin(), some.end());
        }
        for (const PolyKey key : keys)
            if (const auto entry = known_.find(key); entry != known_.end())
                for (const Threshold& threshold : entry->second.thresholds)
                    if (std::none_of(round.doorways.begin(), round.doorways.end(), [&](const Threshold& one) {
                            return distance(one.centre, threshold.centre) <= body_.radius;
                        }))
                        round.doorways.push_back(threshold);
        return false;
    }
    if (round.doorways.empty())
    {
        if (const auto look = door_looks_.find(round.circle); look != door_looks_.end())
            look->second.probing = false;
        return true;
    }
    const Threshold threshold = round.doorways.back();
    round.doorways.pop_back();
    const Vec3 way = normalized(flat(threshold.through)) * (body_.radius * 2);
    const Vec3 mins{-body_.radius, -body_.radius, body_.step}, maxs{body_.radius, body_.radius, body_.height};
    const Hit hit = traces_.hull(threshold.centre - way, threshold.centre + way, mins, maxs, Ray::body);
    set_passage(threshold, hit.hit || hit.inside ? hit.entity : kNoHandle);
    return false;
}

void WorldService::set_passage(const Threshold& threshold, Handle by)
{
    const auto before = closed_.find(threshold.id);
    if (by == kNoHandle ? before == closed_.end() : before != closed_.end())
    {
        if (by != kNoHandle)
            before->second.by = by;
        return;
    }
    Event event;
    event.kind = by != kNoHandle ? "world.passage_closed" : "world.passage_opened";
    event.source = by != kNoHandle ? by : before->second.by;
    event.at(threshold.centre).set("passage", std::to_string(threshold.id)).set("width", threshold.width);
    if (by != kNoHandle)
    {
        closed_[threshold.id] = {threshold, by};
        was_closed_[threshold.id] = threshold;
    }
    else
        closed_.erase(before);
    visibility_.forget(nav_, threshold.centre, threshold.width);
    tracer_.clear();
    terrains_.clear();
    heard_.clear();
    publish(std::move(event));
    changed("passage");
}

// Which entity each spot leans on: when that one moves away, the spot is no cover any more.
void WorldService::note_leaning(const std::vector<CoverSpot>& spots)
{
    if (!ports_.position_of)
        return;
    for (const CoverSpot& spot : spots)
    {
        const float height = spot.hidden_stance() == Stance::crouched ? body_.crouched_eye : body_.standing_eye;
        const Vec3 from = raised(spot.position, height);
        const Hit hit =
            traces_.line(from, from + from_yaw(spot.yaw) * (spot.distance + body_.radius * 2), Ray::shot);
        Vec3 at;
        if (!hit.hit || hit.entity == kNoHandle || !ports_.position_of(hit.entity, at))
            continue;
        const auto [entry, fresh] = leaning_.try_emplace(hit.entity, Leaning{at, spot.position, body_.radius * 2});
        if (!fresh)
            entry->second.radius =
                std::max(entry->second.radius, distance(entry->second.spot, spot.position) + body_.radius * 2);
    }
}

void WorldService::look_at_leaning()
{
    std::vector<Leaning> again;
    for (auto it = leaning_.begin(); it != leaning_.end();)
    {
        Vec3 at;
        const bool there = ports_.position_of(it->first, at);
        if (there && distance(at, it->second.at) <= body_.radius)
        {
            ++it;
            continue;
        }
        again.push_back(it->second);
        if (there)
            moving_[it->first] = {at, at, it->second.radius};
        it = leaning_.erase(it);
    }
    // Where it goes is only worth the work once it stays there.
    for (auto it = moving_.begin(); it != moving_.end();)
    {
        Vec3 at;
        const bool there = ports_.position_of(it->first, at);
        const bool rests = there && !(at.x != it->second.at.x || at.y != it->second.at.y || at.z != it->second.at.z);
        if (there && !rests)
        {
            it->second.at = it->second.spot = at;
            ++it;
            continue;
        }
        if (rests)
            again.push_back(it->second);
        it = moving_.erase(it);
    }
    for (const Leaning& place : again)
        regenerate(place.spot, place.radius);
}

// Shields people carry.

void WorldService::look_for_shield(Handle who, Thinker& thinker)
{
    const Vec3 ahead = from_yaw(thinker.yaw);
    const Vec3 chest = raised(thinker.position, body_.muzzle);
    const Hit hit = traces_.line(chest, chest + ahead * settings_.shields.reach, Ray::shot, who);
    const Handle what = hit.hit || hit.inside ? hit.entity : kNoHandle;
    if (const auto carried = shields_.find(who); carried != shields_.end())
    {
        if (carried->second == what)
            return;
        let_go_of_shield(who);
    }
    Vec3 at;
    if (what == kNoHandle || !ports_.position_of(what, at))
    {
        thinker.ahead = kNoHandle;
        return;
    }
    const Vec3 offset = turned(at - thinker.position, -thinker.yaw);
    if (thinker.ahead != what || distance(offset, thinker.ahead_offset) > body_.radius)
    {
        thinker.ahead = what;
        thinker.ahead_offset = offset;
        thinker.ahead_from = thinker.position;
        return;
    }
    // A wall he stands at does not come along.
    if (distance_2d(thinker.position, thinker.ahead_from) < settings_.shields.moved)
        return;
    float half = 0;
    for (const float side : {1.0f, -1.0f})
        for (float out = settings_.shields.step; out <= settings_.shields.reach; out += settings_.shields.step)
        {
            const Vec3 from = chest + left_of(ahead) * (side * out);
            if (traces_.line(from, from + ahead * settings_.shields.reach, Ray::shot, who).entity != what)
                break;
            half = std::max(half, out);
        }
    if (half <= 0)
        return;
    add_object(what, at, half);
    objects_[what].carrier = who;
    objects_[what].offset = offset;
    shields_[who] = what;
}

void WorldService::let_go_of_shield(Handle carrier)
{
    const auto carried = shields_.find(carrier);
    if (carried == shields_.end())
        return;
    const Handle what = carried->second;
    shields_.erase(carried);
    remove_object(what);
}

void WorldService::shield_spots(Handle entity, const CoverObject& object, const std::vector<Threat>& threats,
                                Handle who, std::vector<CoverSpot>& out)
{
    const auto carrier = thinkers_.find(object.carrier);
    const auto own = thinkers_.find(who);
    // Room behind a shield is for those who move with its carrier.
    if (carrier == thinkers_.end() || own == thinkers_.end() || carrier->second.squad == kNoSquad ||
        carrier->second.squad != own->second.squad)
        return;
    const std::size_t behind = static_cast<std::size_t>(std::count_if(
        thinkers_.begin(), thinkers_.end(),
        [&](const auto& one) { return one.first != object.carrier && one.second.squad == own->second.squad; }));
    for (const Threat& threat : threats)
        for (std::size_t rank = 0; rank < behind; ++rank)
        {
            bool fits = false;
            const Vec3 at =
                shield_shadow(carrier->second.position, threat.position, object.radius, rank, body_, fits);
            Place place;
            if (!fits || !ground(at, place))
                break;
            CoverSpot spot;
            // An object's spots have the entity in their number, so 2 shields never share one.
            spot.id = std::uint64_t{1} << 62 | static_cast<std::uint64_t>(entity) << 24 |
                      static_cast<std::uint64_t>(&threat - threats.data()) << 8 | rank;
            spot.kind = CoverKind::low;
            spot.polygon = place.polygon;
            spot.position = spot.fire_from = place.position;
            spot.yaw = yaw_of(threat.position - place.position);
            spot.entity = entity;
            spot.distance = distance_2d(place.position, object.centre);
            spot.arc_left = spot.arc_right = std::atan2(object.radius, std::max(spot.distance, 1.0f)) * 180.0f / kPi;
            spots_[spot.id] = spot;
            out.push_back(spot);
        }
}

// Sound and aim.

bool WorldService::sound_path(const Vec3& from, const Vec3& to, SoundPath& out)
{
    Place start, end;
    if (!ground(from, start) || !ground(to, end))
        return false;
    // Smoke does not stop a sound, so the plain rays.
    if (start.polygon == end.polygon ||
        traces_.clear(raised(start.position, body_.standing_eye), raised(end.position, body_.standing_eye), Ray::sight))
    {
        ++queries_;
        out = {distance(from, to), from, true};
        return true;
    }
    auto known_way = heard_.find({start.polygon, end.polygon});
    if (known_way == heard_.end())
    {
        Work work(*this, "sound", kNoHandle);
        PathQuery query;
        PathGoal goal;
        goal.place = end;
        query.from = start;
        query.goals.push_back(goal);
        query.mover.speed = settings_.run_speed;
        query.mover.traverses = ~std::uint32_t{0}; // a sound needs no legs
        query.mover.traverse_seconds = settings_.traverse_seconds;
        query.barrier = [this](const Vec3& a, const Vec3& b) {
            float seconds = 0;
            for (const auto& [id, passage] : closed_)
                if (crosses(a, b, passage.threshold, body_.height))
                    seconds += settings_.doors.sound_length / settings_.run_speed;
            return seconds;
        };
        query.more = work.until(1);
        const Path path = find_path(nav_, query);
        work.ran_out(path.open);
        if (path.open && !path.found)
            return false;
        Heard heard;
        heard.found = path.found;
        heard.points = path.points;
        heard.extra = std::max(path.cost - path.seconds, 0.0f) * settings_.run_speed;
        known_way = heard_.insert_or_assign({start.polygon, end.polygon}, std::move(heard)).first;
    }
    if (!known_way->second.found || known_way->second.points.size() < 2)
        return false;
    std::vector<Vec3> points = known_way->second.points;
    points.front() = start.position;
    points.back() = end.position;
    out.length = polyline_length(points) + known_way->second.extra;
    out.heard_from = points.size() > 2 ? raised(points[points.size() - 2], to.z - end.position.z) : from;
    out.direct = false;
    return true;
}

std::vector<Wall> WorldService::sound_walls(const Vec3& from, const Vec3& to)
{
    ++queries_;
    // Steps are made at the feet, where every doorstep would count as a wall.
    const auto lifted = [this](Vec3 point) {
        Place under;
        if (ground(point, under))
            point.z = std::max(point.z, under.position.z + body_.standing_eye);
        return point;
    };
    return walls_between(traces_, lifted(from), lifted(to));
}

bool WorldService::visible_part(const Vec3& eye, const Vec3& feet, Stance stance, Vec3& out, double& share)
{
    ++queries_;
    float seen = 0;
    if (!tracer_.visible_part(eye, feet, stance, out, seen))
        return false;
    share = seen;
    return true;
}

// The whole map, in spare time, and the file it is kept in.

void WorldService::set_level(const std::string& name)
{
    level_ = name;
}

std::string WorldService::made_sidecar_name() const
{
    return level_.empty() ? std::string{} : settings_.survey.folder + "/" + level_ + ".spatial";
}

bool WorldService::surveyed() const
{
    return surveyed_;
}

void WorldService::survey_again()
{
    surveyed_ = surveying_ = false;
    saved_ = -1;
}

void WorldService::look_after_survey()
{
    if (!settings_.survey.enabled || !ports_.add_idle_job || !ports_.write_file || !ports_.background ||
        level_.empty() || saving_ || surveying_)
        return;
    if (surveyed_)
    {
        // Lines of sight are learned while soldiers fight.
        if (visibility_.size() > saved_sights_)
            save_sidecar();
        return;
    }
    surveying_ = true;
    survey_left_.clear();
    nav_.around({}, std::numeric_limits<float>::infinity(), survey_left_);
    // For everybody who will ever fight here, so for nobody in particular.
    ports_.add_idle_job([this, run = run_] { return run != run_ || survey_step(); }, Item{});
}

// 1 polygon per step. The rays are the game's, so this part stays on the game's own thread.
bool WorldService::survey_step()
{
    if (!surveying_)
        return true;
    if (!survey_left_.empty())
    {
        const NavPolygon* const polygon = nav_.polygon(survey_left_.back());
        if (polygon && !known(*polygon).has_spots)
            spots_of(*polygon);
        else if (polygon && !known(*polygon).has_thresholds)
            thresholds_of(*polygon);
        else
            survey_left_.pop_back();
        return false;
    }
    surveying_ = false;
    surveyed_ = true;
    Event event;
    event.kind = "world.survey_done";
    event.set("spots", static_cast<double>(known_spots()));
    publish(std::move(event));
    save_sidecar();
    return true;
}

void WorldService::save_sidecar()
{
    // A file somebody shipped stays the one that counts.
    if (saving_ || !ports_.background || !ports_.write_file || level_.empty() ||
        (!sidecar_.empty() && sidecar_ != made_sidecar_name()) ||
        !due(saved_, now_, settings_.survey.write_seconds))
        return;
    saving_ = true;
    saved_ = now_;
    saved_sights_ = visibility_.size();
    const auto file = std::make_shared<const Sidecar>(make_sidecar());
    ports_.background([this, run = run_, file, name = made_sidecar_name(),
                       write = ports_.write_file]() -> std::function<void()> {
        const std::string bytes = write_sidecar(*file);
        std::string error;
        const bool written = write(name, bytes, error);
        return [this, run, name, written, error, size = bytes.size()] {
            if (run != run_ || stopped_)
                return;
            saving_ = false;
            Event event;
            event.kind = written ? "world.sidecar_written" : "world.sidecar_failed";
            event.set("file", name);
            if (written)
                event.set("bytes", static_cast<double>(size));
            else
                event.set("reason", error);
            publish(std::move(event));
        };
    });
}

std::uint32_t WorldService::mesh_crc() const
{
    std::vector<PolyKey> keys;
    nav_.around({}, std::numeric_limits<float>::infinity(), keys);
    std::vector<std::pair<PolyKey, PolyKey>> order;
    for (const PolyKey key : keys)
        order.emplace_back(ports_.unsalted ? ports_.unsalted(key) : key, key);
    std::sort(order.begin(), order.end());
    std::string bytes;
    const auto add = [&](const auto& value) {
        bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    for (const auto& [plain, key] : order)
        if (const NavPolygon* const polygon = nav_.polygon(key))
        {
            add(plain);
            for (const Vec3& corner : polygon->outline)
            {
                add(corner.x);
                add(corner.y);
                add(corner.z);
            }
        }
    return crc32(bytes);
}

void WorldService::tune(const WorldSettings& settings)
{
    settings_ = settings;
}

void WorldService::forget_level()
{
    ++run_;
    thinkers_.clear();
    circles_.clear();
    sights_.clear();
    door_looks_.clear();
    drop_searches(kNoHandle);
    kept_answers_.clear();
    noted_claims_.clear();
    corridor_claims_.clear();
    cover_claims_.clear();
    aim_claims_.clear();
    repairs_.clear();
    closed_.clear();
    was_closed_.clear();
    leaning_.clear();
    moving_.clear();
    shields_.clear();
    mirrored_.clear();
    heard_.clear();
    survey_left_.clear();
    level_.clear();
    saved_ = -1;
    saved_sights_ = 0;
    surveying_ = surveyed_ = saving_ = false;
}
} // namespace npci
