// S3 CPU sorted-list reference (list build and heap sort).
// Source/layout credits: r-ex/RSX, r-ex/rexx and rika; local float RGBA convention.
#pragma once
#include <foundation/core/render/preview/particle_billboard.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
namespace EfctSortedAlpha
{
using Vec3 = EfctPreviewGeometry::Vec3;
struct Bounds
{
    Vec3 minimum{}, maximum{};
    bool valid = false;
};
inline void Need(bool b, const char *why)
{
    if (!b)
        throw std::runtime_error(why);
}
inline void Validate(const Bounds &b)
{
    if (!b.valid)
        return;
    for (size_t a = 0; a < 3; ++a)
        Need(std::isfinite(b.minimum[a]) && std::isfinite(b.maximum[a]) && b.minimum[a] <= b.maximum[a],
             "Invalid native collection bounds");
}
inline void Merge(Bounds &parent, const Bounds &child)
{
    Validate(child);
    if (!child.valid)
        return;
    if (!parent.valid)
    {
        parent = child;
        return;
    }
    for (size_t a = 0; a < 3; ++a)
    {
        parent.minimum[a] = std::min(parent.minimum[a], child.minimum[a]);
        parent.maximum[a] = std::max(parent.maximum[a], child.maximum[a]);
    }
}
template <class Particles>
inline Bounds CollectionBounds(const Particles &particles, const Vec3 &offsetMin, const Vec3 &offsetMax)
{
    Bounds b;
    if (particles.empty())
        return b;
    b.valid = true;
    b.minimum = b.maximum = particles.front().center;
    for (const auto &p : particles)
        for (size_t a = 0; a < 3; ++a)
        {
            Need(std::isfinite(p.center[a]), "Nonfinite native collection position");
            b.minimum[a] = std::min(b.minimum[a], p.center[a]);
            b.maximum[a] = std::max(b.maximum[a], p.center[a]);
        }
    for (size_t a = 0; a < 3; ++a)
    {
        Need(std::isfinite(offsetMin[a]) && std::isfinite(offsetMax[a]) && offsetMin[a] <= offsetMax[a],
             "Invalid native bounds offsets");
        b.minimum[a] += offsetMin[a];
        b.maximum[a] += offsetMax[a];
    }
    Validate(b);
    return b;
}
inline bool ContainsPreviewEye(const Bounds &source, const Vec3 &previewEye)
{
    Validate(source);
    for (float x : previewEye)
        Need(std::isfinite(x), "Invalid sorted sprite eye");
    if (!source.valid)
        return false;
    const Vec3 eye{previewEye[0], previewEye[2], previewEye[1]};
    for (size_t a = 0; a < 3; ++a)
        if (eye[a] < source.minimum[a] || eye[a] > source.maximum[a])
            return false;
    return true;
}
// Literal native max-heap hole descent/upward insertion; ties select the right
// child. Preserve this unstable ordering instead of substituting stable_sort.
template <class Item> inline void NativeAscending(std::vector<Item> &v)
{
    const auto sift = [&](size_t top, size_t count, Item saved) {
        size_t hole = top;
        const size_t lastParent = (count - 1) / 2;
        while (hole < lastParent)
        {
            const size_t left = hole * 2 + 1, right = left + 1;
            const size_t child = v[left].key <= v[right].key ? right : left;
            v[hole] = std::move(v[child]);
            hole = child;
        }
        if (hole == lastParent && (count & 1) == 0)
        {
            v[hole] = std::move(v[count - 1]);
            hole = count - 1;
        }
        while (hole > top)
        {
            const size_t parent = (hole - 1) / 2;
            if (saved.key <= v[parent].key)
                break;
            v[hole] = std::move(v[parent]);
            hole = parent;
        }
        v[hole] = std::move(saved);
    };
    if (v.size() < 2)
        return;
    for (size_t i = v.size() / 2; i > 0; --i)
    {
        auto saved = std::move(v[i - 1]);
        sift(i - 1, v.size(), std::move(saved));
    }
    for (size_t count = v.size(); count > 1; --count)
    {
        auto saved = std::move(v[count - 1]);
        v[count - 1] = std::move(v[0]);
        sift(0, count - 1, std::move(saved));
    }
}
inline std::vector<EfctPreviewGeometry::Sprite> Prepare(std::span<const EfctPreviewGeometry::Sprite> sprites,
                                                        const Bounds &bounds, const Vec3 &eye, const Vec3 &forward)
{
    Need(sprites.size() <= 65536, "Native sorted list exceeds local budget");
    for (float x : forward)
        Need(std::isfinite(x), "Invalid native sort forward vector");
    const bool inside = ContainsPreviewEye(bounds, eye);
    struct Item
    {
        int32_t key;
        EfctPreviewGeometry::Sprite sprite;
    };
    std::vector<Item> items;
    items.reserve(sprites.size());
    for (const auto &original : sprites)
    {
        auto sprite = original;
        Need(bool(sprite.insideBoundsAlpha), "Native sorted alpha requires the independent alpha7 value");
        const float alpha = *sprite.insideBoundsAlpha;
        Need(std::isfinite(alpha) && alpha >= 0 && alpha <= 1, "Invalid native inside-bounds alpha");
        const float x = sprite.center[0] - eye[0], y = sprite.center[2] - eye[2], z = sprite.center[1] - eye[1];
        const float distance = z * z + y * y + x * x;
        Need(std::isfinite(distance) && distance >= 0, "Invalid native squared sort distance");
        if (inside)
        {
            const float facing = forward[1] * z + forward[2] * y + forward[0] * x;
            sprite.rgba[3] = facing >= 0 ? alpha : 0;
        }
        items.push_back({std::bit_cast<int32_t>(distance), std::move(sprite)});
    }
    NativeAscending(items);
    std::vector<EfctPreviewGeometry::Sprite> out;
    out.reserve(items.size());
    for (auto i = items.rbegin(); i != items.rend(); ++i)
        out.push_back(std::move(i->sprite));
    return out;
}
}
