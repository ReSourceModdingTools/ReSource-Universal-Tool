#include "security_core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../comms/facts.hpp"

namespace npci
{
void read_between(const Json& from, const char* name, Between& out, const std::string& where, Problems& problems)
{
    const Json* const pair = member(from, name);
    if (pair && pair->IsArray() && pair->Size() == 2 && (*pair)[0].IsNumber() && (*pair)[1].IsNumber() &&
        (*pair)[0].GetDouble() >= 0 && (*pair)[1].GetDouble() >= (*pair)[0].GetDouble())
        out = {(*pair)[0].GetDouble(), (*pair)[1].GetDouble()};
    else
        problems.push_back(where + "." + name + " is not 2 numbers, the smaller first");
}

// A row for the scripts: "name value value ..." per line, the table it is from first.
void read_rules(const Json& document, const char* table, const std::vector<std::string_view>& known,
                std::vector<std::string>& out, Problems& problems)
{
    const Json* const rows = member(document, table);
    if (!rows)
        return;
    if (!rows->IsArray() && !rows->IsObject())
    {
        problems.push_back(std::string(table) + " is not a list");
        return;
    }
    for (rapidjson::SizeType i = 0; i < (rows->IsArray() ? rows->Size() : 1); ++i)
    {
        const Json& row = rows->IsArray() ? (*rows)[i] : *rows;
        const std::string where = std::string(table) + " " + std::to_string(i);
        if (!row.IsObject())
        {
            problems.push_back(where + " is not an object");
            continue;
        }
        report_unknown_keys(row, known, where, problems);
        std::string lines = std::string("table ") + table + "\n";
        for (const std::string_view name : known)
        {
            const std::string key(name);
            std::string words;
            const Json* const value = member(row, key.c_str());
            if (value && value->IsArray() && !value->Empty() && !(*value)[0].IsString())
            {
                // Numbers, or lists of numbers 1 after the other.
                const auto add = [&words](const Json& one) {
                    if (one.IsNumber())
                        words += (words.empty() ? "" : " ") + std::to_string(one.GetDouble());
                };
                for (const Json& one : value->GetArray())
                    if (one.IsArray())
                        std::for_each(one.Begin(), one.End(), add);
                    else
                        add(one);
            }
            else if (double number = 0; real(row, key.c_str(), number))
                words = std::to_string(number);
            else if (bool yes = false; flag(row, key.c_str(), yes))
                words = yes ? "1" : "0";
            else if (!text(row, key.c_str(), words))
                for (const std::string& word : texts(row, key.c_str()))
                    words += (words.empty() ? "" : " ") + word;
            if (!words.empty())
                lines += key + " " + words + "\n";
        }
        out.push_back(std::move(lines));
    }
}

namespace
{
constexpr double kFullTurn = 6.283185307179586;

void read_news(const Json& from, SecurityNews& out, const std::string& where, Problems& problems)
{
    if (!text(from, "stimulus", out.stimulus) || out.stimulus.empty())
        problems.push_back(where + ".stimulus is missing");
    read_number(from, "strength", 0, false, out.strength, where, problems);
}

struct ScriptTable
{
    const char* name;
    std::vector<std::string_view> keys;
};

// The tables sv_npc_intellect_security.gnut works by. Each row says by script names or models which props it is for.
const std::vector<ScriptTable> kScriptTables = {
    {"sensors",
     {"id", "names", "models", "kind", "team", "trips", "size", "angles", "lens", "eye", "cone", "range", "seconds",
      "cloak_range", "pattern", "order", "turn", "speed", "sensitivity", "damage", "every", "effect", "spacing",
      "follows", "ignores", "sound", "again", "alarm_radius", "alarm_seconds", "alarm_error", "siren"}},
    {"devices",
     {"id", "names", "models", "does", "prompt", "seconds", "sound", "done", "again", "noise", "lasts", "every",
      "plays", "reach", "blocked", "near", "locked", "opens", "off_for", "holster", "kinds", "repairs"}},
    {"speakers", {"id", "names", "models", "siren", "repeat", "noise"}},
    {"intercom", {"id", "on", "lines", "after", "every", "again", "reach"}},
    {"callouts", {"id", "on", "lines", "chance", "again"}},
    {"noises", {"id", "names", "models", "classes", "range"}},
    {"areas", {"id", "names", "models", "classes", "size", "radius", "suspicion", "search"}},
    {"throwables", {"id", "weapon", "noise", "sound", "every", "lasts", "bounces"}},
    {"gas_barrel",
     {"health", "most", "near", "gas_radius", "gas_seconds", "gas_height", "delay", "look", "aim_seconds"}},
};

double away_from(const Vec3& a, const Vec3& b)
{
    return static_cast<double>(distance(a, b));
}

bool for_team(const AlarmCall& call, int team)
{
    return call.team != 0 ? team == call.team : team != call.against;
}
} // namespace

bool read_security_settings(std::string_view text_in, SecuritySettings& out, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(text_in, document, error))
    {
        problems.push_back(error);
        return false;
    }
    if (!document.IsObject())
    {
        problems.push_back("not an object");
        return false;
    }
    report_unknown_keys(document,
                        {"format", "enabled", "look", "prefers", "report", "alarm", "repair", "scripts", "sensors", "devices",
                         "speakers", "intercom", "callouts", "noises", "areas", "throwables", "gas_barrel"},
                        "file", problems);
    flag(document, "enabled", out.enabled);
    read_number(document, "look", 0, false, out.look, "file", problems);
    text(document, "prefers", out.prefers);
    if (const Json* const row = member(document, "report"); row && row->IsObject())
    {
        report_unknown_keys(*row,
                            {"enabled", "after", "every", "error", "radius", "squads", "fresh", "stimulus", "strength"},
                            "report", problems);
        ReportSettings& to = out.report;
        to.enabled = true;
        flag(*row, "enabled", to.enabled);
        read_between(*row, "after", to.after, "report", problems);
        read_between(*row, "every", to.every, "report", problems);
        read_between(*row, "error", to.error, "report", problems);
        read_number(*row, "radius", 0, true, to.radius, "report", problems);
        double squads = 0;
        read_number(*row, "squads", 0, false, squads, "report", problems);
        to.squads = static_cast<int>(squads);
        read_number(*row, "fresh", 0, false, to.fresh, "report", problems);
        read_news(*row, to.news, "report", problems);
    }
    if (const Json* const row = member(document, "alarm"); row && row->IsObject())
    {
        report_unknown_keys(*row,
                            {"enabled", "chance", "after", "call", "retry", "radius", "seconds", "again", "every",
                             "blocked", "reach", "error", "stimulus", "strength"},
                            "alarm", problems);
        AlarmSettings& to = out.alarm;
        to.enabled = true;
        flag(*row, "enabled", to.enabled);
        read_number(*row, "chance", 0, true, to.chance, "alarm", problems);
        read_between(*row, "after", to.after, "alarm", problems);
        read_between(*row, "call", to.call, "alarm", problems);
        read_between(*row, "retry", to.retry, "alarm", problems);
        read_between(*row, "error", to.error, "alarm", problems);
        read_number(*row, "radius", 0, true, to.radius, "alarm", problems);
        read_number(*row, "seconds", 0, true, to.seconds, "alarm", problems);
        read_number(*row, "again", 0, false, to.again, "alarm", problems);
        read_number(*row, "every", 0, true, to.every, "alarm", problems);
        read_number(*row, "blocked", 0, false, to.blocked, "alarm", problems);
        read_number(*row, "reach", 0, false, to.reach, "alarm", problems);
        read_news(*row, to.news, "alarm", problems);
    }
    if (const Json* const row = member(document, "repair"); row && row->IsObject())
    {
        report_unknown_keys(*row,
                            {"enabled", "notice", "sight", "prefers", "only_prefers", "chance", "retry", "walk",
                             "priority", "reach", "reach_up", "seconds", "stimulus", "strength", "clips"},
                            "repair", problems);
        RepairSettings& to = out.repair;
        to.enabled = true;
        flag(*row, "enabled", to.enabled);
        flag(*row, "sight", to.sight);
        flag(*row, "only_prefers", to.only_prefers);
        text(*row, "prefers", to.prefers);
        read_number(*row, "notice", 0, true, to.notice, "repair", problems);
        read_number(*row, "chance", 0, false, to.chance, "repair", problems);
        read_number(*row, "retry", 0, true, to.retry, "repair", problems);
        read_number(*row, "walk", 0, true, to.walk, "repair", problems);
        read_number(*row, "priority", 0, false, to.priority, "repair", problems);
        read_number(*row, "reach", 0, true, to.reach, "repair", problems);
        read_number(*row, "reach_up", 0, true, to.reach_up, "repair", problems);
        read_number(*row, "seconds", 0, true, to.seconds, "repair", problems);
        read_news(*row, to.news, "repair", problems);
        if (const Json* const clips = member(*row, "clips"); clips && clips->IsArray())
            for (const Json& one : clips->GetArray())
            {
                RepairClips set;
                if (one.IsObject())
                {
                    report_unknown_keys(one, {"begin", "loop", "end"}, "repair.clips", problems);
                    text(one, "begin", set.begin);
                    text(one, "loop", set.loop);
                    text(one, "end", set.end);
                }
                if (set.loop.empty())
                    problems.push_back("repair.clips has a row without loop");
                else
                    to.clips.push_back(std::move(set));
            }
    }
    read_rules(document, "scripts", {"scan", "look"}, out.script_rules, problems);
    for (const ScriptTable& table : kScriptTables)
        read_rules(document, table.name, table.keys, out.script_rules, problems);
    return true;
}

