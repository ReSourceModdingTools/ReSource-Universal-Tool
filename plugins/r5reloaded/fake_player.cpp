// CreateFakePlayer for the server's scripts, as R5 Valkyrie's SDK has it (game/server/vscript_server.cpp): what the command sv_addbot
// does, with the number of the new player as the result.
#include "fixes.hpp"
#include "sdk_link.hpp"

namespace
{
namespace sdk = fixes::sdk;
void **engine = nullptr; // the functions of CVEngineServer, which has no data of its own

template <class Result, class... Arguments> Result ask(std::size_t slot, Arguments... arguments)
{
    return reinterpret_cast<Result (*)(void *, Arguments...)>(engine[slot])(&engine, arguments...);
}

int create(void *stack)
{
    constexpr std::size_t active = 4, players = 43, room = 44, fake = 47;
    constexpr std::uint16_t none = 0xffff;
    auto &scripts = sdk::scripts();
    const auto answer = [&](long number) {
        scripts.StackPushInteger(stack, number);
        return sdk::kValue;
    };
    const auto refuse = [&](const char *why) {
        plugin_output::event("fake_player", {{"made", false}}, why);
        return answer(-1);
    };
    if (!ask<bool>(active))
        return refuse("no level is running");
    if (ask<int>(players) >= ask<int>(room))
        return refuse("the server is full");
    const char *name = nullptr;
    long team = 0;
    scripts.StackGetString(stack, 2, &name);
    scripts.StackGetInteger(stack, 3, &team);
    if (!name || !*name)
        return sdk::error(sdk::Scripts::server, stack, "Empty or null player name");
    try
    {
        auto *game = static_cast<void **>([] {
            try
            {
                return sdk::interface_of("ServerGameClients004");
            }
            catch (const std::exception &)
            {
                return sdk::interface_of("ServerGameClients003");
            }
        }());
        const auto player = ask<std::uint16_t>(fake, name, static_cast<int>(team));
        if (player == none)
            return refuse("the engine made no player");
        reinterpret_cast<void (*)(void *, std::uint16_t, bool)>((*reinterpret_cast<void ***>(game))[3])(game, player, false); // ClientFullyConnect
        plugin_output::event("fake_player", {{"made", true}, {"name", name}, {"team", team}, {"number", player}});
        return answer(player);
    }
    catch (const std::exception &error)
    {
        return refuse(error.what());
    }
}

fixes::Result set(const fixes::Game &)
{
    if (const auto owner = fixes::module_with("Creates a fake player and returns the edict index"); !owner.empty())
        return {fixes::Outcome::notNeeded, owner + " has it"};
    engine = sdk::class_functions(GetModuleHandleW(nullptr), ".?AVCVEngineServer@@");
    sdk::add(sdk::Scripts::server, {"CreateFakePlayer", "Server_Script_CreateFakePlayer",
                                    "Creates a fake player and returns the edict index (-1 on failure). Use GetPlayerArray() to get entity.",
                                    "int", "string name, int team", create});
    return {fixes::Outcome::set, "CreateFakePlayer for the server's scripts"};
}
}

const fixes::Fix fixes::fakePlayer{"fake_player", set, nullptr};
