// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
namespace rsr
{
namespace igui
{
/* ---- Asset info: Model, Materials, Sequences, Blender and Details tabs ---- */
void dim_text(const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
// Breaks a name at its own separators (_ / . - space) to fit `width` in the current font; a part wider than the width
// breaks by characters.
std::string break_at_separators(const std::string &text, float width)
{
    auto w = [](const std::string &v) {
        return ImGui::CalcTextSize(v.c_str()).x;
    };
    if (width <= 0 || w(text) <= width)
        return text;
    std::vector<std::string> parts;
    std::string part;
    for (char c : text)
    {
        part += c;
        if (c == '_' || c == '/' || c == '\\' || c == '.' || c == '-' || c == ' ')
        {
            parts.push_back(part);
            part.clear();
        }
    }
    if (!part.empty())
        parts.push_back(part);
    std::string out, line;
    for (const auto &piece : parts)
    {
        if (!line.empty() && w(line + piece) > width)
        {
            out += line;
            out += '\n';
            line.clear();
        }
        line += piece;
        while (line.size() > 1 && w(line) > width)
        {
            // At least 1 whole code point per line, so a character wider than the width still advances.
            std::size_t n = fit_prefix(line, width);
            if (!n)
            {
                n = 1;
                while (n < line.size() && (static_cast<unsigned char>(line[n]) & 0xC0) == 0x80)
                    ++n;
            }
            if (n >= line.size())
                break;
            out.append(line, 0, n);
            out += '\n';
            line.erase(0, n);
        }
    }
    return out + line;
}
// Height of the scrolling region the caller draws in (what the user can see without scrolling).
float visible_height()
{
    return ImGui::GetCurrentWindow()->InnerRect.GetHeight();
}
std::string grouped(std::size_t value)
{
    auto digits = std::to_string(value);
    for (int at = int(digits.size()) - 3; at > 0; at -= 3)
        digits.insert(std::size_t(at), " ");
    return digits;
}
std::string leaf_name(const std::string &name)
{
    const auto slash = name.find_last_of("/\\");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}
std::optional<Ref> loaded_ref(const App &a, std::uint64_t guid)
{
    if (!guid)
        return std::nullopt;
    const auto found = a.data->guids.find(guid);
    if (found == a.data->guids.end())
        return std::nullopt;
    return found->second;
}
bool info_row(App &a, const char *id, const InfoRow &r, std::array<unsigned, 2> *source)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    const float side = r.side > 0 ? r.side : m.thumb, width = std::max(1.f, ImGui::GetContentRegionAvail().x),
                pad = m.space_xs;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float textX = pad + side + m.space_m, wrap = std::max(1.f, width - textX - pad);
    ui::push_font_semibold();
    const std::string title = break_at_separators(r.title, wrap);
    ImFont *bold = ImGui::GetFont();
    const float boldSize = ImGui::GetFontSize();
    const float titleH = ImGui::CalcTextSize(title.c_str(), nullptr, false, wrap).y;
    ui::pop_font();
    ui::push_font_small();
    ImFont *smallFont = ImGui::GetFont();
    const float smallSize = ImGui::GetFontSize();
    const std::string line = break_at_separators(r.line, wrap), detail = break_at_separators(r.detail, wrap);
    const float lineH = line.empty() ? 0 : ImGui::CalcTextSize(line.c_str(), nullptr, false, wrap).y,
                detailH = detail.empty() ? 0 : ImGui::CalcTextSize(detail.c_str(), nullptr, false, wrap).y;
    ui::pop_font();
    const float textH = titleH + (lineH > 0 ? m.space_xs + lineH : 0) + (detailH > 0 ? m.space_xs + detailH : 0),
                h = std::max(side, textH) + 2 * pad;
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##row", {width, h});
    const bool hovered = ImGui::IsItemHovered();
    const bool visible = ImGui::IsItemVisible();
    ImGui::PopID();
    if (r.selected || hovered)
        draw->AddRectFilled(at, {at.x + width, at.y + h}, r.selected ? t.accent_soft : t.hover, m.radius_m);
    const ImVec2 lo{at.x + pad, at.y + pad}, hi{at.x + pad + side, at.y + pad + side};
    draw->AddRectFilled(lo, hi, t.bg, m.radius_s);
    ImTextureRef texture;
    std::array<unsigned, 2> dims{};
    if (r.ref && visible &&
        asset_thumbnail(a, *r.ref, texture, side > 128 ? ui::ThumbSize::Large : ui::ThumbSize::Small, &dims))
        draw->AddImage(texture, lo, hi);
    else
        ui::draw_icon(draw, r.icon, {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f}, side * .4f, t.dim);
    if (source)
        *source = dims;
    float y = at.y + pad + std::max(0.f, (side - textH) * .5f);
    const float x = at.x + textX;
    draw->AddText(bold, boldSize, {x, y}, t.text, title.c_str(), nullptr, wrap);
    y += titleH + m.space_xs;
    if (lineH > 0)
    {
        draw->AddText(smallFont, smallSize, {x, y}, t.dim, line.c_str(), nullptr, wrap);
        y += lineH + m.space_xs;
    }
    if (detailH > 0)
        draw->AddText(smallFont, smallSize, {x, y}, t.faint, detail.c_str(), nullptr, wrap);
    return clicked;
}
// Value tiles in as many columns as the widest tile allows.
void stat_tiles(const std::vector<std::pair<std::string, std::string>> &stats)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    float least = 0;
    ui::push_font_semibold();
    for (const auto &s : stats)
        least = std::max(least, ImGui::CalcTextSize(s.second.c_str()).x);
    const float valueH = ImGui::GetFontSize();
    ImFont *bold = ImGui::GetFont();
    const float boldSize = ImGui::GetFontSize();
    ui::pop_font();
    ui::push_font_small();
    for (const auto &s : stats)
        least = std::max(least, ImGui::CalcTextSize(s.first.c_str()).x);
    const float labelH = ImGui::GetFontSize();
    ImFont *smallFont = ImGui::GetFont();
    const float smallSize = ImGui::GetFontSize();
    ui::pop_font();
    least += 2 * m.space_m;
    const float gap = m.space_s, avail = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, int((avail + gap) / (least + gap)));
    const float w = (avail - (columns - 1) * gap) / columns, h = valueH + labelH + m.space_xs + 2 * m.space_s;
    for (std::size_t i = 0; i < stats.size(); ++i)
    {
        if (i % columns)
            ImGui::SameLine(0, gap);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy({w, h});
        draw->AddRectFilled(at, {at.x + w, at.y + h}, t.bg, m.radius_m);
        draw->AddText(bold, boldSize, {at.x + m.space_m, at.y + m.space_s}, t.text, stats[i].second.c_str());
        draw->AddText(smallFont, smallSize, {at.x + m.space_m, at.y + m.space_s + valueH + m.space_xs}, t.dim,
                      stats[i].first.c_str());
    }
}
void asset_fields(const Package &p, const Asset &asset)
{
    if (ImGui::BeginTable("asset-fields", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed,
                                ImGui::CalcTextSize("Version").x + ui::met().space_m);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        asset_field("Type", research_type_name(asset.type));
        asset_field("GUID", hex64(asset.guid));
        asset_field("Package", path_text(p.path.filename()));
        asset_field("Version", "v" + std::to_string(asset.version));
        if (!asset.name.empty())
            asset_field("Path", asset.name);
        ImGui::EndTable();
    }
}
// Skin picker shared by the Model tab's PREVIEW section and the Materials tab: lists every skin family under the
// name the model stores (Default / Skin N when unnamed) and selects it on the preview scene, the one skin state
// both tabs, the material list and the viewport read. Sized by the caller (SetNextItemWidth).
void model_skin_combo(App &a)
{
    if (!a.view || !a.view->model || !a.scene_ready)
        return;
    const auto &model = *a.view->model;
    const unsigned current = scene_view_status(a.scene).model_skin;
    auto skinLabel = [&](unsigned skin) {
        return skin < model.skin_names.size() && !model.skin_names[skin].empty() ? model.skin_names[skin]
               : skin                                                            ? "Skin " + std::to_string(skin)
                                                                                 : std::string("Default");
    };
    if (ImGui::BeginCombo("##skin", skinLabel(current).c_str()))
    {
        for (unsigned skin = 0; skin < std::max<std::size_t>(1, model.skin_families.size()); ++skin)
        {
            ImGui::PushID(int(skin));
            if (ImGui::Selectable(skinLabel(skin).c_str(), skin == current))
                set_scene_model_skin(a.scene, skin);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
}
// Preview state of the model: collision, LOD, skin and bones.
namespace
{
struct LodRow
{
    unsigned lod = 0;
    std::size_t triangles = 0; // of the body part models shown now
    std::string from;          // where the game changes to this LOD
};
std::vector<LodRow> lod_rows(const App &a, const ModelPreview &model)
{
    std::map<unsigned, std::size_t> triangles;
    for (const auto &mesh : model.submeshes)
    {
        auto &count = triangles[mesh.lod];
        const auto body = a.model_bodies.find(mesh.bodypart);
        if (mesh.bodymodel == (body == a.model_bodies.end() ? 0 : body->second))
            count += mesh.index_count / 3;
    }
    std::vector<LodRow> rows;
    for (const auto &[lod, count] : triangles)
    {
        LodRow row{lod, count, "Not stored"};
        if (lod < model.lod_distances.size())
        {
            // The game shows LOD n past its switch distance; a negative last distance marks the shadow LOD.
            const float distance = model.lod_distances[lod];
            char text[48];
            std::snprintf(text, sizeof text, "%.0f units", distance);
            row.from = distance < 0 ? "Shadow only" : text;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}
void lod_table(App &a, const std::vector<LodRow> &rows, unsigned shown)
{
    if (!ImGui::BeginTable("lods", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        return;
    ImGui::TableSetupColumn("LOD");
    ImGui::TableSetupColumn("Triangles");
    ImGui::TableSetupColumn("Starts at");
    ImGui::TableHeadersRow();
    for (const auto &row : rows)
    {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (ImGui::Selectable(std::to_string(row.lod).c_str(), row.lod == shown, ImGuiSelectableFlags_SpanAllColumns))
            set_scene_model_lod(a.scene, row.lod);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Click to show this LOD. Triangles count the bodygroup choices shown now. The game switches "
                              "at this distance from the camera at its normal LOD scale and field of view.");
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(grouped(row.triangles).c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextUnformatted(row.from.c_str());
    }
    ImGui::EndTable();
}
} // namespace
void model_view_controls(App &a)
{
    const auto &m = ui::met();
    auto state = scene_view_status(a.scene);
    const auto &model = *a.view->model;
    auto label = [&](const char *text) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", text);
        ImGui::SameLine(ImGui::CalcTextSize("Skin").x + ImGui::CalcTextSize("LOD").x + m.space_l);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };
    if (!a.collision_view)
    {
        lod_table(a, lod_rows(a, model), state.model_lod);
        label("Skin");
        model_skin_combo(a);
    }
    bool collision = a.collision_view;
    ImGui::BeginDisabled(a.busy);
    if (ImGui::Checkbox("Collision geometry", &collision))
        try
        {
            collision_toggle(a, collision);
        }
        catch (const std::exception &e)
        {
            a.error = e.what();
        }
    ImGui::EndDisabled();
    ImGui::SameLine(0, m.space_l);
    if (ImGui::Checkbox("Bones", &a.show_bones))
        set_scene_model_bones(a.scene, a.show_bones);
}
// 1 row per bodygroup: a switch for 2 choices, segments for more, a dropdown when they do not fit the width.
void model_bodygroups(App &a)
{
    const auto &m = ui::met();
    const auto &model = *a.view->model;
    if (model.bodyparts.empty())
    {
        ImGui::TextDisabled("No declared bodygroups");
        return;
    }
    ImGui::BeginDisabled(!a.scene_ready || a.collision_view);
    for (std::size_t part = 0; part < model.bodyparts.size(); ++part)
    {
        const auto &group = model.bodyparts[part];
        ImGui::PushID(int(part));
        auto &choice = a.model_bodies[unsigned(part)];
        if (group.models.empty())
        {
            ImGui::TextUnformatted(group.name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("No models");
            ImGui::PopID();
            continue;
        }
        choice = std::min(choice, unsigned(group.models.size() - 1));
        std::vector<std::string> numbers;
        std::vector<const char *> labels;
        for (std::size_t i = 0; i < group.models.size(); ++i)
            numbers.push_back(std::to_string(i));
        for (const auto &n : numbers)
            labels.push_back(n.c_str());
        // Built only while the name is hovered, not every frame.
        auto tip = [&] {
            std::string text = "Bodygroup " + std::to_string(part) + ", base " + std::to_string(group.base) +
                               ". Preview selection only.";
            for (std::size_t i = 0; i < group.models.size(); ++i)
                text += "\n" + numbers[i] + "   " + (group.models[i].empty() ? std::string("Blank") : group.models[i]);
            return text;
        };
        if (group.models.size() == 2)
        {
            // On shows the part: the choice that is not blank, or the 2nd model when both have geometry.
            const unsigned on = group.models[1].empty() && !group.models[0].empty() ? 0 : 1;
            bool shown = choice == on;
            const float start = ImGui::GetCursorPosX(), room = ImGui::GetContentRegionAvail().x,
                        width = ui::toggle_switch_width();
            ImGui::AlignTextToFramePadding();
            ImGui::PushTextWrapPos(start + std::max(0.f, room - width - m.space_m));
            ImGui::TextWrapped("%s", group.name.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip().c_str());
            ImGui::SameLine(start + std::max(0.f, room - width));
            const bool flipped = ui::toggle_switch("##switch", &shown);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip().c_str());
            if (flipped)
            {
                choice = shown ? on : 1 - on;
                set_scene_model_body(a.scene, unsigned(part), choice);
            }
            ImGui::PopID();
            continue;
        }
        if (group.models.size() == 1)
        {
            // Nothing to choose.
            ImGui::AlignTextToFramePadding();
            ImGui::TextWrapped("%s", group.name.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip().c_str());
            ImGui::PopID();
            continue;
        }
        float segment = 2 * m.scale * 2;
        for (const auto &n : numbers)
            segment += ImGui::CalcTextSize(n.c_str()).x + 2 * m.space_m;
        const bool segmented = labels.size() <= 16;
        const float control = segmented ? segment
                                        : std::max(ImGui::CalcTextSize(numbers.back().c_str()).x +
                                                       ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x,
                                                   ImGui::GetContentRegionAvail().x * .3f);
        const float avail = ImGui::GetContentRegionAvail().x, nameW = ImGui::CalcTextSize(group.name.c_str()).x;
        const float rowStart = ImGui::GetCursorPosX();
        if (nameW + m.space_m + control <= avail)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(group.name.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip().c_str());
            ImGui::SameLine(rowStart + avail - control);
        }
        else
        {
            ImGui::TextWrapped("%s", group.name.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", tip().c_str());
        }
        int value = int(choice);
        bool changed = false;
        if (segmented && segment <= avail)
            changed = ui::segmented("choices", &value, labels.data(), int(labels.size()));
        else
        {
            ImGui::SetNextItemWidth(std::min(control, avail));
            if (ImGui::BeginCombo("##choices", numbers[choice].c_str()))
            {
                for (int i = 0; i < int(labels.size()); ++i)
                    if (ImGui::Selectable(labels[i], i == value) && i != value)
                    {
                        value = i;
                        changed = true;
                    }
                ImGui::EndCombo();
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", (std::to_string(value) + "   " +
                                     (group.models[std::size_t(value)].empty() ? std::string("Blank")
                                                                               : group.models[std::size_t(value)]))
                                        .c_str());
        if (changed)
        {
            choice = unsigned(value);
            set_scene_model_body(a.scene, unsigned(part), choice);
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
}
void model_tab(App &a, const Package &p, const Asset &asset)
{
    const auto &model = *a.view->model;
    ui::push_font_semibold();
    ImGui::TextUnformatted(
        break_at_separators(leaf_name(asset.name.empty() ? model.name : asset.name), ImGui::GetContentRegionAvail().x)
            .c_str());
    ui::pop_font();
    ImGui::TextDisabled("Model in %s", path_text(p.path.filename()).c_str());
    asset_fields(p, asset);
    std::set<unsigned> lods;
    for (const auto &mesh : model.submeshes)
        lods.insert(mesh.lod);
    ui::section_title("MODEL");
    stat_tiles({{"Vertices", grouped(model.vertices.size())},
                {"Triangles", grouped(model.indices.size() / 3)},
                {"Bones", grouped(model.bones.size())},
                {"Materials", grouped(model.materials.size())},
                {"Skins", grouped(std::max<std::size_t>(1, model.skin_families.size()))},
                {"Bodygroups", grouped(model.bodyparts.size())},
                {"Attachments", grouped(model.attachments.size())},
                {"LODs", grouped(lods.size())},
                {"Sequences", grouped(sequences(a).size())}});
    if (a.scene_ready)
    {
        ui::section_title("PREVIEW");
        model_view_controls(a);
    }
    ui::section_title("BODYGROUPS", int(model.bodyparts.size()));
    model_bodygroups(a);
    if (ui::section_header("Attachments", int(model.attachments.size()), false))
    {
        if (model.attachments.empty())
            ImGui::TextDisabled("No attachments");
        else if (ImGui::BeginTable("attachments", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("Bone");
            ImGui::TableHeadersRow();
            for (const auto &at : model.attachments)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextWrapped("%s", at.name.c_str());
                ImGui::TableSetColumnIndex(1);
                if (at.bone < model.bones.size())
                    ImGui::TextWrapped("%s", model.bones[at.bone].name.c_str());
                else
                    ImGui::TextDisabled("%u", at.bone);
            }
            ImGui::EndTable();
        }
    }
    if (!model.warnings.empty() && ui::section_header("Warnings", int(model.warnings.size()), true))
        for (const auto &w : model.warnings)
            ImGui::TextWrapped("%s", w.c_str());
}
// Texture slots of one material, named by its own game pixel shader; cached per material while the catalog stays
// loaded.
const InspectorSlots &material_slots(App &a, Ref ref)
{
    if (a.material_slots_data != a.data.get())
    {
        a.material_slots.clear();
        a.material_slots_data = a.data.get();
    }
    const auto &p = a.data->packages[ref.package];
    const auto &x = p.assets[ref.asset];
    if (auto found = a.material_slots.find(x.guid); found != a.material_slots.end())
        return found->second;
    InspectorSlots s;
    if (p.format == "rpak" && x.type == "matl")
    {
        try
        {
            s.slots = material_texture_slots(a.data->packages, p, x, &s.note);
        }
        catch (const std::exception &e)
        {
            s.note = e.what();
        }
    }
    else
    {
        s.linked = true;
        for (auto guid : x.dependencies)
            if (auto r = loaded_ref(a, guid); r)
            {
                const auto &t = a.data->packages[r->package].assets[r->asset];
                if (t.type == "txtr" || t.type == "vtf")
                    s.slots.push_back({unsigned(s.slots.size()), guid, {}});
            }
        for (const auto &name : x.dependency_names)
            if (auto it = a.data->names.find(relationship_name(name)); it != a.data->names.end())
            {
                const auto &t = a.data->packages[it->second.package].assets[it->second.asset];
                if (t.type == "txtr" || t.type == "vtf")
                    s.slots.push_back({unsigned(s.slots.size()), t.guid, {}});
            }
    }
    return a.material_slots.emplace(x.guid, std::move(s)).first->second;
}
// The material's identity and every texture it binds, with slot names and source sizes.
void material_textures(App &a, std::uint64_t guid, const std::string &fallback_name)
{
    const auto &m = ui::met();
    const auto ref = loaded_ref(a, guid);
    if (!ref)
    {
        InfoRow row;
        row.icon = ui::Icon::Material;
        row.title = leaf_name(fallback_name.empty() ? "0x" + hex64(guid) : fallback_name);
        row.line = fallback_name;
        row.detail = "0x" + hex64(guid) + "   not in the loaded packages";
        info_row(a, "material", row);
        dim_text("Load the package with this material to list its textures.");
        return;
    }
    const auto &p = a.data->packages[ref->package];
    const auto &x = p.assets[ref->asset];
    InfoRow head;
    head.ref = ref;
    head.icon = ui::Icon::Material;
    head.side = 2 * m.thumb;
    head.title = leaf_name(x.name.empty() ? fallback_name : x.name);
    head.line = x.name.empty() ? fallback_name : x.name;
    head.detail = "0x" + hex64(x.guid) + "   " + path_text(p.path.filename());
    if (info_row(a, "material", head) && !a.busy)
    {
        navigate_asset(a, *ref);
        return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Click to inspect this material");
    const auto &s = material_slots(a, *ref);
    ui::section_title("TEXTURES", int(s.slots.size()));
    if (!s.note.empty())
        dim_text(("Slot names unavailable: " + s.note).c_str());
    if (s.slots.empty())
        ImGui::TextDisabled("This material binds no textures.");
    for (std::size_t i = 0; i < s.slots.size(); ++i)
    {
        const auto &slot = s.slots[i];
        if (!slot.guid)
            continue;
        const auto tex = loaded_ref(a, slot.guid);
        InfoRow row;
        row.ref = tex;
        row.icon = ui::Icon::Texture;
        row.side = 1.6f * m.thumb;
        const std::string where = s.linked ? "Linked texture" : "Slot " + std::to_string(slot.slot);
        row.title = slot.name.empty() ? where : slot.name;
        const std::string texName = tex ? a.data->packages[tex->package].assets[tex->asset].name : std::string();
        row.line = texName.empty() ? "0x" + hex64(slot.guid) : leaf_name(texName);
        row.detail = (slot.name.empty() ? std::string() : where + "   ") + "0x" + hex64(slot.guid);
        if (!tex)
            row.detail += "   not loaded";
        ImGui::PushID(int(i));
        std::array<unsigned, 2> dims{};
        const bool clicked = info_row(a, "texture", row, &dims);
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);
        ImGui::PopID();
        if (hovered)
        {
            const std::string size =
                dims[0] ? "\n" + std::to_string(dims[0]) + " x " + std::to_string(dims[1]) : std::string();
            ImGui::SetTooltip("%s%s%s", texName.empty() ? ("0x" + hex64(slot.guid)).c_str() : texName.c_str(),
                              size.c_str(), tex ? "\nClick to inspect" : "");
        }
        if (clicked && tex && !a.busy)
        {
            navigate_asset(a, *tex);
            return;
        }
    }
}
void model_materials_tab(App &a)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto &model = *a.view->model;
    const std::size_t skins = std::max<std::size_t>(1, model.skin_families.size()),
                      slots = model.skin_families.empty() ? model.materials.size() : model.skin_families[0].size();
    auto material_at = [&](std::size_t skin, std::size_t slot) -> int {
        if (model.skin_families.empty())
            return slot < model.materials.size() ? int(slot) : -1;
        const auto &family = model.skin_families[std::min(skin, model.skin_families.size() - 1)];
        return slot < family.size() && family[slot] < model.materials.size() ? int(family[slot]) : -1;
    };
    const unsigned skin = a.scene_ready ? scene_view_status(a.scene).model_skin : 0;
    if (a.info_material_model != &model)
    {
        a.info_material_model = &model;
        a.info_material = 0;
    }
    if (!a.info_material)
        if (const int first = material_at(skin, 0); first >= 0)
            a.info_material = model.materials[std::size_t(first)].guid;
    auto skinName = [&](std::size_t s) {
        return s < model.skin_names.size() && !model.skin_names[s].empty() ? model.skin_names[s]
               : s                                                         ? "Skin " + std::to_string(s)
                                                                           : std::string("Default");
    };
    if (skins > 1 && a.scene_ready)
    {
        // The same Skin picker as the Model tab's PREVIEW section; the slot list below follows the chosen skin.
        ui::prop_label("Skin");
        ImGui::SetNextItemWidth(-FLT_MIN);
        model_skin_combo(a);
    }
    if (skins > 1)
    {
        ui::section_title("MATERIALS BY SKIN", int(skins));
        dim_text("Rows are material slots, columns are skins. A dash keeps the default material.");
        const float cell = m.thumb, avail = ImGui::GetContentRegionAvail().x;
        float labelW = 0;
        for (std::size_t s = 0; s < slots; ++s)
        {
            const int mi = material_at(0, s);
            labelW = std::max(
                labelW,
                ImGui::CalcTextSize(mi >= 0 ? leaf_name(model.materials[std::size_t(mi)].name).c_str() : "Slot").x);
        }
        labelW = std::min(labelW, avail * .45f) + m.space_s;
        const float cellPad = ImGui::GetStyle().CellPadding.y;
        float height = ImGui::GetFrameHeight() + 2 * cellPad + ImGui::GetStyle().ScrollbarSize + 2;
        for (std::size_t s = 0; s < slots; ++s)
        {
            const int mi = material_at(0, s);
            height += std::max(cell, ImGui::CalcTextSize(
                                         break_at_separators(mi >= 0 ? leaf_name(model.materials[std::size_t(mi)].name)
                                                                     : std::string("Slot"),
                                                             labelW)
                                             .c_str())
                                         .y) +
                      2 * cellPad;
        }
        if (ImGui::BeginTable("skin-matrix", int(skins) + 1,
                              ImGuiTableFlags_ScrollX | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                  ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoHostExtendY,
                              {0, height}))
        {
            ImGui::TableSetupColumn("Slot", ImGuiTableColumnFlags_WidthFixed, labelW);
            for (std::size_t s = 0; s < skins; ++s)
                ImGui::TableSetupColumn(skinName(s).c_str(), ImGuiTableColumnFlags_WidthFixed, cell);
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("Slot");
            for (std::size_t s = 0; s < skins; ++s)
            {
                ImGui::TableSetColumnIndex(int(s) + 1);
                ImGui::PushID(int(s));
                const std::string head = s ? std::to_string(s) : std::string("D");
                if (ImGui::Selectable(head.c_str(), s == skin, ImGuiSelectableFlags_None, {cell, 0}) && a.scene_ready)
                    set_scene_model_skin(a.scene, unsigned(s));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s\nClick to preview this skin", skinName(s).c_str());
                ImGui::PopID();
            }
            for (std::size_t slot = 0; slot < slots; ++slot)
            {
                ImGui::TableNextRow();
                ImGui::PushID(int(slot));
                ImGui::TableSetColumnIndex(0);
                const int base = material_at(0, slot);
                ImGui::TextUnformatted(break_at_separators(base >= 0
                                                               ? leaf_name(model.materials[std::size_t(base)].name)
                                                               : std::string("Slot"),
                                                           ImGui::GetContentRegionAvail().x)
                                           .c_str());
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("Slot %zu\n%s", slot,
                                      base >= 0 ? model.materials[std::size_t(base)].name.c_str() : "");
                for (std::size_t s = 0; s < skins; ++s)
                {
                    ImGui::TableSetColumnIndex(int(s) + 1);
                    const int mi = material_at(s, slot);
                    ImGui::PushID(int(s));
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    auto *draw = ImGui::GetWindowDrawList();
                    if (mi < 0)
                    {
                        ImGui::Dummy({cell, cell});
                        ImGui::PopID();
                        continue;
                    }
                    const auto &material = model.materials[std::size_t(mi)];
                    const bool same = s && mi == base, picked = material.guid == a.info_material;
                    if (ImGui::InvisibleButton("##cell", {cell, cell}))
                        a.info_material = material.guid;
                    if (same)
                    {
                        const float y = at.y + cell * .5f;
                        draw->AddLine({at.x + cell * .35f, y}, {at.x + cell * .65f, y}, t.faint, 2 * m.scale);
                    }
                    else
                    {
                        ImTextureRef texture;
                        const auto ref = loaded_ref(a, material.guid);
                        draw->AddRectFilled(at, {at.x + cell, at.y + cell}, t.bg, m.radius_s);
                        if (ref && ImGui::IsItemVisible() && asset_thumbnail(a, *ref, texture))
                            draw->AddImage(texture, at, {at.x + cell, at.y + cell});
                        else
                            ui::draw_icon(draw, ui::Icon::Material, {at.x + cell * .5f, at.y + cell * .5f}, cell * .4f,
                                          t.dim);
                    }
                    if (picked)
                        draw->AddRect(at, {at.x + cell, at.y + cell}, t.accent, m.radius_s, 0, 2 * m.scale);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                        ImGui::SetTooltip("%s\n%s%s", skinName(s).c_str(), material.name.c_str(),
                                          same ? "\nSame as the default skin" : "");
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ui::section_title("SLOTS", int(slots));
    if (skins > 1)
        dim_text(("Materials of the previewed skin: " + skinName(skin)).c_str());
    for (std::size_t slot = 0; slot < slots; ++slot)
    {
        const int mi = material_at(skin, slot);
        if (mi < 0)
            continue;
        const auto &material = model.materials[std::size_t(mi)];
        std::string used;
        for (std::size_t s = 0; s < skins; ++s)
            if (material_at(s, slot) == mi)
                used += (used.empty() ? "" : ", ") + (s ? std::to_string(s) : std::string("D"));
        InfoRow row;
        row.ref = loaded_ref(a, material.guid);
        row.icon = ui::Icon::Material;
        row.title = leaf_name(material.name.empty() ? "0x" + hex64(material.guid) : material.name);
        row.line = "Slot " + std::to_string(slot) + (skins > 1 ? "   skins " + used : std::string());
        row.detail = material.name;
        row.selected = material.guid == a.info_material;
        ImGui::PushID(int(slot));
        if (info_row(a, "slot", row))
            a.info_material = material.guid;
        ImGui::PopID();
    }
    if (!a.info_material)
        return;
    std::string name;
    for (const auto &material : model.materials)
        if (material.guid == a.info_material)
        {
            name = material.name;
            break;
        }
    ui::section_title("SELECTED MATERIAL");
    material_textures(a, a.info_material, name);
}
// Materials and textures an asset links (non-model assets), or a material's own slots.
bool asset_has_material_links(const App &a, const Asset &asset)
{
    if (asset.type == "matl" || asset.type == "vmt")
        return true;
    auto check = [&](const Asset &owner) {
        for (auto guid : owner.dependencies)
            if (auto r = loaded_ref(a, guid))
            {
                const auto &t = a.data->packages[r->package].assets[r->asset].type;
                if (t == "matl" || t == "vmt" || t == "txtr" || t == "vtf")
                    return true;
            }
        for (const auto &name : owner.dependency_names)
            if (auto it = a.data->names.find(relationship_name(name)); it != a.data->names.end())
            {
                const auto &t = a.data->packages[it->second.package].assets[it->second.asset].type;
                if (t == "matl" || t == "vmt" || t == "txtr" || t == "vtf")
                    return true;
            }
        return false;
    };
    return check(asset);
}
void asset_materials_tab(App &a, const Asset &asset)
{
    if (asset.type == "matl" || asset.type == "vmt")
    {
        material_textures(a, asset.guid, asset.name);
        return;
    }
    std::vector<Ref> materials, textures;
    std::set<std::pair<std::size_t, std::size_t>> seen;
    auto collect = [&](Ref ref) {
        const auto &x = a.data->packages[ref.package].assets[ref.asset];
        const bool material = x.type == "matl" || x.type == "vmt";
        if (!material && x.type != "txtr" && x.type != "vtf")
            return;
        if (seen.emplace(ref.package, ref.asset).second)
            (material ? materials : textures).push_back(ref);
    };
    for (auto guid : asset.dependencies)
        if (auto r = loaded_ref(a, guid))
            collect(*r);
    for (const auto &name : asset.dependency_names)
        if (auto it = a.data->names.find(relationship_name(name)); it != a.data->names.end())
            collect(it->second);
    for (int pass = 0; pass < 2; ++pass)
    {
        const auto &refs = pass ? textures : materials;
        if (refs.empty())
            continue;
        ui::section_title(pass ? "TEXTURES" : "MATERIALS", int(refs.size()));
        for (std::size_t i = 0; i < refs.size(); ++i)
        {
            const auto ref = refs[i];
            const auto &x = a.data->packages[ref.package].assets[ref.asset];
            InfoRow row;
            row.ref = ref;
            row.icon = pass ? ui::Icon::Texture : ui::Icon::Material;
            row.title = leaf_name(x.name.empty() ? "0x" + hex64(x.guid) : x.name);
            row.line = x.name;
            row.detail = "0x" + hex64(x.guid) + "   " + path_text(a.data->packages[ref.package].path.filename());
            ImGui::PushID(pass);
            ImGui::PushID(int(i));
            const bool clicked = info_row(a, "link", row);
            ImGui::PopID();
            ImGui::PopID();
            if (clicked && !a.busy)
            {
                navigate_asset(a, ref);
                return;
            }
        }
    }
    if (materials.empty() && textures.empty())
        ImGui::TextDisabled("No materials or textures linked in the loaded packages.");
}
/* Sequence types: header-only descriptions (flags, blend grid, layers, events, timing) of every listed sequence,
   read on a worker so long lists never stall the UI; loose and embedded entries reuse their parsed info. */
namespace
{
struct SequenceTypeJob
{
    std::mutex lock;
    std::map<std::string, AnimationInfo> found;
    std::atomic<bool> cancel{false};
};
struct SequenceTypes
{
    const void *items = nullptr;
    std::map<std::string, AnimationInfo> known;
    std::shared_ptr<SequenceTypeJob> job;
};
SequenceTypes &sequence_types()
{
    static SequenceTypes s;
    return s;
}
void start_sequence_types(App &a, SequenceTypes &s)
{
    s.items = a.sequence_items.get();
    s.known.clear();
    if (s.job)
        s.job->cancel = true;
    s.job.reset();
    if (!a.view || !a.view->model || !a.data)
        return;
    for (const auto &entry : a.view->loose_animations)
        if (entry.blocker.empty())
            s.known["loose:" + path_text(entry.path)] = entry.info;
    for (const auto &entry : a.view->studio_animations)
        if (entry.blocker.empty())
            s.known["studio:" + std::to_string(entry.index)] = entry.info;
    std::vector<std::pair<std::string, Ref>> refs;
    if (a.sequence_items)
        for (const auto &item : *a.sequence_items)
            if (item.ref)
                refs.emplace_back(item.key, *item.ref);
    if (refs.empty())
        return;
    const auto &rig = a.view->animation_rig ? *a.view->animation_rig : *a.view->model;
    const unsigned bones = unsigned(rig.bones.size());
    auto job = std::make_shared<SequenceTypeJob>();
    s.job = job;
    std::thread([job, data = a.data, refs = std::move(refs), bones] {
        for (const auto &[key, ref] : refs)
        {
            if (job->cancel)
                return;
            try
            {
                auto info = inspect_sequence_header(data->packages[ref.package],
                                                    data->packages[ref.package].assets[ref.asset], bones);
                std::lock_guard guard(job->lock);
                job->found.emplace(key, std::move(info));
            }
            catch (const std::exception &)
            {
                // Unreadable headers stay untyped; playing the sequence reports the reason.
            }
        }
    }).detach();
}
// Plays `item`; an additive sequence picked right after a regular one keeps that one, at its current frame, as the
// base pose (RSX-Alpha behaviour).
void play_listed_sequence(App &a, const SequenceItem &item, const AnimationInfo *type)
{
    const bool additive = type ? animation_additive(*type) : item.delta;
    if (additive && a.animation && !animation_additive(animation_info(*a.animation)))
    {
        a.base_variants = a.animation_variants.empty()
                              ? std::vector<std::shared_ptr<const AnimationClip>>{a.animation}
                              : a.animation_variants;
        a.base_variant = std::min<unsigned>(a.active_variant, unsigned(a.base_variants.size() - 1));
        if (animation_additive(animation_info(*a.base_variants[a.base_variant])))
            a.base_variant = 0;
        a.base_animation = a.base_variants[a.base_variant];
        a.base_frame = float(a.animation_time * clock_info(a).fps);
        a.companion_base = a.view && a.view->companion ? bind_animation_model(*a.base_animation, *a.view->companion)
                                                       : std::shared_ptr<const AnimationClip>{};
    }
    play_sequence(a, item);
}
// Type words and readouts for a list row, from the sequence's own header data.
struct RowPart
{
    std::string text;
    bool tag = false;
};
std::vector<RowPart> sequence_row_parts(const SequenceItem &item, const AnimationInfo *type)
{
    std::vector<RowPart> out;
    if (item.key.starts_with("derived:")) // another sequence of this model depends on it (sequences())
        out.push_back({"Derived", true});
    if (!type)
    {
        if (item.delta)
            out.push_back({"Additive", true});
        return out;
    }
    const auto &info = *type;
    if (animation_additive(info))
        out.push_back({animation_neutral(info) ? "Neutral additive" : "Additive", true});
    if (info.grid[0] * info.grid[1] > 1)
        out.push_back({info.grid[0] > 1 && info.grid[1] > 1
                           ? "Blend " + std::to_string(info.grid[0]) + " x " + std::to_string(info.grid[1])
                           : "Blend " + std::to_string(info.grid[0] * info.grid[1]),
                       true});
    if (info.sequence_flags & 8)
        out.push_back({"Autoplay layer", true});
    if (info.autolayers)
        out.push_back({std::to_string(info.autolayers) + (info.autolayers == 1 ? " layer" : " layers"), true});
    if (info.looping)
        out.push_back({"Loop", true});
    if (!info.activity.empty())
        out.push_back({info.activity});
    char text[64];
    std::snprintf(text, sizeof text, "%u frames", info.frames);
    out.push_back({text});
    std::snprintf(text, sizeof text, "%.4g fps", info.fps);
    out.push_back({text});
    std::snprintf(text, sizeof text, "%.2f s", info.duration);
    out.push_back({text});
    if (info.events)
        out.push_back({std::to_string(info.events) + (info.events == 1 ? " event" : " events")});
    return out;
}
}
const AnimationInfo *sequence_type(App &a, const SequenceItem &item)
{
    auto &s = sequence_types();
    sequences(a);
    if (s.items != a.sequence_items.get())
        start_sequence_types(a, s);
    if (s.job)
    {
        std::lock_guard guard(s.job->lock);
        s.known.merge(s.job->found);
        s.job->found.clear();
    }
    const auto found = s.known.find(item.key);
    return found == s.known.end() ? nullptr : &found->second;
}
void refresh_sequences(App &a)
{
    a.sequence_items.reset();
    sequence_types().items = nullptr;
    sequences(a);
}
/* Sequences: one row per sequence with its type and timing from the sequence's own data and a Blender check; below a
   resizable split, collapsible Animation, Audio, Model, View and ADS, and Preview creator sections. */
void sequences_tab(App &a)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    // Space plays or pauses here too, except while typing or when Space activates a keyboard-focused item.
    if (a.animation && preview_scene_keyboard_allowed(false) && !ImGui::IsAnyItemActive() &&
        !(GImGui->NavCursorVisible && GImGui->NavId) && rsr::keys::pressed("preview.play_pause"))
        a.animation_playing = !a.animation_playing;
    const bool model = a.view && a.view->model;
    if (model)
    {
        const auto &items = sequences(a);
        std::size_t usable = 0;
        for (const auto &item : items)
            usable += item.blocker.empty();
        if (ui::section_title("SEQUENCES", int(items.size()), ui::Icon::Refresh, "Refresh the sequence list"))
            refresh_sequences(a);
        const auto &list = sequences(a);
        const bool all = usable && a.blender.checked_count() >= usable;
        const char *action = all ? "Clear" : "Select all";
        const std::string note = std::to_string(a.blender.checked_count()) + " for Blender";
        ui::push_font_small();
        const float chipW = ImGui::CalcTextSize(note.c_str()).x + 2 * m.space_s;
        ui::pop_font();
        ui::push_font_semibold();
        const float linkW = ImGui::CalcTextSize(action).x;
        ui::pop_font();
        const float tail = chipW + linkW + 2 * m.space_m, avail = ImGui::GetContentRegionAvail().x,
                    filterLeast = ImGui::CalcTextSize("Filter sequences").x + 2 * ImGui::GetStyle().FramePadding.x;
        const bool oneRow = avail - tail >= filterLeast;
        ImGui::SetNextItemWidth(oneRow ? avail - tail : -FLT_MIN);
        ImGui::InputTextWithHint("##sequence-filter", "Filter sequences", &a.animation_filter);
        RSR_TUT_STRING("research.sequence_filter", &a.animation_filter);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Matches names, paths, activities and types such as additive, blend, layer or loop");
        if (oneRow)
            ImGui::SameLine(0, m.space_m);
        ui::chip(note.c_str(), a.blender.checked_count() ? ui::Tone::Accent : ui::Tone::Neutral, false,
                 "Checked sequences go to Blender with the model");
        ImGui::SameLine(0, m.space_m);
        ImGui::BeginDisabled(!usable);
        if (ui::link_button(action))
            a.blender.check_all(!all);
        ImGui::EndDisabled();
        ui::push_font_small();
        const float smallH = ImGui::GetFontSize();
        ui::pop_font();
        const float rowLeast = ImGui::GetFrameHeightWithSpacing() + smallH, visible = ImGui::GetContentRegionAvail().y;
        const float least = std::min(float(std::max<std::size_t>(1, list.size())), 3.f) * rowLeast + 2 * m.space_xs,
                    most = std::max(least, visible - ui::pane_splitter_size() - ImGui::GetStyle().ItemSpacing.y);
        float extent = ui::pane_extent("retriever-sequence-list", most * .5f, least, most);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
        if (ImGui::BeginChild("##sequence-list", {0, extent}, ImGuiChildFlags_None))
        {
            const std::string playing = a.animation ? animation_info(*a.animation).name : std::string();
            const auto query = lower(a.animation_filter);
            auto *draw = ImGui::GetWindowDrawList();
            const float box = ImGui::GetFrameHeight();
            int listed = 0;
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0});
            for (std::size_t i = 0; i < list.size(); ++i)
            {
                const auto &item = list[i];
                const auto *type = sequence_type(a, item);
                const auto parts = sequence_row_parts(item, type);
                if (!query.empty() && lower(item.name).find(query) == std::string::npos)
                {
                    bool match = false;
                    for (const auto &part : parts)
                        match = match || lower(part.text).find(query) != std::string::npos;
                    if (!match)
                        continue;
                }
                ++listed;
                const bool usableRow = item.blocker.empty(), now = sequence_playing(a, item, playing),
                           checked = a.blender.checked(item.key);
                const std::string name = leaf_name(item.name);
                char time[32]{};
                if (now)
                    std::snprintf(time, sizeof time, "%.2f s", a.animation_time);
                const float width = std::max(1.f, ImGui::GetContentRegionAvail().x),
                            right = now ? ImGui::CalcTextSize(time).x + ImGui::GetFontSize() + m.space_s : 0;
                const float textX = m.space_xs + box + m.space_s, wrap = std::max(1.f, width - textX - right - m.space_m);
                const std::string shown = break_at_separators(name, wrap);
                const float nameH = ImGui::CalcTextSize(shown.c_str()).y,
                            detailH = parts.empty() ? 0.f : smallH + m.space_xs,
                            h = std::max(box, nameH + detailH) + 2 * m.space_xs;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                ImGui::PushID(int(i));
                if (!ImGui::IsRectVisible({width, h}))
                {
                    ImGui::Dummy({width, h});
                    ImGui::PopID();
                    continue;
                }
                ImGui::SetNextItemAllowOverlap();
                const bool clicked = ImGui::InvisibleButton("##row", {width, h});
                if (ui::tutorial::g_live)
                    RSR_TUT_CONTROL_N("research.sequence.", std::to_string(i));
                const bool hovered = ImGui::IsItemHovered();
                const ImVec2 after = ImGui::GetCursorScreenPos();
                if (now)
                {
                    draw->AddRectFilled(at, {at.x + width, at.y + h}, t.accent_soft, m.radius_s);
                    draw->AddRectFilled(at, {at.x + 3 * m.scale, at.y + h}, t.accent);
                }
                else if (hovered)
                    draw->AddRectFilled(at, {at.x + width, at.y + h}, t.hover, m.radius_s);
                if (hovered && !ImGui::IsAnyItemActive())
                {
                    std::string flags;
                    if (type)
                        for (const auto &flag : animation_flag_names(type->sequence_flags))
                            flags += (flags.empty() ? "\nFlags: " : ", ") + flag;
                    ImGui::SetTooltip("%s%s\n%s", item.name.c_str(), flags.c_str(),
                                      usableRow ? "Click to play" : item.blocker.c_str());
                }
                if (clicked && usableRow)
                    play_listed_sequence(a, item, type);
                const float top = at.y + (h - nameH - detailH) * .5f;
                draw->AddText({at.x + textX, top}, usableRow ? t.text : t.faint, shown.c_str());
                if (!parts.empty())
                {
                    ui::push_font_small();
                    float x = at.x + textX;
                    const float limit = at.x + width - m.space_m;
                    for (const auto &part : parts)
                    {
                        const float w = ImGui::CalcTextSize(part.text.c_str()).x;
                        if (x + w > limit)
                            break;
                        draw->AddText({x, top + nameH + m.space_xs}, part.tag ? t.accent : t.dim, part.text.c_str());
                        x += w + m.space_m;
                    }
                    ui::pop_font();
                }
                if (now)
                {
                    const float x = at.x + width - m.space_m - ImGui::CalcTextSize(time).x;
                    ui::draw_icon(draw, a.animation_playing ? ui::Icon::Play : ui::Icon::Pause,
                                  {x - ImGui::GetFontSize() * .5f - m.space_xs, at.y + h * .5f},
                                  ImGui::GetFontSize() * .6f, t.accent);
                    draw->AddText({x, at.y + (h - ImGui::GetFontSize()) * .5f}, t.accent, time);
                }
                if (usableRow)
                {
                    ImGui::SetCursorScreenPos({at.x + m.space_xs, at.y + (h - box) * .5f});
                    bool on = checked;
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.raised);
                    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, t.hover);
                    const bool toggled = ImGui::Checkbox("##blender", &on);
                    ImGui::PopStyleColor(2);
                    if (toggled)
                        a.blender.set_checked(item.key, on);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                        ImGui::SetTooltip("Send to Blender with the model");
                }
                ImGui::SetCursorScreenPos(after);
                ImGui::PopID();
            }
            ImGui::PopStyleVar();
            if (!listed)
                ImGui::TextDisabled(list.empty() ? "No sequences for this model." : "No sequence matches the filter.");
            ImGui::Dummy({0, 0});
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ui::pane_splitter("retriever-sequence-list", extent, least, most, true);
        if (ui::section_header("Animation"))
            sequence_animation_section(a);
        if (ui::section_header("Audio", -1, false))
            animation_audio_controls(a);
        if (ui::section_header("Model", -1, false))
            sequence_model_section(a);
        if (ui::section_header("View and ADS", -1, false))
            sequences_view_section(a);
    }
    else
        dim_text("Sequences appear for models and rigs.");
    // The shell asks to reveal the creator: open its section and scroll to it.
    const bool reveal = a.builder.reveal;
    if (reveal)
    {
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("Preview creator"), true);
        a.builder.reveal = false;
    }
    if (ui::section_header("Preview creator", -1, false))
    {
        if (reveal)
            ImGui::SetScrollHereY(0);
        sequences_builder_section(a);
    }
    else if (reveal)
        ImGui::SetScrollHereY(0);
}
void details_tab(App &a, Ref ref)
{
    const auto &p = a.data->packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    if (ImGui::BeginTable("asset-source", 2))
    {
        asset_field("Name", asset.name);
        asset_field("Type", asset.type);
        asset_field("Encoding", p.storage_encoding);
        ImGui::EndTable();
    }
    std::vector<Ref> dependentRefs;
    if (auto it = a.data->dependents.find(asset.guid); it != a.data->dependents.end())
        dependentRefs = it->second;
    if (auto it = a.data->named_dependents.find(relationship_name(asset.name)); it != a.data->named_dependents.end())
        for (auto r : it->second)
            if (std::none_of(dependentRefs.begin(), dependentRefs.end(), [&](const Ref &existing) {
                    return existing.package == r.package && existing.asset == r.asset;
                }))
                dependentRefs.push_back(r);
    if (ui::section_header("Dependencies", int(asset.dependencies.size() + asset.dependency_names.size()), true))
    {
        ImGui::PushID("dependencies");
        relationship_table(a, asset, &asset.dependencies, nullptr);
        ImGui::PopID();
    }
    if (ui::section_header("Used by", int(dependentRefs.size()), true))
    {
        hint("Reverse references from currently loaded packages; unloaded packages are not searched.");
        ImGui::PushID("dependants");
        relationship_table(a, asset, nullptr, &dependentRefs);
        ImGui::PopID();
    }
    // Selection sets the asset's package; "Package details" picks another.
    file_info_contents(a, a.file_info_package);
}
void info_panel(App &a)
{
    if (!a.info_open)
        return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Asset info", &a.info_open);
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("research.panel.info");
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto content_begin = [&](const char *id) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.pad, m.space_m});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
        ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    };
    auto content_end = [&] {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    };
    if (a.active >= a.data->rows.size())
    {
        // Loose previews and the preview creator keep a Sequences tab with no asset row active.
        if (a.builder.requested || (a.view && a.view->model))
        {
            const char *labels[]{"File", "Sequences"};
            const int badges[]{-1, a.view && a.view->model ? int(sequences(a).size()) : -1};
            int active = a.info_tab == info_tab_sequences ? 1 : 0;
            ImGui::SetCursorPos({m.pad * .5f, m.space_s});
            if (ui::text_tabs("asset-info-tabs", labels, badges, 2, &active))
                a.info_tab = active ? info_tab_sequences : info_tab_asset;
            content_begin("##info-empty");
            if (a.info_tab == info_tab_sequences)
                sequences_tab(a);
            else
                file_info_contents(a, a.file_info_package);
        }
        else
        {
            content_begin("##info-empty");
            file_info_contents(a, a.file_info_package);
        }
        content_end();
        ImGui::End();
        return;
    }
    const auto ref = a.data->rows[a.active];
    const auto &p = a.data->packages[ref.package];
    const auto &asset = p.assets[ref.asset];
    const bool model = a.view && a.view->model;
    std::vector<int> ids;
    if (model)
        ids = {info_tab_asset, info_tab_materials, info_tab_sequences, info_tab_blender, info_tab_details};
    else
    {
        ids.push_back(info_tab_asset);
        if (asset_has_material_links(a, asset))
            ids.push_back(info_tab_materials);
        if (a.builder.requested)
            ids.push_back(info_tab_sequences);
        ids.push_back(info_tab_details);
    }
    // The Blender panel (side layouts) opens on its own tab.
    if (model && a.blender.tab() && a.blender.layout() != BlenderLayout::dock)
        a.info_tab = info_tab_blender;
    if (std::find(ids.begin(), ids.end(), a.info_tab) == ids.end())
        a.info_tab = info_tab_asset;
    std::vector<const char *> labels;
    std::vector<int> badges;
    int active = 0;
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const int id = ids[i];
        if (id == a.info_tab)
            active = int(i);
        labels.push_back(id == info_tab_asset       ? (model ? "Model" : "Asset")
                         : id == info_tab_materials ? "Materials"
                         : id == info_tab_sequences ? "Sequences"
                         : id == info_tab_blender   ? "Blender"
                                                    : "Details");
        badges.push_back(id == info_tab_sequences && model   ? int(sequences(a).size())
                         : id == info_tab_materials && model ? int(a.view->model->materials.size())
                                                             : -1);
    }
    if (const int requested = capture_info_tab(a, labels); requested >= 0)
    {
        active = requested;
        a.info_tab = ids[std::size_t(active)];
    }
    ImGui::SetCursorPos({m.pad * .5f, m.space_s});
    if (ui::text_tabs("asset-info-tabs", labels.data(), badges.data(), int(ids.size()), &active))
    {
        a.info_tab = ids[std::size_t(active)];
        if (a.info_tab == info_tab_blender)
        {
            a.blender.set_tab(true);
            if (a.blender.layout() == BlenderLayout::dock)
                a.blender.set_dock_open(true);
        }
        else if (a.blender.tab())
            a.blender.set_tab(false);
    }
    const int tab = a.info_tab;
    if (tab == info_tab_blender)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
        if (ImGui::BeginChild("##info-blender", {0, 0}))
            a.blender.draw_side();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::End();
        return;
    }
    content_begin("##info-content");
    if (tab != info_tab_sequences)
        info_actions(a, ref);
    if (tab == info_tab_asset)
    {
        if (model)
            model_tab(a, p, asset);
        else
        {
            ui::push_font_semibold();
            ImGui::TextWrapped("%s", asset.name.empty() ? hex64(asset.guid).c_str() : leaf_name(asset.name).c_str());
            ui::pop_font();
            asset_fields(p, asset);
        }
        if (a.view && a.view->effect_definition)
        {
            ui::section_title("Particle effect");
            if (a.scene_ready)
                scene_effect_controls(a.scene);
            else if (!a.view->error.empty())
                ImGui::TextWrapped("%s", a.view->error.c_str());
            if (ImGui::CollapsingHeader("Child hierarchy", ImGuiTreeNodeFlags_DefaultOpen))
                effect_hierarchy(*a.view->effect_definition);
        }
        if (a.view && a.view->document && ui::section_header("Patch drafts", int(a.view->document->change_count())))
        {
            // Reset once after the loop so 1 click reloads the preview once.
            const auto document = a.view->document;
            std::optional<std::size_t> reset;
            for (const auto &draft : document->drafts())
            {
                ImGui::PushID(int(draft.field));
                ImGui::TextWrapped("%s", document->fields()[draft.field].name.c_str());
                if (!draft.valid)
                    ImGui::TextWrapped("%s", draft.error.c_str());
                if (ImGui::SmallButton("Reset draft"))
                    reset = draft.field;
                RSR_TUT_CONTROL("research.reset_draft");
                ImGui::PopID();
            }
            if (reset)
            {
                document->reset(*reset);
                select(a, a.active);
            }
        }
    }
    else if (tab == info_tab_materials)
    {
        if (model)
            model_materials_tab(a);
        else
            asset_materials_tab(a, asset);
    }
    else if (tab == info_tab_sequences)
        sequences_tab(a);
    else if (tab == info_tab_details)
        details_tab(a, ref);
    content_end();
    ImGui::End();
}
} // igui
} // rsr
