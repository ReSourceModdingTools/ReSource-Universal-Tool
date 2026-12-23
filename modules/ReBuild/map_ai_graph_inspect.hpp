#pragma once
// Original read-only typed views of measured AIN57 fields. Not a graph baker.
#include "modules/ReBuild/map_ai_graph.hpp"
#include <atomic>
#include <filesystem>
namespace rsr::map
{
struct AiInspectPathNode
{
    std::array<float, 3> position{};
    float yaw{};
    std::array<float, 5> hull_offsets{};
    std::int32_t editor_id{};
    std::uint32_t raw_info{};
    std::uint8_t raw_type{};
    std::array<std::uint8_t, 68> packed{};
};
struct AiInspectPathLink
{
    std::uint16_t from{}, to{};
    std::uint8_t raw_byte{};
    std::array<std::uint8_t, 5> raw_movement{};
    std::array<std::uint8_t, 10> packed{};
};
struct AiInspectScriptNode
{
    std::array<float, 3> position{};
    std::uint64_t raw_bits{};
};
struct AiInspectCluster
{
    std::int32_t id{};
    std::array<float, 3> position{};
    std::uint8_t raw_byte{}, raw_trailing{};
    std::size_t first_refs{}, second_refs{};
};
struct AiInspectHull
{
    std::int32_t zones{};
    std::uint16_t bits{}, words{};
    std::size_t set_bits{};
};
struct AiGraphInspection
{
    AiGraphReadback readback;
    std::vector<AiInspectPathNode> path_nodes;
    std::vector<AiInspectPathLink> path_links;
    std::vector<AiInspectScriptNode> script_nodes;
    std::vector<AiInspectCluster> clusters;
    std::array<AiInspectHull, 5> hulls;
    std::vector<std::uint16_t> raw_hints;
    std::array<std::size_t, 64> script_bit_counts{};
    std::array<double, 3> minimum{}, maximum{};
    bool has_positions{};
    std::string source_sha256, source_path;
    std::size_t retained_bytes{};
    bool structural_ready{}, engine_ready{};
};
struct AiGraphInspectionOptions
{
    std::size_t memory_budget{}; /* 0: RAM available at inspection */
    const std::atomic_bool *cancel{};
};
// Transactional, read-only, AIN format profile (foundation/profiles/rebuild/ai-navigation.json "ain"). Unknown
// masks retain explicit raw names; they are not interpreted as cover settings.
bool inspect_ai_graph(std::span<const std::uint8_t>, AiGraphInspection &, std::string &,
                      AiGraphInspectionOptions options = {});
bool load_ai_graph_inspection(const std::filesystem::path &, AiGraphInspection &, std::string &,
                              AiGraphInspectionOptions options = {});
void test_map_ai_graph_inspection();
}
