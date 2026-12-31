#pragma once
#include "formats/model_preview.hpp"
namespace rsr
{
struct AnimationInfo
{
    std::string name, activity;
    // The selected blend's own animation-descriptor name (empty when the descriptor stores none).
    std::string clip;
    unsigned frames = 0, blends = 0, bones = 0;
    float fps = 0;
    double duration = 0;
    bool looping = false, delta = false;
    // Stored sequence and animation-descriptor flags, the sequence's blend grid size per axis, and its event and
    // autolayer counts, read from the sequence's own header.
    std::uint32_t sequence_flags = 0, animation_flags = 0;
    std::array<unsigned, 2> grid{1, 1};
    unsigned events = 0, autolayers = 0;
    std::vector<std::string> warnings;
};
// Studio sequence/animation flag names (studio.h bit definitions); unknown bits are named by value.
std::vector<std::string> animation_flag_names(std::uint32_t flags);
// Additive when the sequence or its descriptor carries the delta flag.
inline bool animation_additive(const AnimationInfo &info)
{
    return info.delta || (info.sequence_flags & 4) != 0;
}
// Neutral additive (delta + all-zeros) descriptor.
inline bool animation_neutral(const AnimationInfo &info)
{
    return (info.animation_flags & 0x24) == 0x24;
}
struct AnimationTransform
{
    PreviewVec3 position{}, scale{1, 1, 1};
    std::array<float, 4> rotation{0, 0, 0, 1};
};
struct AnimationPose
{
    std::vector<AnimationTransform> local;
    std::vector<PreviewMatrix> world, skinning;
    double time = 0;
};
struct AnimationPoseParameter
{
    std::string name;
    std::uint32_t flags = 0;
    float start = 0, end = 0, loop = 0;
};
struct AnimationBlendAxis
{
    unsigned count = 1;
    int parameter = -1;
    float start = 0, end = 0;
    std::string name;
    std::vector<float> keys;
};
struct AnimationBlendGrid
{
    std::array<AnimationBlendAxis, 2> axes;
};
struct AnimationAutolayerReference
{
    std::uint64_t sequence_guid = 0;
    int sequence_index = -1, pose = -1;
    std::uint32_t flags = 0;
    float start = 0, peak = 0, tail = 0, end = 0;
};
struct AnimationEvent
{
    float cycle = 0;
    std::uint32_t event = 0, type = 0;
    std::string name, options;
};
struct AnimationOriginSample
{
    PreviewVec3 position{};
    float yaw_degrees = 0;
    bool present = false;
};
struct AnimationNoInterpRange
{
    unsigned first = 0, last = 0;
};
class AnimationClip;
struct StudioAnimationEntry
{
    unsigned index = 0;
    AnimationInfo info;
    std::string blocker;
};
// Direct embedded TF1 IDST52 / TF2 IDST53 sequence playback, retaining native bone tracks.
std::vector<StudioAnimationEntry> inspect_studio_animations(std::span<const std::uint8_t> mdl);
std::shared_ptr<const AnimationClip> load_studio_animation(std::span<const std::uint8_t> mdl, const ModelPreview &,
                                                           unsigned sequence, unsigned blend = 0);
AnimationOriginSample sample_animation_origin(const AnimationClip &, double seconds, bool loop = true);
std::vector<AnimationNoInterpRange> animation_no_interp_ranges(const AnimationClip &);
AnimationInfo inspect_animation(std::span<const std::uint8_t> rseq, unsigned blend = 0);
AnimationInfo inspect_animation(const Package &, const Asset &, unsigned blend = 0);
// Header-only sequence description (no track decoding); `rig_bones` resolves shared compact weights.
AnimationInfo inspect_sequence_header(const Package &, const Asset &, unsigned rig_bones);
AnimationInfo inspect_animation(std::span<const Package> loaded, const Package &, const Asset &,
                                const ModelPreview &selected_model, unsigned blend = 0);
std::shared_ptr<const AnimationClip> load_animation(std::span<const std::uint8_t> rseq, const ModelPreview &skeleton,
                                                    unsigned blend = 0);
std::shared_ptr<const AnimationClip> load_animation(const Package &, const Asset &, const ModelPreview &skeleton,
                                                    unsigned blend = 0);
std::shared_ptr<const AnimationClip> load_animation(std::span<const Package> loaded, const Package &, const Asset &,
                                                    const ModelPreview &, unsigned blend = 0);
ModelPreview preview_rig(const Package &, const Asset &);
const AnimationInfo &animation_info(const AnimationClip &);
// The frames that the game can show and when it shows each: a clip of 0 frames per second stays on its first one.
unsigned shown_frames(const AnimationInfo &);
double shown_frame_time(const AnimationInfo &, std::size_t frame);
bool animation_same_source_rig(const AnimationClip &, const AnimationClip &);
AnimationPose animation_reference_pose(const AnimationClip &);
std::vector<AnimationEvent> animation_events(const AnimationClip &);
// The events of a packed sequence from its header alone: no skeleton, no tracks. cycle is as stored and may not be finite.
std::vector<AnimationEvent> sequence_events(const Package &, const Asset &);
// The name the game looks an ASEQ up by, which can differ from its asset name.
std::string sequence_label(const Package &, const Asset &);
// Stored autolayer references; executed by apply_animation_autolayers (see load_animation_simulation).
std::vector<AnimationAutolayerReference> animation_autolayers(const AnimationClip &);
const std::vector<AnimationPoseParameter> &animation_pose_parameters(const AnimationClip &);
// Attach declared classic Studio54 rig pose metadata to an already decoded RSEQ.
std::shared_ptr<const AnimationClip> animation_with_studio_pose_parameters(const AnimationClip &,
                                                                           std::span<const std::uint8_t> studio);
// Explicit companion binding, reusing Alpha's case-insensitive source-rig map.
// Bind once per companion selection; sample both clips with the same clock.
std::shared_ptr<const AnimationClip> bind_animation_model(const AnimationClip &, const ModelPreview &companion);
// Bones of the bound model that the clip animates (remap entries >= 0), as RSX-Alpha counts "Animated bone matches".
std::size_t animation_matched_bones(const AnimationClip &);
std::vector<PreviewAttachment> posed_attachments(const ModelPreview &, const AnimationPose &);
// Declared MDL sequence lists and referenced loaded ARIG libraries; no name/rig-size guessing.
std::vector<std::uint64_t> model_animation_guids(const Package &, const Asset &);
std::vector<std::uint64_t> model_animation_guids(std::span<const Package> loaded, const Package &, const Asset &);
// The pose carries the movement of the clip (sample_animation_origin); without movement the model stays in place.
AnimationPose sample_animation(const AnimationClip &, double seconds, bool loop = true, bool movement = true);
AnimationBlendGrid animation_blend_grid(const AnimationClip &);
unsigned animation_timeline_variant(std::span<const std::shared_ptr<const AnimationClip>>, unsigned selected);
// Uniform or native nonuniform pose grids. Load variants once; all corners share cycle.
AnimationPose sample_animation_grid(std::span<const std::shared_ptr<const AnimationClip>> variants,
                                    const std::array<float, 2> &parameter_values, double cycle,
                                    const AnimationPose *base = nullptr, float additive_weight = 1);
AnimationPose sample_animation_additive(const AnimationClip &, double seconds, const AnimationPose &base, float weight,
                                        bool loop = true, bool movement = true);
// CPU reference skinning; GPU callers can upload AnimationPose::skinning instead.
ModelPreview skin_model_preview(const ModelPreview &bind, const AnimationPose &);

// ---- Native IK rule / lock records (studio.h mstudioikrule_t, r5 mstudioikrule_v8_t / _v16_t) ----
// Source IK rule types (studio.h IK_SELF..IK_UNLATCH).
enum AnimationIkRuleType : int
{
    animation_ik_self = 1,
    animation_ik_world = 2,
    animation_ik_ground = 3,
    animation_ik_release = 4,
    animation_ik_attachment = 5,
    animation_ik_unlatch = 6
};
struct AnimationIkRule
{
    int type = 0, chain = -1, bone = -1, slot = -1, first_frame = 0;
    float height = 0, radius = 0, floor = 0, end_height = 0;
    float start = 0, peak = 0, tail = 0, end = 0, contact = 0, drop = 0, top = 0;
    PreviewVec3 position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    std::string attachment;
    // Per-frame target samples decoded from the rule's raw or compressed error stream, starting at the rule's
    // influence start; empty when the rule stores only its static position/rotation.
    std::vector<AnimationTransform> error;
    // False when the stream carries no usable rotation channels (S3 retail streams keep position only).
    bool error_rotation = false;
    // Built-in static rule (compact ikruleindex 3/5) rather than stored records.
    bool builtin = false;
    std::string note;
};
struct AnimationIkLock
{
    unsigned chain = 0;
    float position = 0, rotation = 0;
    int flags = 0;
};
const char *animation_ik_rule_type_name(int type);
// Rules of the clip's selected blend descriptor, and the sequence's IK locks.
std::vector<AnimationIkRule> animation_ik_rules(const AnimationClip &);
std::vector<AnimationIkLock> animation_ik_locks(const AnimationClip &);
// Source-SDK Studio_IKRuleWeight (smoothstep ramp, wrapped end > 1); also yields the error-stream sample position.
float animation_ik_rule_weight(const AnimationIkRule &, const AnimationInfo &, double cycle, double *error_frame = nullptr);
// Target-space helpers shared by the simulation (target = bound/display skeleton).
const std::vector<PreviewBone> &animation_target_skeleton(const AnimationClip &);
std::vector<float> animation_target_weights(const AnimationClip &);
int animation_target_bone(const AnimationClip &, int source_bone);
// Recomputes world/skinning from AnimationPose::local for the clip's target skeleton.
AnimationPose animation_compose_pose(const AnimationClip &, AnimationPose local);
// Sequence identity: RPAK sequence GUID (0 for embedded), embedded IDST52/53 sequence index (-1 for RPAK).
std::uint64_t animation_sequence_guid(const AnimationClip &);
int animation_studio_sequence_index(const AnimationClip &);
// Embedded IDST52/53 source bytes for studio clips (empty for RPAK clips).
std::span<const std::uint8_t> animation_studio_source(const AnimationClip &);
// Another sequence of the same embedded IDST52/53 model, bound exactly like `sibling` (shared source bytes).
std::shared_ptr<const AnimationClip> load_studio_sibling_animation(const AnimationClip &sibling, unsigned sequence,
                                                                   unsigned blend = 0);

// ---- Autolayer + IK simulation (Source AccumulatePose / AddSequenceLayers / AddLocalLayers / CIKContext) ----
struct AnimationIkChainBinding
{
    std::string name;
    // Target-skeleton bones of links 0..2 (thigh, knee, foot); -1 when the link is not present in the target.
    std::array<int, 3> bones{-1, -1, -1};
    PreviewVec3 knee{};
    bool usable = false;
};
struct AnimationSimulationSequence
{
    std::string name;
    std::uint64_t guid = 0;
    int studio_index = -1;
    std::uint32_t sequence_flags = 0;
    std::vector<std::shared_ptr<const AnimationClip>> variants; // empty for the root (composition supplies it)
    std::vector<AnimationAutolayerReference> autolayers;
    std::vector<int> layer_targets; // per autolayer: index into AnimationSimulation::sequences, -1 unresolved
    std::vector<std::string> layer_blockers;
    std::vector<AnimationIkRule> ik_rules;
    std::vector<AnimationIkLock> ik_locks;
    std::string blocker;
};
struct AnimationSimulation
{
    std::vector<AnimationSimulationSequence> sequences; // [0] = selected sequence, [1] = base (when given)
    std::vector<AnimationIkChainBinding> chains;
    std::vector<PreviewAttachment> attachments; // bone fields index the target skeleton
    std::vector<std::string> warnings;
};
struct AnimationLayerState
{
    std::string name, parent;
    unsigned depth = 0;
    std::uint32_t flags = 0;
    float weight = 0, cycle = 0;
    bool active = false;
    std::string note;
};
struct AnimationIkRuleState
{
    std::string sequence, chain, type, attachment;
    int slot = -1;
    float weight = 0;
    bool active = false, applied = false;
    std::string note;
};
struct AnimationSimulationState
{
    std::vector<AnimationLayerState> layers;
    std::vector<AnimationIkRuleState> rules;
    std::vector<std::string> warnings;
};
// Resolves the selected (and optional base) sequence's autolayers recursively through the same sources the
// preview loads from: embedded studio sequences by index, RPAK sequences by GUID in `loaded`, bound to `rig`
// like load_animation. IK chains come from the model/rig metadata. Unresolvable layers are kept with a blocker.
std::shared_ptr<const AnimationSimulation> load_animation_simulation(std::span<const Package> loaded,
                                                                     const AnimationClip &selected,
                                                                     const ModelPreview &rig,
                                                                     const AnimationClip *base = nullptr);
struct AnimationSimulationFrame
{
    double cycle = 0, seconds = 0;
    std::span<const float> pose_parameters;
    float weight = 1;
};
struct AnimationActiveIkRule
{
    const AnimationSimulationSequence *sequence = nullptr;
    const AnimationClip *clip = nullptr;
    unsigned rule = 0;
    float weight = 0;
    double cycle = 0;
    std::size_t state = SIZE_MAX; // index into AnimationSimulationResult::state.rules
};
struct AnimationSimulationResult
{
    std::vector<AnimationActiveIkRule> rules;
    AnimationSimulationState state;
};
// Adds sequence `slot`'s local and non-local autolayers (recursively) onto `pose` and collects IK rules
// (including the slot's own). With `pose == nullptr` only weights/cycles/rules are evaluated (readouts).
void apply_animation_autolayers(const AnimationSimulation &, unsigned slot, const AnimationClip &anchor,
                                AnimationPose *pose, const AnimationSimulationFrame &, AnimationSimulationResult &);
// Applies the collected IK locks and rules on the simulation's IK chains (Source CIKContext::SolveDependencies +
// Studio_SolveIK, 2-bone). World/ground/attachment targets are entity-relative and are carried by the stored root
// movement of `timeline` at `seconds` (the preview re-applies root motion to the root bone).
AnimationPose solve_animation_ik(const AnimationSimulation &, const AnimationClip &anchor, AnimationPose pose,
                                 AnimationSimulationResult &, const AnimationClip *timeline = nullptr,
                                 double seconds = 0);
void test_animation_preview();
void test_later_animation_profiles();
void test_compact_animation_profiles();
void test_compact_section_animation();
void test_asqd_animation_playback();
void test_animation_auxiliary_tracks();
}
