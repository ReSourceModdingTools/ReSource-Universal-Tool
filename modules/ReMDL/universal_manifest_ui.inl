// Shared staging list for native conversion workspaces. No conversion starts on drop.
/* Pages with a staging list and the catalog field (of the page's catalog group, page_catalog_tool) that receives
   a staged path. Merge 2026-12-19: shader and material conversion stage in their RePort lanes; the designers
   (ShadersPage, MaterialsPage) take drops through shader_designer_drop and material_designer_drop. */
struct PreparedPage
{
    int page;
    const char *field;
};
constexpr PreparedPage kPreparedPages[] = {
    {StudioPage, "input"},         {ModelsPage, "source"},          {NativeRuiPage, "path"},
    {BuffersPage, "buffer"},       {ReportShadersPage, "shader"},   {ReportMaterialsPage, "source"},
};
bool manifest_page(int page)
{
    for (const auto &entry : kPreparedPages)
        if (entry.page == page)
            return true;
    return false;
}
// Catalog field that receives a staged asset path on each manifest page.
const char *prepared_primary_field(int page)
{
    for (const auto &entry : kPreparedPages)
        if (entry.page == page)
            return entry.field;
    return "path";
}
/* Staging manifests saved before the merge name the old converter workspaces; they open in the RePort lanes
   that now host those conversions. */
