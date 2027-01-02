#pragma once
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/map_cubemap_projection.hpp"
#include "formats/stream_dedup.hpp"
#include <atomic>
#include <functional>
#include <set>

namespace rsr::map
{
struct MapAssetRoot
{
    std::size_t package_index{};
    std::uint64_t guid{};
};
// A root that is not packed, and why: the reason names every asset of its closure that cannot be packed.
struct MapAssetDropped
{
    MapAssetRoot root;
    std::string reason;
};
// A material written with other texture-table entries and/or a replaced constant buffer. A derived package
// (derive_map_asset_package) patches its roots; an isolation patches every packed material named here. Textures are source GUIDs; slots index the native texture table.
struct MapAssetMaterialPatch
{
    std::uint64_t material{};
    std::vector<std::pair<std::uint32_t, std::uint64_t>> textures;
    Bytes constants; // empty: keep; otherwise exactly the source constant-buffer size
    std::uint16_t width{}, height{}; // size the material states for its textures; 0: keep
};
// A texture written with other texels at its own size: tightly packed RGBA8, largest mip first. Stored uncompressed
// and fully resident, so nothing is lost to a second block compression and no companion file is needed.
struct MapAssetTextureContent
{
    std::uint64_t texture{};
    bool srgb{};
    std::vector<Bytes> mips;
};
struct MapAssetIsolationOptions
{
    std::string map_name;
    std::vector<MapAssetRoot> roots;
    // Private identity namespace (empty: map_name). Distinct namespaces give distinct private GUIDs.
    std::string identity_namespace;
    // Derived packages only: roots are written alone and keep their references as source GUIDs, which
    // a later isolation resolves through the loaded packages.
    bool external_references{};
    std::vector<MapAssetMaterialPatch> material_patches;
    std::vector<MapAssetTextureContent> texture_contents;
    // Root models placed only as static props. One whose Studio header lacks STUDIOHDR_FLAGS_STATIC_PROP
    // (0x10) is written as its static-prop version: the static-prop draw passes one model matrix
    // (the engine builds per-bone matrices only without 0x10), so the
    // copy sets 0x10, binds every VG bone remap entry to bone 0 (reference pose) and drops its
    // animation rig/sequence tables (a static prop never animates).
    std::set<std::uint64_t> static_prop_models;
    // Models that keep their shipped name and GUID, because a game script compares the name
    // (map_script_model_names.hpp). What they reference still becomes private, except animation
    // sequences: those always keep their shipped name, which is how the engine finds them. A model that must be written
    // as its static-prop version is never kept: that copy differs from the shipped one under the same GUID.
    std::set<std::uint64_t> kept_models;
    // Projection boxes by cubemap sample row (map_cubemap_projection.hpp). The packed copy of every pixel shader that
    // reads the map cubemaps follows them; a shader the patch does not cover stays as shipped and is named in warnings.
    // Empty: no shader changes.
    std::vector<CubemapProjection> cubemap_projections;
    // Explicit caller-owned companion reader. No companion is opened implicitly.
    std::function<Bytes(std::size_t, const Asset &, std::uint64_t, bool)> read_stream;
    // The same reader writing into memory the isolation owns (the place of the stream in the output file), so the
    // bytes are not copied a second time. It fills all of the span or throws. Without it read_stream is used.
    std::function<void(std::size_t, const Asset &, std::span<std::uint8_t>, bool)> read_stream_into;
    // True when the file with the optional mips of a texture is not in the game. The game then shows the largest mip it
    // has, and the packed copy starts there too. Without it every optional mip is read.
    std::function<bool(std::size_t, const Asset &)> optional_absent;
    // The game the package is made for. Streamed data it already stores is read from its own files instead of being
    // packed again; null packs everything.
    std::shared_ptr<const GameStreams> game_streams;
    const std::atomic_bool *cancel{};
    // isolate_map_assets only. Null: 1 asset that cannot be packed refuses the whole isolation. Set: such an asset is
    // left out together with every root whose closure needs it, and everything else is packed as if those roots had
    // never been asked for. This receives each root left out with the reason; it stays empty when the isolation is
    // refused as a whole. When no root is left the isolation succeeds with an empty result.
    std::vector<MapAssetDropped> *dropped{};
    // Created time of the package (foundation/package_time.hpp). Who publishes the package sets it; 0 keeps equal
    // inputs equal, for packages that are only read again.
    std::uint64_t created{};
};
struct MapAssetPrivateIdentity
{
    std::size_t package_index{};
    std::uint64_t source_guid{}, private_guid{};
    std::string type, source_name, private_name;
};
struct MapAssetIsolationResult
{
    std::vector<OutputFile> files;
    std::vector<MapAssetPrivateIdentity> identities;
    std::string receipt_json;
    // Models whose mesh vertex format has no matching material in the loaded packages.
    std::vector<std::string> warnings;
    // What was changed or left alone in packed animations; nothing the author must act on.
    std::vector<std::string> notes;
    // Packed pixel shader programs that follow the projection boxes, and those that read the cubemaps but could not be
    // changed.
    std::size_t projected_shaders{}, flat_shaders{};
    bool structurally_valid{}, engine_ready{};
    // Where the time of the isolation went, in order. The release of its working data comes after the last entry.
    std::vector<PhaseTiming> phases;
};
// Original native RPAK8 subset writer. Immutable, explicitly supplied snapshots;
// no external packer, package discovery, filesystem writes or engine launch.
// Unsupported types/versions/relocations reject the entire transaction, or only the roots that need them
// (MapAssetIsolationOptions::dropped).
bool isolate_map_assets(std::span<const Package>, const MapAssetIsolationOptions &, MapAssetIsolationResult &,
                        std::string &error);
// True when the file with the optional mips of this texture is not in the game (optional_absent of a provider that
// reads the files of a game).
bool optional_stream_absent(const Package &, const Asset &);
// Sets every reader of streamed data above to read the files of the game the packages are from. The one way to do it:
// a reader set by hand can miss one of them. The packages must outlive the options.
void read_streams_of(std::span<const Package>, MapAssetIsolationOptions &);
// Those of the given models whose static-prop version (MapAssetIsolationOptions::static_prop_models) cannot be drawn:
// without its weights the mesh needs a rigid material, and no loaded package has the rigid version of one it uses.
// Models that are static props already, or cannot be read, are not returned (isolation reports the latter).
std::set<std::uint64_t> models_without_static_materials(
    std::span<const Package>, const std::set<std::uint64_t> &models,
    const std::function<Bytes(std::size_t, const Asset &, std::uint64_t, bool)> &read_stream);
// Checks the private identity set, exact GUID closure, native pointer tables and
// receipt/file identity. This is structural validation, never game residency.
// Packaging can supply an immutable mapping for each file in receipt order.
// A null entry selects the corresponding in-memory output (after relocation).
// `known_sha256`, in file order, holds hashes the caller already took of exactly these bytes; an empty one is taken here.
// In-memory RPAK8 holding only the (patched) roots, references left external (options.external_references
// is implied). Not a game package: it is a source for isolate_map_assets alongside the loaded packages.
bool derive_map_asset_package(std::span<const Package>, MapAssetIsolationOptions, OutputFile &,
                              std::vector<MapAssetPrivateIdentity> &, std::string &error);
bool validate_map_asset_isolation(const MapAssetIsolationResult &, std::string &error,
                                  std::span<const StoragePtr> mappings = {},
                                  std::span<const std::string> known_sha256 = {});
void test_map_asset_isolation();
}
