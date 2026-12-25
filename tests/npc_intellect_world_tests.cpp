// Tests of the spatial service in plugins/npc_intellect/world and of its core in foundation/ai_spatial: cover on a
// wall, exposure, ways, throws, doorways, dangers, the spatial file, and that script reaches all of it. The world is
// a flat ground with a few boxes on it. The mesh and the rays are both made from the same boxes.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/world/world_service.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using namespace npci::spatial;
using npci_tests::check;

namespace
{
constexpr Handle kSoldier = 7;
constexpr Handle kMate = 8;
constexpr Handle kStranger = 9; // nobody knows where this one is
constexpr Handle kOpponent = 100;
constexpr Handle kCrate = 200;
constexpr Handle kGate = 300, kCart = 301, kShield = 302;
constexpr float kGround = 2048;    // the side of the walkable square
constexpr float kMeshMargin = 18;  // the body's radius and a bit, as the game's mesh keeps from walls
constexpr const char* kFile = "maps/ai/test.spatial";

constexpr Vec3 kSoldierAt{700, 528, 0};
constexpr Vec3 kOpponentAt{100, 528, 0};
constexpr Vec3 kOutside{800, 1208, 0};
constexpr Vec3 kDoor{1024, 1208, 0};
constexpr Vec3 kInRoom{1208, 1208, 0};
constexpr Vec3 kNowhere{9000, 9000, 0};

struct Box
{
    Vec3 low, high;
    Handle entity = kNoHandle;
    bool in_mesh = true; // false: it moves, the mesh does not know it
    bool sky = false;
};

std::vector<Box> town()
{
    return {{{400, 400, 0}, {416, 656, 40}},       // a low wall between the soldier and the opponent
            {{1016, 900, 0}, {1032, 1160, 128}},   // a room with 1 doorway to the west
            {{1016, 1256, 0}, {1032, 1500, 128}},
            {{1016, 900, 0}, {1500, 916, 128}},
            {{1016, 1484, 0}, {1500, 1500, 128}},
            {{1484, 900, 0}, {1500, 1500, 128}},
            {{568, 1168, 0}, {632, 1232, 72}, kCrate, false}};
}

class BoxRays final : public TraceSource
{
  public:
    explicit BoxRays(std::vector<Box> boxes) : boxes_(std::move(boxes))
    {
        const float far_off = 100000;
        boxes_.push_back({{-far_off, -far_off, -64}, {far_off, far_off, 0}, kNoHandle, false});
    }
    Hit line(const Vec3& from, const Vec3& to, Ray kind, Handle ignore) override
    {
        return hull(from, to, {}, {}, kind, ignore);
    }
    Hit hull(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, Ray, Handle ignore) override
    {
        Hit best;
        best.position = to;
        for (const Box& box : boxes_)
            if (ignore == kNoHandle || box.entity != ignore)
                against(box, from, to, mins, maxs, best);
        return best;
    }
    void add(const Box& box)
    {
        boxes_.push_back(box);
    }
    void remove(Handle entity)
    {
        std::erase_if(boxes_, [&](const Box& box) { return box.entity == entity; });
    }
    void move(Handle entity, const Vec3& way)
    {
        for (Box& box : boxes_)
            if (box.entity == entity)
            {
                box.low = box.low + way;
                box.high = box.high + way;
            }
    }

  private:
    static void against(const Box& box, const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs,
                        Hit& best)
    {
        const float start[3] = {from.x, from.y, from.z};
        const float way[3] = {to.x - from.x, to.y - from.y, to.z - from.z};
        const float low[3] = {box.low.x - maxs.x, box.low.y - maxs.y, box.low.z - maxs.z};
        const float high[3] = {box.high.x - mins.x, box.high.y - mins.y, box.high.z - mins.z};
        float enter = -std::numeric_limits<float>::infinity(), leave = std::numeric_limits<float>::infinity();
        int side = 0;
        bool within = true;
        for (int i = 0; i < 3; ++i)
        {
            within = within && start[i] > low[i] && start[i] < high[i];
            if (way[i] == 0)
            {
                if (start[i] <= low[i] || start[i] >= high[i])
                    return;
                continue;
            }
            const float a = (low[i] - start[i]) / way[i], b = (high[i] - start[i]) / way[i];
            if (std::min(a, b) > enter)
            {
                enter = std::min(a, b);
                side = i;
            }
            leave = std::min(leave, std::max(a, b));
        }
        if (within)
        {
            best = {};
            best.hit = best.inside = true;
            best.sky = box.sky;
            best.fraction = 0;
            best.position = from;
            best.entity = box.entity;
            return;
        }
        if (best.inside || enter < 0 || enter >= leave || enter > 1 || (best.hit && enter >= best.fraction))
            return;
        float normal[3] = {0, 0, 0};
        normal[side] = way[side] > 0 ? -1.0f : 1.0f;
        best.hit = true;
        best.sky = box.sky;
        best.fraction = enter;
        best.normal = {normal[0], normal[1], normal[2]};
        // A hair before the surface, as the engine does it.
        best.position = from + (to - from) * enter + best.normal * 0.03125f;
        best.entity = box.entity;
    }

    std::vector<Box> boxes_;
};

// Rectangles between the lines of all box sides. Where a box with its margin stands there is none.
class BoxMesh final : public NavSource
{
  public:
    explicit BoxMesh(const std::vector<Box>& boxes)
    {
        std::set<float> xs, ys;
        for (float at = 0; at <= kGround; at += 128)
        {
            xs.insert(at);
            ys.insert(at);
        }
        for (const Box& box : boxes)
            if (box.in_mesh)
            {
                xs.insert({box.low.x - kMeshMargin, box.high.x + kMeshMargin});
                ys.insert({box.low.y - kMeshMargin, box.high.y + kMeshMargin});
            }
        const std::vector<float> x(xs.begin(), xs.end()), y(ys.begin(), ys.end());
        const std::size_t wide = x.size() - 1, deep = y.size() - 1;
        std::vector<char> free_at(wide * deep, 1);
        for (std::size_t j = 0; j < deep; ++j)
            for (std::size_t i = 0; i < wide; ++i)
            {
                const float cx = (x[i] + x[i + 1]) * 0.5f, cy = (y[j] + y[j + 1]) * 0.5f;
                for (const Box& box : boxes)
                    if (box.in_mesh && cx > box.low.x - kMeshMargin && cx < box.high.x + kMeshMargin &&
                        cy > box.low.y - kMeshMargin && cy < box.high.y + kMeshMargin)
                        free_at[j * wide + i] = 0;
            }
        const auto key_at = [&](std::size_t i, std::size_t j) {
            const bool there = i < wide && j < deep && free_at[j * wide + i] != 0;
            return there ? static_cast<PolyKey>(j * wide + i + 1) : kNoPolygon;
        };
        for (std::size_t j = 0; j < deep; ++j)
            for (std::size_t i = 0; i < wide; ++i)
            {
                if (key_at(i, j) == kNoPolygon)
                    continue;
                NavPolygon polygon;
                polygon.key = key_at(i, j);
                polygon.centre = {(x[i] + x[i + 1]) * 0.5f, (y[j] + y[j + 1]) * 0.5f, 0};
                polygon.outline = {{x[i], y[j], 0}, {x[i + 1], y[j], 0}, {x[i + 1], y[j + 1], 0}, {x[i], y[j + 1], 0}};
                polygon.radius = distance(polygon.centre, polygon.outline[0]);
                // An index before 0 wraps to a number past the end, which is no polygon either.
                const PolyKey next[4] = {key_at(i, j - 1), key_at(i + 1, j), key_at(i, j + 1), key_at(i - 1, j)};
                for (std::size_t side = 0; side < 4; ++side)
                    polygon.edges.push_back(
                        {next[side], polygon.outline[side], polygon.outline[(side + 1) % 4], kWalk});
                polygons_[polygon.key] = std::move(polygon);
            }
    }
    const NavPolygon* polygon(PolyKey key) const override
    {
        const auto found = polygons_.find(key);
        return found == polygons_.end() ? nullptr : &found->second;
    }
    void around(const Vec3& centre, float radius, std::vector<PolyKey>& out) const override
    {
        for (const auto& [key, one] : polygons_)
            if (distance_2d(one.centre, centre) <= radius + one.radius)
                out.push_back(key);
    }
    std::uint64_t revision() const override
    {
        return revision_;
    }
    void touch()
    {
        ++revision_;
    }
    // As the game does it when something heavy lands on the ground.
    void take_out(PolyKey key)
    {
        polygons_.erase(key);
        for (auto& [other, polygon] : polygons_)
            for (auto& edge : polygon.edges)
                if (edge.to == key)
                    edge.to = kNoPolygon;
        ++revision_;
    }
    const std::map<PolyKey, NavPolygon>& all() const
    {
        return polygons_;
    }

  private:
    std::map<PolyKey, NavPolygon> polygons_;
    std::uint64_t revision_ = 1;
};

WorldSettings shipped(Problems& problems)
{
    std::string text_in;
    WorldSettings out;
    if (!read_file(npci_tests::profile_folder() / "world.json", text_in))
        problems.push_back("world.json cannot be read");
    else
        read_world_settings(text_in, out, problems);
    return out;
}

// The service with everything the game would give it.
struct Site
{
    BoxMesh mesh;
    BoxRays rays;
    bool loaded = true, disk_full = false;
    double clock = 0, clock_step = 0;
    std::vector<Event> events;
    std::vector<std::function<bool()>> jobs, idle;
    std::vector<Item> items; // what each job so far said about itself
    std::vector<std::function<std::function<void()>()>> away; // work for another thread
    std::map<Handle, std::string> grenades{{kSoldier, "mp_weapon_frag_grenade"}};
    std::map<Handle, Vec3> places{{kSoldier, kSoldierAt}, {kOpponent, kOpponentAt}, {kCrate, {600, 1200, 0}}};
    std::map<std::string, std::string> files;
    std::set<Handle> held, following;
    std::map<std::pair<Handle, Handle>, double> looks;
    std::vector<Observation> observed;
    WorldService service{mesh, rays, ports()};

