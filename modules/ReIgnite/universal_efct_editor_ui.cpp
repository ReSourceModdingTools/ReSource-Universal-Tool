// ReIgnite (EFCT editor) page, compiled as its own translation unit.
#include "app/universal_internal.hpp"
#include "foundation/background.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "foundation/load_trace.hpp"
#include "app/universal_efct_editor.hpp"
#include "app/universal_redirect.hpp"
#include "engine/material_preview.hpp"
#include "engine/scene_view.hpp"
#include "engine/ui_thumbnails.hpp"
#include "formats/asset_locator.hpp"
#include "formats/contextual_export.hpp"
#include "foundation/ui_tutorial.hpp"
#include <atomic>
#include <cstdarg>
#include <deque>
#include <mutex>
#include <set>
#include <sstream>
#include <stop_token>
#include <thread>
#include <wrl/client.h>
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
#include "foundation/weapon_list.inl"
#include "universal_efct_editor_ui.inl"
} // namespace universal_internal
} // namespace rsr
