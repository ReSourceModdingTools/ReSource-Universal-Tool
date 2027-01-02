#include "foundation/load_progress.hpp"
#include "foundation/core.hpp"
#include "foundation/map_vpk_source.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <system_error>
#include <fstream>
#include <share.h>
#include <iomanip>
#include <limits>
#include <sstream>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

namespace rsr
{
// Little-endian host: fixed-width fields load with one unaligned copy instead of per-byte shifts.
static_assert(std::endian::native == std::endian::little);
void View::out_of_range(std::uint64_t at)
{
    throw Error("Truncated or out-of-range binary region at " + std::to_string(at));
}
std::string View::cstring(std::uint64_t at, std::size_t maximum) const
{
    require(at, 1);
    const auto *begin = bytes.data() + at;
    const auto limit = static_cast<std::size_t>(std::min<std::uint64_t>(maximum, size() - at));
    if (const auto *end = static_cast<const std::uint8_t *>(std::memchr(begin, 0, limit)))
        return std::string(reinterpret_cast<const char *>(begin), static_cast<std::size_t>(end - begin));
    throw Error("Unterminated or oversized binary string at " + std::to_string(at));
}
namespace
{
// Tells the job log about a file that was read or data that was hashed. Without a job it costs 1 look at a flag.
struct Watched
{
    const FileWatch tell = file_watch.load(std::memory_order_relaxed);
    const std::chrono::steady_clock::time_point began =
        tell ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    void done(FileUse use, const fs::path &path, std::uint64_t size, std::uint64_t bytes, std::string_view digest,
              const std::source_location &where) const
    {
        if (tell)
            tell(use, path, size, bytes, std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(),
                 digest, where);
    }
};
}
Bytes read_range(const fs::path &path, std::uint64_t offset, std::uint64_t count, const std::source_location &where)
{
    const Watched watched;
    // The C stream a file stream sits on, opened and placed at its end the way the file stream this function used
    // before did it, so a failure names the same reason. That file stream asked the system for 4 KiB at a time
    // whatever the size of the read; read directly, the C stream fetches a whole chunk with one call.
    struct Input
    {
        std::FILE *file = nullptr;
        ~Input()
        {
            if (file)
                std::fclose(file);
        }
    } stream;
    errno = 0;
    stream.file = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
    if (stream.file && std::fseek(stream.file, 0, SEEK_END) != 0)
    {
        std::fclose(stream.file);
        stream.file = nullptr;
    }
    if (!stream.file)
    { // name the operating-system reason (access denied, sharing violation, missing) so the failure is actionable
        const int code = errno;
        throw Error("Cannot open input: " + path_text(path) +
                    (code ? " (" + std::generic_category().message(code) + ")" : std::string()));
    }
    const auto end = _ftelli64(stream.file);
    if (end < 0 || offset > static_cast<std::uint64_t>(end) || count > static_cast<std::uint64_t>(end) - offset)
        throw Error("Requested input range exceeds file: " + path_text(path));
    if (count > std::numeric_limits<std::size_t>::max() ||
        offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
        throw Error("Input range exceeds host addressing capacity");
    const bool whole_package = offset == 0 && count == static_cast<std::uint64_t>(end) && path == package_load_path;
    if (whole_package)
        report_load_progress(LoadStage::reading, 0, count);
    Bytes output(static_cast<std::size_t>(count));
    const bool placed = _fseeki64(stream.file, static_cast<std::streamoff>(offset), SEEK_SET) == 0;
    for (std::size_t done = 0; done < output.size();)
    {
        auto chunk = std::min<std::size_t>(output.size() - done, 8 * 1024 * 1024);
        if (!placed || std::fread(output.data() + done, 1, chunk, stream.file) != chunk)
            throw Error("Input changed or could not be read: " + path_text(path));
        done += chunk;
        if (whole_package)
            report_load_progress(LoadStage::reading, done, output.size());
    }
    watched.done(FileUse::read, path, std::uint64_t(end), count, {}, where);
    return output;
}
Bytes read_file(const fs::path &path, const std::source_location &where)
{
    return read_range(path, 0, fs::file_size(path), where);
}
StoragePtr make_storage(Bytes bytes)
{
    // Allocated non-const (exposed only as const) so test-only fixture_bytes may edit it in place.
    return std::make_shared<const ByteStorage>(std::shared_ptr<const Bytes>(std::make_shared<Bytes>(std::move(bytes))));
}
// A read-only (not copy-on-write) view charges no commit; pages fault in from the file on demand.
// An active view also blocks writers/truncation, keeping the bytes immutable for worker threads.
StoragePtr map_file_storage(const fs::path &path)
{
    if (const char *env = std::getenv("RESOURCE_RPAK_MMAP"); env && std::string_view(env) == "0")
        return nullptr;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return nullptr;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 128 || std::uint64_t(size.QuadPart) > SIZE_MAX)
    {
        CloseHandle(file);
        return nullptr;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (!mapping)
        return nullptr;
    const void *base = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!base)
        return nullptr;
    // Deleter unmaps with the last owner (also if the control block allocation throws).
    std::shared_ptr<const void> owner(base, [](const void *view) { UnmapViewOfFile(view); });
    return std::make_shared<const ByteStorage>(static_cast<const std::uint8_t *>(base),
                                               static_cast<std::size_t>(size.QuadPart), std::move(owner));
}
std::string hex64(std::uint64_t value)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i, value >>= 4)
        text[static_cast<std::size_t>(i)] = digits[value & 15];
    return text;
}
std::string lower(std::string value)
{
    for (char &c : value)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return value;
}
std::uint64_t available_physical_memory()
{
    MEMORYSTATUSEX memory{sizeof(memory)};
    if (!GlobalMemoryStatusEx(&memory))
        throw Error("Cannot query available physical memory");
    // An allocation fails when either ends. What a program reserved and did not touch yet counts only against the second.
    return std::min(memory.ullAvailPhys, memory.ullAvailPageFile);
}
std::string material_asset_key(std::string_view name)
{
    std::string value = lower(std::string(name));
    std::replace(value.begin(), value.end(), '\\', '/');
    while (value.starts_with("./"))
        value.erase(0, 2);
    for (std::string_view root : {"materials/", "material/"})
        if (value.starts_with(root))
        {
            value.erase(0, root.size());
            break;
        }
    for (std::string_view extension : {".vmt", ".rson", ".rpak"})
        if (value.ends_with(extension))
        {
            value.resize(value.size() - extension.size());
            break;
        }
    return value;
}
std::string json_string(std::string_view value)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() + 2);
    out += '"';
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        auto c = static_cast<unsigned char>(value[i]);
        if (c >= 128)
        {
            unsigned length = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
            bool valid = length && length <= value.size() - i;
            for (unsigned n = 1; valid && n < length; ++n)
                valid = (static_cast<unsigned char>(value[i + n]) & 0xc0) == 0x80;
            if (valid)
            {
                auto first = static_cast<unsigned char>(value[i + 1]);
                valid = !(c == 0xe0 && first < 0xa0) && !(c == 0xed && first >= 0xa0) && !(c == 0xf0 && first < 0x90) &&
                        !(c == 0xf4 && first >= 0x90);
            }
            if (valid)
            {
                out.append(value.substr(i, length));
                i += length - 1;
                continue;
            }
        }
        if (c == '"' || c == '\\')
        {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        }
        else if (c < 32 || c >= 127)
        {
            // Binary-origin names may contain non-UTF8 bytes; preserve each byte
            // unambiguously as a JSON escape rather than emitting malformed JSON.
            out += "\\u00";
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
        else
            out.push_back(static_cast<char>(c));
    }
    return out + '"';
}
std::string crc32_hex(std::span<const std::uint8_t> bytes)
{
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t n = 0; n < 256; ++n)
        {
            auto x = n;
            for (unsigned bit = 0; bit < 8; ++bit)
                x = (x >> 1) ^ (0xedb88320u & (0u - (x & 1u)));
            values[n] = x;
        }
        return values;
    }();
    std::uint32_t state = 0xffffffffu;
    for (auto value : bytes)
        state = table[(state ^ value) & 255] ^ (state >> 8);
    return hex64(state ^ 0xffffffffu).substr(8);
}
std::string ByteStorage::sha256() const
{
    std::lock_guard lock(hash_mutex_);
    if (fixture_)
        return sha256_hex(span());
    if (hash_.empty())
        hash_ = sha256_hex(span());
    return hash_;
}
std::string sha256_hex(std::span<const std::uint8_t> bytes, const std::source_location &where)
{
    return sha256_stream([&](const Sha256Sink &sink) { sink(bytes); }, where);
}
namespace
{
// Opening a CNG provider costs far more than hashing a small input, and threads may share its handle: it is opened
// once and kept for the process. A failed open is not kept, so the next call tries again.
BCRYPT_ALG_HANDLE sha256_provider()
{
    static std::atomic<BCRYPT_ALG_HANDLE> shared{nullptr};
    if (const auto known = shared.load())
        return known;
    BCRYPT_ALG_HANDLE opened = nullptr;
    if (BCryptOpenAlgorithmProvider(&opened, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw Error("Windows SHA256 provider unavailable");
    BCRYPT_ALG_HANDLE first = nullptr;
    if (shared.compare_exchange_strong(first, opened))
        return opened;
    BCryptCloseAlgorithmProvider(opened, 0); // another thread opened it first
    return first;
}
}
std::string sha256_stream(const std::function<void(const Sha256Sink &)> &produce, const std::source_location &where)
{
    const Watched watched;
    std::uint64_t hashed = 0;
    const BCRYPT_ALG_HANDLE algorithm = sha256_provider();
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<unsigned char, 32> digest{};
    try
    {
        if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0)
            throw Error("Windows SHA256 initialization failed");
        produce([&](std::span<const std::uint8_t> bytes) {
            hashed += bytes.size();
            for (std::size_t done = 0; done < bytes.size();)
            {
                auto count = static_cast<ULONG>(std::min<std::size_t>(bytes.size() - done, 1024 * 1024));
                if (BCryptHashData(hash, const_cast<PUCHAR>(bytes.data() + done), count, 0) < 0)
                    throw Error("Windows SHA256 update failed");
                done += count;
            }
        });
        if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0)
            throw Error("Windows SHA256 finish failed");
    }
    catch (...)
    {
        if (hash)
            BCryptDestroyHash(hash);
        throw;
    }
    BCryptDestroyHash(hash);
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto byte : digest)
    {
        result.push_back(hex[byte >> 4]);
        result.push_back(hex[byte & 15]);
    }
    watched.done(FileUse::hash, {}, hashed, hashed, result, where);
    return result;
}
fs::path path_utf8(std::string_view name)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t *>(name.data()), name.size()));
}
std::string path_text(const fs::path &path, bool generic)
{
    const auto text = generic ? path.generic_u8string() : path.u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}
