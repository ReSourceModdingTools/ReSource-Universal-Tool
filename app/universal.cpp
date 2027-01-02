// Original Universal workspace. Existing tool implementations remain in modules/.
#define NOMINMAX
#include <windows.h>
#include "formats/parallel_open.hpp"
#include "formats/scratch.hpp"
#include "foundation/background.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/job_log.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/replace_file.hpp"
#include "foundation/spawn.hpp"
#include "foundation/target_game.hpp"
#include "formats/settings.hpp"
#include <cstdio>
#include "engine/ui_panes.hpp"
#include "engine/alpha/preview_builder.hpp"
#include "formats/animation_preview.hpp"
#include "engine/map_graphics_device.hpp"
#include <mmsystem.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <charconv>
#include <initializer_list>
#include <cstdlib>
#include <cctype>
#include <deque>
#include <condition_variable>
#include <cstring>
#include <d3dcompiler.h>
#include "foundation/local_folder.hpp"
#include "modules/ReInterface/rui_scene_protocol.hpp"
#include "backends/imgui_impl_dx11.h"
#include "foundation/guid.hpp"
#include "formats/audio.hpp"
#include "formats/ui_preview.hpp"
#include "formats/auxiliary.hpp"
#include <set>
#include <cfloat>
#include "foundation/universal.hpp"
#include "foundation/source_games.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/core.hpp"
#include "engine/code_editor.hpp"
#include "modules/ReWire/rewire.hpp"
#include "foundation/squirrel_compile.hpp"
#include "imgui.h"
#include "engine/gui_actions.hpp"
#include "engine/tool_theme.hpp"
#include "engine/ui_kit.hpp"
#include "engine/ui_hint.hpp"
#include "engine/ui_command_palette.hpp"
#include "foundation/ui_tutorial.hpp"
#include "engine/ui_thumbnails.hpp"
#include "engine/ui_texture_inspector.hpp"
#include "foundation/ui_hibernate.hpp"
#include "foundation/ui_background.hpp"
#include <dxgi1_4.h>
#include "formats/texture_export_options.hpp"
#include <wrl/client.h>
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include "rapidjson/document.h"
#include "rapidjson/writer.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "modules/RePackage/packing/json_preview.h"
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <span>
#include <sstream>
#include <optional>
#include <future>
#include <bit>
#include <array>
#include <tuple>
#include "formats/atlas.hpp"
#include "modules/ReShader/shader_composer.hpp"
#include "formats/rpak.hpp"
#include "formats/structured.hpp"
#include "engine/texture_gpu.hpp"
#include "formats/vtf_preview.hpp"
#include "formats/map_editor.hpp"
#include "modules/ReBuild/map_gizmo_ui.hpp"
#include "modules/ReBuild/map_geometry_transform.hpp"
#include "modules/ReBuild/map_world_view.hpp"
#include "modules/ReBuild/map_compute_backend.hpp"
#include "modules/ReBuild/map_blender_bridge.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_compile_panel.hpp"
#include "modules/ReBuild/map_mod_package_panel.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/asset_locator.hpp"
#include <d3d11.h>
#include "formats/efct_edit.hpp"
#include "modules/ReIgnite/efct_rpak_patch.hpp"
#include "engine/scene_view.hpp"
#include "formats/animation_audio.hpp"
#include "modules/ReBuild/map_particle_preview.hpp"
#include "engine/texture_streaming.hpp"
#include "engine/preview_scene_camera.hpp"
#include "universal_internal.hpp"
#include "foundation/steady_space.hpp"
#include "universal_efct_editor.hpp"
#include "universal_redirect.hpp"
namespace rsr
{
namespace universal_internal
{
fs::path executable()
{
    wchar_t p[32768];
    auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        throw Error("RUT could not find its own program file. Start it again from its folder.");
    return p;
}
fs::path root()
{
    return executable().parent_path().parent_path();
}
/* Shares the file with writers and with a replace or delete, so reading never makes another process's save fail. */
bool try_read(const fs::path &p, std::string &out, std::string *why)
{
    out.clear();
    auto failed = [&] {
        if (why)
            *why = std::system_category().message(int(GetLastError()));
        return false;
    };
    const HANDLE file = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return failed();
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size))
        out.reserve(std::size_t(size.QuadPart));
    std::vector<char> block(1 << 20);
    DWORD got = 0;
    BOOL ok;
    while ((ok = ReadFile(file, block.data(), DWORD(block.size()), &got, nullptr)) && got)
        out.append(block.data(), got);
    const bool done = ok || failed();
    CloseHandle(file);
    return done;
}
std::string read(const fs::path &p)
{
    std::string out, why;
    if (!try_read(p, out, &why))
        throw Error("Cannot read " + path_text(p) + ": " + why);
    return out;
}
void write(const fs::path &p, const std::string &s)
{
    replace_file(p, {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()});
}
std::string json(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    v.Accept(w);
    return b.GetString();
}
std::string str(const V &v, const char *key)
{
    return v.IsObject() && v.HasMember(key) && v[key].IsString() ? v[key].GetString() : "";
}
bool flag(const V &v, const char *key)
{
    return v.HasMember(key) && v[key].IsBool() && v[key].GetBool();
}
// Game profiles are data owned by modules: every modules/<module>/game-profiles.json declares its games
// (id, label, executable, supported components, optional aliases) and component labels. No game is named in code.
// Install discovery is data too: a root is an environment folder, or the folder that a registry value names, plus a
// relative path. A launcher that lets the user move its library names the folder in a settings file of its own:
// that file (relative to the folder) and its key come before the folder itself. Registry entries name a key and its
// install-path values.
struct EnvRoot
{
    std::string env, path, key, value, file, setting;
};
struct RegistryEntry
{
    std::string key;
    std::vector<std::string> values;
};
struct GameDiscovery
{
    std::vector<std::string> folderNames;
    std::vector<EnvRoot> libraryRoots;
    std::vector<RegistryEntry> registry;
};
struct GameProfile
{
    std::string id, label, executable, pluginDir, module;
    std::vector<std::string> components, aliases;
    GameDiscovery discovery;
};
struct GameProfiles
{
    std::vector<GameProfile> games;
    std::map<std::string, std::string> componentLabels;
    std::vector<EnvRoot> storeRoots;
    std::vector<std::string> registryHives;
};
std::vector<std::string> strings(const V &v, const char *key)
{
    std::vector<std::string> out;
    if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
        for (auto &e : v[key].GetArray())
            if (e.IsString())
                out.push_back(e.GetString());
    return out;
}
std::vector<EnvRoot> env_roots(const V &v, const char *key)
{
    std::vector<EnvRoot> out;
    if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
        for (auto &e : v[key].GetArray())
            if (EnvRoot root{str(e, "env"), str(e, "path"), str(e, "key"), str(e, "value"), str(e, "file"), str(e, "setting")};
                !root.env.empty() || !root.key.empty())
                out.push_back(std::move(root));
    return out;
}
GameDiscovery game_discovery(const V &d)
{
    GameDiscovery out;
    out.folderNames = strings(d, "folderNames");
    out.libraryRoots = env_roots(d, "libraryRoots");
    if (d.IsObject() && d.HasMember("registry") && d["registry"].IsArray())
        for (auto &r : d["registry"].GetArray())
            if (auto key = str(r, "key"); !key.empty())
                out.registry.push_back({key, strings(r, "values")});
    return out;
}
const GameProfiles &game_profiles()
{
    static const GameProfiles loaded = [] {
        GameProfiles out;
        std::error_code ec;
        std::vector<fs::path> files;
        for (const auto &folder : rsr::tool_folders())
            if (fs::is_regular_file(folder / "game-profiles.json", ec))
                files.push_back(folder / "game-profiles.json");
        std::sort(files.begin(), files.end());
        for (const auto &file : files)
            try
            {
                J d;
                auto text = read(file);
                d.Parse(text.c_str(), text.size());
                if (d.HasParseError() || !d.IsObject())
                    continue;
                if (d.HasMember("games") && d["games"].IsObject())
                    for (auto it = d["games"].MemberBegin(); it != d["games"].MemberEnd(); ++it)
                    {
                        GameProfile g;
                        g.id = it->name.GetString();
                        g.label = str(it->value, "label");
                        g.executable = str(it->value, "executable");
                        g.pluginDir = str(it->value, "pluginDir");
                        g.module = path_text(file.parent_path().filename(), false);
                        for (auto key : {"components", "aliases"})
                            if (it->value.IsObject() && it->value.HasMember(key) && it->value[key].IsArray())
                                for (auto &v : it->value[key].GetArray())
                                    if (v.IsString())
                                        (key[0] == 'c' ? g.components : g.aliases).push_back(v.GetString());
                        if (it->value.IsObject() && it->value.HasMember("discovery") &&
                            it->value["discovery"].IsObject())
                            g.discovery = game_discovery(it->value["discovery"]);
                        out.games.push_back(std::move(g));
                    }
                if (d.HasMember("discovery") && d["discovery"].IsObject())
                {
                    for (auto &r : env_roots(d["discovery"], "storeRoots"))
                        out.storeRoots.push_back(std::move(r));
                    for (auto &h : strings(d["discovery"], "registryHives"))
                        if (std::find(out.registryHives.begin(), out.registryHives.end(), h) == out.registryHives.end())
                            out.registryHives.push_back(std::move(h));
                }
                if (d.HasMember("components") && d["components"].IsObject())
                    for (auto it = d["components"].MemberBegin(); it != d["components"].MemberEnd(); ++it)
                        if (auto label = str(it->value, "label"); !label.empty())
                            out.componentLabels.emplace(it->name.GetString(), label);
            }
            catch (const std::exception &)
            {
            }
        return out;
    }();
    return loaded;
}
const GameProfile *game_profile(std::string_view id)
{
    for (const auto &g : game_profiles().games)
        if (g.id == id || std::find(g.aliases.begin(), g.aliases.end(), id) != g.aliases.end())
            return &g;
    return nullptr;
}
// Label for a choice value declared by data: a game profile (id or alias) or a profiled component.
std::string profile_choice_label(const std::string &value)
{
    if (auto *g = game_profile(value); g && !g->label.empty())
        return g->label;
    const auto &labels = game_profiles().componentLabels;
    if (auto it = labels.find(value); it != labels.end())
        return it->second;
    return {};
}
std::wstring quote(const std::wstring &s)
{
    std::wstring o = L"\"";
    size_t n = 0;
    for (auto c : s)
    {
        if (c == L'\\')
        {
            ++n;
            continue;
        }
        if (c == L'\"')
            o.append(n * 2 + 1, L'\\');
        else
            o.append(n, L'\\');
        n = 0;
        o += c;
    }
    o.append(n * 2, L'\\');
    return o + L'\"';
}
std::wstring wide(const std::string &s)
{
    return path_utf8(s).wstring();
}
std::vector<std::string> split(const std::string &s)
{
    int n = 0;
    auto p = CommandLineToArgvW((L"arguments " + wide(s)).c_str(), &n);
    if (!p)
        throw Error("Invalid arguments");
    std::vector<std::string> a;
    for (int i = 1; i < n; ++i)
        a.push_back(path_text(fs::path(p[i]), false));
    LocalFree(p);
    return a;
}
std::string pick(bool folder, bool save)
{
    const auto path = rsr::dialogs::choose_one({.title = folder ? L"Select folder" : nullptr, .folder = folder, .save = save});
    return path.empty() ? std::string{} : path_text(path, false);
}
void tip(const char *s)
{
    if (s && *s && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", s);
}
/* Merge 2026-12-19 routing contract (SPEC section 2); defined with the app shell below. */
bool report_lane_page(int page);
int catalog_tool_index(const State &s, std::string_view id);
const char *page_catalog_tool(int page);
int page_tool_index(const State &s, int page);
void open_report_lane(State &s, int page);
void open_catalog_tool(State &s, std::string_view tool);
State &state()
{
    static State s;
    return s;
}
// ReBuild runs in its own process (map-editor); only that process draws it in-process.
bool map_editor_process = false;
bool map_preview_mode = false;
// A job object owns child processes too, so cancelling cannot leave converters behind.
// The Python RUT works with. It is known once the settings are read, which a command line run may not have done yet.
const std::string &python_in_use()
{
    auto &s = state();
    if (s.python.empty() && !s.loaded)
        load(s);
    if (s.python.empty())
        throw Error(rsr::python_missing_text());
    return s.python;
}
bool start_job_report(const std::string &id)
{
    try
    {
        std::wstring cmd;
        for (const auto &part : {wide(python_in_use()), std::wstring(L"-B"), rsr::script_path(L"universal_worker.py").wstring(),
                                 std::wstring(L"--host"), executable().wstring(), std::wstring(L"jobs"),
                                 std::wstring(L"--report"), wide(id)})
            cmd += (cmd.empty() ? L"" : L" ") + quote(part);
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION started{};
        if (!spawn_process(nullptr, cmd.data(), CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, root().c_str(), start, started))
            return false;
        CloseHandle(started.hThread);
        CloseHandle(started.hProcess);
        return true;
    }
    catch (const std::exception &) // no Python is set up: "jobs --report" writes it later
    {
        return false;
    }
}
int process(const std::vector<std::string> &args, const std::string &given, std::string *output, State *owner,
            const std::string &projectFile, bool mergeStderr, const std::string *input)
{
    const auto &python = given.empty() ? python_in_use() : given;
    auto home = root();
    std::vector<std::wstring> argv = {
        wide(python), L"-B", L"-u", rsr::script_path(L"universal_worker.py").wstring(), L"--host", executable().wstring()};
    if (!projectFile.empty() && !args.empty() && args.front() != "project" && args.front() != "--project")
    {
        argv.push_back(L"--project");
        argv.push_back(wide(projectFile));
    }
    // A run of the queue is in the job list however short it is, unless it only looks or keeps the project's records.
    if (owner && owner->current.run && !owner->current.looks && !args.empty() && args.front() != "project")
        argv.push_back(L"--queued");
    for (auto &a : args)
        argv.push_back(wide(a));
    std::wstring cmd;
    for (auto &a : argv)
    {
        if (!cmd.empty())
            cmd += L' ';
        cmd += quote(a);
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        throw Error("Windows could not start another program for this job. Close some programs and try again.");
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = (owner || mergeStderr) ? wr : GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE given_rd = nullptr, given_wr = nullptr; // what the program reads, for a text that must not be on its command line
    if (input && CreatePipe(&given_rd, &given_wr, &sa, DWORD(input->size())))
    {
        DWORD written = 0;
        WriteFile(given_wr, input->data(), DWORD(input->size()), &written, nullptr); // the pipe is as large as the text
        CloseHandle(given_wr);
        si.hStdInput = given_rd;
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> given_end(given_rd, &CloseHandle);
    PROCESS_INFORMATION pi{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!args.empty() && ((args.front() == "conversion-batch") ||
                          (args.front() == "--project" && args.size() > 2 && args[2] == "conversion-batch")))
    {
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (GlobalMemoryStatusEx(&memory))
        {
            // Memory safety only: the batch may use 3/4 of the physical memory available at launch.
            limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
            limits.JobMemoryLimit = SIZE_T(memory.ullAvailPhys * 3 / 4);
        }
    }
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    {
        CloseHandle(rd);
        CloseHandle(wr);
        if (job)
            CloseHandle(job);
        throw Error("Windows could not start another program for this job. Close some programs and try again.");
    }
    if (!spawn_process(nullptr, cmd.data(), CREATE_NO_WINDOW, home.c_str(), si, pi, job))
    {
        auto e = GetLastError();
        CloseHandle(rd);
        CloseHandle(wr);
        CloseHandle(job);
        throw Error("Cannot start " + python + " (Windows error " + std::to_string(e) + ").");
    }
    CloseHandle(wr);
    ui::job_log::started(pi.dwProcessId);
    rsr::job_log::Program program(pi.dwProcessId, path_text(fs::path(cmd), false));
    if (owner)
    {
        owner->job = job;
        // A cancel that came before the worker had started finds its job here.
        if (owner->cancel)
            TerminateJobObject(job, ui::job_log::kCancelled);
    }
    CloseHandle(pi.hThread);
    char b[8192];
    DWORD n;
    std::string eventBuffer;
    std::optional<rsr::map::PermitPause> pause(std::in_place); // the core belongs to the program now
    while (ReadFile(rd, b, sizeof(b), &n, nullptr) && n)
    {
        std::string chunk(b, n);
        rsr::job_log::beat();
        if (output)
            output->append(chunk);
        if (owner)
        {
            std::scoped_lock lock(owner->mutex);
            owner->log += chunk;
            if (owner->log.size() > 16 * 1024 * 1024)
                owner->log.erase(0, owner->log.size() - 8 * 1024 * 1024);
            {
                // Every command may emit schema-tagged event lines; the schema, not the command name,
                // selects the handler. Only JSON object lines are parsed; the buffer is trimmed once per chunk.
                eventBuffer += chunk;
                size_t start = 0, end;
                for (; (end = eventBuffer.find('\n', start)) != std::string::npos; start = end + 1)
                {
                    if (eventBuffer[start] != '{')
                        continue;
                    auto line = eventBuffer.substr(start, end - start);
                    J event;
                    event.Parse(line.c_str());
                    if (!event.HasParseError() && str(event, "schema") == "resource-studio-artifacts-v1")
                        owner->studioArtifactEvents.push_back(line);
                    if (!event.HasParseError() && str(event, "schema") == "resource-conversion-event-v1" &&
                        event.HasMember("id") && event["id"].IsUint64() && event.HasMember("page") &&
                        event["page"].IsInt() && event.HasMember("code") && event["code"].IsInt())
                        owner->preparedCompletions.push_back(
                            {event["page"].GetInt(), event["id"].GetUint64(), event["code"].GetInt()});
                    if (!event.HasParseError() && str(event, "schema") == "resource-conversion-output-v1")
                        owner->declaredOutput = str(event, "output");
                    if (!event.HasParseError() && str(event, "kind") == "asset-converted" &&
                        !str(event, "path").empty())
                        owner->portConvertedPaths.insert(str(event, "path"));
                }
                eventBuffer.erase(0, start);
            }
        }
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    pause.reset();
    DWORD code = 2;
    GetExitCodeProcess(pi.hProcess, &code);
    ui::job_log::ended(pi.dwProcessId, code);
    program.ended(code);
    CloseHandle(pi.hProcess);
    if (owner)
    {
        owner->job = nullptr;
    }
    CloseHandle(job);
    if (code)
        sweep_scratch(); // a cancelled or crashed tool could not remove its own folders
    return int(code);
}
void name_jobs(const V &catalog); // beside the module table
void load(State &s)
{
    // A source checkout can run the native packer without the optional command catalog.
    if (!fs::exists(root() / "build/catalog.json") && !fs::exists(rsr::script_path(L"universal_worker.py")))
        s.catalog.Parse(R"({"tools":[]})");
    else
        s.catalog.Parse(read(root() / "build/catalog.json").c_str());
    if (s.catalog.HasParseError() || !s.catalog.IsObject() || !s.catalog.HasMember("tools") ||
        !s.catalog["tools"].IsArray())
        throw Error("The list of commands (build/catalog.json) is damaged. Install RUT again.");
    name_jobs(s.catalog);
    auto p = rsr::workspace_root() / "universal-settings.json";
    if (fs::exists(p))
    {
        J j;
        j.Parse(read(p).c_str());
        if (j.IsObject())
        {
            if (j.HasMember("milesFolders") && j["milesFolders"].IsArray())
            {
                // The file replaces the list (a reload must not append) and each folder is kept once.
                s.milesFolders.clear();
                for (const auto &item : j["milesFolders"].GetArray())
                    if (item.IsString() && item.GetStringLength())
                    {
                        auto dir = fs::u8path(item.GetString());
                        if (std::none_of(s.milesFolders.begin(), s.milesFolders.end(), [&](const fs::path &saved) {
                                return !_wcsicmp(saved.c_str(), dir.c_str());
                            }))
                            s.milesFolders.push_back(std::move(dir));
                    }
            }
            if (j.HasMember("studioRecent") && j["studioRecent"].IsString())
                s.values["studio/shared/@recent"] = j["studioRecent"].GetString();
            // The last action of every page, and the file and options of ReMDL's tasks.
            if (j.HasMember("pageActions") && j["pageActions"].IsObject())
                for (const auto &route : kCatalogRoutes)
                    if (const int tool = route.pageTool ? catalog_tool_index(s, route.tool) : -1; tool >= 0)
                        for (int i = 0; i < catalog_action_count(s, tool); ++i)
                            if (str(s.catalog["tools"][tool]["actions"][i], "id") == str(j["pageActions"], route.tool))
                                s.pageAction[route.page] = i;
            if (j.HasMember("studioValues") && j["studioValues"].IsObject())
                for (auto entry = j["studioValues"].MemberBegin(); entry != j["studioValues"].MemberEnd(); ++entry)
                    if (entry->value.IsString())
                        s.values[entry->name.GetString()] = entry->value.GetString();
            s.projectFile = str(j, "projectFile");
            if (j.HasMember("python"))
                s.pythonChoice = str(j, "python");
            // Older versions saved a bare program name when nothing was chosen.
            if (!path_utf8(s.pythonChoice).is_absolute())
                s.pythonChoice.clear();
            if (j.HasMember("dependencies") && j["dependencies"].IsObject())
                for (auto it = j["dependencies"].MemberBegin(); it != j["dependencies"].MemberEnd(); ++it)
                    if (it->value.IsString())
                        s.deps[it->name.GetString()] = it->value.GetString();
            if (j.HasMember("sourceGames") && j["sourceGames"].IsObject())
                for (auto game = j["sourceGames"].MemberBegin(); game != j["sourceGames"].MemberEnd(); ++game)
                    s.sourceGames[game->name.GetString()] = strings(j["sourceGames"], game->name.GetString());
            if (j.HasMember("keepInstallBackups") && j["keepInstallBackups"].IsBool())
                s.keepBackups = j["keepInstallBackups"].GetBool();
            if (j.HasMember("shell") && j["shell"].IsObject())
            {
                auto &shell = j["shell"];
                s.shellMode = str(shell, "mode") == "tabs" ? 1 : 0;
                s.shellCollapsed =
                    shell.HasMember("collapsed") && shell["collapsed"].IsBool() && shell["collapsed"].GetBool();
                // Pins are saved by module name; files from before 2026-12-19 hold bits (shell_legacy_pins).
                if (shell.HasMember("pinned") && shell["pinned"].IsArray())
                {
                    s.shellPins = 0;
                    for (const auto &name : shell["pinned"].GetArray())
                        if (name.IsString())
                            if (const int m = shell_module_by_brand(name.GetString()); m >= 0)
                                s.shellPins |= 1u << m;
                }
                else if (shell.HasMember("pins") && shell["pins"].IsUint())
                    s.shellPins = shell_legacy_pins(shell);
            }
            if (j.HasMember("squirrelWorkspace") && j["squirrelWorkspace"].IsString())
                s.values["squirrel_re/workspace"] = j["squirrelWorkspace"].GetString();
        }
    }
    s.python = path_text(rsr::python_program(path_utf8(s.pythonChoice)), false);
    if (s.projectFile.empty())
        s.projectFile = path_text(rsr::workspace_root() / "projects/default.resource-project.json", false);
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_WORKSPACE", nullptr, 0))
    {
        wchar_t capture[32]{};
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_WORKSPACE", capture, 32) && capture[0] >= L'0' && capture[0] <= L'9')
        {
            s.page = std::clamp(int(wcstol(capture, nullptr, 10)), int(PortingPage), int(LastWorkspacePage));
            if (!page_exists(s.page))
                s.page = HomePage;
            if (const int tool = page_tool_index(s, s.page); tool >= 0)
                s.tool = tool;
        }
    }
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0))
    {
        wchar_t input[32768]{};
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_CONVERSION_INPUT", input, 32768))
            s.dropped[s.page].push_back(path_text(fs::path(input), false));
    }
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0))
    {
        wchar_t project[32768]{};
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PROJECT", project, 32768))
            s.projectFile = path_text(fs::path(project), false);
    }
    s.loaded = true;
}
namespace
{
std::string chosen_pack_tool(const State &s)
{
    const auto configured = s.deps.find("repackage");
    if (configured != s.deps.end() && !configured->second.empty())
        return configured->second;
    const auto legacy = s.deps.find("repak");
    if (legacy != s.deps.end() && lower(path_text(path_utf8(legacy->second).filename())).starts_with("repackage"))
        return legacy->second;
    return {};
}
fs::path bundled_pack_tool()
{
    return root() / "modules/RePackage/repackage/bin/RePackage.exe";
}
}
std::string effective_pack_tool(const State &s)
{
    if (auto chosen = chosen_pack_tool(s); !chosen.empty())
        return chosen;
    const auto bundled = bundled_pack_tool();
    std::error_code error;
    return fs::is_regular_file(bundled, error) ? path_text(bundled, false) : std::string{};
}
std::string pack_tool_seen(const State &s)
{
    auto tool = chosen_pack_tool(s);
    if (tool.empty())
        tool = path_text(bundled_pack_tool(), false);
    return background::file_seen(path_utf8(tool)) ? tool : std::string{};
}
/* Puts the shell's own keys into the settings file. Keys owned by other readers (runtime settings, "environment"
   switches, Python tools) survive every save, and a file that already says the same is not written again. */
