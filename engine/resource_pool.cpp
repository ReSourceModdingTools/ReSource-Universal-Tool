// Original native adapter to the Universal Tool's shared cooperative budgets.
#include "foundation/resource_pool.hpp"
#include "formats/settings.hpp"
#include "foundation/core.hpp"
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
#include <bit>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>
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
        while (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &position))
        {
            if (GetLastError() != ERROR_LOCK_VIOLATION || Clock::now() >= deadline)
            {
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
                throw Error("Shared resource lock unavailable");
            }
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
struct NativeResourceLease::Impl
{
    std::filesystem::path root;
    std::string token, previous_parent, members; // members: the lease that this run's other threads belong to
    unsigned workers{};
    bool thread_parent{};
};
NativeResourceLease::NativeResourceLease(const NativeResourceRequest &request) : impl_(std::make_unique<Impl>())
{
    if (request.workers > 64 || request.wait.count() < 0 || request.wait > std::chrono::hours(24))
        throw Error("Native resource request exceeds limits");
    impl_->root = pool_root();
    const auto cpu = native_cpu_limit();
    const auto wanted = std::min(cpu, request.workers ? request.workers : cpu);
    const auto parent_token = environment(L"RESOURCE_UNIVERSAL_LEASE"),
               gpu_token = environment(L"RESOURCE_UNIVERSAL_GPU_LEASE");
    const auto deadline = Clock::now() + request.wait;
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
            impl_->workers = parent ? std::min(wanted, unsigned((*parent)["cpu"].GetUint64())) : wanted;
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
