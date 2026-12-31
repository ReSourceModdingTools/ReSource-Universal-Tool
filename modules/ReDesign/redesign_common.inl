/* What the 3 pages of ReDesign share besides their look and tabs. Included inside rsr::universal_internal by the
   translation unit of each page. */
// The reason why the button just drawn is off, else what it does.
inline void redesign_tip(bool on, const char *off, const char *does = nullptr)
{
    if (const char *said = on ? does : off; said && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", said);
}
