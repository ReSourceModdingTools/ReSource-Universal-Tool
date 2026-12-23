#pragma once
// Shared reader for S3 rBSP v47 collision (the engine's BVH4): BSP lumps 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x03
// and 0x14, the collision block of a .rmdl (studiohdr +0x214) and the base64 "*coll0..N" entity keys.
// It reads every child kind the engine handles: 0 node, 1 empty, 2 no-op, 3 leaf group, 4/5 triangle batches
// (float / packed vertices), 6/7 parallelogram batches (float / packed), 8 convex hull, 9 static prop.
// Shared nodes (2 parents) are expanded once, child addresses use the full unsigned 24 bits, and kind 9 words keep
// bit 31.
// Every bound here is a field width or the size of the data handed in. Nothing depends on a particular map.
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::map::bsp::collision
{
using Bytes = std::span<const std::uint8_t>;
using Point = std::array<float, 3>;

inline constexpr std::size_t model_bytes = 64, node_bytes = 64, leaf_word_bytes = 4, float_vertex_bytes = 12,
                             packed_vertex_bytes = 6, contents_mask_bytes = 4, surface_property_bytes = 8,
                             block_header_bytes = 16, block_tree_bytes = 32;
// Field widths of the format.
inline constexpr std::uint32_t child_address_limit = 0x00ffffffu;  // node child: unsigned 24 bits
inline constexpr std::uint32_t prop_index_mask = 0x00ffffffu;      // kind 9 word bits 0-23
inline constexpr std::uint32_t prop_high_detail_bit = 0x80000000u; // kind 9 word bit 31: set exactly for solid 7
inline constexpr std::uint32_t packed_vertices_flag = 1u;          // model +0x2C / tree flags bit 0
inline constexpr std::uint32_t surface_property_limit = 4096u;     // 12-bit batch field
inline constexpr std::uint32_t contents_mask_limit = 256u;         // 8-bit node and group field
inline constexpr std::uint32_t batch_primitive_limit = 16u;        // 4-bit count minus 1
inline constexpr std::uint32_t group_entry_word_limit = 65535u;    // 16-bit group entry size
inline constexpr std::uint32_t hull_vertex_limit = 255u, hull_plane_limit = 255u; // 8-bit hull counts

enum class Kind : std::uint8_t
{
    node = 0,
    empty = 1,
    unused = 2, // the engine has a no-op handler; no shipped file uses it
    group = 3,
    triangles = 4,
    packed_triangles = 5,
    parallelograms = 6,
    packed_parallelograms = 7,
    hull = 8,
    static_prop = 9
};
inline bool is_batch(Kind kind)
{
    return kind >= Kind::triangles && kind <= Kind::packed_parallelograms;
}
inline bool is_packed(Kind kind)
{
    return kind == Kind::packed_triangles || kind == Kind::packed_parallelograms;
}
inline bool is_parallelogram(Kind kind)
{
    return kind == Kind::parallelograms || kind == Kind::packed_parallelograms;
}
// Kinds that own leaf words: 4..9. Kind 3 owns a group of them.
inline bool is_leaf(Kind kind)
{
    return kind >= Kind::triangles && kind <= Kind::static_prop;
}

namespace detail
{
inline bool fits(Bytes b, std::size_t at, std::size_t count)
{
    return at <= b.size() && count <= b.size() - at;
}
inline std::uint32_t u32(Bytes b, std::size_t p)
{
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
inline std::uint16_t u16(Bytes b, std::size_t p)
{
    return std::uint16_t(std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8);
}
inline std::int16_t i16(Bytes b, std::size_t p)
{
    return std::int16_t(u16(b, p));
}
inline float f32(Bytes b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
inline Bytes tail(Bytes b, std::size_t at)
{
    return at <= b.size() ? b.subspan(at) : Bytes{};
}
}
// The engine's decode of a packed coordinate: (float)((int32)v << 16) * scale + origin.
inline float unpack(std::int16_t v, float scale, float origin)
{
    return float(std::int32_t(v) * 65536) * scale + origin;
}

// Lump 0x0E row.
struct Model
{
    Point mins{}, maxs{};
    std::uint32_t first_mesh{}, mesh_count{};
    std::uint32_t node{};   // root node, x64 into lump 0x12
    std::uint32_t leaf{};   // leaf base, x4 into lump 0x13
    std::uint32_t vertex{}; // vertex base, x12 into lump 0x03 or x6 into lump 0x14
    std::uint32_t flags{};  // bit 0: packed vertices
    Point origin{};
    float scale{}; // already divided by 65536
    // Trigger placeholders and every other model without a tree store 0 in all fields after the bounds.
    bool has_collision() const { return scale != 0.0f; }
    bool packed() const { return (flags & packed_vertices_flag) != 0; }
};
inline std::optional<Model> read_model(Bytes models, std::size_t index)
{
    if (index >= models.size() / model_bytes)
        return std::nullopt;
    const std::size_t at = index * model_bytes;
    Model m;
    for (unsigned k = 0; k < 3; ++k)
    {
        m.mins[k] = detail::f32(models, at + k * 4);
        m.maxs[k] = detail::f32(models, at + 0x0c + k * 4);
        m.origin[k] = detail::f32(models, at + 0x30 + k * 4);
    }
    m.first_mesh = detail::u32(models, at + 0x18);
    m.mesh_count = detail::u32(models, at + 0x1c);
    m.node = detail::u32(models, at + 0x20);
    m.leaf = detail::u32(models, at + 0x24);
    m.vertex = detail::u32(models, at + 0x28);
    m.flags = detail::u32(models, at + 0x2c);
    m.scale = detail::f32(models, at + 0x3c);
    return m;
}

// The collision lumps of 1 map.
struct Lumps
{
    Bytes models;             // 0x0E
    Bytes nodes;              // 0x12
    Bytes leaves;             // 0x13
    Bytes vertices;           // 0x03
    Bytes packed_vertices;    // 0x14
    Bytes contents_masks;     // 0x10
    Bytes surface_properties; // 0x11
    Bytes surface_names;      // 0x0F
};

// 1 collision tree with its bases resolved: every span starts at the tree's own base, so node and leaf addresses
// and vertex indices are plain offsets into these spans.
struct Tree
{
    Bytes nodes, leaves;
    Bytes vertices;        // f32[3] rows, read by kinds 4 and 6
    Bytes packed_vertices; // i16[3] rows, read by kinds 5 and 7
    Bytes contents_masks, surface_properties, surface_names;
    Point origin{};
    float scale{};
    std::uint32_t flags{};
    bool empty() const { return nodes.size() < node_bytes; }
    bool packed() const { return (flags & packed_vertices_flag) != 0; }
    std::size_t node_count() const { return nodes.size() / node_bytes; }
    std::size_t word_count() const { return leaves.size() / leaf_word_bytes; }
};

// Tree of BSP model `index`. A model without collision gives an empty tree and returns true.
inline bool model_tree(const Lumps &lumps, std::size_t index, Tree &out, std::string &error)
{
    out = {};
    const auto model = read_model(lumps.models, index);
    if (!model)
    {
        error = "Collision model index is outside lump 0x0E";
        return false;
    }
    if (!model->has_collision())
        return true;
    const std::size_t node = std::size_t(model->node) * node_bytes, leaf = std::size_t(model->leaf) * leaf_word_bytes;
    if (!detail::fits(lumps.nodes, node, node_bytes) || leaf > lumps.leaves.size())
    {
        error = "Collision model tree base is outside lumps 0x12/0x13";
        return false;
    }
    out.nodes = lumps.nodes.subspan(node);
    out.leaves = lumps.leaves.subspan(leaf);
    out.vertices = detail::tail(lumps.vertices, std::size_t(model->vertex) * float_vertex_bytes);
    out.packed_vertices = detail::tail(lumps.packed_vertices, std::size_t(model->vertex) * packed_vertex_bytes);
    out.contents_masks = lumps.contents_masks;
    out.surface_properties = lumps.surface_properties;
    out.surface_names = lumps.surface_names;
    out.origin = model->origin;
    out.scale = model->scale;
    out.flags = model->flags;
    return true;
}

// Trees of a collision block: { i32 contentsMasks, surfaceProps, surfaceNames, numTrees; { u32 flags, nodeOffset,
// vertexOffset, leafOffset; f32 origin[3], scale } tree[numTrees] }, all offsets from the start of the block.
// A block stores no table sizes, so the tables run to the end of the block.
inline bool block_trees(Bytes block, std::vector<Tree> &out, std::string &error)
{
    out.clear();
    if (block.size() < block_header_bytes)
    {
        error = "Collision block is shorter than its header";
        return false;
    }
    const std::size_t masks = detail::u32(block, 0), properties = detail::u32(block, 4), names = detail::u32(block, 8),
                      count = detail::u32(block, 12);
    if (count > (block.size() - block_header_bytes) / block_tree_bytes || masks > block.size() ||
        properties > block.size() || names > block.size())
    {
        error = "Collision block header points outside the block";
        return false;
    }
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const std::size_t at = block_header_bytes + i * block_tree_bytes;
        const std::size_t node = detail::u32(block, at + 4), vertex = detail::u32(block, at + 8),
                          leaf = detail::u32(block, at + 12);
        if (!detail::fits(block, node, node_bytes) || vertex > block.size() || leaf > block.size())
        {
            error = "Collision block tree points outside the block";
            out.clear();
            return false;
        }
        Tree tree;
        tree.flags = detail::u32(block, at);
        tree.nodes = block.subspan(node);
        tree.leaves = block.subspan(leaf);
        tree.vertices = tree.packed_vertices = block.subspan(vertex);
        tree.contents_masks = block.subspan(masks);
        tree.surface_properties = block.subspan(properties);
        tree.surface_names = block.subspan(names);
        for (unsigned k = 0; k < 3; ++k)
            tree.origin[k] = detail::f32(block, at + 16 + k * 4);
        tree.scale = detail::f32(block, at + 28);
        out.push_back(tree);
    }
    return true;
}

// Standard base64 (RFC 4648 alphabet, '=' padding optional).
inline bool decode_base64(std::string_view text, std::vector<std::uint8_t> &out)
{
    out.clear();
    out.reserve(text.size() / 4 * 3 + 3);
    std::uint32_t bits = 0;
    unsigned held = 0;
    std::size_t i = 0;
    for (; i < text.size() && text[i] != '='; ++i)
    {
        const char c = text[i];
        std::uint32_t v;
        if (c >= 'A' && c <= 'Z')
            v = std::uint32_t(c - 'A');
        else if (c >= 'a' && c <= 'z')
            v = std::uint32_t(c - 'a') + 26u;
        else if (c >= '0' && c <= '9')
            v = std::uint32_t(c - '0') + 52u;
        else if (c == '+')
            v = 62u;
        else if (c == '/')
            v = 63u;
        else
            return false;
        bits = (bits << 6) | v;
        held += 6;
        if (held >= 8)
        {
            held -= 8;
            out.push_back(std::uint8_t(bits >> held));
        }
    }
    for (; i < text.size(); ++i)
        if (text[i] != '=')
            return false;
    return held < 6; // 6 left-over bits would be a lone symbol that encodes no byte
}

// Joins the "*coll0", "*coll1", ... values of an entity in number order and decodes them once. `properties` is any
// range of key/value string pairs (rsr::map::Entity::properties).
template <class Properties>
bool entity_block(const Properties &properties, std::vector<std::uint8_t> &block, std::string &error)
{
    std::string text;
    for (std::size_t n = 0;; ++n)
    {
        const std::string key = "*coll" + std::to_string(n);
        const std::string *value = nullptr;
        for (const auto &row : properties)
            if (row.first == key)
            {
                value = &row.second;
                break;
            }
        if (!value)
            break;
        text += *value;
    }
    block.clear();
    if (text.empty())
    {
        error = "Entity has no *coll0 collision key";
        return false;
    }
    if (!decode_base64(text, block))
    {
        error = "Entity *coll keys are not valid base64";
        return false;
    }
    return true;
}

// 1 of the 4 children of a node.
struct Slot
{
    std::uint32_t node{};         // owning node, relative to Tree::nodes
    std::uint8_t index{};         // 0..3
    Kind kind{};
    std::uint32_t child{};        // kind 0: node index; other kinds: leaf word index. 0..0xFFFFFF
    std::uint8_t contents_mask{}; // the node's gate, an index into the contents masks
    std::array<std::int16_t, 3> packed_mins{}, packed_maxs{}; // the stored box
    Point mins{}, maxs{};         // the decoded box; empty slots hold an inverted box
    // Set by walk(): the child node was already reached through another slot (the second parent of a shared node).
    bool repeat{};
};
// Lump 0x12 row.
struct Node
{
    std::uint8_t contents_mask{}; // +0x30 bits 0-7
    std::uint8_t reserved{};      // +0x34 bits 0-7, 0 in every shipped node
    std::array<Slot, 4> slots{};
};
inline std::optional<Node> read_node(const Tree &tree, std::size_t index)
{
    if (index >= tree.node_count())
        return std::nullopt;
    const std::size_t at = index * node_bytes;
    const std::uint32_t words[4]{detail::u32(tree.nodes, at + 0x30), detail::u32(tree.nodes, at + 0x34),
                                 detail::u32(tree.nodes, at + 0x38), detail::u32(tree.nodes, at + 0x3c)};
    const std::uint8_t kinds[4]{std::uint8_t(words[2] & 15u), std::uint8_t((words[2] >> 4) & 15u),
                                std::uint8_t(words[3] & 15u), std::uint8_t((words[3] >> 4) & 15u)};
    Node node;
    node.contents_mask = std::uint8_t(words[0] & 0xffu);
    node.reserved = std::uint8_t(words[1] & 0xffu);
    for (unsigned q = 0; q < 4; ++q)
    {
        Slot &slot = node.slots[q];
        slot.node = std::uint32_t(index);
        slot.index = std::uint8_t(q);
        slot.kind = Kind(kinds[q]);
        slot.child = words[q] >> 8;
        slot.contents_mask = node.contents_mask;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            slot.packed_mins[axis] = detail::i16(tree.nodes, at + axis * 16 + q * 2);
            slot.packed_maxs[axis] = detail::i16(tree.nodes, at + axis * 16 + 8 + q * 2);
            slot.mins[axis] = unpack(slot.packed_mins[axis], tree.scale, tree.origin[axis]);
            slot.maxs[axis] = unpack(slot.packed_maxs[axis], tree.scale, tree.origin[axis]);
        }
    }
    return node;
}

// Length in words of a kind 4..7 batch at `address`, 0 when it does not fit before word `limit`.
inline std::uint32_t batch_words(Bytes leaves, std::size_t address, std::size_t limit)
{
    if (address >= limit || limit > leaves.size() / leaf_word_bytes)
        return 0;
    const std::uint32_t count = ((detail::u32(leaves, address * 4) >> 12) & 15u) + 1u;
    return count <= limit - address - 1 ? 1u + count : 0u;
}
// Length in words of a kind 8 hull at `address`, 0 when it does not fit before word `limit`.
inline std::uint32_t hull_words(Bytes leaves, std::size_t address, std::size_t limit)
{
    if (address >= limit || limit > leaves.size() / leaf_word_bytes)
        return 0;
    const std::size_t begin = address * 4, end = limit * 4;
    if (end - begin < 20)
        return 0;
    const std::size_t vertices = leaves[begin], planes = leaves[begin + 1],
                      batches = std::size_t(leaves[begin + 2]) + leaves[begin + 3];
    std::size_t at = (begin + 20 + vertices * 6 + planes * 3 + 3) / 4 * 4;
    for (std::size_t i = 0; i < batches; ++i)
    {
        if (at > end || end - at < 4)
            return 0;
        at += 4 + std::size_t(((detail::u32(leaves, at) >> 12) & 15u) + 1u) * 4;
    }
    return at <= end ? std::uint32_t((at - begin) / 4) : 0u;
}
// Length in words of a kind 4..9 payload at `address`, 0 when it does not fit before word `limit`.
inline std::uint32_t leaf_words(Bytes leaves, Kind kind, std::size_t address, std::size_t limit)
{
    if (is_batch(kind))
        return batch_words(leaves, address, limit);
    if (kind == Kind::hull)
        return hull_words(leaves, address, limit);
    if (kind == Kind::static_prop)
        return address < limit && limit <= leaves.size() / leaf_word_bytes ? 1u : 0u;
    return 0u;
}

// 1 entry of a kind 3 group: { u8 contentsMaskIdx, u8 kind, u16 dwords }.
struct GroupEntry
{
    std::uint8_t contents_mask{}; // the entry's own gate
    std::uint8_t kind{};          // raw byte; shipped maps use 4..9
    std::uint32_t address{};      // first payload word, relative to Tree::leaves
    std::uint32_t words{};        // stored payload size in words
};
// Entries of the group at leaf word `address`. `words` receives the whole extent: count word, entries and payloads.
inline bool read_group(const Tree &tree, std::size_t address, std::vector<GroupEntry> &out, std::uint32_t &words,
                       std::string &error)
{
    out.clear();
    words = 0;
    const std::size_t word_count = tree.word_count();
    if (address >= word_count)
    {
        error = "Collision leaf group is outside the leaf data";
        return false;
    }
    const std::size_t count = detail::u32(tree.leaves, address * 4);
    if (count > word_count - address - 1)
    {
        error = "Collision leaf group entries are outside the leaf data";
        return false;
    }
    std::size_t payload = address + 1 + count;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint32_t entry = detail::u32(tree.leaves, (address + 1 + i) * 4);
        const std::size_t size = entry >> 16;
        if (size > word_count - payload)
        {
            error = "Collision leaf group payload is outside the leaf data";
            out.clear();
            return false;
        }
        out.push_back({std::uint8_t(entry & 0xffu), std::uint8_t((entry >> 8) & 0xffu), std::uint32_t(payload),
                       std::uint32_t(size)});
        payload += size;
    }
    words = std::uint32_t(payload - address);
    return true;
}

