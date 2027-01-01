// The hooks of every part of a pack, 1 per game function. The pack build gives these functions to the parts under the
// names of Detours (see foundation/plugin-pack.json), so the sources of a part are the same alone and in a pack.
//
// The first part on a function gets a Detours hook. Another part on the same function joins it: the first one's way to
// the game leads to the next one, and the last one's to the game. That needs no change of code, and a part can leave
// in any order. The bytes from before the hook stay known, so that a later part still recognizes the function.
// 2 parts that hook at the same time from 2 threads wait for each other. No thread is paused here:
// pause_threads.hpp does that, for the part that needs it.
#include "plugin_output.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <detours.h>

#include <algorithm>
#include <mutex>
#include <vector>

namespace
{
// The most that Detours changes: it copies whole instructions until its jump fits.
constexpr std::size_t kKept = 64;

struct Link
{
    PVOID *original;
    PVOID detour;
};

struct Chain
{
    PVOID function;
    std::vector<Link> links; // the first one holds the Detours hook
};

struct Change
{
    bool attach;
    Link link;
    PVOID function;
    bool native; // goes through Detours, otherwise the chain only changes its ways
    std::vector<unsigned char> bytes; // from before the first hook
    PVOID way;                        // *link.original from before the change
};

std::recursive_mutex g_lock;
std::vector<Chain> &chains()
{
    static auto &made = *new std::vector<Chain>;
    return made;
}
std::vector<Change> g_changes;

Chain *chain_at(PVOID function)
{
    for (Chain &chain : chains())
        if (chain.function == function)
            return &chain;
    return nullptr;
}

Chain *chain_of(const Link &link)
{
    for (Chain &chain : chains())
        for (const Link &one : chain.links)
            if (one.original == link.original && one.detour == link.detour)
                return &chain;
    return nullptr;
}

// Detours finds its hook by the way to the game, which the last part of the chain has.
LONG detach_first(const Chain &chain)
{
    const Link &first = chain.links.front();
    PVOID const way = *first.original;
    *first.original = *chain.links.back().original;
    const LONG error = DetourDetach(first.original, first.detour);
    if (error != NO_ERROR)
        *first.original = way;
    return error;
}

// Runs 1 change of its own, after the transaction of a part.
template <class Work> LONG change_now(Work work)
{
    LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        return error;
    DetourUpdateThread(GetCurrentThread());
    error = work();
    if (error != NO_ERROR)
    {
        DetourTransactionAbort();
        return error;
    }
    return DetourTransactionCommit();
}

// After Detours took the first link out: the next one gets the hook, and the ways of those behind it stay.
LONG promote(Chain &chain)
{
    PVOID native = chain.function;
    const LONG error = change_now([&] { return DetourAttach(&native, chain.links.front().detour); });
    if (error != NO_ERROR)
        return error;
    // "native" is the new way to the game. The last link of the chain takes it.
    *chain.links.back().original = native;
    return NO_ERROR;
}

void apply(const Change &change)
{
    auto &all = chains();
    if (change.attach)
    {
        Chain *chain = chain_at(change.function);
        if (!chain)
            return;
        if (!change.native)
        {
            const Link last = chain->links.back();
            *change.link.original = *last.original;
            MemoryBarrier(); // the new part can reach the game before anybody reaches the part
            *last.original = change.link.detour;
        }
        chain->links.push_back(change.link);
        return;
    }
    Chain *const chain = chain_of(change.link);
    if (!chain)
        return;
    const auto at = std::find_if(chain->links.begin(), chain->links.end(), [&](const Link &one) {
        return one.original == change.link.original && one.detour == change.link.detour;
    });
    if (at != chain->links.begin())
    {
        *(at - 1)->original = *at->original;
        *at->original = chain->function;
        chain->links.erase(at);
        return;
    }
    // It was not the first when its part asked, but those before it have left in the same transaction.
    if (!change.native && change_now([&] { return detach_first(*chain); }) != NO_ERROR)
        plugin_output::warn("The hook at %s could not be taken out", plugin_output::place(chain->function).c_str());
    chain->links.erase(at);
    if (chain->links.empty() || promote(*chain) != NO_ERROR)
    {
        for (const Link &lost : chain->links)
            plugin_output::warn("The hook at %s is gone: it could not be set again after the first part left it",
                                plugin_output::place(lost.detour).c_str());
        plugin_output::remember_original(chain->function, {});
        all.erase(all.begin() + (chain - all.data()));
    }
}
} // namespace

extern "C" LONG WINAPI rut_hook_begin()
{
    g_lock.lock();
    const LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        g_lock.unlock();
    else
        g_changes.clear();
    return error;
}

extern "C" LONG WINAPI rut_hook_thread(HANDLE thread)
{
    return DetourUpdateThread(thread);
}

extern "C" LONG WINAPI rut_hook_attach(PVOID *original, PVOID detour)
{
    if (!original || !*original || !detour)
        return DetourAttach(original, detour); // which says what is wrong
    PVOID const function = DetourCodeFromPointer(*original, nullptr);
    const bool joins = chain_at(function) ||
                       std::any_of(g_changes.begin(), g_changes.end(),
                                   [&](const Change &one) { return one.attach && one.function == function; });
    // Read here: when the transaction ends, other threads can be paused and hold what reading this waits for.
    std::vector<unsigned char> bytes;
    PVOID const way = *original;
    if (!joins)
    {
        bytes = plugin_output::original_bytes(function, kKept);
        if (const LONG error = DetourAttach(original, detour); error != NO_ERROR)
            return error;
    }
    g_changes.push_back({true, {original, detour}, function, !joins, std::move(bytes), way});
    return NO_ERROR;
}

extern "C" LONG WINAPI rut_hook_detach(PVOID *original, PVOID detour)
{
    const Link link{original, detour};
    Chain *const chain = chain_of(link);
    if (!chain)
        return DetourDetach(original, detour);
    const bool native = chain->links.front().original == original && chain->links.front().detour == detour;
    PVOID const way = *original;
    if (native)
        if (const LONG error = detach_first(*chain); error != NO_ERROR)
            return error;
    g_changes.push_back({false, link, chain->function, native, {}, way});
    return NO_ERROR;
}

extern "C" LONG WINAPI rut_hook_abort()
{
    const LONG error = DetourTransactionAbort();
    for (const Change &change : g_changes)
        *change.link.original = change.way;
    g_changes.clear();
    g_lock.unlock();
    return error;
}

extern "C" LONG WINAPI rut_hook_commit()
{
    const LONG error = DetourTransactionCommit();
    if (error == NO_ERROR)
    {
        std::vector<Change> changes = std::move(g_changes);
        for (Change &change : changes)
        {
            if (change.attach && change.native)
            {
                // Only what really changed: anything behind it can be patched by somebody else later.
                const auto *const now = static_cast<const unsigned char *>(change.function);
                std::size_t size = change.bytes.size();
                while (size && change.bytes[size - 1] == now[size - 1])
                    --size;
                change.bytes.resize(size);
                plugin_output::remember_original(change.function, change.bytes);
                chains().push_back({change.function, {}});
            }
            apply(change);
        }
    }
    g_changes.clear();
    g_lock.unlock();
    return error;
}
