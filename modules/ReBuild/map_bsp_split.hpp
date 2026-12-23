#pragma once
#include "formats/map_bsp.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace rsr::map::bsp
{
// Lumps the unmodified S3 engine takes from <map>.bsp.<id>.bsp_lump files: Lump_IsExternalBspLump, r5apex.exe
// The loader switches over exactly these 44 ids. Every other lump is read from the .bsp at its header offset.
// The same set is external_lumps.stock_ids in formats/profiles/formats/rbsp47.json.
inline constexpr std::array<std::uint8_t, 44> engine_external_lumps{
    0x01, 0x03, 0x05, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x1e, 0x25, 0x26, 0x27, 0x47, 0x48,
    0x49, 0x4a, 0x4f, 0x62, 0x63, 0x64, 0x65, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e,
    0x6f, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7c, 0x7e, 0x7f};
inline constexpr bool engine_external_lump(std::size_t id)
{
    return std::find(engine_external_lumps.begin(), engine_external_lumps.end(), id) != engine_external_lumps.end();
}
// Lumps no loader of the S3 engine requests. Some shipped split
// maps keep the length in the header but have no file for them.
inline constexpr std::array<std::uint8_t, 7> engine_unloaded_lumps{0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x61};
inline constexpr bool engine_unloaded_lump(std::size_t id)
{
    return std::find(engine_unloaded_lumps.begin(), engine_unloaded_lumps.end(), id) != engine_unloaded_lumps.end();
}
// ".0069.bsp_lump", appended to the full .bsp file name. Lowercase like the shipped files; the engine formats
// uppercase ("%s.%.4X.bsp_lump") and parses the id as base 16, so both cases name the same lump.
std::string external_lump_suffix(std::size_t id);

// Which loader the split map is written for.
enum class SplitLoader
{
    stock_engine, // only engine_external_lumps may leave the .bsp
    sdk           // the R5 SDK loader is present: it tries a lump file for every id, so every lump leaves the .bsp
};
// Contents of the lump files found beside a .bsp, by lump id.
using ExternalLumps = std::array<std::optional<std::vector<std::uint8_t>>, 128>;
struct ExternalLumpFile
{
    std::size_t id{};
    std::vector<std::uint8_t> bytes;
};
struct SplitContainer
{
    std::vector<std::uint8_t> bsp;
    std::vector<ExternalLumpFile> lumps;
};
// A present lump file replaces the .bsp data of that lump. As in the engine the header length is the lump size: a
// shorter file is refused, bytes past that length are not read. Lump 0x69 is the exception: while lump 0x62 is
// external its data lacks the third plane of every page, which is restored as zeros (the engine never uploads it),
// so the result always holds the full, header-length form. A missing file is an error, except for a lump the engine
// never loads, which is left empty.
bool parse_split_container(std::span<const std::uint8_t> bsp, ExternalLumps external, Container &out,
                           std::string &error, ContainerProfilePolicy = ContainerProfilePolicy::authored);
// Reads single-file, split and mixed maps from disk.
bool read_container(const std::filesystem::path &bsp, Container &out, std::string &error,
                    ContainerProfilePolicy = ContainerProfilePolicy::authored);
bool encode_split_container(const Container &image, SplitLoader loader, SplitContainer &out, std::string &error,
                            ContainerProfilePolicy = ContainerProfilePolicy::authored);
// Stages every file before the first one is replaced; the .bsp is committed last.
bool write_split_container_atomic(const std::filesystem::path &bsp, const Container &image, SplitLoader loader,
                                  std::string &error, ContainerProfilePolicy = ContainerProfilePolicy::authored);
}
