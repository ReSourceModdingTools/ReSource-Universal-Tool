#pragma once
#include "tracker_storage.hpp"
#include <detours.h>
#include <cstdio>
#include <cstring>
namespace resource::assettracker
{
// Diagnostic only. Observe the captured GUID at serialized native asset
// mutation boundaries; do not change slots, handles, jobs or unload decisions.
class AssetIdentityWatch
{
  public:
    using RegisterFn = std::uint32_t (*)(void *, const void *);
    using FreeFn = void (*)(void *, std::uint32_t);
    using JobFn = void (*)();
    bool Install(std::uintptr_t host, const unsigned char *trackers, const wchar_t *path)
    {
        host_ = host;
        trackers_ = trackers;
        register_ = reinterpret_cast<RegisterFn>(host + 0x43d3c0);
        free_ = reinterpret_cast<FreeFn>(host + 0x4406c0);
        job_ = reinterpret_cast<JobFn>(host + 0x4409a0);
        file_ = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
            return false;
        current_ = this;
        LONG error = DetourTransactionBegin();
        if (!error)
            error = DetourUpdateThread(GetCurrentThread());
        if (!error)
            error = DetourAttach(reinterpret_cast<PVOID *>(&register_), reinterpret_cast<PVOID>(&Register));
        if (!error)
            error = DetourAttach(reinterpret_cast<PVOID *>(&free_), reinterpret_cast<PVOID>(&Free));
        if (!error)
            error = DetourAttach(reinterpret_cast<PVOID *>(&job_), reinterpret_cast<PVOID>(&Job));
        if (error)
        {
            DetourTransactionAbort();
            Line("diagnostic attach failed", 0, 0, error);
            return false;
        }
        error = DetourTransactionCommit();
        if (error)
        {
            Line("diagnostic commit failed", 0, 0, error);
            return false;
        }
        installed_ = true;
        Line("diagnostic started; observational hooks only", 0, 0, 0);
        return true;
    }
    static constexpr std::uint64_t watchedGuid = 0x9b4ed8d5717c5cb2ull;
    static bool Stable(std::uint64_t guid) { return guid > 2; }
    static bool Unexpected(std::uint64_t before, std::uint64_t after, bool explainedRegistration)
    {
        return before == watchedGuid && Stable(after) && after != watchedGuid && !explainedRegistration;
    }

  private:
    inline static AssetIdentityWatch *current_ = nullptr;
    std::uintptr_t host_ = 0;
    const unsigned char *trackers_ = nullptr;
    RegisterFn register_ = nullptr;
    FreeFn free_ = nullptr;
    JobFn job_ = nullptr;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool installed_ = false, armed_ = false, reported_ = false;
    std::uint32_t slot_ = 0;
    std::uint64_t previous_ = 0;
    std::uint64_t sequence_ = 0;
    SRWLOCK stateLock_ = SRWLOCK_INIT;
    struct Guard
    {
        SRWLOCK *lock;
        explicit Guard(SRWLOCK &value) : lock(&value) { AcquireSRWLockExclusive(lock); }
        ~Guard() { ReleaseSRWLockExclusive(lock); }
    };
    inline static thread_local std::uint32_t activeIndex_ = 0xffffffff, activeOwner_ = 0xffffffff,
                                             activeType_ = 0xffffffff;
    template <class T> static T Read(const void *p)
    {
        T v;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    unsigned char *Slot() { return reinterpret_cast<unsigned char *>(host_ + 0x27240b30 + std::uintptr_t(slot_) * 32); }
    void Line(const char *event, std::uint64_t before, std::uint64_t after, std::uint64_t source)
    {
        char text[1024];
        int n = std::snprintf(
            text, sizeof(text),
            "tick=%llu tid=%lu seq=%llu event=%s guid=%016llx slot=%u before=%016llx after=%016llx "
            "source=%016llx tracker=%u owner=%u type=%u\r\n",
            GetTickCount64(), GetCurrentThreadId(), sequence_, event, watchedGuid, slot_, before, after, source,
            activeIndex_, activeOwner_, activeType_);
        DWORD written;
        if (n > 0)
            WriteFile(file_, text, static_cast<DWORD>(n), &written, nullptr);
        FlushFileBuffers(file_);
    }
    void Check(const char *where, std::uint64_t source = 0, bool explained = false)
    {
        Guard guard(stateLock_);
        ++sequence_;
        if (!armed_)
        {
            // Lookup starts at the same native hash bucket. Only this diagnostic's
            // GUID is sought; no whole-table scan or per-frame polling is performed.
            auto first = std::uint32_t(watchedGuid & 0x3ffffu);
            for (unsigned step = 0; step < 16; ++step)
            {
                slot_ = (first + step) & 0x3ffffu;
                auto guid = Read<std::uint64_t>(Slot());
                if (guid == watchedGuid)
                {
                    armed_ = true;
                    previous_ = guid;
                    Line("watched identity observed", 0, guid, source);
                    break;
                }
            }
            return;
        }
        auto *entry = Slot();
        const auto guid = Read<std::uint64_t>(entry);
        if (guid != previous_)
        {
            const bool unexpected = Unexpected(previous_, guid, explained);
            Line(unexpected ? "UNEXPLAINED stable identity change" : where, previous_, guid, source);
            if (unexpected && !reported_)
            {
                reported_ = true;
                void *frames[32]{};
                auto count = CaptureStackBackTrace(0, 32, frames, nullptr);
                for (USHORT i = 0; i < count; ++i)
                    Line("stack", i, reinterpret_cast<std::uintptr_t>(frames[i]), host_);
            }
            previous_ = guid;
        }
    }
    static std::uint32_t Register(void *pak, const void *asset)
    {
        auto &s = *current_;
        const auto guid = Read<std::uint64_t>(asset);
        s.Check("before register", guid);
        const auto index = s.register_(pak, asset);
        if (guid == watchedGuid && index < 0x40000)
        {
            Guard guard(s.stateLock_);
            s.slot_ = index;
            s.armed_ = true;
            s.previous_ = Read<std::uint64_t>(s.Slot());
            s.Line("native registration selected watched slot", 0, s.previous_, guid);
        }
        bool explained;
        {
            Guard guard(s.stateLock_);
            explained = index == s.slot_;
        }
        s.Check("after register", guid, explained);
        return index;
    }
    static void Free(void *tracker, std::uint32_t index)
    {
        auto &s = *current_;
        s.activeIndex_ = index;
        s.activeOwner_ = Read<std::uint32_t>(static_cast<unsigned char *>(tracker) + 12);
        s.activeType_ = Read<unsigned char>(static_cast<unsigned char *>(tracker) + 16);
        s.Check("before asset free");
        s.free_(tracker, index);
        s.Check("after asset free");
        s.activeIndex_ = s.activeOwner_ = s.activeType_ = 0xffffffff;
    }
    static void Job()
    {
        auto &s = *current_;
        s.Check("before unload job");
        {
            Guard guard(s.stateLock_);
            s.Line("unload job entered", s.previous_, s.previous_, 0);
        }
        s.job_();
        s.Check("after unload job");
    }
};
}