void SecurityCore::configure(SecuritySettings settings)
{
    settings_ = std::move(settings);
}

void SecurityCore::clear()
{
    nets_.clear();
    alarms_.clear();
    quiet_.clear();
}

void SecurityCore::restored(const Vec3& at)
{
    std::erase_if(quiet_, [&](const Quiet& row) { return !row.calls_only && away_from(row.at, at) < 1; });
}

Handle SecurityCore::caller(SquadId squad) const
{
    const auto known = nets_.find(squad);
    return known == nets_.end() ? kNoHandle : known->second.caller;
}

double SecurityCore::draw(const Between& span)
{
    return span.high > span.low ? kernel_.stream("security").range(span.low, span.high) : span.low;
}

Vec3 SecurityCore::roughly(SecurityWorld& world, const Vec3& place, const Between& error)
{
    const double off = draw(error);
    const double way = kernel_.stream("security").range(0, kFullTurn);
    return world.settle(place + Vec3{static_cast<float>(std::cos(way) * off), static_cast<float>(std::sin(way) * off), 0});
}

const SecurityMan* SecurityCore::speaker(const SecuritySquad& squad) const
{
    const SecurityMan* out = nullptr;
    if (squad.radio)
        for (const SecurityMan& man : squad.men)
            if (man.fit && (!out || (man.prefers && !out->prefers)))
                out = &man;
    return out;
}

