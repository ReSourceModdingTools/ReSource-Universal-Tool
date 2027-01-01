// What a native SDK plugin sees of its host. Declares only the plugin interface of the SDK (VFactorySystem002 and
// VPluginSystem002), so features that need nothing else compile without the SDK's source.
#pragma once

#include "plugin_output.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdint>

// 1 set per part of a pack, see RUT_PART in plugin_output.hpp.
namespace plugin
{
inline namespace RUT_PART
{
struct FactorySystem
{
    virtual void AddFactory(void* (*create)(), const char* name) const = 0;
    virtual void* GetFactory(const char* name) const = 0;
    virtual const char* GetVersion() const = 0;
};

enum class Command : std::int16_t
{
    install,
    remove
};

enum class Callback : std::int16_t
{
    app_system_create,
    app_system_destroy,
    connect_client,
    chat_message,
    shared_script_functions,
    server_script_functions,
    client_script_functions,
    ui_script_functions
};

struct Operation
{
    Command command;
    Callback callback;
    const char* name;
    void* function;
};

struct PluginSystem
{
    virtual void RunOperation(Operation* const operation) = 0;
    virtual void CoreMsgV(int type, int level, int context, const char* logger, const char* format, va_list args,
                          const unsigned int exit_code, const char* uptime) = 0;
};

struct Feature
{
    const char* name;
    bool (*load)();
    void (*unload)();
};

struct Host
{
    HMODULE self = nullptr;
    HMODULE sdk = nullptr;
    HMODULE game = nullptr;
    FactorySystem* factory = nullptr;
    PluginSystem* plugins = nullptr;
};

const Host& host();

// False after the game unloaded the plugin. Only matters to code the game can still reach then, see keep_loaded.
bool active();

// The lines and the state of the plugin, see plugin_output.hpp.
using plugin_output::Counter;
using plugin_output::detail;
using plugin_output::difference;
using plugin_output::event;
using plugin_output::hook_failed;
using plugin_output::hook_removed;
using plugin_output::hook_set;
using plugin_output::log;
using plugin_output::value;
using plugin_output::verbose;
using plugin_output::warn;
using plugin_output::warnings_to;

// An interface of the SDK or the engine by its version name. Says which one is missing when it is not there.
void* interface_of(const char* version);

// Every callback added here is removed when the plugin unloads.
void add_callback_address(Callback callback, const char* name, void* function);

template <class Function> void add_callback(Callback callback, const char* name, Function* function)
{
    add_callback_address(callback, name, reinterpret_cast<void*>(function));
}

// Keeps the DLL in memory after it unloads, for functions the game holds a pointer to and offers no way to take back.
void keep_loaded();
} // namespace RUT_PART
} // namespace plugin
