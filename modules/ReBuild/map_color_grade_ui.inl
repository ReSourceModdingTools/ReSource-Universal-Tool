// Color editing of a color_correction entity, inside its Properties group. The values are stored on the entity
// (formats/color_lut.hpp); the viewport previews them and the map package holds the finished file.
namespace color_grade_ui
{
bool set(State &s, ObjectId id, const std::vector<std::pair<std::string, std::string>> &values)
{
    bool edited = false;
    for (const auto &[key, value] : values)
        edited |= s.editor.set_entity_property(id, key, value);
    if (edited)
        changed(s);
    return edited;
}
Bytes loose(const std::string &route)
{
    const auto path = color_lut::find_loose(environment_game_folder(), route);
    return path.empty() ? Bytes{} : read_file(path);
}
// Names the file of edited colors by what it holds, so 2 maps or 2 users never give other colors the same name. A name
// that the user typed stays.
void name_grade(State &s, ObjectId id)
{
    const auto *e = find_entity(s, id);
    if (!e || !color_lut::graded(*e))
        return;
    const auto named = e->property("filename"), base = e->property(color_lut::base_key);
    if (named != base && !named.empty() && !color_lut::made_route(named))
        return;
    set(s, id, {{"filename", color_lut::grade_route(*e, base.empty() ? Bytes{} : loose(base))}});
}
ObjectId &dragging() // the entity whose colors a control is changing, 0 for none
{
    static ObjectId open = 0;
    return open;
}
// 1 undo step per drag. Runs before any environment entity is drawn, so a drag never outlives its control.
void close_drag(State &s)
{
    if (!dragging() || ImGui::IsAnyItemActive())
        return;
    try
    {
        name_grade(s, dragging());
    }
    catch (const std::exception &error)
    {
        s.status = error.what();
    }
    s.editor.end_transaction();
    dragging() = 0;
}
bool set_once(State &s, ObjectId id, const std::vector<std::pair<std::string, std::string>> &values)
{
    s.editor.begin_transaction();
    const bool edited = set(s, id, values);
    try
    {
        name_grade(s, id);
    }
    catch (...)
    {
        s.editor.end_transaction();
        throw;
    }
    s.editor.end_transaction();
    return edited;
}
std::filesystem::path choose(bool save)
{
    return rsr::dialogs::choose_one(
        {.types = save ? L"Color table (*.cube)\0*.cube\0Season 3 color correction (*.raw_hdr)\0*.raw_hdr\0"
                         L"TF|2 color correction (*.raw)\0*.raw\0"
                       : L"Color corrections (*.raw_hdr;*.raw;*.cube)\0*.raw_hdr;*.raw;*.cube\0",
         .extension = save ? L"cube" : nullptr,
         .save = save});
}
// What a correction needs to cover the whole map at full strength, as previewed. Values already set are kept.
std::vector<std::pair<std::string, std::string>> with_defaults(const Entity &e,
                                                               std::vector<std::pair<std::string, std::string>> values)
{
    for (const auto &[key, value] : {std::pair{"maxweight", "1"}, {"minfalloff", "-1"}, {"maxfalloff", "-1"},
                                     {"exclusive", "1"}})
        if (e.property(key).empty())
            values.emplace_back(key, value);
    return values;
}
// Adds the chosen file to the game's correction folder as .raw_hdr, named by its name and what it holds. An existing
// file is reused when it is the same and never replaced.
std::string import_file(const std::filesystem::path &source)
{
    const auto bytes = color_lut::to_hdr(read_file(source), path_text(source.extension()));
    const auto game = environment_game_folder();
    if (game.empty())
        throw Error("Set the game folder before importing colors.");
    const auto route = color_lut::import_route(path_text(source.stem()), bytes);
    const auto existing = color_lut::find_loose(game, route);
    if (existing.empty())
        color_lut::write_new(color_lut::game_root(game) / path_utf8(route), bytes, false);
    else if (read_file(existing) != bytes)
        throw Error(path_text(existing) + " was changed after it was imported. Delete or rename it, then import again.");
    return route;
}
// True when the entity changed: the caller stops drawing it.
bool draw(State &s, const Entity &e)
{
    const auto id = e.id;
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    try
    {
        const bool graded = color_lut::graded(e);
        if (!graded)
        {
            if (ImGui::Button("Edit colors", {half, 0}))
            {
                auto values = color_lut::grade_properties({});
                values.emplace_back(color_lut::base_key, e.property("filename"));
                return set_once(s, id, with_defaults(e, std::move(values)));
            }
            ImGui::SetItemTooltip("Starts from the file in filename, or from unchanged colors when it is empty");
            ImGui::SameLine();
        }
        if (ImGui::Button(graded ? "Import starting colors" : "Import colors", {graded ? -1 : half, 0}))
            if (const auto path = choose(false); !path.empty())
            {
                const auto route = import_file(path);
                s.status = "Imported " + route;
                return set_once(s, id, with_defaults(e, {{graded ? color_lut::base_key : "filename", route}}));
            }
        ImGui::SetItemTooltip("Reads .raw_hdr, .raw and .cube files. The result is added to the game's correction folder");
        if (graded)
        {
            auto grade = color_lut::read_grade(e);
            const auto base = e.property(color_lut::base_key);
            inspector_label("Starts from");
            ImGui::TextWrapped("%s", base.empty() ? "Unchanged colors" : base.c_str());
            bool edited = false;
            const auto row = [&](const char *label, const char *about, std::span<double> value, double low) {
                inspector_label(label);
                ImGui::SetNextItemWidth(-1);
                ImGui::PushID(label);
                const double high = std::numeric_limits<double>::max();
                const bool moved =
                    ImGui::DragScalarN("##grade", ImGuiDataType_Double, value.data(), int(value.size()), .005f, &low,
                                       &high, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::SetItemTooltip("%s", about);
                ImGui::PopID();
                if (moved && !dragging())
                {
                    s.editor.begin_transaction();
                    dragging() = id;
                }
                edited |= moved;
            };
            row("Gain", "Multiplies red, green and blue. The same value in all 3 changes the brightness", grade.slope, 0);
            row("Offset", "Added to red, green and blue. Shows most in the dark parts", grade.offset,
                std::numeric_limits<double>::lowest());
            row("Power", "Above 1 darkens the middle tones, below 1 brightens them", grade.power,
                (std::numeric_limits<double>::min)());
            row("Saturation", "0 is grey, 1 is unchanged", {&grade.saturation, 1}, 0);
            if (edited)
                return set(s, id, color_lut::grade_properties(grade));
            if (ImGui::Button("Reset colors", {half, 0}))
                return set_once(s, id, color_lut::grade_properties({}));
            ImGui::SameLine();
            if (ImGui::Button("Remove edits", {half, 0}))
                return set_once(s, id,
                                {{"filename", base},
                                 {color_lut::base_key, ""},
                                 {color_lut::slope_key, ""},
                                 {color_lut::offset_key, ""},
                                 {color_lut::power_key, ""},
                                 {color_lut::saturation_key, ""}});
            ImGui::SetItemTooltip("Goes back to the starting colors");
        }
        if (!e.property("filename").empty() && ImGui::Button("Export colors", {-1, 0}))
            if (const auto path = choose(true); !path.empty())
            {
                const auto bytes = color_lut::entity_file(e, loose);
                if (bytes.empty())
                    throw Error(e.property("filename") + " is not in the game folder or an installed mod.");
                const auto hdr = color_lut::is_hdr(e.property("filename")) ? bytes : color_lut::to_hdr(bytes, ".raw");
                color_lut::write_new(path, color_lut::from_hdr(hdr, path_text(path.extension())), true);
                s.status = "Exported " + filename(path);
            }
    }
    catch (const std::exception &error)
    {
        s.status = error.what();
    }
    return false;
}
} // namespace color_grade_ui