    explicit Site(const std::vector<Box>& boxes = town()) : mesh(boxes), rays(boxes)
    {
        Problems problems;
        service.configure(shipped(problems));
        service.begin(10);
    }
    WorldPorts ports()
    {
        WorldPorts out;
        out.loaded = [this] { return loaded; };
        out.publish = [this](Event event) { events.push_back(std::move(event)); };
        out.wanted = [](std::string_view) { return true; };
        out.add_job = [this](int, std::function<bool()> job, Item item) {
            jobs.push_back(std::move(job));
            items.push_back(item);
        };
        out.clock = [this] { return clock += clock_step; };
        out.position_of = [this](Handle who, Vec3& at) {
            const auto found = places.find(who);
            if (found == places.end())
                return false;
            at = found->second;
            return true;
        };
        out.team_of = [](Handle who) { return who == kSoldier || who == kMate ? 2 : 3; };
        out.read_file = [this](const std::string& name, std::string& bytes, std::string& error) {
            const auto found = files.find(name);
            if (found == files.end())
            {
                error = "there is no file " + name;
                return false;
            }
            bytes = found->second;
            return true;
        };
        out.hold = [this](Handle who, const CoverSpot&, std::string&) {
            held.insert(who);
            return true;
        };
        out.release = [this](Handle who) { held.erase(who); };
        out.follow = [this](Handle who, const Leg&, std::string&) {
            following.insert(who);
            return true;
        };
        out.unfollow = [this](Handle who) { following.erase(who); };
        out.look = [this](Handle who, Handle at, double exposed) { looks[{who, at}] = exposed; };
        out.observed = [this](const Observation& one) { observed.push_back(one); };
        out.add_idle_job = [this](std::function<bool()> job, Item) { idle.push_back(std::move(job)); };
        out.background = [this](std::function<std::function<void()>()> work) { away.push_back(std::move(work)); };
        out.write_file = [this](const std::string& name, const std::string& bytes, std::string& error) {
            if (disk_full)
            {
                error = "the disk is full";
                return false;
            }
            files[name] = bytes;
            return true;
        };
        out.thrown_weapon = [this](Handle who) {
            const auto found = grenades.find(who);
            return found == grenades.end() ? std::string{} : found->second;
        };
        return out;
    }
    static void run(std::vector<std::function<bool()>>& list)
    {
        while (!list.empty())
        {
            const std::function<bool()> job = std::move(list.back());
            list.pop_back();
            while (!job())
            {
            }
        }
    }
    void run_jobs()
    {
        run(jobs);
    }
    void run_background()
    {
        while (!away.empty())
        {
            const std::function<std::function<void()>()> work = std::move(away.back());
            away.pop_back();
            if (const std::function<void()> done = work())
                done();
        }
    }
    // Until no search has anything left to do.
    void run_searches()
    {
        while (!jobs.empty() || !away.empty())
        {
            run_jobs();
            run_background();
        }
    }
    // Everything that waits, as if a long quiet time passed.
    void run_all()
    {
        while (!jobs.empty() || !idle.empty() || !away.empty())
        {
            run_jobs();
            run(idle);
            run_background();
        }
    }
    bool told(std::string_view kind) const
    {
        return std::any_of(events.begin(), events.end(), [&](const Event& event) { return event.kind == kind; });
    }
};

Threat threat_at(const Vec3& position)
{
    Threat out;
    out.who = kOpponent;
    out.position = position;
    out.perceived = 10;
    out.certainty = 1;
    return out;
}

Walker soldier(const Vec3& position)
{
    Walker out;
    out.who = kSoldier;
    out.position = position;
    return out;
}

CoverQuery cover_query()
{
    CoverQuery query;
    query.who = kSoldier;
    query.from = query.centre = kSoldierAt;
    query.radius = 400;
    query.threats = {threat_at(kOpponentAt)};
    return query;
}

bool near_to(float a, float b, float slack)
{
    return std::abs(a - b) <= slack;
}

void settings_tests()
{
    Problems problems;
    const WorldSettings settings = shipped(problems);
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    check(problems.empty(), "world: the shipped world.json loads without a problem");
    check(settings.projectiles.count("frag") == 1 && settings.layers.size() == 6 && settings.entries.size() == 3,
          "world: projectiles, layers and entries of world.json are read");
    check(settings.layer_uses.size() == settings.layers.size() && settings.shares.cover_flood > 0 &&
              settings.shares.cover_gather > settings.shares.cover_flood && !settings.dangers.empty(),
          "world: shares of the time, uses of the layers and kinds of danger are read");
    WorldSettings bad;
    Problems found;
    read_world_settings("{\"format\": \"something else\"}", bad, found);
    check(!found.empty(), "world: a file of another format is reported");
}

void cover_tests()
{
    Site site;
    const WorldSettings& settings = site.service.settings();
    std::vector<CoverSpot> spots;
    for (const auto& [key, polygon] : site.mesh.all())
        derive_cover(site.mesh, site.rays, polygon, settings.body, settings.cover, spots);
    std::set<std::uint64_t> ids;
    bool low = false, corner = false, edge = false;
    for (const CoverSpot& spot : spots)
    {
        ids.insert(spot.id);
        low = low || (spot.kind == CoverKind::low && near_to(spot.position.x, 416 + kMeshMargin, 1) &&
                      std::abs(yaw_delta(spot.yaw, 180)) < 1 && near_to(spot.distance, kMeshMargin, 1));
        corner = corner || spot.kind == CoverKind::corner_left || spot.kind == CoverKind::corner_right;
        edge = edge || spot.position.x <= 0 || spot.position.y <= 0;
    }
    check(low, "world: a low wall gives a low spot that looks at the wall");
    check(corner, "world: a high wall with an end gives a corner");
    check(!edge, "world: a mesh edge without a wall gives no cover");
    check(!spots.empty() && ids.size() == spots.size(), "world: every spot has its own id");

    ExposureTracer tracer(site.rays, settings.body, settings.exposure);
    tracer.begin(10);
    const std::vector<Threat> threats{threat_at(kOpponentAt)};
    const Vec3 behind{416 + kMeshMargin, 528, 0};
    const Exposure crouched = tracer.at(behind, Stance::crouched, threats);
    const Exposure standing = tracer.at(behind, Stance::standing, threats);
    const Exposure open = tracer.at({100, 900, 0}, Stance::standing, threats);
    check(crouched.hittable == 0 && crouched.seen == 0, "world: crouched behind a low wall nothing shows");
    check(standing.hittable > 0 && standing.hittable < 1, "world: standing behind a low wall the head shows");
    check(open.hittable > 0.99f, "world: in the open everything shows");

    const CoverAnswer answer = site.service.cover(soldier(kSoldierAt), cover_query(), 3);
    check(!answer.open && !answer.best.empty(), "world: a cover query is answered");
    if (answer.best.empty())
        return;
    const CoverChoice& best = answer.best.front();
    check(best.spot.kind == CoverKind::low && best.spot.position.x > 416 && best.hidden.hittable == 0,
          "world: the best cover hides from the threat");
    check(best.line && best.target == kOpponent, "world: the best cover has a line to the threat");
    check(best.seconds >= 0 && best.score > 0 && best.score <= 1, "world: a cover choice has sane numbers");
    check(std::is_sorted(answer.best.begin(), answer.best.end(),
                         [](const CoverChoice& a, const CoverChoice& b) { return a.score > b.score; }),
          "world: cover choices come best first");
    Handle by = kNoHandle;
    check(site.service.test_cover(kSoldier, best.spot, threats, by) == CoverState::good,
          "world: cover is good against the threat it was chosen for");
    site.service.begin(11);
    check(site.service.test_cover(kSoldier, best.spot, {threat_at(kSoldierAt)}, by) != CoverState::good &&
              by == kOpponent,
          "world: cover is not good against a threat behind it, and says who");

    site.service.mark_compromised(best.spot.id, 5);
    const CoverAnswer other = site.service.cover(soldier(kSoldierAt), cover_query(), 0);
    check(std::none_of(other.best.begin(), other.best.end(),
                       [&](const CoverChoice& one) { return one.spot.id == best.spot.id; }),
          "world: a compromised spot is not offered");
    site.service.begin(17);
    check(site.service.compromised().empty() && site.told("world.cover_restored"),
          "world: a compromised spot is used again after its time");

    site.service.add_object(kCrate, {600, 1200, 0}, 32);
    CoverQuery at_crate = cover_query();
    at_crate.from = at_crate.centre = {700, 1200, 0};
    at_crate.radius = 200;
    at_crate.threats = {threat_at({100, 1200, 0})};
    const CoverAnswer behind_crate = site.service.cover(soldier(at_crate.from), at_crate, 0);
    check(std::any_of(behind_crate.best.begin(), behind_crate.best.end(),
                      [](const CoverChoice& one) {
                          return one.spot.entity == kCrate && one.spot.position.x > 632;
                      }),
          "world: a thing that moves is cover on its far side");

    // A corner is only offered where the whole step out can be taken and shows the opponent.
    int corners = 0;
    for (const CoverSpot& spot : spots)
    {
        if (spot.kind != CoverKind::corner_left && spot.kind != CoverKind::corner_right)
            continue;
        ++corners;
        check(near_to(distance_2d(spot.position, spot.fire_from), settings.cover.step_out, 1),
              "world: a corner has room for the whole step of the clip");
        const float yaw = spot.yaw * 3.14159265f / 180;
        const Vec3 ahead{std::cos(yaw), std::sin(yaw), 0};
        const Threat front = threat_at(spot.position + ahead * 400);
        const Threat rear = threat_at(spot.position - ahead * 400);
        check(corner_serves(spot, {front}) && corner_serves(spot, {rear, front}) && corner_serves(spot, {}),
              "world: a corner serves against somebody beyond its wall");
        check(!corner_serves(spot, {rear}), "world: a corner is no use against somebody on his own side of the wall");
        Handle who = kNoHandle;
        site.service.begin(20 + corners);
        check(site.service.test_cover(kSoldier, spot, {rear}, who) != CoverState::good && who == kOpponent,
              "world: a flanked corner is left");
    }
    check(corners > 0, "world: the room has corners to test");
}

void route_tests()
{
    Site site;
    WorldService& s = site.service;
    check(s.walk_clear({700, 100, 0}, {1500, 100, 0}) && !s.walk_clear({300, 528, 0}, {500, 528, 0}),
          "world: a wall stops a straight walk, open ground does not");
    RouteWish wish;
    wish.threats = {threat_at(kOpponentAt)};
    const Route route = s.route(soldier(kSoldierAt), kInRoom, wish);
    check(route.found && !route.legs.empty(), "world: a way through the doorway is found");
    if (!route.found || route.legs.empty())
        return;
    bool sane = true;
    for (const Leg& leg : route.legs)
        sane = sane && leg.seconds >= 0 && leg.exposed_seconds >= 0 && leg.longest_exposed_seconds >= 0 &&
               leg.tolerance >= 0 && !leg.points.empty();
    for (std::size_t i = 1; i < route.corridor.size(); ++i)
        sane = sane && route.corridor[i].arrival >= route.corridor[i - 1].arrival;
    check(sane, "world: no leg takes less than no time");
    check(distance_2d(route.legs.back().goal, kInRoom) < 1, "world: the last leg ends at the goal");
    check(route.seconds >= distance_2d(kSoldierAt, kInRoom) / s.run_speed() - 0.01f,
          "world: no way is quicker than a straight run");
    check(s.route_intact(route), "world: a new way is intact");

    RouteWish plain;
    plain.cover_stops = false;
    const Route quick = s.route(soldier(kSoldierAt), kInRoom, plain);
    TimeCost door;
    door.kind = "door";
    door.centre = kDoor;
    door.radius = 48;
    door.seconds = 5;
    plain.costs = {door};
    const Route slow = s.route(soldier(kSoldierAt), kInRoom, plain);
    check(quick.found && slow.found && slow.cost >= quick.cost + 4.9f, "world: a door on the way costs its time");
    plain.costs[0].blocked = true;
    check(!s.route(soldier(kSoldierAt), kInRoom, plain).found, "world: nobody gets through a blocked doorway");
    check(!s.route(soldier(kSoldierAt), kNowhere, {}).found && s.travel_seconds(soldier(kSoldierAt), kNowhere) < 0,
          "world: there is no way to a place off the ground");

    // A question that takes too long is answered in the end, because each repeat may take longer.
    site.clock_step = 0.0004;
    bool open = true;
    for (int i = 0; i < 40 && open; ++i)
        open = s.cover(soldier(kSoldierAt), cover_query(), 1).open;
    check(!open, "world: a query that ran out of time is finished when it is asked again");
}

void clearing_tests()
{
    Site site;
    const std::vector<Threshold> doors = site.service.thresholds(kDoor, 200);
    check(doors.size() == 1, "world: the room has 1 doorway");
    if (doors.empty())
        return;
    check(near_to(doors[0].width, 96, 12) && near_to(doors[0].centre.y, kDoor.y, 4) &&
              std::abs(doors[0].through.x) > 0.95f,
          "world: a doorway knows its width, middle and direction");

    const ClearingPlan plan = site.service.clearing(kOutside, kDoor, 4);
    check(plan.found && !plan.open && plan.inward.x > 0.9f, "world: a room is planned from the side the team is on");
    check(!plan.corners.empty() && !plan.pie.empty(), "world: a room has corners and places to look in from");
    check(std::is_sorted(plan.corners.begin(), plan.corners.end(),
                         [](const HiddenCorner& a, const HiddenCorner& b) {
                             if (a.after_pie != b.after_pie)
                                 return a.after_pie;
                             return a.after_pie && a.distance < b.distance;
                         }),
          "world: corners nobody could look at come first, the nearest of them before the others");
    check(!plan.corners.empty() && plan.corners.front().after_pie,
          "world: the corners beside a doorway stay hidden from outside");
    bool outside = !plan.stack.empty();
    for (const StackPoint& point : plan.stack)
        outside = outside && point.position.x < plan.threshold.centre.x;
    check(outside, "world: the stack stands outside");
    bool inside_room = plan.interior.size() == 4;
    for (const InteriorPoint& point : plan.interior)
        inside_room = inside_room && point.position.x > plan.threshold.centre.x;
    check(inside_room, "world: everybody gets a place in the room");

    // How far the ground has to widen follows from the opening and the body, not from a number.
    const auto openings = [&](float thick) {
        const std::vector<Box> walls{{{900, 400, 0}, {900 + thick, 1160, 128}},
                                     {{900, 1256, 0}, {900 + thick, 1800, 128}}};
        BoxMesh mesh(walls);
        BoxRays rays(walls);
        return find_thresholds(mesh, rays, {900 + thick * 0.5f, 1208, 0}, 400, site.service.body(),
                               site.service.settings().clearing, {});
    };
    const std::vector<Threshold> thick = openings(64);
    check(thick.size() == 1 && near_to(thick[0].centre.x, 932, 12) && near_to(thick[0].centre.y, 1208, 4),
          "world: an opening in a thick wall is a doorway too");
    check(openings(500).empty(), "world: a long corridor is no doorway");
}

// An opponent behind the low wall: he stays, hides, peeks to his left, is flanked and leaves.
void use_cover(Site& site, Handle viewer, SquadId squad)
{
    WorldService& s = site.service;
    const Vec3 stood = site.places[viewer];
    Contact contact;
    contact.who = kOpponent;
    contact.position = {382, 528, 0};
    contact.confidence = 1;
    const double start = s.now() + 1;
    const auto at = [&](double after, bool visible) {
        s.begin(start + after);
        contact.visible = visible;
        if (visible)
            contact.last_seen = start + after;
        s.watch_opponent(viewer, squad, contact, true);
        site.run_jobs();
    };
    at(0, true);
    at(1, true);
    at(1.6, false);
    contact.position.y += 50;
    at(2, true);
    site.places[viewer] = {200, 528, 0};
    at(2.2, true);
    contact.position = {100, 1000, 0};
    at(2.4, true);
    site.places[viewer] = stood;
}

void opponent_tests()
{
    Site site;
    WorldService& s = site.service;
    Contact contact;
    contact.who = kOpponent;
    contact.position = {382, 528, 0};
    contact.confidence = 0.8;
    contact.last_seen = 10;
    contact.visible = true;
    const auto count = [&](std::string_view what) {
        return std::count_if(site.observed.begin(), site.observed.end(),
                             [&](const Observation& one) { return one.what == what; });
    };
    const auto look = [&] { return site.looks.count({kSoldier, kOpponent}) ? site.looks[{kSoldier, kOpponent}] : -1; };

    s.watch_opponent(kSoldier, 1, contact, true);
    check(site.looks.empty() && site.jobs.size() == 1, "world: an opponent is looked at by a job, not at once");
    // The true position is another one the whole time. Only the perceived one may count.
    site.places[kOpponent] = kInRoom;
    site.run_jobs();
    check(std::abs(look() - 0.5) < 0.01, "world: a low wall leaves half of a standing opponent to see");
    check(site.observed.empty(), "world: somebody seen once at a wall may only be passing");

    contact.last_seen = 10.4;
    s.begin(10.4);
    s.watch_opponent(kSoldier, 1, contact, true);
    site.run_jobs();
    contact.visible = false;
    s.begin(11);
    s.watch_opponent(kSoldier, 1, contact, true);
    site.run_jobs();
    check(look() == 1 && s.looks().empty(), "world: out of sight nothing is claimed about how much shows");
    check(count("cover_low") == 1 && site.observed.size() == 1 && site.observed[0].by == KnownBy::inferred &&
              site.observed[0].player == kOpponent && site.observed[0].squad == 1 &&
              site.observed[0].confidence == 0.8 && site.observed[0].position.x == 382,
          "world: whoever goes out of sight at a wall is held to be behind it, as a conclusion");

    site.places[kMate] = {700, 560, 0};
    for (int i = 0; i < 2; ++i)
    {
        s.watch_opponent(kMate, 1, contact, true);
        site.run_jobs();
    }
    check(std::count_if(site.events.begin(), site.events.end(),
                        [](const Event& event) { return event.kind == "world.opponent_cover"; }) == 2,
          "world: each soldier of a squad notices the stay himself");
    check(count("cover_low") == 1 && s.opponents().uses().size() == 2,
          "world: 2 of a squad who see the same stay report it once");
    s.watch_opponent(kMate, kNoSquad, contact, false);
    s.removed(kMate);
    site.run_jobs();
    check(s.opponents().uses().size() == 1, "world: a removed soldier watches nobody");

    // Running past the wall is no use of it.
    Site other;
    contact.velocity = {0, 250, 0};
    contact.visible = true;
    for (const double time : {10.0, 11.0, 12.0})
    {
        other.service.begin(time);
        contact.last_seen = time;
        other.service.watch_opponent(kSoldier, 1, contact, true);
        other.run_jobs();
    }
    check(other.observed.empty() && !other.told("world.opponent_cover"), "world: a runner holds no cover");

    Site whole;
    use_cover(whole, kSoldier, kNoSquad);
    std::vector<std::string> kinds;
    for (const Event& event : whole.events)
        if (event.kind.rfind("world.opponent_", 0) == 0)
            kinds.push_back(event.kind);
    check(kinds == std::vector<std::string>{"world.opponent_cover", "world.opponent_peek",
                                            "world.opponent_uncovered", "world.opponent_left"},
          "world: a stay is told from its start to its end, each part once");
    check(whole.observed.size() == 2 && whole.observed[0].what == "cover_low" &&
              whole.observed[0].by == KnownBy::seen && whole.observed[1].what == "peek_left",
          "world: the cover and the side he came out are handed to the knowledge");
    check(whole.service.opponents().uses().empty(), "world: a stay that ended is not kept");

    whole.service.begin(whole.service.now() + whole.service.settings().opponents.forget_seconds + 1);
    check(whole.service.looks().empty() && whole.looks[{kSoldier, kOpponent}] == 1,
          "world: an old look is taken back");
    whole.service.watch_opponent(kSoldier, 1, contact, true);
    whole.service.reset();
    whole.run_jobs();
    check(whole.service.looks().empty() && whole.service.opponents().uses().empty(),
          "world: another level starts without opponents");
}

void throw_tests()
{
    Problems problems;
    const WorldSettings settings = shipped(problems);
    const auto frag = settings.projectiles.find("frag");
    if (frag == settings.projectiles.end())
        return;
    const Projectile& grenade = frag->second;
    const Vec3 hand{200, 1800, 60}, target{1200, 1800, 0};
    const auto solve = [&](TraceSource& rays, const Vec3& to, const Projectile& what,
                           const std::vector<Friend>& friends) {
        return solve_throw(rays, hand, to, 0, what, settings.body, friends, settings.throwing, kSoldier, {});
    };
    BoxRays open_ground(std::vector<Box>{});
    const Throw flat_one = solve(open_ground, target, grenade, {});
    check(flat_one.found && distance(flat_one.landing, target) < 16, "world: a throw over open ground lands there");
    check(flat_one.seconds < 1, "world: with nothing in the way the flat quick throw is taken");
    check(length(flat_one.velocity) <= grenade.speed + 1, "world: no throw is faster than the hand");
    check(near_to(flat_one.burst_seconds, grenade.fuse, 0.1f), "world: a grenade bursts when its fuse ends");

    BoxRays walled(std::vector<Box>{{{690, 1000, 0}, {706, 2600, 200}}});
    const Throw high = solve(walled, target, grenade, {});
    check(high.found && high.seconds > flat_one.seconds, "world: a wall on the way asks for a higher throw");
    bool free_way = high.found;
    for (std::size_t i = 1; i < high.points.size(); ++i)
        free_way = free_way && !(high.points[i - 1].x < 690 && high.points[i].x > 706 && high.points[i].z < 200);
    check(free_way, "world: no throw goes through a wall");

    BoxRays solid(std::vector<Box>{{{1000, 1600, 0}, {1400, 2000, 600}}});
    const Throw into = solve(solid, target, grenade, {});
    check(!into.found && into.reason == "blocked", "world: nothing is thrown into a closed place");
    const Throw far_away = solve(open_ground, {90000, 1800, 0}, grenade, {});
    check(!far_away.found && far_away.reason == "reach", "world: a target out of reach is refused");

    Projectile impact = grenade;
    impact.fuse = 0;
    const Throw at_friend = solve(open_ground, target, impact, {{kSoldier + 1, target}});
    check(!at_friend.found && at_friend.reason.rfind("friend", 0) == 0, "world: no throw onto a teammate");
    const Throw near_friend = solve(open_ground, target, grenade, {{kSoldier + 1, target}});
    check(!near_friend.found || distance(near_friend.burst, target) > grenade.outer_radius,
          "world: a throw that is allowed bursts out of reach of every teammate");

    const spatial::Prediction lying =
        predict(open_ground, {200, 1800, 5}, {}, grenade, 1, settings.throwing, kNoHandle);
    check(distance_2d(lying.burst, hand) < 1 && near_to(lying.seconds, 1, 0.05f),
          "world: a grenade that lies still bursts where it is");
}

// The hand of a game NPC: 1 arc per point, and off a wall when that one is blocked.
void toss_tests()
{
    Problems problems;
    const WorldSettings settings = shipped(problems);
    const auto frag = settings.projectiles.find("frag"), sticky = settings.projectiles.find("sticky");
    check(frag != settings.projectiles.end() && sticky != settings.projectiles.end(),
          "world: the shipped settings know how a frag and a sticky grenade fly");
    if (frag == settings.projectiles.end() || sticky == settings.projectiles.end())
        return;
    const auto toss = [&](TraceSource& rays, const Vec3& from, const Vec3& to, const Projectile& what,
                          const std::vector<Friend>& friends) {
        return solve_toss(rays, from, to, what.outer_radius, what, settings.body, friends, settings.throwing, kSoldier,
                          {});
    };
    BoxRays open_ground(std::vector<Box>{});
    const Vec3 hand{200, 1800, 60}, target{700, 1800, 0};
    const Throw plain = toss(open_ground, hand, target, frag->second, {});
    check(plain.found && !plain.banked && distance(plain.landing, target) < 16 && distance(plain.aim, target) < 16,
          "world: over open ground the game's own arc is taken");
    const float gravity = frag->second.gravity;
    check(near_to(length(plain.velocity) * length(plain.velocity), gravity * (distance(hand, plain.aim) + plain.aim.z -
                                                                             hand.z), gravity * 2),
          "world: that arc is the slowest one that gets there");

    // A roofed corridor with a corner: the opponent stands around it, only the outer wall leads there.
    const std::vector<Box> corner{{{0, 200, 0}, {600, 216, 400}},     // the inner corner's near wall
                                  {{584, 200, 0}, {600, 1000, 400}},  // and its side wall
                                  {{800, -200, 0}, {816, 1000, 400}}, // the outer wall
                                  {{0, -216, 0}, {816, -200, 400}},
                                  {{0, -216, 384}, {816, 1000, 400}}}; // the ceiling
    BoxRays around(corner);
    const Vec3 thrower{300, 0, 60}, hidden{700, 420, 0};
    const Throw banked = toss(around, thrower, hidden, frag->second, {});
    check(banked.found && banked.banked, "world: a grenade goes off a wall where the straight arc is blocked");
    if (banked.found)
    {
        check(distance(banked.burst, hidden) <= frag->second.outer_radius,
              "world: a banked throw goes off within reach of the target");
        check(distance(banked.aim, hidden) > 1 && distance(banked.aim, banked.landing) < 1,
              "world: a banked throw is aimed at the surface it comes off");
        const Throw spared = toss(around, thrower, hidden, frag->second, {{kSoldier + 1, banked.burst}});
        check(!spared.found || distance(spared.burst, banked.burst) > 1, "world: no banked throw onto a teammate");
    }
    // Into a room: off a wall although the straight arc is free, and only so when asked for that.
    BoxRays beside(std::vector<Box>{{{0, 2000, 0}, {1200, 2016, 400}}});
    const auto by = [&](TraceSource& rays, Banking bank) {
        spatial::ThrowSettings ways = settings.throwing;
        ways.bank = bank;
        return solve_toss(rays, hand, target, frag->second.outer_radius, frag->second, settings.body, {}, ways,
                          kSoldier, {});
    };
    check(by(beside, Banking::first).banked && !by(beside, Banking::blocked).banked,
          "world: a wall is used first when the thrower wants that");
    const Throw bare = by(open_ground, Banking::first);
    check(bare.found && !bare.banked && !by(open_ground, Banking::only).found,
          "world: without a wall it goes straight, or not at all");

    const Throw stuck = toss(around, thrower, hidden, sticky->second, {});
    check(!stuck.banked, "world: what sticks is never thrown off a wall");

    // Where a flight ends.
    BoxRays wall(std::vector<Box>{{{400, 1000, 0}, {416, 2600, 400}}});
    const auto end_of = [&](const char* name) {
        return predict(wall, {200, 1800, 60}, {900, 0, 100}, settings.projectiles.at(name),
                       settings.projectiles.at(name).fuse, settings.throwing, kNoHandle);
    };
    check(end_of("arc").burst.x > 390 && end_of("arc").burst.z > 20, "world: an arc grenade stays on the wall it hits");
    check(end_of("thermite").burst.z < 10 && end_of("thermite").burst.x < 390,
          "world: thermite comes off a wall and burns on the floor");
    check(end_of("sticky").burst.x > 390 && near_to(end_of("sticky").seconds, sticky->second.fuse, 0.1f),
          "world: a sticky grenade waits for its fuse where it sticks");
}

void cornered_tests()
{
    Site site;
    WorldService& s = site.service;
    const Walker man = soldier({1300, 1400, 0});
    const WayOut none = s.way_out(man, 2, {threat_at(kDoor)});
    check(!none.found && !none.open, "world: whoever has an opponent in the only doorway is cornered");
    const WayOut out = s.way_out(man, 2, {threat_at({1800, 1208, 0})});
    check(out.found && distance(out.position, man.position) >= s.settings().cornered_distance &&
              s.exposure(out.position, Stance::standing, {threat_at({1800, 1208, 0})}).seen <= 0,
          "world: an opponent behind the house leaves a way out nobody sees");
    const WayOut nobody = s.way_out(man, 2, {});
    check(!nobody.found && nobody.open, "world: without an opponent nobody is called cornered");
}

void zipline_tests()
{
    Site site;
    WorldService& s = site.service;
    spatial::Line line;
    line.id = 77;
    line.points = {{200, 200, 110}, {1900, 200, 110}};
    WorldPorts ports = site.ports();
    bool gone = false;
    ports.lines = [&line, &gone] {
        return gone ? std::vector<spatial::Line>{} : std::vector<spatial::Line>{line};
    };
    WorldService lined(site.mesh, site.rays, ports);
    lined.configure(s.settings());
    lined.begin(10);
    const auto work = [&site] {
        for (std::size_t i = 0; i < site.jobs.size(); ++i)
            for (int step = 0; step < 100 && !site.jobs[i](); ++step)
            {
            }
        site.jobs.clear();
    };
    work();
    check(lined.ziplines().size() == 2, "world: a zipline can be ridden both ways");
    Walker man = soldier({200, 200, 0});
    man.speed = 100;
    const Vec3 goal{1900, 200, 0};
    const Route walked = lined.route(man, goal, {});
    check(walked.found && std::none_of(walked.legs.begin(), walked.legs.end(),
                                       [](const Leg& leg) { return leg.ride != nullptr; }),
          "world: nobody rides who did not ask for it");
    man.rides = 1;
    const Route ridden = lined.route(man, goal, {});
    const auto ride = std::find_if(ridden.legs.begin(), ridden.legs.end(),
                                   [](const Leg& leg) { return leg.end == LegEnd::ride; });
    check(ridden.found && ridden.seconds < walked.seconds && ride != ridden.legs.end() && ride->ride->line == 77 &&
              lined.route_intact(ridden),
          "world: a faster line is taken, with its own leg");
    man.rides = 1000;
    const Route avoided = lined.route(man, goal, {});
    check(avoided.found && std::none_of(avoided.legs.begin(), avoided.legs.end(),
                                        [](const Leg& leg) { return leg.ride != nullptr; }),
          "world: a line that costs too much is left out");
    line.backward = false;
    lined.begin(12);
    work();
    check(lined.ziplines().size() == 1, "world: a line that changed is laid out again");
    gone = true;
    lined.begin(14);
    work();
    check(lined.ziplines().empty() && !lined.route_intact(ridden), "world: a line that went away is no way any more");
}

void drop_tests()
{
    Site site;
    WorldService& s = site.service;
    const Vec3 around{700, 1800, 0};
    const std::vector<spatial::DropPlace> places = s.drop_places(around, 256, 1024, {}, 2000, 32, 4);
    check(!places.empty() && std::all_of(places.begin(), places.end(), [&](const spatial::DropPlace& place) {
              const float away = distance_2d(place.position, around);
              return away >= 256 && away <= 1024 && place.seconds > 0 && s.sees(place.position + Vec3{0, 0, 60},
                                                                                place.position + Vec3{0, 0, 2000});
          }),
          "world: a place to come down has open air and lies in the band");
    check(s.drop_places(around, 256, 200, {}, 2000, 32, 4).empty(), "world: an empty band has no place");
    const std::vector<Threat> threats{threat_at({1800, 1208, 0})};
    const std::vector<spatial::DropPlace> hidden = s.drop_places(around, 256, 1024, threats, 2000, 32, 1);
    // The best without an opponent has the shortest walk. With one, only a place that is seen less can beat it.
    check(!places.empty() && hidden.size() == 1 &&
              hidden.front().seen <= s.exposure(places.front().position, Stance::standing, threats).seen,
          "world: a place out of sight counts for more");

    // Flat ground with nothing on it, all of it in view, under a sky far lower than what is asked for.
    const float far_off = 100000;
    const auto lid = [&](bool sky) {
        return Box{{-far_off, -far_off, 268}, {far_off, far_off, 300}, kNoHandle, false, sky};
    };
    const Vec3 centre{960, 960, 0};
    Site open_ground({lid(true)});
    bool unfinished = true;
    const std::vector<Threat> watcher{threat_at({960, 1500, 0})};
    const std::vector<spatial::DropPlace> seen =
        open_ground.service.drop_places(centre, 150, 900, watcher, 4096, 96, 6, &unfinished);
    check(seen.size() == 6 && !unfinished && seen.front().seen > 0.35f,
          "world: a low sky is open air and a place in view is still a place");
    Site roofed({lid(false)});
    check(roofed.service.drop_places(centre, 150, 900, {}, 4096, 96, 6, &unfinished).empty() && !unfinished,
          "world: under a roof nothing comes down");
    // Every look at the clock takes a while, so the places cannot all be weighed.
    Site slow({lid(true)});
    slow.clock_step = 0.00001;
    const std::vector<spatial::DropPlace> soon =
        slow.service.drop_places(centre, 150, 900, watcher, 4096, 96, 6, &unfinished);
    check(!soon.empty() && unfinished, "world: too little time to weigh every place still finds one");
    slow.clock_step = 0.01;
    check(slow.service.drop_places({300, 300, 0}, 150, 900, watcher, 4096, 96, 6, &unfinished).empty() && unfinished,
          "world: no time at all is told, not taken for no place");
}

void clip_place_tests()
{
    {
        // A desk in the open.
        Site site({{{600, 600, 0}, {728, 728, 40}}});
        WorldService& s = site.service;
        const Vec3 desk{664, 664, 0};
        const Walker man = soldier({300, 664, 0});
        const std::vector<spatial::ClipPlace> desks = s.clip_places(man, "console", desk, 400, {}, 2);
        check(!desks.empty() && std::all_of(desks.begin(), desks.end(), [&](const spatial::ClipPlace& place) {
                  return dot_2d(from_yaw(place.yaw), desk - place.position) > 0 &&
                         s.clip_fits("console", place.position, place.yaw);
              }),
              "world: somebody can work at a desk, facing it");
        check(desks.size() < 2 || distance(desks[0].position, desks[1].position) >= 64,
              "world: 2 places of a clip keep apart");
        check(!desks.empty() && s.clip_places(man, "console", desk, 400, {desks[0].position}, 1).size() <= 1 &&
                  s.clip_places(man, "container", desk, 400, {}, 1).empty(),
              "world: a full box is nothing to look into");
        check(s.clip_fits("roll_ahead", {1400, 1400, 0}, 0) && !s.clip_fits("roll_ahead", {500, 664, 0}, 0) &&
                  s.clip_fits("roll_back", {500, 664, 0}, 0),
              "world: a roll needs room on the side it goes to");
        check(!s.clip_place_kind("no such kind") && s.clip_places(man, "no such kind", desk, 400, {}, 1).empty(),
              "world: an unknown kind of place is refused");
    }
    {
        // 4 thin sides and nothing inside.
        Site site({{{600, 600, 0}, {728, 608, 40}},
                   {{600, 720, 0}, {728, 728, 40}},
                   {{600, 608, 0}, {608, 720, 40}},
                   {{720, 608, 0}, {728, 720, 40}}});
        check(!site.service.clip_places(soldier({300, 664, 0}), "container", {664, 664, 0}, 400, {}, 1).empty(),
              "world: an open container can be looked into");
    }
    {
        Site site({{{600, 600, 0}, {616, 900, 128}}});
        const auto corner = site.service.clip_places(soldier({400, 750, 0}), "corner_right", {608, 900, 0}, 128, {}, 1);
        check(!corner.empty() && std::abs(corner.front().position.y - 900) < 64,
              "world: the end of a wall is a corner to check");
        check(site.service.clip_places(soldier({400, 750, 0}), "corner_right", {608, 750, 0}, 80, {}, 1).empty(),
              "world: the middle of a wall is none");
    }
}

void danger_tests()
{
    Site site;
    WorldService& s = site.service;
    const Vec3 at{700, 1800, 0};
    Zone zone;
    zone.id = "grenade";
    zone.kind = "grenade";
    zone.centre = zone.end = at;
    zone.inner_radius = 125;
    zone.outer_radius = 350;
    zone.damage = 100;
    zone.starts = zone.ends = 13;
    s.set_danger(zone);
    check(near_to(s.danger_at(at, 2, 2.5f, 1), 100, 0.1f) && s.danger_at(at, 2, 0, 1) == 0 &&
              s.danger_at({1700, 1800, 0}, 2, 2.5f, 1) == 0,
          "world: a danger counts at its place and at its time");
    const Escape run = s.escape(soldier(at), 2, 100, {}, {});
    check(run.action == EscapeAction::relocate || run.action == EscapeAction::cover,
          "world: somebody next to a grenade runs");
    check(run.damage < 10 && run.slack >= 0 && distance_2d(run.position, at) > 250 && run.zone == "grenade",
          "world: the run ends in time and out of reach");
    check(s.escape(soldier({1700, 1800, 0}), 2, 100, {}, {}).action == EscapeAction::none,
          "world: nobody flees from what does not reach them");
    zone.team = 2;
    s.set_danger(zone);
    check(s.dangers().size() == 1 && s.danger_at(at, 2, 2.5f, 1) == 0 && s.danger_at(at, 3, 2.5f, 1) > 0,
          "world: a danger spares the team it belongs to");

    Zone smoke;
    smoke.id = "smoke";
    smoke.kind = "smoke";
    smoke.centre = smoke.end = {250, 1800, 60};
    smoke.outer_radius = 100;
    smoke.blocks_sight = true;
    smoke.starts = 10;
    smoke.ends = 15;
    s.set_danger(smoke);
    const Vec3 eye{100, 1800, 60}, seen{500, 1800, 60};
    check(!s.sees(eye, seen) && s.can_hit(eye, seen), "world: smoke stops eyes and no bullet");
    s.begin(16);
    check(s.sees(eye, seen) && s.dangers().empty() && site.told("world.danger_removed"),
          "world: smoke and dangers end by themselves");

    check(s.add_influence("threat", 3, at, 0, 10) && near_to(s.influence("threat", 3, at), 10, 0.01f),
          "world: influence lies where it was added");
    s.begin(24);
    check(s.influence("threat", 3, at) > 0 && s.influence("threat", 3, at) < 9, "world: influence fades");
    check(!s.add_influence("no such layer", 3, at, 0, 10), "world: an unknown layer is refused");
}

void claim_tests()
{
    Site site;
    WorldService& s = site.service;
    const Claim a = s.claim_spot({700, 500, 0}, 64), b = s.claim_spot({720, 500, 0}, 64);
    const Claim c = s.claim_spot({1500, 200, 0}, 64);
    check(a.id != b.id && s.conflict(a, b) && !s.conflict(a, c), "world: 2 people do not take the same place");
    const Claim lane = s.claim_lane({500, 500, 55}, {900, 500, 55}, 16);
    const Claim over = s.claim_lane({500, 500, 327}, {900, 500, 327}, 16);
    check(!s.conflict(a, over) && !s.conflict(over, a), "world: a line of fire 1 floor higher is in nobody's way");
    const Claim cross = s.claim_lane({700, 300, 55}, {700, 700, 55}, 16);
    check(s.conflict(a, lane) && s.conflict(lane, a) && !s.conflict(c, lane) && !s.conflict(lane, cross),
          "world: nobody stands in a line of fire, and lines of fire may cross");
    const Route way = s.route(soldier(kSoldierAt), kInRoom, {});
    check(s.conflict(s.claim_way(way, 10, 2), s.claim_way(way, 11, 2)) &&
              !s.conflict(s.claim_way(way, 10, 2), s.claim_way(way, 1000, 2)),
          "world: 2 people take the same way only one after the other");
}

Route plain_route(WorldService& s, Handle who, const Vec3& from, const Vec3& to)
{
    Walker walker;
    walker.who = who;
    walker.position = from;
    RouteWish wish;
    wish.cover_stops = false;
    return s.route(walker, to, wish);
}

// Where the opponent of these tests is seen.
std::vector<Believed> seen_opponent()
{
    Believed one;
    one.who = kOpponent;
    one.places = {{kOpponentAt, 1}};
    one.seen = true;
    return {one};
}

// What a soldier's own decisions lay on the ground, and that it changes what he is told to do.
void feed_tests()
{
    Site site;
    WorldService& s = site.service;
    site.places[kMate] = {700, 480, 0};
    const Route before = plain_route(s, kSoldier, kSoldierAt, kInRoom);
    check(s.think(kSoldier, 1, 0), "world: a squad that told nothing yet is asked");
    s.feed_opponents(kSoldier, 1, seen_opponent());
    site.run_jobs();
    check(!s.think(kSoldier, 1, 0), "world: a squad is not asked again at once");
    const std::vector<int> sides = s.layers().sides("threat");
    Place at_opponent;
    check(sides.size() == 1 && sides[0] < 0 && s.ground(kOpponentAt, at_opponent) &&
              s.layers().value("threat", sides[0], at_opponent.polygon) > 0.5f,
          "world: an opponent threatens the ground he stands on, for this squad only");
    check(s.influence("traffic", 2, kOpponentAt) > 0 && s.influence("strength", 2, kSoldierAt) > 0,
          "world: where opponents walk and where the team is strong is noted");
    const Route after = plain_route(s, kSoldier, kSoldierAt, kInRoom);
    check(before.found && after.found && after.cost > before.cost + 0.01f,
          "world: threatened ground costs on a way without anybody asking for it");
    Site calm;
    calm.service.feed_opponents(kSoldier, 1, {});
    calm.run_jobs();
    check(calm.service.layers().sides("threat").empty(), "world: without opponents there is no threat");

    check(!site.idle.empty(), "world: unknown lines of sight wait for spare time");
    site.run_all();
    check(s.known_sights() > 0, "world: lines of sight are learned in spare time");
    s.begin(12);
    check(s.think(kSoldier, 1, 0), "world: a squad is asked again after a while");

    // Cover.
    const CoverAnswer first = s.cover(soldier(kSoldierAt), cover_query(), 0);
    check(!first.best.empty(), "world: there is cover on threatened ground");
    if (first.best.empty())
        return;
    const CoverSpot spot = first.best.front().spot;
    const auto score = [&] {
        const CoverAnswer answer = s.cover(soldier(kSoldierAt), cover_query(), 0);
        for (const CoverChoice& choice : answer.best)
            if (choice.spot.id == spot.id)
                return choice.score;
        return 0.0f;
    };
    const float liked = score();
    const float full = s.settings().layer_uses.at("losses").full;
    s.layers().add("losses", 2, spot.polygon, full);
    check(score() < liked, "world: cover on ground where teammates died is worth less");
    s.layers().clear("losses");
    check(near_to(score(), liked, 0.001f), "world: and as much as before when that is forgotten");
    if (const NavPolygon* const polygon = s.nav().polygon(spot.polygon))
        s.visibility(polygon->centre, kSoldierAt);
    WorldSettings closed_in = s.settings();
    closed_in.openness_weight = 0;
    const float open = score();
    s.tune(closed_in);
    check(!near_to(score(), open, 0.0001f), "world: how open the ground is counts for cover");

    // What happened in the fight.
    s.note_loss(kDoor, 2);
    s.note_hit(kSoldier);
    check(s.influence("losses", 2, kDoor) > 0 && s.influence("fire", 2, kSoldierAt) > 0,
          "world: losses and hits are laid where they happened");

    // Flight.
    Site flight;
    WorldService& f = flight.service;
    const Vec3 at{700, 1800, 0};
    Zone zone;
    zone.id = "grenade";
    zone.centre = zone.end = at;
    zone.inner_radius = 125;
    zone.outer_radius = 350;
    zone.damage = 100;
    zone.starts = zone.ends = 13;
    f.set_danger(zone);
    const Escape run = f.escape(soldier(at), 2, 100, {}, {});
    f.layers().add("losses", 2, run.polygon, f.settings().layer_uses.at("losses").full);
    const Escape other = f.escape(soldier(at), 2, 100, {}, {});
    check(run.action != EscapeAction::none && other.action != EscapeAction::none &&
              (other.polygon != run.polygon || other.score < run.score),
          "world: a place to flee to is worth less where teammates died");
}

// An opponent whose weapon hits equally well up to `reach` and not at all beyond.
std::vector<Believed> armed_opponent(const Vec3& at, double reach)
{
    std::vector<Believed> out = seen_opponent();
    out.front().places = {{at, 1}};
    out.front().curve = {{0, 1}, {reach, 1}, {reach + 1, 0}};
    return out;
}

// How far the weapon of an opponent reaches decides which way a soldier takes.
void weapon_reach_tests()
{
    const Vec3 from{200, 1100, 0}, to{1850, 1100, 0}, opponent{1088, 1472, 0};
    const auto nearest = [&](double reach) {
        Site open{std::vector<Box>{}};
        WorldService& s = open.service;
        WorldSettings careful = s.settings();
        careful.layer_uses.at("threat").route = 20;
        s.tune(careful);
        s.feed_opponents(kSoldier, kNoSquad, armed_opponent(opponent, reach));
        open.run_jobs();
        const Route route = plain_route(s, kSoldier, from, to);
        float least = route.found ? std::numeric_limits<float>::infinity() : -1.0f;
        for (const PathStep& step_on : route.corridor)
            if (const NavPolygon* const polygon = s.nav().polygon(step_on.polygon))
                least = std::min(least, distance(polygon->centre, opponent));
        return least;
    };
    const float past_short = nearest(200), past_long = nearest(600);
    check(past_short > 200 && past_short < 600, "world: a short weapon far off changes no way");
    check(past_long > 600, "world: the way leads around the reach of a long weapon");
}

void front_tests()
{
    const Vec3 own{1400, 1000, 0}, opponent{640, 1000, 0};
    const auto closest = [&](bool with_mate) {
        Site open{std::vector<Box>{}};
        WorldService& s = open.service;
        open.places[kSoldier] = own;
        s.think(kSoldier, 1, 0);
        if (with_mate)
        {
            open.places[kMate] = {1400, 1040, 0};
            s.think(kMate, 1, 0);
        }
        s.feed_opponents(kSoldier, 1, armed_opponent(opponent, 600));
        open.run_jobs();
        float least = std::numeric_limits<float>::infinity();
        for (const FrontPlace& place : s.front(kSoldier))
            least = std::min(least, distance(place.position, opponent));
        FrontPlace crossing;
        check(s.front_crossing(kSoldier, plain_route(s, kSoldier, own, opponent), crossing) &&
                  crossing.margin() > 0 && crossing.enemy_beyond >= crossing.own_beyond,
              "world: a way to the opponent crosses the front");
        check(!s.front_crossing(kSoldier, plain_route(s, kSoldier, own, {1900, 1000, 0}), crossing),
              "world: a way to the rear does not");
        return least;
    };
    const float alone = closest(false), together = closest(true);
    check(alone < 100000 && together < alone, "world: the front moves forward with the strength behind it");
}

void search_tests()
{
    Site site;
    WorldService& s = site.service;
    SearchAnswer got;
    int answers = 0;
    const auto done = [&](const SearchAnswer& answer) {
        got = answer;
        ++answers;
    };
    SearchAsk ask;
    ask.walker = soldier(kSoldierAt);
    ask.to = kInRoom;
    ask.wish.threats = {threat_at(kOpponentAt)};
    ask.until = 20;
    const std::uint64_t ticket = s.search(ask, done);
    check(ticket != 0 && s.searching(ticket) && answers == 0, "world: a search answers later");
    check(site.items.size() == 1 && site.items[0].about == kSoldier && site.items[0].deadline == 20,
          "world: a search says for whom it is and until when");
    site.run_searches();
    const Route now = s.route(ask.walker, ask.to, ask.wish);
    check(answers == 1 && got.ticket == ticket && got.routes.size() == 1 && now.found &&
              near_to(got.routes[0].cost, now.cost, 0.01f) && !s.searching(ticket),
          "world: a searched way is as good as one asked for at once");

    SearchAsk around = ask;
    around.kind = SearchKind::flank;
    around.to = {300, 1700, 0};
    around.half = 60;
    around.distance_low = 200;
    around.distance_high = 700;
    s.search(around, done);
    site.run_searches();
    const std::vector<Route> flanks = s.flank(around.walker, around.to, around.yaw, around.half, around.distance_low,
                                              around.distance_high, around.wish, 1);
    check(answers == 2 && got.kind == SearchKind::flank && got.routes.size() == flanks.size() &&
              (flanks.empty() || near_to(got.routes[0].cost, flanks[0].cost, 0.01f)),
          "world: a searched flank is as good as one asked for at once");

    SearchAsk ahead = ask;
    ahead.kind = SearchKind::intercept;
    ahead.walker.position = {1000, 1650, 0};
    ahead.way = {{300, 1700, 0}, {1700, 1700, 0}};
    ahead.target_speed = 100;
    s.search(ahead, done);
    site.run_searches();
    const Interception caught = s.intercept(ahead.walker, ahead.way, ahead.target_speed, ahead.lead);
    check(answers == 3 && caught.found && got.interception.found &&
              near_to(got.interception.own_seconds, caught.own_seconds, 0.01f),
          "world: a searched interception is as good as one asked for at once");

    // Nobody waits any longer, while the other thread has it.
    const std::uint64_t dropped = s.search(ask, done);
    site.run_jobs();
    check(!site.away.empty(), "world: a search works on another thread");
    s.drop_search(dropped);
    site.run_searches();
    check(answers == 3 && !s.searching(dropped), "world: a dropped search never answers");

    s.search(ask, done);
    s.begin(21);
    check(answers == 4 && got.late && got.routes.empty(), "world: a search that took too long says so");
    site.run_searches();
    check(answers == 4, "world: and answers only once");
}

// Whom a job serves and when it is too late for it.
void item_tests()
{
    Site site;
    WorldService& s = site.service;
    s.feed_opponents(kSoldier, 1, seen_opponent());
    check(site.items.size() == 1 && site.items[0].about == 1 &&
              std::abs(site.items[0].deadline - (10 + s.settings().feeds.seconds)) < 0.001,
          "world: the picture of a squad is due before the next one");
    s.think(kSoldier, 1, 0);
    Zone zone;
    zone.id = "grenade";
    zone.centre = zone.end = kSoldierAt;
    zone.inner_radius = 125;
    zone.outer_radius = 350;
    zone.damage = 100;
    zone.starts = zone.ends = 13;
    s.set_danger(zone);
    s.prepare(kSoldierAt, 300);
    check(std::any_of(site.items.begin(), site.items.end(),
                      [](const Item& one) { return one.about == 1 && one.deadline == 13; }),
          "world: ground a danger lands on is worked out before it lands");
}

void mirror_tests()
{
    Site site;
    WorldService& s = site.service;
    check(s.danger_row("mp_weapon_frag_grenade").kind == "grenade" &&
              s.danger_row("mp_weapon_thermite_grenade").kind == "fire" &&
              s.danger_row("a new weapon").kind == "blast" &&
              s.danger_row("mp_weapon_grenade_gas").kind == "gas" &&
              s.danger_row("mp_weapon_grenade_bangalore").kind == "smoke",
          "world: the weapon tells the kind of a danger");
    check(s.thrown_by(kSoldier) == "frag" && s.thrown_by(kStranger).empty(),
          "world: an NPC's own grenade weapon tells what he throws");
    GameDanger grenade;
    grenade.id = "game:1";
    grenade.source = kOpponent;
    grenade.position = {700, 1800, 60};
    grenade.velocity = {600, 0, 0};
    grenade.radius = 350;
    grenade.created = 10;
    grenade.weapon = "mp_weapon_frag_grenade";
    s.mirror_dangers({grenade});
    check(s.dangers().size() == 1 && s.dangers()[0].kind == "grenade" && s.dangers()[0].damage > 0,
          "world: a danger the game tells about keeps its real kind");
    if (s.dangers().size() != 1)
        return;
    const Zone told = s.dangers()[0];
    const Projectile* const kind = s.projectile("frag");
    check(kind && told.centre.x > 800 && near_to(static_cast<float>(told.starts), 10 + kind->fuse, 0.2f),
          "world: a flying grenade is a danger where and when it will burst");
    s.begin(11);
    check(s.influence("danger", 0, told.centre) > 0, "world: a danger is laid on the ground");

    s.begin(11.1);
    grenade.position = {500, 1800, 60};
    grenade.velocity = {-600, 0, 0};
    s.mirror_dangers({grenade});
    check(s.dangers().size() == 1 && s.dangers()[0].centre.x < 500, "world: a grenade that bounced is foretold again");
    const Zone turned_back = s.dangers()[0];
    s.begin(11.15);
    const float since = 0.05f;
    grenade.position = {500 - 600 * since, 1800, 60 - 0.5f * (kind ? kind->gravity : 0) * since * since};
    s.mirror_dangers({grenade});
    check(s.dangers()[0].centre.x == turned_back.centre.x, "world: nothing is told again while it flies as foretold");
    s.mirror_dangers({});
    check(s.dangers().empty() && site.told("world.danger_removed"), "world: what the game forgets is no danger");
    check(!site.told("world.grenade_thrown"), "world: a grenade no NPC threw is not told as thrown by one");
    grenade.id = "game:2";
    grenade.source = kSoldier;
    s.mirror_dangers({grenade});
    check(site.told("world.grenade_thrown") && s.grenade_at("game:2") == "frag" && s.grenade_of(kSoldier) == "frag" &&
              s.grenade_of(kStranger).empty(),
          "world: a soldier's own grenade is told, with what soldiers call it");
}

void noted_claim_tests()
{
    Site site;
    WorldService& s = site.service;
    const Vec3 left{500, 800, 0}, right{900, 800, 0};
    site.places[kMate] = left;
    const float free_cost = plain_route(s, kMate, left, right).cost;
    const float own_cost = plain_route(s, kSoldier, left, right).cost;
    const float their_cost = plain_route(s, kOpponent, left, right).cost;
    s.note_aim(kSoldier, {700, 1100, 60});
    const std::vector<NotedClaim> held = s.noted_claims(kSoldier);
    check(held.size() == 1 && held[0].claim.kind == ClaimKind::lane, "world: whoever aims holds his line of fire");
    check(plain_route(s, kMate, left, right).cost > free_cost + 0.01f,
          "world: a teammate's line of fire costs on a way");
    check(near_to(plain_route(s, kSoldier, left, right).cost, own_cost, 0.01f) &&
              near_to(plain_route(s, kOpponent, left, right).cost, their_cost, 0.01f),
          "world: it costs neither the shooter nor his opponents");
    s.begin(10 + s.settings().claims.lane_hold + 1.0);
    check(s.noted_claims(kSoldier).empty() && near_to(plain_route(s, kMate, left, right).cost, free_cost, 0.01f),
          "world: a line of fire is free again after a moment");

    // Nobody is sent to the place a teammate has.
    const CoverAnswer answer = s.cover(soldier(kSoldierAt), cover_query(), 1);
    if (!answer.best.empty())
    {
        const Vec3 taken = answer.best[0].spot.position;
        s.note_claim(kMate, s.claim_spot(taken, 64), 0);
        const CoverAnswer other = s.cover(soldier(kSoldierAt), cover_query(), 0);
        check(std::none_of(other.best.begin(), other.best.end(),
                           [&](const CoverChoice& one) { return distance(one.spot.position, taken) < 32; }),
              "world: a place a teammate holds is not offered");
        s.drop_claims(kMate);
        check(s.noted_claims(kMate).empty(), "world: claims are let go");
    }
}

void corridor_tests()
{
    Site site;
    WorldService& s = site.service;
    const Vec3 near_by{700, 480, 0};
    site.places[kMate] = near_by;
    const float free_cost = plain_route(s, kMate, near_by, kInRoom).cost;
    const Route route = plain_route(s, kSoldier, kSoldierAt, kInRoom);
    if (route.legs.empty() || route.legs.front().corridor.size() < 5)
    {
        check(false, "world: a way to follow is found");
        return;
    }
    check(s.follow_corridor(kSoldier, route.legs.front()), "world: a way is followed");
    const std::vector<NotedClaim> held = s.noted_claims(kSoldier);
    check(std::any_of(held.begin(), held.end(),
                      [](const NotedClaim& one) { return one.claim.kind == ClaimKind::way; }),
          "world: whoever follows a way holds it");
    check(plain_route(s, kMate, near_by, kInRoom).cost > free_cost + 0.01f,
          "world: a teammate's way at the same time costs");

    const PolyKey gone = route.legs.front().corridor[2].polygon;
    site.mesh.take_out(gone);
    s.begin(10.1);
    check(!site.away.empty(), "world: a broken way is searched again on another thread");
    site.run_background();
    Leg now;
    check(site.told("world.corridor_repaired") && s.followed(kSoldier, now) &&
              std::none_of(now.corridor.begin(), now.corridor.end(),
                           [&](const PathStep& one) { return one.polygon == gone; }),
          "world: a broken way is repaired around the hole");

    Place door;
    check(s.ground(kDoor, door), "world: the doorway is walkable");
    site.mesh.take_out(door.polygon);
    s.begin(10.2);
    site.run_background();
    check(site.told("world.corridor_lost") && !s.followed(kSoldier, now) && site.following.empty() &&
              s.noted_claims(kSoldier).empty(),
          "world: a way that cannot be repaired is given up and told");

    // An answer for a way that is no longer wanted.
    Site late;
    const Route other = plain_route(late.service, kSoldier, kSoldierAt, kInRoom);
    late.service.follow_corridor(kSoldier, other.legs.front());
    late.mesh.take_out(other.legs.front().corridor[2].polygon);
    late.service.begin(10.1);
    late.service.unfollow(kSoldier);
    late.run_background();
    check(!late.told("world.corridor_repaired") && late.following.empty(),
          "world: a late answer does not bring a dropped way back");
}

const Box kGateBox{{1020, 1160, 0}, {1028, 1256, 128}, kGate, false};

void door_tests()
{
    Site site;
    WorldService& s = site.service;
    s.prepare(kDoor, 400);
    site.run_jobs();
    const Vec3 corner{1208, 1000, 0};
    SoundPath sound;
    check(s.sound_path(kInRoom, kOutside, sound) && sound.direct && sound.heard_from.x == kInRoom.x &&
              near_to(sound.length, distance(kInRoom, kOutside), 0.1f),
          "world: through an open doorway a sound comes straight");
    check(s.sound_path(corner, kSoldierAt, sound) && !sound.direct && sound.length > distance(corner, kSoldierAt) &&
              distance_2d(sound.heard_from, kDoor) < 80,
          "world: a sound from behind a wall is heard from the doorway");
    const Route around = plain_route(s, kSoldier, corner, kSoldierAt);
    bool twice = !around.found || around.legs.empty();
    if (!twice)
    {
        const std::vector<Vec3>& line = around.legs.back().points;
        for (std::size_t i = 1; i < line.size(); ++i)
            twice = twice || distance(line[i - 1], line[i]) < 0.01f;
        twice = twice || line.size() < 3 || distance_2d(line[line.size() - 2], kDoor) >= 80;
    }
    check(!twice, "world: no point of a way comes twice, the one before the last is its last bend");
    const float open_length = sound.length;
    const float open_cost = plain_route(s, kSoldier, kSoldierAt, kInRoom).cost;

    site.rays.add(kGateBox);
    s.think(kSoldier, kNoSquad, 0);
    site.run_jobs();
    check(site.told("world.passage_closed") && s.closed_passages().size() == 1 &&
              s.closed_passages().begin()->second.by == kGate,
          "world: a door that closes is noticed");
    check(plain_route(s, kSoldier, kSoldierAt, kInRoom).cost > open_cost + s.settings().doors.open_seconds - 0.01f,
          "world: a closed door costs the time to open it");
    check(s.sound_path(corner, kSoldierAt, sound) &&
              near_to(sound.length, open_length + s.settings().doors.sound_length, 1),
          "world: a closed door makes the way of a sound longer");
    check(s.sound_path(kInRoom, kOutside, sound) && !sound.direct, "world: nothing is heard straight through a door");
    bool marked = false;
    for (const Passage& passage : s.terrain(kDoor, 600).passages)
        marked = marked || passage.closed;
    check(marked, "world: the regions know the closed doorway");

    site.rays.remove(kGate);
    s.begin(11);
    s.think(kSoldier, kNoSquad, 0);
    site.run_jobs();
    check(site.told("world.passage_opened") && s.closed_passages().empty() &&
              near_to(plain_route(s, kSoldier, kSoldierAt, kInRoom).cost, open_cost, 0.01f),
          "world: an open door costs nothing again");
}

void mover_tests()
{
    std::vector<Box> boxes = town();
    boxes.push_back({{700, 1700, 0}, {760, 1760, 40}, kCart});
    Site site(boxes);
    WorldService& s = site.service;
    const Vec3 stands{730, 1730, 0};
    site.places[kCart] = stands;
    s.prepare(stands, 300);
    site.run_jobs();
    const auto spots_there = [&] {
        const Sidecar all = s.make_sidecar();
        return std::count_if(all.covers.begin(), all.covers.end(),
                             [&](const CoverSpot& spot) { return distance_2d(spot.position, stands) < 80; });
    };
    check(spots_there() > 0, "world: a cart gives cover");
    const Vec3 way{0, 250, 0};
    site.rays.move(kCart, way);
    site.places[kCart] = stands + way;
    s.begin(11);
    s.think(kSoldier, kNoSquad, 0);
    site.run_jobs();
    check(spots_there() == 0, "world: when the cart rolls away its cover is gone");
}

void shield_tests()
{
    Site site;
    WorldService& s = site.service;
    Vec3 carrier{700, 1700, 0}, shield{732, 1700, 0};
    const Vec3 way{70, 0, 0};
    site.places[kMate] = carrier;
    site.places[kShield] = shield;
    site.rays.add({{730, 1668, 0}, {734, 1732, 72}, kShield, false});
    s.think(kMate, 1, 0);
    check(s.objects().empty(), "world: a thing in front of somebody is no shield yet");
    site.rays.move(kShield, way);
    site.places[kMate] = carrier = carrier + way;
    site.places[kShield] = shield = shield + way;
    s.begin(11);
    s.think(kMate, 1, 0);
    check(s.objects().count(kShield) == 1 && s.objects().at(kShield).carrier == kMate &&
              s.objects().at(kShield).radius > 16,
          "world: a thing that comes along is a shield, with its width");

    const Vec3 behind = carrier - Vec3{60, 0, 0};
    site.places[kSoldier] = behind;
    s.think(kSoldier, 1, 0);
    CoverQuery query;
    query.centre = behind;
    query.radius = 200;
    query.threats = {threat_at({1500, 1700, 0})};
    const auto offered = [&](Handle who) {
        Walker walker;
        walker.who = who;
        walker.position = behind;
        const CoverAnswer answer = s.cover(walker, query, 0);
        return std::any_of(answer.best.begin(), answer.best.end(), [&](const CoverChoice& one) {
            return one.spot.entity == kShield && one.spot.position.x < shield.x;
        });
    };
    check(offered(kSoldier), "world: the place behind a teammate's shield is cover");
    check(!offered(kOpponent), "world: it is none for the other side");

    site.rays.remove(kShield);
    site.places.erase(kShield);
    s.begin(12);
    check(s.objects().empty() && !offered(kSoldier), "world: a shield that is gone covers nobody");
}

void aim_tests()
{
    Site site;
    WorldService& s = site.service;
    const Vec3 eye{100, 528, 60}, behind{434, 528, 0};
    Vec3 at;
    double share = 0;
    check(s.visible_part(eye, behind, Stance::standing, at, share) && share > 0 && share < 1 && at.z > 40 &&
              s.can_hit(eye, at),
          "world: over a low wall the part that shows is aimed at");
    check(!s.visible_part(eye, behind, Stance::crouched, at, share), "world: there is nothing to aim at behind a wall");
    check(s.visible_part(eye, {200, 900, 0}, Stance::standing, at, share) && share > 0.99,
          "world: in the open all of a body shows");
}

void survey_tests()
{
    Site made;
    WorldService& s = made.service;
    s.think(kSoldier, kNoSquad, 0);
    check(made.idle.empty(), "world: a level without a name is not kept in a file");
    s.set_level("mp_test");
    const std::string name = s.made_sidecar_name();
    s.think(kSoldier, kNoSquad, 0);
    check(made.idle.size() == 1 && !s.surveyed(), "world: the level is worked out in spare time");
    made.run_all();
    check(s.surveyed() && made.told("world.survey_done") && made.told("world.sidecar_written") &&
              made.files.count(name) == 1,
          "world: the whole level ends up in a file");
    check(name.rfind(s.settings().survey.folder + "/", 0) == 0, "world: that file lies in the folder of world.json");

    Site again;
    std::string error;
    again.files = made.files;
    again.service.set_level("mp_test");
    check(again.service.load_sidecar(name, error) && again.service.surveyed() &&
              again.service.known_spots() == s.known_spots(),
          "world: the next time the file is all that is needed");
    again.service.think(kSoldier, kNoSquad, 0);
    check(again.idle.empty(), "world: nothing is worked out twice");
    again.mesh.touch();
    again.service.begin(11);
    check(!again.service.surveyed(), "world: a changed mesh is worked out again");

    // A file that came with the level is never replaced.
    Site part;
    part.service.prepare(kDoor, 300);
    part.run_jobs();
    Site shipped_file;
    shipped_file.files[kFile] = write_sidecar(part.service.make_sidecar());
    shipped_file.service.set_level("mp_test");
    check(shipped_file.service.load_sidecar(kFile, error), "world: a file of a part of the level is used");
    shipped_file.service.think(kSoldier, kNoSquad, 0);
    shipped_file.run_all();
    check(shipped_file.service.surveyed() && shipped_file.files.size() == 1,
          "world: no second file is written next to one that came with the level");

    Site full;
    full.disk_full = true;
    full.service.set_level("mp_test");
    full.service.think(kSoldier, kNoSquad, 0);
    full.run_all();
    check(full.told("world.sidecar_failed") && !full.told("world.sidecar_written"),
          "world: a file that cannot be written is told");
}

void file_tests()
{
    Site made;
    made.service.prepare(kDoor, 1500);
    check(!made.service.areas().empty() && !made.jobs.empty(), "world: an area is prepared by a job");
    made.run_jobs();
    check(made.service.areas().front().state == AreaState::ready && made.told("world.area_ready"),
          "world: a prepared area gets ready");
    const std::string bytes = write_sidecar(made.service.make_sidecar());
    Sidecar back;
    std::string error;
    check(read_sidecar(bytes, back, error) && back.covers.size() == made.service.known_spots(),
          "world: a spatial file holds every spot");

    Site used;
    used.files[kFile] = bytes;
    check(used.service.load_sidecar(kFile, error) && used.service.sidecar_name() == kFile &&
              used.service.known_spots() == back.covers.size(),
          "world: a spatial file is used");
    const CoverAnswer answer = used.service.cover(soldier(kSoldierAt), cover_query(), 1);
    check(!answer.best.empty() && answer.best[0].hidden.hittable == 0, "world: spots of a file are good cover");

    Site broken;
    std::string damaged = bytes;
    damaged[damaged.size() / 2] = static_cast<char>(damaged[damaged.size() / 2] ^ 0x55);
    broken.files["short"] = bytes.substr(0, bytes.size() / 2);
    broken.files["other"] = "not a spatial file";
    broken.files["damaged"] = damaged;
    bool refused = true;
    for (const char* const name : {"short", "other", "missing"})
    {
        error.clear();
        refused = refused && !broken.service.load_sidecar(name, error) && !error.empty();
    }
    check(refused && broken.service.sidecar_name().empty(), "world: a broken or missing file is refused with a reason");
    error.clear();
    check(broken.service.load_sidecar("damaged", error) || !error.empty(),
          "world: a damaged file is either refused with a reason or only loses spots");

    // The mesh changed: what was known is looked at again.
    const std::uint64_t before = used.service.revision();
    used.mesh.touch();
    used.service.begin(11);
    check(used.service.revision() > before && used.told("world.changed"), "world: a changed mesh makes plans old");
    used.loaded = false;
    check(!used.service.ready() && used.service.cover(soldier(kSoldierAt), cover_query(), 1).best.empty(),
          "world: without a mesh nothing is found");
}

using Kind = Value::Kind;

Value table_of(std::initializer_list<std::pair<const char*, Value>> members)
{
    Value out = Value::object();
    for (const auto& [name, value] : members)
        out.set(name, value);
    return out;
}

Value list_with(std::initializer_list<Value> items)
{
    Value out = Value::array();
    for (const Value& item : items)
        out.add(item);
    return out;
}

// What a script does, with a note of everything it touched.
struct Script
{
    Registry registry;
    std::set<std::string> read, written, called;

