#pragma once
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Workspace, document and find/replace core of the rewire module.
namespace rsr::rewire
{
struct Document
{
    std::filesystem::path path;
    std::string text; // UTF-8. LF only when every line of the file ended in CRLF.
    std::string saved;
    std::filesystem::file_time_type written{};
    bool bom = false, crlf = false, single_byte = false, utf16 = false, big_endian = false;
    bool dirty() const { return text != saved; }
};
bool is_script(const std::filesystem::path &path);
// Files under a workspace folder, sorted by relative path.
std::vector<std::filesystem::path> scan(const std::filesystem::path &folder, bool all_files,
                                        const std::atomic_bool *cancel = nullptr);
Document load(const std::filesystem::path &path); // throws std::runtime_error
void save(Document &document);                    // keeps BOM, line endings and encoding

struct FindOptions
{
    bool match_case = false, whole_word = false, close = false;
    int differences = 1; // close matches: inserted, removed or changed characters allowed
    bool operator==(const FindOptions &) const = default;
};
struct Match
{
    std::size_t begin = 0, end = 0;
    int differences = 0;
};
std::vector<Match> find_all(std::string_view text, std::string_view query, const FindOptions &options,
                            const std::atomic_bool *cancel = nullptr);
// Replaces the given non-overlapping matches, which must be in ascending order.
std::string replace_matches(std::string_view text, const std::vector<Match> &matches, std::string_view replacement);

struct FileMatch
{
    std::filesystem::path path;
    Match match;
    std::size_t line = 0, column = 0; // one based
    std::string preview;              // the whole source line
    std::size_t preview_begin = 0;    // byte offset of the match inside preview
};
// open holds the unsaved buffers, which are searched instead of the files on disk.
std::vector<FileMatch> search_files(const std::vector<std::filesystem::path> &files,
                                    const std::map<std::filesystem::path, std::string> &open, std::string_view query,
                                    const FindOptions &options, const std::atomic_bool *cancel = nullptr,
                                    std::atomic_size_t *done = nullptr);
}
