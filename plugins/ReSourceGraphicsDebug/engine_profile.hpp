#pragma once
// Read-only, hash-gated graphics ConVar reading for the audited S3/TF2 builds.
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <vector>
#include <map>
#include <string>
#include <cmath>
#include <cstdint>
#include <cstring>
namespace RSGDProfile
{
struct Entry
{
    const wchar_t *module;
    const char *name;
    uintptr_t rva;
    bool source;
};
inline const Entry entries[] = {
    {L"client.dll", "mat_autoexposure_max", 0x2172340, true},
    {L"client.dll", "mat_autoexposure_max_multiplier", 0x2173190, true},
    {L"client.dll", "mat_autoexposure_min", 0x2172190, true},
    {L"client.dll", "mat_autoexposure_min_multiplier", 0x2172f30, true},
    {L"client.dll", "mat_autoexposure_speed", 0x2172e10, true},
    {L"client.dll", "mat_autoexposure_uncap", 0x2172990, true},
    {L"client.dll", "mat_bloom_scalefactor_scalar", 0x2173220, true},
    {L"client.dll", "mat_bloom_streak_cutoff", 0x2172100, true},
    {L"client.dll", "mat_bloom_streak_exponent_pre", 0x2172cf0, true},
    {L"client.dll", "mat_bloom_wide_exponent_pre", 0x2173050, true},
    {L"client.dll", "mat_bloomscale", 0x2172ab0, true},
    {L"client.dll", "mat_disable_bloom", 0x2172ea0, true},
    {L"client.dll", "mat_force_bloom", 0x2172730, true},
    {L"client.dll", "mat_hdr_level", 0x2172d80, true},
    {L"materialsystem_dx11.dll", "mat_autoexposure_force_value", 0x19ac3c0, true},
    {L"materialsystem_dx11.dll", "mat_bloom_max_lighting_value", 0x19ac7b0, true},
    {L"materialsystem_dx11.dll", "r_bloomtintb", 0x1a97ed0, true},
    {L"materialsystem_dx11.dll", "r_bloomtintexponent", 0x1a97ff0, true},
    {L"materialsystem_dx11.dll", "r_bloomtintg", 0x1a97f60, true},
    {L"materialsystem_dx11.dll", "r_bloomtintr", 0x1a97e40, true},
    {L"materialsystem_dx11.dll", "mat_bloom_streak_amount", 0x1a98fc0, true},
    {L"materialsystem_dx11.dll", "mat_bloom_streak_exponent_post", 0x1a98980, true},
    {L"materialsystem_dx11.dll", "mat_bloom_wide_amount", 0x1a988f0, true},
    {L"materialsystem_dx11.dll", "mat_dynamic_tonemapping", 0x1aae6c0, true},
    {nullptr, "mat_autoexposure_compensation", 0x22d91f0, false},
    {nullptr, "mat_autoexposure_force_value", 0x1f03230, false},
    {nullptr, "mat_autoexposure_max", 0x22e1320, false},
    {nullptr, "mat_autoexposure_max_multiplier", 0x22ddda0, false},
    {nullptr, "mat_autoexposure_min", 0x22e2b60, false},
    {nullptr, "mat_autoexposure_min_multiplier", 0x22deb10, false},
    {nullptr, "mat_autoexposure_speed", 0x22dbc60, false},
    {nullptr, "mat_autoexposure_uncap", 0x22e39d0, false},
    {nullptr, "mat_bloom_cutoff", 0x22e26e0, false},
    {nullptr, "mat_bloom_max_lighting_value", 0x1f03370, false},
    {nullptr, "mat_bloom_scalefactor_scalar", 0x22da330, false},
    {nullptr, "mat_bloom_streak_amount", 0x1f05400, false},
    {nullptr, "mat_bloom_streak_cutoff", 0x22dfe50, false},
    {nullptr, "mat_bloom_streak_cutoff_exposure_adapt", 0x22dee90, false},
    {nullptr, "mat_bloom_streak_exponent_post", 0x1f06440, false},
    {nullptr, "mat_bloom_streak_exponent_pre", 0x22de3f0, false},
    {nullptr, "mat_bloom_wide_amount", 0x1f05f40, false},
    {nullptr, "mat_bloom_wide_exponent_pre", 0x22dfc50, false},
    {nullptr, "mat_bloomamount_rate", 0x22e2350, false},
    {nullptr, "mat_bloomscale", 0x22e4160, false},
    {nullptr, "mat_debug_tonemapping", 0x1f06260, false},
    {nullptr, "mat_debug_tonemapping_disable", 0x1f05d60, false},
    {nullptr, "mat_debug_tonemapping_mid1", 0x1f05c20, false},
    {nullptr, "mat_debug_tonemapping_mid2", 0x1f05900, false},
    {nullptr, "mat_debug_tonemapping_shoulder", 0x1f05ae0, false},
    {nullptr, "mat_debug_tonemapping_toe", 0x1f05a40, false},
    {nullptr, "mat_disable_bloom", 0x22df850, false},
    {nullptr, "mat_dynamic_tonemapping", 0x18846d0, false},
    {nullptr, "mat_force_bloom", 0x22dab00, false},
    {nullptr, "r_bloomtintb", 0x1f04fa0, false},
    {nullptr, "r_bloomtintexponent", 0x1f05180, false},
    {nullptr, "r_bloomtintg", 0x1f050e0, false},
    {nullptr, "r_bloomtintr", 0x1f05040, false},
};
inline bool Read(uintptr_t at, void *out, size_t n)
{
    SIZE_T got{};
    return at && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(at), out, n, &got) && got == n;
}
template <class T> inline bool Read(uintptr_t at, T &v)
{
    return Read(at, &v, sizeof(v));
}
inline std::string String(uintptr_t at, size_t limit = 256)
{
    // Read page-bounded chunks (one call per page instead of per byte); a chunk never
    // crosses into a following page that may be unmapped.
    constexpr uintptr_t page = 4096;
    std::string s;
    char chunk[page];
    while (s.size() < limit)
    {
        const uintptr_t cursor = at + s.size();
        const size_t n = size_t(std::min<uintptr_t>(page - cursor % page, limit - s.size()));
        if (!Read(cursor, chunk, n))
            return {};
        for (size_t i = 0; i < n; ++i)
        {
            const auto c = static_cast<unsigned char>(chunk[i]);
            if (!c)
                return s;
            if (c < 32 || c > 126)
                return {};
            s += char(c);
        }
    }
    return {};
}
inline std::string Quote(const std::string &s)
{
    std::ostringstream o;
    o << '"';
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
            o << '\\' << c;
        else if (c < 32)
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << unsigned(c);
        else
            o << c;
    }
    o << '"';
    return o.str();
}
inline std::string Utf8(const std::wstring &s)
{
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
inline std::wstring Path(HMODULE mod)
{
    wchar_t p[32768]{};
    auto n = GetModuleFileNameW(mod, p, 32768);
    return n && n < 32768 ? std::wstring(p, n) : std::wstring();
}
inline std::string Hash(const std::wstring &path)
{
    // Cache only unchanged on-disk files. No module target is called or written.
    struct Cached
    {
        uintmax_t size;
        std::filesystem::file_time_type time;
        std::string sha;
    };
    static std::map<std::wstring, Cached> cache;
    try
    {
        auto size = std::filesystem::file_size(path);
        auto time = std::filesystem::last_write_time(path);
        auto old = cache.find(path);
        if (old != cache.end() && old->second.size == size && old->second.time == time)
            return old->second.sha;
        std::ifstream f(std::filesystem::path(path), std::ios::binary);
        if (!f)
            return {};
        BCRYPT_ALG_HANDLE alg{};
        BCRYPT_HASH_HANDLE hash{};
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            return {};
        DWORD n{}, objectBytes{};
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectBytes), sizeof(objectBytes),
                              &n, 0) < 0)
        {
            BCryptCloseAlgorithmProvider(alg, 0);
            return {};
        }
        std::vector<unsigned char> object(objectBytes), buffer(1024 * 1024);
        if (BCryptCreateHash(alg, &hash, object.data(), objectBytes, nullptr, 0, 0) < 0)
        {
            BCryptCloseAlgorithmProvider(alg, 0);
            return {};
        }
        bool ok = true;
        while (f)
        {
            f.read(reinterpret_cast<char *>(buffer.data()), buffer.size());
            auto count = f.gcount();
            if (count && BCryptHashData(hash, buffer.data(), ULONG(count), 0) < 0)
            {
                ok = false;
                break;
            }
        }
        unsigned char bytes[32]{};
        ok = ok && !f.bad() && BCryptFinishHash(hash, bytes, 32, 0) >= 0;
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        if (!ok)
            return {};
        std::ostringstream s;
        for (auto b : bytes)
            s << std::hex << std::setw(2) << std::setfill('0') << unsigned(b);
        cache[path] = {size, time, s.str()};
        return s.str();
    }
    catch (...)
    {
        return {};
    }
}
inline bool HasName(uintptr_t object, const char *expected, bool source)
{
    if (!source)
    {
        uintptr_t p{};
        return Read(object + 24, p) && String(p) == expected;
    }
    for (unsigned offset = 0; offset < 64; offset += sizeof(uintptr_t))
    {
        uintptr_t p{};
        if (Read(object + offset, p) && String(p) == expected)
            return true;
    }
    return false;
}
}
inline std::string RSGDEngineProfile()
{
    using namespace RSGDProfile;
    try
    {
        struct Module
        {
            HMODULE handle;
            std::wstring path;
            std::string hash;
            bool accepted;
        };
        std::map<std::wstring, Module> modules;
        auto add = [&](const std::wstring &key, HMODULE h, const char *expected) {
            Module m{};
            m.handle = h;
            if (h)
            {
                m.path = Path(h);
                m.hash = Hash(m.path);
            }
            m.accepted = h && m.hash == expected;
            modules[key] = m;
        };
        add(L"executable", GetModuleHandleW(nullptr),
            "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f");
        add(L"client.dll", GetModuleHandleW(L"client.dll"),
            "002b36487fec7c98882929fbccdb506d0146bbf3270cbb964a4d21c5edf7eebc");
        add(L"materialsystem_dx11.dll", GetModuleHandleW(L"materialsystem_dx11.dll"),
            "1afffb8dfe2a97a00ca3c5a68ca5277249176c2fd51ee7c5ad70f6eb699a6050");
        std::ostringstream out;
        out << "{\"schema\":\"rsgd-engine-profile-1\",\"readOnly\":true,\"processId\":" << GetCurrentProcessId()
            << ",\"modules\":[";
        bool first = true;
        for (auto &[key, m] : modules)
        {
            if (!first)
                out << ',';
            first = false;
            out << "{\"name\":" << Quote(Utf8(key)) << ",\"loaded\":" << (m.handle ? "true" : "false")
                << ",\"path\":" << Quote(Utf8(m.path)) << ",\"sha256\":" << Quote(m.hash)
                << ",\"profileAccepted\":" << (m.accepted ? "true" : "false") << '}';
        }
        out << "],\"graphicsConVars\":[";
        first = true;
        unsigned accepted = 0;
        for (const auto &e : entries)
        {
            auto &m = modules[e.source ? std::wstring(e.module) : L"executable"];
            if (!m.accepted)
                continue;
            if (!first)
                out << ',';
            first = false;
            out << "{\"name\":" << Quote(e.name) << ",\"module\":" << Quote(e.source ? Utf8(e.module) : "executable")
                << ",\"objectRva\":" << e.rva;
            uintptr_t object = reinterpret_cast<uintptr_t>(m.handle) + e.rva, parent{};
            bool valid = HasName(object, e.name, e.source) && Read(object + (e.source ? 56 : 72), parent) &&
                         HasName(parent, e.name, e.source);
            if (!valid)
            {
                out << ",\"status\":\"name-or-parent-validation-failed\"}";
                continue;
            }
            float number{};
            int integer{};
            uintptr_t stringPointer{};
            valid = Read(parent + (e.source ? 88 : 104), number) && Read(parent + (e.source ? 92 : 108), integer) &&
                    Read(parent + (e.source ? 72 : 88), stringPointer);
            if (!valid)
            {
                out << ",\"status\":\"value-read-failed\"}";
                continue;
            }
            auto text = String(stringPointer);
            out << ",\"status\":\"captured\",\"float\":";
            if (std::isfinite(number))
                out << std::setprecision(9) << number;
            else
                out << "null";
            out << ",\"integer\":" << integer << ",\"string\":" << Quote(text) << '}';
            ++accepted;
        }
        out << "],\"capturedConVarCount\":" << accepted
            << ",\"limitations\":["
               "\"Only exact audited executable/client/materialsystem module file hashes enable fixed-RVA readers; "
               "mismatched or unloaded profiles yield no values.\","
               "\"Hashes describe the on-disk module file. Source objects and parents must contain their expected "
               "ConVar name in a validated readable pointer field.\","
               "\"This captures actual runtime ConVar fields, not source defaults. Missing names or unreadable values "
               "are explicit and are never guessed.\"]}";
        return out.str();
    }
    catch (...)
    {
        return "{\"schema\":\"rsgd-engine-profile-1\",\"readOnly\":true,"
               "\"status\":\"profile-capture-failed\",\"graphicsConVars\":[]}";
    }
}
