#include "PluginLoaderCore.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace
{
bool SameName(const fs::path& lhs, const fs::path& rhs)
{
    return CompareStringOrdinal(lhs.c_str(), -1, rhs.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool PluginName(const fs::path& name)
{
    return name == name.filename() && SameName(name.extension(), L".dll") &&
        name.native().find_first_of(L":<>|\"?*") == std::wstring::npos &&
        name.native().find(L'\0') == std::wstring::npos;
}

std::string AnsiFilename(const fs::path& name)
{
    const auto& wide = name.native();
    BOOL usedDefault = FALSE;
    const DWORD codepage = GetACP();
    const DWORD flags = codepage == CP_UTF8 ? 0 : WC_NO_BEST_FIT_CHARS;
    BOOL* used = codepage == CP_UTF8 ? nullptr : &usedDefault;
    const auto size = WideCharToMultiByte(codepage, flags, wide.c_str(), -1, nullptr, 0, nullptr, used);
    if (!size || usedDefault)
        return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    if (!WideCharToMultiByte(codepage, flags, wide.c_str(), -1, result.data(), size, nullptr, used) || usedDefault)
        return {};
    result.pop_back();
    return result;
}

template<class Function>
Function Export(HMODULE module, const char* name)
{
    const auto raw = GetProcAddress(module, name);
    Function result{};
    static_assert(sizeof(result) == sizeof(raw));
    std::memcpy(&result, &raw, sizeof(result));
    return result;
}
}

void PluginLoader::Load(const fs::path& directory, const char* sdkModule, const fs::path& sdkPlugins)
{
    std::error_code error;
    for (fs::directory_iterator file(directory, error), end; !error && file != end; file.increment(error))
    {
        std::error_code statusError;
        if (file->is_regular_file(statusError) && PluginName(file->path().filename()))
            detected.push_back({file->path().filename()});
    }
    if (error)
        warnings.push_back("Could not enumerate plugin-packages.");
    std::sort(detected.begin(), detected.end(), [](const auto& left, const auto& right)
    {
        return left.filename < right.filename;
    });

    std::ifstream config(directory / L"plugins.txt", std::ios::binary);
    if (!config)
    {
        warnings.push_back("Could not open plugin-packages/plugins.txt. No managed plugins enabled.");
        return;
    }
    std::vector<fs::path> selected;
    std::string line;
    for (unsigned lineNumber = 1; std::getline(config, line); ++lineNumber)
    {
        if (lineNumber == 1 && line.starts_with("\xef\xbb\xbf"))
            line.erase(0, 3);
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#')
            continue;
        line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
        fs::path name;
        try
        {
            name = fs::path(std::u8string(line.begin(), line.end()));
        }
        catch (const fs::filesystem_error&)
        {
            warnings.push_back("Invalid UTF-8 in plugins.txt line " + std::to_string(lineNumber) + ".");
            continue;
        }
        if (!PluginName(name) || SameName(name, L"PluginLoader.dll"))
        {
            warnings.push_back("Expected a plugin DLL filename in plugins.txt line " + std::to_string(lineNumber) + ".");
            continue;
        }
        if (std::any_of(selected.begin(), selected.end(), [&](const auto& existing) { return SameName(existing, name); }))
        {
            warnings.push_back("Duplicate plugin ignored in plugins.txt line " + std::to_string(lineNumber) + ".");
            continue;
        }
        selected.push_back(std::move(name));
    }
    if (!config.eof())
    {
        warnings.push_back("Could not read all of plugins.txt. No managed plugins enabled.");
        return;
    }

    for (const auto& name : selected)
    {
        auto match = std::find_if(detected.begin(), detected.end(), [&](const Plugin& plugin)
        {
            return SameName(plugin.filename, name);
        });
        if (match == detected.end())
        {
            detected.push_back({name, Status::Missing});
            continue;
        }
        const std::string filename = AnsiFilename(match->filename);
        if (filename.empty())
        {
            match->status = Status::LoadFailed;
            match->error = ERROR_NO_UNICODE_TRANSLATION;
            continue;
        }
        // The SDK loads every DLL of its own folder, before or after this one. A launcher that repairs the game can put one
        // back there that also has a place in the list, and then it would run twice.
        if (std::error_code missing; !sdkPlugins.empty() && fs::is_regular_file(sdkPlugins / match->filename, missing))
        {
            match->status = Status::BySdk;
            continue;
        }
        if (GetModuleHandleW(match->filename.c_str()))
        {
            match->status = Status::LoadFailed;
            match->error = ERROR_ALREADY_EXISTS;
            continue;
        }
        // A pack (foundation/plugin_pack.hpp) is asked whether it has this plugin inside.
        if (std::any_of(loadOrder.begin(), loadOrder.end(), [&](std::size_t index)
            {
                const auto runs = Export<bool (*)(const wchar_t*)>(detected[index].module, "ResourcePackRuns");
                return runs && runs(match->filename.c_str());
            }))
        {
            match->status = Status::InPack;
            continue;
        }
        const auto fullPath = directory / match->filename;
        const DWORD errorMode = GetThreadErrorMode();
        const BOOL changedMode = SetThreadErrorMode(errorMode | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, nullptr);
        const HMODULE module = LoadLibraryExW(fullPath.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        const DWORD loadError = module ? ERROR_SUCCESS : GetLastError();
        if (changedMode)
            SetThreadErrorMode(errorMode, nullptr);
        if (!module)
        {
            match->status = Status::LoadFailed;
            match->error = loadError;
            continue;
        }
        const auto onLoad = Export<bool (*)(const char*, const char*)>(module, "PluginInstance_OnLoad");
        if (!onLoad)
            match->status = Status::MissingEntry;
        else if (!onLoad(filename.c_str(), sdkModule))
            match->status = Status::Rejected;
        else
        {
            match->status = Status::Loaded;
            match->module = module;
            loadOrder.push_back(static_cast<std::size_t>(match - detected.begin()));
            continue;
        }
        FreeLibrary(module);
    }
}

bool PluginLoader::Unload()
{
    bool success = true;
    for (auto index = loadOrder.rbegin(); index != loadOrder.rend(); ++index)
    {
        Plugin& plugin = detected[*index];
        const auto onUnload = Export<bool (*)()>(plugin.module, "PluginInstance_OnUnload");
        if (onUnload && !onUnload())
            success = false;
        if (!FreeLibrary(plugin.module))
            success = false;
    }
    loadOrder.clear();
    detected.clear();
    warnings.clear();
    return success;
}
