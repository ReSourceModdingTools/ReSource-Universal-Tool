#pragma once
// Seats a prop on uneven ground by the part of its model that touches the ground, not by its origin alone.
#include "formats/map_document.hpp"
#include "formats/model_preview.hpp"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rsr::map
{
struct ScatterSurfaceTriangle
{
    Vec3 a, b, c;
};
struct PropFootprint
{
    std::vector<Vec3> base; // points of the model that belong in the ground, in model space
    double line{};          // height of the ground line in the model
    double height{};        // how far the model rises above it
    double reach{};         // farthest base point from the origin, seen from above
    bool lies{};            // its base is wider than the model is tall: it follows the slope; others stay upright
};
// A model is built to stand with its origin plane on the ground, so what lies at or below `ground_line` is its base.
// A model that starts above that line touches the ground with its lowest point.
PropFootprint prop_footprint(const std::vector<Vec3> &points, double ground_line = 0);
PropFootprint prop_footprint(const ModelPreview &, double ground_line = 0);
Vec3 rotate_prop(Vec3 point, Vec3 angles); // Source degrees: pitch, yaw, roll
Vec3 prop_angles_on(Vec3 normal, double yaw_degrees);

// Highest ground at or below the point; empty when there is none.
using PropGroundHeight = std::function<std::optional<double>(Vec3 from)>;
PropGroundHeight prop_ground_of(const std::vector<ScatterSurfaceTriangle> &);

enum class PropSeat
{
    Seated,
    NoGround, // a part of the base has no ground under it
    Buried    // the ground is so uneven that the model would have to sink in completely
};
// `position` is the point of the ground the prop was put on; it becomes the origin of the seated prop.
// Turns a lying model (or any with `follow_ground`) to the ground under its base, then lowers it until no part of the
// base is in the air. `angles` holds the wanted yaw and any extra tilt. Ground steeper than `max_slope_degrees` from
// the position does not count as ground.
PropSeat seat_prop(const PropFootprint &, const PropGroundHeight &, double scale, bool follow_ground,
                   double max_slope_degrees, Vec3 &position, Vec3 &angles);
// Largest gap between the base of a placed prop and the ground; empty when a part has no ground under it.
std::optional<double> prop_gap(const PropFootprint &, const PropGroundHeight &, double scale, Vec3 position, Vec3 angles,
                               double max_slope_degrees);

// What a scatter tool needs to seat its models. A model without an entry is placed by its origin.
struct PropSeating
{
    std::map<std::string, PropFootprint> footprints; // by lower case model path
    PropGroundHeight ground;
};
}
