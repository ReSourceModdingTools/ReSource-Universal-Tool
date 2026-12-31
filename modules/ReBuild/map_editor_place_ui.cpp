#include "formats/map_asset_isolation_pipeline.hpp"
#include "foundation/dialogs.hpp"
#include "map_editor_internal.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"

namespace rsr
{

namespace map_editor_detail
{

#include "map_editor_placement.inl"

#include "map_editor_model_picker.inl" // thumbnail pickers whose pick arms the placement hologram

#include "map_editor_presets_ui.inl"

#include "map_editor_game_presets_ui.inl"

#include "map_editor_quick_presets_ui.inl"

#include "map_editor_place.inl"

#include "map_editor_skybox.inl"

#include "map_editor_quick_presets_kinds.inl"

#include "map_editor_presets_browser.inl" // shared Presets browser: brushes, models or both, one tile grid

#include "map_editor_place_tiles.inl" // picture tiles of the panes, and the next object in Properties

} // namespace map_editor_detail

} // namespace rsr
