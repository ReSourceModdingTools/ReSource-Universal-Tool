#include "foundation/game_session.hpp"
#include "foundation/core.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <regex>
#include <set>
#include <thread>
#include <windows.h>
#include <tlhelp32.h>

namespace rsr::game
{
namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

std::string lowered(std::string text)
{
    for (auto &c : text)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
std::string text_of(const fs::path &path)
{
    const auto u = path.u8string();
    return {u.begin(), u.end()};
}
std::wstring widened(const std::string &text)
{
    return fs::path(std::u8string(text.begin(), text.end())).wstring();
}
// Text of a log line after the "[date] [time] Native(X):" prefix.
std::string log_text(const std::string &line)
{
    const auto tag = line.find("):");
    return tag == std::string::npos ? line : line.substr(tag + 2);
}
std::set<std::wstring> log_sessions(const fs::path &logs)
{
    std::set<std::wstring> out;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(logs, ec))
        if (entry.is_directory(ec))
            out.insert(entry.path().filename().wstring());
    return out;
}
struct LogReader
{
    fs::path file;
    std::streamoff offset{};
    std::string partial;
    // Complete lines appended since the last call.
    std::vector<std::string> read()
    {
        std::vector<std::string> lines;
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return lines;
        in.seekg(offset);
        std::string chunk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        offset += std::streamoff(chunk.size());
        partial += chunk;
        size_t begin = 0;
        for (size_t end; (end = partial.find('\n', begin)) != std::string::npos; begin = end + 1)
        {
            auto line = partial.substr(begin, end - begin);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(std::move(line));
        }
        partial.erase(0, begin);
        return lines;
    }
};
constexpr std::string_view kLevel = "loading level: '";

struct Windows
{
    DWORD pid;
    int count = 0;
};
// Presses the close button of the game's own windows; false when it has none. The game ignores a bare WM_CLOSE.
bool ask_to_close(DWORD pid)
{
    Windows found{pid};
    EnumWindows(
        [](HWND window, LPARAM parameter) -> BOOL {
            auto &out = *reinterpret_cast<Windows *>(parameter);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == out.pid && IsWindowVisible(window) && PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0))
                ++out.count;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found.count > 0;
}
bool parse(const fs::path &file, rapidjson::Document &out)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return false;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return !out.Parse(text.c_str(), text.size()).HasParseError() && out.IsObject();
}
constexpr const char *kMapKey = "liveGameMap", *kArgumentsKey = "liveGameArguments";
}

std::string vdf_value(const fs::path &file, const std::string &key)
{
    std::ifstream in(file);
    const auto quoted = "\"" + lowered(key) + "\"";
    for (std::string line; std::getline(in, line);)
    {
        const auto at = lowered(line).find(quoted);
        if (at == std::string::npos)
            continue;
        const auto open = line.find('"', at + quoted.size());
        const auto close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close != std::string::npos)
            return line.substr(open + 1, close - open - 1);
    }
    return {};
}

