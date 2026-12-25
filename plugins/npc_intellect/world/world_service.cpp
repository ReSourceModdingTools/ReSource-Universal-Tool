#include "world_service.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <set>

namespace npci
{
using namespace spatial;

namespace
{
constexpr std::uint64_t kFromFile = std::uint64_t{1} << 63;

std::uint64_t mix(std::uint64_t hash, std::uint64_t value)
{
    return (hash ^ value) * 1099511628211ull;
}

std::uint64_t mix(std::uint64_t hash, const Vec3& point)
{
    for (const float part : {point.x, point.y, point.z})
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &part, sizeof(bits));
        hash = mix(hash, bits);
    }
    return hash;
}

std::uint64_t shape_of(const NavPolygon& polygon)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const NavEdge& edge : polygon.edges)
        if (!edge.ride) // a line is no part of the ground
            hash = mix(mix(mix(mix(hash, edge.to), edge.traverse), edge.a), edge.b);
    return mix(hash, polygon.centre);
}

// 0 as until is without end.
bool overlap(double from_a, double until_a, double from_b, double until_b)
{
    return from_a <= until_b && from_b <= until_a;
}

float half_length(const Vec3& a, const Vec3& b)
{
    return distance(a, b) * 0.5f;
}

// The area is ground, so how high above it the danger hangs does not count.
bool lands_on(const Zone& zone, const Vec3& centre, float radius)
{
    return zone_reach(zone, {centre.x, centre.y, zone.centre.z}) <= radius;
}
} // namespace

const char* name_of(AreaState state)
{
    switch (state)
    {
    case AreaState::waiting:
        return "waiting";
    case AreaState::working:
        return "working";
    case AreaState::ready:
        break;
    }
    return "ready";
}

WorldService::Rays::Rays(TraceSource& traces, const DangerMap& danger, const double& now)
    : traces_(traces), danger_(danger), now_(now)
{
}

Hit WorldService::Rays::line(const Vec3& from, const Vec3& to, Ray kind, Handle ignore)
{
    if ((kind == Ray::sight && danger_.blocks_sight(from, to, now_)) ||
        (kind == Ray::shot && danger_.blocks_shots(from, to, now_)))
    {
        Hit hit;
        hit.hit = true;
        hit.fraction = 0;
        hit.position = from;
        return hit;
    }
    return traces_.line(from, to, kind, ignore);
}

Hit WorldService::Rays::hull(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, Ray kind,
                             Handle ignore)
{
    return traces_.hull(from, to, mins, maxs, kind, ignore);
}

WorldService::Work::Work(WorldService& service, const char* what, Handle who)
    : service_(service), key_(what, who), start_(service.clock()), seconds_(service.settings_.query_seconds)
{
    ++service_.queries_;
    const auto found = service_.patience_.find(key_);
    if (found != service_.patience_.end())
        seconds_ *= found->second;
}

WorldService::Work::~Work()
{
    service_.last_open_ = open_;
    if (!open_)
    {
        service_.patience_.erase(key_);
        return;
    }
    double& times = service_.patience_[key_];
    times = std::max(times, 1.0) * service_.settings_.retry_growth;
}

More WorldService::Work::until(double share)
{
    if (seconds_ <= 0)
        return {};
    return [this, end = start_ + seconds_ * share] { return service_.clock() < end; };
}

void WorldService::Work::ran_out(bool open)
{
    open_ = open_ || open;
}

WorldService::WorldService(NavSource& nav, TraceSource& traces, WorldPorts ports)
    : nav_(nav), traces_(traces), ports_(std::move(ports)), rays_(traces, danger_, now_),
      tracer_(rays_, body_, settings_.exposure)
{
}

