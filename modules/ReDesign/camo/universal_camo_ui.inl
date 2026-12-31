/* The screen of the Camo tab: the models of the installed game at the left, the model with the camo it tries on and the
   list of camos in the middle, the camo and its camo mask at the right. Data and jobs: universal_camo_data.inl. */
const char *const kNoMask = "Choose its camo mask first";

/* ---------------------------------------------------------------- commands */
void undo(void *)
{
    auto &u = ui_state();
    std::swap(u.design, u.before);
    if (!u.design.pattern(u.tried) && u.library.library && !u.library.library->camo(u.tried))
        u.tried.clear();
    store(state(), u);
}
void replace_design(State &s, Ui &u, CamoDesign next, const char *what)
{
    const bool had = !u.design.empty();
    u.before = std::exchange(u.design, std::move(next));
    u.tried.clear();
    u.mask.clear();
    u.ownId = false;
    store(s, u);
    if (had)
        kit::notify(kit::NotifyKind::Info, what, nullptr, "Undo", undo);
}
void open_design(State &s, Ui &u, const fs::path &file)
{
    try
    {
        std::string text, why;
        if (!try_read(file, text, &why))
            throw Error(why);
        replace_design(s, u, read_camo_design(text, file.parent_path()), "Another camo design is open");
        u.saved = write_camo_design(u.design, {});
    }
    catch (const std::exception &e)
    {
        kit::notify(kit::NotifyKind::Err, "The camo design did not open", e.what());
    }
}
/* False when no file was chosen or it could not be written. */
bool save_design(Ui &u, const CamoDesign &design)
{
    const auto chosen = pick(false, true);
    if (chosen.empty())
        return false;
    auto file = path_utf8(chosen);
    if (!file.has_extension())
        file += ".json";
    try
    {
        write(file, write_camo_design(design, file.parent_path()));
        u.saved = write_camo_design(design, {});
        kit::notify(kit::NotifyKind::Ok, "The camo design is saved", path_text(file, false).c_str());
        return true;
    }
    catch (const std::exception &e)
    {
        kit::notify(kit::NotifyKind::Err, "The camo design was not saved", e.what());
    }
    return false;
}
/* Closing RUT with a camo design that no file holds as it is now. A mod does not count: a design cannot be read back
   from it. While a tutorial has the page, the user's own design is the one it keeps. */
