#include "voice_bank.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "../core/game_image.hpp"
#include "../plugin.hpp"
#include "voice_bank_core.hpp"

namespace npci
{
namespace
{
// The project loader of the sound library: the driver, the path of the project, the language and a name.
using ProjectLoadFn = std::uintptr_t (*)(void*, const char*, void*, void*);

struct InUse
{
    bool on = false;
    unsigned given = 0;
    VoiceBank bank;
    std::filesystem::path list;
    void** cell = nullptr;
    ProjectLoadFn original = nullptr;
};
// Lives as long as the plugin: the sound library may keep the path it was given.
InUse g_use;

void remove_list(const std::filesystem::path& list)
{
    std::error_code error;
    std::filesystem::remove(list, error);
}

bool write_list(const std::filesystem::path& list, const std::string& text_out)
{
    std::error_code error;
    std::filesystem::create_directories(list.parent_path(), error);
    std::filesystem::remove(list, error); // never written over in place: another game folder can share the file
    std::ofstream file(list, std::ios::binary | std::ios::trunc);
    file << text_out;
    file.flush();
    return file.good();
}

std::uintptr_t project_load(void* driver, const char* path, void* language, void* name)
{
    const char* use = path;
    if (g_use.on && path)
    {
        if (same_game_path(path, g_use.bank.stock_file))
        {
            use = g_use.bank.project.c_str();
            ++g_use.given;
            plugin::log("comms: the game loads its sound project %s, it is given %s with the voice bank", path, use);
        }
        else
        {
            // Another project than the one the voice bank was made for has no row for the bank: it must not be
            // listed for it. The game reads the list after the project.
            remove_list(g_use.list);
            plugin::warn("comms: the game loads the sound project %s, the voice bank was made for %s and is left out",
                         path, g_use.bank.stock_file.c_str());
        }
    }
    return g_use.original(driver, use, language, name);
}

bool text_setting(Host& host, const char* file, const char* pointer, std::string& out)
{
    Value value;
    if (!host.setting(file, pointer, value) || value.kind != Value::Kind::text || value.text.empty())
        return false;
    out = value.text;
    return true;
}
} // namespace

void voice_bank_start(Host& host, const char* settings_file)
{
    Value enabled;
    std::string manifest, module, function;
    if (!host.setting(settings_file, "/voice_bank/enabled", enabled) || enabled.kind != Value::Kind::boolean ||
        !text_setting(host, settings_file, "/voice_bank/manifest", manifest) ||
        !text_setting(host, settings_file, "/voice_bank/import/module", module) ||
        !text_setting(host, settings_file, "/voice_bank/import/function", function))
    {
        plugin::warn("%s: voice_bank needs enabled, manifest and import with module and function", settings_file);
        return;
    }
    std::string text_in;
    bool changed = false;
    if (!host.data(manifest, text_in, changed))
    {
        plugin::log("comms: no voice bank was made yet, so soldiers have no recorded lines");
        return;
    }
    VoiceBank bank;
    Problems problems;
    if (!read_voice_bank(text_in, bank, problems))
    {
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", manifest.c_str(), problem.c_str());
        return;
    }
    const std::filesystem::path game = host.game_folder();
    const std::string made_for = bank.bank_list;
    if (const std::string why = place_voice_bank(bank, game); !why.empty())
    {
        if (!other_bank_list(game / bank.bank_list, bank.banks))
            remove_list(game / bank.bank_list);
        plugin::warn("comms: the voice bank is not used: %s", why.c_str());
        return;
    }
    if (bank.bank_list != made_for)
        plugin::log("comms: the mod of the voice bank is part of a pack, its bank list is %s", bank.bank_list.c_str());
    const std::filesystem::path list = game / bank.bank_list;
    if (bank.bank_list != made_for && other_bank_list(list, bank.banks))
    {
        // The game takes 1 bank per list, so this list cannot have both.
        plugin::warn("comms: the voice bank is not used: %s is the list of another sound bank", bank.bank_list.c_str());
        return;
    }
    // From here on the list is there only when the project is given too.
    if (!enabled.boolean)
    {
        remove_list(list);
        plugin::log("comms: the voice bank is switched off in %s", settings_file);
        return;
    }
    if (const std::string why = why_not_usable(bank, game); !why.empty())
    {
        remove_list(list);
        plugin::warn("comms: the voice bank is not used: %s. RUT makes it again from the game files", why.c_str());
        return;
    }
    void** const cell = import_cell(host.image(), module, function);
    if (!cell || !*cell)
    {
        remove_list(list);
        plugin::warn("comms: the voice bank is not used: this game does not take %s from %s", function.c_str(),
                     module.c_str());
        return;
    }
    if (!write_list(list, bank_list_text(bank.banks)))
    {
        remove_list(list);
        plugin::warn("comms: the voice bank is not used: %s cannot be written", bank.bank_list.c_str());
        return;
    }
    g_use.bank = std::move(bank);
    g_use.list = list;
    g_use.cell = cell;
    g_use.original = reinterpret_cast<ProjectLoadFn>(*cell);
    g_use.given = 0;
    g_use.on = true;
    if (!set_import(cell, reinterpret_cast<void*>(&project_load)))
    {
        g_use.on = false;
        remove_list(list);
        plugin::warn("comms: the voice bank is not used: the game's import of %s cannot be changed", function.c_str());
        return;
    }
    plugin::log("comms: the voice bank is in use: %zu bank(s), project %s, import cell at +0x%llx",
                g_use.bank.banks.size(), g_use.bank.project.c_str(),
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(cell) - host.image().base));
}

void voice_bank_stop()
{
    if (!g_use.on)
        return;
    g_use.on = false;
    remove_list(g_use.list);
    // Somebody else may have put his function into the cell after this one. Then it stays, and so does this plugin.
    if (*g_use.cell != reinterpret_cast<void*>(&project_load) ||
        !set_import(g_use.cell, reinterpret_cast<void*>(g_use.original)))
        plugin::keep_loaded();
}

VoiceBankState voice_bank_state()
{
    return VoiceBankState{g_use.on, g_use.given};
}
} // namespace npci
