#pragma once
#include "modules/ReBuild/map_baked_scene_gpu.hpp"
namespace rsr::map
{
struct MapBakedScenePanelState
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    MapBakedScenePanelState();
    ~MapBakedScenePanelState();
    MapBakedScenePanelState(MapBakedScenePanelState &&) noexcept;
    MapBakedScenePanelState &operator=(MapBakedScenePanelState &&) noexcept;
    MapBakedScenePanelState(const MapBakedScenePanelState &) = delete;
    MapBakedScenePanelState &operator=(const MapBakedScenePanelState &) = delete;
};
void draw_map_baked_scene_panel(ID3D11Device *, MapBakedScenePanelState &, bool can_activate = true);
// Host calls at the start of the full-height center viewport. If true, the
// compiled snapshot occupied it; return without authoring/picking that frame.
bool draw_map_baked_scene_viewport(ID3D11Device *, MapBakedScenePanelState &, float width, float height);
void set_map_baked_scene_path(MapBakedScenePanelState &, const std::filesystem::path &);
}
