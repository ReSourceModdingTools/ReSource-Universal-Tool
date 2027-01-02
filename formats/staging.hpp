#pragma once
#include "foundation/core.hpp"
#include "foundation/publish_rename.hpp"
#include <map>
#include <mutex>
#include <array>
#include <shared_mutex>
#include <string>
#include <unordered_set>

namespace rsr
{
struct StagedFile
{
    std::string path, sha256;
    std::uint64_t bytes = 0;
};
// Assets with different GUIDs can hold the same name, but only 1 of them can name its files by it. This names the files
// of another one by its GUID, which RePackage reads as its identity.
void name_files_by_guid(ExportResult &result, std::string_view asset_name, std::uint64_t guid);
// Some formats name their files after the last part of the asset name alone: mdl/a/marvin.rmdl and animrig/b/marvin.rrig are
// both marvin.smd. For assets (name, GUID) exported together: the folder each one's files go into. None ("") for an asset
// that shares its last part with no other, the folder of its name for the others, with the GUID below it where that is shared too.
std::vector<std::string> folders_of_shared_names(const std::vector<std::pair<std::string, std::uint64_t>> &assets);
// Owns only a newly created private sibling directory. Payloads are released
// after each worker stages its result; the whole job need not fit in memory.
class StagedExport
{
  public:
    explicit StagedExport(const fs::path &destination);
    ~StagedExport();
    StagedExport(const StagedExport &) = delete;
    StagedExport &operator=(const StagedExport &) = delete;
    void accept(ExportResult result);
    std::vector<StagedFile> files() const;
    std::vector<std::string> warnings() const;
    void publish(std::string_view manifest);

  private:
    fs::path destination_, staging_;
    mutable std::mutex mutex_;
    mutable std::shared_mutex publication_;
    std::array<std::mutex, 128> writers_;
    std::map<std::string, StagedFile> files_;
    std::unordered_set<fs::path::string_type> folders_; // already created below staging_
    std::vector<std::string> warnings_;
    bool published_ = false, failed_ = false;
    std::string failure_;
};
void test_staging();
}
