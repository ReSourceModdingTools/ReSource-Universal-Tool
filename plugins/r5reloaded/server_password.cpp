// GetServerHasPassword for the scripts of the menus, as R5 Valkyrie's SDK has it. R5 Reloaded's servers have no passwords: neither
// its SDK nor its server list knows one, so the answer is false for each server of the list. A number that is not in the list is the
// same script error as with the SDK's other functions of the list, because one of them looks it up.
#include "fixes.hpp"
#include "sdk_link.hpp"

namespace
{
namespace sdk = fixes::sdk;
using Register = long(void *vm, npci::NativeBinding *binding, bool use_type_compiler);
Register *original = nullptr;
sdk::Native *look_up = nullptr;
constexpr char kSibling[] = "GetServerMaxPlayers";

long registered(void *vm, npci::NativeBinding *binding, bool use_type_compiler)
{
    if (binding && binding->script_name && !std::strcmp(binding->script_name, kSibling))
        look_up = reinterpret_cast<sdk::Native *>(binding->function);
    return original(vm, binding, use_type_compiler);
}

int has_password(void *stack)
{
    if (!look_up)
        return sdk::error(sdk::Scripts::ui, stack, "The SDK has no list of servers");
    auto &scripts = sdk::scripts();
    const auto top = scripts.StackGetTop(stack);
    if (const int result = look_up(stack); result < 0)
        return result;
    scripts.StackSetTop(stack, top);
    scripts.StackPushBool(stack, false);
    return sdk::kValue;
}

fixes::Result set(const fixes::Game &game)
{
    if (const auto owner = fixes::module_with("GetServerHasPassword"); !owner.empty())
        return {fixes::Outcome::notNeeded, owner + " has it"};
    if (!sdk::draws())
        return {fixes::Outcome::notNeeded, "a dedicated server has no menus"};
    auto *function = game.find("CSquirrelVM::RegisterFunction", "48 83 EC 38 45 0F B6 C8"); // the SDK's pattern
    original = reinterpret_cast<Register *>(function);
    fixes::attach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(registered));
    plugin_output::hook_set("CSquirrelVM::RegisterFunction", function);
    sdk::add(sdk::Scripts::ui, {"GetServerHasPassword", "UI_Script_GetServerHasPassword",
                                "Gets the current hasPassword bool at the specified index of the server list", "bool", "int index", has_password});
    return {fixes::Outcome::set, "GetServerHasPassword for the scripts of the menus, always false: servers of this game have no passwords"};
}

void remove()
{
    fixes::detach(reinterpret_cast<void **>(&original), reinterpret_cast<void *>(registered));
}
}

const fixes::Fix fixes::serverPassword{"server_password", set, remove};
