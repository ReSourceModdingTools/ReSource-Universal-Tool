#pragma once
// How much of a see-through surface light meets at each point: fences, grates, leaves, glass.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
namespace rsr::map
{
// Share of each texel that stops light, after the material's own alpha test, as a pyramid: every level holds the mean
// of the one below it, so a ray as wide as many texels reads 1 value instead of hitting or missing a single hole.
struct LightMask
{
    struct Level
    {
        unsigned width{}, height{};
        std::vector<std::uint8_t> share; // 255 stops all light
    };
    std::vector<Level> levels; // the texture's full size first, 1 x 1 last
    // Texture coordinate of a mesh coordinate: u = uv . row[0].xy + row[0].z, v the same with row[1].
    std::array<std::array<float, 3>, 2> placement{{{1, 0, 0}, {0, 1, 0}}};

    // width: edge of the area to average, in texels of the first level. u and v repeat.
    double at(double u, double v, double width) const
    {
        const double wanted = width > 1 ? std::log2(width) : 0;
        const auto last = levels.size() - 1;
        const auto lower = std::min(last, std::size_t(std::min(wanted, double(last))));
        const double fine = mean(levels[lower], u, v, width > 1);
        const double part = wanted - double(lower);
        return lower == last || part <= 0 ? fine : fine + (mean(levels[lower + 1], u, v, true) - fine) * part;
    }

  private:
    static double mean(const Level &l, double u, double v, bool smooth)
    {
        u -= std::floor(u);
        v -= std::floor(v);
        const auto texel = [&](int x, int y) {
            const int w = int(l.width), h = int(l.height);
            return l.share[std::size_t((y % h + h) % h) * l.width + std::size_t((x % w + w) % w)] / 255.;
        };
        if (!smooth)
            return texel(int(u * l.width), int(v * l.height));
        const double x = u * l.width - .5, y = v * l.height - .5, left = std::floor(x), top = std::floor(y);
        const int i = int(left), j = int(top);
        const double a = x - left, b = y - top;
        return (texel(i, j) * (1 - a) + texel(i + 1, j) * a) * (1 - b) +
               (texel(i, j + 1) * (1 - a) + texel(i + 1, j + 1) * a) * b;
    }
};
// How wide a light ray is along its way: the size of what it starts on or stands for, never less than 0.
struct LightRayWidth
{
    double start{}, spread{}; // spread: added per unit of distance
    double at(double distance) const
    {
        return std::max(0., start + spread * distance);
    }
};
// A mask laid on 1 triangle.
struct MaskedTriangle
{
    const LightMask *mask{};
    std::array<float, 2> uv{}, along1{}, along2{}; // texture coordinate of corner 0, and what each edge adds
    float texels{};                                // texels of the first level per unit of length

    MaskedTriangle() = default;
    // area: of the triangle, in the unit lengths are given in.
    MaskedTriangle(const LightMask &on, const std::array<std::array<double, 2>, 3> &corners, double area) : mask(&on)
    {
        std::array<std::array<double, 2>, 3> p{};
        for (std::size_t k = 0; k < 3; ++k)
            for (std::size_t c = 0; c < 2; ++c)
                p[k][c] = corners[k][0] * on.placement[c][0] + corners[k][1] * on.placement[c][1] + on.placement[c][2];
        for (std::size_t c = 0; c < 2; ++c)
        {
            uv[c] = float(p[0][c] - std::floor(p[0][c]));
            along1[c] = float(p[1][c] - p[0][c]);
            along2[c] = float(p[2][c] - p[0][c]);
        }
        const double covered = std::abs(double(along1[0]) * along2[1] - double(along1[1]) * along2[0]) * .5;
        if (!on.levels.empty() && area > 0)
            texels = float(std::sqrt(covered * on.levels[0].width * on.levels[0].height / area));
        if (on.levels.size() == 1) // the same everywhere: any place on it will do
        {
            uv = along1 = along2 = {};
            texels = 0;
        }
        if (!(std::isfinite(texels) && std::isfinite(uv[0]) && std::isfinite(uv[1])))
            mask = nullptr; // no texture coordinates: the surface stops light
    }
    // Share of the light stopped at the point corner 0 + a * edge 1 + b * edge 2.
    double stops(double a, double b, double width) const
    {
        return mask->at(uv[0] + along1[0] * a + along2[0] * b, uv[1] + along1[1] * a + along2[1] * b, width * texels);
    }
};
// Less light than a map can store: a ray that has this little left counts as blocked.
constexpr double least_light_passed = .5 / 255;
}
