// What a squad can see around it that no other module tells: friendly machines that turn up or come near, tricks of
// the opponents such as a decoy, and the shields of its own men going down. Turns what is there now into events.
// Engine-free.
#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../kernel/types.hpp"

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
