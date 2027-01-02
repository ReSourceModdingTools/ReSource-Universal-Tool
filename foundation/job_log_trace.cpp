#include "foundation/part_version.hpp"
#include "job_log_trace.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>

RUT_ASIDE_FROM_PARTS(job_log_trace);

namespace fs = std::filesystem;

namespace rsr::job_log
{
namespace
{
// The numbers of rut_trace.py.
constexpr double kShort = 0.005;   // seconds: a shorter span is added up with its like
constexpr unsigned kMany = 2000;   // after this many lines for spans kShort doubles for this process, and so on
constexpr double kMoment = 0.01;   // seconds: a shorter wait only counts in its span
constexpr std::array<const char *, std::size_t(Cause::count)> kCauses{"memory",  "core",   "lock",  "disk", "program",
                                                                      "result", "sleep", "gpu", "start"};
using Buffer = rapidjson::StringBuffer;

// The sink of this thread in the job it recorded for last.
thread_local std::uint64_t sink_job = 0;
thread_local void *sink_mine = nullptr;

class Row // 1 line of JSON
{
  public:
    explicit Row(const char *kind) : w_(text_)
    {
        w_.StartObject();
        put("k", kind);
    }
    Row &put(const char *key, std::string_view value)
    {
        w_.Key(key);
        w_.String(value.data(), rapidjson::SizeType(value.size()));
        return *this;
    }
    Row &put(const char *key, const char *value) { return put(key, std::string_view(value)); }
    Row &put(const char *key, const std::string &value) { return put(key, std::string_view(value)); }
    Row &put(const char *key, double value, int digits = 4)
    {
        w_.Key(key);
        const double steps = std::pow(10., digits);
        w_.Double(std::round(value * steps) / steps);
        return *this;
    }
    Row &put(const char *key, std::uint64_t value)
    {
        w_.Key(key);
        w_.Uint64(value);
        return *this;
    }
    Row &none(const char *key)
    {
        w_.Key(key);
        w_.Null();
        return *this;
    }
    Row &raw(const char *key, std::string_view json)
    {
        w_.Key(key);
        w_.RawValue(json.data(), json.size(), rapidjson::kObjectType);
        return *this;
    }
    Row &waits(const Waits &waits)
    {
        w_.Key("x");
        w_.StartObject();
        for (std::size_t n = 0; n < waits.size(); ++n)
            if (waits[n] > 0)
            {
                w_.Key(kCauses[n]);
                w_.Double(std::round(waits[n] * 1e4) / 1e4);
            }
        w_.EndObject();
        return *this;
    }
    auto &writer() { return w_; }
    std::string line()
    {
        w_.EndObject();
        return std::string(text_.GetString(), text_.GetSize()) + "\n";
    }

