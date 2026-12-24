#include "repair_core.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace npci
{
void RepairCore::configure(RepairSettings settings)
{
    settings_ = std::move(settings);
    // They pointed into the old settings. Whoever works goes on without a clip.
    for (auto& [prop, job] : things_)
        job.clips = nullptr;
}

void RepairCore::clear()
{
    things_.clear();
}

void RepairCore::broken(const BrokenThing& thing)
{
    Job& job = things_[thing.prop];
    job.thing = thing;
    // Hacked once more: it is news to everybody.
    job.next.clear();
    job.knows.clear();
}

void RepairCore::forget(RepairWorld& world, Handle prop)
{
    const auto at = things_.find(prop);
    if (at == things_.end())
        return;
    release(world, at->second);
    things_.erase(at);
}

Handle RepairCore::worker(Handle prop) const
{
    const auto at = things_.find(prop);
    return at == things_.end() ? kNoHandle : at->second.worker;
}

bool RepairCore::busy(Handle who) const
{
    return std::any_of(things_.begin(), things_.end(), [&](const auto& row) { return row.second.worker == who; });
}

void RepairCore::say(const char* kind, const Job& job, Handle who, double now)
{
    Event event;
    event.kind = kind;
    event.time = now;
    event.source = who;
    event.subject = job.thing.prop;
    event.at(job.thing.at);
    kernel_.publish(std::move(event));
}

void RepairCore::release(RepairWorld& world, Job& job)
{
    const Handle who = std::exchange(job.worker, kNoHandle);
    const Phase was = std::exchange(job.phase, Phase::waits);
    if (who == kNoHandle)
        return;
    if (was == Phase::walks)
        world.stop_going(who);
    else
    {
        world.clear_clip(who);
        world.own(who, 0);
    }
}

bool RepairCore::send(RepairWorld& world, Job& job, Handle who, double now)
{
    if (!world.go(who, job.thing.at, settings_.walk))
        return false;
    job.worker = who;
    job.phase = Phase::walks;
    job.until = now + settings_.walk;
    say("repair.started", job, who, now);
    return true;
}

bool RepairCore::order(RepairWorld& world, Handle prop, Handle who, double now)
{
    const auto at = things_.find(prop);
    if (at == things_.end() || (busy(who) && at->second.worker != who))
        return false;
    release(world, at->second);
    return send(world, at->second, who, now);
}

void RepairCore::look(RepairWorld& world, Job& job, const std::vector<SecuritySquad>& squads, double now)
{
    for (const SecuritySquad& squad : squads)
    {
        if (squad.level == AlertLevel::combat || (job.thing.against != 0 && squad.team == job.thing.against))
            continue;
        if (const auto next = job.next.find(squad.id); next != job.next.end() && now < next->second)
            continue;
        if (!job.knows[squad.id])
        {
            const SecurityMan* finder = nullptr;
            for (const SecurityMan& man : squad.men)
                if (man.fit && static_cast<double>(distance(man.at, job.thing.at)) <= settings_.notice &&
                    (!settings_.sight || world.sees(man.who, job.thing.at)))
                {
                    finder = &man;
                    break;
                }
            if (!finder)
                continue;
            job.knows[squad.id] = true;
            say("repair.noticed", job, finder->who, now);
            world.tell(finder->who, settings_.news, job.thing.at);
        }
        job.next[squad.id] = now + settings_.retry;
        if (!kernel_.stream("security").chance(settings_.chance))
            continue;
        std::vector<const SecurityMan*> men;
        for (const SecurityMan& man : squad.men)
            if (man.fit && !busy(man.who))
                men.push_back(&man);
        std::sort(men.begin(), men.end(), [&](const SecurityMan* a, const SecurityMan* b) {
            if (a->mends != b->mends)
                return a->mends;
            return distance(a->at, job.thing.at) < distance(b->at, job.thing.at);
        });
        for (const SecurityMan* const man : men)
            if ((man->mends || !settings_.only_prefers) && send(world, job, man->who, now))
                return;
    }
}

double RepairCore::play(RepairWorld& world, const Job& job, const std::string& clip) const
{
    const double seconds = clip.empty() ? 0 : world.clip_seconds(job.worker, clip);
    return seconds > 0 && world.play(job.worker, clip, job.thing.at) ? seconds : 0;
}

void RepairCore::work(RepairWorld& world, Job& job, const SecurityMan& man, double now)
{
    if (job.phase == Phase::walks)
    {
        const Vec3 way = job.thing.at - man.at;
        if (static_cast<double>(distance_2d(man.at, job.thing.at)) > settings_.reach ||
            std::abs(static_cast<double>(way.z)) > settings_.reach_up)
        {
            if (now >= job.until)
                release(world, job);
            return;
        }
        world.stop_going(man.who);
        // The first set of clips his model has all of.
        std::vector<const RepairClips*> fit;
        for (const RepairClips& set : settings_.clips)
            if (world.clip_seconds(man.who, set.loop) > 0)
                fit.push_back(&set);
        job.clips = fit.empty() ? nullptr : fit[kernel_.stream("security").index(fit.size())];
        job.phase = Phase::begins;
        const double begins = job.clips ? world.clip_seconds(man.who, job.clips->begin) : 0;
        const double ends = job.clips ? world.clip_seconds(man.who, job.clips->end) : 0;
        world.own(man.who, now + begins + settings_.seconds + ends + 1);
        job.until = now + (job.clips ? play(world, job, job.clips->begin) : 0);
    }
    if (job.phase == Phase::begins && now >= job.until)
    {
        job.phase = Phase::works;
        job.until = now + settings_.seconds;
        job.loop_at = now;
    }
    if (job.phase == Phase::works)
    {
        if (now < job.until)
        {
            if (job.clips && now >= job.loop_at)
            {
                const double seconds = play(world, job, job.clips->loop);
                job.loop_at = now + (seconds > 0 ? seconds : settings_.seconds);
            }
            return;
        }
        // It works from here on, whatever becomes of him while he packs up.
        job.phase = Phase::ends;
        say("repair.done", job, man.who, now);
        world.mended(job.thing.prop, man.who);
        world.clear_clip(man.who);
        job.until = now + (job.clips ? play(world, job, job.clips->end) : 0);
    }
}

void RepairCore::tick(RepairWorld& world, const std::vector<SecuritySquad>& squads, double now)
{
    for (auto at = things_.begin(); at != things_.end();)
    {
        Job& job = at->second;
        const bool over = job.phase == Phase::ends ? now >= job.until : job.thing.until > 0 && now >= job.thing.until;
        if (over || (!settings_.enabled && job.worker != kNoHandle))
        {
            release(world, job);
            if (over)
            {
                at = things_.erase(at);
                continue;
            }
        }
        ++at;
        if (!settings_.enabled)
            continue;
        if (job.worker == kNoHandle)
        {
            if (job.phase == Phase::waits)
                look(world, job, squads, now);
            continue;
        }
        const SecurityMan* man = nullptr;
        for (const SecuritySquad& squad : squads)
            for (const SecurityMan& one : squad.men)
                if (one.who == job.worker && one.fit && squad.level != AlertLevel::combat)
                    man = &one;
        if (!man)
        {
            say("repair.stopped", job, job.worker, now);
            const bool mended = job.phase == Phase::ends;
            release(world, job);
            if (mended)
                job.phase = Phase::ends; // gone with the next look, it works already
            continue;
        }
        work(world, job, *man, now);
    }
}
} // namespace npci
