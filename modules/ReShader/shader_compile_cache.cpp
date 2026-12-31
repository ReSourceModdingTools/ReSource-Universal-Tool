#include "foundation/background.hpp"
#include "engine/shader_compile_cache.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/load_trace.hpp"
#include <windows.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <execution>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "version.lib")

namespace rsr
{
namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Bytes = std::shared_ptr<const std::vector<char>>;

// Bump when the file layout or key composition changes. Entries of another format are
// deleted by the background index pass.
constexpr std::uint32_t kFormat = 3;
// Most recently used entries the index pass keeps in memory.
constexpr std::uint64_t kPreloadBytes = 96ull << 20;

std::string env(const char *name)
{
    return rsr::env_setting_text(name);
}

fs::path cache_dir()
{
    static const fs::path dir = [] {
        // RSR_SHADER_CACHE_DIR: alternative location (cold-cache measurements, read-only installs).
        if (const auto custom = env("RSR_SHADER_CACHE_DIR"); !custom.empty())
            return fs::path(custom);
        wchar_t p[32768];
        const DWORD n = GetModuleFileNameW(nullptr, p, 32768);
        if (!n || n == 32768)
            return fs::path{};
        // build/<exe> -> RUT root
        return rsr::workspace_root() / L"cache" / L"shaders";
    }();
    return dir;
}

bool enabled()
{
    static const bool on = [] {
        const auto v = env("RSR_SHADER_CACHE");
        return !(v.size() && v[0] == '0');
    }();
    return on;
}

std::uint64_t cap_bytes()
{
    static const std::uint64_t cap = [] {
        const auto v = env("RSR_SHADER_CACHE_MB");
        const unsigned long long mb = v.empty() ? 512ull : std::strtoull(v.c_str(), nullptr, 10);
        return std::uint64_t((std::max)(16ull, mb)) << 20;
    }();
    return cap;
}

// The compiler that actually loaded (d3dcompiler_47.dll is serviced with the OS, the header
// constant does not change), so an updated compiler never serves stale bytecode.
std::uint64_t compiler_build()
{
    static const std::uint64_t build = [] {
        wchar_t path[MAX_PATH];
        HMODULE module = GetModuleHandleW(L"d3dcompiler_47.dll");
        if (!module || !GetModuleFileNameW(module, path, MAX_PATH))
            return std::uint64_t(0);
        DWORD unused = 0;
        const DWORD size = GetFileVersionInfoSizeW(path, &unused);
        if (!size)
            return std::uint64_t(0);
        std::vector<char> info(size);
        VS_FIXEDFILEINFO *fixed = nullptr;
        UINT length = 0;
        if (!GetFileVersionInfoW(path, 0, size, info.data()) ||
            !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void **>(&fixed), &length) || !fixed)
            return std::uint64_t(0);
        return (std::uint64_t(fixed->dwFileVersionMS) << 32) | fixed->dwFileVersionLS;
    }();
    return build;
}

void append(std::string &key, const void *data, std::size_t size)
{
    const auto n = static_cast<std::uint64_t>(size);
    key.append(reinterpret_cast<const char *>(&n), sizeof n);
    key.append(static_cast<const char *>(data), size);
}
void append(std::string &key, const char *s)
{
    append(key, s ? s : "", s ? std::strlen(s) : 0);
}

std::uint64_t fnv(const char *p, std::size_t n, std::uint64_t h)
{
    for (std::size_t i = 0; i < n; ++i)
    {
        h ^= static_cast<unsigned char>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}
// Independent word-wise hash: together with the two FNV names it verifies in-memory entries,
// whose full key is not kept.
std::uint64_t mix(const char *p, std::size_t n)
{
    std::uint64_t h = 0x9e3779b97f4a7c15ull ^ n;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8)
    {
        std::uint64_t w;
        std::memcpy(&w, p + i, 8);
        w *= 0xff51afd7ed558ccdull;
        w ^= w >> 33;
        h = (h ^ w) * 0xc4ceb9fe1a85ec53ull;
        h ^= h >> 29;
    }
    for (; i < n; ++i)
        h = (h ^ static_cast<unsigned char>(p[i])) * 0x100000001b3ull;
    return h ^ (h >> 31);
}

std::string hex(std::uint64_t v)
{
    static const char *d = "0123456789abcdef";
    std::string s(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        s[i] = d[v & 15];
        v >>= 4;
    }
    return s;
}

