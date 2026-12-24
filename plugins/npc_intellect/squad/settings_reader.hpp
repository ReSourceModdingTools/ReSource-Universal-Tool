// Reads the numbers of a data file into plain structs by name. Every key must be there and in range, so a value
// is never silently a default hidden in the code. Engine-free.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"

namespace npci
{
template <class Struct> struct NumberKey
{
    const char* name;
    double Struct::*at;
    double low;
    double high; // the range in which the value has a meaning, not a taste
};

constexpr double kAnyNumber = 1e30;

template <class Struct, std::size_t Count>
void read_numbers(const Json& object, Struct& out, const NumberKey<Struct> (&keys)[Count], const std::string& where,
                  Problems& problems, std::vector<std::string_view> known = {})
{
    for (const NumberKey<Struct>& key : keys)
    {
        known.push_back(key.name);
        double value = 0;
        if (!real(object, key.name, value))
            problems.push_back(where + ": " + key.name + " is missing or not a number");
        else if (!std::isfinite(value) || value < key.low || value > key.high)
            problems.push_back(where + ": " + key.name + " is out of its range");
        else
            out.*(key.at) = value;
    }
    report_unknown_keys(object, known, where, problems);
}

// Straight lines between points, flat outside them.
struct Curve
{
    std::vector<std::pair<double, double>> points;

    double at(double x) const
    {
        if (points.empty())
            return 0;
        if (x <= points.front().first)
            return points.front().second;
        for (std::size_t i = 1; i < points.size(); ++i)
            if (x <= points[i].first)
            {
                const double span = points[i].first - points[i - 1].first;
                const double part = span > 0 ? (x - points[i - 1].first) / span : 1.0;
                return points[i - 1].second + (points[i].second - points[i - 1].second) * part;
            }
        return points.back().second;
    }
};

// `from_zero`: a chance curve has to start at (0,0) and never fall, else something would happen for no reason.
inline void read_curve(const Json& object, const char* name, bool from_zero, Curve& out, const std::string& where,
                       Problems& problems)
{
    const std::string at = where + ": " + name;
    const Json* const list = member(object, name);
    if (!list || !list->IsArray() || list->Empty())
    {
        problems.push_back(at + " is missing or not a list of points");
        return;
    }
    Curve curve;
    for (const Json& point : list->GetArray())
    {
        if (!point.IsArray() || point.Size() != 2 || !point[0].IsNumber() || !point[1].IsNumber())
        {
            problems.push_back(at + " has a point that is not 2 numbers");
            return;
        }
        const double x = point[0].GetDouble(), y = point[1].GetDouble();
        if (!curve.points.empty() && x <= curve.points.back().first)
        {
            problems.push_back(at + " does not go up from point to point");
            return;
        }
        if (from_zero && (y < 0 || y > 1 || (!curve.points.empty() && y < curve.points.back().second)))
        {
            problems.push_back(at + " is not a chance that only rises");
            return;
        }
        curve.points.emplace_back(x, y);
    }
    if (from_zero && (curve.points.front().first != 0 || curve.points.front().second != 0))
    {
        problems.push_back(at + " has to start at 0, 0");
        return;
    }
    out = std::move(curve);
}

// Free keys with a number each.
inline void read_number_map(const Json& object, std::map<std::string, double, std::less<>>& out,
                            const std::string& where, Problems& problems)
{
    if (!object.IsObject())
    {
        problems.push_back(where + " is not an object");
        return;
    }
    for (const auto& entry : json_members(object))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        if (!entry.value.IsNumber() || !std::isfinite(entry.value.GetDouble()))
            problems.push_back(where + ": " + name + " is not a number");
        else
            out[name] = entry.value.GetDouble();
    }
}

// The member as an object, or null with the problem noted.
inline const Json* object_of(const Json& object, const char* name, const std::string& where, Problems& problems)
{
    const Json* const found = member(object, name);
    if (found && found->IsObject())
        return found;
    problems.push_back(where + ": " + name + " is missing or not an object");
    return nullptr;
}

inline const Json* array_of(const Json& object, const char* name, const std::string& where, Problems& problems)
{
    const Json* const found = member(object, name);
    if (found && found->IsArray())
        return found;
    problems.push_back(where + ": " + name + " is missing or not a list");
    return nullptr;
}

inline double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}
} // namespace npci