bool confirm_close(HWND owner)
{
    auto &s = state();
    auto &u = ui_state();
    const auto &design = u.lesson ? std::get<0>(*u.lesson) : u.design;
    if (design.empty() || write_camo_design(design, {}) == u.saved)
        return true;
    const int answer = rsr::dialogs::message(owner, L"The camo design has unsaved changes. Save them first?", L"ReDesign",
                                             MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDNO || (answer == IDYES && save_design(u, design)))
        return true;
    s.page = RePaintPage;
    s.workspace = true;
    return false;
}
void add_dialog(State &s, Ui &u)
{
    if (const auto files = PackingOriginal::pick(false, false, true); !files.empty())
        add_or_say(s, u, files);
}
/* Files dropped on the page: a design opens, folders give the pictures in them, everything else is added. */
void take_drops(State &s, Ui &u)
{
    auto dropped = std::exchange(s.dropped[RePaintPage], {});
    std::vector<std::string> pictures;
    for (const auto &path : dropped)
    {
        const auto file = path_utf8(path);
        std::error_code ec;
        if (lower(path_text(file.extension())) == ".json")
            open_design(s, u, file);
        else if (fs::is_directory(file, ec))
        {
            std::vector<std::string> inside;
            for (fs::directory_iterator it(file, ec), end; !ec && it != end; it.increment(ec))
                if (ui::thumbnail_file_supported(it->path()))
                    inside.push_back(path_text(it->path(), false));
            std::sort(inside.begin(), inside.end());
            pictures.insert(pictures.end(), inside.begin(), inside.end());
        }
        else
            pictures.push_back(path);
    }
    if (!pictures.empty())
        add_or_say(s, u, pictures);
}
void choose_model(Ui &u, const std::string &name)
{
    if (u.model != name)
        u.skin = 0;
    u.model = name;
    u.mask.clear();
    if (const auto *worn = u.design.worn_by(name))
    {
        u.tried = worn->camo;
        u.mask = worn->mask;
    }
}
std::size_t own_index(const Ui &u)
{
    const auto *own = u.design.pattern(u.tried);
    return own ? std::size_t(own - u.design.patterns.data()) : SIZE_MAX;
}
void replace_picture(State &s, Ui &u, std::size_t index)
{
    const auto chosen = pick();
    if (chosen.empty())
        return;
    const auto file = fs::absolute(path_utf8(chosen)).lexically_normal();
    if (!ui::thumbnail_file_supported(file))
    {
        kit::notify(kit::NotifyKind::Err, "This file is not a picture RUT can read", path_text(file, false).c_str());
        return;
    }
    u.design.patterns[index].file = file;
    u.design.patterns[index].layer = 0;
    store(s, u);
}
void open_folder(const std::string &folder)
{
    ShellExecuteW(nullptr, L"open", path_utf8(folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
void begin_save(Ui &u)
{
    u.saveId = u.design.id.empty() ? camo_mod_id(u.design.author, u.design.name) : u.design.id;
    u.ownId = !u.design.id.empty();
    u.openSave = true;
}

/* ---------------------------------------------------------------- header */
void header(State &s, Ui &u)
{
    kit::Module next = kit::Module::RePaint;
    kit::area_header_begin("camo-hdr", kit::Module::ReDesign, &next);
    if (kit::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("New camo design", nullptr, false, !u.design.empty()))
            replace_design(s, u, {}, "New camo design");
        if (ImGui::MenuItem("Open camo design..."))
            if (const auto file = pick(); !file.empty())
                open_design(s, u, path_utf8(file));
        if (ImGui::MenuItem("Save camo design...", nullptr, false, !u.design.empty()))
            save_design(u, u.design);
        ImGui::Separator();
        if (ImGui::MenuItem("Add your own camos..."))
            add_dialog(s, u);
        if (ImGui::MenuItem("Refresh models and camos", nullptr, false, !reading_library(u)))
            refresh_installed_asset_index();
        ImGui::Separator();
        if (ImGui::MenuItem("Open mod folder", nullptr, false, !u.lastMod.empty()))
            open_folder(u.lastMod);
        if (ImGui::MenuItem("Log", nullptr, s.jobLogOpen))
            ui::palette::run("shell.log");
        kit::header_menu_end();
    }
    redesign_tabs(kit::Module::RePaint, next);
    kit::HeaderTail tail;
    tail.primary_label = "Save as mod";
    tail.primary_icon = kit::Icon::Upload;
    tail.primary_enabled = !u.design.empty() && !making_mod(u) && !u.lesson;
    tail.primary_tooltip = u.lesson            ? "Leave the tutorial first"
                           : making_mod(u)     ? "The mod is being saved"
                           : u.design.empty() ? "Give a model a camo or add your own camo first"
                                               : "Makes a mod with your camos and the camo of each model";
    if (kit::area_header_end(tail) & kit::HeaderPrimaryClicked)
        begin_save(u);
    if (next != kit::Module::RePaint)
        switch_module(state(), next);
}

/* ---------------------------------------------------------------- models */
void model_picture(Ui &u, const CamoModel &model, const CamoWorn *worn, ImVec2 a, ImVec2 b)
{
    const auto *set = model_set(u, model);
    if (!set)
        return;
    if (!set->asset)
    {
        kit::missing_picture(look::dl(), a, b);
        return;
    }
    const Picture *picture = nullptr;
    if (worn)
        if (const auto pattern = find_pattern(u, worn->camo); pattern && !(picture = full_picture(u, pattern)))
            return;
    auto request = model_request(model, *set, picture, worn ? worn->mask : std::vector<std::uint64_t>{}, 0, 0);
    request.transparent = true;
    const auto thumb = material_preview_thumb(request, unsigned(std::max(1.f, b.x - a.x)));
    if (thumb.ready)
        look::dl()->AddImage(thumb.texture, a, b);
    else if (thumb.failed)
        kit::missing_picture(look::dl(), a, b);
}
void model_list(Ui &u, ImVec2 size)
{
    const auto &m = kit::met();
    look::begin_area("camo-models", size, true);
    const auto *library = u.library.library.get();
    struct Row
    {
        const std::string *name;
        const CamoModel *model;
    };
    static std::vector<Row> rows;
    rows.clear();
    if (u.show == InThisMod)
    {
        for (const auto &worn : u.design.worn)
            if (contains_nocase(worn.model.c_str(), u.findModel))
                rows.push_back({&worn.model, library ? library->model(worn.model) : nullptr});
    }
    else if (library)
        for (const auto &model : library->models)
            if ((u.show == AllModels || model.camo_skin >= 0) && contains_nocase(model.name.c_str(), u.findModel))
                rows.push_back({&model.name, &model});
    look::heading("Models", std::to_string(rows.size()), true);
    static const char *const labels[] = {"With camos", "All", "In this mod"};
    static const char *const tips[] = {"Models with a skin that takes a camo", "Models without such a skin need a camo mask",
                                       "Models you gave a camo"};
    kit::segmented("show", &u.show, labels, 3, nullptr, tips, ImGui::GetContentRegionAvail().x);
    kit::search_field("##camo-models-search", u.findModel, int(sizeof u.findModel), "Search models");
    ImGui::BeginChild("rows");
    if (rows.empty())
        ImGui::TextWrapped("%s", !library                                    ? "The models are still being read"
                                 : u.show == InThisMod && u.design.worn.empty()
                                       ? "No model has a camo yet. Choose a model under With camos, click a camo and then "
                                         "Set as this model's camo"
                                       : "No model has this name. Clear the search to see all");
    constexpr float high = 76;
    const float gap = 8 * m.scale;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()), high * m.scale + gap);
    std::string chosen;
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &[name, model] = rows[std::size_t(i)];
            const auto *worn = u.design.worn_by(*name);
            const auto slash = name->find_last_of("/\\");
            const std::string note = !model ? "Not in the installed game"
                                     : worn ? short_name(worn->camo)
                                            : name->substr(0, slash == std::string::npos ? 0 : slash);
            ImGui::PushID(name->c_str());
            if (look::row("row", short_name(*name), note, u.model == *name, high, [&](ImVec2 a, ImVec2 b) {
                    if (model)
                        model_picture(u, *model, worn, look::at(a, 4, 4), look::at(b, -4, -4));
                    else
                        kit::missing_picture(look::dl(), a, b);
                }))
                chosen = *name;
            tip(name->c_str());
            ImGui::PopID();
        }
    clip.End();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
    RSR_TUT_TARGET("camo.models");
    if (!chosen.empty())
        choose_model(u, chosen);
}

