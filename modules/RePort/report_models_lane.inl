// RePort Models lane: prepared models on the left, the selected model with the gate and what changes in the middle, the
// models worker's options from the command catalog on the right. Included by universal_porting.cpp.
struct ChangeRow
{
    ui::Tone tone;
    const char *label;
    const char *key;
    char value[80];
    bool primary;
};
struct CatalogCache
{
    int tool = -1, action = -1, page = -1;
    double next = 0;
    std::vector<ChangeRow> rows;
    int advanced = 0;
    std::string command;
};
CatalogCache &catalog_cache()
{
    static CatalogCache c;
    return c;
}
/* Rebuilt at most four times a second (value lookups build key strings); drawing reads the cache only. */
void refresh_catalog_cache(State &s, const V &action, bool modelConverter)
{
    auto &c = catalog_cache();
    const double now = ImGui::GetTime();
    if (c.tool == s.tool && c.action == s.action && c.page == s.page && now < c.next)
        return;
    if (c.tool != s.tool || c.action != s.action || c.page != s.page)
        catalogHint = nullptr;
    c.tool = s.tool;
    c.action = s.action;
    c.page = s.page;
    c.next = now + .25;
    c.rows.clear();
    c.advanced = 0;
    if (c.rows.capacity() < 128)
        c.rows.reserve(128);
    for (auto &f : action["fields"].GetArray())
    {
        const auto &v = value(s, f);
        const bool primary = modelConverter ? field_is(f, "section", "Inputs and output") : primary_field(f);
        ChangeRow row{ui::Tone::Ok, field_label(f), field_text(f, "key"), {}, primary};
        if (flag(f, "required") && v.empty())
        {
            row.tone = ui::Tone::Warn;
            std::snprintf(row.value, sizeof row.value, "Not set");
            c.rows.insert(c.rows.begin(), row);
            continue;
        }
        if (v == field_default(f) || (v.empty() && !f.HasMember("default")))
            continue;
        if (v.empty())
            std::snprintf(row.value, sizeof row.value, "Default");
        else if (field_is(f, "kind", "boolean"))
            std::snprintf(row.value, sizeof row.value, "%s", v == "true" ? "On" : "Off");
        else if (field_is(f, "kind", "choice"))
            std::snprintf(row.value, sizeof row.value, "%s", choice_name(f, v).c_str());
        else
        {
            const auto name = path_utf8(v).filename();
            std::snprintf(row.value, sizeof row.value, "%s", name.empty() ? v.c_str() : path_text(name, false).c_str());
        }
        c.rows.push_back(row);
        if (!primary)
            ++c.advanced;
    }
    c.command.clear();
    try
    {
        for (const auto &arg : arguments(s))
        {
            if (!c.command.empty())
                c.command += ' ';
            c.command += arg.find(' ') == std::string::npos ? arg : '"' + arg + '"';
        }
    }
    catch (const std::exception &error)
    {
        c.command = error.what();
    }
}
std::string g_modelsTutorialSection; // option group a tutorial step asked to see open
std::function<void()> models_tutorial_snapshot()
{
    return [tab = catalogTab, showLog = catalogShowLog] {
        catalogTab = tab;
        catalogShowLog = showLog;
        g_modelsTutorialSection.clear();
    };
}
void models_tutorial_show(std::string_view name)
{
    constexpr std::string_view section = "section/";
    const bool group = name.starts_with(section);
    catalogTab = group || name == "options" ? 1 : name == "command" ? 2 : 0;
    if (name == "log")
        catalogShowLog = true;
    g_modelsTutorialSection = group ? std::string(name.substr(section.size())) : std::string{};
}
struct ModelsView
{
    char filter[128]{};
    int shown = stage::ShowSplit, style = stage::StyleTextured;
    stage::Camera camera;
    struct Entry
    {
        std::string name, ext, format, converted; // converted: the model this row became
        std::vector<std::string> parts;           // files beside a model that belong to it, by extension
        ui::ThumbKey thumb = 0;
    };
    std::map<std::string, Entry> entries; // per path and state, dropped with the row
};
ModelsView &models_view()
{
    static ModelsView view;
    return view;
}
/* What a row needs from disk, read once per path and state. */
const ModelsView::Entry &models_entry(const State::PreparedAsset &row)
{
    auto &entries = models_view().entries;
    const auto id = row.path + '\n' + std::to_string(row.state) + '\n' + row.output;
    if (const auto it = entries.find(id); it != entries.end())
        return it->second;
    ModelsView::Entry e;
    const auto path = path_utf8(row.path);
    std::error_code ec;
    e.name = path_text(path.filename());
    e.ext = lower(path_text(path.extension()));
    e.format = stage::model_format(row.path);
    if (queue_thumbable(e.ext) && fs::is_regular_file(path, ec))
        e.thumb = ui::thumb_key_file(path);
    if (!e.format.empty())
        for (fs::directory_iterator it(path.parent_path(), ec), end; it != end && !ec; it.increment(ec))
        {
            // A model's companions share its name up to their first dot.
            const auto name = lower(path_text(it->path().filename()));
            const auto stem = lower(path_text(path.stem())) + ".";
            if (name.starts_with(stem) && lower(path_text(it->path().extension())) != e.ext)
            {
                auto part = path_text(it->path().extension());
                part.erase(0, 1);
                std::transform(part.begin(), part.end(), part.begin(), [](unsigned char c) { return char(std::toupper(c)); });
                if (std::find(e.parts.begin(), e.parts.end(), part) == e.parts.end())
                    e.parts.push_back(part);
            }
        }
    if (row.state == 3 && !row.output.empty())
        for (fs::recursive_directory_iterator it(path_utf8(row.output), fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec))
            if (lower(path_text(it->path().extension())) == ".rmdl")
            {
                // A model can come with others, such as its broken pieces; its own keeps its name.
                const bool own = lower(path_text(it->path().stem())) == lower(path_text(path.stem()));
                if (own || e.converted.empty())
                    e.converted = path_text(it->path(), false);
                if (own)
                    break;
            }
    return entries.emplace(id, std::move(e)).first->second;
}
stage::ModelSource models_source(const ModelsView::Entry &e, const std::string &path)
{
    stage::ModelSource source;
    if (!e.format.empty())
        source.path = path;
    return source;
}
void models_field(State &s, const V &f)
{
    [[maybe_unused]] const ImVec2 fieldAt = ImGui::GetCursorScreenPos();
    property_field(s, f);
    RSR_TUT_TARGET_RECT_N("converter.field.", str(f, "key"), fieldAt, ImVec2(fieldAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
}
void models_cancel(State &s)
{
    cancel_jobs(s, s.page);
}
void models_page(State &s)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    auto &view = models_view();
    auto &group = s.catalog["tools"][s.tool];
    auto &actions = group["actions"];
    if (actions.Empty())
    {
        int result = 0;
        if (report_header(s, {}, {}, &result))
            ImGui::TextWrapped("Model conversion could not start: %s", str(group, "error").c_str());
        return;
    }
    if (s.action >= int(actions.Size()))
        s.action = 0;
    auto &action = actions[s.action];
    const bool sections = action.HasMember("field_sections");
    const auto &fields = action["fields"];
    // The value a field runs with: its own, or the converter's default.
    const auto effective = [&](const char *name) -> std::string {
        for (auto &f : fields.GetArray())
            if (field_is(f, "key", name))
                return value(s, f).empty() ? field_default(f) : value(s, f);
        return {};
    };
    rsr::ui::palette::set_context("catalog");
    register_catalog_operations(s);
    prepared_register_palette();
    prepared_watch(s);
    static const bool captured = rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0) != 0;
    static const bool expandAll = captured && rsr::env_setting_w(L"RSR_GUI_CAPTURE_EXPAND_OPTIONS", nullptr, 0);
    static const bool captureBatch = captured && rsr::env_setting_w(L"RSR_GUI_CAPTURE_RUN_BATCH", nullptr, 0);
    if (expandAll && sections)
        catalogTab = 1;
    auto &rows = s.prepared[s.page];
    int &selected = s.preparedSelection[s.page];
    if (captureBatch)
    {
        static bool started = false;
        if (!started && !rows.empty() && !prepared_busy(s))
        {
            started = true;
            prepared_convert(s);
        }
    }
    // Picked files use the same staging list as dropped files.
    for (auto &f : fields.GetArray())
        if (field_is(f, "key", prepared_primary_field(s.page)))
            if (const auto path = value(s, f); !path.empty())
                stage_asset(s, path, false);
    refresh_catalog_cache(s, action, sections);
    const auto &cache = catalog_cache();
    bool missingRequired = false;
    for (auto &f : fields.GetArray())
        if (flag(f, "required") && value(s, f).empty())
            missingRequired = true;
    const bool busy = prepared_busy(s);
    const auto convert = [&] {
        enqueue(s, arguments(s));
    };
    const auto saveLog = [&] {
        const auto p = pick(false, true);
        if (p.empty())
            return;
        std::scoped_lock lock(s.mutex);
        write(path_utf8(p), s.log);
    };
    const auto clearLog = [&] {
        std::scoped_lock lock(s.mutex);
        s.log.clear();
    };
    static size_t seenRuns = 0;
    if (const size_t runs = s.completed.load(); runs != seenRuns)
    {
        seenRuns = runs;
        if (s.result.load() != 0)
            catalogShowLog = true;
    }
    const auto menus = [&] {
        if (ui::header_menu_begin("Add"))
        {
            if (ImGui::MenuItem("Files...", nullptr, false, !busy))
                prepared_add_files(s);
            if (ImGui::MenuItem("Folder...", nullptr, false, !busy))
                prepared_add_folder(s);
            ui::header_menu_end();
        }
        if (ui::header_menu_begin("Tools"))
        {
            if (ImGui::MenuItem("Convert model", "Ctrl+Enter", false, !missingRequired))
                convert();
            if (ImGui::MenuItem("Cancel job", nullptr, false, busy))
                models_cancel(s);
            for (auto &f : fields.GetArray())
                if (field_is(f, "key", "output") || field_is(f, "key", "out"))
                {
                    if (ImGui::MenuItem("Choose output folder..."))
                        if (const auto p = pick(true); !p.empty())
                            value(s, f) = p;
                    break;
                }
            if (ImGui::MenuItem("Show command line"))
                catalogTab = 2;
            if (ImGui::MenuItem("Job output", nullptr, catalogShowLog))
                catalogShowLog = !catalogShowLog;
            if (ImGui::MenuItem("Clear log"))
                clearLog();
            if (ImGui::MenuItem("Save log..."))
                saveLog();
            ui::header_menu_end();
        }
    };
    ui::HeaderTail tail;
    const int exitCode = s.result.load();
    tail.log_label = s.running ? "Working" : !s.completed.load() ? "Log" : exitCode ? "Last run failed" : "Last run ok";
    tail.log_tone = s.running              ? ui::Tone::Accent
                    : !s.completed.load() ? ui::Tone::Dim
                    : exitCode            ? ui::Tone::Err
                                          : ui::Tone::Ok;
    tail.primary_label = "Convert model";
    tail.primary_icon = ui::Icon::RePort;
    tail.primary_enabled = !missingRequired;
    tail.primary_tooltip = missingRequired ? "Add a model or rig to convert first"
                                           : "Convert the selected model. Porting reads the inputs again and stops when a "
                                             "dependency is missing.";
    int used = 0;
    if (!report_header(s, menus, tail, &used))
        return;
    if (used & ui::HeaderLogClicked)
        catalogShowLog = !catalogShowLog;
    if (used & ui::HeaderPrimaryClicked)
        convert();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) && !missingRequired)
        convert();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * m.scale});
    const auto size = stage::lane_size("report.models.queue", "report.models.props");
    // ---------------------------------------------------------------- prepared models
    int pending = 0, failed = 0;
    {
        stage::Column c;
        c.id = "models-queue";
        c.title = "Models";
        c.count = std::to_string(rows.size()) + " prepared";
        c.filter = view.filter;
        c.filter_size = int(sizeof view.filter);
        c.drop = "Drop RMDL, MDL or folders";
        c.empty = "No models yet.";
        c.can_add = !busy;
        c.folder_tip = "Add a folder";
        c.more_tip = "List actions, batch output folder and CPU workers";
        c.groups = {{"Needs attention"}, {"Ready"}, {"Converted"}};
        std::map<std::string, int> formats;
        for (int i = 0; i < int(rows.size()); ++i)
        {
            const auto &e = models_entry(rows[i]);
            pending += prepared_state(rows[i]) != job_queue::Converted;
            failed += rows[i].state == 4;
            ++formats[report_view::words({"versions", e.format.c_str()})];
            if (queue_icontains(e.name, view.filter))
                c.groups[rows[i].state == 4 ? 0 : prepared_state(rows[i]) == 3 ? 2 : 1].rows.push_back(i);
        }
        if (!rows.empty())
        {
            c.foot = port_count(rows.size(), "model");
            std::string line;
            for (const auto &[game, n] : formats)
                if (!game.empty())
                    line += (line.empty() ? "" : ", ") + std::to_string(n) + " from " + game;
            if (failed)
                line += (line.empty() ? "" : ", ") + std::to_string(failed) + " failed";
            if (!line.empty())
                c.foot_lines.push_back(line);
            c.button = busy ? "Cancel batch" : "Convert " + port_count(std::size_t(pending), "asset");
            c.button_enabled = busy || pending;
            c.button_tip = busy ? "Stop the running batch" : "Convert every model in this list that is not converted yet";
        }
        c.row = [&](int i) {
            const auto &row = rows[i];
            const auto &e = models_entry(row);
            stage::ColumnRow r;
            r.title = e.name;
            const auto game = report_view::words({"versions", e.format.c_str()});
            r.detail = e.format.empty() ? e.ext : game.empty() ? e.format : game + ", " + e.format;
            static const char *const states[] = {"", ", queued", ", converting", ", converted", ", failed", ", cancelled"};
            const int state = prepared_state(row);
            if (state > 0 && state < int(std::size(states)))
                r.detail += states[state];
            r.tip = row.path + "\n" + (row.output.empty() ? std::string("Output: use tool settings") : row.output);
            r.state = row.state == 4   ? stage::RowState::Blocked
                      : state == 3 ? stage::RowState::Done
                      : row.state == 2 ? stage::RowState::Working
                                       : stage::RowState::Waiting;
            r.selected = selected == i;
            r.enabled = !s.running;
            r.icon = queue_icon("", e.ext);
            if (const auto source = models_source(e, row.path); !source.empty())
                r.image = stage::model_thumb(source, stage::queue_row_picture());
            else if (e.thumb)
                r.image = ui::thumbnail(e.thumb, [&] {
                    ui::ThumbSource source;
                    source.file = path_utf8(row.path);
                    return source;
                });
            reportSettling |= r.image.pending;
            return r;
        };
        c.picked = [&](int i) {
            selected = i;
            apply_prepared_asset(s, rows[i].path);
        };
        bool removeRow = false;
        c.menu = [&](int i) {
            selected = i;
            if (ImGui::MenuItem("Remove", "Del", false, !busy))
                removeRow = true;
            if (ImGui::MenuItem("Prepare again", nullptr, false, !busy))
                prepared_again(s);
        };
        c.drawn = [&](int i) {
            (void)i;
            RSR_TUT_CONTROL_N("converter.prepared.row.", models_entry(rows[i]).name);
        };
        c.mark = [](stage::ColumnPart part) {
            switch (part)
            {
            case stage::ColumnPart::Folder:
                RSR_TUT_TARGET("converter.prepared.add_folder");
                break;
            case stage::ColumnPart::More:
                RSR_TUT_TARGET("converter.prepared.more");
                break;
            case stage::ColumnPart::List:
                RSR_TUT_TARGET_WINDOW("converter.prepared.list");
                break;
            case stage::ColumnPart::Drop:
                RSR_TUT_TARGET("converter.prepared.drop");
                break;
            case stage::ColumnPart::Button:
                RSR_TUT_TARGET("converter.prepared.convert");
                break;
            default:
                break;
            }
        };
        [[maybe_unused]] const ImVec2 columnAt = ImGui::GetCursorScreenPos();
        const auto result = stage::column(c, size.queue, size.height);
        RSR_TUT_TARGET_RECT("converter.panel.prepared", columnAt, ImVec2(columnAt.x + size.queue, columnAt.y + size.height));
        RSR_TUT_STATE("converter.prepared.filter_barrel", view.filter[0] && queue_icontains("barrel", view.filter) && !queue_icontains("crate", view.filter));
        RSR_TUT_STATE("converter.prepared.filter_empty", !view.filter[0]);
        if (result.more || RSR_TUT_DO("converter.prepared.menu"))
            ImGui::OpenPopup("prepared-menu");
        if (ImGui::BeginPopup("prepared-menu"))
        {
            prepared_menu_items(s);
            ImGui::Separator();
            auto &output = s.values["manifest/output/" + std::to_string(s.page)];
            ui::prop_label("Batch folder");
            ImGui::SetNextItemWidth(260 * m.scale);
            ImGui::InputTextWithHint("##batch-output", "projects/converted", &output);
            RSR_TUT_TARGET("converter.prepared.folder");
            ImGui::SameLine(0, m.space_s);
            if (rsr::browse_icon(true, "batch-output"))
                if (const auto path = pick(true); !path.empty())
                    output = path;
            auto &workers = s.values["manifest/workers"];
            if (workers.empty())
                workers = "auto";
            ui::prop_label("CPU workers");
            ImGui::SetNextItemWidth(120 * m.scale);
            ImGui::InputText("##workers", &workers);
            RSR_TUT_TARGET("converter.prepared.workers");
            tip("How many models convert at the same time. auto picks what this PC can handle.");
            ImGui::EndPopup();
        }
        RSR_TUT_STATE("converter.prepared.menu_shown", ImGui::IsPopupOpen("prepared-menu"));
        if (!busy)
        {
            if (result.add)
                prepared_add_files(s);
            if (result.folder)
                prepared_add_folder(s);
            if (result.remove || removeRow)
                prepared_remove_selected(s);
        }
        if (result.button)
            busy ? prepared_cancel(s) : prepared_convert(s);
    }
    ImGui::SameLine(0, 0);
    // ---------------------------------------------------------------- the selected model and what changes
    if (!rows.empty() && selected >= int(rows.size()))
        selected = int(rows.size()) - 1;
    const State::PreparedAsset *asset = selected >= 0 && selected < int(rows.size()) ? &rows[selected] : nullptr;
    const auto *entry = asset ? &models_entry(*asset) : nullptr;
    std::shared_ptr<const stage::ModelFacts> facts;
    std::string season = effective("input_season"), target = effective("target_season"), profile;
    for (auto &f : fields.GetArray())
        if (field_is(f, "key", "source_profile") && !effective("source_profile").empty())
            profile = choice_name(f, effective("source_profile"));
    const bool otherTarget = !target.empty() && target != "3";
    const std::string targetTitle = "Apex Season " + (target.empty() ? std::string("3") : target),
                      targetDetail = otherTarget ? "Animation and rig" : "RMDL v8";
    ImGui::BeginChild("models-centre", {size.centre, size.height}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        ImGui::BeginChild("models-stage", {0, size.height - size.bench}, 0,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const ImVec2 a = ImGui::GetWindowPos(), all = ImGui::GetWindowSize();
        const float strip = 52 * m.scale;
        const ImVec2 b{a.x + all.x, a.y + all.y - strip};
        stage::Crossing crossing;
        if (entry)
        {
            crossing.source = models_source(*entry, asset->path);
            crossing.target.path = entry->converted;
        }
        crossing.shown = view.shown;
        crossing.style = view.style;
        crossing.position = report_view::number("stage", "split_position");
        crossing.wide = report_view::number("stage", "split_width");
        crossing.blocked = asset && asset->state == 4;
        const auto error = missingRequired || !entry ? std::string("Drop models here to convert them")
                           : entry->format.empty()   ? entry->name + " has no picture"
                                                     : std::string();
        crossing.empty = error;
        const auto shown = stage::crossing("model", crossing, view.camera, a, b);
        facts = shown.facts;
        reportSettling |= shown.pending || shown.image.pending;
        const std::vector<std::string> sides{"Source", "Split", "Season 3"}, styles{"Textured", "Wireframe", "Bones"};
        const ImVec2 tools{a.x + 16 * m.scale, a.y + 16 * m.scale};
        stage::choice("shown", &view.shown, sides, tools);
        const float frameW = stage::small_button_width("Frame"),
                    styleX = b.x - 16 * m.scale - frameW - 6 * m.scale - stage::choice_width(styles);
        const float styleY = styleX < tools.x + stage::choice_width(sides) + 8 * m.scale ? tools.y + 48 * m.scale : tools.y;
        stage::choice("style", &view.style, styles, {std::max(tools.x, styleX), styleY});
        if (stage::small_button("frame", "Frame", {b.x - 16 * m.scale - frameW, styleY},
                                {b.x - 16 * m.scale, styleY + 40 * m.scale}))
            view.camera.view = {};
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Reset the view. Drag to turn, scroll to zoom");
        const float y = b.y - 58 * m.scale - 16 * m.scale;
        if (view.shown != stage::ShowTarget)
        {
            const auto format = facts && !facts->format.empty() ? facts->format : entry ? entry->format : std::string();
            auto game = report_view::words({"versions", format.c_str()});
            if (game.empty())
                game = profile.empty() ? "Source" : profile;
            const auto detail = !format.empty() ? format : season.empty() ? std::string("Any version") : "Season " + season;
            stage::sign({a.x + 16 * m.scale, y}, game, detail, stage::kOrange);
            [[maybe_unused]] const ImVec2 signSize = stage::sign_size(game, detail);
            RSR_TUT_TARGET_RECT("converter.badges", ImVec2(a.x + 16 * m.scale, y), ImVec2(a.x + 16 * m.scale + signSize.x, y + signSize.y));
        }
        if (view.shown != stage::ShowSource)
            stage::sign({b.x - 16 * m.scale - stage::sign_size(targetTitle, targetDetail).x, y}, targetTitle, targetDetail,
                        stage::kMint);
        plate::fill({a.x, b.y}, {b.x, b.y + strip}, stage::kInkPlate);
        if (facts)
            stage::figures({a.x, b.y}, {b.x, b.y + strip}, stage::figures_of(*facts));
        else if (!entry)
            stage::figures({a.x, b.y}, {b.x, b.y + strip}, {{"RMDL, MDL", "Models"}, {"RRIG, RSEQ", "Rigs and animation"}});
        RSR_TUT_TARGET_WINDOW("converter.panel.stage");
        ImGui::EndChild();

        int page = catalogShowLog ? 1 : 0;
        auto bench = stage::bench_begin("models-bench", &page, {"What will change", "Job output"});
        catalogShowLog = page == 1;
        if (page == 0)
        {
            bench.note("Original files stay as they are", 330 * m.scale);
            bench.body();
            std::vector<stage::PlanRow> plan;
            const auto add = [&](std::string kind, std::string detail, std::string from, std::string to, std::string note,
                                 bool blocked = false) {
                plan.push_back({std::move(kind), std::move(detail), std::move(from), std::move(to), std::move(note), {}, blocked});
            };
            std::set<std::string> told{"source"};
            for (const auto &row : cache.rows)
                if (row.tone == ui::Tone::Warn)
                    told.insert(row.key), add(row.label, "Required", "", row.value, "Fill it in under Essentials", true);
            if (entry && !missingRequired)
            {
                const auto from = facts && !facts->format.empty() ? facts->format : entry->format;
                const bool rigOnly = effective("rig_only") == "true" || otherTarget;
                add("Model", entry->name, from, rigOnly ? "Left out" : targetDetail, rigOnly ? "Only the rig is converted" : targetTitle);
                if (facts)
                {
                    const auto carried = [&](std::initializer_list<const char *> kinds) {
                        std::string line;
                        for (const char *kind : kinds)
                            if (std::find(entry->parts.begin(), entry->parts.end(), kind) != entry->parts.end())
                                line += (line.empty() ? "" : ", ") + std::string(kind);
                        return line.empty() ? from : line;
                    };
                    if (!rigOnly)
                        add("Geometry", stage::grouped(facts->triangles) + " triangles", carried({"VVD", "VTX", "VG"}), "VG",
                            "Vertex groups");
                    add("Rig", port_count(facts->bones, "bone"), carried({"RRIG"}), "RRIG", "Skeleton");
                    if (facts->sequences.value_or(0))
                        add("Sequences", stage::grouped(*facts->sequences) + " found", carried({"RSEQ"}), "RSEQ", "Animation");
                    if (facts->skins && !rigOnly)
                        add("Skins", port_count(facts->skins, "skin"), from, targetDetail, "Skin families kept");
                    if (const auto omit = effective("omit_physics"); !omit.empty() && !rigOnly)
                    {
                        told.insert("omit_physics");
                        add("Collision", omit == "true" ? "Physics omitted" : "Physics kept", carried({"PHY"}),
                            omit == "true" ? "Left out" : targetDetail, omit == "true" ? "Turn on in Options" : "Inside the model");
                    }
                }
            }
            for (const auto &row : cache.rows)
                if (!told.contains(row.key))
                    add(row.label, "Changed", "Default", row.value, row.primary ? "Set under Essentials" : "Set under Options");
            if (plan.empty())
                add("Conversion", "Default conversion", "", targetTitle, "No option changed");
            [[maybe_unused]] const ImVec2 changesAt = ImGui::GetCursorScreenPos(), changesSize = ImGui::GetContentRegionAvail();
            stage::plan("plan", plan);
            RSR_TUT_TARGET_RECT("converter.changes", changesAt, ImVec2(changesAt.x + changesSize.x, changesAt.y + changesSize.y));
        }
        else
        {
            if (bench.button("save", "Save..."))
                saveLog();
            if (bench.button("clear", "Clear"))
                clearLog();
            if (bench.button("cancel", "Cancel job", busy))
                models_cancel(s);
            bench.body();
            stage::ink_begin("job-log", {}, ImGuiWindowFlags_HorizontalScrollbar);
            [[maybe_unused]] const ImVec2 statusAt = ImGui::GetCursorScreenPos();
            job_status_row(s);
            RSR_TUT_TARGET_RECT("converter.status", statusAt, ImVec2(statusAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
            results(s);
            ImGui::BeginChild("log-space", {0, std::max(ImGui::GetContentRegionAvail().y, 260 * ui::met().scale)});
            ui::job_log::draw("lane-log", &report_log_text(), {stage::kInkPlate, stage::kText, stage::kDim});
            ImGui::EndChild();
            RSR_TUT_TARGET_WINDOW("converter.panel.log");
            stage::ink_end();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    // ---------------------------------------------------------------- settings
    stage::pages_begin("catalog-props", &catalogTab,
                       {"Essentials", cache.advanced ? "Options " + std::to_string(cache.advanced) : "Options", "Command line"},
                       size.props, size.height);
    const auto note = [&](const char *text) {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    };
    const auto command = [&] {
        [[maybe_unused]] const ImVec2 commandAt = ImGui::GetCursorScreenPos();
        stage::heading("Command line", "Same job, as text");
        ImGui::PushStyleColor(ImGuiCol_ChildBg, stage::kInkPlate);
        ImGui::BeginChild("command", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        ui::push_font_mono();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(cache.command.c_str());
        ImGui::PopTextWrapPos();
        ui::pop_font();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        RSR_TUT_TARGET_RECT("converter.command", commandAt, ImVec2(commandAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        ImGui::Dummy({0, 2 * m.scale});
    };
    if (catalogTab == 0)
    {
        if (entry)
        {
            stage::Sheet sheet;
            sheet.name = entry->name;
            sheet.tip = asset->path;
            static const char *const states[] = {"ready to convert", "queued", "converting", "converted", "failed", "cancelled"};
            sheet.status = (entry->format.empty() ? entry->ext : std::string("Model")) + ", " +
                           states[std::clamp(prepared_state(*asset), 0, int(std::size(states)) - 1)];
            sheet.blocked = asset->state == 4;
            sheet.removable = !busy;
            sheet.remove_tip = "Remove from the list";
            if (facts)
                sheet.cells = {{stage::grouped(facts->bones), "Bones"},
                               {stage::grouped(facts->materials), "Materials"},
                               {stage::grouped(facts->skins), "Skins"},
                               {stage::grouped(facts->bodygroups), "Bodygroups"}};
            const auto from = path_text(path_utf8(asset->path).parent_path());
            sheet.rows.push_back({"From", from, "", from});
            if (asset->state == 3 && !asset->output.empty())
                sheet.rows.push_back({"Made", asset->output, "", asset->output});
            if (stage::sheet("asset", sheet) == stage::kSheetRemove && !busy)
            {
                prepared_remove_selected(s);
                asset = nullptr;
                entry = nullptr;
            }
        }
        if (actions.Size() > 1)
        {
            stage::heading("Operation");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##operation", action_name(action).c_str()))
            {
                std::string category;
                for (unsigned index = 0; index < actions.Size(); ++index)
                {
                    if (const auto c = action_group(actions[index]); c != category)
                    {
                        category = c;
                        ImGui::TextDisabled("%s", category.c_str());
                    }
                    ImGui::PushID(int(index));
                    if (ImGui::Selectable(action_name(actions[index]).c_str(), s.action == int(index)))
                        select_action(s, index);
                    tip(str(actions[index], "description").c_str());
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        const V *groups = sections ? report_view::find({"models", "essentials"}) : nullptr;
        if (groups && groups->IsArray())
            for (const auto &part : groups->GetArray())
            {
                bool titled = false;
                for (auto &f : fields.GetArray())
                {
                    bool listed = part.HasMember("section") && field_is(f, "section", field_text(part, "section"));
                    if (part.HasMember("fields") && part["fields"].IsArray())
                        for (const auto &name : part["fields"].GetArray())
                            listed |= name.IsString() && field_is(f, "key", name.GetString());
                    if (!listed)
                        continue;
                    if (!titled)
                        stage::heading(field_text(part, "title"));
                    titled = true;
                    models_field(s, f);
                }
            }
        else
        {
            stage::heading("Inputs and output");
            for (auto &f : fields.GetArray())
                if (primary_field(f))
                    models_field(s, f);
            if (!str(action, "description").empty())
                rsr::ui::hint(str(action, "description").c_str());
        }
        if (catalogHint)
            ui::hint_box(catalogHint, ui::Tone::Accent, ui::Icon::Info);
        command();
        [[maybe_unused]] const ImVec2 shortcutsAt = ImGui::GetCursorScreenPos();
        const int pressed = stage::button_row("shortcuts", {{"Copy command line"}, {"Extra flags..."}});
        if (pressed == 0)
            ImGui::SetClipboardText(cache.command.c_str());
        if (pressed == 1)
            catalogTab = 2;
        RSR_TUT_TARGET_RECT("converter.shortcuts", shortcutsAt, ImVec2(shortcutsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    }
    else if (catalogTab == 1)
    {
        int count = 0;
        if (sections)
            for (auto &section : action["field_sections"].GetArray())
            {
                const char *name = field_text(section, "label");
                const bool primary = !std::strcmp(name, "Inputs and output");
                int inside = 0;
                for (auto &f : fields.GetArray())
                    inside += field_is(f, "section", name);
                if (!inside || primary)
                    continue;
                count += inside;
                if (expandAll || g_modelsTutorialSection == name)
                {
                    ImGui::GetStateStorage()->SetBool(ImGui::GetID(name), true);
                    if (!expandAll)
                        g_modelsTutorialSection.clear();
                }
                if (!ui::section_header(name, inside, false))
                    continue;
                if (const char *about = field_text(section, "description"); *about)
                {
                    rsr::ui::hint(about);
                    ImGui::Dummy({0, m.space_xs});
                }
                for (auto &f : fields.GetArray())
                    if (field_is(f, "section", name))
                        models_field(s, f);
            }
        else
            for (auto &f : fields.GetArray())
                if (!primary_field(f))
                    models_field(s, f), ++count;
        if (!count)
            note("This operation has no further options.");
        else if (catalogHint)
            ui::hint_box(catalogHint, ui::Tone::Accent, ui::Icon::Info);
    }
    else
    {
        command();
        if (stage::button_row("copy", {{"Copy command line"}}) == 0)
            ImGui::SetClipboardText(cache.command.c_str());
        stage::heading("Extra flags");
        note("Added to the end of the command line.");
        ImGui::InputTextMultiline("##extra-arguments", &s.extra, {-1, 90 * m.scale});
        RSR_TUT_TARGET("converter.extra_arguments");
    }
    RSR_TUT_STATE("converter.physics_open", catalogTab == 1 && ImGui::GetStateStorage()->GetBool(ImGui::GetID("Physics & collision")));
    RSR_TUT_TARGET_WINDOW("converter.panel.props");
    stage::pages_end();
    ImGui::PopStyleVar();
}
/* RePort Models lane entry (P2): header, prepared list, picture with the gate, plan and settings. */
void report_models_lane(State &s)
{
    const int tool = catalog_tool_index(s, "models");
    if (tool < 0)
    {
        ImGui::TextWrapped("Model conversion could not start: part of RUT is missing. Install RUT again.");
        return;
    }
    s.tool = tool;
    auto &rows = s.prepared[ModelsPage];
    auto field = [&](const char *name) -> std::string * {
        const auto &actions = s.catalog["tools"][s.tool]["actions"];
        if (s.action < 0 || s.action >= int(actions.Size()))
            return nullptr;
        for (auto &f : actions[s.action]["fields"].GetArray())
            if (str(f, "key") == name)
                return &value(s, f);
        return nullptr;
    };
    auto practiceFile = [](const std::string &text, std::string_view file) {
        const auto path = path_utf8(text);
        return path_text(path.filename()) == file && ui::tutorial::in_workspace(path);
    };
    auto rowState = [&](std::string_view file) {
        for (const auto &row : rows)
            if (practiceFile(row.path, file))
                return row.state;
        return -1;
    };
    auto sourceIs = [&](std::string_view file) {
        const auto *source = field("source");
        return source && practiceFile(*source, file);
    };
    if (const char *arg = RSR_TUT_REQUEST("converter.list"))
    {
        std::map<std::string, std::string> fields;
        if (s.action >= 0 && s.action < int(s.catalog["tools"][s.tool]["actions"].Size()))
            for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
                fields[key(s, f)] = value(s, f);
        ui::tutorial::on_exit([rows = rows, fields, selection = s.preparedSelection[ModelsPage]] {
            auto &s = state();
            s.prepared[ModelsPage] = rows;
            s.preparedSelection[ModelsPage] = selection;
            s.dropped[ModelsPage].clear();
            for (const auto &[key, text] : fields)
                s.values[key] = text;
        });
        const std::string_view request(arg);
        const auto crate = path_text(ui::tutorial::example("converter/models/crate.mdl"), false);
        const auto barrel = path_text(ui::tutorial::example("converter/models/barrel.mdl"), false);
        auto clear = [&] {
            rows.clear();
            s.preparedSelection[ModelsPage] = -1;
            if (auto *source = field("source"))
                source->clear();
        };
        if (s.running || !s.queue.empty())
        {
            // never touch a list that a real job is working on
        }
        else if (request == "empty")
            clear();
        else if (request == "crate")
        {
            clear();
            stage_asset(s, path_text(ui::tutorial::example("converter/tutorial_crate.mdl"), false), true);
        }
        else if (request == "folder")
        {
            clear();
            s.dropped[ModelsPage] = {path_text(ui::tutorial::example("converter/models"), false)};
        }
        else if (request == "saved")
        {
            clear();
            s.dropped[ModelsPage] = {path_text(ui::tutorial::example("converter/tutorial_list.json"), false)};
        }
        else if (request == "broken")
        {
            clear();
            stage_asset(s, path_text(ui::tutorial::example("converter/broken/broken_model.mdl"), false), true);
        }
        else if (request == "again")
        {
            for (size_t i = 0; i < rows.size(); ++i)
                if (practiceFile(rows[i].path, "crate.mdl"))
                {
                    s.preparedSelection[ModelsPage] = int(i);
                    prepared_again(s);
                }
        }
        else
        {
            clear();
            stage_asset(s, barrel, false);
            stage_asset(s, crate, true);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("converter.set"))
    {
        std::map<std::string, std::string> before;
        for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
            before[key(s, f)] = value(s, f);
        const auto listFolder = "manifest/output/" + std::to_string(ModelsPage);
        before[listFolder] = s.values[listFolder];
        ui::tutorial::on_exit([before] {
            for (const auto &[key, text] : before)
                state().values[key] = text;
        });
        const std::string_view request(arg);
        if (request == "list_folder")
            s.values[listFolder] = path_text(ui::tutorial::workspace() / "converter" / "output", false);
        else if (request == "output")
        {
            if (auto *output = field("output"))
                *output = path_text(ui::tutorial::workspace() / "converter" / "output", false);
        }
        else if (const auto slash = request.find('/'); slash != std::string_view::npos)
            if (auto *text = field(std::string(request.substr(0, slash)).c_str()))
                *text = request.substr(slash + 1);
    }
    // A run counts when the practice model was the source when it ended.
    static size_t runsSeen = s.completed.load();
    if (const size_t runs = s.completed.load(); runs != runsSeen)
    {
        runsSeen = runs;
        if (sourceIs("tutorial_crate.mdl"))
            RSR_TUT_EVENT("converter.run_finished");
    }
    auto physicsOmitted = [&](bool omitted) {
        const auto *text = field("omit_physics");
        return text && (*text == "true") == omitted;
    };
    auto outputReady = [&] {
        const auto *text = field("output");
        return text && !text->empty() && ui::tutorial::in_workspace(path_utf8(*text));
    };
    auto listReady = [&] {
        const auto it = s.values.find("manifest/output/" + std::to_string(ModelsPage));
        return it != s.values.end() && !it->second.empty() && ui::tutorial::in_workspace(path_utf8(it->second));
    };
    RSR_TUT_STATE("converter.idle", !s.running && s.queue.empty());
    RSR_TUT_STATE("converter.crate_listed", rowState("tutorial_crate.mdl") >= 0);
    RSR_TUT_STATE("converter.crate_source", sourceIs("tutorial_crate.mdl"));
    RSR_TUT_STATE("converter.models_listed", rowState("crate.mdl") >= 0 && rowState("barrel.mdl") >= 0);
    RSR_TUT_STATE("converter.readme_listed", rowState("readme.txt") >= 0);
    RSR_TUT_STATE("converter.readme_removed", rowState("crate.mdl") >= 0 && rowState("readme.txt") < 0);
    RSR_TUT_STATE("converter.barrel_source", sourceIs("barrel.mdl"));
    RSR_TUT_STATE("converter.finished_model", rowState("crate.mdl") == 3);
    RSR_TUT_STATE("converter.crate_prepared", rowState("crate.mdl") == 0);
    RSR_TUT_STATE("converter.list_ready", rowState("crate.mdl") >= 0 && rowState("barrel.mdl") >= 0 && listReady());
    RSR_TUT_STATE("converter.list_finished", rowState("crate.mdl") == 3 && rowState("barrel.mdl") == 3);
    RSR_TUT_STATE("converter.broken_listed", rowState("broken_model.mdl") >= 0);
    RSR_TUT_STATE("converter.broken_ready", rowState("broken_model.mdl") >= 0 && listReady());
    RSR_TUT_STATE("converter.broken_failed", rowState("broken_model.mdl") == 4);
    RSR_TUT_STATE("converter.practice_ready", sourceIs("tutorial_crate.mdl") && outputReady());
    RSR_TUT_STATE("converter.log_open", catalogShowLog);
    RSR_TUT_STATE("converter.tab_essentials", catalogTab == 0);
    RSR_TUT_STATE("converter.tab_options", catalogTab == 1);
    RSR_TUT_STATE("converter.tab_command", catalogTab == 2);
    RSR_TUT_STATE("converter.physics_omitted", physicsOmitted(true));
    RSR_TUT_STATE("converter.physics_kept", physicsOmitted(false));
    models_page(s);
}
