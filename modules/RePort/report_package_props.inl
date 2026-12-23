// Inside porting_ui: asset sheet with settings and output, package sources, history.
    int sourceCount = 0, targetCount = 0;
    {
        auto refresh = [&](const char *key, std::string &cached, std::vector<std::string> &list) {
            auto &text = pref(key, "[]");
            if (text == cached)
                return;
            cached = text;
            list.clear();
            J parsed;
            parsed.Parse(text.c_str());
            if (parsed.IsArray())
                for (auto &item : parsed.GetArray())
                    if (item.IsString())
                        list.push_back(item.GetString());
        };
        refresh("source-packages", view.sourcePackagesText, view.sourcePackages);
        refresh("target-packages", view.targetPackagesText, view.targetPackages);
        sourceCount = int(view.sourcePackages.size());
        targetCount = int(view.targetPackages.size());
    }
    auto factRow = [&](const char *label, const char *text, bool mono = false) {
        if (!text || !*text)
            return;
        ui::prop_label(label);
        if (mono)
            ui::push_font_mono();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        if (mono)
            ui::pop_font();
    };
    const ImVec2 propsAt = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, stage::kSheet);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * m.scale, 10 * m.scale});
    ImGui::BeginChild("report-props", {propsW, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        // The asset page holds tabs 0 to 2 (asset, port settings, output); sources and history are 3 and 4.
        static const char *const pages[] = {"Asset", "Sources", "History"};
        const float tabH = 38 * m.scale, w = (propsW - 32 * m.scale) / 3;
        const auto body = plate::type(plate::Face::Body, 18);
        const int chosen = view.tab <= 2 ? 0 : view.tab - 2;
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 a{propsAt.x + 16 * m.scale + w * float(i), propsAt.y + 8 * m.scale}, b{a.x + w, a.y + tabH};
            ImGui::PushID(i);
            if (plate::area("page", a, b))
                view.tab = i ? i + 2 : 0, view.shownTab = i ? view.shownTab : -1;
            switch (i)
            {
            case 0:
                RSR_TUT_CONTROL("kit.proptab.report-props.Asset");
                break;
            case 1:
                RSR_TUT_CONTROL("kit.proptab.report-props.Sources");
                break;
            default:
                RSR_TUT_CONTROL("kit.proptab.report-props.History");
                break;
            }
            const bool hover = ImGui::IsItemHovered(), nav = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
            if (chosen == i || hover)
                plate::fill(a, b, chosen == i ? stage::kLine : stage::kRaised, 4 * m.scale);
            plate::fill({a.x, b.y - (chosen == i ? 3 : 1) * m.scale}, b, chosen == i ? stage::kTeal : stage::kLine);
            if (nav)
                ImGui::GetWindowDrawList()->AddRect(a, b, stage::kTealBright, 4 * m.scale);
            const std::string label = i == 1 && sourceCount + targetCount
                                          ? std::string(pages[i]) + " " + std::to_string(sourceCount + targetCount)
                                          : pages[i];
            plate::text(body, {a.x + (w - plate::width(body, label)) * .5f, a.y}, tabH,
                        chosen == i ? plate::kWhite : stage::kDim, label);
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos({propsAt.x + 16 * m.scale, propsAt.y + 8 * m.scale + tabH + 10 * m.scale});
    }
    ImGui::PushID(view.tab <= 2 ? 0 : view.tab);
    ImGui::BeginChild("props-body", {0, 0}, 0);
    // Heading of a part of the asset page; a chosen part scrolls into view once.
    const int scrollTab = view.shownTab == view.tab ? -1 : view.tab;
    view.shownTab = view.tab;
    if (scrollTab == 0)
        ImGui::SetScrollY(0);
    const auto part = [&](const char *title, int tab) {
        ImGui::Dummy({0, 2 * m.scale});
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (plate::area(title, p, {p.x + ImGui::GetContentRegionAvail().x, p.y + 30 * m.scale}))
            view.tab = tab, view.shownTab = -1;
        if (scrollTab == tab)
            ImGui::SetScrollHereY(0);
        if (tab == 1)
            RSR_TUT_CONTROL("kit.proptab.report-props.Port settings");
        else
            RSR_TUT_CONTROL("kit.proptab.report-props.Output");
        ImGui::SetCursorScreenPos(p);
        stage::heading(title);
    };
    if (view.tab <= 2)
    {
        if (!focus)
        {
            if (!view.items.empty())
                ImGui::TextWrapped("Select an asset");
        }
        else
        {
            [[maybe_unused]] const ImVec2 factsAt = ImGui::GetCursorScreenPos();
            stage::Sheet sheet;
            sheet.name = focus->title;
            sheet.tip = focus->path;
            sheet.status = focus->subtitle.empty() ? focus->ext : focus->subtitle;
            sheet.status += focus->converted           ? ", converted"
                            : !focus->missing.empty()  ? ", blocked"
                            : focus->attention()       ? ", " + lower(focus->statusLabel)
                                                       : ", ready";
            sheet.blocked = false;
            sheet.removable = !active;
            sheet.remove_tip = "Remove from queue";
            if (view.facts)
                sheet.cells = {{stage::grouped(view.facts->bones), "Bones"},
                               {stage::grouped(view.facts->materials), "Materials"},
                               {stage::grouped(view.facts->skins), "Skins"},
                               {stage::grouped(view.facts->bodygroups), "Bodygroups"}};
            for (const auto &path : focus->missing)
                sheet.rows.push_back({"", port_short_name(path), active ? "" : "Locate...", path, true});
            const auto fact = [&](const char *label, const std::string &value) {
                if (!value.empty())
                    sheet.rows.push_back({label, value, "", value, false});
            };
            fact("Source", view.facts && !view.facts->format.empty() ? view.facts->format : focus->source);
            fact("Target", focus->target);
            fact("Conversion", focus->action);
            fact("Size", focus->fileSize);
            fact("From", path_text(path_utf8(focus->path).parent_path()));
            const int used = stage::sheet("asset", sheet);
            RSR_TUT_TARGET_RECT("report.asset.facts", factsAt, ImVec2(factsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
            if (!focus->note.empty() && (focus->attention() || view.dependencyBlocked))
                ui::hint_box(focus->note.c_str(), focus->unsupported ? ui::Tone::Err : ui::Tone::Warn,
                             focus->unsupported ? ui::Icon::Error : ui::Icon::Warning);
            else if (!focus->note.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
                ImGui::TextWrapped("%s", focus->note.c_str());
                ImGui::PopStyleColor();
            }
            if (!focus->missing.empty())
            {
                ImGui::BeginDisabled(active);
                if (ui::link_button("Locate folder", ui::Icon::Folder))
                    runCommand(PortLocateFolder);
                ImGui::EndDisabled();
            }
            if (view.dependencyBlocked)
            {
                ImGui::Dummy({0, m.space_s});
                stage::heading("Dependency errors of the last run", std::to_string(view.dependencies.Size()));
                ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
                ImGui::PushTextWrapPos(0);
                for (auto &event : view.dependencies.GetArray())
                    if (event.IsObject() && event.HasMember("searched"))
                    {
                        const auto searched = json(event["searched"]);
                        ImGui::Text("Searched %s", searched.c_str());
                    }
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                ImGui::BeginDisabled(active);
                if (ui::link_button("Remove assets with missing dependencies", ui::Icon::Trash))
                    runCommand(PortRemoveMissing);
                ImGui::EndDisabled();
            }
            if (used == stage::kSheetRemove && !active)
            {
                for (auto &item : view.items)
                    setSelected(item, &item == focus);
                runCommand(PortRemoveSelected);
            }
            else if (used >= 0 && !active)
                runCommand(PortLocateFiles);
            focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
        }
        part("Port settings", 1);
        ImGui::BeginDisabled(active);
        bool changed = false;
        ui::prop_label("Source");
        ImGui::TextWrapped("From input assets");
        tip("The porting inspector detects each asset format and version independently.");
        ui::prop_label("Target");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##target", "Apex Season 3 RPAK v8"))
        {
            if (ImGui::Selectable("Apex Legends (R5) Season 3 (RPAK v8)", target == "apex-s3"))
            {
                target = "apex-s3";
                changed = true;
            }
            ImGui::EndCombo();
        }
        RSR_TUT_TARGET("report.settings.target");
        ui::prop_label("Materials");
        {
            static const char *const labels[] = {"Compatible", "Strict"};
            int value = policy == "strict" ? 1 : 0;
            if (ui::segmented("policy", &value, labels, 2))
            {
                policy = value ? "strict" : "compatible";
                changed = true;
            }
        }
        tip("Compatible translates recognized material behaviour using the source and target packages and reports "
            "approximations. Strict rejects behaviour that cannot be preserved exactly.");
        ui::prop_label("Physics");
        {
            static const char *const labels[] = {"Omit", "Preserve"};
            int value = physics == "preserve" ? 1 : 0;
            if (ui::segmented("physics", &value, labels, 2))
            {
                physics = value ? "preserve" : "omit";
                changed = true;
            }
            RSR_TUT_TARGET("report.settings.physics");
        }
        tip("TF|2 (R2) model physics. Omit creates a visual-only port. Preserve requires verified compatible "
            "collision; unsupported payloads are rejected.");
        ui::prop_label("Deduplicate");
        changed |= checkbox("##dedupe", "deduplicate", true);
        RSR_TUT_TARGET("report.settings.deduplicate");
        tip("Plan shared dependency exports and eligible duplicate conversions. Model, rig, animation and material "
            "identities remain distinct.");
        ImGui::Dummy({0, m.space_xs});
        [[maybe_unused]] const ImVec2 moreAt = ImGui::GetCursorScreenPos();
        if (std::exchange(g_portTutorialMore, false))
            ImGui::GetStateStorage()->SetBool(ImGui::GetID("report-more"), true);
        RSR_TUT_STATE("report.more_open", ImGui::GetStateStorage()->GetBool(ImGui::GetID("report-more")));
        if (ui::more_options("report-more", 3))
        {
            ui::prop_label("Source camos");
            changed |= checkbox("##camos", "convert-camos", true);
            tip("Convert camo-enabled model materials automatically, preserving source patterns and skin families. "
                "Automatically locates and extracts the ordered camo registry and DDS textures from the selected "
                "source package context.");
            ui::prop_label("Camo registry");
            ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
            // Reinspect once the path is committed, not on every keystroke (each rescan starts an inspection run).
            ImGui::InputTextWithHint("##source-camo-palette", "Find automatically", &pref("camo-palette"));
            changed |= ImGui::IsItemDeactivatedAfterEdit();
            tip("Optional registry override (DTBL/TXLS JSON, SET or STGS export). Leave empty for automatic "
                "source-package discovery and extraction; order is never guessed from filenames.");
            ImGui::SameLine(0, m.space_s);
            if (rsr::browse_icon(false))
            {
                const auto path = pick();
                if (!path.empty())
                {
                    pref("camo-palette") = path;
                    changed = true;
                }
            }
            ui::prop_label("Verbose logs");
            checkbox("##verbose", "verbose", false);
        }
        RSR_TUT_TARGET_RECT("report.settings.more", moreAt, ImVec2(moreAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        if (changed)
            rescan();
        ImGui::EndDisabled();
        part("Output", 2);
        ImGui::BeginDisabled(active);
        ui::prop_label("Package");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##package-name", &name);
        RSR_TUT_STRING("report.output.name", &name);
        ui::prop_label("Folder");
        ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
        ImGui::InputTextWithHint("##output", "Choose an output folder", &output);
        RSR_TUT_TARGET("report.output.folder");
        ImGui::SameLine(0, m.space_s);
        if (rsr::browse_icon(true))
        {
            auto path = pick(true);
            if (!path.empty())
                output = path;
        }
        ui::prop_label("Pack RPAK");
        checkbox("##pack", "pack", false);
        RSR_TUT_TARGET("report.output.pack");
        tip("Pack converted assets into an RPAK with RePackage.");
        ImGui::EndDisabled();
        ui::prop_label("RePackage");
        {
            const bool here = !packer.empty() && fs::is_regular_file(path_utf8(packer));
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(here ? stage::kGood : t.warn), here ? "Found" : "Not found");
            if (here && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", packer.c_str());
        }
        if (!packReady)
        {
            ui::hint_box("RePackage not found: set its path below", ui::Tone::Warn);
            if (ui::link_button("Open Preferences", ui::Icon::Gear))
                universal_settings();
        }
        ImGui::Dummy({0, m.space_xs});
        [[maybe_unused]] const ImVec2 toolsAt = ImGui::GetCursorScreenPos();
        if (ui::more_options("report-tools", 2, "Tool paths"))
        {
            ImGui::BeginDisabled(active);
            for (auto key : {"repackage"})
            {
                ImGui::PushID(key);
                ui::prop_label("RePackage");
                ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
                ImGui::InputText("##path", &s.deps[key]);
                ImGui::SameLine(0, m.space_s);
                if (rsr::browse_icon(false))
                {
                    auto path = pick();
                    if (!path.empty())
                        s.deps[key] = path;
                }
                ImGui::PopID();
            }
            if (ui::secondary_button("Save tool paths", ui::Icon::Check))
            {
                settings(s);
                rescan();
            }
            ImGui::EndDisabled();
        }
        RSR_TUT_TARGET_RECT("report.output.tools", toolsAt, ImVec2(toolsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        [[maybe_unused]] const ImVec2 deliveryAt = ImGui::GetCursorScreenPos();
        if (std::exchange(g_portTutorialDelivery, false))
            ImGui::SetNextItemOpen(true);
#include "universal_tf2_s3_delivery.inl"
        RSR_TUT_TARGET_RECT("report.delivery", deliveryAt, ImVec2(deliveryAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        if (focus)
        {
            if (focus->textureThumb || !focus->texture.empty())
            {
                ImGui::Dummy({0, m.space_s});
                stage::heading("Texture");
                ui::ThumbCard c;
                c.icon = ui::Icon::Texture;
                c.caption = view.inspectorName.empty() ? "Base texture" : view.inspectorName.c_str();
                if (!focus->textureThumb)
                {
                    c.tone = ui::Tone::Err;
                    c.caption = "Not found";
                }
                else
                    ui::apply_thumb(c, ui::thumbnail(focus->textureThumb, [&] {
                                        ui::ThumbSource source;
                                        source.file = path_utf8(focus->texture);
                                        return source;
                                    }));
                ui::thumb_card("##texture", c, {96 * m.scale, 96 * m.scale});
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", focus->texture.c_str());
            }
            if (!focus->related.empty() || !focus->missing.empty())
            {
                ImGui::Dummy({0, m.space_s});
                stage::heading("Uses", std::to_string(focus->related.size() + focus->missing.size()));
                const float card = 76 * m.scale;
                float x = 0;
                const float width = ImGui::GetContentRegionAvail().x;
                int shown = 0;
                auto place = [&]() {
                    if (shown++ && x + card <= width)
                        ImGui::SameLine(0, m.space_s);
                    else if (shown > 1)
                        x = 0;
                    x += card + m.space_s;
                };
                for (int j : focus->related)
                {
                    auto &other = view.items[j];
                    ui::ThumbCard c;
                    c.icon = other.icon;
                    c.caption = other.title.c_str();
                    ui::apply_thumb(c, port_thumb(other));
                    ImGui::PushID(j);
                    place();
                    if (ui::thumb_card("##use", c, {card, card}))
                        focusOn(j);
                    ImGui::PopID();
                }
                for (int k = 0; k < int(focus->missing.size()); ++k)
                {
                    ui::ThumbCard c;
                    c.icon = ui::Icon::Warning;
                    c.icon_color = t.err;
                    c.tone = ui::Tone::Err;
                    c.caption = "Missing";
                    ImGui::PushID("missing");
                    ImGui::PushID(k);
                    place();
                    if (ui::thumb_card("##lost", c, {card, card}) && !active)
                        runCommand(PortLocateFiles);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s\nClick to locate", focus->missing[k].c_str());
                    ImGui::PopID();
                    ImGui::PopID();
                }
            }
            {
                /* Port plan: where this asset goes and with which settings. */
                ImGui::Dummy({0, m.space_s});
                [[maybe_unused]] const ImVec2 portPlanAt = ImGui::GetCursorScreenPos();
                stage::heading("Port plan");
                factRow("Package", name.c_str());
                factRow("Folder", output.empty() ? "Not set" : output.c_str(), true);
                factRow("Materials", policy == "strict" ? "Strict" : "Compatible");
                factRow("Physics", physics == "preserve" ? "Preserve" : "Omit");
                factRow("Pack RPAK", pref("pack", "false") == "true" ? "Yes" : "No");
                RSR_TUT_TARGET_RECT("report.asset.plan", portPlanAt, ImVec2(portPlanAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
            }
        }
    }
    else if (view.tab == 3)
    {
        ImGui::BeginDisabled(active);
        for (auto kind : {"source", "target"})
        {
            const bool source = std::string_view(kind) == "source";
            ImGui::PushID(kind);
            if (!source)
                ImGui::Dummy({0, m.space_s});
            auto &list = source ? view.sourcePackages : view.targetPackages;
            [[maybe_unused]] const ImVec2 kindAt = ImGui::GetCursorScreenPos();
            stage::heading(source ? "Source packages" : "Target Season 3 packages", std::to_string(list.size()));
            if (ui::secondary_button(source ? "Add RPAKs or VPKs..." : "Add RPAKs...", ui::Icon::Plus))
                addPackages(kind, porting_pick_files());
            auto &selected = pref((std::string(kind) + "-selected").c_str());
            if (list.empty())
            {
                ImGui::TextWrapped("%s", source
                                             ? "None yet. Original RPAKs or VPKs supply source materials and textures."
                                             : "None yet. S3 RPAKs supply compatible material templates.");
            }
            for (size_t i = 0; i < list.size(); ++i)
            {
                ImGui::PushID(int(i));
                const auto file = path_text(path_utf8(list[i]).filename());
                if (ImGui::Selectable(file.c_str(), selected == list[i]))
                    selected = list[i];
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", list[i].c_str());
                ImGui::PopID();
            }
            if (!list.empty() && !selected.empty() && ui::link_button("Remove selected", ui::Icon::Trash))
                removePackage(kind);
            if (source)
                RSR_TUT_TARGET_RECT("report.sources.source", kindAt, ImVec2(kindAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
            if (!source)
                RSR_TUT_TARGET_RECT("report.sources.target", kindAt, ImVec2(kindAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
            ImGui::PopID();
        }
        ImGui::Dummy({0, m.space_s});
        stage::heading("ReSearch");
        if (ui::secondary_button("Inspect ReSearch request...", ui::Icon::Download))
            runCommand(PortReSearch);
        ImGui::EndDisabled();
    }
    else
    {
        [[maybe_unused]] const ImVec2 historyAt = ImGui::GetCursorScreenPos();
        const auto line = [&](const std::string &name, const std::string &right, stage::RowState state) {
            const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + ImGui::GetContentRegionAvail().x, a.y + 36 * m.scale};
            plate::fill(a, b, stage::kRaised);
            plate::fill(a, {a.x + 5 * m.scale, b.y},
                        state == stage::RowState::Done      ? stage::kTeal
                        : state == stage::RowState::Working ? stage::kOrange
                        : state == stage::RowState::Blocked ? stage::kRed
                                                            : stage::kLine);
            const ImVec2 mark{a.x + 24 * m.scale, (a.y + b.y) * .5f};
            if (state == stage::RowState::Done)
                stage::tick(mark, stage::kTealBright);
            else if (state == stage::RowState::Working)
                stage::arrow(mark, stage::kOrange, 6);
            const auto body = plate::type(plate::Face::Body, 16);
            const float rightX = b.x - 12 * m.scale - plate::width(body, right);
            plate::text_within(plate::type(plate::Face::Body, 18), {a.x + 44 * m.scale, a.y}, b.y - a.y, rightX - 8 * m.scale,
                               stage::kText, name);
            plate::text(body, {rightX, a.y}, b.y - a.y, stage::kDim, right);
            ImGui::Dummy({b.x - a.x, b.y - a.y});
        };
        if (view.run.started)
        {
            const double now = port_clock();
            stage::heading("This run", port_duration((view.run.ended != 0 ? view.run.ended : now) - view.run.begun));
            for (std::size_t i = 0; i < view.run.steps.size(); ++i)
            {
                const auto &step = view.run.steps[i];
                const bool last = i + 1 == view.run.steps.size(), stopped = last && !porting && view.run.progress < 1;
                std::string right = port_duration((step.ended != 0 ? step.ended : now) - step.begun);
                if (step.count)
                    right = stage::grouped(step.count) + (step.count == 1 ? " item, " : " items, ") + right;
                line(port_step_label(step.name), right,
                     stopped            ? stage::RowState::Blocked
                     : last && porting ? stage::RowState::Working
                                        : stage::RowState::Done);
            }
            if (view.run.steps.empty())
                line("Starting", "", stage::RowState::Working);
            ImGui::Dummy({0, m.space_s});
        }
        else if (active)
            line(view.inspecting ? "Inspecting" : "Another job is running", "", stage::RowState::Working);
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", view.summary.c_str());
        ImGui::PopStyleColor();
        ImGui::Dummy({0, m.space_s});
        {
            std::scoped_lock lock(s.mutex);
            // Every porting run, newest first; the clipper draws only the visible rows.
            std::vector<std::string_view> runs;
            for (auto it = s.history.rbegin(); it != s.history.rend(); ++it)
            {
                const std::string_view entry(*it);
                if (entry.starts_with("porting") && entry.find(':') != std::string_view::npos)
                    runs.push_back(entry);
            }
            stage::heading("Earlier runs", std::to_string(runs.size()));
            ImGuiListClipper clip;
            clip.Begin(int(runs.size()));
            while (clip.Step())
                for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
                {
                    const auto entry = runs[n];
                    const auto colon = entry.find(':');
                    const bool ok = entry.find("completed", colon) != std::string_view::npos;
                    const auto from = entry.find_first_not_of(' ', colon + 1);
                    line(ok ? "Completed" : "Failed",
                         ok || from == std::string_view::npos ? std::string() : std::string(entry.substr(from)),
                         ok ? stage::RowState::Done : stage::RowState::Blocked);
                }
            if (runs.empty())
                ImGui::TextDisabled("No runs yet.");
        }
        RSR_TUT_TARGET_RECT("report.history", historyAt, ImVec2(historyAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        ImGui::Dummy({0, m.space_s});
        std::error_code ec;
        const bool folder = !output.empty() && fs::is_directory(path_utf8(output), ec);
        if (ui::secondary_button("Open output folder", ui::Icon::Folder, {0, 0}, folder))
            ShellExecuteW(nullptr, L"open", path_utf8(output).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (ImGui::GetContentRegionAvail().x > 380 * m.scale)
            ImGui::SameLine(0, m.space_s);
        if (ui::secondary_button("Save log...", ui::Icon::Download))
            runCommand(PortSaveLog);
        if (ui::link_button(view.logDock ? "Hide log" : "Show log", ui::Icon::Log))
            runCommand(PortToggleLog);
        RSR_TUT_CONTROL("report.history.toggle_log");
        ImGui::SameLine(0, m.space_l);
        if (ui::link_button("Clear log", ui::Icon::Close))
            runCommand(PortClearLog);
        ImGui::BeginDisabled(active);
        ui::prop_label("Verbose");
        checkbox("##verbose-history", "verbose", false);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    ImGui::PopID();
    RSR_TUT_TARGET_WINDOW("report.panel.props");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
