#pragma once
#include "formats/map_document.hpp"
#include "foundation/core.hpp"
#include "formats/map_bsp_job.hpp"
namespace rsr::map
{
struct ParticlePrecacheRequest
{
    std::string effect_name;
    std::vector<ObjectId> entities;
    bool server{}, client{};
    // False when the effect's provider closure is incomplete: its entities stay, its precache call is withheld
    // and ParticlePrecachePlan::alerts says why.
    bool precached = true;
};
struct ParticleProviderRequirement
{
    std::uint64_t guid{};
    std::string type, name;
    std::size_t package{}, asset{};
};
struct ParticlePrecachePlan
{
    std::string map_name, mod_id, callback_name;
    std::vector<ParticlePrecacheRequest> effects;
    std::vector<std::string> models;
    std::vector<ParticleProviderRequirement> providers;
    std::vector<std::string> provider_packages, blockers, warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    bool providers_ready{}, precache_scripts_ready{}, runtime_residency_verified{}, engine_ready{};
    // Standalone generated-mod script files only. Existing mods must compose their
    // one ModInit entrypoint and script list instead of overwriting either file.
    std::vector<OutputFile> files;
};
// Metadata/closure inspection of actual S3 EFCT2 providers; no GPU/CPU-preview
// admission, game launch, package request or automatic provider copying.
bool plan_particle_precache(const Document &document, std::string_view map_name, std::string_view mod_id,
                            std::span<const Package> providers, ParticlePrecachePlan &out, std::string &error);
std::vector<Package> load_particle_provider_packages(std::span<const fs::path> paths);
// Name references of one EFCT that the planner resolves by name (not GUID): render-model paths and, per
// element material, the native MATL names that can bind it (all lower case; exact, then shader families).
struct EfctProviderReferences
{
    std::vector<std::vector<std::string>> materials;
    std::vector<std::string> models;
};
EfctProviderReferences efct_provider_references(const Package &, const Asset &);
bsp::CandidatePrecacheCallback make_candidate_particle_precache_callback(
    std::shared_ptr<const std::vector<Package>> packages, std::string match_script = {});
void compose_mod_scripts(ParticlePrecachePlan &, std::string_view match_script);
std::string particle_precache_script_filename(std::string_view mod_id, std::string_view map_name);
std::string particle_precache_manifest(const ParticlePrecachePlan &plan);
// CLI: map-particle-precache MAP --map-name mp_NAME [--mod-id NAME]
//      [--provider FILE.rpak ...] [--out NEW_DIRECTORY]
int run_map_particle_precache(const std::vector<std::string> &arguments);
void test_map_particle_precache();
}
