#include "breach_core.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "../comms/facts.hpp"

namespace npci
{
namespace
{
double apart(const Vec3& a, const Vec3& b)
{
    return static_cast<double>(distance(a, b));
}

const SecurityMan* man_of(const SecuritySquad& squad, Handle who)
{
    for (const SecurityMan& man : squad.men)
        if (man.who == who)
            return &man;
    return nullptr;
}

std::pair<Handle, std::uint64_t> key_of(Handle door, std::uint64_t doorway)
{
    return {door, door == kNoHandle ? doorway : 0};
}

const std::vector<std::string_view> kMethodKeys = {
    "id", "needs", "weight", "locked", "closed", "countdown", "seconds", "stands",
    "back", "clip_begin", "clip_loop", "clip_end", "clip_wait", "clip_strike", "strike_at", "opens",
    "swing", "still", "least_swing", "model", "ahead", "height", "beep", "beep_every",
    "beep_last", "sound", "effect", "effect_height", "shake", "damage", "radius", "blast_ahead",
    "blast_height", "attach"};

const std::vector<std::string_view> kTryKeys = {"enabled", "stands", "seconds", "clip", "at", "answer", "planning",
                                                 "sound"};
} // namespace

bool read_breach_settings(std::string_view text_in, BreachSettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error) || !document.IsObject())
    {
        problems.push_back(error.empty() ? "not an object" : error);
        return false;
    }
    report_unknown_keys(document,
                        {"format", "enabled", "think", "within", "known", "gather", "locked", "closed", "open", "again",
                         "men", "priority", "reach", "look_height", "stack_seconds", "ready", "countdown", "opens_in",
                         "try", "entry", "sweep", "corners", "hold_seconds", "signals", "teams", "methods", "grenades",
                         "passing"},
                        "file", problems);
    out.enabled = true;
    flag(document, "enabled", out.enabled);
    read_number(document, "think", 0, true, out.think, "file", problems);
    read_number(document, "within", 0, true, out.within, "file", problems);
    read_number(document, "known", 0, false, out.known, "file", problems);
    read_number(document, "gather", 0, true, out.gather, "file", problems);
    read_number(document, "locked", 0, false, out.locked, "file", problems);
    read_number(document, "closed", 0, false, out.closed, "file", problems);
    read_number(document, "open", 0, false, out.open, "file", problems);
    read_number(document, "again", 0, false, out.again, "file", problems);
    read_number(document, "priority", 0, false, out.priority, "file", problems);
    read_number(document, "reach", 0, true, out.reach, "file", problems);
    read_number(document, "look_height", 0, false, out.look, "file", problems);
    read_number(document, "stack_seconds", 0, true, out.stack_seconds, "file", problems);
    read_number(document, "opens_in", 0, false, out.opens_in, "file", problems);
    read_number(document, "hold_seconds", 0, false, out.hold_seconds, "file", problems);
    read_between(document, "ready", out.ready, "file", problems);
    if (const Json* const row = member(document, "men"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"least", "most"}, "men", problems);
        double least = 1, most = 0;
        read_number(*row, "least", 1, false, least, "men", problems);
        read_number(*row, "most", 0, false, most, "men", problems);
        out.least = static_cast<int>(least);
        out.most = static_cast<int>(most);
    }
    if (const Json* const row = member(document, "try"); row && row->IsObject())
    {
        out.tries = true;
        flag(*row, "enabled", out.tries);
        read_number(*row, "stands", 0, false, out.try_stands, "try", problems);
        read_number(*row, "seconds", 0, true, out.try_seconds, "try", problems);
        text(*row, "clip", out.try_clip);
        read_number(*row, "at", 0, false, out.try_at, "try", problems);
        read_between(*row, "answer", out.answer, "try", problems);
        read_between(*row, "planning", out.planning, "try", problems);
        std::vector<std::string> told;
        read_rules(document, "try", kTryKeys, told, problems);
        if (!told.empty())
            out.try_row = told.front();
    }
    if (const Json* const row = member(document, "countdown"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"steps", "seconds"}, "countdown", problems);
        double steps = 0;
        read_number(*row, "steps", 0, false, steps, "countdown", problems);
        out.count = static_cast<int>(steps);
        read_number(*row, "seconds", 0, false, out.count_seconds, "countdown", problems);
    }
    if (const Json* const row = member(document, "entry"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"delay", "gap", "seconds", "breacher_last", "moves", "holds"}, "entry", problems);
        read_number(*row, "delay", 0, false, out.entry_delay, "entry", problems);
        read_number(*row, "gap", 0, false, out.entry_gap, "entry", problems);
        read_number(*row, "seconds", 0, true, out.entry_seconds, "entry", problems);
        flag(*row, "breacher_last", out.breacher_last);
        text(*row, "moves", out.moves);
        text(*row, "holds", out.holds);
    }
    if (out.moves.empty() || out.holds.empty())
        problems.push_back("entry.moves and entry.holds have to name kinds of orders");
    if (const Json* const row = member(document, "sweep"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"dwell", "cone", "turn"}, "sweep", problems);
        read_between(*row, "dwell", out.dwell, "sweep", problems);
        read_number(*row, "cone", 0, true, out.cone, "sweep", problems);
        read_number(*row, "turn", 0, true, out.turn, "sweep", problems);
    }
    if (const Json* const row = member(document, "corners"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"seconds", "reach"}, "corners", problems);
        read_number(*row, "seconds", 0, false, out.corner_seconds, "corners", problems);
        read_number(*row, "reach", 0, true, out.corner_reach, "corners", problems);
    }
    if (const Json* const row = member(document, "signals"); row && row->IsObject())
    {
        report_unknown_keys(*row, {"ready", "go"}, "signals", problems);
        text(*row, "ready", out.ready_clip);
        text(*row, "go", out.go_clip);
    }
    if (const Json* const row = member(document, "grenades"); row && row->IsObject())
    {
        const std::string where = "grenades";
        report_unknown_keys(*row,
                            {"enabled", "enemy", "suspected", "unknown", "depth", "most", "purposes", "corners", "ask",
                             "stands", "after", "longest"},
                            where, problems);
        BreachGrenades& throws = out.grenades;
        throws.enabled = true;
        flag(*row, "enabled", throws.enabled);
        flag(*row, "corners", throws.corners);
        read_number(*row, "enemy", 0, false, throws.enemy, where, problems);
        read_number(*row, "suspected", 0, false, throws.suspected, where, problems);
        read_number(*row, "unknown", 0, false, throws.unknown, where, problems);
        read_number(*row, "depth", 0, true, throws.depth, where, problems);
        double most = 0;
        read_number(*row, "most", 0, true, most, where, problems);
        throws.most = static_cast<int>(most);
        read_number(*row, "ask", 0, true, throws.ask, where, problems);
        read_number(*row, "stands", 0, false, throws.stands, where, problems);
        read_number(*row, "after", 0, false, throws.after, where, problems);
        read_number(*row, "longest", 0, true, throws.longest, where, problems);
        if (const Json* const list = member(*row, "purposes"); list && list->IsArray())
            for (const Json& one : list->GetArray())
                if (one.IsString())
                    throws.purposes.emplace_back(one.GetString(), one.GetStringLength());
    }
    if (const Json* const rows = member(document, "teams"); rows && rows->IsArray())
        for (const Json& row : rows->GetArray())
        {
            double men = 0, rear = 0;
            if (row.IsObject())
            {
                report_unknown_keys(row, {"men", "rear"}, "teams", problems);
                read_number(row, "men", 1, true, men, "teams", problems);
                read_number(row, "rear", 0, false, rear, "teams", problems);
            }
            if (men < 1 || rear >= men)
                problems.push_back("teams has a row in which nobody goes in");
            else
                out.teams.push_back({static_cast<int>(men), static_cast<int>(rear)});
        }
    std::sort(out.teams.begin(), out.teams.end(),
              [](const BreachTeam& a, const BreachTeam& b) { return a.men < b.men; });
    std::vector<std::string> rows;
    read_rules(document, "methods", kMethodKeys, rows, problems);
    if (const Json* const methods = member(document, "methods"); methods && methods->IsArray())
        for (const Json& row : methods->GetArray())
        {
            if (!row.IsObject()) // reported above, and without a script row
                continue;
            BreachMethod method;
            text(row, "id", method.id);
            text(row, "needs", method.needs);
            flag(row, "locked", method.locked);
            flag(row, "closed", method.closed);
            flag(row, "countdown", method.countdown);
            const std::string where = "methods " + method.id;
            read_number(row, "weight", 0, false, method.weight, where, problems);
            read_number(row, "seconds", 0, false, method.seconds, where, problems);
            read_number(row, "stands", 0, false, method.stands, where, problems);
            read_number(row, "strike_at", 0, false, method.strike_at, where, problems);
            flag(row, "back", method.back);
            text(row, "clip_wait", method.wait_clip);
            text(row, "clip_strike", method.strike_clip);
            text(row, "clip_begin", method.clips.begin);
            text(row, "clip_loop", method.clips.loop);
            text(row, "clip_end", method.clips.end);
            method.script_row = rows[out.methods.size()];
            out.methods.push_back(std::move(method));
        }
    return true;
}

