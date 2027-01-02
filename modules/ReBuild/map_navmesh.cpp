// Original RUT navigation wrapper for Recast and Detour.
// SPDX-License-Identifier: MIT
// Recast/Detour dependency copyright/license notices remain in modules/ReBuild/map_navmesh.
#include "modules/ReBuild/map_navmesh/nav_prelude.hpp"
#include "foundation/job_log.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "foundation/core.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "Recast/Include/Recast.h"
#include "Detour/Include/DetourNavMesh.h"
#include "Detour/Include/DetourNavMeshBuilder.h"
#include "Detour/Include/DetourNavMeshQuery.h"
#include "Detour/Include/DetourNode.h"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <chrono>
#include <sstream>
#include <locale>
#include <queue>
#include <bit>
namespace rsr::map
{
namespace
{
static_assert(DT_NAVMESH_SET_VERSION == 8);
static_assert(sizeof(dtNavMeshSetHeader) == 56 && sizeof(dtMeshHeader) == 108 && sizeof(dtPoly) == 52 &&
              sizeof(dtLink) == 16 && sizeof(dtTileRef) == 4);
void require(bool condition, const char *text)
{
    if (!condition)
        throw Error(text);
}
void require(bool condition, const std::string &text)
{
    require(condition, text.c_str());
}
void statusOK(dtStatus status, const char *text)
{
    require(!dtStatusFailed(status), text);
}
std::mutex native_mutex;
const std::atomic_bool *native_cancel{};
std::size_t native_limit = 512ull * 1024 * 1024;
std::atomic_size_t native_peak{};
float slope_limit = 45.573f;
void cancelled()
{
    if (native_cancel && native_cancel->load())
        throw Error("Navigation generation cancelled");
}
struct NativeSession
{
    std::unique_lock<std::mutex> lock{native_mutex, std::defer_lock};
    explicit NativeSession(const std::atomic_bool *flag)
    {
        while (!lock.try_lock())
        {
            if (flag && flag->load())
                throw Error("Navigation request cancelled while waiting for native resources");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (flag && flag->load())
            throw Error("Navigation request cancelled");
        native_cancel = flag;
    }
    ~NativeSession() { native_cancel = nullptr; }
};
struct Log : rcContext
{
    bool bad = false;
    void doLog(rcLogCategory category, const char *, rdSizeType) override
    {
        if (category >= RC_LOG_WARNING)
            bad = true;
    }
};
// Engine actor hull table (NavHull order): name, actor radius/height/step climb (world units), voxel cell size and
// height (cs, ch), Detour cell resolution and traverse-table count per hull, as the native generator emits them.
struct Hull
{
    const char *name;
    float radius, height, climb, cs, ch;
    int resolution, tables;
};
const Hull hulls[] = {{"small", 16, 72, 18, 8, 4, 16, 5},
                      {"med_short", 40, 72, 18, 8, 4, 8, 1},
                      {"medium", 48, 150, 32, 8, 4, 8, 1},
                      {"large", 60, 235, 80, 15, 7.5f, 4, 1},
                      {"extra_large", 80, 235, 80, 15, 7.5f, 4, 1}};
// Recast build profile shared by every hull: region filtering (voxel cells), contour simplification, the
// polygon vertex count the persisted Detour format stores (6), and detail sampling in cell units.
struct NavBuildProfile
{
    int min_region_area, merge_region_area, max_edge_length;
    float max_simplification_error;
    int max_verts_per_poly;
    float detail_sample_cells, detail_error_cells;
};
constexpr NavBuildProfile build_profile{16, 64, 0, 0.1f, 6, 6, 3};
constexpr std::uint32_t all_hulls_mask = (1u << std::size(hulls)) - 1;
struct Geometry
{
    std::vector<rdVec3D> vertices;
    std::vector<int> triangles;
    std::vector<unsigned char> walkable;
    // Nonzero for source triangles with no area at float32 precision; they are never binned
    // into tiles (rasterizing a sliver would only add a false obstacle line).
    std::vector<unsigned char> skip;
    rdVec3D low, high;
};
using NavPtr = std::unique_ptr<dtNavMesh, decltype(&dtFreeNavMesh)>;
template <class T> using RecastPtr = std::unique_ptr<T, void (*)(T *)>;
static bool noTraversal(const dtTraverseTableCreateParams *, const dtLink *, int)
{
    return false;
}
// Native allocations of 1 tile build. Recast frees its working buffers itself only when it returns, so a build that runs
// out of memory in the middle leaves some behind; the scope returns those to the budget. A tile is built by 1 thread.
struct TileAllocations;
struct alignas(std::max_align_t) Allocation
{
    std::size_t bytes;
    TileAllocations *owner;
    Allocation *previous, *next;
};
thread_local TileAllocations *tile_allocations{};
struct TileAllocations
{
    Allocation *first{};
    TileAllocations() { tile_allocations = this; }
    TileAllocations(const TileAllocations &) = delete;
    TileAllocations &operator=(const TileAllocations &) = delete;
    void add(Allocation *a)
    {
        a->next = first;
        if (first)
            first->previous = a;
        first = a;
    }
    void remove(Allocation *a)
    {
        (a->previous ? a->previous->next : first) = a->next;
        if (a->next)
            a->next->previous = a->previous;
        a->owner = nullptr;
    }
    // The finished tile outlives the build.
    void keep(void *pointer)
    {
        if (pointer)
            remove(static_cast<Allocation *>(pointer) - 1);
    }
    ~TileAllocations();
};
static std::atomic_size_t allocatedBytes{};
static void reserve_native(std::size_t bytes)
{
    cancelled();
    auto current = allocatedBytes.load();
    for (;;)
    {
        if (current > native_limit || bytes > native_limit - current)
            throw std::bad_alloc();
        if (allocatedBytes.compare_exchange_weak(current, current + bytes))
            break;
    }
    auto peak = native_peak.load();
    while (peak < current + bytes && !native_peak.compare_exchange_weak(peak, current + bytes))
    {
    };
}
static void *boundedAllocation(rdSizeType requested, rdAllocHint)
{
    require(requested >= 0, "Negative Recast allocation request");
    auto bytes = std::max<std::size_t>(1, static_cast<std::size_t>(requested));
    if (bytes > 128 * 1024 * 1024)
        throw std::bad_alloc();
    reserve_native(bytes);
    auto *header = static_cast<Allocation *>(std::malloc(sizeof(Allocation) + bytes));
    if (!header)
    {
        allocatedBytes.fetch_sub(bytes);
        throw std::bad_alloc();
    }
    *header = {bytes, tile_allocations, nullptr, nullptr};
    if (header->owner)
        header->owner->add(header);
    return header + 1;
}
static void boundedFree(void *pointer)
{
    if (!pointer)
        return;
    auto *header = static_cast<Allocation *>(pointer) - 1;
    if (header->owner)
        header->owner->remove(header);
    allocatedBytes.fetch_sub(header->bytes);
    std::free(header);
}
TileAllocations::~TileAllocations()
{
    tile_allocations = nullptr;
    while (first)
        boundedFree(first + 1);
}
struct ScratchReservation
{
    std::size_t bytes;
    explicit ScratchReservation(std::size_t value) : bytes(value) { reserve_native(bytes); }
    ~ScratchReservation() { allocatedBytes.fetch_sub(bytes); }
};
// Budget left for the scratch of a parallel stage.
static std::size_t free_native()
{
    const auto used = allocatedBytes.load();
    if (used >= native_limit || native_limit - used < map_parallel_min_memory)
        throw std::bad_alloc();
    return std::min(native_limit - used, map_parallel_max_memory);
}
// A stage whose jobs only write their part of the output.
static ParallelOptions navWork(const NavMeshOptions &options)
{
    ParallelOptions work;
    work.workers = options.workers;
    work.bytes_per_worker = 1;
    work.cancel = options.cancel;
    return work;
}
struct TileData
{
    std::unique_ptr<unsigned char, decltype(&rdFree)> data{nullptr, rdFree};
    int size{};
    // Inputs that select off-mesh links for this tile, recorded so an identical
    // rebuild can be recognised: Detour tile bounds and included link indices.
    rdVec3D bmin{}, bmax{};
    std::vector<unsigned> links;
    // Recast reported recoverable warnings; the detail mesh needed the unsampled fallback.
    bool warned{}, coarse{};
};
// Pristine (pre-addTile) tile bytes from one generate() of a hull. buildTile is
// a pure function of geometry, hull, exclusions and the links it includes, so a
// later generate() over the same grid reuses any tile whose link inputs match.
struct TileCache
{
    const Geometry *mesh{};
    const void *hull{};
    std::vector<NavExclusion> exclusions;
    std::vector<NavTraversal> traversals;
    std::vector<TileData> tiles;
    std::unique_ptr<ScratchReservation> memory;
};
static bool sameTraversal(const NavTraversal &a, const NavTraversal &b)
{
    return a.start.x == b.start.x && a.start.y == b.start.y && a.start.z == b.start.z && a.end.x == b.end.x &&
           a.end.y == b.end.y && a.end.z == b.end.z && a.radius == b.radius && a.hull_mask == b.hull_mask &&
           a.traverse_type == b.traverse_type && a.bidirectional == b.bidirectional && a.optional == b.optional &&
           a.from_end == b.from_end && a.reference.x == b.reference.x && a.reference.y == b.reference.y &&
           a.reference.z == b.reference.z;
}
// Off-mesh link selection for one tile. The builder owns [xmin,xmax), while
// calcTileLoc runs from high X down; seam landings move into the reserved tile.
static bool traversalInTile(const NavTraversal &jump, const Geometry &mesh, float width, const rdVec3D &bmin,
                            const rdVec3D &bmax, rdVec3D &a, rdVec3D &b, bool &starts)
{
    a = rdVec3D(float(jump.start.x), float(jump.start.y), float(jump.start.z));
    b = rdVec3D(float(jump.end.x), float(jump.end.y), float(jump.end.z));
    if (std::fmod(mesh.high.x - b.x, width) == 0)
        b.x = std::nextafter(b.x + 0.03125f, std::numeric_limits<float>::infinity());
    starts = rdClassifyPointOutsideBounds(&a, &bmin, &bmax) == 0xff;
    return starts || rdClassifyPointOutsideBounds(&b, &bmin, &bmax) == 0xff;
}

// dtPolyRef is 32-bit (DT_POLYREF64 off): salt, tile and poly indices share it. The S3 engine
// gives the salt whatever the indices leave and sets no minimum. Tiles start at salt 1 and every reference is
// compared with it, so 1 salt bit is the least that works. This is the only bound on tiles and polygons.
constexpr unsigned navMinSaltBits = 1;
constexpr unsigned navIndexBits = unsigned(sizeof(dtPolyRef) * 8) - navMinSaltBits;
constexpr int navMaxTilePolys =
    int(std::min(std::uint64_t(1) << navIndexBits, std::uint64_t((std::numeric_limits<int>::max)())));
static bool navIndexBitsFit(int maxTiles, int maxPolys)
{
    return maxTiles > 0 && maxPolys > 0 &&
           rdIlog2(rdNextPow2(unsigned(maxTiles))) + rdIlog2(rdNextPow2(unsigned(maxPolys))) <= navIndexBits;
}
constexpr int tileCells = 64;
static int clearance(const Hull &hull)
{
    return static_cast<int>(std::ceil(hull.radius / hull.cs)) + 1;
}

// Recast tiles have a border. Index triangles against the padded bounds, in
// input order, so shared edges see the same triangles regardless of scheduling.
// Detour here numbers tiles from high X toward low X, and from low Y upward.
template <class Emit>
static void binTriangles(const Geometry &mesh, const Hull &hull, int width, int height, std::size_t first,
                         std::size_t last, Emit emit)
{
    const float step = tileCells * hull.cs, pad = (clearance(hull) + 3) * hull.cs;
    for (std::size_t t = first; t < last; ++t)
    {
        if (!(t & 4095))
            cancelled();
        if (!mesh.skip.empty() && mesh.skip[t])
            continue;
        const auto *v = mesh.vertices.data() + 3 * t;
        float x0 = std::min({v[0].x, v[1].x, v[2].x}), x1 = std::max({v[0].x, v[1].x, v[2].x});
        float y0 = std::min({v[0].y, v[1].y, v[2].y}), y1 = std::max({v[0].y, v[1].y, v[2].y});
        int left = std::max(0, int((mesh.high.x - x1 - pad) / step) - 1);
        int right = std::min(width - 1, int((mesh.high.x - x0 + pad) / step) + 1);
        int bottom = std::max(0, int((y0 - mesh.low.y - pad) / step) - 1);
        int top = std::min(height - 1, int((y1 - mesh.low.y + pad) / step) + 1);
        for (int y = bottom; y <= top; ++y)
        {
            if (y1 < mesh.low.y + y * step - pad || y0 > mesh.low.y + (y + 1) * step + pad)
                continue;
            for (int x = left; x <= right; ++x)
            {
                if (x1 < mesh.high.x - (x + 1) * step - pad || x0 > mesh.high.x - x * step + pad)
                    continue;
                emit(y * width + x, static_cast<unsigned>(t));
            }
        }
    }
}

static TileData buildTile(const Geometry &mesh, const Hull &hull, int tx, int ty, int maxPolys,
                          std::span<const unsigned> refs, const NavMeshOptions &options, unsigned hullBit)
{
    cancelled();
    if (refs.empty())
        return {};
    TileAllocations allocations;
    TileData result;
    Log log;
    rcConfig cfg{};
    cfg.cs = hull.cs;
    cfg.ch = hull.ch;
    cfg.tileSize = tileCells;
    cfg.walkableHeight = static_cast<int>(std::ceil(hull.height / cfg.ch));
    cfg.walkableClimb = static_cast<int>(std::floor(hull.climb / cfg.ch));
    // PATCH: one conservative voxel protects the physical hull from simplified corners.
    cfg.walkableRadius = clearance(hull);
    cfg.borderSize = cfg.walkableRadius + 3;
    cfg.width = cfg.height = tileCells + cfg.borderSize * 2;
    cfg.walkableSlopeAngle = slope_limit;
    cfg.minRegionArea = build_profile.min_region_area;
    cfg.mergeRegionArea = build_profile.merge_region_area;
    cfg.maxEdgeLen = build_profile.max_edge_length;
    cfg.maxSimplificationError = build_profile.max_simplification_error;
    cfg.maxVertsPerPoly = build_profile.max_verts_per_poly;
    cfg.detailSampleDist = cfg.cs * build_profile.detail_sample_cells;
    cfg.detailSampleMaxError = cfg.ch * build_profile.detail_error_cells;
    const float width = tileCells * cfg.cs, border = cfg.borderSize * cfg.cs;
    cfg.bmin.init(mesh.high.x - (tx + 1) * width - border, mesh.low.y + ty * width - border, mesh.low.z);
    cfg.bmax.init(mesh.high.x - tx * width + border, mesh.low.y + (ty + 1) * width + border, mesh.high.z + hull.height);
    require((cfg.bmax.z - cfg.bmin.z) / cfg.ch < 65530, "Vertical map extent exceeds compact span precision");
    ScratchReservation scratch(refs.size() * (3 * sizeof(int) + 1));
    std::vector<int> triangles(refs.size() * 3);
    std::vector<unsigned char> areas(refs.size());
    for (std::size_t i = 0; i < refs.size(); ++i)
    {
        std::copy_n(mesh.triangles.data() + refs[i] * 3, 3, triangles.data() + i * 3);
        areas[i] = mesh.walkable[refs[i]];
    }
    cancelled();
    RecastPtr<rcHeightfield> solid(rcAllocHeightfield(), rcFreeHeightField);
    require(solid != nullptr &&
                rcCreateHeightfield(&log, *solid, cfg.width, cfg.height, &cfg.bmin, &cfg.bmax, cfg.cs, cfg.ch),
            "Heightfield allocation failed");
    require(rcRasterizeTriangles(&log, mesh.vertices.data(), static_cast<int>(mesh.vertices.size()), triangles.data(),
                                 areas.data(), static_cast<int>(areas.size()), *solid, cfg.walkableClimb),
            "Rasterization failed");
    rcFilterLowHangingWalkableObstacles(&log, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&log, cfg.walkableHeight, cfg.walkableClimb, false,
                       *solid); // PATCH: SDK default preserves shallow stairs.
    rcFilterWalkableLowHeightSpans(&log, cfg.walkableHeight, *solid);
    int spanCount = rcGetHeightFieldSpanCount(&log, *solid);
    if (!spanCount)
        return {};
    RecastPtr<rcCompactHeightfield> compact(rcAllocCompactHeightfield(), rcFreeCompactHeightfield);
    require(rcBuildCompactHeightfield(&log, cfg.walkableHeight, cfg.walkableClimb, *solid, *compact),
            "Compact heightfield failed");
    solid.reset();
    for (const auto &block : options.exclusions)
    {
        if (!(block.hull_mask & hullBit))
            continue;
        const auto &lo = block.bounds.minimum;
        const auto &hi = block.bounds.maximum;
        if (hi.x < cfg.bmin.x || lo.x > cfg.bmax.x || hi.y < cfg.bmin.y || lo.y > cfg.bmax.y ||
            hi.z + cfg.ch < cfg.bmin.z || lo.z > cfg.bmax.z)
            continue;
        // A span stores foot height. Include the actor's head volume and
        // allow a voxel for the upward rounding of the supporting surface.
        rdVec3D low(float(lo.x), float(lo.y), float(lo.z - hull.height));
        rdVec3D high(float(hi.x), float(hi.y), float(hi.z + cfg.ch));
        rcMarkBoxArea(&log, &low, &high, 0, RC_NULL_AREA, *compact);
    }
    require(rcErodeWalkableArea(&log, cfg.walkableRadius, *compact), "Radius erosion failed");
    require(rcBuildDistanceField(&log, *compact) &&
                rcBuildRegions(&log, *compact, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea),
            "Region generation failed");
    RecastPtr<rcContourSet> contours(rcAllocContourSet(), rcFreeContourSet);
    require(rcBuildContours(&log, *compact, cfg.maxSimplificationError, cfg.maxEdgeLen, *contours),
            "Contour generation failed");
    // Recast warnings (unmerged holes, bad outlines, skipped contour triangulation) leave the
    // rest of the tile valid; the affected spot is omitted from the walkable surface and the
    // tile is reported instead of failing the whole build.
    if (!contours->nconts)
    {
        result.warned = log.bad;
        return result;
    }
    size_t maxTriangles = 0, maxVertices = 0;
    for (int i = 0; i < contours->nconts; i++)
    {
        require(contours->conts[i].nverts >= 0, "Invalid contour");
        maxVertices += contours->conts[i].nverts;
        if (contours->conts[i].nverts >= 3)
            maxTriangles += contours->conts[i].nverts - 2;
    }
    require(maxVertices < 65535 && maxTriangles * 6 < 65535, "Tile contour complexity exceeds 16-bit adjacency limits");
    RecastPtr<rcPolyMesh> poly(rcAllocPolyMesh(), rcFreePolyMesh);
    require(rcBuildPolyMesh(&log, *contours, 6, *poly), "Polygon generation failed");
    if (!poly->npolys)
        return {};
    require(poly->npolys <= maxPolys && poly->nverts < 65535, "Tile polygon reference limit exceeded");
    result.warned = log.bad;
    // Degenerate Delaunay samples can produce dangling detail faces. Rebuild
    // detail only, preserving the polygon topology and height error bounds.
    // The final spacing 0 takes no height samples: each polygon is triangulated from its
    // own vertices (no Delaunay step), so the tile still builds with coarser detail heights.
    RecastPtr<rcPolyMeshDetail> detail(nullptr, rcFreePolyMeshDetail);
    for (float spacing : {cfg.detailSampleDist, cfg.cs * 5, cfg.cs * 7, cfg.cs * 4, cfg.cs * 3, cfg.cs * 8, cfg.cs * 12,
                          cfg.cs * 16, cfg.cs * 32, 0.f})
    {
        Log detailLog;
        detail.reset(rcAllocPolyMeshDetail());
        require(detail &&
                    rcBuildPolyMeshDetail(&detailLog, *poly, *compact, spacing, cfg.detailSampleMaxError, *detail),
                "Detail generation failed");
        if (!detailLog.bad)
        {
            result.coarse = spacing == 0.f;
            break;
        }
        detail.reset();
    }
    require(detail != nullptr, "Recast reported ambiguous detail geometry after resampling; no output published");
    for (int i = 0; i < poly->npolys; i++)
    {
        poly->areas[i] = DT_POLYAREA_GROUND;
        poly->flags[i] |= DT_POLYFLAGS_WALK;
        if (poly->surfa[i] <= RC_POLY_SURFAREA_TOO_SMALL_THRESHOLD)
            poly->flags[i] |= DT_POLYFLAGS_TOO_SMALL;
        for (int edge = 0; edge < poly->nvp; edge++)
        {
            unsigned short neighbour = poly->polys[i * poly->nvp * 2 + poly->nvp + edge];
            if ((neighbour & 0x8000) && (neighbour & 0xf) != 0xf)
                poly->flags[i] |= DT_POLYFLAGS_HAS_NEIGHBOUR;
        }
    }
    dtNavMeshCreateParams params{};
    params.verts = poly->verts;
    params.vertCount = poly->nverts;
    params.polys = poly->polys;
    params.polyFlags = poly->flags;
    params.polyAreas = poly->areas;
    params.surfAreas = poly->surfa;
    params.polyCount = poly->npolys;
    params.nvp = poly->nvp;
    params.cellResolution = hull.resolution;
    params.detailMeshes = detail->meshes;
    params.detailVerts = detail->verts;
    params.detailVertsCount = detail->nverts;
    params.detailTris = detail->tris;
    params.detailTriCount = detail->ntris;
    params.walkableHeight = hull.height;
    params.walkableRadius = hull.radius;
    params.walkableClimb = hull.climb;
    params.tileX = tx;
    params.tileY = ty;
    params.tileLayer = 0;
    params.bmin = poly->bmin;
    params.bmax = poly->bmax;
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;
    std::vector<rdVec3D> endpoints, refPositions;
    std::vector<float> radii, yaws;
    std::vector<unsigned short> flags, ids;
    std::vector<unsigned char> areasJump, directions, types, orders;
    int startingHere = 0;
    std::vector<unsigned> included;
    for (std::size_t i = 0; i < options.traversals.size(); ++i)
    {
        const auto &jump = options.traversals[i];
        if (!(jump.hull_mask & hullBit))
            continue;
        rdVec3D a, b;
        bool starts = false;
        if (!traversalInTile(jump, mesh, width, params.bmin, params.bmax, a, b, starts))
            continue;
        included.push_back(static_cast<unsigned>(i));
        startingHere += starts;
        endpoints.push_back(a);
        endpoints.push_back(b);
        auto yaw = dtCalcOffMeshRefYaw(&a, &b);
        refPositions.push_back(
            rdVec3D(float(jump.reference.x), float(jump.reference.y), float(jump.reference.z)));
        yaws.push_back(yaw);
        radii.push_back(jump.radius);
        flags.push_back(DT_POLYFLAGS_JUMP);
        areasJump.push_back(DT_POLYAREA_JUMP);
        // Set 8 links both ends during construction, even for one-way drops.
        directions.push_back(DT_OFFMESH_CON_BIDIR);
        orders.push_back(0);
        types.push_back(static_cast<unsigned char>(nav_link_type(jump)));
        ids.push_back(static_cast<unsigned short>(i + 1));
    }
    require(params.vertCount + startingHere * 2 < 65535 && params.polyCount + startingHere <= maxPolys,
            "Too many off-mesh links in a navigation tile");
    params.offMeshConVerts = endpoints.data();
    params.offMeshConRefPos = refPositions.data();
    params.offMeshConRefYaw = yaws.data();
    params.offMeshConRad = radii.data();
    params.offMeshConFlags = flags.data();
    params.offMeshConAreas = areasJump.data();
    params.offMeshConDir = directions.data();
    params.offMeshConOrders = orders.data();
    params.offMeshConJumps = types.data();
    params.offMeshConUserID = ids.data();
    params.offMeshConCount = static_cast<int>(ids.size());
    unsigned char *data = nullptr;
    int size = 0;
    const bool created = dtCreateNavMeshData(&params, &data, &size);
    constexpr int maxCells = (std::numeric_limits<decltype(dtPoly::endCell)>::max)();
    require(params.cellCount <= maxCells,
            "Navigation tile " + std::to_string(tx) + ", " + std::to_string(ty) + " (" + hull.name + ") has " +
                std::to_string(params.cellCount) + " battle location cells; the 16-bit cell range of a polygon allows " +
                std::to_string(maxCells));
    require(created, "Detour tile serialization failed");
    allocations.keep(data);
    result.data.reset(data);
    result.size = size;
    result.bmin = params.bmin;
    result.bmax = params.bmax;
    result.links = std::move(included);
    return result;
}

static void connectTraversals(dtNavMesh &nav, std::span<const NavTraversal> links, unsigned hullBit)
{
    std::vector<bool> linked(links.size());
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        auto *tile = nav.getTile(t);
        if (!tile->header || !tile->header->offMeshConCount)
            continue;
        cancelled();
        statusOK(nav.connectOffMeshLinks(nav.getTileRef(tile)), "Detour failed to connect navigation jumps");
        for (int i = 0; i < tile->header->offMeshConCount; ++i)
        {
            const auto &con = tile->offMeshCons[i];
            const auto &poly = tile->polys[con.poly];
            require(con.userId && con.userId <= links.size() && !linked[con.userId - 1], "Duplicate navigation jump");
            if (!(poly.flags & DT_POLYFLAGS_JUMP_LINKED))
                throw Error("Navigation jump " + std::to_string(con.userId) +
                            " cannot snap both feet positions to walkable ground");
            linked[con.userId - 1] = true;
        }
    }
    for (std::size_t i = 0; i < links.size(); ++i)
        if ((links[i].hull_mask & hullBit) && !linked[i] && !links[i].optional)
            throw Error("Navigation jump " + std::to_string(i + 1) + " starts outside walkable tile bounds");
}

// Keep the initial group labels for isolated landing polygons. Set 8 has no
// per-connection direction field, so remove only the entry link a 1 way link lacks.
// Both exit edges must remain for Detour's portal endpoint lookup.
// Each table is the reachability of 1 way of moving, so it only follows the link types that way can cross.
static void finalizeTraversals(dtNavMesh &nav, std::span<const NavTraversal> links, std::size_t hull)
{
    const auto &params = *nav.getParams();
    const int groups = params.polyGroupCount;
    struct Edge
    {
        unsigned short to;
        unsigned char type;
    };
    std::vector<std::vector<Edge>> graph(groups);
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        auto *tile = nav.getTile(t);
        if (!tile->header)
            continue;
        for (int i = 0; i < tile->header->offMeshConCount; ++i)
        {
            const auto &con = tile->offMeshCons[i];
            const auto &jump = tile->polys[con.poly];
            const auto jumpRef = nav.getPolyRefBase(tile) | con.poly;
            dtPolyRef ends[2]{};
            for (auto k = jump.firstLink; k != DT_NULL_LINK; k = tile->links[k].next)
            {
                const auto &edge = tile->links[k];
                require(edge.edge < 2, "Invalid off-mesh endpoint");
                ends[edge.edge] = edge.ref;
            }
            require(ends[0] && ends[1] && ends[0] != ends[1], "Navigation jump requires 2 distinct ground polygons");
            const auto &link = links[con.userId - 1];
            const int entry = link.from_end ? 1 : 0;
            for (int j = 0; j < 2; ++j)
            {
                auto *ground = nav.getTile(static_cast<int>(nav.decodePolyIdTile(ends[j])));
                auto &poly = ground->polys[nav.decodePolyIdPoly(ends[j])];
                require(jump.groupId < groups && poly.groupId < groups, "Invalid navigation traversal group");
                graph[jump.groupId].push_back({poly.groupId, con.traverseType});
                if (j == entry || link.bidirectional)
                {
                    graph[poly.groupId].push_back({jump.groupId, con.traverseType});
                    continue;
                }
                auto *cursor = &poly.firstLink;
                while (*cursor != DT_NULL_LINK && ground->links[*cursor].ref != jumpRef)
                    cursor = &ground->links[*cursor].next;
                require(*cursor != DT_NULL_LINK, "Missing reverse navigation jump entry");
                const auto removed = *cursor;
                *cursor = ground->links[removed].next;
                ground->freeLink(removed);
            }
        }
    }
    // Disjoint-set union is symmetric. Add the directed transitive closure
    // to the existing self-reachability bits for each selected hull table.
    std::vector<unsigned short> queue;
    for (int table = 0; table < params.traverseTableCount; ++table)
    {
        std::vector<int> seen(groups, -1);
        for (unsigned short src = 0; src < groups; ++src)
        {
            if (graph[src].empty())
                continue;
            cancelled();
            queue.clear();
            queue.push_back(src);
            seen[src] = src;
            for (std::size_t i = 0; i < queue.size(); ++i)
                for (const auto &edge : graph[queue[i]])
                {
                    const auto dst = edge.to;
                    if (seen[dst] == src || !nav_table_crosses(hull, std::size_t(table), edge.type))
                        continue;
                    seen[dst] = src;
                    queue.push_back(dst);
                    const int cell = dtCalcTraverseTableCellIndex(groups, src, dst);
                    nav.getTraverseTables()[table][cell] |= static_cast<int>(1u << (dst & 31));
                }
        }
    }
}

// What the builds of 1 hull report.
struct HullReport
{
    std::vector<std::string> warnings, alerts;
    ParallelStats parallel;
    std::size_t warned_tiles{}, coarse_tiles{};
};
#include "rb_nav_clearance.inl"
#include "rb_nav_traverse_fit.inl"
#include "rb_nav_discovery.inl"
static NavPtr generate(const Geometry &mesh, const Hull &hull, const NavMeshOptions &options, HullReport &report,
                       TileCache *reuse = nullptr, TileCache *keep = nullptr)
{
    for (const auto &jump : options.traversals)
    {
        require(jump.hull_mask && !(jump.hull_mask & ~all_hulls_mask), "Invalid traversal hull mask");
        require(jump.traverse_type < DT_MAX_TRAVERSE_TYPES && jump.traverse_type != DT_RESERVED_TRAVERSE_TYPE,
                "Invalid or reserved traversal activity");
        {
            const auto &nav = ai_navigation_profile();
            require(std::isfinite(jump.radius) && jump.radius >= nav.radius_min && jump.radius <= nav.radius_max,
                    ("Traversal radius must be " + std::to_string(nav.radius_min) + ".." +
                     std::to_string(nav.radius_max) + " (foundation/profiles/rebuild/ai-navigation.json)")
                        .c_str());
        }
        for (double v : {jump.start.x, jump.start.y, jump.start.z, jump.end.x, jump.end.y, jump.end.z})
            require(std::isfinite(v), "Invalid traversal endpoint");
        require(length(jump.end - jump.start) > 1e-4, "Traversal endpoints must differ");
    }
    const float tileWidth = hull.cs * 64;
    int width = std::max(1, static_cast<int>(std::ceil((mesh.high.x - mesh.low.x) / tileWidth)));
    int height = std::max(1, static_cast<int>(std::ceil((mesh.high.y - mesh.low.y) / tileWidth)));
    require(static_cast<long long>(width) * height <= (std::numeric_limits<int>::max)(),
            "Navigation grid tile count exceeds the int tile index");
    const auto tileCount = static_cast<std::size_t>(width * height);
    ScratchReservation tileMemory(tileCount * sizeof(TileData));
    std::vector<TileData> tiles(tileCount);
    {
        // Parts of the triangle list are indexed at the same time, each with its own count per tile; the counts of all
        // parts together stay within 1 per triangle. A tile lists its triangles in input order, as 1 pass would.
        const auto count = mesh.walkable.size();
        const auto parts = std::clamp<std::size_t>(count / tileCount, 1, std::size_t(map_available_cpus()) * 4);
        const auto bin = [&](auto emit) {
            map_parallel_for(parts, navWork(options), [&](std::size_t part) {
                binTriangles(mesh, hull, width, height, count * part / parts, count * (part + 1) / parts,
                             [&](int tile, unsigned triangle) { emit(part * tileCount + tile, triangle); });
            });
            cancelled();
        };
        ScratchReservation indexMemory((tileCount * (parts + 1) + 1) * sizeof(std::size_t));
        std::vector<std::size_t> offsets(tileCount + 1), cursors(tileCount * parts);
        bin([&](std::size_t slot, unsigned) { ++cursors[slot]; });
        std::size_t total = 0, largest = 0;
        for (std::size_t tile = 0; tile < tileCount; ++tile)
        {
            offsets[tile] = total;
            for (std::size_t part = 0; part < parts; ++part)
                total += std::exchange(cursors[part * tileCount + tile], total);
            largest = std::max(largest, total - offsets[tile]);
        }
        offsets[tileCount] = total;
        require(total <= native_limit / sizeof(unsigned), "Navigation triangle index exceeds memory budget");
        ScratchReservation refMemory(total * sizeof(unsigned));
        std::vector<unsigned> refs(total);
        bin([&](std::size_t slot, unsigned triangle) { refs[cursors[slot]++] = triangle; });
        const unsigned hullBit = 1u << (&hull - hulls);
        // Reuse a previous build of this exact grid when only off-mesh links were
        // added or changed. A tile is kept only if it selects the same links with
        // identical content; empty tiles return before link selection.
        std::vector<unsigned char> reused;
        if (reuse && reuse->mesh == &mesh && reuse->hull == &hull && reuse->tiles.size() == tileCount &&
            reuse->exclusions.size() == options.exclusions.size() &&
            std::equal(reuse->exclusions.begin(), reuse->exclusions.end(), options.exclusions.begin(),
                       [](const NavExclusion &a, const NavExclusion &b) {
                           const auto &p = a.bounds, &q = b.bounds;
                           return a.hull_mask == b.hull_mask && p.minimum.x == q.minimum.x &&
                                  p.minimum.y == q.minimum.y && p.minimum.z == q.minimum.z &&
                                  p.maximum.x == q.maximum.x && p.maximum.y == q.maximum.y &&
                                  p.maximum.z == q.maximum.z;
                       }))
        {
            reused.assign(tileCount, 1);
            const float linkWidth = tileCells * hull.cs;
            auto check = map_parallel_for(tileCount, navWork(options), [&](std::size_t i) {
                auto &old = reuse->tiles[i];
                if (!old.data)
                    return;
                std::size_t k = 0;
                bool same = true;
                for (std::size_t j = 0; same && j < options.traversals.size(); ++j)
                {
                    const auto &jump = options.traversals[j];
                    rdVec3D a, b;
                    bool starts = false;
                    if (!(jump.hull_mask & hullBit) ||
                        !traversalInTile(jump, mesh, linkWidth, old.bmin, old.bmax, a, b, starts))
                        continue;
                    same = k < old.links.size() && old.links[k] == j && j < reuse->traversals.size() &&
                           sameTraversal(jump, reuse->traversals[j]);
                    ++k;
                }
                if (!same || k != old.links.size())
                {
                    reused[i] = 0;
                    old = TileData{}; // release stale bytes before rebuilding
                }
            });
            merge_parallel_stats(report.parallel, check);
        }
        // Dense tiles first: the dynamic job queue then ends on light tiles rather
        // than one heavy tile on an idle pool. Results stay indexed by tile.
        std::vector<unsigned> order(tileCount);
        for (std::size_t i = 0; i < tileCount; ++i)
            order[i] = static_cast<unsigned>(i);
        std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) {
            return offsets[a + 1] - offsets[a] > offsets[b + 1] - offsets[b];
        });
        // What a tile needs beyond its triangles shows only while it is built. One that finds the budget taken is built
        // again with half as many beside it, down to alone.
        ParallelOptions workers;
        workers.workers = options.workers;
        workers.cancel = options.cancel;
        while (!order.empty())
        {
            workers.memory_budget_bytes = free_native();
            workers.bytes_per_worker =
                std::clamp<std::size_t>(largest * (3 * sizeof(int) + 1), 1, workers.memory_budget_bytes);
            std::mutex postponed_mutex;
            std::vector<unsigned> postponed;
            auto stats = map_parallel_for(order.size(), workers, [&](std::size_t job) {
                const std::size_t i = order[job];
                if (!reused.empty() && reused[i])
                {
                    tiles[i] = std::move(reuse->tiles[i]);
                    return;
                }
                const auto part = std::span<const unsigned>(refs).subspan(offsets[i], offsets[i + 1] - offsets[i]);
                try
                {
                    tiles[i] = buildTile(mesh, hull, static_cast<int>(i % width), static_cast<int>(i / width),
                                         navMaxTilePolys, part, options, hullBit);
                }
                catch (const std::bad_alloc &)
                {
                    std::lock_guard lock(postponed_mutex);
                    postponed.push_back(order[job]);
                }
            });
            merge_parallel_stats(report.parallel, stats);
            cancelled();
            if (!postponed.empty() && stats.workers <= 1)
                throw std::bad_alloc();
            workers.workers = std::max(1u, stats.workers / 2);
            order = std::move(postponed);
        }
        for (const auto &tile : tiles)
        {
            report.warned_tiles += tile.warned;
            report.coarse_tiles += tile.coarse;
        }
        if (reuse)
            *reuse = TileCache{};
    }
    // Keep pristine tile bytes (Detour writes links into them on addTile) for a
    // later rebuild of this hull. Opportunistic: dropped if the budget is short.
    if (keep)
    {
        *keep = TileCache{};
        try
        {
            keep->memory = std::make_unique<ScratchReservation>(tileCount * sizeof(TileData));
            keep->tiles.resize(tileCount);
            for (std::size_t i = 0; i < tileCount; ++i)
            {
                const auto &tile = tiles[i];
                auto &copy = keep->tiles[i];
                if (!tile.data)
                    continue;
                auto *bytes = static_cast<unsigned char *>(rdAlloc(tile.size, RD_ALLOC_PERM));
                if (!bytes)
                    throw std::bad_alloc();
                std::memcpy(bytes, tile.data.get(), static_cast<std::size_t>(tile.size));
                copy.data.reset(bytes);
                copy.size = tile.size;
                copy.bmin = tile.bmin;
                copy.bmax = tile.bmax;
                copy.links = tile.links;
            }
            keep->traversals = options.traversals;
            keep->exclusions = options.exclusions;
            keep->mesh = &mesh;
            keep->hull = &hull;
        }
        catch (const std::bad_alloc &)
        {
            *keep = TileCache{};
        }
    }
    // Allocate references for occupied tiles on large, sparse maps. Preserve
    // the original reference partition for maps within the old grid size.
    // Cell references (AI battle locations) put the cell index in the polygon bits, so those bits hold both counts.
    int active = 0, peakPolys = 0, peakCells = 0;
    for (const auto &tile : tiles)
        if (tile.data)
        {
            ++active;
            const auto &tileHeader = *reinterpret_cast<const dtMeshHeader *>(tile.data.get());
            peakPolys = std::max(peakPolys, tileHeader.polyCount);
            peakCells = std::max(peakCells, tileHeader.maxCellCount);
        }
    require(active > 0, "Hull has no walkable surface");
    dtNavMeshParams params{};
    params.orig.init(mesh.high.x, mesh.low.y, mesh.low.z);
    params.tileWidth = params.tileHeight = tileWidth;
    params.maxTiles = rdNextPow2(tileCount <= 1024 ? width * height : active);
    params.maxPolys = int(rdNextPow2(unsigned(std::max({1, peakPolys, peakCells}))));
    require(navIndexBitsFit(params.maxTiles, params.maxPolys),
            "Navigation tiles x polygons or cells per tile exceed the 32-bit Detour reference (1 bit is reserved for the "
            "tile salt): " +
                std::to_string(params.maxTiles) + " tiles, at most " + std::to_string(peakPolys) + " polygons and " +
                std::to_string(peakCells) + " cells in a tile");
    NavPtr nav(dtAllocNavMesh(), dtFreeNavMesh);
    require(nav != nullptr, "NavMesh allocation failed");
    statusOK(nav->init(&params), "NavMesh initialization failed");
    // Stable y/x commit order preserves references and serialized links even
    // when independent Recast tile jobs finish in a different worker order.
    for (auto &tile : tiles)
        if (tile.data)
        {
            cancelled();
            dtTileRef reference = 0;
            statusOK(nav->addTile(tile.data.get(), tile.size, DT_TILE_FREE_DATA, 0, &reference),
                     "Detour rejected generated tile");
            tile.data.release();
            statusOK(nav->connectTile(reference), "Detour tile connections failed");
        }
    require(nav->getTileCount() > 0, "Hull has no walkable surface");
    if (!options.traversals.empty())
        connectTraversals(*nav, options.traversals, 1u << (&hull - hulls));
    dtDisjointSet sets[DT_MAX_TRAVERSE_TABLES];
    dtTraverseTableCreateParams grouping{};
    grouping.nav = nav.get();
    grouping.sets = sets;
    grouping.tableCount = hull.tables;
    grouping.canTraverse = noTraversal;
    require(dtCreateDisjointPolyGroups(&grouping) && sets[0].getSetCount() <= 2048, "Too many navigation islands");
    require(dtCreateTraverseTableData(&grouping), "Navigation group table generation failed");
    if (!options.traversals.empty())
        finalizeTraversals(*nav, options.traversals, std::size_t(&hull - hulls));
    return nav;
}
static void validatePersistedLinks(const dtNavMesh &nav)
{
    // PATCH: the Apex loader retains serialized links. Never rebuild them here,
    // since doing so could hide a broken writer or disconnected saved graph.
    struct JumpEdges
    {
        dtPolyRef incoming[2]{}, outgoing[2]{};
    };
    std::unordered_map<dtPolyRef, JumpEdges> jumps;
    for (int tileIndex = 0; tileIndex < nav.getMaxTiles(); tileIndex++)
    {
        const auto *tile = nav.getTile(tileIndex);
        if (!tile->header)
            continue;
        std::vector<bool> owned(tile->header->maxLinkCount, false);
        for (int polygon = 0; polygon < tile->header->polyCount; polygon++)
        {
            const auto &poly = tile->polys[polygon];
            std::vector<bool> edges(poly.vertCount, false);
            for (unsigned int index = poly.firstLink; index != DT_NULL_LINK; index = tile->links[index].next)
            {
                require(index < static_cast<unsigned int>(tile->header->maxLinkCount) && !owned[index],
                        "Cyclic or multiply-owned persisted link");
                owned[index] = true;
                const auto &link = tile->links[index];
                require(link.ref && nav.isValidPolyRef(link.ref), "Persisted link has invalid target reference/salt");
                const dtMeshTile *targetTile = nullptr;
                const dtPoly *targetPoly = nullptr;
                statusOK(nav.getTileAndPolyByRef(link.ref, &targetTile, &targetPoly), "Persisted target lookup failed");
                if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                {
                    auto &jump = jumps[nav.getPolyRefBase(tile) | dtPolyRef(polygon)];
                    require(targetPoly->getType() == DT_POLYTYPE_GROUND && link.edge < 2 && !jump.outgoing[link.edge] &&
                                !link.hasTraverseType(),
                            "Invalid off-mesh exit");
                    jump.outgoing[link.edge] = link.ref;
                    continue;
                }
                if (targetPoly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                {
                    const auto *con = nav.getOffMeshConnectionByRef(link.ref);
                    auto &jump = jumps[link.ref];
                    const auto order = dtIsTraverseTypeOffMesh(link.traverseType);
                    require(con && link.edge == 0xff && link.getTraverseType() == con->traverseType &&
                                (order == DT_OFFMESH_CON_TRAVERSE_ON_POLY || order == DT_OFFMESH_CON_TRAVERSE_ON_VERT),
                            "Invalid off-mesh entry");
                    auto &incoming = jump.incoming[order == DT_OFFMESH_CON_TRAVERSE_ON_VERT ? 1 : 0];
                    require(!incoming, "Duplicate off-mesh entry");
                    incoming = nav.getPolyRefBase(tile) | dtPolyRef(polygon);
                    continue;
                }
                require(link.edge < poly.vertCount && link.traverseType == DT_NULL_TRAVERSE_TYPE,
                        "Unsupported persisted link edge/type");
                const unsigned short neighbor = poly.neis[link.edge];
                if (link.side == 0xff)
                {
                    require(targetTile == tile && neighbor > 0 && !(neighbor & DT_EXT_LINK) &&
                                targetPoly == &tile->polys[neighbor - 1],
                            "Persisted internal link disagrees with polygon adjacency");
                }
                else
                {
                    require(link.side < 8 && (neighbor & DT_EXT_LINK) && (neighbor & 0xff) == link.side &&
                                link.bmin <= link.bmax,
                            "Persisted portal metadata invalid");
                    constexpr int dx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
                    constexpr int dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
                    require(targetTile->header->x == tile->header->x + dx[link.side] &&
                                targetTile->header->y == tile->header->y + dy[link.side],
                            "Persisted portal targets the wrong neighboring tile");
                }
                edges[link.edge] = true;
            }
            if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                require(poly.firstLink != DT_NULL_LINK, "Unlinked jump polygon");
            for (int edge = 0; edge < poly.vertCount; edge++)
                require(!poly.neis[edge] || (poly.neis[edge] & DT_EXT_LINK) || edges[edge],
                        "Missing persisted internal adjacency link");
        }
    }
    for (const auto &item : jumps)
    {
        const auto &j = item.second;
        require(j.outgoing[0] && j.outgoing[1] && j.outgoing[0] != j.outgoing[1] && (j.incoming[0] || j.incoming[1]) &&
                    (!j.incoming[0] || j.incoming[0] == j.outgoing[0]) &&
                    (!j.incoming[1] || j.incoming[1] == j.outgoing[1]),
                "Incomplete or mismatched off-mesh connection");
    }
}
struct SpanStream
{
    std::span<const std::uint8_t> bytes;
    std::size_t cursor{};
    bool okay = true;
    void read(char *target, std::streamsize count)
    {
        cancelled();
        if (count < 0 || std::uint64_t(count) > bytes.size() - cursor)
        {
            okay = false;
            return;
        }
        if (count)
            std::memcpy(target, bytes.data() + cursor, static_cast<std::size_t>(count));
        cursor += static_cast<std::size_t>(count);
    }
    explicit operator bool() const { return okay; }
    int peek() const { return cursor == bytes.size() ? std::char_traits<char>::eof() : int(bytes[cursor]); }
};
// Files written before cell ranges existed keep every range empty; they load unless `cell_ranges` is set, which a new
// bake requires.
static NavPtr loadGenerated(std::span<const std::uint8_t> bytes, bool cell_ranges = false)
{
    SpanStream stream{bytes};
    dtNavMeshSetHeader header{};
    stream.read(reinterpret_cast<char *>(&header), sizeof(header));
    require(bool(stream) && header.magic == DT_NAVMESH_SET_MAGIC && header.version == DT_NAVMESH_SET_VERSION,
            "Wrong navigation set version/magic");
    auto &params = header.params;
    require(header.numTiles > 0 && header.numTiles <= params.maxTiles && navIndexBitsFit(params.maxTiles, params.maxPolys),
            "Invalid navigation tile limits");
    require(rdVisfinite(&params.orig) && params.tileWidth > 0 && params.tileHeight > 0 &&
                std::isfinite(params.tileWidth) && std::isfinite(params.tileHeight),
            "Invalid tile dimensions");
    require(params.polyGroupCount >= 0 && params.polyGroupCount <= 2048 && params.traverseTableCount > 0 &&
                params.traverseTableCount <= DT_MAX_TRAVERSE_TABLES && params.traverseTableSize >= 0 &&
                params.traverseTableSize == dtCalcTraverseTableSize(params.polyGroupCount),
            "Invalid navigation table limits");
#if DT_NAVMESH_SET_VERSION >= 7
    require(params.hintCount == 0, "Offline query does not support hint records");
#endif
    NavPtr nav(dtAllocNavMesh(), dtFreeNavMesh);
    require(nav != nullptr, "Navigation reload allocation failed");
    statusOK(nav->init(&params), "Navigation load initialization failed");
    int expected_hull = -1;
    for (int i = 0; i < header.numTiles; i++)
    {
        dtNavMeshTileHeader frame{};
        stream.read(reinterpret_cast<char *>(&frame), sizeof(frame));
        require(bool(stream) && frame.tileRef && frame.dataSize >= static_cast<int>(sizeof(dtMeshHeader)) &&
                    frame.dataSize <= 16 * 1024 * 1024,
                "Invalid tile frame");
        require(nav->decodePolyIdSalt(frame.tileRef) > 0 &&
                    nav->decodePolyIdTile(frame.tileRef) < static_cast<unsigned>(params.maxTiles) &&
                    nav->decodePolyIdPoly(frame.tileRef) == 0,
                "Malformed persisted tile reference");
        std::unique_ptr<unsigned char, decltype(&rdFree)> data(
            static_cast<unsigned char *>(rdAlloc(frame.dataSize, RD_ALLOC_PERM)), rdFree);
        stream.read(reinterpret_cast<char *>(data.get()), frame.dataSize);
        require(bool(stream), "Truncated navigation tile");
        const auto &tile = *reinterpret_cast<dtMeshHeader *>(data.get());
        require(tile.magic == DT_NAVMESH_MAGIC && tile.version == DT_NAVMESH_VERSION && tile.polyCount > 0 &&
                    tile.polyCount <= params.maxPolys && tile.vertCount >= 3 && tile.vertCount < 65535,
                "Invalid tile identity or counts");
        require(tile.offMeshConCount >= 0 && tile.offMeshConCount < tile.polyCount &&
                    tile.offMeshBase == tile.polyCount - tile.offMeshConCount &&
                    tile.detailMeshCount == tile.offMeshBase && tile.detailVertCount >= 0 && tile.detailTriCount > 0 &&
                    tile.bvNodeCount >= 0 && tile.polyMapCount >= 0 && tile.polyMapCount <= 5 && tile.maxLinkCount > 0,
                "Unsupported or malformed tile structure");
        require(rdVisfinite(&tile.bmin) && rdVisfinite(&tile.bmax) && tile.bmin.x <= tile.bmax.x &&
                    tile.bmin.y <= tile.bmax.y && tile.bmin.z <= tile.bmax.z,
                "Invalid navigation bounds");
        require(std::isfinite(tile.bvQuantFactor) && tile.bvQuantFactor > 0 && tile.bvQuantFactor <= 1 &&
                    std::isfinite(tile.walkableRadius) && std::isfinite(tile.walkableHeight) &&
                    std::isfinite(tile.walkableClimb) && tile.walkableRadius > 0 && tile.walkableHeight > 0 &&
                    tile.walkableClimb >= 0,
                "Invalid navigation hull or BV quantization");
        int matched = -1;
        for (int h = 0; h < 5; ++h)
            if (tile.walkableHeight == hulls[h].height && tile.walkableRadius == hulls[h].radius &&
                tile.walkableClimb == hulls[h].climb)
                matched = h;
        require(matched >= 0 && (expected_hull < 0 || expected_hull == matched),
                "Mixed or unsupported Apex navigation hull dimensions");
        expected_hull = matched;
        require(tile.x >= 0 && tile.y >= 0 && tile.layer == 0,
                "Unsupported navigation tile coordinate/layer");
        uint64_t length = rdAlign4(sizeof(dtMeshHeader));
        auto take = [&](uint64_t count, uint64_t stride) {
            uint64_t offset = length;
            require(count <= 16 * 1024 * 1024 / stride, "Tile array count exceeds budget");
            length += (count * stride + 3) & ~uint64_t(3);
            require(length <= static_cast<uint64_t>(frame.dataSize), "Tile arrays exceed frame");
            return data.get() + offset;
        };
        const auto *verts = reinterpret_cast<const rdVec3D *>(take(tile.vertCount, sizeof(rdVec3D)));
        const auto *polys = reinterpret_cast<const dtPoly *>(take(tile.polyCount, sizeof(dtPoly)));
        take(static_cast<uint64_t>(tile.polyCount) * tile.polyMapCount, sizeof(int));
        take(tile.maxLinkCount, sizeof(dtLink));
        const auto *details = reinterpret_cast<const dtPolyDetail *>(take(tile.detailMeshCount, sizeof(dtPolyDetail)));
        const auto *detailVerts = reinterpret_cast<const rdVec3D *>(take(tile.detailVertCount, sizeof(rdVec3D)));
        const auto *triangles = take(tile.detailTriCount, 4);
        const auto *tree = reinterpret_cast<const dtBVNode *>(take(tile.bvNodeCount, sizeof(dtBVNode)));
        const auto *jumps =
            reinterpret_cast<const dtOffMeshConnection *>(take(tile.offMeshConCount, sizeof(dtOffMeshConnection)));
#if DT_NAVMESH_SET_VERSION >= 8
        require(tile.maxCellCount >= 0, "Invalid tile cell count");
        const auto *cells = reinterpret_cast<const dtCell *>(take(tile.maxCellCount, sizeof(dtCell)));
        std::int64_t ranged = 0;
        for (int p = 0; p < tile.polyCount; ++p)
        {
            const auto &poly = polys[p];
            if (poly.firstCell == poly.endCell)
                continue;
            require(p < tile.offMeshBase && poly.firstCell < poly.endCell && poly.endCell <= tile.maxCellCount,
                    "Navigation polygon cell range invalid");
            for (int c = poly.firstCell; c < poly.endCell; ++c)
                require(cells[c].polyIndex == unsigned(p), "Navigation cell is in another polygon's range");
            ranged += poly.endCell - poly.firstCell;
        }
        // Each ranged cell names its polygon, so no cell is counted twice and equal totals mean full coverage.
        require(ranged == tile.maxCellCount || (!ranged && !cell_ranges), "Navigation cells without a polygon range");
        require(!ranged || tile.maxCellCount <= params.maxPolys,
                "Navigation tile has more cells than its references can address: " + std::to_string(tile.maxCellCount) +
                    " cells, " + std::to_string(params.maxPolys) + " allowed");
        for (int c = 0; c < tile.maxCellCount; ++c)
            require(rdVisfinite(&cells[c].pos) && !cells[c].isOccupied() &&
                        cells[c].polyIndex < unsigned(tile.offMeshBase),
                    "Invalid navigation cell");
#endif
        require(length == static_cast<uint64_t>(frame.dataSize), "Unexpected tile data tail");
        for (int v = 0; v < tile.vertCount; v++)
            require(rdVisfinite(&verts[v]), "Nonfinite navigation vertex");
        for (int v = 0; v < tile.detailVertCount; v++)
            require(rdVisfinite(&detailVerts[v]), "Nonfinite detail vertex");
        for (int p = 0; p < tile.polyCount; p++)
        {
            const auto &poly = polys[p];
            if (p >= tile.offMeshBase)
            {
                const auto &j = jumps[p - tile.offMeshBase];
                require(poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION && poly.vertCount == 2 &&
                            poly.verts[0] < tile.vertCount && poly.verts[1] < tile.vertCount &&
                            (poly.flags & DT_POLYFLAGS_JUMP_LINKED) && j.poly == p && rdVisfinite(&j.posa) &&
                            rdVisfinite(&j.posb) && rdVisfinite(&j.refPos) && std::isfinite(j.refYaw) &&
                            std::isfinite(j.rad) && j.rad > 0 && j.traverseType < DT_MAX_TRAVERSE_TYPES &&
                            j.traverseType != DT_RESERVED_TRAVERSE_TYPE && j.hintIndex == DT_NULL_HINT,
                        "Malformed set 8 jump connection");
                continue;
            }
            const auto &detail = details[p];
            require(poly.getType() == DT_POLYTYPE_GROUND && poly.vertCount >= 3 && poly.vertCount <= 6,
                    "Unsupported navigation polygon");
            for (int edge = 0; edge < poly.vertCount; edge++)
            {
                require(poly.verts[edge] < tile.vertCount, "Navigation polygon vertex out of range");
                require((poly.neis[edge] & DT_EXT_LINK) || poly.neis[edge] <= tile.offMeshBase,
                        "Navigation adjacency out of range");
            }
            require(static_cast<uint64_t>(detail.vertBase) + detail.vertCount <=
                            static_cast<uint64_t>(tile.detailVertCount) &&
                        detail.triCount > 0 &&
                        static_cast<uint64_t>(detail.triBase) + detail.triCount <=
                            static_cast<uint64_t>(tile.detailTriCount),
                    "Detail polygon range invalid");
            for (int t = 0; t < detail.triCount; t++)
                for (int corner = 0; corner < 3; corner++)
                    require(triangles[(detail.triBase + t) * 4 + corner] < poly.vertCount + detail.vertCount,
                            "Detail triangle out of range");
        }
        for (int b = 0; b < tile.bvNodeCount; b++)
            require(tree[b].i >= 0 ? tree[b].i < tile.offMeshBase
                                   : static_cast<int64_t>(b) - tree[b].i <= tile.bvNodeCount,
                    "Invalid BV escape");
        dtTileRef reference = 0;
        statusOK(nav->addTile(data.get(), frame.dataSize, DT_TILE_FREE_DATA, frame.tileRef, &reference),
                 "Generated tile reload failed");
        data.release();
        // PATCH: retain writer-produced firstLink/next/ref data, matching Apex loading.
    }
#if DT_NAVMESH_SET_VERSION == 5
    for (int i = 0; i < params.polyGroupCount; i++)
    {
        int ignored;
        stream.read(reinterpret_cast<char *>(&ignored), 4);
        require(bool(stream), "Missing set5 group data");
    }
#endif
    if (params.polyGroupCount >= DT_MIN_POLY_GROUP_COUNT)
        for (int i = 0; i < params.traverseTableCount; i++)
        {
            int *table = static_cast<int *>(rdAlloc(params.traverseTableSize, RD_ALLOC_PERM));
            nav->setTraverseTable(i, table);
            stream.read(reinterpret_cast<char *>(table), params.traverseTableSize);
            require(bool(stream), "Truncated group table");
        }
    require(stream.peek() == std::char_traits<char>::eof(), "Unexpected navigation file tail");
    validatePersistedLinks(*nav);
    return nav;
}

static Bytes serialize(const dtNavMesh &nav)
{
    Bytes bytes;
    std::size_t size = sizeof(dtNavMeshSetHeader);
    for (int i = 0; i < nav.getMaxTiles(); ++i)
        if (const auto *tile = nav.getTile(i); tile->header)
            size += sizeof(dtNavMeshTileHeader) + static_cast<std::size_t>(tile->dataSize);
    size += static_cast<std::size_t>(nav.getParams()->traverseTableCount) *
            static_cast<std::size_t>(nav.getParams()->traverseTableSize);
    bytes.reserve(size);
    auto append = [&](const void *input, std::size_t count) {
        auto *first = static_cast<const std::uint8_t *>(input);
        bytes.insert(bytes.end(), first, first + count);
    };
    dtNavMeshSetHeader header{};
    header.magic = DT_NAVMESH_SET_MAGIC;
    header.version = 8;
    header.numTiles = nav.getTileCount();
    header.params = *nav.getParams();
    append(&header, sizeof(header));
    for (int i = 0; i < nav.getMaxTiles(); ++i)
    {
        cancelled();
        auto *tile = nav.getTile(i);
        if (!tile->header)
            continue;
        dtNavMeshTileHeader frame{};
        frame.tileRef = nav.getTileRef(tile);
        frame.dataSize = tile->dataSize;
        append(&frame, sizeof(frame));
        append(tile->data, static_cast<std::size_t>(tile->dataSize));
    }
    if (header.params.polyGroupCount >= DT_MIN_POLY_GROUP_COUNT)
        for (int i = 0; i < header.params.traverseTableCount; ++i)
            append(nav.getTraverseTables()[i], static_cast<std::size_t>(header.params.traverseTableSize));
    return bytes;
}
static NavHullOutput summarize(const dtNavMesh &nav)
{
    NavHullOutput output;
    output.tiles = static_cast<std::size_t>(nav.getTileCount());
    std::size_t polygons = 0;
    std::vector<std::size_t> first(static_cast<std::size_t>(nav.getMaxTiles())); // polygon number of each tile's first
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        auto *tile = nav.getTile(t);
        if (!tile->header)
            continue;
        output.off_mesh_connections += tile->header->offMeshConCount;
        first[t] = polygons;
        polygons += static_cast<std::size_t>(tile->header->polyCount);
    }
    output.polygons = polygons;
    std::vector<std::size_t> parent(polygons);
    for (std::size_t i = 0; i < parent.size(); ++i)
        parent[i] = i;
    auto root = [&](std::size_t i) {
        while (parent[i] != i)
        {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        cancelled();
        auto *tile = nav.getTile(t);
        if (!tile->header)
            continue;
        output.radius = tile->header->walkableRadius;
        output.height = tile->header->walkableHeight;
        output.climb = tile->header->walkableClimb;
        for (int p = 0; p < tile->header->polyCount; ++p)
        {
            const auto own = first[t] + p;
            for (unsigned link = tile->polys[p].firstLink; link != DT_NULL_LINK; link = tile->links[link].next)
            {
                const auto target = tile->links[link].ref;
                require(nav.isValidPolyRef(target), "Persisted link targets absent ground polygon");
                auto a = root(own), b = root(first[nav.decodePolyIdTile(target)] + nav.decodePolyIdPoly(target));
                parent[a] = b;
                ++output.persisted_links;
            }
        }
    }
    for (std::size_t i = 0; i < parent.size(); ++i)
        if (root(i) == i)
            ++output.islands;
    for (unsigned i = 0; i < std::size(hulls); ++i)
        if (std::abs(output.radius - hulls[i].radius) < .001f && std::abs(output.height - hulls[i].height) < .001f)
        {
            output.hull = static_cast<NavHull>(i);
            output.name = hulls[i].name;
            output.cell_size = hulls[i].cs;
            break;
        }
    require(!output.name.empty(), "Navigation actor dimensions do not match an Apex Season 3 hull");
    return output;
}
static std::size_t mesh_polygons(const dtNavMesh &nav)
{
    std::size_t polygons = 0;
    for (int t = 0; t < nav.getMaxTiles(); ++t)
    {
        const auto *tile = nav.getTile(t);
        if (tile && tile->header)
            polygons += static_cast<std::size_t>(tile->header->polyCount);
    }
    return polygons;
}
// Search nodes: one per mesh polygon, up to the node pool's index width (16-bit dtNodeIndex minus the null index).
static int query_nodes(const dtNavMesh &nav)
{
    return static_cast<int>(std::clamp<std::size_t>(mesh_polygons(nav), 1, static_cast<std::size_t>(DT_NULL_IDX) - 1));
}
static NavQueryResult query_native(const dtNavMesh &nav, Vec3 source, Vec3 target)
{
    for (double value : {source.x, source.y, source.z, target.x, target.y, target.z})
        require(std::isfinite(value), "Invalid navigation query coordinate");
    dtNavMeshQuery query;
    statusOK(query.init(&nav, query_nodes(nav)), "Navigation query allocation failed");
    rdVec3D start(float(source.x), float(source.y), float(source.z)),
        end(float(target.x), float(target.y), float(target.z)), nearestStart{}, nearestEnd{}, extents(32, 32, 128);
    dtQueryFilter filter;
    filter.setTraverseFlags(~0u);
    dtPolyRef startRef = 0, endRef = 0;
    statusOK(query.findNearestPoly(&start, &extents, &filter, &startRef, &nearestStart),
             "Navigation start query failed");
    statusOK(query.findNearestPoly(&end, &extents, &filter, &endRef, &nearestEnd), "Navigation goal query failed");
    NavQueryResult result;
    result.start_found = startRef != 0;
    result.goal_found = endRef != 0;
    if (startRef)
        result.snapped_start = {nearestStart.x, nearestStart.y, nearestStart.z};
    if (endRef)
        result.snapped_goal = {nearestEnd.x, nearestEnd.y, nearestEnd.z};
    // Corridor buffers hold every polygon of the mesh, so a path is never cut by buffer size; a straight path adds at
    // most one corner per corridor polygon plus the start point.
    const auto polygons = mesh_polygons(nav);
    const int capacity = static_cast<int>(std::min<std::size_t>(
        std::max<std::size_t>(polygons, 1), static_cast<std::size_t>((std::numeric_limits<int>::max)() - 1)));
    std::vector<dtPolyRef> path(capacity), refs(capacity + 1);
    std::vector<unsigned char> jumps(capacity), flags(capacity + 1), pointJumps(capacity + 1);
    std::vector<rdVec3D> points(capacity + 1);
    int count = 0, pointCount = 0;
    dtStatus status = DT_FAILURE, straightStatus = DT_FAILURE;
    if (startRef && endRef)
    {
        cancelled();
        status = query.findPath(startRef, endRef, &nearestStart, &nearestEnd, &filter, path.data(), jumps.data(),
                                &count, capacity);
        if (count > 0 && !dtStatusFailed(status))
            straightStatus =
                query.findStraightPath(&nearestStart, &nearestEnd, path.data(), jumps.data(), count, points.data(),
                                       flags.data(), refs.data(), pointJumps.data(), &pointCount, capacity + 1, 0, 0);
    }
    result.status = status;
    result.straight_status = straightStatus;
    result.corridor_polygons = static_cast<std::size_t>(count);
    result.partial = (status & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL | DT_OUT_OF_NODES)) != 0;
    result.reached_goal = count > 0 && path[count - 1] == endRef && !dtStatusFailed(status) && !result.partial &&
                          !dtStatusFailed(straightStatus) &&
                          !(straightStatus & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL | DT_OUT_OF_NODES));
    for (int i = 0; i < pointCount; ++i)
        result.points.push_back({points[i].x, points[i].y, points[i].z});
    return result;
}
// The collision hierarchy every hull checks its links against, built when first needed.
class SharedClearance
{
    const Geometry &mesh;
    const NavMeshOptions &options;
    std::mutex mutex;
    std::unique_ptr<ScratchReservation> memory;
    std::unique_ptr<JumpClearance> solids;

