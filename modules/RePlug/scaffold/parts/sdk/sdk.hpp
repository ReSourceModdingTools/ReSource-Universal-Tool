// The SDK's own headers for plugins: console variables and script functions.
#pragma once

#include "tier0/dbg.h"
#include "tier1/cvar.h"
#include "filesystem/filesystem.h"
#include "vscript/languages/squirrel_re/vsquirrel_bridge.h"

extern CSquirrelVMBridge* g_pSquirrelVMBridge;

// Must come before the script headers: their macros go through g_pSquirrelVMBridge.
#include "pluginsdk/vscript_plugindll_defs.h"
#include "vscript/vscript.h"
#include "vscript/languages/squirrel_re/vsquirrel.h"
#include "game/shared/vscript_shared.h"
#include "game/server/vscript_server.h"
#include "game/client/vscript_client.h"
