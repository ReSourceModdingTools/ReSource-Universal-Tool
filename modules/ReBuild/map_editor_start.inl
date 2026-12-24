// The map to start on: opening it, the "Start on" dropdown of the bar above the view, and the one-time offer of the
// reference map. Included by map_editor_document.cpp inside its namespace.
bool open_new_map(State &s, StartMap which, std::string &error)
{
    ++s.open_requests; // a map package still being unpacked for an earlier request must not replace the new map
    s.pending_vpk.clear();
    remember_open_view(); // of the project this map replaces
    const bool ok = s.editor.start_map(which, error);
    s.unsaved_import = false;
    s.path.clear();
    s.import_source.clear();
    s.apex_s3_import = false;
    s.rebuild = true;
    return ok;
}
std::string starting_map_name(const StartingMap &start)
{
    return start.kind == StartMap::Empty       ? "Empty map"
           : start.kind == StartMap::Reference ? "Reference map"
                                               : filename(start.file);
}
// The remembered map could not be opened: say so and keep the choice, so it works again once the map is back.
void starting_map_failed(State &s, const std::string &why)
{
    const auto &start = starting_map();
    s.start_problem = why;
    s.status = "Could not open your starting map " + starting_map_name(start) + ". " + why;
}
bool starting_file_there()
{
    std::error_code ec;
    return std::filesystem::is_regular_file(starting_map().file, ec);
}
void open_starting_map(State &s)
{
    const auto start = starting_map();
    std::string error;
    s.start_problem.clear();
    if (start.kind == StartMap::File)
    {
        if (!starting_file_there())
            error = "It is no longer at " + path_text(start.file) + ".";
        else if (map_editor_load_path(start.file, error))
        {
            if (!s.pending_vpk.empty()) // unpacked in the background; the empty map is there if that fails
            {
                const auto package = s.pending_vpk;
                std::string empty_error;
                if (!open_new_map(s, StartMap::Empty, empty_error))
                    s.status = empty_error;
                s.pending_vpk = package;
                s.start_request = s.open_requests;
            }
            return;
        }
    }
    else if (open_new_map(s, start.kind, error))
    {
        s.offer_reference_map = start.kind == StartMap::Empty && reference_map_offer_due();
        return;
    }
    if (start.kind == StartMap::Empty)
    {
        s.status = error;
        return;
    }
    std::string empty_error;
    const bool empty = open_new_map(s, StartMap::Empty, empty_error);
    starting_map_failed(s, error + (empty ? " The empty map is open instead." : " " + empty_error));
}
// A choice made in the dropdown or the offer, after the question about unsaved changes. It is remembered once it
// opened; a map that cannot be opened leaves the current map and the earlier choice as they are.
void open_chosen_start(State &s)
{
    const auto choice = std::exchange(s.pending_start, std::nullopt);
    if (!choice)
        return;
    std::string error;
    if (choice->kind == StartMap::File ? !map_editor_load_path(choice->file, error)
                                       : !open_new_map(s, choice->kind, error))
    {
        std::string empty_error; // a new map that failed left nothing open
        if (choice->kind != StartMap::File && !open_new_map(s, StartMap::Empty, empty_error))
            error += " " + empty_error;
        s.status = error;
        return;
    }
    choose_starting_map(choice->kind, choice->file);
    s.start_problem.clear();
    s.start_request = s.pending_vpk.empty() ? 0 : s.open_requests;
    if (s.pending_vpk.empty())
        s.status = "ReBuild now starts on " + starting_map_name(*choice);
}
void choose_start(State &s, StartingMap choice)
{
    s.pending_start = std::move(choice);
    request(s, 4);
}
void start_map_dropdown(State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto start = starting_map();
    const bool failed = !s.start_problem.empty();
    const std::string label = "Start on: " + starting_map_name(start) + (failed ? " (not opened)" : "");
    const float arrow = studio_px(18), width = std::min(studio_width(label.c_str()), studio_px(300)) + arrow;
    const std::string tip = failed ? s.start_problem : "The map ReBuild opens when it starts";
    studio_next(width, 10);
    bool open = studio_button("##start-map", label.c_str(), SI::None, SS::Primary, true, width - arrow);
    const ImVec2 low = ImGui::GetItemRectMin();
    studio_item_tip(tip);
    RSR_TUT_CONTROL("rebuild.editor.bar.start");
    ImGui::SameLine(0, 0);
    open |= studio_button("##start-drop", "", SI::Down, SS::Primary, true, arrow);
    const ImVec2 high = ImGui::GetItemRectMax();
    studio_item_tip(tip);
    if (failed)
        ImGui::GetWindowDrawList()->AddRect(low, high, t.warn, m.radius_s, 0, 2 * m.scale);
    if (open || std::exchange(s.show_start_menu, false))
    {
        s.start_file_missing = !start.file.empty() && !starting_file_there();
        ImGui::OpenPopup("start-map-menu");
    }
    ImGui::SetNextWindowPos({low.x, low.y + m.control_h + m.space_xs});
    if (!ImGui::BeginPopup("start-map-menu"))
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(t.dim));
    ImGui::TextUnformatted("Opens now, and each time ReBuild starts");
    ImGui::PopStyleColor();
    const float row = std::max(ImGui::GetItemRectSize().x, studio_px(300));
    const auto choice = [&](const char *id, const std::string &name, StartMap kind, const std::string &about) {
        const bool pressed = studio_button(id, name.c_str(), SI::None, SS::Flat, start.kind == kind, row);
        studio_item_tip(about);
        if (pressed)
            ImGui::CloseCurrentPopup();
        return pressed;
    };
    if (choice("empty", "Empty map", StartMap::Empty, "1 floor, 1 player spawn and a skybox"))
        choose_start(s, {StartMap::Empty, {}});
    if (choice("reference", "Reference map", StartMap::Reference, "A showcase with 1 of everything you can build"))
        choose_start(s, {StartMap::Reference, {}});
    if (!start.file.empty())
    {
        ImGui::BeginDisabled(s.start_file_missing);
        if (choice("file", filename(start.file) + (s.start_file_missing ? " (missing)" : ""), StartMap::File,
                   path_text(start.file)))
            choose_start(s, {StartMap::File, start.file});
        ImGui::EndDisabled();
    }
    ImGui::Separator();
    const bool browse = studio_button("browse", "Choose a map...", SI::Open, SS::Flat, false, row);
    if (browse)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (browse)
        if (const auto picked = choose_path(false, {}); !picked.empty())
            choose_start(s, {StartMap::File, picked});
}
void reference_map_offer(State &s)
{
    constexpr const char *title = "Start with the reference map?";
    if (s.offer_reference_map && !ui::tutorial::running())
    {
        s.offer_reference_map = false;
        reference_map_offered(); // once, however it is answered
        ImGui::OpenPopup(title);
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f, .5f});
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::TextUnformatted("The reference map is a showcase with 1 of everything you can build in ReBuild.\n"
                           "The empty map has a floor, a player spawn and a skybox.\n\n"
                           "You can switch at any time with Start on, in the bar above the view.");
    ImGui::Spacing();
    if (studio_button("offer-reference", "Open the reference map", SI::None, SS::Primary))
    {
        ImGui::CloseCurrentPopup();
        choose_start(s, {StartMap::Reference, {}});
    }
    ImGui::SameLine();
    if (studio_button("offer-empty", "Start with the empty map", SI::None, SS::Field) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
