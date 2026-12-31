// The Camo tab of ReDesign, compiled as its own translation unit.
#define RUT_UNIVERSAL_TU_CAMO
#include "app/universal_internal.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "app/universal_redirect.hpp"
#include "app/universal_efct_editor.hpp"
#include "formats/asset_locator.hpp"
#include "formats/contextual_export.hpp"
#include "formats/map_compile_panel.hpp"
#include "formats/material.hpp"
#include "formats/material_texture_slots.hpp"
#include "formats/scratch.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReDesign/camo/camo_design.hpp"
#include "modules/ReDesign/camo/camo_library.hpp"
#include "modules/ReDesign/camo/material_models.hpp"
namespace rsr
{
namespace universal_internal
{
#include "foundation/plate_ui.inl"
#include "modules/ReDesign/redesign_common.inl"
#include "modules/ReDesign/redesign_look.inl"
#include "modules/ReDesign/redesign_tabs.inl"
#include "universal_camo_data.inl"
#include "universal_camo_ui.inl"
} // namespace universal_internal

const MaterialModels &models_with_material(std::uint64_t material)
{
    using namespace universal_internal;
    static MaterialModels result;
    static std::uint64_t of = 0;
    static std::weak_ptr<const CamoLibrary> from;
    auto &u = camo::ui_state();
    camo::read_library(u);
    camo::let_go(u.sets);
    const auto &library = u.library.library;
    const auto index = installed_asset_index_status();
    result.reading = !library && (index.reading || camo::reading_library(u));
    result.error = library || result.reading   ? std::string()
                   : !u.library.error.empty() ? u.library.error
                   : !index.failure.empty()   ? index.failure
                                              : map::game_folder_missing_text();
    if (of == material && from.lock() == library)
        return result;
    of = material;
    from = library;
    result.models.clear();
    if (!library)
        return result;
    if (const auto uses = library->uses.find(material); uses != library->uses.end())
        for (const auto &use : uses->second)
        {
            const auto &copy = library->copies[use.copy];
            result.models.push_back({copy.name, copy.guid, copy.package, use.skin});
        }
    // The game's levels repeat their models; the first copy is the game's own when it has the material too.
    std::stable_sort(result.models.begin(), result.models.end(),
                     [](const auto &a, const auto &b) { return a.name < b.name; });
    result.models.erase(std::unique(result.models.begin(), result.models.end(),
                                    [](const auto &a, const auto &b) { return a.name == b.name; }),
                        result.models.end());
    return result;
}
bool material_model_request(const MaterialModel &model, MaterialPreviewRequest &request, std::string &error)
{
    using namespace universal_internal;
    CamoModel wanted;
    wanted.name = model.name;
    wanted.guid = model.guid;
    wanted.package = model.package;
    const auto *set = camo::model_set(camo::ui_state(), wanted);
    if (set && !set->asset)
        error = set->error;
    if (!set || !set->asset)
        return false;
    request = camo::model_request(wanted, *set, nullptr, {}, int(model.skin), 0);
    return true;
}
bool universal_camo_status(float height)
{
    auto &s = state();
    if (!s.workspace || s.page != RePaintPage)
        return false;
    camo::status_row(s, height);
    return true;
}
} // namespace rsr
