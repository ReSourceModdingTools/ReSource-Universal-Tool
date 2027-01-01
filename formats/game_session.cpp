#include "foundation/game_session.hpp"
#include "foundation/core.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/spawn.hpp"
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
// Complete lines appended to a file since the last call.
std::vector<std::string> new_lines(const fs::path &file, std::streamoff &offset, std::string &partial)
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
    std::streamoff offset = 0;
    std::string partial;
    if (!newest.empty())
        for (const auto &line : new_lines(newest, offset, partial))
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

namespace
{
// A word of a command line, as the C runtime of the started program splits it.
std::wstring quoted(const std::wstring &word)
{
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const auto c : word)
    {
        if (c == L'"')
            out.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    out.append(slashes, L'\\');
    return out + L"\"";
}
const rapidjson::Value *member(const rapidjson::Value &from, const char *key)
{
    const auto at = from.FindMember(key);
    return at == from.MemberEnd() || at->value.IsNull() ? nullptr : &at->value;
}
std::string text_member(const rapidjson::Value &from, const char *key)
{
    const auto *value = member(from, key);
    return value && value->IsString() ? std::string(value->GetString(), value->GetStringLength()) : std::string();
}
Notice notice_of(const std::string &line)
{
    Notice out;
    rapidjson::Document row;
    if (row.Parse(line.c_str(), line.size()).HasParseError() || !row.IsObject())
    {
        out.text = out.detail = line; // the reason why the worker could not start the game
        return out;
    }
    out.detail = text_member(row, "told");
    out.text = out.detail.substr(0, out.detail.find('\n'));
    const auto level = text_member(row, "level");
    if (const auto *started = member(row, "started"); started && started->IsObject())
    {
        const auto *id = member(*started, "pid");
        out.kind = Notice::Kind::Started;
        out.id = id && id->IsUint() ? id->GetUint() : 0;
        out.text = text_member(*started, "command");
    }
    else if (member(row, "end"))
    {
        const auto *passed = member(row, "passed"), *ended = member(row, "ended");
        const auto *crash = ended && ended->IsObject() ? member(*ended, "crash") : nullptr;
        out.kind = Notice::Kind::Ended;
        out.passed = passed && passed->IsTrue();
        out.text = crash && !crash->IsFalse() ? "The game crashed"
                   : out.passed               ? "The game has ended without script errors"
                                              : "The game has ended";
    }
    else if (const auto *compile = member(row, "compile"); compile || member(row, "times"))
    {
        out.kind = member(row, "expected") ? Notice::Kind::Other : Notice::Kind::Problem;
        out.text = (compile && compile->IsTrue() ? "Compile error, " : "Script error, ") + text_member(row, "side") + ": " +
                   text_member(row, "message");
    }
    else if (const auto *without = member(row, "without"); without && without->IsArray())
        out.kind = without->Empty() ? Notice::Kind::Other : Notice::Kind::Problem;
    else if (level == "loading")
        out.kind = Notice::Kind::Loading;
    else if (level == "playable")
        out.kind = Notice::Kind::Playable;
    return out;
}
} // namespace

