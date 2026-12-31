#include "job_log.hpp"
#include "runtime_settings.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace rsr::job_log
{
// The rules of rut_job_log.py.
constexpr double kLook = 1.0;      // seconds between 2 looks
constexpr int kQuietLooks = 5;     // looks without any movement before it is written down; then at double the time
constexpr double kBusy = 0.01;     // part of 1 core below which a thread only idles
constexpr double kTick = 1.0 / 64; // Windows counts CPU time in steps of this many seconds
constexpr double kQuiet = kQuietLooks * kLook;

struct Seat
{
    HANDLE thread = nullptr;
    unsigned long id = GetCurrentThreadId();
    std::atomic<std::uint64_t> item{0};
    std::atomic<int> seated{0}; // works for the job now
    std::atomic<unsigned> turns{0}; // changes whenever it sits down or gets up
    double mark = 0, at = 0;
    unsigned seen = 0;
    ~Seat()
    {
        if (thread)
            CloseHandle(thread);
    }
};
namespace
{
using Clock = std::chrono::steady_clock;
std::atomic<std::uint64_t> serial{0};
std::atomic<void (*)(const std::string &, bool)> listener{nullptr};
// The seat of this thread in the job it worked for last.
thread_local std::uint64_t seat_job = 0;
thread_local std::shared_ptr<Seat> seat;

double unix_now()
{
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::tm local(double at)
{
    const auto whole = std::time_t(std::floor(at));
    std::tm parts{};
    localtime_s(&parts, &whole);
    return parts;
}
std::string stamp(double at)
{
    const auto t = local(at);
    char text[40];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d.%03d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                  t.tm_hour, t.tm_min, t.tm_sec, int((at - std::floor(at)) * 1000));
    return text;
}
std::string number(double value, int digits)
{
    char text[48];
    std::snprintf(text, sizeof text, "%.*f", digits, value);
    return text;
}
std::string seconds(double value)
{
    if (value < 60)
        return number(value, value < 10 ? 2 : 1) + " s";
    const auto whole = (long long)(value);
    if (whole < 3600)
        return std::to_string(whole / 60) + " min " + std::to_string(whole % 60) + " s";
    return std::to_string(whole / 3600) + " h " + std::to_string(whole / 60 % 60) + " min";
}
std::string plain_name(std::string_view name)
{
    std::string out;
    for (const char c : name)
        if (c == '\r' || c == '\n' || c == '\t')
            out += out.empty() || out.back() == ' ' ? "" : " ";
        else
            out += c == '"' ? '\'' : c;
    return out;
}
std::string first_line(std::string_view text)
{
    return std::string(text.substr(0, text.find_first_of("\r\n")));
}
// No secrets: values that a name calls one, and logins in addresses.
std::string clean(std::string_view text)
{
    std::string out(text), low(text);
    for (auto &c : low)
        c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    if (low.find("://") != low.npos)
    {
        static const std::regex login(R"((\w+://[^/\s:@]+:)[^/\s@]+(@))");
        out = std::regex_replace(out, login, "$1***$2");
    }
    for (const char *word : {"passw", "secret", "token", "api", "authorization", "credential"})
        if (low.find(word) != low.npos)
        {
#define SECRET "(?:password|passwd|secret|token|api[-_]?key|authorization|credential)"
            static const std::regex named(
                "((?:--?[\\w-]*" SECRET "[\\w-]*\\s+|[\\w-]*" SECRET
                "[\\w-]*[\"']?\\s*[=:]\\s*)[\"']?)((?:bearer |basic )?[^\\s\"',;]+)",
                std::regex::icase);
#undef SECRET
            return std::regex_replace(out, named, "$1***");
        }
    return out;
}
double cpu_of(HANDLE thread_or_process, bool thread)
{
    FILETIME made{}, ended{}, kernel{}, user{};
    if (!(thread ? GetThreadTimes(thread_or_process, &made, &ended, &kernel, &user)
                 : GetProcessTimes(thread_or_process, &made, &ended, &kernel, &user)))
        return -1;
    const auto ticks = [](const FILETIME &t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) / 1e7;
}
bool ended(HANDLE thread) // its id may be in use again
{
    return WaitForSingleObject(thread, 0) == WAIT_OBJECT_0;
}
// When a process that runs now was made, 0 when there is none.
std::uint64_t birth(unsigned long pid)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return 0;
    FILETIME made{}, ended{}, kernel{}, user{};
    DWORD code = 0;
    const bool ok = GetProcessTimes(process, &made, &ended, &kernel, &user) && GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return ok && code == STILL_ACTIVE ? (std::uint64_t(made.dwHighDateTime) << 32) | made.dwLowDateTime : 0;
}
std::string utf8(const fs::path &path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}
fs::path wide(std::string_view text)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}
// Remove logs the settings no longer keep, the oldest first. The log of a job that still runs always stays.
void clear_old()
{
    const auto days = runtime_setting_number("jobLogKeepDays"), megabytes = runtime_setting_number("jobLogKeepMegabytes");
    std::error_code ec;
    std::vector<fs::path> logs;
    for (fs::directory_iterator at(workspace_root() / "logs", ec), end; !ec && at != end; at.increment(ec))
    {
        const auto name = at->path().filename().wstring();
        if (name.size() > 17 && name[8] == L'-' && name[15] == L'-' && name.find_first_not_of(L"0123456789") == 8)
            logs.push_back(at->path());
    }
    std::sort(logs.rbegin(), logs.rend());
    double total = 0;
    for (const auto &path : logs)
    {
        std::ifstream file(path / "status.json", std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        file.close();
        rapidjson::Document value;
        value.Parse(text.str().c_str());
        const auto name = path.filename().wstring();
        auto pid = std::wcstoul(name.c_str() + name.rfind(L'-') + 1, nullptr, 10);
        std::uint64_t made = 0;
        bool live = true; // without a status its process decides
        if (!value.HasParseError() && value.IsObject())
        {
            if (value.HasMember("state") && value["state"].IsString())
                live = std::string_view(value["state"].GetString()) == "running" ||
                       std::string_view(value["state"].GetString()) == "still";
            if (value.HasMember("birth") && value["birth"].IsUint64())
                made = value["birth"].GetUint64();
        }
        const auto runs = live ? birth(pid) : 0;
        if (runs && (!made || made == runs))
            continue;
        double size = 0;
        for (fs::directory_iterator at(path, ec), end; !ec && at != end; at.increment(ec))
            size += double(at->file_size(ec));
        ec.clear();
        const auto age = fs::file_time_type::clock::now() - fs::last_write_time(path, ec);
        total += size;
        if ((!ec && days && std::chrono::duration<double>(age).count() > *days * 86400) ||
            (megabytes && total > *megabytes * 1024 * 1024))
        {
            total -= size;
            fs::remove_all(path, ec);
        }
        ec.clear();
    }
}
}
struct Pulse
{
    std::string title;
    std::atomic<double> moved{0};
};
struct Core;

