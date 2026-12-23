// Inside porting_ui: conversion plan, dependencies and log below the picture.
{
    const ImVec2 origin = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * m.scale, 12 * m.scale});
    ImGui::BeginChild("report-lower", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    stage::steel(origin, {origin.x + size.x, origin.y + size.y});
    const int found = focus ? int(focus->related.size()) : 0, lost = focus ? int(focus->missing.size()) : 0;
    const float locateW = stage::small_button_width("Locate...");
    int queueMissing = 0;
    for (const auto &item : view.items)
        queueMissing += int(item.missing.size());
    const ImVec2 bar = ImGui::GetCursorScreenPos();
    const float barEnd = bar.x + ImGui::GetContentRegionAvail().x, barH = 36 * m.scale;
    const std::vector<std::string> pages{"Conversion plan",
                                         found + lost ? "Dependencies " + std::to_string(found + lost) : "Dependencies", "Log"};
    int page = view.logDock ? 2 : view.bench;
    if (stage::tabs("bench", &page, pages, bar))
    {
        view.logDock = page == 2;
        if (page != 2)
            view.bench = page;
    }
    float right = barEnd;
    const auto place = [&](const char *id, const std::string &label, bool enabled = true) {
        const float w = stage::small_button_width(label);
        const bool hit = stage::small_button(id, label, {right - w, bar.y}, {right, bar.y + barH}, enabled);
        right -= w + 6 * m.scale;
        return hit;
    };
    if (page == 2)
    {
        if (place("save", "Save..."))
            runCommand(PortSaveLog);
        RSR_TUT_TARGET("report.log.save");
        if (place("clear", "Clear"))
            runCommand(PortClearLog);
        RSR_TUT_TARGET("report.log.clear");
        auto &verbose = pref("verbose", "false");
        const bool on = verbose == "true";
        const float w = stage::small_button_width("Verbose");
        if (stage::small_button("verbose", "Verbose", {right - w, bar.y}, {right, bar.y + barH}, !active,
                                on ? stage::kTeal : stage::kInkPlate, on ? stage::kTealInk : stage::kText))
            verbose = on ? "false" : "true";
        RSR_TUT_TARGET("report.log.verbose");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Write every step to the log of the next run");
    }
    else if (page == 1)
    {
        if (queueMissing && place("locate-all", "Locate folder for all", !active))
            runCommand(PortLocateFolder);
        static const char *const modes[] = {"Graph", "Strip"};
        const float w = ImGui::CalcTextSize("GraphStrip").x + 4 * m.space_m + 4 * m.scale;
        ImGui::SetCursorScreenPos({right - w, bar.y});
        ui::segmented("dep-mode", &view.depMode, modes, 2);
    }
    else
    {
        const std::string note = "Original files stay as they are";
        const auto body = plate::type(plate::Face::Body, 16);
        const float x = barEnd - plate::width(body, note);
        if (x > bar.x + 420 * m.scale)
            plate::text(body, {x, bar.y}, barH, stage::kText, note);
    }
    ImGui::SetCursorScreenPos({bar.x, bar.y + barH + 10 * m.scale});
    if (page == 2)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, stage::kInkPlate);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * m.scale, 10 * m.scale});
        ImGui::BeginChild("port-log", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleVar();
        ui::push_font_mono();
        ImGui::TextUnformatted(view.log.text.c_str(), view.log.text.c_str() + view.log.text.size());
        ui::pop_font();
        if (active && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4)
            ImGui::SetScrollHereY(1.f);
        RSR_TUT_TARGET_WINDOW("report.panel.log");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    else if (page == 0)
    {
        ImGui::BeginChild("plan", {0, 0}, 0);
        [[maybe_unused]] const ImVec2 planAt = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        if (!focus)
            ImGui::TextUnformatted("Select an asset to see how it is converted.");
        else
        {
            ImVec2 p = planAt;
            const float step = stage::plan_row_height() + 6 * m.scale;
            const auto row = [&](int id, const stage::PlanRow &r) {
                ImGui::PushID(id);
                const bool hit = ImGui::IsRectVisible(p, {p.x + w, p.y + step}) && stage::plan_row("row", p, w, r);
                ImGui::PopID();
                p.y += step;
                return hit;
            };
            const auto assetRow = [&](int index) {
                const auto &item = view.items[index];
                stage::PlanRow r;
                static const char *const names[] = {"Model", "Material", "Texture", "Animation", "Particles", "File"};
                r.kind = names[item.kind];
                r.detail = item.title;
                r.from = view.facts && &item == focus && !view.facts->format.empty() ? view.facts->format : item.source;
                r.to = item.target.empty() ? (item.unsupported ? "No route" : "") : item.target;
                r.note = item.converted ? "Converted" : item.unsupported ? "Not supported" : item.action;
                r.tip = item.note.empty() ? item.path : item.path + "\n" + item.note;
                r.blocked = item.unsupported;
                return row(index, r);
            };
            const int self = int(focus - view.items.data());
            assetRow(self);
            if (view.facts && view.facts->skins > 1)
            {
                stage::PlanRow r;
                r.kind = "Skins";
                r.detail = port_count(view.facts->skins, "skin");
                r.to = pref("convert-camos", "true") == "true" ? "With source camos" : "Without source camos";
                r.note = "Skin families kept";
                r.tip = "Click for the source camo setting";
                if (row(-1, r))
                    view.tab = 1, view.shownTab = -1, g_portTutorialMore = true;
            }
            const auto related = focus->related;
            const auto missingFiles = focus->missing;
            int picked = -1;
            for (int other : related)
                if (assetRow(other))
                    picked = other;
            for (std::size_t k = 0; k < missingFiles.size(); ++k)
            {
                stage::PlanRow r;
                r.kind = "Missing";
                r.detail = port_short_name(missingFiles[k]);
                r.to = "Not found";
                r.note = active ? "" : "Click to locate";
                r.tip = missingFiles[k];
                r.blocked = true;
                if (row(-2 - int(k), r) && !active)
                    runCommand(PortLocateFiles);
            }
            if (picked >= 0)
                focusOn(picked);
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy({w, 1});
        }
        RSR_TUT_TARGET_RECT("report.plan", planAt, ImVec2(planAt.x + w, std::max(planAt.y + 40 * m.scale, ImGui::GetCursorScreenPos().y)));
        ImGui::EndChild();
        focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
    }
    else
    {
        const float listH = queueMissing > lost ? std::min(3, queueMissing) * (34 * m.scale) + 34 * m.scale : 0;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, stage::kInkPlate);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14 * m.scale, 12 * m.scale});
        ImGui::BeginChild("dep-canvas", {0, std::max(70 * m.scale, ImGui::GetContentRegionAvail().y - listH)},
                          ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleVar();
        if (!focus)
            ImGui::TextDisabled("Select an asset to see what it uses.");
        else if (view.depMode == 1)
        {
            const ImVec2 card{104 * m.scale, 104 * m.scale};
            int shown = 0, picked = -1;
            for (int j : focus->related)
            {
                auto &other = view.items[j];
                ui::ThumbCard c;
                c.icon = other.icon;
                c.caption = other.title.c_str();
                ui::apply_thumb(c, port_thumb(other));
                ImGui::PushID(j);
                if (shown++)
                    ImGui::SameLine(0, m.space_s);
                if (ui::thumb_card("##dep", c, card))
                    picked = j;
                ImGui::PopID();
            }
            for (int k = 0; k < lost; ++k)
            {
                ui::ThumbCard c;
                c.icon = ui::Icon::Warning;
                c.icon_color = t.err;
                c.tone = ui::Tone::Err;
                const auto &text = focus->missing[k];
                const auto brief = port_short_name(text);
                c.caption = brief.c_str();
                ImGui::PushID("missing");
                ImGui::PushID(k);
                if (shown++)
                    ImGui::SameLine(0, m.space_s);
                if (ui::thumb_card("##missing", c, card) && !active)
                    runCommand(PortLocateFiles);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s\nClick to locate", text.c_str());
                ImGui::PopID();
                ImGui::PopID();
            }
            if (!shown)
                ImGui::TextDisabled("No dependencies reported for this asset.");
            if (picked >= 0)
                focusOn(picked);
        }
        else
        {
            // Graph: the asset on the left, related queue items, then missing files with Locate.
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float cw = ImGui::GetContentRegionAvail().x, nodeH = 44 * m.scale, gap = 10 * m.scale, colGap = 56 * m.scale;
            const bool stack = found && lost && cw < 900 * m.scale;
            const int columns = found && lost && !stack ? 3 : 2, rows = stack ? found + lost : std::max({1, found, lost});
            const auto strong = plate::type(plate::Face::Semi, 17), body = plate::type(plate::Face::Body, 15);
            float nodeW = std::max((cw - float(columns - 1) * colGap) / float(columns), 200 * m.scale);
            const float totalH = float(rows) * (nodeH + gap) - gap;
            // The asset stays in view while a long list scrolls.
            const float visible = std::max(0.f, std::min(totalH, ImGui::GetWindowHeight() - 24 * m.scale) - nodeH);
            const float rootY = o.y + std::min(totalH - nodeH, ImGui::GetScrollY() + visible * .5f);
            const float relatedY = o.y + (stack ? float(lost) * (nodeH + gap) : 0), x1 = o.x + nodeW + colGap,
                        x2 = x1 + (columns == 3 ? nodeW + colGap : 0);
            const auto wire = [&](float x, float y, bool isMissing, float lane) {
                const ImU32 c = isMissing ? stage::kRed : stage::kMint;
                const float w = 2 * m.scale, from = rootY + nodeH * .5f + (isMissing && found ? 6 * m.scale : 0), to = y + nodeH * .5f,
                            turn = x - colGap * lane;
                plate::fill({o.x + nodeW, from - w * .5f}, {turn + w * .5f, from + w * .5f}, c);
                plate::fill({turn - w * .5f, std::min(from, to) - w * .5f}, {turn + w * .5f, std::max(from, to) + w * .5f}, c);
                plate::fill({turn - w * .5f, to - w * .5f}, {x, to + w * .5f}, c);
            };
            if (lost)
                for (int k = 0; k < lost; ++k)
                    wire(x2, o.y + float(k) * (nodeH + gap), true, .35f);
            for (int j = 0; j < found; ++j)
                wire(x1, relatedY + float(j) * (nodeH + gap), false, .6f);
            const auto node = [&](const PortItem &item, ImVec2 at) {
                const ImVec2 q{at.x + nodeW, at.y + nodeH}, pic{at.x + 5 * m.scale + 52 * m.scale, q.y};
                if (!ImGui::IsRectVisible(at, q))
                    return false;
                const bool hit = plate::area("node", at, q), hovered = ImGui::IsItemHovered(), nav = ImGui::IsItemFocused();
                if (hovered)
                    ImGui::SetTooltip("%s", item.path.c_str());
                plate::bone(stage::box(at, q), at, q);
                plate::fill(at, {at.x + 5 * m.scale, q.y}, item.attention() && !item.converted ? stage::kRed : stage::kTeal);
                plate::fill({at.x + 5 * m.scale, at.y}, pic, stage::kInkPlate);
                if (const auto image = port_thumb(item); image.ready)
                    stage::cover(image, {at.x + 5 * m.scale, at.y}, pic);
                else
                    ui::draw_icon(ImGui::GetWindowDrawList(), item.icon, {at.x + 31 * m.scale, at.y + nodeH * .5f},
                                  20 * m.scale, stage::kText);
                plate::text_within(strong, {pic.x + 10 * m.scale, at.y + 1 * m.scale}, 23 * m.scale, q.x - 6 * m.scale,
                                   stage::kInk, item.title);
                plate::text_within(body, {pic.x + 10 * m.scale, at.y + 22 * m.scale}, 18 * m.scale, q.x - 6 * m.scale,
                                   stage::kInkDim, item.subtitle);
                if (hovered || (nav && ImGui::GetIO().NavVisible))
                    stage::frame(stage::box(at, q), stage::kTealBright, 2 * m.scale);
                return hit;
            };
            ImGui::PushID("root");
            node(*focus, {o.x, rootY});
            ImGui::PopID();
            int picked = -1;
            for (int j = 0; j < found; ++j)
            {
                ImGui::PushID(j);
                if (node(view.items[focus->related[j]], {x1, relatedY + float(j) * (nodeH + gap)}))
                    picked = focus->related[j];
                ImGui::PopID();
            }
            const auto missingFiles = focus->missing;
            for (int k = 0; k < lost; ++k)
            {
                const ImVec2 at{x2, o.y + float(k) * (nodeH + gap)}, q{at.x + nodeW, at.y + nodeH};
                plate::fill(at, q, stage::kRed);
                plate::text_within(strong, {at.x + 14 * m.scale, at.y}, nodeH, q.x - locateW - 14 * m.scale, plate::kWhite,
                                   port_short_name(missingFiles[k]));
                if (ImGui::IsMouseHoveringRect(at, q) && ImGui::IsWindowHovered())
                    ImGui::SetTooltip("%s", missingFiles[k].c_str());
                ImGui::PushID(1000000 + k);
                if (stage::small_button("locate", "Locate...", {q.x - locateW - 6 * m.scale, at.y + 6 * m.scale},
                                        {q.x - 6 * m.scale, q.y - 6 * m.scale}, !active, plate::kWhite, stage::kInk))
                    runCommand(PortLocateFiles);
                ImGui::PopID();
            }
            if (!found && !lost)
                plate::text_within(plate::type(plate::Face::Body, 17), {x1, rootY}, nodeH, x1 + nodeW, stage::kDim,
                                   "No dependencies reported for this asset.");
            ImGui::SetCursorScreenPos(o);
            ImGui::Dummy({std::max(1.f, x2 + nodeW - o.x), totalH});
            if (picked >= 0)
                focusOn(picked);
        }
        RSR_TUT_TARGET_WINDOW("report.panel.graph");
        ImGui::EndChild();
        ImGui::PopStyleColor();
        if (queueMissing > lost)
        {
            [[maybe_unused]] const ImVec2 missingAt = ImGui::GetCursorScreenPos();
            stage::heading("Missing in the whole queue", std::to_string(queueMissing), 17);
            ImGui::BeginChild("queue-missing", {0, 0}, 0);
            for (std::size_t a = 0; a < view.items.size(); ++a)
                for (std::size_t k = 0; k < view.items[a].missing.size(); ++k)
                {
                    const auto &text = view.items[a].missing[k];
                    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + ImGui::GetContentRegionAvail().x, p.y + 30 * m.scale};
                    ImGui::Dummy({q.x - p.x, q.y - p.y});
                    if (!ImGui::IsItemVisible())
                        continue;
                    const ImVec2 after = ImGui::GetCursorScreenPos();
                    plate::fill(p, q, stage::kInkPlate);
                    plate::fill(p, {p.x + 5 * m.scale, q.y}, stage::kRed);
                    const float middle = p.x + (q.x - p.x) * .42f, end = q.x - locateW - 10 * m.scale;
                    plate::text_within(plate::type(plate::Face::Semi, 16), {p.x + 16 * m.scale, p.y}, 30 * m.scale,
                                       middle - 8 * m.scale, stage::kText, port_short_name(text));
                    plate::text_within(plate::type(plate::Face::Body, 16), {middle, p.y}, 30 * m.scale, end, stage::kDim,
                                       view.items[a].title);
                    if (ImGui::IsMouseHoveringRect(p, {end, q.y}) && ImGui::IsWindowHovered())
                        ImGui::SetTooltip("%s", text.c_str());
                    ImGui::PushID(int(a));
                    ImGui::PushID(int(k));
                    if (stage::small_button("locate", "Locate...", {q.x - locateW, p.y}, q, !active, stage::kRaised))
                        runCommand(PortLocateFiles);
                    ImGui::PopID();
                    ImGui::PopID();
                    ImGui::SetCursorScreenPos(after);
                }
            ImGui::Dummy({0, 0});
            RSR_TUT_TARGET_RECT("report.missing_list", missingAt, ImVec2(origin.x + size.x, origin.y + size.y));
            ImGui::EndChild();
        }
        focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
    }
    RSR_TUT_TARGET_WINDOW("report.panel.lower");
    ImGui::EndChild();
}
