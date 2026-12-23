#pragma once
// Brush model collision as entity text: 1 model tree of an S3 rBSP copied, unchanged in shape, into the collision
// block the "*coll0".."*collN" keys carry. The engine gives that block to the entity's model whatever its class is, so
// a brush entity keeps its real triangles, hulls, contents and surface properties on another map.
// Nodes, leaf words and vertices are copied as stored. Only table indices change: the block holds just the contents
// masks, surface properties and surface names its leaves use. Layout as in stock trigger blocks: header and tree 48
// bytes, surface properties, contents masks, names, vertices, leaf words, then nodes on a 64-byte boundary.
#include "foundation/map_bsp_collision_read.hpp"
#include <cmath>
#include <map>
#include <type_traits>
namespace rsr::map::bsp::collision
{
struct Surface
{
    Point mins{}, maxs{};
    std::array<double, 3> centroid{}; // area weighted, so it turns with the shape (a bounds centre does not)
    double area{};
    std::size_t triangles{};
};
// Measures the triangles of a tree (static prop leaves have none of their own).
inline bool measure(const Tree &tree, Surface &out, std::string &error)
{
    Surface s;
    if (!read_triangles(
            tree,
            [&](const Triangle &t) {
                std::array<double, 3> u{}, v{};
                for (unsigned k = 0; k < 3; ++k)
                {
                    u[k] = double(t.points[1][k]) - t.points[0][k], v[k] = double(t.points[2][k]) - t.points[0][k];
                    for (const auto &p : t.points)
                    {
                        s.mins[k] = s.triangles || &p != &t.points[0] ? (std::min)(s.mins[k], p[k]) : p[k];
                        s.maxs[k] = s.triangles || &p != &t.points[0] ? (std::max)(s.maxs[k], p[k]) : p[k];
                    }
                }
                const double a = std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                                            u[0] * v[1] - u[1] * v[0]) / 2;
                for (unsigned k = 0; k < 3; ++k)
                    s.centroid[k] += a * (double(t.points[0][k]) + t.points[1][k] + t.points[2][k]) / 3;
                s.area += a;
                ++s.triangles;
            },
            error))
        return false;
    if (!s.triangles || !(s.area > 0) || !std::isfinite(s.area))
    {
        error = "The collision has no surface";
        return false;
    }
    for (auto &c : s.centroid)
        c /= s.area;
    out = s;
    return true;
}

