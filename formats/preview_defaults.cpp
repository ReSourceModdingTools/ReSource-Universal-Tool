// Directly adapted from our authored ModelPreview_StartDraw in the saved Alpha
// source (default-draw and final viewmodel-prefix update). No stock parser used.
#include "formats/preview_defaults.hpp"
#include <cmath>
#include <set>
namespace rsr
{
std::vector<std::size_t> initial_draw_candidates(std::string_view, std::span<const PreviewDrawCandidate> clips)
{
    // Exact draw activity first, then its suffixed variants (e.g. a first-draw activity), in model order.
    std::vector<std::pair<int, std::size_t>> ranked;
    std::set<std::size_t> sequences;
    for (std::size_t i = 0; i < clips.size(); ++i)
    {
        const auto &clip = clips[i];
        if (!clip.sampleable || clip.additive || clip.frames < 2 || !std::isfinite(clip.fps) || clip.fps <= 0 ||
            sequences.contains(clip.sequence))
            continue;
        const auto activity = lower(clip.activity);
        if (!activity.starts_with(kViewmodelDrawActivity))
            continue;
        ranked.emplace_back(activity == kViewmodelDrawActivity ? 0 : 1, i);
        sequences.insert(clip.sequence);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::size_t> result;
    result.reserve(ranked.size());
    for (auto [score, index] : ranked)
    {
        (void)score;
        result.push_back(index);
    }
    return result;
}
std::optional<PreviewDrawChoice> choose_initial_draw(std::string_view model_name,
                                                     std::span<const PreviewDrawCandidate> clips)
{
    const auto ranked = initial_draw_candidates(model_name, clips);
    if (ranked.empty())
        return {};
    const auto &clip = clips[ranked.front()];
    return PreviewDrawChoice{clip.sequence, clip.variant, 0, true, false, true};
}
}
