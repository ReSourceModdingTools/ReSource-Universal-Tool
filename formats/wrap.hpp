#pragma once
#include "foundation/core.hpp"
#include <functional>
namespace rsr
{
struct WrapInfo
{
    std::string path, name, export_name;
    std::uint32_t stored_size = 0, decoded_size = 0, prefix_size = 0;
    std::uint16_t flags = 0;
    bool compressed = false, streamed = false, script = false;
};
struct WrapExportOptions
{
    bool original_extensions = false, strip_text_terminator = false;
};
// Original adapters for our authored WRAP/STARPAK patch profiles. No codec is bundled.
WrapInfo inspect_wrap(const Package &, const Asset &);
Bytes read_wrap(const Package &, const Asset &); // exact complete decoded payload
ExportResult export_wrap(const Package &, const Asset &, WrapExportOptions = {});
std::string wrap_blocker(const Package &, const Asset &);
// Season 3 registers WRAP version 1 with a 16-byte header: payload size and pointer, no
// path. The GUID of the path is therefore the only name such an asset has.
struct WrapSource
{
    std::string path; // game-relative, as the game asks for the file
    Bytes data;
};
// Uncompressed RPak v8 with 1 inline WRAP v1 per source. created is the FILETIME of the header.
Bytes write_wrap_pak(std::span<const WrapSource>, std::uint64_t created);
// Explicit user-selected codec dependency; absolute path and OodleLZ_Decompress
// export are required. No PATH/current-directory DLL search or auto-download.
void set_wrap_oodle_library(const fs::path &dll);
fs::path wrap_oodle_library();
// Bounded typed codec adapter for alternate hosts and isolated tests.
using WrapDecode = std::function<Bytes(std::span<const std::uint8_t>, std::size_t)>;
void set_wrap_decoder(WrapDecode);
// Shared stateless payload adapter for WRAP, RPAK and other verified profiles.
// Uses the same explicitly selected user-owned DLL/callback, never a new codec.
bool oodle_decoder_available();
Bytes decode_oodle_payload(std::span<const std::uint8_t>, std::size_t decoded_size);
void test_wrap();
}