StatusFile read_status_file(const fs::path &log_folder)
{
    StatusFile out;
    for (bool gone = false;; gone = true)
    {
        out = {};
        // Shared in every way, so the job can put its next status in place meanwhile.
        const HANDLE file = CreateFileW((log_folder / "status.json").c_str(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return out;
        LARGE_INTEGER size{};
        DWORD got = 0;
        if (GetFileSizeEx(file, &size))
            out.text.resize(std::size_t(size.QuadPart));
        const bool read = ReadFile(file, out.text.data(), DWORD(out.text.size()), &got, nullptr) != 0;
        CloseHandle(file);
        out.text.resize(read ? got : 0);
        rapidjson::Document value;
        value.Parse(out.text.c_str());
        if (value.HasParseError() || !value.IsObject())
            return out;
        const auto state = value.FindMember("state"), number = value.FindMember("pid"), made = value.FindMember("birth");
        if (state != value.MemberEnd() && state->value.IsString())
            out.state = state->value.GetString();
        if (out.state != "running" && out.state != "still")
            return out;
        const auto runs = number != value.MemberEnd() && number->value.IsUint() ? birth(number->value.GetUint()) : 0;
        if (runs && (made == value.MemberEnd() || !made->value.IsUint64() || !made->value.GetUint64() ||
                     made->value.GetUint64() == runs))
            return out;
        // The process wrote its end before it left: what was read while it still ran says nothing about that.
        if (gone)
            break;
    }
    std::error_code problem;
    out.state = fs::exists(log_folder / "cancelled", problem) ? "cancelled" : "crashed";
    return out;
}
namespace
{
struct Open // the jobs of this process
{
    std::mutex mutex;
    std::vector<std::weak_ptr<Core>> jobs;
};
Open &open_jobs()
{
    static Open &open = *new Open; // background work may outlive the statics
    return open;
}
}
struct Core
{
    struct Row
    {
        std::string kind, name;
        std::uint64_t outer = 0;
        std::size_t nth = 0; // of the step, in the order they began
        unsigned long thread = 0;
        Clock::time_point clock;
        bool counted = false, alike = true;
        double at = 0, moved = 0, still = 0, told_still = 0, told_slow = 0;
        bool slow = false;
    };
    struct Kind
    {
        std::size_t running = 0, done = 0, failed = 0;
        double seconds = 0, slowest = 0;
    };
    struct Failure
    {
        std::string kind, name, error;
    };
    struct Turn // a running loop
    {
        const std::atomic<std::size_t> *at = nullptr;
        std::size_t total = 0, seen = 0;
        std::uint64_t item = 0;
    };
    struct Child
    {
        std::string name;
        HANDLE process = nullptr;
        double cpu = 0, moved = 0;
        std::uint64_t bytes = 0;
        double mark = 0, mark_at = 0;
        std::uint64_t mark_bytes = 0;
    };
    struct Wait // of 1 item for another job
    {
        std::shared_ptr<const Pulse> other;
        double asked = 0;
    };
    std::uint64_t job_number = ++serial;
    const std::shared_ptr<Pulse> pulse = std::make_shared<Pulse>();
    const unsigned long pid = GetCurrentProcessId();
    std::string id, tool, title;
    fs::path folder;
    Stop cancel;
    bool owner = true; // false: the log belongs to the job of the program that started this one

    std::mutex mutex; // everything below
    HANDLE log = INVALID_HANDLE_VALUE;
    bool shown = false, heard = false;
    std::string waiting, last, reason;
    double began = unix_now(), latest = began, move = began, reported = 0, still = 0;
    Clock::time_point clock = Clock::now();
    std::string step_name;
    std::size_t step_total = 0, step_done = 0, step_begun = 0;
    double step_at = began;
    std::map<std::uint64_t, Row> items;
    std::map<std::string, Kind> kinds;
    std::vector<Failure> failures;
    std::size_t finished = 0;
    std::uint64_t next = 0;
    std::map<std::uint64_t, Turn> loops;
    std::map<unsigned long, Child> programs;
    std::map<std::uint64_t, Wait> waits;
    std::vector<std::shared_ptr<Seat>> seats;
    double cpu = 0;
    std::atomic<std::uint64_t> beats{0};
    std::uint64_t beats_seen = 0;
    std::uint64_t born = birth(pid);

    std::condition_variable wake;
    bool stop = false;
    std::mutex disk; // status.json, 1 writer at a time
    bool closed = false; // its last status is written
    std::thread watcher;

    bool cancelled() const { return cancel.asked(); }

    // ------------------------------------------------------------ lines, under the lock
    void open()
    {
        // An append only handle: Windows puts each write at the end, whichever process it comes from.
        log = CreateFileW((folder / "job.log").c_str(), FILE_APPEND_DATA | SYNCHRONIZE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    void put(const std::string &data)
    {
        DWORD wrote = 0;
        if (log != INVALID_HANDLE_VALUE)
            WriteFile(log, data.data(), DWORD(data.size()), &wrote, nullptr);
    }
    void show() // a job worth a log: write what has waited
    {
        if (shown)
            return;
        shown = true;
        const auto t = local(began);
        char when[24];
        std::snprintf(when, sizeof when, "%04d%02d%02d-%02d%02d%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                      t.tm_hour, t.tm_min, t.tm_sec);
        std::string word;
        for (const char c : tool)
            word += (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-'
                        ? c
                        : '_';
        std::error_code ec;
        fs::create_directories(workspace_root() / "logs", ec);
        // Jobs of 1 process that begin in the same second get a number.
        for (unsigned n = 1; !ec; ++n)
        {
            id = std::string(when) + "-" + word + (n > 1 ? "_" + std::to_string(n) : "") + "-" + std::to_string(pid);
            folder = workspace_root() / "logs" / wide(id);
            if (fs::create_directory(folder, ec))
                break;
        }
        if (!ec)
            open();
        put(waiting);
        waiting.clear();
        heard = true;
        if (const auto call = listener.load())
            call(id, true);
    }
    void write(std::string_view mark, std::string_view text, bool visible = true, unsigned long from = 0)
    {
        const auto now = unix_now();
        const auto said = clean(text);
        const auto head = stamp(now) + "\t" + std::string(mark) + "\t" + std::to_string(from ? from : pid) + "\t";
        std::string data;
        for (std::size_t at = 0; at <= said.size();)
        {
            const auto end = std::min(said.find('\n', at), said.size());
            auto line = std::string_view(said).substr(at, end - at);
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (!line.empty() || said.empty())
                data.append(head).append(line).append("\n");
            at = end + 1;
        }
        if (mark != "still" && mark != "slow" && mark != "moves")
        {
            latest = std::max(latest, now);
            last = first_line(said);
        }
        if (shown)
            return put(data);
        waiting += data;
        if (visible)
            show(); // writes what has waited, this too
    }
    void moved(std::uint64_t item, double now)
    {
        latest = std::max(latest, now);
        for (auto at = items.find(item); at != items.end(); at = items.find(at->second.outer))
            at->second.moved = now;
    }
    // ------------------------------------------------------------ the looks
    void watch()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); // sees a job that takes every core
        int looks = 0;
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, std::chrono::duration<double>(kLook), [this] { return stop; }))
        {
            if (++looks == 1)
            {
                lock.unlock();
                try
                {
                    clear_old();
                }
                catch (const std::exception &)
                {
                }
                lock.lock();
            }
            if (looks >= 2)
                show();
            look();
            if (shown)
                status(lock, "");
        }
    }
    void look()
    {
        const auto now = unix_now();
        const auto due = [now](double used, double since) { return used >= std::max(kTick, kBusy * (now - since)); };
        if (const auto count = beats.load(std::memory_order_relaxed); count != beats_seen)
        {
            beats_seen = count;
            latest = now;
        }
        for (auto &[key, turn] : loops)
            if (const auto at = turn.at->load(std::memory_order_relaxed); at != turn.seen)
            {
                turn.seen = at;
                moved(turn.item, now);
            }
        for (const auto &s : seats)
        {
            const auto used = cpu_of(s->thread, true);
            if (used < 0)
                continue;
            // A thread of the shared pool may have worked for another job meanwhile: only what it uses while it
            // sits here all the time, or on its way in and out, counts.
            const auto turns = s->turns.load(std::memory_order_relaxed);
            const bool here_now = s->seated.load(std::memory_order_relaxed) > 0;
            if (!here_now && turns == s->seen)
            {
                s->mark = used, s->at = now;
                continue;
            }
            if (due(used - s->mark, s->at))
            {
                cpu += used - s->mark;
                s->mark = used, s->at = now;
                moved(s->item.load(std::memory_order_relaxed), now);
            }
            s->seen = turns;
        }
        for (auto &[number, child] : programs)
        {
            IO_COUNTERS io{};
            const auto used = child.process ? cpu_of(child.process, false) : -1;
            if (used < 0)
                continue;
            if (GetProcessIoCounters(child.process, &io))
                child.bytes = io.ReadTransferCount + io.WriteTransferCount + io.OtherTransferCount;
            child.cpu = used;
            if (child.bytes > child.mark_bytes || due(used - child.mark, child.mark_at))
            {
                child.mark = used, child.mark_bytes = child.bytes;
                child.mark_at = child.moved = now;
                latest = now;
            }
        }
        for (auto at = waits.begin(); at != waits.end();)
        {
            if (now - at->second.asked > kQuiet) // it does not wait any more
            {
                at = waits.erase(at);
                continue;
            }
            const auto other = at->second.other->moved.load(std::memory_order_relaxed);
            const auto row = items.find(at->first);
            if (other > (row == items.end() ? latest : row->second.moved))
                moved(at->first, other);
            ++at;
        }
        pulse->moved.store(latest, std::memory_order_relaxed);
        judge(now);
    }
    void judge(double now)
    {
        const auto quiet = now - latest;
        if (latest > move)
        {
            if (reported > 0)
                write("moves", "the job moves again after " + seconds(latest - move));
            reported = 0;
            move = latest;
        }
        still = quiet >= kQuiet ? quiet : 0;
        if (quiet >= std::max(kQuiet, 2 * reported))
        {
            reported = quiet;
            std::string where;
            for (auto at = items.rbegin(); at != items.rend(); ++at) // the innermost first
                where += (where.empty() ? "" : "; ") + at->second.kind + " \"" + at->second.name + "\" in process " +
                         std::to_string(pid) + ", begun " + seconds(now - at->second.at) + " ago";
            if (where.empty())
                where = "step \"" + (step_name.empty() ? "start" : step_name) + "\"";
            std::string open = std::to_string(pid) + " ReSource";
            for (const auto &[number, child] : programs)
                open += ", " + std::to_string(number) + " " + child.name;
            write("still", "nothing has moved for " + seconds(quiet) + " (no lines, no bytes, no CPU time): " + where +
                               ". Open processes: " + open);
        }
        for (auto &[key, row] : items)
        {
            const auto age = now - row.at, calm = now - std::max(row.moved, row.at);
            row.still = calm >= kQuiet && programs.empty() ? calm : 0;
            const auto &kind = kinds[row.kind];
            row.slow = false;
            if (row.still > 0 && still <= 0)
            {
                if (calm >= std::max(kQuiet, 2 * row.told_still))
                {
                    row.told_still = calm;
                    write("still", row.kind + " \"" + row.name + "\" has not moved for " + seconds(calm) + " in process " +
                                       std::to_string(pid) + ", other work goes on");
                }
            }
            else if (row.still <= 0 && row.alike && kind.done && age > kQuiet)
            {
                row.slow = age > 2 * kind.slowest;
                if (row.slow && age >= 2 * row.told_slow)
                {
                    row.told_slow = age;
                    write("slow", row.kind + " \"" + row.name + "\" works for " + seconds(age) + ", the slowest of " +
                                      std::to_string(kind.done) + " finished took " + seconds(kind.slowest) +
                                      "; process " + std::to_string(pid) + " still works, " + seconds(cpu) +
                                      " of CPU time so far");
                }
            }
        }
    }
    void status(std::unique_lock<std::mutex> &lock, const char *end)
    {
        const auto now = unix_now();
        rapidjson::StringBuffer text;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> w(text);
        w.SetIndent(' ', 1);
        const auto word = [&w](const char *key, const std::string &value) {
            w.Key(key);
            w.String(value.data(), rapidjson::SizeType(value.size()));
        };
        const auto real = [&w](const char *key, double value) {
            w.Key(key);
            w.Double(std::round(value * 100) / 100);
        };
        const auto count = [&w](const char *key, std::uint64_t value) {
            w.Key(key);
            w.Uint64(value);
        };
        const auto log_path = utf8(folder / "job.log");
        w.StartObject();
        word("schema", "resource-job-status-v1");
        word("id", id);
        word("tool", tool);
        word("title", title);
        count("pid", pid);
        count("birth", born);
        word("state", *end ? end : still > 0 ? "still" : "running");
        word("started", stamp(began));
        word("updated", stamp(now));
        real("updated_unix", now);
        real("seconds", std::chrono::duration<double>(Clock::now() - clock).count());
        word("step", step_name);
        count("done", step_done);
        w.Key("total");
        step_total ? w.Uint64(step_total) : w.Null();
        w.Key("remaining_seconds"); // only at a measured pace of items that are alike
        const bool alike = std::all_of(items.begin(), items.end(), [](const auto &row) { return row.second.alike; });
        if (!*end && step_total && step_done && alike)
            w.Uint64(std::uint64_t(double(step_total - std::min(step_total, step_done)) * (now - step_at) / double(step_done)));
        else
            w.Null();
        real("still_seconds", *end ? 0 : still);
        w.Key("items");
        w.StartArray();
        for (const auto &[key, row] : items)
        {
            w.StartObject();
            word("kind", row.kind);
            word("name", row.name);
            count("pid", pid);
            real("seconds", now - row.at);
            word("state", row.still > 0 || still > 0 ? "still" : row.slow ? "slow" : "working");
            for (const auto &[at, turn] : loops) // the outermost loop it runs
                if (turn.item == key)
                {
                    count("done", std::min(turn.total, turn.at->load(std::memory_order_relaxed)));
                    count("total", turn.total);
                    break;
                }
            w.EndObject();
        }
        w.EndArray();
        count("finished", finished);
        count("failed", failures.size());
        w.Key("failures");
        w.StartArray();
        for (const auto &row : failures)
        {
            w.StartObject();
            word("kind", row.kind);
            word("name", row.name);
            count("pid", pid);
            word("error", row.error);
            w.EndObject();
        }
        w.EndArray();
        w.Key("kinds");
        w.StartObject();
        for (const auto &[name, kind] : kinds)
        {
            w.Key(name.c_str());
            w.StartObject();
            count("running", kind.running);
            count("done", kind.done);
            count("failed", kind.failed);
            real("seconds", kind.seconds);
            real("slowest", kind.slowest);
            w.EndObject();
        }
        w.EndObject();
        w.Key("processes");
        w.StartArray();
        const auto process = [&](unsigned long number, const std::string &name, double used, double since) {
            w.StartObject();
            count("pid", number);
            word("name", name);
            real("cpu_seconds", used);
            real("still_seconds", std::max(0., now - since));
            w.EndObject();
        };
        if (!*end)
        {
            process(pid, "ReSource", cpu, latest);
            for (const auto &[number, child] : programs)
                process(number, child.name, child.cpu, child.moved);
        }
        w.EndArray();
        word("last", last);
        word("error", reason);
        word("log", log_path);
        w.EndObject();
        const auto place = folder / "status.json", staged = folder / ("status.json." + std::to_string(pid));
        lock.unlock(); // the disk never holds up the job
        std::unique_lock turn(disk);
        if (closed)
        {
            turn.unlock();
            lock.lock();
            return;
        }
        closed = *end;
        {
            std::ofstream file(staged, std::ios::binary);
            file.write(text.GetString(), std::streamsize(text.GetSize()));
        }
        // Readers see the old or the new file. Windows refuses for a moment while somebody reads: the next status is
        // soon there, but nothing comes after the end of the job, so that one waits as long as rut_scratch.replace.
        for (const auto began = Clock::now();
             !MoveFileExW(staged.c_str(), place.c_str(), MOVEFILE_REPLACE_EXISTING) &&
             Clock::now() - began < (*end ? std::chrono::milliseconds(30000) : std::chrono::milliseconds(200));)
            Sleep(10);
        std::error_code ec;
        fs::remove(staged, ec);
        turn.unlock();
        lock.lock();
    }
    void close()
    {
        std::unique_lock lock(mutex);
        stop = true;
        if (!shown || !owner || log == INVALID_HANDLE_VALUE)
            return;
        reason.clear();
        write("cancelled", "the program was closed after " +
                               seconds(std::chrono::duration<double>(Clock::now() - clock).count()));
        CloseHandle(log);
        log = INVALID_HANDLE_VALUE;
        items.clear();
        status(lock, "cancelled");
    }
    void finish()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        wake.notify_all();
        if (watcher.joinable())
            watcher.join();
        std::unique_lock lock(mutex);
        const bool stopped = cancelled();
        if (!reason.empty() && !stopped)
            show();
        if (shown && owner)
        {
            const auto took = seconds(std::chrono::duration<double>(Clock::now() - clock).count());
            const char *end = stopped ? "cancelled" : reason.empty() ? "done" : "failed";
            if (stopped)
            {
                reason.clear();
                write("cancelled", "the user stopped the job after " + took);
            }
            else if (reason.empty())
                write("ended", "the job is done after " + took + ", " + std::to_string(finished) + " items, " +
                                   std::to_string(failures.size()) + " failed");
            else
            {
                std::string at;
                // The item that failed for this reason. Others may only have been stopped because of it.
                const auto cause = std::find_if(failures.begin(), failures.end(), [&](const Failure &f) {
                    return !f.error.empty() && clean(first_line(reason)).find(f.error) != std::string::npos;
                });
                if (cause != failures.end())
                    at = cause->kind + " \"" + cause->name + "\": ";
                else if (!step_name.empty())
                    at = "step \"" + step_name + "\": ";
                write("failed", "the job failed after " + took + ". " + at + first_line(reason) + " Log: " +
                                    utf8(folder / "job.log"));
            }
            items.clear();
            status(lock, end);
        }
        if (log != INVALID_HANDLE_VALUE)
            CloseHandle(log);
        log = INVALID_HANDLE_VALUE;
        if (heard)
            if (const auto call = listener.load())
                call(id, false);
    }
    std::string label(const Row &row) const
    {
        std::string text = row.kind;
        if (row.counted && step_total)
            text += " " + std::to_string(std::min(row.nth, step_total)) + "/" + std::to_string(step_total);
        return text + " \"" + row.name + "\"";
    }
    void end_item(std::uint64_t key, const std::string *problem, const std::string &notes)
    {
        std::lock_guard lock(mutex);
        const auto found = items.find(key);
        if (found == items.end())
            return;
        const auto row = std::move(found->second);
        items.erase(found);
        const auto took = std::chrono::duration<double>(Clock::now() - row.clock).count();
        const auto time = " (" + number(took, 2) + " s)";
        auto &kind = kinds[row.kind];
        --kind.running;
        if (!problem || cancelled())
        {
            ++finished;
            ++kind.done;
            kind.seconds += took;
            kind.slowest = std::max(kind.slowest, took);
            write("done", label(row) + time + (problem ? " stopped by the user" : notes));
        }
        else
        {
            ++kind.failed;
            failures.push_back({row.kind, row.name, clean(first_line(*problem))});
            write("fail", label(row) + time + " " + first_line(*problem));
            if (first_line(*problem).size() < problem->size())
                write("error", *problem);
        }
        if (row.counted)
            ++step_done;
    }
    void take_seat(std::uint64_t item)
    {
        if (seat_job != job_number)
        {
            // A thread of the pool that helps several jobs in turn finds its seat again.
            std::lock_guard lock(mutex);
            const auto old = std::find_if(seats.begin(), seats.end(),
                                          [me = GetCurrentThreadId()](const auto &s) { return s->id == me; });
            if (old != seats.end() && cpu_of((*old)->thread, true) >= 0 && !ended((*old)->thread))
                seat = *old;
            else
            {
                auto fresh = std::make_shared<Seat>();
                fresh->thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, fresh->id);
                fresh->mark = std::max(0., cpu_of(fresh->thread, true));
                fresh->at = unix_now();
                seat = fresh;
                seats.push_back(std::move(fresh));
            }
            seat_job = job_number;
        }
        seat->item.store(item, std::memory_order_relaxed);
        seat->seated.fetch_add(1, std::memory_order_relaxed);
        seat->turns.fetch_add(1, std::memory_order_relaxed);
    }
    void leave_seat()
    {
        if (seat_job != job_number)
            return;
        seat->seated.fetch_sub(1, std::memory_order_relaxed);
        seat->turns.fetch_add(1, std::memory_order_relaxed);
    }
};
void Bind::sit(const Place &place)
{
    if (here.job)
        here.job->leave_seat();
    here = place;
    if (here.job)
        here.job->take_seat(here.item);
}

