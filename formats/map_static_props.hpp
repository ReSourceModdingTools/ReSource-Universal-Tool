#pragma once
// Original bounded S3 static-prop dictionary backend.
#include "formats/map_bsp.hpp"
#include <array>
#include <span>
#include <optional>
#include <cstdint>
#include <limits>
#include <string_view>
namespace rsr::map
{
struct WaterPartition;
}
namespace rsr::map::bsp
{
// sprp lives in one game lump (signed i32 length): 40-byte header, a u16-indexed model dictionary of 128-byte
// names and 64-byte instance rows.
inline constexpr std::size_t static_prop_byte_limit = std::size_t((std::numeric_limits<std::int32_t>::max)());
// The S3 loader stops with "Too many static props in map" when the count is above 500000.
inline constexpr std::size_t static_prop_count_limit = 500000u;
// sprp instance rows store the skin as a u16, so a model can expose up to 65536 skin families.
inline constexpr std::uint32_t static_prop_skin_limit = std::uint32_t((std::numeric_limits<std::uint16_t>::max)()) + 1u;
// The loader keeps only the low byte of a row's skin (runtime prop +04), so an instance selects skin 0..255.
inline constexpr std::uint32_t static_prop_instance_skin_limit = 256u;
// Row +1E: the loader keeps solid 0, 1, 2, 6, 7 and 8 and loads every other value as 0 (not solid).
inline constexpr bool static_prop_solid_loaded(std::uint8_t solid)
{
    return solid <= 2 || (solid >= 6 && solid <= 8);
}
// Entity keys that carry native sprp row data through a project. The BSP importer
// writes them on recovered prop_static entities and the static-prop collector reads them back. A key is left out
// when its value is the default: contents_remove 0, no parent, render group 0.
inline constexpr std::string_view static_prop_key_contents_remove = "_resource_source_sprp_contents_remove";
inline constexpr std::string_view static_prop_key_parent_model = "_resource_source_sprp_parent_brush_model";
inline constexpr std::string_view static_prop_key_parent_entity = "_resource_source_sprp_parent_entity";
inline constexpr std::string_view static_prop_key_parent_transform = "_resource_source_sprp_parent_transform";
inline constexpr std::string_view static_prop_key_render_group = "_resource_source_sprp_render_group";
struct StaticPropInstance
{
    ObjectId entity{}; // Authoring identity, not serialized into the engine record.
    std::string model;
    Vec3 origin{}, angles{}, lighting_origin{};
    double scale{1};
    std::uint16_t skin{};
    std::array<std::uint8_t, 4> tint{255, 255, 255, 255};
    std::uint8_t solid{}, flags{6}; // Exact native row bytes; not a collision-ready claim.
    std::optional<std::uint32_t> source_ordinal;
    std::uint16_t cubemap{0xffff}; // sprp13 and sprp47 +34, sentinel for unassigned props.
    float fade{-1.0f}; // sprp13 and sprp47 +36 authored fade distance; -1 selects the engine radius-derived default.
    std::string source_model, source_map_sha256; // Optional source provenance, never engine fields.
    // sprp47 +3C: contents bits the map compiler clears from this prop's collision leaf
    // (leaf mask = model contents & ~contents_remove). The engine never reads the field itself.
    std::uint32_t contents_remove{};
    // Parent row (StaticPropParent_t, 64 bytes after the instance rows): the prop rides the brush model of
    // parent_entity. parent_transform is the prop's 3x4 transform in that entity's space, row-major, scale
    // included; origin and angles above stay world-space. parent_model is the source "*N" index.
    std::optional<std::uint32_t> parent_model;
    ObjectId parent_entity{};
    std::array<float, 12> parent_transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    // Draw range of the source row: 0 opaque [0, firstAlphaSorted), 1 [firstAlphaSorted, firstTransparent),
    // 2 translucent only [firstTransparent, count). Absent until
    // resolve_static_prop_providers takes it from the model's materials.
    std::optional<std::uint8_t> render_group;
    // Space the prop's light probe speaks for; absent when the model was not read. Not serialized.
    std::optional<CompileLightSpace> light_space;
};
enum class StaticPropFormatPolicy
{
    opaque_authored,
    source_render_subdivisions
};
// The gather job blends a prop between its squared fade distance and a multiple of it. A distance
// whose square is not finite makes that blend inf / inf, a NaN, and the prop is not drawn at any range.
bool static_prop_fade_draws(float fade);
// The distance a row stores: `fade` itself, or the engine's distance for models that never fade when it cannot draw.
float static_prop_row_fade(float fade);
struct StaticPropDictionary
{
    std::vector<std::string> models;
    std::vector<StaticPropInstance> instances;
    std::optional<std::uint32_t> first_transparent, first_alpha_sorted;
};
struct StaticPropSerializationMapping
{
    ObjectId entity{};
    std::uint32_t target_ordinal{}; // Actual serialized sprp index, not visibility ID.
    std::optional<std::uint32_t> source_ordinal;
    std::string source_model, target_model, source_map_sha256;
    Vec3 origin{}, angles{};
    double scale{1};
    std::string provider_sha256;
    std::uint8_t solid{}, flags{};
    bool flag_semantics_unverified{true};
    std::uint8_t render_group{}; // Raw counter subdivision0/1/2, not shader proof.
    std::optional<CompileBounds> analysis_bounds;
    std::string bounds_policy;
};
struct StaticPropModelBounds
{
    std::string model;
    CompileBounds bounds;
    std::uint32_t skins{1};
    std::string provider_sha256;
    // Native Studio header contents mask (0 = model declares no collision); absent when the provider was not decoded.
    std::optional<std::uint32_t> contents;
    // Studio header flags (+0x9C; absent when the provider was not decoded) and fade distance (+0x16C): the
    // inputs of the fade the loader derives for a prop whose row fade is <= 0 (rbsp47.json static_prop_fade).
    std::optional<std::uint32_t> studio_flags;
    float fade_distance{};
    // Draw range (StaticPropInstance::render_group) of each skin, from the materials it draws with; empty when they
    // were not read.
    std::vector<std::uint8_t> render_groups;
};
// What the game reads from a model to light it, in model space (model_lighting_origin and the hull).
struct ModelLighting
{
    std::string model;
    Vec3 origin{};
    CompileBounds bounds;
};
struct StaticPropSerializationDescription
{
    std::string canonical_payload_sha256;
    std::vector<StaticPropSerializationMapping> instances;
    std::size_t unverified_flag_instances{};
    std::uint32_t first_transparent{}, first_alpha_sorted{};
};
// Format profile: explicit solid0/6, exact raw flags byte, opaque/unparented, no wind,
// no set dressing, default cubemap and fade. Unknown authoring keys are left out and reported in warnings.
// Call only after private-asset remapping: model names are preserved exactly.
bool collect_static_props(const Document &, StaticPropDictionary &, std::string &error,
                          std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// Row order of a compiled dictionary: draw range (opaque, alpha sorted, translucent only), then model, then skin,
// each in order of first use; equal rows keep their order. The engine draws the visible rows of a distance bucket
// in row order and starts a new batch at every change of model or skin, and its batch list has no bound check
// (rbsp47.json static_prop_batches_per_view), so equal rows must be neighbours. Call before any row index is taken.
// A dictionary with stated range starts keeps its source order.
void order_static_prop_rows(StaticPropDictionary &);
// Canonical in-memory game-lump offset is 20; BSP container publication must
// relocate it to the absolute payload offset and normalize it when parsing.
// Empty output remains byte-identical to the existing40-byte empty dictionary.
bool encode_static_prop_dictionary(const StaticPropDictionary &, std::vector<std::uint8_t> &, std::string &error,
                                   StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored);
// Independent strict parser for this admitted subset. Does not establish
// renderer visibility, probe binding, collision support or engine readiness.
bool validate_static_prop_dictionary(std::span<const std::uint8_t>, StaticPropDictionary &, std::string &error,
                                     StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored);
// Independently parses actual bytes and verifies the exact dictionary before
// returning source/entity -> actual target ordinals. Raw flags are retained as
// data; their full lighting/wind/gameplay semantics remain unverified.
bool describe_static_prop_serialization(const StaticPropDictionary &, std::span<const std::uint8_t>,
                                        StaticPropSerializationDescription &, std::string &error,
                                        std::span<const StaticPropModelBounds> providers = {},
                                        StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored);
// Authored double-trig corner union, rounded outward to float32. Reuses the
// visibility policy; NOT native EA8 matrix/query-fidelity proof.
bool static_prop_transformed_bounds(const StaticPropInstance &, const StaticPropModelBounds &, CompileBounds &,
                                    std::string &error);
// Appends explicit static-prop visibility references to an empty
// authored world; larger object sets use the generic native hierarchy.
// Model bounds must come from matching provider
// metadata after private-name remapping. This does not invent light probes.
bool emit_static_prop_visibility(const StaticPropDictionary &, std::span<const StaticPropModelBounds>,
                                 const GeometryInfo &, Container &, std::string &error,
                                 StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored,
                                 std::optional<std::array<std::uint32_t, 3>> render_boundaries = {},
                                 const WaterPartition *water = nullptr);
// World-space visibility objects {object id, conservative bounds} for every instance, ids
// first_object + instance ordinal, from the matching native provider bounds and skins.
bool static_prop_visibility_objects(const StaticPropDictionary &, std::span<const StaticPropModelBounds>,
                                    std::uint32_t first_object,
                                    std::vector<std::pair<std::uint32_t, CompileBounds>> &objects,
                                    std::string &error);
// Resolves every instance against its provider row before encoding: a skin beyond the
// model's skin count becomes skin 0, and a prop whose model has no readable bounds is kept
// (visibility then references it as a point at its origin). Each change is reported per entity.
// A prop that states no draw range takes the one its model and skin need, so blended surfaces reach the translucent
// pass; rows are ordered by it.
// Call once after collect_static_props, before any emit/bind stage, so all stages encode the
// same dictionary.
void resolve_static_prop_providers(StaticPropDictionary &, std::span<const StaticPropModelBounds>,
                                   std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
// Selects the native mapping-null neutral lighting fallback. Requires empty
// probe storage/mapping/spatial tables; never allocates or invents probe0.
bool bind_static_prop_default_lighting(const StaticPropDictionary &, const Container &, std::string &error,
                                       StaticPropFormatPolicy = StaticPropFormatPolicy::opaque_authored);
void test_map_static_props();
}