// 1 leaf payload: a direct child of a node, or an entry of a kind 3 group.
struct Leaf
{
    Kind kind{};
    std::uint32_t address{};      // first payload word, relative to Tree::leaves
    std::uint32_t words{};        // payload length in words (a group entry: its stored size)
    std::uint8_t contents_mask{}; // gate of this leaf: the group entry's own mask, otherwise the node's
    bool grouped{};
    Slot slot; // the node child this leaf was reached through
};
struct Summary
{
    std::size_t nodes{};        // distinct nodes reached
    std::size_t shared_nodes{}; // arrivals at a node that was already reached (2-parent nodes)
    std::size_t depth{};
    std::size_t groups{}, leaf_words{};
    std::array<std::size_t, 16> slots{};   // node children by kind
    std::array<std::size_t, 16> grouped{}; // group entries by kind
};
// Reusable work memory, so walking many trees of 1 map allocates once.
struct Scratch
{
    struct Pending
    {
        std::uint32_t node, depth;
    };
    std::vector<std::uint32_t> stamps;
    std::vector<Pending> stack;
    std::vector<GroupEntry> entries;
    std::uint32_t generation{};
};

// Visits every leaf of a tree. Each node is expanded once, whatever its number of parents. `visit` is called with
// (const Leaf &) for every kind 4..9 payload and, when it accepts one, with (const Slot &) for every child of every
// expanded node, before that child is handled; the second parent of a shared node arrives as a Slot with
// repeat == true. Returns false with `error` when an address leaves the data or a child kind is unknown; what was
// visited before the fault has already been reported.
template <class Visit>
bool walk(const Tree &tree, Visit &&visit, std::string &error, Summary *summary = nullptr, Scratch *scratch = nullptr)
{
    Summary local_summary;
    Summary &sum = summary ? *summary : local_summary;
    sum = {};
    const std::size_t node_count = tree.node_count(), word_count = tree.word_count();
    if (!node_count)
    {
        error = "Collision tree has no node";
        return false;
    }
    Scratch local_scratch;
    Scratch &work = scratch ? *scratch : local_scratch;
    if (work.stamps.size() < node_count)
        work.stamps.resize(node_count, 0u);
    if (++work.generation == 0)
    {
        std::fill(work.stamps.begin(), work.stamps.end(), 0u);
        work.generation = 1;
    }
    const std::uint32_t stamp = work.generation;
    work.stack.clear();
    work.stack.push_back({0u, 1u});
    work.stamps[0] = stamp;
    while (!work.stack.empty())
    {
        const auto current = work.stack.back();
        work.stack.pop_back();
        ++sum.nodes;
        sum.depth = (std::max)(sum.depth, std::size_t(current.depth));
        Node node = *read_node(tree, current.node);
        std::uint32_t children[4];
        unsigned child_count = 0;
        for (Slot &slot : node.slots)
        {
            const auto kind = std::uint8_t(slot.kind);
            ++sum.slots[kind];
            if (slot.kind == Kind::node)
            {
                if (slot.child >= node_count)
                {
                    error = "Collision node child is outside the node data";
                    return false;
                }
                slot.repeat = work.stamps[slot.child] == stamp;
            }
            if constexpr (requires { visit(std::as_const(slot)); })
                visit(std::as_const(slot));
            if (slot.kind == Kind::node)
            {
                if (slot.repeat)
                    ++sum.shared_nodes;
                else
                {
                    work.stamps[slot.child] = stamp;
                    children[child_count++] = slot.child;
                }
            }
            else if (slot.kind == Kind::group)
            {
                std::uint32_t extent = 0;
                if (!read_group(tree, slot.child, work.entries, extent, error))
                    return false;
                ++sum.groups;
                sum.leaf_words += extent;
                for (const GroupEntry &entry : work.entries)
                {
                    if (entry.kind < 16)
                        ++sum.grouped[entry.kind];
                    if (entry.kind == std::uint8_t(Kind::empty) || entry.kind == std::uint8_t(Kind::unused))
                        continue;
                    if (entry.kind > std::uint8_t(Kind::static_prop) || !is_leaf(Kind(entry.kind)))
                    {
                        error = "Collision leaf group holds child kind " + std::to_string(entry.kind) +
                                ", which no shipped map or known handler defines inside a group";
                        return false;
                    }
                    // An entry owns exactly `words` words; its payload must decode inside them.
                    if (!leaf_words(tree.leaves, Kind(entry.kind), entry.address,
                                    std::size_t(entry.address) + entry.words))
                    {
                        error = "Collision leaf group entry is larger than its stored size";
                        return false;
                    }
                    Leaf leaf;
                    leaf.kind = Kind(entry.kind);
                    leaf.address = entry.address;
                    leaf.words = entry.words;
                    leaf.contents_mask = entry.contents_mask;
                    leaf.grouped = true;
                    leaf.slot = slot;
                    visit(std::as_const(leaf));
                }
            }
            else if (is_leaf(slot.kind))
            {
                Leaf leaf;
                leaf.kind = slot.kind;
                leaf.address = slot.child;
                leaf.words = leaf_words(tree.leaves, slot.kind, slot.child, word_count);
                if (!leaf.words)
                {
                    error = "Collision leaf of kind " + std::to_string(kind) + " is outside the leaf data";
                    return false;
                }
                leaf.contents_mask = slot.contents_mask;
                leaf.slot = slot;
                sum.leaf_words += leaf.words;
                visit(std::as_const(leaf));
            }
            else if (slot.kind != Kind::empty && slot.kind != Kind::unused)
            {
                error = "Collision node holds unknown child kind " + std::to_string(kind);
                return false;
            }
        }
        // Lower slots are expanded first.
        while (child_count)
            work.stack.push_back({children[--child_count], current.depth + 1u});
    }
    return true;
}

