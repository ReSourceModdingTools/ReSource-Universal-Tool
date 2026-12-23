#pragma once
#include "foundation/core.hpp"
#include <optional>
namespace rsr
{
struct PreviewDrawCandidate
{
    std::string name;
    std::size_t sequence = 0, variant = 0;
    bool sampleable = false, additive = false;
    unsigned frames = 0;
    float fps = 0;
    std::string activity; // sequence activity name from the model/RSEQ data (empty when absent)
};
struct PreviewDrawChoice
{
    std::size_t sequence = 0, variant = 0;
    double time = 0;
    bool playing = true, looping = false, hold_last_pose = true;
};
// Adapted from authored Alpha ModelPreview_StartDraw. Candidates are the clips whose
// sequence activity is the viewmodel draw activity; the model name is not consulted.
inline constexpr std::string_view kViewmodelDrawActivity = "act_vm_draw"; // Source/Apex activity enum name, lowercase
std::vector<std::size_t> initial_draw_candidates(std::string_view model_name, std::span<const PreviewDrawCandidate>);
std::optional<PreviewDrawChoice> choose_initial_draw(std::string_view model_name,
                                                     std::span<const PreviewDrawCandidate>);
}
