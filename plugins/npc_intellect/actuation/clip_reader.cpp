#include "clip_reader.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace npci
{
namespace
{
const unsigned char* bytes(const void* record)
{
    return static_cast<const unsigned char*>(record);
}

template <class T> T value(const void* record, std::size_t at)
{
    T out;
    std::memcpy(&out, bytes(record) + at, sizeof(out));
    return out;
}

// The distance 0 stands for no text.
std::string text_at(const void* record, std::uint32_t field)
{
    const int away = value<int>(record, field);
    return away ? std::string(reinterpret_cast<const char*>(bytes(record) + away)) : std::string();
}
} // namespace

std::string small_letters(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return out;
}

std::string clip_record_name(const ClipLayout& layout, const void* record)
{
    return text_at(record, layout.name);
}

std::string clip_record_activity(const ClipLayout& layout, const void* record)
{
    return text_at(record, layout.activity);
}

bool clip_record_loops(const ClipLayout& layout, const void* record)
{
    return (value<std::uint32_t>(record, layout.flags) & static_cast<std::uint32_t>(layout.loops)) != 0;
}

bool clip_record_is_plain(const ClipLayout& layout, const void* record)
{
    for (const std::uint32_t side : {0u, 4u})
        if (value<int>(record, layout.blends + side) > 1 || value<int>(record, layout.parameters + side) >= 0)
            return false;
    return true;
}

int clip_record_layers(const ClipLayout& layout, const void* record)
{
    return std::max(0, value<int>(record, layout.layer_count));
}

int bone_count(const ClipLayout& layout, const void* model)
{
    return std::max(0, value<int>(model, layout.bone_count));
}

std::string bone_name(const ClipLayout& layout, const void* model, int number)
{
    const unsigned char* const first = bytes(model) + value<int>(model, layout.bones);
    return small_letters(text_at(first + static_cast<std::size_t>(number) * layout.bone_size, layout.bone_name));
}

std::vector<int> bones_named(const ClipLayout& layout, const void* model, const std::vector<std::string>& parts)
{
    std::vector<int> out;
    const int count = bone_count(layout, model);
    for (int i = 0; i < count; ++i)
    {
        const std::string name = bone_name(layout, model, i);
        if (std::any_of(parts.begin(), parts.end(), [&](const std::string& part) {
                return !part.empty() && name.find(small_letters(part)) != name.npos;
            }))
            out.push_back(i);
    }
    return out;
}

void read_clip_record(const ClipLayout& layout, const void* record, const std::vector<int>& body, int bones,
                      ClipFacts& out)
{
    const auto flags = value<std::uint32_t>(record, layout.flags);
    out.loop = (flags & static_cast<std::uint32_t>(layout.loops)) != 0;
    out.additive = (flags & static_cast<std::uint32_t>(layout.additive)) != 0;
    out.activity = clip_record_activity(layout, record);
    out.activity_weight = value<int>(record, layout.activity_weight);

    const int modifiers = value<int>(record, layout.modifiers);
    const int modifier_count = value<int>(record, layout.modifier_count);
    for (int i = 0; i < modifier_count; ++i)
    {
        const unsigned char* const row =
            bytes(record) + modifiers + static_cast<std::size_t>(i) * layout.modifier_size;
        const bool negated = value<unsigned char>(row, layout.modifier_negated) != 0;
        out.modifiers.push_back((negated ? "!" : "") + text_at(row, 0));
    }

    const int events = value<int>(record, layout.events);
    const int event_count = value<int>(record, layout.event_count);
    for (int i = 0; i < event_count; ++i)
    {
        const unsigned char* const row = bytes(record) + events + static_cast<std::size_t>(i) * layout.event_size;
        const char* const options = reinterpret_cast<const char*>(row + layout.event_options);
        // The options fill the room up to the name.
        const char* const end = std::find(options, reinterpret_cast<const char*>(row + layout.event_name), '\0');
        out.events.push_back({text_at(row, layout.event_name), std::string(options, end),
                              value<float>(row, layout.event_at) * out.seconds});
    }

    // The weights end where the modifiers begin, 1 for each bone. Another length means another set of bones, and
    // then the clip counts as one of the whole body.
    const int weights = value<int>(record, layout.bone_weights);
    out.moves_body = body.empty() || weights <= 0 || modifiers - weights != bones * static_cast<int>(sizeof(float)) ||
                     std::any_of(body.begin(), body.end(), [&](int bone) {
                         return value<float>(bytes(record) + weights,
                                             static_cast<std::size_t>(bone) * sizeof(float)) > 0;
                     });
}
} // namespace npci
