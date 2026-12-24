#pragma once
#include "modules/ReBuild/map_zipline.hpp"
#include "formats/map_zipline_gameplay.hpp"
#include <functional>
#include <limits>
namespace rsr::map
{
enum class ZiplinePanelAction
{
    None,
    Selected,
    Changed,
    Place // the host places state.gameplay through its cursor hologram
};
struct MapZiplinePanelState
{
    ZiplineGameplayState gameplay;
    ZiplineDraft draft;
    std::vector<ZiplinePair> pairs;
    std::uint64_t document_revision{std::numeric_limits<std::uint64_t>::max()};
    ObjectId selectedStart{};
    std::string status;
    bool cache_valid{}, draft_dirty{};
    // Host-provided model thumbnail (an ImTextureID, null while loading) rendered for shown logical units (the image
    // edge it is drawn at) for the gameplay type tiles, and whether
    // the host's placement hologram currently carries this panel's pick (option edits then re-arm it).
    std::function<void *(const std::string &model, float shown)> thumbnail;
    // Host pickers. model_field: true when model changed. value_field: a picker for a key that names an asset or an
    // entity; drawn stays false when the key takes plain text. Without them the fields are text boxes.
    std::function<bool(std::string &model)> model_field;
    std::function<bool(const std::string &owner, const std::string &classname, const std::string &key,
                       std::string &value, bool &drawn)>
        value_field;
    bool armed{};
};
// Parent pane provides vertical scrolling. All controls fit available width;
// no file dialogs, horizontal scroll region or per-frame document copying.
ZiplinePanelAction draw_map_zipline_panel(Editor &, MapZiplinePanelState &, Vec3 camera, bool can_edit = true);
// Traversal and survival entities (jump pads, doors, vaults) on their own.
ZiplinePanelAction draw_map_zipline_gameplay_panel(Editor &, MapZiplinePanelState &, Vec3 camera, bool can_edit = true);
void test_map_zipline_ui();
}
