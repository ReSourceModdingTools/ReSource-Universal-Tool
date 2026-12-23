#pragma once
#include "formats/map_document.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rsr::map::portal
{
using U = std::uint32_t;
constexpr U none = UINT32_MAX;
struct Box
{
    float lo[3];
    U children;
    float hi[3];
    U objects;
    bool contains(Vec3 v, double pad = 0) const
    {
        return v.x >= lo[0] - pad && v.y >= lo[1] - pad && v.z >= lo[2] - pad && v.x <= hi[0] + pad &&
               v.y <= hi[1] + pad && v.z <= hi[2] + pad;
    }
};
struct Plane
{
    Vec3 n;
    double d;
};
struct Split
{
    U plane, child;
};
struct Opening
{
    U first, count, to;
    Plane inward;
    bool oriented;
};
struct Cell
{
    Box bounds;
    bool special{};
    std::vector<Opening> doors;
    std::vector<std::pair<U, std::uint64_t>> words;
};
struct Data
{
    std::vector<Plane> planes;
    std::vector<Split> tree;
    std::vector<Cell> cells;
    std::vector<Vec3> vertices;
    std::vector<Box> bounds;
    std::vector<U> object;
    U meshEnd{};
    U lookup(ObjectId id) const { return id < object.size() ? object[id] : none; }
    U leaf(Vec3 eye, double tolerance) const
    {
        U index = 0;
        for (;;)
        {
            auto [plane, child] = tree[index];
            if (plane == none)
                return child;
            const auto &p = planes[plane];
            const double side = dot(eye, p.n) - p.d;
            if (std::abs(side) < tolerance)
                return none;
            index = child + (side < 0);
        }
    }
    U locate(Vec3 eye) const
    {
        const U index = leaf(eye, .25);
        if (index == none)
            return none;
        const auto &c = cells[index];
        return !c.special && !c.doors.empty() && c.bounds.contains(eye) ? index : none;
    }
};
struct View
{
    Vec3 eye, forward, right, up;
    double horizontal, vertical;
};
struct Mask
{
    std::shared_ptr<const Data> data;
    View view{};
    U origin = none, visible = 0;
    std::vector<std::uint64_t> cells, objects;
    static constexpr double drift = 32;
    bool accepts(const Data *source, const View &current) const
    {
        if (!source || source != data.get() || origin == none || current.horizontal != view.horizontal ||
            current.vertical != view.vertical || length(current.eye - view.eye) > drift ||
            source->locate(current.eye) != origin)
            return false;
        // Test all four corners of the new frustum against the padded one.
        for (double x : {-1., 1.})
            for (double y : {-1., 1.})
            {
                Vec3 ray =
                    current.forward + current.right * (x / current.horizontal) + current.up * (y / current.vertical);
                double z = dot(ray, view.forward);
                if (!(z >= .9 * view.horizontal * std::abs(dot(ray, view.right)) &&
                      z >= .9 * view.vertical * std::abs(dot(ray, view.up))))
                    return false;
            }
        return true;
    }
    bool hidden(U id) const
    {
        return origin != none && id / 64 < objects.size() && !(objects[id / 64] & (1ull << (id % 64)));
    }

    // All vectors in the clipper are eye relative. Expand each half-space
    // for the possible displacement of the eye before the worker list is used.
    struct Cone
    {
        Vec3 n[16];
        U count;
    };
    // Keep the clipper arithmetic inline even in the non-LTCG editor build.
    static double product(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Vec3 add_scaled(Vec3 a, Vec3 b, double t) { return {a.x + b.x * t, a.y + b.y * t, a.z + b.z * t}; }
    static Vec3 edge(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
    static int clip(const Data &d, const Opening &door, Vec3 eye, const Cone &cone, Cone &next)
    {
        std::array<Vec3, 32> a, b;
        Vec3 *in = a.data(), *out = b.data();
        U size = door.count;
        for (U j = 0; j < size; ++j)
            in[j] = add_scaled(d.vertices[door.first + j], eye, -1);
        for (U k = 0; k < cone.count; ++k)
        {
            U count = 0;
            Vec3 prev = in[size - 1];
            double last = product(prev, cone.n[k]) + drift + .25;
            for (U j = 0; j < size; ++j)
            {
                const Vec3 point = in[j];
                const double dist = product(point, cone.n[k]) + drift + .25;
                if (count > 29)
                    return -1;
                if ((last < 0) != (dist < 0))
                    out[count++] = add_scaled(prev, add_scaled(point, prev, -1), last / (last - dist));
                if (dist >= 0)
                    out[count++] = point;
                prev = point;
                last = dist;
            }
            if (!count)
                return 0;
            std::swap(in, out);
            size = count;
        }
        // Tilt each supporting plane outward until every clipped vertex
        // is at least drift away. Then every ray from any allowed eye position through
        // this opening has nonnegative slope against that plane.
        const double depth = product(door.inward.n, eye) - door.inward.d;
        if (!door.oriented || depth <= drift + 1 || size < 3 || size > 16)
        {
            next = cone;
            return 1;
        }
        next.count = 0;
        for (U j = 0; j < size; ++j)
        {
            Vec3 n = edge(in[j], in[(j + 1) % size]);
            const double len = std::sqrt(product(n, n));
            if (len < 1e-6)
                continue;
            n = add_scaled({}, n, 1 / len);
            double low = 0, high = 0;
            for (U m = 0; m < size; ++m)
            {
                const double side = product(n, in[m]);
                low = std::min(low, side);
                high = std::max(high, side);
            }
            if (high < -low)
            {
                n = add_scaled({}, n, -1);
                low = -high;
            }
            n = add_scaled(n, door.inward.n, -(drift + .5 - low) / (depth - drift - .5));
            const double scale = std::sqrt(product(n, n));
            if (scale > 1e-6)
                next.n[next.count++] = add_scaled({}, n, 1 / scale);
        }
        if (next.count < 3)
            next = cone;
        return 1;
    }
    void compute(std::shared_ptr<const Data> source, View camera)
    {
        data = std::move(source);
        view = camera;
        visible = 0;
        origin = none;
        if (!data || !(view.horizontal > 0 && view.vertical > 0))
            return;
        const auto &d = *data;
        const U start = d.locate(view.eye);
        if (start == none)
            return;
        cells.assign((d.cells.size() + 63) / 64, 0);
        objects.assign((d.bounds.size() + 63) / 64, 0);
        std::vector<unsigned char> path(d.cells.size()), visits(d.cells.size());
        Vec3 r = view.right * (.9 * view.horizontal), u = view.up * (.9 * view.vertical), f = view.forward;
        Cone root{{normalized(f + r), normalized(f - r), normalized(f + u), normalized(f - u)}, 4};
        std::vector<U> broad;
        U work = 12000;
        auto visit = [&](auto &&self, U index, const Cone &cone, U depth) -> bool {
            // On repeated paths, process one superset of every remaining
            // aperture instead of discarding paths or exhausting the stack.
            if (depth && (depth >= 24 || ++visits[index] >= 3))
            {
                visits[index] = 3;
                broad.push_back(index);
                return true;
            }
            if (!depth)
                visits[index] = 3;
            const auto &cell = d.cells[index];
            auto &word = cells[index / 64];
            const auto bit = 1ull << (index % 64);
            if (!(word & bit))
            {
                word |= bit;
                ++visible;
                for (auto [at, bits] : cell.words)
                    objects[at] |= bits;
            }
            path[index] = 1;
            for (const auto &door : cell.doors)
            {
                if (!work--)
                    return false;
                if (visits[door.to] >= 3 || path[door.to] ||
                    (door.oriented && product(door.inward.n, view.eye) - door.inward.d < -drift - .25))
                    continue;
                Cone next{};
                int status = clip(d, door, view.eye, cone, next);
                if (status < 0 || (status && !self(self, door.to, next, depth + 1)))
                    return false;
            }
            path[index] = 0;
            return true;
        };
        if (!visit(visit, start, root, 0))
            return;
        for (std::size_t i = 0; i < broad.size(); ++i)
            if (!visit(visit, broad[i], root, 0))
                return;
        origin = start;
    }
};
}
