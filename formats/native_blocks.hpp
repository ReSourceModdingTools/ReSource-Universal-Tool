#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Sorted file offsets of every pointer the game sets when it loads this RPAK. A pointer field that is not in here is
// empty, whatever its bytes say: page 0 offset 0 is a real place. An open package keeps its table.
std::shared_ptr<const std::vector<std::uint64_t>> relocation_table(const Package &);
// The memory of 1 RPAK asset, cut out of its package pages so another writer can place it again.
struct NativeBlock
{
    Range source;
    std::uint32_t flags = 0, alignment = 1;
};
struct NativeLink
{
    std::size_t source_block = 0, target_block = 0;
    std::uint64_t source_offset = 0, target_offset = 0;
};
struct NativeReference
{
    std::size_t block = 0;
    std::uint64_t offset = 0, guid = 0;
};
struct NativeBlocks
{
    std::vector<NativeBlock> blocks; // block 0 is exactly the asset header
    std::vector<NativeLink> links;
    std::vector<NativeReference> references;
};
// Follows every relocation from the header. extents are the tables the format reader has sized: each stays in 1 block.
NativeBlocks native_blocks(const Package &, const Asset &, std::span<const Range> extents);
void test_native_blocks();
}
