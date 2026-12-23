#pragma once
// Classifies a material's original game vertex shader for vertex displacement (S3 has no wind
// system: every animated vertex samples vertexDisplacementTexture with CBufUberStatic UV records).
#include "engine/model_material.hpp"
#include <array>
#include <span>
#include <string>

namespace rsr
{
// Fills out (enabled=true) when the VS is a supported displacement layout. vs_slots receives the
// VS texture bind points of vertexDisplacementTexture, uvDistortionTexture, uvDistortion2Texture
// (-1 when absent). Unknown layouts return false with a reason in why; plain VS return false with
// why empty.
bool reflect_native_displacement(std::span<const std::uint8_t> vs_code, NativeDisplacement &out,
                                 std::array<int, 3> &vs_slots, std::string &why);
}
