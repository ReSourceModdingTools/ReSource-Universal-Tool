#pragma once
// Original measured S3 AIN57 codec. Format preservation is not AI/cover baking.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace rsr::map
{
using AiGraphBytes = std::vector<std::uint8_t>;
struct AiGraphHull
{
    std::int32_t zones{};
    std::uint16_t bits{};
    AiGraphBytes words;
};
struct AiGraphCluster
{
    std::array<std::uint8_t, 17> header{}; // index i32, opaque u8, xyz f32
    AiGraphBytes first_refs, second_refs;  // opaque packed i16 lists
    std::uint8_t trailing{};
};
struct AiGraph
{
    std::uint32_t map_revision{30}, map_files_crc{};
    AiGraphBytes path_nodes; // fixed68-byte records
    AiGraphBytes path_links; // fixed10-byte records
    AiGraphBytes editor_ids; // one packed i32 per path node
    AiGraphBytes traverses;  // fixed20-byte records
    std::array<AiGraphHull, 5> hulls;
    std::vector<AiGraphCluster> clusters;
    AiGraphBytes cluster_links; // fixed11-byte records (not padded runtime struct)
    // Native network+0x9c is Get/SetAINScriptVersion.
    // -1 means no authored script analysis; stock World's Edge contains21.
    // Name retained for API compatibility; never normalize imported values to-1.
    std::int32_t compatibility{-1};
    AiGraphBytes script_nodes; // xyz f32 and 64 opaque script-data bits per 20 bytes
    AiGraphBytes hints;        // opaque packed u16 table, not full hint entities
    std::optional<std::uint32_t> navmesh_crc;
};
struct AiGraphSection
{
    std::string name;
    std::size_t offset{}, bytes{}, count{};
};
struct AiGraphReadback
{
    std::vector<AiGraphSection> sections;
    std::size_t bytes{}, aggregate_items{};
    std::uint32_t version{}, map_revision{}, map_files_crc{};
    std::int32_t compatibility{};
    std::optional<std::uint32_t> navmesh_crc;
};
// Admission follows the AIN field widths in foundation/profiles/rebuild/ai-navigation.json ("ain");
// u32 record counts are bounded only by the file. Unknown record flags/references
// remain opaque. Profile version only; fully consumes optional4-byte SDK CRC footer.
// Every output is transactional. No file I/O, engine calls or external tools.
bool parse_ai_graph(std::span<const std::uint8_t>, AiGraph &, std::string &);
bool encode_ai_graph(const AiGraph &, AiGraphBytes &, std::string &);
// Implemented independently of the producer/parser, for byte-level acceptance.
bool validate_ai_graph_bytes(std::span<const std::uint8_t>, AiGraphReadback &, std::string &);
void test_map_ai_graph();
}
