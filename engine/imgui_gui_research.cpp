// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
#include <rapidjson/document.h>
#include <cctype>
#include <format>
#include <fstream>
#include "foundation/guid.hpp"
namespace rsr
{
namespace igui
{
void package_overview(App &a)
{
    if (a.data->packages.empty())
    {
        ImGui::TextDisabled("No packages loaded");
        return;
    }
    std::map<std::string, std::size_t> totals;
    std::size_t assetCount = 0;
    for (const auto &profiles : a.data->profiles)
        for (const auto &[profile, count] : profiles)
        {
            totals[std::get<0>(profile)] += count;
            assetCount += count;
        }
    ImGui::TextWrapped("%zu packages   %zu assets   %zu asset types", a.data->packages.size(), assetCount,
                       totals.size());
    auto counts = [&](const std::map<std::string, std::size_t> &values, bool vpk) {
        if (ImGui::BeginTable("type-counts", 2,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Asset type", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 85);
            ImGui::TableHeadersRow();
            for (const auto &[type, count] : values)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                auto label = friendly_asset_type(type) + " (" + type + ")";
                ImGui::TextColored(appearance_asset_color(type, vpk), "%s", label.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%zu", count);
            }
            ImGui::EndTable();
        }
    };
    ImGui::BeginChild("loaded-package-inventory", {0, 0}, false);
    ImGui::PushID("all-packages");
    if (ImGui::CollapsingHeader("All packages - totals"))
        counts(totals, false);
    ImGui::PopID();
    for (std::size_t i = 0; i < a.data->packages.size(); ++i)
    {
        const auto &package = a.data->packages[i];
        ImGui::PushID(int(i));
        const auto label =
            path_text(package.path.filename()) + " - " + std::to_string(package.assets.size()) + " assets";
        bool expanded = ImGui::CollapsingHeader(label.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", path_text(package.path).c_str());
        if (expanded)
        {
            ImGui::TextWrapped("%s", path_text(package.path).c_str());
            ImGui::TextDisabled("Format: %s", package.format.c_str());
            std::map<std::string, std::size_t> byType;
            for (const auto &[profile, count] : a.data->profiles[i])
                byType[std::get<0>(profile)] += count;
            counts(byType, is_vpk_package(package));
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}
/* S4 thumbnails: texture assets decode off thread through the shared cache (visible rows only). */
bool asset_thumbnail(App &a, Ref ref, ImTextureRef &texture, ui::ThumbSize size,
                     std::array<unsigned, 2> *source)
{
    const auto &p = a.data->packages[ref.package];
    const auto &x = p.assets[ref.asset];
    // Materials and models: rendered on the GPU with the game's own shaders (material preview service).
    if (p.format == "rpak" && (x.type == "matl" || x.type == "mdl_"))
    {
        MaterialPreviewRequest r;
        r.package_set = std::shared_ptr<const std::vector<Package>>(a.data, &a.data->packages);
        if (x.type == "matl")
            r.guid = x.guid;
        else
        {
            r.model_package = &p;
            r.model_asset = &x;
        }
        const auto result = material_preview_thumb(r, size);
        if (!result.ready)
            return false;
        texture = result.texture;
        return true;
    }
    if (!x.native_export || !(x.type == "txtr" || x.type == "vtf"))
        return false;
    const auto key = ui::thumb_key(std::string_view(reinterpret_cast<const char *>(&x.guid), sizeof(x.guid)),
                                   std::uint64_t(reinterpret_cast<std::uintptr_t>(&p)));
    const auto result = ui::thumbnail(
        key,
        [&] {
            ui::ThumbSource s;
            s.label = x.name;
            s.render = [data = a.data, ref](unsigned side) {
                const auto &pk = data->packages[ref.package];
                const auto &asset = pk.assets[ref.asset];
                auto e = pk.format == "rpak" ? export_contextual_rpak(data->packages, pk, asset, false)
                                             : export_vpk(pk, asset, false);
                for (const auto &f : e.files)
                {
                    const auto ext = lower(path_text(path_utf8(f.path).extension()));
                    std::shared_ptr<const Bytes> bytes;
                    if (ext == ".dds")
                        bytes = std::make_shared<const Bytes>(f.bytes);
                    else if (ext == ".vtf")
                        bytes = std::make_shared<const Bytes>(vtf_preview_dds(f.bytes, 0, 0, 0, 0));
                    else
                        continue;
                    ui::ThumbSource src;
                    src.dds = bytes;
                    const auto info = ui::texture_source_info(src);
                    unsigned mip = 0;
                    while (mip + 1 < info.mips && std::max(info.width >> (mip + 1), info.height >> (mip + 1)) >= side)
                        ++mip;
                    return ui::decode_texture_mip(src, mip);
                }
                return ui::RgbaImage{};
            };
            return s;
        },
        size);
    if (!result.ready)
        return false;
    texture = result.texture;
    if (source)
        *source = {result.width, result.height};
    return true;
}
bool research_thumbnail(App &a, std::size_t row, ImTextureRef &texture, ui::ThumbSize size)
{
    return row < a.data->rows.size() && asset_thumbnail(a, a.data->rows[row], texture, size);
}
ui::Icon asset_icon(std::string_view type)
{
    if (type == "mdl_" || type == "mdl")
        return ui::Icon::Cube;
    if (type == "txtr" || type == "vtf" || type == "txan" || type == "uimg")
        return ui::Icon::Texture;
    if (type == "matl" || type == "vmt" || type == "msnp")
        return ui::Icon::Material;
    if (type == "aseq" || type == "arig" || type == "anim" || type == "asqd")
        return ui::Icon::Sequence;
    if (type == "efct" || type == "pcf")
        return ui::Icon::ReIgnite;
    if (type == "miles_source" || type == "miles_event" || type == "audio" || type == "wav")
        return ui::Icon::Wave;
    if (type == "dtbl" || type == "stgs" || type == "stlt")
        return ui::Icon::Grid;
    if (type == "ui" || type == "rui" || type == "uiia" || type == "font")
        return ui::Icon::ReInterface;
    if (type == "shdr" || type == "shds")
        return ui::Icon::ReShader;
    if (type == "nut" || type == "gnut" || type == "txt" || type == "cfg" || type == "rson" || type == "json" ||
        type == "wrap")
        return ui::Icon::Code;
    return ui::Icon::File;
}
bool chip_has(const TypeChip &chip, const std::string &type)
{
    for (auto t : chip.types)
        if (t && type == t)
            return true;
    return false;
}
/* Type chips: All, the common groups present in the loaded packages, and a More chip with the full checklist. */
void research_type_chips(App &a)
{
    const auto &m = ui::met();
    bool changed = false;
    int presentMask = 0, soloMask = 0, overflowMask = 0;
    bool anyHidden = false;
    for (int c = 0; c < int(std::size(kTypeChips)); ++c)
    {
        bool present = false, solo = true;
        for (const auto &[type, count] : a.type_counts)
        {
            const bool in = chip_has(kTypeChips[c], type);
            present |= in;
            const bool visible = !a.hidden_types.contains(type);
            if (visible != in)
                solo = false;
        }
        if (present)
            presentMask |= 1 << c;
        if (std::string_view(kTypeChips[c].types[0]) == "aseq")
            overflowMask |= 1 << c;
        if (present && solo)
            soloMask |= 1 << c;
    }
    for (const auto &[type, count] : a.type_counts)
        anyHidden |= a.hidden_types.contains(type);
    const bool allHit = ui::chip("All", anyHidden ? ui::Tone::Neutral : ui::Tone::Accent);
    RSR_TUT_CONTROL("research.chip_all");
    if (allHit)
    {
        a.hidden_types.clear();
        changed = true;
    }
    for (int c = 0; c < int(std::size(kTypeChips)); ++c)
    {
        if (!(presentMask & (1 << c)) || (overflowMask & (1 << c)))
            continue;
        ImGui::SameLine(0, m.space_xs);
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(kTypeChips[c].label).x + 2 * m.space_s)
            ImGui::NewLine();
        const bool typeHit = ui::chip(kTypeChips[c].label, soloMask & (1 << c) ? ui::Tone::Accent : ui::Tone::Neutral);
        RSR_TUT_CONTROL_N("research.chip.", kTypeChips[c].label);
        if (typeHit)
        {
            a.hidden_types.clear();
            if (!(soloMask & (1 << c)))
                for (const auto &[type, count] : a.type_counts)
                    if (!chip_has(kTypeChips[c], type))
                        a.hidden_types.insert(type);
            changed = true;
        }
    }
    ImGui::SameLine(0, m.space_xs);
    if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize("...").x + 2 * m.space_s)
        ImGui::NewLine();
    const bool moreHit = ui::chip("...", anyHidden && !(soloMask & ~overflowMask) ? ui::Tone::Accent : ui::Tone::Neutral,
                                  false, "Every asset type, RUI copies and paths");
    RSR_TUT_CONTROL("research.chip_more");
    if (moreHit)
        ImGui::OpenPopup("Asset types");
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0) &&
        rsr::env_setting_w(L"RSR_GUI_CAPTURE_TYPE_FILTER", nullptr, 0) && !ImGui::IsPopupOpen("Asset types"))
        ImGui::OpenPopup("Asset types");
    ImGui::SetNextWindowSizeConstraints({280, 0}, {420, std::min(480.f, ImGui::GetMainViewport()->WorkSize.y * .6f)});
    if (ImGui::BeginPopup("Asset types"))
    {
        RSR_TUT_TARGET_WINDOW("research.types_popup");
        for (int c = 0; c < int(std::size(kTypeChips)); ++c)
            if ((presentMask & overflowMask & (1 << c)) &&
                ImGui::MenuItem(kTypeChips[c].label, nullptr, bool(soloMask & (1 << c))))
            {
                a.hidden_types.clear();
                if (!(soloMask & (1 << c)))
                    for (const auto &[type, count] : a.type_counts)
                        if (!chip_has(kTypeChips[c], type))
                            a.hidden_types.insert(type);
                changed = true;
            }
        if (ui::link_button("Show all"))
        {
            a.hidden_types.clear();
            changed = true;
        }
        ImGui::SameLine(0, m.space_m);
        if (ui::link_button("Hide all"))
        {
            for (const auto &[type, count] : a.type_counts)
                a.hidden_types.insert(type);
            changed = true;
        }
        if (ImGui::Checkbox("Show RUI package copies", &a.show_rui_package_copies))
            changed = true;
        ImGui::Checkbox("Show full paths", &a.research_paths);
        RSR_TUT_BOOL("research.full_paths", &a.research_paths);
        {
            // Thumbnail size, saved with the preferences; the largest step is the largest thumbnail render at this
            // UI scale.
            int side = int(a.preferences.asset_thumbnail);
            const int largest = std::max(44, int(float(ui::thumb_side(ui::ThumbSize::Large)) / m.scale));
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("Show RUI package copies").x + ImGui::GetFrameHeight() +
                                    ImGui::GetStyle().ItemInnerSpacing.x);
            if (ImGui::SliderInt("##asset-thumbnail-size", &side, 44, largest, "Thumbnail size %d px"))
                a.preferences.asset_thumbnail = unsigned(std::clamp(side, 44, largest));
            if (ImGui::IsItemDeactivatedAfterEdit() && !a.preferences_failed)
                save_preferences_preserving_roam(a.settings_path, a.preferences);
            RSR_TUT_TARGET("research.thumbnail_size");
        }
        ImGui::Separator();
        for (const auto &[type, count] : a.type_counts)
        {
            ImGui::PushID(type.c_str());
            const bool visible = !a.hidden_types.contains(type);
            bool checked = visible;
            ImGui::PushStyleColor(ImGuiCol_Text, appearance_asset_color(type, a.type_vpk.at(type)));
            const auto label = friendly_asset_type(type) + " (" + type + ")  " + std::to_string(count);
            if (ImGui::Checkbox(label.c_str(), &checked))
            {
                if (visible)
                    a.hidden_types.insert(type);
                else
                    a.hidden_types.erase(type);
                changed = true;
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    if (changed)
        filter(a);
}
void click_asset_row(App &a, int i, std::size_t index)
{
    auto &io = ImGui::GetIO();
    if (io.KeyShift && a.selection_anchor != SIZE_MAX)
    {
        auto anchor = std::find(a.visible.begin(), a.visible.end(), a.selection_anchor);
        if (!io.KeyCtrl)
            a.selected.clear();
        if (anchor != a.visible.end())
        {
            auto from = std::min<std::size_t>(anchor - a.visible.begin(), std::size_t(i)),
                 to = std::max<std::size_t>(anchor - a.visible.begin(), std::size_t(i));
            for (auto row = from; row <= to; ++row)
                a.selected.insert(a.visible[row]);
        }
        else
            a.selected.insert(index);
    }
    else if (io.KeyCtrl)
    {
        if (a.selected.contains(index))
            a.selected.erase(index);
        else
            a.selected.insert(index);
    }
    else
    {
        a.selected.clear();
        a.selected.insert(index);
    }
    if (!io.KeyShift)
        a.selection_anchor = index;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        export_selection(a);
    else
        select(a, index);
}
/* Packages section: one row per package with its asset count; click filters, right-click unloads. */
void research_packages(App &a)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::BeginDisabled(a.busy);
    if (ui::section_title("PACKAGES", -1, ui::Icon::Plus, "Open packages"))
        load(a, pick_files(a.window));
    RSR_TUT_TARGET("research.open_packages");
    ImGui::EndDisabled();
    if (a.data->packages.empty())
    {
        ui::drop_zone("retriever-drop", "Drop RPAK, VPK or bank files", {-1, ImGui::GetFontSize() * 4});
        RSR_TUT_TARGET("research.drop");
        return;
    }
    const float rowh = ImGui::GetFontSize() + m.space_s;
    const int rows = int(a.data->packages.size()) + int(!a.package_filter.empty());
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0});
    ImGui::BeginChild("retriever-packages", {0, std::min(float(rows), 6.5f) * rowh}, ImGuiChildFlags_None);
    std::optional<std::size_t> removePackage;
    auto row = [&](const char *name, std::size_t count, bool active, const char *tooltip) -> bool {
        const auto p = ImGui::GetCursorScreenPos();
        const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const bool hit = ImGui::InvisibleButton("##pkg", {w, rowh});
        RSR_TUT_CONTROL_N("research.package.", name);
        auto *draw = ImGui::GetWindowDrawList();
        if (active || ImGui::IsItemHovered())
            draw->AddRectFilled(p, {p.x + w, p.y + rowh}, active ? t.accent_soft : t.hover, m.radius_s);
        ui::draw_icon(draw, ui::Icon::RePackage, {p.x + m.space_m, p.y + rowh * .5f}, ImGui::GetFontSize() * .8f,
                      active ? t.accent : t.dim);
        char n[24];
        std::snprintf(n, sizeof(n), "%zu", count);
        const float nw = ImGui::CalcTextSize(n).x;
        draw->PushClipRect(p, {p.x + w - nw - m.space_m, p.y + rowh}, true);
        draw->AddText({p.x + m.space_xl + 4, p.y + (rowh - ImGui::GetFontSize()) * .5f}, t.text, name);
        draw->PopClipRect();
        draw->AddText({p.x + w - nw - m.space_xs, p.y + (rowh - ImGui::GetFontSize()) * .5f}, t.faint, n);
        if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", tooltip);
        return hit;
    };
    if (!a.package_filter.empty())
    {
        ImGui::PushID("all");
        if (row("All packages", a.data->rows.size(), a.package_filter.empty(), nullptr))
        {
            a.package_filter.clear();
            filter(a);
        }
        ImGui::PopID();
    }
    for (std::size_t index = 0; index < a.data->packages.size(); ++index)
    {
        const auto &p = a.data->packages[index];
        ImGui::PushID(int(index));
        const auto full = path_text(p.path);
        const bool active = a.package_filter == full;
        if (row(path_text(p.path.filename()).c_str(), p.assets.size(), active, full.c_str()))
        {
            if (active)
                a.package_filter.clear();
            else
                a.package_filter = full;
            filter(a);
        }
        if (ImGui::BeginPopupContextItem("package-menu"))
        {
            const bool only = ImGui::MenuItem("Show only this package");
            RSR_TUT_CONTROL("research.package_menu.only");
            if (only)
            {
                a.package_filter = full;
                filter(a);
            }
            const bool details = ImGui::MenuItem("Package details");
            RSR_TUT_CONTROL("research.package_menu.details");
            if (details)
            {
                a.file_info_package = index;
                a.info_tab = info_tab_details;
                a.info_open = true;
                ImGui::SetWindowFocus("Asset info");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Unload", nullptr, false, !a.busy))
                removePackage = index;
            RSR_TUT_TARGET("research.package_menu.unload");
            if (ImGui::MenuItem("Unload all", nullptr, false, !a.busy))
                removePackage = SIZE_MAX;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    if (removePackage)
    {
        if (*removePackage == SIZE_MAX)
            unload(a, true);
        else
            unload(a, false, removePackage);
    }
}
/* Asset list as thumbnail rows (clipped); the classic details table stays one toggle away. */
void research_rows(App &a)
{
    const auto &m = ui::met();
    {
        static bool captured = false;
        wchar_t type[16]{};
        if (!captured && !a.capture_path.empty() && !a.busy &&
            rsr::env_setting_w(L"RSR_GUI_CAPTURE_ASSET_TYPE", type, 16))
        {
            captured = true;
            const auto wanted = utf8(type);
            for (auto index : a.visible)
            {
                const auto ref = a.data->rows[index];
                if (a.data->packages[ref.package].assets[ref.asset].type == wanted)
                {
                    a.selected = {index};
                    a.selection_anchor = index;
                    a.scroll_to_asset = index;
                    select(a, index);
                    break;
                }
            }
        }
    }
    ImGui::BeginDisabled(a.busy);
    // Row thumbnails at the saved size (Preferences::asset_thumbnail); rendered at the smallest thumbnail size that
    // covers it.
    const float side = float(a.preferences.asset_thumbnail) * m.scale, rowh = side + 2 * m.space_s;
    const auto thumb_size =
        side > float(ui::thumb_side(ui::ThumbSize::Small)) ? ui::ThumbSize::Large : ui::ThumbSize::Small;
    std::optional<std::size_t> contextRequest;
    ImVec2 contextPosition;
    ImGui::BeginChild("retriever-rows", {0, -(ImGui::GetFrameHeight() + m.space_xs)}, ImGuiChildFlags_None);
    ImGuiListClipper clip;
    clip.Begin(int(a.visible.size()), rowh + 2 * m.scale);
    if (a.scroll_to_asset != SIZE_MAX)
    {
        auto target = std::find(a.visible.begin(), a.visible.end(), a.scroll_to_asset);
        if (target != a.visible.end())
            clip.IncludeItemByIndex(int(target - a.visible.begin()));
    }
    static std::string title, subtitle;
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto index = a.visible[i];
            const auto ref = a.data->rows[index];
            const auto &p = a.data->packages[ref.package];
            const auto &x = p.assets[ref.asset];
            ImGui::PushID(int(index));
            title = x.name.empty() ? hex64(x.guid) : x.name;
            if (!a.research_paths)
            {
                auto slash = title.find_last_of("/\\");
                if (slash != std::string::npos)
                    title.erase(0, slash + 1);
            }
            subtitle = research_type_name(x.type);
            ui::ThumbRow r;
            r.icon = asset_icon(x.type);
            r.icon_color = ImGui::GetColorU32(appearance_asset_color(x.type, is_vpk_package(p)));
            r.title = title.c_str();
            r.subtitle = subtitle.c_str();
            r.selected = a.selected.contains(index);
            if (!x.blocker.empty())
            {
                r.status = "Blocked";
                r.status_tone = ui::Tone::Warn;
                r.status_dot_only = true;
            }
            r.side = side;
            ImTextureRef thumb;
            if (research_thumbnail(a, index, thumb, thumb_size))
            {
                r.texture = thumb;
                r.has_texture = true;
            }
            const bool rowHit = ui::thumb_row("row", r);
            RSR_TUT_CONTROL_N("research.row.", title);
            if (ui::tutorial::g_live)
                RSR_TUT_CONTROL_N("research.asset.", hex64(x.guid));
            if (rowHit)
                click_asset_row(a, i, index);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                contextRequest = index;
                contextPosition = ImGui::GetMousePos();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            {
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(x.name.empty() ? hex64(x.guid).c_str() : x.name.c_str());
                ImGui::TextDisabled("%s v%u  %s", x.type.c_str(), x.version, hex64(x.guid).c_str());
                ImGui::TextDisabled("%s", path_text(p.path).c_str());
                if (!x.blocker.empty())
                    ImGui::TextWrapped("%s", x.blocker.c_str());
                ImGui::EndTooltip();
            }
            if (index == a.scroll_to_asset)
            {
                ImGui::SetScrollHereY(.5f);
                a.scroll_to_asset = SIZE_MAX;
            }
            ImGui::PopID();
        }
    if (contextRequest && (!ImGui::IsPopupOpen("Asset row") || a.asset_context_row != contextRequest))
    {
        a.asset_context_row = contextRequest;
        ImGui::SetNextWindowPos(contextPosition, ImGuiCond_Appearing);
        ImGui::OpenPopup("Asset row");
    }
    asset_row_menu(a);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        rsr::keys::pressed("research.select_all", true))
    {
        a.selected.clear();
        a.selected.insert(a.visible.begin(), a.visible.end());
    }
    ImGui::EndChild();
    ImGui::EndDisabled();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%zu of %zu", a.visible.size(), a.data->rows.size());
    RSR_TUT_TARGET("research.count");
    if (!a.selected.empty())
    {
        ImGui::SameLine(0, m.space_m);
        ImGui::TextDisabled("%zu selected", a.selected.size());
    }
    ImGui::SameLine(ImGui::GetContentRegionMax().x - m.icon_button);
    if (ui::icon_button("as-table", ui::Icon::List, "Details table"))
        a.research_table = true;
}
/* Interactive tutorials (src/tutorials/tut_research*.cpp): the states their steps wait for and the requests they make.
   Requests wait for a free worker and run in order. Only example packages in the tutorial workspace are opened, and
   they are unloaded again when the tutorial ends, with the filters, layout and selection the user had. */
void research_tutorial(App &a)
{
    namespace tut = ui::tutorial;
    struct Request
    {
        enum Kind
        {
            open,
            show,
            select,
            tab,
            table,
            clear,
            folder
        } kind;
        std::string text;
    };
    struct Selection
    {
        fs::path package;
        std::uint64_t guid = 0;
        std::string name, type;
    };
    static std::vector<Request> queue;
    static bool remembered = false, ending = false;
    static std::optional<Selection> reselect;
    static fs::path export_folder;
    auto take = [&](Request::Kind kind, const char *text) {
        if (text)
            queue.push_back({kind, text});
    };
    take(Request::open, RSR_TUT_REQUEST("research.open"));
    take(Request::show, RSR_TUT_REQUEST("research.show"));
    take(Request::select, RSR_TUT_REQUEST("research.select"));
    take(Request::tab, RSR_TUT_REQUEST("research.info_tab"));
    take(Request::table, RSR_TUT_REQUEST("research.table"));
    take(Request::clear, RSR_TUT_REQUEST("research.clear_filters"));
    take(Request::folder, RSR_TUT_REQUEST("research.export_folder"));
    if (!tut::g_live && !ending && !reselect)
        return;

    static const void *seen = nullptr;
    static std::vector<bool> example_package; // by package index: the file is in the tutorial workspace
    auto refresh = [&] {
        if (seen == a.data.get() && example_package.size() == a.data->packages.size())
            return;
        seen = a.data.get();
        example_package.clear();
        for (const auto &p : a.data->packages)
            example_package.push_back(tut::in_workspace(p.path));
    };
    refresh();
    if (ending && !a.busy)
    {
        for (std::size_t i = example_package.size(); i-- > 0;)
            if (example_package[i])
                unload(a, false, i, false);
        ending = false;
        filter(a);
        refresh();
    }
    if (reselect && !ending && !a.busy)
    {
        const auto wanted = std::move(*reselect);
        reselect.reset();
        for (std::size_t i = 0; i < a.data->rows.size(); ++i)
        {
            const auto &p = a.data->packages[a.data->rows[i].package];
            const auto &x = p.assets[a.data->rows[i].asset];
            if (p.path != wanted.package || x.guid != wanted.guid || x.type != wanted.type || x.name != wanted.name)
                continue;
            a.selected = {i};
            a.selection_anchor = i;
            a.scroll_to_asset = i;
            select(a, i);
            break;
        }
    }
    if (!tut::g_live)
        return;
    if (!remembered && !ending && !reselect)
    {
        remembered = true;
        std::optional<Selection> selection;
        if (a.active < a.data->rows.size() && !example_package[a.data->rows[a.active].package])
        {
            const auto &p = a.data->packages[a.data->rows[a.active].package];
            const auto &x = p.assets[a.data->rows[a.active].asset];
            selection = Selection{p.path, x.guid, x.name, x.type};
        }
        tut::on_exit([&a, selection, search = a.search, hidden = a.hidden_types, package = a.package_filter,
                      copies = a.show_rui_package_copies, silent = a.hide_silent_events, table = a.research_table,
                      paths = a.research_paths, info = a.info_open, tab = a.info_tab, scope = a.export_dependency_scope,
                      format = a.model_export_format, raw = a.raw, alpha = a.texture_alpha, invert = a.texture_invert,
                      checker = a.texture_checker, classic = research_texture_classic, sequence = a.animation_filter,
                      speed = a.animation_speed, loop = a.animation_loop, find = a.show_find] {
            a.search = search;
            a.hidden_types = hidden;
            a.package_filter = package;
            a.show_rui_package_copies = copies;
            a.hide_silent_events = silent;
            a.research_table = table;
            a.research_paths = paths;
            a.info_open = info;
            a.info_tab = tab;
            a.export_dependency_scope = scope;
            a.model_export_format = format;
            a.raw = raw;
            a.texture_alpha = alpha;
            a.texture_invert = invert;
            a.texture_checker = checker;
            research_texture_classic = classic;
            a.animation_filter = sequence;
            a.animation_speed = speed;
            a.animation_loop = loop;
            a.show_find = find;
            a.player.stop();
            if (!a.busy)
                std::erase_if(a.documents, [](const auto &entry) { return ui::tutorial::in_workspace(entry.first); });
            queue.clear();
            export_folder.clear();
            remembered = false;
            reselect = selection;
            ending = true; // the example packages close on the next frame with a free worker
        });
    }
    // "type:name": the name is the source path of the asset (its GUID is made from it) or a part of the shown name.
    auto find_example = [&](const std::string &text) -> std::size_t {
        const auto colon = text.find(':');
        if (colon == std::string::npos)
            return SIZE_MAX;
        const auto type = text.substr(0, colon), name = text.substr(colon + 1);
        const auto guid = string_to_guid(name);
        for (std::size_t i = 0; i < a.data->rows.size(); ++i)
        {
            const auto ref = a.data->rows[i];
            const auto &x = a.data->packages[ref.package].assets[ref.asset];
            if (example_package[ref.package] && x.type == type &&
                (x.guid == guid || x.name.find(name) != std::string::npos))
                return i;
        }
        return SIZE_MAX;
    };
    while (!queue.empty() && !a.busy && !ending && !reselect && remembered)
    {
        const auto next = std::move(queue.front());
        queue.erase(queue.begin());
        if (next.kind == Request::open)
        {
            const auto file = tut::example(next.text.c_str());
            const bool open = std::any_of(a.data->packages.begin(), a.data->packages.end(), [&](const Package &p) {
                std::error_code ec;
                return p.path == file || fs::equivalent(p.path, file, ec);
            });
            if (!open)
                load(a, {file}, false, true);
        }
        else if (next.kind == Request::show || next.kind == Request::select)
        {
            const auto index = find_example(next.text);
            if (index == SIZE_MAX)
                continue;
            if (std::find(a.visible.begin(), a.visible.end(), index) == a.visible.end())
            {
                a.search.clear();
                a.hidden_types.clear();
                a.package_filter.clear();
                filter(a);
            }
            a.scroll_to_asset = index;
            if (next.kind == Request::select && a.active != index)
            {
                a.selected = {index};
                a.selection_anchor = index;
                select(a, index);
            }
        }
        else if (next.kind == Request::tab)
        {
            const int tab = next.text == "materials"   ? info_tab_materials
                            : next.text == "sequences" ? info_tab_sequences
                            : next.text == "details"   ? info_tab_details
                                                       : info_tab_asset;
            if (a.blender.tab())
                a.blender.set_tab(false);
            show_info_tab(a, tab);
        }
        else if (next.kind == Request::table)
            a.research_table = next.text == "on";
        else if (next.kind == Request::clear)
        {
            a.search.clear();
            a.hidden_types.clear();
            a.package_filter.clear();
            filter(a);
        }
        else if (next.kind == Request::folder)
        {
            // The export folder picker opens in the remembered folder: point it at the workspace, then put it back.
            const auto memory = folder_memory(a, "export");
            const auto wanted = tut::workspace() / "research" / "export" / next.text;
            std::error_code ec;
            fs::create_directories(wanted, ec);
            if (ec || export_folder == wanted)
                continue;
            if (!memory.empty())
            {
                std::optional<std::string> before;
                if (fs::is_regular_file(memory, ec))
                {
                    std::ifstream in(memory, std::ios::binary);
                    before.emplace(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                }
                tut::on_exit([memory, before] {
                    std::error_code ignored;
                    if (!before)
                        fs::remove(memory, ignored);
                    else
                        std::ofstream(memory, std::ios::binary | std::ios::trunc) << *before;
                });
                std::ofstream(memory, std::ios::binary | std::ios::trunc) << path_text(wanted);
            }
            export_folder = wanted;
        }
    }

    const bool idle = !a.busy && queue.empty() && !ending && !reselect;
    auto opened = [&](const char *file) {
        if (!idle)
            return false;
        for (std::size_t i = 0; i < a.data->packages.size(); ++i)
            if (example_package.size() == a.data->packages.size() && example_package[i] &&
                path_text(a.data->packages[i].path.filename()) == file)
                return true;
        return false;
    };
    refresh();
    RSR_TUT_STATE("research.idle", idle);
    RSR_TUT_STATE("research.unsaved", std::any_of(a.documents.begin(), a.documents.end(), [](const auto &entry) {
                      return (entry.second->change_count() || entry.second->has_invalid_drafts()) &&
                             !ui::tutorial::in_workspace(entry.first);
                  }));
    RSR_TUT_STATE("research.open.pack", opened("tutorial_pack.rpak"));
    RSR_TUT_STATE("research.open.models", opened("tutorial_models.rpak"));
    RSR_TUT_STATE("research.open.effects", opened("tutorial_effects.rpak"));
    RSR_TUT_STATE("research.open.sound", opened("tutorial_tone.wav"));
    RSR_TUT_STATE("research.open.vpk", opened("tutorial_client_dir.vpk"));
    const Asset *active = nullptr;
    if (idle && a.active < a.data->rows.size() && example_package[a.data->rows[a.active].package])
        active = &a.data->packages[a.data->rows[a.active].package].assets[a.data->rows[a.active].asset];
    auto shows = [&](std::string_view type) { return active && active->type == type; };
    RSR_TUT_STATE("research.selected.texture", shows("txtr"));
    RSR_TUT_STATE("research.selected.material", shows("matl"));
    RSR_TUT_STATE("research.selected.shader", shows("shds") || shows("shdr"));
    RSR_TUT_STATE("research.selected.table", shows("dtbl"));
    RSR_TUT_STATE("research.selected.model", shows("mdl_"));
    RSR_TUT_STATE("research.selected.rig", shows("arig"));
    RSR_TUT_STATE("research.selected.sequence", shows("aseq"));
    RSR_TUT_STATE("research.selected.effect", shows("efct"));
    RSR_TUT_STATE("research.selected.sound", shows("wav"));
    RSR_TUT_STATE("research.selected.text", shows("vmt"));
    RSR_TUT_STATE("research.multi", a.selected.size() > 1);
    RSR_TUT_STATE("research.searched", !a.search.empty());
    RSR_TUT_STATE("research.types_hidden", !a.hidden_types.empty());
    RSR_TUT_STATE("research.types_all", a.hidden_types.empty());
    RSR_TUT_STATE("research.package_filtered", !a.package_filter.empty());
    RSR_TUT_STATE("research.table_view", a.research_table);
    RSR_TUT_STATE("research.rows_view", !a.research_table);
    RSR_TUT_STATE("research.draft", active && a.view->document && a.view->document->change_count());
    RSR_TUT_STATE("research.no_draft", active && a.view->document && !a.view->document->change_count());
    RSR_TUT_STATE("research.sequence_on", idle && a.view->model && a.animation);
    RSR_TUT_STATE("research.bind_pose", idle && a.view->model && !a.animation);
    RSR_TUT_STATE("research.playing", a.animation ? a.animation_playing
                                                  : a.scene_ready && a.view->effect && scene_view_status(a.scene).playing);
    RSR_TUT_STATE("research.paused", a.animation ? !a.animation_playing
                                                 : a.scene_ready && a.view->effect && !scene_view_status(a.scene).playing);
    RSR_TUT_STATE("research.tab.asset", a.info_open && a.info_tab == info_tab_asset);
    RSR_TUT_STATE("research.tab.materials", a.info_open && a.info_tab == info_tab_materials);
    RSR_TUT_STATE("research.tab.sequences", a.info_open && a.info_tab == info_tab_sequences);
    RSR_TUT_STATE("research.tab.details", a.info_open && a.info_tab == info_tab_details);
    std::error_code ec;
    RSR_TUT_STATE("research.exported",
                  idle && !export_folder.empty() &&
                      fs::exists(export_folder.parent_path() /
                                     (export_folder.filename().wstring() + L".export-report.json"),
                                 ec));
}
void research_panel(App &a)
{
    ImGui::Begin("Asset explorer", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("research.panel.list");
    const auto &m = ui::met();
    research_palette(a);
    research_tutorial(a);
    if (a.research_table)
    {
        if (ui::link_button("Thumbnail rows", ui::Icon::Grid))
            a.research_table = false;
        RSR_TUT_CONTROL("research.thumbnail_rows");
        asset_list_contents(a);
        ImGui::End();
        return;
    }
    research_packages(a);
    if (!a.data->packages.empty())
    {
        ImGui::Dummy({0, m.space_xs});
        static char search[256]{};
        if (a.search != search)
            std::snprintf(search, sizeof(search), "%s", a.search.c_str());
        if (research_focus_filter)
        {
            research_focus_filter = false;
            ImGui::SetKeyboardFocusHere();
        }
        if (ui::search_field("##retriever-filter", search, int(sizeof(search)), "Filter by name or GUID", nullptr, -1))
        {
            a.search = search;
            filter(a);
        }
        research_type_chips(a);
        ImGui::Dummy({0, m.space_xs});
        research_rows(a);
    }
    ui::drop_overlay("Drop packages to open them");
    ImGui::End();
}
/* View and ADS: weapon config sources for the first-person projection. Every config is read from the loaded packages
   or a chosen file and matched to the model by its own WeaponData viewmodel key; nothing is per weapon. */
struct ViewConfigEntry
{
    std::string name, label, viewmodel;
    std::size_t package = 0, asset = 0;
    AlphaConfig::Document document;
};
struct ViewConfigCatalog
{
    std::vector<ViewConfigEntry> entries;
    std::size_t read = 0, failed = 0;
};
struct ViewConfigState
{
    int source = 0; // 0 Cached (every loaded config), 1 RPAK (loaded weapon assets), 2 Loose file
    std::weak_ptr<const Snapshot> catalog_data;
    std::shared_ptr<ViewConfigCatalog> catalog;
    std::atomic_bool scan_done{false};
    std::atomic_size_t scan_read{0}, scan_total{0}; // candidates read and found, shown as progress while scanning
    std::weak_ptr<const Snapshot> scan_data;        // package set the running scan reads; a new set cancels it
    std::shared_ptr<ViewConfigCatalog> scanned;
    std::mutex mutex;
    std::vector<std::size_t> matched; // catalog indices whose viewmodel names the model
    std::string matched_model, preferred, selection, status;
    std::vector<Ref> rpak; // RPAK source: weapon definitions and wrapped text configs, read when selected
    std::weak_ptr<const Snapshot> rpak_data;
    fs::path loose;
    char search[128]{};
    std::jthread scan; // last member: stopped and joined before the state it writes is destroyed
};
namespace
{
std::string view_config_key(std::string text)
{
    std::replace(text.begin(), text.end(), '\\', '/');
    return lower(std::move(text));
}
std::string view_config_file(const std::string &name)
{
    const auto key = view_config_key(name);
    return key.substr(key.find_last_of('/') + 1);
}
bool view_config_text_asset(const Package &p, const Asset &asset)
{
    if (asset.name.empty() || !view_config_file(asset.name).ends_with(".txt"))
        return false;
    return is_vpk_package(p) || (p.format == package_format::rpak && asset.type == "wrap");
}
bool view_config_asset(const Package &p, const Asset &asset)
{
    return (p.format == package_format::rpak && asset.type == "wepn") || view_config_text_asset(p, asset);
}
/* WEPN v1 key tree (structured.cpp JSON) to the shared config document: scope is the node path from the root. */
void view_config_tree(const rapidjson::Value &node, std::string scope, AlphaConfig::Document &d)
{
    if (!node.IsObject() || !node.HasMember("name") || !node["name"].IsString())
        throw Error("Invalid weapon definition tree");
    if (!scope.empty())
        scope += '/';
    scope += node["name"].GetString();
    if (node.HasMember("values") && node["values"].IsArray())
        for (const auto &v : node["values"].GetArray())
        {
            if (!v.IsObject() || !v.HasMember("key") || !v["key"].IsString() || !v.HasMember("value"))
                throw Error("Invalid weapon definition value");
            const auto &value = v["value"];
            std::string text;
            const bool real =
                v.HasMember("type") && v["type"].IsString() && std::string_view(v["type"].GetString()) == "float";
            if (value.IsString())
                text = value.GetString();
            else if (real && value.IsNumber())
                text = std::format("{}", float(value.GetDouble()));
            else if (value.IsUint64())
                text = std::to_string(value.GetUint64());
            else if (value.IsInt64())
                text = std::to_string(value.GetInt64());
            else if (value.IsNumber())
                text = std::format("{}", value.GetDouble());
            else
                throw Error("Unknown weapon definition value type");
            d.values.push_back({scope, v["key"].GetString(), std::move(text), d.name, 0, false});
        }
    if (node.HasMember("children") && node["children"].IsArray())
        for (const auto &child : node["children"].GetArray())
            view_config_tree(child, scope, d);
}
AlphaConfig::Document read_view_config(std::span<const Package> packages, const Package &p, const Asset &asset)
{
    if (asset.type == "wepn")
    {
        auto preview = preview_structured(packages, p, asset);
        rapidjson::Document json;
        json.Parse(preview.text.data(), preview.text.size());
        if (json.HasParseError() || !json.IsObject() || !json.HasMember("data"))
            throw Error("Weapon definition is unreadable");
        AlphaConfig::Document d;
        d.name = preview.name.empty() ? asset.name : preview.name;
        view_config_tree(json["data"], {}, d);
        return d;
    }
    Bytes bytes;
    if (is_vpk_package(p))
    {
        auto out = export_vpk(p, asset, false);
        if (out.files.empty())
            throw Error("Config file is empty");
        bytes = std::move(out.files.front().bytes);
    }
    else
        bytes = read_wrap(p, asset);
    std::string text(bytes.begin(), bytes.end());
    while (!text.empty() && text.back() == '\0')
        text.pop_back();
    return AlphaConfig::Parse(asset.name, std::move(text));
}
bool view_config_is_weapon(const AlphaConfig::Document &d)
{
    return std::any_of(d.values.begin(), d.values.end(), [](const AlphaConfig::Value &v) {
        return v.scope == "WeaponData" || v.scope.starts_with("WeaponData/");
    });
}
/* #base lookup inside one source: exact name, then the same file name, preferring the same package. */
template <class Name>
std::optional<std::size_t> view_config_base(std::size_t count, Name name, std::size_t package, const std::string &base,
                                            const std::function<std::size_t(std::size_t)> &packageOf)
{
    const auto exact = view_config_key(base), file = view_config_file(base);
    std::optional<std::size_t> any;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto key = view_config_key(name(i));
        if (key == exact || key.ends_with("/" + exact))
            return i;
        if (view_config_file(key) == file && (!any || packageOf(i) == package))
            any = i;
    }
    return any;
}
AlphaConfig::Fetch view_config_catalog_fetch(const ViewConfigCatalog &c, std::size_t package)
{
    return [&c, package](const std::string &, const std::string &base) {
        auto found = view_config_base(
            c.entries.size(), [&](std::size_t i) { return c.entries[i].name; }, package, base,
            [&](std::size_t i) { return c.entries[i].package; });
        if (!found)
            throw Error("Missing #base config: " + base);
        return c.entries[*found].document;
    };
}
/* Weapon-config scope test on a bounded head of a KeyValues text (the ReArmory discovery rule, weapon_format.json):
   the first statement after comments and # directives opens the WeaponData block. Reads only the tokens it needs,
   so text configs that are not weapon configs are rejected without being parsed. */
bool view_config_opens_weapon(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    std::size_t at = 0;
    auto token = [&](bool &quoted) -> std::optional<std::string_view> {
        for (;;)
        {
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
                ++at;
            if (text.substr(at, 2) != "//")
                break;
            at = text.find('\n', at);
            if (at == std::string_view::npos)
                return std::nullopt;
        }
        if (at >= text.size())
            return std::nullopt;
        quoted = text[at] == '"';
        if (quoted)
        {
            const auto end = text.find('"', at + 1);
            if (end == std::string_view::npos)
                return std::nullopt;
            const auto value = text.substr(at + 1, end - at - 1);
            at = end + 1;
            return value;
        }
        if (text[at] == '{' || text[at] == '}')
            return text.substr(at++, 1);
        const auto start = at;
        while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && text[at] != '{' &&
               text[at] != '}' && text[at] != '"')
            ++at;
        return text.substr(start, at - start);
    };
    bool quoted = false;
    for (;;)
    {
        const auto key = token(quoted);
        if (!key)
            return false;
        if (!quoted && key->starts_with("#"))
        {
            if (!token(quoted)) // the directive's argument
                return false;
            continue;
        }
        const auto brace = token(quoted);
        return brace && !quoted && *brace == "{" && lower(std::string(*key)) == "weapondata";
    }
}
/* Every weapon config of the loaded packages. Candidates are chosen by format (RPAK weapon definitions; wrapped or
   VPK .txt text), text candidates are read in parallel on the shared bounded pool and kept only when their head opens
   the WeaponData block. `read`/`total` report progress; a stop request (package set changed) ends the scan early. */
std::shared_ptr<ViewConfigCatalog> scan_view_configs(const Snapshot &data, std::stop_token stop,
                                                     std::atomic_size_t &read, std::atomic_size_t &total)
{
    auto c = std::make_shared<ViewConfigCatalog>();
    std::vector<Ref> candidates;
    for (std::size_t pi = 0; pi < data.packages.size() && !stop.stop_requested(); ++pi)
        for (std::size_t ai = 0; ai < data.packages[pi].assets.size(); ++ai)
            if (view_config_asset(data.packages[pi], data.packages[pi].assets[ai]))
                candidates.push_back({pi, ai});
    total = candidates.size();
    std::vector<std::optional<AlphaConfig::Document>> documents(candidates.size());
    std::atomic_size_t failed{0};
    auto readOne = [&](std::size_t i) {
        if (stop.stop_requested())
            return;
        const auto &p = data.packages[candidates[i].package];
        const auto &asset = p.assets[candidates[i].asset];
        try
        {
            if (asset.type == "wepn")
                documents[i] = read_view_config(data.packages, p, asset);
            else
            {
                Bytes bytes;
                if (is_vpk_package(p))
                {
                    auto out = export_vpk(p, asset, false);
                    if (!out.files.empty())
                        bytes = std::move(out.files.front().bytes);
                }
                else
                    bytes = read_wrap(p, asset);
                std::string text(bytes.begin(), bytes.end());
                while (!text.empty() && text.back() == '\0')
                    text.pop_back();
                if (view_config_opens_weapon(text))
                    documents[i] = AlphaConfig::Parse(asset.name, std::move(text));
            }
        }
        catch (const std::exception &)
        {
            ++failed;
        }
        ++read;
    };
    /* RPAK weapon definitions decode through the structured reader on this thread; text reads go to the pool. */
    std::vector<std::size_t> text;
    for (std::size_t i = 0; i < candidates.size(); ++i)
        if (data.packages[candidates[i].package].assets[candidates[i].asset].type == "wepn")
            readOne(i);
        else
            text.push_back(i);
    parallel_for_budgeted(
        text.size(),
        [&](std::size_t k) {
            const auto &asset = data.packages[candidates[text[k]].package].assets[candidates[text[k]].asset];
            std::uint64_t bytes = asset.preload.size + asset.data.size;
            for (const auto &chunk : asset.chunks)
                bytes += chunk.expanded;
            return std::max<std::uint64_t>(bytes * 2, 1);
        },
        parallel_package_budget, [&](std::size_t k) { readOne(text[k]); });
    if (stop.stop_requested())
        return c;
    c->read = read;
    c->failed = failed;
    for (std::size_t i = 0; i < candidates.size(); ++i)
    {
        if (!documents[i] || !view_config_is_weapon(*documents[i]))
            continue;
        ViewConfigEntry e;
        e.name = documents[i]->name;
        e.package = candidates[i].package;
        e.asset = candidates[i].asset;
        e.document = std::move(*documents[i]);
        c->entries.push_back(std::move(e));
    }
    /* Labels stay unique when the same config ships in several packages. */
    std::map<std::string, unsigned> names;
    for (const auto &e : c->entries)
        ++names[view_config_key(e.name)];
    for (std::size_t i = 0; i < c->entries.size() && !stop.stop_requested(); ++i)
    {
        auto &e = c->entries[i];
        e.label = names[view_config_key(e.name)] > 1
                      ? e.name + "  in  " + path_text(data.packages[e.package].path.filename())
                      : e.name;
        try
        {
            auto values = AlphaConfig::Resolve(e.document, view_config_catalog_fetch(*c, e.package));
            if (auto it = values.find({"WeaponData", "viewmodel"}); it != values.end() && !it->second.ambiguous)
                e.viewmodel = it->second.value;
        }
        catch (const std::exception &)
        {
        }
    }
    return c;
}
void select_cached_view_config(App &a, ViewConfigState &v, std::size_t index)
{
    const auto &e = v.catalog->entries.at(index);
    v.selection = e.label;
    apply_scene_viewmodel_config(a.scene, e.document, view_config_catalog_fetch(*v.catalog, e.package));
}
/* Model name as the config's viewmodel key spells it: the scene model, else the active asset. */
std::string view_config_model_name(const App &a)
{
    if (a.view && a.view->model && !a.view->model->name.empty())
        return a.view->model->name;
    if (a.active < a.data->rows.size())
    {
        const auto ref = a.data->rows[a.active];
        return a.data->packages[ref.package].assets[ref.asset].name;
    }
    return {};
}
void match_view_config(App &a, ViewConfigState &v)
{
    v.matched.clear();
    v.selection.clear();
    v.matched_model = view_config_model_name(a);
    clear_scene_viewmodel_config(a.scene);
    const auto full = view_config_key(v.matched_model), file = view_config_file(v.matched_model);
    std::vector<std::size_t> names, paths;
    for (std::size_t i = 0; i < v.catalog->entries.size(); ++i)
    {
        const auto path = view_config_key(v.catalog->entries[i].viewmodel);
        if (path.empty() || file.empty() || view_config_file(path) != file)
            continue;
        names.push_back(i);
        if (path.find('/') != std::string::npos && (full == path || full.ends_with("/" + path)))
            paths.push_back(i);
    }
    v.matched = paths.empty() ? names : paths;
    for (auto i : v.matched)
        if (v.catalog->entries[i].label == v.preferred)
        {
            select_cached_view_config(a, v, i);
            v.status = "Using your model match";
            return;
        }
    if (v.matched.size() == 1)
    {
        select_cached_view_config(a, v, v.matched.front());
        v.status = "Matched to model";
    }
    else
        v.status = v.matched.empty() ? "No config names this model; choose a config"
                                     : "Several configs name this model; choose one";
}
void refresh_rpak_view_configs(App &a, ViewConfigState &v)
{
    v.rpak.clear();
    v.rpak_data = a.data;
    for (std::size_t pi = 0; pi < a.data->packages.size(); ++pi)
    {
        const auto &p = a.data->packages[pi];
        if (p.format != package_format::rpak)
            continue;
        for (std::size_t ai = 0; ai < p.assets.size(); ++ai)
            if (view_config_asset(p, p.assets[ai]))
                v.rpak.push_back({pi, ai});
    }
    v.status = v.rpak.empty() ? "No weapon configs in the loaded RPAKs" : "Select a loaded config";
}
std::string rpak_view_config_label(const Snapshot &data, Ref ref)
{
    const auto &p = data.packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    return (asset.name.empty() ? hex64(asset.guid) : asset.name) + "  in  " + path_text(p.path.filename());
}
void select_rpak_view_config(App &a, ViewConfigState &v, Ref ref)
{
    auto data = a.data;
    v.selection = rpak_view_config_label(*data, ref);
    try
    {
        const auto &p = data->packages[ref.package];
        auto root = read_view_config(data->packages, p, p.assets[ref.asset]);
        /* Bases come from the same RPAK source only, read as each is needed. */
        auto fetch = [&v, data, package = ref.package](const std::string &, const std::string &base) {
            auto found = view_config_base(
                v.rpak.size(),
                [&](std::size_t i) { return data->packages[v.rpak[i].package].assets[v.rpak[i].asset].name; },
                package, base, [&](std::size_t i) { return v.rpak[i].package; });
            if (!found)
                throw Error("Missing #base config in the loaded RPAKs: " + base);
            const auto baseRef = v.rpak[*found];
            const auto &bp = data->packages[baseRef.package];
            return read_view_config(data->packages, bp, bp.assets[baseRef.asset]);
        };
        apply_scene_viewmodel_config(a.scene, root, fetch);
        v.status.clear();
    }
    catch (const std::exception &e)
    {
        clear_scene_viewmodel_config(a.scene, e.what());
    }
}
bool view_config_filter(const ViewConfigState &v, const std::string &label)
{
    return !*v.search || lower(label).find(lower(v.search)) != std::string::npos;
}
void view_config_source(App &a)
{
    if (!a.view_config)
        a.view_config = std::make_shared<ViewConfigState>();
    auto &v = *a.view_config;
    const char *sources[] = {"Cached", "RPAK", "Loose"};
    if (ImGui::Combo("Source", &v.source, sources, 3))
    {
        v.selection.clear();
        v.status.clear();
        v.matched_model.clear();
        clear_scene_viewmodel_config(a.scene);
        if (v.source == 1)
            refresh_rpak_view_configs(a, v);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Cached: every weapon config in the loaded packages, read once. RPAK: weapon definitions and "
                          "wrapped configs in the loaded RPAKs, read when selected. Loose: a config file and the "
                          "#base files beside it.");
    if (v.source == 0)
    {
        /* The scan never blocks this thread: a changed package set stops the running scan, it is joined only once it
           has reported done, and a result for a set that is no longer loaded is dropped. */
        if (v.scan.joinable() && v.scan_data.lock() != a.data)
            v.scan.request_stop();
        if (v.scan.joinable() && v.scan_done)
        {
            v.scan.join();
            v.scan = {};
            std::scoped_lock lock(v.mutex);
            if (const auto scanned = v.scan_data.lock(); scanned && scanned == a.data)
            {
                v.catalog = std::move(v.scanned);
                v.catalog_data = scanned;
                v.matched_model.clear();
            }
            v.scanned.reset();
        }
        if (v.catalog_data.lock() != a.data && !v.scan.joinable())
        {
            v.catalog.reset();
            v.scan_done = false;
            v.scan_read = 0;
            v.scan_total = 0;
            v.scan_data = a.data;
            v.scan = std::jthread([&v, data = a.data](std::stop_token stop) {
                auto result = scan_view_configs(*data, stop, v.scan_read, v.scan_total);
                std::scoped_lock lock(v.mutex);
                v.scanned = std::move(result);
                v.scan_done = true;
            });
        }
        if (!v.catalog || v.scan.joinable())
        {
            const std::size_t done = v.scan_read, total = v.scan_total;
            if (total)
                ImGui::TextDisabled("Reading weapon configs: %zu of %zu", done, total);
            else
                ImGui::TextDisabled("Finding weapon configs in the loaded packages");
            ui::progress_bar(total ? float(done) / float(total) : 0.0f);
            if (!v.catalog)
                return;
        }
        if (v.matched_model != view_config_model_name(a))
            match_view_config(a, v);
        if (ImGui::SmallButton("Match model"))
            match_view_config(a, v);
        ImGui::SameLine();
        if (ImGui::SmallButton("Refresh"))
            v.catalog_data.reset();
        if (v.catalog->entries.empty())
        {
            ImGui::TextDisabled("No weapon configs in the loaded packages");
            return;
        }
        if (ImGui::BeginCombo("Config", v.selection.empty() ? "Choose cached config" : v.selection.c_str()))
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##ConfigSearch", "Search configs", v.search, sizeof(v.search));
            auto option = [&](std::size_t i) {
                const auto &label = v.catalog->entries[i].label;
                if (!view_config_filter(v, label))
                    return;
                ImGui::PushID(int(i));
                if (ImGui::Selectable(label.c_str(), v.selection == label))
                {
                    v.preferred = label;
                    select_cached_view_config(a, v, i);
                    v.status.clear();
                }
                ImGui::PopID();
            };
            if (!v.matched.empty())
            {
                ImGui::TextDisabled("Model matches");
                for (auto i : v.matched)
                    option(i);
                ImGui::Spacing();
            }
            for (std::size_t i = 0; i < v.catalog->entries.size(); ++i)
                if (std::find(v.matched.begin(), v.matched.end(), i) == v.matched.end())
                    option(i);
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("%zu configs, %zu read%s", v.catalog->entries.size(), v.catalog->read,
                            v.catalog->failed ? std::format(", {} unreadable", v.catalog->failed).c_str() : "");
    }
    else if (v.source == 1)
    {
        if (v.rpak_data.lock() != a.data)
            refresh_rpak_view_configs(a, v);
        if (ImGui::SmallButton("Refresh"))
            refresh_rpak_view_configs(a, v);
        if (!v.rpak.empty() &&
            ImGui::BeginCombo("Config", v.selection.empty() ? "Choose loaded config" : v.selection.c_str()))
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##ConfigSearch", "Search configs", v.search, sizeof(v.search));
            for (std::size_t i = 0; i < v.rpak.size(); ++i)
            {
                const auto label = rpak_view_config_label(*a.data, v.rpak[i]);
                if (!view_config_filter(v, label))
                    continue;
                ImGui::PushID(int(i));
                if (ImGui::Selectable(label.c_str(), v.selection == label))
                    select_rpak_view_config(a, v, v.rpak[i]);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    else
    {
        if (ImGui::SmallButton("Load config..."))
        {
            std::array<wchar_t, 32768> file{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner = a.window;
            dialog.lpstrFilter = L"Weapon config (*.txt)\0*.txt\0All files\0*.*\0\0";
            dialog.lpstrFile = file.data();
            dialog.nMaxFile = DWORD(file.size());
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&dialog))
            {
                v.loose = file.data();
                v.selection = path_text(v.loose);
                try
                {
                    load_scene_viewmodel_config(a.scene, v.loose);
                }
                catch (const std::exception &e)
                {
                    clear_scene_viewmodel_config(a.scene, e.what());
                }
            }
        }
        if (!v.loose.empty())
        {
            ImGui::SameLine();
            ImGui::TextUnformatted(path_text(v.loose.filename()).c_str());
        }
    }
    if (!v.status.empty())
        ImGui::TextWrapped("%s", v.status.c_str());
}
std::string hands_skin_label(const ModelPreview &model, unsigned skin)
{
    return skin < model.skin_names.size() && !model.skin_names[skin].empty() ? model.skin_names[skin]
           : skin                                                            ? "Skin " + std::to_string(skin)
                                                                             : std::string("Default");
}
/* The view whose hands the user asked to remove. Weak, so a request never outlives or mistakes its view. */
std::weak_ptr<Preview> &hands_removal_request()
{
    static std::weak_ptr<Preview> request;
    return request;
}
/* Removes the hands the same way a finished preview load changes the view: a new Preview replaces a.view on the UI
   thread at a frame point where no reference to the old one is held, so workers and decode jobs that captured the
   old view keep reading an unchanged object. A request for a view that has since been replaced is dropped. */
void apply_hands_removal(App &a)
{
    auto &request = hands_removal_request();
    const auto target = request.lock();
    request.reset();
    if (!target || target != a.view || !a.view->companion)
        return;
    auto view = std::make_shared<Preview>(*a.view);
    view->companion.reset();
    if (a.scene_ready)
        set_scene_companion_model(a.scene, {});
    a.companion_clip.reset();
    a.companion_base.reset();
    a.companion_variants.clear();
    a.view = std::move(view);
    a.animation_uploaded = -1;
}
/* Animated bone matches, as RSX-Alpha counts them: hands bones whose remap into the playing sequence's skeleton is
   valid. The remap is the one bind_animation_model built for the clip that poses the hands in the scene. */
std::size_t hands_animated_bones(const App &a)
{
    if (!a.companion_clip)
        return 0;
    return animation_matched_bones(*a.companion_clip);
}
void view_hands_controls(App &a)
{
    if (!a.view || !a.view->companion)
    {
        ImGui::TextDisabled("No hands for this model");
        return;
    }
    const auto &hands = *a.view->companion;
    if (ImGui::Checkbox("Show hands", &a.show_hands))
    {
        set_scene_companion_model(a.scene, a.show_hands ? a.view->companion : nullptr);
        a.animation_uploaded = -1;
    }
    ImGui::SameLine();
    const bool removing = hands_removal_request().lock() == a.view;
    ImGui::BeginDisabled(removing);
    if (ImGui::SmallButton("Remove hands"))
        /* Only a request here: apply_hands_removal swaps in a new view at the next header frame point. */
        hands_removal_request() = a.view;
    ImGui::EndDisabled();
    if (removing)
        return;
    const unsigned skins = unsigned(std::max<std::size_t>(1, hands.skin_families.size()));
    if (skins > 1)
    {
        const unsigned current = std::min(scene_companion_skin(a.scene), skins - 1);
        ImGui::BeginDisabled(!a.show_hands);
        if (ImGui::BeginCombo("Hands skin", hands_skin_label(hands, current).c_str()))
        {
            for (unsigned skin = 0; skin < skins; ++skin)
            {
                ImGui::PushID(int(skin));
                if (ImGui::Selectable(hands_skin_label(hands, skin).c_str(), skin == current))
                    set_scene_companion_skin(a.scene, skin);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }
    if (ImGui::TreeNode("Additional info: hands"))
    {
        ImGui::TextWrapped("%s", hands.name.c_str());
        ImGui::Text("Bones: %zu", hands.bones.size());
        ImGui::Text("Materials: %zu", hands.materials.size());
        ImGui::Text("Skins: %u", skins);
        ImGui::Text("Animated bone matches: %zu / %zu", hands_animated_bones(a), hands.bones.size());
        if (!a.companion_clip)
            ImGui::TextDisabled("Play a sequence to animate the hands");
        ImGui::TreePop();
    }
}
/* Scene background colour, shared by the View menu and the Sequences tab viewport section. */
void view_background_control(App &a)
{
    auto c = color(a.preferences.scene_background);
    float rgb[]{c.x, c.y, c.z};
    if (ImGui::ColorEdit3("Background", rgb))
    {
        a.preferences.scene_background =
            (unsigned(rgb[0] * 255) << 16) | (unsigned(rgb[1] * 255) << 8) | unsigned(rgb[2] * 255);
        set_scene_background(a.scene, RGB(unsigned(rgb[0] * 255), unsigned(rgb[1] * 255), unsigned(rgb[2] * 255)));
        publish_scene_background(a.preferences.scene_background);
    }
    if (ImGui::SmallButton("Default background"))
    {
        a.preferences.scene_background = Preferences{}.scene_background;
        auto bg = a.preferences.scene_background;
        set_scene_background(a.scene, RGB(bg >> 16, bg >> 8, bg));
        publish_scene_background(bg);
    }
}
/* First-person, ADS, config and hands: the same shared scene-view controls for the View menu and the Sequences tab. */
void view_ads_controls(App &a)
{
    if (!a.scene_ready || !scene_view_status(a.scene).model)
    {
        ImGui::TextDisabled("Select a model to preview its view");
        return;
    }
    try
    {
        scene_viewmodel_view_options(a.scene);
        if (ImGui::TreeNodeEx("Hands", ImGuiTreeNodeFlags_DefaultOpen))
        {
            view_hands_controls(a);
            ImGui::TreePop();
        }
        if (ImGui::TreeNodeEx("Config and attachments", ImGuiTreeNodeFlags_DefaultOpen))
        {
            view_config_source(a);
            scene_viewmodel_config_details(a.scene);
            ImGui::TreePop();
        }
    }
    catch (const std::exception &e)
    {
        a.error = e.what();
    }
}
}
void sequences_view_section(App &a)
{
    ImGui::PushID("sequences-view");
    view_ads_controls(a);
    if (a.scene_ready)
    {
        if (scene_view_status(a.scene).model && ImGui::TreeNode("Attachment points"))
        {
            scene_attachment_controls(a.scene);
            ImGui::TreePop();
        }
        if (ImGui::TreeNode("Viewport"))
        {
            auto state = scene_view_status(a.scene);
            bool roam = state.camera == SceneCameraMode::free_roam;
            if (ImGui::Checkbox("Free roam", &roam))
                set_scene_camera(a.scene, roam ? SceneCameraMode::free_roam : SceneCameraMode::orbit);
            free_roam_binding_control(a);
            if (ImGui::SmallButton("Reset camera"))
                reset_scene_camera(a.scene);
            scene_camera_controls(a.scene);
            view_background_control(a);
            if (ImGui::TreeNode("Lighting"))
            {
                scene_lighting_controls(a.scene);
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
    }
    ImGui::PopID();
}
/* Preview header: module dropdown, View, Shading, Model and Animation menus, icon toggles, pending
   changes chip and the one primary Export action with its options chevron. */
void research_header(App &a)
{
    apply_hands_removal(a); // frame point: nothing holds the current view yet
    const auto &m = ui::met();
    ui::Module next = ui::Module::ReSearch;
    const float width = ImGui::GetContentRegionAvail().x;
    const bool pending = a.view->document && a.view->document->change_count();
    const bool compact = width < (pending ? 950 : 755) * m.scale;
    const bool narrow = width < 600 * m.scale;
    auto shading = [&] {
        const auto mode = scene_model_shading(a.scene);
        auto toggle = [&](SceneShading target, ui::Icon icon, const char *label) {
            if (ui::icon_button(label, icon, label, mode == target))
            {
                try
                {
                    set_scene_model_shading(a.scene, target);
                }
                catch (const std::exception &e)
                {
                    a.error = e.what();
                }
            }
        };
        toggle(SceneShading::Wire, ui::Icon::Cube, "Wireframe");
        toggle(SceneShading::Solid, ui::Icon::Sphere, "Solid");
        toggle(SceneShading::Textured, ui::Icon::Texture, "Textured");
    };
    ui::area_header_begin("retriever-header", ui::Module::ReSearch, &next);
    if (ui::header_menu_begin("View"))
    {
        if (a.scene_ready)
        {
            auto state = scene_view_status(a.scene);
            bool roam = state.camera == SceneCameraMode::free_roam;
            if (ImGui::Checkbox("Free roam", &roam))
                set_scene_camera(a.scene, roam ? SceneCameraMode::free_roam : SceneCameraMode::orbit);
            free_roam_binding_control(a);
            if (ImGui::MenuItem("Reset camera"))
                reset_scene_camera(a.scene);
            scene_camera_controls(a.scene);
            if (state.model)
            {
                ImGui::Separator();
                if (ImGui::CollapsingHeader("View and ADS##AlphaPreview"))
                    view_ads_controls(a);
            }
            ImGui::Separator();
            view_background_control(a);
            ImGui::Separator();
        }
        if (a.scene_ready && scene_view_status(a.scene).model && ImGui::BeginMenu("Model"))
        {
            // A menu is as wide as its content; the rows below fill the width they are given.
            ImGui::Dummy({ImGui::GetFontSize() * 18, 0});
            model_properties(a);
            ImGui::EndMenu();
        }
        if (narrow && a.scene_ready)
        {
            if (ImGui::BeginMenu("Shading"))
            {
                scene_lighting_controls(a.scene);
                ImGui::EndMenu();
            }
            if (!scene_view_status(a.scene).model && ImGui::BeginMenu("Effect"))
            {
                scene_effect_controls(a.scene);
                ImGui::EndMenu();
            }
        }
        if (compact || pending || width < 970 * m.scale)
        {
            if (compact && a.scene_ready && scene_view_status(a.scene).model)
                shading();
            PreviewFrameRate::DrawSettings();
        }
        if (ImGui::MenuItem("Save preview PNG...", nullptr, false, a.scene_ready))
            snapshot(a);
        if (ImGui::MenuItem("Open preview settings...", nullptr, false, !a.busy))
            preview_descriptor_dialog(a, false);
        if (ImGui::MenuItem("Save preview settings...", nullptr, false, bool(a.view->model) && !a.busy))
            preview_descriptor_dialog(a, true);
        if (ImGui::MenuItem("Animation preview builder..."))
            a.builder.open = true;
        if (ImGui::MenuItem("Blender panel", nullptr, false, a.view && a.view->model))
            open_blender_panel(a);
        ui::header_menu_end();
    }
    if (a.scene_ready && !narrow)
    {
        auto state = scene_view_status(a.scene);
        ImGui::SetNextWindowSizeConstraints({300, 0}, {600, ImGui::GetMainViewport()->WorkSize.y * .8f});
        if (ui::header_menu_begin("Shading"))
        {
            scene_lighting_controls(a.scene);
            ui::header_menu_end();
        }
        if (!state.model)
            ImGui::SetNextWindowSizeConstraints({300, 0}, {640, ImGui::GetMainViewport()->WorkSize.y * .8f});
        if (!state.model && ui::header_menu_begin("Effect"))
        {
            scene_effect_controls(a.scene);
            ui::header_menu_end();
        }
        ui::header_gap();
        if (state.model && !compact)
        {
            shading();
            ui::header_gap();
        }
        if (state.model && !compact)
        {
            if (ui::icon_toggle("bones", ui::Icon::Link, &a.show_bones, "Bones"))
                set_scene_model_bones(a.scene, a.show_bones);
            bool collision = a.collision_view;
            ImGui::BeginDisabled(a.busy);
            if (ui::icon_toggle("collision", ui::Icon::Cube, &collision, "Collision geometry"))
                try
                {
                    collision_toggle(a, collision);
                }
                catch (const std::exception &e)
                {
                    a.error = e.what();
                }
            ImGui::EndDisabled();
        }
        if (!compact && ui::icon_button("reset-cam", ui::Icon::Maximize, "Frame"))
            reset_scene_camera(a.scene);
        if (state.model && a.blender.layout() == BlenderLayout::dock)
        {
            ui::header_gap();
            const bool on = a.blender.dock_open();
            if (ui::chip(on ? "Send to Blender on" : "Send to Blender", on ? ui::Tone::Accent : ui::Tone::Neutral, true,
                         "Show or hide the Blender dock"))
                a.blender.set_dock_open(!on);
        }
    }
    if (pending)
    {
        ui::header_gap();
        char label[48];
        std::snprintf(label, sizeof(label), "%zu pending changes", a.view->document->change_count());
        if (narrow)
            std::snprintf(label, sizeof(label), "%zu", a.view->document->change_count());
        const bool pendingHit = ui::chip(label, a.view->document->has_invalid_drafts() ? ui::Tone::Err : ui::Tone::Warn,
                                         true, "Save, overwrite or review the patch drafts");
        RSR_TUT_CONTROL("research.pending");
        if (pendingHit)
            ImGui::OpenPopup("pending-changes");
    }
    if (ImGui::BeginPopup("pending-changes"))
    {
        if (a.view->document && a.view->document->has_invalid_drafts())
            ImGui::TextColored(color(0xf18f9a), "Invalid draft: correct the value before saving.");
        patch_save_button(a, "header");
        ImGui::SameLine();
        ImGui::BeginDisabled(a.busy || !patch_save_state(a).changes);
        if (ui::secondary_button("Overwrite original"))
            save(a, true);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Reset single drafts in Asset info.");
        ImGui::EndPopup();
    }
    if (a.scene_ready && ImGui::GetContentRegionAvail().x > (a.selected.size() > 1 ? 300 : 218) * m.scale)
    {
        char fps[32];
        const auto &options = PreviewFrameRate::Settings();
        if (options.Limited(bool(a.view->model)))
            std::snprintf(fps, sizeof(fps), "%d FPS###frame-rate", options.FPS());
        else
            std::snprintf(fps, sizeof(fps), "%.0f FPS###frame-rate", ImGui::GetIO().Framerate);
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - (a.selected.size() > 1 ? 300 : 218) * m.scale);
        if (ui::header_menu_begin(fps))
        {
            PreviewFrameRate::DrawSettings();
            ui::header_menu_end();
        }
    }
    if (ui::icon_button("export-options", ui::Icon::ChevronDown, "Export options"))
        ImGui::OpenPopup("Export options");
    if (ImGui::BeginPopup("Export options"))
    {
        export_scope_controls(a);
        RSR_TUT_TARGET_WINDOW("research.export_options");
        ImGui::Checkbox("Export raw diagnostic data", &a.raw);
        RSR_TUT_BOOL("research.export_raw", &a.raw);
        hint("Preserve raw asset data for inspection instead of normal converted exports.");
        ImGui::TextDisabled("Formats live in Preferences, Export.");
        ImGui::EndPopup();
    }
    ui::HeaderTail tail;
    char primary[32];
    if (a.selected.size() > 1)
        std::snprintf(primary, sizeof(primary), "Export %zu", a.selected.size());
    else
        std::snprintf(primary, sizeof(primary), "Export");
    tail.primary_label = primary;
    tail.primary_icon = ui::Icon::Download;
    tail.primary_enabled = !a.busy && !a.selected.empty();
    // The shortcut comes from the live keymap, so a rebound key is shown correctly.
    const auto primaryTip = rsr::keys::hint("Export the selected assets", "research.export") +
                            ". Double-click an asset to export it.";
    tail.primary_tooltip = primaryTip.c_str();
    if (ui::area_header_end(tail) & ui::HeaderPrimaryClicked)
        export_selection(a);
    if (next != ui::Module::ReSearch)
        open_module(next);
}
/* Timeline under the preview: play, restart, loop, time and speed for sequences and effects. */
// Every sequence of the previewed model, rebuilt only when the preview or its sequence lists change.
const std::vector<SequenceItem> &sequences(App &a)
{
    static const std::vector<SequenceItem> none;
    if (!a.view || !a.view->model || !a.data)
        return none;
    const auto &v = *a.view;
    const std::size_t count =
        v.animations.size() + v.loose_animations.size() + (v.studio_source ? v.studio_animations.size() : 0);
    if (a.sequence_items && a.sequence_view == a.view.get() && a.sequence_data == a.data.get() &&
        a.sequence_count == count)
        return *a.sequence_items;
    auto items = std::make_shared<std::vector<SequenceItem>>();
    items->reserve(count);
    auto data = a.data;
    auto view = a.view;
    /* Derived sequences: aseq assets another sequence of this model depends on (its RPAK dependency list, e.g. the
       layers it drives). They are walked transitively from the model's and rigs' own sequences, listed after them
       when the model does not declare them, and keyed "derived:" so the list tags them. */
    std::set<std::pair<std::size_t, std::size_t>> listed, derived;
    std::vector<Ref> rpak = v.animations;
    for (const auto &ref : rpak)
        listed.emplace(ref.package, ref.asset);
    for (std::size_t i = 0; i < rpak.size(); ++i)
    {
        const auto parent = rpak[i];
        for (auto guid : data->packages[parent.package].assets[parent.asset].dependencies)
        {
            const auto found = data->guids.find(guid);
            if (found == data->guids.end() ||
                data->packages[found->second.package].assets[found->second.asset].type != "aseq")
                continue;
            const auto id = std::pair{found->second.package, found->second.asset};
            if (id == std::pair{parent.package, parent.asset})
                continue;
            derived.insert(id);
            if (listed.insert(id).second)
                rpak.push_back(found->second);
        }
    }
    for (const auto &ref : rpak)
        items->push_back({(derived.contains({ref.package, ref.asset}) ? "derived:" : "rpak:") +
                              std::to_string(ref.package) + ":" + std::to_string(ref.asset),
                          data->packages[ref.package].assets[ref.asset].name,
                          {},
                          false,
                          ref,
                          [data, view, ref](bool blends) {
                              return load_variants(*data, ref, *view, blends);
                          }});
    for (const auto &entry : v.loose_animations)
    {
        auto path = entry.path;
        items->push_back(
            {"loose:" + path_text(path), entry.info.name, entry.blocker, entry.info.delta, {}, [view, path](bool) {
                 return load_loose_variants(*view, path);
             }});
    }
    if (v.studio_source)
        for (const auto &entry : v.studio_animations)
        {
            auto source = v.studio_source;
            auto model = v.model;
            auto index = entry.index;
            items->push_back({"studio:" + std::to_string(index),
                              entry.info.name,
                              entry.blocker,
                              entry.info.delta,
                              {},
                              [source, model, index](bool blends) {
                                  return load_studio_variants(*source, *model, index, blends);
                              }});
        }
    auto entries = std::make_shared<std::vector<BlenderAnimationEntry>>();
    entries->reserve(items->size());
    for (const auto &item : *items)
    {
        auto load = item.variants;
        entries->push_back({item.key, item.name, item.blocker, item.delta, [load] {
                                auto clips = load(false);
                                return clips.empty() ? std::shared_ptr<const AnimationClip>{} : clips.front();
                            }});
    }
    a.sequence_items = std::move(items);
    a.blender_entries = std::move(entries);
    a.sequence_view = a.view.get();
    a.sequence_data = a.data.get();
    a.sequence_count = count;
    return *a.sequence_items;
}
bool sequence_playing(const App &a, const SequenceItem &item, const std::string &playing)
{
    if (!a.animation)
        return false;
    if (item.ref)
        return a.playing_sequence && a.playing_sequence->package == item.ref->package &&
               a.playing_sequence->asset == item.ref->asset;
    return !a.playing_sequence && playing == item.name;
}
// The Blender panel follows the previewed model, its view state and its sequences every frame.
void sync_blender(App &a)
{
    BlenderPanelContext c;
    if (a.view && a.view->model)
    {
        const auto &items = sequences(a);
        c.model = a.view->model;
        c.name = path_text(path_utf8(a.view->model->name).filename());
        c.animations = a.blender_entries;
        c.animation = a.animation;
        c.base_animation = a.base_animation;
        if (a.animation)
        {
            const auto playing = animation_info(*a.animation).name;
            for (const auto &item : items)
                if (sequence_playing(a, item, playing))
                {
                    c.animation_key = item.key;
                    break;
                }
        }
        if (a.scene_ready)
        {
            const auto state = scene_view_status(a.scene);
            c.lod = state.model_lod;
            c.skin = state.model_skin;
        }
        c.bodies = a.model_bodies;
        c.viewmodel = a.view->companion != nullptr;
    }
    const bool ready = bool(c.model) && !a.busy;
    a.blender.set_context(std::move(c));
    // GUI capture only: choose a layout without saving it and check the first 2 sequences.
    if (ready && !a.blender_capture_done)
    {
        const wchar_t *actions[]{L"blender-d", L"blender-a", L"blender-b"};
        for (int i = 0; i < 3; ++i)
            if (capture_action(a, actions[i]))
            {
                a.blender_capture_done = true;
                a.blender.set_layout(BlenderLayout(i), false);
                a.blender.show();
                int n = 0;
                if (a.blender_entries)
                    for (const auto &e : *a.blender_entries)
                        if (e.blocker.empty() && n < 2)
                        {
                            a.blender.set_checked(e.key, true);
                            ++n;
                        }
            }
    }
}
bool blender_dock_visible(const App &a)
{
    return a.scene_ready && a.view && a.view->model && a.blender.layout() == BlenderLayout::dock &&
           a.blender.dock_open();
}
// The dock under the preview: persisted, resizable height; never taller than what leaves the canvas its overlay
// controls.
PaneSpan blender_dock_span(float avail, float timeline)
{
    const auto &m = ui::met();
    PaneSpan s;
    // Smallest dock that still shows a column heading and its first controls; columns scroll inside.
    s.least = m.strip_h + 2 * m.space_m + ImGui::GetFontSize() + 3 * ImGui::GetFrameHeightWithSpacing();
    s.most = std::max(s.least, avail - timeline - 3 * m.icon_button - ui::pane_splitter_size() -
                                   2 * ImGui::GetStyle().ItemSpacing.y);
    s.extent = ui::pane_extent(
        "retriever-blender-dock",
        (avail - timeline - ui::pane_splitter_size() - 2 * ImGui::GetStyle().ItemSpacing.y) * .5f, s.least, s.most);
    return s;
}
void play_sequence(App &a, const SequenceItem &item)
{
    if (a.busy || !item.blocker.empty())
        return;
    auto load = item.variants;
    auto ref = item.ref;
    work(a, "animation " + item.name, [load, ref](Result &r) {
        r.kind = Result::animation;
        r.sequence = ref;
        r.variants = load(true);
        if (r.variants.empty())
            throw Error("Animation is unavailable");
        r.clip = r.variants.front();
    });
}
void blender_dock(App &a, float height)
{
    if (ImGui::BeginChild("##blender-dock", {0, height}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        a.blender.draw_dock();
    ImGui::EndChild();
    // A sequence name clicked in the dock plays here.
    if (auto key = a.blender.take_preview(); key && !a.busy)
        for (const auto &item : sequences(a))
            if (item.key == *key && item.blocker.empty())
            {
                play_sequence(a, item);
                break;
            }
}
void bind_pose(App &a)
{
    a.animation.reset();
    set_scene_viewmodel_animation_clip(a.scene, {});
    a.animation_playing = false;
    a.animation_uploaded = -1;
    set_scene_model_pose(a.scene, {});
}
void show_info_tab(App &a, int tab)
{
    a.info_open = true;
    a.info_tab = tab;
    ImGui::SetWindowFocus("Asset info");
}
/* Transport under the preview. Models: 2 rows (controls, name and speed; seek bar and readouts). Effects: 1 row. */
bool research_transport_visible(App &a)
{
    if (!a.scene_ready)
        return false;
    const auto state = scene_view_status(a.scene);
    if (!state.model)
        return true;
    return bool(a.animation) || (a.view && a.view->model && !sequences(a).empty());
}
float research_transport_row()
{
    const auto &m = ui::met();
    return std::max({m.icon_button, m.button_h, ImGui::GetFrameHeight()});
}
float research_timeline_height(App &a)
{
    const float gap = ImGui::GetStyle().ItemSpacing.y;
    const float rows = scene_view_status(a.scene).model ? 2.f : 1.f;
    // The gap after the canvas, every row and the gaps between rows.
    return gap + rows * research_transport_row() + (rows - 1) * gap;
}
bool research_timeline_visible(App &a)
{
    return research_transport_visible(a);
}
// Bytes of the longest prefix of `text` no wider than `width` in the current font, ending on a UTF-8 code point
// boundary. Prefix width only grows with length, so a binary search replaces a per-byte scan.
std::size_t fit_prefix(std::string_view text, float width)
{
    const char *begin = text.data();
    std::size_t lo = 0, hi = text.size();
    while (lo < hi)
    {
        const std::size_t mid = (lo + hi + 1) / 2;
        if (ImGui::CalcTextSize(begin, begin + mid).x <= width)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo && lo < text.size() && (static_cast<unsigned char>(text[lo]) & 0xC0) == 0x80)
        --lo;
    return lo;
}
// Text cut to `width` with a trailing "..." (full text in the caller's tooltip).
std::string fit_text(const std::string &text, float width)
{
    if (ImGui::CalcTextSize(text.c_str(), text.c_str() + text.size()).x <= width)
        return text;
    const std::size_t n = fit_prefix(text, width - ImGui::CalcTextSize("...").x);
    return n ? text.substr(0, n) + "..." : std::string();
}
// A marker on the seek bar (a sequence event): its time, hover text and whether playback just crossed it.
struct SeekMark
{
    float time = 0;
    std::string tip;
    bool lit = false;
};
// Thin seek bar; keyboard and Ctrl-click numeric editing stay on the slider. Marks draw as ticks with tooltips.
bool seek_bar(const char *id, float *time, float duration, float width, const std::vector<SeekMark> &marks);
// The shared declaration (imgui_gui_shared.hpp): a seek bar without event marks.
bool seek_bar(const char *id, float *time, float duration, float width)
{
    return seek_bar(id, time, duration, width, std::vector<SeekMark>{});
}
bool seek_bar(const char *id, float *time, float duration, float width, const std::vector<SeekMark> &marks)
{
    const auto &m = ui::met();
    const float limit = std::max(.001f, duration);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, (research_transport_row() - ImGui::GetFontSize()) * .5f});
    for (auto c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab,
                   ImGuiCol_SliderGrabActive})
        ImGui::PushStyleColor(c, IM_COL32(0, 0, 0, 0));
    ImGui::SetNextItemWidth(std::max(1.f, width));
    const bool changed = ImGui::SliderFloat(id, time, 0, limit, "", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar();
    if (!ImGui::TempInputIsActive(ImGui::GetItemID()))
    {
        auto *draw = ImGui::GetWindowDrawList();
        const auto start = ImGui::GetItemRectMin();
        const auto bar = ImGui::GetItemRectSize();
        const float y = start.y + bar.y * .5f;
        const float x = start.x + bar.x * std::clamp(*time / limit, 0.f, 1.f);
        draw->AddLine({start.x, y}, {start.x + bar.x, y}, ui::tok().raised, 6 * m.scale);
        draw->AddLine({start.x, y}, {x, y}, ui::tok().accent, 6 * m.scale);
        const float reach = 6 * m.scale, mouse = ImGui::GetIO().MousePos.x;
        std::string tip;
        for (const auto &mark : marks)
        {
            const float at = start.x + bar.x * std::clamp(mark.time / limit, 0.f, 1.f);
            draw->AddLine({at, y - reach}, {at, y + reach}, mark.lit ? ui::tok().text : ui::tok().dim, 2 * m.scale);
            if (ImGui::IsItemHovered() && !ImGui::IsItemActive() && std::abs(mouse - at) <= reach)
                tip += (tip.empty() ? "" : "\n") + mark.tip;
        }
        if (!tip.empty())
            ImGui::SetTooltip("%s", tip.c_str());
        draw->AddCircleFilled({x, y}, 6 * m.scale,
                              ImGui::IsItemActive() || ImGui::IsItemHovered() ? ui::tok().text : ui::tok().accent);
    }
    return changed;
}
void research_timeline(App &a)
{
    const auto &m = ui::met();
    auto state = scene_view_status(a.scene);
    if (!state.model)
    {
        const bool playing = state.playing;
        if (ui::icon_button("play", playing ? ui::Icon::Pause : ui::Icon::Play, "Play or pause (Space)", playing))
            set_scene_playing(a.scene, !playing);
        ImGui::SameLine(0, m.space_xs);
        if (ui::icon_button("restart", ui::Icon::Refresh, "Restart"))
            restart_scene_view(a.scene);
        ImGui::SameLine(0, m.space_xs);
        bool loop = state.loop;
        if (ui::icon_toggle("loop", ui::Icon::Sequence, &loop, "Loop"))
            set_scene_loop(a.scene, loop);
        ImGui::SameLine(0, m.space_s);
        float time = float(state.time);
        char readout[80];
        std::snprintf(readout, sizeof(readout), "%.2f s of %.2f s", time, float(state.window));
        const float readoutWidth = ImGui::CalcTextSize(readout).x + m.space_m;
        const bool showTime = ImGui::GetContentRegionAvail().x > 2 * readoutWidth;
        if (seek_bar("##preview-time", &time, float(state.window),
                     ImGui::GetContentRegionAvail().x - (showTime ? readoutWidth : 0)))
            seek_scene_view(a.scene, time);
        if (showTime)
        {
            ImGui::SameLine(0, m.space_s);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", readout);
        }
        return;
    }
    const bool has = bool(a.animation);
    const AnimationInfo *clip = has ? &clock_info(a) : nullptr;
    // Row 1: play, restart, loop, bind pose, the playing sequence and the speed.
    const float rowStart = ImGui::GetCursorPosX(), rowWidth = ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(!has);
    if (ui::icon_button("play", a.animation_playing ? ui::Icon::Pause : ui::Icon::Play, "Play or pause (Space)",
                        a.animation_playing))
        a.animation_playing = !a.animation_playing;
    ImGui::SameLine(0, m.space_xs);
    // Stop: pause and return to frame 0 (RSX-Alpha's Stop); disabled when already stopped at the start.
    ImGui::BeginDisabled(has && !a.animation_playing && a.animation_time == 0);
    if (ui::icon_button("stop", ui::Icon::Stop, "Stop and return to frame 0"))
    {
        a.animation_playing = false;
        a.animation_time = 0;
        a.animation_uploaded = -1;
        a.restore_frame = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("restart", ui::Icon::Refresh, "Restart"))
    {
        a.animation_time = 0;
        a.animation_uploaded = -1;
    }
    ImGui::SameLine(0, m.space_xs);
    ui::icon_toggle("loop", ui::Icon::Sequence, &a.animation_loop, "Loop");
    ImGui::SameLine(0, m.space_s);
    // Applied after the readouts: they use the clip that bind_pose would release mid-frame.
    const bool bindPose = ui::secondary_button("Bind pose", ui::Icon::None, {0, 0}, has && !a.busy);
    hint("Stop the sequence and show the model's bind pose.");
    ImGui::EndDisabled();
    const char *speedLabel = "Speed";
    const float speedSlider = ImGui::CalcTextSize("3.0x").x * 3 + 2 * ImGui::GetStyle().FramePadding.x;
    const float speedWidth = ImGui::CalcTextSize(speedLabel).x + m.space_s + speedSlider;
    ImGui::SameLine(0, m.space_m);
    const float nameLeft = ImGui::GetCursorPosX(), nameWidth = rowStart + rowWidth - speedWidth - m.space_m - nameLeft;
    if (nameWidth > 0)
    {
        ImGui::AlignTextToFramePadding();
        if (has)
        {
            const auto &info = *clip;
            std::string name = info.name;
            if (auto slash = name.find_last_of("/\\"); slash != std::string::npos)
                name = name.substr(slash + 1);
            ui::push_font_semibold();
            const std::string shown = fit_text(name, nameWidth);
            ImGui::TextUnformatted(shown.c_str());
            const float used = ImGui::GetItemRectSize().x;
            ui::pop_font();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", info.name.c_str());
            if (!info.activity.empty() && nameWidth - used > m.space_s + ImGui::CalcTextSize("...").x)
            {
                ImGui::SameLine(0, m.space_s);
                const std::string act = fit_text(info.activity, nameWidth - used - m.space_s);
                ImGui::TextDisabled("%s", act.c_str());
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("Activity %s", info.activity.c_str());
            }
        }
        else
        {
            const char *text = "Bind pose";
            ImGui::TextDisabled("%s", text);
            const float used = ImGui::GetItemRectSize().x;
            const char *pick = "Pick a sequence";
            ui::push_font_semibold();
            const float link = ImGui::CalcTextSize(pick).x;
            ui::pop_font();
            if (nameWidth - used > link + m.space_m)
            {
                ImGui::SameLine(0, m.space_m);
                if (ui::link_button(pick))
                    show_info_tab(a, info_tab_sequences);
            }
        }
    }
    // The speed block sits right-aligned on row 1, or wraps to its own line when the buttons leave no room for it.
    if (nameLeft + speedWidth <= rowStart + rowWidth)
        ImGui::SameLine(rowStart + rowWidth - speedWidth);
    else
    {
        ImGui::NewLine();
        ImGui::SetCursorPosX(std::max(rowStart, rowStart + rowWidth - speedWidth));
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", speedLabel);
    ImGui::SameLine(0, m.space_s);
    ImGui::SetNextItemWidth(speedSlider);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::tok().raised);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::tok().hover);
    ImGui::SliderFloat("##speed", &a.animation_speed, .1f, 3, "%.1fx");
    RSR_TUT_FLOAT("research.speed", &a.animation_speed);
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Playback speed");
    // Row 2: seek bar, time, frame and frame rate; readouts drop from the right when the row is too narrow for them.
    ImGui::SetCursorPosX(rowStart);
    float time = has ? float(a.animation_time) : 0.f;
    const float duration = has ? float(clip->duration) : 0.f;
    char clock[64], frame[64], rate[32];
    std::snprintf(clock, sizeof clock, "%.2f s of %.2f s", time, duration);
    if (has)
    {
        const auto &info = *clip;
        const unsigned last = info.frames ? info.frames - 1 : 0;
        std::snprintf(frame, sizeof frame, "Frame %u of %u",
                      std::min(last, unsigned(std::floor(double(time) * info.fps + 1e-4))), last);
        std::snprintf(rate, sizeof rate, "%.4g fps", info.fps);
    }
    else
    {
        frame[0] = 0;
        rate[0] = 0;
    }
    const char *readouts[]{clock, frame, rate};
    float widths[3];
    int shown = 0;
    const float avail = ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < 3; ++i)
        widths[i] = *readouts[i] ? ImGui::CalcTextSize(readouts[i]).x + m.space_l : 0;
    // The seek bar keeps at least the clock readout's width.
    float used = 0;
    for (int i = 0; i < 3; ++i)
    {
        if (!*readouts[i])
            break;
        if (avail - (used + widths[i]) < widths[0])
            break;
        used += widths[i];
        shown = i + 1;
    }
    // Sequence events as seek bar marks at their cycle of the clock clip.
    std::vector<SeekMark> marks;
    if (has)
    {
        const auto &events = animation_event_list(a);
        const double last = clip->frames ? double(clip->frames - 1) : 0.0;
        for (std::size_t i = 0; i < events.size(); ++i)
        {
            const auto &event = events[i];
            const double cycle = std::clamp(double(event.cycle), 0.0, 1.0);
            std::string tip = "Frame " + std::to_string(std::lround(cycle * last)) + "   " +
                              (event.name.empty() ? std::to_string(event.event) : event.name);
            if (!event.options.empty())
                tip += "   " + event.options;
            marks.push_back({float(cycle * clip->duration), std::move(tip), animation_event_lit(a, i)});
        }
    }
    ImGui::BeginDisabled(!has);
    const bool seek = seek_bar("##preview-time", &time, duration, avail - used, marks);
    RSR_TUT_TARGET("research.seek");
    if (seek && has)
    {
        a.animation_time = time;
        a.restore_frame = true;
    }
    ImGui::EndDisabled();
    for (int i = 0; i < shown; ++i)
    {
        ImGui::SameLine(0, m.space_l);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", readouts[i]);
    }
    if (bindPose)
        bind_pose(a);
}
/* Empty state: the Home launcher with a drop zone. */
void research_home(App &a)
{
    static const char *const buttons[]{"Open packages", "Open map", "Port assets"};
    const bool loaded = !a.data->packages.empty();
    const int clicked =
        loaded ? ui::empty_state("retriever-pick", ui::Icon::ReSearch, "Pick an asset",
                                 "Select an asset to preview it", buttons, 1, nullptr)
               : ui::empty_state("retriever-home", ui::Icon::ReSearch, "What do you want to do?",
                                 "Open a package to begin", buttons, 3, "Drop packages anywhere in this window");
    if (clicked == 0 && !a.busy)
        load(a, pick_files(a.window));
    else if (clicked == 1)
        open_module(ui::Module::ReBuild);
    else if (clicked == 2)
        open_module(ui::Module::RePort);
}
void navigate_asset(App &a, Ref ref)
{
    std::size_t index = ref.asset;
    for (std::size_t p = 0; p < ref.package; ++p)
        index += a.data->packages[p].assets.size();
    a.search.clear();
    a.type_filter.clear();
    a.hidden_types.clear();
    a.package_filter.clear();
    filter(a);
    a.selected = {index};
    a.selection_anchor = index;
    a.scroll_to_asset = index;
    select(a, index);
}
void asset_field(const char *label, const std::string &value)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextDisabled("%s", label);
    ImGui::TableSetColumnIndex(1);
    ImGui::PushID(label);
    ImGui::TextWrapped("%s", value.c_str());
    if (ImGui::IsItemClicked())
        ImGui::OpenPopup("Copy field");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s\nClick to select or copy", value.c_str());
    if (ImGui::BeginPopup("Copy field"))
    {
        auto text = value;
        ImGui::SetNextItemWidth(std::min(ImGui::GetMainViewport()->WorkSize.x * .6f,
                                         ImGui::CalcTextSize(text.c_str()).x + ui::met().space_l));
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##value", &text, ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::Button("Copy"))
        {
            ImGui::SetClipboardText(value.c_str());
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}
void relationship_table(App &a, const Asset &source, const std::vector<std::uint64_t> *dependencies,
                        const std::vector<Ref> *dependants)
{
    const auto count = dependencies ? dependencies->size() + source.dependency_names.size()
                       : dependants ? dependants->size()
                                    : 0;
    std::optional<Ref> navigate;
    if (!count)
    {
        ImGui::TextDisabled("None declared in loaded packages");
        return;
    }
    const char *pane = dependencies ? "retriever-dependencies" : "retriever-used-by";
    const float fullHeight = ImGui::GetTextLineHeightWithSpacing() * float(count + 1) + 16,
                leastHeight = std::min(fullHeight, ImGui::GetTextLineHeightWithSpacing() * 4 + 16);
    const float height =
        ui::pane_extent(pane, std::min(fullHeight, std::max(leastHeight, visible_height())), leastHeight, fullHeight);
    if (ImGui::BeginTable("relationships", 3,
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_ScrollY,
                          {0, height}))
    {
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 68);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Pak",
                                ImGuiTableColumnFlags_WidthFixed |
                                    (ImGui::GetWindowWidth() < 360 ? ImGuiTableColumnFlags_DefaultHide : 0),
                                96);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        auto row = [&](std::uint64_t guid, std::optional<Ref> target, std::string name) {
            ImGui::PushID(hex64(guid).c_str());
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (target)
            {
                const auto &p = a.data->packages[target->package];
                const auto &asset = p.assets[target->asset];
                ImGui::TextColored(appearance_asset_color(asset.type, is_vpk_package(p)), "%s v%u", asset.type.c_str(),
                                   asset.version);
                ImGui::TableSetColumnIndex(1);
                name = asset.name.empty() ? "(unnamed asset)" : asset.name;
                if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
                    navigate = target;
                hint((name + "\nGUID: " + hex64(guid) + "\n" + path_text(p.path)).c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextWrapped("%s", path_text(p.path.filename()).c_str());
            }
            else
            {
                if (name.empty() && a.view && a.view->model)
                    for (const auto &material : a.view->model->materials)
                        if (material.guid == guid)
                        {
                            name = material.name;
                            break;
                        }
                ImGui::TextDisabled("—");
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(name.empty() ? ("Not loaded: " + hex64(guid)).c_str() : name.c_str());
                hint(("GUID: " + hex64(guid) + "\nDependency is absent from the currently loaded packages.").c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextDisabled("Not loaded");
            }
            ImGui::PopID();
        };
        if (dependencies)
        {
            for (auto guid : *dependencies)
            {
                auto found = a.data->guids.find(guid);
                row(guid, found == a.data->guids.end() ? std::optional<Ref>{} : found->second, {});
            }
            for (const auto &name : source.dependency_names)
            {
                ImGui::PushID(name.c_str());
                auto found = a.data->names.find(relationship_name(name));
                row(found == a.data->names.end()
                        ? 0
                        : a.data->packages[found->second.package].assets[found->second.asset].guid,
                    found == a.data->names.end() ? std::optional<Ref>{} : found->second, name);
                ImGui::PopID();
            }
        }
        else if (dependants)
            for (auto ref : *dependants)
                row(a.data->packages[ref.package].assets[ref.asset].guid, ref, {});
        ImGui::EndTable();
        if (fullHeight > leastHeight)
            ui::pane_splitter(pane, height, leastHeight, fullHeight, true);
    }
    if (navigate && !a.busy)
        navigate_asset(a, *navigate);
}
void effect_hierarchy(const EfctDefinition &definition)
{
    constexpr const char *names[]{"Initializers", "Update operators", "Renderers", "Emitters", "Forces", "Constraints"};
    for (std::size_t i = 0; i < definition.elements.size(); ++i)
    {
        const auto &element = definition.elements[i];
        ImGui::PushID(int(i));
        if (ImGui::TreeNodeEx(("[" + std::to_string(i) + "] " + element.name).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped("Material: %s", element.material.c_str());
            ImGui::Text("Maximum particles: %llu", static_cast<unsigned long long>(element.maximum_particles));
            for (std::size_t group = 0; group < element.groups.size(); ++group)
            {
                const auto &operators = element.groups[group];
                if (ImGui::TreeNode(
                        (std::string(names[group]) + " (" + std::to_string(operators.size()) + ")").c_str()))
                {
                    for (const auto &op : operators)
                    {
                        ImGui::BulletText("%s", op.name.c_str());
                        hint(("Dictionary " + std::to_string(op.dictionary_index) + ", payload " +
                              std::to_string(op.payload_bytes) + " bytes, record " + std::to_string(op.total_bytes) +
                              " bytes")
                                 .c_str());
                    }
                    ImGui::TreePop();
                }
            }
            if (ImGui::TreeNode(("Child links (" + std::to_string(element.children.size()) + ")").c_str()))
            {
                for (const auto &child : element.children)
                    ImGui::BulletText("Element %u at %.3f s", child.index, child.time);
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}
void pack_selection(App &a)
{
    std::vector<std::string> paths;
    for (auto index : a.selected)
    {
        if (index >= a.data->rows.size())
            continue;
        auto path = path_text(a.data->packages[a.data->rows[index].package].path, false);
        if (std::find(paths.begin(), paths.end(), path) == paths.end())
            paths.push_back(std::move(path));
    }
    if (paths.empty())
        return;
    open_module(ui::Module::RePackage);
    universal_drop_files(paths);
    ui::notify(ui::NotifyKind::Ok, "Sent to RePackage",
               paths.size() == 1 ? paths.front().c_str() : "Selected packages added to the RePackage inputs.");
}
void info_actions(App &a, Ref ref)
{
    const auto &m = ui::met();
    const auto &p = a.data->packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    const float width = ImGui::GetContentRegionAvail().x;
    const float iconWidth = ImGui::GetFontSize() * .85f + m.space_s;
    const float labels =
        ImGui::CalcTextSize("Export").x + ImGui::CalcTextSize("Port").x + ImGui::CalcTextSize("Pack").x;
    const float room = width - labels - m.icon_button - 3 * m.space_xs;
    const bool icons = room >= 3 * (iconWidth + m.space_s);
    const float extra = std::clamp(room / 3, icons ? iconWidth + m.space_s : m.space_m, iconWidth + 2 * m.space_l);
    auto size = [&](const char *label) {
        return ImVec2(ImGui::CalcTextSize(label).x + extra, 0);
    };
    auto next_action = [&](const char *label) {
        ImGui::SameLine(0, m.space_xs);
        if (ImGui::GetContentRegionAvail().x < (label ? size(label).x : m.icon_button) - .5f)
            ImGui::NewLine();
    };
    ImGui::BeginDisabled(a.busy);
    if (ui::primary_button("Export", icons ? ui::Icon::Download : ui::Icon::None, size("Export"), !a.selected.empty()))
        export_selection(a);
    next_action("Port");
    if (ui::secondary_button("Port", icons ? ui::Icon::RePort : ui::Icon::None, size("Port"), !a.selected.empty()))
        port_selection(a);
    hint("Send the selection to RePort.");
    next_action("Pack");
    if (ui::secondary_button("Pack", icons ? ui::Icon::RePackage : ui::Icon::None, size("Pack"), !a.selected.empty()))
        pack_selection(a);
    hint("Send the selected packages to RePackage.");
    next_action(nullptr);
    ImGui::EndDisabled();
    if (ui::icon_button("asset-more", ui::Icon::More, "More actions"))
        ImGui::OpenPopup("asset-more-menu");
    if (ImGui::BeginPopup("asset-more-menu"))
    {
        if (ImGui::MenuItem("Export to Blender...", nullptr, false, !a.busy && can_export_to_blender(p, asset)))
        {
            if (a.view && a.view->model)
                open_blender_panel(a);
            else
                a.blender_export_row = a.active;
        }
        if (ImGui::MenuItem("Open preview creator window"))
            a.builder.open = true;
        if (ImGui::MenuItem("Copy GUID"))
            ImGui::SetClipboardText(hex64(asset.guid).c_str());
        ImGui::EndPopup();
    }
    if (const auto efct = selected_efct(a))
    {
        if (ui::secondary_button("Edit in ReIgnite", ui::Icon::ReIgnite))
        {
            const auto &package = a.data->packages[efct->package];
            universal_edit_efct(path_text(package.path, false), hex64(package.assets[efct->asset].guid));
        }
        hint("Open this effect in ReIgnite with the loaded packages (materials, children).");
    }
    if (const auto rui = selected_rui(a))
    {
        const bool decompile = ui::secondary_button("Decompile & Preview RUI", ui::Icon::ReInterface);
        if (decompile)
            a.rui_decompile_requested = *rui;
        if (!a.busy && a.stable_frames == 2 && capture_action(a, L"decompile-selected-rui"))
            ImGui::ActivateItemByID(ImGui::GetItemID());
        hint("Decompile this RUI and open its preview.");
    }
    ImGui::Dummy({0, m.space_xs});
}
/* File info: the package's asset profiles and the totals across every loaded package. */
void file_info_contents(App &a, std::size_t package)
{
    if (a.data->packages.empty())
    {
        ImGui::TextDisabled("Select an asset to inspect its details.");
        return;
    }
    package = std::min(package, a.data->packages.size() - 1);
    a.file_info_package = package;
    const auto &p = a.data->packages[package];
    ui::section_title("Package");
    ui::push_font_semibold();
    ImGui::TextWrapped("%s", path_text(p.path.filename()).c_str());
    ui::pop_font();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", path_text(p.path).c_str());
    ImGui::PopTextWrapPos();
    ImGui::TextDisabled("%s   %zu assets", p.format.c_str(), p.assets.size());
    const float profilesFull = ImGui::GetTextLineHeightWithSpacing() * float(a.data->profiles[package].size() + 2) + 8,
                profilesLeast = std::min(profilesFull, ImGui::GetTextLineHeightWithSpacing() * 4 + 8);
    const float profilesHeight =
        ui::pane_extent("retriever-asset-profiles", std::min(profilesFull, std::max(profilesLeast, visible_height())),
                        profilesLeast, profilesFull);
    bool profilesShown = false;
    if (ui::section_header("Asset profiles", int(a.data->profiles[package].size())) && (profilesShown = true) &&
        ImGui::BeginTable("Asset profiles", 4,
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_ScrollY,
                          {0, profilesHeight}))
    {
        for (auto label : {"Type", "Version", "Header Size", "#"})
            ImGui::TableSetupColumn(label);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const auto &[profile, count] : a.data->profiles[package])
        {
            const auto &[type, version, header] = profile;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextColored(appearance_asset_color(type, is_vpk_package(p)), "%s", type.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%u", version);
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%llu", static_cast<unsigned long long>(header));
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%zu", count);
        }
        ImGui::EndTable();
    }
    if (profilesShown && profilesFull > profilesLeast)
        ui::pane_splitter("retriever-asset-profiles", profilesHeight, profilesLeast, profilesFull, true);
    if (ui::section_header("All packages", int(a.data->packages.size()), false))
        package_overview(a);
}
/* ReSearch commands in the S1 palette: context "research" lists them first while ReSearch is visible. */
bool research_focus_filter = false;
bool research_texture_classic = false;
void research_solo_chip(App &a, int chip)
{
    a.hidden_types.clear();
    if (chip >= 0)
        for (const auto &[type, count] : a.type_counts)
            if (!chip_has(kTypeChips[chip], type))
                a.hidden_types.insert(type);
    filter(a);
}
void research_palette(App &a)
{
    namespace pal = ui::palette;
    static bool registered = false;
    pal::set_context("research");
    if (registered)
        return;
    registered = true;
    App *app = &a;
    auto add = [&](const char *id, const char *label, const char *keywords, ui::Icon icon, std::function<void()> run,
                   std::function<bool()> enabled = {}, const char *action = "") {
        pal::Entry e;
        e.id = std::string("research.") + id;
        e.label = label;
        e.group = "ReSearch";
        e.keywords = keywords;
        e.icon = icon;
        e.context = "research";
        e.run = std::move(run);
        e.enabled = std::move(enabled);
        e.action = action;
        pal::add(std::move(e));
    };
    auto selected = [app] {
        return !app->busy && !app->selected.empty();
    };
    auto scene = [app] {
        return app->scene_ready;
    };
    add("filter", "Filter assets", "search name guid find", ui::Icon::Search, [] { research_focus_filter = true; });
    add("all-types", "Show all asset types", "type chip all", ui::Icon::Filter,
        [app] { research_solo_chip(*app, -1); });
    for (int c = 0; c < int(std::size(kTypeChips)); ++c)
    {
        std::string id = std::string("type-") + kTypeChips[c].label,
                    label = std::string("Show only ") + kTypeChips[c].label;
        pal::Entry e;
        e.id = "research." + id;
        e.label = label;
        e.group = "ReSearch";
        e.keywords = "type chip filter";
        e.icon = ui::Icon::Filter;
        e.context = "research";
        e.run = [app, c] {
            research_solo_chip(*app, c);
        };
        pal::add(std::move(e));
    }
    add("toggle-table", "Toggle thumbnails or details table", "list view rows grid", ui::Icon::List,
        [app] { app->research_table = !app->research_table; });
    add(
        "export", "Export selection", "export save", ui::Icon::Download, [app] { export_selection(*app); }, selected,
        "research.export");
    add("port", "Port selection", "report convert", ui::Icon::RePort, [app] { port_selection(*app); }, selected);
    add(
        "pack", "Pack selection in RePackage", "repackage pack", ui::Icon::RePackage, [app] { pack_selection(*app); },
        selected);
    add("png", "Save preview PNG", "screenshot snapshot image", ui::Icon::Image, [app] { snapshot(*app); }, scene);
    add(
        "roam", "Toggle free roam", "camera fly wasd", ui::Icon::Camera,
        [app] {
            const auto s = scene_view_status(app->scene);
            set_scene_camera(app->scene, s.camera == SceneCameraMode::free_roam ? SceneCameraMode::orbit
                                                                                : SceneCameraMode::free_roam);
        },
        scene);
    add(
        "collision", "Toggle collision geometry", "physics collision", ui::Icon::Layers,
        [app] {
            try
            {
                collision_toggle(*app, !app->collision_view);
            }
            catch (const std::exception &e)
            {
                app->error = e.what();
            }
        },
        [app] { return app->scene_ready && app->view && app->view->model; });
    add(
        "reset-camera", "Reset camera", "frame view", ui::Icon::Target, [app] { reset_scene_camera(app->scene); },
        scene);
    add(
        "inspector", "Open texture inspector", "texture mip channel histogram pixel", ui::Icon::Texture,
        [] { research_texture_classic = false; },
        [app] { return app->view && !app->view->texture.empty() && app->view->vtf.empty(); });
    add("asset-info", "Show Asset info", "properties details", ui::Icon::Info, [app] { app->info_open = true; });
    add(
        "preview-settings", "Open preview settings", "descriptor load", ui::Icon::Folder,
        [app] { preview_descriptor_dialog(*app, false); }, [app] { return !app->busy; });
    add("builder", "Animation preview builder", "sequence builder", ui::Icon::Sequence,
        [app] { app->builder.open = true; });
}
} // igui
} // rsr