// The collision block of 1 tree. False with the reason when the tree cannot live outside its map.
inline bool make_block(const Tree &tree, std::vector<std::uint8_t> &out, std::string &error)
{
    using Data = std::vector<std::uint8_t>;
    const auto put = [](Data &b, std::size_t p, std::uint32_t n) {
        for (unsigned i = 0; i < 4; ++i)
            b[p + i] = std::uint8_t(n >> (i * 8));
    };
    std::vector<std::uint8_t> used_masks, node_masks;             // new index -> source index; node -> source mask
    std::vector<std::uint32_t> used_properties;                   // new index -> source index
    std::map<std::uint32_t, std::uint32_t> mask_of, property_of;  // source index -> new index
    const auto mask = [&](std::uint8_t source) {
        const auto [it, fresh] = mask_of.try_emplace(source, std::uint32_t(used_masks.size()));
        if (fresh)
            used_masks.push_back(source);
        return std::uint8_t(it->second);
    };
    const auto property = [&](std::uint32_t source) {
        const auto [it, fresh] = property_of.try_emplace(source, std::uint32_t(used_properties.size()));
        if (fresh)
            used_properties.push_back(source);
        return it->second;
    };
    std::vector<std::pair<std::size_t, std::uint32_t>> node_words, leaf_edits; // byte offset, new word
    std::size_t nodes = 0, words = 0, props = 0;
    std::uint32_t floats = 0, packed = 0; // vertices used of each kind
    std::string why;
    std::vector<GroupEntry> entries;
    const auto header = [&](std::size_t word) {
        const auto h = detail::u32(tree.leaves, word * 4);
        leaf_edits.emplace_back(word * 4, (h & ~0xfffu) | property(h & 0xfffu));
        return ((h >> 12) & 15u) + 2u; // words of the batch
    };
    struct Visitor
    {
        decltype(node_words) &node_edits, &leaf_edits;
        std::size_t &nodes, &words, &props;
        std::uint32_t &floats, &packed;
        std::string &why;
        std::vector<GroupEntry> &entries;
        const Tree &tree;
        decltype(mask) &gate;
        decltype(header) &batch_header;
        void operator()(const Slot &slot)
        {
            nodes = (std::max)(nodes, std::size_t(slot.node) + 1);
            if (slot.index == 0)
            {
                const std::size_t at = std::size_t(slot.node) * node_bytes + 0x30;
                node_edits.emplace_back(at, (detail::u32(tree.nodes, at) & ~0xffu) | gate(slot.contents_mask));
            }
            std::uint32_t extent = 0;
            if (slot.kind != Kind::group || !read_group(tree, slot.child, entries, extent, why))
                return;
            words = (std::max)(words, std::size_t(slot.child) + extent);
            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const std::size_t at = (std::size_t(slot.child) + 1 + i) * 4;
                leaf_edits.emplace_back(at,
                                        (detail::u32(tree.leaves, at) & ~0xffu) | gate(entries[i].contents_mask));
            }
        }
        void operator()(const Leaf &leaf)
        {
            words = (std::max)(words, std::size_t(leaf.address) + leaf.words);
            if (leaf.kind == Kind::static_prop)
            {
                ++props;
                return;
            }
            if (leaf.kind == Kind::hull)
            {
                const std::size_t begin = std::size_t(leaf.address) * 4;
                std::size_t word = (begin + 20 + std::size_t(tree.leaves[begin]) * 6 +
                                    std::size_t(tree.leaves[begin + 1]) * 3 + 3) / 4;
                for (unsigned n = unsigned(tree.leaves[begin + 2]) + tree.leaves[begin + 3]; n; --n)
                    word += batch_header(word);
                return;
            }
            batch_header(leaf.address);
            auto &count = is_packed(leaf.kind) ? packed : floats;
            std::string fault;
            if (!read_primitives(
                    tree, leaf,
                    [&](const Primitive &p) {
                        for (const auto v : p.vertices)
                            count = (std::max)(count, v + 1);
                    },
                    fault) &&
                why.empty())
                why = fault;
        }
    } visitor{node_words, leaf_edits, nodes, words, props, floats, packed, why, entries, tree, mask, header};
    if (!walk(tree, visitor, error))
        return false;
    if (why.empty() && props)
        why = std::to_string(props) + " of its collision leaves are static props of the source map, which entity "
                                      "collision cannot name";
    if (why.empty() && floats && packed)
        why = "Its collision mixes float and packed vertices, which 1 entity collision tree cannot address";
    for (std::size_t i = 0; why.empty() && i < used_properties.size(); ++i)
    {
        const auto row = surface_property(tree, used_properties[i]);
        if (!row)
            why = "Collision surface property is outside the table";
        else
            mask(row->contents_mask);
    }
    for (const auto m : used_masks)
        if (why.empty() && !contents_mask(tree, m))
            why = "Collision contents mask is outside the table";
    if (!why.empty())
    {
        error = why;
        return false;
    }
    Data names, block(block_header_bytes + block_tree_bytes);
    std::map<std::string, std::uint32_t, std::less<>> name_at;
    const std::size_t properties_at = block.size(),
                      masks_at = properties_at + used_properties.size() * surface_property_bytes,
                      names_at = masks_at + used_masks.size() * contents_mask_bytes;
    block.resize(names_at);
    for (std::size_t i = 0; i < used_properties.size(); ++i)
    {
        const auto row = *surface_property(tree, used_properties[i]);
        const auto [it, fresh] =
            name_at.try_emplace(std::string(surface_name(tree, row)), std::uint32_t(names.size()));
        if (fresh)
        {
            names.insert(names.end(), it->first.begin(), it->first.end());
            names.push_back(0);
        }
        const std::size_t at = properties_at + i * surface_property_bytes;
        put(block, at, std::uint32_t(row.flags) | std::uint32_t(row.id) << 16 |
                           std::uint32_t(mask(row.contents_mask)) << 24);
        put(block, at + 4, it->second);
    }
    for (std::size_t i = 0; i < used_masks.size(); ++i)
        put(block, masks_at + i * contents_mask_bytes, *contents_mask(tree, used_masks[i]));
    block.insert(block.end(), names.begin(), names.end());
    const auto align = [&](std::size_t to) { block.resize((block.size() + to - 1) / to * to); };
    align(4);
    const std::size_t vertices_at = block.size();
    const Bytes vertices = packed ? tree.packed_vertices.first(packed * packed_vertex_bytes)
                                  : tree.vertices.first(floats * float_vertex_bytes);
    block.insert(block.end(), vertices.begin(), vertices.end());
    align(4);
    const std::size_t leaves_at = block.size();
    const Bytes leaves = tree.leaves.first(words * leaf_word_bytes);
    block.insert(block.end(), leaves.begin(), leaves.end());
    for (const auto &[at, value] : leaf_edits)
        put(block, leaves_at + at, value);
    align(node_bytes);
    const std::size_t nodes_at = block.size();
    const Bytes rows = tree.nodes.first(nodes * node_bytes);
    block.insert(block.end(), rows.begin(), rows.end());
    for (const auto &[at, value] : node_words)
        put(block, nodes_at + at, value);
    put(block, 0, std::uint32_t(masks_at));
    put(block, 4, std::uint32_t(properties_at));
    put(block, 8, std::uint32_t(names_at));
    put(block, 12, 1u);
    put(block, 16, tree.flags);
    put(block, 20, std::uint32_t(nodes_at));
    put(block, 24, std::uint32_t(vertices_at));
    put(block, 28, std::uint32_t(leaves_at));
    for (unsigned k = 0; k < 3; ++k)
        put(block, 32 + k * 4, std::bit_cast<std::uint32_t>(tree.origin[k]));
    put(block, 44, std::bit_cast<std::uint32_t>(tree.scale));
    out = std::move(block);
    return true;
}