void merge_settings(const J &own, const std::vector<const char *> &owned)
{
    std::scoped_lock lock(rsr::user_settings_mutex);
    const auto file = rsr::workspace_root() / "universal-settings.json";
    std::string before;
    J d;
    if (fs::exists(file))
        d.Parse((before = read(file)).c_str());
    if (d.HasParseError() || !d.IsObject())
        d.SetObject();
    // The game's folder is changed by choosing a game alone (save_game_choice): what this process knows of it can be older.
    const auto in_use = d.HasMember("dependencies") ? str(d["dependencies"], "gamePaks") : std::string{};
    for (const char *name : owned)
        if (const auto at = d.FindMember(name); at != d.MemberEnd())
            d.EraseMember(at); // keeps the order of the others
    auto &a = d.GetAllocator();
    for (auto it = own.MemberBegin(); it != own.MemberEnd(); ++it)
        d.AddMember(V(it->name, a), V(it->value, a), a);
    if (d.HasMember("dependencies") && d["dependencies"].IsObject())
    {
        d["dependencies"].RemoveMember("gamePaks");
        if (!in_use.empty())
            d["dependencies"].AddMember("gamePaks", V(in_use.c_str(), a), a);
    }
    if (const auto text = json(d); text != before)
        write(file, text);
}
/* The choice of the game: its id and folder, and the folders of games that are not the chosen one. Others that save at the
   same time wait: every save of this process runs in order. */
rsr::map::SharedTask<void> save_game_choice(State &s, std::optional<std::string> id, std::string folder,
                                          std::map<std::string, std::string> folders)
{
    if (id)
        s.deps["gamePaks"] = folder;
    s.settingsSave = rsr::map::map_async([before = std::move(s.settingsSave), id = std::move(id),
                                                     folder = std::move(folder), folders = std::move(folders)]() mutable {
                         if (before.valid())
                             before.wait();
                         before = {};
                         std::scoped_lock lock(rsr::user_settings_mutex);
                         const auto file = rsr::workspace_root() / "universal-settings.json";
                         std::string old;
                         J d;
                         if (fs::exists(file))
                             d.Parse((old = read(file)).c_str());
                         if (d.HasParseError() || !d.IsObject())
                             d.SetObject();
                         auto &a = d.GetAllocator();
                         const auto object = [&](const char *name) -> V & {
                             if (!d.HasMember(name) || !d[name].IsObject())
                             {
                                 d.RemoveMember(name);
                                 d.AddMember(V(name, a), V(rapidjson::kObjectType), a);
                             }
                             return d[name];
                         };
                         const auto put = [&](V &in, const std::string &name, const std::string &value) {
                             if (in.HasMember(name.c_str()))
                                 in[name.c_str()] = V(value.c_str(), a);
                             else
                                 in.AddMember(V(name.c_str(), a), V(value.c_str(), a), a);
                         };
                         for (const auto &[game, at] : folders)
                             put(object("games"), game, at);
                         if (id)
                         {
                             put(d, "game", *id);
                             put(object("dependencies"), "gamePaks", folder);
                         }
                         if (const auto text = json(d); text != old)
                             write(file, text);
                     }).share();
    return s.settingsSave;
}
/* Saves what the settings are now, on a thread of its own: writing safely waits for the disk, which can take seconds
   while jobs keep it busy. Saves run in the order they were asked for. */
rsr::map::SharedTask<void> save_settings(State &s)
{
    J d(rapidjson::kObjectType);
    std::vector<const char *> owned{"python",       "projectFile",  "dependencies",    "shell",
                                    "milesFolders", "studioRecent", "squirrelWorkspace"};
    auto &a = d.GetAllocator();
    if (!s.pythonChoice.empty())
        d.AddMember("python", V(s.pythonChoice.c_str(), a), a);
    d.AddMember("projectFile", V(s.projectFile.c_str(), a), a);
    V deps(rapidjson::kObjectType);
    for (auto &[k, v] : s.deps)
        deps.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
    d.AddMember("dependencies", deps, a);
    V shell(rapidjson::kObjectType);
    shell.AddMember("mode", V(s.shellMode == 1 ? "tabs" : "rail"), a);
    shell.AddMember("collapsed", s.shellCollapsed, a);
    V pinned(rapidjson::kArrayType);
    for (int m = 0; m < ui::kModuleCount; ++m)
        if ((s.shellPins >> m) & 1u)
            pinned.PushBack(V(rapidjson::StringRef(shell_module_brand(ui::Module(m)))), a);
    shell.AddMember("pinned", pinned, a);
    d.AddMember("shell", shell, a);
    V folders(rapidjson::kArrayType);
    for (const auto &dir : s.milesFolders)
        folders.PushBack(V(path_text(dir, false).c_str(), a), a);
    d.AddMember("milesFolders", folders, a);
    if (auto it = s.values.find("studio/shared/@recent"); it != s.values.end())
        d.AddMember("studioRecent", V(it->second.c_str(), a), a);
    if (!map_editor_process) // ReBuild's process shows no catalog page: what it knows of them is from its start
    {
        V actions(rapidjson::kObjectType), studio(rapidjson::kObjectType);
        for (const auto &route : kCatalogRoutes)
            if (const auto last = s.pageAction.find(route.page); route.pageTool && last != s.pageAction.end())
                if (const int tool = catalog_tool_index(s, route.tool);
                    last->second >= 0 && last->second < catalog_action_count(s, tool))
                    actions.AddMember(V(route.tool, a),
                                      V(str(s.catalog["tools"][tool]["actions"][last->second], "id").c_str(), a), a);
        for (const auto &[k, v] : s.values)
            if (k.starts_with("studio/") && k != "studio/shared/@recent" && !v.empty())
                studio.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
        V games(rapidjson::kObjectType);
        for (const auto &[id, chosen] : s.sourceGames)
        {
            V list(rapidjson::kArrayType);
            for (const auto &folder : chosen)
                list.PushBack(V(folder.c_str(), a), a);
            games.AddMember(V(id.c_str(), a), list, a);
        }
        owned.insert(owned.end(), {"pageActions", "studioValues", "sourceGames", "keepInstallBackups"});
        d.AddMember("keepInstallBackups", s.keepBackups, a);
        d.AddMember("sourceGames", games, a);
        d.AddMember("pageActions", actions, a);
        d.AddMember("studioValues", studio, a);
    }
    if (auto it = s.values.find("squirrel_re/workspace"); it != s.values.end())
        d.AddMember("squirrelWorkspace", V(it->second.c_str(), a), a);
    s.settingsSave = rsr::map::map_async([before = std::move(s.settingsSave), own = std::move(d),
                                                     owned = std::move(owned)]() mutable {
                         if (before.valid())
                             before.wait();
                         before = {};
                         merge_settings(own, owned);
                     }).share();
    return s.settingsSave;
}
void settings(State &s)
{
    save_settings(s);
    std::exchange(s.settingsSave, {}).get(); // the caller reports a failure
}
// The page a job is filed under: both RUI pages share 1.
int job_page(int page)
{
    return page == NativeRuiPage ? RuiEditorPage : page;
}
std::shared_ptr<State::JobRun> enqueue(State &s, std::vector<std::string> args, bool recordInProject)
{
    if (args.empty())
        return nullptr;
    State::QueuedJob job{std::move(args), job_page(s.page)};
    job.game = target_games::token();
    if (recordInProject)
    {
        job.settings = save_settings(s);
        job.projectFile = s.projectFile;
    }
    bool converts = true;
    for (const auto &arg : job.args)
        if (arg == "--help" || arg == "--plan" || arg == "--validate" || arg.starts_with("--inspect") ||
            arg == "inspect" || arg == "jobs" || arg == "validate" || arg == "preview" || arg == "routes" ||
            arg == "describe" || arg == "reflect")
            converts = false;
    job.looks = !converts;
    if (converts)
    {
        std::vector<std::string> inputs;
        for (const auto &arg : job.args)
        {
            std::error_code ec;
            auto path = path_utf8(arg);
            if (fs::is_regular_file(path, ec))
                inputs.push_back(path_text(fs::absolute(path).lexically_normal(), false));
        }
        for (auto &row : s.prepared[s.page])
            if (std::any_of(inputs.begin(), inputs.end(),
                            [&](const auto &path) { return !_stricmp(path.c_str(), row.path.c_str()); }))
            {
                row.state = 1;
                job.preparedPage = s.page;
                job.preparedRows = {row.id};
                // Only the worker knows what a relative path means to it; it declares its output then.
                if (auto output = job_queue::output_argument(job.args); path_utf8(output).is_absolute())
                    job.output = std::move(output);
                row.output.clear();
                row.made = prepared_record_of(s, row.path);
                break;
            }
    }
    auto run = job.run = std::make_shared<State::JobRun>();
    s.queue.push_back(std::move(job));
    return run;
}
void tick(State &s)
{
    if (s.settingsSave.valid() && s.settingsSave.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        try
        {
            std::exchange(s.settingsSave, {}).get();
        }
        catch (const std::exception &error)
        {
            s.error = error.what();
        }
    {
        std::scoped_lock lock(s.mutex);
        for (const auto &result : s.preparedCompletions)
            for (auto &row : s.prepared[result.page])
                if (row.id == result.id)
                    row.state = job_queue::row_state(result.code);
        s.preparedCompletions.clear();
    }
    if (s.running)
        return;
    if (s.worker.joinable())
    {
        if (!s.worker.ended())
            return;
        s.worker.join();
        job_queue::settle(s, s.current, s.result);
        std::scoped_lock lock(s.mutex);
        if (s.result == 0)
            job_queue::deliver(s, s.current, s.declaredOutput);
        s.declaredOutput.clear();
    }
    job_queue::drop_cancelled(s, [&](const State::QueuedJob &job) {
        std::scoped_lock lock(s.mutex);
        s.reports[job.page].clear();
        s.reportCodes[job.page] = job_queue::kCancelled;
        s.history.push_back({job.args.front(), job_queue::kCancelled, job.looks});
        ++s.completed;
        if (job.run)
        {
            job.run->code = job_queue::kCancelled;
            job.run->state = State::JobRun::Finished;
        }
    });
    if (s.queue.empty() || rsr::ui::hibernate::rebuild_active())
        return; /* host: no new jobs while ReBuild is active; ReBuild's own process keeps its project records */
    s.current = std::move(s.queue.front());
    auto &item = s.current;
    auto args = std::move(item.args);
    const auto page = item.page;
    const bool looks = item.looks;
    auto projectFile = std::move(item.projectFile);
    if (args.front() != "conversion-batch") // a batch reports the start of each row itself
        job_queue::mark(s, item, job_queue::Converting);
    auto run = item.run;
    s.queue.erase(s.queue.begin());
    s.running = true;
    s.cancel = false;
    {
        std::scoped_lock lock(s.mutex);
        s.studioArtifactEvents.clear();
    }
    const auto now = [] {
        FILETIME time{};
        GetSystemTimePreciseAsFileTime(&time);
        return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    if (run)
    {
        run->began = now();
        run->state = State::JobRun::Running;
    }
    auto python = s.python;
    s.worker = rsr::map::Worker([&s, args = std::move(args), python, page, looks,
                            projectFile = std::move(projectFile), run, now, saved = std::move(item.settings),
                            game = std::move(item.game)] {
        const target_games::Pin pin(game);
        int code = 2;
        std::string report;
        try
        {
            if (saved.valid())
                saved.get(); // the command reads the settings file
            code = process(args, python, &report, &s, projectFile);
        }
        catch (const std::exception &e)
        {
            std::scoped_lock lock(s.mutex);
            if (!report.empty() && report.back() != '\n')
                report += '\n';
            report += e.what();
            s.log += std::string(e.what()) + '\n';
        }
        if (code == 0 && args.front() == "project")
        {
            auto at = std::find(args.begin(), args.end(), "--request");
            if (at != args.end() && ++at != args.end())
            {
                auto request = fs::absolute(path_utf8(*at)).lexically_normal();
                std::error_code ec;
                if (request.parent_path() == fs::absolute(rsr::workspace_root() / "projects").lexically_normal() &&
                    path_text(request.filename()).starts_with("graph-record-") && !fs::is_symlink(request, ec))
                    fs::remove(request, ec);
            }
        }
        std::scoped_lock lock(s.mutex);
        s.lastReport = std::move(report);
        s.reports[page] = s.lastReport;
        s.reportCodes[page] = code;
        s.result = code;
        s.history.push_back({args.front(), code, looks});
        s.log += "\nExit code: " + std::to_string(code) + "\n";
        ++s.completed;
        if (run)
        {
            run->code = code;
            run->ended = now();
            run->report = s.lastReport;
            run->artifacts = std::move(s.studioArtifactEvents);
            s.studioArtifactEvents.clear();
            run->state = State::JobRun::Finished;
        }
        s.running = false;
    });
}
bool jobs_active(const State &s, int page)
{
    return job_queue::active(s, job_page(page));
}
void cancel_jobs(State &s, int page)
{
    job_queue::cancel(s, job_page(page), [&] {
        if (auto h = s.job.load())
            TerminateJobObject(h, ui::job_log::kCancelled);
    });
}
void cancel_current_job(State &s)
{
    cancel_jobs(s, job_queue::current_page(s, s.page));
}
std::string key(State &s, const V &f)
{
    auto &g = s.catalog["tools"][s.tool];
    auto &a = g["actions"][s.action];
    return str(g, "id") + "/" + str(a, "id") + "/" + str(f, "key");
}
std::string &value(State &s, const V &f)
{
    auto k = key(s, f);
    auto [it, created] = s.values.try_emplace(k);
    if (created && f.HasMember("default"))
    {
        auto &d = f["default"];
        if (d.IsString())
            it->second = d.GetString();
        else if (d.IsBool())
            it->second = d.GetBool() ? "true" : "false";
        else if (d.IsNumber())
            it->second = json(d);
    }
    return it->second;
}
std::vector<std::string> arguments(State &s)
{
    auto &g = s.catalog["tools"][s.tool];
    auto &a = g["actions"][s.action];
    std::vector<std::string> out = {str(g, "id")};
    for (auto &c : a["command"].GetArray())
        out.emplace_back(c.GetString());
    for (auto &f : a["fields"].GetArray())
    {
        auto v = value(s, f);
        bool boolean = str(f, "kind") == "boolean";
        if (boolean)
        {
            if (v.empty())
                continue;
            if (v != "true")
            {
                bool negative = false;
                for (auto &opt : f["options"].GetArray())
                    if (std::string(opt.GetString()).starts_with("--no-"))
                    {
                        out.emplace_back(opt.GetString());
                        negative = true;
                        break;
                    }
                continue;
            }
        }
        else if (v.empty())
            continue;
        if (!flag(f, "positional"))
        {
            auto &opts = f["options"];
            if (opts.Empty())
                continue;
            const char *option = opts[0].GetString();
            for (auto &candidate : opts.GetArray())
                if (std::string(candidate.GetString()).starts_with("--") &&
                    !std::string(candidate.GetString()).starts_with("--no-"))
                {
                    option = candidate.GetString();
                    break;
                }
            out.emplace_back(option);
        }
        if (!boolean)
        {
            if (flag(f, "multiple"))
            {
                auto list = split(v);
                bool repeat = flag(f, "repeat");
                for (size_t i = 0; i < list.size(); ++i)
                {
                    if (i && repeat && i % (f.HasMember("group_size") ? std::max(1, f["group_size"].GetInt()) : 1) == 0)
                        out.push_back(f["options"][0].GetString());
                    out.push_back(list[i]);
                }
            }
            else
                out.push_back(v);
        }
    }
    if (str(g, "id") == "porting" && (str(a, "id") == "inspect" || str(a, "id") == "plan") &&
        std::find(out.begin(), out.end(), "--json") == out.end())
        out.push_back("--json");
    auto extra = split(s.extra);
    out.insert(out.end(), extra.begin(), extra.end());
    return out;
}
ImVec4 tool_accent(int page)
{
    if (page == EfctEditorPage)
        return {1, .47f, .26f, 1};
    static const ImVec4 colors[] = {{.22f, .82f, .76f, 1}, {.70f, .53f, 1, 1},    {.39f, .66f, 1, 1},
                                    {1, .56f, .38f, 1},    {1, .78f, .32f, 1},    {.39f, .85f, .57f, 1},
                                    {.94f, .49f, .68f, 1}, {1, .64f, .29f, 1},    {.64f, .61f, 1, 1},
                                    {.68f, .74f, .82f, 1}, {.32f, .85f, .94f, 1}, {.52f, .71f, 1, 1}};
    return colors[std::clamp(page, 0, 11)];
}
void select_action(State &s, unsigned nextIndex)
{
    auto &group = s.catalog["tools"][s.tool];
    auto &actions = group["actions"];
    // A caller that just changed the tool still has the action number of the tool before it.
    const bool known = s.action >= 0 && unsigned(s.action) < actions.Size();
    auto previous = known ? str(group, "id") + "/" + str(actions[s.action], "id") + "/" : std::string();
    auto next = str(group, "id") + "/" + str(actions[nextIndex], "id") + "/";
    for (auto &f : actions[nextIndex]["fields"].GetArray())
    {
        auto k = str(f, "key");
        // The files go with you to the next task; the name of what the last one made does not.
        if (k == "name")
            continue;
        if (known && s.values.contains(previous + k) && !s.values.contains(next + k))
            s.values[next + k] = s.values[previous + k];
    }
    s.action = int(nextIndex);
}
std::string action_name(const V &action)
{
    auto label = str(action, "label");
    if (str(action, "id") == "plan")
        return "Prepare conversion";
    auto slash = label.find(" / ");
    return slash == std::string::npos ? label : label.substr(slash + 3);
}
std::string action_group(const V &action)
{
    auto label = str(action, "label");
    auto slash = label.find(" / ");
    return slash == std::string::npos ? "Actions" : label.substr(0, slash);
}
bool primary_field(const V &f)
{
    auto k = str(f, "key");
    return flag(f, "required") || flag(f, "positional") || k == "request" || k == "output" || k == "out" ||
           k == "project" || k == "target" || k == "rpak" || k == "manifest" || k == "inputs";
}
std::string choice_name(const V &field, const std::string &value)
{
    if (field.HasMember("choice_labels") && field["choice_labels"].IsObject() &&
        field["choice_labels"].HasMember(value.c_str()))
        return str(field["choice_labels"], value.c_str());
    if (auto label = profile_choice_label(value); !label.empty())
        return label;
    return value;
}
std::string field_default(const V &f)
{
    if (!f.HasMember("default"))
        return {};
    auto &d = f["default"];
    if (d.IsString())
        return d.GetString();
    if (d.IsBool())
        return d.GetBool() ? "true" : "false";
    if (d.IsNumber())
        return json(d);
    return {};
}
// What an empty field uses: the default its tool declares, or what the tool works out by itself.
std::string automatic_name(const V &f)
{
    auto value = field_default(f);
    if (value.empty())
        value = str(f, "defaultTarget");
    if (value.empty())
        return flag(f, "required") ? "Choose one" : "The tool decides";
    if (str(f, "kind") == "boolean")
        value = value == "true" ? "On" : "Off";
    else
        value = choice_name(f, value);
    return "Standard: " + value;
}
std::string empty_hint(const V &f)
{
    const auto value = field_default(f);
    return !value.empty() ? "Empty: " + value + " is used" : flag(f, "required") ? "Required" : "Optional";
}
void fixed_version_selector(const char *label, const char *version, const char *help)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo(label, version))
    {
        ImGui::Selectable(version, true);
        ImGui::EndCombo();
    }
    tip(help);
}
/* The dialogs that fit a field, from the kind that its task declares (path_kind in universal_worker.py):
   true asks for a folder, false for a file. A plain value has none. */
