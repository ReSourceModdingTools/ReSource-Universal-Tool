#include "remains_core.hpp"

#include <algorithm>
#include <cmath>

#include "../actuation/number_fields.hpp"
#include "../knowledge/script_entries.hpp"

namespace npci
{
bool read_remains_settings(std::string_view source, RemainsSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(source, "npc-intellect-remains-v1", document, problems))
        return false;
    RemainsSettings read;
    if (!read_numbers(document, {{"keep_seconds", &read.keep_seconds}},
                      {"format", "about", "script_jobs", "body_event", "weapon_event", "convars"}, "remains.json", problems))
        return false;
    if (const Json* const jobs = member(document, "script_jobs"); jobs && jobs->IsObject())
    {
        report_unknown_keys(*jobs, {"about", "keep_bodies", "pose_body", "remove_body", "convar", "light_weapon"},
                            "remains.json script_jobs", problems);
        text(*jobs, "keep_bodies", read.keep_bodies);
        text(*jobs, "pose_body", read.pose_body);
        text(*jobs, "remove_body", read.remove_body);
        text(*jobs, "convar", read.convar);
        text(*jobs, "light_weapon", read.light_weapon);
    }
    text(document, "body_event", read.body_event);
    text(document, "weapon_event", read.weapon_event);
    if (const Json* const convars = member(document, "convars"); convars && convars->IsArray())
        for (const Json& each : convars->GetArray())
        {
            std::string name, value;
            if (each.IsObject() && text(each, "name", name) && text(each, "value", value) && !name.empty())
                read.convars.emplace_back(std::move(name), std::move(value));
            else
                problems.push_back("remains.json: a row of convars needs the texts name and value");
        }
    out = std::move(read);
    return true;
}

void RemainsCore::clear()
{
    rows_.clear();
    waiting_.clear();
    next_ = 1;
    now_ = 0;
}

void RemainsCore::tick(double now)
{
    now_ = now;
    for (Row& each : rows_)
        // A clip may have carried the body somewhere else.
        if (each.body != kNoHandle && !hands_.where(each.body, each.remain.place))
            each.body = kNoHandle;
    if (settings_.keep_seconds <= 0)
        return;
    std::vector<std::uint64_t> old;
    for (const Row& each : rows_)
        if (now - each.remain.died >= settings_.keep_seconds)
            old.push_back(each.remain.id);
    for (const std::uint64_t id : old)
        remove(id);
}

void RemainsCore::died(Handle who, const Vec3& place, SquadId squad, int team)
{
    if (who == kNoHandle || std::any_of(rows_.begin(), rows_.end(),
                                        [&](const Row& each) { return each.remain.was == who; }))
        return;
    Row added;
    added.remain.id = next_++;
    added.remain.place = place;
    added.remain.was = who;
    added.remain.squad = squad;
    added.remain.team = team;
    added.remain.died = now_;
    if (const auto left = waiting_.find(who); left != waiting_.end())
    {
        added.body = left->second;
        waiting_.erase(left);
    }
    rows_.push_back(added);
    Event event;
    event.kind = "remains.added";
    event.time = now_;
    event.subject = who;
    event.squad = squad;
    event.at(place);
    event.set("team", static_cast<double>(team)).set("id", static_cast<double>(added.remain.id));
    kernel_.publish(std::move(event));
}

void RemainsCore::left_body(Handle who, Handle body)
{
    if (who == kNoHandle || body == kNoHandle)
        return;
    for (Row& each : rows_)
        if (each.remain.was == who)
        {
            each.body = body;
            return;
        }
    waiting_[who] = body;
}

std::vector<Remain> RemainsCore::near(const Vec3& place, float radius) const
{
    std::vector<Remain> out;
    for (const Row& each : rows_)
        if (distance(each.remain.place, place) <= radius)
            out.push_back(each.remain);
    return out;
}

bool RemainsCore::mark_found(std::uint64_t id, Handle by)
{
    for (Row& each : rows_)
    {
        if (each.remain.id != id)
            continue;
        if (each.remain.found)
            return false;
        each.remain.found = true;
        Event event;
        event.kind = "remains.found";
        event.time = now_;
        event.source = by;
        event.at(each.remain.place);
        event.set("team", static_cast<double>(each.remain.team)).set("id", static_cast<double>(id));
        kernel_.publish(std::move(event));
        return true;
    }
    return false;
}

std::vector<Remain> RemainsCore::all() const
{
    std::vector<Remain> out;
    out.reserve(rows_.size());
    for (const Row& each : rows_)
        out.push_back(each.remain);
    return out;
}

const RemainsCore::Row* RemainsCore::row(std::uint64_t id) const
{
    const auto at = std::find_if(rows_.begin(), rows_.end(), [&](const Row& each) { return each.remain.id == id; });
    return at == rows_.end() ? nullptr : &*at;
}

Handle RemainsCore::body(std::uint64_t id) const
{
    const Row* const found = row(id);
    return found ? found->body : kNoHandle;
}

bool RemainsCore::is_body(Handle who) const
{
    return who != kNoHandle &&
           std::any_of(rows_.begin(), rows_.end(), [&](const Row& each) { return each.body == who; });
}

bool RemainsCore::pose_body(Handle body, const std::string& clip, const Vec3& at, double yaw, double until_s)
{
    return is_body(body) && !clip.empty() && std::isfinite(yaw) && std::isfinite(until_s) &&
           hands_.pose(body, clip, at, yaw, std::max(0.0, until_s));
}

bool RemainsCore::remove(std::uint64_t id)
{
    const auto at = std::find_if(rows_.begin(), rows_.end(), [&](const Row& each) { return each.remain.id == id; });
    if (at == rows_.end())
        return false;
    if (at->body != kNoHandle)
        hands_.take_away(at->body);
    rows_.erase(at);
    return true;
}

void register_remains(Registry& registry, RemainsCore& core, Problems* problems)
{
    using Kind = Value::Kind;
    using S = ScriptEntries;
    ScriptEntries add(registry, "remains", problems);
    add.query("all", "Everybody who died in this level and is still remembered, the oldest first.", {}, Kind::list,
              [&core](const Value&, Value& out, std::string&) {
                  out = Value::array();
                  for (const Remain& each : core.all())
                  {
                      Value row = Value::object();
                      row.set("id", Value::num(static_cast<double>(each.id))).set("place", Value::vec(each.place));
                      row.set("team", Value::num(each.team)).set("died", Value::num(each.died));
                      row.set("found", Value::flag(each.found));
                      row.set("body", Value::ent(core.body(each.id)));
                      out.add(std::move(row));
                  }
                  return true;
              });
    add.command("remove", "Forgets a dead soldier and takes his body away.",
                {S::needs("id", Kind::number, "from remains.all or remains.added")}, Kind::none,
                [&core](const Value& args, Value&, std::string& error) {
                    const double id = args.number_or("id", 0);
                    if (id >= 1 && core.remove(static_cast<std::uint64_t>(id)))
                        return true;
                    error = "no dead soldier has this id";
                    return false;
                });
    add.event("remains.added", "A soldier died and can be found from now on.",
              {S::needs("subject", Kind::entity, "the dead"), S::needs("position", Kind::vector),
               S::needs("team", Kind::number), S::needs("id", Kind::number)});
    add.event("remains.found", "Somebody of his side found a dead soldier.",
              {S::needs("source", Kind::entity, "who found him"), S::needs("position", Kind::vector),
               S::needs("team", Kind::number), S::needs("id", Kind::number)});
}
} // namespace npci
