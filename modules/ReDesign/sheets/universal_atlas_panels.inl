// Atlas commands share the properties column so the canvas stays interactive.
void toggle_panel(Ui &s, Panel panel)
{
    s.panel = s.panel == panel ? Panel::None : panel;
    s.scrollPanel = true;
}
void panel_button(Ui &s, Panel panel, const char *label)
{
    ImGui::PushID(int(panel));
    ImGui::PushStyleColor(ImGuiCol_Button, s.panel == panel ? kit::tok().hover : kit::tok().bg);
    if (ImGui::Button(label))
        toggle_panel(s, panel);
    RSR_TUT_CONTROL_N("atlas.button.", panel_key(panel));
    ImGui::PopStyleColor();
    ImGui::PopID();
}
void sheet_controls(Ui &s)
{
    const auto &m = kit::met();
    char label[96];
    const float maxWidth = std::clamp(ImGui::GetContentRegionAvail().x - 230 * m.scale, 70 * m.scale, 160 * m.scale);
    ImGui::PushStyleColor(ImGuiCol_Button, kit::tok().bg);
    if (ImGui::Button("##sheet-name",
                      {std::min(maxWidth, ImGui::CalcTextSize(s.name.c_str()).x + 42 * m.scale), m.control_h}))
        toggle_panel(s, Panel::Sheets);
    RSR_TUT_CONTROL_N("atlas.button.", panel_key(Panel::Sheets));
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto *d = ImGui::GetWindowDrawList();
    kit::draw_icon(d, kit::Icon::Atlas, {a.x + 14 * m.scale, (a.y + b.y) * .5f}, 14 * m.scale, kit::tok().text);
    kit::text_fit(d, {a.x + 26 * m.scale, (a.y + b.y - ImGui::GetFontSize()) * .5f}, b.x - m.space_xs, kit::tok().text,
                  s.name.c_str());
    ImGui::SetItemTooltip("%s", s.name.c_str());
    ImGui::PopStyleColor();
    panel_button(s, Panel::Purpose, particles(s) ? "Flipbook" : "UI images");
    if (s.options.custom_width)
        std::snprintf(label, sizeof label, "%u x %u##size", s.options.custom_width, s.options.custom_height);
    else if (s.options.size)
        std::snprintf(label, sizeof label, "%u x %u##size", s.options.size, s.options.size);
    else if (s.result)
        std::snprintf(label, sizeof label, "Auto %u x %u##size", s.result->width, s.result->height);
    else
        std::snprintf(label, sizeof label, "Auto size##size");
    panel_button(s, Panel::Size, label);
}

