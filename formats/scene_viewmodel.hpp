#pragma once
#include "foundation/core.hpp"
#include <map>
namespace rsr
{
// Authored Alpha view/ADS settings. Offsets are right / forward / up; FOVs
// are degrees and timing seconds. Config values must already be resolved.
struct SceneViewmodelSettings
{
    bool firstPerson = false, widescreenFrame = true, gameHipFireProjection = true, customAdsProfile = false,
         alternateOpticZoom = false;
    int adsProjectionMode = 0, adsClipRole = 0, adsTiming = 0, verticalFov = 60, fovConvention = 0;
    int adsMotionBone = -1;
    float adsMotionTolerance = 5;
    float manualAdsFraction = 0, adsEntrySeconds = .25f, adsExitSeconds = .25f;
    float customHipFov = 70, customAdsFov = 70, customOffsetStart = 0, customOffsetEnd = 1;
    float customHipOffset[3]{}, customAdsOffset[3]{};
    float playerFov = 70, playerViewmodelFov = 70, placementForwardBias = 0, gameFovScale = 1.55205f;
    std::map<std::string, std::string> configValues;
};
}