/* ---------------------------------------------------------------- centre */
void view(Ui &u, const CamoModel *model, ImVec2 size)
{
    const auto &m = kit::met();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(18, 19, 21, 255));
    ImGui::BeginChild("camo-view", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto say = [&](const char *title, const std::string &detail) {
        ImGui::SetCursorScreenPos({at.x + m.space_l, at.y + size.y * .5f});
        ImGui::PushTextWrapPos(size.x - m.space_l);
        ImGui::TextUnformatted(title);
        if (!detail.empty())
            ImGui::TextDisabled("%s", detail.c_str());
        ImGui::PopTextWrapPos();
    };
    if (!model)
        say(u.model.empty() ? "Choose a model at the left" : "This model is not in the installed game", {});
    else if (const auto *set = model_set(u, *model); !set)
        say("Opening the model", {});
    else if (!set->asset)
        say("The model did not open", set->error);
    else
    {
        const auto pattern = find_pattern(u, u.tried);
        const auto *picture = full_picture(u, pattern);
        const auto request = model_request(*model, *set, picture, u.mask, u.skin, u.lighting);
        ImGui::SetNextItemAllowOverlap();
        const auto shown = material_preview_view("camo-model", request, u.orbit, size.x, size.y);
        const std::string error = !shown.error.empty() ? shown.error : picture ? picture->error : std::string();
        if (!error.empty())
            say("The preview is not complete", error);
    }
    const float pad = m.space_m;
    ImGui::SetCursorScreenPos({at.x + pad, at.y + pad});
    static const char *const lights[] = {"Studio", "Daylight", "Rim light"};
    kit::segmented("lighting", &u.lighting, lights, 3);
    static float fullW = 0;
    ImGui::SetCursorScreenPos({at.x + size.x - pad - fullW, at.y + pad});
    if (kit::secondary_button(u.full ? "Leave full view" : "Full view", kit::Icon::Maximize) ||
        (u.full && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive()))
        u.full = !u.full;
    fullW = ImGui::GetItemRectSize().x;
    ImGui::EndChild();
    RSR_TUT_TARGET("camo.view");
}
bool add_card(ImVec2 size)
{
    const float s = look::sc();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + size.x, a.y + size.y};
    const bool hit = look::area("add", a, b);
    const ImU32 c = look::rgb(0xffffff, ImGui::IsItemHovered() ? 220 : 128);
    const float dash = 8 * s, thick = 2 * s;
    for (float x = a.x; x < b.x; x += 2 * dash)
        for (const float y : {a.y + s, b.y - s})
            look::dl()->AddLine({x, y}, {std::min(x + dash, b.x), y}, c, thick);
    for (float y = a.y; y < b.y; y += 2 * dash)
        for (const float x : {a.x + s, b.x - s})
            look::dl()->AddLine({x, y}, {x, std::min(y + dash, b.y)}, c, thick);
    const auto face = look::type(look::Face::Saira, 17);
    const std::string label = "Add your own";
    look::text(face, {a.x + (size.x - look::width(face, label)) * .5f, a.y}, size.y, look::kWhite, label);
    return hit;
}
void bench(State &s, Ui &u, ImVec2 size)
{
    const auto &m = kit::met();
    look::begin_area("camo-bench", size, true, 24);
    look::fill(ImGui::GetWindowPos(), {ImGui::GetWindowPos().x + size.x, ImGui::GetWindowPos().y + 3 * m.scale}, look::kEdge);
    static std::vector<const std::string *> shown;
    shown.clear();
    for (const auto &own : u.design.patterns)
        if (contains_nocase(own.name.c_str(), u.findCamo))
            shown.push_back(&own.name);
    if (u.library.library)
        for (const auto &camo : u.library.library->camos)
            if (contains_nocase(camo.name.c_str(), u.findCamo))
                shown.push_back(&camo.name);
    look::heading("Camos", "Click a camo to try it on", true);
    kit::search_field("##camo-search", u.findCamo, int(sizeof u.findCamo), "Search camos");
    ImGui::BeginChild("cards");
    if (shown.empty() && u.findCamo[0] && u.library.library)
        ImGui::TextUnformatted("No camo has this name. Clear the search to see all");
    const float gap = 14 * m.scale, high = 116 * m.scale, room = ImGui::GetContentRegionAvail().x;
    const int across = std::max(1, int((room + gap) / (170 * m.scale + gap)));
    const float wide = std::floor((room - gap * float(across - 1)) / float(across));
    const int cells = int(shown.size()) + 1; // the first one adds a camo
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    ImGuiListClipper clip;
    clip.Begin((cells + across - 1) / across, high + gap);
    std::optional<std::string> tried;
    bool add = false;
    while (clip.Step())
        for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line)
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            for (int k = 0; k < across && line * across + k < cells; ++k)
            {
                const int i = line * across + k;
                ImGui::PushID(i);
                ImGui::SetCursorScreenPos({p.x + float(k) * (wide + gap), p.y});
                if (!i)
                {
                    add = add_card({wide, high});
                    RSR_TUT_CONTROL("camo.add");
                }
                else
                {
                    const auto pattern = find_pattern(u, *shown[std::size_t(i - 1)]);
                    const std::string fact = pattern.own                             ? "yours"
                                             : pattern.entry && pattern.entry->number >= 0 ? std::to_string(pattern.entry->number)
                                                                                           : "mod";
                    if (look::card("camo", short_name(pattern.name), fact, u.tried == pattern.name, {wide, high},
                                   [&](ImVec2 a, ImVec2 b) { draw_pattern(pattern, a, b); }))
                        tried = u.tried == pattern.name ? std::string() : pattern.name;
                    tip(pattern.own ? path_text(pattern.own->file, false).c_str() : pattern.name.c_str());
                }
                ImGui::PopID();
            }
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy({1, high});
        }
    clip.End();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
    RSR_TUT_TARGET("camo.list");
    if (tried)
        u.tried = *tried;
    if (add)
        add_dialog(s, u);
}

