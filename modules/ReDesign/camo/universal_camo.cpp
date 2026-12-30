// The Camo tab of ReDesign, compiled as its own translation unit.
#define RUT_UNIVERSAL_TU_CAMO
#include "app/universal_internal.hpp"
#include "foundation/job_log.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "formats/asset_locator.hpp"
#include "formats/contextual_export.hpp"
#include "formats/material.hpp"
#include "formats/material_texture_slots.hpp"
#include "formats/scratch.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReDesign/camo/camo_design.hpp"
#include "modules/ReDesign/camo/camo_library.hpp"
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
#include "modules/ReDesign/redesign_look.inl"
#include "modules/ReDesign/redesign_tabs.inl"
#include "universal_camo_data.inl"
#include "universal_camo_ui.inl"
} // namespace universal_internal

bool universal_camo_status(float height)
{
    auto &s = state();
    if (!s.workspace || s.page != RePaintPage)
        return false;
    camo::status_row(s, height);
    return true;
}
} // namespace rsr
