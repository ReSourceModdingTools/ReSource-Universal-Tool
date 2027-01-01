#pragma once
#include "native_patch.hpp"
#include <atomic>
#include <intrin.h>

namespace resource::assettracker
{
// Before the client searches its collision tree it takes the tree's lock for itself and puts the new bounds of every
// changed entity in. With 24 or more of them it hands the work to jobs and waits for them, still holding the lock. Such
// a job asks for the position of its entity, and where that is out of date the game wants the same lock: whether a
// thread has it already is noted per thread, and the job's thread has no note. Both wait for each other for ever, and
// the game stands still. Many NPCs or other moving entities at once are enough for it.
// A job works for the thread that holds the lock and waits, so its thread gets the note while it does.
class BoundsJobHold
{
  public:
    using Patch = native::Patch;
    std::vector<Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        Need(!stub_, "Bounds job already prepared");
        static constexpr const char *differs = "Bounds job code differs";
        // The wait for the jobs with the lock held: the note is set, then the lock is taken.
        Expect(host + 0x7ee549, {0x49, 0x8d, 0x86, 0x28, 0x2a, 0x30, 0x02}, differs); // lea rax,[r14+2302a28]
        Expect(host + 0x7ee566, {0xc6, 0x00, 0x01}, differs);                         // mov byte ptr [rax],1
        // The thread's number, by which the notes are kept.
        Expect(host + 0x61f873, {0x65, 0x48, 0x8b, 0x0c, 0x25, 0x58, 0x00, 0x00, 0x00, // mov rcx,gs:[58]
                                 0x48, 0x8b, 0x11,                                     // mov rdx,[rcx]
                                 0x41, 0x8b, 0x1c, 0x17},                              // mov ebx,[r15+rdx]
               differs);
        Expect(host + 0x61f865, {0x41, 0xbf, 0x08, 0x00, 0x00, 0x00}, differs); // mov r15d,8
        auto entry = Expect(host + 0x7ee270, {0x40, 0x57, 0x48, 0x83, 0xec, 0x20}, differs); // push rdi; sub rsp,20
        notes_ = reinterpret_cast<unsigned char *>(host + 0x2302a28);
        stub_ = AllocateNear(host, stubBytes);
        Need(stub_ != nullptr, "Could not allocate the bounds job near the game code");
        Code code(stub_, stubBytes);
        code.Bytes({0x48, 0xb8}); // mov rax,<Run>
        code.U64(reinterpret_cast<std::uint64_t>(&Run));
        code.Bytes({0xff, 0xe0}); // jmp rax
        original_ = reinterpret_cast<Job>(code.Here());
        code.Bytes({0x40, 0x57, 0x48, 0x83, 0xec, 0x20});
        code.JumpTo(host + 0x7ee276);
        Jump(entry, Address(stub_));
        DWORD old = 0;
        Need(VirtualProtect(stub_, stubBytes, PAGE_EXECUTE_READ, &old) != 0, "Could not publish the bounds job");
        FlushInstructionCache(GetCurrentProcess(), stub_, stubBytes);
        patch_ = entry;
        return {std::move(entry)};
    }
    void Publish() { published_ = true; }
    void DiscardUnpublished()
    {
        if (published_ || !stub_)
            return;
        VirtualFree(stub_, 0, MEM_RELEASE);
        stub_ = nullptr;
    }
    bool Active() const
    {
        return published_ && !std::memcmp(reinterpret_cast<const void *>(patch_.address), patch_.after.data(),
                                          patch_.after.size());
    }
    // Jobs that ran on a thread without the note: each one could have stopped the game.
    static std::uint64_t Helped() { return helped_.load(std::memory_order_relaxed); }

  private:
    using Job = void (*)(void *, std::size_t, std::size_t, void *);
    static void Run(void *work, std::size_t first, std::size_t count, void *rest)
    {
        const auto *block = *reinterpret_cast<const unsigned char *const *>(__readgsqword(0x58));
        auto &note = notes_[*reinterpret_cast<const std::uint32_t *>(block + 8)];
        // The waiting thread helps with its own jobs and has the note already.
        if (note)
            return original_(work, first, count, rest);
        helped_.fetch_add(1, std::memory_order_relaxed);
        note = 1;
        original_(work, first, count, rest);
        note = 0;
    }

    static constexpr std::size_t stubBytes = 0x1000;
    static inline unsigned char *notes_ = nullptr;
    static inline Job original_ = nullptr;
    static inline std::atomic<std::uint64_t> helped_ = 0;
    unsigned char *stub_ = nullptr;
    Patch patch_{};
    bool published_ = false;
};
} // namespace resource::assettracker
