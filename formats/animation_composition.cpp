// Direct facade adaptation of our authored Alpha preview_settings.inl
// RestorePreviewSettings/WriteSequenceChoice and selected-base/pose-grid glue.
// No stock decoder or second animation sampler is incorporated.
#include "formats/animation_composition.hpp"
#include <algorithm>
#include <cmath>
namespace rsr
{
namespace
{
[[noreturn]] void bad(std::string_view s)
{
    throw Error("animation composition: " + std::string(s));
}
const AnimationClip &selected(const AnimationComposition &s)
{
    if (s.variant >= s.variants.size() || !s.variants[s.variant])
        bad("selected variant is unavailable");
    return *s.variants[s.variant];
}
unsigned timeline(const AnimationComposition &s)
{
    (void)selected(s);
    return s.pose_blending && s.variants.size() > 1 ? animation_timeline_variant(s.variants, s.variant) : s.variant;
}
std::array<float, 2> axes(const AnimationClip &clip, const std::vector<float> &parameters)
{
    const auto grid = animation_blend_grid(clip);
    std::array<float, 2> values{};
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        const auto &a = grid.axes[axis];
        values[axis] = a.parameter >= 0 && std::size_t(a.parameter) < parameters.size()
                           ? parameters[a.parameter]
                           : std::clamp(0.f, std::min(a.start, a.end), std::max(a.start, a.end));
    }
    return values;
}
void initialize_parameters(AnimationComposition &s)
{
    const auto &clip = selected(s);
    const auto &metadata = animation_pose_parameters(clip);
    s.pose_parameters.clear();
    for (const auto &p : metadata)
        s.pose_parameters.push_back(std::clamp(0.f, std::min(p.start, p.end), std::max(p.start, p.end)));
    if (s.pose_blending && s.variants.size() > 1)
    {
        const auto grid = animation_blend_grid(clip);
        for (const auto &a : grid.axes)
            if (a.count > 1)
            {
                if (a.parameter < 0 || a.parameter >= 4096)
                    bad("invalid pose parameter mapping");
                if (std::size_t(a.parameter) >= s.pose_parameters.size())
                    s.pose_parameters.resize(std::size_t(a.parameter) + 1);
                s.pose_parameters[a.parameter] = std::clamp(0.f, std::min(a.start, a.end), std::max(a.start, a.end));
            }
    }
}
float bounded(float value, float fallback, float low, float high)
{
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}
}
const AnimationInfo &animation_composition_timeline(const AnimationComposition &state)
{
    return animation_info(*state.variants.at(timeline(state)));
}
namespace
{
bool simulated(const AnimationComposition &s)
{
    return s.simulation && !s.simulation->sequences.empty();
}
bool simulated_base(const AnimationComposition &s)
{
    return simulated(s) && s.simulation->sequences.size() > 1 && s.base_variant < s.base_variants.size() &&
           s.base_variants[s.base_variant];
}
double composition_cycle(const AnimationComposition &s)
{
    const auto &info = animation_composition_timeline(s);
    return info.frames > 1 ? std::clamp(double(s.frame) / double(info.frames - 1), 0., 1.) : 0.;
}
// Simulation frame of the selected sequence: its layers ride on the selected (additive) weight.
AnimationSimulationFrame selected_frame(const AnimationComposition &s)
{
    const auto cycle = composition_cycle(s);
    return {cycle, cycle * animation_composition_timeline(s).duration, s.pose_parameters,
            animation_info(selected(s)).delta ? bounded(s.additive_weight, 1, 0, 1) : 1.f};
}
AnimationSimulationFrame base_simulation_frame(const AnimationComposition &s)
{
    const auto &info = animation_info(*s.base_variants[s.base_variant]);
    const double frame = bounded(s.base_frame, 0, 0, float(info.frames ? info.frames - 1 : 0));
    return {info.frames > 1 ? frame / (info.frames - 1) : 0., info.fps > 0 ? frame / info.fps : 0., s.pose_parameters,
            1.f};
}
template <class Body> void simulation_step(AnimationSimulationResult &result, Body &&body)
{
    try
    {
        body();
    }
    catch (const std::exception &e)
    {
        result.state.warnings.push_back(std::string("simulation: ") + e.what());
    }
}
}
AnimationPose sample_animation_composition(const AnimationComposition &s, AnimationSimulationState *state)
{
    const auto &clip = selected(s);
    const double cycle = composition_cycle(s);
    const bool grid = s.pose_blending && s.variants.size() > 1;
    const bool simulate = s.simulate && simulated(s);
    AnimationSimulationResult result;
    // Only additive samples consume a base: skip composing a reference pose
    // that a plain (non-additive) sample would discard.
    bool additive = !grid && animation_info(clip).delta;
    if (grid)
        for (const auto &variant : s.variants)
            additive |= variant && animation_info(*variant).delta;
    AnimationPose base;
    const bool has_base = s.base_variant < s.base_variants.size() && s.base_variants[s.base_variant];
    if (has_base && animation_info(*s.base_variants[s.base_variant]).delta)
        bad("selected base is additive");
    if (additive && !has_base)
        base = animation_reference_pose(clip);
    else if (additive)
    {
        const auto &b = *s.base_variants[s.base_variant];
        const auto &base_info = animation_info(b);
        const double base_frame = bounded(s.base_frame, 0, 0, float(base_info.frames ? base_info.frames - 1 : 0));
        if (s.pose_blending && s.base_variants.size() > 1 && animation_same_source_rig(clip, b))
        {
            base = sample_animation_grid(s.base_variants, axes(b, s.pose_parameters),
                                         base_info.frames > 1 ? base_frame / (base_info.frames - 1) : 0);
        }
        else
            base = sample_animation(b, base_info.fps > 0 ? base_frame / base_info.fps : 0, false);
        // The base sequence's own autolayers and IK rules (slot 1).
        if (simulate && simulated_base(s))
            simulation_step(result, [&] {
                auto layered = base;
                apply_animation_autolayers(*s.simulation, 1, b, &layered, base_simulation_frame(s), result);
                base = animation_compose_pose(b, std::move(layered));
            });
    }
    AnimationPose pose;
    if (grid)
        pose = sample_animation_grid(s.variants, axes(clip, s.pose_parameters), cycle, &base,
                                     bounded(s.additive_weight, 1, 0, 1));
    else
    {
        const auto &selected_info = animation_info(clip);
        const double time = cycle * selected_info.duration;
        pose = selected_info.delta ? sample_animation_additive(clip, time, base, bounded(s.additive_weight, 1, 0, 1), false)
                                   : sample_animation(clip, time, false);
    }
    if (simulate)
    {
        simulation_step(result, [&] {
            const auto frame = selected_frame(s);
            auto layered = pose;
            apply_animation_autolayers(*s.simulation, 0, clip, &layered, frame, result);
            layered = animation_compose_pose(clip, std::move(layered));
            pose = solve_animation_ik(*s.simulation, clip, std::move(layered), result, s.variants.at(timeline(s)).get(),
                                      frame.seconds);
        });
        if (state)
            for (const auto &w : s.simulation->warnings)
                result.state.warnings.push_back(w);
    }
    if (state)
        *state = std::move(result.state);
    return pose;
}
namespace
{
AnimationSimulationState dry_simulation(const AnimationComposition &s)
{
    AnimationSimulationResult result;
    if (!simulated(s) || s.variants.empty())
        return {};
    simulation_step(result, [&] {
        if (simulated_base(s))
            apply_animation_autolayers(*s.simulation, 1, *s.base_variants[s.base_variant], nullptr, base_simulation_frame(s),
                                       result);
        apply_animation_autolayers(*s.simulation, 0, selected(s), nullptr, selected_frame(s), result);
    });
    return std::move(result.state);
}
}
std::vector<AnimationLayerState> animation_autolayer_state(const AnimationComposition &s)
{
    return dry_simulation(s).layers;
}
std::vector<AnimationIkRuleState> animation_ik_state(const AnimationComposition &s)
{
    return dry_simulation(s).rules;
}
void advance_animation_composition(AnimationComposition &state, double elapsed)
{
    const auto &info = animation_composition_timeline(state);
    if (state.restore_frame)
    {
        state.restore_frame = false;
        elapsed = 0;
    }
    const float final_frame = float(info.frames ? info.frames - 1 : 0);
    if (state.playing && final_frame > 0 && std::isfinite(elapsed))
    {
        state.frame += float(std::max(0., elapsed) * info.fps * bounded(state.playback_speed, 1, .01f, 100));
        if (state.frame > final_frame)
        {
            state.frame = state.looping ? std::fmod(state.frame, final_frame) : final_frame;
            state.playing = state.looping;
        }
    }
    state.frame = bounded(state.frame, 0, 0, final_frame);
}
AnimationComposition restore_animation_composition(const PreviewSettings &saved,
                                                   const AnimationCompositionResolver &resolve)
{
    AnimationComposition s;
    s.sequence = saved.sequence;
    s.base_animation = saved.base_animation;
    s.variant = saved.sequence ? unsigned(saved.sequence->variant) : 0;
    s.base_variant = saved.base_animation ? unsigned(saved.base_animation->variant) : 0;
    s.base_chosen = saved.base_chosen.value_or(false) || bool(saved.base_animation);
    s.additive_weight = bounded(saved.additive_weight.value_or(1), 1, 0, 1);
    s.playback_speed = bounded(saved.playback_speed.value_or(1), 1, .01f, 100);
    s.looping = saved.looping.value_or(true);
    s.pose_blending = saved.pose_blending.value_or(false);
    if (saved.sequence)
        try
        {
            s.variants = resolve(*saved.sequence, false);
            if (s.variant >= s.variants.size() || !s.variants[s.variant])
                bad("saved sequence variant unavailable");
            try
            {
                initialize_parameters(s);
            }
            catch (const Error &e)
            {
                s.warnings.push_back(e.what());
                s.pose_blending = false;
                initialize_parameters(s);
            }
            const auto &metadata = animation_pose_parameters(selected(s));
            for (std::size_t i = 0; i < metadata.size(); ++i)
            {
                const auto &p = metadata[i];
                if (auto it = saved.pose_parameters.find(p.name); it != saved.pose_parameters.end())
                    s.pose_parameters[i] =
                        bounded(it->second, s.pose_parameters[i], std::min(p.start, p.end), std::max(p.start, p.end));
            }
            if (s.pose_blending && s.variants.size() > 1)
                (void)animation_blend_grid(selected(s));
            const auto &info = animation_composition_timeline(s);
            s.frame = bounded(saved.frame.value_or(0), 0, 0, float(info.frames ? info.frames - 1 : 0));
            s.playing = saved.playing.value_or(false);
            s.restore_frame = true;
        }
        catch (const std::exception &e)
        {
            s.warnings.push_back(e.what());
            s.variants.clear();
            s.playing = false;
        }
    if (saved.base_animation)
        try
        {
            s.base_variants = resolve(*saved.base_animation, true);
            if (s.base_variant >= s.base_variants.size() || !s.base_variants[s.base_variant] ||
                animation_info(*s.base_variants[s.base_variant]).delta)
                bad("saved non-additive base unavailable");
            const auto &info = animation_info(*s.base_variants[s.base_variant]);
            s.base_frame = bounded(saved.base_frame.value_or(0), 0, 0, float(info.frames ? info.frames - 1 : 0));
        }
        catch (const std::exception &e)
        {
            s.warnings.push_back(e.what());
            s.base_variants.clear();
        }
    return s;
}
void capture_animation_composition(PreviewSettings &saved, const AnimationComposition &s)
{
    saved.sequence = s.variants.empty() ? std::optional<PreviewSequenceSettings>{} : s.sequence;
    saved.base_animation = s.base_variants.empty() ? std::optional<PreviewSequenceSettings>{} : s.base_animation;
    if (saved.sequence)
        saved.sequence->variant = int(s.variant);
    if (saved.base_animation)
        saved.base_animation->variant = int(s.base_variant);
    saved.frame = s.frame;
    saved.base_frame = s.base_frame;
    saved.playing = s.playing;
    saved.looping = s.looping;
    saved.base_chosen = s.base_chosen;
    saved.pose_blending = s.pose_blending;
    saved.additive_weight = s.additive_weight;
    saved.playback_speed = s.playback_speed;
    saved.pose_parameters.clear();
    if (!s.variants.empty())
    {
        const auto &metadata = animation_pose_parameters(selected(s));
        for (std::size_t i = 0; i < metadata.size() && i < s.pose_parameters.size(); ++i)
            if (!metadata[i].name.empty() && std::isfinite(s.pose_parameters[i]))
                saved.pose_parameters[metadata[i].name] = s.pose_parameters[i];
    }
}
}
