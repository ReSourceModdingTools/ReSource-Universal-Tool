#include "formats/staging.hpp"
#include "formats/scratch.hpp"
#define NOMINMAX
#include <windows.h>
#include <array>
#include <chrono>
#include <cerrno>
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
    if (fs::exists(native_io_path(path)))
        throw Error("Refusing to replace staged output");
    auto failure = [&](std::string_view action, int crt, DWORD native) {
        return Error(std::string(action) + ": " + path_text(path) + " (errno=" + std::to_string(crt) +
                     ", Win32=" + std::to_string(native) + ")");
    };
    errno = 0;
    SetLastError(ERROR_SUCCESS);
    std::ofstream stream(native_io_path(path), std::ios::binary);
    if (!stream)
    {
        const int crt = errno;
        const DWORD native = GetLastError();
        throw failure("Cannot open staged export", crt, native);
    }
    errno = 0;
    SetLastError(ERROR_SUCCESS);
    if (!stream.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
    {
        const int crt = errno;
        const DWORD native = GetLastError();
        throw failure("Cannot write staged export", crt, native);
    }
    errno = 0;
    SetLastError(ERROR_SUCCESS);
    stream.close();
    if (!stream)
    {
        const int crt = errno;
        const DWORD native = GetLastError();
        throw failure("Cannot close staged export", crt, native);
    }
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
            if (published_ || failed_)
                throw Error("Export has already finished or failed");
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
            fs::create_directories(native_io_path(target.parent_path()));
            lock.unlock();
            write(target, file.bytes);
            lock.lock();
            files_.emplace(key, StagedFile{relative, hash, file.bytes.size()});
        }
        std::lock_guard lock(mutex_);
        warnings_.insert(warnings_.end(), result.warnings.begin(), result.warnings.end());
    }
    catch (...)
    {
        std::lock_guard lock(mutex_);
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
    if (published_ || failed_)
        throw Error("Export has already finished or failed");
    const bool merge = fs::exists(native_io_path(destination_));
    if (merge && !fs::is_directory(native_io_path(destination_)))
        throw Error("Export destination is a file");
    write(staging_ / "resource-export.json",
          {reinterpret_cast<const std::uint8_t *>(manifest.data()), manifest.size()});
    if (!merge)
        publish_rename(staging_, destination_);
    else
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
