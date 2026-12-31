// Project graph read/poll and ReEngineer, compiled as their own translation unit (was universal_project_ui.inl part 1).
#define RUT_UNIVERSAL_TU_REENGINEER
#include "app/universal_internal.hpp"
#include "app/universal_project_internal.hpp"
#include "foundation/game_session.hpp"
#include "foundation/spawn.hpp"
#include "engine/ui_thumbnails.hpp"
#include <unordered_map>
namespace rsr
{
namespace universal_internal
{
// Shared artifact graph UI. The Python backend owns validation, locking and
// producer lineage. A handoff is verified there before any tool is populated.
bool project_busy(const State &s)
{
    return s.running || !s.queue.empty() || s.researchBusy || AtlasWorkspace::busy() || PackingOriginal::worker;
}
/* The graph is read, parsed and validated off the UI thread (project_read_async); project_read stays for
   headless captures. */
struct ProjectGraphRead
{
    bool missing = false, unchanged = false;
    fs::file_time_type stamp{};
    J graph;
};
/* A project file is either a store manifest (graph in the SQLite database it names) or a legacy v1 graph
   document. Store graphs are materialized read-only by universal_project.py inspect (the store's owner);
   legacy documents are parsed as before. Both pass the same validation below. */
bool project_file_schema_ok(const V &doc)
{
    if (!doc.IsObject())
        return false;
    const auto schema = str(doc, "schema");
    return schema == "resource-project-v1" ||
           (schema == "resource-project-store-v1" && str(doc, "graph") == "resource-project-v1");
}
/* Change stamp: the newest write among the manifest, its database and the database WAL, because store commits
   change the database, not the manifest. */
fs::file_time_type project_file_stamp(const fs::path &path, std::error_code &ec)
{
    auto stamp = fs::last_write_time(path, ec);
    if (ec)
        return stamp;
    J doc;
    doc.Parse(read(path).c_str());
    const auto name = str(doc, "database");
    if (doc.HasParseError() || str(doc, "schema") != "resource-project-store-v1" || name.empty())
        return stamp;
    const auto database = path.parent_path() / path_utf8(name);
    for (auto part : {database, fs::path(database.native() + L"-wal")})
    {
        std::error_code missing;
        if (auto t = fs::last_write_time(part, missing); !missing && t > stamp)
            stamp = t;
    }
    return stamp;
}
ProjectGraphRead project_graph_read(const std::string &file, const std::string &loadedFile,
                                    fs::file_time_type loadedStamp, const std::string &python)
{
    ProjectGraphRead out;
    auto path = path_utf8(file);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
    {
        out.missing = true;
        return out;
    }
    out.stamp = project_file_stamp(path, ec);
    if (ec || (loadedFile == file && loadedStamp == out.stamp))
    {
        out.unchanged = true;
        return out;
    }
    J graph;
    graph.Parse(read(path).c_str());
    if (!graph.HasParseError() && str(graph, "schema") == "resource-project-store-v1")
    {
        std::string text;
        if (const int code = process({"project", "--file", file, "inspect"}, python, &text, nullptr); code != 0)
            throw Error("The project could not be read: " + file);
        graph.Parse(text.c_str());
    }
    if (graph.HasParseError() || !graph.IsObject() || str(graph, "schema") != "resource-project-v1" ||
        !graph.HasMember("artifacts") || !graph["artifacts"].IsArray() || !graph.HasMember("jobs") ||
        !graph["jobs"].IsArray())
        throw Error("This is not a ReSource project file: " + file);
    for (auto &a : graph["artifacts"].GetArray())
        if (!a.IsObject() || str(a, "id").empty() || !a.HasMember("inputs") || !a["inputs"].IsArray() ||
            !a.HasMember("bindings") || !a["bindings"].IsArray())
            throw Error("The project file is damaged: a file entry is incomplete. Restore an older copy of it.");
    for (auto &j : graph["jobs"].GetArray())
        if (!j.IsObject())
            throw Error("The project file is damaged: a job entry is incomplete. Restore an older copy of it.");
    out.graph.Swap(graph);
    return out;
}
void project_graph_apply(State &s, const std::string &file, ProjectGraphRead &read)
{
    if (read.missing)
    {
        s.projectGraph.SetObject();
        s.projectLoadedFile.clear();
        return;
    }
    if (read.unchanged)
        return;
    s.projectGraph.Swap(read.graph);
    s.projectLoadedFile = file;
    s.projectStamp = read.stamp;
    if (s.projectSelected.empty() && !s.projectGraph["artifacts"].Empty())
        s.projectSelected = str(s.projectGraph["artifacts"][0], "id");
}
void project_read(State &s)
{
    if (s.running)
        return;
    auto read = project_graph_read(s.projectFile, s.projectLoadedFile, s.projectStamp, s.python);
    project_graph_apply(s, s.projectFile, read);
}
/* Per frame: apply a finished read, then start a new one only when the project file, its folder (change
   notification) or a finished job says the graph may have changed. Errors rethrow to the caller as before. */
struct ProjectGraphWatch
{
    rsr::ui::BackgroundLoad<std::string, ProjectGraphRead> load;
    HANDLE change = nullptr;
    fs::path dir;
    std::string requested;
    unsigned long long completed = ~0ull;
    bool stale = true;
    ~ProjectGraphWatch()
    {
        if (change)
            FindCloseChangeNotification(change);
    }
};
ProjectGraphWatch &project_graph_watch()
{
    static ProjectGraphWatch w;
    return w;
}
/* Captures wait until the requested graph read has started, finished and been applied. */
bool project_capture_loading()
{
    auto &w = project_graph_watch();
    return w.stale || w.load.busy();
}
void project_read_async(State &s)
{
    auto &w = project_graph_watch();
    if (auto done = w.load.take())
    {
        if (done->key != s.projectFile)
            w.stale = true;
        else if (done->error)
            std::rethrow_exception(done->error);
        else
            project_graph_apply(s, done->key, *done->value);
    }
    if (w.requested != s.projectFile)
        w.stale = true;
    if (const auto completed = static_cast<unsigned long long>(s.completed.load()); completed != w.completed)
    {
        w.completed = completed;
        w.stale = true;
    }
    if (w.change && WaitForSingleObject(w.change, 0) == WAIT_OBJECT_0)
    {
        FindNextChangeNotification(w.change);
        w.stale = true;
    }
    if (!w.stale || s.running || w.load.busy())
        return;
    if (auto dir = path_utf8(s.projectFile).parent_path(); dir != w.dir || !w.change)
    {
        if (w.change)
            FindCloseChangeNotification(w.change);
        w.dir = dir;
        w.change = dir.empty()
                       ? INVALID_HANDLE_VALUE
                       : FindFirstChangeNotificationW(dir.c_str(), FALSE,
                                                      FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
                                                          FILE_NOTIFY_CHANGE_SIZE);
        if (w.change == INVALID_HANDLE_VALUE)
            w.change = nullptr;
    }
    w.stale = false;
    w.requested = s.projectFile;
    w.load.start(s.projectFile, [loaded = s.projectLoadedFile, stamp = s.projectStamp,
                                  python = s.python](const std::string &file) {
        return project_graph_read(file, loaded, stamp, python);
    });
}
void project_request(State &s, const std::string &command, std::vector<std::string> rest)
{
    std::vector<std::string> args = {"project", "--file", s.projectFile, command};
    args.insert(args.end(), rest.begin(), rest.end());
    enqueue(s, std::move(args));
}
const V *project_find(const State &s, const std::string &id)
{
    if (!s.projectGraph.IsObject() || !s.projectGraph.HasMember("artifacts"))
        return nullptr;
    for (auto &artifact : s.projectGraph["artifacts"].GetArray())
        if (str(artifact, "id") == id)
            return &artifact;
    return nullptr;
}
std::string project_tool_label(const std::string &tool)
{
    for (auto pair : {std::pair{"map-editor", "ReBuild"},
                      {"retriever", "ReSearch"},
                      {"porting", "RePort"},
                      {"studio", "ReMDL"},
                      {"models", "Model conversion"},
                      {"shaders", "Shader conversion"},
                      {"shader-design", "ReShader"},
                      {"materials", "Material conversion"},
                      {"material-design", "ReDesign"},
                      {"material-buffer", "ReShader parameters"},
                      {"packing", "RePackage"},
                      {"rui", "Native RUI"},
                      {"rui-project", "ReInterface"},
                      {"atlas", "Sheets"},
                      {"particles", "ReIgnite"},
                      {"audio", "ReAudition"},
                      {"sequence", "Sequence"},
                      {"native-analysis", "ReEngineer"},
                      {"manual-edit", "Manual edit"}})
        if (tool == pair.first)
            return pair.second;
    return tool;
}
std::string project_producer_label(const State &s, const V &artifact)
{
    auto id = str(artifact, "producer");
    if (id.empty())
        return "Imported source";
    if (s.projectGraph.HasMember("jobs"))
        for (auto &job : s.projectGraph["jobs"].GetArray())
            if (str(job, "id") == id)
                return project_tool_label(str(job, "module")) + " / " + str(job, "action") + " (" + str(job, "status") +
                       ")";
    return "Made by a job that is no longer in the project";
}
void project_apply_binding(State &s, const V &artifact, const V &binding)
{
    if (!binding.HasMember("page") || !binding["page"].IsInt())
        throw Error("The project does not say which module opens this file");
    auto path = str(artifact, "path"), tool = str(binding, "tool"), action = str(binding, "action"),
         field = str(binding, "field");
    int page = binding["page"].GetInt();
    if (path.empty() || !fs::is_regular_file(path_utf8(path)))
        throw Error("The file is no longer there: " + path);
    /* Saved projects store the page a tool had then, so a catalog tool is routed by its id. */
    for (const auto &route : kCatalogRoutes)
        if (page >= 0 && route.pageTool && tool == route.tool)
        {
            page = route.page;
            break;
        }
    if (page >= 0 && !page_exists(page))
        throw Error("No module of this version opens this kind of file");
    if (page == -2)
    {
        s.values["workflow/inputs"] = path;
        s.values["workflow/steps"] = "particles";
        s.values["workflow/focus"] = "1";
        s.page = 11;
        s.workspace = true;
    }
    else if (page < 0)
    {
        s.previewFiles.push_back(path);
        s.workspace = false;
    }
    else
    {
        if (report_lane_page(page))
            open_report_lane(s, page);
        else
            s.page = page;
        s.workspace = true;
        s.focus = true;
        if (page == 0)
            s.dropped[0].push_back(path);
        else if (page == MapEditorPage && universal_map_editor_active())
        {
            if (!universal_drop_files({path}))
                throw Error("ReBuild cannot open this file: " + path);
            if (!s.error.empty())
                throw Error(s.error);
        }
        else if (page == 7)
            s.values["project/@packing-open"] = path;
        else if (page == 8)
            s.values["rui/native/@dropped-project"] = path;
        else if (page == 10)
            AtlasWorkspace::add({path_utf8(path)});
        /* Shader designs open in the shader designer (ReShader). */
        else if (page == ShadersPage && tool == "shader-design")
            shader_designer_drop(s, {path});
        else if (report_lane_page(page) || (page >= 1 && page <= 6))
        {
            const int index = catalog_tool_index(s, tool);
            if (index < 0)
                throw Error("No module of this version opens this kind of file");
            s.tool = index;
            stage_asset(s, path, true);
            auto &actions = s.catalog["tools"][index]["actions"];
            if (actions.Empty())
                throw Error("The module has no action for this kind of file");
            /* s.action may still index the previous tool's action list when the binding names no action here */
            if (s.action < 0 || s.action >= int(actions.Size()))
                s.action = 0;
            for (unsigned i = 0; i < actions.Size(); ++i)
                if (str(actions[i], "id") == action)
                    s.action = int(i);
            if (page == 3)
                s.values["rui/native/@prepared-operation"] = action;
            for (auto &f : actions[s.action]["fields"].GetArray())
                if (str(f, "key") == field)
                    value(s, f) = path;
        }
        else
            throw Error("No module of this version opens this kind of file");
    }
    s.projectNotice =
        "Prepared " + str(artifact, "name") + " in " + project_tool_label(tool) + ". Review options before running.";
}
void project_poll(State &s)
{
    auto &open = s.values["project/@packing-open"];
    if (!open.empty() && s.page == 7 && PackingOriginal::initialized && !PackingOriginal::worker)
    {
        auto path = open;
        open.clear();
        project_ui_action(s, [&] {
            PackingOriginal::run("open", {}, path);
            PackingOriginal::clearSelection();
        });
    }
    if (s.projectAwaiting && !s.running && s.completed.load() >= s.projectAwaiting)
    {
        s.projectAwaiting = 0;
        std::string output;
        int code = 2;
        {
            std::scoped_lock lock(s.mutex);
            output = s.reports[11];
            code = s.reportCodes[11];
        }
        J result;
        result.Parse(output.c_str());
        if (code || result.HasParseError() || str(result, "schema") != "resource-project-binding-v1" ||
            !result.HasMember("artifact") || !result.HasMember("binding"))
        {
            s.error = "The file could not be opened from the project. "
                      "Refresh the project and check the result of its job.";
        }
        else
            try
            {
                project_apply_binding(s, result["artifact"], result["binding"]);
            }
            catch (const std::exception &error)
            {
                s.error = error.what();
            }
        s.projectPendingArtifact.clear();
        s.projectPendingTool.clear();
    }
}
/* Industrial accent (ui3 M5, "gritty, industrial, sleek"): a chamfered panel. Plates, hazard stripes, rings and job
   cards come from the ui_kit brand widgets. Flat fills only, no noise at UI sizes. */
void ueng_chamfer(ImDrawList *d, ImVec2 a, ImVec2 b, ImU32 fill, ImU32 line, float c)
{
    const ImVec2 pts[6] = {{a.x + c, a.y}, {b.x, a.y}, {b.x, b.y - c}, {b.x - c, b.y}, {a.x, b.y}, {a.x, a.y + c}};
    if (fill)
        d->AddConvexPolyFilled(pts, 6, fill);
    if (line)
        d->AddPolyline(pts, 6, line, ImDrawFlags_Closed, 1.f);
}
const char *ueng_cstr(const V &v, const char *key)
{
    if (!v.IsObject())
        return "";
    auto it = v.FindMember(key);
    return it != v.MemberEnd() && it->value.IsString() ? it->value.GetString() : "";
}
bool project_tool_module(std::string_view tool, pui::Module &out)
{
    static const std::pair<const char *, pui::Module> map[] = {
        {"map-editor", pui::Module::ReBuild},    {"retriever", pui::Module::ReSearch},
        {"porting", pui::Module::RePort},          {"studio", pui::Module::ReMDL},
        {"models", pui::Module::RePort},           {"shaders", pui::Module::RePort},
        {"materials", pui::Module::RePort},        {"material-buffer", pui::Module::ReShader},
        {"packing", pui::Module::RePackage},       {"rui", pui::Module::NativeRui},
        {"rui-project", pui::Module::ReInterface}, {"atlas", pui::Module::Atlas},
        {"particles", pui::Module::ReIgnite},        {"audio", pui::Module::ReAudition},
        {"sequence", pui::Module::ReDirect},       {"native-analysis", pui::Module::ReEngineer},
        {"shader-design", pui::Module::ReShader},  {"material-design", pui::Module::ReDesign},
        {"shader-native", pui::Module::ReShader}};
    for (auto &[name, module] : map)
        if (tool == name)
        {
            out = module;
            return true;
        }
    return false;
}

/* ---------------------------------------------------------------- ReEngineer (design 4.3, mockup_reengineer) */
ReEngineerUi &reengineer_ui()
{
    static ReEngineerUi v;
    return v;
}
bool ueng_running(State &s, const ReEngineerUi &v)
{
    return v.testRunning || (project_busy(s) && v.runStatus == "running");
}
/* The state of the last run in plain words. */
std::string ueng_run_text(const std::string &status)
{
    return status.empty()        ? "Not run yet"
           : status == "complete" ? "Done"
           : status == "partial"  ? "Finished with gaps"
           : status == "running"  ? "Stopped early"
                                  : status;
}
/* The state or stage of 1 file of a run (native_investigation.py writes them). */
std::string ueng_module_text(const std::string &state)
{
    static constexpr std::pair<std::string_view, const char *> texts[] = {
        {"complete", "Done"},
        {"passed", "Done"},
        {"cached", "Done earlier, reused"},
        {"metadata_only", "Not a program Ghidra can decompile, facts only"},
        {"failed", "Failed. The log says why."},
        {"partial", "Finished with gaps. Run the analysis again to fill them."},
        {"queued", "Waiting"},
        {"pending", "Waiting"},
        {"reuse", "Looking for earlier results"},
        {"recover and index", "Decompiling"},
        {"retry timed-out functions", "Trying the slow functions again"}};
    for (const auto &[key, text] : texts)
        if (state == key)
            return text;
    return state;
}
std::string ueng_count(std::size_t n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
/* Why a run or a module list cannot start now; empty when it can. */
const char *ueng_run_blocked(State &s, const ReEngineerUi &v)
{
    return ueng_running(s, v)                 ? "The analysis is running."
           : project_busy(s)                  ? "Another job is running. Wait until it is done."
           : s.values["native/input"].empty() ? "Choose a target first: click the Target card."
           : s.values["native/output"].empty() ? "Choose an output folder in Analysis setup first."
                                               : "";
}
/* Why a debugger control cannot be used now; empty when it can. */
const char *ueng_debug_blocked(State &s, const ReEngineerUi &v)
{
    return s.values["native/output"].empty() || !v.debugActive ? "The debugger is not running. Start it first." : "";
}
void ueng_texts(State &s, ReEngineerUi &v)
{
    auto &input = s.values["native/input"];
    auto &home = s.values["native/ghidra"];
    const bool running = ueng_running(s, v);
    v.target = input.empty() ? std::string("No target") : path_text(path_utf8(input).filename());
    if (input.empty())
    {
        v.title = "Choose a target";
        v.detail = "Click the Target card, choose a program file or a folder, then run the analysis.";
    }
    else if (!home.empty() && !v.ghidraFound)
    {
        v.title = "Ghidra not found";
        v.detail = "Choose the Ghidra folder in Analysis setup, or clear it so it is found automatically.";
    }
    else if (running)
    {
        v.title = "Analyzing " + v.target;
        v.detail = std::to_string(v.jobsDone) + " of " + std::to_string(v.jobsTotal) +
                   " files done. Unchanged results from the last run are reused.";
    }
    else if (v.runStatus == "complete")
    {
        v.title = "Findings are up to date";
        v.detail = ueng_count(size_t(v.known), "function", "functions") + " and " +
                   ueng_count(size_t(v.findings), "note", "notes") + " found. Search them below.";
    }
    else if (v.runStatus == "partial")
    {
        v.title = "Analysis finished with gaps";
        v.detail = "Some files failed. Click the Analyze card to see which, then run the analysis again.";
    }
    else if (v.runStatus == "running")
    {
        v.title = "Last run stopped early";
        v.detail = "Run the analysis again to continue. Finished files are kept.";
    }
    else
    {
        v.title = "Ready to analyze " + v.target;
        v.detail = "Ghidra decompiles the target. The program is never started.";
    }
    std::snprintf(v.percent, sizeof v.percent, "%d%%", int(v.fraction * 100 + .5f));
    v.targetDetail = input.empty() ? "Click to choose a program" : v.targetExists ? "Folder" : "Target not found";
    if (std::error_code ec; v.targetExists && fs::is_regular_file(path_utf8(input), ec))
        if (const auto bytes = fs::file_size(path_utf8(input), ec); !ec)
        {
            char size[48];
            if (bytes < 1024 * 1024)
                std::snprintf(size, sizeof size, "%.1f KB", double(bytes) / 1024);
            else
                std::snprintf(size, sizeof size, "%.1f MB", double(bytes) / (1024 * 1024));
            v.targetDetail = size;
        }
    if (running)
    {
        std::string names;
        for (auto &m : v.modules)
            if (m.tone == pui::Tone::Accent)
            {
                if (!names.empty())
                    names += ", ";
                names += m.name;
            }
        v.analyzeDetail = names.empty() ? std::string("Starting") : names;
    }
    else
        v.analyzeDetail = v.jobsTotal ? std::to_string(v.jobsDone) + " of " +
                                            ueng_count(size_t(v.jobsTotal), "file", "files")
                                      : std::string("No run in the output folder");
    v.evidenceDetail = v.hasProgress     ? ueng_count(size_t(v.findings), "note", "notes")
                       : v.databaseFound ? std::string("Click to search it")
                                         : std::string("Run an analysis first");
    v.runtimeDetail = v.debugActive                       ? std::string("Debugger attached")
                      : (v.allowRuntime || v.allowProbes) ? std::string("The debugger may start or watch a program")
                                                          : std::string("RUT cannot start or attach to a program");
    v.ghidraLabel = home.empty()    ? std::string("Auto detect")
                    : v.ghidraFound ? (v.ghidraVersion.empty() ? std::string("Found") : v.ghidraVersion + " found")
                                    : std::string("Not found");
    {
        std::size_t lines = v.rawReport.empty() ? 0 : 1;
        for (char c : v.rawReport)
            lines += c == '\n';
        v.log = "Log " + std::to_string(lines) + (lines == 1 ? " line" : " lines");
    }
}
void ueng_poll(State &s, ReEngineerUi &v, bool force)
{
    const double now = ImGui::GetTime();
    if (!force && now - v.polled < 1)
        return;
    v.polled = now;
    std::error_code ec;
    auto &input = s.values["native/input"];
    auto &output = s.values["native/output"];
    auto &home = s.values["native/ghidra"];
    auto &database = s.values["native/database"];
    if (database.empty())
    {
        auto base = rsr::local_data_folder();
        if (!base.empty())
        {
            auto p = base / "ReSource" / "native-analysis" / "evidence.sqlite";
            if (fs::is_regular_file(p, ec))
                database = path_text(p, false);
        }
    }
    v.targetExists = !input.empty() && fs::exists(path_utf8(input), ec);
    v.databaseFound = !database.empty() && fs::is_regular_file(path_utf8(database), ec);
    if (v.ghidraFor != home || !v.ghidraFound)
    {
        v.ghidraFor = home;
        v.ghidraVersion.clear();
        const auto properties = path_utf8(home) / "Ghidra" / "application.properties";
        v.ghidraFound = !home.empty() && fs::is_regular_file(properties, ec);
        if (v.ghidraFound)
        {
            std::ifstream file(properties);
            for (std::string line; std::getline(file, line);)
                if (line.starts_with("application.version="))
                {
                    v.ghidraVersion = line.substr(20);
                    break;
                }
        }
    }
    v.hasProgress = false;
    v.runStatus.clear();
    v.modules.clear();
    v.known = v.recovered = v.findings = v.stale = v.jobsDone = v.jobsTotal = 0;
    v.fraction = 0;
    v.debugState = "The debugger is not running";
    v.debugActive = false;
    v.controlResponse.clear();
    if (!output.empty())
        try
        {
            auto file = path_utf8(output) / "progress.json";
            if (fs::is_regular_file(file, ec))
            {
                J p;
                p.Parse(read(file).c_str());
                if (!p.HasParseError() && p.IsObject())
                {
                    v.hasProgress = true;
                    v.runStatus = str(p, "runStatus");
                    auto num = [&](const char *k) {
                        return p.HasMember(k) && p[k].IsInt() ? p[k].GetInt() : 0;
                    };
                    v.known = num("knownFunctions");
                    v.recovered = num("recoveredBodies");
                    v.findings = num("findings");
                    v.stale = num("staleFindings");
                    if (v.runStatus.empty() && p.HasMember("passed") && p["passed"].IsBool())
                        v.runStatus = p["passed"].GetBool() ? "complete" : "running";
                    if (p.HasMember("jobs") && p["jobs"].IsArray())
                        for (auto &j : p["jobs"].GetArray())
                        {
                            if (!j.IsObject())
                                continue;
                            ReEngineerUi::Mod m;
                            m.name = path_text(path_utf8(str(j, "binary")).filename());
                            m.state = str(j, "status");
                            const bool done = m.state == "complete" || m.state == "cached" ||
                                              m.state == "metadata_only" || m.state == "passed",
                                       fail = m.state == "failed" || m.state == "partial",
                                       waiting = m.state == "queued" || m.state == "pending";
                            m.fraction = done || fail ? 1.f : 0.f;
                            if (!done && !fail && j.HasMember("fraction") && j["fraction"].IsNumber())
                                m.fraction = std::clamp(float(j["fraction"].GetDouble()), 0.f, 1.f);
                            m.tone = done      ? pui::Tone::Ok
                                     : fail    ? pui::Tone::Err
                                     : waiting ? pui::Tone::Dim
                                               : pui::Tone::Accent;
                            if (!done && !fail && !str(j, "stage").empty())
                                m.state = str(j, "stage");
                            v.jobsDone += done;
                            v.modules.push_back(std::move(m));
                        }
                    v.jobsTotal = int(v.modules.size());
                    v.fraction = v.known > 0   ? float(v.recovered) / float(v.known)
                                 : v.jobsTotal ? float(v.jobsDone) / float(v.jobsTotal)
                                               : 0.f;
                }
            }
            auto state = path_utf8(output) / "state.json";
            if (fs::is_regular_file(state, ec))
            {
                J d;
                d.Parse(read(state).c_str());
                if (!d.HasParseError() && d.IsObject())
                {
                    auto st = str(d, "state");
                    v.debugActive = st != "closed";
                    if (v.debugActive)
                        v.debugState =
                            "Debugger: " + st +
                            (d.HasMember("pid") && d["pid"].IsInt() ? ", process " + std::to_string(d["pid"].GetInt())
                                                                    : std::string());
                }
                else
                    v.debugState = "The debugger session cannot be read";
            }
            auto response = path_utf8(output) / "control-response.json";
            v.controlResponse = fs::is_regular_file(response, ec) ? read(response) : std::string();
        }
        catch (...)
        {
        }
    v.fraction = std::clamp(v.fraction, 0.f, 1.f);
    v.remaining.clear();
    if (!ueng_running(s, v) || v.fraction >= 1 || !v.hasProgress)
        v.sampleTime = -1;
    else if (v.sampleTime < 0 || output != v.sampleOutput || v.fraction < v.sampleFraction)
    {
        v.sampleTime = now;
        v.sampleFraction = v.fraction;
        v.sampleOutput = output;
    }
    else if (now - v.sampleTime >= 5 && v.fraction > v.sampleFraction)
    {
        const double seconds = (now - v.sampleTime) * (1 - v.fraction) / (v.fraction - v.sampleFraction);
        if (seconds < 86400)
            v.remaining = seconds < 60 ? "less than 1 min left"
                                       : "about " + std::to_string(int(std::round(seconds / 60))) + " min left";
    }
    ueng_texts(s, v);
}
std::string ueng_json_text(const V &x)
{
    if (x.IsString())
        return x.GetString();
    char b[32];
    if (x.IsUint64())
    {
        std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(x.GetUint64()));
        return b;
    }
    if (x.IsInt64())
    {
        std::snprintf(b, sizeof b, "%lld", static_cast<long long>(x.GetInt64()));
        return b;
    }
    return {};
}
void ueng_results(State &s, ReEngineerUi &v)
{
    const auto completed = s.completed.load();
    if (completed == v.resultsCompleted)
        return;
    v.resultsCompleted = completed;
    {
        std::scoped_lock lock(s.mutex);
        v.rawReport = s.reports[NativeAnalysisPage];
    }
    const auto at = v.rawReport.find('[');
    if (at == std::string::npos)
    {
        ueng_texts(s, v);
        return;
    }
    J d;
    d.Parse(v.rawReport.c_str() + at);
    if (d.HasParseError() || !d.IsArray())
    {
        ueng_texts(s, v);
        return;
    }
    bool refs = false;
    for (auto &r : d.GetArray())
        if (r.IsObject() && r.HasMember("sourceRva"))
        {
            refs = true;
            break;
        }
    if (refs)
    {
        v.refs.clear();
        for (auto &r : d.GetArray())
            if (r.IsObject())
                v.refs.push_back({r.HasMember("sourceRva") ? ueng_json_text(r["sourceRva"]) : std::string(),
                                  r.HasMember("targetRva") ? ueng_json_text(r["targetRva"]) : std::string(),
                                  str(r, "kind")});
    }
    else
    {
        v.hasTags = false;
        v.rows.clear();
        v.selected = -1;
        v.refs.clear();
        v.refsFor.clear();
        for (auto &r : d.GetArray())
        {
            if (!r.IsObject())
                continue;
            ReEngineerUi::Row row;
            row.binary = path_text(path_utf8(str(r, "binary")).filename());
            row.module = str(r, "module");
            if (row.module.empty())
                row.module = row.binary;
            row.name = str(r, "name");
            for (auto key : {"address", "rva"})
                if (r.HasMember(key))
                {
                    row.address = ueng_json_text(r[key]);
                    break;
                }
            row.function = str(r, "function");
            if (row.function.empty() && row.address.starts_with("0x"))
                row.function = "sub_" + row.address.substr(2);
            if (r.HasMember("hits") && r["hits"].IsUint64())
                row.hits = std::to_string(r["hits"].GetUint64());
            v.hasTags |=
                (r.HasMember("tagged") && r["tagged"].IsBool()) || (r.HasMember("tags") && r["tags"].IsArray());
            row.tagged = (r.HasMember("tagged") && r["tagged"].IsBool() && r["tagged"].GetBool()) ||
                         (r.HasMember("tags") && r["tags"].IsArray() && !r["tags"].Empty());
            row.status = str(r, "status");
            row.body = r.HasMember("pseudocode") ? str(r, "pseudocode") : str(r, "text");
            if (row.name.empty())
                row.name = row.body.substr(0, std::min<std::size_t>(row.body.size(), 80));
            v.rows.push_back(std::move(row));
        }
        if (!v.hasTags)
            v.taggedOnly = false;
        if (!v.rows.empty())
            v.selected = 0;
        v.shownMode = -1;
    }
    ueng_texts(s, v);
}
void ueng_filter(ReEngineerUi &v)
{
    if (v.shownTagged == v.taggedOnly && v.shownMode == v.mode && v.shownDecompiled == v.decompiledOnly &&
        v.shownQuery == v.query)
        return;
    v.shownTagged = v.taggedOnly;
    v.shownMode = v.mode;
    v.shownDecompiled = v.decompiledOnly;
    v.shownQuery = v.query;
    v.shown.clear();
    const auto q = lower(v.query);
    for (int i = 0; i < int(v.rows.size()); ++i)
    {
        auto &r = v.rows[size_t(i)];
        if (v.taggedOnly && !r.tagged)
            continue;
        if (v.decompiledOnly && r.status != "decompiled")
            continue;
        if (v.mode == 2 && !q.empty() && lower(r.name).find(q) == std::string::npos)
            continue;
        v.shown.push_back(i);
    }
}
void ueng_catalog(State &s, const ReEngineerUi &v)
{
    enqueue(s, {"native-analysis", "catalog", "--input", s.values["native/input"], "--out", s.values["native/output"],
                "--workers", v.manual ? s.values["native/workers"] : "0"});
}
void ueng_run(State &s, ReEngineerUi &v)
{
    auto &input = s.values["native/input"];
    auto &output = s.values["native/output"];
    auto &home = s.values["native/ghidra"];
    auto &workers = s.values["native/workers"];
    auto &threads = s.values["native/threads"];
    auto &memory = s.values["native/memory"];
    if (const char *why = ueng_run_blocked(s, v); *why)
        throw Error(why);
    if (v.scan == 0)
    {
        ueng_catalog(s, v);
        return;
    }
    std::vector<std::string> a = {"native-analysis",
                                  "workbench",
                                  "--input",
                                  input,
                                  "--out",
                                  output,
                                  "--workers",
                                  v.manual ? workers : "0",
                                  "--threads",
                                  v.manual ? threads : "0",
                                  "--memory-budget-mib",
                                  v.manual ? memory : "0"};
    if (!home.empty())
        a.insert(a.end(), {"--ghidra-home", home});
    enqueue(s, std::move(a));
}
void ueng_cancel(State &s)
{
    auto &output = s.values["native/output"];
    if (!output.empty())
        write(path_utf8(output) / "CANCEL", "");
}
void ueng_search(State &s, ReEngineerUi &v)
{
    auto &database = s.values["native/database"];
    if (database.empty())
        throw Error("There is nothing to search yet. "
                    "Run an analysis, or choose a findings database in the Findings menu.");
    std::vector<std::string> a = {"native-analysis", "search", "--database", database, "--text", v.query};
    if (v.mode != 1)
        a.push_back("--code");
    enqueue(s, std::move(a));
}
void ueng_xrefs(State &s, ReEngineerUi &v)
{
    if (v.selected < 0 || v.selected >= int(v.rows.size()))
        return;
    auto &r = v.rows[size_t(v.selected)];
    auto &database = s.values["native/database"];
    if (database.empty() || r.address.empty())
        throw Error("Choose a findings database and select a function that has an address first.");
    v.refsFor = r.name;
    enqueue(s, {"native-analysis", "xref", "--database", database, "--binary", r.binary, "--rva", r.address});
}
void ueng_start_debugger(State &s, const ReEngineerUi &v)
{
    auto &input = s.values["native/input"];
    auto &output = s.values["native/output"];
    auto &memory = s.values["native/memory"];
    auto &pid = s.values["native/pid"];
    auto &hash = s.values["native/runtime-hash"];
    auto &duration = s.values["native/duration"];
    auto &args = s.values["native/argv-json"];
    auto &probes = s.values["native/probes"];
    /* The debugger only accepts the exact program file. Without a fingerprint in the field, the target gives it. */
    auto expected = hash;
    if (expected.empty())
    {
        std::ifstream file(path_utf8(input), std::ios::binary);
        if (!file)
            throw Error("The target cannot be read: " + input);
        expected = sha256_stream([&](const Sha256Sink &sink) {
            std::vector<std::uint8_t> part(1024 * 1024);
            while (file.read(reinterpret_cast<char *>(part.data()), std::streamsize(part.size())) || file.gcount())
                sink({part.data(), size_t(file.gcount())});
        });
    }
    std::vector<std::string> a = {"native-analysis",
                                  "runtime-trace",
                                  "--out",
                                  output,
                                  "--expected-sha256",
                                  expected,
                                  "--seconds",
                                  duration,
                                  "--allow-execution",
                                  "--interactive"};
    if (v.manual && !memory.empty() && memory != "0")
        a.insert(a.end(), {"--memory-budget-mib", memory});
    if (pid.empty())
    {
        a.insert(a.end(), {"--input", input});
    }
    else
        a.insert(a.end(), {"--pid", pid});
    if (!args.empty())
        a.insert(a.end(), {"--argv-json", args});
    if (!probes.empty())
        a.insert(a.end(), {"--probes", probes, "--allow-probes"});
    enqueue(s, std::move(a));
}
void ueng_control(State &s, const char *action)
{
    auto &output = s.values["native/output"];
    project_ui_action(s, [&] {
        auto dir = path_utf8(output);
        auto session = dir / "session.json";
        if (!fs::is_regular_file(session))
            throw Error("The debugger is not running. Start it first.");
        if (fs::exists(dir / "control-request.json"))
            throw Error("The debugger has not answered the last command yet. Try again in a moment.");
        J meta;
        meta.Parse(read(session).c_str());
        if (meta.HasParseError() || !meta.IsObject() || !meta.HasMember("token") || !meta["token"].IsString())
            throw Error("The debugger session cannot be read. Stop it and start a new one.");
        J request;
        request.SetObject();
        auto &alloc = request.GetAllocator();
        request.AddMember("token", V(meta["token"].GetString(), alloc), alloc);
        request.AddMember("id", V(std::to_string(GetTickCount64()).c_str(), alloc), alloc);
        request.AddMember("action", V(action, alloc), alloc);
        if (std::string(action) == "read-memory")
        {
            request.AddMember("address", V(s.values["native/read-address"].c_str(), alloc), alloc);
            const auto &text = s.values["native/read-size"];
            char *end = nullptr;
            const long n = std::strtol(text.c_str(), &end, 10);
            if (text.empty() || *end || n < 1 || n > 65536)
                throw Error("Read bytes must be a number from 1 to 65536");
            request.AddMember("size", unsigned(n), alloc);
        }
        write(dir / "control-request.json", json(request));
    });
}
enum UengRequest : int
{
    UengNone,
    UengRun,
    UengCancel,
    UengSearch,
    UengCatalog,
    UengInspect,
    UengDebug,
    UengMemory,
    UengCorrelate,
    UengXrefs,
    UengCopy,
    UengChoose,
    UengHero
};
void ueng_register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = pui::palette;
    auto add = [](const char *id, const char *label, const char *keywords, pui::Icon icon, int request, int tool) {
        pal::Entry e;
        e.id = id;
        e.label = label;
        e.group = "ReEngineer";
        e.keywords = keywords;
        e.context = "reengineer";
        e.icon = icon;
        e.run = [request, tool] {
            auto &v = reengineer_ui();
            if (tool >= 0)
                v.tool = tool;
            if (request)
                v.request = request;
        };
        pal::add(std::move(e));
    };
    add("reengineer.run", "Run analysis", "native ghidra analyze start scan", pui::Icon::Play, UengRun, 1);
    add("reengineer.cancel", "Cancel analysis", "stop pause native", pui::Icon::Stop, UengCancel, -1);
    add("reengineer.target", "Choose binary", "target r5apex exe dll open", pui::Icon::File, UengChoose, -1);
    add("reengineer.overview", "Overview", "status hero dashboard", pui::Icon::Home, 0, 0);
    add("reengineer.search", "Search findings", "evidence pseudocode strings symbols find function", pui::Icon::Search,
        UengSearch, 2);
    add("reengineer.catalog", "List modules", "catalog installation quick scan", pui::Icon::List, UengCatalog, 3);
    add("reengineer.inspect", "Inspect file", "artifact report json", pui::Icon::File, 0, 4);
    add("reengineer.debugger", "Runtime debugger", "attach launch pid probes watchpoints", pui::Icon::Target, 0, 5);
    add("reengineer.memory", "Read memory", "address bytes runtime", pui::Icon::Layers, 0, 6);
    add("reengineer.correlate", "Match capture", "correlate runtime trace findings", pui::Icon::Link, 0, 7);
    add("reengineer.live", "Ghidra live debugger", "attach start game r5apex ghidra debug process", pui::Icon::Bolt, 0, 8);
    add("reengineer.xrefs", "Find callers", "xrefs cross references", pui::Icon::Graph, UengXrefs, -1);
    add("reengineer.copy", "Copy pseudocode", "export clipboard", pui::Icon::Copy, UengCopy, -1);
    add("reengineer.hero", "Collapse or expand status", "overview hero strip", pui::Icon::ChevronUp, UengHero, -1);
}
/* Small label above a field; browse 1 = file, 2 = folder. Labels are literals, nothing is formatted per frame. */
void ueng_field(const char *label, std::string &value, float width, int browse = 0, const char *hint = nullptr)
{
    const auto &m = pui::met();
    ImGui::BeginGroup();
    ImGui::PushID(label);
    pui::push_font_small();
    ImGui::GetWindowDrawList()->AddText(ImGui::GetCursorScreenPos(), pui::tok().dim, label);
    ImGui::Dummy({ImGui::CalcTextSize(label).x, ImGui::GetFontSize() + m.space_xs});
    pui::pop_font();
    ImGui::SetNextItemWidth(width - (browse ? m.icon_button + m.space_xs : 0.f));
    if (hint)
        ImGui::InputTextWithHint("##v", hint, &value);
    else
        ImGui::InputText("##v", &value);
    if (browse)
    {
        ImGui::SameLine(0, m.space_xs);
        if (rsr::browse_icon(browse == 2))
        {
            auto f = pick(browse == 2);
            if (!f.empty())
                value = f;
        }
    }
    ImGui::PopID();
    ImGui::EndGroup();
}
void ueng_flow(float width)
{
    ImGui::SameLine(0, pui::met().space_l);
    if (ImGui::GetContentRegionAvail().x < width)
        ImGui::NewLine();
}
void ueng_shield_card(const char *id, const char *title, const char *body, bool *on)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    auto *d = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    d->ChannelsSplit(2);
    d->ChannelsSetCurrent(1);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorScreenPos({p.x + m.space_m, p.y + m.space_m});
    pui::icon(pui::Icon::Shield, *on ? t.warn : t.ok, ImGui::GetFontSize() * 1.3f);
    ImGui::SameLine(0, m.space_m);
    const float wrap = ImGui::GetCursorPosX() + (p.x + w - ImGui::GetCursorScreenPos().x) - m.space_xl * 2.4f;
    ImGui::BeginGroup();
    pui::push_font_semibold();
    ImGui::TextUnformatted(title);
    pui::pop_font();
    pui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::PushTextWrapPos(wrap);
    ImGui::TextWrapped("%s", body);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    pui::pop_font();
    ImGui::EndGroup();
    const ImVec2 end = ImGui::GetItemRectMax();
    ImGui::SetCursorScreenPos({p.x + w - m.space_m - ImGui::GetFrameHeight(), p.y + m.space_m});
    const auto pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##on", {ImGui::GetFrameHeight(), ImGui::GetFrameHeight()}))
        *on = !*on;
    RSR_TUT_TARGET_N("reengineer.shield.", id);
    const float cy = pos.y + ImGui::GetFrameHeight() * .5f;
    d->AddRectFilled({pos.x, cy - 8 * m.scale}, {pos.x + 30 * m.scale, cy + 8 * m.scale}, *on ? t.accent : t.raised,
                     8 * m.scale);
    d->AddCircleFilled({pos.x + (*on ? 22 : 8) * m.scale, cy}, 6 * m.scale, *on ? t.text : t.dim);
    const ImVec2 b{p.x + w, std::max(end.y, ImGui::GetItemRectMax().y) + m.space_m};
    d->ChannelsSetCurrent(0);
    d->AddRectFilled(p, b, t.bg, m.radius_l);
    d->ChannelsMerge();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({w, b.y - p.y});
    RSR_TUT_TARGET_N("reengineer.shieldcard.", id);
    ImGui::Dummy({0, m.space_xs});
    ImGui::PopID();
}
void ueng_hero(State &s, ReEngineerUi &v, bool running)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const float w = ImGui::GetContentRegionAvail().x;
    const auto p = ImGui::GetCursorScreenPos();
    auto *d = ImGui::GetWindowDrawList();
    const float r = (v.heroOpen ? 42 : 16) * m.scale;
    const float x = p.x + 2 * r + m.space_xl, right = p.x + w;
    const ImU32 tone = running                                                   ? t.accent
                       : v.title == "Ghidra not found" || v.runStatus == "partial" ? t.warn
                       : v.runStatus == "complete"                               ? t.ok
                                                                                 : t.accent;
    ImGui::PushID("hero");
    if (v.heroOpen)
        d->AddRectFilled(p, {right, p.y + 108 * m.scale}, pui::with_alpha(t.accent, .055f), m.radius_l);
    const ImVec2 c{p.x + r + m.space_s, p.y + r + m.space_s};
    d->AddCircleFilled(c, r, pui::with_alpha(tone, .14f));
    pui::draw_icon(d, pui::Icon::Shield, c, r, tone);
    ImGui::SetCursorScreenPos({x, p.y + m.space_s});
    const float controls = 260 * m.scale;
    const float wrap = ImGui::GetCursorPosX() + right - x - controls - m.space_m;
    ImGui::PushTextWrapPos(wrap);
    pui::push_font_semibold();
    ImGui::TextUnformatted(v.title.c_str());
    pui::pop_font();
    if (v.heroOpen)
    {
        ImGui::SetCursorScreenPos({x, ImGui::GetCursorScreenPos().y});
        ImGui::TextDisabled("%s", v.detail.c_str());
    }
    ImGui::PopTextWrapPos();
    const float bottom = ImGui::GetCursorScreenPos().y;
    ImGui::SetCursorScreenPos({right - controls, p.y + m.space_s});
    static const char *const scans[] = {"Quick", "Full", "Custom"};
    if (pui::segmented("scan", &v.scan, scans, 3) && v.scan == 2)
    {
        v.manual = true;
        v.propTab = v.jump = 1;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Quick lists the program files of a folder, without Ghidra.\n"
                          "Full decompiles the target with Ghidra.\n"
                          "Custom is Full with the processor and memory numbers you set in Analysis setup.");
    if (v.heroOpen)
    {
        ImGui::SetCursorScreenPos({right - controls, p.y + m.control_h + m.space_m});
        if (running)
        {
            if (pui::secondary_button("Cancel", pui::Icon::Stop))
                project_ui_action(s, [&] { ueng_cancel(s); });
            ImGui::SameLine(0, m.space_s);
        }
        const char *why = ueng_run_blocked(s, v);
        if (pui::primary_button(v.scan == 0 ? "List modules" : "Run analysis", pui::Icon::Play, {}, !*why))
            project_ui_action(s, [&] { ueng_run(s, v); });
        rsr::ui::item_tooltip(why);
    }
    const float h = std::max(bottom - p.y + m.control_h, (v.heroOpen ? 108 : 48) * m.scale);
    ImGui::SetCursorScreenPos({right - m.icon_button, p.y + m.space_s});
    if (pui::icon_button("collapse", v.heroOpen ? pui::Icon::ChevronUp : pui::Icon::ChevronDown,
                         v.heroOpen ? "Collapse to a strip" : "Expand status"))
        v.heroOpen = !v.heroOpen;
    if (v.hasProgress)
    {
        const float y = p.y + h - m.space_l;
        const float bar = std::min(520 * m.scale, w * .4f);
        d->AddRectFilled({x, y - 4 * m.scale}, {x + bar, y + 4 * m.scale}, t.raised, 4 * m.scale);
        if (v.fraction > 0)
            d->AddRectFilled({x, y - 4 * m.scale}, {x + bar * v.fraction, y + 4 * m.scale}, tone, 4 * m.scale);
        d->AddText({x + bar + m.space_m, y - ImGui::GetFontSize() * .5f}, t.dim, v.percent);
        if (!v.remaining.empty() && w > 1040 * m.scale)
            d->AddText({x + bar + 70 * m.scale, y - ImGui::GetFontSize() * .5f}, t.dim, v.remaining.c_str());
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({w, h});
    RSR_TUT_TARGET("reengineer.hero");
    ImGui::PopID();
}
void ueng_stage_cards(State &s, ReEngineerUi &v, bool running)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const float w = std::max(1.f, (ImGui::GetContentRegionAvail().x - 3 * m.gutter) / 4);
    const bool armed = v.allowRuntime || v.allowProbes;
    const char *titles[] = {"Target", "Analyze", "Findings", "Runtime"};
    const std::string values[] = {v.target,
                                  running ? "Running" : ueng_run_text(v.runStatus),
                                  v.hasProgress     ? ueng_count(size_t(v.known), "function", "functions")
                                  : v.databaseFound ? "Database ready"
                                                    : "Nothing yet",
                                  v.debugActive ? "Attached"
                                  : armed       ? "Allowed"
                                                : "Protected"};
    const std::string *details[] = {&v.targetDetail, &v.analyzeDetail, &v.evidenceDetail, &v.runtimeDetail};
    const pui::Icon icons[] = {pui::Icon::File, pui::Icon::Play, pui::Icon::Search, pui::Icon::Shield};
    const ImU32 colors[] = {v.targetExists                     ? t.ok
                            : s.values["native/input"].empty() ? t.dim
                                                               : t.err,
                            running                     ? t.accent
                            : v.runStatus == "complete" ? t.ok
                            : v.runStatus == "partial"  ? t.warn
                                                        : t.dim,
                            v.databaseFound ? t.ok : t.dim, armed ? t.warn : t.ok};
    const auto start = ImGui::GetCursorScreenPos();
    auto *d = ImGui::GetWindowDrawList();
    float h = 100 * m.scale;
    for (int i = 0; i < 4; i++)
    {
        const float a = ImGui::CalcTextSize(values[i].c_str(), nullptr, false, w - 88 * m.scale).y;
        const float b = ImGui::CalcTextSize(details[i]->c_str(), nullptr, false, w - 2 * m.pad).y;
        h = std::max(h, a + b + 60 * m.scale);
    }
    for (int i = 0; i < 4; i++)
    {
        ImGui::PushID(i);
        const ImVec2 p{start.x + i * (w + m.gutter), start.y};
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("##stage", {w, h}))
        {
            if (i == 0)
            {
                v.expanded = true;
                v.propTab = v.jump = 1;
            }
            if (i == 1)
            {
                v.tool = 1;
                v.propTab = v.jump = 2;
            }
            if (i == 2)
            {
                v.tool = 2;
                v.focusSearch = true;
            }
            if (i == 3)
            {
                v.tool = 5;
                v.propTab = v.jump = 0;
            }
        }
        RSR_TUT_CONTROL_N("reengineer.card.", titles[i]);
        d->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::IsItemHovered() ? t.hover : pui::with_alpha(t.raised, .54f),
                         m.radius_l);
        d->AddRectFilled(p, {p.x + w, p.y + 3 * m.scale}, colors[i], m.radius_l, ImDrawFlags_RoundCornersTop);
        const ImVec2 c{p.x + 34 * m.scale, p.y + 38 * m.scale};
        d->AddCircleFilled(c, 20 * m.scale, pui::with_alpha(colors[i], .16f));
        pui::draw_icon(d, icons[i], c, 18 * m.scale, colors[i]);
        pui::draw_icon(d, pui::Icon::ChevronRight, {p.x + w - m.pad, c.y}, 14 * m.scale, t.dim);
        if (i == 3 && w > 270 * m.scale)
            d->AddText({p.x + w - 72 * m.scale, c.y - 8 * m.scale}, t.dim, "Review");
        const float x = p.x + 64 * m.scale;
        d->AddText({x, p.y + m.pad}, t.dim, titles[i]);
        const float y = p.y + m.pad + ImGui::GetFontSize();
        d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {x, y}, t.text, values[i].c_str(), nullptr,
                   w - 88 * m.scale);
        const float dy = y + ImGui::CalcTextSize(values[i].c_str(), nullptr, false, w - 88 * m.scale).y + m.space_s;
        d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + m.pad, dy}, t.dim, details[i]->c_str(), nullptr,
                   w - 2 * m.pad);
        if (i == 1 && v.hasProgress)
            d->AddRectFilled({p.x + m.pad, p.y + h - 9 * m.scale},
                             {p.x + m.pad + (w - 2 * m.pad) * v.fraction, p.y + h - 5 * m.scale}, colors[i],
                             2 * m.scale);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({w * 4 + 3 * m.gutter, h});
    RSR_TUT_TARGET("reengineer.cards");
}
/* Ghidra live: Ghidra's own Debugger on a running or newly started game. modules/ReEngineer/scripts/native_ghidra_live.py checks and
   opens Ghidra, ResourceGhidraLive.java works inside it; both report to status.json in one session folder, so a
   restarted RUT finds the session again. They run outside RUT's worker job: closing RUT ends neither Ghidra nor the
   game. */