std::vector<InstalledMap> installed_maps(const fs::path &game, const fs::path &mods, std::string &error)
{
    std::map<std::string, InstalledMap> found;
    for (const auto &vpk : map::list_retail_apex_maps_at(game, error))
        found.try_emplace(lowered(vpk.map), InstalledMap{vpk.map, {}});
    std::error_code ec;
    const auto list = mods / "mods.vdf";
    for (const auto &entry : fs::directory_iterator(mods, ec))
    {
        std::error_code skip;
        if (!entry.is_directory(skip))
            continue;
        const auto id = vdf_value(entry.path() / "mod.vdf", "id");
        if (id.empty() || vdf_value(list, id) == "0")
            continue;
        const auto mod = text_of(entry.path().filename());
        std::string none;
        if (fs::is_directory(entry.path() / "vpk", skip))
            for (const auto &vpk : map::list_retail_apex_maps_at(entry.path(), none))
                found.try_emplace(lowered(vpk.map), InstalledMap{vpk.map, mod});
        try
        {
            for (const auto &package : map::read_mod_requirements(entry.path()).files)
                for (const auto &path : package.paths)
                {
                    const auto file = fs::path(std::u8string(path.begin(), path.end()));
                    if (lowered(text_of(file.parent_path())) != "maps" || lowered(text_of(file.extension())) != ".bsp")
                        continue;
                    const auto name = text_of(file.stem());
                    found.try_emplace(lowered(name), InstalledMap{name, mod});
                }
        }
        catch (const std::exception &problem)
        {
            error = problem.what();
        }
        for (const auto &level : fs::directory_iterator(entry.path() / "maps", skip))
            if (lowered(text_of(level.path().extension())) == ".bsp")
            {
                const auto name = text_of(level.path().stem());
                found.try_emplace(lowered(name), InstalledMap{name, mod});
            }
    }
    std::vector<InstalledMap> out;
    for (auto &[key, map] : found)
        out.push_back(std::move(map));
    if (!out.empty())
        error.clear();
    return out;
}

std::string map_arguments(const std::string &configured, const std::string &map)
{
    auto text = configured;
    const std::string key = "{map}";
    for (size_t at = 0; (at = text.find(key, at)) != std::string::npos; at += map.size())
        text.replace(at, key.size(), map);
    static const std::regex level(R"((^|\s)(\+map\s+)("[^"]*"|[^\s+-][^\s]*))", std::regex::icase);
    if (std::regex_search(text, level))
        return std::regex_replace(text, level, "$1$2" + map);
    return text + (text.empty() ? "" : " ") + "+map " + map;
}

Process::~Process()
{
    close();
}
void Process::close()
{
    if (handle)
        CloseHandle(handle);
    handle = nullptr;
    id = 0;
}
bool Process::running() const
{
    return handle && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
}

std::vector<RunningGame> running_games(const fs::path &executable)
{
    std::vector<RunningGame> out;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return out;
    PROCESSENTRY32W entry{sizeof entry};
    const auto name = executable.filename().wstring();
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
    {
        if (_wcsicmp(entry.szExeFile, name.c_str()))
            continue;
        RunningGame game{entry.th32ProcessID, {}};
        if (const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, game.id))
        {
            std::wstring path(32768, L'\0');
            DWORD size = DWORD(path.size());
            if (QueryFullProcessImageNameW(handle, 0, path.data(), &size))
                game.executable = path.substr(0, size);
            CloseHandle(handle);
        }
        out.push_back(std::move(game));
    }
    CloseHandle(snapshot);
    return out;
}

bool find_running(const fs::path &executable, Process &out)
{
    out.close();
    for (const auto &game : running_games(executable))
    {
        std::error_code ec;
        if (game.executable.empty() || !fs::equivalent(game.executable, executable, ec))
            continue;
        out.handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, game.id);
        if (!out.handle)
            continue;
        out.id = game.id;
        return true;
    }
    return false;
}

namespace
{
// A shipped default from foundation/profiles/universal-settings-defaults.json, replaced by the same key in universal-settings.json.
std::string text_setting(const char *key)
{
    std::string value;
    rapidjson::Document defaults, user;
    if (parse(install_root() / "foundation/profiles/universal-settings-defaults.json", defaults) &&
        defaults.HasMember("settings") && defaults["settings"].IsObject() && defaults["settings"].HasMember(key) &&
        defaults["settings"][key].IsObject() && defaults["settings"][key].HasMember("default") &&
        defaults["settings"][key]["default"].IsString())
        value = defaults["settings"][key]["default"].GetString();
    if (parse(rsr::workspace_root() / "universal-settings.json", user) && user.HasMember(key) && user[key].IsString())
        value = user[key].GetString();
    return value;
}
// Puts each -switch or +command (with its values) of options before the configured arguments, unless those set it.
std::string with_options(const std::string &options, const std::string &configured)
{
    std::set<std::string> present;
    std::istringstream own{lowered(configured)};
    for (std::string token; own >> token;)
        present.insert(token);
    std::istringstream all{options};
    std::string out;
    bool keep = false;
    for (std::string token; all >> token;)
    {
        if (token.front() == '-' || token.front() == '+')
            keep = !present.count(lowered(token));
        if (keep)
            out += (out.empty() ? "" : " ") + token;
    }
    if (!configured.empty())
        out += (out.empty() ? "" : " ") + configured;
    return out;
}
} // namespace