// Payload = DXBC + 8-byte content hash. The container records its own total size and the hash
// covers every byte, so truncated, padded or bit-flipped entries are rejected (and deleted).
bool valid_payload(const char *p, std::size_t n)
{
    if (n < 40 || std::memcmp(p, "DXBC", 4) != 0)
        return false;
    std::uint32_t total = 0;
    std::memcpy(&total, p + 24, 4);
    if (total != n - 8)
        return false;
    std::uint64_t stored = 0;
    std::memcpy(&stored, p + total, 8);
    return stored == mix(p, total);
}

// Whole file in one read (stream iterators cost milliseconds on the larger entries).
bool read_file(const fs::path &path, std::vector<char> &out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (1ll << 30);
    if (ok)
    {
        out.resize(std::size_t(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(h, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size();
    }
    CloseHandle(h);
    return ok;
}

HRESULT make_blob(const std::vector<char> &bytes, ID3DBlob **out)
{
    ID3DBlob *blob = nullptr;
    const HRESULT hr = D3DCreateBlob(bytes.size(), &blob);
    if (FAILED(hr))
        return hr;
    std::memcpy(blob->GetBufferPointer(), bytes.data(), bytes.size());
    *out = blob;
    return S_OK;
}

struct Stats
{
    std::atomic<std::uint64_t> memory{0}, disk{0}, compiled{0}, shared{0}, compile_us{0}, read_us{0};
    std::string text() const
    {
        return "shader-cache: " + std::to_string(memory.load()) + " memory, " + std::to_string(disk.load()) +
               " disk, " + std::to_string(shared.load()) + " in-flight shared, " + std::to_string(compiled.load()) +
               " compiled (" + std::to_string(compile_us.load() / 1000) + " ms), disk read " +
               std::to_string(read_us.load() / 1000) + " ms";
    }
} stats;

// One slot per cache name. ready==false while the first requester reads or compiles it;
// identical requests on other threads wait for that result instead of compiling again.
struct Slot
{
    std::uint64_t verify = 0, key_size = 0;
    Bytes bytes;
    bool ready = false;
    fs::file_time_type stamp{};
};

class Store
{
  public:
    ~Store()
    {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        if (indexer_.joinable())
            indexer_.join();
    }

    void start_index()
    {
        std::call_once(started_, [this] { indexer_ = std::thread([this] { index(); }); });
    }

    // Returns the bytecode, or null when this caller must produce it (then publish()).
    Bytes acquire(const std::string &name, std::uint64_t verify, std::uint64_t key_size, bool &owner)
    {
        std::unique_lock lock(mutex_);
        bool waited = false;
        for (;;)
        {
            auto it = slots_.find(name);
            if (it == slots_.end())
            {
                slots_.emplace(name, Slot{verify, key_size, nullptr, false, {}});
                owner = true;
                return nullptr;
            }
            Slot &slot = it->second;
            if (slot.ready)
            {
                if (slot.bytes && slot.verify == verify && slot.key_size == key_size)
                {
                    touch(name, slot);
                    if (waited)
                        stats.shared++;
                    owner = false;
                    return slot.bytes;
                }
                slot = Slot{verify, key_size, nullptr, false, {}};
                owner = true;
                return nullptr;
            }
            cv_.wait(lock);
            waited = true;
        }
    }

    void publish(const std::string &name, std::uint64_t verify, std::uint64_t key_size, Bytes bytes)
    {
        {
            std::lock_guard lock(mutex_);
            Slot &slot = slots_[name];
            slot = Slot{verify, key_size, std::move(bytes), true, fs::file_time_type::clock::now()};
            if (!slot.bytes)
                slots_.erase(name);
        }
        cv_.notify_all();
    }

  private:
    // Entries keep their write time as "last used"; refresh it at most daily so the size cap
    // evicts what has not been needed for longest.
    void touch(const std::string &name, Slot &slot)
    {
        const auto now = fs::file_time_type::clock::now();
        if (slot.stamp == fs::file_time_type{} || now - slot.stamp < std::chrono::hours(24))
            return;
        slot.stamp = now;
        std::error_code ec;
        fs::last_write_time(cache_dir() / (name + ".cso"), now, ec);
    }

    // Background pass: drop entries of other formats or with corrupt bytecode, enforce the size
    // cap (oldest first), then load the most recently used entries into memory.
    void index()
    {
        const auto begin = Clock::now();
        struct File
        {
            fs::path path;
            std::uint64_t size;
            fs::file_time_type time;
        };
        std::vector<File> files;
        std::error_code ec;
        std::uint64_t total = 0;
        for (fs::directory_iterator it(cache_dir(), ec), end; !ec && it != end; it.increment(ec))
        {
            const auto &path = it->path();
            std::error_code fe;
            if (path.extension() == L".tmp")
            {
                // Abandoned by a crashed writer (live writers rename within milliseconds).
                if (fs::file_time_type::clock::now() - it->last_write_time(fe) > std::chrono::hours(1))
                    fs::remove(path, fe);
                continue;
            }
            if (path.extension() != L".cso")
                continue;
            const auto size = it->file_size(fe);
            if (fe)
                continue;
            files.push_back({path, size, it->last_write_time(fe)});
            total += size;
        }
        std::sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.time > b.time; });
        // Newest first: everything past the size cap is evicted, the newest kPreloadBytes are read.
        std::uint64_t kept = 0, planned = 0;
        std::atomic<std::uint64_t> loaded{0}, removed{0}, entries{0};
        std::vector<const File *> load;
        for (const auto &f : files)
        {
            std::error_code fe;
            if (kept + f.size > cap_bytes())
            {
                fs::remove(f.path, fe);
                ++removed;
                continue;
            }
            kept += f.size;
            if (planned < kPreloadBytes)
            {
                planned += f.size;
                load.push_back(&f);
            }
        }
        // Parallel reads: file opens dominate (scanners), not bandwidth.
        std::for_each(std::execution::par, load.begin(), load.end(), [&](const File *f) {
            {
                std::lock_guard lock(mutex_);
                if (stop_)
                    return;
            }
            std::error_code fe;
            std::vector<char> data;
            // Unreadable now (another process renaming it in, a scanner holding it) is not corrupt: keep it.
            if (!read_file(f->path, data))
                return;
            std::uint64_t key_size = 0;
            std::uint32_t format = 0;
            if (data.size() >= 20)
            {
                std::memcpy(&key_size, data.data(), 8);
                std::memcpy(&format, data.data() + 16, 4);
            }
            if (data.size() >= 20 && format != kFormat)
            {
                // Another build's format: leave it to that build (and the size cap) unless long unused.
                if (fs::file_time_type::clock::now() - f->time > std::chrono::hours(24 * 14))
                {
                    fs::remove(f->path, fe);
                    ++removed;
                }
                return;
            }
            // Compared without adding to key_size: a corrupt huge size would wrap 8 + key_size past the check.
            const bool ok = data.size() >= 20 && key_size < data.size() - 8 && key_size >= 20 &&
                            valid_payload(data.data() + 8 + key_size, data.size() - 8 - key_size);
            if (!ok)
            {
                fs::remove(f->path, fe);
                ++removed;
                return;
            }
            loaded += f->size;
            ++entries;
            const std::string name = f->path.stem().string();
            const auto verify = mix(data.data() + 8, std::size_t(key_size));
            auto bytes =
                std::make_shared<const std::vector<char>>(data.begin() + 8 + std::ptrdiff_t(key_size), data.end() - 8);
            std::lock_guard lock(mutex_);
            slots_.try_emplace(
                name, Slot{verify, key_size, std::move(bytes), true, f->time}); // a slot in use by a requester wins
        });
        load_trace("shader-cache: index " + std::to_string(entries.load()) + " entries (" +
                   std::to_string(loaded.load() >> 20) + " MiB) in memory, " + std::to_string(removed.load()) +
                   " stale/corrupt/over-cap removed, " + std::to_string(total >> 20) + " MiB on disk, " +
                   std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count()) +
                   " ms");
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<std::string, Slot> slots_;
    std::once_flag started_;
    std::thread indexer_;
    bool stop_ = false;
};

Store &store()
{
    static Store s;
    return s;
}

Bytes read_disk(const fs::path &file, const std::string &key)
{
    std::vector<char> data;
    if (!read_file(file, data) || data.size() < 8)
        return nullptr;
    std::uint64_t key_size = 0;
    std::memcpy(&key_size, data.data(), 8);
    if (key_size != key.size() || data.size() < 8 + key_size ||
        std::memcmp(data.data() + 8, key.data(), key.size()) != 0)
        return nullptr;
    const char *code = data.data() + 8 + key_size;
    const std::size_t n = data.size() - 8 - std::size_t(key_size);
    if (!valid_payload(code, n))
    {
        std::error_code ec;
        fs::remove(file, ec);
        return nullptr;
    }
    return std::make_shared<const std::vector<char>>(code, code + n - 8);
}

void write_disk(const fs::path &file, const std::string &key, const std::vector<char> &code)
{
    // Write to a unique temp file, then rename, so concurrent compiles and crashes never
    // leave a partial entry.
    static std::atomic<unsigned> serial{0};
    std::error_code ec;
    fs::create_directories(cache_dir(), ec);
    const fs::path temp =
        file.string() + "." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(serial++) + ".tmp";
    {
        std::ofstream out{temp, std::ios::binary | std::ios::trunc};
        if (!out)
            return;
        const std::uint64_t key_size = key.size();
        out.write(reinterpret_cast<const char *>(&key_size), sizeof key_size);
        out.write(key.data(), std::streamsize(key.size()));
        out.write(code.data(), std::streamsize(code.size()));
        const std::uint64_t hash = mix(code.data(), code.size());
        out.write(reinterpret_cast<const char *>(&hash), sizeof hash);
        if (!out)
        {
            out.close();
            fs::remove(temp, ec);
            return;
        }
    }
    rsr::publish_rename(temp, file, ec);
    if (ec)
        fs::remove(temp, ec);
}
} // namespace