// Full check of an entity collision block: 1 tree, every reference inside the data, no static prop leaf, every table
// index inside its table, a surface with volume bounds. `surface` receives its measure.
inline bool check_block(Bytes block, Surface &surface, std::string &error)
{
    std::vector<Tree> trees;
    if (!block_trees(block, trees, error))
        return false;
    if (trees.size() != 1)
    {
        error = "Entity collision needs exactly 1 tree";
        return false;
    }
    const Tree &tree = trees.front();
    if (detail::u32(block, 20) % node_bytes || detail::u32(block, 28) % leaf_word_bytes)
    {
        error = "Entity collision data is not aligned";
        return false;
    }
    std::string why;
    const auto gate = [&](std::size_t index) {
        if (why.empty() && !contents_mask(tree, index))
            why = "Entity collision names a contents mask outside its block";
    };
    if (!walk(
            tree,
            [&](const auto &part) {
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(part)>, Slot>)
                    gate(part.contents_mask);
            },
            error))
        return false;
    Summary summary;
    if (!read_triangles(
            tree,
            [&](const Triangle &t) {
                gate(t.contents_mask);
                const auto row = surface_property(tree, t.surface_property);
                if (row)
                    gate(row->contents_mask);
                else if (why.empty())
                    why = "Entity collision names a surface property outside its block";
            },
            error, &summary))
        return false;
    if (summary.slots[std::size_t(Kind::static_prop)] || summary.grouped[std::size_t(Kind::static_prop)])
        why = "Entity collision names static props of another map";
    if (!why.empty())
    {
        error = why;
        return false;
    }
    if (!measure(tree, surface, error))
        return false;
    for (unsigned k = 0; k < 3; ++k)
        if (!std::isfinite(surface.mins[k]) || !std::isfinite(surface.maxs[k]) ||
            !(surface.mins[k] < surface.maxs[k]))
        {
            error = "Entity collision is flat or not finite";
            return false;
        }
    return true;
}

// Standard base64 with padding, the text decode_base64 reads.
inline std::string encode_base64(Bytes bytes)
{
    constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3)
    {
        const std::size_t left = bytes.size() - i;
        const auto n = std::uint32_t(bytes[i]) << 16 | (left > 1 ? std::uint32_t(bytes[i + 1]) << 8 : 0u) |
                       (left > 2 ? std::uint32_t(bytes[i + 2]) : 0u);
        out += digits[n >> 18];
        out += digits[(n >> 12) & 63];
        out += left > 1 ? digits[(n >> 6) & 63] : '=';
        out += left > 2 ? digits[n & 63] : '=';
    }
    return out;
}
}
