// Script functions written in C++. @NAME@.script_api.json describes them to ReWire; keep the two in step.
#include "sdk.hpp"

#include "plugin.hpp"

namespace
{
// Parameter 1 is the script's own table, so the first argument is number 2. At most 32 parameters.
SQRESULT SharedScript_@NAME@_Echo(HSQUIRRELVM v)
{
    // The VM keeps the function after the plugin unloads.
    if (!plugin::active())
    {
        g_pSquirrelVMBridge->RaiseError(v, "@NAME@ is unloaded.");
        SCRIPT_CHECK_AND_RETURN(v, SQ_ERROR);
    }
    const SQChar* text = nullptr;
    if (SQ_FAILED(g_pSquirrelVMBridge->StackGetString(v, 2, &text)) || !text)
    {
        g_pSquirrelVMBridge->RaiseError(v, "@NAME@_Echo needs a string.");
        SCRIPT_CHECK_AND_RETURN(v, SQ_ERROR);
    }
    g_pSquirrelVMBridge->StackPushString(v, text, -1);
    SCRIPT_CHECK_AND_RETURN(v, SQ_OK);
}

// For 1 VM only, name the function ServerScript_, ClientScript_ or UIScript_, register it with DEFINE_SERVER_,
// DEFINE_CLIENT_ or DEFINE_UI_SCRIPTFUNC_NAMED, and use that VM's callback below.
void register_shared(CSquirrelVM* s)
{
    DEFINE_SHARED_SCRIPTFUNC_NAMED(s, @NAME@_Echo, "Returns the text it was given", "string", "string text", false);
}
} // namespace

bool script_native_load()
{
    // The game may hold pointers to the functions above for as long as a map runs.
    plugin::keep_loaded();
    plugin::add_callback(plugin::Callback::shared_script_functions, "@NAME@_RegisterShared", &register_shared);
    return true;
}
