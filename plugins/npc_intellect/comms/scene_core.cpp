#include "scene_core.hpp"

namespace npci
{
Event SceneCore::event(const char* kind, const SceneMan& man, const SceneThing& thing, double now)
{
    Event out;
    out.kind = kind;
    out.time = now;
    out.source = man.who;
    out.subject = thing.who;
    out.squad = man.squad;
    out.at(thing.position);
    if (!thing.kind.empty())
        out.set("subject_class", std::string_view(thing.kind));
    return out;
}

std::vector<Event> SceneCore::shields(const std::vector<SceneMan>& men, double now)
{
    std::vector<Event> out;
    std::map<Handle, double> next;
    for (const SceneMan& man : men)
    {
        const auto before = shields_.find(man.who);
        if (before != shields_.end() && man.shield < before->second)
        {
            Event hit;
            hit.kind = "status.shield";
            hit.time = now;
            hit.source = man.who;
            hit.squad = man.squad;
            hit.set("left", man.shield);
            out.push_back(std::move(hit));
        }
        next[man.who] = man.shield;
    }
    shields_ = std::move(next);
    return out;
}

void SceneCore::forget(const std::vector<SceneThing>& things, const std::vector<SceneMan>& men)
{
    std::set<Handle> there;
    for (const SceneThing& thing : things)
        there.insert(thing.who);
    std::set<SquadId> squads;
    for (const SceneMan& man : men)
        squads.insert(man.squad);
    std::erase_if(met_, [&](const auto& row) {
        return !there.contains(row.first.second) || !squads.contains(row.first.first);
    });
    std::erase_if(looked_, [&](SquadId squad) { return !squads.contains(squad); });
}

void SceneCore::clear()
{
    met_.clear();
    looked_.clear();
    shields_.clear();
}

bool BanterCore::talks(SquadId squad) const
{
    return std::any_of(running_.begin(), running_.end(), [squad](const Exchange& talk) {
        return talk.first.squad == squad || talk.second.squad == squad;
    });
}

std::vector<SquadId> BanterCore::take_ended()
{
    std::vector<SquadId> out;
    out.swap(ended_);
    return out;
}

void BanterCore::clear()
{
    running_.clear();
    next_.clear();
    ended_.clear();
}
} // namespace npci
