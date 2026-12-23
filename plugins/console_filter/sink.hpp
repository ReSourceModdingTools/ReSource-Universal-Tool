// The function every console line of the SDK goes through, and how to stand in front of it.
#pragma once

#include <windows.h>

#include <cstdarg>
#include <string>

namespace sink
{
// CoreMsgVCallbackSink_t of the SDK (tier0/dbg.h), with its enums as the int they are.
using Function = void (*)(int type, int level, int context, const char* logger, const char* format, va_list args,
                          UINT exit_code, const char* uptime);

// Finds the SDK's pointer to its sink by following its own code from `print`, the CoreMsgV of VPluginSystem002.
// Uses no offsets or byte patterns, so it does not depend on 1 build. Null with the reason when that is not certain.
Function* find(HMODULE sdk, const void* print, std::string& reason);
} // namespace sink
