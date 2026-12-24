#include "game_image.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <detours.h>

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
    const auto* const code = reinterpret_cast<const unsigned char*>(image.base + site.rva);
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
} // namespace npci