Job::Job(std::string_view tool, std::string_view title, Stop stop)
    : exceptions(std::uncaught_exceptions())
{
    if (here.job)
    {
        info(std::string(tool) + " " + std::string(title));
        return;
    }
    auto made = std::make_shared<Core>();
    made->tool = tool;
    made->title = clean(plain_name(std::string(tool) + (title.empty() ? "" : " ") + std::string(title)));
    made->cancel = std::move(stop);
    made->last = made->title;
    made->pulse->title = made->title;
    made->pulse->moved = made->latest;
    wchar_t given[32768];
    if (const auto length = GetEnvironmentVariableW(L"RUT_JOB_LOG", given, DWORD(std::size(given)));
        length && length < std::size(given))
    {
        made->owner = false;
        made->shown = true;
        made->folder = given;
        std::lock_guard lock(made->mutex);
        made->open();
        made->write("worker", "in " + made->title);
    }
    else
    {
        {
            std::lock_guard lock(made->mutex);
            made->write("job", made->title, false);
        }
        made->watcher = std::thread([job = made.get()] { job->watch(); });
    }
    {
        auto &open = open_jobs();
        std::lock_guard lock(open.mutex);
        std::erase_if(open.jobs, [](const auto &job) { return job.expired(); });
        open.jobs.push_back(made);
    }
    core = std::move(made);
    here = {core.get(), 0};
    core->take_seat(0);
}
Job::~Job()
{
    if (!core)
        return;
    core->leave_seat();
    here = {};
    if (std::uncaught_exceptions() > exceptions)
    {
        std::lock_guard lock(core->mutex);
        if (core->reason.empty())
            core->reason = "it stopped with an error";
    }
    core->finish();
}
void Job::fail(std::string_view problem)
{
    auto *job = core.get(); // inside another job the outer one gets the error from the caller
    if (!job)
        return;
    std::lock_guard lock(job->mutex);
    if (job->cancelled())
        return;
    const std::string text(problem.empty() ? std::string_view("it failed without a reason") : problem);
    if (job->reason.empty())
        job->reason = clean(text);
    job->write("error", text, true);
}

