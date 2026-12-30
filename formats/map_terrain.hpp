#pragma once
// Original ReSource terrain mesh backend. No Radiant implementation copied.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include "foundation/map_gameplay_contents.hpp"
namespace rsr::map
{
struct TerrainPoint
{
    double x{}, y{}, z{};
};
// The shares of a terrain's blend materials at a vertex, by layer index, adding up to 1. A terrain may have any number
// of layers; a vertex stores the ones it holds. The game draws 2 layers on a triangle, and a vertex keeps the 4
// strongest, so the rest of a blend is there when a neighbour or a later stroke makes it 1 of those 2.
class TerrainLayerWeights
{
  public:
    struct Share
    {
        std::uint32_t layer{};
        float weight{};
        friend bool operator==(const Share &, const Share &) = default;
    };
    // All of layer 0.
    TerrainLayerWeights() = default;
    static TerrainLayerWeights only(std::size_t layer)
    {
        TerrainLayerWeights out;
        out.shares_[0].layer = std::uint32_t(layer);
        return out;
    }
    // 1 weight per layer, in layer order. Kept as given; when more layers hold a share than a vertex stores, the
    // strongest ones stay and grow to the same total.
    static TerrainLayerWeights of(std::span<const float> weights);
    // The weights between 2 vertices, at fraction t from a to b.
    static TerrainLayerWeights blended(const TerrainLayerWeights &a, const TerrainLayerWeights &b, double t);
    float operator[](std::size_t layer) const
    {
        for (const auto &share : shares_)
            if (share.weight != 0 && share.layer == layer)
                return share.weight;
        return 0;
    }
    // Stored shares in layer order; a weight of 0 is an unused place.
    const std::array<Share, 4> &shares() const
    {
        return shares_;
    }
    // 1 weight per layer. Shares of layers past the end are left out.
    void spread(std::span<float> weights) const
    {
        std::ranges::fill(weights, 0.f);
        for (const auto &share : shares_)
            if (share.weight != 0 && share.layer < weights.size())
                weights[share.layer] = share.weight;
    }
    friend bool operator==(const TerrainLayerWeights &, const TerrainLayerWeights &) = default;

