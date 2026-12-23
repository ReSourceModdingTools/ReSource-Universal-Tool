#pragma once
// Material roles for the editor pickers (any surface, decal, water, world surface), classified once per catalog on a background
// thread from format data only: MATL render state and the shader set's reflected pixel shader (RPAK), the VMT shader
// and keys (VPK). No textures are decoded and no material is loaded through the preview queue.
#include "foundation/core.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace rsr
{
// Default-permutation pixel bytecode of a shader set; empty when the set has no pixel stage (depth-only).
// Throws when the set or its pixel shader is not loaded. owner: the package (1 of `loaded`) whose material draws with
// the set; its own copy is the one that fits the material's texture slots (dependency_provider).
Bytes native_pixel_shader_code(std::span<const Package> loaded, std::uint64_t shader_set,
                               const Package *owner = nullptr);
// Default-permutation vertex bytecode of a shader set; the set and its stage are looked up in `loaded`, then in
// `fallback` (a vertex shader shared from another package). Throws when either is not found.
Bytes native_vertex_shader_code(std::span<const Package> loaded, std::uint64_t shader_set,
                                std::span<const Package> fallback = {}, const Package *owner = nullptr);
// GUID of a shader set's vertex shader (the set must be in `loaded`), and whether an asset is a vertex-stage SHDR.
std::uint64_t native_vertex_shader_guid(std::span<const Package> loaded, std::uint64_t shader_set);
bool native_vertex_shader_asset(const Package &package, const Asset &asset);
// Shader (lowercase) and top-level values of a VMT with Patch include/insert/replace applied.
std::pair<std::string, std::map<std::string, std::string>>
resolve_vmt_values(const std::string &path, const std::function<Bytes(const std::string &)> &read);
}
namespace rsr::map
{
enum class MapMaterialRole
{
    Any,
    Decal,
    Water,
    World // Any, restricted to names the compiler's world (type7) lookup resolves to the same asset
};
inline constexpr std::size_t kMapMaterialRoles = 4;
struct MapMaterialRoleView
{
    std::shared_ptr<const std::vector<std::string>> names; // catalog material names, sorted and unique
    std::vector<std::size_t> fits;                         // indices into names, ascending
    // Physics surface each name's own data gives (MATL surface property, VMT $surfaceprop), aligned with names; empty
    // text when it gives none. Null until every header is read.
    std::shared_ptr<const std::vector<std::string>> surfaces;
    std::size_t classified{}, total{};
    bool done{};
    std::uint64_t revision{}; // changes whenever names or fits change
    // Pass material name (shadow, prepass, vsm, tight shadow, colour) to the catalog materials whose MATL names it
    // as one of their passes: the visible materials it belongs to. Such a material shows nothing by itself.
    std::shared_ptr<const std::map<std::string, std::vector<std::string>>> depth_pass_owners;
};
// Returns the current classification for role, starting the background index for the loaded catalog when it is not
// already running or done. Cheap: copies only when the index published new results since `view.revision`.
void map_material_roles(MapMaterialRole role, MapMaterialRoleView &view);

// Water world materials of one package, by the same test as MapMaterialRole::Water. The package is opened and
// released; shader sets it does not hold are looked up in `shared`.
std::vector<std::string> map_water_materials_in(const fs::path &package, std::span<const Package> shared);
struct MapWaterScanView
{
    std::map<std::string, fs::path> materials; // name to a package that holds it
    std::size_t scanned{}, total{};
    bool done{};
    std::uint64_t revision{};
};
// Background scan of the installed-game material library (map_library_scan) for water materials; restarts when the
// list changes. Never blocks the caller.
void map_water_scan(const std::vector<fs::path> &packages, MapWaterScanView &view);
// Installed-game material library: every material of `packages`, water flagged, opened in parallel under the RAM
// available now and cached on disk per package file (<RUT>/cache/material-library/packages.json, size + write time).
// Starts or restarts only when the list changes; never blocks the caller (a superseded scan stops on its own).
void map_library_scan(const std::vector<fs::path> &packages);
bool map_library_scanning();
// Provider package and exact asset name of a library material, matched by its logical name (any name form:
// VMT path, BSP texture name, RPAK asset path with any shader family). The exact asset name wins, then the
// material-names profile's shader family order. False until a scanned package holds it.
bool map_library_material(std::string_view name, fs::path &package, std::string &asset);
// Name with source/asset prefixes, the packed and VMT suffixes and the shader family suffix removed (lowercase,
// forward slashes), all forms from rebuild/material-names.json.
std::string map_material_logical_key(std::string_view name);
}
