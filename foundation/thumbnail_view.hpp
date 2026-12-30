#pragma once
// Shared model cameras, chosen from the model's own geometry, and a framing fit that makes the projected model
// fill the frame. showing(): the view asset thumbnails take. basis(Footprint): the three-quarter view from
// diagonally above that the 3D views open with.
//
// The three-quarter view: the principal axis of the model's horizontal footprint (Source model space, +Z up) is its
// long side. The camera faces that side and turns toward one end by the three-quarter angle, so a long
// weapon shows its side and length, never its muzzle or stock. How strongly the footprint picks the side
// follows its anisotropy: a round or square footprint has no long side and falls back to the format's
// own forward (+X), a long one follows its principal axis exactly.
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace rsr::thumbnail_view
{

inline constexpr double kThreeQuarterDegrees = 35; // camera azimuth off the long side's normal, toward one end
inline constexpr double kElevationDegrees = 30;    // camera above the horizon

using Vec = std::array<double, 3>;
struct Basis
{
    Vec right, up, forward;
    double eye_azimuth = 0;
}; // forward: from the eye toward the model

// Second moments of the horizontal footprint, accumulated point by point.
struct Footprint
{
    double n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    void add(double x, double y)
    {
        n += 1;
        sx += x;
        sy += y;
        sxx += x * x;
        syy += y * y;
        sxy += x * y;
    }
};

// Azimuth (radians, from +X toward +Y) of the direction from the model toward the eye.
inline double eye_azimuth(const Footprint &f)
{
    constexpr double rad = std::numbers::pi / 180;
    double side = 0, weight = 0;
    if (f.n > 0)
    {
        const double mx = f.sx / f.n, my = f.sy / f.n, cxx = f.sxx / f.n - mx * mx, cyy = f.syy / f.n - my * my,
                     cxy = f.sxy / f.n - mx * my;
        const double mean = (cxx + cyy) * .5, spread = std::sqrt((cxx - cyy) * (cxx - cyy) * .25 + cxy * cxy);
        if (std::isfinite(mean) && std::isfinite(spread) && mean > 0)
        {
            weight = std::clamp(spread / mean, 0.0, 1.0); // (major-minor)/(major+minor)
            const double major = .5 * std::atan2(2 * cxy, cxx - cyy);
            // Normal of the long side. Its sign is kept on the +X+Y half-plane, whose boundary is a diagonal,
            // so axis-aligned models (the common case) never sit on the boundary and never flip between sides.
            double nx = std::sin(major), ny = -std::cos(major);
            if (nx + ny < 0)
            {
                nx = -nx;
                ny = -ny;
            }
            side = std::atan2(ny, nx);
        }
    }
    return weight * side + kThreeQuarterDegrees * rad;
}

inline Basis basis(double azimuth, double elevation = kElevationDegrees * std::numbers::pi / 180)
{
    const double ce = std::cos(elevation);
    const Vec forward{-ce * std::cos(azimuth), -ce * std::sin(azimuth), -std::sin(elevation)};
    Vec right{forward[1], -forward[0], 0}; // cross(forward,+Z)
    const double l = std::hypot(right[0], right[1]);
    if (l > 1e-9)
    {
        right[0] /= l;
        right[1] /= l;
    }
    else
        right = {std::sin(azimuth), -std::cos(azimuth), 0};
    const Vec up{right[1] * forward[2] - right[2] * forward[1], right[2] * forward[0] - right[0] * forward[2],
                 right[0] * forward[1] - right[1] * forward[0]};
    return {right, up, forward, azimuth};
}
inline Basis basis(const Footprint &f)
{
    return basis(eye_azimuth(f));
}

// The view that shows the most of a model whose box spans `extents` (x, y, z): looking along the box's largest
// projected silhouette, which is the direction (1/x, 1/y, 1/z). A long model is seen from its side and fills the
// frame's width, a thin one shows its face, an upright one stands near eye level. The eye stands on the model's +X -Y
// side, so its front (+X, the format's forward) points right and toward the viewer. The elevation ends at a cube's
// (looking along its diagonal): a flat model lies on its ground and is never seen as a plan from straight above.
// turn: radians added to the azimuth, for a caller that turns the model.
inline Basis showing(const Vec &extents, double turn = 0)
{
    const double largest = std::max({extents[0], extents[1], extents[2]});
    if (!std::isfinite(largest) || !(largest > 0))
        return basis(turn, 0);
    Vec eye;
    for (int k = 0; k < 3; ++k)
        eye[k] = largest / std::max(extents[k], largest * 1e-6);
    const double level = std::hypot(eye[0], eye[1]);
    return basis(std::atan2(-eye[1], eye[0]) + turn,
                 std::min(std::atan2(eye[2], level), std::atan(1 / std::numbers::sqrt2)));
}

inline double dot(const Vec &a, const Vec &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Framing for a centred (symmetric) perspective projection with x' = focal_x*x/z, y' = focal_y*y/z.
// Points are given relative to the look-at point. Returns the eye distance along forward and the
// in-plane shift of the look-at point that centres the projected model; the projected model then spans
// `fill` of the frame along its larger axis. nearest is the closest point depth (for the near plane).
struct Fit
{
    double distance = 0, nearest = 0;
    Vec shift{0, 0, 0};
    bool valid = false;
};
template <class Each> Fit fit_centred(const Basis &b, double focal_x, double focal_y, double fill, Each each)
{
    std::vector<Vec> cam;
    double radius = 0;
    each([&](double x, double y, double z) {
        const Vec p{x, y, z};
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return;
        cam.push_back({dot(p, b.right), dot(p, b.up), dot(p, b.forward)});
        radius = std::max(radius, std::sqrt(x * x + y * y + z * z));
    });
    Fit out;
    if (cam.empty() || !(radius > 0))
        return out;
    double back = 0;
    for (const auto &c : cam)
        back = std::max(back, -c[2]); // nearest point's distance in front of the look-at plane
    // Exact solve, valid for any depth spread. On each axis every point is inside `fill` when
    // |focal*(c - o)| <= fill*(distance + z), so with k = fill/focal the shift o must lie in
    // [max(c - k*z) - k*distance, min(c + k*z) + k*distance]; the smallest distance keeps both non-empty.
    const double focal[2] = {focal_x, focal_y};
    double distance = back + radius * .05; // stays in front of the nearest point
    for (int axis = 0; axis < 2; ++axis)
    {
        const double k = fill / focal[axis];
        double lower = -INFINITY, upper = INFINITY;
        for (const auto &c : cam)
        {
            lower = std::max(lower, c[axis] - k * c[2]);
            upper = std::min(upper, c[axis] + k * c[2]);
        }
        distance = std::max(distance, (lower - upper) / (2 * k));
    }
    // Centre the projected extents on each axis: their midpoint falls monotonically as the shift grows.
    double shift[2] = {0, 0};
    for (int axis = 0; axis < 2; ++axis)
    {
        double low = INFINITY, high = -INFINITY;
        for (const auto &c : cam)
        {
            low = std::min(low, c[axis]);
            high = std::max(high, c[axis]);
        }
        for (int step = 0; step < 48; ++step)
        {
            const double o = (low + high) * .5;
            double u0 = INFINITY, u1 = -INFINITY;
            for (const auto &c : cam)
            {
                const double u = (c[axis] - o) / (distance + c[2]);
                u0 = std::min(u0, u);
                u1 = std::max(u1, u);
            }
            (u0 + u1 > 0 ? low : high) = o;
        }
        shift[axis] = (low + high) * .5;
    }
    const double ox = shift[0], oy = shift[1];
    out.distance = distance;
    out.nearest = distance - back;
    out.valid = std::isfinite(distance) && distance > 0;
    for (int k = 0; k < 3; ++k)
        out.shift[k] = b.right[k] * ox + b.up[k] * oy;
    return out;
}

// Height over width of a model as showing() sees it, for a caller whose card is not square: a picture is square and the
// model spans its longer side. each(add) passes the drawn points to add(x, y, z). 1 without points.
template <class Each> double showing_aspect(Each each)
{
    Vec low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    each([&](double x, double y, double z) {
        const Vec p{x, y, z};
        for (int k = 0; k < 3; ++k)
        {
            low[k] = std::min(low[k], p[k]);
            high[k] = std::max(high[k], p[k]);
        }
    });
    const auto view = showing({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
    double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
    each([&](double x, double y, double z) {
        const Vec p{x, y, z};
        const double across = dot(p, view.right), up = dot(p, view.up);
        x0 = std::min(x0, across);
        x1 = std::max(x1, across);
        y0 = std::min(y0, up);
        y1 = std::max(y1, up);
    });
    return x1 > x0 && y1 > y0 ? (y1 - y0) / (x1 - x0) : 1;
}

} // namespace rsr::thumbnail_view
