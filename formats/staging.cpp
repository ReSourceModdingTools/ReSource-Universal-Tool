#include "formats/staging.hpp"
#include "formats/scratch.hpp"
#define NOMINMAX
#include <windows.h>
#include <array>
#include <chrono>
#include <fstream>

namespace rsr
{
namespace
{
fs::path native_io_path(const fs::path &path)
{
    // Keep the checked/public path unchanged; opt the local Windows file API
    // into long absolute paths rather than shortening an asset's identity.
    auto preferred = fs::absolute(path).lexically_normal();
    preferred.make_preferred();
    const auto value = preferred.native();
    if (value.starts_with(L"\\\\?\\"))
        return preferred;
    if (value.starts_with(L"\\\\"))
        return fs::path(L"\\\\?\\UNC\\" + value.substr(2));
    return fs::path(L"\\\\?\\" + value);
}
void write(const fs::path &path, std::span<const std::uint8_t> bytes)
{
    auto failure = [&](std::string_view action, DWORD native) {
        return Error(std::string(action) + ": " + path_text(path) + " (Win32=" + std::to_string(native) + ")");
    };
    // One call both refuses an existing file and creates the new one.
    const HANDLE file = CreateFileW(native_io_path(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        const DWORD native = GetLastError();
        throw failure(native == ERROR_FILE_EXISTS ? "Refusing to replace staged output" : "Cannot open staged export",
                      native);
    }
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto count = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - at, 1u << 30));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + at, count, &written, nullptr) || !written)
        {
            const DWORD native = GetLastError();
            CloseHandle(file);
            throw failure("Cannot write staged export", native);
        }
        at += written;
    }
    if (!CloseHandle(file))
        throw failure("Cannot close staged export", GetLastError());
}
bool equal_file(const fs::path &path, std::span<const std::uint8_t> bytes)
{
    if (fs::file_size(native_io_path(path)) != bytes.size())
        return false;
    std::ifstream stream(native_io_path(path), std::ios::binary);
    if (!stream)
        throw Error("Cannot compare staged duplicate");
    std::array<std::uint8_t, 65536> buffer{};
    std::size_t offset = 0;
    while (offset < bytes.size())
    {
        const auto count = std::min(buffer.size(), bytes.size() - offset);
        if (!stream.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(count)))
            throw Error("Incomplete staged duplicate read");
        if (!std::equal(buffer.begin(), buffer.begin() + count, bytes.begin() + offset))
            return false;
        offset += count;
    }
    return true;
}
}
StagedExport::StagedExport(const fs::path &destination) : destination_(fs::absolute(destination).lexically_normal())
{
    if (destination_.filename().empty() && destination_ != destination_.root_path())
        destination_ = destination_.parent_path();
    const bool existing = fs::exists(native_io_path(destination_));
    if (existing && !fs::is_directory(native_io_path(destination_)))
        throw Error("Export destination is a file");
    if (!existing)
        fs::create_directories(destination_.parent_path());
    // An existing directory is exported into: stage inside it so publication stays on its volume.
    const auto parent = existing ? destination_ : destination_.parent_path();
    const auto token = std::to_string(GetCurrentProcessId()) + "-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    staging_ = parent / path_utf8(path_text(destination_.filename()) + ".partial-" + token);
    if (staging_.parent_path() != parent || !fs::create_directory(native_io_path(staging_)))
        throw Error("Cannot create private export staging directory");
    own_scratch(staging_);
}
void name_files_by_guid(ExportResult &result, std::string_view asset_name, std::uint64_t guid)
{
    const auto stem = path_text(checked_relative(asset_name).replace_extension()), folded = lower(stem);
    const auto own = stem.substr(0, stem.find_last_of("/\\") + 1) + "0x" + hex64(guid);
    for (auto &file : result.files)
        if (const auto path = path_text(checked_relative(file.path)); lower(path).starts_with(folded + "."))
            file.path = own + path.substr(stem.size());
}
std::vector<std::string> folders_of_shared_names(const std::vector<std::pair<std::string, std::uint64_t>> &assets)
{
    std::vector<std::string> folders(assets.size()), stems(assets.size());
    std::map<std::string, std::set<std::uint64_t>> last, whole;
    for (std::size_t i = 0; i < assets.size(); ++i)
    {
        const auto path = checked_relative(assets[i].first).replace_extension();
        folders[i] = path_text(path.parent_path());
        stems[i] = lower(path_text(path.filename()));
        last[stems[i]].insert(assets[i].second);
        whole[lower(folders[i]) + '/' + stems[i]].insert(assets[i].second);
    }
    std::vector<std::string> result(assets.size());
    for (std::size_t i = 0; i < assets.size(); ++i)
        if (last[stems[i]].size() > 1)
        {
            result[i] = folders[i];
            if (result[i].empty() || whole[lower(folders[i]) + '/' + stems[i]].size() > 1)
                result[i] += (result[i].empty() ? "0x" : "/0x") + hex64(assets[i].second);
        }
    return result;
}
StagedExport::~StagedExport()
{
    if (!published_ && !staging_.empty() &&
        (staging_.parent_path() == destination_ || staging_.parent_path() == destination_.parent_path()))
    {
        std::error_code error;
        fs::remove_all(native_io_path(staging_), error);
    }
}
void StagedExport::accept(ExportResult result)
{
    std::shared_lock staging(publication_);
    try
    {
        if (result.files.empty())
            throw Error("Exporter produced no files");
        for (const auto &file : result.files)
        {
            const auto relative = path_text(checked_relative(file.path));
            const auto key = lower(relative);
            if (key == "resource-export.json" || key.starts_with("resource-export.json/"))
                throw Error("Exporter filename conflicts with reserved manifest");
            const auto hash = sha256_hex(file.bytes);
            std::lock_guard writer(writers_[std::hash<std::string>{}(key) % writers_.size()]);
            std::unique_lock lock(mutex_);
            if (failed_)
                throw Error(failure_);
            if (published_)
                throw Error("Export has already finished");
            const auto found = files_.find(key);
            if (found != files_.end())
            {
                // The key's writer lock keeps this entry stable; compare bytes without blocking other writers.
                const auto previous = found->second;
                lock.unlock();
                if (previous.sha256 != hash || previous.bytes != file.bytes.size() ||
                    !equal_file(staging_ / checked_relative(previous.path), file.bytes))
                    throw Error("Conflicting assets export the same filename: " + relative);
                continue;
            }
            const auto target = staging_ / checked_relative(relative);
            if (const auto folder = target.parent_path(); !folders_.contains(folder.native()))
            {
                // Made without the lock: the other writers go on, and making a folder twice does no harm.
                lock.unlock();
                fs::create_directories(native_io_path(folder));
                lock.lock();
                folders_.insert(folder.native());
            }
            lock.unlock();
            write(target, file.bytes);
            lock.lock();
            files_.emplace(key, StagedFile{relative, hash, file.bytes.size()});
        }
        std::lock_guard lock(mutex_);
        warnings_.insert(warnings_.end(), result.warnings.begin(), result.warnings.end());
    }
    catch (const std::exception &error)
    {
        std::lock_guard lock(mutex_);
        // The first failure is the cause; the writers that stop after it report the same text.
        if (!failed_)
            failure_ = error.what();
        failed_ = true;
        throw;
    }
}
std::vector<StagedFile> StagedExport::files() const
{
    std::unique_lock barrier(publication_);
    std::lock_guard lock(mutex_);
    std::vector<StagedFile> output;
    for (const auto &[key, file] : files_)
        output.push_back(file);
    return output;
}
std::vector<std::string> StagedExport::warnings() const
{
    std::lock_guard lock(mutex_);
    return warnings_;
}
void StagedExport::publish(std::string_view manifest)
{
    std::unique_lock barrier(publication_);
    std::unique_lock lock(mutex_);
    if (failed_)
        throw Error(failure_);
    if (published_)
        throw Error("Export has already finished");
    bool merge = fs::exists(native_io_path(destination_));
    if (merge && !fs::is_directory(native_io_path(destination_)))
        throw Error("Export destination is a file");
    write(staging_ / "resource-export.json",
          {reinterpret_cast<const std::uint8_t *>(manifest.data()), manifest.size()});
    if (!merge)
    {
        std::error_code error;
        publish_rename(staging_, destination_, error);
        // Another export into the same new directory can publish first: this one then adds its files to it.
        merge = error && fs::is_directory(native_io_path(destination_));
        if (error && !merge)
            publish_rename(staging_, destination_);
    }
    if (merge)
    {
        // Replace identically named files and leave everything else in the directory alone.
        const auto root = native_io_path(staging_);
        std::vector<fs::path> staged;
        for (const auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                staged.push_back(entry.path().lexically_relative(root));
        for (const auto &relative : staged)
        {
            const auto target = destination_ / relative;
            fs::create_directories(native_io_path(target.parent_path()));
            publish_rename(staging_ / relative, target);
        }
        std::error_code error;
        fs::remove_all(root, error);
    }
    published_ = true;
}
namespace
{
bool held(DWORD code)
{
    return code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION;
}
DWORD move_entry(const fs::path &from, const fs::path &to)
{
    const auto source = native_io_path(from), target = native_io_path(to);
    const DWORD attributes = GetFileAttributesW(source.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return GetLastError();
    const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (MoveFileExW(source.c_str(), target.c_str(),
                    (directory ? 0 : MOVEFILE_REPLACE_EXISTING) | MOVEFILE_WRITE_THROUGH))
        return ERROR_SUCCESS;
    const DWORD code = GetLastError();
    if (!held(code))
        return code;
    if (directory)
    {
        // A handle inside the tree blocks the directory rename; publish its entries instead.
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES)
            return ERROR_ALREADY_EXISTS;
        if (!CreateDirectoryW(target.c_str(), nullptr))
            return GetLastError();
        std::error_code walk;
        for (fs::directory_iterator item(source, walk), end; !walk && item != end; item.increment(walk))
            if (const DWORD inner = move_entry(item->path(), target / item->path().filename()))
                return inner;
        if (walk)
            return static_cast<DWORD>(walk.value());
        RemoveDirectoryW(source.c_str()); // best effort: a holder may still pin the emptied source
        return ERROR_SUCCESS;
    }
    // The source file is held without delete sharing: publish a copy, then release the source.
    if (!CopyFileW(source.c_str(), target.c_str(), FALSE))
        return GetLastError();
    SetFileAttributesW(source.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(source.c_str());
    return ERROR_SUCCESS;
}
}
void publish_rename(const fs::path &from, const fs::path &to, std::error_code &error) noexcept
{
    try
    {
        const DWORD code = move_entry(from, to);
        error = code ? std::error_code(static_cast<int>(code), std::system_category()) : std::error_code{};
    }
    catch (...)
    {
        error = std::make_error_code(std::errc::not_enough_memory);
    }
}
void publish_rename(const fs::path &from, const fs::path &to)
{
    std::error_code error;
    publish_rename(from, to, error);
    if (error)
        throw Error("Cannot publish " + path_text(from) + " as " + path_text(to) + ": " + error.message() +
                    " (Win32=" + std::to_string(error.value()) + ")");
}
}