bool SecurityCore::quiet(const Vec3& at, bool call) const
{
    return std::any_of(quiet_.begin(), quiet_.end(), [&](const Quiet& row) {
        return (call || !row.calls_only) && away_from(row.at, at) <= row.radius;
    });
}

void SecurityCore::say(const char* kind, Handle who, SquadId squad, const Vec3& at, double now, const char* why)
{
    Event event;
    event.kind = kind;
    event.time = now;
    event.source = who;
    event.squad = squad;
    event.at(at);
    if (why)
        event.set("why", std::string_view(why));
    kernel_.publish(std::move(event));
}

void SecurityCore::tick(SecurityWorld& world, const std::vector<SecuritySquad>& squads, double now)
{
    if (!settings_.enabled)
        return;
    quiet_.erase(std::remove_if(quiet_.begin(), quiet_.end(), [&](const Quiet& row) { return now >= row.until; }),
                 quiet_.end());
    for (auto at = nets_.begin(); at != nets_.end();)
        at = std::none_of(squads.begin(), squads.end(), [&](const SecuritySquad& row) { return row.id == at->first; })
                 ? nets_.erase(at)
                 : std::next(at);
    for (const SecuritySquad& squad : squads)
    {
        Net& net = nets_[squad.id];
        if (squad.level != AlertLevel::combat)
        {
            // The fight is over, but who speaks already speaks on.
            net.fight_since = -1;
            if (net.caller == kNoHandle)
                continue;
        }
        else if (net.fight_since < 0)
        {
            net.fight_since = now;
            net.report_at = now + draw(settings_.report.after);
            net.call_at = now + draw(settings_.alarm.after);
        }
        step_call(world, squad, net, now);
        if (net.caller == kNoHandle && net.fight_since >= 0)
            step_report(world, squads, squad, net, now);
    }
    step_alarms(world, squads, now);
}

