#pragma once
#include <optional>
#include <cstdint>
#include <cstddef>
#include <string_view>
#include <span>
#include <string>
#include <array>
#include <filesystem>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
namespace rsr::map
{
enum class MapBrowserAssetKind : std::uint32_t
{
    Material,
    Model,
    Decal,
    Particle,
    ToolMaterial
};
struct MapAssetSelection
{
    MapBrowserAssetKind kind{MapBrowserAssetKind::Material};
    std::string path, authoring_path, package;
    std::uint64_t guid{}, catalog_revision{};
};
inline constexpr const char *map_asset_payload_type = "RESOURCE_MAP_ASSET";
// Returned only for an explicit Use/Place action. Decal is an explicit material
// use, never a claim that the native shader is compatible with decal rendering.
std::optional<MapAssetSelection> draw_map_asset_browser(ID3D11Device *,
                                                        std::span<const std::string> used_materials = {});
// Reads our fixed bounded drag payload and rechecks exact path/GUID/provider
// identity against the current ReSearch snapshot. Old/stale payloads fail.
struct MapAssetEntry;
bool resolve_map_preset_asset(const MapAssetEntry &, MapAssetSelection &, std::string &error);
bool decode_map_asset_drop(const void *, std::size_t, MapAssetSelection &, std::string &error);
void test_map_asset_browser();
// Borrowed until the browser refreshes its catalog or used-material set.
std::span<const std::string> map_material_shelf(std::span<const std::string> used, const char *filter);
ID3D11ShaderResourceView *map_material_shelf_preview(ID3D11Device *, const std::string &name);
// Lit material thumbnail every material picker shares: the material's own game shader through the GPU material
// preview (sphere, sun, shadow, scene depth), rendered for the displayed edge (ImGui units, scaled to device
// pixels). The material comes from the loaded catalog by any name form, else from provider (an installed package
// that holds it under exactly this name), else from the installed-game material library.
enum class MapMaterialThumbState
{
    Ready,
    Pending,
    NotFound, // neither the loaded catalog nor the scanned library holds it (the library scan may still run)
    Failed,   // the preview could not render it
};
struct MapMaterialThumbnail
{
    void *texture = nullptr; // ImTextureID of the render while Ready
    MapMaterialThumbState state = MapMaterialThumbState::Pending;
};
MapMaterialThumbnail map_material_thumbnail(std::string_view name, const std::filesystem::path &provider, float edge);
// A material thumbnail was drawn in the last frame while still resolving (catalog, installed-game library scan or
// render pending): --ui-capture waits for it.
bool map_material_thumbnails_pending();
// Decided from loaded material data, not names: the material resolves in the loaded catalog as an
// assignable world material whose binding draws a textured colour surface in the camera view.
// size is the MATL mapping size (texture fallback); preview is borrowed like map_material_shelf_preview.
struct MapMaterialSurface
{
    bool pending{}, usable{};
    std::array<unsigned, 2> size{};
    ID3D11ShaderResourceView *preview{};
    std::string reason;
};
MapMaterialSurface map_material_surface(const std::string &name);
// Model last clicked in the model browser; empty when none.
const std::string &map_model_browser_selection();
void draw_map_material_browser(std::string &selected_material, std::span<const std::string> used_names,
                               ID3D11Device *device);
// Place returns the exact loaded model path. Both legacy browser views emit
// the same RESOURCE_MAP_ASSET typed payload as the unified view.
// notice (optional): why a clicked model is not being placed, or what it still misses; untouched when there is nothing
// to say.
std::optional<std::string> draw_map_model_browser(ID3D11Device *device = nullptr, std::string *notice = nullptr);
// Preferred thumbnail tile size every picker grid shares (models, materials, sky, water, ziplines, presets), in pixels
// at UI scale 1; persisted with the editor's ImGui settings (model_picker::initialize_preferences).
int &map_picker_tile_size();
// Tiles fill the available width: the column count comes from the width and the preferred size, then each tile
// widens so the row has no dead space on the right.
struct MapPickerTiles
{
    int columns = 1;
    float edge = 1;
};
MapPickerTiles map_picker_tiles(float available_width);
// The shared "Preview: N px" slider (full width); true when it changed (and marks the settings for saving).
bool map_picker_tile_size_control();
// Large hover preview of a hovered tile's thumbnail, sized from the tile edge and the viewport.
float map_picker_hover_edge(float tile_edge);
}
