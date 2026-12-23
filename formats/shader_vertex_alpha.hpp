#pragma once
// How a material's own shaders turn the vertex colour's alpha (COLOR.a) into the opacity it draws with.
#include "foundation/core.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
namespace rsr
{
enum class VertexAlphaOpacity
{
    Unused, // opacity does not depend on the vertex alpha
    Rises,  // more alpha, more opaque
    Falls,  // more alpha, more transparent: the blend-to-transparent shaders
    Unknown // the shaders use the alpha in a way that has no single direction
};
// Follows COLOR.a through the arithmetic of the vertex shader, the interpolants and the pixel shader to the alpha of
// the first render target. Constants and texture values are taken as positive, as coverage masks and material scales
// are. Throws when a shader cannot be read.
VertexAlphaOpacity vertex_alpha_opacity(const Bytes &vertex_shader, const Bytes &pixel_shader);
// Whether a shader can drop pixels (cutouts). Throws when it cannot be read.
bool shader_discards(const Bytes &pixel_shader);
// A number a shader works with: written in it, or a float of one of its constant buffers.
struct ShaderFloat
{
    std::optional<float> value; // written in the shader
    std::string buffer;         // else the name of the constant buffer, in lower case
    unsigned offset{};          // and the byte offset in it
};
// Every reference a shader drops pixels by, in the order it tests them: a pixel below one is dropped. Empty when it
// drops none, or by something else than a limit (a dither pattern, a clip plane). Throws when it cannot be read.
std::vector<ShaderFloat> discard_references(const Bytes &pixel_shader);
// How a pixel shader makes 1 texture coordinate from the mesh's: uv . scale, moved by offset when that stands still.
struct TextureAxis
{
    std::array<ShaderFloat, 2> scale;
    std::optional<ShaderFloat> offset;
};
// The coordinates a shader reads the texture of a slot at. Empty when it takes them from the mesh as they are, or makes
// them in a way that is no such product. Throws when the shader cannot be read.
std::optional<std::array<TextureAxis, 2>> texture_placement(const Bytes &pixel_shader, unsigned texture_slot);
// The vertex alpha at which a surface nobody painted is drawn in full.
constexpr std::uint8_t unpainted_vertex_alpha(VertexAlphaOpacity opacity)
{
    return opacity == VertexAlphaOpacity::Falls ? 0 : 255;
}
}