std::span<const bool> field_dialogs(const V &f)
{
    static constexpr bool both[] = {false, true};
    const std::string kind = str(f, "kind");
    if (kind == "file" || kind == "save")
        return std::span(both).first(1);
    if (kind == "folder")
        return std::span(both).last(1);
    return kind == "path" ? std::span<const bool>(both) : std::span<const bool>{};
}
/* Asks for the path of a field; a field that takes several gets it added, in quotes. */
void browse_field(const V &f, std::string &v, bool folder)
{
    std::wstring names, patterns, extension;
    if (!folder && f.HasMember("extensions"))
        for (auto &e : f["extensions"].GetArray())
        {
            const std::wstring name = fs::path(e.GetString()).wstring();
            if (extension.empty())
                extension = name;
            names += (names.empty() ? L"" : L", ") + name;
            patterns += (patterns.empty() ? L"*." : L";*.") + name;
        }
    std::wstring types;
    if (!names.empty())
        for (const std::wstring &part : {names + L" files", patterns, std::wstring(L"Every file"), std::wstring(L"*.*")})
            types.append(part).push_back(L'\0');
    const auto chosen = rsr::dialogs::choose_one({.title = folder ? L"Select folder" : nullptr,
                                                  .types = types.empty() ? nullptr : types.c_str(),
                                                  .extension = extension.empty() ? nullptr : extension.c_str(),
                                                  .folder = folder,
                                                  .save = str(f, "kind") == "save"});
    if (chosen.empty())
        return;
    const auto p = path_text(chosen, false);
    if (!flag(f, "multiple"))
        v = p;
    else
        (v += v.empty() ? "" : " ") += '"' + p + '"';
}
void command_field(State &s, const V &f)
{
    auto fieldKey = str(f, "key");
    ImGui::PushID(str(f, "key").c_str());
    auto &v = value(s, f);
    auto label = str(f, "label");
    if (fieldKey == "out" || fieldKey == "output")
        label = "Output location";
    if (fieldKey == "input_file")
        label = "Source file";
    if (fieldKey == "target")
        label = "Target format";
    label += (flag(f, "required") ? " *" : "");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    tip(str(f, "help").c_str());
    auto kind = str(f, "kind");
    const auto automatic = automatic_name(f);
    const auto dialogs = field_dialogs(f);
    ImGui::SetNextItemWidth(dialogs.empty() ? -1.f : -50.f * float(dialogs.size()));
    if (kind == "boolean")
    {
        bool optional = false;
        for (auto &o : f["options"].GetArray())
            optional |= std::string(o.GetString()).starts_with("--no-");
        if (optional)
        {
            const char *label = v.empty() ? automatic.c_str() : v == "true" ? "On" : "Off";
            if (ImGui::BeginCombo("##boolean", label))
            {
                if (ImGui::Selectable(automatic.c_str()))
                    v.clear();
                if (ImGui::Selectable("On"))
                    v = "true";
                if (ImGui::Selectable("Off"))
                    v = "false";
                ImGui::EndCombo();
            }
        }
        else
        {
            bool b = v == "true";
            if (ImGui::Checkbox("Enabled", &b))
                v = b ? "true" : "false";
        }
    }
    else if (kind == "choice")
    {
        if (ImGui::BeginCombo("##value", (v.empty() ? automatic : choice_name(f, v)).c_str()))
        {
            if (ImGui::Selectable(automatic.c_str()))
                v.clear();
            for (auto &c : f["choices"].GetArray())
                if (ImGui::Selectable(choice_name(f, c.GetString()).c_str(), v == c.GetString()))
                    v = c.GetString();
            ImGui::EndCombo();
        }
    }
    else
    {
        ImGui::InputTextWithHint("##value", empty_hint(f).c_str(), &v);
        tip(str(f, "help").c_str());
        for (const bool folder : dialogs)
        {
            ImGui::SameLine();
            if (rsr::browse_icon(folder))
                browse_field(f, v, folder);
        }
    }
    ImGui::PopID();
}
bool properties(V &v, J::AllocatorType &a, const char *name, int depth)
{
    bool changed = false;
    ImGui::PushID(name);
    if (v.IsObject())
    {
        if (ImGui::TreeNodeEx(name, depth < 2 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
        {
            for (auto it = v.MemberBegin(); it != v.MemberEnd(); ++it)
                changed |= properties(it->value, a, it->name.GetString(), depth + 1);
            ImGui::TreePop();
        }
    }
    else if (v.IsArray())
    {
        if (ImGui::TreeNodeEx(name, ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (unsigned i = 0; i < v.Size(); ++i)
                changed |= properties(v[i], a, std::to_string(i).c_str(), depth + 1);
            ImGui::TreePop();
        }
    }
    else if (v.IsString())
    {
        std::string s = v.GetString();
        if (ImGui::InputText(name, &s))
        {
            v.SetString(s.c_str(), a);
            changed = true;
        }
    }
    else if (v.IsBool())
    {
        bool b = v.GetBool();
        if (ImGui::Checkbox(name, &b))
        {
            v.SetBool(b);
            changed = true;
        }
    }
    else if (v.IsNumber())
    {
        std::string text = json(v);
        if (ImGui::InputText(name, &text, ImGuiInputTextFlags_EnterReturnsTrue))
        {
            J number;
            number.Parse(text.c_str());
            if (!number.HasParseError() && number.IsNumber())
            {
                v.CopyFrom(number, a);
                changed = true;
            }
        }
    }
    else
        ImGui::Text("%s: null", name);
    ImGui::PopID();
    return changed;
}
void project(State &s, bool save)
{
    auto p = pick(false, save);
    if (p.empty())
        return;
    if (save)
    {
        J d;
        d.SetObject();
        auto &a = d.GetAllocator();
        d.AddMember("schema", "resource-universal-project-v1", a);
        d.AddMember("tool", s.tool, a);
        d.AddMember("action", s.action, a);
        d.AddMember("extra", V(s.extra.c_str(), a), a);
        V values(rapidjson::kObjectType);
        for (auto &[k, v] : s.values)
            values.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
        d.AddMember("values", values, a);
        write(path_utf8(p), json(d));
    }
    else
    {
        J d;
        d.Parse(read(path_utf8(p)).c_str());
        if (d.HasParseError() || str(d, "schema") != "resource-universal-project-v1" || !d.HasMember("values") ||
            !d["values"].IsObject())
            throw Error("This file is not a RUT project.");
        const int tools = int(s.catalog["tools"].Size());
        if (tools && d.HasMember("tool") && d["tool"].IsInt())
            s.tool = std::clamp(d["tool"].GetInt(), 0, tools - 1);
        // The saved action indexes the selected tool's catalog actions; keep it inside that list.
        const auto &group = s.catalog["tools"];
        const int actions = s.tool < tools && group[s.tool].HasMember("actions") && group[s.tool]["actions"].IsArray()
                                ? int(group[s.tool]["actions"].Size())
                                : 0;
        if (actions && d.HasMember("action") && d["action"].IsInt())
            s.action = std::clamp(d["action"].GetInt(), 0, actions - 1);
        s.extra = str(d, "extra");
        for (auto it = d["values"].MemberBegin(); it != d["values"].MemberEnd(); ++it)
            if (it->value.IsString())
                s.values[it->name.GetString()] = it->value.GetString();
    }
    s.project = p;
}
bool report(State &s, J &d)
{
    std::string text;
    {
        std::scoped_lock lock(s.mutex);
        text = s.reports[s.page == 3 ? 8 : s.page];
    }
    for (size_t at = 0; (at = text.find('{', at)) != std::string::npos; ++at)
    {
        d.Parse(text.c_str() + at);
        if (!d.HasParseError() && d.IsObject())
            return true;
    }
    return false;
}
ImU32 hex(const std::string &color)
{
    if (color.size() != 7 || color[0] != '#')
        return IM_COL32_WHITE;
    auto n = strtoul(color.c_str() + 1, nullptr, 16);
    return IM_COL32((n >> 16) & 255, (n >> 8) & 255, n & 255, 255);
}
void results(State &s)
{
    J d;
    if (!report(s, d))
        return;
    if (ImGui::CollapsingHeader("Last result", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (d.HasMember("rows") && d["rows"].IsArray())
        {
            ImGui::Text(d["rows"].Size() == 1 ? "%u asset" : "%u assets", d["rows"].Size());
            if (ImGui::BeginTable("inventory", 6,
                                  ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Borders |
                                      ImGuiTableFlags_RowBg,
                                  {0, 180}))
            {
                for (auto title :
                     {"Asset", "Type", "From version", "To version", "Conversion", "Status"})
                    ImGui::TableSetupColumn(title);
                ImGui::TableHeadersRow();
                for (auto &row : d["rows"].GetArray())
                {
                    ImGui::TableNextRow();
                    int c = 0;
                    for (auto key : {"path", "type", "source_version", "target_version", "action", "status"})
                    {
                        ImGui::TableSetColumnIndex(c++);
                        auto text = str(row, key);
                        ImGui::TextUnformatted(text.c_str());
                        tip(str(row, "note").c_str());
                    }
                }
                ImGui::EndTable();
            }
        }
        else if (d.HasMember("preview_layers") && d["preview_layers"].IsArray())
        {
            auto width = d.HasMember("width") && d["width"].IsNumber() ? float(d["width"].GetDouble()) : 1920.f;
            auto height = d.HasMember("height") && d["height"].IsNumber() ? float(d["height"].GetDouble()) : 1080.f;
            if (width <= 0 || height <= 0)
                return;
            auto avail = ImGui::GetContentRegionAvail();
            float scale = std::min(avail.x / width, 260.f / height);
            auto size = ImVec2(width * scale, height * scale), origin = ImGui::GetCursorScreenPos();
            auto *draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(origin, {origin.x + size.x, origin.y + size.y}, hex(str(d, "background")));
            draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
            for (auto &layer : d["preview_layers"].GetArray())
            {
                if (!flag(layer, "visible") || !layer.HasMember("bounds") || !layer["bounds"].IsArray() ||
                    layer["bounds"].Size() != 4 ||
                    !std::all_of(layer["bounds"].Begin(), layer["bounds"].End(),
                                 [](const V &n) { return n.IsNumber(); }))
                    continue;
                auto &b = layer["bounds"];
                auto lo =
                         ImVec2(origin.x + float(b[0].GetDouble()) * scale, origin.y + float(b[1].GetDouble()) * scale),
                     hi =
                         ImVec2(origin.x + float(b[2].GetDouble()) * scale, origin.y + float(b[3].GetDouble()) * scale);
                auto color = hex(str(layer, "color"));
                auto kind = str(layer, "kind");
                if (kind == "rectangle")
                    draw->AddRectFilled(lo, hi, color);
                else if (kind == "ellipse")
                    draw->AddEllipseFilled({(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f},
                                           {(hi.x - lo.x) * .5f, (hi.y - lo.y) * .5f}, color);
                else
                {
                    auto text = str(layer, "rendered_text");
                    float font = layer.HasMember("font_size") && layer["font_size"].IsNumber()
                                     ? float(layer["font_size"].GetDouble()) * scale
                                     : 16.f;
                    auto measured = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0, text.c_str());
                    if (str(layer, "align") == "center")
                        lo.x += (hi.x - lo.x - measured.x) * .5f;
                    else if (str(layer, "align") == "right")
                        lo.x = hi.x - measured.x;
                    draw->AddText(ImGui::GetFont(), font, lo, color, text.c_str());
                }
            }
            draw->PopClipRect();
            ImGui::Dummy(size);
        }
        else
        {
            ImGui::BeginChild("result-json", {0, 160}, true, ImGuiWindowFlags_HorizontalScrollbar);
            auto text = json(d);
            s.preview.draw(text);
            ImGui::EndChild();
        }
    }
}
bool report_lane_page(int page)
{
    for (const auto &lane : kReportLanes)
        if (lane.page == page)
            return true;
    return false;
}
int catalog_tool_index(const State &s, std::string_view id)
{
    if (!s.catalog.IsObject() || !s.catalog.HasMember("tools") || !s.catalog["tools"].IsArray())
        return -1;
    const auto &groups = s.catalog["tools"];
    for (rapidjson::SizeType i = 0; i < groups.Size(); ++i)
        if (groups[i].IsObject() && groups[i].HasMember("id") && groups[i]["id"].IsString() &&
            id == std::string_view(groups[i]["id"].GetString(), groups[i]["id"].GetStringLength()))
            return int(i);
    return -1;
}
/* Catalog group id of a workspace page, or nullptr when the page hosts no catalog form. */
const char *page_catalog_tool(int page)
{
    for (const auto &route : kCatalogRoutes)
        if (route.page == page && route.pageTool)
            return route.tool;
    return nullptr;
}
int page_tool_index(const State &s, int page)
{
    const char *tool = page_catalog_tool(page);
    return tool ? catalog_tool_index(s, tool) : -1;
}
int catalog_action_count(const State &s, int tool)
{
    if (tool < 0 || !s.catalog.IsObject() || !s.catalog.HasMember("tools"))
        return 0;
    const auto &groups = s.catalog["tools"];
    if (tool >= int(groups.Size()) || !groups[tool].HasMember("actions") || !groups[tool]["actions"].IsArray())
        return 0;
    return int(groups[tool]["actions"].Size());
}
/* Points s.tool at the page's catalog group. A page without a group in this catalog keeps s.tool; lanes and
   designers check catalog_tool_index themselves before reading the group. */
void select_page_tool(State &s, int page, int action)
{
    const int tool = page_tool_index(s, page);
    if (tool < 0)
        return;
    const int actions = catalog_action_count(s, tool);
    s.tool = tool;
    s.action = actions ? std::clamp(action, 0, actions - 1) : 0;
}
/* Every page of a catalog tool opens with the action it showed last. */
void remember_page_action(State &s)
{
    if (const int tool = page_tool_index(s, s.page); tool >= 0 && s.tool == tool)
        s.pageAction[s.page] = s.action;
}
void open_report_lane(State &s, int page)
{
    if (!report_lane_page(page))
        return;
    remember_page_action(s);
    s.workspace = true;
    s.open = true;
    s.focus = true;
    if (s.page != page || s.tool != page_tool_index(s, page))
        select_page_tool(s, page, s.pageAction[page]);
    s.page = page;
    s.reportLane = page;
}
/* ---------------------------------------------------------------- app shell (ui3 S2)
   Ribbon or pinned module tabs, the all-modules grid with pins, module switching.
   The ribbon caches brand textures per device, size and theme. */
constexpr int ReSearchPage = -1;
constexpr int ProjectRecordPage = -12; // records of made files; no page shows these jobs
/* What becomes of files dropped on a module's page. */
enum class Drops
{
    None,   // the module takes no files; the shell says so
    Routed, // process_conversion_drops hands them on
    Own     // the module reads State::dropped itself
};
bool sequence_confirm_close(HWND owner);
/* What closing RUT does about a module's unsaved work: the question it asks, or the reason why there is nothing to ask.
   A module without this does not compile; tests/unsaved_work_tests.py checks the reasons against the modules. */
struct UnsavedWork
{
    bool (*ask)(HWND owner) = nullptr;
    const char *none = nullptr;
    consteval UnsavedWork(bool (*question)(HWND)) : ask(question)
    {
        if (!question)
            throw "a question is a function";
    }
    consteval UnsavedWork(const char *reason) : none(reason)
    {
        if (!reason || !*reason)
            throw "say why there is no unsaved work";
    }
};
struct ShellModule
{
    ui::Module module;
    int page;
    const char *label;
    const char *brand;
    UnsavedWork unsaved;
    Drops drops = Drops::None;
};
/* Same order as ui::Module, so kShellModules[int(m)].module==m. BuffersPage is ReShader's Parameters tab.
   ModelConverter and Buffers stay for saved ids and project maps; they are unlisted (ui::module_listed) and open the
   RePort Models lane and ReShader's Parameters tab. */
constexpr ShellModule kShellModules[] = {
    {ui::Module::ReSearch, ReSearchPage, "ReSearch", "research", igui::research_confirm_close},
    {ui::Module::ModBrowser, ModBrowserPage, "Mod browser", "modbrowser", mod_browser::confirm_close, Drops::Own},
    {ui::Module::RePort, PortingPage, "RePort", "report",
     "Lists of files to convert; each job writes its own output", Drops::Own},
    {ui::Module::RePackage, PackingPage, "RePackage", "repackage", PackingOriginal::confirm_close, Drops::Routed},
    {ui::Module::ReIgnite, EfctEditorPage, "ReIgnite", "reignite", EfctEditorWorkspace::confirm_close, Drops::Own},
    {ui::Module::Project, ProjectPage, "Project", "project", project_confirm_close, Drops::Own},
    {ui::Module::ReMDL, StudioPage, "ReMDL", "remdl", studio_confirm_close_qcs, Drops::Routed},
    {ui::Module::ModelConverter, ModelsPage, "Converter", "converter",
     "A list of files to convert; each job writes its own output", Drops::Routed},
    {ui::Module::ReShader, ShadersPage, "ReShader", "reshader", shader_design_confirm_close, Drops::Routed},
    {ui::Module::RePaint, RePaintPage, "RePaint", "repaint", camo::confirm_close, Drops::Own},
    {ui::Module::ReDesign, MaterialsPage, "ReDesign", "redesign", material_designer_confirm_close, Drops::Routed},
    {ui::Module::Buffers, BuffersPage, "Buffers", "buffers", shader_parameters_confirm_close, Drops::Routed},
    {ui::Module::Atlas, AtlasPage, "Atlas", "atlas", AtlasWorkspace::confirm_close, Drops::Routed},
    {ui::Module::ReBuild, MapEditorPage, "ReBuild", "rebuild", request_embedded_editor_close, Drops::Own},
    {ui::Module::ReInterface, RuiEditorPage, "ReInterface", "reinterface", rui_widget_confirm_close, Drops::Routed},
    {ui::Module::ReLocalize, ReLocalizePage, "ReLocalize", "relocalize", reloc_ui::confirm_close},
    {ui::Module::NativeRui, NativeRuiPage, "Native RUI", "nativerui", rui_native_confirm_close, Drops::Routed},
    {ui::Module::ReAudition, AudioPage, "ReAudition", "reaudition", reaudition_confirm_close, Drops::Own},
    {ui::Module::ReDirect, ReDirectPage, "ReDirect", "redirect", sequence_confirm_close},
    {ui::Module::ReWire, ReWirePage, "ReWire", "rewire", sqre_ui::confirm_close},
    {ui::Module::ReEngineer, NativeAnalysisPage, "ReEngineer", "reengineer",
     "Shows what a file holds and changes nothing"},
    {ui::Module::ReConnect, ReConnectPage, "ReConnect", "reconnect", interact::confirm_close},
    {ui::Module::ReArmory, ReArmoryPage, "ReArmory", "rearmory", rearmory::confirm_close},
    {ui::Module::ReDeploy, ReDeployPage, "ReDeploy", "redeploy",
     "Every change is written to the game folder at once", Drops::Own},
    {ui::Module::RePlug, RePlugPage, "RePlug", "replug", "Every change is written at once"},
    {ui::Module::Settings, SettingsPage, "Settings", "settings", "Every setting is saved when it changes"},
};
static_assert(std::size(kShellModules) == std::size_t(ui::kModuleCount), "shell table must cover every module");
/* Settings ends the ribbon and closes the last column in the grid. */
struct ShellGroup
{
    const char *title;
    int first, last;
};
constexpr ShellGroup kShellGroups[] = {
    {"BROWSE", int(ui::Module::ReSearch), int(ui::Module::ModBrowser)},
    {"ASSETS", int(ui::Module::RePort), int(ui::Module::Project)},
    {"MODELS", int(ui::Module::ReMDL), int(ui::Module::ModelConverter)},
    {"SHADERS AND MATERIALS", int(ui::Module::ReShader), int(ui::Module::Atlas)},
    {"EDITORS", int(ui::Module::ReBuild), int(ui::Module::ReWire)},
    {"ANALYSIS", int(ui::Module::ReEngineer), int(ui::Module::ReEngineer)},
    {"GAMEPLAY", int(ui::Module::ReConnect), int(ui::Module::Settings)}};
const char *shell_module_brand(ui::Module m)
{
    return kShellModules[std::clamp(int(m), 0, ui::kModuleCount - 1)].brand;
}
// Brand ids saved before the module renames (pins, legacy pin layout, job names) keep resolving.
constexpr std::pair<std::string_view, std::string_view> kRenamedBrands[] = {
    {/*kRenamed*/ "retriever", "research"}, {/*kRenamed*/ "reefct", "reignite"},
    {/*kRenamed*/ "rebuilder", "rebuild"},  {/*kRenamed*/ "reverberate", "reaudition"},
    {/*kRenamed*/ "sequence", "redirect"},  {/*kRenamed*/ "squirrel", "rewire"},
    {/*kRenamed*/ "interact", "reinterface"}, {/*kRenamed*/ "reconnect", "reinterface"},
    {"nativerui", "reinterface"},           {/*kRenamed*/ "replug", "redeploy"},
    {"repaint", "redesign"},                {"atlas", "redesign"}};
int shell_module_by_brand(std::string_view brand)
{
    for (const auto &[legacy, current] : kRenamedBrands)
        if (brand == legacy)
            brand = current;
    for (const auto &e : kShellModules)
        if (brand == e.brand)
            return int(e.module);
    return -1;
}
/* Pins were saved as one bit per module in ribbon order until 2026-12-19. kLegacyPinOrder is that last bit
   layout (a format definition, by brand name). Each marker below was written once its module joined the
   layout, so a file without the marker predates it and its bits above that module sit one lower. */
std::uint32_t shell_legacy_pins(const rapidjson::Value &shell)
{
    static constexpr std::string_view kLegacyPinOrder[] = {
        "retriever",   "report",    "repackage", "reefct",      "project",  "remdl",     "converter", "reshader",
        "repaint",     "redesign",  "buffers",   "atlas",       "rebuilder", "reinterface", "nativerui", "reverberate",
        "sequence",    "squirrel",  "reengineer", "systems",    "interact", "settings"};
    static constexpr std::pair<const char *, std::string_view> kInsertions[] = {
        {"repaintPins", "repaint"}, {"sequencePins", "sequence"}, {"squirrelPins", "squirrel"}};
    auto pins = shell["pins"].GetUint();
    for (const auto &[marker, brand] : kInsertions) // ascending layout position
    {
        if (shell.HasMember(marker))
            continue;
        const auto at = int(std::find(std::begin(kLegacyPinOrder), std::end(kLegacyPinOrder), brand) -
                            std::begin(kLegacyPinOrder));
        pins = (pins & ((1u << at) - 1u)) | ((pins >> at) << (at + 1));
    }
    std::uint32_t mapped = 0;
    for (std::size_t i = 0; i < std::size(kLegacyPinOrder); ++i)
        if ((pins >> i) & 1u)
            if (const int m = shell_module_by_brand(kLegacyPinOrder[i]); m >= 0)
                mapped |= 1u << m;
    return mapped;
}
int shell_module_page(int module)
{
    return module >= 0 && module < ui::kModuleCount ? kShellModules[module].page : ReSearchPage;
}
ui::Module page_module(int page)
{
    if (report_lane_page(page))
        return ui::Module::RePort;
    for (const auto &e : kShellModules)
        if (e.page == page)
            return e.module;
    return ui::Module::Settings;
}
/* False for the number of a page that RUT no longer has. */
bool page_exists(int page)
{
    return page == HomePage || page == SettingsPage || page_module(page) != ui::Module::Settings;
}
/* The Job log shows a job by the module and the operation that started it, as they are named in the window. */
void name_jobs(const V &catalog)
{
    std::map<std::string, std::string> tools, actions;
    for (auto &tool : catalog["tools"].GetArray())
    {
        const std::string id = str(tool, "id");
        tools[id] = str(tool, "label");
        if (tool.HasMember("actions") && tool["actions"].IsArray())
            for (auto &action : tool["actions"].GetArray())
                actions[id + " " + str(action, "id")] = action_name(action);
    }
    for (const auto &route : kCatalogRoutes)
        if (route.pageTool)
            tools[route.tool] = kShellModules[int(page_module(route.page))].label;
    for (const auto &entry : kShellModules)
        tools[entry.brand] = entry.label;
    for (const auto &[legacy, current] : kRenamedBrands)
        if (const int module = shell_module_by_brand(current); module >= 0)
            tools.try_emplace(std::string(legacy), kShellModules[module].label);
    ui::job_log::names(std::move(tools), std::move(actions));
}
Drops page_drops(int page)
{
    if (manifest_page(page))
        return Drops::Routed;
    return page == HomePage ? Drops::None : kShellModules[int(page_module(page))].drops;
}
/* Listed module whose workspace shows a page: a report lane shows in RePort, Game RUI and Prompts in ReInterface,
   the Parameters page in ReShader, the camo and sheet pages in ReDesign. */
ui::Module page_host(int page)
{
    return page == NativeRuiPage || page == ReConnectPage ? ui::Module::ReInterface
           : page == BuffersPage                          ? ui::Module::ReShader
           : page == RePaintPage || page == AtlasPage     ? ui::Module::ReDesign
                                                          : page_module(page);
}
/* ui::Module::Count stands for the Home launcher, which is not a module. */
ui::Module current_module(const State &s)
{
    return !s.workspace ? ui::Module::ReSearch : s.page == HomePage ? ui::Module::Count : page_host(s.page);
}
/* ui2 S2 router: BuffersPage is shown as ReShader's Parameters tab. ReShader's own tabs use these. */
bool shader_uber_tab(const State &s)
{
    return s.page == BuffersPage;
}
void shader_set_uber_tab(State &s, bool uber)
{
    const int page = uber ? BuffersPage : ShadersPage;
    if (s.page != page)
    {
        remember_page_action(s);
        s.page = page;
        s.action = 0;
        select_page_tool(s, page, s.pageAction[page]);
    }
}
/* Switches the workspace to a module (ribbon, tabs, grid, palette, module header dropdowns, ReBuild menu). */
void switch_module(State &s, ui::Module m)
{
    const auto &e = kShellModules[int(m)];
    if (e.page == ReSearchPage)
    {
        universal_preview();
        return;
    }
    /* RePort reopens its last lane; the unlisted Converter id opens the Models lane. */
    if (m == ui::Module::RePort || report_lane_page(e.page))
    {
        open_report_lane(s, m == ui::Module::RePort ? s.reportLane : e.page);
        return;
    }
    s.workspace = true;
    s.open = true;
    s.focus = true;
    if (page_catalog_tool(e.page) && (s.page != e.page || s.tool != page_tool_index(s, e.page)))
        select_page_tool(s, e.page, ui::tutorial::running() ? 0 : s.pageAction[e.page]);
    s.page = e.page;
}
/* Project maps, pipelines and handoffs open a catalog tool in the workspace that hosts it. */
void open_catalog_tool(State &s, std::string_view tool)
{
    for (const auto &route : kCatalogRoutes)
        if (tool == route.tool)
        {
            if (report_lane_page(route.page))
                open_report_lane(s, route.page);
            else
                switch_module(s, page_module(route.page));
            return;
        }
    if (ui::Module module; project_tool_module(tool, module))
    {
        switch_module(s, module);
        return;
    }
    // The other tools of the command line are done in the module their first placed task names (catalog_places.json).
    if (s.catalog.IsObject() && s.catalog.HasMember("auxiliaryTools"))
        for (const auto &group : s.catalog["auxiliaryTools"].GetArray())
            if (str(group, "id") == tool)
                for (const auto &action : group["actions"].GetArray())
                    for (const auto &e : kShellModules)
                        if (str(action, "module") == e.label)
                        {
                            switch_module(s, e.module);
                            return;
                        }
    s.error = "No workspace hosts the tool " + std::string(tool) + ".";
}
bool shell_pinned(const State &s, ui::Module m)
{
    return (s.shellPins >> int(m)) & 1u;
}
void shell_save(State &s)
{
    save_settings(s); // tick reports a failure
}
void shell_set_pin(State &s, ui::Module m, bool on)
{
    const auto bit = 1u << int(m);
    const auto next = on ? s.shellPins | bit : s.shellPins & ~bit;
    if (next != s.shellPins)
    {
        s.shellPins = next;
        shell_save(s);
    }
}
void shell_set_mode(State &s, int mode)
{
    if (s.shellMode != mode || s.shellCollapsed)
    {
        s.shellMode = mode;
        s.shellCollapsed = false;
        shell_save(s);
    }
}
bool contains_nocase(const char *text, const char *needle)
{
    if (!needle || !*needle)
        return true;
    if (!text)
        return false;
    for (const char *p = text; *p; ++p)
    {
        const char *a = p;
        const char *b = needle;
        while (*a && *b && std::tolower((unsigned char)*a) == std::tolower((unsigned char)*b))
        {
            ++a;
            ++b;
        }
        if (!*b)
            return true;
    }
    return false;
}
ImGuiID module_grid_id()
{
    static const ImGuiID id = ImHashStr("##rut-all-modules");
    return id;
}
ImVec2 shellGridPos{}, shellGridPivot{};
void open_module_grid(ImVec2 pos, ImVec2 pivot = {0, 0})
{
    shellGridPos = pos;
    shellGridPivot = pivot;
    ImGui::OpenPopupEx(module_grid_id(), ImGuiPopupFlags_None);
}
std::string shellMenuFor; /* brand of the module whose right-click menu a tutorial asked for */
void module_context_menu(State &s, ui::Module m)
{
    if (!shellMenuFor.empty() && shellMenuFor == shell_module_brand(m))
    {
        shellMenuFor.clear();
        ImGui::OpenPopup("##module-context");
    }
    if (!ImGui::BeginPopupContextItem("##module-context"))
        return;
    RSR_TUT_STATE("shell.module_menu.open", true);
    const bool pinned = shell_pinned(s, m);
    if (ImGui::MenuItem(pinned ? "Unpin from tabs" : "Pin to tabs"))
        shell_set_pin(s, m, !pinned);
    RSR_TUT_CONTROL("shell.module_menu.pin");
    if (ImGui::MenuItem(s.shellMode == 0 ? "Show modules as tabs" : "Show modules in the ribbon"))
        shell_set_mode(s, s.shellMode == 0 ? 1 : 0);
    RSR_TUT_CONTROL("shell.module_menu.mode");
    if (ImGui::MenuItem("All modules"))
        s.shellGridRequest = true;
    RSR_TUT_CONTROL("shell.module_menu.grid");
    if (!s.workspace && ImGui::MenuItem("Home"))
    {
        s.workspace = s.open = s.focus = true;
        s.page = HomePage;
    }
    ImGui::EndPopup();
}
/* Tutorial requests about the module switcher. Every one puts pins, ribbon or tabs, and the collapsed state back. */
void shell_tutorial(State &s)
{
    RSR_TUT_STATE("shell.tabs", s.shellMode == 1 && !s.shellCollapsed);
    RSR_TUT_STATE("shell.ribbon", s.shellMode == 0 && !s.shellCollapsed);
    RSR_TUT_STATE("shell.collapsed", s.shellCollapsed);
    const auto keep = [&s] {
        ui::tutorial::on_exit([&s, pins = s.shellPins, mode = s.shellMode, collapsed = s.shellCollapsed] {
            s.shellPins = pins;
            s.shellMode = mode;
            s.shellCollapsed = collapsed;
            shell_save(s);
        });
    };
    if (RSR_TUT_REQUEST("shell.layout.keep"))
        keep();
    if (const char *layout = RSR_TUT_REQUEST("shell.layout.set"))
    {
        keep();
        if (std::string_view(layout) == "hidden")
        {
            if (!s.shellCollapsed)
                universal_toggle_modules();
        }
        else
            shell_set_mode(s, std::string_view(layout) == "tabs" ? 1 : 0);
    }
    if (const char *brand = RSR_TUT_REQUEST("shell.module_menu.show"))
    {
        keep();
        shellMenuFor = brand;
    }
}
/* The all-modules grid: grouped, filterable, a one-line description each and a pin toggle. */
void module_grid_popup(State &s)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    static char filter[64]{};
    const float column = 290 * m.scale, sides = ImGui::GetStyle().WindowPadding.x * 2;
    // As many columns of that width as the window holds.
    const int columns =
        std::clamp(int((ImGui::GetMainViewport()->WorkSize.x - sides + m.gutter) / (column + m.gutter)), 1, 3);
    const float width = column * columns + m.gutter * (columns - 1) + sides;
    ImGui::SetNextWindowPos(shellGridPos, ImGuiCond_Appearing, shellGridPivot);
    ImGui::SetNextWindowSizeConstraints({width, 0}, {width, FLT_MAX});
    RSR_TUT_STATE("shell.modules.grid.open", ImGui::IsPopupOpen(module_grid_id(), ImGuiPopupFlags_AnyPopupLevel));
    if (RSR_TUT_DO("shell.modules.grid.show"))
        s.shellGridRequest = true;
    shell_tutorial(s);
    if (!ImGui::BeginPopupEx(module_grid_id(), ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                                                   ImGuiWindowFlags_AlwaysAutoResize))
        return;
    RSR_TUT_TARGET_WINDOW("shell.modules.grid");
    if (ImGui::IsWindowAppearing())
    {
        filter[0] = 0;
        ImGui::SetKeyboardFocusHere();
    }
    ui::search_field("##module-filter", filter, int(sizeof filter), "Filter modules");
    ImGui::Dummy({0, m.space_xs});
    int first = -1;
    const auto current = current_module(s);
    if (ImGui::BeginTable("##module-grid", columns, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings))
    {
        // Every row is as high as the longest description needs at this column width.
        const float is = 22 * m.scale, pin_w = m.icon_button, text_x = m.space_s * 2 + is;
        std::size_t lines = 1;
        float h = 0;
        for (const auto &group : kShellGroups)
        {
            ImGui::TableNextColumn();
            if (h == 0)
            {
                const float text_w = std::max(1.f, ImGui::GetContentRegionAvail().x - text_x - pin_w - m.space_xs);
                ImGui::PushFont(nullptr, m.type_small);
                for (int i = 0; i < ui::kModuleCount; ++i)
                    if (ui::module_listed(ui::Module(i)))
                        lines = std::max(lines, ui::wrap_lines(ui::module_info(ui::Module(i)).description, text_w).size());
                h = std::max(m.row_h + m.space_m,
                             m.space_xs * 2 + 1 + ImGui::GetTextLineHeight() * float(lines) + ui::met().type_body);
                ImGui::PopFont();
            }
            ui::section_title(group.title);
            for (int i = group.first; i <= group.last; ++i)
            {
                const auto mod = ui::Module(i);
                const auto &info = ui::module_info(mod);
                if (!ui::module_listed(mod))
                    continue;
                if (!contains_nocase(info.name, filter) && !contains_nocase(info.description, filter) &&
                    !contains_nocase(group.title, filter))
                    continue;
                if (first < 0)
                    first = i;
                ImGui::PushID(i);
                auto *d = ImGui::GetWindowDrawList();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                const bool open = ImGui::InvisibleButton("##open", {std::max(1.f, w - pin_w), h});
                RSR_TUT_CONTROL_N("shell.modules.open.", shell_module_brand(mod));
                const bool hovered = ImGui::IsItemHovered();
                module_context_menu(s, mod);
                if (mod == current || hovered)
                    d->AddRectFilled(p, {p.x + w, p.y + h}, mod == current ? t.accent_soft : t.hover, m.radius_m);
                ui::draw_module_icon(d, mod, {p.x + m.space_s + is * .5f, p.y + h * .5f}, is, info.color);
                const float tx = p.x + text_x;
                ImFont *font = ImGui::GetFont();
                d->AddText(font, ImGui::GetFontSize(), {tx, p.y + m.space_xs}, t.text, info.name);
                const float below = p.y + m.space_xs + ImGui::GetFontSize() + 1;
                ImGui::PushFont(nullptr, m.type_small);
                ui::text_fit_lines(d, {tx, below}, std::max(1.f, w - text_x - pin_w - m.space_xs), int(lines), t.dim,
                                   info.description);
                ImGui::PopFont();
                ImGui::SetCursorScreenPos({p.x + w - pin_w, p.y + (h - pin_w) * .5f});
                const bool pinned = shell_pinned(s, mod);
                if (mod != ui::Module::Settings &&
                    ui::icon_button("##pin", ui::Icon::Pin, pinned ? "Unpin from tabs" : "Pin to tabs", pinned))
                    shell_set_pin(s, mod, !pinned);
                if (mod != ui::Module::Settings)
                    RSR_TUT_CONTROL_N("shell.modules.pin.", shell_module_brand(mod));
                ImGui::SetCursorScreenPos({p.x, p.y + h + 2});
                ImGui::Dummy({w, 0});
                if (open)
                {
                    switch_module(s, mod);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
            ImGui::Dummy({0, m.space_s});
        }
        ImGui::EndTable();
    }
    if (first >= 0 && ImGui::IsKeyPressed(ImGuiKey_Enter))
    {
        switch_module(s, ui::Module(first));
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        ImGui::CloseCurrentPopup();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextUnformatted("Right-click a module for more");
    ImGui::PopStyleColor();
    static const char *const modes[] = {"Ribbon", "Tabs"};
    const float seg_w = 150 * m.scale;
    ui::same_line_right(seg_w);
    int mode = s.shellMode;
    if (ui::segmented("##switcher", &mode, modes, 2))
        shell_set_mode(s, mode);
    ImGui::EndPopup();
}
/* The sizes on disk decide what can be drawn: the smallest one covering the drawn size, else the largest. */
int brand_pixels(std::string_view name, float size, bool light)
{
    static std::map<std::pair<std::string, bool>, std::set<int>> sizes;
    static bool listed = false;
    if (!listed)
    {
        listed = true;
        std::error_code error;
        for (std::filesystem::directory_iterator it(root() / "app/res/brand_icons", error), end; !error && it != end;
             it.increment(error))
        {
            if (it->path().extension() != ".png")
                continue;
            std::string stem = it->path().stem().string();
            const bool isLight = stem.ends_with("_light");
            if (isLight)
                stem.resize(stem.size() - 6);
            const auto split = stem.rfind('_');
            if (split == std::string::npos)
                continue;
            int pixels = 0;
            const char *last = stem.data() + stem.size();
            const auto parsed = std::from_chars(stem.data() + split + 1, last, pixels);
            if (parsed.ec == std::errc{} && parsed.ptr == last && pixels > 0)
                sizes[{stem.substr(0, split), isLight}].insert(pixels);
        }
    }
    const auto found = sizes.find({std::string(name), light});
    if (found == sizes.end())
        return 0;
    const auto fit = found->second.lower_bound(int(std::ceil(size)));
    return fit == found->second.end() ? *found->second.rbegin() : *fit;
}
ID3D11ShaderResourceView *ribbon_brand(std::string_view name, float size, bool light)
{
    auto *device = ui::thumbnails_device();
    static ID3D11Device *owner = nullptr;
    static std::map<std::tuple<std::string_view, int, bool>, GpuTexture> textures;
    if (owner != device)
    {
        textures.clear();
        owner = device;
    }
    if (!device)
        return nullptr;
    const int pixels = brand_pixels(name, size, light);
    if (!pixels)
        return nullptr;
    auto [it, inserted] = textures.try_emplace(std::make_tuple(name, pixels, light));
    if (inserted)
    {
        try
        {
            ui::ThumbSource source;
            source.file = root() / "app/res/brand_icons" /
                          (std::string(name) + "_" + std::to_string(pixels) + (light ? "_light.png" : ".png"));
            const auto image = ui::decode_texture_mip(source, 0);
            it->second = upload_dds(device, atlas_dds(image.width, image.height, image.rgba, false));
        }
        catch (const std::exception &)
        { /* Keep the kit icon if this asset is unavailable. */
        }
    }
    return it->second.GetSRV();
}
// Same brand textures for every module glyph the UI kit draws.
ImTextureID shell_module_art(ui::Module module, float size)
{
    const bool light = ImGui::ColorConvertU32ToFloat4(ui::tok().bg).x > .5f;
    auto *view = ribbon_brand(kShellModules[int(module)].brand, size, light);
    return (ImTextureID)(intptr_t)view;
}
// ReSearch uses the same module router, pin menu and shortcuts as the wide ribbon.
float shell_ribbon(State &s)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    auto *viewport = ImGui::GetMainViewport();
    const float width = std::max(1.f, std::floor(viewport->Size.x));
    const float iconSize = std::round(52.f * m.scale);
    const bool light = ImGui::ColorConvertU32ToFloat4(t.bg).x > .5f;
    constexpr int capacity = 2 + ui::kModuleCount;
    static_assert(kShellModules[capacity - 3].module == ui::Module::Settings);
    /* Ribbon items: the two launcher buttons, then every listed module in table order. Group ranges are
       rebuilt over listed modules only; a group without listed modules is left out. */
    const char *labels[capacity] = {"Home", "Modules"};
    int entry[capacity] = {-1, -1};
    constexpr int groupCapacity = 1 + int(std::size(kShellGroups));
    ShellGroup groups[groupCapacity] = {{"START", 0, 1}};
    int count = 2, groupCount = 1;
    for (const auto &group : kShellGroups)
    {
        const int first = count;
        for (int i = group.first; i <= group.last; ++i)
            if (ui::module_listed(ui::Module(i)))
            {
                entry[count] = i;
                labels[count++] = kShellModules[i].label;
            }
        if (count > first)
            groups[groupCount++] = {group.title, first, count - 1};
    }
    const float dividerGap = std::round(12.f * m.scale);
    /* Labels always use the kit body size; when the window is narrow, groups wrap into more rows instead of
       shrinking text. */
    ImFont *font = ImGui::GetFont();
    const float fs = std::round(m.type_body);
    float prefix[capacity + 1] = {}, textWidth[capacity] = {};
    for (int i = 0; i < count; ++i)
    {
        textWidth[i] = std::ceil(font->CalcTextSizeA(fs, FLT_MAX, 0, labels[i]).x);
        prefix[i + 1] = prefix[i] + std::max(textWidth[i], std::min(iconSize, 2.f * fs));
    }
    const float inset = std::round(4.f * m.scale);
    /* A group spans at least its caption, so captions are never cut; the extra spreads over its entries. */
    {
        float slot[capacity] = {};
        for (int i = 0; i < count; ++i)
            slot[i] = prefix[i + 1] - prefix[i];
        ui::push_font_semibold();
        for (int g = 0; g < groupCount; ++g)
        {
            const int a = groups[g].first, b = groups[g].last + 1;
            const float need = std::ceil(ImGui::CalcTextSize(groups[g].title).x) + 2 * inset - (prefix[b] - prefix[a]);
            for (int i = a; need > 0 && i < b; ++i)
                slot[i] += need / float(b - a);
        }
        ui::pop_font();
        for (int i = 0; i < count; ++i)
            prefix[i + 1] = prefix[i] + slot[i];
    }
    const float gap = std::round(8.f * m.scale);
    auto rowWidth = [&](int first, int end) {
        const int a = groups[first].first, b = groups[end - 1].last + 1;
        return prefix[b] - prefix[a] + gap * (b - a) + dividerGap * (end - first - 1);
    };
    int rowFirst[groupCapacity + 1] = {}, rows = 1, rowOf[groupCapacity] = {};
    if (rowWidth(0, groupCount) > width)
    {
        int split = 1;
        float best = FLT_MAX;
        for (int g = 1; g < groupCount; ++g)
        {
            const float longest = std::max(rowWidth(0, g), rowWidth(g, groupCount));
            if (longest < best)
            {
                best = longest;
                split = g;
            }
        }
        if (best <= width)
        {
            rows = 2;
            rowFirst[1] = split;
        }
        else
        {
            rows = 0;
            for (int g = 0; g < groupCount;)
            {
                rowFirst[rows++] = g;
                int e = g + 1;
                while (e < groupCount && rowWidth(g, e + 1) <= width)
                    ++e;
                g = e;
            }
        }
    }
    rowFirst[rows] = groupCount;
    for (int r = 0; r < rows; ++r)
        for (int g = rowFirst[r]; g < rowFirst[r + 1]; ++g)
            rowOf[g] = r;

    const float labelY = inset + iconSize + std::round(2.f * m.scale);
    const float h = labelY + fs + 2 * inset;
    const float captionH = std::ceil(m.type_body), rowH = captionH + h;
    float bottom = viewport->Pos.y;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    constexpr auto flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                           ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::BeginViewportSideBar("##module-ribbon", viewport, ImGuiDir_Up, rows * rowH, flags))
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetWindowPos();
        bottom = origin.y + ImGui::GetWindowSize().y;
        const auto current = current_module(s);
        for (int g = 0; g < groupCount; ++g)
        {
            const auto &group = groups[g];
            const int row = rowOf[g], start = rowFirst[row], end = rowFirst[row + 1];
            const int first = groups[start].first, last = groups[end - 1].last + 1;
            const float available = width - dividerGap * (end - start - 1);
            const float padding = std::max(0.f, (available - (prefix[last] - prefix[first])) / (last - first));
            auto edge = [&](int j) {
                return origin.x + dividerGap * (g - start) +
                       std::round(prefix[j] - prefix[first] + padding * (j - first));
            };
            const float left = edge(group.first), limit = edge(group.last + 1) - inset;
            const float y = origin.y + row * rowH + captionH;
            if (g != start)
            {
                const float divider = left - std::floor(dividerGap * .5f);
                d->AddLine({divider, y + inset}, {divider, y + h - inset}, t.dim, 1.f);
            }
            ui::push_font_semibold();
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::RenderTextEllipsis(d, {left + inset, y - captionH}, {limit, y}, limit, group.title, nullptr,
                                      nullptr);
            ImGui::PopStyleColor();
            ui::pop_font();
            for (int i = group.first; i <= group.last; ++i)
            {
                const float x = edge(i), right = edge(i + 1);
                const bool module = i >= 2 && kShellModules[entry[i]].module != ui::Module::Settings;
                const auto mod = i >= 2 ? kShellModules[entry[i]].module : ui::Module::Settings;
                const bool active = i == 0   ? s.workspace && s.page == HomePage
                                    : i == 1 ? ImGui::IsPopupOpen(module_grid_id(), ImGuiPopupFlags_AnyPopupLevel)
                                             : current == mod;
                if (module)
                    ImGui::PushID(entry[i]);
                ImGui::SetCursorScreenPos({x, y});
                const bool pressed = ImGui::InvisibleButton(i == 0   ? "##home"
                                                            : i == 1 ? "##grid"
                                                            : module ? "##module"
                                                                     : "##settings",
                                                            {std::max(1.f, right - x), h});
                RSR_TUT_CONTROL_N("shell.ribbon.", i == 0 ? "home" : i == 1 ? "modules" : kShellModules[entry[i]].brand);
                const auto tint = i < 2 ? t.accent : ui::module_color(mod);
                if (active || ImGui::IsItemHovered())
                    d->AddRectFilled({x, y}, {right, y + h}, active ? ui::with_alpha(tint, .20f) : t.hover, m.radius_s);
                if (active)
                    d->AddRectFilled({x, y + h - std::round(3 * m.scale)}, {right, y + h}, tint);
                const auto &info = ui::module_info(mod);
                const auto icon = i == 0 ? ui::Icon::Home : i == 1 ? ui::Icon::Grid : info.icon;
                const float side = std::min(iconSize, std::max(1.f, right - x - 2.f));
                const ImVec2 p{std::floor((x + right - side) * .5f), y + inset + std::floor((iconSize - side) * .5f)};
                const char *brand = i == 0 ? "resource" : i == 1 ? "modules" : kShellModules[entry[i]].brand;
                if (auto *view = ribbon_brand(brand, side, light))
                    d->AddImage(ImTextureRef((ImTextureID)(intptr_t)view), p, {p.x + side, p.y + side});
                else
                    ui::draw_icon(d, icon, {p.x + side * .5f, p.y + side * .5f}, side, i < 2 ? t.accent : info.color);
                d->AddText(font, fs, {std::floor((x + right - textWidth[i]) * .5f), y + labelY}, t.text, labels[i]);
                tip(i == 0 ? "ReSource Home" : i == 1 ? "All modules" : info.description);
                if (pressed)
                {
                    if (i == 0)
                    {
                        s.workspace = true;
                        s.page = HomePage;
                        s.focus = true;
                    }
                    else if (i == 1)
                        open_module_grid({x, bottom});
                    else
                        switch_module(s, mod);
                }
                if (module)
                {
                    module_context_menu(s, mod);
                    ImGui::PopID();
                }
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    return bottom;
}
/* Tabs mode: pinned modules plus a temporary tab for an open unpinned module, then the grid button.
   Returns the bar bottom. */
float shell_tabs(State &s)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    auto *viewport = ImGui::GetMainViewport();
    float bottom = viewport->Pos.y;
    const float h = m.control_h + m.space_s;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_s, m.space_xs});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {2, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    constexpr auto flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                           ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::BeginViewportSideBar("##module-tabs", viewport, ImGuiDir_Up, h, flags))
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        bottom = wp.y + ws.y;
        d->AddLine({wp.x, bottom - 1}, {wp.x + ws.x, bottom - 1}, t.line);
        const auto current = current_module(s);
        const float th = m.control_h, is = 20 * m.scale;
        for (int i = 0; i < ui::kModuleCount; ++i)
        {
            const auto mod = ui::Module(i);
            if (!ui::module_listed(mod) || (!shell_pinned(s, mod) && mod != current))
                continue;
            const auto &info = ui::module_info(mod);
            ImGui::PushID(i);
            const ImVec2 ts = ImGui::CalcTextSize(info.name);
            const float tw = m.space_m * 2 + is + m.space_s + ts.x;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool tabPressed = ImGui::InvisibleButton("##tab", {tw, th});
            RSR_TUT_CONTROL_N("shell.ribbon.", shell_module_brand(mod));
            if (tabPressed)
                switch_module(s, mod);
            const bool hovered = ImGui::IsItemHovered(), active = mod == current;
            if (hovered && !active)
                d->AddRectFilled(p, {p.x + tw, p.y + th}, t.hover, m.radius_s);
            if (active)
                d->AddRectFilled({p.x + m.space_s, p.y + th - 2 * m.scale}, {p.x + tw - m.space_s, p.y + th},
                                 info.color);
            ui::draw_module_icon(d, mod, {p.x + m.space_m + is * .5f, p.y + th * .5f}, is, active ? info.color : t.dim,
                                 active || hovered ? 1.f : .65f);
            d->AddText({p.x + m.space_m + is + m.space_s, p.y + (th - ts.y) * .5f}, active || hovered ? t.text : t.dim,
                       info.name);
            if (hovered && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", info.description);
            module_context_menu(s, mod);
            ImGui::SameLine();
            ImGui::PopID();
        }
        ImGui::SameLine(0, m.space_s);
        const bool gridPressed = ui::icon_button("##grid", ui::Icon::Grid, "All modules",
                                                 ImGui::IsPopupOpen(module_grid_id(), ImGuiPopupFlags_AnyPopupLevel));
        RSR_TUT_CONTROL_N("shell.ribbon.", "modules");
        if (gridPressed)
            open_module_grid({ImGui::GetItemRectMin().x, bottom + m.space_xs});
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    return bottom;
}
/* Ctrl+1..9 jump to the first nine listed modules in ribbon order. */
void shell_shortcuts(State &s)
{
    if (ImGui::GetIO().WantTextInput)
        return;
    for (int i = 0, key = 0; i < ui::kModuleCount && key < 9; ++i)
    {
        if (!ui::module_listed(ui::Module(i)))
            continue;
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey(int(ImGuiKey_1) + key++), ImGuiInputFlags_RouteGlobal))
            switch_module(s, ui::Module(i));
    }
}
/* A quick action of Home: the module it opens, then the command the module registers once its page is drawn. */
struct HomeCommand
{
    ui::Module module{};
    std::string id; // palette entry; empty = nothing waits
} homeCommand;
void home_run(State &s, ui::Module module, const char *command)
{
    switch_module(s, module);
    homeCommand = {module, command};
}
void poll_home_command(State &s)
{
    if (!homeCommand.id.empty() &&
        (current_module(s) != homeCommand.module || rsr::ui::palette::run(homeCommand.id)))
        homeCommand.id.clear();
}
/* Home launcher (ui3 S2, mockup_shell_c): heading, one search field, quick actions, recent project, module cards. */
void home_page(State &s)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    static char query[96]{};
    const float width = std::max(1.f, std::min(ImGui::GetContentRegionAvail().x, 1100 * m.scale));
    const float left = std::max(0.f, (ImGui::GetContentRegionAvail().x - width) * .5f);
    ImGui::Dummy({0, m.space_xl});
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left);
    ImGui::BeginGroup();
    ui::push_font_display();
    ImGui::TextUnformatted("What do you want to do?");
    ui::pop_font();
    ImGui::Dummy({0, m.space_s});
    const bool typed = ui::search_field("##home-search", query, int(sizeof query), "Search modules", "F3", width);
    (void)typed;
    const bool enter = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
    ImGui::Dummy({0, m.space_l});
    ui::section_title("QUICK ACTIONS");
    struct Quick
    {
        const char *label;
        ui::Icon icon;
        ui::Module module;
        const char *command; // runs in the module once it is open; empty = the page itself is the start
    };
    static const Quick quick[] = {{"Open packages", ui::Icon::Folder, ui::Module::ReSearch, ""},
                                  {"New project", ui::Icon::Plus, ui::Module::Project, "project.new"},
                                  {"Open map", ui::Icon::ReBuild, ui::Module::ReBuild, ""},
                                  {"Port assets", ui::Icon::RePort, ui::Module::RePort, ""}};
    const float qw = (width - m.gutter * 3) / 4;
    const ImVec2 quickTop = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 4; ++i)
    {
        if (i)
            ImGui::SameLine(0, m.gutter);
        ImGui::PushID(i);
        if (ui::secondary_button(quick[i].label, quick[i].icon, {qw, m.button_h + m.space_s}))
        {
            home_run(s, quick[i].module, quick[i].command);
            if (quick[i].module == ui::Module::ReSearch)
                rsr::keys::trigger("research.open");
        }
        ImGui::PopID();
    }
    RSR_TUT_TARGET_RECT("home.quick", quickTop, ImVec2(quickTop.x + width, ImGui::GetItemRectMax().y));
    ImGui::Dummy({0, m.space_l});
    ui::section_title("RECENT");
    static std::string cachedProject, cachedName;
    static bool projectExists = false;
    static double looked = 0;
    if (cachedProject != s.projectFile || ImGui::GetTime() - looked > 1)
    {
        looked = ImGui::GetTime();
        cachedProject = s.projectFile;
        cachedName = path_text(path_utf8(s.projectFile).filename(), false);
        std::error_code missing;
        projectExists = !cachedProject.empty() && fs::is_regular_file(path_utf8(cachedProject), missing);
    }
    if (projectExists)
    {
        ui::ThumbRow row;
        row.icon = ui::Icon::Project;
        row.icon_color = ui::module_color(ui::Module::Project);
        row.title = cachedName.c_str();
        row.subtitle = cachedProject.c_str();
        row.status = "Project";
        row.status_tone = ui::Tone::Dim;
        const ImVec2 recentTop = ImGui::GetCursorScreenPos();
        if (ui::thumb_row("##recent-project", row, width))
            switch_module(s, ui::Module::Project);
        RSR_TUT_TARGET_RECT("home.recent", recentTop, ImVec2(recentTop.x + width, ImGui::GetItemRectMax().y));
    }
    else
        ImGui::TextDisabled("Nothing here yet. The project you work on appears here once it is saved.");
    RSR_TUT_STATE("home.recent.shown", projectExists);
    ImGui::Dummy({0, m.space_l});
    ui::section_title("MODULES");
    const int columns = std::max(1, int(width / (260 * m.scale)));
    const float cw = (width - m.gutter * (columns - 1)) / columns;
    // Every card is as high as the longest description needs at this width, so no text leaves its card.
    const float is = 28 * m.scale, text_left = m.space_l * 2 + is;
    const float text_width = std::max(1.f, cw - text_left - m.space_s);
    const float name_h = ImGui::GetFontSize() + 2;
    float ch = m.row_h + m.space_l;
    ui::push_font_small();
    const float line_h = ImGui::GetTextLineHeight();
    for (int i = 0; i < ui::kModuleCount; ++i)
        if (ui::module_listed(ui::Module(i)))
        {
            const auto lines = ui::wrap_lines(ui::module_info(ui::Module(i)).description, text_width);
            if (lines.size() > 1)
                ch = std::max(ch, m.space_s * 2 + name_h + line_h * float(lines.size()));
        }
    ui::pop_font();
    int shown = 0, first = -1;
    const ImVec2 cardsTop = ImGui::GetCursorScreenPos();
    for (int i = 0; i < ui::kModuleCount; ++i)
    {
        const auto mod = ui::Module(i);
        const auto &info = ui::module_info(mod);
        if (!ui::module_listed(mod))
            continue;
        if (!contains_nocase(info.name, query) && !contains_nocase(info.description, query) &&
            !contains_nocase(info.group, query))
            continue;
        if (first < 0)
            first = i;
        if (shown % columns)
            ImGui::SameLine(0, m.gutter);
        ++shown;
        ImGui::PushID(i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool open = ImGui::InvisibleButton("##card", {cw, ch});
        RSR_TUT_CONTROL_N("home.module.", shell_module_brand(mod));
        const bool hovered = ImGui::IsItemHovered();
        module_context_menu(s, mod);
        auto *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, {p.x + cw, p.y + ch}, hovered ? t.hover : t.raised, m.radius_m);
        d->AddRectFilled(p, {p.x + 3 * m.scale, p.y + ch}, info.color, m.radius_m, ImDrawFlags_RoundCornersLeft);
        ui::draw_module_icon(d, mod, {p.x + m.space_l + is * .5f, p.y + ch * .5f}, is, info.color);
        const float tx = p.x + text_left;
        ui::text_fit(d, {tx, p.y + m.space_s}, tx + text_width, t.text, info.name);
        ui::push_font_small();
        float ty = p.y + m.space_s + name_h;
        for (const auto &[from, to] : ui::wrap_lines(info.description, text_width))
        {
            d->AddText({tx, ty}, t.dim, from, to);
            ty += line_h;
        }
        ui::pop_font();
        if (open)
            switch_module(s, mod);
        ImGui::PopID();
    }
    if (shown)
        RSR_TUT_TARGET_RECT("home.modules", cardsTop, ImVec2(cardsTop.x + width, ImGui::GetItemRectMax().y));
    else
    {
        ImGui::TextDisabled("No module matches. Commands, settings and loaded assets have their own search.");
        if (ui::secondary_button("Search everything", ui::Icon::Search) || enter)
            rsr::ui::palette::open(query);
    }
    if (enter && first >= 0)
        switch_module(s, ui::Module(first));
    ImGui::Dummy({0, m.space_l});
    ui::section_title("TUTORIALS");
    const ImVec2 tutorialsTop = ImGui::GetCursorScreenPos();
    ui::tutorial::draw_home_list(width);
    RSR_TUT_TARGET_RECT("home.tutorials", tutorialsTop, ImVec2(tutorialsTop.x + width, ImGui::GetCursorScreenPos().y));
    ImGui::Dummy({0, m.space_xl});
    ImGui::EndGroup();
}
/* Palette registration (S1): shell commands once, catalog operations whenever the workflow changes. */
bool catalogShowLog = false;
int catalogTab = 0;
bool on_catalog_page()
{
    const auto &s = state();
    return s.workspace && s.page == ModelsPage;
}
void catalog_add_input(bool folder)
{
    auto &s = state();
    auto p = pick(folder);
    if (!p.empty())
        s.dropped[s.page].push_back(p);
}
void register_shell_commands()
{
    namespace pal = rsr::ui::palette;
    auto add = [](const char *id, const char *label, const char *group, ui::Icon icon, std::function<void()> run,
                  const char *context = "", const char *keywords = "", std::function<bool()> enabled = {}) {
        pal::Entry e;
        e.id = id;
        e.label = label;
        e.group = group;
        e.icon = icon;
        e.enabled = std::move(enabled);
        e.run = std::move(run);
        e.context = context;
        e.keywords = keywords;
        pal::add(std::move(e));
    };
    /* Merge 2026-12-19: every RePort lane opens straight from the palette. */
    for (const auto &lane : kReportLanes)
    {
        pal::Entry e;
        e.id = std::string("report.lane.") + lane.tool;
        e.label = std::string("RePort ") + lane.label;
        e.group = ui::module_info(ui::Module::RePort).name;
        e.icon = ui::Icon::RePort;
        e.keywords = std::string("open lane convert port ") + lane.tool;
        const int page = lane.page;
        e.run = [page] { open_report_lane(state(), page); };
        pal::add(std::move(e));
    }
    add(
        "shell.home", "Home", "Shell", ui::Icon::Home,
        [] {
            auto &s = state();
            s.workspace = true;
            s.page = HomePage;
            s.focus = true;
        },
        "", "start launcher recent");
    add(
        "shell.log", "Job log", "Shell", ui::Icon::Log, [] { state().jobLogOpen = !state().jobLogOpen; }, "",
        "verbose log jobs running stuck failed progress status");
    add(
        "shell.grid", "All modules", "Shell", ui::Icon::Grid, [] { state().shellGridRequest = true; }, "",
        "grid pin modules switcher");
    {
        pal::Entry e;
        e.id = "shell.mode";
        e.label = "Module switcher";
        e.group = "Shell";
        e.kind = pal::Kind::Setting;
        e.icon = ui::Icon::Layers;
        e.keywords = "ribbon rail tabs activity bar";
        e.keep_open = true;
        e.run = [] {
            auto &s = state();
            shell_set_mode(s, s.shellMode == 0 ? 1 : 0);
        };
        e.value = [](char *text, int size) {
            std::snprintf(text, size_t(size), "%s", state().shellMode == 1 ? "Tabs" : "Ribbon");
        };
        pal::add(std::move(e));
    }
    {
        pal::Entry e;
        e.id = "shell.pin";
        e.label = "Pin current module to tabs";
        e.group = "Shell";
        e.kind = pal::Kind::Setting;
        e.icon = ui::Icon::Pin;
        e.keywords = "unpin tabs";
        e.keep_open = true;
        e.run = [] {
            auto &s = state();
            const auto m = current_module(s);
            if (m != ui::Module::Count)
                shell_set_pin(s, m, !shell_pinned(s, m));
        };
        e.enabled = [] {
            return current_module(state()) != ui::Module::Count;
        };
        e.value = [](char *text, int size) {
            const auto &s = state();
            const auto m = current_module(s);
            std::snprintf(text, size_t(size), "%s",
                          m == ui::Module::Count ? ""
                          : shell_pinned(s, m)   ? "Pinned"
                                                 : "Not pinned");
        };
        pal::add(std::move(e));
    }
    add(
        "catalog.run", "Run the selected operation", "Catalog", ui::Icon::Play,
        [] {
            auto &s = state();
            if (on_catalog_page())
                enqueue(s, arguments(s));
        },
        "catalog", "convert run queue");
    // Only for a page that reads what is added to it, like the files dropped on it.
    const auto takes_inputs = [] { return page_drops(state().page) != Drops::None; };
    add(
        "catalog.add_files", "Add input files", "Catalog", ui::Icon::File, [] { catalog_add_input(false); }, "catalog",
        "inputs models", takes_inputs);
    add(
        "catalog.add_folder", "Add input folder", "Catalog", ui::Icon::Folder, [] { catalog_add_input(true); },
        "catalog", "inputs models", takes_inputs);
    add(
        "catalog.command_line", "Show command line", "Catalog", ui::Icon::Code,
        [] { catalogTab = 2; },
        "catalog", "arguments");
    add(
        "catalog.options", "More options", "Catalog", ui::Icon::Layers,
        [] { catalogTab = 1; },
        "catalog", "advanced");
    add(
        "catalog.log", "Job output and results", "Catalog", ui::Icon::Log,
        [] { catalogShowLog = !catalogShowLog; },
        "catalog", "log");
    add(
        "catalog.cancel", "Cancel job", "Catalog", ui::Icon::Stop,
        [] {
            auto &s = state();
            cancel_current_job(s);
        },
        "catalog", "stop");
}
/* Operations of the current catalog group, listed in the "catalog" context. */
void register_catalog_operations(State &s)
{
    static int lastTool = -2;
    if (lastTool == s.tool)
        return;
    lastTool = s.tool;
    namespace pal = rsr::ui::palette;
    pal::remove_prefix("catalog.op.");
    auto &actions = s.catalog["tools"][s.tool]["actions"];
    if (actions.Size() < 2)
        return;
    for (unsigned i = 0; i < actions.Size(); ++i)
    {
        pal::Entry e;
        e.id = "catalog.op." + std::to_string(i);
        e.label = "Operation " + action_name(actions[i]);
        e.group = str(s.catalog["tools"][s.tool], "label");
        e.icon = ui::Icon::Sliders;
        e.context = "catalog";
        const int tool = s.tool;
        e.run = [i, tool] {
            auto &st = state();
            if (st.tool == tool)
                select_action(st, i);
        };
        pal::add(std::move(e));
    }
}
/* Job state as widgets (ui2 S2): replaces the old text line joined with separators. */
void job_status_row(State &s)
{
    const auto &m = ui::met();
    char text[48];
    ui::status_dot(s.running ? ui::Tone::Accent : ui::Tone::Ok);
    ImGui::SameLine(0, m.space_s);
    ImGui::TextUnformatted(s.running ? "Working" : "Ready");
    ImGui::SameLine(0, m.space_l);
    std::snprintf(text, sizeof text, "%zu queued##queued", s.queue.size());
    ui::chip(text, ui::Tone::Dim);
    ImGui::SameLine(0, m.space_s);
    std::snprintf(text, sizeof text, "%zu finished##finished", s.completed.load());
    ui::chip(text, ui::Tone::Dim);
    if (s.result.load())
    {
        ImGui::SameLine(0, m.space_s);
        ui::chip("Last job failed", ui::Tone::Err, true, "The Job log says what failed and why.");
    }
    ImGui::SameLine(0, m.space_l);
    if (ui::icon_button("##cancel-job", ui::Icon::Stop, "Cancel job", false, ui::Tone::Neutral))
    {
        cancel_current_job(s);
    }
    ImGui::SameLine();
    if (ui::icon_button("##clear-log", ui::Icon::Trash, "Clear log"))
    {
        std::scoped_lock lock(s.mutex);
        s.log.clear();
    }
    ImGui::SameLine();
    if (ui::icon_button("##save-log", ui::Icon::Download, "Save log"))
    {
        auto p = pick(false, true);
        if (!p.empty())
        {
            std::scoped_lock lock(s.mutex);
            write(path_utf8(p), s.log);
        }
    }
}
/* ---------------------------------------------------------------- catalog forms (ui3 M8, converter "D")
   Header with operation and the primary action, centre stage (versions, selected input, what will change, job
   output), right properties column with Essentials, Options and Command line tabs. */
