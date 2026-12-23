// Original authored fixture: inspect exact recorded values, not inferred masks.
#include "modules/ReBuild/map_ai_graph_inspect.hpp"
#include "modules/ReBuild/map_ai_graph_inspect_ui.hpp"
#include "foundation/core.hpp"
#include <bit>
#include <chrono>
#include <fstream>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
void word(AiGraphBytes &b, std::size_t p, std::uint32_t n)
{
    for (unsigned a = 0; a < 4; ++a)
        b.at(p + a) = std::uint8_t(n >> (a * 8));
}
void scalar(AiGraphBytes &b, std::size_t p, float n)
{
    word(b, p, std::bit_cast<std::uint32_t>(n));
}
const AiGraphSection &section(const AiGraphReadback &r, const char *name)
{
    for (const auto &s : r.sections)
        if (s.name == name)
            return s;
    throw std::runtime_error("Missing test section");
}
void untouched(const AiGraphInspection &s)
{
    need(s.source_sha256 == "last-good" && s.path_nodes.size() == 1 && s.path_nodes[0].editor_id == 901 &&
             s.readback.map_revision == 999,
         "Refused AI inspection replaced the existing snapshot");
}
}
void test_map_ai_graph_inspection()
{
    AiGraph graph;
    graph.map_revision = 321;
    graph.map_files_crc = 0x12345678;
    graph.compatibility = 21;
    graph.navmesh_crc = 0xdeadbeef;
    graph.path_nodes.resize(136);
    graph.editor_ids.resize(8);
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto at = i * 68;
        for (unsigned axis = 0; axis < 3; ++axis)
            scalar(graph.path_nodes, at + axis * 4, float(i * 100 + axis));
        scalar(graph.path_nodes, at + 12, float(i * 90 + 45));
        for (unsigned hull = 0; hull < 5; ++hull)
            scalar(graph.path_nodes, at + 16 + hull * 4, float(i * 10 + hull));
        graph.path_nodes[at + 36] = std::uint8_t(i + 1);
        word(graph.path_nodes, at + 37, 0xfedcba98u + i);
        word(graph.editor_ids, i * 4, i ? 777u : std::bit_cast<std::uint32_t>(-12));
    }
    graph.path_links = {0, 0, 1, 0, 0xab, 0, 1, 2, 4, 8};
    graph.hulls[0].zones = 3;
    graph.hulls[0].bits = 35;
    graph.hulls[0].words = {2, 0, 0, 0, 4, 0, 0, 128};
    AiGraphCluster cluster;
    cluster.header[0] = 99;
    cluster.header[4] = 0x7f;
    for (unsigned a = 0; a < 3; ++a)
    {
        const auto bits = std::bit_cast<std::uint32_t>(float(a + 5));
        for (unsigned j = 0; j < 4; ++j)
            cluster.header[5 + a * 4 + j] = std::uint8_t(bits >> (j * 8));
    }
    cluster.first_refs = {255, 255};
    cluster.trailing = 0x5a;
    graph.clusters.push_back(cluster);
    graph.script_nodes.resize(40);
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto at = i * 20;
        for (unsigned a = 0; a < 3; ++a)
            scalar(graph.script_nodes, at + a * 4, float((a + 1) * 10) * (i ? -1.f : 1.f));
        word(graph.script_nodes, at + 12, i ? 256 : 1);
        word(graph.script_nodes, at + 16, i ? 0 : 0x80000000u);
    }
    graph.hints = {255, 255, 0x44, 0x44};
    graph.traverses.resize(20);
    scalar(graph.traverses, 12, 1);
    word(graph.traverses, 16, 77);
    std::string error;
    AiGraphBytes bytes;
    need(encode_ai_graph(graph, bytes, error), error);
    const auto original = bytes;
    AiGraphInspection result;
    need(inspect_ai_graph(bytes, result, error), error);
    need(bytes == original && result.structural_ready && !result.engine_ready &&
             result.source_sha256 == sha256_hex(bytes) && result.readback.map_revision == 321 &&
             result.readback.map_files_crc == 0x12345678 && result.readback.compatibility == 21 &&
             result.readback.navmesh_crc == 0xdeadbeef,
         "Inspector changed input or lost exact source identity");
    need(result.path_nodes.size() == 2 && result.path_links.size() == 1 && result.script_nodes.size() == 2 &&
             result.clusters.size() == 1 && result.raw_hints == std::vector<std::uint16_t>{65535, 0x4444},
         "Inspector section counts/raw hints differ");
    const auto &a = result.path_nodes[0];
    need(a.position == std::array<float, 3>{0, 1, 2} && a.yaw == 45 &&
             a.hull_offsets == std::array<float, 5>{0, 1, 2, 3, 4} && a.editor_id == -12 && a.raw_type == 1 &&
             a.raw_info == 0xfedcba98,
         "Inspector guessed or normalized a legacy field");
    need(result.path_nodes[1].editor_id == 777 && result.path_links[0].from == 0 && result.path_links[0].to == 1 &&
             result.path_links[0].raw_byte == 0xab &&
             result.path_links[0].raw_movement == std::array<std::uint8_t, 5>{0, 1, 2, 4, 8},
         "Inspector changed recorded link/hull bytes");
    need(result.hulls[0].zones == 3 && result.hulls[0].bits == 35 && result.hulls[0].words == 2 &&
             result.hulls[0].set_bits == 2,
         "Hull metadata counts padding as meaningful bits");
    need(result.script_nodes[0].raw_bits == 0x8000000000000001ull && result.script_nodes[1].raw_bits == 256 &&
             result.script_bit_counts[0] == 1 && result.script_bit_counts[8] == 1 &&
             result.script_bit_counts[63] == 1 && result.script_bit_counts[1] == 0,
         "Inspector changed opaque 64-bit script data");
    need(result.clusters[0].id == 99 && result.clusters[0].position == std::array<float, 3>{5, 6, 7} &&
             result.clusters[0].first_refs == 1 && result.clusters[0].second_refs == 0 &&
             result.clusters[0].raw_byte == 0x7f && result.clusters[0].raw_trailing == 0x5a,
         "Inspector treated a cluster ID/list as an array index or lost raw metadata");
    need(result.has_positions && result.minimum == std::array<double, 3>{-10, -20, -30} &&
             result.maximum == std::array<double, 3>{100, 101, 102},
         "Graph visualization bounds exclude a measured node layer");
    AiGraphInspection sentinel;
    sentinel.source_sha256 = "last-good";
    sentinel.path_nodes.resize(1);
    sentinel.path_nodes[0].editor_id = 901;
    sentinel.readback.map_revision = 999;
    auto corrupt = bytes;
    corrupt[section(result.readback, "path_links").offset + 2] = 2;
    need(!inspect_ai_graph(corrupt, sentinel, error) && !error.empty(), "Inspection accepted invalid path endpoint");
    untouched(sentinel);
    corrupt = bytes;
    word(corrupt, section(result.readback, "script_nodes").offset, 0x7fc00000);
    need(!inspect_ai_graph(corrupt, sentinel, error), "Inspection accepted NaN coordinates");
    untouched(sentinel);
    AiGraphInspectionOptions options;
    options.memory_budget = 1024u * 1024u;
    AiGraphBytes over_budget(600000);
    need(!inspect_ai_graph(over_budget, sentinel, error, options), "Inspection allocated beyond caller admission");
    untouched(sentinel);
    std::atomic_bool cancelled{true};
    options = {};
    options.cancel = &cancelled;
    need(!inspect_ai_graph(bytes, sentinel, error, options), "Cancelled AI inspection published output");
    untouched(sentinel);
    AiGraph empty;
    empty.hints = {0, 0, 0, 0};
    AiGraphBytes empty_bytes;
    need(encode_ai_graph(empty, empty_bytes, error) && inspect_ai_graph(empty_bytes, result, error) &&
             !result.has_positions && result.raw_hints.size() == 2 && result.path_nodes.empty() &&
             result.script_nodes.empty(),
         "Hint-only manual cover graph fabricated positions");
    const auto directory =
        std::filesystem::current_path() / "build" /
        ("ai-inspection-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(std::filesystem::create_directories(directory), "Cannot create owned AI-inspection fixture directory");
    const auto path = directory / "authored.ain";
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        need(bool(file), "Cannot save authored inspection fixture");
    }
    AiGraphInspection disk;
    need(load_ai_graph_inspection(path, disk, error) && disk.source_sha256 == sha256_hex(bytes) &&
             !disk.source_path.empty() && disk.path_nodes.size() == 2,
         error);
    need(!load_ai_graph_inspection(directory / "missing.ain", sentinel, error), "Inspection opened a missing graph");
    untouched(sentinel);
    MapAiGraphInspectorState panel;
    need(!map_ai_graph_inspection_overlay(panel).graph,
         "AIN inspector enabled a stock overlay without an explicit user action");
}
}
