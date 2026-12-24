#include "senses_board.hpp"

#include <algorithm>
#include <cmath>

#include "../knowledge/script_entries.hpp"

namespace npci
{
namespace
{
const char* sense_name(Sense sense)
{
    switch (sense)
    {
    case Sense::sight:
        return "sight";
    case Sense::hearing:
        return "hearing";
    case Sense::pain:
        return "pain";
    case Sense::word:
        return "word";
    default:
        return "given";
    }
}

Event percept_event(const char* prefix, const Percept& percept, double now)
{
    Event event;
    event.kind = std::string(prefix) + sense_name(percept.sense);
    event.time = now;
    event.source = percept.observer;
    event.subject = percept.target;
    event.at(percept.position);
    event.set("error", static_cast<double>(percept.error_radius));
    event.set("perceived", percept.time);
    if (percept.speaker != kNoHandle)
        event.set("speaker", static_cast<double>(percept.speaker));
    return event;
}
} // namespace

void SensesBoard::configure(const SensesSettings& settings)
{
    const std::lock_guard<std::mutex> guard(lock_);
    settings_ = settings;
    ready_ = true;
}

bool SensesBoard::ready() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return ready_;
}

SensesSettings SensesBoard::settings() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return settings_;
}

void SensesBoard::clear()
{
    const std::lock_guard<std::mutex> guard(lock_);
    written_.clear();
    held_back_.clear();
    waiting_.clear();
    percepts_.clear();
    watches_.clear();
    seen_.clear();
    looks_.clear();
    cloaked_.clear();
    pressure_.clear();
    disoriented_.clear();
    ordered_pressure_.clear();
    person_.clear();
    reaction_.clear();
    ear_.clear();
    gates_.clear();
    noises_.clear();
    heard_.clear();
    emitters_.clear();
}

void SensesBoard::forget(Handle who)
{
    const std::lock_guard<std::mutex> guard(lock_);
    const auto part = [&](const auto& entry) { return entry.first.first == who || entry.first.second == who; };
    const auto his = [&](const Percept& percept) { return percept.observer == who; };
    std::erase_if(watches_, part);
    std::erase_if(seen_, part);
    std::erase_if(looks_, part);
    std::erase_if(heard_, [&](const auto& entry) { return entry.first.first.first == who; });
    std::erase_if(noises_, [&](const Noise& noise) { return noise.event.source == who; });
    std::erase_if(written_, [&](const Written& entry) { return his(entry.percept); });
    std::erase_if(held_back_, his);
    std::erase_if(waiting_, his);
    pressure_.erase(who);
    disoriented_.erase(who);
    ordered_pressure_.erase(who);
    person_.erase(who);
    reaction_.erase(who);
    ear_.erase(who);
    gates_.erase(who);
}

void SensesBoard::set_delivery(bool works)
{
    const std::lock_guard<std::mutex> guard(lock_);
    delivery_ = works;
}

bool SensesBoard::closed(Handle soldier) const
{
    if (const auto own = gates_.find(soldier); own != gates_.end())
        return own->second;
    return gate_ ? *gate_ : settings_.sharing.gate_squad;
}

ShareSettings SensesBoard::sharing_of(Handle soldier) const
{
    ShareSettings result = settings_.sharing;
    if (gate_ || gates_.contains(soldier))
        result.gate_squad = result.gate_spotting = closed(soldier);
    return result;
}

void SensesBoard::set_sound(SoundFn sound)
{
    const std::lock_guard<std::mutex> guard(lock_);
    sound_ = std::move(sound);
}

std::set<Handle> SensesBoard::looked_for() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    std::set<Handle> result;
    for (const auto& [key, watch] : watches_)
        result.insert(key.second);
    return result;
}

void SensesBoard::set_cloaked(std::set<Handle> who)
{
    const std::lock_guard<std::mutex> guard(lock_);
    cloaked_ = std::move(who);
}

SensesBoard::Answer SensesBoard::written(const WriteReasons& reasons, MemoryWrite write, Percept percept,
                                         const Vec3& listener)
{
    const std::lock_guard<std::mutex> guard(lock_);
    Answer result;
    const Vec3 source = percept.position;
    result.place = source;
    if (!ready_ || write.own_report)
        return result;
    const ShareSettings sharing = sharing_of(percept.observer);
    write.talks = delivery_ && (write.talks || !sharing.needs_weapon);
    result.answer = answer_write(sharing, reasons, write);
    percept.sense = sense_of(reasons, write);
    if (percept.sense == Sense::hearing)
    {
        const auto ear = ear_.find(percept.observer);
        const HeardPlace heard = heard_place(settings_.hearing, listener, percept.position,
                                             ear != ear_.end() ? ear->second.first : 0.0,
                                             ear != ear_.end() ? ear->second.second : 0.0);
        percept.position = heard.position;
        percept.error_radius = heard.error_radius;
        if (result.answer == WriteAnswer::blur)
            result.place = heard.position;
    }
    if (percept.sense == Sense::sight)
        seen_[{percept.observer, percept.target}] = percept.time;
    if (result.answer == WriteAnswer::hold)
    {
        // The soldier learns it when a squadmate has said it.
        ++held_;
        held_back_.push_back(percept);
    }
    else
        written_.push_back({percept, source, listener});
    return result;
}

