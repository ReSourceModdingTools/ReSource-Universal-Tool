// Module "world": gives the engine-free world service the running game. The navigation mesh the engine loaded, its
// rays, its danger list and its entities go in; a chosen cover spot and a chosen way go back through the 2 calls
// the engine's own cover task and path builder make. Everything here runs on the server frame.
#include "../core/engine_class.hpp"
#include "../core/module.hpp"
#include "../knowledge/knowledge_api.hpp"
#include "../plugin.hpp"
#include "../senses/senses_api.hpp"
#include "../squad/squad_api.hpp"
#include "world_service.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <intrin.h>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace npci
{
using namespace spatial;

namespace
{
constexpr char kFile[] = "world.json";
constexpr std::uint8_t kFullRange = std::numeric_limits<std::uint8_t>::max(); // link ranges are 1/255 of an edge

struct Layout
{
    // Entities and NPCs.
    std::uint32_t handle = 0, origin = 0, team = 0, conditions = 0, pathfinder = 0, owner = 0, query = 0,
                  query_mesh = 0;
    // The path builder's filter, inside the pathfinder.
    std::uint32_t filter = 0, filter_include = 0, filter_exclude = 0, filter_traverses = 0;
    // The mesh.
    std::uint32_t mesh_array = 0, tiles = 0, tile_width = 0, max_tiles = 0, salt_bits = 0, tile_bits = 0,
                  polygon_bits = 0;
    std::uint32_t tile_salt = 0, tile_header = 0, tile_polygons = 0, tile_vertices = 0, tile_links = 0;
    std::uint32_t polygon_count = 0, link_count = 0, low = 0, high = 0;
    std::uint32_t first_link = 0, vertices = 0, flags = 0, vertex_count = 0, area = 0, group = 0, centre = 0;
    std::uint32_t link_ref = 0, link_next = 0, link_edge = 0, link_side = 0, link_low = 0, link_high = 0,
                  link_traverse = 0;
    std::uint32_t tile_size = 0, polygon_size = 0, link_size = 0;
    std::int64_t walk_flags = 0, closed_flags = 0, type_bits = 0, off_mesh = 0, first_group = 0, no_link = 0,
                 inner_side = 0, no_traverse = 0, traverse_bits = 0, success = 0;
    // The body of a soldier.
    std::uint32_t hulls = 0, hull_size = 0, hull_low = 0, hull_high = 0, hull_step = 0, hull_mesh = 0;
    std::int64_t hull_row = 0, mesh_count = 0;
    // Rays.
    std::uint32_t tracer = 0, hit_position = 0, hit_normal = 0, hit_fraction = 0, hit_contents = 0, hit_all_solid = 0,
                  hit_start_solid = 0, hit_entity = 0, trace_size = 0, ray_size = 0;
    std::uint32_t hit_surface_flags = 0;
    std::int64_t sky_flag = 0;
    std::uint32_t hit_surface = 0, surfaces = 0; // 0: this build does not tell what a wall is made of
    std::int64_t mask_shot = 0, mask_sight = 0, mask_body = 0, mask_ground = 0, mask_thrown = 0, slot_npc = 0,
                 slot_player = 0, index_bits = 0, invalid_handle = 0;
    // The game's own danger list.
    std::uint32_t dangers = 0, list_data = 0, list_count = 0, danger_size = 0, danger_entity = 0, danger_origin = 0,
                  danger_team = 0, danger_created = 0, danger_reach = 0, danger_weapon = 0;
    // What a record of that list, or an NPC, was made with. The game keeps 1 table with a row for each weapon.
    std::uint32_t angles = 0, velocity = 0, weapon_table = 0, weapon_row = 0, weapon_info = 0, weapon_name = 0,
                  grenade_weapon = 0, weapon_index = 0;
    std::int64_t no_weapon = 0;
    // The entity list, and what a zipline says about itself.
    std::uint32_t entries = 0, entry_size = 0, entry_entity = 0, line_next = 0, line_previous = 0, line_enabled = 0,
                  line_detaches = 0, line_scale = 0, line_count = 0, line_points = 0, line_room = 0;
};
// Only needed to hand a spot to the engine's cover task.
struct HintLayout
{
    std::uint32_t data_size = 0, data_name = 0, data_position = 0, data_type = 0, data_node = 0;
    std::uint32_t type = 0, owner = 0, next_use = 0, fov = 0, fov_cosine = 0, forward = 0, ideal_yaw = 0, scalar = 0,
                  disabled = 0, cover = 0, polygon = 0;
    std::uint32_t out_hint = 0, out_rating = 0, out_wait = 0;
    std::uint32_t next_search = 0, stand_until = 0; // of the NPC
    std::int64_t type_left = 0, type_right = 0, type_middle = 0, type_low = 0, cover_left = 0, cover_right = 0,
                 cover_standing = 0, cover_crouched = 0, corner = 0, best_rating = 0, found = 0;
};

Layout g_layout;
HintLayout g_hints;
Host* g_host = nullptr;
// False until the settings were read, and again after unload. The detours then pass straight through.
bool g_active = false;

const unsigned char* at_rva(std::uint64_t rva)
{
    return reinterpret_cast<const unsigned char*>(g_host->image().base + rva);
}
const unsigned char* plus(const void* object, std::uint64_t at)
{
    return static_cast<const unsigned char*>(object) + at;
}

// Collects what the bindings lack and names each missing thing once.
class Lookup
{
  public:
    Lookup(const Build& build, const char* what) : build_(build), what_(what)
    {
    }
    void field(const char* name, std::uint32_t size, std::uint32_t& out)
    {
        const Field* const found = build_.field(name);
        if (!found || found->size != size)
            return missing("field", name);
        out = found->at;
    }
    void global(const char* name, std::uint32_t& out)
    {
        if (!build_.global(name, out))
            missing("global", name);
    }
    void size(const char* name, std::uint32_t& out)
    {
        if (!build_.size(name, out) || out == 0)
            missing("size", name);
    }
    void value(const char* name, std::int64_t& out)
    {
        if (!build_.value(name, out))
            missing("value", name);
    }
    bool good() const
    {
        return good_;
    }

  private:
    void missing(const char* what, const char* name)
    {
        plugin::warn("world: %s, the bindings lack the %s %s", what_, what, name);
        good_ = false;
    }
    const Build& build_;
    const char* what_;
    bool good_ = true;
};

// The mesh of soldiers as the engine holds it now. Polygons are read when somebody asks and kept until the engine
// changes them. A polygon the engine reaches through an off-mesh link gets a plain edge to the far side instead.
class GameNav final : public NavSource
{
  public:
    void bind(std::uint32_t mesh_index)
    {
        index_ = mesh_index;
    }
    bool loaded() const
    {
        return mesh_ && current() == mesh_;
    }
    const void* mesh() const
    {
        return mesh_;
    }

    // Once per tick and at a level start, before anybody asks.
    void refresh()
    {
        const Layout& l = g_layout;
        const void* const now = current();
        std::uint64_t mark = 1469598103934665603ull;
        const auto mix = [&](std::uint64_t number) { mark = (mark ^ number) * 1099511628211ull; };
        const unsigned char* const tiles = now ? read<const unsigned char*>(now, l.tiles) : nullptr;
        const std::int32_t count = tiles ? read<std::int32_t>(now, l.max_tiles) : 0;
        mix(reinterpret_cast<std::uintptr_t>(now));
        mix(reinterpret_cast<std::uintptr_t>(tiles));
        for (std::int32_t i = 0; i < count; ++i)
        {
            const unsigned char* const tile = tiles + static_cast<std::size_t>(i) * l.tile_size;
            mix(read<std::uint32_t>(tile, l.tile_salt));
            mix(read<std::uintptr_t>(tile, l.tile_header));
        }
        if (mark != mark_)
        {
            mark_ = mark;
            mesh_ = tiles && count > 0 ? now : nullptr;
            polygons_.clear();
            stale_.clear();
            ++revision_;
            index_tiles();
        }
        else if (!stale_.empty())
        {
            for (const PolyKey key : stale_)
                polygons_.erase(key);
            stale_.clear();
            ++revision_;
        }
    }

    const NavPolygon* polygon(PolyKey key) const override
    {
        Found at;
        if (!loaded() || !find(key, at))
            return nullptr;
        const std::uint16_t flags = read<std::uint16_t>(at.polygon, g_layout.flags);
        const std::uint32_t first = read<std::uint32_t>(at.polygon, g_layout.first_link);
        const auto known = polygons_.find(key);
        if (known == polygons_.end() || (!known->second.usable && usable(at.polygon)))
        {
            // Nobody holds a pointer to an entry that was never usable, so it can be filled again in place.
            if (known != polygons_.end())
                stale_.insert(key);
            Known& entry = polygons_[key];
            entry.flags = flags;
            entry.first_link = first;
            entry.usable = usable(at.polygon);
            if (entry.usable)
                build(key, at, entry.shape);
            return entry.usable ? &entry.shape : nullptr;
        }
        if (known->second.flags != flags || known->second.first_link != first)
            stale_.insert(key); // read again at the next tick, pointers given out stay good until then
        return known->second.usable && usable(at.polygon) ? &known->second.shape : nullptr;
    }

    void around(const Vec3& centre, float radius, std::vector<PolyKey>& out) const override
    {
        if (!loaded() || cell_ <= 0)
            return;
        std::vector<std::size_t> near_tiles;
        const double across = 2.0 * radius / cell_ + 2;
        // Written so that a radius without end also looks at the tiles instead of at empty cells.
        if (!(across * across <= static_cast<double>(tiles_.size())))
            for (std::size_t i = 0; i < tiles_.size(); ++i)
                near_tiles.push_back(i);
        else
            for (std::int64_t y = cell(centre.y - radius); y <= cell(centre.y + radius); ++y)
                for (std::int64_t x = cell(centre.x - radius); x <= cell(centre.x + radius); ++x)
                    if (const auto found = cells_.find({x, y}); found != cells_.end())
                        near_tiles.insert(near_tiles.end(), found->second.begin(), found->second.end());
        std::sort(near_tiles.begin(), near_tiles.end());
        near_tiles.erase(std::unique(near_tiles.begin(), near_tiles.end()), near_tiles.end());
        for (const std::size_t i : near_tiles)
        {
            Tile& tile = tiles_[i];
            if (tile.low.x > centre.x + radius || tile.high.x < centre.x - radius || tile.low.y > centre.y + radius ||
                tile.high.y < centre.y - radius)
                continue;
            measure(tile);
            for (std::size_t p = 0; p < tile.sizes.size(); ++p)
                if (distance_2d(tile.sizes[p].centre, centre) <= radius + tile.sizes[p].radius &&
                    usable(tile.polygons + p * g_layout.polygon_size))
                    out.push_back(tile.first | static_cast<PolyKey>(p));
        }
    }

    std::uint64_t revision() const override
    {
        return revision_;
    }

    PolyKey unsalted(PolyKey key) const
    {
        return loaded() ? key & ((1u << (tile_bits_ + polygon_bits_)) - 1) : key;
    }
    // A file's polygon number has no salt; the running mesh counts how often a tile was replaced.
    PolyKey salted(PolyKey key) const
    {
        if (!loaded())
            return key;
        const std::uint32_t tile = (key >> polygon_bits_) & ((1u << tile_bits_) - 1);
        if (tile >= tile_count_)
            return key;
        const std::uint32_t salt = read<std::uint32_t>(tile_at(tile), g_layout.tile_salt);
        return (key & ((1u << (tile_bits_ + polygon_bits_)) - 1)) | salt << (tile_bits_ + polygon_bits_);
    }

    struct Step
    {
        PolyKey polygon;
        std::uint8_t traverse; // as the engine writes it
    };
    // The engine's own steps from 1 polygon to the next, an off-mesh polygon between them included. False when the
    // link is gone or the filter does not let the walker use it.
    bool steps_between(PolyKey from, PolyKey to, std::uint8_t traverse, const void* filter,
                       std::vector<Step>& out) const
    {
        Found a, b;
        if (!loaded() || !find(from, a) || !find(to, b) || !passes(filter, b.polygon))
            return false;
        bool done = false;
        each_link(a, [&](const unsigned char* link) {
            const std::uint8_t raw = read<std::uint8_t>(link, g_layout.link_traverse);
            if (done || read<PolyKey>(link, g_layout.link_ref) != to || kind(raw) != traverse || !allows(filter, raw))
                return;
            out.push_back({to, raw});
            done = true;
        });
        if (done)
            return true;
        each_link(a, [&](const unsigned char* link) {
            const std::uint8_t raw = read<std::uint8_t>(link, g_layout.link_traverse);
            const PolyKey middle = read<PolyKey>(link, g_layout.link_ref);
            Found between;
            if (done || kind(raw) != traverse || !allows(filter, raw) || !find(middle, between) ||
                !off_mesh(between.polygon) || !passes(filter, between.polygon))
                return;
            each_link(between, [&](const unsigned char* onward) {
                const std::uint8_t last = read<std::uint8_t>(onward, g_layout.link_traverse);
                if (done || read<PolyKey>(onward, g_layout.link_ref) != to || !allows(filter, last))
                    return;
                out.push_back({middle, raw});
                out.push_back({to, last});
                done = true;
            });
        });
        return done;
    }

  private:
    struct Found
    {
        const unsigned char* tile = nullptr;
        const unsigned char* header = nullptr;
        const unsigned char* polygon = nullptr;
    };
    struct Known
    {
        NavPolygon shape;
        std::uint32_t first_link = 0;
        std::uint16_t flags = 0;
        bool usable = false;
    };
    struct Size
    {
        Vec3 centre;
        float radius = 0;
    };
    struct Tile
    {
        PolyKey first = 0; // the reference of polygon 0
        const unsigned char* polygons = nullptr;
        const unsigned char* vertices = nullptr;
        std::uint32_t count = 0;
        Vec3 low, high;
        bool measured = false;
        std::vector<Size> sizes;
    };

    const void* current() const
    {
        return read<const void*>(at_rva(g_layout.mesh_array), index_ * sizeof(void*));
    }
    const unsigned char* tile_at(std::uint32_t tile) const
    {
        return read<const unsigned char*>(mesh_, g_layout.tiles) + static_cast<std::size_t>(tile) * g_layout.tile_size;
    }
    std::int64_t cell(float at) const
    {
        return static_cast<std::int64_t>(std::floor(at / cell_));
    }

    void index_tiles()
    {
        const Layout& l = g_layout;
        tiles_.clear();
        cells_.clear();
        tile_count_ = 0;
        cell_ = 0;
        if (!mesh_)
            return;
        salt_bits_ = read<std::uint32_t>(mesh_, l.salt_bits);
        tile_bits_ = read<std::uint32_t>(mesh_, l.tile_bits);
        polygon_bits_ = read<std::uint32_t>(mesh_, l.polygon_bits);
        const float width = read<float>(mesh_, l.tile_width);
        // A reference has 32 bits. Anything else is no mesh this layout describes.
        if (tile_bits_ == 0 || polygon_bits_ == 0 || salt_bits_ == 0 || salt_bits_ > 32 || tile_bits_ > 32 ||
            polygon_bits_ > 32 || salt_bits_ + tile_bits_ + polygon_bits_ > 32 || !std::isfinite(width) || width <= 0)
        {
            plugin::warn("world: the navigation mesh does not have the expected layout and is not used");
            mesh_ = nullptr;
            return;
        }
        cell_ = width;
        tile_count_ = static_cast<std::uint32_t>(read<std::int32_t>(mesh_, l.max_tiles));
        for (std::uint32_t i = 0; i < tile_count_; ++i)
        {
            const unsigned char* const place = tile_at(i);
            const unsigned char* const header = read<const unsigned char*>(place, l.tile_header);
            if (!header)
                continue;
            Tile tile;
            tile.first = read<std::uint32_t>(place, l.tile_salt) << (tile_bits_ + polygon_bits_) | i << polygon_bits_;
            tile.polygons = read<const unsigned char*>(place, l.tile_polygons);
            tile.vertices = read<const unsigned char*>(place, l.tile_vertices);
            const std::int32_t count = read<std::int32_t>(header, l.polygon_count);
            tile.low = read<Vec3>(header, l.low);
            tile.high = read<Vec3>(header, l.high);
            if (!tile.polygons || !tile.vertices || count <= 0)
                continue;
            tile.count = static_cast<std::uint32_t>(count);
            const std::size_t number = tiles_.size();
            for (std::int64_t y = cell(tile.low.y); y <= cell(tile.high.y); ++y)
                for (std::int64_t x = cell(tile.low.x); x <= cell(tile.high.x); ++x)
                    cells_[{x, y}].push_back(number);
            tiles_.push_back(std::move(tile));
        }
    }

    static Vec3 vertex(const unsigned char* vertices, const unsigned char* polygon, std::size_t i)
    {
        const std::uint16_t number = read<std::uint16_t>(polygon, g_layout.vertices + i * sizeof(std::uint16_t));
        return read<Vec3>(vertices, number * sizeof(Vec3));
    }
    static bool off_mesh(const unsigned char* polygon)
    {
        return (read<std::uint8_t>(polygon, g_layout.area) & g_layout.type_bits) == g_layout.off_mesh;
    }
    static bool usable(const unsigned char* polygon)
    {
        const std::uint16_t flags = read<std::uint16_t>(polygon, g_layout.flags);
        return !off_mesh(polygon) && (flags & g_layout.walk_flags) != 0 && (flags & g_layout.closed_flags) == 0 &&
               read<std::uint16_t>(polygon, g_layout.group) >= g_layout.first_group;
    }
    static std::uint8_t kind(std::uint8_t raw)
    {
        return raw == g_layout.no_traverse ? kWalk : static_cast<std::uint8_t>(raw & g_layout.traverse_bits);
    }
    static bool passes(const void* filter, const unsigned char* polygon)
    {
        const std::uint16_t flags = read<std::uint16_t>(polygon, g_layout.flags);
        return (flags & read<std::uint16_t>(filter, g_layout.filter_include)) != 0 &&
               (flags & read<std::uint16_t>(filter, g_layout.filter_exclude)) == 0;
    }
    static bool allows(const void* filter, std::uint8_t raw)
    {
        const std::uint8_t traverse = kind(raw);
        return traverse == kWalk || (read<std::uint32_t>(filter, g_layout.filter_traverses) >> traverse & 1u) != 0;
    }

    static void measure(Tile& tile)
    {
        if (tile.measured)
            return;
        tile.measured = true;
        tile.sizes.resize(tile.count);
        for (std::uint32_t p = 0; p < tile.count; ++p)
        {
            const unsigned char* const polygon = tile.polygons + static_cast<std::size_t>(p) * g_layout.polygon_size;
            Size& size = tile.sizes[p];
            size.centre = npci::read<Vec3>(polygon, g_layout.centre);
            const std::size_t corners = npci::read<std::uint8_t>(polygon, g_layout.vertex_count);
            for (std::size_t i = 0; i < corners; ++i)
                size.radius = (std::max)(size.radius, distance_2d(size.centre, vertex(tile.vertices, polygon, i)));
        }
    }

    bool find(PolyKey key, Found& out) const
    {
        const Layout& l = g_layout;
        if (key == kNoPolygon)
            return false;
        const std::uint32_t tile = (key >> polygon_bits_) & ((1u << tile_bits_) - 1);
        const std::uint32_t number = key & ((1u << polygon_bits_) - 1);
        if (tile >= tile_count_)
            return false;
        out.tile = tile_at(tile);
        out.header = read<const unsigned char*>(out.tile, l.tile_header);
        const std::uint32_t salt_mask = static_cast<std::uint32_t>((1ull << salt_bits_) - 1);
        if (!out.header || (read<std::uint32_t>(out.tile, l.tile_salt) & salt_mask) !=
                               (key >> (tile_bits_ + polygon_bits_) & salt_mask) ||
            number >= static_cast<std::uint32_t>((std::max)(0, read<std::int32_t>(out.header, l.polygon_count))))
            return false;
        out.polygon = read<const unsigned char*>(out.tile, l.tile_polygons) +
                      static_cast<std::size_t>(number) * l.polygon_size;
        return true;
    }

    template <class Visit> static void each_link(const Found& at, Visit visit)
    {
        const Layout& l = g_layout;
        const unsigned char* const links = read<const unsigned char*>(at.tile, l.tile_links);
        const std::int32_t count = read<std::int32_t>(at.header, l.link_count);
        if (!links || count <= 0)
            return;
        const std::uint32_t all = static_cast<std::uint32_t>(count);
        std::uint32_t link = read<std::uint32_t>(at.polygon, l.first_link);
        // A chain is never longer than the tile's links; a damaged one must not hang the game.
        for (std::uint32_t seen = 0; seen < all && link != static_cast<std::uint32_t>(l.no_link) && link < all; ++seen)
        {
            const unsigned char* const one = links + static_cast<std::size_t>(link) * l.link_size;
            link = read<std::uint32_t>(one, l.link_next);
            if (read<PolyKey>(one, l.link_ref) != kNoPolygon)
                visit(one);
        }
    }

    void build(PolyKey key, const Found& at, NavPolygon& out) const
    {
        const Layout& l = g_layout;
        out = {};
        out.key = key;
        out.centre = read<Vec3>(at.polygon, l.centre);
        out.group = read<std::uint16_t>(at.polygon, l.group);
        const unsigned char* const vertices = read<const unsigned char*>(at.tile, l.tile_vertices);
        const std::size_t corners = read<std::uint8_t>(at.polygon, l.vertex_count);
        for (std::size_t i = 0; i < corners; ++i)
        {
            out.outline.push_back(vertex(vertices, at.polygon, i));
            out.radius = (std::max)(out.radius, distance(out.centre, out.outline.back()));
        }
        if (corners < 3)
            return;
        std::vector<std::vector<std::pair<float, float>>> open(corners); // the shares of each side people walk across
        each_link(at, [&](const unsigned char* link) {
            const PolyKey to = read<PolyKey>(link, l.link_ref);
            const std::uint8_t raw = read<std::uint8_t>(link, l.link_traverse);
            Found target;
            if (!find(to, target))
                return;
            NavEdge edge;
            edge.traverse = kind(raw);
            if (off_mesh(target.polygon))
            {
                const unsigned char* const ends = read<const unsigned char*>(target.tile, l.tile_vertices);
                const Vec3 one = vertex(ends, target.polygon, 0), two = vertex(ends, target.polygon, 1);
                const bool first_is_here = distance(closest_on_polygon(one, out), one) <=
                                           distance(closest_on_polygon(two, out), two);
                edge.a = edge.b = first_is_here ? one : two;
                each_link(target, [&](const unsigned char* onward) {
                    edge.to = read<PolyKey>(onward, l.link_ref);
                    if (edge.to != key)
                        out.edges.push_back(edge);
                });
                return;
            }
            const std::size_t side = read<std::uint8_t>(link, l.link_edge);
            if (side >= corners)
                return;
            float from = 0, until = 1;
            if (read<std::uint8_t>(link, l.link_side) != l.inner_side)
            {
                from = static_cast<float>(read<std::uint8_t>(link, l.link_low)) / kFullRange;
                until = static_cast<float>(read<std::uint8_t>(link, l.link_high)) / kFullRange;
            }
            const Vec3 a = out.outline[side], b = out.outline[(side + 1) % corners];
            edge.to = to;
            edge.a = lerp(a, b, from);
            edge.b = lerp(a, b, until);
            out.edges.push_back(edge);
            if (edge.traverse == kWalk)
                open[side].emplace_back(from, until);
        });
        for (std::size_t side = 0; side < corners; ++side)
        {
            std::sort(open[side].begin(), open[side].end());
            const Vec3 a = out.outline[side], b = out.outline[(side + 1) % corners];
            const auto wall = [&](float from, float until) {
                // Shorter than the format can tell apart is no gap.
                if (until - from <= 1.5f / kFullRange)
                    return;
                NavEdge edge;
                edge.a = lerp(a, b, from);
                edge.b = lerp(a, b, until);
                out.edges.push_back(edge);
            };
            float reached = 0;
            for (const auto& [from, until] : open[side])
            {
                wall(reached, from);
                reached = (std::max)(reached, until);
            }
            wall(reached, 1);
        }
    }

    std::uint32_t index_ = 0;
    const void* mesh_ = nullptr;
    std::uint64_t mark_ = 0, revision_ = 1;
    std::uint32_t salt_bits_ = 0, tile_bits_ = 0, polygon_bits_ = 0, tile_count_ = 0;
    float cell_ = 0;
    mutable std::vector<Tile> tiles_;
    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<std::size_t>> cells_;
    mutable std::unordered_map<PolyKey, Known> polygons_;
    mutable std::set<PolyKey> stale_;
};

using RayInitFn = void (*)(void* ray, const Vec3* start, const Vec3* end, const Vec3* low, const Vec3* high,
                           const Vec3* up);
using TraceFn = void (*)(void* tracer, const void* ray, std::uint32_t mask, void* filter, void* trace);
RayInitFn g_ray_init = nullptr;
TraceFn g_trace = nullptr;
using SurfaceNameFn = const char* (*)(const void* surfaces, int index);
SurfaceNameFn g_surface_name = nullptr;

// What the engine asks during a trace, in the engine's own order of virtual functions.
class SkipPeople
{
  public:
    SkipPeople(Handle ignore, bool world_only) : ignore_(ignore), world_only_(world_only)
    {
    }
    virtual void dispose(unsigned int)
    {
    }
    virtual bool should_hit(void* entity, int)
    {
        if (!entity)
            return true;
        const Handle handle = read<Handle>(entity, g_layout.handle);
        // Not everything a trace meets is a game entity. What is not in the entity list is part of the level.
        if (g_host->entity(handle) != entity)
            return true;
        if (handle == ignore_)
            return false;
        if (world_only_)
            return (handle & ((1u << g_layout.index_bits) - 1)) == 0;
        return !asks(entity, g_layout.slot_npc) && !asks(entity, g_layout.slot_player);
    }
    virtual int trace_type()
    {
        return 0; // everything
    }
    virtual bool reject(void*)
    {
        return false;
    }

  private:
    static bool asks(void* entity, std::int64_t slot)
    {
        using Ask = bool (*)(void*);
        return read<Ask>(read<const void*>(entity, 0), static_cast<std::size_t>(slot))(entity);
    }
    Handle ignore_;
    bool world_only_;
};

class GameRays final : public TraceSource
{
  public:
    Hit line(const Vec3& from, const Vec3& to, Ray kind, Handle ignore) override
    {
        return cast(from, to, Vec3{}, Vec3{}, kind, ignore);
    }
    Hit hull(const Vec3& from, const Vec3& to, const Vec3& mins, const Vec3& maxs, Ray kind, Handle ignore) override
    {
        return cast(from, to, mins, maxs, kind, ignore);
    }
    std::string surface_name(int surface) const override
    {
        const void* const list = g_surface_name && surface >= 0 ? read<const void*>(at_rva(g_layout.surfaces), 0) : nullptr;
        const char* const name = list ? g_surface_name(list, surface) : nullptr;
        return name ? name : "";
    }

  private:
    struct alignas(16) Block
    {
        unsigned char bytes[16];
    };

    static std::uint32_t mask_of(Ray kind)
    {
        const Layout& l = g_layout;
        switch (kind)
        {
        case Ray::shot:
            return static_cast<std::uint32_t>(l.mask_shot);
        case Ray::sight:
            return static_cast<std::uint32_t>(l.mask_sight);
        case Ray::body:
            return static_cast<std::uint32_t>(l.mask_body);
        case Ray::thrown:
            return static_cast<std::uint32_t>(l.mask_thrown);
        case Ray::ground:
            break;
        }
        return static_cast<std::uint32_t>(l.mask_ground);
    }

    Hit cast(const Vec3& from, const Vec3& to, const Vec3& low, const Vec3& high, Ray kind, Handle ignore)
    {
        const Layout& l = g_layout;
        Hit out;
        out.position = to;
        void* const tracer = read<void*>(at_rva(l.tracer), 0);
        if (!tracer)
            return out;
        const std::uint32_t mask = mask_of(kind);
        SkipPeople filter(ignore, kind == Ray::ground);
        const Vec3 up{0, 0, 1};
        const float whole = distance(from, to);
        const Vec3 way = normalized(to - from);
        ray_.assign(l.ray_size / sizeof(Block) + 1, Block{});
        Vec3 start = from;
        for (;;)
        {
            trace_.assign(l.trace_size / sizeof(Block) + 1, Block{});
            g_ray_init(ray_.data(), &start, &to, &low, &high, &up);
            g_trace(tracer, ray_.data(), mask, &filter, trace_.data());
            const void* const trace = trace_.data();
            const float fraction = read<float>(trace, l.hit_fraction);
            const bool solid = read<std::uint8_t>(trace, l.hit_start_solid) != 0 ||
                               read<std::uint8_t>(trace, l.hit_all_solid) != 0;
            if (fraction >= 1 && !solid)
                return out;
            const Vec3 end = read<Vec3>(trace, l.hit_position);
            if (!solid && (read<std::uint32_t>(trace, l.hit_contents) & mask) == 0)
            {
                // The engine stopped at a surface this kind of ray goes through. On from 1 unit behind it.
                start = end + way;
                if (distance(from, start) >= whole)
                    return out;
                continue;
            }
            out.hit = true;
            out.inside = solid;
            out.position = end;
            out.normal = read<Vec3>(trace, l.hit_normal);
            out.sky = (read<std::uint16_t>(trace, l.hit_surface_flags) & l.sky_flag) != 0;
            if (l.hit_surface)
                out.surface = read<std::uint8_t>(trace, l.hit_surface);
            out.fraction = whole > 0 ? (std::clamp)(distance(from, end) / whole, 0.0f, 1.0f) : 0.0f;
            if (const void* const entity = read<const void*>(trace, l.hit_entity))
            {
                const Handle handle = read<Handle>(entity, l.handle);
                // Entity 0 is the world.
                if ((handle & ((1u << l.index_bits) - 1)) != 0 && g_host->entity(handle) == entity)
                    out.entity = handle;
            }
            return out;
        }
    }
    std::vector<Block> ray_, trace_;
};

GameNav g_nav;
GameRays g_rays;
std::unique_ptr<WorldService> g_service;

const void* finder_of(const void* npc)
{
    return npc ? read<const void*>(npc, g_layout.pathfinder) : nullptr;
}
// Whether the NPC walks on the mesh this service reads. A much larger one has a mesh of its own.
bool on_our_mesh(const void* npc)
{
    const void* const finder = finder_of(npc);
    return finder && g_nav.loaded() &&
           read<const void*>(plus(finder, g_layout.query), g_layout.query_mesh) == g_nav.mesh();
}

// A held spot, given to the engine's cover task as 1 of its own hints. Hints are made when needed, moved while
// nobody holds them and never deleted, because the engine keeps pointers to them.

using FindHintFn = int (*)(void* npc, const Vec3* where, float radius, void* out);
using CreateHintFn = void* (*)(const void* data, const char* map_data, int cover);
using MoveFn = void (*)(void* entity, const Vec3* to);
FindHintFn g_find_hint = nullptr;
CreateHintFn g_create_hint = nullptr;
MoveFn g_set_origin = nullptr;
MoveFn g_set_angles = nullptr;

struct PooledHint
{
    void* entity = nullptr;
    Handle handle = kNoHandle;
    Handle user = kNoHandle; // the NPC it is offered to
};
std::vector<PooledHint> g_pool;
bool g_hints_refused = false; // the game removes hints in this level

bool alive(const PooledHint& hint)
{
    return g_host->entity(hint.handle) == hint.entity;
}
Handle holder_of(const PooledHint& hint)
{
    const Handle owner = read<Handle>(hint.entity, g_hints.owner);
    return owner == static_cast<Handle>(g_layout.invalid_handle) ? kNoHandle : owner;
}
void switch_hint(const PooledHint& hint, bool on)
{
    write(hint.entity, g_hints.disabled, static_cast<std::uint8_t>(on ? 0 : 1));
}

void stop_offering(Handle who)
{
    for (PooledHint& hint : g_pool)
        if (hint.user == who)
            hint.user = kNoHandle;
}

bool hold(Handle who, const CoverSpot& spot, std::string& error)
{
    const HintLayout& h = g_hints;
    void* const npc = g_host->npc(who);
    if (!npc)
        error = "there is no such NPC";
    else if (!on_our_mesh(npc))
        error = "the NPC walks on another navigation mesh";
    else if (!spot.can_fire())
        error = "nobody can fire from this spot, the engine's cover task needs one to fire from";
    else if (g_hints_refused)
        error = "the game keeps no cover hints in this level";
    else
        error.clear();
    if (!error.empty())
        return false;

    std::int64_t type = h.type_middle, cover = h.cover_standing;
    float facing = spot.yaw;
    if (spot.kind == CoverKind::corner_left)
    {
        type = h.type_left;
        cover = h.cover_left;
        facing += 90.0f;
    }
    else if (spot.kind == CoverKind::corner_right)
    {
        type = h.type_right;
        cover = h.cover_right;
        facing -= 90.0f;
    }
    else if (spot.hidden_stance() == Stance::crouched)
    {
        type = h.type_low;
        cover = h.cover_crouched;
    }
    const bool corner = spot.kind == CoverKind::corner_left || spot.kind == CoverKind::corner_right;

    stop_offering(who);
    PooledHint* use = nullptr;
    for (PooledHint& hint : g_pool)
        if (hint.user == kNoHandle && alive(hint) && holder_of(hint) == kNoHandle)
            use = &hint;
    if (!use)
    {
        std::vector<unsigned char> data(h.data_size, static_cast<unsigned char>(0));
        // The engine keeps this pointer.
        static const char name[] = "npc_intellect_cover";
        write(data.data(), h.data_name, static_cast<const char*>(name));
        write(data.data(), h.data_position, spot.position);
        write(data.data(), h.data_type, static_cast<std::int16_t>(type));
        write(data.data(), h.data_node, std::int32_t{-1}); // no node of the map's own network
        PooledHint made;
        made.entity = g_create_hint(data.data(), nullptr, static_cast<int>(cover));
        if (made.entity)
            made.handle = read<Handle>(made.entity, g_layout.handle);
        if (!made.entity || !alive(made))
        {
            error = "the game made no cover hint";
            return false;
        }
        g_pool.push_back(made);
        use = &g_pool.back();
    }
    void* const hint = use->entity;
    const Vec3 angles{0, spot.yaw, 0};
    g_set_origin(hint, &spot.position);
    g_set_angles(hint, &angles);
    // The state of held cover decides alone when a side is no longer protected. With an angle of its own the game gave
    // the spot up at every decision while the wall still hid him, and took it again at the next.
    constexpr float kAllAround = 360, kNoCosine = -2;
    write(hint, h.type, static_cast<std::int16_t>(type));
    write(hint, h.fov, kAllAround);
    write(hint, h.fov_cosine, kNoCosine);
    write(hint, h.forward, from_yaw(spot.yaw));
    write(hint, h.ideal_yaw, std::remainder(facing, 360.0f));
    write(hint, h.scalar, corner ? static_cast<float>(h.corner) : 0.0f);
    write(hint, h.cover, static_cast<std::int32_t>(cover));
    write(hint, h.polygon, spot.polygon);
    write(hint, h.next_use, 0.0f);
    use->user = who;
    // Off until its NPC asks, so nobody else's search takes it.
    switch_hint(*use, false);
    // A search that found nothing before says nothing about this spot.
    write(npc, h.next_search, 0.0f);
    return true;
}

int hook_find_hint(void* npc, const Vec3* where, float radius, void* out)
{
    if (g_active && npc && out)
    {
        const auto lock = g_host->guard();
        const Handle who = read<Handle>(npc, g_layout.handle);
        CoverSpot spot;
        if (g_service->held_cover(who, spot) && g_service->cover_state(who) == CoverState::good &&
            g_service->compromised().count(spot.id) == 0 && g_nav.polygon(spot.polygon))
            for (const PooledHint& hint : g_pool)
                if (hint.user == who && alive(hint) && (holder_of(hint) == kNoHandle || holder_of(hint) == who))
                {
                    switch_hint(hint, true);
                    write(out, g_hints.out_hint, hint.entity);
                    write(out, g_hints.out_rating, static_cast<std::int32_t>(g_hints.best_rating));
                    write(out, g_hints.out_wait, std::int32_t{0});
                    return static_cast<int>(g_hints.found);
                }
    }
    return g_find_hint(npc, where, radius, out);
}

void look_after_hints()
{
    for (auto it = g_pool.begin(); it != g_pool.end();)
    {
        if (!alive(*it))
        {
            if (!g_hints_refused)
                plugin::warn("world: the game removed a cover hint, held cover is left to the planner in this level");
            g_hints_refused = true;
            it = g_pool.erase(it);
            continue;
        }
        switch_hint(*it, holder_of(*it) != kNoHandle);
        ++it;
    }
}

// A chosen way, given to the engine as the answer of its own path search.

using FindPathFn = std::uint32_t (*)(const void* query, PolyKey start, PolyKey end, const Vec3* from, const Vec3* to,
                                     const void* filter, PolyKey* path, std::uint8_t* traverses, int* count, int size);
FindPathFn g_find_path = nullptr;
std::uintptr_t g_path_return = 0;
std::map<Handle, std::vector<PathStep>> g_corridors;

bool follow(Handle who, const Leg& leg, std::string& error)
{
    const void* const npc = g_host->npc(who);
    if (!npc)
        error = "there is no such NPC";
    else if (!on_our_mesh(npc))
        error = "the NPC walks on another navigation mesh";
    else if (leg.corridor.empty())
        error = "the leg has no polygons";
    else
    {
        g_corridors[who] = leg.corridor;
        return true;
    }
    return false;
}

// The part of the corridor between the 2 polygons the engine asks about. False: the engine searches itself.
bool feed(const void* query, PolyKey start, PolyKey end, const void* filter, PolyKey* path, std::uint8_t* traverses,
          int* count, int size)
{
    if (!filter || !path || !traverses || !count || size <= 0 || !g_nav.loaded() ||
        read<const void*>(query, g_layout.query_mesh) != g_nav.mesh())
        return false;
    const void* const finder = static_cast<const unsigned char*>(filter) - g_layout.filter;
    const void* const npc = read<const void*>(finder, g_layout.owner);
    if (!npc || finder_of(npc) != finder)
        return false;
    const auto found = g_corridors.find(read<Handle>(npc, g_layout.handle));
    if (found == g_corridors.end())
        return false;
    const std::vector<PathStep>& corridor = found->second;
    const auto is = [](PolyKey key) { return [key](const PathStep& step) { return step.polygon == key; }; };
    const auto first = std::find_if(corridor.begin(), corridor.end(), is(start));
    const auto last = std::find_if(first, corridor.end(), is(end));
    if (first == corridor.end() || last == corridor.end())
        return false;
    std::vector<GameNav::Step> steps{{start, static_cast<std::uint8_t>(g_layout.no_traverse)}};
    for (auto it = first; it != last; ++it)
    {
        const PathStep& next = *std::next(it);
        if (!g_nav.steps_between(it->polygon, next.polygon, next.traverse, filter, steps))
            return false;
    }
    if (steps.size() > static_cast<std::size_t>(size))
        return false;
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        path[i] = steps[i].polygon;
        traverses[i] = steps[i].traverse;
    }
    *count = static_cast<int>(steps.size());
    return true;
}

std::uint32_t hook_find_path(const void* query, PolyKey start, PolyKey end, const Vec3* from, const Vec3* to,
                             const void* filter, PolyKey* path, std::uint8_t* traverses, int* count, int size)
{
    if (g_active && query && reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == g_path_return)
    {
        const auto lock = g_host->guard();
        if (!g_corridors.empty() && feed(query, start, end, filter, path, traverses, count, size))
            return static_cast<std::uint32_t>(g_layout.success);
    }
    return g_find_path(query, start, end, from, to, filter, path, traverses, count, size);
}

bool read_level_file(const std::string& name, std::string& bytes, std::string& error)
{
    const std::filesystem::path relative(name);
    if (relative.empty() || relative.has_root_path() ||
        std::find(relative.begin(), relative.end(), std::filesystem::path("..")) != relative.end())
    {
        error = "the name of the file is one below the game's folder";
        return false;
    }
    std::ifstream file(g_host->game_folder() / relative, std::ios::binary);
    if (!file)
    {
        error = "there is no file " + name;
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (file.bad())
    {
        error = name + " cannot be read";
        return false;
    }
    return true;
}

// Only ever below the game's folder. Runs on a worker thread, so it takes the folder with it.
bool write_level_file(const std::filesystem::path& folder, const std::string& name, const std::string& bytes,
                      std::string& error)
{
    const std::filesystem::path relative(name);
    if (relative.empty() || relative.has_root_path() ||
        std::find(relative.begin(), relative.end(), std::filesystem::path("..")) != relative.end())
    {
        error = "the name of the file is one below the game's folder";
        return false;
    }
    const std::filesystem::path file = folder / relative;
    std::error_code failed;
    std::filesystem::create_directories(file.parent_path(), failed);
    if (failed)
    {
        error = "the folder of " + name + " cannot be made, " + failed.message();
        return false;
    }
    // Written beside it and moved over it, so a game that ends in between leaves no half file.
    std::filesystem::path beside = file;
    beside += ".new";
    {
        std::ofstream out(beside, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out)
        {
            error = name + " cannot be written";
            std::filesystem::remove(beside, failed);
            return false;
        }
    }
    std::filesystem::rename(beside, file, failed);
    if (!failed)
        return true;
    error = name + " cannot be replaced, " + failed.message();
    std::error_code ignored;
    std::filesystem::remove(beside, ignored);
    return false;
}

// The game's name of the weapon in this row of its table, empty when there is none.
std::string weapon_name(std::uint16_t row)
{
    const Layout& l = g_layout;
    if (row == static_cast<std::uint16_t>(l.no_weapon))
        return {};
    const unsigned char* const table = read<const unsigned char*>(at_rva(l.weapon_table), 0);
    const unsigned char* const info =
        table ? read<const unsigned char*>(table, static_cast<std::size_t>(row) * l.weapon_row + l.weapon_info)
              : nullptr;
    return info ? std::string(reinterpret_cast<const char*>(info + l.weapon_name)) : std::string();
}

class World final : public Module
{
  public:
    bool load(Host& host) override
    {
        g_host = &host;
        if (!host.entities())
        {
            plugin::warn("world: entity handles cannot be resolved in this game build");
            return false;
        }
        if (!bind(host.build()))
            return false;
        g_ray_init = reinterpret_cast<RayInitFn>(host.callable("ray_init"));
        g_trace = reinterpret_cast<TraceFn>(host.callable("trace_ray_filtered"));
        if (!g_ray_init || !g_trace)
            return false;
        if (g_layout.surfaces)
            g_surface_name = reinterpret_cast<SurfaceNameFn>(host.callable("surface_name"));

        WorldPorts ports;
        ports.loaded = [] { return g_nav.loaded(); };
        ports.publish = [&host](Event event) { host.kernel().publish(std::move(event)); };
        ports.wanted = [&host](std::string_view kind) { return host.kernel().wanted(kind); };
        ports.add_job = [&host](int priority, std::function<bool()> job, Item item) {
            host.kernel().add_job("world", priority, std::move(job), item);
        };
        ports.traverses = [&host](Handle who) -> std::uint32_t {
            const void* const finder = finder_of(host.npc(who));
            return finder ? read<std::uint32_t>(plus(finder, g_layout.filter), g_layout.filter_traverses) : 0;
        };
        ports.position_of = [&host](Handle who, Vec3& out) {
            const void* const entity = host.entity(who);
            if (entity)
                out = read<Vec3>(entity, g_layout.origin);
            return entity != nullptr;
        };
        ports.team_of = [&host](Handle who) {
            const void* const entity = host.entity(who);
            return entity ? read<std::int32_t>(entity, g_layout.team) : 0;
        };
        ports.salted = [](PolyKey key) { return g_nav.salted(key); };
        ports.unsalted = [](PolyKey key) { return g_nav.unsalted(key); };
        ports.add_idle_job = [&host](std::function<bool()> job, Item item) {
            item.idle = true;
            host.kernel().add_job("world", 0, std::move(job), item);
        };
        ports.background = [&host](std::function<std::function<void()>()> work) {
            host.kernel().add_background("world", std::move(work));
        };
        ports.write_file = [folder = host.game_folder()](const std::string& name, const std::string& bytes,
                                                         std::string& error) {
            return write_level_file(folder, name, bytes, error);
        };
        if (reads_lines_)
        {
            ports.lines = [this, &host] { return find_lines(host); };
            ports.line_points = [this, &host](Handle who, std::vector<Vec3>& out) {
                const void* part = host.entity(who);
                std::set<const void*> seen;
                while (is_line(host, part) && seen.insert(part).second)
                {
                    const void* const before = host.entity(read<Handle>(part, g_layout.line_previous));
                    if (!is_line(host, before))
                        break;
                    part = before;
                }
                Line line;
                const bool whole = is_line(host, part) && read_line(host, part, line);
                out = std::move(line.points);
                return whole;
            };
        }
        if (names_grenades_)
            ports.thrown_weapon = [&host](Handle who) -> std::string {
                const void* const npc = host.npc(who);
                const void* const weapon = npc ? read<const void*>(npc, g_layout.grenade_weapon) : nullptr;
                return weapon ? weapon_name(read<std::uint16_t>(weapon, g_layout.weapon_index)) : std::string();
            };
        ports.read_file = read_level_file;
        if (bind_cover(host))
        {
            ports.hold = hold;
            ports.release = stop_offering;
        }
        else
            plugin::warn("world: the engine's cover task is not fed in this game build, every query still works");
        if (bind_corridor(host))
        {
            ports.follow = follow;
            ports.unfollow = [](Handle who) { g_corridors.erase(who); };
        }
        else
            plugin::warn("world: the engine's path search is not fed in this game build, every query still works");

        // Asked for at each use: these modules may load later than this one, or not at all.
        ports.look = [&host](Handle observer, Handle target, double exposed) {
            Senses* const senses = service_of<Senses>(host, "senses");
            if (!senses)
                return;
            LookConditions look;
            look.exposed = exposed;
            // The world has no light of its own. What somebody else said about it stays.
            Value args = Value::object(), known;
            args.set("soldier", Value::ent(observer)).set("who", Value::ent(target));
            std::string error;
            if (host.registry().call("senses.look", args, known, error))
                look.light = known.number_or("light", look.light);
            senses->set_look(observer, target, look);
        };
        ports.observed = [&host](const Observation& observation) {
            if (Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge"))
                knowledge->note_observation(observation);
        };

        g_service = std::make_unique<WorldService>(g_nav, g_rays, std::move(ports));
        std::vector<std::string> problems;
        register_world(host.registry(), *g_service, &problems);
        for (const std::string& problem : problems)
            plugin::warn("world: %s", problem.c_str());
        host.provide("world", static_cast<WorldApi*>(g_service.get()));
        host.kernel().watch("casualty.");
        host.kernel().watch(kPain);
        watches_events_ = true;
        return true;
    }

    void unload() override
    {
        g_active = false;
        if (watches_events_)
        {
            watches_events_ = false;
            g_host->kernel().unwatch("casualty.");
            g_host->kernel().unwatch(kPain);
            watch_aims(*g_host, false);
        }
        if (g_service)
            g_service->stop();
        // A hint the game still knows must not be offered by its own search later.
        for (const PooledHint& hint : g_pool)
            if (alive(hint) && holder_of(hint) == kNoHandle)
                switch_hint(hint, false);
        g_pool.clear();
        g_corridors.clear();
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed) || !changed)
            return;
        WorldSettings settings;
        Problems problems;
        const bool good = read_world_settings(text_in, settings, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s", problem.c_str());
        if (!good)
        {
            plugin::warn("world: %s", g_active ? "the settings from before stay in use" : "nothing works without it");
            return;
        }
        g_service->configure(std::move(settings));
        // The game knows how large its soldiers are.
        const Layout& l = g_layout;
        Body body = g_service->body();
        const std::uint32_t mesh = read<std::uint32_t>(hull(), l.hull_mesh);
        if (mesh < static_cast<std::uint32_t>(l.mesh_count))
            g_nav.bind(mesh);
        else
            plugin::warn("world: the game's hull names mesh %u, there are %d. The first one is used", mesh,
                         static_cast<int>(l.mesh_count));
        const Vec3 low = read<Vec3>(hull(), l.hull_low), high = read<Vec3>(hull(), l.hull_high);
        body.radius = high.x;
        body.height = high.z - low.z;
        body.step = read<float>(hull(), l.hull_step);
        std::string error;
        if (!g_service->set_body(body, error))
            plugin::warn("world: the game's hull is not used, %s", error.c_str());
        g_active = true;
        // Whether the file fits depends on the settings.
        wanted_files_ = g_service->sidecar_name().empty() ? files_of_level()
                                                          : std::vector<std::string>{g_service->sidecar_name()};
        g_service->load_sidecar({}, error);
    }

    void level_start(Host& host) override
    {
        // Also called when only the AI settings were read again, so the level itself is looked at.
        g_nav.refresh();
        look_at_level(host.time());
    }

    void tick(Host& host, double now) override
    {
        advance(host, now);
    }

    void decision(Host& host, void* npc, const Snapshot& snapshot) override
    {
        if (!host.ticks() && (!began_ || snapshot.time != last_))
            advance(host, snapshot.time);
        if (!g_active)
            return;
        watch_opponents(host, snapshot.handle);
        feed(host, npc, snapshot.handle);
        if (compromised_ < 0)
            return;
        const std::size_t word = g_layout.conditions + static_cast<std::size_t>(compromised_ / 32) * 4;
        const std::uint32_t bit = 1u << (compromised_ % 32);
        CoverSpot spot;
        const bool told = told_.erase(snapshot.handle) != 0;
        if (!g_service->held_cover(snapshot.handle, spot))
            return;
        if (g_service->cover_state(snapshot.handle) == CoverState::good &&
            g_service->compromised().count(spot.id) == 0)
        {
            const bool corner = spot.kind == CoverKind::corner_left || spot.kind == CoverKind::corner_right;
            const auto mine = std::find_if(g_pool.begin(), g_pool.end(),
                                           [&](const PooledHint& hint) { return hint.user == snapshot.handle; });
            if (mine == g_pool.end() || !alive(*mine))
                return;
            if (holder_of(*mine) != snapshot.handle)
            {
                // Without a hint in hand the game crouches him by the distance to the enemy, and stands him up again
                // once he has it.
                const float until = static_cast<float>(snapshot.time) + g_service->settings().cover_settle_seconds;
                if (spot.hidden_stance() == Stance::standing && read<float>(npc, g_hints.stand_until) < until)
                    write(npc, g_hints.stand_until, until);
            }
            else if (corner && !told && (read<std::uint32_t>(npc, word) & bit) != 0)
                // The game's own reason at a corner is an enemy who came too close. Without the mark it would get the
                // same corner back.
                g_service->mark_compromised(spot.id, g_service->settings().cover_crowded_seconds);
            return;
        }
        // The engine leaves a cover spot when this condition is set. Only for a hint of ours the NPC sits at.
        for (const PooledHint& hint : g_pool)
            if (hint.user == snapshot.handle && alive(hint) && holder_of(hint) == snapshot.handle)
            {
                write(npc, word, read<std::uint32_t>(npc, word) | bit);
                told_.insert(snapshot.handle);
            }
    }

    void event(Host& host, const Event& event) override
    {
        if (!g_active)
            return;
        if (event.kind == kPain)
            g_service->note_hit(event.source);
        else if (event.kind == kAim)
            note_aim(host, event);
        else if ((event.kind == "casualty.down" || event.kind == "casualty.leader_down") && event.has_position)
        {
            // The dead man's entity may be gone. Whoever understood it is of his squad.
            const int team = g_service->ports().team_of(event.source);
            g_service->note_loss(event.position, team != 0 ? team : g_service->ports().team_of(event.subject));
        }
    }

    void removed(void* npc) override
    {
        if (!npc || !g_service)
            return;
        const Handle who = read<Handle>(npc, g_layout.handle);
        told_.erase(who);
        g_service->removed(who);
    }

  private:
    // Hands over what the soldier and his squad know. The rays for it are cast by a job.
    static void watch_opponents(const Host& host, Handle soldier)
    {
        const Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge");
        if (!knowledge)
            return;
        const SquadService* const squads = service_of<SquadService>(host, "squad");
        const SquadId squad = squads ? squads->squad_of(soldier) : kNoSquad;
        const std::vector<Contact> own = knowledge->contacts_of_member(soldier);
        for (const Contact& contact : own)
            g_service->watch_opponent(soldier, squad, contact, true);
        if (squad == kNoSquad)
            return;
        // A newer sighting by a squadmate says where the soldier's eyes will find the opponent.
        for (const Contact& contact : knowledge->contacts_of_squad(squad))
            if (std::none_of(own.begin(), own.end(), [&](const Contact& one) {
                    return one.who == contact.who && one.last_seen >= contact.last_seen;
                }))
                g_service->watch_opponent(soldier, squad, contact, false);
    }

    // What the squad believes, in shares of time the settings give.
    static void feed(const Host& host, const void* npc, Handle soldier)
    {
        const Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge");
        const SquadService* const squads = service_of<SquadService>(host, "squad");
        const SquadId squad = squads ? squads->squad_of(soldier) : kNoSquad;
        const float yaw = read<Vec3>(npc, g_layout.angles).y;
        if (!g_service->think(soldier, squad, yaw) || !knowledge)
            return;
        std::vector<Believed> opponents;
        for (const Contact& contact :
             squad == kNoSquad ? knowledge->contacts_of_member(soldier) : knowledge->contacts_of_squad(squad))
        {
            Believed one;
            one.who = contact.who;
            one.seen = contact.visible;
            // Stays empty while nobody in the squad has seen what he carries.
            if (squad != kNoSquad)
                knowledge->weapon_curve(squad, contact.who, one.curve);
            Belief belief;
            if (squad != kNoSquad && !contact.visible && knowledge->belief(squad, contact.who, belief) && belief.lost)
            {
                for (const BeliefPlace& place : belief.places)
                    if (!place.cleared)
                        one.places.push_back({place.position, place.weight});
            }
            else
                one.places.push_back({contact.position, contact.confidence});
            opponents.push_back(std::move(one));
        }
        g_service->feed_opponents(soldier, squad, opponents);
    }

    // He fires where he believes the opponent, so nothing is read from the opponent himself.
    static void note_aim(const Host& host, const Event& event)
    {
        const Knowledge* const knowledge = service_of<Knowledge>(host, "knowledge");
        if (!knowledge)
            return;
        for (const Contact& contact : knowledge->contacts_of_member(event.source))
            if (contact.who == event.subject)
                g_service->note_aim(event.source, contact.position);
    }

    const unsigned char* hull() const
    {
        return at_rva(g_layout.hulls + static_cast<std::uint64_t>(g_layout.hull_row) * g_layout.hull_size);
    }

    bool bind(const Build& build)
    {
        Layout& l = g_layout;
        Lookup from(build, "module off");
        from.field("entity.handle", 4, l.handle);
        from.field("entity.origin", sizeof(Vec3), l.origin);
        from.field("entity.team", 4, l.team);
        from.field("entity.angles", sizeof(Vec3), l.angles);
        from.field("npc.conditions", 12, l.conditions);
        from.field("npc.pathfinder", 8, l.pathfinder);
        from.field("component.owner", 8, l.owner);
        from.field("pathfinder.query", 0, l.query);
        from.field("pathfinder.filter", 0, l.filter);
        from.field("nav_query.mesh", 8, l.query_mesh);
        from.field("nav_filter.include", 2, l.filter_include);
        from.field("nav_filter.exclude", 2, l.filter_exclude);
        from.field("nav_filter.traverses", 4, l.filter_traverses);
        from.global("navmesh_array", l.mesh_array);
        from.field("nav_mesh.tiles", 8, l.tiles);
        from.field("nav_mesh.tile_width", 4, l.tile_width);
        from.field("nav_mesh.max_tiles", 4, l.max_tiles);
        from.field("nav_mesh.salt_bits", 4, l.salt_bits);
        from.field("nav_mesh.tile_bits", 4, l.tile_bits);
        from.field("nav_mesh.polygon_bits", 4, l.polygon_bits);
        from.field("nav_tile.salt", 4, l.tile_salt);
        from.field("nav_tile.header", 8, l.tile_header);
        from.field("nav_tile.polygons", 8, l.tile_polygons);
        from.field("nav_tile.vertices", 8, l.tile_vertices);
        from.field("nav_tile.links", 8, l.tile_links);
        from.field("nav_header.polygon_count", 4, l.polygon_count);
        from.field("nav_header.link_count", 4, l.link_count);
        from.field("nav_header.low", sizeof(Vec3), l.low);
        from.field("nav_header.high", sizeof(Vec3), l.high);
        from.field("nav_polygon.first_link", 4, l.first_link);
        from.field("nav_polygon.vertices", 0, l.vertices);
        from.field("nav_polygon.flags", 2, l.flags);
        from.field("nav_polygon.vertex_count", 1, l.vertex_count);
        from.field("nav_polygon.area", 1, l.area);
        from.field("nav_polygon.group", 2, l.group);
        from.field("nav_polygon.centre", sizeof(Vec3), l.centre);
        from.field("nav_link.ref", 4, l.link_ref);
        from.field("nav_link.next", 4, l.link_next);
        from.field("nav_link.edge", 1, l.link_edge);
        from.field("nav_link.side", 1, l.link_side);
        from.field("nav_link.low", 1, l.link_low);
        from.field("nav_link.high", 1, l.link_high);
        from.field("nav_link.traverse", 1, l.link_traverse);
        from.size("nav_tile", l.tile_size);
        from.size("nav_polygon", l.polygon_size);
        from.size("nav_link", l.link_size);
        from.value("nav_flag.walk", l.walk_flags);
        from.value("nav_flag.disabled", l.closed_flags);
        from.value("nav_polygon_type.bits", l.type_bits);
        from.value("nav_polygon_type.off_mesh", l.off_mesh);
        from.value("nav_group.first_usable", l.first_group);
        from.value("nav_link_end.none", l.no_link);
        from.value("nav_link_side.inner", l.inner_side);
        from.value("traverse_type.none", l.no_traverse);
        from.value("traverse_type.bits", l.traverse_bits);
        from.value("nav_status.success", l.success);
        from.global("hull_table", l.hulls);
        from.size("hull", l.hull_size);
        from.field("hull.low", sizeof(Vec3), l.hull_low);
        from.field("hull.high", sizeof(Vec3), l.hull_high);
        from.field("hull.step", 4, l.hull_step);
        from.field("hull.mesh", 4, l.hull_mesh);
        from.value("hull_row.human", l.hull_row);
        from.value("nav_mesh.count", l.mesh_count);
        from.global("engine_trace_server", l.tracer);
        from.field("trace.position", sizeof(Vec3), l.hit_position);
        from.field("trace.normal", sizeof(Vec3), l.hit_normal);
        from.field("trace.fraction", 4, l.hit_fraction);
        from.field("trace.contents", 4, l.hit_contents);
        from.field("trace.all_solid", 1, l.hit_all_solid);
        from.field("trace.start_solid", 1, l.hit_start_solid);
        from.field("trace.entity", 8, l.hit_entity);
        from.field("trace.surface_flags", 2, l.hit_surface_flags);
        from.value("surface_flag.sky", l.sky_flag);
        from.size("trace", l.trace_size);
        from.size("ray", l.ray_size);
        from.value("trace_mask.shot", l.mask_shot);
        from.value("trace_mask.sight", l.mask_sight);
        from.value("trace_mask.body", l.mask_body);
        from.value("trace_mask.ground", l.mask_ground);
        from.value("trace_mask.thrown", l.mask_thrown);
        from.value("entity_slot.is_npc", l.slot_npc);
        from.value("entity_slot.is_player", l.slot_player);
        from.value("handle.index_bits", l.index_bits);
        from.value("handle.invalid", l.invalid_handle);
        if (!from.good())
            return false;
        // Without these 2 the module works, it only knows less.
        Lookup dangers(build, "the game's danger list is not read");
        dangers.global("danger_areas_normal", l.dangers);
        dangers.field("utl_vector.data", 8, l.list_data);
        dangers.field("utl_vector.count", 4, l.list_count);
        dangers.size("danger_area", l.danger_size);
        dangers.field("danger_area.entity", 4, l.danger_entity);
        dangers.field("danger_area.origin", sizeof(Vec3), l.danger_origin);
        dangers.field("danger_area.safe_team", 4, l.danger_team);
        dangers.field("danger_area.created", 4, l.danger_created);
        dangers.field("danger_area.reach_squared", 4, l.danger_reach);
        dangers.field("entity.velocity", sizeof(Vec3), l.velocity);
        reads_dangers_ = dangers.good();
        Lookup names(build, "every danger of the game counts as one of an unknown weapon");
        names.field("danger_area.weapon", 2, l.danger_weapon);
        names.global("weapon_info_table", l.weapon_table);
        names.size("weapon_info_row", l.weapon_row);
        names.field("weapon_info_row.info", 8, l.weapon_info);
        names.field("weapon_info.name", 0, l.weapon_name);
        names.value("weapon_index.none", l.no_weapon);
        names_weapons_ = names.good();
        Lookup walls(build, "every wall muffles noises like one of an unknown material");
        walls.field("trace.surface", 1, l.hit_surface);
        walls.global("surface_list", l.surfaces);
        if (!walls.good())
            l.hit_surface = l.surfaces = 0;
        Lookup grenades(build, "nobody knows which grenade an NPC carries");
        grenades.field("npc.grenade_weapon", 8, l.grenade_weapon);
        grenades.field("weapon.info_index", 2, l.weapon_index);
        names_grenades_ = grenades.good() && names_weapons_;
        Lookup lines(build, "nobody knows the ziplines of the level");
        lines.global("entity_list", l.entries);
        lines.size("entity_entry", l.entry_size);
        lines.field("entity_entry.entity", 8, l.entry_entity);
        lines.field("zipline.next", 4, l.line_next);
        lines.field("zipline.previous", 4, l.line_previous);
        lines.field("zipline.enabled", 1, l.line_enabled);
        lines.field("zipline.detach_end_on_use", 1, l.line_detaches);
        lines.field("zipline.speed_scale", 4, l.line_scale);
        lines.field("zipline.point_count", 4, l.line_count);
        const Field* const rope = build.field("zipline.points");
        if (rope)
        {
            l.line_points = rope->at;
            l.line_room = rope->size / static_cast<std::uint32_t>(sizeof(Vec3));
        }
        else
            plugin::warn("world: the bindings lack the field zipline.points, nobody knows the ziplines of the level");
        reads_lines_ = lines.good() && rope;
        Lookup level(build, "no file of the level is looked for");
        level.global("server_map_name", map_name_);
        level.size("server_map_name", map_name_size_);
        names_level_ = level.good();
        return true;
    }

    bool bind_cover(Host& host)
    {
        HintLayout& h = g_hints;
        Lookup from(host.build(), "held cover");
        from.size("hint_data", h.data_size);
        from.field("hint_data.name", 8, h.data_name);
        from.field("hint_data.position", sizeof(Vec3), h.data_position);
        from.field("hint_data.type", 2, h.data_type);
        from.field("hint_data.node", 4, h.data_node);
        from.field("hint.type", 2, h.type);
        from.field("hint.owner", 4, h.owner);
        from.field("hint.next_use", 4, h.next_use);
        from.field("hint.fov", 4, h.fov);
        from.field("hint.fov_cosine", 4, h.fov_cosine);
        from.field("hint.forward", sizeof(Vec3), h.forward);
        from.field("hint.ideal_yaw", 4, h.ideal_yaw);
        from.field("hint.scalar", 4, h.scalar);
        from.field("hint.disabled", 1, h.disabled);
        from.field("hint.cover", 4, h.cover);
        from.field("hint.polygon", 4, h.polygon);
        from.field("npc.next_cover_search", 4, h.next_search);
        from.field("npc.stand_until", 4, h.stand_until);
        from.field("hint_answer.hint", 8, h.out_hint);
        from.field("hint_answer.rating", 4, h.out_rating);
        from.field("hint_answer.wait", 4, h.out_wait);
        from.value("hint_type.cover_left", h.type_left);
        from.value("hint_type.cover_right", h.type_right);
        from.value("hint_type.cover_medium", h.type_middle);
        from.value("hint_type.cover_low", h.type_low);
        from.value("hint_cover.left", h.cover_left);
        from.value("hint_cover.right", h.cover_right);
        from.value("hint_cover.standing", h.cover_standing);
        from.value("hint_cover.crouched", h.cover_crouched);
        from.value("hint_cover.corner_scalar", h.corner);
        from.value("hint_answer.clear_line", h.best_rating);
        from.value("hint_answer.found", h.found);
        if (!from.good())
            return false;
        const int bits = static_cast<int>(sizeof(Snapshot::conditions)) * 8;
        compromised_ = host.build().condition("SHOOTING_COVER_HINT_COMPROMISED");
        if (compromised_ >= bits)
            compromised_ = -1;
        g_create_hint = reinterpret_cast<CreateHintFn>(host.callable("create_hint"));
        g_set_origin = reinterpret_cast<MoveFn>(host.callable("set_abs_origin"));
        g_set_angles = reinterpret_cast<MoveFn>(host.callable("set_abs_angles"));
        return g_create_hint && g_set_origin && g_set_angles &&
               host.subscribe("find_shooting_cover_hint", reinterpret_cast<void*>(&hook_find_hint),
                              reinterpret_cast<void**>(&g_find_hint));
    }

    bool bind_corridor(Host& host)
    {
        // The search is used by others too. Only the path builder's own call is answered.
        const Site* const call = host.build().site("build_route_find_path_call");
        const Site* const target = host.build().site("find_path");
        if (!call || !target)
        {
            plugin::warn("world: the bindings lack the path builder's search call");
            return false;
        }
        const Image& image = host.image();
        if (call_target(image, *call) != image.base + target->rva)
        {
            plugin::warn("world: the path builder's search call is not the expected one");
            return false;
        }
        constexpr std::uintptr_t call_length = 5;
        g_path_return = image.base + call->rva + call_length;
        return host.subscribe("find_path", reinterpret_cast<void*>(&hook_find_path),
                              reinterpret_cast<void**>(&g_find_path));
    }

    // Empty when the game holds no plain name there.
    std::string level_name() const
    {
        if (!names_level_)
            return {};
        const char* const from = reinterpret_cast<const char*>(at_rva(map_name_));
        std::string name;
        for (std::uint32_t i = 0; i < map_name_size_; ++i)
        {
            const char letter = from[i];
            if (letter == 0)
                return name;
            if (letter <= ' ' || letter > '~' || letter == '/' || letter == '\\' || letter == ':')
                return {};
            name.push_back(letter);
        }
        return {};
    }

    void look_at_level(double now)
    {
        const std::string name = level_name();
        if (began_ && name == level_ && now >= last_)
            return;
        began_ = true;
        level_ = name;
        last_ = now;
        // The game deleted its entities with the old level.
        g_pool.clear();
        g_corridors.clear();
        g_hints_refused = false;
        g_service->reset();
        g_service->set_level(name);
        wanted_files_ = files_of_level();
    }

    void advance(Host& host, double now)
    {
        if (!g_active)
            return;
        g_nav.refresh();
        look_at_level(now);
        last_ = now;
        watch_aims(host, g_service->settings().claims.lane_hold > 0);
        look_after_hints();
        g_service->begin(now);
        if (reads_dangers_)
            mirror_dangers(host);
        if (wanted_files_.empty() || !g_service->ready())
            return;
        for (const std::string& file : std::exchange(wanted_files_, {}))
        {
            std::error_code ignored;
            std::string error;
            // Without one the ground is worked out where it is needed, and the rest of the level in spare time.
            if (!std::filesystem::exists(host.game_folder() / file, ignored))
                continue;
            if (g_service->load_sidecar(file, error))
                break;
            plugin::warn("world: %s is not used, %s", file.c_str(), error.c_str());
        }
    }

    // The file that came with the level counts before the one made here.
    std::vector<std::string> files_of_level() const
    {
        if (level_.empty())
            return {};
        std::vector<std::string> files{"maps/ai/" + level_ + ".spatial"};
        if (const std::string made = g_service->made_sidecar_name(); !made.empty())
            files.push_back(made);
        return files;
    }

    // An aim reading costs a ray for each one, so they are only asked for while somebody uses them.
    void watch_aims(Host& host, bool wanted)
    {
        if (wanted == watches_aims_)
            return;
        watches_aims_ = wanted;
        if (wanted)
            host.kernel().watch(kAim);
        else
            host.kernel().unwatch(kAim);
    }

    // The points of 1 stretch of rope: as it hangs now, or straight between its ends when the game holds none.
    std::vector<Vec3> rope_of(const Host& host, const void* line) const
    {
        const Layout& l = g_layout;
        std::vector<Vec3> points;
        const std::int32_t count = read<std::int32_t>(line, l.line_count);
        if (count >= 2 && static_cast<std::uint32_t>(count) <= l.line_room)
            for (std::int32_t i = 0; i < count; ++i)
                points.push_back(read<Vec3>(line, l.line_points + static_cast<std::size_t>(i) * sizeof(Vec3)));
        else if (const void* const end = host.entity(read<Handle>(line, l.line_next)))
            points = {read<Vec3>(line, l.origin), read<Vec3>(end, l.origin)};
        if (std::any_of(points.begin(), points.end(), [](const Vec3& at) { return !std::isfinite(dot(at, at)); }))
            points.clear();
        return points;
    }

    bool is_line(const Host& host, const void* entity)
    {
        return entity && classes_.native(host.image(), entity) == g_service->settings().line_class;
    }

    // From its first stretch on. False when it cannot be ridden from end to end.
    bool read_line(const Host& host, const void* first, Line& line)
    {
        const Layout& l = g_layout;
        line.id = read<Handle>(first, l.handle);
        line.speed_scale = read<float>(first, l.line_scale);
        bool whole = std::isfinite(line.speed_scale);
        std::set<const void*> seen;
        for (const void* part = first; is_line(host, part) && seen.insert(part).second;
             part = host.entity(read<Handle>(part, l.line_next)))
        {
            const std::vector<Vec3> rope = rope_of(host, part);
            whole = whole && rope.size() > 1 && read<std::uint8_t>(part, l.line_enabled) != 0;
            line.points.insert(line.points.end(), rope.begin(), rope.end());
            // Its far end falls once somebody takes it, so nobody starts from there.
            line.backward = line.backward && read<std::uint8_t>(part, l.line_detaches) == 0;
        }
        return whole;
    }

    // Every zipline of the level. A line over several nodes is 1 line.
    std::vector<Line> find_lines(const Host& host)
    {
        const Layout& l = g_layout;
        std::vector<Line> result;
        const std::uint64_t slots = std::uint64_t{1} << l.index_bits;
        for (std::uint64_t i = 0; i < slots; ++i)
        {
            const std::uint64_t at = l.entries + i * l.entry_size;
            if (at + l.entry_size > host.image().size)
                break;
            const void* const first = read<const void*>(at_rva(at), l.entry_entity);
            if (!is_line(host, first) || is_line(host, host.entity(read<Handle>(first, l.line_previous))))
                continue;
            Line line;
            if (read_line(host, first, line))
                result.push_back(std::move(line));
        }
        return result;
    }

    // The engine's own list of places its NPCs run from: grenades and whatever scripts added.
    void mirror_dangers(const Host& host) const
    {
        const Layout& l = g_layout;
        const unsigned char* const list = at_rva(l.dangers);
        const unsigned char* const records = read<const unsigned char*>(list, l.list_data);
        const std::int32_t count = records ? read<std::int32_t>(list, l.list_count) : 0;
        std::vector<GameDanger> found;
        std::set<std::string> taken;
        for (std::int32_t i = 0; i < count; ++i)
        {
            const unsigned char* const record = records + static_cast<std::size_t>(i) * l.danger_size;
            const float reach_squared = read<float>(record, l.danger_reach);
            GameDanger danger;
            danger.created = read<float>(record, l.danger_created);
            danger.position = read<Vec3>(record, l.danger_origin);
            const Handle source = read<Handle>(record, l.danger_entity);
            if (source != static_cast<Handle>(l.invalid_handle))
                danger.source = source;
            // The record keeps the place it was made at. What it is about may have moved on since.
            if (const void* const entity = danger.source != kNoHandle ? host.entity(danger.source) : nullptr)
            {
                danger.position = read<Vec3>(entity, l.origin);
                danger.velocity = read<Vec3>(entity, l.velocity);
            }
            if (!(reach_squared > 0) || !std::isfinite(reach_squared) ||
                !std::isfinite(dot(danger.position, danger.position)) ||
                !std::isfinite(dot(danger.velocity, danger.velocity)))
                continue;
            danger.radius = std::sqrt(reach_squared);
            danger.team = (std::max)(0, read<std::int32_t>(record, l.danger_team)); // below 0: safe for nobody
            if (names_weapons_)
                danger.weapon = weapon_name(read<std::uint16_t>(record, l.danger_weapon));
            danger.id = "game:" + std::to_string(source) + ":" + std::to_string(danger.created);
            // 2 places without an entity can be made at the same moment.
            while (!taken.insert(danger.id).second)
                danger.id += "+";
            found.push_back(std::move(danger));
        }
        g_service->mirror_dangers(found);
    }

    static constexpr std::string_view kPain = "perception.pain";
    static constexpr std::string_view kAim = "aim.ray";

    int compromised_ = -1; // the number of the engine's condition
    std::set<Handle> told_; // whom the plugin itself told so at his last decision
    EngineClasses classes_;
    bool reads_lines_ = false;
    bool reads_dangers_ = false, names_level_ = false, names_weapons_ = false, names_grenades_ = false;
    bool watches_events_ = false, watches_aims_ = false;
    std::uint32_t map_name_ = 0, map_name_size_ = 0;
    bool began_ = false;
    double last_ = 0;
    std::string level_;
    std::vector<std::string> wanted_files_; // the first that fits is loaded once the mesh is there
};
} // namespace

Module* world_module()
{
    static World module;
    return &module;
}
} // namespace npci
