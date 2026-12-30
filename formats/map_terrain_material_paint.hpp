#pragma once
#include "formats/map_terrain.hpp"
namespace rsr::map
{
enum class TerrainMaterialPaintMode
{
    Paint,
    Erase,
    Smooth
};
// One table for every surface that lists the blend painting modes (paint panel, reference map).
struct TerrainMaterialPaintEntry
{
    TerrainMaterialPaintMode mode;
    const char *label, *tip;
};
inline constexpr TerrainMaterialPaintEntry terrain_material_paint_modes[] = {
    {TerrainMaterialPaintMode::Paint, "Paint", "Add the chosen layer"},
    {TerrainMaterialPaintMode::Erase, "Erase", "Remove the chosen layer"},
    {TerrainMaterialPaintMode::Smooth, "Smooth", "Soften blend edges"}};
struct TerrainMaterialPaintOptions
{
    TerrainMaterialPaintMode mode{TerrainMaterialPaintMode::Paint};
    TerrainPoint center{}, direction{0, 0, 1};
    bool projected_plane = true;
    double radius{128}, strength{4}, seconds{1. / 30}, hardness{.3};
    TerrainFalloff falloff{TerrainFalloff::Smooth};
    TerrainBrushShape shape{TerrainBrushShape::Circle};
    unsigned layer{1};
    // Paint: the share of the layer the brush works toward. Spots that already hold more keep it.
    double opacity{1};
    // Paint: work toward this blend of layers instead of the single layer (a blend picked up from the map).
    bool blend{};
    std::vector<float> weights; // 1 per layer; missing ones are 0
    const std::atomic_bool *cancel{};
};
struct TerrainMaterialWeightChange
{
    std::uint32_t index{};
    TerrainLayerWeights before, after;
};
struct TerrainMaterialPaintEdit
{
    std::vector<TerrainMaterialWeightChange> vertices;
    std::size_t visited_nodes{}, tested_vertices{};
};
// Strength 0..1 of the brush at a distance from its centre: 1 inside the hard core, 0 from the radius out.
double terrain_material_influence(double distance, const TerrainMaterialPaintOptions &);
// A second layer's share reaches the game as an 8 bit vertex colour (COLOR.a): smaller shares do not show.
inline constexpr float terrain_visible_weight = 1.f / 255.f;
// Area share of each layer (at least 1), 0..1, adding up to 1 on a mesh with area.
std::vector<double> terrain_material_coverage(const TerrainMesh &);
// Triangles where more than 2 layers show. The game draws the 2 strongest of each triangle and drops the rest.
std::size_t terrain_mixed_triangles(const TerrainMesh &);
// Weight changes that leave at most the 2 strongest layers at each vertex and on each triangle. Only removes shares:
// a triangle whose corners each hold a different layer alone stays as painted.
std::vector<TerrainMaterialWeightChange> terrain_keep_top_two(const TerrainMesh &);
// Weights on the surface at point, 1 per layer (at least 1). triangle is tried first; when point is not on it, the nearest triangle is used.
bool terrain_material_weights_at(const TerrainMesh &, std::size_t triangle, TerrainPoint point,
                                 std::vector<float> &weights);
// Position index and topological neighbors only: no copy of terrain geometry.
// Reset after geometry changes; material weights may change between dabs.
class TerrainMaterialPainter
{
  public:
    bool reset(const TerrainMesh &, std::string &error);
    bool paint(const TerrainMesh &, const TerrainMaterialPaintOptions &, TerrainMaterialPaintEdit &,
               std::string &error) const;
    void clear()
    {
        nodes_.clear();
        indices_.clear();
        offsets_.clear();
        neighbors_.clear();
        id_ = 0;
        vertex_count_ = triangle_count_ = 0;
    }

  private:
    struct Node
    {
        TerrainPoint low{}, high{};
        std::uint32_t first{}, count{}, left{}, right{};
    };
    std::vector<Node> nodes_;
    std::vector<std::uint32_t> indices_, offsets_, neighbors_;
    std::uint64_t id_{};
    std::size_t vertex_count_{}, triangle_count_{};
    std::uint32_t build(const TerrainMesh &, std::uint32_t first, std::uint32_t count);
};
}
