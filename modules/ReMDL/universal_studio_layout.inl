// ReMDL viewport and compact controls. Included in universal_studio_ui.inl.

bool studio_tool(const char *id, sui::Icon icon, const char *hint, bool active, bool ribbon = false)
{
    const auto &t = sui::tok();
    const float z = sui::met().scale;
    const ImVec2 size = ribbon ? ImVec2(34 * z, 34 * z) : ImVec2(28 * z, 24 * z);
    const bool hit = ImGui::InvisibleButton(id, size);
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, b, active ? t.accent : ImGui::IsItemHovered() ? t.hover : t.raised, 4 * z);
    sui::draw_icon(d, icon, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, (ribbon ? 17 : 13) * z,
                   active ? t.on_accent : t.dim);
    ImGui::SetItemTooltip("%s", hint);
    return hit;
}

void studio_background(ImVec2 a, ImVec2 size, bool grid)
{
    auto *d = ImGui::GetWindowDrawList();
    const auto &t = sui::tok();
    const ImVec2 c(a.x + size.x * .5f, a.y + size.y * .55f);
    // Interpolated tiles approximate the elliptical CSS gradient without a texture.
    const bool dark = (t.bg & 255) < 128;
    const auto color = [&](float x, float y) {
        const float r = std::min(1.f, std::hypot(x - .5f, y - .55f) / .7433f);
        const auto mix = [](ImU32 from, ImU32 to, float f) {
            auto l = ImGui::ColorConvertU32ToFloat4(from), h = ImGui::ColorConvertU32ToFloat4(to);
            return ImGui::ColorConvertFloat4ToU32(
                {l.x + (h.x - l.x) * f, l.y + (h.y - l.y) * f, l.z + (h.z - l.z) * f, 1});
        };
        if (!dark)
            return mix(t.panel, t.bg, r);
        const auto mid = IM_COL32(29, 32, 37, 255);
        return r < .6f ? mix(IM_COL32(59, 64, 72, 255), mid, r / .6f)
                       : mix(mid, IM_COL32(21, 23, 26, 255), (r - .6f) / .4f);
    };
    for (int j = 0; j < 16; ++j)
    {
        float y = j / 16.f, b = (j + 1) / 16.f;
        auto tl = color(0, y), bl = color(0, b);
        for (int i = 1; i <= 24; ++i)
        {
            float x = i / 24.f;
            auto tr = color(x, y), br = color(x, b);
            d->AddRectFilledMultiColor({a.x + size.x * ((i - 1) / 24.f), a.y + size.y * y},
                                       {a.x + size.x * x, a.y + size.y * b}, tl, tr, br, bl);
            tl = tr;
            bl = br;
        }
    }
    if (!grid)
        return;
    // Project the 40 by 22 grid onto the mockup's 55 degree floor.
    const float z = sui::met().scale, bottom = a.y + size.y, depth = size.y * .4f;
    const auto perspective = [&](float y) {
        return 400 * z / (400 * z + y * .819152f);
    };
    const auto line = sui::with_alpha(t.text, .055f);
    const float farScale = perspective(depth);
    for (float x = 0; x <= size.x; x += 40 * z)
    {
        const float dx = x - size.x * .5f;
        d->AddLine({a.x + x, bottom}, {c.x + dx * farScale, bottom - depth * .573576f * farScale}, line);
    }
    for (float y = depth; y > 0; y -= 22 * z)
    {
        const float scale = perspective(y), w = size.x * .5f * scale, screenY = bottom - y * .573576f * scale;
        d->AddLine({c.x - w, screenY}, {c.x + w, screenY}, line);
    }
}

void studio_sequence(StudioPageUi &v)
{
    if (!v.clip || !v.sceneModel)
        return;
    const auto &info = animation_info(*v.clip);
    if (v.playing && info.duration > 0)
        v.time = std::fmod(v.time + ImGui::GetIO().DeltaTime * v.speed, info.duration);
    if (!v.playing && !v.poseDirty)
        return;
    v.poseDirty = false;
    auto pose = sample_animation(*v.clip, v.time, false);
    if (v.motion)
    {
        const auto origin = sample_animation_origin(*v.clip, v.time, false);
        if (origin.present)
        {
            const float yaw = origin.yaw_degrees * std::numbers::pi_v<float> / 180.f, c = std::cos(yaw),
                        s = std::sin(yaw);
            for (auto &matrix : pose.skinning)
            {
                for (int col = 0; col < 4; ++col)
                {
                    const float x = matrix[col], y = matrix[col + 4];
                    matrix[col] = c * x - s * y;
                    matrix[col + 4] = s * x + c * y;
                }
                for (int i = 0; i < 3; ++i)
                    matrix[4 * i + 3] += origin.position[i];
            }
        }
    }
    set_scene_model_pose(v.scene, pose.skinning);
}

