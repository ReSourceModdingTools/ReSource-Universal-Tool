// Original independent byte walk. Does not call the AIN producer or parser.
#include "modules/ReBuild/map_ai_graph.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include <bit>
#include <cmath>
#include <stdexcept>

namespace rsr::map
{
namespace
{
struct Audit
{
    std::span<const std::uint8_t> bytes;
    std::size_t offset{}, items{};
    AiGraphReadback staged;
    [[noreturn]] void fail(const char *why) const
    {
        throw std::runtime_error(std::string("AIN byte validation at ") + std::to_string(offset) + ": " + why);
    }
    void require(bool pass, const char *why) const
    {
        if (!pass)
            fail(why);
    }
    std::uint16_t little16()
    {
        require(offset <= bytes.size() && bytes.size() - offset >= 2, "truncated 16-bit field");
        const auto value = std::uint16_t(bytes[offset]) | (std::uint16_t(bytes[offset + 1]) << 8);
        offset += 2;
        return value;
    }
    std::uint32_t little32()
    {
        require(offset <= bytes.size() && bytes.size() - offset >= 4, "truncated 32-bit field");
        std::uint32_t value{};
        for (unsigned i = 0; i < 4; ++i)
            value |= std::uint32_t(bytes[offset + i]) << (i * 8);
        offset += 4;
        return value;
    }
    std::size_t count(std::size_t maximum)
    {
        const auto value = little32();
        require(value <= maximum, "negative or excessive section count");
        charge(value);
        return value;
    }
    void charge(std::size_t value) { items += value; }
    std::size_t records(std::size_t count, std::size_t stride)
    {
        require(offset <= bytes.size() && count <= (bytes.size() - offset) / stride,
                "record extent exceeds remaining bytes");
        const auto begin = offset;
        offset += count * stride;
        return begin;
    }
    std::uint32_t word_at(std::size_t at) const
    {
        require(at <= bytes.size() && bytes.size() - at >= 4, "truncated numeric field");
        return std::uint32_t(bytes[at]) | (std::uint32_t(bytes[at + 1]) << 8) | (std::uint32_t(bytes[at + 2]) << 16) |
               (std::uint32_t(bytes[at + 3]) << 24);
    }
    void floats(std::size_t begin, std::size_t count) const
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto value = std::bit_cast<float>(word_at(begin + i * 4));
            require(std::isfinite(value) && std::abs(double(value)) <= 1e9,
                    "nonfinite or excessive floating-point field");
        }
    }
    void section(const char *name, std::size_t begin, std::size_t count)
    {
        staged.sections.push_back({name, begin, offset - begin, count});
    }
};
}
bool validate_ai_graph_bytes(std::span<const std::uint8_t> bytes, AiGraphReadback &output, std::string &error)
{
    try
    {
        Audit a{bytes};
        a.require(bytes.size() >= 82, "file is shorter than the 82-byte header");
        a.staged.version = a.little32();
        a.require(a.staged.version == ain_format().version, "graph version differs from the format profile");
        a.staged.map_revision = a.little32();
        a.require(a.staged.map_revision <= 0x7fffffffu, "negative map revision");
        a.staged.map_files_crc = a.little32();
        a.section("header", 0, 1);
        const auto nodes = a.count(ain_format().max_path_nodes);
        auto begin = a.records(nodes, 68);
        for (std::size_t i = 0; i < nodes; ++i)
        {
            a.floats(begin + i * 68, 9);
            a.require(bytes[begin + i * 68 + 36] <= 5, "unsupported path-node type");
        }
        a.section("path_nodes", begin, nodes);
        const auto links = a.count(ain_unbounded_count);
        begin = a.records(links, 10);
        for (std::size_t i = 0; i < links; ++i)
        {
            const auto at = begin + i * 10;
            const auto first = std::uint16_t(bytes[at]) | (std::uint16_t(bytes[at + 1]) << 8),
                       second = std::uint16_t(bytes[at + 2]) | (std::uint16_t(bytes[at + 3]) << 8);
            a.require(first < 0x8000 && second < 0x8000 && first < nodes && second < nodes && first != second,
                      "link endpoint is not a distinct valid path-node index");
        }
        a.section("path_links", begin, links);
        begin = a.records(nodes, 4);
        a.section("editor_ids", begin, nodes);
        const auto traverses = a.little16();
        a.require(traverses <= ain_format().max_traverses, "traverse count exceeds the i16 traverse range");
        a.charge(traverses);
        begin = a.records(traverses, 20);
        for (std::size_t i = 0; i < traverses; ++i)
            a.floats(begin + i * 20, 4);
        a.section("traverses", begin, traverses);
        for (unsigned i = 0; i < 5; ++i)
        {
            begin = a.offset;
            const auto zones = a.little32();
            a.require(zones <= 65535, "negative or excessive hull zone count");
            const auto bits = a.little16(), words = a.little16();
            a.require(words == (std::size_t(bits) + 31) / 32, "hull bit count and word count disagree");
            a.records(words, 4);
            const auto name = "hull_" + std::to_string(i);
            a.section(name.c_str(), begin, words);
        }
        const auto clusters = a.count(ain_format().max_clusters);
        begin = a.offset;
        for (std::size_t i = 0; i < clusters; ++i)
        {
            const auto header = a.records(1, 17);
            a.floats(header + 5, 3);
            const auto first = a.count(ain_format().max_cluster_refs);
            a.records(first, 2);
            const auto second = a.count(ain_format().max_cluster_refs);
            a.records(second, 2);
            a.records(1, 1);
        }
        a.section("clusters", begin, clusters);
        const auto cluster_links = a.count(ain_unbounded_count);
        begin = a.records(cluster_links, 11);
        a.section("cluster_links", begin, cluster_links);
        begin = a.offset;
        a.staged.compatibility = std::bit_cast<std::int32_t>(a.little32());
        a.section("compatibility", begin, 1);
        const auto scripts = a.count(ain_unbounded_count);
        begin = a.records(scripts, 20);
        for (std::size_t i = 0; i < scripts; ++i)
            a.floats(begin + i * 20, 3);
        a.section("script_nodes", begin, scripts);
        const auto hints = a.count(ain_format().max_hints);
        begin = a.records(hints, 2);
        a.section("hints", begin, hints);
        const auto remaining = bytes.size() - a.offset;
        a.require(remaining == 0 || remaining == 4, "unknown trailing payload or partial CRC footer");
        if (remaining)
        {
            begin = a.offset;
            a.staged.navmesh_crc = a.little32();
            a.section("navmesh_crc", begin, 1);
        }
        a.staged.bytes = bytes.size();
        a.staged.aggregate_items = a.items;
        output = std::move(a.staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
