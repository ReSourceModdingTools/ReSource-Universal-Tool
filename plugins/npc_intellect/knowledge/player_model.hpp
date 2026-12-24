// S13. What was learned about 1 player over a fight: what he does after what, which plans work against him and who
// has the upper hand. Every number comes from what soldiers perceived. Engine-free.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "knowledge_api.hpp"
#include "settings_section.hpp"

namespace npci
{
struct PredictionSettings
{
    double half_life = 180; // seconds in which a move counts half as much
    double doubt = 3;       // moves that weigh as much as the assumption that every move is equally likely
    double interval = 2;    // seconds between 2 records of how a player moves
    double hold_speed = 60; // slower than this he holds
    double toward_angle = 45; // degrees off the line to the observer that still count as straight at or away from him
};

struct TacticSettings
{
    double prior = 2;       // tries of each outcome that are assumed before anything was tried
    double half_life = 900; // seconds in which a result counts half as much
    double weight_min = 0.6; // factor on a plan that never works
    double weight_max = 1.5; // factor on a plan that always works
    double start_reward = 0.5; // of a plan that ended without a goal, a hit or a loss
    double done_reward = 0.25; // on top of that, for a plan that reached its goal
    double hit_reward = 0.05;  // per hit on the player that was seen to land while the plan ran
    double loss_cost = 0.35;   // per soldier lost while it ran
};

struct ChallengeSettings
{
    bool enabled = false;
    double low = -0.2; // below this balance the squad has it too easy and eases off
    double high = 0.3; // above it the player has it too easy and the squad presses
    double prior = 6;  // hits that weigh as much as the assumption that it is even
    double half_life = 90;
    double loss_weight = 4; // a soldier lost counts as this many hits
};

struct PersistenceSettings
{
    bool enabled = false; // off: what was learned ends with the level
    std::string file;     // in the game folder, holds only a hash of the player's account number
};

// Which soldiers and squads get their work done first when time is short.
struct RelevanceSettings
{
    double relaxed = 0.1; // by alert level, when an opponent is known to be close
    double suspicious = 0.5;
    double combat = 1;
    double close_distance = 1500; // up to here an opponent is close
    double far_share = 0.3;       // what is left of it when he is much further off or nobody knows of one
};

// What a danger that shows up says about who made it.
struct DangerSettings
{
    std::map<std::string, std::string, std::less<>> observed; // kind of danger to the row of observations
    double favour = 3;      // how much likelier somebody stays near a zone he hides in than elsewhere
    double favour_for = 10; // seconds that holds when nothing says when the zone ends
};

void read_relevance_settings(const Json* object, RelevanceSettings& out, SettingsReport& report);
void read_danger_settings(const Json* object, DangerSettings& out, SettingsReport& report);
void read_prediction_settings(const Json* object, PredictionSettings& out, SettingsReport& report);
void read_tactic_settings(const Json* object, TacticSettings& out, SettingsReport& report);
void read_challenge_settings(const Json* object, ChallengeSettings& out, SettingsReport& report);
void read_persistence_settings(const Json* object, PersistenceSettings& out, SettingsReport& report);

// The move a seen velocity amounts to: hold, push, retreat or flank. `to_observer` leads from the player to him.
std::string_view move_of(const PredictionSettings& settings, const Vec3& velocity, const Vec3& to_observer);
// All moves a prediction chooses from.
const std::vector<std::string>& player_moves();

// Counts by name, the form in which a model is stored.
using Learned = std::map<std::string, double>;

class PlayerModel
{
  public:
    void moved(const PredictionSettings& settings, std::string_view move, double now);
    // The likeliest first. Empty while nothing was seen.
    std::vector<Prediction> predict(const PredictionSettings& settings, double now) const;
    // `reward` 0 to 1.
    void tried(const TacticSettings& settings, const std::string& plan, double reward, double now);
    // 1 while the plan was never tried. `normal` is a draw from the normal distribution with spread 1: a plan with few
    // tries varies a lot, so it gets tried again.
    double weight(const TacticSettings& settings, std::string_view plan, double normal, double now) const;
    void took(const ChallengeSettings& settings, double hits, double now); // the player was hit
    void dealt(const ChallengeSettings& settings, double hits, double now); // he hit somebody
    // -1 to 1, above 0 when he has the upper hand.
    double balance(const ChallengeSettings& settings, double now) const;
    double challenge(const ChallengeSettings& settings, double now) const;

    void store(Learned& out) const;
    void restore(const Learned& from, double now);
    bool empty() const;

  private:
    struct Count
    {
        double amount = 0;
        double time = 0;
        double at(double half_life, double now) const;
        void add(double half_life, double more, double now);
    };
    struct Tries
    {
        Count good, bad;
    };
    std::map<std::pair<std::string, std::string>, Count> after_; // the move before and the move that followed
    std::map<std::string, Count> moves_;
    std::map<std::string, Tries, std::less<>> plans_;
    Count took_, dealt_;
    std::string last_;
};

// The file of the persistence option. Keys are hashes of account numbers.
std::string write_learned(const std::map<std::string, Learned>& players);
bool read_learned(std::string_view text, std::map<std::string, Learned>& out, std::string& error);
std::string player_key(std::int64_t account);
} // namespace npci
