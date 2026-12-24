#include "tactics_core.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace npci
{
namespace
{
using T = TraitRow;
constexpr NumberKey<T> kTraits[] = {
    {"rank", &T::rank, -kAnyNumber, kAnyNumber},
    {"command_skill", &T::command_skill, 0, 1},
    {"span_of_control", &T::span_of_control, 0, kAnyNumber},
    {"team_size", &T::team_size, 1, kAnyNumber},
    {"ack_speed", &T::ack_speed, 0, kAnyNumber},
    {"composure", &T::composure, 0, 1},
    {"composure_spread", &T::composure_spread, 0, 1},
    {"panic_resistance", &T::panic_resistance, 0, 1},
    {"rally_strength", &T::rally_strength, 0, 1},
    {"rally_radius", &T::rally_radius, 0, kAnyNumber},
    {"compliance", &T::compliance, 0, 1},
    {"surrender", &T::surrender, 0, 1},
};

using C = CommandSettings;
constexpr NumberKey<C> kCommand[] = {
    {"leader_silence_s", &C::leader_silence, 0, kAnyNumber},
    {"assume_command_s", &C::assume_command, 0, kAnyNumber},
    {"speak_latency_s", &C::speak_latency, 0, kAnyNumber},
    {"order_reaction_low_s", &C::reaction_low, 0, kAnyNumber},
    {"order_reaction_high_s", &C::reaction_high, 0, kAnyNumber},
    {"answer_margin_s", &C::answer_margin, 0, kAnyNumber},
    {"decision_s", &C::decision, 0, kAnyNumber},
    {"order_life_s", &C::order_life, 0, kAnyNumber},
    {"fire_gap_settle_s", &C::fire_gap_settle, 0, kAnyNumber},
    {"exposure_budget_s", &C::exposure_budget, 0, kAnyNumber},
    {"comply_issuer_acting", &C::comply_issuer_acting, 0, kAnyNumber},
    {"comply_issuer_none", &C::comply_issuer_none, 0, kAnyNumber},
    {"comply_health_floor", &C::comply_health_floor, 0, 1},
    {"comply_confidence_gain", &C::comply_confidence_gain, 0, kAnyNumber},
    {"comply_risk_suppression", &C::comply_risk_suppression, 0, kAnyNumber},
    {"comply_free_risk", &C::comply_free_risk, 0, kAnyNumber},
    {"delay_share", &C::delay_share, 0, 1},
    {"delay_low_s", &C::delay_low, 0, kAnyNumber},
    {"delay_high_s", &C::delay_high, 0, kAnyNumber},
    {"insist_gain", &C::insist_gain, 0, kAnyNumber},
    {"wounded_below", &C::wounded_below, 0, 1},
    {"empty_below", &C::empty_below, 0, 1},
    {"comms_range", &C::comms_range, 0, kAnyNumber},
    {"effective_fire_window_s", &C::effective_fire_window, 0, kAnyNumber},
    {"prepared_low_s", &C::prepared_low, 0, kAnyNumber},
    {"prepared_high_s", &C::prepared_high, 0, kAnyNumber},
};

void read_scale(const Json& root, const char* name, double low, double high, ProfileScale& out, Problems& problems)
{
    const Json* const object = object_of(root, name, "npc-tactics", problems);
    if (!object)
        return;
    const std::string where = name;
    report_unknown_keys(*object, {"start", "profiles"}, where, problems);
    const Json* const list = array_of(*object, "profiles", where, problems);
    if (!list)
        return;
    for (const Json& entry : list->GetArray())
    {
        Profile profile;
        if (!text(entry, "id", profile.id) || !real(entry, "level", profile.level))
        {
            problems.push_back(where + ": a profile has no id or level");
            continue;
        }
        if (profile.level < low || profile.level > high)
            problems.push_back(where + " " + profile.id + ": level is out of its range");
        report_unknown_keys(entry, {"id", "level", "values"}, where + " " + profile.id, problems);
        if (const Json* const values = object_of(entry, "values", where + " " + profile.id, problems))
            read_number_map(*values, profile.values, where + " " + profile.id, problems);
        out.profiles.push_back(std::move(profile));
    }
    if (out.profiles.empty())
    {
        problems.push_back(where + " has no profile");
        return;
    }
    std::sort(out.profiles.begin(), out.profiles.end(),
              [](const Profile& a, const Profile& b) { return a.level < b.level; });
    for (std::size_t i = 1; i < out.profiles.size(); ++i)
    {
        if (out.profiles[i].level == out.profiles[i - 1].level)
            problems.push_back(where + ": 2 profiles have the same level");
        bool same = out.profiles[i].values.size() == out.profiles[0].values.size();
        for (const auto& [key, value] : out.profiles[0].values)
            same = same && out.profiles[i].values.count(key) > 0;
        if (!same)
            problems.push_back(where + " " + out.profiles[i].id + " has other keys than " + out.profiles[0].id);
    }
    if (!real(*object, "start", out.start) || out.start < low || out.start > high)
        problems.push_back(where + ": start is missing or out of its range");
}
} // namespace

double fact(const Facts& facts, std::string_view name, double fallback)
{
    const auto found = facts.find(name);
    return found == facts.end() ? fallback : found->second;
}

bool passes(const std::vector<FactTest>& tests, const Facts& facts)
{
    for (const FactTest& test : tests)
    {
        const auto found = facts.find(test.name);
        if (found == facts.end() || found->second < test.at_least || found->second >= test.below)
            return false;
    }
    return true;
}

void read_tests(const Json& list, std::vector<FactTest>& out, const std::string& where, Problems& problems)
{
    if (!list.IsArray())
    {
        problems.push_back(where + " is not a list of tests");
        return;
    }
    for (const Json& entry : list.GetArray())
    {
        FactTest test;
        if (!text(entry, "fact", test.name))
        {
            problems.push_back(where + ": a test names no fact");
            continue;
        }
        const bool low = real(entry, "at_least", test.at_least), high = real(entry, "below", test.below);
        if (!low && !high)
            problems.push_back(where + ": the test of " + test.name + " has no at_least and no below");
        report_unknown_keys(entry, {"fact", "at_least", "below"}, where, problems);
        out.push_back(std::move(test));
    }
}

double ProfileScale::at(double level, std::string_view key, double fallback) const
{
    const auto value = [&](const Profile& profile) {
        const auto found = profile.values.find(key);
        return found == profile.values.end() ? fallback : found->second;
    };
    if (profiles.empty())
        return fallback;
    if (level <= profiles.front().level)
        return value(profiles.front());
    for (std::size_t i = 1; i < profiles.size(); ++i)
        if (level <= profiles[i].level)
        {
            const double span = profiles[i].level - profiles[i - 1].level;
            const double part = span > 0 ? (level - profiles[i - 1].level) / span : 1.0;
            const double from = value(profiles[i - 1]);
            return from + (value(profiles[i]) - from) * part;
        }
    return value(profiles.back());
}

bool ProfileScale::has(std::string_view key) const
{
    return !profiles.empty() && profiles.front().values.find(key) != profiles.front().values.end();
}

const TraitRow* TacticsSettings::row(std::string_view id) const
{
    for (const TraitRow& known : rows)
        if (known.id == id)
            return &known;
    return nullptr;
}

const TraitRow* resolve_traits(const TacticsSettings& set, std::string_view named, const Facts& facts)
{
    if (!named.empty())
        if (const TraitRow* const found = set.row(named))
            return found;
    for (const RankRule& rule : set.rules)
        if (passes(rule.when, facts))
            if (const TraitRow* const found = set.row(rule.row))
                return found;
    return set.row(set.default_row);
}

TraitRow personal_traits(const TacticsSettings& set, const TraitRow& row, const double* seniority,
                         const OwnNumber& own)
{
    constexpr double none = std::numeric_limits<double>::quiet_NaN();
    TraitRow out = row;
    for (const NumberKey<TraitRow>& known : kTraits)
    {
        double value = row.*(known.at);
        const double his = own ? own(known.name, none) : none;
        const auto curve = set.seniority.find(std::string_view(known.name));
        if (std::isfinite(his))
            value = his;
        else if (seniority && curve != set.seniority.end())
            value *= curve->second.at(*seniority);
        out.*(known.at) = std::clamp(value, known.low, known.high);
    }
    return out;
}

bool same_numbers(const TraitRow& one, const TraitRow& other)
{
    return std::all_of(std::begin(kTraits), std::end(kTraits),
                       [&](const NumberKey<TraitRow>& known) { return one.*(known.at) == other.*(known.at); });
}

void read_tactics_section(const Json& root, TacticsSettings& out, Problems& problems)
{
    if (const Json* const list = array_of(root, "traits", "npc-tactics", problems))
        for (const Json& entry : list->GetArray())
        {
            TraitRow row;
            if (!text(entry, "id", row.id))
            {
                problems.push_back("traits: a row has no id");
                continue;
            }
            const std::string where = "traits " + row.id;
            read_numbers(entry, row, kTraits, where, problems,
                         {"id", "can_lead", "can_rally", "has_morale", "withdraws_fighting", "mechanical",
                          "backup_requests"});
            if (!flag(entry, "can_lead", row.can_lead) || !flag(entry, "can_rally", row.can_rally) ||
                !flag(entry, "has_morale", row.has_morale) ||
                !flag(entry, "withdraws_fighting", row.withdraws_fighting) ||
                !flag(entry, "mechanical", row.mechanical))
                problems.push_back(where + ": a true or false value is missing");
            if (!text(entry, "backup_requests", row.backup_requests))
                problems.push_back(where + ": backup_requests is missing");
            if (out.row(row.id))
                problems.push_back(where + " is there twice");
            out.rows.push_back(std::move(row));
        }
    if (const Json* const list = array_of(root, "rank_table", "npc-tactics", problems))
        for (const Json& entry : list->GetArray())
        {
            RankRule rule;
            if (!text(entry, "row", rule.row) || !out.row(rule.row))
                problems.push_back("rank_table: an entry names no known row");
            report_unknown_keys(entry, {"row", "when"}, "rank_table", problems);
            if (const Json* const when = array_of(entry, "when", "rank_table", problems))
                read_tests(*when, rule.when, "rank_table " + rule.row, problems);
            out.rules.push_back(std::move(rule));
        }
    if (!text(root, "default_row", out.default_row) || !out.row(out.default_row))
        problems.push_back("npc-tactics: default_row names no known row");
    if (const Json* const list = array_of(root, "managed", "npc-tactics", problems))
        read_tests(*list, out.managed, "managed", problems);
    if (const Json* const object = object_of(root, "seniority", "npc-tactics", problems))
        for (const auto& entry : json_members(*object))
        {
            const std::string name(entry.name.GetString(), entry.name.GetStringLength());
            if (std::none_of(std::begin(kTraits), std::end(kTraits),
                             [&](const NumberKey<TraitRow>& known) { return name == known.name; }))
                problems.push_back("seniority: the trait table has no number " + name);
            read_curve(*object, name.c_str(), false, out.seniority[name], "seniority", problems);
        }
    read_scale(root, "aggression", -1, 1, out.aggression, problems);
    read_scale(root, "difficulty", 0, 1, out.difficulty, problems);
    if (const Json* const object = object_of(root, "command", "npc-tactics", problems))
    {
        read_numbers(*object, out.command, kCommand, "command", problems, {"comply_curve"});
        read_curve(*object, "comply_curve", false, out.command.comply_curve, "command", problems);
        if (out.command.reaction_high < out.command.reaction_low || out.command.delay_high < out.command.delay_low ||
            out.command.prepared_high < out.command.prepared_low)
            problems.push_back("command: a high value is below its low value");
    }
}
} // namespace npci
