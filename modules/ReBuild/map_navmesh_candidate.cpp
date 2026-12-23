// Original in-process adapter to the map candidate job's explicit nav stage.
#include "formats/map_navmesh.hpp"
#include "foundation/map_naming.hpp"
namespace rsr::map
{
bsp::CandidateNavmeshCallback make_candidate_navmesh_callback(NavMeshOptions options)
{
    return [options = std::move(options)](const CompileResult &scene, std::string_view map,
                                          bsp::CandidateNavmeshOutput &output, std::string &error,
                                          const std::atomic_bool *cancel) mutable {
        auto selected = options;
        selected.cancel = cancel ? cancel : options.cancel;
        NavMeshResult generated;
        if (!generate_map_navmeshes(scene, selected, generated, error))
            return false;
        try
        {
            bsp::CandidateNavmeshOutput staged;
            staged.manifest_json = map_navmesh_manifest(generated, map);
            staged.backend = "Bounded parallel Recast tiles; walkability: " + generated.walkability_backend;
            staged.warnings = std::move(generated.warnings);
            staged.alerts = std::move(generated.alerts);
            staged.parallel = generated.parallel;
            staged.hulls = generated.hulls.size();
            for (auto &hull : generated.hulls)
            {
                staged.tiles += hull.tiles;
                staged.polygons += hull.polygons;
                staged.islands += hull.islands;
                staged.files.push_back({map_layout_path("navmesh", map, hull.name), std::move(hull.bytes)});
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
    };
}
}
