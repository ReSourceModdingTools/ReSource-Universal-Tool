// foundation/plugin_pack and foundation/hook_manager. This program is a pack with made-up parts.
// With more arguments it loads those DLLs instead, real packs, and prints what each says about its parts.
#include "../../../foundation/plugin_output.hpp"
#include "../../../foundation/plugin_pack.hpp"

#include <windows.h>

#include <detours.h>

#include <algorithm>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" LONG WINAPI rut_hook_begin();
extern "C" LONG WINAPI rut_hook_attach(PVOID *, PVOID);
extern "C" LONG WINAPI rut_hook_detach(PVOID *, PVOID);
extern "C" LONG WINAPI rut_hook_abort();
extern "C" LONG WINAPI rut_hook_commit();
extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *);
extern "C" __declspec(dllexport) bool PluginInstance_OnUnload();

namespace
{
int failures = 0;
void check(bool good, const std::string &what)
{
    if (!good)
    {
        ++failures;
        std::cout << "FAIL " << what << '\n';
    }
}

std::string order;
bool good_load(const char *, const char *)
{
    plugin_output::start("Good");
    plugin_output::hook_set("shared_job", reinterpret_cast<void *>(&good_load));
    order += "good ";
    return true;
}
bool good_unload()
{
    order += "-good ";
    return true;
}
bool refuses(const char *, const char *)
{
    plugin_output::start("Refuses");
    plugin_output::warn("the profile is missing");
    return false;
}
bool throws(const char *, const char *)
{
    throw std::runtime_error("on purpose");
}
bool breaks(const char *, const char *)
{
    *reinterpret_cast<volatile int *>(std::uintptr_t{16}) = 1;
    return true;
}
bool must_not_run(const char *, const char *)
{
    check(false, "a part that must stay out was started");
    return true;
}
bool last_load(const char *, const char *)
{
    order += "last ";
    return true;
}
bool last_unload()
{
    order += "-last ";
    throw std::runtime_error("unload on purpose");
}
} // namespace

namespace resource
{
const char *const kPackName = "Test Pack";
const PackPart kPackParts[] = {
    {L"TestGood.dll", true, nullptr, good_load, good_unload},
    {L"TestRefuses.dll", true, nullptr, refuses, good_unload},
    {L"TestThrows.dll", true, nullptr, throws, good_unload},
    {L"TestBreaks.dll", true, nullptr, breaks, good_unload},
    {L"TestOff.dll", false, nullptr, must_not_run, good_unload},
    {L"TestCovered.dll", true, "shared_job", must_not_run, good_unload},
    {L"kernel32.dll", true, nullptr, must_not_run, good_unload}, // stands for an old plugin that is loaded
    {L"TestLast.dll", true, "other_job", last_load, last_unload},
};
const std::size_t kPackPartCount = std::size(kPackParts);
} // namespace resource