std::string free_folder(const fs::path &folder)
{
    std::error_code ec;
    auto free = folder;
    for (int n = 2; fs::exists(free, ec); ++n)
    {
        free = folder;
        free += "_" + std::to_string(n);
    }
    return path_text(free, false);
}
bool game_root(const fs::path &folder)
{
    std::error_code ec;
    if (!fs::is_directory(folder / L"paks" / L"Win64", ec))
        return false;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (lower(path_text(it->path().extension())) == ".exe")
            return true;
    return false;
}
fs::path streaming_companion(const fs::path &package, std::string_view declared)
{
    const auto relative = checked_relative(declared);
    const auto folder = package.parent_path();
    const auto beside = folder / relative.filename();
    std::error_code ec;
    if (fs::is_regular_file(beside, ec))
        return beside;
    for (auto dir = fs::absolute(package, ec).parent_path(); !dir.empty();) // also for a name without a folder
    {
        if (fs::is_regular_file(dir / relative, ec))
            return dir / relative;
        if (game_root(dir))
            return beside; // another game's file of the same name holds other data
        auto up = dir.parent_path();
        if (up == dir)
            break;
        dir = up;
    }
    // A package outside the game, e.g. a build that is not installed yet, streams from the game RUT is set up with.
    if (const auto game = map::environment_game_folder(); !game.empty() && fs::is_regular_file(game / relative, ec))
        return game / relative;
    return beside;
}
fs::path checked_relative(std::string_view name)
{
    if (name.empty())
        throw Error("Empty export path");
    std::string value(name);
    std::replace(value.begin(), value.end(), '\\', '/');
    if (value.front() == '/' || value.back() == '/')
        throw Error("Absolute or directory-only export path rejected");
    fs::path result;
    std::size_t start = 0;
    while (start < value.size())
    {
        auto end = value.find('/', start);
        if (end == std::string::npos)
            end = value.size();
        auto part = value.substr(start, end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
            throw Error("Invalid export path component: " + part);
        for (unsigned char c : part)
            if (c < 32 || std::string_view(":*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos)
                throw Error("Invalid character in export path");
        auto stem = lower(part.substr(0, part.find('.')));
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
            (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' &&
             stem[3] <= '9'))
            throw Error("Reserved Windows export path component");
        result /= path_utf8(part);
        start = end + 1;
    }
    return result;
}
}