const char* BreachCore::name(Phase phase)
{
    switch (phase)
    {
    case Phase::probe: return "probe";
    case Phase::rattle: return "try";
    case Phase::planning: return "planning";
    case Phase::gather: return "gather";
    case Phase::ready: return "ready";
    case Phase::approach: return "approach";
    case Phase::work: return "work";
    case Phase::back: return "back";
    case Phase::count: return "count";
    case Phase::strike: return "strike";
    case Phase::opens: return "opens";
    case Phase::grenades: return "grenades";
    case Phase::enter: return "enter";
    case Phase::corners: return "corners";
    case Phase::hold: return "hold";
    }
    return "";
}

void BreachCore::configure(BreachSettings settings)
{
    settings_ = std::move(settings);
    for (auto& [squad, job] : jobs_)
    {
        // Another list of methods: what was tried says nothing any more.
        job.tried.clear();
        if (job.method >= settings_.methods.size())
            job.method = 0;
    }
}

void BreachCore::clear(BreachWorld& world)
{
    for (auto& [squad, job] : jobs_)
        for (Man& man : job.men)
            release(world, man);
    jobs_.clear();
    next_.clear();
    rested_.clear();
    wanted_.clear();
}

void BreachCore::order(Handle soldier, Handle door, const Vec3& at)
{
    wanted_.push_back({soldier, door, at});
}

bool BreachCore::phase_of(SquadId squad, Phase& out) const
{
    const auto at = jobs_.find(squad);
    if (at == jobs_.end())
        return false;
    out = at->second.phase;
    return true;
}

Vec3 BreachCore::eyes_on(const Vec3& corner) const
{
    return corner + Vec3{0, 0, static_cast<float>(settings_.look)};
}

void BreachCore::tell(const char* kind, const Job& job, Handle who, double now, const char* why, int number)
{
    Event event;
    event.kind = kind;
    event.time = now;
    event.source = who;
    event.subject = job.door;
    event.at(job.at);
    if (why)
        event.set("why", std::string_view(why));
    if (number >= 0)
        event.set("number", number);
    kernel_.publish(std::move(event));
}

BreachCore::Man* BreachCore::man_in(Job& job, Handle who)
{
    const auto man = std::find_if(job.men.begin(), job.men.end(), [&](const Man& one) { return one.who == who; });
    return man == job.men.end() ? nullptr : &*man;
}

