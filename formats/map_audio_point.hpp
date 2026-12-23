#pragma once
#include "formats/map_audio_entities.hpp"
#include <algorithm>

namespace rsr::map::point_audio
{
// S3 map audio point entity. parentBrushModel is
// optional. Never synthesize it for an unbound point.
// The emitter's fields and event keys come from foundation/profiles/rebuild/audio-entities.json:
// the first event key is the one the client parser reads, later keys are import aliases.
// Keep even an empty alias editable in place.
inline std::string_view class_of(const AudioEntityDraft &draft)
{
    return draft.classname;
}
inline std::string class_of(const Entity &entity)
{
    return entity.property("classname");
}
template <class Source> inline std::string_view field(const Source &draft)
{
    const auto *emitter = find_audio_entity(class_of(draft));
    if (!emitter || emitter->event_keys.empty())
        emitter = audio_role_class(AudioRole::Emitter);
    if (!emitter || emitter->event_keys.empty())
        return {};
    const auto names = emitter->event_keys;
    std::string_view first;
    for (auto key : names)
        for (const auto &[k, v] : draft.properties)
            if (k == key)
            {
                if (!v.empty())
                    return key;
                if (first.empty())
                    first = key;
            }
    return first.empty() ? names[0] : first;
}

// Keep classname and origin in their original slots on an ordinary edit.
// The draft excludes both. Preserve even noncanonical coordinate spelling
// unless the editor actually moved this emitter.
inline void update(Entity &entity, const AudioEntityDraft &draft, const std::string &origin)
{
    const auto old = entity.origin();
    const bool moved = old.x != draft.origin.x || old.y != draft.origin.y || old.z != draft.origin.z;
    auto next = draft.properties.begin();
    decltype(entity.properties) result;
    bool had_origin = false;
    for (const auto &pair : entity.properties)
    {
        if (pair.first == "classname")
            result.push_back(pair);
        else if (pair.first == "origin")
        {
            had_origin = true;
            result.emplace_back(pair.first, moved ? origin : pair.second);
        }
        else if (next != draft.properties.end())
            result.push_back(*next++);
    }
    if (!had_origin && moved)
        result.emplace_back("origin", origin);
    result.insert(result.end(), next, draft.properties.end());
    entity.properties = std::move(result);
}

// The game compares ASCII without case, against "true".
inline bool enabled(std::string_view value)
{
    return value == "1" || lower(std::string(value)) == "true";
}
inline bool valid_enabled(std::string_view value)
{
    return enabled(value) || value == "0" || lower(std::string(value)) == "false";
}

// The game copies soundName into 64 bytes.
// Script SetSoundName hashes the full argument.
inline std::string_view client_name(std::string_view name)
{
    if (name.size() <= 63)
        return name;
    std::size_t end = 63;
    while (end && (static_cast<unsigned char>(name[end]) & 0xc0) == 0x80)
        --end;
    return name.substr(0, end);
}
inline std::uint64_t sound_id(std::string_view name)
{
    std::uint64_t id = 0xcbf29ce484222325ULL;
    for (unsigned char c : name)
    {
        if (c >= 'A' && c <= 'Z')
            c += 32;
        else if (c == '.')
            c = '_';
        id = (id * 0x100000001b3ULL) ^ c;
    }
    return id;
}
}
