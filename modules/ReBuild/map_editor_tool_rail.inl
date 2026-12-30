// The labelled tool rail at the left edge (Studio layout): 1 row per tool, each opens its own pane in the left dock.
// Included by map_editor_dock.inl. A row without open() asks the Place pane for its category and tool.
namespace
{
template <AuthoringMode Mode> bool rail_authoring(const State &s)
{
    return s.authoring == Mode;
}
// Tool pages of the Place pane: numbers are the ones its cards pass to place_page.
template <int Page> bool rail_page(const State &s)
{
    return s.authoring == AuthoringMode::None && s.authoring_page == Page;
}
template <PropTab Tab> bool rail_tab(const State &s)
{
    return s.authoring == AuthoringMode::None && !s.authoring_page && !s.material_paint_mode && !s.paint_mode &&
           !s.sculpt_mode && layout_rt.tool_tab == Tab;
}
void rail_open_paint(State &s)
{
    reset_element_mode(s);
    paint_mode(s, true);
    focus_prop_tab(s, PropTab::Material);
}
void rail_open_scatter(State &s)
{
    layout_rt.place_request = {"Props", "Vegetation"};
    layout_rt.scatter_request = true;
    focus_panel(s, MapPanel::Place);
}
void rail_open_paths(State &s)
{
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = path_tools::page;
    focus_prop_tab(s, PropTab::Authoring);
}
void rail_open_displacement(State &s)
{
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = 0;
    s.show_primitives = false;
    displacement_from_face(s);
}
const RailTool rail_tools[] = {
    {"Shape", "Add shape", SI::Geometry, "Solid blocks and shapes that make up the world", "Geometry", nullptr, true},
    {"Surface", "Paint", SI::Paint, "Click a face to give it the current material", nullptr, nullptr, false,
     [](const State &s) { return s.paint_mode; }, rail_open_paint},
    {"Surface", "Blend paint", SI::BlendPaint, "Paint and blend materials on terrain", "Paint", "Paint materials", true,
     [](const State &s) { return s.material_paint_mode; }},
    {"Surface", "Decal", SI::Decal, "Images stuck onto surfaces", "Decals", "Decal", true,
     rail_authoring<AuthoringMode::Decal>},
    {"Landscape", "Terrain", SI::Sculpt, "Sculpted ground", "Terrain", "Terrain brush", true,
     [](const State &s) { return s.authoring == AuthoringMode::TerrainPaint || s.sculpt_mode; }},
    {"Landscape", "Displacement", SI::BuildUp, "Turns a brush face into ground you can sculpt", nullptr, nullptr, false,
     [](const State &s) {
         return rail_tab<PropTab::Tool>(s) && s.show_displacements && !s.show_primitives;
     },
     rail_open_displacement},
    {"Landscape", "Vegetation", SI::Vegetation, "Paints the models you pick where you drag", "Props", "Vegetation",
     false, rail_authoring<AuthoringMode::Vegetation>},
    {"Landscape", "Scatter", SI::Scatter, "Fills an area with the Vegetation tool's models", "Props", "Vegetation",
     false, rail_authoring<AuthoringMode::Vegetation>, rail_open_scatter},
    {"Landscape", "Water", SI::Water, "Water volumes", "Water", "Water volume", true,
     rail_authoring<AuthoringMode::Water>},
    {"Landscape", "Skybox", SI::Sky, "The sky around the map", "Sky", "Skybox", true, rail_page<2>},
    {"Place", "Model", SI::Prop, "Models that decorate the map", "Props", nullptr, true},
    {"Place", "Structure Templates", SI::Generators, "Buildings, towers, fences, bridges and stairs made from settings", nullptr,
     nullptr, false, [](const State &s) { return rail_page<brush_presets::page>(s) && s.presets.editing; },
     [](State &s) { brush_presets::open(s, brush_presets::Building); }},
    {"Place", "Entity", SI::Entity, "Things with behaviour, placed as points or volumes", "Entities", nullptr, true},
    {"Place", "Scripts", SI::Comment, "The map's own scripts, and entities that scripts use", "Scripts", nullptr, true},
    {"Place", "Script props", SI::Objects, "Models that scripts and players can move, open or use", "Script props",
     nullptr, true},
    {"Place", "Physics and movers", SI::Move, "Things that move, turn or fall", "Physics and movers", nullptr, true},
    {"Place", "Spawn", SI::Spawn, "Where players and others are meant to appear", "Spawns", nullptr, true},
    {"Place", "Trigger", SI::Trigger, "Invisible volumes that react to touch", "Triggers", "Trigger volume", true,
     rail_tab<PropTab::Triggers>},
    {"Place", "Zipline", SI::Zipline, "Cables to ride", "Ziplines", "Zipline", true, rail_page<1>},
    {"Place", "Light", SI::Light, "Lights, sun and probes", "Lighting", nullptr, true},
    {"Place", "Particles", SI::Particles, "Effects such as smoke or sparks", "Entities", "Particles", false,
     rail_authoring<AuthoringMode::Particles>},
    {"Place", "Sound", SI::Sound, "Points that play sound", "Entities", "Audio entities", false, rail_page<4>},
    {"Place", "NPC nodes", SI::Npc, "NPCs, spawn points, AI points and cover", "NPCs", "NPCs", true, rail_page<3>},
    {"Place", "Paths", SI::Path, "Routes that movers and NPCs follow", nullptr, nullptr, false,
     rail_page<path_tools::page>, rail_open_paths},
    {"Place", "NavMesh", SI::Nav, "The ground NPCs can walk on", "NavMesh", "Generation", true,
     rail_tab<PropTab::NavMesh>},
    {nullptr, "Presets", SI::Presets, "Saved and built-in presets", nullptr, nullptr, false,
     [](const State &s) { return rail_page<brush_presets::page>(s) || rail_page<preset_pool::page>(s); },
     [](State &s) { brush_presets::open(s); }},
    {nullptr, "Problems", SI::Problems, "Missing assets and build messages", nullptr, nullptr, false, nullptr,
     [](State &s) { focus_panel(s, MapPanel::Problems); }, MapPanel::Problems},
    {nullptr, "Log", SI::Log, "What the editor did", nullptr, nullptr, false, nullptr,
     [](State &s) { focus_panel(s, MapPanel::Log); }, MapPanel::Log},
};
bool rail_panel_open(MapPanel panel)
{
    const auto *w = ImGui::FindWindowByName(map_layout::panel_info(panel).window);
    return !layout_rt.slot_hidden[std::size_t(map_layout::active_preset().at(panel).slot)] && w && w->DockIsActive &&
           w->DockNode && w->DockNode->TabBar && w->DockNode->TabBar->SelectedTabId == w->TabId;
}
const RailTool *rail_tool_current(const State &s)
{
    const auto &rt = layout_rt;
    if (rt.place_request.category && rt.rail_pick)
        return rt.rail_pick; // clicked, the pane takes it over when it draws
    if (const auto *armed = tool_rail_armed(s))
        return armed;
    for (const auto &tool : rail_tools)
        if (tool.main && tool.category == std::string_view(rt.place_category_name))
            return &tool;
    return nullptr;
}
} // namespace
bool tool_rail_shown()
{
    const auto &rt = layout_rt;
    const auto &preset = map_layout::active_preset();
    return !rt.hide_all && preset.at(MapPanel::ActivityBar).slot == Slot::Rail &&
           rt.arrangement[std::size_t(MapPanel::ActivityBar)] == Arrangement::Docked &&
           !rt.slot_hidden[std::size_t(Slot::Rail)] && preset.at(MapPanel::Place).arrangement == Arrangement::Docked;
}
const RailTool *tool_rail_armed(const State &s)
{
    // Rows that share a tool (Vegetation and Scatter) keep the one that was clicked.
    if (const auto *pick = layout_rt.rail_pick; pick && pick->armed && pick->armed(s))
        return pick;
    for (const auto &tool : rail_tools)
        if (tool.armed && tool.armed(s))
            return &tool;
    return nullptr;
}
float tool_rail_width(bool labels)
{
    const float pad = studio_px(12);
    if (!labels)
        return ui::met().button_h + pad;
    ui::push_font_semibold();
    float width = 0;
    for (const auto &tool : rail_tools)
        width = std::max(width, studio_width(tool.label, tool.icon));
    ui::pop_font();
    return width + ImGui::GetStyle().ScrollbarSize + pad;
}
void draw_tool_rail(State &s)
{
    auto &rt = layout_rt;
    const auto &m = ui::met();
    const bool labels = ImGui::GetContentRegionAvail().x >= (tool_rail_width(true) + tool_rail_width(false)) / 2;
    // 1 row is lit: the one whose pane is on show. Problems and Log cover the pane of the tool behind them.
    const bool covered = std::any_of(std::begin(rail_tools), std::end(rail_tools), [](const RailTool &tool) {
        return tool.panel != MapPanel::Viewport && rail_panel_open(tool.panel) &&
               map_layout::active_preset().at(tool.panel).slot == map_layout::active_preset().at(MapPanel::Place).slot;
    });
    const auto *current = covered ? nullptr : rail_tool_current(s);
    static const RailTool *shown = nullptr;
    const bool moved = std::exchange(shown, current) != current;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(1)});
    auto row = [&](const RailTool &tool) {
        const bool active = tool.panel != MapPanel::Viewport ? rail_panel_open(tool.panel) : &tool == current;
        const std::string tip = labels ? tool.tip : std::string(tool.label) + "\n" + tool.tip;
        if (active)
            ui::push_font_semibold();
        const bool pressed = studio_button(tool.label, labels ? tool.label : "", tool.icon, SS::Rail, active,
                                           ImGui::GetContentRegionAvail().x, tip.c_str(), m.control_h);
        if (active)
            ui::pop_font();
        if (tool.main && tool.category)
            RSR_TUT_CONTROL_N("rebuild.create.category.", tool.category);
        if (active && moved)
            ImGui::SetScrollHereY(.5f);
        if (!pressed)
            return;
        rt.scatter_request = false;
        if (tool.panel == MapPanel::Viewport)
            rt.rail_pick = &tool;
        if (tool.open)
            tool.open(s);
        else
        {
            rt.place_request = {tool.category, tool.tool};
            focus_panel(s, MapPanel::Place);
        }
    };
    int fixed = 0;
    for (const auto &tool : rail_tools)
        fixed += !tool.group;
    const float foot = float(fixed) * (m.control_h + ImGui::GetStyle().ItemSpacing.y) + m.space_s;
    if (ImGui::BeginChild("tools", {0, std::max(m.control_h, ImGui::GetContentRegionAvail().y - foot)}))
    {
        const char *group = nullptr;
        for (const auto &tool : rail_tools)
        {
            if (!tool.group)
                continue;
            if (!group || std::string_view(group) != tool.group)
            {
                if (group)
                    ImGui::Dummy({0, m.space_xs});
                group = tool.group;
                if (labels)
                {
                    ui::push_font_small();
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + m.space_s);
                    ImGui::TextDisabled("%s", group);
                    ui::pop_font();
                }
            }
            row(tool);
        }
    }
    ImGui::EndChild();
    ImGui::Separator();
    for (const auto &tool : rail_tools)
        if (!tool.group)
            row(tool);
    ImGui::PopStyleVar();
}
// Title strip of the pane a rail row opened. Its x hides the pane; any row shows it again.
void draw_tool_pane_header(State &s)
{
    const auto &m = ui::met();
    const auto &brand = ui::brand_tok();
    const auto *tool = rail_tool_current(s);
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = m.control_h;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, brand.bone, m.radius_s);
    ui::push_font_semibold();
    studio_text({p.x + m.space_s, p.y}, std::max(1.f, w - h - m.space_s), h, tool ? tool->label : "Place", brand.ink);
    ui::pop_font();
    ImGui::SetCursorScreenPos({p.x + std::max(0.f, w - h), p.y});
    if (ImGui::InvisibleButton("##hide-pane", {h, h}))
        layout_rt.slot_hidden[std::size_t(Slot::Left)] = true;
    if (ImGui::IsItemHovered())
    {
        d->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui::with_alpha(brand.ink, .15f), m.radius_s);
        ImGui::SetTooltip("Hide this pane. Any tool on the left shows it again.");
    }
    ui::draw_icon(d, ui::Icon::Close, {p.x + w - h / 2, p.y + h / 2}, h / 2, brand.ink);
    ImGui::SetCursorScreenPos({p.x, p.y + h + m.space_xs});
}
