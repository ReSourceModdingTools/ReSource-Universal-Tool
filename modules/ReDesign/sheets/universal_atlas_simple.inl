/* The Sheets tab as it opens: the images of the sheet at the left, the sheet or the playing flipbook in the middle, the
   settings most sheets need at the right. "More settings" opens the full workspace (Ui::details), which holds every
   other command. Both work on the same sheet. */
/* The folder of the last saved sheet, kept between sessions. */
fs::path last_sheet_file()
{
    return rsr::workspace_root() / "redesign-last-sheet.txt";
}
std::string last_sheet_folder(const Ui &s)
{
    if (!s.lastExport.empty())
        return s.lastExport;
    std::string text;
    try_read(last_sheet_file(), text);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.pop_back();
    return text;
}
void remember_sheet(const std::string &folder)
{
    try
    {
        write(last_sheet_file(), folder + "\n");
    }
    catch (const std::exception &e)
    {
        kit::notify(kit::NotifyKind::Warn, "The last sheet is not remembered", e.what());
    }
}
/* Reads a saved sheet back into a sheet that can be edited: the names, order and options are in <name>.atlas.json, the
   duration and loop of a flipbook in its TXAN. Images that are gone are left out and named. */
void open_sheet(Ui &s, const fs::path &file)
{
    J d;
    d.Parse(read(file).c_str());
    if (d.HasParseError() || !d.IsObject() || str(d, "schema") != "resource-atlas-v1" || !d.HasMember("images") ||
        !d["images"].IsArray())
        throw Error("This is not a saved sheet. Choose the .atlas.json file in the folder of the sheet.");
    AtlasOptions options;
    const auto number = [&](const char *key, unsigned &out) {
        if (d.HasMember(key) && d[key].IsUint())
            out = d[key].GetUint();
    };
    options.mode = str(d, "mode") == "particles" ? AtlasMode::particles : AtlasMode::ui;
    number("padding", options.padding);
    number("extrusion", options.extrusion);
    number("reservedExistingUiEntries", options.existing_ui_entries);
    if (d.HasMember("srgb") && d["srgb"].IsBool())
        options.srgb = d["srgb"].GetBool();
    if (d.HasMember("requiresAtlasLimitPlugin") && d["requiresAtlasLimitPlugin"].IsBool())
        options.expanded_ui_registry = d["requiresAtlasLimitPlugin"].GetBool();
    const std::string name = str(d, "name");
    if (options.mode == AtlasMode::particles)
    {
        std::string txan;
        if (try_read(file.parent_path() / "texture_anim" / path_utf8(name + ".txan"), txan) && txan.size() >= 28)
        {
            std::uint16_t loop = 0;
            std::memcpy(&options.duration, txan.data() + 20, sizeof options.duration);
            std::memcpy(&loop, txan.data() + 24, sizeof loop);
            options.loop = loop != 0;
            if (!std::isfinite(options.duration) || options.duration <= 0)
                throw Error("The length stored in " + name + ".txan is damaged");
        }
    }
    // An image file with several planes makes several images of the sheet, one after another.
    std::map<unsigned, std::pair<std::string, std::string>> ordered;
    for (const auto &image : d["images"].GetArray())
        if (image.IsObject() && image.HasMember("index") && image["index"].IsUint())
            ordered[image["index"].GetUint()] = {str(image, "source"), str(image, "name")};
    std::vector<fs::path> sources;
    std::vector<std::string> names, missing;
    std::map<std::string, std::size_t> known;
    for (const auto &[index, image] : ordered)
    {
        const auto path = path_utf8(image.first).lexically_normal();
        if (auto it = known.find(image.first); it != known.end())
        {
            if (it->second < names.size())
                names[it->second] = path_text(path.stem());
            continue;
        }
        std::error_code ec;
        if (!fs::is_regular_file(path, ec))
        {
            known.emplace(image.first, SIZE_MAX);
            missing.push_back(image.second);
            continue;
        }
        known.emplace(image.first, sources.size());
        sources.push_back(path);
        names.push_back(image.second);
    }
    if (sources.empty())
        throw Error("None of the images of this sheet are where they were: " + path_text(file, false));
    if (!s.sources.empty() || s.role != SheetRole::User)
        new_sheet(s);
    s.options = options;
    s.name = name;
    s.sources = std::move(sources);
    s.names = std::move(names);
    s.meta.clear();
    s.picked.clear();
    s.cache.clear();
    s.sourceStamps.clear();
    s.result.reset();
    s.error.clear();
    s.lastExport = path_text(file.parent_path(), false);
    s.layoutDirty = true;
    mark(s);
    sync_meta(s);
    pick_item(s, 0, false, false);
    if (!missing.empty())
    {
        std::string text;
        for (const auto &image : missing)
            text += (text.empty() ? "" : ", ") + image;
        const std::string title =
            std::to_string(missing.size()) + (missing.size() == 1 ? " image is missing" : " images are missing");
        kit::notify(kit::NotifyKind::Warn, title.c_str(), text.c_str());
    }
}
void open_sheet_or_say(Ui &s, const fs::path &file)
{
    try
    {
        open_sheet(s, file);
    }
    catch (const std::exception &e)
    {
        kit::notify(kit::NotifyKind::Err, "The sheet did not open", e.what());
    }
}
void open_last_sheet(Ui &s)
{
    const auto folder = path_utf8(last_sheet_folder(s));
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (lower(path_text(it->path().filename())).ends_with(".atlas.json"))
        {
            open_sheet_or_say(s, it->path());
            return;
        }
    kit::notify(kit::NotifyKind::Err, "The last sheet is gone", path_text(folder, false).c_str());
}
void open_sheet_dialog(Ui &s)
{
    if (const auto file = pick(); !file.empty())
        open_sheet_or_say(s, path_utf8(file));
}
/* Another file for the selected image; its name and place stay. */
void replace_selected(Ui &s)
{
    if (busy() || s.selected < 0)
        return;
    const auto chosen = pick();
    if (chosen.empty())
        return;
    const auto path = fs::absolute(path_utf8(chosen)).lexically_normal();
    if (!supported(path))
    {
        kit::notify(kit::NotifyKind::Err, "This file is not an image RUT can read", path_text(path, false).c_str());
        return;
    }
    if (std::find(s.sources.begin(), s.sources.end(), path) != s.sources.end())
    {
        kit::notify(kit::NotifyKind::Warn, "This image is already on the sheet", path_text(path, false).c_str());
        return;
    }
    s.sources[s.selected] = path;
    s.meta[s.selected].thumb = file_thumb_key(path);
    s.cache.clear();
    s.layoutDirty = true;
    mark(s);
}

