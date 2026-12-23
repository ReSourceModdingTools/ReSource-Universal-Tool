#pragma once
// Original bounded TF2 BSP37/sprp13 source recovery, not Apex conversion.
#include "formats/map_document.hpp"
#include <array>
namespace rsr::map
{
struct BspImportEntityPartition
{
    std::string partition;
    std::vector<std::uint8_t> bytes;
};
struct BspImportedEntityOrigin
{
    ObjectId entity{};
    std::string partition;
    std::uint32_t ordinal{};
};
struct BspImportedModelUsage
{
    std::string model, classname, partition, spawnclass, solid;
    std::size_t entities{};
    std::vector<std::uint32_t> source_ordinal_samples;
};
struct BspPropEntityRecovery
{
    std::vector<Entity> entities;
    std::vector<BspImportedEntityOrigin> provenance;
    std::vector<std::string> required_model_paths;
    // Source fields/counts only; editor-only/runtime use is never guessed.
    std::vector<BspImportedModelUsage> model_usage;
    // Exact source bytes are retained separately from editable key/value recovery.
    std::vector<std::uint8_t> sprp_payload;
    std::vector<BspImportEntityPartition> partitions;
    std::vector<std::string> warnings;
    std::string source_sha256;
    ObjectId next_id{};
    std::size_t static_props{}, sidecar_entities{}, colliding_props{}, parent_records{};
    std::uint32_t raw_first_transparent{}, raw_first_alpha_sorted{};
    // Rows in the source sprp payload; static_props counts the rows that became entities.
    std::size_t sprp_rows{};
};
// Reads ENTITY_PARTITIONS, returning source package-relative discovery paths.
// Does not inspect a game installation or assume any particular map name.
bool discover_titanfall2_entity_partitions(std::span<const std::uint8_t> bsp, std::string_view map_name,
                                           std::vector<std::string> &paths, std::string &error);
// All declared source partitions must be supplied exactly once by the caller's
// Universal Tool package inventory/export stage. IDs start at caller first_id;
// no world meshes are copied. Source inputs and output survive any refusal.
// Original model strings, float32 transform/skin/solid/flags, unknown row bytes,
// sidecar key/value order and source indices are retained. RMDL conversion,
// collision, parent transforms, script compatibility and residency are pending.
bool recover_titanfall2_bsp_props_and_sidecars(std::span<const std::uint8_t> bsp,
                                               std::span<const BspImportEntityPartition>, ObjectId first_id,
                                               BspPropEntityRecovery &, std::string &error);
// Bounded inventory of all declared sprp13 dictionary model paths, including
// unreferenced slots. No sidecar I/O or editable prop allocation occurs.
bool inspect_titanfall2_static_prop_models(std::span<const std::uint8_t>, std::vector<std::string> &, std::string &);
void test_map_bsp_import_props();
}
