// Original bounded crash-recovery persistence; no game or external process use.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "modules/ReBuild/map_recovery.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

namespace rsr::map
{
namespace
{
// Snapshots are not size-capped: payloads are admitted against the map memory budget when
// read back, and the header line is bounded by the file itself.
bool owned_name(const std::filesystem::path &path)
{
    const auto encoded = path.filename().u8string();
    const std::string name(encoded.begin(), encoded.end());
    if (name.size() != 66 || !name.starts_with("auto-") || !name.ends_with(".recovery") || name[21] != '-' ||
        name[38] != '-' || name[55] != '-' || name[56] < '0' || name[56] > '2')
        return false;
    auto hex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    };
    for (auto [first, last] : {std::pair{5u, 21u}, std::pair{22u, 38u}, std::pair{39u, 55u}})
        for (auto i = first; i < last; ++i)
            if (!hex(name[i]))
                return false;
    return true;
}
bool owned_artifact(const std::filesystem::path &path)
{
    if (owned_name(path))
        return true;
    const auto encoded = path.filename().u8string();
    const std::string name(encoded.begin(), encoded.end());
    const auto split = name.find(".recovery.tmp-");
    if (split == name.npos || name.size() > 120 || !owned_name(std::filesystem::path(name.substr(0, split + 9))))
        return false;
    const auto suffix = std::string_view(name).substr(split + 14);
    if (suffix.empty() || suffix.size() > 40)
        return false;
    for (char c : suffix)
        if ((c < '0' || c > '9') && c != '-')
            return false;
    return true;
}
void plain(const std::filesystem::path &path, bool directory)
{
    const auto a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || bool(a & FILE_ATTRIBUTE_DIRECTORY) != directory ||
        (a & FILE_ATTRIBUTE_REPARSE_POINT))
        throw Error("Recovery path is unavailable or is a link");
}
std::string digest(std::string_view text)
{
    return sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}
