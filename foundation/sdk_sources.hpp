#pragma once
// The names the SDK prints for the source of a line, such as "Native(E):". Each SDK has its own list and so its own
// number for a line that belongs to no part of the game, which is why both are read from the SDK that runs.

#include <windows.h>

#include <cstring>
#include <string_view>
#include <vector>

namespace sdk_sources
{
struct Names
{
    std::vector<const char *> native, script; // without the color in front, the last ones of native are empty
    int common = -1;                          // eDLL_T::COMMON: the first one without a name

    // For a number of the SDK: 0 and up are native, the scripts are -3 to -1.
    const char *of(int source) const
    {
        constexpr int scripts = 3;
        if (source >= 0)
            return static_cast<std::size_t>(source) < native.size() ? native[source] : "";
        const int row = source + scripts;
        return row >= 0 && static_cast<std::size_t>(row) < script.size() ? script[row] : "";
    }
};

inline Names read(HMODULE sdk)
{
    Names names;
    const auto *const base = reinterpret_cast<const char *>(sdk);
    if (!base)
        return names;
    const auto *const nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const auto *const sections = IMAGE_FIRST_SECTION(nt);
    const auto data_end = [&](const char *at) -> const char * { // null when it is not in the data of the SDK
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            const auto &s = sections[i];
            const char *const start = base + s.VirtualAddress;
            if (at >= start && at < start + s.Misc.VirtualSize)
                return (s.Characteristics & IMAGE_SCN_MEM_READ) &&
                               !(s.Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE))
                           ? start + s.Misc.VirtualSize
                           : nullptr;
        }
        return nullptr;
    };
    // The text behind a color such as ESC[38;2;204;204;204m, or null when it is another text.
    const auto colored = [&](const char *text) -> const char * {
        constexpr std::string_view color = "\033[38;2;";
        const char *const end = data_end(text);
        if (!end || static_cast<std::size_t>(end - text) <= color.size() || std::memcmp(text, color.data(), color.size()) != 0)
            return nullptr;
        const auto *const close = static_cast<const char *>(std::memchr(text, 'm', static_cast<std::size_t>(end - text)));
        return close && close + 1 < end ? close + 1 : nullptr;
    };
    const auto starts = [](const char *text, const char *with) { return std::strncmp(text, with, std::strlen(with)) == 0; };
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    {
        const char *at = base + sections[i].VirtualAddress;
        const char *const end = data_end(at);
        std::vector<const char *> *list = nullptr;
        for (; end && at + sizeof(char *) <= end; at += sizeof(char *))
        {
            const char *value;
            std::memcpy(&value, at, sizeof(value));
            const char *const text = colored(value);
            if (!text)
                list = nullptr;
            else if (starts(text, "Native(S)"))
                list = names.native.empty() ? &names.native : nullptr;
            else if (starts(text, "Script(S)"))
                list = names.script.empty() ? &names.script : nullptr;
            if (list)
                list->push_back(text);
        }
    }
    for (std::size_t i = 0; i < names.native.size() && names.common < 0; ++i)
        if (!*names.native[i])
            names.common = static_cast<int>(i);
    return names;
}
} // namespace sdk_sources
