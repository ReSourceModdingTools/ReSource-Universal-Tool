#pragma once
#include "foundation/core.hpp"
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace rsr
{
// A STARPAK that the game always has: a package named by the game executable declares it, so the game cannot start
// without it. A package may stream from such a file instead of carrying its own copy of the same bytes.
struct GameStreamFile
{
    std::string declared; // exactly as the game's package stores the path
    fs::path file;
    bool optional{};
    std::uint64_t bytes{};
};
class GameStreams
{
  public:
    struct Place
    {
        std::size_t file{};
        std::uint64_t offset{};
    };
    explicit GameStreams(const fs::path &root);
    const fs::path &root() const { return root_; }
    const std::vector<GameStreamFile> &files() const { return files_; }
    // The file a declared path names, in that stream set; separators and case are ignored.
    const GameStreamFile *find(std::string_view declared, bool optional) const;
    // For each range, 1 place in every file of the set that stores exactly the same bytes as a whole entry.
    std::vector<std::vector<Place>> locate(std::span<const std::span<const std::uint8_t>> ranges, bool optional,
                                           const std::atomic_bool *cancel = nullptr) const;

  private:
    struct Entries
    {
        StoragePtr view;
        std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> by_size; // entry size to offsets
        std::unordered_map<std::uint64_t, std::uint64_t> keys;                 // offset to first-page key
    };
    fs::path root_;
    std::vector<GameStreamFile> files_;
    mutable std::mutex mutex_;
    mutable std::vector<Entries> entries_;
};
// The stream files of the game installed at root; null when that folder holds no such game. Shared while something uses
// them and closed afterwards, so the game can be updated.
std::shared_ptr<const GameStreams> game_streams(const fs::path &root);
// The game one of the given files is installed in, else the game RUT is set up with; null when there is none.
std::shared_ptr<const GameStreams> game_streams_for(std::span<const fs::path> files);

// 1 STARPAK owned by the packages being deduplicated.
struct StreamBank
{
    struct Range
    {
        std::uint64_t from{}, bytes{};
    };
    std::string leaf; // file name, as the packages declare it
    std::span<const std::uint8_t> data;
    // Results: the entries to keep, in file order. None: the file is not needed.
    std::vector<Range> kept;
    bool changed{};
};
struct StreamDedupReport
{
    std::uint64_t bytes_before{}, bytes_after{};
    std::vector<GameStreamFile> game_files; // those the packages now stream from
    std::vector<std::string> notes;         // why something was left as it was
    bool changed{};
};
// Normalized form of a declared stream path: '/' separators, lower case.
std::string stream_path_text(std::string_view declared);
// Stores each streamed byte once. An entry the game already has is streamed from the game's own file, equal entries of
// 1 STARPAK share 1 copy and entries nothing uses are dropped. Every match is a comparison of all bytes. The packages
// are rewritten in place and the banks say what to keep; nothing changes when a package or STARPAK is not understood.
StreamDedupReport deduplicate_streams(std::span<Bytes *const> packages, std::span<StreamBank> banks,
                                      const GameStreams *game, const std::atomic_bool *cancel = nullptr);
// Applies a bank's result to its bytes. A bank with nothing to keep becomes empty.
void compact_stream_bank(Bytes &bytes, const StreamBank &bank);
// The same for package files and the STARPAK files beside them. Files are replaced only when all new ones are written.
StreamDedupReport deduplicate_stream_files(std::span<const fs::path> packages,
                                           const std::atomic_bool *cancel = nullptr);
// dedupe-streams PACKAGE.rpak ...
int run_stream_dedup_cli(std::span<const std::string> args);
void test_stream_dedup();
}
