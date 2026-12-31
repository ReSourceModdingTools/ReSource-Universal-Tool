// The process behind `ui-drive`: reads the script, runs RUT on a desktop of its own with a workspace of its own, hands it
// 1 step at a time and writes the report. Steps about files, jobs and starting or closing RUT are done here.
#include "engine/ui_drive_internal.hpp"
#include "formats/scratch.hpp"
#include "foundation/core.hpp"
#include "foundation/job_log.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/universal.hpp"
#include <rapidjson/prettywriter.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

namespace rsr::ui_drive
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

struct Handle
{
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE value) : h(value == INVALID_HANDLE_VALUE ? nullptr : value) {}
    Handle(Handle &&o) noexcept : h(std::exchange(o.h, nullptr)) {}
    Handle &operator=(Handle &&o) noexcept
    {
        std::swap(h, o.h);
        return *this;
    }
    ~Handle()
    {
        if (h)
            CloseHandle(h);
    }
    explicit operator bool() const { return h != nullptr; }
};
std::string windows_error(const char *what)
{
    const DWORD code = GetLastError();
    wchar_t text[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, text, 512, nullptr);
    std::string reason = narrow(text);
    while (!reason.empty() && (reason.back() == '\n' || reason.back() == '\r'))
        reason.pop_back();
    return std::string(what) + ": " + reason + " (" + std::to_string(code) + ")";
}
std::string shown(const fs::path &p)
{
    return narrow(p.generic_wstring());
}
std::string read_text(const fs::path &p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    return all.str();
}
void quote(std::wstring &line, const std::wstring &arg)
{
    line += line.empty() ? L"\"" : L" \"";
    std::size_t slashes = 0;
    for (const wchar_t c : arg)
    {
        if (c == L'"')
            line.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        line += c;
    }
    line.append(slashes, L'\\');
    line += L'"';
}

// ============================================================================================ files by pattern
// * and ? stay inside 1 folder, ** crosses folders. No difference between small and capital letters, as in Windows.
bool fits(const wchar_t *pattern, const wchar_t *text)
{
    for (; *pattern; ++pattern, ++text)
    {
        if (*pattern == L'*')
        {
            const bool deep = pattern[1] == L'*';
            const wchar_t *rest = pattern + (deep ? 2 : 1);
            if (deep && *rest == L'/' && fits(rest + 1, text))
                return true;
            for (const wchar_t *at = text;; ++at)
            {
                if (fits(rest, at))
                    return true;
                if (!*at || (!deep && *at == L'/'))
                    return false;
            }
        }
        if (!*text || (*pattern == L'?' ? *text == L'/' : towlower(*pattern) != towlower(*text)))
            return false;
    }
    return !*text;
}
struct Found
{
    fs::path path;
    std::uintmax_t bytes = 0;
    fs::file_time_type written;
};
std::vector<Found> files_like(const std::string &pattern)
{
    const std::wstring all = fs::path(wide(pattern)).generic_wstring();
    fs::path base(all);
    while (base.generic_wstring().find_first_of(L"*?") != std::wstring::npos)
        base = base.parent_path();
    std::vector<Found> out;
    std::error_code ec;
    const auto take = [&](const fs::directory_entry &e) {
        std::error_code bad;
        out.push_back({e.path(), e.is_regular_file(bad) ? e.file_size(bad) : 0, e.last_write_time(bad)});
    };
    if (base == fs::path(all))
    {
        if (fs::exists(base, ec))
            take(fs::directory_entry(base, ec));
        return out;
    }
    const bool deep = all.find(L"**") != std::wstring::npos;
    const auto levels = std::count(all.begin() + std::ptrdiff_t(base.generic_wstring().size()), all.end(), L'/') - 1;
    for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        std::error_code bad;
        if (!deep && it.depth() >= levels)
            it.disable_recursion_pending();
        if (it->is_regular_file(bad) && fits(all.c_str(), it->path().generic_wstring().c_str()))
            take(*it);
    }
    std::sort(out.begin(), out.end(), [](const Found &a, const Found &b) { return a.path < b.path; });
    return out;
}

// ============================================================================================ the run
struct Job
{
    std::string id, tool, title, state, error, last, log;
    double done = 0, total = 0, failed = 0;
    bool live() const { return state == "running" || state == "still"; }
};
class Run
{
  public:
    fs::path script_path, out, workspace, exe;
    std::map<std::string, std::string> variables;
    Json report;
    bool quiet = false;

    Run() { report.SetObject(); }
    ~Run() { stop(); }

    int go(Json script)
    {
        const auto *steps = member(script, "steps");
        if (!steps || !steps->IsArray())
            throw Fail("the script has no \"steps\"");
        if (const auto *vars = member(script, "vars"))
            for (const auto &v : vars->GetObject())
                variables.try_emplace(v.name.GetString(), text_of(v.value));
        keep_going = bool_at(script, "keep_going", false);
        if (const auto *s = member(script, "size"))
            size.CopyFrom(*s, size.GetAllocator());
        fs::create_directories(out / "pictures");
        fs::create_directories(workspace);
        begun = fs::file_time_type::clock::now();
        put(report, "schema", "rut.ui_drive.report.v1", report);
        put(report, "script", shown(script_path), report);
        put(report, "about", text_at(script, "about"), report);
        put(report, "workspace", shown(workspace), report);
        put(report, "passed", Value(false), report);
        put(report, "steps", Value(rapidjson::kArrayType), report);
        bool passed = true;
        int n = 0;
        if (bool_at(script, "start", true))
        {
            Json first;
            first.SetObject();
            put(first, "open", Value(true), first);
            passed = one(0, first);
        }
        if (passed)
            for (const auto &s : steps->GetArray())
            {
                passed = one(++n, s) && passed;
                if (!passed && !keep_going)
                    break;
            }
        stop();
        report["passed"].SetBool(passed);
        Value list(rapidjson::kArrayType);
        for (const auto &j : jobs())
            list.PushBack(job_json(j, 0, report), report.GetAllocator());
        put(report, "jobs", std::move(list), report);
        put(report, "steps_in_script", Value(steps->Size()), report);
        write_report();
        say(std::string(passed ? "PASSED" : "FAILED") + "  " + shown(out / "report.json"));
        return passed ? 0 : 1;
    }

