// Reads what a loaded model says about 1 of its clips from the record the game keeps of it. Engine-free: where the
// values lie comes from the bindings, and the tests read records of their own.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../repertoire/clip_facts.hpp"

namespace npci
{
// Offsets in the record of a clip, of an event in it and of the model it belongs to. Texts and lists are found by a
// distance from the start of the record that holds it.
struct ClipLayout
{
    std::uint32_t name = 0, activity = 0, flags = 0, activity_weight = 0, event_count = 0, events = 0, blends = 0,
                  parameters = 0, layer_count = 0, bone_weights = 0, modifiers = 0, modifier_count = 0;
    std::uint32_t event_at = 0, event_options = 0, event_name = 0, event_size = 0;
    std::uint32_t modifier_negated = 0, modifier_size = 0;
    std::uint32_t bone_count = 0, bones = 0, bone_name = 0, bone_size = 0;
    std::int64_t loops = 0, additive = 0; // bits of `flags`
};

std::string small_letters(std::string_view text);

// The name a record gives itself. Compared with the name the game gives the clip it tells whether the layout fits.
std::string clip_record_name(const ClipLayout& layout, const void* record);
// The activity the clip answers, empty for one that is only played by its name.
std::string clip_record_activity(const ClipLayout& layout, const void* record);
bool clip_record_loops(const ClipLayout& layout, const void* record);
// 1 pose without parameters: only then the movement does not depend on what he does at the moment.
bool clip_record_is_plain(const ClipLayout& layout, const void* record);
int clip_record_layers(const ClipLayout& layout, const void* record);

// The numbers of the bones whose name holds 1 of the parts, in any case of the letters.
std::vector<int> bones_named(const ClipLayout& layout, const void* model, const std::vector<std::string>& parts);
int bone_count(const ClipLayout& layout, const void* model);
// In small letters.
std::string bone_name(const ClipLayout& layout, const void* model, int number);

// Fills everything the record itself holds. `out.seconds` is set before, the events are placed by it. `body` are the
// bones that make a clip one of the body, `bones` how many the model has.
void read_clip_record(const ClipLayout& layout, const void* record, const std::vector<int>& body, int bones,
                      ClipFacts& out);
} // namespace npci