// 1 triangle or parallelogram of a batch (kinds 4..7, and the faces of a hull).
struct Primitive
{
    // A, B, C and, for a parallelogram, D = B + C - A (a position, not a stored vertex). The perimeter runs A, B, D, C.
    std::array<Point, 4> corners{};
    std::array<std::uint32_t, 3> vertices{}; // indices of A, B, C: from the tree's vertex base, or into the hull
    std::uint8_t edges{};                    // low to high. Triangle: AB, BC, CA. Parallelogram: AB, BD, DC, CA
    std::uint16_t surface_property{};        // index into the surface properties
    bool parallelogram{};
};

namespace detail
{
// Decodes the batch at `address` (which must fit before word `limit`). fetch(index, Point &) supplies a vertex.
template <class Fetch, class Emit>
bool batch(Bytes leaves, std::size_t address, std::size_t limit, bool parallelogram, Fetch &&fetch, Emit &&emit)
{
    const std::uint32_t count = batch_words(leaves, address, limit);
    if (!count)
        return false;
    const std::uint32_t header = u32(leaves, address * 4);
    Primitive p;
    p.surface_property = std::uint16_t(header & 0xfffu);
    p.parallelogram = parallelogram;
    std::uint32_t base = (header >> 16) << 10;
    for (std::uint32_t i = 1; i < count; ++i)
    {
        const std::uint32_t w = u32(leaves, (address + i) * 4);
        std::uint32_t b, c;
        if (parallelogram)
        {
            base += w & 0x3ffu;
            b = (w >> 10) & 0x1ffu;
            c = (w >> 19) & 0x1ffu;
            p.edges = std::uint8_t(w >> 28);
        }
        else
        {
            base += w & 0x7ffu;
            b = (w >> 11) & 0x1ffu;
            c = (w >> 20) & 0x1ffu;
            p.edges = std::uint8_t(w >> 29);
        }
        p.vertices = {base, base + 1u + b, base + 1u + c};
        if (!fetch(p.vertices[0], p.corners[0]) || !fetch(p.vertices[1], p.corners[1]) ||
            !fetch(p.vertices[2], p.corners[2]))
            return false;
        if (parallelogram)
            for (unsigned k = 0; k < 3; ++k)
                p.corners[3][k] = p.corners[1][k] + p.corners[2][k] - p.corners[0][k];
        emit(std::as_const(p));
    }
    return true;
}
}

