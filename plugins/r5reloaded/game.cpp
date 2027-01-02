#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <psapi.h>

#include <algorithm>
#include <functional>

#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

namespace fixes
{
Game::Game(const std::filesystem::path &executable)
    : code_(executable), image_(reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr))),
      executable_(executable), folder_(executable.parent_path())
{
}

unsigned char *Game::find(const char *what, const char *pattern) const
{
    const auto found = code_.find(pattern);
    if (!found)
        throw std::runtime_error(std::string("the code of ") + what + " is not in this game exactly once");
    return image_ + *found;
}

std::string module_with(std::string_view text)
{
    const auto path = [](HMODULE module) {
        std::wstring name(32768, L'\0');
        name.resize(GetModuleFileNameW(module, name.data(), static_cast<DWORD>(name.size())));
        return std::filesystem::path(name);
    };
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t *>(&module_with), &self);
    DWORD bytes = 0;
    std::vector<HMODULE> modules;
    do
        modules.resize(bytes / sizeof(HMODULE));
    while (K32EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)), &bytes) &&
           bytes > modules.size() * sizeof(HMODULE));
    const auto folder = modfiles::lower(modfiles::text(path(nullptr).parent_path())) + "/";
    for (const auto module : modules)
    {
        const auto file = path(module);
        if (module == self || !modfiles::lower(modfiles::text(file)).starts_with(folder))
            continue;
        const auto *image = reinterpret_cast<const unsigned char *>(module);
        const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
        const auto *section = IMAGE_FIRST_SECTION(headers);
        for (unsigned i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
        {
            constexpr DWORD other = IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE;
            if ((section->Characteristics & other) || !(section->Characteristics & IMAGE_SCN_MEM_READ))
                continue;
            const std::string_view data(reinterpret_cast<const char *>(image + section->VirtualAddress), section->Misc.VirtualSize);
            if (std::search(data.begin(), data.end(), std::boyer_moore_horspool_searcher(text.begin(), text.end())) != data.end())
                return modfiles::text(file.filename());
        }
    }
    return {};
}

std::string hook_owner(const unsigned char *function)
{
    const unsigned char *at = function;
    for (int hop = 0; hop < 4; ++hop) // function, trampoline of the hook library, hook
    {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(at, &memory, sizeof(memory)) || memory.State != MEM_COMMIT || (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            break;
        if (at[0] == 0xe9)
            at += 5 + read<std::int32_t>(at + 1);
        else if (at[0] == 0xff && at[1] == 0x25)
            at = read<const unsigned char *>(at + 6 + read<std::int32_t>(at + 2));
        else
            break;
    }
    return at == function ? "changed in place" : "goes to " + plugin_output::place(at);
}

static void change(LONG(WINAPI *how)(void **, void *), void **original, void *replacement)
{
    LONG error = DetourTransactionBegin();
    if (error == NO_ERROR)
    {
        error = DetourUpdateThread(GetCurrentThread());
        if (error == NO_ERROR)
            error = how(original, replacement);
        if (error == NO_ERROR)
            error = DetourTransactionCommit();
        else
            DetourTransactionAbort();
    }
    if (error != NO_ERROR)
        throw std::runtime_error("Detours error " + std::to_string(error));
}

void attach(void **original, void *replacement)
{
    change(DetourAttach, original, replacement);
}

void detach(void **original, void *replacement)
{
    change(DetourDetach, original, replacement);
}

void write(void *code, std::uint32_t value)
{
    DWORD before = 0;
    if (!VirtualProtect(code, sizeof(value), PAGE_EXECUTE_READWRITE, &before))
        throw std::runtime_error("the code cannot be made writable, Windows error " + std::to_string(GetLastError()));
    std::memcpy(code, &value, sizeof(value));
    VirtualProtect(code, sizeof(value), before, &before);
    FlushInstructionCache(GetCurrentProcess(), code, sizeof(value));
}
}
