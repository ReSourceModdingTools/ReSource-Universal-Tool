#pragma once
// Terrain that lies in the plane of a brush face, both facing the same way, draws at the same depth as the face and
// fights with it. The terrain is what shows there, so the map build leaves that part of the face out.
#include "formats/map_document.hpp"
#include "formats/map_terrain.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
namespace rsr::map
{
class TerrainCovers
{
  public:
    // opaque: whether nothing shows through a material. Only such terrain covers what it lies on.
    TerrainCovers(const std::vector<TerrainMesh> &terrains, const std::function<bool(const std::string &)> &opaque);
    // The triangles left of a convex face, wound like the face and without cracks along the terrain. False: no terrain
    // covers any of it, and rest is untouched.
    bool cut(const std::vector<Vec3> &face, Vec3 normal, std::vector<std::array<Vec3, 3>> &rest) const;

  private:
    struct Box
    {
        std::array<double, 3> low{}, high{};
    };
    struct Node
    {
        Box box;
        std::uint32_t begin{}, end{}, left{}, right{}; // left 0: a leaf
    };
    std::vector<std::array<Vec3, 3>> triangles_;
    std::vector<Node> nodes_;
    static Box box_of(const Vec3 *points, std::size_t count);
};
}