namespace
{
using Control = int (*)(const char *, const char *, void (*)(void *, const char *), void *);

std::string state_of(Control control)
{
    std::string text;
    control("state", "", [](void *to, const char *line) { *static_cast<std::string *>(to) += std::string(line) + "\n"; }, &text);
    return text;
}

void test_host()
{
    check(PluginInstance_OnLoad("self", "gamesdk.dll"), "the pack loads with broken parts");
    check(order == "good last ", "order of the parts: " + order);
    check(!PluginInstance_OnLoad("self", "gamesdk.dll"), "a 2nd start is refused");
    check(order == "good last ", "a 2nd start does nothing: " + order);
    check(ResourcePackRuns(L"TestGood.dll") && ResourcePackRuns(L"testgood") && ResourcePackRuns(L"TESTLAST.DLL"), "running parts are known");
    check(!ResourcePackRuns(L"TestThrows.dll") && !ResourcePackRuns(L"TestOff.dll") && !ResourcePackRuns(L"Elsewhere.dll") &&
              !ResourcePackRuns(nullptr),
          "other parts do not count as running");
    const std::string state = state_of(&ResourcePluginControl);
    for (const char *wanted : {"TestGood, TestLast", "TestRefuses, TestThrows, TestBreaks", "TestOff", "TestCovered", "kernel32"})
        check(state.find(wanted) != std::string::npos, std::string("the state names ") + wanted + "\n" + state);
    check(!PluginInstance_OnUnload(), "a part that cannot unload keeps the pack");
    check(order == "good last -last -good ", "unload in reverse: " + order);
}

// 3 parts on 1 function. Each adds its digit, so the result shows who ran and in which order.
__declspec(noinline) int target(int value)
{
    volatile int one = value;
    for (int i = 0; i < 3; ++i)
        one = one + 1;
    return one - 3;
}
using Target = int (*)(int);
Target ways[3];
template <int N> int detour(int value)
{
    return ways[N](value * 10 + N + 1);
}
const Target detours[3] = {detour<0>, detour<1>, detour<2>};

bool change(bool attach, const std::vector<int> &which)
{
    if (rut_hook_begin() != NO_ERROR)
        return false;
    for (const int i : which)
    {
        if (attach)
            ways[i] = &target;
        const auto original = reinterpret_cast<PVOID *>(&ways[i]);
        const auto replacement = reinterpret_cast<PVOID>(detours[i]);
        if ((attach ? rut_hook_attach(original, replacement) : rut_hook_detach(original, replacement)) != NO_ERROR)
        {
            rut_hook_abort();
            return false;
        }
    }
    return rut_hook_commit() == NO_ERROR;
}

void test_hooks()
{
    Target volatile call = &target;
    PVOID const code = DetourCodeFromPointer(reinterpret_cast<PVOID>(&target), nullptr);
    const std::vector<unsigned char> before(static_cast<unsigned char *>(code), static_cast<unsigned char *>(code) + 16);
    const auto clean = [&] { return std::memcmp(code, before.data(), before.size()) == 0; };
    check(call(0) == 0, "the function before");
    int leave[3] = {0, 1, 2};
    do
    {
        const std::string name = std::to_string(leave[0]) + std::to_string(leave[1]) + std::to_string(leave[2]);
        check(change(true, {0}) && call(0) == 1, "1 part");
        check(change(true, {1}) && call(0) == 12, "2 parts");
        check(change(true, {2}) && call(0) == 123, "3 parts");
        check(!clean(), "the function is hooked");
        check(plugin_output::original_bytes(code, before.size()) == before, "the bytes from before are known");
        bool there[3] = {true, true, true};
        for (const int gone : leave)
        {
            there[gone] = false;
            int expected = 0;
            for (int i = 0; i < 3; ++i)
                if (there[i])
                    expected = expected * 10 + i + 1;
            check(change(false, {gone}) && call(0) == expected, "leaving in the order " + name + " at " + std::to_string(gone));
            check(ways[gone] == reinterpret_cast<Target>(code) || ways[gone] == &target, "a part that left has the function back");
        }
        check(clean(), "the function is as before after " + name);
    } while (std::next_permutation(leave, leave + 3));
    check(change(true, {0, 1, 2}) && call(0) == 123, "3 in 1 transaction");
    check(change(false, {0, 1, 2}) && call(0) == 0 && clean(), "all leave in 1 transaction");
    check(change(true, {0, 1, 2}) && change(false, {1, 0}) && call(0) == 3, "2 leave in 1 transaction");
    check(change(false, {2}) && clean(), "the last one leaves");
    check(change(true, {0}), "1 part again");
    Target const way = ways[0];
    check(rut_hook_begin() == NO_ERROR, "begin");
    ways[1] = &target;
    rut_hook_attach(reinterpret_cast<PVOID *>(&ways[1]), reinterpret_cast<PVOID>(detours[1]));
    rut_hook_detach(reinterpret_cast<PVOID *>(&ways[0]), reinterpret_cast<PVOID>(detours[0]));
    rut_hook_abort();
    check(ways[0] == way && ways[1] == &target && call(0) == 1, "an abort changes nothing");
    check(change(false, {0}) && clean(), "clean at the end");
}

// A plugin of its own brings its own Detours, which knows nothing of the pack's hooks: Live Content has 4 functions in
// common with the pack. Both must run, whichever was loaded first.
bool change_outside(bool attach)
{
    if (attach)
        ways[2] = &target;
    const auto original = reinterpret_cast<PVOID *>(&ways[2]);
    const auto replacement = reinterpret_cast<PVOID>(detours[2]);
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    if ((attach ? DetourAttach(original, replacement) : DetourDetach(original, replacement)) == NO_ERROR)
        return DetourTransactionCommit() == NO_ERROR;
    DetourTransactionAbort();
    return false;
}

void test_beside()
{
    Target volatile call = &target;
    check(change(true, {0, 1}) && change_outside(true) && call(0) == 312, "the pack first, then a plugin of its own");
    check(change_outside(false) && call(0) == 12 && change(false, {0, 1}) && call(0) == 0, "both leave, the last one first");
    check(change_outside(true) && change(true, {0, 1}) && call(0) == 123, "a plugin of its own first, then the pack");
    check(change(false, {0, 1}) && call(0) == 3 && change_outside(false) && call(0) == 0, "both leave, the pack first");
}

int load_packs(int count, char **files)
{
    for (int i = 0; i < count; ++i)
    {
        const HMODULE module = LoadLibraryA(files[i]);
        const auto load = module ? reinterpret_cast<bool (*)(const char *, const char *)>(GetProcAddress(module, "PluginInstance_OnLoad")) : nullptr;
        const auto control = module ? reinterpret_cast<Control>(GetProcAddress(module, "ResourcePluginControl")) : nullptr;
        std::cout << "== " << std::filesystem::path(files[i]).filename().string() << " error " << (module ? 0 : GetLastError()) << '\n';
        if (!load || !control)
            return 1;
        std::cout << "load " << load(files[i], "gamesdk.dll") << '\n' << state_of(control);
        std::cout << "again " << load(files[i], "gamesdk.dll") << '\n' << std::flush;
        const auto unload = reinterpret_cast<bool (*)()>(GetProcAddress(module, "PluginInstance_OnUnload"));
        std::cout << "unload " << unload() << '\n' << std::flush;
    }
    return 0;
}
} // namespace

int main(int count, char **values)
{
    if (count > 2)
    {
        const int result = load_packs(count - 2, values + 2);
        std::cout << std::flush;
        ExitProcess(result);
    }
    test_host();
    test_hooks();
    test_beside();
    std::cout << (failures ? "FAIL" : "PASS") << " plugin pack: parts on their own, and hooks of several parts on 1 function\n";
    return failures != 0;
}
