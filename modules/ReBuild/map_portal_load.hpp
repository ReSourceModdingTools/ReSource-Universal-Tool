#pragma once
#include "map_portal_vis.hpp"
#include "modules/ReBuild/bsp_visibility_format.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/load_trace.hpp"
#include <cstring>
#include <stdexcept>
#include <tuple>
#include <type_traits>

namespace rsr::map::portal
{
inline void require(bool ok)
{
    if (!ok)
        throw std::runtime_error("invalid portal table");
}
template <class T> struct Rows
{
    std::span<const std::uint8_t> bytes;
    explicit Rows(std::span<const std::uint8_t> b) : bytes(b) { require(b.size() % sizeof(T) == 0); }
    std::size_t size() const { return bytes.size() / sizeof(T); }
    T operator[](std::size_t i) const
    {
        require(i < size());
        T value;
        std::memcpy(&value, bytes.data() + i * sizeof(T), sizeof(T));
        return value;
    }
};
using H = std::uint16_t;
struct CellRow
{
    H count, first, flags;
    std::int16_t water;
};
struct DoorRow
{
    std::uint8_t reverse, type, count, pad;
    H first, to;
    U plane;
};
struct Point
{
    float x, y, z;
    operator Vec3() const { return {x, y, z}; }
};
struct Face
{
    Point normal;
    float distance;
};
// Cell flags: 1 = the cell sees the sky, 2 = the 3D sky cell. What 4
// means is not known: it is not tied to the portal types of the cell, retail cells with
// flags 5 own type 0 portals too. It is neither checked nor derived; the view treats such a cell like the 3D sky
// cell (never the eye's cell, its objects always drawn), which can only show more.
constexpr H cell_sees_sky = 1, cell_sky_3d = 2, cell_flag_4 = 4;
// Portal types (section 3.4): 0 opening, 1 sky, 2 refractive water, 3 opaque water. Only the sun flood reads them.
constexpr std::uint8_t portal_opening = 0, portal_type_last = 3;
static_assert(sizeof(Box) == 32 && sizeof(DoorRow) == 12 && sizeof(CellRow) == 8);

template <class Lumps>
std::shared_ptr<const Data> load(Lumps &lumps, const BspPropEntityRecovery &props,
                                 std::span<const std::pair<ObjectId, U>> meshes, ObjectId limit,
                                 std::span<const TerrainMesh> terrain)
{
    if (const char *v = rsr::env_setting("RSR_PORTAL_VIS"); v && *v == '0')
        return {};
    try
    {
        auto result = std::make_shared<Data>();
        auto &d = *result;
        Rows<Face> planes(lumps.get(1));
        Rows<Split> nodes(lumps.get(0x6a));
        Rows<CellRow> cells(lumps.get(0x6b));
        Rows<DoorRow> doors(lumps.get(0x6c));
        Rows<Point> points(lumps.get(0x6d));
        Rows<std::array<H, 2>> edges(lumps.get(0x6e));
        Rows<std::array<H, 8>> incident(lumps.get(0x6f));
        Rows<H> refs(lumps.get(0x70)), edgeRefs(lumps.get(0x71));
        require(incident.size() == points.size() && refs.size() == edgeRefs.size());
        for (U j = 0; j < edges.size(); ++j)
            require(edges[j][0] < points.size() && edges[j][1] < points.size());
        Rows<Box> tree(lumps.get(0x77)), boxes(lumps.get(0x79));
        Rows<U> ids(lumps.get(0x78)), level(lumps.get(0x7b));
        require(level.size() == 9 && level[0] <= level[1] && level[1] <= level[2] && level[2] <= level[3] &&
                level[3] <= visibility_format::packed_index_rows && level[4] <= bsp::static_prop_count_limit);
        require(cells.size() > 0 && cells.size() < visibility_format::u16_none && tree.size() >= cells.size() &&
                nodes.size() > 0 && ids.size() == boxes.size() && ids.size() <= visibility_format::packed_range_rows &&
                tree.size() <= visibility_format::packed_index_rows && doors.size() <= visibility_format::u16_none);
        d.meshEnd = level[2];
        d.cells.resize(cells.size());
        for (U i = 0; i < planes.size(); ++i)
        {
            auto p = planes[i];
            require(std::abs(length(p.normal) - 1) < .001 && std::isfinite(p.distance));
            d.planes.push_back({p.normal, p.distance});
        }
        std::vector<bool> reached(nodes.size()), terminal(cells.size());
        reached[0] = true;
        for (U i = 0; i < nodes.size(); ++i)
        {
            auto n = nodes[i];
            require(reached[i]);
            if (n.plane == none)
            {
                require(n.child < cells.size());
                terminal[n.child] = true;
            }
            else
            {
                require(n.plane < planes.size() && n.child > i && n.child < nodes.size() - 1 && !reached[n.child] &&
                        !reached[n.child + 1]);
                reached[n.child] = reached[n.child + 1] = true;
            }
            d.tree.push_back(n);
        }
        U cursor = 0;
        using Link = std::tuple<U, U, U, U, U, U>;
        std::vector<Link> links, reverse;
        for (U i = 0; i < cells.size(); ++i)
        {
            auto c = cells[i];
            require(terminal[i] && c.first == cursor && c.water >= -1);
            auto &cell = d.cells[i];
            cell.special = (c.flags & (cell_sky_3d | cell_flag_4)) != 0;
            cell.bounds = tree[i];
            if (c.count)
                for (int k = 0; k < 3; ++k)
                    require(std::isfinite(cell.bounds.lo[k]) && std::isfinite(cell.bounds.hi[k]) &&
                            cell.bounds.lo[k] <= cell.bounds.hi[k]);
            for (U j = 0; j < c.count; ++j)
            {
                auto p = doors[cursor++];
                require(p.plane < planes.size() && p.reverse <= 1 && p.count >= 3);
                auto plane = d.planes[p.plane];
                if (p.reverse)
                {
                    plane.n = plane.n * (-1);
                    plane.d = -plane.d;
                }
                U first = U(d.vertices.size()), corners = p.count;
                Vec3 center{};
                for (U k = 0; k < p.count; ++k)
                {
                    // 71 names the incoming edge, with the low bit for winding.
                    // An edge may extend past either endpoint of this segment.
                    U edge = edgeRefs[p.first + k] >> 1;
                    require(edge < edges.size());
                    for (auto vertex : {refs[p.first + k], refs[p.first + (k + p.count - 1) % p.count]})
                    {
                        auto idsAtVertex = incident[vertex];
                        require(std::find(idsAtVertex.begin(), idsAtVertex.end(), edge) != idsAtVertex.end());
                    }
                    Vec3 v = points[refs[p.first + k]];
                    require(std::abs(dot(v, plane.n) - plane.d) <= .125);
                    center = center + v;
                    d.vertices.push_back(v);
                }
                // 70 indexes 6D directly. Reverse links share the polygon.
                // Sky is never filtered, including the projected sky canvas. Rows cells and cells + 1 are the
                // engine's 2 pseudo cells: they have no row in 6B and own no objects.
                require(p.type <= portal_type_last && p.to <= cells.size() + 1 && p.to != i);
                if (p.to >= cells.size())
                    continue;
                // Openings are stored as 2 rows. No Season 3 map has water portals, so nothing is assumed there.
                if (p.type == portal_opening)
                {
                    links.emplace_back(i, p.to, p.first, p.count, p.plane, p.reverse);
                    reverse.emplace_back(p.to, i, p.first, p.count, p.plane, 1 - p.reverse);
                }
                center = center * (1. / p.count);
                bool oriented = d.leaf(center + plane.n * .25, 0) == i && d.leaf(center - plane.n * .25, 0) == p.to;
                // The count is a u8, so a portal has up to 255 corners. The clipper narrows the view only with as
                // many sides as a Cone holds: a larger polygon is replaced by the rectangle around it in its
                // plane, which can only show more.
                if (corners > std::extent_v<decltype(Mask::Cone::n)>)
                {
                    const Vec3 u = normalized(cross(plane.n, std::abs(plane.n.x) < .5 ? Vec3{1, 0, 0} : Vec3{0, 1, 0}));
                    const Vec3 w = cross(plane.n, u);
                    double lo[2]{HUGE_VAL, HUGE_VAL}, hi[2]{-HUGE_VAL, -HUGE_VAL};
                    for (U k = 0; k < corners; ++k)
                    {
                        const Vec3 v = d.vertices[first + k];
                        const double at[2]{dot(v, u), dot(v, w)};
                        for (int axis = 0; axis < 2; ++axis)
                        {
                            lo[axis] = std::min(lo[axis], at[axis]);
                            hi[axis] = std::max(hi[axis], at[axis]);
                        }
                    }
                    const Vec3 base = plane.n * plane.d;
                    d.vertices.resize(first);
                    for (auto [a, b] : {std::pair{lo[0], lo[1]}, std::pair{hi[0], lo[1]}, std::pair{hi[0], hi[1]},
                                        std::pair{lo[0], hi[1]}})
                        d.vertices.push_back(base + u * a + w * b);
                    corners = U(d.vertices.size()) - first;
                }
                cell.doors.push_back({first, corners, p.to, plane, oriented});
            }
        }
        std::sort(links.begin(), links.end());
        std::sort(reverse.begin(), reverse.end());
        require(cursor == doors.size() && links == reverse);

        // Validate the forest as a partition of both nodes and references.
        // A non-finite reference box taints the entire object. Retail boxes can be inverted by up to 0.026 on an
        // axis: they join the union as stored, and the containment tests below decide whether it is usable.
        const U base = level[3], total = base + level[4];
        d.bounds.resize(total);
        std::vector<unsigned char> state(total);
        std::vector<bool> seen(ids.size());
        std::vector<U> owner(tree.size(), none);
        std::vector<std::vector<U>> sets(cells.size());
        for (U i = 0; i < cells.size(); ++i)
            owner[i] = i;
        for (U i = 0; i < tree.size(); ++i)
        {
            const U cell = owner[i];
            require(cell != none);
            const auto node = tree[i];
            for (U j = 0; j < (node.children & 255); ++j)
            {
                U child = ((node.children >> 8) & 0x3fffff) + j;
                require(child > i && child < tree.size() && owner[child] == none);
                owner[child] = cell;
            }
            for (U j = 0; j < (node.objects & 255); ++j)
            {
                U ref = ((node.objects >> 8) & 0x3fffff) + j;
                U id = ids[ref];
                require(id < total && !seen[ref]);
                seen[ref] = true;
                Box box = boxes[ref];
                if (d.cells[cell].doors.empty() || d.cells[cell].special)
                    state[id] = 2;
                auto &combined = d.bounds[id];
                for (int k = 0; k < 3; ++k)
                {
                    if (!std::isfinite(box.lo[k]) || !std::isfinite(box.hi[k]))
                        state[id] = 2;
                    combined.lo[k] = state[id] ? std::min(combined.lo[k], box.lo[k]) : box.lo[k];
                    combined.hi[k] = state[id] ? std::max(combined.hi[k], box.hi[k]) : box.hi[k];
                }
                if (!state[id])
                    state[id] = 1;
                sets[cell].push_back(id);
            }
        }
        require(std::find(seen.begin(), seen.end(), false) == seen.end());
        require(std::uint64_t(limit) * sizeof(U) <= rsr::available_physical_memory());
        d.object.assign(std::size_t(limit), none);
        U mapped = 0;
        auto bind = [&](ObjectId key, U id) {
            require(key < limit && d.object[key] == none);
            if (state[id] == 1)
            {
                d.object[key] = id;
                ++mapped;
            }
        };
        for (std::size_t j = 0; j < meshes.size(); ++j)
        {
            auto [key, id] = meshes[j];
            if (id >= d.meshEnd || state[id] != 1)
                continue;
            if (j >= terrain.size() || terrain[j].id != key)
                continue;
            bool inside = true;
            for (const auto &vertex : terrain[j].vertices)
            {
                const auto &v = vertex.position;
                if (!d.bounds[id].contains({v.x, v.y, v.z}, .25))
                {
                    inside = false;
                    break;
                }
            }
            if (inside)
                bind(key, id);
        }
        // Without recovered props their bits stay unmapped,
        // which keeps them visible.
        if (props.sprp_rows)
        {
            require(props.sprp_rows == level[4]);
            Rows<U> payload(props.sprp_payload);
            const auto rows = 1 + std::size_t(payload[0]) * 32 + 3;
            const auto tail = rows + 16 * props.sprp_rows;
            require(tail <= payload.size());
            // A parented prop can move with its brush entity, so its stored bounds do not hold.
            const std::size_t parents = tail < payload.size() ? payload[tail] : 0;
            for (std::size_t j = 0; j < parents; ++j)
            {
                const U ordinal = payload[tail + 1 + 16 * j + 13];
                if (ordinal < level[4])
                    state[base + ordinal] = 2;
            }
            // The importer appends the static props after every entity; a .ent partition may have any name.
            require(props.static_props <= props.provenance.size());
            for (const auto &entry : std::span(props.provenance).last(props.static_props))
            {
                require(entry.ordinal < level[4]);
                const U id = base + entry.ordinal;
                Point origin;
                std::memcpy(&origin, payload.bytes.data() + 4 * (rows + 16ull * entry.ordinal), sizeof(origin));
                if (d.bounds[id].contains(origin, 1))
                    bind(entry.entity, id);
            }
        }
        for (U i = 0; i < sets.size(); ++i)
        {
            auto &words = d.cells[i].words;
            std::sort(sets[i].begin(), sets[i].end());
            for (U id : sets[i])
                if (state[id] == 1)
                {
                    if (words.empty() || words.back().first != id / 64)
                        words.emplace_back(id / 64, 0);
                    words.back().second |= 1ull << (id % 64);
                }
        }
        rsr::load_trace("portal: cells=" + std::to_string(cells.size()) + " portals=" + std::to_string(doors.size()) +
                        " mapped=" + std::to_string(mapped) +
                        " unmapped=" + std::to_string(d.meshEnd + level[4] - mapped));
        return result;
    }
    catch (const std::exception &e)
    {
        rsr::load_trace(std::string("portal: disabled: ") + e.what());
        return {};
    }
}
}