bool resolve_launch(const Launch &launch, LaunchSpec &out, std::string &error)
{
    out.executable = launch.root / widened(launch.executable);
    out.directory = launch.root;
    const auto arguments = with_options(text_setting("gameLaunchOptions"), launch.arguments);
    out.arguments = launch.map.empty() ? arguments : map_arguments(arguments, launch.map);
    std::error_code ec;
    if (fs::is_regular_file(out.executable, ec))
        return true;
    error = "Game not found: " + text_of(out.executable);
    return false;
}

std::string running_map(const fs::path &root)
{
    fs::path newest;
    fs::file_time_type at{};
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(root / "platform" / "logs", ec))
    {
        std::error_code skip;
        const auto file = entry.path() / "message.log";
        const auto written = fs::last_write_time(file, skip);
        if (!skip && (newest.empty() || written > at))
        {
            newest = file;
            at = written;
        }
    }
    std::string map;
    LogReader reader{newest};
    if (!newest.empty())
        for (const auto &line : reader.read())
        {
            const auto low = lowered(line);
            const auto from = low.find(kLevel);
            if (from == std::string::npos)
                continue;
            const auto start = from + kLevel.size();
            if (const auto end = low.find('\'', start); end != std::string::npos)
                map = line.substr(start, end - start);
        }
    return map;
}

bool launch_map(const Launch &launch, const std::atomic<bool> &stop,
                const std::function<void(Stage, const std::string &)> &report, Process &process,
                std::string &message)
{
    LaunchSpec spec;
    const bool resolved = resolve_launch(launch, spec, message);
    report(Stage::Checking, text_of(spec.executable));
    if (!resolved)
        return false;
    const auto logs = launch.root / "platform" / "logs";
    const auto before = log_sessions(logs);
    report(Stage::Starting, launch.executable + " " + spec.arguments);
    std::wstring command = L"\"" + spec.executable.wstring() + L"\" " + widened(spec.arguments);
    STARTUPINFOW si{sizeof si};
    if (launch.background)
    {
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNOACTIVATE;
        LockSetForegroundWindow(LSFW_LOCK); // Windows lifts it as soon as the user switches windows
    }
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, spec.directory.c_str(), &si, &pi))
    {
        const auto error = GetLastError();
        if (launch.background)
            LockSetForegroundWindow(LSFW_UNLOCK);
        message = "Cannot start the game (Windows error " + std::to_string(error) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    process.close();
    process.handle = pi.hProcess;
    process.id = pi.dwProcessId;
    const auto key = lowered(launch.map);
    const auto level = std::string(kLevel) + key + "'";
    const auto bsp = "client_" + key + ".bsp";
    const auto scripts = "scripts/levels/" + key + ".rson";
    std::map<std::wstring, LogReader> readers;
    bool loading = false, decided = false, ok = false;
    std::string problem;
    while (!decided)
    {
        const bool exited = WaitForSingleObject(process.handle, 250) == WAIT_OBJECT_0;
        for (const auto &name : log_sessions(logs))
            if (!before.count(name) && !readers.count(name))
                readers[name].file = logs / name / "message.log";
        std::string last;
        for (auto &[name, reader] : readers)
            for (const auto &line : reader.read())
            {
                const auto text = log_text(line);
                const auto low = lowered(text);
                const bool mounted = low.find("mounted vpk file") != std::string::npos &&
                                     low.find("unmounted") == std::string::npos && low.find(bsp) != std::string::npos;
                if (text.find_first_not_of(" \t+-") != std::string::npos)
                    last = text;
                if (low.find(level) != std::string::npos)
                {
                    loading = true;
                    report(Stage::Loading, launch.map);
                }
                else if (loading && (mounted || low.find(scripts) != std::string::npos))
                    decided = ok = true;
                else if (low.find("host_error") != std::string::npos ||
                         (low.find(key) != std::string::npos && low.find("fail") != std::string::npos))
                {
                    problem = text;
                    decided = true;
                }
                if (decided)
                    break;
            }
        if (decided)
            break;
        if (!last.empty())
            report(loading ? Stage::Loading : Stage::Starting, last);
        if (exited)
        {
            DWORD code = 0;
            GetExitCodeProcess(process.handle, &code);
            char hex[16];
            std::snprintf(hex, sizeof hex, "0x%08lX", static_cast<unsigned long>(code));
            problem = (loading ? "The game closed while loading " : "The game closed before loading ") + launch.map +
                      (code ? std::string(" (exit code ") + hex + ")" : std::string());
            break;
        }
        if (stop.load(std::memory_order_acquire))
        {
            problem = "Stopped waiting for the game";
            break;
        }
    }
    if (launch.background)
        LockSetForegroundWindow(LSFW_UNLOCK);
    message = ok ? "The game is loading " + launch.map : problem;
    return ok;
}

