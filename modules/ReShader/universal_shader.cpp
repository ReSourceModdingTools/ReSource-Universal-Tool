// ReShader / ReDesign / material buffer pages, compiled as their own translation unit.
#define RUT_UNIVERSAL_TU_SHADER
#include "foundation/dialogs.hpp"
#include "app/universal_internal.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "formats/material.hpp"
#include "modules/ReDesign/camo/material_models.hpp"
namespace rsr
{
namespace universal_internal
{
#include "foundation/port_column.inl"
#include "universal_shader_ui.inl"
} // namespace universal_internal
bool universal_reshader_pending()
{
    return universal_reshader_compact() && shader_workspace().previewPending;
}

} // namespace rsr
