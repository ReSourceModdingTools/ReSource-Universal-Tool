// The optional asset shelf links to the same browsers as the Content drawer.
void draw_asset_shelf(State &s, ID3D11Device *)
{
    for (auto tab : {PropTab::Assets, PropTab::Material, PropTab::Models})
    {
        if (tab != PropTab::Assets)
            ImGui::SameLine();
        if (ImGui::Button(tab == PropTab::Material ? "Materials" : map_layout::prop_tab_name(tab)))
            focus_prop_tab(s, tab);
    }
}
// Each viewport frame: a Content browser drag of something placeable (model, particle, decal) arms it like a click,
// so its hologram or surface preview follows the cursor before the drop; a drag that ended elsewhere cancels.
// Arming waits until the pointer is over the viewport, so drags onto other targets (preset slots) keep their panel.
void place_drag_update(State &s, bool over_viewport)
{
    place_drag_cancel(s);
    const auto *payload = ImGui::GetDragDropPayload();
    if (!over_viewport || !payload || !payload->IsDataType(map_asset_payload_type))
        return;
    auto &d = place_drag();
    if (d.source == payload->SourceId)
        return;
    d = {};
    d.source = payload->SourceId;
    MapAssetSelection asset;
    std::string error;
    if (!decode_map_asset_drop(payload->Data, std::size_t(payload->DataSize), asset, error) ||
        (asset.kind != MapBrowserAssetKind::Model && asset.kind != MapBrowserAssetKind::Particle &&
         asset.kind != MapBrowserAssetKind::Decal))
        return;
    d.prior = s.authoring;
    d.prior_page = s.authoring_page;
    use_browser_asset(s, asset);
    d.armed = placing(s) || s.authoring == AuthoringMode::Particles || s.authoring == AuthoringMode::Decal;
    d.decal = asset.kind == MapBrowserAssetKind::Decal;
}
void draw_content_panel(State &s, ID3D11Device *device)
{
    auto &rt = layout_rt;
    const char *tabs[] = {"Assets", "Materials", "Models", "In map"};
    const auto &preset = map_layout::active_preset();
    const int tab_count = (shared_tools(preset) || preset.at(MapPanel::Content).slot == Slot::Rail) ? 4 : 3;
    if (ImGui::BeginTabBar("rb-content-tabs"))
    {
        for (int i = 0; i < tab_count; ++i)
        {
            if (ImGui::BeginTabItem(tabs[i], nullptr, rt.content_request == i ? ImGuiTabItemFlags_SetSelected : 0))
            {
                rt.content_tab = i;
                if (ImGui::BeginChild("rb-content-scroll", {0, 0}, false))
                {
                    if (i == 0)
                        unified_asset_browser(s, device);
                    else if (i == 1)
                        material_browser(s, device);
                    else if (i == 2)
                        model_browser(s, device);
                    else
                        draw_document_references(s);
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    rt.content_request = -1;
}