  private:
    struct Line
    {
        Handle pipe, client; // client: the process at the other end
        bool connected = false;
        std::string rest;
    };
    Line lines[2]; // shell, editor
    std::wstring pipe_base;
    Handle process, group;
    HDESK desktop = nullptr;
    Json size;
    bool keep_going = false;
    fs::file_time_type begun;
    std::set<std::string> used_jobs;
    int starts = 0;

    void say(const std::string &text) const
    {
        if (!quiet)
            std::cout << text << std::endl;
    }
    void write_report() const
    {
        rapidjson::StringBuffer b;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
        w.SetIndent(' ', 1);
        w.SetFormatOptions(rapidjson::kFormatSingleLineArray);
        report.Accept(w);
        std::ofstream(out / "report.json", std::ios::binary).write(b.GetString(), std::streamsize(b.GetSize()));
    }
    std::string filled(const std::string &text)
    {
        std::string result;
        for (std::size_t at = 0;;)
        {
            const auto start = text.find("${", at), end = start == std::string::npos ? start : text.find('}', start);
            result.append(text, at, start == std::string::npos || end == std::string::npos ? start : start - at);
            if (start == std::string::npos || end == std::string::npos)
                return end == start ? result : throw Fail("a ${ has no }: " + text);
            const auto name = text.substr(start + 2, end - start - 2);
            if (name == "game" && !variables.contains(name))
            {
                universal_find_game_install();
                if (const auto folder = map::environment_game_folder(); !folder.empty())
                    variables[name] = shown(folder);
            }
            const auto it = variables.find(name);
            if (it == variables.end())
                throw Fail("the variable '" + name + "' is not set; give it with --set " + name + "=...");
            result += it->second;
            at = end + 1;
        }
    }
    void fill(Value &v, Json &d)
    {
        if (v.IsString())
            v = json_text(filled(text_of(v)), d);
        else if (v.IsArray())
            for (auto &e : v.GetArray())
                fill(e, d);
        else if (v.IsObject())
            for (auto &m : v.GetObject())
                fill(m.value, d);
    }

