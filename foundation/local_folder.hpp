#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <shlobj.h>
#include <filesystem>

namespace rsr
{
inline std::filesystem::path local_data_folder()
{
    // Windows per-user local application data known folder.
    constexpr GUID id{0xF1B32785, 0x6FBA, 0x4FCF, {0x9D, 0x55, 0x7B, 0x8E, 0x7F, 0x15, 0x70, 0x91}};
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &folder)))
        return {};
    std::filesystem::path path(folder);
    CoTaskMemFree(folder);
    return path;
}
// A persisted file whose name changed: copies the legacy file to the current name once, so existing
// user data keeps loading while every later save writes the current name.
inline std::filesystem::path adopt_renamed_file(const std::filesystem::path &current,
                                                const std::filesystem::path &legacy)
{
    std::error_code ec;
    if (!current.empty() && !legacy.empty() && !std::filesystem::exists(current, ec) &&
        std::filesystem::is_regular_file(legacy, ec))
    {
        std::filesystem::create_directories(current.parent_path(), ec);
        std::filesystem::copy_file(legacy, current, ec);
    }
    return current;
}
// A renamed build output: the current file, or the legacy one while only an older build exists.
inline std::filesystem::path renamed_output(const std::filesystem::path &current, const std::filesystem::path &legacy)
{
    std::error_code ec;
    return !std::filesystem::exists(current, ec) && std::filesystem::exists(legacy, ec) ? legacy : current;
}
}
