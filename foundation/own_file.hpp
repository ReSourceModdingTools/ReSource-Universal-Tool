#pragma once

#include <filesystem>

namespace plugin_output
{
// For a file of a fixed name that is written over or added to. Another game folder can share it by a hard link and
// would get the same text, so a shared one is first replaced by a copy of its own. Returns the path it was given.
inline std::filesystem::path own_file(const std::filesystem::path &path)
{
    std::error_code error;
    if (std::filesystem::hard_link_count(path, error) > 1 && !error)
    {
        auto copy = path;
        copy += L".own";
        std::filesystem::remove(copy, error);
        if (std::filesystem::copy_file(path, copy, error))
            std::filesystem::rename(copy, path, error);
        else // better without its old text than written into the other folder
            std::filesystem::remove(path, error);
    }
    return path;
}
} // namespace plugin_output