  private:
    struct Gather;
    std::array<Share, 4> shares_{Share{0, 1.f}};
};
// Takes shares in layer order and keeps the strongest.
struct TerrainLayerWeights::Gather
{
    std::array<Share, 4> kept{};
    std::size_t used{};
    double total{};
    void add(Share share)
    {
        if (share.weight == 0)
            return;
        total += share.weight;
        if (used < kept.size())
        {
            kept[used++] = share;
            return;
        }
        std::size_t least = 0;
        for (std::size_t i = 1; i < kept.size(); ++i)
            if (kept[i].weight <= kept[least].weight)
                least = i;
        if (!(share.weight > kept[least].weight))
            return;
        for (std::size_t i = least; i + 1 < kept.size(); ++i)
            kept[i] = kept[i + 1];
        kept.back() = share;
    }
    TerrainLayerWeights finish() const
    {
        TerrainLayerWeights out;
        double sum = 0;
        for (const auto &share : kept)
            sum += share.weight;
        out.shares_ = kept;
        if (sum > 0 && sum != total)
            for (auto &share : out.shares_)
                share.weight = float(share.weight * (total / sum));
        return out;
    }
};
inline TerrainLayerWeights TerrainLayerWeights::of(std::span<const float> weights)
{
    Gather gather;
    for (std::size_t layer = 0; layer < weights.size(); ++layer)
        gather.add({std::uint32_t(layer), weights[layer]});
    return gather.finish();
}
inline TerrainLayerWeights TerrainLayerWeights::blended(const TerrainLayerWeights &a, const TerrainLayerWeights &b,
                                                        double t)
{
    Gather gather;
    const auto more = [](const std::array<Share, 4> &shares, std::size_t &at) {
        while (at < shares.size() && shares[at].weight == 0)
            ++at;
        return at < shares.size();
    };
    for (std::size_t i = 0, j = 0;;)
    {
        const bool left = more(a.shares_, i), right = more(b.shares_, j);
        if (!left && !right)
            return gather.finish();
        const auto layer = !right || (left && a.shares_[i].layer < b.shares_[j].layer) ? a.shares_[i].layer
                                                                                        : b.shares_[j].layer;
        const double from = left && a.shares_[i].layer == layer ? a.shares_[i++].weight : 0.f;
        const double to = right && b.shares_[j].layer == layer ? b.shares_[j++].weight : 0.f;
        gather.add({layer, float(from + (to - from) * t)});
    }
}
struct TerrainVertex
{
    TerrainPoint position;
    std::array<double, 2> uv{};
    TerrainPoint normal{0, 0, 1};
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    TerrainLayerWeights material_weights;
    std::array<float, 2> lightmap_uv{-1.f, -1.f}; /* imported baked-lightmap atlas UV; negative = none */
    float water_depth{-1.f}; /* water surfaces: depth to ground below (units); negative = unknown */
    // Tangent of the source mesh (rBSP vertex lumps 0x49 and 0x4A): xyz = unit tangent in world space, w = +1 or
    // -1 for the binormal sign. All 0 = none, the compiler derives it from the UVs. A transform turns it with the
    // normal (transformed_tangent), a vertex made between 2 others takes their blend (blended_tangent), and any
    // other vertex made by an edit starts without one.
    std::array<float, 4> tangent{};
};
// Tangent of a vertex interpolated between 2 others, at fraction t from a to b. Both must carry a tangent with the
// same binormal sign; otherwise, or when the directions cancel, the new vertex has none.
inline std::array<float, 4> blended_tangent(const std::array<float, 4> &a, const std::array<float, 4> &b, double t)
{
    const std::array<float, 4> none{};
    if (a == none || b == none || (a[3] < 0) != (b[3] < 0))
        return none;
    const double x = a[0] + (double(b[0]) - a[0]) * t, y = a[1] + (double(b[1]) - a[1]) * t,
                 z = a[2] + (double(b[2]) - a[2]) * t;
    const double length = std::sqrt(x * x + y * y + z * z);
    // Unit inputs give a length of 1 unless they point apart; below the float32 rounding of 2 unit vectors the
    // direction is noise.
    if (!std::isfinite(length) || !(length > std::numeric_limits<float>::epsilon()))
        return none;
    return {float(x / length), float(y / length), float(z / length), a[3]};
}
// A stored tangent after the linear map applied to the vertex positions, given by its 3 columns: the direction
// takes the map and is made unit again, and a mirroring map (negative determinant) reverses the binormal sign.
// "None" stays none, and a map that flattens the direction leaves none.
inline std::array<float, 4> transformed_tangent(const std::array<float, 4> &tangent,
                                                const std::array<TerrainPoint, 3> &columns)
{
    if (tangent == std::array<float, 4>{})
        return tangent;
    const auto &[a, b, c] = columns;
    const double x = a.x * tangent[0] + b.x * tangent[1] + c.x * tangent[2],
                 y = a.y * tangent[0] + b.y * tangent[1] + c.y * tangent[2],
                 z = a.z * tangent[0] + b.z * tangent[1] + c.z * tangent[2];
    const double length = std::sqrt(x * x + y * y + z * z);
    const double determinant = a.x * (b.y * c.z - b.z * c.y) + a.y * (b.z * c.x - b.x * c.z) + a.z * (b.x * c.y - b.y * c.x);
    if (!std::isfinite(length) || !(length > 0) || !std::isfinite(determinant) || determinant == 0)
        return {};
    return {float(x / length), float(y / length), float(z / length), determinant < 0 ? -tangent[3] : tangent[3]};
}
struct TerrainTriangle
{
    std::array<std::uint32_t, 3> indices{};
    std::uint32_t material{};
    GameplayContents gameplay_contents{};
};
enum class TerrainMeshKind
{
    Surface,
    Decal
};
// The projector an editor decal was made from, so it can be resized, turned and re-projected after placement.
// axis = world direction of the decal's width (unit, in the surface plane); texture = world units per texture repeat
// along width/height (0 = the image spans the whole decal). Absent (valid = false) for imported decal meshes.
struct TerrainDecalSource
{
    bool valid{};
    TerrainPoint hit{}, normal{0, 0, 1}, axis{1, 0, 0};
    double width{}, height{}, surface_offset{}, stretch_limit{};
    std::array<double, 2> texture{};
    bool tile{true};
};
// World units per texel of a face whose texture scale was never set. Retail S3 worlds leave untouched faces at
// 8 texels per unit: a 512 texture repeats every 64 units, 2048 every 256.
inline constexpr double native_texture_scale = .125;
struct UVProjection
{
    double shift_u{}, shift_v{}, rotation{}, scale_u{native_texture_scale}, scale_v{native_texture_scale};
    bool operator==(const UVProjection &) const = default;
};
struct TerrainMesh
{
    std::uint64_t id{};
    std::vector<TerrainVertex> vertices;
    std::vector<TerrainTriangle> triangles;
    std::vector<std::string> materials;
    TerrainMeshKind kind{TerrainMeshKind::Surface};
    std::vector<std::string> material_layers;
    bool receives_decals{true};
    TerrainDecalSource decal_source; // kind == Decal only
    // Texture coordinates projected from the positions, as on brush faces: each triangle takes the axis it faces most,
    // so slopes and side walls keep the texel size of flat ground however the mesh is sculpted.
    // Absent: every vertex keeps its own uv (imported meshes).
    std::optional<UVProjection> uv_projection;
};
struct TerrainBounds
{
    TerrainPoint minimum{}, maximum{};
};
struct TerrainChunk
{
    TerrainBounds bounds;
    std::vector<std::uint32_t> triangles;
    std::uint64_t revision{};
};
struct TerrainWork
{
    std::size_t visited_nodes{}, candidate_chunks{}, tested_vertices{}, changed_vertices{}, normal_vertices{},
        checked_triangles{}, bounds_triangles{}, adjacency_references{};
};
struct TerrainVertexChange
{
    std::uint32_t index{};
    TerrainPoint before{}, after{};
};
struct TerrainEdit
{
    std::vector<TerrainVertexChange> vertices;
    std::vector<std::uint32_t> dirty_chunks;
    TerrainWork work;
};
enum class TerrainBrushMode
{
    RaiseLower,
    Smooth,
    Flatten,
    Erode,
    Noise,
    Terrace,
    // Opposite of erosion: every point moves out along its own surface normal (inverse pulls in).
    // Always a spherical footprint, so cliffs, walls and overhangs bulk outward too.
    Build
};
enum class TerrainFalloff
{
    Smooth,
    Linear,
    Sharp,
    Soft,
    Constant
};
// Footprint outline shared by every terrain brush (sculpt, material blend, terrain paint) and its viewport ring.
enum class TerrainBrushShape
{
    Circle,
    Square
};
// Brush plane axes for a displacement direction (unit): tangent/bitangent span the plane; world X/Y at +Z.
void terrain_brush_axes(TerrainPoint direction, TerrainPoint &tangent, TerrainPoint &bitangent);
// Footprint distance of an offset given in brush axes (c = along the direction; 0 for projected footprints).
// Circle: Euclidean; Square: largest axis offset. A point is inside when the distance is below the radius.
double terrain_brush_reach(double a, double b, double c, TerrainBrushShape shape);
// Bounding-sphere scale of the footprint (1 for a circle, sqrt(3) for a square/cube corner).
double terrain_brush_bound(TerrainBrushShape shape);
struct TerrainBrushOptions
{
    TerrainBrushMode mode{TerrainBrushMode::RaiseLower};
    TerrainPoint center{};
    double radius{128}, strength{64}, seconds{1.0 / 30}, hardness{.3};
    double target_height{}, talus_degrees{30};
    TerrainFalloff falloff{TerrainFalloff::Smooth};
    TerrainBrushShape shape{TerrainBrushShape::Circle};
    // World-space seeded value noise,1..4 bounded octaves; no mutable RNG state.
    std::uint64_t noise_seed{1};
    double noise_scale{128};
    unsigned noise_octaves{3};
    double terrace_step{32}, terrace_offset{};
    const std::atomic_bool *cancel{};
    bool inverse{};
    // Circular top-down footprint ignores terrain height when choosing vertices.
    // False preserves the existing spherical footprint for API callers.
    bool projected_xy{};
    // Indexed open edges only: coincident vertices on separate tiles are not welded.
    bool preserve_boundary{};
    // Scalar heights/flatten targets are dot(position, normalized direction).
    // Defaults preserve world-Z authoring. Plane projection overrides projected_xy.
    TerrainPoint displacement_direction{0, 0, 1};
    bool projected_direction_plane{};
};
// Brush bounds: lengths and heights are limited by the world extent (rebuild ai-navigation
// profile); octaves by the int64 noise lattice, whose finest cell must still index the extent.
double terrain_brush_extent();
unsigned terrain_noise_max_octaves(double noise_scale);
// Cell counts; supports arbitrary indexed topology after construction/import.
// The terrain format's unassigned placeholder material (not a game asset; older maps saved it).
inline constexpr char terrain_default_material[] = "terrain/default";
TerrainMesh make_flat_terrain_grid(std::uint32_t columns, std::uint32_t rows, double spacing,
                                   std::string material = terrain_default_material);
// After the heights of a make_flat_terrain_grid mesh are set: splits every cell along the diagonal that folds the
// surface least there and against its neighbours, so ridges and valleys run along edges whichever way they turn. Cells
// whose 2 triangles differ in material or gameplay contents stay as they are.
void fit_terrain_grid_diagonals(TerrainMesh &mesh);
bool validate_terrain(const TerrainMesh &mesh, std::string &error);
// The blend materials of a surface: its layers, or the materials its triangles use when it has none yet.
std::vector<std::string> terrain_surface_layers(const TerrainMesh &);
// Gives a surface without layers the layers of terrain_surface_layers, every triangle all of its own material.
void make_terrain_layers(TerrainMesh &);
// Gives triangles all of 1 layer. A vertex that other triangles use too is copied, so the paint ends at the edge of
// these triangles. False when they already hold only that layer.
bool fill_terrain_layer(TerrainMesh &, std::span<const std::uint32_t> triangles, std::size_t layer);
void test_map_terrain_brush();
// Original one-level conforming 1->4 subdivision; preserves geometry, IDs,
// UV seams and material slots. Surface-only, fixed 64 MiB conservative
// source/output/scratch budget. Failure leaves output untouched (alias-safe).
bool refine_terrain(const TerrainMesh &input, TerrainMesh &output, std::string &error);
void test_map_terrain_refine();
void test_map_terrain_layers();
// Solidify a Surface mesh: keeps the top, adds an underside offset by `thickness` along the position-welded
// vertex normals (flipped winding) and skirt walls on every open edge (UVs at the top's texel density, smooth
// normals around each rim). Imported lightmap UVs stay on the top; new faces have none (compile charts them).
// Failure leaves output untouched.
struct TerrainThickenStats
{
    std::size_t boundary_edges{}, folded_triangles{};
};
bool thicken_terrain(const TerrainMesh &input, double thickness, TerrainMesh &output, TerrainThickenStats &stats,
                     std::string &error);
class TerrainSurface
{
  public:
    bool reset(TerrainMesh mesh, std::string &error, std::size_t chunk_triangles = 128);
    const TerrainMesh &mesh() const { return mesh_; }
    const std::vector<TerrainChunk> &chunks() const { return chunks_; }
    std::uint64_t revision() const { return revision_; }
    // Smooth spherical falloff; displacement can point in any direction.
    bool sculpt(TerrainPoint center, double radius, TerrainPoint displacement, TerrainEdit &edit, std::string &error);
    // Original continuous height brush; preserves topology, UVs and materials.
    // Erosion conserves summed vertex heights inside the editable footprint.
    bool brush(const TerrainBrushOptions &, TerrainEdit &, std::string &error);
    // Atomic position edit / undo. Rejects duplicate indices and stale endpoints.
    bool apply_positions(const std::vector<TerrainVertexChange> &changes, bool forward, TerrainEdit &edit,
                         std::string &error);
    std::vector<std::uint32_t> query_sphere(TerrainPoint center, double radius, TerrainWork &work) const;
    std::vector<std::uint32_t> query_circle_xy(TerrainPoint center, double radius, TerrainWork &work) const;

  private:
    struct Node
    {
        TerrainBounds bounds;
        std::uint32_t left{}, right{}, parent{}, chunk{};
        bool leaf{};
    };
    TerrainMesh mesh_;
    std::vector<TerrainChunk> chunks_;
    std::vector<Node> nodes_;
    std::vector<std::vector<std::uint32_t>> adjacency_;
    std::vector<std::uint8_t> boundary_vertices_;
    // Cyclic ring of vertices sharing one exact position (UV seams, thickened rims); brushes move a ring as one
    // point so sculpting never opens a crack. Self-linked when a vertex is alone.
    std::vector<std::uint32_t> weld_next_;
    std::vector<std::uint32_t> triangle_chunk_, marks_, chunk_node_;
    std::uint32_t stamp_{};
    std::uint64_t revision_{};
    std::uint32_t build(std::vector<std::uint32_t> &order, std::size_t begin, std::size_t end, std::size_t size,
                        std::uint32_t parent);
    void normal(std::uint32_t index);
    bool commit(const std::vector<TerrainVertexChange> &changes, TerrainEdit &edit, std::string &error);
};
}
