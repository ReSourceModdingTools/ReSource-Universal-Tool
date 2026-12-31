// The traversal panel: jump pads, doors, vaults and lifts.
#include "modules/ReBuild/map_zipline_ui.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "map_zipline_gameplay_keys.hpp"
#include "formats/map_entity_output.hpp"
#include "engine/ui_kit.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <unordered_set>
namespace rsr::map
{
namespace
{
struct Id
{
    explicit Id(const char *name) { ImGui::PushID(name); }
    ~Id() { ImGui::PopID(); }
};
struct Disabled
{
    explicit Disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
    ~Disabled() { ImGui::EndDisabled(); }
};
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
bool coordinates(const char *label, Vec3 &p)
{
    auto shown = std::string(label);
    if (auto p = shown.find("##"); p != shown.npos)
        shown.resize(p);
    rsr::ui::prop_label(shown.c_str());
    double values[] = {p.x, p.y, p.z};
    ImGui::SetNextItemWidth(-1);
    bool changed = ImGui::InputScalarN((std::string("##") + label).c_str(), ImGuiDataType_Double, values, 3, nullptr,
                                       nullptr, "%.3f");
    if (changed)
        p = {values[0], values[1], values[2]};
    return changed;
}
bool scalar(const char *label, double &value)
{
    rsr::ui::prop_label(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputDouble((std::string("##") + label).c_str(), &value, 0, 0, "%.3f");
}
}
#include "map_zipline_gameplay_ui.inl"
ZiplinePanelAction draw_map_zipline_gameplay_panel(Editor &editor, MapZiplinePanelState &state, Vec3 camera,
                                                   bool can_edit)
{
    Id id("native-zipline-panel");
    return gameplay_panel(editor, state, camera, can_edit);
}
void test_map_zipline_ui()
{
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *current;
        ImGuiContext *previous;
        ~Cleanup()
        {
            ImGui::DestroyContext(current);
            ImGui::SetCurrentContext(previous);
        }
    } cleanup{context, previous};
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1200, 900};
    io.DeltaTime = 1.f / 60;
    unsigned char *pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Editor editor;
    MapZiplinePanelState state;
    auto frame = [&](float w, float h, bool can_edit) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({w, h});
        ImGui::Begin("Native zipline panel fixture");
        auto action = draw_map_zipline_gameplay_panel(editor, state, {0, 0, 64}, can_edit);
        if (action != ZiplinePanelAction::None)
            throw std::runtime_error("Inactive zipline UI frame mutated editor");
        ImGui::End();
        ImGui::Render();
    };
    const auto revision = editor.revision();
    for (const auto &profile : zipline_gameplay_presets())
    {
        state.gameplay.kind = profile.kind;
        frame(420, 820, true);
        frame(420, 120, false);
        frame(900, 820, true);
    }
    if (editor.revision() != revision)
        throw std::runtime_error("Unchanged traversal panel frames changed the map");
}
}
