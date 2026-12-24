#include "map_editor_studio_icons.inl"

// Widths are measured with the current kit font, including the leading glyph.
float studio_width(const char *label, SI icon /* = SI::None */)
{
    return ImGui::CalcTextSize(label).x + studio_px(*label ? (icon == SI::None ? 16 : 40) : 30);
}
void studio_text(ImVec2 p, float width, float height, const char *text, ImU32 color)
{
    if (width <= 0)
        return;
    auto *d = ImGui::GetWindowDrawList();
    const float y = p.y + (height - ImGui::GetFontSize()) * .5f;
    if (ImGui::CalcTextSize(text).x <= width)
        d->AddText({p.x, y}, color, text);
    else
    {
        ImGui::RenderTextEllipsis(d, {p.x, y}, {p.x + width, p.y + height}, p.x + width, text, nullptr, nullptr);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", text);
    }
}
// A tooltip is worth showing only if it says something the label does not.
bool studio_tip_adds(std::string_view tip, std::string_view label)
{
    const auto lower = [](std::string_view v) {
        std::string out(v);
        for (char &c : out)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string t = lower(tip), l = lower(label);
    for (std::size_t i = 0; i < t.size();)
    {
        std::size_t end = i;
        while (end < t.size() && std::isalnum(static_cast<unsigned char>(t[end])))
            ++end;
        const auto word = std::string_view(t).substr(i, end - i);
        if (word.size() > 2 && word != "npc" && word != "the" && word != "and" && l.find(word) == std::string::npos)
            return true;
        i = end + 1;
    }
    return false;
}
bool studio_button(const char *id, const char *label, SI icon /* = SI::None */, SS style /* = SS::Flat */, bool active /* = false */,
                   float width /* = 0 */, const char *tip /* = nullptr */, float height /* = 0 */, bool variant /* = false */,
                   const StudioGlyph *glyph /* = nullptr */)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const auto p = ImGui::GetCursorScreenPos();
    const float w = width > 0 ? width : studio_width(label, icon), h = height > 0 ? height : m.control_h;
    bool press = ImGui::InvisibleButton(id, {w, h});
    const bool hover = ImGui::IsItemHovered();
    const ImVec2 end{p.x + w, p.y + h};
    auto *d = ImGui::GetWindowDrawList();
    ImU32 bg = 0, fg = t.dim;
    float round = m.radius_m;
    switch (style)
    {
    case SS::Field:
        bg = t.bg;
        fg = t.text;
        break;
    case SS::Card:
        bg = active ? t.accent_soft : t.raised;
        fg = active ? t.accent : t.text;
        break;
    case SS::Primary:
        bg = hover ? ImGui::GetColorU32(ImGuiCol_SliderGrabActive) : t.accent;
        fg = t.on_accent;
        break;
    case SS::Action:
        bg = hover ? ui::with_alpha(ui::brand_tok().orange, .85f) : ui::brand_tok().orange;
        fg = ui::brand_tok().ink;
        break;
    case SS::Chip:
        bg = active ? t.accent_soft : t.raised;
        fg = active ? t.accent : t.dim;
        round = h / 2;
        break;
    case SS::Tool:
        bg = active && !glyph ? t.accent : ui::with_alpha(t.raised, .9f);
        fg = active && !glyph ? t.on_accent : t.text;
        round = m.radius_s;
        break;
    case SS::Segment:
        bg = active ? ui::brand_tok().bone : t.bg;
        fg = active ? ui::brand_tok().ink : t.dim;
        break;
    case SS::Tab:
        fg = active ? t.text : t.dim;
        break;
    case SS::Rail:
        if (active)
        {
            bg = t.accent;
            fg = t.on_accent;
        }
        break;
    default:
        if (active)
        {
            bg = t.accent_soft;
            fg = t.accent;
        }
        break;
    }
    if (hover && !active && style != SS::Primary && style != SS::Action)
    {
        bg = t.hover;
        fg = t.text;
    }
    if (bg && (style == SS::Primary || style == SS::Action))
    {
        // Headline commands carry the brand's cut corner.
        const float cut = h / 4;
        const float alpha = ImGui::GetStyle().Alpha;
        for (const ImVec2 v : {p, ImVec2{end.x, p.y}, ImVec2{end.x, end.y - cut}, ImVec2{end.x - cut, end.y},
                               ImVec2{p.x, end.y}})
            d->PathLineTo(v);
        d->PathFillConvex(ui::with_alpha(bg, alpha));
        fg = ui::with_alpha(fg, alpha);
    }
    else if (bg)
        d->AddRectFilled(p, end, bg, round);
    if (active && glyph)
    {
        const float edge = studio_px(2);
        d->AddRectFilled(p, end, t.accent_soft, round);
        d->AddRect({p.x + edge / 2, p.y + edge / 2}, {end.x - edge / 2, end.y - edge / 2}, t.accent, round, 0, edge);
    }
    if (active && style == SS::Tab)
        d->AddRectFilled({p.x, end.y - 2 * m.scale}, end, t.accent);
    if (active && style == SS::Card)
        d->AddRectFilled(p, {p.x + 2 * m.scale, end.y}, t.accent);
    float x = p.x + m.space_s;
    if (icon != SI::None)
    {
        // Icon-only buttons scale the glyph with the button (2/3 of its short side), never below the text-row size.
        const float size = *label ? 18 * m.scale : std::max(18 * m.scale, std::min(w, h) * 2 / 3);
        const ImU32 ink = glyph && glyph->color ? glyph->color : style == SS::Card && !active ? t.dim : fg;
        studio_icon(icon, {*label ? x + 9 * m.scale : p.x + w / 2, p.y + h / 2}, size, ink, glyph ? glyph->axes : nullptr);
        x += 24 * m.scale;
    }
    if (*label)
        studio_text({x, p.y}, end.x - x - m.space_s + 1, h, label, fg);
    if (variant)
        d->AddTriangleFilled({end.x - 9 * m.scale, end.y - 3 * m.scale}, {end.x - 3 * m.scale, end.y - 9 * m.scale},
                             {end.x - 3 * m.scale, end.y - 3 * m.scale}, ui::with_alpha(fg, .55f));
    if (hover && tip && studio_tip_adds(tip, label))
        ImGui::SetTooltip("%s", tip);
    return press;
}
// Tooltip for the last item: what it does, then the live key binding of the action when one is bound.
void studio_item_tip(std::string_view text, const char *action /* = nullptr */)
{
    if (text.empty() || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    std::string tip(text);
    if (action)
        if (const auto key = shortcut_label(action); !key.empty())
            tip += "\nShortcut: " + key;
    ImGui::SetTooltip("%s", tip.c_str());
}
// Headline commands (Build map, Build map & play): 5/4 of the row height and wider padding, centred on the row so the
// neutral controls beside them keep their line. Text keeps the body size.
float studio_action_height()
{
    return ui::met().control_h * 4 / 3;
}
float studio_action_width(const char *label, SI icon)
{
    ui::push_font_semibold();
    const float width = studio_width(label, icon) + studio_px(16);
    ui::pop_font();
    return width;
}
// row_y: window-local top of the neutral row the button sits on.
bool studio_action_button(const char *id, const char *label, SI icon, SS style, const char *tip, float row_y)
{
    const float h = studio_action_height();
    ImGui::SetCursorPosY(row_y - (h - ui::met().control_h) / 2);
    const float w = studio_action_width(label, icon);
    ui::push_font_semibold();
    const bool pressed = studio_button(id, label, icon, style, false, w, nullptr, h);
    ui::pop_font();
    studio_item_tip(tip ? tip : "");
    return pressed;
}
void studio_next(float width, float gap /* = 2 */)
{
    if (ImGui::GetItemRectMax().x + studio_px(gap) + width <=
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine(0, studio_px(gap));
}
void studio_pin(MapPanel panel, bool floating)
{
    auto &rt = layout_rt;
    if (studio_button("##pin", "", SI::Pin, SS::Flat, false, 0, floating ? "Dock" : "Float as card"))
    {
        const int i = int(panel);
        rt.pinned[i] = floating;
        rt.arrangement[i] = floating ? Arrangement::Docked : Arrangement::Floating;
        rt.cards_dirty = true;
        rt.rebuild_dock = true;
    }
}
void studio_material_preview(ID3D11Device *device, const std::string &path, ImVec2 p, float side)
{
    auto *draw = ImGui::GetWindowDrawList();
    const ImVec2 end{p.x + side, p.y + side};
    ui::tile_backdrop(draw, p, end, ui::met().radius_m);
    if (path.empty())
        return;
    // Lit render through the material's own game shader; the shelf texture (or tool image) shows until it is ready.
    const auto lit = map_material_thumbnail(path, {}, side);
    if (void *texture = lit.texture ? lit.texture : static_cast<void *>(map_material_shelf_preview(device, path)))
    {
        draw->AddImageRounded((ImTextureID)(intptr_t)texture, p, end, {0, 0}, {1, 1}, IM_COL32_WHITE,
                              ui::met().radius_m);
    }
    else
        studio_icon(SI::Paint, {p.x + side / 2, p.y + side / 2}, side * .4f, ui::tok().dim);
}