const char *field_text(const V &f, const char *key)
{
    return f.IsObject() && f.HasMember(key) && f[key].IsString() ? f[key].GetString() : "";
}
bool field_is(const V &f, const char *key, const char *value)
{
    return !std::strcmp(field_text(f, key), value);
}
bool field_tristate(const V &f)
{
    if (!f.HasMember("options") || !f["options"].IsArray())
        return false;
    for (auto &o : f["options"].GetArray())
        if (o.IsString() && !std::strncmp(o.GetString(), "--no-", 5))
            return true;
    return false;
}
const char *field_label(const V &f)
{
    const char *k = field_text(f, "key");
    if (!std::strcmp(k, "out") || !std::strcmp(k, "output"))
        return "Output location";
    if (!std::strcmp(k, "input_file"))
        return "Source file";
    if (!std::strcmp(k, "target"))
        return "Target format";
    const char *l = field_text(f, "label");
    return *l ? l : k;
}
const char *catalogHint = nullptr;
/* One property row: dim label column (own line when long), then a control that fills the row. */
void property_field(State &s, const V &f)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const char *fieldKey = field_text(f, "key");
    ImGui::PushID(fieldKey);
    auto &v = value(s, f);
    const char *label = field_label(f);
    const char *help = field_text(f, "help");
    const bool required = flag(f, "required");
    const ImVec2 row = ImGui::GetCursorScreenPos();
    const float x = ImGui::GetCursorPosX();
    /* Narrow columns put the label on its own line so paths and dropdowns keep a usable width. */
    const bool own_line = ImGui::CalcTextSize(label).x + (required ? 12 * m.scale : 0) > m.label_w - m.space_s ||
                          ImGui::GetContentRegionAvail().x - m.label_w < 240 * m.scale;
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    if (required)
    {
        ImGui::SameLine(0, 2);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tone_color(ui::Tone::Warn)), "*");
    }
    if (!own_line)
        ImGui::SameLine(x + m.label_w);
    const char *kind = field_text(f, "kind");
    if (!std::strcmp(kind, "boolean"))
    {
        if (field_tristate(f))
        {
            static const char *const tri[] = {"Automatic", "On", "Off"};
            int state = v.empty() ? 0 : v == "true" ? 1 : 2;
            if (ui::segmented("##tri", &state, tri, 3))
                v = state == 0 ? std::string{} : state == 1 ? "true" : "false";
            ui::item_tooltip(automatic_name(f).c_str());
        }
        else
        {
            static const char *const two[] = {"Off", "On"};
            int state = v == "true" ? 1 : 0;
            if (ui::segmented("##bool", &state, two, 2))
                v = state ? "true" : "false";
        }
    }
    else if (!std::strcmp(kind, "choice"))
    {
        ImGui::SetNextItemWidth(-FLT_MIN);
        const auto automatic = automatic_name(f);
        if (ImGui::BeginCombo("##value", (v.empty() ? automatic : choice_name(f, v)).c_str()))
        {
            if (ImGui::Selectable(automatic.c_str(), v.empty()))
                v.clear();
            for (auto &c : f["choices"].GetArray())
                if (ImGui::Selectable(choice_name(f, c.GetString()).c_str(), v == c.GetString()))
                    v = c.GetString();
            ImGui::EndCombo();
        }
    }
    else
    {
        const auto dialogs = field_dialogs(f);
        const bool browsable = !dialogs.empty();
        const int buttons = browsable ? int(dialogs.size()) + (v.empty() ? 0 : 1) : 0;
        const float browse_w = buttons * (ui::met().icon_button + ImGui::GetStyle().ItemSpacing.x);
        ImGui::SetNextItemWidth(browsable ? -browse_w : -FLT_MIN);
        ImGui::InputTextWithHint("##value", empty_hint(f).c_str(), &v);
        if (browsable)
        {
            /* Kit icons (the emoji browse glyphs do not exist in the kit font): file, folder, and clear when set. */
            for (const bool folder : dialogs)
            {
                ImGui::SameLine();
                if (ui::icon_button(folder ? "##browse-folder" : "##browse-file",
                                    folder ? ui::Icon::Folder : ui::Icon::File,
                                    folder ? "Choose a folder"
                                    : !std::strcmp(kind, "save") ? "Choose where to save the file"
                                                                 : "Choose a file"))
                    browse_field(f, v, folder);
            }
            if (!v.empty())
            {
                ImGui::SameLine();
                if (ui::icon_button("##clear", ui::Icon::Close, "Clear"))
                    v.clear();
            }
        }
    }
    if (*help && ImGui::IsMouseHoveringRect(row, {row.x + ImGui::GetContentRegionMax().x, ImGui::GetItemRectMax().y}))
        catalogHint = help;
    ImGui::PopID();
    ImGui::Dummy({0, m.space_xs});
}
#include "modules/ReDesign/redesign_tabs.inl"
#include "foundation/universal_steam_libraries.inl"


} // local
bool universal_command(const std::vector<std::string> &args)
{
    if (args.empty())
        return false;
    for (auto name : {"--project",
                      "project",
                      "pipeline",
                      "maps",
                      "audio",
                      "native-analysis",
                      "retriever",
                      "research",
                      "reconnect",
                      "particles",
                      "native-audit",
                      "conversion-batch",
                      "catalog",
                      "porting",
                      "studio",
                      "models",
                      "shaders",
                      "materials",
                      "packing",
                      "rui",
                      "rui-project",
                      "material-buffer",
                      "shader-native",
                      "atlas",
                      "shader-design",
                      "menu-lighting",
                      "runtime-diagnostics",
                      "map-soak",
                      "map-collision",
                      "model-collision",
                      "source-bloom",
                      "source-customization",
                      "camos",
                      "redeploy",
                      "mods",
                      "tf2port",
                      "plugins",
                      "resync",
                      "prop-data",
                      "relocalize",
                      "rearmory",
                      "ai-data",
                      "dialogue",
                      "cleanup",
                      "sequence",
                      "interact",
                      "efct-edit",
                      "source-exposure"})
        if (args[0] == name)
            return true;
    return false;
}
int universal_run(const std::vector<std::string> &args)
{
    if (!args.empty() && args[0] == "atlas")
        return run_atlas_cli({args.begin() + 1, args.end()});
    /* Merge 2026-12-19: native designer back ends (SPEC section 2), no Python round trip. */
    if (!args.empty() && args[0] == "shader-design")
        return rsr::shader_design::run_shader_design_cli({args.begin() + 1, args.end()});
    auto &s = state();
    load(s);
    std::string output;
    int code = process(args, s.python, &output, nullptr);
    std::cout << output;
    return code;
}
int universal_run_capture(const std::vector<std::string> &args, std::string &output)
{
    auto &s = state();
    load(s);
    return process(args, s.python, &output, nullptr, {}, true);
}
std::string universal_python()
{
    auto &s = state();
    load(s);
    return s.python;
}
void universal_open()
{
    state().workspace = true;
    state().open = true;
    state().focus = true;
}
void universal_open_map_editor()
{
    auto &s = state();
    load(s);
    configure_map_compute_backend();
    map_editor_process = true;
    s.page = MapEditorPage;
    s.workspace = true;
    s.open = true;
    s.focus = true;
}
bool universal_modules_collapsed()
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    return s.shellCollapsed;
}
void universal_toggle_modules()
{
    auto &s = state();
    s.shellCollapsed = !universal_modules_collapsed();
    shell_save(s);
}
void universal_show_module_grid()
{
    state().shellGridRequest = true;
}
bool universal_compact_studio()
{
    return false;
}
bool universal_reshader_compact()
{
    return false;
}
bool universal_packing_active()
{
    return state().workspace && state().page == PackingPage;
}
bool universal_tools_active()
{
    return state().workspace;
}
bool universal_map_editor_active()
{
    const auto &s = state();
    return map_editor_process && s.workspace && s.page == MapEditorPage;
}
void universal_set_map_preview(bool enabled)
{
    map_preview_mode = enabled;
}
void universal_map_menu()
{
    if (!universal_map_editor_active())
        return;
    ui::ModuleAccent accent(current_module(state()));
    if (const auto file = map::map_assets_document_file(); !file.empty())
        universal_ask_game_of(file, "map", [&] {
            auto document = file;
            map::map_assets_open_document(document.replace_extension().replace_extension()); // X.rmap.assets.json
        });
    push_map_editor_style();
    if (ImGui::BeginMainMenuBar())
    {
        draw_map_editor_menu();
        if (ImGui::BeginMenu("ReSource"))
        {
            auto &s = state();
            /* Same module set as the shell grid (ui3 S2); "All modules" opens the grid itself. */
            if (ImGui::MenuItem("All modules"))
                s.shellGridRequest = true;
            if (!s.workspace && ImGui::MenuItem("Home"))
            {
                s.workspace = s.open = s.focus = true;
                s.page = HomePage;
            }
            for (const auto &entry : kShellModules)
                if (entry.module != ui::Module::ReBuild && ImGui::MenuItem(ui::module_info(entry.module).name))
                    switch_module(s, entry.module);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }
    {
        auto &s = state();
        if (s.shellGridRequest)
        {
            s.shellGridRequest = false;
            auto *viewport = ImGui::GetMainViewport();
            open_module_grid({viewport->Pos.x + viewport->Size.x * .5f, viewport->Pos.y + ImGui::GetFrameHeight() + 8},
                             {.5f, 0});
        }
        module_grid_popup(s);
    }
    pop_map_editor_style();
}
bool universal_drop_files(const std::vector<std::string> &paths)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    if (!s.workspace || s.page == SettingsPage)
        return false;
    if (universal_map_editor_active())
    {
        try
        {
            s.error.clear();
            if (paths.size() != 1)
                throw Error("Open one map at a time.");
            if (map_editor_session().dirty())
                throw Error("Save the current map before you open another one.");
            auto path = path_utf8(paths.front());
            std::string error;
            if (!map_editor_load_path(path, error))
                throw Error(error);
        }
        catch (const std::exception &error)
        {
            s.error = error.what();
        }
        return true;
    }
    if (page_drops(s.page) == Drops::None)
    {
        const std::string name = s.page == HomePage ? "Home" : kShellModules[int(page_module(s.page))].label;
        ui::notify(ui::NotifyKind::Warn, (name + " takes no dropped files").c_str(),
                   "Nothing was opened. Drop packages on ReSearch, or open the module that uses these files first.");
        return true;
    }
    auto &pending = s.dropped[s.page];
    pending.insert(pending.end(), paths.begin(), paths.end());
    return true;
}

