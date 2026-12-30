// A ray over a row of polygons that behaves like the one of the SDK, asked the way the game asks.
#include "whole_ray.hpp"

#include <cstdio>

namespace
{
int polygons = 0, circle = 0, calls = 0, failed = 0;
float wall = FLT_MAX;

std::uint32_t sdk_ray(void *, std::uint32_t start, const float *, const float *, void *, nav::RayHit *hit)
{
    ++calls;
    hit->t = 0.0f;
    hit->path_count = 0;
    for (int i = 0; i < polygons || circle; ++i)
    {
        hit->t = static_cast<float>(i + 1) / 1000.0f;
        if (hit->path_count == hit->max_path)
            return nav::SUCCESS | nav::BUFFER_TOO_SMALL | nav::PARTIAL;
        hit->path[hit->path_count++] = start + (circle ? i % circle : i);
    }
    hit->t = wall;
    hit->path_cost = 7.0f;
    return nav::SUCCESS;
}
void check(bool good, const char *what)
{
    if (!good)
    {
        ++failed;
        std::printf("FAILED: %s\n", what);
    }
}
std::uint32_t ask(nav::RayHit &hit)
{
    calls = 0;
    const float place[3] = {};
    return nav::whole_ray(&sdk_ray, nullptr, 100, place, place, nullptr, &hit);
}
bool free_way(std::uint32_t status, const nav::RayHit &hit) { return !(status & 0x80ffffef) && hit.t == FLT_MAX; }
}

int main()
{
    nav::RayHit hit;
    polygons = 5000;
    check(free_way(ask(hit), hit), "a long free way without a list is free");
    check(!hit.path && hit.max_path == 0 && hit.path_count == 0 && hit.path_cost == 7.0f, "the caller's list stays empty");

    wall = 0.25f;
    hit = {};
    check(!(ask(hit) & 0x80ffffef) && hit.t == 0.25f, "a wall behind the first polygon is told");
    wall = FLT_MAX;

    std::uint32_t list[4] = {};
    hit = {};
    hit.path = list;
    hit.max_path = 4;
    const auto status = ask(hit);
    check(free_way(status, hit) && (status & nav::BUFFER_TOO_SMALL), "a short list is told as in the game");
    check(hit.path == list && hit.path_count == 4 && list[0] == 100 && list[3] == 103, "a short list gets the first polygons");

    polygons = 3;
    hit = {};
    hit.path = list;
    hit.max_path = 4;
    check(ask(hit) == nav::SUCCESS && calls == 1 && hit.path_count == 3, "a ray that ends is asked once");

    circle = 3;
    hit = {};
    check((ask(hit) & nav::PARTIAL) && hit.t != FLT_MAX, "a ray in a circle ends with its first answer");
    std::printf(failed ? "%d checks failed\n" : "all checks passed\n", failed);
    return failed;
}