  private:
    Buffer text_;
    rapidjson::Writer<Buffer> w_;
};
std::uint64_t ticks(const FILETIME &t)
{
    return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}
struct Counters
{
    std::uint64_t birth = 0, read = 0, written = 0, memory = 0, most = 0;
    double cpu = 0;
};
std::optional<Counters> counters_of(HANDLE process)
{
    FILETIME made{}, ended{}, kernel{}, user{};
    if (!process || !GetProcessTimes(process, &made, &ended, &kernel, &user))
        return {};
    Counters out;
    out.birth = ticks(made);
    out.cpu = double(ticks(kernel) + ticks(user)) / 1e7;
    if (IO_COUNTERS io{}; GetProcessIoCounters(process, &io))
        out.read = io.ReadTransferCount, out.written = io.WriteTransferCount;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof memory))
        out.memory = memory.PrivateUsage, out.most = memory.PeakPagefileUsage;
    return out;
}
unsigned long parent_of_this()
{
    PROCESS_BASIC_INFORMATION about{};
    using Ask = NTSTATUS(NTAPI *)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
    static const auto ask = reinterpret_cast<Ask>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!ask || ask(GetCurrentProcess(), ProcessBasicInformation, &about, sizeof about, nullptr) < 0)
        return 0;
    return (unsigned long)(reinterpret_cast<std::uintptr_t>(about.Reserved3)); // InheritedFromUniqueProcessId
}
// "C:\...\modules\ReBuild\map_x.cpp", line 12 of "void __cdecl a::b(int)" is modules/ReBuild/map_x.cpp:12 b.
const std::string &place_of(const std::source_location &where)
{
    // Each place in the code is put into words once per thread.
    thread_local std::map<std::tuple<const char *, unsigned, const char *>, std::string> known;
    auto &text = known[{where.file_name(), where.line(), where.function_name()}];
    if (!text.empty())
        return text;
    static const std::string root = [] {
        std::string file = std::source_location::current().file_name(); // <root>/foundation/job_log_trace.cpp
        std::replace(file.begin(), file.end(), '\\', '/');
        const auto at = file.rfind("foundation/job_log_trace.cpp");
        return at == file.npos ? std::string() : file.substr(0, at);
    }();
    std::string file = where.file_name();
    std::replace(file.begin(), file.end(), '\\', '/');
    if (!root.empty() && file.size() > root.size() && _strnicmp(file.c_str(), root.c_str(), root.size()) == 0)
        file.erase(0, root.size());
    return text = file + ":" + std::to_string(where.line()) + " " + work_name(where);
}
std::string hex(std::string_view text)
{
    std::uint64_t value = 14695981039346656037ull;
    for (const char c : text)
        value = (value ^ std::uint8_t(c)) * 1099511628211ull;
    char out[20];
    std::snprintf(out, sizeof out, "%016llx", (unsigned long long)(value));
    return out;
}
}
Cause cause_of(std::string_view name)
{
    const auto at = std::find(kCauses.begin(), kCauses.end(), name);
    return at == kCauses.end() ? Cause::lock : Cause(at - kCauses.begin());
}
double Trace::clock()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
double Trace::thread_cpu()
{
    FILETIME made{}, ended{}, kernel{}, user{};
    return GetThreadTimes(GetCurrentThread(), &made, &ended, &kernel, &user) ? double(ticks(kernel) + ticks(user)) / 1e7 : 0;
}
bool Trace::wanted()
{
    wchar_t value[4]{};
    return !(GetEnvironmentVariableW(L"RUT_JOB_TRACE", value, 4) == 1 && value[0] == L'0');
}
Trace::Trace(bool owner, std::string name, std::string command, std::uint64_t job, std::atomic<std::uint64_t> &numbers)
    : owner_(owner), job_(job), name_(std::move(name)), command_(std::move(command)),
      tag_("c" + std::to_string(GetCurrentProcessId()) + "x" + std::to_string(job)),
      numbers_(numbers)
{
    if (const auto now = counters_of(GetCurrentProcess()))
        used_[GetCurrentProcessId()] = {now->birth, owner ? now->read : 0, owner ? now->written : 0, 0};
}
std::string Trace::number(std::uint64_t id) const
{
    return tag_ + "." + std::to_string(id);
}
Trace::Sink &Trace::mine()
{
    if (sink_job == job_)
        return *static_cast<Sink *>(sink_mine);
    std::lock_guard lock(mutex_);
    // A thread that helps several jobs in turn finds its sink again. The number of an ended thread can come back: what
    // the new one adds lies later in time, so both can share the sink.
    const auto found = std::find_if(sinks_.begin(), sinks_.end(), [me = GetCurrentThreadId()](const auto &s) { return s->thread == me; });
    if (found == sinks_.end())
    {
        sinks_.push_back(std::make_shared<Sink>());
        sinks_.back()->thread = GetCurrentThreadId();
        sink_mine = sinks_.back().get();
    }
    else
        sink_mine = found->get();
    sink_job = job_;
    return *static_cast<Sink *>(sink_mine);
}
std::string Trace::row(const Live &live, double ended, double cpu, const Waits &waits, unsigned long thread, bool failed) const
{
    Row r("s");
    r.put("i", number(live.id));
    if (live.id)
        r.put("u", number(live.outer));
    else
        r.none("u");
    r.put("ty", live.type).put("n", live.name).put("t", std::uint64_t(thread)).put("b", live.began).put("e", ended);
    if (cpu >= 0)
        r.put("c", cpu);
    else
        r.none("c");
    r.waits(waits);
    if (!live.works.empty())
        r.put("w", live.works);
    if (!live.place.empty())
        r.put("a", live.place);
    if (failed)
        r.put("fail", std::uint64_t(1));
    return r.line();
}
void Trace::tell(Sink &sink, const Live &live, double ended, double cpu, const Waits &waits, bool failed)
{
    const double brief = live.id ? std::ldexp(kShort, int(spans_.load(std::memory_order_relaxed) / kMany)) : 0;
    if (ended - live.began >= brief)
    {
        spans_.fetch_add(1, std::memory_order_relaxed);
        auto text = row(live, ended, cpu, waits, sink.thread, failed);
        std::lock_guard lock(sink.mutex);
        sink.rows += text;
        return;
    }
    std::lock_guard lock(sink.mutex);
    auto &sum = sink.sums[{live.type, live.name, live.place, number(live.outer)}];
    if (!sum.count++)
        sum.first = live.began;
    sum.until = ended;
    sum.seconds += ended - live.began;
    sum.cpu += cpu;
    for (std::size_t n = 0; n < waits.size(); ++n)
        sum.waits[n] += waits[n];
}
void Trace::begin(const char *type, std::uint64_t id, std::string_view name, std::string_view works, std::uint64_t outer,
                  const std::source_location &where)
{
    auto &sink = mine();
    sink.live.push_back({id, outer, type, std::string(name), std::string(works), where.line() ? place_of(where) : std::string(), clock(),
                         thread_cpu(), sink.waits});
}
void Trace::end(std::uint64_t id, bool failed)
{
    auto &sink = mine();
    if (std::none_of(sink.live.begin(), sink.live.end(), [id](const Live &live) { return live.id == id; }))
        return;
    const double now = clock(), cpu = thread_cpu();
    for (bool last = false; !last;) // what lies inside ends with it
    {
        const auto live = std::move(sink.live.back());
        sink.live.pop_back();
        last = live.id == id;
        Waits waits = sink.waits;
        for (std::size_t n = 0; n < waits.size(); ++n)
            waits[n] -= live.waits[n];
        if (live.id || !last)
            tell(sink, live, now, cpu - live.cpu, waits, failed && last);
        else // the job itself: with what the process used in all
        {
            auto text = row(live, now, cpu - live.cpu, waits, sink.thread, failed);
            if (const auto all = counters_of(GetCurrentProcess()))
            {
                char more[120];
                std::snprintf(more, sizeof more, ",\"m\":%llu,\"pc\":%.4f}\n", (unsigned long long)(all->most), all->cpu);
                text.replace(text.size() - 2, 2, more);
            }
            std::lock_guard lock(sink.mutex);
            sink.rows += text;
        }
    }
}
void Trace::step(std::string_view name)
{
    auto &sink = mine();
    const double now = clock(), cpu = thread_cpu();
    std::lock_guard lock(mutex_);
    if (step_.id)
    {
        const bool same = step_thread_ == sink.thread;
        Waits waits{};
        if (same)
            for (std::size_t n = 0; n < waits.size(); ++n)
                waits[n] = sink.waits[n] - step_.waits[n];
        rows_ += row(step_, now, same ? cpu - step_.cpu : -1, waits, step_thread_, false);
    }
    step_ = {};
    if (name.empty())
        return;
    step_ = {++numbers_, 0, "step", std::string(name), "", "", now, cpu, sink.waits};
    step_thread_ = sink.thread;
    rows_ += Row("b").put("i", number(step_.id)).put("u", number(0)).put("ty", "step").put("n", name)
                 .put("t", std::uint64_t(sink.thread)).put("b", now).line();
}
void Trace::program_begun(std::uint64_t id, std::uint64_t outer, std::string_view name, std::string_view works, unsigned long pid)
{
    auto &sink = mine();
    auto text = Row("b").put("i", number(id)).put("u", number(outer)).put("ty", "program").put("n", name).put("w", works)
                    .put("t", std::uint64_t(sink.thread)).put("b", clock()).put("pid", std::uint64_t(pid)).line();
    std::lock_guard lock(sink.mutex);
    sink.rows += text;
}
void Trace::program(std::uint64_t id, std::uint64_t outer, std::string_view name, std::string_view works,
                    std::string_view command, unsigned long pid, void *process, long code, double began, double cpu_began,
                    const std::source_location &where)
{
    auto &sink = mine();
    const double now = clock();
    const auto &place = place_of(where);
    Row r("s");
    r.put("i", number(id)).put("u", number(outer)).put("ty", "program").put("n", name).put("w", works)
        .put("t", std::uint64_t(sink.thread)).put("b", began).put("e", now).put("a", place).put("key", hex(command))
        .put("pid", std::uint64_t(pid)).put("cmd", command.substr(0, 2000));
    if (const auto used = counters_of(process))
        r.put("c", used->cpu).put("r", used->read).put("z", used->written).put("m", used->most);
    else
        r.none("c");
    r.writer().Key("code");
    r.writer().Int64(code);
    auto text = r.line();
    {
        std::lock_guard lock(sink.mutex);
        sink.rows += text;
    }
    wait(Cause::program, name, {}, {}, id, began, now, std::max(0., now - began - std::max(0., thread_cpu() - cpu_began)), where);
}
void Trace::wait(Cause cause, std::string_view what, const std::string &holder, const Facts &facts, std::uint64_t target,
                 double began, double ended, double waited, const std::source_location &where)
{
    auto &sink = mine();
    sink.waits[std::size_t(cause)] += waited;
    if (ended - began < kMoment)
        return;
    Row r("w");
    r.put("t", std::uint64_t(sink.thread)).put("u", number(sink.live.empty() ? 0 : sink.live.back().id)).put("b", began)
        .put("e", ended).put("s", waited).put("c", kCauses[std::size_t(cause)]).put("a", place_of(where)).put("o", what);
    if (!holder.empty())
        r.put("h", holder);
    if (target)
        r.put("d", number(target));
    if (facts.need >= 0 || facts.promised >= 0)
    {
        r.writer().Key("f");
        r.writer().StartObject();
        for (const auto &[key, value] : {std::pair{"need", facts.need}, {"promised", facts.promised}, {"used", facts.used}, {"jobs", facts.jobs}})
            if (value >= 0)
            {
                r.writer().Key(key);
                r.writer().Uint64(std::uint64_t(value));
            }
        r.writer().EndObject();
    }
    auto text = r.line();
    std::lock_guard lock(sink.mutex);
    sink.rows += text;
}
void Trace::file(const char *what, std::string_view path, std::uint64_t size, std::int64_t version, std::string_view digest,
                 std::uint64_t bytes, double seconds, const std::source_location &where)
{
    auto &sink = mine();
    if (!digest.empty() && bytes < 65536)
        path = "small data", digest = {};
    sink.waits[std::size_t(Cause::disk)] += digest.empty() && path != "small data" ? seconds : 0;
    const auto state = path == "small data" ? std::string("null")
                       : digest.empty()     ? "[" + std::to_string(size) + "," + std::to_string(version) + "]"
                                            : "\"" + std::string(digest) + "\"";
    const auto &place = place_of(where);
    std::lock_guard lock(sink.mutex);
    auto &file = sink.files[{what, std::string(path), state}];
    ++file.count;
    file.bytes += bytes;
    file.seconds += seconds;
    ++file.places[place];
}
void Trace::look(double own, const std::vector<unsigned long> &programs, bool fresh)
{
    const double began = thread_cpu();
    std::lock_guard lock(mutex_);
    const auto me = GetCurrentProcessId();
    std::map<unsigned long, std::uint64_t> ask; // number, and the birth of the one that started it
    for (const auto pid : programs)
        ask.emplace(pid, 0);
    for (const auto &[pid, _] : used_)
        if (pid != me)
            ask.emplace(pid, 0);
    if (fresh && !ask.empty())
        if (const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); all != INVALID_HANDLE_VALUE)
        {
            std::multimap<unsigned long, unsigned long> children;
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof entry;
            for (BOOL more = Process32FirstW(all, &entry); more; more = Process32NextW(all, &entry))
                children.emplace(entry.th32ParentProcessID, entry.th32ProcessID);
            CloseHandle(all);
            std::vector<unsigned long> left;
            for (const auto &[pid, _] : ask)
                left.push_back(pid);
            while (!left.empty())
            {
                const auto [first, last] = children.equal_range(left.back());
                left.pop_back();
                for (auto at = first; at != last; ++at)
                    if (at->second != me && ask.emplace(at->second, 0).second)
                        left.push_back(at->second);
            }
        }
    Row r("look");
    Buffer each;
    rapidjson::Writer<Buffer> p(each);
    p.StartObject();
    std::uint64_t memory = 0;
    const auto add = [&](unsigned long pid, const Counters &now, double cpu) {
        auto &old = used_[pid];
        if (old.birth != now.birth) // its number belonged to another program before
            old = {now.birth, 0, 0, 0};
        const double more = std::max(0., cpu - old.cpu);
        const auto read = now.read - std::min(now.read, old.read), written = now.written - std::min(now.written, old.written);
        old = {now.birth, now.read, now.written, cpu};
        used_cpu_ += more, used_read_ += read, used_written_ += written, memory += now.memory;
        p.Key(std::to_string(pid).c_str());
        p.StartArray();
        p.Double(std::round(more * 1e4) / 1e4);
        p.Uint64(now.memory >> 20);
        p.Uint64(read);
        p.Uint64(written);
        p.EndArray();
    };
    if (const auto now = counters_of(GetCurrentProcess()))
        add(me, *now, own);
    for (const auto &[pid, _] : ask)
    {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        const auto now = counters_of(process);
        if (process)
            CloseHandle(process);
        if (now)
            add(pid, *now, now->cpu);
        else
            used_.erase(pid);
    }
    p.EndObject();
    r.put("b", clock()).put("c", used_cpu_).put("r", used_read_).put("z", used_written_)
        .put("m", memory >> 20).raw("p", {each.GetString(), each.GetSize()});
    rows_ += r.line();
    cost_ = cost_ + std::max(0., thread_cpu() - began);
}
void Trace::write(const fs::path &log_folder, bool last)
{
    std::lock_guard turn(disk_);
    const double began = thread_cpu();
    std::string out;
    std::vector<std::shared_ptr<Sink>> sinks;
    {
        std::lock_guard lock(mutex_);
        out.swap(rows_);
        sinks = sinks_;
    }
    for (const auto &sink : sinks)
    {
        decltype(sink->sums) sums;
        decltype(sink->files) files;
        {
            std::lock_guard lock(sink->mutex);
            out += sink->rows;
            sink->rows.clear();
            sums.swap(sink->sums);
            files.swap(sink->files);
        }
        for (const auto &[key, sum] : sums)
            out += Row("z").put("ty", key[0]).put("n", key[1]).put("a", key[2]).put("u", key[3]).put("key", "")
                       .put("t", std::uint64_t(sink->thread)).put("c", sum.cpu).put("s", sum.seconds, 5).put("m", sum.count)
                       .waits(sum.waits).raw("g", "{}").put("b", sum.first).put("e", sum.until).line();
        for (const auto &[key, file] : files)
        {
            Row r("f");
            r.put("o", std::get<0>(key)).put("p", std::get<1>(key)).raw("v", std::get<2>(key)).put("n", file.count)
                .put("z", file.bytes).put("s", file.seconds, 5);
            r.writer().Key("a");
            r.writer().StartObject();
            for (const auto &[place, count] : file.places)
            {
                r.writer().Key(place.c_str());
                r.writer().Uint64(count);
            }
            r.writer().EndObject();
            out += r.line();
        }
    }
    if (out.empty() && !last)
        return;
    std::error_code ec;
    if (!fs::is_directory(log_folder, ec)) // a short command that leaves no log
        return;
    if (!headed_)
    {
        Row r("head");
        r.put("i", tag_).put("pid", std::uint64_t(GetCurrentProcessId())).put("parent", std::uint64_t(parent_of_this()))
            .put("owner", std::uint64_t(owner_)).put("name", name_).put("clock", began_)
            .put("t", std::uint64_t(sinks.empty() ? 0 : sinks.front()->thread))
            .put("unix", std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() - (clock() - began_))
            .put("cores", std::uint64_t(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS))).put("lang", "c++");
        r.writer().Key("cmd");
        r.writer().StartArray();
        r.writer().String(command_.c_str());
        r.writer().EndArray();
        out.insert(0, r.line());
        fs::create_directories(log_folder / "trace", ec);
    }
    cost_ = cost_ + std::max(0., thread_cpu() - began);
    out += Row("own").put("s", cost_.load()).put("b", clock(), 3).line();
    const HANDLE file = CreateFileW((log_folder / "trace" / (std::to_string(GetCurrentProcessId()) + "-" + tag_ + ".jsonl")).c_str(),
                                    FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD wrote = 0;
    headed_ = WriteFile(file, out.data(), DWORD(out.size()), &wrote, nullptr) || headed_;
    CloseHandle(file);
}
}
