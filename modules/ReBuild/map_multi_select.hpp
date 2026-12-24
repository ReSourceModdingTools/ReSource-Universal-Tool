#pragma once
#include "modules/ReBuild/map_move_snap.hpp"
#include <cstdint>
#include <span>
#include <vector>
namespace rsr::map
{
// Developer notes selected together with objects. Valid only while the object selection it was made with stands, so
// every plain pick elsewhere ends it.
struct NoteSelection
{
    std::vector<std::uint64_t> ids; // ascending
    std::uint64_t selection_revision{};
};
// Where the next range starts after a range select; without one it is the object selected last.
struct RangeAnchor
{
    ObjectId id{};
    std::uint64_t selection_revision{};
};
// The ids from the anchor to the clicked one in the order a list shows them, both included. Only the clicked one
// when the anchor is not in the list.
std::vector<std::uint64_t> list_range(std::span<const std::uint64_t> shown, std::uint64_t anchor,
                                      std::uint64_t clicked);
// The ids whose bounds the segment from-to passes through. A volume around the whole segment (a trigger, a terrain, a
// sky box) surrounds the objects rather than standing between them, so it is left out.
std::vector<std::uint64_t> line_selection(std::span<const MoveSnapBounds> objects, Vec3 from, Vec3 to);
void test_map_multi_select();
} // namespace rsr::map
