// Shared visual picker for everything that places a model: real model thumbnails (tool_kit::model_thumbnail, the
// game-material renders) in a wrapping grid, and a larger preview of the chosen entry. A pick arms the one shared
// placement hologram (map_editor_placement.inl): click places, R turns, Shift keeps placing, Esc cancels. Dragging
// a tile into the viewport arms and drops it the same way.
#include "map_editor_tool_kit.inl" // map_editor_prop_entities.inl
namespace model_picker
{
struct Entry
{
    std::string caption, model, about;
    kit::Icon icon = kit::Icon::Cube;
    bool enabled = true;
};
inline ImTextureRef texture(ID3D11ShaderResourceView *image)
{
    return ImTextureRef(reinterpret_cast<ImTextureID>(image));
}
// The chosen entry as a large tile with its name under it.
inline void preview(ID3D11Device *device, const std::string &model, const char *caption,
                    kit::Icon icon = kit::Icon::Cube)
{
    const float width = ImGui::GetContentRegionAvail().x;
    const float edge = std::min(width, tk::tile_edge() * 2);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (width - edge) * .5f));
    auto *image = model.empty() ? nullptr : tk::model_thumbnail(device, model, tk::tile_image_edge(edge));
    tk::image_tile("##picked", texture(image), image != nullptr, caption, true, edge, icon, false,
                   tk::tile_caption_lines, false, [&](float big) { return ImTextureRef(reinterpret_cast<ImTextureID>(tk::model_thumbnail(device, model, big))); });
    if (!model.empty())
        tk::tip(model.c_str());
}
// Entries as thumbnail tiles. A click (or a drag into the viewport) calls arm with the entry's index; selected
// draws the selection frame. Returns the index clicked this frame, or -1.
inline int grid(State &s, const char *id, std::span<const Entry> entries, int selected, ID3D11Device *device,
                const std::function<void(int)> &arm)
{
    ImGui::PushID(id);
    int picked = -1;
    const float edge = tk::tile_edge();
    const int columns = tk::tile_columns(edge);
    for (int i = 0; i < int(entries.size()); ++i)
    {
        const auto &e = entries[std::size_t(i)];
        if (i % columns)
            ImGui::SameLine();
        ImGui::PushID(i);
        auto *image = e.model.empty() ? nullptr : tk::model_thumbnail(device, e.model, tk::tile_image_edge(edge));
        ImGui::BeginDisabled(!e.enabled);
        if (tk::image_tile("tile", texture(image), image != nullptr, e.caption.c_str(), i == selected, edge, e.icon,
                           false, tk::tile_caption_lines, false, [&](float big) { return ImTextureRef(reinterpret_cast<ImTextureID>(tk::model_thumbnail(device, e.model, big))); }))
        {
            picked = i;
            if (arm)
                arm(i);
        }
        if (e.enabled && arm)
            place_drag_source(s, e.caption.c_str(), [&] { arm(i); });
        ImGui::EndDisabled();
        if (!e.about.empty() || !e.model.empty())
            tk::tip((e.about.empty() ? e.model : e.model.empty() ? e.about : e.about + "\n" + e.model).c_str());
        ImGui::PopID();
    }
    ImGui::PopID();
    return picked;
}
// The loaded model catalog as a searchable thumbnail grid, rows virtualised. Sets model and returns true on a pick.
inline bool catalog(const char *id, std::string &model, std::span<const std::string> names, ID3D11Device *device)
{
    ImGui::PushID(id);
    struct Filter
    {
        std::string text, applied;
        std::size_t count = ~std::size_t{};
        std::vector<std::size_t> shown;
    };
    static std::unordered_map<ImGuiID, Filter> filters;
    auto &f = filters[ImGui::GetID("filter")];
    tk::search("##search", f.text, "Search models");
    if (f.text != f.applied || f.count != names.size())
    {
        f.shown.clear();
        for (std::size_t i = 0; i < names.size(); ++i)
            if (tk::contains_ci(names[i], f.text))
                f.shown.push_back(i);
        f.applied = f.text;
        f.count = names.size();
    }
    bool changed = false;
    if (names.empty())
    {
        if (!preset_pool::loading_status("models"))
            tk::hint("No installed game found");
    }
    else if (f.shown.empty())
        tk::hint("Nothing matches.");
    if (!names.empty())
        tk::tile_size_control();
    const float edge = tk::tile_edge();
    const int columns = tk::tile_columns(edge);
    const float row_height = tk::tile_height(edge) + ImGui::GetStyle().ItemSpacing.y;
    const int rows = int((f.shown.size() + std::size_t(columns) - 1) / std::size_t(columns));
    // Tiles draw in the pane's own window (no scrolling child); the clipper skips rows outside its visible rect.
    if (rows)
    {
        ImGuiListClipper clip;
        clip.Begin(rows, row_height);
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
                for (int c = 0; c < columns; ++c)
                {
                    const std::size_t at = std::size_t(r) * std::size_t(columns) + std::size_t(c);
                    if (at >= f.shown.size())
                        break;
                    const auto &name = names[f.shown[at]];
                    if (c)
                        ImGui::SameLine();
                    ImGui::PushID(int(f.shown[at]));
                    auto *image = tk::model_thumbnail(device, name, tk::tile_image_edge(edge));
                    if (tk::image_tile("m", texture(image), image != nullptr, tk::leaf(name).c_str(), name == model,
                                       edge, kit::Icon::Cube, false, tk::tile_caption_lines, false,
                                       [&](float big) { return ImTextureRef(reinterpret_cast<ImTextureID>(tk::model_thumbnail(device, name, big))); }) &&
                        name != model)
                    {
                        model = name;
                        changed = true;
                    }
                    tk::tip(name.c_str());
                    ImGui::PopID();
                }
    }
    ImGui::PopID();
    return changed;
}
}
