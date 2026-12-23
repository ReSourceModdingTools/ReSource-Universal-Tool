// Original typed readback from the independently checked wire section ranges.
#include "modules/ReBuild/map_ai_graph_inspect.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <bit>
#include <fstream>
#include <stdexcept>
namespace rsr::map
{
namespace
{
constexpr std::size_t mib = 1024u * 1024u;
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void cancel(const AiGraphInspectionOptions &o)
{
    need(!o.cancel || !o.cancel->load(std::memory_order_relaxed), "AI graph inspection cancelled");
}
void limits(AiGraphInspectionOptions &o)
{
    o.memory_budget = map_memory_budget(o.memory_budget);
    need(o.memory_budget >= mib, "AI graph inspection budget must be at least 1 MiB");
    cancel(o);
}
std::uint16_t half(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 2 <= b.size() - p, "Truncated AI inspection short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t word(std::span<const std::uint8_t> b, std::size_t p)
{
    need(p <= b.size() && 4 <= b.size() - p, "Truncated AI inspection integer");
    return std::uint32_t(half(b, p)) | std::uint32_t(half(b, p + 2)) << 16;
}
float scalar(std::span<const std::uint8_t> b, std::size_t p)
{
    return std::bit_cast<float>(word(b, p));
}
const AiGraphSection &section(const AiGraphReadback &r, const char *name)
{
    for (const auto &s : r.sections)
        if (s.name == name)
            return s;
    throw std::runtime_error("Missing independently validated AIN section");
}
void extend(AiGraphInspection &out, std::array<float, 3> position)
{
    if (!out.has_positions)
    {
        for (unsigned a = 0; a < 3; ++a)
            out.minimum[a] = out.maximum[a] = position[a];
        out.has_positions = true;
    }
    else
        for (unsigned a = 0; a < 3; ++a)
        {
            out.minimum[a] = std::min(out.minimum[a], double(position[a]));
            out.maximum[a] = std::max(out.maximum[a], double(position[a]));
        }
}
}
bool inspect_ai_graph(std::span<const std::uint8_t> bytes, AiGraphInspection &output, std::string &error,
                      AiGraphInspectionOptions o)
{
    error.clear();
    try
    {
        limits(o);
        need(bytes.size() >= 82 && bytes.size() <= o.memory_budget / 2,
             "AIN input exceeds inspection byte/memory admission");
        AiGraphReadback readback;
        if (!validate_ai_graph_bytes(bytes, readback, error))
            return false;
        cancel(o);
        const auto &nodes = section(readback, "path_nodes");
        const auto &links = section(readback, "path_links");
        const auto &scripts = section(readback, "script_nodes");
        const auto &clusters = section(readback, "clusters");
        const auto &hints = section(readback, "hints");
        const auto retained = nodes.count * sizeof(AiInspectPathNode) + links.count * sizeof(AiInspectPathLink) +
                              scripts.count * sizeof(AiInspectScriptNode) + clusters.count * sizeof(AiInspectCluster) +
                              hints.bytes + 16384;
        need(retained <= o.memory_budget - bytes.size() * 2, "Decoded AI inspection exceeds selected memory admission");
        AiGraphInspection out;
        out.path_nodes.reserve(nodes.count);
        out.path_links.reserve(links.count);
        out.script_nodes.reserve(scripts.count);
        out.clusters.reserve(clusters.count);
        out.raw_hints.reserve(hints.count);
        out.retained_bytes = retained;
        const auto ids = section(readback, "editor_ids").offset;
        for (std::size_t i = 0; i < nodes.count; ++i)
        {
            if ((i & 255) == 0)
                cancel(o);
            const auto at = nodes.offset + i * 68;
            AiInspectPathNode node;
            std::copy_n(bytes.data() + at, node.packed.size(), node.packed.begin());
            for (unsigned a = 0; a < 3; ++a)
                node.position[a] = scalar(bytes, at + a * 4);
            node.yaw = scalar(bytes, at + 12);
            for (unsigned hull = 0; hull < 5; ++hull)
                node.hull_offsets[hull] = scalar(bytes, at + 16 + hull * 4);
            node.raw_type = bytes[at + 36];
            node.raw_info = word(bytes, at + 37);
            node.editor_id = std::bit_cast<std::int32_t>(word(bytes, ids + i * 4));
            extend(out, node.position);
            out.path_nodes.push_back(node);
        }
        for (std::size_t i = 0; i < links.count; ++i)
        {
            if ((i & 1023) == 0)
                cancel(o);
            const auto at = links.offset + i * 10;
            AiInspectPathLink link;
            std::copy_n(bytes.data() + at, link.packed.size(), link.packed.begin());
            link.from = half(bytes, at);
            link.to = half(bytes, at + 2);
            link.raw_byte = bytes[at + 4];
            for (unsigned h = 0; h < 5; ++h)
                link.raw_movement[h] = bytes[at + 5 + h];
            out.path_links.push_back(link);
        }
        for (unsigned hull = 0; hull < 5; ++hull)
        {
            cancel(o);
            const auto s = section(readback, ("hull_" + std::to_string(hull)).c_str());
            auto &h = out.hulls[hull];
            h.zones = std::bit_cast<std::int32_t>(word(bytes, s.offset));
            h.bits = half(bytes, s.offset + 4);
            h.words = half(bytes, s.offset + 6);
            for (std::size_t bit = 0; bit < h.bits; ++bit)
                h.set_bits += (bytes[s.offset + 8 + bit / 8] >> (bit % 8)) & 1;
        }
        auto cluster_cursor = clusters.offset;
        for (std::size_t i = 0; i < clusters.count; ++i)
        {
            if ((i & 255) == 0)
                cancel(o);
            AiInspectCluster cluster;
            cluster.id = std::bit_cast<std::int32_t>(word(bytes, cluster_cursor));
            cluster.raw_byte = bytes[cluster_cursor + 4];
            for (unsigned a = 0; a < 3; ++a)
                cluster.position[a] = scalar(bytes, cluster_cursor + 5 + a * 4);
            cluster_cursor += 17;
            cluster.first_refs = word(bytes, cluster_cursor);
            cluster_cursor += 4 + cluster.first_refs * 2;
            cluster.second_refs = word(bytes, cluster_cursor);
            cluster_cursor += 4 + cluster.second_refs * 2;
            cluster.raw_trailing = bytes[cluster_cursor++];
            extend(out, cluster.position);
            out.clusters.push_back(cluster);
        }
        for (std::size_t i = 0; i < scripts.count; ++i)
        {
            if ((i & 255) == 0)
                cancel(o);
            const auto at = scripts.offset + i * 20;
            AiInspectScriptNode node;
            for (unsigned a = 0; a < 3; ++a)
                node.position[a] = scalar(bytes, at + a * 4);
            node.raw_bits = std::uint64_t(word(bytes, at + 12)) | std::uint64_t(word(bytes, at + 16)) << 32;
            for (unsigned bit = 0; bit < 64; ++bit)
                out.script_bit_counts[bit] += (node.raw_bits >> bit) & 1;
            extend(out, node.position);
            out.script_nodes.push_back(node);
        }
        for (std::size_t i = 0; i < hints.count; ++i)
            out.raw_hints.push_back(half(bytes, hints.offset + i * 2));
        cancel(o);
        out.source_sha256 = sha256_hex(bytes);
        out.readback = std::move(readback);
        out.structural_ready = true;
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool load_ai_graph_inspection(const std::filesystem::path &path, AiGraphInspection &output, std::string &error,
                              AiGraphInspectionOptions o)
{
    error.clear();
    try
    {
        limits(o);
        need(!path.empty(), "Choose an AIN graph for read-only inspection");
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        need(bool(input), "Cannot open AIN graph for inspection");
        const auto extent = input.tellg();
        need(extent >= 82 && std::uint64_t(extent) <= o.memory_budget / 2,
             "AIN file exceeds inspection byte/memory admission");
        AiGraphBytes bytes(static_cast<std::size_t>(extent));
        input.seekg(0);
        for (std::size_t at = 0; at < bytes.size();)
        {
            cancel(o);
            const auto count = std::min<std::size_t>(65536, bytes.size() - at);
            input.read(reinterpret_cast<char *>(bytes.data() + at), std::streamsize(count));
            need(std::size_t(input.gcount()) == count, "AIN graph was truncated during reading");
            at += count;
        }
        need(input.peek() == std::char_traits<char>::eof(), "AIN graph changed size while reading");
        AiGraphInspection out;
        if (!inspect_ai_graph(bytes, out, error, o))
            return false;
        out.source_path = path_text(path);
        cancel(o);
        output = std::move(out);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
