// Stand-in for the Detours library in tests: a hooked function is an entry that calls the last attached replacement, as
// a detoured function of the game does.
#pragma once
#include <windows.h>
#include <map>
inline std::map<void *, void **> detourTops; // entry to the function it calls now
inline long DetourTransactionBegin() { return 0; }
inline long DetourUpdateThread(void *) { return 0; }
inline long DetourTransactionCommit() { return 0; }
inline long DetourTransactionAbort() { return 0; }
inline long DetourAttach(void **original, void *replacement)
{
    const auto top = detourTops.at(*original);
    *original = *top;
    *top = replacement;
    return 0;
}
