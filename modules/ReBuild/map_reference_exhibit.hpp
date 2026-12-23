#pragma once
#include "formats/map_document.hpp"
#include <functional>
#include <string>
#include <vector>
namespace rsr::map
{
// One independently placeable part of the reference map. The layout (map_reference_map.cpp) packs the exhibits of each
// section of rebuild/reference-map.json and computes every position from their sizes; no exhibit knows coordinates.
struct ReferenceExhibit
{
    std::string name;    // unique; also the title on its label
    std::string section; // "id" of a "sections" entry in rebuild/reference-map.json
    std::string note;    // developer note: what it shows and how a user makes one in their own map
    double width{}, depth{}; // x, y size, everything included (paths, swing arcs, volumes, lights' fixtures)
    // Null when the exhibit can be authored at once; else true once background work (asset search) has finished.
    std::function<bool()> ready;
    // Creates everything inside [origin.x, origin.x + width] x [origin.y, origin.y + depth]; origin.z is the top of the
    // floor the layout already made there. False with a reason when it could not be made.
    std::function<bool(Editor &, Vec3 origin, std::string &error)> author;
    // Asked once ready: true when nothing the exhibit shows is installed. It is then left out, which is no problem.
    std::function<bool()> missing{}; // last: exhibits that are always shown do not name it
    // Where the things stand that a script of the exhibit makes while the map runs, from its origin. The document holds
    // no object for them, so the layout asks here to put the sign at them. Empty: everything shown is in the document.
    std::vector<Vec3> stands{};
    bool text_only{}; // its label is all it shows: author makes no object
};
// Ground 2 people need to pass each other: 2 of the game's human hulls side by side. The layout keeps it free around
// every exhibit, so no exhibit adds room of its own at its edges.
double reference_passage();
// Row packing in the given order, with the row width that makes the whole smallest. Gaps keep every area apart. Sizes are rounded up to whole units: the compiled map stores 32-bit coordinates, and at a fraction of a
// unit the edges of a wall and of what it holds round apart. `width` and `depth` receive the covered size.
struct PackedArea
{
    double width{}, depth{};
    double x{}, y{}; // corner; starts at 0,0
};
void pack_areas(std::vector<PackedArea> &areas, double gap_x, double gap_y, double &width, double &depth);
} // namespace rsr::map
