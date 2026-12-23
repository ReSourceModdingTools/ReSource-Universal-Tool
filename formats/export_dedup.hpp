#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct ExportDedupInput
{
    std::size_t package = 0, asset = 0;
    std::string options_identity;
};
struct ExportProducerGroup
{
    std::size_t canonical_input = 0;
    std::vector<std::size_t> input_indices;
};
struct ExportDedupConflict
{
    std::size_t first_input = 0, second_input = 0;
    std::string reason;
};
struct ExportSourceIdentity
{
    fs::path path;
    bool exists = false;
    std::uint64_t bytes = 0, write_time = 0, file_index = 0;
    std::uint32_t volume = 0;
    std::string sha256;
};
struct ExportDedupPlan
{
    std::vector<ExportProducerGroup> groups;
    std::vector<std::size_t> producer_for_input;
    std::vector<ExportDedupConflict> conflicts;
    std::vector<ExportSourceIdentity> sources;
    std::size_t aliases = 0, file_hashes = 0, logical_hashes = 0;
    std::uint64_t bytes_hashed = 0;
    bool passed() const { return conflicts.empty(); }
};
// Direct identity policy from authored port_dedup.py: same real GUID, type,
// version, options and proven complete native inputs. No texture-name/content
// aliasing across distinct GUIDs and no post-conversion work to establish reuse.
// Only duplicate candidates cause source/image/stream hashing, cached once per
// physical file and immutable logical image. Non-RPAK IDs are not promoted to GUIDs.
ExportDedupPlan plan_export_dedup(std::span<const Package>, std::span<const ExportDedupInput>);
// Recheck physical identity/size/NTFS write time before publication; hashing
// occurred under a deny-write read handle and is never repeated per alias.
void verify_export_dedup_sources(const ExportDedupPlan &);
}
