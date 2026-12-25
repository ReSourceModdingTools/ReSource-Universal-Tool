#include "ropes_core.hpp"

#include "../comms/facts.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace npci
{
namespace
{
double apart(const Vec3& a, const Vec3& b)
{
    return static_cast<double>(distance(a, b));
}

Vec3 up(const Vec3& at, double height)
{
    return at + Vec3{0, 0, static_cast<float>(height)};
}

Vec3 heading(double yaw)
{
    const double turn = yaw * std::numbers::pi / 180;
    return {static_cast<float>(std::cos(turn)), static_cast<float>(std::sin(turn)), 0};
}

const RopeMan* man_of(const RopeSquad& squad, Handle who)
{
    for (const RopeMan& man : squad.men)
        if (man.who == who)
            return &man;
    return nullptr;
}

void read_way(const Json& document, const char* name, RopeWay& out, Problems& problems)
{
    const Json* const row = member(document, name);
    if (!row || !row->IsObject())
    {
        problems.push_back(std::string(name) + " is missing");
        return;
    }
    const bool edge = std::string_view(name) == "rappel";
    std::vector<std::string_view> known = {"everyone", "ability", edge ? "fall" : "length", "height", "foot",
                                           "seconds", "at", "speed", "clips", "model", "end_model", "sound",
                                           "end_sound"};
    if (edge)
        known.insert(known.end(), {"search", "step", "spread", "directions", "over", "side"});
    else
        known.insert(known.end(), {"rings", "points"});
    report_unknown_keys(*row, known, name, problems);
    flag(*row, "everyone", out.everyone);
    text(*row, "ability", out.ability);
    read_between(*row, edge ? "fall" : "length", out.size, name, problems);
    read_number(*row, "height", 0, true, out.height, name, problems);
    read_number(*row, "foot", 0, true, out.foot, name, problems);
    read_number(*row, "seconds", 0, true, out.seconds, name, problems);
    read_number(*row, "at", 0, true, out.at, name, problems);
    read_number(*row, "speed", 1, true, out.speed, name, problems);
    out.clips = texts(*row, "clips");
    text(*row, "model", out.model);
    text(*row, "end_model", out.end_model);
    text(*row, "sound", out.sound);
    text(*row, "end_sound", out.end_sound);
    double count = 0;
    if (edge)
    {
        read_number(*row, "search", 0, true, out.search, name, problems);
        read_number(*row, "step", 1, true, out.step, name, problems);
        read_number(*row, "spread", 0, true, out.spread, name, problems);
        read_number(*row, "over", 0, true, out.over, name, problems);
        read_number(*row, "side", 0, true, out.side, name, problems);
        read_number(*row, "directions", 1, true, count, name, problems);
        out.directions = static_cast<int>(count);
        return;
    }
    read_number(*row, "points", 1, true, count, name, problems);
    out.points = static_cast<int>(count);
    if (const Json* const rings = member(*row, "rings"); rings && rings->IsArray())
        for (const Json& ring : rings->GetArray())
            if (ring.IsNumber() && ring.GetDouble() >= 0)
                out.rings.push_back(ring.GetDouble());
    if (out.rings.empty())
        problems.push_back(std::string(name) + ".rings has no distance");
}
} // namespace

bool read_rope_settings(std::string_view text_in, RopeSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error) || !document.IsObject())
    {
        problems.push_back(error.empty() ? "not an object" : error);
        return false;
    }
    report_unknown_keys(document,
                        {"format", "enabled", "look", "retry", "again", "goal_least", "detour", "saves", "lasts",
                         "breaks", "walk", "priority", "reach", "reach_up", "ride_most", "in_combat", "tries", "body",
                         "follow", "rappel", "zipline", "unfinished"},
                        "file", problems);
    flag(document, "enabled", out.enabled);
    flag(document, "in_combat", out.in_combat);
    text(document, "breaks", out.breaks);
    read_between(document, "retry", out.retry, "file", problems);
    read_between(document, "again", out.again, "file", problems);
    double tries = 0, most = 0;
    read_number(document, "look", 0, true, out.look, "file", problems);
    read_number(document, "goal_least", 0, true, out.goal_least, "file", problems);
    read_number(document, "detour", 0, true, out.detour, "file", problems);
    read_number(document, "saves", 0, true, out.saves, "file", problems);
    read_number(document, "lasts", 0, true, out.lasts, "file", problems);
    read_number(document, "walk", 0, true, out.walk, "file", problems);
    read_number(document, "priority", 0, true, out.priority, "file", problems);
    read_number(document, "reach", 0, true, out.reach, "file", problems);
    read_number(document, "reach_up", 0, true, out.reach_up, "file", problems);
    read_number(document, "ride_most", 0, true, out.ride_most, "file", problems);
    read_number(document, "tries", 1, true, tries, "file", problems);
    read_number(document, "body", 0, true, out.body, "file", problems);
    out.tries = static_cast<int>(tries);
    read_number(document, "unfinished", 0, true, most, "file", problems);
    out.unfinished = static_cast<int>(most);
    if (const Json* const row = member(document, "follow"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"most", "within", "gap"}, "follow", problems);
        read_number(*row, "most", 0, true, most, "follow", problems);
        read_number(*row, "within", 0, true, out.follow_within, "follow", problems);
        read_number(*row, "gap", 0, true, out.follow_gap, "follow", problems);
        out.follow_most = static_cast<int>(most);
    }
    read_way(document, "rappel", out.rappel, problems);
    read_way(document, "zipline", out.zipline, problems);
    return out.tries > 0 && out.rappel.step > 0 && out.rappel.directions > 0 && out.rappel.speed > 0 &&
           out.zipline.speed > 0 && out.zipline.points > 0 && !out.zipline.rings.empty();
}

