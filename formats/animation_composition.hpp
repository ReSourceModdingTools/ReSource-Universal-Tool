#pragma once
#include "formats/animation_preview.hpp"
#include "formats/preview_settings.hpp"
#include <functional>
namespace rsr
{
// Glue for the authored Alpha selected-base/pose-grid/shared-clock contract.
// Clips must already be bound to the same selected model; this is not a decoder.
struct AnimationComposition
{
    std::vector<std::shared_ptr<const AnimationClip>> variants, base_variants;
    std::optional<PreviewSequenceSettings> sequence, base_animation;
    unsigned variant = 0, base_variant = 0;
    float frame = 0, base_frame = 0, additive_weight = 1, playback_speed = 1;
    bool playing = false, looping = true, pose_blending = false, base_chosen = false, restore_frame = false;
    std::vector<float> pose_parameters;
    std::vector<std::string> warnings;
    // Autolayer + IK simulation (load_animation_simulation for the selected sequence, with the chosen base as its
    // second slot). On by default; `simulate = false` previews the stored clip alone.
    std::shared_ptr<const AnimationSimulation> simulation;
    bool simulate = true;
};
using AnimationCompositionResolver = std::function<std::vector<std::shared_ptr<const AnimationClip>>(
    const PreviewSequenceSettings &, bool require_nonadditive)>;
const AnimationInfo &animation_composition_timeline(const AnimationComposition &);
// `state` (optional) receives the evaluated layers (weights, cycles) and IK rules (weights, applied) of this sample.
AnimationPose sample_animation_composition(const AnimationComposition &, AnimationSimulationState *state = nullptr);
// Readouts without posing: active autolayers with weights and IK rules at the composition's current frame.
std::vector<AnimationLayerState> animation_autolayer_state(const AnimationComposition &);
std::vector<AnimationIkRuleState> animation_ik_state(const AnimationComposition &);
void advance_animation_composition(AnimationComposition &, double elapsed_seconds);
AnimationComposition restore_animation_composition(const PreviewSettings &, const AnimationCompositionResolver &);
// Updates only animation fields, preserving camera/material/ADS/audio settings.
void capture_animation_composition(PreviewSettings &, const AnimationComposition &);
}
