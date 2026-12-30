#include "foundation/dialogs.hpp"
#include "map_editor_internal.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "engine/code_editor.hpp"
#include "map_ai_senses.hpp"
#include "map_mod_package_panel.hpp"
#include "map_script_outliner.hpp"
#include "formats/map_scripts.hpp"
#include <fstream>
#include <map>

namespace rsr
{

namespace map_editor_detail
{

#include "map_decal_receivers.inl"

#include "map_editor_build_tools.inl"

#include "map_decal_edit.inl"

#include "map_editor_scripts.inl"

#include "map_editor_right.inl"

#include "map_editor_content.inl"

} // namespace map_editor_detail

} // namespace rsr
