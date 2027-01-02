#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>
#include <vector>

class PluginLoader
{
public:
    enum class Status { Disabled, InPack, BySdk, Missing, LoadFailed, MissingEntry, Rejected, Loaded };
    struct Plugin
    {
        std::filesystem::path filename;
        Status status = Status::Disabled;
        DWORD error = 0;
        HMODULE module = nullptr;
    };

    void Load(const std::filesystem::path& directory, const char* sdkModule, const std::filesystem::path& sdkPlugins = {});
    bool Unload();
    [[nodiscard]] const std::vector<Plugin>& Detected() const { return detected; }
    [[nodiscard]] const std::vector<std::string>& Warnings() const { return warnings; }

private:
    std::vector<Plugin> detected;
    std::vector<std::size_t> loadOrder;
    std::vector<std::string> warnings;
};
