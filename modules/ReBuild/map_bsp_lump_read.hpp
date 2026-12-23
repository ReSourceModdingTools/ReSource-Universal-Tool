#pragma once
// Read-side lump access of an rBSP (import, recovery, inspection, preview): one rule for where the bytes of a
// lump come from and how many of them belong to it, as the Season 3 loader applies it:
//
//   - the header holds 128 rows {fileofs, filelen, version, uncompressed size} at 16 + id * 16 and, at +0x0C, the
//     highest lump id in use. A lump above that id, or with length 0, is empty.
//   - a lump file <map>.bsp.<id as 4 hex digits>.bsp_lump replaces the .bsp data of that lump. The lump is still
//     as long as the header says: bytes past that length are never read and a shorter file is a cut lump. The
//     stock game takes 44 lumps from such files (bsp::engine_external_lumps); the SDK loader and the shipped maps
//     use a file for every lump, so a file is taken for any id.
//   - the game lump (0x23) is read outside the lump helper: the loader seeks its header offset and reads the
//     directory and the static props without using the header length.
//   - lump 0x69 is the one lump whose file is shorter than its header length by design: while lump 0x62 is a lump
//     file, the 0x69 file leaves out its third part although the header counts it. Its
//     size rule is in rsr/map_lightmap_format.hpp.
// The reader is lenient on purpose, it serves recovery: it reports what was missing or cut short instead of
// refusing the map. The strict whole-container reader is bsp::read_container (rsr/map_bsp_split.hpp).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace rsr::map::bsp
{
inline constexpr std::uint32_t rbsp_magic = 0x50534272;             // "rBSP"
inline constexpr unsigned lump_rows = 128;                          // the loader refuses a lump id above 0x7f
inline constexpr std::size_t lump_table_bytes = 16 + lump_rows * 16; // 0x810: magic, version, revision, last id, rows
inline constexpr unsigned game_lump_id = 0x23;
inline constexpr unsigned realtime_light_lump_id = 0x69;
// Header versions the Season 3 loader accepts. It never reads the map revision.
inline constexpr std::uint32_t engine_version_first = 44, engine_version_last = 47;
constexpr bool engine_version_accepted(std::uint32_t version)
{
    return version >= engine_version_first && version <= engine_version_last;
}
inline std::uint32_t header_word(std::span<const std::uint8_t> header, std::size_t at)
{
    return at + 4 <= header.size() ? std::uint32_t(header[at]) | std::uint32_t(header[at + 1]) << 8 |
                                         std::uint32_t(header[at + 2]) << 16 | std::uint32_t(header[at + 3]) << 24
                                   : 0;
}
// Header version when the bytes start an rBSP the Season 3 loader accepts.
inline std::optional<std::uint32_t> engine_version(std::span<const std::uint8_t> header)
{
    const auto version = header_word(header, 4);
    if (header.size() < 16 || header_word(header, 0) != rbsp_magic || !engine_version_accepted(version))
        return std::nullopt;
    return version;
}
// Header row of a lump as the loader uses it.
struct LumpRow
{
    std::uint64_t offset{}, size{};
    bool used{}; // the row exists and the id is not above the header's highest lump id
};
inline LumpRow lump_row(std::span<const std::uint8_t> header, unsigned id)
{
    LumpRow row;
    const std::size_t at = 16 + std::size_t(id) * 16;
    if (id >= lump_rows || at + 16 > header.size() || id > header_word(header, 12))
        return row;
    row.offset = header_word(header, at);
    row.size = header_word(header, at + 4);
    row.used = true;
    return row;
}
// Both spellings of a lump file's suffix: the shipped files use lowercase hex, the game formats "%s.%.4X.bsp_lump".
inline std::array<std::string, 2> lump_file_suffixes(unsigned id)
{
    std::array<std::string, 2> out;
    const char *formats[2]{".%04x.bsp_lump", ".%04X.bsp_lump"};
    for (unsigned i = 0; i < 2; ++i)
    {
        char text[32];
        std::snprintf(text, sizeof text, formats[i], id);
        out[i] = text;
    }
    return out;
}
struct LumpSource
{
    std::vector<std::uint8_t> bytes;
    std::uint64_t file_offset{}; // of bytes[0] in the file they were read from: the header offset, or 0 in a lump file
    std::uint64_t header_size{}; // lump length in the header row
    bool external{};             // read from a lump file
    bool missing{};              // the header gives a length, but neither a lump file nor the .bsp holds the data
    bool cut{};                  // fewer bytes than the header length were there
};
// external(id, limit): the first `limit` bytes of the lump file of `id` (fewer when the file is shorter), or
// nullopt when there is none. internal(offset, size): `size` bytes of the .bsp at `offset`; bsp_size is the size
// of the .bsp.
template <class External, class Internal>
LumpSource read_lump(std::span<const std::uint8_t> header, std::uint64_t bsp_size, unsigned id, External &&external,
                     Internal &&internal)
{
    LumpSource out;
    const auto row = lump_row(header, id);
    if (!row.used)
        return out;
    out.header_size = row.size;
    const bool unsized = id == game_lump_id && !row.size;
    if (!row.size && !unsized)
        return out;
    const std::uint64_t limit = unsized ? (std::numeric_limits<std::uint64_t>::max)() : row.size;
    if (std::optional<std::vector<std::uint8_t>> file = external(id, limit))
    {
        out.bytes = std::move(*file);
        if (out.bytes.size() > limit)
            out.bytes.resize(static_cast<std::size_t>(limit));
        out.external = true;
        out.cut = !unsized && out.bytes.size() < row.size;
        return out;
    }
    // Inside the .bsp a lump cannot start in the lump table; a row that says so belongs to a lump file.
    if (row.offset < lump_table_bytes || row.offset >= bsp_size)
    {
        out.missing = !unsized;
        return out;
    }
    out.bytes = internal(row.offset, (std::min)(limit, bsp_size - row.offset));
    out.file_offset = row.offset;
    out.cut = !unsized && out.bytes.size() < row.size;
    return out;
}
// One line for a lump that was not read whole, empty when it was. A shorter lump file of 0x69 is its regular form
// (see the top of this file), so that case is left to the caller's own size check.
inline std::string lump_note(unsigned id, const LumpSource &lump)
{
    if ((!lump.missing && !lump.cut) || (id == realtime_light_lump_id && lump.external && !lump.missing))
        return {};
    char name[16];
    std::snprintf(name, sizeof name, "0x%02X", id);
    if (lump.missing)
        return std::string("Lump ") + name + " has " + std::to_string(lump.header_size) +
               " bytes in the header, but neither a lump file nor the .bsp holds them.";
    return std::string("Lump ") + name + " is cut short: " + std::to_string(lump.bytes.size()) + " of " +
           std::to_string(lump.header_size) + " bytes" + (lump.external ? " in its lump file." : " in the .bsp.");
}
// The lump file of `id` beside the .bsp, in either spelling.
inline std::optional<std::filesystem::path> lump_file(const std::filesystem::path &bsp, unsigned id)
{
    for (const auto &suffix : lump_file_suffixes(id))
    {
        auto file = bsp;
        file += suffix;
        std::error_code ec;
        if (std::filesystem::is_regular_file(file, ec))
            return file;
    }
    return std::nullopt;
}
// Up to `limit` bytes of a file from `offset`; fewer when the file ends earlier, none when it cannot be read.
inline std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path &path, std::uint64_t offset,
                                                 std::uint64_t limit)
{
    std::vector<std::uint8_t> bytes;
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || offset >= size)
        return bytes;
    std::ifstream file(path, std::ios::binary);
    bytes.resize(static_cast<std::size_t>((std::min<std::uint64_t>)(limit, size - offset)));
    if (!file.seekg(std::streamoff(offset)) ||
        (!bytes.empty() && !file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()))))
        bytes.clear();
    return bytes;
}
// Lump `id` of a map on disk; `header` is the start of the .bsp (lump_table_bytes of it).
inline LumpSource read_lump(const std::filesystem::path &bsp, std::span<const std::uint8_t> header, unsigned id)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(bsp, ec);
    return read_lump(
        header, ec ? 0 : std::uint64_t(size), id,
        [&](unsigned lump, std::uint64_t limit) -> std::optional<std::vector<std::uint8_t>> {
            if (const auto file = lump_file(bsp, lump))
                return read_file_bytes(*file, 0, limit);
            return std::nullopt;
        },
        [&](std::uint64_t offset, std::uint64_t count) { return read_file_bytes(bsp, offset, count); });
}
}