std::string shader_cache_stats()
{
    return stats.text();
}

void shader_cache_prewarm()
{
    if (enabled() && !cache_dir().empty())
        store().start_index();
}

HRESULT compile_shader_cached(const void *source, std::size_t size, const char *name, const D3D_SHADER_MACRO *defines,
                              ID3DInclude *include, const char *entry, const char *target, unsigned flags1,
                              unsigned flags2, ID3DBlob **code, ID3DBlob **errors)
{
    auto compile = [&] {
        const auto begin = Clock::now();
        const HRESULT hr =
            D3DCompile(source, size, name, defines, include, entry, target, flags1, flags2, code, errors);
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - begin).count();
        stats.compiled++;
        stats.compile_us += std::uint64_t(us);
        static const bool trace = !env("RSR_STALL_TRACE").empty();
        if (trace)
            load_trace(std::string("shader-cache: compiled ") + (name ? name : "?") + " " + (entry ? entry : "?") +
                       " " + (target ? target : "?") + " " + std::to_string(us / 1000) + " ms");
        return hr;
    };
    if (!enabled() || include || !code || cache_dir().empty())
        return compile();
    if (errors)
        *errors = nullptr;
    shader_cache_prewarm();

    // Full key: compared byte-for-byte on disk loads, so hash collisions there are harmless.
    std::string key;
    const std::uint32_t meta[] = {kFormat, D3D_COMPILER_VERSION, flags1, flags2};
    append(key, meta, sizeof meta);
    const std::uint64_t build = compiler_build();
    append(key, &build, sizeof build);
    append(key, source, size);
    append(key, entry);
    append(key, target);
    for (auto *m = defines; m && m->Name; ++m)
    {
        append(key, m->Name);
        append(key, m->Definition);
    }

    const std::string file_name = hex(fnv(key.data(), key.size(), 14695981039346656037ull)) +
                                  hex(fnv(key.data(), key.size(), 0x84222325cbf29ce4ull));
    const std::uint64_t verify = mix(key.data(), key.size());
    const fs::path file = cache_dir() / (file_name + ".cso");

    bool owner = false;
    if (Bytes bytes = store().acquire(file_name, verify, key.size(), owner))
    {
        stats.memory++;
        return make_blob(*bytes, code);
    }
    // This thread owns the slot: every exit below must publish (null = not cached).
    Bytes result;
    struct Publish
    {
        const std::string &n;
        std::uint64_t v, k;
        Bytes &r;
        ~Publish() { store().publish(n, v, k, r); }
    } publish{file_name, verify, key.size(), result};

    const auto read_begin = Clock::now();
    result = read_disk(file, key);
    stats.read_us +=
        std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - read_begin).count());
    if (result)
    {
        stats.disk++;
        return make_blob(*result, code);
    }

    const HRESULT hr = compile();
    if (FAILED(hr) || !*code)
        return hr;
    const auto *p = static_cast<const char *>((*code)->GetBufferPointer());
    auto bytes = std::make_shared<const std::vector<char>>(p, p + (*code)->GetBufferSize());
    // Shaders are compiled where they are first drawn, which is often the window's thread.
    background::post([file, key, bytes] { write_disk(file, key, *bytes); });
    result = std::move(bytes);
    return hr;
}
} // namespace rsr