Vec3 BreachCore::in_front(const Job& job, double units) const
{
    Vec3 out = job.at - job.inward * static_cast<float>(units);
    if (!job.plan.stack.empty())
        out.z = job.plan.stack.front().position.z;
    return out;
}

bool BreachCore::move(BreachWorld& world, Man& man, const Vec3& goal, double seconds)
{
    if (man.called)
        world.clear_clip(man.who);
    world.own(man.who, 0);
    man.called = true;
    man.there = false;
    man.goal = goal;
    return world.send(man.who, settings_.moves, goal, seconds, settings_.priority);
}

void BreachCore::loop(BreachWorld& world, Job& job, const std::string& clip, double now)
{
    if (clip.empty() || now < job.loop_at)
        return;
    const double seconds = world.clip_seconds(job.breacher, clip);
    if (seconds > 0 && world.play(job.breacher, clip, job.at))
        job.loop_at = now + seconds;
}

void BreachCore::stay(BreachWorld& world, const Man& man)
{
    const double looks = static_cast<double>(man.looks.size()) * settings_.dwell.high;
    world.stay(man.who, settings_.holds,
               settings_.entry_seconds + looks + settings_.corner_seconds + settings_.hold_seconds, settings_.priority);
}

void BreachCore::release(BreachWorld& world, Man& man)
{
    if (!man.called)
        return;
    world.clear_clip(man.who);
    world.own(man.who, 0);
    world.stop_going(man.who);
}

void BreachCore::finish(BreachWorld& world, Job& job, const char* kind, const char* why, double now)
{
    for (Man& man : job.men)
        release(world, man);
    rested_[job.key] = now + settings_.again;
    tell(kind, job, job.men.empty() ? kNoHandle : job.men.front().who, now, why);
}

void BreachCore::signal(BreachWorld& world, const Job& job, const std::string& clip, const char* occasion)
{
    // Whoever goes in first leads, unless his hands are at the door.
    for (const Man& man : job.men)
    {
        if (man.who == job.breacher && job.men.size() > 1)
            continue;
        if (!clip.empty() && world.clip_seconds(man.who, clip) > 0)
            world.play(man.who, clip, job.at);
        world.say(man.who, occasion, job.at);
        return;
    }
}

bool BreachCore::choose(BreachWorld& world, Job& job, bool locked)
{
    double sum = 0;
    std::vector<std::pair<std::size_t, Handle>> fit;
    for (std::size_t i = 0; i < settings_.methods.size(); ++i)
    {
        const BreachMethod& method = settings_.methods[i];
        if ((locked ? !method.locked : !method.closed) || method.weight <= 0 ||
            std::find(job.tried.begin(), job.tried.end(), i) != job.tried.end())
            continue;
        const auto man = std::find_if(job.men.begin(), job.men.end(), [&](const Man& one) {
            return method.needs.empty() || world.can(one.who, method.needs);
        });
        if (man == job.men.end())
            continue;
        fit.emplace_back(i, man->who);
        sum += method.weight;
    }
    if (fit.empty())
        return false;
    double drawn = kernel_.stream("breach").range(0, sum);
    std::pair<std::size_t, Handle> taken = fit.back();
    for (const auto& one : fit)
    {
        drawn -= settings_.methods[one.first].weight;
        if (drawn <= 0)
        {
            taken = one;
            break;
        }
    }
    job.method = taken.first;
    job.breacher = taken.second;
    job.tried.push_back(taken.first);
    return true;
}

bool BreachCore::start(BreachWorld& world, const SecuritySquad& squad, spatial::ClearingPlan plan, double now)
{
    Job job;
    job.door = plan.threshold.door;
    job.at = plan.threshold.centre;
    job.inward = plan.inward;
    job.open = job.door == kNoHandle || !world.shut(job.door, job.at, job.inward);
    job.key = key_of(job.door, plan.threshold.id);
    job.plan = std::move(plan);
    std::vector<const SecurityMan*> men;
    for (const SecurityMan& man : squad.men)
        if (man.fit && apart(man.at, job.at) <= settings_.gather)
            men.push_back(&man);
    std::sort(men.begin(), men.end(),
              [&](const SecurityMan* a, const SecurityMan* b) { return apart(a->at, job.at) < apart(b->at, job.at); });
    const std::size_t places = job.plan.stack.size();
    std::size_t most = std::min(men.size(), places);
    if (settings_.most > 0)
        most = std::min(most, static_cast<std::size_t>(settings_.most));
    if (most < static_cast<std::size_t>(settings_.least))
        return false;
    men.resize(most);
    for (const SecurityMan* const man : men)
    {
        Man one;
        one.who = man->who;
        one.at = man->at;
        job.men.push_back(std::move(one));
    }
    if (settings_.tries && !job.open && world.locked(job.door))
    {
        // He does not know yet. The nearest one tries it, the others go on with what they do.
        job.breacher = job.men.front().who;
        job.until = now + settings_.try_seconds;
        if (!move(world, job.men.front(), in_front(job, settings_.try_stands), settings_.try_seconds))
        {
            release(world, job.men.front());
            return false;
        }
        job.phase = Phase::probe;
        tell("breach.trying", job, job.breacher, now);
    }
    else if (!call(world, job, now))
        return false;
    jobs_[squad.id] = std::move(job);
    return true;
}

