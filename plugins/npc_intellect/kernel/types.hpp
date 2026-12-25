// The words every module of the plugin shares: a point, an entity handle, a squad id, an event, a threat.
// Engine-free. Nothing here knows the game; the glue of a module turns game data into these.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace npci
{
struct Vec3
{
    float x = 0, y = 0, z = 0;
};

inline Vec3 operator+(const Vec3& a, const Vec3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(const Vec3& a, const Vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(const Vec3& a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
inline float dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(const Vec3& a)
{
    return std::sqrt(dot(a, a));
}
inline float distance(const Vec3& a, const Vec3& b)
{
    return length(a - b);
}
// Distance on the ground plane, height left out.
inline float distance_2d(const Vec3& a, const Vec3& b)
{
    const float x = a.x - b.x, y = a.y - b.y;
    return std::sqrt(x * x + y * y);
}
// Whether somebody at `at` is at his goal, the way the engine judges an assault point: within its radius on the ground
// plane and within its height, which is never more than the radius. So a place on another floor is not reached from
// below it. Without a height of its own the goal is as high as it is wide.
inline bool at_goal(const Vec3& at, const Vec3& goal, double radius, double height = std::numeric_limits<double>::max())
{
    return static_cast<double>(distance_2d(at, goal)) <= radius &&
           std::abs(static_cast<double>(at.z - goal.z)) <= std::min(radius, height);
}
// Whether 2 places are on 1 floor for somebody of this height: between 2 floors there is room for him.
inline bool same_floor(const Vec3& a, const Vec3& b, double height)
{
    return std::abs(static_cast<double>(a.z - b.z)) <= height;
}
// The zero vector stays the zero vector.
inline Vec3 normalized(const Vec3& a)
{
    const float size = length(a);
    return size > 0 ? a * (1.0f / size) : Vec3{};
}
inline Vec3 lerp(const Vec3& a, const Vec3& b, float t)
{
    return a + (b - a) * t;
}

// An entity handle as the game writes it. kNoHandle is the plugin's own "nobody"; glue code turns the game's
// invalid handle (a value of the bindings) into it.
using Handle = std::uint32_t;
constexpr Handle kNoHandle = 0xffffffffu;

// The plugin's own id of a squad group. It outlives the leader and any engine squad the group uses.
using SquadId = std::uint32_t;
constexpr SquadId kNoSquad = 0;

// Something that happened or was said. Modules talk to each other through events, so a module that is switched
// off only leaves its events out. A kind is dotted lower case text such as "contact.new" or "order.advance";
// which kinds exist is decided by the modules and their data files, never by this header.
struct Event
{
    std::string kind;
    double time = 0;
    Handle source = kNoHandle;  // who did it or says it
    Handle subject = kNoHandle; // who or what it is about
    SquadId squad = kNoSquad;
    Vec3 position;
    bool has_position = false;
    // Above 0: handed out at once. 0: handed out at the next tick, in the order of publication.
    int priority = 0;
    std::vector<std::pair<std::string, double>> numbers;
    std::vector<std::pair<std::string, std::string>> texts;

    Event& set(std::string_view name, double value)
    {
        for (auto& [known, held] : numbers)
            if (known == name)
            {
                held = value;
                return *this;
            }
        numbers.emplace_back(std::string(name), value);
        return *this;
    }
    Event& set(std::string_view name, std::string_view value)
    {
        for (auto& [known, held] : texts)
            if (known == name)
            {
                held = std::string(value);
                return *this;
            }
        texts.emplace_back(std::string(name), std::string(value));
        return *this;
    }
    Event& at(const Vec3& where)
    {
        position = where;
        has_position = true;
        return *this;
    }
    double number(std::string_view name, double fallback = 0) const
    {
        for (const auto& [known, held] : numbers)
            if (known == name)
                return held;
        return fallback;
    }
    // Empty when the event has no such text.
    std::string_view text(std::string_view name) const
    {
        for (const auto& [known, held] : texts)
            if (known == name)
                return held;
        return {};
    }
};

// True when `kind` is `pattern`, or `pattern` ends in '.' and `kind` starts with it ("order." takes every order).
inline bool kind_matches(std::string_view kind, std::string_view pattern)
{
    if (!pattern.empty() && pattern.back() == '.')
        return kind.size() >= pattern.size() && kind.substr(0, pattern.size()) == pattern;
    return kind == pattern;
}

// What somebody believes about an opponent: a place with an honest error, not the truth.
struct Threat
{
    Handle who = kNoHandle;
    Vec3 position;
    float error_radius = 0; // how far off the position may be
    double perceived = 0;   // game time it was last seen, heard or told
    double certainty = 0;   // 0 a guess, 1 seen right now
};
} // namespace npci
