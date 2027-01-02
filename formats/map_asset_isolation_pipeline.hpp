#pragma once
#include <filesystem>
#include <set>
#include "formats/map_asset_isolation.hpp"
#include "formats/map_bsp_job.hpp"
namespace rsr::map
{
bool isolation_tool_surface(const std::string &);
struct MapDocumentAssetIsolation
{
    Document runtime_document;
    // Entities compiled under another class than authored (id to compiled class).
    std::map<ObjectId, std::string> reclassed;
    // Models the map's scene scripts must name by their packed name (normalized original name to packed name).
    std::map<std::string, std::string> script_models;
    MapAssetIsolationResult assets;
    std::vector<CompileMaterial> material_dimensions;
    // Surface types of names that keep their original material (tool surfaces, unpackable materials): not packaged.
    std::vector<CompileMaterial> surface_only_materials;
    std::vector<bsp::StaticPropModelBounds> static_prop_models;
    std::vector<bsp::ModelLighting> model_lighting; // every model an entity of runtime_document names
    std::vector<CompileModelSurface> model_surfaces; // shape and colour of the static prop models, by packed name
    std::vector<std::string> warnings;
    // Data-derived warnings the user must act on (severity Warning, shown with the build issues); each is also in warnings.
    std::vector<std::string> alerts;
    // Author-facing problems tied to objects (shown with the build issues, selectable).
    std::vector<CompileDiagnostic> diagnostics;
    // Models and materials that keep their name because no installed package provides them.
    std::vector<UnpackedAsset> unpacked;
    // Generated two-layer terrain blend materials (in the private package), for CompileScene.
    std::vector<CompileTerrainBlendProvider> terrain_blend_providers;
    // Where the time went, in order. The release of the working data comes after the last entry.
    std::vector<PhaseTiming> phases;
};
// The native assets a document uses: model and surface-material GUIDs (the isolation roots) and exact
// particle effect names (the precache roots).
struct MapDocumentAssetRoots
{
    std::vector<std::uint64_t> guids;
    std::vector<std::string> effects;
    // Materials read for their surface type only (tool surfaces): the packed names each may have, best first.
    std::vector<std::vector<std::string>> surface_types;
};
MapDocumentAssetRoots document_asset_roots(const Document &);
// Adds the game-install packages (configured game folder, through the shared asset index) that provide the
// document's roots and their GUID dependency closure when `packages` lacks them; unchanged when complete.
// Used by every compile path, so a loaded game never requires choosing provider RPAKs by hand.
// The result is remembered while somebody uses it.
// notice: receives what the user should know although the providers are complete (the updated asset index could not be
// saved), otherwise emptied. A call without it leaves the text for the next call that has one.
std::shared_ptr<const std::vector<Package>> complete_document_providers(
    const Document &, std::shared_ptr<const std::vector<Package>> packages, std::string *notice = nullptr);
// The packages without those of an earlier build of this map that is installed in the game: a new build replaces them,
// so they are neither a source nor a definition its private names could collide with. The very same packages come back
// when none is among them.
std::shared_ptr<const std::vector<Package>> without_own_build(std::shared_ptr<const std::vector<Package>> packages,
                                                              std::string_view map_name);
// The same for effects by name, without a document: the packages an effect draws from (its own, its materials, textures,
// shaders and models). The very same packages come back when they are complete. Reads the asset index: not on the UI thread.
std::shared_ptr<const std::vector<Package>> complete_effect_providers(
    std::span<const std::string> effects, std::shared_ptr<const std::vector<Package>> packages);
// Keeps the latest result of complete_document_providers open for the steps of one job that ask for it in turn (the
// stages of a build). The packages close with the last hold. Any thread.
class DocumentProvidersHold
{
  public:
    DocumentProvidersHold();
    ~DocumentProvidersHold();
    DocumentProvidersHold(const DocumentProvidersHold &) = delete;
    DocumentProvidersHold &operator=(const DocumentProvidersHold &) = delete;
};
// bind_terrain_blends: the world path binds two-layer blends (baked lighting); when false painted pairs are reported
// and no blend material is generated (CompileScene draws each triangle with its strongest layer).
// keep_static: static props that must stay static (sky-cell members, which only the static-prop route carries).
// cubemap_projections: MapAssetIsolationOptions::cubemap_projections.
// carried: models of scripts that are packed because the game alone does not load them (script_models_to_carry).
bool isolate_document_assets(const Document &, std::string_view map_name, std::span<const Package>,
                             MapDocumentAssetIsolation &, std::string &error, const std::atomic_bool *cancel = nullptr,
                             bool bind_terrain_blends = true, const std::set<ObjectId> *keep_static = nullptr,
                             std::vector<CubemapProjection> cubemap_projections = {},
                             const std::set<std::string> &carried = {});
// keep: the folder that keeps the packed assets of the map for its next build (map_baked_cache.hpp); empty keeps nothing.
bsp::CandidateAssetIsolationCallback make_candidate_asset_isolation_callback(
    std::shared_ptr<const std::vector<Package>> packages, std::filesystem::path keep = {});
int run_map_asset_isolation(std::span<const std::string> args);
}
