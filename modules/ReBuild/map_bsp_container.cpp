#include "formats/map_entity_output.hpp"
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/rb_triggers_io.hpp"
#include "formats/map_entity_io.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
// Original bounded S3 rBSP container implementation, not copied compiler code.
// Format facts: Apex source; credits r-ex/rexx and rika format research.
#include "formats/map_bsp.hpp"
#include "modules/ReBuild/map_bsp_split.hpp"
#include "foundation/map_bsp_vertex_profile.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "formats/map_baked_lighting.hpp"
#include "formats/map_static_props.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "formats/map_worldlight_rows.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <charconv>
#include <cstdio>
#include <deque>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
namespace rsr::map::bsp
{
namespace
{
constexpr std::size_t header_size = 16 + 128 * 16, authored_maximum_size = 0x7fffffffu,
                      source_analysis_maximum_size = 0x7fffffffu;
constexpr auto signed_limit = std::uint32_t(std::numeric_limits<std::int32_t>::max());
std::uint32_t read32(std::span<const std::uint8_t> in, std::size_t at)
{
    return std::uint32_t(in[at]) | (std::uint32_t(in[at + 1]) << 8) | (std::uint32_t(in[at + 2]) << 16) |
           (std::uint32_t(in[at + 3]) << 24);
}
void put32(std::vector<std::uint8_t> &out, std::size_t at, std::uint32_t n)
{
    for (int i = 0; i < 4; ++i)
        out[at + i] = std::uint8_t(n >> (8 * i));
}
// Game lump (0x23): i32 count, then {u32 id, u16 flags, u16 version, i32 offset, i32 length}. Exactly 1 entry: the
// engine reads count * 16 bytes into a 16-byte stack buffer. It uses only id, offset and length, never
// the version. The offset is absolute inside a .bsp and 20 in a .0023.bsp_lump file, which is also the form in memory.
constexpr std::size_t game_lump_header = 20;
bool game_lump_directory(std::span<const std::uint8_t> b, std::string &error)
{
    if (b.size() >= game_lump_header && read32(b, 0) == 1 && read32(b, 16) == b.size() - game_lump_header)
        return true;
    error = "Game lump must hold exactly 1 entry that covers the rest of the lump";
    return false;
}
bool static_prop_payload(std::span<const std::uint8_t> b)
{
    return b.size() >= game_lump_header && read32(b, 4) == 0x73707270;
}
StaticPropFormatPolicy static_prop_policy(ContainerProfilePolicy policy)
{
    return policy == ContainerProfilePolicy::source_analysis ? StaticPropFormatPolicy::source_render_subdivisions
                                                             : StaticPropFormatPolicy::opaque_authored;
}
// The engine loads header versions 44 to 47 and never checks the map revision.
constexpr std::uint32_t oldest_engine_version = 44, written_version = 47;
bool readable_header(const Container &image, std::string &error)
{
    if (image.version < oldest_engine_version || image.version > written_version || image.max_lump != 127)
    {
        error = "Require an S3 rBSP of version 44 to 47 with 128 lump descriptors";
        return false;
    }
    return true;
}
// Older versions use other record layouts (vertex strides below 47, level info below 46), so only 47 is written.
bool writable_header(const Container &image, std::string &error)
{
    if (image.version != written_version || image.max_lump != 127)
    {
        error = "Only S3 rBSP version 47 with 128 lump descriptors can be written";
        return false;
    }
    return true;
}
// The existing lump file of `id` beside the .bsp, in either case of the hex id.
std::optional<std::filesystem::path> external_lump_path(const std::filesystem::path &bsp, std::size_t id)
{
    for (const char *format : {".%04x.bsp_lump", ".%04X.bsp_lump"})
    {
        char suffix[32];
        std::snprintf(suffix, sizeof suffix, format, unsigned(id));
        auto file = bsp;
        file += suffix;
        std::error_code ec;
        if (std::filesystem::is_regular_file(file, ec))
            return file;
    }
    return std::nullopt;
}
// At most `limit` bytes: the engine never reads a lump past its header length.
std::vector<std::uint8_t> read_prefix(const std::filesystem::path &path, std::uint64_t limit)
{
    const auto size = std::min<std::uint64_t>(std::filesystem::file_size(path), limit);
    std::ifstream file(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!file || (size && !file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(size))))
        throw std::runtime_error("Cannot read map file " + path.filename().string());
    return bytes;
}
std::string lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return s;
}
}
std::string external_lump_suffix(std::size_t id)
{
    char suffix[32];
    std::snprintf(suffix, sizeof suffix, ".%04x.bsp_lump", unsigned(id));
    return suffix;
}
namespace
{
// `files` == nullptr: single-file .bsp. Otherwise the lumps `external` marks go to `files`; their descriptors keep
// the full length and offset 0.
bool encode_image(const Container &image, const std::array<bool, 128> &external, std::vector<ExternalLumpFile> *files,
                  std::vector<std::uint8_t> &out, std::string &error, ContainerProfilePolicy policy)
{
    try
    {
        error.clear();
        if (policy != ContainerProfilePolicy::authored && policy != ContainerProfilePolicy::source_analysis)
        {
            error = "Unknown container policy";
            return false;
        }
        if (!writable_header(image, error))
            return false;
        const auto maximum_size =
            policy == ContainerProfilePolicy::source_analysis ? source_analysis_maximum_size : authored_maximum_size;
        std::size_t total = header_size;
        for (std::size_t i = 0; i < 128; ++i)
        {
            const auto &lump = image.lumps[i];
            if (files && external[i])
            {
                if (lump.four_cc || lump.version > signed_limit || lump.bytes.size() > signed_limit)
                {
                    error = "Compressed, excessive or unsupported BSP lump descriptor";
                    return false;
                }
                continue;
            }
            if (lump.four_cc || lump.version > signed_limit || lump.bytes.size() > maximum_size - total)
            {
                error = "Compressed, excessive or unsupported BSP lump descriptor";
                return false;
            }
            total += lump.bytes.size();
            total = (total + 3) & ~std::size_t(3);
            if (total > maximum_size)
            {
                error = "BSP exceeds selected container byte budget";
                return false;
            }
        }
        const auto &game = image.lumps[0x23].bytes;
        if (!game.empty())
        {
            if (!game_lump_directory(game, error))
                return false;
            StaticPropDictionary dictionary;
            if (static_prop_payload(game) &&
                !validate_static_prop_dictionary(game, dictionary, error, static_prop_policy(policy)))
                return false;
        }
        std::vector<ExternalLumpFile> lump_files;
        // Header zero-filled, lumps appended once; only alignment padding is zeroed (no full-image memset).
        std::vector<std::uint8_t> bytes;
        bytes.reserve(total);
        bytes.resize(header_size);
        bytes[0] = 'r';
        bytes[1] = 'B';
        bytes[2] = 'S';
        bytes[3] = 'P';
        put32(bytes, 4, image.version);
        put32(bytes, 8, image.map_revision);
        put32(bytes, 12, image.max_lump);
        for (std::size_t i = 0; i < 128; ++i)
        {
            const auto &lump = image.lumps[i];
            const auto cursor = bytes.size();
            auto at = 16 + i * 16;
            const bool separate = files && external[i] && !lump.bytes.empty();
            put32(bytes, at, lump.bytes.empty() || separate ? 0 : std::uint32_t(cursor));
            put32(bytes, at + 4, std::uint32_t(lump.bytes.size()));
            put32(bytes, at + 8, lump.version);
            if (separate)
            {
                const bool drop_third_plane = i == 0x69 && external[0x62] && !image.lumps[0x62].bytes.empty();
                lump_files.push_back(
                    {i, drop_third_plane ? convert_realtime_lightmap(image.lumps[0x53].bytes, lump.bytes, false)
                                         : lump.bytes});
                if (i == 0x23)
                    put32(lump_files.back().bytes, 12, std::uint32_t(game_lump_header));
                continue;
            }
            bytes.insert(bytes.end(), lump.bytes.begin(), lump.bytes.end());
            if (i == 0x23 && !lump.bytes.empty())
                put32(bytes, cursor + 12, std::uint32_t(cursor + game_lump_header));
            bytes.resize((bytes.size() + 3) & ~std::size_t(3));
        }
        out = std::move(bytes);
        if (files)
            *files = std::move(lump_files);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
bool encode_container(const Container &image, std::vector<std::uint8_t> &out, std::string &error,
                      ContainerProfilePolicy policy)
{
    return encode_image(image, {}, nullptr, out, error, policy);
}
bool encode_split_container(const Container &image, SplitLoader loader, SplitContainer &out, std::string &error,
                            ContainerProfilePolicy policy)
{
    std::array<bool, 128> external{};
    for (std::size_t i = 0; i < 128; ++i)
        external[i] = loader == SplitLoader::sdk || engine_external_lump(i);
    SplitContainer next;
    if (!encode_image(image, external, &next.lumps, next.bsp, error, policy))
        return false;
    out = std::move(next);
    return true;
}
namespace
{
struct Descriptor
{
    std::uint32_t offset, length;
};
// Header, descriptor, bounds and overlap proof shared by parse_container and verify_container_readback.
// Fills the header fields and lump versions of `next` and the lump byte ranges; copies no lump bytes.
// The engine ignores the offset of an empty lump and of a lump with its own file (shipped maps keep stale ones).
bool scan_container(std::span<const std::uint8_t> bytes, const ExternalLumps *external, Container &next,
                    std::array<Descriptor, 128> &lumps, std::string &error, ContainerProfilePolicy policy)
{
    if (policy != ContainerProfilePolicy::authored && policy != ContainerProfilePolicy::source_analysis)
    {
        error = "Unknown container policy";
        return false;
    }
    error.clear();
    const auto maximum_size =
        policy == ContainerProfilePolicy::source_analysis ? source_analysis_maximum_size : authored_maximum_size;
    if (bytes.size() < header_size || bytes.size() > maximum_size || bytes[0] != 'r' || bytes[1] != 'B' ||
        bytes[2] != 'S' || bytes[3] != 'P')
    {
        error = "Invalid or excessive internal rBSP container";
        return false;
    }
    next.version = read32(bytes, 4);
    next.map_revision = read32(bytes, 8);
    next.max_lump = read32(bytes, 12);
    if (!readable_header(next, error))
        return false;
    struct Range
    {
        std::uint32_t begin, end;
    };
    std::vector<Range> ranges;
    ranges.reserve(128);
    for (std::size_t i = 0; i < 128; ++i)
    {
        auto at = 16 + i * 16;
        auto offset = read32(bytes, at), length = read32(bytes, at + 4), version = read32(bytes, at + 8),
             four = read32(bytes, at + 12);
        // Split map without the file of a lump the engine never loads: nothing to read.
        if (external && !(*external)[i] && offset < header_size && engine_unloaded_lump(i))
            length = 0;
        const bool internal = length && !(external && (*external)[i]);
        if (length > signed_limit || version > signed_limit || four ||
            (internal && (offset > signed_limit || offset % 4)))
        {
            error = "Unsupported, negative, compressed or unaligned BSP descriptor";
            return false;
        }
        if (internal && (offset < header_size || offset > bytes.size() || length > bytes.size() - offset))
        {
            error = "BSP lump data is not inside the .bsp and its lump file (*" + external_lump_suffix(i) +
                    ") was not supplied";
            return false;
        }
        if (internal)
            ranges.push_back({offset, offset + length});
        next.lumps[i].version = version;
        lumps[i] = {offset, length};
    }
    std::sort(ranges.begin(), ranges.end(), [](auto a, auto b) { return a.begin < b.begin; });
    for (std::size_t i = 1; i < ranges.size(); ++i)
        if (ranges[i - 1].end > ranges[i].begin)
        {
            error = "Overlapping internal BSP lumps";
            return false;
        }
    return true;
}
std::span<const std::uint8_t> lump_span(std::span<const std::uint8_t> bytes, const Descriptor &d)
{
    return d.length ? bytes.subspan(d.offset, d.length) : std::span<const std::uint8_t>{};
}
}
namespace
{
bool parse_image(std::span<const std::uint8_t> bytes, ExternalLumps *external, Container &out, std::string &error,
                 ContainerProfilePolicy policy)
{
    try
    {
        Container next;
        std::array<Descriptor, 128> lumps;
        if (!scan_container(bytes, external, next, lumps, error, policy))
            return false;
        const auto separate = [&](std::size_t i) { return external && lumps[i].length && (*external)[i]; };
        // Lump 0x69 lacks its third planes while lump 0x62 is external (used by the engine at version 47 only).
        const bool lacks_third_plane = next.version == written_version && separate(0x62) && lumps[0x69].length;
        for (std::size_t i = 0; i < 128; ++i)
            if (separate(i))
            {
                auto &file = *(*external)[i];
                // 0x69 is sized below, once the page headers of lump 0x53 are known.
                if (!(i == 0x69 && lacks_third_plane))
                {
                    if (file.size() < lumps[i].length)
                    {
                        error = "Lump file *" + external_lump_suffix(i) + " is shorter than the length in the .bsp";
                        return false;
                    }
                    file.resize(lumps[i].length);
                }
                next.lumps[i].bytes = std::move(file);
            }
            else if (lumps[i].length)
            {
                const auto source = lump_span(bytes, lumps[i]);
                next.lumps[i].bytes.assign(source.begin(), source.end());
            }
        if (lacks_third_plane)
        {
            auto &data = next.lumps[0x69].bytes;
            const auto size = realtime_lightmap_bytes(next.lumps[0x53].bytes);
            if (lumps[0x69].length != size.full || data.size() < size.without_third_plane)
            {
                error = "Realtime lightmap lump 0x69 does not match the lightmap pages of lump 0x53";
                return false;
            }
            data.resize(size.without_third_plane);
            data = convert_realtime_lightmap(next.lumps[0x53].bytes, data, true);
        }
        if (auto &game = next.lumps[0x23].bytes; !game.empty())
        {
            if (!game_lump_directory(game, error))
                return false;
            const std::size_t outer = separate(0x23) ? 0 : lumps[0x23].offset;
            if (read32(game, 12) != outer + game_lump_header)
            {
                error = "Game lump payload offset is invalid";
                return false;
            }
            put32(game, 12, std::uint32_t(game_lump_header));
            StaticPropDictionary dictionary;
            if (static_prop_payload(game) &&
                !validate_static_prop_dictionary(next.lumps[0x23].bytes, dictionary, error,
                                                 static_prop_policy(policy)))
                return false;
        }
        out = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
bool parse_container(std::span<const std::uint8_t> bytes, Container &out, std::string &error,
                     ContainerProfilePolicy policy)
{
    return parse_image(bytes, nullptr, out, error, policy);
}
bool parse_split_container(std::span<const std::uint8_t> bsp, ExternalLumps external, Container &out,
                           std::string &error, ContainerProfilePolicy policy)
{
    return parse_image(bsp, &external, out, error, policy);
}
bool read_container(const std::filesystem::path &bsp, Container &out, std::string &error,
                    ContainerProfilePolicy policy)
{
    try
    {
        const auto bytes = read_prefix(bsp, std::numeric_limits<std::uint64_t>::max());
        ExternalLumps external;
        if (bytes.size() >= header_size)
            for (std::size_t i = 0; i < 128; ++i)
                if (const auto length = read32(bytes, 16 + i * 16 + 4))
                    if (const auto file = external_lump_path(bsp, i))
                        external[i] = read_prefix(*file, length);
        return parse_split_container(bytes, std::move(external), out, error, policy);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool verify_container_readback(std::span<const std::uint8_t> bytes, const Container &image, std::string &error,
                               ContainerProfilePolicy policy)
{
    // Same proofs and error order as parse_container followed by a full per-lump byte/version comparison against
    // `image`, but the lumps are compared in place instead of being copied into a second container.
    try
    {
        Container header;
        std::array<Descriptor, 128> lumps;
        if (!scan_container(bytes, nullptr, header, lumps, error, policy))
            return false;
        const auto props = lump_span(bytes, lumps[0x23]);
        bool props_match = props.size() == image.lumps[0x23].bytes.size() &&
                           std::equal(props.begin(), props.end(), image.lumps[0x23].bytes.begin());
        if (!props.empty())
        {
            if (!game_lump_directory(props, error))
                return false;
            if (read32(props, 12) != lumps[0x23].offset + game_lump_header)
            {
                error = "Game lump payload offset is invalid";
                return false;
            }
            // The stored payload differs from the in-memory lump only by its absolute offset field (12..15), which
            // parse_container rewrites to the relative value 20.
            const auto &mine = image.lumps[0x23].bytes;
            props_match = props.size() == mine.size() && read32(mine, 12) == 20 &&
                          std::equal(props.begin(), props.begin() + 12, mine.begin()) &&
                          std::equal(props.begin() + 16, props.end(), mine.begin() + 16);
            StaticPropDictionary dictionary;
            if (!static_prop_payload(props))
            {
                // Another game lump id: the byte comparison above is the whole check.
            }
            else if (props_match)
            {
                if (!validate_static_prop_dictionary(mine, dictionary, error, static_prop_policy(policy)))
                    return false;
            }
            else
            {
                std::vector<std::uint8_t> relative(props.begin(), props.end());
                put32(relative, 12, 20);
                if (!validate_static_prop_dictionary(relative, dictionary, error, static_prop_policy(policy)))
                    return false;
            }
        }
        bool same = props_match && header.version == image.version && header.map_revision == image.map_revision &&
                    header.max_lump == image.max_lump;
        for (std::size_t i = 0; same && i < 128; ++i)
        {
            const auto stored = lump_span(bytes, lumps[i]);
            same = header.lumps[i].version == image.lumps[i].version &&
                   (i == 0x23 || (stored.size() == image.lumps[i].bytes.size() &&
                                  std::equal(stored.begin(), stored.end(), image.lumps[i].bytes.begin())));
        }
        if (!same)
        {
            error = "Candidate container readback mismatch";
            return false;
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
struct StagedFile
{
    std::filesystem::path temporary;
    bool owned = false;
    StagedFile() = default;
    StagedFile(const StagedFile &) = delete;
    StagedFile &operator=(const StagedFile &) = delete;
    ~StagedFile()
    {
        if (owned && !temporary.empty())
        {
            std::error_code ec;
            std::filesystem::remove(temporary, ec);
        }
    }
};
void stage_file(const std::filesystem::path &path, std::span<const std::uint8_t> bytes, StagedFile &staged)
{
    if (path.empty() || path.filename().empty())
        throw std::runtime_error("Missing BSP output filename");
    auto parent = path.parent_path();
    if (parent.empty())
        parent = ".";
    if (!std::filesystem::is_directory(parent))
        throw std::runtime_error("BSP output directory does not exist");
    static std::atomic<std::uint64_t> serial{};
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    while (file == INVALID_HANDLE_VALUE)
    {
        staged.temporary =
            parent / (path.filename().wstring() + L".resource-bsp-" + std::to_wstring(GetCurrentProcessId()) +
                      L"-" + std::to_wstring(stamp) + L"-" + std::to_wstring(++serial) + L".tmp");
        file =
            CreateFileW(staged.temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
            throw std::system_error(int(GetLastError()), std::system_category(), "Create BSP staging file");
    }
    if (file == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot reserve BSP staging file");
    staged.owned = true;
    struct Handle
    {
        HANDLE h;
        ~Handle()
        {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
    } handle{file};
    std::size_t written = 0;
    while (written < bytes.size())
    {
        DWORD count = 0;
        DWORD wanted = DWORD(std::min<std::size_t>(bytes.size() - written, 16 * 1024 * 1024));
        if (!WriteFile(file, bytes.data() + written, wanted, &count, nullptr) || count != wanted)
            throw std::system_error(int(GetLastError()), std::system_category(), "Write BSP staging file");
        written += count;
    }
    if (!FlushFileBuffers(file))
        throw std::system_error(int(GetLastError()), std::system_category(), "Flush BSP staging file");
    if (!CloseHandle(file))
    {
        throw std::system_error(int(GetLastError()), std::system_category(), "Close BSP staging file");
    }
    handle.h = INVALID_HANDLE_VALUE;
#else
    int file = -1;
    while (file < 0)
    {
        staged.temporary = parent / (path.filename().string() + ".resource-bsp-" + std::to_string(getpid()) + "-" +
                              std::to_string(stamp) + "-" + std::to_string(++serial) + ".tmp");
        file = ::open(staged.temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (file < 0 && errno != EEXIST)
            throw std::system_error(errno, std::generic_category(), "Create BSP staging file");
    }
    if (file < 0)
        throw std::runtime_error("Cannot reserve BSP staging file");
    staged.owned = true;
    struct Handle
    {
        int fd;
        ~Handle()
        {
            if (fd >= 0)
                ::close(fd);
        }
    } handle{file};
    std::size_t written = 0;
    while (written < bytes.size())
    {
        auto n = ::write(file, bytes.data() + written, bytes.size() - written);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw std::system_error(errno, std::generic_category(), "Write BSP staging file");
        written += std::size_t(n);
    }
    if (::fsync(file))
        throw std::system_error(errno, std::generic_category(), "Flush BSP staging file");
    if (::close(file))
    {
        handle.fd = -1;
        throw std::system_error(errno, std::generic_category(), "Close BSP staging file");
    }
    handle.fd = -1;
#endif
}
void commit_file(const std::filesystem::path &path, StagedFile &staged)
{
#ifdef _WIN32
    if (!MoveFileExW(staged.temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::system_error(int(GetLastError()), std::system_category(), "Commit BSP file");
#else
    if (::rename(staged.temporary.c_str(), path.c_str()))
        throw std::system_error(errno, std::generic_category(), "Commit BSP file");
#endif
    staged.temporary.clear();
}
}
bool write_container_atomic(const std::filesystem::path &path, const Container &image, std::string &error)
{
    std::vector<std::uint8_t> bytes;
    if (!encode_container(image, bytes, error))
        return false;
    try
    {
        StagedFile staged;
        stage_file(path, bytes, staged);
        commit_file(path, staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool write_split_container_atomic(const std::filesystem::path &path, const Container &image, SplitLoader loader,
                                  std::string &error, ContainerProfilePolicy policy)
{
    SplitContainer split;
    if (!encode_split_container(image, loader, split, error, policy))
        return false;
    try
    {
        std::array<bool, 128> external{};
        for (const auto &lump : split.lumps)
            external[lump.id] = true;
        // The SDK loader prefers a lump file over the .bsp for every id, so a leftover file would replace the data
        // written here.
        for (std::size_t i = 0; i < 128; ++i)
            if (!external[i] && !image.lumps[i].bytes.empty())
                if (const auto leftover = external_lump_path(path, i))
                    throw std::runtime_error("An older lump file would replace data of this map: " +
                                             leftover->filename().string() + ". Remove it and write the map again.");
        std::deque<StagedFile> staged;
        std::vector<std::filesystem::path> targets;
        for (const auto &lump : split.lumps)
        {
            targets.push_back(path);
            targets.back() += external_lump_suffix(lump.id);
            stage_file(targets.back(), lump.bytes, staged.emplace_back());
        }
        targets.push_back(path);
        stage_file(path, split.bsp, staged.emplace_back());
        for (std::size_t i = 0; i < targets.size(); ++i)
            commit_file(targets[i], staged[i]);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool emit_entities(const Document &document, Container &image, std::vector<EntitySidecar> &sidecars, std::string &error,
                   std::uint32_t model_count, bool allow_ai_graph_nodes, bool allow_source_environment_query_models,
                   std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    try
    {
        error.clear();
        if (!entity_io::partition_profile().loaded)
        {
            error = "Entity partition profile (foundation/profiles/rebuild/entity-partitions.json) is missing or invalid";
            return false;
        }
        // model_count is the num_models value of every .ent header: lump 0x7B +0x20, the leading model rows with
        // collision data in the lumps. The world is always 1 of them.
        if (document.entities.empty() || model_count == 0)
        {
            error = "Entity emitter needs the world model and at least one entity";
            return false;
        }
        // Lenient mode: the build already reported zipline findings when it prepared the runtime paths, so they
        // are not repeated here; strict callers keep the refusal.
        std::vector<std::pair<ObjectId, std::string>> zipline_findings;
        if (!validate_runtime_ziplines(document, error, warnings ? &zipline_findings : nullptr))
            return false;
        std::array<std::string, 6> groups;
        std::size_t total = 0;
        // Lenient mode (warnings given): an entity the game cannot load is left out of the entity text with a
        // warning naming it, so one unsupported object never blocks the map. Returns true when skipped.
        std::vector<std::pair<ObjectId, std::string>> skipped;
        auto skip = [&](const Entity &entity, std::string text) {
            if (!warnings)
                return false;
            skipped.emplace_back(entity.id, std::move(text));
            error.clear();
            return true;
        };
        const auto tweak_indices = worldlights::tweak_indices(document);
        for (std::size_t i = 0; i < document.entities.size(); ++i)
        {
            const auto &entity = document.entities[i];
            auto name = lower(entity.property("classname"));
            // The world entity must lead the main lump (the engine spawns entity 0 as the world).
            if (i == 0 && name != "worldspawn")
            {
                error = "First and only world entity must be worldspawn";
                return false;
            }
            if (i > 0 && name == "worldspawn")
            {
                if (skip(entity, "A second world object (worldspawn) was not written; only the first is used. Fix: "
                                 "delete the second one."))
                    continue;
                error = "First and only world entity must be worldspawn";
                return false;
            }
            // ReBuild navigation markers shape the NavMesh, never the runtime entity stream.
            if (entity_io::partition_profile().compile_only(name))
                continue;
            const bool point = ai_graph_point_profile(name) != nullptr;
            const bool recovered = point && entity.property("_resource_import_sha256").size() == 64;
            if (!recovered && !bsp::has_trigger_planes(entity) && (point || ai_graph_checksummed_class(name)))
            {
                if (!point && name != ai_graph_schema.indoor_volume)
                {
                    if (skip(entity, "This AI graph object (" + std::string(name) +
                                         ") has no game AI graph form, so it was not written."))
                        continue;
                    error = "Unsupported AI graph entity: " + std::string(name);
                    return false;
                }
                // Without a baked graph the node would not match the map's AI graph checksum.
                if (!allow_ai_graph_nodes)
                {
                    if (skip(entity, "This AI node (" + std::string(name) +
                                         ") was not written because AI graph baking is off. Fix: turn on AI graph "
                                         "baking and Large NavMesh in the build settings."))
                        continue;
                    error = "Enable AI graph baking and Large NavMesh for " + std::string(name);
                    return false;
                }
            }
            const auto model = entity.property("model");
            if (i > 0 && !model.empty() && model.front() == '*')
            {
                if (allow_source_environment_query_models && name == "light_environment_volume")
                {
                    std::uint32_t slot{};
                    const auto first = model.data() + 1, last = model.data() + model.size();
                    const auto result = std::from_chars(first, last, slot);
                    if (result.ec != std::errc{} || result.ptr != last || slot == 0 ||
                        slot >= image.lumps[0x0e].bytes.size() / 64)
                    {
                        if (skip(entity, "This environment volume points at a shape the map does not have, so it "
                                         "was not written. Fix: rebuild or delete it."))
                            continue;
                        error = "Source environment query model is outside the emitted model table";
                        return false;
                    }
                }
                else if (std::uint32_t row{}; !entity.property("*coll0").empty() ||
                                              std::from_chars(model.data() + 1, model.data() + model.size(), row).ptr !=
                                                  model.data() + model.size() ||
                                              !row || row >= leading_model_rows(image.lumps[0x0e].bytes))
                {
                    // Not a brush model with meshes and collision of its own, so the entity must carry collision.
                    std::uint32_t slot;
                    if (!validate_trigger_entity(entity, image.lumps[0x0e].bytes.size() / 64, slot, error))
                    {
                        // A model reference outside the emitted model table would make the engine read past it.
                        if (skip(entity, "This object points at a shape the map does not have (" + error +
                                             "), so it was not written. Fix: rebuild or delete it."))
                            continue;
                        return false;
                    }
                }
            }
            if ((i > 0 && !entity.brushes.empty()) || name == "prop_static" || name == "func_occluder" ||
                name == "misc_model" || name == "envmap_volume")
            {
                // These classes are not runtime point entities; written as text the engine would spawn a
                // model-less entity. Their dedicated emitters (static props, triggers) own them.
                if (skip(entity, "This " + std::string(name.empty() ? "object" : name) +
                                     " is not a game entity on its own and has no emitter here, so it was not "
                                     "written to the entity list."))
                    continue;
                error = "Entity requires unsupported submodel, static-prop, compiler-only or cubemap emission: " +
                        std::string(name) +
                        (entity.property("targetname").empty() ? std::string()
                                                               : " " + std::string(entity.property("targetname")));
                return false;
            }
            // The game looks up a script-tweakable light in lump 0x55 by this index, and uses 0 when it is missing.
            // Without a world light there is no entry, so the entity must not ask for one.
            std::optional<Entity> tweak;
            if (worldlights::script_tweakable(entity))
            {
                tweak = entity;
                if (tweak_indices[i])
                    tweak->set_property("tweak_light_index", std::to_string(*tweak_indices[i]));
                else
                    tweak->set_property("script_tweakable", "0");
            }
            const Entity &written = tweak ? *tweak : entity;
            std::optional<Entity> spawner;
            if (entity_output::authored_spawner(written))
            {
                if (written.property("spawnclass").empty())
                {
                    if (skip(entity, "This spawner has no class to spawn, so it was not written. Fix: enter the class "
                                     "to spawn."))
                        continue;
                    error = "Spawner has no class to spawn";
                    return false;
                }
                spawner = entity_output::native_spawner(written);
            }
            if (!entity_output::append(spawner ? *spawner : written, spawner ? spawner->property("classname") : name,
                                       entity_io::partition(name), groups, total, error,
                                       warnings ? &skipped : nullptr))
                return false;
        }
        auto entities = std::vector<std::uint8_t>(groups[5].begin(), groups[5].end());
        entities.push_back(0);
        std::string partitions = "01*";
        std::vector<EntitySidecar> companions;
        const auto &names = entity_output::names;
        for (auto i : entity_io::emission_order(document.entities.front().property(entity_io::order_key), names))
            if (!groups[i].empty())
            {
                partitions += ' ';
                partitions += names[i];
                auto text = entity_partition_header_line(model_count) + groups[i];
                std::vector<std::uint8_t> data(text.begin(), text.end());
                data.push_back(0);
                companions.push_back({std::string("_") + std::string(names[i]) + ".ent", std::move(data)});
            }
        // Lump 0 is always a text block here. More blocks than the game holds are reported in the import side's
        // words; the candidate checks (validate_trigger_sidecars) refuse such a map.
        if (warnings)
            if (auto warning = entity_io::text_block_warning(companions.size(), true))
                skipped.emplace_back(document.entities.front().id, std::move(*warning));
        auto partition_bytes = std::vector<std::uint8_t>(partitions.begin(), partitions.end());
        partition_bytes.push_back(0);
        image.lumps[0] = {std::move(entities), 0, 0};
        image.lumps[0x18] = {std::move(partition_bytes), 0, 0};
        sidecars = std::move(companions);
        // Published only on success, like the lumps, so a failed call leaves the caller's list unchanged.
        if (warnings)
            warnings->insert(warnings->end(), std::make_move_iterator(skipped.begin()),
                             std::make_move_iterator(skipped.end()));
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
std::vector<std::string> readiness(const Container &image)
{
    std::vector<std::string> result;
    std::string error;
    if (!writable_header(image, error))
        result.push_back(error);
    // Requirements of the admitted authored, rendered, collidable one-world
    // candidate. These are compiler-profile requirements, not universal facts
    // about every possible engine BSP. Optional portals/lights may remain empty.
    const std::pair<std::size_t, const char *> required[] = {{0, "entities"},
                                                             {2, "texture data"},
                                                             {3, "vertices"},
                                                             {0x0E, "world model"},
                                                             {0x0F, "surface names"},
                                                             {0x10, "contents masks"},
                                                             {0x11, "surface properties"},
                                                             {0x12, "collision BVH nodes"},
                                                             {0x13, "collision leaf data"},
                                                             {0x18, "entity partitions"},
                                                             {0x23, "explicit static-prop dictionary"},
                                                             {0x6B, "cells"},
                                                             {0x77, "cell AABB nodes"},
                                                             {0x7B, "level info"}};
    for (auto [index, name] : required)
        if (image.lumps[index].bytes.empty())
            result.push_back(std::string("Missing authored-world lump: ") + name);
    // Tool surfaces have collision and no render mesh, so a world can have none.
    // The render lumps are one set: any of them present requires all of them.
    const std::pair<std::size_t, const char *> render[] = {
        {0x1E, "vertex normals"}, {0x4F, "mesh indices"},  {0x50, "meshes"},
        {0x51, "mesh bounds"},    {0x52, "material sorts"}};
    // Object references cover meshes and props, so either kind of object needs them.
    const std::pair<std::size_t, const char *> objects[] = {{0x78, "object references"},
                                                            {0x79, "object reference bounds"}};
    const auto require_together = [&](const auto &set, bool needed)
    {
        for (auto [index, name] : set)
            needed = needed || !image.lumps[index].bytes.empty();
        if (needed)
            for (auto [index, name] : set)
                if (image.lumps[index].bytes.empty())
                    result.push_back(std::string("Missing authored-world lump: ") + name);
    };
    require_together(render, false);
    require_together(objects, !image.lumps[0x50].bytes.empty());
    // The flags word at mesh +0x18 selects the vertex lump a mesh draws from.
    const char *const vertex_names[] = {"unlit vertices", "lit flat vertices", "lit bump vertices",
                                        "unlit tangent vertices"};
    const auto &meshes = image.lumps[0x50].bytes;
    bool selected[std::size(vertex_names)]{};
    for (std::size_t at = 0; at + 28 <= meshes.size(); at += 28)
        selected[bsp::vertex_profile47(std::uint32_t(meshes[at + 0x18]) | std::uint32_t(meshes[at + 0x19]) << 8).index] = true;
    for (unsigned index = 0; index < std::size(vertex_names); ++index)
        if (selected[index] && image.lumps[0x47 + index].bytes.empty())
            result.push_back(std::string("Missing authored-world lump: ") + vertex_names[index]);
    // Lumps that become mandatory through data in other lumps, as the engine follows the references.
    const auto &environments = image.lumps[0x05].bytes, &totals = image.lumps[0x26].bytes,
               &nodes = image.lumps[0x63].bytes, &references = image.lumps[0x64].bytes;
    // Lump 0x05 owns the node range of each shadow tree; the engine reads the root node of every environment, the
    // 0x26 total of inner nodes and the 0x64 rows of nodes that own references.
    if (environments.empty() && !(nodes.empty() && references.empty() && totals.empty()))
        result.push_back("Missing lump required by the shadow tree: shadow environments (0x05)");
    if (!environments.empty() && nodes.empty())
        result.push_back("Missing lump required by the shadow environments: shadow tree nodes (0x63)");
    bool inner = false, owns = false;
    for (std::size_t at = 0; at + 32 <= nodes.size(); at += 32)
    {
        inner = inner || nodes[at + 0x0c] != 0;
        owns = owns || nodes[at + 0x1c] != 0;
    }
    if (inner && totals.empty())
        result.push_back("Missing lump required by the shadow tree: shadow reference totals (0x26)");
    if (owns && references.empty())
        result.push_back("Missing lump required by the shadow tree: shadow object references (0x64)");
    // Cell +6 is the row of the cell's water in lump 0x24, -1 for none.
    const auto &cells = image.lumps[0x6B].bytes;
    bool water = false;
    for (std::size_t at = 0; at + 8 <= cells.size(); at += 8)
        water = water || !(cells[at + 7] & 0x80);
    if (water && image.lumps[0x24].bytes.empty())
        result.push_back("Missing lump required by the water cells: leaf water data (0x24)");
    for (std::size_t i = 0; i < 128; ++i)
        if (image.lumps[i].four_cc)
            result.push_back("Unsupported compressed descriptor " + std::to_string(i));
    for (auto i : {0u, 0x18u})
        if (!image.lumps[i].bytes.empty() && image.lumps[i].bytes.back() != 0)
            result.push_back("Entity text lacks NUL terminator at lump " + std::to_string(i));
    return result;
}
}
