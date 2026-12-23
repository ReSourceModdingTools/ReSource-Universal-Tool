#pragma once
#include "formats/alpha/ads_config.hpp"
#include "formats/animation_preview.hpp"
#include <DirectXMath.h>
#include <functional>
namespace rsr::alpha
{
// Directly reused authored settling error/tolerance/arrival algorithm. Only the
// bone sample acquisition is adapted to the original ReSearch animation core.
using AdsPoseSampler = std::function<AnimationPose(double)>;
inline AdsMotion EstimateAdsMotion(const ModelPreview &model, const AnimationInfo &info, const AdsPoseSampler &sampler,
                                   int trackingBone, float tolerance)
{
    using namespace DirectX;
    AdsMotion result;
    result.seconds = float(info.duration);
    result.tolerance = tolerance;
    result.bone = trackingBone;
    result.source = "Animation endpoints: unsuitable motion";
    if (info.frames < 2 || info.fps <= 0)
        return result;
    if (info.delta)
    {
        result.source = "Animation endpoints: additive or unavailable motion";
        return result;
    }
    int camera = -1, weapon = trackingBone;
    for (const auto *name : {"jx_c_camera", "jx_c_pov"})
    {
        for (size_t i = 0; i < model.bones.size(); ++i)
            if (_stricmp(model.bones[i].name.c_str(), name) == 0)
            {
                camera = int(i);
                break;
            }
        if (camera >= 0)
            break;
    }
    if (weapon < 0)
        for (const auto *name : {"weapon_bone", "def_c_base"})
        {
            for (size_t i = 0; i < model.bones.size(); ++i)
                if (_stricmp(model.bones[i].name.c_str(), name) == 0)
                {
                    weapon = int(i);
                    break;
                }
            if (weapon >= 0)
                break;
        }
    if (camera < 0 || weapon < 0 || size_t(weapon) >= model.bones.size() || weapon == camera)
    {
        result.source = "Animation endpoints: select a weapon tracking bone";
        return result;
    }
    const int steps = int(std::min<uint64_t>(2048, 2ull * (info.frames - 1)));
    std::vector<XMMATRIX> samples;
    samples.reserve(steps + 1);
    auto matrix = [](const PreviewMatrix &m) {
        return XMMATRIX(m[0], m[4], m[8], 0, m[1], m[5], m[9], 0, m[2], m[6], m[10], 0, m[3], m[7], m[11], 1);
    };
    for (int index = 0; index <= steps; ++index)
    {
        const double seconds = double(index) * (info.frames - 1) / (steps * info.fps);
        auto pose = sampler(seconds);
        if (pose.world.size() != model.bones.size())
            throw Error("ADS settling sample does not match the selected model skeleton");
        samples.push_back(matrix(pose.world[weapon]) * XMMatrixInverse(nullptr, matrix(pose.world[camera])));
    }
    auto positionError = [](const XMMATRIX &x, const XMMATRIX &y) {
        return XMVectorGetX(XMVector3Length(XMVectorSubtract(x.r[3], y.r[3])));
    };
    auto rotationError = [](const XMMATRIX &x, const XMMATRIX &y) {
        float error = 0;
        for (int i = 0; i < 3; ++i)
            error = std::max(error, XMVectorGetX(XMVector3Length(
                                        XMVectorSubtract(XMVector3Normalize(x.r[i]), XMVector3Normalize(y.r[i])))));
        return error;
    };
    const float pos = positionError(samples.front(), samples.back()),
                rot = rotationError(samples.front(), samples.back());
    if (!std::isfinite(pos) || !std::isfinite(rot) || (pos < 0.001f && rot < 0.001f))
    {
        result.source = "Animation endpoints: no meaningful endpoint displacement";
        return result;
    }
    const float posTolerance = std::max(0.001f, pos * tolerance * 0.01f),
                rotTolerance = std::max(0.001f, rot * tolerance * 0.01f);
    int arrival = steps;
    for (int i = steps - 1; i >= 1; --i)
    {
        const float pe = positionError(samples[i], samples.back()), re = rotationError(samples[i], samples.back());
        if (!std::isfinite(pe) || !std::isfinite(re) || pe > posTolerance || re > rotTolerance)
            break;
        arrival = i;
    }
    result.seconds = static_cast<float>(arrival) * (info.frames - 1) / (steps * info.fps);
    result.source = std::format("Motion settling ({:.1f}% tolerance): {}", tolerance, model.bones[weapon].name);
    return result;
}

inline AdsMotion EstimateAdsMotion(const ModelPreview &model, const AnimationClip &clip, int trackingBone,
                                   float tolerance)
{
    return EstimateAdsMotion(
        model, animation_info(clip), [&](double seconds) { return sample_animation(clip, seconds, false); },
        trackingBone, tolerance);
}
}
