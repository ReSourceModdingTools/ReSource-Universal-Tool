#include "modules/ReBuild/map_prop_scatter_ui.hpp"
#include "engine/ui_kit.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <chrono>
namespace rsr::map
{
namespace
{
void help(const char *text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
bool number(const char *label, double &value)
{
    rsr::ui::prop_label(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputDouble((std::string("##") + label).c_str(), &value, 0, 0, "%.3f");
}
}
MapPropScatterAction draw_map_prop_scatter_panel(MapPropScatterState &s, Vec3 target, std::string_view model,
                                                 std::uint64_t state, bool can_edit)
{
    ImGui::PushID("area-static-prop-scatter");
    auto &o = s.options;
    bool changed = false;
    auto action = MapPropScatterAction::None;
    ImGui::TextColored({.52f, .86f, .58f, 1}, "Procedural prop fill");
    ImGui::TextWrapped(
        "Fill an area with seeded decorative static props (noncolliding). Preview first, then create the whole batch "
        "in one undo step.");
    if (ImGui::Button("Center on view target", {-1, 0}))
    {
        o.center = target;
        changed = true;
    }
    help(
        "Move the fill area to the current viewport target. Ground sampling uses the editor's cached surface "
        "acceleration structure.");
    double position[] = {o.center.x, o.center.y, o.center.z};
    ImGui::TextUnformatted("Area center");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputScalarN("##center", ImGuiDataType_Double, position, 3, nullptr, nullptr, "%.3f"))
    {
        o.center = {position[0], position[1], position[2]};
        changed = true;
    }
    int shape = int(o.shape);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##shape", &shape, "Rectangle\0Circle\0"))
    {
        o.shape = PropScatterShape(shape);
        changed = true;
    }
    if (o.shape == PropScatterShape::Circle)
        changed |= number("Area radius", o.radius);
    else
    {
        changed |= number("Half width", o.half_width);
        changed |= number("Half depth", o.half_depth);
    }
    ImGui::Separator();
    ImGui::TextColored({.91f, .76f, .40f, 1}, "Weighted model palette");
    ImGui::BeginDisabled(model.empty());
    if (ImGui::Button("Add model browser selection", {-1, 0}) && o.palette.size() < 64)
    {
        o.palette.push_back({std::string(model), 1, 16});
        changed = true;
    }
    ImGui::EndDisabled();
    help(
        "Adds the exact model path selected in the model browser. Weight controls selection probability; footprint "
        "radius controls overlap rejection.");
    int erase = -1;
    for (std::size_t i = 0; i < o.palette.size(); ++i)
    {
        ImGui::PushID(int(i));
        auto &item = o.palette[i];
        ImGui::SetNextItemWidth(-1);
        changed |= ImGui::InputText("##model", &item.path);
        changed |= number("Weight", item.weight);
        changed |= number("Footprint radius", item.radius);
        if (ImGui::Button("Remove model", {-1, 0}))
            erase = int(i);
        ImGui::PopID();
    }
    if (erase >= 0)
    {
        o.palette.erase(o.palette.begin() + erase);
        changed = true;
    }
    if (o.palette.empty())
        ImGui::TextWrapped("Choose a model in the model browser and add it to the palette.");
    changed |= number("Minimum scale", o.min_scale);
    changed |= number("Maximum scale", o.max_scale);
    if (ImGui::CollapsingHeader("Density and placement", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int count = int(o.count);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputInt("Maximum count", &count))
        {
            o.count = unsigned(count < 1 ? 1 : count > 10000 ? 10000 : count);
            changed = true;
        }
        changed |= number("Props per 10,000 sq units", o.density_per_10000_units2);
        changed |= number("Minimum spacing", o.min_spacing);
        changed |= number("Maximum slope (degrees)", o.max_slope_degrees);
        changed |= number("Surface offset", o.surface_offset);
        changed |= ImGui::Checkbox("Reject overlapping footprints", &o.reject_overlap);
        changed |= ImGui::Checkbox("Align prop up to ground normal", &o.align_to_ground);
    }
    if (ImGui::CollapsingHeader("Variation and ground sampling"))
    {
        changed |= number("Minimum yaw", o.min_yaw);
        changed |= number("Maximum yaw", o.max_yaw);
        changed |= number("Probe height above area center", o.probe_height);
        changed |= number("Maximum ground drop", o.max_drop);
    }
    ImGui::SetNextItemWidth(-1);
    changed |= ImGui::InputScalar("Seed", ImGuiDataType_U64, &o.seed);
    if (ImGui::Button("Randomize seed", {-1, 0}))
    {
        o.seed = std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
        changed = true;
    }
    help("Every seed and palette order produces repeatable placement. Randomizing does not modify existing props.");
    s.options_changed |= changed;
    const bool stale = s.options_changed || s.preview.source_state_id != state;
    ImGui::BeginDisabled(!can_edit || o.palette.empty());
    if (ImGui::Button("Preview area fill", {-1, 0}))
        action = MapPropScatterAction::Preview;
    ImGui::EndDisabled();
    ImGui::TextWrapped("Preview: %zu / %zu props; %zu attempts", s.preview.placements.size(), s.preview.requested,
                       s.preview.attempts);
    if (stale && !s.preview.placements.empty())
        ImGui::TextWrapped("Settings or map changed. Preview again before creating.");
    if (!s.preview.warning.empty())
        ImGui::TextWrapped("%s", s.preview.warning.c_str());
    ImGui::BeginDisabled(!can_edit || stale || s.preview.placements.empty());
    if (ImGui::Button("Create static props (one undo)", {-1, 0}))
        action = MapPropScatterAction::Create;
    ImGui::EndDisabled();
    help(
        "Creates real prop_static entities, preserving exact model paths. An editor-only scatter tag links this batch; "
        "no func_group geometry is created.");
    if (!s.status.empty())
        ImGui::TextWrapped("%s", s.status.c_str());
    ImGui::PopID();
    return action;
}
}
