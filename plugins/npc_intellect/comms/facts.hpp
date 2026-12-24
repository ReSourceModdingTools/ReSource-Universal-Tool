// What a line, a gesture or a tap may depend on: a fact of the event at hand compared with a wanted value. Shared by
// every core of the comms module. Engine-free.
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

namespace npci
{
struct LineClaim
{
    std::string fact;
    std::vector<std::string> is; // text facts: 1 of these
    bool has_min = false, has_max = false;
    double min = 0, max = 0; // number facts
};

// A fact nobody gave counts as false: soldiers never say what they do not know.
inline bool holds(const LineClaim& claim, const Event& facts)
{
    if (claim.has_min || claim.has_max)
    {
        for (const auto& [name, value] : facts.numbers)
            if (name == claim.fact)
                return (!claim.has_min || value >= claim.min) && (!claim.has_max || value <= claim.max);
        return false;
    }
    for (const auto& [name, value] : facts.texts)
        if (name == claim.fact)
            return std::find(claim.is.begin(), claim.is.end(), value) != claim.is.end();
    return false;
}

inline bool holds(const std::vector<LineClaim>& claims, const Event& facts)
{
    return std::all_of(claims.begin(), claims.end(), [&](const LineClaim& claim) { return holds(claim, facts); });
}

// {"fact": "distance_m", "min": 17.5, "max": 22.5} or {"fact": "bearing", "is": ["above"]}
inline bool read_claim(const Json& row, LineClaim& out, const std::string& where, Problems& problems)
{
    report_unknown_keys(row, {"fact", "is", "min", "max"}, where, problems);
    LineClaim claim;
    if (!text(row, "fact", claim.fact) || claim.fact.empty())
    {
        problems.push_back(where + ": fact is missing");
        return false;
    }
    claim.has_min = real(row, "min", claim.min);
    claim.has_max = real(row, "max", claim.max);
    claim.is = texts(row, "is");
    const bool number = claim.has_min || claim.has_max;
    if (number == !claim.is.empty())
    {
        problems.push_back(where + ": needs either min or max, or is");
        return false;
    }
    if (claim.has_min && claim.has_max && claim.min > claim.max)
    {
        problems.push_back(where + ": min is above max");
        return false;
    }
    out = std::move(claim);
    return true;
}

inline void read_claims(const Json& object, const char* name, std::vector<LineClaim>& out, const std::string& where,
                        Problems& problems)
{
    const Json* const list = member(object, name);
    if (!list)
        return;
    if (!list->IsArray())
    {
        problems.push_back(where + ": " + name + " is not a list");
        return;
    }
    for (const Json& row : list->GetArray())
    {
        LineClaim claim;
        if (read_claim(row, claim, where + ": " + name, problems))
            out.push_back(std::move(claim));
    }
}

// A number at or above `low`. A missing optional number keeps the value `out` came with.
inline void read_number(const Json& object, const char* name, double low, bool needed, double& out,
                        const std::string& where, Problems& problems)
{
    double value = 0;
    if (!real(object, name, value))
    {
        if (needed || member(object, name))
            problems.push_back(where + ": " + name + " is missing or not a number");
    }
    else if (!std::isfinite(value) || value < low)
        problems.push_back(where + ": " + name + " is out of its range");
    else
        out = value;
}

struct NumberPair
{
    double low = 0, high = 0;
};

// [0.3, 0.8]
inline void read_span(const Json& object, const char* name, bool needed, NumberPair& out, const std::string& where,
                      Problems& problems)
{
    const Json* const list = member(object, name);
    if (!list && !needed)
        return;
    if (!list || !list->IsArray() || list->Size() != 2 || !(*list)[0].IsNumber() || !(*list)[1].IsNumber() ||
        (*list)[0].GetDouble() < 0 || (*list)[1].GetDouble() < (*list)[0].GetDouble())
    {
        problems.push_back(where + ": " + name + " is not a pair of numbers, the lower one first");
        return;
    }
    out = {(*list)[0].GetDouble(), (*list)[1].GetDouble()};
}

// Facts the data gives by itself. They only fill what the event does not say.
struct GivenFacts
{
    std::vector<std::pair<std::string, double>> numbers;
    std::vector<std::pair<std::string, std::string>> texts;

    void fill(Event& event) const
    {
        for (const auto& [name, value] : numbers)
            fill_number(event, name, value);
        for (const auto& [name, value] : texts)
            fill_text(event, name, value);
    }
    static void fill_number(Event& event, std::string_view name, double value)
    {
        for (const auto& row : event.numbers)
            if (row.first == name)
                return;
        event.set(name, value);
    }
    static void fill_text(Event& event, std::string_view name, std::string_view value)
    {
        for (const auto& row : event.texts)
            if (row.first == name)
                return;
        event.set(name, value);
    }
};

// {"flanking": 1, "bearing_height": "above"}
inline void read_given(const Json& object, const char* name, GivenFacts& out, const std::string& where,
                       Problems& problems)
{
    const Json* const facts = member(object, name);
    if (!facts)
        return;
    if (!facts->IsObject())
    {
        problems.push_back(where + ": " + name + " is not an object");
        return;
    }
    GivenFacts given;
    for (auto at = facts->MemberBegin(); at != facts->MemberEnd(); ++at)
    {
        const auto& fact = *at;
        if (fact.value.IsNumber())
            given.numbers.emplace_back(fact.name.GetString(), fact.value.GetDouble());
        else if (fact.value.IsString())
            given.texts.emplace_back(fact.name.GetString(), fact.value.GetString());
        else
            problems.push_back(where + ": " + name + ": a fact is neither a number nor a text");
    }
    out = std::move(given);
}

inline bool matches_any(std::string_view kind, const std::vector<std::string>& patterns)
{
    return std::any_of(patterns.begin(), patterns.end(),
                       [&](const std::string& pattern) { return kind_matches(kind, pattern); });
}
} // namespace npci