// Target segments, then the native outputs the chosen target can emit (both lists come from the catalog).
void studio_segments(StudioPageUi &v, bool outputs)
{
    const float z = sui::met().scale;
    const auto &t = sui::tok();
    const auto *chosen = studio_target(v.targets, *v.target);
    std::vector<size_t> shown;
    if (outputs && chosen)
        for (size_t i = 0; i < v.outputChoices.size() && i < v.outputFlags.size(); ++i)
            if (std::find(chosen->outputs.begin(), chosen->outputs.end(), v.outputChoices[i].id) !=
                chosen->outputs.end())
                shown.push_back(i);
    sui::push_font_small();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * z, 3 * z});
    const float pad = 2 * ImGui::GetStyle().FramePadding.x;
    float total = 16 * z;
    for (const auto &target : v.targets)
        total += ImGui::CalcTextSize(target.label.c_str()).x + pad;
    for (auto i : shown)
        total += ImGui::CalcTextSize(v.outputChoices[i].label.c_str()).x + pad;
    const bool inlineRow = total <= ImGui::GetContentRegionAvail().x;
    auto segment = [&](const std::string &label, bool on, const char *tip) -> bool {
        ImGui::PushStyleColor(ImGuiCol_Button, on ? t.accent : t.raised);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? t.on_accent : t.dim);
        const bool clicked =
            ImGui::Button(label.c_str(), {ImGui::CalcTextSize(label.c_str()).x + pad, ImGui::GetFrameHeight()});
        ImGui::PopStyleColor(2);
        ImGui::SetItemTooltip("%s", tip);
        return clicked;
    };
    const ImVec2 segmentsStart = ImGui::GetCursorScreenPos();
    for (size_t i = 0; i < v.targets.size(); ++i)
    {
        if (i)
            ImGui::SameLine(0, z);
        ImGui::PushID(int(i));
        if (segment(v.targets[i].label, *v.target == v.targets[i].id,
                    "Target game. ReMDL reads the source format from the input file."))
            *v.target = v.targets[i].id;
        RSR_TUT_CONTROL_N("remdl.target.", v.targets[i].id);
        ImGui::PopID();
    }
    for (size_t n = 0; n < shown.size(); ++n)
    {
        const auto i = shown[n];
        if (n)
            ImGui::SameLine(0, z);
        else if (inlineRow)
            ImGui::SameLine(0, 12 * z);
        ImGui::PushID(int(v.targets.size() + i));
        const bool on = *v.outputFlags[i] == "true";
        if (segment(v.outputChoices[i].label, on, "Click to include or skip this output"))
            *v.outputFlags[i] = on ? "false" : "true";
        RSR_TUT_CONTROL_N("remdl.output.", v.outputChoices[i].id);
        ImGui::PopID();
    }
    RSR_TUT_TARGET_RECT("remdl.targets", segmentsStart,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetItemRectMax().y));
    ImGui::PopStyleVar();
    sui::pop_font();
}

