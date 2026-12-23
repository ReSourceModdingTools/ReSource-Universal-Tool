#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Returns native expanded image: original version-specific compressed header is retained.
// Caller must interpret/normalize flags and size fields separately for loading.
// Verified profile: v7/v8 RTech flag 0x100 (optional flag1), 4MiB input/output chunks.
Bytes decode_rpak_storage(std::span<const uint8_t> source);
// Decode just the leading metadata of a v8 RTech file for candidate selection.
Bytes read_rtech_rpak_prefix(const fs::path &path, std::uint64_t size);
void test_rpak_codec();
}
