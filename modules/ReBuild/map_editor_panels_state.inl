
bool shared_tools(const map_layout::Preset &p)
{
    return p.at(MapPanel::Content).slot == Slot::Left && p.at(MapPanel::Place).slot == Slot::Left;
}
/* Legacy right column index of a property tab: 0 Materials, 1 Surface, 2 Authoring, 3 Build, 4 View, 5 NavMesh, 6
 * Models, 7 Assets, 8 Triggers. */
int legacy_right_tab(PropTab t)
{
    switch (t)
    {
    case PropTab::Material:
        return 0;
    case PropTab::Surface:
        return 1;
    case PropTab::Terrain:
    case PropTab::Authoring:
        return 2;
    case PropTab::Build:
        return 3;
    case PropTab::View:
    case PropTab::Lighting:
        return 4;
    case PropTab::NavMesh:
        return 5;
    case PropTab::Models:
        return 6;
    case PropTab::Assets:
        return 7;
    case PropTab::Triggers:
        return 8;
    default:
        return -1;
    }
}
PropTab prop_tab_from_legacy(int tab)
{
    constexpr PropTab map[] = {PropTab::Material, PropTab::Surface, PropTab::Authoring, PropTab::Build,   PropTab::View,
                               PropTab::NavMesh,  PropTab::Models,  PropTab::Assets,    PropTab::Triggers};
    return tab >= 0 && tab < 9 ? map[tab] : PropTab::Object;
}
bool content_prop_tab(PropTab t)
{
    return t == PropTab::Material || t == PropTab::Assets || t == PropTab::Models;
}
void focus_panel(State &, MapPanel panel)
{
    auto &rt = layout_rt;
    const int i = int(panel);
    if (i < 0 || i >= map_layout::panel_count)
        return;
    rt.hide_all = false;
    if (rt.arrangement[std::size_t(i)] == Arrangement::Hidden)
    {
        rt.arrangement[std::size_t(i)] = Arrangement::Docked;
        rt.rebuild_dock = true;
    }
    if (map_layout::active_preset().at(panel).slot == Slot::Bottom)
        rt.drawer = panel;
    rt.slot_hidden[std::size_t(map_layout::active_preset().at(panel).slot)] = false;
    rt.focus_request = i;
}
bool authoring_tab(PropTab t)
{
    return t == PropTab::Terrain || t == PropTab::Authoring || t == PropTab::Tool || t == PropTab::NavMesh ||
           t == PropTab::Triggers;
}
/* Apply a property tab to the docked panels only (no legacy request). */
void show_prop_tab(State &s, PropTab t)
{
    auto &rt = layout_rt;
    if (t == PropTab::Build)
    {
        focus_panel(s, MapPanel::Build);
        return;
    }
    if (authoring_tab(t))
    {
        if (t == PropTab::Terrain)
            s.authoring_page = 0;
        rt.tool_tab = t == PropTab::Terrain ? PropTab::Authoring : t;
        rt.tool_request = true;
        if (rt.place_open < 0)
            rt.place_open = -2;
        focus_panel(s, MapPanel::Place);
        return;
    }
    if (content_prop_tab(t))
    {
        rt.content_tab = t == PropTab::Assets ? 0 : t == PropTab::Material ? 1 : 2;
        rt.content_request = rt.content_tab;
        if (map_layout::active_preset().at(MapPanel::Content).slot == Slot::Bottom)
        {
            rt.expanded = true;
            rt.shelf_type = t == PropTab::Models ? 1 : 0;
            rt.rebuild_dock = true;
        }
        focus_panel(s, MapPanel::Content);
        return;
    }
    rt.prop_tab = t;
    focus_panel(s, MapPanel::Properties);
}
void focus_prop_tab(State &s, PropTab t)
{
    show_prop_tab(s, t);
    if (const int legacy = legacy_right_tab(t); legacy >= 0)
        s.right_tab = legacy;
    else if (t == PropTab::Object)
        s.inspector_tab = 0;
}
/* The tool or property page each workspace tab is about; switching opens and focuses it in every layout. */
PropTab workspace_subject(map_layout::Workspace w)
{
    using W = map_layout::Workspace;
    switch (w)
    {
    case W::Terrain:
        return PropTab::Terrain;
    case W::Gameplay:
        return PropTab::Triggers;
    case W::Lighting:
        return PropTab::Lighting;
    case W::Build:
        return PropTab::Build;
    default:
        return PropTab::Tool;
    }
}
/* Every workspace switch (toolbar tabs, Workspace menu, palette) goes through here. The subject is shown now and
   again once the dock has applied the workspace preset, which resets panel arrangement. */
void switch_workspace(State &s, map_layout::Workspace w)
{
    map_layout::set_workspace(w);
    focus_prop_tab(s, workspace_subject(map_layout::active_workspace()));
    layout_rt.workspace_focus = int(map_layout::active_workspace());
}
