// RePack / RePort / report shell pages, compiled as their own translation unit.
#define RUT_UNIVERSAL_TU_PORT
#include "app/universal_internal.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "engine/studio_render.hpp"
#include "formats/animation_preview.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "formats/material_texture_slots.hpp"
#include "formats/package_edit.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/tf2_model_preview.hpp"
#include "foundation/background.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/source_games.hpp"
#include "modules/RePort/port_selection.hpp"
namespace rsr
{
namespace universal_internal
{
#include "engine/universal_packing_ui.inl"
#include "foundation/port_column.inl"
#include "report_model_view.inl"
#include "universal_porting_ui.inl"
#include "report_models_lane.inl"
#include "report_shell_ui.inl"
} // namespace universal_internal
const char *universal_packing_footer()
{
    return PackingOriginal::pk().footer.c_str();
}

} // namespace rsr
