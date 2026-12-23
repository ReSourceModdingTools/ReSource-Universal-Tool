#include "modules/ReBuild/map_navigation_contents.hpp"
#include "formats/map_static_props.hpp"
#include "formats/map_spawn_markers.hpp"
// Original native world collision packet boundary; no external implementation.
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "foundation/core.hpp"
#include <string_view>
#include <limits>
#include "foundation/rb_profile.hpp"
#include "formats/rb_ai_navigation.hpp"
#include <rapidjson/document.h>
#include <cstdio>
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <iostream>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace rsr::map::bsp
{
namespace
{
using J = rapidjson::Value;
// Takes the string itself: the call that fills it may be the first argument.
void need(bool value, const std::string &why)
{
    if (!value)
        throw Error(std::string(why));
}
void need(bool value, const char *why)
{
    if (!value)
        throw Error(why);
}
std::uint32_t u32(const Bytes &b, std::size_t at)
{
    return View{b}.u32(at);
}
double f32(const Bytes &b, std::size_t at)
{
    auto f = std::bit_cast<float>(u32(b, at));
    need(std::isfinite(f), "Nonfinite world collision value");
    return f;
}
void put(Bytes &b, std::size_t at, std::uint32_t v)
{
    need(at <= b.size() && 4 <= b.size() - at, "World model patch exceeds bounds");
    for (unsigned k = 0; k < 4; ++k)
        b[at + k] = std::uint8_t(v >> (k * 8));
}
const J &field(const J &v, const char *key)
{
    need(v.IsObject() && v.HasMember(key), "Missing collision packet field");
    return v[key];
}
std::string text(const J &v)
{
    need(v.IsString(), "Invalid collision packet text");
    return {v.GetString(), v.GetStringLength()};
}
// Receipt counts and offsets mirror u32 native fields.
constexpr std::size_t u32_max = (std::numeric_limits<std::uint32_t>::max)();
std::size_t integer(const J &v, std::size_t max)
{
    need(v.IsUint64() && v.GetUint64() <= max, "Collision packet integer exceeds bounds");
    return std::size_t(v.GetUint64());
}
double number(const J &v)
{
    need(v.IsNumber() && std::isfinite(v.GetDouble()), "Invalid collision packet number");
    return v.GetDouble();
}
bool hash(std::string_view s)
{
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
// rBSP identity, lump ids and packet-owned streams from formats/profiles/formats/rbsp47.json
// (the same profile the Python packet writer reads).
struct Rbsp47Profile
{
    unsigned version{}, max_lump{}, vertices{}, models{}, surface_names{}, contents_masks{},
        surface_properties{}, bvh_nodes{}, bvh_leaf_data{}, game_lump{};
    std::map<std::string, std::pair<unsigned, bool>> sections;
};
const Rbsp47Profile &rbsp47()
{
    static const Rbsp47Profile profile = [] {
        namespace P = rsr::map::rb_profile;
        const J *doc = rsr::map::rb_profile_json("formats/rbsp47.json");
        need(doc && doc->IsObject(), "rBSP format profile (formats/profiles/formats/rbsp47.json) is missing or invalid");
        auto value = [](const J *v, const char *why) {
            need(v && (v->IsUint64() || v->IsString()), why);
            return unsigned(P::number(*v));
        };
        const J *lumps = P::member(doc, "lumps");
        auto id = [&](const char *name) {
            return value(P::member(P::member(lumps, name), "id"), "rBSP format profile lacks a collision lump id");
        };
        Rbsp47Profile r;
        const J *header = P::member(doc, "header");
        r.version = value(P::member(doc, "version"), "rBSP format profile lacks version");
        r.max_lump = value(P::member(header, "lump_count"), "rBSP format profile lacks lump_count") - 1;
        r.vertices = id("vertices");
        r.models = id("models");
        r.surface_names = id("surface_names");
        r.contents_masks = id("contents_masks");
        r.surface_properties = id("surface_properties");
        r.bvh_nodes = id("bvh_nodes");
        r.bvh_leaf_data = id("bvh_leaf_data");
        r.game_lump = id("game_lump");
        const J *packet = P::member(doc, "world_collision_packet");
        const std::string format(P::text(*packet, "section_id_format"));
        const J *rows = P::member(packet, "sections");
        need(rows && rows->IsArray() && !format.empty(), "rBSP format profile lacks world_collision_packet sections");
        for (const auto &row : rows->GetArray())
        {
            const std::string lump(P::text(row, "lump")), operation(P::text(row, "operation"));
            need(operation == "append" || operation == "replace", "Unknown world collision packet operation");
            const unsigned lump_id = id(lump.c_str());
            char hex[16];
            std::snprintf(hex, sizeof hex, "%02x", lump_id);
            std::string key = format;
            for (const auto &[token, with] :
                 {std::pair<std::string, std::string>{"{id:02x}", hex}, {"{operation}", operation}})
                if (auto at = key.find(token); at != std::string::npos)
                    key.replace(at, token.size(), with);
            need(r.sections.emplace(key, std::pair{lump_id, operation == "append"}).second,
                 "Repeated world collision packet section");
        }
        return r;
    }();
    return profile;
}
struct Bounds
{
    std::array<double, 3> lo{1e300, 1e300, 1e300}, hi{-1e300, -1e300, -1e300};
};
void merge(Bounds &b, const Bounds &c)
{
    for (unsigned a = 0; a < 3; ++a)
    {
        b.lo[a] = std::min(b.lo[a], c.lo[a]);
        b.hi[a] = std::max(b.hi[a], c.hi[a]);
    }
}
bool encloses(const Bounds &b, const Bounds &c)
{
    for (unsigned a = 0; a < 3; ++a)
        if (b.lo[a] > c.lo[a] || b.hi[a] < c.hi[a])
            return false;
    return true;
}
}
CollisionTreeFacts check_collision_tree(const collision::Lumps &lumps, std::size_t model_index, CollisionTreeUse &use,
                                        const CollisionLeafReader &read)
{
    namespace c = collision;
    // What is below a node child, or below one half of a node.
    struct Part
    {
        Bounds box;
        std::uint32_t contents{};
        bool prop{}; // contents of a prop model are not known here
    };
    std::string why;
    c::Tree tree;
    const auto model = c::read_model(lumps.models, model_index);
    need(model.has_value(), "Collision model is missing");
    need(c::model_tree(lumps, model_index, tree, why), why);
    need(!tree.empty(), "Model has no collision tree");
    need(std::isfinite(tree.scale) && tree.scale > 0 && std::isfinite(tree.scale * 65536.f), "Invalid collision scale");
    for (const auto v : tree.origin)
        need(std::isfinite(v), "Nonfinite collision origin");
    const auto gate_mask = [&](std::size_t index) {
        const auto mask = c::contents_mask(tree, index);
        need(mask.has_value(), "Collision contents index exceeds the mask table");
        return *mask;
    };
    const auto own_words = [&](std::size_t address, std::size_t count) {
        for (std::size_t w = model->leaf + address; w < model->leaf + address + count; ++w)
            need(!use.words[w]++, "Overlapping collision leaf ownership");
    };
    std::vector<std::uint32_t> order; // nodes as visited; the positions are the local ids used below
    std::vector<std::array<Part, 4>> below;
    const auto ids = std::span(use.ids).subspan(model->node);
    std::vector<c::GroupEntry> entries;
    std::vector<c::Primitive> primitives;
    c::Hull hull;
    CollisionTreeFacts facts;
    struct Visitor
    {
        std::function<void(const c::Slot &)> slot;
        std::function<void(const c::Leaf &)> leaf;
        void operator()(const c::Slot &s) const { slot(s); }
        void operator()(const c::Leaf &l) const { leaf(l); }
    };
    Visitor visitor;
    visitor.slot = [&](const c::Slot &slot) {
        if (!slot.index)
        {
            need(!use.nodes[model->node + std::size_t(slot.node)]++, "Collision node belongs to 2 models");
            ids[slot.node] = std::uint32_t(order.size());
            order.push_back(slot.node);
            below.emplace_back();
        }
        for (unsigned a = 0; a < 3; ++a)
            if (slot.kind == c::Kind::empty)
                need(slot.packed_mins[a] > slot.packed_maxs[a], "Empty collision slot lacks inverted bounds");
            else if (slot.kind != c::Kind::unused)
                need(slot.packed_mins[a] <= slot.packed_maxs[a], "Inverted active collision bounds");
        if (slot.kind == c::Kind::group)
        {
            std::uint32_t words = 0;
            std::string error;
            need(c::read_group(tree, slot.child, entries, words, error), error);
            own_words(slot.child, words);
        }
    };
    visitor.leaf = [&](const c::Leaf &leaf) {
        std::string error;
        const auto gate = gate_mask(leaf.contents_mask);
        Part part;
        const auto include = [&](const c::Point &p) {
            for (unsigned a = 0; a < 3; ++a)
            {
                need(std::isfinite(p[a]), "Nonfinite collision position");
                part.box.lo[a] = std::min(part.box.lo[a], double(p[a]));
                part.box.hi[a] = std::max(part.box.hi[a], double(p[a]));
            }
        };
        if (!leaf.grouped)
            own_words(leaf.address, leaf.words);
        primitives.clear();
        std::span<const c::Primitive> faces;
        if (leaf.kind == c::Kind::hull)
        {
            need(c::read_hull(tree, leaf, hull, error), error);
            need(!hull.vertices.empty() && !hull.planes.empty() && !hull.faces.empty() && std::isfinite(hull.scale) &&
                     hull.scale > 0,
                 "Collision hull has no volume");
            for (const auto &p : hull.vertices)
                include(p);
            faces = hull.faces;
        }
        else if (c::is_batch(leaf.kind))
        {
            need(c::is_packed(leaf.kind) == tree.packed(), "Collision batch kind differs from the model vertex format");
            need(c::read_primitives(tree, leaf, [&](const c::Primitive &p) { primitives.push_back(p); }, error),
                 error);
            for (const auto &p : primitives)
                for (unsigned k = 0; k < (p.parallelogram ? 4u : 3u); ++k)
                    include(p.corners[k]);
            faces = primitives;
            facts.primitives += primitives.size();
        }
        for (const auto &face : faces)
        {
            const auto surface = c::surface_property(tree, face.surface_property);
            need(surface.has_value(), "Collision surface property exceeds the table");
            part.contents |= gate_mask(surface->contents_mask);
        }
        const auto extent = read(leaf, gate, faces);
        if (leaf.kind == c::Kind::static_prop)
        {
            need(c::read_static_prop(tree, leaf).reserved == 0, "Invalid static prop collision leaf");
            part.prop = true;
            part.box.lo = {extent.minimum.x, extent.minimum.y, extent.minimum.z};
            part.box.hi = {extent.maximum.x, extent.maximum.y, extent.maximum.z};
        }
        else // the engine tests no surface mask below the gate
            need(part.contents == gate, "Collision leaf contents differ from its gate: it needs a group or its own node");
        ++facts.leaves[std::size_t(leaf.kind)];
        auto &target = below[ids[leaf.slot.node]][leaf.slot.index];
        merge(target.box, part.box);
        target.contents |= part.contents;
        target.prop |= part.prop;
    };
    need(c::walk(tree, visitor, why, nullptr, &use.scratch), why);
    facts.nodes = order.size();

    // Children before parents. A shared node has 2 parents: one box spans children 0 and 1, the other 2 and 3.
    struct Result
    {
        std::array<Bounds, 2> halves; // stored slot boxes
        std::uint32_t gate{};
        bool prop{};
        std::uint8_t state{}, covered{}; // state: 0 new, 1 open, 2 done
    };
    std::vector<Result> results(order.size());
    std::vector<std::pair<std::uint32_t, unsigned>> stack{{0u, 0u}};
    const double step = double(tree.scale) * 65536.;
    // Shipped maps let leaf geometry pass its slot box by up to 1 grid step (packed brush models) and hulls by less;
    // all of them are within 2.
    constexpr double leaf_slack_steps = 2;
    Bounds all;
    while (!stack.empty())
    {
        const auto id = stack.back().first;
        const auto node = *c::read_node(tree, order[id]);
        auto &result = results[id];
        result.state = 1;
        if (stack.back().second < 4)
        {
            const auto &slot = node.slots[stack.back().second++];
            if (slot.kind == c::Kind::node)
            {
                const auto next = ids[slot.child];
                need(results[next].state != 1, "Collision node cycle");
                if (!results[next].state)
                    stack.push_back({next, 0u});
            }
            continue;
        }
        need(node.reserved == 0, "Collision node padding is not zero");
        result.gate = gate_mask(node.contents_mask);
        std::uint32_t combined = 0;
        bool active = false;
        for (const auto &slot : node.slots)
        {
            if (slot.kind == c::Kind::empty || slot.kind == c::Kind::unused)
                continue;
            active = true;
            const auto &below_slot = below[id][slot.index];
            auto contents = below_slot.contents;
            bool prop = below_slot.prop, enclosed = false;
            Bounds stored; // on the integer grid of the model
            for (unsigned a = 0; a < 3; ++a)
            {
                stored.lo[a] = slot.packed_mins[a];
                stored.hi[a] = slot.packed_maxs[a];
            }
            if (slot.kind == c::Kind::node)
            {
                // Node boxes nest exactly on the grid.
                auto &child = results[ids[slot.child]];
                for (unsigned half = 0; half < 2; ++half)
                    if (encloses(stored, child.halves[half]))
                    {
                        enclosed = true;
                        child.covered |= std::uint8_t(1u << half);
                    }
                contents = child.gate;
                prop = child.prop;
            }
            else
            {
                Bounds box;
                for (unsigned a = 0; a < 3; ++a)
                {
                    box.lo[a] = double(tree.origin[a]) + (stored.lo[a] - leaf_slack_steps) * step;
                    box.hi[a] = double(tree.origin[a]) + (stored.hi[a] + leaf_slack_steps) * step;
                }
                enclosed = encloses(box, below_slot.box);
                merge(all, below_slot.box);
            }
            need(enclosed, "Quantized collision bounds fail to enclose referenced primitive");
            combined |= contents;
            result.prop |= prop;
            merge(result.halves[slot.index / 2], stored);
        }
        need(active, "Empty collision node in nonempty map file");
        need(result.prop ? (combined & ~result.gate) == 0 : combined == result.gate,
             "Collision node contents does not equal descendant leaf union");
        result.state = 2;
        stack.pop_back();
    }
    for (std::size_t id = 1; id < results.size(); ++id)
        need(results[id].covered == 3, "Quantized collision bounds fail to enclose referenced primitive");
    facts.bounds = {{all.lo[0], all.lo[1], all.lo[2]}, {all.hi[0], all.hi[1], all.hi[2]}};
    return facts;
}
using InstanceBounds = std::map<std::pair<std::uint32_t, std::uint32_t>, Bounds>;
struct BrushLeafReceipt
{
    std::size_t dwords{}, node{};
    std::string sha256;
    std::set<std::uint32_t> properties;
};
using BrushReceipts = std::map<std::uint32_t, BrushLeafReceipt>;
static bool validate_collision_profile(const Container &image, IndependentCollisionInfo &output, std::string &error,
                                       const InstanceBounds *instances, const BrushReceipts *brushes = nullptr)
{
    error.clear();
    try
    {
        const auto &profile = rbsp47();
        // The engine loads versions 44 to 47 and does not check the map revision.
        need(image.version >= 44 && image.version <= profile.version && image.max_lump == profile.max_lump,
             "Unsupported independent collision container");
        const auto &model = image.lumps[rbsp47().models].bytes;
        const auto &properties = image.lumps[rbsp47().surface_properties].bytes;
        const auto &names = image.lumps[rbsp47().surface_names].bytes;
        const auto &masks = image.lumps[rbsp47().contents_masks].bytes;
        const auto &leaves = image.lumps[rbsp47().bvh_leaf_data].bytes;
        const auto lumps = collision_lumps(image);
        need(model.size() >= 64 && model.size() % 64 == 0 && lumps.vertices.size() % 12 == 0 &&
                 lumps.packed_vertices.size() % 6 == 0 && properties.size() % 8 == 0 && masks.size() % 4 == 0 &&
                 lumps.nodes.size() % 64 == 0 && leaves.size() % 4 == 0,
             "Invalid independent collision stream stride");
        const auto ns = properties.size() / 8, nm = masks.size() / 4;
        // Format bounds: 12-bit surface property index in leaf headers, u8 contents index in property rows.
        need(ns && ns <= 4096 && nm && nm <= 256 && !lumps.nodes.empty() && !leaves.empty(),
             "Independent collision streams exceed the 12-bit surface or u8 contents index");
        for (std::size_t s = 0; s < ns; ++s)
        {
            need(properties[s * 8 + 3] < nm, "Collision surface contents index exceeds table");
            auto n = u32(properties, s * 8 + 4);
            need(n < names.size() && (n == 0 || names[n - 1] == 0), "Invalid collision surface name boundary");
            View{names}.cstring(n, names.size() - n);
        }
        StaticPropDictionary props;
        const auto &game_lump = image.lumps[rbsp47().game_lump].bytes;
        std::string props_error;
        const bool props_read = validate_static_prop_dictionary(game_lump, props, props_error,
                                                                StaticPropFormatPolicy::source_render_subdivisions);
        need(props_read || !instances, props_error);
        IndependentCollisionInfo info;
        CollisionTreeUse use(lumps);
        for (std::size_t m = 0; m < model.size() / 64; ++m)
        {
            // Trigger placeholders and models without collision have no tree.
            if (m && !collision::read_model(lumps.models, m)->has_collision())
                continue;
            collision::Tree tree;
            need(collision::model_tree(lumps, m, tree, error), error);
            const auto base = collision::read_model(lumps.models, m)->leaf, root = collision::read_model(lumps.models, m)->node;
            const auto leaf = [&](const collision::Leaf &found, std::uint32_t gate,
                                  std::span<const collision::Primitive> faces) -> CompileBounds {
                const auto inf = std::numeric_limits<double>::infinity();
                const CompileBounds none{{inf, inf, inf}, {-inf, -inf, -inf}};
                if (found.kind == collision::Kind::static_prop)
                {
                    const auto ordinal = collision::read_static_prop(tree, found).prop;
                    need(props_read, props_error);
                    need(ordinal < props.instances.size() && props.instances[ordinal].solid != 0,
                         "World instance leaf has no solid serialized prop");
                    ++info.instance_leaves;
                    if (!instances)
                        return none;
                    const auto receipt = instances->find({ordinal, gate});
                    need(receipt != instances->end(), "World instance lacks source-linked bounds/contents receipt");
                    const auto &b = receipt->second;
                    return {{b.lo[0], b.lo[1], b.lo[2]}, {b.hi[0], b.hi[1], b.hi[2]}};
                }
                std::set<std::uint32_t> used_properties;
                for (const auto &face : faces)
                {
                    const auto &p = face.corners;
                    std::array<double, 3> u, v;
                    for (unsigned a = 0; a < 3; ++a)
                    {
                        for (unsigned k = 0; k < 3; ++k)
                            need(std::abs(p[k][a]) <= ai_navigation_profile().extent,
                                 "Independent collision position exceeds the world extent");
                        u[a] = double(p[1][a]) - p[0][a];
                        v[a] = double(p[2][a]) - p[0][a];
                    }
                    const auto &i = face.vertices;
                    need(i[0] != i[1] && i[0] != i[2] && i[1] != i[2], "Repeated independent triangle vertex");
                    if (found.kind == collision::Kind::hull)
                    {
                        const auto x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2],
                                   z = u[0] * v[1] - u[1] * v[0];
                        need(x * x + y * y + z * z > 0, "Degenerate native convex face");
                        used_properties.insert(face.surface_property);
                    }
                    else
                        info.triangles += face.parallelogram ? 2 : 1;
                }
                if (found.kind != collision::Kind::hull)
                    return none;
                ++info.convex_leaves;
                if (!brushes)
                    return none;
                // A packet names the source piece of every hull it wrote.
                const auto address = std::size_t(base) + found.address;
                const auto piece = brushes->find(std::uint32_t(address));
                need(piece != brushes->end(), "Native convex lacks source piece receipt");
                const auto &receipt = piece->second;
                need(receipt.node == std::size_t(root) + found.slot.node && receipt.dwords == found.words,
                     "Convex leaf ownership/extent differs");
                need(sha256_hex(std::span<const std::uint8_t>(leaves).subspan(address * 4, receipt.dwords * 4)) ==
                         receipt.sha256,
                     "Relocated convex leaf hash differs");
                need(used_properties == receipt.properties, "Convex source material property coverage differs");
                return none;
            };
            const auto facts = check_collision_tree(lumps, m, use, leaf);
            info.nodes += facts.nodes;
            info.leaves += facts.leaf_count();
            Bounds stored, actual;
            for (unsigned a = 0; a < 3; ++a)
            {
                stored.lo[a] = f32(model, m * 64 + a * 4);
                stored.hi[a] = f32(model, m * 64 + 12 + a * 4);
            }
            const auto &b = facts.bounds;
            actual.lo = {b.minimum.x, b.minimum.y, b.minimum.z};
            actual.hi = {b.maximum.x, b.maximum.y, b.maximum.z};
            // Stored brush model bounds are looser: shipped ones miss their packed geometry by several grid steps.
            need(m || encloses(stored, actual), "World model bounds omit physical geometry");
        }
        need(use.complete(), "Unreachable independent collision data");
        output = info;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

// Unlike the packet validator, converted maps can contain inline model trees
// after model zero. Follow only the static world's reachable children. Use the
// stored triangle winding, including the final quantized convex batch fans.
bool collect_world_navigation_geometry(const Container &image, CompileResult &output,
                                       std::vector<NavExclusion> &obstacles, std::string &error)
{
    try
    {
        const auto &model = image.lumps[rbsp47().models].bytes;
        const auto lumps = collision_lumps(image);
        need(image.version >= 44 && image.version <= 47 && model.size() >= 64 && model.size() % 64 == 0 &&
                 lumps.vertices.size() % 12 == 0 && lumps.packed_vertices.size() % 6 == 0 &&
                 lumps.contents_masks.size() % 4 == 0 && lumps.nodes.size() % 64 == 0 && lumps.leaves.size() % 4 == 0,
             "Invalid S3 navigation collision streams");
        collision::Tree tree;
        std::string why;
        need(collision::model_tree(lumps, 0, tree, why), why);
        need(!tree.empty(), "S3 world model has no collision tree");
        CompileResult scene;
        std::size_t skipped = 0, instances = 0;
        auto emit = [&](Vec3 a, Vec3 b, Vec3 c) {
            if (length(cross(b - a, c - a)) <= 1e-8)
            {
                ++skipped;
                return;
            }
            auto &tri = scene.world_triangles.emplace_back();
            tri.vertices[0].position = a;
            tri.vertices[1].position = b;
            tri.vertices[2].position = c;
        };
        const auto position = [](const collision::Point &p) {
            for (const auto v : p)
                need(std::isfinite(v), "Invalid S3 navigation position");
            return Vec3{p[0], p[1], p[2]};
        };
        collision::Hull hull;
        const double floor_normal = spawn_markers::profile().check.min_floor_normal;
        const auto visit = [&](const collision::Leaf &leaf) {
            const auto gate = collision::contents_mask(tree, leaf.contents_mask);
            need(gate.has_value(), "S3 navigation contents index exceeds the mask table");
            const auto mask = *gate;
            const bool prop = leaf.kind == collision::Kind::static_prop, solid_surface = navigation_surface(mask);
            const bool blocker = prop || (!solid_surface && (mask & 0x220000u));
            // Solid, window and grate. Avoid walkable clip-only, water and trigger volumes.
            if (blocker ? !(mask & 0x22400bu) : !solid_surface)
                return;
            auto lo = position(leaf.slot.mins), hi = position(leaf.slot.maxs);
            if (prop || (blocker && !leaf.grouped && !navigation_climbs(mask)))
            {
                if (lo.x < hi.x && lo.y < hi.y && lo.z < hi.z)
                {
                    obstacles.push_back({{lo, hi}, (mask & 0x2400bu) ? 31u : 24u});
                    instances += prop;
                }
                return;
            }
            if (blocker) // the slot box of a group also spans its other entries
                std::swap(lo, hi);
            // Batches follow the native winding of their contents; hull faces already point outward.
            const bool reverse = leaf.kind != collision::Kind::hull && navigation_reverse_winding(mask);
            const bool climbs = blocker && navigation_climbs(mask);
            const auto first_triangle = scene.world_triangles.size();
            bool slope = false;
            const auto face = [&](const collision::Primitive &p) {
                const auto a = position(p.corners[0]), b = position(p.corners[1]), c = position(p.corners[2]);
                const auto d = p.parallelogram ? position(p.corners[3]) : c;
                if (blocker)
                {
                    for (const auto &v : {a, b, c, d})
                    {
                        lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                        hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
                    }
                    if (!climbs)
                        return;
                    slope |= navigation_slope(a, b, d, floor_normal);
                }
                const auto add = [&](Vec3 x, Vec3 y, Vec3 z) { reverse ? emit(x, z, y) : emit(x, y, z); };
                add(a, b, d);
                if (p.parallelogram)
                    add(a, d, c);
            };
            if (leaf.kind == collision::Kind::hull)
            {
                need(collision::read_hull(tree, leaf, hull, why), why);
                for (const auto &p : hull.faces)
                    face(p);
            }
            else
                need(collision::read_primitives(tree, leaf, face, why), why);
            if (slope)
                return; // ground NPCs climb, not a blocked box
            scene.world_triangles.resize(climbs ? first_triangle : scene.world_triangles.size());
            if (blocker && lo.x < hi.x && lo.y < hi.y && lo.z < hi.z)
                obstacles.push_back({{lo, hi}, (mask & 0x2400bu) ? 31u : 24u});
        };
        need(collision::walk(tree, visit, why), why);
        need(!scene.world_triangles.empty(), "No walkable candidate geometry in converted world collision");
        if (skipped)
            scene.diagnostics.push_back({CompileDiagnostic::Severity::Warning, 0,
                                         "Skipped degenerate collision triangles: " + std::to_string(skipped)});
        if (instances)
            scene.diagnostics.push_back(
                {CompileDiagnostic::Severity::Warning, 0,
                 "Static props represented by conservative navigation bounds: " + std::to_string(instances)});
        scene.success = true;
        output = std::move(scene);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_independent_world_collision(const Container &image, IndependentCollisionInfo &output, std::string &error)
{
    return validate_collision_profile(image, output, error, nullptr);
}
bool apply_world_collision_packet(const Container &base, std::span<const std::uint8_t> packet, std::string_view source,
                                  Container &output, IndependentCollisionInfo &info, std::string &error)
{
    error.clear();
    try
    {
        need(hash(source) && packet.size() >= 12, "Invalid collision packet source identity or byte budget");
        need(std::equal(packet.begin(), packet.begin() + 8, reinterpret_cast<const std::uint8_t *>("RSCWBP1\0")),
             "Invalid collision packet magic");
        View view{packet};
        auto metadata_size = view.u32(8);
        need(metadata_size && metadata_size <= packet.size() - 12,
             "Invalid collision packet metadata extent");
        rapidjson::Document doc;
        doc.Parse(reinterpret_cast<const char *>(packet.data() + 12), metadata_size);
        need(!doc.HasParseError() && doc.IsObject(), "Malformed collision packet metadata");
        const auto profile = text(field(doc, "profile"));
        const bool batched = profile == "s3-bsp47-independent-batched-convex-instances-experimental-v1";
        const bool with_brushes = batched || profile == "s3-bsp47-independent-type4-convex-instances-experimental-v1";
        const bool with_instances = profile == "s3-bsp47-independent-type4-instances-experimental-v1" ||
                                    (with_brushes && doc.HasMember("instance_receipts"));
        need(text(field(doc, "schema")) == "resource-s3-world-collision-packet-v1" &&
                 (with_brushes || with_instances || profile == "s3-bsp47-independent-type4-experimental-v1") &&
                 text(field(doc, "source_sha256")) == source,
             "Collision packet contract or source identity differs");
        need(field(doc, "analysis_only").IsBool() && field(doc, "analysis_only").GetBool() &&
                 field(doc, "engine_ready").IsBool() && !field(doc, "engine_ready").GetBool(),
             "Collision packet cannot grant engine readiness");
        const auto &pin = field(doc, "base");
        need(text(field(pin, "positions_sha256")) == sha256_hex(base.lumps[rbsp47().vertices].bytes) &&
                 text(field(pin, "properties_sha256")) == sha256_hex(base.lumps[rbsp47().surface_properties].bytes) &&
                 text(field(pin, "names_sha256")) == sha256_hex(base.lumps[rbsp47().surface_names].bytes),
             "Collision packet belongs to different render/template data");
        need(integer(field(pin, "position_count"), u32_max) == base.lumps[rbsp47().vertices].bytes.size() / 12 &&
                 integer(field(pin, "property_count"), 4096) ==
                     base.lumps[rbsp47().surface_properties].bytes.size() / 8,
             "Collision packet base cardinality differs");
        auto payload = packet.subspan(12 + metadata_size);
        const auto &sections = field(doc, "sections");
        const auto &owned = rbsp47().sections;
        need(sections.IsArray() && sections.Size() == owned.size(),
             "Collision packet must own exactly the profile-owned sections");
        std::set<std::string> used;
        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        Container next = base;
        for (const auto &row : sections.GetArray())
        {
            auto id = text(field(row, "id"));
            need(owned.contains(id) && used.insert(id).second, "Unknown or repeated collision packet section");
            auto offset = integer(field(row, "offset"), payload.size()),
                 size = integer(field(row, "bytes"), payload.size());
            need(size && size <= payload.size() - offset, "Collision section exceeds payload");
            auto data = payload.subspan(offset, size);
            need(text(field(row, "sha256")) == sha256_hex(data), "Collision section hash differs");
            ranges.emplace_back(offset, offset + size);
            auto [lump, append] = owned.at(id);
            if (!append)
                next.lumps[lump].bytes.clear();
            next.lumps[lump].bytes.insert(next.lumps[lump].bytes.end(), data.begin(), data.end());
        }
        std::sort(ranges.begin(), ranges.end());
        std::size_t end = 0;
        for (auto range : ranges)
        {
            need(range.first == end, "Collision payload sections overlap or leave gaps");
            end = range.second;
        }
        need(end == payload.size(), "Unowned trailing collision payload");
        const auto &patch = field(doc, "model_patch");
        auto &model = next.lumps[rbsp47().models].bytes;
        need(model.size() >= 64, "Collision packet requires a world model");
        auto collision_base = integer(field(patch, "collision_float_base"), u32_max);
        need(collision_base == base.lumps[rbsp47().vertices].bytes.size() / 12 + 1,
             "Independent collision base must follow an appended sentinel");
        put(model, 32, std::uint32_t(integer(field(patch, "bvh_root"), 0)));
        put(model, 36, 0);
        put(model, 44, 0);
        put(model, 40, std::uint32_t(collision_base));
        const auto &origin = field(patch, "origin");
        need(origin.IsArray() && origin.Size() == 3, "Invalid collision origin");
        for (unsigned a = 0; a < 3; ++a)
            put(model, 48 + a * 4, std::bit_cast<std::uint32_t>(float(number(origin[a]))));
        put(model, 60, std::bit_cast<std::uint32_t>(float(number(field(patch, "scale")))));
        const auto &bounds = field(doc, "world_bounds");
        const auto &lo = field(bounds, "minimum");
        const auto &hi = field(bounds, "maximum");
        need(lo.IsArray() && hi.IsArray() && lo.Size() == 3 && hi.Size() == 3, "Invalid collision world bounds");
        for (unsigned a = 0; a < 3; ++a)
        {
            auto lower = std::min(f32(model, a * 4), number(lo[a])),
                 upper = std::max(f32(model, 12 + a * 4), number(hi[a]));
            put(model, a * 4, std::bit_cast<std::uint32_t>(float(lower)));
            put(model, 12 + a * 4, std::bit_cast<std::uint32_t>(float(upper)));
        }
        std::size_t expected_triangles = 0;
        if (batched)
        {
            need(text(field(doc, "triangle_leaf_packing")) == "spatial-batches16-v1",
                 "Unknown native triangle batching policy");
            const auto &rows = field(doc, "binding_receipts");
            need(rows.IsArray(), "Invalid source triangle shape receipt");
            for (const auto &row : rows.GetArray())
            {
                need(integer(field(row, "kind"), 2) == 2, "Unexpected physical shape receipt kind");
                auto vertices = integer(field(row, "float_vertex_count"), u32_max),
                     batches = integer(field(row, "leaf_batch_count"), u32_max);
                need(vertices && vertices % 3 == 0 && batches && batches <= (vertices / 3) &&
                         vertices / 3 <= batches * 16 &&
                         integer(field(row, "leaf_dword_count"), u32_max) == vertices / 3 + batches,
                     "Native triangle batch receipt extent mismatch");
                expected_triangles += vertices / 3;
            }
        }
        InstanceBounds instance_bounds;
        if (with_instances)
        {
            const auto canonical_sprp = sha256_hex(base.lumps[rbsp47().game_lump].bytes);
            need(text(field(pin, "canonical_sprp_sha256")) == canonical_sprp,
                 "World instance packet belongs to different canonical sprp bytes");
            const auto &proof = field(doc, "instance_binding_provenance");
            need(text(field(proof, "canonical_payload_sha256")) == canonical_sprp &&
                     hash(text(field(proof, "serialization_sha256"))) &&
                     hash(text(field(proof, "model_bindings_sha256"))),
                 "World instance provenance pins are invalid");
            StaticPropDictionary props;
            std::string why;
            if (!validate_static_prop_dictionary(base.lumps[rbsp47().game_lump].bytes, props, why,
                                                 StaticPropFormatPolicy::source_render_subdivisions))
                throw Error(why);
            const auto &rows = field(doc, "instance_receipts");
            need(rows.IsArray(), "Invalid world instance receipt");
            need(rows.Empty() || !props.instances.empty(), "World instance packet requires serialized props");
            for (const auto &row : rows.GetArray())
            {
                auto ordinal = std::uint32_t(integer(field(row, "target_ordinal"), props.instances.size() - 1));
                const auto &prop = props.instances[ordinal];
                need(prop.solid != 0 && integer(field(row, "solid"), 255) == prop.solid &&
                         integer(field(row, "flags"), 255) == prop.flags &&
                         text(field(row, "target_model")) == prop.model && hash(text(field(row, "provider_sha256"))),
                     "World instance identity, solidity, flags or provider differs");
                const auto &position = field(row, "origin");
                const auto &angles = field(row, "angles");
                need(position.IsArray() && angles.IsArray() && position.Size() == 3 && angles.Size() == 3,
                     "Invalid world instance transform");
                std::array<double, 3> p = {prop.origin.x, prop.origin.y, prop.origin.z},
                                      a = {prop.angles.x, prop.angles.y, prop.angles.z};
                for (unsigned k = 0; k < 3; ++k)
                    need(float(number(position[k])) == float(p[k]) && float(number(angles[k])) == float(a[k]),
                         "World instance float transform differs from serialized bytes");
                need(float(number(field(row, "scale"))) == float(prop.scale), "World instance scale differs");
                const auto &bounds = field(row, "bounds");
                need(bounds.IsArray() && bounds.Size() == 3, "Invalid world instance bounds");
                Bounds b;
                for (unsigned k = 0; k < 3; ++k)
                {
                    need(bounds[k].IsArray() && bounds[k].Size() == 2, "Invalid world instance bound pair");
                    b.lo[k] = number(bounds[k][0]);
                    b.hi[k] = number(bounds[k][1]);
                    need(b.lo[k] <= b.hi[k] && std::abs(b.lo[k]) <= ai_navigation_profile().extent &&
                             std::abs(b.hi[k]) <= ai_navigation_profile().extent,
                         "World instance bounds exceed coordinate budget");
                }
                auto mask = std::uint32_t(integer(field(row, "contents_mask"), 0xffffffffu));
                need(instance_bounds.emplace(std::pair{ordinal, mask}, b).second,
                     "Duplicate world instance bounds receipt");
            }
        }
        BrushReceipts brush_receipts;
        if (with_brushes)
        {
            need(hash(text(field(doc, "brush_component_sha256"))), "Invalid native brush source artifact pin");
            const auto &rows = field(doc, "brush_receipts");
            need(rows.IsArray() && rows.Size() > 0,
                 "Invalid native convex piece receipt budget");
            for (const auto &row : rows.GetArray())
            {
                need(integer(field(row, "node_count"), 1) == 1, "Convex receipt must own one guard node");
                const auto address = std::uint32_t(integer(field(row, "leaf_dword_first"), u32_max));
                BrushLeafReceipt item;
                item.dwords = integer(field(row, "leaf_dword_count"), u32_max);
                item.node = integer(field(row, "node_first"), u32_max);
                item.sha256 = text(field(row, "native_leaf_sha256"));
                need(hash(item.sha256), "Invalid relocated convex byte hash");
                const auto &indices = field(row, "property_indices");
                need(indices.IsArray() && indices.Size() > 0 && indices.Size() <= 255,
                     "Invalid native convex material indices");
                for (const auto &entry : indices.GetArray())
                    need(item.properties.insert(std::uint32_t(integer(entry, 4095))).second,
                         "Duplicate native convex material index");
                need(brush_receipts.emplace(address, std::move(item)).second, "Duplicate native convex leaf receipt");
            }
        }
        IndependentCollisionInfo verified;
        std::string why;
        if (!validate_collision_profile(next, verified, why, with_instances ? &instance_bounds : nullptr,
                                        with_brushes ? &brush_receipts : nullptr))
            throw Error(why);
        need(!with_instances || verified.instance_leaves == instance_bounds.size(),
             "Unreferenced world instance receipt");
        need(!with_brushes || verified.convex_leaves == brush_receipts.size(),
             "Unreferenced native convex piece receipt");
        need(!batched || verified.triangles == expected_triangles,
             "Batched physical triangle coverage differs from source receipts");
        output = std::move(next);
        info = verified;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
int run_world_collision_packet_cli(const std::vector<std::string> &args)
{
    const bool prepare = !args.empty() && args[0] == "map-collision-binding-base";
    need(
        (prepare && (args.size() == 4 || (args.size() == 6 && args[4] == "--static-props"))) ||
            (!prepare && args.size() == 7 && args[4] == "--source-sha256" && args[6] == "--analysis-only"),
        "Use map-collision-binding-base BASE.bsp NAMES.json NEW.bsp or map-apply-world-collision BASE.bsp PACKET "
        "NEW.bsp --source-sha256 HEX --analysis-only");
    need(fs::file_size(path_utf8(args[1])) <= 0x7fffffffu, "Source-analysis target base exceeds signed BSP extent");
    auto base_storage = file_view(path_utf8(args[1]));
    auto base_bytes = base_storage->span();
    Container base, next;
    std::string why;
    if (!parse_container(base_bytes, base, why, ContainerProfilePolicy::source_analysis))
        throw Error(why);
    IndependentCollisionInfo info;
    std::vector<std::uint32_t> offsets;
    if (prepare)
    {
        auto file = path_utf8(args[2]);
        auto raw = read_file(file);
        rapidjson::Document names;
        names.Parse(reinterpret_cast<const char *>(raw.data()), raw.size());
        need(!names.HasParseError() && names.IsArray() && names.Size() > 0,
             "Expected bounded physical material name array");
        next = base;
        auto &bytes = next.lumps[rbsp47().surface_names].bytes;
        for (const auto &item : names.GetArray())
        {
            auto name = text(item);
            need(!name.empty() && std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; }),
                 "Invalid physical material name");
            need(bytes.size() < 0x7fffffffu, "World material name budget exceeded");
            offsets.push_back(std::uint32_t(bytes.size()));
            bytes.insert(bytes.end(), name.begin(), name.end());
            bytes.push_back(0);
        }
    }
    if (prepare)
    {
        if (args.size() == 6)
        {
            auto path = path_utf8(args[5]);
            need(fs::file_size(path) <= static_prop_byte_limit, "Static prop payload exceeds native budget");
            auto raw = read_file(path);
            StaticPropDictionary props;
            if (!validate_static_prop_dictionary(raw, props, why, StaticPropFormatPolicy::source_render_subdivisions))
                throw Error(why);
            next.lumps[0x23].bytes = std::move(raw);
        }
    }
    else
    {
        auto file = path_utf8(args[2]);
        auto storage = file_view(file);
        auto raw = storage->span();
        if (!apply_world_collision_packet(base, raw, args[5], next, info, why))
            throw Error(why);
    }
    Bytes encoded;
    if (!encode_container(next, encoded, why, ContainerProfilePolicy::source_analysis))
        throw Error(why);
    auto output = path_utf8(args[3]);
    auto handle = CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    need(handle != INVALID_HANDLE_VALUE, "Cannot exclusively create fresh analysis BSP");
    struct Close
    {
        HANDLE h;
        ~Close() { CloseHandle(h); }
    } close{handle};
    for (std::size_t p = 0; p < encoded.size();)
    {
        auto count = DWORD(std::min<std::size_t>(1024 * 1024, encoded.size() - p));
        DWORD written{};
        need(WriteFile(handle, encoded.data() + p, count, &written, nullptr) && written == count,
             "Analysis BSP write failed; incomplete owned file retained");
        p += written;
    }
    need(FlushFileBuffers(handle), "Cannot flush analysis BSP");
    std::cout
        << "{\"schema\":\"resource-world-collision-analysis-v1\",\"analysis_only\":true,\"engine_ready\":false,"
           "\"output\":"
        << json_string(path_text(output)) << ",\"triangles\":" << info.triangles << ",\"nodes\":" << info.nodes
        << ",\"instance_leaves\":" << info.instance_leaves << ",\"convex_leaves\":" << info.convex_leaves
        << ",\"sha256\":" << json_string(sha256_hex(encoded)) << ",\"target_material_name_offsets\":[";
    for (std::size_t n = 0; n < offsets.size(); ++n)
    {
        if (n)
            std::cout << ',';
        std::cout << offsets[n];
    }
    std::cout << "]}\n";
    return 0;
}
}
