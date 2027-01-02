// cfg/autoload/*.cfg of each enabled mod, run once at the start. R5 Valkyrie's SDK does it (engine/host_state.cpp, LoadModConfigs)
// in its first frame, before the text of the user's autoexec files runs, so that the user has the last word. R5 Reloaded's SDK has
// nothing like it. Here it runs ahead of the same first frame, in which the SDK queues the autoexec files.
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

#include <algorithm>

namespace
{
using Execute = void();
using AddText = void(int player, const char *text, int source);
using Frame = void(void *state, double time, float frame_time); // CHostState::FrameUpdate
Frame *original = nullptr;
Execute *execute = nullptr;
AddText *add_text = nullptr;
void ***const *commands = nullptr; // the game's list of commands and variables, ICvar
std::filesystem::path folder;
bool done = false;

bool known(const std::string &name)
{
    using Find = void *(const void *list, const char *name);
    return !*commands || reinterpret_cast<Find *>((**commands)[0x70 / sizeof(void *)])(*commands, name.c_str()); // FindCommandBase
}

void run(const modfiles::Root &mod)
{
    std::error_code error;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator at(mod.path / "cfg" / "autoload", error), end; !error && at != end; at.increment(error))
        if (modfiles::lower(modfiles::text(at->path().extension())) == ".cfg")
            files.push_back(at->path());
    std::sort(files.begin(), files.end());
    for (const auto &file : files)
    {
        const auto text = modfiles::readText(file);
        std::size_t lines = 0;
        for (std::size_t begin = 0; begin < text.size();)
        {
            const auto end = (std::min)(text.find('\n', begin), text.size());
            auto line = text.substr(begin, end - begin);
            begin = end + 1;
            line.erase(0, line.find_first_not_of(" \t\r"));
            if (line.empty() || line.starts_with("//"))
                continue;
            if (const auto name = line.substr(line[0] == '"', line.find_first_of(" \t\r\";", 1) - (line[0] == '"')); !known(name))
                plugin_output::line("mod_autoload", {{"mod", mod.id}, {"file", modfiles::text(file.filename())}, {"command", name}},
                                    "this game has no such command or variable");
            add_text(0, (line + "\n").c_str(), 0); // the local player, from code
            execute();                             // line by line: the game's buffer has a fixed room
            ++lines;
        }
        plugin_output::line("mod_autoload", {{"mod", mod.id}, {"file", modfiles::text(file.filename())}, {"commands", lines}});
    }
}

void frame(void *state, double time, float frame_time)
{
    if (!done)
    {
        done = true;
        try
        {
            for (const auto &mod : modfiles::findRoots(folder, {}, [](const std::string &text) { plugin_output::warn("Mod cfg files: %s", text.c_str()); }))
                try
                {
                    run(mod);
                }
                catch (const std::exception &error)
                {
                    plugin_output::warn("The cfg files of the mod %s: %s", mod.id.c_str(), error.what());
                }
        }
        catch (const std::exception &error)
        {
            plugin_output::warn("The cfg files of the mods did not run: %s", error.what());
        }
    }
    original(state, time, frame_time);
}

fixes::Result set(const fixes::Game &game)
{
    if (const auto sdk = fixes::module_with("Autoloaded config: %s (%s)"); !sdk.empty())
        return {fixes::Outcome::notNeeded, sdk + " does it"};
    // The SDK's own patterns, engine/cmd.h and host_state.h.
    add_text = reinterpret_cast<AddText *>(game.find("Cbuf_AddText", "48 89 5C 24 ?? 48 89 74 24 ?? 57 48 83 EC 20 48 63 D9 41 8B F8 48 8D 0D ?? ?? ?? ?? 48 8B F2 FF 15 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 41 B9 ?? ?? ?? ??"));
    execute = reinterpret_cast<Execute *>(game.find("Cbuf_Execute", "48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 57 48 83 EC 20 FF 15 ?? ?? ?? ??"));
    auto *function = game.find("CHostState::FrameUpdate", "48 89 5C 24 08 48 89 6C 24 20 F3 0F 11 54 24 18");
    auto *alias = game.find("the lookup of a command by name", "48 83 EC 28 83 79 04 02 48 8B D1 75 25 48 8B 0D ?? ?? ?? ?? 48 8B 92 18 04 00 00 48 8B 01 FF 50 70");
    commands = reinterpret_cast<void ***const *>(fixes::target(alias + 16));
    folder = game.folder();
    original = reinterpret_cast<Frame *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(frame));
    plugin_output::hook_set("CHostState::FrameUpdate", function);
    plugin_output::value("mod_autoload", [] { return std::string(done ? "has run" : "waits for the first frame"); });
    return {fixes::Outcome::set, "cfg/autoload of the enabled mods runs at the start"};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(frame));
}
}

const fixes::Fix fixes::modAutoload{"mod_autoload", set, remove};
