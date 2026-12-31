// ReMDL side panels: the commands on the left and the settings on the right. Included in universal_studio_ui.inl.

void studio_heading(const char *text, int count = -1)
{
    const auto &m = sui::met();
    ImGui::Dummy({0, m.space_xs});
    ImGui::PushFont(sui::role_font(sui::FontRole::Brand), 0);
    ImGui::TextWrapped("%s", text);
    ImGui::PopFont();
    if (count < 0)
        return;
    sui::push_font_small();
    const std::string number = std::to_string(count);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(number.c_str()).x);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sui::tok().dim), "%s", number.c_str());
    sui::pop_font();
}
void studio_dim_text(const char *text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, sui::tok().dim);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
// A label and a value that can only be read.
void studio_value_row(const char *label, const std::string &text)
{
    sui::prop_label(label);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}
// A flat dark row, `reserve` narrower than the panel for buttons beside it. The label names the widget.
bool studio_row(const std::string &label, const char *detail, sui::Icon icon, bool selected, bool enabled = true,
                float reserve = 0)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x - reserve), h = m.row_h,
                lh = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool hit = ImGui::InvisibleButton(label.empty() ? "##row" : label.c_str(), {w, h});
    const bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, selected ? t.accent : hovered ? t.hover : t.bg, m.radius_s);
    const ImU32 ink = selected ? t.on_accent : enabled ? t.text : t.faint, soft = selected ? t.on_accent : t.dim;
    float left = p.x + m.space_m, right = p.x + w - m.space_m;
    if (icon != sui::Icon::None)
    {
        sui::draw_icon(d, icon, {left + lh * .5f, p.y + h * .5f}, lh * .8f, soft);
        left += lh + m.space_s;
    }
    if (detail && *detail)
    {
        sui::push_font_small();
        const ImVec2 size = ImGui::CalcTextSize(detail);
        right -= size.x;
        d->AddText({right, p.y + (h - size.y) * .5f}, soft, detail);
        right -= m.space_s;
        sui::pop_font();
    }
    sui::text_fit(d, {left, p.y + (h - lh) * .5f}, right, ink, label.c_str());
    return hit;
}
// Rows of any number in a list that scrolls beyond `rows` of them. `focus` is brought into view.
template <class Row> void studio_list(const char *id, int count, int rows, int focus, Row row)
{
    if (count <= 0)
        return;
    const float step = sui::met().row_h + ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, sui::tok().panel);
    ImGui::BeginChild(id, {0, step * float(std::min(count, rows)) - ImGui::GetStyle().ItemSpacing.y});
    ImGui::PopStyleColor();
    if (focus >= 0 && focus < count)
    {
        const float top = step * float(focus), seen = ImGui::GetScrollY(), high = ImGui::GetWindowHeight();
        if (top < seen || top + step > seen + high)
            ImGui::SetScrollY(std::max(0.f, top - (high - step) * .5f));
    }
    ImGuiListClipper clipper;
    clipper.Begin(count, step);
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            ImGui::PushID(i);
            row(i);
            ImGui::PopID();
        }
    ImGui::EndChild();
}

