// What the native plugins (plugins/) share: the names of game files, the folders of the enabled mods as the SDK has
// them, and instructions looked up in the game's file.
#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace modfiles
{
namespace fs = std::filesystem;
using Log = std::function<void(const std::string &)>;

template <class T> T get(const std::uint8_t *at)
{
    T value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}
std::wstring wide(std::string_view utf8);
fs::path pathOf(std::string_view utf8);
// The whole file without a byte order mark. Throws when it cannot be opened.
std::string readText(const fs::path &path);
std::string lower(std::string_view text);
// UTF-8 of a path, with forward slashes.
std::string text(const fs::path &path);
// The key of a game file: lower case, forward slashes, no //PATHID/ in front.
std::string gameName(std::string_view name);
// '*' stands for any text, folders included.
bool matches(std::string_view pattern, std::string_view name);

// The direct values of the object `header` of a KeyValues file; nested objects are left out.
std::map<std::string, std::string> readVdf(const fs::path &path, std::string_view header);

struct FileState
{
    std::uint64_t size = 0;
    std::int64_t time = 0;
    std::string path; // relative to the root, as written on disk
    bool operator==(const FileState &) const = default;
};
struct Root
{
    std::string id;
    fs::path path;
    std::map<std::string, FileState> files; // by gameName
    bool mod = false; // the SDK also looks for files in it
};
// The enabled mods in the SDK's order, then the folders `extra` names, relative to the game.
std::vector<Root> findRoots(const fs::path &game, const std::vector<std::string> &extra, const Log &log);
void scan(Root &root, const Log &log);
// The folders with a mod.vdf, on or off, at any depth. A folder inside a mod is no mod of its own, so that a copy kept
// there does not count as a second one. Links are not followed.
std::vector<fs::path> modFolders(const fs::path &mods, const Log &log);

// Instructions of the game, looked up in its file: detours of the SDK have already changed the start of some
// functions in memory. -1 is any byte.
class Code
{
  public:
    explicit Code(const fs::path &executable);
    // The address relative to the image; nothing unless there is exactly 1 match.
    std::optional<std::uint32_t> find(std::string_view pattern) const;

  private:
    struct Section
    {
        std::uint32_t address = 0;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Section> sections_;
};
}