void universal_preview()
{
    state().workspace = false;
}
/* Palette modules open through the shell (ribbon, grid and palette share switch_module). */
[[maybe_unused]] const bool palette_module_opener =
    (rsr::ui::palette::set_module_opener([](rsr::ui::Module m) { switch_module(state(), m); }),
     rsr::ui::set_module_art(shell_module_art), true);
/* The Prompts tab of ReInterface is a page of its own without a ribbon entry; F3 still finds it by its old names. */
[[maybe_unused]] const bool palette_prompts = [] {
    rsr::ui::palette::Entry entry;
    entry.id = "module.prompts";
    entry.label = "Prompts";
    entry.group = "Editors";
    entry.keywords = "ReInterface ReConnect Interact interactable use prompt open module";
    entry.kind = rsr::ui::palette::Kind::Module;
    entry.icon = rsr::ui::Icon::ReConnect;
    entry.run = [] { switch_module(state(), rsr::ui::Module::ReConnect); };
    rsr::ui::palette::add(std::move(entry));
    return true;
}();
void universal_selection(const std::string &request)
{
    auto &s = state();
    s.queuedSelection = request;
    s.open = true;
    s.focus = true;
}
void universal_decompile_rui(const std::string &package, const std::string &asset)
{
    auto &s = state();
    s.page = RuiEditorPage;
    s.ruiDecompile.emplace(package, asset);
    s.error.clear();
    s.workspace = true;
    s.open = true;
    // Keep focus in the RUI Editor as ReSearch hands off the selection.
    s.focus = false;
    s.focusFrames = 0;
}
void universal_edit_efct(const std::string &package, const std::string &asset_guid, std::uint32_t part)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = EfctEditorPage;
    EfctEditorWorkspace::request_edit(package, asset_guid, part);
    s.error.clear();
    s.workspace = true;
    s.open = true;
    s.focus = false;
    s.focusFrames = 0;
}
void universal_rui_packages(std::shared_ptr<const std::vector<Package>> packages)
{
    state().ruiPackages = std::move(packages);
}
namespace
{
bool research_attached = false, opening_map_packages = false;
std::size_t opened_map_packages = 0, opening_map_package_count = 0;
}
void universal_map_package_progress(std::size_t &done, std::size_t &total)
{
    done = opening_map_packages ? opened_map_packages : 0;
    total = opening_map_packages ? opening_map_package_count : 0;
}
void universal_set_research_busy(bool busy, bool opening_packages, std::size_t done, std::size_t total)
{
    opened_map_packages = done;
    opening_map_package_count = total;
    state().researchBusy = busy;
    research_attached = true;
    opening_map_packages = opening_packages;
}
std::vector<std::string> universal_take_preview_files()
{
    auto &s = state();
    std::vector<std::string> files;
    files.swap(s.previewFiles);
    return files;
}
namespace
{
// A queued request, even an empty one: a document that declares no providers still replaces the previous map's set.
std::optional<std::vector<std::string>> map_provider_queue;
bool append_map_providers = false;
}
// Headless previews supply their own packages and never consume the GUI queue.
bool universal_map_packages_pending()
{
    return opening_map_packages || (research_attached && map_provider_queue.has_value());
}
std::string universal_pick_game_install()
{
    return pick(true);
}
void universal_save_game_install(std::string path)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    const auto *game = target_games::recognise(map::normalize_game_install(path_utf8(path)));
    std::map<std::string, std::string> folders;
    if (game)
        folders[game->id] = path;
    save_game_choice(s, game ? game->id : std::string{}, std::move(path), std::move(folders)).get();
    if (installed_asset_index_status().version)
        refresh_installed_asset_index(); // it was made for another folder
}
bool universal_choose_game(std::string_view id)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    const auto *game = target_games::find(id);
    if (!game)
        return false;
    const auto folder = universal_game_folder(*game);
    std::map<std::string, std::string> folders;
    if (!folder.empty())
        folders[game->id] = folder;
    save_game_choice(s, game->id, folder, std::move(folders)).get();
    if (installed_asset_index_status().version)
        refresh_installed_asset_index();
    return !folder.empty();
}
void universal_keep_game_folder(const std::string &path)
{
    if (path.empty())
        return;
    if (const auto *game = target_games::recognise(map::normalize_game_install(path_utf8(path)));
        game && !target_games::saved_folders().contains(game->id))
        save_game_choice(state(), std::nullopt, {}, {{game->id, path}}).get();
}
std::string universal_game_folder(const target_games::Target &game)
{
    const auto saved = target_games::saved_folders();
    if (const auto at = saved.find(game.id); at != saved.end())
        if (const auto folder = map::normalize_game_install(path_utf8(at->second)); target_games::recognise(folder) == &game)
            return at->second;
    return universal_find_game(game);
}
void universal_find_game_install()
{
    const auto choice = target_games::saved();
    std::error_code ec;
    if (!choice.folder.empty() && fs::is_directory(choice.folder, ec))
    {
        // Settings from before there was a choice: the folder in use says which game it is.
        if (choice.game && !target_games::saved_folders().contains(choice.game->id))
            universal_save_game_install(path_text(choice.folder, false));
        return;
    }
    if (choice.game) // never another game than the chosen one
    {
        if (!universal_game_folder(*choice.game).empty())
            universal_choose_game(choice.game->id);
        return;
    }
    for (const auto &game : target_games::all())
        if (const auto found = universal_game_folder(game); !found.empty())
            return universal_save_game_install(found);
    if (const auto &found = map::rb_entity_game_folder_s3(); !found.empty())
        universal_save_game_install(path_text(found, false));
}
int universal_setup(const std::vector<std::string> &args)
{
    std::string names;
    for (const auto &game : target_games::all())
        names += (names.empty() ? "" : ", ") + game.id;
    const std::string usage = "Usage: setup [--game <folder or name>] [--python <python.exe>]\nNames: " + names;
    if (args.size() == 2 && (args[1] == "--help" || args[1] == "-h"))
    {
        std::cout << usage << "\nShows the game folder and the Python in use. Name one only when RUT did not find it itself.\n";
        return 0;
    }
    auto &s = state();
    if (!s.loaded)
        load(s);
    for (std::size_t i = 1; i < args.size(); i += 2)
    {
        if (i + 1 >= args.size() || (args[i] != "--game" && args[i] != "--python"))
            throw Error(usage);
        const auto path = fs::absolute(path_utf8(args[i + 1]));
        if (const auto *game = args[i] == "--game" ? target_games::find(args[i + 1]) : nullptr)
            universal_choose_game(game->id);
        else if (args[i] == "--game")
        {
            if (!map::rb_entity_game_in_s3(path))
                throw Error("No Apex Season 3 game is in " + path_text(path, false));
            universal_save_game_install(path_text(path, false));
        }
        else
        {
            if (!rsr::python_works(path))
                throw Error(path_text(path, false) + " is not a working Python 3.12 or later");
            s.pythonChoice = s.python = path_text(path, false);
            settings(s);
        }
    }
    const auto game = map::environment_game_folder();
    std::error_code ec;
    const bool found = !game.empty() && fs::is_directory(game, ec);
    std::cout << "Game: " << (found ? universal_game_label() + ", " + path_text(game, false) : map::game_folder_missing_text()) << "\n"
              << "Python: " << (s.python.empty() ? rsr::python_missing_text() : s.python) << "\n";
    return found && !s.python.empty() ? 0 : 2;
}
namespace
{
HKEY registry_hive(const std::string &name)
{
    static const std::pair<const char *, HKEY> hives[] = {{"HKEY_LOCAL_MACHINE", HKEY_LOCAL_MACHINE},
                                                          {"HKEY_CURRENT_USER", HKEY_CURRENT_USER},
                                                          {"HKEY_CLASSES_ROOT", HKEY_CLASSES_ROOT},
                                                          {"HKEY_USERS", HKEY_USERS}};
    for (const auto &[n, h] : hives)
        if (name == n)
            return h;
    return nullptr;
}
// The folders a registry value names, 1 per hive; programs of 32 bits write to a view of their own.
std::vector<fs::path> registry_folders(const std::string &key, const std::string &value)
{
    std::vector<fs::path> out;
    const auto wide_key = path_utf8(key).wstring(), name = path_utf8(value).wstring();
    for (const auto &h : game_profiles().registryHives)
        if (auto root = registry_hive(h))
            for (const DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY})
            {
                DWORD bytes = 0;
                if (RegGetValueW(root, wide_key.c_str(), name.c_str(), RRF_RT_REG_SZ | view, nullptr, nullptr, &bytes) !=
                        ERROR_SUCCESS ||
                    bytes < sizeof(wchar_t))
                    continue;
                std::wstring text(bytes / sizeof(wchar_t), L'\0');
                if (RegGetValueW(root, wide_key.c_str(), name.c_str(), RRF_RT_REG_SZ | view, nullptr, text.data(),
                                 &bytes) != ERROR_SUCCESS)
                    continue;
                text.resize(wcsnlen(text.c_str(), text.size()));
                out.emplace_back(text);
            }
    return out;
}
std::vector<fs::path> library_folders(const EnvRoot &r)
{
    std::vector<fs::path> bases, out;
    if (auto *base = r.env.empty() ? nullptr : _wgetenv(path_utf8(r.env).wstring().c_str()))
        bases.emplace_back(base);
    if (!r.key.empty())
        for (auto &folder : registry_folders(r.key, r.value))
            bases.push_back(std::move(folder));
    for (const auto &base : bases)
    {
        if (!r.file.empty())
        {
            std::ifstream in(base / path_utf8(r.file));
            for (std::string line; std::getline(in, line);)
                if (line.starts_with(r.setting + "="))
                {
                    auto folder = line.substr(r.setting.size() + 1);
                    while (!folder.empty() && std::isspace(static_cast<unsigned char>(folder.back())))
                        folder.pop_back();
                    if (!folder.empty())
                    {
                        // UTF-8, or the code page of Windows as the old settings file calls write it.
                        const bool utf8 = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, folder.data(),
                                                              static_cast<int>(folder.size()), nullptr, 0) > 0;
                        out.push_back((utf8 ? path_utf8(folder) : fs::path(folder)) / path_utf8(r.path));
                    }
                }
        }
        out.push_back(base / path_utf8(r.path));
    }
    return out;
}
// Every folder that may hold a game with this discovery data.
std::vector<fs::path> discovered_folders(const GameDiscovery &discovery)
{
    std::vector<fs::path> out;
    // Every launcher-library install folder is a candidate; none is named.
    for (const auto &r : discovery.libraryRoots)
        for (const auto &library : library_folders(r))
        {
            std::error_code ec;
            for (fs::directory_iterator it(library, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_directory(ec))
                    out.push_back(it->path());
        }
    if (!discovery.folderNames.empty())
    {
        std::vector<fs::path> stores;
        for (const auto &library : steamLibraries())
            stores.push_back(library / "steamapps/common");
        for (const auto &r : game_profiles().storeRoots)
            for (auto &p : library_folders(r))
                stores.push_back(std::move(p));
        for (const auto &store : stores)
            for (const auto &name : discovery.folderNames)
                out.push_back(store / path_utf8(name));
    }
    for (const auto &entry : discovery.registry)
        for (const auto &value : entry.values)
            for (const auto &folder : registry_folders(entry.key, value))
                out.push_back(folder);
    return out;
}
}
std::string universal_game_label()
{
    const auto choice = target_games::current();
    if (choice.game)
        return choice.game->label;
    std::error_code ec;
    for (const auto &g : game_profiles().games)
        if (!choice.folder.empty() && !g.executable.empty() && fs::is_regular_file(choice.folder / path_utf8(g.executable), ec))
            return g.label.empty() ? g.id : g.label;
    return {};
}
static std::optional<std::pair<fs::path, fs::path>> game_move;
std::optional<std::pair<fs::path, fs::path>> universal_take_game_move()
{
    return std::exchange(game_move, std::nullopt);
}
void universal_follow_game()
{
    auto &s = state();
    static std::optional<fs::path> last;
    const auto folder = target_games::folder();
    if (last == folder)
        return;
    const bool changed = last.has_value();
    if (changed && !last->empty())
        game_move = {game_move ? game_move->first : *last, folder}; // 2 changes before anyone asked are 1
    last = folder;
    s.deps["gamePaks"] = path_text(folder, false);
    if (changed && installed_asset_index_status().version)
        refresh_installed_asset_index(); // it was made for another folder
}
// The installed game, looked for in its own places first, then in those of its profile. Empty when there is none.
std::string universal_find_game(const target_games::Target &game)
{
    const auto look = [&](const GameDiscovery &discovery) -> std::string {
        for (const auto &folder : discovered_folders(discovery))
            if (target_games::recognise(folder) == &game)
                return path_text(folder, false);
        return {};
    };
    J own;
    own.Parse(game.discovery.c_str());
    if (auto found = own.HasParseError() ? std::string{} : look(game_discovery(own)); !found.empty())
        return found;
    const auto *profile = game_profile(game.profile);
    return profile ? look(profile->discovery) : std::string{};
}
// Install candidates of every profiled game, from the discovery data in modules/*/game-profiles.json;
// callers validate each candidate by its content. chosen: only what the user chose may answer. Of the game chosen in
// Settings that is its folder alone, never another install of the same game: what only that one has would be missing for
// everybody else. The folders chosen for the source games come last.
// A chosen game that is not installed is not replaced by another one.
std::vector<std::string> universal_game_candidates(bool chosen)
{
    std::vector<std::string> paths;
    auto add = [&](const fs::path &p) {
        if (!p.is_absolute())
            return;
        auto text = path_text(p, false);
        if (std::find(paths.begin(), paths.end(), text) == paths.end())
            paths.push_back(std::move(text));
    };
    const auto choice = chosen ? target_games::current() : target_games::Choice{};
    const auto &game = choice.folder;
    for (const auto &g : game_profiles().games)
    {
        if (std::error_code ec; !game.empty() && !g.executable.empty() && fs::is_regular_file(game / path_utf8(g.executable), ec))
        {
            add(game);
            continue;
        }
        // None of the games that can be chosen answers for the chosen one.
        if (const auto &all = target_games::all(); (choice.game || !game.empty()) && std::any_of(all.begin(), all.end(), [&](const auto &t) {
                return game_profile(t.profile) == &g;
            }))
            continue;
        for (const auto &folder : discovered_folders(g.discovery))
            add(folder);
    }
    if (chosen)
        for (const auto &folder : map::chosen_source_folders())
            add(folder);
    return paths;
}
bool universal_append_map_providers()
{
    return append_map_providers;
}
// Adding extends a request that has not been taken yet (a pending document load keeps its replace mode and
// its providers); it never discards queued packages.
namespace
{
int game_assets_frame = -2;
}
void universal_want_game_assets()
{
    game_assets_frame = ImGui::GetFrameCount();
}
bool universal_game_assets_wanted()
{
    return ImGui::GetFrameCount() - game_assets_frame <= 1;
}
void universal_add_map_providers(std::vector<std::string> paths)
{
    if (!map_provider_queue)
    {
        append_map_providers = true;
        map_provider_queue = std::move(paths);
        return;
    }
    for (auto &path : paths)
        if (std::find(map_provider_queue->begin(), map_provider_queue->end(), path) == map_provider_queue->end())
            map_provider_queue->push_back(std::move(path));
}
void universal_queue_map_providers(std::vector<std::string> paths)
{
    append_map_providers = false;
    map_provider_queue = std::move(paths);
}
std::optional<std::vector<std::string>> universal_take_map_providers()
{
    return std::exchange(map_provider_queue, std::nullopt);
}
void universal_record_outputs(const std::string &module, const std::string &action,
                              const std::vector<std::string> &inputs, const std::vector<std::string> &outputs,
                              int exit_code, const std::string &captured_project)
{
    // Tutorial example outputs live in the tutorial workspace and are made new on demand: never a project record.
    if (!outputs.empty() && std::all_of(outputs.begin(), outputs.end(), [](const std::string &out) {
            return ui::tutorial::in_workspace(std::filesystem::path(std::u8string(out.begin(), out.end())));
        }))
        return;
    auto &s = state();
    if (!s.loaded)
        load(s);
    J request;
    request.SetObject();
    auto &a = request.GetAllocator();
    request.AddMember("schema", "resource-project-record-v1", a);
    request.AddMember("module", V(module.c_str(), a), a);
    request.AddMember("action", V(action.c_str(), a), a);
    request.AddMember("exitCode", exit_code, a);
    for (auto pair : {std::pair{"inputs", &inputs}, std::pair{"outputs", &outputs}})
    {
        V paths(rapidjson::kArrayType);
        for (const auto &path : *pair.second)
            paths.PushBack(V(path.c_str(), a), a);
        request.AddMember(V(pair.first, a), paths, a);
    }
    auto encoded = json(request);
    auto path = rsr::workspace_root() / "projects" /
                ("graph-record-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) +
                 "-" + std::to_string(s.nextPreparedId++) + ".json");
    write(path, encoded);
    const auto project = captured_project.empty() ? s.projectFile : captured_project;
    enqueue(s, {"project", "--file", project, "record", "--request", path_text(path, false)});
    s.queue.back().page = ProjectRecordPage;
    s.queue.back().projectFile = project;
}
namespace
{
/* Project hashing and build verification run on worker threads; the ReBuild frame only applies results. */
struct MapProjectFingerprint
{
    fs::file_time_type stamp{};
    std::uintmax_t size = 0;
    std::string sha;
};
struct MapBuildRecord
{
    std::string notice, project, snapshot;
    std::vector<std::string> products;
};
void map_module_tick(State &s)
{
    static rsr::ui::BackgroundLoad<std::string, MapProjectFingerprint> fingerprint;
    static MapProjectFingerprint known;
    static std::string knownPath;
    static bool hashed = false;
    static rsr::ui::BackgroundLoad<int, std::vector<MapBuildRecord>> records;
    static std::vector<MapCompileCompletion> waiting;
    static auto next = std::chrono::steady_clock::time_point{};
    if (auto done = fingerprint.take())
    {
        knownPath = done->key;
        hashed = true;
        known = done->value ? std::move(*done->value) : MapProjectFingerprint{};
        set_map_compile_project_path(known.sha.empty() ? std::string{} : knownPath, known.sha);
    }
    const auto now = std::chrono::steady_clock::now();
    if (!fingerprint.busy() && (!hashed || knownPath != s.projectFile || now >= next))
    {
        next = now + std::chrono::milliseconds(500);
        fingerprint.start(s.projectFile, [previous = knownPath == s.projectFile ? known : MapProjectFingerprint{}](
                                             const std::string &file) {
            auto project = path_utf8(file);
            std::error_code ec;
            if (!fs::is_regular_file(project, ec))
                return MapProjectFingerprint{};
            MapProjectFingerprint out{fs::last_write_time(project, ec), 0, {}};
            out.size = fs::file_size(project, ec);
            if (ec || (!previous.sha.empty() && previous.stamp == out.stamp && previous.size == out.size))
                return previous;
            out.sha = sha256_hex(read_file(project));
            return out;
        });
    }
    for (auto &complete : take_map_compile_completions())
        if (complete.result.published && !complete.source_project_path.empty())
            waiting.push_back(std::move(complete));
    if (auto done = records.take(); done && done->value)
        for (auto &record : *done->value)
        {
            if (!record.notice.empty())
            {
                s.projectNotice = std::move(record.notice);
                continue;
            }
            try
            {
                universal_record_outputs("map-editor", "snapshot", {}, {record.snapshot}, 0, record.project);
                universal_record_outputs("map-compiler", "experimental-bsp", {record.snapshot}, record.products, 0,
                                         record.project);
            }
            catch (const std::exception &error)
            {
                s.projectNotice = std::string("The map was compiled, but it could not be added to the project: ") +
                                  error.what();
            }
        }
    if (!waiting.empty() && !records.busy())
    {
        records.start(0, [batch = std::move(waiting)](int) {
            std::vector<MapBuildRecord> out;
            for (const auto &complete : batch)
                try
                {
                    const auto &project = complete.source_project_path;
                    if (!fs::is_regular_file(project) ||
                        sha256_hex(read_file(project)) != complete.source_project_fingerprint)
                    {
                        out.push_back({"The map was compiled, but not added to the project, because the map was "
                                       "changed while it compiled. Compile it again to add it."});
                        continue;
                    }
                    MapBuildRecord record;
                    record.project = path_text(project, false);
                    for (auto &file : complete.result.files)
                    {
                        auto path = path_text(complete.result.output_dir / path_utf8(file.name), false);
                        if (lower(file.name).ends_with(".rmap"))
                            record.snapshot = path;
                        else
                            record.products.push_back(path);
                    }
                    auto receipt = complete.result.output_dir / "receipt.json";
                    if (fs::is_regular_file(receipt))
                        record.products.push_back(path_text(receipt, false));
                    if (!record.snapshot.empty())
                        out.push_back(std::move(record));
                }
                catch (const std::exception &error)
                {
                    out.push_back({std::string("The map was compiled, but it could not be added to the project: ") +
                                   error.what()});
                }
            return out;
        });
        waiting.clear();
    }
}
}
/* ReDirect: unsaved scene on app close. Save / Don't save / Cancel, like File > New and Open. */
bool universal_internal::sequence_confirm_close(HWND owner)
{
    auto &u = skit::view();
    if (!u.open || !u.dirty)
        return true;
    const int answer = rsr::dialogs::ask_unsaved(owner, L"The scene has unsaved changes. Save them first?",
                                                 L"ReDirect");
    if (answer == IDNO)
        return true;
    if (answer == IDYES && skit::save(u, false) && !u.dirty)
        return true;
    state().page = ReDirectPage;
    state().workspace = true;
    return false;
}
static CloseQuestions closeQuestions;
static HWND closeOwner = nullptr;
constexpr UINT_PTR closeTimer = 0x52534545; // answers also arrive while the window is minimized and draws nothing
bool universal_internal::close_later(HWND owner, std::function<CloseAnswer()> poll)
{
    if (IsIconic(owner))
        ShowWindow(owner, SW_RESTORE); // the page starts the save, and may need a file name
    closeOwner = owner;
    SetTimer(owner, closeTimer, 100, nullptr);
    return closeQuestions.later(std::move(poll));
}
bool universal_close_later(HWND owner, std::function<CloseAnswer()> poll)
{
    return close_later(owner, std::move(poll));
}
bool universal_internal::close_when_saved(HWND owner, std::function<CloseAnswer()> poll)
{
    return close_later(owner, [poll = std::move(poll), page = state().page] {
        return state().workspace && state().page == page ? poll() : CloseAnswer::Stopped;
    });
}
/* An embedded editor tells the window it lies in how its closing stands (surface props): while it asks or saves, the
   host waits; when the user keeps working, or the save failed, the host stays open too. */
