// Inside porting_ui: the queue column.
{
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * m.scale, 10 * m.scale});
    ImGui::BeginChild("report-queue", {queueW, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    stage::steel(origin, {origin.x + queueW, origin.y + height});
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = 34 * m.scale;
        const auto title = plate::type(plate::Face::Saira, 22), count = plate::type(plate::Face::Body, 17);
        plate::text(title, p, h, plate::kWhite, "Queue");
        plate::text_within(count, {p.x + plate::width(title, "Queue") + 12 * m.scale, p.y + m.scale}, h,
                           p.x + w - 2 * (h + 6 * m.scale), stage::kText, port_count(view.items.size(), "asset"));
        const auto add = [&](const char *id, ui::Icon icon, float right, const char *tooltip) {
            const ImVec2 b{p.x + w - right, p.y + h}, a{b.x - h, p.y};
            const bool hit = stage::small_button(id, "", a, b, !active);
            ui::draw_icon(ImGui::GetWindowDrawList(), icon, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, 18 * m.scale,
                          active ? stage::kDim : plate::kWhite);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", tooltip);
            return hit;
        };
        if (add("add-files", ui::Icon::Plus, h + 6 * m.scale, "Add files"))
            runCommand(PortAddFiles);
        if (add("add-folder", ui::Icon::Folder, 0, "Add folder"))
            runCommand(PortAddFolder);
        ImGui::SetCursorScreenPos({p.x, p.y + h + 6 * m.scale});
        ui::search_field("##filter", view.filter, int(sizeof view.filter), "Filter");
        const ImVec2 f{p.x, ImGui::GetItemRectMax().y + 8 * m.scale};
        const bool two = view.attentionCount != 0;
        const std::string allLabel = "All " + std::to_string(view.items.size()),
                          attentionLabel = "Needs attention " + std::to_string(view.attentionCount);
        // Halves, or less for "All" where the second label needs the room.
        const float need = stage::small_button_width(attentionLabel),
                    first = two ? std::max(w * .25f, std::min(w * .5f, w - need) - 6 * m.scale) : w, line = 32 * m.scale;
        const auto pickMode = [&](const char *id, const std::string &label, float x, float wide, int mode) {
            const bool chosen = view.filterMode == mode;
            if (stage::small_button(id, label, {x, f.y}, {x + wide, f.y + line}, true,
                                    chosen ? stage::kTeal : stage::kInkPlate, chosen ? stage::kTealInk : stage::kText))
                view.filterMode = mode == 1 && chosen ? 0 : mode;
        };
        pickMode("all", allLabel, f.x, first, 0);
        RSR_TUT_CONTROL("report.filter.all");
        if (two)
        {
            pickMode("attention", attentionLabel, f.x + first + 6 * m.scale, w - first - 6 * m.scale, 1);
            RSR_TUT_CONTROL("report.filter.attention");
        }
        ImGui::SetCursorScreenPos({p.x, f.y + line + 6 * m.scale});
    }
    std::string foot, elapsed;
    std::vector<std::string> kinds;
    if (!view.items.empty())
    {
        std::size_t done = 0;
        for (const auto &item : view.items)
            done += item.converted;
        foot = porting || done ? std::to_string(done) + " of " + std::to_string(view.items.size()) + " done"
                               : std::to_string(view.readyCount) + " of " + std::to_string(view.items.size()) + " ready";
        if (porting)
            elapsed = port_duration(port_clock() - view.run.begun);
        static const char *const names[] = {"model", "material", "texture", "animation", "particle effect", "other file"};
        for (int i = 0; i < 6; ++i)
            if (view.typeCount[i])
            {
                const auto part = port_count(std::size_t(view.typeCount[i]), names[i]);
                const auto body = plate::type(plate::Face::Body, 16);
                if (!kinds.empty() && plate::width(body, kinds.back() + ", " + part) < queueW - 54 * m.scale)
                    kinds.back() += ", " + part;
                else
                    kinds.push_back(part);
            }
    }
    const float bottom = origin.y + height - 12 * m.scale, left = ImGui::GetCursorScreenPos().x,
                right = left + ImGui::GetContentRegionAvail().x;
    const float footH = foot.empty() ? 0 : stage::summary_height(kinds.size()) + 10 * m.scale, dropH = 48 * m.scale;
    const float listH = std::max(60 * m.scale, bottom - footH - dropH - 12 * m.scale - ImGui::GetCursorScreenPos().y);
    ImGui::BeginChild("report-queue-list", {0, listH}, 0);
    const bool queueFocused = ImGui::IsWindowFocused();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * m.scale});
    const auto drawRows = [&](const std::vector<int> &list) {
        ImGuiListClipper clip;
        clip.Begin(int(list.size()), stage::queue_row_height() + 4 * m.scale);
        while (clip.Step())
            for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
            {
                const int index = list[n];
                auto &item = view.items[index];
                ImGui::PushID(index);
                const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
                const bool hit =
                    ImGui::InvisibleButton("##row", {w, stage::queue_row_height()}, ImGuiButtonFlags_EnableNav);
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
                if (hit)
                {
                    if (ImGui::GetIO().KeyCtrl)
                        setSelected(item, !item.selected);
                    else
                    {
                        for (auto &other : view.items)
                            if (other.selected)
                                setSelected(other, false);
                        setSelected(item, true);
                    }
                    focusOn(index);
                    if (path_utf8(item.path).filename() == "notes.txt")
                        RSR_TUT_EVENT("report.notes_focused");
                }
                RSR_TUT_CONTROL_N("report.row.", path_text(path_utf8(item.path).filename()));
                const auto state = porting ? view.run.state_of(item.key, item.path) : std::string();
                const bool working = porting && !item.converted && state == "Converting";
                std::string detail = item.subtitle.empty() ? item.ext : item.subtitle;
                if (working)
                    detail += ", converting";
                else if (item.converted)
                    detail += ", converted";
                else if (!item.missing.empty())
                    detail += ", " + port_count(item.missing.size(), "file") + " missing";
                else if (!item.statusLabel.empty())
                    detail += ", " + lower(item.statusLabel);
                const auto image = port_thumb(item, stage::queue_row_picture());
                view.settling |= image.pending;
                stage::queue_row(a, b, item.title, detail,
                                 item.converted      ? stage::RowState::Done
                                 : working           ? stage::RowState::Working
                                 : item.attention()  ? stage::RowState::Blocked
                                                     : stage::RowState::Waiting,
                                 item.selected || index == view.focus, hovered, image, item.icon,
                                 working ? view.run.progress : 0);
                if (focused && ImGui::GetIO().NavVisible)
                    ImGui::GetWindowDrawList()->AddRect(a, b, plate::kWhite, 0, 0, 2 * m.scale);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s", item.path.c_str());
                if (ImGui::BeginPopupContextItem("row-menu"))
                {
                    if (!item.selected)
                    {
                        for (auto &other : view.items)
                            if (other.selected)
                                setSelected(other, false);
                        setSelected(item, true);
                    }
                    if (ImGui::MenuItem("Remove from queue", "Del", false, !active))
                        runCommand(PortRemoveSelected);
                    if (ImGui::MenuItem("Locate missing files...", nullptr, false, !active && !item.missing.empty()))
                        runCommand(PortLocateFiles);
                    if (ImGui::MenuItem("Check again", nullptr, false, !active))
                        runCommand(PortReinspect);
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
    };
    if (view.items.empty())
    {
        ImGui::Dummy({0, m.space_s});
        ImGui::TextWrapped("%s", view.inspecting              ? "Checking..."
                                 : view.inspectError.empty() ? "Nothing queued yet."
                                                             : "The added files could not be checked.");
    }
    if (!view.attentionList.empty())
    {
        stage::heading("Needs attention", std::to_string(view.attentionList.size()), 17);
        drawRows(view.attentionList);
    }
    if (!view.readyList.empty())
    {
        stage::heading(porting ? "Porting" : "Ready", std::to_string(view.readyList.size()), 17);
        drawRows(view.readyList);
    }
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("report.panel.list");
    ImGui::EndChild();
    if (queueFocused && !active && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        runCommand(PortRemoveSelected);
    focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
    if (queueFocused && !active && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_L, false) && focus &&
        !focus->missing.empty())
        runCommand(PortLocateFiles);
    const float dropY = bottom - footH - dropH;
    if (stage::drop_area("report-drop-queue", "Drop files or folders to add", {left, dropY}, {right, dropY + dropH}) &&
        !active)
        runCommand(PortAddFiles);
    if (!foot.empty())
        stage::summary({left, bottom - footH + 10 * m.scale}, {right, bottom}, foot, kinds, elapsed);
    RSR_TUT_TARGET_WINDOW("report.panel.queue");
    ImGui::EndChild();
    ImGui::PopStyleColor();
    focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
}
