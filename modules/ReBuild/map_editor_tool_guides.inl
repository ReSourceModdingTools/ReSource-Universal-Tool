// Tool guide card: a before and after drawing, what the tool does and how to use it, for the tool or brush in hand.
// Included in map_editor_viewport.cpp after the tool registry (map_editor_tools.inl). A tool without a drawing of its
// own still gets its registry description and usage, so every tool that reaches a pane explains itself.
struct ToolGuide
{
    const char *key; // tool registry action, or a name of tool_guide_key for tools whose brush has modes
    const char *what;
    // Each sentence stands alone. {action} is replaced by its shortcut; a sentence whose shortcut is unbound is left out.
    const char *how;
    // Drawings on a 220 x 122 field: before lies in x 0 to 100, after in x 110 to 220. Strokes are separated by |; the
    // first letter is the ink (guide_stroke), the rest a path: M L H V Q Z as in SVG (small letters are relative) and
    // O cx cy rx ry for an ellipse.
    const char *before, *after;
};
constexpr ToolGuide tool_guides[] = {
    {"terrain_tool.sculpt", "Raise or lower the ground",
     "Drag to raise. Hold {brush.invert} to lower. {terrain.smaller} and {terrain.larger} change the size.", "bM8 84h84",
     "gM118 84q22 0 30-28t24-2 30 30z|hM160 36V14M155 20l5-6 5 6"},
    {"terrain_tool.build", "Grow the ground outward",
     "Drag over ground, cliffs or overhangs. Hold {brush.invert} to carve in. {terrain.smaller} and {terrain.larger} "
     "change the size.",
     "bM8 84h30V48h26v36h28",
     "gM118 78h26V38h38v40h20v6h-84z|dM148 84V48h26v36|hM138 58h-14M129 53l-5 5 5 5M188 58h14M197 53l5 5-5 5M163 32V16M158 "
     "21l5-5 5 5"},
    {"terrain_tool.smooth", "Soften bumps and sharp edges", "Drag over rough ground. Each pass softens it more.",
     "bM8 84l10-24 10 18 12-34 12 32 12-22 12 20 16-6", "gM118 84q20-24 42-24t42 24z"},
    {"terrain_tool.flatten", "Level the ground to 1 height",
     "Drag to pull everything level. Hills go down and holes fill up.", "bM8 84q14-44 30-40t20 34 34 6",
     "gM118 84V62h84v22z|hM132 34v18M127 47l5 5 5-5M188 96V78M183 83l5-5 5 5"},
    {"terrain_tool.erode", "Wear steep slopes down", "Drag over slopes. Soil moves downhill and fills the hollows.",
     "bM8 84L50 26l42 58z",
     "gM118 84q14-6 20-22 6-4 10-14 8-12 12-8 6 2 10 16 6 4 10 14 8 10 22 14z|hM146 16l-4 10M160 12l-4 10M174 16l-4 10"},
    {"terrain_tool.noise", "Add natural bumps", "Drag to add uneven bumps. Size and Detail set the look, Seed the pattern.",
     "bM8 74h84", "gM118 84V70l6-8 6 10 8-22 7 16 8-10 7 14 8-26 8 20 7-10 7 14 6-6 6 8v14z"},
    {"terrain_tool.terrace", "Cut the ground into steps", "Drag over a slope. Step sets how tall each level is.",
     "bM8 84L92 30", "gM118 84V74h18V62h18V50h18V38h30v46z"},
    {"terrain_tool.add_tile", "Add more terrain", "Set the size and spacing, then press Add tile.",
     "bM8 70l28-14 28 14-28 14z|dM36 56l28-14 28 14-28 14z",
     "bM118 70l28-14 28 14-28 14z|gM146 56l28-14 28 14-28 14z"},
    {"tool.terrain", "Draw new ground",
     "Drag to lay ground with the material. On terrain that is already there it blends the material in.",
     "dM8 80l42-22 42 22-42 22z", "dM118 80l42-22 42 22-42 22z|2M132 80q4-13 26-13t30 11-20 13-36-11z|cM184 56l4 4-10 12-4-4zM173 "
                                  "69l5 5q-2 5-10 6 2-3 1-6z"},
    {"blend.paint", "Blend a material into the ground",
     "Drag to paint. Hold {brush.invert} to erase. Soft edge mixes it with what is there.", "1M8 80l42-22 42 22-42 22z",
     "1M118 80l42-22 42 22-42 22z|3O160 80 30 14|2O160 80 19 9|cM184 52l4 4-10 12-4-4zM173 65l5 5q-2 5-10 6 2-3 1-6z"},
    {"blend.erase", "Take a material away", "Drag to remove the chosen material. The others fill the space.",
     "1M8 80l42-22 42 22-42 22z|2O50 80 28 13", "1M118 80l42-22 42 22-42 22z|2M132 80q2-13 28-13v26q-26 0-28-13z|DO174 80 16 9"},
    {"blend.smooth", "Soften where materials meet", "Drag along a hard edge between 2 materials.",
     "1M8 80l42-22v44z|2M50 58l42 22-42 22z", "1M118 80l42-22v44z|2M160 58l42 22-42 22z|3M150 63l10-5 12 6v32l-12 6-10-5z"},
    {"decal", "Stick an image onto a surface",
     "Click a surface to place it at this size, or drag to size it. It wraps over the shape below.",
     "bM10 84h34l14-26h34", "bM120 84h34l14-26h34|gM132 80h20l14-26h22v5h-19l-14 26h-23z|hO132 80 3 3|hO188 54 3 3"},
    {"vegetation", "Paint trees and rocks",
     "Drag over the ground. Models are picked at random from your list. {terrain.smaller} and {terrain.larger} change the "
     "size.",
     "bM10 88l40-16 40 16-40 16z",
     "bM120 88l40-16 40 16-40 16z|gM142 57l9 13h-4l6 10h-22l6-10h-4zM142 80v5M160 46l11 16h-5l8 12h-28l8-12h-5zM160 74v6M180 "
     "59l10 14h-5l7 11h-24l7-11h-5zM180 84v6|DO160 86 38 13"},
    {"scatter", "Fill an area with models",
     "Set the area, press Preview fill, then Create static props. Every model gets its own turn and size.",
     "DO50 80 38 13",
     "DO160 80 38 13|gM134 73h14v13h-14zM134 73l14 13M155 65h12v11h-12zM155 65l12 11M170 78h16v14h-16zM170 78l16 14"},
    {"particles", "Place smoke, fire, sparks and more", "Choose an effect, then click where it goes.",
     "bM10 88l40-16 40 16-40 16z|cM50 84l13 8-6 2-3 6z",
     "bM120 88l40-16 40 16-40 16z|gO160 74 7 7|gO168 56 10 10|gO156 34 13 13"},
    {"modal.extrude", "Pull a face out or push it in",
     "Drag away from the face to pull it out, or type a distance. {modal.confirm} applies it. {modal.cancel} cancels.",
     "bM20 86V58h60v28z|hM20 58h60", "gM130 86V34h60v52z|hM130 34h60|hM160 54V40M155 45l5-5 5 5"},
    {"modal.inset", "Make a smaller face inside a face",
     "Drag to set the width of the border, or type it. {modal.confirm} applies it. {modal.cancel} cancels.",
     "bM20 30h60v56h-60z", "gM130 30h60v56h-60z|hM143 43h34v30h-34z"},
    {"modal.bevel", "Cut an edge or corner off",
     "Drag to set how much is cut, or type it. {modal.confirm} applies it. {modal.cancel} cancels.",
     "bM20 86V34h60v52z|hO80 34 4 4", "gM130 86V34h40l20 20v32z|hM170 34l20 20"},
    {"water", "Fill an area with water", "Drag on the map to draw it. Depth sets how far down it goes.",
     "bM8 50h16l10 38h32l10-38h16", "wM138 62q6-5 11 0t11 0 11 0 11 0l-6 26h-32z|bM118 50h16l10 38h32l10-38h16"},
};
void guide_stroke(ImDrawList *draw, char ink, std::vector<ImVec2> &points, bool closed, float unit)
{
    const auto &t = ui::tok();
    // The 2 ground materials of the drawings: soil and grass.
    constexpr ImU32 soil = IM_COL32(138, 122, 92, 255), grass = IM_COL32(95, 174, 82, 255), water = IM_COL32(79, 156, 216, 255);
    ImU32 line = 0, fill = 0;
    bool dashed = false;
    switch (ink)
    {
    case 'g': // what the tool made
        line = t.accent, fill = ui::with_alpha(t.accent, .25f);
        break;
    case 'h': // the pull or click
        line = t.text;
        break;
    case 'D': // reach of the brush
        line = t.text, dashed = true;
        break;
    case 'd': // where something was or will be
        line = t.dim, dashed = true;
        break;
    case 'c': // brush or pointer
        fill = t.text;
        break;
    case 'w':
        line = water, fill = ui::with_alpha(water, .35f);
        break;
    case '1':
        fill = soil;
        break;
    case '2':
        fill = grass;
        break;
    case '3':
        fill = ui::with_alpha(grass, .5f);
        break;
    default: // the surface before the tool
        line = t.dim;
        break;
    }
    const float width = std::max(1.f, 1.5f * unit);
    if (points.size() > 1 && points.front().x == points.back().x && points.front().y == points.back().y)
        points.pop_back();
    if (fill && closed && points.size() > 2)
    {
        float area = 0; // filled shapes need clockwise points for their smooth edge
        for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++)
            area += points[j].x * points[i].y - points[i].x * points[j].y;
        if (area < 0)
            std::reverse(points.begin(), points.end());
        draw->AddConcavePolyFilled(points.data(), int(points.size()), fill);
    }
    if (line && !dashed && points.size() > 1)
        draw->AddPolyline(points.data(), int(points.size()), line, closed ? ImDrawFlags_Closed : 0, width);
    if (line && dashed)
    {
        const float dash = 4 * unit, period = 7 * unit;
        float walked = 0;
        for (std::size_t i = closed ? 0 : 1; i < points.size(); ++i)
        {
            const ImVec2 a = points[i ? i - 1 : points.size() - 1], b = points[i];
            const float length = std::hypot(b.x - a.x, b.y - a.y);
            for (float at = 0; at < length;)
            {
                const float phase = std::fmod(walked + at, period), run = phase < dash ? dash - phase : period - phase,
                            end = std::min(length, at + std::max(run, unit * .01f));
                if (phase < dash)
                    draw->AddLine({a.x + (b.x - a.x) * at / length, a.y + (b.y - a.y) * at / length},
                                  {a.x + (b.x - a.x) * end / length, a.y + (b.y - a.y) * end / length}, line, width);
                at = end;
            }
            walked += length;
        }
    }
    points.clear();
}
void guide_drawing(ImDrawList *draw, ImVec2 origin, float unit, const char *art)
{
    std::vector<ImVec2> points;
    while (*art)
    {
        const char ink = *art++;
        ImVec2 at{}, start{}, control{};
        char command = 0;
        const auto place = [&](ImVec2 p) { return ImVec2{origin.x + p.x * unit, origin.y + p.y * unit}; };
        const auto number = [&] {
            while (*art == ' ' || *art == ',')
                ++art;
            char *end = nullptr;
            const float value = std::strtof(art, &end);
            art = end == art && *art ? art + 1 : end; // a character that is no number is stepped over
            return value;
        };
        while (*art && *art != '|')
        {
            if (*art == ' ' || *art == ',')
            {
                ++art;
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(*art)))
                command = *art++;
            const bool relative = std::islower(static_cast<unsigned char>(command));
            const ImVec2 base = relative ? at : ImVec2{};
            const auto point = [&] {
                const float x = number(), y = number();
                return ImVec2{base.x + x, base.y + y};
            };
            const char kind = char(std::toupper(static_cast<unsigned char>(command)));
            if (kind == 'Z')
            {
                guide_stroke(draw, ink, points, true, unit);
                at = start;
                command = 0;
                continue;
            }
            if (kind == 'O')
            {
                const ImVec2 center = point(), radius{number(), 0};
                const float tall = number();
                constexpr int steps = 48;
                for (int i = 0; i < steps; ++i)
                {
                    const float turn = float(i) * 6.2831853f / steps;
                    points.push_back(place({center.x + std::cos(turn) * radius.x, center.y + std::sin(turn) * tall}));
                }
                guide_stroke(draw, ink, points, true, unit);
                continue;
            }
            if (kind == 'M')
            {
                guide_stroke(draw, ink, points, false, unit);
                at = start = control = point();
                points.push_back(place(at));
                command = relative ? 'l' : 'L';
                continue;
            }
            if (points.empty())
                points.push_back(place(at));
            if (kind == 'Q' || kind == 'T')
            {
                const ImVec2 from = at;
                control = kind == 'Q' ? point() : ImVec2{2 * at.x - control.x, 2 * at.y - control.y};
                at = point();
                constexpr int steps = 12;
                for (int i = 1; i <= steps; ++i)
                {
                    const float u = float(i) / steps, v = 1 - u;
                    points.push_back(place({v * v * from.x + 2 * v * u * control.x + u * u * at.x,
                                            v * v * from.y + 2 * v * u * control.y + u * u * at.y}));
                }
                continue;
            }
            if (kind == 'H')
                at.x = base.x + number();
            else if (kind == 'V')
                at.y = base.y + number();
            else
                at = point();
            control = at;
            points.push_back(place(at));
        }
        guide_stroke(draw, ink, points, false, unit);
        if (*art == '|')
            ++art;
    }
}
std::string guide_text(std::string_view how)
{
    std::string text;
    while (!how.empty())
    {
        const auto stop = how.find(". ");
        auto sentence = how.substr(0, stop == how.npos ? how.size() : stop + 1);
        how.remove_prefix(stop == how.npos ? how.size() : stop + 2);
        std::string line;
        bool bound = true;
        while (!sentence.empty())
        {
            const auto open = sentence.find('{'), close = open == sentence.npos ? open : sentence.find('}', open);
            if (close == sentence.npos)
            {
                line += sentence;
                break;
            }
            const auto key = shortcut_label(sentence.substr(open + 1, close - open - 1));
            bound &= !key.empty();
            line += sentence.substr(0, open);
            line += key;
            sentence.remove_prefix(close + 1);
        }
        if (bound)
            text += (text.empty() ? "" : " ") + line;
    }
    return text;
}
void tool_guide_card(const char *key, const char *what, const std::string &how, const std::string &shortcut,
                     const char *before, const char *after)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushID("tool-guide");
    ImGui::PushID(key);
    if (before && after)
    {
        constexpr float field_w = 220, field_h = 122, label_y = 105;
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), unit = std::min(width / field_w, m.scale * 1.5f);
        const ImVec2 lo = ImGui::GetCursorScreenPos(), size{width, field_h * unit};
        ImGui::Dummy(size);
        auto *draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(lo, {lo.x + size.x, lo.y + size.y}, t.raised, m.radius_s);
        const ImVec2 origin{lo.x + (width - field_w * unit) / 2, lo.y};
        guide_drawing(draw, origin, unit, before);
        guide_drawing(draw, origin, unit, "hM100 58h12M107 52l7 6-7 6");
        guide_drawing(draw, origin, unit, after);
        ui::push_font_small();
        for (const auto &[label, x] : {std::pair{"Before", 50.f}, std::pair{"After", 160.f}})
            draw->AddText({origin.x + x * unit - ImGui::CalcTextSize(label).x / 2,
                           std::min(lo.y + label_y * unit, lo.y + size.y - ImGui::GetTextLineHeight())},
                          t.dim, label);
        ui::pop_font();
    }
    ui::push_font_semibold();
    ImGui::TextWrapped("%s", what);
    ui::pop_font();
    if (!how.empty())
        tool_kit::hint(how.c_str());
    if (!shortcut.empty())
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Shortcut");
        ImGui::SameLine();
        ui::key_cap(shortcut.c_str());
    }
    ImGui::Spacing();
    ImGui::PopID();
    ImGui::PopID();
}
void tool_guide(const char *key, const char *action)
{
    for (const auto &guide : tool_guides)
        if (std::string_view(guide.key) == key)
        {
            tool_guide_card(key, guide.what, guide_text(guide.how), action && *action ? shortcut_label(action) : std::string(),
                            guide.before, guide.after);
            return;
        }
}
// The guide of the tool in hand; follows the selected brush and its mode.
void tool_guide(State &s)
{
    const auto *tool = active_tool(s);
    std::string key = tool ? tool->action : std::string();
    if (s.material_paint_mode)
        switch (s.material_brush.mode)
        {
        case TerrainMaterialPaintMode::Paint:
            key = "blend.paint";
            break;
        case TerrainMaterialPaintMode::Erase:
            key = "blend.erase";
            break;
        case TerrainMaterialPaintMode::Smooth:
            key = "blend.smooth";
            break;
        }
    else if (s.authoring == AuthoringMode::Decal)
        key = "decal";
    else if (s.authoring == AuthoringMode::Vegetation)
        key = "vegetation";
    else if (s.authoring == AuthoringMode::Particles)
        key = "particles";
    else if (s.authoring == AuthoringMode::Water)
        key = "water";
    if (std::ranges::any_of(tool_guides, [&](const ToolGuide &g) { return key == g.key; }))
        tool_guide(key.c_str(), tool ? tool->action.c_str() : nullptr);
    else if (tool && !tool->description.empty())
        tool_guide_card(key.c_str(), tool->description.c_str(), tool->usage ? tool->usage(s) : std::string(),
                        tool->action.empty() ? std::string() : shortcut_label(tool->action), nullptr, nullptr);
}
