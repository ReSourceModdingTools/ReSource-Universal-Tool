#pragma once
#include "foundation/core.hpp"
#include "foundation/material_path.hpp"
#include <array>
#include <optional>
#include <span>
#include <utility>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>

namespace rsr
{
// Reflection of a material's original game pixel shader, for running it unchanged (native preview).
struct NativeShaderSignatureElement
{
    std::string semantic;
    unsigned index = 0, reg = 0, mask = 0, component = 0, system_value = 0;
};
struct NativeShaderVariable
{
    std::string name;
    unsigned offset = 0, rows = 0, columns = 0, elements = 0, type = 0;
};
struct NativeShaderBufferInfo
{
    std::string name;
    unsigned slot = 0, size = 0;
    std::vector<NativeShaderVariable> variables;
};
struct NativeShaderResourceInfo
{
    std::string name;
    unsigned slot = 0, type = 0, dimension = 0, stride = 0, return_type = 0;
};
// Engine-owned bindings (everything except the material textures and CBufUberStatic, which the binding supplies).
// Vertex displacement read by the material's original game VS (reflection-classified, see
// model_material_displacement.hpp). Offsets are CBufUberStatic byte offsets; the editor's generated VS
// reproduces the math from the same raw uber buffer (VS b13) and textures (VS t32..t34).
struct NativeDisplacement
{
    bool enabled = false, world_uv = false, normal_direction = false, vertex_alpha = false, matrix_uv = false,
         second_uv = false;
    unsigned disp_record = 0, dist_record = 0, distortion_maps = 0, scale_offset = 0, direction_offset = 0,
             dist1_offset = 0, dist2_offset = 0, uber_registers = 0;
    float max_extent = 0;
    std::string key;
};
struct NativeShaderInfo
{
    std::vector<NativeShaderSignatureElement> inputs;
    unsigned outputs = 0;
    std::vector<NativeShaderBufferInfo> buffers;
    std::vector<NativeShaderResourceInfo> resources, samplers;
    std::string key;
    NativeDisplacement displacement;
    // Reflection: the program reads engine time (c_gameTime*) or displaces vertices with it.
    bool time_driven = false;
};
// Values for a material parameter, by the name its shader gives it. Each is stored as the type the shader declares.
struct MaterialParameterValue
{
    std::string name;
    std::vector<double> values;
};
// Texture and parameter roles come from the loaded shader's reflection, never
// from a model path or a guessed material texture slot.
struct ModelMaterialBinding
{
    struct Impl;
    std::shared_ptr<const Impl> implementation;
    std::uint64_t guid = 0;
    std::string name, shader_family, blocker;
    std::vector<std::string> warnings;
    std::array<std::uint64_t, 4> texture_guids{}; // albedo, normal, emissive, gloss
    bool textured = false, normal_mapped = false, emissive = false, transparent = false, decal = false,
         additive = false;
    // The game shows the pattern SetCamo picks on it, in place of its texture in kMaterialCamoSlot.
    bool takes_camo = false;
    // Shader set has no pixel shader (retail draws it only in depth/shadow passes). shadow_only: a shadow-map caster
    // (depth_shadow) that retail never submits to the camera view, so it must not write main-view colour or depth.
    bool depth_only = false, shadow_only = false;
    // The editor/shadow PS clips albedo alpha (bind_map b4 options: textured and a cutoff >= 0); false = opaque caster.
    bool alpha_tested = false;
    // Retail alpha test in the depth prepass: the colour PS has no discard and the MATL's $depthPrepassMaterial PS
    // does. Game-shader draws then lay depth with this binding (its cut PS, colour writes off) and draw the colour PS
    // at equal depth. Null for every other material (no extra pass). Editor-shader draws clip with alpha_tested.
    std::shared_ptr<const ModelMaterialBinding> prepass;
    // Face culling from the material data (MATL rasterizer state / VMT $nocull); back faces when the data sets none.
    D3D11_CULL_MODE cull = D3D11_CULL_BACK;
    explicit operator bool() const { return implementation && blocker.empty(); }
    // The same material with this pattern in the camo slot, as the game draws it.
    // A material that takes no camo comes back unchanged; with by_name it shows the pattern where its shader reads its
    // detail texture, as the copy that a camo mask makes of it does.
    ModelMaterialBinding with_camo(ID3D11ShaderResourceView *pattern, bool by_name = false) const;
    // The same material with other textures (by material texture slot), parameters and culling, as it would draw once
    // it is packed that way. Its depth prepass is a material of its own and stays. Names and slots that the shader
    // doesn't read change nothing.
    ModelMaterialBinding with_override(ID3D11Device *device,
                                       std::span<const std::pair<unsigned, ID3D11ShaderResourceView *>> textures,
                                       std::span<const MaterialParameterValue> parameters,
                                       std::optional<D3D11_CULL_MODE> culling) const;
    // Binds t0..t3, s0 and b1 to the original model preview shader below.
    // The caller retains its view/bone b0 and owns depth/culling configuration.
    void bind(ID3D11DeviceContext *) const;
    // Map viewport keeps camera/lighting buffers independently; same immutable
    // texture/parameter binding with a caller-selected PS constant slot.
    void bind_map(ID3D11DeviceContext *, unsigned constant_slot = 4) const;
    // Independent four-texture terrain layer; does not change blend state or
    // overwrite base material bindings. Layers1..3 use t8..19, s3..5; layer0
    // uses t0..3/s0. Caller selects a distinct PS constant slot for each layer.
    void bind_map_layer(ID3D11DeviceContext *, unsigned layer, unsigned constant_slot) const;
    ID3D11ShaderResourceView *texture_view(unsigned role = 0) const;
    // The colour texture a surface without vertex paint shows, for flat pictures of the material: such surfaces are
    // written with vertex alpha 1, where a two-layer material draws its painted layer in full, else the albedo.
    ID3D11ShaderResourceView *picture_view() const;
    // Owning reference to the role's current view, read under the streaming slot lock (safe on any thread; a raw
    // texture_view() pointer can be released by a texture-streaming swap at any time).
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_hold(unsigned role = 0) const;
    // The authored texture the material's game pixel shader reads under this name (reflection); empty when it reads none.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_named(std::string_view name) const;
    // Stable logical full-resolution size {width,height} of a role's texture, independent of streaming
    // residency ({0,0} when absent). Use for UV/texel math; never derive it from texture_view()'s resource.
    std::array<unsigned, 2> texture_dimensions(unsigned role = 0) const;
    std::array<unsigned, 2> mapping_size{}; // MATL header, independent of streamed mip
    // Original game pixel shader (null when unavailable). bind_native sets it with its material textures
    // and raw CBufUberStatic at their native slots; the caller binds engine buffers/resources/samplers.
    std::shared_ptr<const NativeShaderInfo> native;
    void bind_native(ID3D11DeviceContext *) const;
    // Probe-indexed variant of the same game PS (model_material_indexed.hpp): its per-instance lighting record comes
    // from StructuredBuffer t127 indexed by input RSRREC0 instead of PS b3, so instances with different records share
    // one draw. Same bindings as `native` plus that input (rasterizer inputs may sit one register higher); null when
    // the shader could not be rewritten. bind_native(context,true) binds this variant's PS.
    std::shared_ptr<const NativeShaderInfo> native_indexed;
    void bind_native(ID3D11DeviceContext *, bool indexed) const;
    // Output-merger blend state only (what bind_map sets besides editor PS slots); for game-shader draws.
    void bind_blend(ID3D11DeviceContext *) const;
    // The material's appearance depends on time, derived from its data: a game PS that reads c_gameTime, time-driven
    // VS displacement, or VMT proxies (TextureScroll, AnimatedTexture, math/time proxies) and multi-frame VTFs.
    bool animated = false;
    // Evaluates the material's own time-dependent data at `seconds` (VMT proxy program: UV transform, colour, alpha,
    // texture frame) into its editor constants/textures. No-op for materials without such data.
    // Call before bind/bind_map.
    void animate(ID3D11DeviceContext *, double seconds) const;
};
class ModelMaterialLibrary
{
    class Impl;
    std::shared_ptr<Impl> impl_;
    // resolve() body; the caller holds the library mutex (a depth prepass material resolves inside its owner's call).
    ModelMaterialBinding resolve_locked(std::uint64_t material_guid);

