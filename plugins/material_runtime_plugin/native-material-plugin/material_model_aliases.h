#pragma once
#include "../../../foundation/plugin_mods.hpp"
#include <Windows.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace resource::materials::models
{
// Inline name of a studio header, with its closing 0.
inline constexpr std::size_t HeaderNameBytes = 64;
struct Alias
{
    std::uint64_t model{}, material{}, canonical{}, shaderSet{}, pixel{};
    std::uint32_t checksum{};
    std::string name;
};
inline void Report(const std::string &message)
{
    OutputDebugStringA(("ReSource material plugin: " + message + "\n").c_str());
}
inline std::string Utf8(const std::filesystem::path &path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}
// File of the module that holds this address, or of the game with nullptr.
inline std::filesystem::path ModulePath(const void *address)
{
    HMODULE module{};
    if (address && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       static_cast<LPCWSTR>(address), &module))
        return {};
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;)
    {
        const auto length = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (!length)
            return {};
        if (length < buffer.size())
            return buffer.substr(0, length);
        buffer.resize(buffer.size() * 2);
    }
}
inline std::vector<std::filesystem::path> ModRoots()
{
    std::vector<std::filesystem::path> result;
    if (const auto game = ModulePath(nullptr); !game.empty())
        for (const auto &root : modfiles::findRoots(game.parent_path(), {}, [](const std::string &text) { Report(text); }))
            result.push_back(root.path);
    return result;
}
inline const std::vector<Alias> &Catalog()
{
    static const std::vector<Alias> catalog = [] {
        std::vector<Alias> result;
        // A mod carries the rows of its own models. The list below platform is of older installs, so a mod comes first.
        std::vector<std::filesystem::path> lists;
        for (const auto &root : ModRoots())
            lists.push_back(root / L"resource_material_models.txt");
        lists.push_back(ModulePath(nullptr).parent_path() / L"platform/resource_material_models.txt");
        for (const auto &path : lists)
        {
            std::ifstream input(path);
            std::string line;
            for (std::size_t number = 1; std::getline(input, line); ++number)
            {
                if (line.find_first_not_of(" \t\r") == std::string::npos)
                    continue;
                std::istringstream fields(line);
                Alias row;
                if (!(fields >> std::hex >> row.model >> row.material >> row.canonical >> row.shaderSet >> row.pixel >>
                      row.checksum >> row.name) ||
                    !row.model || !row.material || !row.shaderSet || !row.pixel ||
                    row.name.size() >= HeaderNameBytes || row.name.find("mdl/") != 0 ||
                    row.name.find("..") != std::string::npos)
                {
                    Report(Utf8(path) + ", line " + std::to_string(number) + " is not a model row and is left out");
                    continue;
                }
                bool duplicate = false;
                for (const auto &existing : result)
                    duplicate |= existing.model == row.model || existing.name == row.name;
                if (!duplicate)
                    result.push_back(row);
            }
        }
        return result;
    }();
    return catalog;
}
}
