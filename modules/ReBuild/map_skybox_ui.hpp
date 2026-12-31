#pragma once
#include "modules/ReBuild/map_skybox.hpp"
namespace rsr::map
{
// The sky objects the 3D view shows in the sky for this session. The host performs the separate GPU pass.
struct MapSkyboxPanelState
{
    SkyPreviewSelection preview;
    bool preview_enabled{};
    std::uint64_t preview_serial{};
};
}
