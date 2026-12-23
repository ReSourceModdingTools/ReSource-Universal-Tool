// Outlines of the world RUI panels and VGUI screens in the viewport (rsr/map_world_rui.hpp). Included inside map_editor_detail by
// map_editor_viewport.cpp. Only the surface is drawn: the viewport has no RUI renderer, so the panel names its RUI
// instead of showing its content.
struct WorldRuiOutlines
{
    const void *owner{};
    std::uint64_t revision{};
    std::vector<std::pair<ObjectId, WorldRuiShape>> shapes;
};
void draw_world_ruis(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    static WorldRuiOutlines cache; // UI thread
    if (cache.owner != &s || cache.revision != s.editor.revision())
    {
        cache = {&s, s.editor.revision(), {}};
        for (const auto &e : s.editor.document().entities)
            if (WorldRuiShape shape; world_rui_shape(e, shape))
                cache.shapes.emplace_back(e.id, std::move(shape));
    }
    if (cache.shapes.empty())
        return;
    const auto &t = ui::tok();
    const auto &chosen = s.editor.selection();
    const double limit = s.effects.marker_distance;
    const float line = studio_px(1.5f);
    for (const auto &[id, shape] : cache.shapes)
    {
        const bool selected = std::find(chosen.begin(), chosen.end(), id) != chosen.end();
        if (!selected && limit > 0 && length(shape.center - s.camera.eye) > limit)
            continue;
        const ImU32 color = selected ? t.accent : t.dim;
        ImVec2 low{FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX};
        bool whole = true;
        for (std::size_t i = 0; i < shape.outline.size(); ++i)
        {
            ImVec2 a, b;
            if (!project(s.camera, shape.outline[i], origin, size, a) ||
                !project(s.camera, shape.outline[(i + 1) % shape.outline.size()], origin, size, b))
            {
                whole = false;
                continue;
            }
            draw->AddLine(a, b, color, line);
            low = {(std::min)(low.x, a.x), (std::min)(low.y, a.y)};
            high = {(std::max)(high.x, a.x), (std::max)(high.y, a.y)};
        }
        ImVec2 at, to;
        if (!project(s.camera, shape.center, origin, size, at))
            continue;
        if (length(shape.move) > 0 && project(s.camera, shape.center + shape.move, origin, size, to))
            draw->AddLine(at, to, color, line);
        // The name only where it fits inside the panel.
        const auto text = ImGui::CalcTextSize(shape.asset.c_str());
        if (whole && high.x - low.x > text.x && high.y - low.y > text.y)
            draw->AddText({at.x - text.x * .5f, at.y - text.y * .5f}, color, shape.asset.c_str());
    }
}