void studio_set_mode(StudioPageUi &v, int mode)
{
    if (mode == 1)
        v.inspect = 1;
    else if (v.mode == 1)
        v.inspect = 0;
    v.mode = mode;
}
void studio_set_inspect(StudioPageUi &v, bool on)
{
    v.inspect = on ? 1 : 0;
    if (on)
        v.mode = 1;
}
void studio_toggle_collision(State &s, StudioPageUi &v)
{
    try
    {
        if (v.collision)
        {
            set_scene_companion_model(v.scene, {});
            v.collision = false;
        }
        else if (auto file = pick(); !file.empty())
        {
            auto bytes = read_file(path_utf8(file));
            auto mesh = studio_ends_with(file, ".phy") ? decode_phy(bytes) : decode_bvh4(bytes);
            set_scene_companion_model(v.scene, std::make_shared<ModelPreview>(collision_preview(mesh)));
            v.collision = true;
        }
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void studio_reload_preview(StudioPageUi &v)
{
    v.previewPath.clear();
    v.model.reset();
    v.sceneModel = false;
}
void studio_display_menu(StudioPageUi &v)
{
    std::string keys;
    if (!sui::header_menu_begin("Display"))
        return;
    if (ImGui::MenuItem("Frame model", studio_key_label("remdl.frame", keys), false, v.scene != nullptr))
        reset_scene_camera(v.scene);
    if (ImGui::MenuItem("Orbit camera", studio_key_label("remdl.orbit", keys), v.orbit))
    {
        v.orbit = true;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::orbit);
    }
    if (ImGui::MenuItem("Fly camera", studio_key_label("remdl.fly", keys), !v.orbit))
    {
        v.orbit = false;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::free_roam);
    }
    RSR_TUT_CONTROL("remdl.model.fly");
    bool helpers = ImGui::MenuItem("Grid", nullptr, &v.grid);
    helpers |= ImGui::MenuItem("Axes", nullptr, &v.axes);
    if (helpers && v.scene)
        set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    ImGui::Separator();
    if (ImGui::MenuItem("Show bones", nullptr, &v.bones, v.sceneModel))
        set_scene_model_bones(v.scene, v.bones);
    RSR_TUT_CONTROL("remdl.model.show_bones");
    ImGui::MenuItem("All bone axes", nullptr, &v.boneAxes, v.sceneModel);
    ImGui::MenuItem("All bone names", nullptr, &v.boneNames, v.sceneModel);
    RSR_TUT_CONTROL("remdl.model.bone_names");
    if (ImGui::MenuItem("Bone inspect", studio_key_label("remdl.inspect", keys), v.inspect == 1, v.sceneModel))
        studio_set_inspect(v, v.inspect != 1);
    ImGui::Separator();
    if (ImGui::MenuItem("Reload preview", nullptr, false, !v.previewPath.empty() && !v.pending.valid()))
        studio_reload_preview(v);
    sui::header_menu_end();
}
// Room for `width` more on this line, else a new line.
void studio_flow(float width, float gap, float left)
{
    ImGui::SameLine(0, gap);
    if (ImGui::GetContentRegionAvail().x >= width)
        return;
    ImGui::NewLine();
    ImGui::SetCursorPosX(left);
}
float studio_checkbox_width(const char *label)
{
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
}
// The controls above the preview.
void studio_preview_strip(State &s, StudioPageUi &v)
{
    const auto &m = sui::met();
    const float z = m.scale, left = m.space_m;
    ImGui::SetCursorPos({left, m.space_s});
    if (v.mode == 0)
    {
        static const char *const names[] = {"Textured", "Shaded", "Wireframe"};
        int shading = 2 - int(v.shading);
        if (sui::segmented("shading", &shading, names, 3))
        {
            try
            {
                const auto wanted = SceneShading(2 - shading);
                if (v.sceneModel)
                    set_scene_model_shading(v.scene, wanted);
                v.shading = wanted;
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
        }
    }
    else
    {
        bool bones = v.bones || v.inspect == 1;
        if (ImGui::Checkbox("Bones", &bones))
        {
            v.bones = bones;
            if (!bones)
                v.inspect = 0;
            if (v.sceneModel)
                set_scene_model_bones(v.scene, v.bones);
        }
        RSR_TUT_CONTROL("remdl.tool.bones");
        if (v.mode == 1)
        {
            studio_flow(studio_checkbox_width("Bone names"), m.space_l, left);
            ImGui::Checkbox("Bone names", &v.boneNames);
        }
        studio_flow(studio_checkbox_width("Model"), m.space_l, left);
        ImGui::Checkbox("Model", &v.mesh);
    }
    studio_flow(ImGui::CalcTextSize("Display").x + 2 * m.space_l, m.space_m, left);
    studio_display_menu(v);
    studio_flow(57 * z, m.space_m, left);
    if (studio_tool("grid", sui::Icon::Grid, "Grid", v.grid))
    {
        v.grid = !v.grid;
        if (v.scene)
            set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    }
    RSR_TUT_CONTROL("remdl.tool.grid");
    ImGui::SameLine(0, z);
    if (studio_tool("axes", sui::Icon::Target, "Axes", v.axes))
    {
        v.axes = !v.axes;
        if (v.scene)
            set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    }
    RSR_TUT_CONTROL("remdl.tool.axes");
    const char *full = v.maximized ? "Exit full view" : "Full view";
    const float width = ImGui::CalcTextSize(full).x + ImGui::GetTextLineHeight() + 3 * m.space_m;
    studio_flow(width + m.space_m, m.space_m, left);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - width - m.space_m));
    if (sui::secondary_button(full, sui::Icon::Maximize, {width, m.control_h}))
        v.maximized = !v.maximized;
    RSR_TUT_CONTROL("remdl.full_view");
    std::string keys;
    if (const char *key = studio_key_label("remdl.maximize", keys))
        ImGui::SetItemTooltip("%s", key);
}
void studio_model_bench(State &s, StudioPageUi &v)
{
    const auto &m = sui::met();
    const float left = ImGui::GetCursorPosX();
    char label[64];
    std::vector<std::uint32_t> lods(v.lods.begin(), v.lods.end());
    if (!lods.empty())
    {
        std::vector<std::string> names;
        std::vector<const char *> labels;
        const float full = float(lods.size()) * (ImGui::CalcTextSize("LOD 0").x + 2 * m.space_m) + m.space_xs;
        const bool numbers = full > ImGui::GetContentRegionAvail().x;
        for (const auto lod : lods)
            names.push_back((numbers ? "" : "LOD ") + std::to_string(lod));
        for (const auto &name : names)
            labels.push_back(name.c_str());
        int chosen = int(std::find(lods.begin(), lods.end(), v.lod) - lods.begin());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (sui::segmented("lod", &chosen, labels.data(), int(labels.size())))
        {
            v.lod = lods[size_t(chosen)];
            studio_update_hud(v);
            try
            {
                set_scene_model_lod(v.scene, v.lod);
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
        }
        RSR_TUT_TARGET_RECT("remdl.lod", at, ImGui::GetItemRectMax());
    }
    const auto skinName = [&](int i) -> std::string {
        if (i == 0)
            return "Default skin";
        if (v.model && size_t(i) < v.model->skin_names.size() && !v.model->skin_names[size_t(i)].empty())
            return v.model->skin_names[size_t(i)];
        std::snprintf(label, sizeof label, "Skin %d", i);
        return label;
    };
    float widest = 0;
    for (int i = 0; i < v.skins; ++i)
        widest = std::max(widest, ImGui::CalcTextSize(skinName(i).c_str()).x);
    const float width = std::min(widest + ImGui::GetFrameHeight() + 2 * m.space_m, m.label_w * 2.f);
    if (!lods.empty())
        studio_flow(width, m.space_l, left);
    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(v.skins < 2);
    if (ImGui::BeginCombo("##skin", skinName(v.skin).c_str()))
    {
        for (int i = 0; i < v.skins; ++i)
        {
            ImGui::PushID(i);
            if (ImGui::Selectable(skinName(i).c_str(), i == v.skin))
            {
                v.skin = i;
                try
                {
                    set_scene_model_skin(v.scene, std::uint32_t(i));
                }
                catch (const std::exception &e)
                {
                    s.error = e.what();
                }
            }
            RSR_TUT_CONTROL_N("remdl.skin.", std::to_string(i));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("remdl.skin");
    ImGui::EndDisabled();
    studio_flow(studio_checkbox_width("Show collision"), m.space_l, left);
    bool collision = v.collision;
    if (ImGui::Checkbox("Show collision", &collision))
        studio_toggle_collision(s, v);
    RSR_TUT_TARGET("remdl.tool.collision");
    ImGui::SetItemTooltip("Shows a PHY or BVH file over the model");
}
void studio_animation_bench(State &s, StudioPageUi &v)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    if (!v.clip)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s",
                           "Choose a sequence on the right to play it.");
        return;
    }
    const auto &info = animation_info(*v.clip);
    const float left = ImGui::GetCursorPosX(),
                side = ImGui::CalcTextSize("Pause").x + ImGui::GetFontSize() + 40 * m.scale;
    if (sui::primary_button(v.playing ? "Pause" : "Play", v.playing ? sui::Icon::Pause : sui::Icon::Play,
                            {side, m.control_h}))
        v.playing = !v.playing;
    RSR_TUT_CONTROL("remdl.seq.play");
    const bool seekable = info.frames > 0 && info.fps > 0;
    const double position = seekable ? std::min(double(info.frames - 1), v.time * info.fps) : 0;
    const auto seek = [&](int frame) {
        v.time = frame / double(info.fps);
        v.playing = false;
        v.poseDirty = true;
    };
    if (seekable)
    {
        static int frame = 1;
        frame = int(position + .001) + 1;
        char format[48];
        std::snprintf(format, sizeof format, "%%d of %u", info.frames);
        const float width = ImGui::CalcTextSize(format).x + 2 * m.label_w * .5f;
        studio_flow(width, m.space_m, left);
        ImGui::SetNextItemWidth(width);
        bool moved = ImGui::SliderInt("##frame", &frame, 1, int(info.frames), format);
        moved |= RSR_TUT_INT("remdl.seq.frame", &frame);
        ImGui::SetItemTooltip("Frame");
        if (moved)
            seek(frame - 1);
    }
    static const char *const speeds[] = {"0.5x", "1x", "2x"};
    static constexpr float rates[] = {.5f, 1.f, 2.f};
    int rate = -1;
    for (int i = 0; i < 3; ++i)
        if (v.speed == rates[i])
            rate = i;
    const float number = ImGui::CalcTextSize("0.00").x + 2 * ImGui::GetStyle().FramePadding.x;
    studio_flow(ImGui::CalcTextSize("0.5x1x2x").x + 7 * m.space_m, m.space_m, left);
    if (sui::segmented("speed", &rate, speeds, 3))
        v.speed = rates[rate];
    studio_flow(number, m.space_xs, left);
    ImGui::SetNextItemWidth(number);
    ImGui::DragFloat("##speed", &v.speed, .05f, .1f, 5.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    (void)RSR_TUT_FLOAT("remdl.seq.speed", &v.speed);
    ImGui::SetItemTooltip("Speed");
    studio_flow(studio_checkbox_width("Root motion"), m.space_l, left);
    bool motion = ImGui::Checkbox("Root motion", &v.motion);
    motion |= RSR_TUT_BOOL("remdl.seq.motion", &v.motion);
    if (motion)
        v.poseDirty = true;
    if (!seekable)
        return;

    // Events are kept in the events file of Create sequence.
    auto &events = s.values["studio/sequence-create/events"];
    auto &line = studio_timeline();
    if (!line.dragging)
        studio_timeline_load(line, events.empty() ? std::string{} : studio_source_path(s, events));
    const float add = ImGui::CalcTextSize("Remove event").x + ImGui::GetFontSize() + 40 * m.scale;
    const bool chosen = line.mark >= 0 && line.mark < int(line.events.Size());
    const float both = chosen ? 2 * add + m.space_s : add;
    studio_flow(both, m.space_m, left);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - both));
    if (chosen)
    {
        if (sui::secondary_button("Remove event", sui::Icon::Trash, {add, m.control_h}))
            studio_timeline_remove(line, line.mark);
        ImGui::SameLine(0, m.space_s);
    }
    if (sui::secondary_button("Add event", sui::Icon::Plus, {add, m.control_h}))
    {
        v.eventFilter[0] = 0;
        ImGui::OpenPopup("add-event");
    }
    RSR_TUT_CONTROL("remdl.seq.add_event");
    ImGui::SetItemTooltip("%s", events.empty()
                                    ? "Adds an event at this frame. You choose the events file for it."
                                    : ("Adds an event at this frame to " +
                                       path_text(path_utf8(events).filename()) + ", the events file of Create sequence")
                                          .c_str());
    std::string wanted;
    if (ImGui::BeginPopup("add-event"))
    {
        const auto &known = studio_animation_events();
        float width = 0;
        for (const auto &event : known)
            width = std::max(width, ImGui::CalcTextSize(event.name.c_str()).x);
        width += 2 * m.space_m + ImGui::GetStyle().ScrollbarSize;
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(width);
        ImGui::InputTextWithHint("##find", "Search events", v.eventFilter, sizeof v.eventFilter);
        const auto text = lower(v.eventFilter);
        ImGui::BeginChild("names", {width, 10 * ImGui::GetTextLineHeightWithSpacing()});
        for (const auto &event : known)
            if ((text.empty() || lower(event.name).find(text) != std::string::npos) &&
                ImGui::Selectable(event.name.c_str()))
            {
                wanted = event.name;
                ImGui::CloseCurrentPopup();
            }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    if (!wanted.empty())
    {
        if (events.empty())
        {
            auto file = pick(false, true);
            if (!file.empty() && !path_utf8(file).has_extension())
                file += ".json";
            events = file;
            if (!file.empty())
                studio_timeline_load(line, studio_source_path(s, file));
        }
        if (!events.empty() && !line.unreadable)
            studio_timeline_add(line, wanted, int(position + .001));
    }
    if (!line.error.empty())
        sui::hint_box(line.error.c_str(), sui::Tone::Err, sui::Icon::Error);
    if (const int frame = studio_playback_timeline(line, position, int(info.frames)); frame >= 0)
        seek(frame);
}
// The controls under the preview, at the bottom of the viewport. Their height is known 1 frame later.
void studio_bench(State &s, StudioPageUi &v, float height)
{
    const auto &m = sui::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, sui::tok().panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    ImGui::BeginChild("bench", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (v.mode == 0)
        studio_model_bench(s, v);
    else
    {
        studio_animation_bench(s, v);
        RSR_TUT_TARGET_WINDOW("remdl.seqrow");
    }
    const float needed = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + m.space_m;
    if (v.benchH != needed && !studio_timeline().dragging)
        v.benchH = needed;
    ImGui::EndChild();
}
