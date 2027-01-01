// The collision bounds job of the client: the game's own job code runs on a second thread while the first one holds the
// lock and waits for it, as in the game, before and after the patch. The executable is mapped, never started.
// Usage: bounds_job_hold_tests <r5apex.exe>
#include "../plugins/engine_capacity/bounds_job_hold.hpp"
#include <cstdio>
#include <string>
#include <thread>
using resource::assettracker::BoundsJobHold;
namespace native = resource::assettracker::native;
namespace
{
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
void write(std::uintptr_t at, const void *bytes, std::size_t size)
{
    DWORD old = 0;
    native::Need(VirtualProtect(reinterpret_cast<void *>(at), size, PAGE_EXECUTE_READWRITE, &old) != 0, "cannot write");
    std::memcpy(reinterpret_cast<void *>(at), bytes, size);
}
// The game keeps the number of a thread in the first thread block, 8 bytes in.
thread_local unsigned char block[256];
void number(std::uint32_t value)
{
    block[255] = 1;
    auto *first = *reinterpret_cast<unsigned char **>(__readgsqword(0x58));
    std::memcpy(first + 8, &value, sizeof(value));
}
std::uintptr_t host = 0;
std::atomic<int> asked = 0, blocked = 0, seen = -1;
unsigned char &note(std::uint32_t thread) { return *reinterpret_cast<unsigned char *>(host + 0x2302a28 + thread); }
SRWLOCK &lock() { return *reinterpret_cast<SRWLOCK *>(host + 0x2302a20); }
std::uint32_t self()
{
    std::uint32_t value;
    std::memcpy(&value, *reinterpret_cast<unsigned char **>(__readgsqword(0x58)) + 8, sizeof(value));
    return value;
}
// In the place of the bounds of 1 entity: what 0x61f873 does, with a try where the game waits for ever.
void bounds()
{
    ++asked;
    auto &mine = note(self());
    seen = mine;
    if (!mine && !TryAcquireSRWLockShared(&lock()))
    {
        ++blocked;
        return;
    }
    mine += 2;
    mine -= 2;
    if (!mine)
        ReleaseSRWLockShared(&lock());
}
BOOLEAN busy(void *) { return FALSE; }
struct Work
{
    void **entities;
    unsigned char *results;
    int done = 0, next = 0;
};
void run(std::uint32_t thread, int count)
{
    asked = blocked = 0;
    seen = -1;
    void *entities[64]{};
    static unsigned char results[64 * 48];
    Work work{entities, results};
    const auto job = reinterpret_cast<void (*)(void *, std::size_t, std::size_t)>(host + 0x7ee270);
    AcquireSRWLockExclusive(&lock());
    note(1) = 1;
    if (thread == 1)
        job(&work, 0, count);
    else
        std::thread([&] {
            number(thread);
            job(&work, 0, count);
        }).join();
    note(1) = 0;
    ReleaseSRWLockExclusive(&lock());
}
}
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");
    number(1);
    const unsigned char jump[] = {0x48, 0xb8};
    const auto target = reinterpret_cast<std::uint64_t>(&bounds);
    write(host + 0x7f18b0, jump, 2);
    write(host + 0x7f18b2, &target, 8);
    const unsigned char go[] = {0xff, 0xe0};
    write(host + 0x7f18ba, go, 2);
    const auto tryEnter = reinterpret_cast<std::uint64_t>(&busy);
    write(host + 0x1296868, &tryEnter, 8);
    const unsigned char zero[16]{};
    write(host + 0x2302a20, zero, 16);

    run(7, 40);
    check(asked == 40 && blocked == 40, "the game's own job waits for the lock of the thread that waits for it");

    static BoundsJobHold hold;
    const unsigned char original = *reinterpret_cast<unsigned char *>(host + 0x7ee270), other = original ^ 1;
    write(host + 0x7ee270, &other, 1);
    bool refused = false;
    try
    {
        hold.Prepare(host);
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    check(refused, "other code is refused");
    write(host + 0x7ee270, &original, 1);
    for (const auto &patch : hold.Prepare(host))
        write(patch.address, patch.after.data(), patch.after.size());
    hold.Publish();
    check(hold.Active(), "the patch is active");

    run(7, 40);
    check(asked == 40 && blocked == 0 && seen == 1, "with the patch the job goes on");
    check(note(7) == 0 && BoundsJobHold::Helped() == 1, "the job's thread has no note afterwards");
    run(1, 40);
    check(asked == 40 && blocked == 0 && BoundsJobHold::Helped() == 1, "the waiting thread can run its own jobs");
    bool free = TryAcquireSRWLockExclusive(&lock()) != 0;
    if (free)
        ReleaseSRWLockExclusive(&lock());
    check(free, "the lock is free at the end");
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}
