#pragma once
#include "formats/map_compile.hpp"
#include "formats/map_npc_authoring.hpp"
namespace rsr::map
{
struct CoverCandidateOptions
{
    double spacing{64}, radius{16}, body_height{72}, low_probe{36}, high_probe{64}, wall_reach{96}, support_step{4};
    // 0 derives each bound: memory_budget from available RAM, sample_limit from the memory budget,
    // candidate_limit = every sample, work_limit = no query cap.
    std::size_t sample_limit{}, candidate_limit{}, work_limit{}, memory_budget{};
    unsigned workers{};
    const std::atomic_bool *cancel{};
    std::vector<ObjectId> floor_objects; // Empty means all compiled SOLID floors.
};
struct CoverCandidate
{
    Vec3 origin{};
    double yaw{}, wall_distance{};
    ObjectId floor{}, wall{};
    bool crouching{};
};
struct CoverCandidateResult
{
    std::vector<CoverCandidate> candidates;
    std::size_t samples{}, unsupported_floor{}, blocked_body{}, missing_support{}, no_wall{}, existing_nearby{},
        truncated{}, work{};
    ParallelStats parallel;
    bool engine_ready{}; // Heuristic review candidates, never a tactical/AI guarantee.
};
// Original geometric proposals for the already-supported stand/crouch profiles.
// No legacy path masks, side probes, script analysis bits or native tactical
// semantics are fabricated. Models without compiled SOLID geometry are absent.
bool admit_cover_candidate_source(const Document &, std::size_t memory_budget, std::string &);
bool generate_cover_candidates(const Document &, const CoverCandidateOptions &, CoverCandidateResult &, std::string &);
// Explicit reviewed batch. Expected revision and complete source staging are
// checked before one atomic undo. Up to 512 points /2000 total hint participants.
bool place_cover_candidates(Editor &, std::span<const CoverCandidate>, std::uint64_t expected_revision,
                            std::vector<ObjectId> &created, std::string &);
int run_map_cover_candidates_cli(const std::vector<std::string> &);
void test_map_cover_candidates();
}
