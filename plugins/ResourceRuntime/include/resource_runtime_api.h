#pragma once
#include <cstdint>
// Lookup using GetProcAddress on the already SDK-loaded ResourceRuntime.dll.
// ABI: Microsoft x64 C; gameplay VM 0=server, 1=client. Local process only.
// Payloads are copied. Any thread may publish. False means invalid/full/inactive.
// Do not retain native entity pointers or call Squirrel from a producer thread.
using ResourceRuntimeEmitEvent = bool (*)(int gameplayVM, const char* eventName,
                                         std::int32_t integerValue, float floatValue);
