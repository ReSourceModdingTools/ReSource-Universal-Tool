#pragma once
#include "formats/animation_preview.hpp"
#include "foundation/core.hpp"
#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>
namespace rsr
{
// Sequences that lost the rotation channel of their root bone. A sequence without that channel takes the rig's rest
// rotation. When the other sequences of the rig turn the root away from rest, the whole model then lies down.
struct SequenceRootClip
{
    std::uint64_t guid{};
    std::string name;
    // Lost: the pose is stored for the turned root, so the channel can be put back. Otherwise the pose fits both, or
    // the sequence stores its poses in a form the channel cannot be written to: `note` says which.
    bool lost{};
    std::string note;
};
struct SequenceRootReport
{
    unsigned bones{}, root{};
    // Root rotation most of the rig's sequences that store one start with.
    std::array<float, 4> rotation{0, 0, 0, 1};
    // Only the sequences that lack the channel and may need it; empty for a rig in order.
    std::vector<SequenceRootClip> clips;
};
// Reads every sequence a packed rig (ARIG) lists. Decided from the stored channels and poses alone. The answer is kept
// while the package set is in use.
std::shared_ptr<const SequenceRootReport> check_sequence_roots(std::span<const Package>, std::size_t package,
                                                               const Asset &rig);
// Whether a packed model has a rig with a sequence that can be repaired.
bool model_lost_sequence_root(std::span<const Package>, std::size_t package, const Asset &model);
// The sequence with a constant root rotation in every section that has none, and with `label` as its own name when that
// is not empty. Everything already stored keeps its place; what changes is written after it.
Bytes repair_sequence_root(std::span<const std::uint8_t> rseq, unsigned bones, unsigned root,
                           const std::array<float, 4> &rotation, std::string_view label);
void test_sequence_root_repair();
}
