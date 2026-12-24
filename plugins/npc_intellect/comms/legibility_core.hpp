// How a soldier lets a player read what he is up to: a call, a hand signal, a look, a short pause before he moves.
// A signal nobody can see or hear costs no time and is not given. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "facts.hpp"

namespace npci
{
struct LegibilitySettings
{
    bool enabled = true;
    double salience = 0.5;      // from here on an intent is worth showing, 0 to 1
    double soldier_seconds = 4; // between 2 signals of 1 soldier
    double squad_seconds = 1.5; // between 2 signals of 1 squad
    double repeat_seconds = 0;       // before 1 soldier gives the same signal again
    double squad_repeat_seconds = 0; // before anybody of his squad does
    double pause_seconds = 0;   // how long he shows it before he acts, when a player is watching
    bool stealth_silent = true; // a hidden plan is not given away, but hand signals inside the squad stay
    double aware_shortens = 0;  // the part of the pause that is left out for a player who is sure of him, 0 to 1
};

bool read_legibility(const Json& object, LegibilitySettings& out, Problems& problems);

struct Intent
{
    Handle who = kNoHandle;
    SquadId squad = kNoSquad;
    double salience = 0;
    bool seen = false;  // a player can see him
    bool heard = false; // a player is in earshot
    bool unaware = false;  // nobody of those players knows of him
    double awareness = 0;  // what the one who knows him best knows, 0 to 1
    bool stealth = false;
    bool has_line = false;
    bool urgent = false; // a warning, shown however often
    std::string gesture; // empty: this message has none
};

struct Signal
{
    bool voice = false;
    std::string gesture;
    double pause = 0;
    const char* reason = "";
};

class Legibility
{
  public:
    void configure(const LegibilitySettings& settings);
    Signal choose(const Intent& intent, double now);
    void forget(Handle who);
    void squad_ended(SquadId squad);
    void clear();

  private:
    bool repeats(const Intent& intent, double now) const;
    void shown(const Intent& intent, double now);
    Signal decide(const Intent& given, double now);

    LegibilitySettings settings_;
    std::unordered_map<Handle, double> soldier_;
    std::unordered_map<SquadId, double> squad_;
    // Last time by signal.
    std::map<std::pair<Handle, std::string>, double> soldier_signs_;
    std::map<std::pair<SquadId, std::string>, double> squad_signs_;
};
} // namespace npci
