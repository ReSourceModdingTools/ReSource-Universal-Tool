// Original focused integration fixture: generation, stored graph, seams and rejection.
#include "formats/map_navmesh.hpp"
#include "modules/ReBuild/map_navmesh/nav_prelude.hpp"
#include "Detour/Include/DetourNavMesh.h"
#include "Detour/Include/DetourNavMeshBuilder.h"
#include <algorithm>
#include <cstring>
#include <memory>
namespace rsr::map
{
namespace
{
using NavOwner = std::unique_ptr<dtNavMesh, decltype(&dtFreeNavMesh)>;
void cells_need(bool value, const char *why)
{
    if (!value)
        throw Error(std::string("Nav cells: ") + why);
}
NavOwner load_set(std::span<const std::uint8_t> bytes)
{
    dtNavMeshSetHeader header{};
    std::memcpy(&header, bytes.data(), sizeof(header));
    std::size_t cursor = sizeof(header);
    NavOwner nav(dtAllocNavMesh(), dtFreeNavMesh);
    cells_need(nav && !dtStatusFailed(nav->init(&header.params)), "the fixture set did not initialize");
    for (int t = 0; t < header.numTiles; ++t)
    {
        dtNavMeshTileHeader frame{};
        std::memcpy(&frame, bytes.data() + cursor, sizeof(frame));
        cursor += sizeof(frame);
        auto *data = static_cast<unsigned char *>(rdAlloc(frame.dataSize, RD_ALLOC_PERM));
        std::memcpy(data, bytes.data() + cursor, std::size_t(frame.dataSize));
        cursor += std::size_t(frame.dataSize);
        dtTileRef reference = 0;
        cells_need(!dtStatusFailed(nav->addTile(data, frame.dataSize, DT_TILE_FREE_DATA, frame.tileRef, &reference)),
                   "a fixture tile did not load");
    }
    return nav;
}
// Every cell is in exactly 1 polygon range and names that polygon. Returns the cell count.
int check_cells(const dtMeshTile &tile, int maxPolys)
{
    std::vector<int> owners(std::size_t(tile.header->maxCellCount));
    for (int p = 0; p < tile.header->polyCount; ++p)
    {
        const auto &poly = tile.polys[p];
        cells_need(poly.firstCell <= poly.endCell && poly.endCell <= tile.header->maxCellCount, "range out of bounds");
        cells_need(p < tile.header->offMeshBase || poly.firstCell == poly.endCell, "an off-mesh polygon has cells");
        for (int c = poly.firstCell; c < poly.endCell; ++c)
        {
            cells_need(tile.cells[c].polyIndex == unsigned(p) && !tile.cells[c].isOccupied(), "wrong cell in a range");
            ++owners[std::size_t(c)];
        }
    }
    cells_need(std::all_of(owners.begin(), owners.end(), [](int n) { return n == 1; }), "a cell is not in 1 range");
    cells_need(tile.header->maxCellCount <= maxPolys, "a cell index does not fit the reference");
    return tile.header->maxCellCount;
}
void test_nav_cells()
{
    // Smallest hull: 2 separate L-shaped platforms inside 1 tile. All hulls: 1 slab.
    const auto compiled = [](std::initializer_list<std::pair<Vec3, Vec3>> boxes) {
        Editor editor;
        for (const auto &[low, high] : boxes)
            editor.add_box(low, high);
        CompileOptions compile;
        compile.plan_lightmap_charts = false;
        auto scene = compile_scene(editor.document(), compile);
        cells_need(scene.success, "the fixture did not compile");
        return scene;
    };
    NavMeshOptions options;
    NavMeshResult result, platforms;
    std::string error;
    if (!generate_map_navmeshes(compiled({{{-512, -512, -32}, {512, 512, 0}}}), options, result, error))
        throw Error("Nav cells: " + error);
    cells_need(result.hulls.size() == map_navmesh_hull_specs().size(), "not every hull was generated");
    options.hull_mask = 1;
    if (!generate_map_navmeshes(compiled({{{16, 16, -32}, {144, 480, 0}},
                                          {{144, 16, -32}, {240, 144, 0}},
                                          {{368, 16, -32}, {496, 480, 0}},
                                          {{272, 16, -32}, {368, 144, 0}}}),
                                options, platforms, error))
        throw Error("Nav cells: " + error);
    result.hulls.push_back(std::move(platforms.hulls.front()));
    bool grown = false, rebuilt = false;
    for (const auto &hull : result.hulls)
    {
        auto nav = load_set(hull.bytes);
        const int maxPolys = nav->getParams()->maxPolys;
        int total = 0;
        for (int t = 0; t < nav->getMaxTiles(); ++t)
        {
            auto *tile = nav->getTile(t);
            if (!tile->header)
                continue;
            const int cells = check_cells(*tile, maxPolys);
            total += cells;
            grown |= cells > tile->header->polyCount;
            // Remove 1 platform from a tile that holds both: ranges must follow the new polygon and cell order.
            const auto dropped = tile->polys[0].groupId;
            int kept_cells = 0, kept_polys = 0;
            for (int p = 0; p < tile->header->polyCount; ++p)
                if (tile->polys[p].groupId != dropped)
                {
                    ++kept_polys;
                    kept_cells += tile->polys[p].endCell - tile->polys[p].firstCell;
                }
            if (!kept_polys)
                continue;
            for (int p = 0; p < tile->header->polyCount; ++p)
                if (auto &poly = tile->polys[p]; poly.groupId == dropped)
                {
                    poly.groupId = DT_UNLINKED_POLY_GROUP;
                    poly.flags |= DT_POLYFLAGS_DISABLED;
                    poly.firstLink = DT_NULL_LINK;
                }
            cells_need(dtUpdateNavMeshData(nav.get(), unsigned(t)), "a tile did not rebuild");
            cells_need(tile->header->polyCount == kept_polys && check_cells(*tile, maxPolys) == kept_cells,
                       "a tile rebuild lost or kept the wrong cells");
            rebuilt = true;
        }
        cells_need(total > 0, "a hull has no cells");
    }
    cells_need(grown, "no fixture tile has more cells than polygons");
    cells_need(rebuilt, "no fixture tile was rebuilt");
    // A range that reaches past its polygon's cells is refused.
    auto wrong = result.hulls.front().bytes;
    std::size_t at = sizeof(dtNavMeshSetHeader) + sizeof(dtNavMeshTileHeader);
    dtMeshHeader tile{};
    std::memcpy(&tile, wrong.data() + at, sizeof(tile));
    at += rdAlign4(sizeof(tile)) + rdAlign4(tile.vertCount * sizeof(rdVec3D));
    for (int p = 0; p < tile.polyCount; ++p, at += sizeof(dtPoly))
    {
        dtPoly poly{};
        std::memcpy(&poly, wrong.data() + at, sizeof(poly));
        if (poly.firstCell == poly.endCell)
            continue;
        ++poly.endCell;
        std::memcpy(wrong.data() + at, &poly, sizeof(poly));
        break;
    }
    NavHullOutput summary;
    cells_need(!validate_map_navmesh(wrong, summary, error), "a wrong cell range was accepted");
}
}
void test_map_navmesh()
{
    test_nav_cells();
    auto need = [](bool value, const std::string &why) {
        if (!value)
            throw Error(why);
    };
    Editor editor;
    editor.add_box({-128, -256, -32}, {1408, 256, 0});
    editor.add_box({624, -64, 0}, {656, 64, 160});
    editor.add_box({2048, -256, -32}, {2560, 256, 0});
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), compile);
    need(scene.success, "Nav fixture compile failed");
    NavMeshOptions options;
    options.hull_mask = 1;
    options.workers = 4;
    NavMeshResult generated;
    std::string error;
    need(generate_map_navmeshes(scene, options, generated, error), error);
    need(generated.hulls.size() == 1 && !generated.engine_ready,
         "Nav generation claimed runtime proof or wrong hull count");
    const auto &hull = generated.hulls.front();
    need(hull.tiles > 1 && hull.polygons > 1 && hull.persisted_links > 0 && hull.islands == 2 &&
             !generated.warnings.empty(),
         "Nav seam/island diagnostics incorrect");
    NavMeshResult serial;
    auto single = options;
    single.workers = 1;
    need(generate_map_navmeshes(scene, single, serial, error), error);
    need(serial.hulls.front().bytes == hull.bytes && generated.parallel.jobs > 1,
         "Parallel tile generation changed stable native bytes or did not dispatch tile jobs");
    NavMeshResult boundary;
    single.walkability_prepass = [](std::span<const CompileTriangle> triangles, float,
                                    std::vector<std::uint8_t> &classes, std::string &backend, std::string &) {
        classes.assign(triangles.size(), 2);
        backend = "Authored uncertain-boundary fixture";
        return true;
    };
    need(generate_map_navmeshes(scene, single, boundary, error), error);
    need(boundary.hulls.front().bytes == hull.bytes && boundary.cpu_boundary_triangles == scene.world_triangles.size(),
         "Uncertain accelerated slope classes did not use exact CPU fallback");
    NavHullOutput summary;
    need(validate_map_navmesh(hull.bytes, summary, error), error);
    need(summary.tiles == hull.tiles && summary.polygons == hull.polygons &&
             summary.persisted_links == hull.persisted_links && summary.islands == 2,
         "Saved NavMesh graph changed on reload");
    NavQueryResult route;
    need(query_map_navmesh(hull.bytes, {0, 0, 4}, {1280, 0, 4}, route, error), error);
    need(route.start_found && route.goal_found && route.reached_goal && !route.partial && route.points.size() >= 3,
         "Persisted NavMesh failed obstacle route across tile seams");
    for (auto point : route.points)
        need(!(point.x > 600 && point.x < 680 && point.y > -80 && point.y < 80),
             "Navigation path cut through authored obstacle clearance");
    need(query_map_navmesh(hull.bytes, {0, 0, 4}, {2304, 0, 4}, route, error), error);
    need(route.start_found && route.goal_found && !route.reached_goal, "Disconnected island was reported reachable");
    // Safe interior probes on each side of the512-unit tile seams. These exclude
    // boundary erosion and the deliberate obstacle; no continuous-coverage claim.
    for (double x : {480., 504., 520., 544., 992., 1016., 1032., 1056.})
    {
        need(query_map_navmesh(hull.bytes, {x, 160, 4}, {1280, 160, 4}, route, error), error);
        need(route.start_found && route.reached_goal && std::abs(route.snapped_start.x - x) < 1 &&
                 std::abs(route.snapped_start.y - 160) < 1,
             "Unexpected gap in known-safe tile seam corridor");
    }
    auto wrong = hull.bytes;
    wrong[4] = 5;
    need(!validate_map_navmesh(wrong, summary, error), "Wrong native set profile accepted");
    wrong = hull.bytes;
    wrong.pop_back();
    need(!validate_map_navmesh(wrong, summary, error), "Truncated native set accepted");
    // Poison an actually persisted link, proving reload validation does not
    // reconnect/reconstruct a good graph and accidentally conceal bad bytes.
    wrong = hull.bytes;
    std::size_t cursor = sizeof(dtNavMeshSetHeader);
    bool changed = false;
    dtNavMeshSetHeader header{};
    std::memcpy(&header, wrong.data(), sizeof(header));
    for (int t = 0; t < header.numTiles && !changed; ++t)
    {
        dtNavMeshTileHeader frame{};
        std::memcpy(&frame, wrong.data() + cursor, sizeof(frame));
        cursor += sizeof(frame);
        dtMeshHeader tile{};
        std::memcpy(&tile, wrong.data() + cursor, sizeof(tile));
        auto poly_at = cursor + rdAlign4(sizeof(tile)) + rdAlign4(tile.vertCount * sizeof(rdVec3D));
        for (int p = 0; p < tile.polyCount; ++p)
        {
            dtPoly polygon{};
            std::memcpy(&polygon, wrong.data() + poly_at + p * sizeof(polygon), sizeof(polygon));
            if (polygon.firstLink != DT_NULL_LINK)
            {
                auto links = poly_at + rdAlign4(tile.polyCount * sizeof(dtPoly)) +
                             rdAlign4(tile.polyCount * tile.polyMapCount * sizeof(int));
                std::uint32_t invalid = 0;
                std::memcpy(wrong.data() + links + polygon.firstLink * sizeof(dtLink), &invalid, 4);
                changed = true;
                break;
            }
        }
        cursor += static_cast<std::size_t>(frame.dataSize);
    }
    need(changed && !validate_map_navmesh(wrong, summary, error), "Broken persisted link was repaired or accepted");
    std::atomic_bool cancel{true};
    options.cancel = &cancel;
    auto sentinel = generated.hulls.front().bytes;
    need(!generate_map_navmeshes(scene, options, generated, error) && generated.hulls.front().bytes == sentinel,
         "Cancelled navigation request mutated published result");
}
}
