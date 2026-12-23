// build.ps1 compiler check (app/tools/select_msvc_toolset.ps1): compiled with the build's own options and run before a
// toolset is used. It mirrors the swept-box pattern of map_move_collide.cpp: merged(shifted(x, p), shifted(x, q)) with
// reference parameters, the result bound to a const reference argument. MSVC 19.52.37029 /O2 (dev flags) reads both
// temporaries as one and the sweep misses the wall; a correct compiler prints "ok" and exits 0.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>
struct Vec3
{
    double x{}, y{}, z{};
    Vec3 operator+(Vec3 b) const;
    Vec3 operator*(double s) const;
};
struct Box
{
    std::uint64_t id{};
    Vec3 minimum{}, maximum{};
};
namespace
{
bool boxes_touch(const Box &a, const Box &b, double s)
{
    return a.minimum.x < b.maximum.x + s && b.minimum.x < a.maximum.x + s && a.minimum.y < b.maximum.y + s &&
           b.minimum.y < a.maximum.y + s && a.minimum.z < b.maximum.z + s && b.minimum.z < a.maximum.z + s;
}
Box shifted(const Box &b, Vec3 d)
{
    return {b.id, b.minimum + d, b.maximum + d};
}
Box merged(const Box &a, const Box &b)
{
    return {0,
            {std::min(a.minimum.x, b.minimum.x), std::min(a.minimum.y, b.minimum.y), std::min(a.minimum.z, b.minimum.z)},
            {std::max(a.maximum.x, b.maximum.x), std::max(a.maximum.y, b.maximum.y), std::max(a.maximum.z, b.maximum.z)}};
}
struct Part
{
    Box bounds;
};
}
__declspec(noinline) void query(const std::vector<Box> &boxes, const Box &q, std::vector<std::uint32_t> &out)
{
    out.clear();
    for (std::uint32_t i = 0; i < boxes.size(); ++i)
        if (boxes_touch(boxes[i], q, 0))
            out.push_back(i);
}
struct Collider
{
    std::vector<Part> moving_, obstacles_;
    std::vector<Box> obstacle_bounds_;
    Box moving_box_;
    Vec3 from{}, motion{};
    __declspec(noinline) int run(std::vector<Box> &sweeps);
};
int Collider::run(std::vector<Box> &sweeps)
{
    const Vec3 to = from + motion;
    std::vector<std::uint32_t> near;
    query(obstacle_bounds_, merged(shifted(moving_box_, from), shifted(moving_box_, to)), near);
    int hits = 0;
    for (auto o : near)
        for (std::size_t m = 0; m < moving_.size(); ++m)
        {
            const auto swept = merged(shifted(moving_[m].bounds, from), shifted(moving_[m].bounds, to));
            sweeps.push_back(swept);
            if (boxes_touch(swept, obstacles_[o].bounds, 0))
                ++hits;
            const auto back = merged(shifted(obstacles_[o].bounds, from * -1), shifted(obstacles_[o].bounds, to * -1));
            sweeps.push_back(back);
        }
    return int(near.size()) * 100 + hits;
}
int main(int argc, char **)
{
    const double k = double(argc);
    Collider c;
    c.moving_box_ = {1, {0, 0, 0}, {k, k, k}};
    c.moving_.push_back({c.moving_box_});
    c.motion = {10 * k, 0, 0};
    const Box wall{2, {5 * k, 0, 0}, {6 * k, k, k}};
    c.obstacles_.push_back({wall});
    c.obstacle_bounds_.push_back(wall);
    std::vector<Box> sweeps;
    const int r = c.run(sweeps);
    const bool ok = r == 101 && sweeps.size() == 2 && sweeps[0].maximum.x == 11 * k && sweeps[0].minimum.x == 0 &&
                    sweeps[1].minimum.x == -5 * k && sweeps[1].maximum.x == 6 * k;
    std::printf("%s r=%d", ok ? "ok" : "MISCOMPILED", r);
    for (const auto &b : sweeps)
        std::printf(" [%g..%g]", b.minimum.x, b.maximum.x);
    std::printf("\n");
    return ok ? 0 : 1;
}