struct UengLive
{
    struct Scan
    {
        std::vector<rsr::game::RunningGame> games;
        rsr::game::LaunchSpec spec;
        std::string error;
    };
    std::future<Scan> scanning;
    Scan scan;
    double scanned = -10, polled = -10;
    unsigned long chosen = 0;
    HANDLE worker = nullptr;
    bool alive = false;     // Ghidra opened by RUT still runs
    bool stopped = false;   // the check ended without a report
    fs::file_time_type stamp{};
    J status;
};
UengLive &ueng_live()
{
    static UengLive live;
    return live;
}
fs::path ueng_live_folder()
{
    const auto base = rsr::local_data_folder();
    if (base.empty())
        throw Error("Windows did not say where the local data folder is");
    return base / "ReSource" / "native-analysis" / "live";
}
/* Ghidra holds a lock on this file for as long as it runs. */
bool ueng_live_alive(const fs::path &file)
{
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const bool free = LockFile(handle, 0, 0, 1, 0);
    const bool held = !free && GetLastError() == ERROR_LOCK_VIOLATION;
    if (free)
        UnlockFile(handle, 0, 0, 1, 0);
    CloseHandle(handle);
    return held;
}
void ueng_live_poll(UengLive &live)
{
    const double now = ImGui::GetTime();
    if (live.scanning.valid())
    {
        if (live.scanning.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            live.scan = live.scanning.get();
            live.scanned = now;
            const auto &games = live.scan.games;
            if (std::none_of(games.begin(), games.end(), [&](const auto &g) { return g.id == live.chosen; }))
                live.chosen = games.empty() ? 0 : games.front().id;
        }
    }
    else if (now - live.scanned >= 1)
        live.scanning = std::async(std::launch::async, [settings = map_live_test_settings()] {
            UengLive::Scan out;
            try
            {
                const auto saved = rsr::game::load_live_settings();
                out.games = rsr::game::running_games(path_utf8(settings.executable));
                if (rsr::game::resolve_launch(
                        {map_live_game_folder(settings), settings.executable, saved.arguments, saved.map}, out.spec,
                        out.error) &&
                    out.spec.arguments.find("{map}") != std::string::npos)
                    out.error = "The start options need a map. Choose one in RUI Live.";
            }
            catch (const std::exception &error)
            {
                out.error = error.what();
            }
            return out;
        });
    if (now - live.polled < .25)
        return;
    live.polled = now;
    const auto folder = ueng_live_folder();
    live.alive = ueng_live_alive(folder / "alive.lock");
    if (live.worker && WaitForSingleObject(live.worker, 0) == WAIT_OBJECT_0)
    {
        CloseHandle(live.worker);
        live.worker = nullptr;
    }
    std::error_code ec;
    const auto stamp = fs::last_write_time(folder / "status.json", ec);
    if (!ec && stamp != live.stamp)
    {
        J next;
        next.Parse(read(folder / "status.json").c_str());
        if (!next.HasParseError() && next.IsObject())
        {
            live.status.Swap(next);
            live.stamp = stamp;
        }
    }
    live.stopped = !live.worker && !live.alive && live.status.IsObject() &&
                   (str(live.status, "state") == "working" || str(live.status, "state") == "connected");
}
void ueng_live_command(UengLive &live, const char *action)
{
    J command;
    command.SetObject();
    command.AddMember("action", V(action, command.GetAllocator()), command.GetAllocator());
    const auto folder = ueng_live_folder();
    if (!live.alive)
        throw Error("Ghidra is no longer open");
    if (fs::exists(folder / "command.json"))
        throw Error("Ghidra has not taken the last command yet");
    write(folder / "command.json", json(command));
}
void ueng_live_start(State &s, const ReEngineerUi &v, UengLive &live, bool launch)
{
    const auto folder = ueng_live_folder();
    fs::create_directories(folder);
    J request;
    request.SetObject();
    auto &a = request.GetAllocator();
    auto put = [&](const char *key, const std::string &value) {
        request.AddMember(V(key, a), V(value.c_str(), a), a);
    };
    put("action", launch ? "launch" : "attach");
    if (launch)
    {
        put("executable", path_text(live.scan.spec.executable, false));
        put("directory", path_text(live.scan.spec.directory, false));
        put("arguments", live.scan.spec.arguments);
    }
    else
        request.AddMember("pid", unsigned(live.chosen), a);
    if (v.ghidraFound)
        put("ghidra", s.values["native/ghidra"]);
    put("project", s.values["native/live-project"]);
    put("python", s.values["native/live-python"]);
    V folders(rapidjson::kArrayType);
    const auto &output = s.values["native/output"], &database = s.values["native/database"];
    if (!output.empty())
        folders.PushBack(V(output.c_str(), a), a);
    if (!database.empty())
        folders.PushBack(V(path_text(path_utf8(database).parent_path(), false).c_str(), a), a);
    request.AddMember("folders", folders, a);
    write(folder / "request.json", json(request));
    std::wstring command;
    for (const auto &part : {wide(s.python), std::wstring(L"-B"), std::wstring(L"-u"),
                             rsr::script_path(L"universal_worker.py").wstring(), std::wstring(L"--host"),
                             executable().wstring(), std::wstring(L"native-analysis"), std::wstring(L"ghidra-live"),
                             std::wstring(L"--session"), folder.wstring()})
        command += (command.empty() ? L"" : L" ") + quote(part);
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE log = CreateFileW((folder / "check.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &inherit, CREATE_ALWAYS, 0, nullptr);
    if (log == INVALID_HANDLE_VALUE)
        throw Error("Cannot write " + path_text(folder / "check.log", false));
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log;
    PROCESS_INFORMATION pi{};
    const bool started = spawn_process(nullptr, command.data(), CREATE_NO_WINDOW, root().c_str(), si, pi);
    const auto error = GetLastError();
    CloseHandle(log);
    if (!started)
        throw Error("Cannot start Python (Windows error " + std::to_string(error) +
                    "). " + rsr::python_missing_text());
    CloseHandle(pi.hThread);
    live.worker = pi.hProcess;
    live.status.SetObject();
    live.polled = -10;
}
void ueng_live_steps(const UengLive &live)
{
    const auto &m = pui::met();
    const auto &status = live.status;
    if (!status.IsObject() || !status.HasMember("steps") || !status["steps"].IsArray())
        return;
    for (const auto &step : status["steps"].GetArray())
    {
        const auto state = str(step, "state");
        const bool lost = live.stopped && state == "active";
        const auto tone = state == "failed" || lost ? pui::Tone::Err
                          : state == "done"         ? pui::Tone::Ok
                                                    : pui::Tone::Accent;
        pui::icon(state == "failed" || lost ? pui::Icon::Error
                  : state == "done"         ? pui::Icon::Check
                                            : pui::Icon::Clock,
                  pui::tone_color(tone));
        ImGui::SameLine(0, m.space_s);
        ImGui::TextUnformatted(ueng_cstr(step, "name"));
        ImGui::SameLine(0, m.space_m);
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), 280 * m.scale));
        ImGui::PushStyleColor(ImGuiCol_Text, state == "failed" ? pui::tone_color(tone) : pui::tok().dim);
        ImGui::TextWrapped("%s", ueng_cstr(step, "detail"));
        ImGui::PopStyleColor();
    }
}
void ueng_live_row(State &s, ReEngineerUi &v)
{
    const auto &m = pui::met();
    auto &live = ueng_live();
    project_ui_action(s, [&] { ueng_live_poll(live); });
    const bool known = live.status.IsObject();
    const auto state = known ? str(live.status, "state") : std::string();
    const bool connected = live.alive && state == "connected";
    const bool working = live.worker || (live.alive && state == "working");
    auto flag = [&](const char *key) {
        return known && live.status.HasMember(key) && live.status[key].IsBool() && live.status[key].GetBool();
    };
    if (connected)
    {
        const bool running = flag("running");
        if (pui::primary_button(running ? "Pause" : "Resume", running ? pui::Icon::Pause : pui::Icon::Play))
            project_ui_action(s, [&] { ueng_live_command(live, running ? "pause" : "resume"); });
        ImGui::SameLine(0, m.space_s);
        if (pui::secondary_button("Detach", pui::Icon::Exit))
            project_ui_action(s, [&] { ueng_live_command(live, "detach"); });
        tip("Ghidra lets go of the game and the game keeps running");
        if (flag("launched"))
        {
            ImGui::SameLine(0, m.space_l);
            if (pui::secondary_button("End game", pui::Icon::Stop))
                project_ui_action(s, [&] { ueng_live_command(live, "end"); });
            tip("Closes the game RUT started, without saving anything");
        }
        if (!flag("keepsGame"))
            pui::hint_box("Detach before you close Ghidra. Otherwise Windows ends the game with it.");
    }
    else
    {
        const float f = 240 * m.scale;
        ueng_field("Ghidra project", s.values["native/live-project"], f * 1.6f, 1,
                   "empty finds the one for your game version");
        ueng_flow(f * 1.4f);
        ueng_field("Python for the debugger", s.values["native/live-python"], f * 1.4f, 1, "found automatically");
        const auto &games = live.scan.games;
        if (games.empty())
            ImGui::TextDisabled("%s is not running", map_live_test_settings().executable.c_str());
        for (const auto &g : games)
        {
            ImGui::PushID(int(g.id));
            const auto label = "Process " + std::to_string(g.id) + "  " +
                               (g.executable.empty() ? std::string("Windows does not show its folder")
                                                     : path_text(g.executable, false));
            if (ImGui::RadioButton(label.c_str(), live.chosen == g.id))
                live.chosen = g.id;
            ImGui::PopID();
        }
        auto locked = [&](const char *otherwise) {
            rsr::ui::item_tooltip(!v.allowRuntime ? "Turn on Launch or attach in Runtime protection first."
                                  : working       ? "Ghidra is still opening."
                                                  : otherwise);
        };
        ImGui::BeginDisabled(!v.allowRuntime || working || !live.chosen);
        if (pui::primary_button("Attach Ghidra", pui::Icon::Link))
            project_ui_action(s, [&] { ueng_live_start(s, v, live, false); });
        ImGui::EndDisabled();
        locked(live.chosen ? "" : "The game is not running. Start it, or use Start game under Ghidra.");
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginDisabled(!v.allowRuntime || working || !live.scan.error.empty() ||
                             live.scan.spec.executable.empty());
        if (pui::secondary_button("Start game under Ghidra", pui::Icon::Play))
            project_ui_action(s, [&] { ueng_live_start(s, v, live, true); });
        ImGui::EndDisabled();
        locked(!live.scan.error.empty()                ? live.scan.error.c_str()
               : live.scan.spec.executable.empty() ? "Looking for the game."
                                                   : "");
        if (!live.scan.error.empty())
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(pui::tone_color(pui::Tone::Warn)), "%s",
                               live.scan.error.c_str());
        else if (!live.scan.spec.executable.empty())
            ImGui::TextDisabled("Starts %s %s", path_text(live.scan.spec.executable, false).c_str(),
                                live.scan.spec.arguments.c_str());
    }
    if (live.stopped)
        ImGui::TextWrapped("%s", state == "connected"
                                     ? "Ghidra was closed."
                                     : ("Stopped before it finished. See " +
                                        path_text(ueng_live_folder() / "check.log", false) + " and ghidra.log beside it.")
                                           .c_str());
    else if (known && !str(live.status, "message").empty())
        ImGui::TextWrapped("%s", ueng_cstr(live.status, "message"));
    ueng_live_steps(live);
    if (known && live.status.HasMember("packages") && live.status["packages"].IsArray())
    {
        for (const auto &package : live.status["packages"].GetArray())
            if (package.IsString())
                ImGui::TextUnformatted(package.GetString());
        if (pui::secondary_button("Copy install command", pui::Icon::Copy))
            ImGui::SetClipboardText(ueng_cstr(live.status, "command"));
        tip("Paste it in PowerShell to install the packages above, then try again");
    }
}
/* Row 2: the active tool's fields (design 4.3). */
/* The page a capture was turned into: the newer one, a processor capture and a graphics capture name it differently. */
fs::path ueng_capture_page(const fs::path &folder)
{
    fs::path best;
    fs::file_time_type newest;
    for (const char *name : {"report.html", "rut-report.html"})
    {
        std::error_code ec;
        const auto time = fs::last_write_time(folder / name, ec);
        if (!ec && (best.empty() || time > newest))
        {
            best = folder / name;
            newest = time;
        }
    }
    return best;
}
void ueng_read_capture(State &s, ReEngineerUi &v)
{
    const auto folder = pick(true);
    if (folder.empty())
        return;
    v.captureFolder = folder;
    v.captureRun = enqueue(s, {"runtime-diagnostics", "report", folder});
}
/* Opens the page once the report job is done; what failed is in the job log. */
void ueng_capture_poll(ReEngineerUi &v)
{
    if (!v.captureRun || v.captureRun->state != State::JobRun::Finished)
        return;
    const bool done = v.captureRun->code == 0;
    v.captureRun.reset();
    if (const auto page = done ? ueng_capture_page(path_utf8(v.captureFolder)) : fs::path(); !page.empty())
        ShellExecuteW(nullptr, L"open", page.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
void ueng_tool_row(State &s, ReEngineerUi &v, bool busy)
{
    const auto &m = pui::met();
    auto &input = s.values["native/input"];
    auto &output = s.values["native/output"];
    auto &database = s.values["native/database"];
    const float f = 240 * m.scale;
    switch (v.tool)
    {
    case 1:
        ueng_field("Binary or folder", input, f * 1.6f, 1);
        RSR_TUT_TARGET("reengineer.analyze.input");
        ueng_flow(f * 1.6f);
        ueng_field("Analysis output", output, f * 1.6f, 2);
        RSR_TUT_TARGET("reengineer.analyze.output");
        break;
    case 3:
        ImGui::BeginDisabled(*ueng_run_blocked(s, v) != 0);
        if (pui::secondary_button("List modules", pui::Icon::List))
            ueng_catalog(s, v);
        RSR_TUT_TARGET("reengineer.catalog.run");
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(ueng_run_blocked(s, v));
        ImGui::SameLine(0, m.space_m);
        ImGui::TextDisabled("Lists every program file of the target folder. Needs a new output folder.");
        break;
    case 4: {
        auto &artifact = s.values["native/artifact-report"];
        ueng_field("Report file (JSON)", artifact, f * 1.6f, 1);
        RSR_TUT_TARGET("reengineer.artifact.report");
        ueng_flow(f);
        ImGui::BeginGroup();
        ImGui::Dummy({0, ImGui::GetTextLineHeight()});
        ImGui::BeginDisabled(busy || input.empty() || artifact.empty());
        if (pui::secondary_button("Inspect file", pui::Icon::Search))
            enqueue(s, {"native-analysis", "inspect-artifact", "--input", input, "--out", artifact});
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(input.empty()      ? "Choose a target first: click the Target card."
                              : artifact.empty() ? "Name the report file first."
                              : busy             ? "Another job is running. Wait until it is done."
                                                 : "");
        ImGui::EndGroup();
        break;
    }
    case 5: {
        auto &pid = s.values["native/pid"];
        auto &hash = s.values["native/runtime-hash"];
        auto &duration = s.values["native/duration"];
        auto &args = s.values["native/argv-json"];
        auto &probes = s.values["native/probes"];
        if (duration.empty())
            duration = "30";
        ueng_field("Process ID", pid, f * .8f, 0, "empty starts the target");
        RSR_TUT_TARGET("reengineer.debug.pid");
        ueng_flow(f * 1.4f);
        ueng_field("Expected SHA-256", hash, f * 1.4f, 0, "empty takes it from the target");
        (void)RSR_TUT_STRING("reengineer.debug.hash", &hash);
        ueng_flow(f * .5f);
        ueng_field("Seconds", duration, f * .5f);
        RSR_TUT_TARGET("reengineer.debug.seconds");
        ueng_flow(f);
        ueng_field("Start options (JSON)", args, f, 1, "optional");
        RSR_TUT_TARGET("reengineer.debug.args");
        ueng_flow(f);
        ueng_field("Watch plan (JSON)", probes, f, 1, "optional");
        RSR_TUT_TARGET("reengineer.debug.probes");
        ueng_flow(f);
        ImGui::BeginGroup();
        ImGui::Dummy({0, ImGui::GetTextLineHeight()});
        std::error_code ec;
        const char *why = !v.allowRuntime    ? "Turn on Launch or attach in Runtime protection first."
                          : project_busy(s)  ? "Another job is running. Wait until it is done."
                          : output.empty()   ? "Choose a new output folder in Analysis setup first."
                          : pid.empty() && input.empty() ? "Choose a target or type a process ID first."
                          : hash.empty() && !fs::is_regular_file(path_utf8(input), ec)
                              ? "Choose the program file as the target, or fill in its SHA-256."
                          : !hash.empty() && hash.size() != 64 ? "A SHA-256 has 64 characters. Correct it or clear it."
                          : !probes.empty() && !v.allowProbes
                              ? "A watch plan needs Debug registers. Turn it on in Runtime protection."
                              : "";
        ImGui::BeginDisabled(*why != 0);
        if (pui::primary_button("Start runtime debugger", pui::Icon::Play))
            project_ui_action(s, [&] { ueng_start_debugger(s, v); });
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(why);
        ImGui::EndGroup();
        ImGui::TextDisabled("%s", v.debugState.c_str());
        ImGui::SameLine(0, m.space_l);
        ImGui::BeginDisabled(output.empty() || !v.debugActive);
        for (const auto &[label, action] : {std::pair{"Pause", "pause"}, std::pair{"Resume", "continue"},
                                            std::pair{"Step", "step"}, std::pair{"Registers", "registers"},
                                            std::pair{"Stop", "stop"}})
        {
            ImGui::PushID(action);
            if (pui::secondary_button(label))
                ueng_control(s, action);
            ImGui::PopID();
            rsr::ui::item_tooltip(ueng_debug_blocked(s, v));
            ImGui::SameLine(0, m.space_xs);
        }
        ImGui::EndDisabled();
        ImGui::NewLine();
        break;
    }
    case 6: {
        auto &address = s.values["native/read-address"];
        auto &size = s.values["native/read-size"];
        if (size.empty())
            size = "64";
        ueng_field("Memory address (hex)", address, f);
        (void)RSR_TUT_STRING("reengineer.memory.address", &address);
        ueng_flow(f * .5f);
        ueng_field("Read bytes", size, f * .5f);
        (void)RSR_TUT_STRING("reengineer.memory.size", &size);
        ueng_flow(f);
        ImGui::BeginGroup();
        ImGui::Dummy({0, ImGui::GetTextLineHeight()});
        ImGui::BeginDisabled(output.empty() || !v.debugActive);
        if (pui::secondary_button("Read memory", pui::Icon::Layers))
            ueng_control(s, "read-memory");
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(ueng_debug_blocked(s, v));
        ImGui::EndGroup();
        if (!v.controlResponse.empty())
        {
            pui::push_font_mono();
            ImGui::TextWrapped("%s", v.controlResponse.c_str());
            RSR_TUT_TARGET("reengineer.memory.reply");
            pui::pop_font();
        }
        break;
    }
    case 7:
        ImGui::BeginDisabled(project_busy(s) || output.empty() || database.empty());
        if (pui::secondary_button("Match capture with findings", pui::Icon::Link))
            enqueue(s, {"native-analysis", "correlate-runtime", "--trace", path_text(path_utf8(output) / "report.json"),
                        "--database", database, "--out", path_text(path_utf8(output) / "correlation.json")});
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(project_busy(s)    ? "Another job is running. Wait until it is done."
                              : output.empty()   ? "Choose the output folder of the debugger session in Analysis setup."
                              : database.empty() ? "Run an analysis, or choose a findings database "
                                                   "in the Findings menu."
                                                 : "");
        ImGui::SameLine(0, m.space_m);
        ImGui::TextDisabled("Shows which functions the last debugger session passed through");
        break;
    case 8:
        ueng_live_row(s, v);
        break;
    default:
        break;
    }
}
// Draw only visible lines. The underlying body remains unchanged for copy and export.
void ueng_pseudocode(const std::string &body)
{
    const auto &t = pui::tok();
    pui::push_font_mono();
    const float lh = ImGui::GetTextLineHeight() + pui::met().space_xs;
    auto *d = ImGui::GetWindowDrawList();
    const auto p = ImGui::GetCursorScreenPos();
    float y = p.y, width = 0;
    const char *end = body.data() + body.size();
    bool comment = false;
    for (auto line = body.data(); line < end;)
    {
        auto stop = std::find(line, end, '\n');
        float x = p.x;
        /* Off-screen lines still advance the block-comment state, but are measured once instead of per token. */
        const bool visible = y + lh > d->GetClipRectMin().y && y < d->GetClipRectMax().y;
        for (auto a = line; a < stop;)
        {
            auto b = a + 1;
            ImU32 color = t.text;
            if (comment || (*a == '/' && b < stop && *b == '*'))
            {
                if (!comment)
                    ++b;
                else
                    b = a;
                while (stop - b >= 2 && (b[0] != '*' || b[1] != '/'))
                    ++b;
                comment = stop - b < 2;
                b = comment ? stop : b + 2;
                color = t.dim;
            }
            else if (*a == '/' && b < stop && *b == '/')
            {
                b = stop;
                color = t.dim;
            }
            else if (*a == '"' || *a == '\'')
            {
                while (b < stop)
                {
                    if (*b == '\\' && b + 1 < stop)
                    {
                        b += 2;
                        continue;
                    }
                    if (*b++ == *a)
                        break;
                }
                color = t.ok;
            }
            else if (std::isalnum((unsigned char)*a) || *a == '_')
            {
                while (b < stop && (std::isalnum((unsigned char)*b) || *b == '_' || *b == ':'))
                    ++b;
                const std::string_view word(a, b - a);
                if (word == "void" || word == "int" || word == "float" || word == "if" || word == "else" ||
                    word == "while" || word == "for" || word == "continue" || word == "return" || word == "break" ||
                    word == "const")
                    color = IM_COL32(193, 149, 244, 255);
                else if (b < stop && *b == '(')
                    color = t.accent;
                else if (std::isdigit((unsigned char)*a))
                    color = t.warn;
            }
            if (visible)
            {
                d->AddText({x, y}, color, a, b);
                x += ImGui::CalcTextSize(a, b).x;
            }
            a = b;
        }
        if (!visible)
            x += ImGui::CalcTextSize(line, stop).x;
        width = std::max(width, x - p.x);
        y += lh;
        line = stop == end ? end : stop + 1;
    }
    ImGui::Dummy({width, y - p.y});
    pui::pop_font();
}
void ueng_code_view(State &s, ReEngineerUi &v)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const ReEngineerUi::Row *row =
        v.selected >= 0 && v.selected < int(v.rows.size()) ? &v.rows[size_t(v.selected)] : nullptr;
    const float w = ImGui::GetContentRegionAvail().x;
    const float controls = 348 * m.scale;
    const float x = ImGui::GetCursorPosX();
    pui::push_font_title();
    const char *title = row ? row->name.c_str() : "No function selected";
    const bool inlineTitle = ImGui::CalcTextSize(title).x + controls < w;
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", title);
    pui::pop_font();
    if (inlineTitle)
        ImGui::SameLine(x + w - controls);
    static const char *const tabs[] = {"Pseudocode", "Xrefs", "Runtime"};
    pui::segmented("code-tabs", &v.codeTab, tabs, 3);
    ImGui::BeginDisabled(!row || row->body.empty());
    ImGui::SameLine(0, m.space_s);
    if (pui::icon_button("copy", pui::Icon::Copy, "Copy pseudocode"))
        ImGui::SetClipboardText(row->body.c_str());
    ImGui::SameLine(0, m.space_xs);
    if (pui::icon_button("export", pui::Icon::Upload, "Save pseudocode as..."))
        project_ui_action(s, [&] {
            auto path = pick(false, true);
            if (!path.empty())
                write(path_utf8(path), row->body);
        });
    ImGui::EndDisabled();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::BeginChild("code", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    if (v.codeTab == 0)
    {
        if (row)
        {
            ueng_pseudocode(row->body);
        }
        else
            ImGui::TextDisabled("Search, then click a line in the list to read its code here.");
    }
    else if (v.codeTab == 1)
    {
        ImGui::BeginDisabled(!row || project_busy(s));
        if (pui::secondary_button("Find callers", pui::Icon::Graph))
            project_ui_action(s, [&] { ueng_xrefs(s, v); });
        ImGui::EndDisabled();
        rsr::ui::item_tooltip(!row              ? "Select a function in the list first."
                              : project_busy(s) ? "Another job is running. Wait until it is done."
                                                : "");
        if (!v.refsFor.empty())
        {
            ImGui::SameLine(0, m.space_m);
            ImGui::TextDisabled("%s to %s", ueng_count(v.refs.size(), "reference", "references").c_str(),
                                v.refsFor.c_str());
        }
        pui::push_font_mono();
        ImGuiListClipper clip;
        clip.Begin(int(v.refs.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                auto &r = v.refs[size_t(i)];
                ImGui::Text("%s  to  %s  %s", r.source.c_str(), r.target.c_str(), r.kind.c_str());
            }
        pui::pop_font();
    }
    else
    {
        ImGui::TextDisabled("%s", v.debugState.c_str());
        if (!v.controlResponse.empty())
        {
            pui::push_font_mono();
            ImGui::TextWrapped("%s", v.controlResponse.c_str());
            pui::pop_font();
        }
        else
            ImGui::TextDisabled("Debugger not running");
    }
    ImGui::EndChild();
    RSR_TUT_TARGET("reengineer.code.body");
    ImGui::PopStyleColor();
}
void ueng_call_graph(ReEngineerUi &v)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    ImGui::Dummy(size);
    d->AddRectFilled(p, {p.x + size.x, p.y + size.y}, t.bg);
    const ReEngineerUi::Row *row =
        v.selected >= 0 && v.selected < int(v.rows.size()) ? &v.rows[size_t(v.selected)] : nullptr;
    if (!row)
    {
        d->AddText({p.x + m.pad, p.y + m.pad}, t.dim, "Select a function to see its callers.");
        return;
    }
    const float bw = std::min(260 * m.scale, size.x * .4f), bh = 40 * m.scale;
    const ImVec2 c{p.x + size.x * .68f, p.y + size.y * .5f};
    auto box = [&](ImVec2 at, const char *text, bool main) {
        ueng_chamfer(d, {at.x - bw * .5f, at.y - bh * .5f}, {at.x + bw * .5f, at.y + bh * .5f},
                     main ? pui::with_alpha(t.accent, .22f) : t.raised, main ? t.accent : t.line, 6 * m.scale);
        pui::text_fit(d, {at.x - bw * .5f + m.space_m, at.y - ImGui::GetFontSize() * .5f}, at.x + bw * .5f - m.space_m,
                      t.text, text);
        if (ImGui::IsWindowHovered() &&
            ImGui::IsMouseHoveringRect({at.x - bw * .5f, at.y - bh * .5f}, {at.x + bw * .5f, at.y + bh * .5f}))
            ImGui::SetTooltip("%s", text);
    };
    const int n = std::min<int>(int(v.refs.size()), std::max(1, int(size.y / (bh + m.space_m))));
    for (int i = 0; i < n; ++i)
    {
        const ImVec2 a{p.x + size.x * .22f, p.y + (i + .5f) * size.y / float(n)};
        d->AddBezierCubic({a.x + bw * .5f, a.y}, {a.x + bw, a.y}, {c.x - bw, c.y}, {c.x - bw * .5f, c.y}, t.dim,
                          1.5f * m.scale);
        box(a, v.refs[size_t(i)].source.c_str(), false);
    }
    box(c, row->name.c_str(), true);
    if (v.refs.empty())
        d->AddText({p.x + m.pad, p.y + m.pad}, t.dim, "No callers loaded. Choose Find callers in the Findings menu.");
}
/* Tutorials: "reengineer.scene" takes "key=value;" pairs, applied in order. Paths are relative to the example folder.
   It only changes fields, view state and the result list; the first scene stores what the user had. */
static const char *const ueng_tutorial_tools[] = {"overview", "analyze",  "search", "catalog",
                                                  "artifact", "debugger", "memory", "correlate", "live"};
void ueng_tutorial(State &s, ReEngineerUi &v)
{
    namespace tut = rsr::ui::tutorial;
    static struct
    {
        std::string expect;
        int mode = 0;
        double checked = -10;
        bool folder = false, outputNew = false, catalog = false, artifact = false, correlation = false;
    } look;
    if (const char *text = RSR_TUT_REQUEST("reengineer.scene"))
    {
        std::map<std::string, std::string> values;
        for (auto &[key, value] : s.values)
            if (key.starts_with("native/"))
                values.emplace(key, value);
        std::string report;
        {
            std::scoped_lock lock(s.mutex);
            report = s.reports[NativeAnalysisPage];
        }
        tut::on_exit([&s, before = v, values = std::move(values), report = std::move(report)] {
            for (auto &[key, value] : s.values) // cleared, never erased: the page holds references into the map
                if (key.starts_with("native/") && !values.contains(key))
                    value.clear();
            for (auto &[key, value] : values)
                s.values[key] = value;
            {
                std::scoped_lock lock(s.mutex);
                s.reports[NativeAnalysisPage] = report;
            }
            auto &now = reengineer_ui();
            now = before;
            now.request = 0;
            now.polled = -10;
            now.resultsCompleted = s.completed.load();
        });
        const auto folder = tut::workspace() / "reengineer";
        const std::string_view all = text;
        for (std::size_t at = 0; at < all.size();)
        {
            const auto end = std::min(all.find(';', at), all.size());
            const auto pair = all.substr(at, end - at);
            at = end + 1;
            const auto equal = pair.find('=');
            if (equal == std::string_view::npos)
                continue;
            const std::string key(pair.substr(0, equal)), value(pair.substr(equal + 1));
            const int number = std::atoi(value.c_str());
            auto path = [&](const char *field) {
                s.values[field] = value.empty() ? std::string() : path_text(folder / path_utf8(value), false);
            };
            if (key == "tool")
                v.tool = number;
            else if (key == "scan")
                v.scan = number;
            else if (key == "mode")
                v.mode = look.mode = number;
            else if (key == "view")
                v.view = number;
            else if (key == "code")
                v.codeTab = number;
            else if (key == "prop")
                v.propTab = v.jump = number;
            else if (key == "hero")
                v.heroOpen = number != 0;
            else if (key == "log")
                v.logOpen = number != 0;
            else if (key == "expanded")
                v.expanded = number != 0;
            else if (key == "manual")
                v.manual = number != 0;
            else if (key == "decompiled")
                v.decompiledOnly = number != 0;
            else if (key == "shield")
            {
                v.allowProbes = false;
                v.allowRuntime = number != 0;
            }
            else if (key == "expect")
                look.expect = value;
            else if (key == "rows")
            {
                v.rows.clear();
                v.shown.clear();
                v.refs.clear();
                v.refsFor.clear();
                v.selected = -1;
                v.shownMode = -1;
                v.hasTags = v.taggedOnly = false;
            }
            else if (key == "select" || key == "refs")
            {
                v.refs.clear();
                v.refsFor.clear();
                if (key == "select")
                    v.selected = -1;
            }
            else if (key == "input")
                path("native/input");
            else if (key == "output")
                path("native/output");
            else if (key == "database")
                path("native/database");
            else if (key == "ghidra")
                path("native/ghidra");
            else if (key == "report")
                path("native/artifact-report");
            else if (key == "args")
                path("native/argv-json");
            else if (key == "probes")
                path("native/probes");
            else if (key == "do" && !project_busy(s))
                project_ui_action(s, [&] { value == "search" ? ueng_search(s, v) : ueng_xrefs(s, v); });
            else if (key == "newoutput")
            {
                std::error_code ec;
                auto out = folder / path_utf8(value);
                for (int n = 2; fs::exists(out, ec); ++n)
                    out = folder / path_utf8(value + "_" + std::to_string(n));
                s.values["native/output"] = path_text(out, false);
            }
        }
        v.polled = -10;
        look.checked = -10;
    }
    if (tut::running() && ImGui::GetTime() - look.checked >= .5)
    {
        look.checked = ImGui::GetTime();
        std::error_code ec;
        const auto &out = s.values["native/output"], &report = s.values["native/artifact-report"];
        const auto dir = path_utf8(out);
        const bool ours = !out.empty() && tut::in_workspace(dir);
        look.folder = fs::is_directory(path_utf8(s.values["native/input"]), ec);
        look.outputNew = !out.empty() && !fs::exists(dir, ec);
        look.catalog = ours && fs::is_regular_file(dir / "catalog.json", ec);
        look.correlation = ours && fs::is_regular_file(dir / "correlation.json", ec);
        look.artifact = !report.empty() && fs::is_regular_file(path_utf8(report), ec);
    }
    auto number = [&](const char *field) {
        const auto &value = s.values[field];
        char *end = nullptr;
        const long n = std::strtol(value.c_str(), &end, 10);
        return value.empty() || *end ? -1L : n;
    };
    auto shown = [&](std::string_view name) {
        return std::any_of(v.shown.begin(), v.shown.end(),
                           [&](int i) { return i < int(v.rows.size()) && v.rows[size_t(i)].name == name; });
    };
    constexpr std::string_view example = "lantern_set_brightness";
    auto selected = [&] {
        return v.selected >= 0 && v.selected < int(v.rows.size()) && v.rows[size_t(v.selected)].name == example;
    };
    auto expected = [&] { return !look.expect.empty() && lower(v.query) == look.expect; };
    RSR_TUT_STATE("reengineer.idle", !project_busy(s));
    RSR_TUT_STATE("reengineer.showing.overview", v.tool == 0);
    RSR_TUT_STATE("reengineer.showing.analyze", v.tool == 1);
    RSR_TUT_STATE("reengineer.showing.search", v.tool == 2);
    RSR_TUT_STATE("reengineer.showing.artifact", v.tool == 4);
    RSR_TUT_STATE("reengineer.showing.debugger", v.tool == 5);
    RSR_TUT_STATE("reengineer.showing.memory", v.tool == 6);
    RSR_TUT_STATE("reengineer.showing.correlate", v.tool == 7);
    RSR_TUT_STATE("reengineer.showing.live", v.tool == 8);
    RSR_TUT_STATE("reengineer.hero_open", v.heroOpen);
    RSR_TUT_STATE("reengineer.hero_closed", !v.heroOpen);
    RSR_TUT_STATE("reengineer.log_open", v.logOpen);
    RSR_TUT_STATE("reengineer.log_closed", !v.logOpen);
    RSR_TUT_STATE("reengineer.prop.setup", v.propTab == 1);
    RSR_TUT_STATE("reengineer.prop.modules", v.propTab == 2);
    RSR_TUT_STATE("reengineer.scan.quick", v.scan == 0);
    RSR_TUT_STATE("reengineer.scan.full", v.scan == 1);
    RSR_TUT_STATE("reengineer.scan.custom", v.scan == 2);
    RSR_TUT_STATE("reengineer.mode.pseudocode", v.mode == 0);
    RSR_TUT_STATE("reengineer.mode.strings", v.mode == 1);
    RSR_TUT_STATE("reengineer.mode.symbols", v.mode == 2);
    RSR_TUT_STATE("reengineer.view.list", v.view == 0);
    RSR_TUT_STATE("reengineer.view.graph", v.view == 1);
    RSR_TUT_STATE("reengineer.codetab.pseudocode", v.codeTab == 0);
    RSR_TUT_STATE("reengineer.codetab.xrefs", v.codeTab == 1);
    RSR_TUT_STATE("reengineer.codetab.runtime", v.codeTab == 2);
    RSR_TUT_STATE("reengineer.manual_on", v.manual);
    RSR_TUT_STATE("reengineer.manual_off", !v.manual);
    RSR_TUT_STATE("reengineer.expanded", v.expanded);
    RSR_TUT_STATE("reengineer.decompiled_on", v.decompiledOnly);
    RSR_TUT_STATE("reengineer.decompiled_off", !v.decompiledOnly);
    RSR_TUT_STATE("reengineer.launch_allowed", v.allowRuntime);
    RSR_TUT_STATE("reengineer.registers_allowed", v.allowProbes);
    RSR_TUT_STATE("reengineer.locked", !v.allowRuntime && !v.allowProbes);
    RSR_TUT_STATE("reengineer.target_found", v.targetExists);
    RSR_TUT_STATE("reengineer.target_folder", look.folder);
    RSR_TUT_STATE("reengineer.output_set", !s.values["native/output"].empty());
    RSR_TUT_STATE("reengineer.output_new", look.outputNew);
    RSR_TUT_STATE("reengineer.workers_set", v.manual && number("native/workers") > 0);
    RSR_TUT_STATE("reengineer.memory_valid", number("native/memory") >= 128 && number("native/memory") <= 32768);
    RSR_TUT_STATE("reengineer.hash_length", s.values["native/runtime-hash"].size() == 64);
    RSR_TUT_STATE("reengineer.address_valid",
                  s.values["native/read-address"].starts_with("0x") && s.values["native/read-address"].size() > 2);
    RSR_TUT_STATE("reengineer.report_named", !s.values["native/artifact-report"].empty());
    RSR_TUT_STATE("reengineer.catalog_done", look.catalog && !project_busy(s));
    RSR_TUT_STATE("reengineer.artifact_done", look.artifact && !project_busy(s));
    RSR_TUT_STATE("reengineer.correlate_done", look.correlation && !project_busy(s));
    RSR_TUT_STATE("reengineer.query_expected", expected());
    RSR_TUT_STATE("reengineer.results_expected", expected() && v.mode == look.mode && !v.shown.empty() && !project_busy(s));
    RSR_TUT_STATE("reengineer.example_rows", v.mode != 1 && shown(example) && !project_busy(s));
    RSR_TUT_STATE("reengineer.example_selected", selected());
    RSR_TUT_STATE("reengineer.example_callers", selected() && !v.refs.empty() && !project_busy(s));
}
void native_analysis_workspace_ui(State &s)
{
    auto &v = reengineer_ui();
    ueng_capture_poll(v);
    const auto &m = pui::met();
    const auto &t = pui::tok();
    auto &input = s.values["native/input"];
    auto &output = s.values["native/output"];
    auto &home = s.values["native/ghidra"];
    auto &workers = s.values["native/workers"];
    auto &threads = s.values["native/threads"];
    auto &memory = s.values["native/memory"];
    auto &database = s.values["native/database"];
    if (workers.empty())
        workers = "0";
    if (threads.empty())
        threads = "0";
    if (memory.empty())
        memory = "0";
    ueng_register_palette();
    pui::palette::set_context("reengineer");
    ueng_tutorial(s, v);
    ueng_poll(s, v, false);
    ueng_results(s, v);
    const bool busy = project_busy(s), running = ueng_running(s, v);
    /* palette and menu requests run here, on the UI thread with State at hand */
    if (const int request = std::exchange(v.request, 0))
        project_ui_action(s, [&] {
            switch (request)
            {
            case UengRun:
                if (!running)
                    ueng_run(s, v);
                break;
            case UengCancel:
                ueng_cancel(s);
                break;
            case UengSearch:
                v.focusSearch = true;
                break;
            case UengCatalog:
                if (const char *why = ueng_run_blocked(s, v); *why)
                    throw Error(why);
                ueng_catalog(s, v);
                break;
            case UengXrefs:
                v.codeTab = 1;
                ueng_xrefs(s, v);
                break;
            case UengCopy:
                if (v.selected >= 0 && v.selected < int(v.rows.size()))
                    ImGui::SetClipboardText(v.rows[size_t(v.selected)].body.c_str());
                break;
            case UengChoose: {
                auto f = pick();
                if (!f.empty())
                {
                    input = f;
                    v.polled = -10;
                }
                break;
            }
            case UengHero:
                v.heroOpen = !v.heroOpen;
                break;
            default:
                break;
            }
        });
    /* header: identity strip, module dropdown, Target Findings Runtime menus, target chip, log chip */
    pui::Module next = pui::Module::ReEngineer;
    pui::area_header_begin("reengineer-header", pui::Module::ReEngineer, &next);
    if (pui::header_menu_begin("Target"))
    {
        if (ImGui::MenuItem("Choose binary..."))
            v.request = UengChoose;
        RSR_TUT_TARGET("reengineer.menu.binary");
        if (ImGui::MenuItem("Choose folder..."))
        {
            auto f = pick(true);
            if (!f.empty())
            {
                input = f;
                v.polled = -10;
            }
        }
        RSR_TUT_TARGET("reengineer.menu.folder");
        if (ImGui::MenuItem("Analysis output..."))
        {
            auto f = pick(true);
            if (!f.empty())
            {
                output = f;
                v.polled = -10;
            }
        }
        RSR_TUT_TARGET("reengineer.menu.output");
        ImGui::Separator();
        if (ImGui::MenuItem("Run analysis", nullptr, false, !busy && !input.empty() && !output.empty()))
            v.request = UengRun;
        if (ImGui::MenuItem("Cancel analysis", nullptr, false, busy && !output.empty()))
            v.request = UengCancel;
        RSR_TUT_TARGET("reengineer.menu.cancel");
        if (ImGui::MenuItem("List modules", nullptr, v.tool == 3))
            v.tool = 3;
        if (ImGui::MenuItem("Inspect file", nullptr, v.tool == 4))
            v.tool = 4;
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Findings"))
    {
        ImGui::MenuItem("Decompiled only", nullptr, &v.decompiledOnly);
        RSR_TUT_CONTROL("reengineer.menu.decompiled");
        if (ImGui::MenuItem("Search findings", "S"))
            v.request = UengSearch;
        if (ImGui::MenuItem("Find callers", nullptr, false, v.selected >= 0))
            v.request = UengXrefs;
        if (ImGui::MenuItem("Copy pseudocode", nullptr, false, v.selected >= 0))
            v.request = UengCopy;
        ImGui::Separator();
        if (ImGui::MenuItem("Findings database..."))
        {
            auto f = pick();
            if (!f.empty())
            {
                database = f;
                v.polled = -10;
            }
        }
        RSR_TUT_TARGET("reengineer.menu.database");
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Runtime"))
    {
        if (ImGui::MenuItem("Runtime debugger", "D", v.tool == 5))
            v.tool = 5;
        if (ImGui::MenuItem("Ghidra live debugger", "G", v.tool == 8))
            v.tool = 8;
        if (ImGui::MenuItem("Read memory", "M", v.tool == 6))
            v.tool = 6;
        if (ImGui::MenuItem("Match capture", "R", v.tool == 7))
            v.tool = 7;
        ImGui::Separator();
        if (ImGui::MenuItem("Read a capture...", nullptr, false, !v.captureRun))
            ueng_read_capture(s, v);
        rsr::ui::item_tooltip("Choose the folder of a capture made with ReSource Graphics Debug or ReSource CPU Debug. "
                              "Its report is saved there and opens in your web browser.");
        RSR_TUT_TARGET("reengineer.menu.capture");
        if (ImGui::MenuItem("Export the SDK pak repair..."))
            if (const auto sdk = pick(true); !sdk.empty())
                if (const auto out = pick(false, true); !out.empty())
                    enqueue(s, {"runtime-diagnostics", "sdk-accessor", "--sdk-source", sdk, "--output", out});
        rsr::ui::item_tooltip("Choose the source folder of the SDK, then where to save. RUT writes a repaired copy of "
                              "pakparse.cpp for the raised asset limit. The SDK itself is not changed.");
        ImGui::Separator();
        if (ImGui::MenuItem("Allow launch or attach", nullptr, v.allowRuntime))
        {
            v.allowRuntime = !v.allowRuntime;
            ueng_texts(s, v);
        }
        RSR_TUT_TARGET("reengineer.menu.launch");
        if (ImGui::MenuItem("Allow debug registers", nullptr, v.allowProbes))
        {
            v.allowProbes = !v.allowProbes;
            ueng_texts(s, v);
        }
        RSR_TUT_TARGET("reengineer.menu.registers");
        pui::header_menu_end();
    }
    pui::header_gap();
    if (pui::chip(v.target.c_str(), pui::Tone::Neutral, false, input.empty() ? "Choose a binary" : input.c_str()))
        v.request = UengChoose;
    RSR_TUT_TARGET("reengineer.target_chip");
    pui::HeaderTail tail;
    tail.log_label = v.log.c_str();
    tail.log_tone = v.logOpen ? pui::Tone::Accent : pui::Tone::Dim;
    if (!v.heroOpen)
    {
        tail.primary_label = running ? "Cancel analysis" : "Run analysis";
        tail.primary_icon = running ? pui::Icon::Stop : pui::Icon::Play;
        const char *why = running ? "" : ueng_run_blocked(s, v);
        tail.primary_enabled = !*why;
        tail.primary_tooltip = *why ? why : nullptr;
    }
    const int header = pui::area_header_end(tail);
    if (header & pui::HeaderLogClicked)
        v.logOpen = !v.logOpen;
    if (header & pui::HeaderPrimaryClicked)
        v.request = running ? UengCancel : UengRun;
    if (next != pui::Module::ReEngineer)
    {
        switch_module(s, next);
        return;
    }
    /* single-key tools (left hand), only when no text field owns the keyboard */
    if (!ImGui::GetIO().WantTextInput && ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) &&
        !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt)
    {
        static const ImGuiKey keys[] = {ImGuiKey_O, ImGuiKey_A, ImGuiKey_S, ImGuiKey_C,
                                        ImGuiKey_I, ImGuiKey_D, ImGuiKey_M, ImGuiKey_R, ImGuiKey_G};
        for (int i = 0; i < IM_ARRAYSIZE(keys); ++i)
            if (ImGui::IsKeyPressed(keys[i], false))
            {
                v.tool = i;
                if (i == 2)
                    v.focusSearch = true;
            }
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float propW =
        pui::pane_sides(ImGui::GetCursorScreenPos(), avail, {},
                        {"reengineer.props", m.tab_strip_w + std::clamp(avail.x * .185f, 300 * m.scale, 360 * m.scale),
                         pui::pane_props_least()},
                        m.ribbon_w + pui::pane_form_least())
            .second;
    pui::push_font_small();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_xs});
    static const struct
    {
        pui::Icon icon;
        const char *tip;
    } tools[] = {{pui::Icon::Home, "Overview  O"},          {pui::Icon::Play, "Analyze  A"},
                 {pui::Icon::Search, "Search findings  S"}, {pui::Icon::List, "List modules  C"},
                 {pui::Icon::File, "Inspect file  I"},  {pui::Icon::Target, "Runtime debugger  D"},
                 {pui::Icon::Layers, "Read memory  M"},     {pui::Icon::Link, "Match capture  R"},
                 {pui::Icon::Bolt, "Ghidra live debugger  G"}};
    pui::tool_ribbon_begin("ueng-ribbon", avail.y);
    for (int i = 0; i < IM_ARRAYSIZE(tools); ++i)
    {
        if (i == 1 || i == 5)
            pui::ribbon_gap();
        ImGui::PushID(i);
        if (pui::ribbon_tool("##tool", tools[i].icon, tools[i].tip, v.tool == i))
        {
            v.tool = i;
            if (i == 2)
                v.focusSearch = true;
        }
        RSR_TUT_CONTROL_N("reengineer.tool.", ueng_tutorial_tools[i]);
        ImGui::PopID();
    }
    pui::tool_ribbon_end();
    RSR_TUT_TARGET("reengineer.tools");
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
    ImGui::BeginChild("ueng-center", {std::max(100.f, avail.x - m.ribbon_w - propW), avail.y},
                      ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::BeginChild("analysis-content", {std::max(840 * m.scale, ImGui::GetContentRegionAvail().x),
                                           std::max(640 * m.scale, ImGui::GetContentRegionAvail().y)});
    ueng_hero(s, v, running);
    if (v.heroOpen)
    {
        ueng_stage_cards(s, v, running);
        ImGui::Dummy({0, m.space_s});
    }
    if (v.tool != 0 && v.tool != 2)
    {
        ueng_tool_row(s, v, busy);
        ImGui::Dummy({0, m.space_s});
    }
    /* search row */
    {
        ImGui::PushID("search-row");
        if (v.focusSearch)
        {
            ImGui::SetKeyboardFocusHere();
            v.focusSearch = false;
        }
        const float width = ImGui::GetContentRegionAvail().x;
        pui::search_field("##q", v.query, int(sizeof v.query), "Search findings", nullptr,
                          std::clamp(width - 820 * m.scale, 180 * m.scale, 400 * m.scale));
        const bool submit = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
        ImGui::SameLine(0, m.space_s);
        static const char *const modes[] = {"Pseudocode", "Strings", "Symbols"};
        pui::segmented("mode", &v.mode, modes, 3);
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginDisabled(!v.hasTags);
        ImGui::Checkbox("Tagged only", &v.taggedOnly);
        RSR_TUT_TARGET("reengineer.search.tagged");
        ImGui::EndDisabled();
        if (!v.hasTags && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("None of these results has a tag.");
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginDisabled(busy || database.empty());
        if (pui::icon_button("submit", pui::Icon::Search, "Search findings") || (submit && !busy && !database.empty()))
            project_ui_action(s, [&] { ueng_search(s, v); });
        ImGui::EndDisabled();
        if (busy || database.empty())
            rsr::ui::item_tooltip(busy ? "Another job is running. Wait until it is done."
                                       : "Run an analysis, or choose a findings database in the Findings menu.");
        if (v.decompiledOnly)
        {
            ImGui::SameLine();
            ImGui::Checkbox("Decompiled only", &v.decompiledOnly);
            RSR_TUT_CONTROL("reengineer.search.decompiled");
        }
        static const char *const views[] = {"List", "Call graph"};
        static const pui::Icon viewIcons[] = {pui::Icon::List, pui::Icon::Graph};
        ImGui::SameLine(0, m.space_s);
        if (ImGui::GetContentRegionAvail().x < 210 * m.scale)
            ImGui::NewLine();
        ImGui::SetCursorPosX(ImGui::GetContentRegionMax().x - 210 * m.scale);
        pui::segmented("view", &v.view, views, 2, viewIcons);
        ImGui::PopID();
    }
    ueng_filter(v);
    const ImVec2 workAt = ImGui::GetCursorScreenPos(), workRoom = ImGui::GetContentRegionAvail();
    const ImVec2 work{workRoom.x,
                      pui::pane_sides(workAt, workRoom, {},
                                      {v.logOpen ? "reengineer.log" : nullptr, workRoom.y * .3f, 3 * m.row_h},
                                      6 * m.row_h, m.space_xs, true)
                          .rest};
    if (v.view == 1)
    {
        ImGui::BeginChild("ueng-graph", work);
        ueng_call_graph(v);
        ImGui::EndChild();
        RSR_TUT_TARGET("reengineer.graph");
    }
    else
    {
        const float listW = pui::pane_sides(workAt, work, {"reengineer.results", work.x * .395f, pui::pane_list_least()},
                                            {}, pui::pane_form_least(), m.space_s)
                                .first;
        pui::push_font_title();
        const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_Resizable |
                           ImGuiTableFlags_Hideable | ImGuiTableFlags_SizingFixedFit;
        float inner = std::max(listW - 16 * m.scale, 500 * m.scale);
        if (ImGui::BeginTable("ueng-results", 6, flags, {listW, work.y}, inner))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            const char *labels[] = {"Function", "Name", "Address", "Hits", "Module", "Status"};
            for (int col = 0; col < 6; col++)
            {
                ImGuiTableColumnFlags column = col >= 4 ? ImGuiTableColumnFlags_DefaultHide : 0;
                if (col == 1)
                    column |= ImGuiTableColumnFlags_WidthStretch;
                ImGui::TableSetupColumn(labels[col], column);
            }
            ImGui::TableHeadersRow();
            ImGuiListClipper clip;
            clip.Begin(int(v.shown.size()));
            while (clip.Step())
                for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
                {
                    const int i = v.shown[size_t(n)];
                    auto &r = v.rows[size_t(i)];
                    ImGui::PushID(i);
                    ImGui::TableNextRow(0, 35 * m.scale);
                    const std::string *cells[] = {&r.function, &r.name, &r.address, &r.hits, &r.module, &r.status};
                    bool first = true;
                    for (int col = 0; col < 6; ++col)
                    {
                        if (!ImGui::TableSetColumnIndex(col))
                            continue;
                        if (first)
                        {
                            const auto pos = ImGui::GetCursorScreenPos();
                            if (ImGui::Selectable("##result", v.selected == i, ImGuiSelectableFlags_SpanAllColumns,
                                                  {0, 26 * m.scale}))
                            {
                                if (v.selected != i)
                                {
                                    v.refs.clear();
                                    v.refsFor.clear();
                                }
                                if (ImGui::IsKeyPressed(ImGuiKey_Enter))
                                    v.codeTab = 0;
                                v.selected = i;
                            }
                            RSR_TUT_CONTROL_N("reengineer.row.", r.name);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s  %s\n%s  %s", r.name.c_str(), r.address.c_str(), r.module.c_str(),
                                                  r.status.c_str());
                            ImGui::SetCursorScreenPos(pos);
                            first = false;
                        }
                        ImGui::PushStyleColor(ImGuiCol_Text, col >= 2 ? t.dim : t.text);
                        ImGui::TextUnformatted(cells[col]->c_str());
                        ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem))
                            ImGui::SetTooltip("%s", cells[col]->c_str());
                    }
                    ImGui::PopID();
                }
            ImGui::EndTable();
        }
        pui::pop_font();
        RSR_TUT_TARGET("reengineer.list");
        if (v.shown.empty())
        {
            const ImVec2 r = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddText({r.x + m.pad, r.y + m.row_h * 1.4f}, t.dim,
                                                !v.rows.empty()   ? "A filter hides every result. "
                                                                    "Change the word, the mode or the filters."
                                                : v.databaseFound ? "Type a word and press Enter."
                                                                  : "Nothing to search yet. Run an analysis first.");
        }
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginChild("ueng-code", {0, work.y});
        ueng_code_view(s, v);
        ImGui::EndChild();
        RSR_TUT_TARGET("reengineer.code");
    }
    if (v.logOpen)
    {
        ImGui::BeginChild("ueng-log", {0, 0}, ImGuiChildFlags_Borders);
        pui::section_title("Log");
        pui::push_font_mono();
        ImGui::TextUnformatted(v.rawReport.c_str(), v.rawReport.c_str() + v.rawReport.size());
        pui::pop_font();
        results(s);
        ImGui::EndChild();
        RSR_TUT_TARGET("reengineer.log");
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    /* properties: Protection, Setup, Modules */
    const pui::PropTab ptabs[] = {
        {pui::Icon::Shield, "Runtime protection", v.allowRuntime || v.allowProbes ? 1 : 0, pui::Tone::Warn},
        {pui::Icon::Sliders, "Analysis setup"},
        {pui::Icon::Layers, "Modules", running ? v.jobsTotal - v.jobsDone : 0, pui::Tone::Accent}};
    if (pui::properties_tabs("ueng-props", ptabs, 3, &v.propTab, avail.y))
        v.jump = v.propTab;
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.pad, m.space_s});
    ImGui::BeginChild("inspector", {propW - m.tab_strip_w, avail.y}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (v.jump == 0)
        ImGui::SetScrollY(0);
    {
        pui::section_title("Runtime protection");
        const bool before = v.allowRuntime || v.allowProbes;
        ueng_shield_card("launch", "Launch or attach", v.allowRuntime ? "On: can start or attach to the target"
                                                                      : "Off: no program is started or touched",
                         &v.allowRuntime);
        ueng_shield_card("registers", "Debug registers",
                         v.allowProbes ? "On: can watch up to 4 memory addresses" : "Off: no address is watched",
                         &v.allowProbes);
        if (before != (v.allowRuntime || v.allowProbes))
            ueng_texts(s, v);
        if (v.allowRuntime || v.allowProbes)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.warn);
            ImGui::TextWrapped("%s", v.allowRuntime && v.allowProbes ? "Launch and debug registers on"
                                     : v.allowRuntime                ? "Launch or attach on"
                                                                     : "Debug registers on");
            ImGui::PopStyleColor();
        }
    }
    ImGui::Separator();
    if (v.jump == 1)
        ImGui::SetScrollFromPosY(ImGui::GetCursorPosY(), 0);
    {
        pui::section_title("Analysis setup");
        const float fw = ImGui::GetContentRegionAvail().x;
        const float label = 94 * m.scale;
        auto caption = [&](const char *text) {
            const auto x = ImGui::GetCursorPosX();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", text);
            ImGui::SameLine(x + label);
        };
        caption("Ghidra");
        if (pui::chip(v.ghidraLabel.c_str(),
                      home.empty()    ? pui::Tone::Dim
                      : v.ghidraFound ? pui::Tone::Ok
                                      : pui::Tone::Err,
                      true))
        {
            auto f = pick(true);
            if (!f.empty())
                home = f;
        }
        RSR_TUT_TARGET("reengineer.setup.ghidra");
        caption("Output");
        ImGui::SetNextItemWidth(fw - label - m.icon_button - m.space_xs);
        rsr::ui::path_input("##output", "", &output);
        RSR_TUT_TARGET("reengineer.setup.output");
        ImGui::SameLine(0, m.space_xs);
        if (rsr::browse_icon(true))
        {
            auto f = pick(true);
            if (!f.empty())
                output = f;
        }
        caption("Resources");
        static const char *const res[] = {"Auto", "Manual"};
        int manual = v.manual ? 1 : 0;
        if (pui::segmented("resources", &manual, res, 2))
            v.manual = manual == 1;
        if (v.manual)
        {
            ueng_field("Files at the same time", workers, fw);
            (void)RSR_TUT_STRING("reengineer.setup.workers", &workers);
            rsr::ui::item_tooltip("0 is automatic");
            ueng_field("Threads per file", threads, fw);
            RSR_TUT_TARGET("reengineer.setup.threads");
            rsr::ui::item_tooltip("0 is automatic");
            ueng_field("Memory limit (MiB)", memory, fw);
            (void)RSR_TUT_STRING("reengineer.setup.memory", &memory);
            rsr::ui::item_tooltip("0 is automatic");
        }
        else if (ImGui::IsItemHovered())
            ImGui::SetTooltip("RUT decides how much of the processor and memory to use.");
        if (pui::link_button(v.expanded ? "Fewer options" : "More options"))
            v.expanded = !v.expanded;
        RSR_TUT_CONTROL("reengineer.setup.more");
        if (v.expanded)
        {
            ueng_field("Ghidra installation", home, fw, 2);
            RSR_TUT_TARGET("reengineer.setup.ghidra_path");
            ueng_field("Binary or folder", input, fw, 1);
            ueng_field("Findings database", database, fw, 1);
            RSR_TUT_TARGET("reengineer.setup.database");
            ueng_field("Report file (JSON)", s.values["native/artifact-report"], fw, 1);
        }
    }
    ImGui::Separator();
    if (v.jump == 2)
        ImGui::SetScrollFromPosY(ImGui::GetCursorPosY(), 0);
    v.jump = -1;
    {
        pui::section_title("Modules");
        if (v.modules.empty())
            ImGui::TextWrapped("No run in the output folder yet. Run analysis lists its files here.");
        for (auto &mod : v.modules)
        {
            const float right = ImGui::GetContentRegionMax().x;
            pui::icon(mod.tone == pui::Tone::Ok    ? pui::Icon::Check
                      : mod.tone == pui::Tone::Err ? pui::Icon::Error
                                                   : pui::Icon::Gear,
                      pui::tone_color(mod.tone));
            ImGui::SameLine(0, m.space_s);
            ImGui::TextWrapped("%s", mod.name.c_str());
            RSR_TUT_TARGET_N("reengineer.module.", mod.name);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", ueng_module_text(mod.state).c_str());
            if (ImGui::GetItemRectSize().x + 140 * m.scale < ImGui::GetContentRegionAvail().x)
                ImGui::SameLine(right - 90 * m.scale);
            pui::progress_bar(mod.fraction, 90 * m.scale, mod.tone);
        }
    }
    ImGui::EndChild();
    RSR_TUT_TARGET("reengineer.inspector");
    ImGui::PopStyleVar();
    pui::pop_font();
}
} // namespace universal_internal

