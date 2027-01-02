#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Original bounded v6/v7-to-v8 logical container adapter. Page indices and
// offsets inside pages are unchanged; file offsets address the logical image.
struct LegacyRpakImage
{
    Bytes image, source_header;
    std::uint32_t version = 0;
    std::string encoding;
};
LegacyRpakImage normalize_legacy_rpak(Bytes source);
// The same from a file that is unpacked already. stored_header: the start of the file on disk.
LegacyRpakImage normalize_legacy_rpak(const Bytes &stored_header, std::span<const std::uint8_t> unpacked);
Package open_legacy_rpak(const fs::path &path, Bytes source);
Package open_legacy_rpak(const fs::path &path);
}
