#include "sink.hpp"

#include "detours/include/detours.h"

#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

namespace
{
using Byte = std::uint8_t;

struct Found
{
    std::vector<const Byte*> calls; // functions of the module it calls or jumps to
    std::set<Byte*> slots;          // writable pointers of the module it calls through
};

DWORD section_flags(const Byte* base, const Byte* address)
{
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        if (address >= base + section->VirtualAddress &&
            address < base + section->VirtualAddress + section->Misc.VirtualSize)
            return section->Characteristics;
    return 0;
}

bool is_code(const Byte* base, const Byte* address)
{
    return (section_flags(base, address) & IMAGE_SCN_MEM_EXECUTE) != 0;
}

bool is_data(const Byte* base, const Byte* address)
{
    const DWORD flags = section_flags(base, address);
    return (flags & IMAGE_SCN_MEM_WRITE) && !(flags & IMAGE_SCN_MEM_EXECUTE);
}

// Another plugin may already stand in front of the sink, so the function can be in any module.
bool points_to_code(const Byte* slot)
{
    const void* target;
    std::memcpy(&target, slot, sizeof(target));
    MEMORY_BASIC_INFORMATION info{};
    constexpr DWORD run = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return target && VirtualQuery(target, &info, sizeof(info)) && info.State == MEM_COMMIT && (info.Protect & run);
}

const Byte* relative(const Byte* field)
{
    std::int32_t distance;
    std::memcpy(&distance, field, sizeof(distance));
    return field + sizeof(distance) + distance;
}

// The end of the function from the unwind table of the module, or null for a function without an entry there.
const Byte* function_end(const Byte* code)
{
    DWORD64 base = 0;
    const auto* row = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code), &base, nullptr);
    const Byte* end = nullptr;
    while (row)
    {
        end = reinterpret_cast<const Byte*>(base + row->EndAddress);
        // A long function can have more entries. Those that follow are chained to the first.
        row = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(end), &base, nullptr);
        if (row && !((*reinterpret_cast<const Byte*>(base + row->UnwindData) >> 3) & UNW_FLAG_CHAININFO))
            row = nullptr;
    }
    return end;
}

Found read_function(const Byte* base, const Byte* code)
{
    Found out;
    const Byte* const end = function_end(code);
    const Byte* const start = code;
    while (is_code(base, code) && (!end || code < end))
    {
        const Byte* const next = static_cast<const Byte*>(
            DetourCopyInstruction(nullptr, nullptr, const_cast<Byte*>(code), nullptr, nullptr));
        if (!next || next <= code)
            break;
        const bool jump = code[0] == 0xE9;
        const bool jump_through = code[0] == 0xFF && code[1] == 0x25;
        if (code[0] == 0xE8 || jump)
        {
            const Byte* const target = relative(code + 1);
            if (is_code(base, target) && (target < start || target >= (end ? end : next)))
                out.calls.push_back(target);
        }
        else if (jump_through || (code[0] == 0xFF && code[1] == 0x15))
        {
            Byte* const slot = const_cast<Byte*>(relative(code + 2));
            if (is_data(base, slot) && points_to_code(slot))
                out.slots.insert(slot);
        }
        // Without an end in the table the function stops where it leaves for good.
        if (!end && (jump || jump_through || code[0] == 0xC3 || code[0] == 0xC2))
            break;
        code = next;
    }
    return out;
}
} // namespace

namespace sink
{
Function* find(HMODULE sdk, const void* print, std::string& reason)
{
    const Byte* const base = reinterpret_cast<const Byte*>(sdk);
    std::vector<const Byte*> level{static_cast<const Byte*>(print)};
    std::set<const Byte*> seen;
    // Level by level, so the first pointer on the way of a message is found before anything deeper.
    while (!level.empty())
    {
        std::vector<const Byte*> deeper;
        std::set<Byte*> slots;
        for (const Byte* const code : level)
        {
            if (!is_code(base, code) || !seen.insert(code).second)
                continue;
            Found found = read_function(base, code);
            slots.merge(found.slots);
            deeper.insert(deeper.end(), found.calls.begin(), found.calls.end());
        }
        if (slots.size() == 1)
            return reinterpret_cast<Function*>(*slots.begin());
        if (slots.size() > 1)
        {
            reason = "the SDK prints through " + std::to_string(slots.size()) + " pointers and it is not clear which "
                     "one is its console";
            return nullptr;
        }
        level = std::move(deeper);
    }
    reason = "the SDK does not print through a pointer that can be found";
    return nullptr;
}
} // namespace sink
