// The numbers of a squad that are not a plan, a mood or a shot: who has which rank, how orders travel, how
// aggression and difficulty change the values in force. Engine-free. Everything comes from npc-tactics.json.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "settings_reader.hpp"
#include "squad_api.hpp"

namespace npci
{
// Named facts, such as what the AI settings of a soldier say or how a fight stands.
using Facts = std::map<std::string, double, std::less<>>;

double fact(const Facts& facts, std::string_view name, double fallback = 0);

// "at_least" and "below" on 1 named fact. A fact nobody could tell makes the test fail.
struct FactTest
{
    std::string name;
    double at_least = -kAnyNumber;
    double below = kAnyNumber;
};

bool passes(const std::vector<FactTest>& tests, const Facts& facts);
void read_tests(const Json& list, std::vector<FactTest>& out, const std::string& where, Problems& problems);

// Which row a soldier gets when no level or settings key names 1: the first rule whose tests all hold.
struct RankRule
{
    std::string row;
    std::vector<FactTest> when;
};

// 1 named point on a scale, such as "careful" at -0.5. Between 2 points every value is mixed.
struct Profile
{
    std::string id;
    double level = 0;
    std::map<std::string, double, std::less<>> values;
};

struct ProfileScale
{
    std::vector<Profile> profiles; // by level
    double start = 0;              // the level a new squad gets

    double at(double level, std::string_view key, double fallback) const;
    bool has(std::string_view key) const;
};

struct CommandSettings
{
    double leader_silence = 0;   // a leader who answers nobody this long counts as lost
    double assume_command = 0;   // seconds the next 1 needs to take over
    double speak_latency = 0;    // seconds until an order was said
    double reaction_low = 0, reaction_high = 0; // seconds between hearing and acting
    double answer_margin = 0;    // extra wait for an answer before the leader asks again
    double decision = 0;         // seconds between 2 looks at the running plan
    double order_life = 0;       // seconds an order stays good after its expected time
    double exposure_budget = 0;  // seconds in the open per dash, before aggression
    double comply_issuer_acting = 0; // how much weight the word of an acting leader has
    double comply_issuer_none = 0;
    double comply_health_floor = 0;  // will of a man at no health
    double comply_confidence_gain = 0;
    double comply_risk_suppression = 0;
    double comply_free_risk = 0;     // an order at or below this risk is always followed
    double delay_share = 0;          // of the refusals, the share that only hesitates
    double delay_low = 0, delay_high = 0;
    double insist_gain = 0;          // the leader repeats it once, with this weight
    double wounded_below = 0;        // too badly hurt to advance
    double empty_below = 0;          // share of a magazine that counts as empty
    double comms_range = 0;          // 0: the radio reaches everybody
    double effective_fire_window = 0; // the enemy counts as held down this long after the last sustained fire
    double fire_gap_settle = 0;      // a gap in the fire is told again only after so long without 1
    double prepared_low = 0, prepared_high = 0; // seconds until a man starts on an answer he had ready
    Curve comply_curve;              // risk against the share of his will that is left
};

struct TacticsSettings
{
    std::vector<TraitRow> rows;
    std::vector<RankRule> rules;
    std::string default_row;
    std::vector<FactTest> managed; // who takes part in squads at all
    // By the name of a number of the trait table: how a soldier's seniority (0 to 1) scales it.
    std::map<std::string, Curve, std::less<>> seniority;
    ProfileScale aggression;
    ProfileScale difficulty;
    CommandSettings command;

    const TraitRow* row(std::string_view id) const;
};

// `named` is the row a level key or an AI settings key asks for, empty when there is none. An unknown name falls
// through to the rules. Never null once settings were read without a problem.
const TraitRow* resolve_traits(const TacticsSettings& set, std::string_view named, const Facts& facts);

// The row as it is for 1 man. `own` gives a number of his own by its name in the trait table, or the fallback it is
// handed. A number he has none of follows his seniority, null when nobody knows it: then the row stays as it is.
using OwnNumber = std::function<double(std::string_view name, double fallback)>;
TraitRow personal_traits(const TacticsSettings& set, const TraitRow& row, const double* seniority,
                         const OwnNumber& own);
bool same_numbers(const TraitRow& one, const TraitRow& other);

void read_tactics_section(const Json& root, TacticsSettings& out, Problems& problems);
} // namespace npci
