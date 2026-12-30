#pragma once
#include "foundation/core.hpp"
#include <array>
#include <memory>
#include <unordered_map>
#include <utility>
namespace rsr
{
// MaterialDXState_t rasterizerFlags: bits 1-2 hold the D3D11_CULL_MODE
// (retail Aqueduct: 0x6 back-culled walls and floors, 0x2 two-sided glass, clouds, stretched grates, pallets),
// 0x10 mesh-decal depth bias. 0 = not set.
inline constexpr std::uint16_t kMaterialRasterizerDepthBias = 0x10;
inline constexpr unsigned material_rasterizer_cull(std::uint16_t flags)
{
    return (flags >> 1) & 3u;
}
// MATL second flag word (r5apex material +0x8C): what kind of tool volume a surface is. True for the kinds that only
// mark collision or a volume and are never part of the picture. A model can still carry such a surface as a mesh, and
// the game draws it as its render state says. Bits a visible surface can carry too (non-solid, blocks line of sight,
// operator floor, water) do not count.
inline constexpr bool material_marks_volume(std::uint32_t glue_flags2)
{
    constexpr std::uint32_t nodraw = 1u << 0, trigger = 1u << 7, clip = 1u << 9, skip = 1u << 11, npc_clip = 1u << 14,
                            player_clip = 1u << 15, sound_trigger = 1u << 28;
    return (glue_flags2 & (nodraw | trigger | clip | skip | npc_clip | player_clip | sound_trigger)) != 0;
}
// MATL flag word (r5apex material +0x88): true when the game draws a surface in its translucent pass. The low 4 bits
// are decal, translucent, additive and alpha by proxy; a decal draws with the opaque surfaces whatever else it states
// (the engine tests them with mask 0x5554).
inline constexpr bool material_draws_translucent(std::uint32_t glue_flags)
{
    constexpr std::uint32_t decal = 1u << 0, translucent = 1u << 1, additive = 1u << 2, alpha_by_proxy = 1u << 3;
    return !(glue_flags & decal) && (glue_flags & (translucent | additive | alpha_by_proxy)) != 0;
}
// The same flag word: true for a material made to lie on another surface.
inline constexpr bool material_is_decal(std::uint32_t glue_flags)
{
    return (glue_flags & (1u << 0)) != 0;
}
// The game puts the camo that SetCamo picked in this pixel texture slot of a material with the camo flag; without a camo
// the slot keeps the material's own texture (scripts: port_camos.py FLAG and SLOT).
inline constexpr unsigned kMaterialCamoSlot = 8;
inline constexpr bool material_takes_camo(std::uint32_t glue_flags)
{
    return (glue_flags & (1u << 18)) != 0;
}
// What the shaders of the game and of a port call the texture that a camo replaces (scripts: camo_mod.py DETAIL_NAMES).
inline constexpr bool material_detail_texture(std::string_view name)
{
    return name == "detailTexture" || name == "detailMap" || name == "detailColorMap";
}
struct MaterialRenderState
{
    std::array<std::uint32_t, 8> blend_states{};
    unsigned targets = 0;
    std::uint32_t blend_mask = 0;
    std::uint16_t depth_stencil_flags = 0, rasterizer_flags = 0;
    std::uint64_t reserved = 0;
};
// Profile-neutral native values decoded by the same bounded parser as export.
// Empty render_states means unresolved/absent snapshot state, never invented.
struct MaterialPreviewInfo
{
    std::string name, shader_family;
    std::string surface_prop;  // MATL surfaceProp: the physics surface the game reports for this material
    std::string surface_prop2; // MATL surfaceProp2: the secondary surface (blend materials); empty when unset
    std::uint64_t shader_set = 0, snapshot = 0, texture_animation = 0;
    unsigned animation_frames = 0, width = 0, height = 0, depth = 0;
    std::uint32_t samplers = 0, glue_flags = 0, glue_flags2 = 0;
    std::vector<std::uint64_t> textures;
    Bytes uber;
    std::vector<MaterialRenderState> render_states;
    std::vector<std::string> warnings;
    // Per-pass MATL references (0 = none), indexed by MaterialPass. The engine draws an alpha-tested surface as a
    // depth prepass whose pixel shader discards, then the colour pass at equal depth: the colour shader itself may
    // carry no discard, so coverage is the prepass material's.
    std::array<std::uint64_t, 5> pass_materials{};
};
enum class MaterialPass : unsigned
{
    depth_shadow = 0,
    depth_prepass = 1,
    depth_vsm = 2,
    depth_shadow_tight = 3,
    colpass = 4,
};
// False for a material that is only the colour pass of another one: its state tests depth EQUAL without writing it,
// so it shows only where its owner already wrote that depth. Every surface must name the owner (the material whose
// MATL links it). True when the state is not resolved.
bool material_draws_alone(const MaterialPreviewInfo &info);
// MATL shader family profile. The family code is the material's native shader-type
// enum (MaterialAssetHeader shaderType byte; v12 names carry it as a "_<code>" suffix).
// The traits record what the family's game shaders do, so every consumer reads them here.
struct MaterialShaderFamily
{
    std::string_view code;
    std::uint8_t native_type = 0;   // MATL shaderType enum value
    bool legacy_suffix = false;     // v12 material names end in "_<code>"
    bool model_surface = true;      // drawn on studio model meshes (particle families are not)
    bool unlit = false;             // pixel shaders output albedo without scene lighting
    bool world_space = false;       // c_uv1 maps over world space; albedo samples the raw vertex UV
    bool vertex_modulation = false; // vertex colour/alpha read from TEXCOORD<kMaterialVertexColorSemanticIndex>
};
// Respawn vertex ABI: per-vertex colour (xyz) and alpha (w) arrive in TEXCOORD3.
inline constexpr unsigned kMaterialVertexColorSemanticIndex = 3;
// Respawn shader ABI: material constants live in a cbuffer named "material" or a CBufUber* buffer.
inline bool material_constant_buffer(std::string_view lowered_name)
{
    return lowered_name == "material" || lowered_name.find("uber") != std::string_view::npos;
}
// Assets of a loaded package set by GUID as (package index, asset index), in package then
// asset order. Built once per set and reused while every package's storage stays alive,
// so per-asset dependency lookups do not rescan every loaded asset.
struct LoadedGuidIndex
{
    using Ref = std::pair<std::size_t, std::size_t>;
    std::unordered_map<std::uint64_t, std::vector<Ref>> guids;
    std::vector<std::weak_ptr<const ByteStorage>> storages;
    std::vector<std::size_t> asset_counts;
    bool matches(std::span<const Package> loaded) const;
    std::span<const Ref> find(std::uint64_t guid) const;
};
std::shared_ptr<const LoadedGuidIndex> loaded_guid_index(std::span<const Package> loaded);
// Respawn package sets legitimately hold one GUID in several loaded packages (base and
// patch rpaks, common and per-level packs). One GUID is one asset; the canonical copy is
// the one from the highest package version, then the newest package header creation time
// (header u64 at offset 8), ties to the lowest package index. Every consumer that resolves
// a GUID across a loaded set uses this rule instead of refusing duplicates.
std::uint64_t package_creation_time(const Package &package);
bool package_supersedes(const Package &a, std::size_t a_index, const Package &b, std::size_t b_index);
// Index into refs of the canonical copy, SIZE_MAX when refs is empty.
std::size_t canonical_provider(std::span<const Package> loaded, std::span<const LoadedGuidIndex::Ref> refs);
// Index into refs of the copy an asset of package `owner` depends on, SIZE_MAX when refs is empty. Shader sets and
// shaders are the exception to the canonical rule: their copies in 2 packages can read the same named texture from
// another slot, each matching the texture tables of its own package's materials. They come from the owner package,
// else from the package a derived owner names (Package::dependency_origins), else from the canonical copy.
std::size_t dependency_provider(std::span<const Package> loaded, std::span<const LoadedGuidIndex::Ref> refs,
                                std::size_t owner);
// Colour-pass material GUID -> the loaded materials that link it as their colour pass and draw alone.
// Reads every loaded material header: build it once per package set, only when needed.
std::unordered_map<std::uint64_t, std::vector<LoadedGuidIndex::Ref>>
colour_pass_owners(std::span<const Package> loaded);
std::span<const MaterialShaderFamily> material_shader_families();
const MaterialShaderFamily *material_shader_family(std::string_view code);
// The one reader of a material's surface types: the MATL header's surfaceProp/surfaceProp2 name pointers (+32/+40),
// the names the engine resolves through surfaceproperties.rson (CPhysicsSurfaceProps::GetSurfaceIndex). Empty when
// the pointer is unset. Every census, picker and report reads surface types through this.
struct MaterialSurfaceProps
{
    std::string primary, secondary;
};
MaterialSurfaceProps material_surface_props(const Package &, const Asset &);
MaterialPreviewInfo material_preview_info(const Package &, const Asset &);
// Only the glue flags of the header, for a pass over every material of the game.
std::uint32_t material_glue_flags(const Package &, const Asset &);
MaterialPreviewInfo material_preview_info(std::span<const Package> loaded, const Package &, const Asset &);
}
