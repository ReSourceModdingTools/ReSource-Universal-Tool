#pragma once
#include "../../../foundation/plugin_mods.hpp"
#include <Windows.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace resource::materials::models
{
struct Alias
{
    std::uint64_t model{}, material{}, canonical{}, shaderSet{}, pixel{};
    std::uint32_t checksum{};
    std::string name;
};
inline const std::vector<Alias> &Catalog()
{
    static const std::vector<Alias> catalog = [] {
        wchar_t executable[32768]{};
        const auto size = GetModuleFileNameW(nullptr, executable, 32768);
        std::vector<Alias> result;
        if (!size || size >= 32768)
            return result;
        const auto game = std::filesystem::path(executable).parent_path();
        // A mod carries the rows of its own models. The list below platform is of older installs, so a mod comes first.
        std::vector<std::filesystem::path> lists;
        for (const auto &root : modfiles::findRoots(game, {}, [](const std::string &) {}))
            lists.push_back(root.path / L"resource_material_models.txt");
        lists.push_back(game / L"platform/resource_material_models.txt");
        for (const auto &path : lists)
        {
            std::ifstream input(path);
            Alias row;
            while (input >> std::hex >> row.model >> row.material >> row.canonical >> row.shaderSet >>
                                             row.pixel >> row.checksum >> row.name)
            {
                if (!row.model || !row.material || !row.shaderSet || !row.pixel || row.name.size() >= 64 ||
                    row.name.find("mdl/") != 0 || row.name.find("..") != std::string::npos)
                    break;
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
inline const Alias *Find(std::uint64_t model)
{
    for (const auto &row : Catalog())
        if (row.model == model)
            return &row;
    return nullptr;
}
}