bool BreachCore::call(BreachWorld& world, Job& job, double now)
{
    job.breacher = kNoHandle;
    if (!job.open)
    {
        if (!choose(world, job, world.locked(job.door)))
            return false;
        // Whoever opens it stands next to the frame.
        const auto breacher =
            std::find_if(job.men.begin(), job.men.end(), [&](const Man& man) { return man.who == job.breacher; });
        std::rotate(job.men.begin(), breacher, breacher + 1);
    }
    bool all = true;
    for (std::size_t i = 0; i < job.men.size() && all; ++i)
    {
        job.men[i].spot = job.plan.stack[i].position;
        all = move(world, job.men[i], job.men[i].spot, settings_.stack_seconds);
    }
    if (!all)
    {
        for (Man& man : job.men)
            release(world, man);
        return false;
    }
    if (settings_.breacher_last && !job.open)
        std::rotate(job.men.begin(), job.men.begin() + 1, job.men.end());
    job.phase = Phase::gather;
    job.until = now + settings_.stack_seconds;
    tell("breach.started", job, job.men.front().who, now);
    signal(world, job, {}, "stack");
    return true;
}

void BreachCore::think(BreachWorld& world, const SecuritySquad& squad, double now)
{
    const std::size_t people = settings_.most > 0 ? static_cast<std::size_t>(settings_.most) : squad.men.size();
    for (auto one = wanted_.begin(); one != wanted_.end(); ++one)
        if (const SecurityMan* const man = man_of(squad, one->soldier))
        {
            spatial::ClearingPlan plan = world.plan(man->at, one->at, people);
            if (one->until <= 0)
                one->until = now + settings_.stack_seconds;
            if (plan.open && now < one->until)
                return; // the ways round there are not known yet
            if (plan.found && plan.threshold.door == kNoHandle)
                plan.threshold.door = one->door;
            Job none;
            none.door = one->door;
            none.key = key_of(one->door, plan.threshold.id);
            none.at = one->at;
            wanted_.erase(one);
            if (!plan.found || !start(world, squad, std::move(plan), now))
                tell("breach.stopped", none, man->who, now, "impossible");
            return;
        }
    double& next = next_[squad.id];
    if (now < next || squad.level < AlertLevel::suspicious)
        return;
    next = now + settings_.think;
    const bool enemy = squad.enemy != kNoHandle && squad.enemy_age <= settings_.known;
    if ((enemy && squad.enemy_age <= 0) || (!enemy && !squad.has_cause))
        return;
    const Vec3 target = enemy ? squad.enemy_at : squad.cause;
    const SecurityMan* nearest = nullptr;
    int fit = 0;
    for (const SecurityMan& man : squad.men)
    {
        if (!man.fit)
            continue;
        ++fit;
        if (!nearest || apart(man.at, target) < apart(nearest->at, target))
            nearest = &man;
    }
    if (fit < settings_.least || apart(nearest->at, target) > settings_.within)
        return;
    spatial::ClearingPlan plan = world.plan(nearest->at, target, people);
    if (!plan.found || plan.open)
        return; // asked again: the ways round there may not be known yet
    const Handle door = plan.threshold.door;
    const bool shut = door != kNoHandle && world.shut(door, plan.threshold.centre, plan.inward);
    // They are through already.
    if (!shut && distance_2d(nearest->at, target) < distance_2d(plan.threshold.centre, target))
        return;
    const Key key = key_of(door, plan.threshold.id);
    if (const auto rests = rested_.find(key); rests != rested_.end() && now < rests->second)
        return;
    if (std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& row) { return row.second.key == key; }))
        return;
    const double chance = !shut ? settings_.open : world.locked(door) ? settings_.locked : settings_.closed;
    rested_[key] = now + settings_.again;
    if (kernel_.stream("breach").chance(chance))
        start(world, squad, std::move(plan), now);
}

// At the door: his body is held still and his eyes are on it, unless a clip has them.
void BreachCore::stand(BreachWorld& world, Job& job, double now)
{
    const bool busy = job.phase == Phase::rattle || job.phase == Phase::work || job.phase == Phase::count ||
                      job.phase == Phase::strike || job.phase == Phase::opens;
    for (Man& man : job.men)
    {
        if (!man.called)
            continue;
        if (!man.there && static_cast<double>(distance_2d(man.at, man.goal)) <= settings_.reach)
        {
            man.there = true;
            world.stop_going(man.who);
        }
        if (!man.there)
            continue;
        if (world.throwing(man.who) && std::any_of(job.thrown.begin(), job.thrown.end(),
                                                   [&](const Thrown& one) { return one.who == man.who; }))
            continue; // the throw needs his hands
        const double most = settings_.think + settings_.stack_seconds;
        world.own(man.who, now + most);
        if (!busy || man.who != job.breacher)
            world.look(man.who, eyes_on(job.at), most, true);
    }
}

std::size_t BreachCore::rear_of(std::size_t men) const
{
    std::size_t rear = 0;
    for (const BreachTeam& team : settings_.teams)
        if (static_cast<std::size_t>(team.men) <= men)
            rear = static_cast<std::size_t>(team.rear);
    return rear;
}

void BreachCore::replace(Job& job, const Man& fallen, double now)
{
    if (!fallen.goes)
        return;
    const auto rear = std::find_if(job.men.begin(), job.men.end(), [](const Man& man) { return man.rear; });
    if (rear != job.men.end())
    {
        rear->rear = false;
        rear->goes = true;
        rear->inside = rear->there = false;
        rear->goal = fallen.goal;
        rear->looks = fallen.looks;
        rear->look_until = 0;
        rear->due = now;
        return;
    }
    Man* nearest = nullptr;
    for (Man& man : job.men)
        if (man.goes && (!nearest || apart(man.at, fallen.goal) < apart(nearest->at, fallen.goal)))
            nearest = &man;
    if (nearest)
        nearest->looks.insert(nearest->looks.end(), fallen.looks.begin(), fallen.looks.end());
}

bool BreachCore::in_there(const Job& job, const Vec3& at) const
{
    const Vec3 way = at - job.at;
    return way.x * job.inward.x + way.y * job.inward.y > 0 && apart(at, job.at) <= settings_.grenades.depth;
}

