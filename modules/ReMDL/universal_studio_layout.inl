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

void studio_sequence_row(StudioPageUi &v)
{
    const float z = sui::met().scale;
    const auto &t = sui::tok();
    const auto *info = v.clip ? &animation_info(*v.clip) : nullptr;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * z, 3 * z});
    const auto caption = [&](const char *text) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", text);
        ImGui::SameLine(0, 8 * z);
    };
    const auto nextGroup = [&](float width, bool right) {
        ImGui::SameLine(0, 24 * z);
        const float room = ImGui::GetContentRegionAvail().x;
        if (room < width)
        {
            ImGui::NewLine();
            ImGui::SetCursorPosX(8 * z);
        }
        else if (right)
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - width);
    };
    caption("Sequence");
    if (info)
    {
        if (sui::link_button(v.playing ? "Pause" : "Play", v.playing ? sui::Icon::Pause : sui::Icon::Play))
            v.playing = !v.playing;
        RSR_TUT_CONTROL("remdl.seq.play");
        ImGui::SameLine(0, 8 * z);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(240 * z, ImGui::GetContentRegionAvail().x));
        ImGui::TextUnformatted(info->name.c_str());
        ImGui::PopTextWrapPos();
    }
    else
        ImGui::TextUnformatted("None");
    const bool seekable = info && info->frames && info->fps > 0;
    char fmt[48];
    std::snprintf(fmt, sizeof fmt, "%%d of %u", info ? info->frames : 0u);
    const float frameW =
        ImGui::CalcTextSize(fmt).x + ImGui::CalcTextSize("0000").x * 2 + 2 * ImGui::GetStyle().FramePadding.x;
    nextGroup(ImGui::CalcTextSize("Frame").x + 8 * z + (seekable ? frameW : ImGui::CalcTextSize("0 of 0").x), false);
    caption("Frame");
    sui::push_font_mono();
    if (seekable)
    {
        static int frame = 1;
        frame = std::min(int(info->frames), int(v.time * info->fps + .001) + 1);
        ImGui::SetNextItemWidth(frameW);
        bool seek = ImGui::SliderInt("##frame", &frame, 1, int(info->frames), fmt);
        seek |= RSR_TUT_INT("remdl.seq.frame", &frame);
        if (seek)
        {
            v.time = (frame - 1) / double(info->fps);
            v.playing = false;
            v.poseDirty = true;
        }
    }
    else
        ImGui::TextUnformatted("0 of 0");
    sui::pop_font();
    const float speedW = ImGui::CalcTextSize("0.00").x + 2 * ImGui::GetStyle().FramePadding.x;
    const float speedWidth = ImGui::CalcTextSize("Speed").x + 8 * z + speedW + ImGui::CalcTextSize("Root motion").x +
                             ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + 12 * z;
    nextGroup(speedWidth, true);
    caption("Speed");
    sui::push_font_mono();
    ImGui::SetNextItemWidth(speedW);
    ImGui::DragFloat("##speed", &v.speed, .05f, .1f, 5.f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    (void)RSR_TUT_FLOAT("remdl.seq.speed", &v.speed);
    sui::pop_font();
    ImGui::SameLine(0, 12 * z);
    bool motion = ImGui::Checkbox("Root motion", &v.motion);
    motion |= RSR_TUT_BOOL("remdl.seq.motion", &v.motion);
    if (motion)
        v.poseDirty = true;
    ImGui::PopStyleVar();
}

