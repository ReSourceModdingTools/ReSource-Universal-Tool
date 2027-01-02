#pragma once

#include <windows.h>

#include <filesystem>

// A file of an earlier start goes first, and a new one takes its name. Written over in place, a file that a second game
// folder shares by a hard link would be written in both.
inline HANDLE fresh_file(const std::filesystem::path& path, DWORD access, DWORD attributes)
{
    DeleteFileW(path.c_str());
    return CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       CREATE_ALWAYS, attributes, nullptr);
}