void BreachCore::go(BreachWorld& world, const SecuritySquad& squad, Job& job, double now)
{
    const BreachGrenades& throws = settings_.grenades;
    const bool enemy =
        squad.enemy != kNoHandle && squad.enemy_age <= settings_.known && in_there(job, squad.enemy_at);
    const bool suspected = squad.has_cause && in_there(job, squad.cause);
    const bool have = std::any_of(job.men.begin(), job.men.end(), [&](const Man& man) {
        return std::any_of(throws.purposes.begin(), throws.purposes.end(),
                           [&](const std::string& purpose) { return world.may_throw(man.who, purpose); });
    });
    if (throws.enabled && have &&
        kernel_.stream("breach").chance(enemy ? throws.enemy : suspected ? throws.suspected : throws.unknown))
    {
        job.phase = Phase::grenades;
        job.target = enemy       ? squad.enemy_at
                     : suspected ? squad.cause
                     : job.plan.room.area > 0
                         ? job.plan.room.centre
                         : job.at + job.inward * static_cast<float>(throws.depth / 2);
        job.targets = {job.target};
        if (throws.corners)
            for (const spatial::HiddenCorner& corner : job.plan.corners)
                if (corner.after_pie && in_there(job, corner.position))
                    job.targets.push_back(corner.position);
        job.purposes = throws.purposes;
        job.until = now + throws.ask;
        // Nobody stands in the open doorway while they wait.
        if (Man* const man = man_in(job, job.breacher); man && apart(man->goal, man->spot) > settings_.reach)
            move(world, *man, man->spot, settings_.stack_seconds);
        return;
    }
    signal(world, job, settings_.go_clip, "go");
    begin_entry(world, job, now);
}

void BreachCore::burst(Handle who, double seconds, double now)
{
    for (auto& [squad, job] : jobs_)
        if (std::erase_if(job.thrown, [&](const Thrown& one) { return one.who == who; }) > 0)
        {
            job.clear_at = std::max(job.clear_at, now + seconds + settings_.grenades.after);
            tell("breach.grenade", job, who, now, "burst");
        }
}

void BreachCore::held_back(Handle who)
{
    for (auto& [squad, job] : jobs_)
        std::erase_if(job.thrown, [&](const Thrown& one) { return one.who == who; });
}

void BreachCore::throw_grenades(BreachWorld& world, Job& job, bool fight, double now)
{
    const BreachGrenades& throws = settings_.grenades;
    std::erase_if(job.thrown, [&](const Thrown& one) { return now >= one.lost; });
    const auto made = throws.purposes.size() - job.purposes.size();
    if (now < job.until && made < static_cast<std::size_t>(throws.most))
        for (auto purpose = job.purposes.begin(); purpose != job.purposes.end(); ++purpose)
        {
            const auto man = std::find_if(job.men.begin(), job.men.end(), [&](const Man& one) {
                return one.there &&
                       std::none_of(job.thrown.begin(), job.thrown.end(),
                                    [&](const Thrown& other) { return other.who == one.who; }) &&
                       world.can_throw(one.who, *purpose, job.targets.front());
            });
            if (man == job.men.end())
                continue;
            world.clear_clip(man->who);
            world.own(man->who, 0);
            // The throw may be told of while it is made.
            job.thrown.push_back({man->who, now + throws.longest});
            if (!world.throw_in(man->who, *purpose, job.targets.front()))
            {
                job.thrown.pop_back();
                continue;
            }
            tell("breach.grenade", job, man->who, now, "thrown");
            world.say(man->who, "grenade", job.at);
            job.purposes.erase(purpose);
            if (job.targets.size() > 1)
                job.targets.erase(job.targets.begin()); // the next one goes somewhere else
            job.until = now + throws.ask;
            return;
        }
    if (now >= job.until && job.targets.size() > 1 && made < static_cast<std::size_t>(throws.most) && !fight)
    {
        // Nobody finds a way to that place, not off a wall either.
        job.targets.erase(job.targets.begin());
        job.until = now + throws.ask;
        return;
    }
    // Nobody has one left, or a pause runs: nothing is worth waiting for.
    const bool left = std::any_of(job.men.begin(), job.men.end(), [&](const Man& man) {
        return std::any_of(job.purposes.begin(), job.purposes.end(),
                           [&](const std::string& purpose) { return world.may_throw(man.who, purpose); });
    });
    if (!left)
        job.until = std::min(job.until, now);
    // From beside the frame no throw may fit through it: the first one steps in front of it.
    if (now >= job.until && made == 0 && left && !fight && throws.stands > 0 && job.stepped == kNoHandle)
    {
        Man& man = job.men.front();
        job.stepped = man.who;
        job.targets = {job.target};
        move(world, man, in_front(job, throws.stands), settings_.stack_seconds);
        job.until = now + throws.ask + settings_.stack_seconds;
        return;
    }
    // Whoever stepped out goes behind the wall again as soon as it has left his hand.
    if (Man* const man = man_in(job, job.stepped); man && made > 0 && apart(man->goal, man->spot) > settings_.reach &&
                                                   !world.throwing(man->who))
        move(world, *man, man->spot, settings_.stack_seconds);
    if (!job.thrown.empty() || now < job.clear_at)
        return; // all wait until it has gone off
    if (now < job.until && made < static_cast<std::size_t>(throws.most) && !job.purposes.empty() && !fight)
        return;
    signal(world, job, settings_.go_clip, "go");
    begin_entry(world, job, now);
}