void RopesCore::configure(RopeSettings settings)
{
    settings_ = std::move(settings);
    searches_.clear(); // their place in the search belongs to the old settings
}

void RopesCore::clear()
{
    searches_.clear();
    next_rope_.clear();
    next_try_.clear();
    orders_.clear();
    allowed_.clear();
    ropes_.clear();
}

void RopesCore::order(Handle who, const Vec3& goal)
{
    orders_[who] = goal;
}

void RopesCore::allow(Handle who, RopeKind kind, bool on)
{
    allowed_[who][kind] = on;
}

bool RopesCore::allowed(const RopeMan& man, RopeKind kind) const
{
    if (const auto own = allowed_.find(man.who); own != allowed_.end())
        if (const auto said = own->second.find(kind); said != own->second.end())
            return said->second;
    return way_of(kind).everyone || (kind == RopeKind::rappel ? man.rappel : man.zipline);
}

bool RopesCore::busy(Handle who) const
{
    return std::any_of(ropes_.begin(), ropes_.end(), [&](const Rope& rope) {
        return std::any_of(rope.riders.begin(), rope.riders.end(), [&](const Rider& one) { return one.who == who; });
    });
}

void RopesCore::say(const char* kind, Handle who, Handle line, const Vec3& at, double now, std::string_view why)
{
    Event event;
    event.kind = kind;
    event.time = now;
    event.source = who;
    event.subject = line;
    event.at(at);
    if (!why.empty())
        event.set("why", why);
    kernel_.publish(std::move(event));
}

// ---- the way ----

const char* RopesCore::name_of(Refusal why)
{
    switch (why)
    {
    case Refusal::no_ground: return "no_ground";
    case Refusal::near_by: return "near_by";
    case Refusal::no_edge: return "no_edge";
    case Refusal::wall: return "wall";
    case Refusal::no_room: return "no_room";
    case Refusal::too_deep: return "too_deep";
    case Refusal::no_landing: return "no_landing";
    case Refusal::too_long: return "too_long";
    case Refusal::too_short: return "too_short";
    case Refusal::no_way_to_rope: return "no_way_to_rope";
    case Refusal::rope_too_far: return "rope_too_far";
    case Refusal::no_way_on: return "no_way_on";
    case Refusal::unfinished: return "unfinished";
    case Refusal::none: break;
    }
    return "none";
}

void RopesCore::refuse(Search& job, Refusal why)
{
    job.why = std::max(job.why, why);
}

