#include "modules/ReBuild/map_baked_bounce.hpp"
#include "foundation/job_log.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <emmintrin.h>
#include <xmmintrin.h>

namespace rsr::map
{
namespace
{
constexpr double contact = 1e-4;      // hits nearer than this are the surface the ray starts on
constexpr double surface_lift = .01;  // how far the points of model surfaces are off them
constexpr std::uint32_t inside_ray = 0xfffffffeu, sky_ray = 0xfffffffdu;

// Inline versions of the Vec3 arithmetic: these run billions of times.
inline double dot3(const Vec3 &a, const Vec3 &b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 cross3(const Vec3 &a, const Vec3 &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 minus(const Vec3 &a, const Vec3 &b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 along(const Vec3 &a, const Vec3 &d, double t)
{
    return {a.x + d.x * t, a.y + d.y * t, a.z + d.z * t};
}
inline Vec3 times(const Vec3 &a, double s)
{
    return {a.x * s, a.y * s, a.z * s};
}

struct Box
{
    float low[3]{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
                 std::numeric_limits<float>::infinity()};
    float high[3]{-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                  -std::numeric_limits<float>::infinity()};
    void add(const Vec3 &p)
    {
        const double v[3]{p.x, p.y, p.z};
        for (int i = 0; i < 3; ++i)
        {
            low[i] = std::min(low[i], std::nextafter(float(v[i]), -std::numeric_limits<float>::infinity()));
            high[i] = std::max(high[i], std::nextafter(float(v[i]), std::numeric_limits<float>::infinity()));
        }
    }
    void add(const Box &b)
    {
        for (int i = 0; i < 3; ++i)
        {
            low[i] = std::min(low[i], b.low[i]);
            high[i] = std::max(high[i], b.high[i]);
        }
    }
    float area() const
    {
        const float x = high[0] - low[0], y = high[1] - low[1], z = high[2] - low[2];
        return x < 0 ? 0 : x * y + y * z + z * x;
    }
};
struct alignas(16) Node
{
    float low[3];
    std::uint32_t first; // first item of a leaf, else the first of its 2 children
    float high[3];
    std::uint32_t count; // items of a leaf, 0 for a branch
};
struct Ray
{
    Vec3 from, direction;
    __m128 origin, inverse;
    Ray(const Vec3 &a, const Vec3 &d) : from(a), direction(d)
    {
        const auto slope = [](double v) {
            constexpr double flat = 1e-30; // its reciprocal times any map coordinate stays a finite float
            return float(1 / (std::abs(v) < flat ? std::copysign(flat, v) : v));
        };
        origin = _mm_setr_ps(float(a.x), float(a.y), float(a.z), 0);
        inverse = _mm_setr_ps(slope(d.x), slope(d.y), slope(d.z), 0);
    }
};
// 4 boxes of a tree side by side, so that 1 test answers for all of them.
struct alignas(16) Wide
{
    float side[6][4]; // low x, y, z, then high x, y, z; an unused place is a box nothing enters
    std::uint32_t first[4], count[4]; // as in Node, but a branch names 1 Wide
};
struct Tree
{
    std::vector<Node> nodes;
    std::vector<std::uint32_t> items;
    std::vector<Wide> wide;
    std::vector<std::uint32_t> leaf, parent; // per item: the node that holds it; per node: the one above
    float span{}; // largest coordinate
    // Deeper than this a range is split in halves, which ends within 32 more levels.
    static constexpr unsigned even_depth = 64;
    static constexpr std::size_t stack_size = even_depth + 40;

    // On the calling thread alone, for a caller that is a parallel job itself.
    void build(const std::vector<Box> &boxes)
    {
        ParallelOptions alone;
        alone.workers = 1;
        build(boxes, alone);
    }
    // The tree is the same for every worker count, node for node and item for item: the ranges at the top are divided
    // level by level, each range under them grows on its own, and every node then gets the number 1 worker gives it.
    void build(const std::vector<Box> &boxes, ParallelOptions workers)
    {
        nodes.clear();
        items.resize(boxes.size());
        std::iota(items.begin(), items.end(), 0u);
        if (boxes.empty())
            return;
        std::vector<std::array<float, 3>> centers(boxes.size());
        float reach = 0;
        for (std::size_t i = 0; i < boxes.size(); ++i)
            for (int k = 0; k < 3; ++k)
            {
                centers[i][k] = .5f * boxes[i].low[k] + .5f * boxes[i].high[k];
                reach = std::max({reach, std::abs(boxes[i].low[k]), std::abs(boxes[i].high[k])});
            }
        const float room = reach * 4 * std::numeric_limits<float>::epsilon(); // rounding of the box test
        struct Range
        {
            std::uint32_t node, first, end;
            unsigned depth;
        };
        // Fits node to the items of the range and divides them at split; false when they stay together in a leaf.
        const auto divide = [&](const Range &range, Node &node, std::uint32_t &split) {
            Box box, middle;
            for (auto i = range.first; i < range.end; ++i)
            {
                box.add(boxes[items[i]]);
                for (int k = 0; k < 3; ++k)
                {
                    middle.low[k] = std::min(middle.low[k], centers[items[i]][k]);
                    middle.high[k] = std::max(middle.high[k], centers[items[i]][k]);
                }
            }
            for (int k = 0; k < 3; ++k)
            {
                node.low[k] = box.low[k] - room;
                node.high[k] = box.high[k] + room;
            }
            node.first = range.first;
            node.count = range.end - range.first;
            if (node.count <= 2)
                return false;
            int axis = 0;
            for (int k = 1; k < 3; ++k)
                if (middle.high[k] - middle.low[k] > middle.high[axis] - middle.low[axis])
                    axis = k;
            const float width = middle.high[axis] - middle.low[axis];
            split = range.first;
            if (width > 0 && range.depth < even_depth)
            {
                // Surface area heuristic over even slices.
                constexpr int slices = 16;
                Box part[slices];
                std::uint32_t inside[slices]{};
                const auto slice = [&](std::uint32_t item) {
                    return std::min(slices - 1, int((centers[item][axis] - middle.low[axis]) / width * slices));
                };
                for (auto i = range.first; i < range.end; ++i)
                {
                    const int s = slice(items[i]);
                    part[s].add(boxes[items[i]]);
                    ++inside[s];
                }
                float right_cost[slices]{};
                Box right;
                std::uint32_t behind = 0;
                for (int s = slices - 1; s > 0; --s)
                {
                    right.add(part[s]);
                    behind += inside[s];
                    right_cost[s] = behind ? right.area() * float(behind) : 0;
                }
                float best = std::numeric_limits<float>::infinity();
                int at = 0;
                Box left;
                std::uint32_t before = 0;
                for (int s = 1; s < slices; ++s)
                {
                    left.add(part[s - 1]);
                    before += inside[s - 1];
                    if (!before || before == node.count)
                        continue;
                    if (const float cost = left.area() * float(before) + right_cost[s]; cost < best)
                    {
                        best = cost;
                        at = s;
                    }
                }
                if (at && best + box.area() >= box.area() * float(node.count) && node.count <= 8)
                    return false; // testing the few items costs less than another box
                if (at)
                    split = std::uint32_t(std::partition(items.begin() + range.first, items.begin() + range.end,
                                                         [&](std::uint32_t item) { return slice(item) < at; }) -
                                          items.begin());
            }
            if (split == range.first || split == range.end)
            {
                split = range.first + node.count / 2;
                std::nth_element(items.begin() + range.first, items.begin() + split, items.begin() + range.end,
                                 [&](std::uint32_t a, std::uint32_t b) { return centers[a][axis] < centers[b][axis]; });
            }
            return true;
        };
        // Adds everything under the root range to `into`, where its node already is: the 2 children of a node, then all
        // under its right child, then all under its left child.
        const auto grow = [&](std::vector<Node> &into, const Range &root) {
            std::vector<Range> work{root};
            while (!work.empty())
            {
                const auto range = work.back();
                work.pop_back();
                std::uint32_t split = 0;
                if (!divide(range, into[range.node], split))
                    continue;
                const auto child = std::uint32_t(into.size());
                into[range.node].first = child;
                into[range.node].count = 0;
                into.emplace_back(); // moves the nodes, so none is held by reference here
                into.emplace_back();
                work.push_back({child, range.first, split, range.depth + 1});
                work.push_back({child + 1, split, range.end, range.depth + 1});
            }
        };
        const Range all{0, 0, std::uint32_t(boxes.size()), 0};
        workers.cancel = nullptr; // a tree is of no use half built
        const std::size_t threads =
            workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus();
        if (threads < 2)
        {
            nodes.reserve(boxes.size());
            nodes.emplace_back();
            grow(nodes, all);
            return;
        }
        struct Top
        {
            Node node; // as divide() fitted it
            Range range; // its node is not used
            std::uint32_t below{}; // the first of its 2 children in tops, 0 when it has none
            std::vector<Node> grown; // of a range that grew on its own: its node, then all under it
        };
        std::vector<Top> tops(1);
        tops[0].range = all;
        std::vector<std::uint32_t> level{0}, next, splits;
        std::vector<std::uint8_t> divided;
        // Until every worker has several ranges to grow, so that ranges of uneven size still keep all of them busy.
        while (!level.empty() && level.size() < threads * threads)
        {
            splits.assign(level.size(), 0);
            divided.assign(level.size(), 0);
            map_parallel_for(level.size(), workers, [&](std::size_t i) {
                auto &top = tops[level[i]];
                divided[i] = divide(top.range, top.node, splits[i]);
            });
            next.clear();
            for (std::size_t i = 0; i < level.size(); ++i)
                if (divided[i])
                {
                    const auto range = tops[level[i]].range;
                    const auto child = std::uint32_t(tops.size());
                    tops[level[i]].below = child;
                    tops.resize(tops.size() + 2);
                    tops[child].range = {0, range.first, splits[i], range.depth + 1};
                    tops[child + 1].range = {0, splits[i], range.end, range.depth + 1};
                    next.insert(next.end(), {child, child + 1});
                }
            level.swap(next);
        }
        map_parallel_for(level.size(), workers, [&](std::size_t i) {
            auto &top = tops[level[i]];
            top.grown.reserve(top.range.end - top.range.first);
            top.grown.emplace_back();
            grow(top.grown, {0, top.range.first, top.range.end, top.range.depth});
        });
        // under: how many nodes a top has under it. place: the number of its node. block: the number of the first
        // node under it, which is the count of nodes at the moment 1 worker would take the top from its stack.
        std::vector<std::uint32_t> under(tops.size()), place(tops.size()), block(tops.size());
        for (std::size_t t = tops.size(); t-- > 0;)
            if (const auto child = tops[t].below)
                under[t] = 2 + under[child] + under[child + 1];
            else if (!tops[t].grown.empty())
                under[t] = std::uint32_t(tops[t].grown.size() - 1);
        block[0] = 1;
        for (std::size_t t = 0; t < tops.size(); ++t)
            if (const auto child = tops[t].below)
            {
                place[child] = block[t];
                place[child + 1] = block[t] + 1;
                block[child + 1] = block[t] + 2;
                block[child] = block[t] + 2 + under[child + 1];
            }
        nodes.resize(std::size_t(1) + under[0]);
        map_parallel_for(tops.size(), workers, [&](std::size_t t) {
            const auto &top = tops[t];
            auto &own = nodes[place[t]];
            if (top.grown.empty())
            {
                own = top.node;
                if (top.below)
                {
                    own.first = block[t];
                    own.count = 0;
                }
                return;
            }
            for (std::size_t j = 0; j < top.grown.size(); ++j)
            {
                auto &node = j ? nodes[block[t] + j - 1] : own;
                node = top.grown[j];
                if (!node.count)
                    node.first += block[t] - 1;
            }
        });
    }
    // The same tree for walk_wide(), entry() and before(), made from nodes and items.
    void widen()
    {
        leaf.resize(items.size());
        parent.assign(nodes.size(), 0);
        wide.clear();
        span = 0;
        if (nodes.empty())
            return;
        for (std::uint32_t n = 0; n < nodes.size(); ++n)
            if (nodes[n].count)
                for (std::uint32_t i = 0; i < nodes[n].count; ++i)
                    leaf[items[nodes[n].first + i]] = n;
            else
                parent[nodes[n].first] = parent[nodes[n].first + 1] = n;
        for (int k = 0; k < 3; ++k)
            span = std::max({span, std::abs(nodes[0].low[k]), std::abs(nodes[0].high[k])});
        const auto area = [&](std::uint32_t n) {
            const auto &b = nodes[n];
            const float x = b.high[0] - b.low[0], y = b.high[1] - b.low[1], z = b.high[2] - b.low[2];
            return x * y + y * z + z * x;
        };
        struct Open
        {
            std::uint32_t node, wide;
        };
        wide.reserve(nodes.size() / 4 + 1);
        wide.emplace_back();
        std::vector<Open> work{{0, 0}};
        while (!work.empty())
        {
            const auto [node, place] = work.back();
            work.pop_back();
            std::array<std::uint32_t, 4> child{node};
            std::size_t used = 1;
            while (used < child.size())
            {
                // The largest box is the one rays enter most, so it gives way to its 2 halves first.
                std::size_t largest = used;
                for (std::size_t i = 0; i < used; ++i)
                    if (!nodes[child[i]].count && (largest == used || area(child[i]) > area(child[largest])))
                        largest = i;
                if (largest == used)
                    break;
                const auto first = nodes[child[largest]].first;
                child[largest] = first;
                child[used++] = first + 1;
            }
            Wide row{};
            for (std::size_t i = 0; i < child.size(); ++i)
            {
                const bool real = i < used;
                for (int k = 0; k < 3; ++k)
                {
                    row.side[k][i] = real ? nodes[child[i]].low[k] : std::numeric_limits<float>::infinity();
                    row.side[k + 3][i] = real ? nodes[child[i]].high[k] : -std::numeric_limits<float>::infinity();
                }
                if (!real)
                    continue;
                row.first[i] = nodes[child[i]].first;
                row.count[i] = nodes[child[i]].count;
                if (!row.count[i])
                {
                    row.first[i] = std::uint32_t(wide.size());
                    wide.emplace_back();
                    work.push_back({child[i], row.first[i]});
                }
            }
            wide[place] = row;
        }
    }
    // Whether walk() comes to item a before item b when it comes to both: at the node where their ways part it takes
    // the half the ray enters first.
    bool before(std::uint32_t a, std::uint32_t b, const Ray &ray) const
    {
        auto x = leaf[a], y = leaf[b];
        if (x == y)
        {
            const auto first = items.begin() + nodes[x].first;
            return std::find(first, first + nodes[x].count, a) < std::find(first, first + nodes[x].count, b);
        }
        // A node has a higher number than the node above it.
        while (parent[x] != parent[y])
            (parent[x] > parent[y] ? x : y) = parent[parent[x] > parent[y] ? x : y];
        constexpr float all = std::numeric_limits<float>::infinity();
        const float p = enter(nodes[x], ray, all), q = enter(nodes[y], ray, all);
        return p == q ? x < y : p < q;
    }
    // walk() with 4 boxes to a test. The boxes are widened by what rounding can shift them, so it comes to every item
    // that has a hit up to limit and to every item walk() comes to, and to some more, in an order of its own. The
    // caller settles with entry() and before() what walk() would have made of a hit.
    // leaf(first, count) gets the items of a leaf by their place in items; true ends the walk.
    template <class Leaf> void walk_wide(const Ray &ray, const double &limit, Leaf &&leaf_items) const
    {
        if (wide.empty())
            return;
        const auto lane = [](const __m128 &v, int k) {
            alignas(16) float all[4];
            _mm_store_ps(all, v);
            return _mm_set1_ps(all[k]);
        };
        // The start moved towards the near sides, and away from the far ones.
        constexpr float epsilon = std::numeric_limits<float>::epsilon();
        const __m128 sign = _mm_set1_ps(-0.f);
        const __m128 shift = _mm_or_ps(
            _mm_mul_ps(_mm_add_ps(_mm_andnot_ps(sign, ray.origin), _mm_set1_ps(span)), _mm_set1_ps(4 * epsilon)),
            _mm_and_ps(sign, ray.inverse));
        const __m128 ahead = _mm_add_ps(ray.origin, shift), back = _mm_sub_ps(ray.origin, shift);
        const __m128 ox = lane(ahead, 0), oy = lane(ahead, 1), oz = lane(ahead, 2);
        const __m128 bx = lane(back, 0), by = lane(back, 1), bz = lane(back, 2);
        const __m128 ix = lane(ray.inverse, 0), iy = lane(ray.inverse, 1), iz = lane(ray.inverse, 2);
        const int signs = _mm_movemask_ps(ray.inverse);
        const int nx = signs & 1 ? 3 : 0, ny = signs & 2 ? 4 : 1, nz = signs & 4 ? 5 : 2;
        const int fx = 3 - nx, fy = 5 - ny, fz = 7 - nz;
        struct Later
        {
            std::uint32_t first, count;
            float distance;
        };
        Later stack[stack_size * 3];
        std::size_t top = 0;
        std::uint32_t at = 0, count = 0;
        for (;;)
        {
            if (count)
            {
                if (leaf_items(at, count))
                    return;
            }
            else
            {
                const auto &row = wide[at];
                const auto cut = [&](int side, const __m128 &o, const __m128 &i) {
                    return _mm_mul_ps(_mm_sub_ps(_mm_load_ps(row.side[side]), o), i);
                };
                const __m128 from = _mm_max_ps(_mm_max_ps(cut(nx, ox, ix), cut(ny, oy, iy)),
                                               _mm_max_ps(cut(nz, oz, iz), _mm_setzero_ps())),
                             to = _mm_min_ps(_mm_min_ps(cut(fx, bx, ix), cut(fy, by, iy)),
                                             _mm_min_ps(cut(fz, bz, iz), _mm_set1_ps(float(limit) * (1 + 8 * epsilon))));
                unsigned met = unsigned(_mm_movemask_ps(_mm_cmple_ps(from, to)));
                if (met)
                {
                    alignas(16) float entry[4];
                    _mm_store_ps(entry, from);
                    unsigned i = unsigned(std::countr_zero(met));
                    Later near{row.first[i], row.count[i], entry[i]};
                    const std::size_t base = top;
                    for (met &= met - 1; met; met &= met - 1)
                    {
                        i = unsigned(std::countr_zero(met));
                        Later next{row.first[i], row.count[i], entry[i]};
                        if (next.distance < near.distance)
                            std::swap(near, next);
                        // Far ones lie deeper.
                        std::size_t place = top++;
                        for (; place > base && stack[place - 1].distance < next.distance; --place)
                            stack[place] = stack[place - 1];
                        stack[place] = next;
                    }
                    at = near.first;
                    count = near.count;
                    continue;
                }
            }
            do
            {
                if (!top)
                    return;
                --top;
            } while (double(stack[top].distance) > limit);
            at = stack[top].first;
            count = stack[top].count;
        }
    }
    static float reach(double limit)
    {
        // Rounded up; past the range of a float it becomes infinity.
        return float(limit) * (1 + 2 * std::numeric_limits<float>::epsilon());
    }
    // Where the ray enters the box of the item, infinity when it does not. The box of a leaf lies in the boxes of all
    // nodes above it and the box test keeps that order, so walk() comes to the item for certain while its limit is not
    // below this, and never when this is infinity.
    double entry(std::uint32_t item, const Ray &ray) const
    {
        return enter(nodes[leaf[item]], ray, std::numeric_limits<float>::infinity());
    }
    static float enter(const Node &node, const Ray &ray, float limit)
    {
        // The 4th lane of a load is first or count: an integer, which read as a float is a denormal. Arithmetic on a
        // denormal takes the processor's slow path at every node, so that lane is cleared. Only the 3 axes are read.
        const __m128 axes = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
        const __m128 low = _mm_and_ps(_mm_load_ps(node.low), axes), high = _mm_and_ps(_mm_load_ps(node.high), axes);
        const __m128 a = _mm_mul_ps(_mm_sub_ps(low, ray.origin), ray.inverse),
                     b = _mm_mul_ps(_mm_sub_ps(high, ray.origin), ray.inverse);
        const __m128 from = _mm_min_ps(a, b), to = _mm_max_ps(a, b);
        const __m128 first = _mm_max_ss(
                         _mm_max_ss(from, _mm_shuffle_ps(from, from, _MM_SHUFFLE(1, 1, 1, 1))),
                         _mm_max_ss(_mm_shuffle_ps(from, from, _MM_SHUFFLE(2, 2, 2, 2)), _mm_setzero_ps())),
                     last = _mm_min_ss(
                         _mm_min_ss(to, _mm_shuffle_ps(to, to, _MM_SHUFFLE(1, 1, 1, 1))),
                         _mm_min_ss(_mm_shuffle_ps(to, to, _MM_SHUFFLE(2, 2, 2, 2)), _mm_set_ss(limit)));
        return _mm_comile_ss(first, last) ? _mm_cvtss_f32(first) : std::numeric_limits<float>::infinity();
    }
    // visit(item) for the items whose boxes the ray meets before limit, near ones first. It may lower limit; true ends
    // the walk.
    template <class Visit> void walk(const Ray &ray, const double &limit, Visit &&visit) const
    {
        if (nodes.empty())
            return;
        constexpr float miss = std::numeric_limits<float>::infinity();
        struct Later // the farther child of a branch and where the ray enters it
        {
            std::uint32_t node;
            float distance;
        };
        Later stack[stack_size]; // not pairs, which every walk would clear before use
        std::size_t top = 0;
        if (enter(nodes[0], ray, reach(limit)) == miss)
            return;
        std::uint32_t at = 0;
        for (;;)
        {
            const auto &node = nodes[at];
            if (node.count)
            {
                for (auto i = node.first; i < node.first + node.count; ++i)
                    if (visit(items[i]))
                        return;
            }
            else
            {
                float a = enter(nodes[node.first], ray, reach(limit)), b = enter(nodes[node.first + 1], ray, reach(limit));
                auto near = node.first, far = node.first + 1;
                if (b < a)
                {
                    std::swap(a, b);
                    std::swap(near, far);
                }
                if (a != miss)
                {
                    if (b != miss)
                        stack[top++] = {far, b};
                    at = near;
                    continue;
                }
            }
            do
            {
                if (!top)
                    return;
                --top;
            } while (double(stack[top].distance) > limit);
            at = stack[top].node;
        }
    }
};
// The hit walk() ends with, from hits that come in any order. walk() keeps the first of 2 hits at 1 distance, and drops
// one whose box, by rounding, begins behind a hit it already has. Hits that lie too close for that to be told from their
// boxes leave it unsettled, and walk() has to be asked.
struct Nearest
{
    double distance{std::numeric_limits<double>::infinity()};
    double limit{std::numeric_limits<double>::infinity()}; // hits up to here can still matter
    double unsettled{std::numeric_limits<double>::infinity()};
    // entry: Tree::entry(), finite. first(): walk() comes to this hit before the one kept.
    template <class First> bool take(double t, double entry, First &&first)
    {
        const double end = std::max(t, entry);
        if (t < distance)
        {
            if (distance <= end)
                unsettled = std::min(unsettled, t);
            distance = t;
            limit = end;
            return true;
        }
        if (t > limit)
            return false;
        if (t == distance && limit == distance && end == t)
            return first();
        unsettled = std::min(unsettled, distance);
        return false;
    }
    bool settled() const
    {
        return unsettled == std::numeric_limits<double>::infinity() || unsettled > limit;
    }
};
struct Triangle
{
    Vec3 a, e1, e2;
};
// Distance along the ray, and whether it meets the triangle from behind.
inline bool meets(const Triangle &t, const Ray &ray, double &distance, bool &behind)
{
    const auto h = cross3(ray.direction, t.e2);
    const double determinant = dot3(t.e1, h), size = std::abs(determinant), side = determinant < 0 ? -1 : 1;
    if (!(size > 0))
        return false;
    const auto s = minus(ray.from, t.a);
    const double u = dot3(s, h) * side;
    if (!(u >= 0 && u <= size))
        return false;
    const auto q = cross3(s, t.e1);
    const double v = dot3(ray.direction, q) * side;
    if (!(v >= 0 && u + v <= size))
        return false;
    distance = dot3(t.e2, q) / determinant;
    behind = determinant < 0;
    return true;
}
// The part of a masked triangle a ray meets, for the few hits that need it. ray and triangle have met.
inline double stopped(const MaskedTriangle &masked, const Triangle &t, const Ray &ray, double width)
{
    const auto h = cross3(ray.direction, t.e2);
    const double determinant = dot3(t.e1, h);
    const auto s = minus(ray.from, t.a);
    return masked.stops(dot3(s, h) / determinant, dot3(ray.direction, cross3(s, t.e1)) / determinant, width);
}
// Rays of a set that share an angle evenly are this wide for each unit of their way.
inline double ray_spread(double angle, std::size_t rays)
{
    return std::sqrt(angle / double(rays));
}
// Triangles 2 by 2 in the order of a tree's leaves, for meets() on both at once.
struct alignas(16) Pair
{
    double a[3][2], e1[3][2], e2[3][2];
};
struct Pairs
{
    std::vector<Pair> pairs;
    std::vector<std::uint32_t> first; // per place in Tree::items where a leaf begins: its first pair

    void build(const Tree &tree, const std::vector<Triangle> &triangles)
    {
        pairs.clear();
        first.assign(tree.items.size(), 0);
        for (const auto &node : tree.nodes)
        {
            if (!node.count)
                continue;
            first[node.first] = std::uint32_t(pairs.size());
            for (std::uint32_t i = 0; i < node.count; i += 2)
            {
                auto &pair = pairs.emplace_back(); // the empty half of an odd leaf is a point, which nothing meets
                for (std::uint32_t k = 0; k < 2 && i + k < node.count; ++k)
                {
                    const auto &t = triangles[tree.items[node.first + i + k]];
                    const auto put = [&](double (&to)[3][2], const Vec3 &v) {
                        to[0][k] = v.x;
                        to[1][k] = v.y;
                        to[2][k] = v.z;
                    };
                    put(pair.a, t.a);
                    put(pair.e1, t.e1);
                    put(pair.e2, t.e2);
                }
            }
        }
    }
};
// visit(item, distance, behind) for the triangles the ray meets beyond contact and not past limit, by walk_wide(). The
// arithmetic is that of meets(), operation by operation, so the distances are the same to the last bit.
template <class Visit>
void each_hit(const Tree &tree, const Pairs &mesh, const Ray &ray, const double &limit, Visit &&visit)
{
    struct Three
    {
        __m128d x, y, z;
    };
    const auto load = [](const double (&v)[3][2]) {
        return Three{_mm_load_pd(v[0]), _mm_load_pd(v[1]), _mm_load_pd(v[2])};
    };
    const auto dot = [](const Three &a, const Three &b) {
        return _mm_add_pd(_mm_add_pd(_mm_mul_pd(a.x, b.x), _mm_mul_pd(a.y, b.y)), _mm_mul_pd(a.z, b.z));
    };
    const auto cross = [](const Three &a, const Three &b) {
        return Three{_mm_sub_pd(_mm_mul_pd(a.y, b.z), _mm_mul_pd(a.z, b.y)),
                     _mm_sub_pd(_mm_mul_pd(a.z, b.x), _mm_mul_pd(a.x, b.z)),
                     _mm_sub_pd(_mm_mul_pd(a.x, b.y), _mm_mul_pd(a.y, b.x))};
    };
    const Three from{_mm_set1_pd(ray.from.x), _mm_set1_pd(ray.from.y), _mm_set1_pd(ray.from.z)},
        way{_mm_set1_pd(ray.direction.x), _mm_set1_pd(ray.direction.y), _mm_set1_pd(ray.direction.z)};
    const __m128d zero = _mm_setzero_pd(), sign = _mm_set1_pd(-0.), near = _mm_set1_pd(contact);
    tree.walk_wide(ray, limit, [&](std::uint32_t at, std::uint32_t count) {
        const Pair *pair = &mesh.pairs[mesh.first[at]];
        for (std::uint32_t i = 0; i < count; i += 2, ++pair)
        {
            const auto e1 = load(pair->e1), e2 = load(pair->e2), a = load(pair->a);
            const auto h = cross(way, e2);
            const __m128d determinant = dot(e1, h), size = _mm_andnot_pd(sign, determinant),
                          side = _mm_and_pd(sign, determinant);
            const Three s{_mm_sub_pd(from.x, a.x), _mm_sub_pd(from.y, a.y), _mm_sub_pd(from.z, a.z)};
            const __m128d u = _mm_xor_pd(dot(s, h), side);
            const auto q = cross(s, e1);
            const __m128d v = _mm_xor_pd(dot(way, q), side);
            const __m128d in = _mm_and_pd(
                _mm_and_pd(_mm_cmpgt_pd(size, zero), _mm_cmpge_pd(_mm_min_pd(u, v), zero)),
                _mm_and_pd(_mm_cmple_pd(u, size), _mm_cmple_pd(_mm_add_pd(u, v), size)));
            if (!_mm_movemask_pd(in))
                continue;
            const __m128d t = _mm_div_pd(dot(e2, q), determinant);
            const int met = _mm_movemask_pd(
                _mm_and_pd(in, _mm_and_pd(_mm_cmpgt_pd(t, near), _mm_cmple_pd(t, _mm_set1_pd(limit)))));
            if (!met)
                continue;
            const int behind = _mm_movemask_pd(determinant);
            alignas(16) double distance[2];
            _mm_store_pd(distance, t);
            for (int k = 0; k < 2; ++k)
                if (met >> k & 1 && visit(tree.items[at + i + std::uint32_t(k)], distance[k], bool(behind >> k & 1)))
                    return true;
        }
        return false;
    });
}
// visit(item) for the items of a tree by walk_wide(); true ends it.
template <class Visit> void each(const Tree &tree, const Ray &ray, const double &limit, Visit &&visit)
{
    tree.walk_wide(ray, limit, [&](std::uint32_t at, std::uint32_t count) {
        for (auto i = at; i < at + count; ++i)
            if (visit(tree.items[i]))
                return true;
        return false;
    });
}
// Fixed for a direction and a triangle, so neighbouring points see the same leaves.
inline float chance(std::uint32_t a, std::uint32_t b, std::uint32_t c)
{
    std::uint32_t h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca77u ^ (c + 0x165667b1u) * 0xc2b2ae3du;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    return float((h ^ h >> 15) >> 8) / float(1u << 24);
}
struct Group // triangles of a model that share 1 light value
{
    static constexpr std::size_t points = 4;
    std::vector<std::uint32_t> triangles;
    std::array<std::uint32_t, points> samples{}; // triangles at even steps of the group's area
    bool two_sided{};
};
struct Model
{
    Tree tree;
    std::vector<Triangle> triangles;
    Pairs pairs;
    std::vector<std::uint32_t> group;
    std::vector<Group> groups;
    Box box;
};
struct Placed
{
    std::uint32_t model{}, first_cell{SurfaceLight::none};
    const std::vector<CompileSurfaceColor> *colors{};
    const std::vector<MaskedTriangle> *masked{}; // null when the skin has nothing to see through
    Vec3 at;
    std::array<Vec3, 3> axes;
    double scale{1};
    std::array<float, 3> tint{};
    Vec3 local(const Vec3 &p) const
    {
        const auto d = minus(p, at);
        return {dot3(axes[0], d) / scale, dot3(axes[1], d) / scale, dot3(axes[2], d) / scale};
    }
    // Not scaled to length 1: a distance along it is the distance in the world.
    Vec3 local_direction(const Vec3 &d) const
    {
        return {dot3(axes[0], d) / scale, dot3(axes[1], d) / scale, dot3(axes[2], d) / scale};
    }
    Vec3 turn(const Vec3 &v) const
    {
        return {axes[0].x * v.x + axes[1].x * v.y + axes[2].x * v.z, axes[0].y * v.x + axes[1].y * v.y + axes[2].y * v.z,
                axes[0].z * v.x + axes[1].z * v.y + axes[2].z * v.z};
    }
    Vec3 world(const Vec3 &p) const
    {
        return along(at, turn(p), scale);
    }
};
struct ModelCell
{
    std::array<Vec3, Group::points> point, normal;
    bool two_sided{};
};
void require(const ParallelStats &stats, const ParallelOptions &workers)
{
    if (stats.cancelled || (workers.cancel && workers.cancel->load()))
        throw std::runtime_error("Surface light bake cancelled");
}
// 1 call of a tracer on a thread of its own, so the workers do other rays meanwhile.
class TracerCall
{
  public:
    template <class Call> void start(Call call)
    {
        answered = false;
        failure = nullptr;
        ended = false;
        thread = std::thread([this, call, place = rsr::job_log::here] {
            const rsr::job_log::Bind bound(place);
            const auto began = std::chrono::steady_clock::now();
            try
            {
                answered = call();
            }
            catch (...)
            {
                failure = std::current_exception();
            }
            took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            ended = true;
        });
    }
    bool ready() const
    {
        return ended.load();
    }
    // What the call returned, once it has ended. Throws what it threw.
    bool get()
    {
        thread.join();
        if (failure)
            std::rethrow_exception(failure);
        return answered;
    }
    // How long the call that ended last took.
    double seconds() const
    {
        return took;
    }
    ~TracerCall()
    {
        if (thread.joinable())
            thread.join();
    }

  private:
    std::thread thread;
    std::atomic_bool ended{};
    bool answered{};
    double took{};
    std::exception_ptr failure;
};
}

// What a thread's last sky rays met, by the number of their direction. Points that follow each other mostly lie next to
// each other and see the same surfaces, so the surface met last is tested first. It only shortens the search: every
// answer is the one a search from nothing gives.
struct Seen
{
    std::uint32_t triangle{SurfaceLight::none};         // of the world
    std::uint32_t instance{SurfaceLight::none}, part{}; // placed model and its opaque triangle
    bool world_open{}; // no surface of the world was in the way
};
struct Memory
{
    std::uint64_t owner{}; // State::id
    std::vector<Seen> sky;
};

struct SurfaceLight::State
{
    const std::uint64_t id = [] {
        static std::atomic<std::uint64_t> next{};
        return ++next;
    }();
    Memory &memory() const
    {
        thread_local Memory kept;
        if (kept.owner != id)
        {
            kept = {};
            kept.owner = id;
        }
        return kept;
    }
    Tree world_tree, placed_tree;
    std::vector<Triangle> world;
    Pairs world_pairs;
    std::vector<float> world_coverage;
    std::vector<std::uint8_t> world_two_sided;
    std::vector<std::uint32_t> world_mask;    // per triangle its place in world_masked, or none; empty when all are solid
    std::vector<MaskedTriangle> world_masked;
    std::vector<std::shared_ptr<const LightMask>> held; // the masks in use
    std::vector<std::vector<std::vector<MaskedTriangle>>> skin_masks; // model, skin, triangle; empty skins are solid
    std::vector<Model> models;
    std::vector<std::vector<std::vector<CompileSurfaceColor>>> skins; // model, skin, triangle
    std::vector<Placed> placed;
    std::unordered_map<ObjectId, std::uint32_t> by_entity;
    bool color{};
    std::vector<Grid> grids;
    std::vector<std::array<float, 3>> radiance;
    std::size_t world_cells{}, bounces{};
    bool solved{};
    std::array<Vec3, directions> cosine, sphere;
    TracerScene tracer_scene;

    State()
    {
        const double turn = std::numbers::pi * (3 - std::sqrt(5.)); // golden angle
        for (std::size_t k = 0; k < directions; ++k)
        {
            const double part = (double(k) + .5) / double(directions), a = turn * double(k);
            const double r = std::sqrt(part), z = std::sqrt(1 - part);
            cosine[k] = {r * std::cos(a), r * std::sin(a), z};
            const double height = 1 - 2 * part, ring = std::sqrt(1 - height * height);
            sphere[k] = {ring * std::cos(a), ring * std::sin(a), height};
        }
    }
    struct Hit
    {
        double distance{std::numeric_limits<double>::infinity()};
        std::uint32_t cell{none}; // none: a surface that sends nothing on
    };
    const MaskedTriangle *world_mask_of(std::uint32_t i) const
    {
        return world_mask.empty() || world_mask[i] == none ? nullptr : &world_masked[world_mask[i]];
    }
    // Share of a ray that the model triangle it meets stops. width: in the world.
    static double stopped_by(const Placed &prop, const Model &model, std::uint32_t i, const Ray &inner, double width)
    {
        if (prop.masked && (*prop.masked)[i].mask)
            return stopped((*prop.masked)[i], model.triangles[i], inner, width / prop.scale);
        return (*prop.colors)[i].coverage;
    }
    // The nearest surface. cell is inside_ray when the world is met from behind and sky_ray when nothing is met.
    // solid, when asked for, is what inside() counts for this ray: the nearest surface of the world, whatever it
    // covers, is met from behind. That surface is never farther than the one that sends light, so this walk reaches
    // every triangle the walk of inside() reaches, in the same order.
    // spread: how much wider the ray gets per unit of its way.
    Hit closest(const Vec3 &from, const Vec3 &direction, std::uint32_t number, std::uint32_t own, bool cull,
                double spread, bool *solid = nullptr) const
    {
        const Ray ray(from, direction);
        Hit hit;
        std::uint32_t triangle = none, instance = none, part = none;
        bool behind = false;
        double plain = std::numeric_limits<double>::infinity();
        const auto in_order = [&] {
            world_tree.walk(ray, hit.distance, [&](std::uint32_t i) {
                double t = 0;
                bool back = false;
                if (!meets(world[i], ray, t, back) || !(t > contact))
                    return false;
                if (solid && t < plain)
                {
                    plain = t;
                    *solid = back && !world_two_sided[i];
                }
                if (t < hit.distance)
                {
                    const auto *masked = world_mask_of(i);
                    const double coverage = masked ? stopped(*masked, world[i], ray, spread * t) : world_coverage[i];
                    if (coverage < 1 && chance(number, none, i) >= coverage)
                        return false;
                    hit.distance = t;
                    triangle = i;
                    behind = back && !world_two_sided[i];
                }
                return false;
            });
            placed_tree.walk(ray, hit.distance, [&](std::uint32_t k) {
                if (k == own)
                    return false;
                const auto &prop = placed[k];
                const auto &model = models[prop.model];
                const Ray inner(prop.local(from), prop.local_direction(direction));
                model.tree.walk(inner, hit.distance, [&](std::uint32_t i) {
                    double t = 0;
                    bool back = false;
                    const auto &color = (*prop.colors)[i];
                    if (meets(model.triangles[i], inner, t, back) && t > contact && t < hit.distance &&
                        !(cull && back && !color.two_sided))
                    {
                        const double coverage = stopped_by(prop, model, i, inner, spread * t);
                        if (coverage < 1 && chance(number, k, i) >= coverage)
                            return false;
                        hit.distance = t;
                        instance = k;
                        part = i;
                        behind = back && !color.two_sided;
                    }
                    return false;
                });
                return false;
            });
        };
        constexpr double never = std::numeric_limits<double>::infinity();
        Nearest best, surface;
        std::uint32_t nearest = none; // the one surface belongs to
        double limit = never;
        each_hit(world_tree, world_pairs, ray, limit, [&](std::uint32_t i, double t, bool back) {
            const auto *masked = world_mask_of(i);
            const double coverage = masked ? stopped(*masked, world[i], ray, spread * t) : world_coverage[i];
            const bool stops = coverage >= 1 || chance(number, none, i) < coverage;
            if (!stops && !solid)
                return false;
            const double entry = world_tree.entry(i, ray);
            if (entry == never)
                return false;
            if (solid && surface.take(t, entry, [&] { return world_tree.before(i, nearest, ray); }))
            {
                nearest = i;
                *solid = back && !world_two_sided[i];
            }
            if (stops && best.take(t, entry, [&] { return world_tree.before(i, triangle, ray); }))
            {
                triangle = i;
                behind = back && !world_two_sided[i];
            }
            limit = solid ? std::max(best.limit, surface.limit) : best.limit;
            return false;
        });
        each(placed_tree, ray, best.limit, [&](std::uint32_t k) {
            if (k == own)
                return false;
            const auto &prop = placed[k];
            const auto &model = models[prop.model];
            const Ray inner(prop.local(from), prop.local_direction(direction));
            each_hit(model.tree, model.pairs, inner, best.limit, [&](std::uint32_t i, double t, bool back) {
                const auto &color = (*prop.colors)[i];
                if (cull && back && !color.two_sided)
                    return false;
                const double coverage = stopped_by(prop, model, i, inner, spread * t);
                if (coverage < 1 && chance(number, k, i) >= coverage)
                    return false;
                const double entry = std::max(placed_tree.entry(k, ray), model.tree.entry(i, inner));
                if (entry != never && best.take(t, entry, [&] {
                        // The world comes first.
                        return instance != none && (k == instance ? model.tree.before(i, part, inner)
                                                                  : placed_tree.before(k, instance, ray));
                    }))
                {
                    instance = k;
                    part = i;
                    behind = back && !color.two_sided;
                }
                return false;
            });
            return false;
        });
        if (best.settled() && surface.settled())
            hit.distance = best.distance;
        else
        {
            triangle = instance = none;
            behind = false;
            if (solid)
                *solid = false;
            in_order();
        }
        if (instance != none)
        {
            const auto &prop = placed[instance];
            if (!behind && prop.first_cell != none)
                hit.cell = prop.first_cell + models[prop.model].group[part];
        }
        else if (triangle == none)
            hit.cell = sky_ray;
        else if (behind) // the far side of a fence or a grate says nothing about solids, and sends nothing
            hit.cell = world_mask_of(triangle) ? none : inside_ray;
        else
            hit.cell = world_cell(triangle, along(from, direction, hit.distance));
        return hit;
    }
    // SurfaceLight::open(). opaque: gets the triangle that let nothing through, if 1 did.
    double open(const Ray &ray, double distance, std::uint32_t own, bool from_inside, LightRayWidth width,
                Seen *opaque = nullptr) const
    {
        if (opaque)
            opaque->instance = none;
        // Mostly nothing or something opaque is in the way, and then the order does not matter.
        bool part = false, blocked = false;
        each(placed_tree, ray, distance, [&](std::uint32_t k) {
            if (k == own)
                return false;
            const auto &prop = placed[k];
            const auto &model = models[prop.model];
            const Ray inner(prop.local(ray.from), prop.local_direction(ray.direction));
            each_hit(model.tree, model.pairs, inner, distance, [&](std::uint32_t i, double t, bool back) {
                const auto &color = (*prop.colors)[i];
                if (!(t < distance) || (from_inside && back && !color.two_sided))
                    return false;
                const double entry = std::max(placed_tree.entry(k, ray), model.tree.entry(i, inner));
                if (entry != std::numeric_limits<double>::infinity())
                {
                    part = true;
                    blocked = !(prop.masked && (*prop.masked)[i].mask) && color.coverage >= 1 && entry <= distance;
                    if (blocked && opaque)
                    {
                        opaque->instance = k;
                        opaque->part = i;
                    }
                }
                return blocked;
            });
            return blocked;
        });
        if (blocked || !part)
            return blocked ? 0 : 1;
        double through = 1; // the shares multiply in the order of walk()
        placed_tree.walk(ray, distance, [&](std::uint32_t k) {
            if (k == own)
                return false;
            const auto &prop = placed[k];
            const auto &model = models[prop.model];
            const Ray inner(prop.local(ray.from), prop.local_direction(ray.direction));
            model.tree.walk(inner, distance, [&](std::uint32_t i) {
                double t = 0;
                bool back = false;
                const auto &color = (*prop.colors)[i];
                if (meets(model.triangles[i], inner, t, back) && t > contact && t < distance &&
                    !(from_inside && back && !color.two_sided))
                    through *= std::max(0., 1 - stopped_by(prop, model, i, inner, width.at(t)));
                return through < least_light_passed;
            });
            if (through < least_light_passed)
                through = 0;
            return through == 0;
        });
        return through;
    }
    // Cell of a world triangle at a point of it; none for a triangle that sends nothing on.
    std::uint32_t world_cell(std::uint32_t triangle, const Vec3 &p) const
    {
        if (triangle >= grids.size() || grids[triangle].first == none)
            return none;
        const auto &grid = grids[triangle];
        const auto index = [](double v, std::uint32_t count) {
            return std::uint32_t(std::clamp(std::floor(v), 0., double(count - 1)));
        };
        return grid.first + index(dot3(p, grid.v) + grid.v0, grid.rows) * grid.columns +
               index(dot3(p, grid.u) + grid.u0, grid.columns);
    }
    // The hit closest() returns for a ray whose nearest surface a tracer outside names. The named triangle goes
    // through the tests of closest(), with the same arithmetic; false when it fails one, and closest() has to answer.
    bool known(const Met &met, const Vec3 &from, const Vec3 &direction, std::uint32_t number, std::uint32_t own,
               bool cull, Hit &hit) const
    {
        const std::uint32_t kind = met.what & 3, i = met.triangle;
        hit = {};
        if (kind == Met::nothing)
        {
            hit.cell = sky_ray;
            return true;
        }
        double t = 0;
        bool back = false;
        if (kind == Met::world)
        {
            // What a masked surface stops depends on the width of the ray: closest() finds it.
            if (i >= world.size() || world_mask_of(i))
                return false;
            const Ray ray(from, direction);
            if (!(meets(world[i], ray, t, back) && t > contact &&
                  (world_coverage[i] >= 1 || chance(number, none, i) < world_coverage[i])))
                return false;
            hit.distance = t;
            hit.cell = back && !world_two_sided[i] ? inside_ray : world_cell(i, along(from, direction, t));
            return true;
        }
        const std::uint32_t k = met.what >> 2;
        if (kind != Met::placed || k >= placed.size() || k == own)
            return false;
        const auto &prop = placed[k];
        const auto &model = models[prop.model];
        if (i >= model.triangles.size() || (prop.masked && (*prop.masked)[i].mask))
            return false;
        const auto &paint = (*prop.colors)[i];
        const Ray inner(prop.local(from), prop.local_direction(direction));
        if (!(meets(model.triangles[i], inner, t, back) && t > contact && !(cull && back && !paint.two_sided) &&
              (paint.coverage >= 1 || chance(number, k, i) < paint.coverage)))
            return false;
        hit.distance = t;
        if (!(back && !paint.two_sided) && prop.first_cell != none)
            hit.cell = prop.first_cell + model.group[i];
        return true;
    }
    static std::array<Vec3, 2> frame(const Vec3 &n)
    {
        const double sign = std::copysign(1., n.z), a = -1 / (sign + n.z), b = n.x * n.y * a;
        return {Vec3{1 + sign * n.x * n.x * a, sign * b, -sign * n.x}, Vec3{b, sign + n.y * n.y * a, -n.y}};
    }
    static Vec3 aim(const std::array<Vec3, 2> &frame, const Vec3 &n, const Vec3 &d)
    {
        return {frame[0].x * d.x + frame[1].x * d.y + n.x * d.z, frame[0].y * d.x + frame[1].y * d.y + n.y * d.z,
                frame[0].z * d.x + frame[1].z * d.y + n.z * d.z};
    }
};

SurfaceLight::SurfaceLight(const CompileResult &scene, const ParallelOptions &workers) : state(std::make_unique<State>())
{
    auto &s = *state;
    const auto count = scene.world_triangles.size();
    s.world.resize(count);
    s.world_coverage.assign(count, 1.f);
    s.world_two_sided.assign(count, 0);
    std::vector<Box> boxes(count);
    constexpr std::size_t piece = std::size_t(1) << 14; // triangles of 1 job; fewer cost less than handing them out
    const std::size_t pieces = (count + piece - 1) / piece;
    std::vector<std::uint8_t> coloured(pieces); // per job: it met a material with a colour
    require(map_parallel_for(pieces, workers,
                             [&](std::size_t job) {
                                 // Stored once, when the job ends: the flags of neighbouring jobs share a cache line.
                                 bool met = false;
                                 for (std::size_t i = job * piece, last = std::min(count, (job + 1) * piece); i < last;
                                      ++i)
                                 {
                                     const auto &t = scene.world_triangles[i];
                                     const auto &v = t.vertices;
                                     s.world[i] = {v[0].position, minus(v[1].position, v[0].position),
                                                   minus(v[2].position, v[0].position)};
                                     for (const auto &corner : v)
                                         boxes[i].add(corner.position);
                                     if (t.material >= scene.materials.size())
                                         continue;
                                     const auto &material = scene.materials[t.material];
                                     if (material.drawn && material.color)
                                     {
                                         s.world_coverage[i] = material.color->coverage;
                                         s.world_two_sided[i] = material.color->two_sided;
                                         met = true;
                                     }
                                 }
                                 if (met)
                                     coloured[job] = 1;
                             }),
            workers);
    if (const auto masks = world_light_masks(scene); !masks.empty())
    {
        s.world_mask.assign(count, none);
        for (const auto &material : scene.materials)
            if (material.light_mask)
                s.held.push_back(material.light_mask);
        for (std::size_t i = 0; i < count; ++i)
            if (const auto *mask = masks[i])
            {
                const auto &v = scene.world_triangles[i].vertices;
                const auto n = cross3(s.world[i].e1, s.world[i].e2);
                const MaskedTriangle masked(*mask, {v[0].uv, v[1].uv, v[2].uv}, std::sqrt(dot3(n, n)) * .5);
                if (!masked.mask)
                    continue;
                s.world_mask[i] = std::uint32_t(s.world_masked.size());
                s.world_masked.push_back(masked);
            }
    }
    if (std::find(coloured.begin(), coloured.end(), std::uint8_t(1)) != coloured.end())
        s.color = true;
    s.world_tree.build(boxes, workers);
    s.world_tree.widen();
    s.world_pairs.build(s.world_tree, s.world);
    s.models.resize(scene.model_surfaces.size());
    s.skins.resize(scene.model_surfaces.size());
    s.skin_masks.resize(scene.model_surfaces.size());
    for (const auto &source : scene.model_surfaces)
        s.held.insert(s.held.end(), source.masks.begin(), source.masks.end());
    require(map_parallel_for(s.models.size(), workers,
                             [&](std::size_t m) {
                                 const auto &source = scene.model_surfaces[m];
                                 auto &model = s.models[m];
                                 for (const auto &skin : source.skins)
                                     if (skin.size() != source.triangles.size())
                                         throw std::runtime_error("Model surface \"" + source.model +
                                                                  "\" does not have 1 colour per triangle");
                                 s.skins[m] = source.skins;
                                 std::vector<Box> bounds(source.triangles.size());
                                 for (std::size_t i = 0; i < source.triangles.size(); ++i)
                                 {
                                     std::array<Vec3, 3> p;
                                     for (std::size_t k = 0; k < 3; ++k)
                                     {
                                         const auto &from = source.triangles[i][k];
                                         p[k] = {from[0], from[1], from[2]};
                                         bounds[i].add(p[k]);
                                     }
                                     model.triangles.push_back({p[0], minus(p[1], p[0]), minus(p[2], p[0])});
                                     model.box.add(bounds[i]);
                                 }
                                 model.tree.build(bounds);
                                 model.tree.widen();
                                 model.pairs.build(model.tree, model.triangles);
                                 auto &skins = s.skin_masks[m];
                                 skins.resize(source.skins.size());
                                 for (std::size_t k = 0; k < std::min(skins.size(), source.skin_masks.size()); ++k)
                                 {
                                     const auto &from = source.skin_masks[k];
                                     if (from.empty())
                                         continue;
                                     if (from.size() != source.triangles.size() ||
                                         source.uvs.size() != source.triangles.size())
                                         throw std::runtime_error("Model surface \"" + source.model +
                                                                  "\" does not have 1 mask per triangle");
                                     skins[k].resize(from.size());
                                     for (std::size_t i = 0; i < from.size(); ++i)
                                     {
                                         if (from[i] == CompileModelSurface::no_mask)
                                             continue;
                                         const auto &uv = source.uvs[i];
                                         const auto n = cross3(model.triangles[i].e1, model.triangles[i].e2);
                                         skins[k][i] = MaskedTriangle(*source.masks.at(from[i]),
                                                                      {{{uv[0][0], uv[0][1]},
                                                                        {uv[1][0], uv[1][1]},
                                                                        {uv[2][0], uv[2][1]}}},
                                                                      std::sqrt(dot3(n, n)) * .5);
                                     }
                                 }
                             }),
            workers);
    std::vector<Box> bounds;
    for (const auto &from : scene.model_instances)
    {
        if (from.model >= s.models.size())
            throw std::runtime_error("Placed model names a missing model surface");
        const auto &skins = s.skins[from.model];
        const auto &model = s.models[from.model];
        if (skins.empty() || model.triangles.empty() || !(from.scale > 0))
            continue;
        Placed prop;
        prop.model = from.model;
        const std::size_t skin = from.skin < skins.size() ? from.skin : 0; // the game draws skin 0 for an absent one
        prop.colors = &skins[skin];
        if (const auto &masked = s.skin_masks[from.model][skin]; !masked.empty())
            prop.masked = &masked;
        prop.at = from.origin;
        prop.axes = from.axes;
        prop.scale = from.scale;
        prop.tint = from.tint;
        Box box;
        for (unsigned corner = 0; corner < 8; ++corner)
            box.add(prop.world({corner & 1 ? model.box.high[0] : model.box.low[0],
                                corner & 2 ? model.box.high[1] : model.box.low[1],
                                corner & 4 ? model.box.high[2] : model.box.low[2]}));
        s.by_entity.emplace(from.entity, std::uint32_t(s.placed.size()));
        s.placed.push_back(prop);
        bounds.push_back(box);
        s.color = true;
    }
    s.placed_tree.build(bounds, workers);
    s.placed_tree.widen();
}
SurfaceLight::~SurfaceLight() = default;
bool SurfaceLight::has_color() const
{
    return state->color;
}
bool SurfaceLight::has_models() const
{
    return !state->placed.empty();
}
bool SurfaceLight::solved() const
{
    return state->solved;
}
std::size_t SurfaceLight::bounces() const
{
    return state->bounces;
}
std::size_t SurfaceLight::cells() const
{
    return state->world_cells;
}
namespace
{
// The kept state as bytes, value by value in the byte order of this PC, which is the one that reads them back.
struct KeptWriter
{
    std::vector<std::uint8_t> bytes;
    template <class T> void put(const T &value)
    {
        static_assert(std::is_arithmetic_v<T>);
        const auto from = reinterpret_cast<const std::uint8_t *>(&value);
        bytes.insert(bytes.end(), from, from + sizeof value);
    }
    void put(const Vec3 &value)
    {
        put(value.x);
        put(value.y);
        put(value.z);
    }
    // Rows that have no padding.
    template <class T> void rows(const std::vector<T> &values)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        put(std::uint64_t(values.size()));
        const auto from = reinterpret_cast<const std::uint8_t *>(values.data());
        bytes.insert(bytes.end(), from, from + values.size() * sizeof(T));
    }
};
struct KeptReader
{
    std::span<const std::uint8_t> bytes;
    static void need(bool fits)
    {
        if (!fits)
            throw std::runtime_error("Kept surface light does not fit this light");
    }
    template <class T> void take(T &value)
    {
        static_assert(std::is_arithmetic_v<T>);
        need(bytes.size() >= sizeof value);
        std::copy_n(bytes.data(), sizeof value, reinterpret_cast<std::uint8_t *>(&value));
        bytes = bytes.subspan(sizeof value);
    }
    void take(Vec3 &value)
    {
        take(value.x);
        take(value.y);
        take(value.z);
    }
    // A row count, which the bytes that are left can hold: nothing larger than the kept bytes is ever allocated.
    std::size_t count(std::size_t row_bytes)
    {
        std::uint64_t rows{};
        take(rows);
        need(rows <= bytes.size() / row_bytes);
        return std::size_t(rows);
    }
    template <class T> void rows(std::vector<T> &values)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        values.resize(count(sizeof(T)));
        std::copy_n(bytes.data(), values.size() * sizeof(T), reinterpret_cast<std::uint8_t *>(values.data()));
        bytes = bytes.subspan(values.size() * sizeof(T));
    }
};
// Bytes of 1 grid and the fewest bytes of 1 model and of 1 group, as kept() writes them.
constexpr std::size_t kept_grid_bytes = 8 * sizeof(double) + 3 * sizeof(std::uint32_t);
constexpr std::size_t kept_model_bytes = 2 * sizeof(std::uint64_t);
constexpr std::size_t kept_group_bytes = sizeof(std::uint64_t) + Group::points * sizeof(std::uint32_t) + 1;
// Members that the constructor makes from the scene: they are not kept, the light that takes the bytes back has them.
template <class... T> void made_by_constructor(const T &...) {}
// Members made from the shape when first asked for: not kept either.
template <class... T> void made_from_shape(const T &...) {}
}
// Every member of State, Grid, Model, Group and Placed is named here once. A member added to one of them stops this
// from compiling until it is named too: either as made by the constructor, or, when solve() leaves it, written here
// and read and checked in restore(). Without that a kept bake would hand back a light that is not the solved one.
std::vector<std::uint8_t> SurfaceLight::kept() const
{
    const auto &[id, world_tree, placed_tree, world, world_pairs, world_coverage, world_two_sided, world_mask,
                 world_masked, held, skin_masks, models, skins, placed, by_entity, color, grids, radiance, world_cells,
                 bounce_count, is_solved, cosine, sphere, tracer_scene] = *state;
    made_by_constructor(id, world_tree, placed_tree, world, world_pairs, world_coverage, world_two_sided, world_mask,
                        world_masked, held, skin_masks, skins, by_entity, color, cosine, sphere);
    // A copy of the shape, which solve() leaves as it is: the light that takes the bytes back makes its own.
    made_from_shape(tracer_scene);
    KeptWriter out;
    out.put(std::uint8_t(is_solved));
    out.put(std::uint64_t(world_cells));
    out.put(std::uint64_t(bounce_count));
    out.put(std::uint64_t(grids.size()));
    for (const auto &grid : grids)
    {
        const auto &[u, v, u0, v0, first, columns, rows] = grid;
        out.put(u);
        out.put(v);
        out.put(u0);
        out.put(v0);
        out.put(first);
        out.put(columns);
        out.put(rows);
    }
    out.put(std::uint64_t(models.size()));
    for (const auto &model : models)
    {
        const auto &[tree, triangles, pairs, group, groups, box] = model;
        made_by_constructor(tree, triangles, pairs, box);
        out.rows(group);
        out.put(std::uint64_t(groups.size()));
        for (const auto &part : groups)
        {
            const auto &[members, samples, two_sided] = part;
            out.rows(members);
            for (const auto sample : samples)
                out.put(sample);
            out.put(std::uint8_t(two_sided));
        }
    }
    out.put(std::uint64_t(placed.size()));
    for (const auto &prop : placed)
    {
        const auto &[model, first_cell, colors, masked, at, axes, scale, tint] = prop;
        made_by_constructor(model, colors, masked, at, axes, scale, tint);
        out.put(first_cell);
    }
    out.rows(radiance);
    return std::move(out.bytes);
}
bool SurfaceLight::restore(std::span<const std::uint8_t> bytes)
{
    auto &s = *state;
    try
    {
        // Read and checked in full before anything of the light changes. The checks are the ones solve() makes of
        // its own input, and what every reader of these members relies on.
        KeptReader in{bytes};
        std::uint8_t is_solved{}, flag{};
        std::uint64_t world_cells{}, bounce_count{};
        in.take(is_solved);
        in.take(world_cells);
        in.take(bounce_count);
        in.need(is_solved <= 1);
        std::vector<Grid> grids(in.count(kept_grid_bytes));
        for (auto &grid : grids)
        {
            in.take(grid.u);
            in.take(grid.v);
            in.take(grid.u0);
            in.take(grid.v0);
            in.take(grid.first);
            in.take(grid.columns);
            in.take(grid.rows);
            in.need(grid.first == none || (grid.columns && grid.rows && grid.first < world_cells &&
                                           std::uint64_t(grid.columns) * grid.rows <= world_cells - grid.first));
        }
        struct Groups
        {
            std::vector<std::uint32_t> group;
            std::vector<Group> groups;
        };
        std::vector<Groups> models(in.count(kept_model_bytes));
        in.need(models.size() == s.models.size());
        for (std::size_t m = 0; m < models.size(); ++m)
        {
            auto &model = models[m];
            const auto triangles = s.models[m].triangles.size();
            in.rows(model.group);
            model.groups.resize(in.count(kept_group_bytes));
            in.need(model.group.size() == (is_solved ? triangles : 0) && (is_solved || model.groups.empty()));
            for (const auto index : model.group)
                in.need(index < std::max<std::size_t>(model.groups.size(), 1));
            for (auto &part : model.groups)
            {
                in.rows(part.triangles);
                for (auto &sample : part.samples)
                    in.take(sample);
                in.take(flag);
                in.need(flag <= 1 && !part.triangles.empty());
                part.two_sided = flag != 0;
                for (const auto index : part.triangles)
                    in.need(index < triangles);
                for (const auto index : part.samples)
                    in.need(index < triangles);
            }
        }
        std::vector<std::uint32_t> first_cells(in.count(sizeof(std::uint32_t)));
        in.need(first_cells.size() == s.placed.size());
        std::uint64_t total = world_cells;
        for (std::size_t k = 0; k < first_cells.size(); ++k)
        {
            in.take(first_cells[k]);
            if (!is_solved)
            {
                in.need(first_cells[k] == none);
                continue;
            }
            // The numbers solve() gives: every placed model has its cells after the ones before it.
            const auto own_cells = models[s.placed[k].model].groups.size();
            in.need(first_cells[k] == total && total + own_cells < sky_ray);
            total += own_cells;
        }
        std::vector<std::array<float, 3>> radiance;
        in.rows(radiance);
        in.need(in.bytes.empty());
        if (is_solved)
            in.need(grids.size() == s.world.size() && radiance.size() == total);
        else
            in.need(grids.empty() && radiance.empty() && !world_cells && !bounce_count);
        s.grids = std::move(grids);
        s.world_cells = std::size_t(world_cells);
        s.bounces = std::size_t(bounce_count);
        for (std::size_t m = 0; m < models.size(); ++m)
        {
            s.models[m].group = std::move(models[m].group);
            s.models[m].groups = std::move(models[m].groups);
        }
        for (std::size_t k = 0; k < first_cells.size(); ++k)
            s.placed[k].first_cell = first_cells[k];
        s.radiance = std::move(radiance);
        s.solved = is_solved != 0;
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
std::size_t SurfaceLight::model_cells() const
{
    return state->radiance.size() - state->world_cells;
}
std::uint32_t SurfaceLight::instance(ObjectId entity) const
{
    const auto found = state->by_entity.find(entity);
    return found == state->by_entity.end() ? none : found->second;
}
SurfaceShape SurfaceLight::shape() const
{
    const auto &s = *state;
    SurfaceShape out;
    const auto tree = [](const Tree &from) {
        SurfaceShape::Tree to;
        to.nodes.reserve(from.nodes.size());
        for (const auto &node : from.nodes)
            to.nodes.push_back({{node.low[0], node.low[1], node.low[2]},
                                node.first,
                                {node.high[0], node.high[1], node.high[2]},
                                node.count});
        to.items = from.items;
        return to;
    };
    const auto triangles = [](const std::vector<Triangle> &from) {
        std::vector<SurfaceShape::Triangle> to;
        to.reserve(from.size());
        for (const auto &t : from)
            to.push_back({t.a, t.e1, t.e2});
        return to;
    };
    out.world_tree = tree(s.world_tree);
    out.placed_tree = tree(s.placed_tree);
    out.world = triangles(s.world);
    out.world_coverage = s.world_coverage;
    out.world_two_sided = s.world_two_sided;
    out.world_see_through.resize(s.world.size());
    for (std::uint32_t i = 0; i < s.world.size(); ++i)
        out.world_see_through[i] = s.world_mask_of(i) != nullptr;
    out.models.reserve(s.models.size());
    for (const auto &model : s.models)
        out.models.push_back({tree(model.tree), triangles(model.triangles)});
    // The colours of a skin go in once, however many placed models wear it.
    std::unordered_map<const std::vector<CompileSurfaceColor> *, std::uint32_t> first;
    out.placed.reserve(s.placed.size());
    for (const auto &prop : s.placed)
    {
        const auto [at, added] = first.try_emplace(prop.colors, std::uint32_t(out.colors.size()));
        if (added)
        {
            if (prop.colors->size() > (std::numeric_limits<std::uint32_t>::max)() - out.colors.size())
                throw std::runtime_error("Surface light has more model colours than it can number");
            out.colors.insert(out.colors.end(), prop.colors->begin(), prop.colors->end());
            for (std::size_t i = 0; i < prop.colors->size(); ++i)
                out.colors_see_through.push_back(prop.masked && (*prop.masked)[i].mask);
        }
        out.placed.push_back({prop.model, at->second, prop.at, prop.axes, prop.scale});
    }
    out.cosine.assign(s.cosine.begin(), s.cosine.end());
    out.sphere.assign(s.sphere.begin(), s.sphere.end());
    out.contact = contact;
    return out;
}
SurfaceLight::TracerScene &SurfaceLight::tracer_scene() const
{
    return state->tracer_scene;
}
SurfaceLight::RayFloats SurfaceLight::ray_floats(Vec3 origin, Vec3 direction)
{
    const Ray ray(origin, direction);
    alignas(16) float from[4], inverse[4];
    _mm_store_ps(from, ray.origin);
    _mm_store_ps(inverse, ray.inverse);
    return {{from[0], from[1], from[2]}, {inverse[0], inverse[1], inverse[2]}};
}
double SurfaceLight::open(Vec3 point, Vec3 direction, double distance, std::uint32_t own, bool from_inside,
                          LightRayWidth width) const
{
    return state->open(Ray(point, direction), distance, own, from_inside, width);
}
bool SurfaceLight::clear(Vec3 from, Vec3 to) const
{
    const auto &s = *state;
    const auto way = minus(to, from);
    const double distance = std::sqrt(dot3(way, way));
    if (!(distance > 2 * contact))
        return true;
    const Ray ray(from, times(way, 1 / distance));
    bool hit = false, near = false;
    const auto stands = [&](std::uint32_t i) {
        double t = 0;
        bool back = false;
        return meets(s.world[i], ray, t, back) && t > contact && t < distance - contact;
    };
    each_hit(s.world_tree, s.world_pairs, ray, distance, [&](std::uint32_t i, double t, bool) {
        if (!(t < distance - contact))
            return false;
        near = true;
        return hit = s.world_tree.entry(i, ray) <= distance;
    });
    if (near && !hit) // its box, by rounding, begins behind the end: walk() decides
        s.world_tree.walk(ray, distance, [&](std::uint32_t i) { return hit = stands(i); });
    return !hit;
}
Vec3 SurfaceLight::sky_shade(Vec3 point, Vec3 normal, std::span<const Vec3> sky, std::uint32_t own, double width,
                             std::span<const std::uint8_t> known) const
{
    const auto &s = *state;
    Vec3 sum{};
    const bool around = dot3(normal, normal) == 0;
    if (s.placed.empty() || sky.empty())
        return sum;
    const LightRayWidth wide{width, ray_spread(2 * std::numbers::pi, sky.size())};
    auto &seen = s.memory().sky;
    if (seen.size() < sky.size())
        seen.resize(sky.size());
    constexpr double far = std::numeric_limits<double>::infinity();
    for (std::size_t n = 0; n < sky.size(); ++n)
    {
        const auto &direction = sky[n];
        if (!around && dot3(normal, direction) <= 0)
            continue;
        // shade_none: no model holds anything back that way, or a solid of the world hides the sky there.
        const std::uint8_t found = n < known.size() ? known[n] : std::uint8_t(shade_unknown);
        if (found == shade_none)
            continue;
        // shade_full: open() ends at a model that lets nothing through, and no surface of the world is in the way.
        if (found == shade_full)
        {
            sum = along(sum, direction, 1);
            continue;
        }
        const bool world_known = found == shade_open; // no surface of the world is in the way
        // What blocked this direction last time is tried first. A solid of the world means it adds nothing, an
        // opaque model that the models hold all of it back. The result does not depend on what is remembered.
        auto &last = seen[n];
        const Ray ray(point, direction);
        double t = 0;
        bool back = false;
        double through = 1; // of the world's own see-through surfaces
        const auto world_blocks = [&](std::uint32_t i) { return meets(s.world[i], ray, t, back) && t > contact; };
        // Whether the world hides the sky that way. Only a solid is remembered; see-through surfaces set through.
        const auto world_walk = [&] {
            last.triangle = none;
            bool crossed = false;
            each_hit(s.world_tree, s.world_pairs, ray, far, [&](std::uint32_t i, double, bool) {
                if (s.world_tree.entry(i, ray) == far)
                    return false;
                if (s.world_mask_of(i))
                {
                    crossed = true;
                    return false;
                }
                last.triangle = i;
                return true;
            });
            last.world_open = last.triangle == none && !crossed;
            if (last.triangle != none || !crossed)
                return last.triangle != none;
            s.world_tree.walk(ray, far, [&](std::uint32_t i) { // the shares multiply in the order of walk()
                if (!world_blocks(i))
                    return false;
                const auto *masked = s.world_mask_of(i);
                through *= masked ? 1 - stopped(*masked, s.world[i], ray, wide.at(t)) : 0;
                return through < least_light_passed;
            });
            return through < least_light_passed;
        };
        if (!world_known && last.triangle != none && world_blocks(last.triangle) && s.world_tree.entry(last.triangle, ray) != far)
            continue;
        const bool world_first = !world_known && !last.world_open;
        if (world_first && world_walk())
            continue;
        const auto still_opaque = [&] {
            const auto k = last.instance;
            if (k == none || k == own)
                return false;
            const auto &prop = s.placed[k];
            const auto &model = s.models[prop.model];
            const Ray inner(prop.local(point), prop.local_direction(direction));
            return meets(model.triangles[last.part], inner, t, back) && t > contact &&
                   !(around && back && !(*prop.colors)[last.part].two_sided) && s.placed_tree.entry(k, ray) != far &&
                   model.tree.entry(last.part, inner) != far;
        };
        const double shade = still_opaque() ? 1 : 1 - s.open(ray, far, own, around, wide, &last);
        if (shade > 0 && (world_known || world_first || !world_walk()))
            sum = along(sum, direction, shade * through);
    }
    return times(sum, 2 / double(sky.size()));
}
bool SurfaceLight::inside(Vec3 point, std::span<const std::uint8_t> known) const
{
    const auto &s = *state;
    std::size_t behind = 0;
    for (std::size_t k = 0; k < directions; ++k)
    {
        if (k < known.size() && known[k] != side_unknown)
        {
            behind += known[k] == side_behind;
            continue;
        }
        const auto &direction = s.sphere[k];
        const Ray ray(point, direction);
        Nearest best;
        std::uint32_t surface = none;
        bool from_behind = false;
        each_hit(s.world_tree, s.world_pairs, ray, best.limit, [&](std::uint32_t i, double t, bool back) {
            const double entry = s.world_tree.entry(i, ray);
            if (entry != std::numeric_limits<double>::infinity() &&
                best.take(t, entry, [&] { return s.world_tree.before(i, surface, ray); }))
            {
                surface = i;
                from_behind = back && !s.world_two_sided[i];
            }
            return false;
        });
        if (!best.settled())
        {
            double nearest = std::numeric_limits<double>::infinity();
            from_behind = false;
            s.world_tree.walk(ray, nearest, [&](std::uint32_t i) {
                double t = 0;
                bool back = false;
                if (meets(s.world[i], ray, t, back) && t > contact && t < nearest)
                {
                    nearest = t;
                    from_behind = back && !s.world_two_sided[i];
                }
                return false;
            });
        }
        behind += from_behind;
    }
    return behind * 2 > directions;
}
SurfaceLight::Traced SurfaceLight::trace_shares(std::size_t items, const Tracer &tracer,
                                                const ParallelOptions &workers, const ListRays &list,
                                                const UseRays &finish, const Alone &alone)
{
    constexpr std::size_t batch = 64; // things a worker takes at a time, as in solve()
    const auto each = [&](std::size_t first, std::size_t last, const std::function<void(std::size_t)> &thing) {
        require(map_parallel_for((last - first + batch - 1) / batch, workers,
                                 [&](std::size_t b) {
                                     for (auto i = first + b * batch; i < std::min(last, first + (b + 1) * batch); ++i)
                                         thing(i);
                                 }),
                workers);
    };
    Traced out;
    if (!tracer || !items)
    {
        each(0, items, alone);
        out.alone = items;
        return out;
    }
    struct Share
    {
        std::size_t first{}, count{};
        std::vector<SurfaceRay> rays;
        std::vector<Met> met;
    };
    const std::size_t most = std::max<std::size_t>(
        1, std::min(tracer.rays, workers.memory_budget_bytes / 8 / (sizeof(SurfaceRay) + sizeof(Met))) / directions);
    // 1 round of the workers: less is done sooner than a tracer is asked.
    const std::size_t least = std::min(
        most, batch * (workers.workers ? std::min(workers.workers, map_available_cpus()) : map_available_cpus()));
    std::size_t back = items; // the things from here on are done alone
    std::size_t size = least; // of a share; grows while the tracer gets faster by it
    bool growing = true;
    int timed = 0;                             // shares of this size
    double smaller = 0, fastest = 0;           // things a second: the best share of half this size, of this size
    double tracer_rate = 0;                    // of the last share
    double alone_seconds = 0, alone_items = 0; // what the workers did beside the tracer
    // The things the tracer gets next, or 0 when the workers are done with the rest sooner than it would be.
    const auto next_count = [&](std::size_t first) {
        const std::size_t left = back - first;
        double fits = double(left) / 2; // nothing measured yet: as if both were equally fast
        if (tracer_rate > 0 && alone_seconds > 0 && alone_items > 0)
            fits = double(left) * tracer_rate / (tracer_rate + alone_items / alone_seconds);
        const auto count = std::min(size, std::size_t(fits));
        return count < least ? std::size_t{} : count;
    };
    const auto fill = [&](Share &share, std::size_t first, std::size_t count) {
        share.first = first;
        share.count = count;
        const std::size_t rays = count * directions;
        if (share.rays.size() < rays)
        {
            share.rays = {}; // nothing of the last share is needed: do not move it
            share.met = {};
            share.rays.resize(rays);
            share.met.resize(rays);
        }
        each(0, count, [&](std::size_t i) {
            std::fill_n(share.met.data() + i * directions, directions, Met{});
            list(first + i, std::span<SurfaceRay>(share.rays.data() + i * directions, directions));
        });
    };
    Share shares[2];
    TracerCall call; // after the shares: it ends before they do
    const auto send = [&](Share &share) {
        call.start([&tracer, &share] {
            const std::size_t rays = share.count * directions;
            return tracer.trace(std::span<const SurfaceRay>(share.rays.data(), rays),
                                std::span<Met>(share.met.data(), rays));
        });
    };
    const std::size_t start = next_count(0);
    if (!start)
    {
        each(0, items, alone);
        out.alone = items;
        return out;
    }
    std::size_t at = 0;
    fill(shares[0], 0, start);
    send(shares[0]);
    for (;;)
    {
        auto &current = shares[at], &ahead = shares[at ^ 1];
        std::size_t listed = current.first + current.count; // the things before it are with the tracer or finished
        const std::size_t next = next_count(listed);
        const bool more = next != 0;
        if (more)
        {
            fill(ahead, listed, next);
            listed += ahead.count;
        }
        // The tracer is still busy: the workers do things from the back without it, 1 at a time, until it is done.
        while (!call.ready() && listed < back)
        {
            std::atomic_size_t edge{back};
            const auto began = std::chrono::steady_clock::now();
            require(map_parallel_for(std::min(back - listed, most), workers,
                                     [&](std::size_t) {
                                         if (!call.ready())
                                             alone(edge.fetch_sub(1) - 1);
                                     }),
                    workers);
            alone_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
            alone_items += double(back - edge.load());
            out.alone += back - edge.load();
            back = edge.load();
        }
        if (!call.get())
        {
            // It answers nothing (any more): the things with it, listed and left are done without it.
            each(current.first, back, alone);
            out.alone += back - current.first;
            break;
        }
        if (call.seconds() > 0)
        {
            tracer_rate = double(current.count) / call.seconds();
            // 1 share says little: the first waits for the adapter, and any can meet a busy one. A size that is not a
            // tenth faster than half of it is the last, as twice the rays would only take twice the memory.
            if (growing && current.count == size)
            {
                fastest = std::max(fastest, tracer_rate);
                if (++timed == 2)
                {
                    growing = size < most && fastest > smaller * 1.1;
                    if (growing)
                    {
                        size = std::min(most, size * 2);
                        smaller = std::exchange(fastest, 0);
                        timed = 0;
                    }
                }
            }
        }
        if (more)
            send(ahead);
        each(0, current.count, [&](std::size_t i) {
            finish(current.first + i, std::span<const SurfaceRay>(current.rays.data() + i * directions, directions),
                   std::span<const Met>(current.met.data() + i * directions, directions));
        });
        out.through += current.count;
        if (!more)
        {
            each(listed, back, alone);
            out.alone += back - listed;
            break;
        }
        at ^= 1;
    }
    return out;
}
void SurfaceLight::solve(std::vector<Grid> grids, std::vector<Cell> cells, const Direct &direct, const Color &sky,
                         double unit, double smallest, const ParallelOptions &workers, const Tracer &tracer)
{
    auto &s = *state;
    if (grids.size() != s.world.size())
        throw std::runtime_error("Surface light needs 1 grid per world triangle");
    for (const auto &grid : grids)
        if (grid.first != none && (!grid.columns || !grid.rows || grid.first >= cells.size() ||
                                   std::uint64_t(grid.columns) * grid.rows > cells.size() - grid.first))
            throw std::runtime_error("Surface light grid names missing cells");
    s.grids = std::move(grids);
    s.world_cells = cells.size();
    // Model triangles that lie near each other and face the same way share a light value.
    require(map_parallel_for(s.models.size(), workers,
                             [&](std::size_t m) {
                                 auto &model = s.models[m];
                                 model.groups.clear();
                                 model.group.assign(model.triangles.size(), 0);
                                 if (s.skins[m].empty())
                                     return;
                                 std::map<std::array<std::int64_t, 4>, std::uint32_t> known;
                                 for (std::size_t i = 0; i < model.triangles.size(); ++i)
                                 {
                                     const auto &t = model.triangles[i];
                                     const auto n = cross3(t.e1, t.e2);
                                     const double v[3]{n.x, n.y, n.z};
                                     int axis = 0;
                                     for (int k = 1; k < 3; ++k)
                                         if (std::abs(v[k]) > std::abs(v[axis]))
                                             axis = k;
                                     const bool two_sided = s.skins[m].front()[i].two_sided;
                                     const auto center = along(along(t.a, t.e1, 1. / 3), t.e2, 1. / 3);
                                     const auto cell = [&](double p) { return std::int64_t(std::floor(p / unit)); };
                                     const auto [at, added] = known.try_emplace(
                                         {cell(center.x), cell(center.y), cell(center.z),
                                          axis * 3 + (two_sided ? 2 : v[axis] < 0 ? 1 : 0)},
                                         std::uint32_t(model.groups.size()));
                                     if (added)
                                     {
                                         model.groups.emplace_back();
                                         model.groups.back().two_sided = two_sided;
                                     }
                                     model.group[i] = at->second;
                                     model.groups[at->second].triangles.push_back(std::uint32_t(i));
                                 }
                                 for (auto &group : model.groups)
                                 {
                                     double total = 0;
                                     const auto area = [&](std::uint32_t i) {
                                         const auto n = cross3(model.triangles[i].e1, model.triangles[i].e2);
                                         return std::sqrt(dot3(n, n));
                                     };
                                     for (const auto i : group.triangles)
                                         total += area(i);
                                     double sum = 0;
                                     std::size_t k = 0;
                                     group.samples.fill(group.triangles.back());
                                     for (const auto i : group.triangles)
                                     {
                                         sum += area(i);
                                         while (k < Group::points && sum >= total * (double(k) + .5) / Group::points)
                                             group.samples[k++] = i;
                                     }
                                 }
                             }),
            workers);
    std::size_t total = cells.size();
    for (auto &prop : s.placed)
    {
        if (total + s.models[prop.model].groups.size() >= sky_ray)
            throw std::runtime_error("Surface light has more cells than it can number");
        prop.first_cell = std::uint32_t(total);
        total += s.models[prop.model].groups.size();
    }
    std::vector<ModelCell> model_cells(total - cells.size());
    std::vector<std::array<float, 3>> albedo(total), light(total);
    for (std::size_t i = 0; i < cells.size(); ++i)
    {
        albedo[i] = cells[i].albedo;
        light[i] = cells[i].direct;
    }
    require(map_parallel_for(s.placed.size(), workers,
                             [&](std::size_t k) {
                                 const auto &prop = s.placed[k];
                                 const auto &model = s.models[prop.model];
                                 for (std::size_t g = 0; g < model.groups.size(); ++g)
                                 {
                                     const auto &group = model.groups[g];
                                     const auto index = prop.first_cell + g;
                                     auto &cell = model_cells[index - cells.size()];
                                     cell.two_sided = group.two_sided;
                                     double sum = 0;
                                     Color mean{}, received{};
                                     for (const auto i : group.triangles)
                                     {
                                         const auto n = cross3(model.triangles[i].e1, model.triangles[i].e2);
                                         const double area = std::sqrt(dot3(n, n)) * (*prop.colors)[i].coverage;
                                         sum += area;
                                         for (int c = 0; c < 3; ++c)
                                             mean[c] += area * (*prop.colors)[i].albedo[c];
                                     }
                                     for (int c = 0; c < 3; ++c)
                                         albedo[index][c] = float(sum > 0 ? mean[c] / sum * prop.tint[c] : 0);
                                     for (std::size_t p = 0; p < Group::points; ++p)
                                     {
                                         const auto &t = model.triangles[group.samples[p]];
                                         auto n = prop.turn(cross3(t.e1, t.e2));
                                         const double l = std::sqrt(dot3(n, n));
                                         n = l > 0 ? times(n, 1 / l) : Vec3{0, 0, 1};
                                         cell.normal[p] = n;
                                         cell.point[p] =
                                             along(prop.world(along(along(t.a, t.e1, 1. / 3), t.e2, 1. / 3)), n,
                                                   surface_lift);
                                         const auto got = direct(cell.point[p], n, group.two_sided);
                                         for (int c = 0; c < 3; ++c)
                                             received[c] += got[c] / Group::points;
                                     }
                                     for (int c = 0; c < 3; ++c)
                                         light[index][c] = float(received[c]);
                                 }
                             }),
            workers);
    // What each ray of each cell meets never changes between bounces: kept when memory allows, else traced again.
    const auto cell_rays = [&](std::size_t index, SurfaceRay *out) {
        const double turn = 2 * std::numbers::pi * chance(std::uint32_t(index), 1, 2), co = std::cos(turn),
                     si = std::sin(turn);
        const ModelCell *model = index < cells.size() ? nullptr : &model_cells[index - cells.size()];
        std::array<std::array<Vec3, 2>, Group::points> frames;
        if (model)
            for (std::size_t p = 0; p < Group::points; ++p)
                frames[p] = State::frame(model->normal[p]);
        else
            frames[0] = State::frame(cells[index].normal);
        for (std::size_t k = 0; k < directions; ++k)
        {
            const auto &d = s.cosine[k];
            const Vec3 turned{d.x * co - d.y * si, d.x * si + d.y * co, d.z};
            Vec3 from, way;
            if (model)
            {
                const auto p = k % Group::points;
                way = State::aim(frames[p], model->normal[p], turned);
                from = model->point[p];
                if (model->two_sided && (k / Group::points) % 2)
                {
                    from = along(from, model->normal[p], -2 * surface_lift);
                    way = times(way, -1);
                }
            }
            else
            {
                way = State::aim(frames[0], cells[index].normal, turned);
                from = cells[index].point;
            }
            out[k] = {from, way, std::uint32_t(k), none, false};
        }
    };
    // What the listed rays of a cell meet. met: what a tracer found for them, or null; a ray it does not name, or
    // names wrongly, is traced here, so out does not depend on it.
    const auto trace_listed = [&](std::uint32_t *out, const SurfaceRay *rays, const Met *met) {
        const double spread = ray_spread(2 * std::numbers::pi, directions);
        for (std::size_t k = 0; k < directions; ++k)
        {
            const auto &ray = rays[k];
            State::Hit hit;
            if (!met || !s.known(met[k], ray.from, ray.direction, ray.number, ray.own, ray.cull, hit))
                hit = s.closest(ray.from, ray.direction, ray.number, ray.own, ray.cull, spread);
            out[k] = hit.cell;
            // The engine's sky lights from above the horizon only.
            if (out[k] == sky_ray && ray.direction.z <= 0)
                out[k] = none;
        }
    };
    const auto trace = [&](std::size_t index, std::uint32_t *out) {
        std::array<SurfaceRay, directions> rays;
        cell_rays(index, rays.data());
        trace_listed(out, rays.data(), nullptr);
    };
    constexpr std::size_t batch = 64;
    const std::size_t batches = (total + batch - 1) / batch;
    const bool keep = total <= workers.memory_budget_bytes / 2 / (directions * sizeof(std::uint32_t));
    std::vector<std::uint32_t> kept(keep ? total * directions : 0);
    // With a tracer the rays of the kept cells go through it before the first bounce. What it does not prove, and the
    // cells the workers take meanwhile, are traced here as without one.
    const bool traced = tracer && keep;
    if (traced)
        trace_shares(
            total, tracer, workers, [&](std::size_t cell, std::span<SurfaceRay> rays) { cell_rays(cell, rays.data()); },
            [&](std::size_t cell, std::span<const SurfaceRay> rays, std::span<const Met> met) {
                trace_listed(&kept[cell * directions], rays.data(), met.data());
            },
            [&](std::size_t cell) { trace(cell, &kept[cell * directions]); });
    s.radiance.assign(total, {});
    std::vector<std::array<float, 3>> next(total);
    for (std::size_t i = 0; i < total; ++i)
        for (int c = 0; c < 3; ++c)
            s.radiance[i][c] = albedo[i][c] * light[i][c];
    std::vector<double> change(batches);
    for (s.bounces = 0;;)
    {
        require(map_parallel_for(batches, workers,
                                 [&](std::size_t b) {
                                     std::array<std::uint32_t, directions> own;
                                     change[b] = 0;
                                     for (auto i = b * batch; i < std::min(total, (b + 1) * batch); ++i)
                                     {
                                         auto *met = keep ? &kept[i * directions] : own.data();
                                         if (!keep || (!s.bounces && !traced))
                                             trace(i, met);
                                         Color sum{};
                                         std::size_t valid = 0;
                                         for (std::size_t k = 0; k < directions; ++k)
                                         {
                                             if (met[k] == inside_ray)
                                                 continue;
                                             ++valid;
                                             if (met[k] == none)
                                                 continue;
                                             for (int c = 0; c < 3; ++c)
                                                 sum[c] += met[k] == sky_ray ? sky[c] : s.radiance[met[k]][c];
                                         }
                                         for (int c = 0; c < 3; ++c)
                                         {
                                             const double got = valid ? sum[c] / double(valid) : 0;
                                             next[i][c] = albedo[i][c] * float(light[i][c] + got);
                                             change[b] = std::max(change[b],
                                                                  double(std::abs(next[i][c] - s.radiance[i][c])));
                                         }
                                     }
                                 }),
                workers);
        s.radiance.swap(next);
        ++s.bounces;
        if (*std::max_element(change.begin(), change.end()) < smallest)
            break;
    }
    s.solved = true;
}
SurfaceLight::Gathered SurfaceLight::gather(Vec3 point, Vec3 normal) const
{
    return gather(point, normal, {});
}
void SurfaceLight::gather_rays(Vec3 point, Vec3 normal, std::span<SurfaceRay> rays) const
{
    const auto &s = *state;
    if (rays.size() != directions)
        throw std::runtime_error("Surface light gather has 1 ray per direction");
    const auto frame = State::frame(normal);
    for (std::size_t k = 0; k < directions; ++k)
        rays[k] = {point, State::aim(frame, normal, s.cosine[k]), std::uint32_t(k), none, false};
}
SurfaceLight::Gathered SurfaceLight::gather(Vec3 point, Vec3 normal, std::span<const Met> met) const
{
    const auto &s = *state;
    Gathered out;
    const auto frame = State::frame(normal);
    const double spread = ray_spread(2 * std::numbers::pi, directions);
    std::size_t valid = 0;
    for (std::size_t k = 0; k < directions; ++k)
    {
        const auto way = State::aim(frame, normal, s.cosine[k]);
        State::Hit hit;
        if (k >= met.size() || !s.known(met[k], point, way, std::uint32_t(k), none, false, hit))
            hit = s.closest(point, way, std::uint32_t(k), none, false, spread);
        if (hit.cell == inside_ray)
            continue;
        ++valid;
        if (hit.cell == sky_ray)
            continue;
        out.nearness += 1 / hit.distance;
        if (hit.cell != none)
            for (int c = 0; c < 3; ++c)
                out.light[c] += s.radiance[hit.cell][c];
    }
    out.inside = valid * 2 < directions;
    if (valid)
    {
        out.nearness /= double(valid);
        for (auto &c : out.light)
            c /= double(valid);
    }
    return out;
}
SurfaceLight::Gathered SurfaceLight::all_around(Vec3 point, std::uint32_t own, std::span<const Met> met) const
{
    return around(point, own, false, met, {}, false).light;
}
SurfaceLight::Around SurfaceLight::around(Vec3 point, std::uint32_t own, bool stop_in_solid, std::span<const Met> met,
                                          std::span<const std::uint8_t> known) const
{
    return around(point, own, stop_in_solid, met, known, true);
}
SurfaceLight::Around SurfaceLight::around(Vec3 point, std::uint32_t own, bool stop_in_solid, std::span<const Met> met,
                                          std::span<const std::uint8_t> known, bool sides) const
{
    const auto &s = *state;
    const double spread = ray_spread(4 * std::numbers::pi, directions);
    Around result;
    auto &out = result.light;
    std::size_t valid = 0, behind = 0;
    const auto side_known = [&](std::size_t k) { return k < known.size() && known[k] != side_unknown; };
    if (sides)
        for (std::size_t k = 0; k < directions; ++k)
            behind += side_known(k) && known[k] == side_behind;
    if (stop_in_solid && behind * 2 > directions)
    {
        result.in_solid = true;
        return result;
    }
    for (std::size_t k = 0; k < directions; ++k)
    {
        const auto &d = s.sphere[k];
        const bool ask_side = sides && !side_known(k);
        bool solid = false;
        State::Hit hit;
        // A surface met first does not tell the side: one that let the ray through can be nearer.
        if (ask_side || k >= met.size() || !s.known(met[k], point, d, std::uint32_t(k), own, true, hit))
            hit = s.closest(point, d, std::uint32_t(k), own, true, spread, ask_side ? &solid : nullptr);
        behind += solid;
        if (stop_in_solid && behind * 2 > directions)
        {
            result.in_solid = true;
            return result;
        }
        if (hit.cell == inside_ray)
            continue;
        ++valid;
        if (hit.cell == sky_ray || hit.cell == none)
            continue;
        for (int c = 0; c < 3; ++c)
        {
            // First 2 Legendre bands of max(0, N.L), as for lamps; 4 / rays is the solid angle over pi.
            const double energy = 4 * double(s.radiance[hit.cell][c]);
            out.bands[c][0] += .5 * energy * d.x;
            out.bands[c][1] += .5 * energy * d.y;
            out.bands[c][2] += .5 * energy * d.z;
            out.bands[c][3] += .25 * energy;
        }
    }
    result.in_solid = behind * 2 > directions;
    result.complete = true;
    out.inside = valid * 2 < directions;
    if (valid)
        for (auto &channel : out.bands)
            for (auto &value : channel)
                value /= double(valid);
    return result;
}
}
