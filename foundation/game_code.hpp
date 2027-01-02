#pragma once
// Says whether the game has the code a plugin was written for. A plugin lists the places of the game it calls, hooks or
// compares return addresses with (game_code.inl, written by plugins/game_code.py), and those places are compared with the
// file the module was loaded from. Other places may differ, so each build of the game with the same code at them works,
// and a hook that another plugin has set in memory does not count as a difference.

#include "plugin_output.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace game_code
{
struct Place
{
    std::uint32_t rva;
    const char *bytes; // lower case hex
    const char *name;
};

// Whether this program draws: it is linked to Direct3D. The program of a dedicated server is not.
inline bool draws()
{
    const auto *base = reinterpret_cast<const unsigned char *>(GetModuleHandleW(nullptr));
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const auto &imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress)
        return false;
    for (const auto *entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + imports.VirtualAddress); entry->Name; ++entry)
        if (_stricmp(reinterpret_cast<const char *>(base + entry->Name), "d3d11.dll") == 0)
            return true;
    return false;
}

inline std::string hex(const unsigned char *bytes, std::size_t count)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    for (std::size_t i = 0; i < count; ++i)
        text += {digits[bytes[i] >> 4], digits[bytes[i] & 15]};
    return text;
}

// How many of the places differ; each of them is named in the output. -1 when the file could not be read.
template <std::size_t N>
inline int differences(HMODULE module, const Place (&places)[N])
{
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
    std::ifstream file(path, std::ios::binary);
    const auto *base = reinterpret_cast<const unsigned char *>(module ? module : GetModuleHandleW(nullptr));
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    int different = 0;
    for (const auto &place : places)
    {
        const std::string expected = place.bytes;
        std::vector<unsigned char> found(expected.size() / 2);
        const auto *section = IMAGE_FIRST_SECTION(nt);
        const auto *end = section + nt->FileHeader.NumberOfSections;
        while (section != end && !(place.rva >= section->VirtualAddress &&
                                   place.rva + found.size() <= std::size_t(section->VirtualAddress) + section->SizeOfRawData))
            ++section;
        if (section != end)
        {
            file.seekg(static_cast<std::streamoff>(section->PointerToRawData) + place.rva - section->VirtualAddress);
            file.read(reinterpret_cast<char *>(found.data()), static_cast<std::streamsize>(found.size()));
            if (!file)
            {
                plugin_output::warn("The file of the game could not be read to compare its code");
                return -1;
            }
        }
        const std::string text = section == end ? "nothing" : hex(found.data(), found.size());
        if (text == expected)
            continue;
        ++different;
        plugin_output::warn("The game has other code at %s (0x%x): expected %s, found %s", place.name, place.rva,
                            expected.c_str(), text.c_str());
    }
    plugin_output::log("Code of the game compared at %zu places, %d differ", N, different);
    return different;
}

template <std::size_t N>
inline bool known(HMODULE module, const Place (&places)[N])
{
    return differences(module, places) == 0;
}
} // namespace game_code