bool RopesCore::take(RopeWorld& world, Search& job, const RopeOrder& rope) const
{
    const RopeWay& way = way_of(rope.kind);
    const auto refused = [&](double seconds, Refusal why) {
        if (seconds < 0 && world.walk_open())
            return false; // not known yet
        refuse(job, why);
        return true;
    };
    const double to = world.walk(job.who, job.from, rope.on);
    if (to < 0 || to > settings_.walk)
        return refused(to, to < 0 ? Refusal::no_way_to_rope : Refusal::rope_too_far);
    const double on = world.walk(job.who, rope.off, job.goal);
    if (on < 0)
        return refused(on, Refusal::no_way_on);
    const double seconds = to + way.seconds + apart(rope.on, rope.off) / way.speed + on;
    if (job.best.seconds < 0 || seconds < job.best.seconds)
        job.best = {rope, seconds};
    return true;
}

// From him outward until the ground ends. The first edge with the right depth is the one in this direction.
bool RopesCore::look_for_edge(RopeWorld& world, Search& job, double yaw) const
{
    const RopeWay& way = settings_.rappel;
    const auto no = [&](Refusal why) {
        refuse(job, why);
        return true;
    };
    const Vec3 out = heading(yaw);
    Vec3 last;
    if (!world.ground(job.from, last))
        return no(Refusal::no_ground);
    for (double gone = way.step; gone <= way.search; gone += way.step)
    {
        const Vec3 next = last + out * static_cast<float>(way.step);
        if (!world.free(up(last, settings_.body), up(next, settings_.body), nullptr))
            return no(Refusal::wall);
        Vec3 floor;
        if (!world.free(up(next, settings_.body), up(next, -way.size.low), &floor))
        {
            last = floor; // still ground he can walk on, or a step he can jump down
            continue;
        }
        // The edge lies between the 2 places. The rope hangs a little beyond it.
        Vec3 on;
        if (!world.ground(last, on) || apart(on, last) > way.step + settings_.reach)
            return no(Refusal::no_way_to_rope);
        const Vec3 hang = next + out * static_cast<float>(way.over);
        if (!world.free(up(next, settings_.body), up(hang, settings_.body), nullptr) ||
            !world.free(up(on, way.height), up({hang.x, hang.y, on.z}, way.height), nullptr))
            return no(Refusal::no_room);
        if (world.free(up(hang, settings_.body), up(hang, -way.size.high), &floor))
            return no(Refusal::too_deep); // or no floor at all
        // Room for his shoulders all the way down.
        const Vec3 across{-out.y, out.x, 0};
        for (const float side : {-1.0f, 1.0f})
        {
            const Vec3 beside = hang + across * (side * static_cast<float>(way.side));
            if (!world.free(up(beside, settings_.body), up({beside.x, beside.y, floor.z}, settings_.body), nullptr))
                return no(Refusal::no_room);
        }
        RopeOrder rope;
        rope.who = job.who;
        rope.on = on;
        if (!world.ground(floor, rope.off) || std::abs(rope.off.z - floor.z) > settings_.reach_up ||
            static_cast<double>(distance_2d(rope.off, floor)) > settings_.reach)
            return no(Refusal::no_landing);
        rope.top = up({hang.x, hang.y, on.z}, way.height);
        rope.foot = up(floor, way.foot);
        return take(world, job, rope);
    }
    return no(Refusal::no_edge);
}