void BreachCore::begin_entry(BreachWorld& world, Job& job, double now)
{
    // From here on it is about who is left.
    const std::size_t go_in = job.men.size() - std::min(job.men.size() - 1, rear_of(job.men.size()));
    // With the door gone more of the room can be seen than before.
    spatial::ClearingPlan now_open =
        world.plan(job.men.front().at, job.at + job.inward * static_cast<float>(settings_.reach), job.men.size());
    if (now_open.found && !now_open.interior.empty() &&
        static_cast<double>(distance_2d(now_open.threshold.centre, job.at)) <=
            static_cast<double>(job.plan.threshold.width))
        job.plan = std::move(now_open);
    job.corners.clear();
    for (const spatial::HiddenCorner& corner : job.plan.corners)
        job.corners.push_back({corner.position});
    for (std::size_t i = 0; i < job.men.size(); ++i)
    {
        Man& man = job.men[i];
        world.clear_clip(man.who);
        world.own(man.who, 0);
        man.there = man.inside = man.goes = man.rear = false;
        man.called = true;
        man.due = now + settings_.entry_delay + settings_.entry_gap * static_cast<double>(i);
        man.looks.clear();
        man.look_until = 0;
        if (i >= go_in || i >= job.plan.interior.size())
        {
            man.rear = true;
            tell("breach.role", job, man.who, now, "rear");
            if (man.who == job.breacher && !job.plan.stack.empty())
                world.send(man.who, settings_.moves, job.plan.stack.front().position, settings_.entry_seconds,
                           settings_.priority);
            else
                stay(world, man);
            continue; // he keeps the door
        }
        man.goes = true;
        tell("breach.role", job, man.who, now, i == 0 ? "point" : "clear");
        // Out of the way of those who go in first.
        if (i > 0 && man.who == job.breacher && settings_.methods[job.method].stands > 0 && !job.plan.stack.empty())
            world.send(man.who, settings_.moves, job.plan.stack.front().position, settings_.entry_seconds,
                       settings_.priority);
        else if (i > 0)
            stay(world, man);
        const spatial::InteriorPoint& point = job.plan.interior[i];
        man.goal = point.position;
        for (const std::size_t corner : point.corners)
            if (corner < job.plan.corners.size())
                man.looks.push_back({job.plan.corners[corner].position, true});
        // And everything between them, from one end of his sector to the other.
        float span = std::fmod(point.sector_to - point.sector_from, 360.0f);
        if (span <= 0)
            span += 360;
        const double turn = settings_.turn > 0 ? settings_.turn : static_cast<double>(span);
        const int steps = std::max(1, static_cast<int>(std::ceil(static_cast<double>(span) / turn)));
        for (int step = 0; step <= steps; ++step)
        {
            const float yaw = (point.sector_from + span * static_cast<float>(step) / static_cast<float>(steps)) *
                              std::numbers::pi_v<float> / 180;
            man.looks.push_back({point.position + Vec3{std::cos(yaw), std::sin(yaw), 0} *
                                                      static_cast<float>(settings_.gather)});
        }
    }
    job.phase = Phase::enter;
}

// He turns from corner to corner. What a mate has seen into meanwhile he leaves out.
void BreachCore::sweep(BreachWorld& world, Job& job, Man& man, double now)
{
    const auto seen = [&](const Look& look) {
        return look.corner && std::any_of(job.corners.begin(), job.corners.end(), [&](const Corner& corner) {
                   return corner.seen && apart(corner.at, look.at) <= 0;
               });
    };
    if (now < man.look_until)
        return;
    if (man.look_until > 0 && !man.looks.empty())
        man.looks.erase(man.looks.begin());
    while (!man.looks.empty() && seen(man.looks.front()))
        man.looks.erase(man.looks.begin());
    if (man.looks.empty())
        return;
    const double dwell = kernel_.stream("breach").range(settings_.dwell.low, settings_.dwell.high);
    man.look_until = now + dwell;
    world.look(man.who, eyes_on(man.looks.front().at), dwell, true);
}

void BreachCore::enter(BreachWorld& world, Job& job, bool fight, double now)
{
    for (Man& man : job.men)
    {
        if (!man.goes)
        {
            // Nobody comes up behind them.
            world.look(man.who, eyes_on(job.at - job.inward * static_cast<float>(settings_.gather)), settings_.think,
                       true);
            continue;
        }
        if (!man.inside)
        {
            if (now < man.due)
            {
                // The others keep the doorway covered.
                world.look(man.who, eyes_on(job.at + job.inward * static_cast<float>(settings_.reach)),
                           settings_.think, true);
                continue;
            }
            man.inside = true;
            man.due = now + settings_.entry_seconds;
            world.send(man.who, settings_.moves, man.goal, settings_.entry_seconds, settings_.priority);
            if (!man.looks.empty())
                world.look(man.who, eyes_on(man.looks.front().at), settings_.entry_seconds, false);
            tell("breach.entered", job, man.who, now);
        }
        if (!man.there)
        {
            if (static_cast<double>(distance_2d(man.at, man.goal)) > settings_.reach && now < man.due)
                continue;
            man.there = true;
            if (!fight)
                stay(world, man);
        }
        if (!fight)
            sweep(world, job, man, now);
    }
}

// Corners nobody could look into from his place: 1 goes, another one covers him. True: none is left.
bool BreachCore::check_corners(BreachWorld& world, Job& job, double now)
{
    const auto busy = [&](Handle who) {
        return std::any_of(job.corners.begin(), job.corners.end(), [&](const Corner& corner) {
            return !corner.seen && (corner.checker == who || corner.cover == who);
        });
    };
    const auto next = [&](const Vec3& at) {
        Man* best = nullptr;
        for (Man& man : job.men)
            if (man.inside && !busy(man.who) && (!best || apart(man.at, at) < apart(best->at, at)))
                best = &man;
        return best;
    };
    bool left = false;
    for (Corner& corner : job.corners)
    {
        if (corner.seen)
            continue;
        const auto man = std::find_if(job.men.begin(), job.men.end(),
                                      [&](const Man& one) { return one.who == corner.checker; });
        if (corner.checker != kNoHandle && man == job.men.end())
            corner.checker = corner.cover = kNoHandle; // he fell on the way, somebody else goes
        else if (corner.checker != kNoHandle)
        {
            if (now < corner.until && apart(man->at, corner.at) > settings_.corner_reach)
            {
                left = true;
                continue;
            }
            corner.seen = true; // or nobody can get there
            world.look(man->who, eyes_on(corner.at), settings_.dwell.high, true);
            stay(world, *man);
            continue;
        }
        left = true;
        Man* const goes = next(corner.at);
        if (!goes)
            continue; // when 1 of them is free again
        corner.checker = goes->who;
        corner.until = now + settings_.corner_seconds;
        world.send(goes->who, settings_.moves, corner.at, settings_.corner_seconds, settings_.priority);
        world.look(goes->who, eyes_on(corner.at), settings_.corner_seconds, false);
        if (Man* const covers = next(corner.at))
        {
            corner.cover = covers->who;
            world.look(covers->who, eyes_on(corner.at), settings_.corner_seconds, true);
        }
    }
    return !left || std::none_of(job.men.begin(), job.men.end(), [](const Man& man) { return man.inside; });
}

