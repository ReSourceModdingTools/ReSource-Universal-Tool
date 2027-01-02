#include "foundation/replace_file.hpp"
#include "foundation/core.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <vector>

namespace rsr
{
namespace fs = std::filesystem;
namespace
{
[[noreturn]] void failed(const char *what, const fs::path &path, DWORD code)
{
    throw Error(std::string(what) + " " + path_text(path) + ": " + std::system_category().message(int(code)) +
                " (Windows " + std::to_string(code) + ")");
}
struct Handle
{
    HANDLE h;
    ~Handle()
    {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
void write_new(const fs::path &path, const fs::path &target, std::span<const std::uint8_t> bytes)
{
    Handle f{CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (f.h == INVALID_HANDLE_VALUE)
        failed("Cannot write", target, GetLastError());
    for (std::size_t at = 0; at < bytes.size();)
    {
        const auto n = DWORD(std::min<std::size_t>(bytes.size() - at, 16u << 20)); // WriteFile takes a 32-bit size
        DWORD written = 0;
        if (!WriteFile(f.h, bytes.data() + at, n, &written, nullptr) || !written)
            failed("Cannot write", target, GetLastError());
        at += written;
    }
    if (!FlushFileBuffers(f.h))
        failed("Cannot write", target, GetLastError());
}
// Gives the file the target's name in 1 step: the name leads to the old file or to the new one, never to neither.
// A program that has the old file open and shares it keeps reading the old bytes to the end.
DWORD take_name(const fs::path &from, const fs::path &target)
{
    const auto to = fs::absolute(target).make_preferred().native();
    std::vector<std::uint64_t> room((sizeof(FILE_RENAME_INFO) + to.size() * sizeof(wchar_t)) / 8 + 1);
    auto &info = *reinterpret_cast<FILE_RENAME_INFO *>(room.data());
    info.Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    info.FileNameLength = DWORD(to.size() * sizeof(wchar_t));
    std::copy(to.begin(), to.end(), info.FileName);
    DWORD code = ERROR_SUCCESS;
    {
        const Handle f{CreateFileW(from.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (f.h == INVALID_HANDLE_VALUE)
            return GetLastError();
        if (SetFileInformationByHandle(f.h, FileRenameInfoEx, &info, DWORD(room.size() * 8)))
            return ERROR_SUCCESS;
        code = GetLastError();
    }
    // Drives without this kind of rename (FAT, some network shares).
    if (code == ERROR_INVALID_PARAMETER || code == ERROR_NOT_SUPPORTED || code == ERROR_INVALID_FUNCTION)
        code = MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? ERROR_SUCCESS
                                                                                                         : GetLastError();
    return code;
}
}
FileReplacement::FileReplacement(const fs::path &target, std::span<const std::uint8_t> bytes, const std::source_location &where)
    : target_(target)
{
    const auto began = std::chrono::steady_clock::now();
    if (target.empty())
        throw Error("Cannot write a file without a name");
    if (target.has_parent_path())
        fs::create_directories(target.parent_path());
    // A link keeps pointing at its file: the file behind it is the one replaced.
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(target, ec)))
        target_ = fs::weakly_canonical(target);
    static std::atomic<unsigned> serial{0};
    auto temporary = target_;
    temporary += ".rut-tmp-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" +
                 std::to_string(serial++);
    try
    {
        write_new(temporary, target_, bytes);
        const auto back = read_file(temporary, where);
        if (!std::ranges::equal(back, bytes))
            throw Error("Cannot write " + path_text(target_) + ": what was read back differs");
    }
    catch (...)
    {
        fs::remove(temporary, ec);
        throw;
    }
    temporary_ = std::move(temporary);
    if (const auto tell = file_watch.load(std::memory_order_relaxed))
        tell(FileUse::write, target_, bytes.size(), bytes.size(),
             std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), {}, where);
}
FileReplacement::~FileReplacement()
{
    std::error_code ec;
    if (!temporary_.empty())
        fs::remove(temporary_, ec);
}
void FileReplacement::publish()
{
    // Another program can hold the old file for a moment without sharing it; a file that stays held is reported.
    const auto deadline = GetTickCount64() + 1000;
    while (const DWORD code = take_name(temporary_, target_))
    {
        const DWORD attributes = GetFileAttributesW(target_.c_str());
        const bool fixed = attributes != INVALID_FILE_ATTRIBUTES &&
                           (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY));
        if ((code != ERROR_SHARING_VIOLATION && code != ERROR_ACCESS_DENIED && code != ERROR_LOCK_VIOLATION) || fixed ||
            GetTickCount64() >= deadline)
            failed("Cannot replace", target_, code);
        Sleep(10);
    }
    temporary_.clear();
}
void replace_file(const fs::path &target, std::span<const std::uint8_t> bytes, const std::source_location &where)
{
    FileReplacement(target, bytes, where).publish();
}
}
