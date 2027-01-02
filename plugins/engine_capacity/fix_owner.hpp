// Which plugin of this game sets an engine fix that 2 plugins can have. On R5 Reloaded that is the plugin with the engine fixes
// for that game, whatever the order in which the plugins load. Only the plugin list of the game and the file itself are asked: a build
// of it without that code does not count.
#pragma once
#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>

#include "../../foundation/plugin_mods.hpp"

namespace fix_owner
{
inline constexpr char engineFixes[] = "ResourceR5Reloaded.dll"; // plugins/r5reloaded

// plugins.txt as the loader reads it: 1 file name per line, # starts a comment.
inline bool listed(std::string_view list, std::string_view name)
{
    if (list.starts_with("\xef\xbb\xbf"))
        list.remove_prefix(3);
    std::istringstream lines{std::string(list)};
    for (std::string line; std::getline(lines, line);)
    {
        const auto first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos && line[first] != '#' &&
            modfiles::lower(line.substr(first, line.find_last_not_of(" \t\r") - first + 1)) == modfiles::lower(name))
            return true;
    }
    return false;
}

inline bool carries(const std::filesystem::path &file, std::string_view mark)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error))
        return false;
    const auto data = modfiles::readText(file);
    return std::search(data.begin(), data.end(), std::boyer_moore_horspool_searcher(mark.begin(), mark.end())) != data.end();
}

// True when the plugin with the engine fixes is going to load in this game and has the fix with this mark. `folder` is where the managed plugins
// and their list are; the SDK loads every DLL of the folder `plugins` beside it.
inline bool leftToEngineFixes(const std::filesystem::path &folder, std::string_view mark)
{
    std::error_code error;
    const auto list = folder / "plugins.txt";
    return carries(folder.parent_path() / "plugins" / engineFixes, mark) ||
           (std::filesystem::is_regular_file(list, error) && listed(modfiles::readText(list), engineFixes) && carries(folder / engineFixes, mark));
}
}