int prepared_manifest_page(int saved)
{
    return saved == ShadersPage ? int(ReportShadersPage) : saved == MaterialsPage ? int(ReportMaterialsPage) : saved;
}
bool action_has_field(const V &action, const char *field)
{
    if (!action.HasMember("fields") || !action["fields"].IsArray())
        return false;
    for (auto &f : action["fields"].GetArray())
        if (str(f, "key") == field)
            return true;
    return false;
}
// The operation of the current page that takes a staged path: the chosen one when it can, else the first that does.
int prepared_action(State &s, const std::string &path)
{
    const int tool = page_tool_index(s, s.page);
    if (!manifest_page(s.page) || tool < 0)
        return -1;
    const auto &actions = s.catalog["tools"][tool]["actions"];
    if (!actions.IsArray() || actions.Empty())
        return -1;
    int action = s.tool != tool || s.action < 0 || s.action >= int(actions.Size()) ? 0 : s.action;
    if (s.page == NativeRuiPage)
        for (unsigned i = 0; i < actions.Size(); ++i)
            if (str(actions[i], "id") ==
                (lower(path_text(path_utf8(path).extension())) == ".rpak" ? "decompile" : "recompile"))
                action = int(i);
    const char *field = prepared_primary_field(s.page);
    if (!action_has_field(actions[action], field))
        for (unsigned i = 0; i < actions.Size(); ++i)
            if (action_has_field(actions[i], field))
                return int(i);
    return action;
}
void apply_prepared_asset(State &s, const std::string &path)
{
    const int chosen = prepared_action(s, path);
    if (chosen < 0)
        return;
    s.tool = page_tool_index(s, s.page);
    s.action = chosen;
    auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
    if (s.page == NativeRuiPage)
        s.values["rui/native/@prepared-operation"] = str(action, "id");
    for (auto &f : action["fields"].GetArray())
        if (str(f, "key") == prepared_primary_field(s.page))
            value(s, f) = path;
}
// The options a staged path converts with now, as text to compare. Where it writes and how many cores it uses change
// nothing in the result. files: files the options name.
std::string prepared_options(State &s, const std::string &path, std::vector<fs::path> *files = nullptr)
{
    const int chosen = prepared_action(s, path);
    if (chosen < 0)
        return {};
    const int tool = s.tool, previous = s.action;
    s.tool = page_tool_index(s, s.page);
    s.action = chosen;
    auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
    std::string text = str(action, "id") + "\n";
    for (auto &f : action["fields"].GetArray())
    {
        const auto name = str(f, "key");
        if (name == prepared_primary_field(s.page) || name == "output" || name == "out" || name == "workers" ||
            name == "jobs" || name == "executor")
            continue;
        const auto &entry = value(s, f);
        if (entry.empty())
            continue;
        text += name + "=" + entry + "\n";
        std::error_code ec;
        if (files && fs::is_regular_file(path_utf8(entry), ec))
            files->push_back(path_utf8(entry));
    }
    s.tool = tool;
    s.action = previous;
    return text;
}
prepared_record::Record prepared_record_of(State &s, const std::string &path)
{
    std::vector<fs::path> files;
    auto options = prepared_options(s, path, &files);
    return prepared_record::make(path_utf8(path), std::move(options), files);
}
void prepared_check(State &s, State::PreparedAsset &row)
{
    if (row.state != job_queue::Converted)
    {
        row.stale = false;
        return;
    }
    const auto options = prepared_options(s, row.path);
    // A tool that did not say where it wrote leaves only the source and the options to compare.
    row.stale = row.output.empty() ? !prepared_record::unchanged(row.made, options)
                                   : !prepared_record::holds(row.made, options, path_utf8(row.output));
}
// What a row counts as: a finished one whose output, source or options changed is ready to convert again.
int prepared_state(const State::PreparedAsset &row)
{
    return row.stale ? int(job_queue::Ready) : row.state;
}
// Keeps the finished rows of the shown list true: 1 row each frame, so a long list costs a frame nothing.
void prepared_watch(State &s)
{
    static size_t next = 0;
    auto &rows = s.prepared[s.page];
    if (rows.empty())
        return;
    next = (next + 1) % rows.size();
    prepared_check(s, rows[next]);
}
void clear_prepared_input(State &s)
{
    const int tool = page_tool_index(s, s.page);
    if (!manifest_page(s.page) || tool < 0 || s.tool != tool || s.action < 0 ||
        s.action >= catalog_action_count(s, tool))
        return;
    const char *primary = prepared_primary_field(s.page);
    for (auto &field : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
        if (str(field, "key") == primary)
            value(s, field).clear();
}
void stage_asset(State &s, const std::string &input, bool select)
{
    auto path = fs::absolute(path_utf8(input)).lexically_normal();
    std::error_code error;
    if (!fs::is_regular_file(path, error))
        return;
    auto text = path_text(path, false);
    auto &rows = s.prepared[s.page];
    auto found = std::find_if(rows.begin(), rows.end(),
                              [&](const auto &row) { return !_stricmp(row.path.c_str(), text.c_str()); });
    if (found == rows.end())
    {
        rows.push_back({text, s.nextPreparedId++, 0});
        found = rows.end() - 1;
    }
    if (select)
    {
        s.preparedSelection[s.page] = int(found - rows.begin());
        apply_prepared_asset(s, found->path);
    }
}
void process_conversion_drops(State &s)
{
    if (s.page == PortingPage || s.page == ProjectPage)
        return; // Porting's original inspector consumes these into its own asset list.
    auto &pending = s.dropped[s.page];
    if (pending.empty())
        return;
    if (s.page == PackingPage && !PackingOriginal::initialized)
        return;
    if (s.running)
        return;
    std::vector<std::string> roots;
    roots.swap(pending);
    std::vector<std::string> files;
    std::map<std::string, State::PreparedAsset> finished; // converted rows of a saved list, by source
    for (auto &text : roots)
    {
        auto path = path_utf8(text);
        std::error_code ec;
        if (fs::is_directory(path, ec))
        {
            for (fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
                 it != end && !ec; it.increment(ec))
            {
                // Own error code: one unreadable entry must not end the whole folder scan.
                std::error_code entry;
                if (it->is_regular_file(entry))
                    files.push_back(path_text(it->path(), false));
            }
        }
        else if (fs::is_regular_file(path, ec))
            files.push_back(text);
    }
    if (manifest_page(s.page) && files.size() == 1 && lower(path_text(path_utf8(files[0]).extension())) == ".json")
    {
        J saved;
        saved.Parse(read(path_utf8(files[0])).c_str());
        if (!saved.HasParseError() && str(saved, "schema") == "resource-conversion-manifest-v1")
        {
            if (!saved.HasMember("workspace") || !saved["workspace"].IsInt() ||
                prepared_manifest_page(saved["workspace"].GetInt()) != s.page)
                throw Error("This list was saved in another part of RePort. Open it there.");
            if (!saved.HasMember("assets") || !saved["assets"].IsArray())
                throw Error("This saved list is damaged, so it cannot be opened. Add the files again.");
            files.clear();
            for (auto &item : saved["assets"].GetArray())
            {
                auto source = str(item, "source");
                if (source.empty())
                    continue;
                files.push_back(source);
                if (flag(item, "converted") && !str(item, "output").empty())
                {
                    State::PreparedAsset row;
                    row.output = str(item, "output");
                    row.made = prepared_record::load(item, path_utf8);
                    finished.emplace(lower(path_text(fs::absolute(path_utf8(source)).lexically_normal(), false)),
                                     std::move(row));
                }
            }
        }
    }
    if (s.page == PackingPage)
    {
        PackingOriginal::run("add", files);
        return;
    }
    if (s.page == AtlasPage)
    {
        std::vector<fs::path> paths;
        for (auto &f : files)
            paths.push_back(path_utf8(f));
        AtlasWorkspace::add(std::move(paths));
        return;
    }
    if (s.page == RuiEditorPage)
    {
        if (files.size() != 1)
            throw Error("Drop 1 file at a time: an RPAK, a JSON project or a RUI layout export.");
        const auto extension = lower(path_text(path_utf8(files.front()).extension()));
        if (extension == ".rpak")
        {
            s.values["rui/decompile/path"] = files.front();
            s.values["rui/native/@prepared-operation"] = "decompile";
        }
        else if (extension == ".json")
            s.values["rui/native/@dropped-project"] = files.front();
        else if (extension == ".cpp" || extension == ".txt")
            s.values["rui/native/@dropped-layout"] = files.front();
        else if (is_rui_image_file(extension))
            s.values["rui/native/@dropped-image"] = files.front();
        else
            throw Error("ReInterface cannot open this file. Drop an image, an RPAK, a JSON project or a layout "
                        "export from RSX (.cpp or .txt).");
        return;
    }
    /* Designers take their own drops (designs, references, HLSL, textures, materials). */
    if (s.page == ShadersPage)
    {
        shader_designer_drop(s, files);
        return;
    }
    if (s.page == MaterialsPage)
    {
        material_designer_drop(s, files);
        return;
    }
    if (s.page == BuffersPage)
    {
        // A dropped shader set (.msw) is the Uber tool's Shader input, not a buffer; buffers stage as before.
        std::vector<std::string> buffers;
        for (auto &file : files)
            if (const int tool = page_tool_index(s, s.page);
                tool >= 0 && lower(path_text(path_utf8(file).extension())) == ".msw")
            {
                s.tool = tool;
                s.action = 0;
                shader_value(s, "shader") = file;
            }
            else
                buffers.push_back(file);
        files.swap(buffers);
    }
    if (manifest_page(s.page))
    {
        // The first file is selected; a --ui-capture RUT_CAPTURE_SELECT picks the first file whose name matches.
        size_t chosen = 0;
        if (auto &wanted = capture_select(); !wanted.empty())
        {
            for (size_t i = 0; i < files.size(); ++i)
                if (queue_icontains(path_text(path_utf8(files[i]).filename(), false), wanted.c_str()))
                {
                    chosen = i;
                    break;
                }
            wanted.clear();
        }
        for (size_t i = 0; i < files.size(); ++i)
            stage_asset(s, files[i], i == chosen);
        for (auto &row : s.prepared[s.page])
            if (auto it = finished.find(lower(row.path)); it != finished.end() && row.state == job_queue::Ready)
            {
                row.state = job_queue::Converted;
                row.output = it->second.output;
                row.made = it->second.made;
                prepared_check(s, row);
            }
    }
}
void run_prepared_batch(State &s)
{
    const auto savedValues = s.values;
    const int savedAction = s.action, savedTool = s.tool;
    try
    {
        auto &rows = s.prepared[s.page];
        if (rows.empty())
            throw Error("The list is empty. Add files first.");
        for (auto &row : rows)
            prepared_check(s, row);
        const auto pendingCount = std::count_if(rows.begin(), rows.end(), [](const auto &row) {
            return prepared_state(row) != job_queue::Converted;
        });
        auto base = s.values["manifest/output/" + std::to_string(s.page)];
        if (base.empty())
            base = path_text(rsr::workspace_root() / "projects" / "converted", false);
        auto outputRoot = fs::absolute(path_utf8(base)) /
                          ("batch-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        J plan;
        plan.SetObject();
        auto &allocator = plan.GetAllocator();
        plan.AddMember("schema", V("resource-conversion-batch-v1", allocator), allocator);
        auto rootText = path_text(outputRoot, false);
        plan.AddMember("output_root", V(rootText.c_str(), allocator), allocator);
        V jobs(rapidjson::kArrayType);
        for (auto &row : rows)
        {
            if (prepared_state(row) == job_queue::Converted)
                continue;
            s.values = savedValues;
            s.action = savedAction;
            s.tool = savedTool;
            apply_prepared_asset(s, row.path);
            row.made = prepared_record_of(s, row.path);
            auto destination = outputRoot / ("asset-" + std::to_string(row.id));
            auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
            const bool fileOutput =
                s.page == BuffersPage || (s.page == NativeRuiPage && str(action, "id") == "recompile");
            if (fileOutput)
                destination /= s.page == BuffersPage ? "converted.uber" : "converted.rpak";
            for (auto &field : action["fields"].GetArray())
            {
                const auto name = str(field, "key");
                if (name == "output" || name == "out")
                    value(s, field) = path_text(destination, false);
                if (name == "target" && s.page == StudioPage && value(s, field).empty())
                    value(s, field) = str(field, "defaultTarget");
                if (name == "workers")
                    value(s, field) = pendingCount > 1 ? "1" : "auto";
                // A lone asset gets every logical core; batches parallelize across assets instead.
                if (name == "jobs" && (pendingCount > 1 || value(s, field).empty()))
                    value(s, field) =
                        pendingCount > 1 ? "1" : std::to_string(std::max(1u, std::thread::hardware_concurrency()));
                if (name == "executor")
                    value(s, field) = pendingCount > 1 ? "serial" : "process";
            }
            std::vector<std::string> args;
            if (s.page == StudioPage)
            {
                const auto command = str(action, "id");
                const StudioProfileUi *profile = nullptr;
                for (auto &candidate : studioProfilesUi)
                    if (command == candidate.command)
                        profile = &candidate;
                if (!profile)
                    throw Error("No command is chosen. Pick 1 in ReMDL first.");
                s.values["studio/shared/@cli"].clear();
                s.values["studio/shared/@working"].clear();
                args = studio_ui_invocation(s, *profile, action);
            }
            else
                args = arguments(s);
            for (const auto &arg : args)
                if (arg == "--plan" || arg == "--validate" || arg.starts_with("--inspect") || arg == "inspect" ||
                    arg == "jobs" || arg == "validate-batch")
                    throw Error("The chosen command only checks files and writes none. Pick 1 that converts.");
            V job(rapidjson::kObjectType);
            job.AddMember("id", row.id, allocator);
            job.AddMember("page", s.page, allocator);
            job.AddMember("source", V(row.path.c_str(), allocator), allocator);
            auto out = path_text(destination, false);
            row.output = out;
            job.AddMember("output", V(out.c_str(), allocator), allocator);
            job.AddMember("output_kind", V(fileOutput ? "file" : "directory", allocator), allocator);
            V argv(rapidjson::kArrayType);
            for (auto &arg : args)
                argv.PushBack(V(arg.c_str(), allocator), allocator);
            job.AddMember("args", argv, allocator);
            jobs.PushBack(job, allocator);
        }
        if (jobs.Empty())
            throw Error("Everything in the list is converted. To do 1 again, right-click it and choose Convert again.");
        plan.AddMember("jobs", jobs, allocator);
        auto path = rsr::workspace_root() / "projects" / ("conversion-batch-" + std::to_string(GetTickCount64()) + ".json");
        write(path, json(plan));
        auto workers = savedValues.contains("manifest/workers") ? savedValues.at("manifest/workers") : "auto";
        if (workers.empty())
            workers = "auto";
        s.values = savedValues;
        s.action = savedAction;
        s.tool = savedTool;
        enqueue(s, {"conversion-batch", "--manifest", path_text(path, false), "--workers", workers});
        auto &job = s.queue.back(); // the batch owns every row it converts
        job.preparedPage = s.page;
        for (auto &row : rows)
            if (prepared_state(row) != job_queue::Converted)
            {
                job.preparedRows.push_back(row.id);
                row.stale = false;
            }
        job_queue::mark(s, job, job_queue::Queued);
    }
    catch (...)
    {
        s.values = savedValues;
        s.action = savedAction;
        s.tool = savedTool;
        throw;
    }
}
/* ui3 M3: the prepared sidebar uses the RePort queue pattern (filter and count chips, Needs attention
   then Ready, thumbnail rows, permanent drop zone). Its batch actions live in one menu that the catalog
   header can reuse (prepared_menu_items) and in the command palette (context "prepared"). */
void prepared_add_files(State &s)
{
    auto files = porting_pick_files();
    for (size_t i = 0; i < files.size(); ++i)
        stage_asset(s, files[i], i == 0);
}
void prepared_add_folder(State &s)
{
    auto path = pick(true);
    if (!path.empty())
        s.dropped[s.page].push_back(path);
}
void prepared_remove_selected(State &s)
{
    auto &rows = s.prepared[s.page];
    auto index = s.preparedSelection[s.page];
    if (index >= 0 && index < int(rows.size()))
    {
        rows.erase(rows.begin() + index);
        clear_prepared_input(s);
    }
    s.preparedSelection[s.page] = -1;
}
void prepared_clear(State &s)
{
    s.prepared[s.page].clear();
    clear_prepared_input(s);
    s.preparedSelection[s.page] = -1;
}
void prepared_again(State &s)
{
    auto &rows = s.prepared[s.page];
    auto selected = s.preparedSelection[s.page];
    if (selected >= 0 && selected < int(rows.size()))
        rows[selected].state = job_queue::Ready, rows[selected].stale = false;
}
void prepared_save(State &s)
{
    auto &rows = s.prepared[s.page];
    auto path = pick(false, true);
    if (path.empty())
        return;
    J doc;
    doc.SetObject();
    auto &a = doc.GetAllocator();
    doc.AddMember("schema", V("resource-conversion-manifest-v1", a), a);
    doc.AddMember("workspace", s.page, a);
    V items(rapidjson::kArrayType);
    for (const auto &row : rows)
    {
        V item(rapidjson::kObjectType);
        item.AddMember("source", V(row.path.c_str(), a), a);
        item.AddMember("converted", row.state == job_queue::Converted, a);
        item.AddMember("output", V(row.output.c_str(), a), a);
        if (row.state == job_queue::Converted)
            prepared_record::save(row.made, item, a, [](const fs::path &path) { return path_text(path, false); });
        items.PushBack(item, a);
    }
    doc.AddMember("assets", items, a);
    auto file = path_utf8(path);
    if (!file.has_extension())
        file += ".json"; // Drop detection recognizes saved manifests by their .json extension.
    write(file, json(doc));
}
void prepared_convert(State &s)
{
    try
    {
        run_prepared_batch(s);
        s.error.clear();
    }
    catch (const std::exception &error)
    {
        s.error = error.what();
    }
}
void prepared_cancel(State &s)
{
    cancel_jobs(s, s.page);
}
bool prepared_busy(const State &s)
{
    return jobs_active(s, s.page);
}
/* Menu items for the catalog header's Queue menu and the sidebar's batch menu. */
void prepared_menu_items(State &s)
{
    if (!manifest_page(s.page))
        return;
    auto &rows = s.prepared[s.page];
    const bool busy = prepared_busy(s);
    const int sel = s.preparedSelection[s.page];
    const bool hasSel = sel >= 0 && sel < int(rows.size());
    if (ImGui::MenuItem("Add files...", nullptr, false, !busy))
        prepared_add_files(s);
    if (ImGui::MenuItem("Add folder...", nullptr, false, !busy))
        prepared_add_folder(s);
    if (ImGui::MenuItem("Remove selected", "Del", false, !busy && hasSel))
        prepared_remove_selected(s);
    if (ImGui::MenuItem("Clear list", nullptr, false, !busy && !rows.empty()))
        prepared_clear(s);
    if (ImGui::MenuItem("Convert again", nullptr, false, !busy && hasSel))
        prepared_again(s);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Marks it as not converted yet. Convert all then makes it once more");
    if (ImGui::MenuItem("Save list...", nullptr, false, !rows.empty()))
        prepared_save(s);
    RSR_TUT_TARGET("converter.prepared.save");
    if (ImGui::MenuItem("Convert all", nullptr, false, !busy && !rows.empty()))
        prepared_convert(s);
    if (ImGui::MenuItem("Stop", nullptr, false, busy))
        prepared_cancel(s);
}
void prepared_register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = ::rsr::ui::palette;
    struct Def
    {
        const char *id;
        const char *label;
        const char *keywords;
        void (*run)(State &);
        ui::Icon icon;
    };
    static const Def defs[] = {
        {"prepared.add-files", "Add files to the list", "stage queue import", &prepared_add_files, ui::Icon::Plus},
        {"prepared.add-folder", "Add folder to the list", "stage queue import directory", &prepared_add_folder,
         ui::Icon::Folder},
        {"prepared.remove", "Remove selected from the list", "delete", &prepared_remove_selected, ui::Icon::Trash},
        {"prepared.clear", "Clear list", "empty reset", &prepared_clear, ui::Icon::Close},
        {"prepared.again", "Convert selected again", "reset state retry", &prepared_again, ui::Icon::Refresh},
        {"prepared.save", "Save conversion list", "manifest export json", &prepared_save, ui::Icon::Download},
        {"prepared.convert", "Convert all in the list", "batch run start", &prepared_convert, ui::Icon::Play},
        {"prepared.cancel", "Stop converting the list", "stop abort cancel batch", &prepared_cancel, ui::Icon::Stop},
    };
    for (const auto &def : defs)
    {
        pal::Entry e;
        e.id = def.id;
        e.label = def.label;
        e.group = "Prepared assets";
        e.keywords = def.keywords;
        e.context = "prepared";
        e.icon = def.icon;
        auto run = def.run;
        e.run = [run] {
            auto &s = state();
            if (!manifest_page(s.page))
                return;
            try
            {
                run(s);
            }
            catch (const std::exception &error)
            {
                s.error = error.what();
            }
        };
        e.enabled = [] {
            auto &s = state();
            return manifest_page(s.page);
        };
        pal::add(std::move(e));
    }
}
struct PreparedView
{
    std::vector<int> attention, ready;
    std::vector<std::string> names, exts;
    std::vector<ui::ThumbKey> thumbs;
    std::vector<unsigned char> thumbDone;
    int page = -1;
    size_t size = size_t(-1);
    unsigned long long idSum = 0, stateSum = 0;
    char filter[128]{}, builtFilter[128]{};
    int mode = 0, builtMode = -1, failed = 0;
    char convertLabel[48]{};
};
const char *prepared_state_label(int state)
{
    return state == 3   ? "Converted"
           : state == 4 ? "Failed"
           : state == 2 ? "Converting"
           : state == 1 ? "Queued"
           : state == 5 ? "Cancelled"
                        : "Prepared";
}
ui::Tone prepared_state_tone(int state)
{
    return state == 3                 ? ui::Tone::Ok
           : state == 4               ? ui::Tone::Err
           : state == 2 || state == 1 ? ui::Tone::Accent
                                      : ui::Tone::Dim;
}
void conversion_manifest(State &s)
{
    if (!manifest_page(s.page))
        return;
    // Picked files use the same staging list as dropped files.
    if (const int tool = page_tool_index(s, s.page);
        tool >= 0 && s.tool == tool && s.action >= 0 && s.action < catalog_action_count(s, tool))
    {
        const char *primary = prepared_primary_field(s.page);
        for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
            if (str(f, "key") == primary)
            {
                auto text = value(s, f);
                if (!text.empty())
                    stage_asset(s, text, false);
            }
    }
    ImGui::PushID(s.page);
    auto &rows = s.prepared[s.page];
    // Capture settings are fixed for the process; read them once instead of every frame.
    static const bool captureBatch = rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0) &&
                                     rsr::env_setting_w(L"RSR_GUI_CAPTURE_RUN_BATCH", nullptr, 0);
    if (captureBatch)
    {
        static bool started = false;
        if (!started && !rows.empty() && !s.running && s.queue.empty())
        {
            started = true;
            prepared_convert(s); // Reports errors in s.error instead of throwing out of the frame.
        }
    }
    prepared_watch(s);
    prepared_register_palette();
    ui::palette::set_context("prepared");
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const bool busy = prepared_busy(s);
    /* View cache: names, extensions and the filtered sections rebuild only when the list, states or filter change. */
    static PreparedView view;
    unsigned long long idSum = 0, stateSum = 0;
    for (const auto &row : rows)
    {
        idSum += row.id;
        stateSum = stateSum * 31 + unsigned(prepared_state(row));
    }
    if (view.page != s.page || view.size != rows.size() || view.idSum != idSum)
    {
        view.page = s.page;
        view.size = rows.size();
        view.idSum = idSum;
        view.stateSum = ~stateSum;
        view.names.clear();
        view.exts.clear();
        for (const auto &row : rows)
        {
            auto p = path_utf8(row.path);
            view.names.push_back(path_text(p.filename()));
            view.exts.push_back(lower(path_text(p.extension())));
        }
        view.thumbs.assign(rows.size(), 0);
        view.thumbDone.assign(rows.size(), 0);
    }
    if (view.stateSum != stateSum || view.builtMode != view.mode || std::strcmp(view.builtFilter, view.filter))
    {
        view.stateSum = stateSum;
        view.builtMode = view.mode;
        std::memcpy(view.builtFilter, view.filter, sizeof view.filter);
        view.attention.clear();
        view.ready.clear();
        view.failed = 0;
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const bool bad = rows[i].state == 4;
            view.failed += bad;
            if (view.mode == 1 && !bad)
                continue;
            if (!queue_icontains(view.names[i], view.filter))
                continue;
            (bad ? view.attention : view.ready).push_back(int(i));
        }
    }
    int pending = 0;
    for (const auto &row : rows)
        pending += prepared_state(row) != job_queue::Converted;
    std::snprintf(view.convertLabel, sizeof view.convertLabel, pending == 1 ? "Convert 1 asset" : "Convert %d assets",
                  pending);
    /* Title row: name, count, add files, add folder, batch menu. */
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, m.space_xs});
    {
        const float right = ImGui::GetContentRegionMax().x;
        ui::push_font_title();
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::AlignTextToFramePadding();
        brand_marker();
        ImGui::PushStyleColor(ImGuiCol_Text, t.text);
        ImGui::TextUnformatted("PREPARED");
        ImGui::PopStyleColor();
        ImGui::PopStyleColor();
        ui::pop_font();
        ImGui::SameLine(0, m.space_s);
        ui::count_badge(int(rows.size()));
        ImGui::SameLine(0, m.space_s);
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - 3 * m.icon_button - 2 * m.space_xs));
        ImGui::BeginDisabled(busy);
        if (ui::icon_button("manifest-files", ui::Icon::Plus, "Add files"))
            prepared_add_files(s);
        ImGui::SameLine(0, m.space_xs);
        if (ui::icon_button("manifest-folder", ui::Icon::Folder, "Add folder"))
            prepared_add_folder(s);
        ImGui::EndDisabled();
        ImGui::SameLine(0, m.space_xs);
        if (ui::icon_button("manifest-menu", ui::Icon::More, "More for this list"))
            ImGui::OpenPopup("prepared-menu");
        if (RSR_TUT_DO("converter.prepared.menu"))
            ImGui::OpenPopup("prepared-menu");
        if (ImGui::BeginPopup("prepared-menu"))
        {
            prepared_menu_items(s);
            ImGui::Dummy({0, m.space_s});
            brand_section("RESULTS OF THE LIST");
            auto &output = s.values["manifest/output/" + std::to_string(s.page)];
            ui::prop_label("Folder");
            ImGui::SetNextItemWidth(260 * m.scale);
            ImGui::InputTextWithHint("##batch-output", "projects/converted", &output);
            RSR_TUT_TARGET("converter.prepared.folder");
            ImGui::SameLine(0, m.space_s);
            if (rsr::browse_icon(true, "batch-output"))
            {
                auto path = pick(true);
                if (!path.empty())
                    output = path;
            }
            auto &workers = s.values["manifest/workers"];
            if (workers.empty())
                workers = "auto";
            ui::prop_label("CPU workers");
            ImGui::SetNextItemWidth(120 * m.scale);
            ImGui::InputText("##workers", &workers);
            RSR_TUT_TARGET("converter.prepared.workers");
            tip("How many files to convert at the same time. auto fits it to your cores and free memory.");
            ImGui::EndPopup();
        }
        RSR_TUT_STATE("converter.prepared.menu_shown", ImGui::IsPopupOpen("prepared-menu"));
    }
    queue_filter_bar("prepared-filter", view.filter, int(sizeof view.filter), &view.mode, int(rows.size()),
                     view.failed);
    RSR_TUT_STATE("converter.prepared.filter_barrel", view.filter[0] && queue_icontains("barrel", view.filter) && !queue_icontains("crate", view.filter));
    RSR_TUT_STATE("converter.prepared.filter_empty", !view.filter[0]);
    const float dropH = m.row_h * 1.5f, footH = m.button_h + m.space_s;
    ImGui::BeginChild("prepared-asset-list", {0, -(dropH + footH + m.space_s)}, 0);
    const bool listFocused = ImGui::IsWindowFocused();
    if (rows.empty())
    {
        ImGui::Dummy({0, m.space_s});
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("Drop files here, or click + to add some.");
        ImGui::PopStyleColor();
    }
    auto drawRows = [&](const std::vector<int> &list) {
        ImGuiListClipper clip;
        clip.Begin(int(list.size()));
        while (clip.Step())
            for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
            {
                const int i = list[n];
                auto &row = rows[i];
                ImGui::PushID(int(row.id));
                if (!view.thumbDone[i])
                {
                    view.thumbDone[i] = 1;
                    std::error_code ec;
                    if (queue_thumbable(view.exts[i]) && fs::is_regular_file(path_utf8(row.path), ec))
                        view.thumbs[i] = ui::thumb_key_file(path_utf8(row.path));
                }
                char subtitle[96];
                if (prepared_state(row) == job_queue::Ready)
                    std::snprintf(subtitle, sizeof subtitle, "%s", view.exts[i].c_str());
                else
                    std::snprintf(subtitle, sizeof subtitle, "%s   %s", view.exts[i].c_str(),
                                  prepared_state_label(prepared_state(row)));
                ui::ThumbRow r;
                r.title = view.names[i].c_str();
                r.subtitle = subtitle;
                r.icon = queue_icon("", view.exts[i]);
                r.selected = s.preparedSelection[s.page] == i;
                r.status = prepared_state_label(prepared_state(row));
                r.status_tone = prepared_state_tone(prepared_state(row));
                r.status_dot_only = true;
                if (view.thumbs[i])
                    ui::apply_thumb(r, ui::thumbnail(view.thumbs[i], [&] {
                                        ui::ThumbSource src;
                                        src.file = path_utf8(row.path);
                                        return src;
                                    }));
                ImGui::BeginDisabled(s.running);
                if (ui::thumb_row("##asset", r))
                {
                    s.preparedSelection[s.page] = i;
                    apply_prepared_asset(s, row.path);
                }
                ImGui::EndDisabled();
                RSR_TUT_CONTROL_N("converter.prepared.row.", view.names[i]);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s\n%s", row.path.c_str(),
                                      row.output.empty() ? "No output yet" : row.output.c_str());
                if (ImGui::BeginPopupContextItem("row-menu"))
                {
                    s.preparedSelection[s.page] = i;
                    if (ImGui::MenuItem("Remove", "Del", false, !busy))
                    {
                        prepared_remove_selected(s);
                        ImGui::EndPopup();
                        ImGui::PopID();
                        return;
                    }
                    if (ImGui::MenuItem("Convert again", nullptr, false, !busy))
                        prepared_again(s);
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
    };
    if (!view.attention.empty())
    {
        ImGui::Dummy({0, m.space_xs});
        queue_section_label("NEEDS ATTENTION");
        drawRows(view.attention);
    }
    if (!view.ready.empty() && view.size == rows.size())
    {
        ImGui::Dummy({0, m.space_s});
        if (!view.attention.empty())
            queue_section_label("READY");
        drawRows(view.ready);
    }
    RSR_TUT_TARGET_WINDOW("converter.prepared.list");
    ImGui::EndChild();
    if (listFocused && !busy && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        prepared_remove_selected(s);
    ui::drop_zone("prepared-drop", "Drop files or folders", {0, dropH});
    RSR_TUT_TARGET("converter.prepared.drop");
    if (ImGui::IsItemClicked() && !busy)
        prepared_add_files(s);
    /* Footer: the one primary action (Cancel batch while running).
       Batch output and CPU workers sit in the batch menu. */
    ImGui::Dummy({0, m.space_xs});
    if (busy)
    {
        if (ui::secondary_button("Stop", ui::Icon::Stop, {-1, 0}))
            prepared_cancel(s);
    }
    else
    {
        if (ui::primary_button(view.convertLabel, ui::Icon::Play, {-1, 0}, pending > 0))
            prepared_convert(s);
        RSR_TUT_TARGET("converter.prepared.convert");
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}
/* Headless page render for `ui-kit-self-test out.png` with RSR_UI_KIT_PAGE=prepared: the RePort Models
   lane with the files named by RUT_CAPTURE_OPEN, or the empty list. */
void prepared_ui_test_page(int, int frame)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = ModelsPage;
    if (frame == 0)
    {
        s.tool = catalog_tool_index(s, "models");
        s.action = 0;
        auto &rows = s.prepared[ModelsPage];
        rows.clear();
        s.preparedSelection[ModelsPage] = -1;
        report_capture_open(s, ModelsPage);
    }
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    report_ui(s);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (frame == 0)
    {
        total = worst = 0;
    }
    else if (frame >= 4)
    {
        total += ms;
        worst = std::max(worst, ms);
    }
    if (frame == 11)
        std::fprintf(stderr, "prepared page: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", total / 8, worst);
}
const bool preparedTestPageRegistered = (ui::register_test_page("prepared", &prepared_ui_test_page), true);
