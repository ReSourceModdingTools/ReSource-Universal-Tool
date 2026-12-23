#pragma once
#include "formats/rb_triggers_catalog.hpp"
#include "formats/map_audio_entities.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <unordered_set>

namespace rsr::map::rb_triggers
{
// Output names, repeat rules and client legacy outputs: profile "outputs".
inline std::span<const Name> event_names()
{
    return trigger_profile().events;
}
inline bool output(Name c, Name key)
{
    const auto &p = trigger_profile();
    if (p.in(c, p.audio_output_classes) && audio_output_key(key))
        return true;
    if (auto *cls = rb_find_entity_s3(c))
        return std::any_of(cls->fields.begin(), cls->fields.end(),
                           [&](const auto &f) { return f.is_output() && f.name == key; });
    // Preserve legacy drafts without implying a client datamap.
    return client_class(c) && p.in(key, p.client_legacy);
}
inline bool repeatable(Name c, Name key)
{
    return find_trigger_class(c) && output(c, key);
}
inline bool extra_output(Name key)
{
    return trigger_profile().in(key, trigger_profile().repeatable_named);
}
inline bool valid_repeats(const Entity &entity)
{
    const auto c = entity.property("classname");
    std::unordered_set<Name> seen;
    for (std::size_t i = 0; i < entity.properties.size(); ++i)
    {
        const auto &key = entity.properties[i].first;
        if (!audio_output_key(key) && !extra_output(key))
            continue;
        if ((find_audio_entity(c) && audio_output_key(key)) || repeatable(c, key))
            continue;
        if (!seen.insert(key).second)
            return false;
    }
    return true;
}
// entity_output::event_key admits repeated On* keys on every class; the two
// non-On outputs repeat only on the trigger classes that register them.
inline bool valid_extra_repeats(const Entity &entity)
{
    const auto c = entity.property("classname");
    std::unordered_set<Name> seen;
    for (const auto &[key, value] : entity.properties)
        if (extra_output(key) && !repeatable(c, key) && !seen.insert(key).second)
            return false;
    return true;
}
inline bool number(Name value)
{
    if (value.empty())
        return false;
    double n{};
    auto end = value.data() + value.size();
    auto r = std::from_chars(value.data(), end, n);
    return r.ec == std::errc{} && r.ptr == end && std::isfinite(n);
}
inline bool vector_value(Name value)
{
    for (int i = 0; i < 3; ++i)
    {
        auto pos = value.find_first_not_of(' ');
        if (pos == Name::npos)
            return false;
        value.remove_prefix(pos);
        pos = value.find(' ');
        if (!number(value.substr(0, pos)))
            return false;
        value = pos == Name::npos ? Name{} : value.substr(pos);
    }
    return value.find_first_not_of(' ') == Name::npos;
}
// map_audio_entities_ui.cpp's native target,input,parameter,delay,count convention.
inline bool connection(Name value)
{
    std::array<Name, 5> parts{};
    for (auto &part : parts)
    {
        auto pos = value.find(',');
        part = value.substr(0, pos);
        if (pos == Name::npos)
        {
            if (&part != &parts.back())
                return false;
        }
        else
        {
            if (&part == &parts.back())
                return false;
            value.remove_prefix(pos + 1);
        }
    }
    if (parts[0].find_first_not_of(' ') == Name::npos || parts[1].find_first_not_of(' ') == Name::npos ||
        !number(parts[3]) || parts[4].empty())
        return false;
    int count{};
    auto end = parts[4].data() + parts[4].size();
    auto r = std::from_chars(parts[4].data(), end, count);
    return r.ec == std::errc{} && r.ptr == end;
}
}