bool RopesCore::look_for_landing(RopeWorld& world, Search& job, const Vec3& at) const
{
    const RopeWay& way = settings_.zipline;
    const auto no = [&](Refusal why) {
        refuse(job, why);
        return true;
    };
    RopeOrder rope;
    rope.who = job.who;
    rope.kind = RopeKind::zipline;
    if (!world.ground(job.from, rope.on) || !world.ground(at, rope.off))
        return no(Refusal::no_ground);
    // He hangs below the line, so on the way up to a roof his legs would go through its edge. The landing moves
    // towards him until all of him gets over, and both ends hang a little higher where that is enough.
    const double step = settings_.rappel.step, far = static_cast<double>(distance_2d(rope.on, rope.off));
    const Vec3 back = far > 0 ? Vec3{(rope.on.x - rope.off.x) / static_cast<float>(far),
                                     (rope.on.y - rope.off.y) / static_cast<float>(far), 0}
                              : Vec3{};
    Refusal why = Refusal::too_short;
    for (double gone = 0; gone < far; gone += step)
    {
        if (gone > 0)
        {
            const Vec3 next = rope.off + back * static_cast<float>(step);
            Vec3 floor;
            if (!world.ground(next, floor) || static_cast<double>(distance_2d(floor, next)) > settings_.reach ||
                std::abs(static_cast<double>(floor.z - rope.off.z)) > settings_.reach_up)
                return no(why); // the ground ends here
            rope.off = floor;
        }
        const double length = apart(rope.on, rope.off);
        if (length < way.size.low)
            return no(why);
        if (length > way.size.high)
        {
            why = Refusal::too_long;
            continue;
        }
        const double lift = lift_of(world, rope);
        if (lift < 0)
        {
            why = Refusal::no_room;
            continue;
        }
        rope.top = up(rope.on, way.height + lift);
        rope.foot = up(rope.off, way.foot + lift);
        return take(world, job, rope);
    }
    return no(why);
}

// How much higher than the settings say the line has to hang for him to get along it, below 0 when that is too much.
double RopesCore::lift_of(RopeWorld& world, const RopeOrder& rope) const
{
    constexpr int kParts = 4; // of the height he can reach
    const RopeWay& way = settings_.zipline;
    const Vec3 along = rope.off - rope.on;
    const float flat = distance_2d(rope.on, rope.off);
    const Vec3 across = flat > 0 ? Vec3{-along.y / flat, along.x / flat, 0} : Vec3{};
    const auto fits = [&](double lift) {
        // The feet a hair above the ground they start and end on.
        if (!world.free(up(rope.on, lift + 1), up(rope.off, lift + 1), nullptr) ||
            !world.free(up(rope.on, way.height + lift), up(rope.off, way.foot + lift), nullptr))
            return false;
        for (const float side : {-1.0f, 0.0f, 1.0f})
        {
            const Vec3 beside = across * (side * static_cast<float>(settings_.rappel.side));
            if (!world.free(up(rope.on + beside, settings_.body + lift), up(rope.off + beside, settings_.body + lift),
                            nullptr))
                return false;
        }
        return true;
    };
    for (int part = 0; part <= kParts; ++part)
        if (const double lift = settings_.reach_up * part / kParts; fits(lift))
            return lift;
    return -1;
}

RopesCore::Refusal RopesCore::begin(RopeWorld& world, const RopeSquad& squad, const RopeMan& man, const Vec3& goal, bool ordered)
{
    Search job;
    job.who = man.who;
    job.from = man.at;
    job.ordered = ordered;
    // An order needs no ability, but what a script forbade him it does not bring back.
    const auto may = [&](RopeKind kind) {
        const auto said = allowed_.find(man.who);
        return allowed(man, kind) || (ordered && (said == allowed_.end() || said->second.count(kind) == 0));
    };
    job.rappel = may(RopeKind::rappel);
    job.zipline = may(RopeKind::zipline);
    if (!world.ground(goal, job.goal))
        return Refusal::no_ground;
    if (apart(man.at, job.goal) < settings_.goal_least)
        return Refusal::near_by;
    job.on_foot = world.walk(man.who, man.at, job.goal);
    if (job.on_foot < 0 && !ordered && world.walk_open())
        return Refusal::unfinished; // it may be a short walk
    if (job.on_foot >= 0 && !ordered)
    {
        const double straight = apart(man.at, job.goal) / std::max(world.run_speed(), 1.0);
        if (job.on_foot < straight * settings_.detour + settings_.saves)
            return Refusal::near_by;
    }
    searches_[squad.id] = job;
    return Refusal::none;
}

