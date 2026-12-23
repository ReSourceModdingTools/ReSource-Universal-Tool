// Terrain tool tiles: every terrain tool in the shared registry with its icon, name, shortcut and
// description. The active tool's usage line is the Terrain panel hint.
std::vector<const ToolDef *> terrain_tools()
{
    std::vector<const ToolDef *> tools;
    for (const auto &t : tool_registry())
        if (t.strip == ToolDef::Terrain || t.panel == PropTab::Terrain)
            tools.push_back(&t);
    return tools;
}
void terrain_tool_hint(State &s)
{
    const auto *active = active_tool(s);
    const bool terrain =
        active && (active->strip == ToolDef::Terrain || active->panel == PropTab::Terrain) && active->usage;
    tool_kit::hint(terrain ? active->usage(s).c_str() : "Pick a brush, then drag on the terrain.");
}
void terrain_tool_tiles(State &s)
{
    const auto tools = terrain_tools();
    std::vector<const char *> names;
    names.reserve(tools.size());
    for (const auto *t : tools)
        names.push_back(t->name.c_str());
    const float edge = tool_tile_edge(names);
    const int columns = tool_kit::tile_columns(edge);
    int column = 0;
    for (const auto *t : tools)
    {
        if (column++ % columns)
            ImGui::SameLine();
        // Usage lives in the tile tooltip so the panel shows controls, not instructions.
        // The tile is captioned with the name, so the tooltip holds only what the name does not say.
        auto tooltip = studio_tip_adds(t->description, t->name) ? t->description : std::string();
        if (const auto key = t->action.empty() ? std::string{} : shortcut_label(t->action); !key.empty())
            tooltip += "\nShortcut " + key;
        if (t->usage)
            tooltip += "\n" + t->usage(s);
        if (tool_tile(t->action.empty() ? t->name.c_str() : t->action.c_str(), t->icon, t->palette_icon,
                      t->name.c_str(), t->active && t->active(s), tooltip, edge))
            invoke_tool(s, *t);
    }
}