LiveSettings load_live_settings()
{
    LiveSettings out;
    out.map = text_setting(kMapKey);
    out.arguments = text_setting(kArgumentsKey);
    return out;
}
void save_live_settings(const LiveSettings &settings)
{
    const auto file = rsr::workspace_root() / "universal-settings.json";
    std::scoped_lock lock(user_settings_mutex);
    rapidjson::Document user;
    std::error_code ec;
    if (!parse(file, user))
    {
        if (fs::exists(file, ec))
            return; // never replace a file that cannot be read
        user.SetObject();
    }
    auto &alloc = user.GetAllocator();
    for (const auto &[key, value] : {std::pair{kMapKey, &settings.map}, std::pair{kArgumentsKey, &settings.arguments}})
    {
        user.RemoveMember(key);
        user.AddMember(rapidjson::Value(key, alloc), rapidjson::Value(value->c_str(), alloc), alloc);
    }
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    user.Accept(writer);
    const auto part = fs::path(file.wstring() + L".part");
    {
        std::ofstream out(part, std::ios::binary);
        out.write(buffer.GetString(), std::streamsize(buffer.GetSize()));
        if (!out)
            return;
    }
    fs::rename(part, file, ec);
}

struct Session::Impl
{
    std::mutex m;
    Status now;                       // guarded by m
    std::vector<Clock::time_point> at; // start of each step, guarded by m
    std::atomic<bool> stop{false};
    std::atomic<bool> done{true};
    std::thread worker;
    Process game; // the worker's while it runs, the UI thread's after
    Process kept; // a game RUT started and let go of, so RUT can still close it after attaching again
    void release()
    {
        if (now.ours && game.running())
        {
            kept.close();
            std::swap(kept.handle, game.handle);
            std::swap(kept.id, game.id);
        }
        game.close();
    }

