#pragma once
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
        std::ifstream input(std::filesystem::path(executable).parent_path() / L"platform/resource_material_models.txt");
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
            if (duplicate)
                break;
            result.push_back(row);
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