static void tell_host_of_closing(HWND window, bool asking)
{
    if (!(GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD))
        return;
    const HWND host = GetParent(window);
    if (asking)
        SetPropW(host, L"ReSource.EditorClosePrompt", HANDLE(1));
    else
    {
        SetPropW(host, L"ReSource.EditorCloseDeclined", HANDLE(1)); // first: the host never sees neither of the 2
        RemovePropW(host, L"ReSource.EditorClosePrompt");
    }
}
static void poll_closing()
{
    static bool polling = false; // an answer can open a file dialog, which runs the timer
    if (!closeOwner || polling)
        return;
    polling = true;
    const bool goOn = closeQuestions.settled();
    polling = false;
    if (goOn)
        PostMessageW(closeOwner, WM_CLOSE, 0, 0);
    if (!closeQuestions.waiting())
    {
        if (!goOn)
            tell_host_of_closing(closeOwner, false);
        KillTimer(closeOwner, closeTimer);
        closeOwner = nullptr;
    }
}
bool universal_editor_timer(UINT_PTR timer)
{
    if (timer != closeTimer)
        return false;
    if (!GImGui->WithinFrameScope) // a file dialog opened by a page also runs timers; its answer comes first
        poll_closing();
    return true;
}
/* Closing cancels the jobs that run and wait, so it asks first. Jobs that only read a file are not counted. */
static bool jobs_confirm_close(HWND owner)
{
    auto &s = state();
    tick(s); // a job that ended since the last frame is no longer open
    auto jobs = job_queue::open_jobs(s);
    /* RUT writes these itself, in moments; closing waits for them (records_finish) instead of asking. */
    std::erase_if(jobs, [](const auto &job) { return job.page == ProjectRecordPage; });
    /* Builds with a worker of their own. ReBuild's run in its own process, which asks for itself. */
    if (PackingOriginal::building())
        jobs.push_back({PackingPage, 1});
    if (map_editor_process)
        if (const auto builds = std::size_t(map_compile_running()) + std::size_t(map_mod_package_running()))
            jobs.push_back({MapEditorPage, builds});
    std::size_t running = 0, waiting = 0;
    std::string modules;
    for (const auto &job : jobs)
    {
        running += job.running;
        waiting += job.waiting;
        const std::string name = kShellModules[int(page_module(job.page))].label;
        modules += (modules.empty() ? "" : ", ") + name + " " + std::to_string(job.running + job.waiting);
    }
    if (!running && !waiting)
        return true;
    const auto count = [](std::size_t n) { return std::to_string(n) + (n == 1 ? " job" : " jobs"); };
    std::string text = running ? count(running) + (running == 1 ? " is running" : " are running") : std::string();
    if (waiting)
        text += (running ? " and " + std::to_string(waiting) : count(waiting)) +
                (waiting == 1 ? " is waiting" : " are waiting");
    text += ": " + modules + ".\n\nCancel " + (running + waiting == 1 ? "it" : "them") +
            " and close? Finished results stay.";
    return rsr::dialogs::message(owner, path_utf8(text).c_str(), L"Jobs are not finished", MB_YESNO | MB_ICONQUESTION,
                                 {L"&Close", L"&Keep open"}) == IDYES;
}
/* The last step of closing: the project gets the records of the files that were just made. With other jobs still open
   the user has chosen to cancel them, and the records may stand behind them, so nothing is waited for. */
