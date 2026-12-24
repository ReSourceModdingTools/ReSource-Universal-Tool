// What a squad can see around it that no other module tells: friendly machines that turn up or come near, tricks of
// the opponents such as a decoy, and the shields of its own men going down. Turns what is there now into events. And
// when soldiers who suspect nothing talk to each other.
// Engine-free.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "facts.hpp"

namespace npci
{
struct SceneSettings
{
    double look = 0;        // seconds between 2 looks
    double near_by = 0;     // units: a friend this close came to them
    double far_away = 0;    // units: farther nobody notices anything
    double leaves = 0;      // times near_by: farther he is away again, and can come near once more
};

// A machine or a trick. People are met by the knowledge module.
struct SceneThing
{
    Handle who = kNoHandle;
    std::string kind; // class
    int team = 0;
    Vec3 position;
    bool decoy = false; // looks like an opponent and is none
};

struct SceneMan
{
    Handle who = kNoHandle;
    SquadId squad = kNoSquad;
    int team = 0;
    Vec3 position;
    double shield = 0; // units of it he has now
    // For banter only.
    bool relaxed = false; // neither he nor his squad suspects anything
    bool starts = false;  // the data lets him begin
    bool radio = false;   // carries one that works
};

struct BanterSettings
{
    double look = 0;           // seconds between 2 looks, 0: they never talk
    double distance = 0;       // units between 2 who talk
    double radio_distance = 0; // the same over the radio, to another squad
    double radio_chance = 0;   // for an exchange over the radio, when both squads can
    NumberPair pause;          // seconds of a squad between 2 exchanges
    NumberPair lines;          // of 1 exchange, both speakers together
    NumberPair turn;           // seconds from 1 line to the next
    std::vector<LineClaim> starts; // facts of a man who may begin
};

class SceneCore
{
  public:
    SceneSettings settings;

    // `sees`: whether that man could see that place now. Asked only when it matters.
    template <class Sees>
    std::vector<Event> look(const std::vector<SceneThing>& things, const std::vector<SceneMan>& men, double now,
                            Sees&& sees);
    void clear();

  private:
    struct Met
    {
        bool near_by = false;
    };

    std::vector<Event> shields(const std::vector<SceneMan>& men, double now);
    void forget(const std::vector<SceneThing>& things, const std::vector<SceneMan>& men);
    static Event event(const char* kind, const SceneMan& man, const SceneThing& thing, double now);

    std::map<std::pair<SquadId, Handle>, Met> met_;
    std::set<SquadId> looked_; // squads that know what was there before them
    std::map<Handle, double> shields_;
};

// Short exchanges between soldiers of a team who are relaxed and stand near each other, or between 2 squads over the
// radio. Every line is an event "comms.banter"; what is said to it is up to the listens rows.
class BanterCore
{
  public:
    BanterSettings settings;

    // `men`: every living soldier who is on a net. `random` gives the numbers of a squad.
    template <class Numbers>
    std::vector<Event> look(const std::vector<SceneMan>& men, double now, Numbers&& random);
    // Whether the squad has an exchange that goes on.
    bool talks(SquadId squad) const;
    // Squads whose exchange was cut short since the last call. What they still wanted to say is no longer true.
    std::vector<SquadId> take_ended();
    void clear();

  private:
    struct Exchange
    {
        SceneMan first, second; // as they were when it began
        double left = 0;        // lines
        double next = 0;
        bool opened = false;
        bool radio = false;
    };