void RopesCore::search(RopeWorld& world, const RopeSquad& squad, double now)
{
    Search& job = searches_.at(squad.id);
    const RopeWay &down = settings_.rappel, &far = settings_.zipline;
    const std::size_t edges = job.rappel ? static_cast<std::size_t>(down.directions) : 0;
    const std::size_t landings = job.zipline ? far.rings.size() * static_cast<std::size_t>(far.points) : 0;
    const Vec3 way = job.goal - job.from;
    const double yaw = std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)) * 180 / std::numbers::pi;
    const auto look_at = [&] {
        if (job.next < edges)
        {
            // Towards the goal first, then left and right of it in turn.
            const double share =
                down.directions > 1 ? static_cast<double>((job.next + 1) / 2 * 2) / down.directions : 0;
            return look_for_edge(world, job, yaw + (job.next % 2 ? 1 : -1) * share * down.spread);
        }
        const std::size_t place = job.next - edges, points = static_cast<std::size_t>(far.points);
        const double turn = yaw + 180 + 360.0 * static_cast<double>(place % points) / far.points;
        return look_for_landing(world, job, job.goal + heading(turn) * static_cast<float>(far.rings[place / points]));
    };
    for (int i = 0; i < settings_.tries && job.next < edges + landings; ++i, ++job.next)
    {
        if (look_at())
            continue;
        if (job.asked < settings_.unfinished)
        {
            ++job.asked;
            return; // the next look has time of its own
        }
        refuse(job, Refusal::unfinished);
    }
    if (job.next < edges + landings)
        return;
    const Search done = job;
    searches_.erase(squad.id);
    const bool pays = done.best.seconds >= 0 && (done.ordered || done.on_foot < 0 ||
                                                    done.best.seconds + settings_.saves < done.on_foot);
    if (pays)
        start(world, squad, done, now);
    else if (done.ordered)
        say("ropes.none", done.who, kNoHandle, done.goal, now, name_of(done.why));
}

void RopesCore::start(RopeWorld& world, const RopeSquad& squad, const Search& job, double now)
{
    Rope rope;
    rope.squad = squad.id;
    rope.at = job.best.rope;
    rope.goal = job.goal;
    rope.ordered = job.ordered;
    if (!world.go(job.who, rope.at.on, settings_.walk))
    {
        if (job.ordered)
            say("ropes.none", job.who, kNoHandle, job.goal, now, "no_order");
        return;
    }
    rope.riders.push_back({job.who, Phase::walks, now + settings_.walk, 0, true});
    next_rope_[squad.id] = now + kernel_.stream("ropes").range(settings_.again.low, settings_.again.high);
    say("ropes.started", job.who, kNoHandle, rope.at.on, now);
    ropes_.push_back(std::move(rope));
}

bool RopesCore::pressed() const
{
    return !orders_.empty() ||
           std::any_of(searches_.begin(), searches_.end(), [](const auto& row) { return row.second.ordered; });
}

void RopesCore::think(RopeWorld& world, const RopeSquad& squad, double now)
{
    for (const RopeMan& man : squad.men)
        if (const auto told = orders_.find(man.who); told != orders_.end() && man.fit && !busy(man.who))
        {
            const Vec3 goal = told->second;
            orders_.erase(told);
            const Refusal why = begin(world, squad, man, goal, true);
            if (why == Refusal::none)
                return;
            say("ropes.none", man.who, kNoHandle, goal, now, name_of(why));
        }
    if (squad.level == AlertLevel::combat && !settings_.in_combat)
        return;
    if (const auto next = next_rope_.find(squad.id); next != next_rope_.end() && now < next->second)
        return;
    for (const RopeMan& man : squad.men)
    {
        if (!man.fit || !man.has_goal || busy(man.who) ||
            (!allowed(man, RopeKind::rappel) && !allowed(man, RopeKind::zipline)))
            continue;
        double& next = next_try_[man.who];
        if (now < next)
            continue;
        next = now + kernel_.stream("ropes").range(settings_.retry.low, settings_.retry.high);
        begin(world, squad, man, man.goal, false);
        return; // 1 long question a look is enough
    }
}

// ---- the rope ----

void RopesCore::let_go(RopeWorld& world, const Rider& rider) const
{
    if (rider.phase == Phase::walks)
    {
        if (rider.sent)
            world.stop_going(rider.who);
        return;
    }
    if (rider.phase == Phase::fixes)
        world.clear_clip(rider.who);
    world.own(rider.who, 0);
}

