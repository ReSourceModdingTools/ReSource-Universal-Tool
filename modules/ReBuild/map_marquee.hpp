#pragma once
#include "formats/map_document.hpp"
#include <cstdint>

namespace rsr::map
{
struct MarqueeRect
{
    double left{}, top{}, right{}, bottom{};
};
struct MarqueeCandidate
{
    ObjectId id{};
    double left{}, top{}, right{}, bottom{};
    bool valid{true};
};
// Original screen-space rectangle matching. Drag endpoints may be reversed;
// candidate bounds must be ordered. Invalid (e.g. behind-camera) candidates are
// ignored. Inclusive intersection includes points and contact with the rim.
// Finite coordinates; work_budget is an optional caller bound on candidates.
// Output is ascending unique IDs, unchanged on failure. No document mutation.
bool select_marquee(MarqueeRect drag, std::span<const MarqueeCandidate>, std::vector<ObjectId> &out, std::string &error,
                    std::size_t work_budget = SIZE_MAX);
void test_map_marquee();
}
