// The running SDK as the fixes use it: its script functions, its interfaces and its classes. A fix names the script functions that
// it adds; they are given to each script machine when the game starts one, and the console says which ones it took.
#pragma once

#include "foundation/plugin_host.hpp"
#include "plugins/npc_intellect/script_bridge/game_vm.hpp"

namespace fixes::sdk
{
enum class Scripts
{
    server,
    client,
    ui
};

// What a script function of the game returns.
constexpr int kValue = 1, kNothing = 0, kError = -1;
using Native = int(void *stack);

struct Function
{
    const char *name, *native, *help, *returns, *parameters;
    Native *call;
};

// First call, with the name of the SDK's DLL that the game gave the plugin.
void connect(const char *module);
// Takes the script functions back for the script machines that start from now on.
void disconnect();

HMODULE module();
// An interface of the SDK or the engine by its version name; throws when there is none.
void *interface_of(const char *version);
npci::VmInterface &scripts();
void add(Scripts where, const Function &function);
// Stops the script with an error, to be returned by the script function.
int error(Scripts where, void *stack, const char *text);

// The functions of a class, by the name that the compiler left in the DLL (".?AVName@@"); throws when it is not there.
void **class_functions(HMODULE module, const char *name);
// Which program this is: the one of a dedicated server draws nothing and its SDK leaves the chat messages unread.
bool draws();
}