static bool records_finish(HWND owner)
{
    const auto open = [] {
        auto &s = state();
        tick(s);
        const auto jobs = job_queue::open_jobs(s);
        return !jobs.empty() &&
               std::all_of(jobs.begin(), jobs.end(), [](const auto &job) { return job.page == ProjectRecordPage; });
    };
    return !open() || close_later(owner, [open] { return open() ? CloseAnswer::Waiting : CloseAnswer::Done; });
}
/* Every module that can hold unsaved work has 1 function here. It asks with rsr::dialogs::ask_unsaved
   (Save, Discard, Keep editing) and returns false to keep RUT open. */
bool universal_request_editor_close(HWND owner)
{
    tell_host_of_closing(owner, true);
    ui::tutorial::stop(); // puts the user's own work back in the modules, so that they are asked about it
    /* ReBuild asks in its own window, so every other module comes first. */
    const bool closing = closeQuestions.pass(
               std::size(kShellModules) + 2,
               [owner](std::size_t i) {
                   if (!i)
                       return jobs_confirm_close(owner);
                   if (i > std::size(kShellModules))
                       return records_finish(owner);
                   const auto ask = kShellModules[i - 1].unsaved.ask;
                   if (ask == request_embedded_editor_close) // in ReBuild's own process the open map is asked about here
                       return !map_editor_process || map_editor_confirm_close(owner);
                   return !ask || ask(owner);
               },
               rsr::dialogs::messages) &&
           request_embedded_editor_close(owner);
    if (!closing && !closeQuestions.waiting())
        tell_host_of_closing(owner, false);
    return closing;
}
void universal_persist_for_exit()
{
    ui::tutorial::stop(); // puts back what a running tutorial changed while the modules are still alive
    if (auto &s = state(); s.loaded && !map_editor_process)
    {
        remember_page_action(s);
        save_settings(s).wait();
    }
    EfctEditorWorkspace::finish_saves();
    PackingOriginal::shutdown();
    universal_internal::studio_remove_scratch();
    terminate_embedded_editors();
    auto &s = state();
    s.cancel = true;
    if (auto h = s.job.load())
        TerminateJobObject(h, ui::job_log::kCancelled);
}
void universal_shutdown()
{
    if (map_editor_process)
    {
        cancel_map_editor_build();
        map::shutdown_map_assets();
        shutdown_map_mod_package_panel();
        shutdown_map_compile_panel();
        shutdown_map_blender_bridge();
        shutdown_map_editor();
    }
    shutdown_embedded_editors();
    AtlasWorkspace::shutdown();
    camo::shutdown();
    EfctEditorWorkspace::shutdown();
    rearmory::shutdown();
    PackingOriginal::shutdown();
    auto &s = state();
    s.cancel = true;
    if (auto h = s.job.load())
        TerminateJobObject(h, ui::job_log::kCancelled);
    if (s.worker.joinable())
        s.worker.join();
}
bool map_editor_capture_sample();  // map_editor.cpp: RUT_CAPTURE_OPEN / RUT_CAPTURE_SELECT for --ui-capture ReBuild
bool map_editor_capture_loading(); // map_editor.cpp: the captured map is still opening or settling
bool universal_capture_loading()
{
    // Any page: thumbnails or texture-inspector decodes a drawn frame requested are still running or waiting for upload.
    const auto thumbs = ::rsr::ui::thumbnail_stats();
    return source_games::busy() || thumbs.queued || thumbs.decoded || thumbs.jobs || universal_reshader_pending() || shader_designer_capture_loading() || report_capture_loading(state()) || studio_capture_loading(state()) ||
           buffers_capture_loading(state()) ||
           (state().page == PackingPage && PackingOriginal::capture_loading()) ||
           (state().page == NativeAnalysisPage && reengineer_capture_loading(state())) ||
           (state().page == ReDirectPage && skit::loading()) ||
           (state().page == ReConnectPage && interact::loading()) ||
           (state().page == ReWirePage && sqre_ui::loading()) ||
           (state().page == ReDeployPage && redeploy::loading()) ||
           (state().page == ModBrowserPage && mod_browser::loading()) ||
           (state().page == ReLocalizePage && reloc_ui::loading()) ||
           (state().page == ReArmoryPage && rearmory::loading()) ||
           (state().page == EfctEditorPage && EfctEditorWorkspace::loading()) ||
           (state().page == AudioPage && reaudition_capture_loading()) ||
           (state().page == MapEditorPage && map_editor_capture_loading()) ||
           (state().page == MaterialsPage && material_designer_loading()) ||
           (state().page == RePaintPage && camo::loading()) ||
           (state().page == AtlasPage && AtlasWorkspace::busy()) ||
           (state().page == ProjectPage && !project_capture_demo() && project_capture_loading()) ||
           ((state().page == NativeRuiPage || state().page == RuiEditorPage) &&
            (state().ruiViewPending || bool(state().ruiDecompile)));
}
bool universal_capture_ready()
{
    auto &s = state();
    return ui::tutorial::capture_ready() && !AtlasWorkspace::busy() && !EfctEditorWorkspace::busy() && !s.running && s.queue.empty() &&
           !s.ruiDecompile &&
           (!s.workspace || (!s.focus && s.focusFrames == 0 && s.values["rui/native/@prepared-operation"].empty())) &&
           (!s.ruiViewPending || (s.page != NativeRuiPage && s.page != RuiEditorPage)) &&
           (!PackingOriginal::initialized ||
            (!PackingOriginal::worker && PackingOriginal::state.HasMember("entries"))) &&
           (s.page != ReDirectPage || !skit::loading()) && (s.page != ReConnectPage || !interact::loading()) &&
           (s.page != ReWirePage || !sqre_ui::loading()) && (s.page != ReDeployPage || !redeploy::loading()) &&
           (s.page != ModBrowserPage || !mod_browser::loading()) &&
           (s.page != ReLocalizePage || !reloc_ui::loading()) && (s.page != ReArmoryPage || !rearmory::loading()) &&
           (s.page != AudioPage || !reaudition_capture_loading()) &&
           (s.page != MapEditorPage || !map_editor_capture_loading()) &&
           (s.page != MaterialsPage || !material_designer_loading()) && (s.page != RePaintPage || !camo::loading());
}
void universal_settings()
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = SettingsPage;
    s.workspace = true;
    s.focus = true;
}
/* S3 shell: Window menu page opener (same rules as the ReSource map menu) and the Settings paths host. */
int universal_module_page(int module)
{
    return shell_module_page(module);
}
const char *universal_module_key(int module)
{
    if (module == ui::kModuleCount)
        return "home";
    return module >= 0 && module < ui::kModuleCount ? shell_module_brand(ui::Module(module)) : nullptr;
}
int universal_current_module()
{
    const auto &s = state();
    if (!s.loaded || universal_host_hibernating())
        return -1;
    return int(current_module(s));
}
/* Tutorials: open a module as the ribbon does, and ask where a module's page is shown. */
void universal_show_module(int module)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    if (module == ui::kModuleCount)
    {
        s.workspace = true;
        s.page = HomePage;
        s.focus = true;
    }
    else if (module >= 0 && module < ui::kModuleCount)
        switch_module(s, ui::Module(module));
}
int universal_module_host(int module)
{
    if (module == ui::kModuleCount)
        return module;
    return module >= 0 && module < ui::kModuleCount ? int(page_host(kShellModules[module].page)) : -1;
}
bool universal_module_showing(int module)
{
    const auto &s = state();
    if (!s.loaded || universal_host_hibernating() || module < 0 || module > ui::kModuleCount)
        return false;
    const ui::Module now = current_module(s);
    if (module == ui::kModuleCount)
        return now == ui::Module::Count;
    if (ui::module_listed(ui::Module(module)))
        return now == ui::Module(module);
    return s.workspace && s.page == kShellModules[module].page; // a module without a ribbon entry: its own page
}
void universal_open_page(int page)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    if (page < 0)
    {
        universal_preview();
        return;
    }
    if (report_lane_page(page))
    {
        open_report_lane(s, page);
        return;
    }
    s.workspace = true;
    s.focus = true;
    if (page_catalog_tool(page) && (s.page != page || s.tool != page_tool_index(s, page)))
        select_page_tool(s, page, 0);
    s.page = page;
}
namespace
{
const PreferencePathsHost *preference_paths_binding = nullptr;
}
const PreferencePathsHost *preference_paths_host()
{
    return preference_paths_binding;
}
void set_preference_paths_host(const PreferencePathsHost *host)
{
    preference_paths_binding = host;
}
/* ---------------------------------------------------------------- ReBuild hibernation (user rule:
   other modules must not detract from ReBuild). One gate: ReBuild is active when it is the shown module,
   in the host process (embedded ReBuild child) and in ReBuild's own process. Services register once. */
namespace
{
DWORD_PTR highest_core(HANDLE process)
{
    DWORD_PTR mask = 0, system = 0;
    if (!GetProcessAffinityMask(process, &mask, &system) || !mask)
        return 0;
    DWORD_PTR bit = DWORD_PTR(1) << (sizeof(DWORD_PTR) * 8 - 1);
    while (bit && !(bit & mask))
        bit >>= 1;
    return bit;
}
/* User-started child processes keep running at idle priority on one core (no GPU work is started meanwhile). */
void set_job_demoted(HANDLE job, bool demote)
{
    if (!job)
        return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    if (!QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits, nullptr))
        return;
    auto &basic = limits.BasicLimitInformation;
    if (demote)
    {
        basic.LimitFlags |= JOB_OBJECT_LIMIT_PRIORITY_CLASS | JOB_OBJECT_LIMIT_AFFINITY;
        basic.PriorityClass = IDLE_PRIORITY_CLASS;
        basic.Affinity = highest_core(GetCurrentProcess());
        if (!basic.Affinity)
            basic.LimitFlags &= ~DWORD(JOB_OBJECT_LIMIT_AFFINITY);
    }
    else
        basic.LimitFlags &= ~DWORD(JOB_OBJECT_LIMIT_PRIORITY_CLASS | JOB_OBJECT_LIMIT_AFFINITY);
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
}
/* Local VRAM this process uses (DXGI), measured through the shared UI device. */
std::uint64_t process_vram_bytes()
{
    auto *device = ui::thumbnails_device();
    if (!device)
        return 0;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter.As(&adapter3)))
        return 0;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    return SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) ? info.CurrentUsage : 0;
}
unsigned process_thread_count()
{
    unsigned n = 0;
    const DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    THREADENTRY32 t{sizeof t};
    for (BOOL ok = Thread32First(snap, &t); ok; ok = Thread32Next(snap, &t))
        n += t.th32OwnerProcessID == pid;
    CloseHandle(snap);
    return n;
}
// The modules rest while ReBuild, which runs in its own process, is the page of the main window. ReBuild's process has
// only its own services: resting there would stop the thumbnails, effect pictures and scene views of its panels.
void set_rebuild_gate(const State &s)
{
    rsr::ui::hibernate::set_rebuild_active(!map_editor_process && s.workspace && s.page == MapEditorPage);
}
void register_hibernation_services()
{
    if (map_editor_process)
        return; // see set_rebuild_gate
    namespace hib = rsr::ui::hibernate;
    hib::register_service(
        "Thumbnails", [] { ui::thumbnails_hibernate(true); }, [] { ui::thumbnails_hibernate(false); },
        [] { return hib::Usage{ui::thumbnails_worker_count(), ui::thumbnails_vram_bytes()}; });
    hib::register_service(
        "Effect pictures", [] { ui::effect_pictures_hibernate(true); }, [] { ui::effect_pictures_hibernate(false); });
    hib::register_service("Texture inspector", [] { ui::texture_inspector_release_all(); }, [] {});
    hib::register_service(
        "Scene views", [] { scene_views_hibernate(true); }, [] { scene_views_hibernate(false); },
        [] { return hib::Usage{scene_views_windowed() - std::min(scene_views_windowed(), scene_views_parked()), 0}; });
    hib::register_service(
        "Texture streaming", [] { tex_stream::hibernate(true); }, [] { tex_stream::hibernate(false); },
        [] { return hib::Usage{tex_stream::busy_workers(), tex_stream::stats().resident_bytes}; });
    hib::register_service(
        "Shader cache",
        [] { /* compiles run on the callers' threads, all parked above; the one-shot indexer holds no GPU */ }, [] {});
    hib::register_service("Command palette", [] { ui::palette::close(); }, [] {});
    hib::register_service(
        "Job runner", [] { set_job_demoted(state().job.load(), true); },
        [] { set_job_demoted(state().job.load(), false); }, [] { return hib::Usage{state().running ? 1u : 0u, 0}; });
    hib::register_service(
        "ReAudition", [] { reaudition_park(true); }, [] { reaudition_park(false); });
    // Process-wide affinity also throttles the UI and the D3D driver. Park services
    // individually above and demote the child job only. System thread snapshots
    // are expensive even on resume, so reserve them for the diagnostic tour.
    if (rsr::env_setting_w(L"RSR_HIBERNATE_TOUR", nullptr, 0))
        hib::register_service("Host process", {}, {},
                              [] { return hib::Usage{process_thread_count(), process_vram_bytes()}; });
}
/* Headless proof harness: RSR_HIBERNATE_TOUR opens every module for a few frames, then switches to ReBuild
   without launching the embedded child (the separate bench process stands in for it). */