Item::Item(std::string_view kind, std::string_view name, bool counted, bool alike) : core(here.job)
{
    if (!core)
        return;
    exceptions = std::uncaught_exceptions();
    Core::Row row;
    row.kind = plain_name(kind);
    row.name = clean(plain_name(name));
    row.outer = outer = here.item;
    row.counted = counted;
    row.alike = alike;
    row.clock = Clock::now();
    row.at = row.moved = unix_now();
    {
        std::lock_guard lock(core->mutex);
        id = ++core->next;
        ++core->kinds[row.kind].running;
        if (counted)
            row.nth = ++core->step_begun;
        core->write("start", core->label(row));
        core->items.emplace(id, std::move(row));
    }
    open = true;
    here.item = id;
    if (seat_job == core->job_number)
        seat->item.store(id, std::memory_order_relaxed);
}
Item::~Item()
{
    if (!open)
        return;
    if (std::uncaught_exceptions() > exceptions)
        fail("it stopped with an error");
    else
    {
        core->end_item(id, nullptr, notes.empty() ? notes : " " + plain_name(notes));
        open = false;
    }
    if (here.job == core)
        here.item = outer;
    if (seat_job == core->job_number)
        seat->item.store(outer, std::memory_order_relaxed);
}
void Item::note(std::string_view text)
{
    if (open)
        notes += (notes.empty() ? "" : ", ") + std::string(text);
}
void Item::fail(std::string_view problem)
{
    if (!open)
        return;
    const std::string text(problem.empty() ? std::string_view("it failed without a reason") : problem);
    core->end_item(id, &text, {});
    open = false;
    here.item = outer;
    if (seat_job == core->job_number)
        seat->item.store(outer, std::memory_order_relaxed);
}

