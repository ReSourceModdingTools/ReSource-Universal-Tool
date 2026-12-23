#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct OodleRpakProfile
{
    unsigned version = 0, header_bytes = 0;
    std::uint64_t stored_payload_bytes = 0, decoded_payload_bytes = 0;
    bool stored_size_excludes_header = false;
};
OodleRpakProfile inspect_oodle_rpak(std::span<const std::uint8_t>);
// Reuses the explicitly configured WRAP Oodle DLL/callback. Returns native
// expanded header+payload bytes, retaining the original encoded header exactly
// like existing RTech/ZSTD adapters; the container caller normalizes its flags.
Bytes decode_oodle_rpak(std::span<const std::uint8_t>);
// Exact Alpha streamed compression tags. Ordinary Oodle and uncompressed
// payloads are supported; unfinished Snowflake and headerless RTech stay guarded.
enum class ProfileStreamCodec
{
    none = 0,
    rtech = 1,
    snowflake = 2,
    oodle = 3
};
Bytes decode_profile_stream(std::span<const std::uint8_t>, std::size_t decoded_size, ProfileStreamCodec);
}
