// Original portal construction for the S3 record consumers.
// S3: target-cell+6; ordinary interior clipping;
// BSP node/terminal traversal. No game implementation copied.
#include "modules/ReBuild/map_water_spatial.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>

namespace rsr::map
{
namespace
{
using Point = std::array<float, 3>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t read(const std::vector<std::uint8_t> &b, std::size_t at)
{
    need(at + 4 <= b.size(), "Truncated cell BSP structure");
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
        v |= std::uint32_t(b[at + i]) << (8 * i);
    return v;
}
void put16(std::vector<std::uint8_t> &b, std::size_t v)
{
    need(v <= 65535, "Portal ushort field overflow");
    b.push_back(static_cast<std::uint8_t>(v));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
void put32(std::vector<std::uint8_t> &b, std::uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i)
        b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
void include_bounds(CompileBounds &a, const CompileBounds &b)
{
    a.minimum = {std::min(a.minimum.x, b.minimum.x), std::min(a.minimum.y, b.minimum.y),
                 std::min(a.minimum.z, b.minimum.z)};
    a.maximum = {std::max(a.maximum.x, b.maximum.x), std::max(a.maximum.y, b.maximum.y),
                 std::max(a.maximum.z, b.maximum.z)};
}
// Portal results of one cell job, u32 {portal, clip} pairs from +0xC to the counter at +0x100C.
constexpr std::size_t engine_cell_portals = (0x100c - 0xc) / 8;
}
bool encode_portal_graph(std::span<const PortalRow> rows, std::array<bsp::Lump, 128> &lumps, PortalGraphCounts &counts,
                         std::string &error)
{
    error.clear();
    try
    {
        counts = {};
        if (rows.empty())
            return true;
        // Sides on one axis-parallel line, merged where they overlap or meet.
        struct Segment
        {
            float low, high;
            std::uint32_t edge;
        };
        using Line = std::tuple<unsigned, float, float>;
        constexpr std::uint32_t unset = 0xffffffffu;
        auto line_of = [](const Point &p, unsigned axis) { return Line{axis, p[(axis + 1) % 3], p[(axis + 2) % 3]}; };
        struct Polygon
        {
            std::array<Point, 4> corners;
            std::uint32_t first, plane;
        };
        std::vector<Polygon> polygons;
        std::map<std::tuple<unsigned, Point, Point>, std::size_t> polygon_ids;
        std::vector<std::size_t> row_polygon;
        std::vector<Point> vertices{Point{}}; // row 0 is never referenced
        std::map<Point, std::uint32_t> vertex_ids;
        std::map<Line, std::vector<Segment>> lines;
        std::map<std::pair<unsigned, float>, std::uint32_t> planes;
        for (const auto &row : rows)
        {
            const auto &a = row.bounds.minimum, &b = row.bounds.maximum;
            const std::array<double, 3> from{a.x, a.y, a.z}, to{b.x, b.y, b.z};
            need(row.axis < 3 && row.side <= 1 && row.type <= 3, "Invalid portal axis, side or type");
            Point lo, hi;
            for (unsigned k = 0; k < 3; ++k)
            {
                need(std::isfinite(from[k]) && std::isfinite(to[k]) && double(float(from[k])) == from[k] &&
                         double(float(to[k])) == to[k] && (k == row.axis ? from[k] == to[k] : from[k] < to[k]),
                     "Portal must be an exact axis-aligned rectangle");
                lo[k] = from[k] == 0 ? 0.f : float(from[k]);
                hi[k] = to[k] == 0 ? 0.f : float(to[k]);
            }
            const auto [known, added] = polygon_ids.try_emplace({row.axis, lo, hi}, polygons.size());
            row_polygon.push_back(known->second);
            if (!added)
                continue;
            // Counterclockwise about the plane's positive normal, whichever side owns the row.
            const unsigned u = (row.axis + 1) % 3, v = (row.axis + 2) % 3;
            Polygon polygon{{lo, lo, hi, hi}, static_cast<std::uint32_t>(polygons.size() * 4), 0};
            polygon.corners[1][u] = hi[u];
            polygon.corners[3][u] = lo[u];
            const auto [plane, fresh] =
                planes.try_emplace({row.axis, lo[row.axis]}, static_cast<std::uint32_t>(lumps[1].bytes.size() / 16));
            if (fresh)
            {
                for (unsigned k = 0; k < 3; ++k)
                    put32(lumps[1].bytes, std::bit_cast<std::uint32_t>(k == row.axis ? 1.f : 0.f));
                put32(lumps[1].bytes, std::bit_cast<std::uint32_t>(lo[row.axis]));
            }
            polygon.plane = plane->second;
            for (unsigned k = 0; k < 4; ++k)
            {
                const auto &corner = polygon.corners[k];
                if (vertex_ids.try_emplace(corner, static_cast<std::uint32_t>(vertices.size())).second)
                    vertices.push_back(corner);
                const unsigned axis = k & 1 ? v : u;
                lines[line_of(corner, axis)].push_back({lo[axis], hi[axis], unset});
            }
            polygons.push_back(polygon);
        }
        // Vertex ids are u16 with 0xffff as the empty lane of lump 0x73.
        need(vertices.size() <= 65535, "Portal vertices exceed the 16-bit vertex index");
        for (auto &[line, segments] : lines)
        {
            std::sort(segments.begin(), segments.end(), [](const Segment &a, const Segment &b) { return a.low < b.low; });
            std::size_t last = 0;
            for (std::size_t i = 1; i < segments.size(); ++i)
                if (segments[i].low <= segments[last].high)
                    segments[last].high = std::max(segments[last].high, segments[i].high);
                else
                    segments[++last] = segments[i];
            segments.resize(last + 1);
        }
        auto segment_at = [&](const Point &p, unsigned axis) -> Segment * {
            const auto line = lines.find(line_of(p, axis));
            if (line == lines.end())
                return nullptr;
            auto next = std::upper_bound(line->second.begin(), line->second.end(), p[axis],
                                         [](float at, const Segment &s) { return at < s.low; });
            if (next == line->second.begin() || (--next)->high < p[axis])
                return nullptr;
            return &*next;
        };
        // Edges are numbered, and run, in the direction of their first use.
        struct Edge
        {
            std::uint32_t from, to;
            bool rising;
        };
        std::vector<Edge> edges;
        for (const auto &polygon : polygons)
            for (unsigned k = 0; k < 4; ++k)
            {
                const auto &before = polygon.corners[(k + 3) % 4], &corner = polygon.corners[k];
                unsigned axis = 0;
                while (before[axis] == corner[axis])
                    ++axis;
                const bool rising = corner[axis] > before[axis];
                auto *segment = segment_at(corner, axis);
                need(segment, "Portal side has no edge");
                if (segment->edge == unset)
                {
                    Point low = corner, high = corner;
                    low[axis] = segment->low;
                    high[axis] = segment->high;
                    const auto a = vertex_ids.at(low), b = vertex_ids.at(high);
                    segment->edge = static_cast<std::uint32_t>(edges.size());
                    edges.push_back(rising ? Edge{a, b, rising} : Edge{b, a, rising});
                }
                // Lump 0x71 keeps the direction in bit 0, which leaves 15 bits for the edge.
                need(segment->edge < 32768, "Portal edges exceed the 15-bit edge index");
                put16(lumps[0x70].bytes, vertex_ids.at(corner));
                put16(lumps[0x71].bytes, segment->edge << 1 | std::uint32_t(edges[segment->edge].rising != rising));
            }
        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            const auto &polygon = polygons[row_polygon[i]];
            auto &out = lumps[0x6c].bytes;
            out.insert(out.end(), {rows[i].side, rows[i].type, std::uint8_t(polygon.corners.size()), std::uint8_t(0)});
            put16(out, polygon.first);
            put16(out, rows[i].target);
            put32(out, polygon.plane);
        }
        for (const auto &edge : edges)
        {
            put16(lumps[0x6e].bytes, edge.from);
            put16(lumps[0x6e].bytes, edge.to);
        }
        // Every edge through a vertex, inner points included, and from that the crossings of each edge.
        std::vector<std::map<std::uint32_t, std::uint32_t>> crossings(edges.size());
        for (std::size_t id = 0; id < vertices.size(); ++id)
        {
            std::vector<std::uint32_t> through;
            for (unsigned axis = 0; id && axis < 3; ++axis)
                if (const auto *segment = segment_at(vertices[id], axis))
                    through.push_back(segment->edge);
            for (float coordinate : vertices[id])
                put32(lumps[0x6d].bytes, std::bit_cast<std::uint32_t>(coordinate));
            for (unsigned lane = 0; lane < 8; ++lane)
                put16(lumps[0x6f].bytes, lane < through.size() ? through[lane] : 65535);
            for (auto edge : through)
                for (auto other : through)
                    if (other != edge)
                        crossings[edge].try_emplace(other, static_cast<std::uint32_t>(id));
        }
        std::size_t blocks = 0;
        for (const auto &hits : crossings)
        {
            const auto count = (hits.size() + 7) / 8;
            put32(lumps[0x74].bytes, static_cast<std::uint32_t>(blocks));
            put32(lumps[0x74].bytes, static_cast<std::uint32_t>(count));
            blocks += count;
            for (auto [other, vertex] : hits)
            {
                put16(lumps[0x72].bytes, other);
                put16(lumps[0x73].bytes, vertex);
            }
            for (auto lane = hits.size(); lane < count * 8; ++lane)
            {
                put16(lumps[0x72].bytes, 65535);
                put16(lumps[0x73].bytes, 65535);
            }
        }
        counts = {edges.size(), blocks};
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool encode_water_portals(const WaterPartition &p, WaterPortalEncoding &out, std::string &error, std::size_t max_bytes)
{
    error.clear();
    try
    {
        need(max_bytes != 0, "Invalid portal byte budget");
        // Cell ids are u16 visibility rows with 0xffff reserved as none (bsp_visibility_format.hpp).
        need(!p.cells.empty() && p.cells.size() <= visibility_format::u16_none, "Invalid water cell count");
        // A full binary cell BSP has 2*leaves-1 nodes; a cell may own several leaves (the
        // projected-sky box splices one halfspace chain under each world leaf it reaches).
        need(p.planes.size() % 16 == 0 && p.cell_bsp_nodes.size() % 8 == 0 && p.cell_bsp_nodes.size() / 8 % 2 == 1 &&
                 p.cell_bsp_nodes.size() >= (p.cells.size() * 2 - 1) * 8,
             "Water BSP plane/node profile mismatch");
        need(p.planes.size() <= max_bytes && p.cell_bsp_nodes.size() <= max_bytes - p.planes.size(),
             "Portal byte budget exceeded");
        for (std::size_t at = 0; at < p.planes.size(); at += 4)
            need(std::isfinite(std::bit_cast<float>(read(p.planes, at))), "Nonfinite cell partition plane");
        WaterPortalEncoding staged;
        staged.lumps[1].bytes = p.planes;
        staged.lumps[0x6a].bytes = p.cell_bsp_nodes;
        std::size_t bytes = p.planes.size() + p.cell_bsp_nodes.size();
        need(bytes <= max_bytes, "Portal byte budget exceeded");
        auto u8 = [&](unsigned lump, unsigned v) {
            need(bytes < max_bytes, "Portal byte budget exceeded");
            staged.lumps[lump].bytes.push_back(static_cast<std::uint8_t>(v));
            ++bytes;
        };
        auto u16 = [&](unsigned lump, unsigned v) {
            need(v <= 65535, "Portal ushort field overflow");
            u8(lump, v & 255);
            u8(lump, v >> 8);
        };
        std::vector<std::pair<std::uint32_t, PortalRow>> directed; // owning cell, row
        directed.reserve(p.portals.size() * 2);
        std::set<std::pair<std::uint32_t, std::uint32_t>> pairs;
        std::set<std::tuple<std::uint32_t, unsigned, bool>> apertures;
        for (auto portal : p.portals)
        {
            if (portal.aperture_kind)
            {
                // One-way outward aperture over one whole face of its owning cell.
                need(portal.first_cell < p.cells.size() && portal.axis < 3 && portal.second_cell <= 65535 &&
                         portal.aperture_kind <= 3,
                     "Invalid aperture portal owner/target");
                auto a = portal.bounds.minimum, b = portal.bounds.maximum;
                auto c = p.cells[portal.first_cell].bounds;
                std::array<double, 3> lo{a.x, a.y, a.z}, hi{b.x, b.y, b.z}, cl{c.minimum.x, c.minimum.y, c.minimum.z},
                    ch{c.maximum.x, c.maximum.y, c.maximum.z};
                const bool low = lo[portal.axis] == cl[portal.axis];
                for (unsigned k = 0; k < 3; ++k)
                    need(std::isfinite(lo[k]) && std::isfinite(hi[k]) && double(float(lo[k])) == lo[k] &&
                             double(float(hi[k])) == hi[k] &&
                             (k == portal.axis ? lo[k] == hi[k] && (low || lo[k] == ch[k])
                                               : lo[k] == cl[k] && hi[k] == ch[k] && lo[k] < hi[k]),
                         "Aperture portal must be one exact face of its cell");
                need(!p.cells[portal.first_cell].detached &&
                         apertures.emplace(portal.first_cell, portal.axis, low).second,
                     "Duplicate or detached-cell aperture portal");
                directed.push_back(
                    {portal.first_cell,
                     {portal.bounds, portal.axis, std::uint8_t(low ? 0 : 1), portal.aperture_kind, portal.second_cell}});
                continue;
            }
            need(portal.first_cell < p.cells.size() && portal.second_cell < p.cells.size() &&
                     portal.first_cell != portal.second_cell && portal.axis < 3 &&
                     !p.cells[portal.first_cell].detached && !p.cells[portal.second_cell].detached,
                 "Invalid portal adjacency");
            need(pairs.emplace(portal.first_cell, portal.second_cell).second, "Duplicate portal adjacency");
            auto a = portal.bounds.minimum, b = portal.bounds.maximum;
            std::array<double, 3> lo{a.x, a.y, a.z}, hi{b.x, b.y, b.z};
            auto first = p.cells[portal.first_cell].bounds, second = p.cells[portal.second_cell].bounds;
            std::array<double, 3> fl{first.minimum.x, first.minimum.y, first.minimum.z},
                fh{first.maximum.x, first.maximum.y, first.maximum.z},
                sl{second.minimum.x, second.minimum.y, second.minimum.z},
                sh{second.maximum.x, second.maximum.y, second.maximum.z};
            for (unsigned k = 0; k < 3; ++k)
            {
                need(std::isfinite(lo[k]) && std::isfinite(hi[k]) && double(float(lo[k])) == lo[k] &&
                         double(float(hi[k])) == hi[k] && (k == portal.axis ? lo[k] == hi[k] : lo[k] < hi[k]),
                     "Portal must be an exact axis-aligned rectangle");
                need(k == portal.axis ? fh[k] == lo[k] && sl[k] == lo[k]
                                      : fl[k] == lo[k] && sl[k] == lo[k] && fh[k] == hi[k] && sh[k] == hi[k],
                     "Portal does not match both adjacent cell faces");
            }
            // The first cell ends at the plane, the second one starts there.
            directed.push_back({portal.first_cell, {portal.bounds, portal.axis, 1, 0, portal.second_cell}});
            directed.push_back({portal.second_cell, {portal.bounds, portal.axis, 0, 0, portal.first_cell}});
        }
        std::stable_sort(directed.begin(), directed.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (std::size_t cell = 0, next = 0; cell < p.cells.size(); ++cell)
        {
            need(p.cells[cell].water_index >= -1, "Invalid signed water index");
            const auto first = next;
            while (next < directed.size() && directed[next].first == cell)
                ++next;
            need(next - first <= engine_cell_portals, "One cell has more portals than the engine can traverse");
            u16(0x6b, static_cast<unsigned>(next - first));
            u16(0x6b, static_cast<unsigned>(first));
            u16(0x6b, p.cells[cell].flags);
            // The cell's leaf-water index selects the engine's legacy Source fog-volume path
            // (SetFogVolumeState: leafwaterdata material, $bottommaterial, fog Z). Retail S3 maps
            // with depth-blend water (e.g. canyonlands, 30 water meshes) never use it: every cell
            // row carries none (-1). Water is drawn by its meshes; the partition's wet/dry
            // water_index stays a host-side adjacency fact and is not published to the engine.
            u16(0x6b, visibility_format::u16_none);
        }
        std::vector<PortalRow> rows;
        rows.reserve(directed.size());
        for (const auto &[cell, row] : directed)
            rows.push_back(row);
        PortalGraphCounts counts;
        if (!encode_portal_graph(rows, staged.lumps, counts, error))
            return false;
        bytes = 0;
        for (const auto &lump : staged.lumps)
        {
            need(lump.bytes.size() <= max_bytes - bytes, "Portal byte budget exceeded");
            bytes += lump.bytes.size();
        }
        // Validate all terminal and split identities before publishing components.
        for (std::size_t at = 0; at < p.cell_bsp_nodes.size(); at += 8)
        {
            auto index = read(p.cell_bsp_nodes, at), child = read(p.cell_bsp_nodes, at + 4);
            need(index == 0xffffffffu ? child < p.cells.size()
                                      : std::size_t(index) * 16 < p.planes.size() && child > at / 8 &&
                                            (std::size_t(child) + 1) * 8 < p.cell_bsp_nodes.size(),
                 "Cell BSP index outside local tables or cyclic");
        }
        std::vector<bool> visited(p.cell_bsp_nodes.size() / 8), terminals(p.cells.size());
        std::vector<std::size_t> pending{0};
        std::size_t reached = 0;
        while (!pending.empty())
        {
            const auto node = pending.back();
            pending.pop_back();
            need(!visited[node], "Cell BSP duplicates nodes");
            visited[node] = true;
            ++reached;
            auto plane = read(p.cell_bsp_nodes, node * 8), child = read(p.cell_bsp_nodes, node * 8 + 4);
            if (plane == 0xffffffffu)
                terminals[child] = true;
            else
            {
                pending.push_back(child);
                pending.push_back(std::size_t(child) + 1);
            }
        }
        need(reached == visited.size() && std::all_of(terminals.begin(), terminals.end(), [](bool v) { return v; }),
             "Cell BSP has unreachable nodes or cells");
        staged.directed_portals = directed.size();
        staged.edges = counts.edges;
        staged.intersection_blocks = counts.intersection_rows;
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool encode_cell_visibility(std::vector<CellVisibilityRoot> roots, std::array<bsp::Lump, 128> &lumps,
                            std::string &error, std::size_t max_bytes)
{
    error.clear();
    try
    {
        for (auto id : {0x25u, 0x27u, 0x77u, 0x78u, 0x79u})
            lumps[id].bytes.clear();
        std::size_t bytes = 0;
        for (const auto &lump : lumps)
            bytes += lump.bytes.size();
        auto u8 = [&](unsigned lump, unsigned v) {
            need(bytes < max_bytes, "Water visibility byte budget exceeded");
            lumps[lump].bytes.push_back(static_cast<std::uint8_t>(v));
            ++bytes;
        };
        auto u16 = [&](unsigned lump, unsigned v) {
            need(v <= 65535, "Visibility ushort overflow");
            u8(lump, v & 255);
            u8(lump, v >> 8);
        };
        auto u32 = [&](unsigned lump, std::uint32_t v) {
            u16(lump, v & 65535);
            u16(lump, v >> 16);
        };
        auto f32 = [&](unsigned lump, double v, bool lower) {
            need(std::isfinite(v) && std::isfinite(float(v)), "Invalid visibility coordinate");
            float n = static_cast<float>(v);
            if (lower ? double(n) > v : double(n) < v)
                n = std::nextafter(n, lower ? -std::numeric_limits<float>::infinity()
                                            : std::numeric_limits<float>::infinity());
            if (n == 0)
                n = 0.f;
            u32(lump, std::bit_cast<std::uint32_t>(n));
        };
        auto point = [&](unsigned lump, Vec3 v, bool lower) {
            f32(lump, v.x, lower);
            f32(lump, v.y, lower);
            f32(lump, v.z, lower);
        };
        // One AABB root per cell, in cell order (the cell index is its root node index). A cell with more references than
        // the u8 leaf count becomes an interior root over child leaves appended after every root, the same node
        // encoding as the single-cell hierarchy (child count8/index22, object count8/offset22).
        struct VisNode
        {
            CompileBounds bounds;
            std::size_t begin{}, end{}, children{}, child_count{};
        };
        std::vector<VisNode> nodes;
        std::vector<CellVisibilityReference> references;
        nodes.reserve(roots.size());
        for (auto &root : roots)
        {
            VisNode node{root.bounds, references.size(), references.size() + root.references.size()};
            for (const auto &reference : root.references)
            {
                need(reference.fade >= 0, "Invalid visibility object fade distance");
                include_bounds(node.bounds, reference.bounds);
                references.push_back(reference);
            }
            root.references = {};
            nodes.push_back(node);
        }
        using Widths = bsp::HierarchyFieldWidths;
        need(references.size() <= Widths::indices, "Visibility object-reference offset exceeds native 22 bits");
        for (std::size_t current = 0; current < nodes.size(); ++current)
        {
            const auto begin = nodes[current].begin, end = nodes[current].end;
            if (end - begin <= Widths::leaf_objects)
                continue;
            const auto box = nodes[current].bounds;
            const auto size = box.maximum - box.minimum;
            unsigned axis = size.y > size.x ? 1 : 0;
            if (size.z > (axis ? size.y : size.x))
                axis = 2;
            auto center = [&](const CellVisibilityReference &r) {
                const auto c = r.bounds.minimum + r.bounds.maximum;
                return axis == 0 ? c.x : axis == 1 ? c.y : c.z;
            };
            std::sort(references.begin() + std::ptrdiff_t(begin), references.begin() + std::ptrdiff_t(end),
                      [&](const CellVisibilityReference &a, const CellVisibilityReference &b) {
                          auto x = center(a), y = center(b);
                          return x == y ? a.object < b.object : x < y;
                      });
            const auto children =
                std::min<std::size_t>(4, (end - begin + Widths::leaf_objects - 1) / Widths::leaf_objects);
            need(nodes.size() + children <= Widths::indices, "Water visibility node index exceeds native 22 bits");
            nodes[current].children = nodes.size();
            nodes[current].child_count = children;
            for (std::size_t c = 0; c < children; ++c)
            {
                VisNode child{{}, begin + (end - begin) * c / children, begin + (end - begin) * (c + 1) / children};
                child.bounds = references[child.begin].bounds;
                for (auto i = child.begin + 1; i < child.end; ++i)
                    include_bounds(child.bounds, references[i].bounds);
                nodes.push_back(child);
            }
        }
        for (const auto &node : nodes)
        {
            const bool leaf = node.child_count == 0;
            point(0x77, node.bounds.minimum, true);
            u32(0x77, 0x40000000u | static_cast<std::uint32_t>(node.children << 8) |
                          static_cast<std::uint32_t>(node.child_count));
            point(0x77, node.bounds.maximum, false);
            u32(0x77, 0x40000000u | static_cast<std::uint32_t>(node.begin << 8) |
                          static_cast<std::uint32_t>(leaf ? node.end - node.begin : 0));
            // each entry is subtree total,
            // so an independent leaf root stores its own count, not a prefix sum.
            u32(0x25, static_cast<std::uint32_t>(node.end - node.begin));
            // fade index is AABB node index.
            // Without references the word is 0, with an object of infinite or unknown fade it is 0xFFFF.
            double fade = 0;
            for (auto i = node.begin; i < node.end; ++i)
                fade = std::max(fade, references[i].fade);
            const auto &lo = node.bounds.minimum, &hi = node.bounds.maximum;
            u16(0x27, bsp::node_fade_word(node.end - node.begin, fade,
                                          bsp::node_box_half_diagonal(std::array<double, 3>{lo.x, lo.y, lo.z},
                                                                      std::array<double, 3>{hi.x, hi.y, hi.z})));
        }
        for (const auto &reference : references)
        {
            u32(0x78, reference.object);
            const auto &b = reference.bounds;
            point(0x79, b.minimum, true);
            u32(0x79, 0);
            point(0x79, b.maximum, false);
            u32(0x79, 0);
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_visibility_fades(const std::array<bsp::Lump, 128> &lumps, const std::array<bsp::Lump, 128> &least,
                               std::string &error)
{
    error.clear();
    try
    {
        const auto &stored = lumps[0x27].bytes, &lowest = least[0x27].bytes, &nodes = least[0x77].bytes;
        const auto count = nodes.size() / 32;
        need(nodes.size() % 32 == 0 && lowest.size() == count * 2 && stored.size() == lowest.size(),
             "Visibility fade count differs from the node count");
        auto word = [](const std::vector<std::uint8_t> &b, std::size_t n) {
            return unsigned(b[n * 2]) | unsigned(b[n * 2 + 1]) << 8;
        };
        for (std::size_t n = 0; n < count; ++n)
        {
            need(word(stored, n) >= word(lowest, n), "Visibility node fades before its objects");
            const auto child = read(nodes, n * 32 + 12);
            const std::size_t first = (child >> 8) & bsp::HierarchyFieldWidths::indices, children = child & 255;
            need(first <= count && children <= count - first, "Visibility child range is outside the node table");
            for (auto c = first; c < first + children; ++c)
                need(word(stored, c) <= word(stored, n), "Visibility node fades before its child");
        }
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool encode_water_spatial(const WaterPartition &p, const bsp::GeometryInfo &geometry, WaterPortalEncoding &out,
                          std::string &error, std::size_t max_bytes)
{
    return encode_water_spatial(p, geometry, {}, out, error, max_bytes);
}
bool encode_water_spatial(const WaterPartition &p, const bsp::GeometryInfo &geometry,
                          std::span<const WaterSpatialObject> extra, WaterPortalEncoding &out, std::string &error,
                          std::size_t max_bytes)
{
    error.clear();
    try
    {
        WaterPortalEncoding staged;
        if (!encode_water_portals(p, staged, error, max_bytes))
            return false;
        need(geometry.meshes.size() <= bsp::HierarchyFieldWidths::indices,
             "World meshes exceed the native 22-bit reference range");
        auto valid = [](CompileBounds b) {
            return std::isfinite(b.minimum.x) && std::isfinite(b.minimum.y) && std::isfinite(b.minimum.z) &&
                   std::isfinite(b.maximum.x) && std::isfinite(b.maximum.y) && std::isfinite(b.maximum.z) &&
                   b.minimum.x <= b.maximum.x && b.minimum.y <= b.maximum.y && b.minimum.z <= b.maximum.z;
        };
        auto overlap = [](CompileBounds a, CompileBounds b) {
            return a.minimum.x <= b.maximum.x && a.maximum.x >= b.minimum.x && a.minimum.y <= b.maximum.y &&
                   a.maximum.y >= b.minimum.y && a.minimum.z <= b.maximum.z && a.maximum.z >= b.minimum.z;
        };
        for (auto &mesh : geometry.meshes)
            need(valid(mesh.bounds) && mesh.triangle_count, "Invalid water visibility mesh bounds/count");
        // Every referenced object: world meshes (object id = mesh index) then supplied extra objects.
        std::vector<WaterSpatialObject> objects;
        objects.reserve(geometry.meshes.size() + extra.size());
        for (std::size_t i = 0; i < geometry.meshes.size(); ++i)
            objects.push_back({static_cast<std::uint32_t>(i), geometry.meshes[i].bounds, -1, bsp::NodeFadeInfinite});
        std::set<std::uint32_t> ids;
        for (auto &object : extra)
        {
            need(valid(object.bounds) && object.object >= geometry.meshes.size() &&
                     (object.cell < 0 || std::size_t(object.cell) < p.cells.size()),
                 "Invalid extra visibility object bounds, identity or cell");
            need(ids.insert(object.object).second, "Duplicate extra visibility object identity");
            // Published bounds are native floats rounded outward; use exactly those values so the
            // encoding is reproducible from the published bytes.
            auto native = [](double v, bool lower) {
                float n = static_cast<float>(v);
                if (lower ? double(n) > v : double(n) < v)
                    n = std::nextafter(n, lower ? -std::numeric_limits<float>::infinity()
                                                : std::numeric_limits<float>::infinity());
                return double(n == 0 ? 0.f : n);
            };
            auto b = object.bounds;
            objects.push_back({object.object,
                               {{native(b.minimum.x, true), native(b.minimum.y, true), native(b.minimum.z, true)},
                                {native(b.maximum.x, false), native(b.maximum.y, false), native(b.maximum.z, false)}},
                               object.cell,
                               object.fade});
        }
        // Attached cells tile the world extent; boundary cell BSP regions extend outward, so free
        // objects are assigned on their bounds clamped into that extent.
        bool any_attached = false;
        CompileBounds extent{};
        for (auto &cell : p.cells)
            if (!cell.detached)
            {
                need(valid(cell.bounds), "Invalid water visibility cell bounds");
                extent = any_attached ? CompileBounds{{std::min(extent.minimum.x, cell.bounds.minimum.x),
                                                       std::min(extent.minimum.y, cell.bounds.minimum.y),
                                                       std::min(extent.minimum.z, cell.bounds.minimum.z)},
                                                      {std::max(extent.maximum.x, cell.bounds.maximum.x),
                                                       std::max(extent.maximum.y, cell.bounds.maximum.y),
                                                       std::max(extent.maximum.z, cell.bounds.maximum.z)}}
                                      : cell.bounds;
                any_attached = true;
            }
        need(any_attached, "Water visibility requires at least one attached cell");
        auto clamp = [&](CompileBounds b) {
            auto c = [](double v, double lo, double hi) { return std::min(std::max(v, lo), hi); };
            return CompileBounds{{c(b.minimum.x, extent.minimum.x, extent.maximum.x),
                                  c(b.minimum.y, extent.minimum.y, extent.maximum.y),
                                  c(b.minimum.z, extent.minimum.z, extent.maximum.z)},
                                 {c(b.maximum.x, extent.minimum.x, extent.maximum.x),
                                  c(b.maximum.y, extent.minimum.y, extent.maximum.y),
                                  c(b.maximum.z, extent.minimum.z, extent.maximum.z)}};
        };
        // One root per cell. Each reference carries the part of the object that lies in the cell; the outer faces of the
        // tiling are open like the cell BSP regions, so the parts of an object add up to its whole bounds.
        std::vector<CellVisibilityRoot> roots(p.cells.size());
        constexpr double open = std::numeric_limits<double>::infinity();
        for (std::size_t index = 0; index < p.cells.size(); ++index)
        {
            const auto &cell = p.cells[index];
            need(valid(cell.bounds), "Invalid water visibility cell bounds");
            roots[index].bounds = cell.bounds;
            const auto &lo = cell.bounds.minimum, &hi = cell.bounds.maximum;
            const Vec3 low{lo.x == extent.minimum.x ? -open : lo.x, lo.y == extent.minimum.y ? -open : lo.y,
                           lo.z == extent.minimum.z ? -open : lo.z},
                high{hi.x == extent.maximum.x ? open : hi.x, hi.y == extent.maximum.y ? open : hi.y,
                     hi.z == extent.maximum.z ? open : hi.z};
            for (const auto &object : objects)
                if (object.cell >= 0)
                {
                    if (std::size_t(object.cell) == index)
                        roots[index].references.push_back({object.object, object.bounds, object.fade});
                }
                else if (!cell.detached && overlap(cell.bounds, clamp(object.bounds)))
                {
                    const auto &a = object.bounds.minimum, &b = object.bounds.maximum;
                    roots[index].references.push_back(
                        {object.object,
                         {{std::max(a.x, low.x), std::max(a.y, low.y), std::max(a.z, low.z)},
                          {std::min(b.x, high.x), std::min(b.y, high.y), std::min(b.z, high.z)}},
                         object.fade});
                }
        }
        if (!encode_cell_visibility(std::move(roots), staged.lumps, error, max_bytes))
            return false;
        out = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool emit_water_spatial(const WaterPartition &p, const bsp::GeometryInfo &geometry, bsp::Container &image,
                        std::string &error, std::size_t max_bytes)
{
    return emit_water_spatial(p, geometry, {}, image, error, max_bytes);
}
bool republish_water_spatial(const WaterPartition &published, const WaterPartition &partition,
                             const bsp::GeometryInfo &geometry, std::span<const WaterSpatialObject> objects,
                             bsp::Container &image, std::string &error, std::size_t max_bytes)
{
    error.clear();
    try
    {
        WaterPortalEncoding previous;
        if (!encode_water_portals(published, previous, error, max_bytes))
            return false;
        const auto &tail = previous.lumps[1].bytes;
        const auto &planes = image.lumps[1].bytes;
        need(planes.size() >= tail.size() &&
                 std::equal(tail.begin(), tail.end(), planes.end() - std::ptrdiff_t(tail.size())),
             "The published water cell planes are not the tail of the plane table; the water spatial profile "
             "cannot be rebuilt");
        bsp::Container work;
        work.version = image.version;
        work.map_revision = image.map_revision;
        work.max_lump = image.max_lump;
        for (auto id : {0x0eu, 0x50u, 0x7bu})
            work.lumps[id] = image.lumps[id];
        work.lumps[1] = image.lumps[1];
        work.lumps[1].bytes.resize(planes.size() - tail.size());
        if (!emit_water_spatial(partition, geometry, objects, work, error, max_bytes))
            return false;
        constexpr std::array<unsigned, 17> ids{1,    0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                               0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
        for (auto id : ids)
            image.lumps[id] = std::move(work.lumps[id]);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool compose_projected_sky_partition(const WaterPartition &world, CompileBounds sky, WaterPartition &out,
                                     std::string &error, const ProjectedSkyCellProfile &profile)
{
    error.clear();
    try
    {
        need(!world.cells.empty() && world.cell_bsp_nodes.size() == (world.cells.size() * 2 - 1) * 8 &&
                 world.planes.size() % 16 == 0,
             "Projected sky requires a complete world cell partition");
        CompileBounds extent = world.cells.front().bounds;
        for (auto &cell : world.cells)
        {
            need(!cell.detached, "Projected sky cannot compose a partition that already has a detached cell");
            extent.minimum = {std::min(extent.minimum.x, cell.bounds.minimum.x),
                              std::min(extent.minimum.y, cell.bounds.minimum.y),
                              std::min(extent.minimum.z, cell.bounds.minimum.z)};
            extent.maximum = {std::max(extent.maximum.x, cell.bounds.maximum.x),
                              std::max(extent.maximum.y, cell.bounds.maximum.y),
                              std::max(extent.maximum.z, cell.bounds.maximum.z)};
        }
        const std::array<double, 3> wl{extent.minimum.x, extent.minimum.y, extent.minimum.z},
            wh{extent.maximum.x, extent.maximum.y, extent.maximum.z},
            sl{sky.minimum.x, sky.minimum.y, sky.minimum.z}, sh{sky.maximum.x, sky.maximum.y, sky.maximum.z};
        // Widest strict gap between the sky box and the world extent decides the root split.
        int axis = -1;
        bool above = false;
        double gap = 0;
        for (unsigned k = 0; k < 3; ++k)
        {
            need(std::isfinite(sl[k]) && std::isfinite(sh[k]) && sl[k] < sh[k] && double(float(sl[k])) == sl[k] &&
                     double(float(sh[k])) == sh[k],
                 "Projected-sky box must be finite, nonempty and native-float exact");
            if (sl[k] - wh[k] > gap)
                axis = int(k), above = true, gap = sl[k] - wh[k];
            if (wl[k] - sh[k] > gap)
                axis = int(k), above = false, gap = wl[k] - sh[k];
        }
        WaterPartition result = world;
        const auto sky_cell = static_cast<std::uint32_t>(world.cells.size());
        for (auto &cell : result.cells)
            cell.flags |= profile.world_flags;
        result.cells.push_back({sky, -1, profile.sky_flags, true});
        // Plane n.p - d >= 0 is the positive (child0) side, which is the sky side.
        const auto plane = static_cast<std::uint32_t>(world.planes.size() / 16);
        auto f32 = [&](float v) {
            auto bits = std::bit_cast<std::uint32_t>(v == 0 ? 0.f : v);
            for (unsigned i = 0; i < 4; ++i)
                result.planes.push_back(static_cast<std::uint8_t>(bits >> (i * 8)));
        };
        auto word = [](std::vector<std::uint8_t> &b, std::uint32_t v) {
            for (unsigned i = 0; i < 4; ++i)
                b.push_back(static_cast<std::uint8_t>(v >> (i * 8)));
        };
        std::vector<std::uint8_t> nodes;
        if (axis >= 0)
        {
            for (int k = 0; k < 3; ++k)
                f32(k == axis ? (above ? 1.f : -1.f) : 0.f);
            f32(above ? float(sl[axis]) : -float(sh[axis]));
            // Root {split, children 1,2}; child0 sky terminal; child1 the world root; world nodes shift by two.
            word(nodes, plane);
            word(nodes, 1);
            word(nodes, 0xffffffffu);
            word(nodes, sky_cell);
            for (std::size_t at = 0; at < world.cell_bsp_nodes.size(); at += 8)
            {
                const auto index = read(world.cell_bsp_nodes, at), child = read(world.cell_bsp_nodes, at + 4);
                word(nodes, index);
                word(nodes, index == 0xffffffffu ? child : child + 2);
            }
        }
        else
        {
            // No separating gap (the sky box sits beside, inside or across the world extent). The six
            // sky-box halfspaces (inside on the positive/on-plane side, as in the cell-box classifier)
            // are spliced under every world leaf whose region can reach the box: inside -> sky cell,
            // each outside side -> that leaf's own cell. Leaves that cannot reach the box are unchanged.
            for (unsigned face = 0; face < 6; ++face)
            {
                const unsigned k = face / 2;
                for (unsigned a = 0; a < 3; ++a)
                    f32(a == k ? (face & 1 ? -1.f : 1.f) : 0.f);
                f32(face & 1 ? -float(sh[k]) : float(sl[k]));
            }
            nodes = world.cell_bsp_nodes;
            const auto count = nodes.size() / 8;
            auto put = [&](std::size_t node, std::uint32_t index, std::uint32_t child) {
                for (unsigned i = 0; i < 4; ++i)
                {
                    nodes[node * 8 + i] = static_cast<std::uint8_t>(index >> (i * 8));
                    nodes[node * 8 + 4 + i] = static_cast<std::uint8_t>(child >> (i * 8));
                }
            };
            // Conservative leaf regions: only axis-aligned splits tighten them, others keep both sides.
            struct Region
            {
                std::size_t node;
                std::array<double, 3> lo, hi;
            };
            constexpr double inf = std::numeric_limits<double>::infinity();
            std::vector<Region> pending{{0, {-inf, -inf, -inf}, {inf, inf, inf}}};
            std::vector<bool> seen(count);
            std::size_t spliced = 0;
            while (!pending.empty())
            {
                auto r = pending.back();
                pending.pop_back();
                need(r.node < count && !seen[r.node], "World cell BSP is cyclic or out of range");
                seen[r.node] = true;
                const auto index = read(world.cell_bsp_nodes, r.node * 8),
                           child = read(world.cell_bsp_nodes, r.node * 8 + 4);
                if (index != 0xffffffffu)
                {
                    need(std::size_t(index) * 16 < world.planes.size() && std::size_t(child) + 1 < count,
                         "World cell BSP references outside its tables");
                    std::array<double, 3> n{};
                    for (unsigned a = 0; a < 3; ++a)
                        n[a] = std::bit_cast<float>(read(world.planes, std::size_t(index) * 16 + a * 4));
                    const double d = std::bit_cast<float>(read(world.planes, std::size_t(index) * 16 + 12));
                    Region positive{child, r.lo, r.hi}, negative{child + 1, r.lo, r.hi};
                    for (unsigned a = 0; a < 3; ++a)
                        if (n[a] != 0 && n[(a + 1) % 3] == 0 && n[(a + 2) % 3] == 0)
                        {
                            const double at = d / n[a];
                            auto &grow = n[a] > 0 ? positive.lo[a] : positive.hi[a];
                            auto &shrink = n[a] > 0 ? negative.hi[a] : negative.lo[a];
                            grow = n[a] > 0 ? std::max(grow, at) : std::min(grow, at);
                            shrink = n[a] > 0 ? std::min(shrink, at) : std::max(shrink, at);
                        }
                    pending.push_back(positive);
                    pending.push_back(negative);
                    continue;
                }
                bool reaches = true;
                for (unsigned a = 0; a < 3; ++a)
                    reaches &= r.lo[a] <= sh[a] && sl[a] <= r.hi[a];
                if (!reaches)
                    continue;
                // Leaf -> six chained halfspace nodes, each pair {next/inside, outside = this leaf's cell}.
                ++spliced;
                auto at = nodes.size() / 8;
                put(r.node, plane, std::uint32_t(at));
                for (unsigned face = 0; face < 6; ++face)
                {
                    nodes.resize(nodes.size() + 16);
                    if (face < 5)
                        put(at, plane + face + 1, std::uint32_t(at + 2));
                    else
                        put(at, 0xffffffffu, sky_cell);
                    put(at + 1, 0xffffffffu, child);
                    at += 2;
                }
            }
            need(spliced > 0, "Projected-sky box reaches no world cell region");
        }
        result.cell_bsp_nodes = std::move(nodes);
        // Outward sky apertures on every world-extent face of each boundary cell. They target the
        // native virtual cell numCells+1 (compile_visibility::check_portals).
        need(result.cells.size() + 1 <= 65535, "Projected-sky aperture target exceeds the 16-bit cell field");
        const auto aperture_target = static_cast<std::uint32_t>(result.cells.size() + 1);
        for (std::uint32_t c = 0; c < sky_cell; ++c)
        {
            const auto b = world.cells[c].bounds;
            const std::array<double, 3> cl{b.minimum.x, b.minimum.y, b.minimum.z},
                ch{b.maximum.x, b.maximum.y, b.maximum.z};
            for (unsigned k = 0; k < 3; ++k)
                for (bool high : {false, true})
                {
                    if (high ? ch[k] != wh[k] : cl[k] != wl[k])
                        continue;
                    auto face = b;
                    if (k == 0)
                        face.minimum.x = face.maximum.x = high ? ch[0] : cl[0];
                    else if (k == 1)
                        face.minimum.y = face.maximum.y = high ? ch[1] : cl[1];
                    else
                        face.minimum.z = face.maximum.z = high ? ch[2] : cl[2];
                    result.portals.push_back({c, aperture_target, k, face, profile.aperture_kind});
                }
        }
        out = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool emit_water_spatial(const WaterPartition &p, const bsp::GeometryInfo &geometry,
                        std::span<const WaterSpatialObject> objects, bsp::Container &image, std::string &error,
                        std::size_t max_bytes)
{
    error.clear();
    try
    {
        need(image.version == 47 && image.max_lump == 127, "Water spatial profile requires BSP47 with 128 lumps");
        need(image.lumps[0x0e].bytes.size() == 64 &&
                 image.lumps[0x50].bytes.size() == geometry.meshes.size() * 28 && image.lumps[0x7b].bytes.size() == 36,
             "Water spatial publication requires existing world geometry and LevelInfo");
        need(max_bytes && max_bytes <= water_spatial_max_bytes && image.lumps[1].bytes.size() <= max_bytes,
             "Invalid existing plane/publication budget");
        need(image.lumps[1].bytes.size() % 16 == 0, "Existing plane lump is not float4-aligned");
        for (std::size_t at = 0; at < image.lumps[1].bytes.size(); at += 4)
            need(std::isfinite(std::bit_cast<float>(read(image.lumps[1].bytes, at))),
                 "Existing plane contains nonfinite fields");
        WaterPortalEncoding staged;
        if (!encode_water_spatial(p, geometry, objects, staged, error, max_bytes))
            return false;
        std::size_t bytes = image.lumps[1].bytes.size();
        for (auto &lump : staged.lumps)
        {
            need(lump.bytes.size() <= max_bytes - bytes, "Water spatial publication byte budget exceeded");
            bytes += lump.bytes.size();
        }
        const auto plane_base = image.lumps[1].bytes.size() / 16;
        need(plane_base + staged.lumps[1].bytes.size() / 16 <= 0xffffffffu, "Relocated plane index overflow");
        auto replace = [&](std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t value) {
            for (unsigned i = 0; i < 4; ++i)
                b[at + i] = static_cast<std::uint8_t>(value >> (i * 8));
        };
        auto &nodes = staged.lumps[0x6a].bytes;
        for (std::size_t at = 0; at < nodes.size(); at += 8)
        {
            auto index = read(nodes, at);
            if (index != 0xffffffffu)
                replace(nodes, at, static_cast<std::uint32_t>(plane_base + index));
        }
        auto &portals = staged.lumps[0x6c].bytes;
        for (std::size_t at = 0; at < portals.size(); at += 12)
            replace(portals, at + 8, static_cast<std::uint32_t>(plane_base + read(portals, at + 8)));
        std::vector<std::uint8_t> planes;
        planes.reserve(image.lumps[1].bytes.size() + staged.lumps[1].bytes.size());
        planes.insert(planes.end(), image.lumps[1].bytes.begin(), image.lumps[1].bytes.end());
        planes.insert(planes.end(), staged.lumps[1].bytes.begin(), staged.lumps[1].bytes.end());
        constexpr std::array<unsigned, 16> ids{0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                                               0x70, 0x71, 0x72, 0x73, 0x74, 0x77, 0x78, 0x79};
        // No allocation or validation remains after the first publication move.
        image.lumps[1].bytes = std::move(planes);
        for (auto id : ids)
            image.lumps[id] = std::move(staged.lumps[id]);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
