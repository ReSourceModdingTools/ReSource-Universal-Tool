#include "game_image.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <detours.h>

#include "foundation/plugin_output.hpp"

#include <cstring>

namespace npci
{
Image game_image()
{
    Image image;
    image.base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.base + dos->e_lfanew);
    image.time_date_stamp = nt->FileHeader.TimeDateStamp;
    image.size = nt->OptionalHeader.SizeOfImage;
    return image;
}

SiteState site_state(const Image& image, const Site& site)
{
    if (site.bytes.empty() || static_cast<std::uint64_t>(site.rva) + site.bytes.size() > image.size)
        return SiteState::mismatch;
    // What was there before the hooks of this DLL: in a pack, another part can have one on the same function.
    const std::vector<unsigned char> code =
        plugin_output::original_bytes(reinterpret_cast<const void*>(image.base + site.rva), site.bytes.size());
    if (code.size() < site.bytes.size())
        return SiteState::mismatch;
    bool same = true;
    for (std::size_t i = 0; same && i < site.bytes.size(); ++i)
        same = site.bytes[i] == kAnyByte || site.bytes[i] == code[i];
    if (same)
        return SiteState::ok;
    const bool jump = code[0] == 0xE9 || (site.bytes.size() > 1 && code[0] == 0xFF && code[1] == 0x25);
    return jump ? SiteState::hooked : SiteState::mismatch;
}

bool usable(const Image& image, const Site& site)
{
    const SiteState state = site_state(image, site);
    return state == SiteState::ok || (state == SiteState::hooked && site.may_be_hooked);
}

std::uintptr_t call_target(const Image& image, const Site& site)
{
    constexpr std::size_t length = 5; // E8 and a 32-bit distance
    if (site_state(image, site) != SiteState::ok || site.bytes.size() < length ||
        static_cast<std::uint64_t>(site.rva) + length > image.size)
        return 0;
    const auto* const code = reinterpret_cast<const unsigned char*>(image.base + site.rva);
    if (code[0] != 0xE8)
        return 0;
    const std::int32_t distance = read<std::int32_t>(code, 1);
    const std::uintptr_t target = image.base + site.rva + length + static_cast<std::intptr_t>(distance);
    return target >= image.base && target < image.base + image.size ? target : 0;
}

bool change_detours(const std::vector<Detour>& detours, bool attach)
{
    if (detours.empty())
        return true;
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    for (const Detour& detour : detours)
    {
        const LONG result = attach ? DetourAttach(detour.original, detour.replacement)
                                   : DetourDetach(detour.original, detour.replacement);
        if (result != NO_ERROR)
        {
            DetourTransactionAbort();
            return false;
        }
    }
    return DetourTransactionCommit() == NO_ERROR;
}
void** import_cell(const Image& image, std::string_view module, std::string_view function)
{
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || !directory.Size)
        return nullptr;
    const auto same_module = [&](const char* name) {
        return std::strlen(name) == module.size() && _strnicmp(name, module.data(), module.size()) == 0;
    };
    for (const auto* library = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image.base + directory.VirtualAddress);
         library->Name; ++library)
    {
        // Without the table of names the cells cannot be told apart.
        if (!library->OriginalFirstThunk || !same_module(reinterpret_cast<const char*>(image.base + library->Name)))
            continue;
        const auto* name = reinterpret_cast<const IMAGE_THUNK_DATA64*>(image.base + library->OriginalFirstThunk);
        auto* cell = reinterpret_cast<void**>(image.base + library->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++cell)
        {
            if (IMAGE_SNAP_BY_ORDINAL64(name->u1.Ordinal))
                continue;
            const auto* const by_name =
                reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image.base + name->u1.AddressOfData);
            if (function == by_name->Name)
                return cell;
        }
    }
    return nullptr;
}

bool set_import(void** cell, void* function)
{
    DWORD before = 0;
    if (!VirtualProtect(cell, sizeof(*cell), PAGE_READWRITE, &before))
        return false;
    *cell = function;
    DWORD ignored = 0;
    VirtualProtect(cell, sizeof(*cell), before, &ignored);
    return true;
}
} // namespace npci
