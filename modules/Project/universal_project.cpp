// Project workspace and its capture fixtures, compiled as their own translation unit (was universal_project_ui.inl part 2).
#define RUT_UNIVERSAL_TU_PROJECT
#include "foundation/dialogs.hpp"
#include "foundation/map_parallel.hpp"
#include "app/universal_internal.hpp"
#include "app/universal_project_internal.hpp"
#include "foundation/ui_tutorial.hpp"
#include "formats/scratch.hpp"
namespace rsr
{
namespace universal_internal
{
/* -------------------------------------------------------- Project node graph (design 4.5, mockup_project_nodes) */
constexpr float projectNodeWidth = 218.f, projectHeaderHeight = 32.f, projectColumnGap = 68.f, projectRowGap = 40.f;
struct ProjectNode
{
    int kind = 0; /* 0 asset, 1 tool job, 2 more */
    unsigned index = 0;
    int layer = 0;
    ImVec2 pos{}, size{};
    std::string key, title, sub, status;
    pui::Tone tone = pui::Tone::Dim;
    bool dashed = false, image = false;
    pui::Icon icon = pui::Icon::File;
    std::string path;
    pui::ThumbKey thumb = 0;
    int branch = -1, inputs = 0; /* workflow box; wires into it */
    bool inner = false;          /* drawn inside the workflow box */
};
/* 1 token of a job's command. An open one is a disconnected input: it keeps the path it held. */
struct ProjectArg
{
    std::string text, id; /* id: the asset a wire edit put here */
    bool open = false;
};
/* 1 way to wire an asset into a job's command. */
struct ProjectChoice
{
    enum Op
    {
        Open,
        Add,
        Replace,
        Link /* a file named inside another file: job is the asset that names it, option the asset it names now */
    };
    unsigned asset = 0, job = 0;
    Op op = Open;
    size_t at = 0;
    std::string option;
    bool equals = false;
    std::string label;
    bool write = false; /* the job writes the asset instead of reading it */
};
/* 1 undo step. */
struct ProjectChange
{
    struct Place
    {
        std::string view, key;
        std::optional<ImVec2> before, after;
    };
    struct Wire
    {
        std::string job;
        std::optional<std::vector<ProjectArg>> before, after;
    };
    struct Link
    {
        std::string asset, before, after; /* the paths it names */
    };
    std::vector<Place> places;
    std::vector<Wire> wires;
    std::vector<Link> links;
};
struct ProjectUi
{
    int view = 0, propTab = 0, request = 0;
    ImVec2 pan{0, 0};
    float zoom = 1;
    bool frame = false, focusFrame = true, focusAdd = false;
    std::string indexFile;
    fs::file_time_type indexStamp{};
    bool indexed = false;
    std::unordered_map<std::string, unsigned> artifactAt, jobAt;
    std::vector<std::vector<unsigned>> consumers, inputOf; /* jobs reading an asset; assets listing it as an input */
    std::vector<unsigned> staleJobs, recentJobs;
    std::vector<std::string> jobLabels, jobTimes;
    int ready = 0, stale = 0, edited = 0, failed = 0;
    struct Branch
    {
        ImVec2 lo, hi;
        std::string title;
        int first = -1, count = 0;
        ImVec2 innerLo{FLT_MAX, FLT_MAX}, innerHi{};
        std::vector<int> nodes;
    };
    std::vector<Branch> branches;
    bool importGrid = false, validGraph = false, overview = false, grouped = true, captureDemo = false;
    std::string focus, builtFocus;
    fs::file_time_type builtStamp{};
    std::vector<ProjectNode> nodes;
    struct Edge
    {
        int from, to;
        float in = 0; /* height of its port on the node it enters */
        signed char open = -1; /* can be rewired: -1 not tested, 0 fixed, 1 yes */
        ImVec4 box{};
    };
    std::vector<Edge> edges;
    ImVec2 lo{}, hi{};
    /* Graph editing. Places are kept per view, because a focused graph is laid out around its own node. */
    struct View
    {
        std::unordered_map<std::string, ImVec2> places;
        std::unordered_set<std::string> expanded;
    };
    std::map<std::string, View> views;
    std::map<std::string, std::vector<ProjectArg>> wires; /* edited command per job */
    std::unordered_map<std::string, std::vector<std::string>> wiredInputs, wiredOutputs;
    std::unordered_map<std::string, std::string> madeBy; /* assets whose writer a wire edit changed */
    std::map<std::string, std::string> follow;           /* a rewired job and the newer run that took over from it */
    std::vector<unsigned> staleProducers;
    std::deque<ProjectChange> undo, redo;
    rsr::map::Task<void> saving;
    bool saveCommands = false; /* the saved wires are from before workflows could run them */
    bool editsUnread = false, rebuild = false, whole = false, canOverview = false;
    std::string framedFocus;
    std::unordered_map<std::string, int> nodeAt;
    std::vector<ImVec4> boxes, mini;
    std::vector<int> inStart, inEdges, outStart, outEdges, visible;
    unsigned buildId = 0;
    /* Selection and the drag in progress, by node key so a refresh in the middle keeps them. */
    enum Drag
    {
        DragNone,
        DragPan,
        DragNodes,
        DragBox,
        DragWire
    };
    std::unordered_set<std::string> picked;
    std::string wireSelFrom, wireSelTo;
    int drag = DragNone, hotEdge = -1;
    bool dragMoved = false, wireBack = false;
    ImVec2 dragStart{};
    std::vector<std::pair<std::string, ImVec2>> dragNodes;
    std::string pressNode, wireFrom, wireCut; /* wireCut: the job whose input the wire was pulled off */
    std::unordered_set<std::string> loop;
    std::vector<signed char> fits; /* per node for this drag: -1 not tested, 0 no, 1 yes */
    unsigned fitsBuild = 0;
    std::vector<ProjectChoice> choices;
    std::optional<ImVec2> dropAt;
    std::string choiceCut;
    struct PickRow
    {
        unsigned index;
        std::string label;
    };
    std::vector<PickRow> pick;
    char pickFilter[128] = {};
    bool pickStale = false;
    std::string menuNode;
    int selectedNode = -1;
    std::string selectedJob;
    std::vector<unsigned> shown;
    std::string shownFilter;
    bool shownValid = false;
    std::string detailFor;
    std::vector<unsigned> usedBy, history;
    std::vector<std::string> sendLabels;
    std::string editHint, downstream, nodeKind, statusLabel;
    pui::Tone statusTone = pui::Tone::Dim;
    bool edit = false, needsRerun = false;
    float runningProgress = -1;
    std::string footer, runningLabel, fileName, nodesLabel, jobsLabel, staleLabel, recipeName, recipeFor;
    char filter[128] = {}, addFilter[64] = {}, zoomText[16] = "100%";
};
ProjectUi &project_ui()
{
    static ProjectUi v;
    return v;
}
pui::Tone project_artifact_status(const V &a, const char *&label, bool &dashed)
{
    const std::string_view st = ueng_cstr(a, "status");
    dashed = false;
    if (st == "running")
    {
        label = "Running";
        return pui::Tone::Accent;
    }
    if (st == "ready")
    {
        label = "Ready";
        return pui::Tone::Ok;
    }
    if (st == "stale")
    {
        const std::string_view seen = ueng_cstr(a, "observedSha256");
        if (!seen.empty() && seen != ueng_cstr(a, "sha256"))
        {
            label = "Edited outside RUT";
            return pui::Tone::Warn;
        }
        label = "Needs rerun";
        dashed = true;
        return pui::Tone::Warn;
    }
    if (st == "failed")
    {
        label = "Failed";
        return pui::Tone::Err;
    }
    if (st == "missing")
    {
        label = "Missing";
        return pui::Tone::Err;
    }
    label = "Not run";
    return pui::Tone::Dim;
}
pui::Tone project_job_status(const V &j, const char *&label)
{
    const std::string_view st = ueng_cstr(j, "status");
    if (st == "passed")
    {
        label = "Ready";
        return pui::Tone::Ok;
    }
    if (st == "failed")
    {
        label = "Failed";
        return pui::Tone::Err;
    }
    if (st == "running")
    {
        label = "Running";
        return pui::Tone::Accent;
    }
    label = "Not run";
    return pui::Tone::Dim;
}
pui::Icon project_kind_icon(std::string_view kind, bool &image)
{
    image = kind == "texture";
    if (kind == "texture")
        return pui::Icon::Texture;
    if (kind == "material")
        return pui::Icon::Material;
    if (kind == "material-buffer")
        return pui::Icon::Buffers;
    if (kind == "model" || kind == "geometry" || kind == "smd")
        return pui::Icon::Cube;
    if (kind == "sequence")
        return pui::Icon::Sequence;
    if (kind == "shader")
        return pui::Icon::Code;
    if (kind == "package")
        return pui::Icon::RePackage;
    if (kind == "native-rui-project")
        return pui::Icon::NativeRui;
    return pui::Icon::File;
}
#include "universal_project_graph.inl"
void project_index(State &s, ProjectUi &v)
{
    if (v.indexed && v.indexFile == s.projectFile &&
        v.validGraph == (s.projectGraph.IsObject() && s.projectGraph.HasMember("artifacts")) &&
        v.indexStamp == s.projectStamp)
        return;
    if (v.indexFile != s.projectFile)
    {
        v.focus.clear();
        v.selectedJob.clear();
        v.framedFocus.clear();
        v.picked.clear();
        v.wireSelFrom.clear();
        v.drag = ProjectUi::DragNone;
        v.whole = false;
        project_ui_action(s, [&] { project_edits_load(s, v); });
    }
    v.nodes.clear();
    v.edges.clear();
    v.branches.clear();
    v.nodeAt.clear();
    v.choices.clear(); /* they hold positions in the old lists */
    v.pick.clear();
    v.pickStale = true;
    v.hotEdge = -1;
    project_geometry(v);
    v.selectedNode = -1;
    v.indexed = true;
    v.indexFile = s.projectFile;
    v.validGraph = s.projectGraph.IsObject() && s.projectGraph.HasMember("artifacts");
    v.edit = v.needsRerun = false;
    v.indexStamp = s.projectStamp;
    v.builtFocus.clear();
    v.shownValid = false;
    v.detailFor = "\x01";
    v.artifactAt.clear();
    v.jobAt.clear();
    v.consumers.clear();
    v.inputOf.clear();
    v.staleJobs.clear();
    v.staleProducers.clear();
    v.wiredInputs.clear();
    v.wiredOutputs.clear();
    v.madeBy.clear();
    v.recentJobs.clear();
    v.jobLabels.clear();
    v.jobTimes.clear();
    v.ready = v.stale = v.edited = v.failed = 0;
    v.fileName = s.projectFile.empty() ? std::string("No project") : path_text(path_utf8(s.projectFile).stem());
    if (v.fileName.ends_with(".resource-project"))
        v.fileName.resize(v.fileName.size() - 17);
    if (!s.projectGraph.IsObject() || !s.projectGraph.HasMember("artifacts"))
    {
        v.footer.clear();
        v.runningLabel.clear();
        v.nodesLabel.clear();
        v.jobsLabel.clear();
        v.staleLabel.clear();
        return;
    }
    auto &arts = s.projectGraph["artifacts"];
    auto &jobs = s.projectGraph["jobs"];
    v.artifactAt.reserve(arts.Size());
    for (unsigned i = 0; i < arts.Size(); ++i)
    {
        v.artifactAt.emplace(ueng_cstr(arts[i], "id"), i);
        const char *l;
        bool dash;
        auto tone = project_artifact_status(arts[i], l, dash);
        v.ready += tone == pui::Tone::Ok;
        v.failed += tone == pui::Tone::Err;
        if (tone == pui::Tone::Warn)
        {
            if (dash)
                ++v.stale;
            else
                ++v.edited;
        }
    }
    v.consumers.resize(arts.Size());
    v.inputOf.resize(arts.Size());
    for (unsigned i = 0; i < arts.Size(); ++i)
        for (auto &in : arts[i]["inputs"].GetArray())
            if (in.IsString())
                if (auto it = v.artifactAt.find(in.GetString());
                    it != v.artifactAt.end() && (v.inputOf[it->second].empty() || v.inputOf[it->second].back() != i))
                    v.inputOf[it->second].push_back(i);
    v.jobAt.reserve(jobs.Size());
    for (unsigned j = 0; j < jobs.Size(); ++j)
        v.jobAt.emplace(ueng_cstr(jobs[j], "id"), j);
    project_ui_action(s, [&] { project_follow_runs(s, v); });
    if (v.validGraph && std::exchange(v.saveCommands, false))
        project_ui_action(s, [&] { project_edits_save(s, v); });
    for (auto &[id, args] : v.wires)
        if (auto it = v.jobAt.find(id); it != v.jobAt.end())
        {
            v.wiredInputs[id] = project_effective_inputs(s, v, it->second, args);
            v.wiredOutputs[id] = project_effective_outputs(s, v, it->second, args);
        }
    project_writers(s, v);
    for (unsigned j = 0; j < jobs.Size(); ++j)
        for (auto &in : project_job_inputs(s, v, j))
            if (auto it = v.artifactAt.find(in);
                it != v.artifactAt.end() && (v.consumers[it->second].empty() || v.consumers[it->second].back() != j))
                v.consumers[it->second].push_back(j);
    if (!v.artifactAt.count(s.projectSelected))
        s.projectSelected = arts.Empty() ? "" : ueng_cstr(arts[0], "id");
    if (!v.jobAt.count(v.selectedJob))
        v.selectedJob.clear();
    if ((v.focus.starts_with("a:") && !v.artifactAt.count(v.focus.substr(2))) ||
        (v.focus.starts_with("j:") && !v.jobAt.count(v.focus.substr(2))))
        v.focus.clear();
    std::vector<char> seen(jobs.Size(), 0);
    for (unsigned i = 0; i < arts.Size(); ++i)
    {
        const char *l;
        bool dash;
        if (project_artifact_status(arts[i], l, dash) != pui::Tone::Warn || !dash)
            continue;
        auto it = v.jobAt.find(ueng_cstr(arts[i], "producer"));
        if (it != v.jobAt.end() && !seen[it->second])
        {
            seen[it->second] = 1;
            v.staleProducers.push_back(it->second);
        }
    }
    project_stale_jobs(v);
    for (unsigned n = 0; n < jobs.Size(); ++n)
    {
        const unsigned j = jobs.Size() - 1 - n;
        auto &job = jobs[j];
        v.recentJobs.push_back(j);
        v.jobLabels.push_back(*ueng_cstr(job, "label")
                                  ? str(job, "label")
                                  : project_tool_label(ueng_cstr(job, "module")) + "  " + ueng_cstr(job, "action"));
        const std::string_view t = ueng_cstr(job, "startedUtc");
        v.jobTimes.emplace_back(t.size() >= 16 ? t.substr(5, 11) : t);
    }
    for (auto &label : v.jobTimes)
        for (auto &c : label)
            if (c == 'T')
                c = ' ';
    v.nodesLabel = std::to_string(arts.Size()) + " assets";
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    char today[16]{};
    std::snprintf(today, sizeof today, "%04u-%02u-%02u", unsigned(utc.wYear), unsigned(utc.wMonth), unsigned(utc.wDay));
    unsigned todayCount = 0;
    for (auto &job : jobs.GetArray())
        if (std::string_view(ueng_cstr(job, "startedUtc")).starts_with(today))
            ++todayCount;
    v.jobsLabel = todayCount ? std::to_string(todayCount) + (todayCount == 1 ? " job today" : " jobs today")
                             : std::to_string(jobs.Size()) + (jobs.Size() == 1 ? " job" : " jobs");
    v.footer = v.fileName + "     " + std::to_string(arts.Size() + jobs.Size()) + " nodes";
    if (v.stale)
        v.footer += "     " + std::to_string(v.stale + v.staleJobs.size()) + " need rerun";
    v.runningLabel.clear();
    v.runningProgress = -1;
    for (auto j : v.recentJobs)
        if (str(jobs[j], "status") == "running")
        {
            v.runningLabel = project_tool_label(str(jobs[j], "module")) + "  " + str(jobs[j], "action");
            if (jobs[j].HasMember("progressPercent") && jobs[j]["progressPercent"].IsUint())
                v.runningProgress = std::min(100u, jobs[j]["progressPercent"].GetUint()) * .01f;
            break;
        }
}
/* Focus graph: the focused asset or job with its producers (upstream) and consumers (downstream), a few levels each.
   A long list starts folded into a "+N more" node that opens in place. Rebuilt only on focus or file change. */
pui::ThumbKey project_thumb_key(const V &asset)
{
    const char *observed = ueng_cstr(asset, "observedSha256");
    return pui::thumb_key(ueng_cstr(asset, "path"),
                          std::hash<std::string_view>{}(*observed ? observed : ueng_cstr(asset, "sha256")));
}
void project_build(State &s, ProjectUi &v)
{
    if (!s.projectGraph.IsObject() || !s.projectGraph.HasMember("artifacts"))
        return;
    auto &arts = s.projectGraph["artifacts"];
    auto &jobs = s.projectGraph["jobs"];
    // What a first look shows: small projects whole, larger ones around 1 node with long lists folded. "Show every
    // node" and the "+N more" nodes open the rest, and nothing below limits how much is drawn.
    constexpr int kWholeNodes = 90, kFan = 6, kPerLayer = 7;
    v.canOverview = (v.whole || arts.Size() + jobs.Size() <= kWholeNodes) && v.artifactAt.size() == arts.Size() &&
                    v.jobAt.size() == jobs.Size();
    v.overview = v.focus.empty() && v.canOverview;
    std::string focus = v.overview ? "overview" : v.focus;
    if (focus.empty())
    {
        if (!v.selectedJob.empty())
            focus = "j:" + v.selectedJob;
        else if (!s.projectSelected.empty() && v.artifactAt.count(s.projectSelected))
            focus = "a:" + s.projectSelected;
        else if (!jobs.Empty())
            focus = std::string("j:") + ueng_cstr(jobs[jobs.Size() - 1], "id");
        else if (!arts.Empty())
            focus = std::string("a:") + ueng_cstr(arts[0], "id");
    }
    // Selecting inside the import grid keeps the grid where it is.
    if (v.importGrid && !v.rebuild && v.builtStamp == s.projectStamp && !v.builtFocus.empty() && v.focus.empty() &&
        !v.whole && v.nodeAt.count(focus))
    {
        v.framedFocus = focus;
        v.overview = true;
        return;
    }
    if (v.builtFocus == focus && v.builtStamp == s.projectStamp && !v.rebuild)
    {
        if (v.importGrid)
            v.overview = true;
        return;
    }
    v.importGrid = false;
    v.builtFocus = focus;
    v.builtStamp = s.projectStamp;
    v.nodes.clear();
    v.edges.clear();
    v.branches.clear();
    v.selectedNode = -1;
    v.rebuild = false;
    // A refresh of the same graph keeps the view the user has.
    if (v.framedFocus != focus)
        v.focusFrame = true;
    v.framedFocus = focus;
    auto &at = v.nodeAt;
    at.clear();
    std::map<int, int> perLayer;
    auto addAsset = [&](unsigned i, int layer) -> int {
        std::string key = std::string("a:") + ueng_cstr(arts[i], "id");
        if (auto it = at.find(key); it != at.end())
            return it->second;
        ++perLayer[layer];
        ProjectNode n;
        n.kind = 0;
        n.index = i;
        n.layer = layer;
        n.key = key;
        n.title = ueng_cstr(arts[i], "name");
        n.sub = ueng_cstr(arts[i], "kind");
        const char *l;
        n.tone = project_artifact_status(arts[i], l, n.dashed);
        n.status = l;
        n.icon = project_kind_icon(n.sub, n.image);
        if (*ueng_cstr(arts[i], "format"))
            n.sub = ueng_cstr(arts[i], "format");
        n.path = ueng_cstr(arts[i], "path");
        if (n.tone == pui::Tone::Accent && arts[i].HasMember("progressPercent") &&
            arts[i]["progressPercent"].IsUint() && arts[i]["progressPercent"].GetUint() <= 100)
            n.status += " " + std::to_string(arts[i]["progressPercent"].GetUint()) + "%";
        if (n.image)
        {
            n.image = ::rsr::ui::thumbnail_file_supported(path_utf8(n.path)) || v.captureDemo;
            if (n.image)
                n.thumb = project_thumb_key(arts[i]);
        }
        n.size = {projectNodeWidth, 164};
        at.emplace(key, int(v.nodes.size()));
        v.nodes.push_back(std::move(n));
        return int(v.nodes.size()) - 1;
    };
    auto addJob = [&](unsigned j, int layer) -> int {
        std::string key = std::string("j:") + ueng_cstr(jobs[j], "id");
        if (auto it = at.find(key); it != at.end())
            return it->second;
        ++perLayer[layer];
        ProjectNode n;
        n.kind = 1;
        n.index = j;
        n.layer = layer;
        n.key = key;
        const std::string module = ueng_cstr(jobs[j], "module");
        n.title = project_tool_label(module);
        if (*ueng_cstr(jobs[j], "label"))
            n.title = ueng_cstr(jobs[j], "label");
        n.sub = ueng_cstr(jobs[j], "action");
        if (*ueng_cstr(jobs[j], "summary"))
            n.sub = ueng_cstr(jobs[j], "summary");
        project_job_look(s, v, n);
        pui::Module mod;
        n.icon = project_tool_module(module, mod) ? pui::module_info(mod).icon : pui::Icon::Edit;
        n.size = {projectNodeWidth, 74};
        at.emplace(key, int(v.nodes.size()));
        v.nodes.push_back(std::move(n));
        return int(v.nodes.size()) - 1;
    };
    auto addMore = [&](const std::string &key, size_t count, int layer) -> int {
        ProjectNode n;
        n.kind = 2;
        n.layer = layer;
        n.key = key;
        n.title = "+" + std::to_string(count) + " more";
        n.size = {projectNodeWidth, 44};
        at.emplace(key, int(v.nodes.size()));
        v.nodes.push_back(std::move(n));
        return int(v.nodes.size()) - 1;
    };
    std::set<std::pair<int, int>> wired;
    auto edge = [&](int a, int b) {
        if (a >= 0 && b >= 0 && a != b && wired.emplace(a, b).second)
            v.edges.push_back({a, b});
    };
    // Put the user's own places on top of the automatic layout, and bring back nodes placed here without a wire.
    auto finish = [&] {
        const auto view = v.views.find(project_view_key(v));
        if (view != v.views.end())
        {
            std::vector<int> added;
            for (auto &[key, pos] : view->second.places)
            {
                if (!at.count(key))
                {
                    const auto id = key.substr(2);
                    if (auto a = v.artifactAt.find(id); key.starts_with("a:") && a != v.artifactAt.end())
                        added.push_back(addAsset(a->second, 0));
                    else if (auto j = v.jobAt.find(id); key.starts_with("j:") && j != v.jobAt.end())
                        added.push_back(addJob(j->second, 0));
                }
                if (auto n = at.find(key); n != at.end())
                    v.nodes[size_t(n->second)].pos = pos;
            }
            auto node = [&](const std::string &key) {
                auto it = at.find(key);
                return it == at.end() ? -1 : it->second;
            };
            for (int i : added)
            {
                const auto kind = v.nodes[size_t(i)].kind;
                const auto index = v.nodes[size_t(i)].index;
                if (kind == 0)
                {
                    edge(node("j:" + project_producer(s, v, index)), i);
                    for (auto j : v.consumers[index])
                        edge(i, node(std::string("j:") + ueng_cstr(jobs[j], "id")));
                }
                else
                {
                    for (auto &x : project_job_inputs(s, v, index))
                        edge(node("a:" + x), i);
                    for (auto &x : project_job_outputs(s, v, index))
                        edge(i, node("a:" + x));
                }
            }
        }
        project_geometry(v);
        const auto selected = at.find(v.selectedJob.empty() ? "a:" + s.projectSelected : "j:" + v.selectedJob);
        if (selected != at.end())
            v.selectedNode = selected->second;
    };
    if (v.overview)
    {
        // Lay out all components, including unrelated imports. Keep the bounded focus
        // traversal below for large projects and explicit focus requests.
        const int count = int(arts.Size() + jobs.Size());
        std::vector<std::vector<int>> parents(count), children(count);
        std::vector<int> pending(count), order;
        for (unsigned i = 0; i < arts.Size(); ++i)
            addAsset(i, 0);
        for (unsigned j = 0; j < jobs.Size(); ++j)
            addJob(j, 0);
        auto connect = [&](int a, int b) {
            if (a == b || std::find(parents[b].begin(), parents[b].end(), a) != parents[b].end())
                return;
            edge(a, b);
            parents[b].push_back(a);
            children[a].push_back(b);
            ++pending[b];
        };
        for (unsigned i = 0; i < arts.Size(); ++i)
        {
            for (auto j : v.consumers[i])
                connect(i, int(arts.Size() + j));
            auto producer = v.jobAt.find(project_producer(s, v, i));
            if (producer != v.jobAt.end())
                connect(int(arts.Size() + producer->second), i);
            else
                for (auto &input : arts[i]["inputs"].GetArray())
                    if (input.IsString())
                    {
                        auto src = v.artifactAt.find(input.GetString());
                        if (src != v.artifactAt.end())
                            connect(src->second, i);
                    }
        }
        for (unsigned j = 0; j < jobs.Size(); ++j)
            for (auto &out : project_job_outputs(s, v, j))
            {
                auto dst = v.artifactAt.find(out);
                if (dst != v.artifactAt.end() && parents[dst->second].empty())
                    connect(int(arts.Size() + j), dst->second);
            }
        for (int i = 0; i < count; ++i)
            if (!pending[i])
                order.push_back(i);
        for (size_t k = 0; k < order.size(); ++k)
        {
            const int i = order[k];
            for (int c : children[i])
            {
                v.nodes[c].layer = std::max(v.nodes[c].layer, v.nodes[i].layer + 1);
                if (!--pending[c])
                    order.push_back(c);
            }
        }
        // In-place jobs can form cycles. Place remaining nodes once, without recursion.
        for (int i = 0; i < count; ++i)
            if (pending[i])
                order.push_back(i);
        project_size_jobs(v);
        int isolated = 0, layers = 0;
        for (auto &n : v.nodes)
            layers = std::max(layers, n.layer + 1);
        for (int i : order)
            if (parents[i].empty() && children[i].empty())
                ++isolated;
        const int cols = std::max(1, int(std::ceil(std::sqrt(isolated * .95f))));
        std::vector<float> bottom(size_t(std::max(cols, layers)), 0);
        float base = 0;
        int slot = 0;
        v.lo = {0, 0};
        v.hi = {0, 0};
        std::vector<int> component(count, -1);
        {
            // Keep independent chains together even when job records interleave.
            for (int i = 0; i < count; ++i)
                if (component[i] < 0)
                {
                    std::vector<int> work{i};
                    component[i] = i;
                    while (!work.empty())
                    {
                        int n = work.back();
                        work.pop_back();
                        for (auto links : {&parents[n], &children[n]})
                            for (int j : *links)
                                if (component[j] < 0)
                                {
                                    component[j] = i;
                                    work.push_back(j);
                                }
                    }
                }
            if (v.grouped)
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return component[a] < component[b]; });
        }
        int previous = -1;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int i : order)
            {
                const bool solo = parents[i].empty() && children[i].empty();
                if (solo != (pass == 1))
                    continue;
                auto &n = v.nodes[i];
                float y = 0;
                if (solo)
                {
                    n.layer = slot % cols;
                    y = base + (slot++ / cols) * (164 + projectRowGap);
                }
                else if (!parents[i].empty())
                {
                    for (int src : parents[i])
                        y += v.nodes[src].pos.y + v.nodes[src].size.y * .5f;
                    y = y / float(parents[i].size()) - n.size.y * .5f;
                }
                if (!solo && v.grouped && previous != component[i])
                {
                    if (previous >= 0)
                        std::fill(bottom.begin(), bottom.end(), v.hi.y + projectRowGap * 2);
                    previous = component[i];
                    v.branches.push_back({{}, {}, "", i});
                }
                // A terminal action can sit below its input. Keep its dependency
                // layer for execution ordering, independent of the display column.
                int column = n.layer;
                if (n.kind == 1 && children[i].empty() && parents[i].size() == 1 && column >= 4)
                {
                    --column;
                    y = std::max(y, v.nodes[parents[i][0]].pos.y + 164 + projectRowGap * 4);
                }
                n.pos = {column * (projectNodeWidth + projectColumnGap), std::max(y, bottom[column])};
                if (!solo && v.grouped)
                {
                    auto &group = v.branches.back();
                    ++group.count;
                    group.nodes.push_back(i);
                    n.branch = int(v.branches.size()) - 1;
                    n.inner = n.layer > 0 && !(n.kind == 1 && children[i].empty());
                    if (n.kind == 1)
                    {
                        const auto name = str(jobs[n.index], "workflowName");
                        if (!name.empty())
                            group.title = name;
                        else if (group.title.empty())
                            group.title = n.title;
                        else if (group.title.find(" to ") == std::string::npos)
                            group.title += " to " + n.title;
                    }
                }
                bottom[column] = n.pos.y + n.size.y + projectRowGap;
                v.hi.x = std::max(v.hi.x, n.pos.x + n.size.x);
                v.hi.y = std::max(v.hi.y, n.pos.y + n.size.y);
            }
            base = v.hi.y + projectRowGap * 2;
        }
        finish();
        return;
    }
    // 1 list of neighbours of a node: the first few, then a node that unfolds the rest in place.
    const auto opened = v.views.find(project_view_key(v));
    auto fan = [&](int owner, bool after, bool assets, const std::vector<unsigned> &list, int layer) {
        const auto key = (after ? "m:d:" : "m:u:") + v.nodes[size_t(owner)].key;
        const bool open = opened != v.views.end() && opened->second.expanded.count(key);
        std::vector<int> fresh;
        std::vector<unsigned> folded;
        int shown = 0;
        auto show = [&](unsigned i) {
            const auto before = v.nodes.size();
            const int n = assets ? addAsset(i, layer) : addJob(i, layer);
            after ? edge(owner, n) : edge(n, owner);
            if (v.nodes.size() != before)
                fresh.push_back(n);
        };
        for (auto i : list)
        {
            const bool there =
                at.count(std::string(assets ? "a:" : "j:") + ueng_cstr(assets ? arts[i] : jobs[i], "id")) != 0;
            if (!there && !open && (shown >= kFan || perLayer[layer] >= kPerLayer))
                folded.push_back(i);
            else
            {
                shown += !there;
                show(i);
            }
        }
        if (folded.size() == 1)
            show(folded[0]);
        else if (!folded.empty())
        {
            const int more = addMore(key, folded.size(), layer);
            after ? edge(owner, more) : edge(more, owner);
        }
        return fresh;
    };
    auto assetsOf = [&](const std::vector<std::string> &ids) {
        std::vector<unsigned> out;
        for (auto &id : ids)
            if (auto it = v.artifactAt.find(id); it != v.artifactAt.end())
                out.push_back(it->second);
        return out;
    };
    /* upstream: asset <- producer job <- its inputs */
    std::function<void(int, int)> up = [&](int node, int depth) {
        if (node < 0 || depth <= 0)
            return;
        const int kind = v.nodes[size_t(node)].kind, layer = v.nodes[size_t(node)].layer - 1;
        const unsigned index = v.nodes[size_t(node)].index;
        if (kind == 0)
        {
            auto it = v.jobAt.find(project_producer(s, v, index));
            if (it == v.jobAt.end())
                return;
            const bool fresh = !at.count(std::string("j:") + ueng_cstr(jobs[it->second], "id"));
            const int j = addJob(it->second, layer);
            edge(j, node);
            if (fresh)
                up(j, depth);
        }
        else if (kind == 1)
            for (int a : fan(node, false, true, assetsOf(project_job_inputs(s, v, index)), layer))
                up(a, depth - 1);
    };
    /* downstream: asset -> consuming jobs -> their outputs; each new job also shows its other inputs one level up */
    std::function<void(int, int)> down = [&](int node, int depth) {
        if (node < 0 || depth <= 0)
            return;
        const int kind = v.nodes[size_t(node)].kind, layer = v.nodes[size_t(node)].layer + 1;
        const unsigned index = v.nodes[size_t(node)].index;
        if (kind == 0)
            for (int j : fan(node, true, false, v.consumers[index], layer))
            {
                up(j, 1);
                down(j, depth);
            }
        else if (kind == 1)
            for (int a : fan(node, true, true, assetsOf(project_job_outputs(s, v, index)), layer))
                down(a, depth - 1);
    };
    int root = -1;
    if (focus.rfind("a:", 0) == 0)
    {
        auto it = v.artifactAt.find(focus.substr(2));
        if (it != v.artifactAt.end())
            root = addAsset(it->second, 0);
    }
    else if (focus.rfind("j:", 0) == 0)
    {
        auto it = v.jobAt.find(focus.substr(2));
        if (it != v.jobAt.end())
            root = addJob(it->second, 0);
    }
    if (root < 0)
        return;
    up(root, 3);
    down(root, 3);
    v.selectedNode = root;
    // A large import can have no job records yet. Fill the viewport with its
    // neighbours while keeping the selection centred and the node budget bounded.
    if (v.nodes.size() == 1 && jobs.Empty() && arts.Size() > kWholeNodes && v.focus.empty() && focus.starts_with("a:"))
    {
        const int selected = int(v.nodes.front().index);
        const int first = std::clamp(selected - 12, 0, int(arts.Size()) - 25);
        for (int i = first; i < first + 25; ++i)
            if (i != selected)
                addAsset(unsigned(i), (i - first) % 5 - 2);
        v.lo = {0, 0};
        v.hi = {5 * projectNodeWidth + 4 * projectColumnGap, 5 * 164 + 4 * projectRowGap};
        for (auto &n : v.nodes)
        {
            int slot = int(n.index) - first;
            n.pos = {(slot % 5) * (projectNodeWidth + projectColumnGap), (slot / 5) * (164 + projectRowGap)};
        }
        v.importGrid = v.overview = true;
        finish();
        return;
    }
    project_size_jobs(v);
    /* layered layout: columns by layer, stacked and centred vertically */
    int minLayer = 0, maxLayer = 0;
    for (auto &n : v.nodes)
    {
        minLayer = std::min(minLayer, n.layer);
        maxLayer = std::max(maxLayer, n.layer);
    }
    std::vector<float> height(size_t(maxLayer - minLayer + 1), 0.f);
    for (auto &n : v.nodes)
        height[size_t(n.layer - minLayer)] += n.size.y + projectRowGap;
    std::vector<float> cursor(height.size());
    for (size_t i = 0; i < height.size(); ++i)
        cursor[i] = -height[i] * .5f;
    for (auto &n : v.nodes)
    {
        auto &c = cursor[size_t(n.layer - minLayer)];
        n.pos = {float(n.layer) * (projectNodeWidth + projectColumnGap), c};
        c += n.size.y + projectRowGap;
    }
    finish();
}
// Runs always use the command as it is wired now.
void project_run_job(State &s, unsigned job)
{
    enqueue(s, project_command(s, project_ui(), job));
}
// Compute the execution order from the document, independent of zoom, focus
// depth, fan-out and the display limit. Validate the entire plan before queuing.
void project_run_downstream(State &s, ProjectUi &v)
{
    if (v.selectedNode < 0 || v.selectedNode >= int(v.nodes.size()))
        throw Error("Select a node first");
    const auto &selected = v.nodes[v.selectedNode];
    auto &jobs = s.projectGraph["jobs"];
    auto &arts = s.projectGraph["artifacts"];
    std::vector<std::vector<unsigned>> outputs(jobs.Size()), children(arts.Size());
    for (unsigned i = 0; i < arts.Size(); ++i)
    {
        auto producer = v.jobAt.find(project_producer(s, v, i));
        if (producer != v.jobAt.end())
            outputs[producer->second].push_back(i);
        else
            for (auto &input : arts[i]["inputs"].GetArray())
                if (input.IsString())
                {
                    auto src = v.artifactAt.find(input.GetString());
                    if (src != v.artifactAt.end())
                        children[src->second].push_back(i);
                }
    }
    for (unsigned j = 0; j < jobs.Size(); ++j)
        for (auto &out : project_job_outputs(s, v, j))
        {
            auto dst = v.artifactAt.find(out);
            if (dst != v.artifactAt.end() && !v.jobAt.count(project_producer(s, v, dst->second)))
                outputs[j].push_back(dst->second);
        }
    const unsigned offset = arts.Size();
    std::vector<unsigned> pending(offset + jobs.Size()), queue, order;
    std::vector<bool> seen(pending.size());
    auto add = [&](unsigned i) {
        if (!seen[i])
        {
            seen[i] = true;
            queue.push_back(i);
        }
    };
    auto visit = [&](unsigned i, auto emit) {
        if (i >= offset)
        {
            for (auto a : outputs[i - offset])
                emit(a);
        }
        else
        {
            for (auto a : children[i])
                emit(a);
            for (auto j : v.consumers[i])
                emit(offset + j);
        }
    };
    if (selected.kind == 1)
        add(offset + selected.index);
    else if (selected.kind == 0)
    {
        add(selected.index);
        if (selected.dashed)
        {
            auto producer = v.jobAt.find(project_producer(s, v, selected.index));
            if (producer != v.jobAt.end())
                add(offset + producer->second);
        }
    }
    for (size_t k = 0; k < queue.size(); ++k)
        visit(queue[k], [&](unsigned dst) {
            ++pending[dst];
            add(dst);
        });
    for (auto i : queue)
        if (!pending[i])
            order.push_back(i);
    for (size_t k = 0; k < order.size(); ++k)
        visit(order[k], [&](unsigned dst) {
            if (!--pending[dst])
                order.push_back(dst);
        });
    if (order.size() != queue.size())
        throw Error("These jobs use each other's results in a loop, so they have no first one. Run them 1 at a time.");
    bool any = false;
    for (auto i : order)
        if (i >= offset)
        {
            any = true;
            project_command(s, v, i - offset);
        }
    if (!any)
        throw Error("No job follows from this node, so there is nothing to run.");
    for (auto i : order)
        if (i >= offset)
            project_run_job(s, i - offset);
}
void project_detail(State &s, ProjectUi &v)
{
    const std::string key = v.selectedJob.empty() ? s.projectSelected : "j:" + v.selectedJob;
    if (v.detailFor == key)
        return;
    v.detailFor = key;
    v.usedBy.clear();
    v.history.clear();
    v.sendLabels.clear();
    v.downstream.clear();
    v.edit = v.needsRerun = false;
    auto *a = project_find(s, s.projectSelected);
    if (!a || !v.selectedJob.empty())
        return;
    const char *l;
    bool dash;
    v.statusTone = project_artifact_status(*a, l, dash);
    v.statusLabel = l;
    v.edit = v.statusTone == pui::Tone::Warn && !dash;
    v.needsRerun = dash;
    v.nodeKind =
        std::string("Asset, ") + (str(*a, "producer").empty() ? "imported" : "from " + project_producer_label(s, *a));
    auto it = v.artifactAt.find(s.projectSelected);
    if (it == v.artifactAt.end())
        return;
    auto &jobs = s.projectGraph["jobs"];
    auto &arts = s.projectGraph["artifacts"];
    std::vector<char> listed(arts.Size(), 0);
    auto use = [&](unsigned i) {
        if (!listed[i])
        {
            listed[i] = 1;
            v.usedBy.push_back(i);
        }
    };
    if (auto p = v.jobAt.find(ueng_cstr(*a, "producer")); p != v.jobAt.end())
        v.history.push_back(p->second);
    for (auto j : v.consumers[it->second])
    {
        v.history.push_back(j);
        for (auto &out : project_job_outputs(s, v, j))
            if (auto o = v.artifactAt.find(out); o != v.artifactAt.end())
                use(o->second);
    }
    /* artifacts that list this one as an input directly (handoffs recorded without a job), indexed once */
    for (auto i : v.inputOf[it->second])
        use(i);
    std::set<std::string> tools;
    std::vector<unsigned> pending{it->second};
    std::vector<bool> visited(arts.Size()), seenJobs(jobs.Size());
    visited[it->second] = true;
    for (size_t k = 0; k < pending.size(); ++k)
        for (auto j : v.consumers[pending[k]])
        {
            if (seenJobs[j])
                continue;
            seenJobs[j] = true;
            auto &job = jobs[j];
            auto label =
                str(job, "action") == "export" ? std::string("Export") : project_tool_label(ueng_cstr(job, "module"));
            if (tools.insert(label).second)
            {
                if (!v.downstream.empty())
                    v.downstream += ", ";
                v.downstream += label;
            }
            for (auto &out : project_job_outputs(s, v, j))
            {
                auto dst = v.artifactAt.find(out);
                if (dst != v.artifactAt.end() && !visited[dst->second])
                {
                    visited[dst->second] = true;
                    pending.push_back(dst->second);
                }
            }
        }
    if (v.edit)
    {
        v.editHint = "You edited this file outside RUT. Keep the edit, then run from here for ";
        if (pending.size() > 1 && pending.size() <= 4)
        {
            for (size_t i = 1; i < pending.size(); ++i)
            {
                if (i > 1)
                    v.editHint += i + 1 == pending.size() ? " and " : ", ";
                v.editHint += ueng_cstr(arts[pending[i]], "name");
            }
        }
        else
            v.editHint += "the assets that use it";
        v.editHint += ".";
    }
    if (a->HasMember("bindings") && a->operator[]("bindings").IsArray())
        for (auto &b : a->operator[]("bindings").GetArray())
            v.sendLabels.push_back(project_tool_label(str(b, "tool")));
}
void project_select_asset(State &s, ProjectUi &v, const std::string &id)
{
    s.projectSelected = id;
    v.selectedJob.clear();
    v.propTab = v.propTab == 3 ? 0 : v.propTab;
    const auto key = "a:" + id;
    v.selectedNode = -1;
    for (int i = 0; i < int(v.nodes.size()); ++i)
        if (v.nodes[i].key == key)
        {
            v.selectedNode = i;
            break;
        }
    if (v.selectedNode < 0)
    {
        if (v.importGrid)
        {
            v.focus.clear();
            v.builtFocus.clear();
        }
        else
            v.focus = key;
    }
}
enum ProjectRequest : int
{
    ProjectNone,
    ProjectNew,
    ProjectOpen,
    ProjectImport,
    ProjectImportFolder,
    ProjectRefresh,
    ProjectRunNode,
    ProjectRunDownstream,
    ProjectRunStale,
    ProjectAccept,
    ProjectFrame,
    ProjectWorkflow,
    ProjectWorkflowOpen,
    ProjectWorkflowRun,
    ProjectWorkflowCancel,
    ProjectFocus
};
void project_register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = pui::palette;
    auto add = [](const char *id, const char *label, const char *keywords, pui::Icon icon, int request, int view) {
        pal::Entry e;
        e.id = id;
        e.label = label;
        e.group = "Project";
        e.keywords = keywords;
        e.context = "project";
        e.icon = icon;
        e.run = [request, view] {
            auto &v = project_ui();
            if (view >= 0)
                v.view = view;
            if (request)
                v.request = request;
        };
        pal::add(std::move(e));
    };
    add("project.new", "New project", "create graph file", pui::Icon::Plus, ProjectNew, -1);
    add("project.open", "Open project", "load graph file", pui::Icon::Folder, ProjectOpen, -1);
    add("project.import", "Import assets", "add files nodes", pui::Icon::Download, ProjectImport, -1);
    add("project.import-folder", "Import folder", "add folder nodes", pui::Icon::Folder, ProjectImportFolder, -1);
    add("project.refresh", "Refresh file status", "hash verify check changed stale missing", pui::Icon::Refresh, ProjectRefresh, -1);
    add("project.graph", "Graph view", "nodes canvas", pui::Icon::Graph, 0, 0);
    add("project.cards", "Cards view", "thumbnails grid", pui::Icon::Grid, 0, 1);
    add("project.table", "Table view", "assets list", pui::Icon::List, 0, 2);
    add("project.run-node", "Run again", "run node rerun job tool", pui::Icon::Play, ProjectRunNode, -1);
    add("project.run-downstream", "Run from here", "downstream branch rebuild", pui::Icon::Play, ProjectRunDownstream, -1);
    add("project.run-stale", "Run outdated jobs", "rebuild stale needs rerun", pui::Icon::Refresh, ProjectRunStale, -1);
    add("project.accept", "Keep this edit", "accept revision adopt edited file", pui::Icon::Check, ProjectAccept, -1);
    add("project.frame", "Frame graph", "fit view zoom", pui::Icon::Maximize, ProjectFrame, 0);
    add("project.workflow", "Batch workflow", "prepare cross tool conversion", pui::Icon::Sliders, ProjectWorkflow, -1);
    add("project.workflow-open", "Open workflow", "recipe json", pui::Icon::Folder, ProjectWorkflowOpen, -1);
    add("project.workflow-run", "Run workflow", "batch", pui::Icon::Play, ProjectWorkflowRun, -1);
    add("project.workflow-cancel", "Cancel workflow", "stop batch", pui::Icon::Stop, ProjectWorkflowCancel, -1);
}
// Measure at the actual draw size. ImFont returns a UTF-8 boundary for the prefix.
void project_label(ImDrawList *d, ImFont *font, float size, ImVec2 pos, float right, ImU32 color, const char *text,
                   bool alignRight = false)
{
    const float width = right - pos.x;
    if (width <= 0)
        return;
    const float full = font->CalcTextSizeA(size, FLT_MAX, 0, text).x;
    if (full <= width)
    {
        if (alignRight)
            pos.x = right - full;
        d->AddText(font, size, pos, color, text);
        return;
    }
    const float dots = font->CalcTextSizeA(size, FLT_MAX, 0, "...").x;
    if (width < dots)
        return;
    const char *end = nullptr;
    const float prefix = font->CalcTextSizeA(size, width - dots, 0, text, nullptr, &end).x;
    d->AddText(font, size, pos, color, text, end);
    d->AddText(font, size, {pos.x + prefix, pos.y}, color, "...");
}
pui::ThumbSource project_thumbnail_source(const std::string &path)
{
    pui::ThumbSource source;
    if (!project_ui().captureDemo)
        source.file = path_utf8(path);
    else
        source.render = [](unsigned) {
            pui::RgbaImage result{128, 128};
            result.rgba.reserve(128 * 128 * 4);
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x)
                {
                    const bool light = ((x / 8) ^ (y / 8)) & 1;
                    result.rgba.insert(result.rgba.end(), {uint8_t(light ? 119 : 88), uint8_t(light ? 91 : 67),
                                                           uint8_t(light ? 69 : 51), 255});
                }
            return result;
        };
    return source;
}
// Select 1 node, or change the set with Shift or Ctrl held. The last node chosen is the one the panels show.
void project_choose_node(State &s, ProjectUi &v, int node, bool toggle, bool keep = false)
{
    const auto n = v.nodes[size_t(node)];
    if (!toggle)
        v.picked.clear();
    if (toggle && !keep && v.picked.erase(n.key))
    {
        // Another node of the set becomes the one the panels show.
        if (v.selectedNode == node)
        {
            v.selectedNode = -1;
            for (auto &key : v.picked)
                if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
                {
                    project_choose_node(s, v, it->second, true, true);
                    break;
                }
        }
        return;
    }
    v.picked.insert(n.key);
    v.wireSelFrom.clear();
    v.selectedNode = node;
    if (n.kind == 0)
        project_select_asset(s, v, n.key.substr(2));
    else
    {
        v.propTab = 0;
        v.selectedJob = n.key.substr(2);
    }
}
void project_unfold(State &s, ProjectUi &v, const std::string &key, bool open)
{
    auto &expanded = v.views[project_view_key(v)].expanded;
    if (open)
        expanded.insert(key);
    else
        expanded.erase(key);
    v.rebuild = true;
    project_edits_save(s, v);
}
// End a wire on a node. Without a single obvious input the choices are listed at the pointer.
bool project_drop_wire(State &s, ProjectUi &v, const std::string &target, const std::string &replaces)
{
    if (target == v.wireCut || target == v.wireFrom)
        return false; /* back where it came from */
    std::string why;
    auto choices = project_wire_choices(s, v, target, why);
    if (choices.empty())
    {
        if (!why.empty())
            throw Error(why);
        return false;
    }
    const auto keep = choices;
    if (choices[0].op == ProjectChoice::Link)
    {
        if (!replaces.empty())
            std::erase_if(choices, [&](auto &c) { return c.option != replaces; });
    }
    else if (!replaces.empty() && !choices[0].write)
    {
        const auto old = v.artifactAt.find(replaces);
        const auto args = project_args(s, v, choices[0].job);
        const auto contract = project_contract(s, v, choices[0].job, args);
        std::erase_if(choices, [&](auto &c) {
            return c.op != ProjectChoice::Replace ||
                   std::none_of(contract.slots.begin(), contract.slots.end(), [&](auto &slot) {
                       return slot.at == c.at && old != v.artifactAt.end() && slot.asset == int(old->second);
                   });
        });
    }
    else if (std::any_of(choices.begin(), choices.end(), [](auto &c) { return c.op != ProjectChoice::Replace; }))
        std::erase_if(choices, [](auto &c) { return c.op == ProjectChoice::Replace; });
    if (std::any_of(choices.begin(), choices.end(), [](auto &c) { return c.op == ProjectChoice::Open; }))
        std::erase_if(choices, [](auto &c) { return c.op == ProjectChoice::Add; });
    const auto cut = v.wireCut.starts_with("j:") ? v.wireCut.substr(2) : std::string();
    if (choices.size() == 1)
    {
        project_connect(s, v, choices[0], cut, v.dropAt ? &*v.dropAt : nullptr);
        return false;
    }
    v.choices = keep;
    v.choiceCut = cut;
    return true;
}
// Everything in the project the dropped wire can join, on the canvas or not.
void project_fill_pick(State &s, ProjectUi &v)
{
    v.pick.clear();
    std::string why;
    auto &arts = s.projectGraph["artifacts"];
    auto &jobs = s.projectGraph["jobs"];
    if (!project_pick_assets(v))
    {
        for (unsigned n = 0; n < v.recentJobs.size(); ++n)
            if (!v.pickFilter[0] || ImStristr(v.jobLabels[n].c_str(), nullptr, v.pickFilter, nullptr))
                if (!project_wire_choices(s, v, std::string("j:") + ueng_cstr(jobs[v.recentJobs[n]], "id"), why).empty())
                    v.pick.push_back({v.recentJobs[n], v.jobLabels[n] + "  " + v.jobTimes[n]});
        return;
    }
    const auto j = v.jobAt.find(v.wireFrom.substr(2));
    if (j == v.jobAt.end())
        return;
    // What a job reads depends on the kind and file type alone, so each pair is only tested once.
    std::unordered_map<std::string, bool> kinds;
    std::set<std::string> used;
    for (auto &x : project_job_inputs(s, v, j->second))
        used.insert(x);
    for (unsigned i = 0; i < arts.Size(); ++i)
    {
        const char *name = ueng_cstr(arts[i], "name"), *id = ueng_cstr(arts[i], "id");
        if (v.pickFilter[0] && !ImStristr(name, nullptr, v.pickFilter, nullptr))
            continue;
        if (used.count(id) || v.loop.count(std::string("a:") + id))
            continue;
        const char *dot = std::strrchr(name, '.');
        auto [kind, fresh] = kinds.try_emplace(std::string(ueng_cstr(arts[i], "kind")) + (dot ? dot : ""), false);
        if (fresh)
            kind->second = !project_choices(s, v, i, j->second, why).empty();
        if (kind->second)
            v.pick.push_back({i, name});
    }
}
void project_dashes(ImDrawList *d, const ImVec2 *points, int count, ImU32 color, float thickness, float dash)
{
    float left = dash;
    bool on = true;
    for (int i = 1; i < count; ++i)
    {
        ImVec2 a = points[i - 1];
        const ImVec2 b = points[i];
        float length = std::hypot(b.x - a.x, b.y - a.y);
        while (length > 0)
        {
            const float step = std::min(left, length), u = step / length;
            const ImVec2 q{a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u};
            if (on)
                d->AddLine(a, q, color, thickness);
            a = q;
            length -= step;
            left -= step;
            if (left <= 0)
            {
                left = dash;
                on = !on;
            }
        }
    }
}
void project_canvas(State &s, ProjectUi &v, ImVec2 size)
{
    size.x = std::max(1.f, size.x);
    size.y = std::max(1.f, size.y);
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const bool busy = project_busy(s) || s.projectAwaiting;
    ImGui::BeginChild("project-canvas", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle |
                               ImGuiButtonFlags_MouseButtonRight);
    RSR_TUT_TARGET("project.canvas");
    const bool hovered = ImGui::IsItemHovered();
    auto &io = ImGui::GetIO();
    const ImVec2 p1{p0.x + size.x, p0.y + size.y};
    // Frame all goes back to the whole graph when there is one, else it fits the graph on screen.
    if (v.frame && !v.focus.empty() && v.canOverview)
    {
        v.focus.clear();
        project_build(s, v);
    }
    if ((v.frame || v.focusFrame) && !v.nodes.empty())
    {
        const float usableHeight = std::max(size.y * .7f, size.y - 144 * m.scale);
        const float fit = std::min(size.x / (v.hi.x - v.lo.x + 64), usableHeight / (v.hi.y - v.lo.y + 64));
        ImVec2 center{(v.lo.x + v.hi.x) * .5f, (v.lo.y + v.hi.y) * .5f};
        v.zoom = std::clamp(fit, .2f * m.scale, 1.25f * m.scale);
        // The overview always frames the whole graph; only a focused neighbourhood re-centres on its
        // selection instead of shrinking below nominal size (Frame all still fits everything).
        const bool centerSelection = !v.frame && !v.overview && fit < m.scale && v.selectedNode >= 0;
        if (centerSelection)
        {
            const auto &rootNode = v.nodes[size_t(v.selectedNode)];
            v.zoom = m.scale;
            center = {rootNode.pos.x + rootNode.size.x * .5f, rootNode.pos.y + rootNode.size.y * .5f};
        }
        v.pan = {-center.x * v.zoom, -center.y * v.zoom};
        if (!centerSelection)
        {
            const float margin = (usableHeight - (v.hi.y - v.lo.y) * v.zoom) * .5f;
            const float top = v.overview && !v.frame && v.nodes.size() > 3 ? std::min(52 * m.scale, margin) : margin;
            v.pan.y = top - v.lo.y * v.zoom - size.y * .5f;
        }
        v.frame = v.focusFrame = false;
        std::snprintf(v.zoomText, sizeof v.zoomText, "%d%%", int(v.zoom * 100 / m.scale + .5f));
    }
    /* minimap rect (bottom right), handled before canvas clicks */
    const ImVec2 mm1{p1.x - m.space_m, p1.y - m.space_m}, mm0{mm1.x - 200 * m.scale, mm1.y - 120 * m.scale};
    const bool inMini = ImGui::IsMouseHoveringRect(mm0, mm1) && !v.nodes.empty();
    const float wx = v.hi.x - v.lo.x + 1, wy = v.hi.y - v.lo.y + 1,
                ms = std::min((mm1.x - mm0.x - 16) / wx, (mm1.y - mm0.y - 16) / wy);
    const ImVec2 mo{(mm0.x + mm1.x) * .5f - (v.lo.x + v.hi.x) * .5f * ms,
                    (mm0.y + mm1.y) * .5f - (v.lo.y + v.hi.y) * .5f * ms};
    if (hovered && io.MouseWheel != 0 && !inMini)
    {
        const float old = v.zoom;
        v.zoom = std::clamp(v.zoom * (io.MouseWheel > 0 ? 1.12f : 1 / 1.12f), .2f * m.scale, 2.5f * m.scale);
        const ImVec2 c{p0.x + size.x * .5f, p0.y + size.y * .5f};
        const ImVec2 rel{io.MousePos.x - c.x - v.pan.x, io.MousePos.y - c.y - v.pan.y};
        v.pan.x -= rel.x * (v.zoom / old - 1);
        v.pan.y -= rel.y * (v.zoom / old - 1);
        std::snprintf(v.zoomText, sizeof v.zoomText, "%d%%", int(v.zoom * 100 / m.scale + .5f));
    }
    const ImVec2 origin{p0.x + size.x * .5f + v.pan.x, p0.y + size.y * .5f + v.pan.y};
    const float z = v.zoom;
    auto scr = [&](ImVec2 w) {
        return ImVec2{origin.x + w.x * z, origin.y + w.y * z};
    };
    const auto worldAt = [&](ImVec2 p) { return ImVec2{(p.x - origin.x) / z, (p.y - origin.y) / z}; };
    const ImVec2 mouse = worldAt(io.MousePos);
    using Ui = ProjectUi;
    if (v.saving.valid() && v.saving.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        project_ui_action(s, [&] { v.saving.get(); });
    // A selection made anywhere else (lists, inspector, focus) replaces the set picked here.
    if (v.selectedNode >= 0 && !v.picked.count(v.nodes[size_t(v.selectedNode)].key) && v.drag == Ui::DragNone)
        v.picked = {v.nodes[size_t(v.selectedNode)].key};
    const auto moveDragged = [&](ImVec2 by) {
        std::set<int> branches;
        for (auto &[key, from] : v.dragNodes)
            if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
            {
                project_move(v, it->second, {from.x + by.x, from.y + by.y});
                if (const int g = v.nodes[size_t(it->second)].branch; g >= 0)
                    branches.insert(g);
            }
        for (int g : branches)
            project_branch_box(v, v.branches[size_t(g)]);
    };
    if (v.drag == Ui::DragNodes && v.dragMoved)
        moveDragged({mouse.x - v.dragStart.x, mouse.y - v.dragStart.y});
    const ImVec2 view0 = worldAt(p0), view1 = worldAt(p1);
    v.visible.clear();
    for (int i = 0; i < int(v.boxes.size()); ++i)
    {
        const auto &b = v.boxes[size_t(i)];
        if (b.z >= view0.x - 16 && b.x <= view1.x + 16 && b.w >= view0.y && b.y <= view1.y)
            v.visible.push_back(i);
    }
    /* hit test: ports first, then nodes; the wire under the pointer comes from the last draw */
    const float reach = std::max(8.f, 6 * m.scale / z);
    int hit = -1, hitPort = -1, hitWire = -1; /* hitPort: 0 output, 1 input */
    bool hitRun = false;
    if ((hovered || v.drag == Ui::DragWire) && !inMini)
        for (size_t k = v.visible.size(); k-- > 0 && hit < 0;)
        {
            const int i = v.visible[k];
            auto &n = v.nodes[size_t(i)];
            const auto &b = v.boxes[size_t(i)];
            if (mouse.x < b.x - reach || mouse.x > b.z + reach || mouse.y < b.y || mouse.y > b.w)
                continue;
            if (n.kind != 2)
            {
                if (std::abs(mouse.x - b.z) <= reach && std::abs(mouse.y - project_out_port(n).y) <= reach)
                    hitPort = 0;
                else if (std::abs(mouse.x - b.x) <= reach)
                {
                    // The closest port on the edge: a connected one holds its wire, the last one is free.
                    float best = std::abs(mouse.y - n.pos.y - project_port_y(n, n.inputs, n.inputs));
                    if (best <= reach && (n.kind == 1 || !n.inputs))
                        hitPort = 1;
                    for (int e = v.inStart[size_t(i)]; e < v.inStart[size_t(i) + 1]; ++e)
                        if (const float off = std::abs(mouse.y - n.pos.y - v.edges[size_t(v.inEdges[size_t(e)])].in);
                            off <= std::min(reach, best) && (n.kind == 1 || hitWire < 0))
                        {
                            best = off;
                            hitPort = 1;
                            hitWire = v.inEdges[size_t(e)];
                        }
                }
            }
            if (hitPort < 0 && (mouse.x < b.x || mouse.x > b.z))
                continue;
            hit = i;
            hitRun = hitPort < 0 && n.kind == 1 && mouse.x > b.z - projectHeaderHeight &&
                     mouse.y < b.y + projectHeaderHeight;
        }
    if (hit < 0 && hovered && !inMini && v.drag == Ui::DragNone && v.hotEdge < int(v.edges.size()))
        hitWire = v.hotEdge;
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    bool openChoice = false, openPick = false, openMenu = false;
    // Clicking a node of an automatic view must not lay the graph out again around that node.
    auto pin = [&] {
        if (!v.overview && !v.importGrid && v.focus.empty())
            v.focus = v.builtFocus;
    };
    auto startWire = [&](const std::string &from, bool back, const std::string &cut) {
        v.drag = Ui::DragWire;
        v.wireFrom = from;
        v.wireBack = back;
        v.wireCut = cut;
        v.fits.clear();
        project_wire_loop(s, v);
    };
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !inMini)
    {
        v.dragStart = mouse;
        v.dragMoved = false;
        v.pressNode.clear();
        const bool more = io.KeyShift || io.KeyCtrl;
        if (hit >= 0)
            pin();
        if (hitPort == 0)
            startWire(v.nodes[size_t(hit)].key, false, "");
        else if (hitPort == 1 && hitWire >= 0 && v.nodes[size_t(v.edges[size_t(hitWire)].from)].kind != 2)
        {
            auto &e = v.edges[size_t(hitWire)];
            v.wireSelFrom = v.nodes[size_t(e.from)].key;
            v.wireSelTo = v.nodes[size_t(e.to)].key;
            v.picked.clear();
            if (project_wire_open(s, v, e) && !project_is_link(v, e))
                startWire(v.wireSelFrom, false, v.wireSelTo);
        }
        else if (hitPort == 1 && hitWire < 0)
            startWire(v.nodes[size_t(hit)].key, true, "");
        else if (hit >= 0)
        {
            v.pressNode = v.nodes[size_t(hit)].key;
            v.drag = Ui::DragNodes;
            v.dragNodes.clear();
            if (!hitRun && v.nodes[size_t(hit)].kind != 2)
            {
                if (!v.picked.count(v.pressNode) && !more)
                    project_choose_node(s, v, hit, false);
                else if (!v.picked.count(v.pressNode))
                {
                    project_choose_node(s, v, hit, true);
                    v.pressNode.clear(); /* already handled: the release must not take it out again */
                }
                for (auto &key : v.picked)
                    if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
                        v.dragNodes.push_back({key, v.nodes[size_t(it->second)].pos});
            }
        }
        else if (hitWire >= 0)
        {
            v.wireSelFrom = v.nodes[size_t(v.edges[size_t(hitWire)].from)].key;
            v.wireSelTo = v.nodes[size_t(v.edges[size_t(hitWire)].to)].key;
            v.picked.clear();
        }
        else
        {
            v.wireSelFrom.clear();
            v.drag = more ? Ui::DragBox : Ui::DragPan;
        }
    }
    if (v.drag != Ui::DragNone && ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
        v.dragMoved = true;
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0) ||
                                  (v.drag == Ui::DragPan && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2))))
    {
        v.pan.x += io.MouseDelta.x;
        v.pan.y += io.MouseDelta.y;
    }
    // Escape or the right button drops what is being dragged without changing anything.
    if (v.drag != Ui::DragNone &&
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
    {
        if (v.drag == Ui::DragNodes)
            moveDragged({});
        v.drag = Ui::DragNone;
    }
    if (hovered && inMini && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
        !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
    {
        const ImVec2 w{(io.MousePos.x - mo.x) / ms, (io.MousePos.y - mo.y) / ms};
        v.pan = {-w.x * z, -w.y * z};
    }
    if (v.drag != Ui::DragNone && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const int drag = std::exchange(v.drag, int(Ui::DragNone));
        if (drag == Ui::DragNodes && v.dragMoved)
        {
            ProjectChange change;
            for (auto &[key, from] : v.dragNodes)
                if (v.nodeAt.count(key))
                    project_hold(v, change, key);
            project_ui_action(s, [&] { project_commit(s, v, std::move(change)); });
        }
        else if (drag == Ui::DragNodes && hit >= 0 && v.nodes[size_t(hit)].key == v.pressNode)
        {
            const auto n = v.nodes[size_t(hit)];
            if (n.kind == 2)
                project_ui_action(s, [&] { project_unfold(s, v, n.key, true); });
            else if (hitRun && !busy)
                project_ui_action(s, [&] { project_run_job(s, n.index); });
            else if (!hitRun)
                project_choose_node(s, v, hit, io.KeyShift || io.KeyCtrl);
        }
        else if (drag == Ui::DragBox && v.dragMoved)
        {
            const ImVec2 a{std::min(mouse.x, v.dragStart.x), std::min(mouse.y, v.dragStart.y)},
                b{std::max(mouse.x, v.dragStart.x), std::max(mouse.y, v.dragStart.y)};
            for (int i = 0; i < int(v.boxes.size()); ++i)
                if (auto &x = v.boxes[size_t(i)];
                    v.nodes[size_t(i)].kind != 2 && x.x <= b.x && x.z >= a.x && x.y <= b.y && x.w >= a.y)
                {
                    v.picked.insert(v.nodes[size_t(i)].key);
                    if (v.selectedNode < 0 || !v.picked.count(v.nodes[size_t(v.selectedNode)].key))
                        project_choose_node(s, v, i, false);
                }
        }
        else if (drag == Ui::DragWire && v.dragMoved)
        {
            v.dropAt.reset();
            if (hit >= 0 && v.nodes[size_t(hit)].kind != 2)
            {
                const auto key = v.nodes[size_t(hit)].key;
                std::string replaces;
                if (hitPort == 1 && hitWire >= 0 && !v.wireBack)
                    if (auto &from = v.nodes[size_t(v.edges[size_t(hitWire)].from)]; from.kind == 0)
                        replaces = from.key.substr(2);
                project_ui_action(s, [&] { openChoice = project_drop_wire(s, v, key, replaces); });
            }
            else if (hit < 0 && hovered && !inMini)
            {
                if (!v.wireCut.empty())
                    project_ui_action(s, [&] { project_disconnect(s, v, v.wireFrom, v.wireCut); });
                else
                {
                    v.dropAt = ImVec2{mouse.x, mouse.y - projectHeaderHeight * .5f};
                    v.pickFilter[0] = 0;
                    v.pickStale = openPick = true;
                }
            }
        }
    }
    if (hovered && hit >= 0 && hitPort < 0 && !hitRun && !io.KeyShift && !io.KeyCtrl &&
        ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && v.nodes[size_t(hit)].kind != 2)
    {
        v.focus = v.nodes[size_t(hit)].key;
        project_choose_node(s, v, hit, false);
        v.drag = Ui::DragNone; /* the graph is laid out again under the pointer */
    }
    if (hovered && !inMini && v.drag == Ui::DragNone && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right))
    {
        openMenu = true;
        v.menuNode.clear();
        if (hit >= 0)
        {
            pin();
            v.menuNode = v.nodes[size_t(hit)].key;
            v.wireSelFrom.clear();
            if (v.nodes[size_t(hit)].kind != 2 && !v.picked.count(v.menuNode))
                project_choose_node(s, v, hit, false);
        }
        else
        {
            v.wireSelFrom.clear();
            if (hitWire >= 0)
            {
                v.wireSelFrom = v.nodes[size_t(v.edges[size_t(hitWire)].from)].key;
                v.wireSelTo = v.nodes[size_t(v.edges[size_t(hitWire)].to)].key;
            }
        }
    }
    if (hovered && !io.WantTextInput && v.drag == Ui::DragNone)
    {
        if (v.overview && !v.edges.empty() && ImGui::IsKeyPressed(ImGuiKey_Tab, false))
        {
            v.grouped = !v.grouped;
            v.builtFocus.clear();
            v.framedFocus.clear();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) || ImGui::IsKeyPressed(ImGuiKey_Home, false))
            v.frame = true;
        if (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_R, false) && !busy)
            v.request = ProjectRunDownstream;
        if (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_A, false))
            v.focusAdd = true;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z))
            project_ui_action(s, [&] { project_undo(s, v, io.KeyShift); });
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y))
            project_ui_action(s, [&] { project_undo(s, v, true); });
        if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_A, false))
            for (auto &n : v.nodes)
                if (n.kind != 2)
                    v.picked.insert(n.key);
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !v.wireSelFrom.empty())
            project_ui_action(s, [&] {
                project_disconnect(s, v, std::exchange(v.wireSelFrom, std::string()), v.wireSelTo);
            });
    }
    // A change above can rebuild the wires, so indices taken before it are only used while they are in range.
    if (hitWire >= int(v.edges.size()))
        hitWire = -1;
    if (hovered && !popup && !openChoice && !openPick && !openMenu && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        std::string fixed;
        if (hitWire >= 0)
            fixed = project_fixed(s, v, v.edges[size_t(hitWire)]);
        if (hitPort == 0)
            ImGui::SetTooltip("%s", v.nodes[size_t(hit)].kind == 1
                                        ? "Drag to the input of a tool, or to the file this tool must write"
                                        : "Drag to the input of a tool to connect");
        else if (hitPort == 1 && !fixed.empty())
            ImGui::SetTooltip("%s", fixed.c_str());
        else if (hitPort == 1 && hitWire >= 0 && project_is_link(v, v.edges[size_t(hitWire)]))
            ImGui::SetTooltip("Drop another file of the same kind here to replace %s",
                              v.nodes[size_t(v.edges[size_t(hitWire)].from)].title.c_str());
        else if (hitPort == 1)
            ImGui::SetTooltip("%s", hitWire >= 0 ? v.nodes[size_t(hit)].kind == 1
                                                       ? "Drag off to disconnect, or onto another tool to move the wire"
                                                       : "Drag onto another file to move the wire"
                                    : v.nodes[size_t(hit)].kind == 1
                                        ? "Drag to an asset or to the output of a tool to connect"
                                        : "Drag to the tool that must write this file");
        else if (hit >= 0)
        {
            auto &n = v.nodes[size_t(hit)];
            if (hitRun)
                ImGui::SetTooltip("Run this tool again with its recorded options and current wires");
            else if (n.kind == 2)
                ImGui::SetTooltip("Click to show them here");
            else
                ImGui::SetTooltip("%s  %s\n%s  %s", n.title.c_str(), n.sub.c_str(), n.status.c_str(), n.path.c_str());
        }
        else if (hitWire >= 0)
            ImGui::SetTooltip("%s to %s\n%s", v.nodes[size_t(v.edges[size_t(hitWire)].from)].title.c_str(),
                              v.nodes[size_t(v.edges[size_t(hitWire)].to)].title.c_str(),
                              !fixed.empty() ? fixed.c_str()
                              : project_is_link(v, v.edges[size_t(hitWire)])
                                  ? "Drop another file of the same kind on it to replace this one"
                                  : "Click, then Delete to disconnect");
    }
    // Which nodes can take the wire in hand. Only nodes in view are tested, each once per drag.
    std::string wireWhy;
    if (v.drag == Ui::DragWire)
    {
        if (v.fits.size() != v.nodes.size() || v.fitsBuild != v.buildId)
        {
            v.fits.assign(v.nodes.size(), -1);
            v.fitsBuild = v.buildId;
        }
        for (int i : v.visible)
            if (v.fits[size_t(i)] < 0)
            {
                std::string why;
                const auto &key = v.nodes[size_t(i)].key;
                v.fits[size_t(i)] = key == v.wireFrom || key == v.wireCut ||
                                    (v.nodes[size_t(i)].kind != 2 && !project_wire_choices(s, v, key, why).empty());
            }
        if (hit >= 0 && v.nodes[size_t(hit)].kind != 2 && !v.fits[size_t(hit)])
        {
            project_wire_choices(s, v, v.nodes[size_t(hit)].key, wireWhy);
            if (!wireWhy.empty())
                ImGui::SetTooltip("%s", wireWhy.c_str());
        }
    }
    /* background dots */
    d->PushClipRect(p0, p1, true);
    d->AddRectFilled(p0, p1, t.bg);
    if (z > .35f)
    {
        const float step = 24 * z;
        const ImU32 dot = pui::with_alpha(t.line, .9f);
        for (float y = p0.y + std::fmod(origin.y - p0.y, step); y < p1.y; y += step)
            for (float x = p0.x + std::fmod(origin.x - p0.x, step); x < p1.x; x += step)
                d->AddRectFilled({x, y}, {x + 1.5f, y + 1.5f}, dot);
    }
    for (const auto &group : v.branches)
    {
        if (group.title.empty() || group.first < 0 || group.count < 5)
            continue;
        if (group.innerLo.x == FLT_MAX)
            continue;
        const ImVec2 a = scr({group.innerLo.x - 18, group.innerLo.y - 38}),
                     b = scr({group.innerHi.x + 18, group.innerHi.y + 12});
        d->AddRectFilled(a, b, pui::with_alpha(t.accent, .04f), m.radius_m);
        d->AddRect(a, b, pui::with_alpha(t.accent, .35f), m.radius_m);
        if (z > .45f * m.scale)
            project_label(d, ImGui::GetFont(), m.type_small, {a.x + m.space_m, a.y}, b.x, t.accent,
                          ("Workflow: " + group.title).c_str());
    }
    /* wires coloured by the upstream status; needs-rerun is dashed */
    const float hotReach = 6 * m.scale;
    float hotBest = hotReach * hotReach;
    int hot = -1;
    const auto wireOver = [&](ImVec2 from, ImVec2 to, ImU32 col) {
        const float dx = std::max(projectColumnGap * .5f * z, std::abs(to.x - from.x) * .5f);
        d->AddBezierCubic(from, {from.x + dx, from.y}, {to.x - dx, to.y}, to, col, 2.5f * m.scale);
    };
    for (int index = 0; index < int(v.edges.size()); ++index)
    {
        auto &e = v.edges[size_t(index)];
        if (e.box.z < view0.x || e.box.x > view1.x || e.box.w < view0.y - 16 || e.box.y > view1.y + 16)
            continue;
        auto &a = v.nodes[size_t(e.from)];
        auto &b = v.nodes[size_t(e.to)];
        if (v.drag == Ui::DragWire && v.dragMoved && !v.wireCut.empty() && a.key == v.wireFrom && b.key == v.wireCut)
            continue; /* its end is in the hand */
        const ImVec2 pa = scr(project_out_port(a)), pb = scr({b.pos.x, b.pos.y + e.in});
        const bool chosen = !v.wireSelFrom.empty() && a.key == v.wireSelFrom && b.key == v.wireSelTo;
        const ImU32 col = chosen || index == hitWire ? t.accent
                          : b.tone == pui::Tone::Err ? t.err
                          : a.tone == pui::Tone::Dim ? t.faint
                                                     : pui::tone_color(a.tone);
        const bool fixed = a.kind != 2 && b.kind != 2 && !project_wire_open(s, v, e);
        const float thick = (chosen || index == hitWire ? 3.f : fixed ? 1.25f : 2.f) * m.scale;
        const float dx = std::max(projectColumnGap * .5f * z, (pb.x - pa.x) * .5f);
        const ImVec2 c1{pa.x + dx, pa.y}, c2{pb.x - dx, pb.y};
        d->PathClear();
        if (pb.x < pa.x && pb.y > pa.y && a.pos.x == b.pos.x)
        {
            const float mid = (a.pos.y + a.size.y + b.pos.y) * .5f * z + origin.y;
            const float bend = std::min(dx, 18 * m.scale);
            const ImVec2 r{pa.x, mid}, l{pb.x, mid};
            if (b.pos.y - a.pos.y - a.size.y > projectRowGap * 3 && b.pos.y - a.pos.y - a.size.y <= projectRowGap * 4)
            {
                ImVec2 top{pa.x - bend, origin.y + (a.pos.y + a.size.y) * z},
                    bottom{pb.x, origin.y + (b.pos.y + 12) * z};
                d->PathLineTo(top);
                d->PathLineTo(bottom);
                d->PathBezierCubicCurveTo({pb.x - bend, bottom.y + bend}, {pb.x - bend, pb.y}, pb);
            }
            else
            {
                d->PathLineTo(pa);
                d->PathBezierCubicCurveTo({pa.x + bend, pa.y}, {pa.x + bend, mid}, r);
                d->PathLineTo(l);
                d->PathBezierCubicCurveTo({pb.x - bend, mid}, {pb.x - bend, pb.y}, pb);
            }
        }
        else
        {
            d->PathLineTo(pa);
            d->PathBezierCubicCurveTo(c1, c2, pb);
        }
        if (hovered && hit < 0 && !inMini && a.kind != 2 && b.kind != 2)
            for (int k = 1; k < d->_Path.Size; ++k)
            {
                const ImVec2 q = ImLineClosestPoint(d->_Path[k - 1], d->_Path[k], io.MousePos);
                const float off = ImLengthSqr({q.x - io.MousePos.x, q.y - io.MousePos.y});
                if (off < hotBest)
                {
                    hotBest = off;
                    hot = index;
                }
            }
        if (!a.dashed || b.tone == pui::Tone::Err)
            d->PathStroke(col, 0, thick);
        else
        {
            project_dashes(d, d->_Path.Data, d->_Path.Size, col, thick, 7 * m.scale);
            d->PathClear();
        }
        // Plugs mark wires that can be pulled off; a fixed wire ends in a small bar.
        for (auto &end : {pa, pb})
            if (fixed)
                d->AddRectFilled({end.x - 1.5f * z, end.y - 5 * z}, {end.x + 1.5f * z, end.y + 5 * z}, col);
            else
                d->AddCircleFilled(end, 3.5f * z, col);
    }
    v.hotEdge = hot;
    /* nodes */
    ImFont *font = ImGui::GetFont();
    const bool thumbs = pui::thumbnails_device() != nullptr;
    const auto drawNode = [&](int i) {
        auto &n = v.nodes[size_t(i)];
        const ImVec2 a = scr(n.pos), b = scr({n.pos.x + n.size.x, n.pos.y + n.size.y});
        const bool sel = v.picked.count(n.key) != 0, hov = i == hit;
        const bool wiring = v.drag == Ui::DragWire && v.dragMoved,
                   takes = wiring && size_t(i) < v.fits.size() && v.fits[size_t(i)] == 1 && n.key != v.wireFrom;
        const float c = 8 * z, hh = projectHeaderHeight * z;
        const ImU32 tc = pui::tone_color(n.tone);
        const ImVec2 plug{10 * z, 10 * z}, outAt = scr(project_out_port(n)),
            inAt{a.x, a.y + project_port_y(n, n.inputs, n.inputs) * z};
        RSR_TUT_TARGET_RECT_N("project.node.", n.key, a, b);
        RSR_TUT_TARGET_RECT_N("project.output.", n.key, ImVec2(outAt.x - plug.x, outAt.y - plug.y),
                              ImVec2(outAt.x + plug.x, outAt.y + plug.y));
        RSR_TUT_TARGET_RECT_N("project.input.", n.key, ImVec2(inAt.x - plug.x, inAt.y - plug.y),
                              ImVec2(inAt.x + plug.x, inAt.y + plug.y));
        d->AddRectFilled(a, b, hov ? t.hover : t.raised, c);
        if (n.kind != 2)
        {
            d->AddRectFilled(a, {b.x, a.y + hh}, pui::with_alpha(tc, .15f), c, ImDrawFlags_RoundCornersTop);
            const float cy = (a.y + b.y) * .5f;
            auto port = [&](ImVec2 at, bool filled, bool lit) {
                d->AddCircleFilled(at, (lit ? 7 : 5) * z, filled ? (lit ? t.accent : tc) : t.bg);
                if (!filled)
                    d->AddCircle(at, (lit ? 7 : 5) * z, lit ? t.accent : tc, 0, 1.5f * z);
            };
            if (n.kind == 0)
                port({a.x, cy}, false, (takes && !v.wireBack) || (hov && hitPort == 1));
            else
            {
                const bool lit = takes && !v.wireBack;
                for (int e = v.inStart[size_t(i)]; e < v.inStart[size_t(i) + 1]; ++e)
                    port({a.x, a.y + v.edges[size_t(v.inEdges[size_t(e)])].in * z}, false,
                         hov && hitWire == v.inEdges[size_t(e)]);
                if (!n.inputs || hov || lit)
                    port({a.x, a.y + project_port_y(n, n.inputs, n.inputs) * z}, false,
                         lit || (hov && hitPort == 1 && hitWire < 0));
            }
            port({b.x, cy}, true, (takes && v.wireBack) || (hov && hitPort == 0));
        }
        if (sel || hov)
            d->AddRect(a, b, sel ? t.accent : t.line, c, 0, 2 * m.scale);
        if (wiring && !takes && n.key != v.wireFrom)
            d->AddRectFilled(a, b, pui::with_alpha(t.bg, .55f), c);
        if (z < .45f * m.scale)
            return;
        const float fs = z < .65f * m.scale ? m.type_title : m.type_small, fsm = m.type_title;
        if (n.kind == 2)
        {
            project_label(d, font, fs, {a.x + 12 * z, a.y + (n.size.y * z - fs) * .5f}, b.x - 8 * z, t.dim,
                          n.title.c_str());
            return;
        }
        pui::draw_icon(d, n.icon, {a.x + 17 * z, a.y + hh * .5f}, 16 * z, tc);
        project_label(d, font, fs, {a.x + 32 * z, a.y + (hh - fs) * .5f},
                      b.x - (n.kind == 1 ? projectHeaderHeight : 10.f) * z, t.text, n.title.c_str());
        if (n.kind == 1)
            pui::draw_icon(d, pui::Icon::Play, {b.x - 17 * z, a.y + hh * .5f}, 14 * z,
                           hov && hitRun ? t.accent : t.dim);
        if (n.kind == 0)
        {
            const ImVec2 ta{a.x + 10 * z, a.y + hh + 6 * z}, tb{b.x - 10 * z, b.y - 36 * z};
            const float side = std::min(tb.x - ta.x, tb.y - ta.y);
            const ImVec2 cc{(ta.x + tb.x) * .5f, (ta.y + tb.y) * .5f};
            bool drawn = false;
            if (thumbs && n.image && n.thumb)
            {
                auto r = pui::thumbnail(n.thumb, [&] { return project_thumbnail_source(n.path); });
                if (r.ready)
                {
                    d->AddImage(r.texture, {cc.x - side * .5f, cc.y - side * .5f},
                                {cc.x + side * .5f, cc.y + side * .5f});
                    drawn = true;
                }
            }
            if (!drawn)
                pui::draw_icon(d, n.icon, cc, side * .5f, t.faint);
        }
        const float fy = b.y - 19 * z - fsm * .5f;
        d->AddCircleFilled({a.x + 14 * z, fy + fsm * .5f}, 3.5f * z, n.tone == pui::Tone::Dim ? t.faint : tc);
        project_label(d, font, fsm, {a.x + 24 * z, fy}, b.x - 8 * z, t.dim, n.status.c_str());
        const float subLeft = a.x + 30 * z + font->CalcTextSizeA(fsm, FLT_MAX, 0, n.status.c_str()).x;
        project_label(d, font, fsm, {subLeft, fy}, b.x - 10 * z, t.dim, n.sub.c_str(), true);
    };
    for (int i : v.visible)
        if (i < int(v.nodes.size()))
            drawNode(i);
    if (v.drag == Ui::DragWire && v.dragMoved)
        if (auto from = v.nodeAt.find(v.wireFrom); from != v.nodeAt.end())
        {
            const auto &n = v.nodes[size_t(from->second)];
            const bool good = hit >= 0 && size_t(hit) < v.fits.size() && v.fits[size_t(hit)] == 1;
            const ImU32 col = hit >= 0 && !good ? t.err : t.accent;
            if (v.wireBack)
                wireOver(io.MousePos, scr({n.pos.x, n.pos.y + project_port_y(n, n.inputs, n.inputs)}), col);
            else
                wireOver(scr(project_out_port(n)), io.MousePos, col);
            d->AddCircleFilled(io.MousePos, 5 * m.scale, col);
        }
    if (v.drag == Ui::DragBox && v.dragMoved)
    {
        const ImVec2 q = scr(v.dragStart);
        const ImVec2 a{std::min(q.x, io.MousePos.x), std::min(q.y, io.MousePos.y)},
            b{std::max(q.x, io.MousePos.x), std::max(q.y, io.MousePos.y)};
        d->AddRectFilled(a, b, pui::with_alpha(t.accent, .08f));
        d->AddRect(a, b, t.accent);
    }
    if (v.nodes.empty())
        d->AddText({p0.x + m.pad, p0.y + m.pad}, t.dim, "Select an asset or a job to see its graph.");
    /* minimap */
    if (!v.nodes.empty())
    {
        d->AddRectFilled(mm0, mm1, pui::with_alpha(t.panel, .92f), m.radius_m);
        d->AddRect(mm0, mm1, t.line, m.radius_m);
        for (auto &b : v.mini.empty() ? v.boxes : v.mini)
            d->AddRectFilled({mo.x + b.x * ms, mo.y + b.y * ms}, {mo.x + b.z * ms, mo.y + b.w * ms},
                             pui::with_alpha(t.faint, .55f));
        const ImVec2 w0{(p0.x - origin.x) / z, (p0.y - origin.y) / z}, w1{(p1.x - origin.x) / z, (p1.y - origin.y) / z};
        d->PushClipRect(mm0, mm1, true);
        d->AddRect({mo.x + w0.x * ms, mo.y + w0.y * ms}, {mo.x + w1.x * ms, mo.y + w1.y * ms}, t.accent, 0, 0, 1.5f);
        d->PopClipRect();
    }
    d->PopClipRect();
    /* menus of the canvas; they act on keys because a change can rebuild the node list */
    if (openChoice)
        ImGui::OpenPopup("##wire-choice");
    if (openPick)
        ImGui::OpenPopup("##wire-pick");
    if (openMenu)
        ImGui::OpenPopup("##graph-menu");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_m});
    if (ImGui::BeginPopup("##wire-choice"))
    {
        if (v.choices.empty())
            ImGui::CloseCurrentPopup();
        for (size_t i = 0; i < v.choices.size(); ++i)
        {
            ImGui::PushID(int(i));
            if (ImGui::MenuItem(v.choices[i].label.c_str()))
                project_ui_action(s, [&] {
                    const auto choice = v.choices[i];
                    // The project can refresh while the menu is open, so the choice is checked again by file and job.
                    if (choice.asset >= s.projectGraph["artifacts"].Size() ||
                        choice.job >= s.projectGraph[choice.op == ProjectChoice::Link ? "artifacts" : "jobs"].Size())
                        throw Error("The project changed. Connect the wire again");
                    std::string why;
                    for (auto &now : choice.op == ProjectChoice::Link ? project_links(s, v, choice.asset, choice.job, why)
                                     : choice.write ? project_output_choices(s, v, choice.asset, choice.job, why)
                                                    : project_choices(s, v, choice.asset, choice.job, why))
                        if (now.op == choice.op && now.at == choice.at && now.option == choice.option &&
                            choice.label.ends_with(now.label))
                        {
                            project_connect(s, v, now, v.choiceCut, v.dropAt ? &*v.dropAt : nullptr);
                            return;
                        }
                    throw Error("The project changed. Connect the wire again");
                });
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    std::string picked;
    if (ImGui::BeginPopup("##wire-pick"))
    {
        const float pw = 420 * m.scale;
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        if (pui::search_field("##pick-filter", v.pickFilter, int(sizeof v.pickFilter),
                              project_pick_assets(v) ? "Connect an asset" : "Connect to a tool job", nullptr, pw))
            v.pickStale = true;
        if (std::exchange(v.pickStale, false))
            project_fill_pick(s, v);
        ImGui::BeginChild("##pick-list", {pw, 12 * m.row_h});
        if (v.pick.empty())
            ImGui::TextDisabled("%s", project_pick_assets(v) ? "No other asset fits this tool"
                                      : v.wireBack           ? "No recorded job can write this"
                                                             : "No recorded job reads this");
        ImGuiListClipper clip;
        clip.Begin(int(v.pick.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                auto &row = v.pick[size_t(i)];
                auto &list = s.projectGraph[project_pick_assets(v) ? "artifacts" : "jobs"];
                ImGui::PushID(i);
                if (row.index < list.Size() && ImGui::Selectable(row.label.c_str()))
                    picked = std::string(project_pick_assets(v) ? "a:" : "j:") + ueng_cstr(list[row.index], "id");
                if (project_pick_assets(v) && row.index < list.Size() && ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", ueng_cstr(list[row.index], "path"));
                ImGui::PopID();
            }
        ImGui::EndChild();
        if (!picked.empty())
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!picked.empty())
        project_ui_action(s, [&] {
            if (project_drop_wire(s, v, picked, ""))
                ImGui::OpenPopup("##wire-choice");
        });
    if (ImGui::BeginPopup("##graph-menu"))
    {
        const auto node = v.nodeAt.find(v.menuNode);
        if (!v.menuNode.empty() && node != v.nodeAt.end())
        {
            const auto n = v.nodes[size_t(node->second)];
            if (n.kind == 2)
            {
                if (ImGui::MenuItem("Show them here"))
                    project_ui_action(s, [&] { project_unfold(s, v, n.key, true); });
                if (ImGui::MenuItem("Open the table"))
                {
                    v.view = 2;
                    v.filter[0] = 0;
                }
            }
            else
            {
                if (n.kind == 1 && ImGui::MenuItem("Run again", nullptr, false, !busy))
                    project_ui_action(s, [&] { project_run_job(s, n.index); });
                if (ImGui::MenuItem("Run from here", "Shift+R", false, !busy))
                {
                    v.selectedNode = node->second;
                    v.request = ProjectRunDownstream;
                }
                if (ImGui::MenuItem("Focus selection"))
                    v.focus = n.key;
                ImGui::Separator();
                if (n.kind == 1 && ImGui::MenuItem("Restore recorded wires", nullptr, false,
                                                   v.wires.count(n.key.substr(2)) != 0))
                    project_ui_action(s, [&] {
                        ProjectChange change;
                        change.wires.push_back({n.key.substr(2), project_saved_wires(v, n.key.substr(2)), std::nullopt});
                        project_commit(s, v, std::move(change));
                    });
                auto &view = v.views[project_view_key(v)];
                if (ImGui::MenuItem("Automatic position", nullptr, false,
                                    std::any_of(v.picked.begin(), v.picked.end(),
                                                [&](auto &key) { return view.places.count(key) != 0; })))
                    project_ui_action(s, [&] {
                        ProjectChange change;
                        for (auto &key : v.picked)
                            if (view.places.count(key))
                                project_note_place(v, change, key, std::nullopt);
                        project_commit(s, v, std::move(change));
                    });
                for (const char *side : {"m:u:", "m:d:"})
                    if (view.expanded.count(side + n.key) &&
                        ImGui::MenuItem(side[2] == 'u' ? "Fold inputs" : "Fold outputs"))
                        project_ui_action(s, [&] { project_unfold(s, v, side + n.key, false); });
            }
        }
        else if (!v.wireSelFrom.empty())
        {
            const auto from = v.nodeAt.find(v.wireSelFrom), to = v.nodeAt.find(v.wireSelTo);
            std::string why;
            if (from != v.nodeAt.end() && to != v.nodeAt.end())
                why = project_cut_reason(s, v, {from->second, to->second});
            if (ImGui::MenuItem("Disconnect", "Delete", false, why.empty()))
                project_ui_action(s, [&] {
                    project_disconnect(s, v, std::exchange(v.wireSelFrom, std::string()), v.wireSelTo);
                });
            if (!why.empty())
            {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 320 * m.scale);
                ImGui::TextDisabled("%s", why.c_str());
                ImGui::PopTextWrapPos();
            }
        }
        else
        {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !v.undo.empty()))
                project_ui_action(s, [&] { project_undo(s, v, false); });
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !v.redo.empty()))
                project_ui_action(s, [&] { project_undo(s, v, true); });
            ImGui::Separator();
            if (ImGui::MenuItem("Add node", "Shift+A"))
                v.focusAdd = true;
            if (ImGui::MenuItem("Frame all", "F"))
                v.frame = true;
            if (ImGui::MenuItem("Show every node", nullptr, v.whole))
            {
                v.whole = !v.whole;
                v.focus.clear();
                v.builtFocus.clear();
                v.framedFocus.clear();
            }
            const auto view = v.views.find(project_view_key(v));
            if (ImGui::MenuItem("Arrange automatically", nullptr, false,
                                view != v.views.end() && !view->second.places.empty()))
                project_ui_action(s, [&] {
                    ProjectChange change;
                    for (auto &[key, pos] : view->second.places)
                        change.places.push_back({view->first, key, pos, std::nullopt});
                    project_commit(s, v, std::move(change));
                });
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
void project_canvas_bar(ProjectUi &v)
{
    const auto &m = pui::met();
    if (pui::icon_button("select", pui::Icon::Target, "Show selection  Drag nodes to move them, pan with MMB or drag", true) &&
        v.selectedNode >= 0)
    {
        auto &n = v.nodes[v.selectedNode];
        v.pan = {-(n.pos.x + n.size.x * .5f) * v.zoom, -(n.pos.y + n.size.y * .5f) * v.zoom};
    }
    ImGui::SameLine(0, m.space_xs);
    if (pui::icon_button("frame", pui::Icon::Maximize, "Frame all  F"))
        v.frame = true;
    ImGui::SameLine(0, m.space_xs);
    if (pui::icon_button("add", pui::Icon::Plus, "Add node  Shift+A"))
        v.focusAdd = true;
    ImGui::SameLine(0, m.space_m);
    pui::chip(v.zoomText, pui::Tone::Dim);
    static const struct
    {
        const char *label;
        pui::Tone tone;
    } legend[] = {{"Ready", pui::Tone::Ok},
                  {"Edited", pui::Tone::Warn},
                  {"Needs rerun", pui::Tone::Warn},
                  {"Running", pui::Tone::Accent},
                  {"Failed", pui::Tone::Err}};
    pui::push_font_small();
    for (auto &l : legend)
    {
        if (ImGui::GetItemRectMax().x + ImGui::CalcTextSize(l.label).x + 40 * m.scale >
            ImGui::GetWindowPos().x + ImGui::GetWindowWidth())
            break;
        ImGui::SameLine(0, m.space_m);
        pui::status_dot(l.tone);
        ImGui::SameLine(0, m.space_xs);
        ImGui::TextUnformatted(l.label);
    }
    pui::pop_font();
}
void project_filter(State &s, ProjectUi &v)
{
    if (v.shownValid && v.shownFilter == v.filter)
        return;
    v.shownValid = true;
    v.shownFilter = v.filter;
    v.shown.clear();
    auto &arts = s.projectGraph["artifacts"];
    const auto f = lower(v.filter);
    for (unsigned i = 0; i < arts.Size(); ++i)
    {
        auto &a = arts[i];
        if (f.empty() ||
            lower(str(a, "name") + " " + str(a, "kind") + " " + str(a, "path") + " " + str(a, "status")).find(f) !=
                std::string::npos)
            v.shown.push_back(i);
    }
}
void project_cards(State &s, ProjectUi &v)
{
    const auto &m = pui::met();
    project_filter(s, v);
    auto &arts = s.projectGraph["artifacts"];
    const float cell = 150 * m.scale, gap = m.space_m;
    const int cols = std::max(1, int((ImGui::GetContentRegionAvail().x + gap) / (cell + gap)));
    const bool thumbs = pui::thumbnails_device() != nullptr;
    ImGui::BeginChild("project-cards", {0, 0});
    ImGuiListClipper clip;
    clip.Begin((int(v.shown.size()) + cols - 1) / cols, cell + gap);
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
            for (int c = 0; c < cols; ++c)
            {
                const int k = row * cols + c;
                if (k >= int(v.shown.size()))
                    break;
                auto &a = arts[v.shown[size_t(k)]];
                const char *id = ueng_cstr(a, "id");
                pui::ThumbCard card;
                bool image = false;
                card.icon = project_kind_icon(ueng_cstr(a, "kind"), image);
                card.caption = ueng_cstr(a, "name");
                card.selected = s.projectSelected == id;
                const char *l;
                bool dash;
                card.tone = project_artifact_status(a, l, dash) == pui::Tone::Err ? pui::Tone::Err : pui::Tone::Neutral;
                if (thumbs && image)
                {
                    const char *path = ueng_cstr(a, "path");
                    auto r = pui::thumbnail(project_thumb_key(a), [&] { return project_thumbnail_source(path); });
                    pui::apply_thumb(card, r);
                }
                if (c)
                    ImGui::SameLine(0, gap);
                ImGui::PushID(k);
                if (pui::thumb_card("##card", card, {cell, cell}))
                    project_select_asset(s, v, id);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    v.focus = std::string("a:") + id;
                    v.view = 0;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s\n%s", l, ueng_cstr(a, "path"));
                ImGui::PopID();
            }
    ImGui::EndChild();
}
void project_table(State &s, ProjectUi &v)
{
    project_filter(s, v);
    auto &arts = s.projectGraph["artifacts"];
    if (ImGui::BeginTable("project-assets", 4,
                          ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_BordersInnerV,
                          {0, 0}))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Inputs", ImGuiTableColumnFlags_WidthFixed, 60 * pui::met().scale);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(v.shown.size()));
        while (clip.Step())
            for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
            {
                auto &a = arts[v.shown[size_t(n)]];
                const char *id = ueng_cstr(a, "id");
                ImGui::PushID(n);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(ueng_cstr(a, "name"), s.projectSelected == id,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick))
                {
                    project_select_asset(s, v, id);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    {
                        v.focus = std::string("a:") + id;
                        v.view = 0;
                    }
                }
                tip(ueng_cstr(a, "path"));
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", ueng_cstr(a, "kind"));
                ImGui::TableNextColumn();
                const char *l;
                bool dash;
                const auto tone = project_artifact_status(a, l, dash);
                pui::status_dot(tone);
                ImGui::SameLine(0, pui::met().space_s);
                ImGui::TextUnformatted(l);
                ImGui::TableNextColumn();
                ImGui::Text("%u", a.HasMember("inputs") && a["inputs"].IsArray() ? a["inputs"].Size() : 0);
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
}
void project_import_files(State &s)
{
    auto paths = porting_pick_files();
    if (!paths.empty())
    {
        std::vector<std::string> args;
        for (auto &p : paths)
        {
            args.push_back("--input");
            args.push_back(p);
        }
        project_request(s, "import", args);
    }
}
void project_import_folder(State &s)
{
    auto path = pick(true);
    if (!path.empty())
        project_request(s, "import", {"--input", path});
}
void project_new(State &s)
{
    auto path = pick(false, true);
    if (!path.empty())
    {
        if (fs::exists(path_utf8(path)))
            throw Error("This project exists already. Choose another name, or open it with Open project.");
        s.projectFile = path;
        s.projectLoadedFile.clear();
        s.projectSelected.clear();
        settings(s);
        project_request(s, "init");
    }
}
void project_open(State &s)
{
    auto path = pick();
    if (!path.empty())
    {
        J candidate;
        candidate.Parse(read(path_utf8(path)).c_str());
        if (candidate.HasParseError() || !project_file_schema_ok(candidate))
            throw Error("This is not a ReSource project file.");
        s.projectFile = path;
        s.projectLoadedFile.clear();
        s.projectSelected.clear();
        settings(s);
        project_read(s);
    }
}
void project_send(State &s, const V &a, const V &binding)
{
    auto tool = str(binding, "tool"), action = str(binding, "action");
    s.projectPendingArtifact = str(a, "id");
    s.projectPendingTool = tool;
    project_request(s, "bindings", {"--artifact", s.projectPendingArtifact, "--tool", tool, "--action", action});
    s.projectAwaiting = s.completed.load() + s.queue.size();
}
/* Add node library: a tool node sends the selected asset to that tool when it has a matching handoff, else opens
   the module. */
struct ProjectAddTool
{
    const char *label;
    pui::Icon icon;
    const char *tool;
    pui::Module module;
};
constexpr ProjectAddTool kProjectAddTools[] = {{"Import", pui::Icon::Download, nullptr, pui::Module::Project},
                                               {"RePort", pui::Icon::RePort, "porting", pui::Module::RePort},
                                               {"ReMDL", pui::Icon::ReMDL, "studio", pui::Module::ReMDL},
                                               {"ReShader", pui::Icon::ReShader, "shader-design", pui::Module::ReShader},
                                               {"ReDesign", pui::Icon::ReDesign, "material-design", pui::Module::ReDesign},
                                               {"Model conversion", pui::Icon::RePort, "models", pui::Module::RePort},
                                               {"Shader conversion", pui::Icon::RePort, "shaders", pui::Module::RePort},
                                               {"Material conversion", pui::Icon::RePort, "materials", pui::Module::RePort},
                                               {"Sheets", pui::Icon::Atlas, "atlas", pui::Module::Atlas},
                                               {"ReIgnite", pui::Icon::ReIgnite, "particles", pui::Module::ReIgnite},
                                               {"RePackage", pui::Icon::RePackage, "packing", pui::Module::RePackage},
                                               {"Export", pui::Icon::Upload, "retriever", pui::Module::ReSearch},
                                               {"Validate", pui::Icon::Check, nullptr, pui::Module::Project}};
void project_add_tool(State &s, ProjectUi &v, const ProjectAddTool &tool)
{
    if (!tool.tool)
    {
        if (tool.icon == pui::Icon::Download)
            project_import_files(s);
        else
            project_request(s, "refresh");
        return;
    }
    if (auto *a = project_find(s, s.projectSelected);
        a && v.selectedJob.empty() && a->HasMember("bindings") && (*a)["bindings"].IsArray())
        for (auto &b : (*a)["bindings"].GetArray())
            if (str(b, "tool") == tool.tool)
            {
                if (str(*a, "status") != "ready")
                    throw Error("This file is not up to date. Keep its edit or run its job again, then send it.");
                project_send(s, *a, b);
                return;
            }
    for (const auto &route : kCatalogRoutes)
        if (std::string_view(tool.tool) == route.tool)
        {
            open_catalog_tool(s, tool.tool);
            return;
        }
    switch_module(s, tool.module);
}
void project_left(State &s, ProjectUi &v, bool busy)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const float w = ImGui::GetContentRegionAvail().x;
    auto &recipe = s.values["workflow/recipe"];
    if (v.recipeFor != recipe)
    {
        v.recipeFor = recipe;
        v.recipeName = recipe.empty() ? std::string() : path_text(path_utf8(recipe).filename());
    }
    if (pui::section_title("Workflows", -1, pui::Icon::Plus, "Set up a batch workflow"))
        v.propTab = 3;
    if (!v.branches.empty())
    {
        const float h = std::min(3.f, float(v.branches.size())) * (m.thumb + 2 * m.space_s + 2 * m.scale);
        ImGui::BeginChild("project-branches", {0, h});
        for (auto &branch : v.branches)
        {
            const auto &node = v.nodes[branch.first];
            ImGui::PushID(branch.first);
            const auto info = std::to_string(branch.count) + " nodes";
            pui::ThumbRow row;
            row.icon = pui::Icon::Graph;
            row.icon_color = t.accent;
            row.title = branch.title.empty() ? node.title.c_str() : branch.title.c_str();
            row.subtitle = info.c_str();
            if (v.selectedNode >= 0)
            {
                auto pos = v.nodes[v.selectedNode].pos;
                row.selected =
                    pos.x >= branch.lo.x && pos.x < branch.hi.x && pos.y >= branch.lo.y && pos.y < branch.hi.y;
            }
            if (pui::thumb_row("##branch", row, ImGui::GetContentRegionAvail().x))
            {
                v.view = 0;
                v.propTab = 0;
                v.selectedNode = branch.first;
                if (node.kind == 0)
                    project_select_asset(s, v, node.key.substr(2));
                else
                    v.selectedJob = node.key.substr(2);
                v.frame = v.focusFrame = false;
                v.pan = {-(branch.lo.x + branch.hi.x) * .5f * v.zoom, -(branch.lo.y + branch.hi.y) * .5f * v.zoom};
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", row.title);
            ImGui::PopID();
        }
        ImGui::EndChild();
    }
    if (!recipe.empty())
    {
        pui::ThumbRow row;
        row.icon = pui::Icon::Graph;
        row.icon_color = pui::module_color(pui::Module::Project);
        row.title = v.recipeName.c_str();
        row.subtitle = "Batch workflow";
        row.selected = v.propTab == 3;
        if (pui::thumb_row("##recipe", row, w))
            v.propTab = 3;
    }
    else if (v.branches.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        pui::push_font_small();
        ImGui::TextUnformatted("No workflow yet");
        pui::pop_font();
        ImGui::PopStyleColor();
    }
    ImGui::Dummy({0, m.space_s});
    pui::section_title("Add node");
    if (v.focusAdd)
    {
        ImGui::SetKeyboardFocusHere();
        v.focusAdd = false;
    }
    pui::search_field("##add-search", v.addFilter, int(sizeof v.addFilter), "Search nodes  Shift+A", nullptr, w);
    const float bw = (w - m.space_s) * .5f;
    int shown = 0;
    ImGui::BeginDisabled(busy);
    for (auto &tool : kProjectAddTools)
    {
        // The id of the tool also finds it: it keeps the name a module had before.
        if (v.addFilter[0] && !ImStristr(tool.label, nullptr, v.addFilter, nullptr) &&
            !(tool.tool && ImStristr(tool.tool, nullptr, v.addFilter, nullptr)))
            continue;
        if (shown++ % 2)
            ImGui::SameLine(0, m.space_s);
        ImGui::PushID(tool.label);
        const auto pos = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::Selectable("##add-tool", false, 0, {bw, m.control_h});
        RSR_TUT_TARGET_N("project.add.", tool.label);
        auto *draw = ImGui::GetWindowDrawList();
        pui::draw_icon(draw, tool.icon, {pos.x + m.space_m, pos.y + m.control_h * .5f}, m.type_small,
                       tool.tool ? pui::module_color(tool.module) : t.accent);
        project_label(draw, ImGui::GetFont(), m.type_small,
                      {pos.x + m.space_xl, pos.y + (m.control_h - m.type_small) * .5f}, pos.x + bw, t.text, tool.label);
        if (clicked)
            project_ui_action(s, [&] { project_add_tool(s, v, tool); });
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", !tool.tool ? (tool.icon == pui::Icon::Download
                                                      ? "Add files to the project"
                                                      : "Look for files that changed or are missing")
                                               : "Send the selected asset to this tool, or open it");
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::Dummy({0, m.space_xs});
    pui::drop_zone("project-drop", "Drop files to add them", {w, 64 * m.scale});
    RSR_TUT_TARGET("project.drop");
    if (ImGui::IsItemClicked() && !busy)
        project_ui_action(s, [&] { project_import_files(s); });
    ImGui::Dummy({0, m.space_s});
    pui::section_title("Jobs");
    ImGui::BeginChild("project-jobs", {0, std::max(3 * m.row_h, ImGui::GetContentRegionAvail().y)});
    pui::push_font_small();
    const float lw = ImGui::GetContentRegionAvail().x, fs = ImGui::GetFontSize(), rowH = std::round(fs + 10 * m.scale);
    auto *d = ImGui::GetWindowDrawList();
    auto &jobs = s.projectGraph["jobs"];
    ImGuiListClipper clip;
    clip.Begin(int(v.recentJobs.size()), rowH + ImGui::GetStyle().ItemSpacing.y);
    while (clip.Step())
        for (int n = clip.DisplayStart; n < clip.DisplayEnd; ++n)
        {
            const unsigned j = v.recentJobs[size_t(n)];
            const char *l;
            const auto tone = project_job_status(jobs[j], l);
            const char *id = ueng_cstr(jobs[j], "id");
            ImGui::PushID(n);
            const auto &label = v.jobLabels[size_t(n)];
            const auto &stamp = v.jobTimes[size_t(n)];
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float cy = p.y + rowH * .5f, y = cy - fs * .5f;
            const bool chosen = ImGui::Selectable("##job", v.selectedJob == id, 0, {lw, rowH});
            RSR_TUT_CONTROL_N("project.job.", id);
            if (chosen)
            {
                v.propTab = 0;
                v.selectedJob = id;
                v.focus = std::string("j:") + id;
                v.view = 0;
            }
            d->AddCircleFilled({p.x + 6 * m.scale, cy}, 3 * m.scale, pui::tone_color(tone));
            const char *timeText = stamp.c_str();
            if (lw < 250 * m.scale && stamp.size() == 11)
                timeText += 6;
            const float timeX = p.x + lw - ImGui::CalcTextSize(timeText).x;
            project_label(d, ImGui::GetFont(), fs, {p.x + 16 * m.scale, y}, timeX - m.space_s, t.text, label.c_str());
            d->AddText({timeX, y}, t.dim, timeText);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s  %s", label.c_str(), l, stamp.c_str());
            ImGui::PopID();
        }
    pui::pop_font();
    ImGui::EndChild();
}
/* The workflow options typed in the editor that the opened workflow file does not hold. */
bool project_workflow_unsaved(State &s)
{
    const auto &recipe = s.values["workflow/recipe"], &editor = s.values["workflow/editor"];
    if (recipe.empty() || editor.empty() || ui::tutorial::in_workspace(path_utf8(recipe)))
        return false;
    try
    {
        return read(path_utf8(recipe)) != editor;
    }
    catch (const std::exception &)
    {
        return true; // the file is gone: the text exists only here
    }
}
void project_workflow_save(State &s)
{
    const auto &editor = s.values["workflow/editor"];
    J check;
    check.Parse(editor.c_str());
    if (check.HasParseError() || str(check, "schema") != "resource-workflow-v1")
        throw Error("This is not a valid workflow. Look for a missing comma, quote or bracket in \"Stage options and routing\".");
    write(path_utf8(s.values["workflow/recipe"]), editor);
    s.values["workflow/output"] = str(check, "outputRoot");
}
/* Asked before typed workflow options would be lost. False keeps them, and nothing else may happen. */
bool project_workflow_leave(State &s, HWND owner)
{
    if (!project_workflow_unsaved(s))
        return true;
    const int answer = rsr::dialogs::ask_unsaved(owner, L"The workflow options have unsaved changes. Save them first?",
                                                 L"Project");
    if (answer == IDYES)
        project_workflow_save(s);
    return answer == IDYES || answer == IDNO;
}
/* Closing RUT with typed workflow options. Moved nodes and wires are saved while they are edited. */
bool project_confirm_close(HWND owner)
{
    auto &s = state();
    bool leave = false;
    try
    {
        project_edits_flush(project_ui());
        leave = project_workflow_leave(s, owner);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    if (!leave)
    {
        s.page = ProjectPage;
        s.workspace = true;
        project_ui().propTab = 3;
    }
    return leave;
}
void project_workflow_open(State &s)
{
    const auto selected = pick();
    if (selected.empty() || !project_workflow_leave(s, GetActiveWindow()))
        return;
    auto text = read(path_utf8(selected));
    s.values["workflow/recipe"] = selected;
    J loaded;
    loaded.Parse(text.c_str());
    if (loaded.IsObject() && str(loaded, "schema") == "resource-workflow-v1")
        s.values["workflow/output"] = str(loaded, "outputRoot");
    s.values["workflow/editor"] = std::move(text);
}
/* Batch workflow (old Batch workflows tab), now the Workflow properties tab. */
void project_workflow_panel(State &s, bool busy)
{
    auto &inputs = s.values["workflow/inputs"];
    auto &steps = s.values["workflow/steps"];
    auto &output = s.values["workflow/output"];
    auto &recipe = s.values["workflow/recipe"];
    auto &editor = s.values["workflow/editor"];
    auto &workers = s.values["workflow/workers"];
    if (steps.empty())
        steps = "auto";
    if (workers.empty())
        workers = "auto";
    const float sc = pui::met().scale; /* fixed control sizes follow the UI scale like the rest of the kit */
    const ImVec2 runSize{220 * sc, 42 * sc};

    ImGui::BeginDisabled(busy);
    const bool chooseFiles = rsr::aligned_button("Choose source files...");
    RSR_TUT_TARGET("project.workflow.files");
    if (chooseFiles)
    {
        auto selected = porting_pick_files();
        if (!selected.empty())
        {
            inputs.clear();
            for (auto &path : selected)
            {
                if (!inputs.empty())
                    inputs += '\n';
                inputs += path;
            }
        }
    }
    if (rsr::aligned_button("Choose source folder..."))
    {
        auto selected = pick(true);
        if (!selected.empty())
            inputs = selected;
    }
    ImGui::TextUnformatted("Sources (one per line)");
    ImGui::InputTextMultiline("##workflow-sources", &inputs, {-1, 75 * sc});
    RSR_TUT_STRING("project.workflow.sources", &inputs);
    ImGui::TextUnformatted("Steps");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##workflow-steps", "auto, or atlas,packing,retriever,atlas", &steps);
    RSR_TUT_STRING("project.workflow.steps", &steps);
    rsr::ui::item_tooltip("The tools to run, in order. auto chooses them for your files. To choose yourself, write their names "
                          "separated by commas, such as atlas,packing");
    ImGui::TextUnformatted("Output folder");
    ImGui::SetNextItemWidth(-1);
    rsr::ui::path_input("##workflow-output", "Empty: a new folder beside the project", &output);
    RSR_TUT_TARGET("project.workflow.output");
    if (rsr::aligned_button("Choose output folder..."))
    {
        auto selected = pick(true);
        if (!selected.empty())
            output = path_text(path_utf8(selected) / ("conversion-" + std::to_string(GetTickCount64())));
    }
    rsr::ui::item_tooltip("Each batch gets a new folder inside the one you choose");
    ImGui::SetNextItemWidth(130 * sc);
    ImGui::InputText("Jobs at the same time", &workers);
    RSR_TUT_TARGET("project.workflow.workers");
    const bool prepare = rsr::primary_button("Prepare workflow", runSize);
    RSR_TUT_TARGET("project.workflow.prepare");
    if (prepare)
        project_ui_action(s, [&] {
            if (inputs.empty())
                throw Error("Choose the files or the folder to convert first.");
            if (!project_workflow_leave(s, GetActiveWindow()))
                return;
            if (output.empty())
                output = path_text(path_utf8(s.projectFile).parent_path() /
                                   ("conversion-" + std::to_string(GetTickCount64())));
            auto destination =
                path_utf8(s.projectFile).parent_path() / ("workflow-" + std::to_string(GetTickCount64()) + ".json");
            recipe = path_text(destination);
            editor.clear();
            std::vector<std::string> args = {"--steps", steps, "--output-root", output, "--out", recipe};
            std::istringstream sourceLines(inputs);
            std::string line;
            while (std::getline(sourceLines, line))
                if (!line.empty())
                {
                    args.push_back("--input");
                    args.push_back(line);
                }
            project_request(s, "workflow-plan", args);
        });
    const bool openWorkflow = rsr::aligned_button("Open workflow...");
    RSR_TUT_TARGET("project.workflow.open");
    if (openWorkflow)
        project_ui_action(s, [&] { project_workflow_open(s); });
    if (!recipe.empty())
    {
        ImGui::TextWrapped("Workflow: %s", recipe.c_str());
        const bool runWorkflow = rsr::primary_button("Run workflow", runSize);
        RSR_TUT_TARGET("project.workflow.run");
        if (runWorkflow)
            project_ui_action(s, [&] {
                project_edits_flush(project_ui());
                project_request(s, "workflow-run", {"--workflow", recipe, "--workers", workers});
            });
        if (!project_ui().wires.empty() || !project_ui().follow.empty())
            ImGui::TextDisabled("Uses the wires changed in the graph.");
        if (ImGui::CollapsingHeader("Stage options and routing"))
        {
            rsr::ui::item_tooltip("\"from\" and \"after\" say which stage comes first. \"mode\": \"all\" gives every "
                                  "file to 1 job. A tool can be used twice when each stage has its own id.");
            // Filled once for each file, so the text can be cleared and a file that cannot be read is reported once.
            static std::string filled;
            std::error_code ec;
            if (editor.empty() && filled != recipe && fs::is_regular_file(path_utf8(recipe), ec))
            {
                filled = recipe;
                project_ui_action(s, [&] { editor = read(path_utf8(recipe)); });
            }
            ImGui::InputTextMultiline("##workflow-editor", &editor, {-1, 250 * sc});
            if (rsr::aligned_button("Save workflow options"))
                project_ui_action(s, [&] { project_workflow_save(s); });
            if (rsr::aligned_button("Read the file again"))
                project_ui_action(s, [&] {
                    if (project_workflow_leave(s, GetActiveWindow()))
                        editor = read(path_utf8(recipe));
                });
        }
    }
    ImGui::EndDisabled();
    if (busy && !output.empty() && rsr::aligned_button("Cancel workflow"))
        project_ui_action(s, [&] { write(path_utf8(output) / "CANCEL", ""); });
    if (!output.empty())
        project_ui_action(s, [&] {
            auto report = path_utf8(output) / "workflow-report.json";
            static fs::path shownReport;
            static fs::file_time_type shownStamp{};
            static J status;
            static bool present = false;
            static double checkedAt = -1;
            // Stat the report at most twice a second instead of three syscalls every frame.
            const double now = ImGui::GetTime();
            if (shownReport != report || now - checkedAt >= .5)
            {
                checkedAt = now;
                if (shownReport != report)
                {
                    shownReport = report;
                    shownStamp = {};
                    status.SetNull();
                }
                present = false;
                if (!fs::is_regular_file(report))
                    return;
                if (fs::file_size(report) > 32 * 1024 * 1024)
                    throw Error("The progress of this batch cannot be shown because its report is too large. The batch goes on.");
                if (auto stamp = fs::last_write_time(report); shownStamp != stamp)
                {
                    status.Parse(read(report).c_str());
                    shownStamp = stamp;
                }
                present = true;
            }
            if (!present)
                return;
            if (status.HasParseError() || !status.IsObject() || !status.HasMember("stages") ||
                !status["stages"].IsObject())
                return;
            ImGui::SeparatorText("Batch progress");
            for (auto item = status["stages"].MemberBegin(); item != status["stages"].MemberEnd(); ++item)
            {
                auto &row = item->value;
                if (!row.IsObject())
                    continue;
                unsigned total = 0, done = 0, failed = 0;
                if (row.HasMember("jobs") && row["jobs"].IsArray())
                    for (auto &job : row["jobs"].GetArray())
                    {
                        ++total;
                        if (str(job, "status") == "passed")
                            ++done;
                        if (str(job, "status") == "failed")
                            ++failed;
                    }
                const auto stage = std::string(item->name.GetString());
                auto label = stage + ": " + std::to_string(done) + " of " + std::to_string(total) + " done" +
                             (failed ? ", " + std::to_string(failed) + " failed" : std::string()) + "###" + stage;
                if (ImGui::CollapsingHeader(label.c_str()))
                {
                    if (!str(row, "error").empty())
                        ImGui::TextWrapped("%s", str(row, "error").c_str());
                    if (row.HasMember("jobs") && row["jobs"].IsArray() &&
                        ImGui::BeginTable(item->name.GetString(), 3,
                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg |
                                              ImGuiTableFlags_BordersInnerV))
                    {
                        ImGui::TableSetupColumn("Input", ImGuiTableColumnFlags_WidthStretch, 3);
                        ImGui::TableSetupColumn("Tool", ImGuiTableColumnFlags_WidthStretch, 1);
                        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 1);
                        ImGui::TableHeadersRow();
                        for (auto &job : row["jobs"].GetArray())
                        {
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            if (job.HasMember("inputs") && job["inputs"].IsArray() && !job["inputs"].Empty() &&
                                job["inputs"][0].IsString())
                                ImGui::TextWrapped(
                                    "%s", path_text(path_utf8(job["inputs"][0].GetString()).filename()).c_str());
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(str(job, "logicalTool").c_str());
                            ImGui::TableNextColumn();
                            auto state = str(job, "status");
                            const auto &t = pui::tok();
                            ImGui::PushStyleColor(ImGuiCol_Text, state == "passed"   ? t.ok
                                                                 : state == "failed" ? t.err
                                                                                     : t.text);
                            if (state == "passed")
                                state = "done";
                            ImGui::TextUnformatted(state.c_str());
                            ImGui::PopStyleColor();
                            if (!str(job, "error").empty())
                                tip(str(job, "error").c_str());
                        }
                        ImGui::EndTable();
                    }
                }
            }
        });
}
void project_preview(const pui::ThumbCard &card, float width)
{
    const auto &m = pui::met();
    const auto &t = pui::tok();
    const float height = std::min(width * .56f, 186 * m.scale);
    const auto a = ImGui::GetCursorScreenPos();
    const ImVec2 center{a.x + width * .5f, a.y + height * .5f};
    ImGui::Dummy({width, height});
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, {a.x + width, a.y + height}, t.raised, m.radius_m);
    if (card.has_texture)
    {
        const float r = height * .35f;
        d->AddImage(card.texture, {center.x - r, center.y - r}, {center.x + r, center.y + r});
    }
    else
        pui::draw_icon(d, card.icon, center, 36 * m.scale, card.icon_color ? card.icon_color : t.dim);
}
void project_inspector(State &s, ProjectUi &v, bool busy)
{
    const auto &m = pui::met();
    const float w = ImGui::GetContentRegionAvail().x;
    auto &arts = s.projectGraph["artifacts"];
    auto &jobs = s.projectGraph["jobs"];
    if (v.propTab == 3)
    {
        pui::section_title("Batch workflow");
        project_workflow_panel(s, busy);
        return;
    }
    if (!v.selectedJob.empty())
    {
        auto it = v.jobAt.find(v.selectedJob);
        if (it == v.jobAt.end())
        {
            ImGui::TextDisabled("Select a node to see its details.");
            return;
        }
        auto &job = jobs[it->second];
        if (v.propTab == 1 || v.propTab == 2)
        {
            rsr::ui::hint("This tab is for files. Select a file in the graph.");
            return;
        }
        pui::ThumbCard card;
        pui::Module mod;
        const bool known = project_tool_module(ueng_cstr(job, "module"), mod);
        card.icon = known ? pui::module_info(mod).icon : pui::Icon::Edit;
        card.icon_color = known ? pui::module_color(mod) : 0;
        project_preview(card, w);
        pui::push_font_semibold();
        ImGui::TextUnformatted(project_tool_label(ueng_cstr(job, "module")).c_str());
        pui::pop_font();
        const char *l;
        const auto tone = project_job_status(job, l);
        pui::prop_label("Node");
        ImGui::TextUnformatted("Job");
        pui::prop_label("Action");
        ImGui::TextWrapped("%s", ueng_cstr(job, "action"));
        pui::prop_label("Status");
        pui::chip(l, tone, true);
        pui::prop_label("Started");
        ImGui::TextWrapped("%s", ueng_cstr(job, "startedUtc"));
        pui::prop_label("Inputs");
        ImGui::Text("%zu", project_job_inputs(s, v, it->second).size());
        pui::prop_label("Outputs");
        ImGui::Text("%zu", project_job_outputs(s, v, it->second).size());
        ImGui::Dummy({0, m.space_s});
        ImGui::BeginDisabled(busy);
        if (pui::primary_button("Run again", pui::Icon::Play, {-1, 0}))
            project_ui_action(s, [&] { project_run_job(s, it->second); });
        if (pui::secondary_button("Run from here", pui::Icon::Play, {-1, 0}))
            project_ui_action(s, [&] { project_run_downstream(s, v); });
        tip("Runs this job and every job that uses its results");
        ImGui::EndDisabled();
        if (pui::secondary_button("Copy command", pui::Icon::Copy, {-1, 0}))
        {
            project_ui_action(s, [&] {
                std::string text;
                for (auto &x : project_command(s, v, it->second))
                    text += (text.empty() ? "" : " ") + x;
                ImGui::SetClipboardText(text.c_str());
            });
        }
        return;
    }
    auto *selected = project_find(s, s.projectSelected);
    if (!selected)
    {
        rsr::ui::hint("Select a file or a job to see its details.");
        return;
    }
    auto &a = *selected;
    if (v.propTab == 0)
    {
        pui::ThumbCard card;
        bool image = false;
        card.icon = project_kind_icon(ueng_cstr(a, "kind"), image);
        if (image && pui::thumbnails_device())
        {
            const char *path = ueng_cstr(a, "path");
            pui::apply_thumb(
                card, pui::thumbnail(
                          project_thumb_key(a), [&] { return project_thumbnail_source(path); }, pui::ThumbSize::Large));
        }
        project_preview(card, w);
        pui::push_font_semibold();
        ImGui::TextWrapped("%s", ueng_cstr(a, "name"));
        pui::pop_font();
        pui::prop_label("Node");
        ImGui::TextWrapped("%s", v.nodeKind.c_str());
        pui::prop_label("Status");
        pui::chip(v.statusLabel.c_str(), v.statusTone, true);
        pui::prop_label("Used for");
        ImGui::TextWrapped("%s", v.downstream.empty() ? "Nothing uses it yet" : v.downstream.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", ueng_cstr(a, "path"));
        if (v.edit)
        {
            pui::hint_box(v.editHint.c_str());
            ImGui::BeginDisabled(busy);
            if (pui::primary_button("Keep this edit", pui::Icon::Check))
                project_ui_action(s, [&] { project_request(s, "adopt", {"--artifact", str(a, "id")}); });
            ImGui::EndDisabled();
            tip("The project uses the file as it is now. What was made from the old one still has to be made "
                "again.");
            if (ImGui::GetContentRegionAvail().x > ImGui::GetItemRectSize().x + 110 * m.scale)
                ImGui::SameLine();
            if (pui::secondary_button("Compare", pui::Icon::Copy))
                v.propTab = 2;
        }
        else if (v.needsRerun)
        {
            pui::hint_box("A file this was made from has changed. Run from here to make it again.");
            ImGui::BeginDisabled(busy);
            if (pui::primary_button("Run from here", pui::Icon::Play, {-1, 0}))
                project_ui_action(s, [&] { project_run_downstream(s, v); });
            ImGui::EndDisabled();
        }
        else if (v.statusTone == pui::Tone::Err)
        {
            const auto maker = v.jobAt.find(project_producer(s, v, unsigned(selected - arts.Begin())));
            if (maker == v.jobAt.end())
                pui::hint_box("This file is missing. Put it back in its folder, then refresh the file status.",
                              pui::Tone::Err, pui::Icon::Error);
            else
            {
                pui::hint_box("This file is missing or was not made. Run its job again to make it.", pui::Tone::Err,
                              pui::Icon::Error);
                ImGui::BeginDisabled(busy);
                if (pui::primary_button("Make it again", pui::Icon::Play, {-1, 0}))
                    project_ui_action(s, [&] { project_run_job(s, maker->second); });
                ImGui::EndDisabled();
            }
        }
        if (pui::section_header("Send to", -1, true))
        {
            tip("The file and its dependencies are checked first. Conversion starts only when you run it there.");
            if (a.HasMember("bindings") && a["bindings"].IsArray())
            {
                unsigned k = 0;
                float x = 0;
                for (auto &binding : a["bindings"].GetArray())
                {
                    if (k >= v.sendLabels.size())
                        break;
                    const char *label = v.sendLabels[k].c_str();
                    ImGui::PushID(int(k++));
                    const float bw = ImGui::CalcTextSize(label).x + m.space_xl * 2;
                    if (x > 0 && x + bw < w)
                        ImGui::SameLine(0, m.space_s);
                    else
                        x = 0;
                    x += bw + m.space_s;
                    ImGui::BeginDisabled(busy || str(a, "status") != "ready");
                    pui::Module destination;
                    const auto icon = project_tool_module(ueng_cstr(binding, "tool"), destination)
                                          ? pui::module_info(destination).icon
                                          : pui::Icon::ChevronRight;
                    if (pui::secondary_button(label, icon))
                        project_ui_action(s, [&] { project_send(s, a, binding); });
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
            }
        }
        if (pui::section_header("File verification", -1, false))
        {
            pui::push_font_small();
            for (auto key : {"observedSha256", "sha256"})
            {
                std::string value = ueng_cstr(a, key);
                pui::prop_label(key[0] == 'o' ? "SHA-256" : "Recorded");
                const auto brief =
                    value.size() > 18 ? value.substr(0, 8) + "..." + value.substr(value.size() - 6) : value;
                ImGui::TextWrapped("%s", value.empty() ? "Not checked" : brief.c_str());
                if (!value.empty() && ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", value.c_str());
            }
            pui::pop_font();
        }
        if (pui::section_header("History", int(v.history.size()), false))
        {
            for (auto j : v.history)
            {
                const auto &job = jobs[j];
                ImGui::PushID(int(j));
                const auto label = project_tool_label(ueng_cstr(job, "module")) + "  " + ueng_cstr(job, "action");
                if (ImGui::Selectable(label.c_str()))
                {
                    v.selectedJob = ueng_cstr(job, "id");
                    v.focus = "j:" + v.selectedJob;
                }
                ImGui::PopID();
            }
            if (ImGui::Selectable("View job history"))
                v.propTab = 1;
        }
        if (a.HasMember("inputs") && a["inputs"].IsArray() && !a["inputs"].Empty() &&
            pui::section_header("Depends on", int(a["inputs"].Size()), false))
        {
            for (auto &input : a["inputs"].GetArray())
                if (input.IsString())
                {
                    auto dependency = project_find(s, input.GetString());
                    ImGui::PushID(input.GetString());
                    if (ImGui::Selectable(dependency ? ueng_cstr(*dependency, "name") : input.GetString()))
                    {
                        project_select_asset(s, v, input.GetString());
                        v.focus = std::string("a:") + input.GetString();
                    }
                    ImGui::PopID();
                }
        }
        if (!v.usedBy.empty() && pui::section_header("Used by", int(v.usedBy.size()), false))
        {
            for (auto i : v.usedBy)
            {
                ImGui::PushID(int(i));
                if (ImGui::Selectable(ueng_cstr(arts[i], "name")))
                {
                    project_select_asset(s, v, ueng_cstr(arts[i], "id"));
                    v.focus = std::string("a:") + ueng_cstr(arts[i], "id");
                }
                ImGui::PopID();
            }
        }
    }
    else if (v.propTab == 1)
    {
        pui::section_title("History", int(v.history.size()));
        for (auto j : v.history)
        {
            auto &job = jobs[j];
            const char *l;
            const auto tone = project_job_status(job, l);
            ImGui::PushID(int(j));
            pui::status_dot(tone);
            ImGui::SameLine(0, m.space_s);
            if (ImGui::Selectable(project_tool_label(ueng_cstr(job, "module")).c_str(), false))
            {
                v.selectedJob = ueng_cstr(job, "id");
                v.focus = "j:" + v.selectedJob;
                v.propTab = 0;
            }
            ImGui::TextDisabled("%s", ueng_cstr(job, "startedUtc"));
            ImGui::PopID();
        }
        if (v.history.empty())
            ImGui::TextDisabled("No job has made or used this file yet.");
        ImGui::Dummy({0, m.space_s});
        if (pui::section_header("All jobs", int(jobs.Size()), false))
        {
            if (ImGui::BeginTable("project-jobs", 5,
                                  ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_BordersInnerV,
                                  {0, 0}))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                for (auto name : {"Tool", "Action", "Status", "Inputs", "Outputs"})
                    ImGui::TableSetupColumn(name);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(int(jobs.Size()));
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        auto &job = jobs[jobs.Size() - 1 - unsigned(i)];
                        ImGui::TableNextRow();
                        for (auto key : {"module", "action", "status"})
                        {
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(ueng_cstr(job, key));
                        }
                        for (auto key : {"inputs", "outputs"})
                        {
                            ImGui::TableNextColumn();
                            ImGui::Text("%u", job.HasMember(key) && job[key].IsArray() ? job[key].Size() : 0);
                        }
                    }
                ImGui::EndTable();
            }
        }
    }
    else
    {
        pui::section_title("File verification");
        ImGui::TextWrapped("%s", ueng_cstr(a, "path"));
        const char *sha = ueng_cstr(a, "sha256");
        const char *seen = ueng_cstr(a, "observedSha256");
        pui::prop_label("Status");
        pui::chip(v.statusLabel.c_str(), v.statusTone, true);
        pui::prop_label("Recorded");
        pui::push_font_mono();
        ImGui::TextWrapped("%s", sha[0] ? sha : "none");
        pui::pop_font();
        pui::prop_label("Current");
        pui::push_font_mono();
        ImGui::TextWrapped("%s", seen[0] ? seen : "not checked");
        pui::pop_font();
        if (a.HasMember("size") && a["size"].IsUint64())
        {
            pui::prop_label("Size");
            ImGui::Text("%.1f KB", double(a["size"].GetUint64()) / 1024.0);
        }
        if (a.HasMember("revision") && a["revision"].IsInt())
        {
            pui::prop_label("Version");
            ImGui::Text("%d", a["revision"].GetInt());
        }
        ImGui::Dummy({0, m.space_s});
        ImGui::BeginDisabled(busy);
        if (pui::secondary_button("Refresh file status", pui::Icon::Refresh, {-1, 0}))
            project_ui_action(s, [&] { project_request(s, "refresh"); });
        ImGui::EndDisabled();
        tip("Looks for files that changed or are missing, and for results that have to be made again");
    }
}
/* ---------------------------------------------------------------- tutorials */
/* The example project takes the place of the open one while a tutorial runs. The open project is set aside whole, with
   its graph, view and undo steps, and comes back when the tutorial ends. */
struct ProjectKept
{
    std::string file, loaded, selected, focus, job, filter, addFilter;
    fs::file_time_type stamp{};
    J graph;
    int view = 0, propTab = 0;
    bool grouped = true, whole = false;
    ImVec2 pan{};
    float zoom = 1;
    std::deque<ProjectChange> undo, redo;
};
void project_tutorial_open(State &s, ProjectUi &v)
{
    namespace tutorial = rsr::ui::tutorial;
    const auto file = path_text(tutorial::example("project/example.resource-project.json"));
    if (s.projectFile == file || project_busy(s) || s.projectAwaiting)
        return;
    auto kept = std::make_shared<ProjectKept>();
    kept->file = s.projectFile;
    kept->loaded = s.projectLoadedFile;
    kept->selected = s.projectSelected;
    kept->focus = v.focus;
    kept->job = v.selectedJob;
    kept->filter = v.filter;
    kept->addFilter = v.addFilter;
    kept->stamp = s.projectStamp;
    kept->graph.Swap(s.projectGraph);
    kept->view = v.view;
    kept->propTab = v.propTab;
    kept->grouped = v.grouped;
    kept->whole = v.whole;
    kept->pan = v.pan;
    kept->zoom = v.zoom;
    kept->undo = std::move(v.undo);
    kept->redo = std::move(v.redo);
    tutorial::on_exit([kept] {
        auto &now = state();
        auto &shown = project_ui();
        if (!tutorial::in_workspace(path_utf8(now.projectFile)))
            return; /* another project was opened since */
        now.projectFile = kept->file;
        now.projectLoadedFile = kept->loaded;
        now.projectSelected = kept->selected;
        now.projectStamp = kept->stamp;
        now.projectGraph.Swap(kept->graph);
        shown.indexed = false;
        project_ui_action(now, [&] { project_index(now, shown); });
        shown.undo = std::move(kept->undo);
        shown.redo = std::move(kept->redo);
        shown.focus = kept->focus;
        shown.selectedJob = kept->job;
        shown.view = kept->view;
        shown.propTab = kept->propTab;
        shown.grouped = kept->grouped;
        shown.whole = kept->whole;
        shown.pan = kept->pan;
        shown.zoom = kept->zoom;
        shown.framedFocus.clear();
        std::snprintf(shown.filter, sizeof shown.filter, "%s", kept->filter.c_str());
        std::snprintf(shown.addFilter, sizeof shown.addFilter, "%s", kept->addFilter.c_str());
        settings(now);
    });
    std::error_code ec;
    fs::remove(path_utf8(file + ".graph.json"), ec); /* the example starts without moved nodes and wires */
    s.projectFile = file;
    s.projectLoadedFile.clear();
    s.projectSelected.clear();
    v.indexed = false;
    v.view = v.propTab = 0;
    v.filter[0] = v.addFilter[0] = 0;
    v.grouped = true;
    v.whole = false;
    v.frame = true;
    project_ui_action(s, [&] { project_read(s); });
}
void project_tutorial(State &s, ProjectUi &v)
{
    namespace tutorial = rsr::ui::tutorial;
    if (!tutorial::running())
        return;
    if (RSR_TUT_REQUEST("project.example.load"))
        project_tutorial_open(s, v);
    const auto wired = [](const std::optional<std::vector<ProjectArg>> &args, bool open) {
        return args ? std::count_if(args->begin(), args->end(),
                                    [&](auto &x) { return x.open == open && (open || !x.id.empty()); })
                    : 0;
    };
    const auto last = [&](bool open) {
        return !v.undo.empty() && std::any_of(v.undo.back().wires.begin(), v.undo.back().wires.end(), [&](auto &w) {
            return wired(w.after, open) > wired(w.before, open);
        });
    };
    const bool example = tutorial::in_workspace(path_utf8(s.projectFile));
    RSR_TUT_STATE("project.example.open", example);
    RSR_TUT_STATE("project.unsaved", !example && (project_busy(s) || s.projectAwaiting || project_workflow_unsaved(s)));
    RSR_TUT_STATE("project.moved", !v.undo.empty() && v.undo.back().wires.empty() && !v.undo.back().places.empty());
    RSR_TUT_STATE("project.wire.cut", last(true));
    RSR_TUT_STATE("project.wire.connected", last(false));
    RSR_TUT_STATE("project.wire.selected", !v.wireSelFrom.empty());
    RSR_TUT_STATE("project.undone", !v.redo.empty());
    RSR_TUT_STATE("project.job.selected", !v.selectedJob.empty());
    RSR_TUT_STATE("project.focused", !v.focus.empty());
    RSR_TUT_STATE("project.asset.star", example && v.selectedJob.empty() && s.projectSelected == "star");
    if (!example)
        return;
    if (const char *tab = RSR_TUT_REQUEST("project.tab"))
        for (int i = 0; const char *name : {"Node", "History", "Verification", "Batch workflow"})
        {
            if (std::string_view(tab) == name)
                v.propTab = i;
            ++i;
        }
    if (const char *view = RSR_TUT_REQUEST("project.view"))
        for (int i = 0; const char *name : {"Graph", "Cards", "Table"})
        {
            if (std::string_view(view) == name)
                v.view = i;
            ++i;
        }
    if (RSR_TUT_DO("project.frame"))
    {
        v.view = 0;
        v.focus.clear();
        v.frame = true;
    }
    if (RSR_TUT_REQUEST("project.workflow.example"))
    {
        std::map<std::string, std::string> before;
        for (const char *key : {"inputs", "steps", "output", "recipe", "editor", "workers"})
            before[key] = s.values[std::string("workflow/") + key];
        tutorial::on_exit([before] {
            for (auto &[key, value] : before)
                state().values["workflow/" + key] = value;
        });
        s.values["workflow/inputs"] = path_text(tutorial::example("project/icon_key.png")) + "\n" +
                                      path_text(tutorial::example("project/icon_star.png"));
        s.values["workflow/steps"] = "atlas";
        s.values["workflow/output"] = path_text(tutorial::example("project/batch"));
        s.values["workflow/recipe"].clear();
        s.values["workflow/editor"].clear();
        v.propTab = 3;
    }
}
/* The canvas gestures of a tutorial, done with the same functions as the mouse and only on the example project. */
void project_tutorial_graph(State &s, ProjectUi &v)
{
    namespace tutorial = rsr::ui::tutorial;
    if (!tutorial::running() || !tutorial::in_workspace(path_utf8(s.projectFile)))
        return;
    if (const char *key = RSR_TUT_REQUEST("project.select"))
        if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
            project_choose_node(s, v, it->second, false);
    if (const char *key = RSR_TUT_REQUEST("project.move"))
        if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
        {
            const auto &n = v.nodes[size_t(it->second)];
            project_move(v, it->second, {n.pos.x, n.pos.y + n.size.y * .5f});
            ProjectChange change;
            project_hold(v, change, key);
            project_ui_action(s, [&] { project_commit(s, v, std::move(change)); });
        }
    const auto ends = [](std::string_view wire) {
        const auto split = wire.find('>');
        return std::pair{std::string(wire.substr(0, split)),
                         split == wire.npos ? std::string() : std::string(wire.substr(split + 1))};
    };
    if (const char *wire = RSR_TUT_REQUEST("project.disconnect"))
        project_ui_action(s, [&] {
            const auto [from, to] = ends(wire);
            v.wireSelFrom.clear();
            project_disconnect(s, v, from, to);
        });
    if (const char *wire = RSR_TUT_REQUEST("project.connect"))
        project_ui_action(s, [&] {
            const auto [from, to] = ends(wire);
            v.wireFrom = from;
            v.wireBack = false;
            v.wireCut.clear();
            v.dropAt.reset();
            project_wire_loop(s, v);
            project_drop_wire(s, v, to, "");
        });
    if (RSR_TUT_DO("project.undo"))
        project_ui_action(s, [&] { project_undo(s, v, false); });
}
void project_workspace_ui(State &s)
{
    try
    {
        if (!project_ui().captureDemo)
            project_read_async(s);
    }
    catch (const std::exception &error)
    {
        s.error = error.what();
        s.projectGraph.SetObject();
        s.projectLoadedFile.clear();
    }
    const bool busy = project_busy(s) || s.projectAwaiting;
    if (!busy && !project_ui().captureDemo && s.projectLoadedFile == s.projectFile && !s.projectFile.empty())
        universal_ask_game_of(path_utf8(s.projectFile), "project", [] {});
    auto &v = project_ui();
    const auto &m = pui::met();
    project_tutorial(s, v);
    project_register_palette();
    pui::palette::set_context("project");
    project_index(s, v);
    if (s.values["workflow/focus"] == "1")
    {
        s.values["workflow/focus"].clear();
        v.propTab = 3;
    }
    if (!s.dropped[11].empty() && !busy)
        project_ui_action(s, [&] {
            auto paths = std::move(s.dropped[11]);
            s.dropped[11].clear();
            std::vector<std::string> args;
            for (auto &p : paths)
            {
                args.push_back("--input");
                args.push_back(p);
            }
            project_request(s, "import", args);
        });
    const bool hasGraph = s.projectGraph.IsObject() && s.projectGraph.HasMember("artifacts");
    if (hasGraph)
    {
        project_build(s, v);
        project_detail(s, v);
        project_tutorial_graph(s, v);
    }
    const int request = std::exchange(v.request, 0);
    if (request)
        project_ui_action(s, [&] {
            auto &output = s.values["workflow/output"];
            switch (request)
            {
            case ProjectNew:
                project_new(s);
                break;
            case ProjectOpen:
                project_open(s);
                break;
            case ProjectImport:
                project_import_files(s);
                break;
            case ProjectImportFolder:
                project_import_folder(s);
                break;
            case ProjectRefresh:
                project_request(s, "refresh");
                break;
            case ProjectRunNode:
                if (v.selectedNode >= 0 && v.selectedNode < int(v.nodes.size()) &&
                    v.nodes[size_t(v.selectedNode)].kind == 1)
                    project_run_job(s, v.nodes[size_t(v.selectedNode)].index);
                else
                    throw Error("Select a job in the graph first.");
                break;
            case ProjectRunDownstream:
                project_run_downstream(s, v);
                break;
            case ProjectRunStale:
                if (v.staleJobs.empty())
                    throw Error("No job is out of date.");
                ImGui::OpenPopup("Run outdated jobs");
                break;
            case ProjectAccept:
                if (v.edit)
                    project_request(s, "adopt", {"--artifact", s.projectSelected});
                else
                    throw Error("The selected file was not edited outside RUT.");
                break;
            case ProjectFrame:
                v.frame = true;
                break;
            case ProjectWorkflow:
                v.propTab = 3;
                break;
            case ProjectWorkflowOpen:
                project_workflow_open(s);
                v.propTab = 3;
                break;
            case ProjectWorkflowRun: {
                auto &recipe = s.values["workflow/recipe"];
                if (recipe.empty())
                    throw Error("Prepare a workflow or open one first.");
                project_edits_flush(v);
                project_request(
                    s, "workflow-run",
                    {"--workflow", recipe, "--workers",
                     s.values["workflow/workers"].empty() ? std::string("auto") : s.values["workflow/workers"]});
                break;
            }
            case ProjectWorkflowCancel:
                if (!output.empty())
                    write(path_utf8(output) / "CANCEL", "");
                break;
            default:
                break;
            }
        });
    // Opening replaces the document. Reindex before any more access by node index.
    if (request == ProjectOpen || request == ProjectNew)
    {
        v.indexed = false;
        return;
    }
    const bool populated = hasGraph && (!s.projectGraph["artifacts"].Empty() || !s.projectGraph["jobs"].Empty());
    const auto room = ImGui::GetContentRegionAvail();
    const ImVec2 roomAt = ImGui::GetCursorScreenPos();
    const auto fit = pui::pane_fit(
        room,
        {populated ? "project.list" : nullptr, std::clamp(room.x * .165f, 240 * m.scale, 302 * m.scale),
         pui::pane_list_least()},
        {"project.props", m.tab_strip_w + std::clamp(room.x * .19f, 292 * m.scale, 360 * m.scale),
         pui::pane_props_least()},
        pui::pane_form_least());
    const float leftW = populated ? pui::pane_edge("project.list", pui::PaneSide::Left, roomAt, room) : 0;
    float propW = fit.second;
    if (populated)
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pui::tok().panel);
        ImGui::BeginChild("project-left", {leftW, room.y}, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        project_left(s, v, busy);
        ImGui::EndChild();
        ImGui::SameLine(0, 0);
        project_build(s, v);
    }
    const auto start = ImGui::GetCursorPos();
    const bool inlineHeader = populated && ImGui::GetContentRegionAvail().x - propW >= 1100 * m.scale;
    if (inlineHeader)
        propW = pui::pane_edge("project.props", pui::PaneSide::Right, roomAt, room);
    const float graphWidth = ImGui::GetContentRegionAvail().x - propW;
    if (inlineHeader)
        ImGui::BeginGroup();
    if (inlineHeader)
        ImGui::BeginChild("project-header-row", {graphWidth, m.header_h + m.strip_h}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar);
    pui::push_font_small();
    /* header: identity strip, module dropdown, Project Add Node Workflow menus, file chip, Graph Cards Table,
       jobs chip, Run stale */
    pui::Module next = pui::Module::Project;
    pui::area_header_begin("project-header", pui::Module::Project, &next);
    if (pui::header_menu_begin("Project"))
    {
        if (ImGui::MenuItem("New project...", nullptr, false, !busy))
            v.request = ProjectNew;
        if (ImGui::MenuItem("Open project...", nullptr, false, !busy))
            v.request = ProjectOpen;
        ImGui::Separator();
        if (ImGui::MenuItem("Refresh file status", nullptr, false, !busy))
            v.request = ProjectRefresh;
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Add"))
    {
        if (ImGui::MenuItem("Import assets...", nullptr, false, !busy))
            v.request = ProjectImport;
        if (ImGui::MenuItem("Import folder...", nullptr, false, !busy))
            v.request = ProjectImportFolder;
        ImGui::Separator();
        for (auto &tool : kProjectAddTools)
            if (tool.tool && ImGui::MenuItem(tool.label, nullptr, false, !busy))
                project_ui_action(s, [&] { project_add_tool(s, v, tool); });
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Node"))
    {
        const bool job =
            v.selectedNode >= 0 && v.selectedNode < int(v.nodes.size()) && v.nodes[size_t(v.selectedNode)].kind == 1;
        if (ImGui::MenuItem("Run again", nullptr, false, job && !busy))
            v.request = ProjectRunNode;
        if (ImGui::MenuItem("Run from here", "Shift+R", false, v.selectedNode >= 0 && !busy))
            v.request = ProjectRunDownstream;
        if (ImGui::MenuItem("Keep this edit", nullptr, false, v.edit && !busy))
            v.request = ProjectAccept;
        ImGui::Separator();
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !v.undo.empty()))
            project_ui_action(s, [&] { project_undo(s, v, false); });
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !v.redo.empty()))
            project_ui_action(s, [&] { project_undo(s, v, true); });
        ImGui::Separator();
        if (ImGui::MenuItem("Frame all", "F"))
            v.request = ProjectFrame;
        if (ImGui::MenuItem("Focus selection", nullptr, false, v.selectedNode >= 0))
        {
            v.focus = v.nodes[size_t(v.selectedNode)].key;
            v.view = 0;
        }
        if (ImGui::MenuItem("Show every node", nullptr, v.whole))
        {
            v.whole = !v.whole;
            v.focus.clear();
            v.builtFocus.clear();
            v.framedFocus.clear();
            v.view = 0;
        }
        pui::header_menu_end();
    }
    if (pui::header_menu_begin("Workflow"))
    {
        if (ImGui::MenuItem("Batch workflow"))
            v.request = ProjectWorkflow;
        if (ImGui::MenuItem("Open workflow...", nullptr, false, !busy))
            v.request = ProjectWorkflowOpen;
        if (ImGui::MenuItem("Run workflow", nullptr, false, !busy && !s.values["workflow/recipe"].empty()))
            v.request = ProjectWorkflowRun;
        if (ImGui::MenuItem("Cancel workflow", nullptr, false, busy))
            v.request = ProjectWorkflowCancel;
        pui::header_menu_end();
    }
    if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(v.fileName.c_str()).x + 570 * m.scale)
    {
        pui::header_gap();
        if (pui::chip(v.fileName.c_str(), pui::Tone::Neutral, false, s.projectFile.c_str()) && !busy)
            v.request = ProjectOpen;
    }
    pui::header_gap();
    static const char *const views[] = {"Graph", "Cards", "Table"};
    static const pui::Icon viewIcons[] = {pui::Icon::Graph, pui::Icon::Grid, pui::Icon::List};
    pui::segmented("view", &v.view, views, 3, viewIcons);
    if (!v.jobsLabel.empty() && ImGui::GetContentRegionAvail().x > 300 * m.scale)
    {
        pui::header_gap();
        if (pui::chip(v.jobsLabel.c_str(), busy ? pui::Tone::Accent : pui::Tone::Ok, true, "Job history"))
        {
            v.selectedJob.clear();
            v.propTab = 1;
            if (!s.projectSelected.empty())
                project_select_asset(s, v, s.projectSelected);
        }
    }
    pui::HeaderTail tail;
    if (!v.staleJobs.empty())
    {
        if (ImGui::GetContentRegionAvail().x > 275 * m.scale)
        {
            pui::header_gap();
            ImGui::BeginDisabled(busy || v.selectedNode < 0);
            if (pui::secondary_button("Run from here", pui::Icon::Play))
                v.request = ProjectRunDownstream;
            ImGui::EndDisabled();
        }
        tail.primary_label = v.staleLabel.c_str();
        tail.primary_icon = pui::Icon::Play;
        tail.primary_enabled = !busy;
        tail.primary_tooltip = "Run the jobs whose outputs are out of date";
    }
    else
    {
        tail.primary_label = "Run from here";
        tail.primary_enabled = !busy && v.selectedNode >= 0;
        tail.primary_tooltip = busy ? "Another job is running" : v.selectedNode < 0
                                          ? "Select a file or a job in the graph first"
                                          : "Run the selected node and everything after it  Shift+R";
    }
    const int header = pui::area_header_end(tail);
    pui::pop_font();
    if (inlineHeader)
    {
        ImGui::EndChild();
        // SameLine inherits the height of the full sidebar, so explicitly place
        // the canvas underneath the short header rather than below that sidebar.
        ImGui::SetCursorPos({start.x, start.y + m.header_h + m.strip_h});
    }
    if (header & pui::HeaderPrimaryClicked)
    {
        if (!v.staleJobs.empty())
            ImGui::OpenPopup("Run outdated jobs");
        else
            v.request = ProjectRunDownstream;
    }
    if (next != pui::Module::Project)
    {
        if (inlineHeader)
            ImGui::EndGroup();
        switch_module(s, next);
        return;
    }
    if (ImGui::BeginPopupModal("Run outdated jobs", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("Run %zu job%s again, because the files %s changed?", v.staleJobs.size(),
                    v.staleJobs.size() == 1 ? "" : "s", v.staleJobs.size() == 1 ? "it uses" : "they use");
        ImGui::TextDisabled("Files you edited outside RUT are kept");
        ImGui::Dummy({0, m.space_s});
        if (pui::primary_button("Run", pui::Icon::Play))
        {
            project_ui_action(s, [&] {
                for (auto j : v.staleJobs)
                    project_command(s, v, j);
                for (auto j : v.staleJobs)
                    project_run_job(s, j);
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0, m.space_s);
        if (pui::secondary_button("Cancel"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!populated)
    {
        if (v.propTab == 3)
        {
            if (pui::secondary_button("Back to project"))
                v.propTab = 0;
            project_workflow_panel(s, busy);
            return;
        }
        static const char *const buttons[] = {"Import assets", "Import folder", "Open project"};
        switch (pui::empty_state("project-empty", pui::Icon::Project, "Start a project", "Import assets or run a tool",
                                 buttons, 3, "Drop files to add them"))
        {
        case 0:
            v.request = ProjectImport;
            break;
        case 1:
            v.request = ProjectImportFolder;
            break;
        case 2:
            v.request = ProjectOpen;
            break;
        default:
            break;
        }
        return;
    }
    ImGui::SetCursorPosX(start.x);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!inlineHeader)
        propW = pui::pane_edge("project.props", pui::PaneSide::Right, ImGui::GetCursorScreenPos(), avail);
    const float centerW = std::max(1.f, avail.x - propW);
    ImGui::BeginChild("project-center", {centerW, avail.y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    if (v.view == 0)
    {
        project_canvas(s, v, {centerW, avail.y - m.control_h - m.space_s * 2});
        ImGui::Dummy({0, m.space_xs});
        ImGui::SetCursorPosX(m.space_m);
        project_canvas_bar(v);
    }
    else
    {
        ImGui::Dummy({0, m.space_xs});
        ImGui::SetCursorPosX(m.space_m);
        pui::search_field("##filter", v.filter, int(sizeof v.filter), "Filter project assets", nullptr,
                          std::min(420 * m.scale, centerW - 2 * m.space_m));
        ImGui::SameLine(0, m.space_m);
        ImGui::TextDisabled("%zu of %s", v.shown.size(), v.nodesLabel.c_str());
        ImGui::Dummy({0, m.space_xs});
        ImGui::SetCursorPosX(m.space_m);
        ImGui::BeginChild("project-list", {-m.space_m, 0});
        if (v.view == 1)
            project_cards(s, v);
        else
            project_table(s, v);
        ImGui::EndChild();
    }
    ImGui::EndChild();
    if (inlineHeader)
        ImGui::EndGroup();
    ImGui::SameLine(0, 0);
    const pui::PropTab ptabs[] = {{pui::Icon::Image, "Node"},
                                  {pui::Icon::Clock, "History", int(v.history.size()), pui::Tone::Neutral},
                                  {pui::Icon::Shield, "Verification", v.edit ? 1 : 0, pui::Tone::Warn},
                                  {pui::Icon::Sliders, "Batch workflow"}};

    pui::properties_column_begin("project-props", ptabs, 4, &v.propTab,
                                 {propW, inlineHeader ? room.y : avail.y});
    project_detail(s, v);
    pui::push_font_small();
    project_inspector(s, v, busy);
    pui::pop_font();
    pui::properties_column_end();
}
/* -------------------------------------------------- headless page renders (ui-kit-self-test, RSR_UI_KIT_PAGE) */
fs::path ueng_test_dir()
{
    static const auto dir = new_scratch_folder("rut-ueng-test");
    std::error_code ec;
    fs::create_directories(dir / "run", ec);
    return dir;
}
template <class F> void ueng_time_page(const char *name, int variant, int frame, F draw)
{
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    draw();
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
        std::fprintf(stderr, "%s page variant %d: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", name, variant,
                     total / 8, worst);
}
void reengineer_capture_data(State &s, int variant)
{
    auto &v = reengineer_ui();
    s.values["native/input"] = "r5apex.exe";
    s.values["native/output"] = "D:/analysis/r5";
    v.known = 41802;
    v.recovered = variant == 1 ? 15885 : v.known;
    v.findings = 128;
    v.hasProgress = v.databaseFound = v.targetExists = true;
    v.jobsDone = variant == 1 ? 3 : 12;
    v.jobsTotal = 12;
    v.fraction = float(v.recovered) / v.known;
    v.runStatus = variant == 1 ? "running" : "complete";
    v.modules.clear();
    for (auto name :
         {"r5apex.exe", "engine_ds.dll", "tier0.dll", "client.dll", "materialsystem.dll", "studiorender.dll",
          "vstdlib.dll", "filesystem_stdio.dll", "inputsystem.dll", "datacache.dll", "vphysics.dll", "launcher.dll"})
    {
        const auto i = int(v.modules.size());
        const bool done = i < v.jobsDone;
        v.modules.push_back({name,
                             done    ? "complete"
                             : i < 5 ? "running"
                                     : "queued",
                             done     ? 1.f
                             : i == 3 ? .6f
                             : i == 4 ? .25f
                                      : 0.f,
                             done    ? pui::Tone::Ok
                             : i < 5 ? pui::Tone::Accent
                                     : pui::Tone::Dim});
    }
    const char *names[] = {"CParticleSystemMgr::Update",
                           "ParticleSystem_Simulate",
                           "EFCT_ReadEmitter",
                           "EFCT_ReadRenderer",
                           "EFCT_ReadInit",
                           "EFCT_ReadOperator",
                           "EFCT_ReadForce",
                           "EFCT_ReadConstraint",
                           "Particle_Render",
                           "Particle_Free",
                           "ParticleCollection_Init",
                           "ParticleCollection_Emit",
                           "CParticleSystemDef::Precache",
                           "ParticleMgr_LoadAll",
                           "ParticleMgr_Shutdown",
                           "Particle_SortByDepth",
                           "Particle_UpdateBounds",
                           "EFCT_Validate"};
    const unsigned addresses[] = {0x4A2C10, 0x4A31F0, 0x522E80, 0x5230A0, 0x523100, 0x5232A0,
                                  0x523440, 0x5235E0, 0x523780, 0x523920, 0x523AC0, 0x523C60,
                                  0x523E00, 0x523FA0, 0x524140, 0x5242E0, 0x524480, 0x524620};
    const int hits[] = {12, 9, 7, 4, 3, 3, 3, 3, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1};
    std::string report = "[";
    for (int i = 0; i < 18; ++i)
    {
        char address[32];
        std::snprintf(address, sizeof address, "0x140%06X", addresses[i]);
        if (i)
            report += ",";
        report +=
            std::string("{\"hits\":") + std::to_string(hits[i]) + ",\"tagged\":" + (i % 2 ? "false" : "true") +
            ",\"binary\":\"C:/Games/Apex/r5apex.exe\",\"address\":\"" + address + "\",\"name\":\"" + names[i] +
            "\",\"status\":\"" + (i % 5 == 4 ? "indexed_only" : "decompiled") + "\",\"pseudocode\":\"void " + names[i] +
            "(float dt)\\n{\\n  for (i = 0; i < this->count; ++i) {\\n    sys = this->systems[i];\\n"
            "    if (sys->flags & 0x4)  /* paused */\\n      continue;\\n    ParticleSystem_Simulate(sys, dt);\\n"
            "  }\\n}\\n\\n/* called from ClientDLL_Update, CL_Frame */\\nvoid ParticleSystem_Simulate (sys, dt)\\n"
            "{\\n  emit = sys->emitters;\\n  while (emit) {\\n    EFCT_ReadEmitter (emit);\\n"
            "    ParticleCollection_Emit (sys, emit, dt);\\n    emit = emit->next;\\n  }\\n"
            "  Particle_UpdateBounds (sys);\\n}\"}";
    }
    report += "]";
    {
        std::scoped_lock lock(s.mutex);
        s.reports[NativeAnalysisPage] = report;
    }
    std::snprintf(v.query, sizeof v.query, "%s", "CL_ParticleSystem");
    v.resultsCompleted = ~0ull;
    v.polled = 1e30;
    v.testRunning = variant == 1;
    v.tool = variant == 2 ? 5 : 2;
    v.propTab = variant == 2 ? 0 : variant == 1 ? 2 : 0;
    v.allowRuntime = variant == 2;
    v.heroOpen = true;
    v.view = 0;
    v.codeTab = 0;
    ueng_results(s, v);
    v.propTab = 0;
    v.ghidraFound = true;
    v.ghidraLabel = "11.2 found";
    v.targetDetail = "SHA-256 verified, 42 MB, Season 3 build";
    v.log = "Log 214 lines";
    v.evidenceDetail = "128 tagged findings, updated 2 days ago";
    if (variant == 1)
    {
        v.analyzeDetail = "client.dll 60%, materialsystem.dll 25%";
        v.remaining = "about 6 min left";
    }
}
/* --ui-capture input (no sample data): RUT_CAPTURE_OPEN is a ';' list read the way Setup fills its fields. A folder
   holding a workbench progress.json is the analysis output, an SQLite file is the evidence database, any other
   existing file or folder is the target. RUT_CAPTURE_SELECT is the search text; with a database it runs the normal
   search job. Returns false without input so the caller keeps its own capture. */
bool reengineerCaptureRequested = false;
bool reengineer_capture_sample(State &s)
{
    std::vector<wchar_t> buffer(32768);
    auto env = [&](const wchar_t *name) {
        const auto n = rsr::env_setting_w(name, buffer.data(), DWORD(buffer.size()));
        return n && n < buffer.size() ? std::wstring(buffer.data(), n) : std::wstring();
    };
    const auto open = env(L"RUT_CAPTURE_OPEN");
    const auto wanted = path_text(fs::path(env(L"RUT_CAPTURE_SELECT")), false);
    bool any = false;
    for (std::size_t at = 0; at <= open.size();)
    {
        auto end = open.find(L';', at);
        if (end == std::wstring::npos)
            end = open.size();
        auto part = open.substr(at, end - at);
        at = end + 1;
        part.erase(0, part.find_first_not_of(L" \t\""));
        part.erase(part.find_last_not_of(L" \t\"") + 1);
        const fs::path path(part);
        std::error_code ec;
        if (part.empty() || !fs::exists(path, ec))
            continue;
        const auto text = path_text(fs::absolute(path, ec).lexically_normal(), false);
        if (fs::is_directory(path, ec) && fs::is_regular_file(path / "progress.json", ec))
            s.values["native/output"] = text;
        else if (fs::is_regular_file(path, ec) && [&] {
                     char magic[16]{};
                     std::ifstream file(path, std::ios::binary);
                     return file.read(magic, sizeof magic) && !std::memcmp(magic, "SQLite format 3", 16);
                 }())
            s.values["native/database"] = text;
        else
            s.values["native/input"] = text;
        any = true;
    }
    if (!any)
        return false;
    reengineerCaptureRequested = true;
    auto &v = reengineer_ui();
    std::snprintf(v.query, sizeof v.query, "%s", wanted.c_str());
    v.polled = -1e30;
    if (!wanted.empty() && !s.values["native/database"].empty())
        ueng_search(s, v);
    return true;
}
bool reengineer_capture_loading(State &s)
{
    return reengineerCaptureRequested && (s.running || !s.queue.empty());
}
void reengineer_test_page(int variant, int frame)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = NativeAnalysisPage;
    if (frame == 0)
        reengineer_capture_data(s, variant);
    ueng_time_page("reengineer", variant, frame, [&] { native_analysis_workspace_ui(s); });
}
void project_fixture(int variant, bool capture)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = ProjectPage;
    auto &v = project_ui();
    {
        if (variant == 1 || variant == 3)
            s.projectFile = path_text(rsr::workspace_root() / "projects" / "default.resource-project.json", false);
        else
        {
            const auto dir = capture ? fs::path{} : ueng_test_dir();
            const auto file =
                dir / (capture ? "apex_s3_weapons.resource-project.json" : "weapons.resource-project.json");
            auto art = [&](const char *id, const char *name, const char *kind, const char *status, const char *producer,
                           const char *inputs, bool edited, const char *bindings) {
                return std::string("{\"id\":\"") + id + "\",\"name\":\"" + name + "\",\"kind\":\"" + kind +
                       "\",\"status\":\"" + status + "\",\"path\":\"" + path_text(dir / name) +
                       "\",\"producer\":" + (producer ? std::string("\"") + producer + "\"" : std::string("null")) +
                       ",\"inputs\":[" + inputs + "],\"sha256\":\"9f2c41aa07e1b7\",\"observedSha256\":\"" +
                       (edited ? "3a07d2ff44c0" : "9f2c41aa07e1b7") + "\",\"size\":2097152,\"bindings\":[" + bindings +
                       "]}";
            };
            auto job = [&](const char *id, const char *module, const char *action, const char *status,
                           const char *inputs, const char *outputs, const char *when) {
                return std::string("{\"id\":\"") + id + "\",\"module\":\"" + module + "\",\"action\":\"" + action +
                       "\",\"status\":\"" + status + "\",\"inputs\":[" + inputs + "],\"outputs\":[" + outputs +
                       "],\"argv\":[\"" + module + "\",\"" + action + "\"],\"startedUtc\":\"2026-12-13T" + when +
                       ":00+00:00\"}";
            };
            const char *tex = "{\"tool\":\"materials\",\"page\":5,\"field\":\"input\",\"action\":\"create\"},"
                              "{\"tool\":\"atlas\",\"page\":10,\"field\":\"input\",\"action\":\"add\"},"
                              "{\"tool\":\"packing\",\"page\":7,\"field\":\"input\",\"action\":\"open\"}";
            std::string text = "{\"schema\":\"resource-project-v1\",\"artifacts\":[" +
                               art("a1", "w_r97.rmdl", "model", "ready", nullptr, "", false,
                                   "{\"tool\":\"porting\",\"page\":0,\"field\":\"input\",\"action\":\"port\"}") +
                               "," + art("a2", "w_r97 (Apex).rmdl", "model", "ready", "j1", "\"a1\"", false, "") + "," +
                               art("a3", "r97_albedo.dds", "texture", "stale", nullptr, "", true, tex) + "," +
                               art("a4", "r97_normal.dds", "texture", "ready", nullptr, "", false, tex) + "," +
                               art("a5", "r97_col", "material", "stale", "j2", "\"a3\",\"a4\"", false, "") + "," +
                               art("a6", "r97_custom.rpak", "package", "stale", "j3", "\"a2\",\"a5\"", false, "") +
                               "," + art("a7", "muzzle_flash_16.png", "texture", "ready", nullptr, "", false, tex) +
                               "," + art("a8", "muzzle_sheet", "texture", "pending", "j5", "\"a7\"", false, "") +
                               "],\"jobs\":[" + job("j1", "porting", "port", "passed", "\"a1\"", "\"a2\"", "09:12") +
                               "," + job("j2", "materials", "create", "passed", "\"a3\",\"a4\"", "\"a5\"", "09:40") +
                               "," + job("j3", "packing", "pack", "passed", "\"a2\",\"a5\"", "\"a6\"", "10:05") + "," +
                               job("j4", "retriever", "export", "failed", "\"a6\"", "", "10:06") + "," +
                               job("j5", "atlas", "build", "running", "\"a7\"", "\"a8\"", "10:30") + "]}";
            if (capture)
            {
                v.captureDemo = true;
                auto &graph = s.projectGraph;
                graph.Parse(text.c_str());
                if (graph.HasParseError())
                    throw Error("Invalid Project capture data");
                auto &alloc = graph.GetAllocator();
                auto &assets = graph["artifacts"];
                auto &jobs = graph["jobs"];
                const char *formats[] = {"R2 v53", "v8", "2048 BC7", "2048 BC5", "matl", "18.4 MB", "PNG", "flipbook"};
                for (unsigned i = 0; i < assets.Size(); ++i)
                    assets[i].AddMember("format", V(formats[i], alloc), alloc);
                assets[1]["name"].SetString("w_r97 (Apex)");
                jobs[4]["action"].SetString("muzzle_sheet");
                assets[6]["name"].SetString("muzzle_flash 16 frames");
                assets[7]["status"].SetString("running");
                assets[7].AddMember("progressPercent", 62, alloc);
                assets[2]["bindings"][0].Swap(assets[2]["bindings"][2]);
                assets[2]["bindings"][2]["tool"].SetString("retriever");
                const char *summaries[] = {"R2 to S3", "uber_sss", "R5 v8", "paks/Win64", "2048 sheet"};
                for (unsigned i = 0; i < jobs.Size(); ++i)
                {
                    jobs[i].AddMember("summary", V(summaries[i], alloc), alloc);
                    jobs[i].AddMember("workflowName",
                                      V(i < 4 ? "Port and pack weapons" : "Rebuild muzzle atlas", alloc), alloc);
                }
                jobs[3].AddMember("label", "Export to game", alloc);
                jobs[4].AddMember("progressPercent", 62, alloc);
                J next;
                next.Parse(R"({"id":"j6","module":"particles","action":"muzzle_r97","status":"pending",)"
                           R"("inputs":["a8"],"outputs":[],"workflowName":"Rebuild muzzle atlas"})");
                jobs.PushBack(V(next, alloc), alloc);
            }
            else
                write(file, text);
            s.projectFile = path_text(file, false);
        }
        s.projectLoadedFile.clear();
        s.projectSelected = variant == 1 || variant == 3 ? std::string() : "a3";
        try
        {
            if (!capture)
                project_read(s);
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "project fixture: %s\n", e.what());
        }
        v.view = variant >= 2 ? (variant == 2 ? 1 : 2) : 0;
        v.focus.clear();
        v.selectedJob.clear();
        v.propTab = 0;
        v.frame = false;
        v.focusFrame = true;
        v.indexed = false;
        v.filter[0] = 0;
    }
}
void project_test_page(int variant, int frame)
{
    if (frame == 0)
        project_fixture(variant, false);
    auto &s = state();
    ueng_time_page("project", variant, frame, [&] { project_workspace_ui(s); });
}
const bool uengTestPagesRegistered = (pui::register_test_page("reengineer", &reengineer_test_page),
                                      pui::register_test_page("project", &project_test_page), true);
bool project_capture_demo()
{
    return project_ui().captureDemo;
}
} // namespace universal_internal

bool universal_project_status(bool &openJobs)
{
    auto &s = state();
    auto &v = project_ui();
    if (!s.workspace || s.page != ProjectPage || v.view != 0 || !v.indexed || v.nodes.empty())
        return false;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto p = ImGui::GetWindowPos();
    const float w = ImGui::GetWindowWidth();
    auto *d = ImGui::GetWindowDrawList();
    const float y = p.y + (ImGui::GetWindowHeight() - m.type_small) * .5f;
    ui::status_hint("LMB", "Select");
    auto hint = [&](const char *key, const char *name) {
        if (ImGui::GetItemRectMax().x - p.x + ImGui::CalcTextSize(key).x + ImGui::CalcTextSize(name).x + 48 * m.scale <
            w * .53f)
        {
            ImGui::SameLine(0, m.space_l);
            ui::status_hint(key, name);
        }
    };
    hint("Drag", "Move or wire");
    if (!v.wireSelFrom.empty())
        hint("Delete", "Disconnect");
    hint("MMB", "Pan");
    hint("Shift+A", "Add node");
    hint("Shift+R", "Run from here");
    if (v.overview && !v.edges.empty())
        hint("Tab", v.grouped ? "Ungroup workflow" : "Group as workflow");
    ImGui::SameLine(w * .54f);
    if (ImGui::InvisibleButton("##project-jobs", {w * .19f, ImGui::GetFrameHeight()}))
        openJobs = true;
    const float end = p.x + w * .73f;
    const bool progress = !v.runningLabel.empty() && v.runningProgress >= 0;
    project_label(d, ImGui::GetFont(), m.type_small, {p.x + w * .54f, y}, end - (progress ? 90 * m.scale : 0), t.dim,
                  v.runningLabel.empty() ? (project_busy(s) ? "Working..." : "") : v.runningLabel.c_str());
    if (progress)
    {
        const float x = end - 80 * m.scale, mid = y + m.type_small * .5f;
        d->AddRectFilled({x, mid - 2}, {end, mid + 2}, t.raised);
        d->AddRectFilled({x, mid - 2}, {x + 80 * m.scale * v.runningProgress, mid + 2}, t.accent);
    }
    project_label(d, ImGui::GetFont(), m.type_small, {end + m.space_l, y}, p.x + w - m.space_m, t.dim, v.footer.c_str(),
                  true);
    return true;
}
} // namespace rsr