void step(std::string_view name, std::size_t total, std::size_t done)
{
    if (!here.job)
        return;
    auto &job = *here.job;
    std::lock_guard lock(job.mutex);
    const auto said = plain_name(name);
    const bool begins = said != job.step_name || !done;
    if (begins)
    {
        job.step_name = said;
        job.step_at = unix_now();
    }
    else if (done != job.step_done)
        job.latest = std::max(job.latest, unix_now());
    job.step_total = total;
    job.step_done = done;
    if (begins)
        job.step_begun = done;
    if (!begins) // only the count of the same step
        return;
    job.write("step",
              "\"" + job.step_name + "\"" + (total ? " " + std::to_string(total) : "") +
                  (done ? " ready " + std::to_string(done) : ""),
              false);
}
namespace
{
void say(std::string_view mark, std::string_view text, bool visible)
{
    if (!here.job)
        return;
    std::lock_guard lock(here.job->mutex);
    here.job->write(mark, text, visible);
}
}
void info(std::string_view text)
{
    say("info", text, false);
}
void warn(std::string_view text)
{
    say("warn", text, false);
}
void error(std::string_view text)
{
    say("error", text, true);
}
void part(std::string_view name, double milliseconds)
{
    if (here.job)
        info(std::string(name) + " took " + number(milliseconds / 1000, 2) + " s");
}
void beat()
{
    if (here.job)
        here.job->beats.fetch_add(1, std::memory_order_relaxed);
}
std::shared_ptr<const Pulse> pulse()
{
    return here.job ? here.job->pulse : nullptr;
}
void close()
{
    std::vector<std::shared_ptr<Core>> jobs;
    {
        auto &open = open_jobs();
        std::lock_guard lock(open.mutex);
        for (const auto &job : open.jobs)
            if (auto now = job.lock())
                jobs.push_back(std::move(now));
    }
    for (const auto &job : jobs)
        job->close();
    // Not released: a thread of the job may still run, and the process ends now.
    new std::vector<std::shared_ptr<Core>>(std::move(jobs));
}
void waits_for(const std::shared_ptr<const Pulse> &other)
{
    if (!here.job || !other)
        return;
    std::lock_guard lock(here.job->mutex);
    auto &wait = here.job->waits[here.item];
    if (wait.other != other && other != here.job->pulse)
        here.job->write("info", "waits for \"" + other->title + "\"", false);
    wait = {other, unix_now()};
}
std::string folder()
{
    if (!here.job)
        return {};
    std::lock_guard lock(here.job->mutex);
    return utf8(here.job->folder);
}

