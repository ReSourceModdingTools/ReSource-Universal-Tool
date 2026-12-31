// ReInterface: widgets, game RUIs and prompts, compiled as its own translation unit.
#define RUT_UNIVERSAL_TU_RUI
#include "app/universal_internal.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/package_cache.hpp"
#include "foundation/replace_file.hpp"
#include "foundation/spawn.hpp"
#include "engine/shader_compile_cache.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "engine/package_saving.hpp"
#include "engine/ui_list_view.hpp"
#include "foundation/game_session.hpp"
#include "formats/map_compile_panel.hpp"
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
#include "universal_rui_look.inl"
#include "universal_rui_ui.inl"
#include "prompts/prompts_ui.inl"
#include "prompts/prompts_screen.inl"
#ifndef RUT_RELEASE
#include "tests/rui_preview_values_tests.inl"
#endif
} // namespace universal_internal

#ifndef RUT_RELEASE
void test_rui_preview_values(const std::filesystem::path &game, const std::string &python)
{
    universal_internal::interact::test_preview_values(game, python);
}
#endif

void list_rui_images(const std::filesystem::path &folder, std::ostream &out)
{
    const auto index = universal_internal::native_rui_preview::index_sprite_directory(folder, false);
    for (const auto &[hash, packages] : index->packages)
        out << hash << '\n';
}
} // namespace rsr
