#pragma once
#include "modules/ReBuild/map_water_document.hpp"
namespace rsr::map
{
struct MapWaterEditPanelState
{
    WaterVolumeInspection inspected;
    CompileBounds bounds;
    std::string material;
    std::uint64_t revision{};
    bool loaded{}, dirty{};
};
}
