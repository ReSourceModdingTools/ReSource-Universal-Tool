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
// A payload that is produced in parts. read calls its argument with the parts in order; together they are size bytes.
struct WrapStream
{
    std::string path;
    std::uint64_t size = 0;
    std::function<void(const std::function<void(std::span<const std::uint8_t>)> &)> read;
};
struct WrapPakLayout
{
    std::uint64_t bytes = 0;          // whole package
    std::size_t added = 0, pages = 0; // new assets, pages of the whole package
};
// Appends 1 inline WRAP v1 per stream to base, an uncompressed, unpatched RPak v8, or makes a new package when base is
// empty. Existing pages, pointers and assets keep their indexes. The whole package goes to sink in order; after an
// Error the bytes already given to sink are not a package.
WrapPakLayout write_wrap_pak(std::span<const std::uint8_t> base, std::span<const WrapStream>, std::uint64_t created,
                             const std::function<void(std::span<const std::uint8_t>)> &sink);
// A package without assets: the 128-byte header of an RPak v8. created is its FILETIME.
Bytes empty_pak(std::uint64_t created);
// Uncompressed, unpatched image of a package on disk (decompresses, flattens a patch chain); ready to be a base.
Bytes wrap_pak_base(const fs::path &pak);
// Where payloads of these sizes go in new data pages, in order. Page indexes count from 0.
struct WrapPages
{
    struct Place
    {
        std::uint32_t page = 0, offset = 0;
    };
    std::vector<Place> payloads;
    std::vector<std::uint32_t> sizes; // 1 per page
};
WrapPages layout_wrap_pages(std::span<const std::uint64_t> sizes);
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