double SensesBoard::pressure_on(Handle observer) const
{
    if (const auto ordered = ordered_pressure_.find(observer); ordered != ordered_pressure_.end())
        return ordered->second;
    const auto known = pressure_.find(observer);
    return known != pressure_.end() ? known->second : 0.0;
}

bool SensesBoard::look(Handle observer, Handle target, Look conditions, const Vec3& from, const Vec3& to, bool engine,
                       double now)
{
    const std::lock_guard<std::mutex> guard(lock_);
    if (!ready_)
        return engine;
    const Pair key{observer, target};
    Watch& watch = watches_[key];
    const double step = now - watch.at;
    if (watch.at < 0 || step < 0 || step > settings_.notice.forget_after)
    {
        watch.engine = false;
        watch.glimpsed = false;
        watch.told = false;
    }
    else if (step > 0)
        watch.speed = static_cast<double>(distance(to, watch.place)) / step;
    if (watch.at < 0 || step != 0)
    {
        watch.place = to;
        watch.at = now;
    }
    watch.from = from;
    watch.engine = watch.engine || engine;

    conditions.distance = distance(from, to);
    conditions.speed = watch.speed;
    if (const auto known = looks_.find(key); known != looks_.end())
    {
        conditions.exposed = known->second.look.exposed;
        conditions.light = known->second.look.light;
    }
    conditions.concealed = conditions.concealed || cloaked_.contains(target);
    conditions.pressure = pressure_on(observer);
    if (const auto dazed = disoriented_.find(observer); dazed != disoriented_.end())
        conditions.disoriented = dazed->second;
    if (const auto known = person_.find(observer); known != person_.end())
        conditions.person = known->second;
    if (const auto known = reaction_.find(observer); known != reaction_.end())
        conditions.reaction = known->second;
    const bool made_out = watch.notice.look(settings_, conditions, now);
    // Up close the game's own delay does not count either.
    watch.engine = watch.engine || (made_out && watch.notice.at_once());
    const bool noticed = made_out && watch.engine;
    if (noticed)
        seen_[key] = now;
    return noticed;
}

void SensesBoard::set_emitter(const std::string& id, const Emitter& emitter)
{
    const std::lock_guard<std::mutex> guard(lock_);
    emitters_[id] = emitter;
}

bool SensesBoard::remove_emitter(const std::string& id)
{
    const std::lock_guard<std::mutex> guard(lock_);
    return emitters_.erase(id) > 0;
}

std::map<std::string, SensesBoard::Emitter> SensesBoard::emitters() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return emitters_;
}

void SensesBoard::move_emitters(const std::function<bool(Handle, Vec3&)>& at, double now)
{
    std::map<Handle, std::optional<Vec3>> places; // empty: he is gone
    for (const auto& [id, emitter] : emitters())
        if (emitter.on != kNoHandle && !places.contains(emitter.on))
        {
            Vec3 place = emitter.at;
            const bool there = at(emitter.on, place);
            places[emitter.on] = there ? std::optional<Vec3>(place) : std::nullopt;
        }
    const std::lock_guard<std::mutex> guard(lock_);
    std::erase_if(emitters_, [&](auto& entry) {
        Emitter& emitter = entry.second;
        if (emitter.until >= 0 && now >= emitter.until)
            return true;
        const auto place = places.find(emitter.on);
        if (place == places.end())
            return false;
        if (place->second)
            emitter.at = *place->second;
        return !place->second;
    });
}

double SensesBoard::ambience(const Vec3& ear, double now, const AwayFn& away) const
{
    std::map<std::string, Emitter> all;
    HearingSettings hearing;
    {
        const std::lock_guard<std::mutex> guard(lock_);
        if (emitters_.empty())
            return 0;
        all = emitters_;
        hearing = settings_.hearing;
    }
    double loudest = 0;
    for (const auto& [id, emitter] : all)
        if (emitter.until < 0 || now < emitter.until)
        {
            const double straight = loudness(hearing, emitter.range,
                                             static_cast<double>(distance(ear, emitter.at)));
            // Walls only make it quieter, so nobody has to look when it does not matter.
            if (straight > loudest)
                loudest = std::max(loudest, away ? loudness(hearing, emitter.range, away(emitter)) : straight);
        }
    return loudest;
}

