// The dialogue director: which soldier has which voice, and which recorded take says a message truthfully. The
// catalog comes from RUT's voice-lines step (miles_voice_lines.py); nothing here knows a line, a voice or a name.
// Engine-free.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "comms_api.hpp"
#include "facts.hpp"

namespace npci
{
struct Take
{
    std::string event; // the sound event
    std::string line;  // the words, the same for every voice that speaks them
    int voice = -1;
    double duration = 0;
    std::vector<std::string> kinds; // what it can be used to say
    std::vector<LineClaim> claims;  // everything it says beyond that
};

// Footsteps of the game the voices come from, for soldiers whose own name of steps is another sound here.
struct StepSounds
{
    std::string type;  // what the settings of a soldier say
    std::string name;  // what the bank calls the same steps
    std::string event; // 1 of them, to see whether the bank is there
};

struct Catalog
{
    std::vector<StepSounds> steps;
    std::vector<std::string> voices;
    std::vector<Take> takes;
};

bool read_catalog(std::string_view text, Catalog& out, Problems& problems);

struct Choice
{
    CommResult result = CommResult::dropped;
    const Take* take = nullptr;
    std::string kind; // the kind the take was found under
    const char* reason = "";
};

class Director
{
  public:
    // Lines a squad used for 1 kind, in the order of use.
    using Bag = std::vector<std::string>;

    // The random numbers a soldier's voice is drawn with.
    using Luck = std::function<Random&(Handle)>;

    // Voices already given stay as long as the new catalog has the same list. With another list everybody who had 1
    // gets a new one from it at once, the leaders first. Without `luck` they get it with the next cast.
    void configure(Catalog catalog, const Luck& luck = {});
    bool has_lines() const;
    const Catalog& catalog() const;

    // A voice for life. The members of a squad share voices as evenly as the bank allows, and the voice of a leader
    // is not given to anybody else in his squad while another is left. `own`: the speaker his kind of NPC names, he
    // gets only the voices of that one, "sarah" also "sarah_2". Without any in the catalog he has no voice.
    int cast(Handle soldier, SquadId squad, bool leader, Random& random, std::string own = {});
    int voice_of(Handle soldier) const;
    // Gives him another voice for good. False when the catalog has no such voice.
    bool assign(Handle soldier, int voice);
    void moved(Handle soldier, SquadId squad, bool leader);
    void forget(Handle soldier);
    void clear();
    void squad_ended(SquadId squad);
    // The lines a squad does not repeat for now, by kind.
    std::map<std::string, Bag> used(SquadId squad) const;
    void set_used(SquadId squad, const std::map<std::string, Bag>& lines);

    // `kinds`: what is to be said, then what may be said instead. `playable` says whether a take may be used now.
    // The first take that fits. It is not marked as used.
    Choice find(Handle speaker, const std::vector<std::string>& kinds, const Event& facts,
                const std::function<bool(const Take&)>& playable) const;
    // The same, picks at random among the takes of all those kinds that the squad did not use since the bag was full,
    // and marks the pick. One that is `stale` is taken only when all are.
    Choice pick(Handle speaker, SquadId squad, const std::vector<std::string>& kinds, const Event& facts,
                const std::function<bool(const Take&)>& playable, Random& random,
                const std::function<bool(const Take&)>& stale = {});

  private:
    struct Cast
    {
        int voice = -1; // below 0: the catalog has none for him yet
        SquadId squad = kNoSquad;
        bool leader = false;
        std::string own; // the speaker whose voices he may get, empty: any
    };
    int draw(Cast& soldier, Random& random) const;
    std::vector<const Take*> fitting(int voice, const std::string& kind, const Event& facts,
                                     const std::function<bool(const Take&)>& playable) const;

    Catalog catalog_;
    std::map<std::pair<int, std::string>, std::vector<std::size_t>> index_; // voice and kind to takes
    std::unordered_map<Handle, Cast> cast_;
    std::map<std::pair<SquadId, std::string>, Bag> bags_;
};
} // namespace npci
