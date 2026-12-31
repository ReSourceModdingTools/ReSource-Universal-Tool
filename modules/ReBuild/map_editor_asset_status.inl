// Package loading and asset problems: a compact readout in the menu bar, details in the docked Problems panel.
const MapAssetLoadingSummary &asset_status_summary(const State &s)
{
    static MapAssetLoadingSummary summary;
    static double next = 0;
    const double now = ImGui::GetTime();
    // The second test covers a new ImGui context restarting the clock.
    if (now >= next || next - now > .5)
    {
        summary = map_assets_loading_summary();
        summary.errors.insert(summary.errors.end(), viewport_effect_problems.begin(), viewport_effect_problems.end());
        if (const auto &failure = preset_pool::missing_models_failure(); !failure.empty())
            summary.errors.push_back(failure);
        for (const auto &problem : reference_map_problems(s.editor))
            summary.errors.push_back(problem);
        if (auto problem = empty_map_problem(s.editor); !problem.empty())
            summary.errors.push_back(std::move(problem));
        next = now + .5;
    }
    return summary;
}
std::size_t asset_problem_count(const MapAssetLoadingSummary &summary)
{
    return summary.errors.size() + !summary.catalog_error.empty() + !map_editor_host_load.error.empty();
}
std::string asset_problem_label(std::size_t count)
{
    return std::to_string(count) + (count == 1 ? " asset problem" : " asset problems");
}
// Camera residency and edit rebuilds are only worth the menu bar while a map is still loading.
bool asset_status_busy(const BackgroundLoading &bg)
{
    return bg.active && (loading_screen.armed || !(bg.streaming || bg.edit));
}
// Empty when there is nothing to report.
std::string asset_status_label(const State &s, const BackgroundLoading &bg)
{
    if (asset_status_busy(bg))
        return bg.text;
    const auto problems = asset_problem_count(asset_status_summary(s));
    return problems ? asset_problem_label(problems) : std::string();
}
// Clicking opens the Problems panel. Returns true while hovered, so the caller keeps its own tooltip away.
bool draw_asset_status_chip(State &s, const BackgroundLoading &bg, const std::string &label, ImVec2 p, float width, float h)
{
    const auto &t = ui::tok();
    const auto &load = map_editor_host_load;
    const bool busy = asset_status_busy(bg);
    const bool hovered =
        ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + width, p.y + h + studio_px(4)});
    studio_text(p, width, h, label.c_str(), hovered ? t.text : busy ? t.accent : t.warn);
    if (busy && bg.progress >= 0)
    {
        auto *d = ImGui::GetWindowDrawList();
        const float y = p.y + h + studio_px(1), fill = std::clamp(bg.progress, 0.f, 1.f);
        d->AddRectFilled({p.x, y}, {p.x + width, y + studio_px(3)}, t.line);
        d->AddRectFilled({p.x, y}, {p.x + width * fill, y + studio_px(3)}, t.accent);
    }
    if (!hovered)
        return false;
    ImGui::BeginTooltip();
    if (load.loading)
    {
        ImGui::TextUnformatted(load.file.c_str());
        ImGui::TextUnformatted(load.stage.c_str());
        ImGui::Text("%.0f%% after %.0f seconds. You can continue editing.", load.fraction * 100.f, load.seconds);
    }
    else if (busy)
        for (const auto &stage : bg.stages)
            ImGui::TextUnformatted(stage.text.c_str());
    ImGui::TextUnformatted("Click for details");
    ImGui::EndTooltip();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        focus_panel(s, MapPanel::Problems);
    return true;
}
void draw_asset_problem_rows(const char *id, const std::vector<std::string> &rows)
{
    // Rows wrap at the panel edge (variable heights, so no fixed-height list clipper).
    ImGui::PushID(id);
    ImGui::PushTextWrapPos(0.f);
    for (const auto &row : rows)
        ImGui::TextUnformatted(row.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopID();
}
// Asset section at the top of the Problems panel.
void draw_asset_problems(const State &s)
{
    const auto bg = background_loading(s);
    const bool busy = asset_status_busy(bg);
    const auto &load = map_editor_host_load;
    const auto &summary = asset_status_summary(s);
    const auto problems = asset_problem_count(summary);
    if (!busy && !summary.indexing && !summary.packages && !problems && summary.blocked.empty())
        return;
    if (load.loading)
    {
        ImGui::TextWrapped("%s", load.file.c_str());
        ImGui::TextWrapped("%s", load.stage.c_str());
        const auto label = std::to_string(load.done) + " / " + std::to_string(load.total) + " packages";
        ImGui::ProgressBar(load.fraction, {-1, 0}, label.c_str());
    }
    else
    {
        if (busy)
            for (const auto &stage : bg.stages)
                ImGui::TextUnformatted(stage.text.c_str());
        else
            ImGui::TextDisabled("%zu packages loaded", summary.packages);
        if (ImGui::IsItemHovered())
        {
            ImGui::BeginTooltip();
            auto counts = [](const char *name, const MapAssetLoadingSummary::Counts &c) {
                ImGui::Text("%s: %zu to choose from, %zu loaded, %zu waiting", name, c.catalog, c.ready, c.pending);
            };
            counts("Models", summary.models);
            counts("Materials", summary.materials);
            counts("Particles", summary.particles);
            ImGui::TextUnformatted("Assets load when the map or a list needs them");
            ImGui::EndTooltip();
        }
    }
    if (problems)
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().warn), "%s",
                           asset_problem_label(problems).c_str());
    if (!load.error.empty())
        ImGui::TextWrapped("%s", load.error.c_str());
    if (!summary.catalog_error.empty())
        ImGui::TextWrapped("The list of assets cannot be read: %s", summary.catalog_error.c_str());
    draw_asset_problem_rows("used", summary.errors);
    if (!summary.blocked.empty() &&
        ImGui::TreeNode("##blocked", "%zu assets that cannot be shown", summary.blocked.size()))
    {
        draw_asset_problem_rows("blocked", summary.blocked);
        ImGui::TreePop();
    }
    ImGui::Separator();
}