// Until the squad knows that it is locked. False: it is over.
bool BreachCore::find_out(BreachWorld& world, Job& job, double now)
{
    Man* const man = man_in(job, job.breacher);
    const auto over = [&](const char* why) {
        finish(world, job, "breach.stopped", why, now);
        return false;
    };
    if (!man)
        return over("men");
    switch (job.phase)
    {
    case Phase::probe:
        if (!man->there)
            return now < job.until || over("stack");
        job.phase = Phase::rattle;
        job.loop_at = now;
        job.until =
            now + settings_.try_at + kernel_.stream("breach").range(settings_.answer.low, settings_.answer.high);
        if (!settings_.try_clip.empty() && world.clip_seconds(man->who, settings_.try_clip) > 0 &&
            world.play(man->who, settings_.try_clip, job.at))
            job.loop_at = now + settings_.try_at;
        return true;
    case Phase::rattle:
        if (now >= job.loop_at && !job.rattled)
        {
            job.rattled = true;
            world.try_door(man->who, job.door, settings_.try_row);
        }
        if (now < job.until)
            return true;
        world.clear_clip(man->who);
        if (!world.locked(job.door))
            return over("open");
        world.say(man->who, "locked", job.at);
        tell("breach.locked", job, man->who, now);
        job.phase = Phase::planning;
        job.until = now + kernel_.stream("breach").range(settings_.planning.low, settings_.planning.high);
        return true;
    default:
        return now < job.until || call(world, job, now) || over("method");
    }
}

