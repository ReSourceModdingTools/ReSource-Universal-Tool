#pragma once
#include "modules/ReBuild/map_baked_preview.hpp"
#include <memory>
struct ID3D11Device;
namespace rsr::map
{
struct MapBakedPreviewPanelState
{
    struct Impl;
    std::unique_ptr<Impl> impl;
    MapBakedPreviewPanelState();
    ~MapBakedPreviewPanelState();
    MapBakedPreviewPanelState(MapBakedPreviewPanelState &&) noexcept;
    MapBakedPreviewPanelState &operator=(MapBakedPreviewPanelState &&) noexcept;
    MapBakedPreviewPanelState(const MapBakedPreviewPanelState &) = delete;
    MapBakedPreviewPanelState &operator=(const MapBakedPreviewPanelState &) = delete;
};
// Rendering must run on the UI/device thread. Source reading/validation/decode
// runs in one bounded background job. Destruction cancels and joins that job.
void draw_map_baked_preview_panel(ID3D11Device *, MapBakedPreviewPanelState &);
void set_map_baked_preview_path(MapBakedPreviewPanelState &, const std::filesystem::path &);
}
