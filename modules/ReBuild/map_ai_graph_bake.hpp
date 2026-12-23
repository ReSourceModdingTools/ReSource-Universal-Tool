#pragma once
#include "modules/ReBuild/map_ai_graph.hpp"
#include <string_view>
#include <atomic>
#include <unordered_set>
namespace rsr::map
{
namespace bsp
{
struct Container;
}
struct AiCoverBakeStats
{
    std::size_t cover_hints{}, crc_entities{}; // cover_hints includes standalone and node hints
    std::size_t path_nodes{}, path_links{}, traverses{};
    std::uint32_t map_files_crc{}, navmesh_crc{};
    std::string profile{"s3-manual-cover-stand-crouch-vantage-v1"};
};
// S3 AIN57 manual cover and authored node/link profiles. Input must be the
// exact native concatenation of BSP entity bytes and partition bodies. With
// a compiled world, link compatible nearby nodes against BSP collision.
// Imported topology stays explicit. Both outputs transactional.
bool bake_manual_cover_graph(std::string_view engine_entities, std::span<const std::uint8_t> large_navmesh,
                             std::uint32_t map_revision, AiGraphBytes &output, AiCoverBakeStats &stats,
                             std::string &error, const std::atomic_bool *cancel = nullptr,
                             const bsp::Container *image = nullptr);
void test_map_ai_graph_bake();
}
