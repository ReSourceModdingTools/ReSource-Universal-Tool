// Original independent wire oracle and transactional codec regression checks.
#include "modules/ReBuild/map_ai_graph.hpp"
#include <bit>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
void word(AiGraphBytes &b, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(std::uint8_t(n >> (8 * i)));
}
void half(AiGraphBytes &b, std::uint16_t n)
{
    b.push_back(std::uint8_t(n));
    b.push_back(std::uint8_t(n >> 8));
}
void scalar(AiGraphBytes &b, float n)
{
    word(b, std::bit_cast<std::uint32_t>(n));
}
void overwrite(AiGraphBytes &b, std::size_t p, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b[p + i] = std::uint8_t(n >> (8 * i));
}
const AiGraphSection &section(const AiGraphReadback &r, const char *name)
{
    for (const auto &s : r.sections)
        if (s.name == name)
            return s;
    throw std::runtime_error("Missing independent AIN section");
}
AiGraphBytes oracle()
{
    AiGraphBytes b;
    word(b, 57);
    word(b, 30);
    word(b, 0x12345678);
    word(b, 2);
    for (unsigned i = 0; i < 2; ++i)
    {
        for (unsigned j = 0; j < 9; ++j)
            scalar(b, float(i * 10 + j));
        b.push_back(2);
        word(b, 0xabcdef01);
        for (unsigned j = 0; j < 5; ++j)
            half(b, std::uint16_t(j));
        for (unsigned j = 0; j < 5; ++j)
            b.push_back(std::uint8_t(j + 10));
        half(b, 3);
        half(b, 0xffff);
        for (unsigned j = 0; j < 8; ++j)
            b.push_back(std::uint8_t(j + 20));
    }
    word(b, 1);
    half(b, 0);
    half(b, 1);
    b.push_back(0xab);
    for (unsigned i = 0; i < 5; ++i)
        b.push_back(std::uint8_t(i + 1));
    word(b, 101);
    word(b, 202);
    half(b, 1);
    scalar(b, 0);
    scalar(b, 0);
    scalar(b, 0);
    scalar(b, 1);
    word(b, 0x77);
    word(b, 1);
    half(b, 33);
    half(b, 2);
    word(b, 0xdeadbeef);
    word(b, 1);
    for (unsigned i = 1; i < 5; ++i)
    {
        word(b, 0);
        half(b, 0);
        half(b, 0);
    }
    word(b, 1);
    word(b, 99);
    b.push_back(0x7f);
    scalar(b, 1.25f);
    scalar(b, 2.5f);
    scalar(b, -3);
    word(b, 2);
    half(b, 0xfffe);
    half(b, 4);
    word(b, 1);
    half(b, 0x7fff);
    b.push_back(0x5a);
    word(b, 1);
    half(b, 9);
    half(b, 17);
    word(b, 0x76543210);
    b.push_back(0xa1);
    b.push_back(0xb2);
    b.push_back(0xc3);
    word(b, 21);
    word(b, 2);
    for (unsigned i = 0; i < 2; ++i)
    {
        scalar(b, i ? -10.f : 10.f);
        scalar(b, 20);
        scalar(b, 30);
        word(b, 0x89abcdef);
        word(b, 0x01234567);
    }
    word(b, 2);
    half(b, 0xffff);
    half(b, 0x4444);
    word(b, 0xdeadbeef);
    return b;
}
void owned_stock_proof()
{
    // Read only the retained owned fixture. It is not shipped with the codec and
    // never retrieved from an installation or executed by this test.
    const auto suffix =
        std::filesystem::path("reports/npc-stock-desert-ain/maps/graphs/mp_rr_desertlands_64k_x_64k.ain");
    auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / suffix;
    if (!std::filesystem::is_regular_file(path))
    {
        path = suffix;
        if (!std::filesystem::is_regular_file(path))
        {
            std::fprintf(stderr, "AIN owned stock proof skipped: retained fixture is absent.\n");
            return;
        }
    }
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    need(bool(input), "Cannot open owned AIN stock fixture");
    const auto extent = input.tellg();
    need(extent == std::streampos(635506), "Owned AIN stock fixture differs from reviewed extent");
    AiGraphBytes bytes(static_cast<std::size_t>(extent));
    input.seekg(0);
    input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    need(bool(input) && input.peek() == std::char_traits<char>::eof(),
         "Owned AIN stock fixture read was incomplete or changed");
    std::string error;
    AiGraphReadback r;
    need(validate_ai_graph_bytes(bytes, r, error), error);
    need(r.version == 57 && r.map_revision == 30 && r.map_files_crc == 0 && r.compatibility == 21 &&
             r.navmesh_crc == 3918710850u,
         "Owned AIN header/compatibility/footer differs from reviewed stock");
    const auto &scripts = section(r, "script_nodes");
    need(scripts.offset == 78 && scripts.count == 31771 && scripts.bytes == 635420 &&
             section(r, "path_nodes").count == 0 && section(r, "clusters").count == 0 && section(r, "hints").count == 0,
         "Owned AIN stock section extents differ from reviewed profile");
    AiGraph model;
    need(parse_ai_graph(bytes, model, error), error);
    AiGraphBytes regenerated;
    need(encode_ai_graph(model, regenerated, error) && regenerated == bytes,
         "Owned AIN stock parse/encode was not byte exact");
    std::fprintf(stderr, "AIN owned stock proof passed: 635506 bytes, 31771 script nodes, exact byte roundtrip.\n");
}
}
void test_map_ai_graph()
{
    std::string error;
    const auto expected = oracle();
    need(expected.size() == 355, "Independent AIN mixed-section byte oracle size is wrong");
    AiGraphReadback r;
    need(validate_ai_graph_bytes(expected, r, error), error);
    need(r.bytes == 355 && r.aggregate_items == 13 && r.version == 57 && r.map_revision == 30 &&
             r.map_files_crc == 0x12345678 && r.compatibility == 21 && r.navmesh_crc == 0xdeadbeef,
         "AIN independent metadata readback differs");
    struct Expected
    {
        const char *name;
        std::size_t offset, bytes, count;
    };
    const Expected extents[] = {
        {"path_nodes", 16, 136, 2},   {"path_links", 156, 10, 1},    {"editor_ids", 166, 8, 2},
        {"traverses", 176, 20, 1},    {"hull_0", 196, 16, 2},        {"hull_4", 236, 8, 0},
        {"clusters", 248, 32, 1},     {"cluster_links", 284, 11, 1}, {"compatibility", 295, 4, 1},
        {"script_nodes", 303, 40, 2}, {"hints", 347, 4, 2},          {"navmesh_crc", 351, 4, 1}};
    for (const auto &e : extents)
    {
        const auto &s = section(r, e.name);
        need(s.offset == e.offset && s.bytes == e.bytes && s.count == e.count,
             "AIN independent section boundaries differ from wire oracle");
    }
    AiGraph model;
    need(parse_ai_graph(expected, model, error), error);
    AiGraphBytes regenerated;
    need(encode_ai_graph(model, regenerated, error) && regenerated == expected,
         "Mixed-section AIN codec lost opaque data or inserted runtime padding");
    need(model.path_nodes.size() == 136 && model.editor_ids.size() == 8 && model.cluster_links.size() == 11 &&
             model.clusters[0].first_refs[0] == 0xfe && model.clusters[0].header[0] == 99 && model.hints[0] == 0xff,
         "AIN opaque/reference payload changed");
    auto rejected = [&](const AiGraphBytes &bytes) {
        AiGraphReadback out;
        out.bytes = 91;
        out.version = 92;
        out.sections.push_back({"sentinel", 1, 2, 3});
        need(!validate_ai_graph_bytes(bytes, out, error) && !error.empty() && out.bytes == 91 && out.version == 92 &&
                 out.sections.size() == 1 && out.sections[0].name == "sentinel",
             "Refused byte validation changed readback or omitted explanation");
        AiGraph parsed;
        parsed.map_revision = 123;
        parsed.script_nodes = {1, 2, 3};
        need(!parse_ai_graph(bytes, parsed, error) && !error.empty() && parsed.map_revision == 123 &&
                 parsed.script_nodes == AiGraphBytes({1, 2, 3}),
             "Refused AIN parse changed model");
    };
    for (std::size_t size = 0; size < expected.size(); ++size)
        if (size != 351)
            rejected(AiGraphBytes(expected.begin(), expected.begin() + size));
    auto no_footer = expected;
    no_footer.resize(351);
    need(validate_ai_graph_bytes(no_footer, r, error) && !r.navmesh_crc && parse_ai_graph(no_footer, model, error) &&
             encode_ai_graph(model, regenerated, error) && regenerated == no_footer,
         "AIN optional footer profile failed byte preservation");
    auto corrupt = expected;
    corrupt.push_back(0);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 0, 58);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 4, 0xffffffff);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 12, 8001);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 12, 0xffffffff);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 16, 0x7fc00000);
    rejected(corrupt);
    corrupt = expected;
    corrupt[52] = 6;
    rejected(corrupt);
    corrupt = expected;
    corrupt[156] = 2;
    rejected(corrupt);
    corrupt = expected;
    corrupt[156] = 0xff;
    corrupt[157] = 0xff;
    rejected(corrupt);
    corrupt = expected;
    corrupt[158] = 0;
    rejected(corrupt);
    corrupt = expected;
    corrupt[174] = 0;
    corrupt[175] = 0x80;
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 196, 0xffffffff);
    rejected(corrupt);
    corrupt = expected;
    corrupt[202] = 1;
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 265, 65537);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 303, 0x7f800000);
    rejected(corrupt);
    corrupt = expected;
    overwrite(corrupt, 343, 2001);
    rejected(corrupt);
    AiGraph invalid;
    invalid.path_nodes.resize(67);
    regenerated = {91, 92, 93};
    need(!encode_ai_graph(invalid, regenerated, error) && regenerated == AiGraphBytes({91, 92, 93}) && !error.empty(),
         "Refused AIN encode changed byte output");
    AiGraph empty;
    need(encode_ai_graph(empty, regenerated, error) && regenerated.size() == 82 &&
             validate_ai_graph_bytes(regenerated, r, error),
         "Empty AIN base profile differs from82 bytes");
    empty.navmesh_crc = 0;
    need(encode_ai_graph(empty, regenerated, error) && regenerated.size() == 86 &&
             validate_ai_graph_bytes(regenerated, r, error) && r.navmesh_crc == 0,
         "Empty AIN footer profile differs from86 bytes");
    owned_stock_proof();
}
}
