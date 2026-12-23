#pragma once
// Read-only export of ReBuild's viewport shader source and vertex record layout, so other
// renderers (material preview) can drive map::NativeVertexStages exactly like the map viewport.
#include <d3d11.h>
#include <span>
#include <string>
namespace rsr
{
// Full HLSL of the map viewport (shadow receiver + Camera b0, In/InstIn/Out, vs/vsinstanced/ps).
const std::string &map_viewport_shader_source();
// Vertex record: 16 floats (64 bytes). position [0..2], color [3..5], selected [6], normal [7..9],
// uv [10..11], weights [12..15]. Element 6 is the NativeTangent stream at map::kNativeTangentSlot.
constexpr unsigned kMapViewportVertexFloats = 16;
std::span<const D3D11_INPUT_ELEMENT_DESC> map_viewport_vertex_layout();
}
