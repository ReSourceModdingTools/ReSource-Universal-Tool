// RePort Packages lane (porting_cli). Merge 2026-12-19 split. Owner: P1 UI shell.
#include "report_maps_ui.inl"
// ---------------------------------------------------------------- RePort state
struct PortItem
{
    std::string key, title, subtitle, path, ext, note, source, target, action, status, texture, statusLabel;
    std::string fileSize;
    std::uint64_t guid = 0; // packaged asset sent by ReSearch
    int kind = 5;           // 0 model, 1 material, 2 texture, 3 animation, 4 particles, 5 other
    std::vector<std::string> missing;
    std::vector<int> related;
    ui::Icon icon = ui::Icon::File;
    ui::ThumbKey thumb = 0, textureThumb = 0;
    bool ready = false, converted = false, unsupported = false, selected = false, shown = true, research = false;
    bool attention() const { return !ready || !missing.empty(); }
};
enum PortCommand : int
{
    PortNone,
    PortAddFiles,
    PortAddFolder,
    PortReSearch,
    PortReinspect,
    PortRemoveSelected,
    PortRemoveMissing,
    PortLocateFiles,
    PortLocateFolder,
    PortClear,
    PortUndoRemove,
    PortSelectAll,
    PortSelectNone,
    PortSelectInvert,
    PortSelectAttention,
    PortStart,
    PortCancel,
    PortToggleLog,
    PortSaveLog,
    PortClearLog,
    PortTabAsset,
    PortTabSettings,
    PortTabOutput,
    PortTabSources,
    PortTabHistory,
    PortTabMap,
    PortTabMapLight,
    PortToggleGraph,
    PortStartPage
};
struct PortView
{
    J rows, dependencies;
    std::map<std::string, bool> selected;
    std::string detail = "Select an asset to see its notes.";
    std::string summary = "Add files or a folder to begin";
    size_t awaiting = 0;
    bool inspecting = false, valid = false, dependencyBlocked = false;
    std::string removedFrom;  // the selection before the last Remove or Clear
    std::string runFolder;    // where the last finished port wrote its files
    std::string inspectError; // why the last inspection gave no rows; the added files are still in the selection
    // ui3 view cache: rebuilt only when rows, filter, mode or converted paths change.
    std::vector<PortItem> items;
    std::vector<int> attentionList, readyList;
    unsigned rowsRevision = 1, builtRevision = 0;
    size_t builtConverted = size_t(-1);
    char filter[128]{}, builtFilter[128]{};
    int filterMode = 0, builtMode = -1, attentionCount = 0, readyCount = 0;
    size_t rowsReady = 0;
    bool rowsMissing = false;
    int typeCount[6]{};
    std::string focusKey;
    int focus = -1;
    int tab = 0, depMode = 0;
    bool captureWait = false; // --ui-capture: RUT_CAPTURE_OPEN paths are queued until their inspection lists rows
    bool logDock = false;
    bool start = true;                  // the start page stands in for the empty queue
    int bench = 0, shownTab = 0;        // lower page: 0 plan, 1 dependencies; the tab the asset page last scrolled to
    int shown = stage::ShowSplit, style = stage::StyleTextured;
    stage::Camera camera;
    std::shared_ptr<const stage::ModelFacts> facts; // of the model on show
    PortRun run;
    PortLog log;
    int labelLines = -1;
    bool settling = false; // a picture of this frame is still being made
    char portLabel[48]{}, logLabel[48]{};
    ui::TextureView inspector;
    std::string inspectorName;
    ui::ThumbKey inspectorFor = 0;
    std::string sourcePackagesText = "\x01", targetPackagesText = "\x01";
    std::vector<std::string> sourcePackages, targetPackages;
    bool paletteRegistered = false;
    PortView()
    {
        rows.SetArray();
        dependencies.SetArray();
    }
};
PortView &port_view()
{
    static PortView view;
    return view;
}
int g_portCommand = PortNone;
void port_leave_start()
{
    port_view().start = false;
}
std::string port_count(std::size_t n, const std::string &one)
{
    return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
}
std::string port_short_name(const std::string &path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
// The queue item as a model of the studio view; empty when it is not one.
stage::ModelSource port_model_source(const PortItem &item)
{
    stage::ModelSource source;
    if (item.ext == ".mdl" || item.ext == ".rmdl")
    {
        if (item.guid)
            source.guid = item.guid;
        else
            source.path = item.path;
    }
    return source;
}
ui::ThumbResult port_thumb(const PortItem &item, ImVec2 size)
{
    if (const auto model = port_model_source(item); !model.empty())
        return stage::model_thumb(model, size);
    const auto &file = item.thumb ? item.path : item.texture;
    if (const auto key = item.thumb ? item.thumb : item.textureThumb)
        return ui::thumbnail(key, [&] {
            ui::ThumbSource source;
            source.file = path_utf8(file);
            source.label = file;
            return source;
        });
    return {};
}
// Takes what the running job wrote since the last frame, on every RePort lane.
void port_follow_log(State &s)
{
    auto &view = port_view();
    std::scoped_lock lock(s.mutex);
    port_read_log(view.log, view.run, s.log, !s.running && s.queue.empty());
}
const std::string &report_log_text()
{
    return port_view().log.text;
}

// Filter-dependent part of the view cache: the visible attention and ready lists plus the focus fallback.
// Typing in the filter rebuilds only this (no file system queries, no relation scan).
std::string port_size(std::uint64_t bytes)
{
    static const char *const units[] = {"bytes", "KB", "MB", "GB"};
    double n = double(bytes);
    int unit = 0;
    for (; n >= 1024 && unit < 3; ++unit)
        n /= 1024;
    char text[32];
    std::snprintf(text, sizeof text, unit && n < 100 ? "%.1f %s" : "%.0f %s", n, units[unit]);
    return text;
}
void port_rebuild_lists(PortView &view)
{
    view.builtMode = view.filterMode;
    std::memcpy(view.builtFilter, view.filter, sizeof view.filter);
    view.attentionList.clear();
    view.readyList.clear();
    for (size_t i = 0; i < view.items.size(); ++i)
    {
        auto &item = view.items[i];
        const bool attention = item.attention();
        item.shown = (view.filterMode != 1 || attention) &&
                     (queue_icontains(item.title, view.filter) || queue_icontains(item.subtitle, view.filter));
        if (!item.shown)
        {
            item.selected = view.selected[item.key] = false; // Remove acts only on rows that can be seen
            continue;
        }
        (attention ? view.attentionList : view.readyList).push_back(int(i));
    }
    view.focus = -1;
    for (size_t i = 0; i < view.items.size(); ++i)
        if (view.items[i].key == view.focusKey)
            view.focus = int(i);
    if (view.focus < 0 && !view.items.empty())
    {
        view.focus = !view.attentionList.empty() ? view.attentionList.front()
                     : !view.readyList.empty()   ? view.readyList.front()
                                                 : 0;
        view.focusKey = view.items[view.focus].key;
    }
}

// Row-dependent part of the view cache: items, file facts, thumbnails, relations and counts.
void port_rebuild(PortView &view, State &s)
{
    std::set<std::string> converted;
    {
        std::scoped_lock lock(s.mutex);
        converted = s.portConvertedPaths;
    }
    view.builtRevision = view.rowsRevision;
    view.builtConverted = converted.size();
    view.items.clear();
    view.items.reserve(view.rows.Size());
    for (auto &row : view.rows.GetArray())
    {
        PortItem item;
        auto id = str(row, "id");
        item.path = str(row, "path");
        item.key = id.empty() ? item.path : id;
        auto name = str(row, "name");
        if (name.empty())
            name = item.path;
        item.title = path_text(path_utf8(name).filename());
        if (item.title.empty())
            item.title = name;
        item.ext = queue_ext(item.path);
        item.subtitle = porting_cell(row, "type");
        item.note = str(row, "note");
        item.source = porting_cell(row, "source_version");
        item.target = porting_cell(row, "target_version");
        item.action = porting_cell(row, "action");
        item.status = porting_cell(row, "status");
        item.texture = str(row, "texture");
        item.research = row.HasMember("_asset") && row["_asset"].IsObject();
        if (item.research)
            item.guid = std::strtoull(str(row["_asset"], "guid").c_str(), nullptr, 16);
        item.ready = item.status == "Ready";
        item.unsupported = item.status == "Unsupported";
        if (row.HasMember("missing_dependencies") && row["missing_dependencies"].IsArray())
            for (auto &value : row["missing_dependencies"].GetArray())
                item.missing.push_back(value.IsString() ? value.GetString() : json(value));
        if (item.missing.empty() && (item.status == "Missing dependencies" || item.status == "Needs dependency"))
            item.ready = false;
        item.converted = converted.contains(item.path);
        item.icon = queue_icon(item.subtitle, item.ext);
        item.kind = item.icon == ui::Icon::Cube                                         ? 0
                    : item.icon == ui::Icon::Material                                   ? 1
                    : item.icon == ui::Icon::Texture                                    ? 2
                    : item.icon == ui::Icon::Sequence || item.icon == ui::Icon::Graph ? 3
                    : item.icon == ui::Icon::ReIgnite                                   ? 4
                                                                                        : 5;
        if (row.HasMember("part_file") && row["part_file"].IsBool() && row["part_file"].GetBool())
            item.kind = 5; // Counted and named as a file, not as 1 more model
        std::error_code ec;
        const auto itemPath = path_utf8(item.path);
        const bool regular = !item.path.empty() && fs::is_regular_file(itemPath, ec);
        if (regular && !item.research)
        {
            const auto bytes = fs::file_size(itemPath, ec);
            if (!ec)
                item.fileSize = port_size(bytes);
        }
        if (regular && queue_thumbable(item.ext))
            item.thumb = ui::thumb_key_file(itemPath);
        if (!item.texture.empty() && queue_thumbable(queue_ext(item.texture)) &&
            fs::is_regular_file(path_utf8(item.texture), ec))
            item.textureThumb = ui::thumb_key_file(path_utf8(item.texture));
        const auto chosen = view.selected.find(item.key);
        item.selected = chosen != view.selected.end() && chosen->second;
        if (item.converted)
            item.statusLabel = "Converted";
        else if (!item.missing.empty())
            item.statusLabel = std::to_string(item.missing.size()) + " missing";
        else if (!item.ready)
            item.statusLabel = item.status.empty() ? "Needs attention" : item.status;
        view.items.push_back(std::move(item));
    }
    // Related queue items: same folder and stem (companions), or the material's base texture. Items are grouped
    // once by case-folded folder+stem and by case-folded path (linear instead of a pairwise scan of the queue);
    // each group lists indices in ascending order, so the merged result keeps the queue order.
    std::vector<std::string> companionKey(view.items.size());
    std::unordered_map<std::string, std::vector<int>> companions, byPath;
    for (size_t j = 0; j < view.items.size(); ++j)
    {
        const auto &b = view.items[j];
        const auto pb = path_utf8(b.path);
        auto stem = path_text(pb.filename());
        stem = stem.substr(0, stem.find('.'));
        if (!stem.empty())
        {
            companionKey[j] = lower(path_text(pb.parent_path())) + '\n' + lower(std::move(stem));
            companions[companionKey[j]].push_back(int(j));
        }
        byPath[lower(b.path)].push_back(int(j));
    }
    static const std::vector<int> none;
    for (size_t i = 0; i < view.items.size(); ++i)
    {
        auto &a = view.items[i];
        const auto *same = &none, *texture = &none;
        if (!companionKey[i].empty())
            same = &companions[companionKey[i]];
        if (!a.texture.empty())
            if (const auto found = byPath.find(lower(a.texture)); found != byPath.end())
                texture = &found->second;
        a.related.reserve(same->size() + texture->size());
        std::set_union(same->begin(), same->end(), texture->begin(), texture->end(), std::back_inserter(a.related));
        a.related.erase(std::remove(a.related.begin(), a.related.end(), int(i)), a.related.end());
    }
    view.attentionCount = view.readyCount = 0;
    for (auto &c : view.typeCount)
        c = 0;
    for (const auto &item : view.items)
    {
        view.typeCount[item.kind]++;
        (item.attention() ? view.attentionCount : view.readyCount)++;
    }
    // Rows decide readiness for the Port button; computed here so the frame loop does not rescan the JSON rows.
    view.rowsReady = 0;
    view.rowsMissing = false;
    for (auto &row : view.rows.GetArray())
    {
        const auto status = str(row, "status");
        const bool missing = (row.HasMember("missing_dependencies") && row["missing_dependencies"].IsArray() &&
                              !row["missing_dependencies"].Empty()) ||
                             status == "Missing dependencies" || status == "Needs dependency";
        view.rowsReady += status == "Ready" && !missing;
        view.rowsMissing |= missing;
    }
    port_rebuild_lists(view);
}

void port_register_palette()
{
    namespace pal = ::rsr::ui::palette;
    struct Def
    {
        const char *id;
        const char *label;
        const char *keywords;
        int command;
        ui::Icon icon;
        pal::Kind kind;
    };
    static const Def defs[] = {
        {"report.add-files", "Add files to port", "import queue", PortAddFiles, ui::Icon::Plus, pal::Kind::Command},
        {"report.add-folder", "Add folder to port", "import queue directory", PortAddFolder, ui::Icon::Folder,
         pal::Kind::Command},
        {"report.research", "Add assets saved by ReSearch", "import selection request file", PortReSearch, ui::Icon::Download,
         pal::Kind::Command},
        {"report.reinspect", "Check the queue again", "rescan refresh reinspect", PortReinspect, ui::Icon::Refresh, pal::Kind::Command},
        {"report.remove-selected", "Remove selected assets", "delete queue", PortRemoveSelected, ui::Icon::Trash,
         pal::Kind::Command},
        {"report.remove-missing", "Remove assets with missing files", "delete blocked", PortRemoveMissing,
         ui::Icon::Trash, pal::Kind::Command},
        {"report.locate-files", "Locate missing files", "dependencies find", PortLocateFiles, ui::Icon::Locate,
         pal::Kind::Command},
        {"report.locate-folder", "Locate a folder of missing files", "dependencies missing find", PortLocateFolder,
         ui::Icon::Folder, pal::Kind::Command},
        {"report.clear", "Clear port queue", "empty reset", PortClear, ui::Icon::Close, pal::Kind::Command},
        {"report.undo-remove", "Bring back removed assets", "undo restore queue", PortUndoRemove, ui::Icon::Refresh,
         pal::Kind::Command},
        {"report.select-all", "Select all queued assets", "selection", PortSelectAll, ui::Icon::Check,
         pal::Kind::Command},
        {"report.select-none", "Select no queued assets", "selection deselect", PortSelectNone, ui::Icon::Minus,
         pal::Kind::Command},
        {"report.select-invert", "Invert queue selection", "selection", PortSelectInvert, ui::Icon::Refresh,
         pal::Kind::Command},
        {"report.select-attention", "Select assets that need attention", "selection missing unsupported",
         PortSelectAttention, ui::Icon::Warning, pal::Kind::Command},
        {"report.port", "Port queued assets", "start convert run", PortStart, ui::Icon::Play, pal::Kind::Command},
        {"report.cancel", "Cancel port", "stop abort", PortCancel, ui::Icon::Stop, pal::Kind::Command},
        {"report.log", "Show port log", "output messages", PortToggleLog, ui::Icon::Log, pal::Kind::Panel},
        {"report.save-log", "Save port log", "export", PortSaveLog, ui::Icon::Download, pal::Kind::Command},
        {"report.clear-log", "Clear port log", "", PortClearLog, ui::Icon::Close, pal::Kind::Command},
        {"report.tab-asset", "Asset properties", "facts note locate", PortTabAsset, ui::Icon::Cube, pal::Kind::Panel},
        {"report.tab-settings", "Port settings", "target materials physics lods deduplicate camo", PortTabSettings,
         ui::Icon::Sliders, pal::Kind::Panel},
        {"report.tab-output", "Port output", "package folder pack rpak repackage", PortTabOutput, ui::Icon::Folder,
         pal::Kind::Panel},
        {"report.tab-sources", "Material package sources", "rpak vpk source target packages", PortTabSources,
         ui::Icon::Layers, pal::Kind::Panel},
        {"report.tab-history", "Port history", "runs jobs log", PortTabHistory, ui::Icon::Clock, pal::Kind::Panel},
        {"report.graph", "Toggle dependency graph or strip", "dependencies view", PortToggleGraph, ui::Icon::Graph,
         pal::Kind::Panel},
        {"report.convert-map", "Convert an installed TF|2 map", "whole level bsp mp_ delivery", PortTabMap, ui::Icon::Cube,
         pal::Kind::Command},
        {"report.map-light", "TF|2 menu light for a Season 3 map", "lobby frontend lighting spotlights", PortTabMapLight,
         ui::Icon::Sun, pal::Kind::Command},
        {"report.start", "Port start page", "home welcome", PortStartPage, ui::Icon::Home, pal::Kind::Panel},
    };
    for (const auto &def : defs)
    {
        pal::Entry e;
        e.id = def.id;
        e.label = def.label;
        e.group = "RePort";
        e.keywords = def.keywords;
        e.context = "report";
        e.kind = def.kind;
        e.icon = def.icon;
        const int command = def.command;
        e.run = [command] {
            auto &s = state();
            s.workspace = true;
            s.page = PortingPage;
            s.focus = true;
            g_portCommand = command;
        };
        pal::add(std::move(e));
    }
}

// Parts of the settings panel a tutorial step asked to see open; used once where they are drawn.
bool g_portTutorialMore = false;
std::string g_portMapBlock; // delivery, map or light: the map block of the Output tab to open
std::string g_portTutorialQueue; // queue request that waits for a running inspection
std::string g_portTutorialSource; // source package request that waits for the same
std::function<void()> port_tutorial_snapshot()
{
    const auto &view = port_view();
    return [tab = view.tab, depMode = view.depMode, logDock = view.logDock, bench = view.bench, start = view.start] {
        auto &view = port_view();
        view.tab = tab;
        view.depMode = depMode;
        view.logDock = logDock;
        view.bench = bench;
        view.start = start;
        g_portTutorialMore = false;
        g_portMapBlock.clear();
    };
}
void port_tutorial_show(std::string_view name)
{
    auto &view = port_view();
    view.logDock = name == "log";
    view.start = false;
    view.bench = name == "strip" || name == "deps" ? 1 : 0;
    view.shownTab = -1; // scroll to the asked part again
    if (name == "strip" || name == "deps")
        view.depMode = name == "strip";
    const bool map = name == "delivery" || name == "map" || name == "light";
    view.tab = name == "settings" || name == "more"     ? 1
               : name == "output" || map ? 2
               : name == "sources"                      ? 3
               : name == "history"                      ? 4
                                                        : 0;
    g_portTutorialMore = name == "more";
    g_portMapBlock = map ? name : std::string_view();
}
// True when the queue holds only files of the tutorial workspace.
bool port_tutorial_selection(const std::string &selection)
{
    J d;
    d.Parse(selection.c_str());
    if (d.HasParseError() || !d.IsObject() || !d.HasMember("files") || !d["files"].IsArray() || d["files"].Empty())
        return false;
    if (d.HasMember("assets") && d["assets"].IsArray() && !d["assets"].Empty())
        return false;
    for (auto &file : d["files"].GetArray())
        if (!file.IsString() || !ui::tutorial::in_workspace(path_utf8(file.GetString())))
            return false;
    return true;
}
void porting_ui(State &s)
{
    auto &view = port_view();
    auto &values = s.values;
    auto pref = [&](const char *name, const char *initial = "") -> std::string & {
        return values.try_emplace(std::string("porting/native/") + name, initial).first->second;
    };
    auto &selectionText =
        pref("selection", port_selection::kEmpty);
    auto &output = pref("output");
    const auto defaultOutput = path_text(rsr::workspace_root() / "projects" / "ported", false);
    const auto outputFolder = [&] { return output.empty() ? defaultOutput : output; };
    auto &name = pref("name", "ported_assets");
    auto &target = pref("target", "apex-s3");
    auto &physics = pref("physics", "omit");
    auto &policy = pref("material-policy", "compatible");
    auto checkbox = [&](const char *label, const char *key, bool initial) {
        auto &text = pref(key, initial ? "true" : "false");
        bool checked = text == "true";
        if (!ImGui::Checkbox(label, &checked))
            return false;
        text = checked ? "true" : "false";
        return true;
    };
    auto parseSelection = [&]() {
        auto d = port_selection::parse(selectionText, "The list of assets to port is damaged");
        if (d.HasMember("asset") && d["assets"].Empty())
        {
            port_selection::add(d, "assets", d["asset"]);
            d.RemoveMember("asset");
        }
        return d;
    };
    auto hasSources = [&]() {
        auto d = parseSelection();
        return !d["files"].Empty() || !d["assets"].Empty();
    };
    auto mergeRequest = [&](const std::string &file) {
        const auto request = port_selection::parse(read(path_utf8(file)), "The file holds no list of assets");
        auto d = parseSelection();
        port_selection::merge(d, request);
        selectionText = json(d);
    };
    auto requestPath = rsr::workspace_root() / "projects" / "porting-native-selection.json";
    auto command = [&](bool inspect) {
        auto d = parseSelection();
        write(requestPath, json(d));
        std::vector<std::string> args{"porting",
                                      inspect ? "inspect" : "port",
                                      "--request",
                                      path_text(requestPath, false),
                                      "--target",
                                      target,
                                      "--physics",
                                      physics,
                                      "--material-policy",
                                      policy,
                                      pref("deduplicate", "true") == "true" ? "--deduplicate" : "--no-deduplicate",
                                      "--json"};
        for (auto kind : {"source", "target"})
        {
            J list;
            list.Parse(pref((std::string(kind) + "-packages").c_str(), "[]").c_str());
            if (!list.IsArray())
                throw Error("Invalid material package list");
            for (auto &package : list.GetArray())
            {
                if (!package.IsString())
                    throw Error("Package paths must be text");
                args.push_back(std::string("--") + kind + "-package");
                args.push_back(package.GetString());
            }
        }
        const auto packer = effective_pack_tool(s);
        if (!packer.empty())
            args.insert(args.end(), {"--repak", packer});
        if (pref("verbose", "false") == "true")
            args.push_back("--verbose");
        args.insert(args.end(), {"--model-workers", "auto", "--model-executor", "process"});
        if (!inspect)
        {
            args.insert(args.end(), {"--events", "--output", outputFolder(), "--name", name});
            if (pref("pack", "true") == "true")
                args.push_back("--pack");
            if (!pref("camo-list").empty())
                args.insert(args.end(), {"--camo-list", pref("camo-list")});
        }
        return args;
    };
    const bool busy = s.running || !s.queue.empty() || view.awaiting != 0;
    auto rescan = [&]() {
        {
            std::scoped_lock lock(s.mutex);
            s.portConvertedPaths.clear();
        }
        view.valid = false;
        view.run = {};
        view.start = false;
        view.selected.clear();
        view.dependencyBlocked = false;
        view.inspectError.clear();
        view.dependencies.SetArray();
        ++view.rowsRevision;
        if (!hasSources())
        {
            view.rows.SetArray();
            view.summary = "Add files or a folder, or send an asset here from ReSearch.";
            return;
        }
        view.inspecting = true;
        view.summary = "Checking what each file is and whether it can be ported...";
        view.awaiting = s.completed.load() + s.queue.size() + 1;
        enqueue(s, command(true));
    };
    // Only consume this view's completed command; unrelated tool reports must not replace its queue.
    if (view.awaiting && s.completed.load() >= view.awaiting)
    {
        view.awaiting = 0;
        port_run_end(view.run);
        ++view.rowsRevision;
        std::string outputText;
        {
            std::scoped_lock lock(s.mutex);
            outputText = s.reports[0];
        }
        J result;
        bool parsed = false;
        for (size_t at = 0; (at = outputText.find('{', at)) != std::string::npos; ++at)
        {
            result.Parse<rapidjson::kParseStopWhenDoneFlag>(outputText.c_str() + at);
            if (!result.HasParseError() && result.IsObject() &&
                (result.HasMember("schema") || result.HasMember("status") || result.HasMember("error")))
            {
                parsed = true;
                break;
            }
        }
        if (parsed && result.HasMember("dependency_errors") && result["dependency_errors"].IsArray())
        {
            view.dependencies.CopyFrom(result["dependency_errors"], view.dependencies.GetAllocator());
            view.dependencyBlocked = !view.dependencies.Empty();
        }
        if (ui::tutorial::g_live && view.inspecting && port_tutorial_selection(selectionText))
            RSR_TUT_EVENT("report.inspected");
        if (ui::tutorial::g_live && !view.inspecting && port_tutorial_selection(selectionText))
            RSR_TUT_EVENT("report.port_done");
        if (view.inspecting)
        {
            view.rows.SetArray();
            if (parsed && result.HasMember("rows") && result["rows"].IsArray())
            {
                view.rows.CopyFrom(result["rows"], view.rows.GetAllocator());
                view.valid = true;
            }
            view.summary = view.valid ? "Look through the queue, then press Port."
                                      : "The check stopped. The log says why.";
            if (!view.valid)
                view.inspectError = parsed && result.HasMember("error") ? porting_cell(result, "error")
                                    : "The check ended early. The last lines of the log say why.";
        }
        else
        {
            // A port the project already has is answered with the files of the earlier one.
            const bool reused = parsed && s.result == 0 && str(result, "cache") == "hit";
            // Some of the assets could not be ported. The others are, and the port read them back.
            std::map<std::string, std::string> failed;
            const bool partial = parsed && str(result, "status") == "partial" && result.HasMember("failed") &&
                                 result["failed"].IsArray();
            if (partial)
                for (const auto &item : result["failed"].GetArray())
                    failed[str(item, "id")] = str(item, "reason");
            const auto ported = std::to_string(view.rows.Size() - std::min<std::size_t>(failed.size(), view.rows.Size())) +
                                " of " + port_count(view.rows.Size(), "asset") + " ported";
            const auto rpak = parsed ? str(result, "rpak") : std::string();
            const auto warnings = parsed && result.HasMember("warnings") && result["warnings"].IsArray()
                                      ? result["warnings"].Size()
                                      : 0u;
            view.runFolder = parsed ? str(result, "run") : std::string();
            view.summary = reused    ? "This port ran before. Its files are used again."
                           : partial ? ported + ". Select a row under Needs attention to see why it was left out."
                           : parsed && str(result, "status") == "complete"
                               ? ported + (rpak.empty() ? "" : " and packed in " + port_short_name(rpak)) + "." +
                                     (warnings ? " The log has " + port_count(warnings, "note") + "." : "")
                               : "The port stopped. The log says why.";
            if (parsed && (s.result == 0 || partial) && result.HasMember("camos") && result["camos"].IsObject() &&
                result["camos"].HasMember("note"))
                view.summary += " It has camos. " + str(result["camos"], "note");
            if (s.result != 0 && !partial)
                view.valid = false;
            if (partial || (parsed && str(result, "status") == "complete" && s.result == 0))
            {
                std::scoped_lock lock(s.mutex);
                auto &allocator = view.rows.GetAllocator();
                for (auto &row : view.rows.GetArray())
                    if (const auto it = failed.find(str(row, "id")); it != failed.end())
                    {
                        if (row.HasMember("status"))
                            row["status"].SetString("Not ported", allocator);
                        if (row.HasMember("note"))
                            row["note"].SetString(it->second.c_str(), allocator);
                    }
                    else if (str(row, "status") == "Ready")
                        s.portConvertedPaths.insert(str(row, "path"));
                for (std::size_t i = view.run.place; partial && i < s.history.size(); ++i)
                    if (auto &run = s.history[i]; run.command == "porting" && !run.looked)
                    {
                        run.note = ported;
                        break;
                    }
            }
        }
        if (parsed && result.HasMember("error"))
            view.detail = porting_cell(result, "error");
        // A conversion can discover dependencies only after package export. Reflect
        // those runtime errors back into the same rows so their removal is real.
        for (auto &event : view.dependencies.GetArray())
        {
            if (!event.IsObject() || !event.HasMember("assets") || !event["assets"].IsArray())
                continue;
            for (auto &asset : event["assets"].GetArray())
            {
                for (auto &row : view.rows.GetArray())
                {
                    auto assetPath = str(asset, "path"), rowPath = str(row, "path");
                    bool matches = !assetPath.empty() && !_stricmp(assetPath.c_str(), rowPath.c_str());
                    for (auto key : {"id", "original_id", "source_id", "_origin_id", "_original_id"})
                    {
                        auto id = str(asset, key);
                        if (!id.empty() && id == str(row, "id"))
                            matches = true;
                    }
                    if (!matches)
                        continue;
                    auto &allocator = view.rows.GetAllocator();
                    if (row.HasMember("status"))
                        row["status"].SetString("Missing dependencies", allocator);
                    if (row.HasMember("note"))
                    {
                        auto note = str(asset, "note");
                        if (note.empty())
                            note = "Locate the missing files. The queue is then checked again.";
                        row["note"].SetString(note.c_str(), allocator);
                    }
                    if (asset.HasMember("missing_dependencies"))
                    {
                        V missing;
                        missing.CopyFrom(asset["missing_dependencies"], allocator);
                        if (row.HasMember("missing_dependencies"))
                            row["missing_dependencies"] = std::move(missing);
                        else
                            row.AddMember("missing_dependencies", missing, allocator);
                    }
                }
            }
        }
        view.inspecting = false;
    }
    // The host transfers RSX requests through the existing action fields.
    if (auto incoming = values.find("porting/inspect/request");
        !busy && incoming != values.end() && !incoming->second.empty())
    {
        const auto request = port_selection::take(incoming->second);
        try
        {
            mergeRequest(request);
            rescan();
        }
        catch (const std::exception &e)
        {
            // The lane stays usable with what it had.
            s.error = "The assets sent from ReSource ReSearch could not be added: " + std::string(e.what());
        }
    }
    auto addPaths = [&](bool folder) {
        std::vector<std::string> paths;
        if (!s.dropped[0].empty())
            paths.swap(s.dropped[0]);
        else if (folder)
        {
            auto path = pick(true);
            if (!path.empty())
                paths.push_back(path);
        }
        else
            paths = porting_pick_files();
        if (paths.empty())
            return;
        auto d = parseSelection();
        auto &allocator = d.GetAllocator();
        for (auto &path : paths)
        {
            bool exists = false;
            for (auto &old : d["files"].GetArray())
                if (old.IsString() && _stricmp(old.GetString(), path.c_str()) == 0)
                    exists = true;
            if (!exists)
                d["files"].PushBack(V(path.c_str(), allocator), allocator);
        }
        selectionText = json(d);
        rescan();
    };
    if (!busy && !s.dropped[0].empty())
        addPaths(false);
    auto rowKey = [](const V &row) {
        auto id = str(row, "id");
        return id.empty() ? str(row, "path") : id;
    };
    auto missing = [](const V &row) {
        return (row.HasMember("missing_dependencies") && row["missing_dependencies"].IsArray() &&
                !row["missing_dependencies"].Empty()) ||
               str(row, "status") == "Missing dependencies" || str(row, "status") == "Needs dependency";
    };
    auto removeRows = [&](bool dependencyOnly) {
        const auto rows = view.rows.GetArray();
        const auto before = selectionText;
        const auto leaves = [&](const auto &row) {
            return dependencyOnly ? missing(row) : view.selected[rowKey(row)];
        };
        if (std::none_of(rows.begin(), rows.end(), leaves))
            return;
        auto d = parseSelection();
        auto &allocator = d.GetAllocator();
        V files(rapidjson::kArrayType), assets(rapidjson::kArrayType);
        for (auto &row : rows)
        {
            if (leaves(row))
                continue;
            if (row.HasMember("_asset") && row["_asset"].IsObject())
            {
                V asset;
                asset.CopyFrom(row["_asset"], allocator);
                assets.PushBack(asset, allocator);
            }
            else
            {
                auto path = str(row, "path");
                if (!path.empty())
                    files.PushBack(V(path.c_str(), allocator), allocator);
            }
        }
        d["files"] = std::move(files);
        d["assets"] = std::move(assets);
        selectionText = json(d);
        view.removedFrom = before;
        rescan();
    };
    auto clearQueue = [&]() {
        if (hasSources())
            view.removedFrom = selectionText;
        selectionText = port_selection::kEmpty;
        view.rows.SetArray();
        view.dependencies.SetArray();
        view.selected.clear();
        view.valid = false;
        view.dependencyBlocked = false;
        view.inspectError.clear();
        view.summary = "Add files or a folder, or send an asset here from ReSearch.";
        ++view.rowsRevision;
    };
    auto inspectRequest = [&]() {
        auto path = pick();
        if (!path.empty())
        {
            mergeRequest(path);
            rescan();
        }
    };
    // View cache: full rebuild when rows or converted paths change, list-only rebuild when the filter changes.
    auto refreshView = [&] {
        size_t convertedCount = 0;
        {
            std::scoped_lock lock(s.mutex);
            convertedCount = s.portConvertedPaths.size();
        }
        if (view.builtRevision != view.rowsRevision || view.builtConverted != convertedCount)
            port_rebuild(view, s);
        else if (view.builtMode != view.filterMode || std::strcmp(view.builtFilter, view.filter))
            port_rebuild_lists(view);
    };
    refreshView();
    const size_t ready = view.rowsReady;
    const bool missingRows = view.rowsMissing;
    const bool active = s.running || !s.queue.empty() || view.awaiting != 0;
    const bool ownJob = view.awaiting != 0 || jobs_active(s, PortingPage); // only this lane's jobs can be cancelled here
    const auto packer = pack_tool_seen(s);
    const bool packReady = pref("pack", "true") != "true" || !packer.empty();
    // The port makes the ready assets and gives the reason for each of the others.
    const bool canStart = !active && view.valid && ready != 0 && !name.empty() && packReady;
    // Files may have changed since a stopped check or port: the main button then checks them again.
    const bool canCheck = !active && !view.valid && hasSources();
    auto startPort = [&]() {
        if (!canStart)
            return;
        view.summary = "Porting...";
        view.inspecting = false;
        view.runFolder.clear();
        {
            std::scoped_lock lock(s.mutex);
            s.portConvertedPaths.clear();
        }
        view.awaiting = s.completed.load() + s.queue.size() + 1;
        std::size_t place = 0;
        {
            std::scoped_lock lock(s.mutex);
            place = s.history.size();
        }
        enqueue(s, command(false));
        port_run_begin(view.run);
        view.run.place = place;
        view.tab = 4; // the run's steps
        ++view.rowsRevision;
    };
    auto cancelPort = [&]() {
        cancel_jobs(s, PortingPage);
        if (view.inspecting)
            view.inspectError = "The check was cancelled. The added files are still in the queue.";
        view.awaiting = 0;
        view.inspecting = false;
        view.valid = false;
        port_run_end(view.run);
        view.summary = "Cancelled. Press Check again to continue.";
    };
    auto saveLog = [&]() {
        auto path = pick(false, true);
        if (!path.empty())
            write(path_utf8(path), view.log.text);
    };
    auto setSelected = [&](PortItem &item, bool on) {
        item.selected = on;
        view.selected[item.key] = on;
    };
    auto runCommand = [&](int id) {
        const bool locked = active && id != PortCancel && id != PortToggleLog && id != PortSaveLog &&
                            id != PortClearLog && id < PortTabAsset;
        if (locked && id != PortSelectAll && id != PortSelectNone && id != PortSelectInvert &&
            id != PortSelectAttention)
            return;
        switch (id)
        {
        case PortAddFiles:
        case PortLocateFiles:
            addPaths(false);
            break;
        case PortAddFolder:
        case PortLocateFolder:
            addPaths(true);
            break;
        case PortReSearch:
            inspectRequest();
            break;
        case PortReinspect:
            rescan();
            break;
        case PortRemoveSelected:
            removeRows(false);
            break;
        case PortRemoveMissing:
            removeRows(true);
            break;
        case PortClear:
            clearQueue();
            break;
        case PortUndoRemove:
            if (!view.removedFrom.empty())
            {
                selectionText = std::exchange(view.removedFrom, {});
                rescan();
            }
            break;
        case PortSelectAll:
            for (auto &item : view.items)
                setSelected(item, item.shown);
            break;
        case PortSelectNone:
            for (auto &item : view.items)
                setSelected(item, false);
            break;
        case PortSelectInvert:
            for (auto &item : view.items)
                setSelected(item, item.shown && !item.selected);
            break;
        case PortSelectAttention:
            for (auto &item : view.items)
                setSelected(item, item.shown && item.attention());
            break;
        case PortStart:
            startPort();
            break;
        case PortCancel:
            if (ownJob)
                cancelPort();
            break;
        case PortToggleLog:
            view.start = false;
            view.logDock = !view.logDock;
            break;
        case PortSaveLog:
            saveLog();
            break;
        case PortClearLog: {
            std::scoped_lock lock(s.mutex);
            s.log.clear();
        }
        break;
        case PortTabAsset:
        case PortTabSettings:
        case PortTabOutput:
        case PortTabSources:
        case PortTabHistory:
            view.tab = id - PortTabAsset;
            view.shownTab = -1;
            view.start = false;
            break;
        case PortTabMap:
        case PortTabMapLight:
            port_tutorial_show(id == PortTabMap ? "map" : "light");
            break;
        case PortToggleGraph:
            if (view.bench == 1 && !view.logDock)
                view.depMode = view.depMode ? 0 : 1;
            view.bench = 1;
            view.logDock = false;
            break;
        case PortStartPage:
            view.start = true;
            break;
        default:
            break;
        }
    };
    if (!view.paletteRegistered)
    {
        view.paletteRegistered = true;
        port_register_palette();
    }
    ui::palette::set_context("report");
    auto addPackages = [&](const char *kind, const std::vector<std::string> &paths) {
        const bool source = std::string_view(kind) == "source";
        auto &text = pref((std::string(kind) + "-packages").c_str(), "[]");
        J doc;
        doc.Parse(text.c_str());
        const auto refused = port_selection::add_packages(doc, paths, source);
        text = json(doc);
        if (refused.size() < paths.size())
            rescan();
        if (!refused.empty())
        {
            std::string names;
            for (const auto &path : refused)
                names += (names.empty() ? "" : ", ") + path_text(path_utf8(path).filename());
            throw Error("Not added, only RPAK" + std::string(source ? " and VPK" : "") + " packages fit here: " + names);
        }
    };
    auto removePackage = [&](const char *kind) {
        auto &selected = pref((std::string(kind) + "-selected").c_str());
        auto &text = pref((std::string(kind) + "-packages").c_str(), "[]");
        J doc;
        doc.Parse(text.c_str());
        if (!doc.IsArray())
            doc.SetArray();
        for (auto it = doc.Begin(); it != doc.End();)
        {
            if (it->IsString() && selected == it->GetString())
                it = doc.Erase(it);
            else
                ++it;
        }
        selected.clear();
        text = json(doc);
        rescan();
    };
    if (g_portCommand != PortNone)
    {
        const int id = g_portCommand;
        g_portCommand = PortNone;
        runCommand(id);
    }
    if (const char *arg = RSR_TUT_REQUEST("report.queue"))
    {
        view.start = false;
        auto rows = std::make_shared<J>(), dependencies = std::make_shared<J>();
        rows->CopyFrom(view.rows, rows->GetAllocator());
        dependencies->CopyFrom(view.dependencies, dependencies->GetAllocator());
        std::set<std::string> converted;
        {
            std::scoped_lock lock(s.mutex);
            converted = s.portConvertedPaths;
        }
        ui::tutorial::on_exit([rows, dependencies, converted, selection = selectionText, selected = view.selected,
                               detail = view.detail, summary = view.summary, valid = view.valid,
                               inspectError = view.inspectError, removedFrom = view.removedFrom,
                               runFolder = view.runFolder,
                               blocked = view.dependencyBlocked, filter = std::string(view.filter),
                               mode = view.filterMode, focusKey = view.focusKey, waiting = view.awaiting != 0] {
            auto &s = state();
            auto &view = port_view();
            g_portTutorialQueue.clear();
            s.values["porting/native/selection"] = selection;
            view.rows.CopyFrom(*rows, view.rows.GetAllocator());
            view.dependencies.CopyFrom(*dependencies, view.dependencies.GetAllocator());
            view.selected = selected;
            view.detail = detail;
            view.summary = summary;
            view.valid = valid;
            view.inspectError = inspectError;
            view.removedFrom = removedFrom;
            view.runFolder = runFolder;
            view.dependencyBlocked = blocked;
            std::snprintf(view.filter, sizeof view.filter, "%s", filter.c_str());
            view.filterMode = mode;
            view.focusKey = focusKey;
            view.focus = -1;
            view.awaiting = 0; // a result of the practice files is no longer wanted
            view.inspecting = false;
            {
                std::scoped_lock lock(s.mutex);
                s.portConvertedPaths = converted;
            }
            ++view.rowsRevision;
            g_portCommand = waiting ? PortReinspect : PortNone;
        });
        const std::string_view request(arg);
        if (request != "keep" && !(request == "empty" && view.awaiting && port_tutorial_selection(selectionText)))
            g_portTutorialQueue = request;
    }
    if (!g_portTutorialQueue.empty() && !s.running && s.queue.empty() && view.awaiting == 0)
    {
        const auto request = std::exchange(g_portTutorialQueue, {});
        clearQueue();
        view.filter[0] = 0;
        view.filterMode = 0;
        if (request == "picture" || request == "folder")
        {
            const auto source = ui::tutorial::example(request == "picture" ? "report/queue/materials/tutorial/tutorial_tile.vtf" : "report/queue");
            s.dropped[0] = {path_text(source, false)};
            addPaths(false);
        }
        else if (request == "missing" || request == "complete")
        {
            // Both run the real add and the real inspection. The crate of report_models/missing has no material next to it.
            const auto model = std::filesystem::path("models") / "props" / "crate.mdl";
            const auto folder = ui::tutorial::example(request == "missing" ? "report_models/missing" : "report_models/export");
            s.dropped[0].clear();
            if (request == "missing")
                s.dropped[0].push_back(
                    path_text(ui::tutorial::example("report/queue/materials/tutorial/tutorial_tile.vtf"), false));
            s.dropped[0].push_back(path_text(folder, false));
            addPaths(false);
            view.focusKey = path_text(folder / model, false);
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("report.set"))
    {
        std::map<std::string, std::optional<std::string>> before;
        for (auto key : {"name", "output", "pack", "verbose", "source-packages", "source-selected"})
        {
            const auto full = std::string("porting/native/") + key;
            const auto it = values.find(full);
            before[full] = it == values.end() ? std::nullopt : std::optional(it->second);
        }
        ui::tutorial::on_exit([before] {
            g_portTutorialSource.clear();
            for (const auto &[key, text] : before)
                if (text)
                    state().values[key] = *text;
                else
                    state().values.erase(key);
        });
        const std::string_view request(arg);
        const auto folder = path_text(ui::tutorial::workspace() / "report" / "output", false);
        if (request == "practice")
        {
            name = "tutorial_port";
            output = folder;
            pref("pack", "true") = "false";
        }
        else if (request == "output")
            output = folder;
        else if (request == "pack/off")
            pref("pack", "true") = "false";
        else if (request == "verbose/on")
            pref("verbose", "false") = "true";
        else if (request == "source/list" || request == "source/remove")
            g_portTutorialSource = request;
    }
    // The list may only change while nothing runs, as in the interface.
    if (!g_portTutorialSource.empty() && !s.running && s.queue.empty() && view.awaiting == 0)
    {
        const auto package = path_text(ui::tutorial::example("report/packages/tutorial_client_dir.vpk"), false);
        if (std::exchange(g_portTutorialSource, {}) == "source/list")
            addPackages("source", {package});
        else
        {
            pref("source-selected") = package;
            removePackage("source");
        }
    }

    // Cached header labels (rebuilt only when their numbers change).
    if (view.labelLines != view.log.lines)
    {
        view.labelLines = view.log.lines;
        std::snprintf(view.logLabel, sizeof view.logLabel, view.log.lines ? "Log %d lines" : "Log", view.log.lines);
    }
    std::snprintf(view.portLabel, sizeof view.portLabel,
                  canCheck                                  ? "Check again"
                  : ready == 0                              ? "Port" // a count only of what a click would port
                  : ready != view.rows.Size()               ? "Port %zu of %u assets"
                  : view.builtConverted >= view.rows.Size() ? "Port again"
                  : ready == 1                              ? "Port 1 asset"
                                                            : "Port %zu assets",
                  ready, view.rows.Size());
    const bool porting = active && view.awaiting != 0 && !view.inspecting;
    const bool startPage = view.start && view.items.empty() && !active && !view.logDock;
    const auto &t = ui::tok();
    const auto &m = ui::met();
    // ---------------------------------------------------------------- header
    ui::Module next = ui::Module::RePort;
    auto header = [&] {
        ui::area_header_begin("report-header", ui::Module::RePort, &next);
        if (ui::header_menu_begin("Add"))
        {
            if (ImGui::MenuItem("Files...", nullptr, false, !active))
                runCommand(PortAddFiles);
            if (ImGui::MenuItem("Folder...", nullptr, false, !active))
                runCommand(PortAddFolder);
            if (ImGui::MenuItem("Assets saved by ReSearch...", nullptr, false, !active))
                runCommand(PortReSearch);
            ImGui::Separator();
            if (ImGui::MenuItem("An installed TF|2 map..."))
                runCommand(PortTabMap);
            if (ImGui::MenuItem("The light of a TF|2 menu map..."))
                runCommand(PortTabMapLight);
            ui::header_menu_end();
        }
        if (startPage)
        {
            report_lane_strip(s, true);
            ui::HeaderTail tail;
            tail.primary_label = "Add assets";
            tail.primary_icon = ui::Icon::Plus;
            tail.primary_enabled = true;
            tail.primary_tooltip = "Choose files to port";
            if (ui::area_header_end(tail) & ui::HeaderPrimaryClicked)
                runCommand(PortAddFiles);
            return;
        }
        if (ui::header_menu_begin("Queue"))
        {
            if (ImGui::MenuItem("Check again", nullptr, false, !active))
                runCommand(PortReinspect);
            RSR_TUT_CONTROL("report.menu.reinspect");
            if (ImGui::MenuItem("Remove selected", "Del", false, !active))
                runCommand(PortRemoveSelected);
            RSR_TUT_CONTROL("report.menu.remove_selected");
            if (ImGui::MenuItem("Remove assets with missing files", nullptr, false, !active && missingRows))
                runCommand(PortRemoveMissing);
            RSR_TUT_CONTROL("report.menu.remove_missing");
            if (ImGui::MenuItem("Locate missing files...", "L", false, !active))
                runCommand(PortLocateFiles);
            if (ImGui::MenuItem("Locate a folder of missing files...", nullptr, false, !active))
                runCommand(PortLocateFolder);
            if (ImGui::MenuItem("Clear", nullptr, false, !active))
                runCommand(PortClear);
            RSR_TUT_CONTROL("report.menu.clear");
            if (ImGui::MenuItem("Bring back removed assets", nullptr, false, !active && !view.removedFrom.empty()))
                runCommand(PortUndoRemove);
            if (ImGui::MenuItem("Start page", nullptr, false, view.items.empty() && !active))
                runCommand(PortStartPage);
            ui::header_menu_end();
        }
        if (ui::header_menu_begin("Select"))
        {
            if (ImGui::MenuItem("All"))
                runCommand(PortSelectAll);
            RSR_TUT_CONTROL("report.menu.select_all");
            if (ImGui::MenuItem("None"))
                runCommand(PortSelectNone);
            if (ImGui::MenuItem("Invert"))
                runCommand(PortSelectInvert);
            if (ImGui::MenuItem("Needs attention"))
                runCommand(PortSelectAttention);
            ui::header_menu_end();
        }
        report_lane_strip(s);
        ui::HeaderTail tail;
        tail.log_label = view.logLabel;
        tail.log_tone = view.logDock ? ui::Tone::Accent : ui::Tone::Dim;
        tail.primary_label = ownJob ? "Cancel" : view.portLabel;
        tail.primary_icon = ownJob ? ui::Icon::Stop : canCheck ? ui::Icon::Refresh : ui::Icon::RePort;
        tail.primary_enabled = ownJob || canStart || canCheck;
        const std::string leftOut = "Port the ready assets. " + std::to_string(view.rows.Size() - ready) +
                                    " under Needs attention will be left out";
        tail.primary_tooltip =
            ownJob              ? view.inspecting ? "Stop the check" : "Stop the port"
            : active            ? "Another job is running"
            : canCheck          ? "Read the queued files again"
            : canStart          ? ready == view.rows.Size() ? "Port every queued asset. The original files stay as they are"
                                                            : leftOut.c_str()
            : view.rows.Empty() ? "Add assets to the queue first"
            : !packReady        ? "RePackage was not found. Set its path in Settings, or turn off Pack RPAK"
            : ready == 0        ? missingRows ? "Every asset misses files. Locate them, then port"
                                              : "No asset can be ported yet. Select one to see why"
                                : "Give the package a name under Output";
        const int headerResult = ui::area_header_end(tail);
        if (headerResult & ui::HeaderLogClicked)
            runCommand(PortToggleLog);
        if (headerResult & ui::HeaderPrimaryClicked)
            runCommand(ownJob ? PortCancel : canCheck ? PortReinspect : PortStart);
    };
    refreshView(); // commands above may have changed the rows

    ImGui::PushID("native-porting");
    auto listed = [&](std::string_view file, bool ready) {
        return std::any_of(view.items.begin(), view.items.end(), [&](const PortItem &item) {
            const auto path = path_utf8(item.path);
            return path_text(path.filename()) == file && (!ready || !item.attention()) && ui::tutorial::in_workspace(path);
        });
    };
    RSR_TUT_STATE("report.idle", !active || port_tutorial_selection(selectionText));
    RSR_TUT_STATE("report.queue_empty", view.items.empty() && !active);
    RSR_TUT_STATE("report.tile_ready", listed("tutorial_tile.vtf", true));
    RSR_TUT_STATE("report.folder_listed", listed("tutorial_tile.vtf", false) && listed("tutorial_tile.vmt", false));
    RSR_TUT_STATE("report.notes_listed", listed("notes.txt", false));
    RSR_TUT_STATE("report.notes_removed", listed("tutorial_tile.vtf", false) && !listed("notes.txt", false));
    RSR_TUT_STATE("report.all_selected", !view.items.empty() && std::all_of(view.items.begin(), view.items.end(), [](const PortItem &item) { return item.selected; }));
    RSR_TUT_STATE("report.showing_attention", view.filterMode == 1);
    RSR_TUT_STATE("report.showing_all", view.filterMode == 0);
    RSR_TUT_STATE("report.filter_tile", view.filter[0] && queue_icontains("tutorial_tile", view.filter));
    RSR_TUT_STATE("report.filter_empty", !view.filter[0]);
    RSR_TUT_STATE("report.tab_settings", view.tab == 1);
    RSR_TUT_STATE("report.tab_output", view.tab == 2);
    RSR_TUT_STATE("report.tab_sources", view.tab == 3);
    RSR_TUT_STATE("report.tab_history", view.tab == 4);
    RSR_TUT_STATE("report.log_open", view.logDock);
    RSR_TUT_STATE("report.log_closed", !view.logDock);
    RSR_TUT_STATE("report.strip_view", view.depMode == 1);
    RSR_TUT_STATE("report.missing_listed", port_tutorial_selection(selectionText) && view.rowsMissing);
    RSR_TUT_STATE("report.missing_removed", listed("tutorial_tile.vtf", false) && !view.rowsMissing);
    RSR_TUT_STATE("report.policy_strict", policy == "strict");
    RSR_TUT_STATE("report.policy_compatible", policy != "strict");
    RSR_TUT_STATE("report.name_set", name == "tutorial_port");
    RSR_TUT_STATE("report.output_set", !output.empty() && ui::tutorial::in_workspace(path_utf8(output)));
    RSR_TUT_STATE("report.pack_off", pref("pack", "true") != "true");
    RSR_TUT_STATE("report.practice_ready", listed("tutorial_tile.vtf", true) && !name.empty() && !output.empty() && ui::tutorial::in_workspace(path_utf8(output)) && pref("pack", "true") != "true");
    RSR_TUT_STATE("report.verbose_on", pref("verbose", "false") == "true");
    RSR_TUT_STATE("report.source_listed", pref("source-packages", "[]").find("tutorial_client_dir.vpk") != std::string::npos);
    RSR_TUT_STATE("report.source_removed", pref("source-packages", "[]").find("tutorial_client_dir.vpk") == std::string::npos);
    RSR_TUT_STATE("report.missing_fixed", listed("crate.mdl", true) && !view.rowsMissing);
    header();
    if (next != ui::Module::RePort || s.page != PortingPage)
    {
        ImGui::PopID();
        if (next != ui::Module::RePort)
            switch_module(s, next);
        return;
    }
    refreshView();
    if (startPage)
    {
#include "report_start_ui.inl"
        ImGui::PopID();
        return;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ui::PaneSpec queuePane{"report.package.queue", std::clamp(avail.x * .179f, 300 * m.scale, 420 * m.scale),
                                 ui::pane_list_least()};
    const ui::PaneSpec propsPane{"report.package.props", std::clamp(avail.x * .229f, 350 * m.scale, 520 * m.scale),
                                 ui::pane_form_least()};
    const float height = avail.y;
    const auto panes = ui::pane_sides(ImGui::GetCursorScreenPos(), avail, queuePane, propsPane, ui::pane_form_least());
    const float queueW = panes.first, propsW = panes.second, centreW = panes.rest;
    PortItem *focus = view.focus >= 0 && view.focus < int(view.items.size()) ? &view.items[view.focus] : nullptr;
    auto focusOn = [&](int index) {
        if (index < 0 || index >= int(view.items.size()))
            return;
        view.focus = index;
        view.focusKey = view.items[index].key;
        view.detail = view.items[index].note;
    };
    view.settling = false;
    // --ui-capture: once the inspection listed rows, RUT_CAPTURE_SELECT focuses the first matching row like a click.
    if (view.captureWait && !busy && s.dropped[0].empty() && !view.items.empty())
    {
        view.captureWait = false;
        if (const auto shown = capture_env_text(L"RUT_CAPTURE_VIEW"); !shown.empty())
            port_tutorial_show(shown);
        if (auto &wanted = capture_select(); !wanted.empty())
        {
            for (size_t i = 0; i < view.items.size(); ++i)
                if (queue_icontains(view.items[i].title, wanted.c_str()) ||
                    queue_icontains(view.items[i].subtitle, wanted.c_str()))
                {
                    focusOn(int(i));
                    break;
                }
            wanted.clear();
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, m.space_xs});
#include "report_package_queue.inl"
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("report-centre", {centreW, height}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
#include "report_package_stage.inl"
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
#include "report_package_props.inl"
    ImGui::PopStyleVar();
    ImGui::PopID();
}

/* Headless page render for `ui-kit-self-test out.png` with RSR_UI_KIT_PAGE=report: the lane with the files named by
   RUT_CAPTURE_OPEN, or as it opens when none are named. */
bool report_capture_open(State &s, int page); // report_shell_ui.inl
void report_ui_test_page(int, int frame)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = PortingPage;
    if (const int tool = catalog_tool_index(s, "porting"); tool >= 0)
        s.tool = tool;
    if (frame == 0)
        report_capture_open(s, PortingPage);
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    porting_ui(s);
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
        std::fprintf(stderr, "report page: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", total / 8, worst);
}
const bool reportTestPageRegistered = (ui::register_test_page("report", &report_ui_test_page), true);