// Primitives of a kind 4..7 leaf. emit(const Primitive &) is called once per primitive.
template <class Emit> bool read_primitives(const Tree &tree, const Leaf &leaf, Emit &&emit, std::string &error)
{
    if (!is_batch(leaf.kind))
    {
        error = "Collision leaf is not a primitive batch";
        return false;
    }
    const bool packed = is_packed(leaf.kind);
    auto fetch = [&](std::uint32_t index, Point &out) {
        if (packed)
        {
            const std::size_t at = std::size_t(index) * packed_vertex_bytes;
            if (!detail::fits(tree.packed_vertices, at, packed_vertex_bytes))
                return false;
            for (unsigned k = 0; k < 3; ++k)
                out[k] = unpack(detail::i16(tree.packed_vertices, at + k * 2), tree.scale, tree.origin[k]);
            return true;
        }
        const std::size_t at = std::size_t(index) * float_vertex_bytes;
        if (!detail::fits(tree.vertices, at, float_vertex_bytes))
            return false;
        for (unsigned k = 0; k < 3; ++k)
            out[k] = detail::f32(tree.vertices, at + k * 4);
        return true;
    };
    if (!detail::batch(tree.leaves, leaf.address, std::size_t(leaf.address) + leaf.words,
                       is_parallelogram(leaf.kind), fetch, emit))
    {
        error = "Collision primitive batch leaves its leaf words or its vertex data";
        return false;
    }
    return true;
}

