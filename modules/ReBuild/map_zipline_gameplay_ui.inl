// Included in map_zipline_ui.cpp alongside its width-fitting controls.
namespace
{
#include "map_zipline_gameplay_server.inl"
#include "map_zipline_gameplay_inspector.inl"
void refresh_gameplay(const Editor &editor, ZiplineGameplayState &d)
{
    if (d.revision == editor.revision())
        return;
    d.rows.clear();
    for (const auto &e : editor.document().entities)
        if (auto p = identify_zipline_gameplay(e))
        {
            auto label = std::string(p->label) + " #" + std::to_string(e.id);
            const auto panel_radius = [] {
                for (const auto &x : zipline_gameplay_presets())
                    if (x.kind == GameplayKind::VaultPanel)
                        return x.door_radius_sqr;
                return 0.0;
            }();
            if (p->kind == GameplayKind::VaultPanel)
            {
                unsigned doors = 0;
                for (const auto &other : editor.document().entities)
                {
                    const auto delta = other.origin() - e.origin();
                    if (dot(delta, delta) > panel_radius)
                        continue;
                    auto match = identify_zipline_gameplay(other);
                    if (match && (match->kind == GameplayKind::VaultDoor || match->kind == GameplayKind::VaultRight))
                        ++doors;
                }
                label += " (" + std::to_string(doors) + " nearby doors)";
            }
            if (p->kind == GameplayKind::VaultDoor || p->kind == GameplayKind::VaultRight)
            {
                unsigned panels = 0;
                for (const auto &other : editor.document().entities)
                {
                    const auto *other_preset = identify_zipline_gameplay(other);
                    if (!other_preset || other_preset->kind != GameplayKind::VaultPanel)
                        continue;
                    const auto delta = other.origin() - e.origin();
                    if (dot(delta, delta) <= panel_radius)
                        ++panels;
                }
                if (!panels)
                    label += " (no panel)";
                if (panels > 1)
                    label += " (used by more than 1 panel)";
                if (e.property("classname") != p->classname)
                    label += " (needs a script to open it)";
            }
            if (p->kind == GameplayKind::VaultDoor || p->kind == GameplayKind::VaultRight ||
                p->kind == GameplayKind::VaultPanel)
            {
                auto model = e.property("model");
                std::replace(model.begin(), model.end(), '\\', '/');
                if (model != p->model)
                    label += " (own model, not tested)";
            }
            d.rows.emplace_back(e.id, std::move(label));
        }
    d.revision = editor.revision();
}

// Gameplay type tiles: each type's own model rendered as a thumbnail (host-provided), the caption wrapping under
// it. Same edge and caption band as the editor's other pickers (tool_kit::tile_edge, 2 caption lines).
int gameplay_tiles(std::span<const GameplayPreset> profiles, GameplayKind current, const MapZiplinePanelState &state)
{
    namespace kit = rsr::ui;
    const float edge = ImGui::GetFrameHeight() * 3;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const int columns = std::max(1, int((ImGui::GetContentRegionAvail().x + spacing) / (edge + spacing)));
    int picked = -1;
    for (int i = 0; i < int(profiles.size()); ++i)
    {
        const auto &p = profiles[std::size_t(i)];
        if (i % columns)
            ImGui::SameLine();
        ImGui::PushID(i);
        void *image = state.thumbnail && *p.model ? state.thumbnail(p.model, edge - 2 * kit::met().space_s) : nullptr;
        kit::ThumbCard card;
        card.texture = ImTextureRef(reinterpret_cast<ImTextureID>(image));
        card.has_texture = image != nullptr;
        card.icon = kit::Icon::Cube;
        card.caption = p.label;
        card.caption_lines = 2;
        card.selected = state.armed && p.kind == current;
        if (kit::thumb_card("tile", card, {edge, edge + kit::thumb_caption_height(2)}))
            picked = i;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && *p.note)
            ImGui::SetTooltip("%s", p.note);
        ImGui::PopID();
    }
    return picked;
}
// The chosen type's model as a large tile under the grid (the custom model when one is typed).
void gameplay_preview(const MapZiplinePanelState &state, const GameplayPreset &current, const std::string &model)
{
    namespace kit = rsr::ui;
    const float width = ImGui::GetContentRegionAvail().x;
    const float edge = std::min(width, ImGui::GetFrameHeight() * 6);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (width - edge) * .5f));
    void *image = state.thumbnail && !model.empty() ? state.thumbnail(model, edge - 2 * kit::met().space_s) : nullptr;
    kit::ThumbCard card;
    card.texture = ImTextureRef(reinterpret_cast<ImTextureID>(image));
    card.has_texture = image != nullptr;
    card.icon = kit::Icon::Cube;
    card.caption = current.label;
    card.caption_lines = 2;
    card.selected = true;
    kit::thumb_card("##gameplay-picked", card, {edge, edge + kit::thumb_caption_height(2)});
    if (!model.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", model.c_str());
}
// Picking a type arms the host's cursor hologram at once (ZiplinePanelAction::Place): click places, R turns, Shift
// keeps placing, Esc cancels. Editing an option while armed re-arms with the new option.
ZiplinePanelAction gameplay_panel(Editor &editor, MapZiplinePanelState &state, Vec3 camera, bool can_edit)
{
    Id scope("gameplay");
    using Kind = GameplayKind;
    auto &d = state.gameplay;
    const auto profiles = zipline_gameplay_presets();
    const GameplayPreset *current = &profiles.front();
    for (const auto &p : profiles)
        if (d.kind == p.kind)
            current = &p;
    bool rearm = false;
    {
        Disabled lock(!can_edit);
        if (const int picked = gameplay_tiles(profiles, d.kind, state); picked >= 0)
        {
            const auto &p = profiles[std::size_t(picked)];
            if (d.kind != p.kind)
            {
                d.kind = p.kind;
                d.model.fill(0);
                d.dynamic_vault = d.custom_vault_model = false;
                d.guide = d.kind == Kind::Lift;
            }
            d.status.clear();
            current = &p;
            rearm = true;
        }
    }
    std::string model(d.model.data());
    if (model.empty())
        model = current->model;
    gameplay_preview(state, *current, model);
    ImGui::TextWrapped("%s", current->note);
    const bool pairedDoor = d.kind == Kind::DoubleDoor || d.kind == Kind::VaultSet;
    const bool leaf = d.kind == Kind::VaultDoor || d.kind == Kind::VaultRight;
    if (d.kind == Kind::Lift || leaf || d.kind == Kind::VaultPanel || d.kind == Kind::VaultSet)
    {
        ImGui::TextWrapped(
            "This needs a server script. Copy it, load it together with sh_space_elevator.gnut and call "
            "RUT_Gameplay_Init() once before entities load.");
        if (ImGui::Button("Copy the server script", {-1, 0}))
            ImGui::SetClipboardText(gameplayServer);
    }
    // Placed with the cursor hologram: no typed or camera position. A rope's end is an offset from its start.
    (void)camera;
    bool option = false;
    if (d.kind == Kind::Rope)
        option |= coordinates("End, from the start (X, Y, Z)", d.end);
    else if (d.kind == Kind::Lift)
    {
        ImGui::Checkbox("Show the lift area", &d.guide);
        option |= coordinates("Rotation (pitch, yaw, roll)", d.angles);
    }
    else if (d.kind == Kind::VaultSet || d.kind == Kind::HoverTank)
    {
        option |= scalar("Turn (degrees)", d.angles.y);
    }
    else
    {
        if (d.kind == Kind::DoubleDoor)
            option |= scalar("Turn (degrees)", d.angles.y);
        else
            option |= coordinates("Rotation (pitch, yaw, roll)", d.angles);
        if (leaf && ImGui::Checkbox("Open by script (prop_dynamic)", &d.dynamic_vault))
        {
            d.status.clear();
            option = true;
        }
        if (leaf && d.dynamic_vault)
            ImGui::TextWrapped("It opens only when a script of the map opens it.");
        if ((leaf || d.kind == Kind::VaultPanel) && ImGui::Checkbox("Allow any model", &d.custom_vault_model))
            option = true;
        // The type's own model is the default; another model is an optional override.
        if (d.kind != Kind::VaultKey && d.kind != Kind::Music)
        {
            ImGui::TextUnformatted("Custom model");
            if (std::string picked(d.model.data()); state.model_field)
            {
                if (state.model_field(picked))
                {
                    if (picked.size() < d.model.size())
                    {
                        d.model.fill(0);
                        std::copy(picked.begin(), picked.end(), d.model.begin());
                        option = true;
                    }
                    else
                        d.status = "This model path is too long.";
                }
                if (d.model[0] && ImGui::Button("Use the type's own model", {-1, 0}))
                {
                    d.model.fill(0);
                    option = true;
                }
            }
            else
            {
                ImGui::SetNextItemWidth(-1);
                ImGui::InputTextWithHint("##model", *current->model ? current->model : "mdl/...rmdl", d.model.data(),
                                         d.model.size());
                option |= ImGui::IsItemDeactivatedAfterEdit();
            }
        }
    }
    // A typed option re-arms once its field is done, so the hologram never rebuilds per keystroke.
    option = option && !ImGui::IsAnyItemActive();
    if (can_edit && (rearm || (option && state.armed)))
    {
        // The host builds the entities around the world origin and hands them to its cursor hologram.
        d.origin = {};
        if (pairedDoor || d.kind == Kind::HoverTank)
            d.angles = {0, d.angles.y, 0};
        d.status.clear();
        return ZiplinePanelAction::Place;
    }
    if (gameplay_fields(editor, d, state))
        return ZiplinePanelAction::Changed;
    if (!d.status.empty())
        ImGui::TextWrapped("%s", d.status.c_str());
    refresh_gameplay(editor, d);
    if (!d.rows.empty() && ImGui::TreeNode("On this map"))
    {
        ZiplinePanelAction result = ZiplinePanelAction::None;
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(d.rows.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &[id, label] = d.rows[i];
                if (ImGui::Selectable(label.c_str(), std::find(editor.selection().begin(), editor.selection().end(),
                                                               id) != editor.selection().end()))
                {
                    editor.select(id);
                    result = ZiplinePanelAction::Selected;
                }
            }
        ImGui::TreePop();
        return result;
    }
    return ZiplinePanelAction::None;
}
}
