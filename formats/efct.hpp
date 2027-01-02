#pragma once
#include "foundation/core.hpp"
#include <array>
#include <optional>

namespace rsr
{
struct EfctOperator
{
    std::string name;
    std::uint16_t dictionary_index = 0, payload_offset = 0, payload_bytes = 0, total_bytes = 0;
    Bytes prefix, payload;
    // Relocated payload strings resolved by inspect_efct ({payload offset, text});
    // their 8 pointer bytes are zeroed in payload (Emit Decal materials 0x8/0x28/0x48/0x68).
    std::vector<std::pair<std::uint32_t, std::string>> payload_strings;
    Range source;
};
struct EfctChild
{
    float time = 0;
    std::uint32_t flags = 0, index = 0;
};
struct EfctElement
{
    std::string name, material;
    std::string fallback; // the effect that takes over when "fallback max count" of these are active
    std::uint32_t maximum_particles = 0, initial_particles = 0; // 2 numbers side by side at 0x38 and 0x3C
    Bytes header;
    std::vector<EfctChild> children;
    std::vector<std::string> scripts; // names of GPU particle scripts (0x20, count at 0x2C)
    std::array<std::vector<EfctOperator>, 6> groups;
    Range source;
};
struct EfctDefinition
{
    std::string name;
    std::uint64_t guid = 0;
    std::vector<EfctElement> elements;
};
// For a part of an asset (Asset::part) the definition is the whole file with that effect first, which is the one that
// is shown; the name and the GUID stay those of the file, so what is saved is complete.
EfctDefinition inspect_efct(const Package &package, const Asset &asset);
// The effects of an asset that is named after its particle file, as the packages of Respawn have them, in file order.
// Empty for an asset that is named after its effect.
std::vector<std::string> efct_effect_names(const Package &package, const Asset &asset);
std::string efct_interchange_json(std::span<const Package>, std::span<const std::pair<std::size_t, std::size_t>>);
class EfctProgram;
// runtime: "native" (the single data-driven EFCT runtime, include/core/render/preview/
// efct_native_runtime.h) or empty on failure. blocker may be non-empty with a program:
// it then lists the unsupported operators ("partial") skipped while simulating the rest.
struct EfctCompileResult
{
    std::shared_ptr<const EfctProgram> program;
    std::string blocker;
    std::string runtime;
};
EfctCompileResult compile_efct(const EfctDefinition &definition);
// Same, resolving each element material's sheet (per-sequence frame spans for Lifetime From
// Sequence) from the package set the effect was loaded with. CPU only; no device.
EfctCompileResult compile_efct(const EfctDefinition &definition, std::span<const Package> packages);
// CPU-only sheet lookup for an authored EFCT material reference: the TXAN per-sequence frame
// span (descriptor float +4, native sheet->seqInfo[seq]+4). Empty when the material has no
// TXAN, is absent or ambiguous. No GPU work. The material is resolved like the element's bound
// material (EfctMaterialLibrary::resolve: _ptcs when the element draws a trail, else _ptcu; the
// other kind only when the preferred one is absent) and its TXAN is the MATL +0xF8 GUID
// (CMaterialGlue::GetTextureAnimation, EFCT def+0xC0).
std::vector<float> efct_material_sequence_spans(std::span<const Package> packages, std::string_view reference,
                                                bool trail = false);
// Package and asset index of the txtr an authored EFCT material reference draws, resolved like
// efct_material_sequence_spans. Empty when the material or its texture is not in the packages. CPU only.
struct EfctMaterialPicture
{
    std::size_t package = 0, asset = 0;
    bool normal_map = false; // a refracting material has no sheet: its normal map is the shape it draws
};
std::optional<EfctMaterialPicture> efct_material_picture(std::span<const Package> packages,
                                                         std::string_view reference, bool trail = false);
// Names of the particle materials in the packages, sorted, as an element's material refers to them.
std::vector<std::string> efct_material_names(std::span<const Package> packages);

struct EfctLayerInfo
{
    std::string name, material;
    bool trail = false, requires_modern_sprite = false;
};
struct EfctProgramInfo
{
    double duration = 0;
    float window_limit = 0, fit_distance = 0;
    bool indefinite = false, has_plane = false;
    std::vector<EfctLayerInfo> layers;
    std::string policy;
    std::string runtime = "native", runtime_status; // partial/approximation summary
    // Info only (not partial): records the engine loader silently skips because
    // no native class with that name is registered in the record's group list.
    std::size_t dropped_at_load = 0;
    // CPU admission is independent of material/texture/device/visibility checks.
    bool materials_resolved = false;
};
EfctProgramInfo efct_program_info(const EfctProgram &program);
struct EfctBounds
{
    std::array<float, 3> minimum{}, maximum{};
    bool valid = false;
};
struct EfctParticle
{
    std::array<float, 3> center{}, previous_center{}, normal{0, 0, 1}; // native Source XYZ, Z-up
    std::array<float, 4> color{1, 1, 1, 1};
    float radius = 0, lifetime = 0, rotation = 0, alpha2 = 1, render_opacity = 1, render_size = 1;
    double birth_time = 0;
    std::uint32_t sequence = 0;
    std::size_t layer = 0;
    // 0 = screen aligned, 2 = Source world XY; absent = program default.
    std::optional<unsigned> layer_orientation;
    float trail_length = 0, current_dt = 0, color_scale23 = 1, normal_roll = 0, yaw = 0;
    bool native_float_age = false;
};
struct EfctSample
{
    std::vector<EfctParticle> particles;
    double effect_time = 0;
    bool native_sorted_alpha2 = false;
    EfctBounds collection_bounds;
    std::vector<EfctBounds> layer_bounds;
    std::vector<double> layer_times;
};
EfctSample sample_efct(const EfctProgram &program, double time, std::uint32_t seed = 0,
                       const std::array<float, 3> &lighting = {1, 1, 1});
// Fixed CPU census schedule, clipped to the admitted preview window.
std::vector<double> efct_sample_times(const EfctProgram &program, bool extended_indefinite = false);
void test_efct();
struct EfctCoverageReport
{
    std::string json;
    bool passed = false;
    std::size_t total = 0, parsed = 0, cpu_compatible = 0, sampled = 0, with_live_particles = 0, sample_count = 0,
                errors = 0;
    double seconds = 0;
};
// Parallel CPU coverage, with material/GPU/pixel checks explicitly absent.
EfctCoverageReport efct_coverage_report(std::span<const Package> packages,
                                        std::span<const std::pair<std::size_t, std::size_t>> selected,
                                        unsigned workers = 0 /* 0 = hardware concurrency */, std::optional<double> sample_time = {},
                                        std::uint32_t seed = 0);
}