/* ---------------------------------------------------------------- parts */
std::string count_text(std::size_t n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
/* What the sheet is doing, for the header and the status bar. */
std::string simple_status(Ui &s, kit::Tone &tone)
{
    const char *title;
    char detail[96];
    float fraction;
    tone = kit::Tone::Accent;
    if (job_view(s, title, detail, int(sizeof detail), fraction))
        return fraction >= 0 ? std::string(title) + " " + std::to_string(int(fraction * 100 + .5f)) + "%" : title;
    tone = kit::Tone::Err;
    if (!s.error.empty())
        return "Not built";
    tone = kit::Tone::Dim;
    if (s.sources.empty())
        return "Ready. Add images to start";
    if (!s.result || s.dirty)
        return "Changed";
    tone = kit::Tone::Ok;
    if (particles(s))
    {
        char length[32];
        std::snprintf(length, sizeof length, ", %.2f s", s.options.duration);
        return "Ready. " + count_text(s.result->rects.size(), "frame", "frames") + length;
    }
    return "Ready. " + count_text(s.result->rects.size(), "image fits", "images fit") + " on 1 sheet";
}
void simple_header(Ui &s)
{
    const auto &m = kit::met();
    const bool b = busy();
    kit::Module next = kit::Module::Atlas;
    kit::area_header_begin("atlas-simple-hdr", kit::Module::ReDesign, &next);
    if (kit::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("New sheet", nullptr, false, !b))
            new_sheet(s);
        if (ImGui::MenuItem("Open sheet...", nullptr, false, !b))
            open_sheet_dialog(s);
        if (ImGui::MenuItem("Open last sheet", nullptr, false, !b && !last_sheet_folder(s).empty()))
            open_last_sheet(s);
        if (ImGui::MenuItem("Save sheet...", nullptr, false, !b && s.result && !s.dirty))
            export_dialog();
        ImGui::Separator();
        if (ImGui::MenuItem("Add images...", nullptr, false, !b))
            add_images_dialog();
        if (ImGui::MenuItem("Add folder...", nullptr, false, !b))
            add_folder_dialog();
        if (ImGui::MenuItem("Sort by name", nullptr, false, !b && s.sources.size() > 1))
            sort_by_name(s);
        if (s.sheets.size() > 1)
        {
            ImGui::Separator();
            for (int k = 0; k < int(s.sheets.size()); ++k)
            {
                ImGui::PushID(k);
                if (ImGui::MenuItem(sheet_name(s, k).c_str(), nullptr, k == s.sheet, !b))
                    switch_sheet(s, k);
                ImGui::PopID();
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(s.sheets.size() > 1 ? "Delete sheet..." : "Clear sheet...", nullptr, false,
                            !b && (s.sheets.size() > 1 || !s.sources.empty())))
            s.openClear = true;
        if (ImGui::MenuItem("Log"))
            toggle_panel(s, Panel::Log);
        if (ImGui::MenuItem("More settings"))
            s.details = true;
        kit::header_menu_end();
    }
    ImGui::SetNextItemWidth(std::clamp(ImGui::CalcTextSize(s.name.c_str()).x + 2 * m.space_m, 120 * m.scale, 260 * m.scale));
    ImGui::InputText("##sheet-name", &s.name);
    tip("The name of the sheet");
    redesign_tabs(kit::Module::Atlas, next);
    kit::HeaderTail tail;
    tail.primary_label = "Save sheet";
    tail.primary_icon = kit::Icon::Upload;
    tail.primary_enabled = !b && s.result && !s.dirty;
    tail.primary_tooltip = "Choose a folder. The sheet goes into a new folder in it, ready to pack into RPAKs";
    if (kit::area_header_end(tail) & kit::HeaderPrimaryClicked)
        export_dialog();
    if (next != kit::Module::Atlas)
        switch_module(state(), next);
}
void simple_list(Ui &s, ImVec2 size)
{
    const auto &m = kit::met();
    const bool frames = particles(s);
    look::begin_area("atlas-simple-list", size, true);
    look::heading(frames ? "Frames" : "Images", std::to_string(s.sources.size()), true);
    if (kit::secondary_button(frames ? "Add frames" : "Add images", kit::Icon::Plus, {-1, 0}, !busy()))
        add_images_dialog();
    static std::vector<int> shown;
    shown.clear();
    if (!frames &&
        kit::search_field("##atlas-simple-search", s.filter, int(sizeof s.filter), "Search images"))
        s.rowsDirty = true;
    for (int i = 0; i < int(s.sources.size()); ++i)
        if (frames || contains_nocase(s.names[i], s.filter))
            shown.push_back(i);
    const float foot = frames && !shown.empty() ? ImGui::GetTextLineHeightWithSpacing() : 0;
    ImGui::BeginChild("rows", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - foot)});
    if (shown.empty())
        ImGui::TextUnformatted(s.sources.empty() ? "Drop images here" : "No image has this name");
    const float gap = 8 * m.scale;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    ImGuiListClipper clip;
    if (frames)
    {
        const int across = 3;
        const float card = std::floor((ImGui::GetContentRegionAvail().x - gap * (across - 1)) / across);
        clip.Begin((int(shown.size()) + across - 1) / across, card + gap);
        while (clip.Step())
            for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line)
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                for (int k = 0; k < across && line * across + k < int(shown.size()); ++k)
                    frame_card(s, shown[line * across + k], {p.x + float(k) * (card + gap), p.y}, card);
                ImGui::SetCursorScreenPos(p);
                ImGui::Dummy({1, card});
            }
    }
    else
    {
        constexpr float high = 64;
        clip.Begin(int(shown.size()), high * m.scale + gap);
        while (clip.Step())
            for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line)
            {
                const int i = shown[line];
                ImGui::PushID(i);
                const auto &io = ImGui::GetIO();
                if (look::row("row", s.names[i], {}, s.picked[i] != 0, high, [&](ImVec2 a, ImVec2 b) {
                        draw_frame_image(s, look::dl(), i, look::at(a, 4, 4), look::at(b, -4, -4));
                    }))
                    pick_item(s, i, io.KeyCtrl, io.KeyShift);
                const bool hovered = ImGui::IsItemHovered();
                if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    open_inspector(s, i);
                if (hovered && frame_dragging())
                {
                    const ImVec2 a = ImGui::GetItemRectMin();
                    look::fill({a.x, a.y - gap * .5f - m.scale}, {ImGui::GetItemRectMax().x, a.y - gap * .5f + m.scale},
                               look::kWhite);
                }
                drag_source(s, i);
                const int dragged = accept_frame();
                ImGui::PopID();
                if (dragged >= 0)
                {
                    move_to(s, dragged, i);
                    break;
                }
            }
    }
    clip.End();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (foot > 0)
        ImGui::TextUnformatted("Drag to change the order");
    ImGui::EndChild();
}
/* The transport of the flipbook on the steel strip under it. */
void simple_playback(Ui &s, ImVec2 size)
{
    const auto &m = kit::met();
    look::begin_area("atlas-simple-strip", size, true, 24);
    const unsigned n = s.result ? unsigned(s.result->rects.size()) : 0;
    const ImVec2 a = ImGui::GetWindowPos();
    const float mid = a.y + size.y * .5f, left = a.x + 24 * m.scale, right = a.x + size.x - 24 * m.scale;
    ImGui::SetCursorScreenPos({left, mid - m.button_h * .5f});
    if (kit::primary_button(s.playing ? "Pause" : "Play", s.playing ? kit::Icon::Pause : kit::Icon::Play, {}, n > 0))
    {
        s.playing = !s.playing;
        s.clock = 0;
    }
    float x = ImGui::GetItemRectMax().x + 20 * m.scale;
    const auto stencil = look::type(look::Face::Stencil, 40);
    const auto body = look::type(look::Face::Body, 18), note = look::type(look::Face::Body, 16);
    const std::string now = std::to_string(n ? s.frame + 1 : 0), most = std::to_string(n), of = "of " + most;
    look::text(stencil, {x, mid - 24 * m.scale}, 48 * m.scale, look::kWhite, now);
    // The count keeps its place while the number grows.
    x += std::max(look::width(stencil, now), look::width(stencil, most)) + 10 * m.scale;
    look::text(body, {x, mid - 12 * m.scale}, 24 * m.scale, look::kSteelDim, of);
    x += look::width(body, of) + 24 * m.scale;
    static const char *const labels[] = {"12", "24", "30"};
    static const float values[] = {12, 24, 30};
    static float speedW = 0;
    const char *const unit = "frames per second";
    const float unitW = look::width(note, unit);
    const float speedX = right - std::max(speedW, unitW);
    int chosen = -1;
    const float fps = n / std::max(.001f, s.options.duration);
    for (int k = 0; k < 3; ++k)
        if (std::abs(fps - values[k]) < .05f)
            chosen = k;
    const int was = chosen;
    ImGui::SetCursorScreenPos({speedX, mid - m.control_h * .5f - 10 * m.scale});
    if (kit::segmented("fps", &chosen, labels, 3) && chosen >= 0 && chosen != was && n)
        set_duration(s, n / values[chosen]);
    speedW = ImGui::GetItemRectMax().x - speedX;
    look::text(note, {speedX, mid + m.control_h * .5f - 8 * m.scale}, 22 * m.scale, look::kSteelDim, unit);
    const ImVec2 sl{x, mid - 20 * m.scale}, sh{speedX - 24 * m.scale, mid + 20 * m.scale};
    if (n && sh.x > sl.x)
    {
        look::area("ticks", sl, sh);
        if (ImGui::IsItemActive())
        {
            const float f = (ImGui::GetIO().MousePos.x - sl.x) / (sh.x - sl.x);
            s.frame = unsigned(std::clamp(int(f * float(n)), 0, int(n) - 1));
            s.playing = false;
            s.clock = 0;
        }
        const float cw = (sh.x - sl.x) / float(n), g = cw > 6 ? 2.f * m.scale : 0.f;
        for (unsigned k = 0; k < n; ++k)
            look::fill({sl.x + float(k) * cw, sl.y}, {sl.x + float(k + 1) * cw - g, sh.y},
                       k == s.frame  ? look::kWhite
                       : k < s.frame ? look::accent()
                                     : look::kDark);
    }
    ImGui::EndChild();
}
void simple_centre(Ui &s, ImVec2 size)
{
    const auto &m = kit::met();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    if (s.previewMode == 1 && s.selected >= 0)
    {
        sync_inspector(s);
        s.inspect.name = s.inspect.export_name = s.names[s.selected].c_str();
        ImGui::BeginChild("atlas-simple-inspect", size, 0, ImGuiWindowFlags_NoScrollbar);
        if (kit::secondary_button("Back to the sheet", kit::Icon::ChevronLeft) ||
            (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
             ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
            s.previewMode = 0;
        kit::texture_inspector("atlas-simple-inspector", s.inspect, ImGui::GetContentRegionAvail(), {});
        ImGui::EndChild();
        return;
    }
    if (s.sources.empty() && !busy())
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kit::tok().bg);
        ImGui::BeginChild("atlas-simple-empty", size, 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor();
        static const char *const buttons[] = {"Add images", "Add folder", "Open sheet"};
        const int r = kit::empty_state("atlas-simple-empty-state", kit::Icon::Atlas, "Put images on 1 sheet",
                                       "UI images for menus and icons, or the frames of a flipbook for particles. "
                                       "Your image files stay as they are.",
                                       buttons, 3, "Drop images or folders here");
        if (r == 0)
            add_images_dialog();
        else if (r == 1)
            add_folder_dialog();
        else if (r == 2)
            open_sheet_dialog(s);
        ImGui::EndChild();
        return;
    }
    if (!particles(s))
    {
        canvas_panel(s, size);
        return;
    }
    const float strip = std::round(104 * m.scale), h = std::max(1.f, size.y - strip), half = std::floor(size.x * .5f);
    canvas_panel(s, {half, h});
    ImGui::SetCursorScreenPos({o.x + half, o.y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(18, 19, 21, 255));
    ImGui::BeginChild("atlas-simple-playing", {size.x - half, h}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    if (s.result && has_tex(s) && !s.result->rects.empty())
        flipbook_picture(s, {o.x + half, o.y}, {o.x + size.x, o.y + h}, .8f);
    ImGui::EndChild();
    ImGui::GetWindowDrawList()->AddLine({o.x + half, o.y}, {o.x + half, o.y + h}, kit::tok().line);
    ImGui::SetCursorScreenPos({o.x, o.y + h});
    simple_playback(s, {size.x, strip});
}
void simple_size(Ui &s)
{
    const auto text = [&](unsigned size) {
        return size ? std::to_string(size) + " x " + std::to_string(size) : std::string("Automatic");
    };
    const std::string now = s.options.custom_width ? std::to_string(s.options.custom_width) + " x " +
                                                         std::to_string(s.options.custom_height)
                                                   : text(s.options.size);
    look::field("Size", 256);
    if (!ImGui::BeginCombo("##size", now.c_str()))
        return;
    for (unsigned value : sheetSizes)
        if (ImGui::Selectable(text(value).c_str(), !s.options.custom_width && value == s.options.size))
            choose_size(s, value, false);
    ImGui::EndCombo();
}
void simple_settings(Ui &s, ImVec2 size)
{
    const auto &m = kit::met();
    const bool b = busy();
    look::begin_area("atlas-simple-settings", size, false, 24);
    const float foot = m.button_h + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("scroll", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - foot)});
    inline_panel(s);
    ImGui::BeginDisabled(b);
    look::heading("Texture profile");
    int mode = particles(s) ? 1 : 0;
    static const char *const purposes[] = {"UI images", "Flipbook"};
    if (kit::segmented("purpose", &mode, purposes, 2, nullptr, nullptr, ImGui::GetContentRegionAvail().x))
    {
        s.options.mode = mode ? AtlasMode::particles : AtlasMode::ui;
        mark(s);
    }
    ImGui::Dummy({0, m.space_xs});
    if (s.selected >= 0)
    {
        const bool several = s.pickedCount > 1;
        look::ticket(particles(s) ? "Selected frame" : "Selected image",
                     std::to_string(s.selected + 1) + " of " + std::to_string(s.sources.size()),
                     several ? count_text(std::size_t(s.pickedCount), "image", "images") : s.names[s.selected]);
        const float w = look::share(3);
        if (kit::secondary_button("Rename", kit::Icon::None, {w, 0}))
            s.openRename = true;
        ImGui::SameLine();
        if (kit::secondary_button("Replace", kit::Icon::None, {w, 0}, !several))
            replace_selected(s);
        ImGui::SameLine();
        if (kit::secondary_button("Remove", kit::Icon::None, {w, 0}))
            remove_picked(s);
    }
    if (particles(s))
    {
        look::heading("Playback");
        bool loop = s.options.loop;
        if (look::toggle("Loop", &loop))
            set_loop(s, loop);
        look::field("Duration", 140);
        float duration = s.options.duration;
        if (ImGui::DragFloat("##duration", &duration, .01f, .001f, FLT_MAX, "%.2f s"))
            set_duration(s, duration);
        if (const auto n = s.sources.size())
        {
            // A flipbook gives every frame the same time, so this sets the duration.
            look::field("Time per frame", 140);
            float each = s.options.duration * 1000 / float(n);
            if (ImGui::DragFloat("##each", &each, .5f, .001f, FLT_MAX, "%.1f ms"))
                set_duration(s, each * float(n) / 1000);
        }
        look::toggle("Onion skin", &s.onion);
    }
    look::heading("Sheet");
    simple_size(s);
    look::field("Padding", 256);
    int padding = int(s.options.padding);
    const int most = int((std::max(1u, s.options.maximum) - 1) / 2);
    if (ImGui::SliderInt("##padding", &padding, 0, most, "%d", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
    {
        // Edges that fill the whole padding keep doing so; a smaller choice from More settings stays.
        const bool filled = s.options.extrusion == s.options.padding;
        s.options.padding = unsigned(std::clamp(padding, 0, most));
        s.options.extrusion = filled ? s.options.padding : std::min(s.options.extrusion, s.options.padding);
        mark(s);
    }
    if (!particles(s))
    {
        if (ImGui::Checkbox("Uncompressed (sRGB)", &s.options.srgb))
            mark(s);
        const unsigned capacity = atlas_ui_capacity(s.options.expanded_ui_registry);
        const auto used = std::uint64_t(s.options.existing_ui_entries) + s.sources.size();
        if (used <= capacity)
            ImGui::TextDisabled("Room for %llu more images", static_cast<unsigned long long>(capacity - used));
    }
    ImGui::EndDisabled();
    if (!s.error.empty())
    {
        look::heading("The sheet was not built");
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(s.error.c_str());
        ImGui::PopTextWrapPos();
        if (kit::secondary_button("Build again", kit::Icon::Refresh, {}, !b && !s.sources.empty()))
            build();
        ImGui::SameLine();
        if (kit::secondary_button("Open log"))
            toggle_panel(s, Panel::Log);
    }
    ImGui::EndChild();
    const float w = look::share(2);
    if (kit::secondary_button("Open last sheet", kit::Icon::Folder, {w, 0}, !b && !last_sheet_folder(s).empty()))
        open_last_sheet(s);
    ImGui::SameLine();
    if (kit::secondary_button("More settings", kit::Icon::None, {w, 0}))
        s.details = true;
    ImGui::EndChild();
}
void draw_simple(Ui &s, ImVec2 origin, ImVec2 size)
{
    const auto &m = kit::met();
    if (s.autoBuild && s.dirty && !busy() && !s.sources.empty() && !ImGui::IsAnyItemActive())
        build();
    const float headerH = m.header_h + m.strip_h, h = std::max(1.f, size.y - headerH);
    ImGui::BeginChild("atlas-simple-toolbar", {size.x, headerH}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    simple_header(s);
    ImGui::EndChild();
    const ImVec2 top{origin.x, origin.y + headerH};
    const kit::PaneSpec list{"atlas.simple.list", 320 * m.scale, kit::pane_list_least()},
        settings{"atlas.simple.settings", 440 * m.scale, kit::pane_props_least()};
    const auto panes = kit::pane_sides(top, {size.x, h}, list, settings, kit::pane_form_least());
    ImGui::SetCursorScreenPos(top);
    simple_list(s, {panes.first, h});
    ImGui::SetCursorScreenPos({top.x + panes.first, top.y});
    simple_centre(s, {panes.rest, h});
    ImGui::SetCursorScreenPos({top.x + panes.first + panes.rest, top.y});
    simple_settings(s, {panes.second, h});
}
void simple_hint_row(Ui &s, float h)
{
    const auto &m = kit::met();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, kit::tok().panel);
    d->AddLine(p, {p.x + w, p.y}, kit::tok().line);
    kit::Tone tone;
    const auto text = simple_status(s, tone);
    const auto &t = kit::tok();
    const ImU32 c = tone == kit::Tone::Ok ? t.ok : tone == kit::Tone::Err ? t.err : tone == kit::Tone::Accent ? identity() : t.dim;
    kit::push_font_small();
    const float y = p.y + (h - ImGui::GetFontSize()) * .5f;
    d->AddCircleFilled({p.x + m.space_m, p.y + h * .5f}, 4 * m.scale, c);
    d->AddText({p.x + m.space_m + 12 * m.scale, y}, t.text, text.c_str());
    if (s.result && !s.dirty)
    {
        const auto extent = std::to_string(s.result->width) + " x " + std::to_string(s.result->height);
        d->AddText({p.x + w - m.space_m - ImGui::CalcTextSize(extent.c_str()).x, y}, t.dim, extent.c_str());
    }
    kit::pop_font();
    ImGui::Dummy({w, h});
}
