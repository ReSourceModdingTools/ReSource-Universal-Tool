// Finds a clip by its name in the list the game keeps of a model's clips. Engine-free.
//
// The game searches the list by halves, which only works on a list in the order of the names. It never sorts the list
// and never checks it, and many models of the game itself and of mods come out of order. A name it misses costs the
// model a wrong clip: the layers of a clip are named, and the number of a missed one falls on whatever clip stands
// before the list. So a name the game did not find is looked for again, 1 entry after the other.
#pragma once

#include <cstdint>

namespace npci
{
// As the game has it. The clips of the model's own data come first in its numbering, the named ones after them.
struct ClipList
{
    std::int32_t named_count = 0;
    std::int32_t record_count = 0;
    const void* const* records = nullptr; // each holds the address of its name at kRecordName
    const char* const* names = nullptr;
};
static_assert(sizeof(ClipList) == 24);
constexpr std::uint32_t kRecordName = 8;

inline bool same_clip_name(const char* a, const char* b)
{
    const auto lowered = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
    if (!a || !b)
        return false;
    for (; lowered(*a) == lowered(*b); ++a, ++b)
        if (*a == '\0')
            return true;
    return false;
}

// The number the game gives the clip, -1 when the list does not have it.
inline int find_clip_number(const ClipList& list, const char* name)
{
    if (list.names)
        for (int i = 0; i < list.named_count; ++i)
            if (same_clip_name(name, list.names[i]))
                return list.record_count + i;
    if (list.records)
        for (int i = 0; i < list.record_count; ++i)
            if (const auto* const record = static_cast<const unsigned char*>(list.records[i]))
                if (same_clip_name(name, *reinterpret_cast<const char* const*>(record + kRecordName)))
                    return i;
    return -1;
}
} // namespace npci
