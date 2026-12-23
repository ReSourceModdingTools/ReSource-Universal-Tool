/* SPDX-License-Identifier: MIT */
// PATCH: compiler-baseline collision hull repair (bounded, complete inline BVH4 builder).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ApexCollision
{

// BVH node indices count 64-byte nodes from the part's node base. Convex
// hull indices count DWORDs from its leaf-data base, as in EmitBVH4Nodes.
constexpr uint32_t MaxChildIndex = 0xffffff; // The engine reads the 24-bit child index as unsigned.

struct HullBounds
{
    std::array<float, 3> mins;
    std::array<float, 3> maxs;
    uint32_t leafDwordOffset;
};

template <class Node> class HullTreeBuilder
{
  public:
    HullTreeBuilder(const std::vector<HullBounds> &hulls, float inverseScale)
        : hulls_(hulls), inverseScale_(inverseScale)
    {
    }

    std::vector<Node> build()
    {
        if (!start())
            return {};
        append({0, 0, hulls_.size()});
        return std::move(nodes_);
    }

    // The same tree as build(), node for node, with the work shared out. run(count, job) calls job(i) once for every
    // i below count, on as many threads as it has, and returns when all are done. A subtree of at most share hulls is
    // 1 job; the nodes above those are jobs too, a level at a time, since a node needs its parent's split.
    template <class Run> std::vector<Node> build(Run &&run, size_t share)
    {
        if (!start())
            return {};
        std::vector<Part> level{{0, 0, hulls_.size()}}, subtrees;
        while (!level.empty())
        {
            std::vector<Children> below(level.size());
            run(level.size(), [&](size_t i) { below[i] = place(level[i]); });
            level.clear();
            for (const auto &children : below)
                for (const auto &child : children)
                    if (child.count)
                        (child.count > share ? level : subtrees).push_back(child);
        }
        if (!subtrees.empty())
            run(subtrees.size(), [&](size_t i) { append(subtrees[i]); });
        return std::move(nodes_);
    }

  private:
    // The root node of a subtree and its hulls in order_.
    struct Part
    {
        uint32_t index;
        size_t begin, count;
    };
    using Children = std::array<Part, 4>; // by slot; count 0 where the slot holds no node

    static void setChild(Node &node, size_t slot, int type, uint32_t index)
    {
        switch (slot)
        {
        case 0:
            node.childType0 = type;
            node.index0 = index;
            break;
        case 1:
            node.childType1 = type;
            node.index1 = index;
            break;
        case 2:
            node.childType2 = type;
            node.index2 = index;
            break;
        case 3:
            node.childType3 = type;
            node.index3 = index;
            break;
        }
    }

    int16_t quantize(float value, bool upper) const
    {
        const double scaled = double(value) * inverseScale_;
        const double packed = upper ? std::ceil(scaled) : std::floor(scaled);
        if (packed < std::numeric_limits<int16_t>::min() || packed > std::numeric_limits<int16_t>::max())
            throw std::length_error("Inline collision BVH bounds exceed int16 range");
        return static_cast<int16_t>(packed);
    }

    const HullBounds &hull(size_t i) const
    {
        return hulls_[order_[i]];
    }

    // Checks the hulls and makes room for every node; false when there is nothing to build.
    bool start()
    {
        if (hulls_.empty())
            return false;
        if (!std::isfinite(inverseScale_) || inverseScale_ <= 0)
            throw std::invalid_argument("Invalid inline collision BVH scale");
        for (const auto &h : hulls_)
        {
            if (h.leafDwordOffset > MaxChildIndex)
                throw std::length_error("Inline collision hull offset exceeds 24 bits");
            for (size_t axis = 0; axis < 3; ++axis)
                if (!std::isfinite(h.mins[axis]) || !std::isfinite(h.maxs[axis]) || h.mins[axis] > h.maxs[axis])
                    throw std::invalid_argument("Invalid inline collision hull bounds");
        }
        order_.resize(hulls_.size());
        for (size_t i = 0; i < order_.size(); ++i)
            order_[i] = i;
        const size_t nodes = nodeCount(hulls_.size());
        if (nodes - 1 > MaxChildIndex)
            throw std::length_error("Inline collision BVH node index exceeds 24 bits");
        nodes_.resize(nodes);
        return true;
    }

    // Nodes of the subtree over count hulls. A child slot takes its share of the hulls left, rounded up, so the shape
    // of a tree follows from its hull count alone and every node has its index before any is filled.
    size_t nodeCount(size_t count)
    {
        if (const auto known = sizes_.find(count); known != sizes_.end())
            return known->second;
        size_t nodes = 1;
        for (size_t slotsLeft = 4, left = count; slotsLeft && left; --slotsLeft)
        {
            const size_t childCount = left / slotsLeft + (left % slotsLeft != 0);
            if (childCount > 1)
                nodes += nodeCount(childCount);
            left -= childCount;
        }
        sizes_.emplace(count, nodes);
        return nodes;
    }

    // Spatial split: order the range by hull centroid along the axis where the
    // centroids spread most, so each child slot covers a compact region instead
    // of whatever hulls happen to be adjacent in input order. Ties keep the
    // input index, so the tree is deterministic.
    // No 2 hulls compare equal, so each child slot has exactly 1 set of hulls it can get, and a slot of 1 hull exactly
    // 1 hull. Selecting the hulls at the slot boundaries therefore gives every slot what a full sort of the range
    // would, and the child nodes order their own ranges again.
    void splitRange(size_t begin, size_t count)
    {
        std::array<float, 3> lo{}, hi{};
        for (size_t i = begin; i < begin + count; ++i)
            for (size_t axis = 0; axis < 3; ++axis)
            {
                const float c = hull(i).mins[axis] + hull(i).maxs[axis];
                lo[axis] = i == begin ? c : std::min(lo[axis], c);
                hi[axis] = i == begin ? c : std::max(hi[axis], c);
            }
        size_t axis = 0;
        for (size_t a = 1; a < 3; ++a)
            if (hi[a] - lo[a] > hi[axis] - lo[axis])
                axis = a;
        const auto before = [&](size_t a, size_t b) {
            const float ca = hulls_[a].mins[axis] + hulls_[a].maxs[axis];
            const float cb = hulls_[b].mins[axis] + hulls_[b].maxs[axis];
            return ca != cb ? ca < cb : a < b;
        };
        // Where slots 1, 2 and 3 start, by the same shares append gives them.
        std::array<size_t, 3> starts{};
        for (size_t slot = 0, at = 0, left = count; slot < 3; ++slot)
        {
            const size_t slotsLeft = 4 - slot;
            const size_t childCount = left / slotsLeft + (left % slotsLeft != 0);
            at += childCount;
            left -= childCount;
            starts[slot] = at;
        }
        const auto first = order_.begin() + static_cast<std::ptrdiff_t>(begin);
        const auto select = [&](size_t from, size_t to, size_t at) {
            if (from < at && at < to)
                std::nth_element(first + static_cast<std::ptrdiff_t>(from), first + static_cast<std::ptrdiff_t>(at),
                                 first + static_cast<std::ptrdiff_t>(to), before);
        };
        select(0, count, starts[1]);
        select(0, starts[1], starts[0]);
        select(starts[1], count, starts[2]);
    }

    // Fills 1 node and returns the subtrees of its child slots. The subtree of a slot starts right after everything
    // below the slots before it, where a depth-first build puts it.
    Children place(const Part &part)
    {
        Children children{};
        size_t begin = part.begin, count = part.count;
        if (count > 1)
            splitRange(begin, count);
        Node &node = nodes_[part.index];
        size_t next = size_t(part.index) + 1;
        for (size_t slot = 0; slot < 4; ++slot)
        {
            if (!count)
            {
                // Strictly inverted bounds, including for zero-volume hulls.
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    node.bounds[axis * 8 + slot] = 1;
                    node.bounds[axis * 8 + 4 + slot] = -1;
                }
                setChild(node, slot, 1, 0); // NONE
                continue;
            }
            const size_t slotsLeft = 4 - slot;
            const size_t childCount = count / slotsLeft + (count % slotsLeft != 0);
            auto mins = hull(begin).mins;
            auto maxs = hull(begin).maxs;
            for (size_t i = begin + 1; i < begin + childCount; ++i)
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    mins[axis] = std::min(mins[axis], hull(i).mins[axis]);
                    maxs[axis] = std::max(maxs[axis], hull(i).maxs[axis]);
                }
            for (size_t axis = 0; axis < 3; ++axis)
            {
                node.bounds[axis * 8 + slot] = quantize(mins[axis], false);
                node.bounds[axis * 8 + 4 + slot] = quantize(maxs[axis], true);
            }
            if (childCount == 1)
                setChild(node, slot, 8, hull(begin).leafDwordOffset); // CONVEXHULL
            else
            {
                setChild(node, slot, 0, static_cast<uint32_t>(next)); // NODE
                children[slot] = {static_cast<uint32_t>(next), begin, childCount};
                next += sizes_.find(childCount)->second;
            }
            begin += childCount;
            count -= childCount;
        }
        return children;
    }

    // Builds a whole subtree: its root node, then everything below each child slot.
    void append(const Part &part)
    {
        for (const auto &child : place(part))
            if (child.count)
                append(child);
    }

    const std::vector<HullBounds> &hulls_;
    float inverseScale_;
    std::vector<size_t> order_; // hull indices, spatially ordered per subtree
    std::vector<Node> nodes_;
    std::map<size_t, size_t> sizes_; // nodeCount by hull count; complete before any node is filled
};

} // namespace ApexCollision
