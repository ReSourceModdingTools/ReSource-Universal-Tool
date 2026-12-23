#pragma once
#include <map>
#include "animation_preview.hpp"
namespace rsr
{
struct BlenderTransferAsset
{
    std::string name;
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const AnimationClip> animation;      // null exports model/reference
    std::shared_ptr<const AnimationClip> base_animation; // required to bake additive clips
    // Per-asset overrides of the transfer options. bodies: bodypart -> bodymodel; absent parts use 0.
    std::optional<std::map<unsigned, unsigned>> bodies{};
    std::optional<unsigned> lod{}, skin{};
};
enum class BlenderFormat
{
    smd,
    cast
};
struct BlenderTransferOptions
{
    bool rotate_x_90 = false;
    unsigned lod = 0, skin = 0;
    std::optional<unsigned> bodypart, bodymodel;
    BlenderFormat format = BlenderFormat::smd;
    bool bake_delta_reference = false, merge_weapon = true;
};
struct BlenderTransfer
{
    fs::path directory;
    std::size_t files = 0;
    std::vector<std::string> warnings;
    BlenderFormat format = BlenderFormat::smd;
};
// Original SMD serialization uses the already decoded native model/animation
// core. Existing Blender Source Tools remains an optional user-owned importer.
ExportResult export_blender_smd(const BlenderTransferAsset &, BlenderTransferOptions = {});
BlenderTransfer prepare_blender_transfer(const fs::path &fresh_directory, std::span<const BlenderTransferAsset>,
                                         BlenderTransferOptions = {});
// The exact authored Alpha import CLI; probe=true uses background mode and
// returns a process ID, while the caller observes probe-result.json.
std::uint32_t launch_blender_transfer(const fs::path &user_executable, const BlenderTransfer &, bool probe = false,
                                      const fs::path &connection_directory = {});
BlenderTransfer prepare_blender_probe(const fs::path &fresh_directory, BlenderFormat);
struct BlenderConnectionStatus
{
    bool open = false;
    fs::path inbox;
};
BlenderConnectionStatus blender_connection_status(const fs::path &user_executable, const fs::path &directory);
BlenderConnectionStatus ensure_blender_connection(const fs::path &user_executable, const fs::path &directory);
void install_blender_connection(const fs::path &directory);
void install_blender_startup(const fs::path &user_executable, const fs::path &directory);
// Asks an already-open Blender (by process id) to load the receiver; no focus or input.
// False if its interpreter refused.
bool request_blender_connection(std::uint32_t pid, const fs::path &directory);
std::uint32_t launch_blender_connection(const fs::path &user_executable, const fs::path &directory);
std::vector<fs::path> blender_connection_inboxes(const fs::path &directory, const fs::path &user_executable);
void queue_blender_transfer(const fs::path &inbox, const BlenderTransfer &);
}
