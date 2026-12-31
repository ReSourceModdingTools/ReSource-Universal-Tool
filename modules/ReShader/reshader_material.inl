// The Material tab of ReShader: the effects of the library at the left, the preview with the effect cards under it, and
// the selected effect or the Code panel at the right. Features, parameters, families and blend modes come only from the
// library files. Included by universal_shader_ui.inl after reshader_pages.inl.

/* ---------------------------------------------------------------- names */
/* "base_color" reads "Base color"; the short names of ports ("uv", "ao", "a") are abbreviations. */
std::string reshader_name(std::string name)
{
    if (name.size() <= 2)
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    else
    {
        std::replace(name.begin(), name.end(), '_', ' ');
        name[0] = char(std::toupper((unsigned char)name[0]));
    }
    return name;
}
std::string reshader_effect_name(const ShaderDesignLayer &l)
{
    const auto *f = shader_design_feature(l.feature);
    return !f ? l.feature : f->label.empty() ? f->id : f->label;
}
std::string reshader_card_number(int index)
{
    return std::to_string(index + 1);
}
/* A link as the cards show it: "3 Fresnel, value". */
std::string reshader_link_name(const ShaderDesigner &d, const std::string &link)
{
    const auto dot = link.find('.');
    for (int i = 0; dot != std::string::npos && i < int(d.layers.size()); ++i)
        if (d.layers[i].id == link.substr(0, dot))
            return reshader_card_number(i) + " " + reshader_effect_name(d.layers[i]) + ", " +
                   lower(reshader_name(link.substr(dot + 1)));
    return link;
}
bool reshader_texture_missing(const ShaderDesignLayer &l)
{
    return std::any_of(l.files.begin(), l.files.end(), [](const auto &f) { return f.second.empty(); });
}