Follower::~Follower()
{
    close();
}
void Follower::close()
{
    const bool over = worker && !running();
    if (worker)
        CloseHandle(worker);
    worker = nullptr;
    std::error_code ignored;
    if (over)
        fs::remove(file, ignored);
}
bool Follower::running() const
{
    return worker && WaitForSingleObject(worker, 0) == WAIT_TIMEOUT;
}
bool Follower::start(const Launch &launch, std::string &error)
{
    close();
    const auto python = python_program(widened(launch.python));
    if (python.empty())
    {
        error = python_missing_text();
        return false;
    }
    const auto folder = cache_folder("live-game");
    std::error_code ignored;
    for (const auto &old : fs::directory_iterator(folder, ignored))
        fs::remove(old.path(), ignored); // Windows keeps the one of a follower that still runs
    file = folder / (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".jsonl");
    offset = 0;
    partial.clear();
    std::wstring own(32768, L'\0');
    own.resize(GetModuleFileNameW(nullptr, own.data(), DWORD(own.size())));
    std::vector<std::wstring> words{python.wstring(), L"-B", L"-u", script_path(L"universal_worker.py").wstring(),
                                    L"--host", own, L"runtime-diagnostics", L"start", L"--follow", L"--json",
                                    L"--holder", L"RUT", L"--game-root", launch.root.wstring(),
                                    L"--executable", widened(launch.executable), L"--map", widened(launch.map),
                                    L"--only-arguments=" + widened(launch.arguments)};
    if (launch.background)
        words.push_back(L"--background");
    std::wstring command;
    for (const auto &word : words)
        command += (command.empty() ? L"" : L" ") + quoted(word);
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    const auto out = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE)
    {
        error = "Cannot write " + text_of(file) + " (Windows error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi{};
    const bool started = spawn_process(nullptr, command.data(), CREATE_NO_WINDOW, install_root().c_str(), si, pi);
    const auto code = GetLastError();
    CloseHandle(out);
    if (!started)
    {
        error = "Cannot start Python (Windows error " + std::to_string(code) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    worker = pi.hProcess;
    return true;
}
std::vector<Notice> Follower::read()
{
    std::vector<Notice> out;
    for (const auto &line : new_lines(file, offset, partial))
        if (!line.empty())
            out.push_back(notice_of(line));
    return out;
}

bool launch_map(const Launch &launch, const std::atomic<bool> &stop,
                const std::function<void(Stage, const Notice &)> &report, Process &process, Follower &follower,
                std::string &message)
{
    LaunchSpec spec;
    const bool resolved = resolve_launch(launch, spec, message);
    report(Stage::Checking, {Notice::Kind::Other, text_of(spec.executable), {}});
    if (!resolved)
        return false;
    if (launch.background)
        LockSetForegroundWindow(LSFW_LOCK); // Windows lifts it as soon as the user switches windows
    auto stage = Stage::Starting;
    bool ok = false, started = false, over = !follower.start(launch, message);
    while (!ok && !over)
    {
        const bool last = !follower.running(); // before reading, so nothing it wrote is missed
        for (const auto &notice : follower.read())
        {
            if (notice.kind == Notice::Kind::Started)
            {
                started = true;
                process.close();
                process.handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, notice.id);
                process.id = process.handle ? notice.id : 0;
            }
            else if (notice.kind == Notice::Kind::Loading)
                stage = Stage::Loading;
            ok = ok || notice.kind == Notice::Kind::Playable;
            // The reason stays when the game ends after it.
            if (notice.kind == Notice::Kind::Problem ||
                (message.empty() && (notice.kind == Notice::Kind::Ended || (!started && notice.kind == Notice::Kind::Other))))
                message = notice.text;
            over = over || notice.kind == Notice::Kind::Ended;
            report(stage, notice);
        }
        over = over || last;
        // Before the game has its process there is nothing yet that could be closed.
        if (!ok && !over && started && stop.load(std::memory_order_acquire))
        {
            message = "Stopped waiting for the game";
            break;
        }
        if (!ok && !over)
            Sleep(100);
    }
    if (launch.background)
        LockSetForegroundWindow(LSFW_UNLOCK);
    if (ok)
        message = launch.map + " can be played";
    else if (message.empty())
        message = "The game ended before " + launch.map + " could be played";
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
    Follower follower; // the worker's while it runs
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
            [&](Stage stage, const Notice &notice) {
                step(stage == Stage::Checking   ? "Checking paths"
                     : stage == Stage::Starting ? "Starting the game"
                                                : "Loading the map",
                     notice.text);
                std::scoped_lock lock(m);
                now.pid = game.id;
                now.ours = game.handle != nullptr;
            },
            game, follower, message);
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
