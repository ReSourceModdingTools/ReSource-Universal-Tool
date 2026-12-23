#pragma once
// Map world for viewers outside ReBuild (e.g. the ReDirect stage): opens the same map files ReBuild
// opens, shows the world geometry with its real materials in a scene view and answers ray and ground height queries
// against it. ReBuild's editor state is not touched.
#include "foundation/core.hpp"
#include "formats/map_document.hpp"
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>
struct ID3D11Device;
namespace rsr
{
struct SceneWorld;
}
namespace rsr::map
{
// Open dialog filter for every map form ReBuild opens.
inline constexpr wchar_t map_open_filter[] =
    L"Map projects and compiled maps\0*.rmap;*.map;*.bsp;*_dir.vpk\0Compiled map (*.bsp)\0*.bsp\0Retail map VPK "
    L"(*.bsp.pak000_*.vpk)\0*.bsp.pak000_*.vpk\0ReSource map project (*.rmap)\0*.rmap\0Classic brush map "
    L"(*.map)\0*.map\0\0";
// ReBuild's open dispatch without editor state: retail map VPK (cached or extracted BSP), Respawn BSP by its header
// (TF|2 rBSP37 and Apex S3 rBSP47, whose asset list is written beside it like ReBuild does), ReSource project
// (.rmap) or classic brush map. document_path is the file actually read (the BSP for a VPK); level is the map name.
struct LoadedMapDocument
{
    Document document;
    fs::path document_path;
    std::string level;
    std::vector<std::string> warnings;
};
LoadedMapDocument load_map_document(const fs::path &path);
// Closest-hit ray queries over a map's solid surfaces (decal overlays excluded) through a bounding volume hierarchy.
class MapWorldPick
{
  public:
    struct Hit
    {
        double distance{};
        std::array<double, 3> point{}, normal{};
    };
    MapWorldPick() = default;
    explicit MapWorldPick(std::vector<std::array<float, 9>> triangles);
    std::size_t triangles() const { return tris.size(); }
    // direction need not be normalized; distance is in direction lengths. max_distance < 0 = unbounded.
    std::optional<Hit> ray(std::array<double, 3> origin, std::array<double, 3> direction,
                           double max_distance = -1) const;
    // Highest surface at or below point (straight down), else the lowest surface above it.
    std::optional<double> ground(std::array<double, 3> point) const;
    std::array<double, 3> minimum() const { return low; }
    std::array<double, 3> maximum() const { return high; }

  private:
    struct Node
    {
        float low[3], high[3];
        std::size_t first = 0, count = 0; // leaf: triangles [first, first+count); inner: count 0, children first, first+1
    };
    std::vector<std::array<float, 9>> tris;
    std::vector<Node> nodes;
    std::array<double, 3> low{}, high{};
};
// A map shown in a scene view: GPU world (set_scene_world), pick structure and summary for status text.
struct MapWorldView
{
    fs::path source, document_path;
    std::string level;
    std::shared_ptr<const SceneWorld> world;
    std::shared_ptr<const MapWorldPick> pick;
    std::size_t triangles = 0, materials = 0, textured = 0;
    std::string first_material_blocker;
    std::vector<std::string> warnings;
};
// Whole open on any thread (the device must be thread-safe): load_map_document, the map's asset list packages added to
// loaded, surface materials resolved at full resolution with ReBuild's lookup, world uploaded and pick structure
// built. cancel (optional) is checked between stages; a cancelled load throws. Throws with a plain message on failure.
MapWorldView load_map_world_view(const fs::path &path, std::shared_ptr<const std::vector<Package>> loaded,
                                 ID3D11Device *device, const std::atomic_bool *cancel = nullptr);
}
