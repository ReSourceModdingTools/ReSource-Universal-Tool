#pragma once
// Painted terrain layers -> the game's two-layer world blend (vertex COLOR.a).
// One decomposition rule shared by the map build's material generation and CompileScene,
// so both always agree on which layer pair each triangle uses.
#include "foundation/core.hpp"
#include "formats/map_terrain.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace rsr::map
{
inline constexpr std::size_t kNoTerrainLayer = static_cast<std::size_t>(-1);
// The two layers a triangle draws with: its two strongest painted layers (summed over its corners),
// in layer order. top == kNoTerrainLayer: one layer covers it. top_weight is the top layer's share of
// the pair at each corner (the COLOR.a blend input). dropped: the largest corner weight share of layers
// outside the pair (0 when the triangle has two or fewer painted layers).
struct TerrainTriangleLayers
{
    std::size_t strongest{}, base{}, top{kNoTerrainLayer};
    std::array<float, 3> top_weight{};
    float dropped{};
};
// The weights 1 vertex draws with: its places in terrain_layer_order.
using TerrainDrawWeights = std::array<float, 4>;
TerrainTriangleLayers terrain_triangle_layers(const TerrainMesh &, const TerrainTriangle &);
TerrainTriangleLayers terrain_triangle_layers(const std::array<TerrainLayerWeights, 3> &corners, std::size_t layers);
// The draw order of a triangle's layers in its vertex weights: the top layer first, because the first weight is the
// vertex COLOR.a the game's blend shader reads, then the base layer, then the layers outside the pair in layer order;
// the last place stands for every layer that is left. kNoTerrainLayer fills unused places. A triangle with one layer
// has only that layer.
std::array<std::size_t, std::tuple_size_v<TerrainDrawWeights>> terrain_layer_order(const TerrainTriangleLayers &,
                                                                                   std::size_t layers);
// One corner's weights in terrain_layer_order, scaled so that the pair sums to 1: the first is the corner's blend
// amount, and every ratio between the painted layers stays as painted.
TerrainDrawWeights terrain_layer_vertex_weights(const TerrainTriangleLayers &, const TerrainLayerWeights &painted,
                                                std::size_t corner, std::size_t layers);

// A generated blend material: base layer = the shader's first layer, top = its second layer.
struct TerrainBlendMaterial
{
    std::array<std::string, 2> layers; // surface names, as the map uses them
    std::uint64_t guid{};             // material GUID inside `package`
    std::size_t package{};            // index into TerrainBlendSynthesis::packages
    std::string template_name;        // loaded game material whose blend shader it uses
};
struct TerrainBlendSynthesis
{
    std::vector<Package> packages; // in-memory derived packages (sources for asset isolation)
    std::vector<TerrainBlendMaterial> materials;
    struct Problem
    {
        std::array<std::string, 2> layers;
        std::string text; // why the pair could not be generated
    };
    std::vector<Problem> problems;
};
// Builds one material per layer pair from data: a loaded world material whose pixel shader takes a second
// layer (reflected texture names "<role>2<suffix>" next to "<role>...<suffix>") is copied with the base layer's
// textures/constants in its first-layer slots and the top layer's in its second-layer slots.
// layer_guids: the loaded material GUID of each pair entry (same order as pairs).
bool synthesize_terrain_blend_materials(std::span<const Package> loaded, std::string_view map_name,
                                        std::span<const std::array<std::string, 2>> pairs,
                                        std::span<const std::array<std::uint64_t, 2>> layer_guids,
                                        TerrainBlendSynthesis &out, std::string &error,
                                        const std::atomic_bool *cancel = nullptr);
}