    void step(const char *name, std::string detail)
    {
        std::scoped_lock lock(m);
        if (now.steps.empty() || now.steps.back().name != name)
        {
            finish();
            now.steps.push_back({name, {}, 0, true, false});
            at.push_back(Clock::now());
        }
        now.steps.back().detail = std::move(detail);
    }
    void finish() // with m held
    {
        if (now.steps.empty() || !now.steps.back().active)
            return;
        now.steps.back().seconds = std::chrono::duration<double>(Clock::now() - at.back()).count();
        now.steps.back().active = false;
    }
    void end(bool ok, std::string message)
    {
        std::scoped_lock lock(m);
        finish();
        now.state = ok ? State::Running : State::Failed;
        if (!ok && !now.steps.empty())
            now.steps.back().failed = true;
        now.message = std::move(message);
    }
    void run(Launch launch)
    {
        const auto exe = launch.root / widened(launch.executable);
        step("Checking paths", text_of(exe));
        if (find_running(exe, game))
        {
            const auto map = running_map(launch.root);
            const bool started = kept.running() && kept.id == game.id;
            if (started)
            {
                std::swap(kept.handle, game.handle);
                kept.close();
            }
            step("Found it running", "Process " + std::to_string(game.id));
            {
                std::scoped_lock lock(m);
                now.pid = game.id;
                now.map = map;
                now.ours = started;
            }
            end(true, map.empty() ? "The game is open with no map loaded" : "The game is open on " + map);
            return;
        }
        std::string message;
        const bool ok = launch_map(
            launch, stop,
            [&](Stage stage, const std::string &detail) {
                step(stage == Stage::Checking   ? "Checking paths"
                     : stage == Stage::Starting ? "Starting the game"
                                                : "Loading the map",
                     detail);
                std::scoped_lock lock(m);
                now.pid = game.id;
                now.ours = game.handle != nullptr;
            },
            game, message);
        const bool cancelled = stop.load(std::memory_order_acquire);
        if (cancelled && game.running())
        {
            // A game that is still loading does not answer a request to close, and has nothing to save yet.
            TerminateProcess(game.handle, 0);
        }
        end(ok && !cancelled, cancelled ? "Cancelled" : message);
    }
    void join()
    {
        if (worker.joinable())
            worker.join();
    }
};
Session::Session() : impl(std::make_unique<Impl>()) {}
Session::~Session()
{
    impl->stop.store(true, std::memory_order_release);
    impl->join();
}
void Session::start(Launch launch)
{
    if (!impl->done.load(std::memory_order_acquire))
        return;
    impl->join();
    impl->release();
    impl->stop.store(false, std::memory_order_release);
    impl->done.store(false, std::memory_order_release);
    {
        std::scoped_lock lock(impl->m);
        impl->now = {};
        impl->at.clear();
        impl->now.state = State::Working;
        impl->now.map = launch.map;
        impl->now.executable = launch.root / widened(launch.executable);
    }
    impl->worker = std::thread([this, launch = std::move(launch)]() mutable {
        try
        {
            impl->run(std::move(launch));
        }
        catch (const std::exception &cause)
        {
            impl->end(false, cause.what());
        }
        impl->done.store(true, std::memory_order_release);
    });
}
void Session::cancel()
{
    impl->stop.store(true, std::memory_order_release);
}
void Session::close_game()
{
    if (!impl->done.load(std::memory_order_acquire) || !impl->game.running())
        return;
    std::scoped_lock lock(impl->m);
    if (!impl->now.ours)
        return;
    // CreateProcess gave this handle the right to end the game; it is only used on the game RUT started.
    if (impl->now.closing || !ask_to_close(impl->game.id))
        TerminateProcess(impl->game.handle, 0);
    impl->now.closing = true;
}
void Session::forget()
{
    if (!impl->done.load(std::memory_order_acquire))
        return;
    impl->join();
    impl->release();
    std::scoped_lock lock(impl->m);
    impl->now = {};
    impl->at.clear();
}
Session::Status Session::status()
{
    const bool settled = impl->done.load(std::memory_order_acquire);
    if (settled && impl->game.handle && !impl->game.running())
    {
        impl->join();
        impl->game.close();
        std::scoped_lock lock(impl->m);
        if (impl->now.state == State::Running)
        {
            impl->now.state = State::Idle;
            impl->now.message = "The game closed";
        }
        impl->now.closing = false;
        impl->now.pid = 0;
    }
    std::scoped_lock lock(impl->m);
    auto out = impl->now;
    if (!out.steps.empty() && out.steps.back().active)
        out.steps.back().seconds = std::chrono::duration<double>(Clock::now() - impl->at.back()).count();
    return out;
}
}
