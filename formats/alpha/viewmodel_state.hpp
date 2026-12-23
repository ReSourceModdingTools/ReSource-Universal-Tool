#pragma once
#include "formats/scene_viewmodel.hpp"
#include "foundation/alpha/viewmodel_projection.h"
#include "formats/alpha/ads_config.hpp"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <format>
#include <sstream>
#include <stdexcept>
namespace rsr::alpha
{
struct ViewmodelState : SceneViewmodelSettings
{
    std::string name, activity;
    double seconds = 0, duration = 0;
    bool editingFov = false;
    int fovEditValue = 60;
    std::vector<AdsBaseline> adsBaselines;
    int adsBaseline = -1;
    std::vector<int> adsModifiers;
    AlphaConfig::Values resolvedValues;
    AdsMotion adsMotion;
    std::string configStatus;
    char configValueFilter[128]{}; // Inspect values filter (scope, key or value text)
};
inline float ApplyAdsModifier(float value, const std::string &expression)
{
    if (expression.empty())
        return value;
    const bool multiply = expression[0] == '*';
    const char *text = expression.c_str() + (multiply ? 1 : 0);
    char *end = nullptr;
    const float number = strtof(text, &end);
    if (end == text || *end || !std::isfinite(number) || number < 0)
        throw std::runtime_error("Unsupported ADS modifier expression");
    const float result = multiply ? value * number : number;
    if (!std::isfinite(result) || result < 0)
        throw std::runtime_error("ADS modifier result is not a finite duration");
    return result;
}
inline bool EffectiveConfigValue(const ViewmodelState &a, const std::string &key, std::string &value)
{
    bool found = false;
    if (auto it = a.resolvedValues.find({"WeaponData", key}); it != a.resolvedValues.end())
    {
        if (it->second.ambiguous)
            return false;
        value = it->second.value;
        found = true;
    }
    try
    {
        if (a.adsBaseline >= 0)
            for (int index : a.adsModifiers)
            {
                const auto &m = a.adsBaselines.at(a.adsBaseline).modifiers.at(index);
                auto it = m.values.find(key);
                if (it == m.values.end())
                    continue;
                if (m.ambiguous)
                    return false;
                if (it->second.starts_with("*"))
                {
                    if (!found)
                        return false;
                    float initial = 0;
                    char *end = nullptr;
                    initial = strtof(value.c_str(), &end);
                    if (end == value.c_str() || *end)
                        return false;
                    char *factorEnd = nullptr;
                    const float factor = strtof(it->second.c_str() + 1, &factorEnd);
                    if (factorEnd == it->second.c_str() + 1 || *factorEnd || !std::isfinite(factor) ||
                        !std::isfinite(initial * factor))
                        return false;
                    value = std::format("{}", initial * factor);
                }
                else
                    value = it->second;
                found = true;
            }
    }
    catch (const std::exception &)
    {
        return false;
    }
    return found;
}

inline float ConfigAdsSeconds(const ViewmodelState &a, bool entering)
{
    if (a.adsBaseline < 0 || size_t(a.adsBaseline) >= a.adsBaselines.size())
        return -1;
    const auto &b = a.adsBaselines[a.adsBaseline];
    float result = entering ? b.entry : b.exit;
    try
    {
        for (int index : a.adsModifiers)
        {
            const auto &m = b.modifiers.at(index);
            if (m.ambiguous)
                return -1;
            result = ApplyAdsModifier(result, entering ? m.entry : m.exit);
        }
    }
    catch (const std::exception &)
    {
        return -1;
    }
    return result;
}
inline void SetAdsModifier(ViewmodelState &a, int index, bool checked)
{
    const auto &mods = a.adsBaselines.at(a.adsBaseline).modifiers;
    const auto group = mods.at(index).group;
    a.adsModifiers.erase(std::remove_if(a.adsModifiers.begin(), a.adsModifiers.end(),
                                        [&](int active) {
                                            return active == index ||
                                                   (checked && group != "Other" && mods.at(active).group == group);
                                        }),
                         a.adsModifiers.end());
    if (checked)
        a.adsModifiers.push_back(index);
}

inline bool ConfigNumber(const ViewmodelState &a, const char *key, float &result)
{
    std::string value;
    if (!a.resolvedValues.empty())
    {
        if (!EffectiveConfigValue(a, key, value))
            return false;
    }
    else
    {
        auto it = a.configValues.find(key);
        if (it == a.configValues.end())
            return false;
        value = it->second;
    }
    char *end = nullptr;
    result = strtof(value.c_str(), &end);
    return end != value.c_str() && !*end && std::isfinite(result);
}
inline float ConfigNumberOr(const ViewmodelState &a, const char *key, float fallback)
{
    float value;
    return ConfigNumber(a, key, value) ? value : fallback;
}
inline bool ConfigVector(const ViewmodelState &a, const char *key, float *out)
{
    std::string value;
    if (!a.resolvedValues.empty())
    {
        if (!EffectiveConfigValue(a, key, value))
            return false;
    }
    else
    {
        auto it = a.configValues.find(key);
        if (it == a.configValues.end())
            return false;
        value = it->second;
    }
    std::istringstream in(value);
    float v[3];
    std::string extra;
    if (!(in >> v[0] >> v[1] >> v[2]) || (in >> extra))
        return false;
    for (float n : v)
        if (!std::isfinite(n))
            return false;
    std::copy(v, v + 3, out);
    return true;
}
inline float ConfigWorldAngle(const ViewmodelState &a, float fraction)
{
    const float scale = std::clamp(a.gameFovScale, 1.0f, 1.7f);
    const float hip = std::floor(a.playerFov * scale + 0.5f);
    float zoom = 0;
    bool known = ConfigNumber(a, a.alternateOpticZoom ? "zoom_toggle_fov" : "zoom_fov", zoom);
    if (!known || zoom <= 0 || zoom >= 179)
        return std::min(115.0f, hip);
    const float start = ConfigNumberOr(a, "zoom_scope_frac_start", 0),
                end = ConfigNumberOr(a, "zoom_scope_frac_end", 1);
    return std::min(115.0f, hip + (zoom * scale - hip) * ViewmodelProjection::SmoothRemap(fraction, start, end));
}
inline float ConfigReferenceAngle(const ViewmodelState &a, float fraction)
{
    const float hip = std::min(115.0f, std::floor(a.playerFov * std::clamp(a.gameFovScale, 1.0f, 1.7f) + 0.5f));
    // Weapon-specific zoom_fov_viewmodel interpretation is not established; keep
    // the recovered normal-player base, expose manual profile for other behavior.
    return ViewmodelProjection::ReferenceAngle(a.playerViewmodelFov, ConfigWorldAngle(a, fraction), hip);
}
inline void CurrentOffset(const ViewmodelState &a, float fraction, float *v)
{
    float hip[3] = {0, 0, 0}, ads[3] = {0, 0, 0};
    float start = 0, end = 1;
    if (a.customAdsProfile)
    {
        for (int i = 0; i < 3; ++i)
        {
            hip[i] = a.customHipOffset[i];
            ads[i] = a.customAdsOffset[i];
        }
        start = a.customOffsetStart;
        end = a.customOffsetEnd;
    }
    else
    {
        ConfigVector(a, "viewmodel_offset_hip", hip);
        for (int i = 0; i < 3; ++i)
            ads[i] = hip[i];
        ConfigVector(a, "viewmodel_offset_ads", ads);
        start = ConfigNumberOr(a, "viewmodel_offset_zoom_frac_start", 0);
        end = ConfigNumberOr(a, "viewmodel_offset_zoom_frac_end", 1);
    }
    const float t = ViewmodelProjection::OffsetBlend(fraction, start, end);
    for (int i = 0; i < 3; ++i)
        v[i] = hip[i] + (ads[i] - hip[i]) * t;
    v[1] += a.placementForwardBias;
}

inline int CurrentAdsRole(const ViewmodelState &a)
{
    if (a.adsClipRole)
        return a.adsClipRole;
    if (a.activity == "ACT_VM_ADS_IN" || a.name == "ads_in")
        return 1;
    if (a.activity == "ACT_VM_ADS_OUT" || a.name == "ads_out")
        return 2;
    return 4;
}
inline float CurrentAdsDuration(const ViewmodelState &a)
{
    const float config = ConfigAdsSeconds(a, CurrentAdsRole(a) == 1);
    if (a.adsTiming == 4)
        return config >= 0 ? config : float(a.duration);
    if (a.adsTiming == 0)
    {
        if (config >= 0)
            return config;
        float direct;
        if (a.resolvedValues.empty() &&
            ConfigNumber(a, CurrentAdsRole(a) == 1 ? "zoom_time_in" : "zoom_time_out", direct) && direct >= 0)
            return direct;
        return a.adsMotion.seconds;
    }
    if (a.adsTiming == 3)
        return a.adsMotion.seconds;
    if (a.adsTiming == 1)
        return float(a.duration);
    return CurrentAdsRole(a) == 1 ? a.adsEntrySeconds : a.adsExitSeconds;
}
inline float CurrentAdsFraction(const ViewmodelState &a)
{
    if (a.adsProjectionMode == 1)
        return 0;
    if (a.adsProjectionMode == 2)
        return 1;
    if (a.adsProjectionMode == 3)
        return std::clamp(a.manualAdsFraction, 0.f, 1.f);
    int role = CurrentAdsRole(a);
    if (role == 3)
        return 1;
    if (role != 1 && role != 2)
        return 0;
    float duration = CurrentAdsDuration(a);
    if (!std::isfinite(duration) || duration < 0)
        return role == 2 ? 1.f : 0.f;
    if (duration == 0)
        return role == 1 ? 1.f : 0.f;
    const float progress = std::clamp(float(a.seconds) / duration, 0.f, 1.f);
    return role == 1 ? progress : 1 - progress;
}
inline float CurrentGameProjection(const ViewmodelState &a)
{
    if (!a.customAdsProfile)
        return ConfigReferenceAngle(a, CurrentAdsFraction(a));
    const float t = ViewmodelProjection::SmoothRemap(CurrentAdsFraction(a), 0, 1);
    return a.customHipFov + (a.customAdsFov - a.customHipFov) * t;
}
template <class Preview, class Boolean, class Number>
inline void VisitViewmodelControls(Preview &a, Boolean boolean, Number number)
{
    boolean("widescreen_frame", a.widescreenFrame);
    boolean("game_projection", a.gameHipFireProjection);
    boolean("manual_projection", a.customAdsProfile);
    boolean("alternate_optic_zoom", a.alternateOpticZoom);
    number("ads_mode", a.adsProjectionMode, 0, 3);
    number("ads_amount", a.manualAdsFraction, 0.f, 1.f);
    number("ads_timing", a.adsTiming, 0, 4);
    number("ads_role", a.adsClipRole, 0, 4);
    number("ads_motion_tolerance", a.adsMotionTolerance, 0.f, 100.f);
    number("ads_entry_seconds", a.adsEntrySeconds, .001f, 60.f);
    number("ads_exit_seconds", a.adsExitSeconds, .001f, 60.f);
    number("hip_fov", a.customHipFov, 1.f, 150.f);
    number("ads_fov", a.customAdsFov, 1.f, 150.f);
    number("offset_start", a.customOffsetStart, 0.f, 1.f);
    number("offset_end", a.customOffsetEnd, 0.f, 1.f);
    number("player_fov", a.playerFov, 1.f, 110.f);
    number("player_viewmodel_fov", a.playerViewmodelFov, 1.f, 150.f);
    number("placement_forward_bias", a.placementForwardBias, -20.f, 20.f);
    number("game_fov_scale", a.gameFovScale, 1.f, 1.7f);
    number("viewmodel_fov", a.verticalFov, 30, 120);
    number("fov_convention", a.fovConvention, 0, 3);
    for (int axis = 0; axis < 3; ++axis)
    {
        const char *hip[] = {"hip_offset_right", "hip_offset_forward", "hip_offset_up"};
        const char *ads[] = {"ads_offset_right", "ads_offset_forward", "ads_offset_up"};
        number(hip[axis], a.customHipOffset[axis], -FLT_MAX, FLT_MAX);
        number(ads[axis], a.customAdsOffset[axis], -FLT_MAX, FLT_MAX);
    }
}

}
