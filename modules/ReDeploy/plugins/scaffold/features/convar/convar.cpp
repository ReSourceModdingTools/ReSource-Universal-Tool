// A console variable and a command. The sdk part registers both on load and removes both on unload.
#include "sdk.hpp"

#include "plugin.hpp"

namespace
{
void on_changed(IConVar* variable, const char* old_text, float /*old_value*/, ChangeUserData_t /*data*/)
{
    const ConVar* const now = g_pCVar->FindVar(variable->GetName());
    plugin::log("%s changed from %s to %s", variable->GetName(), old_text, now ? now->GetString() : "");
}

void on_command(const CCommand& args)
{
    for (int i = 0; i < args.ArgC(); ++i)
        plugin::log("Argument %i: %s", i, args.Arg(i));
}

ConVar g_variable("@NAME@_enabled", "1", FCVAR_RELEASE, "Example variable of @NAME@", on_changed, "bool");
ConCommand g_command("@NAME@_print", on_command, "Prints its arguments", FCVAR_RELEASE);
} // namespace

bool convar_load()
{
    return true;
}
