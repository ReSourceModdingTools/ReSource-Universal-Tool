#include "scene_view_internal.hpp"
// Split from scene_view.cpp (build speed); see scene_view_internal.hpp.
namespace rsr
{
namespace
{
const char *const kAdsRoles[] = {"Automatic", "ADS entry", "ADS exit", "Aimed hold", "Hip-fire hold"};
const char *const kAdsRoleHelp[] = {
    "Detect ADS entry or exit from the sequence activity or name; otherwise use hip-fire.",
    "Blend ADS from 0% to 100% over this animation.", "Blend ADS from 100% to 0% over this animation.",
    "Hold ADS at 100%; the animation keeps playing.", "Hold ADS at 0%; the animation keeps playing."};
void viewmodel_projection_and_timing(scene_detail::State &s)
{
    auto &a = s.viewmodel;
    int profile = a.customAdsProfile ? 1 : 0;
    const char *profiles[] = {"From config", "Manual projection"};
    if (ImGui::Combo("Profile", &profile, profiles, 2))
        a.customAdsProfile = profile == 1;
    if (a.customAdsProfile)
    {
        ImGui::TextWrapped("Custom projection");
        ImGui::SliderFloat("Hip FOV (4:3)", &a.customHipFov, 1, 150, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("ADS FOV (4:3)", &a.customAdsFov, 1, 150, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::InputFloat3("Hip offset", a.customHipOffset);
        ImGui::InputFloat3("ADS offset", a.customAdsOffset);
        ImGui::TextWrapped("Axes: right, forward, up");
        for (int i = 0; i < 3; ++i)
        {
            if (!std::isfinite(a.customHipOffset[i]))
                a.customHipOffset[i] = 0;
            if (!std::isfinite(a.customAdsOffset[i]))
                a.customAdsOffset[i] = 0;
        }
        ImGui::SliderFloat("Offset start", &a.customOffsetStart, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Offset end", &a.customOffsetEnd, a.customOffsetStart, 1, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp);
        a.customOffsetEnd = std::max(a.customOffsetStart, a.customOffsetEnd);
    }
    else
    {
        float toggleFov;
        if (alpha::ConfigNumber(a, "zoom_toggle_fov", toggleFov))
            ImGui::Checkbox("Alternate optic zoom", &a.alternateOpticZoom);
        ImGui::TextWrapped((a.configValues.empty() && a.resolvedValues.empty())
                               ? "No resolved config supplied: normal-player hip projection, zero placement offsets."
                               : "Config-derived preview");
    }
    if (ImGui::TreeNode("Player and placement settings"))
    {
        ImGui::SliderFloat("Player FOV base", &a.playerFov, 1, 110, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Viewmodel base", &a.playerViewmodelFov, 1, 150, "%.1f deg",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Forward adjustment", &a.placementForwardBias, -20, 20, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Optional placement correction. Conditional engine placement is not inferred from config.");
        ImGui::TreePop();
    }
    const char *timing[] = {"Auto (config or animation)", "Animation duration", "Manual seconds",
                            "Animation: settling", "Config and attachments"};
    ImGui::Combo("Timing", &a.adsTiming, timing, 5);
    if (a.adsTiming == 0 || a.adsTiming == 3)
    {
        ImGui::SliderFloat("Tolerance (approx.)", &a.adsMotionTolerance, 0, 100, "%.1f%%",
                           ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Allowed remaining pose difference. Higher values settle earlier; default 5%%. This is an "
                              "approximation.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##MotionTolerance"))
            a.adsMotionTolerance = SceneViewmodelSettings{}.adsMotionTolerance;
        const char *boneName = a.adsMotionBone >= 0 && s.model && size_t(a.adsMotionBone) < s.model->bones.size()
                                   ? s.model->bones[a.adsMotionBone].name.c_str()
                                   : "Automatic weapon bone";
        if (ImGui::BeginCombo("Tracking bone", boneName))
        {
            if (ImGui::Selectable("Automatic weapon bone", a.adsMotionBone < 0))
                a.adsMotionBone = -1;
            if (s.model)
                for (size_t i = 0; i < s.model->bones.size(); ++i)
                    if (ImGui::Selectable(s.model->bones[i].name.c_str(), a.adsMotionBone == int(i)))
                        a.adsMotionBone = int(i);
            ImGui::EndCombo();
        }
        s.refreshAdsMotion();
        if (ImGui::TreeNode("Estimate details"))
        {
            ImGui::TextWrapped("%s", a.adsMotion.source.c_str());
            ImGui::TreePop();
        }
    }
    if (a.adsTiming == 2)
    {
        ImGui::InputFloat("ADS entry seconds", &a.adsEntrySeconds, 0, 0, "%.3f");
        ImGui::InputFloat("ADS exit seconds", &a.adsExitSeconds, 0, 0, "%.3f");
        a.adsEntrySeconds = std::isfinite(a.adsEntrySeconds) ? std::clamp(a.adsEntrySeconds, .001f, 60.f) : .25f;
        a.adsExitSeconds = std::isfinite(a.adsExitSeconds) ? std::clamp(a.adsExitSeconds, .001f, 60.f) : .25f;
    }
    if (a.adsProjectionMode == 0)
    {
        const bool roleOpen = ImGui::BeginCombo("Animation role", kAdsRoles[a.adsClipRole]);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Controls projection and offset in Follow animation clips mode. Does not select an "
                              "animation or change its pose.");
        if (roleOpen)
        {
            for (int role = 0; role < 5; ++role)
            {
                if (ImGui::Selectable(kAdsRoles[role], a.adsClipRole == role))
                    a.adsClipRole = role;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", kAdsRoleHelp[role]);
            }
            ImGui::EndCombo();
        }
        ImGui::TextWrapped("%s", kAdsRoleHelp[a.adsClipRole]);
        const int resolved = alpha::CurrentAdsRole(a);
        if (a.adsClipRole == 0)
            ImGui::TextDisabled("Detected: %s", kAdsRoles[resolved]);
        if (resolved == 1 || resolved == 2)
            ImGui::Text("Transition: %.3f s", alpha::CurrentAdsDuration(a));
        ImGui::Text("ADS amount: %.3f", alpha::CurrentAdsFraction(a));
    }
}
void viewmodel_fov_controls(alpha::ViewmodelState &a)
{
    const char *fovLabels[] = {"Vertical", "Horizontal (4:3 reference)", "Horizontal (viewport)",
                               "Horizontal (16:9 reference)"};
    const char *fovHelp[] = {
        "Vertical: the angle from the bottom to the top of the image. Width follows the frame's aspect ratio. "
        "This is not the game's FOV slider value.",
        "Horizontal (4:3 reference): a left-to-right angle measured for a 4:3 frame, converted to a fixed vertical "
        "angle. The measured standing hip-fire preset uses a 70-degree angle in this convention. This field is a "
        "manual override, not the game settings slider.",
        "Horizontal (viewport): the left-to-right angle of the rendered frame. With 16:9 frame disabled, narrowing "
        "the pane reveals more vertically.",
        "Horizontal (16:9 reference): a left-to-right angle measured for a 16:9 frame, converted to a fixed vertical "
        "angle. Vertical framing stays stable even when the pane changes shape."};
    const bool fovOpen = ImGui::BeginCombo("FOV convention", fovLabels[a.fovConvention]);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", fovHelp[a.fovConvention]);
    if (fovOpen)
    {
        for (int option = 0; option < 4; ++option)
        {
            if (ImGui::Selectable(fovLabels[option], a.fovConvention == option))
                a.fovConvention = option;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", fovHelp[option]);
        }
        ImGui::EndCombo();
    }
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 end(start.x + ImGui::CalcItemWidth(), start.y + ImGui::GetFrameHeight());
    const bool beginEdit =
        !a.editingFov && ImGui::IsMouseHoveringRect(start, end) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if (beginEdit)
    {
        a.editingFov = true;
        a.fovEditValue = a.verticalFov;
        ImGui::SetKeyboardFocusHere();
    }
    if (a.editingFov)
    {
        // Scalar inputs reject ImGuiInputTextFlags_EnterReturnsTrue (InputScalar asserts on it). Enter deactivates
        // the field, so the deactivation check below applies the typed value for Enter and for clicking away.
        ImGui::InputInt("Viewmodel FOV", &a.fovEditValue, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            a.editingFov = false;
        else if (!beginEdit && ImGui::IsItemDeactivated())
        {
            a.verticalFov = std::clamp(a.fovEditValue, 30, 120);
            a.editingFov = false;
        }
    }
    else
        ImGui::SliderInt("Viewmodel FOV", &a.verticalFov, 30, 120, "%d deg", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Drag in whole degrees, or double-click to type an exact FOV. Enter applies; Escape cancels. "
                          "Range: 30 to 120 degrees.");
    if (rsr::aligned_button("Reset FOV"))
    {
        a.verticalFov = SceneViewmodelSettings{}.verticalFov;
        a.editingFov = false;
    }
}
void viewmodel_help()
{
    if (!ImGui::TreeNode("Preview help"))
        return;
    auto topic = [](const char *title, const char *text) {
        ImGui::TextUnformatted(title);
        ImGui::Indent();
        ImGui::TextWrapped("%s", text);
        ImGui::Unindent();
    };
    topic("Follow animation clips", "Projection and offset follow the entry and exit timeline. Pause holds the frame; "
                                    "scrubbing updates ADS.");
    topic("Manual blend", "ADS amount controls projection and offset independently of the animation pose.");
    topic("Hip-fire and Fully ADS", "Hold a projection endpoint. Choose the matching animation pose separately.");
    topic("Animation roles",
          "Roles are shown only in Follow animation clips mode, where they drive ADS projection and positional offset. "
          "They do not choose an animation, blend its skeletal pose, or pause playback. Automatic recognizes ADS entry "
          "and exit by the selected sequence's activity or ads_in and ads_out name; other sequences use hip-fire. A "
          "manual role resets to Automatic when the sequence changes.");
    topic("Timings",
          "Auto timing uses selected config values when available, otherwise animation-derived settling. Animation "
          "duration uses (frames - 1) / FPS. Settling uses the adjustable tolerance to estimate arrival at the final "
          "camera-relative pose; unsuitable motion falls back to animation duration. Config and attachments uses the "
          "selected config baseline and checked modifiers in the displayed calculation order. Manual seconds supplies "
          "your own entry and exit timing. All sources assume frame zero starts the transition.");
    topic("Projection sources",
          "From config uses inherited zoom_fov and hip and ADS offset vectors, with selected modifiers applied in "
          "displayed order. Missing blend thresholds use a full transition (0 to 1); missing offsets use zero or hip "
          "values. Conditional placement and weapon-specific viewmodel FOV behavior are not inferred.");
    topic("Config sources",
          "Cached lists every weapon config in the loaded packages, read once per package set; Match model picks the "
          "config whose viewmodel names this model. RPAK lists weapon definitions and wrapped text configs in the "
          "loaded RPAKs, read when selected. Loose resolves #base files beside the chosen file. Sources never mix.");
    ImGui::TreePop();
}
}
bool scene_viewmodel_view_options(HWND window)
{
    auto &s = scene_detail::get(window);
    auto &a = s.viewmodel;
    ImGui::PushID(window);
    ImGui::Checkbox("First-person view", &a.firstPerson);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "First-person preview follows the viewmodel camera and game projection. Hold your selected free-roam mouse "
            "button to leave this camera and move. Enable this option again to return.");
    if (a.firstPerson)
    {
        ImGui::TextColored({1, .85f, .15f, 1}, "FIRST-PERSON VIEW");
        ImGui::Checkbox("16:9 frame", &a.widescreenFrame);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Keep the same widescreen composition as a 1920 x 1080 view. Empty margins fit it inside the Scene "
                "pane without stretching. Disable to fill the pane.");
        ImGui::Checkbox("Game projection", &a.gameHipFireProjection);
        if (a.gameHipFireProjection)
        {
            const char *modes[] = {"Follow animation clips", "Hip-fire", "Fully ADS", "Manual blend"};
            ImGui::Combo("ADS preview", &a.adsProjectionMode, modes, 4);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Follow animation time or set ADS manually. Preview help explains each mode.");
            if (a.adsProjectionMode == 3)
                ImGui::SliderFloat("ADS amount", &a.manualAdsFraction, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::TreeNodeEx("Projection and timing", ImGuiTreeNodeFlags_DefaultOpen))
            {
                viewmodel_projection_and_timing(s);
                ImGui::TreePop();
            }
        }
        else
            viewmodel_fov_controls(a);
        if (ImGui::TreeNode("Advanced view"))
        {
            const bool fromConfig = a.gameHipFireProjection && !a.customAdsProfile;
            ImGui::BeginDisabled(!fromConfig);
            ImGui::InputFloat("Game FOV scale", &a.gameFovScale, 0, 0, "%.5f");
            const SceneViewmodelSettings defaults;
            a.gameFovScale =
                std::isfinite(a.gameFovScale) ? std::clamp(a.gameFovScale, 1.f, 1.7f) : defaults.gameFovScale;
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("The game's cl_fovScale console value, not degrees. Hip-fire framing follows the "
                                  "player viewmodel base; ADS uses the engine's separate tangent ratio. Applies to the "
                                  "From config profile with Game projection.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset##GameFovScale"))
                a.gameFovScale = defaults.gameFovScale;
            ImGui::TreePop();
        }
        viewmodel_help();
        bool hasCamera = false;
        if (s.model)
            for (const auto &bone : s.model->bones)
                hasCamera |=
                    _stricmp(bone.name.c_str(), "jx_c_camera") == 0 || _stricmp(bone.name.c_str(), "jx_c_pov") == 0;
        if (!hasCamera)
            ImGui::TextWrapped("No camera bone: orbit view");
    }
    ImGui::PopID();
    return true;
}
void scene_viewmodel_config_details(HWND window)
{
    auto &a = scene_detail::get(window).viewmodel;
    ImGui::PushID(window);
    ImGui::PushID("config-details");
    if (!a.configStatus.empty())
        ImGui::TextWrapped("%s", a.configStatus.c_str());
    if (a.adsBaseline >= 0 && size_t(a.adsBaseline) < a.adsBaselines.size())
    {
        const auto &baseline = a.adsBaselines[a.adsBaseline];
        if (!baseline.viewmodel.empty())
            ImGui::TextDisabled("Viewmodel: %s", baseline.viewmodel.c_str());
        ImGui::Text("Attachments (%zu)", baseline.modifiers.size());
        for (size_t i = 0; i < baseline.modifiers.size(); ++i)
        {
            const auto &m = baseline.modifiers[i];
            bool checked = std::find(a.adsModifiers.begin(), a.adsModifiers.end(), int(i)) != a.adsModifiers.end();
            ImGui::PushID(int(i));
            ImGui::BeginDisabled(m.ambiguous);
            const auto label = m.name.substr(m.name.find_last_of('/') + 1);
            if (ImGui::Checkbox(label.c_str(), &checked))
                alpha::SetAdsModifier(a, int(i), checked);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s\nEntry: %s\nExit: %s%s", m.group.c_str(),
                                  m.entry.empty() ? "unchanged" : m.entry.c_str(),
                                  m.exit.empty() ? "unchanged" : m.exit.c_str(),
                                  m.ambiguous ? "\nUnresolved inheritance conflict" : "");
            ImGui::PopID();
        }
        if (!a.adsModifiers.empty() && ImGui::TreeNode("Modifier calculation order"))
        {
            for (size_t row = 0; row < a.adsModifiers.size(); ++row)
            {
                const auto &name = baseline.modifiers[a.adsModifiers[row]].name;
                ImGui::PushID(int(row));
                ImGui::Text("%zu. %s", row + 1, name.substr(name.find_last_of('/') + 1).c_str());
                if (row)
                {
                    ImGui::SameLine();
                    if (ImGui::ArrowButton("Earlier", ImGuiDir_Up))
                        std::swap(a.adsModifiers[row], a.adsModifiers[row - 1]);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Apply this modifier earlier.");
                }
                if (row + 1 < a.adsModifiers.size())
                {
                    ImGui::SameLine();
                    if (ImGui::ArrowButton("Later", ImGuiDir_Down))
                        std::swap(a.adsModifiers[row], a.adsModifiers[row + 1]);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Apply this modifier later.");
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        const float entry = alpha::ConfigAdsSeconds(a, true), exit = alpha::ConfigAdsSeconds(a, false);
        if (entry >= 0 && exit >= 0)
            ImGui::Text("ADS: %.3f s in, %.3f s out", entry, exit);
        else
            ImGui::TextWrapped("Timing missing: using animation length");
        if ((!baseline.entrySource.empty() || !baseline.exitSource.empty()) && ImGui::TreeNode("Sources"))
        {
            ImGui::Text("Entry: %s", baseline.entrySource.empty() ? "missing" : baseline.entrySource.c_str());
            ImGui::Text("Exit: %s", baseline.exitSource.empty() ? "missing" : baseline.exitSource.c_str());
            ImGui::TreePop();
        }
    }
    const auto &values = a.resolvedValues;
    if (!values.empty() && ImGui::TreeNode("Inspect values"))
    {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##ConfigValueFilter", "Filter scope, key or value", a.configValueFilter,
                                 sizeof(a.configValueFilter));
        const std::string filter = lower(a.configValueFilter);
        const float rows = std::min<float>(float(values.size()), 14.f);
        if (ImGui::BeginTable("Values", 4,
                              ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_RowBg,
                              ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * (rows + 1.5f))))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Scope");
            ImGui::TableSetupColumn("Key");
            ImGui::TableSetupColumn("Value");
            ImGui::TableSetupColumn("Source");
            ImGui::TableHeadersRow();
            for (const auto &[key, v] : values)
            {
                if (!filter.empty() && lower(v.scope + "\n" + v.key + "\n" + v.value).find(filter) == std::string::npos)
                    continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(v.scope.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(v.key.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%s%s", v.value.c_str(), v.ambiguous ? " (conflict)" : "");
                ImGui::TableNextColumn();
                const auto source = path_text(path_utf8(v.source).filename());
                if (v.line > 0)
                    ImGui::Text("%s:%d", source.c_str(), v.line);
                else
                    ImGui::TextUnformatted(source.c_str());
            }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    ImGui::PopID();
}
bool scene_viewmodel_tool_options(HWND window)
{
    scene_viewmodel_view_options(window);
    auto &a = scene_detail::get(window).viewmodel;
    if (!a.firstPerson)
        return true;
    ImGui::PushID(window);
    if (ImGui::TreeNode("Config and attachments"))
    {
        static char configPath[32768]{};
        ImGui::InputText("Config file", configPath, sizeof(configPath));
        if (rsr::aligned_button("Load config"))
        {
            try
            {
                load_scene_viewmodel_config(window, path_utf8(configPath));
            }
            catch (const std::exception &e)
            {
                clear_scene_viewmodel_config(window, e.what());
            }
        }
        scene_viewmodel_config_details(window);
        ImGui::TreePop();
    }
    ImGui::PopID();
    return true;
}
void scene_projection_flags(HWND window, bool &firstPerson, bool &frame, bool &game, bool apply)
{
    auto &s = scene_detail::get(window);
    auto &view = s.viewmodel;
    if (apply)
    {
        view.widescreenFrame = frame;
        view.gameHipFireProjection = game;
        s.epoch();
    }
    firstPerson = view.firstPerson;
    frame = view.widescreenFrame;
    game = view.gameHipFireProjection;
}
bool scene_viewmodel_controls(HWND window)
{
    if (!ImGui::CollapsingHeader("View and ADS##AlphaPreview"))
        return false;
    return scene_viewmodel_tool_options(window);
}
namespace
{
/* Inline row helpers for header rows: dim label, then a compact widget. */
void inline_label(const char *text)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
    ImGui::SameLine();
}
float inline_width(float width)
{
    return width > 0 ? width : ImGui::GetFontSize() * 5.5f;
}
}
void scene_orientation_helpers(HWND window, bool &grid, bool &axes)
{
    auto &s = scene_detail::get(window);
    grid = s.showGrid;
    axes = s.showAxes;
}
SceneEffectOptions scene_effect_options(HWND window)
{
    auto &s = scene_detail::get(window);
    SceneEffectOptions out;
    out.seed = s.seed;
    out.looping = s.program && s.status.ready && s.info.indefinite;
    out.window = float(s.status.window);
    out.window_least = out.looping ? std::min(1.f, s.info.window_limit) : out.window;
    out.window_limit = out.looping ? s.info.window_limit : out.window;
    out.camera_speed = s.free.speed;
    out.camera_speed_least = .25f;
    out.camera_speed_limit = 1000.f;
    std::copy_n(s.particleLighting.begin(), out.particle_lighting.size(), out.particle_lighting.begin());
    std::copy_n(s.visualizationTint.begin(), out.tint.size(), out.tint.begin());
    out.size = s.sizeScale;
    out.brightness = s.brightness;
    out.control_points = s.controlPoints;
    return out;
}
void set_scene_effect_options(HWND window, const SceneEffectOptions &value)
{
    auto &s = scene_detail::get(window);
    const auto now = scene_effect_options(window);
    const auto finite = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
    s.seed = value.seed;
    s.free.speed = std::clamp(finite(value.camera_speed, now.camera_speed), now.camera_speed_least,
                              now.camera_speed_limit);
    if (now.looping)
    {
        s.status.window = std::clamp(finite(value.window, now.window), now.window_least, now.window_limit);
        s.status.time = std::min(s.status.time, s.status.window);
    }
    for (std::size_t i = 0; i < value.particle_lighting.size(); ++i)
        s.particleLighting[i] = finite(value.particle_lighting[i], 1);
    for (std::size_t i = 0; i < value.tint.size(); ++i)
        s.visualizationTint[i] = finite(value.tint[i], 1);
    s.sizeScale = std::clamp(finite(value.size, now.size), .05f, 2.f);
    s.brightness = std::clamp(finite(value.brightness, now.brightness), .05f, 10.f);
    s.controlPoints = value.control_points;
    s.epoch();
}
SceneEnvironments scene_environments(HWND window, bool retry)
{
    auto &s = scene_detail::get(window);
    if (retry)
        s.cachedEnvironment = UINT64_MAX;
    s.updateEnvironment();
    SceneEnvironments out;
    for (const auto &item : s.environments)
        out.cubemaps.push_back({item.asset->guid, path_text(item.package->path.filename())});
    out.from_game = s.gameEnvironment.GetSRV() != nullptr;
    out.error = s.environmentError;
    return out;
}
bool scene_camera_tool_options(HWND window, float width)
{
    auto &s = scene_detail::get(window);
    ImGui::PushID(window);
    inline_label("Camera speed");
    ImGui::SetNextItemWidth(inline_width(width));
    const bool changed = ImGui::DragFloat("##camera-speed", &s.free.speed, s.free.speed * .01f + .05f, .25f, 1000.f,
                                          "%.1f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Fly camera speed. Drag, or double-click to type.");
    ImGui::PopID();
    return changed;
}
bool scene_effect_tool_options(HWND window, float width)
{
    auto &s = scene_detail::get(window);
    if (!s.program || !s.status.ready)
        return false;
    ImGui::PushID(window);
    bool changed = false;
    inline_label("Particle seed");
    int particleSeed = int(s.seed);
    ImGui::SetNextItemWidth(inline_width(width));
    if (ImGui::DragInt("##particle-seed", &particleSeed, 1, 0, (std::numeric_limits<int>::max)(), "%d",
                       ImGuiSliderFlags_AlwaysClamp))
    {
        s.seed = std::uint32_t(particleSeed);
        changed = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Repeatable preview randomness. The game uses a different random stream.");
    if (s.info.indefinite)
    {
        ImGui::SameLine(0, ImGui::GetFontSize());
        inline_label("Preview window");
        float previewWindow = float(s.status.window);
        ImGui::SetNextItemWidth(inline_width(width));
        if (ImGui::SliderFloat("##preview-window", &previewWindow, std::min(1.f, s.info.window_limit),
                               s.info.window_limit, "%.1f s"))
        {
            s.status.window = previewWindow;
            if (s.status.time > s.status.window)
                s.status.time = s.status.window;
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Looping emitter");
            if (s.info.window_limit < 120)
                ImGui::TextDisabled("Local replay limit: %.2f s", double(s.info.window_limit));
            ImGui::EndTooltip();
        }
    }
    if (changed)
        s.epoch();
    ImGui::PopID();
    return changed;
}
bool scene_visualization_options(HWND window)
{
    auto &s = scene_detail::get(window);
    if (!s.program || !s.status.ready)
        return false;
    ImGui::PushID(window);
    bool changed = false;
    changed |= ImGui::ColorEdit3("Particle lighting", s.particleLighting.data(), ImGuiColorEditFlags_Float);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "Local lighting sample for the authored Color Random blend. The game uses a world-light query.");
    changed |= ImGui::SliderFloat("Visualization size", &s.sizeScale, .05f, 2.f);
    changed |= ImGui::SliderFloat("Visualization brightness", &s.brightness, .05f, 10.f);
    changed |= ImGui::ColorEdit4("Visualization tint", s.visualizationTint.data(),
                                 ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_Float);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Tint multiplies the authored color.");
    for (auto &value : s.particleLighting)
        if (!std::isfinite(value))
            value = 1;
    for (auto &value : s.visualizationTint)
        if (!std::isfinite(value))
            value = 1;
    if (changed)
        s.epoch();
    ImGui::PopID();
    return changed;
}
bool scene_lighting_popover(HWND window)
{
    auto &s = scene_detail::get(window);
    auto &lighting = s.lighting;
    bool changed = false;
    ImGui::PushID(window);
    ImGui::PushID("lighting");
    changed |= ImGui::SliderFloat("Ambient light", &lighting.ambient, 0, 2);
    changed |= ImGui::ColorEdit3("Ambient color", lighting.ambientColor);
    changed |= ImGui::SliderFloat("Key light", &lighting.keyIntensity, 0, 4);
    changed |= ImGui::ColorEdit3("Key color", lighting.keyColor);
    changed |= ImGui::SliderFloat3("Key direction", lighting.keyDirection, -1, 1);
    changed |= ImGui::SliderFloat("Fill light", &lighting.fillIntensity, 0, 2);
    ImGui::PopID();
    ImGui::PopID();
    return changed;
}
bool scene_environment_popover(HWND window)
{
    auto &s = scene_detail::get(window);
    auto &lighting = s.lighting;
    bool changed = false;
    ImGui::PushID(window);
    ImGui::PushID("environment");
    s.updateEnvironment();
    changed |= ImGui::Checkbox("Reflections", &lighting.reflections);
    changed |= ImGui::Checkbox("Use loaded RPAK cubemap", &lighting.useGameEnvironment);
    std::string label = lighting.environmentGuid ? hex64(lighting.environmentGuid) : "Auto (studio fallback)";
    if (ImGui::BeginCombo("Environment", label.c_str()))
    {
        if (ImGui::Selectable("Auto", !lighting.environmentGuid))
        {
            lighting.environmentGuid = 0;
            changed = true;
        }
        for (auto item : s.environments)
        {
            auto itemLabel = hex64(item.asset->guid) + "  in  " + path_text(item.package->path.filename());
            if (ImGui::Selectable(itemLabel.c_str(), lighting.environmentGuid == item.asset->guid))
            {
                lighting.environmentGuid = item.asset->guid;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    changed |= ImGui::SliderFloat("Reflection strength", &lighting.reflectionStrength, 0, 2);
    ImGui::TextDisabled(s.gameEnvironment.GetSRV() ? "Reflection source: loaded HDR cubemap"
                                                   : "Reflection source: generated studio cubemap");
    if (!s.environmentError.empty())
        ImGui::TextWrapped("Cubemap unavailable: %s", s.environmentError.c_str());
    if (rsr::aligned_button("Retry cubemap"))
        s.cachedEnvironment = UINT64_MAX;
    ImGui::PopID();
    ImGui::PopID();
    return changed;
}
bool scene_post_popover(HWND window)
{
    auto &s = scene_detail::get(window);
    auto &lighting = s.lighting;
    bool changed = false;
    ImGui::PushID(window);
    ImGui::PushID("post");
    changed |= ImGui::Checkbox("Bloom", &lighting.bloom);
    ImGui::BeginDisabled(!lighting.bloom);
    changed |= ImGui::SliderFloat("Bloom strength", &lighting.bloomStrength, 0.f, 1.5f);
    changed |= ImGui::SliderFloat("Bloom threshold", &lighting.bloomThreshold, 0.1f, 4.f);
    changed |= ImGui::SliderFloat("Bloom radius", &lighting.bloomRadius, 0.5f, 3.f);
    ImGui::EndDisabled();
    changed |= ImGui::SliderFloat("Exposure", &lighting.exposure, 0.25f, 3.f);
    ImGui::PopID();
    ImGui::PopID();
    return changed;
}
/* Legacy aggregate entry points (ReSearch preview popups), built from the granular ones. */
bool scene_camera_controls(HWND window)
{
    auto &s = scene_detail::get(window);
    bool changed =
        ImGui::SliderFloat("Camera speed", &s.free.speed, .25f, 1000.f, "%.1f", ImGuiSliderFlags_Logarithmic);
    changed |= ImGui::Checkbox("Square grid", &s.showGrid);
    changed |= ImGui::Checkbox("Axis gizmo", &s.showAxes);
    return changed;
}
bool scene_effect_controls(HWND window)
{
    auto &s = scene_detail::get(window);
    if (!s.program || !s.status.ready)
        return false;
    ImGui::PushID(window);
    bool changed = false;
    int particleSeed = int(s.seed);
    if (ImGui::DragInt("Particle seed", &particleSeed, 1, 0, (std::numeric_limits<int>::max)()))
    {
        s.seed = std::uint32_t(particleSeed);
        changed = true;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Repeatable preview randomness. The game uses a different random stream.");
    if (s.info.indefinite)
    {
        float previewWindow = float(s.status.window);
        if (ImGui::SliderFloat("Preview window", &previewWindow, std::min(1.f, s.info.window_limit),
                               s.info.window_limit, "%.1f s"))
        {
            s.status.window = previewWindow;
            if (s.status.time > s.status.window)
                s.status.time = s.status.window;
            changed = true;
        }
        if (s.info.window_limit < 120)
            ImGui::TextDisabled("Local replay limit: %.2f s", double(s.info.window_limit));
        ImGui::TextDisabled("Looping emitter");
    }
    if (changed)
        s.epoch();
    ImGui::PopID();
    changed |= scene_visualization_options(window);
    return changed;
}
bool scene_lighting_controls(HWND window)
{
    bool changed = false;
    ImGui::TextUnformatted("Lighting and environment");
    changed |= scene_lighting_popover(window);
    changed |= scene_environment_popover(window);
    ImGui::Separator();
    changed |= scene_post_popover(window);
    return changed;
}
void set_scene_lighting(HWND window, const SceneLighting &value)
{
    if (!std::isfinite(value.exposure) || value.exposure < 0 || value.exposure > 32 ||
        !std::isfinite(value.bloom_strength) || value.bloom_strength < 0 || value.bloom_strength > 8 ||
        !std::isfinite(value.bloom_threshold) || value.bloom_threshold < 0 || !std::isfinite(value.bloom_radius) ||
        value.bloom_radius < .1f || value.bloom_radius > 16)
        throw Error("Scene postprocess settings exceed local finite bounds");
    for (auto v : {value.reflection_strength, value.ambient, value.key_intensity, value.fill_intensity})
        if (!std::isfinite(v) || v < 0 || v > 8)
            throw Error("Scene light strength is outside finite bounds");
    for (auto values : {value.key_direction, value.key_color, value.ambient_color})
        for (auto v : values)
            if (!std::isfinite(v) || std::abs(v) > 8)
                throw Error("Scene light color/direction is outside finite bounds");
    auto &s = scene_detail::get(window);
    s.lighting.reflections = value.reflections;
    s.lighting.useGameEnvironment = value.use_game_environment;
    s.lighting.environmentGuid = value.environment_guid;
    s.lighting.reflectionStrength = value.reflection_strength;
    s.lighting.ambient = value.ambient;
    s.lighting.keyIntensity = value.key_intensity;
    s.lighting.fillIntensity = value.fill_intensity;
    std::copy(value.key_direction.begin(), value.key_direction.end(), s.lighting.keyDirection);
    std::copy(value.key_color.begin(), value.key_color.end(), s.lighting.keyColor);
    std::copy(value.ambient_color.begin(), value.ambient_color.end(), s.lighting.ambientColor);
    s.lighting.bloom = value.bloom;
    s.lighting.exposure = value.exposure;
    s.lighting.bloomStrength = value.bloom_strength;
    s.lighting.bloomThreshold = value.bloom_threshold;
    s.lighting.bloomRadius = value.bloom_radius;
    SendMessageW(s.bloom, BM_SETCHECK, value.bloom ? BST_CHECKED : BST_UNCHECKED, 0);
    InvalidateRect(window, nullptr, FALSE);
}
SceneLighting scene_lighting_settings(HWND window)
{
    auto &l = scene_detail::get(window).lighting;
    SceneLighting out;
    out.bloom = l.bloom;
    out.exposure = l.exposure;
    out.bloom_strength = l.bloomStrength;
    out.bloom_threshold = l.bloomThreshold;
    out.bloom_radius = l.bloomRadius;
    out.reflections = l.reflections;
    out.use_game_environment = l.useGameEnvironment;
    out.environment_guid = l.environmentGuid;
    out.reflection_strength = l.reflectionStrength;
    out.ambient = l.ambient;
    out.key_intensity = l.keyIntensity;
    out.fill_intensity = l.fillIntensity;
    std::copy_n(l.keyDirection, 3, out.key_direction.begin());
    std::copy_n(l.keyColor, 3, out.key_color.begin());
    std::copy_n(l.ambientColor, 3, out.ambient_color.begin());
    return out;
}

void set_scene_effect_efficiency(HWND window, const SceneEffectEfficiency &settings)
{
    if (!std::isfinite(settings.throttled_hz) || settings.throttled_hz < .1f || settings.throttled_hz > 60 ||
        !std::isfinite(settings.max_step_seconds) || settings.max_step_seconds <= 0 || settings.max_step_seconds > 1 ||
        !std::isfinite(settings.idle_seconds) || settings.idle_seconds < .05f || settings.idle_seconds > 10)
        throw Error("Invalid effect efficiency settings");
    auto &s = scene_detail::get(window);
    s.effectEfficiency = settings;
    s.tick = s.lastRender = std::chrono::steady_clock::now();
    s.effectActivity(s.tick);
}
void set_scene_effect_visibility(HWND window, SceneEffectVisibility visibility)
{
    if (visibility != SceneEffectVisibility::visible && visibility != SceneEffectVisibility::hidden &&
        visibility != SceneEffectVisibility::uncertain)
        throw Error("Invalid effect visibility");
    auto &s = scene_detail::get(window);
    if (s.effectVisibility != visibility)
    {
        s.effectVisibility = visibility;
        s.tick = s.lastRender = std::chrono::steady_clock::now();
        s.effectEvaluation = {};
    }
    s.effectActivity(std::chrono::steady_clock::now());
}
SceneStatus scene_view_status(HWND window)
{
    auto &s = scene_detail::get(window);
    s.effectActivity(std::chrono::steady_clock::now());
    return s.status;
}
SceneReadback read_scene_view(HWND window)
{
    auto &s = scene_detail::get(window);
    try
    {
        return s.draw(true);
    }
    catch (const std::exception &error)
    {
        s.fail(error.what());
        throw;
    }
}
ID3D11ShaderResourceView *render_scene_canvas(HWND window, unsigned width, unsigned height)
{
    auto &s = scene_detail::get(window);
    if (!s.options.offscreen)
        throw Error("Scene is not an offscreen canvas");
    const auto limit = gpu_texture_limits(s.device.Get()).dimension_2d;
    if (!width || !height || width > limit || height > limit)
        throw Error("Scene canvas dimensions exceed the device texture limit");
    const auto now = std::chrono::steady_clock::now();
    s.effectActivity(now);
    if (s.program && s.effectEfficiency.enabled && s.status.effect_sleeping)
        s.tick = s.lastRender = now;
    s.canvasHeartbeat = now;
    if (s.canvasWidth != width || s.canvasHeight != height)
        s.effectEvaluation = {};
    s.canvasWidth = width;
    s.canvasHeight = height;
    try
    {
        s.resize();
        s.advance();
        s.draw();
        return s.canvas.Get();
    }
    catch (const std::exception &error)
    {
        s.fail(error.what());
        throw;
    }
}
void scene_canvas_input(HWND window, const SceneCanvasInput &input)
{
    auto &s = scene_detail::get(window);
    const float values[] = {input.look_x, input.look_y, input.forward, input.right,
                            input.up,     input.wheel,  input.seconds};
    for (float value : values)
        if (!std::isfinite(value))
            throw Error("Nonfinite scene canvas input");
    if (s.status.camera == SceneCameraMode::free_roam &&
        (input.look_x || input.look_y || input.forward || input.right || input.up))
    {
        s.viewmodel.firstPerson = false;
        s.poseRoll = 0;
        s.poseFov = 0;
    }
    s.free.Look(input.look_x, input.look_y);
    if (input.wheel != 0)
    {
        const float factor = std::exp(-std::clamp(input.wheel, -20.f, 20.f) * .12f);
        if (s.status.camera == SceneCameraMode::orbit)
            s.orbitDistance = std::clamp(s.orbitDistance * factor, .1f, (std::numeric_limits<float>::max)());
        else
            s.free.speed = std::clamp(s.free.speed / factor, .25f, 1000.f);
    }
    if (s.status.camera == SceneCameraMode::free_roam)
    {
        const float speed = s.free.speed;
        if (input.boost)
            s.free.speed = std::min(1000.f, speed * 4.f);
        s.free.Move(input.forward, input.right, input.up, std::clamp(input.seconds, 0.f, .1f));
        s.free.speed = speed;
    }
    s.updateEye();
}

}
namespace rsr
{
void scene_views_hibernate(bool suspend)
{
    std::vector<HWND> views;
    {
        std::lock_guard lock(scene_detail::views_mutex());
        views = scene_detail::windowed_views();
    }
    for (HWND v : views)
        PostMessageW(v, scene_detail::kHibernateMessage, suspend ? 1 : 0, 0);
}
void set_scene_background_loading(HWND window, bool enabled)
{
    scene_detail::get(window).backgroundLoading = enabled;
}
bool scene_views_compiling()
{
    return scene_detail::compiling_views().load() > 0;
}
unsigned scene_views_windowed()
{
    std::lock_guard lock(scene_detail::views_mutex());
    return unsigned(scene_detail::windowed_views().size());
}
unsigned scene_views_parked()
{
    return scene_detail::parked_timers.load();
}
}
