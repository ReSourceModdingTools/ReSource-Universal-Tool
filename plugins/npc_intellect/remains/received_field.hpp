// The fields the client gets from the server: which of them it may use before their time. No game code in here.
// The client keeps the next picture of the world ready while it shows the one before. A few fields are used from the
// next one at once, all others when it is shown. 2 fields that only make sense together have to be of the same kind.
#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

namespace npci
{
struct ReceivedFieldPlaces
{
    std::uint32_t fields = 0, count = 0;           // in a table
    std::uint32_t name = 0, flags = 0;             // in a field
    std::uint32_t used_early = 0, early_block = 0; // flags: at once in the entity, at once in the block of the next one
};

// Null when the table has no field of that name.
inline unsigned char* received_field(const unsigned char* table, const ReceivedFieldPlaces& at, std::string_view name)
{
    const auto get = [](const unsigned char* from, std::uint32_t place, auto& out) {
        std::memcpy(&out, from + place, sizeof(out));
    };
    unsigned char* const* fields = nullptr;
    std::int32_t count = 0;
    get(table, at.fields, fields);
    get(table, at.count, count);
    for (std::int32_t i = 0; fields && i < count; ++i)
    {
        const char* own = nullptr;
        if (fields[i])
            get(fields[i], at.name, own);
        if (own && name == own)
            return fields[i];
    }
    return nullptr;
}

inline std::uint32_t received_flags(const unsigned char* field, const ReceivedFieldPlaces& at)
{
    std::uint32_t flags = 0;
    std::memcpy(&flags, field + at.flags, sizeof(flags));
    return flags;
}

// Makes `field` arrive with `leader`. False, and nothing is changed, when `leader` is not used early itself.
inline bool arrive_with(unsigned char* field, const unsigned char* leader, const ReceivedFieldPlaces& at)
{
    if (!(received_flags(leader, at) & (at.used_early | at.early_block)))
        return false;
    const std::uint32_t flags = received_flags(field, at) | at.used_early;
    std::memcpy(field + at.flags, &flags, sizeof(flags));
    return true;
}
} // namespace npci
