// Inspector notes for the object, entity, light and model inspectors. Included inside map_editor.cpp before the
// inspectors. A note shows one short dim line; the full explanation moves into its tooltip so panels stay readable.
void inspector_note(const char *line, const char *detail /* = nullptr */)
{
    ImGui::TextDisabled("%s", line);
    if (detail && *detail && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.f);
        ImGui::TextUnformatted(detail);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
// Draws a key label in a left column and places the cursor for a full-width value field on the same row. The label
// column scales with the font and pane width; a clipped key shows in full on hover.
// Returns whether the label is hovered; with own_tooltip the caller draws the tooltip instead.
bool inspector_label(const char *key, bool own_tooltip /* = false */)
{
    const float avail = ImGui::GetContentRegionAvail().x;
    const float column = std::min(ImGui::GetFontSize() * 8.f, avail * .42f);
    const auto start = ImGui::GetCursorScreenPos();
    ImGui::AlignTextToFramePadding();
    const auto size = ImGui::CalcTextSize(key);
    const ImVec2 end{start.x + column - ImGui::GetStyle().ItemSpacing.x, start.y + ImGui::GetFrameHeight()};
    ImGui::Dummy({column - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight()});
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {start.x, start.y + ImGui::GetStyle().FramePadding.y},
                              end, end.x, key, nullptr, &size);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    if (!own_tooltip && hovered && size.x > end.x - start.x)
        ImGui::SetTooltip("%s", key);
    ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x);
    return hovered;
}
// Attaches a wrapped tooltip to the previous item.
void inspector_tip(const char *detail)
{
    if (detail && *detail && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.f);
        ImGui::TextUnformatted(detail);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
