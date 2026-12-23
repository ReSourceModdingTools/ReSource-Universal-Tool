#pragma once
#include "modules/ReBuild/map_cover_candidates.hpp"
#include <memory>
namespace rsr::map
{
struct MapCoverCandidatePanelState
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    MapCoverCandidatePanelState();
    ~MapCoverCandidatePanelState();
    MapCoverCandidatePanelState(MapCoverCandidatePanelState &&) noexcept;
    MapCoverCandidatePanelState &operator=(MapCoverCandidatePanelState &&) noexcept;
};
struct CoverCandidateOverlay
{
    std::shared_ptr<const CoverCandidateResult> result;
    std::span<const std::uint8_t> included;
    std::uint64_t revision{};
    bool flip{};
};
bool draw_map_cover_candidate_panel(Editor &, MapCoverCandidatePanelState &, bool can_edit);
CoverCandidateOverlay map_cover_candidate_overlay(const MapCoverCandidatePanelState &);
}