bool universal_engineer_status()
{
    auto &s = state();
    if (current_module(s) != ui::Module::ReEngineer)
        return false;
    const auto &v = reengineer_ui();
    const auto &m = ui::met();
    ui::status_hint("S", "Search");
    ImGui::SameLine(0, m.space_l);
    ui::status_hint("Enter", "Open function");
    ImGui::SameLine(0, m.space_l);
    ui::status_hint("O", "Overview");
    if (ImGui::GetWindowWidth() > 920 * m.scale)
    {
        ImGui::SameLine(ImGui::GetWindowWidth() * .48f);
        ImGui::AlignTextToFramePadding();
        if (ueng_running(s, v))
        {
            ImGui::TextDisabled("Analyzing, %d of %d files done", v.jobsDone, v.jobsTotal);
            ImGui::SameLine();
            ui::progress_bar(v.fraction, 90 * m.scale, ui::Tone::Accent);
        }
        else
        {
            ImGui::TextDisabled("%s", v.runStatus.empty() ? "Ready" : ueng_run_text(v.runStatus).c_str());
            RSR_TUT_TARGET("reengineer.status");
        }
        const float x = ImGui::GetWindowWidth() - ImGui::CalcTextSize(v.target.c_str()).x - m.space_l;
        if (x > ImGui::GetWindowWidth() * .8f)
        {
            ImGui::SameLine(x);
            ImGui::TextDisabled("%s", v.target.c_str());
        }
    }
    return true;
}
} // namespace rsr