    Value get(const std::string& name)
    {
        Value out;
        std::string error;
        if (registry.get(name, kSoldier, out, error))
            read.insert(name);
        else
            check(false, (name + " can be read: " + error).c_str());
        return out;
    }
    void set(const std::string& name, const Value& value, const std::function<bool(const Value&)>& good)
    {
        std::string error;
        const bool taken = registry.set(name, kSoldier, value, error);
        const Value back = get(name);
        check(taken && good(back), (name + " is set and read back" + (error.empty() ? "" : ": " + error)).c_str());
        written.insert(name);
    }
    void refuse(const std::string& name, const Value& value)
    {
        std::string error;
        const bool taken = registry.set(name, kSoldier, value, error);
        check(!taken && !error.empty(), (name + " refuses a wrong value with a reason").c_str());
    }
    Value call(const std::string& name, const Value& args)
    {
        Value out;
        std::string error;
        const bool done = registry.call(name, args, out, error);
        check(done, (name + " is called" + (error.empty() ? "" : ": " + error)).c_str());
        called.insert(name);
        return out;
    }
    void refuse_call(const std::string& name, const Value& args)
    {
        Value out;
        std::string error;
        check(!registry.call(name, args, out, error) && !error.empty(),
              (name + " refuses wrong parameters with a reason").c_str());
    }
};

double member(const Value& table, const char* name)
{
    return table.number_or(name, std::numeric_limits<double>::quiet_NaN());
}

void property_tests(Script& script, Site& site, const Value& spot)
{
    WorldService& s = site.service;
    const Value at = Value::vec({700, 1800, 0});
    const auto is = [](double wanted) {
        return [wanted](const Value& back) { return back.kind == Kind::number && back.number == wanted; };
    };
    const auto one_row = [](const char* name, double wanted) {
        return [name, wanted](const Value& back) {
            return back.list.size() == 1 && std::abs(member(back.list[0], name) - wanted) < 0.001;
        };
    };
    check(script.get("world.ready").boolean, "world.ready tells that a mesh is loaded");
    check(script.get("world.mesh_revision").number == 1, "world.mesh_revision is the mesh's own");
    script.refuse("world.ready", Value::flag(false));
    script.refuse("world.mesh_revision", Value::num(5));

    const double revision = script.get("world.revision").number + 100;
    script.set("world.revision", Value::num(revision),
               [&](const Value& back) { return back.number >= revision; });
    script.refuse("world.revision", Value::num(0));
    script.set("world.areas", list_with({table_of({{"position", at}, {"radius", Value::num(200)}})}),
               one_row("radius", 200));
    script.refuse("world.areas", list_with({table_of({{"radius", Value::num(200)}})}));
    script.set("world.dangers",
               list_with({table_of({{"id", Value::str("fire")},
                                    {"position", at},
                                    {"radius", Value::num(80)},
                                    {"damage", Value::num(12)},
                                    {"lasting", Value::flag(true)},
                                    {"seconds", Value::num(30)}})}),
               [](const Value& back) {
                   return back.list.size() == 1 && back.list[0].text_or("id", "") == "fire" &&
                          member(back.list[0], "damage") == 12 && back.list[0].flag_or("lasting", false);
               });
    script.refuse("world.dangers", list_with({table_of({{"position", at}})}));
    script.set("world.compromised",
               list_with({table_of({{"spot", Value::str("123")}, {"seconds", Value::num(5)}})}), one_row("seconds", 5));
    script.refuse("world.compromised",
                  list_with({table_of({{"spot", Value::str("123")}, {"seconds", Value::num(0)}})}));
    script.set("world.objects",
               list_with({table_of({{"entity", Value::ent(kCrate)}, {"radius", Value::num(32)}})}),
               one_row("radius", 32));
    script.refuse("world.objects",
                  list_with({table_of({{"entity", Value::ent(kStranger)}, {"radius", Value::num(32)}})}));
    const auto on_layer = [&](const char* layer) {
        return table_of({{layer, list_with({table_of({{"position", at},
                                                      {"side", Value::num(3)},
                                                      {"amount", Value::num(4)}})})}});
    };
    script.set("world.influence", on_layer("fire"), [&](const Value& back) {
        const Value* const cells = back.get("fire");
        return cells && one_row("amount", 4)(*cells);
    });
    script.refuse("world.influence", on_layer("no such layer"));
    const auto radius_is = [](double wanted) {
        return [wanted](const Value& back) { return member(back, "radius") == wanted; };
    };
    const double radius = member(script.get("world.body"), "radius");
    script.set("world.body", table_of({{"radius", Value::num(20)}}), radius_is(20));
    script.set("world.body", table_of({{"radius", Value::num(radius)}}), radius_is(radius));
    script.refuse("world.body", table_of({{"radius", Value::num(0)}}));

    s.prepare(kSoldierAt, 600);
    site.run_jobs();
    site.files[kFile] = write_sidecar(s.make_sidecar());
    script.set("world.sidecar", Value::str(kFile), [](const Value& back) { return back.text == kFile; });
    script.refuse("world.sidecar", Value::str("missing"));
    script.set("world.sidecar", Value::str(""), [](const Value& back) { return back.text.empty(); });
    script.set("world.spots", Value::num(0), is(0));
    script.refuse("world.spots", Value::num(3));
    s.visibility(kSoldierAt, kOutside);
    check(script.get("world.sight_pairs").number > 0, "world.sight_pairs counts what was looked at");
    script.set("world.sight_pairs", Value::num(0), is(0));
    script.refuse("world.sight_pairs", Value::num(3));
    script.set("world.rays", Value::num(40), is(40));
    script.refuse("world.rays", Value::num(-1));
    script.set("world.queries", Value::num(50), is(50));
    script.refuse("world.queries", Value::num(-1));
    const double claims = script.get("world.claims").number + 10;
    script.set("world.claims", Value::num(claims), is(claims));
    script.refuse("world.claims", Value::num(0));

    // What the plugin does by itself.
    const auto number_is = [](const char* name, double wanted) {
        return [name, wanted](const Value& back) { return std::abs(member(back, name) - wanted) < 0.001; };
    };
    const std::pair<const char*, const char*> parts[] = {{"world.feeds", "loss_amount"},
                                                         {"world.claim_costs", "lane_seconds"},
                                                         {"world.doors", "open_seconds"},
                                                         {"world.shields", "moved"},
                                                         {"world.work_shares", "cover_flood"},
                                                         {"world.survey", "write_seconds"}};
    for (const auto& [name, number] : parts)
    {
        const double shipped_number = member(script.get(name), number);
        script.set(name, table_of({{number, Value::num(shipped_number / 2)}}), number_is(number, shipped_number / 2));
        script.set(name, table_of({{number, Value::num(shipped_number)}}), number_is(number, shipped_number));
        script.refuse(name, table_of({{number, Value::num(-1)}}));
    }
    script.refuse("world.work_shares", table_of({{"cover_flood", Value::num(2)}}));
    for (const char* const name : {"world.ground_weight", "world.openness_weight", "world.retry_growth"})
    {
        const double shipped_number = script.get(name).number;
        script.set(name, Value::num(shipped_number + 1), is(shipped_number + 1));
        script.set(name, Value::num(shipped_number), is(shipped_number));
        script.refuse(name, Value::num(-1));
    }
    script.set("world.layer_uses", table_of({{"threat", table_of({{"route", Value::num(0.5)}})}}),
               [&](const Value& back) {
                   const Value* const threat = back.get("threat");
                   return threat && number_is("route", 0.5)(*threat) && threat->text_or("whose", "") == "group";
               });
    script.refuse("world.layer_uses", table_of({{"no such layer", table_of({{"route", Value::num(1)}})}}));
    script.refuse("world.layer_uses", table_of({{"threat", table_of({{"whose", Value::str("nobody")}})}}));
    const Value kinds = script.get("world.danger_kinds");
    script.set("world.danger_kinds",
               list_with({table_of({{"danger", Value::str("blast")}, {"damage", Value::num(5)}})}),
               one_row("damage", 5));
    script.refuse("world.danger_kinds", Value::array());
    script.set("world.danger_kinds", kinds,
               [&](const Value& back) { return back.list.size() == kinds.list.size(); });
    script.set("world.surveyed", Value::flag(false), [](const Value& back) { return !back.boolean; });
    script.refuse("world.surveyed", Value::flag(true));
    check(script.get("world.closed_passages").list.empty(), "world.closed_passages is empty while all are open");
    const Value lane = script.call("world.claim", table_of({{"claim", Value::str("lane")},
                                                            {"position", at},
                                                            {"to", Value::vec({900, 1800, 0})}}));
    script.set("world.noted_claims", list_with({table_of({{"claim", lane}, {"until", Value::num(99)}})}),
               one_row("until", 99));
    script.refuse("world.noted_claims", list_with({table_of({{"until", Value::num(99)}})}));
    script.set("world.noted_claims", Value::array(), [](const Value& back) { return back.list.empty(); });

    // Per soldier. The spots were forgotten, so they are asked for again; the same place has the same id.
    script.refuse("world.cover_state", Value::str("good"));
    s.cover(soldier(kSoldierAt), cover_query(), 1);
    script.set("world.held_cover", spot, [&](const Value& back) {
        return back.text_or("spot", "none") == std::string_view(spot.text);
    });
    check(site.held.count(kSoldier) == 1, "world.held_cover reaches the game");
    script.refuse("world.held_cover", Value::str("not a number"));
    script.refuse("world.held_cover", Value::str("1"));
    script.set("world.cover_state", Value::str("exposed"), [](const Value& back) { return back.text == "exposed"; });
    CoverSpot held;
    Handle by = kNoHandle;
    check(s.held_cover(kSoldier, held) && s.test_cover(kSoldier, held, {}, by) == CoverState::exposed,
          "world.cover_state set by script is what the soldier finds");
    script.set("world.cover_state", Value::str("good"), [](const Value& back) { return back.text == "good"; });
    script.refuse("world.cover_state", Value::str("turned"));
    script.set("world.held_cover", Value{}, [](const Value& back) { return back.kind == Kind::none; });
    script.set("world.corridor", Value::vec(kInRoom), [](const Value& back) { return back.kind == Kind::table; });
    check(site.following.count(kSoldier) == 1, "world.corridor reaches the game");
    script.refuse("world.corridor", Value::vec(kNowhere));
    script.refuse("world.corridor", Value::num(3));
    script.set("world.corridor", Value{}, [](const Value& back) { return back.kind == Kind::none; });
    check(site.held.empty() && site.following.empty(), "world: letting go reaches the game too");

    script.set("world.opponent_settings", table_of({{"stay_seconds", Value::num(0.5)}}),
               [](const Value& back) { return member(back, "stay_seconds") == 0.5; });
    script.refuse("world.opponent_settings", table_of({{"stay_seconds", Value::num(-1)}}));
    script.set("world.looks",
               list_with({table_of({{"who", Value::ent(kOpponent)}, {"exposed", Value::num(0.25)}})}),
               one_row("exposed", 0.25));
    check(site.looks[{kSoldier, kOpponent}] == 0.25, "world.looks reaches the senses");
    script.refuse("world.looks", list_with({table_of({{"exposed", Value::num(1)}})}));
    script.refuse("world.looks",
                  list_with({table_of({{"who", Value::ent(kOpponent)}, {"exposed", Value::num(2)}})}));
    script.set("world.looks", Value::array(), [](const Value& back) { return back.list.empty(); });
    check(site.looks[{kSoldier, kOpponent}] == 1, "world.looks taken away reaches the senses too");
    script.set("world.opponents",
               list_with({table_of({{"who", Value::ent(kOpponent)}, {"spot", spot}, {"peek", Value::str("left")}})}),
               [&](const Value& back) {
                   return back.list.size() == 1 && back.list[0].text_or("spot", "") == std::string_view(spot.text) &&
                          back.list[0].text_or("peek", "") == "left" && back.list[0].flag_or("held", false);
               });
    script.refuse("world.opponents", list_with({table_of({{"spot", spot}})}));
    script.refuse("world.opponents",
                  list_with({table_of({{"who", Value::ent(kOpponent)}, {"spot", Value::str("1")}})}));
    script.set("world.opponents", Value::array(), [](const Value& back) { return back.list.empty(); });
}

void query_tests(Script& script, const Value& spot)
{
    const Value who = Value::ent(kSoldier), from = Value::vec(kSoldierAt), room = Value::vec(kInRoom);
    const Value threats = list_with({Value::vec(kOpponentAt)});
    const Value low = Value::vec({300, 1700, 0}), side = Value::vec({1700, 1700, 0});
    check(script.call("world.ground", table_of({{"position", from}})).kind == Kind::vector,
          "world.ground finds the ground");
    script.call("world.walk_clear", table_of({{"from", from}, {"to", room}}));
    check(script.call("world.travel_seconds", table_of({{"who", who}, {"to", room}})).number > 0,
          "world.travel_seconds takes a soldier");
    script.refuse_call("world.travel_seconds", table_of({{"who", Value::ent(kStranger)}, {"to", room}}));
    script.refuse_call("world.travel_seconds", table_of({{"who", who}}));
    script.refuse_call("world.ground", table_of({{"position", from}, {"postion", from}}));
    const Value known = script.call("world.cover_spot", table_of({{"spot", spot}}));
    check(known.text_or("cover", "") == "low", "world.cover_spot knows a spot by its id");
    const Value tested =
        script.call("world.test_cover", table_of({{"who", who}, {"spot", spot}, {"threats", threats}}));
    check(tested.text_or("state", "") == "good", "world.test_cover tells a state");
    const Value open = script.call("world.exposure", table_of({{"position", from}, {"threats", threats}}));
    check(member(open, "seen") >= 0 && member(open, "seen") <= 1, "world.exposure is a share");
    script.refuse_call("world.exposure", table_of({{"position", from}, {"threats", list_with({Value::num(3)})}}));
    const Value eye = Value::vec({700, 528, 60}), far_eye = Value::vec({700, 100, 60});
    check(script.call("world.sees", table_of({{"eye", eye}, {"target", far_eye}})).boolean,
          "world.sees over open ground");
    check(script.call("world.can_hit", table_of({{"muzzle", eye}, {"target", far_eye}})).boolean,
          "world.can_hit over open ground");
    check(script.call("world.visibility", table_of({{"a", from}, {"b", room}})).text != "unknown",
          "world.visibility answers for walkable ground");
    script.call("world.reveals", table_of({{"way", list_with({from, Value::vec(kOutside)})},
                                           {"points", list_with({room})}}));
    const Value routes = script.call("world.route", table_of({{"who", who}, {"to", room}, {"threats", threats}}));
    check(routes.list.size() == 1, "world.route gives 1 way when nobody says how many");
    script.refuse_call("world.route", table_of({{"who", who}, {"to", room}, {"caution", Value::num(-1)}}));
    script.call("world.flank", table_of({{"from", from},
                                         {"target", low},
                                         {"yaw", Value::num(0)},
                                         {"half", Value::num(60)},
                                         {"distance_low", Value::num(200)},
                                         {"distance_high", Value::num(700)}}));
    const Value limit =
        script.call("world.limit_of_advance", table_of({{"from", from}, {"to", room}, {"threats", threats}}));
    check(limit.flag_or("found", false), "world.limit_of_advance finds the way it measures");
    const Value caught = script.call("world.intercept", table_of({{"from", Value::vec({1000, 1650, 0})},
                                                                  {"way", list_with({low, side})},
                                                                  {"target_speed", Value::num(100)}}));
    check(caught.flag_or("found", false) && member(caught, "own_seconds") <= member(caught, "target_seconds"),
          "world.intercept is there first");
    script.call("world.vantage", table_of({{"from", from}, {"threats", threats}, {"wanted", Value::num(3)}}));
    const Value rally = script.call("world.rally", table_of({{"a_from", from}, {"b_from", room}}));
    check(rally.flag_or("found", false), "world.rally finds a place for 2");
    script.call("world.entries", table_of({{"objective", from}, {"kinds", list_with({Value::str("walk_in")})}}));
    script.refuse_call("world.entries", table_of({{"objective", from}, {"kinds", list_with({Value::str("boat")})}}));
    const Value door = Value::vec(kDoor);
    check(script.call("world.thresholds", table_of({{"position", door}, {"radius", Value::num(200)}})).list.size() == 1,
          "world.thresholds finds the doorway");
    const Value plan = script.call("world.clearing", table_of({{"from", Value::vec(kOutside)},
                                                               {"through", door},
                                                               {"people", Value::num(2)}}));
    check(plan.flag_or("found", false), "world.clearing plans the room");
    script.refuse_call("world.clearing", table_of({{"from", from}, {"through", door}, {"people", Value::num(0)}}));
    const Value corner = Value::str("corner_right");
    script.call("world.clip_places",
                table_of({{"from", from}, {"kind", corner}, {"around", door}, {"within", Value::num(400)}}));
    script.refuse_call("world.clip_places", table_of({{"from", from},
                                                       {"kind", Value::str("no such kind")},
                                                       {"around", door},
                                                       {"within", Value::num(400)}}));
    script.call("world.clip_fits", table_of({{"kind", corner}, {"feet", from}, {"yaw", Value::num(0)}}));
    script.refuse_call("world.clip_fits",
                       table_of({{"kind", Value::str("no such kind")}, {"feet", from}, {"yaw", Value::num(0)}}));
    script.call("world.drop_places", table_of({{"around", from}, {"farthest", Value::num(400)}}));
    check(script.call("world.ziplines", Value::object()).list.empty(), "world.ziplines knows of none here");
    const Value terrain = script.call("world.terrain", table_of({{"position", door}}));
    const Value* const regions = terrain.get("regions");
    check(regions && regions->list.size() >= 2, "world.terrain tells the room from the ground outside");
    script.call("world.blocking_set", table_of({{"from", from}, {"to", room}, {"radius", Value::num(1000)}}));
    script.call("world.dead_ground", table_of({{"from", from}, {"threats", threats}}));
    check(script.call("world.way_out", table_of({{"from", from}, {"threats", threats}})).get("cornered") != nullptr,
          "world.way_out answers");
    const Value thrown = script.call("world.throw_arc", table_of({{"hand", Value::vec({200, 1800, 60})},
                                                                  {"target", Value::vec({1200, 1800, 0})},
                                                                  {"projectile", Value::str("frag")}}));
    check(thrown.get("found") != nullptr, "world.throw_arc answers");
    script.refuse_call("world.throw_arc",
                       table_of({{"hand", eye}, {"target", low}, {"projectile", Value::str("egg")}}));
    script.call("world.predict", table_of({{"position", eye},
                                           {"velocity", Value::vec({100, 0, 0})},
                                           {"projectile", Value::str("frag")},
                                           {"fuse_left", Value::num(1)}}));
    script.call("world.danger_at", table_of({{"position", from}}));
    script.call("world.influence_at", table_of({{"layer", Value::str("threat")}, {"position", from}}));
    script.call("world.front",
                table_of({{"layer", Value::str("strength")}, {"side", Value::num(2)}, {"enemy", Value::num(3)}}));
    script.call("world.front_of", table_of({{"who", who}}));
    const Value crossing = script.call("world.front_crossing", table_of({{"who", who}, {"to", room}}));
    check(crossing.get("crosses") != nullptr, "world.front_crossing answers");
    const Value shadow = script.call("world.shield_shadow", table_of({{"carrier", from},
                                                                      {"threat", Value::vec(kOpponentAt)},
                                                                      {"half_width", Value::num(30)}}));
    check(shadow.vector_or("position", {}).x > kSoldierAt.x, "world.shield_shadow is behind the shield");

    const Value sound = script.call("world.sound_path", table_of({{"from", room}, {"to", from}}));
    check(member(sound, "length") > 0 && !sound.flag_or("direct", true), "world.sound_path goes around the walls");
    const Value walls = script.call("world.sound_walls", table_of({{"from", room}, {"to", from}}));
    check(walls.kind == Value::Kind::list && !walls.list.empty(), "world.sound_walls tells what is in between");
    script.refuse_call("world.sound_path", table_of({{"from", Value::vec(kNowhere)}, {"to", from}}));
    const Value body = script.call("world.visible_part", table_of({{"eye", eye}, {"feet", Value::vec({700, 100, 0})}}));
    check(body.flag_or("found", false) && member(body, "share") > 0, "world.visible_part finds a body in the open");
    check(script.call("world.thrown_by", table_of({{"who", who}})).text == "frag", "world.thrown_by knows the grenade");

    std::vector<Value> claims;
    for (const char* const kind : {"spot", "way", "lane", "threshold", "target"})
    {
        Value args = table_of({{"claim", Value::str(kind)}, {"position", from}, {"to", room}});
        if (std::string_view(kind) == "threshold")
            args = table_of({{"claim", Value::str(kind)}, {"position", door}});
        claims.push_back(script.call("world.claim", args));
    }
    script.refuse_call("world.claim", table_of({{"claim", Value::str("lane")}, {"position", from}}));
    script.refuse_call("world.claim", table_of({{"claim", Value::str("chair")}, {"position", from}}));
    check(script.call("world.conflict", table_of({{"a", claims[0]}, {"b", claims[2]}})).boolean,
          "world.conflict takes claims as they were given");
    script.refuse_call("world.conflict", table_of({{"a", Value::object()}, {"b", claims[0]}}));
}

void command_tests(Script& script, Site& site, const Value& spot)
{
    WorldService& s = site.service;
    const Value who = Value::ent(kSoldier), at = Value::vec(kSoldierAt), room = Value::vec(kInRoom);
    script.call("world.clear_danger", Value{});
    script.call("world.set_danger", table_of({{"id", Value::str("grenade")},
                                              {"position", at},
                                              {"inner_radius", Value::num(125)},
                                              {"radius", Value::num(350)},
                                              {"damage", Value::num(100)},
                                              {"starts", Value::num(13)},
                                              {"ends", Value::num(13)}}));
    check(s.dangers().size() == 1, "world.set_danger adds 1 danger");
    script.refuse_call("world.set_danger", table_of({{"id", Value::str("x")}, {"position", at},
                                                     {"shape", Value::str("cube")}}));
    const Value run = script.call("world.escape", table_of({{"who", who}, {"health", Value::num(100)}}));
    check(run.text_or("action", "none") != "none", "world.escape sees a danger script added");
    script.call("world.clear_danger", table_of({{"id", Value::str("grenade")}}));
    script.refuse_call("world.clear_danger", table_of({{"id", Value::str("grenade")}}));
    check(s.dangers().empty(), "world.clear_danger removes it");
    GameDanger lies;
    lies.id = "game:thrown";
    lies.source = kSoldier;
    lies.position = kSoldierAt;
    lies.weapon = "mp_weapon_frag_grenade";
    s.mirror_dangers({lies});
    s.mirror_dangers({});

    script.call("world.mark_compromised", table_of({{"spot", spot}, {"seconds", Value::num(5)}}));
    check(!s.compromised().empty(), "world.mark_compromised marks");
    script.call("world.mark_compromised", table_of({{"spot", spot}, {"seconds", Value::num(0)}}));
    script.call("world.add_object", table_of({{"entity", Value::ent(kCrate)}, {"radius", Value::num(32)}}));
    script.refuse_call("world.add_object", table_of({{"entity", Value::ent(kCrate)}, {"radius", Value::num(0)}}));
    script.call("world.remove_object", table_of({{"entity", Value::ent(kCrate)}}));
    script.refuse_call("world.remove_object", table_of({{"entity", Value::ent(kCrate)}}));

    script.call("world.prepare", table_of({{"position", room}, {"radius", Value::num(300)}}));
    site.run_jobs();
    script.call("world.regenerate", table_of({{"position", room}, {"radius", Value::num(300)}}));
    check(!site.jobs.empty(), "world.regenerate starts again");
    site.run_jobs();
    script.call("world.load_sidecar", table_of({{"file", Value::str(kFile)}}));
    script.refuse_call("world.load_sidecar", table_of({{"file", Value::str("missing")}}));
    script.call("world.load_sidecar", Value{});

    const Value layer = Value::str("losses");
    script.call("world.add_influence", table_of({{"layer", layer}, {"position", at}, {"amount", Value::num(2)}}));
    check(s.influence("losses", 0, kSoldierAt) > 0, "world.add_influence adds");
    script.refuse_call("world.add_influence",
                       table_of({{"layer", Value::str("x")}, {"position", at}, {"amount", Value::num(2)}}));
    script.call("world.clear_influence", table_of({{"layer", layer}}));
    check(s.influence("losses", 0, kSoldierAt) == 0, "world.clear_influence empties a layer");
    script.refuse_call("world.clear_influence", table_of({{"layer", Value::str("x")}}));

    s.cover(soldier(kSoldierAt), cover_query(), 1);
    script.call("world.hold_cover", table_of({{"who", who}, {"spot", spot}}));
    script.refuse_call("world.hold_cover", table_of({{"who", who}, {"spot", Value::str("1")}}));
    script.call("world.release_cover", table_of({{"who", who}}));
    script.call("world.follow_corridor", table_of({{"who", who}, {"to", room}}));
    script.refuse_call("world.follow_corridor", table_of({{"who", who}, {"to", Value::vec(kNowhere)}}));
    script.refuse_call("world.follow_corridor", table_of({{"from", at}, {"to", room}}));
    script.call("world.unfollow", table_of({{"who", who}}));
    check(site.held.empty() && site.following.empty(), "world: commands let go as well");

    const Value lane =
        script.call("world.claim", table_of({{"claim", Value::str("lane")}, {"position", at}, {"to", room}}));
    script.call("world.note_claim", table_of({{"who", who}, {"claim", lane}, {"seconds", Value::num(3)}}));
    check(s.noted_claims(kSoldier).size() == 1, "world.note_claim notes");
    script.refuse_call("world.note_claim", table_of({{"who", who}, {"claim", Value::object()}}));
    script.refuse_call("world.note_claim", table_of({{"who", who}, {"claim", lane}, {"seconds", Value::num(-1)}}));
    script.call("world.drop_claims", table_of({{"who", who}}));
    check(s.noted_claims(kSoldier).empty(), "world.drop_claims lets go");

    const Value wanted = table_of({{"search", Value::str("route")}, {"who", who}, {"to", room}});
    const Value ticket = script.call("world.search", wanted);
    check(script.call("world.searches", Value{}).list.size() == 1, "world.searches lists what runs");
    check(!script.call("world.take_search", table_of({{"ticket", ticket}})).flag_or("ready", true),
          "world.take_search says that it still looks");
    site.run_searches();
    const Value taken = script.call("world.take_search", table_of({{"ticket", ticket}}));
    const Value* const routes = taken.get("routes");
    check(taken.flag_or("ready", false) && routes && routes->list.size() == 1, "world.take_search has the way");
    script.refuse_call("world.take_search", table_of({{"ticket", ticket}}));
    script.refuse_call("world.search", table_of({{"search", Value::str("swim")}, {"who", who}, {"to", room}}));
    script.refuse_call("world.search", table_of({{"search", Value::str("route")}, {"who", who}}));
    script.call("world.drop_search", table_of({{"ticket", script.call("world.search", wanted)}}));
    check(s.searches().empty(), "world.drop_search ends it");
    site.run_searches();
}

// What the plugin does by itself while a soldier thinks, for the events it tells.
void use_feeds(Site& site)
{
    WorldService& s = site.service;
    s.set_level("mp_test");
    s.prepare(kDoor, 400);
    s.think(kSoldier, kNoSquad, 0);
    site.run_all();
    s.survey_again();
    site.disk_full = true;
    site.rays.add(kGateBox);
    s.begin(s.now() + 2);
    s.think(kSoldier, kNoSquad, 0);
    site.run_all();
    site.rays.remove(kGate);
    s.begin(s.now() + 2);
    s.think(kSoldier, kNoSquad, 0);
    site.run_all();

    const Route route = plain_route(s, kSoldier, kSoldierAt, kInRoom);
    if (route.legs.empty() || route.legs.front().corridor.size() < 5)
        return;
    s.follow_corridor(kSoldier, route.legs.front());
    site.mesh.take_out(route.legs.front().corridor[2].polygon);
    s.begin(s.now() + 0.1);
    site.run_background();
    Place door;
    if (s.ground(kDoor, door))
        site.mesh.take_out(door.polygon);
    s.begin(s.now() + 0.1);
    site.run_background();
}

// Everything the registry describes was touched above, so a new entry without a test fails here.
void completeness_tests(const Script& script, const Site& site)
{
    const Value all = script.registry.describe();
    const auto rows = [&](const char* name) {
        const Value* const list = all.get(name);
        return list ? list->list : std::vector<Value>{};
    };
    for (const Value& row : rows("properties"))
    {
        const std::string name(row.text_or("name", ""));
        check(script.read.count(name) == 1, (name + " was read by a test").c_str());
        if (!row.flag_or("settable", false))
        {
            check(!row.text_or("read_only", "").empty(), (name + " says why it cannot be set").c_str());
            continue;
        }
        check(script.written.count(name) == 1, (name + " was set by a test").c_str());
        // The kind alone is refused with a reason too.
        const std::string_view kind = row.text_or("kind", "");
        if (kind == kind_name(Kind::none))
            continue;
        std::string error;
        const Value wrong = kind == kind_name(Kind::text) ? Value::num(1) : Value::str("wrong");
        check(!script.registry.set(name, kSoldier, wrong, error) && !error.empty(),
              (name + " refuses another kind of value").c_str());
    }
    for (const char* const list : {"queries", "commands"})
        for (const Value& row : rows(list))
        {
            const std::string name(row.text_or("name", ""));
            check(script.called.count(name) == 1, (name + " was called by a test").c_str());
        }
    std::set<std::string> described;
    for (const Value& row : rows("events"))
    {
        const std::string kind(row.text_or("kind", ""));
        described.insert(kind);
        check(site.told(kind), (kind + " is published").c_str());
    }
    check(std::all_of(site.events.begin(), site.events.end(),
                      [&](const Event& event) { return described.count(event.kind) == 1; }),
          "world: every published event is described");
}

void script_tests()
{
    Site site;
    Script script;
    std::vector<std::string> problems;
    register_world(script.registry, site.service, &problems);
    check(problems.empty() && script.registry.size() > 0, "world: everything registers without a problem");

    const Value answer = script.call("world.cover", table_of({{"who", Value::ent(kSoldier)},
                                                              {"radius", Value::num(400)},
                                                              {"threats", list_with({Value::vec(kOpponentAt)})}}));
    const Value* const spots = answer.get("spots");
    if (!spots || spots->list.empty())
    {
        check(false, "world.cover gives a spot");
        return;
    }
    const Value spot = Value::str(spots->list[0].text_or("spot", ""));
    query_tests(script, spot);
    property_tests(script, site, spot);
    command_tests(script, site, spot);
    use_cover(site, kSoldier, kNoSquad);
    use_feeds(site);
    completeness_tests(script, site);
}

const npci_tests::Suite suite("world", [] {
    settings_tests();
    cover_tests();
    route_tests();
    clearing_tests();
    opponent_tests();
    throw_tests();
    toss_tests();
    cornered_tests();
    zipline_tests();
    drop_tests();
    clip_place_tests();
    danger_tests();
    claim_tests();
    feed_tests();
    weapon_reach_tests();
    front_tests();
    search_tests();
    item_tests();
    mirror_tests();
    noted_claim_tests();
    corridor_tests();
    door_tests();
    mover_tests();
    shield_tests();
    aim_tests();
    survey_tests();
    file_tests();
    script_tests();
});
} // namespace