// Kind 8 payload.
struct Hull
{
    Point origin{};
    float scale{};
    std::vector<Point> vertices;                                 // decoded with the hull's own origin and scale
    std::vector<std::array<std::int16_t, 3>> packed_vertices;    // as stored
    std::vector<std::array<std::uint8_t, 3>> planes; // vertex triples; outward normal = cross(b - a, c - a)
    std::vector<Primitive> faces;                    // triangle batches first, then parallelogram batches
    std::size_t triangle_faces{};                    // faces[0, triangle_faces) are triangles
    std::uint8_t triangle_batches{}, parallelogram_batches{};
};
inline bool read_hull(const Tree &tree, const Leaf &leaf, Hull &out, std::string &error)
{
    out.vertices.clear();
    out.packed_vertices.clear();
    out.planes.clear();
    out.faces.clear();
    out.triangle_faces = 0;
    const std::size_t limit = std::size_t(leaf.address) + leaf.words, begin = std::size_t(leaf.address) * 4;
    if (leaf.kind != Kind::hull || !hull_words(tree.leaves, leaf.address, limit))
    {
        error = "Collision hull leaves its leaf words";
        return false;
    }
    const Bytes data = tree.leaves;
    const std::size_t vertex_count = data[begin], plane_count = data[begin + 1];
    out.triangle_batches = data[begin + 2];
    out.parallelogram_batches = data[begin + 3];
    for (unsigned k = 0; k < 3; ++k)
        out.origin[k] = detail::f32(data, begin + 4 + k * 4);
    out.scale = detail::f32(data, begin + 16);
    out.vertices.resize(vertex_count);
    out.packed_vertices.resize(vertex_count);
    for (std::size_t i = 0; i < vertex_count; ++i)
        for (unsigned k = 0; k < 3; ++k)
        {
            out.packed_vertices[i][k] = detail::i16(data, begin + 20 + i * 6 + k * 2);
            out.vertices[i][k] = unpack(out.packed_vertices[i][k], out.scale, out.origin[k]);
        }
    const std::size_t plane_at = begin + 20 + vertex_count * 6;
    out.planes.resize(plane_count);
    for (std::size_t i = 0; i < plane_count; ++i)
    {
        out.planes[i] = {data[plane_at + i * 3], data[plane_at + i * 3 + 1], data[plane_at + i * 3 + 2]};
        if (out.planes[i][0] >= vertex_count || out.planes[i][1] >= vertex_count || out.planes[i][2] >= vertex_count)
        {
            error = "Collision hull plane names a vertex the hull does not have";
            return false;
        }
    }
    auto fetch = [&](std::uint32_t index, Point &point) {
        if (index >= out.vertices.size())
            return false;
        point = out.vertices[index];
        return true;
    };
    auto keep = [&](const Primitive &p) { out.faces.push_back(p); };
    std::size_t word = (plane_at + plane_count * 3 + 3) / 4;
    const std::size_t batches = std::size_t(out.triangle_batches) + out.parallelogram_batches;
    for (std::size_t i = 0; i < batches; ++i)
    {
        if (i == out.triangle_batches)
            out.triangle_faces = out.faces.size();
        if (!detail::batch(data, word, limit, i >= out.triangle_batches, fetch, keep))
        {
            error = "Collision hull face names a vertex the hull does not have";
            return false;
        }
        word += batch_words(data, word, limit);
    }
    if (!out.parallelogram_batches)
        out.triangle_faces = out.faces.size();
    return true;
}