bool SensesBoard::noise(Handle listener, const Vec3& here, Handle owner, const Vec3& source, const NoiseRow& row,
                        double now, double range)
{
    std::unique_lock<std::mutex> guard(lock_);
    if (!ready_)
        return false;
    const auto [last, fresh] = heard_.try_emplace({{listener, owner}, row.stimulus}, now);
    if (!fresh && now - last->second < settings_.hearing.repeat_after)
        return false;
    last->second = now;
    const SoundFn sound = sound_;
    guard.unlock();
    SoundWay way;
    const bool traced = sound && sound(source, here, way);
    guard.lock();
    const auto ear = ear_.find(listener);
    const HeardPlace heard =
        heard_place(settings_.hearing, here, source, ear != ear_.end() ? ear->second.first : 0.0,
                    ear != ear_.end() ? ear->second.second : 0.0, traced ? way.length : -1.0);
    Noise next;
    next.due = now + settings_.hearing.react;
    next.event.kind = "perception.noise";
    next.event.time = next.due;
    next.event.source = listener;
    next.event.subject = row.places ? owner : kNoHandle;
    next.event.at(heard.position);
    next.event.set("error", static_cast<double>(heard.error_radius));
    next.event.set("distance", traced ? way.length : static_cast<double>(distance(here, heard.position)));
    if (traced && !way.direct)
    {
        next.event.set("from_x", static_cast<double>(way.from.x));
        next.event.set("from_y", static_cast<double>(way.from.y));
        next.event.set("from_z", static_cast<double>(way.from.z));
    }
    if (row.own_range && range > 0)
        next.event.set("range", range);
    next.event.set("stimulus", std::string_view(row.stimulus));
    noises_.push_back(std::move(next));
    return true;
}

// What the engine wrote at once was blurred by the straight line. The mind gets it by the way the sound took.
void SensesBoard::trace(Written& heard) const
{
    if (!heard.way)
        return;
    const SoundWay& way = *heard.way;
    const auto ear = ear_.find(heard.percept.observer);
    const HeardPlace place = heard_place(settings_.hearing, heard.listener, heard.source,
                                         ear != ear_.end() ? ear->second.first : 0.0,
                                         ear != ear_.end() ? ear->second.second : 0.0, way.length);
    heard.percept.position = place.position;
    heard.percept.error_radius = place.error_radius;
    heard.percept.heard_from = way.from;
    heard.percept.has_heard_from = !way.direct;
}

void SensesBoard::collect(std::vector<Written>& written, double now)
{
    percepts_.clear();
    for (Written& entry : written)
    {
        const bool heard = entry.percept.sense == Sense::hearing;
        if (heard)
            trace(entry);
        (heard ? waiting_ : percepts_).push_back(entry.percept);
    }
    std::erase_if(waiting_, [&](const Percept& percept) {
        if (now - percept.time < settings_.hearing.react)
            return false;
        percepts_.push_back(percept);
        return true;
    });
}

void SensesBoard::draw_errors(Kernel& kernel)
{
    const auto draw = [&](Handle who) {
        Random& random = kernel.stream("senses.hearing", who);
        const double x = random.range(-1, 1);
        ear_[who] = {x, random.range(-1, 1)};
        if (!person_.contains(who))
            person_[who] = kernel.stream("senses.person", who).range(-1, 1);
    };
    for (const auto& [key, watch] : watches_)
        if (!ear_.contains(key.first))
            draw(key.first);
    // Only somebody who heard something needs a new error for the next noise.
    for (const Percept& percept : percepts_)
        if (percept.sense == Sense::hearing || !ear_.contains(percept.observer))
            draw(percept.observer);
    for (const Noise& noise : noises_)
        if (noise.due <= kernel.now() || !ear_.contains(noise.event.source))
            draw(noise.event.source);
}