void studio_inspection(StudioPageUi &v)
{
    if (!v.inspect || !v.model)
        return;
    const auto &model = *v.model;
    if (model.bones.empty())
    {
        ImGui::TextUnformatted("No bones");
        return;
    }
    v.bone = std::clamp(v.bone, 0, int(model.bones.size()) - 1);
    const auto &bone = model.bones[size_t(v.bone)];
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("M").x * 18);
    if (ImGui::BeginCombo("##bone", bone.name.c_str(), ImGuiComboFlags_HeightLarge))
    {
        for (size_t i = 0; i < model.bones.size(); ++i)
        {
            ImGui::PushID(int(i));
            if (ImGui::Selectable(model.bones[i].name.c_str(), int(i) == v.bone))
                v.bone = int(i);
            RSR_TUT_CONTROL_N("remdl.bone.", model.bones[i].name);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("remdl.bone");
    const auto &t = sui::tok();
    const auto dim = ImGui::ColorConvertU32ToFloat4(t.dim);
    const char *parent = bone.parent >= 0 && size_t(bone.parent) < model.bones.size()
                             ? model.bones[size_t(bone.parent)].name.c_str()
                             : "None";
    char text[256];
    const auto field = [&](const char *caption) {
        ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x * 3);
        if (ImGui::GetContentRegionAvail().x <
            ImGui::CalcTextSize(caption).x + ImGui::CalcTextSize(text).x + ImGui::GetStyle().ItemSpacing.x)
            ImGui::NewLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(dim, "%s", caption);
        ImGui::SameLine();
        sui::push_font_mono();
        ImGui::TextUnformatted(text);
        sui::pop_font();
    };
    std::snprintf(text, sizeof text, "%d of %zu", v.bone, model.bones.size());
    field("Index");
    std::snprintf(text, sizeof text, "%s", parent);
    field("Parent");
    std::snprintf(text, sizeof text, "%.2f  %.2f  %.2f", bone.world[3], bone.world[7], bone.world[11]);
    field("Position");
    constexpr float degrees = 57.2957795f;
    std::snprintf(text, sizeof text, "%.1f  %.1f  %.1f", bone.euler[0] * degrees, bone.euler[1] * degrees,
                  bone.euler[2] * degrees);
    field("Rotation");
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

void studio_preview_header(State &s, StudioPageUi &v)
{
    const auto &m = sui::met();
    const float z = m.scale;
    std::string keys;
    sui::push_font_small();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {6 * z, 4 * z});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4 * z, 2 * z});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, sui::tok().raised);
    ImGui::SetCursorPos({8 * z, 6 * z});
    const auto pill = ImGui::GetCursorScreenPos();
    const float pillW = 29 * z + ImGui::CalcTextSize("Preview").x + 28 * z, pillH = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(pill, {pill.x + pillW, pill.y + pillH}, sui::tok().raised, 6 * z);
    sui::draw_icon(ImGui::GetWindowDrawList(), sui::Icon::Cube, {pill.x + 14 * z, pill.y + pillH * .5f}, 13 * z,
                   sui::tok().dim);
    sui::draw_icon(ImGui::GetWindowDrawList(), sui::Icon::ChevronDown, {pill.x + pillW - 13 * z, pill.y + pillH * .5f},
                   10 * z, sui::tok().dim);
    ImGui::SetCursorPos({29 * z, 3 * z});
    if (sui::header_menu_begin("Preview"))
    {
        studio_menu_toggle("Maximize viewport", "remdl.maximize", &v.maximized);
        if (ImGui::MenuItem("Reload preview", nullptr, false, !v.previewPath.empty() && !v.pending.valid()))
        {
            v.previewPath.clear();
            v.model.reset();
            v.sceneModel = false;
        }
        sui::header_menu_end();
    }
    ImGui::SameLine(116 * z);
    if (sui::header_menu_begin("View"))
    {
        studio_menu_toggle("Properties", "remdl.properties", &v.props);
        studio_menu_toggle("QC source", "remdl.qc_panel", &v.qcPanel);
        studio_menu_toggle("Log", "remdl.log", &v.logDock);
        sui::header_menu_end();
    }
    ImGui::SameLine();
    if (sui::header_menu_begin("Model"))
    {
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
        if (ImGui::MenuItem("Grid", nullptr, v.grid))
        {
            v.grid = !v.grid;
            if (v.scene)
                set_scene_orientation_helpers(v.scene, v.grid, v.axes);
        }
        if (ImGui::MenuItem("Axes", nullptr, v.axes))
        {
            v.axes = !v.axes;
            if (v.scene)
                set_scene_orientation_helpers(v.scene, v.grid, v.axes);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Show bones", nullptr, v.bones, v.sceneModel))
        {
            v.bones = !v.bones;
            set_scene_model_bones(v.scene, v.bones);
        }
        RSR_TUT_CONTROL("remdl.model.show_bones");
        if (ImGui::MenuItem("All bone axes", nullptr, v.boneAxes, v.sceneModel))
            v.boneAxes = !v.boneAxes;
        if (ImGui::MenuItem("All bone names", nullptr, v.boneNames, v.sceneModel))
            v.boneNames = !v.boneNames;
        RSR_TUT_CONTROL("remdl.model.bone_names");
        if (ImGui::MenuItem("Bone inspect", studio_key_label("remdl.inspect", keys), v.inspect == 1, v.sceneModel))
            v.inspect = v.inspect == 1 ? 0 : 1;
        ImGui::Separator();
        if (ImGui::MenuItem("Reload preview", nullptr, false, !v.previewPath.empty() && !v.pending.valid()))
        {
            v.previewPath.clear();
            v.model.reset();
            v.sceneModel = false;
        }
        sui::header_menu_end();
    }
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < 76 * z)
        ImGui::NewLine();
    if (sui::header_menu_begin("Sequence"))
    {
        const bool loading = v.sequencePending.valid();
        for (size_t i = 0; i < v.sequences.size(); ++i)
        {
            const auto &entry = v.sequences[i].entry;
            ImGui::PushID(int(i));
            const std::string name = entry.info.name.empty() ? entry.path.stem().string() : entry.info.name;
            if (ImGui::MenuItem(name.c_str(), nullptr, v.sequence == int(i), v.sceneModel && entry.blocker.empty()))
                studio_play_sequence(s, v, int(i));
            if (!entry.blocker.empty())
                ImGui::SetItemTooltip("%s", entry.blocker.c_str());
            RSR_TUT_CONTROL_N("remdl.sequence.", std::to_string(i));
            ImGui::PopID();
        }
        if (!v.sequences.empty())
            ImGui::Separator();
        if (ImGui::MenuItem(loading ? "Compiling animation..." : "Open animation...", nullptr, false,
                            v.sceneModel && !loading))
        {
            auto file = pick();
            if (!file.empty())
            {
                if (studio_ends_with(file, ".rseq"))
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
                else
                {
                    v.sequenceError.clear();
                    v.sequencePending = std::async(std::launch::async, [file, python = s.python] {
                        return studio_source_preview(file, python, true);
                    });
                }
            }
        }
        ImGui::SetItemTooltip("RSEQ, or SMD, DMX or QC animation source (compiled with ReMDL)");
        if (ImGui::MenuItem("Bind pose", nullptr, false, v.clip && v.sceneModel))
        {
            v.clip.reset();
            v.sequence = -1;
            set_scene_model_pose(v.scene, {});
        }
        if (!v.sequenceError.empty())
        {
            ImGui::Separator();
            ImGui::PushTextWrapPos(ImGui::CalcTextSize("M").x * 32);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(sui::tok().dim), "%s", v.sequenceError.c_str());
            ImGui::PopTextWrapPos();
        }
        sui::header_menu_end();
    }
    const float width = ImGui::GetWindowWidth();
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x <
        ImGui::CalcTextSize("LOD 00Skin default").x + 2 * ImGui::GetFrameHeight() + 40 * z)
    {
        ImGui::NewLine();
        ImGui::SetCursorPosX(8 * z);
    }
    else
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), width * .5f - 96 * z));
    ImGui::BeginDisabled(!v.sceneModel);
    char label[64];
    std::snprintf(label, sizeof label, "LOD %u", v.lod);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("LOD 00").x + ImGui::GetFrameHeight() +
                            2 * ImGui::GetStyle().FramePadding.x);
    if (ImGui::BeginCombo("##lod", label))
    {
        for (auto i : v.lods)
        {
            std::snprintf(label, sizeof label, "LOD %u", i);
            if (ImGui::Selectable(label, i == v.lod))
            {
                v.lod = i;
                studio_update_hud(v);
                if (v.scene)
                    try
                    {
                        set_scene_model_lod(v.scene, std::uint32_t(i));
                    }
                    catch (const std::exception &e)
                    {
                        s.error = e.what();
                    }
            }
            RSR_TUT_CONTROL_N("remdl.lod.", std::to_string(i));
        }
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("remdl.lod");
    const auto skinName = [&](int i) -> const char * {
        if (i == 0 || !v.model || size_t(i) >= v.model->skin_names.size() || v.model->skin_names[size_t(i)].empty())
            return nullptr;
        return v.model->skin_names[size_t(i)].c_str();
    };
    if (const char *n = skinName(v.skin))
        std::snprintf(label, sizeof label, "Skin %s", n);
    else if (v.skin == 0)
        std::snprintf(label, sizeof label, "Skin default");
    else
        std::snprintf(label, sizeof label, "Skin %d", v.skin);
    ImGui::SameLine(0, 12 * z);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("Skin default").x + ImGui::GetFrameHeight() +
                            2 * ImGui::GetStyle().FramePadding.x);
    if (ImGui::BeginCombo("##skin", label))
    {
        for (int i = 0; i < v.skins; ++i)
        {
            ImGui::PushID(i);
            if (const char *n = skinName(i))
                std::snprintf(label, sizeof label, "%s", n);
            else if (i == 0)
                std::snprintf(label, sizeof label, "Default");
            else
                std::snprintf(label, sizeof label, "Skin %d", i);
            if (ImGui::Selectable(label, i == v.skin))
            {
                v.skin = i;
                if (v.scene)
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
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < 232 * z)
    {
        ImGui::NewLine();
        ImGui::SetCursorPosX(8 * z);
    }
    else
        ImGui::SetCursorPosX(width - 232 * z);
    using I = sui::Icon;
    if (studio_tool("bones", I::Graph, "Bones", v.bones))
    {
        v.bones = !v.bones;
        if (v.sceneModel)
            set_scene_model_bones(v.scene, v.bones);
    }
    RSR_TUT_CONTROL("remdl.tool.bones");
    ImGui::SameLine(0, z);
    ImGui::BeginDisabled(!v.sceneModel);
    if (studio_tool("collision", I::Shield, "Collision   Load PHY or BVH", v.collision))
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
    RSR_TUT_TARGET("remdl.tool.collision");
    ImGui::EndDisabled();
    ImGui::SameLine(0, z);
    if (studio_tool("grid", I::Grid, "Grid", v.grid))
    {
        v.grid = !v.grid;
        if (v.scene)
            set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    }
    RSR_TUT_CONTROL("remdl.tool.grid");
    ImGui::SameLine(0, 12 * z);
    if (studio_tool("axes", I::Target, "Axes", v.axes))
    {
        v.axes = !v.axes;
        if (v.scene)
            set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    }
    RSR_TUT_CONTROL("remdl.tool.axes");
    static const I icons[] = {I::Graph, I::Sphere, I::Texture};
    static const char *names[] = {"Wire", "Solid", "Textured"};
    for (int i = 0; i < 3; ++i)
    {
        ImGui::SameLine(0, i ? z : 12 * z);
        char hint[160];
        std::snprintf(hint, sizeof hint, "%s", names[i]);
        if (i == 2 && v.sceneModel)
        {
            const auto status = scene_view_status(v.scene);
            if (status.model_textured < status.model_materials)
                std::snprintf(
                    hint, sizeof hint,
                    "Textured   %zu of %zu materials resolved. Load the game packages in ReSearch for the rest.",
                    status.model_textured, status.model_materials);
        }
        if (studio_tool(names[i], icons[i], hint, v.shading == SceneShading(i)))
        {
            try
            {
                if (v.sceneModel)
                    set_scene_model_shading(v.scene, SceneShading(i));
                v.shading = SceneShading(i);
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
        }
        RSR_TUT_CONTROL_N("remdl.shading.", names[i]);
    }
    ImGui::SetCursorPosX(8 * z);
    const float sequenceTop = ImGui::GetCursorScreenPos().y;
    studio_sequence_row(v);
    RSR_TUT_TARGET_RECT("remdl.seqrow",
                        ImVec2(ImGui::GetWindowPos().x, sequenceTop),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y));
    try
    {
        studio_sequence(v);
    }
    catch (const std::exception &e)
    {
        v.clip.reset();
        s.error = e.what();
    }
    if (v.inspect && v.model)
    {
        ImGui::SetCursorPosX(8 * z);
        const float bonesTop = ImGui::GetCursorScreenPos().y;
        studio_inspection(v);
        RSR_TUT_TARGET_RECT("remdl.bonerow",
                            ImVec2(ImGui::GetWindowPos().x, bonesTop),
                            ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y));
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    sui::pop_font();
}
