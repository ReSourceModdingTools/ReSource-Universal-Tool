#pragma once
// Declarations shared by universal_reengineer.cpp and universal_project.cpp (was universal_project_ui.inl).
// Include after universal_internal.hpp.
#include "universal_internal.hpp"
namespace rsr
{
namespace universal_internal
{
namespace pui = ::rsr::ui;
template <class F> void project_ui_action(State &s, F action)
{
    try
    {
        action();
    }
    catch (const std::exception &error)
    {
        s.error = error.what();
    }
}
struct ReEngineerUi
{
    int jump = -1, tool = 0, scan = 1, mode = 0, view = 0, codeTab = 0, propTab = 0, selected = -1, request = 0;
    bool expanded = false, taggedOnly = false, shownTagged = false, decompiledOnly = false, heroOpen = true,
         logOpen = false, allowRuntime = false, allowProbes = false, manual = false, focusSearch = false,
         testRunning = false;
    std::shared_ptr<State::JobRun> captureRun; // turns captureFolder into a page
    std::string captureFolder;
    char query[256] = {};
    double sampleTime = -1;
    float sampleFraction = 0;
    std::string sampleOutput, remaining, ghidraVersion;
    bool hasTags = false;
    double polled = -10;
    bool hasProgress = false, targetExists = false, databaseFound = false, ghidraFound = false, debugActive = false;
    std::string runStatus, ghidraFor;
    int known = 0, recovered = 0, findings = 0, stale = 0, jobsDone = 0, jobsTotal = 0;
    float fraction = 0;
    struct Mod
    {
        std::string name, state;
        float fraction = 0;
        pui::Tone tone = pui::Tone::Dim;
    };
    std::vector<Mod> modules;
    std::string debugState = "The debugger is not running", controlResponse, rawReport;
    unsigned long long resultsCompleted = ~0ull;
    struct Row
    {
        std::string name, address, binary, module, status, body, function, hits;
        bool tagged = false;
    };
    std::vector<Row> rows;
    std::vector<int> shown;
    int shownMode = -1;
    bool shownDecompiled = false;
    std::string shownQuery;
    struct Ref
    {
        std::string source, target, kind;
    };
    std::vector<Ref> refs;
    std::string refsFor;
    std::string title, detail, target, targetDetail, analyzeDetail, evidenceDetail, runtimeDetail, log, ghidraLabel;
    char percent[16] = {};
};
#ifndef RUT_UNIVERSAL_TU_REENGINEER
// Defined in universal_reengineer.cpp.
bool project_busy(const State &s);
bool project_file_schema_ok(const V &doc);
const V *project_find(const State &s, const std::string &id);
std::string project_producer_label(const State &s, const V &artifact);
void project_read(State &s);
void project_read_async(State &s);
void project_request(State &s, const std::string &command, std::vector<std::string> rest = {});
std::string project_tool_label(const std::string &tool);
bool project_tool_module(std::string_view tool, pui::Module &out);
const char *ueng_cstr(const V &v, const char *key);
ReEngineerUi &reengineer_ui();
bool ueng_running(State &s, const ReEngineerUi &v);
void ueng_results(State &s, ReEngineerUi &v);
void ueng_search(State &s, ReEngineerUi &v);
#endif
} // namespace universal_internal
} // namespace rsr