void SensesBoard::watch_events(Kernel& kernel, double now, std::vector<Event>& events)
{
    const bool wanted = kernel.wanted("perception.noticed");
    for (auto& [key, watch] : watches_)
    {
        const double progress = watch.notice.progress(settings_.notice, now);
        const bool noticed = progress >= 1 && watch.engine;
        const char* kind = nullptr;
        if (noticed && !watch.told)
        {
            watch.told = true;
            kind = wanted ? "perception.noticed" : nullptr;
        }
        else if (!watch.glimpsed && progress < 1 && progress >= settings_.notice.glimpse_at)
        {
            watch.glimpsed = true;
            kind = "perception.glimpse";
        }
        if (!kind)
            continue;
        Event event;
        event.kind = kind;
        event.time = now;
        event.source = key.first;
        // A glimpse does not tell who it was.
        event.subject = noticed ? key.second : kNoHandle;
        event.at(watch.place);
        event.set("progress", progress);
        event.set("distance", static_cast<double>(distance(watch.from, watch.place)));
        events.push_back(std::move(event));
    }
}

void SensesBoard::prune(double now)
{
    std::erase_if(watches_, [&](const auto& entry) { return entry.second.notice.over(settings_.notice, now); });
    std::erase_if(seen_, [&](const auto& entry) { return now - entry.second > settings_.notice.remember; });
    std::erase_if(looks_, [&](auto& entry) {
        if (entry.second.used < 0 || watches_.contains(entry.first))
            entry.second.used = now;
        return now - entry.second.used > settings_.notice.remember;
    });
    std::erase_if(heard_, [&](const auto& entry) { return now - entry.second > settings_.hearing.repeat_after; });
}

void SensesBoard::tick(Kernel& kernel, double now)
{
    std::vector<Event> events;
    std::vector<Written> written;
    SoundFn sound;
    {
        const std::lock_guard<std::mutex> guard(lock_);
        if (!ready_)
            return;
        written.swap(written_);
        sound = sound_;
    }
    for (Written& entry : written)
        if (SoundWay way; entry.percept.sense == Sense::hearing && sound && sound(entry.source, entry.listener, way))
            entry.way = way;
    {
        const std::lock_guard<std::mutex> guard(lock_);
        if (!ready_)
            return;
        collect(written, now);
        draw_errors(kernel);
        watch_events(kernel, now, events);
        std::erase_if(noises_, [&](Noise& noise) {
            if (noise.due > now)
                return false;
            events.push_back(std::move(noise.event));
            return true;
        });
        for (const Percept& percept : percepts_)
            if (kernel.wanted(std::string("perception.") + sense_name(percept.sense)))
                events.push_back(percept_event("perception.", percept, now));
        if (kernel.wanted("perception.held_word"))
            for (const Percept& percept : held_back_)
                events.push_back(percept_event("perception.held_", percept, now));
        held_back_.clear();
        prune(now);
    }
    for (Event& event : events)
        kernel.publish(std::move(event));
}

std::vector<Handle> SensesBoard::seen_now(Handle observer, double now) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    std::vector<Handle> result;
    for (auto entry = seen_.lower_bound({observer, 0}); entry != seen_.end() && entry->first.first == observer;
         ++entry)
        if (now - entry->second <= settings_.notice.forget_after)
            result.push_back(entry->first.second);
    return result;
}

bool SensesBoard::sees(Handle observer, Handle target, double now) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    const auto entry = seen_.find({observer, target});
    return entry != seen_.end() && now - entry->second <= settings_.notice.forget_after;
}

double SensesBoard::notice_progress(Handle observer, Handle target, double now) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    const auto watch = watches_.find({observer, target});
    return watch != watches_.end() ? watch->second.notice.progress(settings_.notice, now) : 0.0;
}

std::vector<std::pair<Handle, double>> SensesBoard::notices(Handle observer, double now) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    std::vector<std::pair<Handle, double>> result;
    for (auto entry = watches_.lower_bound({observer, 0});
         entry != watches_.end() && entry->first.first == observer; ++entry)
        result.emplace_back(entry->first.second, entry->second.notice.progress(settings_.notice, now));
    return result;
}

void SensesBoard::set_notice(Handle observer, Handle target, double share, double now)
{
    const std::lock_guard<std::mutex> guard(lock_);
    Watch& watch = watches_[{observer, target}];
    watch.notice.assume(share, now);
    watch.told = false;
}

const std::vector<Percept>& SensesBoard::percepts() const
{
    return percepts_;
}

std::vector<Handle> SensesBoard::observers() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    std::vector<Handle> result;
    for (const auto& [key, watch] : watches_)
        if (result.empty() || result.back() != key.first)
            result.push_back(key.first);
    return result;
}

void SensesBoard::set_look(Handle observer, Handle target, const LookConditions& look)
{
    const std::lock_guard<std::mutex> guard(lock_);
    looks_[{observer, target}].look = look;
}

LookConditions SensesBoard::look_of(Handle observer, Handle target) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    const auto known = looks_.find({observer, target});
    return known != looks_.end() ? known->second.look : LookConditions{};
}

