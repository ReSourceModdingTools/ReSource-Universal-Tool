#pragma once
#include "formats/map_asset_isolation_pipeline.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/map_particle_precache.hpp"
#include "foundation/job_log.hpp"
#include <memory>

namespace rsr::map
{
struct MapBuildRequest
{
    MapModPackageOptions package;
    std::filesystem::path server_script;
};

struct MapBuildResult
{
    bsp::CandidateJobResult candidate;
    MapModPackageResult mod;
    std::string stage, error;
};

// Both publishers retain their existing independent verification and rollback.
// A package failure leaves the published candidate available for diagnosis.
inline bool build_s3_mod(const Document &document, MapBuildRequest request, bsp::CandidateJobOptions options,
                         const std::vector<std::filesystem::path> &paths, MapBuildResult &result)
{
    result = {};
    auto &package = request.package;
    try
    {
        result.stage = "MatchScript";
        package.match_script = read_map_match_script(request.server_script);
        result.stage = "Providers";
        auto providers = std::make_shared<const std::vector<Package>>(load_particle_provider_packages(paths));
        options.asset_isolation = make_candidate_asset_isolation_callback(providers);
        options.particle_precache = make_candidate_particle_precache_callback(providers, package.match_script);
        options.s3_gameplay = true;
        package.cancel = options.cancel;
        if (!bsp::compile_candidate(document, package.candidate_directory, package.map_name, result.candidate,
                                    result.error, std::move(options)))
        {
            result.stage = result.candidate.stage;
            return false;
        }
        result.stage = "Package";
        rsr::job_log::Item packing("stage", "Package", false, false);
        if (!package_map_mod(package, result.mod, result.error))
        {
            packing.fail(result.error);
            return false;
        }
        result.stage = "Published";
        return true;
    }
    catch (const std::exception &e)
    {
        result.error = e.what();
        return false;
    }
}
}