void SecurityCore::step_report(SecurityWorld& world, const std::vector<SecuritySquad>& squads,
                               const SecuritySquad& squad, Net& net, double now)
{
    const ReportSettings& set = settings_.report;
    if (!set.enabled || now < net.report_at || squad.enemy == kNoHandle || squad.enemy_age > set.fresh)
        return;
    const SecurityMan* const man = speaker(squad);
    if (!man)
        return;
    std::vector<std::pair<double, const SecuritySquad*>> near;
    for (const SecuritySquad& other : squads)
    {
        if (other.id == squad.id || other.team != squad.team || !other.radio || other.level == AlertLevel::combat ||
            other.men.empty())
            continue;
        const double away = away_from(other.men.front().at, man->at);
        if (away <= set.radius)
            near.emplace_back(away, &other);
    }
    // Nobody to tell: he looks again at the next one that is due.
    net.report_at = now + draw(set.every);
    if (near.empty())
        return;
    std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (set.squads > 0 && near.size() > static_cast<std::size_t>(set.squads))
        near.resize(static_cast<std::size_t>(set.squads));
    // 1 call, so all of them hear the same wrong place.
    const Vec3 where = roughly(world, squad.enemy_at, set.error);
    say("alarm.report", man->who, squad.id, where, now);
    for (const auto& [away, other] : near)
        for (const SecurityMan& one : other->men)
            world.tell(one.who, set.news, where);
}

void SecurityCore::step_call(SecurityWorld& world, const SecuritySquad& squad, Net& net, double now)
{
    const AlarmSettings& set = settings_.alarm;
    if (net.caller != kNoHandle)
    {
        const auto man = std::find_if(squad.men.begin(), squad.men.end(),
                                      [&](const SecurityMan& row) { return row.who == net.caller; });
        const char* why = nullptr;
        if (man == squad.men.end() || !man->fit)
            why = "caller";
        else if (!squad.radio)
            why = "no_signal";
        if (!why && now < net.call_ends)
            return;
        const Handle who = std::exchange(net.caller, kNoHandle);
        net.call_at = now + draw(set.retry);
        if (why)
            say("alarm.call_cut", who, squad.id, net.where, now, why);
        else
        {
            AlarmCall call;
            call.team = squad.team;
            call.at = man->at;
            call.cause = net.where;
            call.radius = set.radius;
            call.by = who;
            raise(call, now);
        }
        return;
    }
    if (!set.enabled || now < net.call_at || squad.enemy == kNoHandle || squad.enemy_age > settings_.report.fresh)
        return;
    const SecurityMan* const man = speaker(squad);
    if (!man)
        return;
    const bool blares = std::any_of(alarms_.begin(), alarms_.end(), [&](const Alarm& row) {
        return !row.call.silent && for_team(row.call, squad.team) && away_from(row.call.at, man->at) <= row.call.radius;
    });
    net.call_at = now + draw(set.retry);
    if (blares || quiet(man->at, true) || !kernel_.stream("security").chance(set.chance))
        return;
    net.caller = man->who;
    net.call_ends = now + draw(set.call);
    net.where = roughly(world, squad.enemy_at, set.error);
    say("alarm.call_started", man->who, squad.id, net.where, now);
}