    // ---------------------------------------------------------------------------------------- 1 step
    static bool is_mine(const Value &v)
    {
        return member(v, "job") || member(v, "file") || member(v, "no_file") || member(v, "closed");
    }
    bool one(int n, const Value &source)
    {
        const auto from = Clock::now();
        Json step, result;
        result.SetObject();
        std::string error, action = "step", picture;
        bool with_picture = false;
        try
        {
            if (!source.IsObject())
                throw Fail("a step is a JSON object");
            step.CopyFrom(source, step.GetAllocator());
            static const std::set<std::string> options{"name", "timeout", "picture", "in", "fails", "button", "holding",
                                                       "times", "for", "about", "exit", "contains", "log"};
            std::vector<std::string> actions;
            for (const auto &m : step.GetObject())
                if (!options.contains(m.name.GetString()))
                    actions.push_back(m.name.GetString());
            if (actions.size() > 1)
                throw Fail("1 step does 1 thing; this one has " + actions[0] + " and " + actions[1]);
            if (const auto *p = member(step, "picture"))
            {
                with_picture = !p->IsBool() || p->GetBool();
                picture = text_of(*p);
            }
            action = !actions.empty() ? actions.front() : with_picture ? "picture" : throw Fail("the step does nothing");
            fill(step, step);
            if (const auto where = text_at(step, "in"); !where.empty() && where != "editor")
                throw Fail("\"in\" next to a step is \"editor\", the editor's own window; to look inside a panel, use \"within\" in "
                           "the widget");
            step.RemoveMember("picture");
            if (!member(step, "timeout"))
                put(step, "timeout", Value(action == "wait" || action == "open" || action == "close" ? 60. : action == "expect" ? 2. : action == "run" || action == "find" ? 600. : 5.), step);
            if (action != "picture")
                act(action, step, result);
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
        const std::string expected = member(step, "fails") ? text_at(step, "fails") : "";
        const bool passed = member(step, "fails") ? !error.empty() && error.find(expected) != std::string::npos
                                                  : error.empty();
        std::string trouble = passed ? "" : error.empty() ? "the step worked, but should fail with: " + expected : error;
        std::string file;
        if ((with_picture || !passed) && process && alive())
        {
            char number[16];
            std::snprintf(number, sizeof number, "%03d-", n);
            std::string name = picture.empty() ? action : picture;
            for (char &c : name)
                if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
                    c = '_';
            const fs::path place = out / "pictures" / wide(number + name + ".png");
            Json shot, reply;
            shot.SetObject();
            put(shot, "picture", narrow(place.wstring()), shot);
            put(shot, "timeout", Value(5), shot);
            try
            {
                talk(text_at(step, "in") == "editor", shot, reply, 5);
                if (const auto why = text_at(reply, "error"); !why.empty())
                    throw Fail(why);
                file = shown(fs::relative(place, out));
            }
            catch (const std::exception &e)
            {
                if (passed && action == "picture")
                    trouble = e.what();
                else
                    put(result, "no_picture", e.what(), result);
            }
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count();
        const bool good = trouble.empty();
        const std::string name = text_at(step, "name", text_at(source, "name"));
        Value row(rapidjson::kObjectType);
        put(row, "n", Value(n), report);
        if (!name.empty())
            put(row, "name", name, report);
        Value does(rapidjson::kObjectType);
        if (step.IsObject())
            does.CopyFrom(step, report.GetAllocator());
        put(row, "step", std::move(does), report);
        put(row, "passed", Value(good), report);
        put(row, "ms", Value(std::int64_t(ms)), report);
        if (!trouble.empty())
            put(row, "error", trouble, report);
        else if (!error.empty())
            put(row, "failed_as_expected", error, report);
        if (!file.empty())
            put(row, "picture", file, report);
        if (result.IsObject() && result.MemberCount())
        {
            result.RemoveMember("error");
            if (good && !error.empty())
                result.RemoveMember("screen");
            Value copy;
            copy.CopyFrom(result, report.GetAllocator());
            put(row, "result", std::move(copy), report);
        }
        report["steps"].PushBack(row, report.GetAllocator());
        write_report();
        std::string what = name;
        if (what.empty())
        {
            const auto *v = member(step, action.c_str());
            what = action + (v ? " " + json_line(*v) : "");
        }
        say((good ? "ok    " : "FAIL  ") + std::to_string(n) + "  " + what + "  " + std::to_string(ms) + " ms" +
            (good ? "" : "\n      " + trouble));
        return good;
    }
    void act(const std::string &action, Json &step, Json &result)
    {
        const double timeout = number_at(step, "timeout", 5);
        const Value &v = step[action.c_str()];
        if (action == "open")
            start(v, timeout);
        else if (action == "close")
            close(timeout, result);
        else if (action == "kill")
        {
            if (!process || !alive())
                throw Fail("RUT is not running");
            stop();
        }
        else if (action == "set")
            for (const auto &m : v.GetObject())
                variables[m.name.GetString()] = text_of(m.value);
        else if (action == "find")
            find(v, timeout, result);
        else if (action == "copy")
            copy(v, result);
        else if (action == "run")
            run(step, v, timeout, result);
        else if (action == "jobs")
        {
            Value list(rapidjson::kArrayType);
            for (const auto &j : jobs())
                if (job_fits(v, j))
                    list.PushBack(job_json(j, int(number_at(v, "log", 0)), result), result.GetAllocator());
            put(result, "jobs", std::move(list), result);
        }
        else if ((action == "wait" || action == "expect") && is_mine(v))
            wait(v, timeout, result);
        else if (action == "wait" && v.IsNumber())
            std::this_thread::sleep_for(std::chrono::milliseconds(std::int64_t(v.GetDouble() * 1000)));
        else
        {
            if (!process || !alive())
                throw Fail(process ? ended() : "RUT is not running");
            try
            {
                talk(text_at(step, "in") == "editor", step, result, timeout);
            }
            catch (const Fail &)
            {
                // "Save before closing?" Yes: RUT ends before it can tell that the answer arrived. The editor is a
                // process of its own and ends first; RUT follows when it has seen that.
                DWORD code = 1;
                if (action != "answer")
                    throw;
                if (alive())
                {
                    const HANDLE window = lines[text_at(step, "in") == "editor"].client.h;
                    if (!window || WaitForSingleObject(window, 10000) != WAIT_OBJECT_0 ||
                        !GetExitCodeProcess(window, &code) || code)
                        throw;
                    return;
                }
                if (!GetExitCodeProcess(process.h, &code) || code)
                    throw;
                gone();
                return;
            }
            if (const auto error = text_at(result, "error"); !error.empty())
                throw Fail(error);
        }
    }

    // ---------------------------------------------------------------------------------------- RUT itself
    bool alive() const { return process && WaitForSingleObject(process.h, 0) == WAIT_TIMEOUT; }
    std::string ended() const
    {
        DWORD code = 0;
        GetExitCodeProcess(process.h, &code);
        char hex[32];
        std::snprintf(hex, sizeof hex, " (0x%08lX)", code);
        return "RUT ended with code " + std::to_string(code) + (code > 255 ? hex : "") + (code ? ": it crashed" : "") +
               (code && fs::exists(workspace / "crash.txt") ? "\n" + read_text(workspace / "crash.txt") : "");
    }
    Handle start_process(const std::vector<std::wstring> &args, HANDLE output)
    {
        std::wstring line;
        quote(line, exe.wstring());
        for (const auto &a : args)
            quote(line, a);
        std::wstring name = L"RUT-drive-" + std::to_wstring(GetCurrentProcessId());
        if (!desktop)
            desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desktop)
            throw Fail(windows_error("cannot make a desktop for RUT"));
        if (!group)
        {
            group = Handle(CreateJobObjectW(nullptr, nullptr));
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!group || !SetInformationJobObject(group.h, JobObjectExtendedLimitInformation, &limits, sizeof limits))
                throw Fail(windows_error("cannot group RUT's processes"));
        }
        STARTUPINFOW si{sizeof si};
        si.lpDesktop = name.data();
        if (output)
        {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = si.hStdError = output;
        }
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, output != nullptr,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, script_path.parent_path().c_str(), &si, &pi))
            throw Fail(windows_error("cannot start RUT"));
        Handle thread(pi.hThread), made(pi.hProcess);
        if (!AssignProcessToJobObject(group.h, made.h))
        {
            TerminateProcess(made.h, 1);
            throw Fail(windows_error("cannot group RUT's processes"));
        }
        ResumeThread(thread.h);
        return made;
    }
    void start(const Value &v, double timeout)
    {
        if (process && alive())
            throw Fail("RUT is already open");
        std::error_code ec;
        fs::remove(workspace / "crash.txt", ec);
        pipe_base = L"rut-ui-drive-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++starts);
        for (int i = 0; i < 2; ++i)
        {
            lines[i] = {};
            lines[i].pipe = Handle(CreateNamedPipeW(
                pipe_name(pipe_base, i == 1).c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0,
                nullptr));
            if (!lines[i].pipe)
                throw Fail(windows_error("cannot make the line to RUT"));
        }
        std::vector<std::wstring> args{L"gui", L"--settings", (workspace / "resource-universal.ini").wstring()};
        if (const auto *files = v.IsObject() ? member(v, "files") : nullptr)
        {
            if (files->IsArray())
                for (const auto &f : files->GetArray())
                    args.push_back(wide(text_of(f)));
            else
                args.push_back(wide(text_of(*files)));
        }
        SetEnvironmentVariableW(kPipeVariable, pipe_base.c_str());
        process = start_process(args, nullptr);
        SetEnvironmentVariableW(kPipeVariable, nullptr);
        Json ready, reply;
        ready.SetObject();
        put(ready, "ready", Value(true), ready);
        put(ready, "timeout", Value(timeout), ready);
        talk(false, ready, reply, timeout);
        if (const auto error = text_at(reply, "error"); !error.empty())
            throw Fail(error);
        if (size.IsArray())
        {
            Json resize, done;
            resize.SetObject();
            put(resize, "size", Value(size, resize.GetAllocator()), resize);
            put(resize, "timeout", Value(10), resize);
            talk(false, resize, done, 10);
            if (const auto error = text_at(done, "error"); !error.empty())
                throw Fail(error);
        }
    }
    static bool asks(const Json &reply, Json &result)
    {
        const auto *open = member(reply, "dialogs");
        if (!open || !open->IsArray() || !open->Size())
            return false;
        Value copy;
        copy.CopyFrom(*open, result.GetAllocator());
        put(result, "asks", std::move(copy), result);
        return true;
    }
    void close(double timeout, Json &result)
    {
        if (!process || !alive())
            throw Fail("RUT is not running");
        const auto end = Clock::now() + std::chrono::duration<double>(timeout);
        Json request, reply;
        request.SetObject();
        put(request, "close", Value(true), request);
        talk(false, request, reply, timeout);
        while (alive())
        {
            Json ask, dialogs;
            ask.SetObject();
            put(ask, "dialogs", Value(true), ask);
            try
            {
                talk(false, ask, dialogs, 5);
            }
            catch (const Fail &)
            {
                if (WaitForSingleObject(process.h, 2000) == WAIT_OBJECT_0)
                    break;
                throw;
            }
            // A person is asked first; the next step answers.
            if (asks(dialogs, result))
                return;
            // The editor asks about its map in its own process, and may end while it is spoken to.
            if (reachable(true))
            {
                try
                {
                    talk(true, ask, dialogs, 5);
                    if (asks(dialogs, result))
                        return;
                }
                catch (const Fail &)
                {
                }
            }
            if (Clock::now() > end)
                throw Fail("RUT is still open");
            std::this_thread::sleep_for(50ms);
        }
        gone();
    }
    void gone()
    {
        DWORD code = 0;
        GetExitCodeProcess(process.h, &code);
        const auto text = ended();
        process = {};
        for (auto &l : lines)
            l = {};
        if (code)
            throw Fail(text);
    }
    void stop()
    {
        // Ends RUT and everything it started, and nothing else.
        if (group)
            TerminateJobObject(group.h, 1);
        if (process)
            WaitForSingleObject(process.h, 10000);
        process = {};
        group = {};
        // Its records are in the workspace of this run, which no later start of RUT reads.
        sweep_scratch();
        for (auto &l : lines)
            l = {};
        if (desktop)
            CloseDesktop(desktop);
        desktop = nullptr;
    }
    // Waits for 1 pipe call. False: time is over. Throws when RUT is gone.
    bool finish(Line &l, OVERLAPPED &o, DWORD &n, Clock::time_point end)
    {
        const HANDLE both[]{o.hEvent, process.h};
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        const DWORD r = WaitForMultipleObjects(2, both, FALSE, DWORD(std::max<std::int64_t>(0, left)));
        if (r == WAIT_OBJECT_0 && GetOverlappedResult(l.pipe.h, &o, &n, FALSE))
            return true;
        const bool lost = r == WAIT_OBJECT_0;
        CancelIo(l.pipe.h);
        GetOverlappedResult(l.pipe.h, &o, &n, TRUE);
        if (r == WAIT_OBJECT_0 + 1 || (lost && WaitForSingleObject(process.h, 3000) == WAIT_OBJECT_0))
            throw Fail(ended());
        if (lost)
            throw Fail("the window closed during the step");
        return false;
    }
    // Whether a process is at the other end now; talk() waits for one.
    bool reachable(bool editor)
    {
        Line &l = lines[editor];
        if (PeekNamedPipe(l.pipe.h, nullptr, 0, nullptr, nullptr, nullptr))
            return true;
        if (l.connected)
        {
            DisconnectNamedPipe(l.pipe.h);
            l.connected = false;
            l.rest.clear();
        }
        return false;
    }
    void talk(bool editor, const Value &step, Json &reply, double timeout)
    {
        Line &l = lines[editor];
        const auto end = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(timeout));
        Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        const auto fresh = [&] {
            ResetEvent(event.h);
            OVERLAPPED o{};
            o.hEvent = event.h;
            return o;
        };
        const std::string request = json_line(step) + '\n';
        // The editor ends and starts again with its document, so its line is made again when it broke.
        for (bool again = false;; again = true)
        {
            DWORD n = 0;
            if (!l.connected)
            {
                OVERLAPPED o = fresh();
                if (!ConnectNamedPipe(l.pipe.h, &o))
                {
                    const DWORD code = GetLastError();
                    if (code == ERROR_IO_PENDING)
                    {
                        if (!finish(l, o, n, end))
                            throw Fail(editor ? "the ReBuild editor is not open" : "RUT did not open its window in time");
                    }
                    else if (code != ERROR_PIPE_CONNECTED)
                        throw Fail(windows_error("cannot reach RUT"));
                }
                l.connected = true;
                ULONG id = 0;
                l.client = Handle(GetNamedPipeClientProcessId(l.pipe.h, &id)
                                      ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)
                                      : nullptr);
            }
            OVERLAPPED o = fresh();
            const bool sent = WriteFile(l.pipe.h, request.data(), DWORD(request.size()), &n, &o) ||
                              GetLastError() == ERROR_IO_PENDING;
            if (sent)
            {
                if (!finish(l, o, n, Clock::now() + 10s))
                    throw Fail("RUT takes no more steps: it hangs");
                break;
            }
            if (!alive())
                throw Fail(ended());
            if (again)
                throw Fail(windows_error("the line to RUT broke"));
            DisconnectNamedPipe(l.pipe.h);
            l.connected = false;
            l.rest.clear();
        }
        // RUT reports its own time-out. When not even that comes, it hangs.
        const auto limit = std::max(end, Clock::now()) + 60s;
        std::size_t line_end;
        while ((line_end = l.rest.find('\n')) == std::string::npos)
        {
            char part[1 << 16];
            DWORD n = 0;
            OVERLAPPED o = fresh();
            if (!ReadFile(l.pipe.h, part, sizeof part, nullptr, &o) && GetLastError() != ERROR_IO_PENDING)
            {
                if (WaitForSingleObject(process.h, 3000) == WAIT_OBJECT_0)
                    throw Fail(ended());
                throw Fail("the window closed during the step");
            }
            if (!finish(l, o, n, limit))
                throw Fail("RUT hangs: no answer 60 s after the step's time was over");
            l.rest.append(part, n);
        }
        reply.Parse(l.rest.data(), line_end);
        l.rest.erase(0, line_end + 1);
        if (reply.HasParseError() || !reply.IsObject())
            throw Fail("RUT's answer is damaged");
    }

    // ---------------------------------------------------------------------------------------- jobs
    std::vector<Job> jobs() const
    {
        std::vector<Job> out_jobs;
        std::error_code ec;
        for (fs::directory_iterator it(workspace / "logs", ec), end; !ec && it != end; it.increment(ec))
        {
            Json d;
            const auto text = read_text(it->path() / "status.json");
            if (text.empty() || d.Parse(text.data(), text.size()).HasParseError() || !d.IsObject())
                continue;
            Job j;
            j.id = shown(it->path().filename());
            j.tool = text_at(d, "tool");
            j.title = text_at(d, "title");
            const auto born = d.FindMember("birth");
            j.state = job_log::state_now(it->path(), text_at(d, "state"), unsigned(number_at(d, "pid", 0)),
                                         born != d.MemberEnd() && born->value.IsUint64() ? born->value.GetUint64() : 0);
            j.error = text_at(d, "error");
            j.last = text_at(d, "last");
            j.done = number_at(d, "done", 0);
            j.total = number_at(d, "total", 0);
            j.failed = number_at(d, "failed", 0);
            j.log = shown(it->path() / "job.log");
            out_jobs.push_back(std::move(j));
        }
        std::sort(out_jobs.begin(), out_jobs.end(), [](const Job &a, const Job &b) { return a.id < b.id; });
        return out_jobs;
    }
    static bool job_fits(const Value &v, const Job &j)
    {
        const auto has = [&](const char *key, const std::string &all) {
            const auto wanted = text_at(v, key);
            return wanted.empty() || all.find(wanted) != std::string::npos;
        };
        return has("tool", j.tool) && has("title", j.title);
    }
    static std::vector<std::string> tail(const Job &j, int count)
    {
        std::vector<std::string> rows;
        std::istringstream in(read_text(wide(j.log)));
        for (std::string row; std::getline(in, row);)
        {
            if (!row.empty() && row.back() == '\r')
                row.pop_back();
            rows.push_back(row);
        }
        if (int(rows.size()) > count)
            rows.erase(rows.begin(), rows.end() - count);
        return rows;
    }
    static Value job_json(const Job &j, int log, Json &d)
    {
        Value o(rapidjson::kObjectType);
        for (const auto &[key, text] : {std::pair{"id", &j.id}, {"tool", &j.tool}, {"title", &j.title},
                                        {"state", &j.state}, {"error", &j.error}, {"last", &j.last}, {"log", &j.log}})
            if (!text->empty())
                put(o, key, *text, d);
        put(o, "done", Value(j.done), d);
        put(o, "total", Value(j.total), d);
        put(o, "failed", Value(j.failed), d);
        if (log > 0)
        {
            Value rows(rapidjson::kArrayType);
            for (const auto &row : tail(j, log))
                rows.PushBack(json_text(row, d), d.GetAllocator());
            put(o, "lines", std::move(rows), d);
        }
        return o;
    }

    // ---------------------------------------------------------------------------------------- waiting for files and jobs
    // Empty: it holds. "!..." cannot come true any more.
    std::string unmet(const Value &v, Json &result)
    {
        if (const auto *closed = member(v, "closed"))
        {
            if (process && !alive())
                gone();
            return (!process) == (!closed->IsBool() || closed->GetBool()) ? "" : process ? "RUT is still open" : "RUT is closed";
        }
        if (const auto *spec = member(v, "job"))
        {
            const std::string wanted = spec->IsString() ? text_of(*spec) : text_at(*spec, "state", "done");
            for (const auto &j : jobs())
            {
                if (used_jobs.contains(j.id) || !job_fits(*spec, j))
                    continue;
                if (wanted == "running" ? !j.live() : j.live())
                    return "the job '" + j.title + "' (" + j.tool + ") is " + j.state +
                           (j.last.empty() ? "" : ": " + j.last);
                if (wanted != "running")
                    used_jobs.insert(j.id);
                result.RemoveMember("job");
                put(result, "job", job_json(j, 8, result), result);
                if (wanted != "running" && j.state != wanted)
                    return "!the job '" + j.title + "' (" + j.tool + ") is " + j.state + (j.error.empty() ? "" : ": " + j.error) +
                           "; log: " + j.log;
                const auto part = text_at(*spec, "log");
                if (!part.empty() && read_text(wide(j.log)).find(part) == std::string::npos)
                    return "!the log of '" + j.title + "' does not say '" + part + "': " + j.log;
                return {};
            }
            return "no such job has started: " + json_line(*spec);
        }
        const bool none = member(v, "no_file");
        const std::string pattern = text_of(*member(v, none ? "no_file" : "file"));
        const bool old = bool_at(v, "old", false); // files from before the script count too
        const double least = number_at(v, "at_least_bytes", 1), count = number_at(v, "count", 0);
        Value list(rapidjson::kArrayType);
        std::size_t n = 0;
        bool small = false, stale = false;
        const std::string part = text_at(v, "contains");
        for (const auto &f : files_like(pattern))
        {
            if (!old && f.written < begun)
                stale = true;
            else if (double(f.bytes) < least && !fs::is_directory(f.path))
                small = true;
            else if (part.empty() || read_text(f.path).find(part) != std::string::npos)
            {
                ++n;
                Value o(rapidjson::kObjectType);
                put(o, "path", shown(f.path), result);
                put(o, "bytes", Value(std::uint64_t(f.bytes)), result);
                list.PushBack(o, result.GetAllocator());
                if (const auto as = text_at(v, "as"); !as.empty() && n == 1)
                    variables[as] = shown(f.path);
            }
        }
        result.RemoveMember("files");
        put(result, "files", std::move(list), result);
        if (none)
            return n ? "the file is there: " + pattern : "";
        if (count ? double(n) == count : n > 0)
            return {};
        return count ? std::to_string(n) + " files fit " + pattern
                     : "no " + std::string(small ? "filled " : stale ? "new " : "") + "file fits " + pattern +
                           (part.empty() ? "" : " with '" + part + "'");
    }
    void wait(const Value &v, double timeout, Json &result)
    {
        const auto end = Clock::now() + std::chrono::duration<double>(timeout);
        for (;;)
        {
            const auto why = unmet(v, result);
            if (why.empty())
                return;
            if (why.front() == '!')
                throw Fail(why.substr(1));
            if (!member(v, "closed") && process && !alive())
                throw Fail(ended());
            if (Clock::now() > end)
                throw Fail(why + seen());
            std::this_thread::sleep_for(100ms);
        }
    }
    // What stands on the screen, for a wait that ran out.
    std::string seen()
    {
        if (!process || !alive())
            return {};
        Json ask, reply;
        ask.SetObject();
        put(ask, "list", Value(true), ask);
        put(ask, "timeout", Value(5), ask);
        try
        {
            talk(false, ask, reply, 5);
        }
        catch (const Fail &e)
        {
            return std::string("; ") + e.what();
        }
        std::string text = "\n      on screen:";
        if (const auto error = text_at(reply, "error"); !error.empty())
            text += ' ' + error;
        if (const auto *rows = member(reply, "text"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                text += "\n        " + text_of(row);
        return text;
    }

    // ---------------------------------------------------------------------------------------- files to work on
    void find(const Value &v, double timeout, Json &result)
    {
        const auto files = text_at(v, "files"), as = text_at(v, "as");
        if (files.empty() || as.empty())
            throw Fail("\"find\" needs \"files\" (a pattern) and \"as\" (a variable)");
        std::vector<fs::path> roots;
        if (const auto in = text_at(v, "in"); !in.empty())
            roots.emplace_back(wide(in));
        else if (const auto install = text_at(v, "install"); !install.empty())
        {
            // The game folders RUT itself finds on this PC, by the name of the folder.
            for (const auto &c : universal_game_candidates())
                if (const fs::path p = wide(c); fits(wide(install).c_str(), p.filename().wstring().c_str()))
                    roots.push_back(p);
            if (roots.empty())
                throw Fail("no installed game has a folder called " + install);
        }
        else
            roots.emplace_back();
        const double least = number_at(v, "at_least_bytes", 1), most = number_at(v, "at_most_bytes", 1e300);
        std::vector<Found> all;
        for (const auto &root : roots)
            for (auto &f : files_like(narrow((root.empty() ? fs::path(wide(files)) : root / wide(files)).wstring())))
                if (double(f.bytes) >= least && double(f.bytes) <= most)
                    all.push_back(std::move(f));
        if (all.empty())
            throw Fail("no file fits " + files);
        const auto pick = text_at(v, "pick", "first");
        if (pick == "smallest" || pick == "largest")
            std::stable_sort(all.begin(), all.end(), [&](const Found &a, const Found &b) {
                return pick == "smallest" ? a.bytes < b.bytes : a.bytes > b.bytes;
            });
        else if (pick != "first")
            throw Fail("\"pick\" is first, smallest or largest");
        if (const auto *holds = member(v, "holds"))
            all = holding(std::move(all), *holds, std::size_t(std::max(1., number_at(v, "nth", 1))), as, timeout);
        const auto nth = std::size_t(std::max(1., number_at(v, "nth", 1)));
        if (nth > all.size())
            throw Fail("only " + std::to_string(all.size()) + " files fit " + files +
                       (member(v, "holds") ? " and hold " + json_line(*member(v, "holds")) : ""));
        const auto &f = all[nth - 1];
        put(result, "path", shown(f.path), result);
        variables[as] = shown(f.path);
        variables[as + ".name"] = shown(f.path.filename());
        variables[as + ".stem"] = shown(f.path.stem());
        variables[as + ".folder"] = shown(f.path.parent_path());
        put(result, "bytes", Value(std::uint64_t(f.bytes)), result);
        put(result, "fitting", Value(std::uint64_t(all.size())), result);
    }
    // A file or folder into the folder of the run, so the script can change it.
    void copy(const Value &v, Json &result)
    {
        const fs::path from = full_path(text_at(v, "from")), to = full_path(text_at(v, "to"));
        const auto inside = to.lexically_relative(full_path(out.string()));
        if (to.empty() || inside.empty() || *inside.begin() == "..")
            throw Fail("\"copy\" writes only inside ${out}, not to " + shown(to));
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec)
            throw Fail("cannot copy " + shown(from) + " to " + shown(to) + ": " + ec.message());
        put(result, "path", shown(to), result);
    }
    // RUT's own command line in the workspace of the run: its exit code and what it said.
    std::pair<DWORD, std::string> command_line(const std::vector<std::wstring> &args, double timeout)
    {
        const fs::path file = out / "run-output.txt";
        SECURITY_ATTRIBUTES share{sizeof share, nullptr, TRUE};
        DWORD code = 0;
        {
            Handle output(CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &share, CREATE_ALWAYS, 0, nullptr));
            if (!output)
                throw Fail(windows_error("cannot write the command's output"));
            Handle tool = start_process(args, output.h);
            if (WaitForSingleObject(tool.h, DWORD(std::max(0., timeout) * 1000)) != WAIT_OBJECT_0)
            {
                TerminateProcess(tool.h, 1);
                WaitForSingleObject(tool.h, 5000);
                throw Fail("the command did not end in time");
            }
            GetExitCodeProcess(tool.h, &code);
        }
        auto text = read_text(file);
        std::error_code ec;
        fs::remove(file, ec);
        return {code, std::move(text)};
    }
    // The packages with assets of a kind in them, in the same order, up to the wanted one. The chosen asset of that one
    // becomes ${as.asset} and ${as.guid}.
    std::vector<Found> holding(std::vector<Found> all, const Value &spec, std::size_t wanted, const std::string &as,
                               double timeout)
    {
        const auto type = spec.IsString() ? text_of(spec) : text_at(spec, "type");
        const auto match = text_at(spec, "match");
        const auto least = std::size_t(std::max(1., number_at(spec, "at_least", 1)));
        const auto nth = std::size_t(std::max(1., number_at(spec, "nth", 1)));
        const auto until = Clock::now() + std::chrono::duration<double>(timeout);
        std::vector<Found> kept;
        for (auto &f : all)
        {
            std::vector<std::wstring> args{L"list", f.path.wstring(), L"--format", L"csv"};
            if (!type.empty())
                args.insert(args.end(), {L"--type", wide(type)});
            if (!match.empty())
                args.insert(args.end(), {L"--match", wide(match)});
            const auto [code, text] =
                command_line(args, std::chrono::duration<double>(until - Clock::now()).count());
            // type, GUID, file and asset name, each in quotes; the first row says so.
            std::vector<std::vector<std::string>> rows;
            for (std::size_t at = 0; code == 0 && at < text.size();)
            {
                const auto end = std::min(text.find('\n', at), text.size());
                std::vector<std::string> cells;
                for (std::size_t open = text.find('"', at); open < end; open = text.find('"', open))
                {
                    const auto close = text.find('"', open + 1);
                    if (close >= end)
                        break;
                    cells.push_back(text.substr(open + 1, close - open - 1));
                    open = close + 1;
                }
                if (cells.size() == 4)
                    rows.push_back(std::move(cells));
                at = end + 1;
            }
            if (rows.size() < std::max(least, nth))
                continue;
            variables[as + ".guid"] = rows[nth - 1][1];
            variables[as + ".asset"] = rows[nth - 1][3];
            variables[as + ".assets"] = std::to_string(rows.size());
            kept.push_back(std::move(f));
            if (kept.size() == wanted)
                break;
        }
        return kept;
    }
    // RUT's own command line, to check what the window wrote.
    void run(const Value &step, const Value &v, double timeout, Json &result)
    {
        std::vector<std::wstring> args;
        if (!v.IsArray())
            throw Fail("\"run\" is a list: the command and its arguments");
        for (const auto &a : v.GetArray())
            args.push_back(wide(text_of(a)));
        const auto [code, text] = command_line(args, timeout);
        put(result, "exit", Value(unsigned(code)), result);
        put(result, "output", text, result);
        if (double(code) != number_at(step, "exit", 0))
            throw Fail("the command ended with code " + std::to_string(code) + ": " + text);
        if (const auto part = text_at(step, "contains"); text.find(part) == std::string::npos)
            throw Fail("the command's output does not say '" + part + "'");
    }
};
void set_variable(const wchar_t *name, const std::wstring &value)
{
    _wputenv_s(name, value.c_str());
    SetEnvironmentVariableW(name, value.empty() ? nullptr : value.c_str());
}
int run_script(const fs::path &file, const fs::path &out, fs::path workspace,
               std::map<std::string, std::string> variables)
{
    Json script;
    const auto text = read_text(file);
    if (text.empty())
        throw Fail("cannot read the script " + shown(file));
    script.Parse<rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag |
                 rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
    if (script.HasParseError() || !script.IsObject())
        throw Fail("the script is no valid JSON at byte " + std::to_string(script.GetErrorOffset()));
    Run run;
    run.script_path = fs::absolute(file);
    run.out = fs::absolute(out);
    run.workspace = workspace.empty() ? run.out / "workspace" : fs::absolute(workspace);
    // From here on every setting, cache, recent file and log of this process and of all it starts is in there.
    set_variable(L"RUT_WORKSPACE", run.workspace.wstring());
    set_variable(L"RUT_SETTINGS", L"");
    set_variable(L"RSR_EDITOR_PARENT", L"");
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    run.exe = exe;
    variables["out"] = shown(run.out);
    variables["workspace"] = shown(run.workspace);
    variables["script"] = shown(run.script_path.parent_path());
    variables["rut"] = shown(run.exe);
    run.variables = std::move(variables);
    return run.go(std::move(script));
}
/* A run shares the machine with the person at it: below normal priority and at most `processors` of the logical
   processors, the last ones. Everything the run starts inherits both. */
