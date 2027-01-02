#pragma once
#include "foundation/core.hpp"
#include <array>
#include <optional>
namespace rsr
{
// Returns native expanded image: original version-specific compressed header is retained.
// Caller must interpret/normalize flags and size fields separately for loading.
// Verified profile: v7/v8 RTech flag 0x100 (optional flag1), 4MiB input/output chunks.
Bytes decode_rpak_storage(std::span<const uint8_t> source);
// Decode just the leading metadata of a v8 RTech file for candidate selection.
Bytes read_rtech_rpak_prefix(const fs::path &path, std::uint64_t size);
// The mandatory and optional stream path lists of a v8 package, as stored. Only the start of a compressed package is
// unpacked. Nothing where that is not possible; that says nothing about the contents.
std::optional<std::array<Bytes, 2>> rpak_stream_lists(const fs::path &path);
void test_rpak_codec();
}
