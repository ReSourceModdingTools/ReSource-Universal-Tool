#pragma once
#include "formats/animation_preview.hpp"
namespace rsr
{
struct DatapointBoneSample
{
    AnimationTransform transform;
    std::size_t consumed = 0;
};
// Payload excludes the native 2-byte declared bone record header. Values are
// bone-local offsets; non-delta rest orientation/translation is applied below.
DatapointBoneSample decode_datapoint_bone(std::span<const std::uint8_t> payload, unsigned bone_flags,
                                          unsigned section_frames, float local_frame);
std::vector<AnimationTransform> sample_datapoint_block(std::span<const std::uint8_t> block,
                                                       std::span<const AnimationTransform> bind,
                                                       unsigned section_frames, float local_frame, bool delta,
                                                       unsigned flag_width = 4);
void test_datapoint_animation();
void test_datapoint_runtime();
}