std::uint64_t SecurityCore::raise(const AlarmCall& call, double now)
{
    // A squad's call is held back by the pause after an alarm as well, that is asked when the call begins.
    if (!settings_.enabled || quiet(call.at, false))
        return 0;
    const double seconds = call.seconds > 0 ? call.seconds : settings_.alarm.seconds;
    if (!call.silent && call.by != kNoHandle)
        for (Alarm& row : alarms_)
            if (row.call.by == call.by && !row.call.silent)
            {
                row.call = call;
                row.until = now + seconds;
                row.next = std::min(row.next, now + settings_.alarm.every);
                return row.id;
            }
    Alarm row;
    row.id = next_++;
    row.call = call;
    row.until = now + seconds;
    row.next = now;
    alarms_.push_back(row);
    if (call.silent)
        return row.id;
    Event event;
    event.kind = "alarm.raised";
    event.time = now;
    event.source = call.by;
    event.at(call.at);
    event.set("id", static_cast<double>(row.id)).set("team", static_cast<double>(call.team));
    event.set("radius", call.radius).set("seconds", seconds);
    kernel_.publish(std::move(event));
    return row.id;
}

void SecurityCore::over(const Alarm& alarm, const char* why, Handle by, double now)
{
    Event event;
    event.kind = "alarm.over";
    event.time = now;
    event.source = by;
    event.at(alarm.call.at);
    event.set("id", static_cast<double>(alarm.id)).set("radius", alarm.call.radius);
    event.set("why", std::string_view(why));
    kernel_.publish(std::move(event));
}

int SecurityCore::hacked(const Vec3& at, double reach, double blocked, Handle by, double now)
{
    const AlarmSettings& set = settings_.alarm;
    if (reach < 0)
        reach = set.reach;
    if (blocked < 0)
        blocked = set.blocked;
    int ended = 0;
    for (auto row = alarms_.begin(); row != alarms_.end();)
    {
        if (away_from(row->call.at, at) > (reach > 0 ? reach : row->call.radius))
        {
            ++row;
            continue;
        }
        if (!row->call.silent)
        {
            over(*row, "hacked", by, now);
            ++ended;
        }
        row = alarms_.erase(row);
    }
    if (blocked > 0)
        quiet_.push_back({at, reach > 0 ? reach : set.radius, now + blocked, false});
    return ended;
}

void SecurityCore::step_alarms(SecurityWorld& world, const std::vector<SecuritySquad>& squads, double now)
{
    const AlarmSettings& set = settings_.alarm;
    for (auto row = alarms_.begin(); row != alarms_.end();)
    {
        AlarmCall& call = row->call;
        if (!call.silent && now >= row->until)
        {
            over(*row, "time", kNoHandle, now);
            if (set.again > 0)
                quiet_.push_back({call.at, call.radius, now + set.again, true});
            row = alarms_.erase(row);
            continue;
        }
        if (now >= row->next)
        {
            row->next = now + set.every;
            if (call.error.high > 0)
                call.cause = roughly(world, call.cause, std::exchange(call.error, Between{}));
            for (const SecuritySquad& squad : squads)
                if (for_team(call, squad.team) && squad.level != AlertLevel::combat)
                    for (const SecurityMan& man : squad.men)
                        if (away_from(man.at, call.at) <= call.radius)
                            world.tell(man.who, set.news, call.cause);
            if (call.silent)
            {
                row = alarms_.erase(row);
                continue;
            }
        }
        ++row;
    }
}
} // namespace npci