// Kind 9 payload.
struct PropLeaf
{
    std::uint32_t prop{};    // row of the static props (game lump 0x23)
    bool high_detail{};      // bit 31: the engine always picks the detailed model tree; set exactly for solid 7
    std::uint8_t reserved{}; // bits 24-30, 0 in every shipped map
};
inline PropLeaf read_static_prop(const Tree &tree, const Leaf &leaf)
{
    const std::uint32_t word = detail::u32(tree.leaves, std::size_t(leaf.address) * 4);
    return {word & prop_index_mask, (word & prop_high_detail_bit) != 0, std::uint8_t((word >> 24) & 0x7fu)};
}

// Lump 0x10 row.
inline std::optional<std::uint32_t> contents_mask(const Tree &tree, std::size_t index)
{
    if (!detail::fits(tree.contents_masks, index * contents_mask_bytes, contents_mask_bytes))
        return std::nullopt;
    return detail::u32(tree.contents_masks, index * contents_mask_bytes);
}
// Lump 0x11 row.
struct SurfaceProperty
{
    std::uint16_t flags{};
    std::uint8_t id{};
    std::uint8_t contents_mask{}; // index into the contents masks
    std::uint32_t name{};         // byte offset into the surface names
};
inline std::optional<SurfaceProperty> surface_property(const Tree &tree, std::size_t index)
{
    const std::size_t at = index * surface_property_bytes;
    if (!detail::fits(tree.surface_properties, at, surface_property_bytes))
        return std::nullopt;
    const Bytes b = tree.surface_properties;
    return SurfaceProperty{detail::u16(b, at), b[at + 2], b[at + 3], detail::u32(b, at + 4)};
}
inline std::string_view surface_name(const Tree &tree, const SurfaceProperty &property)
{
    if (property.name >= tree.surface_names.size())
        return {};
    const auto *begin = reinterpret_cast<const char *>(tree.surface_names.data()) + property.name;
    std::size_t length = 0;
    const std::size_t room = tree.surface_names.size() - property.name;
    while (length < room && begin[length])
        ++length;
    return {begin, length};
}

