#pragma once
#include "animation_preview.hpp"
#include "animation_composition.hpp"
#include "preview_settings.hpp"
namespace rsr
{
struct LooseAnimation
{
    fs::path path;
    AnimationInfo info;
    std::string blocker;
};
struct LoosePreview
{
    PreviewDescriptor descriptor;
    std::shared_ptr<const ModelPreview> model, rig, hands;
    std::vector<LooseAnimation> animations;
    std::shared_ptr<const AnimationClip> selected, base;
    std::shared_ptr<const AnimationComposition> prepared_composition;
    std::vector<std::shared_ptr<const AnimationClip>> variants, base_variants;
    fs::path selected_path, base_path;
    std::vector<std::string> warnings;
};
std::shared_ptr<const ModelPreview> load_loose_model(const fs::path &rmdl);
std::shared_ptr<const ModelPreview> load_loose_rig(const fs::path &rrig);
std::shared_ptr<const AnimationClip> load_loose_animation(const fs::path &rseq, const ModelPreview &source_rig,
                                                          const ModelPreview &target, unsigned blend = 0);
std::vector<LooseAnimation> enumerate_loose_animations(const fs::path &file_or_folder);
// Reuses the authored restore facade and reads each chosen RSEQ only once.
AnimationComposition prepare_loose_animation_composition(const PreviewSettings &, std::span<const LooseAnimation>,
                                                         const ModelPreview &source_rig, const ModelPreview &target,
                                                         std::span<const std::uint8_t> studio_pose_metadata = {});
// Exact authored layout opt-in only; files never acquire invented RPAK GUIDs.
LoosePreview load_loose_preview(const PreviewDescriptor &);
// The one layout load_loose_preview accepts; builders write it into new loose descriptors.
inline constexpr const char *loose_preview_layout = "rmdl-v8-vg-rev1-rseq-v7";
// What the loose readers above accept, in plain words, derived from their checks.
inline constexpr const char *loose_preview_format_support =
    "Model: RMDL with its VG companion (VG revision 1, Season 3 4 KiB padding accepted). "
    "Rig: complete classic IDST54 Studio RRIG; without a rig the model's own skeleton is used. "
    "Animations: RSEQ files in a folder (searched recursively) or a single RSEQ. "
    "Hands: any loose RMDL the model reader accepts. Other layouts report an error. "
    "Loaded RPAKs use the version-aware package readers.";
// Export folder that holds a loose model's mdl tree (the parent of its nearest "mdl" folder), else the model's folder.
fs::path loose_export_root(const fs::path &rmdl);
// Related files of a loose model: rigs named by its .rson, else RRIGs under the export root with the model's stem;
// the animation folder is a folder beside the chosen rig named after it that holds RSEQ files.
struct LooseRelated
{
    fs::path root, rig, animations;
    std::vector<fs::path> rigs; // every candidate; rig is set only when exactly 1 was found
};
LooseRelated find_loose_related(const fs::path &rmdl);
fs::path find_loose_animation_folder(const fs::path &rrig);
// Opens every input with the same readers load_loose_preview uses; throws the first blocker,
// otherwise returns a plain summary (sequence count and per-file blockers).
std::string check_loose_preview(const PreviewDescriptor &);
}
