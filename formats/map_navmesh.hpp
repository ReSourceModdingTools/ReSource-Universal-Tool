#pragma once
#include "foundation/core.hpp"
#include "formats/map_compile.hpp"
#include "formats/map_bsp_job.hpp"
#include <array>
#include <functional>

namespace rsr::map
{
enum class NavHull : unsigned
{
    Small,
    MedShort,
    Medium,
    Large,
    ExtraLarge
};
// Engine actor hulls in NavHull order, read from the generator's own table.
struct NavHullSpec
{
    NavHull hull{};
    std::string_view name;
    float radius{}, height{}, climb{};
};
std::vector<NavHullSpec> map_navmesh_hull_specs();
// Generation memory: the generator's smallest working set up to installed memory (device-derived); native traverse
// activity range.
constexpr std::size_t navmesh_min_memory = 64ull * 1024 * 1024;
inline const std::size_t navmesh_max_memory = map_physical_memory_bytes();
constexpr unsigned nav_traverse_types = 32, nav_reserved_traverse = 19;
// Static world-space obstacles. Bit N selects NavHull N. Generation expands
// obstacles for each actor's height and radius, including across tile seams.
struct NavExclusion
{
    CompileBounds bounds;
    std::uint32_t hull_mask{31};
};
// Feet positions in world space. The native traverse activity is selected
// by the caller. Set 8 stores direction on the incoming polygon links.
struct NavTraversal
{
    Vec3 start{}, end{};
    float radius{32};
    std::uint32_t hull_mask{1};
    unsigned traverse_type{};
    bool bidirectional{};
    bool optional{}; // Generated candidates can be omitted during tile clipping.
    // Set by the generator: a 1 way link entered at `end`, and the point the traverse sequence is anchored on.
    bool from_end{};
    Vec3 reference{};
};
// A solid prop_static. Its model's own collision is baked as geometry (map_navmesh_props.cpp).
struct NavSolidProp
{
    ObjectId entity{};
    std::string model;
    Vec3 origin{}, angles{};
    double scale{1};
    std::uint32_t contents_remove{};
};
struct NavMeshOptions
{
    std::uint32_t hull_mask{31};
    unsigned workers{}; // Bounded parallel input preparation and independent Recast tile jobs.
    std::size_t memory_budget_bytes{512ull * 1024 * 1024};
    const std::atomic_bool *cancel{};
    float max_slope_degrees{45.573f};
    // Optional frontend accelerator; emits0=blocked,1=walkable,2=uncertain.
    // Uncertain/boundary triangles use the native float32 CPU classifier.
    // Failure is reported and falls back to one reusable CPU classification.
    std::function<bool(std::span<const CompileTriangle>, float, std::vector<std::uint8_t> &, std::string &backend,
                       std::string &error)>
        walkability_prepass;
    std::vector<NavExclusion> exclusions;
    std::vector<NavTraversal> traversals;
    std::vector<NavSolidProp> props;
    // Class of the first entity that needs a NavMesh to move (collect_ai_navigation); empty = the map needs none.
    std::string required_by;
    bool discover_traversals{};
    unsigned jump_type{}, drop_type{};
    // Called on the generating thread after each finished hull.
    std::function<void(std::size_t done, std::size_t total)> progress;
};
// Adds the map's solid prop_static entities to options.props.
void collect_nav_props(const Document &, NavMeshOptions &);
// Corners in winding order: the face points to the side they turn counterclockwise on.
using NavTriangle = std::array<Vec3, 3>;
// World-space collision triangles of options.props. Reads installed packages, so call it from the bake thread.
std::vector<NavTriangle> nav_prop_triangles(const NavMeshOptions &, std::vector<std::string> &notes);
struct NavHullOutput
{
    NavHull hull{};
    std::string name;
    Bytes bytes;
    std::size_t tiles{}, polygons{}, islands{}, persisted_links{};
    float radius{}, height{}, climb{}, cell_size{};
    std::size_t off_mesh_connections{};
};
struct NavMeshResult
{
    std::vector<NavHullOutput> hulls;
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    ParallelStats parallel;
    std::size_t source_triangles{}, peak_native_bytes{};
    std::string walkability_backend{"CPU"};
    std::size_t accelerated_triangles{}, cpu_boundary_triangles{};
    bool engine_ready{}; // Always false until user-run target loading/locomotion validation.
};
struct NavQueryResult
{
    bool start_found{}, goal_found{}, reached_goal{}, partial{};
    Vec3 snapped_start{}, snapped_goal{};
    std::vector<Vec3> points;
    std::size_t corridor_polygons{};
    std::uint32_t status{}, straight_status{};
};
// Reuses retained authored generator and reviewed licensed dependency closure.
// Input is the compiled SOLID scene only; decals and fluids are never walkable
// surfaces. Point/model entities are not silently treated as collision assets.
// Atomic in-memory result; no files, executables, GUI or game are launched.
bool generate_map_navmeshes(const CompileResult &, const NavMeshOptions &, NavMeshResult &, std::string &error);
// Strict set8/tile16 ground and off-mesh validation retains the serialized
// link graph: no connectTile/repair call is made while loading/querying.
bool validate_map_navmesh(std::span<const std::uint8_t>, NavHullOutput &summary, std::string &error,
                          const std::atomic_bool *cancel = nullptr);
bool query_map_navmesh(std::span<const std::uint8_t>, Vec3 start, Vec3 goal, NavQueryResult &, std::string &error,
                       const std::atomic_bool *cancel = nullptr);
// Ground polygons of a serialized NavMesh for display: polygon i spans vertices[offsets[i]..offsets[i+1]).
struct NavMeshPolygons
{
    std::vector<Vec3> vertices;
    std::vector<std::uint32_t> offsets{0};
};
bool map_navmesh_polygons(std::span<const std::uint8_t>, NavMeshPolygons &, std::string &error,
                          const std::atomic_bool *cancel = nullptr);
// AI battle locations (Detour cells) of a serialized NavMesh, in world space.
bool map_navmesh_cells(std::span<const std::uint8_t>, std::vector<Vec3> &, std::string &error,
                       const std::atomic_bool *cancel = nullptr);
std::string map_navmesh_manifest(const NavMeshResult &, std::string_view mp_name);
// argv includes the command: map-navmesh-generate / -validate / -query.
int run_map_navmesh_cli(const std::vector<std::string> &args);
bsp::CandidateNavmeshCallback make_candidate_navmesh_callback(NavMeshOptions options = {});
void test_map_navmesh();
}