// 1 world-space triangle of the collision surface. Hits are double-sided, so the winding carries no facing.
struct Triangle
{
    std::array<Point, 3> points{};
    std::uint16_t surface_property{};
    std::uint8_t contents_mask{}; // gate of the leaf it came from
    std::uint8_t edges{};         // edge bits of the source primitive (see Primitive::edges)
    Kind kind{};                  // source leaf kind: 4..8
    bool second_half{};           // the second triangle (A, D, C) of a parallelogram
    std::uint32_t leaf{};         // address of the source leaf
};
// Every triangle of kinds 4..8 (a parallelogram gives A, B, D and A, D, C). Static prop leaves are skipped: their
// shape is the prop model's own collision block.
template <class Emit>
bool read_triangles(const Tree &tree, Emit &&emit, std::string &error, Summary *summary = nullptr,
                    Scratch *scratch = nullptr)
{
    Hull hull;
    bool good = true;
    std::string why;
    const bool walked = walk(
        tree,
        [&](const Leaf &leaf) {
            if (!good || leaf.kind == Kind::static_prop)
                return;
            auto out = [&](const Primitive &p) {
                Triangle t;
                t.surface_property = p.surface_property;
                t.contents_mask = leaf.contents_mask;
                t.edges = p.edges;
                t.kind = leaf.kind;
                t.leaf = leaf.address;
                t.points = {p.corners[0], p.corners[1], p.parallelogram ? p.corners[3] : p.corners[2]};
                emit(std::as_const(t));
                if (p.parallelogram)
                {
                    t.second_half = true;
                    t.points = {p.corners[0], p.corners[3], p.corners[2]};
                    emit(std::as_const(t));
                }
            };
            if (leaf.kind == Kind::hull)
            {
                good = read_hull(tree, leaf, hull, why);
                if (good)
                    for (const auto &face : hull.faces)
                        out(face);
            }
            else
                good = read_primitives(tree, leaf, out, why);
        },
        error, summary, scratch);
    if (walked && !good)
    {
        error = why;
        return false;
    }
    return walked;
}

// Full structural check of 1 tree: every node, group, batch, hull and vertex reference must stay inside the data.
inline bool verify(const Tree &tree, std::string &error, Summary *summary = nullptr, Scratch *scratch = nullptr)
{
    return read_triangles(
        tree, [](const Triangle &) {}, error, summary, scratch);
}
}
