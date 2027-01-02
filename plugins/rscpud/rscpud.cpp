// ReSource CPU Debug: process-local sampler, with a separate shared-overlay panel.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <dbghelp.h>
#include <rapidjson/document.h>
#include <rapidjson/writer.h>
#include <rapidjson/stringbuffer.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
#include <map>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <string>
#include <thread>
#include <chrono>
#include <cmath>
#include "../../foundation/plugin_output.hpp"
#include "../../foundation/runtime_diagnostics/sources/RSCPUD/rscpud_api.hpp"
namespace fs = std::filesystem;
namespace
{
using W = rapidjson::Writer<rapidjson::StringBuffer>;
struct Frame
{
    uint64_t qpc, ordinal;
    double milliseconds;
};
struct Module
{
    uint64_t base, size;
    std::string path;
};
struct Probe
{
    std::vector<uint64_t> frames;
    uint32_t count{}, error{}, limited{}, previousSuspendCount{};
    uint64_t suspendedUs{};
};
std::mutex stateMutex, frameMutex;
std::once_flag initialized;
RSCPUDOptions options, captureOptions;
RSCPUDStatus status;
fs::path root, lastCapture;
std::atomic<bool> running{}, cancel{};
std::atomic<uint64_t> frameOrdinal{}, lastFrameQpc{};
std::atomic<double> lastFrameMs{};
std::vector<Frame> pendingFrames;
uint64_t frequency{};
HANDLE captureThread{};
std::atomic<DWORD> samplerTid{};
std::atomic<bool> watchdogEnabled{true}, stallLatched{}, automaticCapture{};
std::atomic<uint32_t> watchdogDelayMs{5000}, watchdogSuppression{}, normalFrames{};
std::atomic<uint64_t> triggerLastPresent{};
std::once_flag watchdogStarted;
bool StartCapture(bool automatic);
DWORD WINAPI WatchdogWorker(void *);

struct ThreadHandles
{
    std::map<DWORD, HANDLE> handles;
    std::map<DWORD, std::string> names;
    ~ThreadHandles()
    {
        for (auto &item : handles)
            CloseHandle(item.second);
    }
};
uint64_t Qpc()
{
    LARGE_INTEGER x{};
    QueryPerformanceCounter(&x);
    return uint64_t(x.QuadPart);
}
std::string Utf8(const wchar_t *text)
{
    if (!text || !*text)
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1)
        return {};
    std::string s(size_t(n), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, s.data(), n, nullptr, nullptr);
    s.pop_back();
    return s;
}
std::string Hex(uint64_t x)
{
    std::ostringstream s;
    s << std::hex << x;
    return s.str();
}
uint64_t Time(const FILETIME &x)
{
    return (uint64_t(x.dwHighDateTime) << 32) | x.dwLowDateTime;
}
void Message(const std::string &s)
{
    std::lock_guard lock(stateMutex);
    strncpy_s(status.message, s.c_str(), _TRUNCATE);
}
void Field(W &w, const char *k, const std::string &v)
{
    w.Key(k);
    w.String(v.c_str(), rapidjson::SizeType(v.size()));
}
void Field(W &w, const char *k, uint64_t v)
{
    w.Key(k);
    w.Uint64(v);
}
void Field(W &w, const char *k, double v)
{
    w.Key(k);
    if (std::isfinite(v))
        w.Double(v);
    else
        w.Null();
}
void WriteOptions()
{
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    Field(w, "version", uint64_t(1));
    Field(w, "sampleIntervalMs", uint64_t(options.sampleIntervalMs));
    Field(w, "durationMs", uint64_t(options.durationMs));
    Field(w, "maxStackDepth", uint64_t(options.maxStackDepth));
    Field(w, "maxThreads", uint64_t(options.maxThreads));
    Field(w, "maxPayloadMiB", uint64_t(options.maxPayloadMiB));
    Field(w, "suspendBudgetUs", uint64_t(options.suspendBudgetUs));
    Field(w, "mode", uint64_t(options.mode));
    Field(w, "frameCount", uint64_t(options.frameCount));
    Field(w, "staggerDelayMs", uint64_t(options.staggerDelayMs));
    Field(w, "resolveLocalSymbols", uint64_t(options.resolveLocalSymbols));
    Field(w, "watchdogEnabled", uint64_t(watchdogEnabled.load()));
    Field(w, "watchdogDelayMs", uint64_t(watchdogDelayMs.load()));
    w.EndObject();
    std::ofstream(plugin_output::own_file(root / "settings.json")) << b.GetString();
}
void Initialize()
{
    std::call_once(initialized, [] {
        plugin_output::start("RSCPUD");
        plugin_output::value("capture", [] { return running ? "running" : "idle"; });
        plugin_output::value("watchdog", [] { return watchdogEnabled ? "on" : "off"; });
        plugin_output::value("watchdog_delay_ms", [] { return std::to_string(watchdogDelayMs); });
        plugin_output::value("frames", [] { return std::to_string(frameOrdinal); });
        plugin_output::value("last_frame_ms", [] { return std::to_string(lastFrameMs); });
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, 32768);
        root = fs::path(exe).parent_path() / "platform/RSCPUD";
        fs::create_directories(root);
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        frequency = uint64_t(f.QuadPart);
        std::ifstream input(root / "settings.json");
        if (input)
        {
            std::string data((std::istreambuf_iterator<char>(input)), {});
            rapidjson::Document d;
            d.Parse(data.c_str());
            if (d.IsObject())
            {
                auto read = [&d](const char *key, uint32_t &value) {
                    auto member = d.FindMember(key);
                    if (member != d.MemberEnd() && member->value.IsUint())
                        value = member->value.GetUint();
                };
                read("sampleIntervalMs", options.sampleIntervalMs);
                read("durationMs", options.durationMs);
                read("maxStackDepth", options.maxStackDepth);
                read("maxThreads", options.maxThreads);
                read("maxPayloadMiB", options.maxPayloadMiB);
                read("suspendBudgetUs", options.suspendBudgetUs);
                read("mode", options.mode);
                read("frameCount", options.frameCount);
                read("staggerDelayMs", options.staggerDelayMs);
                read("resolveLocalSymbols", options.resolveLocalSymbols);
                uint32_t enabled = watchdogEnabled ? 1 : 0, delay = watchdogDelayMs;
                read("watchdogEnabled", enabled);
                read("watchdogDelayMs", delay);
                watchdogEnabled = enabled != 0;
                watchdogDelayMs = std::max(delay, 1u);
            }
        }
        strcpy_s(status.message, "Ready. Open the RSCPUD panel in ReSourceGraphicsDebug to capture.");
    });
}
RSCPUDOptions Normalize(RSCPUDOptions o)
{
    o.size = sizeof(o);
    o.version = 1;
    // Only validity rules: every count, period and budget is at least 1; mode is one of the 3 capture modes.
    for (auto *v : {&o.sampleIntervalMs, &o.durationMs, &o.maxStackDepth, &o.maxThreads, &o.maxPayloadMiB,
                    &o.suspendBudgetUs, &o.frameCount, &o.staggerDelayMs})
        *v = std::max(*v, 1u);
    o.mode = std::min(o.mode, 2u);
    o.resolveLocalSymbols = !!o.resolveLocalSymbols;
    return o;
}
// All allocation, file IO, module lookup and symbol work happen AFTER resume.
// This helper owns no C++ objects with destructors, so SEH finally can guarantee resume.
// End of the reserved stack region that holds rsp: the unwinder never walks past it.
uint64_t StackEnd(uint64_t rsp)
{
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(reinterpret_cast<void *>(rsp), &m, sizeof m))
        return rsp;
    const auto base = m.AllocationBase;
    uint64_t at = uint64_t(m.BaseAddress) + m.RegionSize;
    while (VirtualQuery(reinterpret_cast<void *>(at), &m, sizeof m) && m.AllocationBase == base)
        at += m.RegionSize;
    return at;
}
void ProbeThread(HANDLE thread, Probe *result, uint32_t depth, uint32_t budgetUs, uint64_t freq)
{
    bool suspended = false;
    CONTEXT c{};
    c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    uint64_t start = 0;
    __try
    {
        __try
        {
            DWORD previous = SuspendThread(thread);
            if (previous == DWORD(-1))
            {
                result->error = GetLastError();
                __leave;
            }
            result->previousSuspendCount = previous;
            suspended = true;
            start = Qpc();
            if (!GetThreadContext(thread, &c))
            {
                result->error = GetLastError();
                __leave;
            }
            uint64_t firstRsp = c.Rsp, stackEnd = StackEnd(c.Rsp), lastRip = 0, lastRsp = 0;
            for (uint32_t i = 0; i < depth && c.Rip; i++)
            {
                if (c.Rsp < firstRsp || c.Rsp >= stackEnd || c.Rip == lastRip && c.Rsp == lastRsp)
                {
                    result->limited = 1;
                    break;
                }
                result->frames[result->count++] = c.Rip;
                lastRip = c.Rip;
                lastRsp = c.Rsp;
                if ((Qpc() - start) * 1000000 / freq >= budgetUs)
                {
                    result->limited = 1;
                    break;
                }
                DWORD64 imageBase{};
                auto entry = RtlLookupFunctionEntry(c.Rip, &imageBase, nullptr);
                if (entry)
                {
                    PVOID handlerData{};
                    DWORD64 establisher{};
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, c.Rip, entry, &c, &handlerData, &establisher,
                                     nullptr);
                }
                else
                {
                    DWORD64 next{};
                    SIZE_T read{};
                    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(c.Rsp), &next, sizeof(next),
                                           &read) ||
                        read != sizeof(next))
                    {
                        result->error = GetLastError();
                        break;
                    }
                    c.Rip = next;
                    c.Rsp += 8;
                }
            }
        }
        __finally
        {
            if (suspended)
            {
                result->suspendedUs = (Qpc() - start) * 1000000 / freq;
                if (ResumeThread(thread) == DWORD(-1) && !result->error)
                    result->error = GetLastError();
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        result->error = GetExceptionCode();
    }
}
std::vector<Module> Modules()
{
    std::vector<Module> result;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (s == INVALID_HANDLE_VALUE)
        return result;
    MODULEENTRY32W e{sizeof(e)};
    if (Module32FirstW(s, &e))
        do
        {
            result.push_back({uint64_t(e.modBaseAddr), e.modBaseSize, Utf8(e.szExePath)});
        } while (Module32NextW(s, &e));
    CloseHandle(s);
    return result;
}
std::vector<DWORD> Threads(uint32_t maxThreads, DWORD excluded, uint32_t &dropped)
{
    std::vector<DWORD> result;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (s == INVALID_HANDLE_VALUE)
        return result;
    THREADENTRY32 e{sizeof(e)};
    if (Thread32First(s, &e))
        do
        {
            if (e.th32OwnerProcessID == GetCurrentProcessId() && e.th32ThreadID != excluded)
            {
                if (result.size() < maxThreads)
                    result.push_back(e.th32ThreadID);
                else
                    dropped++;
            }
        } while (Thread32Next(s, &e));
    CloseHandle(s);
    return result;
}
std::string ThreadName(HANDLE thread)
{
    using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);
    static auto get =
        reinterpret_cast<GetDescription>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    if (!get)
        return {};
    PWSTR p{};
    if (FAILED(get(thread, &p)))
        return {};
    auto s = Utf8(p);
    LocalFree(p);
    return s;
}
struct Symbolizer
{
    HANDLE process{};
    bool available{};
    std::vector<Module> modules;
    std::unordered_map<uint64_t, uint32_t> ids;
    std::ofstream out;
    Symbolizer(const fs::path &p, bool enabled) : modules(Modules()), out(p / "addresses.jsonl")
    {
        std::sort(modules.begin(), modules.end(), [](const Module &a, const Module &b) { return a.base < b.base; });
        if (enabled)
        {
            process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, GetCurrentProcessId());
            if (process)
                available = SymInitializeW(process, L"", TRUE) != FALSE;
        }
    }
    ~Symbolizer()
    {
        if (available)
            SymCleanup(process);
        if (process)
            CloseHandle(process);
    }
    uint32_t Address(uint64_t pc)
    {
        auto known = ids.find(pc);
        if (known != ids.end())
            return known->second;
        uint32_t id = uint32_t(ids.size());
        ids.emplace(pc, id);
        rapidjson::StringBuffer b;
        W w(b);
        w.StartObject();
        Field(w, "id", uint64_t(id));
        Field(w, "address", "0x" + Hex(pc));
        // Modules are sorted by base and never overlap: the owner is the last module starting at or below pc.
        auto m = std::upper_bound(modules.begin(), modules.end(), pc,
                                  [](uint64_t value, const Module &item) { return value < item.base; });
        if (m != modules.begin() && pc - std::prev(m)->base < std::prev(m)->size)
        {
            --m;
            Field(w, "module", m->path);
            Field(w, "moduleBase", "0x" + Hex(m->base));
            Field(w, "rva", "0x" + Hex(pc - m->base));
        }
        if (available)
        {
            alignas(SYMBOL_INFO) unsigned char storage[sizeof(SYMBOL_INFO) + 2048]{};
            auto symbol = reinterpret_cast<SYMBOL_INFO *>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 2047;
            DWORD64 disp{};
            if (SymFromAddr(process, pc, &disp, symbol))
            {
                Field(w, "symbol", std::string(symbol->Name, symbol->NameLen));
                Field(w, "displacement", uint64_t(disp));
            }
            IMAGEHLP_LINE64 line{sizeof(line)};
            DWORD displacement{};
            if (SymGetLineFromAddr64(process, pc, &displacement, &line))
            {
                Field(w, "sourceFile", line.FileName ? line.FileName : "");
                Field(w, "sourceLine", uint64_t(line.LineNumber));
            }
        }
        w.EndObject();
        out << b.GetString() << '\n';
        return id;
    }
};
std::string EscapeHtml(const std::string &s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '&')
            o += "&amp;";
        else if (c == '<')
            o += "&lt;";
        else if (c == '>')
            o += "&gt;";
        else if (c == '\"')
            o += "&quot;";
        else
            o += c;
    }
    return o;
}
struct ThreadTotal
{
    std::string name;
    uint64_t cpu{}, pause{}, samples{}, errors{};
};
void SaveHtml(const fs::path &p, const RSCPUDStatus &s, const std::map<DWORD, ThreadTotal> &totals)
{
    std::vector<std::pair<DWORD, ThreadTotal>> rows(totals.begin(), totals.end());
    std::sort(rows.begin(), rows.end(), [](auto &a, auto &b) { return a.second.cpu > b.second.cpu; });
    std::ofstream f(p / "report.html");
    f << "<!doctype html><meta charset=\"utf-8\"><title>RSCPUD capture</title><style>"
         "body{font:15px system-ui;background:#171c24;color:#eef;margin:32px}"
         "td,th{padding:8px;border-bottom:1px solid #445}table{border-collapse:collapse}"
         "</style><h1>RSCPUD CPU capture</h1><p>"
      << s.samples << " samples; " << s.frames << " selected frame markers; " << s.errors
      << " diagnostic errors.</p><p>Own-process sampled stacks and CPU deltas. Sampling perturbs scheduling. "
         "A sampled waiting frame does not establish lock ownership. "
         "No complete scheduler or allocation trace is claimed.</p><table><tr><th>TID</th><th>Name</th>"
         "<th>Samples</th><th>CPU delta ms</th><th>Suspended microseconds</th><th>Errors</th></tr>";
    for (auto &item : rows)
    {
        auto &t = item.second;
        f << "<tr><td>" << item.first << "</td><td>" << EscapeHtml(t.name) << "</td><td>" << t.samples << "</td><td>"
          << double(t.cpu) / 10000 << "</td><td>" << t.pause << "</td><td>" << t.errors << "</td></tr>";
    }
    f << "</table><p>manifest.json, samples.jsonl, frames.jsonl and addresses.jsonl retain the full "
         "machine-readable diagnostics.</p>";
}
void SaveManifest(const fs::path &p, const RSCPUDOptions &o, const RSCPUDStatus &s, const std::vector<Module> &modules,
                  uint64_t begin, uint64_t end, const char *reason, bool symbols)
{
    rapidjson::StringBuffer b;
    W w(b);
    w.StartObject();
    Field(w, "tool", "RSCPUD");
    Field(w, "trigger", automaticCapture ? "presentation_stall" : "manual");
    Field(w, "triggerLastPresentQpc", triggerLastPresent.load());
    Field(w, "watchdogThresholdMs", uint64_t(watchdogDelayMs.load()));
    Field(w, "schema", uint64_t(1));
    Field(w, "processId", uint64_t(GetCurrentProcessId()));
    Field(w, "qpcFrequency", frequency);
    Field(w, "startQpc", begin);
    Field(w, "endQpc", end);
    Field(w, "reason", reason);
    Field(w, "samples", uint64_t(s.samples));
    Field(w, "selectedFrames", uint64_t(s.frames));
    Field(w, "dropped", uint64_t(s.dropped));
    Field(w, "errors", uint64_t(s.errors));
    Field(w, "bytes", s.bytes);
    Field(w, "localSymbolsAvailable", uint64_t(symbols));
    Field(w, "intervalMs", uint64_t(o.sampleIntervalMs));
    Field(w, "durationMs", uint64_t(o.durationMs));
    Field(w, "mode", uint64_t(o.mode));
    Field(w, "requestedFrames", uint64_t(o.frameCount));
    Field(w, "frameDelayMs", uint64_t(o.staggerDelayMs));
    Field(w, "maxStackDepth", uint64_t(o.maxStackDepth));
    Field(w, "suspendBudgetUs", uint64_t(o.suspendBudgetUs));
    Field(w, "budgetMiB", uint64_t(o.maxPayloadMiB));
    w.Key("modules");
    w.StartArray();
    for (auto &m : modules)
    {
        w.StartObject();
        Field(w, "path", m.path);
        Field(w, "base", "0x" + Hex(m.base));
        Field(w, "size", m.size);
        w.EndObject();
    }
    w.EndArray();
    Field(w, "limitations",
          "Own-process sampling; each target thread is briefly suspended then resumed before "
          "allocation/symbolization. Sampling perturbs scheduling. Native x64 unwind data is used; leaf returns are "
          "read explicitly. No inferred lock ownership, allocations, complete scheduler events, remote process "
          "access, or full memory dump. Missing symbols and unwind limits remain explicit. Symbol lookup configures "
          "no symbol server.");
    w.EndObject();
    std::ofstream f(p / "manifest.json");
    f << b.GetString();
    if (!f)
        throw std::runtime_error("Failed to write CPU capture manifest.");
}
DWORD WINAPI CaptureWorker(void *)
{
    samplerTid = GetCurrentThreadId();
    RSCPUDOptions o;
    {
        std::lock_guard lock(stateMutex);
        o = Normalize(captureOptions);
    }
    uint64_t begin = Qpc();
    fs::path folder;
    try
    {
        folder = root / ("capture-" + std::to_string(GetTickCount64()));
        fs::create_directories(folder);
        lastCapture = folder;
        {
            std::lock_guard lock(stateMutex);
            status = RSCPUDStatus{};
            status.active = 1;
            strncpy_s(status.outputPath, Utf8(folder.c_str()).c_str(), _TRUNCATE);
            strcpy_s(status.message, "Capturing CPU stacks and frame markers.");
        }
        Symbolizer symbols(folder, o.resolveLocalSymbols != 0);
        ThreadHandles cached;
        std::vector<DWORD> cachedTids;
        uint64_t threadRefresh = 0;
        std::ofstream samples(folder / "samples.jsonl"), framesFile(folder / "frames.jsonl");
        if (!samples || !framesFile || !symbols.out)
            throw std::runtime_error("Could not create CPU capture output files.");
        std::map<DWORD, uint64_t> priorThread;
        std::map<DWORD, ThreadTotal> totals;
        uint64_t priorProcess = 0, priorSample = 0;
        uint64_t next = begin, lastSelected = 0;
        const char *reason = "duration_complete";
        SYSTEM_INFO sys{};
        GetSystemInfo(&sys);
        uint32_t logical = std::max<DWORD>(1, sys.dwNumberOfProcessors);
        while (!cancel)
        {
            uint64_t now = Qpc();
            uint64_t elapsed = (now - begin) * 1000 / frequency;
            if (o.mode == 0 && elapsed >= o.durationMs)
                break;
            if (o.mode != 0 && elapsed > uint64_t(o.staggerDelayMs) * o.frameCount + 60000)
            {
                reason = "frame_timeout";
                break;
            }
            std::vector<Frame> markers;
            {
                std::lock_guard lock(frameMutex);
                markers.swap(pendingFrames);
            }
            bool selected = o.mode == 0;
            uint32_t accepted = 0, previousFrames = 0;
            {
                std::lock_guard lock(stateMutex);
                previousFrames = status.frames;
            }
            for (auto &m : markers)
            {
                rapidjson::StringBuffer fb;
                W fw(fb);
                fw.StartObject();
                Field(fw, "qpc", m.qpc);
                Field(fw, "ordinal", m.ordinal);
                Field(fw, "milliseconds", m.milliseconds);
                bool choose = (o.mode == 0 || previousFrames + accepted < o.frameCount) &&
                              (o.mode == 0 || !lastSelected || o.mode == 1 ||
                               (m.qpc - lastSelected) * 1000 / frequency >= o.staggerDelayMs);
                if (choose)
                {
                    lastSelected = m.qpc;
                    selected = true;
                    accepted++;
                }
                Field(fw, "selected", uint64_t(choose));
                fw.EndObject();
                framesFile << fb.GetString() << '\n';
            }
            {
                std::lock_guard lock(stateMutex);
                status.frames += accepted;
                status.elapsedMs = elapsed;
                status.lastFrameMs = lastFrameMs.load();
            }
            if (uint64_t(samples.tellp()) + uint64_t(framesFile.tellp()) + uint64_t(symbols.out.tellp()) >=
                uint64_t(o.maxPayloadMiB) * 1024 * 1024)
            {
                reason = "output_budget";
                break;
            }
            if (!selected || (o.mode == 0 && now < next))
            {
                Sleep(1);
                continue;
            }
            next = now + uint64_t(o.sampleIntervalMs) * frequency / 1000;
            rapidjson::StringBuffer b;
            W w(b);
            w.StartObject();
            Field(w, "qpc", now);
            Field(w, "elapsedMs", elapsed);
            Field(w, "frameOrdinal", frameOrdinal.load());
            Field(w, "lastFrameMs", lastFrameMs.load());
            uint32_t dropped = 0, errors = 0;
            if (!threadRefresh || (now - threadRefresh) * 1000 / frequency >= 1000)
            {
                cachedTids = Threads(o.maxThreads, samplerTid, dropped);
                threadRefresh = now;
            }
            const auto &tids = cachedTids;
            FILETIME created{}, exited{}, kernel{}, user{};
            GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
            uint64_t processTime = Time(kernel) + Time(user);
            double cpu = priorSample && now > priorSample ? 100.0 * double(processTime - priorProcess) / 10000000.0 /
                                                                (double(now - priorSample) / frequency) / logical
                                                          : 0;
            priorProcess = processTime;
            priorSample = now;
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory),
                                 sizeof(memory));
            DWORD handles{};
            GetProcessHandleCount(GetCurrentProcess(), &handles);
            Field(w, "processCpuPercent", cpu);
            Field(w, "workingSetBytes", uint64_t(memory.WorkingSetSize));
            Field(w, "privateBytes", uint64_t(memory.PrivateUsage));
            Field(w, "handles", uint64_t(handles));
            w.Key("threads");
            w.StartArray();
            for (auto tid : tids)
            {
                if (cancel)
                    break;
                if (uint64_t(samples.tellp()) + uint64_t(framesFile.tellp()) + uint64_t(symbols.out.tellp()) +
                        b.GetSize() >=
                    uint64_t(o.maxPayloadMiB) * 1024 * 1024)
                {
                    dropped++;
                    break;
                }
                HANDLE thread = cached.handles.contains(tid) ? cached.handles[tid] : nullptr;
                if (thread)
                {
                    DWORD exitCode{};
                    if (!GetExitCodeThread(thread, &exitCode) || exitCode != STILL_ACTIVE)
                    {
                        CloseHandle(thread);
                        cached.handles.erase(tid);
                        cached.names.erase(tid);
                        priorThread.erase(tid); // a reused id is a new thread: its CPU time restarts
                        thread = nullptr;
                    }
                }
                if (!thread)
                {
                    thread =
                        OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
                    if (thread)
                    {
                        cached.handles[tid] = thread;
                        cached.names[tid] = ThreadName(thread);
                    }
                }
                w.StartObject();
                Field(w, "tid", uint64_t(tid));
                if (!thread)
                {
                    Field(w, "error", uint64_t(GetLastError()));
                    errors++;
                    w.EndObject();
                    continue;
                }
                FILETIME tc{}, te{}, tk{}, tu{};
                GetThreadTimes(thread, &tc, &te, &tk, &tu);
                uint64_t work = Time(tk) + Time(tu), delta = priorThread.contains(tid) ? work - priorThread[tid] : 0;
                priorThread[tid] = work;
                Field(w, "cpu100ns", work);
                Field(w, "cpuDelta100ns", delta);
                w.Key("priority");
                w.Int(GetThreadPriority(thread));
                ULONG64 cycles{};
                if (QueryThreadCycleTime(thread, &cycles))
                    Field(w, "cycles", uint64_t(cycles));
                Field(w, "name", cached.names[tid]);
                Probe probe;
                probe.frames.resize(o.maxStackDepth);
                ProbeThread(thread, &probe, o.maxStackDepth, o.suspendBudgetUs, frequency);
                Field(w, "suspendedUs", probe.suspendedUs);
                Field(w, "unwindLimited", uint64_t(probe.limited));
                Field(w, "previousSuspendCount", uint64_t(probe.previousSuspendCount));
                Field(w, "error", uint64_t(probe.error));
                if (probe.error)
                    errors++;
                auto &total = totals[tid];
                total.name = cached.names[tid];
                total.cpu += delta;
                total.pause += probe.suspendedUs;
                total.samples++;
                total.errors += probe.error != 0;
                w.Key("stack");
                w.StartArray();
                for (uint32_t k = 0; k < probe.count; k++)
                    w.Uint(symbols.Address(probe.frames[k]));
                w.EndArray();
                w.EndObject();
            }
            w.EndArray();
            Field(w, "samplingWorkUs", (Qpc() - now) * 1000000 / frequency);
            w.EndObject();
            samples << b.GetString() << '\n';
            if (!samples || !framesFile || !symbols.out)
                throw std::runtime_error("CPU capture output write failed.");
            {
                std::lock_guard lock(stateMutex);
                status.samples++;
                status.threads = uint32_t(tids.size());
                status.errors += errors;
                status.dropped += dropped;
                status.bytes = uint64_t(samples.tellp()) + uint64_t(framesFile.tellp()) + uint64_t(symbols.out.tellp());
                status.processCpuPercent = cpu;
                status.workingSetMiB = double(memory.WorkingSetSize) / (1024 * 1024);
                if (status.bytes >= uint64_t(o.maxPayloadMiB) * 1024 * 1024)
                {
                    reason = "output_budget";
                    break;
                }
                if (o.mode != 0 && status.frames >= o.frameCount)
                {
                    reason = "frames_complete";
                    break;
                }
            }
        }
        if (cancel)
            reason = "user_stopped";
        samples.flush();
        framesFile.flush();
        RSCPUDStatus snapshot;
        {
            std::lock_guard lock(stateMutex);
            snapshot = status;
        }
        SaveManifest(folder, o, snapshot, symbols.modules, begin, Qpc(), reason, symbols.available);
        SaveHtml(folder, snapshot, totals);
        if (!fs::exists(folder / "report.html"))
            throw std::runtime_error("CPU HTML report was not generated.");
        {
            std::lock_guard lock(stateMutex);
            status.active = 0;
            status.elapsedMs = (Qpc() - begin) * 1000 / frequency;
            strncpy_s(status.message, (std::string("Capture complete: ") + reason).c_str(), _TRUNCATE);
        }
        plugin_output::log("%s", (std::string("CPU capture complete: ") + reason + ", in " + folder.filename().string()).c_str());
    }
    catch (const std::exception &e)
    {
        Message(std::string("Capture failed: ") + e.what());
        plugin_output::warn("CPU capture failed: %s", e.what());
        std::ofstream(plugin_output::own_file(root / "watchdog-status.txt"), std::ios::app) << "CPU capture/report failed: " << e.what() << "\n";
        std::lock_guard lock(stateMutex);
        status.errors++;
        status.active = 0;
    }
    catch (...)
    {
        Message("Capture failed with an unexpected error.");
        plugin_output::warn("CPU capture failed with an unexpected error");
        std::lock_guard lock(stateMutex);
        status.errors++;
        status.active = 0;
    }
    running = false;
    samplerTid = 0;
    return 0;
}
}
#define API extern "C" __declspec(dllexport)
API bool RSCPUD_GetStatus(RSCPUDStatus *out)
{
    try
    {
        Initialize();
        if (!out || out->size != sizeof(*out))
            return false;
        std::lock_guard lock(stateMutex);
        *out = status;
        return true;
    }
    catch (...)
    {
        return false;
    }
}
API bool RSCPUD_GetOptions(RSCPUDOptions *out)
{
    try
    {
        Initialize();
        if (!out || out->size != sizeof(*out))
            return false;
        std::lock_guard lock(stateMutex);
        *out = Normalize(options);
        return true;
    }
    catch (...)
    {
        return false;
    }
}
API bool RSCPUD_SetOptions(const RSCPUDOptions *in)
{
    try
    {
        Initialize();
        if (!in || in->size != sizeof(*in) || in->version != 1 || running)
            return false;
        std::lock_guard lock(stateMutex);
        options = Normalize(*in);
        WriteOptions();
        return true;
    }
    catch (...)
    {
        return false;
    }
}
namespace
{
// A capture that never started must not stay reported as active.
void AbortStart(const char *message)
{
    {
        std::lock_guard lock(stateMutex);
        status.active = 0;
    }
    Message(message);
    plugin_output::warn("%s", message);
    running = false;
}
bool StartCapture(bool automatic)
{
    try
    {
        Initialize();
        if (running.exchange(true))
            return false;
        cancel = false;
        automaticCapture = automatic;
        triggerLastPresent = lastFrameQpc.load();
        {
            std::lock_guard lock(frameMutex);
            pendingFrames.clear();
        }
        {
            std::lock_guard lock(stateMutex);
            captureOptions = Normalize(options);
            if (automatic)
            {
                captureOptions.mode = 0;
            }
            status.active = 1;
            strcpy_s(status.message,
                     automatic ? "Presentation stalled: starting automatic CPU capture." : "Starting CPU capture.");
        }
        if (automatic)
            plugin_output::warn("The game shows no new frame: an automatic CPU capture starts");
        else
            plugin_output::log("CPU capture starts");
#ifndef RSCPUD_SELFTEST
        HMODULE self{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&StartCapture), &self))
        {
            AbortStart("Could not pin CPU debugger lifetime.");
            return false;
        }
#endif
        if (captureThread)
        {
            CloseHandle(captureThread);
            captureThread = nullptr;
        }
        captureThread = CreateThread(nullptr, 0, CaptureWorker, nullptr, 0, nullptr);
        if (!captureThread)
        {
            AbortStart("Could not start sampling worker.");
            return false;
        }
        return true;
    }
    catch (...)
    {
        running = false;
        return false;
    }
}
bool WatchdogTick(bool requireForeground)
{
    if (!watchdogEnabled || watchdogSuppression || running || stallLatched)
        return false;
    uint64_t last = lastFrameQpc.load(), now = Qpc();
    if (!last || now < last || (now - last) * 1000 / frequency < watchdogDelayMs.load())
        return false;
    DWORD foreground{};
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
    if (requireForeground && foreground != GetCurrentProcessId())
        return false;
    bool expected = false;
    if (!stallLatched.compare_exchange_strong(expected, true))
        return false;
    normalFrames = 0;
    if (StartCapture(true))
        return true;
    plugin_output::warn("The game shows no new frame, and the automatic CPU capture could not start");
    std::ofstream(plugin_output::own_file(root / "watchdog-status.txt"), std::ios::app)
        << "Automatic CPU capture failed to start at QPC " << now << "; last Present " << last << "\n";
    return false;
}
DWORD WINAPI WatchdogWorker(void *)
{
    for (;;)
    {
        Sleep(100);
        WatchdogTick(true);
    }
}
void EnsureWatchdog()
{
    std::call_once(watchdogStarted, [] {
#ifndef RSCPUD_SELFTEST
        HMODULE self{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&EnsureWatchdog), &self))
            return;
        HANDLE t = CreateThread(nullptr, 0, WatchdogWorker, nullptr, 0, nullptr);
        if (t)
        {
            CloseHandle(t);
            plugin_output::log("The first frame came; a stop of %u ms or more starts a capture",
                               unsigned(watchdogDelayMs));
        }
        else
            plugin_output::warn("A stopped game is not noticed: no thread, Windows error %lu", GetLastError());
#endif
    });
}
}
API bool RSCPUD_Start()
{
    return StartCapture(false);
}
API bool RSCPUD_GetWatchdog(bool *enabled, uint32_t *delay)
{
    try
    {
        Initialize();
        if (!enabled || !delay)
            return false;
        *enabled = watchdogEnabled;
        *delay = watchdogDelayMs;
        return true;
    }
    catch (...)
    {
        return false;
    }
}
API bool RSCPUD_SetWatchdog(bool enabled, uint32_t delay)
{
    try
    {
        Initialize();
        std::lock_guard lock(stateMutex);
        watchdogEnabled = enabled;
        watchdogDelayMs = std::max(delay, 1u);
        WriteOptions();
        return true;
    }
    catch (...)
    {
        return false;
    }
}
API void RSCPUD_SuppressWatchdog(bool suppress)
{
    if (suppress)
    {
        watchdogSuppression++;
        normalFrames = 0;
    }
    else
    {
        uint32_t depth = watchdogSuppression;
        while (depth && !watchdogSuppression.compare_exchange_weak(depth, depth - 1))
        {
        }
        if (depth == 1)
            lastFrameQpc = Qpc();
    }
}
API void RSCPUD_Stop()
{
    cancel = true;
}
API void RSCPUD_Frame(uint64_t qpc)
{
    try
    {
        Initialize();
        EnsureWatchdog();
        if (!qpc)
            qpc = Qpc();
        uint64_t prev = lastFrameQpc.exchange(qpc);
        double ms = prev ? double(qpc - prev) * 1000 / frequency : 0;
        lastFrameMs = ms;
        if (stallLatched && !watchdogSuppression)
        {
            if (ms > 0 && ms < 500)
            {
                if (++normalFrames >= 3)
                {
                    stallLatched = false;
                    normalFrames = 0;
                }
            }
            else
                normalFrames = 0;
        }
        uint64_t ordinal = ++frameOrdinal;
        if (!running)
            return;
        std::lock_guard lock(frameMutex);
        if (pendingFrames.size() < 4096)
            pendingFrames.push_back({qpc, ordinal, ms});
        else
        {
            std::lock_guard state(stateMutex);
            status.dropped++;
        }
    }
    catch (...)
    {
    }
}
API bool PluginInstance_OnLoad(const char *, const char *)
{
    try
    {
        Initialize();
        return true;
    }
    catch (const std::exception &e)
    {
        plugin_output::warn("Not started: %s", e.what());
        return false;
    }
}
API bool PluginInstance_OnUnload()
{
    RSCPUD_Stop();
    return !running;
}
#ifdef RSCPUD_SELFTEST
#include <iostream>
int WatchdogSelftest()
{
    Initialize();
    watchdogDelayMs = 1000;
    lastFrameQpc = Qpc() - frequency * 2;
    RSCPUD_SuppressWatchdog(true);
    if (WatchdogTick(false))
        return 11;
    RSCPUD_SuppressWatchdog(false);
    lastFrameQpc = Qpc() - frequency * 2;
    if (!WatchdogTick(false))
        return 12;
    while (running)
        Sleep(10);
    if (WatchdogTick(false) || !stallLatched)
        return 13;
    RSCPUD_Frame(Qpc());
    for (unsigned i = 0; i < 3; i++)
    {
        Sleep(2);
        RSCPUD_Frame(Qpc());
    }
    if (stallLatched)
        return 14;
    std::ifstream input(lastCapture / "manifest.json");
    std::string text((std::istreambuf_iterator<char>(input)), {});
    rapidjson::Document d;
    d.Parse(text.c_str());
    if (d.HasParseError() || !d.IsObject() || !d.HasMember("trigger") || !d["trigger"].IsString() ||
        std::string(d["trigger"].GetString()) != "presentation_stall" || !d.HasMember("triggerLastPresentQpc") ||
        !fs::exists(lastCapture / "report.html"))
        return 15;
    std::cout << "PASS watchdog suppression, automatic bounded capture/report, one-per-stall latch, "
                 "and three-normal-frame rearm. "
              << lastCapture.string() << "\n";
    return 0;
}
int main(int argc, char **argv)
{
    if (argc > 1 && std::string(argv[1]) == "watchdog")
        return WatchdogSelftest();
    RSCPUDOptions o;
    if (argc > 1)
        o.mode = uint32_t(atoi(argv[1]));
    o.staggerDelayMs = 30;
    o.frameCount = 3;
    o.durationMs = 400;
    o.sampleIntervalMs = 10;
    o.resolveLocalSymbols = 0;
    RSCPUD_SetOptions(&o);
    std::atomic<bool> done{};
    std::thread busy([&] {
        volatile uint64_t value = 0;
        while (!done)
        {
            value = value + 1;
        }
    });
    if (!RSCPUD_Start())
        return 2;
    for (int i = 0; i < 50 && running; i++)
    {
        RSCPUD_Frame(Qpc());
        Sleep(15);
    }
    done = true;
    busy.join();
    if (captureThread)
        WaitForSingleObject(captureThread, 5000);
    RSCPUDStatus s;
    RSCPUD_GetStatus(&s);
    std::ifstream in(lastCapture / "samples.jsonl");
    std::string line;
    uint32_t valid = 0, stacks = 0;
    while (std::getline(in, line))
    {
        rapidjson::Document d;
        d.Parse(line.c_str());
        if (d.HasParseError() || !d.IsObject() || !d.HasMember("threads"))
            return 3;
        valid++;
        for (auto &t : d["threads"].GetArray())
            if (t.HasMember("stack") && !t["stack"].Empty())
                stacks++;
    }
    std::cout << "Samples=" << valid << " nonemptyStacks=" << stacks << " frames=" << s.frames << " errors=" << s.errors
              << " path=" << s.outputPath << "\n";
    return valid && stacks && s.frames && !s.active && (o.mode == 0 || s.frames == o.frameCount) ? 0 : 4;
}
#endif