RecoveryEntry header(std::string_view text, const std::filesystem::path &file)
{
    rapidjson::Document d;
    d.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
    if (d.HasParseError() || !d.IsObject() || d.MemberCount() != 4 || !d.HasMember("schema") ||
        !d["schema"].IsString() ||
        std::string_view(d["schema"].GetString(), d["schema"].GetStringLength()) != "resource-map-recovery-v1" ||
        !d.HasMember("source") || !d["source"].IsString() || 
        !d.HasMember("revision") || !d["revision"].IsUint64() || !d.HasMember("sha256") || !d["sha256"].IsString() ||
        d["sha256"].GetStringLength() != 64)
        throw Error("Invalid recovery header");
    for (auto c : std::string_view(d["sha256"].GetString(), 64))
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            throw Error("Invalid recovery payload digest");
    RecoveryEntry entry;
    entry.file = file;
    entry.source.assign(d["source"].GetString(), d["source"].GetStringLength());
    if (entry.source.find('\0') != entry.source.npos)
        throw Error("Recovery source contains a NUL");
    entry.revision = d["revision"].GetUint64();
    return entry;
}
std::string first_line(std::ifstream &input)
{
    std::string line;
    for (;;)
    {
        int c = input.get();
        if (c == '\n')
            return line;
        if (c == EOF)
            break;
        line.push_back(char(c));
    }
    throw Error("Recovery header is truncated or excessive");
}
bool snapshot_budget(const Document &d)
{
    const std::size_t cap = map_memory_budget(0);
    std::size_t used = sizeof(d) + 256, encoded = 4096;
    auto text = [&](std::size_t n, std::size_t width) {
        if (n > (cap - encoded) / width)
            return false;
        encoded += n * width;
        return true;
    };
    auto add = [&](std::size_t n, std::size_t width = 1) {
        if (width && n > (cap - used) / width)
            return false;
        used += n * width;
        return true;
    };
    if (!add(d.entities.capacity(), sizeof(Entity)) || !add(d.terrains.capacity(), sizeof(TerrainMesh)))
        return false;
    for (const auto &e : d.entities)
    {
        if (!add(e.properties.capacity(), sizeof(std::pair<std::string, std::string>)) ||
            !add(e.brushes.capacity(), sizeof(Brush)))
            return false;
        for (const auto &p : e.properties)
            if (!add(p.first.capacity()) || !add(p.second.capacity()) || !add(128) ||
                !text(p.first.size() + p.second.size() + 32, 16))
                return false;
        for (const auto &b : e.brushes)
        {
            if (!add(b.faces.capacity(), sizeof(Face)))
                return false;
            for (const auto &f : b.faces)
                if (!add(f.material.capacity()) || !add(64) || !text(f.material.size(), 16) || !text(1, 1024))
                    return false;
        }
    }
    for (const auto &t : d.terrains)
    {
        if (!add(t.vertices.capacity(), sizeof(TerrainVertex)) ||
            !add(t.triangles.capacity(), sizeof(TerrainTriangle)) || !add(t.materials.capacity(), sizeof(std::string)))
            return false;
        if (!text(t.vertices.size(), 512) || !text(t.triangles.size(), 128))
            return false;
        for (const auto &m : t.materials)
            if (!add(m.capacity()) || !add(64) || !text(m.size() + 32, 8))
                return false;
    }
    return true;
}
void store(const std::filesystem::path &dir, const std::string &session, unsigned slot, const Document &document,
           const std::string &source, std::uint64_t revision)
{
    std::string payload, error;
    if (!serialize_project(document, payload, error))
        throw Error(error);
    std::filesystem::create_directories(dir);
    plain(dir, true);
    const auto file = dir / path_utf8("auto-" + session + "-" + digest(source).substr(0, 16) + "-" +
                                      std::to_string(slot % 3) + ".recovery");
    std::size_t used = 0;
    for (const auto &item : std::filesystem::directory_iterator(dir))
    {
        if (!owned_artifact(item.path()))
            continue;
        plain(item.path(), false);
        auto n = item.file_size();
        if (n > SIZE_MAX - used)
            throw Error("Recovery directory size overflows the address space");
        used += std::size_t(n);
    }
    std::string metadata = "{\"schema\":\"resource-map-recovery-v1\",\"source\":" + json_string(source) +
                           ",\"revision\":" + std::to_string(revision) + ",\"sha256\":" + json_string(digest(payload)) +
                           "}\n";
    std::error_code ec;
    std::size_t replaced = 0;
    if (std::filesystem::exists(file, ec))
    {
        plain(file, false);
        replaced = std::size_t(std::filesystem::file_size(file));
    }
    if (used < replaced)
        throw Error("Recovery directory changed while it was scanned");
    static std::atomic_uint64_t serial{};
    auto temporary = file;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++serial);
    HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        throw Error("Cannot create a recovery temporary file (Windows error " + std::to_string(GetLastError()) + ")");
    bool okay = true;
    for (const auto &part : {std::string_view(metadata), std::string_view(payload)})
        for (std::size_t at = 0; at < part.size();)
        {
            DWORD wrote = 0;
            const DWORD n = DWORD(std::min<std::size_t>(part.size() - at, 1024 * 1024));
            if (!WriteFile(handle, part.data() + at, n, &wrote, nullptr) || wrote != n)
            {
                okay = false;
                break;
            }
            at += n;
        } // Both bounded parts are flushed before publication.
    if (okay)
        okay = FlushFileBuffers(handle) != FALSE;
    CloseHandle(handle);
    if (!okay)
    {
        DeleteFileW(temporary.c_str());
        throw Error("Cannot finish recovery snapshot; previous slots are preserved");
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(temporary.c_str());
        throw Error("Cannot publish recovery snapshot; previous slots are preserved");
    }
}
}
struct MapRecoveryService::Impl
{
    std::filesystem::path directory;
    std::string session, message;
    std::thread worker;
    std::atomic_bool finished{false};
    bool running{}, saved{}, oversize_reported{};
    std::uint64_t revision{};
    unsigned next_slot{};
    explicit Impl(std::filesystem::path p) : directory(std::move(p))
    {
        static std::atomic_uint64_t instance{};
        session = hex64((std::uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64()) + "-" + hex64(++instance);
    }
    ~Impl()
    {
        if (worker.joinable())
            worker.join();
    }
};
MapRecoveryService::MapRecoveryService(std::filesystem::path directory)
    : impl_(std::make_unique<Impl>(std::filesystem::absolute(directory).lexically_normal()))
{
}
MapRecoveryService::~MapRecoveryService() = default;
bool MapRecoveryService::busy() const
{
    return impl_->running;
}
const std::filesystem::path &MapRecoveryService::directory() const
{
    return impl_->directory;
}
bool MapRecoveryService::schedule(const Document &document, const std::filesystem::path &source, std::uint64_t revision,
                                  std::string &error)
{
    error.clear();
    try
    {
        auto &s = *impl_;
        if (s.running)
        {
            error = "A recovery snapshot is already running";
            return false;
        }
        if (!snapshot_budget(document))
        {
            if (!s.oversize_reported)
            {
                s.oversize_reported = true;
                error = "Recovery snapshots paused: map exceeds the 64 MiB recovery source-memory budget";
                return false;
            }
            s.message = "Recovery snapshot skipped: map exceeds the 64 MiB recovery budget";
            s.saved = true;
            s.revision = revision;
            s.finished.store(true, std::memory_order_release);
            s.running = true;
            return true;
        }
        auto source_text = path_text(source);
        Document snapshot = document;
        const unsigned slot = s.next_slot++;
        s.finished.store(false, std::memory_order_relaxed);
        s.message.clear();
        s.saved = false;
        s.revision = revision;
        s.running = true;
        try
        {
            s.worker = std::thread(
                [&s, snapshot = std::move(snapshot), source_text = std::move(source_text), revision, slot]() mutable {
                    try
                    {
                        store(s.directory, s.session, slot, snapshot, source_text, revision);
                        s.message = "Recovery snapshot saved (revision " + std::to_string(revision) + ")";
                        s.saved = true;
                    }
                    catch (const std::exception &e)
                    {
                        s.message = std::string("Recovery: ") + e.what();
                    }
                    s.finished.store(true, std::memory_order_release);
                });
        }
        catch (...)
        {
            s.running = false;
            throw;
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool MapRecoveryService::poll(std::string &message, bool *saved, std::uint64_t *revision)
{
    auto &s = *impl_;
    if (!s.running || !s.finished.load(std::memory_order_acquire))
        return false;
    if (s.worker.joinable())
        s.worker.join();
    s.running = false;
    message = s.message;
    if (saved)
        *saved = s.saved;
    if (revision)
        *revision = s.revision;
    return true;
}
std::filesystem::path default_map_recovery_directory()
{
    wchar_t file[32768]{};
    auto n = GetModuleFileNameW(nullptr, file, 32768);
    if (!n || n >= 32768)
        throw Error("Cannot determine recovery directory");
    return std::filesystem::path(file).parent_path() / L"editor-recovery";
}
bool list_map_recovery(const std::filesystem::path &dir, std::vector<RecoveryEntry> &output, std::string &error)
{
    error.clear();
    try
    {
        std::error_code ec;
        const bool exists = std::filesystem::exists(dir, ec);
        if (ec)
            throw Error("Cannot inspect recovery directory: " + ec.message());
        if (!exists)
        {
            output.clear();
            return true;
        }
        plain(dir, true);
        std::vector<RecoveryEntry> result;
        for (const auto &item : std::filesystem::directory_iterator(dir))
        {
            if (!owned_name(item.path()))
                continue;
            plain(item.path(), false);
            if (item.file_size() > map_memory_budget(0))
                continue;
            try
            {
                std::ifstream input(item.path(), std::ios::binary);
                auto entry = header(first_line(input), item.path());
                entry.modified = item.last_write_time();
                result.push_back(std::move(entry));
            }
            catch (const std::exception &)
            { /* Invalid headers are skipped; payload hashes are checked at restore. */
            }
        }
        std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.modified > b.modified; });
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_map_recovery(const std::filesystem::path &dir, const RecoveryEntry &entry, Document &output,
                       std::string &error)
{
    error.clear();
    try
    {
        plain(dir, true);
        if (!owned_name(entry.file) ||
            std::filesystem::weakly_canonical(entry.file.parent_path()) != std::filesystem::canonical(dir))
            throw Error("Selected recovery file is outside its directory");
        plain(entry.file, false);
        auto size = std::filesystem::file_size(entry.file);
        if (size > map_memory_budget(0))
            throw Error("Recovery file exceeds available memory");
        std::ifstream input(entry.file, std::ios::binary);
        const auto metadata = first_line(input);
        auto stored = header(metadata, entry.file);
        if (stored.source != entry.source || stored.revision != entry.revision)
            throw Error("Recovery slot changed since selection; refresh the list");
        rapidjson::Document h;
        h.Parse(metadata.data(), metadata.size());
        const auto header_bytes = metadata.size() + 1;
        if (size < header_bytes)
            throw Error("Recovery file is truncated");
        std::string payload(std::size_t(size - header_bytes), '\0');
        input.read(payload.data(), std::streamsize(payload.size()));
        if (input.gcount() != std::streamsize(payload.size()) || input.bad() || input.peek() != EOF ||
            digest(payload) != std::string(h["sha256"].GetString(), 64))
            throw Error("Recovery snapshot payload hash differs; file was truncated or changed");
        Document result;
        if (!parse_project(payload, result, error))
            return false;
        output = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
