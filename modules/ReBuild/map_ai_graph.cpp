// Original S3 AI graph57 record codec. Never executes native engine routines.
#include "modules/ReBuild/map_ai_graph.hpp"
#include "modules/ReBuild/map_ai_graph_format.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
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
std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated AIN16-bit field");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated AIN32-bit field");
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i)
        n |= std::uint32_t(b[p + i]) << (i * 8);
    return n;
}
void finite(std::span<const std::uint8_t> b, std::size_t at, std::size_t count)
{
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto f = std::bit_cast<float>(u32(b, at + i * 4));
        need(std::isfinite(f) && std::abs(double(f)) <= 1e9, "AIN record has a nonfinite or excessive float");
    }
}
struct Reader
{
    std::span<const std::uint8_t> source;
    std::size_t at{}, items{};
    std::span<const std::uint8_t> take(std::size_t n)
    {
        need(n <= source.size() - at, "Truncated AIN section");
        auto s = source.subspan(at, n);
        at += n;
        return s;
    }
    std::uint32_t integer()
    {
        auto s = take(4);
        return u32(s, 0);
    }
    std::uint16_t short_integer()
    {
        auto s = take(2);
        return u16(s, 0);
    }
    std::size_t count(std::size_t limit)
    {
        auto n = std::size_t(integer());
        need(n <= limit, "AIN count exceeds its format field range");
        items += n;
        return n;
    }
    AiGraphBytes bytes(std::size_t n)
    {
        auto s = take(n);
        return {s.begin(), s.end()};
    }
};
struct Writer
{
    AiGraphBytes bytes;
    void append(std::span<const std::uint8_t> b) { bytes.insert(bytes.end(), b.begin(), b.end()); }
    void integer(std::uint32_t n)
    {
        std::array<std::uint8_t, 4> b{};
        for (unsigned i = 0; i < 4; ++i)
            b[i] = std::uint8_t(n >> (i * 8));
        append(b);
    }
    void short_integer(std::uint16_t n)
    {
        const std::array<std::uint8_t, 2> b{std::uint8_t(n), std::uint8_t(n >> 8)};
        append(b);
    }
    void byte(std::uint8_t n) { append(std::span<const std::uint8_t>(&n, 1)); }
};
void validate_model(const AiGraph &g)
{
    std::size_t bytes = g.navmesh_crc ? 86 : 82, items = 0;
    auto add = [&](std::size_t n) {
        bytes += n;
    };
    auto records = [&](const AiGraphBytes &b, std::size_t stride, std::size_t limit) {
        need(b.size() % stride == 0 && b.size() / stride <= limit, "AIN record extent exceeds bounded format");
        const auto n = b.size() / stride;
        items += n;
        add(b.size());
        return n;
    };
    need(g.map_revision <= std::uint32_t(std::numeric_limits<std::int32_t>::max()), "Invalid AIN map revision");
    const auto nodes = records(g.path_nodes, 68, ain_format().max_path_nodes);
    const auto links = records(g.path_links, 10, ain_unbounded_count);
    (void)links;
    need(g.editor_ids.size() == nodes * 4, "AIN editor-ID count differs from path-node count");
    add(g.editor_ids.size());
    records(g.traverses, 20, ain_format().max_traverses);
    for (std::size_t off = 0; off < g.path_nodes.size(); off += 68)
    {
        finite(g.path_nodes, off, 9);
        need(g.path_nodes[off + 36] <= 5, "Unknown AIN path-node type");
    }
    for (std::size_t off = 0; off < g.path_links.size(); off += 10)
    {
        const auto a = std::bit_cast<std::int16_t>(u16(g.path_links, off)),
                   b = std::bit_cast<std::int16_t>(u16(g.path_links, off + 2));
        need(a >= 0 && b >= 0 && std::size_t(a) < nodes && std::size_t(b) < nodes && a != b,
             "AIN path link does not reference distinct path nodes");
    }
    for (std::size_t off = 0; off < g.traverses.size(); off += 20)
        finite(g.traverses, off, 4);
    for (const auto &h : g.hulls)
    {
        need(h.zones >= 0 && h.zones <= 65535 && h.words.size() == ((std::size_t(h.bits) + 31) / 32) * 4,
             "AIN hull bit capacity/words disagree");
        add(h.words.size());
    }
    need(g.clusters.size() <= ain_format().max_clusters, "AIN cluster count exceeds the u16 cluster index range");
    items += g.clusters.size();
    for (const auto &c : g.clusters)
    {
        add(26);
        finite(c.header, 5, 3);
        records(c.first_refs, 2, ain_format().max_cluster_refs);
        records(c.second_refs, 2, ain_format().max_cluster_refs);
    }
    records(g.cluster_links, 11, ain_unbounded_count);
    records(g.script_nodes, 20, ain_unbounded_count);
    for (std::size_t off = 0; off < g.script_nodes.size(); off += 20)
        finite(g.script_nodes, off, 3);
    records(g.hints, 2, ain_format().max_hints);
}
}
bool parse_ai_graph(std::span<const std::uint8_t> source, AiGraph &output, std::string &error)
{
    try
    {
        error.clear();
        need(source.size() >= 82, "AIN is shorter than its 82-byte header");
        Reader r{source};
        need(r.integer() == ain_format().version, "AIN version differs from the format profile");
        AiGraph g;
        g.map_revision = r.integer();
        g.map_files_crc = r.integer();
        const auto nodes = r.count(ain_format().max_path_nodes);
        g.path_nodes = r.bytes(nodes * 68);
        const auto links = r.count(ain_unbounded_count);
        g.path_links = r.bytes(links * 10);
        g.editor_ids = r.bytes(nodes * 4);
        const auto traverses = r.short_integer();
        need(traverses <= ain_format().max_traverses, "AIN traverse count exceeds the i16 traverse range");
        r.items += traverses;
        g.traverses = r.bytes(std::size_t(traverses) * 20);
        for (auto &h : g.hulls)
        {
            h.zones = std::bit_cast<std::int32_t>(r.integer());
            h.bits = r.short_integer();
            const auto words = r.short_integer();
            need(words == (std::size_t(h.bits) + 31) / 32, "AIN hull capacity/word count disagree");
            h.words = r.bytes(std::size_t(words) * 4);
        }
        const auto clusters = r.count(ain_format().max_clusters);
        g.clusters.reserve(clusters);
        for (std::size_t i = 0; i < clusters; ++i)
        {
            AiGraphCluster c;
            auto header = r.take(17);
            std::copy(header.begin(), header.end(), c.header.begin());
            const auto first = r.count(ain_format().max_cluster_refs);
            c.first_refs = r.bytes(first * 2);
            const auto second = r.count(ain_format().max_cluster_refs);
            c.second_refs = r.bytes(second * 2);
            c.trailing = r.take(1)[0];
            g.clusters.push_back(std::move(c));
        }
        const auto cluster_links = r.count(ain_unbounded_count);
        g.cluster_links = r.bytes(cluster_links * 11);
        g.compatibility = std::bit_cast<std::int32_t>(r.integer());
        const auto scripts = r.count(ain_unbounded_count);
        g.script_nodes = r.bytes(scripts * 20);
        const auto hints = r.count(ain_format().max_hints);
        g.hints = r.bytes(hints * 2);
        need(source.size() - r.at == 0 || source.size() - r.at == 4, "Unknown/trailing AIN payload remains");
        if (source.size() - r.at == 4)
            g.navmesh_crc = r.integer();
        validate_model(g);
        output = std::move(g);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool encode_ai_graph(const AiGraph &g, AiGraphBytes &output, std::string &error)
{
    try
    {
        error.clear();
        validate_model(g);
        Writer w;
        w.integer(57);
        w.integer(g.map_revision);
        w.integer(g.map_files_crc);
        w.integer(std::uint32_t(g.path_nodes.size() / 68));
        w.append(g.path_nodes);
        w.integer(std::uint32_t(g.path_links.size() / 10));
        w.append(g.path_links);
        w.append(g.editor_ids);
        w.short_integer(std::uint16_t(g.traverses.size() / 20));
        w.append(g.traverses);
        for (const auto &h : g.hulls)
        {
            w.integer(std::bit_cast<std::uint32_t>(h.zones));
            w.short_integer(h.bits);
            w.short_integer(std::uint16_t(h.words.size() / 4));
            w.append(h.words);
        }
        w.integer(std::uint32_t(g.clusters.size()));
        for (const auto &c : g.clusters)
        {
            w.append(c.header);
            w.integer(std::uint32_t(c.first_refs.size() / 2));
            w.append(c.first_refs);
            w.integer(std::uint32_t(c.second_refs.size() / 2));
            w.append(c.second_refs);
            w.byte(c.trailing);
        }
        w.integer(std::uint32_t(g.cluster_links.size() / 11));
        w.append(g.cluster_links);
        w.integer(std::bit_cast<std::uint32_t>(g.compatibility));
        w.integer(std::uint32_t(g.script_nodes.size() / 20));
        w.append(g.script_nodes);
        w.integer(std::uint32_t(g.hints.size() / 2));
        w.append(g.hints);
        if (g.navmesh_crc)
            w.integer(*g.navmesh_crc);
        output = std::move(w.bytes);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