    std::vector<Exchange> running_;
    std::map<SquadId, double> next_; // when a squad may begin again
    std::vector<SquadId> ended_;
};

template <class Numbers>
std::vector<Event> BanterCore::look(const std::vector<SceneMan>& men, double now, Numbers&& random)
{
    std::vector<Event> out;
    std::map<Handle, const SceneMan*> known;
    std::map<SquadId, bool> calm; // squads in which nobody suspects anything
    for (const SceneMan& man : men)
    {
        if (man.squad == kNoSquad)
            continue;
        known[man.who] = &man;
        const auto row = calm.emplace(man.squad, true).first;
        row->second = row->second && man.relaxed;
    }
    const auto rest = [&](SquadId squad) {
        Random& numbers = random(squad);
        next_[squad] = now + numbers.range(settings.pause.low, settings.pause.high);
    };
    const auto is_calm = [&calm](SquadId squad) {
        const auto row = calm.find(squad);
        return row != calm.end() && row->second;
    };

    for (std::size_t i = 0; i < running_.size();)
    {
        Exchange& talk = running_[i];
        const SquadId here = talk.first.squad, there = talk.second.squad;
        const auto one = known.find(talk.first.who), other = known.find(talk.second.who);
        bool goes_on = is_calm(here) && is_calm(there) && one != known.end() && other != known.end();
        if (goes_on)
        {
            const double away = static_cast<double>(distance(one->second->position, other->second->position));
            goes_on = talk.radio ? one->second->radio && other->second->radio : away <= settings.distance;
        }
        if (!goes_on || talk.left < 1)
        {
            if (!goes_on)
                ended_.insert(ended_.end(), {here, there});
            rest(here);
            if (there != here)
                rest(there);
            running_.erase(running_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
        if (now < talk.next)
            continue;
        Event line;
        line.kind = "comms.banter";
        line.time = now;
        line.source = talk.first.who;
        line.subject = talk.second.who;
        line.squad = here;
        line.set("part", std::string_view(talk.opened ? "reply" : "open")).set("radio", talk.radio ? 1.0 : 0.0);
        out.push_back(std::move(line));
        talk.opened = true;
        talk.left -= 1;
        talk.next = now + random(here).range(settings.turn.low, settings.turn.high);
        std::swap(talk.first, talk.second); // the other one speaks next
    }

    std::erase_if(next_, [&calm](const auto& row) { return calm.count(row.first) == 0; });
    for (const auto& [squad, quiet] : calm)
    {
        if (talks(squad))
            continue;
        // Who has just come, or was alarmed until now, has other things in mind first.
        if (!quiet || next_.count(squad) == 0)
        {
            rest(squad);
            continue;
        }
        if (now < next_[squad])
            continue;
        const SquadId own = squad;
        Random& numbers = random(own);
        const bool far_call = numbers.chance(settings.radio_chance);
        const SceneMan* first = nullptr;
        const SceneMan* second = nullptr;
        double nearest = std::numeric_limits<double>::max();
        const auto pair_up = [&](bool radio) {
            for (const SceneMan& man : men)
            {
                if (man.squad != own || !man.starts || (radio && !man.radio))
                    continue;
                for (const SceneMan& mate : men)
                {
                    if (mate.who == man.who || mate.team != man.team || !is_calm(mate.squad) || talks(mate.squad) ||
                        (radio && (!mate.radio || mate.squad == own)))
                        continue;
                    const double away = static_cast<double>(distance(man.position, mate.position));
                    if (away > (radio ? settings.radio_distance : settings.distance) || away >= nearest)
                        continue;
                    nearest = away;
                    first = &man;
                    second = &mate;
                }
            }
        };
        if (far_call)
            pair_up(true);
        const bool by_radio = first != nullptr;
        if (!first)
            pair_up(false);
        if (!first)
        {
            rest(own);
            continue;
        }
        Exchange talk;
        talk.first = *first;
        talk.second = *second;
        talk.left = std::floor(numbers.range(settings.lines.low, settings.lines.high + 1));
        talk.next = now;
        talk.radio = by_radio;
        running_.push_back(std::move(talk));
    }
    return out;
}

template <class Sees>
std::vector<Event> SceneCore::look(const std::vector<SceneThing>& things, const std::vector<SceneMan>& men, double now,
                                   Sees&& sees)
{
    std::vector<Event> out = shields(men, now);
    forget(things, men);
    std::map<SquadId, std::vector<const SceneMan*>> squads;
    for (const SceneMan& man : men)
        if (man.squad != kNoSquad)
            squads[man.squad].push_back(&man);
    for (const auto& [squad, his] : squads)
    {
        const bool first = looked_.insert(squad).second;
        for (const SceneThing& thing : things)
        {
            // The nearest one that `fits`. A machine that serves in the squad is no news to itself.
            const auto nearest_of = [&](const auto& fits) {
                const SceneMan* best = nullptr;
                for (const SceneMan* const man : his)
                    if (man->who != thing.who &&
                        (!best || distance(man->position, thing.position) < distance(best->position, thing.position)) &&
                        fits(*man))
                        best = man;
                return best;
            };
            const auto seen_by = [&](const SceneMan& man) { return sees(man.who, thing.position); };
            const bool friendly = thing.team == his.front()->team;
            if (!thing.decoy && !friendly)
            {
                // One of theirs a moment ago.
                const auto ours = met_.find({squad, thing.who});
                if (ours == met_.end())
                    continue;
                if (const SceneMan* const witness = nearest_of(seen_by))
                {
                    out.push_back(event("scene.machine_turned", *witness, thing, now));
                    met_.erase(ours);
                }
                continue;
            }
            if (thing.decoy && friendly)
                continue;
            const SceneMan* const nearest = nearest_of([](const SceneMan&) { return true; });
            if (!nearest)
                continue;
            const double away = static_cast<double>(distance(nearest->position, thing.position));
            const auto before = met_.find({squad, thing.who});
            const bool fresh = before == met_.end();
            if (!fresh && before->second.near_by && away > settings.near_by * settings.leaves)
                before->second.near_by = false;
            const bool comes_near = away <= settings.near_by && (fresh || !before->second.near_by);
            if (away > settings.far_away || (!fresh && !comes_near))
                continue;
            // What stood there before the squad came is nothing to tell.
            if (first && !thing.decoy)
            {
                met_[{squad, thing.who}].near_by = away <= settings.near_by;
                continue;
            }
            const SceneMan* const witness = nearest_of(seen_by);
            if (!witness)
                continue; // he tells of it when he sees it
            met_[{squad, thing.who}].near_by = away <= settings.near_by;
            if (thing.decoy)
            {
                if (fresh)
                    out.push_back(event("scene.decoy", *witness, thing, now));
            }
            else
                out.push_back(event(fresh ? "scene.friend_appears" : "scene.friend_near", *witness, thing, now));
        }
    }
    return out;
}
} // namespace npci