constexpr unsigned default_processors = 8;
void yield_machine(unsigned processors)
{
    DWORD_PTR mask = 0, system = 0, chosen = 0;
    if (!SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS) ||
        !GetProcessAffinityMask(GetCurrentProcess(), &mask, &system))
        throw Fail(windows_error("cannot lower the priority of the run"));
    for (DWORD_PTR bit = ~(~DWORD_PTR(0) >> 1); bit && processors; bit >>= 1)
        if (bit & mask)
        {
            chosen |= bit;
            --processors;
        }
    // A mask of 0 is a process in more than 1 processor group; Windows sets no affinity for it.
    if (chosen && !SetProcessAffinityMask(GetCurrentProcess(), chosen))
        throw Fail(windows_error("cannot choose the processors of the run"));
}
} // namespace

int command(const std::vector<std::string> &args)
{
    const char *usage = "Usage: ui-drive <script.json> [--out <folder>] [--workspace <folder>] [--processors <count>] [--set name=value]...\n"
                        "Runs RUT out of sight with settings of its own and works it as the script says.\n"
                        "Exit code: 0 passed, 1 failed, 2 not run. The scripts are described in tests/ui_drive/README.md.";
    fs::path script, out, workspace;
    std::map<std::string, std::string> variables;
    unsigned processors = default_processors;
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        const bool more = i + 1 < args.size();
        if (args[i] == "--out" && more)
            out = wide(args[++i]);
        else if (args[i] == "--workspace" && more)
            workspace = wide(args[++i]);
        else if (args[i] == "--processors" && more)
        {
            const auto &text = args[++i];
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), processors);
            if (error != std::errc{} || end != text.data() + text.size() || !processors)
            {
                std::cerr << usage << std::endl;
                return 2;
            }
        }
        else if (args[i] == "--set" && more)
        {
            const auto &pair = args[++i];
            const auto at = pair.find('=');
            if (at == std::string::npos)
            {
                std::cerr << usage << std::endl;
                return 2;
            }
            variables[pair.substr(0, at)] = pair.substr(at + 1);
        }
        else if (script.empty() && !args[i].starts_with("--"))
            script = wide(args[i]);
        else
        {
            std::cerr << usage << std::endl;
            return 2;
        }
    }
    if (script.empty())
    {
        std::cerr << usage << std::endl;
        return 2;
    }
    if (out.empty())
        out = script.stem() += L"-result";
    try
    {
        yield_machine(processors);
        return run_script(script, out, workspace, std::move(variables));
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << std::endl;
        return 2;
    }
}
int self_test()
{
    // The scripts next to the tests that need no game: every one must end as its name says.
    const fs::path folder = install_root() / "tests/ui_drive/self";
    std::error_code ec;
    int failed = 0, ran = 0;
    std::vector<fs::path> scripts;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json")
            scripts.push_back(it->path());
    std::sort(scripts.begin(), scripts.end());
    try
    {
        yield_machine(default_processors);
    }
    catch (const std::exception &e)
    {
        std::cout << e.what() << std::endl;
        ++failed;
    }
    for (const auto &script : scripts)
    {
        const bool must_fail = script.stem().wstring().ends_with(L"_fails");
        const fs::path out = fs::temp_directory_path() / (L"rut-ui-drive-" + std::to_wstring(GetCurrentProcessId())) / script.stem();
        int code = 2;
        try
        {
            code = run_script(script, out, {}, {});
        }
        catch (const std::exception &e)
        {
            std::cout << e.what() << std::endl;
        }
        const bool good = code == (must_fail ? 1 : 0);
        ++ran;
        failed += !good;
        std::cout << (good ? "PASS ui-drive " : "FAIL ui-drive ") << shown(script.stem())
                  << (good ? "" : ": report in " + shown(out)) << std::endl;
        if (good)
            fs::remove_all(out, ec);
    }
    if (!failed)
        fs::remove(fs::temp_directory_path() / (L"rut-ui-drive-" + std::to_wstring(GetCurrentProcessId())), ec);
    if (!ran)
    {
        std::cout << "FAIL ui-drive: no scripts in " << shown(folder) << std::endl;
        return 1;
    }
    return failed ? 1 : 0;
}
} // namespace rsr::ui_drive
