#pragma once
#include "modules/ReBuild/map_gameplay_surface.hpp"
#include <optional>
namespace rsr::map
{
// What the picked face or selection currently holds: 0 nothing to edit, 1 allowed, 2 blocked, 3 mixed.
struct GameplaySurfacePanelState
{
    int grapple{}, climb{};
    int shading{}; // bit 1 = automatic, bit 2 = hard, bit 3 = smooth faces seen
    GameplayContentsStats stats;
    std::string status;
    // The target grapple/climb were last read from; the document is only walked again when it changes.
    const Editor *source{};
    std::uint64_t revision{};
    std::vector<ObjectId> selection;
    std::optional<FaceRef> face;
};
bool draw_gameplay_surface_panel(Editor &, GameplaySurfacePanelState &, bool can_edit = true,
                                 std::optional<FaceRef> face = std::nullopt, std::uint64_t face_revision = 0);
void test_map_gameplay_surface_ui();
}