const char* RopesCore::step_rider(RopeWorld& world, Rope& rope, Rider& rider, const RopeMan& man, AlertLevel level,
                                  double now)
{
    const RopeWay& way = way_of(rope.at.kind);
    if (rider.phase == Phase::walks)
    {
        if (now < rider.from)
            return nullptr;
        if (!rider.sent)
        {
            if (!world.go(rider.who, rope.at.on, settings_.walk))
                return "no_order";
            rider.sent = true;
            rider.until = now + settings_.walk;
        }
        if (static_cast<double>(distance_2d(man.at, rope.at.on)) > settings_.reach ||
            std::abs(static_cast<double>(man.at.z - rope.at.on.z)) > settings_.reach_up)
            return now < rider.until ? nullptr : "too_slow";
        if (!man.fit)
            return now < rider.until ? nullptr : "busy"; // a jump or a clip on the way ends by itself
        world.stop_going(rider.who);
        if (rope.line == kNoHandle)
        {
            rider.phase = Phase::fixes;
            rider.from = now + way.at;
            rider.until = now + std::max(way.seconds, way.at);
            world.own(rider.who, rider.until + settings_.ride_most);
            std::vector<const std::string*> fit;
            for (const std::string& clip : way.clips)
                if (world.clip_seconds(rider.who, clip) > 0)
                    fit.push_back(&clip);
            if (!fit.empty())
                world.play(rider.who, *fit[kernel_.stream("ropes").index(fit.size())], rope.at.foot);
            return nullptr;
        }
    }
    if (rider.phase == Phase::fixes)
    {
        if (rope.line == kNoHandle && now >= rider.from)
        {
            rope.at.who = rider.who;
            rope.line = world.make(rope.at, way);
            if (rope.line == kNoHandle)
                return "no_line";
            rope.hangs = now;
            say(rope.at.kind == RopeKind::rappel ? "ropes.rappel" : "ropes.zipline", rider.who, rope.line, rope.at.off,
                now);
        }
        if (now < rider.until)
            return nullptr;
        world.clear_clip(rider.who);
    }
    if (rider.phase != Phase::rides)
    {
        world.own(rider.who, now + settings_.ride_most);
        if (!world.ride(rider.who, rope.line, rope.at.kind, man.at, rope.at.off))
            return "no_ride";
        rider.phase = Phase::rides;
        rider.until = now + settings_.ride_most;
        return nullptr;
    }
    if (world.riding(rider.who))
        return now < rider.until ? nullptr : "ride_too_long";
    let_go(world, rider);
    const bool over = apart(man.at, rope.at.off) <= apart(man.at, rope.at.on);
    say("ropes.landed", rider.who, rope.line, man.at, now, over ? "arrived" : "fell");
    if (over && (rope.ordered || level != AlertLevel::combat))
        world.go(rider.who, rope.goal, settings_.walk);
    rider.who = kNoHandle; // let go already
    return "landed";
}

bool RopesCore::step(RopeWorld& world, Rope& rope, const RopeSquad* squad, double now)
{
    const bool cut = rope.line != kNoHandle && !world.there(rope.line);
    const Handle maker = rope.riders.empty() ? kNoHandle : rope.riders.front().who;
    const bool hung = rope.line != kNoHandle;
    for (auto at = rope.riders.begin(); at != rope.riders.end();)
    {
        const RopeMan* const man = squad ? man_of(*squad, at->who) : nullptr;
        // The clip in which he fixes the rope and the ride itself take his body, so there `fit` says nothing.
        const char* why = nullptr;
        if (!man)
            why = "dead";
        else if (!man->unable.empty() && at->phase != Phase::rides)
            why = man->unable.data();
        else if (!settings_.enabled)
            why = "disabled";
        else if (cut && at->phase != Phase::rides)
            why = "cut";
        else
            why = step_rider(world, rope, *at, *man, squad->level, now);
        if (!why)
        {
            ++at;
            continue;
        }
        if (at->who != kNoHandle)
        {
            let_go(world, *at);
            say("ropes.dropped", at->who, rope.line, man ? man->at : rope.at.on, now, why);
        }
        at = rope.riders.erase(at);
    }
    if (cut)
    {
        if (!rope.riders.empty())
            return true;
        say("ropes.gone", kNoHandle, kNoHandle, rope.at.on, now, "cut");
        return false;
    }
    if (rope.line == kNoHandle)
        return !rope.riders.empty();
    if (!hung && squad)
    {
        // The nearest mates come after him, 1 at a time.
        std::vector<const RopeMan*> mates;
        for (const RopeMan& man : squad->men)
            if (man.who != maker && man.fit && !busy(man.who) &&
                apart(man.at, rope.at.on) <= settings_.follow_within &&
                apart(man.at, rope.at.on) < apart(man.at, rope.at.off))
                mates.push_back(&man);
        std::sort(mates.begin(), mates.end(), [&](const RopeMan* a, const RopeMan* b) {
            return apart(a->at, rope.at.on) < apart(b->at, rope.at.on);
        });
        const double first = now + way_of(rope.at.kind).seconds;
        for (std::size_t i = 0; i < mates.size() && i < static_cast<std::size_t>(settings_.follow_most); ++i)
            rope.riders.push_back(
                {mates[i]->who, Phase::walks, 0, first + settings_.follow_gap * static_cast<double>(i + 1), false});
    }
    if (settings_.lasts > 0 && now >= rope.hangs + settings_.lasts && rope.riders.empty())
    {
        world.unmake(rope.line);
        say("ropes.gone", kNoHandle, rope.line, rope.at.on, now, "over");
        return false;
    }
    return true;
}

