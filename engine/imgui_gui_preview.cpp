// ReSearch frontend translation unit split from imgui_gui.cpp; shared types in imgui_gui_shared.hpp.
#include "imgui_gui_shared.hpp"
#include <cctype>
#include <charconv>
#include <optional>
#include <span>
namespace rsr
{
namespace igui
{
void theme(App &a)
{
    a.palette = palette_for(a.preferences);
    if (a.preferences.theme == Theme::dark)
    {
        a.palette.background = 0x181825;
        a.palette.pane = 0x313244;
        a.palette.editor = 0x11111b;
        a.palette.text = 0xcdd6f4;
        a.palette.splitter = 0x585b70;
    }
    ImGui::StyleColorsDark();
    auto &s = ImGui::GetStyle();
    s.WindowPadding = {8, 6};
    s.FramePadding = {10, 6};
    s.ItemSpacing = {7, 5};
    s.ItemInnerSpacing = {5, 4};
    s.WindowRounding = 2;
    s.ChildRounding = 2;
    s.FrameRounding = 2;
    s.PopupRounding = 3;
    s.TabRounding = 2;
    s.GrabRounding = 3;
    s.ScrollbarRounding = 6;
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 1;
    s.FrameBorderSize = 1;
    s.DockingSeparatorSize = 5;
    s.Colors[ImGuiCol_Text] = color(a.palette.text);
    s.Colors[ImGuiCol_TextDisabled] = color(0x9399b2);
    s.Colors[ImGuiCol_WindowBg] = color(a.palette.background);
    s.Colors[ImGuiCol_ChildBg] = color(a.palette.editor);
    s.Colors[ImGuiCol_PopupBg] = color(a.palette.pane);
    s.Colors[ImGuiCol_Border] = color(a.palette.splitter, .35f);
    s.Colors[ImGuiCol_FrameBg] = color(a.palette.pane);
    s.Colors[ImGuiCol_FrameBgHovered] = color(0x45475a);
    s.Colors[ImGuiCol_FrameBgActive] = color(0x585b70);
    s.Colors[ImGuiCol_TitleBg] = color(a.palette.background);
    s.Colors[ImGuiCol_TitleBgActive] = color(a.palette.pane);
    s.Colors[ImGuiCol_MenuBarBg] = color(a.palette.background);
    s.Colors[ImGuiCol_Button] = color(0x313244);
    s.Colors[ImGuiCol_ButtonHovered] = color(0x414d70);
    s.Colors[ImGuiCol_ButtonActive] = color(0x4a6092);
    s.Colors[ImGuiCol_Header] = color(0x354b75);
    s.Colors[ImGuiCol_HeaderHovered] = color(0x354b75, .7f);
    s.Colors[ImGuiCol_HeaderActive] = color(0x435d90);
    s.Colors[ImGuiCol_CheckMark] = color(0x89dceb);
    s.Colors[ImGuiCol_SliderGrab] = color(0x74c7ec);
    s.Colors[ImGuiCol_Tab] = color(a.palette.background);
    s.Colors[ImGuiCol_TabSelected] = color(a.palette.pane);
    s.Colors[ImGuiCol_TabHovered] = color(0x3c4b70);
    s.Colors[ImGuiCol_TableHeaderBg] = color(a.palette.pane);
    s.Colors[ImGuiCol_TableRowBgAlt] = color(a.palette.pane, .27f);
    s.Colors[ImGuiCol_Separator] = color(a.palette.splitter, .4f);
    s.Colors[ImGuiCol_DockingPreview] = color(0x749fe0, .4f);
    const BOOL dark = a.preferences.theme != Theme::light;
    DwmSetWindowAttribute(a.window, 20, &dark, sizeof(dark));
}
bool code_editor(App &a, std::string &text, bool editable)
{
    static CodeEditor editor;
    editor.goto_offset = a.goto_offset;
    editor.goto_length = a.goto_length;
    editor.focus = true;
    const bool changed = code_editor(editor, a.mono, text, editable);
    a.goto_offset = editor.goto_offset;
    return changed;
}
void table(App &a)
{
    auto &v = *a.view;
    if (v.columns.empty())
        return;
    if (v.document)
        patch_save_button(a, "fields");
    auto flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                 ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Hideable;
    ImGui::BeginDisabled(a.busy);
    const ImVec2 tableMin = ImGui::GetCursorScreenPos(), tableSize = ImGui::GetContentRegionAvail();
    RSR_TUT_TARGET_RECT("research.values", tableMin, (ImVec2{tableMin.x + tableSize.x, tableMin.y + tableSize.y}));
    if (ImGui::BeginTable("##values", int(v.columns.size()), flags, ImGui::GetContentRegionAvail()))
    {
        for (const auto &c : v.columns)
            ImGui::TableSetupColumn(c.c_str());
        ImGui::TableSetupScrollFreeze(0, 1);
        appearance_table_headers();
        ImGuiListClipper clip;
        clip.Begin(int(v.cells.size()), ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2);
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
            {
                ImGui::TableNextRow();
                appearance_table_row();
                ImGui::PushID(r);
                for (std::size_t c = 0; c < v.columns.size() && c < v.cells[r].size(); ++c)
                {
                    ImGui::TableSetColumnIndex(int(c));
                    ImGui::PushID(int(c));
                    auto &text = v.cells[r][c];
                    const auto index =
                        std::size_t(r) < v.fields.size() && c < v.fields[r].size() ? v.fields[r][c] : SIZE_MAX;
                    if (index != SIZE_MAX && v.document)
                    {
                        ImGui::SetNextItemWidth(-1);
                        if (v.document->fields()[index].kind == PatchKind::boolean)
                        {
                            bool value = text == "true" || text == "1";
                            const bool toggled = ImGui::Checkbox("##value", &value);
                            if (ui::tutorial::g_live)
                                RSR_TUT_TARGET_N("research.check.", v.document->fields()[index].name);
                            if (toggled)
                            {
                                text = value ? "true" : "false";
                                v.document->stage(index, text);
                            }
                        }
                        else
                        {
                            bool typed = ImGui::InputText("##value", &text);
                            typed |= RSR_TUT_STRING_N("research.cell.", std::to_string(r) + "." + std::to_string(c), &text);
                            if (typed)
                                v.document->stage(index, text);
                        }
                        hint(v.document->fields()[index].name.c_str());
                    }
                    else
                    {
                        ImGui::TextUnformatted(text.c_str());
                        if (ImGui::IsItemHovered() && text.size() > 30)
                            ImGui::SetTooltip("%s", text.c_str());
                    }
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
}
void animation_audio_controls(App &a)
{
    if (ImGui::Checkbox("Animation audio", &a.animation_sounds) && !a.animation_sounds)
        a.animation_audio.clear();
    hint("Play animation sound events through the selected bank and configured codec.");
    ImGui::TextDisabled("Audio volume");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderFloat("##audio-volume", &a.animation_volume, 0, 1);
    if (ImGui::CollapsingHeader("Audio details"))
    {
        ImGui::TextWrapped("%s", a.animation_audio.status().c_str());
        ImGui::Text("Sound events: %zu", a.audio_cues.size());
        if (a.animation_bank.empty())
            ImGui::TextWrapped("No matching sound bank selected.");
        else
            ImGui::TextWrapped("Bank: %s", path_text(a.animation_bank).c_str());
        if (ImGui::SmallButton("Select audio bank..."))
        {
            std::array<wchar_t, 32768> file{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner = a.window;
            dialog.lpstrFilter = L"Miles bank (*.mbnk)\0*.mbnk\0\0";
            dialog.lpstrFile = file.data();
            dialog.nMaxFile = DWORD(file.size());
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&dialog))
            {
                a.animation_audio.clear();
                a.animation_bank = file.data();
                a.animation_audio_key += ":" + path_text(a.animation_bank);
            }
        }
    }
}
namespace
{
// Shows the chosen blend variant outside pose blending; with pose blending every variant is sampled together.
void apply_variant(App &a)
{
    if (a.active_variant >= a.animation_variants.size())
        return;
    a.animation_uploaded = -1;
    if (a.pose_grid)
        return;
    a.animation = a.animation_variants[a.active_variant];
    set_scene_viewmodel_animation_clip(a.scene, a.animation);
    a.animation_audio.clear();
    a.audio_cues = animation_audio_cues(animation_events(*a.animation));
    a.animation_audio_key += ":" + std::to_string(a.active_variant);
    if (a.active_variant < a.companion_variants.size())
        a.companion_clip = a.companion_variants[a.active_variant];
}
// "Index: stored clip name", named from the clip's own descriptor.
std::string variant_label(const AnimationClip &clip, unsigned index)
{
    // RSX-Alpha's rule, applied to the stored descriptor name: drop the tool "_dmx" suffix and anything before the
    // sequence's own name, show underscores as spaces. Neutral additive clips are named as such.
    const auto &info = animation_info(clip);
    if (animation_neutral(info))
        return std::to_string(index) + ": ZEROANIM (neutral)";
    auto name = info.clip;
    if (const auto suffix = name.find("_dmx"); suffix != std::string::npos)
        name.resize(suffix);
    auto sequence = leaf_name(info.name);
    if (const auto dot = sequence.rfind('.'); dot != std::string::npos)
        sequence.resize(dot);
    if (const auto at = sequence.empty() ? std::string::npos : name.find(sequence); at != std::string::npos)
        name.erase(0, at);
    if (name.empty())
        name = info.name.empty() ? std::string("Unnamed animation clip") : leaf_name(info.name);
    std::replace(name.begin(), name.end(), '_', ' ');
    return std::to_string(index) + ": " + name;
}
void variant_tooltip(const AnimationClip &clip)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        return;
    const auto &info = animation_info(clip);
    ImGui::SetTooltip("%s\n%.4g fps, %u frames, %.3f s%s", (info.clip.empty() ? info.name : info.clip).c_str(),
                      info.fps, info.frames, info.duration,
                      animation_additive(info) ? "\nAdditive" : "");
}
// Variant picker: the displayed variant, or the clip whose length drives the timeline under pose blending.
void variant_combo(App &a)
{
    if (a.animation_variants.size() < 2)
        return;
    const unsigned current = std::min<unsigned>(a.active_variant, unsigned(a.animation_variants.size() - 1));
    ui::prop_label(a.pose_grid ? "Timeline" : "Variant");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##variant", variant_label(*a.animation_variants[current], current).c_str()))
    {
        for (unsigned i = 0; i < a.animation_variants.size(); ++i)
        {
            ImGui::PushID(int(i));
            if (ImGui::Selectable(variant_label(*a.animation_variants[i], i).c_str(), i == current) && i != current)
            {
                a.active_variant = i;
                apply_variant(a);
            }
            variant_tooltip(*a.animation_variants[i]);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    variant_tooltip(*a.animation_variants[current]);
}
// Over the slider just drawn (range low..high): dims the part where the sequence's blend axis (start..end) has no
// effect and marks the active span with its end values in the small font.
void blend_range_marker(float low, float high, float start, float end)
{
    const float from = std::max(low, std::min(start, end)), to = std::min(high, std::max(start, end));
    if (high <= low || to < from)
        return;
    const auto &t = ui::tok();
    const auto &m = ui::met();
    auto *draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    // Matches ImGui's slider grab travel: 2 px padding each side and half a grab at each end.
    const float grab = ImGui::GetStyle().GrabMinSize, left = min.x + 2 + grab * .5f, right = max.x - 2 - grab * .5f;
    if (right <= left)
        return;
    const float x0 = left + (from - low) / (high - low) * (right - left),
                x1 = left + (to - low) / (high - low) * (right - left);
    const ImU32 shade = ui::with_alpha(t.bg, .55f);
    if (x0 > min.x)
        draw->AddRectFilled(min, {x0, max.y}, shade, ImGui::GetStyle().FrameRounding, ImDrawFlags_RoundCornersLeft);
    if (x1 < max.x)
        draw->AddRectFilled({x1, min.y}, max, shade, ImGui::GetStyle().FrameRounding, ImDrawFlags_RoundCornersRight);
    const float line = 2 * m.scale;
    draw->AddLine({x0, min.y + line * .5f}, {x1, min.y + line * .5f}, t.accent, line);
    draw->AddLine({x0, min.y}, {x0, max.y}, t.accent, m.scale);
    draw->AddLine({x1, min.y}, {x1, max.y}, t.accent, m.scale);
    ui::push_font_small();
    char a[32], b[32];
    std::snprintf(a, sizeof a, "%g", from);
    std::snprintf(b, sizeof b, "%g", to);
    const float aw = ImGui::CalcTextSize(a).x, bw = ImGui::CalcTextSize(b).x, y = max.y + m.space_xs;
    draw->AddText({std::clamp(x0 - aw * .5f, min.x, max.x - aw), y}, t.accent, a);
    if (to > from)
        draw->AddText({std::clamp(x1 - bw * .5f, std::max(min.x, x0 + aw * .5f + m.space_s), max.x - bw), y}, t.accent,
                      b);
    ImGui::Dummy({0, ImGui::GetFontSize()});
    ui::pop_font();
}
// One pose-parameter slider over the rig parameter's full range; double-click or right-click resets to 0 (clamped).
bool pose_slider(const char *name, float *value, float low, float high, const char *tooltip)
{
    ui::prop_label(name);
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool changed = ImGui::SliderFloat("##value", value, low, high, "%.3f",
                                      ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    if (ImGui::IsItemHovered() &&
        (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
    {
        *value = std::clamp(0.f, low, high);
        changed = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", tooltip);
    return changed;
}
void pose_parameter_controls(App &a)
{
    if (!a.animation)
        return;
    const auto &rig = animation_pose_parameters(*a.animation);
    AnimationBlendGrid grid;
    bool gridRead = false;
    try
    {
        grid = animation_blend_grid(*a.animation);
        gridRead = true;
    }
    catch (const std::exception &)
    {
    }
    const bool blendable =
        gridRead && a.animation_variants.size() > 1 && (grid.axes[0].count > 1 || grid.axes[1].count > 1);
    if (rig.empty() && !blendable)
        return;
    const auto rest = [](const AnimationPoseParameter &p) {
        return std::clamp(0.f, std::min(p.start, p.end), std::max(p.start, p.end));
    };
    for (std::size_t i = a.rig_pose_values.size(); i < rig.size(); ++i)
        a.rig_pose_values.push_back(rest(rig[i]));
    a.rig_pose_values.resize(rig.size());
    ImGui::BeginDisabled(!blendable);
    bool on = a.pose_grid && blendable;
    if (ImGui::Checkbox("Pose-parameter blending", &on))
    {
        a.pose_grid = on;
        if (on)
            a.active_variant = animation_timeline_variant(a.animation_variants, a.active_variant);
        apply_variant(a);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", blendable ? "Blend the sequence's variant grid with its pose parameters. Accent "
                                            "markers show where a parameter changes the pose."
                                          : "This sequence has no variant grid; pose parameters do not drive it.");
    if (!on)
        return;
    std::array<bool, 2> drives{};
    for (unsigned axis = 0; axis < 2; ++axis)
    {
        const auto &x = grid.axes[axis];
        if (x.count < 2)
            continue;
        drives[axis] = true;
        const bool known = x.parameter >= 0 && std::size_t(x.parameter) < rig.size();
        const float low = known ? std::min(rig[x.parameter].start, rig[x.parameter].end) : std::min(x.start, x.end),
                    high = known ? std::max(rig[x.parameter].start, rig[x.parameter].end) : std::max(x.start, x.end);
        const std::string name = known && !rig[x.parameter].name.empty() ? rig[x.parameter].name
                                 : !x.name.empty()                       ? x.name
                                                                         : "Pose parameter " + std::to_string(x.parameter);
        char tip[160];
        std::snprintf(tip, sizeof tip, "Blend range %g to %g over %u keys. Double-click to reset.",
                      std::min(x.start, x.end), std::max(x.start, x.end), x.count);
        ImGui::PushID(int(axis));
        if (pose_slider(name.c_str(), &a.pose_parameters[axis], low, high, tip))
        {
            if (known)
                a.rig_pose_values[std::size_t(x.parameter)] = a.pose_parameters[axis];
            a.animation_uploaded = -1;
        }
        blend_range_marker(low, high, x.start, x.end);
        ImGui::PopID();
    }
    std::size_t others = 0;
    for (std::size_t i = 0; i < rig.size(); ++i)
        others += !((drives[0] && grid.axes[0].parameter == int(i)) || (drives[1] && grid.axes[1].parameter == int(i)));
    if (others && ImGui::TreeNode("Other rig parameters"))
    {
        dim_text("These do not drive the selected sequence; other sequences of the rig start from these values.");
        for (std::size_t i = 0; i < rig.size(); ++i)
        {
            if ((drives[0] && grid.axes[0].parameter == int(i)) || (drives[1] && grid.axes[1].parameter == int(i)))
                continue;
            const auto &p = rig[i];
            const std::string name = p.name.empty() ? "Pose parameter " + std::to_string(i) : p.name;
            ImGui::PushID(int(i) + 2);
            pose_slider(name.c_str(), &a.rig_pose_values[i], std::min(p.start, p.end), std::max(p.start, p.end),
                        "Not used by this sequence. Double-click to reset.");
            ImGui::PopID();
        }
        ImGui::TreePop();
    }
}
void set_base(App &a, unsigned variant)
{
    if (variant >= a.base_variants.size())
        return;
    a.base_variant = variant;
    a.base_animation = a.base_variants[variant];
    a.companion_base = a.view && a.view->companion ? bind_animation_model(*a.base_animation, *a.view->companion)
                                                   : std::shared_ptr<const AnimationClip>{};
    const auto &info = animation_info(*a.base_animation);
    a.base_frame = std::clamp(a.base_frame, 0.f, float(info.frames ? info.frames - 1 : 0));
    a.animation_uploaded = -1;
}
// Additive clips play over a base pose: the rig reference pose or a chosen non-additive sequence, its variant, frame
// and the additive weight.
void additive_controls(App &a)
{
    if (!a.animation || !animation_additive(animation_info(*a.animation)))
        return;
    ui::prop_label("Base");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const char *reference = "Rig reference pose (automatic)";
    const auto base = a.base_animation ? leaf_name(animation_info(*a.base_animation).name) : std::string(reference);
    if (ImGui::BeginCombo("##base", base.c_str()))
    {
        if (ImGui::Selectable(reference, !a.base_animation))
        {
            a.base_animation.reset();
            a.companion_base.reset();
            a.base_variants.clear();
            a.base_variant = 0;
            a.animation_uploaded = -1;
        }
        const auto &items = sequences(a);
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const auto &item = items[i];
            const auto *type = sequence_type(a, item);
            if (!item.blocker.empty() || item.delta || (type && animation_additive(*type)))
                continue;
            ImGui::PushID(int(i));
            if (ImGui::Selectable(leaf_name(item.name).c_str()))
            {
                auto load = item.variants;
                work(a, "animation " + item.name, [load](Result &r) {
                    r.kind = Result::base_animation;
                    r.variants = load(true);
                    for (const auto &clip : r.variants)
                        if (!animation_additive(animation_info(*clip)))
                        {
                            r.clip = clip;
                            break;
                        }
                    if (!r.clip)
                        throw Error("Choose a non-additive sequence as the base pose");
                });
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", item.name.c_str());
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("Base pose for this additive clip: a non-additive sequence of the model, or the rig "
                          "reference pose. Playing an additive sequence right after a regular one keeps that one as "
                          "the base.");
    if (a.base_animation && a.base_variants.size() > 1)
    {
        const unsigned current = std::min<unsigned>(a.base_variant, unsigned(a.base_variants.size() - 1));
        ui::prop_label("Base variant");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##base-variant", variant_label(*a.base_variants[current], current).c_str()))
        {
            for (unsigned i = 0; i < a.base_variants.size(); ++i)
            {
                const bool additive = animation_additive(animation_info(*a.base_variants[i]));
                ImGui::PushID(int(i));
                ImGui::BeginDisabled(additive);
                if (ImGui::Selectable(variant_label(*a.base_variants[i], i).c_str(), i == current))
                    set_base(a, i);
                ImGui::EndDisabled();
                variant_tooltip(*a.base_variants[i]);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        variant_tooltip(*a.base_variants[current]);
    }
    if (a.base_animation)
    {
        const auto &info = animation_info(*a.base_animation);
        ui::prop_label("Base frame");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderFloat("##base-frame", &a.base_frame, 0, float(info.frames ? info.frames - 1 : 0), "%.1f"))
            a.animation_uploaded = -1;
    }
    ui::prop_label("Additive weight");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##additive-weight", &a.additive_weight, 0, 1, "%.2f"))
        a.animation_uploaded = -1;
}
}
void animation_controls(App &a, bool options_only)
{
    ImGui::PushID("animation");
    ImGui::BeginDisabled(a.busy);
    if (!options_only)
    {
        ImGui::SetNextItemWidth(std::max(160.f, ImGui::GetContentRegionAvail().x - 110));
        const auto caption = a.animation ? animation_info(*a.animation).name : "Choose an animation...";
        if (ImGui::BeginCombo("##clip", caption.c_str()))
        {
            ImGui::InputTextWithHint("##filter", "Filter linked animations...", &a.animation_filter);
            const auto query = lower(a.animation_filter);
            std::vector<Ref> refs;
            for (auto ref : a.view->animations)
            {
                const auto &asset = a.data->packages[ref.package].assets[ref.asset];
                if (query.empty() || lower(asset.name).find(query) != std::string::npos)
                    refs.push_back(ref);
            }
            if (refs.empty())
                ImGui::TextDisabled("No matching declared animations are loaded.");
            ImGuiListClipper clip;
            clip.Begin(int(refs.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    auto ref = refs[i];
                    const auto &asset = a.data->packages[ref.package].assets[ref.asset];
                    ImGui::PushID(i);
                    if (ImGui::Selectable(asset.name.c_str()))
                    {
                        auto data = a.data;
                        auto view = a.view;
                        work(a, "animation " + asset.name, [data, view, ref](Result &r) {
                            r.kind = Result::animation;
                            r.sequence = ref;
                            r.variants = load_variants(*data, ref, *view);
                            r.clip = r.variants.front();
                        });
                    }
                    ImGui::PopID();
                }
            ImGui::EndCombo();
        }
        hint("Animation GUIDs come from the model and loaded rig libraries; incompatible clips are rejected.");
        if (!a.view->loose_animations.empty())
        {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("Loose sequences",
                                  a.animation ? animation_info(*a.animation).name.c_str() : "Choose a sequence..."))
            {
                for (const auto &entry : a.view->loose_animations)
                {
                    ImGui::PushID(path_text(entry.path).c_str());
                    ImGui::BeginDisabled(!entry.blocker.empty());
                    if (ImGui::Selectable(entry.info.name.c_str()))
                    {
                        auto view = a.view;
                        auto path = entry.path;
                        work(a, "animation " + entry.info.name, [view, path](Result &r) {
                            r.kind = Result::animation;
                            r.variants = load_loose_variants(*view, path);
                            r.clip = r.variants.front();
                        });
                    }
                    ImGui::EndDisabled();
                    if (!entry.blocker.empty())
                        hint(entry.blocker.c_str());
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        if (a.view->studio_source && !a.view->studio_animations.empty())
        {
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("Embedded sequences",
                                  a.animation ? animation_info(*a.animation).name.c_str() : "Choose a sequence..."))
            {
                ImGui::InputTextWithHint("##studio-filter", "Filter sequences...", &a.animation_filter);
                const auto query = lower(a.animation_filter);
                for (const auto &entry : a.view->studio_animations)
                {
                    if (!query.empty() && lower(entry.info.name).find(query) == std::string::npos)
                        continue;
                    ImGui::PushID(int(entry.index));
                    ImGui::BeginDisabled(!entry.blocker.empty());
                    if (ImGui::Selectable(entry.info.name.c_str()))
                    {
                        auto source = a.view->studio_source;
                        auto model = a.view->model;
                        auto index = entry.index;
                        work(a, "animation " + entry.info.name, [source, model, index](Result &r) {
                            r.kind = Result::animation;
                            r.variants = load_studio_variants(*source, *model, index);
                            r.clip = r.variants.front();
                        });
                    }
                    ImGui::EndDisabled();
                    if (!entry.blocker.empty())
                        hint(entry.blocker.c_str());
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        ImGui::SameLine();
        if (rsr::aligned_button("Bind pose"))
        {
            a.animation.reset();
            set_scene_viewmodel_animation_clip(a.scene, {});
            a.animation_playing = false;
            a.animation_uploaded = -1;
            set_scene_model_pose(a.scene, {});
        }
        if (a.animation)
        {
            const auto &info = clock_info(a);
            if (rsr::aligned_button(a.animation_playing ? "Pause" : "Play"))
                a.animation_playing = !a.animation_playing;
            ImGui::SameLine();
            if (rsr::aligned_button("Restart"))
            {
                a.animation_time = 0;
                a.animation_uploaded = -1;
            }
            ImGui::SameLine();
            ImGui::Checkbox("Loop", &a.animation_loop);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            float time = float(a.animation_time);
            if (ImGui::SliderFloat("##time", &time, 0, float(info.duration), "%.3f s"))
                a.animation_time = time;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85);
            ImGui::SliderFloat("Speed", &a.animation_speed, .1f, 3, "%.1fx");
            ImGui::TextDisabled("%u frames   %.2f FPS   %s", info.frames, info.fps, info.activity.c_str());
        }
    }
    variant_combo(a);
    pose_parameter_controls(a);
    additive_controls(a);
    ImGui::EndDisabled();
    ImGui::PopID();
}
const std::vector<AnimationEvent> &animation_event_list(App &a)
{
    if (a.event_clip.lock() != a.animation)
    {
        a.event_clip = a.animation;
        a.animation_event_list.clear();
        a.event_cues.clear();
        if (a.animation)
            try
            {
                a.animation_event_list = animation_events(*a.animation);
            }
            catch (const std::exception &)
            {
                a.animation_event_list.clear();
            }
        // Every event is a cue for the audio crossing rule, so the log, highlights and sounds fire identically.
        for (const auto &event : a.animation_event_list)
            a.event_cues.push_back({event.cycle, event.name, false});
        a.event_fires.assign(a.animation_event_list.size(), {});
        a.event_was_playing = false;
    }
    return a.animation_event_list;
}
namespace
{
// How long a crossed event stays highlighted in the Events list (UI fade, not playback state).
constexpr double event_highlight_seconds = 1.0;
std::string upper_text(std::string text)
{
    for (auto &c : text)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    return text;
}
std::vector<std::string> option_words(const std::string &options)
{
    std::vector<std::string> words;
    std::string word;
    for (char c : options + ' ')
        if (std::isspace(static_cast<unsigned char>(c)) || c == ',')
        {
            if (!word.empty())
                words.push_back(std::move(word));
            word.clear();
        }
        else
            word += c;
    return words;
}
// The choice the user picked in the Bodygroups controls (the preview's own state, 0 when untouched).
unsigned user_body(const App &a, unsigned part, const PreviewBodypart &group)
{
    const auto found = a.model_bodies.find(part);
    const unsigned choice = found != a.model_bodies.end() ? found->second : 0;
    return group.models.empty() ? 0 : std::min(choice, unsigned(group.models.size() - 1));
}
// Bodygroup events: the event name says BODYGROUP and the options name the bodygroup, resolved by name against the
// model's bodyparts. HIDE selects the bodygroup's blank choice, SHOW returns to the shown (user) choice, otherwise
// the second option word is the choice index.
struct EventBody
{
    bool bodygroup = false, resolved = false;
    unsigned part = 0, choice = 0;
    std::string note;
};
EventBody event_body(const App &a, const AnimationEvent &event)
{
    EventBody out;
    const auto name = upper_text(event.name);
    if (name.find("BODYGROUP") == std::string::npos)
        return out;
    out.bodygroup = true;
    const ModelPreview *model = a.view && a.view->model ? a.view->model.get() : nullptr;
    const auto words = option_words(event.options);
    if (!model)
    {
        out.note = "No model to apply it to";
        return out;
    }
    if (words.empty())
    {
        out.note = "The event options name no bodygroup";
        return out;
    }
    const auto want = upper_text(words[0]);
    std::optional<std::size_t> part;
    std::size_t partial = 0, partial_at = 0;
    for (std::size_t i = 0; i < model->bodyparts.size() && !part; ++i)
    {
        const auto have = upper_text(model->bodyparts[i].name);
        if (have == want)
            part = i;
        else if (!have.empty() && have.find(want) != std::string::npos)
            ++partial, partial_at = i;
    }
    if (!part && partial == 1)
        part = partial_at;
    if (!part)
    {
        out.note = partial ? "Bodygroup " + words[0] + " matches " + std::to_string(partial) + " bodygroups"
                           : "The model has no bodygroup named " + words[0];
        return out;
    }
    const auto &group = model->bodyparts[*part];
    out.part = unsigned(*part);
    if (group.models.empty())
    {
        out.note = "Bodygroup " + group.name + " has no choices";
        return out;
    }
    if (name.ends_with("HIDE"))
    {
        const auto blank = std::find_if(group.models.begin(), group.models.end(),
                                        [](const std::string &choice) { return choice.empty(); });
        if (blank == group.models.end())
        {
            out.note = "Bodygroup " + group.name + " has no blank choice to hide with";
            return out;
        }
        out.choice = unsigned(blank - group.models.begin());
    }
    else if (name.ends_with("SHOW"))
    {
        out.choice = user_body(a, out.part, group);
        if (group.models[out.choice].empty())
        {
            const auto shown = std::find_if(group.models.begin(), group.models.end(),
                                            [](const std::string &choice) { return !choice.empty(); });
            if (shown == group.models.end())
            {
                out.note = "Bodygroup " + group.name + " has only blank choices";
                return out;
            }
            out.choice = unsigned(shown - group.models.begin());
        }
    }
    else
    {
        unsigned value = 0;
        const auto *first = words.size() > 1 ? words[1].data() : nullptr;
        if (!first || std::from_chars(first, first + words[1].size(), value).ec != std::errc{} ||
            value >= group.models.size())
        {
            out.note = "The event options give no valid choice for bodygroup " + group.name;
            return out;
        }
        out.choice = value;
    }
    out.resolved = true;
    return out;
}
// What the preview does with an event, in plain words.
std::string event_effect(const App &a, const AnimationEvent &event)
{
    const auto cues = animation_audio_cues(std::span<const AnimationEvent>(&event, 1));
    if (!cues.empty())
    {
        if (!a.animation_sounds)
            return "Sound, preview sound is off";
        return cues.front().stop ? "Stops the sound" : "Plays the sound";
    }
    const auto body = event_body(a, event);
    if (body.bodygroup)
    {
        if (!body.resolved)
            return body.note;
        const auto &group = a.view->model->bodyparts[body.part];
        return group.name + " set to " + std::to_string(body.choice) +
               (group.models[body.choice].empty() ? " (blank)" : "");
    }
    return "Needs game state, shown here only";
}
}
bool animation_event_lit(const App &a, std::size_t index)
{
    return index < a.event_fires.size() && a.event_fires[index].at >= 0 &&
           ImGui::GetTime() - a.event_fires[index].at < event_highlight_seconds;
}
namespace
{
// Firing log: the audio crossing rule over every event, so loops, seeks and cycle 0 behave as the sounds do.
void animation_event_tick(App &a, double before, double duration, double advance)
{
    const auto &events = animation_event_list(a);
    if (a.event_fires.size() != events.size() || (!a.animation_playing && a.animation_time == 0))
        a.event_fires.assign(events.size(), {});
    if (a.animation_playing && duration > 0 && !events.empty())
    {
        const bool seek = std::abs(before - a.event_expected) > .01;
        const bool initial = (!a.event_was_playing || seek) && before == 0;
        const double now = ImGui::GetTime();
        for (auto index :
             animation_audio_crossings(a.event_cues, before / duration, advance / duration, a.animation_loop, initial))
        {
            a.event_fires[index].at = now;
            ++a.event_fires[index].count;
        }
    }
    a.event_was_playing = a.animation_playing;
    a.event_expected = a.animation_time;
}
// Bodygroup state at the current playhead: every resolved bodygroup event up to the current cycle, in cycle order,
// over the user's choices. Stopped, bind pose and sequence changes restore the user's choices.
void animation_event_bodygroups(App &a)
{
    const auto model = a.view ? a.view->model : std::shared_ptr<const ModelPreview>{};
    if (a.event_model.lock() != model)
    {
        a.event_bodies.clear();
        a.event_model = model;
    }
    if (!model)
        return;
    std::map<unsigned, unsigned> want;
    const auto &events = animation_event_list(a);
    if (a.animation && !events.empty() && (a.animation_playing || a.animation_time > 0))
    {
        const auto &clock = clock_info(a);
        const double cycle = clock.duration > 0 ? std::clamp(a.animation_time / clock.duration, 0.0, 1.0) : 0.0;
        std::vector<std::size_t> order(events.size());
        for (std::size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t l, std::size_t r) { return events[l].cycle < events[r].cycle; });
        for (auto index : order)
        {
            if (double(events[index].cycle) > cycle)
                break;
            const auto body = event_body(a, events[index]);
            if (body.resolved)
                want[body.part] = body.choice;
        }
    }
    std::map<unsigned, std::array<unsigned, 2>> applied;
    for (const auto &[part, choice] : want)
    {
        if (part >= model->bodyparts.size())
            continue;
        const unsigned user = user_body(a, part, model->bodyparts[part]);
        if (choice == user)
            continue;
        const auto old = a.event_bodies.find(part);
        // Reapply when the override changed or the Bodygroups controls set the scene since it was applied.
        if (old == a.event_bodies.end() || old->second[0] != choice || old->second[1] != user)
            set_scene_model_body(a.scene, part, choice);
        applied[part] = {choice, user};
    }
    for (const auto &[part, state] : a.event_bodies)
        if (!applied.contains(part) && part < model->bodyparts.size())
            set_scene_model_body(a.scene, part, user_body(a, part, model->bodyparts[part]));
    a.event_bodies = std::move(applied);
}
// Events list of the Sequences tab: every event with frame, cycle, name and options; crossed events highlight as
// playback passes them and a row click seeks there. Below it, the firing log with what the preview did.
void sequence_events_section(App &a)
{
    const auto &events = animation_event_list(a);
    if (!ui::section_header("Events", int(events.size()), true))
        return;
    if (events.empty())
    {
        dim_text("This sequence has no events.");
        return;
    }
    const auto &clock = clock_info(a);
    const double last = clock.frames ? double(clock.frames - 1) : 0.0;
    auto hot = [&](std::size_t i) { return animation_event_lit(a, i); };
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##sequence-events", 4, flags))
    {
        ImGui::TableSetupColumn("Frame", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Cycle", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Options", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableHeadersRow();
        char text[32];
        for (std::size_t i = 0; i < events.size(); ++i)
        {
            const auto &event = events[i];
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            const bool lit = hot(i);
            if (lit)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ui::tok().accent_soft);
            ImGui::TableNextColumn();
            std::snprintf(text, sizeof text, "%ld", std::lround(std::clamp(double(event.cycle), 0.0, 1.0) * last));
            if (ImGui::Selectable(text, lit, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
            {
                a.animation_time = std::clamp(double(event.cycle), 0.0, 1.0) * clock.duration;
                a.restore_frame = true;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", (event_effect(a, event) + "\nClick to go to this event").c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", event.cycle);
            ImGui::TableNextColumn();
            if (lit)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().accent);
            ImGui::TextWrapped("%s", event.name.empty() ? std::to_string(event.event).c_str() : event.name.c_str());
            if (lit)
                ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            if (event.options.empty())
                ImGui::TextDisabled("None");
            else
                ImGui::TextWrapped("%s", event.options.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // Firing log: each fired event once, newest first; recent firings stand out, older ones dim.
    std::vector<std::size_t> fired;
    for (std::size_t i = 0; i < a.event_fires.size() && i < events.size(); ++i)
        if (a.event_fires[i].at >= 0)
            fired.push_back(i);
    std::stable_sort(fired.begin(), fired.end(),
                     [&](std::size_t l, std::size_t r) { return a.event_fires[l].at > a.event_fires[r].at; });
    ui::section_title("Fired", int(fired.size()));
    if (fired.empty())
    {
        dim_text(a.animation_playing ? "No event crossed yet." : "Play the sequence to fire its events.");
        return;
    }
    for (auto i : fired)
    {
        const auto &event = events[i];
        const auto &fire = a.event_fires[i];
        std::string line = event.name.empty() ? std::to_string(event.event) : event.name;
        if (fire.count > 1)
            line += "  x" + std::to_string(fire.count);
        ImGui::PushID(int(i));
        ImGui::PushStyleColor(ImGuiCol_Text, hot(i) ? ui::tok().accent : ui::tok().text);
        ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopStyleColor();
        dim_text(event_effect(a, event).c_str());
        ImGui::PopID();
    }
}
// Autolayers and IK of the Sequences tab: the simulation toggle, each autolayer with its current weight and cycle,
// each IK rule with its chain, type and weight, and what the stored data cannot drive.
void sequence_simulation_section(App &a)
{
    const auto &s = a.simulation_state;
    if (!ui::section_header("Autolayers and IK", int(s.layers.size() + s.rules.size()), true))
        return;
    if (ImGui::Checkbox("Simulate autolayers and IK", &a.animation_simulate))
        a.animation_uploaded = -1;
    hint("Off previews the stored clip alone, as RSX-Alpha does.");
    if (!a.simulation_error.empty())
        dim_text(a.simulation_error.c_str());
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    auto note = [](const std::string &text) {
        if (text.empty())
            return;
        ImGui::TextDisabled("%s", text.c_str());
    };
    ui::section_title("Autolayers", int(s.layers.size()));
    if (s.layers.empty())
        dim_text("This sequence has no autolayers.");
    else if (ImGui::BeginTable("##sequence-layers", 3, flags))
    {
        ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Weight", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("Cycle", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < s.layers.size(); ++i)
        {
            const auto &layer = s.layers[i];
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Indent(float(layer.depth) * ui::met().space_m + 0.001f);
            if (layer.active)
                ImGui::TextWrapped("%s", leaf_name(layer.name).c_str());
            else
                ImGui::TextDisabled("%s", leaf_name(layer.name).c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s%s%s", layer.name.c_str(), layer.parent.empty() ? "" : "\nLayered on ",
                                  leaf_name(layer.parent).c_str());
            note(layer.note);
            ImGui::Unindent(float(layer.depth) * ui::met().space_m + 0.001f);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", layer.weight);
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", layer.cycle);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ui::section_title("IK rules", int(s.rules.size()));
    if (s.rules.empty())
        dim_text("This sequence has no IK rules.");
    else if (ImGui::BeginTable("##sequence-ik", 3, flags))
    {
        ImGui::TableSetupColumn("Chain", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Weight", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < s.rules.size(); ++i)
        {
            const auto &rule = s.rules[i];
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (rule.applied)
                ImGui::TextWrapped("%s", rule.chain.c_str());
            else
                ImGui::TextDisabled("%s", rule.chain.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", leaf_name(rule.sequence).c_str());
            note(rule.note);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", rule.attachment.empty() ? rule.type.c_str()
                                                             : (rule.type + " " + rule.attachment).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", rule.weight);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    for (const auto &warning : s.warnings)
        dim_text(warning.c_str());
}
}
// Sequences tab, Animation section: the active sequence's stored description, the shared transport, its variant,
// pose parameters and additive base.
void sequence_animation_section(App &a)
{
    if (!a.animation || !a.scene_ready)
    {
        dim_text("Pick a sequence in the list to play it. Space plays or pauses.");
        return;
    }
    ImGui::PushID("sequence-animation");
    const auto &info = animation_info(*a.animation);
    const auto &clock = clock_info(a);
    auto row = [](const char *label, const std::string &value) {
        ui::prop_label(label);
        ImGui::TextWrapped("%s", value.c_str());
    };
    char text[160];
    row("Name", info.name);
    if (&clock != &info && clock.name != info.name)
        row("Timeline", clock.name);
    if (!info.activity.empty())
        row("Activity", info.activity);
    std::snprintf(text, sizeof text, "%.4g fps, %u frames, %.3f s", clock.fps, clock.frames, clock.duration);
    row("Timing", text);
    std::string type = animation_additive(info) ? "Additive" : "Regular";
    if (animation_neutral(info))
        type += ", neutral";
    if (info.grid[0] * info.grid[1] > 1)
        type += ", blend " + std::to_string(info.grid[0]) + " x " + std::to_string(info.grid[1]);
    if (info.looping)
        type += ", looping";
    row("Type", type);
    std::string flags;
    for (const auto &name : animation_flag_names(info.sequence_flags))
        flags += (flags.empty() ? "" : ", ") + name;
    row("Flags", flags.empty() ? std::string("None") : flags);
    std::snprintf(text, sizeof text, "%u events, %u autolayers, %u bones", info.events, info.autolayers, info.bones);
    row("Contents", text);
    ImGui::Spacing();
    ImGui::PushID("transport");
    research_timeline(a);
    ImGui::PopID();
    // Frame scrubber over the clock clip's stored frames (RSX-Alpha's Frame slider); scrubbing pauses playback.
    // Re-read the clock clip: the timeline's Bind pose can release the clip this frame.
    if (const auto *clock = a.animation ? &clock_info(a) : nullptr; clock && clock->frames > 1 && clock->fps > 0)
    {
        float frame = float(a.animation_time * clock->fps);
        const float last = float(clock->frames - 1);
        ui::prop_label("Frame");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderFloat("##frame", &frame, 0, last, "%.1f", ImGuiSliderFlags_AlwaysClamp))
        {
            a.animation_time = std::clamp(double(frame) / clock->fps, 0.0, clock->duration);
            a.restore_frame = true;
        }
        if (ImGui::IsItemActive())
            a.animation_playing = false;
    }
    ImGui::Spacing();
    if (a.animation)
        sequence_events_section(a);
    ImGui::Spacing();
    if (a.animation)
        sequence_simulation_section(a);
    ImGui::Spacing();
    ImGui::BeginDisabled(a.busy);
    variant_combo(a);
    pose_parameter_controls(a);
    additive_controls(a);
    ImGui::EndDisabled();
    ImGui::PopID();
}
// Sequences tab, Model section: rig and content counts, then the shared model properties (LOD, skins, bones,
// bodygroups, hands, attachment points).
void sequence_model_section(App &a)
{
    if (!a.view || !a.view->model)
        return;
    const auto &model = *a.view->model;
    auto row = [](const char *label, const std::string &value) {
        ui::prop_label(label);
        ImGui::TextWrapped("%s", value.c_str());
    };
    row("Rig", a.view->animation_rig ? leaf_name(a.view->animation_rig->name) : std::string("Model skeleton"));
    row("Sequences", std::to_string(sequences(a).size()));
    std::set<unsigned> lods;
    for (const auto &mesh : model.submeshes)
        lods.insert(mesh.lod);
    char text[160];
    std::snprintf(text, sizeof text, "%zu bones, %zu attachments, %zu LODs", model.bones.size(),
                  model.attachments.size(), lods.size());
    row("Contents", text);
    std::snprintf(text, sizeof text, "%zu skins, %zu bodygroups, %zu materials",
                  std::max<std::size_t>(1, model.skin_families.size()), model.bodyparts.size(),
                  model.materials.size());
    row("Variety", text);
    ImGui::Spacing();
    if (a.scene_ready)
        model_properties(a);
}
void ui_gallery(App &a)
{
    auto &ui = *a.view->ui;
    if (ui.images.empty())
        return;
    a.ui_image = std::min(a.ui_image, ui.images.size() - 1);
    const auto &image = ui.images[a.ui_image];
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##sprite", image.name.c_str()))
    {
        ImGui::InputTextWithHint("##image-filter", "Filter atlas images...", &a.ui_filter);
        auto query = lower(a.ui_filter);
        std::vector<std::size_t> indices;
        for (std::size_t i = 0; i < ui.images.size(); ++i)
            if (query.empty() || lower(ui.images[i].name).find(query) != std::string::npos)
                indices.push_back(i);
        ImGuiListClipper clip;
        clip.Begin(int(indices.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                if (ImGui::Selectable(ui.images[indices[i]].name.c_str(), a.ui_image == indices[i]))
                    a.ui_image = indices[i];
        ImGui::EndCombo();
    }
    if (!image.blocker.empty())
    {
        ImGui::TextWrapped("%s", image.blocker.c_str());
        return;
    }
    ImGui::TextDisabled("%.0f x %.0f   atlas %s", image.size[0], image.size[1], hex64(image.texture_guid).c_str());
    // A failed atlas is reported once per snapshot instead of re-exported and thrown every frame, which would
    // also leave the Preview window's Begin/End and style stacks unbalanced.
    static std::uint64_t failed_guid = 0;
    static std::weak_ptr<decltype(a.data)::element_type> failed_data;
    static std::string failed_message;
    if (!a.ui_textures.contains(image.texture_guid))
    {
        if (failed_guid == image.texture_guid && failed_data.lock() == a.data)
        {
            ImGui::TextWrapped("%s", failed_message.c_str());
            return;
        }
        auto found = a.data->guids.find(image.texture_guid);
        if (found == a.data->guids.end())
        {
            ImGui::TextWrapped("Load this texture's package to preview it");
            return;
        }
        try
        {
            const auto ref = found->second;
            const auto &p = a.data->packages[ref.package];
            auto files = export_rpak(p, p.assets[ref.asset], false);
            if (files.files.empty())
                throw Error("UI atlas export returned no DDS");
            auto &bytes = files.files.front().bytes;
            View h{bytes};
            h.require(0, 148);
            // ImGui composites display-encoded colors into an ordinary UNORM target.
            // Retain the original encoded texels; avoid a second sRGB decode here.
            auto format = h.u32(128);
            unsigned display = format;
            switch (format)
            {
            case 29:
                display = 28;
                break;
            case 72:
                display = 71;
                break;
            case 75:
                display = 74;
                break;
            case 78:
                display = 77;
                break;
            case 91:
                display = 87;
                break;
            case 99:
                display = 98;
                break;
            default:
                break;
            }
            for (unsigned b = 0; b < 4; ++b)
                bytes[128 + b] = std::uint8_t(display >> (b * 8));
            auto texture = upload_dds(a.device.Get(), bytes);
            if (texture.slices != 1)
                throw Error("This UI atlas requires an explicit array-layer profile");
            a.ui_textures.clear();
            a.ui_textures.emplace(image.texture_guid, std::move(texture));
        }
        catch (const std::exception &e)
        {
            failed_guid = image.texture_guid;
            failed_data = a.data;
            failed_message = e.what();
            ImGui::TextWrapped("%s", failed_message.c_str());
            return;
        }
    }
    auto size = ImGui::GetContentRegionAvail();
    if (size.x < 2 || size.y < 2)
        return;
    auto origin = ImGui::GetCursorScreenPos();
    auto *draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, origin + size, true);
    for (float y = 0; y < size.y; y += 18)
        for (float x = 0; x < size.x; x += 18)
        {
            auto col = (int(x / 18) + int(y / 18)) % 2 ? IM_COL32(46, 49, 61, 255) : IM_COL32(35, 38, 49, 255);
            draw->AddRectFilled(origin + ImVec2(x, y),
                                origin + ImVec2(std::min(size.x, x + 18), std::min(size.y, y + 18)), col);
        }
    const float ratio = std::min(size.x / std::max(1.f, image.size[0]), size.y / std::max(1.f, image.size[1]));
    ImVec2 fitted{image.size[0] * ratio, image.size[1] * ratio};
    auto top = origin + (size - fitted) * .5f;
    draw->AddImage((ImTextureID)(uintptr_t)a.ui_textures.at(image.texture_guid).GetSRV(), top, top + fitted,
                   {image.uv0[0], image.uv0[1]}, {image.uv1[0], image.uv1[1]},
                   ImGui::ColorConvertFloat4ToU32({image.color[0], image.color[1], image.color[2], image.color[3]}));
    draw->PopClipRect();
    ImGui::Dummy(size);
}
void collision_toggle(App &a, bool enabled)
{
    if (!enabled && !a.view->model)
    {
        clear_scene_view(a.scene);
        a.scene_ready = false;
        a.collision_view = false;
        return;
    }
    if (!enabled)
    {
        PreviewSettings camera;
        scene_capture_preview_settings(a.scene, camera);
        auto state = set_scene_model(a.scene, a.view->model, a.data, a.data->packages, a.view->model->source_guid);
        if (!state.ready)
            throw Error(state.blocker);
        scene_restore_preview_settings(a.scene, camera);
        if (a.collision_viewmodel)
            set_scene_viewmodel_settings(a.scene, *a.collision_viewmodel);
        if (a.view->companion)
            set_scene_companion_model(a.scene, a.view->companion);
        a.collision_view = false;
        a.animation_uploaded = -1;
        return;
    }
    if (a.active >= a.data->rows.size())
        throw Error("Collision preview currently requires a native packaged model");
    auto data = a.data;
    auto ref = data->rows[a.active];
    work(a, "collision of " + data->packages[ref.package].assets[ref.asset].name, [data, ref](Result &result) {
        result.kind = Result::collision;
        auto mesh = model_collision(data->packages[ref.package], data->packages[ref.package].assets[ref.asset]);
        result.view = std::make_shared<Preview>();
        result.view->collision = std::make_shared<ModelPreview>(collision_preview(mesh, "Collision"));
        result.message = "Collision: " + std::to_string(mesh.triangles.size()) + " triangles, " + mesh.profile;
        for (const auto &warning : mesh.warnings)
            result.message += "\n" + warning;
    });
}
// Loads the autolayer/IK simulation of the playing sequence for the model and the hands when the clip or the
// additive base changed. Layers decode with the same rig as the clip (load_variants) and bind to the clip's target.
void refresh_animation_simulation(App &a)
{
    const std::array<const void *, 3> keys{a.animation.get(), a.base_animation.get(), a.companion_clip.get()};
    if (keys == a.simulation_keys)
        return;
    a.simulation_keys = keys;
    a.animation_simulation.reset();
    a.companion_simulation.reset();
    a.simulation_state = {};
    a.simulation_error.clear();
    if (!a.animation || !a.view || !a.view->model)
        return;
    const auto &rig = a.view->animation_rig ? *a.view->animation_rig : *a.view->model;
    const std::span<const Package> loaded =
        a.data ? std::span<const Package>(a.data->packages) : std::span<const Package>();
    try
    {
        a.animation_simulation = load_animation_simulation(loaded, *a.animation, rig, a.base_animation.get());
        if (a.companion_clip)
            a.companion_simulation =
                load_animation_simulation(loaded, *a.companion_clip, rig, a.companion_base.get());
    }
    catch (const std::exception &e)
    {
        a.simulation_error = e.what();
    }
}
AnimationPose sample_current_animation(const App &a, bool companion, AnimationSimulationState *simulation)
{
    AnimationComposition state;
    state.simulation = companion ? a.companion_simulation : a.animation_simulation;
    state.simulate = a.animation_simulate;
    state.variants = companion ? a.companion_variants : a.animation_variants;
    if (state.variants.empty())
        state.variants.push_back(companion ? a.companion_clip : a.animation);
    state.variant = std::min<unsigned>(a.active_variant, unsigned(state.variants.size() - 1));
    state.pose_blending = a.pose_grid;
    state.frame = float(a.animation_time * clock_info(a).fps);
    state.base_frame = a.base_frame;
    state.additive_weight = a.additive_weight;
    auto base = companion ? a.companion_base : a.base_animation;
    if (base)
        state.base_variants.push_back(base);
    if (a.pose_grid && state.variants.size() > 1)
    {
        auto grid = animation_blend_grid(*state.variants[state.variant]);
        for (unsigned axis = 0; axis < 2; ++axis)
        {
            auto index = grid.axes[axis].parameter;
            if (index >= 0 && index < 4096)
            {
                if (std::size_t(index) >= state.pose_parameters.size())
                    state.pose_parameters.resize(std::size_t(index) + 1);
                state.pose_parameters[index] = a.pose_parameters[axis];
            }
        }
    }
    return sample_animation_composition(state, simulation);
}
void model_properties(App &a)
{
    auto state = scene_view_status(a.scene);
    bool collision = a.collision_view;
    ImGui::BeginDisabled(a.busy);
    if (ImGui::Checkbox("Collision geometry", &collision))
        try
        {
            collision_toggle(a, collision);
        }
        catch (const std::exception &e)
        {
            a.error = e.what();
        }
    ImGui::EndDisabled();
    if (!a.collision_view && a.view->model)
    {
        if (ImGui::BeginCombo("LOD", std::to_string(state.model_lod).c_str()))
        {
            std::set<unsigned> lods;
            for (const auto &mesh : a.view->model->submeshes)
                lods.insert(mesh.lod);
            for (auto lod : lods)
                if (ImGui::Selectable(std::to_string(lod).c_str(), lod == state.model_lod))
                    set_scene_model_lod(a.scene, lod);
            ImGui::EndCombo();
        }
        const auto &model = *a.view->model;
        auto skinLabel = [&](unsigned skin) {
            return skin < model.skin_names.size() && !model.skin_names[skin].empty() ? model.skin_names[skin]
                   : skin                                                            ? "Skin " + std::to_string(skin)
                                                                                     : std::string("Default");
        };
        if (ImGui::BeginCombo("Skin", skinLabel(state.model_skin).c_str()))
        {
            for (unsigned skin = 0; skin < std::max<std::size_t>(1, model.skin_families.size()); ++skin)
            {
                ImGui::PushID(int(skin));
                if (ImGui::Selectable(skinLabel(skin).c_str(), skin == state.model_skin))
                    set_scene_model_skin(a.scene, skin);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::Checkbox("Bones", &a.show_bones))
            set_scene_model_bones(a.scene, a.show_bones);
        if (ImGui::CollapsingHeader("Bodygroups", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (a.view->model->bodyparts.empty())
                ImGui::TextDisabled("No declared bodygroups");
            for (std::size_t part = 0; part < a.view->model->bodyparts.size(); ++part)
            {
                const auto &group = a.view->model->bodyparts[part];
                ImGui::PushID(int(part));
                auto &choice = a.model_bodies[unsigned(part)];
                if (!group.models.empty())
                    choice = std::min(choice, unsigned(group.models.size() - 1));
                ImGui::AlignTextToFramePadding();
                ImGui::TextWrapped("%s", group.name.c_str());
                hint(("Bodygroup " + std::to_string(part) + ", base " + std::to_string(group.base) + ", " +
                      std::to_string(group.models.size()) + " choices. Preview selection only.")
                         .c_str());
                for (std::size_t body = 0; body < group.models.size(); ++body)
                {
                    const auto label = std::to_string(body);
                    if (ImGui::GetContentRegionMax().x + ImGui::GetWindowPos().x - ImGui::GetItemRectMax().x >
                        ImGui::GetFrameHeight() + ImGui::CalcTextSize(label.c_str()).x +
                            2 * ImGui::GetStyle().ItemSpacing.x)
                        ImGui::SameLine();
                    if (ImGui::RadioButton(label.c_str(), choice == body))
                    {
                        choice = unsigned(body);
                        set_scene_model_body(a.scene, unsigned(part), choice);
                    }
                    hint(group.models[body].empty() ? "Blank / hidden" : group.models[body].c_str());
                }
                if (group.models.empty())
                    ImGui::TextDisabled("No models");
                ImGui::PopID();
            }
        }
    }
    if (a.view->companion && ImGui::Checkbox("Show hands", &a.show_hands))
    {
        set_scene_companion_model(a.scene, a.show_hands ? a.view->companion : nullptr);
        a.animation_uploaded = -1;
    }
    scene_attachment_controls(a.scene);
}
void preview_same_line(float width)
{
    const auto right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
        ImGui::SameLine();
}
// Keep the viewport clear; detailed controls reuse the authored Alpha helpers.
void free_roam_binding_control(App &a)
{
    int button = int(a.preferences.free_roam_button);
    if (ImGui::Combo("Free-roam mouse button", &button, "Hold left mouse button\0Hold right mouse button\0"))
    {
        a.preferences.free_roam_button = unsigned(button);
        a.preferences.free_roam_button_chosen = true;
        publish_free_roam_look_button(a.preferences.free_roam_button);
        a.camera_drag = a.camera_focus = false;
        save_preferences(a.settings_path, a.preferences);
        a.notify("Free-roam mouse button saved");
    }
    RSR_TUT_TARGET("settings.preview.free_roam");
}
std::string research_type_name(const std::string &type)
{
    if (type == "mdl_" || type == "mdl")
        return "Model";
    if (type == "matl" || type == "vmt")
        return "Material";
    if (type == "txtr" || type == "vtf")
        return "Texture";
    if (type == "aseq" || type == "asqd")
        return "Sequence";
    if (type == "arig")
        return "Animation rig";
    if (type == "efct" || type == "pcf")
        return "Effect";
    if (type == "nut" || type == "gnut")
        return "Script";
    if (type == "rui" || type == "ui")
        return "RUI";
    if (type == "audio" || type == "wav" || type == "miles_source")
        return "Audio";
    return friendly_asset_type(type);
}
/* M1: every scene control lives in the ReSearch preview header (research_header). */
void scene_controls(App &) {}
/* S4 Texture inspector for the selected texture (zoom to pixels, channels, mips, histogram, export).
   VTF sources and texture arrays keep the classic view with its Frame, Face and Slice sliders. */
/* Materials: the GPU material preview (game shaders, ReBuild sun) at the inspector's own resolution. */
bool material_inspector_view(App &a)
{
    if (a.active >= a.data->rows.size())
        return false;
    const Ref ref = a.data->rows[a.active];
    const auto &p = a.data->packages[ref.package];
    const auto &x = p.assets[ref.asset];
    if (p.format != "rpak" || x.type != "matl")
        return false;
    static ui::TextureView view;
    static ui::ThumbKey bound = 0;
    static std::string name;
    static bool cube = false;
    if (ui::link_button(cube ? "Sphere" : "Cube", cube ? ui::Icon::Sphere : ui::Icon::Cube))
        cube = !cube;
    RSR_TUT_CONTROL("research.material_shape");
    MaterialPreviewRequest r;
    r.package_set = std::shared_ptr<const std::vector<Package>>(a.data, &a.data->packages);
    r.guid = x.guid;
    r.shape = cube ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    // Rendered at the size it is shown at; a dragged divider or window edge counts once it is let go.
    static unsigned side = 0;
    const auto room = ImGui::GetContentRegionAvail();
    if (!side || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        side = material_preview_thumb_side(
            unsigned(std::ceil(std::max(1.f, std::min(room.x, room.y) * ImGui::GetIO().DisplayFramebufferScale.x))));
    r.side = side;
    const auto key = material_preview_key(r) ^ (material_preview_epoch() * 0x9E3779B97F4A7C15ull);
    if (key != bound)
    {
        bound = key;
        view = ui::TextureView{};
        view.key = key;
        view.source = material_preview_source(r);
        // Own the label: the snapshot holding x.name can be replaced while the key stays equal.
        name = x.name;
        view.name = name.c_str();
        view.export_name = "material_preview";
    }
    ui::InspectorOptions o;
    o.allow_export = false;
    ui::texture_inspector("retriever-material", view, {0, 0}, o);
    return true;
}
bool texture_inspector_view(App &a)
{
    static ui::TextureView view;
    // weak_ptr + generation: a raw address can be reused by a later Preview and show a stale texture.
    static std::weak_ptr<const Preview> bound;
    static std::uint64_t generation = 0;
    static std::string name;
    bool &classic = research_texture_classic;
    if (!a.view->vtf.empty())
        return false;
    if (bound.lock() != a.view)
    {
        bound = a.view;
        name = a.active < a.data->rows.size()
                   ? a.data->packages[a.data->rows[a.active].package].assets[a.data->rows[a.active].asset].name
                   : std::string("texture");
        view = ui::TextureView{};
        view.key = ui::thumb_key(name, ++generation);
        view.source.dds = std::make_shared<const Bytes>(a.view->texture);
        view.source.label = name;
        view.name = name.c_str();
        try
        {
            classic = ui::texture_source_info(view.source).layers > 1;
        }
        catch (...)
        {
            classic = true;
        }
    }
    if (ui::link_button(classic ? "Texture inspector" : "Classic view (layers)",
                        classic ? ui::Icon::Search : ui::Icon::Layers))
        classic = !classic;
    RSR_TUT_CONTROL("research.texture_view");
    RSR_TUT_STATE("research.classic_view", classic);
    RSR_TUT_STATE("research.inspector_view", !classic);
    if (classic)
        return false;
    ui::texture_inspector("retriever-texture", view);
    return true;
}
void research_badges(App &a, const Asset &asset)
{
    const auto &m = ui::met();
    ImGui::Indent(m.space_m);
    const auto name = asset.name.empty() ? hex64(asset.guid) : path_text(path_utf8(asset.name).filename());
    auto badge = [&](std::string value, const std::string &tip) {
        const float available = ImGui::GetContentRegionAvail().x - 2 * m.space_s;
        if (ImGui::CalcTextSize(value.c_str()).x > available)
        {
            const char *end = nullptr;
            ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(),
                                            std::max(1.f, available - ImGui::CalcTextSize("...").x), 0, value.c_str(),
                                            nullptr, &end);
            value.resize(end - value.c_str());
            value += "...";
        }
        ui::chip(value.c_str(), ui::Tone::Dim, false, tip.c_str());
    };
    badge(name, asset.name + "  " + friendly_asset_type(asset.type));
    if (a.active < a.data->rows.size())
    {
        const auto &path = a.data->packages[a.data->rows[a.active].package].path;
        const auto pkg = path_text(path.filename());
        ImGui::SameLine(0, m.space_xs);
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(pkg.c_str()).x + m.space_l)
            ImGui::NewLine();
        badge(pkg, path_text(path));
    }
    ImGui::Unindent(m.space_m);
}
void preview_panel(App &a)
{
    if (a.preview_focus > 0)
    {
        --a.preview_focus;
        if (auto *w = ImGui::FindWindowByName("Preview"); w && w->DockNode && w->DockNode->TabBar)
            w->DockNode->TabBar->NextSelectedTabId = w->TabId;
        ImGui::SetNextWindowFocus();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Preview");
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("research.panel.preview");
    if (!a.scene)
        ImGui::TextWrapped("3D preview unavailable. Retrying... %s", a.scene_failure.c_str());
    if (a.active == SIZE_MAX && !a.view->model)
    {
        research_header(a);
        research_home(a);
        ImGui::End();
        return;
    }
    Asset loose_asset;
    loose_asset.name = a.view->model ? a.view->model->name : "Loose preview";
    loose_asset.type = "mdl_";
    const Asset &asset = a.active < a.data->rows.size()
                             ? a.data->packages[a.data->rows[a.active].package].assets[a.data->rows[a.active].asset]
                             : loose_asset;
    research_header(a);
    if (!a.scene_ready)
        research_badges(a, asset);
    if (a.view->model && !a.view->error.empty())
        ImGui::TextColored(color(0xe4bd80), "Some materials unavailable");
    if (!a.scene_ready && asset.type == "mdl_")
    {
        ImGui::BeginDisabled(a.busy);
        if (rsr::aligned_button("Preview collision geometry"))
            try
            {
                collision_toggle(a, true);
            }
            catch (const std::exception &error)
            {
                a.error = error.what();
            }
        hint("Decode the model's declared physics payload, independently of render geometry.");
        ImGui::EndDisabled();
    }
    if (!a.view->error.empty() && ImGui::CollapsingHeader("Preview notes"))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, color(0xe5bc83));
        ImGui::TextWrapped("%s", a.view->error.c_str());
        ImGui::PopStyleColor();
    }
    if (!a.view->model && material_inspector_view(a))
    {
    }
    else if (a.scene_ready)
    {
        scene_controls(a);
        if (a.view->model)
        {
            if (a.animation)
            {
                const auto &info = clock_info(a);
                if (a.pose_grid && a.animation_variants.size() > 1)
                    set_scene_viewmodel_animation_grid(a.scene, a.animation_variants, a.pose_parameters,
                                                       a.base_animation, a.additive_weight, a.active_variant);
                else
                    set_scene_viewmodel_animation_clip(a.scene, a.animation);
                set_scene_viewmodel_animation(a.scene, info.name, info.activity, a.animation_time, info.duration);
            }
            else
                set_scene_viewmodel_animation(a.scene, {}, {}, 0, 0);
        }
        if (a.animation && !a.collision_view)
        {
            const auto &info = clock_info(a);
            double before = a.animation_time;
            double advance = a.animation_playing ? ImGui::GetIO().DeltaTime * a.animation_speed : 0;
            if (a.restore_frame)
            {
                advance = 0;
                a.restore_frame = false;
            }
            bool audio_ready = true;
            if (a.animation_sounds && !a.audio_cues.empty() && !a.animation_bank.empty())
                audio_ready = a.animation_audio.prepare(a.animation_audio_key, a.animation_bank, a.audio_cues);
            if (!audio_ready)
                advance = 0;
            if (a.animation_playing)
            {
                a.animation_time += advance;
                if (a.animation_loop && info.duration > 0)
                    a.animation_time = std::fmod(a.animation_time, info.duration);
                else if (a.animation_time >= info.duration)
                {
                    a.animation_time = info.duration;
                    a.animation_playing = false;
                }
            }
            if (a.animation_time != a.animation_uploaded)
            {
                try
                {
                    refresh_animation_simulation(a);
                    a.simulation_state = {};
                    auto pose = sample_current_animation(a, false, &a.simulation_state);
                    set_scene_model_pose(a.scene, pose.skinning);
                    if (a.companion_clip && a.show_hands)
                    {
                        auto hands = sample_current_animation(a, true);
                        set_scene_companion_pose(a.scene, hands.skinning);
                    }
                    a.animation_uploaded = a.animation_time;
                }
                catch (const std::exception &e)
                {
                    a.animation_playing = false;
                    a.view->error = e.what();
                    a.animation.reset();
                    set_scene_model_pose(a.scene, {});
                }
            }
            if (a.animation_sounds && a.animation)
                a.animation_audio.tick(a.audio_cues, before, a.animation_time, info.duration, advance,
                                       a.animation_playing, a.animation_loop, a.animation_volume);
            if (a.animation)
                animation_event_tick(a, before, info.duration, advance);
        }
        animation_event_bodygroups(a);
        if (a.view && a.view->effect && a.scene_ready && !a.scene_note.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .78f, .3f, 1.f));
            ImGui::PushTextWrapPos(0.f);
            ImGui::TextUnformatted(a.scene_note.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        auto size = ImGui::GetContentRegionAvail();
        const bool timeline = research_timeline_visible(a);
        if (timeline)
            size.y -= research_timeline_height(a);
        const bool dock = blender_dock_visible(a);
        PaneSpan dockSpan;
        if (dock)
        {
            dockSpan = blender_dock_span(size.y, timeline ? research_timeline_height(a) : 0.f);
            size.y -= dockSpan.extent + ui::pane_splitter_size() + 2 * ImGui::GetStyle().ItemSpacing.y;
        }
        if (size.x > 2 && size.y > 2)
        {
            auto srv = render_scene_canvas(a.scene, unsigned(size.x), unsigned(size.y));
            // Submit overlay controls first for hit testing, then draw the scene behind them.
            auto canvas_min = ImGui::GetCursorScreenPos();
            const auto &metrics = ui::met();
            const float button = metrics.icon_button;
            auto *canvasDraw = ImGui::GetWindowDrawList();
            ImDrawListSplitter layers;
            layers.Split(canvasDraw, 2);
            layers.SetCurrentChannel(canvasDraw, 1);
            if (size.x > 3 * button && size.y > 2 * button)
            {
                ImGui::SetCursorScreenPos({canvas_min.x, canvas_min.y + metrics.space_s});
                research_badges(a, asset);
                ImGui::SetCursorScreenPos({canvas_min.x + size.x - 2 * button - metrics.space_l,
                                           canvas_min.y + size.y - button - metrics.space_m});
                if (ui::icon_button("frame-preview", ui::Icon::Maximize, "Frame"))
                    reset_scene_camera(a.scene);
                ImGui::SameLine(0, metrics.space_xs);
                if (ui::icon_button("save-preview", ui::Icon::Camera, "Save PNG"))
                    snapshot(a);
                ImGui::SetCursorScreenPos(canvas_min);
            }
            layers.SetCurrentChannel(canvasDraw, 0);
            const auto canvasItem = preview_scene_canvas((ImTextureID)(uintptr_t)srv, size);
            layers.Merge(canvasDraw);
            RSR_TUT_TARGET_RECT("research.canvas", canvas_min, (ImVec2{canvas_min.x + size.x, canvas_min.y + size.y}));
            std::array<float, 2> overlay_min{canvas_min.x, canvas_min.y},
                overlay_max{canvas_min.x + size.x, canvas_min.y + size.y};
            const bool hovered = canvasItem.hovered && !scene_overlay_wants_mouse(a.scene, overlay_min, overlay_max);
            PreviewCameraState camera{a.camera_focus, a.camera_drag};
            preview_scene_camera_input(a.scene, canvasItem, hovered, camera);
            a.camera_focus = camera.focus;
            a.camera_drag = camera.drag;
            const bool keyboard = preview_scene_keyboard_allowed(canvasItem.active);
            if (keyboard && rsr::keys::pressed("preview.play_pause"))
            {
                auto state = scene_view_status(a.scene);
                if (state.model && a.animation)
                    a.animation_playing = !a.animation_playing;
                else if (!state.model)
                    set_scene_playing(a.scene, !state.playing);
            }
            draw_scene_overlay(a.scene, overlay_min, overlay_max);
            // M1: camera hints live in the status bar; only the first-person badge stays on the canvas.
            if (scene_viewmodel_settings(a.scene).firstPerson)
            {
                const char *hintText = "First-person preview";
                auto *draw = ImGui::GetWindowDrawList();
                const float textWidth = ImGui::CalcTextSize(hintText).x;
                const ImVec2 lo{overlay_min[0] + 12, overlay_max[1] - 42},
                    hi{std::min(overlay_max[0] - 12, lo.x + textWidth + 20), overlay_max[1] - 10};
                draw->PushClipRect({overlay_min[0], overlay_min[1]}, {overlay_max[0], overlay_max[1]}, true);
                draw->AddRectFilled(lo, hi, IM_COL32(12, 15, 21, 215), 4);
                draw->AddText({lo.x + 10, lo.y + 6}, IM_COL32(245, 202, 111, 255), hintText);
                draw->PopClipRect();
                if (ImGui::IsMouseHoveringRect(lo, hi))
                    ImGui::SetTooltip("The camera follows the viewmodel in first-person mode.\n"
                                      "Hold the selected free-roam mouse button and move with WASD / Q / E.\n"
                                      "Return to first-person using Model > View / ADS > First-person view.");
            }
        }
        if (timeline)
            research_timeline(a);
        if (dock)
        {
            ui::pane_splitter("retriever-blender-dock", dockSpan.extent, dockSpan.least, dockSpan.most, false);
            blender_dock(a, dockSpan.extent);
        }
    }
    else if (!a.view->texture.empty() && texture_inspector_view(a))
    {
    }
    else if (!a.view->texture.empty())
    {
        auto info = a.texture->selection();
        if (!a.view->vtf.empty())
        {
            auto &original = a.view->vtf_info;
            bool changed = false;
            auto slider = [&](const char *label, int &value, unsigned count) {
                if (count > 1)
                {
                    ImGui::SetNextItemWidth(100);
                    changed |= ImGui::SliderInt(label, &value, 0, int(count) - 1);
                    ImGui::SameLine();
                }
            };
            slider("Frame", a.texture_frame, original.frames);
            slider("Face", a.texture_face, original.faces);
            slider("Mip", a.texture_mip, original.mips);
            auto slices = std::max(1u, original.depth >> unsigned(a.texture_mip));
            a.texture_slice = std::clamp(a.texture_slice, 0, int(slices) - 1);
            slider("Slice", a.texture_slice, slices);
            ImGui::NewLine();
            if (changed)
            {
                auto dds = vtf_preview_dds(a.view->vtf, unsigned(a.texture_mip), unsigned(a.texture_frame),
                                           unsigned(a.texture_face), unsigned(a.texture_slice));
                a.texture->set(dds);
                info = a.texture->selection();
            }
        }
        else
        {
            ImGui::SetNextItemWidth(120);
            if (ImGui::SliderInt(info.cube     ? "Face"
                                 : info.volume ? "Slice"
                                               : "Layer",
                                 &a.texture_layer, 0, int(info.layers) - 1))
                a.texture->select(unsigned(a.texture_layer), unsigned(a.texture_mip));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120);
            if (ImGui::SliderInt("Mip", &a.texture_mip, 0, int(info.mips) - 1))
            {
                auto layers = info.volume ? std::max(1u, info.depth >> unsigned(a.texture_mip)) : info.layers;
                a.texture_layer = std::clamp(a.texture_layer, 0, int(layers) - 1);
                a.texture->select(unsigned(a.texture_layer), unsigned(a.texture_mip));
            }
        }
        ImGui::Checkbox("Alpha", &a.texture_alpha);
        RSR_TUT_BOOL("research.texture_alpha", &a.texture_alpha);
        ImGui::SameLine();
        ImGui::BeginDisabled(!a.texture_alpha);
        ImGui::Checkbox("Invert alpha", &a.texture_invert);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("Checkerboard", &a.texture_checker);
        RSR_TUT_BOOL("research.texture_checker", &a.texture_checker);
        a.texture->alpha(a.texture_alpha, a.texture_invert);
        a.texture->checkerboard(a.texture_checker);
        float zoom = a.texture->zoom();
        ImGui::SetNextItemWidth(140);
        bool zoomed = ImGui::SliderFloat("Zoom", &zoom, .125f, 8, "%.2fx");
        zoomed |= RSR_TUT_FLOAT("research.texture_zoom", &zoom);
        if (zoomed)
            a.texture->zoom(zoom);
        ImGui::SameLine();
        ImGui::TextDisabled("%u x %u", info.width, info.height);
        auto size = ImGui::GetContentRegionAvail();
        if (size.x > 2 && size.y > 2)
            ImGui::Image((ImTextureID)(uintptr_t)a.texture->render(unsigned(size.x), unsigned(size.y)), size);
    }
    else if (a.view->clip)
        a.audio_panel.draw(*a.view->clip, a.player, ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));
    else if (asset.type == "miles_source" || asset.type == "miles_event")
    {
        ImGui::SeparatorText("Sound preview");
        ImGui::TextWrapped("This sound could not be decoded.");
        ImGui::TextWrapped("%s", a.view->error.c_str());
        ImGui::Spacing();
        rsr::ui::hint("Exported banks need their .mstr files");
        ImGui::BeginDisabled(a.busy);
        if (rsr::browse_icon(false, "audio-decoder", "Choose audio decoder library"))
            choose_codec(a);
        ImGui::SameLine();
        if (rsr::aligned_button("Retry sound"))
            select(a, a.active);
        ImGui::EndDisabled();
    }

    else if (a.view->ui && !a.view->ui->images.empty())
        ui_gallery(a);
    else if (!a.view->columns.empty())
        table(a);
    else
    {
        if (a.show_find)
        {
            if (a.local_source != a.view->text || a.local_lines.empty())
            {
                a.local_source = a.view->text;
                a.local_lines.clear();
                a.local_offsets.clear();
                std::size_t start = 0;
                for (;;)
                {
                    auto end = a.local_source.find('\n', start);
                    a.local_offsets.push_back(start);
                    a.local_lines.push_back(
                        {a.local_source.substr(start, end == std::string::npos ? end : end - start)});
                    if (end == std::string::npos)
                        break;
                    start = end + 1;
                }
                alpha_search::FindScriptMatches(a.local_lines, a.local_search);
            }
            alpha_search::DrawScriptSearch(a.local_lines, a.local_search, "Search current text (case-insensitive)");
            if (a.local_search.jump && !a.local_search.matches.empty())
            {
                const auto match = a.local_search.matches[a.local_search.selected];
                a.goto_offset = a.local_offsets[match.line] + match.column;
                a.goto_length = std::strlen(a.local_search.query);
                a.local_search.jump = false;
            }
        }
        if (a.view->document && a.view->script != SIZE_MAX)
            patch_save_button(a, "script");
        ImGui::BeginDisabled(a.busy);
        if (code_editor(a, a.view->text, a.view->script != SIZE_MAX) && a.view->document && a.view->script != SIZE_MAX)
            a.view->document->stage(a.view->script, a.view->text);
        ImGui::EndDisabled();
    }
    ImGui::End();
}
bool can_export_to_blender(const Package &package, const Asset &asset)
{
    if (is_vpk_package(package))
        return lower(asset.type) == "mdl";
    if (package.format != "rpak")
        return false;
    return (asset.type == "mdl_" && asset.version >= 8 && asset.version <= 21) ||
           (asset.type == "arig" && asset.version >= 4 && asset.version <= 7) || asset.type == "aseq";
}
void asset_row_menu(App &a)
{
    if (!ImGui::BeginPopup("Asset row"))
        return;
    if (a.asset_context_row && *a.asset_context_row < a.data->rows.size())
    {
        const auto index = *a.asset_context_row;
        const auto ref = a.data->rows[index];
        const auto &package = a.data->packages[ref.package];
        const auto &asset = package.assets[ref.asset];
        if (ImGui::MenuItem("Export to Blender...", nullptr, false, !a.busy && can_export_to_blender(package, asset)))
        {
            if (a.active == index && a.view->model)
            {
                open_blender_panel(a);
            }
            else
            {
                a.selected = {index};
                a.selection_anchor = index;
                a.blender_export_row = index;
                select(a, index);
            }
        }
    }
    ImGui::EndPopup();
}
void asset_list_contents(App &a)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%zu / %zu assets", a.visible.size(), a.data->rows.size());
    ImGui::SameLine();
    const bool options = ImGui::SmallButton("Options");
    RSR_TUT_CONTROL("research.table_options");
    if (options)
        ImGui::OpenPopup("Browser options");
    if (ImGui::BeginPopup("Browser options"))
    {
        RSR_TUT_TARGET_WINDOW("research.table_options_popup");
        ImGui::Checkbox("Show full paths", &a.research_paths);
        if (ImGui::Checkbox("Show RUI package copies", &a.show_rui_package_copies))
            filter(a);
        if (ImGui::Checkbox("Hide silent events", &a.hide_silent_events))
            filter(a);
        ImGui::TextDisabled("Ctrl: multi-select   Shift: range");
        ImGui::TextDisabled("%s",
                            rsr::keys::hint("Double-click exports   Export selection", "research.export").c_str());
        ImGui::EndPopup();
    }
    ImGui::SetNextItemWidth(-1);
    bool searched = ImGui::InputTextWithHint("##search", "Search assets, GUIDs or packages...", &a.search);
    searched |= RSR_TUT_STRING("research.table_search", &a.search);
    if (searched)
        filter(a);
    std::size_t visibleTypes = 0;
    for (const auto &[type, count] : a.type_counts)
        visibleTypes += !a.hidden_types.contains(type);
    ImGui::SetNextItemWidth(-1);
    const auto typeLabel =
        "Asset types: " + std::to_string(visibleTypes) + " of " + std::to_string(a.type_counts.size()) + " shown";
    ImGui::SetNextWindowSizeConstraints({0, 0},
                                        {FLT_MAX, std::min(360.f, ImGui::GetMainViewport()->WorkSize.y * .55f)});
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0) &&
        rsr::env_setting_w(L"RSR_GUI_CAPTURE_TYPE_FILTER", nullptr, 0))
        ImGui::OpenPopup(ImHashStr("##ComboPopup", 0, ImGui::GetID("##types")), ImGuiPopupFlags_None);
    const ImVec2 typesMin = ImGui::GetCursorScreenPos();
    RSR_TUT_TARGET_RECT("research.table_types", typesMin,
                        (ImVec2{typesMin.x + ImGui::GetContentRegionAvail().x, typesMin.y + ImGui::GetFrameHeight()}));
    if (ImGui::BeginCombo("##types", typeLabel.c_str()))
    {
        bool changed = false;
        if (ImGui::SmallButton("Show all"))
        {
            a.hidden_types.clear();
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Hide all"))
        {
            for (const auto &[type, count] : a.type_counts)
                a.hidden_types.insert(type);
            changed = true;
        }
        ImGui::Separator();
        static const std::map<std::string, std::string> labels{{"mdl_", "Model"},
                                                        {"arig", "Animation Rig"},
                                                        {"Ptch", "Patch Master"},
                                                        {"dtbl", "DataTable"},
                                                        {"matl", "Material"},
                                                        {"txan", "Texture Animation"},
                                                        {"aseq", "Animation Sequence"},
                                                        {"shdr", "Shader"},
                                                        {"txtr", "Texture"},
                                                        {"shds", "Shader Set"},
                                                        {"stgs", "Settings"},
                                                        {"stlt", "Settings Layout"}};
        std::vector<std::string> ordered;
        for (auto type :
             {"mdl_", "arig", "Ptch", "dtbl", "matl", "txan", "aseq", "shdr", "txtr", "shds", "stgs", "stlt"})
            if (a.type_counts.contains(type))
                ordered.push_back(type);
        for (const auto &[type, count] : a.type_counts)
            if (std::find(ordered.begin(), ordered.end(), type) == ordered.end())
                ordered.push_back(type);
        ImGui::BeginChild("asset-type-scroll-list", {0, std::min(285.f, ImGui::GetMainViewport()->WorkSize.y * .4f)},
                          false, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        for (const auto &type : ordered)
        {
            ImGui::PushID(type.c_str());
            auto label = labels.contains(type) ? labels.at(type) + " (" + type + ")" : friendly_asset_type(type);
            label += " - " + std::to_string(a.type_counts.at(type));
            const bool visible = !a.hidden_types.contains(type);
            ImGui::PushStyleColor(ImGuiCol_Text, appearance_asset_color(type, a.type_vpk.at(type)));
            bool checked = visible;
            if (ImGui::Checkbox(label.c_str(), &checked))
            {
                if (visible)
                    a.hidden_types.insert(type);
                else
                    a.hidden_types.erase(type);
                changed = true;
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (changed)
            filter(a);
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    auto packageLabel = a.package_filter.empty() ? "Search packages: all"
                                                 : ("Package: " + path_text(path_utf8(a.package_filter).filename()));
    const ImVec2 packagesMin = ImGui::GetCursorScreenPos();
    RSR_TUT_TARGET_RECT(
        "research.table_packages", packagesMin,
        (ImVec2{packagesMin.x + ImGui::GetContentRegionAvail().x, packagesMin.y + ImGui::GetFrameHeight()}));
    if (ImGui::BeginCombo("##packages", packageLabel.c_str()))
    {
        if (ImGui::Selectable("All packages", a.package_filter.empty()))
        {
            a.package_filter.clear();
            filter(a);
        }
        for (const auto &p : a.data->packages)
            if (ImGui::Selectable(path_text(p.path.filename()).c_str(), a.package_filter == path_text(p.path)))
            {
                a.package_filter = path_text(p.path);
                filter(a);
            }
        ImGui::EndCombo();
    }
    std::optional<std::size_t> removePackage;
    for (int group = 0; group < 3; ++group)
    {
        std::size_t count = 0;
        auto category = [](const Package &p) {
            return is_vpk_package(p) ? 1 : p.format == "rpak" ? 0 : 2;
        };
        for (const auto &p : a.data->packages)
            count += category(p) == group;
        if (!count && group == 2)
            continue;
        auto heading = std::string(group == 0   ? "Loaded RPAKs: "
                                   : group == 1 ? "Loaded VPKs: "
                                                : "Other sources: ") +
                       std::to_string(count);
        const bool shown = ImGui::CollapsingHeader(heading.c_str());
        RSR_TUT_CONTROL_N("research.table_group.", group == 0 ? "rpak" : group == 1 ? "vpk" : "other");
        if (shown)
        {
            if (!count)
                ImGui::TextDisabled("None loaded");
            for (std::size_t index = 0; index < a.data->packages.size(); ++index)
            {
                const auto &p = a.data->packages[index];
                if (category(p) != group)
                    continue;
                ImGui::PushID(int(index));
                ImGui::BeginDisabled(a.busy);
                if (ImGui::SmallButton("Unload"))
                    removePackage = index;
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Selectable(
                        (path_text(p.path.filename()) + " (" + std::to_string(p.assets.size()) + ")").c_str(),
                        a.package_filter == path_text(p.path)))
                {
                    a.package_filter = path_text(p.path);
                    filter(a);
                }
                hint(path_text(p.path).c_str());
                ImGui::PopID();
            }
        }
    }
    if (removePackage)
        unload(a, false, removePackage);
    ImGui::Separator();
    if (a.data->packages.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("Your packages will appear here.");
        return;
    }
    ImGui::BeginDisabled(a.busy);
    auto flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable |
                 ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable;
    if (a.research_paths)
        flags |= ImGuiTableFlags_ScrollX;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6, 3));
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, ImGui::GetStyleColorVec4(ImGuiCol_TableRowBgAlt));
    auto tableSize = ImGui::GetContentRegionAvail();
    tableSize.y = std::max(1.f, tableSize.y - ImGui::GetTextLineHeightWithSpacing() - 4);
    std::optional<std::size_t> contextRequest;
    ImVec2 contextPosition;
    if (ImGui::BeginTable("##assets-readable", 5, flags | ImGuiTableFlags_BordersInnerV, tableSize,
                          a.research_paths ? std::max(900.f, tableSize.x) : 0.f))
    {
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 76);
        ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Version", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide, 55);
        ImGui::TableSetupColumn("GUID", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide, 145);
        ImGui::TableSetupColumn("Package", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide, 140);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        if (auto sort = ImGui::TableGetSortSpecs();
            sort && (sort->SpecsDirty || a.asset_sort_dirty) && sort->SpecsCount)
        {
            auto spec = sort->Specs[0];
            // Package paths are converted once per sort, not twice per comparison.
            std::vector<std::string> package_paths;
            if (spec.ColumnIndex == 4)
            {
                package_paths.reserve(a.data->packages.size());
                for (const auto &package : a.data->packages)
                    package_paths.push_back(path_text(package.path));
            }
            std::stable_sort(a.visible.begin(), a.visible.end(), [&](auto i, auto j) {
                const auto ri = a.data->rows[i], rj = a.data->rows[j];
                const auto &x = a.data->packages[ri.package].assets[ri.asset];
                const auto &y = a.data->packages[rj.package].assets[rj.asset];
                int cmp = 0;
                switch (spec.ColumnIndex)
                {
                case 0:
                    cmp = x.type.compare(y.type);
                    break;
                case 2:
                    cmp = x.version < y.version ? -1 : x.version > y.version ? 1 : 0;
                    break;
                case 3:
                    cmp = x.guid < y.guid ? -1 : x.guid > y.guid ? 1 : 0;
                    break;
                case 4:
                    cmp = package_paths[ri.package].compare(package_paths[rj.package]);
                    break;
                default:
                    cmp = x.name.compare(y.name);
                }
                return spec.SortDirection == ImGuiSortDirection_Descending ? cmp > 0 : cmp < 0;
            });
            sort->SpecsDirty = false;
            a.asset_sort_dirty = false;
        }
        ImGuiListClipper clip;
        clip.Begin(int(a.visible.size()));
        if (a.scroll_to_asset != SIZE_MAX)
        {
            auto target = std::find(a.visible.begin(), a.visible.end(), a.scroll_to_asset);
            if (target != a.visible.end())
                clip.IncludeItemByIndex(int(target - a.visible.begin()));
        }
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto index = a.visible[i];
                const auto ref = a.data->rows[index];
                const auto &p = a.data->packages[ref.package];
                const auto &x = p.assets[ref.asset];
                ImGui::PushID(int(index));
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextColored(appearance_asset_color(x.type, is_vpk_package(p)), "%s v%u", x.type.c_str(),
                                   x.version);
                hint(friendly_asset_type(x.type).c_str());
                ImGui::TableSetColumnIndex(1);
                // No per-row copies: the display name is a suffix of the owned name.
                const std::string unnamed = x.name.empty() ? hex64(x.guid) : std::string();
                const std::string &name = x.name.empty() ? unnamed : x.name;
                const char *display = name.c_str();
                if (!a.research_paths)
                {
                    const auto slash = name.find_last_of("/\\");
                    if (slash != std::string::npos)
                        display += slash + 1;
                }
                if (ImGui::Selectable(display, a.selected.contains(index),
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick |
                                          ImGuiSelectableFlags_SelectOnNav))
                {
                    if (ImGui::GetIO().KeyShift && a.selection_anchor != SIZE_MAX)
                    {
                        auto anchor = std::find(a.visible.begin(), a.visible.end(), a.selection_anchor);
                        if (!ImGui::GetIO().KeyCtrl)
                            a.selected.clear();
                        if (anchor != a.visible.end())
                        {
                            auto from = std::min<std::size_t>(anchor - a.visible.begin(), i),
                                 to = std::max<std::size_t>(anchor - a.visible.begin(), i);
                            for (auto row = from; row <= to; ++row)
                                a.selected.insert(a.visible[row]);
                        }
                        else
                            a.selected.insert(index);
                    }
                    else if (ImGui::GetIO().KeyCtrl)
                    {
                        if (a.selected.contains(index))
                            a.selected.erase(index);
                        else
                            a.selected.insert(index);
                    }
                    else
                    {
                        a.selected.clear();
                        a.selected.insert(index);
                    }
                    if (!ImGui::GetIO().KeyShift)
                        a.selection_anchor = index;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        export_selection(a);
                    else
                        select(a, index);
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                {
                    contextRequest = index;
                    contextPosition = ImGui::GetMousePos();
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::TextDisabled("%s", path_text(p.path).c_str());
                    if (!x.blocker.empty())
                        ImGui::TextWrapped("%s", x.blocker.c_str());
                    ImGui::EndTooltip();
                }
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%u", x.version);
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(hex64(x.guid).c_str());
                ImGui::TableSetColumnIndex(4);
                ImGui::TextWrapped("%s", path_text(p.path.filename()).c_str());
                // Every scroll request (palette, capture, jump-to) applies to any asset type.
                if (index == a.scroll_to_asset)
                {
                    ImGui::SetScrollHereY(.5f);
                    a.scroll_to_asset = SIZE_MAX;
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    if (contextRequest && (!ImGui::IsPopupOpen("Asset row") || a.asset_context_row != contextRequest))
    {
        a.asset_context_row = contextRequest;
        ImGui::SetNextWindowPos(contextPosition, ImGuiCond_Appearing);
        ImGui::OpenPopup("Asset row");
    }
    asset_row_menu(a);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::TextDisabled("%zu selected", a.selected.size());
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        rsr::keys::pressed("research.select_all", true))
    {
        a.selected.clear();
        a.selected.insert(a.visible.begin(), a.visible.end());
    }
    ImGui::EndDisabled();
}
} // igui
} // rsr