void inline_panel(Ui &s)
{
    const auto &m = kit::met();
    const bool b = busy();
    const bool focus = s.openRename || s.openGroup;
    if (focus || s.openClear || s.scrollPanel)
    {
        ImGui::SetScrollY(0);
        s.scrollPanel = false;
    }
    if (s.openRename)
    {
        s.openRename = false;
        if (s.selected >= 0)
        {
            if (!s.pickedCount)
                s.picked[s.selected] = 1, s.pickedCount = 1;
            std::string base = s.pickedCount > 1 ? auto_key(s.names[s.selected]) : s.names[s.selected];
            if (base.empty())
                base = s.names[s.selected];
            std::snprintf(s.renameBuf, sizeof s.renameBuf, "%s", base.c_str());
            s.renameStart = 0;
            s.panel = Panel::Rename;
        }
    }
    if (s.openGroup)
    {
        s.openGroup = false;
        if (s.selected >= 0)
        {
            if (!s.pickedCount)
                s.picked[s.selected] = 1, s.pickedCount = 1;
            const std::string key = auto_key(s.names[s.selected]);
            std::snprintf(s.groupBuf, sizeof s.groupBuf, "%s", key.empty() ? "group" : key.c_str());
            s.panel = Panel::Group;
        }
    }
    if (s.openClear)
    {
        s.openClear = false;
        s.panel = Panel::Clear;
    }
    if (s.selected < 0 && (s.panel == Panel::Rename || s.panel == Panel::Group))
        s.panel = Panel::None;
    if (s.panel == Panel::None)
        return;
    if (kit::icon_button("close-panel", kit::Icon::Close, "Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        s.panel = Panel::None;
        return;
    }
    ImGui::SameLine();
    static const char *const titles[] = {"",           "Images",    "Pack",   "View",  "Sheets", "Purpose",
                                         "Sheet size", "Atlas log", "Rename", "Group", "Confirm"};
    ImGui::TextUnformatted(titles[int(s.panel)]);
    ImGui::PushID("atlas-commands");
    ImGui::PushTextWrapPos(0);
    if (s.panel == Panel::Rename)
    {
        const bool batch = s.pickedCount > 1;
        kit::section_title(batch ? "RENAME FRAMES" : "RENAME FRAME");
        if (focus)
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        const bool enter =
            ImGui::InputText("##rename", s.renameBuf, sizeof s.renameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
        if (tutorial_sheet(s))
            (void)RSR_TUT_TEXT("atlas.rename.name", s.renameBuf, sizeof s.renameBuf);
        if (batch)
        {
            ImGui::SetNextItemWidth(120 * m.scale);
            ImGui::InputInt("Start at", &s.renameStart);
            s.renameStart = std::max(0, s.renameStart);
            ImGui::TextDisabled("%s_%02d to %s_%02d", s.renameBuf, s.renameStart, s.renameBuf,
                                s.renameStart + s.pickedCount - 1);
        }
        if ((enter || tutorial_confirms(s, Panel::Rename) || kit::primary_button("Rename", kit::Icon::Edit)) &&
            s.renameBuf[0])
        {
            if (batch)
            {
                int k = s.renameStart;
                char buf[160];
                for (int i = 0; i < int(s.sources.size()); ++i)
                    if (s.picked[i])
                    {
                        std::snprintf(buf, sizeof buf, "%s_%02d", s.renameBuf, k++);
                        s.names[i] = buf;
                    }
            }
            else
                s.names[s.selected] = s.renameBuf;
            s.cache.clear();
            mark(s);
            s.layoutDirty = true;
            s.panel = Panel::None;
            RSR_TUT_EVENT("atlas.renamed");
        }
    }
    if (s.panel == Panel::Group)
    {
        kit::section_title("GROUP INTO FOLDER");
        if (focus)
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        const bool enter =
            ImGui::InputText("##group", s.groupBuf, sizeof s.groupBuf, ImGuiInputTextFlags_EnterReturnsTrue);
        if (tutorial_sheet(s))
            (void)RSR_TUT_TEXT("atlas.group.name", s.groupBuf, sizeof s.groupBuf);
        if ((enter || tutorial_confirms(s, Panel::Group) || kit::primary_button("Group", kit::Icon::Folder)) &&
            s.groupBuf[0])
        {
            for (int i = 0; i < int(s.sources.size()); ++i)
                if (s.picked[i] || i == s.selected)
                    s.meta[i].folder = s.groupBuf;
            s.layoutDirty = true;
            s.panel = Panel::None;
            RSR_TUT_EVENT("atlas.folder_changed");
        }
    }
    if (s.panel == Panel::Clear)
    {
        const bool del = s.sheets.size() > 1;
        ImGui::Text(del ? "Delete sheet %s and its %d frames?" : "Remove all frames from %s (%d)?", s.name.c_str(),
                    int(s.sources.size()));
        ImGui::TextDisabled("Source images on disk are not touched.");
        if (!b && kit::primary_button(del ? "Delete sheet" : "Clear", kit::Icon::Trash))
        {
            if (del)
                delete_sheet(s);
            else
                clear_all(s);
            s.panel = Panel::None;
        }
        ImGui::SameLine();
        if (kit::secondary_button("Cancel"))
            s.panel = Panel::None;
    }
    if (s.panel == Panel::Images)
    {
        if (ImGui::MenuItem("Add images...", nullptr, false, !b))
            add_images_dialog();
        if (ImGui::MenuItem("Add folder...", nullptr, false, !b))
            add_folder_dialog();
        if (ImGui::MenuItem("Rename selected", "F2", false, s.selected >= 0))
            s.openRename = true;
        RSR_TUT_CONTROL("atlas.images.rename");
        if (ImGui::MenuItem("Group selected", nullptr, false, s.selected >= 0))
            s.openGroup = true;
        RSR_TUT_CONTROL("atlas.images.group");
        if (ImGui::MenuItem("Remove selected", "Del", false, !b && s.selected >= 0))
            remove_picked(s);
        RSR_TUT_TARGET("atlas.images.remove");
        if (ImGui::MenuItem("Sort by name", nullptr, false, !b && s.sources.size() > 1))
            sort_by_name(s);
        if (ImGui::MenuItem("Clear...", nullptr, false, !b && !s.sources.empty()))
            s.openClear = true;
    }
    if (s.panel == Panel::Pack)
    {
        if (ImGui::MenuItem("Build preview", nullptr, false, !b && !s.sources.empty()))
            build();
        if (ImGui::MenuItem("UI images", nullptr, !particles(s), !b))
        {
            s.options.mode = AtlasMode::ui;
            mark(s);
        }
        if (ImGui::MenuItem("Particle flipbook", nullptr, particles(s), !b))
        {
            s.options.mode = AtlasMode::particles;
            mark(s);
        }
        if (ImGui::MenuItem("sRGB texture", nullptr, s.options.srgb, !b))
        {
            s.options.srgb = !s.options.srgb;
            mark(s);
        }
        if (particles(s) && ImGui::MenuItem("Loop sequence", nullptr, s.options.loop))
            set_loop(s, !s.options.loop);
        if (ImGui::MenuItem("Sheet settings..."))
        {
            s.panel = Panel::None;
            s.propTab = 1;
        }
        RSR_TUT_CONTROL("atlas.pack.settings");
    }
    if (s.panel == Panel::View)
    {
        ImGui::MenuItem("Checkerboard", nullptr, &s.checker);
        ImGui::MenuItem("Image bounds", nullptr, &s.outlines);
        ImGui::MenuItem("Padding and extrude overlay", nullptr, &s.padOverlay);
        if (ImGui::MenuItem("Flipbook", nullptr, s.previewMode == 0))
            s.previewMode = 0;
        if (ImGui::MenuItem("Texture inspector", nullptr, s.previewMode == 1))
            s.previewMode = 1;
        if (ImGui::MenuItem("Zoom to fit"))
        {
            s.zoom = 1;
            s.pan = {0, 0};
        }
    }
    if (s.panel == Panel::Sheets)
    {
        for (int k = 0; k < int(s.sheets.size()); ++k)
        {
            ImGui::PushID(k);
            if (ImGui::MenuItem(sheet_name(s, k).c_str(), nullptr, k == s.sheet, !b))
                switch_sheet(s, k);
            ImGui::PopID();
        }
        if (ImGui::MenuItem("New sheet", nullptr, false, !b))
            new_sheet(s);
        if (ImGui::MenuItem(s.sheets.size() > 1 ? "Delete sheet..." : "Clear sheet...", nullptr, false, !b))
            s.openClear = true;
    }
    if (s.panel == Panel::Purpose)
    {
        if (ImGui::MenuItem("UI images / icons", nullptr, !particles(s), !b))
        {
            s.options.mode = AtlasMode::ui;
            mark(s);
        }
        if (ImGui::MenuItem("Particle flipbook", nullptr, particles(s), !b))
        {
            s.options.mode = AtlasMode::particles;
            mark(s);
        }
        RSR_TUT_CONTROL("atlas.purpose.flipbook");
    }
    if (s.panel == Panel::Size)
    {
        for (unsigned v : sheetSizes)
        {
            char item[24];
            if (v)
                std::snprintf(item, sizeof item, "%u x %u", v, v);
            else
                std::snprintf(item, sizeof item, "Automatic");
            if (ImGui::MenuItem(item, nullptr, !s.options.custom_width && s.options.size == v, !b))
            {
                choose_size(s, v, false);
                s.panel = Panel::None;
            }
            RSR_TUT_CONTROL_N("atlas.size.", item);
        }
        if (ImGui::MenuItem("Custom and maximum...", nullptr, false, !b))
        {
            s.panel = Panel::None;
            s.propTab = 1;
        }
    }
    if (s.panel == Panel::Log)
    {
        if (s.worker.valid() && s.progress)
        {
            std::scoped_lock lock(s.progress->mutex);
            ImGui::Text("%s", s.progress->label.c_str());
        }
        if (!s.error.empty())
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kit::tok().err), "%s", s.error.c_str());
        ImGui::TextUnformatted(s.status.empty() ? "Add images to begin" : s.status.c_str());

        if (!s.lastExport.empty())
            ImGui::TextDisabled("Last export: %s", s.lastExport.c_str());
        if (!s.error.empty() && [&] {
                const bool hit = ImGui::MenuItem("Dismiss error");
                RSR_TUT_CONTROL("atlas.log.dismiss");
                return hit;
            }())
            s.error.clear();
    }
    ImGui::PopTextWrapPos();
    ImGui::PopID();
    ImGui::Separator();
    RSR_TUT_TARGET_RECT(
        "atlas.panel", (ImVec2{ImGui::GetWindowPos().x, ImGui::GetWindowPos().y - ImGui::GetScrollY()}),
        (ImVec2{ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y}));
}