// Selects a command from the list; the open file goes with it when the command reads it and has no file yet.
void studio_pick_command(State &s, StudioPageUi &v, const V &actions, size_t index)
{
    const std::string current = v.custom || !v.input ? std::string{} : *v.input;
    studio_select_profile(s, v, index);
    if (v.custom || current.empty())
        return;
    const auto &action = actions[s.action];
    if (const auto *field = studio_ui_field(action, "input");
        field && value(s, *field).empty() && studio_accepts(action, current))
        value(s, *field) = current;
}
bool studio_command_row(const char *label, const char *detail, sui::Icon icon, bool selected)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x), lh = ImGui::GetTextLineHeight(),
                textX = m.space_m + lh + m.space_m, wrap = std::max(1.f, w - textX - m.space_s);
    const ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, false, wrap);
    float detailH = 0;
    if (detail)
    {
        sui::push_font_small();
        detailH = ImGui::CalcTextSize(detail, nullptr, false, wrap).y;
        sui::pop_font();
    }
    const float h = m.space_s * 2 + labelSize.y + detailH;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(label, {w, h});
    auto *d = ImGui::GetWindowDrawList();
    if (selected || ImGui::IsItemHovered())
        d->AddRectFilled(p, {p.x + w, p.y + h}, selected ? t.accent_soft : t.hover, m.radius_s);
    if (selected)
        d->AddRectFilled(p, {p.x + 3 * m.scale, p.y + h}, t.accent, m.radius_s, ImDrawFlags_RoundCornersLeft);
    sui::draw_icon(d, icon, {p.x + m.space_m + lh * .5f, p.y + h * .5f}, lh, selected ? t.accent : t.dim);
    if (selected)
        sui::push_font_semibold();
    d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + textX, p.y + m.space_s}, t.text, label, nullptr, wrap);
    if (selected)
        sui::pop_font();
    if (detail)
    {
        sui::push_font_small();
        d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + textX, p.y + m.space_s + labelSize.y}, t.dim, detail,
                   nullptr, wrap);
        sui::pop_font();
    }
    return hit;
}
void studio_commands(State &s, StudioPageUi &v, const V &actions, const StudioProfileUi &p, ImVec2 size)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    ImGui::BeginChild("commands", size, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const float footer = 36 * m.scale;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 2 * m.scale});
    ImGui::BeginChild("list", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - footer - m.space_s)});
    const auto group = [&](const char *label, bool first) {
        ImGui::Dummy({0, first ? 0 : m.space_m});
        sui::push_font_small();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + m.space_s);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", label);
        sui::pop_font();
        ImGui::Dummy({0, m.space_xs});
    };
    const auto hover = [&](size_t i) {
        if (v.profileAction[i] >= 0)
            ImGui::SetItemTooltip("%s", str(actions[unsigned(v.profileAction[i])], "description").c_str());
    };
    const int front = studio_front_command(p);
    const char *last = "";
    for (int i = 0; i < int(std::size(studioCommands)); ++i)
    {
        const auto &entry = studioCommands[i];
        const std::string_view name = entry.name;
        const char *command = name == "collision" ? "compile" : entry.name;
        // A sequence file has its own report.
        if (name == "inspect")
            command = !v.custom && v.input && studio_ends_with(*v.input, ".rseq") ? "sequence-metadata"
                                                                                  : "model-metadata";
        size_t index = 0;
        while (index < std::size(studioProfilesUi) && std::string_view(studioProfilesUi[index].command) != command)
            ++index;
        if (index == std::size(studioProfilesUi) || v.profileAction[index] < 0)
            continue;
        if (std::string_view(entry.group) != last)
            group(entry.group, !*last);
        last = entry.group;
        const bool selected = name == "collision" ? front == 0 && v.collisionTask
                              : i == 0            ? front == 0 && !v.collisionTask
                                                  : front == i;
        if (studio_command_row(entry.label, entry.detail, entry.icon, selected))
        {
            studio_pick_command(s, v, actions, index);
            v.collisionTask = name == "collision";
        }
        RSR_TUT_CONTROL_N("remdl.card.", entry.name);
        hover(index);
    }
    if (v.moreCommands)
    {
        const int custom = int(std::size(studioTabNames)) - 1;
        for (int tab = 0; tab <= custom; ++tab)
        {
            bool named = false;
            for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
            {
                const auto &candidate = studioProfilesUi[i];
                if (studio_tab_of(candidate) != tab || studio_front_command(candidate) >= 0 ||
                    (tab != custom && v.profileAction[i] < 0))
                    continue;
                if (!named)
                    group(tab == custom ? "Your own" : studioTabNames[tab], false);
                if (v.showMore)
                    ImGui::SetScrollHereY(0);
                v.showMore = false;
                named = true;
                if (studio_command_row(candidate.label, nullptr, studio_task_icon(candidate.command),
                                       &candidate == &p))
                    studio_pick_command(s, v, actions, i);
                RSR_TUT_CONTROL_N("remdl.card.", candidate.command);
                hover(i);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - footer - m.space_m);
    if (sui::secondary_button(v.moreCommands ? "Fewer commands" : "More commands", sui::Icon::None, {-FLT_MIN, footer}))
    {
        v.moreCommands = !v.moreCommands;
        v.showMore = v.moreCommands;
    }
    RSR_TUT_CONTROL("remdl.more_commands");
    RSR_TUT_TARGET_WINDOW("remdl.commands");
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void studio_rig_section(StudioPageUi &v)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    if (!v.model || v.model->bones.empty())
    {
        studio_heading("Bones");
        studio_dim_text(v.model ? "This model has no bones." : "Open a model to see its bones.");
        return;
    }
    const auto &model = *v.model;
    v.bone = std::clamp(v.bone, 0, int(model.bones.size()) - 1);
    const auto &bone = model.bones[size_t(v.bone)];
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
        sui::push_font_small();
        const float captionH = ImGui::GetTextLineHeight();
        sui::pop_font();
        const float h = m.space_s * 2 + captionH + m.space_xs + ImGui::GetTextLineHeight();
        ImGui::Dummy({w, h});
        auto *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, {p.x + w, p.y + h}, t.bg, m.radius_s);
        d->AddRectFilled(p, {p.x + 4 * m.scale, p.y + h}, t.accent, m.radius_s, ImDrawFlags_RoundCornersLeft);
        const float x = p.x + m.space_m + 4 * m.scale;
        sui::push_font_small();
        d->AddText({x, p.y + m.space_s}, t.dim, "Selected bone");
        sui::pop_font();
        ImGui::PushFont(sui::role_font(sui::FontRole::Brand), 0);
        sui::text_fit(d, {x, p.y + m.space_s + captionH + m.space_xs}, p.x + w - m.space_s, t.text, bone.name.c_str());
        ImGui::PopFont();
    }
    studio_heading("Bones", int(model.bones.size()));
    sui::search_field("bone-search", v.boneFilter, int(sizeof v.boneFilter), "Search bones");
    static std::vector<int> shown;
    shown.clear();
    const auto wanted = lower(v.boneFilter);
    int focus = -1;
    for (int i = 0; i < int(model.bones.size()); ++i)
        if (wanted.empty() || lower(model.bones[size_t(i)].name).find(wanted) != std::string::npos)
        {
            if (i == v.bone && v.shownBone != v.bone)
                focus = int(shown.size());
            shown.push_back(i);
        }
    v.shownBone = v.bone;
    const ImVec2 listAt = ImGui::GetCursorScreenPos();
    if (shown.empty())
        studio_dim_text("No bone has this name.");
    studio_list("bones", int(shown.size()), 7, focus, [&](int row) {
        const int i = shown[size_t(row)];
        const auto &name = model.bones[size_t(i)].name;
        if (studio_row(name, nullptr, sui::Icon::None, i == v.bone))
        {
            v.bone = v.shownBone = i;
            v.inspect = 1;
        }
        RSR_TUT_CONTROL_N("remdl.bone.", name);
    });
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    RSR_TUT_TARGET_RECT("remdl.bone", listAt, ImVec2(right, ImGui::GetCursorScreenPos().y));
    const ImVec2 boneAt = ImGui::GetCursorScreenPos();
    studio_heading("Bone");
    studio_value_row("Parent bone", bone.parent >= 0 && size_t(bone.parent) < model.bones.size()
                                        ? model.bones[size_t(bone.parent)].name
                                        : "None");
    std::string attached;
    for (const auto &attachment : model.attachments)
        if (attachment.bone == unsigned(v.bone))
            attached += (attached.empty() ? "" : ", ") + attachment.name;
    studio_value_row("Attachment", attached.empty() ? "None" : attached);
    char text[128];
    std::snprintf(text, sizeof text, "%d of %zu", v.bone, model.bones.size());
    studio_value_row("Index", text);
    std::snprintf(text, sizeof text, "%.2f  %.2f  %.2f", bone.world[3], bone.world[7], bone.world[11]);
    studio_value_row("Position", text);
    constexpr float degrees = 57.2957795f;
    std::snprintf(text, sizeof text, "%.1f  %.1f  %.1f", bone.euler[0] * degrees, bone.euler[1] * degrees,
                  bone.euler[2] * degrees);
    studio_value_row("Rotation", text);
    RSR_TUT_TARGET_RECT("remdl.bonerow", boneAt, ImVec2(right, ImGui::GetCursorScreenPos().y));
}
void studio_open_animation(State &s, StudioPageUi &v)
{
    auto file = pick();
    if (file.empty())
        return;
    if (!studio_ends_with(file, ".rseq"))
    {
        v.sequenceError.clear();
        v.sequencePending = std::async(std::launch::async, [file, python = s.python] {
            return studio_source_preview(file, python, true);
        });
        return;
    }
    try
    {
        v.clip = load_loose_animation(path_utf8(file), *v.model, *v.model);
        v.sequence = -1;
        v.playing = true;
        v.time = 0;
        v.poseDirty = true;
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void studio_sequences_section(State &s, StudioPageUi &v)
{
    const auto &m = sui::met();
    studio_heading("Sequences", int(v.sequences.size()));
    if (!v.sceneModel)
    {
        studio_dim_text("Open a model to play its animations.");
        return;
    }
    // An MDL or RMDL can hold its sequences itself; they are read when this view first shows the model.
    if (v.sequences.empty() && !v.sequencePending.valid() && v.sequencesRead != v.previewPath &&
        (studio_ends_with(v.previewPath, ".mdl") || studio_ends_with(v.previewPath, ".rmdl")))
    {
        v.sequencesRead = v.sequencesOf = v.previewPath;
        v.sequenceError.clear();
        v.sequencePending = std::async(std::launch::async, [file = v.previewPath, python = s.python] {
            return studio_source_preview(file, python, true);
        });
    }
    if (v.sequences.empty())
        studio_dim_text(v.sequencesOf.empty() ? "This model names no animations. Open one from a file."
                                              : "Reading the sequences of this model.");
    studio_list("sequences", int(v.sequences.size()), 7, -1, [&](int i) {
        const auto &entry = v.sequences[size_t(i)].entry;
        const std::string name = entry.info.name.empty() ? entry.path.stem().string() : entry.info.name;
        if (studio_row(name, nullptr, sui::Icon::None, v.sequence == i, entry.blocker.empty()))
            studio_play_sequence(s, v, i);
        RSR_TUT_CONTROL_N("remdl.sequence.", std::to_string(i));
        if (!entry.blocker.empty())
            ImGui::SetItemTooltip("%s", entry.blocker.c_str());
    });
    const bool loading = v.sequencePending.valid();
    const float half = (ImGui::GetContentRegionAvail().x - m.space_s) * .5f;
    if (sui::secondary_button(loading ? "Compiling animation" : "Open animation...", sui::Icon::Plus,
                              {half * 1.2f, 36 * m.scale}, !loading))
        studio_open_animation(s, v);
    RSR_TUT_TARGET("remdl.sequence_open");
    ImGui::SetItemTooltip("RSEQ, MDL or RMDL, or SMD, DMX or QC animation source");
    ImGui::SameLine(0, m.space_s);
    if (sui::secondary_button("Bind pose", sui::Icon::None, {-FLT_MIN, 36 * m.scale}, v.clip != nullptr))
    {
        v.clip.reset();
        v.sequence = -1;
        set_scene_model_pose(v.scene, {});
    }
    if (!v.sequenceError.empty())
        sui::hint_box(v.sequenceError.c_str(), sui::Tone::Err, sui::Icon::Error);
    if (!v.clip)
        return;
    const auto &info = animation_info(*v.clip);
    studio_heading(info.name.empty() ? "Animation" : info.name.c_str());
    if (!info.activity.empty())
        studio_value_row("Activity", info.activity);
    char text[48];
    std::snprintf(text, sizeof text, "%g fps", info.fps);
    studio_value_row("Frame rate", text);
    studio_value_row("Frames", std::to_string(info.frames));
    studio_value_row("Loop", info.looping ? "Yes" : "No");
    studio_value_row("Additive (delta)", animation_additive(info) ? "Yes" : "No");
}
void studio_materials_section(StudioPageUi &v)
{
    if (!v.sceneModel || !v.model || v.model->materials.empty())
        return;
    const auto &materials = v.model->materials;
    studio_heading("Materials", int(materials.size()));
    const auto status = scene_view_status(v.scene);
    if (v.shading == SceneShading::Textured && status.model_textured < status.model_materials)
    {
        char text[160];
        std::snprintf(text, sizeof text, "%zu of %zu found. Load the game packages in ReSearch for the rest.",
                      status.model_textured, status.model_materials);
        studio_dim_text(text);
    }
    studio_list("materials", int(materials.size()), 5, -1, [&](int i) {
        const auto &name = materials[size_t(i)].name;
        const auto slash = name.find_last_of("/\\");
        (void)studio_row(slash == std::string::npos ? name : name.substr(slash + 1), nullptr, sui::Icon::Material,
                         false);
        ImGui::SetItemTooltip("%s", name.c_str());
    });
}
bool studio_collision_field(const StudioFieldUi &u)
{
    return u.key.starts_with("bvh") || u.key.starts_with("collision");
}
void studio_field_row(State &s, StudioPageUi &v, const StudioProfileUi &profile, StudioFieldUi &u)
{
    const auto &m = sui::met();
    const bool collision = v.collisionSection && studio_collision_field(u);
    const char *label = studio_field_label(v, u);
    const std::string id = std::string("##") + label;
    ImGui::PushID(u.key.c_str());
    if (u.boolean)
    {
        bool on = *u.text == "true";
        if (ImGui::Checkbox(label, &on))
            *u.text = on ? "true" : "false";
        RSR_TUT_TARGET_N("remdl.field.", u.key);
        if (!u.help.empty())
            tip(u.help.c_str());
        ImGui::PopID();
        return;
    }
    const float x = ImGui::GetCursorPosX(), column = m.label_w;
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, sui::tok().dim);
    ImGui::TextWrapped("%s", label);
    ImGui::PopStyleColor();
    // A label wider than its column has its own line.
    if (ImGui::CalcTextSize(label).x + m.space_s < column)
        ImGui::SameLine(x + column);
    ImGui::SetNextItemWidth(-FLT_MIN);
    auto &text = *u.text;
    if (u.choice)
    {
        const char *empty = collision ? "From the QC" : "Default";
        if (ImGui::BeginCombo(id.c_str(), text.empty() ? empty : text.c_str()))
        {
            if (ImGui::Selectable(empty, text.empty()))
                text.clear();
            for (auto &choice : (*u.field)["choices"].GetArray())
                if (ImGui::Selectable(choice.GetString(), text == choice.GetString()))
                    text = choice.GetString();
            ImGui::EndCombo();
        }
    }
    else
    {
        const float browse = u.file ? ImGui::GetFrameHeight() + m.space_xs : 0;
        ImGui::SetNextItemWidth(u.file ? -browse : -FLT_MIN);
        sui::push_font_mono();
        ImGui::InputTextWithHint(id.c_str(),
                                 u.key == "out"         ? "remdl-output"
                                 : u.key == "jobs"      ? "All cores"
                                 : u.label == "QC file" ? "Drop a .qc or browse"
                                 : u.key == "input"     ? "Drop a file or browse"
                                                        : "",
                                 &text);
        sui::pop_font();
    }
    RSR_TUT_TARGET_N("remdl.field.", u.key);
    RSR_TUT_STRING_N("remdl.field.", u.key, &text); // the whole text: a long path is drawn only in part
    if (!u.help.empty())
        tip(u.help.c_str());
    if (u.file)
    {
        ImGui::SameLine(0, m.space_xs);
        if (rsr::browse_icon(u.directory))
        {
            auto selected = pick(u.directory);
            if (!selected.empty())
            {
                text = selected;
                if (u.key == "input")
                {
                    studio_push_recent(s, v, text, profile.label);
                    if (studio_file_kind(text) == 0)
                        studio_workflow().openDocument = studio_source_path(s, text);
                }
            }
        }
    }
    if (u.key == "events" && !text.empty())
        studio_event_timeline(studio_source_path(s, text));
    ImGui::PopID();
}
void studio_compile_source_controls(State &s, const V &action)
{
    const auto &m = sui::met();
    auto &workflow = studio_workflow();
    const ImVec2 sourcesStart = ImGui::GetCursorScreenPos();
    if (!workflow.error.empty())
    {
        sui::hint_box(workflow.error.c_str(), sui::Tone::Err, sui::Icon::Error);
        if (sui::link_button("Dismiss source error", sui::Icon::Close))
            workflow.error.clear();
        RSR_TUT_CONTROL("remdl.sources.dismiss");
    }
    int remove = -1;
    const int count = int(workflow.appended.size());
    studio_list("appended-source-list", count, 5, -1, [&](int i) {
        const auto &path = workflow.appended[size_t(i)];
        const auto extension = lower(path_text(path_utf8(path).extension()));
        const bool qc = extension == ".qc" || extension == ".qci";
        const float buttons = (m.icon_button + m.space_xs) * (qc ? 2 : 1);
        if (studio_row(path_text(path_utf8(path).filename()), nullptr, studio_file_icon(path), false, true, buttons) &&
            qc)
        {
            workflow.openDocument = path;
            studio_page().qcPanel = true;
        }
        ImGui::SetItemTooltip("%s", path.c_str());
        if (qc)
        {
            ImGui::SameLine(0, m.space_xs);
            if (sui::icon_button("Edit QC", sui::Icon::Edit, "Edit QC"))
            {
                workflow.openDocument = path;
                studio_page().qcPanel = true;
            }
        }
        ImGui::SameLine(0, m.space_xs);
        if (sui::icon_button("Remove", sui::Icon::Close, "Remove"))
            remove = i;
    });
    if (remove >= 0)
        workflow.appended.erase(workflow.appended.begin() + remove);
    if (auto *field = studio_ui_field(action, "collision-file"); field && !value(s, *field).empty())
    {
        const float detach = ImGui::CalcTextSize("Detach collision").x + 2 * m.space_m;
        (void)studio_row(path_text(path_utf8(value(s, *field)).filename()), nullptr, sui::Icon::Shield, false, true,
                         detach + m.space_xs);
        ImGui::SetItemTooltip("%s", value(s, *field).c_str());
        ImGui::SameLine(0, m.space_xs);
        if (sui::secondary_button("Detach collision", sui::Icon::None, {detach, m.row_h}))
            value(s, *field).clear();
        RSR_TUT_CONTROL("remdl.sources.detach");
    }
    const float width = ImGui::GetContentRegionAvail().x,
                clear = count ? ImGui::CalcTextSize("Clear sources").x + 2 * m.space_m + m.space_s : 0;
    if (sui::secondary_button("Add files", sui::Icon::Plus, {std::max(1.f, width - clear), 36 * m.scale}))
        for (const auto &path : porting_pick_files())
            studio_add_source(s, path);
    RSR_TUT_TARGET("remdl.sources.add");
    ImGui::SetItemTooltip("More meshes, QC files or models to compile into this model");
    if (count)
    {
        ImGui::SameLine(0, m.space_s);
        if (sui::secondary_button("Clear sources", sui::Icon::None, {-FLT_MIN, 36 * m.scale}))
            workflow.appended.clear();
    }
    RSR_TUT_TARGET_RECT("remdl.sources", sourcesStart,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y));
}
void studio_generated_controls(State &s)
{
    const auto &m = sui::met();
    auto &workflow = studio_workflow();
    if (workflow.generated.empty())
        return;
    const ImVec2 generatedStart = ImGui::GetCursorScreenPos();
    const int count = int(workflow.generated.size());
    studio_heading("Generated assets", count);
    int chosen = -1;
    studio_list("generated-studio-assets", count, 4, -1, [&](int row) {
        const int i = count - 1 - row; // the newest first
        const auto &item = workflow.generated[size_t(i)];
        const bool qc = item.kind == "qc", collision = item.kind == "collision";
        const char *label = qc                          ? "Send to Compile"
                            : collision                 ? "Append as collision"
                            : item.kind == "fragment" ? "Append fragment"
                                                        : "Append source";
        const float width = ImGui::CalcTextSize(label).x + 2 * m.space_m;
        if (studio_row(path_text(path_utf8(item.path).filename()), nullptr, studio_file_icon(item.path), false, true,
                       width + m.space_xs))
            studio_reveal(item.path);
        ImGui::SetItemTooltip("Show in its folder\n%s", item.path.c_str());
        ImGui::SameLine(0, m.space_xs);
        if (sui::secondary_button(label, sui::Icon::None, {width, m.row_h}))
            chosen = i;
        if (qc)
            RSR_TUT_CONTROL("remdl.generated.send");
        else if (!collision)
            RSR_TUT_CONTROL("remdl.generated.append");
    });
    RSR_TUT_TARGET_RECT("remdl.generated", generatedStart,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y));
    if (chosen < 0)
        return;
    const auto item = workflow.generated[size_t(chosen)];
    if (item.kind == "qc")
        studio_send_qc(s, item.path);
    else if (item.kind == "collision")
        studio_send_collision(s, item.path);
    else
        studio_add_source(s, item.path);
}
void studio_collision_section(State &s, StudioPageUi &v, const StudioProfileUi &p)
{
    studio_heading("Collision");
    if (v.collisionTask)
        studio_dim_text("Choose a collision here. Compile model builds it into the model.");
    for (auto &u : v.fields)
        if (studio_collision_field(u))
            studio_field_row(s, v, p, u);
}
void studio_command_box(State &s, StudioPageUi &v, const StudioProfileUi &p, const V &action)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const double now = ImGui::GetTime();
    if (now - v.commandTime > .25)
    {
        v.commandTime = now;
        studio_refresh_command(s, v, p, action);
    }
    ImGui::Dummy({0, m.space_xs});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, m.radius_m);
    ImGui::BeginChild("command", {0, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    sui::push_font_mono();
    ImGui::PushStyleColor(ImGuiCol_Text, v.commandError.empty() ? t.text : t.faint);
    ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x - m.icon_button - m.space_s);
    ImGui::TextUnformatted(v.commandError.empty() ? v.commandShown.c_str() : v.commandError.c_str());
    if (v.commandError.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", v.commandLine.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    sui::pop_font();
    if (v.commandError.empty())
    {
        ImGui::SetCursorPos({ImGui::GetWindowContentRegionMax().x - m.icon_button, m.space_xs});
        if (sui::icon_button("copy-command", sui::Icon::Copy, "Copy command"))
            ImGui::SetClipboardText(v.commandLine.c_str());
    }
    RSR_TUT_TARGET_WINDOW("remdl.command_box");
    ImGui::EndChild();
}
void studio_outputs_section(StudioPageUi &v)
{
    const auto &m = sui::met();
    if (v.outputs.empty() && v.lastOutput.empty())
        return;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    studio_heading("Last output", int(v.outputs.size()));
    studio_list("outputs", int(v.outputs.size()), 6, -1, [&](int i) {
        const auto &f = v.outputs[size_t(i)];
        if (studio_row(f.name, f.size.c_str(), f.icon, false))
            studio_reveal(f.path);
        ImGui::SetItemTooltip("Show %s in its folder", f.name.c_str());
    });
    if (!v.lastOutput.empty())
    {
        if (sui::secondary_button("Open output folder", sui::Icon::Folder, {-FLT_MIN, 36 * m.scale}))
            studio_open_output(v);
        RSR_TUT_TARGET("remdl.open_output");
    }
    RSR_TUT_TARGET_RECT("remdl.last_output", start,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y));
}
// The settings on the right: the rig or the animations in their views, then the chosen command.
void studio_properties(State &s, StudioPageUi &v, const V &actions, const StudioProfileUi &p, const V &action,
                       ImVec2 size)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const std::string_view command = p.command;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    ImGui::BeginChild("props", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (v.mode == 1)
        studio_rig_section(v);
    else if (v.mode == 2)
        studio_sequences_section(s, v);
    if (v.mode)
        ImGui::Dummy({0, m.space_s});

    const int front = studio_front_command(p);
    sui::icon(front == 0 && v.collisionTask ? sui::Icon::Shield : studio_task_icon(p.command), t.dim);
    ImGui::SameLine(0, m.space_s);
    ImGui::PushFont(sui::role_font(sui::FontRole::Brand), 0);
    ImGui::TextWrapped("%s", front == 0 && v.collisionTask ? "Generate collision" : p.label);
    ImGui::PopFont();
    RSR_TUT_TARGET("remdl.title");
    if (!v.description.empty())
        ImGui::SetItemTooltip("%s", v.description.c_str());
    if (std::string keys = ::rsr::keys::label("remdl.properties"); !keys.empty())
    {
        sui::push_font_small();
        ImGui::SameLine();
        const float x = ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(keys.c_str()).x;
        if (x > ImGui::GetCursorPosX())
        {
            ImGui::SetCursorPosX(x);
            ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
            if (sui::link_button(keys.c_str()))
                v.props = false;
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Hide the properties");
        }
        else
            ImGui::NewLine();
        sui::pop_font();
    }
    // Inspect has 1 report for models, 1 for sequences and the bone list.
    if (!v.custom && studio_tab_of(p) == 3)
        for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
        {
            const auto &candidate = studioProfilesUi[i];
            if (studio_tab_of(candidate) != 3 || v.profileAction[i] < 0)
                continue;
            if (studio_row(candidate.label, nullptr, studio_task_icon(candidate.command), &candidate == &p))
                studio_pick_command(s, v, actions, i);
            RSR_TUT_CONTROL_N("remdl.card.", candidate.command);
        }
    const bool compile = v.acceptsOutputs;
    if (!v.custom && v.target)
        studio_segments(v, compile);

    const auto has = [&](std::string_view key) {
        return std::ranges::any_of(v.fields, [&](const auto &u) { return u.key == key; });
    };
    v.collisionSection = !v.custom && has("bvh") && has("collision-proxy");
    if (v.collisionSection && v.collisionTask)
        studio_collision_section(s, v, p);
    if (compile)
        studio_heading("Source files");
    int inMore = 0;
    if (!v.custom)
        for (auto &u : v.fields)
        {
            if (v.collisionSection && studio_collision_field(u))
                continue;
            if (!u.required)
                ++inMore;
            else if (!compile || u.key == "input")
                studio_field_row(s, v, p, u);
        }
    if (compile)
    {
        studio_compile_source_controls(s, action);
        studio_heading("Model settings");
        for (auto &u : v.fields)
            if (u.required && u.key != "input" && !(v.collisionSection && studio_collision_field(u)))
                studio_field_row(s, v, p, u);
    }
    const bool requiredTail = p.tail && command == "bodygroup-create";
    if (requiredTail && v.tail)
    {
        sui::prop_label(p.tail);
        studio_ui_local_control(*v.tail, "tail", "Required source files", false, true);
    }
    if (v.custom)
    {
        sui::prop_label("Arguments");
        studio_ui_local_control(*v.extra, "extra", "--help");
    }
    const bool optionalTail = p.tail && !requiredTail && command != "append";
    const int moreCount = inMore + (v.custom ? 0 : 1) + 1 + (optionalTail ? 1 : 0);
    ImGui::PushID(p.command);
    if (v.testOpenMore)
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("more"), true);
    if (auto &tutorial = studio_tutorial(); tutorial.more >= 0)
    {
        auto *storage = ImGui::GetStateStorage();
        const ImGuiID id = ImGui::GetID("more");
        if (std::none_of(tutorial.mores.begin(), tutorial.mores.end(), [&](const auto &more) { return more.id == id; }))
            tutorial.mores.push_back({storage, id, storage->GetBool(id, false)});
        storage->SetBool(id, tutorial.more == 1);
        tutorial.more = -1;
    }
    if (sui::more_options("more", moreCount, "More settings"))
    {
        if (!v.custom)
            for (auto &u : v.fields)
                if (!u.required && !(v.collisionSection && studio_collision_field(u)))
                    studio_field_row(s, v, p, u);
        if (optionalTail && v.tail)
        {
            sui::prop_label(p.tail);
            studio_ui_local_control(*v.tail, "tail", "Additional QC options");
        }
        if (!v.custom)
        {
            sui::prop_label("Extra CLI options");
            studio_ui_local_control(*v.extra, "extra", "Additional switches");
        }
        sui::prop_label("Working folder");
        studio_ui_local_control(*v.working, "working", "Input folder by default", true);
    }
    ImGui::PopID();
    if (v.collisionSection && !v.collisionTask)
        studio_collision_section(s, v, p);
    if (v.mode == 0)
        studio_materials_section(v);
    ImGui::Dummy({0, m.space_xs});
    if (sui::secondary_button("Edit QC", sui::Icon::Edit, {-FLT_MIN, 36 * m.scale}))
        v.qcPanel = !v.qcPanel;
    RSR_TUT_CONTROL("remdl.qc_link");
    sui::push_font_small();
    if (sui::link_button(v.showCommand ? "Hide command" : "Show command", sui::Icon::Code))
    {
        v.showCommand = !v.showCommand;
        v.commandTime = -100;
    }
    RSR_TUT_CONTROL("remdl.show_command");
    studio_flow(ImGui::CalcTextSize("CLI help").x + ImGui::GetTextLineHeight() + m.space_s, m.space_m, m.space_m);
    if (sui::link_button("CLI help", sui::Icon::Info))
    {
        v.logDock = !(v.logDock && v.dockTab == 1);
        v.dockTab = 1;
        v.referenceCommand = v.custom ? "CLI basics" : p.command;
    }
    sui::pop_font();
    if (v.showCommand)
        studio_command_box(s, v, p, action);
    if (!s.error.empty())
        sui::hint_box(s.error.c_str(), sui::Tone::Err, sui::Icon::Error);
    studio_outputs_section(v);
    studio_generated_controls(s);
    ImGui::EndChild();
}
