#pragma once
// Sky presets for every installed map: each retail map VPK set of every configured or detected game install
// (TF|2 rBSP37 and Apex S3 rBSP47) is read in the background, only the members the sky needs (entity lump and
// partitions, game lump, cell lumps), and its 3D sky becomes a SkyPreset exactly as "Save as sky" captures it:
// the sky_camera and sun keys and the static props of the BSP sky cells as offsets from the sky_camera.
// Results are cached on disk (<RUT root>/cache/sky-presets/maps.json) keyed on the map VPK's size and write time,
// so each map is read once. Maps that cannot yield a sky keep their reason.
#include "formats/map_document.hpp"
#include "modules/ReBuild/map_skybox_workflow.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
struct ID3D11Device;
struct ID3D11ShaderResourceView;
namespace rsr::map
{
// BSP cells (0x6b), AABB nodes (0x77), object refs (0x78), level info (0x7b), game lump (0x23): the static prop
// ordinals referenced below the sky cells. lump(id) returns the lump bytes (empty when absent).
struct SkyCellScan
{
    std::size_t cells{}, sky_cells{}, sky_meshes{};
    std::vector<std::uint32_t> prop_ordinals;
    std::uint64_t sprp_row_base{};
    std::string note;
};
SkyCellScan scan_sky_cells(const std::function<std::vector<std::uint8_t>(unsigned id)> &lump);
// Keys a sky preset keeps from an entity: all but origin, classname and RUT's _resource_ bookkeeping.
std::vector<std::pair<std::string, std::string>> sky_preset_keys(const Entity &e);
struct MapSkyEntry
{
    std::string map, game, vpk, reason; // reason: why the map yields no sky (empty when it does)
    bool ok{};
    SkyPreset preset; // preset.name is the readable map name once listed by map_sky_presets
};
// Reads one map VPK set (blocking). False with entry.reason set when the map yields no sky.
bool extract_map_sky_preset(const std::filesystem::path &dir_vpk, const std::string &map, MapSkyEntry &entry);
// The sky of an installed map by name (blocking). False with why set when no installed map package gives one.
bool installed_map_sky(const std::string &map, SkyPreset &preset, std::string &why);
// Starts the background reader once per session; later calls return at once.
void map_sky_presets_request();
// Changes whenever the list changes (cache loaded, a map read).
std::uint64_t map_sky_presets_revision();
// Every map read so far, readable names applied (unique), sorted by game then name.
std::vector<MapSkyEntry> map_sky_presets_entries();
// The generated presets (generated = true) minus maps a saved preset already comes from (its source file name).
std::vector<SkyPreset> map_sky_presets(const std::vector<std::string> &saved_sources);
std::filesystem::path map_sky_presets_file();
// A preset stored as JSON (skybox.json entry, quick preset record): name, source, description, sky_camera,
// light_environment, sky_props. False when the text is no preset object.
bool sky_preset_from_json(std::string_view json, SkyPreset &out);
// Applies a sky preset to the editor document as one undo step (the ReBuild Skybox "Apply" pick, without GUI):
// replaces the previous pick, sets sky_camera/sun_light keys (creating them at sky_camera_at / sun_at when
// missing), adds the preset's sky models and registers them as the sky scene. note gets the sky-region remark.
bool apply_map_sky(Editor &editor, const SkyPreset &preset, std::string &error, Vec3 sky_camera_at, Vec3 sun_at,
                   std::string &note);
// Thumbnail of the sky as seen in game: every sky prop of the preset (model, offset, angles, modelscale relative to
// the sky_camera) drawn with its own game materials, eye at the sky_camera origin looking at the horizon through the
// sky_camera rotation, lit by the preset's sun when it has one (map_scene_thumbnail). Cached on disk by preset
// content; UI thread only. Null while it is being made or when no sky model can be drawn; problem (optional) then
// says why in plain words (empty while it is being made). Models the loaded catalog lacks are decoded for the preview
// alone from the installed package that holds them (the sky's own map's package first, shared asset index).
// quality (optional): what the image was drawn from, or what it still waits for (map_scene_thumbnail).
ID3D11ShaderResourceView *sky_preset_thumbnail(ID3D11Device *, const SkyPreset &, std::uint64_t ui_frame,
                                               std::string *problem = nullptr, std::string *quality = nullptr);
ID3D11ShaderResourceView *sky_preset_thumbnail_json(ID3D11Device *, std::string_view json, std::uint64_t ui_frame,
                                                    std::string *problem = nullptr);
// Live look-around view of the same sky: yaw (left positive) and pitch (up positive) in degrees from the thumbnail's
// view, rendered at pixels x pixels (the on-screen size). Turning re-renders the kept geometry; never cached.
ID3D11ShaderResourceView *sky_preset_view(ID3D11Device *, const SkyPreset &, double yaw, double pitch,
                                          unsigned pixels, std::uint64_t ui_frame, std::string *problem = nullptr,
                                          std::string *quality = nullptr);
// True while maps are being read; done/total count the maps of this pass.
bool map_sky_presets_progress(std::size_t &done, std::size_t &total);
// Headless check of the sky previews (CLI map-sky-preview-self-test OUT_DIR [PIXELS] [MAP...]): every listed map's sky
// (all maps with a sky when none is named) is drawn through sky_preset_thumbnail and, with PIXELS, sky_preset_view at
// that size; each image is written to OUT_DIR/<map>.png (<map>_view.png) with report.txt holding the time to each
// image and every sky material's shader family and render state. Returns the number of skies that drew no image.
int map_sky_presets_preview_self_test(const std::filesystem::path &out, unsigned pixels,
                                      const std::vector<std::string> &maps);
// map-model-tiles-self-test OUT_DIR [PIXELS] MODEL...: each model (exact asset name) as its asset browser tile,
// written to OUT_DIR/<stem>.png with report.txt (time, bound texture quality, every material's shader path).
// Returns the number of models that drew no image.
int map_model_tiles_self_test(const std::filesystem::path &out, unsigned pixels, const std::vector<std::string> &models);
}
