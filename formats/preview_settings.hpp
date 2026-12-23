#pragma once
#include "foundation/core.hpp"
#include <array>
#include <map>
#include <optional>
namespace rsr
{
struct PreviewSequenceSettings
{
    std::string name;
    std::uint64_t guid = 0;
    int index = -1, variant = 0;
};
// Optional fields retain the distinction between an explicit saved override and
// an absent setting. Names/units follow authored Alpha .rpreview settings.
struct PreviewSettings
{
    std::optional<bool> free_roam, playing, looping, base_chosen, pose_blending, animation_audio, show_hands;
    std::optional<float> free_roam_speed, frame, base_frame, additive_weight, playback_speed, animation_audio_volume;
    std::optional<std::string> animation_audio_folder;
    std::optional<std::array<float, 5>> free_roam_pose; // XYZ, yaw, pitch (radians)
    std::optional<std::array<float, 4>> orbit;          // pitch, yaw, roll, distance
    std::optional<PreviewSequenceSettings> sequence, base_animation;
    std::optional<std::uint64_t> skin, bodypart, lod, hands_skin;
    std::optional<std::vector<std::uint64_t>> bodygroups;
    std::map<std::string, float> pose_parameters;
    // Preserve unrelated authored settings (ADS, lighting, audio, config, etc.)
    // as validated raw JSON rather than silently resetting them on a round trip.
    std::map<std::string, std::string> additional_fields;
};
struct PreviewDescriptor
{
    std::string layout = "loaded-rpaks";
    std::uint64_t model_guid = 0, rig_guid = 0, hands_guid = 0;
    std::vector<fs::path> packages;
    fs::path model, rig, animations, asset_root, hands, hands_asset_root;
    std::optional<bool> first_person;
    PreviewSettings settings;
    std::map<std::string, std::string> additional_fields;
};
PreviewDescriptor parse_preview_descriptor(std::string_view json, const fs::path &descriptor_path = {});
std::string serialize_preview_descriptor(const PreviewDescriptor &, const fs::path &descriptor_path = {});
PreviewDescriptor load_preview_descriptor(const fs::path &);
void save_preview_descriptor(const fs::path &, const PreviewDescriptor &);
// Resolve by actual GUID when present, otherwise exact name; a saved index is
// only a shortcut and must still match. Caller separately verifies sampleability.
int find_preview_sequence(const PreviewSequenceSettings &, std::span<const PreviewSequenceSettings> available);
}