bool hibernate_tour_active()
{
    static const bool on = rsr::env_setting_w(L"RSR_HIBERNATE_TOUR", nullptr, 0) != 0;
    return on;
}
void hibernate_tour(State &s)
{
    static int frame = 0, settle = 0;
    if (!hibernate_tour_active() || frame < 0)
        return;
    /* wait for the package load to finish, then 240 frames on ReSearch (thumbnails) and 60 on every other module */
    if (s.researchBusy || ++settle < 120)
        return;
    ++frame;
    const int step = frame < 240 ? 0 : 1 + (frame - 240) / 60;
    if (step < ui::kModuleCount)
    {
        const auto m = ui::Module(step);
        if (ui::module_listed(m) && m != ui::Module::ReBuild && current_module(s) != m)
            switch_module(s, m);
        return;
    }
    frame = -1;
    switch_module(s, ui::Module::ReBuild);
    std::fputs("[hibernate] tour done, ReBuild page active\n", stderr);
    std::fflush(stderr);
}
}
bool universal_host_hibernating()
{
    return rsr::ui::hibernate::rebuild_active();
}
static bool switch_stress_active = false;
void universal_stress_switch(ui::Module module)
{
    switch_stress_active = true;
    switch_module(state(), module);
}
bool universal_capture_page(const std::string &name)
{
    auto &s = state();
    const bool projectCapture = _stricmp(name.c_str(), "Project") == 0;
    if (projectCapture && !s.loaded && !fs::exists(root() / "build/catalog.json"))
    {
        s.catalog.Parse(R"({"tools":[]})");
        s.loaded = true;
    }
    /* Merge 2026-12-19: ReShader and ReDesign captures show the designers; conversion captures open RePort lanes.
       "Converter" keeps working through its unlisted module id (Models lane). */
    const bool emptyShader = _stricmp(name.c_str(), "ReShaderEmpty") == 0;
    const bool shaderDesigner = emptyShader || _stricmp(name.c_str(), "ReShader") == 0;
    /* ReDesign captures: material_designer_capture variants 0 material, 1 material with empty slots
       ("ReDesignEmpty"), 2 particle, 3 opaque. */
    struct DesignCapture
    {
        const char *name;
        int variant;
    };
    static constexpr DesignCapture designCaptures[] = {{"ReDesign", 0},
                                                       {"ReDesignEmpty", 1},
                                                       {"ReDesignParticle", 2},
                                                       {"ReDesignOpaque", 3}};
    int materialVariant = -1;
    for (const auto &capture : designCaptures)
        if (_stricmp(name.c_str(), capture.name) == 0)
            materialVariant = capture.variant;
    const bool materialDesigner = materialVariant >= 0;
    struct LaneCapture
    {
        const char *name;
        int page;
    };
    static constexpr LaneCapture laneCaptures[] = {{"RePortPackages", PortingPage},
                                                   {"RePortModels", ModelsPage},
                                                   {"RePortShaders", ReportShadersPage},
                                                   {"RePortMaterials", ReportMaterialsPage}};
    int lanePage = -1;
    for (const auto &lane : laneCaptures)
        if (_stricmp(name.c_str(), lane.name) == 0)
            lanePage = lane.page;
    if (shaderDesigner || materialDesigner || lanePage == ReportShadersPage)
    {
        // The headless designer and shader-lane demos use no worker commands.
        if (!s.loaded && !fs::exists(root() / "build/catalog.json"))
        {
            s.catalog.Parse(R"({"tools":[]})");
            s.loaded = true;
        }
    }
    if (!s.loaded && (shaderDesigner || materialDesigner || lanePage >= 0))
        load(s);
    if (shaderDesigner)
    {
        switch_module(s, ui::Module::ReShader);
        shader_designer_capture(emptyShader ? 1 : 0); // 0 design built from the library, 1 empty designer
        return true;
    }
    if (materialDesigner)
    {
        switch_module(s, ui::Module::ReDesign);
        material_designer_capture(materialVariant);
        return true;
    }
    if (lanePage >= 0)
    {
        open_report_lane(s, lanePage);
        report_capture_open(s, lanePage); // The lane as it opens when no input is named.
        return true;
    }
    if (!_stricmp(name.c_str(), "RePackage"))
    {
        wchar_t mode[32]{};
        GetEnvironmentVariableW(L"RUT_REPACKAGE_DEMO", mode, 32);
        if (!wcscmp(mode, L"model"))
            PackingOriginal::captureVariant = 0;
        if (!wcscmp(mode, L"json"))
            PackingOriginal::captureVariant = 1;
        if (!wcscmp(mode, L"checks"))
            PackingOriginal::captureVariant = 5;
        if (!wcscmp(mode, L"table"))
            PackingOriginal::captureVariant = 4;
        if (!wcscmp(mode, L"texture"))
            PackingOriginal::captureVariant = 3;
    }
    const bool engineer = _stricmp(name.c_str(), "ReEngineer") == 0 || _stricmp(name.c_str(), "ReEngineerEmpty") == 0;
    const bool reverb = !_stricmp(name.c_str(), "ReAudition") || !_stricmp(name.c_str(), "reverberate");
    if (reverb)
    {
        char view[64]{};
        auto length = GetEnvironmentVariableA("RUT_REVERB_VIEW", view, sizeof view);
        if (length >= sizeof view)
            view[0] = 0;
        reaudition_capture_view(view);
    }
    if ((engineer || reverb) && !s.loaded && !fs::exists(root() / "build/catalog.json"))
    {
        // Offscreen rendering can run without the optional Python command catalog.
        s.catalog.Parse(R"({"tools":[]})");
        s.loaded = true;
    }
    if (!s.loaded)
        load(s);
    if (engineer)
    {
        switch_module(s, ui::Module::ReEngineer);
        if (_stricmp(name.c_str(), "ReEngineer") == 0 && !reengineer_capture_sample(s))
            reengineer_capture_data(s, 1);
        return true;
    }
    if (_stricmp(name.c_str(), "Home") == 0)
    {
        s.workspace = s.open = s.focus = true;
        s.page = HomePage;
        return true;
    }
    const bool inspect = _stricmp(name.c_str(), "AtlasInspect") == 0;
    const bool empty = _stricmp(name.c_str(), "AtlasEmpty") == 0;
    const bool interactFlow = _stricmp(name.c_str(), "InteractFlow") == 0;
    for (const auto &entry : kShellModules)
    {
        const char *wanted = inspect || empty ? "Atlas" : interactFlow ? "ReConnect" : name.c_str();
        if (_stricmp(wanted, entry.label) != 0 && _stricmp(wanted, entry.brand) != 0)
            continue;
        if (entry.page == AtlasPage)
        {
            AtlasWorkspace::captureVariant = empty ? 0 : inspect ? 2 : 1;
            AtlasWorkspace::captureRequested = true;
        }
        if (entry.page == RePaintPage)
            camo::capture_sample(s);
        if (entry.page == ReDirectPage)
            skit::capture_sample(s);
        if (entry.page == ReConnectPage)
            interact::capture_sample(s, interactFlow);
        if (entry.page == ReWirePage)
            sqre_ui::capture_sample(s);
        if (entry.page == ReDeployPage || entry.page == RePlugPage)
            redeploy::capture_sample(s);
        if (entry.page == ReLocalizePage)
            reloc_ui::capture_sample(s);
        if (entry.page == ReArmoryPage)
            rearmory::capture_sample(s);
        if (entry.page == EfctEditorPage)
            EfctEditorWorkspace::capture_sample();
        if (entry.page == RuiEditorPage || entry.page == NativeRuiPage)
            rui_capture_sample(s);
        if (entry.page == PackingPage)
            PackingOriginal::capture_sample(s);
        switch_module(s, entry.module);
        if (entry.module == ui::Module::RePort)
            report_capture_open(s, s.page); // reopened lane
        if (entry.page == StudioPage)
            studio_capture_open(s);
        if (entry.page == BuffersPage)
            buffers_capture_open(s);
        if (reverb)
        {
            // Offscreen frames can all finish before the discovery thread gets scheduled.
            // Give it the same bounded window as shader capture, outside the live frame loop.
            reaudition_wait_discovery();
        }
        if (projectCapture)
        {
            wchar_t file[32768]{};
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PROJECT", file, 32768))
                s.projectFile = path_text(fs::path(file), false);
            else
                project_fixture(0, true);
        }
        // Draw ReBuild in this process, bypassing its external window host.
        if (entry.page == MapEditorPage)
        {
            map_editor_process = true;
            map_preview_mode = true;
            map_editor_capture_sample();
        }
        return true;
    }
    return false;
}

void universal_navigation()
{
    auto &s = state();
    poll_closing();
    if (!s.loaded)
        load(s);
    {
        static bool registered = false;
        if (!registered)
        {
            registered = true;
            register_hibernation_services();
            redesign_palette_tabs();
        }
    }
    if (!switch_stress_active)
        hibernate_tour(s);
    set_rebuild_gate(s);
    const bool hibernating = rsr::ui::hibernate::rebuild_active();
    if (!map_preview_mode)
    {
        /* While ReBuild is active: no package, atlas or project polling and no new queued jobs
           (tick only collects). */
        if (!hibernating && PackingOriginal::initialized)
            PackingOriginal::poll();
        if (!hibernating)
            AtlasWorkspace::collect_exports();
        tick(s);
        if (!hibernating)
            project_poll(s);
        if (map_editor_process)
            map_module_tick(s);
    }
    if (map_editor_process)
    {
        const int page = s.workspace ? s.page : -1;
        if (page != MapEditorPage && forward_embedded_navigation(page))
        {
            s.workspace = true;
            s.page = MapEditorPage;
        }
    }
    else if (const auto page = take_embedded_editor_navigation())
        universal_open_page(*page);
    // The map editor owns the compact application menu in its own process.
    if (universal_map_editor_active())
        return;

    /* App shell (ui3 S2): ribbon or pinned tabs, the all-modules grid, Ctrl+1..9. */
    auto *viewport = ImGui::GetMainViewport();
    editorRibbonBottom = viewport->Pos.y;
    shell_shortcuts(s);
    {
        static bool registered = false;
        if (!registered)
        {
            registered = true;
            register_shell_commands();
        }
    }
    poll_home_command(s);
    /* Headless capture hooks: RSR_GUI_CAPTURE_SHELL_TABS shows the tabs switcher (not saved),
       RSR_GUI_CAPTURE_MODULE_GRID opens the grid. */
    static int captureShell = -1;
    if (captureShell < 0)
    {
        captureShell = 0;
        if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0))
        {
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_SHELL_TABS", nullptr, 0))
                s.shellMode = 1;
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_MODULE_GRID", nullptr, 0))
                captureShell = 1;
        }
    }
    if (captureShell > 0 && ++captureShell > 20)
    {
        captureShell = 0;
        s.shellGridRequest = true;
    }
    // Skip the sidebar reservation entirely so embedded editors get the same space as native pages.
    if (!s.shellCollapsed)
        editorRibbonBottom = s.shellMode == 1 ? shell_tabs(s) : shell_ribbon(s);
    if (s.shellGridRequest)
    {
        s.shellGridRequest = false;
        open_module_grid({viewport->Pos.x + viewport->Size.x * .5f, viewport->Pos.y + ImGui::GetFrameHeight() + 8},
                         {.5f, 0});
    }
    module_grid_popup(s);
    // Ribbon and shortcut changes must reach the gate before drawing the new page.
    set_rebuild_gate(s);
    update_embedded_editor_visibility(s.workspace ? s.page : -1);
}

namespace
{
// What RUT could not find on this PC is asked for once, checked and saved: the game folder and Python, nothing else.
void game_folder_prompt(State &s)
{
    static bool asked = false, open = false;
    static std::string wrong;
    const auto game_missing = [] {
        std::error_code ec;
        const auto saved = map::environment_game_folder();
        return saved.empty() || !fs::is_directory(saved, ec);
    };
    static bool game = false;
    if (!asked)
    {
        asked = true;
        game = game_missing();
        open = game || s.python.empty();
        (void)installed_asset_index(); // starts bringing the index of the game files up to date
    }
    game = game && game_missing(); // found or chosen meanwhile, also with the choice in the menu bar
    if (!open)
        return;
    const char *title = "Set up RUT";
    ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {.5f, .5f});
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 30);
        const auto *wanted = target_games::current().game;
        const auto missing = (wanted ? wanted->label + " was not found" : std::string("No Apex Season 3 game was found")) +
                             ". Choose the folder it is installed in. You can change it later in Settings.";
        ImGui::TextUnformatted(game ? missing.c_str() :
                                    "No Python 3.12 or later was found. Choose python.exe. You can change it later in "
                                      "Settings.");
        if (const auto &saved = s.deps["gamePaks"]; game && !saved.empty())
            ImGui::TextDisabled("Current folder: %s", saved.c_str());
        if (!wrong.empty())
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().warn), "%s", wrong.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ui::primary_button(game ? "Choose folder" : "Choose python.exe", ui::Icon::Folder))
            if (auto chosen = pick(game); !chosen.empty())
            {
                wrong.clear();
                if (game && map::rb_entity_game_in_s3(path_utf8(chosen)))
                {
                    universal_save_game_install(std::move(chosen));
                    refresh_installed_asset_index();
                    game = false;
                }
                else if (!game && rsr::python_works(path_utf8(chosen)))
                {
                    s.pythonChoice = s.python = std::move(chosen);
                    settings(s);
                }
                else
                    wrong = (game ? "No Apex Season 3 game is in " : "This is not a working Python 3.12 or later: ") + chosen;
            }
        ImGui::SameLine();
        const bool done = !game && !s.python.empty();
        if (ImGui::Button("Not now") || done)
        {
            wrong.clear();
            if (game && s.python.empty())
                game = false; // Python is the next question
            else
                open = false;
            if (!open)
                ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
/* The log of the jobs below the page of any module: the whole view when opened, else 1 line while a job runs or after
   it failed. The line stands in the status bar, so the page keeps its place; a page without that bar makes room. */
constexpr float kLogGrip = 8;
int job_line_frame = -1; // the frame in which the status bar had it
float job_log_space(State &s, float room)
{
    const float z = ui::met().scale;
    if (s.jobLogOpen)
        return std::floor(room * std::clamp(s.jobLogHeight, .15f, .85f));
    if (job_line_frame == ImGui::GetFrameCount())
        return 0;
    static SteadySpace strip;
    const auto &io = ImGui::GetIO();
    bool button = false;
    for (int i = 0; i < ImGuiMouseButton_COUNT; ++i)
        button |= io.MouseDown[i] || io.MouseReleased[i];
    return strip.take(ui::job_log::news() ? 30 * z : 0, button);
}
void job_log_dock(State &s, float height, float whole)
{
    if (height <= 0)
        return;
    const float z = ui::met().scale;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    if (!s.jobLogOpen)
    {
        s.jobLogOpen = ui::job_log::strip("job-log-strip", height);
        return;
    }
    const float bar = kLogGrip * z;
    ImGui::InvisibleButton("job-log-grip", {w, bar});
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (ImGui::IsItemActive())
        s.jobLogHeight = std::clamp(s.jobLogHeight - ImGui::GetIO().MouseDelta.y / whole, .15f, .85f);
    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + bar}, ui::tok().raised);
    ImGui::SetCursorScreenPos({p.x, p.y + bar});
    const float side = ui::met().icon_button + 12 * z;
    ImGui::BeginChild("job-log-dock", {w - side, height - bar});
    ui::job_log::draw("job-log");
    ImGui::EndChild();
    ImGui::SameLine(0, 6 * z);
    if (ui::icon_button("##close-job-log", ui::Icon::Close, "Close the job log"))
        s.jobLogOpen = false;
}
}
/* Opens and closes the job log on every page. It stands in the status bar, or in the menu bar when that is off. */
void universal_job_log_button()
{
    const bool open = state().jobLogOpen;
    if (ui::icon_button("##job-log", ui::Icon::Log, open ? "Close the job log" : "Open the job log", open))
        ui::palette::run("shell.log");
}
/* The open log below a page that the shell draws itself. Takes its room from the end of the page. */
void universal_job_log_below(ImVec2 min, ImVec2 &size)
{
    auto &s = state();
    if (!s.jobLogOpen)
        return;
    const float whole = size.y, height = job_log_space(s, whole);
    size.y -= height;
    ImGui::SetNextWindowPos({min.x, min.y + size.y});
    ImGui::SetNextWindowSize({size.x, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (ImGui::Begin("##job-log-below", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse))
        job_log_dock(s, height, whole);
    ImGui::End();
    ImGui::PopStyleVar();
}
bool universal_job_status(float height)
{
    auto &s = state();
    if (s.jobLogOpen)
        return false;
    job_line_frame = ImGui::GetFrameCount();
    if (!ui::job_log::news())
        return false;
    ImGui::SetCursorPos({0, 0});
    s.jobLogOpen = ui::job_log::strip("job-log-strip", height);
    return true;
}
void universal_game_folder_prompt()
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    if (!map_preview_mode && !universal_host_hibernating())
        game_folder_prompt(s);
}
void universal_draw(const std::function<void()> &application_settings, ID3D11Device *device)
{
    auto &s = state();
    interact::previewDeviceHud = device;
    ImGuiErrorRecoveryState guiState;
    ImGui::ErrorRecoveryStoreState(&guiState);
    try
    {
        if (!s.loaded)
            load(s);
        if (!map_preview_mode && !universal_host_hibernating())
        {
            source_games::poll();
            redeploy::renew(s);
            if (device)
                AtlasWorkspace::collect(device);
            EfctEditorWorkspace::collect(s);
            universal_follow_game();
            tick(s);
            if (!ui::tutorial::running())
                remember_page_action(s);
            project_poll(s);
        }
        ui::ModuleAccent accent(current_module(s));
        if (universal_map_editor_active())
        {
            push_map_editor_style();
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            /* NoBringToFrontOnFocus: the ReBuild dock host stays behind its floating panel cards (ui1 WP0). */
            const auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                               ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
            if (ImGui::Begin("##map-workspace", nullptr, flags))
            {
                if (s.focus)
                {
                    ImGui::SetWindowFocus();
                    s.focus = false;
                    s.focusFrames = 0;
                }
                if (!s.error.empty())
                    ImGui::OpenPopup("ReBuild could not do that");
                if (ImGui::BeginPopupModal("ReBuild could not do that", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
                {
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 500);
                    ImGui::TextUnformatted(s.error.c_str());
                    ImGui::PopTextWrapPos();
                    if (ImGui::Button("Close"))
                    {
                        s.error.clear();
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                }
                draw_map_editor(device);
            }
            ImGui::End();
            ImGui::PopStyleVar();
            pop_map_editor_style();
            return;
        }
        if (s.focus)
        {
            s.focus = false;
            s.focusFrames = 4;
        }
        if (s.focusFrames > 0)
        {
            --s.focusFrames;
            if (auto *w = ImGui::FindWindowByName("Universal tools"); w && w->DockNode && w->DockNode->TabBar)
                w->DockNode->TabBar->NextSelectedTabId = w->TabId;
            ImGui::SetNextWindowFocus();
        }
        if (!ImGui::Begin("##tool-workspace", nullptr,
                          ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                              ImGuiWindowFlags_NoSavedSettings))
        {
            ImGui::End();
            return;
        }
        auto &groups = s.catalog["tools"];
        if (!s.queuedSelection.empty() && !groups.Empty())
        {
            s.page = 0;
            s.tool = 0;
            s.action = 0;
            for (unsigned i = 0; i < groups[0]["actions"].Size(); ++i)
                if (str(groups[0]["actions"][i], "id") == "inspect")
                    s.action = i;
            s.values["porting/inspect/request"] = s.queuedSelection;
            s.values["porting/port/request"] = s.queuedSelection;
            s.queuedSelection.clear();
        }
        const int page = std::clamp(s.page, int(PortingPage), int(LastWorkspacePage));
        /* Catalog forms (ModelsPage) draw their header, Run action and job row themselves (ui3 M8). */
        const bool showJobControls = false;
        const float logSpace = job_log_space(s, ImGui::GetContentRegionAvail().y);
        ImGui::BeginChild("tool-workspace", {0, showJobControls ? -70.f : -logSpace});
        ImGui::BeginChild("tool-content", {0, 0});
        try
        {
            if (page_drops(page) == Drops::Routed)
                process_conversion_drops(s);
        }
        catch (const std::exception &error)
        {
            s.error = error.what();
        }
        /* ui3 S2 and ui2 S2: no 1.5x page title; each module draws its own area header. */ if (!s.projectNotice
                                                                                                     .empty())
        {
            ui::hint_box(s.projectNotice.c_str(), ui::Tone::Accent, ui::Icon::Info);
            if (ui::link_button("Dismiss##project-handoff"))
                s.projectNotice.clear();
        }
        if (!s.error.empty())
        {
            ui::hint_box(s.error.c_str(), ui::Tone::Err, ui::Icon::Error);
            if (ui::link_button("Dismiss##workspace-error"))
                s.error.clear();
        }
        /* Only catalog forms without their own layout get the shell's prepared sidebar. RePort lanes draw it below
           their lane strip (report_ui); ReMDL, Native RUI, the designers and Buffers use their own layouts. */
        const bool preparedSidebar = manifest_page(s.page) && !report_lane_page(page) && page != StudioPage &&
                                     page != NativeRuiPage && page != ShadersPage && page != MaterialsPage &&
                                     page != BuffersPage;
        if (preparedSidebar)
        {
            /* The prepared sidebar (U-PORT) draws its own chrome. */
            const auto panes = ui::pane_sides(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail(),
                                              {"form.prepared", 350 * ui::met().scale, ui::pane_list_least()}, {},
                                              ui::pane_form_least());
            ImGui::BeginChild("prepared-assets-sidebar", {panes.first, 0}, ImGuiChildFlags_Borders);
            conversion_manifest(s);
            ImGui::EndChild();
            ImGui::SameLine(0, 0);
            ImGui::BeginChild("conversion-main-pane", {0, 0});
        }
        ImGui::BeginChild("form", {0, showJobControls ? -70.f : 0.f}, false);
        switch (page)
        {
        case RePaintPage:
            camo::draw(s);
            break;
        case ReDirectPage:
            skit::draw(s);
            break;
        case ReConnectPage:
            interact::draw(s);
            break;
        case ReWirePage:
            sqre_ui::draw(s);
            break;
        case RePlugPage: // part of ReDeploy
            redeploy::show_plugins();
            s.page = ReDeployPage;
            [[fallthrough]];
        case ReDeployPage:
            redeploy::draw(s);
            break;
        case ModBrowserPage:
            mod_browser::draw(s);
            break;
        case ReLocalizePage:
            reloc_ui::draw(s);
            break;
        case ReArmoryPage:
            rearmory::draw(s);
            break;
        case NativeAnalysisPage:
            native_analysis_workspace_ui(s);
            break;
        case AudioPage:
            reaudition_draw(s);
            break;
        case MapEditorPage:
            if (hibernate_tour_active())
                ImGui::TextDisabled("ReBuild hibernation test: embedded editor not launched");
            else
                map_editor_draw(!switch_stress_active);
            break;
        case ProjectPage:
            project_workspace_ui(s);
            break;
        case AtlasPage: {
            ImGui::BeginChild("atlas-body", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
            const auto room = ImGui::GetContentRegionAvail();
            const float scale = ui::met().scale;
            ImGui::BeginChild("atlas-content", {std::max(room.x, 960 * scale), std::max(room.y, 720 * scale)});
            AtlasWorkspace::draw(device);
            ImGui::EndChild();
            ImGui::EndChild();
            break;
        }
        case EfctEditorPage:
            EfctEditorWorkspace::draw(s, device);
            break;
        case PortingPage:
        case ModelsPage:
        case ReportShadersPage:
        case ReportMaterialsPage:
            report_ui(s);
            break;
        /* ReMDL takes the D3D device once its (State&,ID3D11Device*) overload lands; until then the
           one-argument form. */
        case StudioPage:
            [&](auto &st) {
                if constexpr (requires { studio_tool_layout(st, device); })
                    studio_tool_layout(st, device);
                else
                    studio_tool_layout(st);
            }(s);
            break;
        case ShadersPage:
            shader_designer_ui(s);
            break;
        case MaterialsPage:
            material_designer_ui(s);
            break;
        case BuffersPage:
            material_buffer_ui(s);
            break;
        case PackingPage:
            packing_tool_layout(s);
            break;
        case NativeRuiPage:
        case RuiEditorPage:
            rui_tool_layout(s, device);
            break;
        case HomePage:
            home_page(s);
            break;
        case SettingsPage: {
            /* S3: one searchable Settings page drawn by the shell (imgui_gui.cpp application_settings).
      Paths (Python, RePackage, animation, rmdl, game folder) and the keymap
      live there; this host hands it the universal settings storage and the save routine. */
            static PreferencePathsHost host;
            host.python = &s.pythonChoice;
            host.python_found = &s.python;
            host.backups = &s.keepBackups;
            if (!host.dep)
            {
                host.dep = [](const char *key) {
                    return &state().deps[key];
                };
                host.pick = [](bool folder) {
                    return pick(folder);
                };
                host.save = [] {
                    auto &saved = state();
                    settings(saved);
                    saved.python = path_text(rsr::python_program(path_utf8(saved.pythonChoice)), false);
                    refresh_installed_asset_index(); // the game folder may be another one now
                };
            }
            set_preference_paths_host(&host);
            if (application_settings)
                application_settings();
            set_preference_paths_host(nullptr);
            break;
        }
        }
        ImGui::EndChild();
        if (preparedSidebar)
            ImGui::EndChild();
        ImGui::EndChild();
        ImGui::EndChild();

        job_log_dock(s, logSpace, ImGui::GetWindowHeight());
        ImGui::End();
    }
    catch (const std::exception &e)
    {
        if (switch_stress_active)
            throw;
        ui::recover_after_exception(guiState);
        s.error = e.what();
    }
}
}