void Loop::begin(const std::atomic<std::size_t> &at, std::size_t total)
{
    std::lock_guard lock(core->mutex);
    id = ++core->next;
    core->loops[id] = {&at, total, at.load(std::memory_order_relaxed), here.item};
}
void Loop::end()
{
    std::lock_guard lock(core->mutex);
    core->loops.erase(id);
}

Program::Program(unsigned long number, std::string_view command) : core(here.job), pid(number)
{
    if (!core)
        return;
    Core::Child child;
    auto program = command;
    if (!program.empty() && program.front() == '"')
        program = program.substr(1, program.find('"', 1) - 1);
    else
        program = program.substr(0, program.find(' '));
    child.name = program.substr(program.find_last_of("\\/") + 1);
    child.process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    child.moved = child.mark_at = unix_now();
    std::lock_guard lock(core->mutex);
    core->write("run", "process " + std::to_string(pid) + " " + plain_name(command), false);
    core->programs[pid] = std::move(child);
}
Program::~Program()
{
    if (!core)
        return;
    std::lock_guard lock(core->mutex);
    const auto found = core->programs.find(pid);
    if (found == core->programs.end())
        return;
    DWORD code = DWORD(result);
    if (result < 0 && found->second.process)
        GetExitCodeProcess(found->second.process, &code);
    core->write("exit",
                "process " + std::to_string(pid) + " " + found->second.name +
                    (code == STILL_ACTIVE ? std::string(" goes on without this job")
                                          : " exit code " + std::to_string(code)),
                false);
    if (found->second.process)
        CloseHandle(found->second.process);
    core->programs.erase(found);
}
void listen(void (*heard)(const std::string &, bool))
{
    listener = heard;
}
}
