// Shader designer backend contract (merge 2026-12-19, research/merge-20261219/SPEC.md, owner P5).
// Composes NEW shaders from a data-driven feature library (engine/res/designer/shader_features/*.json) and family
// skeletons (engine/res/designer/shader_families/*/family.json). Families and features are discovered from files and
// verified by reflection (shader-native abi / abi-plan against a reference shaderset); nothing is a hardcoded preset.
// One generated surface function feeds both the game pixel shader (family skeleton) and the live preview
// (P9 preview wrapper), so the preview draws exactly the authored surface code.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rsr::shader_design
{
struct ParamInfo
{
    std::string name, type;          // float float2 float3 float4 color3 color4 int bool
    std::vector<float> def, min, max; // per component; empty min/max = unbounded
    std::string label, ui;           // ui hint: slider drag color toggle enum
    std::vector<std::string> options; // enum labels when ui == "enum"
};
struct PortInfo
{
    std::string name, type; // float float2 float3 float4 texture
};
struct FeatureInfo
{
    std::string id, label, category, description;
    std::vector<ParamInfo> params;
    std::vector<PortInfo> inputs, outputs;
    std::vector<std::string> textures; // texture parameters the feature declares (role hints)
    std::filesystem::path source;      // JSON file it came from
};
struct FamilyInfo
{
    std::string id, label;
    std::filesystem::path skeleton, vertex; // pixel skeleton with the RUT_SURFACE hook, vertex source or empty
    std::string material_type;              // rgdu rgdp rgdc sknu sknp sknc wldu wldc ptcu ptcs (from family.json)
    std::vector<std::string> surface_outputs; // RutSurface members the family consumes
    std::vector<int> free_texture_registers;  // registers the generated code may bind (reflected, verified)
};
struct Library
{
    std::vector<FeatureInfo> features;
    std::vector<FamilyInfo> families;
    std::vector<std::string> errors; // unreadable or invalid library files
};
const Library &library(); // loaded on first use from <RUT root>/res/designer
void reload_library();

struct UberField
{
    std::string name, type;
    unsigned offset = 0, size = 0;
    bool preserved = false; // reference field kept at its reflected offset
};
struct TextureBinding
{
    std::string name, role;
    int slot = 0;
};
struct Composed
{
    std::string surface_hlsl;    // rut_surface() and its declarations
    std::string game_pixel_hlsl; // family skeleton with the surface injected
    std::string preview_hlsl;    // surface wrapped by the P9 preview ABI (rut_preview_surface.hlsli)
    std::vector<UberField> uber; // b0 layout: preserved reference fields, then design parameters (16-byte packed)
    std::vector<std::uint8_t> uber_defaults;
    std::vector<TextureBinding> textures;
    std::vector<std::string> errors;
    std::uint64_t topology_hash = 0; // changes need a recompile
    std::uint64_t value_hash = 0;    // parameter value changes only (constant buffer update)
};
// design_json: resource-shader-design-v1. reference_abi_json: output of `shader-native abi` for the family
// reference shaderset, or empty when the family has no reference yet (preview only, export refused).
Composed compose(const std::string &design_json, const std::string &reference_abi_json);
// RUT shader-design features|families|compose DESIGN.json -o NEW_DIR [--reference-abi ABI.json]
int run_shader_design_cli(const std::vector<std::string> &args);
} // namespace rsr::shader_design
