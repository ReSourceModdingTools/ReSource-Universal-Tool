// Whether a model can take the place of the body somebody has, from what both models say about themselves. Engine-free:
// where the values lie comes from the bindings, and the tests read models from files.
#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>

#include "clip_reader.hpp"

namespace npci
{
// Offsets in the record of a model, of a hit box set and of a hit box. A list lies at a distance from its owner's start.
struct HitBoxLayout
{
    std::uint32_t sets = 0, first_set = 0, boxes = 0, first_box = 0, bone = 0, group = 0, set_size = 0, box_size = 0;
};

struct ModelFacts
{
    std::set<std::string> bones;     // all of them, in small letters
    std::set<std::string> hit_bones; // those that carry a hit box
    std::set<int> hit_groups;        // the parts of the body a hit is told by
    std::set<std::string> actions;   // the activities it stays in, read from its looping clips, without those a body can spare
    bool actions_known = false;
};

ModelFacts read_skeleton(const ClipLayout& layout, const HitBoxLayout& boxes, const void* model);
// Adds the activities a body stays in: those with a looping clip. Without one of them it stands there without a pose,
// while a clip that is played once and is not there is only not played. `clip` gives the record of a number, null for one that is not there.
void read_actions(const ClipLayout& layout, int clips, const std::function<const void*(int)>& clip,
                  const std::function<bool(const std::string&)>& needed, ModelFacts& out);

// What the body somebody has now does and the other one cannot, in words. Empty: it fits.
std::string misfit(const ModelFacts& worn, const ModelFacts& other);
} // namespace npci
