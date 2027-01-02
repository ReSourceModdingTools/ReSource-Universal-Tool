#pragma once
#include "foundation/core.hpp"
#include <map>
#include <mutex>
#include "formats/model_preview.hpp"
#include "engine/model_material.hpp"
#include "formats/efct.hpp"
#include "engine/efct_material.hpp"
namespace rsr::map
{
enum class MapAssetKind
{
    Material,
    Model,
    Particle
};
struct MapAssetEntry
{
    MapAssetKind kind{};
    std::string name;
    std::uint64_t guid{};
    std::string package, blocker;
    // Exact direct GUID provider availability from the immutable loaded snapshot.
    // This is not a transitive closure, stream-file or game-residency guarantee.
    std::size_t dependency_count{}, resolved_dependencies{}, missing_dependencies{}, ambiguous_dependencies{};
    std::vector<std::uint64_t> missing_dependency_guids, ambiguous_dependency_guids; // bounded samples
    std::string dependency_blocker;
};
struct MapAssetStatus
{
    bool pending{};
    std::string blocker;
    bool requested{};
};
// Frontend calls are serialized by map_assets_mutex() (each map_assets_* call takes it), so the
// UI thread and an asynchronous viewport build may both call them; hold the lock while using a
// returned binding pointer off the UI thread. Immutable snapshots are retained by jobs;
// no Package/model copies or native decoding occurs in the render loop.
std::recursive_mutex &map_assets_mutex();
void map_assets_set_packages(std::shared_ptr<const std::vector<Package>>);
// Reads generated MAP.rmap.assets.json; source document identities stay intact.
void map_assets_open_document(const fs::path &);
// The file beside the open map that names its packages and its game; empty without a map.
std::filesystem::path map_assets_document_file();
// Persist aliases/provider paths beside a saved map; no package payload copies.
void map_assets_save_document(const fs::path &);
void map_assets_poll(
    ID3D11Device *,
    double budget_ms =
        // budget_ms 0: default (RESOURCE_MAP_PREVIEW_POLL_MS, else a quarter of the display frame period); at least one
        // result is always applied
        0);
std::uint64_t map_assets_revision();
std::uint64_t map_assets_material_revision();
struct MapAssetProgress
{
    std::size_t models{}, materials{}, particles{};
    bool indexing{};
};
MapAssetProgress map_assets_progress();
// Packages opened only to decode a placed asset stay open while the map loads. True while some are.
bool map_assets_sources_open();
// Nothing is loading: closes them, unless a decode still needs them. They open again when a request needs them.
void map_assets_close_sources();
std::uint64_t map_assets_geometry_revision();
std::uint64_t map_assets_catalog_revision();
std::size_t map_assets_pending();
// Current provider package set (shared, immutable); null when none is loaded.
std::shared_ptr<const std::vector<Package>> map_assets_packages();
// Immutable snapshot including dependency packages mounted by ReBuild.
std::shared_ptr<const std::vector<Package>> map_assets_resolved_packages();
struct MapAssetLoadingSummary
{
    struct Counts
    {
        std::size_t catalog{}, ready{}, pending{}, failed{}, missing{};
    };
    Counts materials, models, particles;
    bool indexing{}, catalog_ready{};
    std::size_t packages{}, jobs{};
    std::string catalog_error;
    // errors: requested assets that failed or are missing; blocked: catalog entries that cannot be loaded.
    std::vector<std::string> errors, blocked;
};
// UI-thread snapshot; ready counts refer to retained decoded previews, not just catalog entries.
MapAssetLoadingSummary map_assets_loading_summary();
// One-line memory state for load_trace: process private bytes, adapter VRAM (DXGI QueryVideoMemoryInfo), open and
// held packages, catalog/record counts and streamed texture bytes. Used to check map switches return memory.
std::string map_assets_memory_report();
bool map_assets_have_packages();
bool map_assets_catalog_ready();
const std::vector<MapAssetEntry> &map_assets_catalog();
bool map_assets_request_material(std::string_view);
bool map_assets_request_material_guid(std::uint64_t);
// UI-visible material (picker tiles): queued ahead of background work. False only when the loaded catalog (indexed)
// has no provider for the name, so the caller may decode it from an installed package (map_assets_request_material_from).
bool map_assets_request_material_visible(std::string_view);
// Identity of a loaded-catalog material for renderers that resolve it themselves (GPU material thumbnails), by the
// same name lookup as the requests above (any name form, aliases): the catalog's package set (with dependencies),
// the material GUID, or for a VPK (VMT) material its exact asset name. Nothing is decoded or queued.
struct MapAssetMaterialIdentity
{
    std::shared_ptr<const std::vector<Package>> packages;
    std::uint64_t guid{};
    std::string vmt_name;
};
// 1 found, 0 the loaded catalog has no provider for the name, -1 unknown yet (no catalog or still indexing).
int map_assets_material_identity(std::string_view, MapAssetMaterialIdentity &);
// Material of a package outside the loaded catalog (installed-game library), decoded with the catalog's material
// library and preview profile at the queue front; the package opens once and is released with its last record.
bool map_assets_request_material_from(const fs::path &package, std::string_view asset_name);
const ModelMaterialBinding *map_assets_get_material_from(const fs::path &package, std::string_view asset_name);
bool map_assets_request_material_guid_from(const fs::path &package, std::uint64_t guid);
const ModelMaterialBinding *map_assets_get_material_guid_from(const fs::path &package, std::uint64_t guid);
// Model of a package outside the loaded catalog, for previews only (the map's catalog, viewport and compile never
// see it): decoded like catalog models at the queue front, its materials taken from the same package. The record is
// keyed by package, so it never stands in for a catalog model of the same name.
bool map_assets_request_model_from(const fs::path &package, std::string_view asset_name);
std::shared_ptr<const ModelPreview> map_assets_get_model_from(const fs::path &package, std::string_view asset_name);
MapAssetStatus map_assets_status_from(const fs::path &package, std::string_view asset_name, MapAssetKind);
// Package a model returned by map_assets_get_model_from was decoded from; empty for catalog models.
fs::path map_assets_model_package(const ModelPreview *);
bool map_assets_request_model(std::string_view);
// Same, for a model visible in the UI now (preview ghosts, tiles): decoded before queued background streaming.
bool map_assets_request_model_visible(std::string_view);
// Model names asked for that no loaded package holds.
std::vector<std::string> map_assets_missing_models();
// Effect names asked for that no loaded package holds, or whose preview failed with the loaded packages.
std::vector<std::string> map_assets_missing_particles();
// The loaded package that holds the effect, empty when none does. Does not ask for the effect.
std::string map_assets_particle_package(std::string_view);
bool map_assets_request_sky_model(std::string_view);
struct MapParticlePreview
{
    std::shared_ptr<const EfctProgram> program;
    std::shared_ptr<const std::vector<Package>> packages;
    std::vector<EfctMaterialBinding> materials;
    std::uint64_t guid{};
};
// CPU admission and GPU material preparation run on the bounded asset worker.
bool map_assets_request_particle(std::string_view);
std::shared_ptr<const MapParticlePreview> map_assets_get_particle(std::string_view);
// Binding pointers remain valid until the next poll/set_packages/shutdown.
const ModelMaterialBinding *map_assets_get_material(std::string_view);
const ModelMaterialBinding *map_assets_get_material_guid(std::uint64_t);
// Two painted terrain layers in one game material: the two-layer world shader and constants the map build uses, with
// the top layer's amount in the vertex COLOR.a. A pair that cannot be generated is listed with its reason in
// map_assets_loading_summary().errors.
bool map_assets_request_material_blend(std::string_view base, std::string_view top);
const ModelMaterialBinding *map_assets_get_material_blend(std::string_view base, std::string_view top);
std::shared_ptr<const ModelPreview> map_assets_get_model(std::string_view);
MapAssetStatus map_assets_status(std::string_view, MapAssetKind);
void shutdown_map_assets();
// Shared source preview loader: native reader owns version/patch-chain decoding;
// source selection is explicit and independent of target S3 particle admission.
std::shared_ptr<const std::vector<Package>> load_map_asset_provider_packages(std::span<const fs::path>);
// Opens 1 package file by its magic (RPAK mapped, VPK, else audio package): the single opener shared by the GUI
// package load and the map asset provider loader.
Package open_package_file(const fs::path &);
// An RPAK or VPK that everything in RUT which has it open shares; callers that ask at once wait for 1 opening. It is
// held in memory, so the file can be rebuilt meanwhile; the next caller then gets the new one.
std::shared_ptr<const Package> open_package_shared(const fs::path &);
// Explicit synchronous CLI inspection; not called from the render loop. Creates
// actual GPU bindings while retaining original provider identity and limits.
std::string map_material_source_report(std::shared_ptr<const std::vector<Package>>, ID3D11Device *,
                                       std::span<const std::string> names);
// <document>.assets.json beside a map (written by ReBuild save, or ensure_apex_map_asset_sidecar for S3 BSPs):
// provider package paths (absolute) and source -> target aliases keyed like the catalog (kind prefix + normalized
// source name). Empty when the file is absent; throws on an invalid file. map_assets_open_document reads it the same
// way.
struct MapAssetSidecar
{
    std::vector<std::string> providers;
    std::map<std::string, std::string> aliases;
};
MapAssetSidecar read_map_asset_sidecar(const fs::path &document);
// Surface materials of a map resolved outside ReBuild's global asset service, with the same rules: dependency
// packages mounted like ReBuild, the same catalog lookup (source prefixes, VPK keys, TF|2 world material plans,
// sidecar aliases) and full-resolution GPU bindings. Runs on any thread; the device must be thread-safe. bindings has
// 1 entry per name (unresolved names carry their blocker). The bindings read packages: keep the set alive with them.
struct MapMaterialSet
{
    std::shared_ptr<const std::vector<Package>> packages;
    std::shared_ptr<ModelMaterialLibrary> library;
    std::vector<ModelMaterialBinding> bindings;
};
MapMaterialSet resolve_map_materials(std::shared_ptr<const std::vector<Package>> packages, ID3D11Device *,
                                     std::span<const std::string> names,
                                     const std::map<std::string, std::string> &aliases = {});
void test_map_asset_catalog();
}
