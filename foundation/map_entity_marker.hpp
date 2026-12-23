#pragma once
// ReBuild's point-entity marker, for any module that shows entities outside the map editor (ReDirect).
// The same rules ReBuild's viewport builds its markers with (map_editor_document.cpp marker_style, marker_model,
// marker_arrow): extent, colour and facing come only from the entity's keys and the S3 entity schema.
#include <array>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rsr
{
struct ModelPreview;
namespace map
{
struct EntityMarker
{
    std::array<double, 3> color{}, mins{}, maxs{}, angles{};
    bool oriented{}; /* the class or keys give a facing: arrow shows it */
    bool region{};   /* extent authored on the entity (mins/maxs): a volume, drawn as an outline only */
    /* The solid marker box as a model (marker colour, no material); null for regions. */
    std::shared_ptr<const ModelPreview> model;
    /* Facing arrow as line segments relative to the entity origin, in world axes (empty when not oriented). */
    std::vector<std::array<std::array<double, 3>, 2>> arrow;
    std::string label; /* ReBuild's marker label: class, then targetname */
};
// keys: the entity's keyvalues (classname is cls). size: edge length of a marker without authored or schema extent;
// 0 = ReBuild's default view setting.
EntityMarker entity_marker(const std::string &cls, std::span<const std::pair<std::string, std::string>> keys,
                           double size = 0);
// ReBuild's outline colour of a marker: a shade of its marker colour (selected markers use the caller's selection
// colour).
std::array<double, 3> entity_marker_outline(const std::array<double, 3> &color);
} // namespace map
} // namespace rsr