void RopesCore::tick(RopeWorld& world, const std::vector<RopeSquad>& squads, double now)
{
    const auto squad_of = [&](SquadId id, Handle who) -> const RopeSquad* {
        for (const RopeSquad& squad : squads)
            if (squad.id == id && (who == kNoHandle || man_of(squad, who)))
                return &squad;
        for (const RopeSquad& squad : squads) // he may have changed sides
            if (who != kNoHandle && man_of(squad, who))
                return &squad;
        return nullptr;
    };
    for (std::size_t i = 0; i < ropes_.size();)
    {
        const Handle first = ropes_[i].riders.empty() ? kNoHandle : ropes_[i].riders.front().who;
        if (step(world, ropes_[i], squad_of(ropes_[i].squad, first), now))
            ++i;
        else
            ropes_.erase(ropes_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    const auto lives = [&](Handle who) {
        return std::any_of(squads.begin(), squads.end(), [&](const RopeSquad& one) { return man_of(one, who); });
    };
    std::erase_if(next_try_, [&](const auto& row) { return !lives(row.first); });
    std::erase_if(allowed_, [&](const auto& row) { return !lives(row.first); });
    std::erase_if(orders_, [&](const auto& row) {
        if (lives(row.first))
            return false;
        say("ropes.none", row.first, kNoHandle, row.second, now, "dead");
        return true;
    });
    if (!settings_.enabled || !world.can_make())
    {
        for (const auto& [id, job] : searches_)
            if (job.ordered)
                orders_.try_emplace(job.who, job.goal);
        for (const auto& [who, goal] : orders_)
            say("ropes.none", who, kNoHandle, goal, now, settings_.enabled ? "no_script" : "disabled");
        orders_.clear();
        searches_.clear();
        return;
    }
    for (const RopeSquad& squad : squads)
    {
        if (const auto at = searches_.find(squad.id); at != searches_.end())
        {
            const RopeMan* const man = man_of(squad, at->second.who);
            const Search& job = at->second;
            // The search is about where he stood. An order outlives it: a flinch or a leap aside ends by itself.
            const bool moved = man && apart(man->at, job.from) > settings_.goal_least;
            if (man && man->unable.empty() && !moved && (man->fit || job.ordered))
                search(world, squad, now);
            else
            {
                if (job.ordered && moved && man->unable.empty())
                    orders_.try_emplace(job.who, job.goal);
                else if (job.ordered)
                    say("ropes.none", job.who, kNoHandle, job.goal, now, man ? man->unable : "dead");
                searches_.erase(at);
            }
            continue;
        }
        if (std::none_of(ropes_.begin(), ropes_.end(), [&](const Rope& rope) {
                return rope.squad == squad.id && !rope.riders.empty();
            }))
            think(world, squad, now);
    }
    std::erase_if(searches_, [&](const auto& row) { return !squad_of(row.first, kNoHandle); });
}
} // namespace npci