double WorldService::clock() const
{
    if (ports_.clock)
        return ports_.clock();
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void WorldService::publish(Event event) const
{
    event.time = now_;
    if (ports_.publish)
        ports_.publish(std::move(event));
}

bool WorldService::wanted(const char* kind) const
{
    return ports_.publish && ports_.wanted && ports_.wanted(kind);
}

void WorldService::configure(WorldSettings settings)
{
    settings_ = std::move(settings);
    body_ = settings_.body;
    tracer_.configure(body_, settings_.exposure);
    tracer_.clear();
    influence_.configure(settings_.layers);
    patience_.clear();
    forget_spots();
    forget_sights();
    changed("settings");
}

const WorldSettings& WorldService::settings() const
{
    return settings_;
}

void WorldService::changed(const char* cause)
{
    ++own_revision_;
    Event event;
    event.kind = "world.changed";
    event.set("cause", cause).set("version", static_cast<double>(revision()));
    publish(std::move(event));
}

void WorldService::begin(double now)
{
    now_ = now;
    tracer_.begin(now);
    if (nav_.ground_revision() != mesh_revision_)
    {
        mesh_revision_ = nav_.ground_revision();
        restart_areas();
        // New ground is worked out too. What is still known costs nothing.
        surveyed_ = surveying_ = false;
        saved_sights_ = 0;
        changed("mesh");
        check_corridors();
    }
    look_at_lines();
    std::vector<std::string> over;
    for (const Zone& zone : danger_.zones())
        if (zone.ends > 0 && zone.ends < now)
            over.push_back(zone.id);
    for (const std::string& id : over)
        remove_danger(id);
    for (auto it = marked_.begin(); it != marked_.end();)
    {
        if (it->second >= now)
        {
            ++it;
            continue;
        }
        Event event;
        event.kind = "world.cover_restored";
        event.set("spot", std::to_string(it->first));
        publish(std::move(event));
        it = marked_.erase(it);
    }
    if (ports_.position_of)
        for (auto it = objects_.begin(); it != objects_.end();)
        {
            Vec3 at;
            if (ports_.position_of(it->first, at))
            {
                it->second.centre = at;
                ++it;
                continue;
            }
            const Handle gone = it->first;
            ++it;
            remove_object(gone);
        }
    if (influenced_ < 0 || now < influenced_ || now - influenced_ >= settings_.influence_seconds)
    {
        influence_.update(nav_, now);
        feed_dangers();
        heard_.clear();
        influenced_ = now;
    }
    expire_claims();
    prune_opponents();
    end_late_searches();
    const auto old = [&](double asked) {
        return settings_.area_seconds > 0 && now - asked > settings_.area_seconds;
    };
    areas_.erase(std::remove_if(areas_.begin(), areas_.end(),
                                [&](const Area& area) { return area.state == AreaState::ready && old(area.asked); }),
                 areas_.end());
    terrains_.remove_if(
        [&](const Terrain& terrain) { return terrain.revision != nav_.revision() || old(terrain.asked); });
}

void WorldService::reset()
{
    now_ = 0;
    influenced_ = -1;
    mesh_revision_ = 0;
    danger_.clear();
    tracer_.clear();
    influence_.clear();
    areas_.clear();
    marked_.clear();
    objects_.clear();
    watches_.clear();
    watched_since_.clear();
    states_.clear();
    held_.clear();
    followed_.clear();
    patience_.clear();
    forget_level();
    forget_opponents();
    lines_.clear();
    lines_left_.clear();
    line_links_.clear();
    ++line_round_;
    lines_looked_ = -1;
    lines_mesh_ = 0;
    nav_.set_links({});
    sidecar_.clear();
    forget_spots();
    forget_sights();
    changed("level");
}

void WorldService::stop()
{
    stopped_ = true;
    areas_.clear();
    forget_level();
    forget_opponents();
}

void WorldService::removed(Handle who)
{
    release_cover(who);
    unfollow(who);
    drop_claims(who);
    let_go_of_shield(who);
    thinkers_.erase(who);
    const Circle alone = circle_of(who, kNoSquad);
    circles_.erase(alone);
    sights_.erase(alone);
    door_looks_.erase(alone);
    drop_searches(who);
    watches_.erase(who);
    watched_since_.erase(who);
    states_.erase(who);
    opponents_.forget(who);
    std::erase_if(looks_, [&](const auto& one) { return one.first.first == who || one.first.second == who; });
    std::erase_if(reports_, [&](const auto& one) {
        return std::get<0>(one.first) == who || std::get<1>(one.first) == who;
    });
    std::erase_if(noted_, [&](const auto& one) {
        return std::get<1>(one.first) == who || std::get<2>(one.first) == who;
    });
    for (auto it = patience_.begin(); it != patience_.end();)
        it = it->first.second == who ? patience_.erase(it) : std::next(it);
}

bool WorldService::set_body(const Body& body, std::string& error)
{
    for (const float size : {body.radius, body.height, body.step, body.crouched_height, body.crouched_eye,
                             body.standing_eye, body.muzzle, body.mesh_voxel})
        if (!std::isfinite(size) || size < 0)
        {
            error = "every size of a body is a number of 0 or more";
            return false;
        }
    if (body.radius <= 0 || body.height <= 0)
    {
        error = "a body has a radius and a height above 0";
        return false;
    }
    body_ = body;
    tracer_.configure(body_, settings_.exposure);
    tracer_.clear();
    forget_spots();
    forget_sights();
    changed("body");
    return true;
}

// Ziplines.

namespace
{
bool same_line(const spatial::Line& a, const spatial::Line& b, float move)
{
    if (a.id != b.id || a.forward != b.forward || a.backward != b.backward || a.speed_scale != b.speed_scale ||
        a.points.size() != b.points.size())
        return false;
    for (std::size_t i = 0; i < a.points.size(); ++i)
        if (distance(a.points[i], b.points[i]) > move)
            return false;
    return true;
}
} // namespace

void WorldService::look_at_lines()
{
    if (!ports_.lines || !ready())
        return;
    const bool moved = nav_.ground_revision() != lines_mesh_;
    if (!moved && lines_looked_ >= 0 && now_ >= lines_looked_ && now_ - lines_looked_ < settings_.line_look_seconds)
        return;
    lines_looked_ = now_;
    std::vector<spatial::Line> found = ports_.lines();
    std::sort(found.begin(), found.end(),
              [](const spatial::Line& a, const spatial::Line& b) { return a.id < b.id; });
    const bool same = std::equal(found.begin(), found.end(), lines_.begin(), lines_.end(),
                                 [&](const spatial::Line& a, const spatial::Line& b) {
                                     return same_line(a, b, settings_.line_move);
                                 });
    if (same && !moved)
        return;
    lines_mesh_ = nav_.ground_revision();
    lines_ = std::move(found);
    lines_left_ = lines_;
    line_links_.clear();
    const std::uint64_t round = ++line_round_;
    if (!ports_.add_job)
    {
        while (!line_step(round))
        {
        }
        return;
    }
    ports_.add_job(settings_.job_priority, [this, round] { return line_step(round); }, Item{});
}

// 1 line a step. The links of before stay until all are laid out.
bool WorldService::line_step(std::uint64_t round)
{
    if (stopped_ || round != line_round_)
        return true;
    if (!lines_left_.empty())
    {
        const spatial::Line line = std::move(lines_left_.back());
        lines_left_.pop_back();
        for (spatial::LineLink& link : spatial::links_of(line, nav_, traces_, body_, settings_.lines))
            line_links_.push_back(std::move(link));
        if (!lines_left_.empty())
            return false;
    }
    if (line_links_.empty() && nav_.links().empty())
        return true;
    nav_.set_links(std::exchange(line_links_, {}));
    changed("ziplines");
    return true;
}

std::vector<spatial::Ride> WorldService::ziplines() const
{
    std::vector<spatial::Ride> result;
    for (const auto& [from, links] : nav_.links())
        for (const NavEdge& edge : links)
            result.push_back(*edge.ride);
    return result;
}

bool WorldService::line_points(Handle line, std::vector<Vec3>& out) const
{
    return ports_.line_points && ports_.line_points(line, out);
}

// What is known about polygons.

WorldService::Known& WorldService::known(const NavPolygon& polygon)
{
    Known& entry = known_[polygon.key];
    const std::uint64_t mesh = nav_.revision();
    if (entry.shape != 0 && entry.revision == mesh)
        return entry;
    const std::uint64_t shape = shape_of(polygon);
    if (entry.shape != shape)
    {
        for (const CoverSpot& spot : entry.spots)
            spots_.erase(spot.id);
        entry = {};
        entry.shape = shape;
    }
    entry.revision = mesh;
    return entry;
}

const std::vector<CoverSpot>& WorldService::spots_of(const NavPolygon& polygon)
{
    Known& entry = known(polygon);
    if (!entry.has_spots)
    {
        // The plain rays: smoke is no wall, it is gone in a moment.
        derive_cover(nav_, traces_, polygon, body_, settings_.cover, entry.spots);
        entry.has_spots = true;
        for (const CoverSpot& spot : entry.spots)
            spots_[spot.id] = spot;
        note_leaning(entry.spots);
    }
    return entry.spots;
}

const std::vector<Threshold>& WorldService::thresholds_of(const NavPolygon& polygon)
{
    Known& entry = known(polygon);
    if (!entry.has_thresholds)
    {
        entry.thresholds = find_thresholds(nav_, traces_, polygon.centre, polygon.radius + settings_.clearing.widest,
                                           body_, settings_.clearing, {}, polygon.key);
        entry.has_thresholds = true;
    }
    return entry.thresholds;
}

bool WorldService::gather_spots(const std::vector<PolyKey>& polygons, const More& more, std::vector<CoverSpot>& out)
{
    bool whole = true;
    for (const PolyKey key : polygons)
    {
        const NavPolygon* const polygon = nav_.polygon(key);
        if (!polygon)
            continue;
        // What is known already is handed out even when the time is up.
        if (!known(*polygon).has_spots && !(whole && go_on(more)))
        {
            whole = false;
            continue;
        }
        const std::vector<CoverSpot>& spots = spots_of(*polygon);
        out.insert(out.end(), spots.begin(), spots.end());
    }
    return whole;
}

void WorldService::object_spots(const Vec3& centre, float radius, const std::vector<Threat>& threats,
                                Handle who, std::vector<CoverSpot>& out)
{
    for (const auto& [entity, object] : objects_)
    {
        if (object.carrier != kNoHandle)
        {
            if (object.carrier != who && same_team(object.carrier, who))
                shield_spots(entity, object, threats, who, out);
            continue;
        }
        if (distance_2d(object.centre, centre) > radius + object.radius)
            continue;
        for (const Threat& threat : threats)
        {
            CoverSpot spot;
            const float search = (object.radius + body_.radius) * 2;
            if (!cover_behind_object(nav_, rays_, object.centre, threat, search, body_, settings_.cover, spot) ||
                spot.entity != entity)
                continue;
            spots_[spot.id] = spot;
            out.push_back(spot);
        }
    }
}

void WorldService::drop_marked(std::vector<CoverSpot>& spots) const
{
    if (!marked_.empty())
        spots.erase(std::remove_if(spots.begin(), spots.end(),
                                   [&](const CoverSpot& spot) { return marked_.count(spot.id) != 0; }),
                    spots.end());
}

bool WorldService::find_thresholds_near(const Vec3& centre, float radius, const More& more,
                                        std::vector<Threshold>& out)
{
    std::vector<PolyKey> keys;
    nav_.around(centre, radius, keys);
    std::sort(keys.begin(), keys.end());
    bool whole = true;
    for (const PolyKey key : keys)
    {
        const NavPolygon* const polygon = nav_.polygon(key);
        if (!polygon)
            continue;
        if (!known(*polygon).has_thresholds && !(whole && go_on(more)))
        {
            whole = false;
            continue;
        }
        for (const Threshold& threshold : thresholds_of(*polygon))
            if (distance_2d(threshold.centre, centre) <= radius)
                merge_threshold(out, threshold, body_);
    }
    return whole;
}

std::size_t WorldService::known_spots() const
{
    return spots_.size();
}

void WorldService::forget_spots()
{
    known_.clear();
    spots_.clear();
    terrains_.clear();
    restart_areas();
    survey_again();
}

std::size_t WorldService::known_sights() const
{
    return visibility_.size();
}

void WorldService::forget_sights()
{
    visibility_.clear();
}

void WorldService::forget(const Vec3& centre, float radius)
{
    std::vector<PolyKey> keys;
    nav_.around(centre, radius, keys);
    for (const PolyKey key : keys)
    {
        const auto found = known_.find(key);
        if (found == known_.end())
            continue;
        for (const CoverSpot& spot : found->second.spots)
            spots_.erase(spot.id);
        known_.erase(found);
    }
    survey_again();
    visibility_.forget(nav_, centre, radius);
    tracer_.clear();
    terrains_.clear();
}

// Areas.

const std::deque<Area>& WorldService::areas() const
{
    return areas_;
}

void WorldService::clear_areas()
{
    areas_.clear();
}

void WorldService::queue(Area& area)
{
    area.state = AreaState::waiting;
    area.pending.clear();
    nav_.around(area.centre, area.radius, area.pending);
    const auto away = [&](PolyKey key) {
        const NavPolygon* const polygon = nav_.polygon(key);
        return polygon ? distance_2d(polygon->centre, area.centre) : std::numeric_limits<float>::max();
    };
    // Taken from the back, so the nearest ground is ready first.
    std::vector<std::pair<float, PolyKey>> order;
    for (const PolyKey key : area.pending)
        order.emplace_back(away(key), key);
    std::sort(order.rbegin(), order.rend());
    area.pending.clear();
    for (const auto& [far_off, key] : order)
        area.pending.push_back(key);
    area.total = area.pending.size();
    if (ports_.add_job)
        ports_.add_job(settings_.job_priority, [this, id = area.id] { return step(id); }, item_for(area));
}

// Whoever stands nearest needs this ground first. Where something is about to land, its cover is worth nothing
// after the landing.
Item WorldService::item_for(const Area& area) const
{
    Item item;
    float nearest = std::numeric_limits<float>::infinity();
    for (const auto& [who, thinker] : thinkers_)
        if (const float away = distance(thinker.position, area.centre); away < nearest)
        {
            nearest = away;
            item.about = about(circle_of(who, thinker.squad));
        }
    for (const Zone& zone : danger_.zones())
        if (zone.starts > now_ && (item.deadline <= 0 || zone.starts < item.deadline) &&
            lands_on(zone, area.centre, area.radius))
            item.deadline = zone.starts;
    return item;
}

bool WorldService::step(std::uint64_t id)
{
    if (stopped_)
        return true;
    const auto area = std::find_if(areas_.begin(), areas_.end(), [&](const Area& one) { return one.id == id; });
    // Let go in the meantime, or an earlier job of the same area finished it.
    if (area == areas_.end() || area->state == AreaState::ready)
        return true;
    area->state = AreaState::working;
    while (!area->pending.empty())
    {
        const NavPolygon* const polygon = nav_.polygon(area->pending.back());
        if (!polygon)
        {
            area->pending.pop_back();
            continue;
        }
        Known& entry = known(*polygon);
        if (!entry.has_spots)
        {
            spots_of(*polygon);
            return false;
        }
        if (!entry.has_thresholds)
        {
            thresholds_of(*polygon);
            return false;
        }
        area->pending.pop_back();
    }
    area->state = AreaState::ready;
    Event event;
    event.kind = "world.area_ready";
    event.at(area->centre)
        .set("area", static_cast<double>(area->id))
        .set("radius", area->radius)
        .set("polygons", static_cast<double>(area->total));
    publish(std::move(event));
    return true;
}

// What opponents do with cover. Everything here starts from a place somebody perceived.

void WorldService::watch_opponent(Handle viewer, SquadId squad, const Contact& contact, bool own)
{
    if (stopped_ || !ports_.add_job || viewer == kNoHandle || contact.who == kNoHandle || contact.last_seen < 0)
        return;
    const ReportKey key{viewer, contact.who, own};
    if (reports_.insert_or_assign(key, Report{squad, contact}).second)
        report_order_.push_back(key);
    // What he saw is worth the same a little later, so there is no time by which it has to be done.
    if (watching_.insert(viewer).second)
        ports_.add_job(settings_.watch_priority, [this, viewer] { return watch_step(viewer); }, Item{viewer});
}

bool WorldService::watch_step(Handle viewer)
{
    const auto next_of = [&] {
        return std::find_if(report_order_.begin(), report_order_.end(),
                            [&](const ReportKey& one) { return std::get<0>(one) == viewer; });
    };
    for (auto next = next_of(); !stopped_ && next != report_order_.end(); next = next_of())
    {
        const auto found = reports_.find(*next);
        const bool own = std::get<2>(*next);
        Vec3 at;
        if (found == reports_.end() || !ready() || !ports_.position_of || !ports_.position_of(viewer, at))
        {
            if (found != reports_.end())
                reports_.erase(found);
            report_order_.erase(next);
            continue;
        }
        std::vector<CoverSpot> spots;
        if (own)
        {
            std::vector<PolyKey> keys;
            nav_.around(found->second.contact.position, reach_of_use(settings_.cover, body_), keys);
            for (const PolyKey around : keys)
            {
                const NavPolygon* const polygon = nav_.polygon(around);
                if (!polygon)
                    continue;
                // Rays of 1 polygon are enough for 1 step.
                const bool worked_out = known(*polygon).has_spots;
                const std::vector<CoverSpot>& here = spots_of(*polygon);
                if (!worked_out)
                    return false;
                spots.insert(spots.end(), here.begin(), here.end());
            }
        }
        const Report report = std::move(found->second);
        reports_.erase(found);
        report_order_.erase(next);
        look_at(viewer, at, report.contact);
        if (own)
            for (const CoverNews& news : opponents_.note(settings_.opponents, settings_.cover, body_, viewer, at,
                                                         report.contact, spots, now_))
                tell(viewer, report.squad, report.contact, news);
        if (next_of() != report_order_.end())
            return false;
    }
    watching_.erase(viewer);
    return true;
}

void WorldService::look_at(Handle viewer, const Vec3& from, const Contact& contact)
{
    const OpponentWatch::Pair pair{viewer, contact.who};
    const auto found = looks_.find(pair);
    if (found != looks_.end() && contact.last_seen < found->second.seen)
        return; // an older sighting, from the other source
    if (!contact.visible)
    {
        // Nobody knows how much of him shows where he comes out next.
        if (found == looks_.end())
            return;
        looks_.erase(found);
        hand_look(viewer, contact.who, OpponentLook{}.exposed);
        return;
    }
    if (found != looks_.end() && contact.last_seen == found->second.seen)
        return;
    const double exposed = tracer_.shown(from, contact.position);
    looks_[pair] = {exposed, contact.last_seen};
    hand_look(viewer, contact.who, exposed);
}

void WorldService::hand_look(Handle viewer, Handle who, double exposed) const
{
    if (ports_.look)
        ports_.look(viewer, who, exposed);
}

void WorldService::tell(Handle viewer, SquadId squad, const Contact& contact, const CoverNews& news)
{
    const CoverSpot& spot = news.use.spot;
    Event event;
    Observation seen;
    // One stay is one thing the player did, however many of the squad see it.
    const GroupKey group{squad, squad == kNoSquad ? viewer : kNoHandle, contact.who};
    switch (news.change)
    {
    case CoverChange::held:
    {
        event.kind = "world.opponent_cover";
        const auto noted = noted_.find(group);
        if (noted == noted_.end() ||
            distance(noted->second.position, spot.position) > reach_of_use(settings_.cover, body_))
            seen.what = spot.hidden_stance() == Stance::crouched ? "cover_low" : "cover_high";
        noted_[group] = {spot.position, now_};
        break;
    }
    case CoverChange::peeked:
        event.kind = "world.opponent_peek";
        event.set("side", name_of(news.use.peek));
        seen.what = news.use.peek == PeekSide::left ? "peek_left" : "peek_right";
        break;
    case CoverChange::uncovered:
        event.kind = "world.opponent_uncovered";
        break;
    case CoverChange::left:
        event.kind = "world.opponent_left";
        noted_.erase(group);
        break;
    }
    event.source = viewer;
    event.subject = contact.who;
    event.squad = squad;
    event.at(contact.position).set("spot", std::to_string(spot.id)).set("cover", name_of(spot.kind));
    publish(std::move(event));
    if (seen.what.empty() || !ports_.observed)
        return;
    seen.observer = viewer;
    seen.squad = squad;
    seen.player = contact.who;
    seen.time = now_;
    seen.by = news.seen ? KnownBy::seen : KnownBy::inferred;
    seen.position = contact.position;
    seen.error_radius = contact.error_radius;
    seen.confidence = contact.confidence;
    ports_.observed(seen);
}

void WorldService::prune_opponents()
{
    const auto old = [&](double seen) { return now_ < seen || now_ - seen > settings_.opponents.forget_seconds; };
    opponents_.prune(settings_.opponents, now_);
    // A stay goes on for as long as anybody of the group still follows it.
    for (const auto& [pair, use] : opponents_.uses())
        for (auto& [group, noted] : noted_)
            if (std::get<2>(group) == pair.second &&
                distance(noted.position, use.spot.position) <= reach_of_use(settings_.cover, body_))
                noted.time = std::max(noted.time, use.seen);
    std::erase_if(noted_, [&](const auto& one) { return old(one.second.time); });
    for (auto it = looks_.begin(); it != looks_.end();)
    {
        if (!old(it->second.seen))
        {
            ++it;
            continue;
        }
        const OpponentWatch::Pair pair = it->first;
        it = looks_.erase(it);
        hand_look(pair.first, pair.second, OpponentLook{}.exposed);
    }
}

void WorldService::forget_opponents()
{
    opponents_.clear();
    looks_.clear();
    reports_.clear();
    report_order_.clear();
    noted_.clear();
    watching_.clear(); // a job that is still queued finds nothing and ends
}

const std::map<OpponentWatch::Pair, OpponentLook>& WorldService::looks() const
{
    return looks_;
}

void WorldService::set_looks(Handle viewer, const std::vector<std::pair<Handle, double>>& looks)
{
    std::vector<Handle> before;
    for (const auto& [pair, look] : looks_)
        if (pair.first == viewer)
            before.push_back(pair.second);
    for (const Handle who : before)
    {
        looks_.erase({viewer, who});
        hand_look(viewer, who, OpponentLook{}.exposed);
    }
    for (const auto& [who, exposed] : looks)
    {
        looks_[{viewer, who}] = {exposed, now_};
        hand_look(viewer, who, exposed);
    }
}

const OpponentWatch& WorldService::opponents() const
{
    return opponents_;
}

void WorldService::set_opponents(Handle viewer, const std::vector<std::pair<Handle, CoverUse>>& uses)
{
    opponents_.drop_viewer(viewer);
    for (const auto& [who, use] : uses)
        opponents_.set({viewer, who}, use);
}

void WorldService::set_opponent_settings(const OpponentSettings& settings)
{
    settings_.opponents = settings;
}

void WorldService::restart_areas()
{
    for (Area& area : areas_)
    {
        // A new number ends the old job, so an area never has 2.
        area.id = next_area_++;
        queue(area);
    }
}

void WorldService::prepare(const Vec3& centre, float radius)
{
    if (!ready() || stopped_)
        return;
    const float wide = radius > 0 ? radius : settings_.prepare_radius;
    for (Area& area : areas_)
        if (distance_2d(area.centre, centre) + wide <= area.radius + body_.radius)
        {
            area.asked = now_;
            return;
        }
    Area area;
    area.id = next_area_++;
    area.centre = centre;
    area.radius = wide;
    area.asked = now_;
    areas_.push_back(std::move(area));
    queue(areas_.back());
    Event event;
    event.kind = "world.area_started";
    event.at(centre)
        .set("area", static_cast<double>(areas_.back().id))
        .set("radius", wide)
        .set("polygons", static_cast<double>(areas_.back().total));
    publish(std::move(event));
}

void WorldService::regenerate(const Vec3& centre, float radius)
{
    if (!ready())
        return;
    const float wide = radius > 0 ? radius : settings_.prepare_radius;
    forget(centre, wide);
    areas_.erase(std::remove_if(areas_.begin(), areas_.end(),
                                [&](const Area& area) {
                                    return distance_2d(area.centre, centre) + area.radius <= wide + body_.radius;
                                }),
                 areas_.end());
    // Areas that only touch it have a hole now.
    for (Area& area : areas_)
        if (distance_2d(area.centre, centre) < area.radius + wide)
        {
            area.id = next_area_++;
            queue(area);
        }
    prepare(centre, wide);
    changed("regenerated");
}

// The file.

std::uint32_t WorldService::rules_crc() const
{
    std::uint32_t crc = 0;
    const auto add = [&](float value) {
        crc = crc32(std::string_view(reinterpret_cast<const char*>(&value), sizeof(value)), crc);
    };
    // Raised whenever the same numbers give other spots.
    constexpr float kDerivation = 2;
    for (const float value :
         {kDerivation, body_.radius, body_.height, body_.step, body_.crouched_height, body_.crouched_eye, body_.standing_eye,
          body_.muzzle, body_.mesh_voxel, settings_.cover.pitch, settings_.cover.reach, settings_.cover.step_out,
          settings_.cover.open_beyond, settings_.cover.window_half, settings_.cover.bend, settings_.cover.crest_drop,
          settings_.cover.corner_slack})
        add(value);
    return crc;
}

bool WorldService::load_sidecar(const std::string& name, std::string& error)
{
    if (name.empty())
    {
        if (!sidecar_.empty())
        {
            sidecar_.clear();
            forget_spots();
            forget_sights();
            Event event;
            event.kind = "world.sidecar_dropped";
            publish(std::move(event));
            changed("sidecar");
        }
        return true;
    }
    std::string bytes;
    if (!ports_.read_file)
    {
        error = "files cannot be read here";
        return false;
    }
    if (!ports_.read_file(name, bytes, error))
        return false;
    Sidecar file;
    if (!read_sidecar(bytes, file, error))
        return false;
    if (!ready())
    {
        error = "no navigation mesh is loaded";
        return false;
    }
    if (file.header.rules_crc != rules_crc())
    {
        error = "the file was made with other body or cover settings, the ground is worked out in the game instead";
        return false;
    }
    const auto salted = [&](PolyKey key) { return ports_.salted ? ports_.salted(key) : key; };
    std::map<PolyKey, std::vector<CoverSpot>> by_polygon;
    for (CoverSpot& spot : file.covers)
    {
        spot.polygon = salted(spot.polygon);
        by_polygon[spot.polygon].push_back(spot);
    }
    std::size_t used = 0;
    for (auto& [key, spots] : by_polygon)
    {
        const NavPolygon* const polygon = nav_.polygon(key);
        // Made from another mesh: the numbers fit, the ground does not. Such polygons are worked out here.
        if (!polygon || std::any_of(spots.begin(), spots.end(), [&](const CoverSpot& spot) {
                return distance(closest_on_polygon(spot.position, *polygon), spot.position) >
                       body_.radius + body_.mesh_voxel;
            }))
            continue;
        Known& entry = known(*polygon);
        for (const CoverSpot& spot : entry.spots)
            spots_.erase(spot.id);
        for (std::size_t i = 0; i < spots.size(); ++i)
        {
            spots[i].id = kFromFile | static_cast<std::uint64_t>(key) << 16 | i;
            spots_[spots[i].id] = spots[i];
        }
        used += spots.size();
        entry.spots = std::move(spots);
        entry.has_spots = true;
    }
    if (used == 0 && !file.covers.empty())
    {
        error = "the file was made for another navigation mesh";
        return false;
    }
    const bool same_mesh = file.header.mesh_crc != 0 && file.header.mesh_crc == mesh_crc();
    // A file that does not tell its mesh is believed when all its spots fit the ground.
    if (same_mesh || (file.header.mesh_crc == 0 && used == file.covers.size()))
        for (const SightRecord& sight : file.sights)
            visibility_.put(salted(sight.a), salted(sight.b), static_cast<Sight>(sight.sight));
    if (same_mesh && (file.header.flags & kSidecarComplete) != 0)
    {
        // Ground without an entry has no cover and no doorway, so nothing is left to work out.
        std::vector<PolyKey> all;
        nav_.around({}, std::numeric_limits<float>::infinity(), all);
        for (const PolyKey key : all)
            if (const NavPolygon* const polygon = nav_.polygon(key))
            {
                Known& entry = known(*polygon);
                entry.has_spots = entry.has_thresholds = true;
                entry.thresholds.clear();
            }
        for (Threshold& threshold : file.thresholds)
        {
            threshold.polygon = salted(threshold.polygon);
            if (const NavPolygon* const polygon = nav_.polygon(threshold.polygon))
                known(*polygon).thresholds.push_back(threshold);
        }
        surveyed_ = true;
        saved_ = now_;
        saved_sights_ = visibility_.size();
    }
    sidecar_ = name;
    Event event;
    event.kind = "world.sidecar_loaded";
    event.set("file", name)
        .set("spots", static_cast<double>(used))
        .set("refused", static_cast<double>(file.covers.size() - used));
    publish(std::move(event));
    changed("sidecar");
    return true;
}

const std::string& WorldService::sidecar_name() const
{
    return sidecar_;
}

Sidecar WorldService::make_sidecar() const
{
    Sidecar file;
    file.header.rules_crc = rules_crc();
    file.header.mesh_crc = mesh_crc();
    file.header.flags = (surveyed_ ? kSidecarComplete : kSidecarPartial) | kSidecarMadeAtRunTime;
    // The numbers in a file have no salt: that is another one the next time the mesh is loaded.
    const auto unsalted = [&](PolyKey key) { return ports_.unsalted ? ports_.unsalted(key) : key; };
    std::map<PolyKey, const Known*> order;
    for (const auto& [key, entry] : known_)
        order[key] = &entry;
    for (const auto& [key, entry] : order)
    {
        file.covers.insert(file.covers.end(), entry->spots.begin(), entry->spots.end());
        for (const Threshold& threshold : entry->thresholds)
            merge_threshold(file.thresholds, threshold, body_);
    }
    for (CoverSpot& spot : file.covers)
        spot.polygon = unsalted(spot.polygon);
    for (Threshold& threshold : file.thresholds)
        threshold.polygon = unsalted(threshold.polygon);
    for (const VisibilityMap::Row& row : visibility_.rows())
    {
        const NavPolygon* const a = nav_.polygon(row.a);
        const NavPolygon* const b = nav_.polygon(row.b);
        // What a door hid or let through is only true for the moment.
        if (!a || !b || std::any_of(was_closed_.begin(), was_closed_.end(), [&](const auto& one) {
                float at = 0;
                return segments_cross(a->centre, b->centre, one.second.a, one.second.b, at);
            }))
            continue;
        file.sights.push_back({unsalted(row.a), unsalted(row.b), static_cast<std::uint32_t>(row.sight)});
    }
    return file;
}

// State for script.

const std::map<std::uint64_t, double>& WorldService::compromised() const
{
    return marked_;
}

void WorldService::clear_compromised()
{
    while (!marked_.empty())
        mark_compromised(marked_.begin()->first, 0);
}

const std::map<Handle, CoverObject>& WorldService::objects() const
{
    return objects_;
}

void WorldService::clear_objects()
{
    while (!objects_.empty())
        remove_object(objects_.begin()->first);
}

void WorldService::clear_dangers()
{
    while (!danger_.zones().empty())
    {
        const std::string id = danger_.zones().back().id;
        remove_danger(id);
    }
}

InfluenceMap& WorldService::layers()
{
    return influence_;
}

const NavSource& WorldService::nav() const
{
    return nav_;
}

double WorldService::now() const
{
    return now_;
}

std::uint64_t WorldService::rays() const
{
    return rays_base_ + tracer_.rays() - rays_from_;
}

void WorldService::set_rays(std::uint64_t count)
{
    rays_base_ = count;
    rays_from_ = tracer_.rays();
}

std::uint64_t WorldService::queries() const
{
    return queries_;
}

void WorldService::set_queries(std::uint64_t count)
{
    queries_ = count;
}

std::uint64_t WorldService::claims() const
{
    return next_claim_;
}

bool WorldService::set_claims(std::uint64_t count)
{
    if (count < next_claim_)
        return false;
    next_claim_ = count;
    return true;
}

bool WorldService::raise_revision(std::uint64_t to)
{
    const std::uint64_t is = revision();
    if (to <= is)
        return false;
    own_revision_ += to - is - 1;
    changed("script");
    return true;
}

bool WorldService::held_cover(Handle who, CoverSpot& out) const
{
    const auto found = held_.find(who);
    if (found == held_.end())
        return false;
    out = found->second;
    return true;
}

bool WorldService::followed(Handle who, Leg& out) const
{
    const auto found = followed_.find(who);
    if (found == followed_.end())
        return false;
    out = found->second;
    return true;
}

CoverState WorldService::cover_state(Handle who) const
{
    const auto found = states_.find(who);
    return found == states_.end() ? CoverState::good : found->second;
}

const std::string& WorldService::refusal() const
{
    return refusal_;
}

const WorldPorts& WorldService::ports() const
{
    return ports_;
}

// Queries.

bool WorldService::ready() const
{
    return body_.radius > 0 && (!ports_.loaded || ports_.loaded());
}

bool WorldService::last_open() const
{
    return last_open_;
}

const Body& WorldService::body() const
{
    return body_;
}

float WorldService::run_speed() const
{
    return settings_.run_speed;
}

std::uint64_t WorldService::revision() const
{
    return nav_.revision() + danger_.revision() + own_revision_;
}

Mover WorldService::mover_of(const Walker& walker) const
{
    Mover mover;
    mover.speed = walker.speed > 0 ? walker.speed : settings_.run_speed;
    mover.traverse_seconds = settings_.traverse_seconds;
    const std::uint32_t own = ports_.traverses && walker.who != kNoHandle ? ports_.traverses(walker.who) : 0;
    mover.traverses = own != 0 ? own : settings_.traverse_mask;
    mover.rides = std::max(walker.rides, 0.0f);
    mover.ride_speed = nav_.fastest();
    return mover;
}

bool WorldService::ground(const Vec3& point, Place& out) const
{
    return ready() && locate(nav_, point, settings_.ground_reach, settings_.ground_height, out);
}

bool WorldService::walk_clear(const Vec3& from, const Vec3& to) const
{
    Place start;
    return ground(from, start) && !walk(nav_, start, to).blocked;
}

float WorldService::travel_seconds(const Walker& walker, const Vec3& to)
{
    Work work(*this, "travel", walker.who);
    PathQuery query;
    PathGoal goal;
    if (!ground(walker.position, query.from) || !ground(to, goal.place))
        return -1;
    query.goals.push_back(goal);
    query.mover = mover_of(walker);
    query.more = work.until(1);
    const Path path = find_path(nav_, query);
    work.ran_out(path.open);
    return path.found ? path.seconds : -1.0f;
}

CoverAnswer WorldService::cover(const Walker& walker, const CoverQuery& asked, std::size_t wanted_count)
{
    Work work(*this, "cover", walker.who);
    CoverAnswer answer;
    Place start;
    if (!ground(walker.position, start))
        return answer;
    CoverQuery query = asked;
    query.who = walker.who;
    query.from = walker.position;
    if (query.radius <= 0)
        query.radius = settings_.prepare_radius;
    const Mover mover = mover_of(walker);
    const float limit =
        query.max_seconds > 0
            ? query.max_seconds
            : std::max(settings_.travel_seconds, (distance(start.position, query.centre) + query.radius) / mover.speed);
    bool open = false;
    const Flood travel = flood(nav_, start, mover, limit, work.until(settings_.shares.cover_flood), open);
    std::vector<std::pair<float, PolyKey>> order;
    for (const auto& [key, reached] : travel)
        if (const NavPolygon* const polygon = nav_.polygon(key);
            polygon && distance_2d(polygon->centre, query.centre) <= query.radius + polygon->radius)
            order.emplace_back(reached.seconds, key);
    std::sort(order.begin(), order.end());
    std::vector<PolyKey> keys;
    for (const auto& [seconds, key] : order)
        keys.push_back(key);
    std::vector<CoverSpot> spots;
    open = !gather_spots(keys, work.until(settings_.shares.cover_gather), spots) || open;
    if (open)
        prepare(query.centre, query.radius);
    object_spots(query.centre, query.radius, query.threats, walker.who, spots);
    drop_marked(spots);
    spots.erase(std::remove_if(spots.begin(), spots.end(),
                               [&](const CoverSpot& spot) {
                                   return distance_2d(spot.position, query.centre) > query.radius;
                               }),
                spots.end());
    lay_on(query);
    answer = choose_cover(spots, travel, mover, tracer_, body_, query, settings_.cover_weights,
                          settings_.cover_switch_margin, wanted_count, work.until(1));
    answer.open = answer.open || open;
    work.ran_out(answer.open);
    if (wanted("world.cover_chosen"))
    {
        Event event;
        event.kind = "world.cover_chosen";
        event.source = walker.who;
        event.set("tested", static_cast<double>(answer.tested)).set("open", answer.open ? 1.0 : 0.0);
        if (!answer.best.empty())
        {
            const CoverChoice& best = answer.best.front();
            event.subject = best.target;
            event.at(best.spot.position)
                .set("score", best.score)
                .set("seconds", best.seconds)
                .set("spot", std::to_string(best.spot.id))
                .set("cover", name_of(best.spot.kind));
        }
        publish(std::move(event));
    }
    return answer;
}

bool WorldService::cover_spot(std::uint64_t id, CoverSpot& out) const
{
    const auto found = spots_.find(id);
    if (found == spots_.end())
        return false;
    out = found->second;
    return true;
}

CoverState WorldService::test_cover(Handle who, const CoverSpot& spot, const std::vector<Threat>& threats, Handle& by)
{
    by = kNoHandle;
    CoverState state = CoverState::good;
    Vec3 at;
    if (!nav_.polygon(spot.polygon))
        state = CoverState::gone;
    else if (spot.entity != kNoHandle && ports_.position_of && !ports_.position_of(spot.entity, at))
        state = CoverState::gone;
    else if (const auto object = objects_.find(spot.entity);
             spot.entity != kNoHandle && ports_.position_of && object != objects_.end() &&
             distance(at, object->second.centre) > body_.radius)
        state = CoverState::gone; // it moved away from him
    else if (marked_.count(spot.id))
        state = CoverState::exposed;
    else
    {
        spatial::CoverWatch& watch = watches_[who];
        // It remembers a threat that stands still, but a door or a prop in between may have moved.
        if (double& since = watched_since_.try_emplace(who, now_).first->second;
            now_ < since || now_ - since >= settings_.cover_retest_seconds)
        {
            watch.reset();
            since = now_;
        }
        state = watch.test(spot, threats, tracer_, body_, by);
    }
    const CoverState before = cover_state(who);
    states_[who] = state;
    if (state != before)
    {
        Event event;
        event.kind = "world.cover_state";
        event.source = who;
        event.subject = by;
        event.at(spot.position).set("state", name_of(state)).set("before", name_of(before));
        event.set("spot", std::to_string(spot.id));
        publish(std::move(event));
    }
    return state;
}

void WorldService::mark_compromised(std::uint64_t spot, float seconds)
{
    Event event;
    event.set("spot", std::to_string(spot));
    CoverSpot known_spot;
    if (cover_spot(spot, known_spot))
        event.at(known_spot.position);
    if (seconds <= 0)
    {
        if (marked_.erase(spot) == 0)
            return;
        event.kind = "world.cover_restored";
    }
    else
    {
        marked_[spot] = now_ + seconds;
        event.kind = "world.cover_compromised";
        event.set("seconds", seconds);
    }
    publish(std::move(event));
}

Exposure WorldService::exposure(const Vec3& feet, Stance stance, const std::vector<Threat>& threats)
{
    ++queries_;
    return tracer_.at(feet, stance, threats);
}

bool WorldService::sees(const Vec3& eye, const Vec3& target)
{
    ++queries_;
    return tracer_.clear_line(eye, target, Ray::sight);
}

bool WorldService::can_hit(const Vec3& muzzle, const Vec3& target)
{
    ++queries_;
    return tracer_.clear_line(muzzle, target, Ray::shot);
}

bool WorldService::level_clear(const Vec3& from, const Vec3& to, Vec3& stop)
{
    ++queries_;
    const spatial::Hit hit = traces_.line(from, to, Ray::ground);
    if (hit.hit)
        stop = hit.position;
    return !hit.hit;
}

Sight WorldService::visibility(const Vec3& a, const Vec3& b)
{
    ++queries_;
    Place from, to;
    if (!ground(a, from) || !ground(b, to))
        return Sight::unknown;
    return visibility_.look(nav_, traces_, body_, from.polygon, to.polygon);
}

std::vector<Reveal> WorldService::reveals(const std::vector<Vec3>& way, const std::vector<Vec3>& points)
{
    Work work(*this, "reveals", kNoHandle);
    bool open = false;
    const More more = work.until(1);
    std::vector<Reveal> result = spatial::reveals(tracer_, way, points, body_, [&] {
        open = open || !go_on(more);
        return !open;
    });
    work.ran_out(open);
    return result;
}

// Ways.

std::vector<CoverSpot> WorldService::way_spots(const Place& from, const std::vector<PathGoal>& goals,
                                               const Mover& mover, const std::vector<Threat>& threats, Handle who,
                                               Work& work)
{
    PathQuery plain;
    plain.from = from;
    plain.goals = goals;
    plain.mover = mover;
    plain.more = work.until(settings_.shares.way_path);
    // The straight way and its neighbours first. The rest of the ground between gives what is known already.
    const std::vector<PolyKey> first = beside_way(nav_, find_path(nav_, plain));
    std::vector<CoverSpot> spots;
    if (!gather_spots(first, work.until(settings_.shares.way_gather), spots))
        prepare(from.position, 0);
    spots_between(from, goals, threats, who, {first.begin(), first.end()}, spots);
    return spots;
}

std::vector<PolyKey> WorldService::beside_way(const NavSource& nav, const Path& path)
{
    std::vector<PolyKey> first;
    std::set<PolyKey> taken;
    const auto take = [&](PolyKey key) {
        if (key != kNoPolygon && taken.insert(key).second)
            first.push_back(key);
    };
    for (const PathStep& step_on : path.corridor)
        take(step_on.polygon);
    for (const PathStep& step_on : path.corridor)
        if (const NavPolygon* const polygon = nav.polygon(step_on.polygon))
            for (const NavEdge& edge : polygon->edges)
                take(edge.to);
    return first;
}

void WorldService::spots_between(const Place& from, const std::vector<PathGoal>& goals,
                                 const std::vector<Threat>& threats, Handle who, std::set<PolyKey> taken,
                                 std::vector<CoverSpot>& spots)
{
    for (const PathGoal& goal : goals)
    {
        std::vector<PolyKey> between;
        nav_.around(lerp(from.position, goal.place.position, 0.5f),
                    half_length(from.position, goal.place.position) + settings_.routes.detour, between);
        for (const PolyKey key : between)
        {
            const auto found = known_.find(key);
            if (found == known_.end() || !found->second.has_spots || !nav_.polygon(key) || !taken.insert(key).second)
                continue;
            const std::vector<CoverSpot>& held = spots_of(*nav_.polygon(key));
            spots.insert(spots.end(), held.begin(), held.end());
        }
    }
    object_spots(from.position, settings_.prepare_radius, threats, who, spots);
    drop_marked(spots);
}

Route WorldService::tell(Route route, const Walker& walker) const
{
    if (!wanted("world.route_chosen"))
        return route;
    Event event;
    event.kind = "world.route_chosen";
    event.source = walker.who;
    event.set("found", route.found ? 1.0 : 0.0)
        .set("open", route.open ? 1.0 : 0.0)
        .set("seconds", route.seconds)
        .set("exposed_seconds", route.exposed_seconds)
        .set("legs", static_cast<double>(route.legs.size()));
    if (!route.legs.empty())
        event.at(route.legs.back().goal);
    publish(std::move(event));
    return route;
}

Route WorldService::route(const Walker& walker, const Vec3& to, const RouteWish& wish)
{
    std::vector<Route> found = routes(walker, to, wish, 1);
    return found.empty() ? Route{} : std::move(found.front());
}

std::vector<Route> WorldService::routes(const Walker& walker, const Vec3& to, const RouteWish& wish,
                                        std::size_t wanted_count)
{
    Work work(*this, "route", walker.who);
    RouteQuery query = route_query(walker, wish);
    PathGoal goal;
    if (!ground(walker.position, query.from) || !ground(to, goal.place))
        return {};
    query.goals.push_back(goal);
    std::vector<CoverSpot> spots;
    if (wish.cover_stops)
        spots = way_spots(query.from, query.goals, query.mover, wish.threats, walker.who, work);
    query.more = work.until(1);
    std::vector<Route> result;
    if (wanted_count == 1)
        result.push_back(find_route(nav_, tracer_, spots, body_, query, settings_.routes));
    else
        result = distinct_routes(nav_, tracer_, spots, body_, query, settings_.routes, wanted_count);
    for (Route& one : result)
    {
        work.ran_out(one.open);
        finish(one, walker, wish, query.more);
    }
    return result;
}

std::vector<Route> WorldService::flank(const Walker& walker, const Vec3& target, float yaw, float half,
                                       float distance_low, float distance_high, const RouteWish& wish,
                                       std::size_t wanted_count)
{
    Work work(*this, "flank", walker.who);
    RouteQuery query = route_query(walker, wish);
    if (!ground(walker.position, query.from))
        return {};
    query.goals = arc_goals(nav_, tracer_, target, yaw, half, distance_low, distance_high, true, body_,
                            work.until(settings_.shares.flank_goals));
    if (query.goals.empty())
    {
        work.ran_out(!go_on(work.until(settings_.shares.flank_goals)));
        return {};
    }
    std::vector<CoverSpot> spots;
    if (wish.cover_stops)
        spots = way_spots(query.from, query.goals, query.mover, wish.threats, walker.who, work);
    query.more = work.until(1);
    std::vector<Route> result = distinct_routes(nav_, tracer_, spots, body_, query, settings_.routes, wanted_count);
    for (Route& one : result)
    {
        work.ran_out(one.open);
        finish(one, walker, wish, query.more);
    }
    return result;
}

bool WorldService::limit_of_advance(const Route& route, const std::vector<Threat>& threats, float speed, Vec3& where,
                                    float& away)
{
    ++queries_;
    return spatial::limit_of_advance(route, tracer_, threats, body_, speed > 0 ? speed : settings_.run_speed,
                                     settings_.routes, where, away);
}

bool WorldService::route_intact(const Route& route) const
{
    std::size_t from = 0;
    return spatial::route_intact(nav_, route, from);
}

Route WorldService::repair(const Route& route, const Walker& walker, const RouteWish& wish)
{
    if (route.legs.empty())
        return {};
    // The walker is on the last leg that holds their polygon.
    std::size_t first = 0;
    Place here;
    if (ground(walker.position, here))
        for (std::size_t i = 0; i < route.legs.size(); ++i)
            for (const PathStep& on : route.legs[i].corridor)
                if (on.polygon == here.polygon)
                    first = i;
    std::vector<Leg> kept;
    Walker from = walker;
    std::size_t next = first;
    for (; next < route.legs.size(); ++next)
    {
        Route part;
        part.corridor = route.legs[next].corridor;
        if (!route_intact(part))
            break;
        kept.push_back(route.legs[next]);
        from.position = route.legs[next].goal;
    }
    Route result;
    if (next < route.legs.size())
    {
        result = this->route(from, route.legs.back().goal, wish);
        if (!result.found)
            return result;
    }
    else
    {
        result.found = true;
        result.goal = route.goal;
    }
    for (std::size_t i = kept.size(); i-- > 0;)
    {
        const Leg& leg = kept[i];
        result.seconds += leg.seconds;
        result.cost += leg.seconds;
        result.exposed_seconds += leg.exposed_seconds;
        result.longest_exposed_seconds = std::max(result.longest_exposed_seconds, leg.longest_exposed_seconds);
        std::vector<PathStep> steps = leg.corridor;
        // 2 legs meet in 1 polygon.
        if (!steps.empty() && !result.corridor.empty() && steps.back().polygon == result.corridor.front().polygon)
            steps.pop_back();
        for (PathStep& later : result.corridor)
            later.arrival += leg.seconds;
        result.corridor.insert(result.corridor.begin(), steps.begin(), steps.end());
    }
    result.legs.insert(result.legs.begin(), kept.begin(), kept.end());
    return result;
}

Interception WorldService::intercept(const Walker& walker, const std::vector<Vec3>& way, float target_speed,
                                     float lead)
{
    Work work(*this, "intercept", walker.who);
    Place start;
    if (way.empty() || !ground(walker.position, start))
        return {};
    const Mover mover = mover_of(walker);
    // Nobody needs longer than the target takes to the end of its way.
    const float limit = target_speed > 0 ? polyline_length(way) / target_speed : settings_.travel_seconds;
    bool open = false;
    const Flood own = flood(nav_, start, mover, limit, work.until(1), open);
    work.ran_out(open);
    return spatial::intercept(own, mover, nav_, way, target_speed, lead, body_);
}

std::vector<Vantage> WorldService::vantage(const Walker& walker, const VantageQuery& asked, float max_seconds,
                                           std::size_t wanted_count)
{
    Work work(*this, "vantage", walker.who);
    Place start;
    if (!ground(walker.position, start))
        return {};
    VantageQuery query = asked;
    bool open = false;
    const Flood travel = flood(nav_, start, mover_of(walker), max_seconds > 0 ? max_seconds : settings_.travel_seconds,
                               work.until(settings_.shares.vantage_flood), open);
    std::vector<PolyKey> keys;
    for (const auto& [key, reached] : travel)
        keys.push_back(key);
    std::sort(keys.begin(), keys.end());
    std::vector<CoverSpot> spots;
    if (!gather_spots(keys, work.until(settings_.shares.vantage_gather), spots))
    {
        prepare(walker.position, 0);
        open = true;
    }
    drop_marked(spots);
    const More more = work.until(1);
    std::vector<Vantage> result = find_vantage(nav_, rays_, tracer_, spots, travel, body_, query, settings_.vantage,
                                               wanted_count, [&] {
                                                   const bool going = go_on(more);
                                                   open = open || !going;
                                                   return going;
                                               });
    work.ran_out(open);
    return result;
}

RallyPoint WorldService::rally(const Walker& a, const Walker& b, const std::vector<Threat>& threats)
{
    Work work(*this, "rally", a.who);
    Place start_a, start_b;
    if (!ground(a.position, start_a) || !ground(b.position, start_b))
        return {};
    const Mover mover_a = mover_of(a), mover_b = mover_of(b);
    const float limit = std::max(settings_.travel_seconds,
                                 distance(a.position, b.position) / std::min(mover_a.speed, mover_b.speed));
    bool open_a = false, open_b = false;
    const Flood from_a = flood(nav_, start_a, mover_a, limit, work.until(settings_.shares.rally_first), open_a);
    const Flood from_b = flood(nav_, start_b, mover_b, limit, work.until(settings_.shares.rally_second), open_b);
    std::vector<PolyKey> both;
    for (const auto& [key, reached] : from_a)
        if (from_b.count(key))
            both.push_back(key);
    std::sort(both.begin(), both.end());
    std::vector<CoverSpot> spots;
    const bool whole = gather_spots(both, work.until(settings_.shares.rally_gather), spots);
    if (!whole)
        prepare(lerp(a.position, b.position, 0.5f), 0);
    drop_marked(spots);
    work.ran_out(open_a || open_b || !whole);
    return find_rally(nav_, tracer_, spots, from_a, from_b, threats, settings_.routes, body_, work.until(1));
}

std::vector<EntrySpot> WorldService::entries(const Vec3& objective, const std::vector<std::string>& kinds,
                                             const std::vector<Threat>& threats, const std::vector<Vec3>& taken,
                                             std::size_t wanted_count)
{
    Work work(*this, "entries", kNoHandle);
    std::vector<EntryKind> rows;
    float longest = 0;
    for (const EntryKind& kind : settings_.entries)
        if (kinds.empty() || std::find(kinds.begin(), kinds.end(), kind.id) != kinds.end())
        {
            rows.push_back(kind);
            longest = std::max(longest, kind.distance_high);
        }
    Place goal;
    if (rows.empty() || !ground(objective, goal))
        return {};
    const Mover mover = mover_of({});
    bool open = false;
    const Flood back =
        flood(nav_, goal, mover, settings_.travel_seconds + longest / mover.speed,
              work.until(settings_.shares.entries_flood), open);
    const More more = work.until(1);
    std::vector<EntrySpot> result =
        find_entries(nav_, rays_, tracer_, back, objective, rows, threats, taken, settings_.routes, body_,
                     wanted_count, [&] {
                         const bool going = go_on(more);
                         open = open || !going;
                         return going;
                     });
    work.ran_out(open);
    return result;
}

// Rooms and ground.

std::vector<Threshold> WorldService::thresholds(const Vec3& centre, float radius)
{
    Work work(*this, "thresholds", kNoHandle);
    std::vector<Threshold> result;
    if (!ready())
        return result;
    if (!find_thresholds_near(centre, radius, work.until(1), result))
    {
        prepare(centre, radius);
        work.ran_out(true);
    }
    return result;
}

ClearingPlan WorldService::clearing(const Vec3& from, const Vec3& through, std::size_t people)
{
    Work work(*this, "clearing", kNoHandle);
    ClearingPlan plan;
    if (!ready())
        return plan;
    std::vector<Threshold> list;
    const float radius = settings_.clearing.room_radius;
    if (!find_thresholds_near(through, radius, work.until(settings_.shares.clearing_thresholds), list))
    {
        // A room whose other doors are not known would look closed.
        prepare(through, radius);
        plan.open = true;
        work.ran_out(true);
        return plan;
    }
    const auto best = std::min_element(list.begin(), list.end(), [&](const Threshold& a, const Threshold& b) {
        return distance(a.centre, through) < distance(b.centre, through);
    });
    if (best == list.end())
        return plan;
    plan = plan_clearing(nav_, rays_, list, *best, from, people, body_, settings_.clearing, work.until(1));
    work.ran_out(plan.open);
    return plan;
}

const TerrainGraph& WorldService::terrain(const Vec3& centre, float radius)
{
    Work work(*this, "terrain", kNoHandle);
    const float wide = radius > 0 ? radius : settings_.prepare_radius;
    auto found = std::find_if(terrains_.begin(), terrains_.end(), [&](const Terrain& one) {
        return one.radius == wide && distance_2d(one.centre, centre) <= body_.radius;
    });
    if (found == terrains_.end())
    {
        terrains_.push_back({});
        found = std::prev(terrains_.end());
        found->centre = centre;
        found->radius = wide;
    }
    found->asked = now_;
    if (!ready() || (found->whole && found->revision == nav_.revision()))
        return found->graph;
    std::vector<Threshold> list;
    found->whole = find_thresholds_near(centre, wide, work.until(1), list);
    found->revision = nav_.revision();
    if (!found->whole)
        prepare(centre, wide);
    work.ran_out(!found->whole);
    found->graph = build_terrain(nav_, std::move(list), centre, wide, body_);
    for (Passage& passage : found->graph.passages)
        passage.closed = std::any_of(closed_.begin(), closed_.end(), [&](const auto& one) {
            return distance(one.second.threshold.centre, found->graph.thresholds[passage.threshold].centre) <=
                   body_.radius;
        });
    return found->graph;
}

std::vector<Vec3> WorldService::dead_ground(const Walker& walker, const std::vector<Threat>& threats,
                                            float max_seconds)
{
    Work work(*this, "dead_ground", walker.who);
    Place start;
    if (!ground(walker.position, start))
        return {};
    bool open = false;
    const Flood travel = flood(nav_, start, mover_of(walker), max_seconds > 0 ? max_seconds : settings_.travel_seconds,
                               work.until(settings_.shares.dead_ground_flood), open);
    const More more = work.until(1);
    std::vector<Vec3> result;
    for (const PolyKey key : spatial::dead_ground(nav_, tracer_, travel, threats, [&] {
             const bool going = go_on(more);
             open = open || !going;
             return going;
         }))
        if (const NavPolygon* const polygon = nav_.polygon(key))
            result.push_back(polygon->centre);
    work.ran_out(open);
    return result;
}

spatial::WayOut WorldService::way_out(const Walker& walker, int team, const std::vector<Threat>& threats)
{
    Work work(*this, "way_out", walker.who);
    spatial::WayOut result;
    result.open = true;
    Place start;
    if (threats.empty() || !ground(walker.position, start))
        return result;
    const float limit = settings_.cornered_seconds;
    result = spatial::way_out(
        nav_, tracer_, start, mover_of(walker), threats, settings_.cornered_distance, limit,
        [&](PolyKey, const NavPolygon& polygon) { return danger_at(polygon.centre, team, 0, limit) <= 0; },
        work.until(1));
    work.ran_out(result.open);
    return result;
}

std::vector<spatial::DropPlace> WorldService::drop_places(const Vec3& around, float nearest, float farthest,
                                                          const std::vector<Threat>& unseen_by, float sky,
                                                          float room, std::size_t wanted_count, bool* unfinished)
{
    Work work(*this, "drop_places", kNoHandle);
    Place middle;
    if (unfinished)
        *unfinished = false;
    if (!ground(around, middle))
        return {};
    spatial::DropQuery query;
    query.nearest = nearest;
    query.farthest = farthest;
    query.sky = sky;
    query.room = room;
    query.exposure_seconds = settings_.drop_exposure_seconds;
    query.threats = unseen_by;
    bool open = false;
    std::vector<spatial::DropPlace> result = spatial::drop_places(
        nav_, traces_, tracer_, middle, mover_of({}), body_, query, settings_.drop_seconds, wanted_count,
        work.until(settings_.shares.drop_flood), work.until(settings_.shares.drop_weigh), work.until(1), open);
    work.ran_out(open);
    if (unfinished)
        *unfinished = open;
    return result;
}

bool WorldService::clip_place_kind(const std::string& kind) const
{
    return settings_.clip_places.count(kind) != 0;
}

bool WorldService::clip_fits(const std::string& kind, const Vec3& feet, float yaw)
{
    const auto known = settings_.clip_places.find(kind);
    return known != settings_.clip_places.end() && ready() && spatial::fits(traces_, known->second, feet, yaw);
}

std::vector<spatial::ClipPlace> WorldService::clip_places(const Walker& walker, const std::string& kind,
                                                          const Vec3& around, float within,
                                                          const std::vector<Vec3>& taken, std::size_t wanted_count)
{
    Work work(*this, "clip_places", walker.who);
    const auto known = settings_.clip_places.find(kind);
    Place start;
    if (known == settings_.clip_places.end() || !ground(walker.position, start))
        return {};
    spatial::ClipQuery query;
    query.around = around;
    query.within = within;
    query.taken = taken;
    bool open = false;
    if (known->second.source == spatial::PlaceSource::opening)
        open = !find_thresholds_near(around, within, work.until(settings_.shares.clearing_thresholds),
                                     query.openings);
    const Mover mover = mover_of(walker);
    const float far = (distance_2d(walker.position, around) + within) / mover.speed;
    const Flood travel = flood(nav_, start, mover, std::max(far, settings_.travel_seconds),
                               work.until(settings_.shares.dead_ground_flood), open);
    std::vector<spatial::ClipPlace> result = spatial::find_clip_places(
        nav_, traces_, travel, body_, known->second, query, wanted_count, work.until(1), open);
    work.ran_out(open);
    return result;
}

// Grenades and dangers.

const Projectile* WorldService::projectile(const std::string& id) const
{
    const auto found = settings_.projectiles.find(id);
    return found == settings_.projectiles.end() ? nullptr : &found->second;
}

Throw WorldService::throw_arc(const ThrowWish& wish)
{
    Work work(*this, "throw", wish.thrower);
    const Projectile* const kind = projectile(wish.projectile);
    Throw result;
    if (!kind)
    {
        result.reason = "unknown_projectile";
        return result;
    }
    const float tolerance = wish.tolerance > 0 ? wish.tolerance : kind->outer_radius;
    bool open = false;
    const More more = work.until(1);
    spatial::ThrowSettings how = settings_.throwing;
    how.bank = wish.bank;
    result = (wish.toss ? spatial::solve_toss : spatial::solve_throw)(
        traces_, wish.hand, wish.target, tolerance, *kind, body_, wish.friends, how, wish.thrower, [&] {
            const bool going = go_on(more);
            open = open || !going;
            return going;
        });
    work.ran_out(open);
    if (wanted("world.throw_solved"))
    {
        Event event;
        event.kind = "world.throw_solved";
        event.source = wish.thrower;
        event.at(result.found ? result.burst : wish.target)
            .set("found", result.found ? 1.0 : 0.0)
            .set("error", result.error_radius)
            .set("seconds", result.burst_seconds)
            .set("banked", result.banked ? 1.0 : 0.0)
            .set("projectile", wish.projectile)
            .set("reason", result.reason);
        publish(std::move(event));
    }
    return result;
}

spatial::Prediction WorldService::predict(const Vec3& position, const Vec3& velocity, const std::string& id,
                                          float fuse_left, Handle ignore)
{
    ++queries_;
    const Projectile* const kind = projectile(id);
    if (!kind)
    {
        spatial::Prediction none;
        none.burst = position;
        return none;
    }
    return spatial::predict(traces_, position, velocity, *kind, fuse_left, settings_.throwing, ignore);
}

void WorldService::set_danger(const Zone& zone)
{
    const auto before = std::find_if(danger_.zones().begin(), danger_.zones().end(),
                                     [&](const Zone& one) { return one.id == zone.id; });
    // A zone that moves is told once.
    const bool fresh = before == danger_.zones().end();
    danger_.set(zone);
    if (!fresh)
        return;
    // Ground it will land on is needed before it does. A new number gives the area a job with that time.
    if (zone.starts > now_)
        for (Area& area : areas_)
            if (area.state != AreaState::ready && lands_on(zone, area.centre, area.radius))
            {
                area.id = next_area_++;
                queue(area);
            }
    Event event;
    event.kind = "world.danger_added";
    event.source = zone.source;
    event.at(zone.centre)
        .set("id", zone.id)
        .set("danger", zone.kind)
        .set("radius", zone.outer_radius)
        .set("damage", zone.damage)
        .set("starts", zone.starts)
        .set("ends", zone.ends);
    publish(std::move(event));
}

bool WorldService::remove_danger(const std::string& id)
{
    // `id` may be the zone's own string.
    const std::string name = id;
    if (!danger_.remove(name))
        return false;
    Event event;
    event.kind = "world.danger_removed";
    event.set("id", name);
    publish(std::move(event));
    return true;
}

const std::vector<Zone>& WorldService::dangers() const
{
    return danger_.zones();
}

float WorldService::danger_at(const Vec3& feet, int team, float delay, float seconds) const
{
    const double from = now_ + delay;
    return danger_.damage(feet, body_, team, from, from + seconds);
}

Escape WorldService::escape(const Walker& walker, int team, float health, const std::vector<Threat>& threats,
                            const std::vector<Vec3>& taken)
{
    Work work(*this, "escape", walker.who);
    Place start;
    if (!ground(walker.position, start))
        return {};
    EscapeQuery query;
    query.who = walker.who;
    query.team = team;
    query.from = walker.position;
    query.now = now_;
    query.horizon = settings_.escape_horizon;
    query.reaction = settings_.escape_reaction;
    query.dodge_distance = settings_.escape_dodge;
    query.health = health;
    query.threats = threats;
    query.taken = taken;
    for (const auto& [holder, list] : noted_claims_)
        if (holder != walker.who && same_team(holder, walker.who))
            for (const NotedClaim& noted : list)
                if (noted.claim.kind == ClaimKind::spot)
                    query.taken.push_back(noted.claim.centre);
    lay_on(query);
    const Mover mover = mover_of(walker);
    bool open = false;
    const Flood travel = flood(nav_, start, mover, query.horizon, work.until(settings_.shares.escape_flood), open);
    std::vector<std::pair<float, PolyKey>> order;
    for (const auto& [key, reached] : travel)
        order.emplace_back(reached.seconds, key);
    std::sort(order.begin(), order.end());
    std::vector<PolyKey> keys;
    for (const auto& [seconds, key] : order)
        keys.push_back(key);
    std::vector<CoverSpot> spots;
    open = !gather_spots(keys, work.until(settings_.shares.escape_gather), spots) || open;
    drop_marked(spots);
    const More more = work.until(1);
    const Escape result = find_escape(nav_, traces_, tracer_, danger_, spots, travel, mover, body_, query,
                                      settings_.escape, [&] {
                                          const bool going = go_on(more);
                                          open = open || !going;
                                          return going;
                                      });
    work.ran_out(open);
    if (result.action != EscapeAction::none && wanted("world.escape_chosen"))
    {
        Event event;
        event.kind = "world.escape_chosen";
        event.source = walker.who;
        event.at(result.position)
            .set("action", name_of(result.action))
            .set("id", result.zone)
            .set("seconds", result.seconds)
            .set("slack", result.slack)
            .set("damage", result.damage);
        publish(std::move(event));
    }
    return result;
}

bool WorldService::add_influence(const std::string& layer, int side, const Vec3& centre, float radius, float amount)
{
    if (radius > 0)
        return influence_.add_around(nav_, layer, side, centre, radius, amount);
    Place place;
    return ground(centre, place) && influence_.add(layer, side, place.polygon, amount);
}

float WorldService::influence(const std::string& layer, int side, const Vec3& where) const
{
    Place place;
    return ground(where, place) ? influence_.value(layer, side, place.polygon) : 0.0f;
}

void WorldService::add_object(Handle entity, const Vec3& centre, float radius)
{
    const bool fresh = objects_.count(entity) == 0;
    objects_[entity].centre = centre;
    objects_[entity].radius = radius;
    if (!fresh)
        return;
    Event event;
    event.kind = "world.object_added";
    event.source = entity;
    event.at(centre).set("radius", radius);
    publish(std::move(event));
}

bool WorldService::remove_object(Handle entity)
{
    const auto found = objects_.find(entity);
    if (found == objects_.end())
        return false;
    Event event;
    event.kind = "world.object_removed";
    event.source = entity;
    event.at(found->second.centre);
    objects_.erase(found);
    // Whoever still carries it is noticed again.
    std::erase_if(shields_, [&](const auto& one) { return one.second == entity; });
    for (auto it = spots_.begin(); it != spots_.end();)
        it = it->second.entity == entity ? spots_.erase(it) : std::next(it);
    publish(std::move(event));
    return true;
}

// Claims.

Claim WorldService::claim_spot(const Vec3& position, float spacing)
{
    Claim claim;
    claim.id = ++next_claim_;
    claim.kind = ClaimKind::spot;
    claim.centre = claim.end = position;
    claim.radius = std::max(spacing, body_.radius * 2);
    return claim;
}

Claim WorldService::claim_way(const Route& route, double start, float hold)
{
    Claim claim;
    claim.id = ++next_claim_;
    claim.kind = ClaimKind::way;
    claim.way = route.corridor;
    for (PathStep& step_on : claim.way)
        step_on.arrival = static_cast<float>(start) + step_on.arrival;
    claim.hold = hold;
    if (!route.legs.empty())
    {
        claim.centre = route.legs.front().points.empty() ? route.legs.front().goal : route.legs.front().points.front();
        claim.end = route.legs.back().goal;
    }
    return claim;
}

Claim WorldService::claim_lane(const Vec3& muzzle, const Vec3& target, float half_width)
{
    Claim claim;
    claim.id = ++next_claim_;
    claim.kind = ClaimKind::lane;
    claim.centre = muzzle;
    claim.end = target;
    claim.radius = half_width;
    return claim;
}

Claim WorldService::claim_threshold(const Threshold& threshold)
{
    Claim claim;
    claim.id = ++next_claim_;
    claim.kind = ClaimKind::threshold;
    claim.centre = threshold.a;
    claim.end = threshold.b;
    claim.radius = body_.radius;
    claim.key = threshold.id;
    return claim;
}

Claim WorldService::claim_target(const Vec3& where, float radius, std::uint64_t key)
{
    Claim claim;
    claim.id = ++next_claim_;
    claim.kind = ClaimKind::target;
    claim.centre = claim.end = where;
    claim.radius = radius;
    claim.key = key;
    return claim;
}

bool WorldService::conflict(const Claim& a, const Claim& b) const
{
    if (a.id == b.id)
        return false;
    if (static_cast<int>(a.kind) > static_cast<int>(b.kind))
        return conflict(b, a);
    if (a.kind == b.kind)
        switch (a.kind)
        {
        case ClaimKind::spot:
            return distance(a.centre, b.centre) < std::max(a.radius, b.radius);
        case ClaimKind::way:
            for (const PathStep& one : a.way)
                for (const PathStep& other : b.way)
                    if (one.polygon == other.polygon &&
                        overlap(one.arrival, one.arrival + a.hold, other.arrival, other.arrival + b.hold))
                        return true;
            return false;
        case ClaimKind::lane:
            return false; // 2 lines of fire may cross
        case ClaimKind::threshold:
            return a.key == b.key;
        case ClaimKind::target:
            return (a.key != 0 && a.key == b.key) || distance(a.centre, b.centre) < std::max(a.radius, b.radius);
        }
    if (b.kind != ClaimKind::lane)
        return false;
    // Nobody stands or walks in a teammate's line of fire. It passes above whoever is more than a body lower.
    const auto in_line = [&](const Vec3& feet, const Vec3& line) {
        return distance_2d(feet, line) < b.radius + body_.radius && same_floor(feet, line, body_.height);
    };
    if (a.kind == ClaimKind::spot)
        return in_line(a.centre, closest_on_segment(a.centre, b.centre, b.end));
    for (const PathStep& step_on : a.way)
        if (const NavPolygon* const polygon = nav_.polygon(step_on.polygon))
        {
            const Vec3 close = closest_on_segment(polygon->centre, b.centre, b.end);
            if (in_line(closest_on_polygon(close, *polygon), close))
                return true;
        }
    return false;
}

// What reaches into the game.

bool WorldService::hold_cover(Handle npc, const CoverSpot& spot)
{
    refusal_ = "the engine's cover task cannot be fed in this game build";
    if (!ports_.hold || !ports_.hold(npc, spot, refusal_))
        return false;
    refusal_.clear();
    held_[npc] = spot;
    states_[npc] = CoverState::good;
    watches_[npc].reset();
    drop_own_claims(cover_claims_, npc);
    const Claim place = claim_spot(spot.position, 0);
    note_claim(npc, place, 0);
    cover_claims_[npc].push_back(place.id);
    Event event;
    event.kind = "world.cover_held";
    event.source = npc;
    event.at(spot.position).set("spot", std::to_string(spot.id)).set("cover", name_of(spot.kind));
    publish(std::move(event));
    return true;
}

void WorldService::release_cover(Handle npc)
{
    drop_own_claims(cover_claims_, npc);
    if (held_.erase(npc) == 0)
        return;
    if (ports_.release)
        ports_.release(npc);
    Event event;
    event.kind = "world.cover_released";
    event.source = npc;
    publish(std::move(event));
}

bool WorldService::follow_corridor(Handle npc, const Leg& leg)
{
    if (leg.ride)
    {
        refusal_ = "the leg is a ride along a zipline, nobody walks it";
        return false;
    }
    refusal_ = "the engine's path search cannot be fed in this game build";
    if (!ports_.follow || !ports_.follow(npc, leg, refusal_))
        return false;
    refusal_.clear();
    followed_[npc] = leg;
    repairs_.erase(npc);
    note_corridor(npc, leg);
    Event event;
    event.kind = "world.corridor_set";
    event.source = npc;
    event.at(leg.goal).set("polygons", static_cast<double>(leg.corridor.size())).set("seconds", leg.seconds);
    publish(std::move(event));
    return true;
}

void WorldService::unfollow(Handle npc)
{
    drop_own_claims(corridor_claims_, npc);
    repairs_.erase(npc);
    if (followed_.erase(npc) == 0)
        return;
    if (ports_.unfollow)
        ports_.unfollow(npc);
    Event event;
    event.kind = "world.corridor_cleared";
    event.source = npc;
    publish(std::move(event));
}
} // namespace npci
