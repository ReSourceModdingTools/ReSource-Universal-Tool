// Original native adapter to the Universal Tool's shared cooperative budgets.
#include "foundation/resource_pool.hpp"
#include "formats/settings.hpp"
#include "foundation/core.hpp"
#include "foundation/job_log.hpp"
#include "foundation/part_version.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <algorithm>
#include <deque>
#include <bit>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

RUT_ASIDE_FROM_PARTS(resource_pool);
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t mib = 1024ull * 1024;
thread_local std::string native_parent_token;
std::string environment(const wchar_t *name)
{
    std::wstring text(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    const auto n = text.empty() ? 0u : GetEnvironmentVariableW(name, text.data(), static_cast<DWORD>(text.size()));
    std::string out;
    for (unsigned i = 0; i < n; ++i)
    {
        if (text[i] > 127)
            throw Error("Resource environment value is not ASCII");
        out += char(text[i]);
    }
    return out;
}
std::uint64_t number(const std::string &value, std::uint64_t limit, const char *label)
{
    std::uint64_t n{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), n);
    if (error != std::errc{} || end != value.data() + value.size() || !n || n > limit)
        throw Error(std::string("Invalid ") + label);
    return n;
}
std::string process_identity(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return GetLastError() == ERROR_INVALID_PARAMETER ? "" : "unknown";
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool okay = GetProcessTimes(process, &created, &exited, &kernel, &user) != 0;
    CloseHandle(process);
    if (okay && (exited.dwHighDateTime || exited.dwLowDateTime))
        return "";
    return okay ? std::to_string((std::uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime) : "unknown";
}
std::filesystem::path pool_root()
{
    std::wstring path(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!n || n == path.size())
        throw Error("Cannot resolve native resource-pool owner");
    path.resize(n);
    auto root = std::filesystem::path(path).parent_path();
    for (unsigned i = 0; i < 5; ++i)
    {
        if (std::filesystem::is_regular_file(root / L"app/scripts/universal_resources.py"))
            return rsr::workspace_root() / L".resource-cache" / L"resource-pool";
        auto parent = root.parent_path();
        if (parent == root)
            break;
        root = parent;
    }
    throw Error("Native resource pool requires its Universal Tool installation");
}
struct Lock
{
    HANDLE handle{INVALID_HANDLE_VALUE};
    OVERLAPPED position{};
    Lock(const std::filesystem::path &root)
    {
        std::filesystem::create_directories(root);
        const auto attributes = GetFileAttributesW(root.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw Error("Resource pool must be an ordinary owned directory");
        handle = CreateFileW((root / L"pool.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            throw Error("Cannot open shared resource lock");
        const auto deadline = Clock::now() + std::chrono::hours(24);
        std::optional<rsr::job_log::Waited> waited;
        while (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &position))
        {
            if (GetLastError() != ERROR_LOCK_VIOLATION || Clock::now() >= deadline)
            {
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
                throw Error("Shared resource lock unavailable");
            }
            if (!waited)
                waited.emplace("lock", "the lock of the resource pool");
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
    ~Lock()
    {
        if (handle != INVALID_HANDLE_VALUE)
        {
            UnlockFileEx(handle, 0, 1, 0, &position);
            CloseHandle(handle);
        }
    }
};
// pruned (optional) reports whether rows of exited owners were dropped, i.e. whether the state needs rewriting.
rapidjson::Document read_rows(const std::filesystem::path &root, bool *pruned = nullptr)
{
    if (pruned)
        *pruned = false;
    rapidjson::Document rows;
    rows.SetArray();
    const auto path = root / L"leases.json";
    if (!std::filesystem::exists(path))
        return rows;
    const auto bytes = read_file(path);
    rows.Parse<rapidjson::kParseValidateEncodingFlag>(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (rows.HasParseError() || !rows.IsArray())
        throw Error("Invalid native resource lease state");
    for (auto it = rows.Begin(); it != rows.End();)
    {
        auto &row = *it;
        for (const char *key : {"pid", "cpu", "ram", "vram"})
            if (!row.IsObject() || !row.HasMember(key) || !row[key].IsUint64())
                throw Error("Invalid resource lease numeric field");
        if (!row["pid"].GetUint64() || row["pid"].GetUint64() > MAXDWORD || row["cpu"].GetUint64() > 64 ||
            !row.HasMember("token") || !row["token"].IsString() || !row.HasMember("process") ||
            !row["process"].IsString())
            throw Error("Invalid native resource owner");
        const auto identity = process_identity(DWORD(row["pid"].GetUint64()));
        if (identity.empty() ||
            (identity != "unknown" && row["process"] != "unknown" && identity != row["process"].GetString()))
        {
            it = rows.Erase(it);
            if (pruned)
                *pruned = true;
        }
        else
            ++it;
    }
    return rows;
}
void write_rows(const std::filesystem::path &root, const rapidjson::Document &rows)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    rows.Accept(writer);
    const auto temporary = root / (L"leases-native-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                   std::to_wstring(GetCurrentThreadId()) + L".tmp");
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(buffer.GetString(), std::streamsize(buffer.GetSize()));
        file.close();
        if (!file)
        {
            std::filesystem::remove(temporary);
            throw Error("Cannot stage resource leases");
        }
    }
    // The rename can reach the disk before the data does. A power loss in between leaves a list of zero bytes.
    const HANDLE staged = CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool flushed = staged != INVALID_HANDLE_VALUE && FlushFileBuffers(staged);
    if (staged != INVALID_HANDLE_VALUE)
        CloseHandle(staged);
    if (!flushed)
    {
        std::filesystem::remove(temporary);
        throw Error("Cannot stage resource leases");
    }
    // Programs outside the pool, such as a virus scanner or an indexer, open the file without the pool lock, and Windows
    // does not replace an open file. They let go of it quickly.
    const auto deadline = Clock::now() + std::chrono::seconds(30);
    while (!MoveFileExW(temporary.c_str(), (root / L"leases.json").c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        const auto error = GetLastError();
        if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) || Clock::now() >= deadline)
        {
            std::filesystem::remove(temporary);
            throw Error("Cannot publish resource leases: Windows error " + std::to_string(error));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
}
bool token_is(const rapidjson::Value &row, const std::string &token)
{
    return !token.empty() && row["token"].GetString() == token;
}
struct Adapter
{
    std::string id;
    std::uint64_t budget{}, usage{};
    bool software{};
};
Adapter adapter_info(ID3D11Device *device)
{
    Adapter out;
    if (!device)
        return out;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter1> adapter1;
    ComPtr<IDXGIAdapter3> budget;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter.As(&adapter1)))
        throw Error("Cannot query actual GPU task adapter");
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter1->GetDesc1(&desc)))
        throw Error("Cannot query GPU adapter identity");
    out.software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
    if (out.software)
        return out;
    if (FAILED(adapter.As(&budget)))
        throw Error("GPU task has no queryable DXGI memory budget");
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(budget->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
        throw Error("Cannot query actual GPU task memory budget");
    std::ostringstream id;
    id << std::hex << std::setfill('0') << std::setw(8) << std::uint32_t(desc.AdapterLuid.HighPart) << std::setw(8)
       << desc.AdapterLuid.LowPart;
    out.id = id.str();
    out.budget = info.Budget;
    out.usage = info.CurrentUsage;
    return out;
}
}
// Cooperative pool shares (universal-settings.json, defaults in foundation/profiles/universal-settings-defaults.json),
// shared with universal_resources.py.
double pool_share(std::string_view key, double fallback)
{
    const double value = rsr::runtime_setting(key, fallback);
    if (!(value > 0 && value <= 1))
        throw Error(std::string(key) + " must be a share in (0,1]");
    return value;
}
std::uint64_t memory_reserve()
{
    const auto own = environment(L"RESOURCE_UNIVERSAL_RAM_RESERVE_MIB");
    if (!own.empty())
        return number(own, UINT64_MAX >> 20, "memory reserve") << 20;
    MEMORYSTATUSEX memory{sizeof(memory)};
    if (!GlobalMemoryStatusEx(&memory))
        throw Error("Cannot query installed memory");
    return std::uint64_t(double(memory.ullTotalPhys) * pool_share("resourcePoolRamReserveShare", .1));
}
std::uint64_t memory_for_jobs()
{
    const auto available = available_physical_memory(), reserve = memory_reserve();
    return available > reserve ? available - reserve : 0;
}
unsigned native_cpu_limit()
{
    unsigned count = std::max(1u, std::min(64u, std::thread::hardware_concurrency()));
    DWORD_PTR process{}, system{};
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process)
        count = std::min(count, unsigned(std::popcount(static_cast<std::uint64_t>(process))));
    const auto inherited = environment(L"RESOURCE_UNIVERSAL_CPU_LIMIT");
    if (!inherited.empty())
        count = std::min(count, unsigned(number(inherited, 64, "inherited CPU limit")));
    return std::max(1u, count);
}
namespace
{
// The native half of core_account.py: the same shared memory, the same rules.
class CoreAccount
{
    using Word = std::uint64_t;
    static constexpr std::size_t words_size = 8192, ring = 1024, row = 5, starts = 11, first_row = starts + ring,
                                 end_row = first_row + (words_size - first_row) / row * row;
    // Milliseconds: what a measurement covers at least, how long the latest is used, and how long a holder is waited for.
    static constexpr Word version = 1, window = 500, fresh = 100, patience = 10000;
    std::mutex mutex_;
    HANDLE shared_{};
    Word *words_{};
    bool opened_{}, warned_{}, listed_{};
    unsigned held_{};
    std::deque<Word> beyond_; // the numbers of this program's starts beyond its part, whose jobs are at work
    const Word pid_ = GetCurrentProcessId();

    static Word ticks(const FILETIME &t) { return Word(t.dwHighDateTime) << 32 | t.dwLowDateTime; }
    // Creation time of a running process, 0 when it is gone, nothing when the system does not tell.
    static std::optional<Word> born(Word pid, Word *parent = nullptr)
    {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(pid));
        if (!process)
            return GetLastError() == ERROR_INVALID_PARAMETER ? std::optional<Word>(0) : std::nullopt;
        std::optional<Word> out;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
            out = 0;
        else if (GetProcessTimes(process, &created, &exited, &kernel, &user))
            out = ticks(created);
        if (parent)
        {
            static const auto query = reinterpret_cast<LONG(WINAPI *)(HANDLE, int, void *, ULONG, ULONG *)>(
                GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
            std::uintptr_t basic[6]{}; // PROCESS_BASIC_INFORMATION: the last one is the process that started it
            *parent = query && query(process, 0, basic, sizeof basic, nullptr) >= 0 ? Word(basic[5]) : 0;
        }
        CloseHandle(process);
        return out;
    }
    template <class Use> void rows(Use &&use)
    {
        for (auto at = first_row; at < end_row; at += row)
            if (words_[at])
                use(words_ + at);
    }
    bool open()
    {
        if (!opened_)
        {
            opened_ = true;
            const auto memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                   DWORD(words_size * sizeof(Word)), core_account_name().c_str());
            words_ = memory ? static_cast<Word *>(MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
            shared_ = CreateMutexW(nullptr, FALSE, (core_account_name() + L"-lock").c_str());
            if (!words_ || !shared_)
                warn("The account of cores cannot be opened (error " + std::to_string(GetLastError()) + ")");
        }
        return words_ && shared_;
    }
    void warn(const std::string &why)
    {
        if (!std::exchange(warned_, true))
            job_log::warn(why + ": this process works without it.");
    }
    // Cores in use from the older to the latest measurement, with the part of the newest starts it could not see yet.
    std::optional<double> measure(unsigned cores)
    {
        auto *older = words_ + 1, *newer = words_ + 4, *latest = words_ + 7;
        if (const Word now = GetTickCount64(); now - latest[0] >= fresh)
        {
            FILETIME idle_time, kernel, user;
            if (!GetSystemTimes(&idle_time, &kernel, &user))
                return {};
            latest[0] = now, latest[1] = ticks(idle_time), latest[2] = ticks(kernel) + ticks(user);
            if (now - newer[0] > 4 * window) // nobody looked for a while: what was then says nothing about now
                std::copy_n(latest, 3, older), std::copy_n(latest, 3, newer);
            else if (now - newer[0] >= window)
            {
                std::copy_n(newer, 3, older), std::copy_n(latest, 3, newer);
                remove_ended();
            }
        }
        const Word began = older[0], passed = latest[0] - began, spent = latest[2] - older[2];
        if (!began || latest[0] < began + window || latest[2] <= older[2])
            return {};
        double used = cores * (1 - (double(latest[1]) - double(older[1])) / double(spent));
        for (std::size_t n = 0; n < ring; ++n)
            if (const auto at = words_[starts + n]; at > began)
                used += std::min(1., double(at - began) / double(passed));
        return used;
    }
    void remove_ended()
    {
        rows([](Word *one) {
            if (const auto time = born(one[0]); time && *time != one[1])
                one[0] = 0;
        });
    }
    // The nearest program above this one that is at work.
    Word above()
    {
        std::set<Word> working;
        rows([&](const Word *one) {
            if (one[4] && one[2] != pid_)
                working.insert(one[0]);
        });
        Word parent = 0;
        auto time = born(pid_, &parent);
        for (std::set<Word> seen{pid_}; !working.empty() && parent && seen.insert(parent).second;)
        {
            const auto pid = parent;
            const auto own = born(pid, &parent);
            if (!own || !time || !*own || *own > *time)
                break; // gone, and the number belongs to another program now
            if (working.contains(pid))
                return pid;
            time = own;
        }
        return 0;
    }
    // Jobs that have ended use no core any more. Left in, short jobs made a PC with free cores look full.
    void forget_starts(Word ended)
    {
        for (; ended && !beyond_.empty(); --ended)
        {
            if (const auto number = beyond_.front(); number + ring > words_[10])
                words_[starts + number % ring] = 0;
            beyond_.pop_front();
        }
    }
    Word *own_row()
    {
        for (bool again = true;; again = false)
        {
            Word *free = nullptr;
            for (auto at = first_row; at < end_row; at += row)
            {
                if (words_[at] == pid_)
                {
                    if (listed_)
                        return words_ + at;
                    words_[at] = 0; // of an ended process that had the same number
                }
                if (!words_[at] && !free)
                    free = words_ + at;
            }
            if (free)
            {
                const Word values[]{born(pid_).value_or(0), pid_, above(), 0};
                std::copy_n(values, 4, free + 1);
                free[0] = pid_; // last: the row counts from here on
                listed_ = true;
                return free;
            }
            if (!again)
                return nullptr;
            remove_ended();
        }
    }

  public:
    ~CoreAccount() { hold(0); }
    unsigned hold(unsigned wanted)
    {
        std::lock_guard lock(mutex_);
        if (wanted == held_ && !wanted)
            return 0;
        if (!open())
            return wanted;
        // A holder that died gives the mutex over as well; each change is complete in 1 number.
        auto got = WaitForSingleObject(shared_, 0);
        if (got == WAIT_TIMEOUT)
        {
            const rsr::job_log::Waited waited("lock", "the shared account of cores");
            got = WaitForSingleObject(shared_, DWORD(patience));
        }
        if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED)
        {
            warn("Another program held the account of cores for " + std::to_string(patience / 1000) + " s");
            return wanted;
        }
        struct Release
        {
            HANDLE mutex;
            ~Release() { ReleaseMutex(mutex); }
        } release{shared_};
        if (!words_[0])
            words_[0] = version;
        if (words_[0] != version)
            return wanted;
        const unsigned cores = std::max<unsigned>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        std::optional<double> busy;
        auto *own = own_row();
        if (!own)
        {
            warn("The account of cores has no place left for process " + std::to_string(pid_));
            return wanted;
        }
        if (wanted > own[4])
        {
            auto groups = others().groups;
            if (wanted > std::max<Word>(1, cores / groups))
                busy = measure(cores), groups = others().groups; // measuring also removes the programs that ended
            const Word part = std::max<Word>(1, cores / groups);
            // The first one always runs: it is the thread that asks.
            while (own[4] < wanted && (!own[4] || own[4] < part || (busy && *busy + 1 <= cores)))
            {
                if (own[4] >= part)
                {
                    words_[starts + words_[10] % ring] = GetTickCount64();
                    beyond_.push_back(words_[10]);
                    ++words_[10];
                    if (busy)
                        ++*busy;
                }
                ++own[4];
            }
        }
        else
        {
            forget_starts(wanted ? own[4] - wanted : beyond_.size());
            own[4] = wanted;
        }
        if (own[4])
        { // Others took the parts they are entitled to: what this process has beyond its own part goes back for them.
            auto [groups, all] = others();
            const Word part = std::max<Word>(1, cores / groups);
            if (own[4] > part && all > cores)
                own[4] -= std::min(own[4] - part, all - cores);
        }
        held_ = unsigned(own[4]);
        if (!held_)
            own[0] = 0;
        return held_;
    }
    // Beside another program a program gets its equal part, and more only while cores are idle. Short jobs beyond that may
    // not fill an idle PC by their number.
    static void test()
    {
        const auto need = [](bool pass, const char *why) {
            if (!pass)
                throw std::runtime_error(why);
        };
        const unsigned cores = std::max<unsigned>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)), part = cores / 2;
        if (cores < 4)
            return;
        std::wstring before(32768, L'\0');
        before.resize(GetEnvironmentVariableW(L"RUT_ACCOUNT", before.data(), DWORD(before.size())));
        SetEnvironmentVariableW(L"RUT_ACCOUNT", (L"-test-starts-" + std::to_wstring(GetCurrentProcessId())).c_str());
        CoreAccount account;
        const bool opened = account.open();
        SetEnvironmentVariableW(L"RUT_ACCOUNT", before.empty() ? nullptr : before.c_str());
        need(opened, "the account of cores of a test cannot be opened");
        auto *words = account.words_;
        const Word other[]{4, born(4).value_or(0), 4, 0, cores}; // a second group: the system, which always runs
        std::copy_n(other, row, words + first_row);
        // Holds that many on a PC that was idle until now. Again when the test was held up and the real PC was measured.
        const auto hold_at = [&](unsigned wanted, Word idle_time) {
            for (;;)
            {
                const Word now = GetTickCount64(), idle[]{now - window, 0, 0, now, 0, 0, now, idle_time, 1};
                std::copy_n(idle, 9, words + 1);
                const auto got = account.hold(wanted);
                if (words[7] == now)
                    return got;
                account.hold(part);
            }
        };
        const auto hold_idle = [&](unsigned wanted) { return hold_at(wanted, 1); };
        need(hold_at(cores, 0) == part, "a program does not keep to its part of a PC in full use");
        account.hold(0);
        words[first_row + 4] = 1;
        const auto counted = [&] { return ring - std::size_t(std::count(words + starts, words + starts + ring, Word(0))); };
        need(hold_idle(part) == part && !counted(), "a start within the part of a program was counted as one beyond it");
        for (std::size_t n = 0; n < 3 * ring; ++n)
        {
            need(hold_idle(part + 1) == part + 1, "jobs that have ended still use cores in the account");
            need(account.hold(part) == part && !counted(), "a job that has ended is still among the starts");
        }
        need(hold_idle(cores - 1) == cores - 1 && counted() == cores - 1 - part, "jobs at work are not among the starts");
        need(!account.hold(0) && !counted(), "a program without jobs still has starts in the account");
        words[first_row] = 0;
    }

  private:
    struct Shared
    {
        Word groups, jobs;
    };
    // The groups of programs that share the cores, with this one, and the jobs they all have at work.
    Shared others()
    {
        std::set<Word> waited_for, groups, waiting;
        rows([&](const Word *one) {
            if (one[4])
                waited_for.insert(one[3]), groups.insert(one[2]);
        });
        Word jobs = 0;
        rows([&](const Word *one) {
            if (!one[4])
                return;
            // A group that only waits for the programs it started needs no part of its own.
            if (waited_for.contains(one[0]))
                waiting.insert(one[2]);
            jobs += one[4] - (one[3] ? 1 : 0); // the program above counts the 1 job that this program is
        });
        for (const auto group : waiting)
            groups.erase(group);
        groups.insert(pid_);
        return {groups.size(), jobs};
    }
};
}
std::wstring core_account_name()
{
    std::wstring own(GetEnvironmentVariableW(L"RUT_ACCOUNT", nullptr, 0), L'\0');
    own.resize(own.empty() ? 0 : GetEnvironmentVariableW(L"RUT_ACCOUNT", own.data(), DWORD(own.size())));
    return L"Local\\rut-cores-1" + own;
}
void test_core_account() { CoreAccount::test(); }
unsigned hold_cores(unsigned wanted)
{
    static CoreAccount account;
    return account.hold(wanted);
}
struct NativeResourceLease::Impl
{
    std::filesystem::path root;
    std::string token, previous_parent, members; // members: the lease that this run's other threads belong to
    unsigned workers{};
    bool thread_parent{};
};
NativeResourceLease::NativeResourceLease(const NativeResourceRequest &request, const std::source_location &where)
    : impl_(std::make_unique<Impl>())
{
    if (request.workers > 64 || request.wait.count() < 0 || request.wait > std::chrono::hours(24))
        throw Error("Native resource request exceeds limits");
    impl_->root = pool_root();
    const auto cpu = native_cpu_limit();
    const auto wanted = std::min(cpu, request.workers ? request.workers : cpu);
    const auto parent_token = environment(L"RESOURCE_UNIVERSAL_LEASE"),
               gpu_token = environment(L"RESOURCE_UNIVERSAL_GPU_LEASE");
    const auto deadline = Clock::now() + request.wait;
    std::optional<rsr::job_log::Waited> waited;
    for (;;)
    {
        if (request.cancel.stop_requested())
            throw Error("Native resource wait cancelled");
        const auto adapter = adapter_info(request.device);
        const bool gpu = request.device && !adapter.software;
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (!GlobalMemoryStatusEx(&memory))
            throw Error("Cannot query native resource RAM availability");
        const auto gpu_cap_text = environment(L"RESOURCE_UNIVERSAL_GPU_WORKERS");
        const auto gpu_cap =
            gpu_cap_text.empty() || gpu_cap_text == "auto" ? 64 : number(gpu_cap_text, 64, "GPU worker ceiling");
        bool admitted = false;
        {
            Lock lock(impl_->root);
            bool pruned = false;
            auto rows = read_rows(impl_->root, &pruned);
            const rapidjson::Value *parent = nullptr;
            bool blocked = false, inherited_gpu = false;
            std::uint64_t used_ram = 0, used_gpu = 0, used_vram = 0, effective_gpu_cap = gpu_cap;
            for (const auto &row : rows.GetArray())
            {
                used_ram += std::min(UINT64_MAX - used_ram, row["ram"].GetUint64());
                if (row.HasMember("exclusive") && row["exclusive"].IsBool() && row["exclusive"].GetBool() &&
                    !token_is(row, parent_token) && !token_is(row, native_parent_token))
                    blocked = true;
                if (token_is(row, parent_token) || token_is(row, native_parent_token))
                    parent = &row;
                if (gpu && row.HasMember("gpu") && row["gpu"].IsString() && row["gpu"].GetString() == adapter.id)
                {
                    used_vram += std::min(UINT64_MAX - used_vram, row["vram"].GetUint64());
                    if (row["vram"].GetUint64())
                    {
                        ++used_gpu;
                        if (row.HasMember("gpu_limit") && row["gpu_limit"].IsUint64())
                            effective_gpu_cap = std::min(effective_gpu_cap, row["gpu_limit"].GetUint64());
                    }
                    if (token_is(row, gpu_token) && row["vram"].GetUint64() >= request.vram_bytes)
                        inherited_gpu = true;
                }
            }
            // Within this program a step keeps to what the command was told. What another program noted for itself is no
            // limit here: the one that the user set comes with native_cpu_limit().
            impl_->workers = parent && token_is(*parent, native_parent_token)
                                 ? std::min(wanted, unsigned((*parent)["cpu"].GetUint64()))
                                 : wanted;
            if (parent && (!gpu || inherited_gpu))
            {
                impl_->members = native_parent_token;
                if (pruned)
                    write_rows(impl_->root, rows);
                return;
            }
            const auto cpu_claim = parent ? 0u : impl_->workers;
            const auto ram_claim = parent ? std::uint64_t(0) : request.memory_bytes;
            const auto vram_claim = gpu ? request.vram_bytes : std::uint64_t(0);
            const auto vram_cap =
                gpu ? std::uint64_t(double(adapter.budget) * pool_share("resourcePoolVramBudgetShare", .75)) : 0;
            const auto ram_total_cap =
                           std::uint64_t(double(memory.ullTotalPhys) * pool_share("resourcePoolRamTotalShare", .5)),
                       ram_available_cap = std::uint64_t(double(memory.ullAvailPhys) *
                                                         pool_share("resourcePoolRamAvailableShare", .75));
            const bool ram_ok =
                used_ram <= ram_total_cap && ram_claim <= ram_total_cap - used_ram && ram_claim <= ram_available_cap;
            const bool gpu_ok =
                !gpu || (used_gpu < effective_gpu_cap && used_vram <= vram_cap &&
                         adapter.usage <= vram_cap - used_vram && vram_claim <= vram_cap - used_vram - adapter.usage);
            const bool exclusive = (!ram_ok || !gpu_ok) && (rows.Empty() || (parent && rows.Size() == 1));
            // Cores are never reserved: the system shares them, so no job waits for another to end.
            if (!blocked && (exclusive || (ram_ok && gpu_ok)))
            {
                std::ostringstream token;
                token << "native-" << GetCurrentProcessId() << '-' << GetCurrentThreadId() << '-'
                      << Clock::now().time_since_epoch().count();
                impl_->token = token.str();
                auto &allocator = rows.GetAllocator();
                rapidjson::Value row(rapidjson::kObjectType);
                row.AddMember("exclusive", exclusive, allocator);
                row.AddMember("token", rapidjson::Value(impl_->token.c_str(), allocator), allocator);
                row.AddMember("pid", std::uint32_t(GetCurrentProcessId()), allocator);
                const auto identity = process_identity(GetCurrentProcessId());
                row.AddMember("process", rapidjson::Value(identity.c_str(), allocator), allocator);
                row.AddMember("cpu", cpu_claim, allocator);
                row.AddMember("ram", ram_claim, allocator);
                row.AddMember("vram", vram_claim, allocator);
                row.AddMember("gpu_limit", gpu_cap, allocator);
                row.AddMember("gpu",
                              gpu ? rapidjson::Value(adapter.id.c_str(), allocator)
                                  : rapidjson::Value(rapidjson::kNullType),
                              allocator);
                rows.PushBack(row, allocator);
                admitted = true;
            }
            if (!admitted)
            {
                if (!waited)
                    waited.emplace(!ram_ok ? "memory" : gpu_ok ? "lock" : "gpu",
                                   !ram_ok  ? "memory of the resource pool"
                                   : gpu_ok ? "a job that runs alone"
                                            : "the graphics card of the resource pool", where);
                if (!ram_ok)
                    waited->facts(double(ram_claim), double(used_ram), -1, double(rows.Size()));
            }
            // A waiting poll rewrites the shared state only when it changed (new lease or pruned exited owners).
            if (admitted || pruned)
                write_rows(impl_->root, rows);
        }
        if (admitted)
        {
            if (!request.device)
            {
                impl_->previous_parent = native_parent_token;
                native_parent_token = impl_->token;
                impl_->thread_parent = true;
                impl_->members = impl_->token;
            }
            return;
        }
        if (Clock::now() >= deadline)
            throw Error("Waiting for native CPU/RAM/GPU budget timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
NativeResourceLease::~NativeResourceLease()
{
    if (!impl_ || impl_->token.empty())
        return;
    if (impl_->thread_parent && native_parent_token == impl_->token)
        native_parent_token = impl_->previous_parent;
    try
    {
        Lock lock(impl_->root);
        auto rows = read_rows(impl_->root);
        for (auto it = rows.Begin(); it != rows.End();)
            if (token_is(*it, impl_->token))
                it = rows.Erase(it);
            else
                ++it;
        write_rows(impl_->root, rows);
    }
    catch (const std::exception &)
    {
        OutputDebugStringA("ReSource resource lease release failed; exited-owner cleanup remains active.\n");
    }
}
NativeResourceLease::Member::Member(const NativeResourceLease &lease) : previous_(native_parent_token)
{
    native_parent_token = lease.impl_->members;
}
NativeResourceLease::Member::~Member()
{
    native_parent_token = previous_;
}
unsigned NativeResourceLease::workers() const
{
    return impl_->workers;
}
}