  public:
    // Immutable packages must outlive the library and resolved bindings.
    ModelMaterialLibrary(std::span<const Package>, ID3D11Device *);
    // Shares the packages: they may close with the library. Bindings stay usable; a streamed texture keeps the packages
    // while it still has mips to read, and opens its package again if it needs it later.
    ModelMaterialLibrary(std::shared_ptr<const std::vector<Package>>, ID3D11Device *);
    ModelMaterialBinding resolve(std::uint64_t material_guid);
    // Editor preview profile: cap uploaded texture size (0 = full) and accept same-GUID,
    // same-type copies across packages without decoding both (Respawn GUIDs hash asset paths).
    // `textures`: what take_textures returned for the same packages, device and size, so nothing is uploaded twice.
    void set_preview_profile(unsigned max_texture_dimension, bool trust_duplicate_guids,
                             std::shared_ptr<void> textures = {});
    // The decoded textures, to keep after this library and its packages close. The library is not used afterwards.
    std::shared_ptr<void> take_textures();
    // Drops the library's binding and texture caches (VRAM). Bindings already returned keep their own resources.
    void trim();
    // Exact VPK mode refuses same-named RPAK materials and native texture fallbacks.
    ModelMaterialBinding resolve_vpk(std::string_view material_name, std::span<const std::string> search_paths,
                                     bool allow_native_lookup = true);
};
std::vector<std::string> model_material_candidates(std::string_view name, std::span<const std::string> search_paths);
// Complete POSITION/NORMAL/UV vertex + pixel program. Existing b0 layout is
// matrix, color, options (options.x marks the unlit bone-overlay pass).
std::string_view model_material_shader();
// Unbind a previously selected material and use the explicit geometry fallback.
void clear_model_material(ID3D11DeviceContext *);
}
