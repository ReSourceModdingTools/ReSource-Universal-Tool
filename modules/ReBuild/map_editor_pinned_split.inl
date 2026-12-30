// Pick-then-configure panels (models, presets, any list whose pick is configured by settings above it): the settings
// come first and the pick list follows in the same scrolling region, so the whole pane has exactly 1 vertical scrollbar
// at any height and nothing is clipped. Lists inside it clip their rows against this region (ImGuiListClipper in the
// current window) instead of opening scrolling children of their own, so long lists stay fast.
// The scrollbar's column is always kept: tiles and previews size themselves by the width, so a bar that came and went
// with the content height would change that height again and the pane would flip between both sizes every frame.
template <class Settings, class List> void scroll_pane(const char *id, Settings &&settings, List &&list)
{
    ImGui::PushID(id);
    // One group: the region stays in the caller's column when it follows a SameLine (a rail on its left), instead of
    // wrapping to the window's left edge below that neighbour.
    ImGui::BeginGroup();
    if (ImGui::BeginChild("scroll", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_AlwaysVerticalScrollbar))
    {
        settings();
        ImGui::Separator();
        list();
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::PopID();
}