  public:
    SharedClearance(const Geometry &g, const NavMeshOptions &o) : mesh(g), options(o) {}
    const JumpClearance &get()
    {
        std::lock_guard lock(mutex);
        if (!solids)
        {
            auto reserved = std::make_unique<ScratchReservation>(mesh.walkable.size() * 24);
            solids = std::make_unique<JumpClearance>(mesh, navWork(options));
            memory = std::move(reserved);
        }
        return *solids;
    }
};
// Memory failures that are not failed allocations; less memory in use by other hulls can cure both.
struct BudgetError : Error
{
    using Error::Error;
};
struct HullRun
{
    unsigned hull{};
    HullReport report;
    std::optional<NavHullOutput> output;
    std::unique_ptr<ScratchReservation> memory; // of the output bytes
    std::exception_ptr error;
    bool memory_short{};
    void clear(std::atomic_size_t &output_bytes)
    {
        if (memory)
            output_bytes -= memory->bytes;
        memory.reset();
        output.reset();
        report = {};
        error = nullptr;
        memory_short = false;
    }
};
static void buildHull(const Geometry &geometry, const NavMeshOptions &options, SharedClearance &solids,
                      std::atomic_size_t &output_bytes, HullRun &run)
{
    cancelled();
    const auto i = run.hull;
    auto &report = run.report;
    // Discovery rebuilds this hull with added links; keep pristine
    // tiles so only tiles whose link selection changed are rebuilt.
    // The cache is optional: memory pressure falls back to a full rebuild.
    const bool discover = i == 0 && options.discover_traversals;
    auto placed = options;
    if (!options.traversals.empty())
        fitTraversals(solids.get(), i, placed, report);
    TileCache cache;
    NavPtr nav{nullptr, dtFreeNavMesh};
    try
    {
        nav = generate(geometry, hulls[i], placed, report, nullptr, discover ? &cache : nullptr);
    }
    catch (const std::bad_alloc &)
    {
        if (cache.tiles.empty())
            throw;
        cache = TileCache{};
        nav = generate(geometry, hulls[i], placed, report);
    }
    if (discover)
    {
        require(options.jump_type < nav_traverse_types && options.drop_type < nav_traverse_types &&
                    options.jump_type != nav_reserved_traverse && options.drop_type != nav_reserved_traverse,
                "Unsupported traversal activity");
        auto expanded = placed;
        try
        {
            discoverSmallJumps(*nav, solids.get(), expanded);
        }
        catch (const std::bad_alloc &)
        {
            if (cache.tiles.empty())
                throw;
            cache = TileCache{};
            expanded = placed;
            discoverSmallJumps(*nav, solids.get(), expanded);
        }
        if (expanded.traversals.size() > placed.traversals.size())
        {
            nav.reset();
            const bool cached = !cache.tiles.empty();
            try
            {
                nav = generate(geometry, hulls[i], expanded, report, cached ? &cache : nullptr);
            }
            catch (const std::bad_alloc &)
            {
                if (!cached)
                    throw;
                cache = TileCache{};
                nav = generate(geometry, hulls[i], expanded, report);
            }
        }
        cache = TileCache{};
    }
    auto bytes = serialize(*nav);
    nav.reset();
    const auto held = output_bytes.load();
    if (held >= native_limit || bytes.size() >= (native_limit - held) / 2)
        throw BudgetError("Navigation serialized output exceeds reload budget");
    // Reloading checks the links as they were written.
    auto reloaded = loadGenerated(bytes, true);
    auto summary = summarize(*reloaded);
    reloaded.reset();
    summary.bytes = std::move(bytes);
    run.memory = std::make_unique<ScratchReservation>(summary.bytes.size());
    output_bytes += summary.bytes.size();
    if (summary.islands > 1)
    {
        report.warnings.push_back(summary.name + ": " + std::to_string(summary.islands) +
                                  " disconnected navigation islands; inspect intentional gaps, seams and inaccessible "
                                  "platforms.");
        report.alerts.push_back(report.warnings.back());
    }
    run.output = std::move(summary);
}
}
bool generate_map_navmeshes(const CompileResult &scene, const NavMeshOptions &requested, NavMeshResult &result,
                            std::string &error)
{
    try
    {
        // Exclusion volumes are authored data: unusable ones are reported and skipped,
        // reversed corners are reordered, and unknown hull bits are ignored, instead of
        // failing the whole navigation build.
        NavMeshOptions options = requested;
        std::vector<std::string> exclusion_notes;
        options.exclusions.clear();
        options.exclusions.reserve(requested.exclusions.size());
        for (std::size_t n = 0; n < requested.exclusions.size(); ++n)
        {
            auto block = requested.exclusions[n];
            auto &lo = block.bounds.minimum;
            auto &hi = block.bounds.maximum;
            bool finite = true;
            for (double v : {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z})
                finite = finite && std::isfinite(v);
            const auto label = "Navigation exclusion " + std::to_string(n + 1) +
                               (finite ? " at (" + std::to_string(std::lround(lo.x)) + " " +
                                             std::to_string(std::lround(lo.y)) + " " +
                                             std::to_string(std::lround(lo.z)) + ")"
                                       : std::string());
            if (!finite)
            {
                exclusion_notes.push_back(label + " has non-finite bounds and was skipped.");
                continue;
            }
            if (block.hull_mask & ~all_hulls_mask)
            {
                exclusion_notes.push_back(label + " names unknown hulls; only the supported hulls are blocked.");
                block.hull_mask &= all_hulls_mask;
            }
            if (!block.hull_mask)
            {
                exclusion_notes.push_back(label + " blocks no supported hull and was skipped.");
                continue;
            }
            if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z)
            {
                exclusion_notes.push_back(label + " had reversed corners; they were reordered.");
                const Vec3 a = lo, b = hi;
                lo = {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
                hi = {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
            }
            if (!(lo.x < hi.x && lo.y < hi.y && lo.z < hi.z))
            {
                exclusion_notes.push_back(label + " has no volume (flat on one axis) and was skipped.");
                continue;
            }
            options.exclusions.push_back(block);
        }
        require(!options.discover_traversals || (options.hull_mask & 1), "Traversal discovery requires the Small hull");
        require(scene.success && !scene.world_triangles.empty(),
                "Navigation requires a successful nonempty SOLID compile scene");
        require(options.hull_mask && !(options.hull_mask & ~all_hulls_mask),
                "Navigation hull mask must select supported Apex hulls");
        require(options.memory_budget_bytes >= navmesh_min_memory && options.memory_budget_bytes <= navmesh_max_memory,
                "Navigation memory budget requires64..1024MiB");
        require(std::isfinite(options.max_slope_degrees) && options.max_slope_degrees >= 1 &&
                    options.max_slope_degrees <= 60,
                "Navigation maximum slope requires1..60 degrees");
        NativeSession session(options.cancel);
        rdAllocSetCustom(boundedAllocation, boundedFree);
        require(!allocatedBytes.load(), "Native navigation allocations survived a previous request");
        native_peak = 0;
        slope_limit = options.max_slope_degrees;
        Geometry geometry;
        std::vector<std::string> prop_notes;
        auto prop_triangles = nav_prop_triangles(options, prop_notes);
        // NPCs walk on and bump into the clips that stop them, such as the ramps over stairs.
        std::vector<const CompileTriangle *> clips;
        for (const auto &t : scene.clip_triangles)
            if (t.contents & contents_monster_clip)
                clips.push_back(&t);
        const auto world_count = scene.world_triangles.size(), clip_first = world_count + prop_triangles.size();
        auto count = clip_first + clips.size();
        const auto geometry_bytes = count * (3 * (sizeof(rdVec3D) + sizeof(int)) + 1);
        require(geometry_bytes < options.memory_budget_bytes / 2, "Navigation input exceeds admitted geometry memory");
        native_limit = options.memory_budget_bytes - geometry_bytes;
        geometry.vertices.resize(count * 3);
        geometry.triangles.resize(count * 3);
        geometry.skip.assign(count, 0);
        NavMeshResult staged;
        staged.warnings.insert(staged.warnings.end(), exclusion_notes.begin(), exclusion_notes.end());
        staged.warnings.insert(staged.warnings.end(), prop_notes.begin(), prop_notes.end());
        staged.alerts.insert(staged.alerts.end(), prop_notes.begin(), prop_notes.end());
        staged.source_triangles = count;
        for (const auto &diagnostic : scene.diagnostics)
            if (diagnostic.severity == CompileDiagnostic::Severity::Warning)
                staged.warnings.push_back("Source compile: " + diagnostic.message);
        staged.parallel = map_parallel_for((count + 255) / 256, navWork(options), [&](std::size_t job) {
            for (auto i = job * 256; i < std::min(count, (job + 1) * 256); ++i)
            {
                // A prop's corners are in winding order already; the other triangles say with normals where they face.
                const bool prop = i >= world_count && i < clip_first;
                NavTriangle points;
                Vec3 normal{};
                if (prop)
                    points = prop_triangles[i - world_count];
                else
                    for (unsigned c = 0; c < 3; ++c)
                    {
                        const auto &corner =
                            (i < world_count ? scene.world_triangles[i] : *clips[i - clip_first]).vertices[c];
                        points[c] = corner.position;
                        normal = normal + corner.normal;
                    }
                for (unsigned c = 0; c < 3; ++c)
                {
                    for (double v : {points[c].x, points[c].y, points[c].z})
                        require(std::isfinite(v), "Invalid navigation source coordinate");
                }
                auto winding = cross(points[1] - points[0], points[2] - points[0]);
                // A zero-area triangle has no walkable or blocking surface; it is kept out of
                // the tiles and counted in the warnings instead of failing the build.
                const bool flat = !(length(winding) > 1e-8);
                if (!prop && !flat && dot(winding, normal) < 0)
                    std::swap(points[1], points[2]);
                for (unsigned c = 0; c < 3; ++c)
                {
                    const auto p = points[c];
                    geometry.vertices[i * 3 + c] = rdVec3D(float(p.x), float(p.y), float(p.z));
                    geometry.triangles[i * 3 + c] = static_cast<int>(i * 3 + c);
                }
                auto a = geometry.vertices[i * 3], b = geometry.vertices[i * 3 + 1], c = geometry.vertices[i * 3 + 2];
                Vec3 af{a.x, a.y, a.z}, bf{b.x, b.y, b.z}, cf{c.x, c.y, c.z};
                if (flat || !(length(cross(bf - af, cf - af)) > 1e-8))
                    geometry.skip[i] = 1;
            }
        });
        cancelled();
        std::vector<NavTriangle>().swap(prop_triangles);
        rcCalcBounds(geometry.vertices.data(), static_cast<int>(geometry.vertices.size()), &geometry.low,
                     &geometry.high);
        geometry.walkable.resize(count);
        bool accelerated = false;
        if (options.walkability_prepass)
        {
            std::vector<std::uint8_t> classes;
            std::string backend, why;
            try
            {
                accelerated = options.walkability_prepass(scene.world_triangles, options.max_slope_degrees, classes,
                                                          backend, why);
                if (accelerated)
                {
                    require(classes.size() == world_count && backend.size() <= 128,
                            "Navigation accelerator returned invalid classification extent/backend");
                    // Prop triangles are not in the accelerator's scene: uncertain, so the CPU classifies them.
                    classes.resize(count, 2);
                    for (auto value : classes)
                        require(value <= 2, "Navigation accelerator returned unsupported triangle class");
                    staged.walkability_backend = backend.empty() ? "Frontend accelerator" : backend;
                    Log log;
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        if (classes[i] == 2)
                        {
                            rcMarkWalkableTriangles(&log, options.max_slope_degrees, geometry.vertices.data(),
                                                    static_cast<int>(geometry.vertices.size()),
                                                    geometry.triangles.data() + i * 3, 1, geometry.walkable.data() + i,
                                                    false);
                            ++staged.cpu_boundary_triangles;
                        }
                        else
                        {
                            geometry.walkable[i] = classes[i] ? RC_WALKABLE_AREA : RC_NULL_AREA;
                            ++staged.accelerated_triangles;
                        }
                    }
                }
            }
            catch (const std::exception &e)
            {
                accelerated = false;
                why = e.what();
            }
            if (!accelerated)
            {
                staged.walkability_backend = "CPU";
                staged.accelerated_triangles = staged.cpu_boundary_triangles = 0;
                std::fill(geometry.walkable.begin(), geometry.walkable.end(), std::uint8_t{0});
                staged.warnings.push_back("Navigation walkability accelerator unavailable; CPU fallback: " +
                                          why.substr(0, 512));
            }
        }
        if (!accelerated)
        {
            constexpr std::size_t slice = 4096;
            map_parallel_for((count + slice - 1) / slice, navWork(options), [&](std::size_t job) {
                Log log;
                const auto first = job * slice;
                rcMarkWalkableTriangles(&log, options.max_slope_degrees, geometry.vertices.data(),
                                        static_cast<int>(geometry.vertices.size()), geometry.triangles.data() + first * 3,
                                        static_cast<int>(std::min(slice, count - first)),
                                        geometry.walkable.data() + first, false);
            });
        }
        cancelled();
        SharedClearance solids(geometry, options);
        std::atomic_size_t output_bytes{};
        std::vector<HullRun> runs;
        for (unsigned i = 0; i < std::size(hulls); ++i)
            if (options.hull_mask & (1u << i))
                runs.emplace_back().hull = i;
        const auto attempt = [&](HullRun &run) {
            run.clear(output_bytes);
            try
            {
                rsr::job_log::item("navmesh", map_navmesh_hull_specs().at(run.hull).name,
                                   [&] { buildHull(geometry, options, solids, output_bytes, run); }, false);
            }
            catch (const std::bad_alloc &)
            {
                run.memory_short = true;
                run.error = std::current_exception();
            }
            catch (const BudgetError &)
            {
                run.memory_short = true;
                run.error = std::current_exception();
            }
            catch (...)
            {
                run.error = std::current_exception();
            }
        };
        const auto progress = [&](std::size_t done) {
            if (options.progress)
                options.progress(done, runs.size());
        };
        // Hulls share only the finished input, so each has its own thread and their tile jobs share the CPUs: the parts
        // of a hull that run on 1 thread overlap the tiles of the others. A request for fewer workers than there are
        // CPUs keeps to them, 1 hull at a time.
        const bool overlap = runs.size() > 1 && (!options.workers || options.workers >= map_available_cpus());
        if (overlap)
        {
            std::mutex mutex;
            std::condition_variable changed;
            std::size_t ended = 0, done = 0, reported = 0;
            const auto place = rsr::job_log::here;
            std::vector<Worker> threads;
            threads.reserve(runs.size() + 1);
            try
            {
                for (auto &run : runs)
                    threads.emplace_back([&] {
                        const rsr::job_log::Bind bound(place);
                        attempt(run);
                        std::lock_guard lock(mutex);
                        ++ended;
                        done += !run.error;
                        changed.notify_one();
                    });
            }
            catch (const std::system_error &)
            {
                // No thread to be had: the hulls without one are built below.
            }
            const auto started = threads.size();
            if (options.discover_traversals || !options.traversals.empty())
                try
                {
                    // Ready by the time a hull needs it. A failure here comes up again there.
                    threads.emplace_back([&] {
                        try
                        {
                            solids.get();
                        }
                        catch (const std::exception &)
                        {
                        }
                    });
                }
                catch (const std::system_error &)
                {
                }
            const PermitPause pause;
            std::unique_lock lock(mutex);
            while (ended < started || reported < done)
            {
                changed.wait(lock, [&] { return ended == started || reported < done; });
                while (reported < done)
                {
                    ++reported;
                    lock.unlock();
                    progress(reported);
                    lock.lock();
                }
            }
        }
        // Builds what is missing, 1 hull at a time. False when a hull does not fit in the budget.
        const auto in_order = [&] {
            for (auto &run : runs)
            {
                if (!run.output && (!run.error || run.memory_short))
                {
                    attempt(run);
                    if (run.output)
                        progress(std::size_t(std::count_if(runs.begin(), runs.end(),
                                                           [](const HullRun &r) { return r.output.has_value(); })));
                }
                if (run.memory_short)
                    return false;
                if (run.error)
                    std::rethrow_exception(run.error);
            }
            return true;
        };
        bool complete = in_order();
        if (!complete && overlap)
        {
            // Hulls that finished early hold their output. In hull order each has the most memory it can have.
            for (auto &run : runs)
                run.clear(output_bytes);
            complete = in_order();
        }
        if (!complete)
            for (const auto &run : runs)
                if (run.memory_short)
                    throw Error("NavMesh for " + std::string(hulls[run.hull].name) + " NPCs needs more than the " +
                                std::to_string(options.memory_budget_bytes >> 20) +
                                " MiB of navigation memory. Fix: raise the navigation memory.");
        std::size_t warned_tiles = 0, coarse_tiles = 0;
        for (auto &run : runs)
        {
            auto &report = run.report;
            staged.warnings.insert(staged.warnings.end(), report.warnings.begin(), report.warnings.end());
            staged.alerts.insert(staged.alerts.end(), report.alerts.begin(), report.alerts.end());
            merge_parallel_stats(staged.parallel, report.parallel);
            warned_tiles += report.warned_tiles;
            coarse_tiles += report.coarse_tiles;
            staged.hulls.push_back(std::move(*run.output));
        }
        if (!options.exclusions.empty())
            staged.warnings.push_back("Static navigation exclusion volumes submitted: " +
                                      std::to_string(options.exclusions.size()));
        if (const auto flat = std::count(geometry.skip.begin(), geometry.skip.end(), 1))
            staged.warnings.push_back(std::to_string(flat) +
                                      " zero-area solid triangles were left out of the navigation mesh.");
        if (const auto tiles = warned_tiles)
        {
            staged.warnings.push_back(
                std::to_string(tiles) +
                " navigation tiles had geometry Recast could not fully outline; those spots are not walkable for AI. "
                "Fix: close gaps or remove overlapping faces where NPCs should walk.");
            staged.alerts.push_back(staged.warnings.back());
        }
        if (const auto tiles = coarse_tiles)
            staged.warnings.push_back(std::to_string(tiles) +
                                      " navigation tiles use unsampled detail heights because sampled detail was "
                                      "ambiguous; AI foot placement there follows polygon corners.");
        staged.peak_native_bytes = native_peak.load();
        staged.warnings.push_back(
            "Native set8/tile16 and persisted-link validation passed offline; Apex loading and NPC locomotion remain "
            "unverified.");
        staged.warnings.push_back(
            "Only supplied solid geometry and exclusion bounds are baked. Dynamic obstacles require runtime handling. "
            "Off-mesh links require matching runtime traversal activities. Clearance intentionally includes one extra "
            "erosion cell.");
        if (!scene.water_volumes.empty())
            staged.warnings.push_back(
                "Water volumes are excluded as walkable surfaces: NPCs get no path across water.");
        cancelled();
        result = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_map_navmesh(std::span<const std::uint8_t> bytes, NavHullOutput &summary, std::string &error,
                          const std::atomic_bool *cancel)
{
    try
    {
        NativeSession session(cancel);
        rdAllocSetCustom(boundedAllocation, boundedFree);
        native_limit = 512ull * 1024 * 1024;
        auto nav = loadGenerated(bytes);
        auto staged = summarize(*nav);
        summary = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
std::vector<NavHullSpec> map_navmesh_hull_specs()
{
    std::vector<NavHullSpec> specs;
    for (unsigned i = 0; i < std::size(hulls); ++i)
        specs.push_back({static_cast<NavHull>(i), hulls[i].name, hulls[i].radius, hulls[i].height, hulls[i].climb});
    return specs;
}
bool map_navmesh_polygons(std::span<const std::uint8_t> bytes, NavMeshPolygons &output, std::string &error,
                          const std::atomic_bool *cancel)
{
    try
    {
        NativeSession session(cancel);
        rdAllocSetCustom(boundedAllocation, boundedFree);
        native_limit = navmesh_max_memory;
        auto nav = loadGenerated(bytes);
        NavMeshPolygons staged;
        for (int t = 0; t < nav->getMaxTiles(); ++t)
        {
            cancelled();
            const dtMeshTile *tile = std::as_const(*nav).getTile(t);
            if (!tile->header)
                continue;
            for (int p = 0; p < tile->header->polyCount; ++p)
            {
                const auto &poly = tile->polys[p];
                if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                    continue;
                for (unsigned v = 0; v < poly.vertCount; ++v)
                {
                    const auto &at = tile->verts[poly.verts[v]];
                    staged.vertices.push_back({at.x, at.y, at.z});
                }
                staged.offsets.push_back(std::uint32_t(staged.vertices.size()));
            }
        }
        output = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool map_navmesh_cells(std::span<const std::uint8_t> bytes, std::vector<Vec3> &output, std::string &error,
                       const std::atomic_bool *cancel)
{
    try
    {
        NativeSession session(cancel);
        rdAllocSetCustom(boundedAllocation, boundedFree);
        native_limit = navmesh_max_memory;
        auto nav = loadGenerated(bytes);
        std::vector<Vec3> staged;
        for (int t = 0; t < nav->getMaxTiles(); ++t)
        {
            cancelled();
            const dtMeshTile *tile = std::as_const(*nav).getTile(t);
            if (!tile->header)
                continue;
            for (int p = 0; p < tile->header->polyCount; ++p)
                for (int c = tile->polys[p].firstCell; c < tile->polys[p].endCell; ++c)
                {
                    const auto &at = tile->cells[c].pos;
                    staged.push_back({at.x, at.y, at.z});
                }
        }
        output = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool query_map_navmesh(std::span<const std::uint8_t> bytes, Vec3 start, Vec3 goal, NavQueryResult &output,
                       std::string &error, const std::atomic_bool *cancel)
{
    try
    {
        NativeSession session(cancel);
        rdAllocSetCustom(boundedAllocation, boundedFree);
        native_limit = 512ull * 1024 * 1024;
        auto nav = loadGenerated(bytes);
        auto staged = query_native(*nav, start, goal);
        output = std::move(staged);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
