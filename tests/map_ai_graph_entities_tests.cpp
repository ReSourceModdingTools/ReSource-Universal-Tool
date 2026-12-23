// Original raw-entity CRC fixtures. Expected checksums were independently
// calculated from literal raw slices with a reflected-CRC arithmetic oracle.
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include <stdexcept>
#include <string_view>
namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
std::span<const std::uint8_t> bytes(std::string_view s)
{
    return {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()};
}
}
void test_map_ai_graph_entities()
{
    std::string error;
    AiGraphEntityAudit audit;
    const std::string simple = "{\"classname\" \"info_hint\" \"origin\" \"1 2 3\"}";
    need(audit_ai_graph_entities(bytes(simple), 0, audit, error) && audit.seed == 0 && audit.crc == 0x8585a3f5u &&
             audit.checksummed_entities == 1 && audit.checksummed_bytes == 40,
         "Raw entity CRC does not match no-XOR literal oracle");
    need(audit.entities.size() == 1 && audit.entities[0].raw_begin == 1 && audit.entities[0].raw_end == 41 &&
             audit.entities[0].classname == "info_hint" && audit.entities[0].fields.size() == 2 &&
             audit.entities[0].fields[1].second == "1 2 3",
         "Entity audit lost exact raw bounds, classname or ordered fields");
    need(audit_ai_graph_entities(bytes(simple), 0x12345678, audit, error) && audit.crc == 0x3b4095b5u,
         "Entity CRC ignored explicit seed or applied standard CRC conditioning");
    const std::string spaced = "{\n\"classname\" \"info_node_cover_stand\"\n\"origin\" \"1 2 3\" \n}";
    need(audit_ai_graph_entities(bytes(spaced), 0, audit, error) && audit.crc == 0x5651cfaeu &&
             audit.entities[0].raw_end == 54 && audit.checksummed_bytes == 53,
         "Entity CRC trimmed leading/internal whitespace or included closing-brace whitespace");
    need(audit_ai_graph_entities(bytes("{\"classname\" info_hint \"x\" y}"), 0, audit, error) &&
             audit.crc == 0xa1fef24bu && audit.checksummed_bytes == 27,
         "Bare native token end did not match raw slice oracle");
    auto tail = simple;
    tail.insert(tail.size() - 1, " \t// excluded tail comment\r\n ");
    need(audit_ai_graph_entities(bytes(tail), 0, audit, error) && audit.crc == 0x8585a3f5u,
         "Trailing whitespace/comments before closing brace affected checksum");
    auto internal = simple;
    internal.insert(internal.find("\"origin\""), "// included interior comment\n");
    need(audit_ai_graph_entities(bytes(internal), 0, audit, error) && audit.crc != 0x8585a3f5u,
         "Interior comment bytes were incorrectly omitted from raw checksum");
    const std::string excluded = "{\"classname\" \"worldspawn\" \"message\" \"ignore me\"}";
    auto joined = excluded + simple + excluded;
    AiGraphEntityAudit first;
    need(audit_ai_graph_entities(bytes(joined), 0, first, error) && first.crc == 0x8585a3f5u &&
             first.entities.size() == 3 && first.entities[1].checksummed && !first.entities[0].checksummed &&
             !first.entities[2].checksummed,
         "Non-AI entities entered CRC or input ordering changed");
    auto twice = simple + simple;
    AiGraphEntityAudit a, b;
    need(audit_ai_graph_entities(bytes(simple), 0, a, error) &&
             audit_ai_graph_entities(bytes(simple), a.crc, b, error) &&
             audit_ai_graph_entities(bytes(twice), 0, audit, error) && audit.crc == b.crc &&
             audit.checksummed_entities == 2 && audit.checksummed_bytes == 80,
         "Entity CRC did not append filtered slices sequentially");
    for (const char *name :
         {"info_node", "info_node_cover_stand", "info_nodeXYZ", "info_hint", "traverse", "trigger_indoor_area"})
    {
        const auto entity = std::string("{\"classname\" \"") + name + "\"}";
        need(audit_ai_graph_entities(bytes(entity), 0, audit, error) && audit.checksummed_entities == 1,
             "Native case-sensitive checksum class filter excluded admitted class");
    }
    for (const char *name : {"Info_node_cover_stand", "info_hint_extra", "traverse_extra", "trigger_indoor_area_extra",
                             "ai_hint", "worldspawn"})
    {
        const auto entity = std::string("{\"classname\" \"") + name + "\"}";
        need(audit_ai_graph_entities(bytes(entity), 91, audit, error) && audit.checksummed_entities == 0 &&
                 audit.crc == 91,
             "Checksum class filter broadened beyond measured native match");
    }
    auto terminated = simple;
    terminated.push_back('\0');
    need(audit_ai_graph_entities(bytes(terminated), 0, audit, error) && audit.crc == 0x8585a3f5u,
         "Optional final BSP NUL entered checksum");
    need(audit_ai_graph_entities({}, 73, audit, error) && audit.entities.empty() && audit.crc == 73,
         "Empty entity stream changed seed or invented records");
    auto rejected = [&](std::string_view input) {
        AiGraphEntityAudit out;
        out.seed = 91;
        out.crc = 92;
        out.checksummed_entities = 93;
        out.entities.push_back({"sentinel", {}, 1, 2, true});
        need(!audit_ai_graph_entities(bytes(input), 0, out, error) && !error.empty() && out.seed == 91 &&
                 out.crc == 92 && out.checksummed_entities == 93 && out.entities.size() == 1 &&
                 out.entities[0].classname == "sentinel",
             "Refused entity audit changed output or omitted diagnostic");
    };
    rejected("{\"classname\" \"info_hint\"");
    rejected("{\"classname\"}");
    rejected("{\"classname\" {}}");
    rejected("{\"classname\" \"info_hint\" {\"nested\" \"value\"}}");
    rejected("{}");
    rejected("{\"origin\" \"0 0 0\"}");
    rejected("{\"ClassName\" \"info_hint\"}");
    rejected("{\"classname\" \"info_hint\" \"classname\" \"worldspawn\"}");
    rejected("{\"classname\" \"info_hint\" \"CLASSNAME\" \"info_hint\"}");
    rejected("{\"classname\" \"info_hint\" \"origin\" \"0 0 0\" \"Origin\" \"1 1 1\"}");
    rejected(simple + "garbage");
    rejected(simple + ")");
    rejected("{\"classname\" \"info_hint\" /* unsupported */}");
    rejected("{\"classname\" \"info_hint\" \"value\" \"escaped\\\"quote\"}");
    rejected("{\"classname\" \"info_hint\" \"value\" '}");
    rejected("{\"classname\" \"info hint\"}");
    rejected("{\"classname\" \"info_hint\" \"value\" \"line\nbreak\"}");
    auto embedded = simple;
    embedded.insert(2, 1, '\0');
    rejected(embedded);
    terminated.push_back('\0');
    rejected(terminated);
    auto non_ascii = simple;
    non_ascii.insert(non_ascii.size() - 1, 1, char(0x80));
    rejected(non_ascii);
    auto token_limit = std::string("{\"classname\" \"worldspawn\" \"payload\" \"") + std::string(2047, 'a') + "\"}";
    need(audit_ai_graph_entities(bytes(token_limit), 0, audit, error), "Exact native token capacity was rejected");
    token_limit.insert(token_limit.size() - 2, 1, 'a');
    rejected(token_limit);
    std::string too_many;
    const std::string row = "{\"classname\" \"worldspawn\"}";
    too_many.reserve(row.size() * 65537);
    for (unsigned i = 0; i < 65537; ++i)
        too_many += row;
    need(audit_ai_graph_entities(bytes(too_many), 0, audit, error) && audit.entities.size() == 65537 &&
             audit.checksummed_entities == 0,
         "Large entity stream was refused by a fixed entity count instead of the memory budget");
}
}