/* ---------------------------------------------------------------- start from a game material */
struct ReShaderGameMaterial
{
    std::string label, json, family, familyLabel;
};
/* Every shader of the installed game that a family of the library can work with, filtered by name. */
const std::vector<ReShaderGameMaterial> &reshader_game_materials(const std::string &filter)
{
    static std::vector<ReShaderGameMaterial> rows;
    static std::optional<std::tuple<std::uint64_t, const sd::Library *, std::string>> made;
    const auto key = std::make_tuple(material_references_status().version, &sd::library(), lower(filter));
    if (made && *made == key)
        return rows;
    rows.clear();
    for (const auto &family : sd::library().families)
        for (const auto &one : shader_design_references(family.material_type))
            if (std::get<2>(key).empty() || lower(one.label).find(std::get<2>(key)) != std::string::npos)
                rows.push_back({one.label, one.json, family.id, family.label});
    made = key;
    return rows;
}
void reshader_material_picker(ShaderDesigner &d)
{
    static char filter[96]{};
    if (d.pickMaterial)
    {
        d.pickMaterial = false;
        filter[0] = 0;
        ImGui::OpenPopup("game-material");
    }
    const float s = reshader_look::sc();
    const auto *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize({std::min(760 * s, view->WorkSize.x * .9f), std::min(720 * s, view->WorkSize.y * .8f)});
    ImGui::SetNextWindowPos(view->GetWorkCenter(), ImGuiCond_Appearing, {.5f, .5f});
    reshader_look::Panel colors(false);
    if (!ImGui::BeginPopup("game-material"))
    {
        if (d.referenceJson.empty())
            d.useWhenBuilt = false; // the list was closed without a choice
        return;
    }
    reshader_look::heading("Start from a game material");
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ui::search_field("##material-search", filter, int(sizeof filter), "Search materials", nullptr,
                     ImGui::GetContentRegionAvail().x);
    const auto &rows = reshader_game_materials(filter);
    if (rows.empty() || !material_references_status().notice.empty())
        redesign_library_status();
    if (rows.empty() && filter[0])
        ImGui::TextDisabled("No material matches the search.");
    ImGui::BeginChild("rows");
    const float side = 260 * s;
    ImGuiListClipper clipper;
    clipper.Begin(int(rows.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const auto &row = rows[i];
            ImGui::PushID(i);
            if (ImGui::Selectable("##row", row.json == d.referenceJson))
            {
                d.family = row.family;
                shader_design_set_reference(d, row.json, row.label);
                shader_workspace().start = false;
                ImGui::CloseCurrentPopup();
            }
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const auto body = reshader_look::type(reshader_look::Face::Body, 17);
            reshader_look::text_within(body, {a.x + 6 * s, a.y}, b.y - a.y, b.x - side, reshader_look::kSideText, row.label);
            reshader_look::text_within(body, {b.x - side + 12 * s, a.y}, b.y - a.y, b.x, reshader_look::kSideDim,
                                       row.familyLabel);
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::EndPopup();
}

/* ---------------------------------------------------------------- effects (left) */
void reshader_effect_buttons(ShaderDesigner &d, const char *filter)
{
    namespace look = reshader_look;
    const float s = look::sc(), gap = 8 * s;
    const auto &lib = sd::library();
    const std::string q = lower(filter);
    const auto matches = [&](const sd::FeatureInfo &f) {
        return q.empty() || lower(f.label).find(q) != std::string::npos || lower(f.id).find(q) != std::string::npos ||
               lower(f.category).find(q) != std::string::npos || lower(f.description).find(q) != std::string::npos;
    };
    std::vector<std::string> groups;
    for (const auto &f : lib.features)
        if (matches(f) && std::find(groups.begin(), groups.end(), f.category) == groups.end())
            groups.push_back(f.category);
    for (const auto &group : groups)
    {
        look::heading(group.empty() ? "General" : group, 38);
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float room = ImGui::GetContentRegionAvail().x;
        std::vector<const sd::FeatureInfo *> list;
        float widest = 0;
        for (const auto &f : lib.features)
            if (f.category == group && matches(f))
            {
                list.push_back(&f);
                widest = std::max(widest, look::width(look::type(look::Face::Body, 18), f.label.empty() ? f.id : f.label));
            }
        /* 2 columns, or 1 when a name needs the whole width. */
        const int columns = (room - gap) * .5f >= widest + 22 * s ? 2 : 1;
        const float each = (room - gap * (columns - 1)) / columns, high = 36 * s;
        for (int i = 0; i < int(list.size()); ++i)
        {
            const auto &f = *list[i];
            const ImVec2 p{start.x + (i % columns) * (each + gap), start.y + (i / columns) * (high + 6 * s)};
            const bool used = std::any_of(d.layers.begin(), d.layers.end(),
                                          [&](const auto &l) { return l.feature == f.id; });
            if (look::area(f.id.c_str(), p, {p.x + each, p.y + high}))
            {
                if (d.family.empty() && !lib.families.empty())
                    d.family = lib.families.front().id;
                shader_design_add(d, f);
                ImGui::CloseCurrentPopup();
            }
            RSR_TUT_CONTROL_N("reshader.feature.", f.id.c_str());
            const bool over = ImGui::IsItemHovered();
            look::fill(p, {p.x + each, p.y + high}, over ? look::kToolHover : look::kTool, 4 * s);
            if (used)
                look::fill(p, {p.x + 4 * s, p.y + high}, look::kAccent);
            look::text_within(look::type(look::Face::Body, 18), {p.x + 13 * s, p.y}, high, p.x + each - 6 * s, look::kWhite,
                              f.label.empty() ? f.id : f.label);
            if (over && !f.description.empty())
                ImGui::SetTooltip("%s", f.description.c_str());
        }
        const int lines = (int(list.size()) + columns - 1) / columns;
        look::advance(start, {room, lines * (high + 6 * s)});
    }
    if (lib.features.empty())
        ImGui::TextWrapped("The effects of RUT are missing. Install RUT again.");
    else if (groups.empty())
        ImGui::TextUnformatted("No effect matches the search.");
    for (const auto &e : lib.errors)
        ImGui::TextWrapped("%s", e.c_str());
}
void reshader_effects(ShaderDesigner &d, ImVec2 size)
{
    reshader_look::Panel colors(true);
    reshader_look::ground(size, true);
    ImGui::BeginChild("library", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    reshader_look::heading("Effects");
    ui::search_field("##feature-filter", d.filter, int(sizeof d.filter), "Search effects", nullptr,
                     ImGui::GetContentRegionAvail().x);
    ImGui::BeginChild("features");
    reshader_effect_buttons(d, d.filter);
    ImGui::EndChild();
    RSR_TUT_TARGET_WINDOW("reshader.library");
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- effect cards (under the preview) */
void reshader_card_picture(const ShaderDesignLayer &l, ImVec2 a, ImVec2 b)
{
    namespace look = reshader_look;
    look::fill(a, b, look::rgb(0x24272b));
    for (const auto &[name, path] : l.files)
        if (!path.empty())
        {
            ShaderMaterialPreview mp;
            mp.albedo = path;
            mp.cutout = true;
            shader_preview_thumb(look::dl(), mp, a, b);
            return;
        }
    if (const auto *f = shader_design_feature(l.feature))
        for (const auto &p : f->params)
            if (p.type.starts_with("color") || p.ui == "color")
                if (const auto it = l.values.find(p.name); it != l.values.end() && it->second.size() >= 3)
                {
                    const auto &c = it->second;
                    look::fill(a, b, ImGui::ColorConvertFloat4ToU32({std::clamp(c[0], 0.f, 1.f), std::clamp(c[1], 0.f, 1.f),
                                                                    std::clamp(c[2], 0.f, 1.f), 1}));
                    return;
                }
    look::dl()->AddRectFilledMultiColor(a, b, look::rgb(0x5b4384), look::rgb(0x2b2437), look::rgb(0x17141d),
                                        look::rgb(0x2b2437));
}
std::string reshader_card_note(const ShaderDesignLayer &l)
{
    if (!l.enabled)
        return "Off";
    if (!shader_design_feature(l.feature))
        return "Not in the library";
    if (reshader_texture_missing(l))
        return "Texture missing";
    if (l.blend.empty())
        return "On";
    const float opacity = l.blendOpacity.empty() ? 1.f : l.blendOpacity.front();
    return reshader_name(l.blend) + ", " + std::to_string(int(std::lround(opacity * 100))) + "%";
}
constexpr float kReShaderRackHeight = 178;
void reshader_rack(ShaderDesigner &d, ImVec2 size)
{
    namespace look = reshader_look;
    const float s = look::sc(), cardW = 176 * s, windowH = 78 * s, cardH = 152 * s, gap = 14 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    look::steel(o, {o.x + size.x, o.y + size.y});
    look::fill({o.x, o.y + size.y - 3 * s}, {o.x + size.x, o.y + size.y}, look::kGold);
    ImGui::BeginChild("rack", size, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    float x = start.x + gap;
    const float y = start.y + 10 * s;
    for (int i = 0; i < int(d.layers.size()); ++i)
    {
        auto &l = d.layers[i];
        ImGui::PushID(i);
        const ImVec2 a{x, y}, b{x + cardW, y + cardH}, mid{b.x, y + windowH};
        ImGui::SetNextItemAllowOverlap();
        if (look::area("card", a, b))
        {
            d.selected = i;
            d.bottom = false; // its settings take the place of the code
            shader_workspace().props = true;
        }
        const bool over = ImGui::IsItemHovered();
        RSR_TUT_CONTROL_N("reshader.layer.", l.id.c_str());
        if (d.selected == i && ImGui::IsWindowAppearing())
            ImGui::SetScrollHereX();
        look::shadow(a, b, 16 * s);
        look::fill(look::plate_shape(a, b, 16 * s), look::kInk);
        look::dl()->PushClipRect(a, mid, true);
        reshader_card_picture(l, {a.x + 3 * s, a.y + 3 * s}, {mid.x - 16 * s, mid.y});
        look::dl()->PopClipRect();
        look::text(look::type(look::Face::Stencil, 38), {a.x + 10 * s, a.y + 4 * s}, 40 * s, look::kWhite,
                   reshader_card_number(i));
        look::bone(look::plate_shape({a.x, mid.y}, b, 0), {a.x, mid.y}, b);
        look::text_within(look::type(look::Face::Semi, 18), {a.x + 10 * s, mid.y + 6 * s}, 28 * s, b.x - 8 * s, look::kInk,
                          reshader_effect_name(l));
        const std::string note = reshader_card_note(l);
        const bool bad = l.enabled && (reshader_texture_missing(l) || !shader_design_feature(l.feature));
        look::text_within(look::type(look::Face::Body, 15), {a.x + 10 * s, mid.y + 40 * s}, 24 * s, b.x - 56 * s,
                          bad ? look::rgb(0x8a3a10) : look::kInkDim, note);
        if (!l.enabled)
            look::fill(look::plate_shape(a, b, 16 * s), look::rgb(0x5f666b, 130));
        if (d.selected == i || over)
            look::dl()->AddRect({a.x - 2 * s, a.y - 2 * s}, {b.x + 2 * s, b.y + 2 * s},
                                look::rgb(0xffffff, d.selected == i ? 255 : 110), 0, 0, 3 * s);
        if (look::power("on", &l.enabled, {b.x - 50 * s, mid.y + 43 * s}))
            shader_design_changed(d);
        RSR_TUT_CONTROL_N("reshader.layer_on.", l.id.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(l.enabled ? "Turn this effect off" : "Turn this effect on");
        ImGui::PopID();
        x += cardW + gap;
    }
    if (look::slot("add-effect", "Add an effect", {x, y}, {x + cardW, y + cardH}))
        ImGui::OpenPopup("effects");
    RSR_TUT_TARGET("reshader.add_effect");
    x += cardW + gap;
    ImGui::SetCursorScreenPos({x, y});
    ImGui::Dummy({1, 1});
    ImGui::SetNextWindowSize({380 * s, 560 * s});
    {
        look::Panel colors(false);
        if (ImGui::BeginPopup("effects"))
        {
            static char filter[64]{};
            if (ImGui::IsWindowAppearing())
            {
                filter[0] = 0;
                ImGui::SetKeyboardFocusHere();
            }
            ui::search_field("##effect-search", filter, int(sizeof filter), "Search effects", nullptr,
                             ImGui::GetContentRegionAvail().x);
            reshader_effect_buttons(d, filter);
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    RSR_TUT_TARGET_RECT("reshader.layers", o, ImVec2(o.x + size.x, o.y + size.y));
}

/* ---------------------------------------------------------------- the selected effect (right) */
bool reshader_design_value(const std::string &label, const std::string &type, const sd::ParamInfo *p, std::vector<float> &v,
                           float labelW)
{
    namespace look = reshader_look;
    const float s = look::sc();
    const int n = std::max(1, shader_design_components(type));
    if (int(v.size()) != n)
    {
        std::vector<float> def = p ? p->def : std::vector<float>{};
        def.resize(n, def.empty() ? 0.f : def.back());
        v = def;
    }
    const std::string hint = p ? p->ui : std::string();
    look::label(label, labelW);
    const float room = std::max(60 * s, ImGui::GetContentRegionAvail().x);
    bool changed = false;
    ImGui::BeginGroup();
    if (type == "bool" || hint == "toggle")
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        bool on = v[0] != 0;
        if (look::power("on", &on, look::at(at, 0, 7)))
        {
            v[0] = on ? 1.f : 0.f;
            changed = true;
        }
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy({40 * s, 32 * s});
    }
    else if (p && !p->options.empty())
    {
        const int i = std::clamp(int(std::lround(v[0])), 0, int(p->options.size()) - 1);
        ImGui::SetNextItemWidth(room);
        if (ImGui::BeginCombo("##v", reshader_name(p->options[i]).c_str()))
        {
            for (int k = 0; k < int(p->options.size()); ++k)
                if (ImGui::Selectable(reshader_name(p->options[k]).c_str(), k == i))
                {
                    v[0] = float(k);
                    changed = true;
                }
            ImGui::EndCombo();
        }
    }
    else if ((type.starts_with("color") || hint == "color") && n >= 3)
    {
        ImGui::SetNextItemWidth(room);
        changed = n == 3 ? ImGui::ColorEdit3("##v", v.data(), ImGuiColorEditFlags_Float)
                         : ImGui::ColorEdit4("##v", v.data(), ImGuiColorEditFlags_Float);
    }
    else
    {
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x, box = 78 * s;
        const float each = (room - gap * (n - 1)) / n;
        for (int k = 0; k < n; ++k)
        {
            ImGui::PushID(k);
            if (k)
                ImGui::SameLine(0, gap);
            const bool bounded = p && !p->min.empty() && !p->max.empty();
            const float lo = bounded ? p->min[std::min(k, int(p->min.size()) - 1)] : 0.f;
            const float hi = bounded ? p->max[std::min(k, int(p->max.size()) - 1)] : 0.f;
            float width = each;
            if (bounded && hint == "slider" && n == 1)
            {
                changed |= look::track("slide", &v[k], lo, hi, room - box - 12 * s);
                ImGui::SameLine(0, 12 * s);
                width = box;
            }
            ImGui::SetNextItemWidth(width);
            if (type == "int")
            {
                int i = int(std::lround(v[k]));
                if (ImGui::DragInt("##c", &i, .1f, int(lo), int(hi)) || changed)
                {
                    v[k] = float(i);
                    changed = true;
                }
            }
            else
                changed |= ImGui::DragFloat("##c", &v[k], bounded ? (hi - lo) / 200.f : .01f, lo, hi, "%.2f");
            ImGui::PopID();
        }
    }
    ImGui::EndGroup();
    if (p && ImGui::BeginPopupContextItem("reset"))
    {
        if (ImGui::MenuItem("Reset to default"))
        {
            v = p->def;
            changed = true;
        }
        ImGui::EndPopup();
    }
    return changed;
}
/* Every output of the cards, or only of those before one. */
bool reshader_link_combo(const char *id, ShaderDesigner &d, std::string &link, int before, const std::string &type,
                         bool allowConstant, bool &constant)
{
    bool changed = false;
    const std::string shown = constant ? "Value" : link.empty() ? "None" : reshader_link_name(d, link);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (!ImGui::BeginCombo(id, shown.c_str(), ImGuiComboFlags_HeightLarge))
        return false;
    if (ImGui::Selectable("None", link.empty() && !constant))
    {
        link.clear();
        constant = false;
        changed = true;
    }
    RSR_TUT_CONTROL_N("reshader.link_option.", "not_bound");
    if (allowConstant)
    {
        if (ImGui::Selectable("Value", constant))
        {
            link.clear();
            constant = true;
            changed = true;
        }
        RSR_TUT_CONTROL_N("reshader.link_option.", "constant");
    }
    for (int i = 0; i < (before < 0 ? int(d.layers.size()) : before); ++i)
        if (const auto *f = shader_design_feature(d.layers[i].feature))
            for (const auto &out : f->outputs)
            {
                const std::string v = d.layers[i].id + "." + out.name;
                const bool match = type.empty() || out.type == type;
                if (!match)
                    ImGui::PushStyleColor(ImGuiCol_Text, reshader_look::kSideDim);
                if (ImGui::Selectable((reshader_link_name(d, v) + "##" + v).c_str(), v == link && !constant))
                {
                    link = v;
                    constant = false;
                    changed = true;
                }
                RSR_TUT_CONTROL_N("reshader.link_option.", v.c_str());
                if (!match)
                    ImGui::PopStyleColor();
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", out.type.c_str());
            }
    ImGui::EndCombo();
    return changed;
}
void reshader_outputs(ShaderDesigner &d, float labelW)
{
    const auto *family = shader_design_family(d.family);
    if (!family || family->surface_outputs.empty())
        return;
    reshader_look::heading("Material outputs");
    for (const auto &member : family->surface_outputs)
    {
        ImGui::PushID(member.c_str());
        reshader_look::label(reshader_name(member), labelW);
        bool constant = false;
        if (reshader_link_combo("##out", d, d.outputs[member], -1, {}, false, constant))
            shader_design_changed(d);
        RSR_TUT_CONTROL_N("reshader.output.", member.c_str());
        ImGui::PopID();
    }
}
void reshader_blend(ShaderDesigner &d, ShaderDesignLayer &l, float labelW)
{
    const auto &blends = shader_design_blend_options();
    if (blends.empty())
        return;
    reshader_look::heading("Blend mode");
    reshader_look::label("Mode", labelW);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##blend", reshader_name(l.blend.empty() ? blends.front() : l.blend).c_str()))
    {
        for (const auto &b : blends)
        {
            if (ImGui::Selectable(reshader_name(b).c_str(), b == l.blend))
            {
                l.blend = b;
                shader_design_changed(d);
            }
            RSR_TUT_CONTROL_N("reshader.blend_option.", b.c_str());
        }
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL_N("reshader.layer_blend.", l.id.c_str());
    if (l.blend.empty())
        return;
    /* The opacity of a blended effect is a live parameter of the composed shader (<layer>_blend_opacity). */
    static const sd::ParamInfo opacity{"blend_opacity", "float", {1.0f}, {0.0f}, {1.0f}, "Opacity", "slider", {}};
    ImGui::PushID("blend_opacity");
    if (reshader_design_value(opacity.label, opacity.type, &opacity, l.blendOpacity, labelW))
        shader_design_changed(d);
    RSR_TUT_TARGET("reshader.blend_opacity");
    ImGui::PopID();
}
void reshader_effect_settings(ShaderDesigner &d, ShaderDesignLayer &l, float labelW)
{
    const auto *f = shader_design_feature(l.feature);
    if (!f)
    {
        ImGui::TextWrapped("This shader uses the effect %s, which RUT does not have here. Remove it, or add its file "
                           "and use File, Reload effects.",
                           l.feature.c_str());
        return;
    }
    const auto row = [] {
        return ImRect({ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y},
                      {ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y});
    };
    if (!f->params.empty())
        reshader_look::heading("Settings");
    for (const auto &p : f->params)
    {
        ImGui::PushID(p.name.c_str());
        if (reshader_design_value(p.label.empty() ? reshader_name(p.name) : p.label, p.type, &p, l.values[p.name], labelW))
            shader_design_changed(d);
        [[maybe_unused]] const auto r = row();
        RSR_TUT_TARGET_RECT_N("reshader.param.", p.name.c_str(), r.Min, r.Max);
        ImGui::PopID();
    }
    if (!l.files.empty())
        reshader_look::heading("Textures");
    for (auto &[name, path] : l.files)
    {
        ImGui::PushID(name.c_str());
        reshader_look::label(reshader_name(name), labelW, path.empty() ? reshader_look::kGold : reshader_look::kSideText);
        const float room = ImGui::GetContentRegionAvail().x;
        if (ImGui::Button((path.empty() ? "Choose a texture" : shader_file_name(path)), {room, 32 * reshader_look::sc()}))
            if (const auto file = pick(); !file.empty())
            {
                path = file;
                shader_design_changed(d);
            }
        if (!path.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", path.c_str());
        if (!path.empty() && ImGui::BeginPopupContextItem("file"))
        {
            if (ImGui::MenuItem("Open folder"))
                shader_open(path, true);
            if (ImGui::MenuItem("Remove texture"))
            {
                path.clear();
                shader_design_changed(d);
            }
            ImGui::EndPopup();
        }
        [[maybe_unused]] const auto r = row();
        RSR_TUT_TARGET_RECT_N("reshader.texture.", name.c_str(), r.Min, r.Max);
        ImGui::PopID();
    }
    reshader_blend(d, l, labelW);
    if (f->inputs.empty())
        return;
    reshader_look::heading("Inputs");
    for (const auto &in : f->inputs)
    {
        ImGui::PushID(in.name.c_str());
        reshader_look::label(reshader_name(in.name), labelW);
        bool constant = l.constants.contains(in.name);
        std::string link = l.links.contains(in.name) ? l.links[in.name] : std::string();
        if (reshader_link_combo("##in", d, link, d.selected, in.type, shader_design_components(in.type) > 0, constant))
        {
            l.links.erase(in.name);
            l.constants.erase(in.name);
            if (constant)
                l.constants[in.name] = std::vector<float>(shader_design_components(in.type), 0.f);
            else if (!link.empty())
                l.links[in.name] = link;
            shader_design_changed(d);
        }
        RSR_TUT_CONTROL_N("reshader.input.", in.name.c_str());
        if (l.constants.contains(in.name))
        {
            ImGui::PushID("value");
            if (reshader_design_value("", in.type, nullptr, l.constants[in.name], labelW))
                shader_design_changed(d);
            RSR_TUT_TARGET_N("reshader.constant.", in.name.c_str());
            ImGui::PopID();
        }
        ImGui::PopID();
    }
}
void reshader_move(ShaderDesigner &d, int from, int to)
{
    std::swap(d.layers[from], d.layers[to]);
    d.selected = to;
    shader_design_changed(d);
}
void reshader_effect_side(ShaderDesigner &d)
{
    namespace look = reshader_look;
    const float s = look::sc(), labelW = std::min(150 * s, ImGui::GetContentRegionAvail().x * .4f);
    const bool picked = d.selected >= 0 && d.selected < int(d.layers.size());
    const float foot = picked ? 44 * s : 0;
    ImGui::BeginChild("settings", {0, std::max(foot, ImGui::GetContentRegionAvail().y - foot)});
    if (picked)
    {
        auto &l = d.layers[d.selected];
        look::ticket("Selected effect", l.enabled ? "On" : "Off", reshader_card_number(d.selected), reshader_effect_name(l));
        ImGui::PushID(l.id.c_str());
        reshader_effect_settings(d, l, labelW);
        ImGui::PopID();
    }
    else
        ImGui::TextWrapped("Add an effect to change the material. Its settings show here.");
    reshader_outputs(d, labelW);
    ImGui::EndChild();
    if (!picked)
        return;
    const std::string id = d.layers[d.selected].id;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float right = p.x + ImGui::GetContentRegionAvail().x, y = p.y + 6 * s;
    const float left = look::icon_text_width(ui::Icon::None, "Move left", false),
                next = look::icon_text_width(ui::Icon::None, "Move right", false),
                remove = look::icon_text_width(ui::Icon::None, "Remove", false);
    int move = d.selected;
    ImGui::BeginDisabled(d.selected == 0);
    if (look::tool("left", ui::Icon::None, "Move left", {p.x, y}, look::kDark, left))
        --move;
    ImGui::EndDisabled();
    RSR_TUT_CONTROL_N("reshader.layer_up.", id.c_str());
    ImGui::BeginDisabled(d.selected + 1 == int(d.layers.size()));
    if (look::tool("right", ui::Icon::None, "Move right", {p.x + left + 8 * s, y}, look::kDark, next))
        ++move;
    ImGui::EndDisabled();
    RSR_TUT_CONTROL_N("reshader.layer_down.", id.c_str());
    const bool gone = look::tool("remove", ui::Icon::None, "Remove",
                                 {std::max(p.x + left + next + 16 * s, right - remove), y}, look::kDark, remove);
    RSR_TUT_TARGET_N("reshader.layer_remove.", id.c_str());
    if (gone)
        shader_design_remove(d, d.selected);
    else if (move != d.selected)
        reshader_move(d, d.selected, move);
}

/* ---------------------------------------------------------------- the Code panel (right) */
struct ReShaderCheck
{
    ImU32 dot;
    std::string text, detail;
    int tab = 0; // the page of Shader details that says more
};
std::vector<ReShaderCheck> reshader_checks(const ShaderDesigner &d, const MaterialPreviewRequest &req)
{
    namespace look = reshader_look;
    std::vector<ReShaderCheck> out;
    const auto first = [](const std::string &text) { return text.substr(0, text.find('\n')); };
    if (!shader_design_name_valid(d.name))
        out.push_back({look::kRed, "The name needs a lower case letter first, then lower case letters, digits or _", {}});
    const auto *c = d.composed.get();
    if (c && !c->errors.empty())
        out.push_back({look::kRed, first(c->errors.front()), c->errors.front(), 1});
    else if (const auto error = d.program ? material_preview_program_error(req) : std::string(); !error.empty())
        out.push_back({look::kRed, "Preview: " + first(error), error, 1});
    else if (d.program)
        out.push_back({look::kGreen, "The preview compiles", {}});
    const auto missing = std::count_if(d.layers.begin(), d.layers.end(), [](const auto &l) {
        return l.enabled && reshader_texture_missing(l);
    });
    const bool textures = std::any_of(d.layers.begin(), d.layers.end(), [](const auto &l) { return !l.files.empty(); });
    if (missing)
        out.push_back({look::kGold, missing == 1 ? "1 effect has a texture missing"
                                                : std::to_string(missing) + " effects have a texture missing",
                       {}});
    else if (textures)
        out.push_back({look::kGreen, "All textures assigned", {}});
    if (d.referenceJson.empty())
        out.push_back({look::kSideDim, "Start from a game material to compile it for the game", {}});
    else if (!d.abiError.empty())
        out.push_back({look::kRed, first(d.abiError), d.abiError, 2});
    else if (d.jobActive)
        out.push_back({look::kAccent, d.jobKind == "reflect" ? "Reading the game shader" : "Compiling for the game", {}});
    else if (!d.buildError.empty())
        out.push_back({look::kRed, first(d.buildError), d.buildError, 1});
    else if (shader_design_build_ok(d))
        out.push_back({look::kGreen, "Compiled for the game", {}, 1});
    return out;
}
std::string reshader_pretty(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    w.SetIndent(' ', 2);
    v.Accept(w);
    return b.GetString();
}
void reshader_text(const char *id, const std::string &text, ImVec2 size)
{
    ui::push_font_mono();
    ImGui::InputTextMultiline(id, const_cast<std::string *>(&text), size, ImGuiInputTextFlags_ReadOnly);
    ui::pop_font();
}
void reshader_lines(const std::vector<std::string> &lines, ImU32 color)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    for (const auto &l : lines)
        ImGui::TextWrapped("%s", l.c_str());
    ImGui::PopStyleColor();
}
/* What the shader is built on, then the full compile output, game check and uber layout. */
void reshader_details(ShaderDesigner &d, ShaderWorkspace &w, const MaterialPreviewRequest &req, ImVec2 size)
{
    namespace look = reshader_look;
    const auto &lib = sd::library();
    const float s = look::sc(), labelW = 170 * s;
    const auto *c = d.composed.get();
    ImGui::BeginChild("details", size);
    const auto *family = shader_design_family(d.family);
    look::label("Shader family", labelW);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##family", family ? family->label.c_str() : "Choose"))
    {
        for (const auto &f : lib.families)
        {
            if (ImGui::Selectable(f.label.c_str(), f.id == d.family) && f.id != d.family)
            {
                d.family = f.id;
                shader_design_set_reference(d, {}, {});
                shader_design_changed(d);
            }
            RSR_TUT_CONTROL_N("reshader.family_option.", f.id.c_str());
        }
        if (lib.families.empty())
            ImGui::TextDisabled("The shader families of RUT are missing. Install RUT again.");
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("reshader.family");
    if (ImGui::IsItemHovered() && family)
        ImGui::SetTooltip("For materials of the type %s", family->material_type.c_str());
    look::label("Game material", labelW);
    if (ImGui::Button(((d.referenceLabel.empty() ? std::string("Choose") : d.referenceLabel) + "##reference").c_str(),
                      {-FLT_MIN, 32 * s}))
        d.pickMaterial = true;
    RSR_TUT_TARGET("reshader.reference");
    look::label("Vertex shader", labelW);
    const bool own = !d.vertex.empty() && d.vertex != "reference";
    if (ImGui::Button(((own ? shader_file_name(d.vertex) : std::string("From the game material")) + "##vertex").c_str(),
                      {-FLT_MIN, 32 * s}))
        if (const auto file = pick(); !file.empty())
        {
            d.vertex = file;
            shader_design_changed(d);
        }
    if (own && ImGui::BeginPopupContextItem("vertex"))
    {
        if (ImGui::MenuItem("Use the one of the game material"))
        {
            d.vertex = "reference";
            shader_design_changed(d);
        }
        ImGui::EndPopup();
    }
    int tab = std::clamp(d.bottomTab, 1, 3) - 1;
    static const char *const tabs[] = {"Compile output", "Game check", "Uber layout"};
    ui::segmented("bottom-tabs", &tab, tabs, 3);
    d.bottomTab = tab + 1;
    if (tab == 0)
    {
        if (c && !c->errors.empty())
            reshader_lines(c->errors, look::kRed);
        if (const auto error = d.program ? material_preview_program_error(req) : std::string(); !error.empty())
            reshader_lines({"The preview does not compile: " + error}, look::kRed);
        if (!d.buildError.empty())
            reshader_lines({d.buildError}, look::kRed);
        if (!d.buildReport.empty())
        {
            J doc;
            doc.Parse(d.buildReport.c_str());
            for (const auto &[key, label] : {std::pair{"shaderset", "Shader set"}, std::pair{"pixel", "Pixel shader"},
                                             std::pair{"vertex", "Vertex shader"}, std::pair{"manifest", "File list"},
                                             std::pair{"rpak", "RPAK"}})
                if (!str(doc, key).empty())
                {
                    ImGui::PushID(key);
                    ui::prop_label(label);
                    if (ui::link_button(shader_file_name(str(doc, key)), ui::Icon::Folder))
                        shader_open(str(doc, key), true);
                    ImGui::PopID();
                }
        }
        shader_log_view(w, std::max(120 * s, ImGui::GetContentRegionAvail().y), true);
    }
    else if (tab == 1)
    {
        if (d.referenceJson.empty())
            reshader_lines({"Choose a game material above. Each compile then checks that the game can use this "
                            "shader in its place."},
                           look::kSideDim);
        else if (!d.abiError.empty())
            reshader_lines({d.abiError}, look::kRed);
        else if (d.abiJson.empty())
            reshader_lines({"Reading the game shader."}, look::kSideDim);
        J doc;
        if (!d.buildReport.empty())
            doc.Parse(d.buildReport.c_str());
        if (!d.buildReport.empty() && !doc.HasParseError() && !str(doc, "abi_plan").empty())
        {
            static std::string cache, cacheFor, verdict;
            static bool fits = false;
            if (cacheFor != d.buildReport)
            {
                cacheFor = d.buildReport;
                fits = false;
                cache.clear();
                try
                {
                    J plan;
                    plan.Parse(read(path_utf8(str(doc, "abi_plan"))).c_str());
                    if (!plan.HasParseError() && plan.IsObject())
                    {
                        cache = reshader_pretty(plan);
                        fits = plan.HasMember("mapping_complete") && plan["mapping_complete"].IsTrue();
                    }
                    verdict = fits ? "The game can use this shader: every input matches the game material."
                                   : "Some inputs do not match the game material. They are listed under blockers.";
                }
                catch (const std::exception &e)
                {
                    verdict = std::string("The check could not be read. Compile again. ") + e.what();
                }
            }
            reshader_lines({verdict}, fits ? look::kGreen : look::kRed);
            reshader_text("##abi-plan", cache, ImGui::GetContentRegionAvail());
        }
        else if (!d.abiJson.empty())
            reshader_lines({"The check shows after the next compile."}, look::kSideDim);
    }
    else if (!c || c->uber.empty())
        ImGui::TextDisabled("This shader has no values in memory yet. Add an effect first.");
    else if (ImGui::BeginTable("uber", 5, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH,
                               ImGui::GetContentRegionAvail()))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char *column : {"Field", "Type", "Offset", "Size", "Source"})
            ImGui::TableSetupColumn(column);
        ImGui::TableHeadersRow();
        for (const auto &f : c->uber)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f.type.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%u", f.offset);
            ImGui::TableNextColumn();
            ImGui::Text("%u", f.size);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f.preserved ? "Game material" : "This shader");
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}
void reshader_code_side(ShaderDesigner &d, ShaderWorkspace &w, const MaterialPreviewRequest &req)
{
    namespace look = reshader_look;
    const float s = look::sc();
    const auto *c = d.composed.get();
    const bool details = d.bottomTab > 0;
    if (d.hlslFor != c || d.hlslForView != d.hlslView)
    {
        d.hlslFor = c;
        d.hlslForView = d.hlslView;
        d.hlslCache = !c                ? std::string()
                      : d.hlslView == 0 ? c->surface_hlsl
                      : d.hlslView == 1 ? c->game_pixel_hlsl
                                        : c->preview_hlsl;
    }
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float room = ImGui::GetContentRegionAvail().x, right = p.x + room;
    const float copy = look::icon_text_width(ui::Icon::Copy, "Copy", false),
                compile = look::icon_text_width(ui::Icon::Play, "Compile", true),
                views = look::segments_width({"Pixel shader", "Compiled for the game", "Preview only"});
    const bool oneRow = views + copy + compile + 24 * s <= room;
    if (look::segments("hlsl-view", &d.hlslView, {"Pixel shader", "Compiled for the game", "Preview only"}, p, 36))
        d.bottomTab = 0;
    RSR_TUT_TARGET("reshader.code_view");
    const float y = oneRow ? p.y : p.y + 44 * s;
    ImGui::BeginDisabled(d.hlslCache.empty());
    if (look::tool("copy", ui::Icon::Copy, "Copy", {right - copy - compile - 8 * s, y}, look::kDark, copy))
        ImGui::SetClipboardText(d.hlslCache.c_str());
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!shader_design_composed_ok(d) || d.referenceJson.empty() || d.jobActive);
    if (look::tool("compile", ui::Icon::Play, "Compile", {right - compile, y}, look::kOn, compile))
        d.cmd = ShaderDesignCmd::Compile;
    ImGui::EndDisabled();
    RSR_TUT_TARGET("reshader.menu.compile");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", d.referenceJson.empty()          ? "Start from a game material to compile for the game"
                                : d.jobActive                    ? "Working. Wait for it to finish"
                                : !shader_design_composed_ok(d)  ? shader_design_blocked(d)
                                                                 : "Compile (Ctrl Enter). It also compiles after each change.");
    ImGui::SetCursorScreenPos({p.x, y + 44 * s});
    const auto checks = reshader_checks(d, req);
    const float line = 28 * s, foot = checks.size() * line + 56 * s;
    const ImVec2 size{0, std::max(120 * s, ImGui::GetContentRegionAvail().y - foot - ImGui::GetStyle().ItemSpacing.y)};
    if (details)
        reshader_details(d, w, req, size);
    else if (d.hlslCache.empty())
    {
        ImGui::BeginChild("no-code", size);
        ImGui::TextWrapped(d.layers.empty() ? "Add an effect to make code." : "The code is being made, or an error "
                                                                              "below stops it.");
        ImGui::EndChild();
    }
    else
        reshader_text("##hlsl", d.hlslCache, {-FLT_MIN, size.y});
    ImVec2 q = ImGui::GetCursorScreenPos();
    const auto body = look::type(look::Face::Body, 17);
    [[maybe_unused]] const ImVec2 stateFrom = q;
    for (size_t i = 0; i < checks.size(); ++i, q.y += line)
    {
        const auto &check = checks[i];
        ImGui::PushID(int(i));
        if (look::area("check", q, {right, q.y + line}) && check.tab)
            d.bottomTab = check.tab;
        if (ImGui::IsItemHovered() && !check.detail.empty())
            ImGui::SetTooltip("%s", check.detail.c_str());
        look::dl()->AddCircleFilled({q.x + 8 * s, q.y + line * .5f}, 4.5f * s, check.dot);
        look::text_within(body, {q.x + 24 * s, q.y}, line, right, look::kSideText, check.text);
        ImGui::PopID();
    }
    RSR_TUT_TARGET_RECT("reshader.state", stateFrom, ImVec2(right, q.y));
    q.y += 10 * s;
    const float info = look::icon_text_width(ui::Icon::Info, "Shader details", false),
                files = look::icon_text_width(ui::Icon::Download, "Export files", false),
                pack = look::icon_text_width(ui::Icon::RePackage, "Pack into RPAKs", false);
    if (look::tool("details", ui::Icon::Info, "Shader details", q, details ? look::kOn : look::kDark, info))
        d.bottomTab = details ? 0 : 1;
    RSR_TUT_CONTROL("reshader.details");
    const char *blocked = shader_design_blocked(d);
    ImGui::BeginDisabled(!shader_design_exportable(d));
    if (look::tool("export", ui::Icon::Download, "Export files", {right - files - pack - 8 * s, q.y}, look::kDark, files))
        d.cmd = ShaderDesignCmd::Export;
    RSR_TUT_TARGET("reshader.export");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", *blocked ? blocked : "Save the shader set and its files into a folder you choose");
    if (look::tool("pack", ui::Icon::RePackage, "Pack into RPAKs", {right - pack, q.y}, look::kDark, pack))
        d.cmd = ShaderDesignCmd::Pack;
    RSR_TUT_TARGET("reshader.menu.pack");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", *blocked ? blocked : "Compile, then build RPAK files that the game can load");
    ImGui::EndDisabled();
}

/* ---------------------------------------------------------------- the tab */
void reshader_material_preview(ShaderDesigner &d, ShaderWorkspace &w, const MaterialPreviewRequest &req, ImVec2 size)
{
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImRect bb = shader_stage("design-stage", w, size);
    reshader_backdrop(bb);
    if (w.grid)
        reshader_grid(bb);
    if (d.program)
    {
        ImGui::SetCursorScreenPos(origin);
        // The floor grid is drawn behind the view, so the grid view renders without backdrop and studio floor.
        shader_live_view("design-preview", req, w.orbit, w.light, size, w.grid);
    }
    else
        shader_stage_label(ImGui::GetWindowDrawList(), bb.GetCenter(),
                           sd::library().families.empty() ? "Part of RUT is missing. Install RUT again."
                           : d.layers.empty()             ? "Add an effect to start"
                           : d.pending.valid()            ? "Compiling the preview"
                                                          : "Connect an effect to a material output to see it");
    reshader_view_tools(w, &d.mesh, bb, "Drag to turn, press L to move the light");
    RSR_TUT_TARGET_RECT("reshader.preview", origin, ImVec2(origin.x + size.x, origin.y + size.y));
    ImGui::SetCursorScreenPos({origin.x, origin.y + size.y});
    ImGui::Dummy({0, 0});
}
void reshader_material_body(ShaderDesigner &d, ShaderWorkspace &w, ImVec2 size)
{
    namespace look = reshader_look;
    MaterialPreviewRequest req;
    req.shape = d.mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    req.program = d.program;
    req.full_mips = true;
    req.flat = w.flat;
    const auto &m = ui::met();
    const float split = 6 * m.scale;
    const bool code = d.bottom && !w.maximized, side = code || (w.props && !w.maximized);
    const auto panes = ui::pane_sides(
        ImGui::GetCursorScreenPos(), size,
        {!w.maximized && w.library && !code ? "shaderdesigner.library" : nullptr, size.x / 6, m.label_w * 2},
        {side ? code ? "reshader.code" : "shaderdesigner.props" : nullptr, (code ? 820 : 400) * m.scale,
         ui::pane_form_least()},
        m.label_w * 2, split);
    if (panes.first > 0)
    {
        reshader_effects(d, {panes.first, size.y});
        ImGui::SameLine(0, split);
    }
    const float rack = w.maximized ? 0 : std::min(kReShaderRackHeight * m.scale, size.y * .5f);
    ImGui::BeginChild("centre", {panes.rest, size.y}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 0});
    reshader_material_preview(d, w, req, {panes.rest, size.y - rack});
    if (rack > 0)
        reshader_rack(d, {panes.rest, rack});
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (panes.second > 0)
    {
        ImGui::SameLine(0, split);
        look::Panel colors(false);
        look::ground({panes.second, size.y}, false);
        ImGui::BeginChild(code ? "code" : "properties", {panes.second, size.y}, ImGuiChildFlags_AlwaysUseWindowPadding);
        if (code)
        {
            reshader_code_side(d, w, req);
            RSR_TUT_TARGET_WINDOW("reshader.code");
        }
        else
        {
            reshader_effect_side(d);
            RSR_TUT_TARGET_WINDOW("reshader.properties");
        }
        ImGui::EndChild();
    }
}
ReShaderNote reshader_material_note(const ShaderDesigner &d)
{
    namespace look = reshader_look;
    if (d.jobActive)
        return {d.jobKind == "reflect" ? "Reading the game shader" : "Compiling for the game", look::kAccent};
    if (!shader_design_name_valid(d.name))
        return {"The name needs a lower case letter first, then lower case letters, digits or _", look::kRed};
    if (d.composed && d.composedRev == d.rev && !d.composed->errors.empty())
        return {d.composed->errors.front().substr(0, d.composed->errors.front().find('\n')), look::kRed};
    for (const auto *error : {&d.abiError, &d.buildError})
        if (!error->empty())
            return {error->substr(0, error->find('\n')), look::kRed};
    for (const auto &l : d.layers)
        if (l.enabled && reshader_texture_missing(l))
            return {"Texture missing: " + reshader_effect_name(l), look::kGold};
    if (d.layers.empty())
        return {"Add an effect to start", look::kSideDim};
    if (shader_design_build_ok(d))
        return {"Ready. Compiled for the game", look::kGreen};
    return {"Ready. The preview shows your shader", look::kGreen};
}
/* Compiles first when the shader was not compiled since its last change. */
void reshader_use(ShaderDesigner &d)
{
    if (d.referenceJson.empty())
        d.pickMaterial = true;
    else if (shader_design_build_ok(d))
    {
        d.cmd = ShaderDesignCmd::SendToReDesign;
        d.useWhenBuilt = false;
        return;
    }
    else if (!d.jobActive)
    {
        d.builtRev = 0; // a compile that failed runs again
        d.buildError.clear();
        if (!d.abiError.empty())
        {
            d.abiError.clear();
            d.reflectFor.clear();
        }
    }
    d.useWhenBuilt = true;
}
void reshader_material_work(State &s, ShaderDesigner &d, ShaderWorkspace &w)
{
    try
    {
        shader_design_poll(s, d);
        if (d.useWhenBuilt && shader_design_build_ok(d))
            reshader_use(d);
        else if (d.useWhenBuilt && (!d.buildError.empty() || !d.abiError.empty() ||
                                    (d.composed && d.composedRev == d.rev && !d.composed->errors.empty())))
            d.useWhenBuilt = false;
        shader_design_run(s, d, w);
        shader_design_reflect(s, d);
        shader_design_compose(d);
        if (d.buildAfterReflect && shader_design_exportable(d))
        {
            d.buildAfterReflect = false;
            shader_design_build(s, d, 0);
        }
        else if (d.buildAfterReflect && !d.jobActive && !d.abiJson.empty() && !d.pending.valid() && d.composedRev == d.rev)
            d.buildAfterReflect = false; // composed with errors; the Code panel shows them
        shader_design_auto(s, d);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
/* Ctrl Enter converts on the Convert tab, whose own keys handle it. */
void reshader_material_keys(ShaderDesigner &d, bool converting)
{
    const auto &io = ImGui::GetIO();
    if (io.WantTextInput || !io.KeyCtrl || io.KeyShift || io.KeyAlt ||
        !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        return;
    if (converting)
        return;
    if (ImGui::IsKeyPressed(ImGuiKey_S, false) && !d.family.empty())
        d.cmd = ShaderDesignCmd::Save;
    if (ImGui::IsKeyPressed(ImGuiKey_O, false))
        d.cmd = ShaderDesignCmd::Open;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && shader_design_composed_ok(d) && !d.referenceJson.empty() &&
        !d.jobActive)
        d.cmd = ShaderDesignCmd::Compile;
}