/* ---------------------------------------------------------------- the camo and its mask */
void mask_section(Ui &u, const CamoModel &model)
{
    look::heading("Camo mask");
    const auto *set = model_set(u, model);
    if (set && !set->asset)
    {
        ImGui::TextDisabled("The model did not open");
        return;
    }
    const auto *rows = set ? mask_rows(u, model, *set) : nullptr;
    if (!rows)
    {
        ImGui::TextDisabled("Reading the materials");
        return;
    }
    const auto on = [&](const MaskRow &row) {
        return u.mask.empty() ? row.standard : std::find(u.mask.begin(), u.mask.end(), row.guid) != u.mask.end();
    };
    bool blocked = false, any = false;
    for (const auto &row : *rows)
    {
        ImGui::PushID(int(&row - rows->data()));
        bool ticked = on(row);
        any |= row.fits || ticked;
        blocked |= !row.fits;
        ImGui::BeginDisabled(!row.fits);
        if (ImGui::Checkbox(row.name.c_str(), &ticked))
        {
            // A mask of its own starts from what the camo skin of the model shows, as far as it can be kept.
            std::vector<std::uint64_t> next;
            for (const auto &each : *rows)
                if (each.guid == row.guid ? ticked : each.fits && on(each))
                    next.push_back(each.guid);
            const bool same = model.camo_skin >= 0 && std::all_of(rows->begin(), rows->end(), [&](const MaskRow &each) {
                return each.standard == (std::find(next.begin(), next.end(), each.guid) != next.end());
            });
            if (same)
                next.clear();
            // A camo that shows nowhere is no camo; Take off camo is for that.
            if (same || !next.empty() || model.camo_skin < 0)
                u.mask = std::move(next);
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (blocked)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", any ? "Only materials with a detail texture can be added to your own mask"
                                      : "No camo can show on this model: its shaders have no detail texture");
        ImGui::PopTextWrapPos();
    }
    if (!u.mask.empty() && kit::link_button(model.camo_skin >= 0 ? "Use the mask of the game" : "Clear the mask", kit::Icon::Refresh))
        u.mask.clear();
}
void own_section(State &s, Ui &u, std::size_t index)
{
    look::heading("Your camos");
    const float w = look::share(2);
    auto &patterns = u.design.patterns;
    if (kit::secondary_button("Rename", kit::Icon::None, {w, 0}))
        u.openRename = true;
    ImGui::SameLine();
    if (kit::secondary_button("Change picture", kit::Icon::None, {w, 0}))
        replace_picture(s, u, index);
    if (kit::secondary_button("Move earlier", kit::Icon::None, {w, 0}, index > 0))
    {
        std::swap(patterns[index], patterns[index - 1]);
        store(s, u);
        return;
    }
    redesign_tip(index > 0, "It is the first of your camos");
    ImGui::SameLine();
    if (kit::secondary_button("Move later", kit::Icon::None, {w, 0}, index + 1 < patterns.size()))
    {
        std::swap(patterns[index], patterns[index + 1]);
        store(s, u);
        return;
    }
    redesign_tip(index + 1 < patterns.size(), "It is the last of your camos");
    if (kit::secondary_button("Remove", kit::Icon::None, {w, 0}))
    {
        u.before = u.design;
        remove_camo_pattern(u.design, index);
        u.tried.clear();
        store(s, u);
        kit::notify(kit::NotifyKind::Info, "The camo is removed", "Models that had it lose it", "Undo", undo);
    }
}
void rename_popup(State &s, Ui &u)
{
    if (std::exchange(u.openRename, false))
    {
        u.rename = u.tried;
        ImGui::OpenPopup("Rename camo");
    }
    if (!ImGui::BeginPopup("Rename camo"))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(320 * kit::met().scale);
    bool done = ImGui::InputText("##camo-name", &u.rename, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    done |= kit::primary_button("Rename", kit::Icon::None, {}, !u.rename.empty());
    if (const auto index = own_index(u); done && index != SIZE_MAX)
    {
        const auto name = free_name(u, u.rename, index);
        rename_camo_pattern(u.design, index, name);
        u.tried = u.design.patterns[index].name;
        store(s, u);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
void inspector(State &s, Ui &u, const CamoModel *model, ImVec2 size)
{
    const auto &m = kit::met();
    look::begin_area("camo-inspector", size, false, 24);
    const auto pattern = find_pattern(u, u.tried);
    auto *worn = u.design.worn_by(u.model);
    const bool same = worn && worn->camo == u.tried && worn->mask == u.mask;
    const bool masked = model && (model->camo_skin >= 0 || !u.mask.empty());
    const float line = ImGui::GetTextLineHeightWithSpacing(), foot = m.button_h + ImGui::GetStyle().ItemSpacing.y + line;
    ImGui::BeginChild("scroll", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - foot)});
    if (u.tried.empty())
    {
        look::ticket("Selected camo", "", "No camo");
        if (model && model->skins > 1)
        {
            // Camos that were baked into a model are skins of it.
            look::field("Skin", 140);
            int skin = u.skin + 1;
            if (ImGui::InputInt("##skin", &skin))
                u.skin = std::clamp(skin, 1, int(model->skins)) - 1;
            ImGui::TextDisabled("%s", count_text(model->skins, "skin", "skins").c_str());
        }
    }
    else
    {
        const std::string fact = pattern.own                                       ? "yours"
                                 : pattern.entry && pattern.entry->number >= 0 ? std::to_string(pattern.entry->number)
                                 : pattern.entry                                   ? "mod"
                                                                                   : "";
        look::ticket("Selected camo", fact, short_name(u.tried), 148,
                     [&](ImVec2 a, ImVec2 b) { draw_pattern(pattern, a, b); });
        ImGui::PushTextWrapPos(0);
        if (!pattern)
            ImGui::TextUnformatted(u.library.library ? "This camo is not in the installed game" : "The camos are still being read");
        else
        {
            const auto *picture = full_picture(u, pattern);
            if (picture && !picture->error.empty())
                ImGui::TextUnformatted(picture->error.c_str());
            else
                ImGui::TextDisabled("Works on every gun, Pilot and Titan that can wear a camo");
        }
        ImGui::PopTextWrapPos();
    }
    if (const auto index = own_index(u); index != SIZE_MAX)
        own_section(s, u, index);
    if (model)
    {
        ImGui::BeginGroup();
        mask_section(u, *model);
        ImGui::EndGroup();
        RSR_TUT_TARGET("camo.mask");
    }
    if (!u.failure.empty())
    {
        look::heading("The mod was not saved");
        ImGui::TextWrapped("%s", u.failure.c_str());
        if (kit::secondary_button("Open log"))
            s.jobLogOpen = true;
    }
    rename_popup(s, u);
    ImGui::EndChild();
    if (worn && (same || u.tried.empty()))
    {
        if (kit::secondary_button("Take off camo", kit::Icon::Close, {-1, 0}))
        {
            std::erase_if(u.design.worn, [&](const CamoWorn &each) { return each.model == u.model; });
            u.tried.clear();
            u.mask.clear();
            store(s, u);
        }
        ImGui::TextDisabled("This model has the camo in your mod");
    }
    else
    {
        if (kit::primary_button("Set as this model's camo", kit::Icon::Check, {-1, 0}, model && pattern && masked))
        {
            if (worn)
                *worn = {u.model, u.tried, u.mask};
            else
                u.design.worn.push_back({u.model, u.tried, u.mask});
            store(s, u);
        }
        RSR_TUT_CONTROL("camo.set");
        ImGui::TextDisabled("%s", !model              ? "Choose a model first"
                                  : u.tried.empty()   ? "Choose a camo first"
                                  : !pattern           ? "This camo is not in the installed game"
                                  : !masked            ? kNoMask
                                                       : "The model keeps its look when no camo is chosen");
    }
    ImGui::EndChild();
}

/* ---------------------------------------------------------------- save as mod */
void save_popup(State &s, Ui &u)
{
    constexpr const char *title = "Save as mod";
    if (std::exchange(u.openSave, false))
    {
        // Until a folder is chosen it is the mods folder of the game, where the mod works at once.
        if (!u.choseFolder)
            u.saveFolder = path_text(map_live_mods_folder(map_live_test_settings()), false);
        ImGui::OpenPopup(title);
    }
    const auto &m = kit::met();
    ImGui::SetNextWindowSize({520 * m.scale, 0});
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    bool changed = false;
    look::field("Name", 320);
    changed |= ImGui::InputText("##name", &u.design.name);
    look::field("Author", 320);
    changed |= ImGui::InputText("##author", &u.design.author);
    look::field("Version", 320);
    changed |= ImGui::InputText("##version", &u.design.version);
    look::field("Description", 320);
    changed |= ImGui::InputText("##description", &u.design.description);
    look::field("Mod ID", 320);
    if (ImGui::InputText("##id", &u.saveId))
        u.ownId = changed = !u.saveId.empty();
    tip("Made from the author and the name until you type your own");
    if (!u.ownId)
        u.saveId = camo_mod_id(u.design.author, u.design.name);
    if (changed)
    {
        u.design.id = u.ownId ? u.saveId : std::string();
        store(s, u);
    }
    look::field("Save in", 320);
    const auto folder = u.saveFolder.empty() ? std::string("Choose folder") : path_text(path_utf8(u.saveFolder).filename(), false);
    if (kit::secondary_button((folder + "##folder").c_str(), kit::Icon::Folder, {-1, 0}))
        if (const auto chosen = pick(true); !chosen.empty())
        {
            u.saveFolder = chosen;
            u.choseFolder = true;
        }
    if (!u.saveFolder.empty())
        tip(u.saveFolder.c_str());
    const auto game = map::watched_game_folder();
    std::string why;
    if (u.design.name.empty())
        why = "Give the mod a name";
    else if (const auto bad = camo_mod_id_error(u.saveId); !bad.empty())
        why = bad;
    else if (!u.design.worn.empty() && game.empty())
        why = map::game_folder_missing_text();
    else if (!u.design.worn.empty() && !u.library.library)
        why = "The models are still being read. Wait a moment";
    else if (u.saveFolder.empty())
        why = "Choose the folder to save in";
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", why.empty() ? "The mod goes into a new folder with its ID as name. Your older one is replaced, other mods stay."
                                          : why.c_str());
    ImGui::PopTextWrapPos();
    const float w = look::share(2);
    if (kit::secondary_button("Cancel", kit::Icon::None, {w, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (kit::primary_button("Save", kit::Icon::Upload, {w, 0}, why.empty() && !making_mod(u)))
    {
        auto design = u.design;
        design.id = u.saveId;
        u.failure.clear();
        u.output = path_text(path_utf8(u.saveFolder) / path_utf8(u.saveId), false);
        u.preparing = std::async(std::launch::async, prepare_mod, std::move(design), u.library.library, game, u.output);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

/* ---------------------------------------------------------------- page */
std::string status_text(const Ui &u, kit::Tone &tone)
{
    tone = kit::Tone::Accent;
    if (making_mod(u))
        return "Saving the mod";
    const auto index = installed_asset_index_status();
    const auto percent = [](std::size_t done, std::size_t total) {
        return total ? " " + std::to_string(done * 100 / total) + "%" : std::string();
    };
    if (index.reading)
        return "Reading the game" + percent(index.done, index.total);
    if (reading_library(u))
        return "Reading models and camos" + (u.progress ? percent(u.progress->first, u.progress->second) : std::string());
    tone = kit::Tone::Err;
    if (!u.library.library)
        return "The models of the game are not read";
    if (!u.failure.empty())
        return "The mod was not saved";
    tone = kit::Tone::Ok;
    const auto own = u.design.patterns.size();
    return "Ready. " + count_text(u.library.library->camos.size() + own, "camo", "camos") +
           (own ? ", " + std::to_string(own) + (own == 1 ? " of them is yours" : " of them are yours") : std::string());
}
void status_row(State &, float h)
{
    auto &u = ui_state();
    const auto &m = kit::met();
    const auto &t = kit::tok();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, t.panel);
    d->AddLine(p, {p.x + w, p.y}, t.line);
    kit::Tone tone;
    const auto text = status_text(u, tone);
    const ImU32 c = tone == kit::Tone::Ok ? t.ok : tone == kit::Tone::Err ? t.err : look::accent();
    kit::push_font_small();
    const float y = p.y + (h - ImGui::GetFontSize()) * .5f;
    d->AddCircleFilled({p.x + m.space_m, p.y + h * .5f}, 4 * m.scale, c);
    d->AddText({p.x + m.space_m + 12 * m.scale, y}, t.text, text.c_str());
    kit::pop_font();
    ImGui::Dummy({w, h});
}
/* What the middle shows until there is a list of models. */
void waiting_view(Ui &u, ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kit::tok().bg);
    ImGui::BeginChild("camo-waiting", size, 0, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    const auto index = installed_asset_index_status();
    if (index.reading || reading_library(u))
    {
        const auto done = index.reading ? index.done : u.progress ? u.progress->first.load() : 0;
        const auto total = index.reading ? index.total : u.progress ? u.progress->second.load() : 0;
        const float wide = std::min(420 * kit::met().scale, size.x * .8f);
        ImGui::SetCursorPos({(size.x - wide) * .5f, size.y * .45f});
        ImGui::BeginGroup();
        ImGui::TextUnformatted(index.reading ? "Reading the game" : "Reading models and camos");
        kit::progress_bar(total ? float(done) / float(total) : -1.f, wide);
        ImGui::EndGroup();
    }
    else
    {
        static const char *const buttons[] = {"Read again"};
        const auto why = !u.library.error.empty() ? u.library.error
                         : !index.failure.empty() ? index.failure
                                                  : map::game_folder_missing_text();
        if (kit::empty_state("camo-no-models", kit::Icon::RePaint, "The models of the game are not read", why.c_str(), buttons,
                             1) == 0)
        {
            u.version = 0;
            refresh_installed_asset_index();
        }
    }
    ImGui::EndChild();
}
/* --ui-capture: RUT_CAPTURE_OPEN names pictures or a design (separated by ;), RUT_CAPTURE_SELECT a model or a camo. */
void capture_sample(State &s)
{
    auto &u = ui_state();
    sync(s, u);
    auto &dropped = s.dropped[RePaintPage];
    std::string path;
    for (std::istringstream in(env_setting_text("RUT_CAPTURE_OPEN")); std::getline(in, path, ';');)
        if (!path.empty())
            dropped.push_back(path);
    u.captureSelect = lower(env_setting_text("RUT_CAPTURE_SELECT"));
}
void first_choice(Ui &u)
{
    const auto &library = *u.library.library;
    if (const auto wanted = std::exchange(u.captureSelect, {}); !wanted.empty())
    {
        for (const auto &model : library.models)
            if (lower(model.name).find(wanted) != std::string::npos)
            {
                choose_model(u, model.name);
                break;
            }
        for (const auto &camo : library.camos)
            if (camo.name.find(wanted) != std::string::npos)
            {
                u.tried = camo.name;
                break;
            }
    }
    if (!u.model.empty())
        return;
    if (!u.design.worn.empty())
        choose_model(u, std::string(u.design.worn.front().model));
    else if (const auto it = std::find_if(library.models.begin(), library.models.end(),
                                          [](const CamoModel &model) { return model.camo_skin >= 0; });
             it != library.models.end())
        choose_model(u, it->name);
}
void tutorial_requests(State &s, Ui &u)
{
    if (const char *arg = RSR_TUT_REQUEST("camo.load"))
    {
        if (!u.lesson)
            u.lesson.reset(new std::tuple{std::exchange(u.design, {}), u.model, u.tried, u.mask});
        u.design = {};
        std::vector<std::string> files;
        for (const auto &name : split(arg))
            files.push_back(path_text(ui::tutorial::example(name.c_str()), false));
        add_or_say(s, u, files);
    }
    if (u.lesson && !ui::tutorial::g_live)
    {
        std::tie(u.design, u.model, u.tried, u.mask) = std::move(*u.lesson);
        u.lesson.reset();
        u.before = u.design;
    }
    RSR_TUT_STATE("camo.ready", u.library.library != nullptr);
    RSR_TUT_STATE("camo.tried", !u.tried.empty());
    RSR_TUT_STATE("camo.worn", u.design.worn_by(u.model) != nullptr);
}
void draw(State &s)
{
    auto &u = ui_state();
    const auto &m = kit::met();
    material_preview_tick();
    sync(s, u);
    read_library(u);
    watch_mod(s, u);
    tutorial_requests(s, u);
    take_drops(s, u);
    if (u.library.library)
        first_choice(u);
    const ImVec2 origin = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    const float headerH = m.header_h + m.strip_h, h = std::max(1.f, size.y - headerH);
    ImGui::BeginChild("camo-toolbar", {size.x, headerH}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    header(s, u);
    ImGui::EndChild();
    const ImVec2 top{origin.x, origin.y + headerH};
    const auto *model = u.library.library ? u.library.library->model(u.model) : nullptr;
    ImGui::SetCursorScreenPos(top);
    if (!u.library.library)
        waiting_view(u, {size.x, h});
    else if (u.full)
        view(u, model, {size.x, h});
    else
    {
        const kit::PaneSpec list{"camo.list", 320 * m.scale, kit::pane_list_least()},
            side{"camo.settings", 440 * m.scale, kit::pane_props_least()};
        const auto panes = kit::pane_sides(top, {size.x, h}, list, side, kit::pane_form_least());
        const float benchH = std::floor(std::min(370 * m.scale, h * .45f));
        ImGui::SetCursorScreenPos(top);
        model_list(u, {panes.first, h});
        ImGui::SetCursorScreenPos({top.x + panes.first, top.y});
        view(u, model, {panes.rest, h - benchH});
        ImGui::SetCursorScreenPos({top.x + panes.first, top.y + h - benchH});
        bench(s, u, {panes.rest, benchH});
        ImGui::SetCursorScreenPos({top.x + panes.first + panes.rest, top.y});
        inspector(s, u, model, {panes.second, h});
    }
    save_popup(s, u);
    let_go(u.sets);
    let_go(u.pictures);
    let_go(u.masks);
}
} // namespace camo