bool BreachCore::step(BreachWorld& world, const SecuritySquad& squad, Job& job, double now)
{
    for (auto man = job.men.begin(); man != job.men.end();)
    {
        const SecurityMan* const facts = man_of(squad, man->who);
        if (facts && facts->fit)
        {
            man->at = facts->at;
            ++man;
            continue;
        }
        if (facts)
            release(world, *man);
        const Man fallen = *man;
        man = job.men.erase(man);
        if (job.phase >= Phase::enter)
        {
            const auto next = man - job.men.begin();
            replace(job, fallen, now);
            man = job.men.begin() + next;
        }
    }
    const bool outside = job.phase < Phase::enter;
    const bool fight = squad.enemy != kNoHandle && squad.enemy_age <= 0;
    if (job.men.empty() || (outside && (job.men.size() < static_cast<std::size_t>(settings_.least) ||
                                        (fight && job.phase < Phase::opens))))
    {
        finish(world, job, "breach.stopped", fight ? "contact" : "men", now);
        return false;
    }
    if (job.phase < Phase::opens && !job.open && !world.shut(job.door, job.at, job.inward))
    {
        if (job.phase < Phase::gather)
        {
            finish(world, job, "breach.stopped", "open", now); // nothing to break, each goes his way
            return false;
        }
        // Somebody opened it for them.
        go(world, squad, job, now);
        return true;
    }
    if (job.phase > Phase::gather && job.phase < Phase::opens && !job.open &&
        std::none_of(job.men.begin(), job.men.end(), [&](const Man& man) { return man.who == job.breacher; }))
    {
        // Another one takes over from the beginning, or they find another way.
        job.tried.clear();
        if (!choose(world, job, world.locked(job.door)))
        {
            finish(world, job, "breach.stopped", "method", now);
            return false;
        }
        job.phase = Phase::ready;
        job.until = now + settings_.ready.low;
    }
    if (outside)
        stand(world, job, now);
    if (job.phase < Phase::gather)
        return find_out(world, job, now);
    const BreachMethod& method = settings_.methods[job.method];
    const auto work = [&] {
        job.phase = Phase::work;
        job.until = now + method.seconds;
        job.loop_at = now;
        const double begin = method.clips.begin.empty() ? 0 : world.clip_seconds(job.breacher, method.clips.begin);
        if (method.seconds > 0 && begin > 0 && world.play(job.breacher, method.clips.begin, job.at))
            job.loop_at = now + begin;
        world.prepare(job.breacher, job.door, method.script_row,
                      method.seconds + (method.countdown ? settings_.count * settings_.count_seconds : 0), job.inward);
        world.say(job.breacher, "work", job.at);
    };
    const auto count = [&] {
        job.phase = Phase::count;
        job.left = method.countdown ? settings_.count : 0;
        job.until = job.loop_at = now;
    };
    switch (job.phase)
    {
    case Phase::probe:
    case Phase::rattle:
    case Phase::planning:
        break; // above
    case Phase::gather:
    {
        const auto there = static_cast<std::size_t>(
            std::count_if(job.men.begin(), job.men.end(), [](const Man& man) { return man.there; }));
        const Man* const opens = man_in(job, job.breacher);
        const bool breacher = job.open || (opens && opens->there);
        if (there < job.men.size() && now < job.until)
            return true;
        if (!breacher || there < static_cast<std::size_t>(settings_.least))
        {
            finish(world, job, "breach.stopped", "stack", now);
            return false;
        }
        job.phase = Phase::ready;
        job.until = now + kernel_.stream("breach").range(settings_.ready.low, settings_.ready.high);
        tell("breach.ready", job, job.men.front().who, now);
        signal(world, job, settings_.ready_clip, "ready");
        return true;
    }
    case Phase::ready:
        if (now < job.until)
            return true;
        if (job.open)
        {
            go(world, squad, job, now);
            return true;
        }
        if (Man* const man = man_in(job, job.breacher); man && method.stands > 0)
        {
            move(world, *man, in_front(job, method.stands), settings_.stack_seconds);
            job.phase = Phase::approach;
            job.until = now + settings_.stack_seconds;
            return true;
        }
        work();
        return true;
    case Phase::approach:
    case Phase::back:
        if (!man_in(job, job.breacher)->there)
        {
            if (now < job.until)
                return true;
            finish(world, job, "breach.stopped", "stack", now);
            return false;
        }
        if (job.phase == Phase::approach)
            work();
        else
            count();
        return true;
    case Phase::work:
        if (now < job.until)
        {
            loop(world, job, method.clips.loop, now);
            return true;
        }
        if (!method.clips.loop.empty())
            world.clear_clip(job.breacher);
        if (const double end = method.clips.end.empty() ? 0 : world.clip_seconds(job.breacher, method.clips.end);
            end > 0 && !job.ended)
        {
            job.ended = true;
            job.loop_at = job.until = now + end;
            world.play(job.breacher, method.clips.end, job.at);
            return true;
        }
        job.ended = false;
        if (method.back && !job.plan.stack.empty())
        {
            move(world, *man_in(job, job.breacher), job.plan.stack.front().position, settings_.stack_seconds);
            job.phase = Phase::back;
            job.until = now + settings_.stack_seconds;
            return true;
        }
        count();
        return true;
    case Phase::count:
        loop(world, job, method.wait_clip, now);
        if (now < job.until)
            return true;
        if (job.left > 0)
        {
            tell("breach.count", job, job.men.front().who, now, nullptr, job.left);
            signal(world, job, {}, ("count_" + std::to_string(job.left)).c_str());
            --job.left;
            job.until = now + settings_.count_seconds;
            return true;
        }
        job.phase = Phase::strike;
        job.until = now;
        if (!method.strike_clip.empty() && world.clip_seconds(job.breacher, method.strike_clip) > 0 &&
            world.play(job.breacher, method.strike_clip, job.at))
            job.until = now + method.strike_at;
        [[fallthrough]];
    case Phase::strike:
        if (now < job.until)
            return true;
        world.open(job.breacher, job.door, method.script_row, job.at, job.inward);
        tell("breach.opened", job, job.breacher, now, method.id.c_str());
        job.phase = Phase::opens;
        job.until = now + settings_.opens_in;
        return true;
    case Phase::opens:
        if (!world.shut(job.door, job.at, job.inward))
        {
            go(world, squad, job, now);
            return true;
        }
        if (now < job.until)
            return true;
        world.say(job.breacher, "jammed", job.at);
        if (fight || !choose(world, job, world.locked(job.door)))
        {
            finish(world, job, "breach.stopped", "jammed", now);
            return false;
        }
        job.phase = Phase::ready;
        job.until = now + settings_.ready.low;
        return true;
    case Phase::grenades:
        throw_grenades(world, job, fight, now);
        return true;
    case Phase::enter:
    {
        enter(world, job, fight, now);
        for (Corner& corner : job.corners)
            corner.seen = corner.seen || std::any_of(job.men.begin(), job.men.end(), [&](const Man& man) {
                              return man.inside && world.in_view(man.who, eyes_on(corner.at), settings_.cone);
                          });
        const auto all = [&](auto&& test) {
            return std::all_of(job.men.begin(), job.men.end(), [&](const Man& man) { return !man.goes || test(man); });
        };
        // In a fight nobody stops in the doorway, but once inside each fights as he likes.
        if (fight && all([](const Man& man) { return man.there; }))
        {
            finish(world, job, "breach.done", "contact", now);
            return false;
        }
        if (fight || !all([](const Man& man) { return man.there && man.looks.empty(); }))
            return true;
        job.phase = Phase::corners;
        return true;
    }
    case Phase::corners:
        if (fight)
        {
            finish(world, job, "breach.done", "contact", now);
            return false;
        }
        if (!check_corners(world, job, now))
            return true;
        job.phase = Phase::hold;
        job.until = now + settings_.hold_seconds;
        signal(world, job, {}, "clear");
        return true;
    case Phase::hold:
        if (!fight && now < job.until)
            return true;
        finish(world, job, "breach.done", fight ? "contact" : "clear", now);
        return false;
    }
    return false;
}

void BreachCore::tick(BreachWorld& world, const std::vector<SecuritySquad>& squads, double now)
{
    for (auto row = jobs_.begin(); row != jobs_.end();)
    {
        const auto squad =
            std::find_if(squads.begin(), squads.end(), [&](const SecuritySquad& one) { return one.id == row->first; });
        if (squad == squads.end() || !settings_.enabled || settings_.methods.empty())
        {
            finish(world, row->second, "breach.stopped", "men", now);
            row = jobs_.erase(row);
        }
        else
            row = step(world, *squad, row->second, now) ? std::next(row) : jobs_.erase(row);
    }
    if (settings_.enabled && !settings_.methods.empty())
        for (const SecuritySquad& squad : squads)
            if (!jobs_.contains(squad.id))
                think(world, squad, now);
    // Nobody known was meant, or his squad is at a door already.
    std::erase_if(wanted_, [&](const Wanted& one) { return one.until <= 0 || now >= one.until; });
    std::erase_if(rested_, [&](const auto& one) { return one.second <= now; });
}
} // namespace npci