void SensesBoard::set_pressure(Handle observer, double pressure)
{
    const std::lock_guard<std::mutex> guard(lock_);
    pressure_[observer] = std::clamp(pressure, 0.0, 1.0);
}

void SensesBoard::set_disoriented(Handle observer, double strength)
{
    const std::lock_guard<std::mutex> guard(lock_);
    if (strength > 0)
        disoriented_[observer] = std::min(strength, 1.0);
    else
        disoriented_.erase(observer);
}

void SensesBoard::order_pressure(Handle observer, std::optional<double> pressure)
{
    const std::lock_guard<std::mutex> guard(lock_);
    if (pressure)
        ordered_pressure_[observer] = std::clamp(*pressure, 0.0, 1.0);
    else
        ordered_pressure_.erase(observer);
}

double SensesBoard::pressure(Handle observer) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return pressure_on(observer);
}

void SensesBoard::set_person(Handle observer, double person)
{
    const std::lock_guard<std::mutex> guard(lock_);
    person_[observer] = std::clamp(person, -1.0, 1.0);
}

void SensesBoard::set_reaction(Handle observer, double reaction)
{
    const std::lock_guard<std::mutex> guard(lock_);
    reaction_[observer] = reaction;
}

double SensesBoard::person(Handle observer) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    const auto known = person_.find(observer);
    return known != person_.end() ? known->second : 0.0;
}

void SensesBoard::set_gate(Handle soldier, std::optional<bool> shut)
{
    const std::lock_guard<std::mutex> guard(lock_);
    if (soldier == kNoHandle)
        gate_ = shut;
    else if (shut)
        gates_[soldier] = *shut;
    else
        gates_.erase(soldier);
}

bool SensesBoard::gate(Handle soldier) const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return closed(soldier);
}

bool SensesBoard::gated() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return ready_ && delivery_ && closed(kNoHandle);
}

std::uint64_t SensesBoard::held() const
{
    const std::lock_guard<std::mutex> guard(lock_);
    return held_;
}

void SensesBoard::set_held(std::uint64_t count)
{
    const std::lock_guard<std::mutex> guard(lock_);
    held_ = count;
}

