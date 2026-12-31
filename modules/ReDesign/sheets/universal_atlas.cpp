// ReAtlas page, compiled as its own translation unit.
#define RUT_UNIVERSAL_TU_ATLAS
#include "foundation/dialogs.hpp"
#include "app/universal_internal.hpp"
#include "foundation/job_log.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "foundation/map_vpk_source.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
#include "modules/ReDesign/redesign_common.inl"
#include "modules/ReDesign/redesign_look.inl"
#include "modules/ReDesign/redesign_tabs.inl"
#include "universal_atlas_ui.inl"
} // namespace universal_internal

bool universal_atlas_status(float height)
{
    auto &s = state();
    if (!s.workspace || s.page != AtlasPage)
        return false;
    AtlasWorkspace::shellFooter = true;
    AtlasWorkspace::hint_row(AtlasWorkspace::ui(), height);
    return true;
}
} // namespace rsr
