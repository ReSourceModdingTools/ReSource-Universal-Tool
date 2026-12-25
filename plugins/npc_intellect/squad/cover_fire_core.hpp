// Who holds which spot, whose turn it is, and the order in which a base of fire shoots so that the enemy never gets
// a long quiet moment. Engine-free.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/kernel.hpp"
#include "settings_reader.hpp"
#include "squad_api.hpp"

namespace npci
{
// The only reservation table of the plugin.
class ReservationTable
{
  public:
    // A grant goes to who came first unless the new wish has the higher priority; then those in the way lose
    // theirs and are added to `displaced`. On a refusal `holder` says who has it.
    bool reserve(const Reservation& wanted, double now, Handle* holder, std::vector<Reservation>* displaced);
    // Hands a spot from 1 soldier to another without a moment in which a third could take it.
    bool hand_over(std::string_view resource, Handle from, Handle to, double until);
    void release(Handle holder, std::string_view resource);
    void release_all(Handle holder);
    void release_purpose(Handle holder, std::string_view purpose);
    void expire(double now);
    void clear();
    Handle conflict(std::string_view resource, Handle soldier, double now) const;
    std::vector<Reservation> of(Handle holder) const;
    std::vector<std::string> taken(Handle except, double now) const;
    std::size_t size() const;

  private:
    static bool in_the_way(const Reservation& held, const Reservation& wanted);
    std::vector<Reservation> grants_;
};

struct FireModeSettings
{
    double burst_share = 0; // of the weapon's own burst
    double rest_share = 0;  // of the weapon's own rest
    double silence = 0;     // the longest quiet moment, 0: no bound
};

struct CoverFireSettings
{
    FireModeSettings opening, sustain, aimed;
    double overlap = 0;    // seconds 2 bursts may overlap
    double overlap_share = 0; // and at most this share of the burst that follows
    double plan_ahead = 0; // seconds
    double opening_seconds = 0; // the first heavy fire of a base of fire
    double move_share = 0;   // of an element that may be out of cover at once
    double reload_share = 0; // of an element that may reload at once
    double early_reload = 0; // below this share of the magazine a soldier reloads when it is his turn
    double token_life = 0;   // a token comes back by itself after this long

    const FireModeSettings& mode(FireMode which) const;
};

void read_cover_fire_settings(const Json& root, CoverFireSettings& out, Problems& problems);

// 1 element as the token pool sees it.
struct TokenFacts
{
    std::size_t strength = 0;     // living members of the element, of the squad for shooting
    double share = 1;             // scales the pool. For shooting: the share of the men that may be on 1 target
    bool held_down = true;        // the enemy is kept down, or nobody has to be
    Handle neighbour = kNoHandle; // the closest mate, who does not move at the same time
    bool empty = false;           // his magazine is empty: he reloads whatever the others do
    Handle target = kNoHandle;    // for the shoot token
    double rate = 0;              // share of the target's health his fire takes per second
    double most_rate = kAnyNumber; // the most all together may take, once more than least are at it
    double least = 1;             // so many may shoot at 1 target in any case
};

class TokenPool
{
  public:
    bool take(const CoverFireSettings& set, Handle who, int element, Token token, const TokenFacts& facts, double now);
    void drop(Handle who, Token token);
    void drop_all(Handle who);
    bool has(Handle who, Token token) const;
    void expire(double now);
    std::size_t count(Token token, int element) const;

  private:
    struct Held
    {
        Handle who = kNoHandle;
        int element = 0;
        Token token = Token::move;
        Handle target = kNoHandle;
        double rate = 0;
        double until = 0;
    };
    std::vector<Held> held_;
};

struct Shooter
{
    Handle who = kNoHandle;
    double burst = 0; // seconds of the weapon's own burst
    double rest = 0;  // seconds of the weapon's own rest
    bool can_fire = false; // in place, loaded, lane free, not broken
    Handle target = kNoHandle;
    Vec3 aim;
    bool has_aim = false;
};

// Bursts follow each other from man to man. When 1 cannot shoot, the next begins early.
class FireSchedule
{
  public:
    void begin(FireMode wanted, double now);
    void stop();
    void update(const CoverFireSettings& set, const std::vector<Shooter>& shooters, double now, Random& dice);
    // hold when it is not his burst.
    FireSlot slot(Handle who, double now) const;
    FireMode mode() const;
    // False when the men who can shoot are too few to keep the silence bound.
    bool keeps_bound() const;
    double bound() const;
    // Seconds since the last burst ended, 0 while 1 runs.
    double silent(double now) const;
    bool running() const;

  private:
    struct Burst
    {
        Handle who = kNoHandle;
        double begin = 0;
        double end = 0;
        Handle target = kNoHandle;
        Vec3 aim;
        bool has_aim = false;
    };
    std::vector<Burst> bursts_; // by begin
    std::map<Handle, double> ready_;
    FireMode mode_ = FireMode::hold;
    double covered_ = 0;  // end of the last burst planned
    double last_end_ = 0; // end of the last burst fired
    double started_ = 0;
    double bound_ = 0;
    bool keeps_ = true;
};
} // namespace npci
