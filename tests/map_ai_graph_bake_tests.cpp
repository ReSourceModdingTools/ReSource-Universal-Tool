#include "modules/ReBuild/map_ai_graph_bake.hpp"
#include "formats/map_bsp.hpp"
#include <bit>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void bake_need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
std::string cover(const char *type)
{
    return std::string("{\n\"classname\" \"") + type + "\"\n\"origin\" \"1 2 3\"\n\"angles\" \"0 90 0\"\n}\n";
}
}
void test_map_ai_graph_bake()
{
    const AiGraphBytes nav = {
        '1', '2', '3', '4', '5',
        '6', '7', '8', '9'}; // CRC oracle, not a purported NavMesh fixture: caller validates NM structure.
    std::string error;
    AiGraphBytes bytes;
    AiCoverBakeStats stats;
    const auto entities = std::string("{\"classname\" \"worldspawn\"}\n") + cover("info_node_cover_stand") +
                          cover("info_node_cover_crouch") + cover("info_node_cover_vantage");
    bake_need(bake_manual_cover_graph(entities, nav, 30, bytes, stats, error), error.c_str());
    bake_need(stats.cover_hints == 3 && stats.crc_entities == 3 && stats.navmesh_crc == 0xcbf43926u,
              "Manual cover counts or known IEEE NavMesh CRC disagree");
    AiGraph graph;
    bake_need(parse_ai_graph(bytes, graph, error), error.c_str());
    bake_need(graph.compatibility == -1 && graph.path_nodes.size() == 3 * 68 && graph.path_links.empty() &&
                  graph.script_nodes.empty() && graph.hints == AiGraphBytes(6, 0) && graph.map_revision == 30 &&
                  graph.map_files_crc == stats.map_files_crc && graph.navmesh_crc == stats.navmesh_crc,
              "Manual-cover graph node metadata or hint state changed");
    // A converted T4 triangle recorded clockwise when viewed from above.
    // The 2 lifted markers must link on a small hull with an 18-unit step.
    {
        bsp::Container image;
        auto put = [&](unsigned lump, unsigned at, std::uint32_t value) {
            auto &data = image.lumps[lump].bytes;
            if (data.size() < at + 4)
                data.resize(at + 4);
            for (unsigned k = 0; k < 4; ++k)
                data[at + k] = std::uint8_t(value >> (8 * k));
        };
        put(14, 60, std::bit_cast<std::uint32_t>(1.f / 65536.f));
        put(16, 0, 0xeb0280u);
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            put(18, 16 * axis, 0xfe00u);
            put(18, 16 * axis + 8, 512u);
        }
        put(18, 56, 0x14);
        put(18, 60, 0x11);
        unsigned at = 0;
        for (float v : {-512.f, -512.f, 0.f, 0.f, 512.f, 0.f, 512.f, -512.f, 0.f})
        {
            put(3, at, std::bit_cast<std::uint32_t>(v));
            at += 4;
        }
        put(19, 0, 0);
        put(19, 4, 1u << 20);
        const char *points = R"({"classname" "info_node_cover_stand" "origin" "-64 0 20"}
{"classname" "info_node_safe_hint" "origin" "64 0 28"})";
        AiGraphBytes converted;
        AiCoverBakeStats result;
        AiGraph parsed;
        auto bake = [&] {
            bake_need(bake_manual_cover_graph(points, nav, 30, converted, result, error, nullptr, &image),
                      error.c_str());
            bake_need(parse_ai_graph(converted, parsed, error), error.c_str());
        };
        bake();
        bake_need(parsed.path_links.size() == 10 && parsed.path_links[5] == 1,
                  "Converted elevated markers lost their small-hull link");
        bake_need(parsed.path_nodes.size() == 136 && parsed.path_nodes[10] == 0xa0 && parsed.path_nodes[78] == 0xe0,
                  "Ground projection changed serialized AIN marker heights");
        // Navigation must consume the actual prop lanes from the BSP.
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            put(18, 16 * axis, 0xfe00fe00u);
            put(18, 16 * axis + 8, 0x02000200u);
        }
        put(18, 52, 2u << 8);
        put(18, 56, 0x94);
        put(19, 8, 7);

        bake();
        bake_need(parsed.path_links.empty(), "BSP prop obstruction lost during navigation");
        put(18, 56, 0x14); // empty second lane
        bake();
        bake_need(parsed.path_links.size() == 10 && parsed.path_links[5] == 1,
                  "Visual prop box blocked a valid floor link");
        put(19, 4, 1u << 11); // downward-facing surface
        bake();
        bake_need(parsed.path_links.empty(), "Converted ceiling admitted as a walkable floor");
        put(19, 4, 1u << 20);
        put(16, 0, 0x20000u);
        bake();
        bake_need(parsed.path_links.empty(), "Clip-only surface admitted as a walkable floor");
    }
    const auto saved = bytes;
    const auto count = stats.cover_hints;
    for (const char *type : {"info_node_cover_left", "info_node_cover_right", "info_node", "info_hint", "ai_hint"})
    {
        AiGraphBytes authored;
        AiCoverBakeStats result;
        bake_need(bake_manual_cover_graph(cover(type), nav, 30, authored, result, error), error.c_str());
        bake_need(result.path_nodes == (std::string_view(type).starts_with("info_node") ? 1u : 0u) &&
                      result.cover_hints == (std::string_view(type).starts_with("info_node_cover_") ? 1u : 0u),
                  "Incorrect authored AI node or hint count");
    }
    for (const char *unsupported : {"info_node_unknown", "traverse", "trigger_indoor_area", "INFO_NODE_COVER_STAND"})
    {
        bake_need(!bake_manual_cover_graph(cover(unsupported), nav, 30, bytes, stats, error) && bytes == saved &&
                      stats.cover_hints == count,
                  "Unsupported hint participant was silently ignored or changed output");
    }
    auto bad = cover("info_node_cover_stand");
    bad.insert(bad.find('}'), "\"hinttype\" \"32768\"\n");
    bake_need(!bake_manual_cover_graph(bad, nav, 30, bytes, stats, error) && bytes == saved,
              "Out-of-range hint metadata was admitted");
    bad = "{\"classname\" \"info_node_cover_stand\"}";
    bake_need(!bake_manual_cover_graph(bad, nav, 30, bytes, stats, error), "Missing cover origin was admitted");
    bad = cover("info_node_cover_stand");
    bad.replace(bad.find("1 2 3"), 5, "nan 2 3");
    bake_need(!bake_manual_cover_graph(bad, nav, 30, bytes, stats, error), "Nonfinite cover origin was admitted");
    std::string many;
    for (unsigned i = 0; i < 2001; ++i)
        many += cover("info_node_cover_stand");
    bake_need(!bake_manual_cover_graph(many, nav, 30, bytes, stats, error) && bytes == saved,
              "Native hint storage bound was exceeded");
    std::atomic_bool cancelled{true};
    bake_need(!bake_manual_cover_graph(entities, nav, 30, bytes, stats, error, &cancelled) && bytes == saved,
              "Cancelled cover bake changed output");
    bake_need(!bake_manual_cover_graph(entities, {}, 30, bytes, stats, error) && bytes == saved,
              "Missing matching NavMesh was accepted");
    bake_need(bake_manual_cover_graph("{\"classname\" \"worldspawn\"}", nav, 7, bytes, stats, error) &&
                  stats.cover_hints == 0 && stats.map_files_crc == 0,
              "Empty manual-cover profile changed measured zero world seed");
}
}