void register_senses(Registry& registry, SensesBoard& board, Kernel& kernel, Problems* problems)
{
    using Kind = Value::Kind;
    ScriptEntries entries(registry, "senses", problems);
    SensesBoard* const b = &board;
    Kernel* const k = &kernel;
    const auto needs = [](std::string_view name, Kind kind, std::string_view about = {}) {
        return ScriptEntries::needs(name, kind, about);
    };
    const auto takes = [](std::string_view name, Kind kind, std::string_view about = {}) {
        return ScriptEntries::takes(name, kind, about);
    };
    // A gate is a boolean, or null to go back to senses.json.
    const auto gate_from = [](const Value& in, std::optional<bool>& out, std::string& error) {
        if (in.kind == Kind::boolean)
            out = in.boolean;
        else if (in.kind != Kind::none)
        {
            error = "needs true, false or null";
            return false;
        }
        return true;
    };
    const auto gate_changed = [k](Handle soldier, bool closed) {
        Event event;
        event.kind = "senses.gate_changed";
        event.time = k->now();
        event.source = soldier;
        event.set("closed", closed ? 1.0 : 0.0);
        k->publish(std::move(event));
    };

    entries.read_only(
        "visible", "Opponents he sees now, after his notice time", Scope::soldier, Kind::list,
        [b, k](std::uint64_t who, Value& out, std::string&) {
            out = Value::array();
            for (const Handle target : b->seen_now(static_cast<Handle>(who), k->now()))
                out.add(Value::ent(target));
            return true;
        },
        "The game's own sight test decides what is in view. Use senses.notice to speed it up, senses.set_look to make "
        "a target harder to see and knowledge.tell to let him know of somebody.");
    entries.property(
        "notice", "How far he is with noticing each target he looks at, as a list of { who, progress }",
        Scope::soldier, Kind::list,
        [b, k](std::uint64_t who, Value& out, std::string&) {
            out = Value::array();
            for (const auto& [target, progress] : b->notices(static_cast<Handle>(who), k->now()))
                out.add(Value::object().set("who", Value::ent(target)).set("progress", Value::num(progress)));
            return true;
        },
        [b, k](std::uint64_t who, const Value& in, std::string& error) {
            for (const Value& row : in.list)
                if (row.entity_or("who", kNoHandle) == kNoHandle || row.number_or("progress", -1) < 0 ||
                    row.number_or("progress", -1) > 1)
                {
                    error = "every row needs the entity who and progress from 0 to 1";
                    return false;
                }
            for (const Value& row : in.list)
                b->set_notice(static_cast<Handle>(who), row.entity_or("who", kNoHandle), row.number_or("progress", 0),
                              k->now());
            return true;
        });
    entries.property(
        "pressure", "How much fire narrows his view, 0 to 1. Null gives it back to the squad module",
        Scope::soldier, Kind::none,
        [b](std::uint64_t who, Value& out, std::string&) {
            out = Value::num(b->pressure(static_cast<Handle>(who)));
            return true;
        },
        [b](std::uint64_t who, const Value& in, std::string& error) {
            if (in.kind == Kind::none)
                b->order_pressure(static_cast<Handle>(who), std::nullopt);
            else if (in.kind == Kind::number && in.number >= 0 && in.number <= 1)
                b->order_pressure(static_cast<Handle>(who), in.number);
            else
            {
                error = "needs a number from 0 to 1, or null";
                return false;
            }
            return true;
        });
    entries.property(
        "slowness", "How much slower than others he notices things, -1 to 1", Scope::soldier, Kind::number,
        [b](std::uint64_t who, Value& out, std::string&) {
            out = Value::num(b->person(static_cast<Handle>(who)));
            return true;
        },
        [b](std::uint64_t who, const Value& in, std::string& error) {
            if (!(in.number >= -1 && in.number <= 1))
            {
                error = "needs a number from -1 to 1";
                return false;
            }
            b->set_person(static_cast<Handle>(who), in.number);
            return true;
        });
    entries.property(
        "share_gate", "True: what teammates know has to be said to him. Null follows the global gate", Scope::soldier,
        Kind::none,
        [b](std::uint64_t who, Value& out, std::string&) {
            out = Value::flag(b->gate(static_cast<Handle>(who)));
            return true;
        },
        [b, gate_from, gate_changed](std::uint64_t who, const Value& in, std::string& error) {
            std::optional<bool> closed;
            if (!gate_from(in, closed, error))
                return false;
            b->set_gate(static_cast<Handle>(who), closed);
            gate_changed(static_cast<Handle>(who), b->gate(static_cast<Handle>(who)));
            return true;
        });
    entries.property(
        "share_gate_all", "The share gate of everybody without a gate of his own. Null follows senses.json",
        Scope::global, Kind::none,
        [b](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(b->gate(kNoHandle));
            return true;
        },
        [b, gate_from, gate_changed](std::uint64_t, const Value& in, std::string& error) {
            std::optional<bool> closed;
            if (!gate_from(in, closed, error))
                return false;
            b->set_gate(kNoHandle, closed);
            gate_changed(kNoHandle, b->gate(kNoHandle));
            return true;
        });
    entries.property(
        "held_reports", "How many of the game's silent reports were held back. A counter, 0 starts it again",
        Scope::global, Kind::number,
        [b](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(b->held()));
            return true;
        },
        [b](std::uint64_t, const Value& in, std::string& error) {
            if (!(in.number >= 0))
            {
                error = "a count cannot be below 0";
                return false;
            }
            b->set_held(static_cast<std::uint64_t>(in.number));
            return true;
        });
    entries.read_only(
        "percepts", "What soldiers perceived in this tick", Scope::global, Kind::list,
        [b](std::uint64_t, Value& out, std::string&) {
            out = Value::array();
            for (const Percept& percept : b->percepts())
                out.add(Value::object()
                            .set("observer", Value::ent(percept.observer))
                            .set("who", Value::ent(percept.target))
                            .set("sense", Value::str(sense_name(percept.sense)))
                            .set("position", Value::vec(percept.position))
                            .set("error", Value::num(static_cast<double>(percept.error_radius)))
                            .set("time", Value::num(percept.time)));
            return true;
        },
        "A record of what the game's senses did in this tick, over when it is read. Use senses.make_noise or "
        "knowledge.tell to add to what soldiers know.");

    entries.query("sees", "Whether a soldier sees somebody now",
                  {needs("soldier", Kind::entity), needs("who", Kind::entity)}, Kind::boolean,
                  [b, k](const Value& args, Value& out, std::string&) {
                      out = Value::flag(b->sees(args.entity_or("soldier", kNoHandle), args.entity_or("who", kNoHandle),
                                                k->now()));
                      return true;
                  });
    entries.query("look", "How well a target can be seen: { exposed, light }",
                  {needs("soldier", Kind::entity), needs("who", Kind::entity)}, Kind::table,
                  [b](const Value& args, Value& out, std::string&) {
                      const LookConditions look =
                          b->look_of(args.entity_or("soldier", kNoHandle), args.entity_or("who", kNoHandle));
                      out = Value::object()
                                .set("exposed", Value::num(look.exposed))
                                .set("light", Value::num(look.light));
                      return true;
                  });
    entries.query("notice_time", "Seconds a soldier would need to notice somebody",
                  {needs("distance", Kind::number), takes("angle", Kind::number, "degrees off his view direction"),
                   takes("exposed", Kind::number), takes("light", Kind::number), takes("speed", Kind::number),
                   takes("pressure", Kind::number), takes("disoriented", Kind::number, "0 to 1"),
                   takes("vigilance", Kind::text, "idle, alert or combat")},
                  Kind::number, [b](const Value& args, Value& out, std::string& error) {
                      Look look;
                      look.distance = static_cast<float>(args.number_or("distance", 0));
                      look.angle = args.number_or("angle", look.angle);
                      look.exposed = args.number_or("exposed", look.exposed);
                      look.light = args.number_or("light", look.light);
                      look.speed = args.number_or("speed", look.speed);
                      look.pressure = args.number_or("pressure", look.pressure);
                      look.disoriented = args.number_or("disoriented", look.disoriented);
                      const std::string_view vigilance = args.text_or("vigilance", "idle");
                      if (vigilance == "combat")
                          look.vigilance = Vigilance::combat;
                      else if (vigilance == "alert")
                          look.vigilance = Vigilance::alert;
                      else if (vigilance != "idle")
                      {
                          error = "vigilance is idle, alert or combat";
                          return false;
                      }
                      const SensesSettings settings = b->settings();
                      if (!can_notice(settings, look))
                      {
                          error = "too little of him shows to be noticed at all";
                          return false;
                      }
                      out = Value::num(notice_time(settings.notice, look));
                      return true;
                  });
    entries.query("answer_zone", "What a hazard or an ability calls for, from what can be observed about it",
                  {needs("position", Kind::vector), needs("radius", Kind::number), takes("harms", Kind::boolean),
                   takes("blocks_sight", Kind::boolean), takes("conceals_user", Kind::boolean),
                   takes("displaces", Kind::boolean), takes("exit", Kind::vector), takes("last", Kind::vector)},
                  Kind::table, [b](const Value& args, Value& out, std::string&) {
                      ZoneTraits zone;
                      vector_of(args, "position", zone.position);
                      zone.radius = static_cast<float>(args.number_or("radius", 0));
                      zone.harms = args.flag_or("harms", false);
                      zone.blocks_sight = args.flag_or("blocks_sight", false);
                      zone.conceals_user = args.flag_or("conceals_user", false);
                      zone.displaces = args.flag_or("displaces", false);
                      zone.has_exit = vector_of(args, "exit", zone.exit);
                      Vec3 last;
                      const bool known = vector_of(args, "last", last);
                      const ZoneAnswer answer = answer_zone(b->settings().zones, zone, known ? &last : nullptr);
                      Value watch = Value::array();
                      for (const Vec3& place : answer.watch)
                          watch.add(Value::vec(place));
                      out = Value::object()
                                .set("leave", Value::flag(answer.leave))
                                .set("hold_sector", Value::flag(answer.hold_sector))
                                .set("search_near", Value::flag(answer.search_near))
                                .set("watch_exit", Value::flag(answer.watch_exit))
                                .set("keep_out", Value::num(static_cast<double>(answer.keep_out)))
                                .set("notice_distance", Value::num(static_cast<double>(answer.notice_distance)))
                                .set("watch", watch);
                      return true;
                  });
    entries.command("set_look", "Says how well a soldier can see a target while he looks at it",
                    {needs("soldier", Kind::entity), needs("who", Kind::entity), takes("exposed", Kind::number),
                     takes("light", Kind::number)},
                    Kind::none, [b](const Value& args, Value&, std::string& error) {
                        const Handle soldier = args.entity_or("soldier", kNoHandle);
                        const Handle target = args.entity_or("who", kNoHandle);
                        LookConditions look = b->look_of(soldier, target);
                        look.exposed = args.number_or("exposed", look.exposed);
                        look.light = args.number_or("light", look.light);
                        if (!(look.exposed >= 0 && look.exposed <= 1 && look.light >= 0 && look.light <= 1))
                        {
                            error = "exposed and light go from 0 to 1";
                            return false;
                        }
                        b->set_look(soldier, target, look);
                        return true;
                    });
    entries.command("make_noise", "Lets a soldier hear something, with the error and the delay of a real noise",
                    {needs("soldier", Kind::entity), needs("ear", Kind::vector, "where he stands"),
                     needs("position", Kind::vector), needs("stimulus", Kind::text, "a row of alert.json"),
                     takes("owner", Kind::entity)},
                    Kind::boolean, [b, k](const Value& args, Value& out, std::string&) {
                        NoiseRow row;
                        row.stimulus = std::string(args.text_or("stimulus", ""));
                        const Handle owner = args.entity_or("owner", kNoHandle);
                        row.places = owner != kNoHandle;
                        Vec3 ear, source;
                        vector_of(args, "ear", ear);
                        vector_of(args, "position", source);
                        out = Value::flag(
                            b->noise(args.entity_or("soldier", kNoHandle), ear, owner, source, row, k->now()));
                        return true;
                    });

    entries.command("add_ambient",
                    "Something that makes noise all the time. Quieter noises are lost in it, and it alarms nobody",
                    {needs("id", Kind::text, "the same id again replaces it"),
                     takes("position", Kind::vector), takes("on", Kind::entity, "it moves with this entity"),
                     needs("range", Kind::number, "units it carries, more is louder"),
                     takes("seconds", Kind::number, "0 or left out: until it is taken away")},
                    Kind::boolean, [b, k](const Value& args, Value& out, std::string& error) {
                        SensesBoard::Emitter emitter;
                        emitter.on = args.entity_or("on", kNoHandle);
                        if (!vector_of(args, "position", emitter.at) && emitter.on == kNoHandle)
                        {
                            error = "needs a position or an entity";
                            return false;
                        }
                        emitter.range = args.number_or("range", 0);
                        const double seconds = args.number_or("seconds", 0);
                        emitter.until = seconds > 0 ? k->now() + seconds : -1;
                        b->set_emitter(std::string(args.text_or("id", "")), emitter);
                        out = Value::flag(true);
                        return true;
                    });
    entries.command("remove_ambient", "Ends a lasting noise", {needs("id", Kind::text)}, Kind::boolean,
                    [b](const Value& args, Value& out, std::string&) {
                        out = Value::flag(b->remove_emitter(std::string(args.text_or("id", ""))));
                        return true;
                    });
    entries.query("ambience", "How loud the lasting noises are at a place, 0: none carries that far. 1 is the edge",
                  {needs("position", Kind::vector)}, Kind::number, [b, k](const Value& args, Value& out, std::string&) {
                      Vec3 ear;
                      vector_of(args, "position", ear);
                      out = Value::num(b->ambience(ear, k->now()));
                      return true;
                  });
    entries.event("ambient.started", "A lasting noise began. It moves with the source, else it stays at the position",
                  {needs("id", Kind::text), needs("range", Kind::number, "units it carries"),
                   takes("seconds", Kind::number, "0: until ambient.stopped")});
    entries.event("ambient.stopped", "A lasting noise ended", {needs("id", Kind::text)});
    entries.event("weapon.held", "The source holds another weapon or changed what is on it",
                  {needs("held", Kind::text, "the name of the weapon and of each mod, with spaces between")});

    const std::vector<Param> percept_fields{needs("error", Kind::number, "radius the place may be off by"),
                                            needs("perceived", Kind::number, "game time"),
                                            takes("speaker", Kind::number, "handle of who shared it")};
    entries.event("perception.sight", "A soldier sees the subject. Only built while somebody watches", percept_fields);
    entries.event("perception.hearing", "A soldier heard the subject. Only built while somebody watches",
                  percept_fields);
    entries.event("perception.pain", "The subject hurt a soldier. Only built while somebody watches", percept_fields);
    entries.event("perception.word", "The game shared what a teammate knows. Only built while somebody watches",
                  percept_fields);
    entries.event("perception.given", "The level's script or a rule of the game told a soldier. Only built while "
                                      "somebody watches",
                  percept_fields);
    entries.event("perception.held_word", "The game wanted to share something and the gate held it back. Only built "
                                          "while somebody watches",
                  percept_fields);
    entries.event("perception.noticed", "A soldier noticed the subject. Only built while somebody watches",
                  {needs("progress", Kind::number), needs("distance", Kind::number)});
    entries.event("perception.glimpse", "A soldier feels that something is there and does not know what",
                  {needs("progress", Kind::number), needs("distance", Kind::number)});
    entries.event("perception.noise", "A soldier heard a noise",
                  {needs("error", Kind::number), needs("distance", Kind::number, "the way the sound took"),
                   needs("stimulus", Kind::text, "a row of alert.json"),
                   takes("from_x", Kind::number, "the opening it came in by, only when it did not come straight"),
                   takes("from_y", Kind::number), takes("from_z", Kind::number)});
    entries.event("senses.gate_changed", "A share gate was opened or closed. Without a source it is everybody's",
                  {needs("closed", Kind::number, "1 closed, 0 open")});
}
} // namespace npci
