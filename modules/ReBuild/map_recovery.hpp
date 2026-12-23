#pragma once
#include "formats/map_document.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
namespace rsr::map
{
struct RecoveryEntry
{
    std::filesystem::path file;
    std::string source;
    std::uint64_t revision{};
    std::filesystem::file_time_type modified{};
};
// Original background recovery writer. Never replaces an authored map. Each
// process/map has three private rolling slots, with a 512 MiB directory ceiling.
class MapRecoveryService
{
  public:
    explicit MapRecoveryService(std::filesystem::path directory);
    ~MapRecoveryService();
    MapRecoveryService(const MapRecoveryService &) = delete;
    MapRecoveryService &operator=(const MapRecoveryService &) = delete;
    bool schedule(const Document &, const std::filesystem::path &source, std::uint64_t revision, std::string &error);
    // Main-thread API; completion fields are published after worker join.
    bool poll(std::string &message, bool *saved = nullptr, std::uint64_t *revision = nullptr);
    bool busy() const;
    const std::filesystem::path &directory() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::filesystem::path default_map_recovery_directory();
bool list_map_recovery(const std::filesystem::path &, std::vector<RecoveryEntry> &, std::string &error);
// Check the selected file against its directory and payload hash before parsing.
// Output changes only on complete success; loading does not overwrite source.
bool load_map_recovery(const std::filesystem::path &directory, const RecoveryEntry &, Document &, std::string &error);
void test_map_recovery();
}
